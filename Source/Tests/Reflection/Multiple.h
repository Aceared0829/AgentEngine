#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <cstdint>
#include "AgentDynamicTests/Reflection/Multiple.generated.h"

namespace Test
{
    AGENT_STRUCT()
    struct Left
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int Common = 1;
        AGENT_FUNCTION()
        int Read() const { return Common; }
    };

    AGENT_STRUCT()
    struct Right
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int Common = 2;
        AGENT_PROPERTY()
        unsigned Level = 0;
        AGENT_PROPERTY()
        float Ratio = 0;
        AGENT_PROPERTY()
        std::uint64_t Large = 0;

        AGENT_FUNCTION()
        int Read() const { return Common; }
        AGENT_FUNCTION()
        unsigned Increase(unsigned Delta) { return Level += Delta; }
        AGENT_FUNCTION()
        static int Pick(int) { return 1; }
        AGENT_FUNCTION()
        static int Pick(double) { return 2; }
    };

    AGENT_STRUCT()
    struct Both : Left, Right
    {
        AGENT_GENERATED_BODY()
        int First() const { return Super::Read(); }
    };

    AGENT_STRUCT()
    struct BranchA : Left
    {
        AGENT_GENERATED_BODY()
    };

    AGENT_STRUCT()
    struct BranchB : Left
    {
        AGENT_GENERATED_BODY()
    };

    AGENT_STRUCT()
    struct Diamond : BranchA, BranchB
    {
        AGENT_GENERATED_BODY()
    };

    AGENT_STRUCT()
    struct SharedA : virtual Left
    {
        AGENT_GENERATED_BODY()
    };

    AGENT_STRUCT()
    struct SharedB : virtual Left
    {
        AGENT_GENERATED_BODY()
    };

    AGENT_STRUCT()
    struct SharedDiamond : SharedA, SharedB
    {
        AGENT_GENERATED_BODY()
    };
}
