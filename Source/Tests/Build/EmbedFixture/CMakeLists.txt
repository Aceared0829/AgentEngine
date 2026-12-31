cmake_minimum_required(VERSION 3.21)
project(AgentEngineEmbedFixture LANGUAGES CXX)

set(AGENT_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(AGENT_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory("${AGENT_SOURCE_DIR}" AgentEngine)

add_executable(Consumer main.cpp)
target_link_libraries(Consumer PRIVATE AgentEngine::AgentEngine)
