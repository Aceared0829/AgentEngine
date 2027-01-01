#include <AgentEngine/Interop/Registry.h>

#include <algorithm>
#include <set>
#include <stdexcept>
#include <utility>

namespace AgentEngine::Interop
{
    ProxyState::ProxyState(void* InContext, ProxyCallbacks InCallbacks)
        : Context(InContext), Callbacks(InCallbacks) {}

    ProxyState::~ProxyState()
    {
        if (Context && Callbacks.Destroy)
            Callbacks.Destroy(Context);
    }

    std::any ProxyState::Invoke(std::string_view Name, std::span<const std::any> Args,
                                bool* bInvoked) const
    {
        ActiveGuard Guard(*this);
        if (!Callbacks.Invoke)
            throw Error("INTERNAL_ERROR", "Proxy state has no invoke callback");
        return Callbacks.Invoke(Context, Name, Args, bInvoked);
    }

    bool ProxyState::HasOverride(std::string_view Name) const
    {
        ActiveGuard Guard(*this);
        if (!Callbacks.HasOverride)
            return false;
        return Callbacks.HasOverride(Context, Name);
    }

    namespace
    {
        const AgentEngine::PropertyInfo* FindNativeProperty(const AgentEngine::TypeRegistry& Types,
                                                            const AgentEngine::TypeInfo* Type,
                                                            std::string_view Name,
                                                            std::set<std::string, std::less<>>& Seen)
        {
            if (!Type || !Seen.insert(Type->Name).second)
                return nullptr;
            for (const auto& Property : Type->Properties)
                if (Property.Name == Name)
                    return &Property;
            for (const auto& Base : Type->Bases)
                if (const auto* BaseType = Types.Find(Base.Name))
                    if (const auto* Result = FindNativeProperty(Types, BaseType, Name, Seen))
                        return Result;
            return nullptr;
        }

        std::string DescribeName(std::string_view Name, std::string_view Kind)
        {
            return std::string(Kind) + " '" + std::string(Name) + "'";
        }

        bool HasDuplicateNames(const auto& Entries)
        {
            std::map<std::string, int, std::less<>> Counts;
            for (const auto& Entry : Entries)
                if (!Entry.Name.empty() && ++Counts[Entry.Name] > 1)
                    return true;
            return false;
        }

        bool SameDescriptor(const ValueDescriptor& Left, const ValueDescriptor& Right)
        {
            // 形状相同即视为同一描述，保留首份回调；多个模块可为同一复合类型生成不同地址的等价回调。
            return Left.Kind == Right.Kind && Left.NativeType == Right.NativeType &&
                   Left.Element.Type == Right.Element.Type &&
                   Left.Element.ClassHandle == Right.Element.ClassHandle &&
                   Left.Key.Type == Right.Key.Type && Left.Key.ClassHandle == Right.Key.ClassHandle &&
                   Left.Value.Type == Right.Value.Type &&
                   Left.Value.ClassHandle == Right.Value.ClassHandle &&
                   Left.FixedSize == Right.FixedSize &&
                   Left.bBytesView == Right.bBytesView &&
                   Left.Alternatives.size() == Right.Alternatives.size() &&
                   Left.Alternatives == Right.Alternatives;
        }

        std::string DescribeDescriptor(std::type_index Type)
        {
            return Type == typeid(void) ? std::string("<void>") : std::string(Type.name());
        }
    }

