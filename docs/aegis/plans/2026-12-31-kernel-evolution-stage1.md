# AgentEngine 内核深化演进 Stage 1（选项 E）实施计划

日期：2026-12-31

基线：`main` @ `29b337a`，工作区在计划写入前干净。

Aegis Visibility：生成器同时拥有 C# 源码扫描、反射/CLI/TS 语义校验和四类产物，任何一次拆分都会影响全部生成目标与 17 项 CTest；先把模块边界、诊断码和字节级兼容写成计划，再按可编译的小步推进。

## Goal

把 `Programs/ReflectionCodeGen` 从 6 个文件、4,473 行的静态大类重构为可独立测试的流水线，并为后续 D1/D2/D3 留下稳定接口：

1. `Diagnostics` 统一收集、分级和格式化诊断；单次扫描报告全部错误；稳定码 `AHT1xxx`（解析/前端）、`AHT2xxx`（反射/CLI）、`AHT3xxx`（TS）。
2. `Frontend` 拆出 `DocCommentParser`、`MacroAttributeParser`、`CppHeaderScanner`；扫描器只负责提取声明、源码位置和类型事实，不承担 TS 业务校验。
3. `Model` 成为唯一不可变 IR，覆盖反射、CLI、TS，并预留 Delegate/Async 节点。
4. `Validation` 拆出不依赖 libclang 的 `ReflectionValidator`、`CliValidator`、`TypeScriptValidator`。
5. `Emission` 拆出 `CppBodyEmitter`、`CppReflectionEmitter`、`CliEmitter`、`TsDeclarationEmitter`、`TsBootstrapEmitter`、`TsAdapterEmitter`。
6. 新增 `Programs/ReflectionCodeGen.Tests` 纯 C# 单测；`AgentHeaderTool` 按头文件并发扫描、按输入序归并，`--timing` 输出阶段耗时。
7. `-Wall -Wextra` 干净构建并纳入 CI 常态门槛；建立并复测 TypeScript 性能基线，优化 N-API 热路径。

完成判据：

- 既有 17 项 CTest 在 Debug / Release / ASan+UBSan 下全部通过；提供 Node 头文件和 tsc 入口时 TS 验收（含 NodeNext 声明）也通过。
- 新增 C# 单测覆盖宏解析、注释提取、诊断码、多错误收集、语义校验和代码发射，`dotnet test` 全绿。
- 同一组多入口头文件重复运行生成器，全部产物逐字节一致；多错误头文件在一次运行中报告全部独立错误。
- 干净构建日志无 `warning:`；`AGENT_ENABLE_WARNINGS=ON` 成为标准验证门槛。
- 生成产物（`.reflection.generated.cpp`、`.generated.h`、`.d.ts`、`.d.mts`、`.mjs`、`.ts.generated.cpp`）在重构前后逐字节一致；只有 stderr 诊断格式按本计划增强。
- benchmark 有改动前后各三次实测记录；对 Proxy/Convert 热路径的优化只报告实测到的变化。

## 现状与依据

已检查的代码与证据：

- `Programs/ReflectionCodeGen`：`Scanner.cs`（916 行）、`Types.cs`（335）、`TypeScriptScanner.cs`（1,054）、`TypeScriptGenerator.cs`（1,441）、`Generator.cs`（353）、`TypeScriptModels.cs`（138）。扫描、校验、发射和 `Console.Error` 诊断混在静态类里；`Scanner.Scan` 遇到首个错误返回 `null`，`Program.Main` 随即退出。
- `Programs/AgentHeaderTool/Program.cs`：串行遍历 `Headers`，每个头调用 `Scanner.Scan`，随后按输入顺序合并；输出发布、depfile、`.headers` 清单清理都在 `Main`。
- `Programs/AgentHeaderTool/AgentHeaderTool.csproj` 直接 `Compile Include="../ReflectionCodeGen/*.cs"`；没有独立类库和测试工程。
- `CMake/Reflection.cmake` 通过 `agent_enable_reflection` 生成反射/TS 产物；`Programs/AgentHeaderTool/CMakeLists.txt` 的 `DEPENDS` 逐文件列出源码。
- `Source/Runtime/Interop/NAPI/`：`Proxy.cpp` 每次回派都构造 `std::string`、查 `Constructors` 映射并取 `prototype`；`Convert.cpp` 的 `ConvertArguments` 在成功路径也为每个实参构造 `"argument " + Name`，容器/结构体转换还会为每个元素构造下标记上下文；`Common.cpp` 的 `GetProperty`/`SetProperty`/`HasOwn` 每次构造 `std::string`。
- 现有 17 项 CTest（`ctest --preset debug -N`）：Version、FirstScan、CLI、Types、BuildScenarios、Dynamic、Lifetime、Collections、CommandRegistry、HostIntegration、Overload.value/reference、TypeScriptScan、TypeScript、TypeScriptGC、TypeScriptWorkers、TypeScriptDeclarations。
- 本机工具链：.NET 10.0.404、Node v24.22.3、CMake 4.5.2、Ninja、Clang/GCC；Node 头文件与 tsc 位于 `build/node/node-v24.22.3/include/node` 与 `build/node/typescript/package/lib/tsc.js`；NuGet 缓存有 MSTest 4.2.1 与 Microsoft.NET.Test.Sdk 18.4.0。
- 历史警告证据：`build/bench/warnings-build-2.log` 无 `warning:`，`build/bench/warnings-build.log` 曾有 129 条；本计划仍要求从干净目录重新验证，不能沿用旧日志作为结论。
- 性能参考基线（`build/bench/before-*.json` 三次中位数，Release，Node 24）：scalar 130.5ns、method 235.9ns、property 113.1ns、constructDispose 954.5ns、callNative 254.0ns、callProxyFallback 594.7ns、callProxyOverride 765.2ns、vector16 2,897.1ns、vector256 39,639.2ns、map16 10,351.5ns。该基线来自旧工作区，Stage 1 开始时会在当前 Release 构建上重测。

## Architecture

目标流水线（依赖方向自上而下，箭头表示数据流）：

