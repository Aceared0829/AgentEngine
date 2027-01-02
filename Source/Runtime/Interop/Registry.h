#pragma once

#include <AgentEngine/Reflection/Delegate.h>
#include <AgentEngine/Reflection/Types.h>

#include <any>
#include <atomic>
#include <cstddef>
#include <deque>
#include <expected>
#include <functional>
#include <map>
#include <limits>
#include <unordered_map>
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

    /** 取消失败的稳定错误码，JS 侧映射为 AgentError.code === "CANCELLED"。 */
    inline Error CancelledError(std::string Message = "Operation cancelled")
    {
        return Error("CANCELLED", std::move(Message));
    }

    /**
     * 取消指定脚本环境里仍存活的桥接 FCancellationSource（含鸭子类型临时源和脚本持有的 CancellationSource）。
     * ScriptEnv 为空则取消全部环境。QuickJS Host::Impl::DestroyRuntimeState 必须在调用 ShutdownEnv 之前，
     * 对每个 napi_env 调用本函数；否则等待取消的工作线程会把环境关闭卡住。
     */
    void CancelBridgedAsync(void* ScriptEnv) noexcept;

    using ScriptTask = std::move_only_function<void()>;
    using ScriptSyncTask = std::move_only_function<std::any()>;

    /** 引擎无关的脚本线程调度接口；具体后端负责线程安全函数和关闭生命周期。 */
    class ScriptDispatcher
    {
    public:
        virtual ~ScriptDispatcher() = default;
        virtual bool IsScriptThread() const = 0;
        /** 异步投递到脚本线程；不阻塞调用方，环境关闭返回 false。 */
        virtual bool Post(ScriptTask Task) = 0;
        /** 同步投递并等待结果；已在脚本线程时内联执行，关闭/超时返回 Error。 */
        virtual std::expected<std::any, Error> InvokeSync(ScriptSyncTask Task) = 0;
    };

    using ScriptDispatcherPtr = std::shared_ptr<ScriptDispatcher>;

    class Registry;

    /**
     * 脚本代理的类型擦除回调。Context 由创建方持有，N-API 层用其弱引用 JS 派生对象；
     * 回调不接触 Node 头文件，由生成器生成的代理类经 ProxyState 调用。
     */
    struct ProxyCallbacks
    {
        std::any (*Invoke)(void* Context, std::string_view Name, std::span<const std::any> Args,
                           bool* bInvoked) = nullptr;
        bool (*HasOverride)(void* Context, std::string_view Name) = nullptr;
        void (*Destroy)(void* Context) = nullptr;
    };

    /** 脚本代理持有的虚调用回派状态；析构时调用 Destroy 释放上下文。 */
    class ProxyState
    {
    public:
        ProxyState(void* Context, ProxyCallbacks Callbacks);
        ~ProxyState();
        ProxyState(const ProxyState&) = delete;
        ProxyState& operator=(const ProxyState&) = delete;

        /** 调用 JS 覆盖实现；参数与返回值使用原生存储类型 any。bInvoked 表示是否存在覆盖。 */
        std::any Invoke(std::string_view Name, std::span<const std::any> Args,
                        bool* bInvoked = nullptr) const;
        /** JS 派生对象是否提供了不同于基类原型的同名方法。 */
        bool HasOverride(std::string_view Name) const;
        /** 当前进行中的回派层数；回派期间 dispose 被拒绝，避免销毁代理造成 UAF。 */
        std::size_t ActiveDepth() const noexcept { return Active->load(std::memory_order_relaxed); }
        /** 供跨线程回派持有活动计数，避免超时返回后提前解除 dispose 保护。 */
        std::shared_ptr<std::atomic<std::size_t>> ActiveToken() const noexcept { return Active; }

    private:
        struct ActiveGuard
        {
            explicit ActiveGuard(const ProxyState& InState) noexcept : Counter(InState.Active)
            {
                Counter->fetch_add(1, std::memory_order_relaxed);
            }
            ~ActiveGuard()
            {
                Counter->fetch_sub(1, std::memory_order_relaxed);
            }
            ActiveGuard(const ActiveGuard&) = delete;
            ActiveGuard& operator=(const ActiveGuard&) = delete;
            std::shared_ptr<std::atomic<std::size_t>> Counter;
        };

        void* Context;
        ProxyCallbacks Callbacks;
        mutable std::shared_ptr<std::atomic<std::size_t>> Active{
            std::make_shared<std::atomic<std::size_t>>(0)};
    };

    /** 复合值的原生类型引用；ClassHandle 表示 any 中携带 NativeObject 而不是原生存储类型。 */
    struct ValueRef
    {
        std::type_index Type{typeid(void)};
        bool ClassHandle = false;

        bool operator==(const ValueRef&) const = default;
    };

    enum class ValueKind { Optional, Sequence, FixedArray, Map, Set, Bytes, Variant };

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
        /** Bytes：span 视图参数在异步调用中由后端深拷贝保活；其他容器类型总是拷贝。 */
        bool bBytesView = false;
        std::any (*MakeBytes)(std::span<const std::byte>) = nullptr;
        std::span<const std::byte> (*GetBytes)(const std::any&) = nullptr;
        /** Variant：按 Alternative 索引构造/读取 std::variant。 */
        std::vector<ValueRef> Alternatives;
        std::any (*MakeVariant)(std::size_t Index, const std::any& Value) = nullptr;
        std::size_t (*GetVariantIndex)(const std::any& Value) = nullptr;
        std::any (*GetVariantValue)(const std::any& Value) = nullptr;
    };

    /** 生成器已经规范化的类对象返回值；borrowed 对象不转移所有权。 */
    struct NativeObject
    {
        const void* Pointer = nullptr;
        std::type_index Type{typeid(void)};
        bool ReadOnly = true;
        /** 仅作为 unique_ptr 返回值的所有权传输载体；进入包装对象后由包装持有。 */
        std::shared_ptr<AgentEngine::DynamicObject> Owned{};
        /** 调用/转换期间的保活引用，不作为所有权转移。 */
        std::shared_ptr<AgentEngine::DynamicObject> Lifetime{};
    };

    template<class T>
    NativeObject Borrow(T* Pointer, bool bReadOnly = true)
    {
        return {Pointer, typeid(T), bReadOnly};
    }

    /** 引擎无关的脚本回调；生成的委托操作把类型化参数装箱后调用它。 */
    class DelegateCallback
    {
    public:
        virtual ~DelegateCallback() = default;
        virtual std::any Invoke(std::span<const std::any> Args) = 0;
    };

    using DelegateCallbackPtr = std::shared_ptr<DelegateCallback>;

    /** ToJS 识别委托值的载体；State 持有委托状态，Type 是 C++ 委托类型。 */
    struct NativeDelegate
    {
        std::shared_ptr<void> State;
        std::type_index Type{typeid(void)};
        bool EventOnly = false;
    };

    /**
     * 委托的类型擦除描述。回调只使用 std::any 和 DelegateCallback，不接触具体 JS 引擎；
     * 生成的适配代码提供类型化的 Add/Bind/Invoke/Broadcast 包装。
     */
    struct DelegateDescriptor
    {
        std::string Name;
        std::string NativeName;
        std::type_index NativeType{typeid(void)};
        bool Multicast = false;
        bool EventOnly = false;
        bool ThreadSafe = false;
        std::shared_ptr<void> (*CreateState)() = nullptr;
        std::any (*MakeNative)(std::shared_ptr<void> State) = nullptr;
        bool (*IsAlive)(const void* State) = nullptr;
        FDelegateHandle (*Add)(void* State, DelegateCallbackPtr Callback) = nullptr;
        bool (*Remove)(void* State, FDelegateHandle Handle) = nullptr;
        void (*Clear)(void* State) = nullptr;
        bool (*IsBound)(const void* State) = nullptr;
        bool (*Bind)(void* State, DelegateCallbackPtr Callback) = nullptr;
        void (*Unbind)(void* State) = nullptr;
        std::any (*Invoke)(void* State, std::span<const std::any> Args) = nullptr;
        void (*Broadcast)(void* State, std::span<const std::any> Args) = nullptr;
        std::vector<std::type_index> ParameterTypes;
        std::vector<std::string> ParameterNames;
        std::type_index ReturnType{typeid(void)};
    };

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

    /** TSAsync 自由函数描述；Invoke 在工作线程执行，N-API 负责 Promise 完成。 */
    struct AsyncFunction
    {
        std::string Name;
        std::vector<std::type_index> Parameters;
        std::any (*Invoke)(std::span<const std::any>) = nullptr;
        static constexpr std::size_t FullArguments = std::numeric_limits<std::size_t>::max();
        std::size_t RequiredArguments = FullArguments;
        std::string OwnerType;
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
        /** 安装期解析的原生字段描述；由 Registry::Resolve 填充。 */
        const AgentEngine::PropertyInfo* NativeProperty = nullptr;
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
        /** 纯虚 TSOverride 方法；JS 派生类必须实现，且不能直接调用基类原型。 */
        bool PureVirtual = false;
        /** 回派返回值转回原生 any 时使用的存储类型；void 为空 any。 */
        std::type_index ReturnType{typeid(void)};
        /** 脚本代理上的非虚基类实现（super/基类原型调用），避免再次虚分派回 JS。 */
        std::any (*InvokeBaseObject)(const Registry&, const NativeObject&, std::span<const std::any>) = nullptr;
        /** TSAsync 方法由 N-API 在工作线程执行 InvokeObject 并返回 Promise。 */
        bool Async = false;
        /** TSThreadSafe 允许非 JS 线程通过 ScriptDispatcher::InvokeSync 回派。 */
        bool ThreadSafe = false;
    };

    /** 类型导出同时保留 TS 名称和原生反射描述；两者不要求相同。 */
    struct TypeExport
    {
        std::string Name;
        AgentEngine::TypeKind Kind{AgentEngine::TypeKind::Class};
        /** 允许 TypeScript extends 派生；需要 CreateProxy 与至少一个导出构造。 */
        bool Subclassable = false;
        std::vector<Property> Properties;
        std::vector<Method> Methods;
        std::vector<std::string> ConstructorSignatures;
        /** 与 ConstructorSignatures 平行；空表示全部 public（兼容旧模块）。 */
        std::vector<bool> ConstructorPublic;
        /** 与 ConstructorSignatures 平行；每项与该构造参数等长。空表示错误上下文退回序号。 */
        std::vector<std::vector<std::string>> ConstructorParameterNames;
        AgentEngine::TypeInfo (*Describe)() = nullptr;
        /** 结构体按 Properties 顺序接收已转换字段并返回原生值 any。 */
        std::any (*Construct)(std::span<const std::any>) = nullptr;
        /** 类工厂把 DynamicObject 归一化为 NativeObject，供包装和身份表使用。 */
        NativeObject (*Handle)(const AgentEngine::DynamicObject&) = nullptr;
        /** 含对象参数的类构造：生成器把 NativeObject 解包为真实存储类型后调用 TypeRegistry::Create。 */
        AgentEngine::CreationResult (*CreateObject)(const Registry&, std::span<const std::any>,
                                                     std::string_view Signature) = nullptr;
        /** Subclassable 类的脚本代理工厂；生成器创建代理并持有传入的 ProxyState。 */
        AgentEngine::CreationResult (*CreateProxy)(const Registry&, std::span<const std::any>,
                                                   std::string_view Signature,
                                                   std::shared_ptr<ProxyState>) = nullptr;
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
        [[nodiscard]] RegistrationResult AddAsyncFunction(AsyncFunction Entry);
        [[nodiscard]] RegistrationResult AddType(TypeExport Entry);
        [[nodiscard]] RegistrationResult AddStaticValue(StaticValue Entry);
        /** 登记复合值描述；相同形状重复登记幂等，形状冲突返回错误且不覆盖。 */
        [[nodiscard]] RegistrationResult AddDescriptor(ValueDescriptor Entry);
        /** 登记委托类型；名称和原生类型都必须唯一。 */
        [[nodiscard]] RegistrationResult AddDelegate(DelegateDescriptor Entry);
        /** 解析并缓存导出成员对应的原生描述；应在所有 AddType 完成后调用。 */
        void Resolve();
        /** 将另一个模块的类型、值描述符与委托合并进当前注册表；失败时保持当前注册表不变。 */
        [[nodiscard]] RegistrationResult MergeFrom(const Registry& Other);
        /** 在调用方持有的副本上原地合并模块类型；模块导出名按模块隔离，失败时副本可能部分修改。 */
        [[nodiscard]] RegistrationResult MergeFromInPlace(const Registry& Other);

        /** 按完整 C++ 限定名查找原生反射类型。 */
        const AgentEngine::TypeInfo* Find(std::string_view NativeName) const;
        /** 按原生 type_index 查找已登记类型。 */
        const AgentEngine::TypeInfo* FindNative(std::type_index Type) const;
        /** 按复合原生 type_index 查找值描述；未登记返回 nullptr。 */
        const ValueDescriptor* FindDescriptor(std::type_index Type) const;
        /** 按 C++ 委托类型查找描述；未登记返回 nullptr。 */
        const DelegateDescriptor* FindDelegate(std::type_index Type) const;

        AgentEngine::TypeRegistry& Types() { return Reflection; }
        const AgentEngine::TypeRegistry& Types() const { return Reflection; }

        std::span<const Function> Functions() const { return FunctionEntries; }
        std::span<const AsyncFunction> AsyncFunctions() const { return AsyncFunctionEntries; }
        const std::deque<TypeExport>& TypeExports() const { return TypeEntries; }
        std::span<const StaticValue> StaticValues() const { return StaticEntries; }
        const std::deque<DelegateDescriptor>& Delegates() const { return DelegateEntries; }

    private:
        [[nodiscard]] RegistrationResult ReserveName(std::string_view Name, std::string_view Kind,
                                                       std::string_view OwnerType = {},
                                                       std::string_view RegisteringType = {});
        [[nodiscard]] RegistrationResult AddTypeInternal(TypeExport Entry, bool bReserveExportName);
        [[nodiscard]] RegistrationResult AddDelegateInternal(DelegateDescriptor Entry,
                                                             bool bReserveExportName);

        AgentEngine::TypeRegistry Reflection;
        std::vector<Function> FunctionEntries;
        std::vector<AsyncFunction> AsyncFunctionEntries;
        std::deque<TypeExport> TypeEntries;
        std::vector<StaticValue> StaticEntries;
        std::map<std::string, std::string, std::less<>> ExportNames;
        std::map<std::string, std::string, std::less<>> ExportOwners;
        std::unordered_map<std::type_index, std::string> NativeNames;
        std::unordered_map<std::type_index, ValueDescriptor> Descriptors;
        std::deque<DelegateDescriptor> DelegateEntries;
        std::unordered_map<std::type_index, std::size_t> DelegateIndex;
    };
}
