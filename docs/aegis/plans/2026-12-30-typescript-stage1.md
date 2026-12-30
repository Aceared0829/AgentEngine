# TypeScript 绑定阶段一实施计划

日期：2026-12-30

## Goal

在 `next-steps` 分支按 [TypeScript 绑定设计](../../../Docs/SystemDesign/ReflectionTypeScript.md) 交付阶段一：从带 `TSExport` / `TSName` / 属性访问标签的 C++ 声明生成 `.d.ts`、C++ 适配代码和 ESM 入口，构建 Node N-API 扩展，并由 Node 测试实际调用导出的函数、类、枚举和结构体。

完成判据：Debug 与 Release 的原有测试通过；新增 TS 扫描负例通过；Node 端到端测试覆盖成功值、默认值、`std::expected` 失败、对象构造/成员访问、身份、释放、枚举与结构体、未支持能力的生成期诊断。

非目标：容器、`optional`、`unique_ptr` 所有权转移、TS 继承/虚函数重写、跨线程回派、其他 JS 宿主。

## Architecture

- 扫描/元数据仍归 `Programs/ReflectionCodeGen`，扩展现有 AST 扫描，不建立第二套源码解析器。
- 类型、成员、构造和枚举的运行时访问继续归 `Source/Runtime/Reflection` 的 `TypeRegistry`；TS 适配器不复制反射表。
- 新增 `Source/Runtime/Interop` 承载 N-API 值转换、对象包装、注册与错误映射，并提供不含 Node 头文件的描述 API。
- 生成器生成描述型注册入口 `Register<Module>TS(AgentEngine::Interop::Registry&)`；宿主导管 addon 初始化与注册。
- CMake `agent_enable_reflection(... TS)` 复用现有扫描步骤；`agent_add_typescript_module` 负责 `.node` 链接与 Node 测试。

## Tech Stack

C++23、CMake 3.21+、.NET 10、ClangSharp/libclang、Node.js 24、N-API、`node --test`。本机没有 npm，测试不依赖 npm 包。

## Baseline / Authority Refs

- `Docs/SystemDesign/ReflectionTypeScript.md`：已批准的范围、宏标签、类型映射、所有权、错误、产物和阶段边界。
- `Docs/SystemDesign/ReflectionBuild.md`：现有扫描、生成、发布与 CMake 依赖约定。
- `Programs/ReflectionCodeGen/{Scanner,Generator,Types}.cs`：现有 CLI 扫描和生成所有权。
- `Source/Runtime/Reflection/{Types,Bindings,DynamicObject,Value}.h`：现有反射调用与动态对象契约。
- `Source/Runtime/CMakeLists.txt`、`CMake/Reflection.cmake`、`Programs/AgentHeaderTool/Program.cs`：构建与发布所有者。
- 基线：HEAD `c919aad`，分支 `next-steps`；原有 Debug 12/12 通过。4 份设计文档改动为本任务之前确认的工作区状态，不覆盖、不回退。

## Compatibility Boundary

- 无 TS 标签的已有头文件保持原有生成结果与行为。
- CLI 与 TS 选项共存，但导出权限独立。
- 不改变现有 `TypeRegistry` 的公共调用语义；Interop 通过它访问成员。
- 拒绝容器、可写标量引用、右值引用、继承重写等阶段一外能力，不静默降级。

## TDD Route

- Mode: off
- Decision: skipped
- Authority: 会话 Aegis TDD 配置
- Test posture: 原有回归 + 新增生成期负例 + Node 真实调用验收
- Verification: 配置/构建 Debug 与 Release，运行 CTest 与 Node 测试。

## Change Necessity

CLI 的字符串解析/格式化无法表达 JS 原生值、对象包装和 `.d.ts`；配置或文档无法产生可执行绑定。最小改动是扩展现有生成链并增加 Interop 适配层；复用现有反射运行时，不新增重复反射所有者。

## Ripple Signal Triage

规范所有者是 `Docs/SystemDesign/ReflectionTypeScript.md`；扫描器同时影响 CLI 和 TS，必须保留 CLI 回归；生成器新增互斥产物路径；CMake 依赖文件必须包含新产物；Interop 不得把 N-API 类型泄漏到内核其他模块。旧 CLI 路径不退休。

