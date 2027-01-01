#include "Types.h"
#include <optional>

namespace AgentEngine
{
    namespace
    {
        struct ArgumentMatch
        {
            std::size_t Conversions = 0;
            std::vector<std::any> Converted;
        };

        /** 构造和方法共享转换规则，精确匹配时直接借用输入。 */
        std::optional<ArgumentMatch> MatchArguments(std::span<const std::type_index> Types,
                                                    std::span<const std::any> Args)
        {
            ArgumentMatch Match;
            for (std::size_t I = 0; I < Args.size(); ++I)
            {
                if (Types[I] == Args[I].type() ||
                    Types[I] == Detail::StoredReferenceArgument(Args[I].type()))
                    continue;
                auto Value = Detail::ConvertNumber(Args[I], Types[I]);
                if (!Value.has_value())
                    return std::nullopt;
                if (Match.Converted.empty())
                    Match.Converted.assign(Args.begin(), Args.end());
                Match.Converted[I] = std::move(Value);
                ++Match.Conversions;
            }
            return Match;
        }
    }

    std::expected<ObjectView, ReflectionError> TypeRegistry::Upcast(
        std::type_index ActualType, const void* Address, bool bReadOnly,
        std::type_index TargetType) const
    {
        if (!Address)
            return std::unexpected(ReflectionError::InvalidObject);
        const auto Found = NativeNames.find(ActualType);
        if (Found == NativeNames.end())
            return std::unexpected(ReflectionError::UnknownType);
        const TypeInfo* Actual = Find(Found->second);
        if (!Actual)
            return std::unexpected(ReflectionError::UnknownType);
        ObjectView Start(Address, ActualType, !bReadOnly);
        if (ActualType == TargetType)
            return Start;

        struct Node
        {
            const TypeInfo* Type;
            ObjectView View;
        };
        std::vector<Node> Pending{{Actual, Start}};
        std::optional<ObjectView> Match;
        for (std::size_t Index = 0; Index < Pending.size(); ++Index)
        {
            for (const BaseInfo& Base : Pending[Index].Type->Bases)
            {
                const TypeInfo* Parent = Find(Base.Name);
                if (!Parent)
                    continue;
                ObjectView Adjusted = Base.Upcast(Pending[Index].View);
                if (!Adjusted.Address())
                    continue;
                if (Parent->NativeType == TargetType)
                {
                    if (Match && Match->Address() != Adjusted.Address())
                        return std::unexpected(ReflectionError::AmbiguousMember);
                    Match = Adjusted;
                    continue;
                }
                const bool bVisited = std::ranges::any_of(Pending, [&](const Node& NodeValue)
                {
                    return NodeValue.Type == Parent && NodeValue.View.Address() == Adjusted.Address();
                });
                if (!bVisited)
                    Pending.push_back({Parent, Adjusted});
            }
        }
        if (Match)
            return *Match;
        return std::unexpected(ReflectionError::TypeMismatch);
    }

    ReflectionResult TypeRegistry::EnumFromString(std::string_view TypeName, std::string_view Name) const
    {
        auto* Type = Find(TypeName);
        if (!Type)
            return std::unexpected(ReflectionError::UnknownType);
        if (Type->Kind != TypeKind::Enum)
            return std::unexpected(ReflectionError::TypeMismatch);
        auto Item = std::ranges::find(Type->EnumEntries, Name, &EnumEntry::Name);
        if (Item == Type->EnumEntries.end())
            return std::unexpected(ReflectionError::UnknownEnumName);
        return Item->Value;
    }

    std::expected<std::string, ReflectionError> TypeRegistry::EnumToString(const std::any& Value) const
    {
        auto It = NativeNames.find(Value.type());
        if (It == NativeNames.end())
            return std::unexpected(ReflectionError::UnknownType);
        const auto* Type = Find(It->second);
        if (Type->Kind != TypeKind::Enum)
            return std::unexpected(ReflectionError::TypeMismatch);
        for (const auto& Item : Type->EnumEntries)
        {
            if (Item.Equals(Item.Value, Value))
                return Item.Name;
        }
        return std::unexpected(ReflectionError::UnknownEnumValue);
    }

