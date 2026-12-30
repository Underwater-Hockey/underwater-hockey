#pragma once

// Underwater Hockey - exact split-step wall rebounds and gameplay-capsule body deflections, as plain maths.
//
// No Unreal types on purpose (only <algorithm> / <cmath>), so tests/test_puck_rebound.py can compile
// and verify it without an engine. APuckActor uses this in TickSlide, TickFlight, and
// GetPredictedRestLocation so wall rebounds and body deflections are frame-rate independent (30, 60,
// 120 fps and jittered), handle corners cleanly, never leave the arena, and never trap a puck inside
// a swimmer's body.

#include <algorithm>
#include <cmath>

#include "UwhPuckIntercept.h"

struct FUwhArenaBox2D
{
	double MinX = 0.0;
	double MaxX = 5000.0;
	double MinY = 0.0;
	double MaxY = 2500.0;
};

struct FUwhWallReboundParams
{
	/** Fraction of normal (into-wall) speed kept after reflection (0.25..0.40). */
	double NormalRestitution = 0.32;
	/** Fraction of tangential (along-wall) speed kept after reflection (0.70..0.85). */
	double TangentRetention = 0.78;
	/** Below this post-reflection speed (cm/s), the puck stops against the wall. */
	double MinReboundSpeed = 35.0;
	/** Small inward nudge (cm) after reflection so the puck stays strictly inside the arena. */
	double PushInEpsilon = 0.05;
};

struct FUwhWallHit2D
{
	bool bHit = false;
	/** Normalized first-entry time u in [0, 1] along segment P0->P1 where the puck meets a wall. */
	double TimeU = 2.0;
	bool bHitX = false;
	bool bHitY = false;
	/** Inward wall normal components (+1 or -1 when that axis was hit, else 0). */
	double NormalX = 0.0;
	double NormalY = 0.0;
	double HitX = 0.0;
	double HitY = 0.0;
};

/** Exact first intersection of 2D segment (P0x,P0y)->(P1x,P1y) leaving [MinX,MaxX]x[MinY,MaxY].
    Handles simultaneous corner hits (both bHitX and bHitY true when |tx - ty| <= 1e-6). */
inline FUwhWallHit2D UwhFindFirstWallHit2D(
	double P0x, double P0y,
	double P1x, double P1y,
	const FUwhArenaBox2D& Box)
{
	FUwhWallHit2D Out;
	const double Dx = P1x - P0x;
	const double Dy = P1y - P0y;

	double Tx = 2.0;
	double Nx = 0.0;
	if (P1x < Box.MinX - 1e-9 && Dx < -1e-12)
	{
		Tx = std::clamp((Box.MinX - P0x) / Dx, 0.0, 1.0);
		Nx = 1.0;
	}
	else if (P1x > Box.MaxX + 1e-9 && Dx > 1e-12)
	{
		Tx = std::clamp((Box.MaxX - P0x) / Dx, 0.0, 1.0);
		Nx = -1.0;
	}

	double Ty = 2.0;
	double Ny = 0.0;
	if (P1y < Box.MinY - 1e-9 && Dy < -1e-12)
	{
		Ty = std::clamp((Box.MinY - P0y) / Dy, 0.0, 1.0);
		Ny = 1.0;
	}
	else if (P1y > Box.MaxY + 1e-9 && Dy > 1e-12)
	{
		Ty = std::clamp((Box.MaxY - P0y) / Dy, 0.0, 1.0);
		Ny = -1.0;
	}

	const double T = std::min(Tx, Ty);
	if (T > 1.0)
	{
		return Out;
	}

	Out.bHit = true;
	Out.TimeU = T;
	Out.bHitX = (Tx <= T + 1e-6);
	Out.bHitY = (Ty <= T + 1e-6);
	Out.NormalX = Out.bHitX ? Nx : 0.0;
	Out.NormalY = Out.bHitY ? Ny : 0.0;
	Out.HitX = std::clamp(P0x + T * Dx, Box.MinX, Box.MaxX);
	Out.HitY = std::clamp(P0y + T * Dy, Box.MinY, Box.MaxY);
	return Out;
}

/** Reflect velocity (Vx, Vy) off the wall normal(s) in Hit with NormalRestitution and TangentRetention.
    If both X and Y walls are hit simultaneously (corner), both components reflect with NormalRestitution. */
inline void UwhReflectWallVelocity2D(
	double Vx, double Vy,
	const FUwhWallHit2D& Hit,
	const FUwhWallReboundParams& Params,
	double& OutVx, double& OutVy)
{
	const double Rn = std::clamp(Params.NormalRestitution, 0.0, 1.0);
	const double Rt = std::clamp(Params.TangentRetention, 0.0, 1.0);
	OutVx = Vx;
	OutVy = Vy;
	if (Hit.bHitX && Hit.bHitY)
	{
		OutVx = -Vx * Rn;
		OutVy = -Vy * Rn;
	}
	else if (Hit.bHitX)
	{
		OutVx = -Vx * Rn;
		OutVy =  Vy * Rt;
	}
	else if (Hit.bHitY)
	{
		OutVx =  Vx * Rt;
		OutVy = -Vy * Rn;
	}
}

