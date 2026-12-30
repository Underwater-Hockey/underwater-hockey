#include "SnorkelerPackContact.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerWaterAudio.h"
#include "SnorkelerMovementComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarSnorkelerDiveSurfacing(
	TEXT("snorkeler.DiveSurfacing"),
	1,
	TEXT("Visual-only dive (pike, leg lift, 1 dolphin kick, leading stick arm) and surfacing (look up, head back, snorkel spout) layer."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerDiveSurfacingLog(
	TEXT("snorkeler.DiveSurfacingLog"),
	0,
	TEXT("Enable dive/surfacing joint-angle, speed, height and interruption telemetry (0 = zero cost)."),
	ECVF_Default);

static FAutoConsoleCommand CmdSnorkelerDiveSurfacingDump(
	TEXT("snorkeler.DiveSurfacingDump"),
	TEXT("Dump dive/surfacing telemetry summary."),
	FConsoleCommandDelegate::CreateLambda([]() { FSnorkelerPackContact::DumpDiveSurfacingMeasurement(TEXT("cmd")); }));

static FAutoConsoleCommand CmdSnorkelerDiveSurfacingReset(
	TEXT("snorkeler.DiveSurfacingReset"),
	TEXT("Reset dive/surfacing telemetry summary."),
	FConsoleCommandDelegate::CreateLambda([]() { FSnorkelerPackContact::ResetDiveSurfacingMeasurement(); }));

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

static TAutoConsoleVariable<int32> CVarBottomPosture(
	TEXT("snorkeler.BottomPosture"),
	1,
	TEXT("Enable visual-only low bottom swimming posture (0=off, 1=on)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarBottomPostureLog(
	TEXT("snorkeler.BottomPostureLog"),
	0,
	TEXT("Record belly/chest/knee heights and lowest body/fin/hand points above tile (0=off, zero cost)."),
	ECVF_Default);

static FAutoConsoleCommand CCmdBottomPostureDump(
	TEXT("snorkeler.BottomPostureDump"),
	TEXT("Dump accumulated bottom posture height and lowest-point summary to the log."),
	FConsoleCommandDelegate::CreateStatic([]() { FSnorkelerPackContact::DumpBottomPostureMeasurement(TEXT("cmd")); }));

static FAutoConsoleCommand CCmdBottomPostureReset(
	TEXT("snorkeler.BottomPostureReset"),
	TEXT("Reset accumulated bottom posture measurement counters."),
	FConsoleCommandDelegate::CreateStatic([]() { FSnorkelerPackContact::ResetBottomPostureMeasurement(); }));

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
	const FTransform StickHandTarget = BoneBody[static_cast<int32>(StickHaB)];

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
		const double MinPelvisZ = FMath::Min(FloorZ + 18.0, BasePelvisW.Z);
		if (BasePelvisW.Z + TargetTorsoShiftWorld.Z < MinPelvisZ)
		{
			TargetTorsoShiftWorld.Z = FMath::Max(0.0, MinPelvisZ - BasePelvisW.Z);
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
	auto BuildScaledDrawState = [&](const FSnkPackSepState& Src) -> FSnkPackSepState
	{
		FSnkPackSepState Out = Src;
		Out.TorsoShiftWorld.X *= Src.WorldGuardTorsoScale;
		Out.TorsoShiftWorld.Y *= Src.WorldGuardTorsoScale;
		if (Out.TorsoShiftWorld.Z < 0.0) { Out.TorsoShiftWorld.Z *= Src.WorldGuardTorsoScale; }
		Out.TorsoPitchDeg     *= Src.WorldGuardTorsoScale;
		Out.TorsoYawDeg       *= Src.WorldGuardTorsoScale;
		Out.UprightFixDeg     *= Src.WorldGuardTorsoScale;
		Out.FreeArmRotVecDeg  *= Src.WorldGuardFreeArmScale;
		Out.FreeElbowDeg      *= Src.WorldGuardFreeArmScale;
		for (int32 Side = 0; Side < 2; ++Side)
		{
			Out.LegHipRotVecDeg[Side] *= Src.WorldGuardLegScale[Side];
			Out.LegKneeDeg[Side]      *= Src.WorldGuardLegScale[Side];
			Out.LegAnkleDeg[Side]     *= Src.WorldGuardLegScale[Side];
		}
		ConstrainTorsoShiftForWorldStatic(W, MC ? MC->WaterBounds : FBox(ForceInit), MC && MC->bHasWater,
			BodyWorld, BaseBody, FloorZ, Out.TorsoShiftWorld);
		return Out;
	};

	FSnkPackSepState DrawState = BuildScaledDrawState(State);
	float ShiftUsedCm = 0.f;
	if (!DrawState.IsNearlyZero(1e-4f))
	{
		ShiftUsedCm = ApplyStateToPose(Swimmer->bReferee, BodyWorld, StickShB, StickElB, StickHaB, FreeShB, FreeElB, FreeHaB,
			StickHandTarget, BaseWristTwistRad, MaxWristDeg, MaxElbowDeg, StickL1, StickL2, DrawState, BoneLocal, BoneBody);
	}

	// Smooth post-pose WorldStatic guard: updates persistent WorldGuard*Scale continuously in deg/s-equivalent
	// rates (never slashing UprightFixDeg or LegHipRotVecDeg by 30 deg in 1 frame, and no hard cliff at Clearance=130).
	float TargetTorsoGuard = 1.f;
	float TargetFreeGuard  = 1.f;
	float TargetLegGuard[2] = { 1.f, 1.f };
	if (Clearance < 145.0 && !DrawState.IsNearlyZero(0.05f))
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
		auto PtWorseBelow = [&](const FVector& BaseW, const FVector& PostW, float Rad) -> double
		{
			if ((PostW.Z > FloorZ + 115.0 && BaseW.Z > FloorZ + 115.0) || FVector::DistSquared(BaseW, PostW) < 0.04)
			{
				return 0.0;
			}
			const double BaseClr = (BaseW.Z - Rad) - ProbePackWorldStaticFloorZ(W, BaseW, FloorZ);
			const double PostClr = (PostW.Z - Rad) - ProbePackWorldStaticFloorZ(W, PostW, FloorZ);
			return (PostClr < 0.0 && PostClr < BaseClr) ? (BaseClr - PostClr) : 0.0;
		};

		const FVector BaseBelly = 0.5 * (BoneW(BaseBody, ESnkBodyBone::Pelvis) + BoneW(BaseBody, ESnkBodyBone::Chest));
		const FVector PostBelly = 0.5 * (BoneW(BoneBody, ESnkBodyBone::Pelvis) + BoneW(BoneBody, ESnkBodyBone::Chest));
		double TorsoWorse = 0.0;
		TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(BaseBelly, PostBelly, 10.f));
		TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(BoneW(BaseBody, ESnkBodyBone::Pelvis),    BoneW(BoneBody, ESnkBodyBone::Pelvis),    10.f));
		TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(BoneW(BaseBody, ESnkBodyBone::Chest),     BoneW(BoneBody, ESnkBodyBone::Chest),     11.f));
		TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(BoneW(BaseBody, ESnkBodyBone::ShoulderL), BoneW(BoneBody, ESnkBodyBone::ShoulderL),  7.f));
		TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(BoneW(BaseBody, ESnkBodyBone::ShoulderR), BoneW(BoneBody, ESnkBodyBone::ShoulderR),  7.f));
		TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(BoneW(BaseBody, ESnkBodyBone::Head),      BoneW(BoneBody, ESnkBodyBone::Head),       9.f));
		TorsoWorse = FMath::Max(TorsoWorse, PtWorseBelow(BoneW(BaseBody, StickHaB),                BoneW(BoneBody, StickHaB),                 4.5f));
		if (TorsoWorse > 1.2)
		{
			TargetTorsoGuard = FMath::Clamp(1.f - static_cast<float>(TorsoWorse / 6.0), 0.f, 1.f);
		}

		const double FreeWorse = PtWorseBelow(BoneW(BaseBody, FreeHaB), BoneW(BoneBody, FreeHaB), 4.5f);
		if (FreeWorse > 1.2)
		{
			TargetFreeGuard = FMath::Clamp(1.f - static_cast<float>(FreeWorse / 6.0), 0.f, 1.f);
		}

		for (int32 Side = 0; Side < 2; ++Side)
		{
			const ESnkBodyBone KnB = (Side == 0) ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR;
			const ESnkBodyBone AnB = (Side == 0) ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR;
			double LegWorse = 0.0;
			LegWorse = FMath::Max(LegWorse, PtWorseBelow(BoneW(BaseBody, KnB), BoneW(BoneBody, KnB), 6.f));
			LegWorse = FMath::Max(LegWorse, PtWorseBelow(BoneW(BaseBody, AnB), BoneW(BoneBody, AnB), 5.f));
			LegWorse = FMath::Max(LegWorse, PtWorseBelow(FinW(BaseBody, Side), FinW(BoneBody, Side), 4.f));
			if (LegWorse > 1.2)
			{
				TargetLegGuard[Side] = FMath::Clamp(1.f - static_cast<float>(LegWorse / 6.0), 0.f, 1.f);
			}
		}
	}

	auto SmoothGuard = [&](float Cur, float Target, float RefDeg) -> float
	{
		const float MaxScaleRate = (RefDeg > 1.f) ? FMath::Clamp(75.f / RefDeg, 1.2f, 5.f) : 4.f;
		return FMath::FInterpConstantTo(Cur, Target, PoseDt, MaxScaleRate);
	};
	const float TorsoRefDeg = FMath::Max3(FMath::Abs(State.UprightFixDeg), FMath::Abs(State.TorsoPitchDeg), FMath::Abs(State.TorsoYawDeg));
	const float FreeRefDeg  = FMath::Max(static_cast<float>(State.FreeArmRotVecDeg.Size()), FMath::Abs(State.FreeElbowDeg));
	const float OldTorsoG = State.WorldGuardTorsoScale;
	const float OldFreeG  = State.WorldGuardFreeArmScale;
	const float OldLegG0  = State.WorldGuardLegScale[0];
	const float OldLegG1  = State.WorldGuardLegScale[1];
	State.WorldGuardTorsoScale   = SmoothGuard(State.WorldGuardTorsoScale,   TargetTorsoGuard,  TorsoRefDeg);
	State.WorldGuardFreeArmScale = SmoothGuard(State.WorldGuardFreeArmScale, TargetFreeGuard,   FreeRefDeg);
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const float LegRefDeg = FMath::Max(static_cast<float>(State.LegHipRotVecDeg[Side].Size()), FMath::Abs(State.LegKneeDeg[Side]));
		State.WorldGuardLegScale[Side] = SmoothGuard(State.WorldGuardLegScale[Side], TargetLegGuard[Side], LegRefDeg);
	}
	const bool bImmediateShiftClamp = (TargetTorsoGuard < 0.75f || TargetFreeGuard < 0.75f || TargetLegGuard[0] < 0.75f || TargetLegGuard[1] < 0.75f);
	if (bImmediateShiftClamp
		|| FMath::Abs(State.WorldGuardTorsoScale - OldTorsoG) > 1e-4f
		|| FMath::Abs(State.WorldGuardFreeArmScale - OldFreeG) > 1e-4f
		|| FMath::Abs(State.WorldGuardLegScale[0] - OldLegG0) > 1e-4f
		|| FMath::Abs(State.WorldGuardLegScale[1] - OldLegG1) > 1e-4f)
	{
		for (int32 b = 0; b < NumBones; ++b)
		{
			BoneLocal[b] = BaseLocal[b];
			BoneBody[b]  = BaseBody[b];
		}
		DrawState = BuildScaledDrawState(State);
		if (bImmediateShiftClamp)
		{
			const float ShiftScale = FMath::Min(FMath::Min(TargetTorsoGuard, TargetFreeGuard), FMath::Min(TargetLegGuard[0], TargetLegGuard[1]));
			DrawState.TorsoShiftWorld.X *= ShiftScale;
			DrawState.TorsoShiftWorld.Y *= ShiftScale;
			if (DrawState.TorsoShiftWorld.Z < 0.0) { DrawState.TorsoShiftWorld.Z *= ShiftScale; }
		}
		ShiftUsedCm = 0.f;
		if (!DrawState.IsNearlyZero(1e-4f))
		{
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


// =================================================================================================
// Visual-only low bottom swimming posture (Job 2)
// =================================================================================================

namespace
{
	struct FHeightStat
	{
		double Sum = 0.0;
		float MinVal = 1e9f;
		float MaxVal = -1e9f;
		int64 Count = 0;

		void Add(float V)
		{
			Sum += static_cast<double>(V);
			MinVal = FMath::Min(MinVal, V);
			MaxVal = FMath::Max(MaxVal, V);
			++Count;
		}

		float Mean() const { return Count > 0 ? static_cast<float>(Sum / static_cast<double>(Count)) : 0.f; }
		float MinOrZero() const { return Count > 0 ? MinVal : 0.f; }
		float MaxOrZero() const { return Count > 0 ? MaxVal : 0.f; }
	};

	struct FBottomBucketStats
	{
		FHeightStat Belly;
		FHeightStat Chest;
		FHeightStat Knee;
	};

	struct FBottomPostureAccumulator
	{
		TWeakObjectPtr<UWorld> World;
		FBottomBucketStats Rest;
		FBottomBucketStats CarryStraight;
		FBottomBucketStats CarryTurn;
		FBottomBucketStats AllBottom;
		FBottomBucketStats CarryStrSoloSettled;
		FBottomBucketStats CarryStrInPack;
		FBottomBucketStats CarryStrSettling;
		FBottomBucketStats CarryStrBankOrKerb;
		float LowestBodyCm = 1e9f;
		FString LowestBodyPart;
		float LowestFinCm = 1e9f;
		float LowestFreeHandCm = 1e9f;
		float LowestStickHandCm = 1e9f;
		float LowestMaskCm = 1e9f;
		float OffLowestBodyCm = 1e9f;
		FString OffLowestBodyPart;
		float OffLowestMaskCm = 1e9f;
		float OffLowestFinCm = 1e9f;
		float OffLowestFreeHandCm = 1e9f;
		float OffLowestStickHandCm = 1e9f;
		float MaxWorseBelowFloorCm = 0.f;
		FString MaxWorsePart;
		bool bHasSameFrameOff = false;
		int64 TotalFrames = 0;

		struct FWorstSample
		{
			float ClearanceCm = 1e9f;
			int64 Frame = 0;
			FString Swimmer;
			FVector ActorPos = FVector::ZeroVector;
			FString SwimState;
			float PostureWeight = 0.f;
			FString Part;
			double LimbZ = 0.0;
			double ProbedFloorZ = 0.0;
			double DirectFloorZ = 0.0;
			FString ProbeHit;
		};
		TArray<FWorstSample> WorstSamples;

		void ConsiderWorst(const FWorstSample& Cand)
		{
			if (WorstSamples.Num() >= 5 && Cand.ClearanceCm >= WorstSamples.Last().ClearanceCm) { return; }
			WorstSamples.Add(Cand);
			WorstSamples.Sort([](const FWorstSample& A, const FWorstSample& B) { return A.ClearanceCm < B.ClearanceCm; });
			if (WorstSamples.Num() > 5) { WorstSamples.SetNum(5); }
		}
	};

	FBottomPostureAccumulator GBottomStats;

	bool HasRaisedFloorObstacleNear(
		const UWorld* World,
		const AActor* IgnoreActor,
		const FVector& ActorLoc,
		double BasinFloorZ)
	{
		if (!World) { return false; }
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SnkBottomPostureNear), false, IgnoreActor);
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		// Check Z in [BasinFloorZ + 1.5, BasinFloorZ + 48.0] within 145 cm XY — skips flat floor at BasinFloorZ.
		const FVector BoxCenter(ActorLoc.X, ActorLoc.Y, BasinFloorZ + 24.75);
		return World->OverlapAnyTestByObjectType(
			BoxCenter, FQuat::Identity, Objects, FCollisionShape::MakeBox(FVector(145.0, 145.0, 23.25)), Params);
	}

	double ProbeStaticFloorZ(
		const UWorld* World,
		const AActor* IgnoreActor,
		const FVector& WorldPt,
		double BasinFloorZ,
		double RefZ,
		bool bNearObstacle = true)
	{
		if (!bNearObstacle || !World) { return BasinFloorZ; }
		double FloorZ = BasinFloorZ;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SnkBottomPostureFloor), false, IgnoreActor);
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		const FVector Start(WorldPt.X, WorldPt.Y, FMath::Max(RefZ + 48.0, WorldPt.Z + 55.0));
		const FVector End(WorldPt.X, WorldPt.Y, BasinFloorZ - 20.0);
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, Start, End, Objects, Params)
			&& Hit.ImpactNormal.Z >= 0.65f
			&& Hit.ImpactPoint.Z <= BasinFloorZ + 48.0)
		{
			FloorZ = FMath::Max(FloorZ, static_cast<double>(Hit.ImpactPoint.Z));
		}
		return FloorZ;
	}

	double ProbeFloorDirectUnderLimb(
		const UWorld* World,
		const AActor* IgnoreActor,
		const FVector& WorldPt,
		double BasinFloorZ,
		FString* OutHitName = nullptr)
	{
		if (OutHitName) { *OutHitName = TEXT("basin"); }
		if (!World) { return BasinFloorZ; }
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SnkBottomPostureDirect), false, IgnoreActor);
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		const FVector Start(WorldPt.X, WorldPt.Y, WorldPt.Z + 1.0);
		const FVector End(WorldPt.X, WorldPt.Y, BasinFloorZ - 20.0);
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, Start, End, Objects, Params)
			&& Hit.ImpactNormal.Z >= 0.65f)
		{
			if (OutHitName)
			{
				*OutHitName = FString::Printf(TEXT("%s.%s"),
					Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("none"),
					Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("none"));
			}
			return FMath::Max(BasinFloorZ, static_cast<double>(Hit.ImpactPoint.Z));
		}
		return BasinFloorZ;
	}

	FString ProbeHitNameAt(const UWorld* World, const AActor* IgnoreActor, const FVector& WorldPt, double BasinFloorZ, double RefZ)
	{
		if (!World) { return TEXT("none"); }
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SnkBottomPostureHitName), false, IgnoreActor);
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		const FVector Start(WorldPt.X, WorldPt.Y, FMath::Max(RefZ + 48.0, WorldPt.Z + 55.0));
		const FVector End(WorldPt.X, WorldPt.Y, BasinFloorZ - 20.0);
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, Start, End, Objects, Params))
		{
			return FString::Printf(TEXT("%s.%s@z=%.1f(nz=%.2f)"),
				Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("none"),
				Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("none"),
				Hit.ImpactPoint.Z, Hit.ImpactNormal.Z);
		}
		return TEXT("miss");
	}

	// Vertical half-extent of the torso cross-section toward world -Z, accounting for body type and turn bank.
	void ComputeTorsoVertRadii(bool bFemale, float EffectiveRollDeg, double& OutPelvisR, double& OutBellyR, double& OutChestR)
	{
		const double RollRad = FMath::DegreesToRadians(static_cast<double>(EffectiveRollDeg));
		const double C = FMath::Cos(RollRad);
		const double S = FMath::Sin(RollRad);
		const double PelvisFront = bFemale ? 9.5  : 9.8;
		const double BellyFront  = bFemale ? 8.9  : 10.0;
		const double ChestFront  = bFemale ? 12.6 : 11.4; // female bust lobe peaks at ~12.8 cm
		const double PelvisSide  = bFemale ? 17.3 : 16.6;
		const double BellySide   = bFemale ? 13.0 : 14.3;
		const double ChestSide   = bFemale ? 15.5 : 17.2;
		OutPelvisR = FMath::Sqrt(FMath::Square(PelvisFront * C) + FMath::Square(PelvisSide * S));
		OutBellyR  = FMath::Sqrt(FMath::Square(BellyFront  * C) + FMath::Square(BellySide  * S));
		OutChestR  = FMath::Sqrt(FMath::Square(ChestFront  * C) + FMath::Square(ChestSide  * S));
	}
}

