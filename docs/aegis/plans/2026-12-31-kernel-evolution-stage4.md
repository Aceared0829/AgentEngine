# AgentEngine 内核深化演进 Stage 4（选项 D3）实施计划

日期：2026-12-31

基线：`main` @ `32e9bf1`（Stage 3 已验证并提交）。

Aegis Visibility：Stage 4 要同时守住两条边界：生成代码不能依赖具体 JS 引擎头文件，QuickJS-NG 又不能要求宿主自己重写第二套绑定。实现上把 `Interop` 拆成后端无关核心、Node N-API 后端和 QuickJS 后端三个目标，再用同一套共享 JS 验收套件证明两个后端语义一致。QuickJS-NG 的 N-API 已覆盖同步接口，但缺少 `napi_threadsafe_function` 与 `napi_async_work`，因此补一个由宿主 `Pump` 驱动的 shim，并在文档中明确单宿主与线程退出边界。

## Goal

1. 拆分 `AgentEngine::Interop`：生成代码只链接后端无关核心；Node N-API 与 QuickJS-NG 各自作为独立后端目标；现有 `agent_add_typescript_module` 继续链接 Node 后端。
2. 增加可选的 QuickJS-NG 后端（`AGENT_ENABLE_QUICKJS`，默认 OFF），支持本地源码目录与固定提交的 `FetchContent` 获取。
3. 提供内嵌宿主 API：创建 Runtime/Context、挂载 Registry 模块、执行 ESM、驱动微任务与异步/线程安全回调、读取全局结果和错误。
4. 在 QuickJS 的 N-API 之上补齐 `napi_threadsafe_function` 与 `napi_async_work`，保持 `ScriptDispatcher`、`TSAsync`、跨线程多播和 `TSThreadSafe` 的既有语义。
5. 增加不依赖 Node 模块的共享 JS 验收套件，同一套件在 Node 和 QuickJS 两个后端执行并通过；QuickJS 测试不依赖 Node 头文件或 Node 进程。
6. 保持现有 C# 单测、Node 后端 CTest、宏语法、CLI 契约和 Stage 1～3 语义不回退；Debug/Release/ASan+UBSan、warnings 与 `Scripts/ci.sh` 全部通过。

## 架构

### 目标拆分

- `AgentEngine::Interop`（`AgentEngineInterop`）：只包含 `Interop/Registry.cpp`，依赖 `AgentEngine::AgentEngine`，不包含 Node/QuickJS 头文件。生成的 `*.ts.generated.cpp` 只链接此目标。
- `AgentEngine::InteropNAPI`（`AgentEngineInteropNAPI`）：现有 N-API 适配源文件，使用 `AGENT_NODE_INCLUDE_DIR`；`agent_add_typescript_module` 改为链接此目标，`.node` 扩展行为不变。
- `AgentEngine::InteropQuickJS`（`AgentEngineInteropQuickJS`）：复用同一批 N-API 适配源文件，但编译时使用 QuickJS-NG 的 `node_api.h` 与兼容 shim；链接 `qjs`、`Shim.cpp` 和 `Host.cpp`。该目标只在 `AGENT_ENABLE_QUICKJS=ON` 时定义。

### QuickJS-NG 依赖

- 根 `CMakeLists.txt` 增加 `AGENT_ENABLE_QUICKJS`（默认 OFF）。
- `AGENT_QUICKJS_SOURCE_DIR` 可指向本地 QuickJS-NG 源码；未提供时 `FetchContent` 从 `https://github.com/quickjs-ng/quickjs.git` 获取固定提交 `56499f410f593162fe2b64c782ca684fe0a3617d`。
- 关闭 QuickJS 的安装、libc、示例和 CLI，只启用 `QJS_ENABLE_NAPI` 并构建 `qjs` 静态库；第三方目标加 `-w` 抑制警告，不改变仓库自身的警告门槛。
- 生成一个包装 `node_api.h`，先包含 QuickJS 的 N-API 头，再包含 `Shim.h`。该包装目录在 QuickJS 目标的包含路径中排在 QuickJS 源码目录之前，确保 N-API 适配源文件看到异步/TSFN 声明。