    CreationResult TypeRegistry::Create(std::string_view Name, std::span<const std::any> Args,
                                        std::string_view Signature) const
    {
        const auto* Type = Find(Name);
        if (!Type)
            return std::unexpected(ReflectionError::UnknownType);
        const ConstructorInfo* Selected = nullptr;
        ArgumentMatch Best;
        bool bAmbiguous = false;
        auto Error = ReflectionError::NotConstructible;
        for (const auto& Constructor : Type->Constructors)
        {
            if (!Signature.empty() && Signature != Constructor.Signature)
                continue;
            if (Error == ReflectionError::NotConstructible)
                Error = ReflectionError::ArgumentCount;
            if (Args.size() < Constructor.RequiredArguments || Args.size() > Constructor.ParameterTypes.size())
                continue;
            Error = ReflectionError::TypeMismatch;
            auto Match = MatchArguments(Constructor.ParameterTypes, Args);
            if (!Match)
                continue;
            if (!Selected || Match->Conversions < Best.Conversions)
            {
                Selected = &Constructor;
                Best = std::move(*Match);
                bAmbiguous = false;
            }
            else if (Match->Conversions == Best.Conversions)
                bAmbiguous = true;
        }
        if (!Selected)
            return std::unexpected(Error);
        if (bAmbiguous)
            return std::unexpected(ReflectionError::AmbiguousOverload);
        return Selected->Create(Best.Converted.empty() ? Args : std::span<const std::any>(Best.Converted));
    }

    std::vector<TypeRegistry::Subobject> TypeRegistry::Hierarchy(std::type_index Type, ObjectView View,
                                                                bool bStatic) const
    {
        const auto Found = NativeNames.find(Type);
        if (Found == NativeNames.end())
            return {};

        std::vector<Subobject> Nodes{{Find(Found->second), View, 0}};
        for (std::size_t Index = 0; Index < Nodes.size(); ++Index)
        {
            const auto Current = Nodes[Index];
            for (const auto& Base : Current.Type->Bases)
            {
                const auto* Parent = Find(Base.Name);
                if (!Parent)
                    continue;
                ObjectView Adjusted = bStatic ? ObjectView{} : Base.Upcast(Current.View);
                const bool bVisited = std::ranges::any_of(Nodes, [&](const auto& Node)
                {
                    return Node.Type == Parent && Node.View.Identity == Adjusted.Identity;
                });
                if (!bVisited)
                    Nodes.push_back({Parent, Adjusted, Current.Depth + 1});
            }
        }
        return Nodes;
    }

    std::expected<const PropertyInfo*, ReflectionError> TypeRegistry::LookupProperty(
        std::type_index Type, ObjectView& View, std::string_view Name) const
    {
        auto Found = NativeNames.find(Type);
        if (Found == NativeNames.end())
            return std::unexpected(ReflectionError::UnknownType);
        return LookupProperty(*Find(Found->second), View, Name);
    }

    std::expected<const PropertyInfo*, ReflectionError> TypeRegistry::LookupProperty(
        const TypeInfo& Root, ObjectView& View, std::string_view Name) const
    {
        // 每条继承路径独立应用名字隐藏。不同分支不能仅按深度决定优先级。
        const PropertyInfo* Selected = nullptr;
        ObjectView SelectedView;
        auto Visit = [&](auto& Self, const TypeInfo& Current, ObjectView Receiver) -> bool
        {
            auto It = std::ranges::find(Current.Properties, Name, &PropertyInfo::Name);
            if (It != Current.Properties.end())
            {
                if (Selected && (Selected != &*It || (!It->bStatic && SelectedView.Identity != Receiver.Identity)))
                    return false;
                Selected = &*It;
                SelectedView = Receiver;
                return true;
            }
            for (const auto& Base : Current.Bases)
            {
                if (auto* Parent = Find(Base.Name))
                {
                    if (!Self(Self, *Parent, Receiver.Identity ? Base.Upcast(Receiver) : ObjectView{}))
                        return false;
                }
            }
            return true;
        };
        if (!Visit(Visit, Root, View))
            return std::unexpected(ReflectionError::AmbiguousMember);
        if (!Selected || (!View.Identity && !Selected->bStatic))
            return std::unexpected(ReflectionError::UnknownMember);
        View = SelectedView;
        return Selected;
    }

