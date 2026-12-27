add_library(AgentEngine STATIC
    Public/AgentEngine/Version.h
    Private/Version.cpp
)
add_library(AgentEngine::AgentEngine ALIAS AgentEngine)

target_compile_features(AgentEngine PUBLIC cxx_std_23)
target_include_directories(AgentEngine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
target_compile_definitions(AgentEngine PRIVATE AGENT_ENGINE_VERSION="${PROJECT_VERSION}")
