# AgentEngine

跨平台 C++23 内核库，提供声明式反射、动态对象访问、反射 JSON、可选 CLI、本地 IPC 和 MCP 导出。

## 构建与测试

需要 CMake 3.21 或更高版本和支持 C++23 的编译器。预设使用 Ninja。

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

将三条命令中的 `debug` 换成 `release` 即可验证 Release 构建。仓库也提供 [本地 CI 脚本](Scripts/ci.sh)，按顺序完成 C# 生成器单测、Debug 与 Release 的配置、构建和测试：

```sh
Scripts/ci.sh
```

脚本要求 `cmake`、`ninja`、`dotnet` 和 `clang` 已位于 `PATH`。

需要 ASan + UBSan 时使用继承 Debug 的 `asan` 预设：

```sh
cmake --preset asan -DAGENT_NODE_INCLUDE_DIR=/path/to/node/include/node -DAGENT_TSC_EXECUTABLE=/path/to/typescript/lib/tsc.js
cmake --build --preset asan
ctest --preset asan --output-on-failure
```

`AGENT_ENABLE_SANITIZERS=ON` 仅用于顶层独立构建，附加 `-fsanitize=address,undefined -fno-omit-frame-pointer`；Clang 还使用共享 ASan 运行时。作为子目录嵌入时会忽略该开关，不会给宿主目标添加 sanitizer 或警告选项。Node 测试通过 `LD_PRELOAD` 加载动态 ASan 运行库并设置 `ASAN_OPTIONS=detect_leaks=0`，纯 C++ 测试保留默认 LSan 检查，并以 `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1` 运行。`debug`/`release`/`asan` 预设默认开启 `AGENT_ENABLE_WARNINGS=ON`，为顶层仓库目标启用 `-Wall -Wextra`；`Scripts/ci.sh` 也显式传入该开关。作为子目录嵌入时该开关仍被忽略，不会改变宿主编译选项。

生成器单元测试使用 MSTest，可直接运行：

```sh
dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo
```

C# 生成器单测共 97 项；启用 Node 头文件、`tsc` 与 QuickJS 时 Debug/Release/ASan 共 40 项 CTest 通过（含 6 项 Core 原语单测、Node 与 QuickJS 双后端共享验收及跨模块双装配模式验收）；仅启用 Node 时 38 项，仅启用 QuickJS 时 29 项，两者均未启用时 27 项。干净警告构建（`AGENT_ENABLE_WARNINGS=ON`）无 `warning:`，Stage 1 起作为常态门槛。本机已用 Clang 23.1.7 复核 Debug、Release 与 ASan+UBSan，仓库目标无 `warning:`。CI 的 prepare action 固定并缓存 QuickJS-NG 源码提交，Debug / Release / ASan+UBSan 均显式启用 QuickJS 后端。

## 集成

将仓库放到宿主项目的 `AgentEngine/` 目录，在定义宿主目标后添加以下配置。

```cmake
add_subdirectory(AgentEngine)
target_link_libraries(MyApp PRIVATE AgentEngine::AgentEngine)
```

将 `MyApp` 换成宿主目标名。包含 `<AgentEngine/Version.h>` 后，可以用 `AgentEngine::GetVersion()` 读取版本字符串，也可以用 `AgentEngine::GetVersionInfo()` 获取可比较的主版本、次版本和修订版本。

版本查询代码位于 `Source/Runtime/Core/Version/`，测试位于 `Source/Tests/`。修改版本时只需更新根 `CMakeLists.txt` 中的 `project(AgentEngine VERSION ...)`。

## Core 基础原语

`Source/Runtime/Core/` 提供领域无关、纯 C++23 + STL 的基础设施，公开头统一为 `<AgentEngine/Core/...>`：

- `Core/Async/Cancellation.h`：`FCancellationSource` / `FCancellationToken`，线程安全、值语义令牌，`Register()` 返回 `FDelegateHandle`，`Unregister()` 注销回调并作废句柄，已取消立即触发且隔离回调异常。
- `Core/Async/ThreadPool.h`：`FThreadPool`，可配置 worker 数，支持 `std::move_only_function<void()>` 提交与安全 `Drain()`/`Shutdown()`；worker 标识在启动时快照，`Shutdown()` 在锁内移出线程对象后 join/detach，支持并发关闭与 worker 内关闭，启动失败会回收已创建 worker。
- `Core/Logging/Log.h`：`ELogLevel`、`FLogRecord`、`FLogger`，线程安全多 Sink 分发、异常隔离和默认 stderr 输出。
- `Core/Memory/ByteBuffer.h`：`FByteBuffer`（底层 `std::vector<std::byte>`）与 `FByteSpan`（`std::span<const std::byte>`）；`Append` 支持自追加与重叠区间。
- `Core/Serialization/Json.h`：零依赖 RFC 8259 `FJsonValue`，`std::variant` DOM，`Parse()` 返回 `std::expected<FJsonValue, std::string>`，对象键有序保证确定性序列化；校验原始 UTF-8 并接受合法浮点下溢。
- `Core/Serialization/Base64.h`：严格 RFC 4648 `EncodeBase64` / `DecodeBase64`。反射 JSON 用它表示字节缓冲。
- `Reflection/Json.h`：反射驱动的 `ToJson` / `FromJson` / JSON Schema。默认拒绝未知字段和缺失的非可选字段，失败不污染目标对象。