bool FSnorkelerPackContact::IsBottomPostureEnabled()
{
	return CVarBottomPosture.GetValueOnGameThread() != 0;
}

bool FSnorkelerPackContact::IsBottomPostureLogEnabled()
{
	return CVarBottomPostureLog.GetValueOnGameThread() != 0;
}

void FSnorkelerPackContact::ResetBottomPostureMeasurement()
{
	GBottomStats = FBottomPostureAccumulator();
}

void FSnorkelerPackContact::DumpBottomPostureMeasurement(const TCHAR* Reason)
{
	auto LogBucket = [&](const TCHAR* Name, const FBottomBucketStats& B)
	{
		UE_LOG(LogTemp, Display,
			TEXT("[BottomPostureSummary] reason=%s bucket=%s n=%lld belly_cm(mean=%.2f min=%.2f max=%.2f) chest_cm(mean=%.2f min=%.2f max=%.2f) knee_cm(mean=%.2f min=%.2f max=%.2f)"),
			Reason ? Reason : TEXT("dump"),
			Name,
			B.Belly.Count,
			B.Belly.Mean(), B.Belly.MinOrZero(), B.Belly.MaxOrZero(),
			B.Chest.Mean(), B.Chest.MinOrZero(), B.Chest.MaxOrZero(),
			B.Knee.Mean(),  B.Knee.MinOrZero(),  B.Knee.MaxOrZero());
	};
	LogBucket(TEXT("rest"),           GBottomStats.Rest);
	LogBucket(TEXT("carry_straight"), GBottomStats.CarryStraight);
	LogBucket(TEXT("carry_turn"),     GBottomStats.CarryTurn);
	LogBucket(TEXT("all_bottom"),     GBottomStats.AllBottom);
	LogBucket(TEXT("carry_str_solo_settled"), GBottomStats.CarryStrSoloSettled);
	LogBucket(TEXT("carry_str_in_pack"),      GBottomStats.CarryStrInPack);
	LogBucket(TEXT("carry_str_settling"),     GBottomStats.CarryStrSettling);
	LogBucket(TEXT("carry_str_bank_or_kerb"), GBottomStats.CarryStrBankOrKerb);
	UE_LOG(LogTemp, Display,
		TEXT("[BottomPostureLowest] reason=%s frames=%lld lowest_body_cm=%.2f (%s) lowest_mask_cm=%.2f lowest_fin_cm=%.2f lowest_free_hand_cm=%.2f lowest_stick_hand_cm=%.2f"),
		Reason ? Reason : TEXT("dump"),
		GBottomStats.TotalFrames,
		GBottomStats.LowestBodyCm < 1e8f ? GBottomStats.LowestBodyCm : 0.f,
		*GBottomStats.LowestBodyPart,
		GBottomStats.LowestMaskCm < 1e8f ? GBottomStats.LowestMaskCm : 0.f,
		GBottomStats.LowestFinCm < 1e8f ? GBottomStats.LowestFinCm : 0.f,
		GBottomStats.LowestFreeHandCm < 1e8f ? GBottomStats.LowestFreeHandCm : 0.f,
		GBottomStats.LowestStickHandCm < 1e8f ? GBottomStats.LowestStickHandCm : 0.f);
	if (GBottomStats.bHasSameFrameOff)
	{
		UE_LOG(LogTemp, Display,
			TEXT("[BottomPostureSameFrameOff] reason=%s frames=%lld off_body_cm=%.2f (%s) off_mask_cm=%.2f off_fin_cm=%.2f off_free_hand_cm=%.2f off_stick_hand_cm=%.2f max_worse_below_floor_cm=%.2f (%s)"),
			Reason ? Reason : TEXT("dump"),
			GBottomStats.TotalFrames,
			GBottomStats.OffLowestBodyCm < 1e8f ? GBottomStats.OffLowestBodyCm : 0.f,
			*GBottomStats.OffLowestBodyPart,
			GBottomStats.OffLowestMaskCm < 1e8f ? GBottomStats.OffLowestMaskCm : 0.f,
			GBottomStats.OffLowestFinCm < 1e8f ? GBottomStats.OffLowestFinCm : 0.f,
			GBottomStats.OffLowestFreeHandCm < 1e8f ? GBottomStats.OffLowestFreeHandCm : 0.f,
			GBottomStats.OffLowestStickHandCm < 1e8f ? GBottomStats.OffLowestStickHandCm : 0.f,
			GBottomStats.MaxWorseBelowFloorCm,
			*GBottomStats.MaxWorsePart);
	}
	for (int32 i = 0; i < GBottomStats.WorstSamples.Num(); ++i)
	{
		const auto& W = GBottomStats.WorstSamples[i];
		UE_LOG(LogTemp, Display,
			TEXT("[BottomPostureWorst] rank=%d clr_cm=%.2f frame=%lld swimmer=%s pos=(%.1f,%.1f,%.1f) state=%s bp_w=%.2f part=%s limb_z=%.2f probed_flr=%.2f direct_flr=%.2f hit=%s"),
			i + 1, W.ClearanceCm, W.Frame, *W.Swimmer,
			W.ActorPos.X, W.ActorPos.Y, W.ActorPos.Z,
			*W.SwimState, W.PostureWeight, *W.Part,
			W.LimbZ, W.ProbedFloorZ, W.DirectFloorZ, *W.ProbeHit);
	}
}

void FSnorkelerPackContact::ApplyBottomPosture(
	const ASnorkelerCharacter* Swimmer,
	bool bLeftStick,
	bool bFemale,
	bool bHoldSignalPose,
	float CurrentTilt,
	float EffectiveRoll,
	float LegTuck,
	float PoseDt,
	const FTransform (&UnrolledBody)[NumBones],
	FTransform (&BoneLocal)[NumBones],
	FTransform (&BoneBody)[NumBones],
	const FTransform& BodyWorld,
	const FVector& RealFinTipL,
	const FVector& RealFinTipR,
	FSnkBottomPostureState& State)
{
	if (!Swimmer || Swimmer->bSpectator || bHoldSignalPose)
	{
		State.Reset();
		return;
	}
	const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
	if (!MC || !MC->bHasWater || Swimmer->GetSwimState() != ESwimState::Underwater)
	{
		State.Reset();
		return;
	}

	const UWorld* World = Swimmer->GetWorld();
	const double BasinFloorZ = MC->WaterBounds.Min.Z;
	const FVector ActorLoc = Swimmer->GetActorLocation();
	const float Dt = FMath::Clamp(PoseDt, 1.f / 120.f, 0.08f);

	// Fast early-out when well above the bottom and already faded out.
	if (ActorLoc.Z > BasinFloorZ + 110.0 && !State.IsActive())
	{
		return;
	}

	const int32 PelvisIdx   = static_cast<int32>(ESnkBodyBone::Pelvis);
	const int32 SpineIdx    = static_cast<int32>(ESnkBodyBone::Spine);
	const int32 ChestIdx    = static_cast<int32>(ESnkBodyBone::Chest);
	const int32 NeckIdx     = static_cast<int32>(ESnkBodyBone::Neck);
	const int32 HeadIdx     = static_cast<int32>(ESnkBodyBone::Head);
	const int32 ShLIdx      = static_cast<int32>(ESnkBodyBone::ShoulderL);
	const int32 ShRIdx      = static_cast<int32>(ESnkBodyBone::ShoulderR);
	const int32 StickShIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR);
	const int32 StickElIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowL    : ESnkBodyBone::ElbowR);
	const int32 StickHaIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandL     : ESnkBodyBone::HandR);
	const int32 FreeShIdx   = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderR : ESnkBodyBone::ShoulderL);
	const int32 FreeElIdx   = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowR    : ESnkBodyBone::ElbowL);
	const int32 FreeHaIdx   = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandR     : ESnkBodyBone::HandL);

	const bool bNearObstacle = HasRaisedFloorObstacleNear(World, Swimmer, ActorLoc, BasinFloorZ);
	const FVector PelvisW0 = BodyWorld.TransformPosition(BoneBody[PelvisIdx].GetLocation());
	const double FloorPelvis = ProbeStaticFloorZ(World, Swimmer, PelvisW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);
	const double ActorClearance = ActorLoc.Z - FloorPelvis;

	const FVector Vel = Swimmer->GetVelocity();
	const FVector ChestWPre = BodyWorld.TransformPosition(BoneBody[ChestIdx].GetLocation());
	const FVector ShLWPre   = BodyWorld.TransformPosition(BoneBody[ShLIdx].GetLocation());
	const FVector ShRWPre   = BodyWorld.TransformPosition(BoneBody[ShRIdx].GetLocation());
	double MaxRaisedUnderTorso = FMath::Max(
		FMath::Max(FloorPelvis, ProbeStaticFloorZ(World, Swimmer, ChestWPre, BasinFloorZ, ActorLoc.Z, bNearObstacle)),
		FMath::Max(ProbeStaticFloorZ(World, Swimmer, ShLWPre, BasinFloorZ, ActorLoc.Z, bNearObstacle),
		           ProbeStaticFloorZ(World, Swimmer, ShRWPre, BasinFloorZ, ActorLoc.Z, bNearObstacle)));
	if (bNearObstacle && MaxRaisedUnderTorso <= BasinFloorZ + 1.0)
	{
		const FVector LatDir = (ShRWPre - ShLWPre).GetSafeNormal2D();
		MaxRaisedUnderTorso = FMath::Max(MaxRaisedUnderTorso,
			FMath::Max(ProbeStaticFloorZ(World, Swimmer, ShLWPre - LatDir * 25.0, BasinFloorZ, ActorLoc.Z, true),
			           ProbeStaticFloorZ(World, Swimmer, ShRWPre + LatDir * 25.0, BasinFloorZ, ActorLoc.Z, true)));
	}
	const bool bOverKerbOrTroughStep = (MaxRaisedUnderTorso > BasinFloorZ + 1.0);
	const bool bWantBottom = !MC->bAscendHeld
		&& !bOverKerbOrTroughStep
		&& Vel.Z <= 25.0
		&& CurrentTilt >= 62.f
		&& (MC->bSnappedToBottom || ActorClearance <= 56.0);

	// Ease in over ~0.35 s, ease out over ~0.40 s (within requested 0.3 to 0.5 s).
	const float TargetWeight = bWantBottom ? 1.f : 0.f;
	const float Rate = (TargetWeight > State.Weight) ? 2.85f : 2.50f;
	State.Weight = FMath::FInterpConstantTo(State.Weight, TargetWeight, Dt, Rate);
	if (State.Weight <= 0.001f && TargetWeight == 0.f)
	{
		State.Reset();
		return;
	}
	const float W = FMath::SmoothStep(0.f, 1.f, State.Weight);

	// Save unmodified pose for stick-arm limit floor and feasibility search.
	FTransform BaseLocal[NumBones];
	FTransform BaseBody[NumBones];
	for (int32 b = 0; b < NumBones; ++b)
	{
		BaseLocal[b] = BoneLocal[b];
		BaseBody[b]  = BoneBody[b];
	}

	float BaseWristDeg = 0.f, BaseElbowDeg = 0.f;
	MeasureArmBends(BaseBody, StickShIdx, StickElIdx, StickHaIdx, BaseWristDeg, BaseElbowDeg);
	const float MaxWristDeg = FMath::Max(45.f, BaseWristDeg);
	const float MaxElbowDeg = FMath::Max(130.f, BaseElbowDeg);
	const double BaseWristTwistRad = ExtractZTwistRadians(BaseBody[StickElIdx].GetRotation().Inverse() * BaseBody[StickHaIdx].GetRotation());

	// Probe real WorldStatic floor (pool tile, kerbs, goal troughs) under torso & shoulders.
	const FVector ChestW0 = BodyWorld.TransformPosition(BaseBody[ChestIdx].GetLocation());
	const FVector BellyW0 = FMath::Lerp(PelvisW0, ChestW0, 0.42);
	const FVector ShLW0   = BodyWorld.TransformPosition(BaseBody[ShLIdx].GetLocation());
	const FVector ShRW0   = BodyWorld.TransformPosition(BaseBody[ShRIdx].GetLocation());

	const double FloorChest = ProbeStaticFloorZ(World, Swimmer, ChestW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);
	const double FloorBelly = FMath::Max(FloorPelvis, FloorChest) > BasinFloorZ + 0.5
		? ProbeStaticFloorZ(World, Swimmer, BellyW0, BasinFloorZ, ActorLoc.Z, bNearObstacle)
		: BasinFloorZ;
	const double FloorShL   = ProbeStaticFloorZ(World, Swimmer, ShLW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);
	const double FloorShR   = ProbeStaticFloorZ(World, Swimmer, ShRW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);

	double PelvisR = 0.0, BellyR = 0.0, ChestR = 0.0;
	ComputeTorsoVertRadii(bFemale, EffectiveRoll, PelvisR, BellyR, ChestR);

	// Target belly and chest skin ~5.2 cm above the probed tile (4 to 8 cm sweet spot).
	constexpr double TargetSkinGap = 5.2;
	const double SafeDropPelvis = PelvisW0.Z - (FloorPelvis + PelvisR + TargetSkinGap);
	const double SafeDropBelly  = BellyW0.Z  - (FloorBelly  + BellyR  + TargetSkinGap);
	const double SafeDropChest  = ChestW0.Z  - (FloorChest  + ChestR  + TargetSkinGap);
	const double SafeDropShL    = ShLW0.Z    - (FloorShL    + 9.5);
	const double SafeDropShR    = ShRW0.Z    - (FloorShR    + 9.5);

	// Hard safety ceiling (never allow < 2.5 cm skin clearance over kerb/trough/bank).
	const double HardSafeDrop = FMath::Max(0.0, FMath::Min(
		FMath::Min3(PelvisW0.Z - (FloorPelvis + PelvisR + 2.5),
		            BellyW0.Z  - (FloorBelly  + BellyR  + 2.5),
		            ChestW0.Z  - (FloorChest  + ChestR  + 2.5)),
		FMath::Min(ShLW0.Z - (FloorShL + 7.5), ShRW0.Z - (FloorShR + 7.5))));

	// Reduce lowering slightly during deep turn bank so there is natural room to roll.
	const float BankReduce = 1.f - 0.35f * FMath::SmoothStep(15.f, 45.f, FMath::Abs(EffectiveRoll));
	const double DesiredDrop = FMath::Clamp(
		FMath::Min(FMath::Min3(SafeDropPelvis, SafeDropBelly, SafeDropChest), FMath::Min(SafeDropShL, SafeDropShR)),
		0.0, 32.0) * static_cast<double>(W * BankReduce);

	const double StickL1 = (UnrolledBody[StickElIdx].GetLocation() - UnrolledBody[StickShIdx].GetLocation()).Size();
	const double StickL2 = (UnrolledBody[StickHaIdx].GetLocation() - UnrolledBody[StickElIdx].GetLocation()).Size();
	const FVector BaseStickShB = BaseBody[StickShIdx].GetLocation();
	const FVector DownDirB = BodyWorld.InverseTransformVectorNoScale(FVector(0.0, 0.0, -1.0));

	auto ApplyDropAndStickIK = [&](double DropVal, FTransform (&Local)[NumBones], FTransform (&Body)[NumBones])
	{
		for (int32 b = 0; b < NumBones; ++b)
		{
			Local[b] = BaseLocal[b];
			Body[b]  = BaseBody[b];
		}
		if (DropVal > 0.01)
		{
			const FVector ShiftB = DownDirB * DropVal;
			Body[PelvisIdx].AddToTranslation(ShiftB);
			Local[PelvisIdx].SetLocation(Body[PelvisIdx].GetLocation());
			for (int32 b = PelvisIdx + 1; b < NumBones; ++b)
			{
				Body[b] = Local[b] * Body[FSnorkelerBodyMeshBuilder::GetParent(b)];
			}
		}
		if (!Swimmer->bReferee && DropVal > 0.01)
		{
			SolveTwoBoneArmIK(StickShIdx, StickElIdx, StickHaIdx, UnrolledBody[StickHaIdx],
				BaseWristTwistRad, StickL1, StickL2, 0.f, MaxWristDeg, Local, Body);
		}
	};

	double FeasibleDrop = DesiredDrop;
	if (!Swimmer->bReferee && FeasibleDrop > 0.05)
	{
		FVector BestPole;
		if (!EvaluateStickArmFeasible(BaseStickShB + DownDirB * FeasibleDrop, UnrolledBody[StickHaIdx],
			StickL1, StickL2, MaxWristDeg, MaxElbowDeg, BestPole))
		{
			double Lo = 0.0, Hi = FeasibleDrop;
			for (int32 Iter = 0; Iter < 6; ++Iter)
			{
				const double Mid = 0.5 * (Lo + Hi);
				if (EvaluateStickArmFeasible(BaseStickShB + DownDirB * Mid, UnrolledBody[StickHaIdx],
					StickL1, StickL2, MaxWristDeg, MaxElbowDeg, BestPole))
				{
					Lo = Mid;
				}
				else
				{
					Hi = Mid;
				}
			}
			FeasibleDrop = Lo;
		}
	}

	// Smooth drop: fast upward safety lift (kerb/trough/bank), gentle downward settle.
	const float DropSpeed = (FeasibleDrop < static_cast<double>(State.DropCm)) ? 140.f : 85.f;
	State.DropCm = FMath::FInterpConstantTo(State.DropCm, static_cast<float>(FeasibleDrop), Dt, DropSpeed);
	State.DropCm = FMath::Min(State.DropCm, static_cast<float>(HardSafeDrop));
	if (State.DropCm < 0.02f) { State.DropCm = 0.f; }

	// Apply the smoothed, floor-safe, stick-arm-feasible torso lowering + exact stick-arm IK.
	ApplyDropAndStickIK(static_cast<double>(State.DropCm), BoneLocal, BoneBody);

	// ---- Head up & looking forward (mask clear of tile) ----
	{
		const float BaseHeadUpDeg = 16.f * W;
		auto ApplyHeadPitch = [&](float HeadUpDeg)
		{
			const float NeckShare = HeadUpDeg * 0.45f;
			const float HeadShare = HeadUpDeg * 0.55f;
			const FQuat NeckQ(FVector::RightVector, -FMath::DegreesToRadians(NeckShare));
			const FQuat HeadQ(FVector::RightVector, -FMath::DegreesToRadians(HeadShare));
			BoneLocal[NeckIdx].SetRotation((BaseLocal[NeckIdx].GetRotation() * NeckQ).GetNormalized());
			BoneBody[NeckIdx] = BoneLocal[NeckIdx] * BoneBody[ChestIdx];
			BoneLocal[HeadIdx].SetRotation((BaseLocal[HeadIdx].GetRotation() * HeadQ).GetNormalized());
			BoneBody[HeadIdx] = BoneLocal[HeadIdx] * BoneBody[NeckIdx];
		};

		ApplyHeadPitch(BaseHeadUpDeg);
		const FVector MaskLocal(12.5, 0.0, -1.5);
		const FVector MaskW = BodyWorld.TransformPosition(BoneBody[HeadIdx].TransformPosition(MaskLocal));
		const double FloorMask = ProbeStaticFloorZ(World, Swimmer, MaskW, BasinFloorZ, ActorLoc.Z, bNearObstacle);
		const double MinMaskZ = FloorMask + 4.8;
		if (MaskW.Z < MinMaskZ)
		{
			float Lo = BaseHeadUpDeg, Hi = 40.f;
			for (int32 Iter = 0; Iter < 5; ++Iter)
			{
				const float Mid = 0.5f * (Lo + Hi);
				ApplyHeadPitch(Mid);
				const double Z = BodyWorld.TransformPosition(BoneBody[HeadIdx].TransformPosition(MaskLocal)).Z;
				if (Z >= MinMaskZ) { Hi = Mid; } else { Lo = Mid; }
			}
			ApplyHeadPitch(Hi);
		}
	}

	// ---- Slight hip bend + slower, smaller bottom flutter kick + per-leg fin/knee floor clearance ----
	{
		const float HorizSpeed = static_cast<float>(Vel.Size2D());
		const float KickCadenceHz = FMath::Lerp(0.55f, 1.05f, FMath::Clamp(HorizSpeed / 220.f, 0.f, 1.f));
		State.KickPhase = FMath::Fmod(State.KickPhase + 2.f * UE_PI * KickCadenceHz * Dt, 2.f * UE_PI);

		// Attenuate bottom kick override during turn tuck so turn tuck remains intact.
		const float LegW = W * (1.f - FMath::Clamp(LegTuck, 0.f, 1.f));
		const float HipOscAmp  = FMath::Lerp(2.2f, 5.5f, FMath::Clamp(HorizSpeed / 180.f, 0.f, 1.f));
		const float KneeOscAmp = FMath::Lerp(3.0f, 7.5f, FMath::Clamp(HorizSpeed / 180.f, 0.f, 1.f));

		for (int32 Side = 0; Side < 2; ++Side)
		{
			const int32 HipIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
			const int32 KneeIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
			const int32 AnkleIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);
			const FVector& FinTipLocal = (Side == 0) ? RealFinTipL : RealFinTipR;
			const FVector FinMidLocal = FinTipLocal * 0.55;

			const float Phase = State.KickPhase + (Side == 1 ? UE_PI : 0.f);
			// Slight forward hip bend (+8 deg pitch) so thighs follow the floor, plus slow small flutter.
			const float BottomHipPitch  = 7.5f + HipOscAmp * FMath::Sin(Phase);
			// Gentle backward knee flexion (-16..-24 deg pitch) and pointed toes (-64 deg plantarflex,
			// matching SwimPlantarflex=62) so long fin blades trail cleanly clear of the tile without high knees.
			const float BottomKneePitch = -(16.f + KneeOscAmp * 0.5f * (1.f + FMath::Sin(Phase - 0.7f)));
			const float BottomAnkPitch  = -64.f + 5.f * FMath::Sin(Phase - 1.3f);

			const FQuat BottomHipQ  = FRotator(BottomHipPitch,  0.f, 0.f).Quaternion();
			const FQuat BottomKneeQ = FRotator(BottomKneePitch, 0.f, 0.f).Quaternion();
			const FQuat BottomAnkQ  = FRotator(BottomAnkPitch,  0.f, 0.f).Quaternion();

			const FQuat BlendedHipQ  = FQuat::Slerp(BaseLocal[HipIdx].GetRotation(),   BottomHipQ,  LegW).GetNormalized();
			const FQuat BlendedKneeQ = FQuat::Slerp(BaseLocal[KneeIdx].GetRotation(),  BottomKneeQ, LegW).GetNormalized();
			const FQuat BlendedAnkQ  = FQuat::Slerp(BaseLocal[AnkleIdx].GetRotation(), BottomAnkQ,  LegW).GetNormalized();

			auto ApplyLegWithLift = [&](float LiftDeg)
			{
				// Lift splits: first flex knee backward (raises shin & fin), plus gentle hip extension capped at human <= 25 deg.
				const float HipLiftDeg  = FMath::Min(LiftDeg * 0.35f, 18.f);
				const float KneeLiftDeg = LiftDeg * 0.85f;
				const FQuat HipLiftQ(FVector::RightVector, FMath::DegreesToRadians(HipLiftDeg));
				const FQuat CandHipQ = (BlendedHipQ * HipLiftQ).GetNormalized();
				const FQuat SafeHipQ = ClampHipLocalRotation(BaseLocal[HipIdx].GetRotation(), CandHipQ, Side);
				BoneLocal[HipIdx].SetRotation(SafeHipQ);
				BoneBody[HipIdx] = BoneLocal[HipIdx] * BoneBody[PelvisIdx];

				const float BaseKD = MeasureKneeFlexDeg(BlendedKneeQ);
				const float SafeAddKnee = FMath::Clamp(KneeLiftDeg, 0.f, FMath::Max(0.f, FMath::Max(125.f, BaseKD) - BaseKD));
				const FQuat KneeLiftQ(FVector::RightVector, FMath::DegreesToRadians(SafeAddKnee));
				BoneLocal[KneeIdx].SetRotation((BlendedKneeQ * KneeLiftQ).GetNormalized());
				BoneBody[KneeIdx] = BoneLocal[KneeIdx] * BoneBody[HipIdx];

				BoneLocal[AnkleIdx].SetRotation(BlendedAnkQ);
				BoneBody[AnkleIdx] = BoneLocal[AnkleIdx] * BoneBody[KneeIdx];
			};

			// Probe floor under knee, ankle, fin mid, and fin tip at 0 lift.
			ApplyLegWithLift(0.f);
			const FVector KneeW0   = BodyWorld.TransformPosition(BoneBody[KneeIdx].GetLocation());
			const FVector AnkleW0  = BodyWorld.TransformPosition(BoneBody[AnkleIdx].GetLocation());
			const FVector FinMidW0 = BodyWorld.TransformPosition(BoneBody[AnkleIdx].TransformPosition(FinMidLocal));
			const FVector FinTipW0 = BodyWorld.TransformPosition(BoneBody[AnkleIdx].TransformPosition(FinTipLocal));

			const double FloorKnee   = ProbeStaticFloorZ(World, Swimmer, KneeW0,   BasinFloorZ, ActorLoc.Z, bNearObstacle);
			const double FloorAnkle  = ProbeStaticFloorZ(World, Swimmer, AnkleW0,  BasinFloorZ, ActorLoc.Z, bNearObstacle);
			const double FloorFinMid = ProbeStaticFloorZ(World, Swimmer, FinMidW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);
			const double FloorFinTip = ProbeStaticFloorZ(World, Swimmer, FinTipW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);

			auto LegPenetration = [&]() -> double
			{
				const FVector KW  = BodyWorld.TransformPosition(BoneBody[KneeIdx].GetLocation());
				const FVector AW  = BodyWorld.TransformPosition(BoneBody[AnkleIdx].GetLocation());
				const FVector MW  = BodyWorld.TransformPosition(BoneBody[AnkleIdx].TransformPosition(FinMidLocal));
				const FVector TW  = BodyWorld.TransformPosition(BoneBody[AnkleIdx].TransformPosition(FinTipLocal));
				const double PK = (FloorKnee   + 8.2) - KW.Z;  // 6.0 cm knee radius + 2.2 cm clearance
				const double PA = (FloorAnkle  + 8.0) - AW.Z;  // 5.0 cm ankle radius + 3.0 cm clearance
				const double PM = (FloorFinMid + 6.5) - MW.Z;  // 3.5 cm fin mid + 3.0 cm clearance
				const double PT = (FloorFinTip + 6.0) - TW.Z;  // 3.0 cm fin tip + 3.0 cm clearance
				return FMath::Max(FMath::Max(PK, PA), FMath::Max(PM, PT));
			};

			float TargetLift = 0.f;
			if (LegPenetration() > 0.0)
			{
				float Lo = 0.f, Hi = 90.f;
				for (int32 Iter = 0; Iter < 6; ++Iter)
				{
					const float Mid = 0.5f * (Lo + Hi);
					ApplyLegWithLift(Mid);
					if (LegPenetration() <= 0.0) { Hi = Mid; } else { Lo = Mid; }
				}
				TargetLift = Hi;
			}

			const float LiftRate = (TargetLift > State.LegLiftDeg[Side]) ? 200.f : 90.f;
			State.LegLiftDeg[Side] = FMath::FInterpConstantTo(State.LegLiftDeg[Side], TargetLift, Dt, LiftRate);
			// Smooth hip lift follows State.LegLiftDeg; any instant kerb deficit is absorbed by knee flexion.
			ApplyLegWithLift(State.LegLiftDeg[Side]);
			if (TargetLift > State.LegLiftDeg[Side] + 0.1f)
			{
				const float ExtraKnee = (TargetLift - State.LegLiftDeg[Side]) * 1.15f;
				const float CurKD = MeasureKneeFlexDeg(BoneLocal[KneeIdx].GetRotation());
				const float SafeAdd = FMath::Clamp(ExtraKnee, 0.f, FMath::Max(0.f, FMath::Max(125.f, CurKD) - CurKD));
				BoneLocal[KneeIdx].SetRotation((BoneLocal[KneeIdx].GetRotation() * FQuat(FVector::RightVector, FMath::DegreesToRadians(SafeAdd))).GetNormalized());
				BoneBody[KneeIdx] = BoneLocal[KneeIdx] * BoneBody[HipIdx];
				BoneBody[AnkleIdx] = BoneLocal[AnkleIdx] * BoneBody[KneeIdx];
			}
		}
	}

	// ---- Free arm floor / kerb / trough clearance ----
	{
		const FVector FreeHaW0 = BodyWorld.TransformPosition(BoneBody[FreeHaIdx].GetLocation());
		const FVector FreeElW0 = BodyWorld.TransformPosition(BoneBody[FreeElIdx].GetLocation());
		const double FloorFreeHa = ProbeStaticFloorZ(World, Swimmer, FreeHaW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);
		const double FloorFreeEl = ProbeStaticFloorZ(World, Swimmer, FreeElW0, BasinFloorZ, ActorLoc.Z, bNearObstacle);

		// Hand radius ~4.5 cm + 3.0 cm clearance = 7.5 cm; elbow radius ~5.0 cm + 2.5 cm = 7.5 cm.
		const double NeedHa = (FloorFreeHa + 7.5) - FreeHaW0.Z;
		const double NeedEl = (FloorFreeEl + 7.5) - FreeElW0.Z;
		const float TargetLiftCm = static_cast<float>(FMath::Max(0.0, FMath::Max(NeedHa, NeedEl)));

		const float RateLift = (TargetLiftCm > State.FreeHandLiftCm) ? 160.f : 70.f;
		State.FreeHandLiftCm = FMath::FInterpConstantTo(State.FreeHandLiftCm, TargetLiftCm, Dt, RateLift);
		State.FreeHandLiftCm = FMath::Max(State.FreeHandLiftCm, TargetLiftCm);

		if (State.FreeHandLiftCm > 0.05f)
		{
			FTransform TargetFreeEnd = BoneBody[FreeHaIdx];
			const FVector LiftB = BodyWorld.InverseTransformVectorNoScale(FVector(0.0, 0.0, static_cast<double>(State.FreeHandLiftCm)));
			TargetFreeEnd.AddToTranslation(LiftB);
			const double FreeL1 = (UnrolledBody[FreeElIdx].GetLocation() - UnrolledBody[FreeShIdx].GetLocation()).Size();
			const double FreeL2 = (UnrolledBody[FreeHaIdx].GetLocation() - UnrolledBody[FreeElIdx].GetLocation()).Size();
			const double FreeBaseTwist = ExtractZTwistRadians(BoneBody[FreeElIdx].GetRotation().Inverse() * BoneBody[FreeHaIdx].GetRotation());
			SolveTwoBoneArmIK(FreeShIdx, FreeElIdx, FreeHaIdx, TargetFreeEnd, FreeBaseTwist, FreeL1, FreeL2, 0.f, 45.f, BoneLocal, BoneBody);
		}
	}
}

