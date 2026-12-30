// Unit test for the "other swimmers heard under water" part of Source/PoolSnorkeler/SnorkelerWaterDsp.h.
// Built and run by tests/test_water_dsp.py; no Unreal needed.
#define SNORKELER_WATER_DSP_STANDALONE
#include "SnorkelerWaterDsp.h"

#include <cstdio>
#include <memory>
#include <vector>

static int Failures = 0;

static void Check(bool bOk, const char* What, double A = 0., double B = 0.)
{
	if (!bOk)
	{
		std::printf("FAIL: %s (%g, %g)\n", What, A, B);
		++Failures;
	}
}

static const float Fs = 48000.f;

// What USnorkelerWaterAudioComponent::PostNearbyEvent does: fill the slot, then bump the counter.
static void Post(FSnorkelerWaterParams& P, uint32 Kind, float Level, float Pan, float Far)
{
	const uint32 Seq = P.NearbySeq.load();
	const uint32 Slot = Seq % FSnorkelerWaterParams::NearbySlots;
	P.NearbyKind[Slot].store(Kind);
	P.NearbyGain[Slot].store(Level);
	P.NearbyPan[Slot].store(Pan);
	P.NearbyFar[Slot].store(Far);
	P.NearbySeq.store(Seq + 1);
}

struct FRun
{
	double Left = 0., Right = 0., Peak = 0.;
	bool bFinite = true;
	double Total() const { return Left + Right; }
};

// A swimmer lying still under water with the pressure bed muted. The voice still lets out a stray
// bubble of its own every few seconds at random, so the runs that are compared for silence mute the
// bubbles too (bBubbles false). Mean square per ear over Strokes events half a second apart.
template <typename FEvent>
static FRun Render(bool bLocal, bool bBubbles, int Strokes, FEvent Event)
{
	auto P = std::make_unique<FSnorkelerWaterParams>();
	P->ListenerUnder.store(1.f);
	P->BubbleGain.store(bBubbles ? 1.f : 0.f);
	P->SurfaceActivity.store(0.f);
	P->SnorkelOpen.store(0.f);
	P->BottomStill.store(1.f);
	P->BedGain.store(0.f);
	auto Dsp = std::make_unique<FSnorkelerWaterDsp>(*P, Fs, 2, bLocal);
	std::vector<float> Buf(2 * 24000);
	Dsp->Render(Buf.data(), 24000);   // let the smoothed controls settle
	FRun R;
	long Frames = 0;
	for (int S = 0; S < Strokes; ++S)
	{
		Event(*P);
		Dsp->Render(Buf.data(), 24000);
		for (int I = 0; I < 24000; ++I)
		{
			const double L = Buf[2 * I], Rr = Buf[2 * I + 1];
			if (!(L == L) || !(Rr == Rr)) { R.bFinite = false; }
			R.Left += L * L; R.Right += Rr * Rr;
			if (std::fabs(L) > R.Peak) { R.Peak = std::fabs(L); }
			if (std::fabs(Rr) > R.Peak) { R.Peak = std::fabs(Rr); }
		}
		Frames += 24000;
	}
	R.Left /= (double)Frames; R.Right /= (double)Frames;
	return R;
}

