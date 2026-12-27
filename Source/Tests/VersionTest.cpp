#include <AgentEngine/Version.h>

int main()
{
    return AgentEngine::GetVersion() == EXPECTED_VERSION ? 0 : 1;
}
