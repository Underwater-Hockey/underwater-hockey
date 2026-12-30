// Underwater Hockey - the air above the water in each venue, as a playable sound.
//
// The level's own surface bed (S_AmbientSurface: wind, lapping, birds) belongs to the OUTDOOR POOL.
// ASnorkelerVenue swaps it for a bed that fits the INDOOR hall or the BEACH while one of those is the
// venue. The beds are synthesised at run time by SnorkelerVenueAmbienceDsp.h - no .uasset - and
// played through a USoundWaveProcedural that is fed half a second at a time from the rendered loop.
// Design, levels and what was measured: docs/audio.md "Venue ambience".
#pragma once

#include "CoreMinimal.h"

class USoundBase;
class UObject;

namespace SnorkelerVenueAmbience
{
	enum class EBed : uint8 { Hall, Shore };

	/** Renders the bed (about a tenth of a second on a desktop core, once) and wraps it in a looping
	    procedural sound owned by Outer. Null when the process has no audio (-nosound, a headless sim). */
	USoundBase* CreateBed(UObject* Outer, EBed Bed, float Volume);
}
