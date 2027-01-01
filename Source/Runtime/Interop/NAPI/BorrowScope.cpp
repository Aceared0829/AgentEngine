#include "Internal.h"

#include <any>
#include <span>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    void FinalizeExternal(napi_env, void* Data, void*)
    {
        DeleteTyped<ExternalData>(Data);
    }

    void FinalizeModule(napi_env, void* Data, void*)
    {
        // exports 对象可在普通 GC 中被回收；引用清理必须跟随 JS 环境清理钩子，而不是 exports。
        DeleteTyped<ModuleData>(Data);
    }

    namespace
    {
        thread_local std::shared_ptr<BorrowScope> CurrentBorrowScopeStorage;
    }

    void SetCurrentBorrowScope(std::shared_ptr<BorrowScope> Scope)
    {
        CurrentBorrowScopeStorage = std::move(Scope);
    }

    std::shared_ptr<BorrowScope> GetCurrentBorrowScope()
    {
        return CurrentBorrowScopeStorage;
    }

    BorrowCallGuard EnterBorrowScope(napi_env Env, const std::shared_ptr<BorrowScope>& Scope)
    {
        if (!Scope)
            return {};
        if (!Scope->TryEnter())
            DisposedError(Env);
        return BorrowCallGuard(Scope);
    }

    std::vector<BorrowCallGuard> EnterBorrows(napi_env Env,
                                              const std::vector<std::shared_ptr<BorrowScope>>& Scopes)
    {
        std::vector<BorrowCallGuard> Guards;
        Guards.reserve(Scopes.size());
        for (const auto& Scope : Scopes)
        {
            if (!Scope)
                continue;
            bool bSeen = false;
            for (const auto& Existing : Guards)
                if (Existing.Scope == Scope)
                {
                    bSeen = true;
                    break;
                }
            if (!bSeen)
                Guards.push_back(EnterBorrowScope(Env, Scope));
        }
        return Guards;
    }

    std::vector<BorrowCallGuard> ConvertedArguments::EnterBorrows(napi_env Env) const
    {
        return Detail::EnterBorrows(Env, BorrowScopes);
    }

    ArgumentSnapshot SnapshotArguments(std::span<const std::any> Args)
    {
        ArgumentSnapshot Result;
        Result.Values.reserve(Args.size());
        for (const auto& Value : Args)
        {
            if (const auto* View = std::any_cast<std::span<const std::byte>>(&Value))
            {
                auto Copy = std::make_shared<AgentEngine::FByteBuffer>(*View);
                Result.Values.emplace_back(Copy->Span());
                Result.ByteLifetimes.push_back(std::move(Copy));
            }
            else
                Result.Values.push_back(Value);
        }
        return Result;
    }

    PreparedMethodCall PrepareMethodCall(napi_env Env, Runtime& Runtime, const CallbackArgs& CallArgs,
                                         const TypeExport& TypeEntry, const Method& MethodEntry,
                                         const MethodInfo& NativeMethod,
                                         bool bRetainLifetimes, const TypeInfo* ExpectedType)
    {
        PreparedMethodCall Prepared;
        if (!NativeMethod.bStatic)
        {
            Prepared.Instance = &GetObject(Env, CallArgs.This);
            if (bRetainLifetimes && Prepared.Instance->Borrow)
                throw Error("INVALID_VALUE",
                            "Temporary borrowed object from a cross-thread override cannot be passed to an async call");
            if (Prepared.Instance->ScriptProxy && MethodEntry.PureVirtual)
                throw Error("INVALID_VALUE", "Pure virtual method cannot be called directly");
            Prepared.Receiver = Prepared.Instance->Native;
            Prepared.Receiver.Owned.reset();
            Prepared.Receiver.Lifetime = Prepared.Instance->Owned;
            const std::type_index TargetType = ExpectedType ? ExpectedType->NativeType : TypeEntry.NativeType;
            if (Prepared.Receiver.Type != TargetType)
            {
                auto Upcast = Runtime.Types().Types().Upcast(
                    Prepared.Receiver.Type, Prepared.Receiver.Pointer, Prepared.Receiver.ReadOnly,
                    TargetType);
                if (!Upcast)
                    throw Error("INVALID_VALUE", "Class object type mismatch");
                Prepared.Receiver.Pointer = Upcast->Address();
                Prepared.Receiver.Type = TargetType;
            }
        }
        std::size_t Count = CallArgs.Count;
        napi_value* Values = CallArgs.Values;
        while (Count > NativeMethod.RequiredArguments && IsUndefined(Env, Values[Count - 1]))
            --Count;
        if (Count < NativeMethod.RequiredArguments || Count > NativeMethod.ParameterTypes.size())
            throw std::runtime_error("Argument count mismatch for method '" + MethodEntry.Name + "'");
        Prepared.Args = ConvertArguments(Env, Runtime, NativeMethod.ParameterTypes, Count, Values,
                                         MethodEntry.ParameterNames, bRetainLifetimes);
        if (!NativeMethod.bStatic)
        {
            if (Prepared.Instance->Disposed || !Prepared.Instance->Native.Pointer)
                DisposedError(Env);
            if (bRetainLifetimes && Prepared.Instance->Borrow)
                throw Error("INVALID_VALUE",
                            "Temporary borrowed object from a cross-thread override cannot be passed to an async call");
        }
        if (!bRetainLifetimes)
        {
            // 参数转换（可能执行 JS getter）全部完成后才进入 BorrowScope，避免超时清理与 JS getter 循环等待。
            if (!NativeMethod.bStatic)
                Prepared.ReceiverGuard = EnterBorrowScope(Env, Prepared.Instance->Borrow);
            Prepared.ArgGuards = Prepared.Args.EnterBorrows(Env);
        }
        return Prepared;
    }
}