    RegistrationResult Registry::ReserveName(std::string_view Name, std::string_view Kind,
                                             std::string_view OwnerType,
                                             std::string_view RegisteringType)
    {
        if (Name.empty())
            return std::unexpected("Empty " + std::string(Kind) + " export name");
        if (auto It = ExportNames.find(Name); It != ExportNames.end())
            return std::unexpected("Duplicate TS export " + DescribeName(Name, Kind) + " and " +
                                   DescribeName(Name, It->second));

        if (!OwnerType.empty())
        {
            const auto Prefix = std::string(OwnerType) + '.';
            const auto Member = Name.starts_with(Prefix) ? Name.substr(Prefix.size()) : std::string_view{};
            if (Member.empty() || Member.find('.') != std::string_view::npos)
                return std::unexpected("Static member '" + std::string(Name) + "' is not a direct child of '" +
                                       std::string(OwnerType) + "'");
        }

        // 名称同时描述值路径。只有显式声明 OwnerType 的静态成员可以挂在类构造函数下。
        for (std::string_view Path = Name; !Path.empty();)
        {
            const auto Dot = Path.rfind('.');
            const auto Parent = Dot == std::string_view::npos ? std::string_view{} : Path.substr(0, Dot);
            if (!Parent.empty())
            {
                if (auto It = ExportNames.find(Parent); It != ExportNames.end())
                {
                    const bool bOwnedStaticChild = !OwnerType.empty() && Parent == OwnerType &&
                                                   (It->second == "class" || It->second == "struct");
                    if (!bOwnedStaticChild)
                        return std::unexpected("TS export path conflict between " +
                                               DescribeName(Parent, It->second) + " and " +
                                               DescribeName(Name, Kind));
                }
            }
            if (Dot == std::string_view::npos)
                break;
            Path = Parent;
        }
        for (auto It = ExportNames.lower_bound(Name); It != ExportNames.end(); ++It)
        {
            if (!It->first.starts_with(Name))
                break;
            if (It->first.size() == Name.size() || It->first[Name.size()] != '.')
                continue;
            bool bPendingStaticChild = false;
            if (!RegisteringType.empty())
            {
                auto Owner = ExportOwners.find(It->first);
                bPendingStaticChild = Owner != ExportOwners.end() && Owner->second == RegisteringType;
            }
            if (!bPendingStaticChild)
                return std::unexpected("TS export path conflict between " + DescribeName(Name, Kind) +
                                       " and " + DescribeName(It->first, It->second));
        }
        return {};
    }

    RegistrationResult Registry::AddFunction(Function Entry)
    {
        if (!Entry.Invoke)
            return std::unexpected("Function '" + Entry.Name + "' has no invoke adapter");
        if (Entry.RequiredArguments != Function::FullArguments &&
            Entry.RequiredArguments > Entry.Parameters.size())
            return std::unexpected("Function '" + Entry.Name + "' has an invalid required argument count");
        if (!Entry.ParameterNames.empty() && Entry.ParameterNames.size() != Entry.Parameters.size())
            return std::unexpected("Function '" + Entry.Name + "' has mismatched parameter names");
        if (auto Result = ReserveName(Entry.Name, "function", Entry.OwnerType); !Result)
            return Result;

        auto PendingFunctions = FunctionEntries;
        PendingFunctions.push_back(std::move(Entry));
        auto PendingNames = ExportNames;
        PendingNames.emplace(PendingFunctions.back().Name, "function");
        auto PendingOwners = ExportOwners;
        if (!PendingFunctions.back().OwnerType.empty())
            PendingOwners.emplace(PendingFunctions.back().Name, PendingFunctions.back().OwnerType);
        FunctionEntries = std::move(PendingFunctions);
        ExportNames = std::move(PendingNames);
        ExportOwners = std::move(PendingOwners);
        return {};
    }

    RegistrationResult Registry::AddAsyncFunction(AsyncFunction Entry)
    {
        if (!Entry.Invoke)
            return std::unexpected("Async function '" + Entry.Name + "' has no invoke adapter");
        if (Entry.RequiredArguments != AsyncFunction::FullArguments &&
            Entry.RequiredArguments > Entry.Parameters.size())
            return std::unexpected("Async function '" + Entry.Name + "' has an invalid required argument count");
        if (!Entry.ParameterNames.empty() && Entry.ParameterNames.size() != Entry.Parameters.size())
            return std::unexpected("Async function '" + Entry.Name + "' has mismatched parameter names");
        if (auto Result = ReserveName(Entry.Name, "async function", Entry.OwnerType); !Result)
            return Result;
        AsyncFunctionEntries.push_back(std::move(Entry));
        ExportNames.emplace(AsyncFunctionEntries.back().Name, "async function");
        if (!AsyncFunctionEntries.back().OwnerType.empty())
            ExportOwners.emplace(AsyncFunctionEntries.back().Name, AsyncFunctionEntries.back().OwnerType);
        return {};
    }

    RegistrationResult Registry::AddType(TypeExport Entry)
    {
        return AddTypeInternal(std::move(Entry), true);
    }

