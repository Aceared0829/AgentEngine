add_library(AgentTsFixture STATIC Fixture.cpp Fixture.h)
target_link_libraries(AgentTsFixture PUBLIC AgentEngine::AgentEngine)
target_include_directories(AgentTsFixture PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
agent_enable_reflection(AgentTsFixture TS BODY_HEADERS Fixture.h)

agent_add_typescript_module(AgentTsAddon
    MODULE AgentTsFixture
    SOURCES Addon.cpp
    LIBRARIES AgentTsFixture
    EXPORT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ts"
    GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/Generated/Reflection/AgentTsFixture/$<CONFIG>/ts")

set(AGENT_TS_TEST_ENV)
if(AGENT_ENABLE_SANITIZERS)
    set(agent_asan_probe_result 1)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpmachine
            OUTPUT_VARIABLE agent_asan_triple OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE agent_asan_probe_result)
        string(REGEX MATCH "^[^-]+" agent_asan_arch "${agent_asan_triple}")
        execute_process(
            COMMAND "${CMAKE_CXX_COMPILER}" "-print-file-name=libclang_rt.asan-${agent_asan_arch}.so"
            OUTPUT_VARIABLE agent_asan_runtime OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE agent_asan_probe_result)
        if(NOT agent_asan_probe_result EQUAL 0 OR NOT EXISTS "${agent_asan_runtime}")
            execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-resource-dir
                OUTPUT_VARIABLE agent_clang_resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE agent_asan_probe_result)
            if(agent_asan_probe_result EQUAL 0)
                set(agent_asan_runtime
                    "${agent_clang_resource_dir}/lib/linux/libclang_rt.asan-${agent_asan_arch}.so")
            endif()
        endif()
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libasan.so
            OUTPUT_VARIABLE agent_asan_runtime OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE agent_asan_probe_result)
    else()
        message(FATAL_ERROR "AGENT_ENABLE_SANITIZERS requires GCC or Clang")
    endif()
    if(NOT agent_asan_probe_result EQUAL 0 OR NOT EXISTS "${agent_asan_runtime}")
        message(FATAL_ERROR "Unable to locate the dynamic ASan runtime for ${CMAKE_CXX_COMPILER}")
    endif()
    message(STATUS "ASan runtime for Node tests: ${agent_asan_runtime}")
    set(AGENT_TS_TEST_ENV
        "LD_PRELOAD=${agent_asan_runtime}"
        "ASAN_OPTIONS=detect_leaks=0"
        "UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
endif()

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
