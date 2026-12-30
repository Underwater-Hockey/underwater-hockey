// Underwater Hockey - procedural water sound synthesis (the DSP half of USnorkelerWaterAudioComponent).
//
// Everything here runs on the AUDIO RENDER THREAD, inside ISoundGenerator::OnGenerateAudio. It has
// no UObject, no allocation after construction and no locks: the game thread talks to it only through
// FSnorkelerWaterParams, a block of std::atomic values (continuous controls) and sequence counters
// (one-shot events). Design, sound list and tunables: docs/audio.md.
//
// The file deliberately depends on nothing but <atomic>, <cmath> and the engine's integer typedefs,
// so the exact same code can be compiled outside the engine and rendered to a WAV for inspection
// (define SNORKELER_WATER_DSP_STANDALONE before including it).
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

#ifdef SNORKELER_WATER_DSP_STANDALONE
using int32 = int32_t;
using uint32 = uint32_t;
#else
#include "HAL/Platform.h"
#endif

/** Shared control block. The game thread writes, the audio thread reads. */
struct FSnorkelerWaterParams
{
	// ---- continuous controls (both modes) ---------------------------------------------------
	/** Overall gain, 0..1+. */
	std::atomic<float> MasterGain{ 0.9f };
	/** 0 = the listener's ears are in air, 1 = under water. Local mode: the smoothed camera blend.
	    Remote mode: the listening player's camera state at the moment of the event. */
	std::atomic<float> ListenerUnder{ 0.f };

	// ---- continuous controls (local swimmer only) ---------------------------------------------
	/** Speed / MaxUnderwaterSwimSpeed (0..~1.6). */
	std::atomic<float> SpeedNorm{ 0.f };
	/** 0 at the surface .. 1 on the 3 m floor. */
	std::atomic<float> Depth01{ 0.f };
	/** 1 while lying still on the bottom (smoothed on the game thread). */
	std::atomic<float> BottomStill{ 0.f };
	/** Surface-state weight for the lapping bed: 1 floating, ~0.3 on the deck, 0 under. */
	std::atomic<float> SurfaceActivity{ 1.f };
	/** 1 while air flows through the snorkel (Surface state, snorkel top out). */
	std::atomic<float> SnorkelOpen{ 1.f };
	/** 0 relaxed .. 1 recovering hard (breathing period 3.6 s -> 2.0 s). */
	std::atomic<float> BreathRate01{ 0.f };
	/** Gain on the swimmer's own snorkel breathing: 1 in the mask view, lower in third person. */
	std::atomic<float> SelfVoiceGain{ 1.f };
	std::atomic<float> BedGain{ 1.f };
	std::atomic<float> KickGain{ 1.f };
	std::atomic<float> BubbleGain{ 1.f };
	std::atomic<float> SplashGain{ 1.f };
	std::atomic<float> BreathGain{ 1.f };

	// ---- other swimmers heard under water (local swimmer only) ----------------------------------
	// A small ring of one-shot events: the game thread fills slot (NearbySeq % NearbySlots) and then
	// bumps NearbySeq; the audio thread plays every slot it has not played yet. One writer, one reader.
	// If the writer laps the reader (more than NearbySlots events in one audio buffer) the reader skips
	// to the newest NearbySlots, and may at worst play one event with fields from two: a single odd grain.
	static constexpr uint32 NearbySlots = 8;
	std::atomic<uint32> NearbySeq{ 0 };
	/** 0 = a fin stroke, 1 = a few exhaled bubbles. */
	std::atomic<uint32> NearbyKind[NearbySlots] = {};
	/** Level at the listener, 0..1 (distance already applied; see FSnorkelerWaterDsp::NearbyLevel). */
	std::atomic<float> NearbyGain[NearbySlots] = {};
	/** 0 = hard left .. 1 = hard right. */
	std::atomic<float> NearbyPan[NearbySlots] = {};
	/** 0 = at arm's length .. 1 = at the edge of hearing: farther sounds lower and duller. */
	std::atomic<float> NearbyFar[NearbySlots] = {};

	// ---- one-shot events: bump the sequence AFTER writing the event's arguments -----------------
	std::atomic<uint32> DiveSeq{ 0 };
	std::atomic<float>  DiveStrength{ 1.f };
	/** 1 = entering the water from the deck (a jump in), 0 = a duck-dive off the surface. */
	std::atomic<float>  DiveIsEntry{ 0.f };

	std::atomic<uint32> SurfaceSeq{ 0 };
	std::atomic<float>  SurfaceStrength{ 1.f };
	/** 0..1 how flooded the snorkel is (0 = no clearing blast, e.g. a quick bob or a climb-out). */
	std::atomic<float>  SurfaceSnorkelClear{ 0.f };

	std::atomic<uint32> KickSeq{ 0 };
	std::atomic<float>  KickStrength{ 0.f };
	/** 1 = the fins are at the surface (splashy), 0 = underwater whoosh. */
	std::atomic<float>  KickAtSurface{ 0.f };

	std::atomic<uint32> ExhaleSeq{ 0 };
	std::atomic<float>  ExhaleStrength{ 1.f };

