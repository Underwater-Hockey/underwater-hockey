#pragma once

// Underwater Hockey - swept puck-vs-blade pass interception and goal-first ordering, as plain maths.
//
// No Unreal types on purpose (only <algorithm> / <cmath>), so tests/test_puck_intercept.py can
// compile and verify it without an engine. APuckActor uses this inside TickSlide and TickFlight so
// interceptions use first-entry contact and analytic speed at the contact moment (frame-rate
// independent across 30, 60, 120 fps and uneven clocks) and a puck that reaches a goal trough
// before meeting a blade in the same step still scores.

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
	double HorizontalRadiusCm = 26.0;
	/** Maximum puck height above floor rest Z (cm) that a bottom swimmer's blade can cover. */
	double MaxHeightAboveFloorCm = 22.0;
	/** Puck speed (cm/s) at or below which any blade contact is a clean take. */
	double CleanTakeSpeedCmPerSec = 100.0;
	/** Puck speed (cm/s) at or below which a blade facing the incoming puck takes it cleanly. */
	double FacingTakeSpeedCmPerSec = 170.0;
	/** Minimum dot(BladeForward2D, -PuckDir2D) to count as facing the incoming puck. */
	double MinFacingDot = 0.35;
};

enum class EUwhInterceptOutcome : int
{
	None = 0,
	CleanTake = 1,
	Knockdown = 2,
};

enum class EUwhPuckStepKind : int
{
	Constant = 0,
	Sliding = 1,
	Flying = 2,
};

struct FUwhPuckStepSpeed
{
	EUwhPuckStepKind Kind = EUwhPuckStepKind::Constant;
	/** Constant speed (Constant) or start-of-step speed (Sliding), cm/s. */
	double Speed0 = 0.0;
	/** Constant deceleration (Sliding), cm/s^2. */
	double Decel = 0.0;
	/** Spatial travel length of this step (Sliding), cm. */
	double Travel = 0.0;
	/** Analytic flight curve parameters (Flying). */
	double FlightRange = 0.0;
	double FlightDuration = 1.0;
	double WaterDrag = 0.0;
	double Along0 = 0.0;
	double Along1 = 0.0;
};

/** Exact analytic horizontal speed (cm/s) of the puck at normalized position u in [0, 1] along the step,
    expressed as a function of spatial progress so it is independent of step duration / frame rate. */
inline double UwhPuckSpeedAtU(const FUwhPuckStepSpeed& S, double U)
{
	const double ClampedU = std::clamp(U, 0.0, 1.0);
	if (S.Kind == EUwhPuckStepKind::Sliding)
	{
		const double V0 = std::max(0.0, S.Speed0);
		const double Dec = std::max(0.0, S.Decel);
		const double Dist = std::max(0.0, S.Travel) * ClampedU;
		const double V2 = std::max(0.0, V0 * V0 - 2.0 * Dec * Dist);
		return std::sqrt(V2);
	}
	if (S.Kind == EUwhPuckStepKind::Flying)
	{
		const double Range = std::max(0.0, S.FlightRange);
		const double Dur = std::max(0.05, S.FlightDuration);
		const double Drag = std::max(0.0, S.WaterDrag);
		if (Drag < 0.01)
		{
			return Range / Dur;
		}
		const double AlongU = std::clamp(S.Along0 + ClampedU * (S.Along1 - S.Along0), 0.0, 1.0);
		const double OneMinusExp = 1.0 - std::exp(-Drag);
		const double ExpTerm = std::max(0.0, 1.0 - AlongU * OneMinusExp);
		const double Rate = (OneMinusExp > 1e-9) ? (Drag * ExpTerm / OneMinusExp) : 1.0;
		return Range * Rate / Dur;
	}
	return std::max(0.0, S.Speed0);
}

