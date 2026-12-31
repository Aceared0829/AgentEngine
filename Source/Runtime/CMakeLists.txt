add_library(AgentEngine STATIC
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

add_library(AgentEngineInterop STATIC EXCLUDE_FROM_ALL
    Interop/Registry.cpp
    Interop/NAPI.cpp
    Interop/NAPI/Common.cpp
    Interop/NAPI/Convert.cpp
    Interop/NAPI/Delegate.cpp
    Interop/NAPI/Async.cpp
    Interop/NAPI/ScriptDispatcher.cpp
    Interop/NAPI/Objects.cpp
    Interop/NAPI/Proxy.cpp
)
add_library(AgentEngine::Interop ALIAS AgentEngineInterop)
target_link_libraries(AgentEngineInterop PUBLIC AgentEngine::AgentEngine)
set_target_properties(AgentEngineInterop PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    set_source_files_properties(
        Interop/NAPI.cpp
        Interop/NAPI/Common.cpp
        Interop/NAPI/Convert.cpp
        Interop/NAPI/Delegate.cpp
        Interop/NAPI/Async.cpp
        Interop/NAPI/ScriptDispatcher.cpp
    Interop/NAPI/ScriptDispatcher.cpp
        Interop/NAPI/Objects.cpp
        Interop/NAPI/Proxy.cpp
        PROPERTIES COMPILE_OPTIONS "-fvisibility=hidden")
endif()
if(AGENT_NODE_INCLUDE_DIR)
    target_include_directories(AgentEngineInterop PRIVATE "${AGENT_NODE_INCLUDE_DIR}")
endif()

# 用转发头保留 AgentEngine/... 包含路径，让 IDE 和编译器读取同一份源码声明。
set(include_root "${CMAKE_CURRENT_BINARY_DIR}/include")
foreach(header IN ITEMS Core/Version/Version.h Reflection/Annotations.h Reflection/Delegate.h Reflection/Value.h Reflection/Containers.h Reflection/Bindings.h Reflection/DynamicObject.h Reflection/Types.h CLI/Registry.h Interop/Registry.h Interop/NAPI.h)
    string(REPLACE "Core/Version/" "" relative "${header}")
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
