add_library(AgentEngine STATIC
    Core/Async/Cancellation.cpp
    Core/Async/Cancellation.h
    Core/Async/ThreadPool.cpp
    Core/Async/ThreadPool.h
    Core/Logging/Log.cpp
    Core/Logging/Log.h
    Core/Memory/ByteBuffer.h
    Core/Serialization/Json.cpp
    Core/Serialization/Json.h
    Core/Serialization/Base64.cpp
    Core/Serialization/Base64.h
    Reflection/Json.cpp
    Reflection/Json.h
    Core/Version/Version.cpp
    Core/Version/Version.h
    Reflection/Annotations.h
    Reflection/Delegate.h
    Reflection/Delegate.cpp
    Reflection/Value.h
    Reflection/Containers.h
    Reflection/Bindings.h
    Reflection/DynamicObject.h
    Reflection/Types.h
    Reflection/Types.cpp
    Reflection/Numeric.cpp
)
add_library(AgentEngine::AgentEngine ALIAS AgentEngine)
target_compile_features(AgentEngine PUBLIC cxx_std_23)
# Node addon 需要把运行时静态库链入共享对象。
set_target_properties(AgentEngine PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(AgentEngineCLI STATIC EXCLUDE_FROM_ALL CLI/Registry.h CLI/Registry.cpp)
add_library(AgentEngine::CLI ALIAS AgentEngineCLI)
target_link_libraries(AgentEngineCLI PUBLIC AgentEngine::AgentEngine)

add_library(AgentEngineProtocol STATIC EXCLUDE_FROM_ALL
    Protocol/JsonRpc.cpp
    Protocol/JsonRpc.h
    Protocol/Framing.cpp
    Protocol/Framing.h
    Protocol/CommandRpc.cpp
    Protocol/CommandRpc.h
    Protocol/CommandExecutor.h
    Protocol/McpServer.cpp
    Protocol/McpServer.h)
add_library(AgentEngine::Protocol ALIAS AgentEngineProtocol)
target_link_libraries(AgentEngineProtocol PUBLIC AgentEngine::CLI)

add_library(AgentEngineIPC STATIC EXCLUDE_FROM_ALL
    IPC/LocalIpc.cpp
    IPC/LocalIpc.h
    IPC/RemoteCli.cpp
    IPC/RemoteCli.h)
add_library(AgentEngine::IPC ALIAS AgentEngineIPC)
target_link_libraries(AgentEngineIPC PUBLIC AgentEngine::Protocol)
if(NOT DEFINED AGENT_LOCAL_IPC_SUPPORTED)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(AGENT_LOCAL_IPC_SUPPORTED ON)
    else()
        set(AGENT_LOCAL_IPC_SUPPORTED OFF)
    endif()
endif()
target_compile_definitions(AgentEngineIPC PUBLIC
    AGENT_LOCAL_IPC_SUPPORTED=$<BOOL:${AGENT_LOCAL_IPC_SUPPORTED}>)

if(NOT AGENT_NODE_INCLUDE_DIR)
    unset(AGENT_NODE_INCLUDE_DIR CACHE)
    find_path(AGENT_NODE_INCLUDE_DIR
        NAMES node_api.h
        HINTS "$ENV{NODE_INCLUDE_DIR}"
    )
endif()
mark_as_advanced(AGENT_NODE_INCLUDE_DIR)
if(NOT AGENT_NODE_INCLUDE_DIR)
    message(STATUS "Node headers not found; AgentEngineInterop N-API source will require AGENT_NODE_INCLUDE_DIR")
endif()

# 后端无关核心：生成代码只链接此目标，不依赖 Node 或 QuickJS 头文件。
add_library(AgentEngineInterop STATIC EXCLUDE_FROM_ALL
    Interop/Registry.cpp
)
add_library(AgentEngine::Interop ALIAS AgentEngineInterop)
target_link_libraries(AgentEngineInterop PUBLIC AgentEngine::AgentEngine)
set_target_properties(AgentEngineInterop PROPERTIES POSITION_INDEPENDENT_CODE ON)

set(agent_interop_napi_sources
    Interop/NAPI.cpp
    Interop/NAPI/Common.cpp
    Interop/NAPI/EnvTypeHub.cpp
    Interop/NAPI/TypeHubRuntime.cpp
    Interop/NAPI/BorrowScope.cpp
    Interop/NAPI/Convert.cpp
    Interop/NAPI/Delegate.cpp
    Interop/NAPI/Async.cpp
    Interop/NAPI/Cancellation.cpp
    Interop/NAPI/ScriptDispatcher.cpp
    Interop/NAPI/Objects.cpp
    Interop/NAPI/Proxy.cpp
)
add_library(AgentEngineInteropNAPI STATIC EXCLUDE_FROM_ALL ${agent_interop_napi_sources})
add_library(AgentEngine::InteropNAPI ALIAS AgentEngineInteropNAPI)
target_link_libraries(AgentEngineInteropNAPI PUBLIC AgentEngineInterop)
set_target_properties(AgentEngineInteropNAPI PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(AGENT_NODE_INCLUDE_DIR)
    target_include_directories(AgentEngineInteropNAPI PRIVATE "${AGENT_NODE_INCLUDE_DIR}")
endif()
if(NOT MSVC)
    target_compile_options(AgentEngineInteropNAPI PRIVATE -fvisibility=hidden)
endif()

if(AGENT_ENABLE_QUICKJS)
    set(AGENT_QUICKJS_SOURCE_DIR "" CACHE PATH "QuickJS-NG source directory")
    set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
    set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(QJS_BUILD_CLI OFF CACHE BOOL "" FORCE)
    set(QJS_ENABLE_NAPI ON CACHE BOOL "" FORCE)
    if(NOT AGENT_QUICKJS_SOURCE_DIR)
        include(FetchContent)
        FetchContent_Declare(quickjs_ng
            GIT_REPOSITORY https://github.com/quickjs-ng/quickjs.git
            GIT_TAG 56499f410f593162fe2b64c782ca684fe0a3617d)
        FetchContent_MakeAvailable(quickjs_ng)
        set(AGENT_QUICKJS_SOURCE_DIR "${quickjs_ng_SOURCE_DIR}")
    else()
        add_subdirectory("${AGENT_QUICKJS_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/quickjs" EXCLUDE_FROM_ALL)
    endif()
    if(NOT TARGET qjs)
        message(FATAL_ERROR "QuickJS-NG target 'qjs' was not found")
    endif()
    if(NOT MSVC)
        target_compile_options(qjs PRIVATE -w)
    endif()
    set(quickjs_shim_dir "${CMAKE_BINARY_DIR}/quickjs-shim")
    file(MAKE_DIRECTORY "${quickjs_shim_dir}")
    file(CONFIGURE OUTPUT "${quickjs_shim_dir}/node_api.h"
        CONTENT "#pragma once\n#include \"@AGENT_QUICKJS_SOURCE_DIR@/node_api.h\"\n#include \"@CMAKE_CURRENT_SOURCE_DIR@/Interop/QuickJS/Shim.h\"\n" @ONLY)
    add_library(AgentEngineInteropQuickJS STATIC EXCLUDE_FROM_ALL
        ${agent_interop_napi_sources}
        Interop/QuickJS/Shim.cpp
        Interop/QuickJS/Host.cpp
        Interop/QuickJS/HostModules.cpp
        Interop/QuickJS/HostTimers.cpp
        Interop/QuickJS/HostConsole.cpp
    )
    add_library(AgentEngine::InteropQuickJS ALIAS AgentEngineInteropQuickJS)
    target_link_libraries(AgentEngineInteropQuickJS PUBLIC AgentEngineInterop PRIVATE qjs)
    set_target_properties(AgentEngineInteropQuickJS PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # shim 必须排在 QuickJS 源码目录前，确保 <node_api.h> 解析到带异步/TSFN 声明的包装头。
    target_include_directories(AgentEngineInteropQuickJS
        PUBLIC "${quickjs_shim_dir}" "${AGENT_QUICKJS_SOURCE_DIR}"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Interop/QuickJS")
    if(NOT MSVC)
        target_compile_options(AgentEngineInteropQuickJS PRIVATE -fvisibility=hidden)
    endif()
endif()

# 用转发头保留 AgentEngine/... 包含路径，让 IDE 和编译器读取同一份源码声明。
set(include_root "${CMAKE_CURRENT_BINARY_DIR}/include")
set(agent_forward_headers
    Core/Async/Cancellation.h Core/Async/ThreadPool.h Core/Logging/Log.h Core/Memory/ByteBuffer.h
    Core/Serialization/Json.h Core/Serialization/Base64.h Core/Version/Version.h Reflection/Annotations.h Reflection/Delegate.h
    Reflection/Value.h Reflection/Containers.h Reflection/Bindings.h Reflection/DynamicObject.h
    Reflection/Types.h Reflection/Json.h CLI/Registry.h Protocol/JsonRpc.h Protocol/Framing.h Protocol/CommandExecutor.h Protocol/CommandRpc.h Protocol/McpServer.h IPC/LocalIpc.h IPC/RemoteCli.h Interop/Registry.h Interop/NAPI.h)
if(AGENT_ENABLE_QUICKJS)
    list(APPEND agent_forward_headers Interop/QuickJS/Host.h)
endif()
foreach(header IN LISTS agent_forward_headers)
    # Version 保持历史 <AgentEngine/Version.h> 路径；其余 Core 原语统一暴露 <AgentEngine/Core/...>。
    if(header MATCHES "^Core/Version/")
        string(REPLACE "Core/Version/" "" relative "${header}")
    else()
        set(relative "${header}")
    endif()
    file(CONFIGURE OUTPUT "${include_root}/AgentEngine/${relative}"
        CONTENT "#pragma once\n#include \"@CMAKE_CURRENT_SOURCE_DIR@/@header@\"\n" @ONLY)
endforeach()
target_include_directories(AgentEngine PUBLIC "${include_root}")
target_compile_definitions(AgentEngine PRIVATE
    AGENT_ENGINE_VERSION="${PROJECT_VERSION}"
    AGENT_ENGINE_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    AGENT_ENGINE_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    AGENT_ENGINE_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)