	/** Sequence values the generator treats as "already heard" when it is created (a remote voice
	    is started FOR an event, so the component stores the pre-event values here first). */
	std::atomic<uint32> BaseDiveSeq{ 0 };
	std::atomic<uint32> BaseSurfaceSeq{ 0 };
	std::atomic<uint32> BaseKickSeq{ 0 };
	std::atomic<uint32> BaseExhaleSeq{ 0 };
};

/** The synthesiser. One instance per playing voice; Render() is the only per-sample code. */
class FSnorkelerWaterDsp
{
public:
	static constexpr float SnorkelClearDelaySec = 0.18f;
public:
	static constexpr int32 BlockSize = 32;       // control-rate update interval (frames)
	static constexpr int32 MaxGrains = 14;       // filtered-noise voices (splashes, whooshes, breaths)
	static constexpr int32 MaxBubbles = 28;      // sine bubble voices
	static constexpr int32 MaxStreams = 6;       // bubble emitters (bursts, trickles, drips)

	enum class EBus : uint8_t { Water, Air, Direct };
	enum class EMode : uint8_t { LowPass, BandPass, HighPass };

	FSnorkelerWaterDsp(FSnorkelerWaterParams& InParams, float InSampleRate, int32 InNumChannels, bool bInLocal)
		: P(InParams)
		, Fs(InSampleRate > 1000.f ? InSampleRate : 48000.f)
		, NumCh(InNumChannels < 1 ? 1 : (InNumChannels > 8 ? 8 : InNumChannels))
		, bLocal(bInLocal)
	{
		LastDive = P.BaseDiveSeq.load();
		LastSurface = P.BaseSurfaceSeq.load();
		LastKick = P.BaseKickSeq.load();
		LastExhale = P.BaseExhaleSeq.load();
		LastNearby = P.NearbySeq.load();
		Rng = 0x9E3779B9u ^ (uint32)(reinterpret_cast<uintptr_t>(this) & 0xFFFFFFFFu);
		if (Rng == 0) { Rng = 0x1234567u; }
		for (FGrain& G : Grains) { G.bActive = false; }
		for (FBubble& B : Bubbles) { B.bActive = false; }
		for (FStream& S : Streams) { S.bActive = false; }
		BreathTimer = 0.8f;          // first breath a moment after spawn
		NextLap = 0.3f;
		NextTrickle = 4.f;
	}

	/** Writes NumFrames interleaved frames of NumCh channels. */
	void Render(float* Out, int32 NumFrames)
	{
		int32 Done = 0;
		while (Done < NumFrames)
		{
			const int32 N = (NumFrames - Done) < BlockSize ? (NumFrames - Done) : BlockSize;
			ControlBlock((float)N / Fs);
			RenderBlock(Out + Done * NumCh, N);
			Done += N;
		}
	}

	/** How loud another swimmer's fins and bubbles are at Dist (same unit as the other two): full
	    inside RefDist, falling as 1 / distance beyond it, and eased to exactly zero over the last 40%
	    before MaxDist so nothing switches on or off audibly at the edge. */
	static float NearbyLevel(float Dist, float RefDist, float MaxDist)
	{
		if (!(RefDist > 0.f) || !(MaxDist > RefDist) || !(Dist < MaxDist)) { return 0.f; }
		const float Near = RefDist / (Dist > RefDist ? Dist : RefDist);
		const float T = Clamp01((MaxDist - Dist) / (0.4f * MaxDist));
		return Near * T * T * (3.f - 2.f * T);
	}

private:
	// =====================================================================================
	// building blocks
	// =====================================================================================
	struct FSvf   // Andrew Simper's trapezoidal state-variable filter
	{
		float A1 = 0, A2 = 0, A3 = 0, K = 1, Ic1 = 0, Ic2 = 0;
		void Set(float Cut, float Q, float SampleRate)
		{
			const float Nyq = SampleRate * 0.49f;
			const float C = Cut < 20.f ? 20.f : (Cut > Nyq ? Nyq : Cut);
			const float G = std::tan(3.14159265f * C / SampleRate);
			K = 1.f / (Q < 0.3f ? 0.3f : Q);
			A1 = 1.f / (1.f + G * (G + K));
			A2 = G * A1;
			A3 = G * A2;
		}
		// returns LP / BP / HP for Mode
		float Tick(float X, EMode Mode)
		{
			const float V3 = X - Ic2;
			const float V1 = A1 * Ic1 + A2 * V3;
			const float V2 = Ic2 + A2 * Ic1 + A3 * V3;
			Ic1 = 2.f * V1 - Ic1;
			Ic2 = 2.f * V2 - Ic2;
			if (Mode == EMode::LowPass) { return V2; }
			if (Mode == EMode::BandPass) { return V1; }
			return X - K * V1 - V2;
		}
	};

	/** Filtered-noise event voice with an attack / hold / exponential-release envelope, an
	    exponential cutoff sweep, an optional delay and optional "sputter" (random gating). */
	struct FGrain
	{
		bool bActive = false;
		EBus Bus = EBus::Water;
		EMode Mode = EMode::BandPass;
		FSvf Filter;
		float CutStart = 1000, CutEnd = 1000, SweepTime = 0.2f, Q = 0.7f;
		float Delay = 0, Attack = 0.01f, Hold = 0, Release = 0.1f;   // seconds
		float Age = 0, Gain = 0, PanL = 0.707f, PanR = 0.707f;
		float Sputter = 0, SputterRate = 30, SputterTarget = 1, SputterLevel = 1, SputterClock = 0;
		float Env = 0, EnvStep = 0, ReleaseMul = 1;   // per-sample envelope, recomputed per block
		float Norm = 1;                               // band-pass gain makeup
	};

