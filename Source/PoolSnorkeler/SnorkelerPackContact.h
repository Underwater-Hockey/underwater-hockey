#pragma once

#include "CoreMinimal.h"
#include "SnorkelerBodyMesh.h"

class ASnorkelerCharacter;
class UWorld;

enum class ESnkCapsulePart : uint8
{
	Head = 0,
	Chest,
	Pelvis,
	UpperArmL,
	LowerArmL,
	UpperArmR,
	LowerArmR,
	ThighL,
	ShinL,
	FinL,
	ThighR,
	ShinR,
	FinR,
	Count
};

struct FSnkCapsule
{
	FVector A = FVector::ZeroVector;
	FVector B = FVector::ZeroVector;
	float Radius = 0.f;
};

struct FSnkBodyCapsules
{
	static constexpr int32 NumCapsules = static_cast<int32>(ESnkCapsulePart::Count);

	FSnkCapsule Caps[NumCapsules];
	FVector BoundsCenter = FVector::ZeroVector;
	float BoundsRadius = 0.f;
	uint64 FrameNumber = 0;
	bool bValid = false;
	bool bLeftStick = false;
};

/** Per-swimmer smoothed visual-only pack separation state.
    All values are visual offsets applied only to BoneBody[] inside UpdateSkinnedBody(). */
struct FSnkPackSepState
{
	FVector TorsoShiftWorld = FVector::ZeroVector;
	FVector TorsoShiftVel = FVector::ZeroVector; // cm/s
	float UprightFixDeg = 0.f;
	float UprightFixVel = 0.f;                   // deg/s
	float TorsoPitchDeg = 0.f;
	float TorsoPitchVel = 0.f;                   // deg/s
	float TorsoYawDeg = 0.f;
	float TorsoYawVel = 0.f;                     // deg/s
	FVector FreeArmRotVecDeg = FVector::ZeroVector; // axis-angle vector in body space (deg)
	FVector FreeArmRotVel = FVector::ZeroVector;    // deg/s
	float FreeElbowDeg = 0.f;
	float FreeElbowVel = 0.f;                    // deg/s
	float StickElbowSwivelDeg = 0.f;
	float StickElbowSwivelVel = 0.f;             // deg/s
	FVector LegHipRotVecDeg[2] = { FVector::ZeroVector, FVector::ZeroVector }; // axis-angle vector in body space (deg)
	FVector LegHipRotVel[2] = { FVector::ZeroVector, FVector::ZeroVector };    // deg/s
	float LegKneeDeg[2] = { 0.f, 0.f };
	float LegKneeVel[2] = { 0.f, 0.f };          // deg/s
	float LegAnkleDeg[2] = { 0.f, 0.f };
	float LegAnkleVel[2] = { 0.f, 0.f };         // deg/s
	float WorldGuardTorsoScale = 1.f;
	float WorldGuardFreeArmScale = 1.f;
	float WorldGuardLegScale[2] = { 1.f, 1.f };

	void Reset()
	{
		TorsoShiftWorld = FVector::ZeroVector;
		TorsoShiftVel = FVector::ZeroVector;
		UprightFixDeg = 0.f;
		UprightFixVel = 0.f;
		TorsoPitchDeg = 0.f;
		TorsoPitchVel = 0.f;
		TorsoYawDeg = 0.f;
		TorsoYawVel = 0.f;
		FreeArmRotVecDeg = FVector::ZeroVector;
		FreeArmRotVel = FVector::ZeroVector;
		FreeElbowDeg = 0.f;
		FreeElbowVel = 0.f;
		StickElbowSwivelDeg = 0.f;
		StickElbowSwivelVel = 0.f;
		LegHipRotVecDeg[0] = LegHipRotVecDeg[1] = FVector::ZeroVector;
		LegHipRotVel[0] = LegHipRotVel[1] = FVector::ZeroVector;
		LegKneeDeg[0] = LegKneeDeg[1] = 0.f;
		LegKneeVel[0] = LegKneeVel[1] = 0.f;
		LegAnkleDeg[0] = LegAnkleDeg[1] = 0.f;
		LegAnkleVel[0] = LegAnkleVel[1] = 0.f;
		WorldGuardTorsoScale = 1.f;
		WorldGuardFreeArmScale = 1.f;
		WorldGuardLegScale[0] = WorldGuardLegScale[1] = 1.f;
	}

