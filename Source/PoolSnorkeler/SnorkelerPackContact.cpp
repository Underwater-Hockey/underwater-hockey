#include "SnorkelerPackContact.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerMovementComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarSnorkelerPackOverlapLog(
	TEXT("snorkeler.PackOverlapLog"),
	0,
	TEXT("0 = off (zero cost in normal play), 1 = measure drawn-body capsule overlap across nearby swimmers."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerPackContactSeparation(
	TEXT("snorkeler.PackContactSeparation"),
	1,
	TEXT("1 = apply visual-only pack contact separation and upright-in-pack pose fix, 0 = off."),
	ECVF_Default);

static FAutoConsoleCommand CmdPackOverlapDump(
	TEXT("snorkeler.PackOverlapDump"),
	TEXT("Dump accumulated pack capsule overlap summary to the log."),
	FConsoleCommandDelegate::CreateStatic([]() { FSnorkelerPackContact::DumpMeasurement(TEXT("cmd")); }));

static FAutoConsoleCommand CmdPackOverlapReset(
	TEXT("snorkeler.PackOverlapReset"),
	TEXT("Reset accumulated pack capsule overlap counters."),
	FConsoleCommandDelegate::CreateStatic([]() { FSnorkelerPackContact::ResetMeasurement(); }));

bool FSnorkelerPackContact::IsOverlapLogEnabled()
{
	return CVarSnorkelerPackOverlapLog.GetValueOnGameThread() != 0;
}

bool FSnorkelerPackContact::IsSeparationEnabled()
{
	return CVarSnorkelerPackContactSeparation.GetValueOnGameThread() != 0;
}

const TCHAR* FSnorkelerPackContact::PartName(int32 Index)
{
	static const TCHAR* Names[] = {
		TEXT("Head"), TEXT("Chest"), TEXT("Pelvis"),
		TEXT("UpperArmL"), TEXT("LowerArmL"), TEXT("UpperArmR"), TEXT("LowerArmR"),
		TEXT("ThighL"), TEXT("ShinL"), TEXT("FinL"),
		TEXT("ThighR"), TEXT("ShinR"), TEXT("FinR"),
	};
	return (Index >= 0 && Index < UE_ARRAY_COUNT(Names)) ? Names[Index] : TEXT("?");
}

float FSnorkelerPackContact::ClosestPointsSegments(
	const FVector& A0, const FVector& A1,
	const FVector& B0, const FVector& B1,
	FVector& OutP, FVector& OutQ)
{
	const FVector D1 = A1 - A0;
	const FVector D2 = B1 - B0;
	const FVector R = A0 - B0;
	const double a = FVector::DotProduct(D1, D1);
	const double e = FVector::DotProduct(D2, D2);
	const double f = FVector::DotProduct(D2, R);

	double s = 0.0;
	double t = 0.0;
	if (a <= 1e-8 && e <= 1e-8)
	{
		OutP = A0;
		OutQ = B0;
		return static_cast<float>(FVector::DistSquared(OutP, OutQ));
	}
	if (a <= 1e-8)
	{
		s = 0.0;
		t = FMath::Clamp(f / e, 0.0, 1.0);
	}
	else
	{
		const double c = FVector::DotProduct(D1, R);
		if (e <= 1e-8)
		{
			t = 0.0;
			s = FMath::Clamp(-c / a, 0.0, 1.0);
		}
		else
		{
			const double b = FVector::DotProduct(D1, D2);
			const double Denom = a * e - b * b;
			if (Denom > 1e-8)
			{
				s = FMath::Clamp((b * f - c * e) / Denom, 0.0, 1.0);
			}
			else
			{
				s = 0.0;
			}
			t = (b * s + f) / e;
			if (t < 0.0)
			{
				t = 0.0;
				s = FMath::Clamp(-c / a, 0.0, 1.0);
			}
			else if (t > 1.0)
			{
				t = 1.0;
				s = FMath::Clamp((b - c) / a, 0.0, 1.0);
			}
		}
	}
	OutP = A0 + D1 * s;
	OutQ = B0 + D2 * t;
	return static_cast<float>(FVector::DistSquared(OutP, OutQ));
}

float FSnorkelerPackContact::CapsuleOverlap(
	const FSnkCapsule& A, const FSnkCapsule& B,
	FVector& OutPushDir, FVector& OutPointA, FVector& OutPointB)
{
	const float RadSum = A.Radius + B.Radius;
	const float DistSq = ClosestPointsSegments(A.A, A.B, B.A, B.B, OutPointA, OutPointB);
	if (DistSq >= RadSum * RadSum)
	{
		OutPushDir = FVector::ZeroVector;
		return 0.f;
	}
	const float Dist = FMath::Sqrt(FMath::Max(DistSq, 0.f));
	const float Depth = RadSum - Dist;
	if (Dist > 1e-4f)
	{
		OutPushDir = (OutPointA - OutPointB) / Dist;
	}
	else
	{
		const FVector MidDiff = 0.5 * (A.A + A.B) - 0.5 * (B.A + B.B);
		OutPushDir = MidDiff.IsNearlyZero(1e-3) ? FVector::UpVector : MidDiff.GetSafeNormal();
	}
	return Depth;
}

void FSnorkelerPackContact::BuildCapsules(
	const FTransform (&BoneBody)[NumBones],
	const FTransform& BodyWorld,
	const FVector& RealFinTipL,
	const FVector& RealFinTipR,
	FSnkBodyCapsules& OutCaps)
{
	auto Pos = [&](ESnkBodyBone B) -> FVector
	{
		return BodyWorld.TransformPosition(BoneBody[static_cast<int32>(B)].GetLocation());
	};

	const FVector Pelvis = Pos(ESnkBodyBone::Pelvis);
	const FVector Spine  = Pos(ESnkBodyBone::Spine);
	const FVector Chest  = Pos(ESnkBodyBone::Chest);
	const FVector Head   = Pos(ESnkBodyBone::Head);
	const FVector HeadUp = BodyWorld.TransformVectorNoScale(BoneBody[static_cast<int32>(ESnkBodyBone::Head)].GetUnitAxis(EAxis::Z));
	const FVector ShL    = Pos(ESnkBodyBone::ShoulderL);
	const FVector ElL    = Pos(ESnkBodyBone::ElbowL);
	const FVector HaL    = Pos(ESnkBodyBone::HandL);
	const FVector ShR    = Pos(ESnkBodyBone::ShoulderR);
	const FVector ElR    = Pos(ESnkBodyBone::ElbowR);
	const FVector HaR    = Pos(ESnkBodyBone::HandR);
	const FVector HipL   = Pos(ESnkBodyBone::HipL);
	const FVector KnL    = Pos(ESnkBodyBone::KneeL);
	const FVector AnL    = Pos(ESnkBodyBone::AnkleL);
	const FVector FinL   = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleL)].TransformPosition(RealFinTipL));
	const FVector HipR   = Pos(ESnkBodyBone::HipR);
	const FVector KnR    = Pos(ESnkBodyBone::KneeR);
	const FVector AnR    = Pos(ESnkBodyBone::AnkleR);
	const FVector FinR   = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)].TransformPosition(RealFinTipR));

	auto Set = [&](ESnkCapsulePart P, const FVector& A, const FVector& B, float R)
	{
		OutCaps.Caps[static_cast<int32>(P)] = { A, B, R };
	};

	Set(ESnkCapsulePart::Head,      Head - HeadUp * 4.0, Head + HeadUp * 6.0, 10.5f);
	Set(ESnkCapsulePart::Chest,     Spine, Chest, 14.5f);
	Set(ESnkCapsulePart::Pelvis,    Pelvis, Spine, 13.5f);
	Set(ESnkCapsulePart::UpperArmL, ShL, ElL, 5.5f);
	Set(ESnkCapsulePart::LowerArmL, ElL, HaL, 4.5f);
	Set(ESnkCapsulePart::UpperArmR, ShR, ElR, 5.5f);
	Set(ESnkCapsulePart::LowerArmR, ElR, HaR, 4.5f);
	Set(ESnkCapsulePart::ThighL,    HipL, KnL, 7.5f);
	Set(ESnkCapsulePart::ShinL,     KnL, AnL, 5.5f);
	Set(ESnkCapsulePart::FinL,      AnL, FinL, 4.0f);
	Set(ESnkCapsulePart::ThighR,    HipR, KnR, 7.5f);
	Set(ESnkCapsulePart::ShinR,     KnR, AnR, 5.5f);
	Set(ESnkCapsulePart::FinR,      AnR, FinR, 4.0f);

	OutCaps.BoundsCenter = Pelvis;
	double MaxDistSq = 0.0;
	for (int32 i = 0; i < FSnkBodyCapsules::NumCapsules; ++i)
	{
		const FSnkCapsule& C = OutCaps.Caps[i];
		MaxDistSq = FMath::Max(MaxDistSq, FMath::Max(FVector::DistSquared(Pelvis, C.A), FVector::DistSquared(Pelvis, C.B)));
	}
	OutCaps.BoundsRadius = static_cast<float>(FMath::Sqrt(MaxDistSq)) + 16.f;
	OutCaps.FrameNumber = GFrameCounter;
	OutCaps.bValid = true;
}

namespace
{
	struct FMeasuredSwimmer
	{
		TWeakObjectPtr<const ASnorkelerCharacter> Swimmer;
		FSnkBodyCapsules Caps;
	};

	struct FSepCache
	{
		TWeakObjectPtr<UWorld> World;
		TArray<FMeasuredSwimmer> Entries;
		uint64 LastPruneFrame = 0;
	};
	FSepCache GSepCache;

	struct FOverlapAccumulator
	{
		TWeakObjectPtr<UWorld> World;
		TArray<FMeasuredSwimmer> Swimmers;
		uint64 LastEvalFrame = 0;
		double LastWorldTime = -1.0;
		double PlaySeconds = 0.0;
		double TotalPairOverlapCmSec = 0.0;
		double TotalCapsuleOverlapCmSec = 0.0;
		double BucketTorsoTorso = 0.0;
		double BucketTorsoLeg = 0.0;
		double BucketLegLeg = 0.0;
		double BucketArm = 0.0;
		double PairsGt5CmSec = 0.0;
		int64 PairsGt5CmSamples = 0;
		int64 TotalFrames = 0;
		float WorstOverlapCm = 0.f;
		FString WorstParts;
		double WorstTimeSec = 0.0;
		double UprightNearBottomSec = 0.0;
		double UprightSurfacingSec = 0.0;
		double UprightInPackSec = 0.0;
		double UprightOtherSec = 0.0;
		int32 UprightLogCount = 0;
		float MaxJointStepDeg = 0.f;
		float MaxJointSpeedDegPerSec = 0.f;
		float MaxTorsoShiftStepCm = 0.f;
		float MaxTorsoShiftSpeedCmPerSec = 0.f;
		float MaxTorsoShiftUsedCm = 0.f;
		float MaxWristBendDeg = 0.f;
		float MaxElbowBendDeg = 0.f;
		float MinElbowBendDeg = 180.f;
		float MaxHipExtDeg = 0.f;
		float MaxHipAbdDeg = 0.f;
		float MaxHipFlexDeg = 0.f;
		float MaxHipAddDeg = 0.f;
		float MaxKneeDeg = 0.f;
		float MaxWorseBelowFloorCm = 0.f;
		FString MaxWorseBelowFloorPart;
		FString MaxJointStepName;
	};

	FOverlapAccumulator GOverlap;

	FQuat AxisAngleVecDegToQuat(const FVector& VecDeg)
	{
		const double Deg = VecDeg.Size();
		if (Deg < 1e-3) { return FQuat::Identity; }
		return FQuat(VecDeg / Deg, FMath::DegreesToRadians(Deg));
	}

	FVector QuatToAxisAngleVecDeg(const FQuat& QIn)
	{
		FQuat Q = QIn.GetNormalized();
		if (Q.W < 0.0) { Q = -Q; }
		FVector Axis = FVector::UpVector;
		float AngleRad = 0.f;
		Q.ToAxisAndAngle(Axis, AngleRad);
		if (AngleRad < 1e-4f) { return FVector::ZeroVector; }
		return Axis * static_cast<double>(FMath::RadiansToDegrees(AngleRad));
	}

