#include <AgentEngine/CLI/Registry.h>
#include <iostream>
#include "Commands/Assets.h"
#include "Commands/Members.h"

AgentEngine::RegistrationResult RegisterAgentCLICommandsCLI(AgentEngine::CommandRegistry &Registry);

int main(int argc, char **argv)
{
    AgentEngine::CommandRegistry Registry;
    // 完成所有注册后再允许命令访问注册表。
    if (auto Result = RegisterAgentCLICommandsCLI(Registry); !Result)
    {
        std::cerr << Result.error() << '\n';
        return 1;
    }
    std::vector<std::string_view> Arguments(argv + 1, argv + argc);
    Demo::AssetStore Store{{"Brick"}};
    Demo::MemberStore Members;
    AgentEngine::CommandContext Context;
    Context.Bind(Store);
    Context.Bind(Members);
    return Registry.Run(Arguments, Context);
}
