# AgentEngine 架构与开发红线

## 分层与依赖方向（单向不可逆）
- `Source/Runtime/`：领域无关通用内核（Core / Reflection / CLI / Interop）。禁止依赖 `Capabilities/`、具体业务或任何 UI 库。
- `Source/Capabilities/<Domain>/`：按领域插拔的能力库（如 `Agent`、`Game`、`UI`）。只允许单向依赖 `Runtime/`，**子域之间默认禁止互相依赖**；跨子域组合与桥接留给上层宿主。
- 上层应用（Workbench / Pi Agent 等）：单向消费 `Capabilities/` 与 `Runtime/`，不得将具体产品逻辑反渗进底座。

## 引擎与渲染解耦红线
- `Source/Runtime/Interop/Registry.h` 与全部生成的 `*.ts.generated.cpp` **严禁包含 `<node_api.h>`、QuickJS、SDL、ImGui 或 RmlUi 头文件**。
- `Capabilities/UI` 对业务模块和 TypeScript 只暴露面板/控件抽象契约，不泄露裸 `ImGui::*` 或 `Rml::*` 细节。

## 技术栈与编码约定
- 运行时坚持 C++23 + STL，仅允许核准的轻量纯 C/C++ 依赖（QuickJS-NG、SDL3、Dear ImGui Docking、RmlUi）；**禁止引入 Electron、CEF、Qt 或 Rust 运行时**。
- 委托与事件沿用 UE 心智与命名（`FDelegateHandle`、`TDelegate`、`TMulticastDelegate`）；多播 `Broadcast` 保持异常隔离，上报错误处理器后继续通知剩余监听者。
- 诊断码（`AHT1xxx` / `AHT2xxx` / `AHT3xxx`）只追加不复用；代码生成输出保持跨次运行逐字节确定性。

## 提交与验证门槛
- 改动完成后必须同步更新相关 `Docs/` 与 `README.md`。
- 涉及内核、生成器或导出面的改动，必须按 `verify-agentengine` skill 完成验证（C# 单测、Debug / Release / ASan+UBSan、0 warning、Node 与 QuickJS 双后端一致性检查、以及零引擎头依赖检查）。
