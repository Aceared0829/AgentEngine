#include <AgentEngine/Interop/NAPI.h>
#include <AgentEngine/Interop/Registry.h>
#include <node_api.h>

#include <utility>

AgentEngine::RegistrationResult RegisterAgentTsFixtureTS(AgentEngine::Interop::Registry&);

namespace
{
    AgentEngine::Interop::Registry Registry;

    napi_value Initialize(napi_env Env, napi_value Exports)
    {
        if (auto Status = RegisterAgentTsFixtureTS(Registry); !Status)
        {
            napi_throw_error(Env, nullptr, Status.error().c_str());
            return Exports;
        }
        if (auto Status = AgentEngine::Interop::Export(Registry, Env, &Exports); !Status)
        {
            napi_throw_error(Env, nullptr, Status.error().c_str());
            return Exports;
        }
        napi_add_env_cleanup_hook(Env, [](void* Data) { delete static_cast<AgentEngine::Interop::Registry*>(Data); },
                                  new AgentEngine::Interop::Registry(std::move(Registry)));
        return Exports;
    }
}

NAPI_MODULE(TsFixtureAddon, Initialize)
