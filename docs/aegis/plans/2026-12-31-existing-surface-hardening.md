# 现有功能补强实施计划

日期：2026-12-31

Aegis Visibility：错误文本、CLI 默认值和注释提取各自只有一个所有者，但这四块会同时改生成器、N-API 和已发布的诊断句子，所以先把边界和验收写成计划，再按同一工作区顺序改。

## Goal

在不新增跨线程回派、其他 JS 宿主或接口/委托宏的前提下，补齐四项已有契约里的缺口：

1. TypeScript 输入错误带上构造参数名，以及嵌套容器的下标或键。
2. `long double` 的 CLI 默认值按目标类型的有限范围和舍入结果校验，不再一律卡在 `double`。
3. 去掉 `Numeric.cpp` 的既有 `-Wunused-value`，并补一段多 worker 的构造、回派和 `dispose` 压力证据。
4. 扫描器接受紧邻标记的 `///` 和普通 `/* */`，提取规则与现有 `/** */` 相同。

完成判据：上述行为有对应回归；`float`/`double`、已有 `/** */`、阶段一至三的类型和拒绝项保持不变；Debug/Release 现有测试加上新增用例通过。不把“整个工程零警告”写成完成条件，只要求这条已知警告从构建日志消失。

## Architecture

- 错误上下文仍由 `AgentEngine::Interop` 的 N-API 转换层拥有。自由函数和成员方法已经把 `ParameterNames` 传给 `ConvertArguments`；构造函数目前没传，所以退回序号。嵌套容器在 `ToNativeImpl` 里直接递归，内层失败到不了外层的字段或参数前缀。
- 构造参数名挂在 `TypeExport` 上，与 `ConstructorSignatures` 平行，由 TypeScript 生成器填入。不把名字写进 `ConstructorInfo`：C++ 动态反射的失败仍是 `ReflectionError` 枚举，没有面向用户的句子。
- CLI 默认值的生成期校验仍只在 `Scanner.ValidDefault`。运行期继续用已有的 `ParseNumber<long double>`（`std::from_chars`）。生成期不得放出运行期解析不了的文本。
- 文档正文仍只由 `Scanner.GetDocumentation` 提取。CLI 帮助和反射 `Description` 都走这一处，不另做一套注释解析。
- 数值转换仍在 `Detail::ConvertNumber`。警告来自折叠表达式里的逗号运算符丢掉了赋值表达式的值；改成显式赋值并保持“第一个匹配类型获胜”的短路，不改变转换规则。
- 多 worker 证据是 Node `worker_threads` 各自加载 addon、在自己的 isolate 里构造、调用和 `dispose`。不共享对象，不实现跨线程回派。

## Tech Stack

现有 C++23、libclang / ClangSharp 扫描器、N-API、Node 内置测试和 CMake/CTest。不新增依赖、运行时或宏。

## Baseline / Authority Refs

- 当前 `main`：`7d7d8cc`，工作区在计划写入前是干净的。
- [Docs/SystemDesign/ReflectionTypeScript.md](Docs/SystemDesign/ReflectionTypeScript.md) 第 213 行：错误消息尽量携带参数名、字段名或对象状态。第 251 行：跨线程、其他宿主、接口/委托宏暂缓。
- [Docs/SystemDesign/ReflectionCLI.md](Docs/SystemDesign/ReflectionCLI.md) 第 64 行：`long double` 默认值目前限制在 `double` 范围，完整范围留待按目标 `LDBL_MAX`、`LDBL_MIN` 和舍入规则实现。
- [Docs/SystemDesign/Reflection.md](Docs/SystemDesign/Reflection.md) 第 74 行：目前只读紧邻标记的 `/** */`；`/* */` 和连续 `///` 写明尚未支持。
- [README.md](README.md) 第 23 行：`Numeric.cpp` 的 `-Wunused-value` 是已知警告，不是无警告构建声明。
- 代码所有者：`Source/Runtime/Interop/NAPI.cpp` 的 `ConvertArguments`、`ConstructCallback`、`ToNativeImpl`；`Programs/ReflectionCodeGen/Scanner.cs` 的 `GetDocumentation` 与 `ValidDefault`；`Source/Runtime/Reflection/Numeric.cpp`；`Source/Tests/Reflection/Check.cmake`；`Source/Tests/TypeScript/test.mjs` 与 `CMakeLists.txt`。

## Compatibility Boundary

- 阶段一至三已支持的类型、拒绝项和错误码不变。`INVALID_VALUE` 仍是参数或字段转换失败；只加长消息，不改码。
- 自由函数和成员方法已有的 `argument <参数名>` 前缀保持。构造函数从 `argument <序号>` 改为 `argument <参数名>`；没有名字时仍用序号。
- 嵌套容器在现有前缀后追加 `[下标]` 或 `[键]`。结构体字段已经使用 `field <类型>.<字段>`，不改这句格式。
- `float`、`double` 的溢出和非零下溢拒绝保持。认不出的 `long double` 布局继续按 `double` 安全子集拒绝，不猜测一个可能让运行期 `from_chars` 失败的值。
- `/** */` 的正文、`@param` 截断和“注释与标记之间有代码则说明为空”保持。`//`、`//!` 和不连续的 `///` 仍不读取。
- 跨线程调用继续报不支持。worker 测试不得把一个 isolate 里的对象交给另一个线程。

