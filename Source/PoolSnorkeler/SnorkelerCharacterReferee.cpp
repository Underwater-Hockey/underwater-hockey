// Underwater Hockey - water-referee kit and hand-signal poses for ASnorkelerCharacter.
//
// Everything referee-only lives here (docs/referees.md "Kit and signal poses"):
//   - ApplyRefereeKit(): red cap, orange gloves on both hands, an orange shirt, pusher hidden. The
//     open right hand, the gloved left hand and the shirt are sections of the skinned body, which
//     BeginPlay builds with bReferee (SnorkelerBodyMesh.cpp); this file only tints them.
//   - SetSignal() / UpdateSignalPose(): READY (right arm straight up), STOP (right arm up, waved
//     side to side), GOAL (both arms up), blended in and out over 0.25 s, body driven upright. The
//     "right" arm is the stick-side arm, so a left-handed pawn signals with its left
//     (docs/player_profile.md); referees are spawned right-handed.
//
// NOTE on unity builds: this file is compiled into the same translation unit as
// SnorkelerCharacter.cpp, so every file-local helper here carries a "Ref" prefix to stay clear of
// that file's anonymous-namespace MakePart / MakeJoint / Ramp01 / BlendRot.

#include "SnorkelerCharacter.h"
#include "PoolSnorkeler.h"

#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	// ---- signal tuning ----------------------------------------------------------
	/** Arms swing up / down at this rate (1/s): 4 -> the doc's 0.25 s blend. */
	constexpr float RefSignalBlendRate = 4.f;
	/** STOP wave: shoulder roll oscillation, deg either side, at RefWaveHz. */
	constexpr float RefWaveAmplitudeDeg = 35.f;
	constexpr float RefWaveHz = 3.f;
	/** Shoulder pitch that points the upper arm straight along body +Z (limbs hang along -Z at rest). */
	constexpr float RefArmUpPitch = 180.f;

	/** Per-arm blend state for the signal poses. SignalBlend (a member) is the RIGHT arm - it is up
	    in every signal - but the left arm is only up for GOAL and the wave only runs for STOP, and
	    they need their own 0.25 s fades so STOP -> GOAL -> None never pops. Kept file-static
	    (keyed by a weak pointer, pruned as pawns die) rather than as new header members, so the
	    header the core agent owns stays untouched; the entry only exists while a signal is active
	    or fading. Two float members on ASnorkelerCharacter would replace this. */
	struct FRefSignalArms
	{
		float LeftUp = 0.f;     // 0..1 - left arm raised (GOAL)
		float Wave = 0.f;       // 0..1 - wave amplitude (STOP)
		float WavePhase = 0.f;  // radians, continuous across frames
	};
	TMap<TWeakObjectPtr<ASnorkelerCharacter>, FRefSignalArms> GRefSignalArms;

	FRefSignalArms& RefFindOrAddArms(ASnorkelerCharacter* Who)
	{
		const TWeakObjectPtr<ASnorkelerCharacter> Key(Who);
		if (FRefSignalArms* Found = GRefSignalArms.Find(Key)) { return *Found; }
		// A new entry: drop whatever dead pawns left behind (PIE restarts, removed referees).
		for (auto It = GRefSignalArms.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid()) { It.RemoveCurrent(); }
		}
		return GRefSignalArms.Add(Key, FRefSignalArms());
	}

	/** Component-wise rotator blend (pitch / yaw / roll independently). Deliberately NOT a quaternion
	    slerp: from the trailing arm (pitch -8) to straight up (180) the shortest quaternion arc goes
	    BACKWARDS over the shoulder; the component lerp swings the arm forward and up, as a person does. */
	FRotator RefLerpRot(const FRotator& A, const FRotator& B, float T)
	{
		return FRotator(FMath::Lerp(A.Pitch, B.Pitch, T), FMath::Lerp(A.Yaw, B.Yaw, T), FMath::Lerp(A.Roll, B.Roll, T));
	}

}

