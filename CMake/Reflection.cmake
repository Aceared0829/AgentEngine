# 构建工具配置挂到目标上，允许 add_subdirectory 的上层宿主使用同一套生成函数。
set_target_properties(AgentHeaderTool PROPERTIES
    AGENT_PROGRAM "${AGENT_HEADER_TOOL}"
    AGENT_RUNNER "${AGENT_TOOL_RUNNER}"
    AGENT_RESOURCE "${AGENT_CLANG_RESOURCE_DIR}")

function(agent_enable_reflection target)
    get_target_property(AGENT_HEADER_TOOL AgentHeaderTool AGENT_PROGRAM)
    get_target_property(AGENT_TOOL_RUNNER AgentHeaderTool AGENT_RUNNER)
    get_target_property(AGENT_CLANG_RESOURCE_DIR AgentHeaderTool AGENT_RESOURCE)
    cmake_parse_arguments(REF "" "" "HEADERS;BODY_HEADERS" ${ARGN})
    if((NOT REF_HEADERS AND NOT REF_BODY_HEADERS) OR REF_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "Expected agent_enable_reflection(<target> HEADERS ...)")
    endif()
    set(headers)
    set(inputs)
    foreach(header IN LISTS REF_HEADERS)
        get_filename_component(path "${header}" ABSOLUTE)
        list(APPEND headers "${path}")
        list(APPEND inputs --header "${path}")
    endforeach()

    set(root "${CMAKE_CURRENT_BINARY_DIR}/Generated/Reflection/${target}/$<CONFIG>")
    set(outputs)
    foreach(header IN LISTS REF_BODY_HEADERS)
        get_filename_component(path "${header}" ABSOLUTE)
        file(RELATIVE_PATH relative "${CMAKE_CURRENT_SOURCE_DIR}" "${path}")
        if(relative MATCHES "^[.][.]/" OR NOT relative MATCHES "[.]h$")
            message(FATAL_ERROR "BODY_HEADERS requires a .h under the target directory: ${header}")
        endif()
        string(REGEX REPLACE "[.]h$" ".generated.h" relative "${relative}")
        set(body "${root}/include/${target}/${relative}")
        list(APPEND outputs "${body}")
        list(APPEND headers "${path}")
        list(APPEND inputs --body "${path}" "${body}")
    endforeach()
    if(outputs)
        target_include_directories(${target} PUBLIC "${root}/include")
    endif()

    # 将扫描参数限定在当前目标和配置，保留宿主的实际头文件搜索顺序。
    set(scan_flags)
    if(CMAKE_CXX_COMPILER_TARGET)
        list(APPEND scan_flags "--target=${CMAKE_CXX_COMPILER_TARGET}")
    elseif(CMAKE_CROSSCOMPILING AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -dumpmachine
            OUTPUT_VARIABLE triple OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
        list(APPEND scan_flags "--target=${triple}")
    endif()
    if(CMAKE_OSX_SYSROOT)
        list(APPEND scan_flags -isysroot "${CMAKE_OSX_SYSROOT}")
    elseif(CMAKE_SYSROOT_COMPILE)
        list(APPEND scan_flags "--sysroot=${CMAKE_SYSROOT_COMPILE}")
    elseif(CMAKE_SYSROOT)
        list(APPEND scan_flags "--sysroot=${CMAKE_SYSROOT}")
    endif()
    foreach(dir IN LISTS CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
        if(NOT dir MATCHES "/(gcc|clang)/[^/]+/[^/]*/?include(-fixed)?$")
            list(APPEND scan_flags -isystem "${dir}")
        endif()
    endforeach()
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    set(generated "${root}/src/${target}.reflection.generated.cpp")
    add_custom_command(OUTPUT "${generated}.stamp"
        BYPRODUCTS "${generated}" ${outputs}
        COMMAND ${AGENT_TOOL_RUNNER} "${AGENT_HEADER_TOOL}"
                ${inputs} --source-root "${CMAKE_CURRENT_SOURCE_DIR}" --module "${target}" --out "${generated}" --
                "-resource-dir=${AGENT_CLANG_RESOURCE_DIR}"
                ${scan_flags}
                "$<$<BOOL:$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>>:-I$<JOIN:$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>,;-I>>"
                "$<TARGET_PROPERTY:${target},COMPILE_OPTIONS>"
                "$<$<BOOL:$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>>:-D$<JOIN:$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>,;-D>>"
        DEPENDS AgentHeaderTool "${AGENT_HEADER_TOOL}" ${headers}
        DEPFILE "${generated}.d"
        COMMAND_EXPAND_LISTS VERBATIM)
    add_custom_target(${target}Reflection DEPENDS "${generated}.stamp")
    add_dependencies(${target} ${target}Reflection)
    # 将生成头纳入目标的源码模型，供 Rider 关联到当前配置的包含路径。
    target_sources(${target} PRIVATE "${generated}" ${outputs})
endfunction()
