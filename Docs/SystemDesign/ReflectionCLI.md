# Reflection CLI 导出设计

[返回 Reflection 设计索引](Reflection.md)

CLI 将已声明导出的 C++ 函数公开为宿主命令。Agent 通过同一个 CLI 入口列举命令、读帮助、提交参数和读取结果。本篇描述当前实现的命令拼写、查询表、类型映射、注册和返回格式。

## 查询表与字段

反射函数表记录 C++ 声明，CLI 查询表记录该函数怎样从命令行找到和调用。CLI 条目引用原生函数名，帮助文本从条目中的说明生成，参数入口和外部类型由条目描述。

| CLI 条目字段 | 内容 |
| --- | --- |
| `category`、`name` | 命令键，例如 `("asset", "import")`。两个字段分别来自 `CLICategory` 和 `CLIName` |
| `description` | 函数说明。首个非空行用于命令列表，完整多行正文用于帮助 |
| `function`、`origin` | C++ 限定函数名、所属模块和源码位置，供生成与注册诊断使用 |
| `parameters` | CLI 参数描述列表，包含选项名、对应形参、外部类型、枚举成员和输入转换规则 |
| `returnsVoid`、`resultType`、`resultEnumValues` | 原生返回值投影。帮助据此生成 `resultSchema`，枚举结果附带名称数组 |
| `invoke` | 内部调用适配入口。接收完成转换的参数，通过生成代码调用原生函数 |

`category` 和 `name` 采用小写 ASCII 字母、数字与连字符，必须以字母开头，按原值匹配。命令行写作 `<category> <name>`。`commands` 保留给内置的查询入口。一个宿主当前公开的命令中，同一键只能有一个条目。多个 C++ 重载可以导出为不同命令名，按精确函数指针或成员指针绑定。

反射函数记录保留限定名、C++ 签名、返回类型、形参名及类型、函数说明。CLI 对外投影包含命令键、简述、完整说明、参数和结果结构。简述取函数说明第一条非空行，完整说明保留多行正文，并在第一个 `@param` 处截断。`@param` 的说明写入对应参数的 `description`；帮助 JSON 只在说明非空时发出该字段，没有参数文档的命令因此保持原有键集合。形参名和类型依然来自 C++ 声明，选项名和外部值格式来自 CLI 映射。函数指针、内部句柄与源码位置无需出现在 Agent 查询结果中。

### 参数与结果描述

| 参数字段 | 内容 |
| --- | --- |
| `flag` | CLI 选项名，例如 `--asset`。使用命名参数，每个选项最多出现一次 |
| `parameter` | 对应的 C++ 形参名，例如 `Asset`，内部通过形参序号绑定 |
| `type` | Agent 可以提交的外部值类型：`string`、`boolean`、`integer` 或 `number`。枚举也显示为 `string` |
| `enum` | 枚举参数或枚举结果可用名称的数组，按源码顺序排列 |
| `format` | 可选的语义格式，例如资源 ID。记录对象指针由 `ObjectResolver<T>::Format` 提供 |
| `required`、`default` | 参数是否必填，以及明确配置的 CLI 默认值。默认值在帮助中按外部文本字符串给出 |
| `converter` | 内部转换入口或转换器标识，将外部输入转换为目标 C++ 类型；不出现在 Agent JSON 中 |

选项名从形参名生成 kebab-case，例如 `ImportMode` 对应 `--import-mode`。`--json` 和 `--input-json` 都是保留选项，不能作为业务参数。参数映射覆盖调用需要的全部形参。C++ 原生默认实参不会自动成为 CLI 默认值。CLI 在调用生成的适配函数之前完成参数解析、缺项和重复检查、类型转换与必要的对象解析。

当前支持以下参数：