	/** One Minnaert bubble: a decaying sine whose pitch rises as the bubble shrinks / rises. */
	struct FBubble
	{
		bool bActive = false;
		EBus Bus = EBus::Water;
		float S = 0, C = 1;          // magic-circle oscillator state
		float E = 0.1f, EMul = 1;    // 2 sin(pi f / fs) and its per-sample growth
		float Amp = 0, AmpMul = 1;
		float PanL = 0.707f, PanR = 0.707f;
	};

	/** Emits bubbles stochastically for a while (a burst, a trickle, dripping water). */
	struct FStream
	{
		bool bActive = false;
		EBus Bus = EBus::Water;
		float Delay = 0, Life = 1, Age = 0;
		float Rate = 20, RateDecay = 0;   // bubbles / s, and its exponential decay (1/s)
		float FMin = 400, FMax = 1200, Amp = 0.1f, Chirp = 1.5f, Pan = 0.5f, PanSpread = 0.3f;
	};

	inline uint32 NextRand() { Rng ^= Rng << 13; Rng ^= Rng >> 17; Rng ^= Rng << 5; return Rng; }
	inline float Noise() { return (float)(int32)NextRand() * (1.f / 2147483648.f); }
	inline float Rand01() { return (float)(NextRand() >> 8) * (1.f / 16777216.f); }
	inline float RandRange(float A, float B) { return A + (B - A) * Rand01(); }
	static float Clamp01(float X) { return X < 0 ? 0 : (X > 1 ? 1 : X); }
	static float Lerp(float A, float B, float T) { return A + (B - A) * T; }
	static float OnePoleCoef(float Cut, float SampleRate) { return 1.f - std::exp(-2.f * 3.14159265f * Cut / SampleRate); }
	static void PanGains(float Pan, float& L, float& R) { const float Pn = Clamp01(Pan); L = std::sqrt(1.f - Pn); R = std::sqrt(Pn); }

	FGrain* SpawnGrain(EBus Bus, EMode Mode, float CutStart, float CutEnd, float SweepTime, float Q,
		float Delay, float Attack, float Hold, float Release, float Gain, float Pan)
	{
		if (Gain <= 0.0001f) { return nullptr; }
		// Take a free voice, else steal the quietest one that has finished its hold.
		FGrain* Slot = nullptr;
		float Quietest = 1e9f;
		for (FGrain& G : Grains)
		{
			if (!G.bActive) { Slot = &G; break; }
			const float Loudness = G.Gain * (G.Age > G.Delay + G.Attack + G.Hold ? G.Env : 1.f);
			if (Loudness < Quietest) { Quietest = Loudness; Slot = &G; }
		}
		FGrain& G = *Slot;
		G = FGrain();
		G.bActive = true; G.Bus = Bus; G.Mode = Mode;
		G.CutStart = CutStart; G.CutEnd = CutEnd; G.SweepTime = SweepTime > 0.001f ? SweepTime : 0.001f; G.Q = Q;
		G.Delay = Delay; G.Attack = Attack > 0.001f ? Attack : 0.001f; G.Hold = Hold; G.Release = Release > 0.005f ? Release : 0.005f;
		G.Gain = Gain;
		PanGains(Pan, G.PanL, G.PanR);
		// A band-pass of white noise loses level as Q rises and the band narrows; keep the grains
		// roughly comparable in loudness whatever their shape.
		G.Norm = (Mode == EMode::BandPass) ? (1.f + 0.6f * Q) : 1.f;
		G.Filter.Set(CutStart, Q, Fs);
		return &G;
	}

	void SpawnBubble(EBus Bus, float Freq, float Amp, float Pan, float Chirp)
	{
		FBubble* Slot = nullptr;
		float Quietest = 1e9f;
		for (FBubble& B : Bubbles)
		{
			if (!B.bActive) { Slot = &B; break; }
			if (B.Amp < Quietest) { Quietest = B.Amp; Slot = &B; }
		}
		FBubble& B = *Slot;
		B.bActive = true;
		B.Bus = Bus;
		const float F = Freq < 60.f ? 60.f : (Freq > Fs * 0.2f ? Fs * 0.2f : Freq);
		B.E = 2.f * std::sin(3.14159265f * F / Fs);
		B.S = 0.f; B.C = 1.f;
		// Damping after van den Doel (2005): d = 0.043 f + 0.0014 f^1.5 per second. Slightly slowed
		// so the short high bubbles read as "bloops" rather than clicks on a phone speaker.
		const float Damp = (0.043f * F + 0.0014f * F * std::sqrt(F)) * 0.7f;
		B.AmpMul = std::exp(-Damp / Fs);
		B.Amp = Amp;
		// The pitch rises by Chirp over roughly three time constants of the decay.
		const float Life = 3.f / (Damp > 1.f ? Damp : 1.f);
		B.EMul = std::exp(std::log(Chirp > 1.f ? Chirp : 1.f) / (Life * Fs));
		PanGains(Pan, B.PanL, B.PanR);
	}

