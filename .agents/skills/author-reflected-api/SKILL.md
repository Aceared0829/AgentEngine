---
name: author-reflected-api
description: >-
  在 AgentEngine 中新增或修改带反射、CLI、TypeScript、委托或异步标注的 C++ API 时使用。
  确保宏用法、UE 风格命名、跨线程契约、异常隔离和双端声明保持一致。
---

# 编写反射与跨语言 API 规范

## 1. 宏与命名速查
- 基础声明：`AGENT_CLASS` / `AGENT_STRUCT` / `AGENT_ENUM` / `AGENT_PROPERTY` / `AGENT_FUNCTION` / `AGENT_CONSTRUCTOR`。
- 含类体生成代码的类型：在类型体首行放置 `AGENT_GENERATED_BODY()`，并确保对应 `.generated.h` 是该头文件的最后一个 `#include`。
- 委托别名（UE 风格）：`AGENT_DELEGATE(TSExport[, TSEvent])` 仅标在 `using` 别名前，对应 `AgentEngine::TDelegate<R(Args...)>` 或 `AgentEngine::TMulticastDelegate<void(Args...)>`；宿主对外事件优先使用 `TSEvent`（禁止脚本外部 `broadcast`）。
- 异步与跨线程：耗时或 IO 函数标 `TSAsync`（TS 侧生成 `Promise<T>`）；仅确需同步阻塞回派的签名才显式标 `TSThreadSafe`。

## 2. 生命周期与错误红线
- 跨线程多播 `Broadcast` 参数只允许值类型、容器、结构体或枚举，禁止携带无生命周期保障的裸指针。
- 业务可预期失败返回 `std::expected<T, std::string>`（CLI 映射为 `COMMAND_FAILED`，TS 映射为 `AgentError` / Promise reject），不要依赖日志推断成败。
- 多播回调异常由框架隔离并上报错误处理器，业务侧不得假定首个监听者抛错会阻断后续监听者。

## 3. 同步检查项
- 面向 TS 的公开接口变更须同步验证生成的 `.d.mts`（`Consumer.mts` 或对应模块的 NodeNext 声明检查）。
- 跨语言行为变更须同步补充到 Node 与 QuickJS 共享验收套件（如 `Source/Tests/Interop/shared-acceptance.mjs`），确保双后端语义一致。
- 生成代码 `*.ts.generated.cpp` 不得引入任何具体 JS 引擎或 UI 库头文件。
