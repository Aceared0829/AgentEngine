# AgentEngine 内核深化演进 Stage 2（选项 D1）实施计划

日期：2026-12-31

基线：`main` @ `8414c0e`（Stage 1 已验证并提交）。

Aegis Visibility：委托会同时改变 C++ 运行时、生成器 IR/校验/发射和 N-API 生命周期，任何一处所有权或强引用释放错误都会造成 UAF 或脚本引用泄漏；先固定 C++ 状态模型、引擎无关描述符和 TS 心智，再按可编译的小步落地。

## Goal

建立 C++ 与 TypeScript 共享的一等委托/事件机制：

1. C++：`FDelegateHandle`、`TDelegate<R(Args...)>`、`TMulticastDelegate<void(Args...)>`；支持 `Bind`/`Unbind`/`IsBound`/`Execute`/`ExecuteIfBound`、`Add`/`Remove`/`Clear`/`Broadcast`，可重入且异常隔离。
2. 宏与生成器：`AGENT_DELEGATE(...)` 标记 `using` 别名，支持 `TSEvent`；生成期校验委托签名与导出冲突。
3. TypeScript：`DelegateHandle`、`Delegate<F>`、`MulticastDelegate<F>`、`EventDelegate<F>`；与 C++ 同名动词，兼容 `Disposable`/`using`。
4. Interop：`Registry.h` 增加引擎无关的 `DelegateDescriptor`/`DelegateCallback`/`NativeDelegate`；N-API 强引用 JS 回调，remove/unbind/clear/析构立即释放；宿主销毁后残留 handle `isValid === false`，remove/dispose 幂等。
5. 同步单播 JS 异常转 `Interop::Error`；多播异常清理 pending exception、上报错误处理器并继续通知。

完成判据：

- 新增 C++ 原生委托测试（含重入、异常隔离、复制/移动、句柄失效）通过。
- 新增 Node 委托/事件/隐式回调测试、GC 与 worker 生命周期测试、NodeNext `.d.mts` 类型检查通过。
- 既有 19 项 CTest 在 Debug / Release / ASan+UBSan 下继续通过；`-DAGENT_ENABLE_WARNINGS=ON` 干净构建。
- `Source/Runtime/Interop/Registry.h` 与 `*.ts.generated.cpp` 不包含 `<node_api.h>` 或具体 JS 引擎头；委托抽象在 `AgentEngine::Interop` 公共层类型擦除，N-API 适配留在后端。
- 文档同步更新。

## 已锁定的设计

### C++ 运行时

新增 `Source/Runtime/Reflection/Delegate.h` 与 `Delegate.cpp`：

```cpp
namespace AgentEngine
{
    class FDelegateHandle
    {
    public:
        bool IsValid() const noexcept;
        void Reset() noexcept;
        friend bool operator==(const FDelegateHandle&, const FDelegateHandle&) = default;
    private:
        std::shared_ptr<FDelegateHandleToken> Token;
    };

    struct FDelegateErrorContext
    {
        const void* Delegate = nullptr;
        std::string_view Name;
        std::size_t Slot = 0;
        std::string Message;
    };
    using FDelegateErrorHandler = std::function<void(const FDelegateErrorContext&)>;
    void SetDelegateErrorHandler(FDelegateErrorHandler Handler);

    template<class Signature> class TDelegate;
    template<class R, class... Args>
    class TDelegate<R(Args...)>
    {
    public:
        struct State; // shared_ptr<State>；Alive 标志、mutex、std::function
        TDelegate();
        TDelegate(const TDelegate&);            // 深拷贝，独立 State
        TDelegate(TDelegate&&) noexcept;        // 转移 State
        TDelegate& operator=(const TDelegate&);
        TDelegate& operator=(TDelegate&&) noexcept;
        ~TDelegate();                           // Invalidate State

        template<class F> void Bind(F&& Callable);
        template<class T> void Bind(T* Object, R (T::*Method)(Args...));
        void Unbind();
        bool IsBound() const noexcept;
        R Execute(Args...) const;               // 未绑定抛 std::logic_error
        std::optional<R> ExecuteIfBound(Args...) const; // void 版本返回 bool

        std::shared_ptr<State> GetState() const;
    };

    template<class... Args>
    class TMulticastDelegate<void(Args...)>
    {
    public:
        struct State; // shared_ptr<State>；Alive、mutex、槽位、实例级错误处理器
        TMulticastDelegate();
        TMulticastDelegate(const TMulticastDelegate&);      // 深拷贝，新 token
        TMulticastDelegate(TMulticastDelegate&&) noexcept;
        TMulticastDelegate& operator=(const TMulticastDelegate&);
        TMulticastDelegate& operator=(TMulticastDelegate&&) noexcept;
        ~TMulticastDelegate();

        template<class F> FDelegateHandle Add(F&& Callable);
        template<class T> FDelegateHandle Add(T* Object, void (T::*Method)(Args...));
        bool Remove(FDelegateHandle Handle);
        void Clear();
        bool IsBound() const noexcept;
        void Broadcast(Args...) const;

        void SetErrorHandler(FDelegateErrorHandler Handler);
        std::shared_ptr<State> GetState() const;
    };
}
```