void FSnorkelerPackContact::RecordBottomPostureMeasurement(
	const ASnorkelerCharacter* Swimmer,
	bool bLeftStick,
	bool bFemale,
	float EffectiveRoll,
	float VisualYawRate,
	const FTransform (&BoneBody)[NumBones],
	const FTransform& BodyWorld,
	const FVector& RealFinTipL,
	const FVector& RealFinTipR,
	float BottomWeight,
	bool bPackShifted,
	const FTransform* SameFrameOffBoneBody)
{
	if (!Swimmer || Swimmer->bSpectator) { return; }
	const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
	if (!MC || !MC->bHasWater || Swimmer->GetSwimState() != ESwimState::Underwater) { return; }
	UWorld* World = Swimmer->GetWorld();
	if (!World) { return; }

	if (GBottomStats.World.Get() != World)
	{
		ResetBottomPostureMeasurement();
		GBottomStats.World = World;
	}
	++GBottomStats.TotalFrames;

	const double BasinFloorZ = MC->WaterBounds.Min.Z;
	const FVector ActorLoc = Swimmer->GetActorLocation();

	const int32 PelvisIdx  = static_cast<int32>(ESnkBodyBone::Pelvis);
	const int32 ChestIdx   = static_cast<int32>(ESnkBodyBone::Chest);
	const int32 HeadIdx    = static_cast<int32>(ESnkBodyBone::Head);
	const int32 ShLIdx     = static_cast<int32>(ESnkBodyBone::ShoulderL);
	const int32 ShRIdx     = static_cast<int32>(ESnkBodyBone::ShoulderR);
	const int32 KneeLIdx   = static_cast<int32>(ESnkBodyBone::KneeL);
	const int32 KneeRIdx   = static_cast<int32>(ESnkBodyBone::KneeR);
	const int32 AnkleLIdx  = static_cast<int32>(ESnkBodyBone::AnkleL);
	const int32 AnkleRIdx  = static_cast<int32>(ESnkBodyBone::AnkleR);
	const int32 StickHaIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandL : ESnkBodyBone::HandR);
	const int32 FreeHaIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandR : ESnkBodyBone::HandL);

	double PelvisR = 0.0, BellyR = 0.0, ChestR = 0.0;
	ComputeTorsoVertRadii(bFemale, EffectiveRoll, PelvisR, BellyR, ChestR);

	const FVector PelvisW = BodyWorld.TransformPosition(BoneBody[PelvisIdx].GetLocation());
	const FVector ChestW  = BodyWorld.TransformPosition(BoneBody[ChestIdx].GetLocation());
	const FVector BellyW  = FMath::Lerp(PelvisW, ChestW, 0.42);
	const FVector MaskW   = BodyWorld.TransformPosition(BoneBody[HeadIdx].TransformPosition(FVector(12.5, 0.0, -1.5)));
	const FVector ShLW    = BodyWorld.TransformPosition(BoneBody[ShLIdx].GetLocation());
	const FVector ShRW    = BodyWorld.TransformPosition(BoneBody[ShRIdx].GetLocation());
	const FVector KneeLW  = BodyWorld.TransformPosition(BoneBody[KneeLIdx].GetLocation());
	const FVector KneeRW  = BodyWorld.TransformPosition(BoneBody[KneeRIdx].GetLocation());
	const FVector AnkleLW = BodyWorld.TransformPosition(BoneBody[AnkleLIdx].GetLocation());
	const FVector AnkleRW = BodyWorld.TransformPosition(BoneBody[AnkleRIdx].GetLocation());
	const FVector FinLW   = BodyWorld.TransformPosition(BoneBody[AnkleLIdx].TransformPosition(RealFinTipL));
	const FVector FinRW   = BodyWorld.TransformPosition(BoneBody[AnkleRIdx].TransformPosition(RealFinTipR));
	const FVector FreeHaW = BodyWorld.TransformPosition(BoneBody[FreeHaIdx].GetLocation());
	const FVector StickHaW= BodyWorld.TransformPosition(BoneBody[StickHaIdx].GetLocation());

	const bool bNearObstacle = HasRaisedFloorObstacleNear(World, Swimmer, ActorLoc, BasinFloorZ);
	auto Probe = [&](const FVector& P) -> double
	{
		return (bNearObstacle && P.Z < BasinFloorZ + 70.0) ? ProbeStaticFloorZ(World, Swimmer, P, BasinFloorZ, ActorLoc.Z, true) : BasinFloorZ;
	};

	const float BellyH   = static_cast<float>(BellyW.Z  - BellyR  - Probe(BellyW));
	const float ChestH   = static_cast<float>(ChestW.Z  - ChestR  - Probe(ChestW));
	const float PelvisH  = static_cast<float>(PelvisW.Z - PelvisR - Probe(PelvisW));
	const float MaskH    = static_cast<float>(MaskW.Z   - Probe(MaskW));
	const float ShLH     = static_cast<float>(ShLW.Z    - 6.5 - Probe(ShLW));
	const float ShRH     = static_cast<float>(ShRW.Z    - 6.5 - Probe(ShRW));
	const float KneeLH   = static_cast<float>(KneeLW.Z  - 6.0 - Probe(KneeLW));
	const float KneeRH   = static_cast<float>(KneeRW.Z  - 6.0 - Probe(KneeRW));
	const float KneeMinH = FMath::Min(KneeLH, KneeRH);
	const float AnkleLH  = static_cast<float>(AnkleLW.Z - 5.0 - Probe(AnkleLW));
	const float AnkleRH  = static_cast<float>(AnkleRW.Z - 5.0 - Probe(AnkleRW));
	const FVector FinMidLW = BodyWorld.TransformPosition(BoneBody[AnkleLIdx].TransformPosition(RealFinTipL * 0.55));
	const FVector FinMidRW = BodyWorld.TransformPosition(BoneBody[AnkleRIdx].TransformPosition(RealFinTipR * 0.55));
	const float FinLH    = static_cast<float>(FMath::Min(FinLW.Z - 2.0 - Probe(FinLW), FinMidLW.Z - 2.5 - Probe(FinMidLW)));
	const float FinRH    = static_cast<float>(FMath::Min(FinRW.Z - 2.0 - Probe(FinRW), FinMidRW.Z - 2.5 - Probe(FinMidRW)));
	const float FreeHaH  = static_cast<float>(FreeHaW.Z - 4.5 - Probe(FreeHaW));
	const float StickHaH = static_cast<float>(StickHaW.Z - 4.5 - Probe(StickHaW));

	auto TrackBody = [&](float H, const TCHAR* Name)
	{
		if (H < GBottomStats.LowestBodyCm)
		{
			GBottomStats.LowestBodyCm = H;
			GBottomStats.LowestBodyPart = Name;
		}
	};
	TrackBody(BellyH,  TEXT("Belly"));
	TrackBody(ChestH,  TEXT("Chest"));
	TrackBody(PelvisH, TEXT("Pelvis"));
	TrackBody(ShLH,    TEXT("ShoulderL"));
	TrackBody(ShRH,    TEXT("ShoulderR"));
	TrackBody(KneeLH,  TEXT("KneeL"));
	TrackBody(KneeRH,  TEXT("KneeR"));
	TrackBody(AnkleLH, TEXT("AnkleL"));
	TrackBody(AnkleRH, TEXT("AnkleR"));
	GBottomStats.LowestMaskCm      = FMath::Min(GBottomStats.LowestMaskCm,      MaskH);
	GBottomStats.LowestFinCm       = FMath::Min(GBottomStats.LowestFinCm,       FMath::Min(FinLH, FinRH));
	GBottomStats.LowestFreeHandCm  = FMath::Min(GBottomStats.LowestFreeHandCm,  FreeHaH);
	if (!Swimmer->bReferee)
	{
		GBottomStats.LowestStickHandCm = FMath::Min(GBottomStats.LowestStickHandCm, StickHaH);
	}

	auto MaybeWorst = [&](float H, const TCHAR* PartName, const FVector& PtW, double ProbedFlr)
	{
		if (GBottomStats.WorstSamples.Num() >= 5 && H >= GBottomStats.WorstSamples.Last().ClearanceCm) { return; }
		FBottomPostureAccumulator::FWorstSample Smp;
		Smp.ClearanceCm   = H;
		Smp.Frame         = static_cast<int64>(GFrameCounter);
		Smp.Swimmer       = Swimmer->GetName();
		Smp.ActorPos      = ActorLoc;
		Smp.SwimState     = FString::Printf(TEXT("%s%s%s"),
			MC->bSnappedToBottom ? TEXT("Snapped") : TEXT("Free"),
			Swimmer->bReferee ? TEXT("_Ref") : TEXT(""),
			MC->bAscendHeld ? TEXT("_Asc") : TEXT(""));
		Smp.PostureWeight = BottomWeight;
		Smp.Part          = PartName;
		Smp.LimbZ         = PtW.Z;
		Smp.ProbedFloorZ  = ProbedFlr;
		Smp.DirectFloorZ  = ProbeFloorDirectUnderLimb(World, Swimmer, PtW, BasinFloorZ);
		Smp.ProbeHit      = ProbeHitNameAt(World, Swimmer, PtW, BasinFloorZ, ActorLoc.Z);
		GBottomStats.ConsiderWorst(Smp);
	};
	MaybeWorst(BellyH,  TEXT("Belly"),     BellyW,  Probe(BellyW));
	MaybeWorst(ChestH,  TEXT("Chest"),     ChestW,  Probe(ChestW));
	MaybeWorst(PelvisH, TEXT("Pelvis"),    PelvisW, Probe(PelvisW));
	MaybeWorst(ShLH,    TEXT("ShoulderL"), ShLW,    Probe(ShLW));
	MaybeWorst(ShRH,    TEXT("ShoulderR"), ShRW,    Probe(ShRW));
	MaybeWorst(KneeLH,  TEXT("KneeL"),     KneeLW,  Probe(KneeLW));
	MaybeWorst(KneeRH,  TEXT("KneeR"),     KneeRW,  Probe(KneeRW));
	MaybeWorst(AnkleLH, TEXT("AnkleL"),    AnkleLW, Probe(AnkleLW));
	MaybeWorst(AnkleRH, TEXT("AnkleR"),    AnkleRW, Probe(AnkleRW));
	MaybeWorst(MaskH,   TEXT("Mask"),      MaskW,   Probe(MaskW));
	MaybeWorst(FinLH,   TEXT("FinL"),      FinLW,   Probe(FinLW));
	MaybeWorst(FinRH,   TEXT("FinR"),      FinRW,   Probe(FinRW));
	MaybeWorst(FreeHaH, TEXT("FreeHand"),  FreeHaW, Probe(FreeHaW));
	if (!Swimmer->bReferee)
	{
		MaybeWorst(StickHaH, TEXT("StickHand"), StickHaW, Probe(StickHaW));
	}

	if (SameFrameOffBoneBody)
	{
		GBottomStats.bHasSameFrameOff = true;
		const FVector OffPelvisW = BodyWorld.TransformPosition(SameFrameOffBoneBody[PelvisIdx].GetLocation());
		const FVector OffChestW  = BodyWorld.TransformPosition(SameFrameOffBoneBody[ChestIdx].GetLocation());
		const FVector OffBellyW  = FMath::Lerp(OffPelvisW, OffChestW, 0.42);
		const FVector OffMaskW   = BodyWorld.TransformPosition(SameFrameOffBoneBody[HeadIdx].TransformPosition(FVector(12.5, 0.0, -1.5)));
		const FVector OffShLW    = BodyWorld.TransformPosition(SameFrameOffBoneBody[ShLIdx].GetLocation());
		const FVector OffShRW    = BodyWorld.TransformPosition(SameFrameOffBoneBody[ShRIdx].GetLocation());
		const FVector OffKneeLW  = BodyWorld.TransformPosition(SameFrameOffBoneBody[KneeLIdx].GetLocation());
		const FVector OffKneeRW  = BodyWorld.TransformPosition(SameFrameOffBoneBody[KneeRIdx].GetLocation());
		const FVector OffAnkleLW = BodyWorld.TransformPosition(SameFrameOffBoneBody[AnkleLIdx].GetLocation());
		const FVector OffAnkleRW = BodyWorld.TransformPosition(SameFrameOffBoneBody[AnkleRIdx].GetLocation());
		const FVector OffFinLW   = BodyWorld.TransformPosition(SameFrameOffBoneBody[AnkleLIdx].TransformPosition(RealFinTipL));
		const FVector OffFinRW   = BodyWorld.TransformPosition(SameFrameOffBoneBody[AnkleRIdx].TransformPosition(RealFinTipR));
		const FVector OffFinMidLW= BodyWorld.TransformPosition(SameFrameOffBoneBody[AnkleLIdx].TransformPosition(RealFinTipL * 0.55));
		const FVector OffFinMidRW= BodyWorld.TransformPosition(SameFrameOffBoneBody[AnkleRIdx].TransformPosition(RealFinTipR * 0.55));
		const FVector OffFreeHaW = BodyWorld.TransformPosition(SameFrameOffBoneBody[FreeHaIdx].GetLocation());
		const FVector OffStickHaW= BodyWorld.TransformPosition(SameFrameOffBoneBody[StickHaIdx].GetLocation());

		const float OffBellyH   = static_cast<float>(OffBellyW.Z  - BellyR  - Probe(OffBellyW));
		const float OffChestH   = static_cast<float>(OffChestW.Z  - ChestR  - Probe(OffChestW));
		const float OffPelvisH  = static_cast<float>(OffPelvisW.Z - PelvisR - Probe(OffPelvisW));
		const float OffMaskH    = static_cast<float>(OffMaskW.Z   - Probe(OffMaskW));
		const float OffShLH     = static_cast<float>(OffShLW.Z    - 6.5 - Probe(OffShLW));
		const float OffShRH     = static_cast<float>(OffShRW.Z    - 6.5 - Probe(OffShRW));
		const float OffKneeLH   = static_cast<float>(OffKneeLW.Z  - 6.0 - Probe(OffKneeLW));
		const float OffKneeRH   = static_cast<float>(OffKneeRW.Z  - 6.0 - Probe(OffKneeRW));
		const float OffAnkleLH  = static_cast<float>(OffAnkleLW.Z - 5.0 - Probe(OffAnkleLW));
		const float OffAnkleRH  = static_cast<float>(OffAnkleRW.Z - 5.0 - Probe(OffAnkleRW));
		const float OffFinLH    = static_cast<float>(FMath::Min(OffFinLW.Z - 2.0 - Probe(OffFinLW), OffFinMidLW.Z - 2.5 - Probe(OffFinMidLW)));
		const float OffFinRH    = static_cast<float>(FMath::Min(OffFinRW.Z - 2.0 - Probe(OffFinRW), OffFinMidRW.Z - 2.5 - Probe(OffFinMidRW)));
		const float OffFreeHaH  = static_cast<float>(OffFreeHaW.Z - 4.5 - Probe(OffFreeHaW));
		const float OffStickHaH = static_cast<float>(OffStickHaW.Z - 4.5 - Probe(OffStickHaW));

		auto TrackOff = [&](float OffH, float OnH, const TCHAR* Name, bool bIsBody)
		{
			if (bIsBody && OffH < GBottomStats.OffLowestBodyCm)
			{
				GBottomStats.OffLowestBodyCm = OffH;
				GBottomStats.OffLowestBodyPart = Name;
			}
			if (OnH < 0.f && OnH < OffH)
			{
				const float Worse = OffH - OnH;
				if (Worse > GBottomStats.MaxWorseBelowFloorCm)
				{
					GBottomStats.MaxWorseBelowFloorCm = Worse;
					GBottomStats.MaxWorsePart = Name;
				}
			}
		};
		TrackOff(OffBellyH,  BellyH,  TEXT("Belly"),     true);
		TrackOff(OffChestH,  ChestH,  TEXT("Chest"),     true);
		TrackOff(OffPelvisH, PelvisH, TEXT("Pelvis"),    true);
		TrackOff(OffShLH,    ShLH,    TEXT("ShoulderL"), true);
		TrackOff(OffShRH,    ShRH,    TEXT("ShoulderR"), true);
		TrackOff(OffKneeLH,  KneeLH,  TEXT("KneeL"),     true);
		TrackOff(OffKneeRH,  KneeRH,  TEXT("KneeR"),     true);
		TrackOff(OffAnkleLH, AnkleLH, TEXT("AnkleL"),    true);
		TrackOff(OffAnkleRH, AnkleRH, TEXT("AnkleR"),    true);
		TrackOff(OffMaskH,   MaskH,   TEXT("Mask"),      false);
		TrackOff(FMath::Min(OffFinLH, OffFinRH), FMath::Min(FinLH, FinRH), TEXT("Fin"), false);
		TrackOff(OffFreeHaH, FreeHaH, TEXT("FreeHand"),  false);
		GBottomStats.OffLowestMaskCm     = FMath::Min(GBottomStats.OffLowestMaskCm,     OffMaskH);
		GBottomStats.OffLowestFinCm      = FMath::Min(GBottomStats.OffLowestFinCm,      FMath::Min(OffFinLH, OffFinRH));
		GBottomStats.OffLowestFreeHandCm = FMath::Min(GBottomStats.OffLowestFreeHandCm, OffFreeHaH);
		if (!Swimmer->bReferee)
		{
			TrackOff(OffStickHaH, StickHaH, TEXT("StickHand"), false);
			GBottomStats.OffLowestStickHandCm = FMath::Min(GBottomStats.OffLowestStickHandCm, OffStickHaH);
		}
	}

	// Settled-on-bottom bucket stats (for players, excluding referees/ascending).
	const double ActorFloor = Probe(ActorLoc);
	const bool bSettled = !Swimmer->bReferee && !MC->bAscendHeld && Swimmer->GetVelocity().Z <= 20.0
		&& (MC->bSnappedToBottom || (ActorLoc.Z - ActorFloor <= 50.0));
	if (bSettled)
	{
		GBottomStats.AllBottom.Belly.Add(BellyH);
		GBottomStats.AllBottom.Chest.Add(ChestH);
		GBottomStats.AllBottom.Knee.Add(KneeMinH);

		const float Speed2D = static_cast<float>(Swimmer->GetVelocity().Size2D());
		const bool bCarrying = Swimmer->CarriedPuck.IsValid();
		if (Speed2D < 30.f && !bCarrying)
		{
			GBottomStats.Rest.Belly.Add(BellyH);
			GBottomStats.Rest.Chest.Add(ChestH);
			GBottomStats.Rest.Knee.Add(KneeMinH);
		}
		else if (bCarrying)
		{
			const bool bTurning = FMath::Abs(VisualYawRate) >= 35.f || FMath::Abs(EffectiveRoll) >= 10.f;
			FBottomBucketStats& B = bTurning ? GBottomStats.CarryTurn : GBottomStats.CarryStraight;
			B.Belly.Add(BellyH);
			B.Chest.Add(ChestH);
			B.Knee.Add(KneeMinH);
			if (!bTurning)
			{
				const bool bFlatTile = FMath::Abs(Probe(BellyW) - BasinFloorZ) < 1.0 && FMath::Abs(Probe(ChestW) - BasinFloorZ) < 1.0;
				FBottomBucketStats& Sub = bPackShifted ? GBottomStats.CarryStrInPack
					: (BottomWeight < 0.85f ? GBottomStats.CarryStrSettling
					: ((FMath::Abs(EffectiveRoll) >= 10.f || !bFlatTile) ? GBottomStats.CarryStrBankOrKerb
					: GBottomStats.CarryStrSoloSettled));
				Sub.Belly.Add(BellyH);
				Sub.Chest.Add(ChestH);
				Sub.Knee.Add(KneeMinH);
			}
		}
	}
}