```text
AgentHeaderTool
  ├─ 解析参数、虚拟头、发布输出（OutputPublisher）
  └─ GenerationPipeline
       ├─ Frontend: CppHeaderScanner（每头独立 CXIndex）
       │    ├─ DocCommentParser
       │    ├─ MacroAttributeParser
       │    └─ TypeClassifier（C++ → 反射/TS 类型事实）
       ├─ Model: 不可变 FModule（反射 + CLI + TS + 预留节点）
       ├─ Validation: ReflectionValidator / CliValidator / TypeScriptValidator
       ├─ Model: TypeScriptModuleResolver（引用解析、访问器函数展开）
       └─ Emission: CppBodyEmitter / CppReflectionEmitter / CliEmitter
                     TsDeclarationEmitter / TsBootstrapEmitter / TsAdapterEmitter
```

### 所有者与文件

| 目录/文件 | 所有者职责 |
| --- | --- |
| `Diagnostics/Diagnostic.cs` | `DiagnosticSeverity`、`SourceLocation`、`Diagnostic` 记录；统一 `file:line:col: error [AHTxxxx]: message` 格式 |
| `Diagnostics/DiagnosticBag.cs` | 收集、合并、排序、查询错误、输出到 `TextWriter`；不直接写 `Console` |
| `Diagnostics/DiagnosticCodes.cs` | 稳定码常量和分组说明；只追加不复用 |
| `Frontend/DocCommentParser.cs` | 从标记前源码提取文档正文，保留现有 `/** */`、`///`、`@param` 截断和相邻性规则 |
| `Frontend/MacroAttributeParser.cs` | 宏参数分词、重复项、选项语法、`TSName`/`CLIName` 值语法；不做 TS/CLI 业务规则 |
| `Frontend/CppHeaderScanner.cs` | libclang 翻译单元、标记与声明匹配、反射/CLI/TS 原始声明与类型事实；每个请求独立 `CXIndex`，不共享可变状态 |
| `Frontend/CppHeaderScanner.Reflection.cs` | 反射类型、成员、构造、枚举、CLI 声明提取（partial） |
| `Frontend/CppHeaderScanner.TypeScript.cs` | TS 类型、成员、函数、静态值提取和类型映射（partial） |
| `Frontend/CppHeaderScanner.Types.cs` | 类型分类、默认值字面量、偏移匹配等扫描辅助（partial） |
| `Model/AnnotationOptions.cs` | `FAnnotationOptions` 原始选项，不带校验结论 |
| `Model/ReflectionModel.cs` | `FReflectedType`、`FMethod`、`FConstructor`、`FCommand`、`FParameter`、`FResult` 等不可变 IR |
| `Model/TypeScriptModel.cs` | `FSType`、`FSTSProperty`、`FSTSMethod`、`FSTSConstructor`、`FSTSStaticValue`、`FSTSType`、`FSTSFunction`、`FSTypeScriptModule` |
| `Model/DeclarationFacts.cs` | `AccessKind`、`ExceptionSpec`、`TypeFacts`、`MethodFacts`、`ConstructorFacts`、`PropertyFacts` 等校验事实 |
| `Model/ModuleModel.cs` | `FModule` 根模型（模块名、头文件、命令、反射类型、TS 模块、预留 Delegate/Async） |
| `Model/TypeScriptModuleResolver.cs` | 纯函数：解析 TS 引用、展开可写静态值的 Get/Set 访问器函数，返回新模型 |
| `Model/DelegateModel.cs`、`Model/AsyncModel.cs` | Stage 2/3 预留节点；Stage 1 不填充，不生成产物 |
| `Validation/ReflectionValidator.cs` | 反射语义：重复类型、声明/宏不匹配、`AGENT_GENERATED_BODY`、重载默认值字面量、成员访问与限定符规则 |
| `Validation/CliValidator.cs` | CLI 语义：命令名/分类/接收者、参数与返回值类型、默认值、重复/保留 flag、重复命令 |
| `Validation/TypeScriptValidator.cs` | TS 语义：导出选项组合、标识符、重复/冲突、保留成员名、类型引用、`TSOverride`/`TSSubclassable`/纯虚/异常规范、阶段限制 |
| `Emission/CppBodyEmitter.cs` | 每个 body 头的 `.generated.h` 内容 |
| `Emission/CppReflectionEmitter.cs` | `.reflection.generated.cpp` 的 includes、`TypeAccess`、类型注册；在 `TypeAccess` 内调用 `CliEmitter` 生成私有成员辅助函数 |
| `Emission/CliEmitter.cs` | `Register<Module>CLI` 与命令表片段 |
| `Emission/TsDeclarationEmitter.cs` | `.d.ts` / `.d.mts` 内容 |
| `Emission/TsBootstrapEmitter.cs` | `.mjs` ESM 入口 |
| `Emission/TsAdapterEmitter.cs` | `.ts.generated.cpp`；按类型/代理/转换拆分 partial 文件，不依赖 Node 头 |
| `Pipeline/GenerationPipeline.cs` | 解析后的生成请求 → 并行扫描 → 归并 → 校验 → 模型解析 → 发射 → 输出集合；持有 `IHeaderScanner` 接缝 |
| `Programs/AgentHeaderTool/Program.cs` | 参数解析、`GenerationRequest` 构造、诊断输出、退出码 |
| `Programs/AgentHeaderTool/OutputPublisher.cs` | 原子发布、depfile、`.headers` 清单和旧生成头清理 |
| `Programs/ReflectionCodeGen/ReflectionCodeGen.csproj` | 类库工程；供 AgentHeaderTool 与测试引用 |
| `Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj` | MSTest 单测工程；引用类库，不启动 libclang |

命名空间保持 `AgentEngine.ReflectionCodeGen` 一个根，子目录表达所有权，避免为搬迁制造大量 using 噪声。类型名沿用现有 `F*` 记录，减少生成代码和测试的认知切换。

### 核心接口

