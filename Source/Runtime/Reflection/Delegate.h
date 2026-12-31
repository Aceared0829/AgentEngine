#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <vector>

namespace AgentEngine
{
    namespace Detail
    {
        struct FDelegateHandleToken
        {
            std::atomic<bool> Valid{true};
        };
    }

    /** 多播/事件订阅句柄；委托移除、清空或析构后自动失效。 */
    class FDelegateHandle
    {
    public:
        FDelegateHandle() = default;
        explicit FDelegateHandle(std::shared_ptr<Detail::FDelegateHandleToken> InToken)
            : Token(std::move(InToken))
        {
        }
        FDelegateHandle(const FDelegateHandle&) = default;
        FDelegateHandle(FDelegateHandle&&) noexcept = default;
        FDelegateHandle& operator=(const FDelegateHandle&) = default;
        FDelegateHandle& operator=(FDelegateHandle&&) noexcept = default;

        bool IsValid() const noexcept
        {
            return Token && Token->Valid.load(std::memory_order_acquire);
        }

        void Reset() noexcept { Token.reset(); }

        const std::shared_ptr<Detail::FDelegateHandleToken>& GetToken() const noexcept { return Token; }

        explicit operator bool() const noexcept { return IsValid(); }

        friend bool operator==(const FDelegateHandle& Left, const FDelegateHandle& Right) noexcept
        {
            return Left.Token == Right.Token;
        }

    private:
        std::shared_ptr<Detail::FDelegateHandleToken> Token;
    };

    /** 多播广播中单个监听者异常时的诊断上下文。 */
    struct FDelegateErrorContext
    {
        const void* Delegate = nullptr;
        std::string_view Name;
        std::size_t Slot = 0;
        std::string Message;
    };

    using FDelegateErrorHandler = std::function<void(const FDelegateErrorContext&)>;

    /** 设置全局委托错误处理器；空处理器恢复默认的 stderr 诊断。 */
    void SetDelegateErrorHandler(FDelegateErrorHandler Handler);

    /** 反射属性读取委托字段时使用的状态引用；不复制 delegate。 */
    struct FDelegateStateRef
    {
        std::shared_ptr<void> State;
        std::type_index Type{typeid(void)};
    };

    namespace Detail
    {
        void ReportDelegateError(const FDelegateErrorContext& Context,
                                 const FDelegateErrorHandler& InstanceHandler);
    }

    template<class Signature>
    class TDelegate;

    template<class Signature>
    class TMulticastDelegate;

    template<class R, class... Args>
    class TDelegate<R(Args...)>
    {
    public:
        struct State
        {
            std::atomic<bool> Alive{true};
            mutable std::mutex Mutex;
            std::function<R(Args...)> Function;

            void Bind(std::function<R(Args...)> Callback)
            {
                std::lock_guard Lock(Mutex);
                if (!Alive.load(std::memory_order_acquire))
                    throw std::logic_error("TDelegate is not alive");
                Function = std::move(Callback);
            }

            void Unbind()
            {
                std::lock_guard Lock(Mutex);
                Function = nullptr;
            }

            bool IsBound() const noexcept
            {
                std::lock_guard Lock(Mutex);
                return Alive.load(std::memory_order_acquire) && static_cast<bool>(Function);
            }

            std::function<R(Args...)> Snapshot() const
            {
                std::lock_guard Lock(Mutex);
                if (!Alive.load(std::memory_order_acquire))
                    return {};
                return Function;
            }

            R Execute(Args... Values) const
            {
                auto Callback = Snapshot();
                if (!Callback)
                    throw std::logic_error("TDelegate is not bound");
                return Callback(std::forward<Args>(Values)...);
            }

            auto ExecuteIfBound(Args... Values) const
            {
                auto Callback = Snapshot();
                if constexpr (std::is_void_v<R>)
                {
                    if (!Callback)
                        return false;
                    Callback(std::forward<Args>(Values)...);
                    return true;
                }
                else
                {
                    if (!Callback)
                        return std::optional<R>{};
                    return std::optional<R>(Callback(std::forward<Args>(Values)...));
                }
            }