	void SpawnStream(EBus Bus, float Delay, float Life, float Rate, float RateDecay, float FMin, float FMax,
		float Amp, float Chirp, float Pan, float PanSpread)
	{
		if (Amp <= 0.0001f || Rate <= 0.f) { return; }
		FStream* Slot = &Streams[0];
		for (FStream& S : Streams)
		{
			if (!S.bActive) { Slot = &S; break; }
			if (S.Age / (S.Life > 0.01f ? S.Life : 0.01f) > Slot->Age / (Slot->Life > 0.01f ? Slot->Life : 0.01f)) { Slot = &S; }
		}
		FStream& S = *Slot;
		S.bActive = true; S.Bus = Bus; S.Delay = Delay; S.Life = Life; S.Age = 0;
		S.Rate = Rate; S.RateDecay = RateDecay; S.FMin = FMin; S.FMax = FMax;
		S.Amp = Amp; S.Chirp = Chirp; S.Pan = Pan; S.PanSpread = PanSpread;
	}

	// =====================================================================================
	// events (audio thread, called from ControlBlock)
	// =====================================================================================
	void OnDive(float Strength, bool bEntry)
	{
		const float S = Strength * P.SplashGain.load();
		const float B = Strength * P.BubbleGain.load();
		// The air-side splash as the head goes in: bright, short. On the Air bus, so it closes down
		// under the muffle as the camera blend follows the head below the plane a moment later.
		SpawnGrain(EBus::Air, EMode::BandPass, bEntry ? 2600.f : 3200.f, 1500.f, 0.25f, 0.5f,
			0.f, 0.006f, bEntry ? 0.05f : 0.02f, bEntry ? 0.22f : 0.12f, (bEntry ? 0.55f : 0.32f) * S, 0.5f);
		// The plunge rush: water closing over the ears, a low-passed roar sweeping down.
		SpawnGrain(EBus::Water, EMode::LowPass, 2400.f, 260.f, 0.45f, 0.8f,
			0.03f, 0.04f, 0.10f, bEntry ? 0.45f : 0.32f, 0.90f * S, 0.5f);
		// Air stripped off the body and the hair: a dense burst of bubbles that thins out.
		SpawnStream(EBus::Water, 0.05f, bEntry ? 1.3f : 0.9f, bEntry ? 110.f : 70.f, 2.8f, 380.f, 1500.f, 0.18f * B, 1.6f, 0.5f, 0.45f);
		// The snorkel flooding: fewer, bigger (lower) bubbles glugging out of the tube near the head.
		if (bLocal)
		{
			SpawnStream(EBus::Water, 0.14f, 0.5f, 22.f, 1.5f, 210.f, 520.f, 0.26f * B, 1.3f, 0.55f, 0.15f);
		}
	}

	void OnSurface(float Strength, float Clear)
	{
		const float S = Strength * P.SplashGain.load();
		// Breaking through: a rush whose low-pass OPENS - the muffling lifting off the ears.
		SpawnGrain(EBus::Direct, EMode::LowPass, 450.f, 7000.f, 0.30f, 0.7f,
			0.f, 0.05f, 0.06f, 0.26f, 0.42f * S, 0.5f);
		// Water sheeting off the head and a bright wash of the surface around it.
		SpawnGrain(EBus::Direct, EMode::HighPass, 1800.f, 2600.f, 0.4f, 0.6f,
			0.06f, 0.02f, 0.05f, 0.30f, 0.12f * S, 0.5f);
		// Drips and runnels off the cap and the mask: high, strongly chirping droplets.
		SpawnStream(EBus::Direct, 0.12f, bLocal ? 1.6f : 0.9f, 16.f, 1.6f, 1300.f, 3800.f, 0.05f * S * P.BubbleGain.load(), 2.2f, 0.5f, 0.5f);

		if (Clear > 0.05f)
		{
			const float C = Clear * P.SplashGain.load();
			const float Delay = SnorkelClearDelaySec;
			// Snorkel-clearing blast: a forceful "pfff" (band-passed breath through the tube) with the
			// water slug sputtering out of the top as a gated spray hiss, and a low "thup" as it leaves.
			if (FGrain* G = SpawnGrain(EBus::Direct, EMode::BandPass, 1500.f, 1100.f, 0.3f, 0.9f,
				Delay, 0.012f, 0.16f, 0.09f, 0.40f * C, 0.5f))
			{
				G->Sputter = 0.55f; G->SputterRate = 38.f;
			}
			if (FGrain* G = SpawnGrain(EBus::Direct, EMode::HighPass, 3800.f, 3000.f, 0.3f, 0.7f,
				Delay + 0.01f, 0.01f, 0.13f, 0.10f, 0.20f * C, 0.5f))
			{
				G->Sputter = 0.85f; G->SputterRate = 52.f;
			}
			SpawnGrain(EBus::Direct, EMode::LowPass, 200.f, 140.f, 0.1f, 0.9f, Delay, 0.003f, 0.0f, 0.06f, 0.35f * C, 0.5f);
			SpawnStream(EBus::Direct, Delay + 0.05f, 0.35f, 30.f, 3.f, 1600.f, 4200.f, 0.05f * C, 2.0f, 0.5f, 0.3f);
			if (bLocal)
			{
				// The gasp that follows, then the breathing cycle restarts from its exhale.
				SpawnBreath(true, Delay + 0.55f, 1.3f);
				BreathTimer = Delay + 0.55f + 0.9f;
				bBreathNextIsInhale = false;
			}
		}
	}