```csharp
internal enum DiagnosticSeverity { Error, Warning, Note }

internal readonly record struct SourceLocation(string File, int Line, int Column)
{
    public override string ToString() => $"{File}:{Line}:{Column}";
}

internal sealed record Diagnostic(
    DiagnosticSeverity Severity, string Code, SourceLocation? Location, string Message);

internal sealed class DiagnosticBag
{
    public IReadOnlyList<Diagnostic> Items { get; }
    public bool HasErrors { get; }
    public void Error(string code, SourceLocation? location, string message);
    public void Warning(string code, SourceLocation? location, string message);
    public void Note(string code, SourceLocation? location, string message);
    public void AddRange(DiagnosticBag other);
    public void WriteTo(TextWriter writer); // 排序后输出，确定且不碰 Console
}

internal sealed record HeaderScanRequest(
    string Header, string[] Flags, CXUnsavedFile[] Overlay, string? Body);

internal sealed record HeaderScanResult(
    string Header,
    ImmutableArray<FCommand> Commands,
    ImmutableArray<FReflectedType> Types,
    ImmutableArray<FSTSType> TypeScriptTypes,
    ImmutableArray<FSTSFunction> TypeScriptFunctions,
    ImmutableArray<FSTSStaticValue> TypeScriptStaticValues,
    ImmutableArray<string> Dependencies,
    ImmutableArray<Diagnostic> Diagnostics);

internal interface IHeaderScanner
{
    HeaderScanResult Scan(HeaderScanRequest request);
}

internal static class CppHeaderScanner
{
    public static HeaderScanResult Scan(HeaderScanRequest request);
}

internal static class ReflectionValidator
{
    public static void Validate(FModule module, DiagnosticBag diagnostics);
}

internal static class CliValidator
{
    public static void Validate(FModule module, DiagnosticBag diagnostics);
}

internal static class TypeScriptValidator
{
    public static void Validate(FModule module, DiagnosticBag diagnostics);
}

internal sealed record GenerationRequest(
    string Module, string SourceRoot, ImmutableArray<HeaderInput> Headers,
    string? Output, string? TypeScriptDirectory, bool Timing);

internal sealed record GenerationResult(
    ImmutableArray<Diagnostic> Diagnostics,
    ImmutableDictionary<string, string> Outputs,
    TimingReport Timing);

internal sealed class GenerationPipeline
{
    public GenerationPipeline(IHeaderScanner scanner);
    public GenerationResult Run(GenerationRequest request);
}
```

说明：

- `DiagnosticBag` 是唯一诊断出口。扫描、校验、发射阶段只记录，不直接 `Console.Error.WriteLine`，也不通过返回 `null` 隐式中断。
- `SourceLocation` 对扫描器诊断保留真实列号；对只有 `Origin` 字符串的纯内存校验，使用 `file:line:1`，模型后续可补列号。
- `GenerationPipeline` 通过 `IHeaderScanner` 注入扫描器，C# 单测用假扫描器验证并发、归并顺序和确定性，不加载 libclang。
- 生成代码中的 `Command.Origin` 仍保持 `file:line` 字符串，不改成诊断位置对象，避免改变 CLI 帮助契约。
- 发射器只读模型；任何解析/展开（TS 引用解析、静态值访问器函数）在 `TypeScriptModuleResolver` 里生成新模型，发射器不再修改输入。

### 诊断码

码位按域分组，统一格式 `file:line:col: error [AHTxxxx]: message`；无文件位置的工具参数错误用 `AgentHeaderTool: error [AHTxxxx]: message`。输出顺序：文件路径 ordinal、行、列、同位置插入顺序；并行扫描先按输入头序合并，再排序。任何 `Error` 使退出码为 1 且不发布任何产物；`Warning`/`Note` 不改变退出码。

| 范围 | 主要所有者 | 代表码（实现时在 `DiagnosticCodes` 中登记全部站点） |
| --- | --- | --- |
| `AHT1xxx` | 参数、文件、libclang、宏语法 | `AHT1001` 参数缺失/未知，`AHT1002` 头文件不存在，`AHT1003` libclang 解析错误，`AHT1004` 宏选项格式错误，`AHT1005` 未知选项，`AHT1006` 重复选项，`AHT1007` 标记后缺少声明，`AHT1008` body 头不是最后包含，`AHT1009` 宏与声明种类不匹配，`AHT1010` 重复/缺失 `AGENT_GENERATED_BODY` |
| `AHT2xxx` | 反射/CLI 语义 | `AHT2001` 重复命令，`AHT2002` 重复/保留 CLI flag，`AHT2003` 非法 CLI 默认值，`AHT2004` 不支持的 CLI 参数/返回值，`AHT2005` CLI 选项/接收者规则，`AHT2006` 成员限定符/重载默认值规则，`AHT2007` 重复反射类型 |
| `AHT3xxx` | TS 语义 | `AHT3001` 非法 TS 标识符/命名空间，`AHT3002` 重复 TS 导出，`AHT3003` 保留成员名，`AHT3004` 不支持的 TS 类型/签名，`AHT3005` `TSOverride`/`TSSubclassable`/纯虚/异常规范规则，`AHT3006` 导出冲突或引用未注册类型，`AHT3007` 重复原生 TS 类型/成员，`AHT3008` TS 默认值/参数规则，`AHT3009` TS 选项组合规则 |

规则：

- 码一旦发布不复用；新增诊断追加新码。`DiagnosticCodes` 中的注释写清触发条件和所有者。
- 原有消息正文尽量保留（测试已按 `duplicate`、`TSRead`、`identifier|TSName`、`noexcept|non-throwing` 等片段匹配），只增加严重级别、码和列号。
- 单次扫描的收集粒度是“最小可跳过单元”：选项 → 标记 → 成员 → 头文件。宏选项坏掉跳过该标记；成员坏掉跳过该成员；头文件缺失或 libclang 无法解析跳过该头，继续其余头；校验器不因首个错误停止。
- 前端已报错的节点，校验器不再重复报同一条件；缺失引用只在对应声明成功构建时检查，避免级联噪声。

### Frontend / Model / Validation 边界