## TDD Route

- Mode: off
- Decision: skipped
- Authority: 会话 Aegis TDD 配置为 off，用户没有要求先写失败测试。
- Test posture: 每个行为改动配一条现有风格的回归；不单开 RED/GREEN 仪式。
- Verification: 扫描探针用 `Source/Tests/Reflection/Check.cmake`；TypeScript 行为用 `node --test`；数值警告用实际编译日志。最后跑现有 Debug/Release 测试。

## Change Necessity

只改文档不能让构造错误出现参数名，也不能让 `1e309` 这样的 `long double` 默认值通过生成期检查。`GetDocumentation` 现在遇到不是 `/**` 的前缀会直接返回空字符串。`Numeric.cpp` 的逗号表达式是警告本体。因此最小代码边界是：N-API 转换上下文、`TypeExport` 的构造参数名、`ValidDefault`、`GetDocumentation`，以及数值转换里的赋值写法。

## Ripple Signal Triage

- 规范所有者是 `ToNativeWithContext` / `ConvertArguments` 和 `GetDocumentation`。CLI 帮助、反射 `Description`、JS `Error.message` 都是消费者，不能各自再拼一套句子。
- 构造参数名如果放进 `ConstructorInfo`，会波及全部 C++ 动态创建路径，而那些路径并不展示句子。名字只放在 `TypeExport`，生成器填写，N-API 构造回调读取。
- `long double` 的生成期判断必须和运行期 `std::from_chars` 对齐。若目标上 `from_chars` 拒绝某个生成期放过的有限值，同一任务里收紧生成期，不保留两个标准。
- 不新增兼容分支，不保留“序号和参数名两套都写”的双份消息。

## Requirement Ready Check

需求来自用户列出的四项，以及上面三份设计文档里的现有句子。场景是：构造或嵌套容器转换失败时能看出是哪个参数、下标或键；CLI 为 `long double` 写出超出 `double`、仍在目标范围内的默认值时生成通过，超出目标范围或非零下溢时生成失败；紧邻标记的 `///` 和 `/* */` 进入命令说明；已知警告消失，并且多个 worker 能各自完成构造、调用和释放。没有需要再向用户确认的范围缺口。

## Plan Pressure Test

把参数名放进互操作导出而不是反射构造元数据，避免为了一句 JS 错误改 C++ 调用约定。`long double` 只扩展 `ValidDefault` 已有的目标尺寸信息，不把浮点解析搬进运行时。注释形式增加在同一个函数里，截断和相邻性规则不复制。worker 测试只证明现有生命周期，不借机做跨线程队列。四块按文件所有权串行，避免两个人同时改 `Scanner.cs`。

## Tasks

### 1. 去掉数值转换警告

文件：`Source/Runtime/Reflection/Numeric.cpp`，随后 `README.md` 的对应句子。

把 `To` 和 `Try` 里 `(Result = Convert<...>(Value), true)` 改成局部函数：类型匹配时赋值并返回 true，否则返回 false。`||` 折叠仍在第一个匹配类型处停止。转换接受和拒绝的集合不变。

Repair：消除未使用的逗号表达式值。Retirement：不留旧折叠写法。

证明：Debug 编译日志不再出现 `Numeric.cpp` 的 `-Wunused-value`。现有数值转换测试仍通过。只有这条警告消失后，才删除 README 里“这不是无警告构建”中专门指向它的那一句；其他警告若还在，不改成无警告声明。

### 2. 补上构造参数名和嵌套容器位置

文件：`Source/Runtime/Interop/Registry.h`、`Registry.cpp`、`NAPI.cpp`，`Programs/ReflectionCodeGen/TypeScriptGenerator.cs`，`Source/Tests/TypeScript/Fixture.h`、`Fixture.cpp`、`test.mjs`。

在 `TypeExport` 增加与 `ConstructorSignatures` 等长的 `ConstructorParameterNames`。生成器按 `FSTSConstructor.Parameters` 的名字填入。`Registry` 在非空时检查外层长度和每个构造的参数个数。`ConstructCallback` 按选中的签名把对应名字传给 `ConvertArguments`；对不上时维持序号。

`ToNativeImpl` 递归时带上路径。序列和定长数组使用 `[下标]`，`Set` 使用元素下标，`Map` 的键和值使用能读出来的键文本，`optional` 沿用外层路径。已有 `ToNativeWithContext` 只包一层，递归调用直接把更长的路径传进去，避免 `argument name: argument name:`。