            std::shared_ptr<State> Clone() const
            {
                auto Copy = std::make_shared<State>();
                std::lock_guard Lock(Mutex);
                if (Alive.load(std::memory_order_acquire))
                    Copy->Function = Function;
                return Copy;
            }

            void Invalidate() noexcept
            {
                std::lock_guard Lock(Mutex);
                Alive.store(false, std::memory_order_release);
                Function = nullptr;
            }
        };

        TDelegate()
            : StatePtr(std::make_shared<State>())
        {
        }

        explicit TDelegate(std::shared_ptr<State> InState)
            : StatePtr(std::move(InState))
        {
        }

        TDelegate(const TDelegate& Other)
            : StatePtr(std::make_shared<State>())
        {
            if (!Other.StatePtr)
                return;
            std::lock_guard Lock(Other.StatePtr->Mutex);
            if (Other.StatePtr->Alive.load(std::memory_order_acquire))
                StatePtr->Function = Other.StatePtr->Function;
        }

        TDelegate(TDelegate&& Other) noexcept
            : StatePtr(std::move(Other.StatePtr))
        {
        }

        TDelegate& operator=(const TDelegate& Other)
        {
            if (this == &Other)
                return *this;
            auto NewState = std::make_shared<State>();
            if (Other.StatePtr)
            {
                std::lock_guard Lock(Other.StatePtr->Mutex);
                if (Other.StatePtr->Alive.load(std::memory_order_acquire))
                    NewState->Function = Other.StatePtr->Function;
            }
            Invalidate();
            StatePtr = std::move(NewState);
            return *this;
        }

        TDelegate& operator=(TDelegate&& Other) noexcept
        {
            if (this == &Other)
                return *this;
            Invalidate();
            StatePtr = std::move(Other.StatePtr);
            return *this;
        }

        ~TDelegate() { Invalidate(); }

        template<class F>
        void Bind(F&& Callable)
        {
            static_assert(std::is_invocable_r_v<R, F&, Args...>, "TDelegate callable signature mismatch");
            Bind(std::function<R(Args...)>(std::forward<F>(Callable)));
        }

        void Bind(std::function<R(Args...)> Function)
        {
            if (!StatePtr)
                StatePtr = std::make_shared<State>();
            StatePtr->Bind(std::move(Function));
        }

        template<class T>
        void Bind(T* Object, R (T::*Method)(Args...))
        {
            Bind([Object, Method](Args... Values) -> R
            {
                return (Object->*Method)(std::forward<Args>(Values)...);
            });
        }

        template<class T>
        void Bind(const T* Object, R (T::*Method)(Args...) const)
        {
            Bind([Object, Method](Args... Values) -> R
            {
                return (Object->*Method)(std::forward<Args>(Values)...);
            });
        }

        void Unbind()
        {
            if (StatePtr)
                StatePtr->Unbind();
        }

        bool IsBound() const noexcept { return StatePtr && StatePtr->IsBound(); }

        R Execute(Args... Values) const
        {
            if (!StatePtr)
                throw std::logic_error("TDelegate is not bound");
            return StatePtr->Execute(std::forward<Args>(Values)...);
        }

        auto ExecuteIfBound(Args... Values) const
        {
            if constexpr (std::is_void_v<R>)
            {
                if (!StatePtr)
                    return false;
                return StatePtr->ExecuteIfBound(std::forward<Args>(Values)...);
            }
            else
            {
                if (!StatePtr)
                    return std::optional<R>{};
                return StatePtr->ExecuteIfBound(std::forward<Args>(Values)...);
            }
        }

        std::shared_ptr<State> GetState() const { return StatePtr; }

    private:
        void Invalidate() noexcept
        {
            if (!StatePtr)
                return;
            StatePtr->Invalidate();
            StatePtr.reset();
        }

        std::shared_ptr<State> StatePtr;
    };

    template<class... Args>
    class TMulticastDelegate<void(Args...)>
    {
    public:
        struct Slot
        {
            std::shared_ptr<Detail::FDelegateHandleToken> Token;
            std::function<void(Args...)> Callback;
        };

        struct State
        {
            std::atomic<bool> Alive{true};
            mutable std::mutex Mutex;
            std::vector<std::shared_ptr<Slot>> Slots;
            FDelegateErrorHandler ErrorHandler;
            std::string Name;

