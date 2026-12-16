// The shopkeeper of the Bazaar: a low-poly figure of flat facets, each a shade of its own.
// The measurements follow the turnaround sheet the figure was drawn on.
#pragma once
#include "mesh.h"

namespace cabin {

constexpr V3 kKeeper{5.0f, 0, -2.65f};  // where the figure stands, also known to the shader

// On a round board with its middle at the origin, facing +z; 1.87 m up to the top of the cap.
void keeper(Mesh& m);

}  // namespace cabin