| C++ 参数 | 外部值与帮助类型 |
| --- | --- |
| `std::string`、`const std::string&` | 字符串，`string` |
| `bool` | `true` 或 `false`，`boolean` |
| 标准有符号和无符号整数 | 十进制整数，`integer`，按目标类型检查范围；64 位值在文本、JSON 输出和 `--input-json` 中无损保留 |
| `float`、`double`、`long double` | 有限数值，`number`；文本入口按目标浮点宽度解析，结构化 JSON 入口受 `double` 有限范围限制 |
| 枚举值或枚举常量引用 | 精确匹配的枚举项名称，`string`，并带 `enum` 数组 |
| 记录对象指针 | 外部字符串，由 `ObjectResolver<T>` 解析为调用期间有效的指针 |

以 `ImportAssetTo(AAsset* Asset, const std::string& To, ImportMode Mode, unsigned Retries)` 为例，`--asset` 接收外部字符串，使用宿主提供的资源解析器取出在调用期间有效的 `AAsset*`。`--to` 接收目标路径字符串，`--mode` 接收枚举名称，`--retries` 接收无符号整数。资源未找到、类型不符或缺少适配器时，在调用前报错。生成阶段能确认签名缺少可用映射时，会报告函数和形参位置。

返回值支持 `void`、上述标量、枚举和字符串，以及 `std::expected<T, std::string>`。`void` 和 `std::expected<void, std::string>` 的成功结果为 JSON `null`；有限数值输出 JSON `number`，非有限数值输出 `null`，布尔输出 `boolean`，字符串和枚举输出 JSON 字符串。枚举结果在帮助的 `resultSchema` 中同样带 `enum` 数组。`std::expected` 的错误字符串作为业务失败返回，不从日志推断成功与否。

### CLI 默认值

`CLIDefault` 为具名参数定义 CLI 默认值：

```cpp
AGENT_FUNCTION(CLIImport, CLICategory="asset", CLIName="import",
               CLIDefault(To="Project Assets, Imported", Mode="Texture", Retries="3"))
std::expected<std::string, std::string> ImportAssetTo(
    AAsset* Asset, const std::string& To, ImportMode Mode, unsigned Retries);
```

字符串使用 JSON 字符串转义，因此可包含逗号、空格和换行。生成期拒绝未知参数、重复默认项、错误类型、超范围整数和未知枚举名称。整数范围来自 Clang 目标信息，因此 Windows 的 32 位 `long` 与 Linux 的 64 位 `long` 分别校验；`char` 和 `wchar_t` 的有符号性与宽度也跟随目标。浮点默认值拒绝溢出和非零下溢。`long double` 默认值按 Clang 目标的宽度和格式校验：8 字节与 `double` 相同；16 字节在未显式指定 `-mlong-double-128` 时，x86_64 SysV 按 80 位扩展精度，aarch64、riscv64 和 wasm 按二进制 128 位；`-mlong-double-128` 和 `-mlong-double-64` 覆盖目标默认格式。校验使用目标格式的有限范围与舍入阈值：接受会舍入为最大有限值或最小正次正规值的文本，拒绝舍入为无穷或零的文本。认不出的布局仍按 `double` 的有限范围拒绝，避免生成运行期无法解析的值。记录对象指针的默认值按外部 ID 文本处理，由调用时的 `ObjectResolver<T>` 解析。运行期省略带默认值的选项时填入默认文本；帮助中该参数为 `required:false` 并包含 `default`。没有默认值的参数仍为 `required:true`，省略时返回 `MISSING_PARAMETER`。

### 成员方法

成员方法可以使用同样的 `CLIImport` 选项，但所属类型必须显式标记 `AGENT_CLASS` 或 `AGENT_STRUCT`，以生成 `TypeAccess` 友元包装。实例方法默认增加 `--<类名 kebab-case>` 接收者选项，`CLIReceiver="importer"` 可覆盖选项名，接收者类型始终是所属类。静态方法没有接收者，也不接受 `CLIReceiver`。接收者和其他记录对象指针通过 `ObjectResolver<Owner>` 解析；私有或受保护方法由生成代码中的 `TypeAccess` 友元包装访问，重载使用精确成员指针选择。右值限定和 `volatile` 限定方法当前在生成期报告不支持。

