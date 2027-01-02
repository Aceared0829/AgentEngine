#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include <AgentEngine/Core/Memory/ByteBuffer.h>

#include <array>
#include <cstdint>
#include <deque>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "AgentJsonReflectionTests/Reflection/JsonTypes.generated.h"

namespace Test
{
    AGENT_ENUM()
    enum class Color { Red, Green, Blue };

    // std::map 要求键可排序；enum class 没有内建 operator<。
    inline bool operator<(Color Left, Color Right)
    {
        return static_cast<int>(Left) < static_cast<int>(Right);
    }

    AGENT_STRUCT()
    struct Point
    {
        AGENT_GENERATED_BODY()
        /** 横坐标。 */
        AGENT_PROPERTY()
        int X = 0;
        /** 纵坐标。 */
        AGENT_PROPERTY()
        int Y = 0;
        bool operator==(const Point&) const = default;
    };

    AGENT_STRUCT()
    struct ScalarBag
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        bool Flag = false;
        AGENT_PROPERTY()
        std::int32_t Whole = 0;
        AGENT_PROPERTY()
        double Ratio = 0;
        AGENT_PROPERTY()
        std::string Name;
        AGENT_PROPERTY()
        Color Kind = Color::Red;
        AGENT_PROPERTY()
        AgentEngine::FByteBuffer Bytes;
        AGENT_PROPERTY()
        std::optional<int> Maybe;
        AGENT_PROPERTY()
        std::vector<int> Numbers;
        AGENT_PROPERTY()
        std::array<int, 2> Pair{};
        AGENT_PROPERTY()
        std::set<int> Unique;
        AGENT_PROPERTY()
        std::map<std::string, int> ByName;
        AGENT_PROPERTY()
        std::map<Color, int> ByColor;
        AGENT_PROPERTY()
        std::variant<int, std::string> Choice;
        AGENT_PROPERTY()
        Point Nested;
        bool operator==(const ScalarBag&) const = default;
    };

    AGENT_CLASS()
    class BaseShape
    {
        AGENT_GENERATED_BODY()
    public:
        virtual ~BaseShape() = default;
        AGENT_PROPERTY()
        std::string Label;
        AGENT_PROPERTY()
        int Shared = 1;
    };

    AGENT_CLASS()
    class VirtualBase
    {
        AGENT_GENERATED_BODY()
    public:
        virtual ~VirtualBase() = default;
        AGENT_PROPERTY()
        int Value = 0;
    };

    AGENT_CLASS()
    class Circle : public BaseShape
    {
        AGENT_GENERATED_BODY()
    public:
        AGENT_PROPERTY()
        int Radius = 0;
        AGENT_PROPERTY()
        int Shared = 2;
    };

    AGENT_STRUCT()
    struct Node
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        std::string Name;
        AGENT_PROPERTY()
        std::vector<Node> Children;
    };

    inline bool operator==(const Node& Left, const Node& Right)
    {
        return Left.Name == Right.Name && Left.Children == Right.Children;
    }

    AGENT_STRUCT()
    struct Sequences
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        std::deque<std::string> Queue;
        AGENT_PROPERTY()
        std::list<int> History;
        AGENT_PROPERTY()
        std::unordered_set<int> Tags;
        AGENT_PROPERTY()
        std::unordered_map<std::string, int> Index;
        AGENT_PROPERTY()
        std::vector<bool> Flags;
        AGENT_PROPERTY()
        std::vector<std::byte> Raw;
        bool operator==(const Sequences&) const = default;
    };

    AGENT_STRUCT()
    struct BadMap
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        std::map<int, int> Values;
    };

    AGENT_STRUCT()
    struct Locked
    {
        AGENT_GENERATED_BODY()
        AGENT_CONSTRUCTOR()
        explicit Locked(int Number) : Value(Number) {}

        AGENT_PROPERTY()
        int Value = 0;
    };

    AGENT_STRUCT()
    struct GrandBase
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int Value = 1;
        AGENT_PROPERTY()
        int BaseOnly = 10;
    };

    AGENT_STRUCT()
    struct MiddleLayer : GrandBase
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int Value = 2;
    };

    AGENT_STRUCT()
    struct LeafLayer : MiddleLayer
    {
        AGENT_GENERATED_BODY()
        AGENT_PROPERTY()
        int LeafOnly = 3;
    };
}