    RegistrationResult Registry::AddTypeInternal(TypeExport Entry, bool bReserveExportName)
    {
        if (!Entry.Describe)
            return std::unexpected("Type '" + Entry.Name + "' has no native description");
        const std::string_view ExportKind = Entry.Kind == AgentEngine::TypeKind::Class ? "class" :
                                            Entry.Kind == AgentEngine::TypeKind::Struct ? "struct" : "enum";
        const auto RegisteringType = Entry.Kind == AgentEngine::TypeKind::Class ||
                                             Entry.Kind == AgentEngine::TypeKind::Struct
                                         ? Entry.Name : std::string_view{};
        if (bReserveExportName)
        {
            if (auto Result = ReserveName(Entry.Name, ExportKind, {}, RegisteringType); !Result)
                return Result;
        }
        else if (Entry.Name.empty())
        {
            return std::unexpected("Empty type export name");
        }
        if (HasDuplicateNames(Entry.Properties))
            return std::unexpected("Type '" + Entry.Name + "' has duplicate property names");
        if (HasDuplicateNames(Entry.Methods))
            return std::unexpected("Type '" + Entry.Name + "' has duplicate method names");
        if (!Entry.ConstructorPublic.empty() &&
            Entry.ConstructorPublic.size() != Entry.ConstructorSignatures.size())
            return std::unexpected("Type '" + Entry.Name +
                                   "' has mismatched constructor visibility entries");
        if (!Entry.ConstructorParameterNames.empty() &&
            Entry.ConstructorParameterNames.size() != Entry.ConstructorSignatures.size())
            return std::unexpected("Type '" + Entry.Name +
                                   "' has mismatched constructor parameter names");
        if (Entry.Subclassable)
        {
            if (!Entry.CreateProxy)
                return std::unexpected("Subclassable class '" + Entry.Name + "' has no proxy factory");
            if (Entry.ConstructorSignatures.empty())
                return std::unexpected("Subclassable class '" + Entry.Name + "' has no exported constructor");
        }

        for (const auto& Property : Entry.Properties)
        {
            if (Property.Name.empty() || Property.NativeName.empty())
                return std::unexpected("Type '" + Entry.Name + "' has an unnamed property");
            if (std::ranges::any_of(Entry.Methods, [&](const Method& M) { return M.Name == Property.Name; }))
                return std::unexpected("Type '" + Entry.Name + "' has property/method name conflict at '" +
                                       Property.Name + "'");
            if (Entry.Kind == AgentEngine::TypeKind::Struct)
            {
                if (!Property.Read)
                    return std::unexpected("Struct property '" + Entry.Name + "." + Property.Name +
                                           "' has no field reader");
            }
            else if (!Property.ReadObject || (!Property.ReadOnly && !Property.WriteObject))
                return std::unexpected("Class property '" + Entry.Name + "." + Property.Name +
                                       "' has no object accessor");
        }
        for (const auto& Method : Entry.Methods)
        {
            if (Method.Name.empty() || Method.NativeName.empty() || Method.Signature.empty() ||
                (!Method.Invoke && !Method.InvokeObject))
                return std::unexpected("Type '" + Entry.Name + "' has an incomplete method description");
            if (Entry.Kind == AgentEngine::TypeKind::Class && !Method.InvokeObject)
                return std::unexpected("Class method '" + Entry.Name + "." + Method.Name +
                                       "' has no object invoke adapter");
        }
        if (Entry.Kind == AgentEngine::TypeKind::Struct)
        {
            if (!Entry.Construct)
                return std::unexpected("Struct '" + Entry.Name + "' has no value factory");
        }
        else if (Entry.Kind == AgentEngine::TypeKind::Class && !Entry.Handle)
            return std::unexpected("Class '" + Entry.Name + "' has no DynamicObject handle adapter");

        AgentEngine::TypeInfo Native;
        try
        {
            Native = Entry.Describe();
        }
        catch (const std::exception& Error)
        {
            return std::unexpected("Describing type '" + Entry.Name + "' failed: " + Error.what());
        }
        catch (...)
        {
            return std::unexpected("Describing type '" + Entry.Name + "' failed");
        }
        if (Native.Name.empty() || Native.NativeType == typeid(void))
            return std::unexpected("Type '" + Entry.Name + "' has an incomplete native description");
        if (Native.Kind != Entry.Kind)
            return std::unexpected("Type '" + Entry.Name +
                                   "' disagrees with its native TypeInfo kind");
        if (Entry.Subclassable && Native.Constructors.empty())
            return std::unexpected("Subclassable class '" + Entry.Name + "' has no native constructor");
        for (std::size_t Index = 0; Index < Entry.ConstructorParameterNames.size(); ++Index)
        {
            const auto& Names = Entry.ConstructorParameterNames[Index];
            const auto It = std::ranges::find(Native.Constructors, Entry.ConstructorSignatures[Index],
                                               &AgentEngine::ConstructorInfo::Signature);
            if (It != Native.Constructors.end() && Names.size() != It->ParameterTypes.size())
                return std::unexpected("Type '" + Entry.Name +
                                       "' has mismatched constructor parameter names");
        }
        for (const auto& Method : Entry.Methods)
        {
            if (Method.ParameterNames.empty())
                continue;
            auto NativeMethod = std::ranges::find(Native.Methods, Method.NativeName, &AgentEngine::MethodInfo::Name);
            if (NativeMethod != Native.Methods.end() && NativeMethod->Type == Method.Signature &&
                NativeMethod->ParameterTypes.size() != Method.ParameterNames.size())
                return std::unexpected("Method '" + Entry.Name + "." + Method.Name +
                                       "' has mismatched parameter names");
        }

        // 先完成全部校验，再向现有容器追加，保证已有 TypeExport/TypeInfo 指针在合并时保持稳定。
        const auto NativeName = Native.Name;
        const auto NativeType = Native.NativeType;
        if (Reflection.Find(NativeName))
            return std::unexpected("Duplicate reflected type " + NativeName);
        if (NativeNames.contains(NativeType))
            return std::unexpected("Duplicate native type " + NativeName);
        if (auto Result = Reflection.Add(std::move(Native)); !Result)
            return Result;
        const std::string ExportName = Entry.Name;
        Entry.NativeName = NativeName;
        Entry.NativeType = NativeType;
        TypeEntries.push_back(std::move(Entry));
        NativeNames.emplace(NativeType, NativeName);
        if (bReserveExportName)
            ExportNames.emplace(ExportName, std::string(ExportKind));
        return {};
    }

