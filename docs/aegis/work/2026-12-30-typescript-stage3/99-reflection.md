# TypeScript 绑定阶段三实施 - Reflection

## 完成范围

阶段三已实现并通过真实 Node 与 NodeNext 声明消费验收：`TSSubclassable`/`TSOverride`、C++ 代理、虚调用回派、`super` 非虚基类调用、纯虚缺失检查、JS 异常转 C++ 异常、protected/public 构造与代理释放/GC。阶段一、二行为保持。

## 关键经验

- `super.Method()` 不能经 `InvokeObject` 的虚分派，否则会再次进入代理 override 造成递归；需要生成 `InvokeBaseObject` 做限定基类调用，且仅脚本代理使用，普通 C++ 派生对象保留虚分派。
- 代理不能持有强引用 JS 派生对象，否则与 JS 包装持有代理形成循环；使用 weak `napi_ref`，并在回派前复制 Runtime/Export/Env 局部，避免上下文提前释放。
- 回派期间 `dispose()` 必须拒绝或延迟，否则代理与 ProxyState 在调用栈中被销毁造成 UAF。ProxyState 活动深度与 ObjectRecord 共享所有权是有效保护。
- 纯虚签名匹配需忽略值形参顶层 cv；抽象 `TSSubclassable` 类的构造应按 protected 开放给 `super()`，不能发布可 `new` 的误导声明。
- JS pending exception 必须在回派边界清理后转 C++ 异常，并统一为 `INTERNAL_ERROR` 错误码。

## 验证

- `Scripts/ci.sh`：Debug 16/16、Release 16/16 通过。
- 直接 Node：12/12；TypeScriptGC 单独通过；TypeScript 5.9 NodeNext 声明编译通过。
- 独立只读审查发现高严重度回派期间 dispose UAF 等；本轮进一步修复 `throw()` 非抛出规范、混合构造可见性、受保护基类 `super` 访问、回派单次 getter 读取、转换重入接收方复核与参数保活、缺失发布 `.node` 恢复及宿主 Node 头文件传递，并补回归用例。
- Release 性能对照（Node v24.22.3，固定 CPU 13，三轮交替、每轮 7 样本）中位数：标量 275→117 ns、成员 381→224 ns、属性 215→109 ns、虚回派 1201→739 ns、vector256 63.1→31.4 µs；构造释放基本持平，未宣称改善。
- `git diff --check` 与 Aegis workspace check 通过。

## 剩余边界

跨线程回派、其他 JS 宿主、接口/委托宏仍未实现。低严重度剩余：错误上下文/构造参数名、复杂 computed noexcept 规范诊断边界；未做多 worker 压力测试。工作区改动未提交，提交/合并由用户决定。
