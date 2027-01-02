#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <string>
#include "AgentDynamicTests/Reflection/Dynamic.generated.h"

namespace Test
{
    AGENT_CLASS()
    class Counter
    {
        AGENT_GENERATED_BODY()
    public:
        virtual ~Counter() = default;
        AGENT_PROPERTY()
        int Count = 0;

        AGENT_PROPERTY(ReadOnly)
        std::string Label = "counter";

        AGENT_PROPERTY()
        const int Id = 42;

        int Internal = 7;

        AGENT_FUNCTION()
        virtual int Add(const int Amount)
        {
            Count += Amount;
            return Count;
        }

        AGENT_FUNCTION()
        void Rename(const std::string& Prefix, int Number)
        {
            Label = Prefix + std::to_string(Number);
        }

        AGENT_FUNCTION()
        std::string Describe() const
        {
            return Label;
        }
    };

    AGENT_CLASS()
    class DoubleCounter : public Counter
    {
        AGENT_GENERATED_BODY()
    public:
        int Add(int Amount) override
        {
            return Count += Amount * 2;
        }
    };
}

namespace Test
{
    /** 验证私有访问、同名重载和未标记成员的边界。 */
    AGENT_CLASS()
    class Vault
    {
        AGENT_GENERATED_BODY()

    private:
        AGENT_PROPERTY()
        int Value = 1;

        AGENT_PROPERTY(ReadOnly)
        int Calls = 0;

        [[maybe_unused]] int Hidden = 0;

        /** 同时验证私有静态访问、尾部默认实参和写回调用者的引用。 */
        AGENT_FUNCTION()
        static int Increment(int& Number, int Step = 2)
        {
            return Number += Step;
        }

        AGENT_FUNCTION()
        static int Scale(int Number = 4, int Factor = 3) { return Number * Factor; }

        AGENT_FUNCTION()
        static std::string Scale(const std::string& Text) { return Text + Text; }

        AGENT_FUNCTION()
        void Export(int& Output, const std::string& Prefix = "value") const
        {
            Output = Value + static_cast<int>(Prefix.size());
        }

        AGENT_FUNCTION()
        int Adjust(int Amount = 1) { return Value += Amount; }

        AGENT_FUNCTION()
        int Combine(int A, int B = 1) const { return A + B; }

        AGENT_FUNCTION()
        int Combine(int A, bool bDouble = true) const { return bDouble ? A * 2 : A; }


        AGENT_FUNCTION()
        int Update(int Delta) { ++Calls; return Value += Delta; }

        AGENT_FUNCTION()
        int Update(const std::string& Text) { ++Calls; return Value = static_cast<int>(Text.size()); }

        AGENT_FUNCTION()
        int Update(int A, int B) { ++Calls; return Value = A + B; }

        int Update(double) { return -1; }

        AGENT_FUNCTION()
        int Inspect() const { return Value; }

        AGENT_FUNCTION()
        int Inspect() { return -Value; }

        AGENT_FUNCTION()
        int Choose(int) { return ++Calls; }

        AGENT_FUNCTION()
        int Choose(const int&) { return ++Calls + 100; }

    protected:
        AGENT_FUNCTION()
        int ProtectedValue() const { return Value; }
    };
}