状态与生命周期：

- 每个 delegate 对象持有 `std::shared_ptr<State>`；`State` 有 `std::atomic<bool> Alive`、`std::mutex`、槽位/回调。析构、赋值覆盖时 `Invalidate()` 置 `Alive=false` 并清空槽位；被 JS 包装/handle 持有的 `shared_ptr` 只延长状态内存，不阻止 `Alive=false`。
- `FDelegateHandle` 持有 `shared_ptr<FDelegateHandleToken>`；token 有 `atomic<bool> Valid`。`Remove`/`Clear`/析构把对应 token 置 false；`IsValid` 只看 token。句柄比较按 token 身份。
- `TDelegate`/`TMulticastDelegate` 可复制（深拷贝）和移动；移动后的源对象不再拥有状态。这样 C++ 值语义保持，JS 包装只引用原对象状态时也能在宿主析构后观察到失效。
- `TMulticastDelegate::Broadcast` 在锁内复制槽位（`shared_ptr<Slot>` + token + 回调）和错误处理器，释放锁后逐个检查 token 与 `Alive` 再调用；回调内 `Add`/`Remove`/`Clear`/递归 `Broadcast` 安全。`Clear` 后当前广播的剩余槽位跳过。
- 异常隔离：每个槽位 `try/catch`；构造 `FDelegateErrorContext`，优先实例级处理器，其次全局 `SetDelegateErrorHandler`，都没有则写 stderr（含 delegate 指针/槽位/消息）。处理器自身抛异常时写 stderr 后继续。
- `TDelegate::Execute` 不吞异常；未绑定抛 `std::logic_error`。`ExecuteIfBound` 未绑定返回空 optional/false。
- 线程安全：状态互斥保护列表/函数；`Broadcast`/`Execute` 不持锁调用用户代码。跨线程进入 JS 仍由 Stage 3 处理，N-API 回调会检查线程并在错误线程抛出 `INTERNAL_ERROR`。

`FDelegateStateRef`：

```cpp
struct FDelegateStateRef
{
    std::shared_ptr<void> State;
    std::type_index Type{typeid(void)};
};
```

`Bindings.h` 的 `BindProperty` 对 delegate 类型返回 `FDelegateStateRef`（读取原字段状态，不复制 delegate）。`IsDelegate<T>` trait 放在 `Delegate.h`。这样 TS 属性包装引用的是 C++ 字段的真实状态，宿主析构后 `Alive=false`。

### Interop 抽象

`Source/Runtime/Interop/Registry.h` 增加：

