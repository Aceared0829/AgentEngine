#pragma once

#include <AgentEngine/Reflection/Types.h>

#include <any>
#include <map>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>
#include <vector>

namespace AgentEngine::Interop
{
    /** 生成器/宿主可携带稳定错误码；N-API 边界映射为带 code 的 JS Error。 */
    class Error : public std::runtime_error
    {
    public:
        std::string Code;
        Error(std::string Code, std::string Message)
            : std::runtime_error(std::move(Message)), Code(std::move(Code)) {}
    };

    class Registry;

    /** 复合值的原生类型引用；ClassHandle 表示 any 中携带 NativeObject 而不是原生存储类型。 */
    struct ValueRef
    {
        std::type_index Type{typeid(void)};
        bool ClassHandle = false;
    };

    enum class ValueKind { Optional, Sequence, FixedArray, Map, Set };

    /**
     * 复合原生类型的擦除描述。回调只使用 std::any 与原生容器，不接触 N-API；
     * 生成器登记一次，N-API 在标量/结构体/类判断前按 NativeType 查找并递归转换。
     */
    struct ValueDescriptor
    {
        ValueKind Kind = ValueKind::Optional;
        std::type_index NativeType{typeid(void)};
        ValueRef Element{};
        ValueRef Key{};
        ValueRef Value{};
        std::size_t FixedSize = 0;
        std::any (*MakeNone)() = nullptr;
        std::any (*MakeSome)(const std::any&) = nullptr;
        bool (*HasValue)(const std::any&) = nullptr;
        std::any (*GetValue)(const std::any&) = nullptr;
        std::any (*MakeSequence)(std::span<const std::any>) = nullptr;
        std::vector<std::any> (*GetSequence)(const std::any&) = nullptr;
        std::any (*MakeMap)(std::span<const std::pair<std::any, std::any>>) = nullptr;
        std::vector<std::pair<std::any, std::any>> (*GetMap)(const std::any&) = nullptr;
        std::any (*MakeSet)(std::span<const std::any>) = nullptr;
        std::vector<std::any> (*GetSet)(const std::any&) = nullptr;
    };

    /** 生成器已经规范化的类对象返回值；borrowed 对象不转移所有权。 */
    struct NativeObject
    {
        const void* Pointer = nullptr;
        std::type_index Type{typeid(void)};
        bool ReadOnly = true;
        /** 仅作为 unique_ptr 返回值的所有权传输载体；进入包装对象后由包装持有。 */
        std::shared_ptr<AgentEngine::DynamicObject> Owned{};
    };

    template<class T>
    NativeObject Borrow(T* Pointer, bool bReadOnly = true)
    {
        return {Pointer, typeid(T), bReadOnly};
    }

    /** 自由函数描述。Parameters 是原生存储类型；类指针/引用参数在 any 中携带 NativeObject。 */
    struct Function
    {
        std::string Name;
        std::vector<std::type_index> Parameters;
        std::any (*Invoke)(std::span<const std::any>) = nullptr;
        /** max 表示未指定/要求完整参数；其他值（含 0）表示实际最少实参数。 */
        static constexpr std::size_t FullArguments = std::numeric_limits<std::size_t>::max();
        std::size_t RequiredArguments = FullArguments;
        /** 空表示自由函数；静态成员填写所属 TypeExport 的完整 TS 名称。 */
        std::string OwnerType;
        /** 与 Parameters 等长，用于输入转换错误上下文。 */
        std::vector<std::string> ParameterNames;
    };

    /**
     * 成员属性描述。结构体使用 Read/TypeExport::Construct；类使用 ReadObject/WriteObject。
     * 后两组入口由生成器构造 ObjectView 后访问 TypeRegistry，运行时不得直接读取原生字段。
     */
    struct Property
    {
        std::string Name;
        std::string NativeName;
        bool ReadOnly = true;
        std::any (*Read)(const std::any&) = nullptr;
        std::any (*ReadObject)(const Registry&, const NativeObject&) = nullptr;
        void (*WriteObject)(const Registry&, const NativeObject&, const std::any&) = nullptr;
    };

