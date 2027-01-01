add_library(AgentCoreModule STATIC CoreModule.cpp CoreModule.h)
target_link_libraries(AgentCoreModule PUBLIC AgentEngine::AgentEngine)
target_include_directories(AgentCoreModule PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
agent_enable_reflection(AgentCoreModule TS BODY_HEADERS CoreModule.h)

add_library(AgentAppModule STATIC AppModule.cpp AppModule.h)
target_link_libraries(AgentAppModule PUBLIC AgentEngine::AgentEngine AgentCoreModule)
target_include_directories(AgentAppModule PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
agent_enable_reflection(AgentAppModule TS BODY_HEADERS AppModule.h
    DEPENDS AgentCoreModule
    TS_IMPORT_MAP AgentCoreModule=./AgentCoreModule.mjs)

set(AGENT_CROSS_TEST_ENV)
if(AGENT_ENABLE_SANITIZERS)
    if(NOT DEFINED AGENT_ASAN_RUNTIME OR AGENT_ASAN_RUNTIME STREQUAL "")
        agent_detect_asan_runtime(AGENT_ASAN_RUNTIME)
    endif()
    set(AGENT_CROSS_TEST_ENV
        "LD_PRELOAD=${AGENT_ASAN_RUNTIME}"
        "ASAN_OPTIONS=detect_leaks=0"
        "UBSAN_OPTIONS=${AGENT_UBSAN_OPTIONS}")
endif()

if(AGENT_TS_TEST_ENABLED)
    # 先声明上游 addon，使其导出路径可供下游自动导入路径计算。
    agent_add_typescript_module(AgentCoreAddon
        MODULE AgentCoreModule
        SOURCES CoreAddon.cpp
        LIBRARIES AgentCoreModule
        EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts"
        GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated/Reflection/AgentCoreModule/$<CONFIG>/ts")
endif()

# 验证未提供 TS_IMPORT_MAP 时 CMake 按最终导出目录自动生成上游导入路径。
add_library(AgentAppAutoModule STATIC AutoModule.cpp AutoModule.h)
target_link_libraries(AgentAppAutoModule PUBLIC AgentEngine::AgentEngine AgentCoreModule)
target_include_directories(AgentAppAutoModule PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
agent_enable_reflection(AgentAppAutoModule TS BODY_HEADERS AutoModule.h
    DEPENDS AgentCoreModule
    TS_EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts")

if(AGENT_TS_TEST_ENABLED)
    agent_add_typescript_module(AgentAppAddon
        MODULE AgentAppModule
        SOURCES AppAddon.cpp
        LIBRARIES AgentAppModule
        EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts"
        GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated/Reflection/AgentAppModule/$<CONFIG>/ts")

    agent_add_typescript_module(AgentCombinedAddon
        MODULE AgentCombinedModule
        SOURCES CombinedAddon.cpp
        LIBRARIES AgentCoreModule AgentAppModule
        EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts")

    agent_add_typescript_module(AgentAppAutoAddon
        MODULE AgentAppAutoModule
        SOURCES AutoAddon.cpp
        LIBRARIES AgentAppAutoModule
        EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts"
        GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated/Reflection/AgentAppAutoModule/$<CONFIG>/ts")

    add_test(NAME AgentEngine.CrossModuleNode
        COMMAND "${CMAKE_COMMAND}" -E env
            ${AGENT_CROSS_TEST_ENV}
            "AGENT_TS_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/ts"
            "${AGENT_NODE_EXECUTABLE}" --test
            "${CMAKE_CURRENT_SOURCE_DIR}/cross-acceptance.node.mjs")

    if(AGENT_TSC_EXECUTABLE)
        configure_file(CrossConsumer.mts "${CMAKE_CURRENT_BINARY_DIR}/CrossConsumer.mts" COPYONLY)
        add_test(NAME AgentEngine.CrossModuleAutoImport
            COMMAND "${AGENT_NODE_EXECUTABLE}" "${AGENT_TSC_EXECUTABLE}" --noEmit --strict
                --module NodeNext --moduleResolution NodeNext --target ES2022
                --lib ES2022,ESNext.Disposable
                "${CMAKE_CURRENT_BINARY_DIR}/ts/AgentAppAutoModule.d.mts")
        add_test(NAME AgentEngine.CrossModuleDeclarations
            COMMAND "${AGENT_NODE_EXECUTABLE}" "${AGENT_TSC_EXECUTABLE}" --noEmit --strict
                --module NodeNext --moduleResolution NodeNext --target ES2022
                --lib ES2022,ESNext.Disposable "${CMAKE_CURRENT_BINARY_DIR}/CrossConsumer.mts")
        set_tests_properties(AgentEngine.CrossModuleDeclarations PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endif()

if(AGENT_ENABLE_QUICKJS)
    add_executable(AgentCrossModuleQuickJSTests CrossModuleQuickJSTest.cpp)
    target_link_libraries(AgentCrossModuleQuickJSTests PRIVATE
        AgentCoreModule
        AgentAppModule
        AgentEngine::InteropQuickJS
        AgentEngine::Interop)
    target_compile_definitions(AgentCrossModuleQuickJSTests PRIVATE
        AGENT_CROSS_ACCEPTANCE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/cross-acceptance.mjs")
    add_test(NAME AgentEngine.CrossModuleQuickJS COMMAND AgentCrossModuleQuickJSTests)
    agent_set_test_sanitizer_env(AgentEngine.CrossModuleQuickJS)
endif()
