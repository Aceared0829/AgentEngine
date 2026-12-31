if(NOT TARGET AgentTsFixture)
    message(FATAL_ERROR "Interop tests require AgentTsFixture")
endif()

add_executable(AgentInteropQuickJSTests QuickJSHostTest.cpp)
target_link_libraries(AgentInteropQuickJSTests PRIVATE
    AgentTsFixture
    AgentEngine::InteropQuickJS
    AgentEngine::Interop)
target_compile_definitions(AgentInteropQuickJSTests PRIVATE
    AGENT_SHARED_ACCEPTANCE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/shared-acceptance.mjs")
add_test(NAME AgentEngine.InteropQuickJS COMMAND AgentInteropQuickJSTests)
agent_set_test_sanitizer_env(AgentEngine.InteropQuickJS)
