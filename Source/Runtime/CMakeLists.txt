add_library(AgentEngine STATIC
    Core/Version/Version.cpp
    Core/Version/Version.h
    Reflection/Annotations.h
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
add_library(AgentEngineCLI STATIC EXCLUDE_FROM_ALL CLI/Registry.h CLI/Registry.cpp)
add_library(AgentEngine::CLI ALIAS AgentEngineCLI)
target_link_libraries(AgentEngineCLI PUBLIC AgentEngine::AgentEngine)

# 用转发头保留 AgentEngine/... 包含路径，让 IDE 和编译器读取同一份源码声明。
set(include_root "${CMAKE_CURRENT_BINARY_DIR}/include")
foreach(header IN ITEMS Core/Version/Version.h Reflection/Annotations.h Reflection/Value.h Reflection/Containers.h Reflection/Bindings.h Reflection/DynamicObject.h Reflection/Types.h CLI/Registry.h)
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