	// Measure hip thigh swing in Pelvis local space (rest thigh = -Z; +X = forward flexion, -X = backward extension,
	// outward = -Y for left leg (Side==0), +Y for right leg (Side==1)).
	void MeasureHipSwingDeg(const FQuat& HipLocalQ, int32 Side, double& OutFlexDeg, double& OutAbdDeg)
	{
		const double OutSign = (Side == 0) ? -1.0 : 1.0;
		const FVector D = HipLocalQ.RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
		const double TotalAngleDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(-D.Z, -1.0, 1.0)));
		const double DOut = D.Y * OutSign;
		const double HorizLen = FMath::Sqrt(D.X * D.X + DOut * DOut);
		if (HorizLen > 1e-6)
		{
			OutFlexDeg = TotalAngleDeg * (D.X / HorizLen);
			OutAbdDeg  = TotalAngleDeg * (DOut / HorizLen);
		}
		else
		{
			OutFlexDeg = 0.0;
			OutAbdDeg  = 0.0;
		}
	}

	// Human directional hip cone counting existing kick/turn pose + added separation:
	// backward extension <= 25 deg, outward abduction <= 40 deg, forward flexion <= 95 deg, inward adduction <= 20 deg.
	// Never makes a pose worse than BaseHipLocalQ.
	FQuat ClampHipLocalRotation(const FQuat& BaseHipLocalQ, const FQuat& CandidateHipLocalQ, int32 Side, double* OutExcessDeg = nullptr)
	{
		double BaseFlex = 0.0, BaseAbd = 0.0;
		MeasureHipSwingDeg(BaseHipLocalQ, Side, BaseFlex, BaseAbd);

		const double LimFlex = FMath::Max(95.0,  BaseFlex);
		const double LimExt  = FMath::Max(25.0, -BaseFlex);
		const double LimAbd  = FMath::Max(40.0,  BaseAbd);
		const double LimAdd  = FMath::Max(20.0, -BaseAbd);

		const double BaseRx = (BaseFlex >= 0.0) ? LimFlex : LimExt;
		const double BaseRy = (BaseAbd  >= 0.0) ? LimAbd  : LimAdd;
		const double EllMax = FMath::Max(1.0, FMath::Sqrt(FMath::Square(BaseFlex / BaseRx) + FMath::Square(BaseAbd / BaseRy)));

		double CandFlex = 0.0, CandAbd = 0.0;
		MeasureHipSwingDeg(CandidateHipLocalQ, Side, CandFlex, CandAbd);

		const double CandRx = (CandFlex >= 0.0) ? LimFlex : LimExt;
		const double CandRy = (CandAbd  >= 0.0) ? LimAbd  : LimAdd;
		const double R = FMath::Sqrt(FMath::Square(CandFlex / CandRx) + FMath::Square(CandAbd / CandRy));
		if (R <= EllMax)
		{
			if (OutExcessDeg) { *OutExcessDeg = 0.0; }
			return CandidateHipLocalQ;
		}

		const double Scale = EllMax / R;
		const double ClampedFlex = CandFlex * Scale;
		const double ClampedAbd  = CandAbd  * Scale;
		if (OutExcessDeg)
		{
			*OutExcessDeg = FMath::Sqrt(FMath::Square(CandFlex - ClampedFlex) + FMath::Square(CandAbd - ClampedAbd));
		}

		const double OutSign = (Side == 0) ? -1.0 : 1.0;
		const double ClampedAngDeg = FMath::Sqrt(ClampedFlex * ClampedFlex + ClampedAbd * ClampedAbd);
		FVector DClamped(0.0, 0.0, -1.0);
		if (ClampedAngDeg > 1e-4)
		{
			const double Rad = FMath::DegreesToRadians(ClampedAngDeg);
			const double S = FMath::Sin(Rad);
			DClamped = FVector(
				(ClampedFlex / ClampedAngDeg) * S,
				OutSign * (ClampedAbd / ClampedAngDeg) * S,
				-FMath::Cos(Rad)).GetSafeNormal();
		}
		const FVector DCand = CandidateHipLocalQ.RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
		const FQuat FixSwing = FQuat::FindBetweenNormals(DCand, DClamped);
		return (FixSwing * CandidateHipLocalQ).GetNormalized();
	}

	// Positive angle = normal anatomical backward knee flexion (heel toward glute).
	float MeasureKneeFlexDeg(const FQuat& KneeLocalQ)
	{
		const FVector Shin = KneeLocalQ.RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
		return FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(-Shin.X), static_cast<float>(-Shin.Z)));
	}

	FVector ClampVecLen(const FVector& V, double MaxLen)
	{
		const double Len = V.Size();
		return (Len > MaxLen && Len > 1e-6) ? (V * (MaxLen / Len)) : V;
	}

	// Velocity- and acceleration-limited frame-rate-independent smoother (units/s and units/s^2).
	float SmoothScalarAccCapped(
		float Current, float& Vel, float Target, float Dt,
		float RateIn, float RateOut, float MaxSpeedPerSec, float MaxAccelPerSec,
		float& OutStep, float& OutSpeed)
	{
		const float SafeDt = FMath::Clamp(Dt, 1e-4f, 0.1f);
		const bool bIncreasing = FMath::Abs(Target) > FMath::Abs(Current);
		const float Rate = bIncreasing ? RateIn : RateOut;
		const float Err = Target - Current;
		const float DesiredVel = FMath::Clamp(Err * Rate, -MaxSpeedPerSec, MaxSpeedPerSec);
		const float MaxDv = MaxAccelPerSec * SafeDt;
		Vel = FMath::Clamp(Vel + FMath::Clamp(DesiredVel - Vel, -MaxDv, MaxDv), -MaxSpeedPerSec, MaxSpeedPerSec);
		float Step = Vel * SafeDt;
		if (Step * Err > 0.f && FMath::Abs(Step) > FMath::Abs(Err))
		{
			Step = Err;
			Vel = Step / SafeDt;
		}
		OutStep = FMath::Abs(Step);
		OutSpeed = FMath::Abs(Vel);
		return Current + Step;
	}

	FVector SmoothVecAccCapped(
		const FVector& Current, FVector& Vel, const FVector& Target, float Dt,
		float RateIn, float RateOut, double MaxSpeedPerSec, double MaxAccelPerSec,
		float& OutStep, float& OutSpeed)
	{
		const double SafeDt = FMath::Clamp(static_cast<double>(Dt), 1e-4, 0.1);
		const bool bIncreasing = Target.SizeSquared() > Current.SizeSquared();
		const double Rate = bIncreasing ? RateIn : RateOut;
		const FVector Err = Target - Current;
		const FVector DesiredVel = ClampVecLen(Err * Rate, MaxSpeedPerSec);
		const FVector Dv = ClampVecLen(DesiredVel - Vel, MaxAccelPerSec * SafeDt);
		Vel = ClampVecLen(Vel + Dv, MaxSpeedPerSec);
		FVector Step = Vel * SafeDt;
		const double ErrLen = Err.Size();
		const double StepLen = Step.Size();
		if (ErrLen > 1e-6 && StepLen > ErrLen && FVector::DotProduct(Step, Err) > 0.0)
		{
			Step = Err;
			Vel = Step / SafeDt;
		}
		OutStep = static_cast<float>(Step.Size());
		OutSpeed = static_cast<float>(Vel.Size());
		return Current + Step;
	}

	// Measure stick-arm wrist bend (forearm vs hand -Z axis) and elbow bend (0 = straight, 130 = flexed).
	void MeasureArmBends(
		const FTransform (&BoneBody)[FSnorkelerPackContact::NumBones],
		int32 ShIdx, int32 ElIdx, int32 HaIdx,
		float& OutWristDeg, float& OutElbowDeg)
	{
		const FVector P0 = BoneBody[ShIdx].GetLocation();
		const FVector P1 = BoneBody[ElIdx].GetLocation();
		const FVector P2 = BoneBody[HaIdx].GetLocation();
		const FVector Upper = (P1 - P0).GetSafeNormal();
		const FVector Lower = (P2 - P1).GetSafeNormal();
		const FVector HandAxis = BoneBody[HaIdx].GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
		OutElbowDeg = (!Upper.IsNearlyZero() && !Lower.IsNearlyZero())
			? static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Upper, Lower), -1.0, 1.0))))
			: 0.f;
		OutWristDeg = (!Lower.IsNearlyZero() && !HandAxis.IsNearlyZero())
			? static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Lower, HandAxis), -1.0, 1.0))))
			: 0.f;
	}

	// Extract signed twist angle (radians, [-pi, pi]) around local +Z from a relative quaternion.
	double ExtractZTwistRadians(const FQuat& Q)
	{
		const double LenSq = Q.Z * Q.Z + Q.W * Q.W;
		if (LenSq < 1e-12) { return 0.0; }
		const double InvLen = 1.0 / FMath::Sqrt(LenSq);
		double Z = Q.Z * InvLen;
		double W = Q.W * InvLen;
		if (W < 0.0) { Z = -Z; W = -W; }
		return 2.0 * FMath::Atan2(Z, W);
	}

	// Check whether a shoulder position P0 can reach TargetEnd within elbow bend [0, MaxElbowDeg]
	// and minimum achievable wrist bend <= MaxWristDeg, returning the optimal elbow pole direction.
	bool EvaluateStickArmFeasible(
		const FVector& P0,
		const FTransform& TargetEnd,
		double L1, double L2,
		float MaxWristDeg, float MaxElbowDeg,
		FVector& OutBestPole)
	{
		const FVector P2 = TargetEnd.GetLocation();
		const FVector ToTarget = P2 - P0;
		const double Dist = ToTarget.Size();
		const double MinDist = FMath::Abs(L1 - L2) + 0.5;
		const double MaxDist = L1 + L2 - 0.15;
		if (Dist < MinDist || Dist > MaxDist) { return false; }

		const double CosElbow = FMath::Clamp((Dist * Dist - L1 * L1 - L2 * L2) / (2.0 * L1 * L2), -1.0, 1.0);
		const float ElbowDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(CosElbow)));
		if (ElbowDeg > MaxElbowDeg + 0.05f) { return false; }

		const FVector Dir = ToTarget / Dist;
		const FVector HandAxis = TargetEnd.GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
		const double CosA = FMath::Clamp((L1 * L1 + Dist * Dist - L2 * L2) / (2.0 * L1 * Dist), -1.0, 1.0);
		const double SinA = FMath::Sqrt(FMath::Max(0.0, 1.0 - CosA * CosA));

		FVector HandPerp = HandAxis - Dir * FVector::DotProduct(HandAxis, Dir);
		if (HandPerp.SizeSquared() > 1e-8)
		{
			OutBestPole = (-HandPerp).GetSafeNormal();
		}
		else
		{
			OutBestPole = FVector::CrossProduct(Dir, FVector::UpVector);
			if (OutBestPole.SizeSquared() < 1e-6) { OutBestPole = FVector::RightVector; }
			OutBestPole.Normalize();
		}

		const FVector BestMid = P0 + Dir * (L1 * CosA) + OutBestPole * (L1 * SinA);
		const FVector BestLower = (P2 - BestMid).GetSafeNormal();
		const float MinWristDeg = static_cast<float>(FMath::RadiansToDegrees(
			FMath::Acos(FMath::Clamp(FVector::DotProduct(BestLower, HandAxis), -1.0, 1.0))));
		return MinWristDeg <= MaxWristDeg - 0.05f;
	}

	// Predict stick shoulder position in body space for a candidate torso (ShiftBody, UprightDeg, PitchDeg, YawDeg).
	FVector PredictStickShoulderBody(
		const FTransform (&BaseBody)[FSnorkelerPackContact::NumBones],
		ESnkBodyBone StickShB,
		const FVector& ShiftBody,
		float UprightDeg, float PitchDeg, float YawDeg)
	{
		const int32 PelvisIdx = static_cast<int32>(ESnkBodyBone::Pelvis);
		const int32 SpineIdx  = static_cast<int32>(ESnkBodyBone::Spine);
		const int32 ChestIdx  = static_cast<int32>(ESnkBodyBone::Chest);
		const int32 ShIdx     = static_cast<int32>(StickShB);

		const FVector PelvisLoc = BaseBody[PelvisIdx].GetLocation();
		const FQuat UprightQ(FVector::RightVector, FMath::DegreesToRadians(UprightDeg));
		const FQuat HalfTilt = FQuat(FVector::RightVector, FMath::DegreesToRadians(PitchDeg * 0.5f))
		                     * FQuat(FVector::ForwardVector, FMath::DegreesToRadians(-YawDeg * 0.5f));

		const FVector SpinePos = PelvisLoc + ShiftBody + UprightQ.RotateVector(BaseBody[SpineIdx].GetLocation() - PelvisLoc);
		const FQuat SpineRotDelta = HalfTilt * UprightQ;
		const FVector ChestPos = SpinePos + SpineRotDelta.RotateVector(BaseBody[ChestIdx].GetLocation() - BaseBody[SpineIdx].GetLocation());
		const FQuat ChestRotDelta = HalfTilt * SpineRotDelta;
		return ChestPos + ChestRotDelta.RotateVector(BaseBody[ShIdx].GetLocation() - BaseBody[ChestIdx].GetLocation());
	}

	// Constrain torso shift/tilt (and upright fix if needed) so the locked stick arm always stays
	// within human wrist bend (<= MaxWristDeg) and elbow bend (0..MaxElbowDeg).
	void ConstrainTorsoForStickArm(
		const FTransform (&BaseBody)[FSnorkelerPackContact::NumBones],
		ESnkBodyBone StickShB,
		const FTransform& StickHandTarget,
		double L1, double L2,
		float MaxWristDeg, float MaxElbowDeg,
		FVector& InOutShiftBody,
		float& InOutPitchDeg,
		float& InOutYawDeg,
		float& InOutUprightDeg)
	{
		FVector DummyPole;
		auto Test = [&](double ScaleShiftTilt, double ScaleUpright) -> bool
		{
			const FVector Sh = PredictStickShoulderBody(
				BaseBody, StickShB,
				InOutShiftBody * ScaleShiftTilt,
				InOutUprightDeg * static_cast<float>(ScaleUpright),
				InOutPitchDeg * static_cast<float>(ScaleShiftTilt),
				InOutYawDeg * static_cast<float>(ScaleShiftTilt));
			return EvaluateStickArmFeasible(Sh, StickHandTarget, L1, L2, MaxWristDeg, MaxElbowDeg, DummyPole);
		};

		if (Test(1.0, 1.0)) { return; }

		if (Test(0.0, 1.0))
		{
			double Lo = 0.0, Hi = 1.0;
			for (int32 Iter = 0; Iter < 8; ++Iter)
			{
				const double Mid = 0.5 * (Lo + Hi);
				if (Test(Mid, 1.0)) { Lo = Mid; } else { Hi = Mid; }
			}
			FVector BestShift = InOutShiftBody * Lo;
			float BestPitch = InOutPitchDeg * static_cast<float>(Lo);
			float BestYaw   = InOutYawDeg * static_cast<float>(Lo);
			const FVector WantDir = InOutShiftBody.GetSafeNormal();
			double BestProj = FVector::DotProduct(BestShift, WantDir);
			// Also test sliding along the feasible wrist-aligned axis (HandAxis) or perpendicular plane
			if (!WantDir.IsNearlyZero() && Lo < 0.75)
			{
				const FVector HandAxis = StickHandTarget.GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
				const FVector CandDirs[2] = {
					(-HandAxis * FMath::Sign(FVector::DotProduct(WantDir, -HandAxis))).GetSafeNormal(),
					(WantDir - HandAxis * FVector::DotProduct(WantDir, HandAxis)).GetSafeNormal()
				};
				const double Mag = InOutShiftBody.Size();
				for (const FVector& CD : CandDirs)
				{
					if (CD.IsNearlyZero() || FVector::DotProduct(CD, WantDir) <= 0.15) { continue; }
					double CLo = 0.0, CHi = 1.0;
					for (int32 Iter = 0; Iter < 7; ++Iter)
					{
						const double Mid = 0.5 * (CLo + CHi);
						const FVector Sh = PredictStickShoulderBody(BaseBody, StickShB, CD * (Mag * Mid), InOutUprightDeg, BestPitch, BestYaw);
						if (EvaluateStickArmFeasible(Sh, StickHandTarget, L1, L2, MaxWristDeg, MaxElbowDeg, DummyPole)) { CLo = Mid; } else { CHi = Mid; }
					}
					const FVector CandShift = CD * (Mag * CLo);
					const double Proj = FVector::DotProduct(CandShift, WantDir);
					if (Proj > BestProj + 0.5)
					{
						BestProj = Proj;
						BestShift = CandShift;
					}
				}
			}
			InOutShiftBody = BestShift;
			InOutPitchDeg  = BestPitch;
			InOutYawDeg    = BestYaw;
			return;
		}

		InOutShiftBody = FVector::ZeroVector;
		InOutPitchDeg  = 0.f;
		InOutYawDeg    = 0.f;
		if (FMath::Abs(InOutUprightDeg) > 0.05f && Test(0.0, 0.0))
		{
			double Lo = 0.0, Hi = 1.0;
			for (int32 Iter = 0; Iter < 8; ++Iter)
			{
				const double Mid = 0.5 * (Lo + Hi);
				if (Test(0.0, Mid)) { Lo = Mid; } else { Hi = Mid; }
			}
			InOutUprightDeg *= static_cast<float>(Lo);
		}
		else
		{
			InOutUprightDeg = 0.f;
		}
	}

	void SolveTwoBoneArmIK(
		int32 RootIdx, int32 MidIdx, int32 EndIdx,
		const FTransform& TargetEnd,
		double BaseWristTwistRad,
		double L1, double L2, float ElbowSwivelDeg,
		float MaxWristDeg,
		FTransform (&BoneLocal)[FSnorkelerPackContact::NumBones],
		FTransform (&BoneBody)[FSnorkelerPackContact::NumBones])
	{
		const FVector P0 = BoneBody[RootIdx].GetLocation();
		const FVector P2 = TargetEnd.GetLocation();
		const FVector ToTarget = P2 - P0;
		const double Dist = ToTarget.Size();
		if (Dist < 1e-3 || L1 < 1e-3 || L2 < 1e-3) { return; }

		const FVector Dir = ToTarget / Dist;
		const double ClampedDist = FMath::Clamp(Dist, FMath::Abs(L1 - L2) + 0.5, L1 + L2 - 0.1);
		const double CosA = FMath::Clamp((L1 * L1 + ClampedDist * ClampedDist - L2 * L2) / (2.0 * L1 * ClampedDist), -1.0, 1.0);
		const double SinA = FMath::Sqrt(FMath::Max(0.0, 1.0 - CosA * CosA));

		const FVector CurMid = BoneBody[MidIdx].GetLocation();
		FVector Pole = (CurMid - P0) - Dir * FVector::DotProduct(CurMid - P0, Dir);
		if (Pole.SizeSquared() < 1e-4)
		{
			Pole = FVector::CrossProduct(Dir, FVector::UpVector);
			if (Pole.SizeSquared() < 1e-4) { Pole = FVector::RightVector; }
		}
		Pole.Normalize();
		if (FMath::Abs(ElbowSwivelDeg) > 0.05f)
		{
			Pole = FQuat(Dir, FMath::DegreesToRadians(ElbowSwivelDeg)).RotateVector(Pole).GetSafeNormal();
		}

		// Clamp elbow pole toward the minimum-wrist-bend pole so wrist bend stays <= MaxWristDeg.
		const FVector HandAxis = TargetEnd.GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
		auto WristDegForPole = [&](const FVector& TestPole) -> float
		{
			const FVector M = P0 + Dir * (L1 * CosA) + TestPole * (L1 * SinA);
			const FVector Lower = (P2 - M).GetSafeNormal();
			return static_cast<float>(FMath::RadiansToDegrees(
				FMath::Acos(FMath::Clamp(FVector::DotProduct(Lower, HandAxis), -1.0, 1.0))));
		};
		if (WristDegForPole(Pole) > MaxWristDeg - 0.05f)
		{
			FVector BestPole = -(HandAxis - Dir * FVector::DotProduct(HandAxis, Dir));
			if (BestPole.SizeSquared() > 1e-8)
			{
				BestPole.Normalize();
				const double DotPB = FMath::Clamp(FVector::DotProduct(Pole, BestPole), -1.0, 1.0);
				const double Sign = (FVector::DotProduct(FVector::CrossProduct(Pole, BestPole), Dir) >= 0.0) ? 1.0 : -1.0;
				const double FullAng = FMath::Acos(DotPB) * Sign;
				double Lo = 0.0, Hi = 1.0;
				for (int32 Iter = 0; Iter < 8; ++Iter)
				{
					const double Mid = 0.5 * (Lo + Hi);
					const FVector TestP = FQuat(Dir, FullAng * Mid).RotateVector(Pole).GetSafeNormal();
					if (WristDegForPole(TestP) <= MaxWristDeg - 0.05f) { Hi = Mid; } else { Lo = Mid; }
				}
				Pole = FQuat(Dir, FullAng * Hi).RotateVector(Pole).GetSafeNormal();
			}
		}

		const FVector NewMid = P0 + Dir * (L1 * CosA) + Pole * (L1 * SinA);

		const FVector OldUpper = (BoneBody[MidIdx].GetLocation() - P0).GetSafeNormal();
		const FVector NewUpper = (NewMid - P0).GetSafeNormal();
		if (!OldUpper.IsNearlyZero() && !NewUpper.IsNearlyZero())
		{
			const FQuat DQ = FQuat::FindBetweenNormals(OldUpper, NewUpper);
			BoneBody[RootIdx].SetRotation((DQ * BoneBody[RootIdx].GetRotation()).GetNormalized());
			BoneLocal[RootIdx] = BoneBody[RootIdx] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(RootIdx)].Inverse();
		}

		BoneBody[MidIdx] = BoneLocal[MidIdx] * BoneBody[RootIdx];
		BoneBody[MidIdx].SetLocation(NewMid);
		const FVector OldLower = (BoneBody[EndIdx].GetLocation() - BoneBody[MidIdx].GetLocation()).GetSafeNormal();
		const FVector NewLower = (P2 - NewMid).GetSafeNormal();
		if (!OldLower.IsNearlyZero() && !NewLower.IsNearlyZero())
		{
			const FQuat DQ = FQuat::FindBetweenNormals(OldLower, NewLower);
			BoneBody[MidIdx].SetRotation((DQ * BoneBody[MidIdx].GetRotation()).GetNormalized());
			BoneLocal[MidIdx] = BoneBody[MidIdx] * BoneBody[RootIdx].Inverse();
		}

		// Spread any excess forearm twist (beyond the unmodified pose's natural pronation) across
		// upper arm (45%) and forearm (55%) around their local Z axes so the sleeve/wrist never pinches.
		const FQuat RelHandQ = BoneBody[MidIdx].GetRotation().Inverse() * TargetEnd.GetRotation();
		const double CurTwist = ExtractZTwistRadians(RelHandQ);
		const double ExtraTwist = FMath::UnwindRadians(CurTwist - BaseWristTwistRad);
		if (FMath::Abs(ExtraTwist) > 1e-3)
		{
			const FQuat UpperTwistQ(FVector(0.0, 0.0, 1.0), ExtraTwist * 0.45);
			BoneBody[RootIdx].SetRotation((BoneBody[RootIdx].GetRotation() * UpperTwistQ).GetNormalized());
			BoneLocal[RootIdx] = BoneBody[RootIdx] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(RootIdx)].Inverse();

			BoneBody[MidIdx] = BoneLocal[MidIdx] * BoneBody[RootIdx];
			BoneBody[MidIdx].SetLocation(NewMid);
			const FVector CurLower = BoneBody[MidIdx].GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
			if (!CurLower.IsNearlyZero() && !NewLower.IsNearlyZero())
			{
				const FQuat AlignQ = FQuat::FindBetweenNormals(CurLower, NewLower);
				BoneBody[MidIdx].SetRotation((AlignQ * BoneBody[MidIdx].GetRotation()).GetNormalized());
			}
			const FQuat RelAfter = BoneBody[MidIdx].GetRotation().Inverse() * TargetEnd.GetRotation();
			const double RemTwist = FMath::UnwindRadians(ExtractZTwistRadians(RelAfter) - BaseWristTwistRad);
			if (FMath::Abs(RemTwist) > 1e-4)
			{
				const FQuat ForearmTwistQ(FVector(0.0, 0.0, 1.0), RemTwist);
				BoneBody[MidIdx].SetRotation((BoneBody[MidIdx].GetRotation() * ForearmTwistQ).GetNormalized());
			}
			BoneLocal[MidIdx] = BoneBody[MidIdx] * BoneBody[RootIdx].Inverse();
		}

		BoneBody[EndIdx] = TargetEnd;
		BoneLocal[EndIdx] = BoneBody[EndIdx] * BoneBody[MidIdx].Inverse();
	}

	void RecomposeChainFrom(const int32* Children, int32 Count,
		const FTransform (&BoneLocal)[FSnorkelerPackContact::NumBones],
		FTransform (&BoneBody)[FSnorkelerPackContact::NumBones])
	{
		for (int32 k = 0; k < Count; ++k)
		{
			const int32 B = Children[k];
			BoneBody[B] = BoneLocal[B] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(B)];
		}
	}

	// Apply a given FSnkPackSepState onto base BoneLocal/BoneBody, locking StickHand to StickHandTarget
	// and constraining torso shift/tilt by the stick arm's wrist (<= MaxWristDeg) and elbow (<= MaxElbowDeg) limits.
	float ApplyStateToPose(
		bool bReferee,
		const FTransform& BodyWorld,
		ESnkBodyBone StickShB, ESnkBodyBone StickElB, ESnkBodyBone StickHaB,
		ESnkBodyBone FreeShB, ESnkBodyBone FreeElB, ESnkBodyBone FreeHaB,
		const FTransform& StickHandTarget,
		double BaseWristTwistRad,
		float MaxWristDeg, float MaxElbowDeg,
		double StickL1, double StickL2,
		const FSnkPackSepState& S,
		FTransform (&BoneLocal)[FSnorkelerPackContact::NumBones],
		FTransform (&BoneBody)[FSnorkelerPackContact::NumBones])
	{
		if (S.IsNearlyZero()) { return 0.f; }

		const int32 PelvisIdx = static_cast<int32>(ESnkBodyBone::Pelvis);
		const int32 SpineIdx  = static_cast<int32>(ESnkBodyBone::Spine);
		const int32 ChestIdx  = static_cast<int32>(ESnkBodyBone::Chest);

		FVector EffectiveShift = ClampVecLen(BodyWorld.InverseTransformVectorNoScale(S.TorsoShiftWorld), 25.0);
		float EffectivePitch   = S.TorsoPitchDeg;
		float EffectiveYaw     = S.TorsoYawDeg;
		float EffectiveUpright = S.UprightFixDeg;

		if (!bReferee)
		{
			ConstrainTorsoForStickArm(
				BoneBody, StickShB, StickHandTarget, StickL1, StickL2, MaxWristDeg, MaxElbowDeg,
				EffectiveShift, EffectivePitch, EffectiveYaw, EffectiveUpright);
		}

		const FQuat UprightQ(FVector::RightVector, FMath::DegreesToRadians(EffectiveUpright));

		// 1. Pelvis translation + UprightFix pitch
		if (!EffectiveShift.IsNearlyZero(0.05) || FMath::Abs(EffectiveUpright) > 0.05f)
		{
			BoneBody[PelvisIdx].SetLocation(BoneBody[PelvisIdx].GetLocation() + EffectiveShift);
			BoneBody[PelvisIdx].SetRotation((UprightQ * BoneBody[PelvisIdx].GetRotation()).GetNormalized());
			BoneLocal[PelvisIdx] = BoneBody[PelvisIdx];
			static const int32 AllChildren[] = {
				static_cast<int32>(ESnkBodyBone::Spine),
				static_cast<int32>(ESnkBodyBone::Chest),
				static_cast<int32>(ESnkBodyBone::Neck),
				static_cast<int32>(ESnkBodyBone::Head),
				static_cast<int32>(ESnkBodyBone::HipL),
				static_cast<int32>(ESnkBodyBone::KneeL),
				static_cast<int32>(ESnkBodyBone::AnkleL),
				static_cast<int32>(ESnkBodyBone::HipR),
				static_cast<int32>(ESnkBodyBone::KneeR),
				static_cast<int32>(ESnkBodyBone::AnkleR),
				static_cast<int32>(ESnkBodyBone::ShoulderL),
				static_cast<int32>(ESnkBodyBone::ElbowL),
				static_cast<int32>(ESnkBodyBone::HandL),
				static_cast<int32>(ESnkBodyBone::ShoulderR),
				static_cast<int32>(ESnkBodyBone::ElbowR),
				static_cast<int32>(ESnkBodyBone::HandR),
			};
			RecomposeChainFrom(AllChildren, UE_ARRAY_COUNT(AllChildren), BoneLocal, BoneBody);
		}

		// 2. Upper-torso pitch/yaw tilt split across Spine & Chest
		if (FMath::Abs(EffectivePitch) > 0.05f || FMath::Abs(EffectiveYaw) > 0.05f)
		{
			const FQuat HalfTilt = FQuat(FVector::RightVector, FMath::DegreesToRadians(EffectivePitch * 0.5f))
			                     * FQuat(FVector::ForwardVector, FMath::DegreesToRadians(-EffectiveYaw * 0.5f));
			BoneBody[SpineIdx].SetRotation((HalfTilt * BoneBody[SpineIdx].GetRotation()).GetNormalized());
			BoneLocal[SpineIdx] = BoneBody[SpineIdx] * BoneBody[PelvisIdx].Inverse();
			BoneBody[ChestIdx] = BoneLocal[ChestIdx] * BoneBody[SpineIdx];
			BoneBody[ChestIdx].SetRotation((HalfTilt * BoneBody[ChestIdx].GetRotation()).GetNormalized());
			BoneLocal[ChestIdx] = BoneBody[ChestIdx] * BoneBody[SpineIdx].Inverse();
			static const int32 UpperChildren[] = {
				static_cast<int32>(ESnkBodyBone::Neck),
				static_cast<int32>(ESnkBodyBone::Head),
				static_cast<int32>(ESnkBodyBone::ShoulderL),
				static_cast<int32>(ESnkBodyBone::ElbowL),
				static_cast<int32>(ESnkBodyBone::HandL),
				static_cast<int32>(ESnkBodyBone::ShoulderR),
				static_cast<int32>(ESnkBodyBone::ElbowR),
				static_cast<int32>(ESnkBodyBone::HandR),
			};
			RecomposeChainFrom(UpperChildren, UE_ARRAY_COUNT(UpperChildren), BoneLocal, BoneBody);
		}

		// 3. Stick arm: 2-bone IK locking StickHand 0.0 cm/deg with wrist bend <= MaxWristDeg and twist spread
		if (!bReferee)
		{
			SolveTwoBoneArmIK(
				static_cast<int32>(StickShB), static_cast<int32>(StickElB), static_cast<int32>(StickHaB),
				StickHandTarget, BaseWristTwistRad, StickL1, StickL2, S.StickElbowSwivelDeg, MaxWristDeg,
				BoneLocal, BoneBody);
		}

		// 4. Free arm separation
		if (!S.FreeArmRotVecDeg.IsNearlyZero(0.05) || FMath::Abs(S.FreeElbowDeg) > 0.05f)
		{
			const int32 ShIdx = static_cast<int32>(FreeShB);
			const int32 ElIdx = static_cast<int32>(FreeElB);
			const int32 HaIdx = static_cast<int32>(FreeHaB);
			const FQuat ShQ = AxisAngleVecDegToQuat(S.FreeArmRotVecDeg);
			BoneBody[ShIdx].SetRotation((ShQ * BoneBody[ShIdx].GetRotation()).GetNormalized());
			BoneLocal[ShIdx] = BoneBody[ShIdx] * BoneBody[ChestIdx].Inverse();
			BoneBody[ElIdx] = BoneLocal[ElIdx] * BoneBody[ShIdx];
			if (FMath::Abs(S.FreeElbowDeg) > 0.05f)
			{
				const FQuat ElQ(FVector::RightVector, FMath::DegreesToRadians(-S.FreeElbowDeg));
				BoneLocal[ElIdx].SetRotation((BoneLocal[ElIdx].GetRotation() * ElQ).GetNormalized());
				BoneBody[ElIdx] = BoneLocal[ElIdx] * BoneBody[ShIdx];
			}
			BoneBody[HaIdx] = BoneLocal[HaIdx] * BoneBody[ElIdx];
		}

		// 5. Leg & fin separation (L=0, R=1) with human directional hip cone + total knee cap
		for (int32 Side = 0; Side < 2; ++Side)
		{
			if (!S.LegHipRotVecDeg[Side].IsNearlyZero(0.05) || FMath::Abs(S.LegKneeDeg[Side]) > 0.05f || FMath::Abs(S.LegAnkleDeg[Side]) > 0.05f)
			{
				const int32 HipIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
				const int32 KneeIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
				const int32 AnkleIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);
				const FQuat BaseHipLocalQ = BoneLocal[HipIdx].GetRotation();
				const FQuat HipQ = AxisAngleVecDegToQuat(S.LegHipRotVecDeg[Side]);
				const FQuat CandHipBodyQ = (HipQ * BoneBody[HipIdx].GetRotation()).GetNormalized();
				const FQuat CandHipLocalQ = (BoneBody[PelvisIdx].GetRotation().Inverse() * CandHipBodyQ).GetNormalized();
				const FQuat ClampedHipLocalQ = ClampHipLocalRotation(BaseHipLocalQ, CandHipLocalQ, Side);
				BoneLocal[HipIdx].SetRotation(ClampedHipLocalQ);
				BoneBody[HipIdx] = BoneLocal[HipIdx] * BoneBody[PelvisIdx];

				const float BaseKneeDeg = MeasureKneeFlexDeg(BoneLocal[KneeIdx].GetRotation());
				const float MaxKneeTotal = FMath::Max(125.f, BaseKneeDeg);
				const float ClampedAddKnee = FMath::Clamp(S.LegKneeDeg[Side], 0.f, FMath::Max(0.f, MaxKneeTotal - BaseKneeDeg));
				if (ClampedAddKnee > 0.05f)
				{
					const FQuat KneeQ(FVector::RightVector, FMath::DegreesToRadians(ClampedAddKnee));
					BoneLocal[KneeIdx].SetRotation((BoneLocal[KneeIdx].GetRotation() * KneeQ).GetNormalized());
				}
				BoneBody[KneeIdx] = BoneLocal[KneeIdx] * BoneBody[HipIdx];
				BoneBody[AnkleIdx] = BoneLocal[AnkleIdx] * BoneBody[KneeIdx];
				if (FMath::Abs(S.LegAnkleDeg[Side]) > 0.05f)
				{
					const FQuat AnkleQ(FVector::RightVector, FMath::DegreesToRadians(S.LegAnkleDeg[Side]));
					BoneLocal[AnkleIdx].SetRotation((BoneLocal[AnkleIdx].GetRotation() * AnkleQ).GetNormalized());
					BoneBody[AnkleIdx] = BoneLocal[AnkleIdx] * BoneBody[KneeIdx];
				}
			}
		}
		return static_cast<float>(EffectiveShift.Size());
	}

	void EvaluateCompletedFrame(double Dt, double WorldTime)
	{
		for (int32 i = GOverlap.Swimmers.Num() - 1; i >= 0; --i)
		{
			const ASnorkelerCharacter* S = GOverlap.Swimmers[i].Swimmer.Get();
			if (!S || !GOverlap.Swimmers[i].Caps.bValid || (GFrameCounter - GOverlap.Swimmers[i].Caps.FrameNumber) > 4)
			{
				GOverlap.Swimmers.RemoveAtSwap(i);
			}
		}

		const int32 N = GOverlap.Swimmers.Num();
		if (N < 2 || Dt <= 0.0) { return; }

		GOverlap.PlaySeconds += Dt;
		GOverlap.TotalFrames += 1;

		for (int32 i = 0; i < N; ++i)
		{
			const FSnkBodyCapsules& CA = GOverlap.Swimmers[i].Caps;
			for (int32 j = i + 1; j < N; ++j)
			{
				const FSnkBodyCapsules& CB = GOverlap.Swimmers[j].Caps;
				const float MaxSpan = CA.BoundsRadius + CB.BoundsRadius;
				if (FVector::DistSquared(CA.BoundsCenter, CB.BoundsCenter) > MaxSpan * MaxSpan)
				{
					continue;
				}

				float PairMax = 0.f;
				float PairSum = 0.f;
				int32 BestA = -1, BestB = -1;
				FVector Push, PA, PB;
				for (int32 a = 0; a < FSnkBodyCapsules::NumCapsules; ++a)
				{
					for (int32 b = 0; b < FSnkBodyCapsules::NumCapsules; ++b)
					{
						const float Depth = FSnorkelerPackContact::CapsuleOverlap(CA.Caps[a], CB.Caps[b], Push, PA, PB);
						if (Depth > 0.f)
						{
							PairSum += Depth;
							const bool bATorso = (a <= 2), bBTorso = (b <= 2);
							const bool bAArm = (a >= 3 && a <= 6), bBArm = (b >= 3 && b <= 6);
							if (bATorso && bBTorso) { GOverlap.BucketTorsoTorso += Depth * Dt; }
							else if (bAArm || bBArm) { GOverlap.BucketArm += Depth * Dt; }
							else if (bATorso || bBTorso) { GOverlap.BucketTorsoLeg += Depth * Dt; }
							else { GOverlap.BucketLegLeg += Depth * Dt; }
							if (Depth > PairMax)
							{
								PairMax = Depth;
								BestA = a;
								BestB = b;
							}
						}
					}
				}

				if (PairMax > 0.f)
				{
					GOverlap.TotalPairOverlapCmSec += static_cast<double>(PairMax) * Dt;
					GOverlap.TotalCapsuleOverlapCmSec += static_cast<double>(PairSum) * Dt;
					if (PairMax > 5.f)
					{
						GOverlap.PairsGt5CmSamples += 1;
						GOverlap.PairsGt5CmSec += Dt;
					}
					if (PairMax > GOverlap.WorstOverlapCm)
					{
						GOverlap.WorstOverlapCm = PairMax;
						GOverlap.WorstParts = FString::Printf(TEXT("%s-%s"),
							FSnorkelerPackContact::PartName(BestA), FSnorkelerPackContact::PartName(BestB));
						GOverlap.WorstTimeSec = WorldTime;
					}
				}
			}
		}
	}
	double ProbePackWorldStaticFloorZ(const UWorld* World, const FVector& Pt, double BasinFloorZ)
	{
		if (!World || Pt.Z > BasinFloorZ + 115.0)
		{
			return BasinFloorZ;
		}
		FHitResult Hit;
		FCollisionQueryParams QP(SCENE_QUERY_STAT(PackWorldStaticFloor), false);
		const FVector Start(Pt.X, Pt.Y, BasinFloorZ + 48.0);
		const FVector End(Pt.X, Pt.Y, BasinFloorZ - 20.0);
		if (World->LineTraceSingleByObjectType(Hit, Start, End,
			FCollisionObjectQueryParams(ECC_WorldStatic), QP))
		{
			return FMath::Max(BasinFloorZ, static_cast<double>(Hit.ImpactPoint.Z));
		}
		return BasinFloorZ;
	}

	void ConstrainTorsoShiftForWorldStatic(
		const UWorld* World,
		const FBox& WaterBounds,
		bool bHasWater,
		const FTransform& BodyWorld,
		const FTransform* BaseBody,
		double BasinFloorZ,
		FVector& InOutShiftW)
	{
		if (!World || InOutShiftW.IsNearlyZero(0.1))
		{
			return;
		}
		struct FCheckPt { FVector BaseW; float Radius; };
		const FVector BasePelvisW = BodyWorld.TransformPosition(BaseBody[static_cast<int32>(ESnkBodyBone::Pelvis)].GetLocation());
		const FVector BaseChestW  = BodyWorld.TransformPosition(BaseBody[static_cast<int32>(ESnkBodyBone::Chest)].GetLocation());
		const FVector BaseShLW    = BodyWorld.TransformPosition(BaseBody[static_cast<int32>(ESnkBodyBone::ShoulderL)].GetLocation());
		const FVector BaseShRW    = BodyWorld.TransformPosition(BaseBody[static_cast<int32>(ESnkBodyBone::ShoulderR)].GetLocation());
		const FVector BaseHeadW   = BodyWorld.TransformPosition(BaseBody[static_cast<int32>(ESnkBodyBone::Head)].GetLocation());
		const FCheckPt Pts[5] = {
			{ BasePelvisW, 10.f },
			{ BaseChestW,  11.f },
			{ BaseShLW,     7.f },
			{ BaseShRW,     7.f },
			{ BaseHeadW,    9.f }
		};

		// 1. Pool walls (zero-cost WaterBounds clamp: never move closer to a wall than Base or margin)
		if (bHasWater)
		{
			for (const FCheckPt& P : Pts)
			{
				const double Margin = P.Radius + 4.0;
				const double MinX = FMath::Min(P.BaseW.X, WaterBounds.Min.X + Margin);
				const double MaxX = FMath::Max(P.BaseW.X, WaterBounds.Max.X - Margin);
				const double MinY = FMath::Min(P.BaseW.Y, WaterBounds.Min.Y + Margin);
				const double MaxY = FMath::Max(P.BaseW.Y, WaterBounds.Max.Y - Margin);
				if (P.BaseW.X + InOutShiftW.X < MinX) { InOutShiftW.X = MinX - P.BaseW.X; }
				if (P.BaseW.X + InOutShiftW.X > MaxX) { InOutShiftW.X = MaxX - P.BaseW.X; }
				if (P.BaseW.Y + InOutShiftW.Y < MinY) { InOutShiftW.Y = MinY - P.BaseW.Y; }
				if (P.BaseW.Y + InOutShiftW.Y > MaxY) { InOutShiftW.Y = MaxY - P.BaseW.Y; }
			}
		}

		if (InOutShiftW.IsNearlyZero(0.1))
		{
			return;
		}

		// 2. Sphere sweep against WorldStatic (kerb, goal trough, pool walls) for torso & shoulders
		const FCollisionObjectQueryParams StaticObj(ECC_WorldStatic);
		FCollisionQueryParams QP(SCENE_QUERY_STAT(PackTorsoSweep), false);
		for (int32 i = 0; i < 4; ++i)
		{
			const FVector Start = Pts[i].BaseW;
			const FVector End = Start + InOutShiftW;
			FHitResult Hit;
			if (World->SweepSingleByObjectType(Hit, Start, End, FQuat::Identity, StaticObj,
				FCollisionShape::MakeSphere(Pts[i].Radius), QP))
			{
				if (!Hit.bStartPenetrating)
				{
					const FVector N = FVector(Hit.ImpactNormal).GetSafeNormal();
					const double Into = FVector::DotProduct(InOutShiftW, N);
					if (Into < 0.0)
					{
						// Slide along obstacle wall and redirect part of blocked push upward over kerb
						FVector Slide = InOutShiftW - N * Into;
						if (Start.Z < BasinFloorZ + 75.0 && FMath::Abs(N.Z) < 0.5)
						{
							Slide.Z = FMath::Max(Slide.Z, (-Into) * 0.55);
						}
						InOutShiftW = ClampVecLen(Slide, 25.0);
					}
					else
					{
						InOutShiftW *= FMath::Max(0.f, Hit.Time - 0.05f);
					}
				}
				else if (InOutShiftW.Z < 0.0)
				{
					InOutShiftW.Z = 0.0;
				}
			}
		}

		// 3. Direct floor-height check for all 5 torso/shoulder/head points: never move further below WorldStatic than BaseBody
		if (InOutShiftW.IsNearlyZero(0.1))
		{
			return;
		}
		double CachedBaseClr[5];
		bool bHasBaseClr[5] = { false, false, false, false, false };
		auto GetBaseClr = [&](int32 Idx) -> double
		{
			if (!bHasBaseClr[Idx])
			{
				CachedBaseClr[Idx] = (Pts[Idx].BaseW.Z - Pts[Idx].Radius) - ProbePackWorldStaticFloorZ(World, Pts[Idx].BaseW, BasinFloorZ);
				bHasBaseClr[Idx] = true;
			}
			return CachedBaseClr[Idx];
		};
		auto WorstExcessBelow = [&](const FVector& Shift) -> double
		{
			double Worst = 0.0;
			for (int32 i = 0; i < 5; ++i)
			{
				const FCheckPt& P = Pts[i];
				const FVector AfterW = P.BaseW + Shift;
				if (AfterW.Z > BasinFloorZ + 115.0 && P.BaseW.Z > BasinFloorZ + 115.0)
				{
					continue;
				}
				const double BaseClr  = GetBaseClr(i);
				const double AfterClr = (AfterW.Z   - P.Radius) - ProbePackWorldStaticFloorZ(World, AfterW, BasinFloorZ);
				if (AfterClr < 0.0 && AfterClr < BaseClr)
				{
					Worst = FMath::Max(Worst, BaseClr - AfterClr);
				}
			}
			return Worst;
		};

		if (WorstExcessBelow(InOutShiftW) > 0.5)
		{
			const double SafeZ = FMath::Min(25.0, FMath::Max(InOutShiftW.Z, InOutShiftW.Size2D() * 0.65));
			FVector Best = FVector(0.0, 0.0, SafeZ);
			for (int32 Step = 3; Step >= 1; --Step)
			{
				const double S = static_cast<double>(Step) * 0.25;
				const FVector Cand(InOutShiftW.X * S, InOutShiftW.Y * S, SafeZ);
				if (WorstExcessBelow(Cand) <= 0.5)
				{
					Best = Cand;
					break;
				}
			}
			if (WorstExcessBelow(Best) > 0.5)
			{
				Best = FVector::ZeroVector;
			}
			InOutShiftW = Best;
		}
	}
}

