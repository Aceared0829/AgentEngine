# Reflection 层设计

Reflection 面向 C++ 动态访问和 CLI 导出两条已实现路径。一条是在 C++23 函数旁用 `AGENT_FUNCTION` 与多行说明声明 CLI 命令，由构建工具生成查询表；另一条是生成类型、字段、构造函数和方法的动态访问入口。将 C++ 函数、变量、类、枚举和结构体导出到 TypeScript 的阶段一、二、三与 D1～D3 已实现，包括继承、虚函数重写、委托/事件、异步/跨线程、可选的 QuickJS-NG 内嵌后端，以及 Stage 7 的 `Uint8Array`、`std::variant`、`AGENT_INTERFACE` 与增量扫描缓存、Stage 8 的跨模块 metadata/`import type` 与 `EnvTypeHub` 双装配模式。各路径共享声明扫描和反射元数据，当前扫描方案、宏选项和构建接入方式如下。

## 详细设计

| 文档 | 内容与状态 |
| --- | --- |
| [构建与代码生成](ReflectionBuild.md) | 已实现：生成头文件、CMake 接入、扫描与首次构建 |
| [CLI 查询与调用](ReflectionCLI.md) | 已实现：查询表字段、生成后注册、Agent 列举、帮助与调用 |
| [TypeScript 绑定](ReflectionTypeScript.md) | 阶段一、二、三、D1～D3 与 Stage 6/7 已实现：Node N-API 与 QuickJS-NG 后端、类型映射、委托/事件、异步/跨线程、继承与虚函数重写、`Uint8Array`、`std::variant`、`AGENT_INTERFACE` |

## 借鉴 UE 的构建流程

