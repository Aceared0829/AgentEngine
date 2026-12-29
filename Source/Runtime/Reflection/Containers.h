#pragma once

#include "Value.h"
#include <array>
#include <deque>
#include <iterator>
#include <list>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace AgentEngine
{
    /** 顺序容器以索引访问，映射以键访问，集合以元素自身为键。 */
    enum class ContainerKind { None, Sequence, Array, Map, Set };
    enum class ContainerOperation { Size, Keys, Get, Set, Add, Erase, Clear };

    /** 描述原生元素及键类型，适配函数只在当前调用中借用对象。 */
    struct ContainerInfo
    {
        ContainerKind Kind;
        std::type_index KeyType;
        std::type_index ElementType;
        ReflectionResult (*Access)(const ObjectView&, ContainerOperation, const std::any&, const std::any&);
    };

    namespace Detail
    {
        template<class T> inline constexpr auto ContainerKindOf = ContainerKind::None;
        template<class... T> inline constexpr auto ContainerKindOf<std::vector<T...>> = ContainerKind::Sequence;
        template<class... T> inline constexpr auto ContainerKindOf<std::deque<T...>> = ContainerKind::Sequence;
        template<class... T> inline constexpr auto ContainerKindOf<std::list<T...>> = ContainerKind::Sequence;
        template<class T, std::size_t N> inline constexpr auto ContainerKindOf<std::array<T, N>> = ContainerKind::Array;
        template<class... T> inline constexpr auto ContainerKindOf<std::map<T...>> = ContainerKind::Map;
        template<class... T> inline constexpr auto ContainerKindOf<std::unordered_map<T...>> = ContainerKind::Map;
        template<class... T> inline constexpr auto ContainerKindOf<std::set<T...>> = ContainerKind::Set;
        template<class... T> inline constexpr auto ContainerKindOf<std::unordered_set<T...>> = ContainerKind::Set;

        /** 映射的元素为 mapped_type，避免将含 const 键的 pair 暴露给写入接口。 */
        template<class C, ContainerKind Kind = ContainerKindOf<C>>
        struct ContainerTypes
        {
            using Key = std::size_t;
            using Element = typename C::value_type;
        };

        template<class C>
        struct ContainerTypes<C, ContainerKind::Map>
        {
            using Key = typename C::key_type;
            using Element = typename C::mapped_type;
        };

        template<class C>
        struct ContainerTypes<C, ContainerKind::Set>
        {
            using Key = typename C::key_type;
            using Element = Key;
        };

        /** 校验和转换发生在修改前，沿用普通属性的无损数值规则。 */
        template<class T>
        std::expected<T, ReflectionError> ContainerValue(const std::any& Input)
        {
            if (auto* Exact = std::any_cast<T>(&Input))
                return *Exact;
            auto Converted = ConvertNumber(Input, typeid(T));
            if (auto* Value = std::any_cast<T>(&Converted))
                return *Value;
            return std::unexpected(ReflectionError::TypeMismatch);
        }

        template<class C>
        ReflectionResult ReadContainer(const C& Items, ContainerOperation Op, const std::any& Input)
        {
            using Key = typename ContainerTypes<C>::Key;
            using Element = typename ContainerTypes<C>::Element;
            constexpr auto Kind = ContainerKindOf<C>;
            if (Op == ContainerOperation::Size)
                return std::any(Items.size());
            if (Op == ContainerOperation::Keys)
            {
                std::vector<std::any> Keys;
                Keys.reserve(Items.size());
                for (const auto& Item : Items)
                {
                    if constexpr (Kind == ContainerKind::Map)
                        Keys.emplace_back(Item.first);
                    else if constexpr (Kind == ContainerKind::Set)
                        Keys.emplace_back(Item);
                    else
                        Keys.emplace_back(Keys.size());
                }
                return std::any(std::move(Keys));
            }

            auto Index = ContainerValue<Key>(Input);
            if (!Index)
                return std::unexpected(Index.error());
            if constexpr (Kind == ContainerKind::Map || Kind == ContainerKind::Set)
            {
                auto It = Items.find(*Index);
                if (It == Items.end())
                    return std::unexpected(ReflectionError::KeyNotFound);
                if constexpr (Kind == ContainerKind::Map)
                    return std::any(It->second);
                else
                    return std::any(*It);
            }
            else
            {
                if (*Index >= Items.size())
                    return std::unexpected(ReflectionError::OutOfRange);
                // 显式复制值，避免 vector<bool> 的代理引用逃逸。
                return std::any(Element(*std::next(Items.begin(), *Index)));
            }
        }

        template<class C>
        ReflectionResult ChangeContainer(C& Items, ContainerOperation Op,
                                         const std::any& Input, const std::any& Value)
        {
            using Key = typename ContainerTypes<C>::Key;
            using Element = typename ContainerTypes<C>::Element;
            constexpr auto Kind = ContainerKindOf<C>;
            if constexpr (Kind == ContainerKind::Array)
            {
                if (Op != ContainerOperation::Set)
                    return std::unexpected(ReflectionError::FixedSize);
            }
            else if (Op == ContainerOperation::Clear)
            {
                Items.clear();
                return std::any{};
            }

            if constexpr (Kind == ContainerKind::Sequence || Kind == ContainerKind::Set)
            {
                if (Op == ContainerOperation::Add)
                {
                    auto Item = ContainerValue<Element>(Input);
                    if (!Item)
                        return std::unexpected(Item.error());
                    if constexpr (Kind == ContainerKind::Set)
                    {
                        if (!Items.insert(*Item).second)
                            return std::unexpected(ReflectionError::DuplicateKey);
                    }
                    else
                        Items.push_back(*Item);
                    return std::any{};
                }
            }

            auto Index = ContainerValue<Key>(Input);
            if (!Index)
                return std::unexpected(Index.error());
            if constexpr (Kind == ContainerKind::Map || Kind == ContainerKind::Set)
            {
                if (Op == ContainerOperation::Erase)
                {
                    if (!Items.erase(*Index))
                        return std::unexpected(ReflectionError::KeyNotFound);
                    return std::any{};
                }
                if constexpr (Kind == ContainerKind::Map)
                {
                    auto Item = ContainerValue<Element>(Value);
                    if (!Item)
                        return std::unexpected(Item.error());
                    if (Op == ContainerOperation::Set)
                        Items.insert_or_assign(*Index, *Item);
                    else if (Op == ContainerOperation::Add)
                    {
                        if (!Items.emplace(*Index, *Item).second)
                            return std::unexpected(ReflectionError::DuplicateKey);
                    }
                    else
                        return std::unexpected(ReflectionError::UnsupportedOperation);
                    return std::any{};
                }
            }
            else
            {
                if (*Index >= Items.size())
                    return std::unexpected(ReflectionError::OutOfRange);
                auto It = std::next(Items.begin(), *Index);
                if constexpr (Kind == ContainerKind::Sequence)
                {
                    if (Op == ContainerOperation::Erase)
                    {
                        Items.erase(It);
                        return std::any{};
                    }
                }
                if (Op == ContainerOperation::Set)
                {
                    auto Item = ContainerValue<Element>(Value);
                    if (!Item)
                        return std::unexpected(Item.error());
                    *It = *Item;
                    return std::any{};
                }
            }
            return std::unexpected(ReflectionError::UnsupportedOperation);
        }

        template<class Owner, class C, auto Field, bool bReadOnly>
        const ContainerInfo& BindContainer()
        {
            static const ContainerInfo Info{
                ContainerKindOf<C>, typeid(typename ContainerTypes<C>::Key), typeid(typename ContainerTypes<C>::Element),
                [](const ObjectView& View, ContainerOperation Op, const std::any& Key,
                   const std::any& Value) -> ReflectionResult
                {
                    auto* Object = View.Read<Owner>();
                    if (!Object)
                        return std::unexpected(ReflectionError::TypeMismatch);
                    if (Op == ContainerOperation::Size || Op == ContainerOperation::Keys || Op == ContainerOperation::Get)
                        return ReadContainer(Field(*Object), Op, Key);
                    if constexpr (!bReadOnly)
                    {
                        if (auto* Mutable = View.Mutable<Owner>())
                            return ChangeContainer(Field(*Mutable), Op, Key, Value);
                    }
                    return std::unexpected(ReflectionError::ReadOnly);
                }};
            return Info;
        }
    }
}
