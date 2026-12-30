#include "UwhPuckIntercept.h"

#include <cmath>
#include <cstdio>
#include <vector>

static int gFailures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s (line %d)\n", msg, __LINE__); ++gFailures; } } while (0)

// Simulate a puck moving linearly from Start->End against a blade moving BStart->BEnd
// using a given sequence of step durations summing to TotalT.
static FUwhInterceptHit SimStepped(
	FUwhVec3 PStart, FUwhVec3 PEnd,
	FUwhVec3 BStart, FUwhVec3 BEnd,
	double TotalT, double RestZ,
	double BladeFwdX, double BladeFwdY,
	const std::vector<double>& Dts,
	const FUwhInterceptParams& Params)
{
	auto Lerp3 = [](FUwhVec3 A, FUwhVec3 B, double T) -> FUwhVec3 {
		return { A.X + (B.X - A.X) * T, A.Y + (B.Y - A.Y) * T, A.Z + (B.Z - A.Z) * T };
	};
	const double Speed = std::hypot(PEnd.X - PStart.X, PEnd.Y - PStart.Y) / TotalT;
	double Elapsed = 0.0;
	for (double Dt : Dts)
	{
		const double T0 = std::min(1.0, Elapsed / TotalT);
		const double T1 = std::min(1.0, (Elapsed + Dt) / TotalT);
		const FUwhVec3 P0 = Lerp3(PStart, PEnd, T0);
		const FUwhVec3 P1 = Lerp3(PStart, PEnd, T1);
		const FUwhVec3 B0 = Lerp3(BStart, BEnd, T0);
		const FUwhVec3 B1 = Lerp3(BStart, BEnd, T1);
		const FUwhInterceptHit Hit = UwhSweptBladeIntercept(P0, P1, B0, B1, RestZ, Speed, BladeFwdX, BladeFwdY, Params);
		if (Hit.bHit)
		{
			FUwhInterceptHit Global = Hit;
			Global.TimeU = T0 + Hit.TimeU * (T1 - T0);
			return Global;
		}
		Elapsed += Dt;
		if (Elapsed >= TotalT - 1e-9) { break; }
	}
	return {};
}

static std::vector<double> FixedSteps(double TotalT, int Fps)
{
	const double Dt = 1.0 / static_cast<double>(Fps);
	const int N = static_cast<int>(std::ceil(TotalT / Dt)) + 1;
	return std::vector<double>(N, Dt);
}