            FDelegateHandle Add(std::function<void(Args...)> Callback)
            {
                auto Token = std::make_shared<Detail::FDelegateHandleToken>();
                auto NewSlot = std::make_shared<Slot>(Slot{Token, std::move(Callback)});
                std::lock_guard Lock(Mutex);
                if (!Alive.load(std::memory_order_acquire))
                    return {};
                Slots.push_back(std::move(NewSlot));
                return FDelegateHandle(std::move(Token));
            }

            bool Remove(FDelegateHandle Handle)
            {
                if (!Handle.IsValid())
                    return false;
                std::lock_guard Lock(Mutex);
                if (!Alive.load(std::memory_order_acquire))
                    return false;
                for (auto It = Slots.begin(); It != Slots.end(); ++It)
                {
                    if ((*It)->Token != Handle.GetToken())
                        continue;
                    (*It)->Token->Valid.store(false, std::memory_order_release);
                    Slots.erase(It);
                    return true;
                }
                return false;
            }

            void Clear()
            {
                std::lock_guard Lock(Mutex);
                for (const auto& Existing : Slots)
                    Existing->Token->Valid.store(false, std::memory_order_release);
                Slots.clear();
            }

            bool IsBound() const noexcept
            {
                std::lock_guard Lock(Mutex);
                return Alive.load(std::memory_order_acquire) && !Slots.empty();
            }

            void Broadcast(Args... Values) const
            {
                std::vector<std::shared_ptr<Slot>> Snapshot;
                FDelegateErrorHandler Handler;
                std::string NameCopy;
                {
                    std::lock_guard Lock(Mutex);
                    if (!Alive.load(std::memory_order_acquire))
                        return;
                    Snapshot = Slots;
                    Handler = ErrorHandler;
                    NameCopy = Name;
                }
                for (std::size_t Index = 0; Index < Snapshot.size(); ++Index)
                {
                    const auto& Existing = Snapshot[Index];
                    if (!Existing->Token->Valid.load(std::memory_order_acquire) ||
                        !Alive.load(std::memory_order_acquire))
                        continue;
                    try
                    {
                        Existing->Callback(Values...);
                    }
                    catch (const std::exception& Exception)
                    {
                        FDelegateErrorContext Context{this, NameCopy, Index, Exception.what()};
                        Detail::ReportDelegateError(Context, Handler);
                    }
                    catch (...)
                    {
                        FDelegateErrorContext Context{this, NameCopy, Index,
                                                       "unknown exception in delegate listener"};
                        Detail::ReportDelegateError(Context, Handler);
                    }
                }
            }

            void SetErrorHandler(FDelegateErrorHandler Handler)
            {
                std::lock_guard Lock(Mutex);
                ErrorHandler = std::move(Handler);
            }

            std::shared_ptr<State> Clone() const
            {
                auto Copy = std::make_shared<State>();
                std::lock_guard Lock(Mutex);
                Copy->Name = Name;
                Copy->ErrorHandler = ErrorHandler;
                if (!Alive.load(std::memory_order_acquire))
                    return Copy;
                Copy->Slots.reserve(Slots.size());
                for (const auto& Existing : Slots)
                {
                    auto Token = std::make_shared<Detail::FDelegateHandleToken>();
                    Copy->Slots.push_back(std::make_shared<Slot>(Slot{Token, Existing->Callback}));
                }
                return Copy;
            }

            void Invalidate() noexcept
            {
                std::lock_guard Lock(Mutex);
                Alive.store(false, std::memory_order_release);
                for (const auto& Existing : Slots)
                    Existing->Token->Valid.store(false, std::memory_order_release);
                Slots.clear();
                ErrorHandler = {};
            }
        };

        TMulticastDelegate()
            : StatePtr(std::make_shared<State>())
        {
            StatePtr->Name = typeid(TMulticastDelegate).name();
        }

        explicit TMulticastDelegate(std::shared_ptr<State> InState)
            : StatePtr(std::move(InState))
        {
        }

