function(agent_set_test_sanitizer_env test)
    # 让可执行文件自带的 ASan 运行时保持在初始库列表首位，并让 UBSan 报告直接失败。
    if(AGENT_ENABLE_SANITIZERS)
        set_tests_properties(${test} PROPERTIES
            ENVIRONMENT "LD_PRELOAD=;UBSAN_OPTIONS=${AGENT_UBSAN_OPTIONS}")
    endif()
endfunction()

add_executable(AgentDelegateTests Reflection/DelegateTest.cpp)
target_link_libraries(AgentDelegateTests PRIVATE AgentEngine::AgentEngine)
add_test(NAME AgentEngine.Delegate COMMAND AgentDelegateTests)
agent_set_test_sanitizer_env(AgentEngine.Delegate)

add_executable(AgentEngineTests VersionTest.cpp)
target_link_libraries(AgentEngineTests PRIVATE AgentEngine::AgentEngine)
target_compile_definitions(AgentEngineTests PRIVATE EXPECTED_VERSION="${PROJECT_VERSION}")
add_test(NAME AgentEngine.Version COMMAND AgentEngineTests)
agent_set_test_sanitizer_env(AgentEngine.Version)

foreach(core_test IN ITEMS Cancellation ThreadPool Log ByteBuffer Json Base64)
    add_executable(AgentCore${core_test}Tests Core/${core_test}Test.cpp)
    target_link_libraries(AgentCore${core_test}Tests PRIVATE AgentEngine::AgentEngine)
    add_test(NAME AgentEngine.Core.${core_test} COMMAND AgentCore${core_test}Tests)
    agent_set_test_sanitizer_env(AgentEngine.Core.${core_test})
endforeach()

if(TARGET AgentHeaderTool)
    set(AGENT_NODE_INCLUDE_DIR "" CACHE PATH "Node.js include directory containing node_api.h")
    find_program(AGENT_NODE_EXECUTABLE NAMES node)
    find_path(AGENT_NODE_HEADERS node_api.h
        HINTS "${AGENT_NODE_INCLUDE_DIR}"
        PATH_SUFFIXES include/node)
    if(AGENT_NODE_EXECUTABLE AND AGENT_NODE_HEADERS)
        set(AGENT_TS_TEST_ENABLED ON)
    else()
        set(AGENT_TS_TEST_ENABLED OFF)
        message(STATUS "TypeScript tests require node and Node headers; set AGENT_NODE_INCLUDE_DIR to enable them")
    endif()
    if(AGENT_TS_TEST_ENABLED OR AGENT_ENABLE_QUICKJS)
        add_subdirectory(TypeScript)
    endif()
    if(AGENT_ENABLE_QUICKJS)
        add_subdirectory(Interop)
    endif()
    add_subdirectory(CrossModule)
endif()

