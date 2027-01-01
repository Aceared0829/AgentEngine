#pragma once

namespace AgentEngine::Detail
{
    // 每个类型只授权自己的生成特化，原生调用方仍遵守 C++ 访问控制。
    template<class T>
    struct TypeAccess;
}

// 构建工具读取预处理事件中的声明标记，正常编译时这些宏展开为空。
#define AGENT_FUNCTION(...)
#define AGENT_CONSTRUCTOR(...)
#define AGENT_ENUM(...)
#define AGENT_CLASS(...)
#define AGENT_STRUCT(...)
#define AGENT_INTERFACE(...)
#define AGENT_PROPERTY(...)
#define AGENT_DELEGATE(...)

// 先展开文件标识与行号，再拼接成对应类型的生成宏。生成头必须是最后一个 include。
#define AGENT_BODY_IMPL(File, Line) File##_##Line
#define AGENT_BODY_EXPAND(File, Line) AGENT_BODY_IMPL(File, Line)
#define AGENT_GENERATED_BODY() AGENT_BODY_EXPAND(AGENT_CURRENT_FILE, __LINE__)