- `MacroAttributeParser` 只识别已知选项、拆分值和检测重复/语法；`TSExport` 适用范围、`TSReadOnly`/`TSReadWrite` 互斥、`TSName` 是否为合法 TS 标识符、`CLIImport` 与 CLI 选项归属等规则在 `TypeScriptValidator`/`CliValidator` 中判断。
- `CppHeaderScanner` 只把 libclang 事实（种类、名称、签名、访问级别、virtual/final/pure、异常规范、是否聚合、是否有删除/私有析构、默认值文本、源码位置、文档正文）写入 IR；不决定“阶段二不支持这个签名”“TSOverride 必须虚函数”等业务结论。
- `ReflectionValidator` 不再依赖 libclang：重复类型、`AGENT_GENERATED_BODY` 约束、派生类 body、私有成员前置 body、重载默认值必须是可重放字面量、反射方法的右值/volatile 限制等由 IR 事实判断。
- `CliValidator` 处理命令分类/名称、flag 冲突、`--json` 保留、默认值按目标类型范围校验、参数/返回值类型支持集、成员接收者规则。
- `TypeScriptValidator` 承接当前 `TypeScriptScanner` 中所有 `return Error` 业务检查和 `ValidateTypeScriptModule` 的导出校验，包括 `TSOverride` 异常规范、`TSSubclassable` 构造/纯虚/析构/`final`、容器与 `std::unique_ptr`/`std::expected` 阶段限制、保留成员名、重复导出/成员/类型、只读视图冲突。
- 类型映射（`ClassifyTSType`）仍在前端完成，因为它需要 `CXType` 的大小、模板实参和记录类型；不支持的 C++ 类型产生 `AHT3xxx` 前端诊断。它是“能否建模”的问题，不是跨实体业务校验。
- `FAnnotationOptions` 只保存解析出的原始布尔/字符串/选项列表；不在模型里保存“已校验”状态。

### 不可变 IR 与预留节点

- 所有列表字段改为 `ImmutableArray<T>`；构造阶段使用前端私有 builder，完成后 `ToImmutable()`。验证和发射只读。
- `FSTSType.Properties/Methods/Constructors/StaticValues` 不再可变；`AllStaticValues` 改为计算属性。
- `TypeScriptModuleResolver.Resolve` 返回新的 `FSTypeScriptModule`：解析命名空间相对引用、`ReadOnly` 视图名、容器/optional/数组 TS 拼写，并把可写全局静态值的 Get/Set 访问器函数加入函数列表。发射器只消费解析后的模型。
- `FModule` 预留 `ImmutableArray<FDelegateModel> Delegates` 和 `FAsyncOptions Async`（默认空/关闭）。Stage 1 不扫描、不校验、不发射它们；Stage 2/3 只扩展节点和对应校验器，不改流水线骨架。

### 并行扫描与确定性

- `GenerationPipeline` 对输入头数组使用 `Parallel.For`，`MaxDegreeOfParallelism` 默认 `Environment.ProcessorCount`（至少 1），每个 `CppHeaderScanner.Scan` 创建自己的 `CXIndex` 和 `CXTranslationUnit`。不共享 `HashSet`、`List`、`DiagnosticBag` 或 `Console`。
- 每个头返回独立 `HeaderScanResult`；结果按输入下标放入数组，再按 0..N-1 顺序合并命令、类型、TS 类型/函数/静态值、依赖和诊断。重复命令/类型等跨头校验在合并后的 IR 上做，保证诊断顺序不依赖调度。
- `CXUnsavedFile` 虚拟头数组在并行扫描期间只读，且在所有扫描完成前不释放；`Body` 路径只读。
- 输出字典按模块/头顺序构造；`.reflection.generated.cpp` 中的类型顺序、命令排序、TS 声明顺序都沿用现有输入顺序和 ordinal 排序规则。
- `--timing` 只写 stderr，格式固定为一行：
  `AgentHeaderTool: timing: headers=<N> workers=<N> scan=<ms> merge=<ms> validate=<ms> emit=<ms> publish=<ms> total=<ms>`
  需要时在后续行按输入顺序追加 `header <index> <path> <ms>`；不得写 stdout，不得影响生成产物。scan 阶段记录墙钟时间，per-header 时间只用于诊断。
- 既有 `--out` 输出、depfile、`.headers` 清单、原子替换和“内容不变不重写”的发布语义保持不变。

### N-API 热路径优化（测量驱动）

已知不必要的分配/查询：

1. `Convert.cpp` 的 `ConvertArguments`：成功路径也为每个实参构造 `std::to_string(I)` 和 `"argument " + Name`。改为先调用无上下文转换，只在抛出 `INVALID_VALUE`/`DISPOSED_OBJECT` 时按参数名补前缀；保留现有错误文本。
2. `Convert.cpp` 的容器/结构体转换：`"[" + std::to_string(Index) + "]"`、`"field " + ...` 等上下文在成功路径每个元素构造。改为惰性构造或只在错误处理路径构造；不改变错误文本。
3. `Common.cpp` 的 `HasOwn`/`GetProperty`/`SetProperty` 和 `Proxy.cpp` 的 `GetNamedPropertySafe`：`std::string(Name)` 每次分配。增加“已以 NUL 结尾的 string_view 直接取 `data()`”的快路径，非 NUL 结尾才回退到局部 `std::string`；注意生命周期只在调用期间。
4. `Proxy.cpp`：`ProxyContext` 缓存基类原型 `napi_ref`（创建时建立，`DestroyProxyContext` 释放），避免每次 `BasePrototype` 查 `Constructors` 映射并取 `prototype`；去掉 `const std::string Key(Name)`；`ProxyInvoke` 的参数 `napi_value` 使用小数组内联、超出再 `vector`；按 profiling 决定是否缓存 `FindExportMethod` 结果。
5. 候选后续项（先测量再决定）：`WrapObject` 的 `std::map` 身份表、`IsInstanceOf`/`ArrayFrom`/`NewGlobalInstance` 每次取全局构造器。

验证：先跑三次 Release benchmark 记录基线；每项优化后跑 TS 全部验收（Node/GC/Workers/Declarations）和 ASan+UBSan；再跑三次 benchmark，报告中位数与原始 JSON 路径。只接受可重复的改善，避免把噪声写成收益。

## Tech Stack

现有 C++23、libclang/ClangSharp 23.1.5、N-API、Node 内置测试、CMake/CTest、.NET 10 SDK、MSTest 4.2.1。不新增运行时依赖；C# 测试只用本机 NuGet 缓存中的 MSTest/Test SDK。QuickJS 不属于 Stage 1。