夹具增加一个带具名参数的构造，以及一层嵌套的序列或 `Map`。断言失败消息包含参数名，以及下标或键；顶层函数的既有参数名断言不放宽。

Repair：补上设计已经要求的上下文。Retirement：构造路径不再故意省略名字。

### 3. 按目标校验 long double 默认值

文件：`Programs/ReflectionCodeGen/Scanner.cs`，`Source/Tests/Reflection/Check.cmake`，`Docs/SystemDesign/ReflectionCLI.md`，必要时 `Source/Runtime/CLI/Registry.h` 的 `ParseNumber<long double>`。

`ValidDefault` 对 `long double`：

- `TypeSize == 8`：与 `double` 相同，覆盖 Windows 目标。
- 能识别的更宽格式：用十进制尾数和指数比较该格式的最大有限值和最小正正规值，拒绝溢出、非有限值，以及会变成 0 的非零下溢。x86_64 SysV 的 80 位扩展（`sizeof` 为 16）使用该格式的 `LDBL_MAX` / `LDBL_MIN`。二进制 128 位同样按该格式的界限处理。
- 尺寸或格式认不出：保持今天的 `double` 子集拒绝，并在诊断注释里说明原因。不接受一个运行期可能解析失败的值。

在本机目标上用一个大于 `DBL_MAX`、小于 `LDBL_MAX` 的默认值做运行期往返。若 `std::from_chars` 拒绝它，就把它从生成期接受集合里拿掉，直到两边一致。

`Check.cmake` 沿用现有 `--target=` 探针：

- `x86_64-unknown-linux-gnu` 接受落在扩展精度内、超出 `double` 的值，拒绝超出 `LDBL_MAX` 和非零下溢。
- `x86_64-pc-windows-msvc` 继续拒绝 `1e309` 这类超出 `double` 的 `long double` 默认值。
- 现有 `float` `1e100`、`double` `1e-400` 探针保持失败。

文档把“留待”改成现在的规则，包括认不出布局时的保守拒绝。

Repair：实现设计里已经预留的范围检查。Retirement：删除“所有 long double 都按 double”的无条件分支；保守子集只留给未知布局。

### 4. 接受紧邻的文档注释形式

文件：`Programs/ReflectionCodeGen/Scanner.cs`，`Source/Tests/Reflection/Scan.h` 或 `Check.cmake` 的独立探针，`Docs/SystemDesign/Reflection.md`。

`GetDocumentation` 在现有 `/** */` 之外增加两种来源，都要求注释结束后只剩空白，直到宏：

- 连续的 `///` 行，去掉前缀后按行拼接。
- 普通 `/* */`，同样去掉行首的可选 `*`，并在第一个 `@param` 处截断。

中间夹了声明或另一段注释时，说明仍为空。`//` 不读取。`Scan.h` 的现有两行 `/** */` 期望值不变，并另加 `///` 与 `/* */` 探针。

Repair：补上设计点名尚未支持、用户现在要求支持的两种形式。Retirement：不保留“只有 `/**` 才有说明”的第二套提取器。

### 5. 多 worker 生命周期证据

文件：`Source/Tests/TypeScript/test-workers.mjs`，`Source/Tests/TypeScript/CMakeLists.txt`。

新增 `AgentEngine.TypeScriptWorkers`。父进程启动少量 `worker_threads`，每个 worker 自行加载 `AgentTsFixture`，构造对象、走一次已有的虚函数回派、调用 `dispose()`，并确认释放后访问抛出已释放错误。worker 之间不传递对象；当前 Node 版本不接受 worker 的 `--expose-gc` 参数，GC 仍由单线程测试覆盖。

不断言进程级 `TaskDestroyedCount`，避免多个 isolate 共享原生静态计数时互相覆盖。GC 仍由现有 `test-gc.mjs` 在单线程上观察。这个测试证明并发加载和释放不会崩溃，也不扩大线程契约。

### 6. 总验收

按仓库现有入口跑扫描探针、TypeScript Node 测试和 Debug/Release 测试。记录：构造和嵌套容器的消息、两个目标上的 `long double` 探针、注释探针、`Numeric.cpp` 警告是否消失、worker 测试是否通过。任一项失败则停在该任务，不把其余任务标成完成。

## Execution

- Route: inline。四块里的扫描器、文档和错误句子共享文件，并行改会互相覆盖。
- Fallback: 不拆给多个写入者。
- User confirmation required: no。四项范围和验收都来自用户本次列出的内容和现有设计句子。

## Risks

- 80 位扩展和 IEEE 二进制 128 的 `sizeof` 都可能是 16。必须用目标或格式信息区分；区分不了就保守拒绝。
- 构造重载失败时今天只保留最后一条转换错误。本次不改选择策略，只保证被保留的那条带有参数名和容器位置。
- worker 里的 GC 时序不稳定，所以不把销毁计数当作断言。