```cpp
AGENT_CLASS()
class AssetImporter
{
    AGENT_GENERATED_BODY()
public:
    AGENT_FUNCTION(CLIImport, CLICategory="asset", CLIName="status",
                   CLIReceiver="importer")
    std::string Status(const std::string& Prefix) const;
};
```

该实例命令接收 `--importer <对象 ID>`，随后调用 `Status`。静态成员只需导出静态签名，不会增加接收者参数。

## 结构化参数与 `--input-json`

标量、枚举和记录对象指针保持原来的文本映射。除此之外，`CLIImport` 的参数和返回值还可以是已标记 `AGENT_STRUCT` 的结构体、`std::vector` / `std::deque` / `std::list`、`std::array`、`std::set` / `std::unordered_set`、`std::map` / `std::unordered_map`、`std::optional`、`std::variant`、`AgentEngine::FByteBuffer`、`std::vector<std::byte>`，以及这些类型的嵌套。帮助里的外部类型是 `json`。值本身走反射 JSON：结构体字段、容器、可选值、变体和 Base64 字节串都由 `ToJson` / `FromJson` 转换，不再为结构化值手写转义。

生成期校验：

| 情况 | 诊断 |
| --- | --- |
| 未反射结构体、不可序列化类型，或 map 键不是 `std::string` / 已标记 `AGENT_ENUM` 的枚举 | `AHT2011` |
| `std::variant` 的备选在 JSON 类别上重叠。类别是 Null、Boolean、Number、String、Array、Object；整数与浮点都算 Number，字符串、枚举和字节缓冲都算 String | `AHT2012` |
| 参数名生成 `--json` 或 `--input-json` | `AHT2002` |
| 结构化 `CLIDefault` 不是合法 JSON | `AHT2003` |

单个选项可以直接接收 JSON 文本，例如 `--config '{"retries":3}'`。也可以用 `--input-json '{...}'` 一次提交全部参数；对象的键是 C++ 形参名，不是选项名。`--input-json -` 从 stdin 读到 EOF。`--input-json` 与任何其他业务选项同时出现时退出码为 2，错误码为 `INVALID_USAGE`。`--json` 仍只选择输出信封，可以和 `--input-json` 共存。JSON 数字解析先匹配 `int64_t`，超出后再匹配 `uint64_t`，因此 `[0, UINT64_MAX]` 内的整数不会落入 `double`；生成的 CLI 转换和 JSON 返回入口都保留无符号 64 位的完整精度。浮点 JSON 文本以 `double` 存储，因此结构化入口和结构化 JSON 结果只接受 `double` 的有限范围；`long double` 文本选项仍按目标宽度解析更宽的值。生成的 `long double` 参数与结果 Schema 以 `minimum` / `maximum` 标出 `±DBL_MAX`，调用方据此选择文本入口或结构化入口。数值结果无法转换成该 JSON number（例如 `long double` 超出有限 `double` 范围）时，`--json` 与 `--input-json` 都返回退出码 4 和 `INVALID_VALUE`，而不是把原始文本当作成功字符串。结构化转换需要 `CommandRegistry::SetTypeRegistry`；指针为空时返回 “Type registry is not set”，命令行路径的退出码是 4。

每条生成的命令还带三个入口：

```cpp
std::expected<FJsonValue, CommandError> (*InvokeJson)(const CommandContext&, const TypeRegistry*, const FJsonValue::Object&);
std::expected<FJsonValue, CommandError> (*BuildInputSchema)(const TypeRegistry*);
std::expected<FJsonValue, CommandError> (*BuildResultSchema)(const TypeRegistry*);
```