## Baseline / Authority Refs

- 当前提交 `29b337a`；`git status --short` 在计划写入前为空。
- [Docs/Design.md](Docs/Design.md)：模块边界与 TypeScript 阶段一～三现状；当前“跨线程、其他 JS 宿主、接口或委托宏”仍列为待后续讨论，Stage 1 不改变这些范围。
- [Docs/SystemDesign/ReflectionBuild.md](Docs/SystemDesign/ReflectionBuild.md)：生成头位置、扫描与生成、TypeScript 模块构建、验收场景。
- [Docs/SystemDesign/ReflectionTypeScript.md](Docs/SystemDesign/ReflectionTypeScript.md)：导出声明、类型映射、调用与线程模型、运行时热路径、错误传递、生成产物与构建接入、实施阶段。
- [Docs/SystemDesign/Reflection.md](Docs/SystemDesign/Reflection.md)：基础反射宏、函数标记与注释、当前范围。
- [Docs/SystemDesign/ReflectionCLI.md](Docs/SystemDesign/ReflectionCLI.md)：查询表、参数/结果描述、CLI 默认值、成员方法、注册与发布；生成期诊断增强不得改变命令表字段和运行期错误码。
- 代码所有者：`Programs/ReflectionCodeGen/*.cs`、`Programs/AgentHeaderTool/Program.cs`、`Programs/AgentHeaderTool/CMakeLists.txt`、`CMake/Reflection.cmake`、`Source/Runtime/Interop/NAPI/{Common,Convert,Objects,Proxy}.cpp`、`Source/Runtime/Interop/NAPI.cpp`、`Source/Tests/TypeScript/benchmark.mjs`。
- 测试基线：`Source/Tests/CMakeLists.txt` 与 `Source/Tests/TypeScript/CMakeLists.txt` 的 17 项 CTest；`Source/Tests/TypeScript/CheckScan.cmake` 的错误片段断言；`Source/Tests/Build/Scenarios.cmake` 的生成文件时间戳/恢复/嵌入验证。
- 警告基线：历史日志 `build/bench/warnings-build-2.log` 为 0 条，但必须重新干净构建确认；`build/bench/warnings-build.log` 记录过 129 条，说明门槛需要固化。

## Compatibility Boundary

- CLI 运行期契约不变：命令表字段、`Origin` 文本（`file:line`）、参数/返回类型、错误码、JSON 输出和退出码保持不变；只有生成器 stderr 诊断格式、错误收集数量和新增 `--timing` 变化。
- 生成产物字节级兼容：`.generated.h`、`.reflection.generated.cpp`、`.d.ts`、`.d.mts`、`.mjs`、`.ts.generated.cpp` 在相同输入和相同参数下与重构前一致。TS 阶段一～三的类型、拒绝项、错误码和生成 API 不变。
- 生成代码继续只包含 `<AgentEngine/Interop/Registry.h>` 等公共头；`Registry.h` 与 `*.ts.generated.cpp` 不依赖 `<node_api.h>` 或具体 JS 引擎头。N-API 适配仍留在 `Source/Runtime/Interop/NAPI/`。
- 反射宏语法、`AGENT_GENERATED_BODY` 位置、`agent_enable_reflection` / `agent_add_typescript_module` 的 CMake 用法不变；`AGENT_HOST_TOOL`、`AGENT_HOST_TOOL_RUNNER`、`--header/--body/--module/--out/--ts-dir/--virtual-header/--` 语义不变。
- 17 项既有 CTest 全部保留；新增 C# 测试和生成器集成场景不替换既有验收。
- `AGENT_ENABLE_WARNINGS=ON` 只影响顶层构建，作为子目录嵌入时仍被忽略；不引入 `-Werror` 强制宿主编译失败。

## TDD Route

- Mode: off
- Decision: skipped
- Authority: 会话 Aegis TDD 配置为 off；用户要求新增测试并执行验证矩阵，但没有要求先写失败测试的严格 TDD 流程。
- Test posture: 每个模块拆分先写/补对应的纯 C# 断言和生成器集成断言，再实现到通过；不制造 RED/GREEN 仪式。
- Verification: `dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release`；生成器集成用 `Source/Tests/Build/GeneratorScenarios.cmake`（新增）；现有 CTest 全部保留。

## Change Necessity

只改文档不能把 4,473 行静态大类变成可单测的流水线，也不能让首个错误之后的独立错误进入诊断，或让多入口扫描脱离串行。最小代码边界是：`Programs/ReflectionCodeGen` 的目录/工程拆分与流水线、`Programs/AgentHeaderTool` 的请求/发布薄层、`Source/Tests` 的生成器验收、`Source/Runtime/Interop/NAPI` 的热路径、以及 CI/预设的警告门槛。生成产物格式本身不变，因此不需要改 `Registry.h`、反射运行时或 TypeScript 生成 API。

## Ripple Signal Triage

- 规范所有者：诊断由 `DiagnosticBag`/`DiagnosticCodes` 拥有；扫描事实由 `CppHeaderScanner` 拥有；语义结论由三个 validator 拥有；产物内容由各 emitter 拥有；TS 引用解析由 `TypeScriptModuleResolver` 拥有。删除旧的 `Console.Error` 站点、`Scanner` 内联校验和 `TypeScriptGenerator` 内可变解析，不保留第二套 owner。
- 下游消费者：`AgentHeaderTool` 的 stdout JSON（scan-only）、生成文件、CMake 构建依赖、17 项 CTest、CLI 帮助中的 `Origin`、TS 错误消息。所有消费者通过模型/诊断/发射器读取，不直接解析旧静态类内部状态。
- 契约风险：诊断文本片段被 `CheckScan.cmake` 匹配；生成文件顺序被 `Scenarios.cmake` 和 TS 测试依赖；`Program.Main` 的发布顺序/原子性被构建场景依赖。每步都跑字节对比和既有 CTest。
- 不新增兼容分支：旧 `Scanner`/`Generator`/`TypeScriptGenerator` 文件在替换完成后删除，不保留转发包装或两套扫描路径；`ReadOnly` 旧别名属于已有兼容面，保留但不新增警告。

