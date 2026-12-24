// Unit test for Source/PoolSnorkeler/UwhPuckSkid.h, the landing skid after a flick.
// Built and run by tests/test_puck_skid.py; no Unreal needed.
#include "UwhPuckSkid.h"

#include <cstdio>

static int Failures = 0;

static void Check(bool bOk, const char* What, float Land)
{
	if (!bOk)
	{
		std::printf("FAIL: %s (touchdown %.1f cm/s)\n", What, static_cast<double>(Land));
		++Failures;
	}
}

// The puck's own integration (APuckActor::TickSlide): exact constant deceleration, last step trimmed.
static float Integrate(const FUwhPuckSkid& S, float Dt, float* OutSeconds)
{
	float V = S.Speed, X = 0.f, T = 0.f;
	for (int i = 0; i < 100000 && V > 0.f; ++i)
	{
		const float Step = std::min(Dt, V / S.Decel);
		X += V * Step - 0.5f * S.Decel * Step * Step;
		V = std::max(0.f, V - S.Decel * Step);
		T += Step;
		if (V < 1.f) { V = 0.f; }
	}
	*OutSeconds = T;
	return X;
}

int main()
{
	const float MaxDistance = 30.5f, MaxSeconds = 0.5f;
	const float Lands[] = { 40.f, 43.f, 60.f, 90.f, 122.f, 150.f, 250.f };
	for (float Land : Lands)
	{
		const FUwhPuckSkid S = UwhComputePuckSkid(Land, MaxDistance, MaxSeconds);
		// It carries on at the touchdown speed: no forward kick at landing.
		Check(S.Speed <= Land + 1e-3f, "skid starts faster than the touchdown", Land);
		Check(S.Speed >= Land - 1e-3f, "skid starts slower than the touchdown", Land);
		// It stops in time and in distance.
		Check(S.Speed / S.Decel <= MaxSeconds + 1e-3f, "skid lasts longer than MaxSeconds", Land);
		Check(S.Distance <= MaxDistance + 1e-3f, "skid goes further than MaxDistance", Land);
		Check(S.Distance > 0.f, "skid has no length", Land);
		// The stored distance is what the puck actually covers, at any frame rate.
		const float Dts[] = { 1.f / 30.f, 1.f / 60.f, 1.f / 120.f, 0.1f };
		for (float Dt : Dts)
		{
			float Secs = 0.f;
			const float X = Integrate(S, Dt, &Secs);
			Check(std::fabs(X - S.Distance) < 0.6f, "integrated skid differs from the stored distance", Land);
			Check(Secs <= MaxSeconds + 1e-3f, "integrated skid outlasts MaxSeconds", Land);
		}
	}
	// A fast touchdown is not cut short: it uses the whole distance.
	{
		const FUwhPuckSkid S = UwhComputePuckSkid(250.f, MaxDistance, MaxSeconds);
		Check(std::fabs(S.Distance - MaxDistance) < 1e-2f, "fast touchdown does not use the full distance", 250.f);
	}
	// A slower touchdown never skids further than a faster one.
	{
		float Prev = 0.f;
		for (float Land = 5.f; Land <= 300.f; Land += 5.f)
		{
			const float D = UwhComputePuckSkid(Land, MaxDistance, MaxSeconds).Distance;
			Check(D + 1e-3f >= Prev, "skid distance is not monotonic in touchdown speed", Land);
			Prev = D;
		}
	}
	// The touchdown speed is the drag curve's own end speed, never raised to a floor: a soft flick
	// (40% power from a standstill: 61 cm over 0.70 s) lands at ~27 cm/s and skids at that speed.
	{
		const float Drag = 2.f;
		const float Full = UwhFlickTouchdownSpeed(152.5f, 1.1f, Drag);
		const float Soft = UwhFlickTouchdownSpeed(61.f, 1.1f * std::sqrt(0.4f), Drag);
		Check(Full > 40.f && Full < 50.f, "full-power touchdown speed out of the expected range", Full);
		Check(Soft < 40.f && Soft > 20.f, "soft flick touchdown speed was floored", Soft);
		const FUwhPuckSkid S = UwhComputePuckSkid(Soft, MaxDistance, MaxSeconds);
		Check(S.Speed <= Soft + 1e-3f, "soft flick speeds up at touchdown", Soft);
		// No drag: straight-line flight lands at the mean speed.
		Check(std::fabs(UwhFlickTouchdownSpeed(100.f, 1.f, 0.f) - 100.f) < 1e-3f, "zero-drag touchdown speed", 100.f);
		Check(UwhFlickTouchdownSpeed(-5.f, 1.f, Drag) == 0.f, "negative range gives a speed", -5.f);
	}

	// Degenerate input: nothing to skid.
	Check(UwhComputePuckSkid(0.f, MaxDistance, MaxSeconds).Distance == 0.f, "zero speed skids", 0.f);
	Check(UwhComputePuckSkid(50.f, 0.f, MaxSeconds).Distance == 0.f, "zero distance skids", 50.f);

	std::printf("%s (%d failures)\n", Failures ? "FAIL" : "PASS", Failures);
	return Failures ? 1 : 0;
}