// ---------------------------------------------------------------------------
// Kit
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::ApplyRefereeKit()
{
	if (!bReferee) { return; }

	// Same material path as ApplyGearMaterials: M_Plastic's Color / Roughness through a dynamic
	// instance, engine basic-shape material if the project one is missing, nothing fatal either way.
	UMaterialInterface* Base = GearMaterial.LoadSynchronous();
	if (!Base)
	{
		Base = Cast<UMaterialInterface>(StaticLoadObject(UMaterialInterface::StaticClass(), nullptr,
			TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet));
	}
	auto MID = [&](const FLinearColor& C, float Roughness) -> UMaterialInterface*
	{
		if (!Base) { return nullptr; }
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, this);
		M->SetVectorParameterValue(TEXT("Color"), C);
		M->SetScalarParameterValue(TEXT("Roughness"), Roughness);
		return M;
	};
	UMaterialInterface* CapCol   = MID(RefereeCapColor, 0.45f);
	UMaterialInterface* GloveCol = MID(GetResolvedGloveColor(), 0.55f);
	UMaterialInterface* VestCol  = MID(RefereeVestColor, 0.9f);

	// ---- tints: re-applied on every call, so SetTeam -> ApplyGearMaterials can never leave the
	//      referee in team colours (ApplyGearMaterials calls back in here once play has begun) ----
	// Red cap WITH its ear guards (CMAS 12.5.2 "a red cap with ear protectors"); mask, lens, strap
	// and snorkel keep the standard kit colours. The jammers stay in the dark suit colour.
	if (CapCol)
	{
		for (UStaticMeshComponent* C : GearMeshes)
		{
			if (C && C->GetName().StartsWith(TEXT("Cap"))) { C->SetMaterial(0, CapCol); }
		}
	}
	// The skinned body was built with bReferee (BeginPlay): an OPEN right hand (fingers together for
	// READY / STOP) and the left hand both in the glove section, and a sleeveless shirt over the torso
	// in the shirt section - the "distinguishable shirt" the vest used to stand in for. Material slots
	// can be set before the sections exist, so this is safe at any point in the pawn's life.
	if (SkinnedBody)
	{
		if (GloveCol) { SkinnedBody->SetMaterial(static_cast<int32>(ESnkBodySection::Glove), GloveCol); }
		if (VestCol)  { SkinnedBody->SetMaterial(static_cast<int32>(ESnkBodySection::Top), VestCol); }
	}

	// ---- pusher: a referee carries nothing. bHiddenInGame is what actually sticks - UpdateGear
	//      re-shows StickMeshes every tick in the water, but only through SetVisibility. ----
	for (UStaticMeshComponent* C : StickMeshes)
	{
		if (C) { C->SetVisibility(false); C->SetHiddenInGame(true); }
	}

	UE_LOG(LogSnorkeler, Verbose, TEXT("Referee kit applied to %s: red cap, orange gloves, orange shirt, pusher hidden."), *GetName());
}

// ---------------------------------------------------------------------------
// Signals
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::SetSignal(ESnorkelerSignal Signal, float Seconds)
{
	if (Signal == ESnorkelerSignal::None)
	{
		CurrentSignal = ESnorkelerSignal::None;
		SignalSecondsLeft = 0.f;
		return;
	}
	CurrentSignal = Signal;
	// Seconds <= 0 holds the signal until SetSignal(None) or another signal replaces it.
	SignalSecondsLeft = (Seconds > 0.f) ? Seconds : -1.f;
}

