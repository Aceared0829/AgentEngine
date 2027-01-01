# TypeScript 绑定阶段三实施计划

日期：2026-12-30

## Goal

在阶段一、二基础上交付阶段三：`TSSubclassable` 类允许 TypeScript `extends`，`TSOverride` 虚函数接收 C++ 回派到 JS，支持 `super.Method()` 调用基类原生实现、纯虚方法缺失诊断、JS 异常转 C++ 异常，并保持阶段一、二全部验收通过。

完成判据：阶段一、二回归保持；新增 TS 继承/虚函数重写 Node 运行验收与 NodeNext 声明编译通过；Debug/Release 全套测试通过；跨线程回派仍明确不支持。

## Architecture

- 生成器为每个 `TSSubclassable` 类生成 C++ 代理类，继承该 C++ 类并覆盖 `TSOverride` 虚函数；代理持有 `Interop::ProxyState`。
- `Runtime/Interop` 新增 `ProxyState`（无 Node 头文件的类型擦除回调接口）与 N-API 上下文：弱引用 JS 派生对象，`HasOverride` 检查 JS 是否覆盖，`Invoke` 将原生参数转 JS、调用 JS 覆盖并转回返回值；JS 异常清空 pending exception 后转为 `Interop::Error`/`std::runtime_error`。
- N-API 类构造区分直接 `new`（原生对象）与派生类 `super()`（创建代理）；代理创建前检查纯虚 `TSOverride` 是否已实现；`ObjectRecord` 标记脚本代理。
- 基类原型方法在脚本代理上调用生成的非虚 `InvokeBaseObject`，使 `super.Method()` 直接执行基类原生实现，不再次回派；普通原生对象仍保留 TypeRegistry 的虚分派。
- 代理实例由 JS 包装对象持有；`dispose()`/GC 销毁代理并释放 `ProxyState`；跨线程调用仍报告不支持。

## Baseline / Authority Refs

- `Docs/SystemDesign/ReflectionTypeScript.md` 阶段三契约（208-223 行）。
- `Docs/Aegis/plans/2026-12-30-typescript-stage3.md`。
- 阶段一、二已提交基线 `64336fc`；当前 `next-steps` 工作区干净。
- `Programs/ReflectionCodeGen/TypeScript*.cs`、`Source/Runtime/Interop/**`、`Source/Tests/TypeScript/**`。

## Compatibility Boundary

- 阶段一、二已支持类型与行为保持；原有 15 项 CTest 与 Node 7/7、NodeNext 声明保持通过。
- 非 `TSSubclassable` 类继续拒绝 `extends`；非 `TSOverride` 方法不能被 JS 覆盖回派。
- `TSSubclassable` 只允许可派生且构造/销毁路径可访问的类；`final` 类/方法、非虚方法、private 构造生成期诊断。

## TDD Route

- Mode: off
- Decision: skipped
- Authority: 会话 Aegis TDD 配置
- Test posture: 阶段一、二回归 + 阶段三 Node 运行验收 + NodeNext 声明编译。
- Verification: `Scripts/ci.sh` 配置 Node 头文件与 TypeScript 编译器入口，Debug/Release 全部测试。

## Change Necessity

阶段一、二已明确拒绝 `TSSubclassable`/`TSOverride`；仅改文档不能实现 C++ 虚调用回派和 `super` 语义。最小边界是新增代理类/ProxyState/构造路径与脚本代理基类调用，并复用现有类型转换、对象包装和释放路径。

## Ripple Signal Triage

- 构造路径同时影响直接构造、继承构造、纯虚检查和对象包装，必须保持非子类构造行为。
- `super` 不能经虚拟分派，否则会递归回派；需要生成基类限定调用并与普通原生对象的虚分派区分。
- JS 异常不能跨越 N-API 帧；回派边界需清理 pending exception 并转 C++ 异常；C++ 异常再由既有 NAPI 边界转 JS Error。
- 脚本代理生命周期依赖弱引用避免循环引用；释放后调用不得继续访问 JS 对象。

## Execution Readiness View