void FSnorkelerPackContact::ApplyVisualSeparation(
	const ASnorkelerCharacter* Swimmer,
	bool bLeftStick,
	float CurrentTilt,
	float UnderwaterIdleTilt,
	float PoseDt,
	const FTransform (&UnrolledBody)[NumBones],
	FTransform (&BoneLocal)[NumBones],
	FTransform (&BoneBody)[NumBones],
	const FTransform& BodyWorld,
	const FVector& RealFinTipL,
	const FVector& RealFinTipR,
	FSnkPackSepState& State)
{
	if (!Swimmer || Swimmer->bSpectator || PoseDt <= 1e-5f) { return; }
	UWorld* W = Swimmer->GetWorld();
	if (!W) { return; }

	if (GSepCache.World.Get() != W)
	{
		GSepCache.Entries.Reset();
		GSepCache.World = W;
		GSepCache.LastPruneFrame = GFrameCounter;
	}
	else if (GFrameCounter - GSepCache.LastPruneFrame >= 16)
	{
		GSepCache.LastPruneFrame = GFrameCounter;
		for (int32 i = GSepCache.Entries.Num() - 1; i >= 0; --i)
		{
			if (!GSepCache.Entries[i].Swimmer.IsValid() || (GFrameCounter - GSepCache.Entries[i].Caps.FrameNumber) > 16)
			{
				GSepCache.Entries.RemoveAtSwap(i);
			}
		}
	}

	FSnkBodyCapsules* MySlot = nullptr;
	int32 MyIndex = INDEX_NONE;
	for (int32 i = 0; i < GSepCache.Entries.Num(); ++i)
	{
		if (GSepCache.Entries[i].Swimmer.Get() == Swimmer)
		{
			MyIndex = i;
			MySlot = &GSepCache.Entries[i].Caps;
			break;
		}
	}
	if (!MySlot)
	{
		MyIndex = GSepCache.Entries.AddDefaulted();
		GSepCache.Entries[MyIndex].Swimmer = Swimmer;
		MySlot = &GSepCache.Entries[MyIndex].Caps;
	}

	const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
	const double FloorZ = (MC && MC->bHasWater) ? MC->WaterBounds.Min.Z : -300.0;
	const double WaterZ = (MC && MC->bHasWater) ? MC->WaterBounds.Max.Z : -10.0;
	const double Clearance = Swimmer->GetActorLocation().Z - FloorZ;

	// Check whether another swimmer is close enough to form a pack (<= 160 cm).
	bool bInPack = false;
	const FVector MyActorLoc = Swimmer->GetActorLocation();
	for (int32 i = 0; i < GSepCache.Entries.Num(); ++i)
	{
		if (i == MyIndex || !GSepCache.Entries[i].Caps.bValid) { continue; }
		if (FVector::DistSquared(MyActorLoc, GSepCache.Entries[i].Caps.BoundsCenter) < 160.0 * 160.0)
		{
			bInPack = true;
			break;
		}
	}

	// ---- 1. Upright-in-pack visual pose correction ----
	float TargetUprightFixDeg = 0.f;
	if (Swimmer->GetSwimState() == ESwimState::Underwater && !Swimmer->bReferee)
	{
		const FVector Vel = Swimmer->GetVelocity();
		const float Speed = Vel.Size();
		float ProperTilt = UnderwaterIdleTilt;
		if (Speed > 40.f)
		{
			const FVector LocalVel = Swimmer->GetActorQuat().UnrotateVector(Vel);
			const float HorizSpeed = FMath::Max(static_cast<float>(LocalVel.Size2D()), 45.f);
			const float ProperPitch = FMath::RadiansToDegrees(FMath::Atan2(LocalVel.Z, HorizSpeed));
			// Inside a pack near the bottom, keep head-up ascent pitch flatter (<= 28 deg) until clearing the pack.
			const float MaxUpPitch = (bInPack && Clearance < 130.0) ? 28.f : 42.f;
			ProperTilt = 90.f - FMath::Clamp(ProperPitch, -42.f, MaxUpPitch);
		}
		if (Clearance < 135.0)
		{
			const float MinSin = FMath::Clamp(static_cast<float>((Clearance - 20.0) / 135.0), 0.f, 1.f);
			const float MinFeetDownTilt = 90.f - FMath::RadiansToDegrees(FMath::Asin(MinSin));
			ProperTilt = FMath::Max(ProperTilt, MinFeetDownTilt);
		}
		TargetUprightFixDeg = FMath::Clamp(ProperTilt - CurrentTilt, 0.f, 70.f);
	}

	// Fast proximity check using Pelvis world position before building full capsules
	const FVector ApproxPelvisW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::Pelvis)].GetLocation());
	int32 CloseNeighbours[12];
	int32 NumClose = 0;
	for (int32 i = 0; i < GSepCache.Entries.Num() && NumClose < UE_ARRAY_COUNT(CloseNeighbours); ++i)
	{
		if (i == MyIndex) { continue; }
		const FSnkBodyCapsules& Other = GSepCache.Entries[i].Caps;
		if (!Other.bValid || (GFrameCounter - Other.FrameNumber) > 16) { continue; }
		const float Span = 195.f + Other.BoundsRadius;
		if (FVector::DistSquared(ApproxPelvisW, Other.BoundsCenter) <= Span * Span)
		{
			CloseNeighbours[NumClose++] = i;
		}
	}

	if (NumClose == 0 && TargetUprightFixDeg < 0.1f && State.IsNearlyZero())
	{
		BuildCapsules(BoneBody, BodyWorld, RealFinTipL, RealFinTipR, *MySlot);
		MySlot->bLeftStick = bLeftStick;
		return;
	}

	const ESnkBodyBone StickShB = bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR;
	const ESnkBodyBone StickElB = bLeftStick ? ESnkBodyBone::ElbowL    : ESnkBodyBone::ElbowR;
	const ESnkBodyBone StickHaB = bLeftStick ? ESnkBodyBone::HandL     : ESnkBodyBone::HandR;
	const ESnkBodyBone FreeShB  = bLeftStick ? ESnkBodyBone::ShoulderR : ESnkBodyBone::ShoulderL;
	const ESnkBodyBone FreeElB  = bLeftStick ? ESnkBodyBone::ElbowR    : ESnkBodyBone::ElbowL;
	const ESnkBodyBone FreeHaB  = bLeftStick ? ESnkBodyBone::HandR     : ESnkBodyBone::HandL;
	const int32 FreeUpperCap = static_cast<int32>(bLeftStick ? ESnkCapsulePart::UpperArmR : ESnkCapsulePart::UpperArmL);
	const int32 FreeLowerCap = static_cast<int32>(bLeftStick ? ESnkCapsulePart::LowerArmR : ESnkCapsulePart::LowerArmL);

	const double StickL1 = FVector::Distance(
		UnrolledBody[static_cast<int32>(StickElB)].GetLocation(),
		UnrolledBody[static_cast<int32>(StickShB)].GetLocation());
	const double StickL2 = FVector::Distance(
		UnrolledBody[static_cast<int32>(StickHaB)].GetLocation(),
		UnrolledBody[static_cast<int32>(StickElB)].GetLocation());
	const double MaxStickReach = (StickL1 + StickL2) * 0.992;
	const FTransform StickHandTarget = UnrolledBody[static_cast<int32>(StickHaB)];

	// Save base (pre-separation) pose so we can evaluate residual overlap at CURRENT State, then apply updated State!
	FTransform BaseLocal[NumBones];
	FTransform BaseBody[NumBones];
	for (int32 b = 0; b < NumBones; ++b)
	{
		BaseLocal[b] = BoneLocal[b];
		BaseBody[b]  = BoneBody[b];
	}

	float BaseWristDeg = 0.f, BaseElbowDeg = 0.f;
	MeasureArmBends(BaseBody, static_cast<int32>(StickShB), static_cast<int32>(StickElB), static_cast<int32>(StickHaB),
		BaseWristDeg, BaseElbowDeg);
	const float MaxWristDeg = FMath::Max(45.f, BaseWristDeg);
	const float MaxElbowDeg = FMath::Max(130.f, BaseElbowDeg);
	const double BaseWristTwistRad = ExtractZTwistRadians(BaseLocal[static_cast<int32>(StickHaB)].GetRotation());

	// Apply CURRENT smoothed State to measure exact residual overlap
	ApplyStateToPose(Swimmer->bReferee, BodyWorld, StickShB, StickElB, StickHaB, FreeShB, FreeElB, FreeHaB,
		StickHandTarget, BaseWristTwistRad, MaxWristDeg, MaxElbowDeg, StickL1, StickL2, State, BoneLocal, BoneBody);

	FSnkBodyCapsules CurCaps;
	BuildCapsules(BoneBody, BodyWorld, RealFinTipL, RealFinTipR, CurCaps);

	// ---- 2. Measure residual overlap on the CURRENT separated pose ----
	FVector ResTorsoPushW = FVector::ZeroVector;
	FVector ResUpperPushW = FVector::ZeroVector;
	bool bTorsoNear = false;

	FVector ResFreePushW = FVector::ZeroVector;
	float ResFreeMaxDepth = 0.f;
	bool bFreeNear = false;
	float ResStickSwivel = 0.f;
	bool bStickNear = false;

	FVector ResLegPushW[2] = { FVector::ZeroVector, FVector::ZeroVector };
	float ResLegMaxDepth[2] = { 0.f, 0.f };
	float ResLegDistalDepth[2] = { 0.f, 0.f };
	float ResLegFinDepth[2] = { 0.f, 0.f };
	bool bLegNear[2] = { false, false };

	constexpr float ContactMargin = 10.5f;   // anticipatory margin: start smoothly gliding clear before contact
	constexpr float HoldMargin    = 15.0f;  // hold band: avoid chatter while passing

	for (int32 n = 0; n < NumClose; ++n)
	{
		const FSnkBodyCapsules& Other = GSepCache.Entries[CloseNeighbours[n]].Caps;
		const float TightSpan = CurCaps.BoundsRadius + Other.BoundsRadius + HoldMargin;
		if (FVector::DistSquared(CurCaps.BoundsCenter, Other.BoundsCenter) > TightSpan * TightSpan)
		{
			continue;
		}
		FVector Push, PA, PB;

		// 2a. Torso (Head=0, Chest=1, Pelvis=2) vs neighbour capsules: take WORST push per neighbour (no 9x overcounting!)
		FVector BestTorsoStep = FVector::ZeroVector;
		float BestTorsoMag = 0.f;
		FVector BestUpperStep = FVector::ZeroVector;
		float BestUpperMag = 0.f;
		const ASnorkelerCharacter* OtherSw = GSepCache.Entries[CloseNeighbours[n]].Swimmer.Get();
		for (int32 a = 0; a <= 2; ++a)
		{
			FSnkCapsule CA = CurCaps.Caps[a];
			CA.Radius += HoldMargin;
			for (int32 b = 0; b < FSnkBodyCapsules::NumCapsules; ++b)
			{
				const float HoldDepth = CapsuleOverlap(CA, Other.Caps[b], Push, PA, PB);
				if (HoldDepth <= 0.f) { continue; }
				bTorsoNear = true;
				const float Depth = HoldDepth - (HoldMargin - ContactMargin);
				if (Depth <= 0.f) { continue; }
				const bool bOtherStickArm = Other.bLeftStick ? (b == 3 || b == 4) : (b == 5 || b == 6);
				const bool bOtherThigh = (b == 7 || b == 10);
				const float Share = bOtherStickArm ? 0.95f : ((b <= 2) ? 0.80f : (bOtherThigh ? 0.62f : 0.38f));
				const bool bIWinLift = (PA.Z > PB.Z + 3.0) || (FMath::Abs(PA.Z - PB.Z) <= 3.0 && Swimmer > OtherSw);
				if (bIWinLift && (Clearance < 120.0 || Depth > 6.f) && Push.Z < 0.55)
				{
					Push.Z = 0.72;
					Push.Normalize();
				}
				const float Mag = Depth * Share;
				FVector Step = Push * Mag;
				if (Clearance < 95.0 && Step.Z < 0.0)
				{
					const double BlockedZ = -Step.Z;
					Step.Z = 0.0;
					FVector Horiz(Step.X, Step.Y, 0.0);
					if (Horiz.SizeSquared() < 1.0)
					{
						// Pure vertical push into floor: slide laterally perpendicular to swimmer forward
						const FVector RightW = Swimmer->GetActorRightVector();
						Horiz = FVector(RightW.X, RightW.Y, 0.0).GetSafeNormal() * (Swimmer > OtherSw ? 1.0 : -1.0);
					}
					else
					{
						Horiz.Normalize();
					}
					Step += Horiz * (BlockedZ * 0.85);
				}
				if (Mag > BestTorsoMag) { BestTorsoMag = Mag; BestTorsoStep = Step; }
				if (a <= 1 && Mag > BestUpperMag) { BestUpperMag = Mag; BestUpperStep = Step; }
			}
		}
		ResTorsoPushW += BestTorsoStep;
		ResUpperPushW += BestUpperStep;

		// 2b. Free arm vs all neighbour capsules (worst push per neighbour)
		FVector BestFreePush = FVector::ZeroVector;
		float BestFreeDepth = 0.f;
		for (int32 a : { FreeUpperCap, FreeLowerCap })
		{
			FSnkCapsule CA = CurCaps.Caps[a];
			CA.Radius += HoldMargin;
			for (int32 b = 0; b < FSnkBodyCapsules::NumCapsules; ++b)
			{
				const float HoldDepth = CapsuleOverlap(CA, Other.Caps[b], Push, PA, PB);
				if (HoldDepth <= 0.f) { continue; }
				bFreeNear = true;
				const float Depth = HoldDepth - (HoldMargin - ContactMargin);
				if (Depth > BestFreeDepth)
				{
					if (PA.Z < FloorZ + 50.0 && Push.Z < 0.25)
					{
						Push.Z = 0.65;
						Push.Normalize();
					}
					BestFreeDepth = Depth;
					BestFreePush = Push * Depth;
				}
			}
		}
		if (BestFreeDepth > 0.f)
		{
			ResFreePushW += BestFreePush;
			ResFreeMaxDepth = FMath::Max(ResFreeMaxDepth, BestFreeDepth);
		}

		// 2b2. Stick arm vs neighbour capsules -> compute safe elbow swivel (keeps hand 0.0 cm locked)
		{
			const int32 StickUpperCap = static_cast<int32>(bLeftStick ? ESnkCapsulePart::UpperArmL : ESnkCapsulePart::UpperArmR);
			const int32 StickLowerCap = static_cast<int32>(bLeftStick ? ESnkCapsulePart::LowerArmL : ESnkCapsulePart::LowerArmR);
			const FVector ShW = CurCaps.Caps[StickUpperCap].A;
			const FVector ElW = CurCaps.Caps[StickUpperCap].B;
			const FVector HaW = CurCaps.Caps[StickLowerCap].B;
			const FVector AxisW = (HaW - ShW).GetSafeNormal();
			const FVector CurPoleW = ((ElW - ShW) - AxisW * FVector::DotProduct(ElW - ShW, AxisW)).GetSafeNormal();
			const FVector SwivelTanW = FVector::CrossProduct(AxisW, CurPoleW).GetSafeNormal();
			for (int32 a : { StickUpperCap, StickLowerCap })
			{
				FSnkCapsule CA = CurCaps.Caps[a];
				CA.Radius += HoldMargin;
				for (int32 b = 0; b < FSnkBodyCapsules::NumCapsules; ++b)
				{
					const float HoldDepth = CapsuleOverlap(CA, Other.Caps[b], Push, PA, PB);
					if (HoldDepth <= 0.f) { continue; }
					bStickNear = true;
					const float Depth = HoldDepth - (HoldMargin - ContactMargin);
					if (Depth > 0.f)
					{
						if (!SwivelTanW.IsNearlyZero())
						{
							const double TanDot = FVector::DotProduct(Push, SwivelTanW);
							ResStickSwivel += static_cast<float>(FMath::Sign(TanDot == 0.0 ? 1.0 : TanDot)) * Depth * 3.0f;
						}
						// Also feed stick-arm push perpendicular to Shoulder->Hand into torso/upper-torso so the
						// shoulder glides around the neighbour while StickHand stays 0.0 cm locked!
						FVector PerpPush = Push - AxisW * FVector::DotProduct(Push, AxisW);
						if (PerpPush.SizeSquared() < 0.04)
						{
							PerpPush = FVector::UpVector - AxisW * AxisW.Z;
						}
						if (!PerpPush.IsNearlyZero())
						{
							PerpPush.Normalize();
							const float WArm = (a == StickUpperCap) ? 0.75f : 0.55f;
							bTorsoNear = true;
							ResTorsoPushW += PerpPush * (Depth * WArm);
							ResUpperPushW += PerpPush * (Depth * WArm * 1.1f);
						}
					}
				}
			}
		}

		// 2c. Legs & fins (L=0, R=1) vs all neighbour capsules (worst push per neighbour)
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const int32 BaseCap = (Side == 0) ? static_cast<int32>(ESnkCapsulePart::ThighL)
			                                  : static_cast<int32>(ESnkCapsulePart::ThighR);
			FVector BestPush = FVector::ZeroVector;
			float BestDepth = 0.f;
			for (int32 k = 0; k < 3; ++k)
			{
				FSnkCapsule CA = CurCaps.Caps[BaseCap + k];
				CA.Radius += HoldMargin;
				for (int32 b = 0; b < FSnkBodyCapsules::NumCapsules; ++b)
				{
					const float HoldDepth = CapsuleOverlap(CA, Other.Caps[b], Push, PA, PB);
					if (HoldDepth <= 0.f) { continue; }
					bLegNear[Side] = true;
					const float Depth = HoldDepth - (HoldMargin - ContactMargin);
					if (Depth > 0.f)
					{
						if (PA.Z < FloorZ + 70.0 && Push.Z < 0.35)
						{
							Push.Z = 0.70;
							Push.Normalize();
						}
						if (Depth > BestDepth)
						{
							BestDepth = Depth;
							BestPush = Push * Depth;
						}
						if (k >= 1) { ResLegDistalDepth[Side] = FMath::Max(ResLegDistalDepth[Side], Depth); }
						if (k == 2) { ResLegFinDepth[Side]    = FMath::Max(ResLegFinDepth[Side], Depth); }
					}
				}
			}
			if (BestDepth > 0.f)
			{
				ResLegPushW[Side] += BestPush;
				ResLegMaxDepth[Side] = FMath::Max(ResLegMaxDepth[Side], BestDepth);
			}
		}
	}

	// ---- 3. Incremental targets (hold when in margin band, push out on residual overlap, decay when clear) ----
	FVector TargetTorsoShiftWorld = bTorsoNear ? State.TorsoShiftWorld : FVector::ZeroVector;
	float TargetTorsoPitchDeg = bTorsoNear ? State.TorsoPitchDeg : 0.f;
	float TargetTorsoYawDeg   = bTorsoNear ? State.TorsoYawDeg   : 0.f;
	if (!ResTorsoPushW.IsNearlyZero(1e-3))
	{
		if (!Swimmer->bReferee)
		{
			const FVector ShW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(StickShB)].GetLocation());
			const FVector HandW = BodyWorld.TransformPosition(StickHandTarget.GetLocation());
			const FVector FromHandW = (ShW - HandW).GetSafeNormal();
			const double Outward = FVector::DotProduct(ResTorsoPushW, FromHandW);
			if (Outward > 0.0 && FVector::Distance(ShW, HandW) > MaxStickReach - 2.0)
			{
				FVector Tangent = ResTorsoPushW - FromHandW * Outward;
				FVector UpTan = (FVector::UpVector - FromHandW * FromHandW.Z).GetSafeNormal();
				if (Tangent.SizeSquared() < 1.0) { Tangent = UpTan * Outward; }
				else { Tangent += UpTan * (Outward * 0.70); }
				ResTorsoPushW = Tangent;
			}
		}
		TargetTorsoShiftWorld = ClampVecLen(State.TorsoShiftWorld + ResTorsoPushW, 25.0);
		const FVector BasePelvisW = BodyWorld.TransformPosition(BaseBody[static_cast<int32>(ESnkBodyBone::Pelvis)].GetLocation());
		if (BasePelvisW.Z + TargetTorsoShiftWorld.Z < FloorZ + 18.0)
		{
			TargetTorsoShiftWorld.Z = FMath::Max(0.0, (FloorZ + 18.0) - BasePelvisW.Z);
		}
		if (BasePelvisW.Z + TargetTorsoShiftWorld.Z > WaterZ - 14.0)
		{
			TargetTorsoShiftWorld.Z = FMath::Min(0.0, (WaterZ - 14.0) - BasePelvisW.Z);
		}
		TargetTorsoShiftWorld = ClampVecLen(TargetTorsoShiftWorld, 25.0);
	}
	if (!ResUpperPushW.IsNearlyZero(1e-3))
	{
		const FVector UpperB = BodyWorld.InverseTransformVectorNoScale(ResUpperPushW);
		TargetTorsoPitchDeg = FMath::Clamp(State.TorsoPitchDeg + static_cast<float>(UpperB.X) * 1.35f, -28.f, 28.f);
		TargetTorsoYawDeg   = FMath::Clamp(State.TorsoYawDeg   + static_cast<float>(UpperB.Y) * 1.35f, -28.f, 28.f);
	}
	if (!Swimmer->bReferee)
	{
		FVector TargetShiftB = BodyWorld.InverseTransformVectorNoScale(TargetTorsoShiftWorld);
		ConstrainTorsoForStickArm(
			BaseBody, StickShB, StickHandTarget, StickL1, StickL2, MaxWristDeg, MaxElbowDeg,
			TargetShiftB, TargetTorsoPitchDeg, TargetTorsoYawDeg, TargetUprightFixDeg);
		TargetTorsoShiftWorld = BodyWorld.TransformVectorNoScale(TargetShiftB);
	}
	ConstrainTorsoShiftForWorldStatic(W, MC ? MC->WaterBounds : FBox(ForceInit), MC && MC->bHasWater,
		BodyWorld, BaseBody, FloorZ, TargetTorsoShiftWorld);

	// Free arm exact 3D swing axis: Cross(CurArmDir, PushDir) moves arm straight along PushDir
	FVector TargetFreeRotVec = bFreeNear ? State.FreeArmRotVecDeg : FVector::ZeroVector;
	float TargetFreeElbow = bFreeNear ? State.FreeElbowDeg : 0.f;
	if (ResFreeMaxDepth > 0.f && !ResFreePushW.IsNearlyZero(1e-3))
	{
		const FVector ShLoc = BoneBody[static_cast<int32>(FreeShB)].GetLocation();
		const FVector HaLoc = BoneBody[static_cast<int32>(FreeHaB)].GetLocation();
		const FVector ArmDir = (HaLoc - ShLoc).GetSafeNormal();
		const FVector PushB = BodyWorld.InverseTransformVectorNoScale(ResFreePushW).GetSafeNormal();
		FVector Axis = FVector::CrossProduct(ArmDir, PushB);
		if (Axis.SizeSquared() < 0.06)
		{
			const FVector UpB = BodyWorld.InverseTransformVectorNoScale(FVector::UpVector);
			Axis = FVector::CrossProduct(ArmDir, UpB);
			if (Axis.SizeSquared() < 0.04) { Axis = FVector::RightVector; }
		}
		Axis.Normalize();
		const float DeltaDeg = FMath::Clamp(ResFreeMaxDepth * 4.5f, 0.f, 48.f);
		TargetFreeRotVec = ClampVecLen(State.FreeArmRotVecDeg + Axis * DeltaDeg, 88.0);
		TargetFreeElbow = FMath::Clamp(State.FreeElbowDeg + ResFreeMaxDepth * 3.8f, 0.f, 82.f);
	}

	// Legs & fins exact 3D swing axis: Cross(CurLegDir, PushDir) + knee flexion
	FVector TargetLegRotVec[2];
	float TargetLegKnee[2];
	float TargetLegAnkle[2];
	for (int32 Side = 0; Side < 2; ++Side)
	{
		TargetLegRotVec[Side] = bLegNear[Side] ? State.LegHipRotVecDeg[Side] : FVector::ZeroVector;
		TargetLegKnee[Side]   = bLegNear[Side] ? State.LegKneeDeg[Side]      : 0.f;
		TargetLegAnkle[Side]  = bLegNear[Side] ? State.LegAnkleDeg[Side]     : 0.f;
		if (ResLegMaxDepth[Side] > 0.f && !ResLegPushW[Side].IsNearlyZero(1e-3))
		{
			const int32 HipIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
			const int32 AnkleIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);
			const FVector HipLoc = BoneBody[HipIdx].GetLocation();
			const FVector TipLoc = BoneBody[AnkleIdx].TransformPosition(Side == 0 ? RealFinTipL : RealFinTipR);
			const FVector LegDir = (TipLoc - HipLoc).GetSafeNormal();
			const FVector PushB = BodyWorld.InverseTransformVectorNoScale(ResLegPushW[Side]).GetSafeNormal();
			FVector Axis = FVector::CrossProduct(LegDir, PushB);
			if (Axis.SizeSquared() < 0.06)
			{
				// Neighbour is directly behind/ahead of the leg: lift leg upward out of the pack
				const FVector UpB = BodyWorld.InverseTransformVectorNoScale(FVector::UpVector);
				Axis = FVector::CrossProduct(LegDir, UpB);
				if (Axis.SizeSquared() < 0.04) { Axis = FVector::RightVector; }
			}
			Axis.Normalize();
			const int32 PelvisIdx = static_cast<int32>(ESnkBodyBone::Pelvis);
			const int32 KneeIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL : ESnkBodyBone::KneeR);
			const float DeltaDeg  = FMath::Clamp(ResLegMaxDepth[Side] * 3.4f, 0.f, 38.f);
			const FVector CandRotVec = ClampVecLen(State.LegHipRotVecDeg[Side] + Axis * DeltaDeg, 95.0);

			const FQuat PelvisQ = BoneBody[PelvisIdx].GetRotation();
			const FQuat BaseHipBodyQ = (PelvisQ * BaseLocal[HipIdx].GetRotation()).GetNormalized();
			const FQuat CandHipBodyQ = (AxisAngleVecDegToQuat(CandRotVec) * BaseHipBodyQ).GetNormalized();
			const FQuat CandHipLocalQ = (PelvisQ.Inverse() * CandHipBodyQ).GetNormalized();
			double ExcessHipDeg = 0.0;
			const FQuat ClampedHipLocalQ = ClampHipLocalRotation(BaseLocal[HipIdx].GetRotation(), CandHipLocalQ, Side, &ExcessHipDeg);
			const FQuat FeasibleDeltaQ = (PelvisQ * ClampedHipLocalQ * BaseHipBodyQ.Inverse()).GetNormalized();
			TargetLegRotVec[Side] = QuatToAxisAngleVecDeg(FeasibleDeltaQ);

			if (ResLegDistalDepth[Side] > 0.f || ResLegMaxDepth[Side] > 2.f || ExcessHipDeg > 0.5)
			{
				const float BaseKneeDeg = MeasureKneeFlexDeg(BaseLocal[KneeIdx].GetRotation());
				const float MaxAddKnee = FMath::Max(0.f, FMath::Max(125.f, BaseKneeDeg) - BaseKneeDeg);
				const float KD = FMath::Max(ResLegDistalDepth[Side], ResLegMaxDepth[Side] * 0.85f);
				const float KneeBoost = static_cast<float>(ExcessHipDeg) * 1.25f;
				TargetLegKnee[Side] = FMath::Clamp(State.LegKneeDeg[Side] + KD * 5.2f + KneeBoost, 0.f, MaxAddKnee);
				if (ResLegFinDepth[Side] > 0.f)
				{
					TargetLegAnkle[Side] = FMath::Clamp(State.LegAnkleDeg[Side] + ResLegFinDepth[Side] * 3.4f, 0.f, 38.f);
				}
			}
		}
	}

	// ---- 4. Frame-rate-independent velocity + acceleration smoothing (<= 120 deg/s, <= 100 cm/s) ----
	float Step = 0.f, Speed = 0.f;
	auto TrackDeg = [&](const TCHAR* Name, float StepVal, float SpeedVal)
	{
		if (StepVal > GOverlap.MaxJointStepDeg)
		{
			GOverlap.MaxJointStepDeg = StepVal;
			GOverlap.MaxJointStepName = Name;
		}
		GOverlap.MaxJointSpeedDegPerSec = FMath::Max(GOverlap.MaxJointSpeedDegPerSec, SpeedVal);
	};

	float ShiftStep = 0.f, ShiftSpeed = 0.f;
	State.TorsoShiftWorld = SmoothVecAccCapped(State.TorsoShiftWorld, State.TorsoShiftVel, TargetTorsoShiftWorld,
		PoseDt, 18.f, 5.f, 100.0, 450.0, ShiftStep, ShiftSpeed);
	GOverlap.MaxTorsoShiftStepCm = FMath::Max(GOverlap.MaxTorsoShiftStepCm, ShiftStep);
	GOverlap.MaxTorsoShiftSpeedCmPerSec = FMath::Max(GOverlap.MaxTorsoShiftSpeedCmPerSec, ShiftSpeed);

	State.UprightFixDeg = SmoothScalarAccCapped(State.UprightFixDeg, State.UprightFixVel, TargetUprightFixDeg,
		PoseDt, 12.f, 4.5f, 95.f, 380.f, Step, Speed);
	TrackDeg(TEXT("UprightFix"), Step, Speed);
	State.TorsoPitchDeg = SmoothScalarAccCapped(State.TorsoPitchDeg, State.TorsoPitchVel, TargetTorsoPitchDeg,
		PoseDt, 12.f, 5.f, 95.f, 380.f, Step, Speed);
	TrackDeg(TEXT("TorsoPitch"), Step, Speed);
	State.TorsoYawDeg = SmoothScalarAccCapped(State.TorsoYawDeg, State.TorsoYawVel, TargetTorsoYawDeg,
		PoseDt, 12.f, 5.f, 95.f, 380.f, Step, Speed);
	TrackDeg(TEXT("TorsoYaw"), Step, Speed);

	State.FreeArmRotVecDeg = SmoothVecAccCapped(State.FreeArmRotVecDeg, State.FreeArmRotVel, TargetFreeRotVec,
		PoseDt, 18.f, 5.5f, 120.0, 520.0, Step, Speed);
	TrackDeg(TEXT("FreeShoulder"), Step, Speed);
	State.FreeElbowDeg = SmoothScalarAccCapped(State.FreeElbowDeg, State.FreeElbowVel, TargetFreeElbow,
		PoseDt, 18.f, 5.5f, 120.f, 520.f, Step, Speed);
	TrackDeg(TEXT("FreeElbow"), Step, Speed);
	const float TargetStickSwivel = bStickNear ? FMath::Clamp(State.StickElbowSwivelDeg + ResStickSwivel, -75.f, 75.f) : 0.f;
	State.StickElbowSwivelDeg = SmoothScalarAccCapped(State.StickElbowSwivelDeg, State.StickElbowSwivelVel, TargetStickSwivel,
		PoseDt, 12.f, 5.f, 100.f, 400.f, Step, Speed);
	TrackDeg(TEXT("StickElbowSwivel"), Step, Speed);

	for (int32 Side = 0; Side < 2; ++Side)
	{
		State.LegHipRotVecDeg[Side] = SmoothVecAccCapped(State.LegHipRotVecDeg[Side], State.LegHipRotVel[Side], TargetLegRotVec[Side],
			PoseDt, 18.f, 5.5f, 120.0, 520.0, Step, Speed);
		TrackDeg(Side == 0 ? TEXT("HipL") : TEXT("HipR"), Step, Speed);
		State.LegKneeDeg[Side] = SmoothScalarAccCapped(State.LegKneeDeg[Side], State.LegKneeVel[Side], TargetLegKnee[Side],
			PoseDt, 18.f, 5.5f, 120.f, 520.f, Step, Speed);
		TrackDeg(Side == 0 ? TEXT("KneeL") : TEXT("KneeR"), Step, Speed);
		State.LegAnkleDeg[Side] = SmoothScalarAccCapped(State.LegAnkleDeg[Side], State.LegAnkleVel[Side], TargetLegAnkle[Side],
			PoseDt, 14.f, 5.5f, 110.f, 440.f, Step, Speed);
		TrackDeg(Side == 0 ? TEXT("AnkleL") : TEXT("AnkleR"), Step, Speed);
	}

	// ---- 5. Re-apply updated State onto clean BaseLocal/BaseBody and update cache ----
	// Run WorldStatic guards on a local DrawState copy so persistent State and its smoothed *Vel members are never overwritten out-of-band.
	for (int32 b = 0; b < NumBones; ++b)
	{
		BoneLocal[b] = BaseLocal[b];
		BoneBody[b]  = BaseBody[b];
	}
	FSnkPackSepState DrawState = State;
	ConstrainTorsoShiftForWorldStatic(W, MC ? MC->WaterBounds : FBox(ForceInit), MC && MC->bHasWater,
		BodyWorld, BaseBody, FloorZ, DrawState.TorsoShiftWorld);

	float ShiftUsedCm = ApplyStateToPose(Swimmer->bReferee, BodyWorld, StickShB, StickElB, StickHaB, FreeShB, FreeElB, FreeHaB,
		StickHandTarget, BaseWristTwistRad, MaxWristDeg, MaxElbowDeg, StickL1, StickL2, DrawState, BoneLocal, BoneBody);

	// Cheap post-pose WorldStatic guard for torso tilt & limb offsets near bottom/kerbs/troughs (caches base floor probes per point)
	if (Clearance < 130.0 && !DrawState.IsNearlyZero(0.05f))
	{
		auto BoneW = [&](const FTransform* Arr, ESnkBodyBone B) -> FVector
		{
			return BodyWorld.TransformPosition(Arr[static_cast<int32>(B)].GetLocation());
		};
		auto FinW = [&](const FTransform* Arr, int32 Side) -> FVector
		{
			const ESnkBodyBone AnB = (Side == 0) ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR;
			const FVector& Tip = (Side == 0) ? RealFinTipL : RealFinTipR;
			return BodyWorld.TransformPosition(Arr[static_cast<int32>(AnB)].TransformPosition(Tip));
		};
		struct FCachedBasePt
		{
			FVector BaseW;
			float   Rad;
			double  BaseClr = 0.0;
			bool    bProbed = false;
		};
		FCachedBasePt BasePts[14] = {
			{ 0.5 * (BoneW(BaseBody, ESnkBodyBone::Pelvis) + BoneW(BaseBody, ESnkBodyBone::Chest)), 10.f },
			{ BoneW(BaseBody, ESnkBodyBone::Pelvis),    10.f },
			{ BoneW(BaseBody, ESnkBodyBone::Chest),     11.f },
			{ BoneW(BaseBody, ESnkBodyBone::ShoulderL),  7.f },
			{ BoneW(BaseBody, ESnkBodyBone::ShoulderR),  7.f },
			{ BoneW(BaseBody, ESnkBodyBone::Head),       9.f },
			{ BoneW(BaseBody, StickHaB),                 4.5f },
			{ BoneW(BaseBody, FreeHaB),                  4.5f },
			{ BoneW(BaseBody, ESnkBodyBone::KneeL),      6.f },
			{ BoneW(BaseBody, ESnkBodyBone::AnkleL),     5.f },
			{ FinW(BaseBody, 0),                         4.f },
			{ BoneW(BaseBody, ESnkBodyBone::KneeR),      6.f },
			{ BoneW(BaseBody, ESnkBodyBone::AnkleR),     5.f },
			{ FinW(BaseBody, 1),                         4.f }
		};
		auto PtWorseBelow = [&](int32 Idx, const FVector& PostW) -> double
		{
			FCachedBasePt& BP = BasePts[Idx];
			if ((PostW.Z > FloorZ + 115.0 && BP.BaseW.Z > FloorZ + 115.0) || FVector::DistSquared(BP.BaseW, PostW) < 0.04)
			{
				return 0.0;
			}
			if (!BP.bProbed)
			{
				BP.BaseClr = (BP.BaseW.Z - BP.Rad) - ProbePackWorldStaticFloorZ(W, BP.BaseW, FloorZ);
				BP.bProbed = true;
			}
			const double PostClr = (PostW.Z - BP.Rad) - ProbePackWorldStaticFloorZ(W, PostW, FloorZ);
			return (PostClr < 0.0 && PostClr < BP.BaseClr) ? (BP.BaseClr - PostClr) : 0.0;
		};

		for (int32 Iter = 0; Iter < 3; ++Iter)
		{
			bool bNeedsReapply = false;
			const double Scale = (Iter < 2) ? 0.45 : 0.0;

			const FVector PostBelly = 0.5 * (BoneW(BoneBody, ESnkBodyBone::Pelvis) + BoneW(BoneBody, ESnkBodyBone::Chest));
			double TorsoWorse = 0.0;
			TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(0, PostBelly));
			TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(1, BoneW(BoneBody, ESnkBodyBone::Pelvis)));
			TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(2, BoneW(BoneBody, ESnkBodyBone::Chest)));
			TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(3, BoneW(BoneBody, ESnkBodyBone::ShoulderL)));
			TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(4, BoneW(BoneBody, ESnkBodyBone::ShoulderR)));
			TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(5, BoneW(BoneBody, ESnkBodyBone::Head)));
			TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(6, BoneW(BoneBody, StickHaB)));
			if (TorsoWorse > 1.5)
			{
				DrawState.TorsoShiftWorld.X *= Scale;
				DrawState.TorsoShiftWorld.Y *= Scale;
				// Keep positive Z lifts (which move clear of kerbs/floor) unless zeroing completely on the final pass.
				if (DrawState.TorsoShiftWorld.Z < 0.0 || Scale == 0.0) { DrawState.TorsoShiftWorld.Z *= Scale; }
				DrawState.TorsoPitchDeg *= static_cast<float>(Scale);
				DrawState.TorsoYawDeg   *= static_cast<float>(Scale);
				DrawState.UprightFixDeg *= static_cast<float>(Scale);
				bNeedsReapply = true;
			}

			if (PtWorseBelow(7, BoneW(BoneBody, FreeHaB)) > 1.5)
			{
				DrawState.FreeArmRotVecDeg *= Scale;
				DrawState.FreeElbowDeg     *= static_cast<float>(Scale);
				if (Iter >= 1)
				{
					DrawState.TorsoShiftWorld.X *= Scale;
					DrawState.TorsoShiftWorld.Y *= Scale;
					DrawState.TorsoPitchDeg     *= static_cast<float>(Scale);
					DrawState.TorsoYawDeg       *= static_cast<float>(Scale);
					DrawState.UprightFixDeg     *= static_cast<float>(Scale);
				}
				bNeedsReapply = true;
			}

			for (int32 Side = 0; Side < 2; ++Side)
			{
				const ESnkBodyBone KnB = (Side == 0) ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR;
				const ESnkBodyBone AnB = (Side == 0) ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR;
				const int32 BaseIdx = (Side == 0) ? 8 : 11;
				double LegWorse = 0.0;
				LegWorse = FMath::Max(LegWorse, PtWorseBelow(BaseIdx + 0, BoneW(BoneBody, KnB)));
				LegWorse = FMath::Max(LegWorse, PtWorseBelow(BaseIdx + 1, BoneW(BoneBody, AnB)));
				LegWorse = FMath::Max(LegWorse, PtWorseBelow(BaseIdx + 2, FinW(BoneBody, Side)));
				if (LegWorse > 1.5)
				{
					DrawState.LegHipRotVecDeg[Side] *= Scale;
					DrawState.LegKneeDeg[Side]      *= static_cast<float>(Scale);
					DrawState.LegAnkleDeg[Side]     *= static_cast<float>(Scale);
					if (Iter >= 1)
					{
						DrawState.TorsoShiftWorld.X *= Scale;
						DrawState.TorsoShiftWorld.Y *= Scale;
						if (Scale == 0.0) { DrawState.TorsoShiftWorld.Z = 0.0; }
						DrawState.TorsoPitchDeg     *= static_cast<float>(Scale);
						DrawState.TorsoYawDeg       *= static_cast<float>(Scale);
						DrawState.UprightFixDeg     *= static_cast<float>(Scale);
					}
					bNeedsReapply = true;
				}
			}

			if (!bNeedsReapply) { break; }
			for (int32 b = 0; b < NumBones; ++b)
			{
				BoneLocal[b] = BaseLocal[b];
				BoneBody[b]  = BaseBody[b];
			}
			ShiftUsedCm = ApplyStateToPose(Swimmer->bReferee, BodyWorld, StickShB, StickElB, StickHaB, FreeShB, FreeElB, FreeHaB,
				StickHandTarget, BaseWristTwistRad, MaxWristDeg, MaxElbowDeg, StickL1, StickL2, DrawState, BoneLocal, BoneBody);
		}
	}

	// Feed guarded values back into persistent State and zero velocities on any clamped channel so
	// State never accumulates unapplied shift against a kerb and release eases smoothly at capped speed.
	auto SyncVec = [](FVector& St, FVector& Vel, const FVector& Dr)
	{
		if (FVector::DistSquared(St, Dr) > 1e-4) { St = Dr; Vel = FVector::ZeroVector; }
	};
	auto SyncFlt = [](float& St, float& Vel, float Dr)
	{
		if (FMath::Abs(St - Dr) > 1e-3f) { St = Dr; Vel = 0.f; }
	};
	SyncVec(State.TorsoShiftWorld, State.TorsoShiftVel, DrawState.TorsoShiftWorld);
	SyncFlt(State.TorsoPitchDeg,   State.TorsoPitchVel, DrawState.TorsoPitchDeg);
	SyncFlt(State.TorsoYawDeg,     State.TorsoYawVel,   DrawState.TorsoYawDeg);
	SyncFlt(State.UprightFixDeg,   State.UprightFixVel, DrawState.UprightFixDeg);
	SyncVec(State.FreeArmRotVecDeg, State.FreeArmRotVel, DrawState.FreeArmRotVecDeg);
	SyncFlt(State.FreeElbowDeg,    State.FreeElbowVel,  DrawState.FreeElbowDeg);
	for (int32 Side = 0; Side < 2; ++Side)
	{
		SyncVec(State.LegHipRotVecDeg[Side], State.LegHipRotVel[Side], DrawState.LegHipRotVecDeg[Side]);
		SyncFlt(State.LegKneeDeg[Side],      State.LegKneeVel[Side],   DrawState.LegKneeDeg[Side]);
		SyncFlt(State.LegAnkleDeg[Side],     State.LegAnkleVel[Side],  DrawState.LegAnkleDeg[Side]);
	}

	// Same-frame pre-layer vs post-layer WorldStatic penetration check (only when PackOverlapLog != 0)
	if (CVarSnorkelerPackOverlapLog.GetValueOnGameThread() != 0 && Clearance < 130.0)
	{
		auto TrackWorse = [&](const FVector& BaseW, const FVector& PostW, float Rad, const TCHAR* Name)
		{
			if (PostW.Z > FloorZ + 115.0 && BaseW.Z > FloorZ + 115.0) { return; }
			const double BaseClr = (BaseW.Z - Rad) - ProbePackWorldStaticFloorZ(W, BaseW, FloorZ);
			const double PostClr = (PostW.Z - Rad) - ProbePackWorldStaticFloorZ(W, PostW, FloorZ);
			if (PostClr < 0.0 && PostClr < BaseClr)
			{
				const float Worse = static_cast<float>(BaseClr - PostClr);
				if (Worse > GOverlap.MaxWorseBelowFloorCm)
				{
					GOverlap.MaxWorseBelowFloorCm = Worse;
					GOverlap.MaxWorseBelowFloorPart = Name;
				}
			}
		};
		auto BW = [&](const FTransform* Arr, ESnkBodyBone B) { return BodyWorld.TransformPosition(Arr[static_cast<int32>(B)].GetLocation()); };
		auto FW = [&](const FTransform* Arr, int32 Side) {
			const ESnkBodyBone AnB = (Side == 0) ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR;
			return BodyWorld.TransformPosition(Arr[static_cast<int32>(AnB)].TransformPosition(Side == 0 ? RealFinTipL : RealFinTipR));
		};
		TrackWorse(0.5 * (BW(BaseBody, ESnkBodyBone::Pelvis) + BW(BaseBody, ESnkBodyBone::Chest)),
		           0.5 * (BW(BoneBody, ESnkBodyBone::Pelvis) + BW(BoneBody, ESnkBodyBone::Chest)), 10.f, TEXT("Belly"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::Pelvis),    BW(BoneBody, ESnkBodyBone::Pelvis),    10.f, TEXT("Pelvis"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::Chest),     BW(BoneBody, ESnkBodyBone::Chest),     11.f, TEXT("Chest"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::ShoulderL), BW(BoneBody, ESnkBodyBone::ShoulderL),  7.f, TEXT("ShoulderL"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::ShoulderR), BW(BoneBody, ESnkBodyBone::ShoulderR),  7.f, TEXT("ShoulderR"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::Head),      BW(BoneBody, ESnkBodyBone::Head),       9.f, TEXT("Mask"));
		TrackWorse(BW(BaseBody, FreeHaB),                 BW(BoneBody, FreeHaB),                  4.5f, TEXT("FreeHand"));
		TrackWorse(BW(BaseBody, StickHaB),                BW(BoneBody, StickHaB),                 4.5f, TEXT("StickHand"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::KneeL),     BW(BoneBody, ESnkBodyBone::KneeL),      6.f, TEXT("KneeL"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::KneeR),     BW(BoneBody, ESnkBodyBone::KneeR),      6.f, TEXT("KneeR"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::AnkleL),    BW(BoneBody, ESnkBodyBone::AnkleL),     5.f, TEXT("AnkleL"));
		TrackWorse(BW(BaseBody, ESnkBodyBone::AnkleR),    BW(BoneBody, ESnkBodyBone::AnkleR),     5.f, TEXT("AnkleR"));
		TrackWorse(FW(BaseBody, 0),                       FW(BoneBody, 0),                        4.f, TEXT("FinL"));
		TrackWorse(FW(BaseBody, 1),                       FW(BoneBody, 1),                        4.f, TEXT("FinR"));
	}

	GOverlap.MaxTorsoShiftUsedCm = FMath::Max(GOverlap.MaxTorsoShiftUsedCm, ShiftUsedCm);

	BuildCapsules(BoneBody, BodyWorld, RealFinTipL, RealFinTipR, *MySlot);
	MySlot->bLeftStick = bLeftStick;
}