    ReflectionResult TypeRegistry::GetStaticProperty(std::string_view Owner, std::string_view Name) const
    {
        const auto* Type = Find(Owner);
        if (!Type)
            return std::unexpected(ReflectionError::UnknownType);
        ObjectView View;
        auto Field = LookupProperty(*Type, View, Name);
        if (!Field)
            return std::unexpected(Field.error());
        return (*Field)->Read(View);
    }

    WriteResult TypeRegistry::SetStaticProperty(std::string_view Owner, std::string_view Name,
                                                const std::any& Value) const
    {
        const auto* Type = Find(Owner);
        if (!Type)
            return std::unexpected(ReflectionError::UnknownType);
        ObjectView View;
        auto Field = LookupProperty(*Type, View, Name);
        if (!Field)
            return std::unexpected(Field.error());
        if (!(*Field)->Write)
            return std::unexpected(ReflectionError::ReadOnly);
        return (*Field)->Write(View, Value);
    }

    ReflectionResult TypeRegistry::Dispatch(std::type_index Type, ObjectView View, bool bStatic, bool bConst,
                                            std::string_view Name, std::span<const std::any> Args,
                                            std::string_view Signature) const
    {
        auto Root = NativeNames.find(Type);
        if (Root == NativeNames.end())
            return std::unexpected(ReflectionError::UnknownType);
        // 无基类的常见调用直接使用栈上视图，只有继承查询才构造遍历队列。
        const Subobject Single{Find(Root->second), View, 0};
        std::vector<Subobject> Inherited;
        std::span<const Subobject> Nodes(&Single, 1);
        if (!Single.Type->Bases.empty())
        {
            Inherited = Hierarchy(Type, View, bStatic);
            Nodes = Inherited;
        }

        bool bFoundName = false;
        bool bFoundArity = false;
        bool bRequiresMutable = false;
        bool bAmbiguous = false;
        const MethodInfo* Selected = nullptr;
        std::vector<std::any> SelectedArgs;
        std::tuple<std::size_t, std::size_t, bool> BestRank{};

        for (const auto& Node : Nodes)
        {
            for (const auto& Method : Node.Type->Methods)
            {
                if (Method.bStatic != bStatic || Method.Name != Name || (!Signature.empty() && Method.Type != Signature))
                    continue;
                bFoundName = true;
                if (Args.size() < Method.RequiredArguments || Args.size() > Method.ParameterTypes.size())
                    continue;
                bFoundArity = true;

                auto Match = MatchArguments(Method.ParameterTypes, Args);
                if (!Match)
                    continue;
                if (bConst && !Method.bConst)
                {
                    bRequiresMutable = true;
                    continue;
                }

                // 依次比较转换次数、继承深度和 const 限定。同级歧义不会触发用户代码。
                const auto Rank = std::tuple{Match->Conversions, Node.Depth, Method.bConst};
                if (!Selected || Rank < BestRank)
                {
                    Selected = &Method;
                    SelectedArgs = std::move(Match->Converted);
                    View = Node.View;
                    BestRank = Rank;
                    bAmbiguous = false;
                }
                else if (Rank == BestRank)
                    bAmbiguous = true;
            }
        }
        if (bAmbiguous)
            return std::unexpected(ReflectionError::AmbiguousOverload);
        if (Selected)
            return Selected->Call(View, SelectedArgs.empty() ? Args : std::span<const std::any>(SelectedArgs));
        if (bRequiresMutable)
            return std::unexpected(ReflectionError::ReadOnly);
        if (!bFoundName)
            return std::unexpected(ReflectionError::UnknownMember);
        return std::unexpected(bFoundArity ? ReflectionError::TypeMismatch : ReflectionError::ArgumentCount);
    }
}
