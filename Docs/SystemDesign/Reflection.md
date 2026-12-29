# Reflection 层设计草案

Reflection 面向两条导出路径。一条是在 C++23 函数旁用 `AGENT_FUNCTION` 与多行说明声明 CLI 命令，由构建工具生成查询表。另一条是将 C++ 函数、变量、类、枚举和结构体导出到其他语言，供调用、访问和继承使用，初期的目标语言仅为 **TypeScript**。两条路径共享声明扫描和反射元数据。下面的语法、表结构和构建接入方式均为草案。

## 详细设计

| 文档 | 内容 |
| --- | --- |
| [构建与代码生成](ReflectionBuild.md) | 生成头文件、CMake 接入、扫描与首次构建 |
| [CLI 查询与调用](ReflectionCLI.md) | 查询表字段、生成后注册、Agent 列举、帮助与调用 |
| [TypeScript 绑定](ReflectionTypeScript.md) | 五个宏的示例、属性访问、继承与虚函数重写 |

## 借鉴 UE 的构建流程

UE 由 Unreal Build Tool 调用 Unreal Header Tool，先解析标记过的头文件并生成代码，再交给 C++ 编译器编译。AgentEngine 可以沿用这种两阶段做法，用 CMake 驱动自己的 `AgentHeaderTool`。宿主的 C++ 编译器负责编译函数实现和生成代码。生成工具负责收集声明、注释和导出配置。运行时读取编译进程序的数据即可。 [Epic Games · Unreal Header Tool](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-header-tool-for-unreal-engine)

| 部分 | 职责 |
| --- | --- |
| `Programs/AgentHeaderTool` | 构建时运行的工具入口，接收扫描输入和生成位置 |
| `Programs/ReflectionCodeGen` | 识别标记、关联声明与注释、校验元数据并生成 C++ |
| `Runtime/Reflection` | 保存可查询的函数、变量和类型元数据及其访问入口 |
| `Runtime/CLI` | 按分类和命令名列举、查找并分派命令，生成帮助文本 |
| `Runtime/Interop` | 承载 TypeScript 绑定需要的原生调用、数据转换、对象和回调适配 |

## 基础反射宏

反射按声明显式开启。加入扫描清单只决定读取哪些头文件。普通类型、未标记的字段、方法和构造函数仍由原生 C++ 直接使用。扫描器根据宏名识别声明种类，再从 C++ 声明取得类型、作用域和成员关系。是否导出到 CLI 或 TypeScript，以及导出后的访问权限，由各自的选项表达。

| 宏 | 放置位置 | 反射信息 |
| --- | --- | --- |
| `AGENT_ENUM` | `enum` 或 `enum class` 声明前 | 枚举类型、底层类型、枚举项名称和数值 |
| `AGENT_STRUCT` | `struct` 声明前 | 结构体类型及其标记过的字段和方法，用于按字段传递值 |
| `AGENT_CLASS` | `class` 声明前 | 类类型、基类关系及其标记过的成员。构造和脚本继承的开放范围单独声明 |
| `AGENT_PROPERTY` | 类或结构体的数据成员、静态成员变量或命名空间变量前 | 所属作用域、类型，以及可读或可写的访问方式 |
| `AGENT_CONSTRUCTOR` | 构造函数声明前 | 逐个选择允许动态创建的构造重载，登记签名、参数类型、最少参数数量和工厂 |
| `AGENT_FUNCTION` | 自由函数或成员函数声明前 | 签名、函数说明与调用入口。明确声明 CLI 导出时生成命令条目 |

标记类或结构体时，字段和方法由各自的 `AGENT_PROPERTY` 和 `AGENT_FUNCTION` 选入反射。枚举标记收集该枚举声明中的枚举项。参数仍从函数签名提取，参数注释按下文的规则保留在源码中。

### 类体内的生成代码