详细契约见 [Core 基础原语](Docs/SystemDesign/Core.md)。

## 首次扫描与 CLI 示例

顶层构建默认启用 `AGENT_BUILD_CLI` 和 `AGENT_BUILD_TOOLS`。构建机需安装 .NET 10 SDK、Clang 和可加载的 libclang，首次还原需要 ClangSharp.Interop 23.1.5。已验证 Linux、Clang 23 和 Ninja。嵌入静态库时工具默认关闭，单独构建内核也可在配置时传入 `-DAGENT_BUILD_CLI=OFF -DAGENT_BUILD_TOOLS=OFF`。已有构建机上的工具时，可设置 `-DAGENT_HOST_TOOL=/path/to/AgentHeaderTool` 跳过源码构建。该路径指向可执行程序，需要提供与其发布方式匹配的运行时、Clang 和 libclang；如果入口是 `.dll` 等需启动器运行的程序，再用 `-DAGENT_HOST_TOOL_RUNNER=dotnet` 指定启动器。

完成 Debug 构建后，在仓库根目录执行以下命令。

```sh
build/debug/Source/Programs/AgentCLI/AgentCLI commands list --json
build/debug/Source/Programs/AgentCLI/AgentCLI commands help text join --json
build/debug/Source/Programs/AgentCLI/AgentCLI text join --left "Hello " --right "世界" --json
```

`Source/Programs/AgentCLI/Commands/Text.h` 演示如何标记外部自由函数。用 `agent_enable_reflection(AgentCLICommands HEADERS Commands/Text.h Commands/Assets.h)` 登记扫描范围，宿主链接 `AgentEngine::CLI`，在启动时调用 `RegisterAgentCLICommandsCLI(CommandRegistry&)`。纯类型注册使用 `Register<目标名>Types(TypeRegistry&)` 并链接 `AgentEngine::AgentEngine`。CLI 支持具名的 `std::string`、`const std::string&`、`bool`、标准有符号和无符号整数、`float`、`double`、`long double`、枚举以及记录对象指针；对象指针由 `ObjectResolver<T>` 在调用前解析。参数和返回值还可以是已反射 `AGENT_STRUCT`、STL 序列 / `array` / `set` / `map`、`std::optional`、`std::variant`、`FByteBuffer` 和 `std::vector<std::byte>` 及其嵌套，外部类型记为 `json`，转换走反射 JSON。`--input-json` 接收整包形参对象，`-` 表示 stdin，且不能与其他业务选项混用。返回值支持 `void`、上述标量、枚举、字符串、结构化值，以及 `std::expected<T, std::string>`。枚举对外使用名称，帮助中的类型为 `string` 并附带 `enum` 数组；数值和布尔分别输出 JSON `number`、`boolean`。有符号和无符号 64 位整数在文本输出、`--json` 信封和 `--input-json` 入口都按原始整数值无损保留，不会退化为 `double`。文本选项按目标宽度解析 `long double`，结构化 `--input-json` 与结构化 JSON 结果则受 JSON 浮点的有限 `double` 范围限制，其生成的 Schema 以 `minimum` / `maximum` 标明该范围。结果超出该范围时，`--json` 与 `--input-json` 都返回退出码 4 和 `INVALID_VALUE`。

选项名从形参名生成 kebab-case。普通参数必填，`CLIDefault(Param="文本")` 可声明 CLI 默认值；字符串可包含逗号，生成期会校验参数名、重复项、类型、范围和枚举成员。整数范围按 Clang 目标判断，浮点默认值拒绝溢出和非零下溢；`long double` 默认值按目标格式校验，8 字节时与 `double` 相同，更宽的已知格式使用该格式的有限范围。帮助将带默认值的参数标为 `required:false` 并给出 `default`。C++ 原生默认实参不会自动成为 CLI 默认值。`--json` 可放在命令前或末尾的选项位置，选项后紧跟的值允许以 `--` 开头。

成员方法也可带 `CLIImport`，所属类型须标记 `AGENT_CLASS` 或 `AGENT_STRUCT`。实例方法默认增加 `--<类名 kebab-case>` 接收者选项，可用 `CLIReceiver` 覆盖，并通过 `ObjectResolver<Owner>` 解析；静态方法没有接收者。私有或受保护成员由生成代码中的 `TypeAccess` 友元包装访问，重载按精确成员指针绑定；右值限定和 `volatile` 限定方法暂不支持。生成的 `Register<目标名>CLI` 使用 `CommandRegistry::Add(std::span<const Command>)` 一次校验并发布整批命令，失败不会留下部分注册。参数值或对象解析失败返回退出码 4，错误码为 `INVALID_VALUE` 或 `OBJECT_NOT_FOUND`；业务失败返回退出码 5，错误码为 `COMMAND_FAILED`。

`AgentEngine.FirstScan` 测试使用虚拟生成头验证首次扫描。生成器为 `BODY_HEADERS` 的每个输入生成同名 `.generated.h`。参考 `Source/Tests/Reflection/Types.h`，将 `#include "AgentTypeTests/Reflection/Types.generated.h"` 放在最后一个包含位置，再在反射类型体内写 `AGENT_GENERATED_BODY()`。派生类可使用 `Super::Run()` 调用首个直接基类实现。