void FSnorkelerPackContact::ResetMeasurement()
{
	GOverlap = FOverlapAccumulator();
}

void FSnorkelerPackContact::DumpMeasurement(const TCHAR* Reason)
{
	const double Sec = FMath::Max(GOverlap.PlaySeconds, 1e-6);
	UE_LOG(LogTemp, Display,
		TEXT("[PackOverlapSummary] reason=%s play_s=%.2f frames=%lld total_pair_cm_per_s=%.3f total_cap_cm_per_s=%.3f pairs_gt5cm_samples=%lld pairs_gt5cm_sec=%.3f pairs_gt5cm_per_s=%.3f worst_cm=%.2f worst_parts=%s worst_t=%.2f upright_bottom_s=%.2f upright(surf=%.2f pack=%.2f other=%.2f) max_joint_step_deg=%.2f max_joint=%s max_joint_speed_deg_s=%.1f max_shift_step_cm=%.2f max_shift_speed_cm_s=%.1f max_shift_used_cm=%.2f max_wrist_deg=%.2f max_elbow_deg=%.2f min_elbow_deg=%.2f hip_max_deg(ext=%.2f abd=%.2f flex=%.2f add=%.2f) max_knee_deg=%.2f max_worse_below_floor_cm=%.2f(%s) buckets(tt=%.2f tl=%.2f ll=%.2f arm=%.2f)"),
		Reason ? Reason : TEXT("dump"),
		GOverlap.PlaySeconds,
		GOverlap.TotalFrames,
		GOverlap.TotalPairOverlapCmSec / Sec,
		GOverlap.TotalCapsuleOverlapCmSec / Sec,
		GOverlap.PairsGt5CmSamples,
		GOverlap.PairsGt5CmSec,
		GOverlap.PairsGt5CmSec / Sec,
		GOverlap.WorstOverlapCm,
		*GOverlap.WorstParts,
		GOverlap.WorstTimeSec,
		GOverlap.UprightNearBottomSec,
		GOverlap.UprightSurfacingSec,
		GOverlap.UprightInPackSec,
		GOverlap.UprightOtherSec,
		GOverlap.MaxJointStepDeg,
		*GOverlap.MaxJointStepName,
		GOverlap.MaxJointSpeedDegPerSec,
		GOverlap.MaxTorsoShiftStepCm,
		GOverlap.MaxTorsoShiftSpeedCmPerSec,
		GOverlap.MaxTorsoShiftUsedCm,
		GOverlap.MaxWristBendDeg,
		GOverlap.MaxElbowBendDeg,
		(GOverlap.MinElbowBendDeg <= 180.f) ? GOverlap.MinElbowBendDeg : 0.f,
		GOverlap.MaxHipExtDeg,
		GOverlap.MaxHipAbdDeg,
		GOverlap.MaxHipFlexDeg,
		GOverlap.MaxHipAddDeg,
		GOverlap.MaxKneeDeg,
		GOverlap.MaxWorseBelowFloorCm,
		GOverlap.MaxWorseBelowFloorPart.IsEmpty() ? TEXT("None") : *GOverlap.MaxWorseBelowFloorPart,
		GOverlap.BucketTorsoTorso / Sec,
		GOverlap.BucketTorsoLeg / Sec,
		GOverlap.BucketLegLeg / Sec,
		GOverlap.BucketArm / Sec);
}

