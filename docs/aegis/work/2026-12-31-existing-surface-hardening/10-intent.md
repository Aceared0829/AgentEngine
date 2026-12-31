# 现有功能补强 - Intent

## TaskIntentDraft

- Requested outcome: 补齐错误上下文、long double 默认值、数值警告、注释形式和 worker 生命周期证据
- Goal: 补齐错误上下文、long double 默认值、数值警告、注释形式和 worker 生命周期证据
- Success evidence:
- 扫描探针、TypeScript Node 测试和 Debug/Release 构建通过，Numeric.cpp 不再出现 -Wunused-value
- Stop condition: done when plan acceptance passes; blocked if a task verification fails twice; scope-exceeded if cross-thread dispatch or new hosts appear
- Non-goals:
- 跨线程回派
- 其他 JS 宿主
- 接口或委托宏
- Scope: 计划 docs/aegis/plans/2026-12-31-existing-surface-hardening.md 的六项任务
- Change kinds:
- implementation
- Risk hints:
- none

## BaselineReadSetHint

- Docs/SystemDesign/ReflectionTypeScript.md
- Docs/SystemDesign/ReflectionCLI.md
- Docs/SystemDesign/Reflection.md

## BaselineUsageDraft

- Required baseline refs:
- Docs/SystemDesign/ReflectionTypeScript.md
- Docs/SystemDesign/ReflectionCLI.md
- Docs/SystemDesign/Reflection.md
- Acknowledged before plan:
- none
- Cited in plan:
- none
- Missing refs:
- Docs/SystemDesign/ReflectionTypeScript.md
- Docs/SystemDesign/ReflectionCLI.md
- Docs/SystemDesign/Reflection.md
- Advisory decision: needs-baseline-readback

## ImpactStatementDraft

- Compatibility boundary: 错误码、float/double 规则、/** */ 提取和阶段一至三类型保持
- Affected layers:
- Interop, ReflectionCodeGen, Reflection, Tests
- Owners:
- lead
- Invariants:
- 不新增跨线程回派、其他宿主或委托宏
- Non-goals:
- 跨线程回派
- 其他 JS 宿主
- 接口或委托宏

These records are Method Pack drafts / hints, not authoritative runtime decisions.
