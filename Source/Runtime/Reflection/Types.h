#pragma once

#include "DynamicObject.h"
#include <algorithm>
#include <typeindex>
#include <map>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AgentEngine
{
    /** 注册成功时无附加值，失败时返回包含冲突来源的诊断。 */
    using RegistrationResult = std::expected<void, std::string>;

    /** 反射声明的 C++ 类型类别。 */
    enum class TypeKind { Enum, Struct, Class };

    /** 一条直接继承关系。转换入口由 C++ 编译器处理子对象偏移和虚基类。 */
    struct BaseInfo
    {
        std::string Name;
        ObjectView (*Upcast)(const ObjectView&);
        bool bVirtualBase = false;
    };

    /** 按声明顺序保存真实枚举常量，别名共用值时优先返回首个名称。 */
    struct EnumEntry
    {
        std::string Name;
        std::any Value;
        bool (*Equals)(const std::any&, const std::any&);
    };

    template<class E> requires std::is_enum_v<E>
    EnumEntry BindEnumEntry(std::string Name, E Value)
    {
        return {std::move(Name), Value, [](const std::any& A, const std::any& B)
        {
            auto* Left = std::any_cast<E>(&A);
            auto* Right = std::any_cast<E>(&B);
            return Left && Right && *Left == *Right;
        }};
    }

    /** Base 与 Super 兼容，指向首个直接基类。Bases 保存完整的直接基类列表。 */
    struct TypeInfo
    {
        std::string Name;
        TypeKind Kind;
        std::string Base;
        /** 当前类型直接声明且有标记的属性和方法。查询继承成员时按继承层级查找。 */
        std::vector<PropertyInfo> Properties;
        std::vector<MethodInfo> Methods;
        std::map<std::string, std::string> EnumValues;
        std::type_index NativeType{typeid(void)};
        std::vector<BaseInfo> Bases;
        std::vector<ConstructorInfo> Constructors;
        std::vector<EnumEntry> EnumEntries;
        CreationResult (*DefaultConstruct)() = nullptr;
    };

    /** 最近一次成功注册覆盖同 typeid，供强类型 JSON 在没有调用方注册表时取字段描述。 */
    void PublishJsonType(const TypeInfo& Type);

    struct FDynamicInspection
    {
        const TypeInfo* Type = nullptr;
        ObjectView View;

        FDynamicInspection(const TypeInfo* InType, ObjectView InView)
            : Type(InType), View(InView) {}
    };

    /** 宿主持有的类型描述集合。注册完成后允许多个调用方同时读取。 */
    class TypeRegistry
    {
    public:
        /** 按限定名注册，重复名称返回错误并保留原记录。 */
        [[nodiscard]] RegistrationResult Add(TypeInfo Type)
        {
            if (Type.NativeType != typeid(void) && NativeNames.contains(Type.NativeType))
                return std::unexpected("Duplicate native type " + Type.Name);
            auto [Entry, Added] = Types.try_emplace(Type.Name, std::move(Type));
            if (!Added)
                return std::unexpected("Duplicate reflected type " + Entry->first);
            if (Entry->second.NativeType != typeid(void))
                NativeNames.emplace(Entry->second.NativeType, Entry->first);
            PublishJsonType(Entry->second);
            return {};
        }

        /** 合并另一个注册表中的类型；同名同原生类型幂等，冲突返回错误。 */
        [[nodiscard]] RegistrationResult MergeFrom(const TypeRegistry& Other)
        {
            for (const auto& [Name, Type] : Other.Types)
            {
                if (const auto* Existing = Find(Name))
                {
                    if (Existing->NativeType != Type.NativeType)
                        return std::unexpected("Conflicting reflected type " + Name);
                    continue;
                }
                if (auto Result = Add(Type); !Result)
                    return Result;
            }
            return {};
        }

        /** 查找完整的 C++ 限定名。未找到返回 nullptr，借用的记录随注册表销毁而失效。 */
        const TypeInfo* Find(std::string_view Name) const
        {
            auto It = Types.find(Name);
            return It == Types.end() ? nullptr : &It->second;
        }

        /** 按原生 type_index 查找，供 JSON 编解码按 C++ 类型取回调用方注册表记录。 */
        const TypeInfo* Find(std::type_index Native) const
        {
            auto It = NativeNames.find(Native);
            return It == NativeNames.end() ? nullptr : Find(It->second);
        }

        /** 运行时按枚举限定名和枚举项名称取回真实的原生枚举值。 */
        [[nodiscard]] ReflectionResult EnumFromString(std::string_view TypeName, std::string_view Name) const;

        /** 通过原生枚举类型解析名称。未知名称不会默认为零。 */
        template<class E> requires std::is_enum_v<E>
        [[nodiscard]] std::expected<E, ReflectionError> EnumFromString(std::string_view Name) const
        {
            auto It = NativeNames.find(typeid(E));
            if (It == NativeNames.end())
                return std::unexpected(ReflectionError::UnknownType);
            auto Result = EnumFromString(It->second, Name);
            if (!Result)
                return std::unexpected(Result.error());
            if (auto* Value = std::any_cast<E>(&*Result))
                return *Value;
            return std::unexpected(ReflectionError::TypeMismatch);
        }

        /** 接受原生枚举或 GetProperty 返回的 any，精确匹配已注册的枚举类型。 */
        [[nodiscard]] std::expected<std::string, ReflectionError> EnumToString(const std::any& Value) const;

        /** 将已登记类型的完整对象视图沿继承关系转换为指定基类；多路径歧义返回 AmbiguousMember。 */
        [[nodiscard]] std::expected<ObjectView, ReflectionError> Upcast(
            std::type_index ActualType, const void* Address, bool bReadOnly,
            std::type_index TargetType) const;

        /** 按属性名直接访问原生容器。序列使用索引，映射与集合使用键。 */
        template<class T>
        [[nodiscard]] ReflectionResult AccessContainer(T& Object, std::string_view Name, ContainerOperation Op,
                                                        const std::any& Key = {}, const std::any& Value = {}) const
        {
            auto [Type, View] = Resolve(Object);
            if (!View.Identity)
                return std::unexpected(ReflectionError::InvalidObject);
            auto Field = LookupProperty(Type, View, Name);
            if (!Field)
                return std::unexpected(Field.error());
            auto* Container = (*Field)->Container;
            if (!Container)
                return std::unexpected(ReflectionError::NotContainer);
            return Container->Access(View, Op, Key, Value);
        }

        /** 按限定名创建对象。签名可取自 ConstructorInfo::Signature，空签名请求自动匹配。 */
        [[nodiscard]] CreationResult Create(std::string_view Name, std::span<const std::any> Args = {},
                                            std::string_view Signature = {}) const;

        /** 静态字段按类型名访问，无需实例。 */
        [[nodiscard]] ReflectionResult GetStaticProperty(std::string_view Owner, std::string_view Name) const;
        [[nodiscard]] WriteResult SetStaticProperty(std::string_view Owner, std::string_view Name,
                                                    const std::any& Value) const;

        /** 多态对象优先按实际注册类型查找。 */
        template<class T>
        [[nodiscard]] ReflectionResult GetProperty(T& Object, std::string_view Name) const
        {
            auto [Type, View] = Resolve(Object);
            if (!View.Identity)
                return std::unexpected(ReflectionError::InvalidObject);
            auto Property = LookupProperty(Type, View, Name);
            if (!Property)
                return std::unexpected(Property.error());
            return (*Property)->Read(View);
        }

        /** 写入支持无损数值转换。只读对象、只读字段和错误类型均保留原值。 */
        template<class T>
        [[nodiscard]] WriteResult SetProperty(T& Object, std::string_view Name, const std::any& Value) const
        {
            auto [Type, View] = Resolve(Object);
            if (!View.Identity)
                return std::unexpected(ReflectionError::InvalidObject);
            auto Property = LookupProperty(Type, View, Name);
            if (!Property)
                return std::unexpected(Property.error());
            if (!(*Property)->Write)
                return std::unexpected(ReflectionError::ReadOnly);
            return (*Property)->Write(View, Value);
        }

        /** 按名称和参数类型选择方法。可写对象优先选择同签名的非 const 重载。 */
        template<class T>
        [[nodiscard]] ReflectionResult Invoke(T& Object, std::string_view Name,
                                              std::span<const std::any> Args = {}) const
        {
            return InvokeExact(Object, Name, {}, Args);
        }

        /** 指定 MethodInfo::Type 以区分值参数和常量引用等具有相同动态值类型的签名。 */
        template<class T>
        [[nodiscard]] ReflectionResult InvokeExact(T& Object, std::string_view Name,
                                                   std::string_view Signature,
                                                   std::span<const std::any> Args = {}) const
        {
            auto [Type, View] = Resolve(Object);
            if (!View.Identity)
                return std::unexpected(ReflectionError::InvalidObject);
            return Dispatch(Type, View, false, std::is_const_v<T>, Name, Args, Signature);
        }

        /** 按限定类型名调用静态成员，沿所有已注册的直接基类查找。 */
        [[nodiscard]] ReflectionResult InvokeStatic(std::string_view Owner, std::string_view Name,
                                                    std::span<const std::any> Args = {},
                                                    std::string_view Signature = {}) const
        {
            const TypeInfo* Type = Find(Owner);
            if (!Type)
                return std::unexpected(ReflectionError::UnknownType);
            return Dispatch(Type->NativeType, ObjectView{}, true, false, Name, Args, Signature);
        }

        [[nodiscard]] FDynamicInspection Inspect(const DynamicObject& Object) const
        {
            if (!Object.Instance)
                return FDynamicInspection{nullptr, EmptyView()};
            auto Found = NativeNames.find(Object.NativeType);
            if (Found == NativeNames.end())
                return FDynamicInspection{nullptr, EmptyView()};
            const TypeInfo* Type = Find(Found->second);
            if (!Type)
                return FDynamicInspection{nullptr, EmptyView()};
            return FDynamicInspection{Type, Object.Borrow(Object.Instance.get(), true)};
        }

        [[nodiscard]] FDynamicInspection Inspect(DynamicObject& Object) const
        {
            if (!Object.Instance)
                return FDynamicInspection{nullptr, EmptyView()};
            auto Found = NativeNames.find(Object.NativeType);
            if (Found == NativeNames.end())
                return FDynamicInspection{nullptr, EmptyView()};
            const TypeInfo* Type = Find(Found->second);
            if (!Type)
                return FDynamicInspection{nullptr, EmptyView()};
            return FDynamicInspection{Type, Object.Borrow(Object.Instance.get(), false)};
        }

        /** JSON 只有类型擦除后的地址，不能走带具体类型的公开 ObjectView 构造。 */
        [[nodiscard]] static ObjectView MakeView(const void* Address, std::type_index Type, bool bMutable)
        {
            return ObjectView(Address, Type, bMutable);
        }

        [[nodiscard]] static ObjectView EmptyView()
        {
            return ObjectView();
        }

    private:
        /** 将原生对象和动态句柄统一为借用视图，const 句柄只产生只读视图。 */
        template<class T>
        std::pair<std::type_index, ObjectView> Resolve(T& Object) const
        {
            if constexpr (std::is_same_v<std::remove_cv_t<T>, DynamicObject>)
            {
                if (!Object)
                    return {typeid(void), ObjectView{}};
                return {Object.NativeType, Object.Borrow(Object.Instance.get(), std::is_const_v<T>)};
            }
            else
            {
                // 多态基类可能位于对象中间。仅在实际类型已登记时使用完整对象地址。
                if constexpr (std::is_polymorphic_v<T>)
                {
                    if (NativeNames.contains(typeid(Object)))
                        return {typeid(Object), ObjectView(dynamic_cast<const void*>(&Object),
                                                         typeid(Object), !std::is_const_v<T>)};
                }
                return {typeid(T), ObjectView(Object)};
            }
        }

        ReflectionResult Dispatch(std::type_index Type, ObjectView View, bool bStatic, bool bConst,
                                  std::string_view Name, std::span<const std::any> Args,
                                  std::string_view Signature) const;

        struct Subobject
        {
            const TypeInfo* Type;
            ObjectView View;
            std::size_t Depth;
        };

        /** 广度优先遍历，保留非虚菱形中的不同子对象，合并共享虚基类。 */
        std::vector<Subobject> Hierarchy(std::type_index Type, ObjectView View, bool bStatic) const;

        std::expected<const PropertyInfo*, ReflectionError> LookupProperty(
            std::type_index Type, ObjectView& View, std::string_view Name) const;

        /** 静态属性可直接按类型记录查找，支持没有原生 type_index 的命名空间作用域。 */
        std::expected<const PropertyInfo*, ReflectionError> LookupProperty(
            const TypeInfo& Type, ObjectView& View, std::string_view Name) const;

        std::map<std::string, TypeInfo, std::less<>> Types;
        // 保留名称而非指向表内元素的裸指针，使注册表复制后仍能独立查询。
        std::map<std::type_index, std::string> NativeNames;
    };
}
