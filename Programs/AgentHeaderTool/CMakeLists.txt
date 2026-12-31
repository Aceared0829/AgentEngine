find_program(CLANG_EXECUTABLE clang REQUIRED)
execute_process(COMMAND "${CLANG_EXECUTABLE}" -print-resource-dir
    OUTPUT_VARIABLE resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)

# 预编译的构建机程序可用于交叉构建和离线构建，不触发 NuGet 还原。
set(AGENT_HOST_TOOL_RUNNER "" CACHE STRING "Optional launcher for a prebuilt AgentHeaderTool (for example dotnet)")
set(AGENT_CLANG_RESOURCE_DIR "${resource_dir}" PARENT_SCOPE)
if(AGENT_HOST_TOOL)
    if(NOT EXISTS "${AGENT_HOST_TOOL}")
        message(FATAL_ERROR "AGENT_HOST_TOOL does not exist: ${AGENT_HOST_TOOL}")
    endif()
    add_custom_target(AgentHeaderTool DEPENDS "${AGENT_HOST_TOOL}")
    set(AGENT_HEADER_TOOL "${AGENT_HOST_TOOL}" PARENT_SCOPE)
    set(AGENT_TOOL_RUNNER "${AGENT_HOST_TOOL_RUNNER}" PARENT_SCOPE)
    return()
endif()
find_program(DOTNET_EXECUTABLE dotnet REQUIRED)
set(AGENT_TOOL_RUNNER "${DOTNET_EXECUTABLE}" PARENT_SCOPE)
set(tool_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
set(tool "${tool_dir}/out/AgentHeaderTool.dll")
add_custom_command(OUTPUT "${tool}"
    COMMAND "${DOTNET_EXECUTABLE}" build "${CMAKE_CURRENT_SOURCE_DIR}/AgentHeaderTool.csproj"
            --artifacts-path "${tool_dir}/artifacts" --output "${tool_dir}/out" --configuration Release
    DEPENDS AgentHeaderTool.csproj Program.cs
            ../ReflectionCodeGen/Scanner.cs
            ../ReflectionCodeGen/Types.cs
            ../ReflectionCodeGen/Generator.cs
            ../ReflectionCodeGen/TypeScriptModels.cs
            ../ReflectionCodeGen/TypeScriptScanner.cs
            ../ReflectionCodeGen/TypeScriptGenerator.cs
    VERBATIM)
add_custom_target(AgentHeaderTool DEPENDS "${tool}")
set(AGENT_HEADER_TOOL "${tool}" PARENT_SCOPE)
set(AGENT_CLANG_RESOURCE_DIR "${resource_dir}" PARENT_SCOPE)