void FSnorkelerPackContact::RecordFinalPoseForMeasurement(
	const ASnorkelerCharacter* Swimmer,
	const FTransform (&BoneBody)[NumBones],
	const FTransform& BodyWorld,
	const FVector& RealFinTipL,
	const FVector& RealFinTipR,
	float DeltaSeconds,
	bool bLeftStick)
{
	if (!Swimmer || Swimmer->bSpectator) { return; }
	UWorld* W = Swimmer->GetWorld();
	if (!W) { return; }

	if (GOverlap.World.Get() != W)
	{
		if (GOverlap.PlaySeconds > 1.0)
		{
			DumpMeasurement(TEXT("world_switch"));
		}
		ResetMeasurement();
		GOverlap.World = W;
	}

	const double NowTime = W->GetTimeSeconds();
	if (GOverlap.LastEvalFrame != GFrameCounter)
	{
		if (GOverlap.LastWorldTime >= 0.0 && NowTime > GOverlap.LastWorldTime)
		{
			const double FrameDt = FMath::Clamp(NowTime - GOverlap.LastWorldTime, 0.0, 0.1);
			EvaluateCompletedFrame(FrameDt, GOverlap.LastWorldTime);
		}
		GOverlap.LastEvalFrame = GFrameCounter;
		GOverlap.LastWorldTime = NowTime;
	}

	if (!Swimmer->bReferee && Swimmer->GetSwimState() == ESwimState::Underwater)
	{
		const int32 ShIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR);
		const int32 ElIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowL    : ESnkBodyBone::ElbowR);
		const int32 HaIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandL     : ESnkBodyBone::HandR);
		float WristDeg = 0.f, ElbowDeg = 0.f;
		MeasureArmBends(BoneBody, ShIdx, ElIdx, HaIdx, WristDeg, ElbowDeg);
		GOverlap.MaxWristBendDeg = FMath::Max(GOverlap.MaxWristBendDeg, WristDeg);
		GOverlap.MaxElbowBendDeg = FMath::Max(GOverlap.MaxElbowBendDeg, ElbowDeg);
		GOverlap.MinElbowBendDeg = FMath::Min(GOverlap.MinElbowBendDeg, ElbowDeg);

		const FQuat PelvisInvQ = BoneBody[static_cast<int32>(ESnkBodyBone::Pelvis)].GetRotation().Inverse();
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const int32 HipIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL  : ESnkBodyBone::HipR);
			const int32 KneeIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL : ESnkBodyBone::KneeR);
			const FQuat HipLocalQ = (PelvisInvQ * BoneBody[HipIdx].GetRotation()).GetNormalized();
			double FlexDeg = 0.0, AbdDeg = 0.0;
			MeasureHipSwingDeg(HipLocalQ, Side, FlexDeg, AbdDeg);
			GOverlap.MaxHipExtDeg  = FMath::Max(GOverlap.MaxHipExtDeg,  static_cast<float>(-FlexDeg));
			GOverlap.MaxHipFlexDeg = FMath::Max(GOverlap.MaxHipFlexDeg, static_cast<float>( FlexDeg));
			GOverlap.MaxHipAbdDeg  = FMath::Max(GOverlap.MaxHipAbdDeg,  static_cast<float>( AbdDeg));
			GOverlap.MaxHipAddDeg  = FMath::Max(GOverlap.MaxHipAddDeg,  static_cast<float>(-AbdDeg));
			const FQuat KneeLocalQ = (BoneBody[HipIdx].GetRotation().Inverse() * BoneBody[KneeIdx].GetRotation()).GetNormalized();
			GOverlap.MaxKneeDeg = FMath::Max(GOverlap.MaxKneeDeg, MeasureKneeFlexDeg(KneeLocalQ));
		}

		const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
		if (MC && MC->bHasWater)
		{
			const double Clearance = Swimmer->GetActorLocation().Z - MC->WaterBounds.Min.Z;
			if (Clearance < 130.0)
			{
				const FVector PelvisW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::Pelvis)].GetLocation());
				const FVector ChestW  = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::Chest)].GetLocation());
				const FVector TorsoDir = (ChestW - PelvisW).GetSafeNormal();
				const float DrawnTiltFromVertical = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(TorsoDir.Z, -1.0, 1.0)));
				if (DrawnTiltFromVertical < 55.f)
				{
					const double ClampedDt = FMath::Clamp(static_cast<double>(DeltaSeconds), 0.0, 0.1);
					GOverlap.UprightNearBottomSec += ClampedDt;
					const FVector Vel = Swimmer->GetVelocity();
					bool bNearPack = false;
					for (const FMeasuredSwimmer& E : GOverlap.Swimmers)
					{
						if (E.Swimmer.Get() != Swimmer && E.Caps.bValid
							&& FVector::DistSquared(PelvisW, E.Caps.BoundsCenter) < 160.0 * 160.0)
						{
							bNearPack = true;
							break;
						}
					}
					if (bNearPack && (Clearance < 105.0 || Vel.Z <= 40.0))
					{
						GOverlap.UprightInPackSec += ClampedDt;
					}
					else if (Vel.Z > 40.0)
					{
						GOverlap.UprightSurfacingSec += ClampedDt;
					}
					else
					{
						GOverlap.UprightOtherSec += ClampedDt;
					}
				}
			}
		}
	}

	FSnkBodyCapsules* Slot = nullptr;
	for (FMeasuredSwimmer& Entry : GOverlap.Swimmers)
	{
		if (Entry.Swimmer.Get() == Swimmer)
		{
			Slot = &Entry.Caps;
			break;
		}
	}
	if (!Slot)
	{
		FMeasuredSwimmer& Added = GOverlap.Swimmers.AddDefaulted_GetRef();
		Added.Swimmer = Swimmer;
		Slot = &Added.Caps;
	}
	BuildCapsules(BoneBody, BodyWorld, RealFinTipL, RealFinTipR, *Slot);
}
