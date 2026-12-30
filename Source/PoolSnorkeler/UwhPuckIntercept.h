#pragma once

// Underwater Hockey - swept puck-vs-blade pass interception and goal-first ordering, as plain maths.
//
// No Unreal types on purpose (only <algorithm> / <cmath>), so tests/test_puck_intercept.py can
// compile and verify it without an engine. APuckActor uses this inside TickSlide and TickFlight so
// interceptions are frame-rate independent (30, 60, 120 fps and uneven clocks agree) and a puck
// that reaches a goal trough before meeting a blade in the same step still scores.

#include <algorithm>
#include <cmath>

struct FUwhVec3
{
	double X = 0.0;
	double Y = 0.0;
	double Z = 0.0;
};

struct FUwhInterceptParams
{
	/** Horizontal capture radius (cm): blade effective reach + puck radius (not ArmReach / StealRadius). */
	double HorizontalRadiusCm = 24.0;
	/** Maximum puck height above floor rest Z (cm) that a bottom swimmer's blade can cover. */
	double MaxHeightAboveFloorCm = 22.0;
	/** Puck speed (cm/s) at or below which any blade contact is a clean take. */
	double CleanTakeSpeedCmPerSec = 150.0;
	/** Puck speed (cm/s) at or below which a blade facing the incoming puck takes it cleanly. */
	double FacingTakeSpeedCmPerSec = 240.0;
	/** Minimum dot(BladeForward2D, -PuckDir2D) to count as facing the incoming puck. */
	double MinFacingDot = 0.35;
};

enum class EUwhInterceptOutcome : int
{
	None = 0,
	CleanTake = 1,
	Knockdown = 2,
};

struct FUwhInterceptHit
{
	bool bHit = false;
	/** Normalized time u in [0, 1] along the step where closest horizontal approach occurred. */
	double TimeU = 1.0;
	/** Horizontal separation (cm) at TimeU. */
	double DistXY = 1e9;
	/** Puck world position at TimeU. */
	FUwhVec3 PuckPos{};
	/** Clean take vs fast knockdown. */
	EUwhInterceptOutcome Outcome = EUwhInterceptOutcome::None;
};

/** Closest horizontal (XY) approach between a moving puck segment P0->P1 and a moving blade segment
    B0->B1 over u in [0, 1], with vertical height check at u against RestZ + MaxHeightAboveFloorCm.
    Also classifies deterministic CleanTake vs Knockdown from SpeedCmPerSec and BladeForward2D. */
inline FUwhInterceptHit UwhSweptBladeIntercept(
	const FUwhVec3& P0, const FUwhVec3& P1,
	const FUwhVec3& B0, const FUwhVec3& B1,
	double RestZ,
	double SpeedCmPerSec,
	double BladeFwdX, double BladeFwdY,
	const FUwhInterceptParams& Params)
{
	FUwhInterceptHit Out;

	const double D0x = P0.X - B0.X;
	const double D0y = P0.Y - B0.Y;
	const double Vx  = (P1.X - P0.X) - (B1.X - B0.X);
	const double Vy  = (P1.Y - P0.Y) - (B1.Y - B0.Y);
	const double V2  = Vx * Vx + Vy * Vy;

	double U = 0.0;
	if (V2 > 1e-12)
	{
		U = std::clamp(-(D0x * Vx + D0y * Vy) / V2, 0.0, 1.0);
	}

	const double Rx = D0x + U * Vx;
	const double Ry = D0y + U * Vy;
	const double DistSq = Rx * Rx + Ry * Ry;
	const double MaxR = std::max(0.0, Params.HorizontalRadiusCm);
	if (DistSq > MaxR * MaxR)
	{
		return Out;
	}

	const double PuckZ = P0.Z + U * (P1.Z - P0.Z);
	if (PuckZ > RestZ + Params.MaxHeightAboveFloorCm)
	{
		return Out;
	}

	Out.bHit = true;
	Out.TimeU = U;
	Out.DistXY = std::sqrt(DistSq);
	Out.PuckPos = { P0.X + U * (P1.X - P0.X), P0.Y + U * (P1.Y - P0.Y), PuckZ };

	const double Pdx = P1.X - P0.X;
	const double Pdy = P1.Y - P0.Y;
	const double PdLen = std::sqrt(Pdx * Pdx + Pdy * Pdy);
	const double BfLen = std::sqrt(BladeFwdX * BladeFwdX + BladeFwdY * BladeFwdY);
	double FacingDot = 0.0;
	if (PdLen > 1e-9 && BfLen > 1e-9)
	{
		// Blade facing the incoming puck means BladeForward aligns with -PuckDir.
		FacingDot = (BladeFwdX * (-Pdx) + BladeFwdY * (-Pdy)) / (BfLen * PdLen);
	}

	const double V = std::max(0.0, SpeedCmPerSec);
	if (V <= Params.CleanTakeSpeedCmPerSec
		|| (V <= Params.FacingTakeSpeedCmPerSec && FacingDot >= Params.MinFacingDot))
	{
		Out.Outcome = EUwhInterceptOutcome::CleanTake;
	}
	else
	{
		Out.Outcome = EUwhInterceptOutcome::Knockdown;
	}
	return Out;
}

/** First normalized entry time u in [0, 1] of segment P0->P1 into an axis-aligned box [BoxMin, BoxMax].
    Returns > 1.0 (2.0) when the segment never enters the box. Used to preserve goal-first ordering
    inside one step: if a puck enters a goal trough at u_goal <= u_blade, the goal counts. */
inline double UwhSweptSegmentBoxEntryU(
	const FUwhVec3& P0, const FUwhVec3& P1,
	const FUwhVec3& BoxMin, const FUwhVec3& BoxMax)
{
	double TMin = 0.0;
	double TMax = 1.0;

	const double P0a[3] = { P0.X, P0.Y, P0.Z };
	const double P1a[3] = { P1.X, P1.Y, P1.Z };
	const double BMin[3] = { BoxMin.X, BoxMin.Y, BoxMin.Z };
	const double BMax[3] = { BoxMax.X, BoxMax.Y, BoxMax.Z };

	for (int i = 0; i < 3; ++i)
	{
		const double D = P1a[i] - P0a[i];
		if (!(std::abs(D) >= 1e-12))
		{
			if (P0a[i] < BMin[i] || P0a[i] > BMax[i]) { return 2.0; }
			continue;
		}
		const double InvD = 1.0 / D;
		double T0 = (BMin[i] - P0a[i]) * InvD;
		double T1 = (BMax[i] - P0a[i]) * InvD;
		if (T0 > T1) { std::swap(T0, T1); }
		TMin = std::max(TMin, T0);
		TMax = std::min(TMax, T1);
		if (TMin > TMax) { return 2.0; }
	}
	return TMin;
}
