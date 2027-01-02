#include <AgentEngine/Protocol/CommandRpc.h>

#include <exception>
#include <initializer_list>
#include <functional>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace AgentEngine
{
    namespace
    {
        [[nodiscard]] std::int64_t CurrentProcessId()
        {
#if defined(_WIN32)
            return static_cast<std::int64_t>(_getpid());
#else
            return static_cast<std::int64_t>(::getpid());
#endif
        }

        [[nodiscard]] FJsonRpcError InvalidParams(std::string Message)
        {
            return FJsonRpcError{
                static_cast<int>(EJsonRpcError::InvalidParams),
                std::move(Message),
                std::nullopt};
        }

        [[nodiscard]] std::expected<const FJsonValue::Object*, FJsonRpcError> RequireObject(const FJsonValue* Params)
        {
            if (Params == nullptr)
            {
                static const FJsonValue::Object Empty;
                return &Empty;
            }
            if (!Params->IsObject())
                return std::unexpected(InvalidParams("Invalid params"));
            return &Params->AsObject();
        }

        [[nodiscard]] bool Allows(const FJsonValue::Object& Object, std::initializer_list<std::string_view> Keys)
        {
            for (const auto& [Key, Unused] : Object)
            {
                (void)Unused;
                bool bAllowed = false;
                for (const std::string_view Allowed : Keys)
                {
                    if (Key == Allowed)
                        bAllowed = true;
                }
                if (!bAllowed)
                    return false;
            }
            return true;
        }

        [[nodiscard]] std::expected<std::string, FJsonRpcError> RequiredString(const FJsonValue::Object& Object,
                                                                               std::string_view Key)
        {
            const auto It = Object.find(Key);
            if (It == Object.end() || !It->second.IsString())
                return std::unexpected(InvalidParams("Invalid params"));
            return It->second.AsString();
        }

        [[nodiscard]] FJsonRpcError UnknownCommandFailure()
        {
            return MakeCommandFailure(FCommandFailure{"UNKNOWN_COMMAND", "Unknown command", {}, 3});
        }

        template<class Body>
        auto RunOnExecutor(const std::shared_ptr<FCommandExecutor>& Executor, Body&& Work)
            -> std::invoke_result_t<Body&>
        {
            using Result = std::invoke_result_t<Body&>;
            std::optional<Result> Value;
            std::exception_ptr Exception;
            std::function<void()> Task = [&] {
                try
                {
                    Value.emplace(Work());
                }
                catch (...)
                {
                    Exception = std::current_exception();
                }
            };
            if (Executor && *Executor)
                (*Executor)(Task);
            else
                Task();
            if (Exception)
                std::rethrow_exception(Exception);
            if (!Value)
            {
                return Result(std::unexpected(FJsonRpcError{
                    static_cast<int>(EJsonRpcError::InternalError),
                    "Command executor did not run",
                    std::nullopt}));
            }
            return std::move(*Value);
        }

        [[nodiscard]] std::expected<FJsonValue, FJsonRpcError> SchemaFor(const Command& Entry, const TypeRegistry* Types)
        {
            if (Entry.BuildInputSchema == nullptr || Entry.BuildResultSchema == nullptr)
                return std::unexpected(InvalidParams("Command schema is unavailable"));
            auto Input = Entry.BuildInputSchema(Types);
            if (!Input)
                return std::unexpected(MakeCommandFailure(FailureFromCommandError(Input.error())));
            auto Result = Entry.BuildResultSchema(Types);
            if (!Result)
                return std::unexpected(MakeCommandFailure(FailureFromCommandError(Result.error())));
            FJsonValue::Object Payload;
            Payload.emplace("inputSchema", std::move(*Input));
            Payload.emplace("resultSchema", std::move(*Result));
            return FJsonValue(std::move(Payload));
        }
    }

    FJsonRpcError MakeCommandFailure(const FCommandFailure& Failure)
    {
        FJsonValue::Object Data;
        Data.emplace("code", Failure.Code);
        Data.emplace("exitCode", static_cast<std::int64_t>(Failure.ExitCode));
        Data.emplace("message", Failure.Message);
        if (!Failure.Parameter.empty())
            Data.emplace("parameter", Failure.Parameter);
        FJsonValue Value(std::move(Data));
        std::string Message = Value.Serialize();
        return FJsonRpcError{
            static_cast<int>(EJsonRpcError::InvalidParams),
            std::move(Message),
            std::move(Value)};
    }

    std::optional<FCommandFailure> ParseCommandFailure(std::string_view RpcMessage)
    {
        const std::size_t Start = RpcMessage.find('{');
        if (Start == std::string_view::npos)
            return std::nullopt;
        auto Parsed = FJsonValue::Parse(RpcMessage.substr(Start));
        if (!Parsed || !Parsed->IsObject())
            return std::nullopt;
        const FJsonValue::Object& Object = Parsed->AsObject();
        const auto Code = Object.find("code");
        const auto Exit = Object.find("exitCode");
        const auto Message = Object.find("message");
        if (Code == Object.end() || !Code->second.IsString() || Exit == Object.end() || !Exit->second.IsInteger() ||
            Exit->second.IsUnsignedInteger() ||
            Message == Object.end() || !Message->second.IsString())
        {
            return std::nullopt;
        }
        FCommandFailure Failure;
        Failure.Code = Code->second.AsString();
        Failure.ExitCode = static_cast<int>(Exit->second.AsInteger());
        Failure.Message = Message->second.AsString();
        if (const auto Parameter = Object.find("parameter");
            Parameter != Object.end() && Parameter->second.IsString())
        {
            Failure.Parameter = Parameter->second.AsString();
        }
        return Failure;
    }

    FCommandFailure FailureFromCommandError(const CommandError& Error)
    {
        if (Error.Flag.empty() && Error.Kind == CommandErrorKind::Business && Error.Message == "Unknown command")
            return {"UNKNOWN_COMMAND", Error.Message, {}, 3};
        if (Error.Kind == CommandErrorKind::InvalidValue)
            return {"INVALID_VALUE", Error.Message, Error.Flag, 4};
        if (Error.Kind == CommandErrorKind::MissingParameter)
            return {"MISSING_PARAMETER", Error.Message, Error.Flag, 2};
        if (Error.Kind == CommandErrorKind::UnknownOption)
            return {"UNKNOWN_OPTION", Error.Message, Error.Flag, 2};
        if (Error.Kind == CommandErrorKind::ObjectNotFound ||
            (Error.Kind == CommandErrorKind::Business && !Error.Flag.empty()))
        {
            return {"OBJECT_NOT_FOUND", Error.Message, Error.Flag, 4};
        }
        return {"COMMAND_FAILED", Error.Message, {}, 5};
    }

    void RegisterCommandRpc(FJsonRpcRouter& Router, const CommandRegistry& Registry, const FCommandExecutor* Executor)
    {
        static const CommandContext Empty;
        RegisterCommandRpc(Router, Registry, Empty, nullptr, Executor);
    }

    void RegisterCommandRpc(FJsonRpcRouter& Router, const CommandRegistry& Registry, const CommandContext& Context,
                            const TypeRegistry* Types, const FCommandExecutor* Executor)
    {
        std::shared_ptr<FCommandExecutor> ExecutorCopy;
        if (Executor != nullptr && *Executor)
            ExecutorCopy = std::make_shared<FCommandExecutor>(*Executor);

        Router.Add("agent.handshake", [ExecutorCopy](const FJsonValue*) {
            return RunOnExecutor(ExecutorCopy, [] {
                FJsonValue::Object Result;
                Result.emplace("pid", CurrentProcessId());
                Result.emplace("protocol", std::string(CommandRpcProtocolName));
                Result.emplace("schemaVersion", CommandRpcSchemaVersion);
                return std::expected<FJsonValue, FJsonRpcError>(FJsonValue(std::move(Result)));
            });
        });

        Router.Add("agent.ping", [ExecutorCopy](const FJsonValue*) {
            return RunOnExecutor(ExecutorCopy, [] {
                FJsonValue::Object Result;
                Result.emplace("ok", true);
                return std::expected<FJsonValue, FJsonRpcError>(FJsonValue(std::move(Result)));
            });
        });

        Router.Add("commands.list", [ExecutorCopy, &Registry](const FJsonValue* Params) {
            return RunOnExecutor(ExecutorCopy, [&Registry, Params]() -> std::expected<FJsonValue, FJsonRpcError> {
                auto Object = RequireObject(Params);
                if (!Object)
                    return std::unexpected(Object.error());
                if (!Allows(**Object, {"category"}))
                    return std::unexpected(InvalidParams("Invalid params"));
                std::string_view Category;
                if (const auto It = (*Object)->find("category"); It != (*Object)->end())
                {
                    if (!It->second.IsString())
                        return std::unexpected(InvalidParams("Invalid params"));
                    Category = It->second.AsString();
                }
                return Registry.ListJson(Category);
            });
        });

        Router.Add("commands.help", [ExecutorCopy, &Registry](const FJsonValue* Params) {
            return RunOnExecutor(ExecutorCopy, [&Registry, Params]() -> std::expected<FJsonValue, FJsonRpcError> {
                auto Object = RequireObject(Params);
                if (!Object)
                    return std::unexpected(Object.error());
                if (!Allows(**Object, {"category", "name"}))
                    return std::unexpected(InvalidParams("Invalid params"));
                auto Category = RequiredString(**Object, "category");
                if (!Category)
                    return std::unexpected(Category.error());
                auto Name = RequiredString(**Object, "name");
                if (!Name)
                    return std::unexpected(Name.error());
                const Command* Entry = Registry.Find(*Category, *Name);
                if (Entry == nullptr)
                    return std::unexpected(UnknownCommandFailure());
                return Registry.HelpJson(*Entry);
            });
        });

        Router.Add("commands.invoke", [ExecutorCopy, &Registry, &Context](const FJsonValue* Params) {
            return RunOnExecutor(ExecutorCopy, [&Registry, &Context, Params]() -> std::expected<FJsonValue, FJsonRpcError> {
                auto Object = RequireObject(Params);
                if (!Object)
                    return std::unexpected(Object.error());
                if (!Allows(**Object, {"args", "category", "name"}))
                    return std::unexpected(InvalidParams("Invalid params"));
                auto Category = RequiredString(**Object, "category");
                if (!Category)
                    return std::unexpected(Category.error());
                auto Name = RequiredString(**Object, "name");
                if (!Name)
                    return std::unexpected(Name.error());
                static const FJsonValue::Object EmptyArgs;
                const FJsonValue::Object* Args = &EmptyArgs;
                if (const auto It = (*Object)->find("args"); It != (*Object)->end())
                {
                    if (!It->second.IsObject())
                        return std::unexpected(InvalidParams("Invalid params"));
                    Args = &It->second.AsObject();
                }
                if (Registry.Find(*Category, *Name) == nullptr)
                    return std::unexpected(UnknownCommandFailure());
                auto Invoked = Registry.InvokeJson(*Category, *Name, Context, *Args);
                if (!Invoked)
                    return std::unexpected(MakeCommandFailure(FailureFromCommandError(Invoked.error())));
                return std::move(*Invoked);
            });
        });

        Router.Add("commands.schema", [ExecutorCopy, &Registry, Types](const FJsonValue* Params) {
            return RunOnExecutor(ExecutorCopy, [&Registry, Types, Params]() -> std::expected<FJsonValue, FJsonRpcError> {
                auto Object = RequireObject(Params);
                if (!Object)
                    return std::unexpected(Object.error());
                if (!Allows(**Object, {"category", "name"}))
                    return std::unexpected(InvalidParams("Invalid params"));
                auto Category = RequiredString(**Object, "category");
                if (!Category)
                    return std::unexpected(Category.error());
                auto Name = RequiredString(**Object, "name");
                if (!Name)
                    return std::unexpected(Name.error());
                const Command* Entry = Registry.Find(*Category, *Name);
                if (Entry == nullptr)
                    return std::unexpected(UnknownCommandFailure());
                return SchemaFor(*Entry, Types);
            });
        });

        Router.Add("commands.run", [ExecutorCopy, &Registry, &Context](const FJsonValue* Params) {
            return RunOnExecutor(ExecutorCopy, [&Registry, &Context, Params]() -> std::expected<FJsonValue, FJsonRpcError> {
                auto Object = RequireObject(Params);
                if (!Object)
                    return std::unexpected(Object.error());
                if (!Allows(**Object, {"arguments", "stdin"}))
                    return std::unexpected(InvalidParams("Invalid params"));
                const auto ArgumentsIt = (*Object)->find("arguments");
                if (ArgumentsIt == (*Object)->end() || !ArgumentsIt->second.IsArray())
                    return std::unexpected(InvalidParams("Invalid params"));
                std::vector<std::string> Owned;
                Owned.reserve(ArgumentsIt->second.AsArray().size());
                for (const FJsonValue& Item : ArgumentsIt->second.AsArray())
                {
                    if (!Item.IsString())
                        return std::unexpected(InvalidParams("Invalid params"));
                    Owned.push_back(Item.AsString());
                }
                std::vector<std::string_view> Views;
                Views.reserve(Owned.size());
                for (const std::string& Item : Owned)
                    Views.emplace_back(Item);
                std::string Stdin;
                if (const auto StdinIt = (*Object)->find("stdin"); StdinIt != (*Object)->end())
                {
                    if (!StdinIt->second.IsString())
                        return std::unexpected(InvalidParams("Invalid params"));
                    Stdin = StdinIt->second.AsString();
                }
                std::istringstream Input(Stdin);
                std::ostringstream Out;
                std::ostringstream Err;
                const int Exit = Registry.Run(Views, Context, Out, Err, Input);
                FJsonValue::Object Result;
                Result.emplace("exitCode", static_cast<std::int64_t>(Exit));
                Result.emplace("stderr", Err.str());
                Result.emplace("stdout", Out.str());
                return FJsonValue(std::move(Result));
            });
        });
    }
}