### N-API 兼容 shim

QuickJS-NG 提供同步 N-API、Promise 和 job 队列，但没有线程安全函数与异步工作接口。`Interop/QuickJS/Shim.h/.cpp` 补齐：

- `napi_create_threadsafe_function` / `napi_call_threadsafe_function` / `napi_unref_threadsafe_function`：调用进入全局待处理队列，由 JS 线程上的 `PumpPending` 取出并调用 `CallJs`。`napi_call_threadsafe_function` 在关闭中返回 `napi_closing`。
- `napi_create_async_work` / `napi_queue_async_work` / `napi_delete_async_work`：工作线程执行 `Execute`，完成后把 `Complete` 放入完成队列；JS 线程 `PumpPending` 调用 `Complete`。`napi_delete_async_work` 在需要时 join 工作线程并从登记表移除。
- 每次调用 `CallJs` / `Complete` / TSFN finalizer 前打开 `napi_open_handle_scope`，调用后关闭。QuickJS 的 N-API 要求活动 handle scope 才能创建 `napi_value`；缺少它会静默失败并使 Promise 永不 resolve。
- `ShutdownPending` 设置关闭标志、清空队列、调用 TSFN finalizer 并 join 异步工作线程，防止宿主销毁后留下悬空完成项。

### 内嵌宿主 API

`Interop/QuickJS/Host.h/.cpp` 提供 `AgentEngine::Interop::QuickJS::Host`：

- `Host()` 创建 `JSRuntime`/`JSContext`，安装模块加载器，并在缺少 `Symbol.dispose` 时提供稳定符号。
- `MountModule(name, Registry)` 用 `JS_NewNapiAddon` 安装 `Interop::Export`，把导出对象同时注册为 C 模块和 `globalThis[name]`；挂载错误保留在宿主错误状态。
- `ExecuteModule(source, name)` 以 ESM 执行源码，并调用一次 `Pump`；异步工作尚未完成时返回，由调用方继续驱动。
- `Tick()` 处理一次 shim 事件队列与 `JS_ExecutePendingJob`；`Pump(maxIterations)` 反复 `Tick` 直到没有立即可处理事件。该 API 不等待未来到达的工作线程事件，宿主需要在自己的事件循环中重复调用。
- `ReadGlobalString` / `ReadGlobalBool` 读取验收结果；`CollectGarbage`、`HasError`、`LastError` 提供诊断。
- `Host.h` 通过转发头以 `<AgentEngine/Interop/QuickJS/Host.h>` 暴露，并公开 QuickJS 头文件包含目录。

### 共享验收

- `Source/Tests/Interop/shared-acceptance.mjs` 不导入 Node 模块、不使用 `node:test`/`node:assert`/定时器；导出 `run(api, module)` 并返回逐项 `{name, ok, error}`。
- 覆盖函数/标量/枚举/结构体、容器/optional/unique_ptr、类句柄与 dispose、`TSOverride`/`super`/纯虚、委托/事件与异常隔离、`TSAsync` resolve/reject/并发、跨线程多播事件、`TSThreadSafe` 单播和 `TSOverride`。
- Fixture 增加 `waitTransformThread`、`waitTaskThread`（`TSAsync` 轮询工作线程结果）与 `WaitAsync`（共享套件用原生异步实现超时，避免依赖宿主定时器）；启动工作线程前清零结果原子量。
- Node 侧用 `shared-acceptance.node.mjs` 导入生成的 ESM 模块；QuickJS 侧由 C++ 宿主测试导入挂载模块、执行共享套件和 driver，循环 `Pump` 直到完成或超时。

## 任务拆分

### 1. 目标拆分与 QuickJS 依赖

文件：`CMakeLists.txt`、`Source/Runtime/CMakeLists.txt`、`CMake/Reflection.cmake`。

改动：核心/NAPI/QuickJS 三目标、`AGENT_ENABLE_QUICKJS`、`AGENT_QUICKJS_SOURCE_DIR`、FetchContent 固定提交、shim 包装头与转发头。验证：Node 后端既有 CTest 不回退。

### 2. QuickJS shim 与内嵌宿主