```cpp
class DelegateCallback
{
public:
    virtual ~DelegateCallback() = default;
    virtual std::any Invoke(std::span<const std::any> Args) = 0;
};
using DelegateCallbackPtr = std::shared_ptr<DelegateCallback>;

struct NativeDelegate
{
    std::shared_ptr<void> State;
    std::type_index Type{typeid(void)};
};

struct DelegateDescriptor
{
    std::string Name;              // TS 导出路径
    std::string NativeName;        // C++ 别名
    std::type_index NativeType{typeid(void)};
    bool Multicast = false;
    bool EventOnly = false;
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

class Registry
{
public:
    [[nodiscard]] RegistrationResult AddDelegate(DelegateDescriptor Entry);
    const DelegateDescriptor* FindDelegate(std::type_index Type) const;
    std::span<const DelegateDescriptor> Delegates() const;
};
```

- `DelegateDescriptor` 不含 N-API 类型；`DelegateCallback` 是引擎无关的调用抽象。
- `Registry::AddDelegate` 校验名称唯一、native type 唯一、回调完整（单播 Bind/Unbind/Invoke，多播 Add/Remove/Clear/Broadcast）、参数类型/名称等长；`Resolve()` 之外即可按 `type_index` 查找。
- `NativeDelegate` 是 `ToJS` 识别委托值的载体；`ToNative` 识别 delegate 类型后返回 `MakeNative(State)` 生成的 C++ delegate 值（`std::any` 中为实际 `TDelegate`/`TMulticastDelegate`）。

### 生成器

`AGENT_DELEGATE` 写在 `using` 别名前：

```cpp
AGENT_DELEGATE(TSExport)
using FOnChanged = AgentEngine::TMulticastDelegate<void(int)>;

AGENT_DELEGATE(TSExport, TSEvent)
using FOnFinished = AgentEngine::TMulticastDelegate<void(int, bool)>;

AGENT_DELEGATE(TSExport)
using FFilter = AgentEngine::TDelegate<int(const FItem&)>;
```

- `TSExport` 允许委托别名导出到 TS；`TSEvent` 只允许 `TMulticastDelegate` 且必须同时有 `TSExport`；`TSName` 可重命名。单播 `TDelegate` 不接受 `TSEvent`。
- 多播签名返回类型必须是 `void`；单播可返回值。签名类型复用现有 TS 类型映射；委托类型本身不能出现在容器/optional/struct 字段、`TSOverride` 参数/返回或委托返回类型中，这些在生成期给出 `AHT3xxx`。
- `Model` 新增 `FDelegateModel` 并挂到 `FSTypeScriptModule.Delegates`；`FTSTypeKind` 新增 `Delegate`，`FSType` 保存别名 native name、TS 路径和委托标志。属性/参数/静态值遇到委托类型时映射到别名 TS 路径。
- `CppHeaderScanner` 识别 `AGENT_DELEGATE` 后的 `CXCursor_TypeAliasDecl`，解析 `TDelegate`/`TMulticastDelegate` 的模板实参函数类型（`clang.getResultType`/`getNumArgTypes`/`getArgType`），用现有 TS 类型映射构造参数/返回模型；不执行跨实体业务校验。
- `TypeScriptValidator` 校验别名/导出冲突、`TSEvent` 规则、多播 void 返回、不支持的签名和委托使用位置；`MacroAttributeParser` 接受 `AGENT_DELEGATE` 与 `TSEvent`。
- `TsDeclarationEmitter` 生成四个运行时类声明和每个委托别名的 `export type X = MulticastDelegate<...>;` / `EventDelegate<...>` / `Delegate<...>`；`TopLevel` 自动包含四个运行时类名，`TsBootstrapEmitter` 随之重导出。
- `TsAdapterEmitter` 为每个 `FDelegateModel` 生成一个 `DelegateOps_<Name>` 辅助结构并注册 `DelegateDescriptor`；生成回调参数装箱、返回拆箱、`CreateState`/`MakeNative`/`IsAlive`/`Add`/`Remove`/`Clear`/`IsBound`/`Bind`/`Unbind`/`Invoke`/`Broadcast`。属性/静态值读取生成 `FDelegateStateRef` → `NativeDelegate` 的特殊分支；函数/方法/构造参数由 `ToNative` 产生实际 delegate 值，`TSArgument` 保持不变。
- `CppReflectionEmitter`/`CliEmitter` 不生成委托逻辑；`Bindings.h` 负责字段状态读取。生成代码仍只包含 `Registry.h` 等公共头，不包含 Node 头。

