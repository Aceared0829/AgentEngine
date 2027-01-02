# AgentEngine 设计

## 项目定位

AgentEngine 是一个跨平台的 C++23 通用内核库。Agent 应用、游戏引擎、编辑器、命令行工具和其他 C++ 项目都可以嵌入它，并按需使用反射、跨语言调用和 CLI 导出能力。宿主项目负责定义自己的业务类型、操作和运行方式。

内核大量使用 C++ 标准库。集合、字符串、视图和智能指针等基础能力直接使用 STL。项目自行实现声明式反射、元数据生成、运行时查询和调用适配。

## 内核目录与模块边界

C++ 运行时、示例和测试放在 `Source/`，C# 工具和生成模块统一放在仓库根目录的 `Programs/`。

```text
AgentEngine/
├── Programs/
│   ├── AgentHeaderTool/         # C# 工具入口和工程文件
│   ├── ReflectionCodeGen/       # 生成器：Diagnostics/Frontend/Model/Validation/Emission/Pipeline
│   └── ReflectionCodeGen.Tests/ # 生成器纯 C# 单元测试
└── Source/
    ├── Runtime/
    │   ├── Core/
    │   │   ├── Async/          # 取消令牌与线程池
    │   │   ├── Logging/        # 多 Sink 日志
    │   │   ├── Memory/         # 强类型二进制缓冲区
    │   │   ├── Serialization/  # 零依赖 JSON DOM
    │   │   └── Version/        # 版本查询
    │   ├── Reflection/
    │   ├── CLI/
    │   └── Interop/
    │       ├── NAPI/            # N-API 内部实现模块
    │       └── QuickJS/         # QuickJS-NG 后端与内嵌宿主
    ├── Programs/AgentCLI/       # C++ 示例宿主
    └── Tests/
```

`Runtime/` 面向宿主应用。`Core` 收纳运行时模块确实需要共享的基础设施，继续使用 C++23 标准库。`Reflection` 提供元数据与调用能力，`CLI` 和 `Interop` 分别在其上接入命令行和其他语言，两者可以按宿主需要独立使用。

`Core/Version/` 集中管理 AgentEngine 内核的版本查询。根 `CMakeLists.txt` 中的项目版本是唯一来源，采用 `major.minor.patch` 三段数字格式。`GetVersion()` 返回版本文本，`GetVersionInfo()` 返回可按主版本、次版本、修订版本顺序比较的数值结构。

`Core/Async/` 提供线程安全且值语义的取消令牌 `FCancellationToken`/`FCancellationSource` 与支持 move-only 任务、安全排空/join 的 `FThreadPool`；`Core/Logging/` 提供线程安全多 Sink 日志器；`Core/Memory/` 提供强类型 `FByteBuffer`/`FByteSpan`；`Core/Serialization/` 提供零依赖 RFC 8259 `FJsonValue` 和严格 RFC 4648 Base64。`Reflection/Json.h` 在此之上提供反射驱动的 `ToJson` / `FromJson` / JSON Schema。这些原语只依赖 C++23 与 STL，不接触具体 JS 引擎或 UI 库，详细契约见 [Core 基础原语](SystemDesign/Core.md) 与 [Reflection 层设计](SystemDesign/Reflection.md)。

`Protocol` 与 `IPC` 是按需链接的静态库。`AgentEngine::Protocol` 依赖 `AgentEngine::CLI`，提供 JSON-RPC 2.0、NDJSON / `Content-Length` 帧、命令 RPC 和 MCP Server，不包含操作系统 socket 类型。`AgentEngine::IPC` 依赖 Protocol，用 POSIX Unix Domain Socket 实现本地服务端、客户端和远程 CLI 转发；公开头不泄露 socket 类型。Windows 构建保留平台无关的本地 CLI 命令和可执行入口，IPC 提供 stub；可执行入口将 POSIX 信号、stdin 监视和本地服务端实现隔离在非 Windows 分支，`--serve` 在 Windows 明确报告不支持，依赖 POSIX socket 的 IPC 传输与多进程测试也只在 POSIX 平台注册。

`Programs/ReflectionCodeGen` 和 `Programs/AgentHeaderTool` 属于构建环节。生成器按 `Diagnostics`（统一诊断和 `AHT1xxx`/`AHT2xxx`/`AHT3xxx` 稳定码）、`Frontend`（注释/宏解析与 libclang 扫描）、`Model`（只读 IR，含 Delegate/Async 节点）、`Validation`（不依赖 libclang 的纯内存校验）和 `Emission`（各类产物发射）分层；`GenerationPipeline` 按入口头并行扫描并按输入序归并，保证输出确定。`AgentHeaderTool` 支持 `--timing` 输出阶段耗时。生成工具读取宿主声明，产物随宿主编译并接入运行时。发布的宿主程序只需携带运行时及所需的生成产物。`Runtime/` 无需依赖源码扫描工具或独立程序。`Source/Programs/AgentCLI` 提供可选的独立命令入口，宿主也可以把 CLI 接到自己的程序里。

