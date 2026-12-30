#include <cmath>
#include <cstdio>
#include <vector>

#include "../../Source/PoolSnorkeler/UwhPuckIntercept.h"

namespace
{
int GFailures = 0;

void Check(bool Cond, const char* Msg)
{
	if (!Cond)
	{
		std::fprintf(stderr, "FAIL: %s\n", Msg);
		++GFailures;
	}
}

struct FSimResult
{
	bool bHit = false;
	EUwhInterceptOutcome Outcome = EUwhInterceptOutcome::None;
	FUwhVec3 Pos{};
	double Speed = 0.0;
};

FSimResult SimulateSlide(double V0, double Decel, double BladeX, double BladeY,
	double FwdX, double FwdY, const std::vector<double>& Dts, const FUwhInterceptParams& Params)
{
	double X = 0.0;
	double V = V0;
	const double RestZ = -298.5;
	const FUwhVec3 B{ BladeX, BladeY, RestZ };
	for (double Dt : Dts)
	{
		if (V <= 0.0) { break; }
		const double Step = std::min(Dt, V / Decel);
		const double Travel = std::max(0.0, V * Step - 0.5 * Decel * Step * Step);
		const FUwhVec3 P0{ X, 0.0, RestZ };
		const FUwhVec3 P1{ X + Travel, 0.0, RestZ };
		FUwhPuckStepSpeed SS;
		SS.Kind = EUwhPuckStepKind::Sliding;
		SS.Speed0 = V;
		SS.Decel = Decel;
		SS.Travel = Travel;
		const FUwhInterceptHit H = UwhSweptBladeIntercept(P0, P1, B, B, RestZ, SS, FwdX, FwdY, Params);
		if (H.bHit)
		{
			return { true, H.Outcome, H.PuckPos, H.SpeedAtHit };
		}
		X += Travel;
		V = std::max(0.0, V - Decel * Step);
	}
	return {};
}

double FlickAlong(double U, double Drag)
{
	if (Drag < 0.01) { return U; }
	return (1.0 - std::exp(-Drag * U)) / (1.0 - std::exp(-Drag));
}

FSimResult SimulateSinkingFlick(double Range, double Dur, double Drag, double Peak,
	double BladeX, double BladeY, double FwdX, double FwdY,
	const std::vector<double>& Dts, const FUwhInterceptParams& Params)
{
	const double RestZ = -298.5;
	const FUwhVec3 B{ BladeX, BladeY, RestZ };
	double T = 0.0;
	double PrevU = 0.0;
	double PrevX = 0.0;
	double PrevZ = RestZ;
	for (double Dt : Dts)
	{
		T += Dt;
		const double U = std::min(1.0, T / Dur);
		const double Along0 = FlickAlong(PrevU, Drag);
		const double Along1 = FlickAlong(U, Drag);
		const double X1 = Range * Along1;
		// Smooth parabolic arc peaking at U=0.5.
		const double Z1 = RestZ + Peak * 4.0 * U * (1.0 - U);
		const FUwhVec3 P0{ PrevX, 0.0, PrevZ };
		const FUwhVec3 P1{ X1, 0.0, Z1 };
		FUwhPuckStepSpeed SS;
		SS.Kind = EUwhPuckStepKind::Flying;
		SS.FlightRange = Range;
		SS.FlightDuration = Dur;
		SS.WaterDrag = Drag;
		SS.Along0 = Along0;
		SS.Along1 = Along1;
		const FUwhInterceptHit H = UwhSweptBladeIntercept(P0, P1, B, B, RestZ, SS, FwdX, FwdY, Params);
		if (H.bHit)
		{
			return { true, H.Outcome, H.PuckPos, H.SpeedAtHit };
		}
		PrevU = U;
		PrevX = X1;
		PrevZ = Z1;
		if (U >= 1.0) { break; }
	}
	return {};
}

std::vector<double> MakeClock(double TotalSec, double FixedDt)
{
	std::vector<double> Out;
	double T = 0.0;
	while (T < TotalSec)
	{
		Out.push_back(FixedDt);
		T += FixedDt;
	}
	return Out;
}

std::vector<double> MakeJitteredClock(double TotalSec)
{
	const double Pattern[] = { 0.008, 0.052, 0.017, 0.044, 0.011, 0.039, 0.029, 0.055 };
	std::vector<double> Out;
	double T = 0.0;
	int Idx = 0;
	while (T < TotalSec)
	{
		const double Dt = Pattern[Idx % 8];
		Out.push_back(Dt);
		T += Dt;
		++Idx;
	}
	return Out;
}
} // namespace