int main()
{
	const FUwhInterceptParams P;
	const double RestZ = -298.5;

	// 1. Test that FAILS without the sweep: a fast puck crosses a stationary blade in one 30 fps step
	//    so both endpoints P0 (-60 cm) and P1 (+60 cm) are well outside HorizontalRadiusCm (24 cm).
	{
		const FUwhVec3 P0{ -60.0, 0.0, RestZ };
		const FUwhVec3 P1{  60.0, 0.0, RestZ };
		const FUwhVec3 B0{   0.0, 5.0, RestZ };
		const FUwhVec3 B1{   0.0, 5.0, RestZ };
		CHECK(std::hypot(P0.X - B0.X, P0.Y - B0.Y) > P.HorizontalRadiusCm, "P0 must be outside blade radius");
		CHECK(std::hypot(P1.X - B1.X, P1.Y - B1.Y) > P.HorizontalRadiusCm, "P1 must be outside blade radius");
		const FUwhInterceptHit Hit = UwhSweptBladeIntercept(P0, P1, B0, B1, RestZ, 360.0, -1.0, 0.0, P);
		CHECK(Hit.bHit, "Swept intercept must catch fast puck crossing blade mid-step");
		CHECK(std::abs(Hit.TimeU - 0.5) < 1e-6, "Mid-step crossing must resolve at u=0.5");
		CHECK(Hit.Outcome == EUwhInterceptOutcome::Knockdown, "360 cm/s shot must be a Knockdown, not CleanTake");
	}

	// 2. Frame-rate independence: 30, 60, 120 fps and jittered steps all agree on hit/miss & outcome.
	{
		const std::vector<double> Jittered = { 0.041, 0.011, 0.037, 0.008, 0.029, 0.019, 0.044, 0.015, 0.033, 0.022, 0.041 };
		const FUwhVec3 PStart{ 0.0, 0.0, RestZ };
		const FUwhVec3 PEnd{ 90.0, 0.0, RestZ };
		const FUwhVec3 BStart{ 45.0, -30.0, RestZ };
		const FUwhVec3 BEnd{   45.0,  30.0, RestZ }; // blade sweeps across lane at t=0.5
		const double TotalT = 0.30; // 300 cm/s puck

		const auto H30  = SimStepped(PStart, PEnd, BStart, BEnd, TotalT, RestZ, -1.0, 0.0, FixedSteps(TotalT, 30), P);
		const auto H60  = SimStepped(PStart, PEnd, BStart, BEnd, TotalT, RestZ, -1.0, 0.0, FixedSteps(TotalT, 60), P);
		const auto H120 = SimStepped(PStart, PEnd, BStart, BEnd, TotalT, RestZ, -1.0, 0.0, FixedSteps(TotalT, 120), P);
		const auto HJit = SimStepped(PStart, PEnd, BStart, BEnd, TotalT, RestZ, -1.0, 0.0, Jittered, P);
		CHECK(H30.bHit && H60.bHit && H120.bHit && HJit.bHit, "30/60/120/jittered must all hit moving blade");
		CHECK(H30.Outcome == H60.Outcome && H60.Outcome == H120.Outcome && H120.Outcome == HJit.Outcome,
			"30/60/120/jittered outcomes must match");

		// Just beside a still blade (y = 26 cm > 24 cm): all framerates must miss.
		const FUwhVec3 SideB{ 45.0, 26.0, RestZ };
		CHECK(!SimStepped(PStart, PEnd, SideB, SideB, TotalT, RestZ, -1.0, 0.0, FixedSteps(TotalT, 30), P).bHit, "30 fps miss beside");
		CHECK(!SimStepped(PStart, PEnd, SideB, SideB, TotalT, RestZ, -1.0, 0.0, FixedSteps(TotalT, 60), P).bHit, "60 fps miss beside");
		CHECK(!SimStepped(PStart, PEnd, SideB, SideB, TotalT, RestZ, -1.0, 0.0, FixedSteps(TotalT, 120), P).bHit, "120 fps miss beside");
		CHECK(!SimStepped(PStart, PEnd, SideB, SideB, TotalT, RestZ, -1.0, 0.0, Jittered, P).bHit, "jittered miss beside");
	}

	// 3. Height ceiling: high flick passes over, low flick is caught.
	{
		const FUwhVec3 B{ 50.0, 0.0, RestZ };
		const auto High = UwhSweptBladeIntercept({ 0.0, 0.0, RestZ + 35.0 }, { 100.0, 0.0, RestZ + 35.0 }, B, B, RestZ, 200.0, -1.0, 0.0, P);
		const auto Low  = UwhSweptBladeIntercept({ 0.0, 0.0, RestZ + 12.0 }, { 100.0, 0.0, RestZ + 12.0 }, B, B, RestZ, 200.0, -1.0, 0.0, P);
		CHECK(!High.bHit, "High flick (+35 cm) must pass over blade");
		CHECK(Low.bHit, "Low flick (+12 cm) must be intercepted");
		CHECK(Low.Outcome == EUwhInterceptOutcome::CleanTake, "200 cm/s low flick into facing blade is CleanTake");
	}

	// 4. Deterministic CleanTake vs Knockdown (facing vs away, slow vs fast).
	{
		const FUwhVec3 B{ 50.0, 0.0, RestZ };
		const auto SlowAway = UwhSweptBladeIntercept({ 0.0, 0.0, RestZ }, { 100.0, 0.0, RestZ }, B, B, RestZ, 120.0, 1.0, 0.0, P);
		const auto MedFace  = UwhSweptBladeIntercept({ 0.0, 0.0, RestZ }, { 100.0, 0.0, RestZ }, B, B, RestZ, 200.0, -1.0, 0.0, P);
		const auto MedAway  = UwhSweptBladeIntercept({ 0.0, 0.0, RestZ }, { 100.0, 0.0, RestZ }, B, B, RestZ, 200.0,  1.0, 0.0, P);
		const auto FastFace = UwhSweptBladeIntercept({ 0.0, 0.0, RestZ }, { 100.0, 0.0, RestZ }, B, B, RestZ, 320.0, -1.0, 0.0, P);
		CHECK(SlowAway.Outcome == EUwhInterceptOutcome::CleanTake, "Slow puck (120 cm/s) is always CleanTake");
		CHECK(MedFace.Outcome  == EUwhInterceptOutcome::CleanTake, "Medium puck (200 cm/s) facing blade is CleanTake");
		CHECK(MedAway.Outcome  == EUwhInterceptOutcome::Knockdown, "Medium puck (200 cm/s) from behind is Knockdown");
		CHECK(FastFace.Outcome == EUwhInterceptOutcome::Knockdown, "Fast shot (320 cm/s) is always Knockdown");
	}

	// 5. Goal-first ordering inside one step.
	{
		const FUwhVec3 GoalMin{ 3733.0, 1100.0, -305.0 };
		const FUwhVec3 GoalMax{ 3767.0, 1400.0, -275.0 };
		// Puck goes from 3700 -> 3780 in one step; trough starts at 3733 (u = 33/80 = 0.4125).
		const FUwhVec3 P0{ 3700.0, 1250.0, RestZ };
		const FUwhVec3 P1{ 3780.0, 1250.0, RestZ };
		const double GoalU = UwhSweptSegmentBoxEntryU(P0, P1, GoalMin, GoalMax);
		CHECK(std::abs(GoalU - (33.0 / 80.0)) < 1e-6, "Goal entry u must match exact slab intersection");

		// Defender behind goal line at 3750 (u = 50/80 = 0.625 > GoalU): goal wins!
		const auto LateBlade = UwhSweptBladeIntercept(P0, P1, { 3750.0, 1250.0, RestZ }, { 3750.0, 1250.0, RestZ }, RestZ, 200.0, -1.0, 0.0, P);
		CHECK(LateBlade.bHit && GoalU < LateBlade.TimeU, "Puck entering goal trough before reaching blade must score");

		// Defender in front of goal line at 3720 (u = 20/80 = 0.25 < GoalU): blade saves it!
		const auto EarlyBlade = UwhSweptBladeIntercept(P0, P1, { 3720.0, 1250.0, RestZ }, { 3720.0, 1250.0, RestZ }, RestZ, 200.0, -1.0, 0.0, P);
		CHECK(EarlyBlade.bHit && EarlyBlade.TimeU < GoalU, "Blade in front of trough must intercept before goal");
	}

	if (gFailures == 0)
	{
		std::printf("ok (all swept interception, framerate, height, outcome & goal-order checks passed)\n");
		return 0;
	}
	std::printf("%d failure(s)\n", gFailures);
	return 1;
}
