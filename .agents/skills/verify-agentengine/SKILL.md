---
name: verify-agentengine
description: >-
  验证 AgentEngine 改动是否满足合并或发布门槛时使用。
  覆盖 C# 代码生成器单测、Debug/Release/ASan+UBSan 构建测试、0 warning 检查、Node 与 QuickJS 双后端验收及零引擎头依赖检查。
---

# AgentEngine 标准验证清单

## 1. C# 代码生成器单测
```sh
dotnet test Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj -c Release --nologo
```

## 2. Debug / Release 与警告门槛（Node + QuickJS）
如本机具备 Node 头文件、`tsc` 与 QuickJS 源码，全部开启后运行：
```sh
AGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
AGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js" \
AGENT_ENABLE_QUICKJS=ON \
AGENT_QUICKJS_SOURCE_DIR="$PWD/build/quickjs-src/quickjs" \
Scripts/ci.sh
```
确认干净构建日志中仓库目标的 `warning:` 数量为 0（第三方 QuickJS 除外）。

## 3. ASan + UBSan 验证
```sh
cmake --preset asan \
  -DAGENT_NODE_INCLUDE_DIR="$PWD/build/node/node-v24.22.3/include/node" \
  -DAGENT_TSC_EXECUTABLE="$PWD/build/node/typescript/package/lib/tsc.js" \
  -DAGENT_ENABLE_QUICKJS=ON \
  -DAGENT_QUICKJS_SOURCE_DIR="$PWD/build/quickjs-src/quickjs"
cmake --build --preset asan
ctest --preset asan --output-on-failure
```

## 4. 架构红线快速核查
检查公共互操作头与生成适配代码不含具体 JS 引擎或 UI 头引用：
```sh
grep -rnE "node_api|quickjs|imgui|RmlUi|SDL" \
  Source/Runtime/Interop/Registry.h \
  build/debug/Generated/Reflection/*/*/ts/*.ts.generated.cpp 2>/dev/null || true
```
预期无匹配输出。

## 5. 环境缺失说明原则
若当前环境缺少 Node 头文件、`tsc` 或 QuickJS 源码，必须明确报告跳过项与原因，严禁将跳过视为通过。