文件：`Source/Runtime/Interop/QuickJS/Shim.h/.cpp`、`Host.h/.cpp`。

改动：TSFN/async work shim、handle scope、关闭清理、模块挂载、ESM 执行、事件驱动与全局结果读取。验证：QuickJS 目标编译通过，共享验收全部通过。

### 3. Fixture 与共享验收

文件：`Source/Tests/TypeScript/Fixture.h/.cpp`、`Source/Tests/Interop/shared-acceptance.mjs`、`shared-acceptance.node.mjs`、`QuickJSHostTest.cpp`、`Source/Tests/Interop/CMakeLists.txt`、`Source/Tests/TypeScript/CMakeLists.txt`、`Source/Tests/CMakeLists.txt`。

改动：异步等待函数、共享套件、Node runner、QuickJS 宿主测试、CTest 注册与 Node 缺失时的 QuickJS 独立构建路径。

### 4. 文档与 CI

文件：`Docs/Design.md`、`Docs/SystemDesign/ReflectionTypeScript.md`、`Docs/SystemDesign/ReflectionBuild.md`、`README.md`、`Scripts/ci.sh`、本计划。

改动：记录三目标边界、QuickJS 获取与构建、宿主 API、事件循环、共享验收、单宿主/线程退出限制与测试数量；`Scripts/ci.sh` 支持可选 QuickJS 配置。

### 5. 全量验证

验证矩阵：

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

QuickJS 后端使用独立构建目录验证 Debug/Release/ASan：

```sh
cmake -S . -B build/quickjs-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DAGENT_ENABLE_WARNINGS=ON -DAGENT_ENABLE_QUICKJS=ON \
  -DAGENT_QUICKJS_SOURCE_DIR="$PWD/build/quickjs-src/quickjs" \
  -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js"
cmake --build build/quickjs-debug && ctest --test-dir build/quickjs-debug --output-on-failure
```

并验证 warnings 构建 0 条 `warning:`、`Registry.h` 与生成的 `*.ts.generated.cpp` 不包含 `<node_api.h>`/QuickJS 头，以及 QuickJS 在未提供 Node 头文件时可独立构建和运行。

## 兼容边界与风险

- 现有宏语法、CLI 契约、Node addon 行为和 Stage 1～3 测试保持不变；`AGENT_ENABLE_QUICKJS` 默认 OFF，不改变既有构建。
- QuickJS 后端的 shim 使用进程级事件队列，按“一个内嵌宿主/进程”设计；多个宿主并发使用同一进程时需由宿主串行驱动，或后续改为按 env 分队列。文档明确该边界。
- 宿主销毁前必须让仍持有原生回调的外部线程停止进入脚本；`Host` 会取消队列、join 异步工作并调用 TSFN finalizer，但不会追踪宿主自行创建的线程。
- `Pump` 只处理当前已就绪的事件；异步工作或跨线程事件到达前可能返回。调用方必须循环驱动或接入自身事件循环。
- QuickJS 的 N-API 不是 Node 的完整实现；共享验收覆盖当前导出面，不承诺 Node 特有 API（Buffer、Worker、Node 模块加载等）。
- QuickJS 依赖通过固定提交获取；无网络环境使用 `AGENT_QUICKJS_SOURCE_DIR` 指向本地源码。
- 测试新增 `WaitAsync` 作为原生超时机制，可能让进程多等待一个超时周期；这是为了避免共享套件依赖宿主定时器。

## 执行结果

（在完成全量验证后补充。）

## 执行结果（2026-12-31）

Stage 4（D3）已实现并验证：