类型测试注册后可用 `Types.Find("Test::ImportTask")` 查询类型描述。CLI 仅注册导出的命令。示例的 `ObjectResolver<Demo::Asset>` 将外部 ID 解析为宿主持有的对象。以下命令查询示例资源，未知 ID 返回退出码 4。

```sh
build/debug/Source/Programs/AgentCLI/AgentCLI asset name --asset textures/brick --json
```

## TypeScript 导出（阶段一、二、三与 D1～D3）

阶段一、二、三支持通过 Node.js N-API 从 TypeScript 调用已导出的函数、public 构造、类实例/静态成员、枚举、结构体，以及标量、字符串、类句柄、STL 容器、`std::optional` 和返回 `std::unique_ptr` 的所有权转移；阶段三支持 `TSSubclassable` 类、`TSOverride` 虚函数回派、`super` 基类调用、纯虚检查与 JS 异常映射；D1 增加 UE 风格委托/事件（支持别名级与属性级 `TSEvent`，禁止外部 `broadcast`/`clear`）、TS 订阅和函数字面量隐式委托参数；D2 增加 `TSAsync` Promise（保活容器/`optional`/结构体中的 JS 持有对象，拒绝跨线程临时借用对象逃逸）、`ScriptDispatcher` 跨线程调度（`Post` 支持只可移动任务，`InvokeSync` 维持 5 秒超时并保护 `ActiveGuard` 与 `BorrowScope`）和 `TSThreadSafe` 同步回派；D3 增加可选的 QuickJS-NG 内嵌后端与双后端共享验收（含顶层 `await` 延迟异常追踪与环境清理钩子）。Stage 7 增加 `Uint8Array` 二进制缓冲区（`Core::FByteBuffer`/`std::vector<std::byte>`/`std::span<const std::byte>`）、`std::variant` 联合类型（含严格运行时类别重叠诊断）、`AGENT_INTERFACE` 纯虚抽象契约与单头增量扫描缓存（`--cache-dir`，v3 条目包含 Overlay 指纹、`__has_include` 探测点且不缓存失败结果）；Stage 8 增加跨模块反射元数据（`<Module>.reflection-meta.json`）、`--import-meta`/`--ts-import` 与 CMake `DEPENDS`/`TS_IMPORT_MAP`/`TS_EXPORT_DIR`，并在 N-API 层以类型标记 external 句柄共享 `EnvTypeHub`，支持统一 `Registry` 聚合和同环境多模块独立挂载两种装配模式。运行时引用清理跟随 JS 环境生命周期，导出对象被 GC 不会失效仍存活的绑定；`EnvTypeHub` 使用不可变类型快照并在释放拥有型对象时失效同地址只读/基类视图。`TSOverride` 方法暂不支持 non-throwing 异常规范、`std::expected`、`std::unique_ptr` 签名；跨线程回派需显式 `TSThreadSafe`。完整契约见 [TypeScript 绑定设计](Docs/SystemDesign/ReflectionTypeScript.md)。

在反射目标上开启 `TS`，再用 `agent_add_typescript_module` 构建 addon。Release 构建后可用 `node --expose-gc Source/Tests/TypeScript/benchmark.mjs <ts目录>` 复测标量、成员调用、构造、容器和虚回派路径；基准不参与 CTest，仓库不以本机历史日志作为验收依据。

```cmake
add_library(AssetTools STATIC Assets.cpp)
target_link_libraries(AssetTools PRIVATE AgentEngine::AgentEngine)
agent_enable_reflection(AssetTools TS HEADERS AssetCommands.h)
agent_add_typescript_module(AssetToolsAddon
    MODULE AssetTools
    SOURCES Addon.cpp
    LIBRARIES AssetTools
    EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts"
    GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated/Reflection/AssetTools/$<CONFIG>/ts")
```

声明使用 `AGENT_FUNCTION(TSExport, TSName="importAsset")`、`AGENT_CLASS(TSExport)`、`AGENT_PROPERTY(TSExport, TSReadWrite)` 等标签。生成产物为 `.d.ts`、`.d.mts`、`.mjs` 和 C++ 适配源码；addon 初始化需调用 `RegisterAssetToolsTS(Registry)` 与 `AgentEngine::Interop::Export`，示例见 [测试 addon](Source/Tests/TypeScript/Addon.cpp)。消费方 TypeScript 配置需启用 `ESNext.Disposable`（或更高的 ES lib）以支持 `Symbol.dispose` 与 `using`。

跨模块引用时，上游目标会生成 `<Module>.reflection-meta.json`。下游在 `agent_enable_reflection` 中声明 `DEPENDS <UpstreamTarget>`（可附加 `TS_IMPORT_MAP <UpstreamModule>=<Specifier>`，或用 `TS_EXPORT_DIR` 指定最终导出目录）即可自动传递 `--import-meta`、上游元数据依赖和 TS 导入路径；上游 `agent_add_typescript_module(... EXPORT_DIR ...)` 会登记导出 `.mjs` 供自动路径计算（使用导出目录自动路径时，上游 addon 需在下游 `agent_enable_reflection` 配置前声明；否则使用 `TS_IMPORT_MAP`）；下游不会重复生成上游类型/委托定义，并在 `.d.ts`/`.d.mts` 顶部按确定顺序生成模块命名空间别名导入（`import type * as <Module> from "..."`，同根命名空间或双上游同名命名空间不会冲突；委托函数字面量与传递类型会补齐对应模块别名）。手工调用 `AgentHeaderTool` 时对应选项为 `--import-meta <Path>` 与 `--ts-import <Module>=<Specifier>`。运行时既可按依赖顺序对同一个 `Registry` 调用多个 `Register<Module>TS` 后统一 `Export`，也可在同一 N-API 环境/宿主中独立挂载多个模块，由带类型标签的 external 句柄共享 `EnvTypeHub` 的类型解析、对象身份表和只读视图，不向脚本暴露原生地址。

