# 构建工具配置挂到目标上，允许 add_subdirectory 的上层宿主使用同一套生成函数。
set_target_properties(AgentHeaderTool PROPERTIES
    AGENT_PROGRAM "${AGENT_HEADER_TOOL}"
    AGENT_RUNNER "${AGENT_TOOL_RUNNER}"
    AGENT_RESOURCE "${AGENT_CLANG_RESOURCE_DIR}")

function(agent_enable_reflection target)
    get_target_property(AGENT_HEADER_TOOL AgentHeaderTool AGENT_PROGRAM)
    get_target_property(AGENT_TOOL_RUNNER AgentHeaderTool AGENT_RUNNER)
    get_target_property(AGENT_CLANG_RESOURCE_DIR AgentHeaderTool AGENT_RESOURCE)
    cmake_parse_arguments(PARSE_ARGV 1 REF "TS" "TS_EXPORT_DIR" "HEADERS;BODY_HEADERS;DEPENDS;TS_IMPORT_MAP")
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
    set(meta "${root}/src/${target}.reflection-meta.json")
    set(meta_depends)
    set(dep_targets)
    set(dep_reflection_targets)
    foreach(dep IN LISTS REF_DEPENDS)
        if(NOT TARGET "${dep}")
            message(FATAL_ERROR "agent_enable_reflection DEPENDS target not found: ${dep}")
        endif()
        get_target_property(dep_meta "${dep}" AGENT_REFLECTION_META)
        if(NOT dep_meta)
            message(FATAL_ERROR "agent_enable_reflection DEPENDS target has no reflection metadata: ${dep}")
        endif()
        list(APPEND meta_depends "${dep_meta}")
        list(APPEND dep_targets "${dep}")
        get_target_property(dep_upstream_metas "${dep}" AGENT_REFLECTION_META_DEPENDS)
        if(dep_upstream_metas)
            list(APPEND meta_depends ${dep_upstream_metas})
        endif()
        get_target_property(dep_upstream_targets "${dep}" AGENT_REFLECTION_DEPENDS)
        if(dep_upstream_targets)
            list(APPEND dep_targets ${dep_upstream_targets})
        endif()
    endforeach()
    list(REMOVE_DUPLICATES dep_targets)
    list(REMOVE_DUPLICATES meta_depends)
    foreach(dep IN LISTS dep_targets)
        if(TARGET "${dep}Reflection")
            list(APPEND dep_reflection_targets "${dep}Reflection")
        endif()
    endforeach()
    foreach(meta_dep IN LISTS meta_depends)
        list(APPEND inputs --import-meta "${meta_dep}")
    endforeach()
    set_target_properties(${target} PROPERTIES
        AGENT_REFLECTION_META "${meta}"
        AGENT_REFLECTION_META_DEPENDS "${meta_depends}"
        AGENT_REFLECTION_DEPENDS "${dep_targets}")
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
    set(ts_outputs)
    set(ts_args)
    set(ts_import_args)
    if(REF_TS)
        if(NOT TARGET AgentEngineInterop)
            message(FATAL_ERROR "agent_enable_reflection(... TS) requires the Interop runtime")
        endif()
        target_link_libraries(${target} PRIVATE AgentEngine::Interop)
        set(ts_dir "${root}/ts")
        set(ts_outputs "${ts_dir}/${target}.d.ts" "${ts_dir}/${target}.d.mts" "${ts_dir}/${target}.mjs"
            "${ts_dir}/${target}.ts.generated.cpp")
        set_target_properties(${target} PROPERTIES AGENT_REFLECTION_TS_MJS "${ts_dir}/${target}.mjs")
        set(import_root "${ts_dir}")
        if(REF_TS_EXPORT_DIR)
            get_filename_component(import_root "${REF_TS_EXPORT_DIR}" ABSOLUTE)
        endif()
        foreach(dep IN LISTS dep_targets)
            set(specifier "")
            foreach(mapping IN LISTS REF_TS_IMPORT_MAP)
                if(mapping MATCHES "^([^=]+)=(.*)$" AND CMAKE_MATCH_1 STREQUAL dep)
                    set(specifier "${CMAKE_MATCH_2}")
                endif()
            endforeach()
            if(NOT specifier)
                get_target_property(dep_mjs "${dep}" AGENT_REFLECTION_TS_MJS)
                get_target_property(dep_export_mjs "${dep}" AGENT_REFLECTION_TS_EXPORT_MJS)
                if(dep_export_mjs)
                    set(dep_mjs "${dep_export_mjs}")
                endif()
                if(dep_mjs)
                    get_filename_component(dep_mjs "${dep_mjs}" ABSOLUTE)
                    file(RELATIVE_PATH relative "${import_root}" "${dep_mjs}")
                    string(REPLACE "\\" "/" relative "${relative}")
                    if(NOT relative MATCHES "^\\.\\.?/")
                        set(relative "./${relative}")
                    endif()
                    set(specifier "${relative}")
                endif()
            endif()
            if(specifier)
                list(APPEND ts_import_args --ts-import "${dep}=${specifier}")
            endif()
        endforeach()
        set(ts_args --ts-dir "${ts_dir}" ${ts_import_args})
    endif()
    # 缓存目录挂在目标与 $<CONFIG> 下；生成器表达式必须留到构建期，不能在配置期展开。
    set(cache_args)
    if(AGENT_ENABLE_REFLECTION_CACHE)
        list(APPEND cache_args --cache-dir "${root}/cache")
    endif()
    add_custom_command(OUTPUT "${generated}.stamp"
        BYPRODUCTS "${generated}" ${outputs} "${meta}" ${ts_outputs}
        COMMAND ${AGENT_TOOL_RUNNER} "${AGENT_HEADER_TOOL}"
                ${inputs} ${ts_args} ${cache_args} --source-root "${CMAKE_CURRENT_SOURCE_DIR}" --module "${target}" --out "${generated}" --
                "-resource-dir=${AGENT_CLANG_RESOURCE_DIR}"
                ${scan_flags}
                "$<$<BOOL:$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>>:-I$<JOIN:$<TARGET_PROPERTY:${target},INCLUDE_DIRECTORIES>,;-I>>"
                "$<TARGET_PROPERTY:${target},COMPILE_OPTIONS>"
                "$<$<BOOL:$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>>:-D$<JOIN:$<TARGET_PROPERTY:${target},COMPILE_DEFINITIONS>,;-D>>"
        DEPENDS AgentHeaderTool "${AGENT_HEADER_TOOL}" ${headers} ${meta_depends}
        DEPFILE "${generated}.d"
        COMMAND_EXPAND_LISTS VERBATIM)
    add_custom_target(${target}Reflection DEPENDS "${generated}.stamp")
    if(dep_reflection_targets)
        add_dependencies(${target}Reflection ${dep_reflection_targets})
    endif()
    add_dependencies(${target} ${target}Reflection ${REF_DEPENDS})
    # 将生成头纳入目标的源码模型，供 Rider 关联到当前配置的包含路径。
    target_sources(${target} PRIVATE "${generated}" ${outputs} "${meta}" ${ts_outputs})
