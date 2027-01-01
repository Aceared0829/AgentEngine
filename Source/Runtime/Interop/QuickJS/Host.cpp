#include "Host.h"

#include <quickjs.h>

#include <AgentEngine/Interop/NAPI.h>
#include "Shim.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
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

    namespace
    {
        struct TimerEntry
        {
            std::uint32_t Id = 0;
            JSValue Callback = JS_UNDEFINED;
            std::vector<JSValue> Args;
            std::chrono::steady_clock::time_point Due{};
            std::chrono::milliseconds Interval{0};
            bool bRepeat = false;
        };

        extern "C" napi_value HostEnvInit(napi_env Env, napi_value Exports);
        extern "C" char* NormalizeModule(JSContext* Ctx, const char* BaseName,
                                         const char* Name, void* Opaque);
        JSModuleDef* LoadModule(JSContext* Ctx, const char* Name, void* Opaque);

        bool NormalizeModuleName(std::string_view Base, std::string_view Spec, std::string& Out)
        {
            if (Spec.empty())
                return false;
            if (Spec.front() == '/')
                return false;
            for (char Character : Spec)
                if (Character == '\\' || Character == ':' || Character == '\0')
                    return false;

            std::string Combined;
            const bool bRelative = Spec == "." || Spec == ".." ||
                                   Spec.starts_with("./") || Spec.starts_with("../");
            if (bRelative)
            {
                const auto Slash = Base.find_last_of('/');
                const std::string_view BaseDirectory =
                    Slash == std::string_view::npos ? std::string_view{} : Base.substr(0, Slash);
                Combined.reserve(BaseDirectory.size() + 1 + Spec.size());
                if (!BaseDirectory.empty())
                {
                    Combined.append(BaseDirectory);
                    Combined.push_back('/');
                }
                Combined.append(Spec);
            }
            else
                Combined.assign(Spec);

            std::vector<std::string_view> Parts;
            std::size_t Start = 0;
            while (Start <= Combined.size())
            {
                const auto End = Combined.find('/', Start);
                const std::string_view Part = End == std::string::npos
                    ? std::string_view(Combined).substr(Start)
                    : std::string_view(Combined).substr(Start, End - Start);
                if (!Part.empty() && Part != ".")
                {
                    if (Part == "..")
                    {
                        if (Parts.empty())
                            return false;
                        Parts.pop_back();
                    }
                    else
                        Parts.push_back(Part);
                }
                if (End == std::string::npos)
                    break;
                Start = End + 1;
            }
            if (Parts.empty())
                return false;

            Out.clear();
            for (std::size_t Index = 0; Index < Parts.size(); ++Index)
            {
                if (Index != 0)
                    Out.push_back('/');
                Out.append(Parts[Index]);
            }
            return true;
        }

        JSModuleDef* EvaluateModuleSource(JSContext* Context, const std::string& Name,
                                          std::string_view Source)
        {
            JSValue Result = JS_Eval(Context, Source.data(), Source.size(), Name.c_str(),
                                     JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            if (JS_IsException(Result))
                return nullptr;
            if (!JS_IsModule(Result))
            {
                JS_FreeValue(Context, Result);
                JS_ThrowTypeError(Context, "module source '%s' did not compile to a module",
                                  Name.c_str());
                return nullptr;
            }
            JSModuleDef* Module = static_cast<JSModuleDef*>(JS_VALUE_GET_PTR(Result));
            JS_FreeValue(Context, Result);
            return Module;
        }

        Host::Impl* OwnerFromFunctionData(JSContext* Context, JSValue* FunctionData)
        {
            if (!FunctionData)
                return nullptr;
            std::int64_t Raw = 0;
            if (JS_ToBigInt64(Context, &Raw, FunctionData[0]) < 0)
            {
                JS_FreeValue(Context, JS_GetException(Context));
                return nullptr;
            }
            return reinterpret_cast<Host::Impl*>(static_cast<std::uintptr_t>(Raw));
        }

        JSValue ConsoleFunction(JSContext* Context, JSValueConst, int ArgCount,
                                JSValueConst* Args, int Magic, JSValue* FunctionData);
        JSValue TimerFunction(JSContext* Context, JSValueConst, int ArgCount,
                              JSValueConst* Args, int Magic, JSValue* FunctionData);
    }

    struct Host::Impl
    {
        explicit Impl(HostOptions InOptions)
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

        void Log(ELogLevel Level, std::string_view Category, std::string_view Message)
        {
            if (Options.Logger)
            {
                Options.Logger->Log(Level, Category, Message);
                if (Options.LogSink &&
                    static_cast<std::uint8_t>(Level) >=
                        static_cast<std::uint8_t>(Options.Logger->MinimumLevel()))
                {
                    FLogRecord Record;
                    Record.Level = Level;
                    Record.Category.assign(Category);
                    Record.Message.assign(Message);
                    Record.Timestamp = std::chrono::system_clock::now();
                    Record.Thread = std::this_thread::get_id();
                    try
                    {
                        Options.LogSink(Record);
                    }
                    catch (...)
                    {
                        std::fprintf(stderr, "FLogger sink threw while handling level %s\n",
                                     ToString(Level));
                    }
                }
                return;
            }
            if (Logger)
                Logger->Log(Level, Category, Message);
        }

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

        void SetException()
        {
            JSValue Exception = JS_GetException(Context);
            SetValueError(Exception, "QuickJS exception");
            JS_FreeValue(Context, Exception);
        }

        void FreeTimer(JSContext* Ctx, TimerEntry& Entry)
        {
            if (!Ctx)
                return;
            if (!JS_IsUndefined(Entry.Callback))
                JS_FreeValue(Ctx, Entry.Callback);
            Entry.Callback = JS_UNDEFINED;
            for (JSValue Arg : Entry.Args)
                JS_FreeValue(Ctx, Arg);
            Entry.Args.clear();
        }

        void ClearTimer(JSContext* Ctx, std::uint32_t Id)
        {
            auto It = Timers.find(Id);
            if (It == Timers.end())
                return;
            FreeTimer(Ctx, It->second);
            Timers.erase(It);
        }

        void ClearTimers(JSContext* Ctx)
        {
            if (!Ctx)
                return;
            for (auto& [Id, Entry] : Timers)
                FreeTimer(Ctx, Entry);
            Timers.clear();
        }

        std::uint32_t AllocateTimerId()
        {
            for (std::size_t Attempt = 0; Attempt <= Timers.size(); ++Attempt)
            {
                std::uint32_t Candidate = NextTimerId;
                if (Candidate == 0)
                    Candidate = 1;
                NextTimerId = Candidate + 1;
                if (NextTimerId == 0)
                    NextTimerId = 1;
                if (!Timers.contains(Candidate))
                    return Candidate;
            }
            return 0;
        }

        std::uint32_t SetTimer(JSContext* Ctx, JSValueConst Callback,
                               std::chrono::milliseconds Delay, bool bRepeat,
                               std::vector<JSValue> Args)
        {
            const std::uint32_t Id = AllocateTimerId();
            if (Id == 0)
            {
                for (JSValue Arg : Args)
                    JS_FreeValue(Ctx, Arg);
                return 0;
            }
            TimerEntry Entry;
            Entry.Id = Id;
            Entry.Callback = JS_DupValue(Ctx, Callback);
            Entry.Args = std::move(Args);
            Entry.Due = std::chrono::steady_clock::now() + Delay;
            Entry.Interval = Delay;
            Entry.bRepeat = bRepeat;
            try
            {
                auto [It, bInserted] = Timers.try_emplace(Id);
                if (!bInserted)
                {
                    FreeTimer(Ctx, Entry);
                    return 0;
                }
                It->second = std::move(Entry);
            }
            catch (...)
            {
                FreeTimer(Ctx, Entry);
                return 0;
            }
            return Id;
        }

        std::optional<std::chrono::milliseconds> NextTimerDelay() const
        {
            if (Timers.empty())
                return std::nullopt;
            auto Earliest = Timers.begin()->second.Due;
            for (const auto& [Id, Entry] : Timers)
                if (Entry.Due < Earliest)
                    Earliest = Entry.Due;
            const auto Now = std::chrono::steady_clock::now();
            if (Earliest <= Now)
                return std::chrono::milliseconds(0);
            return std::chrono::ceil<std::chrono::milliseconds>(Earliest - Now);
        }

        bool FireDueTimers()
        {
            if (!Context || Timers.empty())
                return false;
            const auto Now = std::chrono::steady_clock::now();
            std::vector<std::uint32_t> Due;
            for (const auto& [Id, Entry] : Timers)
                if (Entry.Due <= Now)
                    Due.push_back(Id);
            std::sort(Due.begin(), Due.end(), [&](std::uint32_t Left, std::uint32_t Right)
            {
                const auto& LeftEntry = Timers.at(Left);
                const auto& RightEntry = Timers.at(Right);
                if (LeftEntry.Due != RightEntry.Due)
                    return LeftEntry.Due < RightEntry.Due;
                return Left < Right;
            });

            bool bWork = false;
            for (std::uint32_t Id : Due)
            {
                auto It = Timers.find(Id);
                if (It == Timers.end())
                    continue;
                TimerEntry& Entry = It->second;
                JSValue Callback = JS_DupValue(Context, Entry.Callback);
                std::vector<JSValue> Args;
                Args.reserve(Entry.Args.size());
                for (JSValue Arg : Entry.Args)
                    Args.push_back(JS_DupValue(Context, Arg));
                const bool bRepeat = Entry.bRepeat;
                const auto Interval = Entry.Interval;
                if (!bRepeat)
                {
                    FreeTimer(Context, Entry);
                    Timers.erase(It);
                }
                else
                    Entry.Due = std::chrono::steady_clock::now() + Interval;

                JSValue Result = JS_Call(Context, Callback, JS_UNDEFINED,
                                         static_cast<int>(Args.size()), Args.data());
                for (JSValue Arg : Args)
                    JS_FreeValue(Context, Arg);
                JS_FreeValue(Context, Callback);
                bWork = true;
                if (JS_IsException(Result))
                {
                    SetException();
                    JS_FreeValue(Context, Result);
                    return true;
                }
                JS_FreeValue(Context, Result);
            }
            return bWork;
        }

        bool EnsureEnv();

        void InstallConsole(JSContext* Ctx)
        {
            JSValue Global = JS_GetGlobalObject(Ctx);
            JSValue Console = JS_NewObject(Ctx);
            JSValue OwnerValue = JS_NewBigInt64(
                Ctx, static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(this)));
            struct FEntry
            {
                const char* Name;
                int Magic;
            };
            static constexpr FEntry Entries[] = {
                {"debug", 0}, {"log", 1}, {"info", 2}, {"warn", 3}, {"error", 4}};
            for (const FEntry& Entry : Entries)
            {
                JSValue Data[1] = {OwnerValue};
                JSValue Function = JS_NewCFunctionData(Ctx, &ConsoleFunction, 1, Entry.Magic, 1, Data);
                JS_SetPropertyStr(Ctx, Console, Entry.Name, Function);
            }
            JS_FreeValue(Ctx, OwnerValue);
            JS_SetPropertyStr(Ctx, Global, "console", Console);
            JS_FreeValue(Ctx, Global);
        }

        void InstallTimers(JSContext* Ctx)
        {
            JSValue Global = JS_GetGlobalObject(Ctx);
            JSValue OwnerValue = JS_NewBigInt64(
                Ctx, static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(this)));
            struct FEntry
            {
                const char* Name;
                int Magic;
                int Length;
            };
            static constexpr FEntry Entries[] = {
                {"setTimeout", 0, 2},
                {"clearTimeout", 2, 1},
                {"setInterval", 1, 2},
                {"clearInterval", 3, 1}};
            for (const FEntry& Entry : Entries)
            {
                JSValue Data[1] = {OwnerValue};
                JSValue Function =
                    JS_NewCFunctionData(Ctx, &TimerFunction, Entry.Length, Entry.Magic, 1, Data);
                JS_SetPropertyStr(Ctx, Global, Entry.Name, Function);
            }
            JS_FreeValue(Ctx, OwnerValue);
            JS_FreeValue(Ctx, Global);
        }

        bool InitializeRuntime()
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

        void DestroyRuntimeState()
        {
            if (Context)
            {
                ClearTimers(Context);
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

        bool InstallGlobals()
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

        bool MountInternal(const std::string& Name, Registry& Source, bool bRemember);
        bool ResetContext();
    };

    namespace
    {
        thread_local Host::Impl* PendingHost = nullptr;

        extern "C" int ModuleInit(JSContext* Ctx, JSModuleDef* Module)
        {
            JSValue Private = JS_GetModulePrivateValue(Ctx, Module);
            std::int64_t Raw = 0;
            const int Status = JS_ToBigInt64(Ctx, &Raw, Private);
            JS_FreeValue(Ctx, Private);
            if (Status < 0)
                return -1;
            Host::Impl* Owner = reinterpret_cast<Host::Impl*>(static_cast<std::uintptr_t>(Raw));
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

        extern "C" napi_value HostEnvInit(napi_env Env, napi_value Exports)
        {
            if (PendingHost)
                PendingHost->Env = Env;
            return Exports;
        }

        extern "C" char* NormalizeModule(JSContext* Ctx, const char* BaseName,
                                         const char* Name, void* Opaque)
        {
            auto* Owner = static_cast<Host::Impl*>(Opaque);
            if (!Owner || !Name)
            {
                JS_ThrowReferenceError(Ctx, "invalid module specifier");
                return nullptr;
            }
            std::string Normalized;
            if (!NormalizeModuleName(BaseName ? BaseName : "", Name, Normalized))
            {
                JS_ThrowReferenceError(Ctx, "invalid module specifier '%s'", Name);
                return nullptr;
            }
            return js_strdup(Ctx, Normalized.c_str());
        }

        JSModuleDef* LoadModule(JSContext* Ctx, const char* Name, void* Opaque)
        {
            auto* Owner = static_cast<Host::Impl*>(Opaque);
            if (!Owner || !Name)
                return nullptr;
            std::string Normalized;
            if (!NormalizeModuleName("", Name, Normalized))
            {
                JS_ThrowReferenceError(Ctx, "invalid module specifier '%s'", Name);
                return nullptr;
            }
            if (auto It = Owner->Modules.find(Normalized); It != Owner->Modules.end())
                return It->second->Module;
            if (auto It = Owner->VirtualModules.find(Normalized); It != Owner->VirtualModules.end())
                return EvaluateModuleSource(Ctx, Normalized, It->second);

            for (const auto& Root : Owner->SearchRoots)
            {
                std::error_code ErrorCode;
                const auto Candidate = Root / std::filesystem::path(Normalized);
                if (!std::filesystem::is_regular_file(Candidate, ErrorCode) || ErrorCode)
                    continue;
                const auto Canonical = std::filesystem::canonical(Candidate, ErrorCode);
                if (ErrorCode)
                    continue;
                const auto RootCanonical = std::filesystem::canonical(Root, ErrorCode);
                if (ErrorCode)
                    continue;
                const auto Relative = Canonical.lexically_relative(RootCanonical);
                bool bEscapes = Relative.empty() || Relative.is_absolute();
                if (!bEscapes)
                    for (const auto& Part : Relative)
                        if (Part == "..")
                        {
                            bEscapes = true;
                            break;
                        }
                if (bEscapes)
                    continue;
                std::ifstream Stream(Canonical, std::ios::binary);
                if (!Stream)
                    continue;
                std::ostringstream Buffer;
                Buffer << Stream.rdbuf();
                if (!Stream.good() && !Stream.eof())
                    continue;
                return EvaluateModuleSource(Ctx, Normalized, Buffer.str());
            }
            JS_ThrowReferenceError(Ctx, "could not load module '%s'", Normalized.c_str());
            return nullptr;
        }

        JSValue ConsoleFunction(JSContext* Context, JSValueConst, int ArgCount,
                                JSValueConst* Args, int Magic, JSValue* FunctionData)
        {
            Host::Impl* Owner = OwnerFromFunctionData(Context, FunctionData);
            if (!Owner)
                return JS_UNDEFINED;
            std::string Message;
            for (int Index = 0; Index < ArgCount; ++Index)
            {
                if (Index != 0)
                    Message.push_back(' ');
                const char* Text = JS_ToCString(Context, Args[Index]);
                if (Text)
                {
                    Message += Text;
                    JS_FreeCString(Context, Text);
                }
                else
                {
                    JS_FreeValue(Context, JS_GetException(Context));
                    Message += "<unprintable>";
                }
            }
            ELogLevel Level = ELogLevel::Info;
            switch (Magic)
            {
                case 0: Level = ELogLevel::Debug; break;
                case 1: Level = ELogLevel::Info; break;
                case 2: Level = ELogLevel::Info; break;
                case 3: Level = ELogLevel::Warn; break;
                case 4: Level = ELogLevel::Error; break;
                default: break;
            }
            Owner->Log(Level, "console", Message);
            return JS_UNDEFINED;
        }

        JSValue TimerFunction(JSContext* Context, JSValueConst, int ArgCount,
                              JSValueConst* Args, int Magic, JSValue* FunctionData)
        {
            std::vector<JSValue> TimerArgs;
            try
            {
                Host::Impl* Owner = OwnerFromFunctionData(Context, FunctionData);
                if (!Owner)
                    return JS_UNDEFINED;
                if (Magic == 2 || Magic == 3)
                {
                    if (ArgCount >= 1)
                    {
                        std::uint32_t Id = 0;
                        if (JS_ToUint32(Context, &Id, Args[0]) < 0)
                            JS_FreeValue(Context, JS_GetException(Context));
                        else
                            Owner->ClearTimer(Context, Id);
                    }
                    return JS_UNDEFINED;
                }
                if (ArgCount < 1 || !JS_IsFunction(Context, Args[0]))
                {
                    JS_ThrowTypeError(Context, "timer callback must be a function");
                    return JS_EXCEPTION;
                }
                double DelayMs = 0.0;
                if (ArgCount >= 2 && JS_ToFloat64(Context, &DelayMs, Args[1]) < 0)
                {
                    JS_FreeValue(Context, JS_GetException(Context));
                    DelayMs = 0.0;
                }
                if (!std::isfinite(DelayMs) || DelayMs < 0.0)
                    DelayMs = 0.0;
                constexpr double MaxTimerDelayMs =
                    static_cast<double>(std::numeric_limits<std::int32_t>::max());
                if (DelayMs > MaxTimerDelayMs)
                    DelayMs = MaxTimerDelayMs;
                TimerArgs.reserve(static_cast<std::size_t>(std::max(0, ArgCount - 2)));
                for (int Index = 2; Index < ArgCount; ++Index)
                    TimerArgs.push_back(JS_DupValue(Context, Args[Index]));
                const std::uint32_t Id = Owner->SetTimer(
                    Context, Args[0],
                    std::chrono::milliseconds(static_cast<std::int64_t>(DelayMs)), Magic == 1,
                    std::move(TimerArgs));
                return JS_NewUint32(Context, Id);
            }
            catch (...)
            {
                for (JSValue Arg : TimerArgs)
                    JS_FreeValue(Context, Arg);
                return JS_ThrowInternalError(Context, "timer operation failed");
            }
        }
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

    bool Host::RegisterVirtualModule(std::string Name, std::string Source)
    {
        if (!State)
            return false;
        State->Error.clear();
        State->bError = false;
        std::string Normalized;
        if (!NormalizeModuleName("", Name, Normalized))
        {
            State->SetError("Invalid virtual module name: " + Name);
            return false;
        }
        if (State->Modules.find(Normalized) != State->Modules.end() ||
            State->VirtualModules.find(Normalized) != State->VirtualModules.end())
        {
            State->SetError("Module already registered: " + Normalized);
            return false;
        }
        State->VirtualModules.emplace(Normalized, std::move(Source));
        return true;
    }

    bool Host::AddSearchRoot(std::string Root)
    {
        if (!State)
            return false;
        State->Error.clear();
        State->bError = false;
        std::error_code ErrorCode;
        auto Absolute = std::filesystem::absolute(Root, ErrorCode);
        if (ErrorCode)
        {
            State->SetError("Invalid search root: " + Root);
            return false;
        }
        auto Canonical = std::filesystem::canonical(Absolute, ErrorCode);
        if (ErrorCode || !std::filesystem::is_directory(Canonical, ErrorCode) || ErrorCode)
        {
            State->SetError("Search root is not a directory: " + Root);
            return false;
        }
        for (const auto& Existing : State->SearchRoots)
            if (Existing == Canonical)
                return true;
        State->SearchRoots.push_back(std::move(Canonical));
        return true;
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