构建机需要 Node 头文件。仓库验收不依赖 npm：

```sh
cmake --preset debug -DAGENT_NODE_INCLUDE_DIR=/path/to/node/include/node
cmake --build --preset debug
ctest --preset debug -R '^AgentEngine\.TypeScript' --output-on-failure
```

也可设置 `AGENT_NODE_INCLUDE_DIR` 后运行 `Scripts/ci.sh`，同时验证 Debug 和 Release。没有 Node 头文件时 Node TS 测试会明确跳过；QuickJS 后端仍可单独构建，见下一节。

## 委托与事件（D1）

C++ 委托运行时位于 `Source/Runtime/Reflection/Delegate.h`，使用前同时包含 `Annotations.h` 与 `Delegate.h`。`AGENT_DELEGATE` 只负责让扫描器识别 `using` 别名，不把运行时头文件引入普通反射头。

```cpp
#include <AgentEngine/Reflection/Annotations.h>
#include <AgentEngine/Reflection/Delegate.h>

AGENT_DELEGATE(TSExport, TSEvent)
using FOnPing = AgentEngine::TMulticastDelegate<void(int)>;

AGENT_DELEGATE(TSExport)
using FTransform = AgentEngine::TDelegate<int(int)>;

AGENT_CLASS(TSExport)
class EventSource
{
    AGENT_GENERATED_BODY()
public:
    AGENT_PROPERTY(TSExport, TSReadOnly)
    FOnPing OnPing;

    AGENT_PROPERTY(TSExport, TSReadWrite)
    FTransform Transform;

    AGENT_FUNCTION(TSExport)
    void FirePing(int Value) { OnPing.Broadcast(Value); }
};
```

- C++：`FDelegateHandle`（`IsValid`/`Reset`/比较）、`TDelegate<R(Args...)>`（`Bind`/`Unbind`/`IsBound`/`Execute`/`ExecuteIfBound`）、`TMulticastDelegate<void(Args...)>`（`Add`/`Remove`/`Clear`/`IsBound`/`Broadcast`）。广播先快照、释放锁后调用，回调内可重入 `Add`/`Remove`/`Clear`；单个监听者异常不会中断其余监听者。`SetDelegateErrorHandler` 设置全局错误处理器，委托实例也可 `SetErrorHandler`；默认把委托类型、槽位和异常消息写到 stderr。
- TS：生成的 `.d.ts`/`.d.mts` 始终导出 `DelegateHandle`、`Delegate<F>`、`MulticastDelegate<F>`、`EventDelegate<F>`；`AGENT_DELEGATE(TSExport)` 生成对应 `export type` 别名，`TSEvent` 只允许多播委托，TS 侧只暴露 `add`/`remove`/`isBound`，不暴露 `broadcast`。C++ 函数参数为单播委托类型时，TS 可直接传函数字面量，也可传已有的 `Delegate` 包装对象；多播参数同理接受函数字面量或 `MulticastDelegate` 包装对象。委托参数中的 `std::span<const std::byte>` 映射为 `Uint8Array`，回派时按值复制，脚本修改不影响 C++ 原缓冲区。
- 生命周期：`add`/`bind` 期间强引用 JS 回调；`remove`/`unbind`/`clear` 或 C++ 委托析构立即释放；`DelegateHandle.dispose()` 等价于从原委托 `remove`，可重复调用，`isValid` 在 remove/clear/宿主对象销毁后为 false。`DelegateHandle` 实现 `Symbol.dispose`，可用于 `using`。
- 线程：多播委托从非 JS 线程广播时按值快照参数，通过 `ScriptDispatcher::Post` 投递到 JS 线程；生成期拒绝包含类句柄/裸指针参数的多播签名。单播委托与 `TSOverride` 虚函数默认在非 JS 线程拒绝，只有显式 `TSThreadSafe` 才通过 `ScriptDispatcher::InvokeSync` 同步回派（调用线程阻塞等待 JS 线程，超时返回错误；JS 线程不得同时同步等待调用方线程）。同步单播中的 JS 异常转为 `AgentError`/`Interop::Error`；多播异常清理 pending exception、上报错误处理器后继续通知。

## 调度、异步与跨线程（D2）

`Source/Runtime/Interop/Registry.h` 定义后端无关的 `ScriptDispatcher`：`IsScriptThread()`、`Post(ScriptTask)` 和 `InvokeSync(ScriptSyncTask)`。N-API 后端用 `napi_threadsafe_function` 实现，TSFN 创建后 unref，不阻止 Node 正常退出；环境关闭时 `Post` 返回 false、`InvokeSync` 返回 `INTERNAL_ERROR`，未执行任务被取消。`InvokeSync` 在 JS 线程内联执行，跨线程调用带 5 秒超时并把可能的死锁转为错误。

