# TypeScript 绑定阶段三实施 - Intent

## TaskIntentDraft

- Requested outcome: 实现并验证 TS 继承、虚函数重写、super、纯虚检查与异常映射。
- Goal: TypeScript 派生类可继承 TSSubclassable C++ 类，C++ 虚调用回派 JS，super 调用基类原生实现，代理生命周期与异常边界正确。
- Success evidence: 阶段一、二回归保持，Debug/Release 16/16、直接 Node 12/12、TypeScriptGC、NodeNext 声明编译通过、审查问题已修复并有 Release 热路径对照。
- Stop condition: 阶段三验收满足；跨线程回派与其他宿主仍明确不支持。
- Non-goals: 跨线程回派、其他 JS 宿主、接口/委托宏。
- Scope: ProxyState/NAPI 回派、代理类生成、TSSubclassable/TSOverride 扫描诊断、夹具与验收、文档、审查修复、构建/宿主接入与热路径性能优化。
- Change kinds: architecture
- Risk hints: super 递归、弱引用生命周期、回派期间 dispose UAF、转换重入生命周期、pending exception、代理虚表、性能回归。

## BaselineReadSetHint

- `Docs/SystemDesign/ReflectionTypeScript.md` 阶段三章节。
- `docs/aegis/plans/2026-12-30-typescript-stage3.md`。
- `Programs/ReflectionCodeGen/TypeScript*.cs`、`Generator.cs`。
- `Source/Runtime/Interop/**`、`Source/Tests/TypeScript/**`。
- 阶段一、二已提交基线 `64336fc`。

## BaselineUsageDraft

- Required baseline refs: 上述设计、计划与阶段一、二实现。
- Acknowledged before plan: 已读取并核对工作区干净基线。
- Cited in plan: `docs/aegis/plans/2026-12-30-typescript-stage3.md`。
- Missing refs: none。
- Advisory decision: continue。

## ImpactStatementDraft

- Compatibility boundary: 阶段一、二行为保持；非 TSSubclassable 类拒绝 extends，非 TSOverride 方法不回派。
- Affected layers: 扫描器、TS 生成器、反射生成器、Interop、测试、文档。
- Owners: ProxyState/NAPI 归 Interop；代理类/CreateProxy/InvokeBaseObject 归 TS 生成器；AdoptProxy 归反射生成器。
- Invariants: super 走非虚基类调用；代理弱引用 JS 派生对象；回派期间 dispose 被拒绝；JS 异常清 pending 后转 C++ 异常。
- Non-goals: 不实现跨线程回派和其他宿主。

## Execution Readiness View

- Intent Lock: 阶段三继承/回派/super/纯虚/异常可用。
- Scope Fence: 阶段三实现与验收；不含跨线程/其他宿主。
- Baseline Lock: `next-steps` @ `64336fc` 后新增阶段三改动。
- Approved Behavior: 设计阶段三章节。
- Owner / Contract Constraints: Registry.h 保持无 Node 头文件；ProxyState 类型擦除回调；生成器只生成代理与转换。
- Compatibility Boundary: 阶段一、二 15 项 CTest/Node 7/7/NodeNext 保持。
- Retirement Boundary: 无旧路径删除。
- Test Obligations: 继承/虚调用/super/纯虚/异常/protected/public/释放/GC/负例/NodeNext。
- Review Gates: 独立审查与最终 diff。
- Drift / Rewind Rules: 阶段外能力或新契约回到设计。
- Evidence Required Before Completion: CI、Node、tsc、审查、工作区状态。