### TypeScript API

运行时类由 N-API 后端导出，生成模块的 `.mjs` 重导出；`.d.ts`/`.d.mts` 声明：

```ts
export class DelegateHandle implements Disposable {
  private constructor();
  readonly isValid: boolean;
  dispose(): void;
  [Symbol.dispose](): void;
}
export class Delegate<F extends (...args: any[]) => any> {
  private constructor();
  bind(fn: F): void;
  unbind(): void;
  readonly isBound: boolean;
  execute(...args: Parameters<F>): ReturnType<F>;
  executeIfBound(...args: Parameters<F>): ReturnType<F> | undefined;
}
export class MulticastDelegate<F extends (...args: any[]) => void> {
  private constructor();
  add(fn: F): DelegateHandle;
  remove(handle: DelegateHandle): boolean;
  clear(): void;
  readonly isBound: boolean;
  broadcast(...args: Parameters<F>): void;
}
export class EventDelegate<F extends (...args: any[]) => void> {
  private constructor();
  add(fn: F): DelegateHandle;
  remove(handle: DelegateHandle): boolean;
  readonly isBound: boolean;
}
```

- 这些类不能由脚本 `new`；委托对象由 C++ 属性/参数返回的包装器创建。TS 向 C++ 函数参数传函数字面量时，绑定内部创建临时 delegate state（单播 bind，多播 add），不要求用户构造类。
- `DelegateHandle` 的 `dispose()` 等价于从原委托 `remove`，可重复调用；`isValid` 在 remove/clear/宿主析构后为 false。
- `EventDelegate` 不暴露 `broadcast`；`MulticastDelegate` 才暴露。
- `Delegate.bind(fn)` 替换当前绑定；`unbind()` 清除；`executeIfBound` 未绑定返回 `undefined`。

### N-API 后端

- 新增 `Source/Runtime/Interop/NAPI/Delegate.cpp`（并拆出必要的内部声明）：
  - `DelegateRecord`（wrapper state/descriptor）、`DelegateHandleRecord`（state/handle/descriptor）。
  - `JsDelegateCallback` 实现 `DelegateCallback`，持有 `napi_env`、强引用 `napi_ref`、`Runtime`、参数类型/返回类型、线程 id；`Invoke` 把 native `std::any` 参数 `ToJS`，调用 JS 函数，把返回 `ToNativeWithContext`；pending exception 清空后抛 `Interop::Error`；析构删除 `napi_ref`。
  - 四个运行时类 `DelegateHandle`/`Delegate`/`MulticastDelegate`/`EventDelegate` 的构造函数（不可直接 new）、方法/属性/`Symbol.dispose`；`Runtime` 保存构造函数引用。
  - `WrapDelegate`/`WrapDelegateHandle` 创建对象、设置原型、`napi_wrap`、finalizer 释放 record。
  - `ToNative` 对 delegate 类型：函数字面量创建 state 并 bind/add；`Delegate`/`MulticastDelegate` 包装对象取出 state；空值拒绝。`ToJS` 对 `NativeDelegate` 调用 `WrapDelegate`。
  - 错误线程检查：非 JS 线程调用 callback 时清空 pending（若可能）并抛 `Interop::Error("INTERNAL_ERROR", ...)`；Stage 3 再改为调度。