- `AGENT_FUNCTION(TSExport, TSAsync)` 在 `.d.ts`/`.d.mts` 中返回 `Promise<T>`（void 为 `Promise<void>`，`std::expected<T, std::string>` 为 `Promise<T>`）。调用时在 JS 线程完成参数转换和对象保活，C++ 函数在 `napi_async_work` 工作线程执行，完成时回 JS 线程 resolve；`std::expected` 失败或 C++ 异常 reject 为带 `code` 的 `AgentError`。支持自由函数、实例方法和静态方法；`TSAsync` 不能与 `TSOverride` 组合。
- 多播委托跨线程广播自动按值快照标量/字符串/结构体/容器参数并 `Post`；多播签名包含类指针/类引用或容器中的类句柄会在生成期拒绝，避免裸指针跨线程悬空。单播委托和 `TSOverride` 在非 JS 线程默认报错；`AGENT_DELEGATE(TSExport, TSThreadSafe)` 与 `AGENT_FUNCTION(TSExport, TSThreadSafe)` 启用 `InvokeSync`。
- 取消：`FCancellationToken`/`FCancellationSource` 通过 N-API 桥接为 `CancellationToken`/`CancellationSource`（命名空间内与顶层都导出），`CancellationSource` 暴露 `token`、`cancelled`、`cancel()` 与 `[Symbol.dispose]()`，参数同时接受 `AbortSignal`。`TSAsync` 在预取消或完成时观察到已取消的 token 会以 `code: "CANCELLED"` reject；宿主 `Reset()`/析构在关闭环境前先取消在途桥接源，避免等待工作线程时死锁。
- 测试：`AgentEngine.TypeScriptAsync` 覆盖 Promise resolve/reject、并发异步、跨线程广播、`TSThreadSafe` 单播和虚方法回派；Worker 测试包含异步/调度任务待处理时退出、异步结果解析和跨线程事件。

## QuickJS-NG 内嵌后端（D3）

`AgentEngine::Interop` 只含后端无关注册表；`AgentEngine::InteropNAPI` 是 Node N-API 后端；`AgentEngine::InteropQuickJS` 是可选 QuickJS-NG 后端。生成的 `*.ts.generated.cpp` 只链接核心目标，不包含 Node 或 QuickJS 头文件。

启用 QuickJS：

```sh
cmake --preset debug \
  -DAGENT_ENABLE_QUICKJS=ON \
  -DAGENT_QUICKJS_SOURCE_DIR=/path/to/quickjs
cmake --build --preset debug
ctest --preset debug -R '^AgentEngine\.InteropQuickJS$' --output-on-failure
```

不设置 `AGENT_QUICKJS_SOURCE_DIR` 时，CMake 从 `https://github.com/quickjs-ng/quickjs.git` 的固定提交 `56499f410f593162fe2b64c782ca684fe0a3617d` 获取源码。QuickJS 只构建 `qjs` 静态库并启用 `QJS_ENABLE_NAPI`。`Scripts/ci.sh` 在设置 `AGENT_ENABLE_QUICKJS=ON` 或 `AGENT_QUICKJS_SOURCE_DIR` 时把选项传入 Debug/Release 配置；GitHub Actions 的 prepare action 按同一固定提交下载并缓存源码，Debug / Release / ASan+UBSan 作业均启用 QuickJS。

内嵌宿主 API 位于 `<AgentEngine/Interop/QuickJS/Host.h>`：

```cpp
AgentEngine::Interop::QuickJS::HostOptions Options;
Options.ThreadPool = SharedPool;          // 可选：注入共享 FThreadPool
Options.LogSink = [](const AgentEngine::FLogRecord& Record) { /* 宿主日志回调 */ };
AgentEngine::Interop::QuickJS::Host Host(Options);
Host.MountModule("AgentTsFixture", std::move(Registry));
Host.RegisterVirtualModule("app/util.mjs", "export const value = 42;");
Host.AddSearchRoot("/sandbox/modules");   // 可选：本地沙箱根目录
Host.ExecuteModule(SuiteSource, "app/main.mjs");
while (!Host.ReadGlobalBool("__agentAcceptanceDone"))
    Host.Pump();
```

`HostOptions` 可注入共享 `Core::FThreadPool`、`Core::FLogger`/`FLogSink`、自有 worker 数以及 QuickJS 内存/栈上限；未注入线程池时每个 Host 创建自有线程池。注入外部 `FLogger` 时 Host 不会向其追加或移除 sink，`FLogSink` 由 Host 按同一最低级别直接分发。`MountModule` 把 Registry 导出注册为 C 模块和 `globalThis[name]`，同一 Host 可挂载多个模块并共享一个 N-API 环境与 `EnvTypeHub`；模块加载器优先命中已挂载原生模块，其次查 `RegisterVirtualModule` 的内存 VFS，最后在 `AddSearchRoot` 的沙箱根目录中查找文件，`./`/`../` 会被规范化并拒绝越界路径。`ExecuteModule` 以 ESM 执行源码；`Tick`/`Pump` 推进定时器、TSFN 调用、异步工作完成回调和 QuickJS 微任务，`PumpEnv` 每次只处理一个事件以便 `Pump(MaxIterations)` 限界；`NextTimerDelay()` 返回下一个定时器到期时间。宿主销毁或 `Reset()` 时取消未完成异步工作、等待任务结束、释放定时器回调并清理环境；`Reset()` 会销毁并重建 `JSRuntime`/上下文，再按原顺序重新挂载模块，旧会话 job 不会在新会话执行；`Reset()` 失败后后续执行/推进/GC 调用会安全返回。`LastError()` 保留 JS 异常的 `error.stack`。