struct FUwhInterceptHit
{
	bool bHit = false;
	/** Normalized first-entry time u in [0, 1] along the step where the puck enters reach (radius & height). */
	double TimeU = 1.0;
	/** Horizontal separation (cm) at TimeU. */
	double DistXY = 1e9;
	/** Analytic puck horizontal speed (cm/s) at TimeU. */
	double SpeedAtHit = 0.0;
	/** Puck world position at TimeU. */
	FUwhVec3 PuckPos{};
	/** Blade world position at TimeU. */
	FUwhVec3 BladePos{};
	/** Clean take vs fast knockdown. */
	EUwhInterceptOutcome Outcome = EUwhInterceptOutcome::None;
};

/** First-entry swept interception between a moving puck segment P0->P1 and a moving blade segment
    B0->B1 over u in [0, 1]:
    1. Solves |D0 + u*V|^2 <= R^2 for the inside interval [u_enter, u_exit] in [0, 1] (u_enter = 0 if already inside).
    2. Tests height against RestZ + MaxHeightAboveFloorCm at u_enter and over [u_enter, u_exit] so a
       sinking flick that enters above MaxHeight and drops into reach inside the radius is caught at
       the exact moment it enters height reach.
    3. Evaluates the puck's analytic speed at u_hit from StepSpeed and classifies CleanTake vs Knockdown. */
inline FUwhInterceptHit UwhSweptBladeIntercept(
	const FUwhVec3& P0, const FUwhVec3& P1,
	const FUwhVec3& B0, const FUwhVec3& B1,
	double RestZ,
	const FUwhPuckStepSpeed& StepSpeed,
	double BladeFwdX, double BladeFwdY,
	const FUwhInterceptParams& Params)
{
	FUwhInterceptHit Out;

	const double MaxR = std::max(0.0, Params.HorizontalRadiusCm);
	const double R2 = MaxR * MaxR;
	const double D0x = P0.X - B0.X;
	const double D0y = P0.Y - B0.Y;
	const double Vx  = (P1.X - P0.X) - (B1.X - B0.X);
	const double Vy  = (P1.Y - P0.Y) - (B1.Y - B0.Y);

	const double A = Vx * Vx + Vy * Vy;
	const double HalfB = D0x * Vx + D0y * Vy;
	const double C = D0x * D0x + D0y * D0y - R2;

	double UEnter = 0.0;
	double UExit = 1.0;
	if (A <= 1e-12)
	{
		if (C > 0.0) { return Out; }
		UEnter = 0.0;
		UExit = 1.0;
	}
	else
	{
		const double Disc4 = HalfB * HalfB - A * C;
		if (Disc4 < 0.0) { return Out; }
		const double SqrtD = std::sqrt(Disc4);
		const double T0 = (-HalfB - SqrtD) / A;
		const double T1 = (-HalfB + SqrtD) / A;
		UEnter = std::max(0.0, T0);
		UExit = std::min(1.0, T1);
		if (UEnter > UExit) { return Out; }
	}

	// Height test at first horizontal entry and over the rest of [UEnter, UExit].
	const double MaxZ = RestZ + Params.MaxHeightAboveFloorCm;
	const double Dz = P1.Z - P0.Z;
	const double ZEnter = P0.Z + UEnter * Dz;
	const double ZExit = P0.Z + UExit * Dz;

	double UHit = UEnter;
	if (ZEnter <= MaxZ)
	{
		UHit = UEnter;
	}
	else if (ZExit <= MaxZ && Dz < -1e-9)
	{
		UHit = std::clamp((MaxZ - P0.Z) / Dz, UEnter, UExit);
	}
	else
	{
		return Out;
	}

	const double Rx = D0x + UHit * Vx;
	const double Ry = D0y + UHit * Vy;
	const double SpeedHit = UwhPuckSpeedAtU(StepSpeed, UHit);

	Out.bHit = true;
	Out.TimeU = UHit;
	Out.DistXY = std::sqrt(std::max(0.0, Rx * Rx + Ry * Ry));
	Out.SpeedAtHit = SpeedHit;
	Out.PuckPos = { P0.X + UHit * (P1.X - P0.X), P0.Y + UHit * (P1.Y - P0.Y), P0.Z + UHit * Dz };
	Out.BladePos = { B0.X + UHit * (B1.X - B0.X), B0.Y + UHit * (B1.Y - B0.Y), B0.Z + UHit * (B1.Z - B0.Z) };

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

	if (SpeedHit <= Params.CleanTakeSpeedCmPerSec
		|| (SpeedHit <= Params.FacingTakeSpeedCmPerSec && FacingDot >= Params.MinFacingDot))
	{
		Out.Outcome = EUwhInterceptOutcome::CleanTake;
	}
	else
	{
		Out.Outcome = EUwhInterceptOutcome::Knockdown;
	}
	return Out;
}