## Execution Readiness View

- Intent Lock: 阶段一可用 Node 调用的 TS 导出。
- Scope Fence: 阶段一文件与测试；不实施阶段二/三。
- Baseline Lock: 上述文件与 `c919aad` 基线。
- Approved Behavior: 以设计文档为准；`TSName` 适用于枚举、结构体、类、属性、函数和方法。
- Owner / Contract Constraints: 扫描器、生成器、Reflection、Interop、CMake 各自现有职责。
- Compatibility Boundary: 无 TS 标签且未开启 `TS` 时行为不变；CLI 测试全绿。
- Retirement Boundary: 无旧路径删除。
- Task Batches: 描述 API 与运行时 → 扫描/生成 → CMake/addon → 端到端验收。
- Test Obligations: 原有 12 项、TS 扫描正负例、Node 调用/生命周期/错误测试、Debug/Release。
- Review Gates: 最终 diff 审查、生成产物审查、验收证据。
- Drift / Rewind Rules: 新公开契约或阶段外能力须回到设计；不覆盖任务前文档改动。
- Evidence Required Before Completion: 构建日志、CTest、Node 测试、工作区状态。
- Advisory Boundary: 方法执行指导，不替代验收。

## Tasks

### 1. 固定 Interop 描述 API 与运行时

文件：`Source/Runtime/Interop/Registry.h`、`Registry.cpp`、`NAPI.h/.cpp`、`Source/Runtime/CMakeLists.txt`。

实现描述型注册表、TS 名称到原生名称映射、函数/类型/静态值描述、NAPI 值转换、对象包装/身份/释放、错误映射。函数描述接收 `std::span<const std::any>` 并返回 `std::any`，失败抛 `std::runtime_error`；类型访问复用 `TypeRegistry`。头文件不包含 Node 头文件。

验证：编译运行时；由 Node 测试验证实际对象行为。

### 2. 扩展扫描与生成

文件：`Programs/ReflectionCodeGen/Types.cs`、`Scanner.cs`、新增 `TypeScriptModels.cs` / `TypeScriptGenerator.cs`、`Programs/AgentHeaderTool/Program.cs`、`Programs/AgentHeaderTool/CMakeLists.txt`。

保留 CLI 扫描路径，识别 TS 标签和 `TSName`，诊断冲突与阶段外类型。生成 `.d.ts`、`.d.mts`、ESM 入口、调用适配 C++；未开启 `--ts-dir` 时不生成 TS 产物，开启但无导出时发布稳定的空模块产物，防止旧适配源码残留。

验证：扫描探针验证有效声明、重名/非法选项/容器等负例；生成 C++ 能编译；CLI 回归通过。

### 3. CMake 与 Node addon 接入

文件：`CMake/Reflection.cmake`、新增 `Source/Tests/TypeScript/{CMakeLists.txt,Fixture.h,Fixture.cpp,Addon.cpp,test.mjs}` 、`Source/Tests/CMakeLists.txt`。

`agent_enable_reflection` 增加 `TS` 选项，生成产物进入 BYPRODUCTS 和依赖；`agent_add_typescript_module` 接收 Node include 目录并链接 addon；Node 头文件不可用时明确跳过 TS addon 测试，不能伪造通过。提供仓库内 fixture 覆盖自由函数、默认值、枚举、结构体、类、成员、构造、静态值、错误与对象生命周期。

验证：CMake 配置/构建成功，CTest 新增 `AgentEngine.TypeScript`。

### 4. 文档与最终验收

文件：`README.md`、`Docs/SystemDesign/{ReflectionTypeScript,ReflectionBuild,Reflection}.md`。

把已实现范围与未实现边界分开记录，补充 Node 构建/测试命令。运行 Debug/Release 全部测试及 Node 测试，使用 TypeScript 5.9 NodeNext 编译 `Consumer.mts` 验证声明消费，审查最终 diff，确认没有阶段二/三的虚假完成声明。

## Plan Pressure Test

所有者与现有结构一致，没有新增重复反射路径；产物发布与构建依赖可纳入现有 CMake 函数；验收在真实 Node 调用 seam；任务可按文件所有权并行。风险集中在 N-API 对象生命周期和生成类型与运行时描述一致性，通过端到端 fixture 与最终审查控制。