`Shim` 的事件队列已按 `napi_env` 隔离为 `EnvEventLoop`，不再使用进程级全局队列/锁；`napi_queue_async_work` 由 `Core::FThreadPool` 执行，关闭时等待任务结束并只对确实排队且尚未交付的工作以 `napi_cancelled` 完成一次回调。TSFN 与 `EnvEventLoop` 由 `std::shared_ptr` 管理生命周期，外部线程调用与 `ShutdownEnv` 并发时不会释放正在使用的对象；清理钩子逐个取出执行，允许前序钩子移除后续钩子。同一进程内多个 Host 可并发或交替 `Pump` 并独立销毁。`console.{debug,log,info,warn,error}` 桥接到 `Core::FLogger`，`setTimeout`/`clearTimeout`/`setInterval`/`clearInterval` 由单调时钟驱动，超长延时按上限钳制，定时器 ID 回绕不会覆盖存活条目。

共享验收套件位于 `Source/Tests/Interop/shared-acceptance.mjs`，不依赖 Node 模块或定时器；Node 后端的 `AgentEngine.InteropSharedNode` 和 QuickJS 后端的 `AgentEngine.InteropQuickJS` 执行同一套函数、结构体、容器、类句柄、继承、委托/事件、`TSAsync`、跨线程多播、`TSThreadSafe`、`Uint8Array`、`std::variant` 与 `AGENT_INTERFACE` 用例。`Source/Tests/CrossModule/cross-acceptance.mjs` 进一步把 `Core` 上游模块（`FByteBuffer`、`FCancellationSource` 等）与 `App` 下游模块通过 `DEPENDS` 串接，验证跨模块函数/方法、`TSAsync`、容器、`variant`、`AGENT_INTERFACE`、原生派生类/接口与下游容器、继承、`===` 身份与只读视图，并覆盖统一 Registry 聚合与独立挂载两种模式。QuickJS 测试还覆盖多 Host 隔离/并发、异步压力、VFS/沙箱加载与越界拒绝、`console`、定时器、热重载和 `LastError` 栈。QuickJS 测试不启动 Node，也不需要 Node 头文件。

边界：宿主销毁前仍须让持有原生回调的外部线程停止进入脚本（`napi_call_threadsafe_function` 在关闭后返回 `napi_closing`）；QuickJS 的 N-API 不是 Node 的完整实现，Node 特有 API 不在承诺范围。

## C++ 动态属性与方法

完成模块注册后，可通过 `AgentEngine::TypeRegistry` 按名称操作已有对象。以下片段使用 `Source/Tests/Reflection/Dynamic.h` 中的测试类型。

```cpp
Test::DoubleCounter Counter;
// Types 是已经完成注册的 AgentEngine::TypeRegistry。
auto Written = Types.SetProperty(Counter, "Count", 3);
std::array<std::any, 1> Args{4};
auto Result = Types.Invoke(Counter, "Add", Args);
auto Count = Types.GetProperty(Counter, "Count");
if (Written && Result && Count)
{
    const int* Value = std::any_cast<int>(&*Count); // 11，派生类将增量翻倍
}
```

多态对象优先从已注册的动态类型开始查询，实际类型未注册时使用静态类型。调用成员指针保留虚分派。对象由调用者持有，反射操作在当前线程同步完成。属性和方法结果通过 `std::any` 按值传递，成功的 `void` 调用返回空值。字符串使用 `std::string` 传递。失败通过 `std::expected` 返回 `ReflectionError`。

当前版本使用 C++ RTTI，支持可取地址的字段与普通实例方法。只读对象只允许读属性及调用常量方法。`AGENT_PROPERTY(ReadOnly)` 和原生常量字段均禁用动态写入。业务函数自身应遵循项目的显式错误返回约定。

### 私有成员与函数重载

在 `BODY_HEADERS` 登记的头文件中，将 `AGENT_GENERATED_BODY()` 放在类型体开头。生成器会为该类型声明专属的友元访问器。只有显式标记的 `AGENT_PROPERTY`、`AGENT_FUNCTION` 进入反射表，包括 `private` 和 `protected` 成员。原生 C++ 访问权限照常生效。示例见 `Source/Tests/Reflection/Dynamic.h` 的 `Test::Vault`。

`Invoke` 先根据参数数量和对象可写性筛选候选，再依次优先选择需要转换的参数更少、继承距离更近、可写对象上的非 const 方法。若同一层存在多个同等匹配的候选，返回 `ReflectionError::AmbiguousOverload`，所有候选均不会执行。

```cpp
Test::Vault Vault;
std::array<std::any, 1> Args{4};
auto Updated = Types.Invoke(Vault, "Update", Args);
auto Chosen = Types.InvokeExact(Vault, "Choose", "int (const int &)", Args);
```

