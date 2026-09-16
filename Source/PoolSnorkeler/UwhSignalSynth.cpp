#include "UwhSignalSynth.h"

#include "Math/RandomStream.h"

namespace UwhSignalSynth
{
	namespace
	{
		/** Grow Out (zero-filled) so it holds at least EndSample samples. */
		void UwhSynthEnsure(TArray<float>& Out, int32 EndSample)
		{
			if (Out.Num() < EndSample)
			{
				Out.SetNumZeroed(EndSample);
			}
		}
	}

	void AddBuzzerBlast(TArray<float>& Out, float StartSeconds, float Seconds)
	{
		if (Seconds <= 0.f) { return; }
		const int32 Start = FMath::Max(0, FMath::RoundToInt(StartSeconds * SampleRate));
		const int32 Count = FMath::RoundToInt(Seconds * SampleRate);
		UwhSynthEnsure(Out, Start + Count);

		const double Fundamental = 440.0;
		const double Fifth = Fundamental * 1.5;
		const double BuzzHz = 55.0;
		const double Attack = 0.008;
		const double Release = 0.030;
		const double Drive = 1.8;
		const double DriveNorm = 1.0 / FMath::Tanh(Drive);

		for (int32 N = 0; N < Count; ++N)
		{
			const double T = static_cast<double>(N) / SampleRate;
			const double Env = FMath::Clamp(FMath::Min(T / Attack, (Seconds - T) / Release), 0.0, 1.0);

			// Band-limited square (odd harmonics up to the 9th) on both oscillators: harsh enough to
			// cut through water noise, and nothing above ~6 kHz to alias.
			double Tone = 0.0;
			for (int32 K = 1; K <= 9; K += 2)
			{
				Tone += FMath::Sin(2.0 * UE_DOUBLE_PI * Fundamental * K * T) / K;
				Tone += 0.5 * FMath::Sin(2.0 * UE_DOUBLE_PI * Fifth * K * T) / K;
			}
			const double Buzz = 1.0 - 0.35 * (0.5 + 0.5 * FMath::Sin(2.0 * UE_DOUBLE_PI * BuzzHz * T));
			const double Sample = FMath::Tanh(Drive * 0.6 * Tone * Buzz) * DriveNorm;
			Out[Start + N] += static_cast<float>(Sample * Env * 0.8);
		}
	}

	void AddPipeStrike(TArray<float>& Out, float StartSeconds, float Velocity, int32 NoiseSeed)
	{
		const double Seconds = 1.3;
		const int32 Start = FMath::Max(0, FMath::RoundToInt(StartSeconds * SampleRate));
		const int32 Count = FMath::RoundToInt(Seconds * SampleRate);
		UwhSynthEnsure(Out, Start + Count);

		// The 5 ft pipe: free-free bending modes. f1 = 22.37 c r / (2 pi L^2) with c ~ 5100 m/s,
		// radius of gyration ~1.07 cm (1.5 in tube) and L 1.524 m gives ~84 Hz; the half under water
		// takes the low modes down fast, which is why the lowest amplitude is small.
		static const double PipeRatio[] = { 1.0, 2.756, 5.404, 8.933, 13.345, 18.64 };
		static const double PipeAmp[]   = { 0.12, 0.40, 0.60, 0.50, 0.34, 0.20 };
		static const double PipeTau[]   = { 0.22, 0.50, 0.42, 0.30, 0.20, 0.12 };
		const double PipeF1 = 84.0;
		// The 12 in striker: same tube maths at L 0.305 m, ~2.1 kHz, rings briefly in the hand.
		static const double StrikerRatio[] = { 1.0, 2.756 };
		static const double StrikerAmp[]   = { 0.32, 0.14 };
		static const double StrikerTau[]   = { 0.09, 0.045 };
		const double StrikerF1 = 2090.0;

		FRandomStream Rng(NoiseSeed);
		const double Gain = FMath::Clamp(static_cast<double>(Velocity), 0.0, 1.0);

		for (int32 N = 0; N < Count; ++N)
		{
			const double T = static_cast<double>(N) / SampleRate;
			const double Attack = FMath::Min(1.0, T / 0.0015);
			double Sample = 0.0;
			for (int32 M = 0; M < static_cast<int32>(UE_ARRAY_COUNT(PipeRatio)); ++M)
			{
				const double F = PipeF1 * PipeRatio[M];
				const double Decay = FMath::Exp(-T / PipeTau[M]);
				Sample += PipeAmp[M] * Decay * (FMath::Sin(2.0 * UE_DOUBLE_PI * F * T)
					+ 0.45 * FMath::Sin(2.0 * UE_DOUBLE_PI * F * 1.004 * T + 0.7));
			}
			for (int32 M = 0; M < static_cast<int32>(UE_ARRAY_COUNT(StrikerRatio)); ++M)
			{
				Sample += StrikerAmp[M] * FMath::Exp(-T / StrikerTau[M])
					* FMath::Sin(2.0 * UE_DOUBLE_PI * StrikerF1 * StrikerRatio[M] * T);
			}
			// Contact click: a few ms of noise, the metal-on-metal "tick" you hear before the ring.
			const double Click = FMath::Exp(-T / 0.0025);
			if (Click > 1e-4)
			{
				Sample += 0.9 * Click * (Rng.FRand() * 2.0 - 1.0);
			}
			Out[Start + N] += static_cast<float>(Sample * Attack * Gain);
		}
	}

	void ToPcm16(const TArray<float>& In, float TargetPeak, TArray<uint8>& OutBytes)
	{
		float Peak = 0.f;
		for (float S : In) { Peak = FMath::Max(Peak, FMath::Abs(S)); }
		const float Scale = (Peak > UE_SMALL_NUMBER) ? FMath::Clamp(TargetPeak, 0.f, 1.f) / Peak : 0.f;

		OutBytes.SetNumUninitialized(In.Num() * 2);
		for (int32 N = 0; N < In.Num(); ++N)
		{
			const int32 Value = FMath::Clamp(FMath::RoundToInt(In[N] * Scale * 32767.f), -32768, 32767);
			const uint16 Bits = static_cast<uint16>(static_cast<int16>(Value));
			OutBytes[N * 2] = static_cast<uint8>(Bits & 0xFF);
			OutBytes[N * 2 + 1] = static_cast<uint8>((Bits >> 8) & 0xFF);
		}
	}
}
