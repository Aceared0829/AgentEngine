cmake_minimum_required(VERSION 3.21)
project(AgentEngine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)

option(AGENT_ENABLE_SANITIZERS "Build AgentEngine targets with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(AGENT_ENABLE_WARNINGS "Enable -Wall -Wextra for AgentEngine targets" OFF)
option(AGENT_ENABLE_QUICKJS "Build the embedded QuickJS-NG Interop backend" OFF)
option(AGENT_ENABLE_REFLECTION_CACHE "Enable AgentHeaderTool incremental scan cache" ON)

function(agent_detect_asan_runtime out_var)
    set(agent_asan_result 1)
    set(agent_asan_runtime "")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libasan.so
            OUTPUT_VARIABLE agent_asan_runtime OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE agent_asan_result)
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-file-name=libclang_rt.asan.so
            OUTPUT_VARIABLE agent_asan_runtime OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE agent_asan_result)
        if(NOT agent_asan_result EQUAL 0 OR NOT EXISTS "${agent_asan_runtime}")
            execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpmachine
                OUTPUT_VARIABLE agent_asan_triple OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE agent_asan_result)
            if(agent_asan_result EQUAL 0)
                string(REGEX MATCH "^[^-]+" agent_asan_arch "${agent_asan_triple}")
                execute_process(
                    COMMAND "${CMAKE_CXX_COMPILER}" "-print-file-name=libclang_rt.asan-${agent_asan_arch}.so"
                    OUTPUT_VARIABLE agent_asan_runtime OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE agent_asan_result)
            endif()
        endif()
        if(NOT agent_asan_result EQUAL 0 OR NOT EXISTS "${agent_asan_runtime}")
            execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-resource-dir
                OUTPUT_VARIABLE agent_clang_resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE agent_asan_result)
            if(agent_asan_result EQUAL 0)
                set(agent_asan_runtime
                    "${agent_clang_resource_dir}/lib/linux/libclang_rt.asan-${agent_asan_arch}.so")
            endif()
        endif()
    else()
        message(FATAL_ERROR "AGENT_ENABLE_SANITIZERS requires GCC or Clang")
    endif()
    if(NOT agent_asan_result EQUAL 0 OR NOT EXISTS "${agent_asan_runtime}")
        message(FATAL_ERROR "Unable to locate the dynamic ASan runtime for ${CMAKE_CXX_COMPILER}")
    endif()
    set(${out_var} "${agent_asan_runtime}" PARENT_SCOPE)
endfunction()

if(PROJECT_IS_TOP_LEVEL)
    if(AGENT_ENABLE_SANITIZERS)
        agent_detect_asan_runtime(AGENT_ASAN_RUNTIME)
        set(AGENT_UBSAN_OPTIONS "print_stacktrace=1:halt_on_error=1")
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            add_compile_options(-shared-libasan)
            add_link_options(-shared-libasan)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                get_filename_component(agent_clang_asan_dir "${AGENT_ASAN_RUNTIME}" DIRECTORY)
                add_link_options("-Wl,-rpath,${agent_clang_asan_dir}")
            endif()
        endif()
    endif()
    if(AGENT_ENABLE_WARNINGS)
        add_compile_options(-Wall -Wextra)
    endif()
elseif(AGENT_ENABLE_SANITIZERS OR AGENT_ENABLE_WARNINGS)
    message(STATUS "AGENT_ENABLE_SANITIZERS and AGENT_ENABLE_WARNINGS only apply to top-level AgentEngine builds; ignoring for embedded build")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(AGENT_LOCAL_IPC_SUPPORTED ON)
else()
    set(AGENT_LOCAL_IPC_SUPPORTED OFF)
endif()

add_subdirectory(Source/Runtime)

option(AGENT_BUILD_CLI "Build AgentCLI and the C# reflection generator" ${PROJECT_IS_TOP_LEVEL})
option(AGENT_BUILD_TOOLS "Enable reflection generation without the CLI sample" ${AGENT_BUILD_CLI})
set(AGENT_HOST_TOOL "" CACHE FILEPATH "Prebuilt AgentHeaderTool executable for the build host")
if(AGENT_BUILD_TOOLS OR AGENT_BUILD_CLI)
    add_subdirectory(Programs/AgentHeaderTool)
    include(CMake/Reflection.cmake)
endif()
if(AGENT_BUILD_CLI)
    add_subdirectory(Source/Programs/AgentCLI)
endif()

if(PROJECT_IS_TOP_LEVEL)
    option(BUILD_TESTING "Build AgentEngine tests" ON)
    if(BUILD_TESTING)
        enable_testing()
        add_subdirectory(Source/Tests)
    endif()
endif()
