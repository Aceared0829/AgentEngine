#include <AgentEngine/Reflection/Delegate.h>

#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
    int Failures = 0;

    void Expect(bool Condition, const char* Message)
    {
        if (Condition)
            return;
        ++Failures;
        std::fprintf(stderr, "FAIL: %s\n", Message);
    }

    struct Listener
    {
        int Value = 0;
        void Add(int Delta) { Value += Delta; }
    };
}

int main()
{
    using namespace AgentEngine;

    // 单播：绑定、执行、未绑定诊断、成员函数、void 返回值。
    {
        TDelegate<int(int)> Delegate;
        Expect(!Delegate.IsBound(), "new single delegate is unbound");
        bool Thrown = false;
        try
        {
            (void)Delegate.Execute(1);
        }
        catch (const std::logic_error&)
        {
            Thrown = true;
        }
        Expect(Thrown, "unbound Execute throws");
        Expect(!Delegate.ExecuteIfBound(1).has_value(), "unbound ExecuteIfBound is empty");
        Delegate.Bind([](int Value) { return Value * 2; });
        Expect(Delegate.IsBound(), "Bind marks bound");
        Expect(Delegate.Execute(3) == 6, "Execute returns callback result");
        auto Optional = Delegate.ExecuteIfBound(4);
        Expect(Optional && *Optional == 8, "ExecuteIfBound returns result");
        Delegate.Unbind();
        Expect(!Delegate.IsBound(), "Unbind clears bound state");

        Listener Target;
        TDelegate<void(int)> Member;
        Member.Bind(&Target, &Listener::Add);
        Member.Execute(5);
        Expect(Target.Value == 5, "member function bind works");
        Expect(Member.ExecuteIfBound(2), "void ExecuteIfBound reports execution");
        Expect(Target.Value == 7, "void ExecuteIfBound invokes callback");
    }

    // 多播：增删、清空、句柄失效、析构后句柄失效。
    {
        TMulticastDelegate<void(int)> Delegate;
        std::vector<int> Calls;
        auto First = Delegate.Add([&](int Value) { Calls.push_back(Value); });
        auto Second = Delegate.Add([&](int Value) { Calls.push_back(Value * 10); });
        Expect(First.IsValid() && Second.IsValid() && Delegate.IsBound(), "multicast add and handles");
        Delegate.Broadcast(2);
        Expect(Calls == std::vector<int>({2, 20}), "broadcast order");
        Calls.clear();
        Expect(Delegate.Remove(First), "remove existing handle");
        Expect(!First.IsValid() && Second.IsValid(), "removed handle invalid");
        Delegate.Broadcast(3);
        Expect(Calls == std::vector<int>({30}), "removed listener not called");
        Delegate.Clear();
        Expect(!Second.IsValid() && !Delegate.IsBound(), "clear invalidates handles");
    }
    {
        FDelegateHandle Handle;
        {
            TMulticastDelegate<void()> Delegate;
            Handle = Delegate.Add([] {});
            Expect(Handle.IsValid(), "handle valid while delegate alive");
        }
        Expect(!Handle.IsValid(), "handle invalid after delegate destruction");
        Handle.Reset();
        Expect(!Handle.IsValid(), "reset handle stays invalid");
    }

    // 广播内重入：移除后续槽位、追加槽位、清空、递归广播。
    {
        TMulticastDelegate<void(int)> Delegate;
        int Order = 0;
        FDelegateHandle Second;
        Delegate.Add([&](int)
        {
            Order = Order * 10 + 1;
            Delegate.Remove(Second);
        });
        Second = Delegate.Add([&](int) { Order = Order * 10 + 2; });
        Delegate.Add([&](int)
        {
            Order = Order * 10 + 3;
            Delegate.Add([&](int) { Order = Order * 10 + 4; });
        });
        Delegate.Broadcast(0);
        Expect(Order == 13, "remove during broadcast skips removed slot and add is not in snapshot");
        Order = 0;
        Delegate.Broadcast(0);
        Expect(Order == 134, "listener added during previous broadcast runs next time");

        TMulticastDelegate<void()> ClearDelegate;
        int Count = 0;
        ClearDelegate.Add([&]
        {
            ++Count;
            ClearDelegate.Clear();
        });
        ClearDelegate.Add([&] { ++Count; });
        ClearDelegate.Broadcast();
        Expect(Count == 1, "clear during broadcast skips remaining slots");

        TMulticastDelegate<void(int)> Recursive;
        int Sum = 0;
        Recursive.Add([&](int Value)
        {
            Sum += Value;
            if (Value == 0)
                Recursive.Broadcast(1);
        });
        Recursive.Broadcast(0);
        Expect(Sum == 1, "recursive broadcast is reentrant");
    }

    // 异常隔离：实例处理器、全局处理器、处理器自身抛异常。
    {
        TMulticastDelegate<void(int)> Delegate;
        int Called = 0;
        std::string Message;
        std::size_t Slot = 99;
        Delegate.SetErrorHandler([&](const FDelegateErrorContext& Context)
        {
            Message = Context.Message;
            Slot = Context.Slot;
        });
        Delegate.Add([](int) { throw std::runtime_error("boom"); });
        Delegate.Add([&](int) { ++Called; });
        Delegate.Broadcast(0);
        Expect(Called == 1 && Message == "boom" && Slot == 0, "instance handler isolates listener exception");

        std::string GlobalMessage;
        SetDelegateErrorHandler([&](const FDelegateErrorContext& Context) { GlobalMessage = Context.Message; });
        TMulticastDelegate<void()> Global;
        Global.Add([] { throw std::runtime_error("global"); });
        Global.Broadcast();
        Expect(GlobalMessage == "global", "global handler receives listener exception");
        SetDelegateErrorHandler({});

        TMulticastDelegate<void()> ThrowingHandler;
        ThrowingHandler.SetErrorHandler([](const FDelegateErrorContext&)
        {
            throw std::runtime_error("handler");
        });
        int After = 0;
        ThrowingHandler.Add([] { throw std::runtime_error("listener"); });
        ThrowingHandler.Add([&] { ++After; });
        ThrowingHandler.Broadcast();
        Expect(After == 1, "throwing error handler does not stop remaining listeners");
    }

    // 复制/移动：单播深拷贝、多播独立 token、移动后仍绑定。
    {
        TDelegate<int()> Original;
        Original.Bind([] { return 7; });
        TDelegate<int()> Copy = Original;
        Original.Unbind();
        Expect(!Original.IsBound() && Copy.IsBound() && Copy.Execute() == 7, "single delegate copy is independent");

        TMulticastDelegate<void()> Multicast;
        int Calls = 0;
        auto Handle = Multicast.Add([&] { ++Calls; });
        auto MulticastCopy = Multicast;
        Multicast.Remove(Handle);
        Expect(!Handle.IsValid(), "original handle invalid after removal");
        MulticastCopy.Broadcast();
        Expect(Calls == 1, "multicast copy keeps independent listener");
        auto Moved = std::move(MulticastCopy);
        Expect(Moved.IsBound(), "moved multicast keeps listeners");
        Moved.Broadcast();
        Expect(Calls == 2, "moved multicast broadcasts");
    }

    return Failures == 0 ? 0 : 1;
}
