#pragma once

#include <AgentEngine/Interop/Registry.h>
#include <quickjs.h>

#include <memory>
#include <string>
#include <string_view>

namespace AgentEngine::Interop::QuickJS
{
    /**
     * 轻量内嵌 QuickJS-NG 宿主：创建 Runtime/Context，挂载 Registry 导出的模块，
     * 执行 ESM/脚本，并驱动 QuickJS 微任务与 ScriptDispatcher/异步工作完成回调。
     */
    class Host
    {
    public:
        struct Impl;

        Host();
        ~Host();
        Host(const Host&) = delete;
        Host& operator=(const Host&) = delete;

        /** 把 Registry 导出为一个名为 Name 的模块，同时挂到 globalThis.Name 供内嵌测试使用。 */
        bool MountModule(std::string Name, Registry Source);
        /** 以 ES module 方式执行源码；返回是否没有异常（异步工作仍需调用方 Pump）。 */
        bool ExecuteModule(std::string_view Source, std::string_view Name);
        /** 执行一次异步完成/微任务推进；返回是否处理了事件。 */
        bool Tick();
        /** 反复 Tick 直到没有待处理事件或达到 MaxIterations。 */
        bool Pump(int MaxIterations = 10000);
        void CollectGarbage();
        /** 读取 globalThis 上的字符串；找不到或发生异常时返回空串。 */
        std::string ReadGlobalString(std::string_view Name, bool* bFound = nullptr) const;
        /** 读取 globalThis 上的布尔值；找不到或发生异常时返回 false。 */
        bool ReadGlobalBool(std::string_view Name) const;
        bool HasError() const;
        std::string LastError() const;

    private:
        std::unique_ptr<Impl> State;
    };
}
