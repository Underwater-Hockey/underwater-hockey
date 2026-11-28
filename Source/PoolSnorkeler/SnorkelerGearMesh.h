// Underwater Hockey - worn kit generated at runtime (no .uasset): the freediving fin (foot pocket + blade)
// and the twin-lens mask (frame + lenses). Built once per process like the pusher (SnorkelerStickMesh)
// and shared by every swimmer; ASnorkelerCharacter::ResolveBodyShapes swaps them onto the placeholder
// primitives BuildBody makes in the constructor.
#pragma once

#include "CoreMinimal.h"

class UStaticMesh;

namespace SnorkelerGearMesh
{
	/** Rubber foot pocket, in the ankle joint's frame (FootGearL/R: +X heel -> toes, +Y right, +Z up,
	    origin at the ankle, cm). Encloses the generated foot (SnorkelerBodyMesh SnkFootRows) with the
	    blade root inside its toe. Symmetric, so the same mesh serves both feet. One slot ("Pocket"). */
	UStaticMesh* GetFinPocket();

	/** Freediving blade, same frame: root inside the pocket at X 14, ~76 cm tip, bent progressively
	    toward the sole side (the classic ~20 deg blade angle), side rails fading out along the blade.
	    One slot ("Blade"). */
	UStaticMesh* GetFinBlade();

	/** Low-volume twin-lens mask frame (skirt + bezel), in the skull frame (HeadGear: +X forward,
	    +Y right, +Z up, skull centre, cm), fitted to the generated head: the skirt wraps the face and
	    covers the nose in a pocket. One slot ("Frame"). */
	UStaticMesh* GetMaskFrame();

	/** The two lens panes, a hair in front of the frame's bezel. One slot ("Lens"). */
	UStaticMesh* GetMaskLens();
}
