#pragma once

#include <AgentEngine/Core/Async/Cancellation.h>
#include <AgentEngine/Core/Memory/ByteBuffer.h>
#include <AgentEngine/Interop/Registry.h>
#include <node_api.h>

#include <any>
#include <array>
#include <atomic>
#include <compare>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace AgentEngine::Interop::Detail
{
    struct JsErrorPending {};

    enum class WrapperKind : std::uint32_t
    {
        Object,
        Delegate,
        DelegateHandle,
        External,
        Module,
        CancellationToken,
        CancellationSource,
    };

    /** 所有 N-API 原生包装的公共基类；先转回 WrapperHeader 再校验 Kind，避免错型强转 UB。 */
    struct WrapperHeader
    {
        static constexpr std::uint64_t MagicValue = 0x4147454E54575250ULL;
        std::uint64_t Magic = MagicValue;
        WrapperKind Kind;
        explicit WrapperHeader(WrapperKind InKind) noexcept : Kind(InKind) {}
    };

    struct IdentityKey
    {
        const void* Pointer;
        std::type_index Type;
        bool ReadOnly;
        auto operator<=>(const IdentityKey&) const = default;
    };

    struct EnvTypeHub;
    struct ExternalData;

    struct Runtime : std::enable_shared_from_this<Runtime>
    {
        explicit Runtime(Registry Source, std::shared_ptr<EnvTypeHub> InHub,
                         std::shared_ptr<const Registry> InSnapshot = {});
        ~Runtime();

        Registry ModuleTypes;
        std::shared_ptr<EnvTypeHub> Hub;
        /** 不可变类型快照；仅脚本线程读取，工作线程在派发时捕获自己的 shared_ptr 副本。 */
        std::shared_ptr<const Registry> TypeSnapshot;
        std::uint64_t SeenTypesGeneration = 0;
        napi_env Env = nullptr;
        std::map<std::string, napi_ref, std::less<>> Constructors;
        std::unordered_map<std::type_index, const TypeInfo*> NativeTypes;
        std::unordered_map<std::type_index, const TypeExport*> TypeExports;
        std::unordered_map<std::type_index, const DelegateDescriptor*> Delegates;
        /** 继承成员安装期需要覆盖纯虚标志时保存稳定地址的 Method 副本。 */
        std::deque<Method> InheritedMethods;
        bool FastScalars = false;
        std::thread::id Thread{};
        ScriptDispatcherPtr Dispatcher;
        napi_ref DelegateHandleConstructor = nullptr;
        napi_ref DelegateConstructor = nullptr;
        napi_ref MulticastDelegateConstructor = nullptr;
        napi_ref EventDelegateConstructor = nullptr;
        std::unordered_set<napi_ref> DelegateCallbackRefs;
        std::atomic<bool> EnvAlive{true};
        void* CleanupHookArg = nullptr;

        const Registry& Types() const { return *TypeSnapshot; }
        std::shared_ptr<const Registry> SnapshotTypes() const { return TypeSnapshot; }
        void RebuildTypeMaps();
        void AdoptTypesSnapshot(std::shared_ptr<const Registry> Snapshot);
        void RefreshTypesSnapshot();
        void RegisterEnvironmentCleanup();
        void ReleaseEnvironmentReferences(bool bFromCleanupHook = false) noexcept;
        void RefreshFastScalars();
    };

    struct ObjectRecord;

    struct IdentityEntry
    {
        napi_env Env = nullptr;
        napi_ref Reference = nullptr;
        ObjectRecord* Record = nullptr;
    };

    struct NapiReference
    {
        napi_env Env = nullptr;
        napi_ref Reference = nullptr;
        explicit operator bool() const noexcept { return Env && Reference; }
    };

    /**
     * 同一 napi_env 内多个独立挂载模块共享的类型与身份中心。
     * Types 聚合各模块的类型/描述符/委托；Identity 共享对象包装表，保证跨模块 === 与只读视图一致。
     */
    struct EnvTypeHub : std::enable_shared_from_this<EnvTypeHub>
    {
        struct CleanupArg
        {
            std::shared_ptr<EnvTypeHub> Hub;
            napi_env Env = nullptr;
            napi_ref PublishedKey = nullptr;
        };

        EnvTypeHub();
        ~EnvTypeHub();

        /** 当前不可变类型快照；所有访问都必须持有 Mutex。 */
        std::shared_ptr<const Registry> Types = std::make_shared<Registry>();
        /** 保留所有历史快照，确保外部持有的 TypeInfo/TypeExport/Method 指针在 COW 后仍有效。 */
        std::vector<std::shared_ptr<const Registry>> SnapshotHistory;
        std::atomic<std::uint64_t> TypesGeneration{0};
        std::unordered_set<napi_env> Environments;
        std::unordered_map<napi_env, CleanupArg*> CleanupArgs;
        std::map<IdentityKey, IdentityEntry> Identity;
        std::vector<std::weak_ptr<Runtime>> Runtimes;
        std::mutex Mutex;
        /** 保护 Identity；持锁期间禁止调用可能重入 JS 的 N-API。 */
        std::mutex IdentityMutex;
        struct CancellationConstructors
        {
            napi_ref Token = nullptr;
            napi_ref Source = nullptr;
            ExternalData* CallbackData = nullptr;
        };
        std::unordered_map<napi_env, CancellationConstructors> CancellationBindings;

        [[nodiscard]] RegistrationResult PrepareTypes(const Registry& Module,
                                                      std::shared_ptr<const Registry>& OutSnapshot);
        void CommitTypes(std::shared_ptr<const Registry> Snapshot);
        [[nodiscard]] RegistrationResult Merge(const Registry& Module);
        void AddRuntime(const std::shared_ptr<Runtime>& Runtime);
        [[nodiscard]] NapiReference FindConstructor(std::string_view Name);
        void AddEnvironment(napi_env Env);
        void DetachEnvironment(napi_env Env, bool bFromCleanupHook);
        bool InsertIdentity(const IdentityKey& Key, napi_env Env, napi_ref Reference, ObjectRecord* Record);
        void RemoveIdentity(const IdentityKey& Key, napi_ref ExpectedReference, ObjectRecord* Self,
                            bool bInvalidateSiblings,
                            std::vector<std::pair<napi_env, napi_ref>>& OutReferences);
    };

    std::shared_ptr<EnvTypeHub> GetOrCreateEnvTypeHub(napi_env Env);

    struct DelegateRecord : WrapperHeader
    {
        static constexpr WrapperKind KindTag = WrapperKind::Delegate;
        static constexpr napi_type_tag TypeTag{0x4147454E54444C47ULL, 0x9E3779B97F4A7C15ULL};
        DelegateRecord(std::shared_ptr<Runtime> InOwner, std::shared_ptr<void> InState,
                       const DelegateDescriptor* InDescriptor, bool bInEventOnly)
            : WrapperHeader(KindTag), Owner(std::move(InOwner)), State(std::move(InState)),
              Descriptor(InDescriptor), EventOnly(bInEventOnly)
        {
        }

        std::shared_ptr<Runtime> Owner;
        std::shared_ptr<void> State;
        const DelegateDescriptor* Descriptor = nullptr;
        bool EventOnly = false;
    };

    struct DelegateHandleRecord : WrapperHeader
    {
        static constexpr WrapperKind KindTag = WrapperKind::DelegateHandle;
        static constexpr napi_type_tag TypeTag{0x4147454E5448444CULL, 0x9E3779B97F4A7C16ULL};
        DelegateHandleRecord(std::shared_ptr<Runtime> InOwner, std::shared_ptr<void> InState,
                             const DelegateDescriptor* InDescriptor, FDelegateHandle InHandle,
                             bool bInDisposed)
            : WrapperHeader(KindTag), Owner(std::move(InOwner)), State(std::move(InState)),
              Descriptor(InDescriptor), Handle(std::move(InHandle)), Disposed(bInDisposed)
        {
        }

        std::shared_ptr<Runtime> Owner;
        std::shared_ptr<void> State;
        const DelegateDescriptor* Descriptor = nullptr;
        FDelegateHandle Handle;
        bool Disposed = false;
    };

    /** 跨线程回派借用参数的存活保护；超时返回前等待当前访问退出并标记失效，防止 UAF。 */
    struct BorrowScope
    {
        std::mutex Mutex;
        std::condition_variable Cv;
        bool Valid = true;
        std::size_t ActiveCalls = 0;

        bool TryEnter()
        {
            std::lock_guard Lock(Mutex);
            if (!Valid)
                return false;
            ++ActiveCalls;
            return true;
        }

        void Leave()
        {
            std::lock_guard Lock(Mutex);
            if (ActiveCalls > 0 && --ActiveCalls == 0)
                Cv.notify_all();
        }

        void Invalidate()
        {
            std::unique_lock Lock(Mutex);
            Valid = false;
            Cv.wait(Lock, [&] { return ActiveCalls == 0; });
        }
    };

    struct BorrowCallGuard
    {
        std::shared_ptr<BorrowScope> Scope;
        BorrowCallGuard() = default;
        explicit BorrowCallGuard(std::shared_ptr<BorrowScope> InScope) : Scope(std::move(InScope)) {}
        BorrowCallGuard(BorrowCallGuard&& Other) noexcept : Scope(std::move(Other.Scope)) {}
        BorrowCallGuard& operator=(BorrowCallGuard&& Other) noexcept
        {
            if (this != &Other)
            {
                if (Scope)
                    Scope->Leave();
                Scope = std::move(Other.Scope);
            }
            return *this;
        }
        BorrowCallGuard(const BorrowCallGuard&) = delete;
        BorrowCallGuard& operator=(const BorrowCallGuard&) = delete;
        ~BorrowCallGuard()
        {
            if (Scope)
                Scope->Leave();
        }
    };

    void SetCurrentBorrowScope(std::shared_ptr<BorrowScope> Scope);
    std::shared_ptr<BorrowScope> GetCurrentBorrowScope();
    [[nodiscard]] BorrowCallGuard EnterBorrowScope(napi_env Env, const std::shared_ptr<BorrowScope>& Scope);

    struct ObjectRecord : WrapperHeader
    {
        static constexpr WrapperKind KindTag = WrapperKind::Object;
        static constexpr napi_type_tag TypeTag{0x4147454E544F424AULL, 0x9E3779B97F4A7C17ULL};
        ObjectRecord(std::shared_ptr<Runtime> InOwner, NativeObject InNative,
                     std::shared_ptr<DynamicObject> InOwned, IdentityKey InKey)
            : WrapperHeader(KindTag), Owner(std::move(InOwner)), Native(std::move(InNative)),
              Owned(std::move(InOwned)), Key(std::move(InKey))
        {
        }

        std::shared_ptr<Runtime> Owner;
        NativeObject Native;
        std::shared_ptr<DynamicObject> Owned;
        IdentityKey Key{nullptr, typeid(void), true};
        napi_ref IdentityReference = nullptr;
        bool Disposed = false;
        /** 由 TypeScript 派生类 super() 创建的原生代理实例。 */
        bool ScriptProxy = false;
        /** 与代理共享的 ProxyState；用于回派期间拒绝 dispose 与安全释放。 */
        std::shared_ptr<ProxyState> Proxy{};
        /** 仅用于跨线程回派期间临时借用的原生对象包装。 */
        std::shared_ptr<BorrowScope> Borrow{};
    };

    struct CancellationTokenRecord : WrapperHeader
    {
        static constexpr WrapperKind KindTag = WrapperKind::CancellationToken;
        static constexpr napi_type_tag TypeTag{0x4147454E43414E43ULL, 0x9E3779B97F4A7C21ULL};
        CancellationTokenRecord(std::shared_ptr<Runtime> InOwner, AgentEngine::FCancellationToken InToken)
            : WrapperHeader(KindTag), Owner(std::move(InOwner)), Token(std::move(InToken))
        {
        }

        std::shared_ptr<Runtime> Owner;
        AgentEngine::FCancellationToken Token;
    };

    struct CancellationSourceRecord : WrapperHeader
    {
        static constexpr WrapperKind KindTag = WrapperKind::CancellationSource;
        static constexpr napi_type_tag TypeTag{0x4147454E43414E53ULL, 0x9E3779B97F4A7C22ULL};
        CancellationSourceRecord(std::shared_ptr<Runtime> InOwner,
                                 std::shared_ptr<AgentEngine::FCancellationSource> InSource,
                                 AgentEngine::FCancellationToken InToken)
            : WrapperHeader(KindTag), Owner(std::move(InOwner)), Source(std::move(InSource)),
              Token(std::move(InToken))
        {
        }

        std::shared_ptr<Runtime> Owner;
        std::shared_ptr<AgentEngine::FCancellationSource> Source;
        AgentEngine::FCancellationToken Token;
        bool Disposed = false;
    };

    struct ExternalData : WrapperHeader
    {
        static constexpr WrapperKind KindTag = WrapperKind::External;
        static constexpr napi_type_tag TypeTag{0x4147454E54455854ULL, 0x9E3779B97F4A7C18ULL};
        ExternalData(std::shared_ptr<Runtime> InOwner,
                     const Function* InFunction = nullptr,
                     const AsyncFunction* InAsyncFunction = nullptr,
                     const TypeExport* InType = nullptr,
                     const Method* InMethod = nullptr,
                     const Property* InProperty = nullptr,
                     const StaticValue* InStaticValue = nullptr)
            : WrapperHeader(KindTag), Owner(std::move(InOwner)), FunctionEntry(InFunction),
              AsyncFunctionEntry(InAsyncFunction), TypeEntry(InType), MethodEntry(InMethod),
              PropertyEntry(InProperty), StaticEntry(InStaticValue)
        {
        }

        std::shared_ptr<Runtime> Owner;
        const Function* FunctionEntry = nullptr;
        const AsyncFunction* AsyncFunctionEntry = nullptr;
        const TypeExport* TypeEntry = nullptr;
        const Method* MethodEntry = nullptr;
        const Property* PropertyEntry = nullptr;
        const StaticValue* StaticEntry = nullptr;
        const TypeInfo* NativeType = nullptr;
        const MethodInfo* NativeMethod = nullptr;
        const PropertyInfo* NativeProperty = nullptr;
    };

    struct ModuleData : WrapperHeader
    {
        static constexpr WrapperKind KindTag = WrapperKind::Module;
        static constexpr napi_type_tag TypeTag{0x4147454E544D4F44ULL, 0x9E3779B97F4A7C19ULL};
        explicit ModuleData(std::shared_ptr<Runtime> InOwner)
            : WrapperHeader(KindTag), Owner(std::move(InOwner))
        {
        }

        std::shared_ptr<Runtime> Owner;
    };

    struct CallbackArgs
    {
        ExternalData* Data = nullptr;
        napi_value This = nullptr;
        std::array<napi_value, 8> Inline{};
        std::vector<napi_value> Extra;
        std::size_t Count = 0;
        napi_value* Values = nullptr;
    };

    /** 鸭子类型 AbortSignal 的临时取消源与监听器。析构时先摘监听器，再销毁 source。 */
    struct CancellationBridge
    {
        struct AbortThunk
        {
            std::shared_ptr<AgentEngine::FCancellationSource> Source;
        };

        std::shared_ptr<Runtime> Owner;
        std::shared_ptr<AgentEngine::FCancellationSource> Source;
        napi_env Env = nullptr;
        napi_ref Signal = nullptr;
        napi_ref Listener = nullptr;
        std::shared_ptr<AbortThunk> Thunk;
        bool Released = false;

        CancellationBridge() = default;
        ~CancellationBridge();
        CancellationBridge(CancellationBridge&& Other) noexcept;
        CancellationBridge& operator=(CancellationBridge&& Other) noexcept;
        CancellationBridge(const CancellationBridge&) = delete;
        CancellationBridge& operator=(const CancellationBridge&) = delete;
        void Release(bool bInvokeJs = true) noexcept;
    };

    extern thread_local std::vector<CancellationBridge>* CurrentCancellationBridges;

    struct ConvertedArguments
    {
        static constexpr std::size_t InlineCapacity = 8;
        std::array<std::any, InlineCapacity> Inline;
        std::vector<std::any> Extra;
        std::size_t Count = 0;
        /** 异步调用期间保活从参数、容器、optional 和结构体中提取出的原生对象。 */
        std::vector<std::shared_ptr<DynamicObject>> Lifetimes;
        /** 同步调用参数转换期间收集的借用作用域；转换结束后才进入 ActiveCalls，防止 JS getter 重入形成循环等待。 */
        std::vector<std::shared_ptr<BorrowScope>> BorrowScopes;
        /** 调用期保活 span<const byte> 的深拷贝存储；同步与异步调用都持有到原生调用结束。 */
        std::vector<std::shared_ptr<AgentEngine::FByteBuffer>> ByteLifetimes;
        /** 鸭子类型取消源。必须活到异步 Complete 之后，避免 source 析构提前 Cancel。 */
        std::vector<CancellationBridge> CancellationBridges;

        [[nodiscard]] std::vector<BorrowCallGuard> EnterBorrows(napi_env Env) const;

        std::span<const std::any> View() const
        {
            return Count <= InlineCapacity
                ? std::span<const std::any>(Inline.data(), Count)
                : std::span<const std::any>(Extra.data(), Extra.size());
        }
    };

    struct PreparedMethodCall
    {
        ObjectRecord* Instance = nullptr;
        NativeObject Receiver{};
        ConvertedArguments Args;
        BorrowCallGuard ReceiverGuard;
        std::vector<BorrowCallGuard> ArgGuards;
    };

    struct ArgumentSnapshot
    {
        std::vector<std::any> Values;
        std::vector<std::shared_ptr<AgentEngine::FByteBuffer>> ByteLifetimes;
    };


    void Check(napi_status Status, std::string_view Operation);
    bool HasPendingException(napi_env Env);
    bool IsPlainObject(napi_env Env, napi_value Value);
    std::vector<BorrowCallGuard> EnterBorrows(napi_env Env,
                                              const std::vector<std::shared_ptr<BorrowScope>>& Scopes);
    ArgumentSnapshot SnapshotArguments(std::span<const std::any> Args);

    template<class T>
    void WrapTyped(napi_env Env, napi_value Object, T* Record, napi_finalize Finalize,
                   std::string_view Operation)
    {
        WrapperHeader* Header = Record;
        Check(napi_wrap(Env, Object, Header, Finalize, nullptr, nullptr), Operation);
        Check(napi_type_tag_object(Env, Object, &T::TypeTag), "napi_type_tag_object");
    }

    template<class T>
    T* UnwrapTyped(napi_env Env, napi_value Value)
    {
        bool bMatch = false;
        if (napi_check_object_type_tag(Env, Value, &T::TypeTag, &bMatch) != napi_ok || !bMatch)
            return nullptr;
        void* Raw = nullptr;
        if (napi_unwrap(Env, Value, &Raw) != napi_ok || !Raw)
            return nullptr;
        auto* Header = static_cast<WrapperHeader*>(Raw);
        if (Header->Magic != WrapperHeader::MagicValue || Header->Kind != T::KindTag)
            return nullptr;
        return static_cast<T*>(Header);
    }

    template<class T>
    void DeleteTyped(void* Data)
    {
        if (!Data)
            return;
        auto* Header = static_cast<WrapperHeader*>(Data);
        if (Header->Magic == WrapperHeader::MagicValue && Header->Kind == T::KindTag)
            delete static_cast<T*>(Header);
    }
    void FinalizeExternal(napi_env Env, void* Data, void*);
    void FinalizeModule(napi_env Env, void* Data, void*);
    ExternalData* MakeData(const std::shared_ptr<Runtime>& Runtime,
                           const Function* Function = nullptr, const TypeExport* Type = nullptr,
                           const Method* Method = nullptr, const Property* Property = nullptr,
                           const StaticValue* StaticValue = nullptr);
    void OwnCallbackData(napi_env Env, napi_value Object, ExternalData* Data);
    ExternalData& GetCallbackData(napi_env Env, napi_callback_info Info);
    void ReadCallbackArgs(napi_env Env, napi_callback_info Info, CallbackArgs& Args);
    napi_value GetThis(napi_env Env, napi_callback_info Info);
    napi_value Undefined(napi_env Env);
    napi_value Null(napi_env Env);
    napi_value String(napi_env Env, std::string_view Value);
    inline napi_valuetype KindOf(napi_env Env, napi_value Value)
    {
        napi_valuetype Kind;
        Check(napi_typeof(Env, Value, &Kind), "napi_typeof");
        return Kind;
    }
    inline bool IsUndefined(napi_env Env, napi_value Value) { return KindOf(Env, Value) == napi_undefined; }
    inline bool IsNull(napi_env Env, napi_value Value) { return KindOf(Env, Value) == napi_null; }

    /** 返回 NUL 结尾的键；总是复制到调用方存储，避免对任意 string_view 越界读取。 */
    inline const char* NulString(std::string_view Name, std::string& Storage)
    {
        if (Name.empty())
            return "";
        Storage.assign(Name.data(), Name.size());
        return Storage.c_str();
    }
    bool HasOwn(napi_env Env, napi_value Object, std::string_view Name);
    napi_value GetProperty(napi_env Env, napi_value Object, std::string_view Name);
    void SetProperty(napi_env Env, napi_value Object, std::string_view Name, napi_value Value);
    void ThrowJsError(napi_env Env, std::string_view Code, std::string_view Message,
                      std::string_view Name = "AgentError", bool bTypeError = false);
    [[noreturn]] void TypeError(napi_env Env, const std::string& Message);
    std::string GetString(napi_env Env, napi_value Value);
    std::vector<std::string> OwnKeys(napi_env Env, napi_value Object);
    const TypeInfo* FindType(Runtime& Runtime, std::type_index Type);
    bool IsInstanceOf(napi_env Env, napi_value Value, std::string_view GlobalName);
    napi_value ArrayFrom(napi_env Env, napi_value Iterable);
    napi_value NewGlobalInstance(napi_env Env, std::string_view GlobalName);
    const TypeInfo* RequireType(Runtime& Runtime, std::type_index Type);
    const TypeExport* FindExport(Runtime& Runtime, const TypeInfo* Native);
    const PropertyInfo* FindProperty(Runtime& Runtime, const TypeInfo* Type, std::string_view Name);
    const MethodInfo* FindMethod(Runtime& Runtime, const TypeInfo* Type, std::string_view Name,
                                 std::string_view Signature);
    const char* ReflectionMessage(ReflectionError Error);

    napi_value WrapObject(napi_env Env, Runtime& Runtime, const NativeObject& Native);
    napi_value ToJS(napi_env Env, Runtime& Runtime, const std::any& Value);
    std::any ToNative(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                      std::vector<std::shared_ptr<DynamicObject>>* Lifetimes = nullptr,
                      std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes = nullptr,
                      std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes = nullptr);
    std::any ToNativeWithContext(napi_env Env, Runtime& Runtime, napi_value Value, std::type_index Type,
                                 std::string_view Context,
                                 std::vector<std::shared_ptr<DynamicObject>>* Lifetimes = nullptr,
                                 std::vector<std::shared_ptr<BorrowScope>>* BorrowScopes = nullptr,
                                 std::vector<std::shared_ptr<AgentEngine::FByteBuffer>>* ByteLifetimes = nullptr);
    ConvertedArguments ConvertArguments(napi_env Env, Runtime& Runtime,
                                        std::span<const std::type_index> Types,
                                        std::size_t Count, napi_value* Values,
                                        std::span<const std::string> Names = {},
                                        bool bRetainLifetimes = false);
    PreparedMethodCall PrepareMethodCall(napi_env Env, Runtime& Runtime, const CallbackArgs& CallArgs,
                                         const TypeExport& TypeEntry, const Method& MethodEntry,
                                         const MethodInfo& NativeMethod,
                                         bool bRetainLifetimes = false,
                                         const TypeInfo* ExpectedType = nullptr);
    [[noreturn]] void DisposedError(napi_env Env);
    ObjectRecord& GetObject(napi_env Env, napi_value Object);
    napi_value ConstructCallback(napi_env Env, napi_callback_info Info);
    std::any ConvertCancellationArgument(napi_env Env, Runtime& Runtime, napi_value Value);
    void ExportCancellationTypes(napi_env Env, napi_value* Exports, const std::shared_ptr<Runtime>& Runtime,
                                 std::span<napi_value> Namespaces);
    void ReleaseCancellationConstructors(EnvTypeHub& Hub, napi_env Env) noexcept;
    void TrackCancellationSource(napi_env Env, const std::shared_ptr<AgentEngine::FCancellationSource>& Source);
    void CancelTrackedCancellationSources(napi_env Env) noexcept;
    napi_value AsyncFunctionCallback(napi_env Env, napi_callback_info Info);
    napi_value AsyncMethodCallback(napi_env Env, napi_callback_info Info);
    napi_value CreateJsError(napi_env Env, std::string_view Code, std::string_view Message,
                             std::string_view Name = "AgentError", bool bTypeError = false);
    std::shared_ptr<ScriptDispatcher> CreateScriptDispatcher(napi_env Env);
    napi_value WrapDelegate(napi_env Env, Runtime& Runtime, const NativeDelegate& Native);
    napi_value WrapDelegateHandle(napi_env Env, Runtime& Runtime, const std::shared_ptr<void>& State,
                                  const DelegateDescriptor& Descriptor, FDelegateHandle Handle);
    std::any ToNativeDelegate(napi_env Env, Runtime& Runtime, napi_value Value, const DelegateDescriptor& Descriptor);
    void ExportDelegateClasses(napi_env Env, napi_value* Exports, const std::shared_ptr<Runtime>& Runtime);
    void ClearPendingException(napi_env Env);
    [[noreturn]] void ThrowPendingException(napi_env Env, std::string_view Context);
    void SetExport(napi_env Env, napi_value Exports, const std::string& Name, napi_value Value,
                   std::vector<napi_value>* Namespaces = nullptr);
    napi_value DisposeCallback(napi_env Env, napi_callback_info Info);
    std::shared_ptr<ProxyState> MakeProxyState(napi_env Env, const std::shared_ptr<Runtime>& Owner,
                                               const TypeExport* Export, napi_value Object);

    inline napi_value CallbackResult(napi_env Env, napi_callback_info, auto&& Body)
    {
        try
        {
            return Body();
        }
        catch (const JsErrorPending&)
        {
            return nullptr;
        }
        catch (const Error& StructuredError)
        {
            ThrowJsError(Env, StructuredError.Code, StructuredError.what());
            return nullptr;
        }
        catch (const std::exception& Exception)
        {
            ThrowJsError(Env, "INTERNAL_ERROR", Exception.what());
            return nullptr;
        }
        catch (...)
        {
            ThrowJsError(Env, "INTERNAL_ERROR", "Unknown C++ exception in Interop call");
            return nullptr;
        }
    }
}
