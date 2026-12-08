#pragma once

#include <cstddef>
#include <vector>

#include "Registry/Define/Transform.h"
#include "Util/Navmesh.h"

namespace Util::World
{
    struct WallCandidate
    {
        Registry::Coordinate coordinates;  // world position on wall plane at floor Z, facing into wall
        float walkDist{ 0.0f };
        RE::FormID sourceFormId{ 0 };      // hit static FormID if backed by a ref, 0 for world geometry
    };

    // Probes outward from reachable navmesh boundary edges into Havok to find flat,
    // vertical, full-height wall surfaces with clear standing room in front.
    [[nodiscard]] std::vector<WallCandidate> FindReachableWalls(
        const NavmeshReachability& a_navmesh,
        float a_scanRadius,
        std::size_t a_maxResults = 2);
}
