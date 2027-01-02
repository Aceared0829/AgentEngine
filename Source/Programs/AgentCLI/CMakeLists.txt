# CLI 仅扫描导出命令，资源对象由宿主解析。
add_library(AgentCLICommands STATIC Commands/Text.cpp Commands/Text.h Commands/Assets.cpp Commands/Assets.h
    Commands/Scalars.cpp Commands/Scalars.h Commands/ScalarTypes.h Commands/Members.cpp Commands/Members.h
    Commands/Counter.cpp Commands/Counter.h)
target_link_libraries(AgentCLICommands PUBLIC AgentEngine::CLI)
target_include_directories(AgentCLICommands PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
agent_enable_reflection(AgentCLICommands HEADERS Commands/Text.h Commands/Assets.h Commands/Scalars.h
    Commands/Counter.h
    BODY_HEADERS Commands/Members.h)

add_executable(AgentCLI Main.cpp)
target_link_libraries(AgentCLI PRIVATE AgentCLICommands AgentEngine::IPC)
