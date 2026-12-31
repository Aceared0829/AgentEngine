#include "Host.h"

#include <AgentEngine/Interop/NAPI.h>
#include "Shim.h"

#include <cstring>
#include <memory>
#include <stdexcept>
#include <mutex>
#include <string>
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

    struct Host::Impl
    {
        JSRuntime* Runtime = nullptr;
        JSContext* Context = nullptr;
        std::unordered_map<std::string, std::unique_ptr<ModuleEntry>> Modules;
        std::unordered_map<JSModuleDef*, ModuleEntry*> ByModule;
        std::vector<JSValue> PendingModules;
        std::string Error;
        bool bError = false;

        void CheckPendingModules()
        {
            if (!Context || PendingModules.empty())
                return;
            for (auto It = PendingModules.begin(); It != PendingModules.end();)
            {
                JSPromiseStateEnum PromiseState = JS_PromiseState(Context, *It);
                if (PromiseState == JS_PROMISE_PENDING)
                {
                    ++It;
                    continue;
                }
                if (PromiseState == JS_PROMISE_REJECTED)
                {
                    JS_PromiseMarkAsHandled(Context, *It);
                    JSValue Reason = JS_PromiseResult(Context, *It);
                    SetValueError(Reason, "QuickJS module promise rejected");
                    JS_FreeValue(Context, Reason);
                }
                JS_FreeValue(Context, *It);
                It = PendingModules.erase(It);
            }
        }

        void SetError(std::string Message)
        {
            Error = std::move(Message);
            bError = true;
        }

        void SetValueError(JSValue Value, const char* Fallback)
        {
            const char* Text = JS_ToCString(Context, Value);
            SetError(Text && Text[0] != '\0' ? std::string(Text) : std::string(Fallback));
            if (Text)
                JS_FreeCString(Context, Text);
        }

        void SetException()
        {
            JSValue Exception = JS_GetException(Context);
            SetValueError(Exception, "QuickJS exception");
            JS_FreeValue(Context, Exception);
        }
    };

    namespace
    {
        std::mutex ModuleOwnerMutex;
        std::unordered_map<JSModuleDef*, Host::Impl*> ModuleOwners;
        thread_local Host::Impl* PendingHost = nullptr;
        thread_local Registry* PendingRegistry = nullptr;

        extern "C" int ModuleInit(JSContext* Ctx, JSModuleDef* Module)
        {
            Host::Impl* Owner = nullptr;
            {
                std::lock_guard Lock(ModuleOwnerMutex);
                auto It = ModuleOwners.find(Module);
                if (It != ModuleOwners.end())
                    Owner = It->second;
            }
            if (!Owner)
                return -1;
            auto EntryIt = Owner->ByModule.find(Module);
            if (EntryIt == Owner->ByModule.end())
                return -1;
            ModuleEntry* Entry = EntryIt->second;
            for (const std::string& Name : Entry->Names)
            {
                JSValue Value = JS_GetPropertyStr(Ctx, Entry->Exports, Name.c_str());
                if (JS_IsException(Value))
                    return -1;
                if (JS_SetModuleExport(Ctx, Module, Name.c_str(), Value) < 0)
                    return -1;
            }
            return 0;
        }

        extern "C" napi_value InitAddon(napi_env Env, napi_value Exports)
        {
            if (PendingHost && PendingRegistry)
            {
                if (auto Status = AgentEngine::Interop::Export(*PendingRegistry, Env, &Exports); !Status)
                    PendingHost->SetError(Status.error());
            }
            return Exports;
        }

        JSModuleDef* LoadModule(JSContext*, const char* Name, void* Opaque)
        {
            auto* Owner = static_cast<Host::Impl*>(Opaque);
            if (!Owner || !Name)
                return nullptr;
            auto It = Owner->Modules.find(Name);
            return It == Owner->Modules.end() ? nullptr : It->second->Module;
        }
    }

    Host::Host()
        : State(std::make_unique<Impl>())
    {
        State->Runtime = JS_NewRuntime();
        if (!State->Runtime)
            throw std::runtime_error("JS_NewRuntime failed");
        State->Context = JS_NewContext(State->Runtime);
        if (!State->Context)
        {
            JS_FreeRuntime(State->Runtime);
            State->Runtime = nullptr;
            throw std::runtime_error("JS_NewContext failed");
        }
        JS_SetModuleLoaderFunc(State->Runtime, nullptr, &LoadModule, State.get());
        // QuickJS-NG 可能没有显式资源管理符号；为 dispose/Symbol.dispose 提供稳定符号。
        const char* Setup =
            "if (typeof Symbol.dispose === 'undefined') "
            "{ Object.defineProperty(Symbol, 'dispose', "
            "{ value: Symbol.for('Symbol.dispose'), configurable: true }); }";
        JSValue Result = JS_Eval(State->Context, Setup, std::strlen(Setup), "<setup>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(Result))
            State->SetException();
        JS_FreeValue(State->Context, Result);
    }

    Host::~Host()
    {
        if (!State || !State->Context)
        {
            if (State && State->Runtime)
                JS_FreeRuntime(State->Runtime);
            return;
        }
        ShutdownPending();
        {
            std::lock_guard Lock(ModuleOwnerMutex);
            for (auto& [Name, Entry] : State->Modules)
                if (Entry->Module)
                    ModuleOwners.erase(Entry->Module);
        }
        for (JSValue Pending : State->PendingModules)
            JS_FreeValue(State->Context, Pending);
        State->PendingModules.clear();
        for (auto& [Name, Entry] : State->Modules)
            JS_FreeValue(State->Context, Entry->Exports);
        State->Modules.clear();
        State->ByModule.clear();
        JS_FreeContext(State->Context);
        JS_FreeRuntime(State->Runtime);
        State->Context = nullptr;
        State->Runtime = nullptr;
    }

    bool Host::MountModule(std::string Name, Registry Source)
    {
        State->Error.clear();
        State->bError = false;
        if (State->Modules.find(Name) != State->Modules.end())
        {
            State->SetError("Module already mounted: " + Name);
            return false;
        }
        PendingHost = State.get();
        PendingRegistry = &Source;
        JSValue Exports = JS_NewNapiAddon(State->Context, &InitAddon);
        PendingHost = nullptr;
        PendingRegistry = nullptr;
        if (JS_IsException(Exports))
        {
            State->SetException();
            return false;
        }
        if (State->bError)
        {
            JS_FreeValue(State->Context, Exports);
            return false;
        }
        auto Entry = std::make_unique<ModuleEntry>();
        Entry->Exports = Exports;
        JSPropertyEnum* Properties = nullptr;
        uint32_t Count = 0;
        if (JS_GetOwnPropertyNames(State->Context, &Properties, &Count, Exports, JS_GPN_STRING_MASK) < 0)
        {
            State->SetException();
            JS_FreeValue(State->Context, Exports);
            return false;
        }
        for (uint32_t Index = 0; Index < Count; ++Index)
        {
            const char* Text = JS_AtomToCString(State->Context, Properties[Index].atom);
            if (Text)
                Entry->Names.emplace_back(Text);
            if (Text)
                JS_FreeCString(State->Context, Text);
        }
        JS_FreePropertyEnum(State->Context, Properties, Count);
        JSModuleDef* Module = JS_NewCModule(State->Context, Name.c_str(), &ModuleInit);
        if (!Module)
        {
            State->SetException();
            JS_FreeValue(State->Context, Exports);
            return false;
        }
        for (const std::string& ExportName : Entry->Names)
            JS_AddModuleExport(State->Context, Module, ExportName.c_str());
        Entry->Module = Module;
        ModuleEntry* RawEntry = Entry.get();
        State->ByModule.emplace(Module, RawEntry);
        State->Modules.emplace(Name, std::move(Entry));
        {
            std::lock_guard Lock(ModuleOwnerMutex);
            ModuleOwners.emplace(Module, State.get());
        }
        JSValue Global = JS_GetGlobalObject(State->Context);
        JS_SetPropertyStr(State->Context, Global, Name.c_str(), JS_DupValue(State->Context, Exports));
        JS_FreeValue(State->Context, Global);
        return true;
    }

    bool Host::ExecuteModule(std::string_view Source, std::string_view Name)
    {
        State->Error.clear();
        State->bError = false;
        std::string Code(Source);
        std::string Filename(Name);
        JSValue Result = JS_Eval(State->Context, Code.data(), Code.size(), Filename.c_str(), JS_EVAL_TYPE_MODULE);
        if (JS_IsException(Result))
        {
            State->SetException();
            return false;
        }
        Pump();
        if (JS_IsPromise(Result))
        {
            JSPromiseStateEnum PromiseState = JS_PromiseState(State->Context, Result);
            if (PromiseState == JS_PROMISE_REJECTED)
            {
                JS_PromiseMarkAsHandled(State->Context, Result);
                JSValue Reason = JS_PromiseResult(State->Context, Result);
                State->SetValueError(Reason, "QuickJS module promise rejected");
                JS_FreeValue(State->Context, Reason);
                JS_FreeValue(State->Context, Result);
                return false;
            }
            if (PromiseState == JS_PROMISE_PENDING)
            {
                // 延迟求值的顶层 await 模块可能稍后拒绝，保留 Promise 并在后续 Tick/Pump 中持续检查。
                State->PendingModules.push_back(Result);
                return !State->bError;
            }
        }
        JS_FreeValue(State->Context, Result);
        return !State->bError;
    }

    bool Host::Tick()
    {
        bool bWork = AgentEngine::Interop::QuickJS::PumpPending();
        JSContext* JobContext = nullptr;
        int Status = JS_ExecutePendingJob(State->Runtime, &JobContext);
        if (Status < 0)
        {
            State->SetException();
            State->CheckPendingModules();
            return true;
        }
        State->CheckPendingModules();
        return bWork || Status > 0;
    }

    bool Host::Pump(int MaxIterations)
    {
        bool bWork = false;
        for (int Iteration = 0; Iteration < MaxIterations; ++Iteration)
        {
            if (!Tick())
                break;
            bWork = true;
        }
        return bWork;
    }

    void Host::CollectGarbage()
    {
        if (State->Runtime)
            JS_RunGC(State->Runtime);
    }

    std::string Host::ReadGlobalString(std::string_view Name, bool* bFound) const
    {
        if (bFound)
            *bFound = false;
        if (!State || !State->Context)
            return {};
        JSValue Global = JS_GetGlobalObject(State->Context);
        const std::string Key(Name);
        JSValue Value = JS_GetPropertyStr(State->Context, Global, Key.c_str());
        JS_FreeValue(State->Context, Global);
        if (JS_IsException(Value))
        {
            State->SetException();
            return {};
        }
        if (JS_IsUndefined(Value))
        {
            JS_FreeValue(State->Context, Value);
            return {};
        }
        const char* Text = JS_ToCString(State->Context, Value);
        if (!Text)
        {
            State->SetException();
            JS_FreeValue(State->Context, Value);
            return {};
        }
        std::string Result = Text;
        JS_FreeCString(State->Context, Text);
        JS_FreeValue(State->Context, Value);
        if (bFound)
            *bFound = true;
        return Result;
    }

    bool Host::ReadGlobalBool(std::string_view Name) const
    {
        if (!State || !State->Context)
            return false;
        JSValue Global = JS_GetGlobalObject(State->Context);
        const std::string Key(Name);
        JSValue Value = JS_GetPropertyStr(State->Context, Global, Key.c_str());
        JS_FreeValue(State->Context, Global);
        if (JS_IsException(Value))
        {
            State->SetException();
            return false;
        }
        const int Result = JS_ToBool(State->Context, Value);
        if (Result < 0)
            State->SetException();
        JS_FreeValue(State->Context, Value);
        return Result > 0;
    }

    bool Host::HasError() const { return State && State->bError; }

    std::string Host::LastError() const { return State ? State->Error : std::string(); }
}
