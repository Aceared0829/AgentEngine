# Reflection 构建与代码生成

[返回 Reflection 设计索引](Reflection.md)

## 生成头文件的位置与包含方式

### 输出目录与命名

每个使用 `AGENT_GENERATED_BODY()` 的源码头文件对应一个 `<文件名>.generated.h`。同一头文件中的多个反射类型共用一个生成头文件。文件保留相对于所属模块源码根目录的子路径，目标名作为包含路径的首段。这样两个子目录中的同名头文件可以分别生成。

例如，`AssetTools` 模块的源码文件是 `Source/AssetTools/Assets/NativeTextureImportTask.h`，生成目录如下。

```text
<binary-dir>/Generated/Reflection/<target>/<config>/
├── include/
│   └── AssetTools/
│       └── Assets/
│           └── NativeTextureImportTask.generated.h
└── src/
    └── AssetTools.reflection.generated.cpp
```

`<binary-dir>` 是当前 CMake 构建目录，`<target>` 和 `<config>` 区分拥有这些源码的构建目标与配置，例如 `Debug` 和 `Release`。CMake 将该目标对应的 `include/` 加入头文件搜索路径，源码里的包含语句因此无需写构建目录或配置名。跨目标共享的源码头文件由它的所属模块生成一次，消费方继承对应配置的搜索路径和生成依赖。生成头文件与注册源码均由构建产出，不提交到源码仓库。

### 源码头文件的写法

