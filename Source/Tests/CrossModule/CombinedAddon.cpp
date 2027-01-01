#include <AgentEngine/Interop/NAPI.h>
#include <AgentEngine/Interop/Registry.h>
#include <node_api.h>

AgentEngine::RegistrationResult RegisterAgentCoreModuleTS(AgentEngine::Interop::Registry&);
AgentEngine::RegistrationResult RegisterAgentAppModuleTS(AgentEngine::Interop::Registry&);

namespace
{
    napi_value Initialize(napi_env Env, napi_value Exports)
    {
        AgentEngine::Interop::Registry Source;
        if (auto Status = RegisterAgentCoreModuleTS(Source); !Status)
        {
            napi_throw_error(Env, nullptr, Status.error().c_str());
            return Exports;
        }
        if (auto Status = RegisterAgentAppModuleTS(Source); !Status)
        {
            napi_throw_error(Env, nullptr, Status.error().c_str());
            return Exports;
        }
        if (auto Status = AgentEngine::Interop::Export(Source, Env, &Exports); !Status)
        {
            napi_throw_error(Env, nullptr, Status.error().c_str());
            return Exports;
        }
        return Exports;
    }
}

NAPI_MODULE(AgentCombinedAddon, Initialize)
