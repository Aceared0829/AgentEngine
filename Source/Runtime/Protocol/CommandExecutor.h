#pragma once

#include <functional>

namespace AgentEngine
{
    /**
     * 把一次命令切到调用方的线程模型。服务器在执行器返回之后才写响应，
     * 因此实现必须在返回前运行完 Work。注入后服务器不再额外加锁。
     */
    using FCommandExecutor = std::function<void(std::function<void()> Work)>;
}