        TMulticastDelegate(const TMulticastDelegate& Other)
            : StatePtr(std::make_shared<State>())
        {
            if (!Other.StatePtr)
                return;
            std::lock_guard Lock(Other.StatePtr->Mutex);
            StatePtr->Name = Other.StatePtr->Name;
            StatePtr->ErrorHandler = Other.StatePtr->ErrorHandler;
            if (!Other.StatePtr->Alive.load(std::memory_order_acquire))
                return;
            StatePtr->Slots.reserve(Other.StatePtr->Slots.size());
            for (const auto& Existing : Other.StatePtr->Slots)
            {
                auto Token = std::make_shared<Detail::FDelegateHandleToken>();
                StatePtr->Slots.push_back(std::make_shared<Slot>(Slot{Token, Existing->Callback}));
            }
        }

        TMulticastDelegate(TMulticastDelegate&& Other) noexcept
            : StatePtr(std::move(Other.StatePtr))
        {
        }

        TMulticastDelegate& operator=(const TMulticastDelegate& Other)
        {
            if (this == &Other)
                return *this;
            auto NewState = std::make_shared<State>();
            if (Other.StatePtr)
            {
                std::lock_guard Lock(Other.StatePtr->Mutex);
                NewState->Name = Other.StatePtr->Name;
                NewState->ErrorHandler = Other.StatePtr->ErrorHandler;
                if (Other.StatePtr->Alive.load(std::memory_order_acquire))
                {
                    NewState->Slots.reserve(Other.StatePtr->Slots.size());
                    for (const auto& Existing : Other.StatePtr->Slots)
                    {
                        auto Token = std::make_shared<Detail::FDelegateHandleToken>();
                        NewState->Slots.push_back(std::make_shared<Slot>(Slot{Token, Existing->Callback}));
                    }
                }
            }
            Invalidate();
            StatePtr = std::move(NewState);
            return *this;
        }

        TMulticastDelegate& operator=(TMulticastDelegate&& Other) noexcept
        {
            if (this == &Other)
                return *this;
            Invalidate();
            StatePtr = std::move(Other.StatePtr);
            return *this;
        }

        ~TMulticastDelegate() { Invalidate(); }

        template<class F>
        FDelegateHandle Add(F&& Callable)
        {
            static_assert(std::is_invocable_r_v<void, F&, Args...>, "TMulticastDelegate callable signature mismatch");
            return Add(std::function<void(Args...)>(std::forward<F>(Callable)));
        }

        FDelegateHandle Add(std::function<void(Args...)> Callback)
        {
            if (!StatePtr)
                return {};
            return StatePtr->Add(std::move(Callback));
        }

        template<class T>
        FDelegateHandle Add(T* Object, void (T::*Method)(Args...))
        {
            return Add([Object, Method](Args... Values)
            {
                (Object->*Method)(std::forward<Args>(Values)...);
            });
        }

        template<class T>
        FDelegateHandle Add(const T* Object, void (T::*Method)(Args...) const)
        {
            return Add([Object, Method](Args... Values)
            {
                (Object->*Method)(std::forward<Args>(Values)...);
            });
        }

        bool Remove(FDelegateHandle Handle) { return StatePtr && StatePtr->Remove(std::move(Handle)); }

        void Clear()
        {
            if (StatePtr)
                StatePtr->Clear();
        }

        bool IsBound() const noexcept { return StatePtr && StatePtr->IsBound(); }

        void Broadcast(Args... Values) const
        {
            if (StatePtr)
                StatePtr->Broadcast(std::forward<Args>(Values)...);
        }

        void SetErrorHandler(FDelegateErrorHandler Handler)
        {
            if (StatePtr)
                StatePtr->SetErrorHandler(std::move(Handler));
        }

        std::shared_ptr<State> GetState() const { return StatePtr; }

    private:
        void Invalidate() noexcept
        {
            if (!StatePtr)
                return;
            StatePtr->Invalidate();
            StatePtr.reset();
        }

        std::shared_ptr<State> StatePtr;
    };

    template<class T>
    struct IsDelegate : std::false_type
    {
    };

    template<class R, class... Args>
    struct IsDelegate<TDelegate<R(Args...)>> : std::true_type
    {
    };

    template<class... Args>
    struct IsDelegate<TMulticastDelegate<void(Args...)>> : std::true_type
    {
    };
}
