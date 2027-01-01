# AgentEngine 内核深化演进 Stage 3（选项 D2）实施计划

日期：2026-12-31

基线：`main` @ `d40eeff`（Stage 2 已验证并提交）。

Aegis Visibility：调度器、异步 Promise 和跨线程委托共享同一套线程/关闭生命周期；任何一处把任务投递到已销毁的 N-API 环境，都会造成 UAF 或 Worker 退出挂起，因此先固定引擎无关的 `ScriptDispatcher` 契约，再分别接入 N-API 调度、异步工作和跨线程回派。

## Goal

1. `Runtime/Interop` 提供后端无关 `ScriptDispatcher`：`IsScriptThread`、`Post(MoveOnlyTask)`、`InvokeSync(Task)`；N-API 用 `napi_threadsafe_function` 实现，不阻止 Node 退出，关闭阶段安全 drain/cancel。
2. `AGENT_FUNCTION(TSExport, TSAsync)` 在 TS 声明中返回 `Promise<T>`；调用时 JS 线程同步转换参数并保活，工作线程执行 C++，完成时回 JS 线程 resolve/reject。
3. 多播委托从非 JS 线程 `Broadcast` 时按值快照参数并通过 `ScriptDispatcher::Post` 投递；生成期拒绝无生命周期保障的裸指针/类句柄参数跨线程投递。
4. 有返回值的单播委托和 `TSOverride` 虚函数默认在非 JS 线程拒绝；显式 `TSThreadSafe` 的委托/方法使用 `InvokeSync`，文档明确死锁契约。
5. 多线程并发、Promise resolve/reject、`TSThreadSafe` 同步回派、环境关闭/Worker 退出竞态测试通过；Debug/Release/ASan+UBSan 全绿。

## 架构

### ScriptDispatcher（公共层）

`Source/Runtime/Interop/Registry.h` 增加（或由同目录头引入）：

```cpp
namespace AgentEngine::Interop
{
    using ScriptTask = std::function<void()>;
    using ScriptSyncTask = std::function<std::any()>;

    class ScriptDispatcher
    {
    public:
        virtual ~ScriptDispatcher() = default;
        virtual bool IsScriptThread() const = 0;
        /** 异步投递到 JS 线程；不阻塞调用方，环境关闭返回 false。 */
        virtual bool Post(ScriptTask Task) = 0;
        /** 同步投递并等待结果；已在 JS 线程时内联执行；关闭/超时/死锁返回 Error。 */
        virtual std::expected<std::any, Error> InvokeSync(ScriptSyncTask Task) = 0;
    };

    using ScriptDispatcherPtr = std::shared_ptr<ScriptDispatcher>;
}
```

- `Runtime` 持有 `ScriptDispatcherPtr Dispatcher`；N-API 在 `Export` 创建 `NapiScriptDispatcher` 并注入。
- `Post` 使用 `napi_call_threadsafe_function(..., napi_tsfn_nonblocking)`，失败（`napi_closing`）时置关闭标志并返回 false。
- `InvokeSync` 在 JS 线程内联执行；其他线程投递任务并等待带超时的条件变量（默认 5 秒）。超时返回 `INTERNAL_ERROR`（提示可能死锁），并把任务标记取消；环境关闭返回 `INTERNAL_ERROR`。
- TSFN 创建后 `napi_unref_threadsafe_function`，不阻止 Node 正常退出；`CallJs` 在 JS 线程 drain 队列；`Finalize`/关闭路径设置关闭标志、取消未执行任务并释放队列。任务捕获的 `shared_ptr` 在 JS 线程或 TSFN finalize 路径销毁；回调/引用释放不得在错误线程调用 N-API。
- 任务队列由调度器自己的 mutex 保护，TSFN 只用于唤醒 JS 线程；`CallJs` 交换整个队列后释放锁再执行，避免重入死锁。

### TSAsync

