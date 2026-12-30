#pragma once

#include "API/SexLabAPI.h"
#include "Registry/Animation/Scene.h"
#include "Registry/Define/Tags.h"

namespace SexLab::APIImpl
{
    /// @brief Run all registered external scene filters, erasing rejected scenes from a_scenes. No-op if no filters are registered.
    /// @return RetryWithoutCallerTags if a Lookup listener requested a retry (a_scenes is left unchanged), Apply otherwise
    API::FilterAction FilterScenes(const std::vector<RE::Actor*>& a_actors, const std::vector<RE::Actor*>& a_submissives, std::vector<const Registry::Animation::Scene*>& a_scenes, API::FilterSource a_source, const Registry::TagDetails* a_callerTags = nullptr, bool a_isRetryPass = false);
}  // namespace SexLab::APIImpl