`InvokeExact` 的签名取自 `Types.Find("Test::Vault")->Methods` 中对应的 `MethodInfo::Type`。这能区分 `int` 与 `const int&` 等动态值相同的签名。自由函数的 CLI 重载应分配不同的分类和命令名组合，生成器按声明签名绑定。

### 静态方法、默认参数和引用写回

C# 工具入口位于 `Programs/AgentHeaderTool/`，扫描和生成模块位于 `Programs/ReflectionCodeGen/`。生成器按 `Diagnostics`（统一诊断和稳定码）、`Frontend`（注释/宏解析、libclang 扫描）、`Model`（只读 IR）、`Validation`（纯内存语义校验）和 `Emission`（各类产物发射）分层；`CppHeaderScanner.TypeScript.*`、`TypeScriptValidator.*` 与 `TsAdapterEmitter.*` 再按签名解析/语义查询、基础与声明校验、描述符/委托/代理发射拆分，均保持 partial 类型的内部边界。`AgentHeaderTool` 通过 `GenerationPipeline` 按入口头并发扫描并按输入序归并，输出保持确定性。诊断格式为 `file:line:col: severity [AHTxxxx]: message`，单次扫描会收集全部独立错误；`--timing` 把各阶段耗时写到 stderr，不影响生成产物。测试位于 `Programs/ReflectionCodeGen.Tests/`，不依赖 libclang。生成代码也随警告门槛调整：`Required == 0` 时不再生成 `std::size_t < 0` 的恒假比较，没有对象参数的 CLI 回调不命名未使用的 `Context` 形参。运行时的 `InvokeStatic` 接受限定类型名、方法名、参数和可选的精确签名。实例方法使用 `Invoke`。两者均可省略尾部默认实参，生成的适配器会在调用时通过原生声明求值。重载存在时生成器只接受能够安全补入的简单字面量默认值。默认实参必须在扫描的头文件中可见。若省略参数导致调用歧义，请传齐实参。

```cpp
int Number = 10;
std::array<std::any, 1> Args{std::ref(Number)};
auto Result = Types.InvokeStatic("Test::Vault", "Increment", Args);
// 成功时调用 Increment(int& Number, int Step = 2)，Number 变为 12。
```

可写左值引用用 `std::ref` 显式借用，原变量需在同步调用期间有效。数值自动转换只应用于普通值和只读引用。CLI 参数规则独立于原生成员方法的默认参数。

### 数值转换与多继承

`SetProperty`、`Invoke`、`InvokeExact` 和 `InvokeStatic` 支持标准有符号和无符号整数、浮点数之间的无损转换。例如 `7.0` 可以写入 `unsigned`，负数、带小数的值和超范围值会返回 `TypeMismatch`。浮点转换要求往返后数值相同。布尔值、普通字符、枚举、可写引用保持精确类型匹配。转换失败时不写入对象，不调用方法。

`TypeInfo::Bases` 按声明顺序保存直接基类，`Base` 和 `Super` 取第一项。虚继承路径共享同一个基类子对象时只查询一次。非虚继承保留各个独立子对象，不同继承路径上的同名属性返回 `AmbiguousMember`，同等匹配的方法返回 `AmbiguousOverload`。可将对象显式转换为目标基类引用后再调用，例如 `Types.Invoke(static_cast<Test::Right&>(Both), "Read")`。参见 `Source/Tests/Reflection/Multiple.h`。

### 按需反射与动态对象

在启用反射的类或结构体内，使用 `AGENT_CONSTRUCTOR()` 逐个标记允许动态创建的构造函数。普通类和未标记的成员不会自动入表。已标记的基类虚函数仍遵循 C++ 虚分派。CLI 命令单独通过 `CLIImport` 选择。

```cpp
std::array<std::any, 2> Args{std::string("Brick"), 5};
auto Object = Types.Create("Test::Resource", Args);
if (Object)
{
    auto Result = Types.Invoke(*Object, "Read");
    Object->Reset();
}
```

`TypeInfo::Constructors` 提供候选签名和参数信息，`Create` 可用第三个参数指定签名。成功时返回可移动的独占句柄，离开作用域或调用 `Reset()` 时由具体类型的删除器释放实例。移动后或释放后再次访问会返回 `InvalidObject`。通过 `Get<T>()` 借用的指针只在实例存活期间有效。加载生成代码的模块必须存活到所有实例释放为止。测试样例见 `Source/Tests/Reflection/Lifetime.h`。

### STL 容器属性

为字段添加 `AGENT_PROPERTY()` 后，`PropertyInfo::Container` 提供容器类别、键类型与元素类型。普通属性的这个指针为空。通过 `AccessContainer` 操作现有对象或动态句柄，读取返回副本，修改直接写入原生字段。下面使用 [Inventory 测试类型](Source/Tests/Reflection/Collections.h)。

```cpp
using enum AgentEngine::ContainerOperation;
Test::Inventory Inventory;
auto Added = Types.AccessContainer(Inventory, "Numbers", Add, 12);
auto First = Types.AccessContainer(Inventory, "Numbers", Get, 0);
auto Updated = Types.AccessContainer(Inventory, "Names", Set, 7, std::string("Brick"));
```

