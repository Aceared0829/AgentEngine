# TypeScript 绑定阶段二实施 - Reflection

## 完成范围

阶段二已实现并通过真实 Node 与 NodeNext 声明消费验收：容器按值映射、`std::optional`、返回 `std::unique_ptr<T>` 的所有权转移；阶段一值导出/类句柄行为保持。阶段三继承与虚函数重写仍未实施。

## 关键经验

- move-only `std::unique_ptr` 不能放入 `std::any`；在生成适配器中通过 `TypeAccess<T>::Adopt` 转为 `DynamicObject`，再以带 `Owned` 的 `NativeObject` 进入现有包装/释放路径，避免改变反射运行时结果类型。
- 容器/optional 的递归转换放在 `ValueDescriptor`：生成器登记类型形状与类型擦除回调，N-API 只负责 JS 值迭代与递归分派；同形描述跨模块幂等，异形冲突拒绝。
- 阶段一共享反射兼容需要守住：`TSReadOnly` 只约束 TS 导出，不并入原生反射 `bReadOnly`；`TSReadWrite` 仍由生成期诊断和运行期类型检查约束。
- 测试需覆盖真实 Node 运行和 TypeScript NodeNext 声明消费，并保留阶段一 12 项基础回归。

## 验证

- `Scripts/ci.sh`（设置 Node 头文件与 TypeScript 编译器入口）：Debug 15/15、Release 15/15。
- 直接 `node --test`：7/7。
- TypeScript 5.9.3 NodeNext：`Consumer.mts` 编译通过。
- 独立只读审查：无阻断/高/中严重度问题；低成本项已处理，剩余为低严重度错误上下文/构造参数名等。
- `git diff --check` 与 Aegis workspace check 通过。

## 剩余边界

阶段三未实现；未做 GC/多 worker 压力测试；嵌套容器错误仍可能缺少元素下标/键上下文；构造函数参数错误暂用序号而非参数名。Node 头文件和 TypeScript 编译器是可选验收依赖。工作区改动未提交，提交/合并由用户决定。