`Source/Runtime/CMakeLists.txt` 统一构建 `AgentEngine::AgentEngine` 静态库，模块源码放在各自目录中；N-API 的内部实现位于 `Runtime/Interop/NAPI/`，按通用转换、`EnvTypeHub`、Runtime 类型快照和借用作用域拆分，QuickJS-NG 的宿主实现位于 `Runtime/Interop/QuickJS/`，按公开宿主入口、模块加载、定时器和 console 拆分，公共头仍位于 `Runtime/Interop/`。`HostInternal.h` 只供 QuickJS 实现内部使用，不进入公共转发头。`CMake/Reflection.cmake` 管理构建时的代码生成。`Programs/AgentHeaderTool/` 提供 C# 工具入口，扫描和生成逻辑位于 `Programs/ReflectionCodeGen/`；TS 扫描、校验与适配发射的大型 partial 类型按签名、声明、描述符、委托和代理职责分文件。CLI 示例命令集中在 `Source/Programs/AgentCLI/Commands/`，测试位于 `Source/Tests/`。

## 声明式反射与 CLI 导出

构建期扫描、宏选项与多行注释的关联，以及 CLI 查询表和生成代码的当前实现见 [Reflection 层设计](SystemDesign/Reflection.md)。

主要声明标记为 `AGENT_ENUM`、`AGENT_STRUCT`、`AGENT_CLASS`、`AGENT_PROPERTY` 和 `AGENT_FUNCTION`，分别对应枚举、结构体、类、变量或字段、函数或方法。[基础反射宏](SystemDesign/Reflection.md#基础反射宏) 中列出了放置位置和生成的信息。

反射系统参考 Unreal Engine 的开发方式。开发者在 C++ 声明附近使用标记表达反射和导出意图。构建过程收集声明与元数据，生成可随程序编译链接的注册信息。运行时可按名称查询元数据，并通过相应的适配入口调用已导出的功能。

以资源导入为例，开发者可以在函数旁声明 CLI 分类、命令名、接收者和默认值。当前写法如下。

```cpp
/**
 * 将资源导入到目标位置。
 * 目标位置使用宿主应用所定义的路径格式。
 *
 * @param Asset 要导入的资源。
 * @param To 导入的目标位置。
 */
AGENT_FUNCTION(CLIImport, CLICategory="asset", CLIName="import",
               CLIDefault(To="Project Assets/Imported"))
void ImportAssetTo(AAsset* Asset, const std::string& To);
```

在这个例子中，C++ 函数仍名为 `ImportAssetTo`，CLI 以分类 `asset` 和命令名 `import` 公开它。`@param` 之前的多行正文作为函数和命令说明进入查询表，供 Agent 查阅；`@param` 段落及其续行仅保留在源码注释中。参数名和类型从 C++ 签名取得，命令行使用 `<category> <name>` 加 `--<形参 kebab-case>` 命名选项。`CLIDefault` 只定义 CLI 默认值，与 C++ 原生默认实参独立；省略 `--to` 时使用示例中的默认路径。

同一份已标记的函数元数据可供反射查询和 CLI 帮助使用。CLI 与 TypeScript 导出分别声明，让宿主选择每项能力的公开范围。TypeScript 绑定阶段一、二、三与 D1～D3 已实现。

## 构建期生成与运行时查询

1. **扫描源码。** 在宿主项目的构建流程中扫描纳入反射处理的 C++ 文件，收集标记、函数签名和关联注释。
2. **生成注册信息。** 为参与反射的声明生成元数据，为标记导出到 CLI 的函数生成命令条目及调用适配代码。生成产物随宿主编译链接。
3. **查询命令。** 宿主在运行时提供 CLI 查询入口。条目包含命令分类、命令名、对应的 C++ 函数、参数签名和函数兼命令说明。
4. **分派调用。** 当用户或 Agent 执行命令时，CLI 按命令标识查表，将输入转换为对应的参数，再通过适配入口调用宿主函数。

生成头文件和构建依赖见 [Reflection 构建与代码生成](SystemDesign/ReflectionBuild.md)。查询表的字段、注册方式和 Agent 接口见 [Reflection CLI 导出设计](SystemDesign/ReflectionCLI.md)。命令列举、帮助和调用使用当前宿主发布的同一份查询表。

## Agent 如何使用 CLI

宿主开发者为自己的软件编写配套 Skill，指导 Agent 在什么场景使用软件、怎样列举命令和查看帮助，以及如何组合多个命令完成任务。运行时 CLI 查询表提供当前构建实际公开的命令、参数和说明。Skill 提供领域知识、工作流和示例，两者一起帮助 Agent 找到正确的命令并调用宿主功能。

一种典型流程是 Agent 按 Skill 的指引查询 `asset` 分类，找到 `import`，读取命令说明和参数要求，随后通过宿主的 CLI 入口发起导入。示例 `AgentCLI` 可以在本进程执行，也可以 `--serve` 后由另一个进程 `--connect` 转发；`--mcp` 把同一份命令表暴露为 MCP 工具。连接失败、超时和多活实例歧义返回退出码 1，不猜测目标进程。

## 跨语言交互规划与当前范围

TypeScript 绑定的阶段一、二、三与 D1/D2/D3 已实现。阶段一覆盖 C++ 函数、public 构造、类实例与静态成员、枚举、结构体，以及标量、字符串和类句柄；阶段二增加容器、`std::optional` 和返回 `std::unique_ptr` 的所有权转移；阶段三支持 `TSSubclassable` 类、`TSOverride` 虚函数回派、`super` 基类调用、纯虚检查和 JS 异常映射；D1 增加委托/事件，D2 增加 `TSAsync`、`ScriptDispatcher` 和 `TSThreadSafe`，并把 `FCancellationToken` 贯通为可选的 `CancellationInput`；D3 增加可选的 QuickJS-NG 内嵌后端和双后端共享验收。TypeScript 可以调用已导出的函数与方法、访问公开的变量与字段、使用枚举和结构体。生成 TypeScript 类型声明与生成可执行绑定是两个产物，详见 [Reflection 层设计中的 TypeScript 导出](SystemDesign/ReflectionTypeScript.md)。

默认宿主是 Node.js 原生扩展（N-API），与宿主 C++ 代码处于同一进程；产物包括 `.d.ts`、`.d.mts`、C++ 适配源码（编译为 `.node` 扩展）和轻量 ESM 入口。D3 另提供可选的 QuickJS-NG 内嵌后端：同一份 C++ 适配代码通过 QuickJS 的 N-API 兼容层和缺失异步/TSFN shim 运行在进程内，由宿主 `Host` 驱动事件循环。Stage 6 将 shim 事件循环按 `napi_env` 隔离，异步工作交由 `Core::FThreadPool` 执行，并补齐 `HostOptions`、VFS/沙箱模块加载、`console`、单调时钟定时器与 `Reset()` 热重载。导出沿用现有基础宏上的标签：`TSExport`、`TSReadOnly`、`TSReadWrite`、`TSName`、`TSSubclassable`、`TSOverride`。具体用法见[五个宏的用法示例](SystemDesign/ReflectionTypeScript.md#五个宏的用法示例)。

TypeScript 与 CLI 共享反射元数据，并各自转换输入和输出。以 `AAsset*` 为例，CLI 接收宿主可解析的资源 ID 或路径；TypeScript 绑定使用进程内的对象包装，所有权随创建方。对象所有权、错误传递、同步/异步调用、继承契约和后端边界已在设计文档中定稿。

当前仍待后续讨论的事项：

- 浏览器/WASM、Node 特有 API（Buffer、Worker 等）和其他 JavaScript 宿主的完整兼容面。

Stage 1（选项 E）已实现生成器流水线、统一诊断、C# 单测、并发扫描/`--timing`、警告门槛和 N-API 热路径优化；D1 委托/事件已实现 C++ `TDelegate`/`TMulticastDelegate`、`AGENT_DELEGATE`、TS `Delegate`/`MulticastDelegate`/`EventDelegate` 与 N-API 生命周期。D2 已实现 `ScriptDispatcher`、`TSAsync` Promise、跨线程多播委托与 `TSThreadSafe` 同步回派；D3 已拆分后端无关 `Interop` 核心/Node N-API/QuickJS 三目标，提供 QuickJS-NG 内嵌宿主、异步/TSFN shim 和双后端共享验收。Stage 5 补齐仓库卫生、CI 的固定 QuickJS 源码缓存与 Debug/Release/ASan 双后端覆盖，并加入上述 Core 基础原语及原生单测；Stage 6 完成 QuickJS 后端的按 env 事件循环、线程池异步、HostOptions、VFS/沙箱加载、console/定时器和热重载；Stage 7 增加 `Uint8Array` 二进制缓冲区、`std::variant` 联合类型与运行时类别诊断、`AGENT_INTERFACE` 纯虚抽象契约和单头增量扫描缓存；Stage 8 增加 `<Module>.reflection-meta.json` 跨模块元数据、`--import-meta`/`--ts-import` 与 CMake `DEPENDS`/`TS_IMPORT_MAP`，并在 N-API 层以 `EnvTypeHub` 支持统一 `Registry` 聚合与同环境多模块独立挂载两种运行时装配模式。