注册表对应的查询入口是 `Find`、`All`、`ListJson`、`HelpJson` 和 `InvokeJson`。`ListJson` 返回摘要数组，`HelpJson` 返回帮助对象，二者都不包裹成功信封。成功和失败信封仍是 `schemaVersion`、`ok`，以及 `result` 或 `error.code` / `error.message` / 可选的 `error.parameter`。信封改由 `FJsonValue` 构造，对象键按字典序输出；键集合和退出码 0/1/2/3/4/5 的含义不变。帮助里的 `resultSchema.type` 对结构化结果保持为 `json`，完整模式由 `BuildResultSchema` 提供。

## 生成后的注册与发布

1. **生成目标级注册单元。** `AgentHeaderTool` 为同一目标生成反射记录、CLI 描述和相应的调用适配函数。目标的 `.reflection.generated.cpp` 提供类型注册入口 `RegisterAssetToolsTypes(TypeRegistry&)`，有命令时另生成 `RegisterAssetToolsCLI(CommandRegistry&)`。生成器在可见的输入范围内检查重复命令键、重复选项、保留选项和不支持的签名；这些规则由 `CliValidator` 在纯内存 IR 上判断，单次扫描报告全部独立错误，诊断格式为 `file:line:col: error [AHT2xxx]: ...`。没有对象参数的生成 CLI 回调不命名未使用的 `Context` 形参，避免 `-Wunused-parameter`。委托别名通过 `AGENT_DELEGATE` 单独进入 Interop 注册表，不接受 `CLIImport`，不改变 CLI 命令表。
2. **宿主显式汇总。** 宿主在 CLI 开始接受请求前，直接调用所启用模块的注册入口，收集到宿主自己的注册表中。静态库由这条显式符号引用拉入链接。注册时机有明确的宿主入口，无需依赖静态对象初始化顺序。
3. **整批校验并发布。** 生成的 CLI 注册入口先构造 `std::vector<AgentEngine::Command>`，再调用一次 `CommandRegistry::Add(std::span<const Command>)`。该重载把已有表和本批条目放入待发布表，检查批内及跨目标重复键；全部通过后才替换查询表。任一冲突都会返回带两个来源的错误，注册表保持不变，不会留下只注册了一部分的命令。
4. **运行时使用同一份表。** 初始化结束后查询表保持只读。按键建立索引用于查找，列举视图按分类、命令名稳定排序。列举、帮助和调用均访问已发布的同一份表。当前没有运行中增删模块或刷新表的接口。

如果宿主的 CLI 进程只是转发给已运行的编辑器或引擎实例，列举、帮助和调用都应面向该实例的注册表，确保查到的命令运行在同一目标上。会话选择和进程间传输由宿主接入设计确定。

## Agent 如何列举、查帮助和调用