- `NAPI.cpp` 的 `Export` 始终导出四个运行时类；生成模块的 `.mjs` 重导出。`Registry` 拷贝到 `Runtime` 后缓存 `type_index -> DelegateDescriptor*`。
- `Bindings.h` 的 `BindProperty` 对 delegate 字段返回 `FDelegateStateRef`；`TSEvent` 属性由生成代码/描述符的 `EventOnly` 决定包装类。
- 生命周期：槽位持有 `DelegateCallbackPtr`（强 JS 引用）；`Remove`/`Clear`/delegate 析构清空槽位立即释放；`DelegateHandle` 只持有 state 与 token，不持有 callback；宿主析构把 state `Alive=false`，残留 handle `IsValid()` 依赖 token（析构时已置 false），`remove`/`dispose` 检查 `Alive` 后安全返回。

## 任务拆分

### 1. C++ 委托运行时与原生测试

文件：新增 `Source/Runtime/Reflection/Delegate.h`、`Delegate.cpp`；修改 `Source/Runtime/CMakeLists.txt`（源码、转发头）、`Source/Runtime/Reflection/Bindings.h`（delegate 状态读取）；新增 `Source/Tests/Reflection/DelegateTest.cpp`、`Source/Tests/CMakeLists.txt` 测试目标。

改动：实现 `FDelegateHandle`、`TDelegate`、`TMulticastDelegate`、错误处理器、复制/移动、线程安全；原生测试覆盖绑定/解绑/执行、Add/Remove/Clear/Broadcast、重入 Add/Remove/Clear、异常隔离与自定义/全局处理器、句柄失效、复制/移动、宿主析构后句柄失效。

验证：`cmake --build --preset debug`；`ctest --preset debug -R AgentEngine.Delegate`；ASan+UBSan；warnings 构建。

### 2. 生成器：AGENT_DELEGATE 解析、IR、校验

文件：`Programs/ReflectionCodeGen/Frontend/MacroAttributeParser.cs`、`CppHeaderScanner.cs`、`CppHeaderScanner.TypeScript.cs`、`Model/AnnotationOptions.cs`、`Model/DelegateModel.cs`、`Model/TypeScriptModel.cs`、`Validation/TypeScriptValidator.cs`、`Programs/ReflectionCodeGen.Tests/*`。

改动：宏选项 `TSEvent`；扫描 `AGENT_DELEGATE` + `using` 别名；解析函数类型；新增 `FDelegateModel`/`Delegates`/`FTSTypeKind.Delegate`；属性/参数/静态值映射到委托别名；校验签名与使用位置；C# 测试覆盖宏解析、别名解析、签名映射、TSEvent 规则、冲突/不支持位置。

验证：`dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release`；生成器集成场景；既有 CTest 19 项。

### 3. Interop 描述符与 N-API 运行时类

文件：`Source/Runtime/Interop/Registry.h`、`Registry.cpp`、`Source/Runtime/Interop/NAPI/Internal.h`、`NAPI.cpp`、`Convert.cpp`、`Objects.cpp`、新增 `NAPI/Delegate.cpp`、`Source/Runtime/Reflection/Bindings.h`。

改动：`DelegateCallback`/`DelegateDescriptor`/`NativeDelegate`、`Registry::AddDelegate/FindDelegate`；N-API 四个运行时类、包装/解包、强引用、线程检查、异常映射；`ToNative`/`ToJS` 委托分支；`BindProperty` 委托状态读取；`NAPI.cpp` 导出类。原生 C++ 编译无 Node 头依赖的核心层仍成立。

验证：Debug/Release 构建；既有 CTest；Node 侧先用手写小测试或 fixture 验证包装类；ASan。

### 4. 生成器发射与 TS 声明/适配器

文件：`Programs/ReflectionCodeGen/Emission/TsDeclarationEmitter.cs`、`TsAdapterEmitter.cs`、`Emission/TsBootstrapEmitter.cs`、`Model/TypeScriptModuleResolver.cs`（如需要）；`Programs/ReflectionCodeGen.Tests/EmissionTests.cs`。