| 容器 | 键 | 支持的修改 |
| --- | --- | --- |
| `vector`、`deque`、`list` | 从零开始的索引 | `Add, Value` 追加，`Set, Index, Value` 替换，`Erase, Index` 删除，`Clear` 清空 |
| `array` | 从零开始的索引 | `Set, Index, Value` 替换，长度固定 |
| `map`、`unordered_map` | 原生键 | `Add, Key, Value` 仅新增，`Set, Key, Value` 插入或更新，`Erase, Key` 删除，`Clear` 清空 |
| `set`、`unordered_set` | 元素本身 | `Add, Value` 插入，`Erase, Value` 删除，`Clear` 清空 |

所有容器支持 `Size`、`Keys` 和 `Get, Key`，分别返回 `std::size_t`、`std::vector<std::any>` 和元素副本。无序容器的键顺序取决于原生遍历顺序。键和值需可复制，数值支持无损转换。用 `std::string` 传递字符串。只读对象和 `ReadOnly` 字段禁止修改。

### 枚举名称映射

使用 `AGENT_ENUM()` 登记枚举。按名称精确匹配枚举项，大小写敏感。同值别名均可解析，反查时选用源码中第一个名称。

```cpp
auto State = Types.EnumFromString<Test::State>("Ready");
auto Dynamic = Types.EnumFromString("Test::State", "Alias");
if (Dynamic)
{
    auto Name = Types.EnumToString(*Dynamic); // Ready
    auto Written = Types.SetProperty(Inventory, "Status", *Dynamic);
}
```

模板接口返回原生枚举，动态接口返回装有原生枚举的 `std::any`。未知名称和值分别返回 `UnknownEnumName` 和 `UnknownEnumValue`。枚举转换显式调用，字符串不会自动替换枚举参数。

### 宿主接入边界

- `CommandContext::Bind(Service)` 为本次调用借用宿主服务。`ObjectResolver<T>::Resolve(Context, Id)` 可通过 `Context.Find<ServiceType>()` 获取实例。服务和借用对象应覆盖调用期间。嵌入场景可用 `Commands.Run(Args, Context, Out, Err)` 指定输出流。
- 使用 `GetStaticProperty(TypeName, Name)` 和 `SetStaticProperty(TypeName, Name, Value)` 访问静态字段。属性查询按继承路径应用名字隐藏。方法仍合并已登记的候选并优先精确匹配，因此基类精确匹配可以优先于需要转换的派生重载。
- 不可复制的普通字段读取为 `std::cref` 借用，非复制类型的常量引用参数同样用 `std::cref` 传入。借用不得超出原对象寿命。动态调用没有隐式转移所有权，右值限定成员会在生成期报告诊断。

## 协议与本地 IPC

`AgentEngine::Protocol` 提供 JSON-RPC 2.0、NDJSON 与 `Content-Length` 帧、命令 RPC 和 MCP Server。`AgentEngine::IPC` 在其上提供 POSIX Unix Domain Socket。公开头不暴露 socket 类型。运行目录默认是 `$XDG_RUNTIME_DIR/agentengine`，否则是 `/tmp/agentengine-<uid>`，目录权限 `0700`，socket 权限 `0600`。启动前先探测活进程，只清理确认已经拒绝连接的陈旧 socket。

示例 `AgentCLI` 保留原有本地命令，并增加进程内 `counter` 状态：

```sh
AgentCLI --serve /tmp/agent.sock --instance demo
AgentCLI --connect /tmp/agent.sock counter increment --delta 1
AgentCLI --instance demo counter get --json
AgentCLI --mcp
AgentCLI --mcp --connect /tmp/agent.sock
AgentCLI --serve /tmp/agent.sock --runtime-directory /run/user/1000/agentengine
```

`--runtime-directory` 覆盖运行目录；`--connect` 优先于环境变量 `AGENT_ENGINE_ENDPOINT`，后者优先于 `--instance`。远程转发保持本地 CLI 的文本、`--json` 和退出码 `0/2/3/4/5`。stdin 原始输入上限与编码后请求帧上限均为 16 MiB；超过任一限制时返回退出码 `4` 和错误码 `INPUT_TOO_LARGE`，不归类为主机不可用。客户端在发送前判定超限时不会关闭仍然健康的连接，缩小输入后可继续复用同一客户端。连接失败、超时或多个未命名活实例返回退出码 `1`，错误码分别是 `HOST_UNAVAILABLE`、`HOST_TIMEOUT` 和 `AMBIGUOUS_INSTANCE`。MCP 工具名是 `<category>_<name>`，stdio 默认使用 NDJSON 帧（首行 `Content-Length:` 时兼容旧帧）；业务失败返回 `isError: true`，并携带稳定的 `error.code`。本地 IPC、`--serve` 和 IPC 测试共用 `AGENT_LOCAL_IPC_SUPPORTED`（当前为 Linux）。Windows、macOS 等非 Linux 构建使用 IPC stub，并保留本地命令与本地 `--mcp`；`--serve` 明确报告不支持。

## 许可证

本项目采用自定义 **MIT-NC（MIT - No Claude）** 协议，详见 [LICENSE](LICENSE)。

除明确排除项外，允许按类 MIT 条款自由使用、修改与分发（含商业用途）；**明确禁止 Anthropic, PBC 及其关联方以及 Claude 系列模型、产品、Agent 与服务**对本仓库源码与文档进行使用、复制、修改、分发、抓取、训练、微调、评测或推理。该协议为自定义许可，并非标准 OSI MIT 协议。
