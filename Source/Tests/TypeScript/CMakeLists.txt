add_library(AgentTsFixture STATIC Fixture.cpp Fixture.h)
target_link_libraries(AgentTsFixture PUBLIC AgentEngine::AgentEngine)
target_include_directories(AgentTsFixture PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
agent_enable_reflection(AgentTsFixture TS BODY_HEADERS Fixture.h)

set(AGENT_TS_TEST_ENV)
if(AGENT_ENABLE_SANITIZERS)
    if(NOT DEFINED AGENT_ASAN_RUNTIME OR AGENT_ASAN_RUNTIME STREQUAL "")
        agent_detect_asan_runtime(AGENT_ASAN_RUNTIME)
    endif()
    message(STATUS "ASan runtime for Node tests: ${AGENT_ASAN_RUNTIME}")
    set(AGENT_TS_TEST_ENV
        "LD_PRELOAD=${AGENT_ASAN_RUNTIME}"
        "ASAN_OPTIONS=detect_leaks=0"
        "UBSAN_OPTIONS=${AGENT_UBSAN_OPTIONS}")
endif()

if(AGENT_TS_TEST_ENABLED)
    agent_add_typescript_module(AgentTsAddon
        MODULE AgentTsFixture
        SOURCES Addon.cpp
        LIBRARIES AgentTsFixture
        EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts"
        GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated/Reflection/AgentTsFixture/$<CONFIG>/ts")

    add_test(NAME AgentEngine.TypeScriptScan
        COMMAND "${CMAKE_COMMAND}"
            "-DDOTNET=${AGENT_TOOL_RUNNER}" "-DTOOL=${AGENT_HEADER_TOOL}"
            "-DRESOURCE=${AGENT_CLANG_RESOURCE_DIR}" "-DINCLUDE=${PROJECT_BINARY_DIR}/Source/Runtime/include"
            "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/ScanScenarios"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/CheckScan.cmake")

    add_test(NAME AgentEngine.TypeScript
        COMMAND "${CMAKE_COMMAND}" -E env
            ${AGENT_TS_TEST_ENV}
            "AGENT_TS_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/ts"
            "${AGENT_NODE_EXECUTABLE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/test.mjs")

    add_test(NAME AgentEngine.TypeScriptGC
        COMMAND "${CMAKE_COMMAND}" -E env
            ${AGENT_TS_TEST_ENV}
            "AGENT_TS_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/ts"
            "${AGENT_NODE_EXECUTABLE}" --expose-gc --test "${CMAKE_CURRENT_SOURCE_DIR}/test-gc.mjs")

    add_test(NAME AgentEngine.TypeScriptWorkers
        COMMAND "${CMAKE_COMMAND}" -E env
            ${AGENT_TS_TEST_ENV}
            "AGENT_TS_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/ts"
            "${AGENT_NODE_EXECUTABLE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/test-workers.mjs")

    add_test(NAME AgentEngine.TypeScriptDelegates
        COMMAND "${CMAKE_COMMAND}" -E env
            ${AGENT_TS_TEST_ENV}
            "AGENT_TS_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/ts"
            "${AGENT_NODE_EXECUTABLE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/test-delegates.mjs")

    add_test(NAME AgentEngine.TypeScriptAsync
        COMMAND "${CMAKE_COMMAND}" -E env
            ${AGENT_TS_TEST_ENV}
            "AGENT_TS_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/ts"
            "${AGENT_NODE_EXECUTABLE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/test-async.mjs")

    add_test(NAME AgentEngine.InteropSharedNode
        COMMAND "${CMAKE_COMMAND}" -E env
            ${AGENT_TS_TEST_ENV}
            "AGENT_TS_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/ts"
            "${AGENT_NODE_EXECUTABLE}" --test
            "${CMAKE_CURRENT_SOURCE_DIR}/../Interop/shared-acceptance.node.mjs")

    set(AGENT_TSC_EXECUTABLE "" CACHE FILEPATH "TypeScript tsc JavaScript entry point (executed with node)")
    if(AGENT_TSC_EXECUTABLE AND NOT EXISTS "${AGENT_TSC_EXECUTABLE}")
        message(FATAL_ERROR "AGENT_TSC_EXECUTABLE does not exist: ${AGENT_TSC_EXECUTABLE}")
    endif()
    if(AGENT_TSC_EXECUTABLE)
        configure_file(Consumer.mts "${CMAKE_CURRENT_BINARY_DIR}/Consumer.mts" COPYONLY)
        add_test(NAME AgentEngine.TypeScriptDeclarations
            COMMAND "${AGENT_NODE_EXECUTABLE}" "${AGENT_TSC_EXECUTABLE}" --noEmit --strict
                --module NodeNext --moduleResolution NodeNext --target ES2022
                --lib ES2022,ESNext.Disposable "${CMAKE_CURRENT_BINARY_DIR}/Consumer.mts")
        set_tests_properties(AgentEngine.TypeScriptDeclarations PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
endif()