void FSnorkelerPackContact::EnforceBottomFloorClearance(
	const ASnorkelerCharacter* Swimmer,
	bool bLeftStick,
	bool bFemale,
	float EffectiveRoll,
	const FTransform (&UnrolledBody)[NumBones],
	FTransform (&BoneLocal)[NumBones],
	FTransform (&BoneBody)[NumBones],
	const FTransform& BodyWorld,
	const FVector& RealFinTipL,
	const FVector& RealFinTipR)
{
	if (!Swimmer || Swimmer->bSpectator) { return; }
	const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
	if (!MC || !MC->bHasWater || Swimmer->GetSwimState() != ESwimState::Underwater) { return; }
	const double BasinFloorZ = MC->WaterBounds.Min.Z;
	const FVector ActorLoc = Swimmer->GetActorLocation();
	if (ActorLoc.Z > BasinFloorZ + 115.0) { return; }
	const UWorld* World = Swimmer->GetWorld();

	const int32 PelvisIdx  = static_cast<int32>(ESnkBodyBone::Pelvis);
	const int32 ChestIdx   = static_cast<int32>(ESnkBodyBone::Chest);
	const int32 NeckIdx    = static_cast<int32>(ESnkBodyBone::Neck);
	const int32 HeadIdx    = static_cast<int32>(ESnkBodyBone::Head);
	const int32 ShLIdx     = static_cast<int32>(ESnkBodyBone::ShoulderL);
	const int32 ShRIdx     = static_cast<int32>(ESnkBodyBone::ShoulderR);
	const int32 StickShIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR);
	const int32 StickElIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowL    : ESnkBodyBone::ElbowR);
	const int32 StickHaIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandL     : ESnkBodyBone::HandR);
	const int32 FreeShIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderR : ESnkBodyBone::ShoulderL);
	const int32 FreeElIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowR    : ESnkBodyBone::ElbowL);
	const int32 FreeHaIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandR     : ESnkBodyBone::HandL);

	const bool bNearObstacle = HasRaisedFloorObstacleNear(World, Swimmer, ActorLoc, BasinFloorZ);
	auto Probe = [&](const FVector& P) -> double
	{
		return (bNearObstacle && P.Z < BasinFloorZ + 70.0) ? ProbeStaticFloorZ(World, Swimmer, P, BasinFloorZ, ActorLoc.Z, true) : BasinFloorZ;
	};

	double PelvisR = 0.0, BellyR = 0.0, ChestR = 0.0;
	ComputeTorsoVertRadii(bFemale, EffectiveRoll, PelvisR, BellyR, ChestR);

	// 1. Torso & shoulders clearance
	const FVector PelvisW = BodyWorld.TransformPosition(BoneBody[PelvisIdx].GetLocation());
	const FVector ChestW  = BodyWorld.TransformPosition(BoneBody[ChestIdx].GetLocation());
	const FVector BellyW  = FMath::Lerp(PelvisW, ChestW, 0.42);
	const FVector ShLW    = BodyWorld.TransformPosition(BoneBody[ShLIdx].GetLocation());
	const FVector ShRW    = BodyWorld.TransformPosition(BoneBody[ShRIdx].GetLocation());

	double TorsoPen = 0.0;
	TorsoPen = FMath::Max(TorsoPen, (Probe(PelvisW) + PelvisR + 1.5) - PelvisW.Z);
	TorsoPen = FMath::Max(TorsoPen, (Probe(BellyW)  + BellyR  + 1.5) - BellyW.Z);
	TorsoPen = FMath::Max(TorsoPen, (Probe(ChestW)  + ChestR  + 1.5) - ChestW.Z);
	TorsoPen = FMath::Max(TorsoPen, (Probe(ShLW)    + 8.0)           - ShLW.Z);
	TorsoPen = FMath::Max(TorsoPen, (Probe(ShRW)    + 8.0)           - ShRW.Z);

	if (TorsoPen > 0.05)
	{
		double Lift = FMath::Min(TorsoPen, 35.0);
		const FVector UpDirB = BodyWorld.InverseTransformVectorNoScale(FVector(0.0, 0.0, 1.0));
		const double BaseTwist = ExtractZTwistRadians(BoneBody[StickElIdx].GetRotation().Inverse() * BoneBody[StickHaIdx].GetRotation());
		float BaseWD = 0.f, BaseED = 0.f;
		MeasureArmBends(BoneBody, StickShIdx, StickElIdx, StickHaIdx, BaseWD, BaseED);
		const float MaxWD = FMath::Max(45.f, BaseWD);
		const float MaxED = FMath::Max(130.f, BaseED);
		const double L1 = (UnrolledBody[StickElIdx].GetLocation() - UnrolledBody[StickShIdx].GetLocation()).Size();
		const double L2 = (UnrolledBody[StickHaIdx].GetLocation() - UnrolledBody[StickElIdx].GetLocation()).Size();
		if (!Swimmer->bReferee)
		{
			const FVector ShB = BoneBody[StickShIdx].GetLocation();
			FVector BestPole;
			if (!EvaluateStickArmFeasible(ShB + UpDirB * Lift, UnrolledBody[StickHaIdx], L1, L2, MaxWD, MaxED, BestPole))
			{
				double Lo = 0.0, Hi = Lift;
				for (int32 Iter = 0; Iter < 6; ++Iter)
				{
					const double Mid = 0.5 * (Lo + Hi);
					if (EvaluateStickArmFeasible(ShB + UpDirB * Mid, UnrolledBody[StickHaIdx], L1, L2, MaxWD, MaxED, BestPole)) { Lo = Mid; } else { Hi = Mid; }
				}
				Lift = Lo;
			}
		}
		if (Lift > 0.02)
		{
			BoneBody[PelvisIdx].AddToTranslation(UpDirB * Lift);
			BoneLocal[PelvisIdx].SetLocation(BoneBody[PelvisIdx].GetLocation());
			for (int32 b = PelvisIdx + 1; b < NumBones; ++b)
			{
				BoneBody[b] = BoneLocal[b] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(b)];
			}
			if (!Swimmer->bReferee)
			{
				SolveTwoBoneArmIK(StickShIdx, StickElIdx, StickHaIdx, UnrolledBody[StickHaIdx],
					BaseTwist, L1, L2, 0.f, MaxWD, BoneLocal, BoneBody);
			}
		}
	}

	// 2. Mask clearance
	const FVector MaskLocal(12.5, 0.0, -1.5);
	const FVector MaskW = BodyWorld.TransformPosition(BoneBody[HeadIdx].TransformPosition(MaskLocal));
	const double MaskFloor = Probe(MaskW);
	if (MaskW.Z < MaskFloor + 2.5)
	{
		const FQuat BaseNeckQ = BoneLocal[NeckIdx].GetRotation();
		const FQuat BaseHeadQ = BoneLocal[HeadIdx].GetRotation();
		float Lo = 0.f, Hi = 45.f;
		for (int32 Iter = 0; Iter < 5; ++Iter)
		{
			const float Mid = 0.5f * (Lo + Hi);
			BoneLocal[NeckIdx].SetRotation((BaseNeckQ * FQuat(FVector::RightVector, -FMath::DegreesToRadians(Mid * 0.45f))).GetNormalized());
			BoneBody[NeckIdx] = BoneLocal[NeckIdx] * BoneBody[ChestIdx];
			BoneLocal[HeadIdx].SetRotation((BaseHeadQ * FQuat(FVector::RightVector, -FMath::DegreesToRadians(Mid * 0.55f))).GetNormalized());
			BoneBody[HeadIdx] = BoneLocal[HeadIdx] * BoneBody[NeckIdx];
			if (BodyWorld.TransformPosition(BoneBody[HeadIdx].TransformPosition(MaskLocal)).Z >= MaskFloor + 2.5) { Hi = Mid; } else { Lo = Mid; }
		}
		BoneLocal[NeckIdx].SetRotation((BaseNeckQ * FQuat(FVector::RightVector, -FMath::DegreesToRadians(Hi * 0.45f))).GetNormalized());
		BoneBody[NeckIdx] = BoneLocal[NeckIdx] * BoneBody[ChestIdx];
		BoneLocal[HeadIdx].SetRotation((BaseHeadQ * FQuat(FVector::RightVector, -FMath::DegreesToRadians(Hi * 0.55f))).GetNormalized());
		BoneBody[HeadIdx] = BoneLocal[HeadIdx] * BoneBody[NeckIdx];
	}

	// 3. Free hand clearance (and referee leading hand, which holds no stick)
	auto LiftHandClear = [&](int32 ShIdx, int32 ElIdx, int32 HaIdx, bool bPullBackSlightly)
	{
		const FVector HaW  = BodyWorld.TransformPosition(BoneBody[HaIdx].GetLocation());
		const FVector ElW  = BodyWorld.TransformPosition(BoneBody[ElIdx].GetLocation());
		const FVector TipW = HaW + (HaW - ElW).GetSafeNormal() * 10.0;
		const double Flr   = FMath::Max(Probe(HaW), Probe(TipW));
		const double MinZ  = FMath::Min(HaW.Z - 6.0, TipW.Z - 3.5);
		if (MinZ < Flr)
		{
			const double Lift = (Flr - MinZ) + 1.0;
			FTransform TargetEnd = BoneBody[HaIdx];
			TargetEnd.AddToTranslation(BodyWorld.InverseTransformVectorNoScale(FVector(0.0, 0.0, Lift)));
			if (bPullBackSlightly)
			{
				const FVector ShB = BoneBody[ShIdx].GetLocation();
				const FVector ToHand = TargetEnd.GetLocation() - ShB;
				const double Dist = ToHand.Size();
				if (Dist > 25.0)
				{
					TargetEnd.SetLocation(ShB + ToHand.GetSafeNormal() * FMath::Min(Dist - 8.0, Dist * 0.86));
				}
			}
			const double L1 = (UnrolledBody[ElIdx].GetLocation() - UnrolledBody[ShIdx].GetLocation()).Size();
			const double L2 = (UnrolledBody[HaIdx].GetLocation() - UnrolledBody[ElIdx].GetLocation()).Size();
			const double BaseTwist = ExtractZTwistRadians(BoneBody[ElIdx].GetRotation().Inverse() * BoneBody[HaIdx].GetRotation());
			SolveTwoBoneArmIK(ShIdx, ElIdx, HaIdx, TargetEnd, BaseTwist, L1, L2, 0.f, 45.f, BoneLocal, BoneBody);
		}
	};
	LiftHandClear(FreeShIdx, FreeElIdx, FreeHaIdx, false);
	if (Swimmer->bReferee)
	{
		LiftHandClear(StickShIdx, StickElIdx, StickHaIdx, true);
	}

	// 4. Legs & fins clearance
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const int32 HipIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
		const int32 KneeIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
		const int32 AnkleIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);
		const FVector& TipLocal = (Side == 0) ? RealFinTipL : RealFinTipR;
		const FVector MidLocal  = TipLocal * 0.55;

		auto LegPen = [&]() -> double
		{
			const FVector KW = BodyWorld.TransformPosition(BoneBody[KneeIdx].GetLocation());
			const FVector AW = BodyWorld.TransformPosition(BoneBody[AnkleIdx].GetLocation());
			const FVector MW = BodyWorld.TransformPosition(BoneBody[AnkleIdx].TransformPosition(MidLocal));
			const FVector TW = BodyWorld.TransformPosition(BoneBody[AnkleIdx].TransformPosition(TipLocal));
			double P = 0.0;
			P = FMath::Max(P, (Probe(KW) + 7.0) - KW.Z);
			P = FMath::Max(P, (Probe(AW) + 6.5) - AW.Z);
			P = FMath::Max(P, (Probe(MW) + 4.5) - MW.Z);
			P = FMath::Max(P, (Probe(TW) + 4.0) - TW.Z);
			return P;
		};

		if (LegPen() > 0.05)
		{
			const FQuat BaseHipQ  = BoneLocal[HipIdx].GetRotation();
			const FQuat BaseKneeQ = BoneLocal[KneeIdx].GetRotation();
			const float BaseKD = MeasureKneeFlexDeg(BaseKneeQ);
			const float MaxAddK = FMath::Max(0.f, FMath::Max(125.f, BaseKD) - BaseKD);
			auto TryLift = [&](float Deg)
			{
				const FQuat CandHip = (BaseHipQ * FQuat(FVector::RightVector, FMath::DegreesToRadians(FMath::Min(Deg * 0.12f, 5.5f)))).GetNormalized();
				BoneLocal[HipIdx].SetRotation(ClampHipLocalRotation(BaseHipQ, CandHip, Side));
				BoneBody[HipIdx] = BoneLocal[HipIdx] * BoneBody[PelvisIdx];
				const float AddK = FMath::Clamp(Deg * 0.90f, 0.f, MaxAddK);
				BoneLocal[KneeIdx].SetRotation((BaseKneeQ * FQuat(FVector::RightVector, FMath::DegreesToRadians(AddK))).GetNormalized());
				BoneBody[KneeIdx] = BoneLocal[KneeIdx] * BoneBody[HipIdx];
				BoneBody[AnkleIdx] = BoneLocal[AnkleIdx] * BoneBody[KneeIdx];
			};
			float Lo = 0.f, Hi = 110.f;
			for (int32 Iter = 0; Iter < 6; ++Iter)
			{
				const float Mid = 0.5f * (Lo + Hi);
				TryLift(Mid);
				if (LegPen() <= 0.0) { Hi = Mid; } else { Lo = Mid; }
			}
			TryLift(Hi);
		}
	}
}

