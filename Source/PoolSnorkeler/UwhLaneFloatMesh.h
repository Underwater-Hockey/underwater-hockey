// Underwater Hockey - procedural ribbed wave-quelling lane-rope float mesh (slim 16-sided hub,
// 3 thin circular discs with open water-flow gaps, and 8 radial vanes), built once at runtime via
// BuildFromMeshDescriptions so it works identically in editor and packaged mobile builds with no
// .uasset required.
#pragma once

#include "CoreMinimal.h"

class UStaticMesh;

namespace UwhLaneFloatMesh
{
	/** Shared ribbed lane-rope float mesh, authored in the same 100 cm diameter x 100 cm length (+Z
	    cable axis) canonical frame as /Engine/BasicShapes/Cylinder so callers can swap between the
	    ribbed float and the engine cylinder fallback with identical instance transforms.
	    LOD 0: 368 triangles (16-sided hub + 3 thin discs with open gaps + 8 radial vanes).
	    LOD 1: 28 triangles (8-sided closed cylinder for distant ropes).
	    Returns nullptr under -nullrhi (callers fall back to CylinderMesh). */
	UStaticMesh* Get();
}