改动：生成四个运行时类声明与委托别名 `export type`；生成 `DelegateOps_*` 与 `DelegateDescriptor` 注册；属性/静态值 `NativeDelegate` 分支；回调参数装箱/返回拆箱；`.mjs` 重导出运行时类。C# 发射测试断言声明、描述符、无 `node_api.h`。

验证：`dotnet test`；生成产物检查；既有 Node 测试（新运行时类不应破坏现有导入）。

### 5. Fixture、Node 验收与生命周期

文件：`Source/Tests/TypeScript/Fixture.h`、`Fixture.cpp`（如需要）、`test.mjs`/新增 `test-delegates.mjs`、`test-gc.mjs`、`test-workers.mjs`、`CMakeLists.txt`、`Consumer.mts`（如需要）。

改动：fixture 增加 `AGENT_DELEGATE` 事件/单播别名、类属性/函数参数；Node 测试覆盖 C++ 广播 → TS 订阅、TS 函数字面量 → C++ 单播、`add/remove/clear/isBound/broadcast`、`bind/unbind/execute/executeIfBound`、异常隔离、handle 失效/幂等 dispose、宿主 dispose 后 handle 失效、GC 释放强引用、worker 独立加载；`Consumer.mts` 使用委托类型检查 NodeNext `.d.mts`。

验证：`ctest --preset debug -R AgentEngine.TypeScript`；GC/Workers/Declarations；ASan+UBSan；warnings 构建。

### 6. 文档与全量验证

文件：`Docs/Design.md`、`Docs/SystemDesign/Reflection.md`、`ReflectionTypeScript.md`、`ReflectionBuild.md`、`README.md`。

改动：记录 C++ 委托 API、宏/选项、TS API、生命周期/错误契约、线程边界（Stage 2 仍只允许 JS 线程回调）、生成期诊断和测试入口；更新“AGENT_DELEGATE 保持草案”的状态。

验证：完整矩阵——`dotnet test`、Debug/Release/ASan+UBSan CTest、warnings 构建、`Scripts/ci.sh`；确认 `Registry.h` 与生成适配器无 Node 头；阶段汇报。

## 兼容边界

- 既有 19 项 CTest 保留；`AGENT_DELEGATE` 是新增宏，不改变现有宏语法。
- 既有 TS 生成 API/类型映射、CLI 契约、反射动态调用保持不变。新增四个运行时类会使所有 `.d.ts`/`.mjs` 增加声明/导出，这是 Stage 2 的明确 API 扩展。
- 委托签名仅接受现有 TS 类型映射支持的值/类句柄/容器/optional/枚举/结构体；多播返回 void；`TSOverride`、容器内委托、委托返回、struct 委托字段等不支持位置给出 `AHT3xxx`。
- 跨线程回派、异步 Promise、其他 JS 后端不在 Stage 2；N-API 回调在错误线程明确拒绝，Stage 3 再引入 `ScriptDispatcher`。

## 验证矩阵

```sh
dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo

cmake --preset debug -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js"
cmake --build --preset debug
ctest --preset debug --output-on-failure

cmake --preset release -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js"
cmake --build --preset release
ctest --preset release --output-on-failure

cmake --preset asan -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js"
cmake --build --preset asan
ctest --preset asan --output-on-failure

AGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
AGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js" Scripts/ci.sh
```

## 风险与缓解

