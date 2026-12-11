#pragma once
#include "Registry/Define/Transform.h"

namespace Thread::VRAnimObjects
{
    void Initialize();
    void Apply(RE::Actor* a_actor, std::string a_event, const Registry::Coordinate& a_slot);
    void Update(RE::Actor* a_actor, const Registry::Coordinate& a_slot);
    void Clear(RE::Actor* a_actor);
    void Reset();
}
