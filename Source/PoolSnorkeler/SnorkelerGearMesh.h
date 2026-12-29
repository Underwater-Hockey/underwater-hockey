// Underwater Hockey - worn kit generated at runtime (no .uasset): the freediving fin (foot pocket + blade)
// the twin-lens mask (frame, lenses, strap), the cap and the snorkel's bend. Built once per process like the pusher (SnorkelerStickMesh)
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

	/** Two-segment flexing blade: proximal (toe-box hinge -> mid-blade) and distal (mid-blade -> tip),
	    each authored around its own flex hinge so UpdateBodyAnimation can bend the fin through the kick. */
	UStaticMesh* GetFinBladeProximal();
	UStaticMesh* GetFinBladeDistal();
	FVector GetFinBladeProximalHinge();
	FVector GetFinBladeDistalHinge();

	/** Low-volume twin-lens mask frame (skirt + bezel), in the skull frame (HeadGear: +X forward,
	    +Y right, +Z up, skull centre, cm), fitted to the generated head: the skirt wraps the face and
	    covers the nose in a pocket. One slot ("Frame"). */
	UStaticMesh* GetMaskFrame();

	/** The two lens panes, a hair inside the frame's openings. One slot ("Lens"); clear glass, so the eyes
	    show. */
	UStaticMesh* GetMaskLens();

	/** Swim cap in the skull frame: follows the skull, open over the face. One slot ("Cap"). */
	UStaticMesh* GetCap();

	/** The mask's strap, over the cap from one side of the frame round the back to the other ("Strap"). */
	UStaticMesh* GetMaskStrap();

	/** Lower half of the snorkel: mouthpiece in the lips and the J round the left cheek, ending inside the
	    straight tube at X 4, Y -11.5 ("Snorkel"). */
	UStaticMesh* GetSnorkelBend();
}