struct FUwhSlideReboundResult
{
	double EndX = 0.0;
	double EndY = 0.0;
	double DirX = 1.0;
	double DirY = 0.0;
	double EndSpeed = 0.0;
	int BounceCount = 0;
	bool bStoppedAtWall = false;
	double MaxHitSpeed = 0.0;
};

/** Exact split-step integration of a constant-deceleration sliding puck over Dt seconds with wall
    rebounds (up to 4 bounces per step, handling corners). Frame-rate independent across 30/60/120
    fps and jittered clocks. Also used with Dt = 1e6 for GetPredictedRestLocation(). */
inline FUwhSlideReboundResult UwhStepSlideWithWallRebounds(
	double PosX, double PosY,
	double DirX, double DirY,
	double Speed, double Decel, double Dt,
	const FUwhArenaBox2D& Box,
	const FUwhWallReboundParams& Params)
{
	FUwhSlideReboundResult Out;
	const double DLen = std::hypot(DirX, DirY);
	double Dx = (DLen > 1e-9) ? (DirX / DLen) : 1.0;
	double Dy = (DLen > 1e-9) ? (DirY / DLen) : 0.0;
	double X = std::clamp(PosX, Box.MinX, Box.MaxX);
	double Y = std::clamp(PosY, Box.MinY, Box.MaxY);
	double V = std::max(0.0, Speed);
	const double A = std::max(1.0, Decel);
	double RemDt = std::max(0.0, Dt);

	for (int Bounce = 0; Bounce < 6 && RemDt > 1e-9 && V > 1e-6; ++Bounce)
	{
		const double TimeToStop = V / A;
		const double Step = std::min(RemDt, TimeToStop);
		const double Travel = std::max(0.0, V * Step - 0.5 * A * Step * Step);
		const double Nx = X + Dx * Travel;
		const double Ny = Y + Dy * Travel;

		const FUwhWallHit2D Hit = UwhFindFirstWallHit2D(X, Y, Nx, Ny, Box);
		if (!Hit.bHit)
		{
			X = std::clamp(Nx, Box.MinX, Box.MaxX);
			Y = std::clamp(Ny, Box.MinY, Box.MaxY);
			V = std::max(0.0, V - A * Step);
			RemDt = 0.0;
			break;
		}

		// Exact analytic speed and elapsed time at the wall hit distance.
		const double HitDist = Hit.TimeU * Travel;
		const double VHit = std::sqrt(std::max(0.0, V * V - 2.0 * A * HitDist));
		const double HitDt = std::clamp((V - VHit) / A, 0.0, Step);

		X = Hit.HitX;
		Y = Hit.HitY;
		Out.MaxHitSpeed = std::max(Out.MaxHitSpeed, VHit);
		++Out.BounceCount;

		double Rvx = 0.0, Rvy = 0.0;
		UwhReflectWallVelocity2D(Dx * VHit, Dy * VHit, Hit, Params, Rvx, Rvy);
		const double NewV = std::hypot(Rvx, Rvy);

		if (NewV < Params.MinReboundSpeed)
		{
			V = 0.0;
			Out.bStoppedAtWall = true;
			RemDt = 0.0;
			break;
		}

		Dx = Rvx / NewV;
		Dy = Rvy / NewV;
		V = NewV;
		// Nudge strictly inside the arena along the inward normal(s).
		X = std::clamp(X + Hit.NormalX * Params.PushInEpsilon, Box.MinX, Box.MaxX);
		Y = std::clamp(Y + Hit.NormalY * Params.PushInEpsilon, Box.MinY, Box.MaxY);
		RemDt = std::max(0.0, RemDt - HitDt);
	}

	Out.EndX = std::clamp(X, Box.MinX, Box.MaxX);
	Out.EndY = std::clamp(Y, Box.MinY, Box.MaxY);
	Out.DirX = Dx;
	Out.DirY = Dy;
	Out.EndSpeed = V;
	return Out;
}

// ---------------------------------------------------------------------------
// Gameplay-capsule swimmer body deflections
// ---------------------------------------------------------------------------

struct FUwhBodyCapsule2D
{
	double Ax = 0.0, Ay = 0.0;
	double Bx = 0.0, By = 0.0;
	double Radius = 22.0;
};