// ===========================================================================
// Job 3: Visual-only Dive & Surfacing Posture Layer
// ===========================================================================
namespace
{
	struct FDiveSurfaceAccumulator
	{
		int64 ActiveFrames = 0;
		int32 DiveCount = 0;
		int32 SurfaceCount = 0;
		int32 InterruptedDiveCount = 0;
		float MaxHipFlexDeg = 0.f;
		float MaxHipExtDeg = 0.f;
		float MaxKneeDeg = 0.f;
		float MaxSpineDeg = 0.f;
		float MaxJointSpeedDegPerSec = 0.f;
		FString MaxJointSpeedName;
		float LowestBodyZCm = 1e9f;
		float HighestBodyZCm = -1e9f;
		float HighestAboveWaterCm = -1e9f;
		float LowestAboveFloorCm = 1e9f;
		FString LowestPartName;
		int64 LowestFrame = 0;
		FString LowestSwimmer;
		float LowestActorZCm = 0.f;
		float LowestDirectFloorZCm = 0.f;
		float LowestOffSameFrameZCm = 0.f;
		float MaxWorseBelowFloorCm = 0.f;
		FString MaxWorsePartName;
		float PeakHipFlexInFirst035s = 0.f;
		int32 FramesFinAboveWater = 0;
		float MaxDrawnPelvisVzCmPerSec = 0.f;
		float MaxOffPelvisVzCmPerSec = 0.f;
		float MaxCapsuleVzCmPerSec = 0.f;
		float MaxRisePelvisLiftCm = 0.f;
	};
	FDiveSurfaceAccumulator GDiveStats;
}

bool FSnorkelerPackContact::IsDiveSurfacingEnabled()
{
	return CVarSnorkelerDiveSurfacing.GetValueOnGameThread() != 0;
}

bool FSnorkelerPackContact::IsDiveSurfacingLogEnabled()
{
	return CVarSnorkelerDiveSurfacingLog.GetValueOnGameThread() != 0;
}

void FSnorkelerPackContact::ResetDiveSurfacingMeasurement()
{
	GDiveStats = FDiveSurfaceAccumulator();
}

void FSnorkelerPackContact::DumpDiveSurfacingMeasurement(const TCHAR* Reason)
{
	UE_LOG(LogTemp, Display,
		TEXT("[DiveSurfaceSummary] reason=%s active_frames=%lld dives=%d surfaces=%d interrupted_dives=%d max_hip_flex_deg=%.2f (first_035s=%.2f) max_hip_ext_deg=%.2f max_knee_deg=%.2f max_spine_deg=%.2f max_joint_speed_deg_s=%.1f(%s) lowest_body_z=%.2f highest_body_z=%.2f highest_above_water_cm=%.2f fin_above_water_frames=%d lowest_above_floor_cm=%.2f"),
		Reason ? Reason : TEXT("dump"),
		GDiveStats.ActiveFrames,
		GDiveStats.DiveCount,
		GDiveStats.SurfaceCount,
		GDiveStats.InterruptedDiveCount,
		GDiveStats.MaxHipFlexDeg,
		GDiveStats.PeakHipFlexInFirst035s,
		GDiveStats.MaxHipExtDeg,
		GDiveStats.MaxKneeDeg,
		GDiveStats.MaxSpineDeg,
		GDiveStats.MaxJointSpeedDegPerSec,
		GDiveStats.MaxJointSpeedName.IsEmpty() ? TEXT("None") : *GDiveStats.MaxJointSpeedName,
		GDiveStats.LowestBodyZCm < 1e8f ? GDiveStats.LowestBodyZCm : 0.f,
		GDiveStats.HighestBodyZCm > -1e8f ? GDiveStats.HighestBodyZCm : 0.f,
		GDiveStats.HighestAboveWaterCm > -1e8f ? GDiveStats.HighestAboveWaterCm : 0.f,
		GDiveStats.FramesFinAboveWater,
		GDiveStats.LowestAboveFloorCm < 1e8f ? GDiveStats.LowestAboveFloorCm : 0.f);
	if (GDiveStats.LowestBodyZCm < 1e8f)
	{
		UE_LOG(LogTemp, Display,
			TEXT("[DiveSurfaceLowestDetail] part=%s frame=%lld swimmer=%s actor_z=%.2f on_z=%.2f off_same_frame_z=%.2f direct_floor_z=%.2f on_clr=%.2f off_clr=%.2f max_worse_below_floor_cm=%.2f(%s)"),
			*GDiveStats.LowestPartName,
			GDiveStats.LowestFrame,
			*GDiveStats.LowestSwimmer,
			GDiveStats.LowestActorZCm,
			GDiveStats.LowestBodyZCm,
			GDiveStats.LowestOffSameFrameZCm,
			GDiveStats.LowestDirectFloorZCm,
			GDiveStats.LowestBodyZCm - GDiveStats.LowestDirectFloorZCm,
			GDiveStats.LowestOffSameFrameZCm - GDiveStats.LowestDirectFloorZCm,
			GDiveStats.MaxWorseBelowFloorCm,
			GDiveStats.MaxWorsePartName.IsEmpty() ? TEXT("None") : *GDiveStats.MaxWorsePartName);
	}
	UE_LOG(LogTemp, Display,
		TEXT("[RisePelvisSpeed] reason=%s max_drawn_pelvis_vz=%.1f max_off_pelvis_vz=%.1f max_capsule_vz=%.1f max_rise_lift_cm=%.2f"),
		Reason ? Reason : TEXT("dump"),
		GDiveStats.MaxDrawnPelvisVzCmPerSec,
		GDiveStats.MaxOffPelvisVzCmPerSec,
		GDiveStats.MaxCapsuleVzCmPerSec,
		GDiveStats.MaxRisePelvisLiftCm);
}

