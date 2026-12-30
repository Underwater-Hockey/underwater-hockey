// Underwater Hockey - the air above the water in each venue (the DSP half of SnorkelerVenueAmbience.*).
//
// The level's own surface bed, S_AmbientSurface, is outdoor air: wind, lapping and distant birds. It
// is right for the OUTDOOR POOL and wrong for the other two venues (docs/venues.md), which is what
// this file is for:
//
//   Hall   INDOOR POOL - a big hard room: a ventilation rumble, a faint fan note, and the water
//          itself: laps and splashes heard through a long reverberation, and the gutter's trickle. No voices, no
//          whistles, no birds, no wind.
//   Shore  BEACH POOL  - surf: a swell that builds, breaks and hisses back down the sand every seven
//          or eight seconds, over a far-off roar and a light breeze.
//
// Each bed is rendered once, when its venue is first chosen, into a short stereo loop that is then
// played like any other looping sound. Nothing here runs per frame.
//
// The loop has no seam by construction rather than by a crossfade: every noise source is filtered
// round the loop (the filter is run once over the whole loop to settle before the pass that is kept),
// every slow modulation has a whole number of cycles in the loop, and every event that runs past the
// end wraps to the start.
//
// Plain C++17 with the standard library only, no Unreal types, so tests/test_venue_ambience.py
// compiles and checks it without the engine (docs/audio.md "Venue ambience").
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace SnorkelerVenueDsp
{

enum class EBed : int { Hall = 0, Shore = 1 };

/** Sample rate of the rendered loops. Nothing in either bed has content above 9 kHz. */
constexpr int SampleRate = 22050;
/** Loop length. Long enough that four different waves fit before the surf repeats. */
constexpr float LoopSeconds = 30.f;
/** RMS both beds are normalised to: that of S_AmbientSurface (-21.1 dBFS), so a venue's bed sits at
    the level the outdoor one does under the same volume settings. */
constexpr float TargetRms = 0.0876f;

constexpr float Pi = 3.14159265358979f;

/** Small deterministic generator: the beds must come out the same on every device and every run. */
struct FRng
{
	std::uint32_t State;
	explicit FRng(std::uint32_t Seed) : State(Seed * 747796405u + 2891336453u) {}
	std::uint32_t Next()
	{
		State = State * 1664525u + 1013904223u;
		return State;
	}
	/** Uniform in [0, 1). */
	float Unit() { return static_cast<float>(Next() >> 8) * (1.f / 16777216.f); }
	/** Uniform in [-1, 1). */
	float Signed() { return Unit() * 2.f - 1.f; }
	float Range(float Lo, float Hi) { return Lo + (Hi - Lo) * Unit(); }
};

inline std::vector<float> WhiteNoise(std::size_t Count, std::uint32_t Seed)
{
	FRng Rng(Seed);
	std::vector<float> Out(Count);
	for (float& V : Out) { V = Rng.Signed(); }
	return Out;
}

/** RBJ biquad. */
struct FBiquad
{
	float B0 = 1.f, B1 = 0.f, B2 = 0.f, A1 = 0.f, A2 = 0.f;
	float Z1 = 0.f, Z2 = 0.f;

	static FBiquad LowPass(float Hz, float Q)
	{
		const float W = 2.f * Pi * Hz / static_cast<float>(SampleRate);
		const float Alpha = std::sin(W) / (2.f * Q), C = std::cos(W), A0 = 1.f + Alpha;
		FBiquad F;
		F.B0 = (1.f - C) * 0.5f / A0; F.B1 = (1.f - C) / A0; F.B2 = F.B0;
		F.A1 = -2.f * C / A0; F.A2 = (1.f - Alpha) / A0;
		return F;
	}
	static FBiquad HighPass(float Hz, float Q)
	{
		const float W = 2.f * Pi * Hz / static_cast<float>(SampleRate);
		const float Alpha = std::sin(W) / (2.f * Q), C = std::cos(W), A0 = 1.f + Alpha;
		FBiquad F;
		F.B0 = (1.f + C) * 0.5f / A0; F.B1 = -(1.f + C) / A0; F.B2 = F.B0;
		F.A1 = -2.f * C / A0; F.A2 = (1.f - Alpha) / A0;
		return F;
	}
	static FBiquad BandPass(float Hz, float Q)
	{
		const float W = 2.f * Pi * Hz / static_cast<float>(SampleRate);
		const float Alpha = std::sin(W) / (2.f * Q), C = std::cos(W), A0 = 1.f + Alpha;
		FBiquad F;
		F.B0 = Alpha / A0; F.B1 = 0.f; F.B2 = -Alpha / A0;
		F.A1 = -2.f * C / A0; F.A2 = (1.f - Alpha) / A0;
		return F;
	}
	float Tick(float X)
	{
		const float Y = B0 * X + Z1;
		Z1 = B1 * X - A1 * Y + Z2;
		Z2 = B2 * X - A2 * Y;
		return Y;
	}
};

/** Filters a loop in place as if it had been playing round for ever: one settling pass over the whole
    loop, then the pass that is kept, so the last sample runs on into the first. */
inline void FilterLoop(std::vector<float>& Loop, FBiquad Filter)
{
	for (const float V : Loop) { Filter.Tick(V); }
	for (float& V : Loop) { V = Filter.Tick(V); }
}

/** A slow wobble with a whole number of cycles in the loop: 1 + Depth * (two sines), never negative
    for Depth <= 0.5. */
inline float SlowWobble(std::size_t Index, std::size_t Count, int CyclesA, int CyclesB, float Depth, float Phase)
{
	const float T = static_cast<float>(Index) / static_cast<float>(Count);
	return 1.f + Depth * (std::sin(2.f * Pi * static_cast<float>(CyclesA) * T + Phase)
		+ std::sin(2.f * Pi * static_cast<float>(CyclesB) * T + Phase * 2.3f));
}

/** A room: eight damped feedback combs in parallel into four all-passes in series (the usual
    Schroeder / Moorer layout, with delays that share no common factor so no single pitch rings), run
    round the loop like FilterLoop. ReverbSeconds is the time the mid band takes to fall 60 dB; the
    highs die sooner, as they do in a real hall. Spread shifts every delay a little, for the second ear. */
inline void ReverbLoop(std::vector<float>& Loop, float ReverbSeconds, float Damping, int Spread)
{
	static constexpr int CombMicros[8] = { 25306, 26939, 28957, 30748, 32245, 33810, 35306, 36667 };
	static constexpr int AllPassMicros[4] = { 12608, 10000, 7732, 5102 };
	const std::size_t Count = Loop.size();

	struct FComb { std::vector<float> Line; std::size_t At = 0; float Feedback = 0.f; float Low = 0.f; };
	struct FAllPass { std::vector<float> Line; std::size_t At = 0; };
	FComb Combs[8];
	FAllPass AllPasses[4];
	for (int i = 0; i < 8; ++i)
	{
		const int Delay = static_cast<int>(static_cast<long long>(CombMicros[i]) * SampleRate / 1000000) + Spread;
		Combs[i].Line.assign(static_cast<std::size_t>(Delay), 0.f);
		Combs[i].Feedback = std::pow(10.f, -3.f * static_cast<float>(Delay) / (ReverbSeconds * static_cast<float>(SampleRate)));
	}
	for (int i = 0; i < 4; ++i)
	{
		const int Delay = static_cast<int>(static_cast<long long>(AllPassMicros[i]) * SampleRate / 1000000) + Spread;
		AllPasses[i].Line.assign(static_cast<std::size_t>(Delay), 0.f);
	}

	std::vector<float> Out(Count);
	for (int Pass = 0; Pass < 2; ++Pass)   // pass 0 only fills the room
	{
		for (std::size_t n = 0; n < Count; ++n)
		{
			const float In = Loop[n];
			float Sum = 0.f;
			for (FComb& C : Combs)
			{
				const float Delayed = C.Line[C.At];
				C.Low = Delayed + (C.Low - Delayed) * Damping;
				C.Line[C.At] = In + C.Low * C.Feedback;
				C.At = (C.At + 1) % C.Line.size();
				Sum += Delayed;
			}
			float V = Sum * 0.125f;
			for (FAllPass& A : AllPasses)
			{
				const float Delayed = A.Line[A.At];
				const float Fed = V + Delayed * 0.5f;
				A.Line[A.At] = Fed;
				A.At = (A.At + 1) % A.Line.size();
				V = Delayed - Fed * 0.5f;
			}
			Out[n] = V;
		}
	}
	Loop.swap(Out);
}

/** Adds Burst[i] * Gain to the loop from Start on, wrapping past the end. */
inline void AddWrapped(std::vector<float>& Loop, std::size_t Start, const std::vector<float>& Burst, float Gain)
{
	const std::size_t Count = Loop.size();
	for (std::size_t i = 0; i < Burst.size(); ++i) { Loop[(Start + i) % Count] += Burst[i] * Gain; }
}

inline void Scale(std::vector<float>& Loop, float Gain)
{
	for (float& V : Loop) { V *= Gain; }
}

inline float Rms(const std::vector<float>& A, const std::vector<float>& B)
{
	double Sum = 0.0;
	for (const float V : A) { Sum += static_cast<double>(V) * V; }
	for (const float V : B) { Sum += static_cast<double>(V) * V; }
	const std::size_t Count = A.size() + B.size();
	return Count ? static_cast<float>(std::sqrt(Sum / static_cast<double>(Count))) : 0.f;
}

// ---------------------------------------------------------------------------------------------
// INDOOR POOL
// ---------------------------------------------------------------------------------------------
inline void RenderHall(std::vector<float>& Left, std::vector<float>& Right)
{
	const std::size_t Count = static_cast<std::size_t>(LoopSeconds * static_cast<float>(SampleRate));
	const float LoopHz = 1.f / LoopSeconds;

	// Ventilation: a low rumble, the same in both ears (long wavelengths do not localise), and a
	// broader, quieter rush of air that is different in each.
	std::vector<float> Rumble = WhiteNoise(Count, 11u);
	FilterLoop(Rumble, FBiquad::LowPass(150.f, 0.7f));
	FilterLoop(Rumble, FBiquad::HighPass(38.f, 0.7f));
	Scale(Rumble, 2.0f);

	std::vector<float> Air[2] = { WhiteNoise(Count, 12u), WhiteNoise(Count, 13u) };
	for (std::vector<float>& A : Air)
	{
		FilterLoop(A, FBiquad::BandPass(520.f, 0.45f));
		FilterLoop(A, FBiquad::LowPass(1800.f, 0.7f));
		Scale(A, 0.50f);
	}

	// A fan note and its second harmonic, snapped to whole cycles per loop.
	const float FanHz = std::round(87.f / LoopHz) * LoopHz;

	// The water, before the room: laps against the gutter, a few splashes from the far end, and the
	// gutter's own trickle.
	std::vector<float> Water(Count, 0.f);
	FRng Events(21u);
	for (int i = 0; i < 46; ++i)
	{
		const bool bSplash = (i % 9 == 4);
		const float Seconds = bSplash ? Events.Range(0.35f, 0.6f) : Events.Range(0.12f, 0.32f);
		const std::size_t Length = static_cast<std::size_t>(Seconds * static_cast<float>(SampleRate));
		std::vector<float> Burst(Length);
		FBiquad Tone = FBiquad::BandPass(bSplash ? Events.Range(1400.f, 2200.f) : Events.Range(700.f, 1700.f), 0.8f);
		for (std::size_t n = 0; n < Length; ++n)
		{
			const float T = static_cast<float>(n) / static_cast<float>(Length);
			const float Attack = (T < 0.06f) ? T / 0.06f : 1.f;
			Burst[n] = Tone.Tick(Events.Signed()) * Attack * std::exp(-5.5f * T);
		}
		const std::size_t Start = static_cast<std::size_t>(Events.Unit() * static_cast<float>(Count));
		AddWrapped(Water, Start, Burst, bSplash ? Events.Range(0.6f, 0.9f) : Events.Range(0.25f, 0.7f));
	}
	// The gutter's trickle is steady noise, and steady noise through a small set of delay lines takes
	// on their pitches, so it stays out of the room: only the laps and splashes are reverberated.
	std::vector<float> Trickle[2] = { WhiteNoise(Count, 22u), WhiteNoise(Count, 23u) };
	for (std::vector<float>& T : Trickle) { FilterLoop(T, FBiquad::BandPass(2600.f, 0.9f)); }

	// The room. Each ear gets its own set of reflections; a little of the dry water stays in so the
	// near laps still have an edge.
	std::vector<float> Wet[2] = { Water, Water };
	ReverbLoop(Wet[0], 2.8f, 0.42f, 0);
	ReverbLoop(Wet[1], 2.8f, 0.42f, 23);

	std::vector<float>* Out[2] = { &Left, &Right };
	for (int Ch = 0; Ch < 2; ++Ch)
	{
		Out[Ch]->assign(Count, 0.f);
		for (std::size_t n = 0; n < Count; ++n)
		{
			const float T = static_cast<float>(n) / static_cast<float>(SampleRate);
			const float Fan = 0.020f * std::sin(2.f * Pi * FanHz * T) + 0.008f * std::sin(2.f * Pi * 2.f * FanHz * T + 0.9f);
			(*Out[Ch])[n] = Rumble[n] * SlowWobble(n, Count, 2, 5, 0.12f, 0.3f)
				+ Air[Ch][n] * SlowWobble(n, Count, 3, 11, 0.15f, 1.1f + static_cast<float>(Ch))
				+ Fan
				+ Trickle[Ch][n] * 0.16f * SlowWobble(n, Count, 7, 19, 0.3f, 0.7f + static_cast<float>(Ch))
				+ Wet[Ch][n] * 3.4f + Water[n] * 0.22f;
		}
	}
}

// ---------------------------------------------------------------------------------------------
// BEACH POOL
// ---------------------------------------------------------------------------------------------
inline void RenderShore(std::vector<float>& Left, std::vector<float>& Right)
{
	const std::size_t Count = static_cast<std::size_t>(LoopSeconds * static_cast<float>(SampleRate));

	// The sea a long way off, shared by both ears, and a breeze that is not.
	std::vector<float> Roar = WhiteNoise(Count, 31u);
	FilterLoop(Roar, FBiquad::LowPass(420.f, 0.6f));
	FilterLoop(Roar, FBiquad::HighPass(45.f, 0.7f));
	Scale(Roar, 2.2f);

	std::vector<float> Breeze[2] = { WhiteNoise(Count, 32u), WhiteNoise(Count, 33u) };
	for (std::vector<float>& B : Breeze)
	{
		FilterLoop(B, FBiquad::LowPass(330.f, 0.6f));
		FilterLoop(B, FBiquad::HighPass(70.f, 0.7f));
		Scale(B, 0.9f);
	}

	// Four waves a loop, none the same size or the same gap after the last one.
	struct FWave { float At; float Size; float Pan; };
	static constexpr FWave Waves[4] = { { 3.6f, 1.0f, -0.25f }, { 11.9f, 0.72f, 0.30f }, { 18.4f, 0.88f, 0.05f }, { 26.1f, 0.62f, -0.10f } };

	std::vector<float>* Out[2] = { &Left, &Right };
	for (int Ch = 0; Ch < 2; ++Ch)
	{
		std::vector<float>& O = *Out[Ch];
		O.assign(Count, 0.f);
		for (std::size_t n = 0; n < Count; ++n)
		{
			O[n] = Roar[n] * SlowWobble(n, Count, 4, 9, 0.18f, 0.4f)
				+ Breeze[Ch][n] * 0.55f * SlowWobble(n, Count, 2, 7, 0.35f, 2.0f + static_cast<float>(Ch));
		}

		for (int w = 0; w < 4; ++w)
		{
			const FWave& Wave = Waves[w];
			// Rise 3 s, break, wash out over ~4 s, hiss back down the sand for ~3 s more.
			const float Rise = 3.0f, Total = 11.3f;
			const std::size_t Length = static_cast<std::size_t>(Total * static_cast<float>(SampleRate));
			std::vector<float> Burst(Length);
			FRng Noise(100u + static_cast<std::uint32_t>(w) * 7u + static_cast<std::uint32_t>(Ch));   // each ear its own foam
			FRng Shared(200u + static_cast<std::uint32_t>(w));                                         // one swell for both
			FBiquad Body = FBiquad::LowPass(260.f, 0.7f);
			FBiquad Hiss = FBiquad::HighPass(2400.f, 0.7f);
			FBiquad HissTop = FBiquad::LowPass(7000.f, 0.7f);
			float WashState = 0.f;
			for (std::size_t n = 0; n < Length; ++n)
			{
				const float T = static_cast<float>(n) / static_cast<float>(SampleRate);
				const float SinceBreak = T - Rise;
				const float Swell = (SinceBreak < 0.f) ? (T / Rise) * (T / Rise) : std::exp(-SinceBreak / 1.9f);
				const float Crash = (SinceBreak < 0.f) ? std::pow(T / Rise, 3.f) : std::exp(-SinceBreak / 1.35f);
				const float Fizz = (SinceBreak < 0.f) ? 0.f
					: (1.f - std::exp(-SinceBreak / 0.5f)) * std::exp(-SinceBreak / 2.6f);
				// The wash opens up as the wave breaks and closes as it spreads out: a one-pole
				// low-pass whose corner follows the crash envelope from 500 Hz to 3.6 kHz.
				const float Corner = 500.f + 3100.f * Crash;
				const float K = 1.f - std::exp(-2.f * Pi * Corner / static_cast<float>(SampleRate));
				const float White = Noise.Signed();
				WashState += (White - WashState) * K;
				const float End = (T > Total - 1.5f) ? (Total - T) / 1.5f : 1.f;
				Burst[n] = (Body.Tick(Shared.Signed()) * Swell * 2.6f
					+ WashState * Crash * 1.25f
					+ HissTop.Tick(Hiss.Tick(White)) * Fizz * 0.28f) * End;
			}
			const float Pan = (Ch == 0) ? 1.f - Wave.Pan : 1.f + Wave.Pan;
			const std::size_t Start = static_cast<std::size_t>((Wave.At - Rise + LoopSeconds) * static_cast<float>(SampleRate)) % Count;
			AddWrapped(O, Start, Burst, Wave.Size * Pan * 1.5f);
		}
	}
}

/** Renders one bed as interleaved 16-bit stereo, normalised to TargetRms and soft-limited so no peak
    can clip whatever the tuning above is changed to. */
inline void RenderBed(EBed Bed, std::vector<std::int16_t>& OutInterleaved)
{
	std::vector<float> Left, Right;
	if (Bed == EBed::Hall) { RenderHall(Left, Right); }
	else { RenderShore(Left, Right); }

	const float Level = Rms(Left, Right);
	const float Gain = (Level > 1.e-9f) ? TargetRms / Level : 0.f;
	const std::size_t Count = Left.size();
	OutInterleaved.resize(Count * 2);
	for (std::size_t n = 0; n < Count; ++n)
	{
		const float Pair[2] = { Left[n] * Gain, Right[n] * Gain };
		for (int Ch = 0; Ch < 2; ++Ch)
		{
			// Linear to 0.5, then a tanh shoulder that approaches 0.9.
			const float A = std::fabs(Pair[Ch]);
			const float Limited = (A <= 0.5f) ? A : 0.5f + 0.4f * std::tanh((A - 0.5f) / 0.4f);
			const float V = (Pair[Ch] < 0.f) ? -Limited : Limited;
			OutInterleaved[n * 2 + static_cast<std::size_t>(Ch)] = static_cast<std::int16_t>(std::lround(V * 32767.f));
		}
	}
}

}   // namespace SnorkelerVenueDsp