`AGENT_GENERATED_BODY()` 采用 UE 式写法，单独占一行，放在反射类或结构体的左大括号之后、成员声明之前。它是类体内生成声明的插入点，用于提供 `Super` 等由生成器负责的声明。仅由独立注册单元处理的声明无需使用它。已有源码应显式书写后续成员的访问说明符。 [Epic Games · Gameplay Classes](https://dev.epicgames.com/documentation/en-us/unreal-engine/gameplay-classes-in-unreal-engine)

### 可能需要的补充宏

- **`AGENT_INTERFACE`。** 如果需要区分普通类与专供脚本实现的接口，可以为接口增加专用标记。先讨论 `AGENT_CLASS` 标记的抽象基类能否覆盖该用例。
- **`AGENT_DELEGATE`。** 如果 TypeScript 后续需要订阅宿主事件，可以考虑专用标记描述回调签名。订阅、取消订阅和回调生命周期确定后，再决定是否增加。

这两个是候选项。枚举项、函数参数和 CLI 导出先由既有声明或宏选项表达，无需给每项另设基础宏。

## 函数标记和注释

CLI 的第一条链路建议从头文件中具名、具有外部链接的非模板自由函数开始。函数定义可留在 `.cpp` 里。一个函数只在一个声明处标记。TypeScript 导出需要额外描述成员、字段和继承关系，详见 [TypeScript 绑定设计](ReflectionTypeScript.md)。

```cpp
/**
 * 将资源导入到目标位置。
 * 目标位置遵循当前项目的资源目录规则。
 *
 * @param Asset 需要导入的资源。
 *              由当前项目根据传入的资源标识解析。
 * @param To 导入目标位置。
 */
AGENT_FUNCTION(CLIImport,CLICategory = "asset",CLIName = "import")
void ImportAssetTo(AAsset* Asset, const std::string& To);
```

- **标记与声明。** 标记紧邻它描述的函数声明，允许空行、换行和缩进。扫描器保留宏调用的源码范围和参数。C++ 编译阶段可以让宏展开为空，函数声明仍按正常 C++ 语义编译。扫描器应从原始源码或预处理事件中获取宏参数，单靠展开后的声明无法还原这些信息。
- **声明与注释。** 建议先约定标记前连续的 `/** ... */` 文档注释属于该函数。扫描器提取第一个 `@param` 之前的正文作为函数说明，去除注释定界符和公共缩进，保留段落与换行。示例中的前两句进入反射函数表，CLI 帮助复用这段文字。`@param Asset`、它的下一行解释以及 `@param To` 均留在源码中。是否同时支持普通 `/* ... */`、连续 `///` 及标记与声明之间的注释，等语法讨论确定。
- **导出意图。** 草案沿用 `CLIImport` 作为 CLI 导出标记。分类和命令名由 `CLICategory`、`CLIName` 明确给出，C++ 函数名可以独立演进。运行时可查询函数描述，带 CLI 导出信息的函数同时进入 CLI 表。宏选项的最终拼写待定。

扫描器应通过文件位置绑定这三部分。同一个头文件被多个翻译单元包含时，应合并同一处标记。在注释或字符串字面量里举例写出的 `AGENT_FUNCTION` 不计入。孤立标记和错误的宏选项应给出源文件和行号。参数名、类型与顺序以 C++ 函数声明为准。缺少函数说明是否阻止构建，可在定下 CLI 文档要求后决定。

## C++ 派生类的 Super

C++ 采用 UE 的 `Super::Method()` 写法。`Super` 是当前类的直接基类类型别名。[生成头文件示例](ReflectionBuild.md#源码头文件的写法)中的 `AGENT_GENERATED_BODY()` 插入等效于 `using Super = AssetImportTask;` 的声明，下面的实现直接包含该手写头文件。 [Epic Games · Unreal Object Handling](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-object-handling?application_version=4.27)

```cpp
#include "NativeTextureImportTask.h"

bool NativeTextureImportTask::Run(const ImportOptions& Options)
{
    if (Options.Kind != AssetKind::Texture)
    {
        return false;
    }
    return Super::Run(Options);
}
```

`Super::Run(Options)` 等同于在同一个对象上直接调用 `AssetImportTask::Run(Options)`，这次调用不会再次分派到派生类重写。多继承时 `Super` 取声明顺序中的第一个直接基类。其他基类通过显式限定名访问。`TypeInfo::Bases` 记录全部直接基类和对应的原生地址转换入口。

## 接下来要定的设计点

- 标记的源码范围、多行注释形式，以及入表的函数说明是否必填。
- 各工具链如何提供扫描编译上下文，以及首版选择编译数据库还是显式参数清单。
- CLI 的字段命名、对象解析服务与宿主实例接入方式。
- TypeScript 的 JavaScript 宿主、绑定产物及继承时的生命周期和回调契约。
