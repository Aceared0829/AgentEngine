#pragma once

#include "Host.h"

#include <quickjs.h>

#include <AgentEngine/Interop/NAPI.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::QuickJS
{
    struct ModuleEntry
    {
        JSModuleDef* Module = nullptr;
        JSValue Exports = JS_UNDEFINED;
        std::vector<std::string> Names;
    };

    struct TimerEntry
    {
        std::uint32_t Id = 0;
        JSValue Callback = JS_UNDEFINED;
        std::vector<JSValue> Args;
        std::chrono::steady_clock::time_point Due{};
        std::chrono::milliseconds Interval{0};
        bool bRepeat = false;
    };

    struct Host::Impl
    {
        explicit Impl(HostOptions InOptions);

        HostOptions Options;
        std::shared_ptr<AgentEngine::FThreadPool> Pool;
        std::shared_ptr<AgentEngine::FLogger> Logger;
        JSRuntime* Runtime = nullptr;
        JSContext* Context = nullptr;
        std::unordered_map<std::string, std::unique_ptr<ModuleEntry>> Modules;
        std::unordered_map<JSModuleDef*, ModuleEntry*> ByModule;
        std::vector<JSValue> PendingModules;
        std::vector<std::pair<std::string, Registry>> Mounted;
        std::unordered_map<std::string, std::string> VirtualModules;
        std::vector<std::filesystem::path> SearchRoots;
        std::vector<napi_env> Envs;
        napi_env Env = nullptr;
        std::uint64_t NextTempId = 1;
        std::unordered_map<std::uint32_t, TimerEntry> Timers;
        std::uint32_t NextTimerId = 1;
        std::string Error;
        bool bError = false;

        void Log(ELogLevel Level, std::string_view Category, std::string_view Message);
        void CheckPendingModules();
        void SetError(std::string Message);
        void SetValueError(JSValue Value, const char* Fallback);
        void SetException();

        void FreeTimer(JSContext* Ctx, TimerEntry& Entry);
        void ClearTimer(JSContext* Ctx, std::uint32_t Id);
        void ClearTimers(JSContext* Ctx);
        std::uint32_t AllocateTimerId();
        std::uint32_t SetTimer(JSContext* Ctx, JSValueConst Callback,
                               std::chrono::milliseconds Delay, bool bRepeat,
                               std::vector<JSValue> Args);
        std::optional<std::chrono::milliseconds> NextTimerDelay() const;
        bool FireDueTimers();
        void InstallTimers(JSContext* Ctx);

        bool EnsureEnv();
        void InstallConsole(JSContext* Ctx);
        bool InitializeRuntime();
        void DestroyRuntimeState();
        bool InstallGlobals();
        bool MountInternal(const std::string& Name, Registry& Source, bool bRemember);
        bool ResetContext();
    };

    Host::Impl* OwnerFromFunctionData(JSContext* Context, JSValue* FunctionData);
    bool NormalizeModuleName(std::string_view Base, std::string_view Spec, std::string& Out);
    extern "C" char* NormalizeModule(JSContext* Ctx, const char* BaseName,
                                     const char* Name, void* Opaque);
    JSModuleDef* LoadModule(JSContext* Ctx, const char* Name, void* Opaque);
    extern "C" int ModuleInit(JSContext* Ctx, JSModuleDef* Module);
    JSValue ConsoleFunction(JSContext* Context, JSValueConst ThisValue, int ArgCount,
                            JSValueConst* Args, int Magic, JSValue* FunctionData);
    JSValue TimerFunction(JSContext* Context, JSValueConst ThisValue, int ArgCount,
                          JSValueConst* Args, int Magic, JSValue* FunctionData);
}