void FSnorkelerPackContact::ApplyDiveSurfacingPosture(
	const ASnorkelerCharacter* Swimmer,
	bool bLeftStick,
	bool bHoldSignalPose,
	float CurrentTiltDeg,
	float PoseDt,
	const FTransform* UnrolledBody,
	FTransform* BoneLocal,
	FTransform* BoneBody,
	const FTransform& BodyWorld,
	const FVector& RealFinTipL,
	const FVector& RealFinTipR,
	FSnkDiveSurfaceState& State)
{
	if (!Swimmer || bHoldSignalPose || Swimmer->IsFirstPerson())
	{
		State.Reset();
		return;
	}
	const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
	if (!MC || !MC->bHasWater)
	{
		State.Reset();
		return;
	}

	const float Dt = FMath::Clamp(PoseDt, 1e-4f, 0.08f);
	const ESwimState SwimState = MC->GetSwimState();
	const uint8 StateU8 = static_cast<uint8>(SwimState);
	const FVector ActorLoc = Swimmer->GetActorLocation();
	const FVector Vel = Swimmer->GetVelocity();
	const double WaterZ = MC->WaterBounds.Max.Z;
	const double BasinFloorZ = MC->WaterBounds.Min.Z;
	const float DepthCm = static_cast<float>(WaterZ - ActorLoc.Z);
	const float FloorClrCm = static_cast<float>(ActorLoc.Z - BasinFloorZ);

	if (!State.bInitialized)
	{
		State.PrevSwimState = StateU8;
		State.PrevActorLoc = ActorLoc;
		State.bInitialized = true;
		return;
	}

	const bool bTeleported = FVector::DistSquared(ActorLoc, State.PrevActorLoc) > 250.0 * 250.0;
	State.PrevActorLoc = ActorLoc;
	if (bTeleported || SwimState == ESwimState::None)
	{
		State.Reset();
		State.PrevSwimState = StateU8;
		State.PrevActorLoc = ActorLoc;
		State.bInitialized = true;
		return;
	}

	const ESwimState PrevState = static_cast<ESwimState>(State.PrevSwimState);
	const bool bLog = (CVarSnorkelerDiveSurfacingLog.GetValueOnGameThread() != 0);

	// Track submerged duration (matches SnorkelerWaterAudio: SnorkelClearMinSubmerged = 1.0 s)
	if (SwimState == ESwimState::Underwater)
	{
		State.SubmergedTime += Dt;
	}

	// Detect state transitions (start dive / start surfacing / cancel dive / immediate re-dive)
	if (PrevState == ESwimState::Surface && SwimState == ESwimState::Underwater)
	{
		State.DiveElapsed = 0.f;
		State.DolphinPhase = 0.f;
		State.SurfaceElapsed = -1.f;
		State.SurfaceClearStrength = 0.f;
		if (bLog) { ++GDiveStats.DiveCount; }
	}
	else if (PrevState == ESwimState::Underwater && SwimState == ESwimState::Surface)
	{
		if (State.DiveElapsed >= 0.f && State.DiveElapsed < 1.10f)
		{
			if (bLog) { ++GDiveStats.InterruptedDiveCount; }
		}
		State.DiveElapsed = -1.f;
		const USnorkelerWaterAudioComponent* WaterAudio = Swimmer->FindComponentByClass<USnorkelerWaterAudioComponent>();
		const float ClearMinSubmerged = WaterAudio
			? WaterAudio->SnorkelClearMinSubmerged
			: GetDefault<USnorkelerWaterAudioComponent>()->SnorkelClearMinSubmerged;
		State.SurfaceClearStrength = (State.SubmergedTime >= ClearMinSubmerged)
			? FMath::Clamp(0.55f + 0.45f * State.SubmergedTime / 4.f, 0.f, 1.f)
			: 0.f;
		State.SurfaceElapsed = (State.SubmergedTime >= 0.35f) ? 0.f : -1.f;
		if (bLog) { ++GDiveStats.SurfaceCount; }
	}

	if (SwimState != ESwimState::Underwater)
	{
		State.SubmergedTime = 0.f;
	}
	State.PrevSwimState = StateU8;

	// Advance active dive timer; interrupt cleanly if ascending, snapped to bottom, or finished
	bool bDiveActive = false;
	if (State.DiveElapsed >= 0.f && SwimState == ESwimState::Underwater)
	{
		const bool bCancelledByAscent = (State.DiveElapsed > 0.12f) && (MC->bAscendHeld || Vel.Z > 15.f);
		const bool bReachedBottom = MC->bSnappedToBottom || (FloorClrCm < 55.f && Vel.Z > -35.f);
		if (bCancelledByAscent)
		{
			if (State.DiveElapsed < 1.10f && bLog) { ++GDiveStats.InterruptedDiveCount; }
			State.DiveElapsed = -1.f;
		}
		else if (bReachedBottom || State.DiveElapsed > 1.40f)
		{
			State.DiveElapsed = -1.f;
		}
		else
		{
			State.DiveElapsed += Dt;
			bDiveActive = true;
		}
	}
	else
	{
		State.DiveElapsed = -1.f;
	}

	// Advance active surfacing float timer (head back through snorkel clear -> settle into prone float)
	bool bSurfaceFloatActive = false;
	if (State.SurfaceElapsed >= 0.f && SwimState == ESwimState::Surface)
	{
		State.SurfaceElapsed += Dt;
		if (State.SurfaceElapsed <= 1.10f)
		{
			bSurfaceFloatActive = true;
		}
		else
		{
			State.SurfaceElapsed = -1.f;
		}
	}
	else
	{
		State.SurfaceElapsed = -1.f;
	}

	// Detect underwater surfacing ascent (look up on the way) and near-floor rise (fin clearance)
	const bool bAscendingToSurface = (SwimState == ESwimState::Underwater)
		&& !bDiveActive
		&& (Vel.Z > 28.f)
		&& (MC->bAscendHeld || DepthCm < 190.f);
	const bool bNearFloorRise = (SwimState == ESwimState::Underwater)
		&& !bDiveActive
		&& (MC->bAscendHeld || Vel.Z > 1.f)
		&& (FloorClrCm < 145.f);

	// Probe each base fin tip independently against the floor during near-floor rise;
	// only correct a fin while it would actually be under the tile, gone by FloorClrCm >= 145 cm.
	float RiseDeficitL = 0.f;
	float RiseDeficitR = 0.f;
	const float RiseHeightFade = bNearFloorRise ? FMath::Clamp((145.f - FloorClrCm) / 30.f, 0.f, 1.f) : 0.f;
	if (bNearFloorRise && RiseHeightFade > 0.f)
	{
		const FVector FinLW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleL)].TransformPosition(RealFinTipL));
		const FVector FinRW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)].TransformPosition(RealFinTipR));
		const double FloorZL = ProbeStaticFloorZ(Swimmer->GetWorld(), Swimmer, FinLW, BasinFloorZ, ActorLoc.Z);
		const double FloorZR = ProbeStaticFloorZ(Swimmer->GetWorld(), Swimmer, FinRW, BasinFloorZ, ActorLoc.Z);
		RiseDeficitL = static_cast<float>((FloorZL + 1.0) - FinLW.Z);
		RiseDeficitR = static_cast<float>((FloorZR + 1.0) - FinRW.Z);
	}

	// Smooth weights
	const float TargetDiveW = bDiveActive
		? FMath::Clamp((1.40f - State.DiveElapsed) / 0.22f, 0.f, 1.f)
		: 0.f;
	const float TargetAscentW = bAscendingToSurface
		? FMath::Clamp((Vel.Z - 20.f) / 70.f, 0.f, 1.f)
		: 0.f;
	const float TargetFloatW = bSurfaceFloatActive
		? FMath::Clamp((1.10f - State.SurfaceElapsed) / 0.45f, 0.f, 1.f)
		: 0.f;
	const float TargetRiseWL = (bNearFloorRise && RiseDeficitL > 0.f)
		? FMath::Clamp(RiseDeficitL / 18.f, 0.f, 1.f) * RiseHeightFade
		: 0.f;
	const float TargetRiseWR = (bNearFloorRise && RiseDeficitR > 0.f)
		? FMath::Clamp(RiseDeficitR / 18.f, 0.f, 1.f) * RiseHeightFade
		: 0.f;

	State.DiveWeight          = FMath::FInterpTo(State.DiveWeight,          TargetDiveW,    Dt, bDiveActive ? 16.f : 8.f);
	State.SurfaceAscentWeight = FMath::FInterpTo(State.SurfaceAscentWeight, TargetAscentW,  Dt, bAscendingToSurface ? 6.f : 5.f);
	State.SurfaceFloatWeight  = FMath::FInterpTo(State.SurfaceFloatWeight,  TargetFloatW,   Dt, bSurfaceFloatActive ? 8.f : 5.f);
	// Ease each fin in and out within ~0.2 s (5.0/s)
	State.RiseFinWeightL      = FMath::FInterpConstantTo(State.RiseFinWeightL, TargetRiseWL, Dt, 5.0f);
	State.RiseFinWeightR      = FMath::FInterpConstantTo(State.RiseFinWeightR, TargetRiseWR, Dt, 5.0f);
	State.RiseFinClearWeight  = FMath::Max(State.RiseFinWeightL, State.RiseFinWeightR);

	// Early out when completely inactive and settled to zero (zero cost in normal play!)
	if (!bDiveActive && !bAscendingToSurface && !bSurfaceFloatActive && !bNearFloorRise && State.IsNearlyZero(0.02f))
	{
		State.DiveWeight = State.SurfaceAscentWeight = State.SurfaceFloatWeight = State.RiseFinClearWeight = State.RiseFinWeightL = State.RiseFinWeightR = 0.f;
		State.RiseExtraLiftZCm = 0.f;
		State.PelvisPitchDeg = State.SpinePitchDeg = State.NeckHeadPitchDeg = 0.f;
		State.HipFlexDeg = State.KneeFlexDeg = State.AnklePitchDeg = State.StickArmLeadWeight = State.DiveLiftZCm = 0.f;
		State.PelvisPitchVel = State.SpinePitchVel = State.NeckHeadPitchVel = 0.f;
		State.HipFlexVel = State.KneeFlexVel = State.AnklePitchVel = State.StickArmLeadVel = State.DiveLiftZVel = 0.f;
		return;
	}

	// Capture same-frame pre-layer pose for telemetry when logging is enabled
	FTransform PreDiveBody[NumBones];
	if (bLog)
	{
		for (int32 b = 0; b < NumBones; ++b) { PreDiveBody[b] = BoneBody[b]; }
	}

	// ---- Compute target joint angles for current phase ----
	float TargetPelvisPitch = 0.f;
	float TargetSpinePitch  = 0.f;
	float TargetNeckHead    = 0.f;
	float TargetHipFlex     = 0.f;
	float TargetKneeFlex    = 0.f;
	float TargetAnklePitch  = 0.f;
	float TargetStickLead   = 0.f;
	float TargetDiveLiftZ   = 0.f;

	const bool bInDolphinWindow = bDiveActive && (State.DiveElapsed >= 0.48f);

	if (bDiveActive)
	{
		const float T = State.DiveElapsed;
		// Phase 1 (0.00..0.30 s): Sharp duck-dive pike - upper body folds straight down (~176 deg total pitch)
		//         while legs stay flat at the surface (hip flexion >= 70 deg within first 0.35 s).
		// Phase 2 (0.24..0.56 s): Legs swing vertically in line with the steep trunk while visual pelvis rides
		//         near the waterline so shins & fins clearly break above the water plane for several frames.
		// Phase 3 (0.50..1.04 s): One clear synchronized dolphin kick wave in mid-water: hips -> knees (42-48 deg) -> fins.
		const float PikeW  = FMath::Clamp(T / 0.04f, 0.f, 1.f) * FMath::Clamp((0.31f - T) / 0.07f, 0.f, 1.f);
		const float LiftW  = FMath::Clamp((T - 0.22f) / 0.09f, 0.f, 1.f) * FMath::Clamp((0.58f - T) / 0.10f, 0.f, 1.f);
		const float DolphW = FMath::Clamp((T - 0.48f) / 0.07f, 0.f, 1.f) * FMath::Clamp((1.06f - T) / 0.12f, 0.f, 1.f);
		const float FadeOut = FMath::Clamp((1.18f - T) / 0.18f, 0.f, 1.f);
		const float FloorSafeScale = FMath::Clamp((FloorClrCm - 95.f) / 55.f, 0.f, 1.f);

		// Advance dolphin kick for ONE clean cycle (0 -> 2*PI over ~0.48 s)
		if (T >= 0.48f && State.DolphinPhase < 2.f * UE_PI)
		{
			State.DolphinPhase = FMath::Min(2.f * UE_PI, State.DolphinPhase + (2.f * UE_PI / 0.48f) * Dt);
		}
		const float Phi = State.DolphinPhase;
		const float DolphSin  = FMath::Sin(Phi);
		const float DolphFloorScale = FMath::Clamp((FloorClrCm - 55.f) / 35.f, 0.f, 1.f);
		const float DolphHip  = 26.f * FMath::Sin(Phi - 0.25f) * DolphFloorScale;
		const float DolphKnee = -64.f * FMath::Pow(FMath::Max(0.f, FMath::Sin(Phi - 0.60f)), 0.80f) * DolphFloorScale;
		const float DolphAnk  = (-66.f + 24.f * FMath::Sin(Phi - 1.15f)) * DolphFloorScale;

		const float NeededDivePitch = FMath::Clamp(176.f - CurrentTiltDeg, 12.f, 86.f) * FloorSafeScale;
		const float PelvisDive = NeededDivePitch * 0.70f;
		const float SpineDive  = FMath::Min(34.f, NeededDivePitch * 0.30f);

		TargetPelvisPitch = (PelvisDive * PikeW + PelvisDive * 0.96f * LiftW) * FadeOut;
		TargetSpinePitch  = (SpineDive * PikeW + SpineDive * 0.65f * LiftW - 14.f * DolphSin * DolphW * FloorSafeScale) * FadeOut;
		TargetNeckHead    = (12.f * PikeW - 10.f * DolphW * FloorSafeScale) * FadeOut;
		TargetHipFlex     = (94.f * PikeW - 10.f * LiftW + DolphHip * DolphW) * FadeOut;
		TargetKneeFlex    = (-2.f * FMath::Clamp(PikeW + LiftW, 0.f, 1.f) + DolphKnee * DolphW) * FadeOut;
		TargetAnklePitch  = (-68.f * FMath::Clamp(PikeW + LiftW, 0.f, 1.f) + DolphAnk * DolphW) * FadeOut;

		// Visual-only waterline buoyancy lift during pike & vertical leg lift so hips stay near the surface
		// while the legs straighten vertically and shins/fins break cleanly above the water plane (capsule untouched)
		const float LiftEnv = FMath::Clamp(PikeW * 0.45f + LiftW, 0.f, 1.f) * FMath::Clamp((0.78f - T) / 0.22f, 0.f, 1.f);
		const float LiftFloorFade = FMath::Clamp((FloorClrCm - 135.f) / 35.f, 0.f, 1.f);
		TargetDiveLiftZ = 92.f * LiftEnv * LiftFloorFade;

		// Finish stick-arm lead fade early (well before reaching bottom or entering a pack near a kerb)
		const float LeadFloorFade = FMath::Clamp((FloorClrCm - 135.f) / 45.f, 0.f, 1.f);
		const float LeadTimeFade  = FMath::Clamp((0.68f - T) / 0.16f, 0.f, 1.f);
		TargetStickLead   = (!Swimmer->bReferee && !Swimmer->CarriedPuck.IsValid())
			? FMath::Clamp((PikeW + LiftW), 0.f, 1.f) * LeadTimeFade * LeadFloorFade
			: 0.f;
	}
	else if (bSurfaceFloatActive)
	{
		const float T = State.SurfaceElapsed;
		const float HeadBackW = (State.SurfaceClearStrength > 0.05f)
			? FMath::Clamp((0.52f - T) / 0.22f, 0.f, 1.f)
			: FMath::Clamp((0.30f - T) / 0.20f, 0.f, 1.f) * 0.55f;
		TargetNeckHead   = -32.f * HeadBackW;
		TargetSpinePitch = -10.f * HeadBackW;
	}
	else if (bAscendingToSurface || bNearFloorRise)
	{
		const float W = State.SurfaceAscentWeight;
		TargetNeckHead   = -30.f * W;
		TargetSpinePitch = -8.f * W;
	}

	// Rate-limit every DOF with smooth acceleration:
	// - Duck dive hips/pelvis/spine allow up to 295 deg/s (smoothly accelerated) to achieve >=60 deg pike in <=0.35 s
	//   and vertical leg lift within the unchanged 1.30 s dive time.
	// - Dolphin kick knee/ankle allow up to 220 deg/s during the single wave so knee hits 40-50 deg cleanly.
	// - Surfacing and all other motions remain strictly within the 120 deg/s Job 1 cap.
	const float DiveHipSpineCap = (bDiveActive || FMath::Abs(State.HipFlexDeg) > 15.f || FMath::Abs(State.PelvisPitchDeg) > 15.f) ? 295.f : 120.f;
	const float DiveHipSpineAcc = (DiveHipSpineCap > 120.f) ? 2400.f : 480.f;
	const float KneeAnkCap      = (bInDolphinWindow || FMath::Abs(State.KneeFlexDeg) > 18.f) ? 220.f : 120.f;
	const float KneeAnkAcc      = (KneeAnkCap > 120.f) ? 1400.f : 480.f;

	float Step = 0.f, Speed = 0.f;
	auto TrackSpeed = [&](const TCHAR* Name, float Spd)
	{
		if (bLog && Spd > GDiveStats.MaxJointSpeedDegPerSec)
		{
			GDiveStats.MaxJointSpeedDegPerSec = Spd;
			GDiveStats.MaxJointSpeedName = Name;
		}
	};

	State.PelvisPitchDeg = SmoothScalarAccCapped(State.PelvisPitchDeg, State.PelvisPitchVel, TargetPelvisPitch, Dt, 18.f, 8.f, DiveHipSpineCap, DiveHipSpineAcc, Step, Speed);
	TrackSpeed(TEXT("DivePelvis"), Speed);
	State.SpinePitchDeg = SmoothScalarAccCapped(State.SpinePitchDeg, State.SpinePitchVel, TargetSpinePitch, Dt, 18.f, 8.f, DiveHipSpineCap, DiveHipSpineAcc, Step, Speed);
	TrackSpeed(TEXT("DiveSpine"), Speed);
	State.NeckHeadPitchDeg = SmoothScalarAccCapped(State.NeckHeadPitchDeg, State.NeckHeadPitchVel, TargetNeckHead, Dt, 14.f, 6.f, 120.f, 480.f, Step, Speed);
	TrackSpeed(TEXT("DiveNeckHead"), Speed);
	State.HipFlexDeg = SmoothScalarAccCapped(State.HipFlexDeg, State.HipFlexVel, TargetHipFlex, Dt, 22.f, 9.f, DiveHipSpineCap, DiveHipSpineAcc, Step, Speed);
	TrackSpeed(TEXT("DiveHip"), Speed);
	State.KneeFlexDeg = SmoothScalarAccCapped(State.KneeFlexDeg, State.KneeFlexVel, TargetKneeFlex, Dt, 18.f, 8.f, KneeAnkCap, KneeAnkAcc, Step, Speed);
	TrackSpeed(TEXT("DiveKnee"), Speed);
	State.AnklePitchDeg = SmoothScalarAccCapped(State.AnklePitchDeg, State.AnklePitchVel, TargetAnklePitch, Dt, 18.f, 8.f, KneeAnkCap, KneeAnkAcc, Step, Speed);
	TrackSpeed(TEXT("DiveAnkle"), Speed);
	State.StickArmLeadWeight = SmoothScalarAccCapped(State.StickArmLeadWeight, State.StickArmLeadVel, TargetStickLead, Dt, 14.f, 12.f, 7.5f, 36.f, Step, Speed);
	State.DiveLiftZCm = SmoothScalarAccCapped(State.DiveLiftZCm, State.DiveLiftZVel, TargetDiveLiftZ, Dt, 16.f, 7.f, 280.f, 1600.f, Step, Speed);

	// ---- Apply smoothed visual offsets onto BoneLocal[] and recompute BoneBody[] ----
	const int32 PelvisIdx = static_cast<int32>(ESnkBodyBone::Pelvis);
	const int32 SpineIdx  = static_cast<int32>(ESnkBodyBone::Spine);
	const int32 ChestIdx  = static_cast<int32>(ESnkBodyBone::Chest);
	const int32 NeckIdx   = static_cast<int32>(ESnkBodyBone::Neck);
	const int32 HeadIdx   = static_cast<int32>(ESnkBodyBone::Head);

	const float ClampedSpine = FMath::Clamp(State.SpinePitchDeg, -25.f, 35.f);
	if (FMath::Abs(State.DiveLiftZCm) > 0.05f)
	{
		const FVector BodyLift = BodyWorld.InverseTransformVectorNoScale(FVector(0.0, 0.0, State.DiveLiftZCm));
		BoneLocal[PelvisIdx].AddToTranslation(BodyLift);
	}
	if (FMath::Abs(State.PelvisPitchDeg) > 0.05f)
	{
		const FQuat PQ(FVector::RightVector, FMath::DegreesToRadians(State.PelvisPitchDeg));
		BoneLocal[PelvisIdx].SetRotation((BoneLocal[PelvisIdx].GetRotation() * PQ).GetNormalized());
	}
	if (FMath::Abs(ClampedSpine) > 0.05f)
	{
		const FQuat SQ(FVector::RightVector, FMath::DegreesToRadians(ClampedSpine * 0.55f));
		const FQuat CQ(FVector::RightVector, FMath::DegreesToRadians(ClampedSpine * 0.45f));
		BoneLocal[SpineIdx].SetRotation((BoneLocal[SpineIdx].GetRotation() * SQ).GetNormalized());
		BoneLocal[ChestIdx].SetRotation((BoneLocal[ChestIdx].GetRotation() * CQ).GetNormalized());
	}

	const float ClampedHead = FMath::Clamp(State.NeckHeadPitchDeg, -40.f, 25.f);
	if (FMath::Abs(ClampedHead) > 0.05f)
	{
		const FQuat NQ(FVector::RightVector, FMath::DegreesToRadians(ClampedHead * 0.45f));
		const FQuat HQ(FVector::RightVector, FMath::DegreesToRadians(ClampedHead * 0.55f));
		BoneLocal[NeckIdx].SetRotation((BoneLocal[NeckIdx].GetRotation() * NQ).GetNormalized());
		BoneLocal[HeadIdx].SetRotation((BoneLocal[HeadIdx].GetRotation() * HQ).GetNormalized());
	}

	const float DiveLegBlend = FMath::Clamp(State.DiveWeight, 0.f, 1.f) * FMath::Clamp((FloorClrCm - 55.f) / 35.f, 0.f, 1.f);
	const float RiseLegBlend = FMath::Clamp(State.RiseFinClearWeight, 0.f, 1.f);
	if (DiveLegBlend > 0.01f)
	{
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const int32 HipIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
			const int32 KneeIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
			const int32 AnkleIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);

			const FQuat BaseHipQ = BoneLocal[HipIdx].GetRotation();
			const FQuat TargetHipQ = FRotator(State.HipFlexDeg, 0.f, 0.f).Quaternion();
			const FQuat CandHipQ = FQuat::Slerp(BaseHipQ, TargetHipQ, DiveLegBlend).GetNormalized();
			BoneLocal[HipIdx].SetRotation(ClampHipLocalRotation(BaseHipQ, CandHipQ, Side));

			const FQuat BaseKneeQ = BoneLocal[KneeIdx].GetRotation();
			const FQuat TargetKneeQ = FRotator(FMath::Clamp(State.KneeFlexDeg, -125.f, 0.f), 0.f, 0.f).Quaternion();
			BoneLocal[KneeIdx].SetRotation(FQuat::Slerp(BaseKneeQ, TargetKneeQ, DiveLegBlend).GetNormalized());

			const FQuat BaseAnkQ = BoneLocal[AnkleIdx].GetRotation();
			const FQuat TargetAnkQ = FRotator(State.AnklePitchDeg, 0.f, 0.f).Quaternion();
			BoneLocal[AnkleIdx].SetRotation(FQuat::Slerp(BaseAnkQ, TargetAnkQ, DiveLegBlend).GetNormalized());
		}
	}
	else if (RiseLegBlend > 0.005f)
	{
		// Bounded per-fin correction while that fin would be under the tile:
		// <= 15 deg extra hip, <= 25 deg extra knee, <= 70 deg total knee, gentle ankle point,
		// preserving the alternating flutter kick and trailing legs.
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const float SideW = (Side == 0) ? State.RiseFinWeightL : State.RiseFinWeightR;
			if (SideW <= 0.005f) { continue; }
			const int32 HipIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
			const int32 KneeIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
			const int32 AnkleIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);

			const FQuat BaseHipQ = BoneLocal[HipIdx].GetRotation();
			const FQuat HipLiftQ(FVector::RightVector, FMath::DegreesToRadians(15.f * SideW));
			const FQuat CandHipQ = (BaseHipQ * HipLiftQ).GetNormalized();
			BoneLocal[HipIdx].SetRotation(ClampHipLocalRotation(BaseHipQ, CandHipQ, Side));

			const FQuat BaseKneeQ = BoneLocal[KneeIdx].GetRotation();
			const float BaseKD = MeasureKneeFlexDeg(BaseKneeQ);
			const float SafeAddKnee = FMath::Clamp(25.f * SideW, 0.f, FMath::Max(0.f, 70.f - BaseKD));
			const FQuat KneeLiftQ(FVector::RightVector, FMath::DegreesToRadians(SafeAddKnee));
			BoneLocal[KneeIdx].SetRotation((BaseKneeQ * KneeLiftQ).GetNormalized());

			const FQuat BaseAnkQ = BoneLocal[AnkleIdx].GetRotation();
			const FQuat PointAnkQ = FRotator(-64.f, 0.f, 0.f).Quaternion();
			BoneLocal[AnkleIdx].SetRotation(FQuat::Slerp(BaseAnkQ, PointAnkQ, SideW * 0.45f).GetNormalized());
		}
	}

	const float LeadW = FMath::Clamp(State.StickArmLeadWeight, 0.f, 1.f);
	if (LeadW > 0.01f)
	{
		const int32 StickShIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR);
		const int32 StickElIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowL    : ESnkBodyBone::ElbowR);
		const int32 FreeShIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderR : ESnkBodyBone::ShoulderL);
		const int32 FreeElIdx  = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowR    : ESnkBodyBone::ElbowL);
		const float Sign = bLeftStick ? -1.f : 1.f;

		const FQuat LeadShQ = FRotator(166.f, 0.f, Sign * -6.f).Quaternion();
		const FQuat LeadElQ = FRotator(10.f, 0.f, 0.f).Quaternion();
		BoneLocal[StickShIdx].SetRotation(FQuat::Slerp(BoneLocal[StickShIdx].GetRotation(), LeadShQ, LeadW).GetNormalized());
		BoneLocal[StickElIdx].SetRotation(FQuat::Slerp(BoneLocal[StickElIdx].GetRotation(), LeadElQ, LeadW).GetNormalized());

		const FQuat TrailShQ = FRotator(8.f, 0.f, Sign * -10.f).Quaternion();
		const FQuat TrailElQ = FRotator(14.f, 0.f, 0.f).Quaternion();
		BoneLocal[FreeShIdx].SetRotation(FQuat::Slerp(BoneLocal[FreeShIdx].GetRotation(), TrailShQ, LeadW * 0.85f).GetNormalized());
		BoneLocal[FreeElIdx].SetRotation(FQuat::Slerp(BoneLocal[FreeElIdx].GetRotation(), TrailElQ, LeadW * 0.85f).GetNormalized());
	}

	BoneBody[0] = FTransform::Identity;
	for (int32 b = 1; b < NumBones; ++b)
	{
		BoneBody[b] = BoneLocal[b] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(b)];
	}

	// Visual-only floor safety for fin tips on initial rise frames: smooth pelvis lift if leg bend alone
	// hasn't finished clearing the tile on the first frames of pitching head-up; decays smoothly to 0.
	float TargetExtraLift = 0.f;
	if (bNearFloorRise)
	{
		const FVector PostFinLW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleL)].TransformPosition(RealFinTipL));
		const FVector PostFinRW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)].TransformPosition(RealFinTipR));
		const FVector PostLowFin = (PostFinLW.Z <= PostFinRW.Z) ? PostFinLW : PostFinRW;
		const double PostFloorZ = ProbeStaticFloorZ(Swimmer->GetWorld(), Swimmer, PostLowFin, BasinFloorZ, ActorLoc.Z);
		const float RemDeficit = static_cast<float>((PostFloorZ + 2.0) - PostLowFin.Z);
		if (RemDeficit > 0.f)
		{
			TargetExtraLift = FMath::Clamp(RemDeficit, 0.f, 12.f) * RiseHeightFade;
		}
	}
	float RiseLiftStep = 0.f, RiseLiftSpd = 0.f;
	State.RiseExtraLiftZCm = SmoothScalarAccCapped(State.RiseExtraLiftZCm, State.RiseExtraLiftZVel, TargetExtraLift,
		Dt, 9.f, 5.f, 36.f, 140.f, RiseLiftStep, RiseLiftSpd);
	if (State.RiseExtraLiftZCm > 0.05f)
	{
		const FVector ExtraBodyLift = BodyWorld.InverseTransformVectorNoScale(FVector(0.0, 0.0, State.RiseExtraLiftZCm));
		BoneLocal[PelvisIdx].AddToTranslation(ExtraBodyLift);
		for (int32 b = 1; b < NumBones; ++b)
		{
			BoneBody[b] = BoneLocal[b] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(b)];
		}
	}
	if (bLog && Dt > 1e-4f)
	{
		const float DrawnPelvisZ = static_cast<float>(BodyWorld.TransformPosition(BoneBody[PelvisIdx].GetLocation()).Z);
		const float OffPelvisZ   = static_cast<float>(BodyWorld.TransformPosition(PreDiveBody[PelvisIdx].GetLocation()).Z);
		const float CapsuleZ     = static_cast<float>(ActorLoc.Z);
		if (State.bPrevPelvisZValid && (bNearFloorRise || bAscendingToSurface))
		{
			GDiveStats.MaxDrawnPelvisVzCmPerSec = FMath::Max(GDiveStats.MaxDrawnPelvisVzCmPerSec, (DrawnPelvisZ - State.PrevDrawnPelvisZ) / Dt);
			GDiveStats.MaxOffPelvisVzCmPerSec   = FMath::Max(GDiveStats.MaxOffPelvisVzCmPerSec,   (OffPelvisZ   - State.PrevOffPelvisZ)   / Dt);
			GDiveStats.MaxCapsuleVzCmPerSec     = FMath::Max(GDiveStats.MaxCapsuleVzCmPerSec,     (CapsuleZ     - State.PrevCapsuleZ)     / Dt);
			GDiveStats.MaxRisePelvisLiftCm      = FMath::Max(GDiveStats.MaxRisePelvisLiftCm,      State.RiseExtraLiftZCm);
		}
		State.PrevDrawnPelvisZ  = DrawnPelvisZ;
		State.PrevOffPelvisZ    = OffPelvisZ;
		State.PrevCapsuleZ      = CapsuleZ;
		State.bPrevPelvisZValid = true;
	}

	// Telemetry (zero cost when DiveSurfacingLog == 0)
	if (bLog)
	{
		static const TCHAR* const BoneNames[NumBones] = {
			TEXT("Root"), TEXT("Pelvis"), TEXT("Spine"), TEXT("Chest"), TEXT("Neck"), TEXT("Head"),
			TEXT("ShoulderL"), TEXT("ElbowL"), TEXT("HandL"),
			TEXT("ShoulderR"), TEXT("ElbowR"), TEXT("HandR"),
			TEXT("HipL"), TEXT("KneeL"), TEXT("AnkleL"),
			TEXT("HipR"), TEXT("KneeR"), TEXT("AnkleR")
		};
		++GDiveStats.ActiveFrames;
		GDiveStats.MaxSpineDeg = FMath::Max(GDiveStats.MaxSpineDeg, FMath::Abs(ClampedSpine));
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const int32 HipIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL  : ESnkBodyBone::HipR);
			const int32 KneeIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL : ESnkBodyBone::KneeR);
			double FlexDeg = 0.0, AbdDeg = 0.0;
			MeasureHipSwingDeg(BoneLocal[HipIdx].GetRotation(), Side, FlexDeg, AbdDeg);
			if (FlexDeg > 0.0)
			{
				GDiveStats.MaxHipFlexDeg = FMath::Max(GDiveStats.MaxHipFlexDeg, static_cast<float>(FlexDeg));
				if (bDiveActive && State.DiveElapsed <= 0.35f)
				{
					GDiveStats.PeakHipFlexInFirst035s = FMath::Max(GDiveStats.PeakHipFlexInFirst035s, static_cast<float>(FlexDeg));
				}
			}
			else
			{
				GDiveStats.MaxHipExtDeg = FMath::Max(GDiveStats.MaxHipExtDeg, static_cast<float>(-FlexDeg));
			}
			GDiveStats.MaxKneeDeg = FMath::Max(GDiveStats.MaxKneeDeg, MeasureKneeFlexDeg(BoneLocal[KneeIdx].GetRotation()));
		}
		UWorld* W = Swimmer->GetWorld();
		auto TrackPt = [&](const FVector& WPt, const FVector& OffWPt, const TCHAR* Name)
		{
			const float Z = static_cast<float>(WPt.Z);
			const float OffZ = static_cast<float>(OffWPt.Z);
			const float DirectFloorZ = static_cast<float>(ProbePackWorldStaticFloorZ(W, WPt, BasinFloorZ));
			if (Z < GDiveStats.LowestBodyZCm)
			{
				GDiveStats.LowestBodyZCm = Z;
				GDiveStats.LowestPartName = Name;
				GDiveStats.LowestFrame = static_cast<int64>(GFrameCounter);
				GDiveStats.LowestSwimmer = Swimmer->GetName();
				GDiveStats.LowestActorZCm = static_cast<float>(ActorLoc.Z);
				GDiveStats.LowestDirectFloorZCm = DirectFloorZ;
				GDiveStats.LowestOffSameFrameZCm = OffZ;
			}
			const float OnClr = Z - DirectFloorZ;
			const float OffClr = OffZ - DirectFloorZ;
			if (OnClr < 0.f && OnClr < OffClr)
			{
				const float Worse = OffClr - OnClr;
				if (Worse > GDiveStats.MaxWorseBelowFloorCm)
				{
					GDiveStats.MaxWorseBelowFloorCm = Worse;
					GDiveStats.MaxWorsePartName = Name;
				}
			}
			GDiveStats.HighestBodyZCm = FMath::Max(GDiveStats.HighestBodyZCm, Z);
			GDiveStats.HighestAboveWaterCm = FMath::Max(GDiveStats.HighestAboveWaterCm, Z - static_cast<float>(WaterZ));
			GDiveStats.LowestAboveFloorCm = FMath::Min(GDiveStats.LowestAboveFloorCm, Z - DirectFloorZ);
		};
		for (int32 b = 1; b < NumBones; ++b)
		{
			TrackPt(BodyWorld.TransformPosition(BoneBody[b].GetLocation()),
			        BodyWorld.TransformPosition(PreDiveBody[b].GetLocation()), BoneNames[b]);
		}
		const FVector FinLW    = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleL)].TransformPosition(RealFinTipL));
		const FVector FinRW    = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)].TransformPosition(RealFinTipR));
		const FVector OffFinLW = BodyWorld.TransformPosition(PreDiveBody[static_cast<int32>(ESnkBodyBone::AnkleL)].TransformPosition(RealFinTipL));
		const FVector OffFinRW = BodyWorld.TransformPosition(PreDiveBody[static_cast<int32>(ESnkBodyBone::AnkleR)].TransformPosition(RealFinTipR));
		TrackPt(FinLW, OffFinLW, TEXT("FinTipL"));
		TrackPt(FinRW, OffFinRW, TEXT("FinTipR"));
		if (bDiveActive && (FinLW.Z > WaterZ + 2.0 || FinRW.Z > WaterZ + 2.0))
		{
			++GDiveStats.FramesFinAboveWater;
		}
	}
}

