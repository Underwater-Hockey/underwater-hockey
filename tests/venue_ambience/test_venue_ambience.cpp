// Unit test for Source/PoolSnorkeler/SnorkelerVenueAmbienceDsp.h, the indoor-hall and beach surface
// beds. Built and run by tests/test_venue_ambience.py; no Unreal needed.
//
//   test_venue_ambience [out_dir]     with out_dir, also writes hall.wav and shore.wav to listen to
#include "SnorkelerVenueAmbienceDsp.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace Dsp = SnorkelerVenueDsp;

static int Failures = 0;
static int Checks = 0;

static void Check(bool bOk, const char* Bed, const char* What, double Got, double Limit)
{
	++Checks;
	if (!bOk)
	{
		std::printf("FAIL: %s: %s (got %.4f, limit %.4f)\n", Bed, What, Got, Limit);
		++Failures;
	}
}

static double Db(double Linear) { return 20.0 * std::log10(std::max(Linear, 1.e-12)); }

struct FStats
{
	double Rms = 0.0, Peak = 0.0, Mean = 0.0;
	double Brightness = 0.0;        // energy of the sample-to-sample difference over the signal's energy
	double EnvelopeSwingDb = 0.0;   // loudest 100 ms over quietest 100 ms
	double Correlation = 0.0;       // left against right
};

static FStats Measure(const std::vector<std::int16_t>& Pcm)
{
	FStats S;
	const std::size_t Frames = Pcm.size() / 2;
	double Sum = 0.0, SumSq = 0.0, DiffSq = 0.0, LL = 0.0, RR = 0.0, LR = 0.0;
	for (std::size_t n = 0; n < Frames; ++n)
	{
		const double L = Pcm[n * 2] / 32768.0, R = Pcm[n * 2 + 1] / 32768.0;
		const std::size_t Prev = (n + Frames - 1) % Frames;
		const double PrevL = Pcm[Prev * 2] / 32768.0;
		Sum += L + R; SumSq += L * L + R * R;
		DiffSq += (L - PrevL) * (L - PrevL);
		LL += L * L; RR += R * R; LR += L * R;
		S.Peak = std::max({ S.Peak, std::fabs(L), std::fabs(R) });
	}
	S.Mean = Sum / static_cast<double>(Frames * 2);
	S.Rms = std::sqrt(SumSq / static_cast<double>(Frames * 2));
	S.Brightness = DiffSq / std::max(LL, 1.e-12);
	S.Correlation = LR / std::sqrt(std::max(LL * RR, 1.e-24));

	const std::size_t Window = static_cast<std::size_t>(Dsp::SampleRate / 10);
	double Loud = 0.0, Quiet = 1.e9;
	for (std::size_t Start = 0; Start + Window <= Frames; Start += Window)
	{
		double E = 0.0;
		for (std::size_t n = Start; n < Start + Window; ++n) { const double L = Pcm[n * 2] / 32768.0; E += L * L; }
		E = std::sqrt(E / static_cast<double>(Window));
		Loud = std::max(Loud, E); Quiet = std::min(Quiet, E);
	}
	S.EnvelopeSwingDb = Db(Loud) - Db(Quiet);
	return S;
}

/** How the join between the last sample and the first compares with every other pair of neighbours:
    the first and second differences across the seam against the 99.9th percentile of the loop's own.
    A click is a step or a kink far outside what the signal does anyway. */
static void CheckSeam(const std::vector<std::int16_t>& Pcm, const char* Bed)
{
	const std::size_t Frames = Pcm.size() / 2;
	for (int Ch = 0; Ch < 2; ++Ch)
	{
		auto At = [&](std::size_t n) { return Pcm[(n % Frames) * 2 + static_cast<std::size_t>(Ch)] / 32768.0; };
		std::vector<double> Step(Frames), Kink(Frames);
		for (std::size_t n = 0; n < Frames; ++n)
		{
			Step[n] = std::fabs(At(n + 1) - At(n));
			Kink[n] = std::fabs(At(n + 2) - 2.0 * At(n + 1) + At(n));
		}
		const double SeamStep = Step[Frames - 1];
		const double SeamKink = std::max(Kink[Frames - 1], Kink[Frames - 2]);
		const std::size_t Rank = Frames - Frames / 1000;
		std::nth_element(Step.begin(), Step.begin() + static_cast<std::ptrdiff_t>(Rank), Step.end());
		std::nth_element(Kink.begin(), Kink.begin() + static_cast<std::ptrdiff_t>(Rank), Kink.end());
		Check(SeamStep <= Step[Rank], Bed, "step across the loop seam is larger than 99.9% of ordinary steps", SeamStep, Step[Rank]);
		Check(SeamKink <= Kink[Rank], Bed, "kink across the loop seam is larger than 99.9% of ordinary kinks", SeamKink, Kink[Rank]);
	}

	// And the level must carry across: the 50 ms either side of the seam within 6 dB of each other.
	const std::size_t Window = static_cast<std::size_t>(Dsp::SampleRate / 20);
	double Before = 0.0, After = 0.0;
	for (std::size_t n = 0; n < Window; ++n)
	{
		const double A = Pcm[n * 2] / 32768.0, B = Pcm[(Frames - 1 - n) * 2] / 32768.0;
		After += A * A; Before += B * B;
	}
	const double Jump = std::fabs(Db(std::sqrt(After)) - Db(std::sqrt(Before)));
	Check(Jump < 6.0, Bed, "level jumps across the loop seam (dB)", Jump, 6.0);
}