	bool IsNearlyZero(float Eps = 0.05f) const
	{
		return TorsoShiftWorld.IsNearlyZero(Eps)
			&& FMath::Abs(UprightFixDeg) < Eps
			&& FMath::Abs(TorsoPitchDeg) < Eps
			&& FMath::Abs(TorsoYawDeg) < Eps
			&& FreeArmRotVecDeg.IsNearlyZero(Eps)
			&& FMath::Abs(FreeElbowDeg) < Eps
			&& FMath::Abs(StickElbowSwivelDeg) < Eps
			&& LegHipRotVecDeg[0].IsNearlyZero(Eps) && LegHipRotVecDeg[1].IsNearlyZero(Eps)
			&& FMath::Abs(LegKneeDeg[0]) < Eps && FMath::Abs(LegKneeDeg[1]) < Eps
			&& FMath::Abs(LegAnkleDeg[0]) < Eps && FMath::Abs(LegAnkleDeg[1]) < Eps;
	}
};

/** Per-swimmer smoothed visual-only bottom posture state.
    All values are visual offsets applied only to BoneBody[] inside UpdateSkinnedBody(). */
struct FSnkBottomPostureState
{
	float Weight = 0.f;           // 0..1 eased settle weight (0.3-0.5 s ease-out)
	float DropCm = 0.f;           // smoothed downward world Z offset (cm)
	float KickPhase = 0.f;        // slower bottom flutter kick phase (rad)
	float FreeHandLiftCm = 0.f;   // smoothed free-hand floor clearance lift (cm)
	float LegLiftDeg[2] = { 0.f, 0.f }; // smoothed per-leg knee/hip clearance lift (deg)

	void Reset()
	{
		Weight = 0.f;
		DropCm = 0.f;
		FreeHandLiftCm = 0.f;
		LegLiftDeg[0] = LegLiftDeg[1] = 0.f;
	}

	bool IsActive() const
	{
		return Weight > 0.002f || DropCm > 0.05f || FreeHandLiftCm > 0.05f
			|| LegLiftDeg[0] > 0.05f || LegLiftDeg[1] > 0.05f;
	}

	bool IsNearlyZero(float Eps = 0.05f) const
	{
		return Weight <= (Eps * 0.04f) && DropCm <= Eps && FreeHandLiftCm <= Eps
			&& LegLiftDeg[0] <= Eps && LegLiftDeg[1] <= Eps;
	}
};

/** Visual-only pack contact measurement and separation helpers.
    Never modifies gameplay transforms, movement, capsules, AI, stick/hand, or FPV. */
/** Per-swimmer smoothed visual-only dive & surfacing posture state.
    All values are visual offsets applied only to BoneBody[] inside UpdateSkinnedBody(). */
struct FSnkDiveSurfaceState
{
	uint8 PrevSwimState = 0;      // ESwimState cast to uint8 (0=None, 1=Surface, 2=Underwater)
	bool bInitialized = false;
	FVector PrevActorLoc = FVector::ZeroVector;
	float SubmergedTime = 0.f;
	float DiveElapsed = -1.f;
	float SurfaceElapsed = -1.f;
	float SurfaceClearStrength = 0.f;
	float DiveWeight = 0.f;
	float SurfaceAscentWeight = 0.f;
	float SurfaceFloatWeight = 0.f;