	void OnKick(float Strength, bool bAtSurface)
	{
		if (!bLocal) { return; }
		bKickPanFlip = !bKickPanFlip;
		const float Pan = bKickPanFlip ? 0.38f : 0.62f;
		if (!bAtSurface)
		{
			// A fin stroke through the water: a low band-passed whoosh sweeping down, soft attack.
			const float K = Strength * P.KickGain.load();
			SpawnGrain(EBus::Water, EMode::BandPass, RandRange(340.f, 420.f), 150.f, 0.28f, 1.1f,
				0.f, 0.06f, 0.02f, 0.13f, 0.45f * K, Pan);
			// A touch of turbulence on sprint strokes only, low and short.
			if (Strength > 1.0f)
			{
				SpawnGrain(EBus::Water, EMode::BandPass, 600.f, 400.f, 0.2f, 0.8f, 0.03f, 0.04f, 0.0f, 0.07f, 0.05f * K, Pan);
			}
			// Fast kicking pulls the odd bubble off the fin tips.
			if (Rand01() < 0.35f * Strength)
			{
				SpawnBubble(EBus::Water, RandRange(900.f, 1900.f), 0.05f * P.BubbleGain.load(), Pan, 1.4f);
			}
		}
		else
		{
			// Fins breaking the surface behind the swimmer: a short splashy slap and a few droplets.
			// Only some strokes break the surface, and a fin slap heard from the head end is soft.
			if (Rand01() > 0.45f) { return; }
			const float K = Strength * P.SplashGain.load();
			SpawnGrain(EBus::Air, EMode::BandPass, 900.f, 600.f, 0.1f, 0.8f, 0.f, 0.006f, 0.0f, 0.045f, 0.045f * K, Pan);
			if (Rand01() < 0.3f)
			{
				SpawnStream(EBus::Air, 0.03f, 0.2f, 10.f, 4.f, 1200.f, 2800.f, 0.018f * K, 2.0f, Pan, 0.2f);
			}
		}
	}

	void OnExhale(float Strength)
	{
		if (!bLocal) { return; }
		// A deliberate exhale through the snorkel / nose: a longer column of mid-sized bubbles.
		SpawnStream(EBus::Water, 0.f, RandRange(0.7f, 1.1f), 26.f * Strength, 0.8f, 320.f, 1100.f,
			0.12f * Strength * P.BubbleGain.load(), 1.5f, 0.55f, 0.2f);
	}

	/** Another swimmer close by under water (local voice). Quieter and duller than the player's own
	    fins, and placed left or right of the view. */
	void OnNearby(uint32 Kind, float Level, float Pan, float Far)
	{
		if (!bLocal || !(Level > 0.f)) { return; }
		const float L = Level > 1.f ? 1.f : Level;
		const float F = Clamp01(Far);
		if (Kind == 0)
		{
			// The same low whoosh as the player's own stroke, starting lower the farther it comes from.
			SpawnGrain(EBus::Water, EMode::BandPass, Lerp(350.f, 230.f, F) * RandRange(0.92f, 1.08f), 135.f, 0.30f, 1.0f,
				0.f, 0.07f, 0.02f, 0.14f, 0.36f * L * P.KickGain.load(), Pan);
		}
		else
		{
			// A short cluster of exhaled bubbles.
			SpawnStream(EBus::Water, 0.f, RandRange(0.35f, 0.6f), 13.f, 1.5f, Lerp(480.f, 380.f, F), Lerp(1400.f, 950.f, F),
				0.09f * L * P.BubbleGain.load(), 1.4f, Pan, 0.06f);
		}
	}

	/** One snorkel breath: air rushing through a 2 cm tube - band-passed noise with a gentle rise and fall. */
	void SpawnBreath(bool bInhale, float Delay, float Loudness)
	{
		const float Gain = 0.10f * Loudness * P.BreathGain.load() * P.SelfVoiceGain.load();
		const float Period = Lerp(3.6f, 2.0f, Clamp01(P.BreathRate01.load()));
		if (bInhale)
		{
			const float Dur = 0.36f * Period;
			SpawnGrain(EBus::Air, EMode::BandPass, 1150.f, 1400.f, Dur, 1.4f, Delay, Dur * 0.65f, Dur * 0.15f, 0.07f, Gain, 0.5f);
			SpawnGrain(EBus::Air, EMode::BandPass, 2600.f, 2800.f, Dur, 2.5f, Delay, Dur * 0.65f, Dur * 0.15f, 0.06f, Gain * 0.2f, 0.5f);
		}
		else
		{
			const float Dur = 0.40f * Period;
			SpawnGrain(EBus::Air, EMode::BandPass, 1100.f, 850.f, Dur, 1.0f, Delay, Dur * 0.25f, Dur * 0.35f, 0.14f, Gain * 1.25f, 0.5f);
			SpawnGrain(EBus::Air, EMode::BandPass, 2200.f, 1900.f, Dur, 2.2f, Delay, Dur * 0.25f, Dur * 0.35f, 0.12f, Gain * 0.2f, 0.5f);
		}
	}