    RegistrationResult Registry::AddStaticValue(StaticValue Entry)
    {
        if (!Entry.Get || Entry.Type == typeid(void))
            return std::unexpected("Static value '" + Entry.Name + "' has an incomplete description");
        if (!Entry.ReadOnly && !Entry.Set)
            return std::unexpected("Writable static value '" + Entry.Name + "' has no setter");
        if (auto Result = ReserveName(Entry.Name, "static value", Entry.OwnerType); !Result)
            return Result;

        auto PendingValues = StaticEntries;
        PendingValues.push_back(std::move(Entry));
        auto PendingNames = ExportNames;
        PendingNames.emplace(PendingValues.back().Name, "static value");
        auto PendingOwners = ExportOwners;
        if (!PendingValues.back().OwnerType.empty())
            PendingOwners.emplace(PendingValues.back().Name, PendingValues.back().OwnerType);
        StaticEntries = std::move(PendingValues);
        ExportNames = std::move(PendingNames);
        ExportOwners = std::move(PendingOwners);
        return {};
    }

    RegistrationResult Registry::MergeFrom(const Registry& Other)
    {
        Registry Pending = *this;
        if (auto Result = Pending.MergeFromInPlace(Other); !Result)
            return Result;
        *this = std::move(Pending);
        return {};
    }