	float PelvisPitchDeg = 0.f,    PelvisPitchVel = 0.f;
	float SpinePitchDeg = 0.f,     SpinePitchVel = 0.f;
	float NeckHeadPitchDeg = 0.f,  NeckHeadPitchVel = 0.f;
	float HipFlexDeg = 0.f,        HipFlexVel = 0.f;
	float KneeFlexDeg = 0.f,       KneeFlexVel = 0.f;
	float AnklePitchDeg = 0.f,     AnklePitchVel = 0.f;
	float StickArmLeadWeight = 0.f, StickArmLeadVel = 0.f;
	float DiveLiftZCm = 0.f,       DiveLiftZVel = 0.f;
	float RiseFinClearWeight = 0.f;
	float RiseFinWeightL = 0.f;
	float RiseFinWeightR = 0.f;
	float RiseExtraLiftZCm   = 0.f;
	float RiseExtraLiftZVel  = 0.f;
	float PrevDrawnPelvisZ   = 0.f;
	float PrevOffPelvisZ     = 0.f;
	float PrevCapsuleZ       = 0.f;
	bool  bPrevPelvisZValid  = false;
	float DolphinPhase = 0.f;

	void Reset()
	{
		PrevSwimState = 0;
		bInitialized = false;
		PrevActorLoc = FVector::ZeroVector;
		SubmergedTime = 0.f;
		DiveElapsed = -1.f;
		SurfaceElapsed = -1.f;
		SurfaceClearStrength = 0.f;
		DiveWeight = 0.f;
		SurfaceAscentWeight = 0.f;
		SurfaceFloatWeight = 0.f;
		PelvisPitchDeg = PelvisPitchVel = 0.f;
		SpinePitchDeg = SpinePitchVel = 0.f;
		NeckHeadPitchDeg = NeckHeadPitchVel = 0.f;
		HipFlexDeg = HipFlexVel = 0.f;
		KneeFlexDeg = KneeFlexVel = 0.f;
		AnklePitchDeg = AnklePitchVel = 0.f;
		StickArmLeadWeight = StickArmLeadVel = 0.f;
		DiveLiftZCm = DiveLiftZVel = 0.f;
		RiseFinClearWeight = RiseFinWeightL = RiseFinWeightR = 0.f;
		RiseExtraLiftZCm = RiseExtraLiftZVel = 0.f;
		PrevDrawnPelvisZ = PrevOffPelvisZ = PrevCapsuleZ = 0.f;
		bPrevPelvisZValid = false;
		DolphinPhase = 0.f;
	}

	bool IsNearlyZero(float Eps = 0.05f) const
	{
		return DiveWeight < Eps
			&& SurfaceAscentWeight < Eps
			&& SurfaceFloatWeight < Eps
			&& RiseFinClearWeight < Eps
			&& RiseFinWeightL < Eps
			&& RiseFinWeightR < Eps
			&& FMath::Abs(RiseExtraLiftZCm) < Eps
			&& FMath::Abs(PelvisPitchDeg) < Eps
			&& FMath::Abs(SpinePitchDeg) < Eps
			&& FMath::Abs(NeckHeadPitchDeg) < Eps
			&& FMath::Abs(HipFlexDeg) < Eps
			&& FMath::Abs(KneeFlexDeg) < Eps
			&& FMath::Abs(AnklePitchDeg) < Eps
			&& StickArmLeadWeight < Eps
			&& FMath::Abs(DiveLiftZCm) < Eps;
	}
};

/** Visual-only per-swimmer previous drawn pose for smooth angular rate limiting & layer handovers. */
struct FSnkPoseStepState
{
	FVector PrevActorLoc = FVector::ZeroVector;
	FQuat PrevRot[6] = {
		FQuat::Identity, FQuat::Identity, FQuat::Identity,
		FQuat::Identity, FQuat::Identity, FQuat::Identity
	};
	FQuat PrevOffset[6] = {
		FQuat::Identity, FQuat::Identity, FQuat::Identity,
		FQuat::Identity, FQuat::Identity, FQuat::Identity
	};
	float PrevDiveRateDegPerSec = 0.f;
	bool bValid = false;
};

class FSnorkelerPackContact
{
public:
	static constexpr int32 NumBones = static_cast<int32>(ESnkBodyBone::Count);

	static float ClosestPointsSegments(
		const FVector& A0, const FVector& A1,
		const FVector& B0, const FVector& B1,
		FVector& OutP, FVector& OutQ);