int main()
{
	FUwhInterceptParams Params;
	Params.HorizontalRadiusCm = 26.0;
	Params.MaxHeightAboveFloorCm = 22.0;
	Params.CleanTakeSpeedCmPerSec = 100.0;
	Params.FacingTakeSpeedCmPerSec = 170.0;
	Params.MinFacingDot = 0.35;

	const double RestZ = -298.5;

	// 1. Fails without swept collision: puck starts 40 cm before blade and ends 40 cm past blade in 1 step.
	{
		const FUwhVec3 P0{ 0.0, 0.0, RestZ };
		const FUwhVec3 P1{ 80.0, 0.0, RestZ };
		const FUwhVec3 B{ 40.0, 0.0, RestZ };
		const FUwhInterceptHit H = UwhSweptBladeIntercept(P0, P1, B, B, RestZ, 260.0, -1.0, 0.0, Params);
		Check(H.bHit, "swept hit must catch fast puck tunneling across still blade");
		Check(H.Outcome == EUwhInterceptOutcome::Knockdown, "fast 260 cm/s puck must be knockdown");
		// First entry into R=26 around X=40 is X = 40 - 26 = 14.0 cm.
		Check(std::abs(H.PuckPos.X - 14.0) < 0.01, "first entry X must be 14.0 cm (40 - R)");
	}

	// 2. First-entry contact point (< 1 cm) & outcome invariance across 30/60/120 fps & jittered,
	//    including cases close to BOTH speed limits (96 vs 104 around 100; 166 vs 174 around 170).
	{
		const std::vector<double> Clocks[4] = {
			MakeClock(3.0, 1.0 / 30.0),
			MakeClock(3.0, 1.0 / 60.0),
			MakeClock(3.0, 1.0 / 120.0),
			MakeJitteredClock(3.0)
		};
		const double Decel = 180.0;
		const double BladeX = 120.0;
		const double EntryX = BladeX - Params.HorizontalRadiusCm; // 94.0 cm

		auto CheckSlideSpeedCase = [&](double TargetEntrySpeed, double FwdX, double FwdY, EUwhInterceptOutcome Expected, const char* Label)
		{
			const double V0 = std::sqrt(TargetEntrySpeed * TargetEntrySpeed + 2.0 * Decel * EntryX);
			FSimResult Ref = SimulateSlide(V0, Decel, BladeX, 0.0, FwdX, FwdY, Clocks[2], Params);
			Check(Ref.bHit && Ref.Outcome == Expected, Label);
			for (int c = 0; c < 4; ++c)
			{
				FSimResult R = SimulateSlide(V0, Decel, BladeX, 0.0, FwdX, FwdY, Clocks[c], Params);
				Check(R.bHit, Label);
				Check(R.Outcome == Expected, Label);
				const double PosErr = std::hypot(R.Pos.X - Ref.Pos.X, R.Pos.Y - Ref.Pos.Y);
				Check(PosErr < 1.0, "slide contact point must agree within 1 cm across all clocks");
				Check(std::abs(R.Speed - TargetEntrySpeed) < 0.2, "analytic entry speed must match target across all clocks");
			}
		};

		// Sideways blade (non-facing): clean-take threshold = 100 cm/s.
		CheckSlideSpeedCase(96.0,  0.0, 1.0, EUwhInterceptOutcome::CleanTake, "non-facing 96 cm/s -> CleanTake");
		CheckSlideSpeedCase(104.0, 0.0, 1.0, EUwhInterceptOutcome::Knockdown, "non-facing 104 cm/s -> Knockdown");
		// Facing blade: facing-take threshold = 170 cm/s.
		CheckSlideSpeedCase(166.0, -1.0, 0.0, EUwhInterceptOutcome::CleanTake, "facing 166 cm/s -> CleanTake");
		CheckSlideSpeedCase(174.0, -1.0, 0.0, EUwhInterceptOutcome::Knockdown, "facing 174 cm/s -> Knockdown");
	}

	// 3. Sinking flick entering horizontal radius ABOVE 22 cm and dropping into reach inside [u_enter, u_exit].
	{
		const std::vector<double> Clocks[4] = {
			MakeClock(2.0, 1.0 / 30.0),
			MakeClock(2.0, 1.0 / 60.0),
			MakeClock(2.0, 1.0 / 120.0),
			MakeJitteredClock(2.0)
		};
		// Peak 60 cm, Range 220 cm, Dur 1.0 s, Drag 1.2: blade near landing zone at X=200 cm.
		// Puck enters X=174 cm well above 22 cm and drops below 22 cm before exiting X=226 cm.
		FSimResult Ref = SimulateSinkingFlick(220.0, 1.0, 1.2, 60.0, 200.0, 0.0, -1.0, 0.0, Clocks[2], Params);
		Check(Ref.bHit, "sinking flick dropping into 22 cm inside radius must be caught");
		Check(Ref.Pos.Z <= RestZ + Params.MaxHeightAboveFloorCm + 0.05, "sinking flick hit Z must be <= MaxHeight");
		for (int c = 0; c < 4; ++c)
		{
			FSimResult R = SimulateSinkingFlick(220.0, 1.0, 1.2, 60.0, 200.0, 0.0, -1.0, 0.0, Clocks[c], Params);
			Check(R.bHit, "sinking flick must hit at all clocks");
			Check(R.Outcome == Ref.Outcome, "sinking flick outcome must match across all clocks");
			const double PosErr = std::hypot(R.Pos.X - Ref.Pos.X, R.Pos.Y - Ref.Pos.Y);
			Check(PosErr < 1.0, "sinking flick contact point must agree within 1 cm across all clocks");
		}
	}

	// 4. High flick completely over 22 cm passes clean; beside blade (> R) misses.
	{
		const FUwhVec3 P0{ 0.0, 0.0, RestZ + 45.0 };
		const FUwhVec3 P1{ 80.0, 0.0, RestZ + 40.0 };
		const FUwhVec3 B{ 40.0, 0.0, RestZ };
		const FUwhInterceptHit H = UwhSweptBladeIntercept(P0, P1, B, B, RestZ, 200.0, -1.0, 0.0, Params);
		Check(!H.bHit, "high flick > 22 cm must pass over blade");

		const FUwhVec3 S0{ 0.0, 30.0, RestZ };
		const FUwhVec3 S1{ 80.0, 30.0, RestZ };
		const FUwhInterceptHit H2 = UwhSweptBladeIntercept(S0, S1, B, B, RestZ, 120.0, -1.0, 0.0, Params);
		Check(!H2.bHit, "puck 30 cm beside blade (> 26 cm) must miss");
	}

	// 5. Goal-first ordering inside one step compared against first-entry blade time.
	{
		const FUwhVec3 P0{ 0.0, 0.0, RestZ };
		const FUwhVec3 P1{ 100.0, 0.0, RestZ };
		const FUwhVec3 B{ 70.0, 0.0, RestZ }; // blade first entry at X = 44 cm -> u = 0.44
		const FUwhInterceptHit H = UwhSweptBladeIntercept(P0, P1, B, B, RestZ, 250.0, -1.0, 0.0, Params);
		const double GoalBefore = UwhSweptSegmentBoxEntryU(P0, P1, { 30.0, -50.0, RestZ - 10.0 }, { 50.0, 50.0, RestZ + 30.0 });
		const double GoalAfter  = UwhSweptSegmentBoxEntryU(P0, P1, { 55.0, -50.0, RestZ - 10.0 }, { 80.0, 50.0, RestZ + 30.0 });
		Check(H.bHit && GoalBefore <= H.TimeU, "goal entered at X=30 before blade entry X=44 must count first");
		Check(H.bHit && GoalAfter > H.TimeU, "blade entered at X=44 before goal at X=55 must intercept first");
	}

	// 6. Knockdown direction: never continues straight through defending swimmer.
	{
		double Ox = 0.0, Oy = 0.0;
		// Head-on shot (+X) into facing blade (-X): must bounce back toward -X.
		UwhComputeKnockdownDir2D(1.0, 0.0, -1.0, 0.0, -26.0, 0.0, Ox, Oy);
		Check(Ox < -0.9, "head-on knockdown must rebound away from blade");

		// Angled shot (+X) into angled blade (-0.707, +0.707): must deflect away from swimmer (dot(Out, BladeFwd) > 0).
		UwhComputeKnockdownDir2D(1.0, 0.0, -0.7071, 0.7071, -20.0, 15.0, Ox, Oy);
		Check(Ox * (-0.7071) + Oy * 0.7071 > 0.5, "angled front knockdown must deflect away from swimmer");

		// Sideways glancing shot (+X) past blade (+Y offset): must deflect laterally toward +Y, not straight +X.
		UwhComputeKnockdownDir2D(1.0, 0.0, 0.0, 1.0, 0.0, 20.0, Ox, Oy);
		Check(Oy > 0.6, "glancing knockdown must deflect laterally away from blade");
	}

	if (GFailures == 0)
	{
		std::printf("PASS: all swept interception first-entry, analytic-speed, sinking-flick, goal-order & knockdown tests passed\n");
		return 0;
	}
	std::fprintf(stderr, "FAILED %d checks\n", GFailures);
	return 1;
}