- 目标拆分：`AgentEngine::Interop` 只保留 `Interop/Registry.cpp`；`AgentEngine::InteropNAPI` 承载 Node N-API 适配；`AgentEngine::InteropQuickJS` 复用 N-API 适配源文件并链接 `qjs`、`Shim`、`Host`。`agent_add_typescript_module` 改为链接 NAPI 目标，Node `.node` 扩展与 Stage 1～3 行为不变。生成的 `*.ts.generated.cpp` 只链接核心目标。
- QuickJS 依赖：新增 `AGENT_ENABLE_QUICKJS`（默认 OFF）与 `AGENT_QUICKJS_SOURCE_DIR`；未指定本地源码时 `FetchContent` 获取固定提交 `56499f410f593162fe2b64c782ca684fe0a3617d`。关闭 QuickJS 安装、libc、示例和 CLI，启用 `QJS_ENABLE_NAPI`，第三方目标加 `-w`。
- Shim：`Interop/QuickJS/Shim.h/.cpp` 补齐 `napi_threadsafe_function` 与 `napi_async_work`；JS 线程 `PumpPending` 驱动 `CallJs`/`Complete`，每次回调前后打开/关闭 N-API handle scope；宿主销毁时先 join/取消异步工作、再调用 TSFN finalizer。
- 宿主：`Host` 提供 `MountModule`、`ExecuteModule`、`Tick`/`Pump`、`ReadGlobalString`/`ReadGlobalBool`、`CollectGarbage`、`HasError`/`LastError`。`Host.h` 通过 `<AgentEngine/Interop/QuickJS/Host.h>` 转发，QuickJS 头文件目录为公开包含路径。
- 共享验收：`Source/Tests/Interop/shared-acceptance.mjs` 不导入 Node 模块、不使用 Node 定时器；覆盖函数/标量/枚举/结构体、容器/optional/unique_ptr、类句柄/dispose、继承/`TSOverride`/`super`/纯虚、委托/事件、`TSAsync`、跨线程多播、`TSThreadSafe` 单播与 `TSOverride`。Node 与 QuickJS 后端执行同一套件。
- Fixture 增加 `waitTransformThread`、`waitTaskThread` 与 `WaitAsync`；启动工作线程前清零结果原子量。`Consumer.mts` 覆盖新声明的 NodeNext 检查。

验证结果：

- C#：`dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo --artifacts-path build/codegen-tests` 通过 44 项。
- Node 后端：Debug/Release/ASan+UBSan 各 23 项 CTest 通过；warnings 构建 23 项通过且 0 条 `warning:`；`Scripts/ci.sh`（Node）Debug/Release 各 23 项通过。
- QuickJS 后端：Debug/Release/ASan+UBSan 各 24 项 CTest 通过；`Scripts/ci.sh`（QuickJS）Debug/Release 各 24 项通过；`build/quickjs-only`（无 Node 头文件）16 项通过；`FetchContent` 获取路径构建并运行 QuickJS 测试通过。
- 后端无关检查：`Source/Runtime/Interop/Registry.h` 与 8 个生成的 `*.ts.generated.cpp` 均未出现 `node_api` 或 `quickjs` 头文件引用。
- warnings 构建（Debug/Release/ASan/QuickJS）均为 0 条 `warning:`。

偏差与边界：

- QuickJS 共享验收通过 C 模块命名空间注入，未直接加载生成的 `.mjs`；生成的 ESM 入口使用 Node 的 `createRequire`/`.node` 加载方式，QuickJS 宿主通过 `Host::MountModule` 直接导入 C 模块。共享的是验收套件与绑定语义，不是 Node ESM 包装文件。
- shim 的事件队列是进程级单队列，按单宿主/进程使用设计；多个宿主同时驱动会互相处理事件。宿主销毁前必须让仍持有原生回调的外部线程停止进入脚本。
- `Host::Pump` 只处理当前已就绪事件，不等待未来工作线程事件；宿主必须循环调用或接入自身事件循环。`Host` 销毁时会把未完成异步工作以 `napi_cancelled` 走完 `Complete`，因此未完成的 Promise 会被拒绝，而不是永久悬挂。
- QuickJS 的 N-API 不是 Node 完整实现；共享验收覆盖当前导出面，不承诺 Buffer、Worker、Node 模块加载等 Node 特有 API。
- 共享套件的 `withTimeout` 会留下一个 `WaitAsync` 超时工作；正常测试结束前它可能仍在线程中，`Host` 销毁会取消并 join。测试因此增加约 2 秒的等待。
- Stage 4 未改动生成器语义，因此 C# 单测仍为 44 项；新增的 Fixture 等待函数和共享套件通过生成产物与运行时测试覆盖。
