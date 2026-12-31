---
name: add-capability-domain
description: >-
  在 AgentEngine 的 Source/Capabilities/ 下新增或扩展领域能力模块（如 Agent、Game、UI）时使用。
  规范目录结构、独立 CMake 目标、一键装配入口、单向依赖红线与双端验收流程。
---

# 新增 Capability 领域模块

## 1. 目录与命名
- 目录位于 `Source/Capabilities/<Domain>/`（如 `Agent`、`Game`、`UI`），命名空间为 `AgentEngine::Capabilities::<Domain>`。
- CMake 导出独立静态库目标 `AgentEngine::Capability<Domain>`，并在根 `CMakeLists.txt` 提供构建开关（如 `AGENT_BUILD_CAPABILITY_<DOMAIN>`）。

## 2. 依赖红线
- 仅链接 `AgentEngine::AgentEngine`，按需链接 `AgentEngine::CLI` 与 `AgentEngine::Interop`（公共核心，**严禁直接链接 `InteropNAPI` 或 `InteropQuickJS`**）。
- 禁止引用其他 `Source/Capabilities/<Other>/` 头文件；若多个子域确需共享基础原语（如 `CancellationToken`），下沉到 `Source/Runtime/Core/`。

## 3. 反射导出与一键装配
- 对外核心类型、委托与编排原语使用 `AGENT_CLASS`、`AGENT_STRUCT`、`AGENT_DELEGATE`、`AGENT_FUNCTION` 标注，在模块 `CMakeLists.txt` 调用 `agent_enable_reflection(<Target> TS BODY_HEADERS ... HEADERS ...)`。
- 必须提供一个统一装配入口 `Register(TypeRegistry&, CommandRegistry*, Interop::Registry*)`，让宿主一行完成反射、CLI 与 TS 注册。
- 如为 `UI` 子域，只暴露面板/控件抽象契约，不把裸 `ImGui::*` 或 `Rml::*` 类型泄露给业务模块和 TS。

## 4. 验收与文档
- 补齐至少三类测试：C++ 原生单测、TS 双后端测试（Node + QuickJS 共享用例）、NodeNext `.d.mts` 类型检查。
- 完成后按 `verify-agentengine` 执行全套验证，并在 `Docs/Design.md` 中登记新能力模块的职责与边界。