- `FAnnotationOptions` 增加 `TSAsync`、`TSThreadSafe`；两者都要求 `TSExport`。`TSAsync` 只允许 `AGENT_FUNCTION`，不能与 `TSOverride` 组合；`TSThreadSafe` 允许 `AGENT_FUNCTION` 与 `AGENT_DELEGATE`。
- `FSTSFunction`/`FSTSMethod` 增加 `Async`、`ThreadSafe`；`FDelegateModel` 增加 `ThreadSafe`。
- `TsDeclarationEmitter` 对 async 函数/方法生成 `Promise<ReturnT>`（`void` 为 `Promise<void>`；`std::expected<T, std::string>` 为 `Promise<T>`）。
- `Registry.h` 增加 `AsyncFunction` 描述符和 `Registry::AddAsyncFunction`/`AsyncFunctions`；`Function` 保持同步。`Method` 增加 `Async`、`ThreadSafe` 字段。
- 生成器对 async 自由函数生成 `AddAsyncFunction`；async 成员/静态方法设置 `Method.Async = true`，`InvokeObject` 仍在工作线程调用。
- N-API：
  - `AsyncFunctionCallback`/`AsyncMethodCallback` 在 JS 线程转换参数、复制接收者 `NativeObject`（含 `Lifetime`）和 `ConvertedArguments`，创建 `napi_deferred` + `napi_async_work`。
  - `Execute` 在工作线程调用生成的 `Invoke`/`InvokeObject`，捕获 `Interop::Error`、`std::exception` 和未知异常；`Complete` 回 JS 线程 resolve（`ToJS`）或 reject（带 `code` 的 `AgentError`）。
  - 参数转换失败、参数个数错误在创建 Promise 前同步抛出，保持现有同步错误语义。
  - `AsyncFunction` 名称与普通函数/类型/委托共享 `Registry` 名称冲突校验；`Method.Async` 不影响反射注册。
- `TSAsync` 的 `.d.ts`/`.d.mts` 声明与运行时返回 Promise 一致；`TSAsync` 与 `TSOverride` 组合在生成期拒绝。

### 跨线程委托与 TSThreadSafe

- `DelegateDescriptor` 增加 `ThreadSafe`；生成的 `DelegateOps` 把 `Entry.ThreadSafe` 写入。
- `JsDelegateCallback` 记录 `Multicast`、`ThreadSafe` 和 `Runtime`：
  - 在 JS 线程：保持 Stage 2 的直接调用。
  - 多播且非 JS 线程：复制 `std::vector<std::any>` 参数，`Dispatcher->Post` 投递；任务捕获 `shared_from_this()` 保持 JS 回调引用，JS 线程执行 `ToJS`/`napi_call_function`；pending exception 清空，异常通过 `TMulticastDelegate` 的错误处理器上报。调用方立即返回。
  - 单播且非 JS 线程：`ThreadSafe` 时 `InvokeSync`，否则抛 `INTERNAL_ERROR`；`InvokeSync` 的 JS 异常/关闭/超时转 `Interop::Error`。
  - `Post` 失败（环境关闭）时多播任务丢弃，`JsDelegateCallback` 释放引用；不遗留 pending exception。
- 生成期校验：多播委托（以及 `TSThreadSafe` 单播委托）参数不能包含类指针/类引用/容器中的类句柄，因为按值快照无法保证跨线程生命周期；诊断码 `AHT3xxx`，消息明确“跨线程委托参数不能包含裸指针/类句柄”。标量、字符串、枚举、结构体、容器（不含类句柄）、optional 可按值快照。
- `TSThreadSafe` 的 `TSOverride` 方法：`Method.ThreadSafe = true`；`ProxyInvoke`/`ProxyHasOverride` 在非 JS 线程时用 `Dispatcher->InvokeSync` 执行 JS 回派；未标注保持拒绝。`ProxyState`/`ProxyCallbacks` 仍不接触 Node 头。
- `TSThreadSafe` 单播委托：`JsDelegateCallback` 使用 `InvokeSync`；文档说明调用方线程会阻塞等待 JS 线程，JS 线程不得在同一时刻同步等待调用方线程，否则返回超时错误而不是永久挂起。

## 任务拆分

### 1. ScriptDispatcher 与 N-API TSFN

文件：`Source/Runtime/Interop/Registry.h`、新增 `Source/Runtime/Interop/NAPI/ScriptDispatcher.cpp`、`NAPI/Internal.h`、`NAPI.cpp`、`Common.cpp`、`Source/Runtime/CMakeLists.txt`。

改动：公共接口、`Runtime.Dispatcher`、TSFN 创建/关闭/drain、`Post`/`InvokeSync`、环境关闭标志和超时。原生 C++ 测试可用假 dispatcher 验证接口语义；Node 测试验证真实 TSFN。