	// =====================================================================================
	// control rate
	// =====================================================================================
	void ControlBlock(float Dt)
	{
		// ---- events ---------------------------------------------------------------------
		const uint32 DiveNow = P.DiveSeq.load();
		if (DiveNow != LastDive) { LastDive = DiveNow; OnDive(P.DiveStrength.load(), P.DiveIsEntry.load() > 0.5f); }
		const uint32 SurfaceNow = P.SurfaceSeq.load();
		if (SurfaceNow != LastSurface) { LastSurface = SurfaceNow; OnSurface(P.SurfaceStrength.load(), P.SurfaceSnorkelClear.load()); }
		const uint32 KickNow = P.KickSeq.load();
		if (KickNow != LastKick) { LastKick = KickNow; OnKick(P.KickStrength.load(), P.KickAtSurface.load() > 0.5f); }
		const uint32 ExhaleNow = P.ExhaleSeq.load();
		if (ExhaleNow != LastExhale) { LastExhale = ExhaleNow; OnExhale(P.ExhaleStrength.load()); }
		const uint32 NearbyNow = P.NearbySeq.load();
		if (NearbyNow - LastNearby > FSnorkelerWaterParams::NearbySlots) { LastNearby = NearbyNow - FSnorkelerWaterParams::NearbySlots; }
		while (LastNearby != NearbyNow)
		{
			const uint32 Slot = LastNearby % FSnorkelerWaterParams::NearbySlots;
			OnNearby(P.NearbyKind[Slot].load(), P.NearbyGain[Slot].load(), P.NearbyPan[Slot].load(), P.NearbyFar[Slot].load());
			++LastNearby;
		}

		// ---- smoothed controls ------------------------------------------------------------
		const float SmoothA = 1.f - std::exp(-Dt / 0.06f);
		Under += (Clamp01(P.ListenerUnder.load()) - Under) * SmoothA;
		Speed += (P.SpeedNorm.load() - Speed) * (1.f - std::exp(-Dt / 0.25f));
		Master += (P.MasterGain.load() - Master) * SmoothA;

		// The muffle: air-borne sound heard from under water keeps only its low end. Log-interpolated
		// so the sweep sounds even as the ears go under / come out.
		const float Cut = std::exp(Lerp(std::log(16000.f), std::log(420.f), Under));
		MuffleCoef = OnePoleCoef(Cut, Fs);

		if (bLocal)
		{
			const float Depth = Clamp01(P.Depth01.load());
			const float Still = Clamp01(P.BottomStill.load());
			const float Bed = P.BedGain.load();
			// Underwater bed. Real water at 1-3 m in a pool is close to silent: what you hear is your own
			// body, bubbles and fins, not a roar. So the bed is only a faint, very dark hush (two 70 Hz
			// one-poles, about -50 dBFS) that sinks a little further when lying still on the bottom, and
			// flow noise only exists above cruising speed - a soft low-passed rush past the ears, never
			// a hiss. (It used to be a 150 Hz rumble + 700 Hz hiss + band-passed flow at -20 dBFS: on a
			// phone speaker that read as sitting under a waterfall.)
			RumbleGain = Bed * Under * (0.85f + 0.15f * Depth) * (1.f - 0.5f * Still);
			const float Sp = Speed < 1.6f ? (Speed > 0 ? Speed : 0) : 1.6f;
			const float Fast = Clamp01((Sp - 0.75f) / 0.85f);          // 0 at/below cruising, 1 at full sprint
			FlowGain = Bed * Under * Fast * Fast;
			FlowCoef = OnePoleCoef(160.f + 260.f * Fast, Fs);
			SwellPhase += Dt * 2.f * 3.14159265f * 0.07f;
			if (SwellPhase > 6.2831853f) { SwellPhase -= 6.2831853f; }
			RumbleGain *= 0.85f + 0.15f * std::sin(SwellPhase);

			// Surface: no continuous bed at all - only an occasional small lap against the mask or the
			// shoulder, a little more often while swimming. Short, soft and mid-low, with silence between.
			const float Act = Clamp01(P.SurfaceActivity.load()) * (1.f - Under);
			NextLap -= Dt;
			if (NextLap <= 0.f)
			{
				const float Busy = 1.f + 0.8f * (Sp > 1 ? 1 : Sp);
				NextLap = RandRange(1.4f, 3.8f) / Busy;
				if (Act > 0.01f)
				{
					const float LapCut = RandRange(320.f, 850.f);
					SpawnGrain(EBus::Air, EMode::BandPass, LapCut, LapCut * 0.7f, 0.15f, RandRange(0.7f, 1.1f),
						0.f, RandRange(0.012f, 0.03f), 0.f, RandRange(0.035f, 0.08f), RandRange(0.035f, 0.07f) * Act * Bed, RandRange(0.25f, 0.75f));
					if (Rand01() < 0.15f)
					{
						SpawnBubble(EBus::Air, RandRange(900.f, 2000.f), 0.015f * Act * Bed, RandRange(0.3f, 0.7f), 1.8f);
					}
				}
			}

			// Snorkel breathing while the tube is out of the water.
			if (P.SnorkelOpen.load() > 0.5f && Under < 0.5f)
			{
				BreathTimer -= Dt;
				if (BreathTimer <= 0.f)
				{
					const float Period = Lerp(3.6f, 2.0f, Clamp01(P.BreathRate01.load()));
					SpawnBreath(bBreathNextIsInhale, 0.f, 1.f + 0.4f * Clamp01(P.BreathRate01.load()));
					BreathTimer = bBreathNextIsInhale ? 0.46f * Period : 0.54f * Period;
					bBreathNextIsInhale = !bBreathNextIsInhale;
				}
			}
			else
			{
				// Tube under: the next breath at the surface starts with a fresh inhale.
				BreathTimer = 0.5f;
				bBreathNextIsInhale = true;
			}

			// Occasional stray bubbles: a little air escaping the mask skirt or the nose. Rarer when still.
			if (Under > 0.5f)
			{
				NextTrickle -= Dt * (1.f - 0.6f * Still);
				if (NextTrickle <= 0.f)
				{
					NextTrickle = RandRange(5.f, 11.f);
					SpawnStream(EBus::Water, 0.f, RandRange(0.25f, 0.6f), RandRange(8.f, 16.f), 1.f, 500.f, 1500.f,
						0.05f * P.BubbleGain.load(), 1.6f, RandRange(0.35f, 0.65f), 0.15f);
				}
			}
		}

		// ---- bubble streams -----------------------------------------------------------------
		for (FStream& S : Streams)
		{
			if (!S.bActive) { continue; }
			if (S.Delay > 0.f) { S.Delay -= Dt; continue; }
			S.Age += Dt;
			if (S.Age >= S.Life) { S.bActive = false; continue; }
			const float Rate = S.Rate * std::exp(-S.RateDecay * S.Age);
			float Expected = Rate * Dt;
			while (Expected > 0.f)
			{
				if (Rand01() < (Expected < 1.f ? Expected : 1.f))
				{
					// Bigger bubbles are rarer: bias toward the top of the range.
					const float T = std::sqrt(Rand01());
					const float F = Lerp(S.FMin, S.FMax, T);
					const float A = S.Amp * RandRange(0.5f, 1.f) * (0.6f + 0.4f * (1.f - T));
					SpawnBubble(S.Bus, F, A, S.Pan + RandRange(-S.PanSpread, S.PanSpread), S.Chirp * RandRange(0.85f, 1.15f));
				}
				Expected -= 1.f;
			}
		}

		// ---- grains: envelope and sweep at control rate -----------------------------------------
		for (FGrain& G : Grains)
		{
			if (!G.bActive) { continue; }
			if (G.Age < G.Delay) { G.Age += Dt; G.EnvStep = 0; G.ReleaseMul = 1; continue; }
			const float T = G.Age - G.Delay;
			float Target;
			if (T < G.Attack) { Target = (T + Dt) / G.Attack; if (Target > 1) { Target = 1; } }
			else if (T < G.Attack + G.Hold) { Target = 1.f; }
			else
			{
				Target = std::exp(-(T + Dt - G.Attack - G.Hold) / G.Release);
				if (Target < 0.0005f) { G.bActive = false; continue; }
			}
			G.EnvStep = (Target - G.Env) / (float)BlockSize;
			const float SweepT = T / G.SweepTime < 1.f ? T / G.SweepTime : 1.f;
			G.Filter.Set(G.CutStart * std::pow(G.CutEnd / G.CutStart, SweepT), G.Q, Fs);
			if (G.Sputter > 0.f)
			{
				G.SputterClock -= Dt;
				if (G.SputterClock <= 0.f)
				{
					G.SputterClock = RandRange(0.5f, 1.5f) / G.SputterRate;
					G.SputterTarget = 1.f - G.Sputter * Rand01();
				}
			}
			G.Age += Dt;
		}
	}