在手写头文件里，先包含依赖和反射宏声明，再把自己的 `.generated.h` 作为**最后一个 `#include`**，随后才写类型声明。 [Epic Games · Manage Item and Data](https://dev.epicgames.com/documentation/en-us/unreal-engine/coder-05-manage-item-and-data-in-unreal-engine)

```cpp
// Source/AssetTools/Assets/NativeTextureImportTask.h
#pragma once

#include <AgentEngine/Reflection/Annotations.h>
#include "AssetImportTask.h"
#include "AssetTools/Assets/NativeTextureImportTask.generated.h"

AGENT_CLASS()
class NativeTextureImportTask : public AssetImportTask
{
    AGENT_GENERATED_BODY()

public:
    bool Run(const ImportOptions& Options) override;
};
```

其他头文件、普通 `.cpp` 和生成的注册 `.cpp` 都包含手写头文件，由它间接引入生成头文件。生成头提供各类体插入点所需的宏片段，例如 `using Super = AssetImportTask;` 和 `TypeAccess` 友元声明，并带有包含保护。它无需回头包含手写头文件。反射与 CLI 注册表、调用适配函数的定义集中放在生成的 `.cpp`，使重复包含头文件时无需产生重复定义。仅标记自由函数或枚举且不需要插入类体的头文件，可以由生成注册单元直接包含，无需对应的 `.generated.h`。

### 插入点与诊断

生成器把每处 `AGENT_GENERATED_BODY()` 与同一头文件中对应的类型绑定，以头文件标识和宏行号区分插入点。缺少生成头的 `#include`、生成头不是最后一个包含、缺少或重复插入点、输出路径冲突和无法解析的声明都会报告源码位置。诊断统一输出为 `file:line:col: severity [AHTxxxx]: message`（无文件位置的工具参数错误使用 `AgentHeaderTool: ...`），码段 `AHT1xxx` 归解析/前端、`AHT2xxx` 归反射/CLI、`AHT3xxx` 归 TypeScript；一次扫描收集全部独立错误，任一 Error 都会阻止发布产物。具体生成顺序见下文。

## 生成器流水线

`Programs/ReflectionCodeGen` 按所有权拆分：

- `Diagnostics/`：`DiagnosticBag`、严重级别、稳定码和源码位置；扫描、校验、发射只记录诊断，不直接写 `Console`。
- `Frontend/`：`DocCommentParser`、`MacroAttributeParser` 与 `CppHeaderScanner`（libclang 声明、类型事实和源码位置）；TS 扫描按 `TypeScript.cs` 主入口/声明分发、`TypeScript.Types.cs` 签名与类型解析、`TypeScript.Traits.cs` libclang 语义查询拆分；`AGENT_DELEGATE` 标记后的 `using` 别名会解析 `TDelegate`/`TMulticastDelegate` 的函数类型并写入委托 IR；不承担 TS/CLI 业务校验。
- `Model/`：反射、CLI、TS 的只读 IR，`FModule` 根模型，`TypeScriptModuleResolver` 纯变换，以及 Delegate/Async 节点。
- `Validation/`：不依赖 libclang 的 `ReflectionValidator`、`CliValidator`、`TypeScriptValidator`，遍历全部节点并收集错误；`TypeScriptValidator` 按基础校验、递归类型校验和声明校验分文件。
- `Emission/`：`CppBodyEmitter`、`CppReflectionEmitter`、`CliEmitter`、`TsDeclarationEmitter`、`TsBootstrapEmitter`、`TsAdapterEmitter`；只读模型，不修改输入。`TsAdapterEmitter` 按入口/共享辅助、描述符、委托回调和类型/代理注册分文件。委托别名会生成 `DelegateDescriptor`、`DelegateOps_*` 适配和 TS `export type`；四个委托运行时类声明始终生成。
- 委托运行时：`Source/Runtime/Reflection/Delegate.h` 提供 `FDelegateHandle`/`TDelegate`/`TMulticastDelegate`，`Delegate.cpp` 提供全局错误处理器；`Interop/Registry.h` 用 `DelegateCallback`/`DelegateDescriptor`/`NativeDelegate` 类型擦除，N-API 适配位于 `Source/Runtime/Interop/NAPI/Delegate.cpp`。
- 调度与异步：`Interop/Registry.h` 定义 `ScriptDispatcher`/`AsyncFunction`，N-API 实现位于 `NAPI/ScriptDispatcher.cpp`（TSFN）和 `NAPI/Async.cpp`（`napi_async_work`）；`TSAsync` 生成 `Promise` 声明和 `AddAsyncFunction`/`Method.Async`，`TSThreadSafe` 写入委托与方法描述符。
- `Pipeline/`：`GenerationPipeline` 并行扫描入口头（每个请求独立 `CXIndex`/翻译单元），按输入下标归并命令、类型、TS 模型、依赖和诊断，再校验和发射；归并顺序固定，因此输出不依赖调度。

`AgentHeaderTool` 的 `--timing` 把扫描、归并、校验、发射、发布和总耗时写到 stderr，并可按输入顺序输出每个入口头的扫描耗时；不写 stdout，也不改变生成产物。`--cache-dir <Path>` 启用单头增量扫描缓存：v3 缓存条目按入口头、编译器参数、工具指纹、外部 metadata/TS 导入映射、Overlay 虚拟头内容指纹、入口头内容哈希、传递依赖内容哈希以及 `__has_include`/`__has_include_next` 的候选路径校验；缺失候选头出现或内容变化都会失效。`--body` 目标由 Overlay 提供虚拟内容，磁盘上的旧 `.generated.h` 不参与依赖/探测哈希。缓存模型使用具名 record（`FReflectedProperty`/`FEnumValue`/`FSTSPureVirtual`）保证 System.Text.Json 往返不丢字段；scan-only stdout 通过专用 `CommandJson` 投影裁剪内部发射字段，模型本身不再使用 `[JsonIgnore]`。诊断失败的结果不写入缓存，缓存只影响扫描耗时，不改变生成产物的逐字节确定性。每个反射目标同时生成确定性的 `<Module>.reflection-meta.json`；下游使用 `--import-meta <Path>` 与 `--ts-import <Module>=<Specifier>` 把上游类型/委托识别为外部引用并生成模块命名空间别名导入，不重复生成上游定义。`Programs/ReflectionCodeGen.Tests` 使用 MSTest 覆盖宏解析、注释提取、诊断码、多错误收集、语义校验、发射、流水线归并和缓存失效，不加载 libclang。`Scripts/ci.sh` 与 `debug`/`release`/`asan` 预设默认开启 `AGENT_ENABLE_WARNINGS=ON`。

## 构建扫描与生成

1. **明确扫描边界。** 宿主按 CMake 目标声明参与反射的头文件，生成工具接收这份清单及对应编译配置。开发者维护扫描范围，具体声明由标记自动入表。当前只处理入口头主文件中的声明；入口头包含的依赖用于解析和记录增量依赖，不会顺带注册范围之外的声明。平台宏、包含目录和条件编译分支与实际构建目标一致。
2. **关联预处理信息与 C++ 声明。** 扫描时使用 libclang 的 C API 解析入口头，结合详细预处理记录识别有效分支中的宏调用，从源码读取宏参数和附近的文档注释，再按宏类型绑定 AST 声明。函数收集限定名、返回类型、形参名和类型；变量和类型收集各自的声明信息。宏和声明种类应匹配，并保留源码位置供诊断。
3. **生成模块数据。** 从同一份校验后的描述数据生成反射注册信息，并按显式导出选项生成 CLI 条目；启用 `TS` 时同时生成 `.d.ts`、ESM 入口和 TS 适配源码。每个参与扫描的目标生成一个注册单元。生成的 C++ 文件和配套生成头放到当前配置的构建目录并加入目标源文件。
4. **接入构建和链接。** 扫描工具、声明清单、参与扫描的源码及相关配置发生变化时重新生成。修改入表的函数说明需要更新帮助信息，删除声明则要移除旧条目。生成结果按稳定顺序输出，内容相同可以跳过写入。宿主初始化时显式调用生成的注册入口，让链接器保留静态库中的注册代码，也让注册时机可预测。

### 解析器选型与当前实现

当前实现采用 **Clang libclang 的 C API**，通过 `CXIndex`、`CXTranslationUnit`、预处理记录和 AST 游标收集声明。选择它的原因是能够直接获得编译器理解的 C++ 类型、作用域、重载和条件编译分支，同时复用目标已有的包含目录、编译选项和定义。工具通过 ClangSharp.Interop 调用 libclang，不依赖独立的 compile database。 [Clang · Clang C API](https://clang.llvm.org/docs/IntroductionToTheClangAPI.html)

扫描使用 `-std=c++23`、目标编译选项、包含目录、编译定义、目标架构和 sysroot 参数。CMake 将当前目标的设置传给工具，因此按 Debug 或 Release 配置构建时会解析对应的活动分支。工具只解析入口头和所需依赖，不先编出目标库。 [Clang · JSON Compilation Database](https://clang.llvm.org/docs/JSONCompilationDatabase.html) 是其他接入方式可选的替代方案，当前 CMake 函数没有 compile database 参数。

## AgentHeaderTool 接入 CMake

### 宿主声明扫描范围

当前以 CMake 3.21 和 Ninja 预设作为验收环境。宿主先声明自己的库或可执行目标，再给它开启反射。

```cmake
agent_enable_reflection(AssetTools
    BODY_HEADERS Assets/NativeTextureImportTask.h
    HEADERS Assets/AssetImportTask.h Assets/ImportCommands.h
)
```

模块名取 CMake 目标名 `AssetTools`，源码根取调用函数时的 `CMAKE_CURRENT_SOURCE_DIR`，不需要额外参数。`BODY_HEADERS` 列出需要配套生成头的文件，`HEADERS` 列出只需扫描的其他入口头。两组共同定义可注册声明的来源。头文件从只扫描改为需要类体生成时，把它移到 `BODY_HEADERS`。CMake 在生成构建图时就能知道每个输出文件的名字，具体导出哪些命令仍由声明上的标记决定。两个目标共享同一头文件时，指定其中一个为拥有者，其他目标消费它的生成产物。

### 配置阶段交付给工具的信息

CMake 在生成阶段解析配置相关路径，通过 `add_custom_command` 的参数把当前配置的输入清单交给工具。每个反射目标使用 `<binary-dir>/Generated/Reflection/<target>/<config>/` 作为输出根，Debug 和 Release 因此拥有独立清单与产物。根选项 `AGENT_ENABLE_REFLECTION_CACHE` 默认 `ON`。开启时 CMake 追加 `--cache-dir <root>/cache`，目录按目标和配置隔离；关闭时不传该参数，也不会创建 cache 目录。缓存写入使用同目录临时文件、刷盘和原子改名，失败只放弃缓存，不改变生成结果。

工具接收源码根、模块名、输出路径、`--header` 和 `--body` 清单，以及目标编译上下文：工作目录所对应的包含目录及搜索顺序、`COMPILE_OPTIONS`、`COMPILE_DEFINITIONS`、目标架构和 sysroot。CMake 使用 `COMMAND_EXPAND_LISTS` 与 `VERBATIM` 保留参数边界。当前不读取逐文件私有编译参数；如果不同源文件必须依赖各自私有参数才能得到不同声明，应先把共同设置提升到目标级。

### 构建依赖与输出

构建图以反射生成作为独立步骤。工具运行在**构建机**上，扫描时使用**目标程序**的编译配置。原生构建可先编译 `AgentHeaderTool` 目标。交叉编译时使用构建机上已构建的 host 工具或独立的 host 工具构建配置。工具本身依赖扫描与生成所需的库，无需链接正在等待生成结果的宿主目标。

```text
构建机上的 AgentHeaderTool ─┐
扫描清单、源码和头文件依赖 ─┼─> AssetToolsReflection
上游目标的生成头文件 ───────┘             │
                                          ├─> *.generated.h
                                          └─> AssetTools.reflection.generated.cpp
                                                       │
                                       AssetTools 与直接包含其头文件的目标
```

实现使用一条 `add_custom_command(OUTPUT …)` 做一次目标级生成。 [CMake 3.21 · add_custom_command](https://cmake.org/cmake/help/v3.21/command/add_custom_command.html) · [CMake 3.21 · add_dependencies](https://cmake.org/cmake/help/v3.21/command/add_dependencies.html)

| CMake 接线 | 当前约定 |
| --- | --- |
| `OUTPUT` | 本次生成成功的时间戳文件。工具完成校验并发布产物后才更新时间戳 |
| `BYPRODUCTS` | 由 `BODY_HEADERS` 推导出的全部 `.generated.h`、目标的注册 `.generated.cpp`，以及启用 `TS` 时的 `.d.ts`、`.d.mts`、`.mjs` 和 TS 适配源码。即使当前配置没有启用任何导出，也生成约定的头和空注册单元 |
| `COMMAND` | 可选启动器加构建机工具，传入口头、生成头映射、源码根、模块名、输出目录和编译参数 |
| `DEPENDS` 和 `DEPFILE` | 显式依赖工具、入口头和生成前必须存在的上游产物。工具把实际读取的间接头文件写入 depfile，供下一次增量构建使用 |
| 生成目标与编译目标 | `<target>Reflection` 依赖生成步骤；将注册 `.generated.cpp` 和生成头加入 `<target>` 的源文件，同时建立从 `<target>` 到生成目标的顺序依赖 |
| 跨目标消费 | 消费方继承生成头的搜索路径。对编译阶段可能包含这些头的目标显式传递生成依赖，确保 Ninja 并行构建时头文件先到位 |

生成器逐文件比较内容，内容相同则保留原时间戳；内容变化时先写同目录临时文件，再原子替换。工具写出真实生成头、注册源码和 depfile，并维护本目标生成头清单，清理已经移出 `BODY_HEADERS` 的旧头。扫描或生成失败会让构建失败，不更新时间戳，历史输出不能充当本轮成功结果。

## 首次构建怎样扫描缺失的生成头

首次构建中，手写头包含的本目标 `.generated.h` 尚未存在。扫描器需要看见原始宏调用和声明关系，编译器则需要完整生成头。实现使用 **扫描进程内的虚拟文件覆盖层**把两个阶段分开。libclang 的 `CXUnsavedFile` 为清单中每个本目标生成头提供相同路径的虚拟内容，并启用跳过函数体的前端选项。 [Clang · Clang C API](https://clang.llvm.org/docs/IntroductionToTheClangAPI.html)

1. **从清单预先建立映射。** 启动解析前，根据 `BODY_HEADERS` 推导该目标当前配置内每个生成头的绝对路径。覆盖层提供最小的虚拟内容，将 `AGENT_GENERATED_BODY()` 展开为空。这一步无需先打开手写头提取类型信息，也无需往磁盘写空头文件。
2. **用同一模式处理干净构建和增量构建。** 扫描当前目标时总是使用这个映射，即使磁盘上已有上一轮真实生成头。这样先前的 `Super`、`TypeAccess` 友元和行号宏不会影响扫描结果。仅覆盖清单中已知的本目标生成头；上游真实生成头通过构建依赖先准备好，其他缺失的头文件照常报错。
3. **按声明扫描。** 对每个入口头，以目标编译上下文加载它。预处理事件记录有效分支中的宏名、原始参数和源码位置，AST 提供类、基类、字段和函数签名。多行注释从手写源码按位置读取。扫描阶段跳过函数体，普通编译随后检查完整实现。
4. **处理签名对生成声明的引用。** 当前要求被扫描的声明、默认实参和类内初始化表达式在缺少本类生成声明时仍可解析。例如，头文件写 `bool Run(const ImportOptions& Options) override;`，在 `.cpp` 实现里使用 `Super::Run(Options)`。如果签名或其他无法跳过的位置使用 `Super`，需要先从手写基类声明推导最小别名再扫描，或引入预扫描；当前实现不为该场景生成额外别名。
5. **生成真实文件，再交给编译器。** 校验完成后写出真正的 `.generated.h`、注册源码和 depfile。depfile 记录实际源码及真实的上游依赖，排除本目标的虚拟占位与自身输出，避免形成循环。随后关闭虚拟覆盖层，CMake 按依赖用正常目标编译环境编译源文件。

## TypeScript 模块构建

`agent_enable_reflection` 增加 `TS` 开关。开启后复用同一次扫描，在 `<root>/ts/` 下额外发布 `<target>.d.ts`、`<target>.d.mts`、`<target>.mjs` 和 `<target>.ts.generated.cpp`。TS 适配源码属于目标静态库，并提供 `Register<target>TS(AgentEngine::Interop::Registry&)`；未开启 `TS` 时不生成 TS 产物，开启但无导出时发布稳定的空模块产物，防止旧适配源码残留。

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

宿主 addon 在 `NAPI_MODULE` 初始化中调用生成的注册入口，再调用 `AgentEngine::Interop::Export`。`agent_add_typescript_module` 把静态宿主库及其传递静态依赖设置为 PIC；提供 `EXPORT_DIR` 与 `GENERATED_DIR` 时，把 `.node`、`.mjs`、`.d.ts` 和 `.d.mts` 收拢到 ESM 入口可加载的目录。Node 头文件通过 `AGENT_NODE_INCLUDE_DIR` 指定。

Interop 运行时拆成三个目标：`AgentEngine::Interop` 只含后端无关注册表/描述符，生成的 `*.ts.generated.cpp` 只链接它；`AgentEngine::InteropNAPI` 是 Node N-API 适配，`agent_add_typescript_module` 链接此目标；`AgentEngine::InteropQuickJS` 复用同一批 N-API 适配源文件，但使用 QuickJS-NG 的 `node_api.h`、兼容 shim 和内嵌宿主。`Registry.h` 与生成适配代码不包含 Node 或 QuickJS 头文件。

Node TS 验收需要 `node` 和 Node 头文件。未提供头文件时 Node CTest 明确跳过 TS 测试，不能把跳过视为通过；QuickJS 后端可独立构建，见下一节：

```sh
cmake --preset debug -DAGENT_NODE_INCLUDE_DIR=/path/to/node/include/node
cmake --build --preset debug
ctest --preset debug -R '^AgentEngine\.TypeScript' --output-on-failure
```

`Scripts/ci.sh` 检测到 `AGENT_NODE_INCLUDE_DIR` 时会要求 `node` 并把该路径传入 Debug/Release 配置。

声明消费验收可选：把 TypeScript 编译器的 `lib/tsc.js` 入口传给 `AGENT_TSC_EXECUTABLE`，CTest 会以 NodeNext 模式编译 [Consumer.mts](../../Source/Tests/TypeScript/Consumer.mts)，验证 `.d.mts`、只读视图、`Symbol.dispose` 和跨命名空间类型引用。

```sh
cmake --preset debug \
  -DAGENT_NODE_INCLUDE_DIR=/path/to/node/include/node \
  -DAGENT_TSC_EXECUTABLE=/path/to/typescript/lib/tsc.js
ctest --preset debug -R '^AgentEngine\.TypeScript' --output-on-failure
```

## QuickJS-NG 后端

`AGENT_ENABLE_QUICKJS`（默认 OFF）启用可选的 QuickJS-NG 后端。`AGENT_QUICKJS_SOURCE_DIR` 可指向本地源码目录；未设置时 CMake `FetchContent` 从 `https://github.com/quickjs-ng/quickjs.git` 获取固定提交 `56499f410f593162fe2b64c782ca684fe0a3617d`。QuickJS 只构建 `qjs` 静态库并启用 `QJS_ENABLE_NAPI`，关闭安装、libc、示例和 CLI；第三方目标加 `-w`，仓库自身仍受 `AGENT_ENABLE_WARNINGS` 门槛约束。

`AgentEngine::InteropQuickJS` 复用 `Interop/NAPI` 适配源码，包含 QuickJS 的 `node_api.h`。`Interop/NAPI` 按 `Common.cpp` 通用 N-API 封装、`EnvTypeHub.cpp` 类型中心、`TypeHubRuntime.cpp` Runtime 类型快照与环境生命周期、`BorrowScope.cpp` finalizer/借用守卫与调用准备拆分。由于 QuickJS-NG 的 N-API 没有线程安全函数与异步工作接口，`Source/Runtime/Interop/QuickJS/Shim.h/.cpp` 补齐 `napi_threadsafe_function` 和 `napi_async_work`。每个 `napi_env` 通过 instance data 绑定独立的 `EnvEventLoop`，不再使用进程级全局队列/锁；`AttachEnvThreadPool` 可注入宿主 `Core::FThreadPool`，`PumpEnv` 驱动该 env 的 TSFN 调用与异步完成回调，`ShutdownEnv` 取消剩余事件、等待异步任务结束、以 `napi_cancelled` 完成未完成工作、调用 TSFN finalizer/清理钩子并释放事件循环。每次回调前后仍打开/关闭 N-API handle scope。

内嵌宿主 API 位于 `Source/Runtime/Interop/QuickJS/Host.h`，以 `<AgentEngine/Interop/QuickJS/Host.h>` 暴露。QuickJS 宿主实现按 `Host.cpp` 生命周期/全局访问、`HostModules.cpp` 模块与沙箱加载、`HostTimers.cpp` 定时器、`HostConsole.cpp` console 拆分；`HostInternal.h` 保存私有实现声明，不加入公共转发头：

```cpp
AgentEngine::Interop::QuickJS::HostOptions Options;
Options.ThreadPool = SharedPool;
Options.LogSink = [](const AgentEngine::FLogRecord& Record) { /* 宿主回调 */ };
AgentEngine::Interop::QuickJS::Host Host(Options);
Host.MountModule("AgentTsFixture", std::move(Registry));
Host.RegisterVirtualModule("app/util.mjs", "export const value = 42;");
Host.AddSearchRoot("/sandbox/modules");
Host.ExecuteModule(SuiteSource, "app/main.mjs");
while (!Host.ReadGlobalBool("__agentAcceptanceDone"))
    Host.Pump();
```

`HostOptions` 支持注入共享 `FThreadPool`、`FLogger`/`FLogSink`、自有 worker 数以及 QuickJS 内存/栈上限。`MountModule` 把导出对象注册为 C 模块和 `globalThis[name]`，同一 Host 可挂载多个模块；模块加载器优先解析已挂载原生模块，其次查找 `RegisterVirtualModule` 的内存 VFS，最后在 `AddSearchRoot` 的本地沙箱根目录中读取文件；`./`/`../` 按 POSIX 规则规范化并拒绝越界路径/符号链接。`ExecuteModule` 以 ESM 执行源码并调用一次 `Pump`；`Tick`/`Pump` 只处理当前已就绪的定时器、shim 事件和 QuickJS job，不等待未来到达的工作线程事件；`NextTimerDelay()` 报告下一个定时器到期毫秒数。`Reset()` 释放定时器回调、取消并等待异步工作、清理旧上下文并销毁旧 `JSRuntime`，再重建 `JSRuntime`/上下文并按原顺序重新挂载模块，因此旧会话遗留的 QuickJS job 不会在新会话执行。`LastError()` 保留 `error.stack`。`Host.h` 公开包含 `<quickjs.h>`，因此链接 `AgentEngine::InteropQuickJS` 的宿主会自动获得 QuickJS 头文件包含目录。

`console.{debug,log,info,warn,error}` 桥接到 `FLogger`/`FLogSink`；`setTimeout`/`clearTimeout`/`setInterval`/`clearInterval` 基于单调时钟，由 `Tick`/`Pump` 推进，宿主销毁或 `Reset` 时释放全部 JS 回调引用。同一进程中的多个 Host 拥有独立 Runtime、线程池与事件循环，可并发/交替 `Pump` 并独立销毁。

QuickJS 后端可独立于 Node 构建和测试；Node 头文件缺失时仍会构建 `AgentTsFixture` 和 `AgentEngine.InteropQuickJS`。共享验收套件 `Source/Tests/Interop/shared-acceptance.mjs` 不依赖 Node 模块或定时器，由 Node runner 与 QuickJS C++ 宿主测试分别执行：

```sh
cmake --preset debug \
  -DAGENT_ENABLE_QUICKJS=ON \
  -DAGENT_QUICKJS_SOURCE_DIR="$PWD/build/quickjs-src/quickjs"
cmake --build --preset debug
ctest --preset debug -R '^AgentEngine\.InteropQuickJS$' --output-on-failure
```

同时提供 Node 头文件与 `node` 时，QuickJS 构建也会运行原有 Node TypeScript 测试和 `AgentEngine.InteropSharedNode`。`Scripts/ci.sh` 检测到 `AGENT_QUICKJS_SOURCE_DIR` 或 `AGENT_ENABLE_QUICKJS=ON` 时把对应选项传入 Debug/Release 配置。

## 跨模块构建接线

`agent_enable_reflection(<Target> ... DEPENDS <UpstreamTarget>...)` 读取上游目标的 `AGENT_REFLECTION_META` 属性，把 `<Module>.reflection-meta.json` 作为生成输入与文件依赖传递给 `AgentHeaderTool`。启用 `TS` 时，若未提供 `TS_IMPORT_MAP <Module>=<Specifier>`，CMake 会根据下游与上游 `.mjs` 输出位置计算相对导入路径并生成 `--ts-import`；提供 `TS_IMPORT_MAP` 时按显式 specifier 覆盖。下游可用 `TS_EXPORT_DIR` 指定最终 TS 导出目录；上游 `agent_add_typescript_module(... EXPORT_DIR ...)` 会设置 `AGENT_REFLECTION_TS_EXPORT_MJS`，下游据此计算导出目录中的相对路径，否则回退到生成目录。使用导出目录自动路径时，上游 addon 需在下游 `agent_enable_reflection` 配置前声明；否则显式提供 `TS_IMPORT_MAP`。目标自身输出 `AGENT_REFLECTION_META`（以及 TS 时的 `AGENT_REFLECTION_TS_MJS`）供后续目标继续串联。跨模块的生成声明、双后端共享验收与 NodeNext 声明检查见 `Source/Tests/CrossModule/`。

## 验收场景

[Source/Tests/Build/Scenarios.cmake](../../Source/Tests/Build/Scenarios.cmake) 由 CTest 的 `AgentEngine.BuildScenarios` 运行，覆盖以下场景：

- 删除整个测试构建目录后，从干净目录完成生成和编译。
- 多个目标并行构建时，共享生成头能先于消费方编译完成。
- 输入未变时再次构建，生成源码时间戳保持不变。
- 删除单个生成头后，Ninja 自动恢复它。
- Debug 和 Release 使用独立产物，条件编译导出互不串扰。
- 修改间接头文件会触发重新生成，并移除不再有效的声明。
- 作为子目录嵌入时，`AGENT_ENABLE_SANITIZERS=ON` 和 `AGENT_ENABLE_WARNINGS=ON` 不会给宿主目标添加选项，宿主可以正常链接运行。
- 生成器集成场景重复运行多入口头，六类产物逐字节一致；同一头文件中的 3 个独立坏标记一次运行报告全部 `AHTxxxx` 诊断；`--timing` 写 stderr 且不破坏 scan-only 的 stdout JSON；`--cache-dir` 生成并复用缓存条目，缺失的 `__has_include` 候选头出现后热缓存失效，温缓存命中后 CLI/枚举/属性/接口的 C++ 与 `.d.ts` 输出与首次扫描逐字节一致，Overlay 变化与旧 `.generated.h` 不导致恒失命中；无效 `AGENT_INTERFACE` 契约报告 `AHT3019`，歧义 `std::variant` 报告 `AHT3017`；每个反射目标生成确定性 metadata，跨模块引用使用模块命名空间别名导入且委托函数字面量保留模块限定类型。
- `Programs/ReflectionCodeGen.Tests` 当前 90 项，覆盖宏解析、注释提取、诊断码/排序、三个 validator、六类发射器、TS 模型解析和流水线归并，不依赖 libclang；D1 另覆盖委托选项、签名冲突、委托使用位置和发射。
- 原生 `AgentEngine.Delegate` 测试覆盖单播/多播、重入、异常隔离、复制/移动和句柄失效；Node `AgentEngine.TypeScriptDelegates`、`AgentEngine.TypeScriptAsync`、GC/Worker 与 NodeNext 声明检查覆盖委托/事件生命周期、Promise resolve/reject、跨线程广播、`TSThreadSafe` 回派和 Worker 退出竞态。共享验收同时覆盖 detached `Uint8Array`、空结构体拒绝容器、variant 异常/`DISPOSED_OBJECT` 传播与多参数 span 保活。
- `AgentEngine.InteropSharedNode` 与 `AgentEngine.InteropQuickJS` 执行同一套共享验收套件，覆盖函数/结构体/容器/类句柄、`TSOverride`/`super`/纯虚、委托/事件、`TSAsync`、跨线程多播、`TSThreadSafe`、`Uint8Array`、`std::variant` 与 `AGENT_INTERFACE`。`AgentEngine.CrossModuleNode`、`AgentEngine.CrossModuleQuickJS`、`AgentEngine.CrossModuleDeclarations` 与 `AgentEngine.CrossModuleAutoImport` 进一步验证上游/下游模块的 metadata 引用、自动导入路径、统一 Registry 与独立挂载、跨模块身份/只读视图、原生派生类/接口与下游容器以及 NodeNext 声明编译。QuickJS 测试由 C++ 宿主驱动 `Pump`，不启动 Node 进程。

可单独运行新增场景：

```sh
ctest --preset debug -R '^AgentEngine\.(CodeGenTests|GeneratorScenarios)$' --output-on-failure
dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo
```

可单独运行既有构建验收场景：

```sh
ctest --preset debug -R '^AgentEngine\.BuildScenarios$' --output-on-failure
```

[Scripts/ci.sh](../../Scripts/ci.sh) 在仓库根目录依次配置、构建并测试 Debug 与 Release。它要求 `cmake`、`ninja`、`dotnet` 和 `clang` 可用：

```sh
Scripts/ci.sh
```

### 预构建工具与启动器

`AGENT_HOST_TOOL` 可指向构建机上的预编译工具，跳过源码构建。若该程序需要启动器，例如 .NET 的 `.dll`，使用 `AGENT_HOST_TOOL_RUNNER`：

```sh
cmake --preset debug \
  -DAGENT_HOST_TOOL=/path/to/AgentHeaderTool.dll \
  -DAGENT_HOST_TOOL_RUNNER=dotnet
```

启动器与工具路径一起传给生成命令；本地源码构建默认使用 `dotnet` 启动生成的 `AgentHeaderTool.dll`。构建验收 fixture 同样透传 `AGENT_HOST_TOOL_RUNNER`，因此上述组合也适用于 `AgentEngine.BuildScenarios`。工具仍需要可加载的 Clang 和 libclang，以及与其发布方式匹配的运行时。