static void WriteWav(const std::string& Path, const std::vector<std::int16_t>& Pcm)
{
	std::FILE* File = std::fopen(Path.c_str(), "wb");
	if (!File) { std::printf("could not write %s\n", Path.c_str()); return; }
	auto U32 = [&](std::uint32_t V) { std::fwrite(&V, 4, 1, File); };
	auto U16 = [&](std::uint16_t V) { std::fwrite(&V, 2, 1, File); };
	const std::uint32_t Bytes = static_cast<std::uint32_t>(Pcm.size() * 2);
	std::fwrite("RIFF", 1, 4, File); U32(36 + Bytes); std::fwrite("WAVEfmt ", 1, 8, File);
	U32(16); U16(1); U16(2); U32(static_cast<std::uint32_t>(Dsp::SampleRate)); U32(static_cast<std::uint32_t>(Dsp::SampleRate) * 4); U16(4); U16(16);
	std::fwrite("data", 1, 4, File); U32(Bytes);
	std::fwrite(Pcm.data(), 2, Pcm.size(), File);
	std::fclose(File);
}

int main(int ArgCount, char** Args)
{
	const char* Names[2] = { "hall", "shore" };
	FStats Stats[2];
	for (int b = 0; b < 2; ++b)
	{
		std::vector<std::int16_t> Pcm, Again;
		Dsp::RenderBed(static_cast<Dsp::EBed>(b), Pcm);
		Dsp::RenderBed(static_cast<Dsp::EBed>(b), Again);
		const char* Bed = Names[b];

		const std::size_t Expected = static_cast<std::size_t>(Dsp::LoopSeconds * static_cast<float>(Dsp::SampleRate)) * 2;
		Check(Pcm.size() == Expected, Bed, "loop length in samples", static_cast<double>(Pcm.size()), static_cast<double>(Expected));
		Check(Pcm == Again, Bed, "two renders differ (the bed must be the same on every device and run)", 0.0, 0.0);
		if (Pcm.size() != Expected) { continue; }

		const FStats S = Stats[b] = Measure(Pcm);
		// The level bed it stands in for is S_AmbientSurface, which the swimmer plays at fixed volumes:
		// a bed more than a couple of dB off it would be a louder or quieter venue, not a different one.
		const double OffTarget = std::fabs(Db(S.Rms) - Db(static_cast<double>(Dsp::TargetRms)));
		Check(OffTarget < 1.5, Bed, "RMS is away from the level bed's (dB)", OffTarget, 1.5);
		Check(S.Peak < 0.95, Bed, "peak is at or near clipping", S.Peak, 0.95);
		Check(std::fabs(S.Mean) < 0.002, Bed, "DC offset", S.Mean, 0.002);
		Check(S.Correlation > 0.2 && S.Correlation < 0.95, Bed, "left / right correlation (wide, but not two unrelated ears)", S.Correlation, 0.95);
		CheckSeam(Pcm, Bed);

		std::printf("%s: rms %.1f dBFS, peak %.2f, L/R corr %.2f, envelope swing %.1f dB, brightness %.3f\n",
			Bed, Db(S.Rms), S.Peak, S.Correlation, S.EnvelopeSwingDb, S.Brightness);
		if (ArgCount > 1) { WriteWav(std::string(Args[1]) + "/" + Bed + ".wav", Pcm); }
	}

	// What makes them two different places: a hall is a steady, dull room tone; surf comes and goes
	// and hisses.
	Check(Stats[1].EnvelopeSwingDb > Stats[0].EnvelopeSwingDb + 3.0, "shore", "surf does not swell and fall more than the hall's room tone (dB)",
		Stats[1].EnvelopeSwingDb, Stats[0].EnvelopeSwingDb + 3.0);
	Check(Stats[0].EnvelopeSwingDb < 12.0, "hall", "room tone is not steady (dB between loudest and quietest 100 ms)", Stats[0].EnvelopeSwingDb, 12.0);
	Check(Stats[1].Brightness > Stats[0].Brightness, "shore", "surf is not brighter than the hall", Stats[1].Brightness, Stats[0].Brightness);

	std::printf("%d checks, %d failures\n", Checks, Failures);
	return Failures == 0 ? 0 : 1;
}
