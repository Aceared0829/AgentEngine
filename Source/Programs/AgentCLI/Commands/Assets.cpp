#include "Assets.h"

Demo::Asset* AgentEngine::ObjectResolver<Demo::Asset>::Resolve(const AgentEngine::CommandContext& Context, std::string_view Id)
{
    auto* Store = Context.Find<Demo::AssetStore>();
    return Store && Id == "textures/brick" ? &Store->Brick : nullptr;
}

std::string Demo::GetAssetName(Asset* Asset)
{
    return Asset->Name;
}