	static float CapsuleOverlap(
		const FSnkCapsule& A, const FSnkCapsule& B,
		FVector& OutPushDir, FVector& OutPointA, FVector& OutPointB);

	static void BuildCapsules(
		const FTransform (&BoneBody)[NumBones],
		const FTransform& BodyWorld,
		const FVector& RealFinTipL,
		const FVector& RealFinTipR,
		FSnkBodyCapsules& OutCaps);

	static const TCHAR* PartName(int32 Index);

	static bool IsOverlapLogEnabled();
	static bool IsSeparationEnabled();

	static void ApplyVisualSeparation(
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
		FSnkPackSepState& State);

	static void RecordFinalPoseForMeasurement(
		const ASnorkelerCharacter* Swimmer,
		const FTransform (&BoneBody)[NumBones],
		const FTransform& BodyWorld,
		const FVector& RealFinTipL,
		const FVector& RealFinTipR,
		float DeltaSeconds,
		bool bLeftStick = false);

	static void ResetMeasurement();
	static void DumpMeasurement(const TCHAR* Reason = TEXT("dump"));

	static bool IsBottomPostureEnabled();
	static bool IsBottomPostureLogEnabled();

	static void ApplyBottomPosture(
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
		FSnkBottomPostureState& State);

	static void RecordBottomPostureMeasurement(
		const ASnorkelerCharacter* Swimmer,
		bool bLeftStick,
		bool bFemale,
		float EffectiveRoll,
		float VisualYawRate,
		const FTransform (&BoneBody)[NumBones],
		const FTransform& BodyWorld,
		const FVector& RealFinTipL,
		const FVector& RealFinTipR,
		float BottomWeight = 0.f,
		bool bPackShifted = false,
		const FTransform* SameFrameOffBoneBody = nullptr);

	static void EnforceBottomFloorClearance(
		const ASnorkelerCharacter* Swimmer,
		bool bLeftStick,
		bool bFemale,
		float EffectiveRoll,
		const FTransform (&UnrolledBody)[NumBones],
		FTransform (&BoneLocal)[NumBones],
		FTransform (&BoneBody)[NumBones],
		const FTransform& BodyWorld,
		const FVector& RealFinTipL,
		const FVector& RealFinTipR);

	static void ResetBottomPostureMeasurement();
	static void DumpBottomPostureMeasurement(const TCHAR* Reason = TEXT("dump"));

	static bool IsDiveSurfacingEnabled();
	static bool IsDiveSurfacingLogEnabled();
	static void ResetDiveSurfacingMeasurement();
	static void DumpDiveSurfacingMeasurement(const TCHAR* Reason = TEXT("dump"));

	/** Visual-only dive (pike -> legs lift -> 1 dolphin kick -> flutter, stick arm leads) and
	    surfacing (look up -> head back for snorkel clear -> settle to prone float) layer.
	    Runs inside UpdateSkinnedBody() before bottom posture and pack separation. */
	static void ApplyDiveSurfacingPosture(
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
		FSnkDiveSurfaceState& State);

	static bool IsPoseStepLogEnabled();
	static void ResetPoseStepMeasurement();
	static void DumpPoseStepMeasurement(const TCHAR* Reason = TEXT("dump"));

	static void RecordPoseStepMeasurement(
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
		int32 DetailTier = 0,
		uint8 CutFlags = 0);

	/** Visual-only final angular step limiter for drawn Pelvis/Spine/Hips/Knees (smooths layer handovers and
	    keeps ordinary swimming/turning hips & pelvis <= 3 deg/frame at 30 fps while allowing dive's 295 deg/s
	    with smooth ease-in/out; preserves StickHand lock via 2-bone IK). */
	static void ApplyDrawnPoseStepLimiter(
		const ASnorkelerCharacter* Swimmer,
		const FTransform (&BaseAnimLocal)[NumBones],
		const FTransform (&UnrolledBody)[NumBones],
		FTransform (&BoneLocal)[NumBones],
		FTransform (&BoneBody)[NumBones],
		FSnkPoseStepState& State,
		bool bIsDive,
		float PoseDt);
};
