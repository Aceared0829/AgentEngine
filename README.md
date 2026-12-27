# AgentEngine

跨平台 C++23 Agent 运行时基础内核库。当前骨架提供静态库和版本查询接口。

## 构建与测试

需要 CMake 3.21 或更高版本和支持 C++23 的编译器。预设使用 Ninja。

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

将三条命令中的 `debug` 换成 `release` 即可验证 Release 构建。

## 集成

将仓库放到宿主项目的 `AgentEngine/` 目录，在定义宿主目标后添加以下配置。

```cmake
add_subdirectory(AgentEngine)
target_link_libraries(MyApp PRIVATE AgentEngine::AgentEngine)
```

将 `MyApp` 换成宿主目标名。包含 `<AgentEngine/Version.h>` 后即可调用 `AgentEngine::GetVersion()`。

公共头文件放在 `Source/AgentEngine/Public/AgentEngine/`，内部实现放在 `Source/AgentEngine/Private/`，测试放在 `Source/Tests/`。