验证：Debug/Release 构建；既有 21 项 CTest；ASan+UBSan。

### 2. TSAsync 生成与 N-API 异步工作

文件：`Model/AnnotationOptions.cs`、`Frontend/MacroAttributeParser.cs`、`Frontend/CppHeaderScanner.TypeScript.cs`、`Model/TypeScriptModel.cs`、`Validation/TypeScriptValidator.cs`、`Emission/TsDeclarationEmitter.cs`、`Emission/TsAdapterEmitter.cs`、`Interop/Registry.h/.cpp`、`NAPI/Internal.h`、`NAPI.cpp`、`NAPI/Objects.cpp`、`NAPI/Convert.cpp`（错误创建辅助）。

改动：`TSAsync`/`TSThreadSafe` 选项、async IR 标志、`Promise` 声明、`AsyncFunction` 描述符、`Method.Async`、N-API `AsyncFunctionCallback`/`AsyncMethodCallback`、错误对象复用。C# 单测覆盖选项/声明/校验/描述符。

验证：`dotnet test`；Node `TSAsync` resolve/reject 测试；既有 TS 测试。

### 3. 跨线程委托与 TSThreadSafe 回派

文件：`Interop/Registry.h`（`ThreadSafe`）、`NAPI/Delegate.cpp`、`NAPI/Proxy.cpp`、`Frontend/CppHeaderScanner.TypeScript.cs`、`Validation/TypeScriptValidator.cs`、`Emission/TsAdapterEmitter.cs`、`Model/DelegateModel.cs`、`Model/TypeScriptModel.cs`。

改动：`JsDelegateCallback` 跨线程分支、`Post` 快照、`InvokeSync`、`ThreadSafe` 描述符、`ProxyInvoke`/`ProxyHasOverride` 的 `InvokeSync`、生成期裸指针参数诊断。C# 测试覆盖不支持签名。

验证：Node 多线程广播、单播 `TSThreadSafe`、Worker 退出/环境关闭竞态；ASan+UBSan。

### 4. Fixture 与验收测试

文件：`Source/Tests/TypeScript/Fixture.h/.cpp`、`test-delegates.mjs`（或新增 `test-async.mjs`）、`test-workers.mjs`、`test-gc.mjs`、`Consumer.mts`、`CMakeLists.txt`。

改动：
- 增加 `AGENT_FUNCTION(TSExport, TSAsync)` 自由函数和异步方法，覆盖 resolve、`std::expected` reject、C++ 异常 reject、并发 Promise。
- 增加 `TSThreadSafe` 单播委托和 `TSOverride` 方法，C++ 工作线程触发，JS 线程回派并等待。
- 增加多播委托跨线程广播函数；测试等待 JS 事件并验证参数快照。
- Worker 内测试异步/委托；NodeNext 声明覆盖 Promise 和 `TSThreadSafe` 委托。

验证：Node 测试、GC/Worker/Declarations；Debug/Release/ASan。

### 5. 文档与全量验证

文件：`Docs/Design.md`、`Docs/SystemDesign/Reflection.md`、`ReflectionTypeScript.md`、`ReflectionBuild.md`、`README.md`、`Docs/Aegis/plans/2026-12-31-kernel-evolution-stage3.md`。

改动：记录 `ScriptDispatcher`、`TSAsync`、`TSThreadSafe`、线程/关闭/死锁契约、生成期诊断和测试入口。

验证：`dotnet test`、Debug/Release/ASan+UBSan CTest、warnings 构建、`Scripts/ci.sh`；确认 `Registry.h`/`*.ts.generated.cpp` 无 Node 头。

## 兼容边界

- 既有 21 项 CTest 全部保留；Stage 1/2 的生成器、委托、类型映射和 CLI 契约不变。
- `TSAsync` 只新增 `AGENT_FUNCTION` 选项；未标注函数保持同步返回。
- `TSThreadSafe` 只对显式标注的委托/方法改变跨线程行为；未标注保持非 JS 线程拒绝。
- 多播委托跨线程参数限制是新增生成期拒绝；现有 fixture 的标量签名不受影响。既有使用类句柄参数的委托若需要跨线程，必须改为按值快照类型或保留在 JS 线程使用。
- 环境关闭时异步/调度任务可能被取消，Promise 可能永不 resolve；这是 Node 环境销毁的既有语义，不阻塞进程退出。