if(TARGET AgentCLI)
    add_test(NAME AgentEngine.FirstScan COMMAND "${CMAKE_COMMAND}"
        -DTEST_SCAN=ON "-DDOTNET=${AGENT_TOOL_RUNNER}" "-DTOOL=${AGENT_HEADER_TOOL}"
        "-DRESOURCE=${AGENT_CLANG_RESOURCE_DIR}" "-DINCLUDE=${PROJECT_BINARY_DIR}/Source/Runtime/include"
        "-DHEADER=${PROJECT_SOURCE_DIR}/Source/Programs/AgentCLI/Commands/Text.h"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Reflection/Check.cmake")
    add_test(NAME AgentEngine.CLI COMMAND "${CMAKE_COMMAND}"
        "-DCLI=$<TARGET_FILE:AgentCLI>" -P "${CMAKE_CURRENT_SOURCE_DIR}/Reflection/Check.cmake")
    agent_set_test_sanitizer_env(AgentEngine.CLI)
endif()

if(TARGET AgentHeaderTool)
    find_program(AGENT_DOTNET_EXECUTABLE dotnet)
    if(AGENT_DOTNET_EXECUTABLE)
        add_test(NAME AgentEngine.CodeGenTests
            COMMAND "${AGENT_DOTNET_EXECUTABLE}" test
                "${PROJECT_SOURCE_DIR}/Programs/ReflectionCodeGen.Tests/ReflectionCodeGen.Tests.csproj"
                --configuration Release --nologo
                --artifacts-path "${CMAKE_BINARY_DIR}/CodeGenTests")
    endif()
    add_test(NAME AgentEngine.GeneratorScenarios COMMAND "${CMAKE_COMMAND}"
        "-DDOTNET=${AGENT_TOOL_RUNNER}" "-DTOOL=${AGENT_HEADER_TOOL}"
        "-DRESOURCE=${AGENT_CLANG_RESOURCE_DIR}" "-DINCLUDE=${PROJECT_BINARY_DIR}/Source/Runtime/include"
        "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/GeneratorScenarios/$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Build/GeneratorScenarios.cmake")
endif()

if(TARGET AgentHeaderTool)
    add_executable(AgentTypeTests Reflection/TypesTest.cpp Reflection/Types.h)
    target_link_libraries(AgentTypeTests PRIVATE AgentEngine::AgentEngine)
    agent_enable_reflection(AgentTypeTests BODY_HEADERS Reflection/Types.h)
    add_test(NAME AgentEngine.Types COMMAND AgentTypeTests)
    agent_set_test_sanitizer_env(AgentEngine.Types)

    add_test(NAME AgentEngine.BuildScenarios COMMAND "${CMAKE_COMMAND}"
        "-DAGENT_SOURCE_DIR=${PROJECT_SOURCE_DIR}" "-DHOST_TOOL=${AGENT_HEADER_TOOL}"
        "-DTOOL_RUNNER=${AGENT_TOOL_RUNNER}" "-DRESOURCE=${AGENT_CLANG_RESOURCE_DIR}"
        "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/BuildScenarios/$<CONFIG>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/Build/Scenarios.cmake")
endif()

if(TARGET AgentHeaderTool)
    add_executable(AgentDynamicTests Reflection/DynamicTest.cpp Reflection/Dynamic.h)
    target_link_libraries(AgentDynamicTests PRIVATE AgentEngine::AgentEngine)
    agent_enable_reflection(AgentDynamicTests BODY_HEADERS Reflection/Dynamic.h Reflection/Multiple.h)
    add_test(NAME AgentEngine.Dynamic COMMAND AgentDynamicTests)
    agent_set_test_sanitizer_env(AgentEngine.Dynamic)

endif()

if(TARGET AgentHeaderTool)
    add_executable(AgentLifetimeTests Reflection/LifetimeTest.cpp Reflection/Lifetime.h)
    target_link_libraries(AgentLifetimeTests PRIVATE AgentEngine::AgentEngine)
    agent_enable_reflection(AgentLifetimeTests BODY_HEADERS Reflection/Lifetime.h)
    add_test(NAME AgentEngine.Lifetime COMMAND AgentLifetimeTests)
    agent_set_test_sanitizer_env(AgentEngine.Lifetime)
endif()

if(TARGET AgentHeaderTool)
    add_executable(AgentCollectionTests Reflection/CollectionsTest.cpp Reflection/Collections.h)
    target_link_libraries(AgentCollectionTests PRIVATE AgentEngine::AgentEngine)
    agent_enable_reflection(AgentCollectionTests BODY_HEADERS Reflection/Collections.h)
    add_test(NAME AgentEngine.Collections COMMAND AgentCollectionTests)
    agent_set_test_sanitizer_env(AgentEngine.Collections)
endif()

if(TARGET AgentCLICommands)
    add_executable(AgentCommandRegistryTests Reflection/CommandRegistryTest.cpp)
    target_link_libraries(AgentCommandRegistryTests PRIVATE AgentEngine::CLI)
    add_test(NAME AgentEngine.CommandRegistry COMMAND AgentCommandRegistryTests)
    agent_set_test_sanitizer_env(AgentEngine.CommandRegistry)

    add_executable(AgentHostTests Reflection/HostIntegrationTest.cpp Reflection/HostIntegration.h)
    target_link_libraries(AgentHostTests PRIVATE AgentCLICommands)
    agent_enable_reflection(AgentHostTests BODY_HEADERS Reflection/HostIntegration.h)
    add_test(NAME AgentEngine.HostIntegration COMMAND AgentHostTests)
    agent_set_test_sanitizer_env(AgentEngine.HostIntegration)
    foreach(mode IN ITEMS value reference)
        add_test(NAME AgentEngine.Overload.${mode} COMMAND "${CMAKE_COMMAND}"
            "-DHOST=$<TARGET_FILE:AgentHostTests>" "-DMODE=${mode}" "-DINPUT=example"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/Reflection/CheckOverload.cmake")
        agent_set_test_sanitizer_env(AgentEngine.Overload.${mode})
    endforeach()
endif()

if(TARGET AgentEngineProtocol)
    add_executable(AgentProtocolJsonRpcTests Protocol/JsonRpcTest.cpp)
    target_link_libraries(AgentProtocolJsonRpcTests PRIVATE AgentEngine::Protocol)
    add_test(NAME AgentEngine.Protocol.JsonRpc COMMAND AgentProtocolJsonRpcTests)
    agent_set_test_sanitizer_env(AgentEngine.Protocol.JsonRpc)
endif()

if(AGENT_LOCAL_IPC_SUPPORTED AND TARGET AgentEngineIPC)
    add_executable(AgentIpcLocalIpcTests IPC/LocalIpcTransportTest.cpp)
    target_link_libraries(AgentIpcLocalIpcTests PRIVATE AgentEngine::IPC)
    add_test(NAME AgentEngine.IPC.LocalTransport COMMAND AgentIpcLocalIpcTests)
    agent_set_test_sanitizer_env(AgentEngine.IPC.LocalTransport)
endif()

if(TARGET AgentHeaderTool)
    add_executable(AgentJsonReflectionTests Reflection/JsonTest.cpp Reflection/JsonTypes.h)
    target_link_libraries(AgentJsonReflectionTests PRIVATE AgentEngine::AgentEngine)
    agent_enable_reflection(AgentJsonReflectionTests BODY_HEADERS Reflection/JsonTypes.h)
    add_test(NAME AgentEngine.Reflection.Json COMMAND AgentJsonReflectionTests)
    agent_set_test_sanitizer_env(AgentEngine.Reflection.Json)
endif()

if(TARGET AgentHeaderTool)
    add_executable(AgentStructuredCliTests Reflection/StructuredCliTest.cpp Reflection/StructuredCli.h)
    target_link_libraries(AgentStructuredCliTests PRIVATE AgentEngine::CLI)
    agent_enable_reflection(AgentStructuredCliTests BODY_HEADERS Reflection/StructuredCli.h)
    add_test(NAME AgentEngine.StructuredCli COMMAND AgentStructuredCliTests)
    agent_set_test_sanitizer_env(AgentEngine.StructuredCli)
endif()

if(TARGET AgentEngineProtocol)
    add_executable(AgentProtocolMcpTests Protocol/McpServerTest.cpp)
    target_link_libraries(AgentProtocolMcpTests PRIVATE AgentEngine::Protocol)
    add_test(NAME AgentEngine.Protocol.Mcp COMMAND AgentProtocolMcpTests)
    agent_set_test_sanitizer_env(AgentEngine.Protocol.Mcp)
endif()

if(AGENT_LOCAL_IPC_SUPPORTED AND TARGET AgentEngineIPC AND TARGET AgentCLI)
    add_executable(AgentIpcMultiProcessTests IPC/MultiProcessCliTest.cpp)
    target_link_libraries(AgentIpcMultiProcessTests PRIVATE AgentEngine::IPC)
    target_compile_definitions(AgentIpcMultiProcessTests PRIVATE "AGENT_CLI_PATH=\"$<TARGET_FILE:AgentCLI>\"")
    add_test(NAME AgentEngine.IPC.MultiProcess COMMAND AgentIpcMultiProcessTests)
    agent_set_test_sanitizer_env(AgentEngine.IPC.MultiProcess)
endif()
