#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace AgentEngine
{
    enum class ELogLevel : std::uint8_t
    {
        Trace = 0,
        Debug,
        Info,
        Warn,
        Error,
        Critical,
    };

    struct FLogRecord
    {
        ELogLevel Level = ELogLevel::Info;
        std::string Category;
        std::string Message;
        std::chrono::system_clock::time_point Timestamp{};
        std::thread::id Thread{};
    };

    using FLogSink = std::function<void(const FLogRecord&)>;

    [[nodiscard]] const char* ToString(ELogLevel Level) noexcept;

    /**
     * 线程安全日志器。默认带一个 stderr sink；sink 在锁外依次分发，
     * 单个 sink 的异常会被隔离并回退到 stderr，不会阻断其他 sink。
     */
    class FLogger
    {
    public:
        FLogger();
        explicit FLogger(ELogLevel InMinimumLevel);
        ~FLogger() = default;

        FLogger(const FLogger&) = delete;
        FLogger& operator=(const FLogger&) = delete;

        void SetMinimumLevel(ELogLevel InMinimumLevel) noexcept;
        [[nodiscard]] ELogLevel MinimumLevel() const noexcept;

        void AddSink(FLogSink Sink);
        void ClearSinks();

        void Log(ELogLevel Level, std::string_view Category, std::string_view Message);

        static FLogger& Default();

    private:
        mutable std::mutex Mutex;
        ELogLevel Minimum = ELogLevel::Info;
        std::vector<FLogSink> Sinks;
    };
}