    RegistrationResult Registry::MergeFromInPlace(const Registry& Other)
    {
        if (this == &Other)
            return {};
        // 模块导出名只在单个模块内唯一；合并时按原生类型归一化，不把其他模块的 TS 名与当前模块冲突。
        for (const auto& Entry : Other.TypeEntries)
        {
            if (Entry.NativeName.empty() || Entry.NativeType == typeid(void))
                return std::unexpected("Type export '" + Entry.Name + "' has no native description");
            if (const auto* Existing = Reflection.Find(Entry.NativeName))
            {
                if (Existing->NativeType != Entry.NativeType)
                    return std::unexpected("Conflicting native type '" + Entry.NativeName +
                                           "' for module type '" + Entry.Name + "'");
                if (const auto Mapped = NativeNames.find(Entry.NativeType);
                    Mapped != NativeNames.end() && Mapped->second != Entry.NativeName)
                    return std::unexpected("Conflicting native type '" + Entry.NativeName +
                                           "' for module type '" + Entry.Name + "'");
                NativeNames.emplace(Entry.NativeType, Entry.NativeName);
                const bool bHasExport = std::any_of(
                    TypeEntries.begin(), TypeEntries.end(),
                    [&](const TypeExport& ExistingEntry)
                    { return ExistingEntry.NativeType == Entry.NativeType; });
                if (!bHasExport)
                {
                    TypeExport Copy = Entry;
                    TypeEntries.push_back(std::move(Copy));
                }
                continue;
            }
            if (NativeNames.contains(Entry.NativeType))
                return std::unexpected("Conflicting native type '" + Entry.NativeName +
                                       "' for module type '" + Entry.Name + "'");
            if (auto Result = AddTypeInternal(Entry, false); !Result)
                return Result;
        }
        // 反射表中的未导出类型可以与导出类型以任意顺序出现：上面的循环已处理已存在反射类型，
        // 这里只补入没有 TypeExport 的反射类型。
        if (auto Result = Reflection.MergeFrom(Other.Reflection); !Result)
            return Result;
        for (const auto& [Type, Descriptor] : Other.Descriptors)
        {
            (void)Type;
            if (auto Result = AddDescriptor(Descriptor); !Result)
                return Result;
        }
        for (const auto& Delegate : Other.DelegateEntries)
        {
            if (const auto* Existing = FindDelegate(Delegate.NativeType))
            {
                if (Existing->Name != Delegate.Name || Existing->NativeName != Delegate.NativeName)
                    return std::unexpected("Conflicting delegate native type '" + Delegate.NativeName + "'");
                continue;
            }
            if (auto Result = AddDelegateInternal(Delegate, false); !Result)
                return Result;
        }
        Resolve();
        return {};
    }

    const AgentEngine::TypeInfo* Registry::Find(std::string_view NativeName) const
    {
        return Reflection.Find(NativeName);
    }

    const AgentEngine::TypeInfo* Registry::FindNative(std::type_index Type) const
    {
        auto It = NativeNames.find(Type);
        return It == NativeNames.end() ? nullptr : Reflection.Find(It->second);
    }

    void Registry::Resolve()
    {
        for (auto& Entry : TypeEntries)
        {
            const auto* Native = Reflection.Find(Entry.NativeName);
            for (auto& Property : Entry.Properties)
            {
                std::set<std::string, std::less<>> Seen;
                Property.NativeProperty = FindNativeProperty(Reflection, Native, Property.NativeName, Seen);
            }
        }
    }

