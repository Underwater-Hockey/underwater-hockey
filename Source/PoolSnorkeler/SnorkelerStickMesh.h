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

	/** Corner points of the MK1 plate's cross-sections (every other station, both caps' ends), in the
	    same stick frame as GetMK1: a cheap stand-in for the mesh when testing the pusher against the
	    floor. Built from the same outline tables as the mesh, so the two cannot drift apart. Available
	    in a render-less process too. Game thread only. */
	const TArray<FVector>& GetMK1HullPoints();
}
