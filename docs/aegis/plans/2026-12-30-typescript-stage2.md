# TypeScript 绑定阶段二实施计划

日期：2026-12-30

## Goal

在阶段一基础上交付阶段二：`std::vector/deque/list/array/map/unordered_map/set/unordered_set` 按值映射为 `T[]`/`Map`/`Set`，`std::optional<T>` 映射为 `T | undefined`，返回 `std::unique_ptr<T>` 时把所有权转移给 TypeScript 包装对象。阶段三继承/重写继续不实现。

完成判据：阶段一全部验收保持通过；新增容器、optional、unique_ptr 的 Node 运行验收与 TypeScript NodeNext 声明编译通过；Debug/Release 全套测试通过。

## Architecture

- 生成器扩展 TS 类型模型为递归类型，识别容器/optional/unique_ptr，生成递归 `.d.ts` 类型与 C++ 转换描述。
- `Runtime/Interop/Registry` 新增 `ValueDescriptor`：按复合原生 `type_index` 登记 Kind、子类型引用和类型擦除回调；回调只使用 `std::any`/原生容器，不暴露 N-API。
- N-API 在标量/枚举/结构体/类判断前查找描述：JS 数组↔序列/定长数组、JS Map↔映射、JS Set↔集合、undefined↔optional；递归转换子类型。
- `unique_ptr<T>` 返回值由生成适配器通过 `TypeAccess<T>::Adopt` 构造 `DynamicObject`，以带 `std::shared_ptr<DynamicObject>` 所有权的 `NativeObject` 交给 N-API；包装释放时销毁原生实例。
- 仅允许自由函数/静态成员返回 unique_ptr；实例方法 unique_ptr 返回在生成期明确诊断，避免 `std::any` 无法承载 move-only 结果。

## Baseline / Authority Refs

- `Docs/SystemDesign/ReflectionTypeScript.md`：类型映射、容器、所有权和阶段边界。
- `Docs/SystemDesign/ReflectionBuild.md`：生成与 CMake 约定。
- 阶段一实现：`Source/Runtime/Interop/**`、`Programs/ReflectionCodeGen/TypeScript*.cs`、`Source/Tests/TypeScript/**`。
- 基线：`next-steps` 工作区保留阶段一未提交改动；阶段一 Debug/Release 15/15、Node 6/6、NodeNext 声明编译通过。

## Compatibility Boundary

- 阶段一已支持类型与行为保持不变；原有 CLI/反射测试全绿。
- 容器/optional 仅在 TS 导出路径启用，不影响 CLI。
- 阶段三 `TSSubclassable`/`TSOverride` 仍明确拒绝。

## TDD Route

- Mode: off
- Decision: skipped
- Authority: 会话 Aegis TDD 配置
- Test posture: 阶段一回归 + 阶段二 Node 运行验收 + TypeScript NodeNext 声明编译。
- Verification: `Scripts/ci.sh` 配置 Node 头文件与 TypeScript 编译器入口，Debug/Release 全部测试。

## Change Necessity

阶段一扫描器明确拒绝容器/optional/unique_ptr，NAPI 也没有递归转换能力；仅改文档无法满足阶段二。最小边界是扩展 Interop 描述注册、NAPI 递归转换、生成器递归类型与 unique_ptr 归一化，并复用现有 TypeRegistry/对象包装。

## Ripple Signal Triage

- 复合类型描述必须由生成器注册，NAPI 只消费；不得在生成器复制 NAPI 转换逻辑。
- `std::any` 不能保存 move-only unique_ptr，所有权在生成适配器转成 `NativeObject` 后进入现有包装/释放路径。
- 容器/optional 可出现在参数、返回值、结构体字段、类属性和静态值，需递归覆盖并保持错误上下文。

## Execution Readiness View

- Intent Lock: 阶段二容器/optional/unique_ptr 可用并验证。
- Scope Fence: 不实现继承/重写、跨线程、其他 JS 宿主。
- Baseline Lock: `next-steps` 阶段一工作区。
- Approved Behavior: 以设计文档类型映射与容器章节为准。
- Owner / Contract Constraints: `ValueDescriptor` 归 Interop Registry；递归类型与适配器归 ReflectionCodeGen；`TypeAccess::Adopt` 归生成反射单元。
- Compatibility Boundary: 阶段一测试保持通过。
- Retirement Boundary: 无旧路径删除。
- Task Batches: 运行时描述/转换 → 生成器递归模型/适配 → 夹具/CMake/验收 → 文档与最终审查。
- Test Obligations: 原有 15 项、Node 运行、NodeNext 声明。
- Review Gates: 独立审查与最终 diff。
- Drift / Rewind Rules: 新公共契约或阶段三能力回到设计。
- Evidence Required Before Completion: 构建日志、CTest、Node、tsc、工作区状态。

## Tasks

### 1. Interop 描述与 N-API 递归转换

文件：`Source/Runtime/Interop/Registry.h/.cpp`、`NAPI.cpp`。

新增 `ValueRef`、`ValueDescriptor`、`Registry::AddDescriptor/FindDescriptor`；实现 optional/sequence/fixed array/map/set 的 NAPI 双向转换、错误上下文、重复描述幂等/冲突诊断；`NativeObject` 支持 owned `std::shared_ptr<DynamicObject>` 并保持身份/释放。

验证：Interop 目标编译；Node 夹具验证容器/optional/unique_ptr。

### 2. 生成器递归 TS 类型与适配

文件：`Programs/ReflectionCodeGen/TypeScriptModels.cs`、`TypeScriptScanner.cs`、`TypeScriptGenerator.cs`、`Generator.cs`（TypeAccess Adopt）。

识别容器/optional/unique_ptr；生成递归 `.d.ts` 类型、描述符注册和类型擦除回调；生成 unique_ptr 返回值归一化；实例方法 unique_ptr 返回诊断；容器/optional 支持参数、返回、结构体字段、类属性、静态值；保持阶段一诊断。

验证：dotnet build；Fixture 探针；生成 C++ 语法检查。

### 3. 夹具、Node 与 NodeNext 验收

文件：`Source/Tests/TypeScript/Fixture.h/.cpp`、`test.mjs`、`Consumer.mts`、`CheckScan.cmake`。

增加 vector/array/map/set、嵌套容器、optional、unique_ptr 所有权/空值/错误、类属性与结构体字段用例；更新声明消费测试。

验证：Debug/Release CTest、直接 Node、tsc NodeNext。

### 4. 文档、审查与收口

同步设计/README/构建文档状态为“阶段一、二已实现，阶段三未实现”；更新计划与 Aegis 工作记录；独立审查最终 diff。

## Plan Pressure Test

描述 API 由 Interop 单一所有者承载，生成器只生成类型擦除回调；unique_ptr 不进入 std::any 的 move-only 存储，而经生成适配器转为 owned NativeObject；测试覆盖真实 Node/NodeNext seam。风险集中在递归容器回调、Map/Set 的 N-API 迭代和所有权身份表，需端到端与独立审查控制。

## 实施结果

- Debug/Release `Scripts/ci.sh`：各 15/15 通过。
- 直接 Node：7/7 通过；TypeScript 5.9.3 NodeNext 声明编译通过。
- 独立只读审查：无阻断/高/中严重度问题。
- 已知低严重度剩余：嵌套容器元素错误缺少下标/键上下文；构造参数错误使用序号；未做 GC/多 worker 压力测试。
- 阶段三继承/虚函数重写未实施。