    RegistrationResult Registry::AddDescriptor(ValueDescriptor Entry)
    {
        if (Entry.NativeType == typeid(void))
            return std::unexpected("Value descriptor has no native type");
        const auto NativeName = DescribeDescriptor(Entry.NativeType);
        switch (Entry.Kind)
        {
            case ValueKind::Optional:
                if (Entry.Element.Type == typeid(void))
                    return std::unexpected("Optional descriptor for '" + NativeName +
                                           "' has no element type");
                if (!Entry.MakeNone || !Entry.MakeSome || !Entry.HasValue || !Entry.GetValue)
                    return std::unexpected("Optional descriptor for '" + NativeName +
                                           "' has incomplete callbacks");
                break;
            case ValueKind::Sequence:
                if (Entry.Element.Type == typeid(void))
                    return std::unexpected("Sequence descriptor for '" + NativeName +
                                           "' has no element type");
                if (!Entry.MakeSequence || !Entry.GetSequence)
                    return std::unexpected("Sequence descriptor for '" + NativeName +
                                           "' has incomplete callbacks");
                break;
            case ValueKind::FixedArray:
                if (Entry.Element.Type == typeid(void))
                    return std::unexpected("Fixed-array descriptor for '" + NativeName +
                                           "' has no element type");
                if (!Entry.MakeSequence || !Entry.GetSequence)
                    return std::unexpected("Fixed-array descriptor for '" + NativeName +
                                           "' has incomplete callbacks");
                break;
            case ValueKind::Map:
                if (Entry.Key.Type == typeid(void) || Entry.Value.Type == typeid(void))
                    return std::unexpected("Map descriptor for '" + NativeName +
                                           "' has incomplete key/value types");
                if (!Entry.MakeMap || !Entry.GetMap)
                    return std::unexpected("Map descriptor for '" + NativeName +
                                           "' has incomplete callbacks");
                break;
            case ValueKind::Set:
                if (Entry.Element.Type == typeid(void))
                    return std::unexpected("Set descriptor for '" + NativeName +
                                           "' has no element type");
                if (!Entry.MakeSet || !Entry.GetSet)
                    return std::unexpected("Set descriptor for '" + NativeName +
                                           "' has incomplete callbacks");
                break;
            case ValueKind::Bytes:
                if (!Entry.MakeBytes || !Entry.GetBytes)
                    return std::unexpected("Bytes descriptor for '" + NativeName +
                                           "' has incomplete callbacks");
                break;
            case ValueKind::Variant:
                if (Entry.Alternatives.empty())
                    return std::unexpected("Variant descriptor for '" + NativeName +
                                           "' has no alternatives");
                for (const auto& Alternative : Entry.Alternatives)
                    if (Alternative.Type == typeid(void))
                        return std::unexpected("Variant descriptor for '" + NativeName +
                                               "' has an incomplete alternative");
                if (!Entry.MakeVariant || !Entry.GetVariantIndex || !Entry.GetVariantValue)
                    return std::unexpected("Variant descriptor for '" + NativeName +
                                           "' has incomplete callbacks");
                break;
            default:
                return std::unexpected("Value descriptor for '" + NativeName + "' has an unknown kind");
        }

        if (auto It = Descriptors.find(Entry.NativeType); It != Descriptors.end())
        {
            if (SameDescriptor(It->second, Entry))
                return {};
            return std::unexpected("Conflicting value descriptor for native type '" + NativeName + "'");
        }
        Descriptors.emplace(Entry.NativeType, std::move(Entry));
        return {};
    }

    RegistrationResult Registry::AddDelegate(DelegateDescriptor Entry)
    {
        return AddDelegateInternal(std::move(Entry), true);
    }

    RegistrationResult Registry::AddDelegateInternal(DelegateDescriptor Entry, bool bReserveExportName)
    {
        if (Entry.Name.empty() || Entry.NativeName.empty())
            return std::unexpected("Delegate descriptor has an empty name");
        if (Entry.NativeType == typeid(void))
            return std::unexpected("Delegate descriptor has no native type");
        if (Entry.EventOnly && !Entry.Multicast)
            return std::unexpected("Event-only delegate must be multicast");
        if (!Entry.CreateState || !Entry.MakeNative || !Entry.IsAlive || !Entry.IsBound)
            return std::unexpected("Delegate '" + Entry.Name + "' has incomplete callbacks");
        if (Entry.Multicast)
        {
            if (!Entry.Add || !Entry.Remove || !Entry.Clear || !Entry.Broadcast)
                return std::unexpected("Multicast delegate '" + Entry.Name + "' has incomplete callbacks");
        }
        else if (!Entry.Bind || !Entry.Unbind || !Entry.Invoke)
        {
            return std::unexpected("Single-cast delegate '" + Entry.Name + "' has incomplete callbacks");
        }
        if (!Entry.ParameterNames.empty() && Entry.ParameterNames.size() != Entry.ParameterTypes.size())
            return std::unexpected("Delegate '" + Entry.Name + "' has mismatched parameter names");
        if (DelegateIndex.find(Entry.NativeType) != DelegateIndex.end())
            return std::unexpected("Duplicate delegate native type '" + Entry.NativeName + "'");
        if (bReserveExportName)
        {
            if (auto Result = ReserveName(Entry.Name, "delegate"); !Result)
                return Result;
        }
        DelegateIndex.emplace(Entry.NativeType, DelegateEntries.size());
        DelegateEntries.push_back(std::move(Entry));
        if (bReserveExportName)
            ExportNames.emplace(DelegateEntries.back().Name, "delegate");
        return {};
    }

    const DelegateDescriptor* Registry::FindDelegate(std::type_index Type) const
    {
        auto It = DelegateIndex.find(Type);
        return It == DelegateIndex.end() ? nullptr : &DelegateEntries[It->second];
    }

    const ValueDescriptor* Registry::FindDescriptor(std::type_index Type) const
    {
        auto It = Descriptors.find(Type);
        return It == Descriptors.end() ? nullptr : &It->second;
    }
}
