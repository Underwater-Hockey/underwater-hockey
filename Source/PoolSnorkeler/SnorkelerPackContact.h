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
};