UE 由 Unreal Build Tool 调用 Unreal Header Tool，先解析标记过的头文件并生成代码，再交给 C++ 编译器编译。AgentEngine 沿用这种两阶段做法，由 CMake 驱动 `AgentHeaderTool`。宿主的 C++ 编译器负责编译函数实现和生成代码。生成工具负责收集声明、注释和导出配置。运行时读取编译进程序的数据即可。 [Epic Games · Unreal Header Tool](https://dev.epicgames.com/documentation/en-us/unreal-engine/unreal-header-tool-for-unreal-engine)

| 部分 | 职责与状态 |
| --- | --- |
| `Programs/AgentHeaderTool` | 构建时运行的工具入口，接收扫描输入和生成位置 |
| `Programs/ReflectionCodeGen` | 识别标记、关联声明与注释、校验元数据并生成 C++ |
| `Runtime/Reflection` | 保存可查询的函数、变量和类型元数据及其访问入口 |
| `Runtime/CLI` | 按分类和命令名列举、查找并分派命令，生成帮助文本 |
| `Runtime/Interop` | 阶段一、二、三、D1～D3 与 Stage 6/7 已实现：TS 注册、对象包装、容器/optional/variant/二进制转换、代理回派、N-API 适配与 QuickJS-NG 后端；核心/NAPI/QuickJS 三目标 |

## 基础反射宏

反射按声明显式开启。加入扫描清单只决定读取哪些头文件。普通类型、未标记的字段、方法和构造函数仍由原生 C++ 直接使用。扫描器根据宏名识别声明种类，再从 C++ 声明取得类型、作用域和成员关系。CLI 导出由 `AGENT_FUNCTION` 的选项表达；TypeScript 支持 `TSExport`、`TSReadOnly`、`TSReadWrite` 和 `TSName`。

| 宏 | 放置位置 | 当前反射信息 |
| --- | --- | --- |
| `AGENT_ENUM` | `enum` 或 `enum class` 声明前 | 枚举类型、底层类型、枚举项名称和数值 |
| `AGENT_STRUCT` | `struct` 声明前 | 结构体类型及其标记过的字段和方法，用于按字段传递值 |
| `AGENT_CLASS` | `class` 声明前 | 类类型、基类关系及其标记过的成员 |
| `AGENT_PROPERTY` | 类或结构体的数据成员、静态成员变量或命名空间变量前 | 所属作用域、类型，以及可读或可写的访问方式；当前接受 `ReadOnly` |
| `AGENT_CONSTRUCTOR` | 构造函数声明前 | 逐个选择允许动态创建的构造重载，登记签名、参数类型、最少参数数量和工厂 |
| `AGENT_FUNCTION` | 自由函数或成员函数声明前 | 签名、函数说明与调用入口；带 `CLIImport` 时另生成命令条目 |
| `AGENT_DELEGATE` | `using` 委托别名前 | 委托签名、多播/单播、`TSEvent` 和 TS 导出；生成期校验签名与冲突 |

标记类或结构体时，字段和方法由各自的 `AGENT_PROPERTY` 和 `AGENT_FUNCTION` 选入反射。枚举标记收集该枚举声明中的枚举项。参数仍从函数签名提取，参数注释按下文的规则保留在源码中。

### 类体内的生成代码

`AGENT_GENERATED_BODY()` 采用 UE 式写法，单独占一行，放在反射类或结构体的左大括号之后、成员声明之前。生成器按文件标识和宏行号生成插入点，为每个类型声明专属的 `AgentEngine::Detail::TypeAccess<类型>` 友元；有直接基类时同时生成 `using Super = 首个直接基类;`。仅由独立注册单元处理的声明无需使用它。已有源码应显式书写后续成员的访问说明符。 [Epic Games · Gameplay Classes](https://dev.epicgames.com/documentation/en-us/unreal-engine/gameplay-classes-in-unreal-engine)

`TypeAccess` 由生成代码特化，是取得成员地址和生成调用包装的友元作用域。这样私有或受保护成员可以显式导出，原生 C++ 访问权限不变。重载成员使用精确成员指针类型绑定，避免依赖名称查找。

### 保留的候选宏

以下宏只是设计草案，当前扫描器不接受，也未生成对应代码：

- **`AGENT_INTERFACE`。** 用于区分普通类与专供脚本实现的接口。

### 委托与事件

`AGENT_DELEGATE` 标记一个 `using` 别名，别名必须是 `AgentEngine::TDelegate<...>` 或 `AgentEngine::TMulticastDelegate<void(...)>`。`TSExport` 允许别名导出到 TypeScript；`TSEvent` 只允许多播委托且必须与 `TSExport` 同时使用，TS 侧只开放 `add`/`remove`/`isBound`。`TSName` 可重命名。委托签名的参数/返回类型复用现有 TS 类型映射；多播返回类型必须为 void，委托不能嵌套在容器/optional、struct 字段、`TSOverride` 参数或函数返回中，生成期给出 `AHT3xxx` 诊断。

C++ 运行时在 [Delegate.h](../../Source/Runtime/Reflection/Delegate.h)：`FDelegateHandle` 提供 `IsValid`/`Reset`/比较；`TDelegate<R(Args...)>` 提供 `Bind`/`Unbind`/`IsBound`/`Execute`/`ExecuteIfBound`；`TMulticastDelegate<void(Args...)>` 提供 `Add`/`Remove`/`Clear`/`IsBound`/`Broadcast`。委托可复制（独立状态）和移动；`Broadcast` 先快照再调用，允许回调内重入 `Add`/`Remove`/`Clear`，并按槽位隔离异常。`SetDelegateErrorHandler` 设置全局错误处理器，实例也可 `SetErrorHandler`；默认输出包含委托类型、槽位和异常消息的 stderr 诊断。

`AGENT_DELEGATE(TSExport, TSThreadSafe)` 允许单播委托在非 JS 线程通过 `ScriptDispatcher::InvokeSync` 回派；多播委托从非 JS 线程广播时自动按值快照参数并 `Post`，因此其签名不能包含类句柄/裸指针。`AGENT_FUNCTION(TSExport, TSAsync)` 把自由函数或成员方法导出为 Promise，C++ 在工作线程执行，完成时回 JS 线程 resolve/reject；`TSAsync` 不能与 `TSOverride` 组合。

枚举项、函数参数和 CLI 导出继续由既有声明或 `AGENT_FUNCTION` 选项表达，无需给每项另设基础宏。

## 函数标记和注释

当前 CLI 支持从头文件中具名、具有外部链接的非模板自由函数和非变参成员方法。成员方法所属类型必须标记 `AGENT_CLASS` 或 `AGENT_STRUCT`；右值限定和 `volatile` 限定方法在生成期报告不支持。函数定义可留在 `.cpp` 里。一个函数只在一个声明处标记。TypeScript 阶段一、二、三与 D1～D3 已实现，详见 [TypeScript 绑定设计](ReflectionTypeScript.md)。

```cpp
/**
 * 将资源导入到目标位置。
 * 目标位置遵循当前项目的资源目录规则。
 *
 * @param Asset 需要导入的资源。
 *              由当前项目根据传入的资源标识解析。
 * @param To 导入目标位置。
 */
AGENT_FUNCTION(CLIImport, CLICategory="asset", CLIName="import",
               CLIDefault(To="Project Assets/Imported"))
void ImportAssetTo(AAsset* Asset, const std::string& To);
```

- **标记与声明。** 标记紧邻它描述的函数声明，允许空行、换行、缩进以及声明前的属性或导出宏。扫描器保留宏调用的源码范围和参数。C++ 编译阶段可以让宏展开为空，函数声明仍按正常 C++ 语义编译。扫描器从原始源码或预处理事件中获取宏参数，单靠展开后的声明无法还原这些信息。
- **声明与注释。** 当前读取紧邻标记的 `/** ... */`、普通 `/* ... */` 和连续 `///` 行。扫描器提取第一个 `@param` 之前的正文作为函数说明，去除注释定界符和公共缩进，保留段落与换行。示例中的前两句进入反射函数表，CLI 帮助复用这段文字。`@param Asset`、它的下一行解释以及 `@param To` 均留在源码中。注释和标记之间若有代码，或使用单独的 `//`，说明为空；缺少函数说明不阻止构建。
- **导出意图。** `CLIImport` 是 CLI 导出标记。分类和命令名由 `CLICategory`、`CLIName` 明确给出，C++ 函数名可以独立演进。运行时可查询函数描述，带 CLI 导出信息的函数同时进入 CLI 表。
- **默认值。** `CLIDefault(Param="文本", ...)` 为具名 CLI 参数定义外部默认值，字符串按 JSON 字符串转义，可包含逗号。生成期校验未知参数、重复项、类型、数值范围和枚举成员；运行期省略选项时填入默认值。它与 C++ 原生默认实参独立。
- **成员接收者。** 实例方法默认增加 `--<类名 kebab-case>` 选项，`CLIReceiver="名称"` 可覆盖，类型仍为所属类。静态方法不增加接收者。接收者和其他记录对象指针都通过 `ObjectResolver<T>` 解析。

扫描器通过文件位置绑定宏、声明和注释。同一个头文件被多个翻译单元包含时，每个入口只扫描一次，因此不会重复登记。在注释或字符串字面量里举例写出的 `AGENT_FUNCTION` 不计入。孤立标记、错误的宏选项、不支持的签名和无法解析的类型会给出源文件和行号。参数名、类型与顺序以 C++ 函数声明为准。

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

## 当前范围与后续设计点

当前已实现显式头文件扫描、基于 libclang 的声明解析、生成头和注册单元、C++ 动态反射、反射 JSON、CLI 查询与调用，以及 TypeScript 绑定阶段一、二、三、D1～D3 与 Stage 6/7（含 QuickJS-NG 后端、`Uint8Array`、`std::variant`、`AGENT_INTERFACE` 与单头增量扫描缓存）。Stage 1（选项 E）进一步把生成器拆成 `Diagnostics`/`Frontend`/`Model`/`Validation`/`Emission`/`Pipeline`，诊断使用 `AHTxxxx` 稳定码并支持单次扫描收集全部错误；`AgentHeaderTool` 按入口头并发扫描并按输入序归并，支持 `--timing`、`--cache-dir`、`--import-meta` 与 `--ts-import`，并生成 `<Module>.reflection-meta.json`。构建接入和验收场景见 [Reflection 构建与代码生成](ReflectionBuild.md)，TS 实施边界见 [TypeScript 绑定设计](ReflectionTypeScript.md)。

以下内容仍待后续讨论：

- 浏览器/WASM 与其他 JavaScript 宿主。


## 反射 JSON

`<AgentEngine/Reflection/Json.h>` 用字段上的 `FJsonPropertyCodec` 做编译期递归绑定，生成器不再另发一套嵌套描述符。`PropertyInfo::JsonCodec` 和 `TypeInfo::DefaultConstruct` 都追加在原字段之后。可默认构造且析构安全的具体类型会生成 `DefaultConstruct`；多态类型只有具备虚析构时才绑定，避免非虚析构删除告警。

- 强类型入口是 `ToJson<T>`、`FromJson<T>`、`FromJsonInto<T>` 和 `BuildJsonSchema<T>`。动态入口接收 `TypeRegistry` 与 `DynamicObject` 或类型名。
- 默认反序列化拒绝未知字段，并要求非 `std::optional` 字段存在。`FJsonDeserializeOptions` 可以放宽这两项。`FromJsonInto` 先完成临时值，失败时不改目标对象。
- 整数拒绝小数和越界，浮点拒绝 NaN/Inf。枚举使用枚举项名字。`std::variant` 按 JSON 类别分派，同类别备选返回 `AmbiguousVariant`。map 键只接受 `std::string` 或已注册枚举。
- `FJsonValue` 同时保留有符号和无符号 64 位整数；反射 JSON 的 `int64_t` / `uint64_t` 字段和 schema 在各自完整范围内无损往返。合并基类字段时，本次序列化、反序列化或 schema 构建会持有对应 `TypeInfo` 快照，即使回调中通过 `PublishJsonType` 替换全局快照，也不会解引用已释放的字段描述。同一次继承遍历按基类名复用已解析的快照，菱形继承的虚基类不会因两次查询之间重新发布等价元数据而把同一字段误判为歧义。字段合并先沿每条继承路径应用名字隐藏，再合并各路径的候选，与 `TypeRegistry::GetProperty` 一致；中间基类隐藏的同名字段不会被判为歧义，跨分支或非虚菱形里未被隐藏的同名字段仍然拒绝。
- 错误路径是 RFC 6901 JSON Pointer。schema 对循环类型使用 `$defs` 与 `$ref`，`std::array` 同时限制 `minItems` 和 `maxItems`，`set` 使用 `uniqueItems`。
