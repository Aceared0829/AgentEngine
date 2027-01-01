#include "Internal.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    [[noreturn]] void DisposedError(napi_env Env)
    {
        ThrowJsError(Env, "DISPOSED_OBJECT", "Disposed class object", "DisposedError");
        throw JsErrorPending{};
    }

    void FinalizeObject(napi_env, void* Data, void*)
    {
        if (!Data)
            return;
        auto* Header = static_cast<WrapperHeader*>(Data);
        if (Header->Magic != WrapperHeader::MagicValue || Header->Kind != ObjectRecord::KindTag)
            return;
        auto* Record = static_cast<ObjectRecord*>(Header);
        if (Record->IdentityReference && Record->Owner && Record->Owner->Hub)
        {
            auto& Identity = Record->Owner->Hub->Identity;
            auto It = Identity.find(Record->Key);
            if (It != Identity.end() && It->second.Reference == Record->IdentityReference)
            {
                if (Record->Owner->EnvAlive.load(std::memory_order_acquire) &&
                    std::this_thread::get_id() == Record->Owner->Thread)
                    napi_delete_reference(It->second.Env, It->second.Reference);
                Identity.erase(It);
            }
        }
        // 先释放代理持有对象，再释放共享的 ProxyState，确保弱引用/上下文在最后销毁。
        Record->Owned.reset();
        Record->Proxy.reset();
        delete Record;
    }

    napi_value WrapObject(napi_env Env, Runtime& Runtime, const NativeObject& Native)
    {
        const auto* Info = RequireType(Runtime, Native.Type);
        if (Info->Kind != TypeKind::Class)
            throw std::runtime_error("NativeObject does not refer to a class");
        NativeObject Stored = Native;
        Stored.Owned.reset();
        Stored.Lifetime.reset();
        auto Owned = Native.Owned;
        auto Borrow = Owned ? std::shared_ptr<BorrowScope>{} : GetCurrentBorrowScope();
        if (!Borrow)
        {
            const IdentityKey Key{Native.Pointer, Native.Type, Native.ReadOnly};
            if (auto It = Runtime.Hub->Identity.find(Key); It != Runtime.Hub->Identity.end())
            {
                napi_value Existing = nullptr;
                Check(napi_get_reference_value(It->second.Env, It->second.Reference, &Existing),
                      "napi_get_reference_value");
                ObjectRecord* ExistingRecord = nullptr;
                bool bUsable = false;
                if (!IsNull(Env, Existing) && !IsUndefined(Env, Existing) &&
                    KindOf(Env, Existing) == napi_object &&
                    (ExistingRecord = UnwrapTyped<ObjectRecord>(Env, Existing)) != nullptr &&
                    !ExistingRecord->Disposed)
                    bUsable = true;
                if (bUsable)
                {
                    if (Native.Owned)
                    {
                        if (ExistingRecord->Owned)
                        {
                            if (ExistingRecord->Owned != Native.Owned)
                                throw std::runtime_error(
                                    "Conflicting native ownership for existing object wrapper");
                        }
                        else
                            ExistingRecord->Owned = Native.Owned;
                    }
                    return Existing;
                }
                if (ExistingRecord)
                    ExistingRecord->IdentityReference = nullptr;
                napi_delete_reference(It->second.Env, It->second.Reference);
                Runtime.Hub->Identity.erase(It);
            }
        }
        const IdentityKey Key{Native.Pointer, Native.Type, Native.ReadOnly};
        napi_value Object;
        Check(napi_create_object(Env, &Object), "napi_create_object");
        auto* Record = new ObjectRecord(Runtime.shared_from_this(), Stored, std::move(Owned), Key);
        Record->Borrow = std::move(Borrow);
        WrapTyped(Env, Object, Record, FinalizeObject, "napi_wrap");
        if (!Record->Borrow)
        {
            Check(napi_create_reference(Env, Object, 0, &Record->IdentityReference),
                  "napi_create_reference");
            Runtime.Hub->Identity.emplace(Key, IdentityEntry{Env, Record->IdentityReference});
        }

        NapiReference ConstructorReference;
        if (auto Constructor = Runtime.Constructors.find(Info->Name); Constructor != Runtime.Constructors.end())
            ConstructorReference = NapiReference{Runtime.Env, Constructor->second};
        else if (Runtime.Hub)
            ConstructorReference = Runtime.Hub->FindConstructor(Info->Name);
        napi_value Prototype = Undefined(Env);
        if (ConstructorReference)
        {
            napi_value Function = nullptr;
            Check(napi_get_reference_value(ConstructorReference.Env, ConstructorReference.Reference, &Function),
                  "napi_get_reference_value constructor");
            if (!IsNull(Env, Function) && !IsUndefined(Env, Function))
                Prototype = GetProperty(Env, Function, "prototype");
        }
        if (!IsUndefined(Env, Prototype))
            SetProperty(Env, Object, "__proto__", Prototype);
        return Object;
    }

    ObjectRecord& GetObject(napi_env Env, napi_value Object)
    {
        if (KindOf(Env, Object) != napi_object)
            throw Error("INVALID_VALUE", "Invalid class wrapper");
        ObjectRecord* Record = UnwrapTyped<ObjectRecord>(Env, Object);
        if (!Record)
            throw Error("INVALID_VALUE", "Invalid class wrapper");
        if (Record->Disposed || !Record->Native.Pointer)
            DisposedError(Env);
        if (Record->Borrow)
        {
            std::lock_guard Lock(Record->Borrow->Mutex);
            if (!Record->Borrow->Valid)
                DisposedError(Env);
        }
        return *Record;
    }

    bool IsIntegralType(std::type_index Type)
    {
#define AGENT_INTEGRAL_TYPE(T) if (Type == typeid(T)) return true;
        AGENT_INTEGRAL_TYPE(char)
        AGENT_INTEGRAL_TYPE(signed char)
        AGENT_INTEGRAL_TYPE(unsigned char)
        AGENT_INTEGRAL_TYPE(wchar_t)
        AGENT_INTEGRAL_TYPE(char16_t)
        AGENT_INTEGRAL_TYPE(char32_t)
        AGENT_INTEGRAL_TYPE(char8_t)
        AGENT_INTEGRAL_TYPE(short)
        AGENT_INTEGRAL_TYPE(unsigned short)
        AGENT_INTEGRAL_TYPE(int)
        AGENT_INTEGRAL_TYPE(unsigned int)
        AGENT_INTEGRAL_TYPE(long)
        AGENT_INTEGRAL_TYPE(unsigned long)
        AGENT_INTEGRAL_TYPE(long long)
        AGENT_INTEGRAL_TYPE(unsigned long long)
#undef AGENT_INTEGRAL_TYPE
        return false;
    }

    std::size_t ConversionScore(napi_env Env, napi_value Value, std::type_index Type)
    {
        if (KindOf(Env, Value) == napi_number && !IsIntegralType(Type))
            return 1; // 整数 number 优先匹配 integral，而不是 floating。
        return 0;
    }

    napi_value ConstructCallback(napi_env Env, napi_callback_info Info)
    {
        return CallbackResult(Env, Info, [&]() -> napi_value {
            napi_value Target = nullptr;
            Check(napi_get_new_target(Env, Info, &Target), "napi_get_new_target");
            if (IsUndefined(Env, Target))
                throw std::runtime_error("Class constructors must be called with new");
            CallbackArgs CallArgs;
            ReadCallbackArgs(Env, Info, CallArgs);
            ExternalData& Data = *CallArgs.Data;
            auto Runtime = Data.Owner;
            if (!Data.TypeEntry)
                throw std::runtime_error("Missing constructor type description");
            const auto& Export = *Data.TypeEntry;
            const auto* Native = Data.NativeType ? Data.NativeType : RequireType(*Runtime, Export.NativeType);
            NapiReference ConstructorReference;
            if (auto Constructor = Runtime->Constructors.find(Native->Name);
                Constructor != Runtime->Constructors.end())
                ConstructorReference = NapiReference{Runtime->Env, Constructor->second};
            else if (Runtime->Hub)
                ConstructorReference = Runtime->Hub->FindConstructor(Native->Name);
            if (!ConstructorReference)
                throw std::runtime_error("Missing registered class constructor");
            napi_value Expected = nullptr;
            Check(napi_get_reference_value(ConstructorReference.Env, ConstructorReference.Reference, &Expected),
                  "napi_get_reference_value new target");
            bool bSame = false;
            Check(napi_strict_equals(Env, Target, Expected, &bSame), "napi_strict_equals new target");
            const bool bScriptProxy = !bSame;
            if (bScriptProxy && !Export.Subclassable)
                throw Error("INVALID_VALUE",
                            "Type '" + Export.Name + "' is not subclassable from TypeScript");
            std::size_t Count = CallArgs.Count;
            napi_value* Values = CallArgs.Values;
            const std::size_t OriginalCount = Count;
            const auto IsConstructorPublic = [&](const AgentEngine::ConstructorInfo& Constructor)
            {
                if (Export.ConstructorPublic.empty())
                    return true;
                const auto It = std::ranges::find(Export.ConstructorSignatures, Constructor.Signature);
                return It != Export.ConstructorSignatures.end() &&
                       Export.ConstructorPublic[static_cast<std::size_t>(
                           It - Export.ConstructorSignatures.begin())];
            };
            std::size_t MinimumRequired = std::numeric_limits<std::size_t>::max();
            for (const auto& Constructor : Native->Constructors)
            {
                if (!bScriptProxy && !IsConstructorPublic(Constructor))
                    continue;
                if (OriginalCount >= Constructor.RequiredArguments &&
                    OriginalCount <= Constructor.ParameterTypes.size())
                    MinimumRequired = std::min(MinimumRequired, Constructor.RequiredArguments);
            }
            if (MinimumRequired != std::numeric_limits<std::size_t>::max())
                while (Count > MinimumRequired && IsUndefined(Env, Values[Count - 1]))
                    --Count;

            struct Candidate
            {
                const AgentEngine::ConstructorInfo* Info;
                ConvertedArguments Args;
                std::size_t Score;
            };
            std::vector<Candidate> Candidates;
            std::string LastError;
            for (const auto& Constructor : Native->Constructors)
            {
                if (!bScriptProxy && !IsConstructorPublic(Constructor))
                    continue;
                if (Count < Constructor.RequiredArguments || Count > Constructor.ParameterTypes.size())
                    continue;
                try
                {
                    std::span<const std::string> Names;
                    if (Export.ConstructorParameterNames.size() == Export.ConstructorSignatures.size())
                    {
                        const auto It = std::ranges::find(Export.ConstructorSignatures, Constructor.Signature);
                        if (It != Export.ConstructorSignatures.end())
                            Names = Export.ConstructorParameterNames[static_cast<std::size_t>(
                                It - Export.ConstructorSignatures.begin())];
                    }
                    auto Args = ConvertArguments(Env, *Runtime, Constructor.ParameterTypes, Count,
                                                 Values, Names);
                    std::size_t Score = 0;
                    for (std::size_t I = 0; I < Count; ++I)
                        Score += ConversionScore(Env, Values[I], Constructor.ParameterTypes[I]);
                    Candidates.push_back({&Constructor, std::move(Args), Score});
                }
                catch (const JsErrorPending&)
                {
                    throw;
                }
                catch (const Error& ConversionError)
                {
                    if (ConversionError.Code != "INVALID_VALUE")
                        throw;
                    LastError = ConversionError.what();
                }
            }
            if (Candidates.empty())
                throw Error("INVALID_VALUE", LastError.empty() ? "No matching native constructor" : LastError);
            const auto BestScore = std::ranges::min_element(Candidates, {}, &Candidate::Score)->Score;
            std::vector<const Candidate*> Best;
            for (const auto& Candidate : Candidates)
                if (Candidate.Score == BestScore)
                    Best.push_back(&Candidate);
            if (Best.size() != 1)
                throw Error("AMBIGUOUS_OVERLOAD", "Ambiguous native constructor for '" + Export.Name + "'");
            const auto& Selected = *Best.front();
            bool bListed = true;
            const bool bPublic = IsConstructorPublic(*Selected.Info);
            if (!Export.ConstructorPublic.empty())
            {
                const auto It =
                    std::ranges::find(Export.ConstructorSignatures, Selected.Info->Signature);
                bListed = It != Export.ConstructorSignatures.end();
            }
            if (bScriptProxy)
            {
                if (!bListed)
                    throw Error("INVALID_VALUE",
                                "Constructor of '" + Export.Name + "' is not exposed to TypeScript");
                if (!Export.CreateProxy)
                    throw std::runtime_error("Subclassable class '" + Export.Name +
                                             "' has no proxy factory");
                napi_value This = CallArgs.This;
                auto State = MakeProxyState(Env, Runtime, &Export, This);
                for (const auto& Method : Export.Methods)
                {
                    if (!Method.PureVirtual)
                        continue;
                    if (!State->HasOverride(Method.Name))
                        throw Error("INVALID_VALUE",
                                    "TypeScript subclass of '" + Export.Name +
                                        "' does not implement pure virtual method '" + Method.Name + "'");
                }
                CreationResult Created = Export.CreateProxy(Runtime->Types, Selected.Args.View(),
                                                            Selected.Info->Signature, State);
                if (!Created)
                    throw Error("CONSTRUCTION_FAILED", ReflectionMessage(Created.error()));
                auto Owned = std::make_shared<DynamicObject>(std::move(*Created));
                NativeObject Handle = Export.Handle(*Owned);
                if (!Handle.Pointer || Handle.Type != Native->NativeType)
                    throw std::runtime_error("Proxy factory returned an invalid native object handle");
                NativeObject Stored = Handle;
                Stored.Owned.reset();
                auto* Record = new ObjectRecord(Runtime->shared_from_this(), Stored, std::move(Owned),
                                                IdentityKey{Stored.Pointer, Stored.Type, Stored.ReadOnly});
                Record->ScriptProxy = true;
                Record->Proxy = State;
                WrapTyped(Env, This, Record, FinalizeObject, "napi_wrap constructed proxy");
                Check(napi_create_reference(Env, This, 0, &Record->IdentityReference),
                      "napi_create_reference constructed proxy");
                Runtime->Hub->Identity.emplace(Record->Key, IdentityEntry{Env, Record->IdentityReference});
                return This;
            }
            if (!bPublic)
                throw Error("INVALID_VALUE",
                            "Constructor of '" + Export.Name +
                                "' is protected or not accessible from TypeScript");
            CreationResult Created = std::unexpected(ReflectionError::NotConstructible);
            if (Export.CreateObject)
                Created = Export.CreateObject(Runtime->Types, Selected.Args.View(), Selected.Info->Signature);
            else
                Created = Runtime->Types.Types().Create(Native->Name, Selected.Args.View(),
                                                       Selected.Info->Signature);
            if (!Created)
                throw Error("CONSTRUCTION_FAILED", ReflectionMessage(Created.error()));
            auto Owned = std::make_shared<DynamicObject>(std::move(*Created));
            NativeObject Handle = Export.Handle(*Owned);
            if (!Handle.Pointer || Handle.Type != Native->NativeType)
                throw std::runtime_error("Constructor returned an invalid native object handle");
            NativeObject Stored = Handle;
            Stored.Owned.reset();
            napi_value This = GetThis(Env, Info);
            auto* Record = new ObjectRecord(Runtime->shared_from_this(), Stored, std::move(Owned),
                                            IdentityKey{Stored.Pointer, Stored.Type, Stored.ReadOnly});
            WrapTyped(Env, This, Record, FinalizeObject, "napi_wrap constructed");
            Check(napi_create_reference(Env, This, 0, &Record->IdentityReference),
                  "napi_create_reference constructed");
            Runtime->Hub->Identity.emplace(Record->Key, IdentityEntry{Env, Record->IdentityReference});
            return This;
        });
    }

    napi_value DisposeCallback(napi_env Env, napi_callback_info Info)
    {
        return CallbackResult(Env, Info, [&]() -> napi_value {
            std::size_t Count = 0;
            Check(napi_get_cb_info(Env, Info, &Count, nullptr, nullptr, nullptr), "napi_get_cb_info");
            if (Count)
                throw std::runtime_error("dispose() takes no arguments");
            napi_value This = GetThis(Env, Info);
            if (KindOf(Env, This) != napi_object)
                throw Error("INVALID_VALUE", "Invalid class wrapper");
            ObjectRecord* Record = UnwrapTyped<ObjectRecord>(Env, This);
            if (!Record)
                throw Error("INVALID_VALUE", "Invalid class wrapper");
            if (Record->Disposed)
                return Undefined(Env);
            if (Record->ScriptProxy && Record->Proxy && Record->Proxy->ActiveDepth() > 0)
                throw Error("INVALID_VALUE",
                            "Cannot dispose a TypeScript subclass object during an override call");
            if (Record->IdentityReference && Record->Owner && Record->Owner->Hub)
            {
                auto& Identity = Record->Owner->Hub->Identity;
                auto It = Identity.find(Record->Key);
                if (It != Identity.end() && It->second.Reference == Record->IdentityReference)
                {
                    napi_delete_reference(It->second.Env, It->second.Reference);
                    Identity.erase(It);
                }
                Record->IdentityReference = nullptr;
            }
            Record->Owned.reset();
            Record->Proxy.reset();
            Record->Native.Pointer = nullptr;
            Record->Disposed = true;
            return Undefined(Env);
        });
    }
}