    /** 实例方法描述。Signature 原样传给 TypeRegistry::InvokeExact 以区分重载。 */
    struct Method
    {
        std::string Name;
        std::string NativeName;
        std::string Signature;
        std::any (*Invoke)(const AgentEngine::ObjectView&, std::span<const std::any>) = nullptr;
        std::any (*InvokeObject)(const Registry&, const NativeObject&, std::span<const std::any>) = nullptr;
        /** 与原生参数等长，用于输入转换错误上下文。 */
        std::vector<std::string> ParameterNames;
    };

    /** 类型导出同时保留 TS 名称和原生反射描述；两者不要求相同。 */
    struct TypeExport
    {
        std::string Name;
        AgentEngine::TypeKind Kind{AgentEngine::TypeKind::Class};
        /** 阶段三继承能力预留；阶段一生成器应保持 false。 */
        bool Subclassable = false;
        std::vector<Property> Properties;
        std::vector<Method> Methods;
        std::vector<std::string> ConstructorSignatures;
        AgentEngine::TypeInfo (*Describe)() = nullptr;
        /** 结构体按 Properties 顺序接收已转换字段并返回原生值 any。 */
        std::any (*Construct)(std::span<const std::any>) = nullptr;
        /** 类工厂把 DynamicObject 归一化为 NativeObject，供包装和身份表使用。 */
        NativeObject (*Handle)(const AgentEngine::DynamicObject&) = nullptr;
        /** 含对象参数的类构造：生成器把 NativeObject 解包为真实存储类型后调用 TypeRegistry::Create。 */
        AgentEngine::CreationResult (*CreateObject)(const Registry&, std::span<const std::any>,
                                                     std::string_view Signature) = nullptr;
        /** AddType 校验后缓存，N-API 热路径不重复调用 Describe。 */
        std::string NativeName;
        std::type_index NativeType{typeid(void)};
    };

    /** 模块静态值。Get/Set 可以直接绑定，也可以转调 TypeRegistry 的静态属性访问。 */
    struct StaticValue
    {
        std::string Name;
        std::string NativeName;
        std::type_index Type{typeid(void)};
        bool ReadOnly = true;
        std::any (*Get)(const Registry&) = nullptr;
        void (*Set)(const Registry&, const std::any&) = nullptr;
        /** 空表示命名空间变量；类静态字段填写所属 TypeExport 的完整 TS 名称。 */
        std::string OwnerType;
    };

    /**
     * 每个 addon/宿主会话独立的描述注册表。所有 Add 操作先完整校验再统一提交，
     * 冲突时不会留下部分注册。注册完成后可复制为 N-API 层的稳定快照。
     */
    class Registry
    {
    public:
        [[nodiscard]] RegistrationResult AddFunction(Function Entry);
        [[nodiscard]] RegistrationResult AddType(TypeExport Entry);
        [[nodiscard]] RegistrationResult AddStaticValue(StaticValue Entry);
        /** 登记复合值描述；相同形状重复登记幂等，形状冲突返回错误且不覆盖。 */
        [[nodiscard]] RegistrationResult AddDescriptor(ValueDescriptor Entry);

        /** 按完整 C++ 限定名查找原生反射类型。 */
        const AgentEngine::TypeInfo* Find(std::string_view NativeName) const;
        /** 按原生 type_index 查找已登记类型。 */
        const AgentEngine::TypeInfo* FindNative(std::type_index Type) const;
        /** 按复合原生 type_index 查找值描述；未登记返回 nullptr。 */
        const ValueDescriptor* FindDescriptor(std::type_index Type) const;

        AgentEngine::TypeRegistry& Types() { return Reflection; }
        const AgentEngine::TypeRegistry& Types() const { return Reflection; }

        std::span<const Function> Functions() const { return FunctionEntries; }
        std::span<const TypeExport> TypeExports() const { return TypeEntries; }
        std::span<const StaticValue> StaticValues() const { return StaticEntries; }

    private:
        [[nodiscard]] RegistrationResult ReserveName(std::string_view Name, std::string_view Kind,
                                                       std::string_view OwnerType = {},
                                                       std::string_view RegisteringType = {});

        AgentEngine::TypeRegistry Reflection;
        std::vector<Function> FunctionEntries;
        std::vector<TypeExport> TypeEntries;
        std::vector<StaticValue> StaticEntries;
        std::map<std::string, std::string, std::less<>> ExportNames;
        std::map<std::string, std::string, std::less<>> ExportOwners;
        std::map<std::type_index, std::string> NativeNames;
        std::map<std::type_index, ValueDescriptor> Descriptors;
    };
}