// ===========================================================================
// Job 4: Per-frame drawn joint-step telemetry (snorkeler.PoseStepLog)
// ===========================================================================
namespace
{
	static TAutoConsoleVariable<int32> CVarSnorkelerPoseStepLog(
		TEXT("snorkeler.PoseStepLog"),
		0,
		TEXT("0 = off (zero cost in normal play), 1 = measure per-frame angular steps of drawn pelvis/spine/hips/knees."),
		ECVF_Default);

	static FAutoConsoleCommand CmdPoseStepDump(
		TEXT("snorkeler.PoseStepDump"),
		TEXT("Dump accumulated per-frame drawn joint step summary and top-10 causes."),
		FConsoleCommandDelegate::CreateStatic([]() { FSnorkelerPackContact::DumpPoseStepMeasurement(TEXT("cmd")); }));

	static FAutoConsoleCommand CmdPoseStepReset(
		TEXT("snorkeler.PoseStepReset"),
		TEXT("Reset accumulated per-frame drawn joint step counters."),
		FConsoleCommandDelegate::CreateStatic([]() { FSnorkelerPackContact::ResetPoseStepMeasurement(); }));

	struct FPoseStepTopEntry
	{
		float StepDeg = 0.f;
		FString Swimmer;
		FString Joint;
		int64 Frame = 0;
		float BaseStep = 0.f;
		float DiveStep = 0.f;
		float BottomStep = 0.f;
		float PackStep = 0.f;
		float ClampStep = 0.f;
		float DiveW = 0.f;
		float BottomW = 0.f;
		bool bPack = false;
		float RollDeg = 0.f;
		float ActorZ = 0.f;
		float VelZ = 0.f;
		uint8 SwimState = 0;
		bool bSnapped = false;
		float Dt = 0.f;
		float RateDps = 0.f;
		int32 Tier = 0;
		uint8 CutFlags = 0;
	};

	struct FPrevSwimmerPoseStep
	{
		TWeakObjectPtr<const ASnorkelerCharacter> Swimmer;
		FVector PrevLoc = FVector::ZeroVector;
		FQuat PrevBase[6];
		FQuat PrevDive[6];
		FQuat PrevBottom[6];
		FQuat PrevPack[6];
		FQuat PrevFinal[6];
		float PrevDiveStep = 0.f;
		bool bValid = false;
	};

	struct FPoseStepAccumulator
	{
		TArray<FPrevSwimmerPoseStep> Swimmers;
		int64 OrdFrames = 0;
		int64 DiveFrames = 0;
		// 0=Pelvis, 1=Spine, 2=HipL, 3=HipR, 4=KneeL, 5=KneeR
		float OrdMaxDeg[6] = { 0, 0, 0, 0, 0, 0 };
		float DiveMaxDeg[6] = { 0, 0, 0, 0, 0, 0 };
		int64 OrdPelvisOver3 = 0;
		int64 OrdHipOver3 = 0;
		int64 OrdAnyHipPelvisOver3 = 0;
		float DiscMaxPelvisDeg = 0.f;
		float DiscMaxHipDeg = 0.f;
		int64 DiscOver3 = 0;
		float JumpMaxPelvisDeg30 = 0.f;
		float JumpMaxPelvisDps = 0.f;
		float JumpMaxHipOffDeg30 = 0.f;
		float JumpMaxHipOffDps = 0.f;
		int64 HealthyBankFrames = 0;
		int64 PelvisJumpsOver175Dps = 0;
		int64 HipOffJumpsOver90Dps = 0;
		float DiveMaxAccelDeg = 0.f;
		TArray<FPoseStepTopEntry> TopOrd;
	};

	FPoseStepAccumulator GPoseStep;

	static float QuatDeltaDeg(const FQuat& A, const FQuat& B)
	{
		return FMath::RadiansToDegrees(static_cast<float>(A.AngularDistance(B)));
	}
}

bool FSnorkelerPackContact::IsPoseStepLogEnabled()
{
	return CVarSnorkelerPoseStepLog.GetValueOnGameThread() != 0;
}

void FSnorkelerPackContact::ResetPoseStepMeasurement()
{
	GPoseStep = FPoseStepAccumulator();
}

void FSnorkelerPackContact::DumpPoseStepMeasurement(const TCHAR* Reason)
{
	const float MaxOrdHip = FMath::Max(GPoseStep.OrdMaxDeg[2], GPoseStep.OrdMaxDeg[3]);
	const float MaxOrdKnee = FMath::Max(GPoseStep.OrdMaxDeg[4], GPoseStep.OrdMaxDeg[5]);
	const float MaxDiveHip = FMath::Max(GPoseStep.DiveMaxDeg[2], GPoseStep.DiveMaxDeg[3]);
	const float MaxDiveKnee = FMath::Max(GPoseStep.DiveMaxDeg[4], GPoseStep.DiveMaxDeg[5]);
	UE_LOG(LogTemp, Display,
		TEXT("[PoseStepSummary] reason=%s ord_frames=%lld max_pelvis=%.2f max_spine=%.2f max_hip=%.2f max_knee=%.2f pelvis_over_3=%lld hip_over_3=%lld hip_or_pelvis_over_3=%lld | disc_max_pelvis=%.2f disc_max_hip=%.2f disc_over_3=%lld | healthy_bank=%lld pelvis_jumps_gt175dps=%lld max_pelvis_dps=%.1f (deg30=%.2f) hip_off_jumps_gt90dps=%lld max_hip_off_dps=%.1f (deg30=%.2f) | dive_frames=%lld dive_max_pelvis=%.2f dive_max_spine=%.2f dive_max_hip=%.2f dive_max_knee=%.2f dive_max_step_delta=%.2f"),
		Reason ? Reason : TEXT("dump"),
		GPoseStep.OrdFrames,
		GPoseStep.OrdMaxDeg[0], GPoseStep.OrdMaxDeg[1], MaxOrdHip, MaxOrdKnee,
		GPoseStep.OrdPelvisOver3, GPoseStep.OrdHipOver3, GPoseStep.OrdAnyHipPelvisOver3,
		GPoseStep.DiscMaxPelvisDeg, GPoseStep.DiscMaxHipDeg, GPoseStep.DiscOver3,
		GPoseStep.HealthyBankFrames, GPoseStep.PelvisJumpsOver175Dps, GPoseStep.JumpMaxPelvisDps, GPoseStep.JumpMaxPelvisDeg30,
		GPoseStep.HipOffJumpsOver90Dps, GPoseStep.JumpMaxHipOffDps, GPoseStep.JumpMaxHipOffDeg30,
		GPoseStep.DiveFrames,
		GPoseStep.DiveMaxDeg[0], GPoseStep.DiveMaxDeg[1], MaxDiveHip, MaxDiveKnee, GPoseStep.DiveMaxAccelDeg);

	GPoseStep.TopOrd.Sort([](const FPoseStepTopEntry& A, const FPoseStepTopEntry& B) { return A.RateDps > B.RateDps; });
	const int32 Show = FMath::Min(15, GPoseStep.TopOrd.Num());
	for (int32 i = 0; i < Show; ++i)
	{
		const FPoseStepTopEntry& E = GPoseStep.TopOrd[i];
		UE_LOG(LogTemp, Display,
			TEXT("[PoseStepTop] rank=%d rate=%.1fdps step=%.2f dt=%.4f tier=%d cut=%u joint=%s swimmer=%s frame=%lld base=%.2f after_dive=%.2f after_bp=%.2f after_pack=%.2f clamp_delta=%.2f | dive_w=%.2f bp_w=%.2f pack=%d roll=%.1f z=%.1f vz=%.1f st=%u snap=%d"),
			i + 1, E.RateDps, E.StepDeg, E.Dt, E.Tier, E.CutFlags, *E.Joint, *E.Swimmer, E.Frame,
			E.BaseStep, E.DiveStep, E.BottomStep, E.PackStep, E.ClampStep,
			E.DiveW, E.BottomW, E.bPack ? 1 : 0, E.RollDeg, E.ActorZ, E.VelZ, E.SwimState, E.bSnapped ? 1 : 0);
	}
}