- Intent Lock: TypeScript 继承、虚函数重写、super、纯虚检查与异常映射可用。
- Scope Fence: 不实现跨线程回派、其他 JS 宿主、接口/委托宏。
- Baseline Lock: `next-steps` @ `64336fc`，工作区干净。
- Approved Behavior: 以设计阶段三章节为准。
- Owner / Contract Constraints: ProxyState 归 Interop；代理类/工厂/元数据归生成器；对象包装与 N-API 回调归 Interop。
- Compatibility Boundary: 阶段一、二 15 项 CTest/Node 7/7/NodeNext 保持。
- Retirement Boundary: 无旧路径删除。
- Task Batches: ProxyState/NAPI → 生成器代理与扫描诊断 → 夹具/Node/NodeNext → 文档/审查/收口。
- Test Obligations: 阶段一、二回归、TS 继承构造/回派/super/纯虚/异常/释放、NodeNext。
- Review Gates: 独立审查与最终 diff。
- Drift / Rewind Rules: 阶段外能力或新公共契约回到设计。
- Evidence Required Before Completion: CI、Node、tsc、审查、工作区状态。

## Tasks

### 1. Interop ProxyState 与 N-API 回派

文件：`Source/Runtime/Interop/Registry.h/.cpp`、`NAPI.cpp`。

新增 `ProxyState`、`ProxyCallbacks`、`TypeExport::CreateProxy`、`Method::PureVirtual/ReturnType/InvokeBaseObject`、`TypeExport::ConstructorPublic`（或等价访问元数据）；实现脚本代理构造、纯虚检查、弱引用 JS 对象、`HasOverride`/`Invoke`、JS 异常转 C++、脚本代理基类方法调用、释放/身份保持。

### 2. 生成器扫描诊断与代理类生成

文件：`Programs/ReflectionCodeGen/TypeScriptModels.cs`、`TypeScriptScanner.cs`、`TypeScriptGenerator.cs`、`Generator.cs`。

接受 `TSSubclassable`/`TSOverride`，诊断 final/非虚/static/非子类/private 构造/纯虚未开放等；生成代理类、`CreateProxy`、`InvokeBaseObject`、`AdoptProxy`、`ProxyState` 调用、protected constructor d.ts 与元数据；保持阶段一、二行为。

### 3. 夹具与 Node/NodeNext 验收

文件：`Source/Tests/TypeScript/Fixture.h/.cpp`、`test.mjs`、`Consumer.mts`、`CheckScan.cmake`。

增加 TSSubclassable 基类、TSOverride 虚方法、protected/public 构造、`super` 调用、纯虚缺失/实现、JS 抛异常、代理 dispose/GC、非子类拒绝、阶段一、二回归用例。

### 4. 文档、审查与收口

同步设计/README/构建文档为“阶段一、二、三已实现”，更新 Aegis 计划/工作记录，运行最终 Debug/Release/Node/NodeNext 验收并做独立审查。

## Plan Pressure Test

ProxyState 保持 Interop 单一所有者，生成器只生成代理类和类型转换；`super` 通过非虚基类适配器避免递归；脚本代理弱引用 JS 对象避免循环；构造/释放与现有 ObjectRecord 所有权模型兼容。风险集中在 N-API pending exception、代理虚表、弱引用生命周期和多继承/继承层级，需真实 Node 与独立审查覆盖。

## 实施结果

- `Scripts/ci.sh`：Debug 16/16、Release 16/16 通过（含 TypeScriptScan、TypeScript Node 12/12、TypeScriptGC、TypeScriptDeclarations NodeNext）。
- 独立审查发现并修复回派期间 dispose UAF、纯虚签名顶层 cv 匹配、纯虚直接调用范围、抽象类构造可见性、混合构造可见性、转换重入生命周期、单次回派读取 JS getter 等；`throw()`/`noexcept(true)` 按 non-throwing 规范拒绝，`noexcept(false)` 允许。剩余低严重度为错误上下文/构造参数名、复杂 computed noexcept 诊断边界。
- 热路径优化：安装期解析原生元数据、回调参数内联缓冲、单次回派读取 getter、常见标量快路径。Release/Node v24.22.3/固定 CPU 13 三轮对照中位数：标量 275→117 ns、成员 381→224 ns、属性 215→109 ns、虚回派 1201→739 ns、vector256 63.1→31.4 µs；构造释放基本持平，不宣称改善。
- 阶段三已完成；跨线程回派、其他 JS 宿主、接口/委托宏仍不支持。