	// =====================================================================================
	// audio rate
	// =====================================================================================
	void RenderBlock(float* Out, int32 N)
	{
		const float RumbleA = OnePoleCoef(70.f, Fs);
		const float FlowA = FlowCoef;
		const bool bBedLive = RumbleGain > 0.0001f || FlowGain > 0.0001f;
		const float Mc = MuffleCoef;
		const float WaterBusGain = bLocal ? Lerp(0.30f, 1.f, Under) : 1.f;
		const float AirBusGain = Lerp(1.f, 0.55f, Under);

		for (int32 I = 0; I < N; ++I)
		{
			float WaterL = 0, WaterR = 0, AirL = 0, AirR = 0, DirL = 0, DirR = 0;

			if (bLocal && bBedLive)
			{
				// Beds (under water only): independent noise per ear for width, all of it heavily low-passed.
				const float NL = Noise(), NR = Noise();
				Rumble1L += RumbleA * (NL - Rumble1L); Rumble2L += RumbleA * (Rumble1L - Rumble2L);
				Rumble1R += RumbleA * (NR - Rumble1R); Rumble2R += RumbleA * (Rumble1R - Rumble2R);
				WaterL += Rumble2L * 0.30f * RumbleGain;
				WaterR += Rumble2R * 0.30f * RumbleGain;
				if (FlowGain > 0.0001f)
				{
					Flow1L += FlowA * (NR - Flow1L); Flow2L += FlowA * (Flow1L - Flow2L);
					Flow1R += FlowA * (NL - Flow1R); Flow2R += FlowA * (Flow1R - Flow2R);
					WaterL += Flow2L * 0.15f * FlowGain;
					WaterR += Flow2R * 0.15f * FlowGain;
				}
			}

			for (FGrain& G : Grains)
			{
				if (!G.bActive || G.Age < G.Delay) { continue; }
				G.Env += G.EnvStep;
				float X = G.Filter.Tick(Noise(), G.Mode) * G.Norm * G.Env * G.Gain;
				if (G.Sputter > 0.f)
				{
					G.SputterLevel += 0.02f * (G.SputterTarget - G.SputterLevel);
					X *= G.SputterLevel;
				}
				float& L = (G.Bus == EBus::Water) ? WaterL : (G.Bus == EBus::Air ? AirL : DirL);
				float& R = (G.Bus == EBus::Water) ? WaterR : (G.Bus == EBus::Air ? AirR : DirR);
				L += X * G.PanL;
				R += X * G.PanR;
			}

			for (FBubble& B : Bubbles)
			{
				if (!B.bActive) { continue; }
				B.S += B.E * B.C;
				B.C -= B.E * B.S;
				B.E *= B.EMul;
				if (B.E > 1.2f) { B.E = 1.2f; }
				const float X = B.S * B.Amp;
				B.Amp *= B.AmpMul;
				if (B.Amp < 0.00005f) { B.bActive = false; }
				float& L = (B.Bus == EBus::Water) ? WaterL : (B.Bus == EBus::Air ? AirL : DirL);
				float& R = (B.Bus == EBus::Water) ? WaterR : (B.Bus == EBus::Air ? AirR : DirR);
				L += X * B.PanL;
				R += X * B.PanR;
			}

			// Air bus through the two-pole muffle.
			Muffle1L += Mc * (AirL - Muffle1L); Muffle2L += Mc * (Muffle1L - Muffle2L);
			Muffle1R += Mc * (AirR - Muffle1R); Muffle2R += Mc * (Muffle1R - Muffle2R);
			float OutL, OutR;
			if (bLocal)
			{
				OutL = WaterL * WaterBusGain + Muffle2L * AirBusGain + DirL;
				OutR = WaterR * WaterBusGain + Muffle2R * AirBusGain + DirR;
			}
			else
			{
				// Remote voices: everything was air-borne at the source, so the muffle is the listener's.
				Muffle3L += Mc * (DirL + WaterL - Muffle3L); Muffle4L += Mc * (Muffle3L - Muffle4L);
				OutL = OutR = (Muffle2L * AirBusGain + Muffle4L * Lerp(1.f, 1.4f, Under));
			}
			OutL = SoftLimit(OutL * Master);
			OutR = SoftLimit(OutR * Master);

			if (NumCh == 1) { Out[I] = 0.5f * (OutL + OutR); }
			else
			{
				Out[I * NumCh] = OutL;
				Out[I * NumCh + 1] = OutR;
				for (int32 Ch = 2; Ch < NumCh; ++Ch) { Out[I * NumCh + Ch] = 0.f; }
			}
		}
	}