## 验证矩阵

```sh
dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo
cmake --preset debug -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js"
cmake --build --preset debug && ctest --preset debug --output-on-failure
cmake --preset release -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js"
cmake --build --preset release && ctest --preset release --output-on-failure
cmake --preset asan -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js"
cmake --build --preset asan && ctest --preset asan --output-on-failure
AGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
AGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js" Scripts/ci.sh
```

## 风险与缓解

- TSFN 关闭竞态：`Post`/`InvokeSync` 检查关闭标志；TSFN finalize 清空队列；Worker/环境关闭测试。
- `napi_async_work` 在环境关闭时未完成：Complete 可能不执行；AsyncState 使用 shared_ptr，Node 负责回收 pending work；ASan/Worker 测试验证不挂起、不 UAF。
- 死锁：`InvokeSync` 5 秒超时并取消任务；文档明确 JS 线程不得同步等待调用方线程；测试只验证非阻塞场景和超时错误。
- 跨线程参数生命周期：生成期拒绝类句柄/裸指针参数；标量/字符串/容器按值快照。
- 回调引用释放线程：`JsDelegateCallback` 由 `shared_ptr` 持有；`Post` 任务捕获 `shared_from_this()`；关闭时任务在调度器 drain 路径释放，避免在错误线程调用 N-API。
- 回归：每个 slice 运行既有 21 项 CTest 与 C# 单测。

## 执行结果（2026-12-31）

Stage 3（D2）已实现并验证：

- `ScriptDispatcher` 公共接口在 `Registry.h`；N-API 实现位于 `NAPI/ScriptDispatcher.cpp`，使用 unref 的 `napi_threadsafe_function`，`Post` 非阻塞，`InvokeSync` 在 JS 线程内联、跨线程带 5 秒超时；关闭时返回 `INTERNAL_ERROR`。
- `TSAsync`：`AsyncFunction`/`Method.Async`、`AddAsyncFunction`、`napi_async_work`、Promise resolve/reject、`std::expected` 与 C++ 异常映射、自由函数/实例方法/静态方法；`TSAsync`+`TSOverride` 生成期拒绝。
- 跨线程委托：`DelegateDescriptor.ThreadSafe`、`JsDelegateCallback` 多播 `Post` 快照、单播 `InvokeSync`、未标注跨线程拒绝；生成期拒绝多播签名中的类句柄参数。`TSThreadSafe` 单播委托和 `TSThreadSafe` `TSOverride` 方法通过 `ProxyInvoke`/`ProxyHasOverride` 的 `InvokeSync` 回派。
- Fixture 增加 `ComputeAsync`、`FailAsync`、`ThrowAsync`、`VoidAsync`、`Counter.addAsync`/`twiceAsync`、跨线程广播、`FTransformThreadSafe`、`ThreadValue` 和死锁超时场景。
- 验证：C# 单测 44 项；Debug/Release/ASan+UBSan 各 22 项 CTest 通过；warnings 构建 0 条 `warning:`；`Scripts/ci.sh` 通过；Worker 退出竞态测试通过；`InvokeSync` 死锁超时测试约 5 秒通过。

偏差与边界：

- 只对多播委托拒绝类句柄参数；`TSThreadSafe` 单播使用同步 `InvokeSync`，调用期间调用方对象保持存活，因此仍允许类句柄参数。
- 跨线程多播的 JS 异常发生在 Broadcast 返回之后，只能通过全局 `SetDelegateErrorHandler`/默认 stderr 上报，实例级错误处理器仍只覆盖 JS 线程内同步广播。
- `JsDelegateCallback` 的 `napi_ref` 在非 JS 线程析构时不会调用 `napi_delete_reference`，由环境销毁回收；正常 `remove`/`clear`/析构在 JS 线程执行时立即释放。
- `TSAsync` 与 `TSThreadSafe` 可以同时标注，但 `TSThreadSafe` 对异步工作没有额外效果；`TSAsync` 与 `TSOverride` 禁止组合。
- `TSAsync` 参数中的顶层对象句柄通过 `NativeObject::Lifetime` 保活；包含类句柄的 struct/container 参数的跨线程生命周期仍建议使用纯值类型。
- 其他 JS 宿主、接口专用宏和 QuickJS-NG 后端属于 Stage 4，尚未实现。
