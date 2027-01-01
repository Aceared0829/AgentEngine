#pragma once

#include <AgentEngine/Core/Async/ThreadPool.h>
#include <AgentEngine/Core/Logging/Log.h>
#include <AgentEngine/Interop/Registry.h>
#include <quickjs.h>

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace AgentEngine::Interop::QuickJS
{
    /** 内嵌宿主配置；线程池、日志器与资源上限均可由宿主注入。 */
    struct HostOptions
    {
        /** 共享线程池；为空时 Host 按 WorkerThreads 创建自有线程池。 */
        std::shared_ptr<AgentEngine::FThreadPool> ThreadPool;
        /** 日志器；为空时 Host 创建自有 FLogger。 */
        std::shared_ptr<AgentEngine::FLogger> Logger;
        /** 可选日志回调；追加到 Logger 的 sink 列表。 */
        AgentEngine::FLogSink LogSink;
        /** 自有线程池的 worker 数；0 表示使用硬件并发度。 */
        std::size_t WorkerThreads = 0;
        /** QuickJS 堆内存上限（字节）；0 表示不设置。 */
        std::size_t MemoryLimitBytes = 0;
        /** QuickJS 最大栈大小（字节）；0 表示不设置。 */
        std::size_t MaxStackSizeBytes = 0;
    };

    /**
     * 轻量内嵌 QuickJS-NG 宿主：创建 Runtime/Context，挂载 Registry 导出的模块，
     * 执行 ESM/脚本，并驱动 QuickJS 微任务、定时器与异步工作完成回调。
     * 每个 Host 拥有独立 Runtime 与按 napi_env 隔离的事件循环。
     */
    class Host
    {
    public:
        struct Impl;

        Host();
        explicit Host(HostOptions Options);
        ~Host();
        Host(const Host&) = delete;
        Host& operator=(const Host&) = delete;

        /** 把 Registry 导出为一个名为 Name 的模块，同时挂到 globalThis.Name 供内嵌测试使用。 */
        bool MountModule(std::string Name, Registry Source);
        /** 注册内存 VFS 模块；Name 使用 POSIX 风格相对路径。 */
        bool RegisterVirtualModule(std::string Name, std::string Source);
        /** 添加本地文件沙箱根目录；加载时拒绝越界路径与越界符号链接。 */
        bool AddSearchRoot(std::string Root);
        /** 以 ES module 方式执行源码；返回是否没有异常（异步工作仍需调用方 Pump）。 */
        bool ExecuteModule(std::string_view Source, std::string_view Name);
        /** 执行一次定时器、异步完成/微任务推进；返回是否处理了事件。 */
        bool Tick();
        /** 反复 Tick 直到没有待处理事件或达到 MaxIterations。 */
        bool Pump(int MaxIterations = 10000);
        void CollectGarbage();
        /** 读取 globalThis 上的字符串；找不到或发生异常时返回空串。 */
        std::string ReadGlobalString(std::string_view Name, bool* bFound = nullptr) const;
        /** 读取 globalThis 上的布尔值；找不到或发生异常时返回 false。 */
        bool ReadGlobalBool(std::string_view Name) const;
        /** 距离下一个定时器到期的毫秒数；没有定时器时返回 nullopt。 */
        [[nodiscard]] std::optional<std::chrono::milliseconds> NextTimerDelay() const;
        /** 销毁当前上下文并重建，再按原顺序重新挂载所有已挂载模块。 */
        bool Reset();
        bool HasError() const;
        std::string LastError() const;

    private:
        std::unique_ptr<Impl> State;
    };
}