struct FUwhBodyDeflectParams
{
	/** Capsule radius (cm) covering prone swimmer torso/thighs + puck radius. */
	double CapsuleRadiusCm = 22.0;
	/** Forward and backward half-lengths along swimmer gameplay forward axis (cm). */
	double FrontExtentCm = 35.0;
	double BackExtentCm = 55.0;
	/** Maximum puck height above floor rest Z (cm) that a prone bottom swimmer's body blocks. */
	double MaxHeightAboveFloorCm = 32.0;
	/** Strong speed loss on body contact (0.20..0.35). */
	double NormalRestitution = 0.25;
	double TangentRetention = 0.35;
	/** Below this post-deflection speed (cm/s), the puck stops just outside the body. */
	double MinDeflectSpeed = 20.0;
	/** Extra clearance (cm) outside the capsule so a puck never gets stuck inside or under a body. */
	double PushOutClearanceCm = 2.0;
};

struct FUwhBodyDeflectHit
{
	bool bHit = false;
	double TimeU = 2.0;
	double SpeedAtHit = 0.0;
	/** Puck position at hit, guaranteed outside the body capsule. */
	FUwhVec3 OutPos{};
	double OutDirX = 1.0;
	double OutDirY = 0.0;
	double OutSpeed = 0.0;
	bool bStopped = false;
};

/** Closest point on 2D segment A->B to point P, returning (Cx, Cy) and squared distance. */
inline double UwhClosestPtOnSegment2D(
	double Px, double Py,
	double Ax, double Ay, double Bx, double By,
	double& OutCx, double& OutCy)
{
	const double Abx = Bx - Ax;
	const double Aby = By - Ay;
	const double Ab2 = Abx * Abx + Aby * Aby;
	double T = 0.0;
	if (Ab2 > 1e-12)
	{
		T = std::clamp(((Px - Ax) * Abx + (Py - Ay) * Aby) / Ab2, 0.0, 1.0);
	}
	OutCx = Ax + T * Abx;
	OutCy = Ay + T * Aby;
	const double Dx = Px - OutCx;
	const double Dy = Py - OutCy;
	return Dx * Dx + Dy * Dy;
}

/** Exact interval [UEnter, UExit] in [0, 1] where moving point P0->P1 lies inside 2D circle (Cx,Cy,R). */
inline bool UwhSegmentCircleInterval2D(
	double P0x, double P0y, double Dx, double Dy,
	double Cx, double Cy, double R,
	double& OutEnter, double& OutExit)
{
	const double Ox = P0x - Cx;
	const double Oy = P0y - Cy;
	const double A = Dx * Dx + Dy * Dy;
	const double HalfB = Ox * Dx + Oy * Dy;
	const double C = Ox * Ox + Oy * Oy - R * R;
	if (A <= 1e-12)
	{
		if (C > 0.0) { return false; }
		OutEnter = 0.0;
		OutExit = 1.0;
		return true;
	}
	const double Disc4 = HalfB * HalfB - A * C;
	if (Disc4 < 0.0) { return false; }
	const double SqrtD = std::sqrt(Disc4);
	const double T0 = (-HalfB - SqrtD) / A;
	const double T1 = (-HalfB + SqrtD) / A;
	OutEnter = std::max(0.0, T0);
	OutExit = std::min(1.0, T1);
	return OutEnter <= OutExit;
}

/** Exact first-entry swept test of puck P0->P1 against a 2D gameplay body capsule (A->B, Radius).
    Tests height over the inside interval [UEnter, UExit] so sinking flicks dropping below body height
    are caught and high flicks above MaxHeightAboveFloorCm pass clean. Always outputs OutPos strictly
    outside the capsule so a puck can never become stuck inside or under a swimmer. */