	/** Transparent below 0.7, then a smooth knee that never exceeds 1. */
	static float SoftLimit(float X)
	{
		const float A = X < 0 ? -X : X;
		if (A <= 0.7f) { return X; }
		const float Over = (A - 0.7f) / 0.3f;
		const float Y = 0.7f + 0.3f * (Over / (1.f + Over));
		return X < 0 ? -Y : Y;
	}

	FSnorkelerWaterParams& P;
	float Fs;
	int32 NumCh;
	bool bLocal;
	uint32 Rng = 1;

	uint32 LastDive = 0, LastSurface = 0, LastKick = 0, LastExhale = 0;
	uint32 LastNearby = 0;

	FGrain Grains[MaxGrains];
	FBubble Bubbles[MaxBubbles];
	FStream Streams[MaxStreams];

	float Under = 0, Speed = 0, Master = 0.9f;
	float MuffleCoef = 1;
	float RumbleGain = 0, FlowGain = 0, FlowCoef = 0;
	float SwellPhase = 0;
	float NextLap = 0.3f, NextTrickle = 4, BreathTimer = 0.8f;
	bool bBreathNextIsInhale = true;
	bool bKickPanFlip = false;

	float Rumble1L = 0, Rumble2L = 0, Rumble1R = 0, Rumble2R = 0;
	float Flow1L = 0, Flow2L = 0, Flow1R = 0, Flow2R = 0;
	float Muffle1L = 0, Muffle2L = 0, Muffle1R = 0, Muffle2R = 0, Muffle3L = 0, Muffle4L = 0;
};