## Requirement Ready Check

需求来自用户给出的 Stage 1 条目与验收标准，以及仓库现有设计文档。场景完整：流水线拆分、诊断格式/码/多错误、C# 单测、警告清零、并行扫描确定性、`--timing`、benchmark 与 N-API 热路径。没有需要用户先决定的范围缺口；Node 头文件与 tsc 路径已在本机可用，MSTest 包在缓存中，若 restore 失败会作为环境阻塞报告而不是静默跳过。

## Plan Pressure Test

- 模块拆分按“数据所有权”而不是按文件行数切：前端只产事实，validator 只判规则，resolver 只做纯变换，emitter 只读模型。这样 C# 单测不依赖 libclang，后续 Delegate/Async 只扩模型与校验，不重排流水线。
- 字节级产物对比是这次重构的硬回归闸门；任何“看起来更干净”但改变生成文本的调整都退回。
- 并行只做头级并行，不引入跨头共享缓存或全局 libclang 状态；确定性通过输入序归并和排序保证。
- 性能只优化已定位的分配/查询，不先改数据结构和所有权语义；每项都有 benchmark 和 sanitizer 证据。
- 现有 C# 工程直接 `Compile Include` 改成 ProjectReference 是必要的工程边界调整；保留 `AGENT_HOST_TOOL` 预构建路径和 `AGENT_TOOL_RUNNER` 启动器契约。

## Tasks

### 1. 工程骨架与 Diagnostics 基础

文件：新增 `Programs/ReflectionCodeGen/ReflectionCodeGen.csproj`、`Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj`、`Programs/ReflectionCodeGen/Diagnostics/{Diagnostic,DiagnosticBag,DiagnosticCodes}.cs`；修改 `Programs/AgentHeaderTool/AgentHeaderTool.csproj`、`Programs/AgentHeaderTool/CMakeLists.txt`；新增 `Programs/ReflectionCodeGen.Tests/DiagnosticsTests.cs`。

最小改动：ReflectionCodeGen 成为 net10.0 类库，`InternalsVisibleTo("ReflectionCodeGen.Tests")`，引用 ClangSharp.Interop；AgentHeaderTool 改为 ProjectReference；CMake 的 DEPENDS 改为 glob 所有 codegen 源码和两个 csproj。实现 `DiagnosticBag`、`SourceLocation`、`DiagnosticCodes` 和格式化/排序；先不改变扫描器输出。

验证：`dotnet build Programs/AgentHeaderTool/AgentHeaderTool.csproj`；`dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj`；`cmake --build --preset debug` 仍通过；单测覆盖三种级别、`file:line:col` 格式、排序、`HasErrors`、空位置格式。

### 2. Frontend 拆分与诊断接入

文件：新增 `Frontend/{DocCommentParser,MacroAttributeParser,CppHeaderScanner,CppHeaderScanner.Reflection,CppHeaderScanner.TypeScript,CppHeaderScanner.Types}.cs`、`Model/{AnnotationOptions,ReflectionModel,TypeScriptModel,DeclarationFacts}.cs`；删除 `Scanner.cs`、`Types.cs`、`TypeScriptScanner.cs`、`TypeScriptModels.cs`；新增/扩展单测 `FrontendTests.cs`。

最小改动：把现有扫描逻辑原样搬入 `CppHeaderScanner` partial；`DocCommentParser` 搬 `GetDocumentation`/`ExtractBlockDocumentation`/字面量跳过；`MacroAttributeParser` 搬 `SplitOptions`/选项解析；模型记录搬到 `Model/`（暂保留可变 List，Task 4 再冻结）；所有 `Console.Error` 和 `Error<T>` 改为向 `DiagnosticBag` 记录并映射到 `DiagnosticCodes`。此步仍可在首个错误后停止，以降低单步风险，但诊断格式和码已生效。

验证：解析器/注释单测；`dotnet build`；重新生成既有 fixture 并与重构前快照逐字节比较；既有 CTest 通过。旧文件删除后确认没有 `Scanner`/`Types` 类型残留引用。

### 3. 多错误收集与纯内存 Validation 拆分

文件：新增 `Validation/{ReflectionValidator,CliValidator,TypeScriptValidator}.cs`、`Model/ModuleModel.cs`；修改 `Frontend/CppHeaderScanner*.cs`、`Model/*`、`Programs/AgentHeaderTool/Program.cs`；新增单测 `ValidationTests.cs`；扩展 `Source/Tests/Build/GeneratorScenarios.cmake` 或新增 `Source/Tests/Build/GeneratorScenarios.cmake`。

最小改动：把反射/CLI/TS 业务检查从扫描器搬到三个 validator；扫描器只填 IR 事实；`DiagnosticBag` 收集全部独立错误，按最小单元跳过；校验器遍历全部节点，不遇错返回；`Program` 在任一 Error 时不发布产物并返回 1。`FModule` 汇总模块名、头文件、命令、反射类型、TS 模块和预留节点。

验证：单测构造多错误 IR，断言所有错误和稳定码；集成场景用含 3 个独立坏标记的头文件断言一次运行输出 3 条 `error [AHT...]` 且不发布输出；既有 17 项 CTest 和生成产物字节对比通过。

### 4. 不可变 IR 与 TypeScript 模型解析

文件：修改 `Model/*.cs`、`Frontend/CppHeaderScanner*.cs`、`Validation/*.cs`；新增 `Model/TypeScriptModuleResolver.cs`、`Model/DelegateModel.cs`、`Model/AsyncModel.cs`、`Model/ModuleBuilder.cs`（如需要）；修改/新增单测 `ModelTests.cs`。

最小改动：列表字段改为 `ImmutableArray<T>`，扫描器用私有 builder 收尾 `ToImmutable()`；`TypeScriptGenerator.ResolveTypeReferences` 和可写静态值访问器展开迁到 `TypeScriptModuleResolver`，返回新模型；`FModule` 暴露空 `Delegates` 和默认 `Async`，Stage 1 不填充。删除生成器中的模型可变操作。

