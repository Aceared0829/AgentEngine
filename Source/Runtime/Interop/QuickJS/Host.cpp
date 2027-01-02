#include "HostInternal.h"

#include "Shim.h"

#include <cstring>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace AgentEngine::Interop::QuickJS
{
    namespace
    {
        thread_local Host::Impl* PendingHost = nullptr;

        extern "C" napi_value HostEnvInit(napi_env Env, napi_value Exports)
        {
            if (PendingHost)
                PendingHost->Env = Env;
            return Exports;
        }
    }

    Host::Impl::Impl(HostOptions InOptions)
        : Options(std::move(InOptions))
    {
        Pool = Options.ThreadPool ? Options.ThreadPool
                                  : std::make_shared<AgentEngine::FThreadPool>(Options.WorkerThreads);
        // 外部共享 Logger 不追加任何 sink：LogSink 由 Log() 按同一最低级别过滤后直接分发，
        // 避免 Host 构造/析构永久改变调用方共享的日志器。
        if (!Options.Logger)
        {
            Logger = std::make_shared<AgentEngine::FLogger>();
            if (Options.LogSink)
                Logger->AddSink(Options.LogSink);
        }
    }

    void Host::Impl::SetError(std::string Message)
    {
        Error = std::move(Message);
        bError = true;
    }

    void Host::Impl::SetValueError(JSValue Value, const char* Fallback)
    {
        const char* Text = JS_ToCString(Context, Value);
        std::string Message;
        if (Text && Text[0] != '\0')
            Message = Text;
        else
            Message = Fallback;
        if (Text)
            JS_FreeCString(Context, Text);
        else
            JS_FreeValue(Context, JS_GetException(Context));

        if (!JS_IsObject(Value))
        {
            SetError(std::move(Message));
            return;
        }
        JSValue Stack = JS_GetPropertyStr(Context, Value, "stack");
        if (JS_IsException(Stack))
        {
            JS_FreeValue(Context, JS_GetException(Context));
            SetError(std::move(Message));
            return;
        }
        if (!JS_IsUndefined(Stack) && !JS_IsNull(Stack))
        {
            const char* StackText = JS_ToCString(Context, Stack);
            if (StackText)
            {
                if (StackText[0] != '\0')
                {
                    if (!Message.empty() && Message.back() != '\n')
                        Message.push_back('\n');
                    Message += StackText;
                }
                JS_FreeCString(Context, StackText);
            }
            else
                JS_FreeValue(Context, JS_GetException(Context));
        }
        JS_FreeValue(Context, Stack);
        SetError(std::move(Message));
    }

    void Host::Impl::SetException()
    {
        JSValue Exception = JS_GetException(Context);
        SetValueError(Exception, "QuickJS exception");
        JS_FreeValue(Context, Exception);
    }

    bool Host::Impl::InitializeRuntime()
    {
        Runtime = JS_NewRuntime();
        if (!Runtime)
        {
            SetError("JS_NewRuntime failed");
            return false;
        }
        if (Options.MemoryLimitBytes)
            JS_SetMemoryLimit(Runtime, Options.MemoryLimitBytes);
        if (Options.MaxStackSizeBytes)
            JS_SetMaxStackSize(Runtime, Options.MaxStackSizeBytes);
        JS_SetModuleLoaderFunc(Runtime, &NormalizeModule, &LoadModule, this);
        Context = JS_NewContext(Runtime);
        if (!Context)
        {
            SetError("JS_NewContext failed");
            JS_FreeRuntime(Runtime);
            Runtime = nullptr;
            return false;
        }
        if (!InstallGlobals())
        {
            JS_FreeContext(Context);
            Context = nullptr;
            JS_FreeRuntime(Runtime);
            Runtime = nullptr;
            return false;
        }
        return true;
    }

    void Host::Impl::DestroyRuntimeState()
    {
        if (Context)
        {
            ClearTimers(Context);
            for (napi_env BoundEnv : Envs)
                AgentEngine::Interop::CancelBridgedAsync(BoundEnv);
            for (napi_env BoundEnv : Envs)
                ShutdownEnv(BoundEnv);
            Envs.clear();
            Env = nullptr;
            for (JSValue Pending : PendingModules)
                JS_FreeValue(Context, Pending);
            PendingModules.clear();
            for (auto& [Name, Entry] : Modules)
                if (Entry)
                    JS_FreeValue(Context, Entry->Exports);
            Modules.clear();
            ByModule.clear();
            JS_FreeContext(Context);
            Context = nullptr;
        }
        if (Runtime)
        {
            JS_FreeRuntime(Runtime);
            Runtime = nullptr;
        }
    }

    bool Host::Impl::InstallGlobals()
    {
        const char* Setup =
            "if (typeof Symbol.dispose === 'undefined') "
            "{ Object.defineProperty(Symbol, 'dispose', "
            "{ value: Symbol.for('Symbol.dispose'), configurable: true }); }";
        JSValue Result = JS_Eval(Context, Setup, std::strlen(Setup), "<setup>",
                                 JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(Result))
        {
            SetException();
            JS_FreeValue(Context, Result);
            return false;
        }
        JS_FreeValue(Context, Result);
        InstallConsole(Context);
        InstallTimers(Context);
        return true;
    }

    bool Host::Impl::EnsureEnv()
    {
        if (Env)
            return true;
        PendingHost = this;
        JSValue Exports = JS_NewNapiAddon(Context, &HostEnvInit);
        PendingHost = nullptr;
        if (JS_IsException(Exports))
        {
            SetException();
            JS_FreeValue(Context, Exports);
            return false;
        }
        JS_FreeValue(Context, Exports);
        if (!Env)
        {
            SetError("QuickJS N-API environment was not created");
            return false;
        }
        AttachEnvThreadPool(Env, Pool);
        Envs.push_back(Env);
        return true;
    }

    bool Host::Impl::MountInternal(const std::string& Name, Registry& Source, bool bRemember)
    {
        Error.clear();
        bError = false;
        std::string Normalized;
        if (!NormalizeModuleName("", Name, Normalized))
        {
            SetError("Invalid module name: " + Name);
            return false;
        }
        if (Modules.find(Normalized) != Modules.end())
        {
            SetError("Module already mounted: " + Normalized);
            return false;
        }

        if (!EnsureEnv())
            return false;
        napi_handle_scope Scope = nullptr;
        if (napi_open_handle_scope(Env, &Scope) != napi_ok)
        {
            SetError("napi_open_handle_scope failed while mounting module " + Normalized);
            return false;
        }
        const auto CloseScope = [&]()
        {
            if (Scope)
                napi_close_handle_scope(Env, Scope);
            Scope = nullptr;
        };
        napi_value NativeExports = nullptr;
        if (napi_create_object(Env, &NativeExports) != napi_ok)
        {
            CloseScope();
            SetError("napi_create_object failed while mounting module " + Normalized);
            return false;
        }
        if (auto Status = AgentEngine::Interop::Export(Source, Env, &NativeExports); !Status)
        {
            CloseScope();
            SetError(Status.error());
            JSValue Exception = JS_GetException(Context);
            if (!JS_IsException(Exception) && !JS_IsUndefined(Exception))
                SetValueError(Exception, Status.error().c_str());
            JS_FreeValue(Context, Exception);
            return false;
        }
        const std::string TempName = "__agent_export_" + std::to_string(NextTempId++);
        napi_value NativeGlobal = nullptr;
        if (napi_get_global(Env, &NativeGlobal) != napi_ok ||
            napi_set_named_property(Env, NativeGlobal, TempName.c_str(), NativeExports) != napi_ok)
        {
            CloseScope();
            SetError("Failed to bridge module exports to QuickJS");
            return false;
        }
        JSValue GlobalValue = JS_GetGlobalObject(Context);
        JSValue Exports = JS_GetPropertyStr(Context, GlobalValue, TempName.c_str());
        JSAtom TempAtom = JS_NewAtom(Context, TempName.c_str());
        JS_DeleteProperty(Context, GlobalValue, TempAtom, 0);
        JS_FreeAtom(Context, TempAtom);
        JS_FreeValue(Context, GlobalValue);
        CloseScope();
        if (JS_IsException(Exports))
        {
            SetException();
            return false;
        }

        auto Entry = std::make_unique<ModuleEntry>();
        Entry->Exports = Exports;
        JSPropertyEnum* Properties = nullptr;
        std::uint32_t Count = 0;
        if (JS_GetOwnPropertyNames(Context, &Properties, &Count, Exports, JS_GPN_STRING_MASK) < 0)
        {
            SetException();
            JS_FreeValue(Context, Exports);
            return false;
        }
        for (std::uint32_t Index = 0; Index < Count; ++Index)
        {
            const char* Text = JS_AtomToCString(Context, Properties[Index].atom);
            if (Text)
                Entry->Names.emplace_back(Text);
            if (Text)
                JS_FreeCString(Context, Text);
        }
        JS_FreePropertyEnum(Context, Properties, Count);

        JSModuleDef* Module = JS_NewCModule(Context, Normalized.c_str(), &ModuleInit);
        if (!Module)
        {
            SetException();
            JS_FreeValue(Context, Exports);
            return false;
        }
        JSValue OwnerValue = JS_NewBigInt64(
            Context, static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(this)));
        if (JS_IsException(OwnerValue))
        {
            SetException();
            JS_FreeValue(Context, Exports);
            return false;
        }
        JS_SetModulePrivateValue(Context, Module, OwnerValue);
        for (const std::string& ExportName : Entry->Names)
        {
            if (JS_AddModuleExport(Context, Module, ExportName.c_str()) < 0)
            {
                SetException();
                JS_FreeValue(Context, Exports);
                return false;
            }
        }

        Entry->Module = Module;
        ModuleEntry* RawEntry = Entry.get();
        ByModule.emplace(Module, RawEntry);
        Modules.emplace(Normalized, std::move(Entry));
        if (bRemember)
            Mounted.emplace_back(Normalized, Source);

        JSValue Global = JS_GetGlobalObject(Context);
        JS_SetPropertyStr(Context, Global, Normalized.c_str(), JS_DupValue(Context, Exports));
        JS_FreeValue(Context, Global);
        return true;
    }

    bool Host::Impl::ResetContext()
    {
        Error.clear();
        bError = false;
        // 重建 Runtime，避免旧 Context 遗留的 job 在下一次 Tick 中被执行。
        DestroyRuntimeState();
        NextTimerId = 1;
        NextTempId = 1;
        if (!InitializeRuntime())
            return false;
        for (auto& [Name, Source] : Mounted)
        {
            if (!MountInternal(Name, Source, false))
                return false;
        }
        return true;
    }

    Host::Host()
        : Host(HostOptions{})
    {
    }

    Host::Host(HostOptions Options)
        : State(std::make_unique<Impl>(std::move(Options)))
    {
        if (!State->InitializeRuntime())
        {
            const std::string Error = State->Error;
            State.reset();
            throw std::runtime_error(Error.empty() ? "QuickJS initialization failed" : Error);
        }
    }

    Host::~Host()
    {
        if (State)
            State->DestroyRuntimeState();
    }

    bool Host::MountModule(std::string Name, Registry Source)
    {
        if (!State || !State->Context)
            return false;
        return State->MountInternal(Name, Source, true);
    }

    bool Host::ExecuteModule(std::string_view Source, std::string_view Name)
    {
        if (!State || !State->Context)
            return false;
        State->Error.clear();
        State->bError = false;
        std::string Code(Source);
        std::string Filename(Name);
        JSValue Result = JS_Eval(State->Context, Code.data(), Code.size(), Filename.c_str(),
                                 JS_EVAL_TYPE_MODULE);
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
                State->PendingModules.push_back(Result);
                return !State->bError;
            }
        }
        JS_FreeValue(State->Context, Result);
        return !State->bError;
    }

    bool Host::Tick()
    {
        if (!State || !State->Context || !State->Runtime)
            return false;
        bool bWork = State->FireDueTimers();
        for (napi_env Env : State->Envs)
            bWork = PumpEnv(Env) || bWork;
        JSContext* JobContext = nullptr;
        const int Status = JS_ExecutePendingJob(State->Runtime, &JobContext);
        if (Status < 0)
        {
            State->SetException();
            if (!State->PendingModules.empty())
                State->CheckPendingModules();
            return true;
        }
        if (!State->PendingModules.empty())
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
        if (State && State->Runtime)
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

    std::optional<std::chrono::milliseconds> Host::NextTimerDelay() const
    {
        return State ? State->NextTimerDelay() : std::nullopt;
    }

    bool Host::Reset()
    {
        if (!State || !State->Context)
            return false;
        return State->ResetContext();
    }

    bool Host::HasError() const { return State && State->bError; }

    std::string Host::LastError() const { return State ? State->Error : std::string(); }
}
