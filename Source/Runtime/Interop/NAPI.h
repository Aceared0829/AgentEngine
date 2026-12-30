#pragma once

#include <AgentEngine/Interop/Registry.h>
#include <node_api.h>

namespace AgentEngine::Interop
{
    /**
     * 将 Registry 的完整快照安装到 N-API exports 对象。Name 中的 '.' 表示嵌套 JS 对象。
     * 正常返回空 RegistrationResult；C++ 异常与安装错误在 N-API 帧内转为 JS Error。
     * Registry 可在初始化函数返回后销毁，导出对象持有独立快照。
     */
    [[nodiscard]] RegistrationResult Export(Registry& Source, napi_env Env, napi_value* Exports);
}
