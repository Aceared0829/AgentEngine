# TypeScript 绑定阶段二实施 - Intent

## TaskIntentDraft

- Requested outcome: 实现并验证容器、std::optional 与 unique_ptr 所有权转移
- Goal: 按已确认设计交付阶段二，Node 与 NodeNext 声明消费均可使用容器/optional/unique_ptr。
- Success evidence: 阶段一回归保持，Debug/Release 15/15、直接 Node 7/7、NodeNext tsc 通过、独立审查无阻断问题。
- Stop condition: 阶段二验收满足；阶段三保持未实现并如实记录。
- Non-goals: TypeScript 继承/虚函数重写、跨线程回派、其他 JS 宿主、接口/委托宏。
- Scope: 递归 TS 类型、Interop ValueDescriptor/NAPI 转换、unique_ptr 所有权、夹具/文档/验收。
- Change kinds: architecture
- Risk hints: move-only unique_ptr 不能进入 std::any；Map/Set 迭代与跨模块描述幂等；阶段一共享反射兼容。

## BaselineReadSetHint

- `Docs/SystemDesign/ReflectionTypeScript.md`
- `docs/aegis/plans/2026-12-30-typescript-stage2.md`
- `Programs/ReflectionCodeGen/TypeScript*.cs`、`Generator.cs`
- `Source/Runtime/Interop/Registry.h/.cpp`、`NAPI.cpp`
- `Source/Tests/TypeScript/**`

## BaselineUsageDraft

- Required baseline refs: 上述设计、阶段一实现与测试。
- Acknowledged before plan: 已读取并核对阶段一状态。
- Cited in plan: `docs/aegis/plans/2026-12-30-typescript-stage2.md`。
- Missing refs: none。
- Advisory decision: continue。

## ImpactStatementDraft

- Compatibility boundary: 阶段一 CLI/反射/TS 行为保持；阶段三能力继续拒绝。
- Affected layers: 扫描器、TS 生成器、反射生成器（Adopt/默认实参）、Interop、测试、文档。
- Owners: ReflectionCodeGen、Interop、CMake、测试夹具。
- Invariants: 递归描述只登记一次/同形幂等；unique_ptr 经 Adopt 进入 DynamicObject；对象所有权由包装持有；Map/Set 使用当前 realm 构造器。
- Non-goals: 不实施阶段三。

## Execution Readiness View

- Intent Lock: 阶段二容器/optional/unique_ptr 可用并验证。
- Scope Fence: 阶段二实现与测试；不含阶段三。
- Baseline Lock: `next-steps` 工作区保留阶段一未提交改动。
- Approved Behavior: 以设计文档类型映射、容器、所有权章节为准。
- Owner / Contract Constraints: `ValueDescriptor` 归 Interop Registry；递归类型与回调归 TS 生成器；`TypeAccess::Adopt` 归反射生成器。
- Compatibility Boundary: 阶段一 12 项基础回归与 TS 验收保持。
- Retirement Boundary: 无旧路径删除。
- Test Obligations: Debug/Release CTest、Node 7/7、NodeNext 声明。
- Review Gates: 独立审查与最终 diff。
- Drift / Rewind Rules: 阶段三能力或新公共契约回到设计。
- Evidence Required Before Completion: CI 输出、直接 Node、tsc、工作区状态。
