#include "HostInternal.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::QuickJS
{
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

    namespace
    {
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
    }

    void Host::Impl::CheckPendingModules()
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
}
