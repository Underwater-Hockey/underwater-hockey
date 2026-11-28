// Underwater Hockey - the pusher mesh: one smooth plate whose outline is traced from a reference render
// of an underwater-hockey stick (the app icon uses the same trace), generated at runtime (no .uasset).
// The functions keep their original MK1 names.
#pragma once

#include "CoreMinimal.h"

class UStaticMesh;

namespace SnorkelerStickMesh
{
	/** The shared pusher plate, built once per process from a mesh description and kept alive for
	    the rest of it. Authored in the stick frame ASnorkelerCharacter::BuildBody uses: origin at the
	    handle centre (where the fingers close), +X from the butt to the blade tip, the hook curling
	    toward -Y, +Z through the plate's thickness; centimetres, one material slot ("Stick").
	    Null under a render-less process (-nullrhi / the headless sims), which never draws it. */
	UStaticMesh* GetMK1();

	/** Corner points of the plate's cross-sections (every station, both ends included), in the
	    same stick frame as GetMK1: a cheap stand-in for the mesh when testing the pusher against the
	    floor. Built from the same outline tables as the mesh, so the two cannot drift apart. Available
	    in a render-less process too. Game thread only. */
	const TArray<FVector>& GetMK1HullPoints();
}
