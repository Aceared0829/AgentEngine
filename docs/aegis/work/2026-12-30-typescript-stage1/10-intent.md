# TypeScript 绑定阶段一实施 - Intent

## TaskIntentDraft

- Requested outcome: 实现并验证 Node N-API 的 TypeScript 导出端到端切片
- Goal: 按已确认设计交付阶段一，Node 可实际调用导出的函数、类、枚举和结构体。
- Success evidence: 原有 12 项回归、TS 扫描正负例、Node 端到端测试、Debug/Release 构建均通过。
- Stop condition: 阶段一验收满足；阶段二/三明确保持未实现。
- Non-goals: 容器、optional、unique_ptr 转移、继承/虚函数重写、跨线程回派、其他 JS 宿主。
- Scope: TS 标签、生成产物、Interop 运行时、CMake 与 Node 验收。
- Change kinds: architecture
- Risk hints: N-API 生命周期；生成描述与运行时类型一致性；现有 CLI 回归。

## BaselineReadSetHint

- `Docs/SystemDesign/ReflectionTypeScript.md`
- `Docs/SystemDesign/ReflectionBuild.md`
- `Programs/ReflectionCodeGen/{Scanner,Generator,Types}.cs`
- `Source/Runtime/Reflection/{Types,Bindings,DynamicObject,Value}.h`
- `Source/Runtime/CMakeLists.txt`、`CMake/Reflection.cmake`、`Programs/AgentHeaderTool/Program.cs`

## BaselineUsageDraft

- Required baseline refs: 上述设计、生成与运行时文件。
- Acknowledged before plan: 已读取并用 codegraph 核对运行时所有者。
- Cited in plan: `docs/aegis/plans/2026-12-30-typescript-stage1.md`。
- Missing refs: none。
- Advisory decision: continue。

## ImpactStatementDraft

- Compatibility boundary: 无 TS 标签时保持原行为；CLI 回归全绿。
- Affected layers: 扫描器、生成器、Interop、CMake、测试与文档。
- Owners: ReflectionCodeGen、Reflection、Interop、CMake 各自现有职责。
- Invariants: TypeRegistry 仍是类型与成员访问唯一所有者；生成产物原子发布；阶段外能力明确拒绝。
- Non-goals: 不实施阶段二/三，不删除旧路径。

## Execution Readiness View

- Intent Lock: 阶段一可用 Node 调用的 TS 导出。
- Scope Fence: 阶段一文件与测试。
- Baseline Lock: HEAD `c919aad`，分支 `next-steps`；4 份已确认设计文档改动保留。
- Owner / Contract Constraints: 复用 TypeRegistry；Interop 描述 API 不含 Node 头文件。
- Compatibility Boundary: 无 TS 声明行为不变。
- Retirement Boundary: 无旧路径删除。
- Test Obligations: 原有测试、扫描负例、Node 验收、Debug/Release。
- Review Gates: 最终 diff 与生成产物审查。
- Drift / Rewind Rules: 新公共契约或阶段外能力回到设计；不覆盖任务前状态。
- Evidence Required Before Completion: 构建、CTest、Node 测试与工作区状态。
