#pragma once

// Underwater Hockey - the landing skid after a flick touches down, as plain maths.
//
// No Unreal types on purpose (only <algorithm> / <cmath>), so tests/test_puck_skid.py can compile
// and check it without an engine. APuckActor::TickFlight and GetPredictedRestLocation both use it,
// so the skid the puck actually makes and the rest point the AI predicts cannot disagree.

#include <algorithm>
#include <cmath>

struct FUwhPuckSkid
{
	/** Speed the skid starts at (cm/s): the touchdown speed, so the landing never lurches forward. */
	float Speed = 0.f;
	/** Constant deceleration over the skid (cm/s^2). */
	float Decel = 0.f;
	/** Distance the skid covers, Speed^2 / (2 Decel) (cm). At most MaxDistance. */
	float Distance = 0.f;
};

/** Speed (cm/s) at which a flick of Range cm over Duration s touches down: the end slope of the
    water-drag curve Along(U) = (1 - e^-kU) / (1 - e^-k), i.e. Range * k e^-k / (1 - e^-k) / Duration
    (Range / Duration for k ~ 0). Not clamped, so a soft flick keeps its real, slow touchdown. */
inline float UwhFlickTouchdownSpeed(float Range, float Duration, float Drag)
{
	const float Rate = (Drag < 0.01f) ? 1.f : Drag * std::exp(-Drag) / (1.f - std::exp(-Drag));
	return std::max(0.f, Range) * Rate / std::max(0.05f, Duration);
}

/** The skid for a puck that touched down at LandSpeed. It carries on at that speed and decelerates
    to stop after MaxDistance, or sooner: never later than MaxSeconds and never with less than
    MinDecel. A slow touchdown therefore skids LESS far than MaxDistance; it is never sped up to make
    the distance. */
inline FUwhPuckSkid UwhComputePuckSkid(float LandSpeed, float MaxDistance, float MaxSeconds, float MinDecel = 20.f)
{
	FUwhPuckSkid Out;
	const float V = std::max(0.f, LandSpeed);
	const float D = std::max(0.f, MaxDistance);
	if (V <= 0.f || D <= 0.f) { return Out; }

	float Decel = std::max(MinDecel, V * V / (2.f * D));      // stop by MaxDistance
	Decel = std::max(Decel, V / std::max(0.05f, MaxSeconds));  // ...and by MaxSeconds
	Out.Speed = V;
	Out.Decel = Decel;
	Out.Distance = std::min(D, V * V / (2.f * Decel));
	return Out;
}