void ASnorkelerCharacter::UpdateSignalPose(float DeltaSeconds)
{
	if (DeltaSeconds <= 0.f) { return; }

	// ---- timer ----------------------------------------------------------------
	if (CurrentSignal != ESnorkelerSignal::None && SignalSecondsLeft > 0.f)
	{
		SignalSecondsLeft -= DeltaSeconds;
		if (SignalSecondsLeft <= 0.f)
		{
			SignalSecondsLeft = 0.f;
			CurrentSignal = ESnorkelerSignal::None;
		}
	}
	const bool bSignalling = (CurrentSignal != ESnorkelerSignal::None);

	// Nothing held and nothing still fading: the cheap path every player pawn takes every tick.
	// (The per-arm state below never outlives SignalBlend - it rises no earlier and decays at the
	// same rate - so a zero SignalBlend means the left arm and the wave are already at zero too.)
	if (!bSignalling && SignalBlend <= 0.f) { return; }

	// ---- blends ---------------------------------------------------------------
	// Constant-rate, so a signal is fully up / fully down 0.25 s after it starts / ends.
	FRefSignalArms& Arms = RefFindOrAddArms(this);
	if (bSignalling && SignalBlend <= 0.f)
	{
		// A fresh signal after a complete fade: start clean.
		Arms = FRefSignalArms();
	}
	SignalBlend = FMath::FInterpConstantTo(SignalBlend, bSignalling ? 1.f : 0.f, DeltaSeconds, RefSignalBlendRate);
	Arms.LeftUp = FMath::FInterpConstantTo(Arms.LeftUp, (CurrentSignal == ESnorkelerSignal::Goal) ? 1.f : 0.f, DeltaSeconds, RefSignalBlendRate);
	Arms.Wave   = FMath::FInterpConstantTo(Arms.Wave,   (CurrentSignal == ESnorkelerSignal::Stop) ? 1.f : 0.f, DeltaSeconds, RefSignalBlendRate);
	if (Arms.Wave > 0.f)
	{
		Arms.WavePhase = FMath::Fmod(Arms.WavePhase + 2.f * UE_PI * RefWaveHz * DeltaSeconds, 2.f * UE_PI);
	}
	else
	{
		Arms.WavePhase = 0.f;
	}

	// ---- arms: override what UpdateBodyAnimation just wrote to the joints ------------------
	// Joint space: limbs hang along the parent's -Z, a positive pitch swings them forward, so pitch
	// 180 about the body's right axis points the upper arm along body +Z. The pose members
	// (PoseStickShoulder etc.) are the base the animation keeps interpolating - they are read, never
	// written, so the arms come back down onto whatever the swim / walk pose is by then.
	// The signalling arm is the stick-side arm (the right one, or the left for a left-handed pawn). Both
	// the poses and the signal targets are in the right-handed frame; ToHandSide mirrors the blend onto
	// the pawn's actual arms, which is exact because a mirror is linear in pitch / yaw / roll.
	if (!bHasSkeletalBody && BodyRoot)
	{
		// STOP: the raised arm waves side to side - a roll about the shoulder's forward axis. The
		// FRotator composes roll first, then the 180 pitch, so the roll tips the UP-pointing arm
		// left / right about the body's forward axis, exactly the wave.
		const float WaveRoll = RefWaveAmplitudeDeg * FMath::Sin(Arms.WavePhase) * Arms.Wave;
		const FRotator ArmUpSignal(RefArmUpPitch, 0.f, WaveRoll);
		const FRotator ArmUpOther(RefArmUpPitch, 0.f, 0.f);
		const FRotator ElbowStraight = FRotator::ZeroRotator;

		USceneComponent* SignalShoulder = nullptr;
		USceneComponent* SignalElbow = nullptr;
		USceneComponent* SignalHand = nullptr;
		USceneComponent* OtherShoulder = nullptr;
		USceneComponent* OtherElbow = nullptr;
		USceneComponent* OtherHand = nullptr;
		GetArmJoints(true, SignalShoulder, SignalElbow, SignalHand);
		GetArmJoints(false, OtherShoulder, OtherElbow, OtherHand);

		if (SignalShoulder) { SignalShoulder->SetRelativeRotation(ToHandSide(RefLerpRot(PoseStickShoulder, ArmUpSignal, SignalBlend))); }
		if (SignalElbow)    { SignalElbow->SetRelativeRotation(ToHandSide(RefLerpRot(PoseStickElbow, ElbowStraight, SignalBlend))); }
		if (Arms.LeftUp > 0.f)
		{
			if (OtherShoulder) { OtherShoulder->SetRelativeRotation(ToHandSide(RefLerpRot(PoseFreeShoulder, ArmUpOther, Arms.LeftUp))); }
			if (OtherElbow)    { OtherElbow->SetRelativeRotation(ToHandSide(RefLerpRot(PoseFreeElbow, ElbowStraight, Arms.LeftUp))); }
		}
	}

	// ---- body upright ---------------------------------------------------------------------
	// UpdateMeshPose (earlier this tick) set GetMesh() to Tilt(CurrentTilt) * Base, pivoting about the
	// capsule centre with the soles MeshHalfHeight below it. Re-compose the same thing with the tilt
	// scaled toward 0 by the blend, so a signalling referee treads upright, head and shoulders out.
	// The feet are the limit: upright, they hang MeshHalfHeight (90) under the capsule centre, and a
	// capsule at the bottom is only 40 cm off the tile - so the upright weight fades out with the
	// floor clearance (full above 95 cm; a surfaced referee has ~235). The head look is untouched.
	if (USkeletalMeshComponent* MeshComp = GetMesh())
	{
		float UprightWeight = SignalBlend;
		if (SnorkelerMovement && SnorkelerMovement->bHasWater && GetSwimState() != ESwimState::None)
		{
			const float FloorZ = static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z);
			const float Clearance = static_cast<float>(GetActorLocation().Z) - FloorZ;
			const float SwimHalfHeight = 40.f;   // the in-water capsule half-height, see UpdateMeshPose
			const float FeetRoom = FMath::Clamp((Clearance - SwimHalfHeight) / FMath::Max(MeshHalfHeight + 5.f - SwimHalfHeight, 1.f), 0.f, 1.f);
			UprightWeight *= FeetRoom;
		}
		if (UprightWeight > 0.f)
		{
			const FQuat Base = FRotator(0.f, -90.f, 0.f).Quaternion();
			const FQuat Tilt(FVector::RightVector, FMath::DegreesToRadians(CurrentTilt * (1.f - UprightWeight)));
			MeshComp->SetRelativeRotation(Tilt * Base);
			MeshComp->SetRelativeLocation(-Tilt.RotateVector(FVector(0.f, 0.f, MeshHalfHeight)));
		}
	}

	// Fully faded and nothing held: drop the state so the map stays empty between signals.
	if (!bSignalling && SignalBlend <= 0.f)
	{
		GRefSignalArms.Remove(TWeakObjectPtr<ASnorkelerCharacter>(this));
	}
}
