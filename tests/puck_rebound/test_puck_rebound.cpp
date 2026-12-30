#include <cmath>
#include <cstdio>
#include <vector>

#include "../../Source/PoolSnorkeler/UwhPuckRebound.h"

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

struct FSlideEnd
{
	double X = 0.0, Y = 0.0;
	int Bounces = 0;
};

FSlideEnd RunSteppedSlide(double X0, double Y0, double Dx, double Dy, double V0, double Decel,
	const std::vector<double>& Dts, const FUwhArenaBox2D& Box, const FUwhWallReboundParams& Params)
{
	double X = X0, Y = Y0, V = V0;
	int Bounces = 0;
	for (double Dt : Dts)
	{
		if (V <= 0.0) { break; }
		const FUwhSlideReboundResult R = UwhStepSlideWithWallRebounds(X, Y, Dx, Dy, V, Decel, Dt, Box, Params);
		X = R.EndX;
		Y = R.EndY;
		Dx = R.DirX;
		Dy = R.DirY;
		V = R.EndSpeed;
		Bounces += R.BounceCount;
		Check(X >= Box.MinX - 1e-6 && X <= Box.MaxX + 1e-6, "puck X must stay inside arena");
		Check(Y >= Box.MinY - 1e-6 && Y <= Box.MaxY + 1e-6, "puck Y must stay inside arena");
	}
	return { X, Y, Bounces };
}
} // namespace