验证：单测验证解析后的 TS 名称、ReadOnly 视图、访问器函数和预留节点默认值；生成产物与快照逐字节一致；既有 CTest 通过。

### 5. Emission 拆分与产物兼容

文件：新增 `Emission/{CppBodyEmitter,CppReflectionEmitter,CliEmitter,TsDeclarationEmitter,TsBootstrapEmitter,TsAdapterEmitter,TsAdapterEmitter.Types,TsAdapterEmitter.Proxies,TsAdapterEmitter.Convert}.cs`；删除 `Generator.cs`、`TypeScriptGenerator.cs`；修改 `Programs/AgentHeaderTool/Program.cs`、`Programs/AgentHeaderTool/OutputPublisher.cs`（新增）；新增单测 `EmissionTests.cs`。

最小改动：按现有输出逐段搬运；`CppReflectionEmitter` 组装 includes/TypeAccess/类型注册，`CliEmitter` 提供 `TypeAccess` 内 helper 片段和 `Register<Module>CLI`；`TsDeclarationEmitter` 生成 `.d.ts`/`.d.mts` 共用文本，`TsBootstrapEmitter` 生成 `.mjs`，`TsAdapterEmitter` 生成 `.ts.generated.cpp`；发射器只读模型，不修改。`OutputPublisher` 接管原子替换、depfile、`.headers` 清单和旧头清理；`Program` 只做参数和退出码。

验证：所有既有 fixture 的六类产物与重构前快照逐字节一致；单测覆盖 body/反射/CLI/声明/引导/适配器输出关键片段，并断言 `.ts.generated.cpp` 不包含 `node_api.h`；既有 CTest 通过。

### 6. Pipeline 并行扫描、`--timing` 与确定性

文件：新增 `Pipeline/GenerationPipeline.cs`（含 `IHeaderScanner`、`GenerationRequest`、`GenerationResult`、`TimingReport`）、`Programs/AgentHeaderTool/OutputPublisher.cs` 调整；修改 `Programs/AgentHeaderTool/Program.cs`；新增单测 `PipelineTests.cs`；新增 `Source/Tests/Build/GeneratorScenarios.cmake` 并接入 `Source/Tests/CMakeLists.txt`。

最小改动：`Program` 解析参数构造请求；`GenerationPipeline` 用 `Parallel.For` 扫描、按输入下标归并、合并诊断并排序、校验、解析、发射；`--timing` 写 stderr；`--out` 发布顺序不变。`IHeaderScanner` 生产实现为 `CppHeaderScanner`，单测注入假扫描器验证并发和归并顺序。

验证：`dotnet test` 的假扫描器测试断言多线程执行、输入序合并、诊断排序和 timing 字段；集成场景用多入口头文件运行两次，`cmp` 全部输出，断言 `--timing` 的 stderr 行和 stdout JSON 仍是合法 JSON；既有 CTest 通过。

### 7. C# 单测补齐与 CTest 接入

文件：`Programs/ReflectionCodeGen.Tests/*.cs`；`Source/Tests/CMakeLists.txt`；`Source/Tests/Build/GeneratorScenarios.cmake`；必要时 `Programs/ReflectionCodeGen/Properties/AssemblyInfo.cs`（若用属性方式暴露 internals）。

最小改动：补齐宏解析、注释提取、诊断码、多错误收集、三个 validator、六个 emitter、resolver、pipeline 的测试；在 `Source/Tests/CMakeLists.txt` 中当 `AgentHeaderTool` 存在且找到 `dotnet` 时注册 `AgentEngine.CodeGenTests`，执行 `dotnet test ... --configuration Release --nologo --artifacts-path <build>/CodeGenTests/artifacts`；新增 `AgentEngine.GeneratorScenarios` 运行 `GeneratorScenarios.cmake`。

验证：`ctest --preset debug -R 'AgentEngine.(CodeGenTests|GeneratorScenarios)' --output-on-failure`；直接运行 `dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo`；既有 17 项全部通过。

### 8. 警告门槛与 CI

文件：`CMakePresets.json`、`Scripts/ci.sh`、`README.md`（Task 10 同步）；按需修复源码警告。

最小改动：在 `debug` 预设（`release`/`asan` 继承）设置 `AGENT_ENABLE_WARNINGS=ON`；`Scripts/ci.sh` 的 configure 也显式传入；用干净目录构建并记录日志。若发现警告，按所有者修复，不添加全局 `-Wno-*` 掩盖。

验证：干净构建 `cmake -S . -B build/stage1-warnings -G Ninja -DCMAKE_BUILD_TYPE=Debug -DAGENT_ENABLE_WARNINGS=ON -DAGENT_NODE_INCLUDE_DIR=... -DAGENT_TSC_EXECUTABLE=...` 后 `cmake --build`，日志 `warning:` 计数为 0；`Scripts/ci.sh` 通过。

### 9. N-API 热路径优化与 benchmark

文件：`Source/Runtime/Interop/NAPI/Common.cpp`、`Proxy.cpp`、`Convert.cpp`（按测量结果可能涉及 `NAPI.cpp`、`Objects.cpp`、`Internal.h`）。

最小改动：按“已知热路径”实施惰性错误上下文、NUL 字符串快路径、Proxy 基类原型缓存和参数内联；保持错误文本、错误码、GC/Worker 生命周期语义。先记录当前 Release 三次 benchmark，再逐项改并复测。

验证：`node --test` 的 TypeScript、TypeScriptGC、TypeScriptWorkers；`AGENT_TSC_EXECUTABLE` 下的 TypeScriptDeclarations；ASan+UBSan 的 TS 测试（Node 用 `LD_PRELOAD`、`ASAN_OPTIONS=detect_leaks=0`）；benchmark 前后各三次 JSON 与中位数；不把未复现的差异写成收益。

### 10. 文档同步

文件：`Docs/Design.md`、`Docs/SystemDesign/ReflectionBuild.md`、`Docs/SystemDesign/ReflectionTypeScript.md`、`Docs/SystemDesign/ReflectionCLI.md`（如契约受影响）、`Docs/SystemDesign/Reflection.md`（如范围描述受影响）、`README.md`。

