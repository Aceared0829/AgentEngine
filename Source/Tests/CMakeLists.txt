add_executable(AgentEngineTests VersionTest.cpp)
target_link_libraries(AgentEngineTests PRIVATE AgentEngine::AgentEngine)
target_compile_definitions(AgentEngineTests PRIVATE EXPECTED_VERSION="${PROJECT_VERSION}")
add_test(NAME AgentEngine.Version COMMAND AgentEngineTests)
