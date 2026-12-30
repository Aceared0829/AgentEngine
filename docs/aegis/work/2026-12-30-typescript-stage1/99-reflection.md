# TypeScript 绑定阶段一实施 - Reflection

## 完成范围

阶段一已实现并通过真实 Node 与 NodeNext 声明消费验收：TS 标签扫描、`.d.ts`/`.d.mts`/`.mjs`/C++ 适配生成、Interop N-API 运行时、CMake addon 接入和端到端测试。阶段二容器/所有权转移与阶段三继承重写未实施。

## 关键经验

- 最早的 CTest Node `Passed` 是假绿：`cmake -E environment` 只打印环境。改为 `cmake -E env` 后，又发现 addon 未注册、ESM 产物未复制等独立问题。最终同时使用直接 `node --test` 和 verbose CTest，避免只相信测试名称。
- 跨语言引用不能按值复制后借用地址。const 引用统一使用 `reference_wrapper<const T>`，并在反射匹配层保留历史值参数兼容；类引用字段/静态引用变量在阶段一明确拒绝。
- 回调数据必须与 JS 函数对象同生共死，不能只绑定到可能被回收的原型或 owner。方法与 accessor 均改为函数对象自身持有数据。
- 声明可消费性与运行时可用性同样重要。`.d.mts`、ambient 枚举声明、只读视图和 `Symbol.dispose` 由 TypeScript 5.9 NodeNext 编译验证。

## 验证

- `Scripts/ci.sh`：Debug 15/15、Release 15/15。
- 直接 `node --test`：6/6。
- TypeScript 5.9.3 NodeNext：`Consumer.mts` 编译通过。
- 独立只读审查：最终无阶段一阻断问题。
- `git diff --check` 与 Aegis workspace check 通过。

## 剩余边界

未做 GC 压力、多 worker、其他 JS 宿主或阶段二/三验证。Node 头文件和 TypeScript 编译器是可选验收依赖；缺少时相应测试明确跳过。工作区改动未提交，提交/合并由用户决定。