下面的 `app` 代表宿主公开的可执行入口。`--json` 请求机器可读输出，适用于 Agent。人类可省略它以获取文本帮助或结果。例子中的分类和命令名沿用 [函数标记示例](Reflection.md#函数标记和注释)。

### 1. 列举命令

```bash
app commands list --json
app commands list --category asset --json
```

列举结果包含命令键和简述。调用方可用 `--category` 缩小范围，未匹配到条目时返回空数组。示例返回如下。

```json
{
  "schemaVersion": 1,
  "ok": true,
  "result": [
    {
      "category": "asset",
      "name": "import",
      "summary": "将资源导入到目标位置。"
    }
  ]
}
```

### 2. 读取某个命令的帮助

```bash
app commands help asset import --json
```

帮助返回完整多行说明、参数和结果结构，Agent 可用它构造调用。`schemaVersion` 用于区分机器接口版本。

```json
{
  "schemaVersion": 1,
  "ok": true,
  "result": {
    "category": "asset",
    "name": "import",
    "description": "将资源导入到目标位置。\n目标位置遵循当前项目的资源目录规则。",
    "parameters": [
      {"flag": "--asset", "parameter": "Asset", "type": "string", "format": "asset-id", "required": true},
      {"flag": "--to", "parameter": "To", "type": "string", "required": false, "default": "Project Assets, Imported"},
      {"flag": "--mode", "parameter": "Mode", "type": "string", "required": false, "default": "Texture", "enum": ["Texture", "Mesh"]},
      {"flag": "--retries", "parameter": "Retries", "type": "integer", "required": false, "default": "3"}
    ],
    "resultSchema": {"type": "string"}
  }
}
```

### 3. 提交参数并读取结果

```bash
app asset import --asset textures/brick --json
app asset import --asset textures/brick --to "Project Assets, Imported" --mode Mesh --retries 5 --json
```

第一条命令省略 `--to`、`--mode` 和 `--retries`，运行时使用 `CLIDefault`。Agent 如果使用进程调用工具，应将每个命令词、选项和值作为独立的参数传给宿主，例如 `Project Assets, Imported` 是一个参数。分派器解析命令键和选项，然后执行参数校验、原生类型转换和原生调用，最后适配返回值。JSON 模式下 stdout 只输出一条 JSON 响应，日志和调试信息走 stderr。

```json
{"schemaVersion":1,"ok":true,"result":"textures/brick -> Project Assets, Imported"}
```

缺少参数时可以返回如下错误。Agent 可根据稳定的 `error.code` 和 `error.parameter` 补齐输入。错误的 `message` 面向阅读，可以调整措辞。

```json
{
  "schemaVersion": 1,
  "ok": false,
  "error": {
    "code": "MISSING_PARAMETER",
    "parameter": "--asset",
    "message": "Missing required option"
  }
}
```

进程退出码如下。未知命令包括帮助或调用时查不到命令键。

| 退出码 | 含义 | 错误码示例 |
| --- | --- | --- |
| `0` | 成功 | 无 |
| `1` | 宿主通信或其他内部故障 | `HOST_UNAVAILABLE` 等宿主自定义错误 |
| `2` | 命令行语法或参数不符合约定 | `INVALID_USAGE`、`MISSING_PARAMETER`、`UNKNOWN_OPTION`、`DUPLICATE_PARAMETER` |
| `3` | 未找到命令 | `UNKNOWN_COMMAND` |
| `4` | 参数值无法转换、无法解析为宿主对象或远程输入超限 | `INVALID_VALUE`、`OBJECT_NOT_FOUND`、`INPUT_TOO_LARGE` |
| `5` | 命令进入业务调用后报告失败 | `COMMAND_FAILED` |

`INVALID_VALUE` 覆盖整数、数值、布尔和枚举等转换失败；`OBJECT_NOT_FOUND` 覆盖 `ObjectResolver<T>::Resolve` 未找到对象。两者都携带对应选项名。远程 CLI 在原始 stdin 超过 16 MiB，或按 JSON 字符串封装后的请求帧超过 16 MiB 时返回 `INPUT_TOO_LARGE`（退出码 4），而不是 `HOST_UNAVAILABLE`；JSON 模式写入错误信封，文本模式写入 stderr。客户端在发送任何字节前判定帧超限时不会关闭已有连接，调用方缩小输入后可以继续复用同一客户端。`std::expected<T, std::string>` 的错误映射为 `COMMAND_FAILED`，不要求带参数名。为兼容旧宿主，`CommandError` 未设置 `Kind` 但带有选项名时，仍按 `OBJECT_NOT_FOUND`（退出码 4）处理；新代码应显式设置 `CommandErrorKind`。

### Skill 的配合方式

开发者编写的 Skill 记录宿主入口、如何选择目标实例、业务场景和命令组合示例。Agent 先根据任务列举相关分类，再对选中的命令查帮助，最后按该实例返回的参数约定发起调用。查询表是当前构建可调用命令及其签名的来源。Skill 可以解释用途和工作流，避免把整个命令表复制进文档后逐渐过时。