/** Convenience overload for constant-speed callers. */
inline FUwhInterceptHit UwhSweptBladeIntercept(
	const FUwhVec3& P0, const FUwhVec3& P1,
	const FUwhVec3& B0, const FUwhVec3& B1,
	double RestZ,
	double SpeedCmPerSec,
	double BladeFwdX, double BladeFwdY,
	const FUwhInterceptParams& Params)
{
	FUwhPuckStepSpeed S;
	S.Kind = EUwhPuckStepKind::Constant;
	S.Speed0 = SpeedCmPerSec;
	return UwhSweptBladeIntercept(P0, P1, B0, B1, RestZ, S, BladeFwdX, BladeFwdY, Params);
}

/** Deterministic 2D direction for a knocked-down puck: bounces away from or glances along the blade,
    never continuing straight on through the defending swimmer. */
inline void UwhComputeKnockdownDir2D(
	double InDirX, double InDirY,
	double BladeFwdX, double BladeFwdY,
	double BladeToPuckX, double BladeToPuckY,
	double& OutX, double& OutY)
{
	const double InLen = std::sqrt(InDirX * InDirX + InDirY * InDirY);
	const double Ix = (InLen > 1e-9) ? (InDirX / InLen) : 1.0;
	const double Iy = (InLen > 1e-9) ? (InDirY / InLen) : 0.0;

	const double BfLen = std::sqrt(BladeFwdX * BladeFwdX + BladeFwdY * BladeFwdY);
	const double Fx = (BfLen > 1e-9) ? (BladeFwdX / BfLen) : -Ix;
	const double Fy = (BfLen > 1e-9) ? (BladeFwdY / BfLen) : -Iy;

	const double Dot = Ix * Fx + Iy * Fy;
	double Rx = 0.0;
	double Ry = 0.0;
	if (Dot < -0.15)
	{
		// Incoming toward the front of the blade: reflect across blade forward normal so it bounces
		// away from or angled along the blade, never through the swimmer behind the stick.
		Rx = Ix - 2.0 * Dot * Fx;
		Ry = Iy - 2.0 * Dot * Fy;
	}
	else
	{
		// Glancing from side/behind: deflect laterally away from the blade center.
		double Px = -Iy;
		double Py = Ix;
		const double SideDot = BladeToPuckX * Px + BladeToPuckY * Py;
		if (SideDot < 0.0)
		{
			Px = -Px;
			Py = -Py;
		}
		else if (std::abs(SideDot) < 1e-6 && (Fx * Px + Fy * Py) < 0.0)
		{
			Px = -Px;
			Py = -Py;
		}
		Rx = 0.35 * Ix + 0.65 * Px;
		Ry = 0.35 * Iy + 0.65 * Py;
	}

	const double RLen = std::sqrt(Rx * Rx + Ry * Ry);
	if (RLen > 1e-9)
	{
		OutX = Rx / RLen;
		OutY = Ry / RLen;
	}
	else
	{
		OutX = Fx;
		OutY = Fy;
	}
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
