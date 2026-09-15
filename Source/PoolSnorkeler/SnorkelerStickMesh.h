// PoolSnorkeler - the pusher mesh: one smooth plate modelled on the Layer3D "MK1" 3D-printed
// underwater-hockey stick, generated at runtime (no .uasset).
#pragma once

#include "CoreMinimal.h"

class UStaticMesh;

namespace SnorkelerStickMesh
{
	/** The shared MK1-style pusher, built once per process from a mesh description and kept alive for
	    the rest of it. Authored in the stick frame ASnorkelerCharacter::BuildBody uses: origin at the
	    handle centre (where the fingers close), +X from the butt to the blade tip, the hook curling
	    toward -Y, +Z through the plate's thickness; centimetres, one material slot ("Stick").
	    Null under a render-less process (-nullrhi / the headless sims), which never draws it. */
	UStaticMesh* GetMK1();
}