int main()
{
	// ---- the distance law -------------------------------------------------------------------
	const float Ref = 150.f, Max = 800.f;
	Check(FSnorkelerWaterDsp::NearbyLevel(0.f, Ref, Max) == 1.f, "full level beside the listener");
	Check(FSnorkelerWaterDsp::NearbyLevel(Ref, Ref, Max) == 1.f, "full level at the reference distance");
	Check(FSnorkelerWaterDsp::NearbyLevel(Max, Ref, Max) == 0.f, "silent at the limit");
	Check(FSnorkelerWaterDsp::NearbyLevel(Max * 3.f, Ref, Max) == 0.f, "silent beyond the limit");
	Check(FSnorkelerWaterDsp::NearbyLevel(Max - 1.f, Ref, Max) < 0.01f, "no step at the limit");
	Check(FSnorkelerWaterDsp::NearbyLevel(300.f, 0.f, Max) == 0.f, "a zero reference distance is silent, not a division by zero");
	Check(FSnorkelerWaterDsp::NearbyLevel(300.f, Ref, Ref) == 0.f, "a limit inside the reference distance is silent");
	float Prev = 1.f;
	for (float D = 0.f; D <= Max + 50.f; D += 5.f)
	{
		const float L = FSnorkelerWaterDsp::NearbyLevel(D, Ref, Max);
		Check(L <= Prev + 1e-6f && L >= 0.f && L <= 1.f, "level falls with distance and stays in 0..1", D, L);
		Prev = L;
	}

	// ---- what the voice plays ---------------------------------------------------------------
	const int N = 24;
	const FRun Silent = Render(true, false, N, [](FSnorkelerWaterParams&) {});
	const FRun Stray = Render(true, true, N, [](FSnorkelerWaterParams&) {});
	const FRun Near = Render(true, false, N, [&](FSnorkelerWaterParams& P) { Post(P, 0, FSnorkelerWaterDsp::NearbyLevel(150.f, Ref, Max), 0.5f, 0.f); });
	const FRun Far = Render(true, false, N, [&](FSnorkelerWaterParams& P) { Post(P, 0, FSnorkelerWaterDsp::NearbyLevel(450.f, Ref, Max), 0.5f, 0.5f); });
	const FRun Edge = Render(true, false, N, [&](FSnorkelerWaterParams& P) { Post(P, 0, FSnorkelerWaterDsp::NearbyLevel(Max, Ref, Max), 0.5f, 1.f); });
	const FRun Own = Render(true, false, N, [](FSnorkelerWaterParams& P) { P.KickStrength.store(1.f); P.KickAtSurface.store(0.f); P.KickSeq.fetch_add(1); });
	const FRun Bubbles = Render(true, true, N, [](FSnorkelerWaterParams& P) { Post(P, 1, 1.f, 0.5f, 0.f); });
	Check(Silent.Total() < 1e-12, "the test's baseline is silent", Silent.Total());
	Check(Near.Total() > 1e-6, "a fin stroke beside the listener is heard", Near.Total());
	Check(Far.Total() > 1e-8, "a fin stroke 4.5 m away is still heard", Far.Total());
	Check(Far.Total() < 0.5 * Near.Total(), "farther is quieter", Far.Total(), Near.Total());
	Check(Edge.Total() < 1e-12, "nothing at the limit of hearing", Edge.Total());
	Check(Near.Total() < 0.8 * Own.Total(), "another swimmer's stroke is quieter than the listener's own", Near.Total(), Own.Total());
	Check(Bubbles.Total() > 3. * Stray.Total() + 1e-8, "nearby bubbles are heard over the listener's own stray ones", Bubbles.Total(), Stray.Total());

	// left and right
	const FRun PanL = Render(true, false, N, [](FSnorkelerWaterParams& P) { Post(P, 0, 1.f, 0.1f, 0.f); });
	const FRun PanR = Render(true, false, N, [](FSnorkelerWaterParams& P) { Post(P, 0, 1.f, 0.9f, 0.f); });
	Check(PanL.Left > 2. * PanL.Right, "a swimmer on the left is louder in the left ear", PanL.Left, PanL.Right);
	Check(PanR.Right > 2. * PanR.Left, "a swimmer on the right is louder in the right ear", PanR.Left, PanR.Right);

	// a bot's own splash voice never plays other swimmers
	const FRun Remote = Render(false, false, N, [](FSnorkelerWaterParams& P) { Post(P, 0, 1.f, 0.5f, 0.f); });
	Check(Remote.Total() < 1e-12, "a remote splash voice ignores nearby-swimmer events", Remote.Total());

	// more events in one block than the ring holds: bounded, finite, no crash
	const FRun Flood = Render(true, true, 8, [](FSnorkelerWaterParams& P) { for (int I = 0; I < 100; ++I) { Post(P, (uint32)(I & 1), 1.f, 0.5f, 0.f); } });
	Check(Flood.bFinite && Flood.Peak <= 1.0, "a flood of events stays finite and inside full scale", Flood.Peak);
	Check(Flood.Total() > 1e-6, "a flood of events still plays", Flood.Total());
	std::printf("near %.3g far %.3g own %.3g bubbles %.3g stray %.3g flood peak %.3g\n", Near.Total(), Far.Total(), Own.Total(), Bubbles.Total(), Stray.Total(), Flood.Peak);

	std::printf("%s\n", Failures == 0 ? "ok" : "failed");
	return Failures == 0 ? 0 : 1;
}
