// PoolSnorkeler - water-referee kit and hand-signal poses for ASnorkelerCharacter.
//
// Everything referee-only lives here (docs/referees.md "Kit and signal poses"):
//   - ApplyRefereeKit(): red cap, orange gloves on both hands (an OPEN right hand replaces the
//     player's fist-around-the-pusher glove), an orange vest hung off JointChest, pusher hidden.
//   - SetSignal() / UpdateSignalPose(): READY (right arm straight up), STOP (right arm up, waved
//     side to side), GOAL (both arms up), blended in and out over 0.25 s, body driven upright.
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

	/** Runtime equivalent of BuildBody's MakePart: a primitive hung off Parent, no collision, registered
	    and listed as an instance component so it shows in the details panel while PIE runs. */
	UStaticMeshComponent* RefMakePart(AActor* Owner, const TCHAR* Name, UStaticMesh* Mesh, USceneComponent* Parent,
		const FVector& RelLoc, const FRotator& RelRot, const FVector& Scale, UMaterialInterface* Mat, bool bVisible)
	{
		if (!Owner || !Mesh || !Parent) { return nullptr; }
		const FName UniqueName = MakeUniqueObjectName(Owner, UStaticMeshComponent::StaticClass(), FName(Name));
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(Owner, UniqueName);
		if (!C) { return nullptr; }
		C->SetStaticMesh(Mesh);
		if (Mat) { C->SetMaterial(0, Mat); }
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->bCastDynamicShadow = true;   // ApplyBodyShadowSettings turns it off again right after the kit is built
		// Same cheap mobile wins BuildBody's MakePart takes (docs/ios_rendering.md).
		C->bReceivesDecals = false;
		C->SetCanEverAffectNavigation(false);
		C->SetOwnerNoSee(false);
		C->SetVisibility(bVisible);
		C->SetupAttachment(Parent);
		C->SetRelativeLocation(RelLoc);
		C->SetRelativeRotation(RelRot);
		C->SetRelativeScale3D(Scale);
		C->RegisterComponent();
		Owner->AddInstanceComponent(C);
		return C;
	}

	/** The engine primitive, falling back to a mesh already on the rig (the constructor loaded them). */
	UStaticMesh* RefLoadShape(const TCHAR* Path, const TArray<TObjectPtr<UStaticMeshComponent>>& Fallback, const TCHAR* FallbackNamePart)
	{
		if (UStaticMesh* M = LoadObject<UStaticMesh>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet)) { return M; }
		for (const TObjectPtr<UStaticMeshComponent>& C : Fallback)
		{
			if (C && C->GetStaticMesh() && C->GetName().Contains(FallbackNamePart)) { return C->GetStaticMesh(); }
		}
		return nullptr;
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
	UMaterialInterface* GloveCol = MID(RefereeGloveColor, 0.55f);
	UMaterialInterface* VestCol  = MID(RefereeVestColor, 0.9f);

	// ---- tints: re-applied on every call, so SetTeam -> ApplyGearMaterials can never leave the
	//      referee in team colours (ApplyGearMaterials calls back in here once play has begun) ----
	// Red cap WITH its ear guards (CMAS 12.5.2 "a red cap with ear protectors"); mask, lens, strap
	// and snorkel keep the standard kit colours. The suit stays dark on purpose.
	if (CapCol)
	{
		for (UStaticMeshComponent* C : GearMeshes)
		{
			if (C && C->GetName().StartsWith(TEXT("Cap"))) { C->SetMaterial(0, CapCol); }
		}
	}
	// Orange gloves on BOTH hands: the right-hand glove parts and the left hand's skin boxes.
	if (GloveCol)
	{
		for (UStaticMeshComponent* C : HandMeshes)
		{
			if (C) { C->SetMaterial(0, GloveCol); }
		}
	}
	if (VestCol)
	{
		for (UStaticMeshComponent* C : VestMeshes)
		{
			if (C) { C->SetMaterial(0, VestCol); }
		}
	}

	// ---- pusher: a referee carries nothing. bHiddenInGame is what actually sticks - UpdateGear
	//      re-shows StickMeshes every tick in the water, but only through SetVisibility. ----
	for (UStaticMeshComponent* C : StickMeshes)
	{
		if (C) { C->SetVisibility(false); C->SetHiddenInGame(true); }
	}

	// ---- geometry: built exactly once, and only once the rig is registered (BeginPlay or later) ----
	if (VestMeshes.Num() > 0) { return; }
	if (!GetWorld() || !JointChest || !JointChest->IsRegistered()) { return; }

	UStaticMesh* Cube = RefLoadShape(TEXT("/Engine/BasicShapes/Cube.Cube"), HandMeshes, TEXT("Palm"));
	// Prefer the low-poly sphere ResolveBodyShapes already swapped onto the rest of the rig, so the
	// referee's thenar pad is not the one ~960-triangle engine sphere left on the pawn. The fallback
	// chain ends at whatever mesh the existing thenar part carries, which is that same low sphere.
	UStaticMesh* Sphere = SphereMeshPath.LoadSynchronous();
	if (!Sphere) { Sphere = RefLoadShape(TEXT("/Engine/BasicShapes/Sphere.Sphere"), HandMeshes, TEXT("Thenar")); }
	if (!Cube)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Referee kit: no cube primitive; vest skipped."));
		return;
	}
	const bool bShowBody = !bHasSkeletalBody;

	// Vest, in JointChest space (body space: +X forward, +Y right, +Z up; the chest joint sits at
	// body Z 148, the shoulder line). The torso under it: PB_Chest is a 36 (X) x 24.5 (Y) cylinder
	// spanning chest Z -27..+3, PB_ChestTop a 34 x 23.5 x 20 sphere at Z 0, PB_Belly 31 x 21.5 wide
	// from Z -53..-23, the shoulder spheres (r 6.75) at Y +/-19, the neck at Y within +/-5.25.
	//   front / back panels  34 x 3 x 40 at X +/-20, Z -14 (chest Z -34..+6 = body 114..154),
	//                        i.e. 0.5 cm off the chest front / back, floating over the belly;
	//   shoulder straps      40 x 6 x 2 at Y +/-13, Z 7 (sitting on the panel tops), running front
	//                        panel -> back panel over the top of the chest, clear of the ChestTop
	//                        ellipsoid, the shoulder spheres and the neck;
	//   waist band           43 x 34 x 5 at Z -32, tying the two panels together at the hem.
	auto Vest = [&](const TCHAR* Name, const FVector& Loc, const FVector& Scale)
	{
		if (UStaticMeshComponent* C = RefMakePart(this, Name, Cube, JointChest, Loc, FRotator::ZeroRotator, Scale, VestCol, bShowBody))
		{
			VestMeshes.Add(C);
		}
	};
	Vest(TEXT("Vest_Front"),  FVector( 20.f,   0.f, -14.f), FVector(0.03f, 0.34f, 0.40f));
	Vest(TEXT("Vest_Back"),   FVector(-20.f,   0.f, -14.f), FVector(0.03f, 0.34f, 0.40f));
	Vest(TEXT("Vest_StrapL"), FVector(  0.f, -13.f,   7.f), FVector(0.40f, 0.06f, 0.02f));
	Vest(TEXT("Vest_StrapR"), FVector(  0.f,  13.f,   7.f), FVector(0.40f, 0.06f, 0.02f));
	Vest(TEXT("Vest_Waist"),  FVector(  0.f,   0.f, -32.f), FVector(0.43f, 0.34f, 0.05f));

	// ---- open right hand ----------------------------------------------------------
	// The player's right hand is built once, in the constructor, with its fingers wrapped around the
	// pusher handle (BuildHand Curl 1.0) - the finger boxes are static geometry, so a referee's READY
	// / STOP signal ("hand open, fingers together") cannot be posed at runtime. Hide those parts
	// (bHiddenInGame, which ApplyGearMaterials' SetVisibility cannot undo) and build the same hand
	// open. Same numbers as BuildBody's BuildHand with PalmSign -1 (right hand), Curl 0.1, padded.
	// The new parts go into HandMeshes, so ApplyGearMaterials treats them as glove parts and the
	// re-tint above paints them orange on every call.
	if (JointHandR)
	{
		for (UStaticMeshComponent* C : HandMeshes)
		{
			if (C && C->GetName().StartsWith(TEXT("GloveR_"))) { C->SetVisibility(false); C->SetHiddenInGame(true); }
		}

		const float PalmSign = -1.f;
		const float Curl = 0.1f;
		const float PalmLen = 9.f, PalmBreadth = 8.f, PalmThick = 2.5f;
		// Tier is the distance-LOD bucket this part belongs to (0 = always drawn, 1 = dropped past
		// DetailTier1Distance, 2 = dropped past DetailTier2Distance). Same split the player's hand
		// gets in BuildBody, so a distant referee costs the same as a distant player.
		auto Hand = [&](const TCHAR* Name, UStaticMesh* PartMesh, const FVector& Loc, const FRotator& Rot,
						const FVector& Scale, int32 Tier)
		{
			if (UStaticMeshComponent* C = RefMakePart(this, Name, PartMesh, JointHandR, Loc, Rot, Scale, GloveCol, bShowBody))
			{
				HandMeshes.Add(C);
				if (Tier == 1)      { DetailTier1Parts.Add(C); }
				else if (Tier == 2) { DetailTier2Parts.Add(C); }
			}
		};
		auto Seg = [&](const TCHAR* Name, const FVector& Start, const FVector& Dir, float Len, float Width, float Thick) -> FVector
		{
			const FVector D = Dir.GetSafeNormal();
			const FVector Mid = Start + D * (Len * 0.5f);
			// MakeFromZ puts local +Z on -D, so the box's local -Z (its length axis) runs along D.
			Hand(Name, Cube, Mid, FRotationMatrix::MakeFromZ(-D).Rotator(), FVector(Width * 0.01f, Thick * 0.01f, Len * 0.01f), 1);
			return Start + D * Len;
		};

		Hand(TEXT("GloveR_OpenPalm"), Cube, FVector(0.4f, 0.f, -(PalmLen * 0.5f + 1.f)), FRotator::ZeroRotator,
			FVector(PalmBreadth * 0.01f, PalmThick * 0.01f, PalmLen * 0.01f), 2);
		// Padded back-of-hand panel and knuckle bar - it is still a glove.
		Hand(TEXT("GloveR_OpenPad"), Cube, FVector(0.4f, -PalmSign * 1.85f, -5.0f), FRotator::ZeroRotator, FVector(0.078f, 0.014f, 0.076f), 1);
		Hand(TEXT("GloveR_OpenKnuckle"), Cube, FVector(0.4f, -PalmSign * 1.4f, -9.7f), FRotator::ZeroRotator, FVector(0.078f, 0.026f, 0.030f), 1);
		if (Sphere)
		{
			Hand(TEXT("GloveR_OpenThenar"), Sphere, FVector(3.0f, PalmSign * 0.8f, -3.6f), FRotator::ZeroRotator, FVector(0.036f, 0.032f, 0.050f), 2);
		}
		{
			const float C0 = FMath::DegreesToRadians(FMath::Lerp(20.f, 64.f, Curl));
			const float C1 = FMath::DegreesToRadians(FMath::Lerp(40.f, 118.f, Curl));
			FVector P(3.6f, PalmSign * 1.2f, -2.6f);
			P = Seg(TEXT("GloveR_OpenThumb0"), P, FVector(0.45f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), 4.0f, 2.0f, 1.9f);
			Seg(TEXT("GloveR_OpenThumb1"), P, FVector(0.25f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), 3.2f, 1.8f, 1.7f);
		}
		const float FingerX[4]    = {  2.7f,  0.9f, -0.9f, -2.7f };
		const float FingerLen0[4] = {  3.9f,  4.2f,  4.0f,  3.4f };
		const float FingerLen1[4] = {  3.1f,  3.4f,  3.2f,  2.7f };
		const float FingerW[4]    = {  1.7f,  1.7f,  1.6f,  1.4f };
		for (int32 F = 0; F < 4; ++F)
		{
			const float C0 = FMath::DegreesToRadians(FMath::Lerp(14.f, 58.f, Curl));
			const float C1 = FMath::DegreesToRadians(FMath::Lerp(30.f, 122.f, Curl));
			FVector P(FingerX[F], PalmSign * 0.2f, -(PalmLen + 1.f));
			P = Seg(*FString::Printf(TEXT("GloveR_OpenF%dA"), F), P, FVector(0.f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), FingerLen0[F], FingerW[F], 1.6f);
			Seg(*FString::Printf(TEXT("GloveR_OpenF%dB"), F), P, FVector(0.f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), FingerLen1[F], FingerW[F] * 0.92f, 1.5f);
		}
	}

	UE_LOG(LogSnorkeler, Log, TEXT("Referee kit applied to %s: red cap, orange gloves, vest (%d parts), pusher hidden."),
		*GetName(), VestMeshes.Num());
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
	// (PoseShoulderR etc.) are the base the animation keeps interpolating - they are read, never
	// written, so the arms come back down onto whatever the swim / walk pose is by then.
	if (!bHasSkeletalBody && BodyRoot)
	{
		// STOP: the raised arm waves side to side - a roll about the shoulder's forward axis. The
		// FRotator composes roll first, then the 180 pitch, so the roll tips the UP-pointing arm
		// left / right about the body's forward axis, exactly the wave.
		const float WaveRoll = RefWaveAmplitudeDeg * FMath::Sin(Arms.WavePhase) * Arms.Wave;
		const FRotator ArmUpR(RefArmUpPitch, 0.f, WaveRoll);
		const FRotator ArmUpL(RefArmUpPitch, 0.f, 0.f);
		const FRotator ElbowStraight = FRotator::ZeroRotator;

		if (JointShoulderR) { JointShoulderR->SetRelativeRotation(RefLerpRot(PoseShoulderR, ArmUpR, SignalBlend)); }
		if (JointElbowR)    { JointElbowR->SetRelativeRotation(RefLerpRot(PoseElbowR, ElbowStraight, SignalBlend)); }
		if (Arms.LeftUp > 0.f)
		{
			if (JointShoulderL) { JointShoulderL->SetRelativeRotation(RefLerpRot(PoseShoulderL, ArmUpL, Arms.LeftUp)); }
			if (JointElbowL)    { JointElbowL->SetRelativeRotation(RefLerpRot(PoseElbowL, ElbowStraight, Arms.LeftUp)); }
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
