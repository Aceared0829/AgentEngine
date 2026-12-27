cmake_minimum_required(VERSION 3.21)
project(AgentEngine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_EXTENSIONS OFF)
add_subdirectory(Source/AgentEngine)

if(PROJECT_IS_TOP_LEVEL)
    option(BUILD_TESTING "Build AgentEngine tests" ON)
    if(BUILD_TESTING)
        enable_testing()
        add_subdirectory(Source/Tests)
    endif()
endif()
