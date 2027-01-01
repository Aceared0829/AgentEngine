#include <AgentEngine/Core/Logging/Log.h>

#include <cstdio>
#include <ctime>
#include <exception>
#include <utility>

namespace AgentEngine
{
    namespace
    {
        void WriteStderr(const FLogRecord& Record) noexcept
        {
            const std::time_t Time = std::chrono::system_clock::to_time_t(Record.Timestamp);
            std::tm Local{};
#if defined(_WIN32)
            localtime_s(&Local, &Time);
#else
            localtime_r(&Time, &Local);
#endif
            char TimeText[32]{};
            if (std::strftime(TimeText, sizeof(TimeText), "%Y-%m-%d %H:%M:%S", &Local) == 0)
                TimeText[0] = '\0';
            const char* Category = Record.Category.empty() ? "-" : Record.Category.c_str();
            std::fprintf(stderr, "[%s][%s][%s] %s\n", TimeText, ToString(Record.Level), Category,
                         Record.Message.c_str());
        }
    }

    const char* ToString(ELogLevel Level) noexcept
    {
        switch (Level)
        {
            case ELogLevel::Trace: return "TRACE";
            case ELogLevel::Debug: return "DEBUG";
            case ELogLevel::Info: return "INFO";
            case ELogLevel::Warn: return "WARN";
            case ELogLevel::Error: return "ERROR";
            case ELogLevel::Critical: return "CRITICAL";
        }
        return "UNKNOWN";
    }

    FLogger::FLogger()
    {
        Sinks.emplace_back([](const FLogRecord& Record) { WriteStderr(Record); });
    }

    FLogger::FLogger(ELogLevel InMinimumLevel)
        : Minimum(InMinimumLevel)
    {
        Sinks.emplace_back([](const FLogRecord& Record) { WriteStderr(Record); });
    }

    void FLogger::SetMinimumLevel(ELogLevel InMinimumLevel) noexcept
    {
        std::lock_guard Lock(Mutex);
        Minimum = InMinimumLevel;
    }

    ELogLevel FLogger::MinimumLevel() const noexcept
    {
        std::lock_guard Lock(Mutex);
        return Minimum;
    }

    void FLogger::AddSink(FLogSink Sink)
    {
        if (!Sink)
            return;
        std::lock_guard Lock(Mutex);
        Sinks.push_back(std::move(Sink));
    }

    void FLogger::ClearSinks()
    {
        std::lock_guard Lock(Mutex);
        Sinks.clear();
    }

    void FLogger::Log(ELogLevel Level, std::string_view Category, std::string_view Message)
    {
        FLogRecord Record;
        Record.Level = Level;
        Record.Category.assign(Category);
        Record.Message.assign(Message);
        Record.Timestamp = std::chrono::system_clock::now();
        Record.Thread = std::this_thread::get_id();

        std::vector<FLogSink> LocalSinks;
        {
            std::lock_guard Lock(Mutex);
            if (static_cast<std::uint8_t>(Level) < static_cast<std::uint8_t>(Minimum))
                return;
            LocalSinks = Sinks;
        }

        for (const auto& Sink : LocalSinks)
        {
            try
            {
                Sink(Record);
            }
            catch (...)
            {
                std::fprintf(stderr, "FLogger sink threw while handling level %s\n", ToString(Level));
            }
        }
    }

    FLogger& FLogger::Default()
    {
        static FLogger Instance;
        return Instance;
    }
}
