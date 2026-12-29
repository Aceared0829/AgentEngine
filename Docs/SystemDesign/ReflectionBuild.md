# Reflection 构建与代码生成

[返回 Reflection 设计索引](Reflection.md)

## 生成头文件的位置与包含方式

### 输出目录与命名

每个使用 `AGENT_GENERATED_BODY()` 的源码头文件对应一个 `<文件名>.generated.h`。同一头文件中的多个反射类型共用一个生成头文件。文件保留相对于所属模块源码根目录的子路径，模块名作为包含路径的首段。这样两个子目录中的同名头文件可以分别生成。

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

在手写头文件里，先包含依赖和反射宏声明，再把自己的 `.generated.h` 作为**最后一个 `#include`**，随后才写类型声明。上例沿用 UE 的包含顺序；模块前缀是 AgentEngine 的目录约定。反射宏公共头的名称在示例中暂用 `Annotations.h`。 [Epic Games · Manage Item and Data](https://dev.epicgames.com/documentation/en-us/unreal-engine/coder-05-manage-item-and-data-in-unreal-engine)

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

其他头文件、普通 `.cpp` 和生成的注册 `.cpp` 都包含手写头文件，由它间接引入生成头文件。生成头提供各类体插入点所需的宏片段，例如 `using Super = AssetImportTask;`，并带有包含保护。它无需回头包含手写头文件。反射与 CLI 注册表、调用适配函数的定义集中放在生成的 `.cpp`，使重复包含头文件时无需产生重复定义。仅标记自由函数或枚举且不需要插入类体的头文件，可以由生成注册单元直接包含，无需对应的 `.generated.h`。

### 插入点与诊断

生成器把每处 `AGENT_GENERATED_BODY()` 与同一头文件中对应的类型绑定。草案可用头文件标识和宏行号区分插入点。缺少或重复插入点、缺少生成头的 `#include`、包含顺序错误和输出路径冲突都应报告源码位置。具体生成顺序见下文。

## 构建扫描与生成

1. **明确扫描边界。** 建议宿主按 CMake 目标声明参与反射的头文件，生成工具接收这份清单及对应编译配置。开发者维护扫描范围，具体命令通过标记自动入表。第一阶段可以从显式头文件清单开始，目录扫描与 `.cpp` 声明支持另行讨论。平台宏、包含目录和条件编译分支应与实际构建目标一致。
2. **关联预处理信息与 C++ 声明。** 扫描时识别有效分支中的宏调用，从源码读取宏参数和附近的文档注释，再按宏类型绑定对应的 C++ 声明。函数收集限定名、返回类型、形参名和类型。变量和类型收集各自的声明信息。宏和声明种类应匹配，并保留源码位置供诊断。
3. **生成模块数据。** 从同一份校验后的描述数据生成反射注册信息，并按显式导出选项生成 CLI 条目或 TypeScript 绑定。生成的 C++ 文件放到构建目录并加入目标源文件。首轮可考虑每个参与扫描的目标生成一个注册单元，文件名和输出目录规范待定。
4. **接入构建和链接。** 扫描工具、声明清单、参与扫描的源码及相关配置发生变化时重新生成。修改入表的函数说明需要更新帮助信息，删除声明则要移除旧条目。生成结果按稳定顺序输出，内容相同可以跳过写入。宿主初始化时可显式调用生成的注册入口，让链接器保留静态库中的注册对象，也让注册时机可预测。

### 解析器选型

| 方案 | 优势 | 需要验证的地方 |
| --- | --- | --- |
| Clang LibTooling 解析 C++，结合预处理和源码位置收集标记 | 可以使用编译器解析出的函数声明与类型，并按目标配置处理预处理分支 | 构建机需要工具依赖。需要验证 Linux、Windows 和 macOS 的编译参数、系统头与交叉编译配置如何传入 |
| 自研受限声明扫描器 | 可控制依赖和第一阶段的语法范围，贴近 UE 式专用扫描工具的组织方式 | 必须明确支持的声明和预处理语法。遇到无法可靠识别的类型或分支应报告错误，避免错误生成命令 |

当前倾向先验证 LibTooling 能否在项目的构建场景下同时拿到宏位置、声明和编译配置，再决定扫描后端。下面的首次扫描方案按 LibTooling 设计。 [Clang · LibTooling](https://clang.llvm.org/docs/LibTooling.html)

## AgentHeaderTool 接入 CMake

### 宿主声明扫描范围

首版以现有的 CMake 3.21 和 Ninja 预设作为验收环境。宿主先声明自己的库或可执行目标，再给它开启反射。以下函数名和参数是设计示例。

```cmake
agent_enable_reflection(AssetTools
    MODULE AssetTools
    SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
    BODY_HEADERS Assets/NativeTextureImportTask.h
    HEADERS Assets/AssetImportTask.h Assets/ImportCommands.h
)
```

`BODY_HEADERS` 列出需要配套生成头的文件，`HEADERS` 列出只需扫描的其他入口头。两组共同定义可注册声明的来源。扫描器可以读取它们包含的依赖，但不会顺带注册范围之外的声明。头文件从只扫描改为需要类体生成时，将它移到 `BODY_HEADERS`。这样 CMake 在生成构建图时就能知道每个输出文件的名字，具体导出哪些命令仍由声明上的标记决定。两个目标共享同一头文件时，指定其中一个为拥有者，其他目标消费它的生成产物。

### 配置阶段交付给工具的信息

CMake 为每个反射目标及配置生成清单，至少记录项目和模块源根、两组扫描头、生成目录和预期输出。通过 `file(GENERATE)` 等机制在生成阶段解析配置相关路径和选项，让 Debug 和 Release 使用各自的清单。增量构建将清单作为输入。 [CMake 3.21 · file(GENERATE)](https://cmake.org/cmake/help/v3.21/command/file.html#generate)

清单还需记录 **扫描所用的 C++23 编译上下文**，包括工作目录、包含目录及其搜索顺序、预处理宏和取消定义、编译器驱动模式、目标架构、sysroot 或工具链系统头。首版让宿主目标和一个仅供扫描使用的**探测翻译单元**共享影响头文件语义的设置。探测单元按每个入口头构造最小的包含上下文，扫描器只解析它，无需先编出目标库。影响导出声明的宏和包含路径放进共享配置。若不同源码文件依赖各自私有的编译参数才能得到不同声明，首版应明确诊断这种差异，再讨论是否支持逐翻译单元扫描。

实现时可从探测单元在 `compile_commands.json` 中的记录还原参数，或由 CMake 以结构化参数直接交给工具。选择编译数据库时，需要明确按探测源文件、目标及配置选中对应条目。工具保留决定头文件语义的参数，改用仅解析模式，并剔除生成目标文件等与扫描无关的参数。对当前工具链无法解释的参数应明确报错，避免误选平台分支。 [Clang · JSON Compilation Database](https://clang.llvm.org/docs/JSONCompilationDatabase.html)

### 构建依赖与输出

构建图以反射生成作为独立步骤。工具运行在**构建机**上，扫描时使用**目标程序**的编译配置。原生构建可先编译 `AgentHeaderTool` 目标。交叉编译时使用构建机上已构建的 host 工具或独立的 host 工具构建配置。工具本身依赖扫描与生成所需的库，无需链接正在等待生成结果的宿主目标。

```text
构建机上的 AgentHeaderTool ─┐
扫描清单、源码和头文件依赖 ─┼─> AssetToolsReflectionCodegen
上游目标的生成头文件 ───────┘             │
                                         ├─> *.generated.h
                                         └─> AssetTools.reflection.generated.cpp
                                                      │
                                      AssetTools 与直接包含其头文件的目标
```

草案使用一条 `add_custom_command(OUTPUT …)` 做一次目标级生成。其关键字段和后续接线如下。 [CMake 3.21 · add_custom_command](https://cmake.org/cmake/help/v3.21/command/add_custom_command.html) · [CMake 3.21 · add_dependencies](https://cmake.org/cmake/help/v3.21/command/add_dependencies.html)

| CMake 接线 | 设计约定 |
| --- | --- |
| `OUTPUT` | 本次生成成功的时间戳文件。工具完成校验并发布产物后才更新时间戳 |
| `BYPRODUCTS` | 由 `BODY_HEADERS` 推导出的全部 `.generated.h`，以及目标的注册 `.generated.cpp`。即使当前配置没有启用任何导出，也生成约定的头和空注册单元 |
| `COMMAND` | 调用构建机上的工具，传配置清单、输出目录和 depfile 路径。参数使用独立的 CMake 参数并启用 `VERBATIM` |
| `DEPENDS` 和 `DEPFILE` | 显式依赖工具、清单、入口头，以及扫描之前必须存在的上游产物。工具把实际读取的间接头文件写入 depfile，供下一次增量构建使用 |
| 生成目标与编译目标 | `AssetToolsReflectionCodegen` 依赖生成步骤。将注册 `.generated.cpp` 加入 `AssetTools` 的源文件，同时建立从 `AssetTools` 到生成目标的顺序依赖 |
| 跨目标消费 | 消费方继承生成头的搜索路径。对编译阶段可能包含这些头的目标显式传递生成依赖，确保 Ninja 并行构建时头文件先到位。只靠最终链接顺序无法表达这个要求 |

生成器先在临时位置准备完整产物，校验成功后再发布。内容相同的文件保留原有时间戳，避免仅改 `@param` 源码注释也引起无关重编译。声明删除时重写注册表，按上一份输出记录清理已经移出清单的同目标旧文件。扫描或生成失败应让构建失败，历史输出不能充当本轮结果。

## 首次构建怎样扫描缺失的生成头

首次构建中，手写头包含的本目标 `.generated.h` 尚未存在。扫描器需要看见原始宏调用和声明关系，编译器则需要完整生成头。草案用 **扫描进程内的虚拟文件覆盖层**把两个阶段分开。Clang LibTooling 提供映射虚拟文件的接口，也提供跳过函数体的前端选项。具体选项是否覆盖各类声明语法要在实现时验证。 [Clang · ClangTool](https://clang.llvm.org/doxygen/classclang_1_1tooling_1_1ClangTool.html) · [Clang · FrontendOptions](https://clang.llvm.org/doxygen/classclang_1_1FrontendOptions.html)

1. **从清单预先建立映射。** 启动解析前，根据 `BODY_HEADERS` 推导该目标当前配置内每个生成头的绝对路径。覆盖层用相同路径提供最小的虚拟内容，包含 `AGENT_GENERATED_BODY()` 的扫描态展开所需的占位定义。这一步无需先打开手写头提取类型信息，也无需往磁盘写空头文件。
2. **用同一模式处理干净构建和增量构建。** 扫描当前目标时总是使用这个映射，即使磁盘上已有上一轮真实生成头。这样先前的 `Super`、注册声明和行号宏不会影响扫描结果。仅覆盖清单中已知的本目标生成头。上游真实生成头通过构建依赖先准备好，其他缺失的头文件照常报错。
3. **按声明扫描。** 对每个入口头，以一个带目标编译上下文的探测翻译单元加载它。预处理事件记录有效分支中的宏名、原始参数和源码位置，扫描态的 `AGENT_GENERATED_BODY()` 可以展开为空片段。AST 提供类、基类、字段和函数签名。多行注释从手写源码按位置读取。扫描阶段可跳过函数体，普通编译随后检查完整实现。
4. **处理签名对生成声明的引用。** 首版要求被扫描的声明、默认实参和类内初始化表达式在缺少本类生成声明时仍可解析。例如，头文件写 `bool Run(const ImportOptions& Options) override;`，在 `.cpp` 实现里使用 `Super::Run(Options)`。如果将来要在签名或其他无法跳过的位置使用 `Super`，需先从手写基类声明推导最小别名再做语义扫描，或者引入专门的预扫描。遇到当前不支持的写法，报告具体声明位置。
5. **生成真实文件，再交给编译器。** 校验完成后写出真正的 `.generated.h`、注册源码和 depfile。depfile 记录实际源码及真实的上游依赖，排除本目标的虚拟占位与自身输出，避免形成循环。随后关闭虚拟覆盖层，CMake 按依赖用正常目标编译环境编译源文件。

### 首版验收场景

- 删除整个构建目录后，Ninja 能完成生成和编译，跨目标并行编译期间没有找不到生成头的竞争。
- 修改函数正文说明会更新 CLI 帮助。只修改 `@param` 不改变生成表的内容。删除标记或删除声明会移除对应条目。
- 删除单个生成头会触发恢复。间接头文件或共享扫描宏变化时会重新生成。连续构建且输入未变时跳过生成。
- Debug 和 Release 的条件编译导出分别生效，各自使用独立产物。扫描失败时，编译不会误用上次产物继续。
