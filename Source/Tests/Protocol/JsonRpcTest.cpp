#include <AgentEngine/Protocol/Framing.h>
#include <AgentEngine/Protocol/JsonRpc.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    int Failures = 0;

    void Expect(bool Condition, const char* Message)
    {
        if (Condition)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s\n", Message);
    }

    void ExpectEq(std::string_view Actual, std::string_view Expected, const char* Message)
    {
        if (Actual == Expected)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s\n  actual: %s\n  expected: %s\n", Message,
                     std::string(Actual).c_str(), std::string(Expected).c_str());
    }
}

int main()
{
    using namespace AgentEngine;

    {
        FJsonRpcRouter Router;
        bool bSawNullParams = false;
        Router.Add("add", [&](const FJsonValue* Params) -> std::expected<FJsonValue, FJsonRpcError> {
            if (Params == nullptr)
            {
                bSawNullParams = true;
                return FJsonValue(0);
            }
            if (!Params->IsArray() || Params->AsArray().size() != 2)
            {
                return std::unexpected(FJsonRpcError{
                    static_cast<int>(EJsonRpcError::InvalidParams), "Invalid params", FJsonValue("missing")});
            }
            return FJsonValue(Params->AsArray()[0].AsInteger() + Params->AsArray()[1].AsInteger());
        });

        auto Response = Router.Dispatch(R"({"jsonrpc":"2.0","method":"add","params":[2,3],"id":1})");
        Expect(Response.has_value(), "request returns one response");
        if (Response)
            ExpectEq(*Response, R"({"id":1,"jsonrpc":"2.0","result":5})", "successful request");

        auto Extra = Router.Dispatch(R"({"extra":true,"id":4,"jsonrpc":"2.0","method":"add","params":[1,2]})");
        Expect(Extra.has_value(), "extra members are ignored");
        if (Extra)
            ExpectEq(*Extra, R"({"id":4,"jsonrpc":"2.0","result":3})", "extra members keep the id");

        auto Named = Router.Dispatch(R"({"id":"abc","jsonrpc":"2.0","method":"add","params":[9,1]})");
        Expect(Named.has_value(), "string id returns a response");
        if (Named)
            ExpectEq(*Named, R"({"id":"abc","jsonrpc":"2.0","result":10})", "string id is preserved");

        auto NullId = Router.Dispatch(R"({"id":null,"jsonrpc":"2.0","method":"add","params":[1,1]})");
        Expect(NullId.has_value(), "explicit null id is a request");
        if (NullId)
            ExpectEq(*NullId, R"({"id":null,"jsonrpc":"2.0","result":2})", "null id is echoed");

        bool bNotified = false;
        Router.Add("ping", [&](const FJsonValue*) -> std::expected<FJsonValue, FJsonRpcError> {
            bNotified = true;
            return FJsonValue(nullptr);
        });
        auto Note = Router.Dispatch(R"({"jsonrpc":"2.0","method":"ping"})");
        Expect(!Note.has_value() && bNotified, "successful notification returns no response");

        auto MissingNote = Router.Dispatch(R"({"jsonrpc":"2.0","method":"missing"})");
        Expect(!MissingNote.has_value(), "notification to an unknown method stays silent");

        auto Missing = Router.Dispatch(R"({"id":"abc","jsonrpc":"2.0","method":"missing"})");
        Expect(Missing.has_value(), "unknown method on a request responds");
        if (Missing)
        {
            ExpectEq(*Missing,
                     R"({"error":{"code":-32601,"message":"Method not found"},"id":"abc","jsonrpc":"2.0"})",
                     "Method not found");
        }

        auto BadParams = Router.Dispatch(R"({"id":1,"jsonrpc":"2.0","method":"add","params":[1]})");
        Expect(BadParams.has_value(), "handler error responds");
        if (BadParams)
        {
            ExpectEq(*BadParams,
                     R"({"error":{"code":-32602,"data":"missing","message":"Invalid params"},"id":1,"jsonrpc":"2.0"})",
                     "invalid params include data");
        }

        bSawNullParams = false;
        auto NoParams = Router.Dispatch(R"({"id":8,"jsonrpc":"2.0","method":"add"})");
        Expect(bSawNullParams, "omitted params pass nullptr");
        if (NoParams)
            ExpectEq(*NoParams, R"({"id":8,"jsonrpc":"2.0","result":0})", "nullptr params still respond");

        Router.Add("boom", [](const FJsonValue*) -> std::expected<FJsonValue, FJsonRpcError> {
            throw 1;
        });
        auto Boom = Router.Dispatch(R"({"id":7,"jsonrpc":"2.0","method":"boom"})");
        Expect(Boom.has_value(), "handler exception responds");
        if (Boom)
        {
            ExpectEq(*Boom,
                     R"({"error":{"code":-32603,"message":"Internal error"},"id":7,"jsonrpc":"2.0"})",
                     "exception becomes Internal error");
        }
        auto AfterBoom = Router.Dispatch(R"({"id":1,"jsonrpc":"2.0","method":"add","params":[2,2]})");
        Expect(AfterBoom.has_value(), "router survives a handler exception");
        if (AfterBoom)
            ExpectEq(*AfterBoom, R"({"id":1,"jsonrpc":"2.0","result":4})", "later request still works");

        auto SilentBoom = Router.Dispatch(R"({"jsonrpc":"2.0","method":"boom"})");
        Expect(!SilentBoom.has_value(), "notification exception does not respond or escape");

        Router.Add("add", [](const FJsonValue*) -> std::expected<FJsonValue, FJsonRpcError> {
            return FJsonValue(1);
        });
        auto Replaced = Router.Dispatch(R"({"id":1,"jsonrpc":"2.0","method":"add","params":[2,3]})");
        if (Replaced)
            ExpectEq(*Replaced, R"({"id":1,"jsonrpc":"2.0","result":1})", "duplicate Add replaces the handler");
    }

    {
        FJsonRpcRouter Router;
        auto Parsed = Router.Dispatch("{");
        Expect(Parsed.has_value(), "malformed JSON responds");
        if (Parsed)
        {
            ExpectEq(*Parsed,
                     R"({"error":{"code":-32700,"message":"Parse error"},"id":null,"jsonrpc":"2.0"})",
                     "parse error uses null id");
        }
        auto Empty = Router.Dispatch("");
        Expect(Empty.has_value(), "empty payload is a parse error");
        auto Batch = Router.Dispatch(R"([{"jsonrpc":"2.0","method":"add","id":1}])");
        Expect(Batch.has_value(), "batch array responds once");
        if (Batch)
        {
            ExpectEq(*Batch,
                     R"({"error":{"code":-32600,"message":"Invalid Request"},"id":null,"jsonrpc":"2.0"})",
                     "batch array is Invalid Request");
        }
        auto Scalar = Router.Dispatch("1");
        if (Scalar)
        {
            ExpectEq(*Scalar,
                     R"({"error":{"code":-32600,"message":"Invalid Request"},"id":null,"jsonrpc":"2.0"})",
                     "non-object request is Invalid Request");
        }
        auto BadVersion = Router.Dispatch(R"({"id":9,"jsonrpc":"1.0","method":"add"})");
        if (BadVersion)
        {
            ExpectEq(*BadVersion,
                     R"({"error":{"code":-32600,"message":"Invalid Request"},"id":9,"jsonrpc":"2.0"})",
                     "bad version keeps a detected id");
        }
        auto BadId = Router.Dispatch(R"({"id":true,"jsonrpc":"2.0","method":"add"})");
        if (BadId)
        {
            ExpectEq(*BadId,
                     R"({"error":{"code":-32600,"message":"Invalid Request"},"id":null,"jsonrpc":"2.0"})",
                     "invalid id type becomes null");
        }
        auto BadParams = Router.Dispatch(R"({"id":3,"jsonrpc":"2.0","method":"add","params":"x"})");
        if (BadParams)
        {
            ExpectEq(*BadParams,
                     R"({"error":{"code":-32600,"message":"Invalid Request"},"id":3,"jsonrpc":"2.0"})",
                     "non-structured params are Invalid Request");
        }
    }

    {
        FFrameCodec Codec(EFrameFormat::Ndjson);
        auto First = Codec.Feed("hel");
        Expect(First && First->empty(), "NDJSON partial line waits");
        auto Second = Codec.Feed("lo\nwor");
        Expect(Second && Second->size() == 1 && (*Second)[0] == "hello", "NDJSON completes a split line");
        auto Third = Codec.Feed("ld\n");
        Expect(Third && Third->size() == 1 && (*Third)[0] == "world", "NDJSON finishes the next line");
        auto Many = Codec.Feed("\n\na\r\nb\n");
        Expect(Many && Many->size() == 2 && (*Many)[0] == "a" && (*Many)[1] == "b",
               "NDJSON ignores empty lines and a trailing CR");
        auto SplitCr = Codec.Feed("ab\r");
        Expect(SplitCr && SplitCr->empty(), "CR alone does not finish a frame");
        auto SplitLf = Codec.Feed("\n");
        Expect(SplitLf && SplitLf->size() == 1 && (*SplitLf)[0] == "ab", "split CRLF becomes one frame");

        auto Encoded = Codec.Encode("hello");
        Expect(Encoded && *Encoded == "hello\n", "NDJSON encode appends a newline");
        Expect(!Codec.Encode("hel\nlo").has_value(), "NDJSON encode rejects LF");
        Expect(!Codec.Encode("hel\rlo").has_value(), "NDJSON encode rejects CR");
        auto AfterEncodeError = Codec.Feed("ok\n");
        Expect(AfterEncodeError && AfterEncodeError->size() == 1, "encode errors do not poison the decoder");
    }

    {
        FFrameCodec Codec(EFrameFormat::ContentLength);
        auto Head = Codec.Feed("Content-Le");
        Expect(Head && Head->empty(), "Content-Length header can split");
        auto Body = Codec.Feed("ngth: 5\r\n\r\nhelloContent-Length: 1\r\n\r\n!");
        Expect(Body && Body->size() == 2 && (*Body)[0] == "hello" && (*Body)[1] == "!",
               "Content-Length frames can share a chunk");
        auto Spaced = Codec.Feed("content-length:   4  \r\n\r\nping");
        Expect(Spaced && Spaced->size() == 1 && (*Spaced)[0] == "ping", "header case and whitespace are accepted");
        auto Extra = Codec.Feed("Content-Type: application/json\r\nContent-Length: 2\r\n\r\n{}");
        Expect(Extra && Extra->size() == 1 && (*Extra)[0] == "{}", "non-length headers are ignored");
        auto Zero = Codec.Feed("Content-Length: 0\r\n\r\nContent-Length: 1\r\n\r\nZ");
        Expect(Zero && Zero->size() == 2 && (*Zero)[0].empty() && (*Zero)[1] == "Z", "zero-length frame is explicit");
        auto Round = Codec.Encode("hi");
        Expect(Round && *Round == "Content-Length: 2\r\n\r\nhi", "Content-Length encode");

        FFrameCodec Reject(EFrameFormat::ContentLength);
        Expect(!Reject.Feed("Content-Length: -1\r\n\r\n").has_value(), "negative length is rejected");
        FFrameCodec Words(EFrameFormat::ContentLength);
        Expect(!Words.Feed("Content-Length: abc\r\n\r\n").has_value(), "non-numeric length is rejected");
        FFrameCodec Fraction(EFrameFormat::ContentLength);
        Expect(!Fraction.Feed("Content-Length: 1.5\r\n\r\n").has_value(), "fractional length is rejected");
        FFrameCodec Plus(EFrameFormat::ContentLength);
        Expect(!Plus.Feed("Content-Length: +2\r\n\r\n").has_value(), "explicit plus is rejected");
    }

    {
        FFrameCodec Lines(EFrameFormat::Ndjson, 4);
        auto Exact = Lines.Feed("1234\n");
        Expect(Exact && Exact->size() == 1 && (*Exact)[0] == "1234", "frame at the limit is accepted");
        auto Over = Lines.Feed("12345\n");
        Expect(!Over.has_value(), "NDJSON over the limit fails");
        auto Again = Lines.Feed("a\n");
        Expect(!Again.has_value(), "failed NDJSON decoder keeps rejecting");

        FFrameCodec Bodies(EFrameFormat::ContentLength, 4);
        auto Encoded = Bodies.Encode("abcd");
        Expect(Encoded.has_value(), "encode at the limit succeeds");
        if (Encoded)
        {
            auto Fed = Bodies.Feed(*Encoded);
            Expect(Fed && Fed->size() == 1 && (*Fed)[0] == "abcd", "Content-Length at the limit round-trips");
        }
        auto TooBig = Bodies.Feed("Content-Length: 5\r\n\r\n12345");
        Expect(!TooBig.has_value(), "Content-Length over the limit fails");
        auto Still = Bodies.Feed("Content-Length: 1\r\n\r\nZ");
        Expect(!Still.has_value(), "failed Content-Length decoder keeps rejecting");
        Expect(!Bodies.Encode(std::string(5, 'x')).has_value(), "encode over the limit fails");

        FFrameCodec Header(EFrameFormat::ContentLength, 1024);
        Expect(!Header.Feed(std::string(9000, 'x')).has_value(), "oversized header fails");
        Expect(!Header.Feed("Content-Length: 1\r\n\r\nZ").has_value(), "header failure is sticky");
    }

    return Failures == 0 ? 0 : 1;
}
