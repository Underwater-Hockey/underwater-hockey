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
		int32 UprightLogCount = 0;
		float MaxJointStepDeg = 0.f;
		float MaxTorsoShiftStepCm = 0.f;
		FString MaxJointStepName;
	};

	FOverlapAccumulator GOverlap;

	FQuat AxisAngleVecDegToQuat(const FVector& VecDeg)
	{
		const double Deg = VecDeg.Size();
		if (Deg < 1e-3) { return FQuat::Identity; }
		return FQuat(VecDeg / Deg, FMath::DegreesToRadians(Deg));
	}

	FVector ClampVecLen(const FVector& V, double MaxLen)
	{
		const double Len = V.Size();
		return (Len > MaxLen && Len > 1e-6) ? (V * (MaxLen / Len)) : V;
	}

	float SmoothScalarCapped(float Current, float Target, float Dt, float RateIn, float RateOut, float MaxDegPerFrame, float& OutStep)
	{
		const bool bIncreasing = FMath::Abs(Target) > FMath::Abs(Current);
		const float Alpha = 1.f - FMath::Exp(-Dt * (bIncreasing ? RateIn : RateOut));
		const float Desired = FMath::Lerp(Current, Target, Alpha);
		const float Delta = FMath::Clamp(Desired - Current, -MaxDegPerFrame, MaxDegPerFrame);
		OutStep = FMath::Abs(Delta);
		return Current + Delta;
	}

	FVector SmoothVecCapped(const FVector& Current, const FVector& Target, float Dt, float RateIn, float RateOut, double MaxPerFrame, float& OutStep)
	{
		const bool bIncreasing = Target.SizeSquared() > Current.SizeSquared();
		const float Alpha = 1.f - FMath::Exp(-Dt * (bIncreasing ? RateIn : RateOut));
		const FVector Desired = FMath::Lerp(Current, Target, Alpha);
		const FVector Delta = ClampVecLen(Desired - Current, MaxPerFrame);
		OutStep = static_cast<float>(Delta.Size());
		return Current + Delta;
	}

	void SolveTwoBoneArmIK(
		int32 RootIdx, int32 MidIdx, int32 EndIdx,
		const FTransform& TargetEnd,
		double L1, double L2, float ElbowSwivelDeg,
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

	// Apply a given FSnkPackSepState onto base BoneLocal/BoneBody, locking StickHand to StickHandTarget.
	void ApplyStateToPose(
		bool bReferee,
		const FTransform& BodyWorld,
		ESnkBodyBone StickShB, ESnkBodyBone StickElB, ESnkBodyBone StickHaB,
		ESnkBodyBone FreeShB, ESnkBodyBone FreeElB, ESnkBodyBone FreeHaB,
		const FTransform& StickHandTarget,
		double StickL1, double StickL2, double MaxStickReach,
		const FSnkPackSepState& S,
		FTransform (&BoneLocal)[FSnorkelerPackContact::NumBones],
		FTransform (&BoneBody)[FSnorkelerPackContact::NumBones])
	{
		if (S.IsNearlyZero()) { return; }

		const int32 PelvisIdx = static_cast<int32>(ESnkBodyBone::Pelvis);
		const int32 SpineIdx  = static_cast<int32>(ESnkBodyBone::Spine);
		const int32 ChestIdx  = static_cast<int32>(ESnkBodyBone::Chest);

		const FQuat UprightQ(FVector::RightVector, FMath::DegreesToRadians(S.UprightFixDeg));
		const FQuat UpperTiltQ = FQuat(FVector::RightVector, FMath::DegreesToRadians(S.TorsoPitchDeg))
		                       * FQuat(FVector::ForwardVector, FMath::DegreesToRadians(-S.TorsoYawDeg));

		// Clamp only the component of torso shift that stretches past stick reach (plus 8 cm shoulder glide),
		// preserving 100% of perpendicular shift so the torso can still glide sideways/upward clear of neighbours!
		FVector EffectiveShift = BodyWorld.InverseTransformVectorNoScale(S.TorsoShiftWorld);
		const double MaxReachWithGlide = MaxStickReach + 7.5;
		if (!bReferee && !EffectiveShift.IsNearlyZero(0.05))
		{
			const FVector PelvisLoc = BoneBody[PelvisIdx].GetLocation();
			const FVector ShRel = BoneBody[static_cast<int32>(StickShB)].GetLocation() - PelvisLoc;
			const FVector RotSh = PelvisLoc + (UprightQ * UpperTiltQ).RotateVector(ShRel);
			const FVector HandLoc = StickHandTarget.GetLocation();
			if (FVector::Distance(RotSh + EffectiveShift, HandLoc) > MaxReachWithGlide)
			{
				const FVector FromHand = (RotSh + EffectiveShift) - HandLoc;
				const double Len = FromHand.Size();
				if (Len > 1e-3)
				{
					const FVector ClampedSh = HandLoc + FromHand * (MaxReachWithGlide / Len);
					EffectiveShift = ClampedSh - RotSh;
				}
			}
		}

		// 1. Pelvis translation + UprightFix pitch
		if (!EffectiveShift.IsNearlyZero(0.05) || FMath::Abs(S.UprightFixDeg) > 0.05f)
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
		if (FMath::Abs(S.TorsoPitchDeg) > 0.05f || FMath::Abs(S.TorsoYawDeg) > 0.05f)
		{
			const FQuat HalfTilt = FQuat(FVector::RightVector, FMath::DegreesToRadians(S.TorsoPitchDeg * 0.5f))
			                     * FQuat(FVector::ForwardVector, FMath::DegreesToRadians(-S.TorsoYawDeg * 0.5f));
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

		// 3. Stick arm: glide shoulder toward hand if needed (<= 7.5 cm) and 2-bone IK to lock StickHand 0.0 cm
		if (!bReferee)
		{
			const int32 ShIdx = static_cast<int32>(StickShB);
			const FVector ShLoc = BoneBody[ShIdx].GetLocation();
			const FVector HandLoc = StickHandTarget.GetLocation();
			const double Dist = FVector::Distance(ShLoc, HandLoc);
			if (Dist > MaxStickReach && Dist > 1e-3)
			{
				const double Glide = FMath::Min(Dist - MaxStickReach, 7.5);
				const FVector GlideVec = ((HandLoc - ShLoc) / Dist) * Glide;
				BoneBody[ShIdx].SetLocation(ShLoc + GlideVec);
				BoneLocal[ShIdx] = BoneBody[ShIdx] * BoneBody[ChestIdx].Inverse();
				BoneBody[static_cast<int32>(StickElB)] = BoneLocal[static_cast<int32>(StickElB)] * BoneBody[ShIdx];
				BoneBody[static_cast<int32>(StickHaB)] = BoneLocal[static_cast<int32>(StickHaB)] * BoneBody[static_cast<int32>(StickElB)];
			}
			SolveTwoBoneArmIK(
				ShIdx, static_cast<int32>(StickElB), static_cast<int32>(StickHaB),
				StickHandTarget, StickL1, StickL2, S.StickElbowSwivelDeg, BoneLocal, BoneBody);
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

		// 5. Leg & fin separation (L=0, R=1)
		for (int32 Side = 0; Side < 2; ++Side)
		{
			if (!S.LegHipRotVecDeg[Side].IsNearlyZero(0.05) || FMath::Abs(S.LegKneeDeg[Side]) > 0.05f || FMath::Abs(S.LegAnkleDeg[Side]) > 0.05f)
			{
				const int32 HipIdx   = static_cast<int32>(Side == 0 ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
				const int32 KneeIdx  = static_cast<int32>(Side == 0 ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
				const int32 AnkleIdx = static_cast<int32>(Side == 0 ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);
				const FQuat HipQ = AxisAngleVecDegToQuat(S.LegHipRotVecDeg[Side]);
				BoneBody[HipIdx].SetRotation((HipQ * BoneBody[HipIdx].GetRotation()).GetNormalized());
				BoneLocal[HipIdx] = BoneBody[HipIdx] * BoneBody[PelvisIdx].Inverse();
				BoneBody[KneeIdx] = BoneLocal[KneeIdx] * BoneBody[HipIdx];
				if (FMath::Abs(S.LegKneeDeg[Side]) > 0.05f)
				{
					const FQuat KneeQ(FVector::RightVector, FMath::DegreesToRadians(S.LegKneeDeg[Side]));
					BoneLocal[KneeIdx].SetRotation((BoneLocal[KneeIdx].GetRotation() * KneeQ).GetNormalized());
					BoneBody[KneeIdx] = BoneLocal[KneeIdx] * BoneBody[HipIdx];
				}
				BoneBody[AnkleIdx] = BoneLocal[AnkleIdx] * BoneBody[KneeIdx];
				if (FMath::Abs(S.LegAnkleDeg[Side]) > 0.05f)
				{
					const FQuat AnkleQ(FVector::RightVector, FMath::DegreesToRadians(S.LegAnkleDeg[Side]));
					BoneLocal[AnkleIdx].SetRotation((BoneLocal[AnkleIdx].GetRotation() * AnkleQ).GetNormalized());
					BoneBody[AnkleIdx] = BoneLocal[AnkleIdx] * BoneBody[KneeIdx];
				}
			}
		}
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
			ProperTilt = 90.f - FMath::Clamp(ProperPitch, -42.f, 42.f);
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

	// Apply CURRENT smoothed State to measure exact residual overlap
	ApplyStateToPose(Swimmer->bReferee, BodyWorld, StickShB, StickElB, StickHaB, FreeShB, FreeElB, FreeHaB,
		StickHandTarget, StickL1, StickL2, MaxStickReach, State, BoneLocal, BoneBody);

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
		TargetTorsoShiftWorld = ClampVecLen(State.TorsoShiftWorld + ResTorsoPushW, 56.0);
		const FVector BasePelvisW = BodyWorld.TransformPosition(BaseBody[static_cast<int32>(ESnkBodyBone::Pelvis)].GetLocation());
		if (BasePelvisW.Z + TargetTorsoShiftWorld.Z < FloorZ + 18.0)
		{
			TargetTorsoShiftWorld.Z = FMath::Max(0.0, (FloorZ + 18.0) - BasePelvisW.Z);
		}
		if (BasePelvisW.Z + TargetTorsoShiftWorld.Z > WaterZ - 14.0)
		{
			TargetTorsoShiftWorld.Z = FMath::Min(0.0, (WaterZ - 14.0) - BasePelvisW.Z);
		}
	}
	if (!ResUpperPushW.IsNearlyZero(1e-3))
	{
		const FVector UpperB = BodyWorld.InverseTransformVectorNoScale(ResUpperPushW);
		TargetTorsoPitchDeg = FMath::Clamp(State.TorsoPitchDeg + static_cast<float>(UpperB.X) * 1.35f, -32.f, 32.f);
		TargetTorsoYawDeg   = FMath::Clamp(State.TorsoYawDeg   + static_cast<float>(UpperB.Y) * 1.35f, -34.f, 34.f);
	}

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
		const float DeltaDeg = FMath::Clamp(ResFreeMaxDepth * 3.4f, 0.f, 40.f);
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
			const float DeltaDeg = FMath::Clamp(ResLegMaxDepth[Side] * 2.5f, 0.f, 30.f);
			TargetLegRotVec[Side] = ClampVecLen(State.LegHipRotVecDeg[Side] + Axis * DeltaDeg, 68.0);
			if (ResLegDistalDepth[Side] > 0.f || ResLegMaxDepth[Side] > 3.f)
			{
				const float KD = FMath::Max(ResLegDistalDepth[Side], ResLegMaxDepth[Side] * 0.7f);
				TargetLegKnee[Side] = FMath::Clamp(State.LegKneeDeg[Side] + KD * 4.2f, 0.f, 88.f);
				if (ResLegFinDepth[Side] > 0.f)
				{
					TargetLegAnkle[Side] = FMath::Clamp(State.LegAnkleDeg[Side] + ResLegFinDepth[Side] * 3.0f, 0.f, 34.f);
				}
			}
		}
	}

	// ---- 4. Smooth and hard per-frame cap every DOF (<= 4.5 deg/frame, <= 2.4 cm/frame) ----
	float Step = 0.f;
	auto TrackDeg = [&](const TCHAR* Name, float Val)
	{
		if (Val > GOverlap.MaxJointStepDeg)
		{
			GOverlap.MaxJointStepDeg = Val;
			GOverlap.MaxJointStepName = Name;
		}
	};

	float ShiftStep = 0.f;
	State.TorsoShiftWorld = SmoothVecCapped(State.TorsoShiftWorld, TargetTorsoShiftWorld, PoseDt, 34.f, 6.f, 7.5, ShiftStep);
	GOverlap.MaxTorsoShiftStepCm = FMath::Max(GOverlap.MaxTorsoShiftStepCm, ShiftStep);

	State.UprightFixDeg = SmoothScalarCapped(State.UprightFixDeg, TargetUprightFixDeg, PoseDt, 18.f, 5.f, 5.5f, Step);
	TrackDeg(TEXT("UprightFix"), Step);
	State.TorsoPitchDeg = SmoothScalarCapped(State.TorsoPitchDeg, TargetTorsoPitchDeg, PoseDt, 20.f, 6.f, 5.2f, Step);
	TrackDeg(TEXT("TorsoPitch"), Step);
	State.TorsoYawDeg = SmoothScalarCapped(State.TorsoYawDeg, TargetTorsoYawDeg, PoseDt, 20.f, 6.f, 5.2f, Step);
	TrackDeg(TEXT("TorsoYaw"), Step);

	State.FreeArmRotVecDeg = SmoothVecCapped(State.FreeArmRotVecDeg, TargetFreeRotVec, PoseDt, 26.f, 6.5f, 7.0, Step);
	TrackDeg(TEXT("FreeShoulder"), Step);
	State.FreeElbowDeg = SmoothScalarCapped(State.FreeElbowDeg, TargetFreeElbow, PoseDt, 26.f, 6.5f, 7.0f, Step);
	const float TargetStickSwivel = bStickNear ? FMath::Clamp(State.StickElbowSwivelDeg + ResStickSwivel, -42.f, 42.f) : 0.f;
	State.StickElbowSwivelDeg = SmoothScalarCapped(State.StickElbowSwivelDeg, TargetStickSwivel, PoseDt, 20.f, 6.f, 5.0f, Step);
	TrackDeg(TEXT("StickElbowSwivel"), Step);
	TrackDeg(TEXT("FreeElbow"), Step);

	for (int32 Side = 0; Side < 2; ++Side)
	{
		State.LegHipRotVecDeg[Side] = SmoothVecCapped(State.LegHipRotVecDeg[Side], TargetLegRotVec[Side], PoseDt, 26.f, 6.5f, 7.0, Step);
		TrackDeg(Side == 0 ? TEXT("HipL") : TEXT("HipR"), Step);
		State.LegKneeDeg[Side] = SmoothScalarCapped(State.LegKneeDeg[Side], TargetLegKnee[Side], PoseDt, 26.f, 6.5f, 7.0f, Step);
		TrackDeg(Side == 0 ? TEXT("KneeL") : TEXT("KneeR"), Step);
		State.LegAnkleDeg[Side] = SmoothScalarCapped(State.LegAnkleDeg[Side], TargetLegAnkle[Side], PoseDt, 24.f, 6.5f, 6.0f, Step);
		TrackDeg(Side == 0 ? TEXT("AnkleL") : TEXT("AnkleR"), Step);
	}

	// ---- 5. Re-apply updated State onto clean BaseLocal/BaseBody and update cache ----
	for (int32 b = 0; b < NumBones; ++b)
	{
		BoneLocal[b] = BaseLocal[b];
		BoneBody[b]  = BaseBody[b];
	}
	ApplyStateToPose(Swimmer->bReferee, BodyWorld, StickShB, StickElB, StickHaB, FreeShB, FreeElB, FreeHaB,
		StickHandTarget, StickL1, StickL2, MaxStickReach, State, BoneLocal, BoneBody);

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
		TEXT("[PackOverlapSummary] reason=%s play_s=%.2f frames=%lld total_pair_cm_per_s=%.3f total_cap_cm_per_s=%.3f pairs_gt5cm_samples=%lld pairs_gt5cm_sec=%.3f pairs_gt5cm_per_s=%.3f worst_cm=%.2f worst_parts=%s worst_t=%.2f upright_bottom_s=%.2f max_joint_step_deg=%.2f max_joint=%s max_shift_step_cm=%.2f buckets(tt=%.2f tl=%.2f ll=%.2f arm=%.2f)"),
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
		GOverlap.MaxJointStepDeg,
		*GOverlap.MaxJointStepName,
		GOverlap.MaxTorsoShiftStepCm,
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
	float DeltaSeconds)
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

	if (Swimmer->GetSwimState() == ESwimState::Underwater && !Swimmer->bReferee)
	{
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
					GOverlap.UprightNearBottomSec += FMath::Clamp(static_cast<double>(DeltaSeconds), 0.0, 0.1);
					if (GOverlap.UprightLogCount < 25)
					{
						GOverlap.UprightLogCount++;
						const FVector Vel = Swimmer->GetVelocity();
						const FVector LocalVel = Swimmer->GetActorQuat().UnrotateVector(Vel);
						UE_LOG(LogTemp, Display,
							TEXT("[PackUprightDiag] t=%.2f name=%s drawnTilt=%.1f clr=%.1f speed=%.1f localVel=(%.1f,%.1f,%.1f)"),
							NowTime, *Swimmer->GetName(), DrawnTiltFromVertical, Clearance,
							Vel.Size(), LocalVel.X, LocalVel.Y, LocalVel.Z);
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