- 强引用泄漏/UAF：`JsDelegateCallback` 的 `napi_ref` 只在析构删除；槽位/句柄/包装器不额外持有 callback；ASan+UBSan、GC 与 worker 测试验证。
- 宿主析构后残留句柄：状态 `Alive` + token `Valid` 双检查；`BindProperty` 返回原字段状态；测试显式 dispose 宿主对象后检查 `isValid === false` 并重复 `remove`/`dispose`。
- 重入/迭代器失效：广播先快照，释放锁后调用；token 检查跳过已移除槽位；C++ 测试覆盖回调内 Add/Remove/Clear/递归 Broadcast。
- 生成器与 IR 回归：委托是新增 `FTSTypeKind`/`Delegates`，保持既有类型映射分支顺序；C# 单测和既有 19 项 CTest 每次回归。
- N-API 错误线程：`JsDelegateCallback` 记录 env 线程，错误线程抛 `Interop::Error`，不直接调用 N-API；Stage 3 再替换为调度。
- 生成声明兼容：四个运行时类始终导出，NodeNext 声明测试与现有导入均验证；若出现循环/命名冲突，按 `AHT3xxx` 明确诊断。

## 执行结果（2026-12-31）

Stage 2（D1）已实现并验证：

- C++：`Source/Runtime/Reflection/Delegate.h`/`Delegate.cpp` 提供 `FDelegateHandle`、`TDelegate`、`TMulticastDelegate`、复制/移动、重入广播、异常隔离、实例/全局错误处理器和 stderr 默认诊断；`Bindings.h` 对委托字段返回 `FDelegateStateRef`，避免属性读取复制状态。原生测试 `AgentEngine.Delegate` 覆盖单播/多播、句柄失效、重入、异常隔离、处理器自身异常和复制/移动。
- 生成器：`AGENT_DELEGATE`/`TSEvent` 选项、`FDelegateModel`、`FTSTypeKind.Delegate`、`FSType.FunctionLiteral`、委托签名映射、校验与 `TsDeclarationEmitter`/`TsAdapterEmitter` 的委托声明/描述符/属性分支已实现；C# 单测 39 项通过。
- Interop：`Registry.h` 增加 `DelegateCallback`/`DelegateDescriptor`/`NativeDelegate` 和 `AddDelegate`/`FindDelegate`；N-API 新增 `Delegate.cpp` 实现 `DelegateHandle`、`Delegate`、`MulticastDelegate`、`EventDelegate`，强引用 JS 回调，remove/unbind/clear/析构释放；错误线程抛 `INTERNAL_ERROR`。
- TS：fixture 增加 `EventSource`（`onPing` 事件、`onNotify` 多播、`transform` 单播）和 `invokeTransform`；`test-delegates.mjs`、`test-gc.mjs`、`test-workers.mjs`、`Consumer.mts` 覆盖订阅、C++ 广播、函数字面量参数、异常隔离、句柄失效、宿主销毁、GC 与 NodeNext 声明。
- 验证：Debug / Release / ASan+UBSan 各 21 项 CTest 通过；干净 warnings 构建 0 条 `warning:`；`Scripts/ci.sh` 通过。

偏差与边界：

- `Annotations.h` 只定义 `AGENT_DELEGATE` 宏，不包含 `Delegate.h`；使用委托类型的头文件需显式包含 `<AgentEngine/Reflection/Delegate.h>`。这样普通反射探针不会被迫引入 `<atomic>` 等标准头。
- 相同底层类型的多个委托别名会被判为重复原生委托类型（`AHT3007`）；需要不同 TS 别名时应使用不同函数签名。fixture 的 `FOnPing`/`FOnNotify` 因此使用不同签名。
- TS 不能直接 `new Delegate`/`MulticastDelegate`/`EventDelegate`/`DelegateHandle`；包装对象由 C++ 属性/返回值创建，函数字面量用于委托参数。
- 委托不能嵌套在容器/optional、struct 字段、`TSOverride` 参数或函数/方法返回中；委托返回引用也不支持。这些在生成期以 `AHT3xxx` 拒绝。
- 生成模块的 `.d.ts`/`.d.mts`/`.mjs` 现在始终包含四个委托运行时类，既有产物因此发生变化；Node/GC/Worker/NodeNext 测试已覆盖。
- 回调必须在 JS 线程执行；跨线程调度、`TSAsync`、`ScriptDispatcher` 属于 Stage 3，尚未实现。