inline FUwhBodyDeflectHit UwhSweptBodyDeflect(
	const FUwhVec3& P0, const FUwhVec3& P1,
	const FUwhBodyCapsule2D& Cap,
	double RestZ,
	const FUwhPuckStepSpeed& StepSpeed,
	const FUwhBodyDeflectParams& Params)
{
	FUwhBodyDeflectHit Out;

	const double Dx = P1.X - P0.X;
	const double Dy = P1.Y - P0.Y;
	const double R = std::max(1.0, Cap.Radius);

	// Union of intervals where P(u) is inside end-circle A, end-circle B, or the central strip.
	double UEnter = 2.0;
	double UExit = -1.0;

	double E0 = 0.0, E1 = 0.0;
	if (UwhSegmentCircleInterval2D(P0.X, P0.Y, Dx, Dy, Cap.Ax, Cap.Ay, R, E0, E1))
	{
		UEnter = std::min(UEnter, E0);
		UExit = std::max(UExit, E1);
	}
	if (UwhSegmentCircleInterval2D(P0.X, P0.Y, Dx, Dy, Cap.Bx, Cap.By, R, E0, E1))
	{
		UEnter = std::min(UEnter, E0);
		UExit = std::max(UExit, E1);
	}

	// Central oriented rectangle strip: 0 <= s(u) <= L and |n(u)| <= R.
	const double Abx = Cap.Bx - Cap.Ax;
	const double Aby = Cap.By - Cap.Ay;
	const double L = std::hypot(Abx, Aby);
	if (L > 1e-6)
	{
		const double Tx = Abx / L, Ty = Aby / L;
		const double Nx = -Ty, Ny = Tx;
		const double Ox = P0.X - Cap.Ax, Oy = P0.Y - Cap.Ay;
		const double S0 = Ox * Tx + Oy * Ty;
		const double Ds = Dx * Tx + Dy * Ty;
		const double N0 = Ox * Nx + Oy * Ny;
		const double Dn = Dx * Nx + Dy * Ny;

		double TMin = 0.0, TMax = 1.0;
		auto ClipSlab = [&](double V0, double Dv, double Lo, double Hi) -> bool
		{
			if (std::abs(Dv) < 1e-12)
			{
				return V0 >= Lo && V0 <= Hi;
			}
			double A0 = (Lo - V0) / Dv;
			double A1 = (Hi - V0) / Dv;
			if (A0 > A1) { std::swap(A0, A1); }
			TMin = std::max(TMin, A0);
			TMax = std::min(TMax, A1);
			return TMin <= TMax;
		};
		if (ClipSlab(S0, Ds, 0.0, L) && ClipSlab(N0, Dn, -R, R))
		{
			UEnter = std::min(UEnter, TMin);
			UExit = std::max(UExit, TMax);
		}
	}

	if (UEnter > UExit || UEnter > 1.0)
	{
		return Out;
	}

	// Height test at UEnter and over [UEnter, UExit].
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

	const double Hx = P0.X + UHit * Dx;
	const double Hy = P0.Y + UHit * Dy;
	const double Hz = P0.Z + UHit * Dz;
	double Cx = 0.0, Cy = 0.0;
	const double DistSq = UwhClosestPtOnSegment2D(Hx, Hy, Cap.Ax, Cap.Ay, Cap.Bx, Cap.By, Cx, Cy);

	// Outward normal from capsule axis to hit point.
	double NormX = Hx - Cx;
	double NormY = Hy - Cy;
	const double NLen = std::hypot(NormX, NormY);
	if (NLen > 1e-6)
	{
		NormX /= NLen;
		NormY /= NLen;
	}
	else
	{
		// Degenerate center hit: push opposite incoming puck motion.
		const double PLen = std::hypot(Dx, Dy);
		if (PLen > 1e-6) { NormX = -Dx / PLen; NormY = -Dy / PLen; }
		else { NormX = 1.0; NormY = 0.0; }
	}

	// Guaranteed outside position.
	const double OutDist = R + std::max(0.5, Params.PushOutClearanceCm);
	const double SafeX = (DistSq < OutDist * OutDist) ? (Cx + NormX * OutDist) : Hx;
	const double SafeY = (DistSq < OutDist * OutDist) ? (Cy + NormY * OutDist) : Hy;

	const double SpeedHit = UwhPuckSpeedAtU(StepSpeed, UHit);
	const double PLen = std::hypot(Dx, Dy);
	const double Ix = (PLen > 1e-9) ? (Dx / PLen) : -NormX;
	const double Iy = (PLen > 1e-9) ? (Dy / PLen) : -NormY;

	const double Vx = Ix * SpeedHit;
	const double Vy = Iy * SpeedHit;
	const double Vn = Vx * NormX + Vy * NormY;
	const double Vtx = Vx - Vn * NormX;
	const double Vty = Vy - Vn * NormY;

	// If moving into the body (Vn < 0), reflect normal component with strong loss; otherwise damp gently.
	const double OutVn = (Vn < 0.0) ? (-Vn * std::clamp(Params.NormalRestitution, 0.0, 1.0)) : (Vn * 0.35);
	const double Rt = std::clamp(Params.TangentRetention, 0.0, 1.0);
	const double OutVx = NormX * OutVn + Vtx * Rt;
	const double OutVy = NormY * OutVn + Vty * Rt;
	const double OutSpeed = std::hypot(OutVx, OutVy);

	Out.bHit = true;
	Out.TimeU = UHit;
	Out.SpeedAtHit = SpeedHit;
	Out.OutPos = { SafeX, SafeY, Hz };
	if (OutSpeed < Params.MinDeflectSpeed)
	{
		Out.OutDirX = NormX;
		Out.OutDirY = NormY;
		Out.OutSpeed = 0.0;
		Out.bStopped = true;
	}
	else
	{
		Out.OutDirX = OutVx / OutSpeed;
		Out.OutDirY = OutVy / OutSpeed;
		Out.OutSpeed = OutSpeed;
		Out.bStopped = false;
	}
	return Out;
}