endfunction()

# 静态宿主库的传递依赖也必须 PIC，否则无法链入 .node。
function(_agent_typescript_pic target)
    get_target_property(aliased "${target}" ALIASED_TARGET)
    if(aliased)
        _agent_typescript_pic("${aliased}")
        return()
    endif()
    get_property(visited GLOBAL PROPERTY AGENT_TYPESCRIPT_PIC_VISITED)
    if(target IN_LIST visited)
        return()
    endif()
    set_property(GLOBAL APPEND PROPERTY AGENT_TYPESCRIPT_PIC_VISITED "${target}")
    get_target_property(kind "${target}" TYPE)
    if(kind STREQUAL "STATIC_LIBRARY")
        set_target_properties("${target}" PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
    foreach(property IN ITEMS INTERFACE_LINK_LIBRARIES LINK_LIBRARIES)
        get_target_property(links "${target}" "${property}")
        foreach(library IN LISTS links)
            if(TARGET "${library}")
                _agent_typescript_pic("${library}")
            endif()
        endforeach()
    endforeach()
endfunction()

# TS 产物来自目标自身的 agent_enable_reflection(... TS)，本函数只负责 addon 链接。
function(agent_add_typescript_module target)
    cmake_parse_arguments(PARSE_ARGV 1 TS "" "MODULE;NODE_INCLUDE_DIR;EXPORT_DIR;GENERATED_DIR" "SOURCES;LIBRARIES")
    if(NOT TS_MODULE OR NOT TS_SOURCES OR TS_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "Expected agent_add_typescript_module(<target> MODULE <name> SOURCES ... [LIBRARIES ...])")
    endif()
    if(NOT TS_MODULE MATCHES "^[A-Za-z_][A-Za-z0-9_]*$")
        message(FATAL_ERROR "TypeScript module name must be an identifier: ${TS_MODULE}")
    endif()
    if(NOT TARGET AgentEngineInteropNAPI)
        message(FATAL_ERROR "agent_add_typescript_module requires AgentEngineInteropNAPI")
    endif()
    if(TS_NODE_INCLUDE_DIR)
        # 模块的 NODE_INCLUDE_DIR 也必须用于编译共享的 N-API 适配库。
        target_include_directories(AgentEngineInteropNAPI PRIVATE "${TS_NODE_INCLUDE_DIR}")
    elseif(NOT AGENT_NODE_INCLUDE_DIR)
        message(FATAL_ERROR "agent_add_typescript_module requires NODE_INCLUDE_DIR or AGENT_NODE_INCLUDE_DIR")
    endif()
    add_library(${target} MODULE ${TS_SOURCES})
    target_link_libraries(${target} PRIVATE AgentEngine::InteropNAPI ${TS_LIBRARIES})
    # 静态宿主库及其传递依赖都必须有 PIC，否则无法链入 .node。
    foreach(library IN LISTS TS_LIBRARIES)
        if(TARGET "${library}")
            _agent_typescript_pic("${library}")
        endif()
    endforeach()
    target_include_directories(${target} PRIVATE
        "${TS_NODE_INCLUDE_DIR}"
        "$<TARGET_PROPERTY:AgentEngineInteropNAPI,INCLUDE_DIRECTORIES>")
    set_target_properties(${target} PROPERTIES PREFIX "" OUTPUT_NAME "${TS_MODULE}" SUFFIX ".node")
    if(TS_EXPORT_DIR)
        if(TARGET "${TS_MODULE}")
            set_target_properties(${TS_MODULE} PROPERTIES
                AGENT_REFLECTION_TS_EXPORT_MJS "${TS_EXPORT_DIR}/${TS_MODULE}.mjs")
        endif()
        set(exported_binary "${TS_EXPORT_DIR}/${TS_MODULE}.node")
        add_custom_command(OUTPUT "${exported_binary}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${TS_EXPORT_DIR}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:${target}>"
                "${exported_binary}"
            DEPENDS ${target}
            VERBATIM)
        add_custom_target(${target}TypeScriptExport ALL DEPENDS "${exported_binary}")
        add_dependencies(${target}TypeScriptExport ${target})
        if(TS_GENERATED_DIR)
            set(exported_declarations
                "${TS_EXPORT_DIR}/${TS_MODULE}.mjs"
                "${TS_EXPORT_DIR}/${TS_MODULE}.d.ts"
                "${TS_EXPORT_DIR}/${TS_MODULE}.d.mts")
            add_custom_command(OUTPUT ${exported_declarations}
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${TS_EXPORT_DIR}"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${TS_GENERATED_DIR}/${TS_MODULE}.mjs"
                    "${TS_GENERATED_DIR}/${TS_MODULE}.d.ts"
                    "${TS_GENERATED_DIR}/${TS_MODULE}.d.mts"
                    "${TS_EXPORT_DIR}"
                DEPENDS
                    "${TS_GENERATED_DIR}/${TS_MODULE}.mjs"
                    "${TS_GENERATED_DIR}/${TS_MODULE}.d.ts"
                    "${TS_GENERATED_DIR}/${TS_MODULE}.d.mts"
                VERBATIM)
            add_custom_target(${target}TypeScriptFiles DEPENDS ${exported_declarations})
            add_dependencies(${target} ${target}TypeScriptFiles)
        endif()
    endif()
endfunction()
