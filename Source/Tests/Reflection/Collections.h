#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <array>
#include <cstdint>
#include <deque>
#include <list>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "AgentCollectionTests/Reflection/Collections.generated.h"

namespace Test
{
    AGENT_ENUM()
    enum class State : int { Missing = -1, Ready = 4, Alias = 4 };

    AGENT_ENUM()
    enum class Wide : std::uint64_t { Max = UINT64_MAX };

    /** 同一原生对象中的容器按属性独立授权，未标记的字段保持内部使用。 */
    AGENT_STRUCT()
    struct Inventory
    {
        AGENT_GENERATED_BODY()
        AGENT_CONSTRUCTOR()
        Inventory() = default;

        AGENT_PROPERTY()
        std::vector<int> Numbers{1, 2};
        AGENT_PROPERTY()
        std::vector<bool> Flags{true};
        AGENT_PROPERTY()
        std::array<int, 2> Slots{};
        AGENT_PROPERTY()
        std::deque<std::string> Queue;
        AGENT_PROPERTY()
        std::list<int> History;
        AGENT_PROPERTY()
        std::map<std::string, State> States;
        AGENT_PROPERTY()
        std::unordered_map<int, std::string> Names;
        AGENT_PROPERTY()
        std::set<int> Ids;
        AGENT_PROPERTY(ReadOnly)
        std::vector<int> Fixed{5};
        AGENT_PROPERTY()
        State Status = State::Missing;
        std::vector<int> Hidden;

    private:
        AGENT_PROPERTY()
        std::unordered_set<std::string> Tags;
    };
}