最小改动：记录新目录/流水线、诊断格式与码、单次扫描多错误语义、并行扫描与 `--timing`、C# 测试与警告门槛、benchmark 基线和优化结果；把 README 的“不是无警告构建声明”替换为实测结论（仅当验证通过）；保持阶段一～三契约描述与生成产物一致。

验证：文档中的命令在干净工作区可执行；文档引用的路径和测试数量与实际一致；不写入未验证的性能数字。

### 11. 全量验证与阶段汇报

执行并记录：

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

taskset -c 13 node --expose-gc Source/Tests/TypeScript/benchmark.mjs build/release/Source/Tests/TypeScript/ts
```

完成判据：以上全部通过；新增 C# 测试与生成器场景通过；干净警告构建 0 条 `warning:`；生成产物与重构前快照逐字节一致；benchmark 有三次前后数据和明确结论。汇报改动摘要、设计决策/偏差、实测命令与结果、遗留边界。

## Risks / Mitigations

- 字节兼容风险：拆分发射器可能改变空白、排序或 include 顺序。每步用重构前生成快照做 `diff -r`，任何差异先修复再继续。
- 多错误收集风险：跳过最小单元可能产生级联错误或遗漏输出。单测覆盖每个 validator 的多错误；集成场景断言错误数量、稳定码和不发布产物；诊断按文件/行/列/插入序排序。
- 并行风险：libclang 线程安全边界、`CXUnsavedFile` 生命周期、共享集合竞争。每头独立 `CXIndex`/TU；请求只读；结果按索引归并；扫描期间不释放虚拟头；用假扫描器单测并发。
- C# 工程风险：ProjectReference 改变输出布局、CMake 依赖遗漏、NuGet restore 失败。CMake 用 glob 依赖全部源码/csproj；先用本机缓存验证；restore 失败按环境阻塞报告。
- 性能风险：缓存 `napi_ref` 引入环境销毁/UAF 风险。缓存只在 `ProxyContext` 生命周期内有效，`DestroyProxyContext` 释放；跑 GC/Worker/ASan+UBSan。
- 诊断格式风险：既有测试按文本片段匹配。保留原消息正文，只加前缀/码/列号；新增集成测试检查格式，不删除旧片段断言。

## Retirement

- 删除 `Programs/ReflectionCodeGen/Scanner.cs`、`Types.cs`、`TypeScriptScanner.cs`、`TypeScriptModels.cs`、`Generator.cs`、`TypeScriptGenerator.cs`；不保留转发类或双扫描路径。
- 删除生成器内所有 `Console.Error.WriteLine` 诊断站点，`DiagnosticBag` 成为唯一诊断出口。
- 删除扫描器内 TS/CLI/反射业务校验，三个 validator 成为唯一规则所有者。
- 删除生成器内对模型的原地解析/访问器展开，`TypeScriptModuleResolver` 成为唯一所有者。
- 旧 `Program.Main` 的串行扫描和发布逻辑迁移到 `GenerationPipeline`/`OutputPublisher` 后删除，不保留两套路径。
- 旧 `AgentHeaderTool.csproj` 的 `Compile Include="../ReflectionCodeGen/*.cs"` 删除，改为 ProjectReference。
- 若某条旧诊断消息必须保留以兼容测试，保留消息正文但由新码和 `DiagnosticBag` 发出；不保留旧 `Error<T>` 辅助方法。

## Execution Route

- Route: inline（生成器重构高度耦合，单人顺序改可避免多写者冲突；C# 单测在接口稳定后随模块补齐）。
- User confirmation required: no。当前范围、验收和基线均已在用户请求中明确；若 QuickJS/Node/tsc 或 NuGet 出现外部环境阻塞，再报告并给出选项。

## 执行结果（2026-12-31）

Stage 1 的 11 项任务已执行完成，验证证据如下：

- C# 单测：`dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo --artifacts-path build/codegen-tests`，31 项通过；CTest `AgentEngine.CodeGenTests` 通过。
- CTest：Debug / Release / ASan+UBSan 各 19 项全部通过（原 17 项 + `AgentEngine.CodeGenTests` + `AgentEngine.GeneratorScenarios`）；`Scripts/ci.sh` 在提供 Node 头文件和 tsc 入口时通过。
- 警告：`build/stage1-warnings` 干净构建日志 0 条 `warning:`；Debug/Release/ASan 构建日志也为 0 条。
- 确定性：`AgentEngine.GeneratorScenarios` 用两个入口头重复生成并逐字节比较 `.reflection.generated.cpp`、`.d.ts`、`.d.mts`、`.mjs`、`.ts.generated.cpp`；多错误头文件一次运行报告 3 条 `AHTxxxx` 诊断；`--timing` 写 stderr 且 scan-only stdout 仍是 JSON。
- 性能：三次 Release benchmark 中位数见根 README；原始数据在 `build/bench/stage1-before-*.json` 与 `stage1-after-*.json`。
- 生成产物：与重构前快照相比只有 4 个文件发生变化，均为警告清理：`AgentHostTests.reflection.generated.cpp`、`AgentCLICommands.reflection.generated.cpp`、`AgentTsFixture.ts.generated.cpp`、`Probe.ts.generated.cpp`。变化是移除 `std::size_t < 0` 的恒假比较和未使用 `Context` 形参名，其余产物逐字节一致。

与计划的偏差和边界：

- 可写静态值的 Get/Set 访问器函数仍由 `TsAdapterEmitter` 生成并回传给声明发射器；类型引用解析已移入 `TypeScriptModuleResolver`。对外契约不受影响，后续可在 D1 前一并收口。
- 前端仍保留结构性诊断（缺声明、宏与声明种类不匹配、类型映射失败等）；TS/CLI 的业务规则已迁到纯内存 validator。
- `FModule` 根模型和 Delegate/Async 预留节点已存在；Stage 1 不填充、不发射。
- 生成代码的 4 个文件不再满足“重构前后逐字节一致”的原始承诺，原因是 Stage 1 明确要求清除 `-Wall -Wextra` 警告；该变化已记录并通过全部运行期测试。
- D1 委托、D2 调度/异步、D3 后端抽象与 QuickJS-NG 尚未开始。
