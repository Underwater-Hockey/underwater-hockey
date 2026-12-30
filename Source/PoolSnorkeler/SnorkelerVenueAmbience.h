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

	/** A bed being rendered, or rendered and waiting to be wrapped in a sound. */
	struct FBedRender;
	using FBedRenderPtr = TSharedPtr<FBedRender, ESPMode::ThreadSafe>;

	/** Starts rendering the bed on a background thread (about a tenth of a second of a desktop core,
	    more on a phone) and returns at once. The task owns nothing but the returned object, so the
	    caller may drop it, or be destroyed, at any time. Null when the process has no audio
	    (-nosound, a headless sim). */
	FBedRenderPtr BeginRender(EBed Bed);

	/** True once the background render has finished. Game thread. */
	bool IsReady(const FBedRenderPtr& Render);

	/** Wraps a finished render in a looping procedural sound owned by Outer. Game thread; cheap (no
	    DSP, no copy of the loop). Null if the render is not ready or produced nothing. */
	USoundBase* CreateSound(UObject* Outer, const FBedRenderPtr& Render, float Volume);
}
