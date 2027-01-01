#include <AgentEngine/Core/Logging/Log.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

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
}

int main()
{
    using namespace AgentEngine;

    Expect(std::string(ToString(ELogLevel::Info)) == "INFO", "level names are stable");
    Expect(std::string(ToString(ELogLevel::Critical)) == "CRITICAL", "critical level name");

    {
        FLogger Logger(ELogLevel::Warn);
        std::vector<FLogRecord> Records;
        Logger.AddSink([&](const FLogRecord& Record) { Records.push_back(Record); });
        Logger.Log(ELogLevel::Info, "Test", "filtered");
        Expect(Records.empty(), "minimum level filters lower severity records");
        Logger.Log(ELogLevel::Warn, "Test", "kept");
        Expect(Records.size() == 1, "matching severity is delivered");
        Expect(Records[0].Category == "Test" && Records[0].Message == "kept", "record fields preserved");
        Logger.Log(ELogLevel::Error, "Other", "also kept");
        Expect(Records.size() == 2, "multiple levels above minimum are delivered");
    }

    {
        FLogger Logger(ELogLevel::Trace);
        int Calls = 0;
        Logger.AddSink([](const FLogRecord&) { throw std::runtime_error("expected sink failure"); });
        Logger.AddSink([&](const FLogRecord&) { ++Calls; });
        Logger.Log(ELogLevel::Info, "Sink", "message");
        Expect(Calls == 1, "sink exception does not block later sinks");
        Logger.ClearSinks();
        Logger.Log(ELogLevel::Error, "Sink", "no sinks");
        Expect(Logger.MinimumLevel() == ELogLevel::Trace, "minimum level getter");
    }

    {
        FLogger Logger(ELogLevel::Debug);
        int Count = 0;
        Logger.AddSink([&](const FLogRecord&) { ++Count; });
        Logger.Log(ELogLevel::Debug, "", "");
        Expect(Count == 1, "empty category/message is allowed");
    }

    return Failures == 0 ? 0 : 1;
}
