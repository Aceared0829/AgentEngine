#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <string>
#include "AgentLifetimeTests/Reflection/Lifetime.generated.h"

namespace Test
{
    /** 同一入口头中的普通 C++ 类型不会被自动登记。 */
    struct Plain
    {
        int Value = 0;
    };

    AGENT_CLASS()
    class Entity
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_PROPERTY()
        int Value = 0;

        AGENT_FUNCTION()
        virtual int Read() const { return Value; }
    };

    /** 私有构造与析构，实例不可复制。计数器记录真实原生对象的存活情况。 */
    AGENT_CLASS()
    class Resource final : public Entity
    {
        AGENT_GENERATED_BODY()
    public:
        int LocalOnly = 0;
        void ClearLocal() { LocalOnly = 0; }

        inline static int Created = 0;
        inline static int Destroyed = 0;

        Resource(const Resource&) = delete;
        int Read() const override { return Value * 2; }

    private:
        AGENT_PROPERTY()
        std::string Name;

        AGENT_CONSTRUCTOR()
        explicit Resource(int Initial = 7)
        {
            Value = Initial;
            ++Created;
        }

        AGENT_CONSTRUCTOR()
        Resource(const std::string& Text, int Initial = 1) : Name(Text)
        {
            Value = Initial;
            ++Created;
        }

        ~Resource() { ++Destroyed; }
    };

    AGENT_STRUCT()
    struct Choice
    {
        AGENT_GENERATED_BODY()
        AGENT_CONSTRUCTOR()
        explicit Choice(int) {}
        AGENT_CONSTRUCTOR()
        explicit Choice(double) {}
        explicit Choice(const std::string&) {}
    };

    AGENT_CLASS()
    class Abstract
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_CONSTRUCTOR()
        Abstract() = default;
        virtual void Run() = 0;
    };
}