int main()
{
	const FUwhArenaBox2D Box{ 1260.0, 3740.0, 510.0, 1990.0 };
	FUwhWallReboundParams WParams;
	WParams.NormalRestitution = 0.32;
	WParams.TangentRetention = 0.78;
	WParams.MinReboundSpeed = 35.0;

	const std::vector<double> Clocks[4] = {
		MakeClock(4.0, 1.0 / 30.0),
		MakeClock(4.0, 1.0 / 60.0),
		MakeClock(4.0, 1.0 / 120.0),
		MakeJitteredClock(4.0)
	};

	// 1. Angled wall rebound: exact same rest position across 30/60/120/jittered AND matches GetPredictedRestLocation (Dt=1e6).
	{
		const double X0 = 2500.0, Y0 = 1900.0;
		const double Dx = 0.8, Dy = 0.6; // angled into Y=1990 wall
		const double V0 = 420.0, Decel = 250.0;
		const FUwhSlideReboundResult Pred = UwhStepSlideWithWallRebounds(X0, Y0, Dx, Dy, V0, Decel, 1e6, Box, WParams);
		Check(Pred.BounceCount >= 1, "angled wall shot must bounce");
		Check(Pred.EndY < Box.MaxY - 10.0, "rebounded puck must come off the wall");
		Check(Pred.EndX > X0 + 80.0, "rebounded puck must keep tangential travel along wall");

		for (int c = 0; c < 4; ++c)
		{
			const FSlideEnd E = RunSteppedSlide(X0, Y0, Dx, Dy, V0, Decel, Clocks[c], Box, WParams);
			const double Err = std::hypot(E.X - Pred.EndX, E.Y - Pred.EndY);
			Check(Err < 0.5, "wall rebound rest point must agree within 0.5 cm across 30/60/120/jittered and prediction");
			Check(E.Bounces == Pred.BounceCount, "wall bounce count must agree across all clocks");
		}
	}

	// 2. Corner rebound (two walls in one step at 30 fps): stays inside arena and matches across all clocks.
	{
		const double X0 = 3710.0, Y0 = 1965.0;
		const double Dx = 0.75, Dy = 0.6614;
		const double V0 = 520.0, Decel = 250.0;
		const FUwhSlideReboundResult Pred = UwhStepSlideWithWallRebounds(X0, Y0, Dx, Dy, V0, Decel, 1e6, Box, WParams);
		Check(Pred.BounceCount >= 2, "corner shot must bounce off two walls");
		Check(Pred.EndX < Box.MaxX && Pred.EndY < Box.MaxY, "corner rebound must stay strictly inside arena");

		for (int c = 0; c < 4; ++c)
		{
			const FSlideEnd E = RunSteppedSlide(X0, Y0, Dx, Dy, V0, Decel, Clocks[c], Box, WParams);
			const double Err = std::hypot(E.X - Pred.EndX, E.Y - Pred.EndY);
			Check(Err < 0.5, "corner rebound must agree within 0.5 cm across all clocks");
		}
	}

	// 3. Slow slide into wall stops against the wall (< MinReboundSpeed).
	{
		const FUwhSlideReboundResult R = UwhStepSlideWithWallRebounds(2500.0, 1980.0, 0.0, 1.0, 90.0, 250.0, 1.0, Box, WParams);
		// Vhit ~ 63 cm/s -> 0.32 * 63 = 20.2 < 35 -> stops against wall.
		Check(R.bStoppedAtWall && R.EndSpeed == 0.0, "slow slide into wall must stop against wall");
		Check(std::abs(R.EndY - Box.MaxY) < 0.2, "stopped puck rests at wall");
	}

	// 4. Body deflection: strong loss, high flick passes over, NEVER stuck inside capsule (even if starting inside).
	{
		FUwhBodyDeflectParams BParams;
		const double RestZ = -298.5;
		const FUwhBodyCapsule2D Cap{ 2445.0, 1250.0, 2535.0, 1250.0, BParams.CapsuleRadiusCm };

		// Direct hit into torso side -> deflected with strong loss and placed strictly outside capsule.
		FUwhPuckStepSpeed SS;
		SS.Kind = EUwhPuckStepKind::Constant;
		SS.Speed0 = 300.0;
		const FUwhBodyDeflectHit H = UwhSweptBodyDeflect(
			{ 2500.0, 1180.0, RestZ }, { 2500.0, 1280.0, RestZ }, Cap, RestZ, SS, BParams);
		Check(H.bHit, "puck sliding into torso must deflect");
		Check(H.OutSpeed < 120.0, "body deflection must apply strong speed loss");
		Check(H.OutDirY < -0.5, "head-on body hit must rebound away from torso");
		double Cx = 0.0, Cy = 0.0;
		const double DOut = std::sqrt(UwhClosestPtOnSegment2D(H.OutPos.X, H.OutPos.Y, Cap.Ax, Cap.Ay, Cap.Bx, Cap.By, Cx, Cy));
		Check(DOut >= Cap.Radius + 1.0, "puck after body hit must lie strictly outside capsule");

		// Even if puck starts inside capsule, it is pushed strictly outside.
		const FUwhBodyDeflectHit HIn = UwhSweptBodyDeflect(
			{ 2500.0, 1255.0, RestZ }, { 2500.0, 1265.0, RestZ }, Cap, RestZ, SS, BParams);
		Check(HIn.bHit, "puck starting inside capsule must be ejected");
		const double DOutIn = std::sqrt(UwhClosestPtOnSegment2D(HIn.OutPos.X, HIn.OutPos.Y, Cap.Ax, Cap.Ay, Cap.Bx, Cap.By, Cx, Cy));
		Check(DOutIn >= Cap.Radius + 1.0, "ejected puck must lie strictly outside capsule");

		// High flick (> 32 cm) passes cleanly over the body.
		const FUwhBodyDeflectHit HOver = UwhSweptBodyDeflect(
			{ 2500.0, 1180.0, RestZ + 45.0 }, { 2500.0, 1280.0, RestZ + 42.0 }, Cap, RestZ, SS, BParams);
		Check(!HOver.bHit, "high flick > 32 cm must pass cleanly over body");
	}

	// 7. Replay TickSlide's exact per-frame sub-step sequence (hit split, PushInEpsilon nudge,
	//    restart from nudged point) across 30/60/120 Hz and jittered clocks and verify it matches
	//    UwhStepSlideWithWallRebounds(..., Dt=1e6) prediction within 0.5 cm.
	{
		const FUwhArenaBox2D Arena{ 10.0, 4990.0, 10.0, 2490.0 };
		FUwhWallReboundParams WP;
		const double Decel = 200.0;
		const double X0 = 4750.0, Y0 = 2250.0, Speed0 = 600.0;
		const double DirX = 0.72, DirY = std::sqrt(1.0 - 0.72 * 0.72);
		const FUwhSlideReboundResult Pred = UwhStepSlideWithWallRebounds(
			X0, Y0, DirX, DirY, Speed0, Decel, 1e6, Arena, WP);

		auto ReplayActor = [&](const std::vector<double>& Dts) {
			double X = X0, Y = Y0, Dx = DirX, Dy = DirY, Spd = Speed0;
			size_t Di = 0;
			for (double SimT = 0.0; SimT < 6.0 && Spd >= 1.0; )
			{
				double RemDt = Dts[Di % Dts.size()];
				++Di;
				SimT += RemDt;
				for (int B = 0; B < 6 && RemDt > 1e-6 && Spd >= 1.0; ++B)
				{
					const double TimeToStop = Spd / Decel;
					const double Step = std::min(RemDt, TimeToStop);
					const double Travel = Spd * Step - 0.5 * Decel * Step * Step;
					const double Nx = X + Dx * Travel;
					const double Ny = Y + Dy * Travel;
					const FUwhWallHit2D Hit = UwhFindFirstWallHit2D(X, Y, Nx, Ny, Arena);
					if (!Hit.bHit)
					{
						X = std::clamp(Nx, Arena.MinX, Arena.MaxX);
						Y = std::clamp(Ny, Arena.MinY, Arena.MaxY);
						Spd = std::max(0.0, Spd - Decel * Step);
						if (Spd < 1.0) { Spd = 0.0; }
						break;
					}
					const double HitDist = Travel * Hit.TimeU;
					const double Disc = std::max(0.0, Spd * Spd - 2.0 * Decel * HitDist);
					const double VHit = std::sqrt(Disc);
					const double HitDt = std::clamp((Spd - VHit) / Decel, 0.0, Step);
					double Rvx = 0.0, Rvy = 0.0;
					UwhReflectWallVelocity2D(Dx * VHit, Dy * VHit, Hit, WP, Rvx, Rvy);
					const double NewV = std::hypot(Rvx, Rvy);
					if (NewV < WP.MinReboundSpeed)
					{
						X = Hit.HitX; Y = Hit.HitY; Spd = 0.0;
						break;
					}
					Dx = Rvx / NewV; Dy = Rvy / NewV; Spd = NewV;
					X = std::clamp(Hit.HitX + Hit.NormalX * WP.PushInEpsilon, Arena.MinX, Arena.MaxX);
					Y = std::clamp(Hit.HitY + Hit.NormalY * WP.PushInEpsilon, Arena.MinY, Arena.MaxY);
					RemDt = std::max(0.0, RemDt - HitDt);
				}
			}
			return std::pair<double, double>{ X, Y };
		};

		const std::vector<std::vector<double>> Clocks = {
			{ 1.0 / 30.0 },
			{ 1.0 / 60.0 },
			{ 1.0 / 120.0 },
			{ 0.008, 0.055, 0.017, 0.041, 0.011, 0.033 },
		};
		for (const auto& Clk : Clocks)
		{
			const auto [Rx, Ry] = ReplayActor(Clk);
			const double Err = std::hypot(Rx - Pred.EndX, Ry - Pred.EndY);
			Check(Err <= 0.5, "actor substep replay matches Dt=1e6 wall prediction within 0.5 cm");
		}
	}

	if (GFailures == 0)
	{
		std::printf("PASS: all wall rebound, corner, prediction, and body deflection tests passed\n");
		return 0;
	}
	std::fprintf(stderr, "FAILED %d checks\n", GFailures);
	return 1;
}
