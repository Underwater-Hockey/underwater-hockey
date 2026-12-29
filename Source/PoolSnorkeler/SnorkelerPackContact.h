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
	float UprightFixDeg = 0.f;
	float TorsoPitchDeg = 0.f;
	float TorsoYawDeg = 0.f;
	FVector FreeArmRotVecDeg = FVector::ZeroVector; // axis-angle vector in body space (deg)
	float FreeElbowDeg = 0.f;
	float StickElbowSwivelDeg = 0.f;
	FVector LegHipRotVecDeg[2] = { FVector::ZeroVector, FVector::ZeroVector }; // axis-angle vector in body space (deg)
	float LegKneeDeg[2] = { 0.f, 0.f };
	float LegAnkleDeg[2] = { 0.f, 0.f };

	void Reset()
	{
		TorsoShiftWorld = FVector::ZeroVector;
		UprightFixDeg = 0.f;
		TorsoPitchDeg = 0.f;
		TorsoYawDeg = 0.f;
		FreeArmRotVecDeg = FVector::ZeroVector;
		FreeElbowDeg = 0.f;
		StickElbowSwivelDeg = 0.f;
		LegHipRotVecDeg[0] = LegHipRotVecDeg[1] = FVector::ZeroVector;
		LegKneeDeg[0] = LegKneeDeg[1] = 0.f;
		LegAnkleDeg[0] = LegAnkleDeg[1] = 0.f;
	}

	bool IsNearlyZero() const
	{
		return TorsoShiftWorld.IsNearlyZero(0.05)
			&& FMath::Abs(UprightFixDeg) < 0.05f
			&& FMath::Abs(TorsoPitchDeg) < 0.05f
			&& FMath::Abs(TorsoYawDeg) < 0.05f
			&& FreeArmRotVecDeg.IsNearlyZero(0.05)
			&& FMath::Abs(FreeElbowDeg) < 0.05f
			&& FMath::Abs(StickElbowSwivelDeg) < 0.05f
			&& LegHipRotVecDeg[0].IsNearlyZero(0.05) && LegHipRotVecDeg[1].IsNearlyZero(0.05)
			&& FMath::Abs(LegKneeDeg[0]) < 0.05f && FMath::Abs(LegKneeDeg[1]) < 0.05f
			&& FMath::Abs(LegAnkleDeg[0]) < 0.05f && FMath::Abs(LegAnkleDeg[1]) < 0.05f;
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
		float DeltaSeconds);

	static void ResetMeasurement();
	static void DumpMeasurement(const TCHAR* Reason = TEXT("dump"));
};
