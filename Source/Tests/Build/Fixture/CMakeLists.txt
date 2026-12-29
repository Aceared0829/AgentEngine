cmake_minimum_required(VERSION 3.21)
project(ReflectionBuildFixture LANGUAGES CXX)

set(AGENT_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(AGENT_BUILD_TOOLS ON CACHE BOOL "" FORCE)
add_subdirectory("${AGENT_SOURCE_DIR}" AgentEngine)

add_library(Owner STATIC Owner.cpp Shared.h Detail.h)
target_link_libraries(Owner PUBLIC AgentEngine::AgentEngine)
target_compile_definitions(Owner PUBLIC FIXTURE_CONFIG=$<IF:$<CONFIG:Debug>,1,2>)
agent_enable_reflection(Owner BODY_HEADERS Shared.h)

add_executable(Consumer Consumer.cpp)
target_link_libraries(Consumer PRIVATE Owner)
# 生成头通过 Owner 的公开包含路径可见，编译顺序仍需显式依赖。
add_dependencies(Consumer OwnerReflection)