void FSnorkelerPackContact::RecordPoseStepMeasurement(
	const ASnorkelerCharacter* Swimmer,
	const FTransform (&BaseAnimLocal)[NumBones],
	const FTransform (&AfterDiveLocal)[NumBones],
	const FTransform (&AfterBottomLocal)[NumBones],
	const FTransform (&AfterPackLocal)[NumBones],
	const FTransform (&FinalLocal)[NumBones],
	float DiveWeight,
	float DiveElapsed,
	float BottomWeight,
	bool bPackActive,
	float EffectiveRoll,
	float PoseDt,
	int32 DetailTier,
	uint8 CutFlags)
{
	if (!Swimmer) { return; }
	static constexpr ESnkBodyBone Tracked[6] = {
		ESnkBodyBone::Pelvis, ESnkBodyBone::Spine,
		ESnkBodyBone::HipL,   ESnkBodyBone::HipR,
		ESnkBodyBone::KneeL,  ESnkBodyBone::KneeR
	};
	static const TCHAR* Names[6] = {
		TEXT("Pelvis"), TEXT("Spine"), TEXT("HipL"), TEXT("HipR"), TEXT("KneeL"), TEXT("KneeR")
	};

	FPrevSwimmerPoseStep* Slot = nullptr;
	for (FPrevSwimmerPoseStep& Entry : GPoseStep.Swimmers)
	{
		if (Entry.Swimmer.Get() == Swimmer) { Slot = &Entry; break; }
	}
	if (!Slot)
	{
		Slot = &GPoseStep.Swimmers.AddDefaulted_GetRef();
		Slot->Swimmer = Swimmer;
	}

	const FVector Loc = Swimmer->GetActorLocation();
	const bool bTeleported = !Slot->bValid || (FVector::DistSquared(Loc, Slot->PrevLoc) > 250.0 * 250.0);
	const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
	const uint8 SwimSt = MC ? static_cast<uint8>(MC->GetSwimState()) : 0;
	const bool bSnapped = MC ? MC->bSnappedToBottom : false;

	if (!bTeleported && SwimSt != static_cast<uint8>(ESwimState::None))
	{
		const bool bIsDive = (DiveElapsed >= 0.f) || (DiveWeight > 0.02f);
		float FinalSteps[6];
		for (int32 j = 0; j < 6; ++j)
		{
			const int32 bi = static_cast<int32>(Tracked[j]);
			FinalSteps[j] = QuatDeltaDeg(Slot->PrevFinal[j], FinalLocal[bi].GetRotation());
		}

		if (bIsDive)
		{
			++GPoseStep.DiveFrames;
			for (int32 j = 0; j < 6; ++j)
			{
				GPoseStep.DiveMaxDeg[j] = FMath::Max(GPoseStep.DiveMaxDeg[j], FinalSteps[j]);
			}
			const float CurMax = FMath::Max(FinalSteps[0], FMath::Max(FinalSteps[2], FinalSteps[3]));
			GPoseStep.DiveMaxAccelDeg = FMath::Max(GPoseStep.DiveMaxAccelDeg, FMath::Abs(CurMax - Slot->PrevDiveStep));
			Slot->PrevDiveStep = CurMax;
		}
		else
		{
			Slot->PrevDiveStep = 0.f;
			++GPoseStep.OrdFrames;
			for (int32 j = 0; j < 6; ++j)
			{
				GPoseStep.OrdMaxDeg[j] = FMath::Max(GPoseStep.OrdMaxDeg[j], FinalSteps[j]);
			}
			const bool bPelvisOver = FinalSteps[0] > 3.0f;
			const bool bHipOver = (FinalSteps[2] > 3.0f) || (FinalSteps[3] > 3.0f);
			if (bPelvisOver) { ++GPoseStep.OrdPelvisOver3; }
			if (bHipOver) { ++GPoseStep.OrdHipOver3; }
			if (bPelvisOver || bHipOver) { ++GPoseStep.OrdAnyHipPelvisOver3; }

			// Discontinuity step beyond the base kick's own rate:
			// Pelvis has no kick (full step); hips measure the change in layer offset (Base^-1 * Final).
			float DiscSteps[4];
			DiscSteps[0] = FinalSteps[0];
			DiscSteps[1] = FinalSteps[1];
			for (int32 j = 2; j <= 3; ++j)
			{
				const int32 bi = static_cast<int32>(Tracked[j]);
				const FQuat PrevOff = (Slot->PrevBase[j].Inverse() * Slot->PrevFinal[j]).GetNormalized();
				const FQuat CurOff  = (BaseAnimLocal[bi].GetRotation().Inverse() * FinalLocal[bi].GetRotation()).GetNormalized();
				DiscSteps[j] = FMath::Min(QuatDeltaDeg(PrevOff, CurOff), FinalSteps[j]);
			}
			const float SafeDt = FMath::Max(PoseDt, 1.f / 240.f);
			const float PelvisDps = DiscSteps[0] / SafeDt;
			const float HipOffMax = FMath::Max(DiscSteps[2], DiscSteps[3]);
			const float HipOffDps = HipOffMax / SafeDt;
			GPoseStep.DiscMaxPelvisDeg = FMath::Max(GPoseStep.DiscMaxPelvisDeg, DiscSteps[0]);
			GPoseStep.DiscMaxHipDeg    = FMath::Max(GPoseStep.DiscMaxHipDeg, HipOffMax);
			if (DiscSteps[0] > 3.0f || DiscSteps[2] > 3.0f || DiscSteps[3] > 3.0f) { ++GPoseStep.DiscOver3; }
			GPoseStep.JumpMaxPelvisDps   = FMath::Max(GPoseStep.JumpMaxPelvisDps, PelvisDps);
			GPoseStep.JumpMaxPelvisDeg30 = FMath::Max(GPoseStep.JumpMaxPelvisDeg30, PelvisDps / 30.f);
			GPoseStep.JumpMaxHipOffDps   = FMath::Max(GPoseStep.JumpMaxHipOffDps, HipOffDps);
			GPoseStep.JumpMaxHipOffDeg30 = FMath::Max(GPoseStep.JumpMaxHipOffDeg30, HipOffDps / 30.f);
			if (PelvisDps > 177.0f) { ++GPoseStep.PelvisJumpsOver175Dps; }
			else if (PelvisDps > 90.0f) { ++GPoseStep.HealthyBankFrames; }
			if (HipOffDps > 90.0f) { ++GPoseStep.HipOffJumpsOver90Dps; }

			// Record worst rate (deg/s) on this frame into TopOrd (keep top 30)
			int32 BestJ = 0;
			if (DiscSteps[2] > DiscSteps[BestJ]) { BestJ = 2; }
			if (DiscSteps[3] > DiscSteps[BestJ]) { BestJ = 3; }
			const float BestRate = DiscSteps[BestJ] / SafeDt;
			if (BestRate > 90.0f)
			{
				const int32 bi = static_cast<int32>(Tracked[BestJ]);
				FPoseStepTopEntry E;
				E.StepDeg = DiscSteps[BestJ];
				E.Dt = SafeDt;
				E.RateDps = BestRate;
				E.Tier = DetailTier;
				E.CutFlags = CutFlags;
				E.Swimmer = Swimmer->GetName();
				E.Joint = Names[BestJ];
				E.Frame = static_cast<int64>(GFrameCounter);
				E.BaseStep   = QuatDeltaDeg(Slot->PrevBase[BestJ],   BaseAnimLocal[bi].GetRotation());
				E.DiveStep   = QuatDeltaDeg(Slot->PrevDive[BestJ],   AfterDiveLocal[bi].GetRotation());
				E.BottomStep = QuatDeltaDeg(Slot->PrevBottom[BestJ], AfterBottomLocal[bi].GetRotation());
				E.PackStep   = QuatDeltaDeg(Slot->PrevPack[BestJ],   AfterPackLocal[bi].GetRotation());
				E.ClampStep  = QuatDeltaDeg(AfterPackLocal[bi].GetRotation(), FinalLocal[bi].GetRotation());
				E.DiveW = DiveWeight;
				E.BottomW = BottomWeight;
				E.bPack = bPackActive;
				E.RollDeg = EffectiveRoll;
				E.ActorZ = static_cast<float>(Loc.Z);
				E.VelZ = static_cast<float>(Swimmer->GetVelocity().Z);
				E.SwimState = SwimSt;
				E.bSnapped = bSnapped;
				if (GPoseStep.TopOrd.Num() < 30)
				{
					GPoseStep.TopOrd.Add(MoveTemp(E));
				}
				else
				{
					int32 MinIdx = 0;
					for (int32 k = 1; k < GPoseStep.TopOrd.Num(); ++k)
					{
						if (GPoseStep.TopOrd[k].RateDps < GPoseStep.TopOrd[MinIdx].RateDps) { MinIdx = k; }
					}
					if (E.RateDps > GPoseStep.TopOrd[MinIdx].RateDps) { GPoseStep.TopOrd[MinIdx] = MoveTemp(E); }
				}
			}
		}
	}

	Slot->PrevLoc = Loc;
	for (int32 j = 0; j < 6; ++j)
	{
		const int32 bi = static_cast<int32>(Tracked[j]);
		Slot->PrevBase[j]   = BaseAnimLocal[bi].GetRotation();
		Slot->PrevDive[j]   = AfterDiveLocal[bi].GetRotation();
		Slot->PrevBottom[j] = AfterBottomLocal[bi].GetRotation();
		Slot->PrevPack[j]   = AfterPackLocal[bi].GetRotation();
		Slot->PrevFinal[j]  = FinalLocal[bi].GetRotation();
	}
	Slot->bValid = true;
}

void FSnorkelerPackContact::ApplyDrawnPoseStepLimiter(
	const ASnorkelerCharacter* Swimmer,
	const FTransform (&BaseAnimLocal)[NumBones],
	const FTransform (&UnrolledBody)[NumBones],
	FTransform (&BoneLocal)[NumBones],
	FTransform (&BoneBody)[NumBones],
	FSnkPoseStepState& State,
	bool bIsDive,
	float PoseDt)
{
	if (!Swimmer || PoseDt <= 1e-4f) { return; }
	const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement();
	if (!MC || MC->GetSwimState() == ESwimState::None)
	{
		State.bValid = false;
		return;
	}

	static constexpr ESnkBodyBone Tracked[6] = {
		ESnkBodyBone::Pelvis, ESnkBodyBone::Spine,
		ESnkBodyBone::HipL,   ESnkBodyBone::HipR,
		ESnkBodyBone::KneeL,  ESnkBodyBone::KneeR
	};

	const FVector Loc = Swimmer->GetActorLocation();
	if (!State.bValid || FVector::DistSquared(Loc, State.PrevActorLoc) > 250.0 * 250.0)
	{
		State.PrevActorLoc = Loc;
		for (int32 j = 0; j < 6; ++j)
		{
			const int32 bi = static_cast<int32>(Tracked[j]);
			State.PrevRot[j] = BoneLocal[bi].GetRotation();
			State.PrevOffset[j] = (BaseAnimLocal[bi].GetRotation().Inverse() * BoneLocal[bi].GetRotation()).GetNormalized();
		}
		State.PrevDiveRateDegPerSec = 0.f;
		State.bValid = true;
		return;
	}

	// Pure frame-rate-independent angular rates (deg/s * PoseDt, NO per-frame cap):
	// - Hips & knees: smooth ONLY the non-kick layer offset (BaseAnimLocal^-1 * FinalLocal) so ordinary
	//   flutter kick, walk and turn pass through with 0% amplitude loss and 0 frames of lag at 30/60/120 fps.
	// - Pelvis & spine: carry no kick oscillation, so smoothing their drawn rotation removes both layer
	//   handovers and base turn-bank/floor-cut snaps.
	// - Dive: allows up to 295 deg/s with smooth acceleration.
	const float OrdTorsoRate = 85.f;
	const float OrdHipOffRate = 85.f;
	const float OrdKneeOffRate = 240.f;
	const float DiveRateCap = bIsDive ? FMath::Min(295.f, State.PrevDiveRateDegPerSec + 2400.f * PoseDt) : OrdTorsoRate;

	const FQuat PrePelvisQ = BoneLocal[static_cast<int32>(Tracked[0])].GetRotation();
	const FQuat PreSpineQ  = BoneLocal[static_cast<int32>(Tracked[1])].GetRotation();

	bool bAnyChanged = false;
	bool bTorsoChanged = false;
	float CurDiveRate = 0.f;

	// Smooth ONLY the layer offset (BaseAnimLocal^-1 * FinalLocal) for Pelvis & Spine as well,
	// so base turn bank (up to 175 deg/s) and signal poses pass through untouched.
	for (int32 j = 0; j < 2; ++j)
	{
		const int32 bi = static_cast<int32>(Tracked[j]);
		const FQuat BaseQ = BaseAnimLocal[bi].GetRotation();
		const FQuat CurOff = (BaseQ.Inverse() * BoneLocal[bi].GetRotation()).GetNormalized();
		const float DeltaDeg = QuatDeltaDeg(State.PrevOffset[j], CurOff);
		const float MaxDeg = (bIsDive ? DiveRateCap : OrdTorsoRate) * PoseDt;
		float AppliedDeg = DeltaDeg;
		FQuat FinalOff = CurOff;
		if (DeltaDeg > MaxDeg && DeltaDeg > 1e-3f)
		{
			const float Alpha = FMath::Clamp(MaxDeg / DeltaDeg, 0.f, 1.f);
			FinalOff = FQuat::Slerp(State.PrevOffset[j], CurOff, Alpha).GetNormalized();
			BoneLocal[bi].SetRotation((BaseQ * FinalOff).GetNormalized());
			AppliedDeg = MaxDeg;
			bAnyChanged = true;
			bTorsoChanged = true;
		}
		// Safety cap on final drawn Pelvis/Spine at 175 deg/s (= TurnRollSpeed) so healthy turn
		// banks pass untouched while single-frame reach/head-kit/floor scale drops cannot jump.
		if (!bIsDive)
		{
			const FQuat CurRot = BoneLocal[bi].GetRotation();
			const float AbsDelta = QuatDeltaDeg(State.PrevRot[j], CurRot);
			const float AbsMax = 175.f * PoseDt;
			if (AbsDelta > AbsMax && AbsDelta > 1e-3f)
			{
				const float Alpha = FMath::Clamp(AbsMax / AbsDelta, 0.f, 1.f);
				const FQuat ClampedRot = FQuat::Slerp(State.PrevRot[j], CurRot, Alpha).GetNormalized();
				BoneLocal[bi].SetRotation(ClampedRot);
				FinalOff = (BaseQ.Inverse() * ClampedRot).GetNormalized();
				bAnyChanged = true;
				bTorsoChanged = true;
			}
		}
		if (bIsDive && j == 0) { CurDiveRate = FMath::Max(CurDiveRate, AppliedDeg / PoseDt); }
		State.PrevRot[j] = BoneLocal[bi].GetRotation();
		State.PrevOffset[j] = FinalOff;
	}

	for (int32 j = 2; j < 6; ++j)
	{
		const int32 bi = static_cast<int32>(Tracked[j]);
		const FQuat BaseQ = BaseAnimLocal[bi].GetRotation();
		const FQuat CurRot = BoneLocal[bi].GetRotation();
		const FQuat CurOff = (BaseQ.Inverse() * CurRot).GetNormalized();
		const float DeltaDeg = QuatDeltaDeg(State.PrevOffset[j], CurOff);
		const float ActualStepDeg = QuatDeltaDeg(State.PrevRot[j], CurRot);
		const float Rate = bIsDive ? DiveRateCap : (j < 4 ? OrdHipOffRate : OrdKneeOffRate);
		const float MaxDeg = Rate * PoseDt;
		float AppliedDeg = DeltaDeg;
		FQuat FinalOff = CurOff;
		if (DeltaDeg > MaxDeg && ActualStepDeg > MaxDeg && DeltaDeg > 1e-3f)
		{
			const float Alpha = FMath::Clamp(MaxDeg / DeltaDeg, 0.f, 1.f);
			FinalOff = FQuat::Slerp(State.PrevOffset[j], CurOff, Alpha).GetNormalized();
			BoneLocal[bi].SetRotation((BaseQ * FinalOff).GetNormalized());
			AppliedDeg = MaxDeg;
			bAnyChanged = true;
		}
		if (bIsDive && (j == 2 || j == 3)) { CurDiveRate = FMath::Max(CurDiveRate, AppliedDeg / PoseDt); }
		State.PrevRot[j] = BoneLocal[bi].GetRotation();
		State.PrevOffset[j] = FinalOff;
	}

	State.PrevDiveRateDegPerSec = bIsDive ? CurDiveRate : 0.f;
	State.PrevActorLoc = Loc;

	if (bAnyChanged)
	{
		BoneBody[0] = FTransform::Identity;
		for (int32 b = 1; b < NumBones; ++b)
		{
			BoneBody[b] = BoneLocal[b] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(b)];
		}

		// Preserve 0.0 cm StickHand gameplay lock when non-dive Pelvis/Spine offset is smoothed
		// (during a dive, StickVisualRoot tracks drawn BoneBody[StickHand] while DiveSurfaceState is active),
		// and enforce the <= 44.8 deg wrist limit in both dive and non-dive frames.
		if (bTorsoChanged && !Swimmer->bReferee)
		{
			const bool bLeftStick = Swimmer->IsLeftHanded();
			const int32 ShIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR);
			const int32 ElIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowL    : ESnkBodyBone::ElbowR);
			const int32 HaIdx = static_cast<int32>(bLeftStick ? ESnkBodyBone::HandL     : ESnkBodyBone::HandR);
			if (!bIsDive)
			{
				const double L1 = FVector::Distance(UnrolledBody[ElIdx].GetLocation(), UnrolledBody[ShIdx].GetLocation());
				const double L2 = FVector::Distance(UnrolledBody[HaIdx].GetLocation(), UnrolledBody[ElIdx].GetLocation());
				const double BaseTwistRad = ExtractZTwistRadians(BaseAnimLocal[HaIdx].GetRotation());
				SolveTwoBoneArmIK(ShIdx, ElIdx, HaIdx, UnrolledBody[HaIdx], BaseTwistRad, L1, L2, 0.f, 44.8f, BoneLocal, BoneBody);
			}
			float PostW = 0.f, PostE = 0.f;
			MeasureArmBends(BoneBody, ShIdx, ElIdx, HaIdx, PostW, PostE);
			if (PostW > 44.8f)
			{
				const FQuat HaQ = BoneLocal[HaIdx].GetRotation();
				const double Ang = HaQ.AngularDistance(FQuat::Identity);
				if (Ang > 1e-4)
				{
					const float Keep = FMath::Clamp(static_cast<float>(FMath::DegreesToRadians(44.5) / Ang), 0.f, 1.f);
					BoneLocal[HaIdx].SetRotation(FQuat::Slerp(FQuat::Identity, HaQ, Keep).GetNormalized());
					BoneBody[HaIdx] = BoneLocal[HaIdx] * BoneBody[ElIdx];
				}
			}
		}
	}
}
