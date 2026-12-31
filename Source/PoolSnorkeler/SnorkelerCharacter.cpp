#include "SnorkelerCharacter.h"
#include "PoolSnorkeler.h"
#include "OlympicPoolActor.h"
#include "PuckActor.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerVenue.h"
#include "SnorkelerPlayerProfile.h"
#include "UwhReplay.h"
#include "UwhReplaySubsystem.h"
#include "GameFramework/WorldSettings.h"
#include "SnorkelerWaterAudio.h"
#include "SnorkelerStickMesh.h"
#include "SnorkelerGearMesh.h"
#include "SnorkelerPackContact.h"
#include "SnorkelerGraphicsSettings.h"

#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/AudioComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "EngineUtils.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Sound/SoundBase.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "ProceduralMeshComponent.h"
#include "UObject/ConstructorHelpers.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/AssetData.h"
#include "UObject/UObjectGlobals.h"
#include "Math/RandomStream.h"
#include "Math/RotationMatrix.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/CoreMisc.h"

#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"
#include "InputActionValue.h"

// ---------------------------------------------------------------------------
// iOS render budget: forced pawn detail tier for testing (docs/ios_rendering.md).
// -1 = automatic by distance from the viewer (shipping default); 0/1/2 pin every pawn - including
// the human - to that tier so a draw-call reading in `stat rhi` can be attributed.
// ---------------------------------------------------------------------------
static TAutoConsoleVariable<int32> CVarSnorkelerPawnDetail(
	TEXT("snorkeler.PawnDetail"),
	-1,
	TEXT("Procedural pawn detail tier.\n")
	TEXT("  -1: automatic, by distance from the local viewer (default)\n")
	TEXT("   0: full detail (skinned body with fingers; 28 draws per player pawn)\n")
	TEXT("   1: mitten hands, coarser body and head, no stick / mask / snorkel / ear detail (15 draws)\n")
	TEXT("   2: tier 1 with the coarsest body and head (15 draws)"),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerFlickAnim(
	TEXT("snorkeler.FlickAnim"),
	1,
	TEXT("Visual-only puck flick & bump arm/wrist/stick/puck animation (1 = on, 0 = off). Works in 3P and FPV; inert under -nullrhi."),
	ECVF_Default);

bool ASnorkelerCharacter::IsFlickAnimEnabled()
{
	return FApp::CanEverRender() && CVarSnorkelerFlickAnim.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarSnorkelerPuckCurl(
	TEXT("snorkeler.PuckCurl"),
	1,
	TEXT("Enable visual-only carrying curl turn variant (bank on side, C-bend round puck, active kick, head look into curve). 0 = off."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerSampleVisualTurn(
	TEXT("snorkeler.SampleVisualTurn"), 0,
	TEXT("Sample drawn limbs and anchors for turn captures (2 also skins offscreen swimmers every tick)."), ECVF_Default);

// ---------------------------------------------------------------------------
// FSnorkelerSkills (declared in UwhTypes.h; implemented here so the struct needs no .cpp of its own)
// ---------------------------------------------------------------------------
// Every stat is drawn independently from a band centred on the old fixed tuning, wide enough that
// two swimmers feel different and narrow enough that neither is unplayable. The reference values
// are the pre-skills defaults: swim 150, sprint x1.6, flick / bump 122, reach 150, lungs 25 s,
// recovery 4 s. ReactionMax is built from ReactionMin so the window can never invert.
FSnorkelerSkills FSnorkelerSkills::MakeRandom(FRandomStream& Rng, const FString& InName)
{
	FSnorkelerSkills Out;
	Out.Name = InName;
	Out.SwimSpeed = Rng.FRandRange(87.5f, 122.5f);           // +/- 17% on the 105 cm/s cruise (125-175 cm/s, -30% after device playtesting)
	Out.SprintMultiplier = Rng.FRandRange(1.4f, 1.8f);
	Out.FlickDistance = Rng.FRandRange(118.75f, 200.f);      // ~4 ft to ~6.5 ft (95-160 cm + 25% after device playtesting)
	Out.BumpDistance = Rng.FRandRange(100.f, 150.f);
	Out.Reach = Rng.FRandRange(125.f, 175.f);                // BladeReach follows at 0.3x (see ApplySkills)
	Out.LungCapacitySeconds = Rng.FRandRange(28.08f, 49.92f);  // 18-32 s, +20%, then +30%
	Out.AirRecoverySeconds = Rng.FRandRange(3.9f, 7.8f);       // 3-6 s, +30% (recovery takes longer)
	Out.ReactionMin = Rng.FRandRange(0.1f, 0.3f);
	Out.ReactionMax = Out.ReactionMin + Rng.FRandRange(0.3f, 0.7f);
	return Out;
}

ASnorkelerCharacter::ASnorkelerCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<USnorkelerMovementComponent>(ACharacter::CharacterMovementComponentName))
{
	PrimaryActorTick.bCanEverTick = true;

	SnorkelerMovement = Cast<USnorkelerMovementComponent>(GetCharacterMovement());

	GetCapsuleComponent()->InitCapsuleSize(38.f, MeshHalfHeight);

	// Camera / controller: the controller rotation drives the camera only; the body orients to movement.
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	CameraBoom = CreateDefaultSubobject<USpringArmComponent>(TEXT("CameraBoom"));
	CameraBoom->SetupAttachment(RootComponent);
	CameraBoom->TargetArmLength = WalkArmLength;
	CameraBoom->SocketOffset = WalkCameraOffset;
	CameraBoom->bUsePawnControlRotation = true;
	CameraBoom->bDoCollisionTest = true;
	CameraBoom->ProbeSize = 14.f;
	CameraBoom->bEnableCameraLag = true;
	CameraBoom->CameraLagSpeed = 12.f;
	CameraBoom->bEnableCameraRotationLag = true;
	CameraBoom->CameraRotationLagSpeed = 18.f;

	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FollowCamera"));
	FollowCamera->SetupAttachment(CameraBoom, USpringArmComponent::SocketName);
	FollowCamera->bUsePawnControlRotation = false;
	FollowCamera->FieldOfView = SurfaceFOV;
	FollowCamera->PostProcessBlendWeight = 0.f;

	SurfaceAmbience = CreateDefaultSubobject<UAudioComponent>(TEXT("SurfaceAmbience"));
	SurfaceAmbience->SetupAttachment(FollowCamera);
	SurfaceAmbience->bAutoActivate = false;
	SurfaceAmbience->bAllowSpatialization = false;

	UnderwaterAmbience = CreateDefaultSubobject<UAudioComponent>(TEXT("UnderwaterAmbience"));
	UnderwaterAmbience->SetupAttachment(FollowCamera);
	UnderwaterAmbience->bAutoActivate = false;
	UnderwaterAmbience->bAllowSpatialization = false;

	GetMesh()->SetRelativeLocation(FVector(0.f, 0.f, -MeshHalfHeight));
	GetMesh()->SetRelativeRotation(FRotator(0.f, -90.f, 0.f));

	BuildBody();

	// ---- first-person (mask) camera -----------------------------------------
	// Parented to HeadGear, the skull joint, so the eye point rides the animated head for free
	// (and follows it onto the mannequin's head socket if AttachGearToSkeleton reparents it).
	// bUsePawnControlRotation stays false: UpdateFirstPersonCamera drives the world rotation from
	// the control rotation directly, because the head JOINT is clamped to HeadYawLimit /
	// HeadPitchLimit and the player has to be able to look past that.
	// bAutoActivate false -> AActor::CalcCamera keeps picking FollowCamera until we swap.
	{
		USceneComponent* EyeParent = HeadGear.Get();
		if (!EyeParent) { EyeParent = RootComponent; }
		FirstPersonCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("FirstPersonCamera"));
		FirstPersonCamera->SetupAttachment(EyeParent);
		FirstPersonCamera->SetRelativeLocation(FpvEyeOffset);
		FirstPersonCamera->bUsePawnControlRotation = false;
		FirstPersonCamera->FieldOfView = FpvFOV;
		FirstPersonCamera->PostProcessBlendWeight = 0.f;
		FirstPersonCamera->bAutoActivate = false;
	}
	// Breath-hold: a self-ticking component, no wiring needed from the pawn (see BreathComponent.h).
	Breath = CreateDefaultSubobject<UBreathComponent>(TEXT("Breath"));

	GearMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic")));
	SkinMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Pool/Materials/M_Skin.M_Skin")));
	MaskGlassMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Pool/Materials/M_MaskGlass.M_MaskGlass")));

	// Low-poly stand-ins for the engine primitives, generated at the same 100 cm size by
	// Scripts/build_level.py. Soft paths with a graceful fallback, like every other asset the C++
	// touches: ResolveBodyShapes() swaps them in at BeginPlay and leaves the engine shapes in place
	// if the assets are missing (see the iOS render-budget block in the header).
	SphereMeshPath = TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/Pool/Meshes/SM_SphereLow.SM_SphereLow")));
	CylinderMeshPath = TSoftObjectPtr<UStaticMesh>(FSoftObjectPath(TEXT("/Game/Pool/Meshes/SM_CylinderLow.SM_CylinderLow")));

	// Default asset paths produced by Scripts/build_level.py (soft refs: missing assets are simply skipped).
	SurfaceAmbienceSound = TSoftObjectPtr<USoundBase>(FSoftObjectPath(TEXT("/Game/Pool/Audio/S_AmbientSurface.S_AmbientSurface")));
	UnderwaterAmbienceSound = TSoftObjectPtr<USoundBase>(FSoftObjectPath(TEXT("/Game/Pool/Audio/S_AmbientUnderwater.S_AmbientUnderwater")));
	UnderwaterPostProcessMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Pool/Materials/PP_Underwater.PP_Underwater")));
}

ESwimState ASnorkelerCharacter::GetSwimState() const
{
	if (bReplayPlayback) { return ReplaySwimState; }
	return SnorkelerMovement ? SnorkelerMovement->GetSwimState() : ESwimState::None;
}

FVector ASnorkelerCharacter::GetVelocity() const
{
	if (bReplayPlayback) { return ReplayVelocity; }
	return Super::GetVelocity();
}

uint32 ASnorkelerCharacter::GetReplayDiveFlags() const
{
	uint32 Flags = 0u;
	if (SnorkelerMovement)
	{
		if (SnorkelerMovement->bDiving) { Flags |= UwhReplay::Dive_Diving; }
		if (SnorkelerMovement->bSnappedToBottom) { Flags |= UwhReplay::Dive_SnappedToBottom; }
	}
	return Flags;
}

uint32 ASnorkelerCharacter::GetReplayAnimFlags() const
{
	uint32 Flags = 0u;
	if (StickReachSeconds > UE_KINDA_SMALL_NUMBER && StickReachAge < StickReachSeconds)
	{
		Flags |= UwhReplay::Anim_StickReach;
	}
	if (FlickVisualLoad > 0.05f) { Flags |= UwhReplay::Anim_FlickLoad; }
	if (FlickVisualMode == 1 || FlickVisualMode == 2) { Flags |= UwhReplay::Anim_FlickDrive; }
	else if (FlickVisualMode == 3) { Flags |= UwhReplay::Anim_FlickFollow; }
	return Flags;
}

float ASnorkelerCharacter::GetReplayStickReachWeight() const
{
	if (StickReachSeconds <= UE_KINDA_SMALL_NUMBER || StickReachAge >= StickReachSeconds) { return 0.f; }
	return FMath::Sin(UE_PI * StickReachAge / StickReachSeconds);
}

ASnorkelerCharacter::FDrawnLimbSnapshot ASnorkelerCharacter::GetDrawnLimbSnapshot() const
{
	if (LastDrawnLimbs.bValid)
	{
		return LastDrawnLimbs;
	}
	FDrawnLimbSnapshot Out;
	Out.Head = HeadGear ? HeadGear->GetComponentLocation() : GetActorLocation();
	Out.HandL = JointHandL ? JointHandL->GetComponentLocation() : GetActorLocation();
	Out.HandR = JointHandR ? JointHandR->GetComponentLocation() : GetActorLocation();
	Out.StickTip = StickBladeTip ? StickBladeTip->GetComponentLocation() : Out.HandR;
	Out.KneeL = JointKneeL ? JointKneeL->GetComponentLocation() : GetActorLocation();
	Out.KneeR = JointKneeR ? JointKneeR->GetComponentLocation() : GetActorLocation();
	Out.FinTipL = FootGearL ? FootGearL->GetComponentLocation() : GetActorLocation();
	Out.FinTipR = FootGearR ? FootGearR->GetComponentLocation() : GetActorLocation();
	Out.bValid = (BodyRoot != nullptr);
	return Out;
}

void ASnorkelerCharacter::ApplyReplayPose(const FVector& Loc, float YawDeg, const FVector& Vel, ESwimState Swim,
	bool bHasTilt, float TiltDeg, uint32 DiveFlags, uint32 AnimFlags, float ReachWeight,
	bool bHasKickPhase, float KickPhaseRad, bool bHasBodyRoll, float BodyRollDeg, ESnorkelerSignal Sig, APuckActor* Carried)
{
	if (!bReplayPlayback) { return; }

	ReplaySwimState = Swim;
	ReplayVelocity = Vel;
	bReplayHasTilt = bHasTilt;
	ReplayTilt = TiltDeg;
	if (bHasTilt) { CurrentTilt = TiltDeg; }
	bReplayHasKickPhase = bHasKickPhase;
	ReplayKickPhase = KickPhaseRad;
	bReplayHasBodyRoll = bHasBodyRoll;
	ReplayBodyRoll = BodyRollDeg;
	ReplayReachWeight = FMath::Clamp(ReachWeight, 0.f, 1.f);

	SetActorLocationAndRotation(Loc, FRotator(0.f, YawDeg, 0.f), false, nullptr, ETeleportType::TeleportPhysics);

	if (SnorkelerMovement)
	{
		SnorkelerMovement->Velocity = Vel;
		SnorkelerMovement->bDiving = (DiveFlags & UwhReplay::Dive_Diving) != 0u;
		SnorkelerMovement->bSnappedToBottom = (DiveFlags & UwhReplay::Dive_SnappedToBottom) != 0u;
	}

	SetSignal(Sig, 0.f);
	CarriedPuck = Carried;

	const uint32 Rising = AnimFlags & ~ReplayAnimFlagsPrev;
	if ((Rising & UwhReplay::Anim_StickReach) != 0u
		|| (ReachWeight > 0.25f && StickReachAge >= StickReachSeconds))
	{
		StartStickReach();
	}
	if ((Rising & UwhReplay::Anim_FlickDrive) != 0u && IsFlickAnimEnabled() && !bReferee)
	{
		FlickVisualMode = 2;
		FlickVisualAge = 0.f;
		FlickVisualPower = 1.f;
		FlickVisualLoadAtRelease = 0.f;
		FlickVisualPuck = Carried;
	}
	else if ((Rising & UwhReplay::Anim_FlickFollow) != 0u && IsFlickAnimEnabled() && !bReferee)
	{
		FlickVisualMode = 3;
		FlickVisualAge = 0.f;
		FlickVisualPower = 1.f;
		FlickVisualLoadAtRelease = 0.f;
		FlickVisualPuck = nullptr;
	}
	ReplayAnimFlagsPrev = AnimFlags;
}

void ASnorkelerCharacter::ResetReplayAnimationState(ESwimState InitialSwim, float InitialYawDeg, const FVector& InitialLoc)
{
	if (!bReplayPlayback) { return; }
	SwimBlend = (InitialSwim != ESwimState::None) ? 1.f : 0.f;
	WalkWeight = 0.f;
	SmoothedTreadWeight = 0.f;
	GlovePlantWeight = 0.f;
	GlovePlantPitchAdj = 0.f;
	SignalBlend = 0.f;
	StickReachAge = StickReachSeconds;
	ReplayAnimFlagsPrev = 0u;
	FlickVisualLoad = 0.f;
	FlickVisualMode = 0;
	FlickVisualAge = 100.f;
	FlickVisualPuck = nullptr;
	ResetTurnVisualState();
	BodyPrevYaw = InitialYawDeg;
	BodyPrevLocation = InitialLoc;
	bTurnStateValid = true;
	PackSepState.Reset();
	BottomPostureState.Reset();
	DiveSurfaceState.Reset();
	bSkinPoseDirty = true;
}

void ASnorkelerCharacter::StepReplayKinematics(float DeltaSeconds)
{
	if (!bReplayPlayback) { return; }
	const float Dt = FMath::Max(DeltaSeconds, 1.f / 120.f);
	UpdateMeshPose(Dt);
	UpdateBodyAnimation(Dt);
	UpdateSignalPose(Dt);
	UpdateGear();
	UpdateSkinWetness(Dt);
}

void ASnorkelerCharacter::StepReplaySkin(float DeltaSeconds, bool bUploadMesh, bool bForceSkin)
{
	if (!bReplayPlayback) { return; }
	const float Dt = FMath::Max(DeltaSeconds, 1.f / 120.f);
	if (bUploadMesh)
	{
		UpdateDetailLod(Dt);
	}
	if (bForceSkin)
	{
		bSkinPoseDirty = true;
	}
	UpdateSkinnedBody(Dt, bUploadMesh);
}

void ASnorkelerCharacter::SetTeam(EUwhTeam NewTeam)
{
	Team = NewTeam;
	// Re-tints cap / suit / glove. The materials are dynamic instances made on the fly, so this is
	// safe both before BeginPlay (the game mode sets the AI's team on the deferred spawn) and after.
	ApplyGearMaterials();
}

// ---------------------------------------------------------------------------
// Skills
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::SetSkills(const FSnorkelerSkills& NewSkills)
{
	Skills = NewSkills;
	ApplySkills();
}

void ASnorkelerCharacter::ApplySkills()
{
	// Movement: the surface crawl has always been 1.2x the underwater cruise (180 / 150), so the
	// profile carries one speed and that ratio is preserved.
	if (SnorkelerMovement)
	{
		SnorkelerMovement->MaxUnderwaterSwimSpeed = Skills.SwimSpeed;
		SnorkelerMovement->MaxSurfaceSwimSpeed = Skills.SwimSpeed * 1.2f;
		SnorkelerMovement->SprintMultiplier = Skills.SprintMultiplier;
	}

	// Breath: bigger lungs also raise the sprint floor, otherwise a 32 s swimmer would still be
	// clamped to the 11 s a 25 s swimmer gets. 11/25 is the shipped ratio.
	if (Breath)
	{
		Breath->BaseHoldSeconds = Skills.LungCapacitySeconds;
		Breath->RecoverSeconds = Skills.AirRecoverySeconds;
		Breath->MinHoldSecondsAtSprint = Skills.LungCapacitySeconds * (11.f / 25.f);
	}

	// Reach: the blade adds 30% of the arm, exactly as the shipped 150 / 45 pair did.
	ArmReach = Skills.Reach;
	BladeReach = Skills.Reach * 0.3f;

	// Bump / flick distances are NOT pushed anywhere: the puck is shared, so they are read off the
	// carrier at release time (see ReleasePuckWithStick).
	UE_LOG(LogSnorkeler, Log,
		TEXT("Skills [%s] %s: swim %.0f (surface %.0f, sprint x%.2f)  flick %.0f  bump %.0f  reach %.0f  lungs %.0f s  recovery %.1f s  reaction %.2f-%.2f s"),
		UwhTeamName(Team), *Skills.Name,
		Skills.SwimSpeed, Skills.SwimSpeed * 1.2f, Skills.SprintMultiplier,
		Skills.FlickDistance, Skills.BumpDistance, Skills.Reach,
		Skills.LungCapacitySeconds, Skills.AirRecoverySeconds,
		Skills.ReactionMin, Skills.ReactionMax);
}

// ---------------------------------------------------------------------------
// Body type and stick hand (docs/player_profile.md)
//
// Both are presentation over one rig: the joint tree, the capsule, the kit and every length gameplay
// reads never change. A female body is a different generated mesh on the same joints; a left-hander is
// the same animation written onto the other arm, mirrored across the body's midline, with the pusher
// moved to that hand and laid out mirror-image. Because every joint rests at identity rotation, the
// mirror of a joint rotation is simply (pitch, -yaw, -roll) with its offset's Y negated, and a pose
// built that way is the exact mirror image of the right-handed one - blade anchor included.
// ---------------------------------------------------------------------------
ESnorkelerBodyType ASnorkelerCharacter::PickBodyTypeForName(const FString& Name, float FemaleShare)
{
	// A salted name hash: stable across matches, sim runs and platforms (FCrc is a fixed table), and
	// independent of the skin-tone pick, which hashes the actor name unsalted. With the shipped names
	// it gives Bot-Black-1..6 F F M F M F, Bot-White-1..6 M F M F M F and the table officials F / M.
	const uint32 Hash = FCrc::StrCrc32(*(Name + TEXT("#body")));
	const float Roll = static_cast<float>(Hash % 1000u) / 1000.f;
	return (Roll < FMath::Clamp(FemaleShare, 0.f, 1.f)) ? ESnorkelerBodyType::Female : ESnorkelerBodyType::Male;
}

ESnorkelerHandedness ASnorkelerCharacter::PickHandednessForName(const FString& Name, float LeftShare)
{
	if (LeftShare <= 0.f) { return ESnorkelerHandedness::Right; }
	const uint32 Hash = FCrc::StrCrc32(*(Name + TEXT("#hand")));
	const float Roll = static_cast<float>(Hash % 1000u) / 1000.f;
	return (Roll < FMath::Min(LeftShare, 1.f)) ? ESnorkelerHandedness::Left : ESnorkelerHandedness::Right;
}

void ASnorkelerCharacter::SetBodyType(ESnorkelerBodyType NewBodyType)
{
	if (NewBodyType >= ESnorkelerBodyType::Count) { return; }
	// An explicit choice wins over the name pick BeginPlay would make for an AI pawn.
	bPickBodyTypeByName = false;
	if (NewBodyType == BodyType) { return; }
	BodyType = NewBodyType;
	// Before BeginPlay the first build picks it up. After it, the uploaded variant no longer matches,
	// so the sections are recreated from the shared cache (a no-op under -nullrhi).
	if (HasActorBegunPlay())
	{
		RebuildSkinnedBody();
		RefreshPoseWhilePaused();
	}
	UE_LOG(LogSnorkeler, Log, TEXT("%s: body type %s"), *GetName(), BodyType == ESnorkelerBodyType::Female ? TEXT("female") : TEXT("male"));
}

void ASnorkelerCharacter::RefreshPoseWhilePaused()
{
	const UWorld* const PoseWorld = GetWorld();
	if (!PoseWorld || !PoseWorld->IsPaused() || !HasActorBegunPlay()) { return; }
	// One 60th of a second: enough for the pose to be written onto the (possibly new) stick side, too
	// little for any interp or kick phase to visibly move.
	UpdateBodyAnimation(1.f / 60.f);
	UpdateGear();
	bSkinPoseDirty = true;
	UpdateSkinnedBody(0.f);
}

void ASnorkelerCharacter::SetHandedness(ESnorkelerHandedness NewHandedness)
{
	if (NewHandedness >= ESnorkelerHandedness::Count || NewHandedness == Handedness) { return; }
	Handedness = NewHandedness;
	if (!HasActorBegunPlay()) { return; }
	ApplyHandednessRig();
	RebuildSkinnedBody();   // the fist, the glove and its padding are geometry of the body mesh
	// The glove-plant servo's correction was measured on the other arm.
	GlovePlantPitchAdj = 0.f;
	RefreshPoseWhilePaused();
	// UpdateGear moves the carry anchor this tick, so a puck on the stick follows it to the new side.
	UE_LOG(LogSnorkeler, Log, TEXT("%s: stick hand %s"), *GetName(), IsLeftHanded() ? TEXT("left") : TEXT("right"));
}

void ASnorkelerCharacter::GetArmJoints(bool bStickArm, USceneComponent*& OutShoulder, USceneComponent*& OutElbow, USceneComponent*& OutHand) const
{
	const bool bLeftArm = (bStickArm == IsLeftHanded());
	OutShoulder = bLeftArm ? JointShoulderL.Get() : JointShoulderR.Get();
	OutElbow = bLeftArm ? JointElbowL.Get() : JointElbowR.Get();
	OutHand = bLeftArm ? JointHandL.Get() : JointHandR.Get();
}

FRotator ASnorkelerCharacter::ToHandSide(const FRotator& RightHanded) const
{
	return IsLeftHanded() ? FRotator(RightHanded.Pitch, -RightHanded.Yaw, -RightHanded.Roll) : RightHanded;
}

void ASnorkelerCharacter::KeepStickAboveFloor()
{
	if (!StickRoot || bHasSkeletalBody || bReferee || !SnorkelerMovement || !SnorkelerMovement->bHasWater) { return; }

	USceneComponent* StickShoulder = nullptr;
	USceneComponent* StickElbow = nullptr;
	USceneComponent* StickHand = nullptr;
	GetArmJoints(true, StickShoulder, StickElbow, StickHand);
	if (!StickShoulder || !StickElbow || !StickHand
		|| StickElbow->GetAttachParent() != StickShoulder || StickHand->GetAttachParent() != StickElbow
		|| StickRoot->GetAttachParent() != StickHand || !StickShoulder->GetAttachParent())
	{
		return;
	}
	const TArray<FVector>& HullPoints = SnorkelerStickMesh::GetMK1HullPoints();
	if (HullPoints.Num() == 0) { return; }

	// The stick is ~35 cm long and held in the hand, so with the hand well clear of the floor (and of a
	// 40 cm kerb) there is nothing to test.
	const double BasinFloorZ = SnorkelerMovement->WaterBounds.Min.Z;
	if (StickHand->GetComponentLocation().Z > BasinFloorZ + 120.0) { return; }

	// Everything below the chest, composed by hand: the search never moves a component.
	const FTransform ChestWorld = StickShoulder->GetAttachParent()->GetComponentTransform();
	const FTransform ShoulderRelative = StickShoulder->GetRelativeTransform();
	const FTransform ElbowRelative = StickElbow->GetRelativeTransform();
	const FTransform HandRelative = StickHand->GetRelativeTransform();
	const FTransform StickRelative = StickRoot->GetRelativeTransform();
	// The hull is authored for the right hand; a left-hander's pusher is its mirror across the stick frame's XZ plane.
	const double MirrorY = IsLeftHanded() ? -1.0 : 1.0;

	// The extra lift is a pitch about the chest-frame axis through the shoulder. The stick arm's pose has
	// no yaw, so this is the same as adding to the pose's own pitch (as the reach pulse does), for either hand.
	auto LiftedShoulder = [&ShoulderRelative](double ExtraPitch)
	{
		FTransform Lifted = ShoulderRelative;
		Lifted.SetRotation(FRotator(ExtraPitch, 0.0, 0.0).Quaternion() * ShoulderRelative.GetRotation());
		return Lifted;
	};
	auto LowestPointAt = [&](double ExtraPitch, FVector& OutLowest)
	{
		const FTransform StickWorld = StickRelative * HandRelative * ElbowRelative * LiftedShoulder(ExtraPitch) * ChestWorld;
		double LowestZ = TNumericLimits<double>::Max();
		for (const FVector& HullPoint : HullPoints)
		{
			const FVector WorldPoint = StickWorld.TransformPosition(FVector(HullPoint.X, HullPoint.Y * MirrorY, HullPoint.Z));
			if (WorldPoint.Z < LowestZ)
			{
				LowestZ = WorldPoint.Z;
				OutLowest = WorldPoint;
			}
		}
		return LowestZ;
	};
	auto LowestZAt = [&](double ExtraPitch)
	{
		FVector Unused;
		return LowestPointAt(ExtraPitch, Unused);
	};

	FVector LowestPoint = FVector::ZeroVector;
	const double RestLowestZ = LowestPointAt(0.0, LowestPoint);

	// The floor under that point: the tile, a kerb top or a goal trough (WorldStatic, like the bottom
	// snap's own probe), else the basin floor.
	double FloorZ = BasinFloorZ;
	if (const UWorld* World = GetWorld())
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(SnorkelerStickFloor), false, this);
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_WorldStatic);
		const FVector TraceStart(LowestPoint.X, LowestPoint.Y, FMath::Max(StickHand->GetComponentLocation().Z, RestLowestZ + 60.0));
		const FVector TraceEnd(LowestPoint.X, LowestPoint.Y, BasinFloorZ - 60.0);
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, TraceStart, TraceEnd, Objects, Params) && Hit.ImpactNormal.Z >= 0.7f)
		{
			FloorZ = Hit.ImpactPoint.Z;
		}
	}
	const double TargetZ = FloorZ + FMath::Max(0.f, StickFloorClearance);
	if (RestLowestZ >= TargetZ) { return; }

	// Newton on the lowest point's height against the extra shoulder pitch, with central-difference
	// slopes. The lowest point can hop between hull points as the arm swings, which Newton shrugs off in
	// a step or two; the clamp keeps a degenerate pose from flinging the arm round.
	const double MaxLift = FMath::Clamp(StickFloorMaxLift, 0.f, 120.f);
	const double SlopeStep = 2.0;
	double Extra = 0.0;
	double ExtraLowestZ = RestLowestZ;
	for (int32 Step = 0; Step < 5; ++Step)
	{
		const double Shortfall = TargetZ - ExtraLowestZ;
		if (Shortfall <= 0.05 && Shortfall >= -0.5) { break; }   // resting on it, within half a centimetre
		const double Slope = (LowestZAt(Extra + SlopeStep) - LowestZAt(Extra - SlopeStep)) / (2.0 * SlopeStep);
		if (FMath::Abs(Slope) < 1.0e-3) { break; }   // this pitch cannot move the stick up or down here
		Extra = FMath::Clamp(Extra + Shortfall / Slope, -MaxLift, MaxLift);
		ExtraLowestZ = LowestZAt(Extra);
	}

	// Only ever raise it: a step that did not lift the lowest point is thrown away.
	if (ExtraLowestZ > RestLowestZ)
	{
		LastStickFloorLiftDeg = static_cast<float>(Extra);
		StickShoulder->SetRelativeRotation(LiftedShoulder(Extra).GetRotation());
	}
}

void ASnorkelerCharacter::ApplyHandednessRig()
{
	if (!StickRoot || Handedness == RiggedHandedness) { return; }
	const bool bLeft = IsLeftHanded();

	// The pusher's parts mirror across the stick frame's XZ plane: location Y, yaw and roll negated,
	// and the Y scale flipped too - the pusher plate is not symmetric about its own axis (the hook curls
	// to one side), so only a real mirror of its geometry keeps the hook curling back toward the
	// swimmer from the other side. The renderer handles the negative scale by reversing the cull mode.
	// A mirror is its own inverse, so switching back restores the right-handed layout exactly.
	// StickBladeTip is not touched here: UpdateGear places it every tick.
	for (UStaticMeshComponent* Part : StickMeshes)
	{
		if (!Part) { continue; }
		FVector PartLoc = Part->GetRelativeLocation();
		PartLoc.Y = -PartLoc.Y;
		const FRotator PartRot = Part->GetRelativeRotation();
		Part->SetRelativeLocationAndRotation(PartLoc, FRotator(PartRot.Pitch, -PartRot.Yaw, -PartRot.Roll));
		FVector PartScale = Part->GetRelativeScale3D();
		PartScale.Y = -PartScale.Y;
		Part->SetRelativeScale3D(PartScale);
	}

	if (bHasSkeletalBody)
	{
		// Mannequin: AttachGearToSkeleton parks the pusher at a fixed spot by the right hand in mesh space
		// (forward +Y, left +X). The left-hand spot is its mirror across mesh X, and since the parts are
		// mirrored in stick space the frame itself becomes MirrorY(stick) * R * MirrorX(mesh).
		const FVector RightLoc(-26.f, 12.f, 84.f);
		const FRotator RightRot(55.f, 0.f, 0.f);
		if (bLeft)
		{
			const FMatrix Mirrored = FScaleMatrix(FVector(1.0, -1.0, 1.0)) * FRotationMatrix(RightRot) * FScaleMatrix(FVector(-1.0, 1.0, 1.0));
			StickRoot->SetRelativeLocationAndRotation(FVector(-RightLoc.X, RightLoc.Y, RightLoc.Z), Mirrored.Rotator());
		}
		else
		{
			StickRoot->SetRelativeLocationAndRotation(RightLoc, RightRot);
		}
	}
	else if (USceneComponent* const Hand = bLeft ? JointHandL.Get() : JointHandR.Get())
	{
		// Procedural rig: hang the pusher off the other hand; UpdateGear re-applies the mirrored grip.
		StickRoot->AttachToComponent(Hand, FAttachmentTransformRules::KeepRelativeTransform);
	}
	RiggedHandedness = Handedness;
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::BeginPlay()
{
	Super::BeginPlay();
	// Body type, stick hand and preferred position, before anything is built from them: the human's
	// come from the player profile (never in a render-less process, so a headless sim is the same on
	// every machine), an AI pawn's body from its name (a fixed mix; its hand is set by the game mode).
	if (!bReplayPlayback && !bAiPawn && !bReferee && bUsePlayerProfile && FApp::CanEverRender())
	{
		BodyType = USnorkelerPlayerProfile::GetBodyType();
		Handedness = USnorkelerPlayerProfile::GetHandedness();
		PreferredPosition = USnorkelerPlayerProfile::GetPreferredPosition();
	}
	else if (!bReplayPlayback && bAiPawn && bPickBodyTypeByName)
	{
		BodyType = PickBodyTypeForName(Skills.Name.IsEmpty() ? GetName() : Skills.Name);
	}
	ResolveBodyShapes();                   // low-poly sphere / cylinder if build_level.py made them
	ResolveBodyAssets();
	ApplyHandednessRig();                  // pusher onto the left hand for a left-hander (after the mannequin check)
	RebuildSkinnedBody();                  // generated skin-and-suit body + head (needs bReferee, a renderer, no mannequin)
	ApplyGearMaterials();
	if (bReferee) { ApplyRefereeKit(); }   // after the team tints: red cap, orange gloves, vest (SnorkelerCharacterReferee.cpp)
	// After the referee kit, so the vest and the open right hand it builds are covered too.
	// Desktop keeps dynamic shadows on bots & referees so they anchor visually to the pool tiles;
	// mobile ES3.1 turns them off for performance (docs/ios_rendering.md).
#if PLATFORM_IOS || PLATFORM_ANDROID
	if (bAiPawn || bReferee) { bCastBodyShadows = false; }
#else
	if (GetWorld() && GetWorld()->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1 && (bAiPawn || bReferee)) { bCastBodyShadows = false; }
#endif
	ApplyBodyShadowSettings();
	const FString PhaseKey = Skills.Name.IsEmpty() ? GetName() : Skills.Name;
	IdlePhaseOffset = static_cast<float>(GetTypeHash(PhaseKey) % 6283u) * 0.001f;
	BodyPrevYaw = GetActorRotation().Yaw;
	FindPoolAndRegisterWater();

	// Everything from here to the spawn placement is the human player's presentation layer. The AI
	// opponent's pawn has no viewer, so it plays no ambience (the beds are non-spatialised and would
	// simply double the player's), needs no post-process and needs no boom. A water referee is an
	// AI pawn too (the game mode sets both flags), but the test is spelled out.
	if (!bAiPawn && !bReferee)
	{
		// Procedural water sounds for the player's own swimmer (docs/audio.md). Null in headless sims.
		// While its voice runs it supersedes the underwater WAV bed, which is then only the fallback.
		WaterAudio = USnorkelerWaterAudioComponent::CreateFor(this, true);
		const bool bWaterVoice = WaterAudio && WaterAudio->IsVoiceRunning();
		if (USoundBase* S = SurfaceAmbienceSound.LoadSynchronous())
		{
			SurfaceAmbience->SetSound(S);
			SurfaceAmbience->SetVolumeMultiplier(SurfaceAmbienceVolume);
			SurfaceAmbience->Play();
		}
		if (!bWaterVoice)
		{
			if (USoundBase* S = UnderwaterAmbienceSound.LoadSynchronous())
			{
				UnderwaterAmbience->SetSound(S);
				UnderwaterAmbience->SetVolumeMultiplier(0.f);
				UnderwaterAmbience->Play();
			}
		}
		// Both cameras get the same underwater blendable and the same cheap grade under it, so the
		// tint / caustics work whichever view the player is in; only the vignette differs (the FPV one
		// is the mask border).
		ConfigureCameraPostProcess(FollowCamera, false);
		ConfigureCameraPostProcess(FirstPersonCamera, true);
		// Apply the persisted view choice (first person unless someone flipped bFirstPerson in defaults).
		SetFirstPerson(bFirstPerson);
	}
	else
	{
		bFirstPerson = false;
		// No camera, and no per-frame collision probe for a boom nobody looks through.
		if (FollowCamera)      { FollowCamera->SetActive(false); }
		if (FirstPersonCamera) { FirstPersonCamera->SetActive(false); }
		if (CameraBoom)        { CameraBoom->SetComponentTickEnabled(false); }
		// Spatialised dive / surface splashes only, started per event near the listener and voice-capped.
		WaterAudio = USnorkelerWaterAudioComponent::CreateFor(this, false);
	}

	// The level's PlayerStart is in the water (against the team's end wall, at the surface).
	// Water entry normally happens from MOVE_Walking/MOVE_Falling in OnMovementUpdated; seeding
	// the state here means frame one is already a clean float instead of a brief fall.
	if (SnorkelerMovement && SnorkelerMovement->bHasWater)
	{
		const FVector SpawnLoc = GetActorLocation();
		const float SpawnControlPitch = -20.f;
		const float HalfH = GetCapsuleComponent() ? GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : MeshHalfHeight;
		if (SnorkelerMovement->WaterBounds.IsInsideXY(SpawnLoc) &&
			SpawnLoc.Z < SnorkelerMovement->GetWaterSurfaceZ() - HalfH * 0.35f)
		{
			SnorkelerMovement->ResetToSurfaceAt(SpawnLoc);
			// Look slightly down the way the game mode's post-goal restart does: with pitch 0 the
			// boom sits above a swimmer who floats 55 cm under the plane and clips them off the
			// bottom of the frame.
			if (AController* C = GetController())
			{
				FRotator Look = C->GetControlRotation();
				Look.Pitch = SpawnControlPitch;
				C->SetControlRotation(Look);
			}
			UE_LOG(LogSnorkeler, Log, TEXT("Spawned in the water at %s; starting at the surface."),
				*SpawnLoc.ToCompactString());
		}
	}

	// Last: every component the profile writes into exists by now (the movement component and the
	// breath component are constructor subobjects, but ApplySkills is also what logs the profile and
	// that reads Team, which the deferred bot spawn sets just before FinishSpawning).
	ApplySkills();
}

void ASnorkelerCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bReplayPlayback)
	{
		// Passive visual playback is driven in two-pass lockstep by UUwhReplaySubsystem
		// (all kinematics + puck first, then all skinned bodies so PackContact sees updated neighbors).
		return;
	}
	// Pose before cameras: the FPV eye point hangs off the animated skull joint, so it can only be
	// read once UpdateBodyAnimation has placed the head this frame, and UpdateCamera's waterline
	// test then sees the eye where it actually is. Third-person framing is unaffected - the boom
	// hangs off the capsule, not off the mesh.
	// Dead ball: the human's pawn swims itself back to the wall (the input handlers are muted while
	// bAutoPilot). Before the pose, so this frame's movement input is in before the mesh is placed.
	if (bAutoPilot && !bAiPawn)
	{
		UpdateAutoPilot(DeltaSeconds);
	}
	// Look-to-swim: in the mask view the human player swims where they look (PhysSwim reads this
	// before it moves the capsule this frame). Bots, referees and the auto-pilot steer with flat
	// input plus the held rise / dive, so they never get it.
	if (SnorkelerMovement)
	{
		const bool bHumanDriven = !bAutoPilot && !bAiPawn && !bReferee && IsPlayerControlled();
		// Look-to-swim in both views (third person too, after device playtesting).
		SnorkelerMovement->bLookDrivesVertical = bLookToSwimInFirstPerson && bHumanDriven;
		// Bottom snap: the human lets go of the bottom by looking up past BottomUnsnapPitch (either
		// view); rise held lets anybody go, which is how the bots and referees leave it.
		SnorkelerMovement->bLookUpUnsnap = bHumanDriven && Controller
			&& FRotator::NormalizeAxis(Controller->GetControlRotation().Pitch) > SnorkelerMovement->BottomUnsnapPitch;
	}
	UpdateMeshPose(DeltaSeconds);
	UpdateBodyAnimation(DeltaSeconds);
	UpdateSignalPose(DeltaSeconds);   // referee hand signals override the arm joints just written (SnorkelerCharacterReferee.cpp)
	UpdateGear();
	UpdateSkinWetness(DeltaSeconds);
	// Distance LOD: re-measured every DetailLodInterval (0.25 s), not every frame, and a no-op when
	// the tier does not change. Presentation only - it hides visual meshes and never touches a
	// component gameplay reads (StickBladeTip and SnorkelTop keep their transforms either way).
	UpdateDetailLod(DeltaSeconds);
	// Skin the body to the joints UpdateBodyAnimation / UpdateSignalPose just posed. After the LOD, so
	// a tier switch made this tick is skinned straight away; the cameras never read the skin.
	UpdateSkinnedBody(DeltaSeconds);
	// Cameras and ambience are the player's alone; the AI opponent's pawn skips them (nothing looks
	// through its boom and its ambience beds would double the player's).
	if (!bAiPawn && !bReferee)
	{
		UpdateFirstPersonCamera(DeltaSeconds);
		UpdateCamera(DeltaSeconds);
		UpdateAmbience(DeltaSeconds);
	}
	UpdatePuckInteraction(DeltaSeconds);
	const FVector CurStickPt = GetStickPoint();
	const float MaxBladeStep = FMath::Max(150.f, 600.f * FMath::Max(DeltaSeconds, 0.f));
	PrevStickPoint = (bHasPrevStickPoint && FVector::DistSquared(CurStickPt, LastStickPoint) <= FMath::Square(MaxBladeStep))
		? LastStickPoint : CurStickPt;
	LastStickPoint = CurStickPt;
	bHasPrevStickPoint = true;
}

// ---------------------------------------------------------------------------
// Underwater-hockey puck
// ---------------------------------------------------------------------------
bool ASnorkelerCharacter::IsAtPoolBottom() const
{
	if (GetSwimState() != ESwimState::Underwater) { return false; }
	if (!SnorkelerMovement || !SnorkelerMovement->bHasWater) { return false; }
	return (GetActorLocation().Z - SnorkelerMovement->WaterBounds.Min.Z) <= BottomBand;
}

FVector ASnorkelerCharacter::GetStickPoint() const
{
	const double FloorZ = (SnorkelerMovement && SnorkelerMovement->bHasWater)
		? SnorkelerMovement->WaterBounds.Min.Z : -300.0;

	// Water referee: no pusher - the puck is carried in the hand, RefereeCarryOffset ahead of the
	// capsule centre along the horizontal facing (the travel direction when moving), floor-snapped
	// like every other stick point so the carry / pick-up code works unchanged (docs/referees.md).
	if (bReferee)
	{
		const FVector Centre = GetActorLocation();
		FVector Fwd = GetActorForwardVector();
		if (SnorkelerMovement)
		{
			FVector V = SnorkelerMovement->Velocity;
			V.Z = 0.f;
			if (V.SizeSquared() > 20.f * 20.f) { Fwd = V; }
		}
		Fwd.Z = 0.f;
		Fwd = Fwd.GetSafeNormal();
		if (Fwd.IsNearlyZero()) { Fwd = FVector::ForwardVector; }

		FVector P = Centre + Fwd * RefereeCarryOffset;
		P.Z = FloorZ;
		return P;
	}

	// Preferred: the real blade anchor. StickBladeTip sits 5 cm off the middle of the blade's
	// inner (concave) pushing face, so the puck rides just in front of that face instead of
	// under the hand. The offset is clamped so a mis-tuned grip can never fling the puck away.
	if (StickBladeTip)
	{
		const FVector Origin = GetActorLocation();
		FVector Off = StickBladeTip->GetComponentLocation() - Origin;
		Off.Z = 0.f;
		if (Off.SizeSquared() > FMath::Square(StickPointMaxRadius))
		{
			Off = Off.GetSafeNormal() * StickPointMaxRadius;
		}
		if (!Off.IsNearlyZero())
		{
			FVector P = Origin + Off;
			P.Z = FloorZ;
			return P;
		}
	}

	// Fallback (component missing / degenerate): the old capsule-forward * StickOffset point.
	const FVector Centre = GetActorLocation();

	FVector Fwd = GetActorForwardVector();
	if (SnorkelerMovement)
	{
		FVector V = SnorkelerMovement->Velocity;
		V.Z = 0.f;
		if (V.SizeSquared() > 20.f * 20.f) { Fwd = V; }
	}
	Fwd.Z = 0.f;
	Fwd = Fwd.GetSafeNormal();
	if (Fwd.IsNearlyZero()) { Fwd = FVector::ForwardVector; }

	FVector P = Centre + Fwd * StickOffset;
	P.Z = FloorZ;
	return P;
}

FVector ASnorkelerCharacter::GetStickPushDirection() const
{
	// Bumps and flicks go straight ahead along the VIEW direction (controller yaw, Z dropped): the
	// player aims with the camera, not with wherever the blade tip happens to sit off the midline.
	FVector Dir = FVector::ZeroVector;
	if (const AController* C = GetController())
	{
		Dir = FRotator(0.f, C->GetControlRotation().Yaw, 0.f).Vector();
	}
	if (Dir.IsNearlyZero())
	{
		Dir = GetActorForwardVector();
		Dir.Z = 0.f;
	}
	Dir = Dir.GetSafeNormal();
	return Dir.IsNearlyZero() ? FVector::ForwardVector : Dir;
}

// ---------------------------------------------------------------------------
// Stealing: taking a puck off the swimmer who is carrying it.
//
// Range is measured flat from the stick point, not the body, because the stick is what actually
// reaches the puck (the carrier holds it against the front of their own stick). StealRadius is
// 12 in, about a blade and a half - close enough that it takes a real approach, loose enough that
// the two pushers do not have to touch.
// ---------------------------------------------------------------------------
APuckActor* ASnorkelerCharacter::FindStealTarget(float& OutDistance) const
{
	OutDistance = 0.f;
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }

	// On the bottom only, like a pick-up: nobody takes a puck off the tile from up at the surface.
	if (!IsAtPoolBottom()) { return nullptr; }

	// Measured FLAT from the floor-snapped stick point - where a carried puck rides, and what the AI
	// already aims its steals with. The old straight-line distance from StickBladeTip also counted
	// the height of the stick and of the swimmer above the tile, so a puck that looked right under
	// the stick on screen was out of range and the STICK outline almost never lit.
	const FVector Blade = GetStickPoint();

	APuckActor* Best = nullptr;
	float BestDist = StealRadius;
	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		APuckActor* P = *It;
		if (!P) { continue; }
		const ASnorkelerCharacter* Holder = P->GetCarrier();
		if (!Holder || Holder == this) { continue; }   // loose pucks are a pick-up, not a steal
		if (Holder->bReferee) { continue; }            // the referee carrying it back is never a target
		const float D = static_cast<float>(FVector::Dist2D(Blade, P->GetActorLocation()));
		if (D <= BestDist)
		{
			BestDist = D;
			Best = P;
		}
	}
	if (Best) { OutDistance = BestDist; }
	return Best;
}

bool ASnorkelerCharacter::CanStealNow() const
{
	// Exactly the conditions a stick press runs through (Input_StickStarted -> TryStealPuck ->
	// APuckActor::TransferTo), so the green STICK outline never promises a steal that would fail:
	// not already carrying, not a referee, not on the dead-ball auto-pilot, play live, somebody
	// else's puck inside StealRadius of the blade, and not locked out as its last victim.
	if (CarriedPuck.IsValid() || bReferee || bAutoPilot || !IsActivePlayer()) { return false; }
	if (const UWorld* World = GetWorld())
	{
		if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			if (!GM->IsPlayLive()) { return false; }
		}
	}
	float Dist = 0.f;
	const APuckActor* Target = FindStealTarget(Dist);
	return Target && Target->CanTransferTo(this);
}

void ASnorkelerCharacter::StartStickReach()
{
	StickReachAge = 0.f;
	++StickReachCount;
}

float ASnorkelerCharacter::GetStealDebugDistance() const
{
	// Same measure as FindStealTarget, but at any range and ignoring the bottom rule, so the debug
	// readout can say how far off a steal is rather than only whether it is on.
	const UWorld* World = GetWorld();
	if (!World) { return -1.f; }
	const FVector Stick = GetStickPoint();
	float Best = -1.f;
	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		const APuckActor* P = *It;
		if (!P) { continue; }
		const ASnorkelerCharacter* Holder = P->GetCarrier();
		if (!Holder || Holder == this || Holder->bReferee) { continue; }
		const float D = static_cast<float>(FVector::Dist2D(Stick, P->GetActorLocation()));
		if (Best < 0.f || D < Best) { Best = D; }
	}
	return Best;
}

bool ASnorkelerCharacter::TryStealPuck()
{
	// Dead ball: nobody plays the puck between a goal and the buzzer (docs/referees.md), and a
	// referee never takes it off anybody. Neither does a swimmer who is not in the game (subbed off).
	if (bReferee || !IsActivePlayer()) { return false; }
	if (const UWorld* World = GetWorld())
	{
		if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			if (!GM->IsPlayLive()) { return false; }
		}
	}

	float Dist = 0.f;
	APuckActor* Target = FindStealTarget(Dist);
	if (!Target) { return false; }

	// Grab the victim's name before the transfer clears the pointer.
	const ASnorkelerCharacter* Victim = Target->GetCarrier();
	const FString VictimName = Victim ? Victim->GetName() : FString(TEXT("nobody"));

	if (!Target->TransferTo(this)) { return false; }

	CarriedPuck = Target;    // TransferTo sets this too; belt and braces, as elsewhere
	bFlickPrimed = false;
	UE_LOG(LogSnorkeler, Log, TEXT("Steal: %s took the puck off %s at %.1f cm (StealRadius %.1f)"),
		*GetName(), *VictimName, Dist, StealRadius);
	return true;
}

void ASnorkelerCharacter::UpdatePuckInteraction(float DeltaSeconds)
{
	const bool bAtBottom = IsAtPoolBottom();

	// Wind-up blend for the pusher; UpdateGear reads it next frame. It grows with the flick power, so
	// the blade visibly draws back further the longer the button is held.
	FlickWindupBlend = FMath::FInterpTo(FlickWindupBlend, bFlickPrimed ? GetFlickPower() : 0.f, DeltaSeconds, FlickWindupSpeed);

	// Off the court (on the bench, or called off and swimming to the box): hands off the puck.
	if (!IsActivePlayer())
	{
		if (APuckActor* Dropped = CarriedPuck.Get()) { Dropped->ClearCarrier(); }
		CarriedPuck = nullptr;
		bFlickPrimed = false;
		return;
	}

	if (APuckActor* Held = CarriedPuck.Get())
	{
		// Priming is timed here rather than in the input handler: Enhanced Input hands the callback
		// no delta, and a per-frame clock also primes correctly if the puck is picked up mid-hold.
		// Primed = past the tap window, i.e. the release will be a flick and power is building.
		if (bStickHeld && !bFlickPrimed && bAtBottom && StickHeldSeconds() > FlickTapMaxSeconds)
		{
			bFlickPrimed = true;
			UE_LOG(LogSnorkeler, Log, TEXT("Flick power building"));
		}

		const float Dist = FVector::Dist(GetActorLocation(), Held->GetActorLocation());
		if (!bAtBottom || Dist > ArmReach * 1.5f)
		{
			Held->ClearCarrier();
			CarriedPuck = nullptr;
			bFlickPrimed = false;
			UE_LOG(LogSnorkeler, Log, TEXT("Puck released at %s (%s)"),
				*Held->GetActorLocation().ToCompactString(), bAtBottom ? TEXT("out of reach") : TEXT("left the bottom"));
		}
		return;
	}

	// Nothing on the stick: there is nothing to prime.
	bFlickPrimed = false;

	if (!bAtBottom) { return; }

	// A puck is reachable if it is within ArmReach of the body OR within BladeReach of the blade
	// itself, so you can hook a puck that is a little further out than the body alone would allow.
	const FVector BodyPoint = GetActorLocation();
	const FVector BladePoint = GetStickPoint();
	const float ArmReachSq = ArmReach * ArmReach;
	const float BladeReachSq = BladeReach * BladeReach;

	APuckActor* Best = nullptr;
	float BestScore = TNumericLimits<float>::Max();
	for (TActorIterator<APuckActor> It(GetWorld()); It; ++It)
	{
		APuckActor* P = *It;
		// Sliding, flying and just-stopped pucks are not carriable (see APuckActor::IsCarriable),
		// and neither is one that was stolen off *this* swimmer within the last StealProtectSeconds.
		if (!P || !P->IsCarriableBy(this)) { continue; }
		const FVector PL = P->GetActorLocation();
		const float BodyD2 = static_cast<float>(FVector::DistSquared(BodyPoint, PL));
		const float BladeD2 = static_cast<float>(FVector::DistSquared(BladePoint, PL));
		if (BodyD2 > ArmReachSq && BladeD2 > BladeReachSq) { continue; }
		const float Score = FMath::Min(BodyD2, BladeD2);
		if (Score < BestScore) { BestScore = Score; Best = P; }
	}
	if (Best)
	{
		// Nearest wins. Pick-up used to go to whichever swimmer happened to tick first in the frame the
		// puck's lock ran out, so a defender 1 m off took a landed pass from the receiver standing on
		// it (the strike play's RF, 45 cm from the puck, lost it that way). If another eligible swimmer
		// is closer, leave it to them; they take it in their own tick this frame.
		for (TActorIterator<ASnorkelerCharacter> It(GetWorld()); It; ++It)
		{
			const ASnorkelerCharacter* Other = *It;
			if (!Other || Other == this || Other->CarriedPuck.IsValid() || !Other->IsActivePlayer()
				|| !Other->IsAtPoolBottom() || !Best->IsCarriableBy(Other))
			{
				continue;
			}
			const FVector PL = Best->GetActorLocation();
			const float OBody = static_cast<float>(FVector::DistSquared(Other->GetActorLocation(), PL));
			const float OBlade = static_cast<float>(FVector::DistSquared(Other->GetStickPoint(), PL));
			const float OArmSq = Other->ArmReach * Other->ArmReach;
			const float OBladeSq = Other->BladeReach * Other->BladeReach;
			if (OBody > OArmSq && OBlade > OBladeSq) { continue; }
			// The same score as the choice of puck above: the nearer of body and blade.
			if (FMath::Min(OBody, OBlade) < BestScore) { return; }
		}

		CarriedPuck = Best;
		Best->SetCarrier(this);
		UE_LOG(LogSnorkeler, Log, TEXT("Puck picked up at %s (%.0f cm from body / blade)"),
			*Best->GetActorLocation().ToCompactString(), FMath::Sqrt(BestScore));
	}
}

// ---------------------------------------------------------------------------
// Procedural underwater-hockey body + gear
//
// Reference kit (CMAS UWH rules / Wikipedia): low-volume twin-lens mask, short
// wide-bore snorkel, closed-heel fins, water-polo cap with rigid ear guards, a
// protective glove on the stick hand and a ~350 x 100 x 50 mm one-handed pusher.
// Pose on the bottom: prone, head lifted off the spine, stick arm extended
// forward and angled down at the puck, other arm trailing along the flank and
// sculling; propulsion is a flutter kick with the arms almost still.
//
// The joints and the kit (mask, snorkel, cap, fins, pusher) are built here in
// the constructor, the kit from engine primitives. The body itself - skin, suit,
// glove - is a generated mesh skinned to the joints (SnorkelerBodyMesh.*,
// RebuildSkinnedBody / UpdateSkinnedBody). Body space (BodyRoot and every joint
// under it at rest) is +X forward, +Y right, +Z up, origin at the soles. Limbs
// hang along their parent's -Z, so a positive pitch on a joint swings that limb
// forward.
// ---------------------------------------------------------------------------
namespace
{
	UStaticMeshComponent* MakePart(AActor* Owner, const TCHAR* Name, UStaticMesh* Mesh, USceneComponent* Parent,
		const FVector& RelLoc, const FRotator& RelRot, const FVector& Scale)
	{
		UStaticMeshComponent* C = Owner->CreateDefaultSubobject<UStaticMeshComponent>(Name);
		C->SetStaticMesh(Mesh);
		C->SetupAttachment(Parent);
		C->SetRelativeLocation(RelLoc);
		C->SetRelativeRotation(RelRot);
		C->SetRelativeScale3D(Scale);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		// Shadows stay on here so the editor / Windows look is unchanged for a pawn nobody has
		// flagged yet; ApplyBodyShadowSettings turns them off at BeginPlay for AI and referee pawns
		// (see the iOS render-budget block in the header).
		C->bCastDynamicShadow = true;
		// Cheap mobile wins on a purely decorative primitive: it is never a decal receiver (that
		// costs it a slot in the decal pass) and it can never block navigation (it has no collision,
		// but the flag is still queried when the nav system walks an actor's components).
		C->bReceivesDecals = false;
		C->SetCanEverAffectNavigation(false);
		return C;
	}

	USceneComponent* MakeJoint(AActor* Owner, const TCHAR* Name, USceneComponent* Parent, const FVector& RelLoc)
	{
		USceneComponent* J = Owner->CreateDefaultSubobject<USceneComponent>(Name);
		J->SetupAttachment(Parent);
		J->SetRelativeLocation(RelLoc);
		return J;
	}

	/** 0 at A, 1 at B, clamped. */
	float Ramp01(float V, float A, float B)
	{
		return (B - A > UE_KINDA_SMALL_NUMBER) ? FMath::Clamp((V - A) / (B - A), 0.f, 1.f) : (V >= B ? 1.f : 0.f);
	}

	/** Component-wise rotator blend. Explicit so there is no ambiguity with FMath::Lerp overloads. */
	FRotator BlendRot(const FRotator& A, const FRotator& B, float T)
	{
		return FRotator(FMath::Lerp(A.Pitch, B.Pitch, T), FMath::Lerp(A.Yaw, B.Yaw, T), FMath::Lerp(A.Roll, B.Roll, T));
	}
}

void ASnorkelerCharacter::BuildBody()
{
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UStaticMesh* Cube = CubeFinder.Object;
	UStaticMesh* Cyl = CylFinder.Object;
	UStaticMesh* Sphere = SphereFinder.Object;
	if (!Cube || !Cyl || !Sphere) { return; }

	// ---- joint hierarchy ----------------------------------------------------
	// Yaw +90 turns mesh space (forward = +Y, left = +X) into body space (forward = +X, right = +Y),
	// which - since GetMesh() carries the base yaw -90 - makes body space identical to actor space
	// when the body is upright. Proportions are for a ~180 cm athlete; heights are body-space Z.
	BodyRoot = MakeJoint(this, TEXT("BodyRoot"), GetMesh(), FVector::ZeroVector);
	BodyRoot->SetRelativeRotation(FRotator(0.f, 90.f, 0.f));

	JointPelvis = MakeJoint(this, TEXT("JointPelvis"), BodyRoot, FVector(0.f, 0.f, 90.f));
	JointSpine  = MakeJoint(this, TEXT("JointSpine"),  JointPelvis, FVector::ZeroVector);
	JointChest  = MakeJoint(this, TEXT("JointChest"),  JointSpine, FVector(0.f, 0.f, 58.f));   // shoulders at Z 148
	JointNeck   = MakeJoint(this, TEXT("JointNeck"),   JointChest, FVector(0.f, 0.f, 4.f));    // Z 152
	HeadGear    = MakeJoint(this, TEXT("HeadGear"),    JointNeck,  FVector(0.f, 0.f, 16.f));   // skull centre, Z 168

	JointHipL   = MakeJoint(this, TEXT("JointHipL"),   JointPelvis, FVector(0.f, -9.5f, 0.f));
	JointHipR   = MakeJoint(this, TEXT("JointHipR"),   JointPelvis, FVector(0.f,  9.5f, 0.f));
	JointKneeL  = MakeJoint(this, TEXT("JointKneeL"),  JointHipL,  FVector(0.f, 0.f, -42.f));  // 42 cm thigh
	JointKneeR  = MakeJoint(this, TEXT("JointKneeR"),  JointHipR,  FVector(0.f, 0.f, -42.f));
	FootGearL   = MakeJoint(this, TEXT("FootGearL"),   JointKneeL, FVector(0.f, 0.f, -40.f));  // 40 cm shin -> ankle at Z 8
	FootGearR   = MakeJoint(this, TEXT("FootGearR"),   JointKneeR, FVector(0.f, 0.f, -40.f));
	FinVisualRootL = MakeJoint(this, TEXT("FinVisualRootL"), BodyRoot, FVector::ZeroVector);
	FinVisualRootR = MakeJoint(this, TEXT("FinVisualRootR"), BodyRoot, FVector::ZeroVector);
	HeadVisualRoot = MakeJoint(this, TEXT("HeadVisualRoot"), BodyRoot, FVector::ZeroVector);
	StickVisualRoot = MakeJoint(this, TEXT("StickVisualRoot"), BodyRoot, FVector::ZeroVector);

	JointShoulderL = MakeJoint(this, TEXT("JointShoulderL"), JointChest, FVector(0.f, -19.f, 0.f));
	JointShoulderR = MakeJoint(this, TEXT("JointShoulderR"), JointChest, FVector(0.f,  19.f, 0.f));
	JointElbowL = MakeJoint(this, TEXT("JointElbowL"), JointShoulderL, FVector(0.f, 0.f, -30.f)); // 30 cm upper arm
	JointElbowR = MakeJoint(this, TEXT("JointElbowR"), JointShoulderR, FVector(0.f, 0.f, -30.f));
	JointHandL  = MakeJoint(this, TEXT("JointHandL"),  JointElbowL, FVector(0.f, 0.f, -27.f));    // 27 cm forearm
	JointHandR  = MakeJoint(this, TEXT("JointHandR"),  JointElbowR, FVector(0.f, 0.f, -27.f));

	// ---- skin and suit ------------------------------------------------------
	// What the player sees of the swimmer is a generated, CPU-skinned mesh (SnorkelerBodyMesh.*), not
	// primitives: one smooth surface from the crotch up into the skull with arms, hands and fingers,
	// legs and feet, in skin / suit / glove sections, skinned every tick to the joints above
	// (UpdateSkinnedBody), plus a head on HeadGear. Both components are empty here: the geometry is
	// generated at BeginPlay, once bReferee is known and only if something can render it
	// (RebuildSkinnedBody). Neither has collision or any navigation relevance.
	auto MakeSkin = [this](const TCHAR* Name, USceneComponent* Parent) -> UProceduralMeshComponent*
	{
		UProceduralMeshComponent* C = CreateDefaultSubobject<UProceduralMeshComponent>(Name);
		C->SetupAttachment(Parent);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetGenerateOverlapEvents(false);
		C->bUseAsyncCooking = false;
		C->bCastDynamicShadow = true;   // ApplyBodyShadowSettings decides at BeginPlay, as for the gear
		C->bReceivesDecals = false;
		C->SetCanEverAffectNavigation(false);
		// The bounds come from the skinned vertices, which trail the pose on a pawn skinned at a reduced
		// rate (distant or off-screen, see UpdateSkinnedBody); the slack keeps a reaching arm from being
		// culled at the screen edge in the frames before its next pass.
		C->BoundsScale = 1.25f;
		return C;
	};
	SkinnedBody = MakeSkin(TEXT("SkinnedBody"), BodyRoot);
	HeadSkin = MakeSkin(TEXT("HeadSkin"), HeadGear);

	// ---- worn kit -----------------------------------------------------------
	// Gear() adds the part to GearMeshes and, when bDetail, also to the tier-1 drop list: the lens,
	// the strap, the whole snorkel and the ear guards are centimetre-scale trim that reads as noise
	// past ~8 m. The mask body and the cap stay - they are the head's silhouette and its team colour.
	auto Gear = [&](const TCHAR* Name, UStaticMesh* PartMesh, const FVector& Loc, const FRotator& Rot,
					const FVector& Scale, bool bDetail)
	{
		UStaticMeshComponent* C = MakePart(this, Name, PartMesh, HeadGear, Loc, Rot, Scale);
		GearMeshes.Add(C);
		if (bDetail) { DetailTier1Parts.Add(C); }
		return C;
	};
	// Mask + twin lens + strap, offsets relative to the skull centre. Fitted to the generated head
	// (SnorkelerHeadMesh.cpp). ResolveBodyShapes swaps the mask, strap, cap and snorkel bend for generated meshes:
	// the frame comes down over the nose to the upper lip, and the strap is an ellipse that clears the
	// cap all the way round and runs through the ear guards into the sides of the frame.
	Gear(TEXT("Mask"),      Cube, FVector(9.5f, 0.f, 0.75f), FRotator::ZeroRotator, FVector(0.05f, 0.17f, 0.10f),   false);
	Gear(TEXT("MaskLens"),  Cube, FVector(12.5f, 0.f, 1.5f), FRotator::ZeroRotator, FVector(0.012f, 0.15f, 0.065f), true);
	Gear(TEXT("MaskStrap"), Cyl,  FVector(-0.3f, 0.f, 3.f),  FRotator::ZeroRotator, FVector(0.245f, 0.20f, 0.03f),  true);
	// Short wide-bore snorkel down the left side of the head.
	{
		// The bend starts at the lips (SnorkelerBodyMesh SnkHeadBrushes) and clears the cheek.
		const FVector BendStart(9.8f, -0.8f, -7.4f), BendEnd(4.f, -11.5f, -1.5f);
		const FVector Dir = (BendEnd - BendStart);
		Gear(TEXT("SnorkelBend"), Cyl, (BendStart + BendEnd) * 0.5f,
			FRotationMatrix::MakeFromZ(Dir.GetSafeNormal()).Rotator(), FVector(0.027f, 0.027f, Dir.Size() / 100.f), true);
	}
	Gear(TEXT("SnorkelTube"), Cyl,    FVector(4.f, -11.5f, 13.f), FRotator::ZeroRotator, FVector(0.020f, 0.020f, 0.29f), true);
	// NB SnorkelTop is a GAMEPLAY component as well as a visual one - UBreathComponent reads its
	// world Z to decide whether the snorkel is under the surface. The LOD only ever hides it
	// (SetVisibility), so its transform keeps updating and breathing is bit-identical at every tier.
	Gear(TEXT("SnorkelTop"),  Sphere, FVector(4.f, -11.5f, 28.f), FRotator::ZeroRotator, FVector(0.028f, 0.028f, 0.036f), true);
	// Water-polo cap with shallow rounded ear cups fitted snugly against the sides of the head.
	Gear(TEXT("Cap"),     Sphere, FVector(-1.f, 0.f, 4.5f),   FRotator::ZeroRotator, FVector(0.226f, 0.19f, 0.19f),   false);
	Gear(TEXT("CapEarL"), Sphere, FVector(-1.f, -8.75f, 0.2f), FRotator::ZeroRotator, FVector(0.064f, 0.036f, 0.066f), true);
	Gear(TEXT("CapEarR"), Sphere, FVector(-1.f,  8.75f, 0.2f), FRotator::ZeroRotator, FVector(0.064f, 0.036f, 0.066f), true);

	// ---- fins (long freediving-style blades, ~55 cm, slightly flexed) -------
	FinMeshes.Add(MakePart(this, TEXT("FinPocketL"), Cyl,  FootGearL, FVector(9.f, 0.f, -3.f),  FRotator(90.f, 0.f, 0.f), FVector(0.13f, 0.13f, 0.26f)));
	FinMeshes.Add(MakePart(this, TEXT("FinPocketR"), Cyl,  FootGearR, FVector(9.f, 0.f, -3.f),  FRotator(90.f, 0.f, 0.f), FVector(0.13f, 0.13f, 0.26f)));
	FinMeshes.Add(MakePart(this, TEXT("FinBladeAL"), Cube, FootGearL, FVector(30.f, 0.f, -5.f), FRotator(-7.f, 0.f, 0.f),  FVector(0.28f, 0.19f, 0.016f)));
	FinMeshes.Add(MakePart(this, TEXT("FinBladeAR"), Cube, FootGearR, FVector(30.f, 0.f, -5.f), FRotator(-7.f, 0.f, 0.f),  FVector(0.28f, 0.19f, 0.016f)));
	FinMeshes.Add(MakePart(this, TEXT("FinBladeBL"), Cube, FootGearL, FVector(56.f, 0.f, -10.f), FRotator(-16.f, 0.f, 0.f), FVector(0.28f, 0.155f, 0.013f)));
	FinMeshes.Add(MakePart(this, TEXT("FinBladeBR"), Cube, FootGearR, FVector(56.f, 0.f, -10.f), FRotator(-16.f, 0.f, 0.f), FVector(0.28f, 0.155f, 0.013f)));

	// ---- pusher -------------------------------------------------------------
	// CMAS: one piece, fits a 350 x 100 x 50 mm box, held in one gloved hand, uniformly black or
	// white per team. Built in its own frame under StickRoot, whose origin is the handle centre -
	// exactly the point the curled fingers close on:
	//     +X   butt -> blade tip (the ~350 mm axis)
	//     -Y   the side the hook curls toward, back toward the swimmer
	//     +Z   the plate's thickness; StickGripRotation's roll puts this axis off the tile
	// StickGripRotation seats that frame in the hand (pitch -18 is the handle's cant off the
	// across-the-palm axis) and is re-applied every tick by UpdateGear so it can be tuned live in the
	// details panel.
	StickRoot = MakeJoint(this, TEXT("StickRoot"), JointHandR, StickGripOffset);
	StickRoot->SetRelativeRotation(StickGripRotation);

	// One smooth plate (SnorkelerStickMesh.*) whose outline is traced from a reference render of a
	// pusher, replacing the old handle box, butt ball, finger grooves, knuckle guard and four stepped
	// blade boxes: a straight ~3 cm handle, a small step down where it meets the blade, then a blade
	// whose top edge rises in an S-curve while the hook side hollows out into a rounded hook tip -
	// 35 x 6.9 x 2 cm, inside the CMAS box. The hook still curls toward -Y (back toward the swimmer,
	// as a real pusher's does), the handle centre is still the origin, so the grip, the flick
	// wind-up, the handedness mirror and the carry anchor are all unchanged.
	// BuildBody runs in the constructor (every part is a default subobject), which is no place to build
	// a mesh - class defaults are made at startup and during the cook, before there is a renderer. So
	// the part starts as a flat box of the plate's footprint and ResolveBodyShapes swaps it onto the
	// shared runtime-built mesh at BeginPlay; a render-less process simply keeps the box.
	StickMeshes.Add(MakePart(this, TEXT("StickPlate"), Cube, StickRoot, FVector(11.f, 0.f, -0.6f),
		FRotator::ZeroRotator, FVector(0.35f, 0.05f, 0.014f)));

	// Puck anchor: the middle of the hook's concave (-Y) face, pushed 5 cm off it (puck radius
	// 4 cm + 1 cm gap), i.e. in the crook of the hook on the player's side of the blade.
	// GetStickPoint() returns this, so the puck is cradled by the hook instead of sitting under
	// the hand or on the far side of the blade.
	StickBladeTip = MakeJoint(this, TEXT("StickBladeTip"), StickRoot, StickAnchorOffset);

	for (UStaticMeshComponent* C : StickMeshes) { C->SetVisibility(false); }
}

// ---------------------------------------------------------------------------
// iOS / mobile render budget (branch ios-render; docs/ios_rendering.md)
//
// Three independent, presentation-only levers over the 72 static mesh components BuildBody makes:
//   1. shadows      - every part is a second draw in the shadow-depth pass; only the human needs it
//   2. low-poly     - the engine sphere is ~960 tris and a pawn carries twelve of them
//   3. detail tiers - distance-driven visibility, in three steps
// None of this moves, detaches or destroys a component: StickBladeTip and SnorkelTop keep their
// transforms at every tier, so GetStickPoint(), the pick-up band and UBreathComponent are unchanged.
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::ResolveBodyShapes()
{
	// The pusher plate (SnorkelerStickMesh): BuildBody made it as a placeholder box in the
	// constructor; now there is a renderer, put the shared runtime-built mesh on it. The mesh is
	// authored in the stick frame, so the part goes back to the frame origin at unit scale - keeping
	// the sign of the Y scale, which the handedness mirror may already have flipped. The material
	// override set by ApplyGearMaterials lives on the component and survives the swap.
	if (UStaticMesh* const PlateMesh = SnorkelerStickMesh::GetMK1())
	{
		for (UStaticMeshComponent* Part : StickMeshes)
		{
			if (!Part || Part->GetStaticMesh() == PlateMesh || !Part->GetName().StartsWith(TEXT("StickPlate"))) { continue; }
			const double HandSign = (Part->GetRelativeScale3D().Y < 0.0) ? -1.0 : 1.0;
			Part->SetStaticMesh(PlateMesh);
			Part->SetRelativeLocation(FVector::ZeroVector);
			Part->SetRelativeScale3D(FVector(1.0, HandSign, 1.0));
		}
	}

	// Fins and mask (SnorkelerGearMesh): the same swap. The pocket cylinder becomes the moulded foot
	// pocket, the first blade box the whole bent, railed blade, and the second blade box is emptied
	// (it stays in FinMeshes so the in-water visibility toggle and the materials need no change). The
	// mask box becomes the twin-lens frame and the lens box the two glass panes. All are authored in
	// the joint frame the placeholder hangs from, so the part goes back to its origin at unit scale.
	auto UseGenerated = [](UStaticMeshComponent* Part, UStaticMesh* Generated)
	{
		if (!Part || !Generated || Part->GetStaticMesh() == Generated) { return; }
		Part->SetStaticMesh(Generated);
		Part->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
		Part->SetRelativeScale3D(FVector::OneVector);
	};
	if (UStaticMesh* const Pocket = SnorkelerGearMesh::GetFinPocket())
	{
#if PLATFORM_IOS || PLATFORM_ANDROID
		const bool bFlexTwoPartFin = false;
#else
		const bool bFlexTwoPartFin = (!GetWorld() || GetWorld()->GetFeatureLevel() > ERHIFeatureLevel::ES3_1);
#endif
		UStaticMesh* const SingleBlade = bFlexTwoPartFin ? nullptr : SnorkelerGearMesh::GetFinBlade();
		UStaticMesh* const BladeProx = bFlexTwoPartFin ? SnorkelerGearMesh::GetFinBladeProximal() : nullptr;
		UStaticMesh* const BladeDist = bFlexTwoPartFin ? SnorkelerGearMesh::GetFinBladeDistal() : nullptr;
		const FVector ProxHinge = SnorkelerGearMesh::GetFinBladeProximalHinge();
		const FVector DistHinge = SnorkelerGearMesh::GetFinBladeDistalHinge();
		CachedFinBladeAL = nullptr;
		CachedFinBladeAR = nullptr;
		CachedFinBladeBL = nullptr;
		CachedFinBladeBR = nullptr;
		for (UStaticMeshComponent* Part : FinMeshes)
		{
			if (!Part) { continue; }
			const FString N = Part->GetName();
			if (N.StartsWith(TEXT("FinPocket"))) { UseGenerated(Part, Pocket); }
			else if (N == TEXT("FinBladeAL"))
			{
				if (bFlexTwoPartFin && BladeProx) { CachedFinBladeAL = Part; UseGenerated(Part, BladeProx); Part->SetRelativeLocation(ProxHinge); }
				else if (SingleBlade)             { UseGenerated(Part, SingleBlade); }
			}
			else if (N == TEXT("FinBladeAR"))
			{
				if (bFlexTwoPartFin && BladeProx) { CachedFinBladeAR = Part; UseGenerated(Part, BladeProx); Part->SetRelativeLocation(ProxHinge); }
				else if (SingleBlade)             { UseGenerated(Part, SingleBlade); }
			}
		}
		for (UStaticMeshComponent* Part : FinMeshes)
		{
			if (!Part) { continue; }
			const FString N = Part->GetName();
			if (N == TEXT("FinBladeBL"))
			{
				if (bFlexTwoPartFin && CachedFinBladeAL && BladeDist)
				{
					CachedFinBladeBL = Part;
					Part->AttachToComponent(CachedFinBladeAL, FAttachmentTransformRules::KeepRelativeTransform);
					UseGenerated(Part, BladeDist);
					Part->SetRelativeLocation(DistHinge);
				}
				else if (SingleBlade) { Part->SetStaticMesh(nullptr); }
			}
			else if (N == TEXT("FinBladeBR"))
			{
				if (bFlexTwoPartFin && CachedFinBladeAR && BladeDist)
				{
					CachedFinBladeBR = Part;
					Part->AttachToComponent(CachedFinBladeAR, FAttachmentTransformRules::KeepRelativeTransform);
					UseGenerated(Part, BladeDist);
					Part->SetRelativeLocation(DistHinge);
				}
				else if (SingleBlade) { Part->SetStaticMesh(nullptr); }
			}
		}
	}
	for (UStaticMeshComponent* Part : GearMeshes)
	{
		if (!Part) { continue; }
		const FString N = Part->GetName();
		if (N == TEXT("Mask"))             { UseGenerated(Part, SnorkelerGearMesh::GetMaskFrame()); }
		else if (N == TEXT("MaskLens"))    { UseGenerated(Part, SnorkelerGearMesh::GetMaskLens()); }
		else if (N == TEXT("MaskStrap"))   { UseGenerated(Part, SnorkelerGearMesh::GetMaskStrap()); }
		else if (N == TEXT("SnorkelBend")) { UseGenerated(Part, SnorkelerGearMesh::GetSnorkelBend()); }
		else if (N == TEXT("Cap"))         { UseGenerated(Part, SnorkelerGearMesh::GetCap()); }
	}

	// Soft paths with a graceful fallback: Scripts/build_level.py generates these at the SAME 100 cm
	// size as the engine primitives, so nothing in BuildBody's scale maths changes. Missing assets
	// simply leave the engine shapes in place and the Windows build looks exactly as it did.
	UStaticMesh* LowSphere = SphereMeshPath.LoadSynchronous();
	UStaticMesh* LowCylinder = CylinderMeshPath.LoadSynchronous();
	if (!LowSphere && !LowCylinder) { return; }

	UStaticMesh* EngineSphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	UStaticMesh* EngineCylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"), nullptr, LOAD_NoWarn | LOAD_Quiet);

	int32 Swapped = 0;
	auto SwapIn = [&](const TArray<TObjectPtr<UStaticMeshComponent>>& Parts)
	{
		for (UStaticMeshComponent* C : Parts)
		{
			if (!C) { continue; }
			const UStaticMesh* Current = C->GetStaticMesh();
			// The parts are Movable (they are animated every tick), so swapping the mesh at BeginPlay
			// is legal; the material override survives because both meshes have one section.
			if (LowSphere && EngineSphere && Current == EngineSphere)         { C->SetStaticMesh(LowSphere);   ++Swapped; }
			else if (LowCylinder && EngineCylinder && Current == EngineCylinder) { C->SetStaticMesh(LowCylinder); ++Swapped; }
		}
	};
	SwapIn(GearMeshes);
	SwapIn(FinMeshes);
	SwapIn(StickMeshes);

	if (Swapped > 0)
	{
		UE_LOG(LogSnorkeler, Verbose, TEXT("%s: %d body primitives swapped to the low-poly shapes (%s / %s)."),
			*GetName(), Swapped,
			LowSphere ? *LowSphere->GetName() : TEXT("-"),
			LowCylinder ? *LowCylinder->GetName() : TEXT("-"));
	}
}

void ASnorkelerCharacter::ApplyBodyShadowSettings()
{
	// One flag over every built primitive. CastShadow is the master switch: with it off the part
	// never enters a shadow-depth pass at all, which is the half of the pawn draw cost that buys
	// nothing on a pawn the player is not looking at from behind.
	const bool bShadow = bCastBodyShadows;
	auto Apply = [bShadow](const TArray<TObjectPtr<UStaticMeshComponent>>& Parts)
	{
		for (UStaticMeshComponent* C : Parts)
		{
			if (!C) { continue; }
			const FString N = C->GetName();
			const bool bPartShadow = bShadow && !N.Contains(TEXT("CapEar")) && !N.Contains(TEXT("MaskStrap")) && N != TEXT("Mask");
			if (static_cast<bool>(C->CastShadow) != bPartShadow) { C->SetCastShadow(bPartShadow); }
		}
	};
	Apply(GearMeshes);
	Apply(FinMeshes);
	Apply(StickMeshes);
	// The skinned body and the head (the referee's shirt is a section of the body).
	for (UProceduralMeshComponent* SkinPart : { SkinnedBody.Get(), HeadSkin.Get() })
	{
		if (SkinPart && static_cast<bool>(SkinPart->CastShadow) != bShadow) { SkinPart->SetCastShadow(bShadow); }
	}
}

bool ASnorkelerCharacter::IsHiddenByDetailTier(UStaticMeshComponent* Part) const
{
	// Tier 0 is the overwhelmingly common case (the human, and every pawn in the headless sim), so
	// it costs one compare. Past that the lists are 35 and 4 entries long and are only consulted
	// for the two groups whose visibility something else rewrites per tick.
	if (CurrentDetailTier <= 0 || !Part) { return false; }
	if (CurrentDetailTier >= 2 && DetailTier2Parts.Contains(Part)) { return true; }
	return DetailTier1Parts.Contains(Part);
}

void ASnorkelerCharacter::SetDetailTier(int32 NewTier)
{
	NewTier = FMath::Clamp(NewTier, 0, 2);
	if (NewTier == CurrentDetailTier) { return; }
	CurrentDetailTier = NewTier;

	// Re-showing is conditional: other rules already hide some of these parts and the LOD must not
	// override them. The pusher is stowed on the deck (UpdateGear), and a referee's pusher is held
	// down by bHiddenInGame, which SetVisibility cannot undo anyway.
	const bool bInWater = GetSwimState() != ESwimState::None;
	auto Apply = [&](const TArray<TObjectPtr<UStaticMeshComponent>>& Parts, int32 HideFromTier)
	{
		const bool bTierHidden = (CurrentDetailTier >= HideFromTier);
		for (UStaticMeshComponent* C : Parts)
		{
			if (!C) { continue; }
			bool bWant = !bTierHidden;
			if (bWant && StickMeshes.Contains(C)) { bWant = bInWater; }
			if (C->IsVisible() != bWant) { C->SetVisibility(bWant); }
		}
	};
	Apply(DetailTier1Parts, 1);
	Apply(DetailTier2Parts, 2);
	// The skinned body and the head carry their detail in the mesh itself (coarser rings from tier 1,
	// mitten hands, the coarsest head at tier 2): regenerated from the shared cache on a tier change.
	RebuildSkinnedBody();
}

void ASnorkelerCharacter::UpdateDetailLod(float DeltaSeconds)
{
	// Nothing to draw, nothing to do. FApp::CanEverRender() is false under -nullrhi, which is how
	// the headless sim batches run (Content/Python/claude_sim.py): they keep a local player and a
	// camera manager, so the "no viewer" test below would NOT catch them. Leaving every pawn at
	// tier 0 there means the sim sees exactly the rig it has always seen.
	if (IsRunningDedicatedServer() || !FApp::CanEverRender()) { return; }
	if (!bDistanceDetailLod)
	{
		if (CurrentDetailTier != 0) { SetDetailTier(0); }
		return;
	}

	DetailLodTimer -= DeltaSeconds;
	if (DetailLodTimer > 0.f) { return; }
	DetailLodTimer = FMath::Max(DetailLodInterval, 0.05f);

	auto SetCloseUp = [this](bool bWant)
	{
		if (bWant == bCloseUpMesh) { return; }
		bCloseUpMesh = bWant;
		RebuildSkinnedBody();   // a no-op when the tier or the variant already matches
	};

	// snorkeler.PawnDetail pins every pawn to a tier so a `stat rhi` reading can be attributed.
	const int32 Forced = CVarSnorkelerPawnDetail.GetValueOnGameThread();
	if (Forced >= 0) { SetCloseUp(false); SetDetailTier(Forced); return; }

	// The viewer is the first local player's camera manager, which in PIE is the PIE viewport's
	// camera - the right reference for every pawn, AI ones included, since they are all drawn into
	// that one view. No local player yet (a bot spawned at BeginPlay before the controller, or a
	// headless run that still ticks pawns) means no distance to measure: stay at full detail.
	APlayerCameraManager* CamMgr = UGameplayStatics::GetPlayerCameraManager(this, 0);
	if (!CamMgr)
	{
		SetDetailTier(0);
		return;
	}

	// Hysteresis: a pawn hovering on a threshold must come DetailTierHysteresis back inside before
	// the coarser tier is given up, so parts cannot flicker in and out every quarter second.
	const float DetailMult = FMath::Clamp(USnorkelerGraphicsSettings::GetActivePawnDetailMultiplier(), 0.25f, 2.0f);
	const float Hyst = DetailTierHysteresis * FMath::Min(DetailMult, 1.f);
	float T1 = DetailTier1Distance * DetailMult;
	float T2 = FMath::Max(DetailTier2Distance, DetailTier1Distance) * DetailMult;
	if (CurrentDetailTier >= 1) { T1 -= Hyst; }
	if (CurrentDetailTier >= 2) { T2 -= Hyst; }

	const float Distance = static_cast<float>(FVector::Dist(CamMgr->GetCameraLocation(), GetActorLocation()));
	const int32 Tier = (Distance > T2) ? 2 : ((Distance > T1) ? 1 : 0);
	SetDetailTier(Tier);

	// Very near the lens the skin itself gets the denser mesh. In the mask view the camera sits inside
	// this pawn's own head, and what it shows is the arms and hands, so that counts as near too.
	const float CloseUp = CloseUpMeshDistance * DetailMult + (bCloseUpMesh ? (CloseUpMeshHysteresis * FMath::Min(DetailMult, 1.f)) : 0.f);
	SetCloseUp((Tier == 0) && Distance < CloseUp);
}

// ---------------------------------------------------------------------------
// Skinned body (SnorkelerBodyMesh.*)
//
// The bind-pose mesh is generated once per (tier, referee, suit style, build) and shared by every pawn;
// each pawn owns only its skinned positions and normals. A vertex's palette entry is a joint plus how
// much of that joint's rotation it takes, so one pass is: compose the 18 joints' relative transforms
// down the tree into body space, make one matrix per palette entry (~50 to ~200), then one matrix times each
// vertex (~3,600 at tier 0, ~12,100 for the close-up mesh). No bone ever needs a bind-pose inverse
// beyond a translation, because
// every joint of the rig rests at identity rotation.
// ---------------------------------------------------------------------------
namespace
{
	/** Creates one procedural mesh section per material slot from a generated mesh (bind pose). */
	void SnkUploadSections(UProceduralMeshComponent* Target, const FSnkBodyMesh& Source)
	{
		Target->ClearAllMeshSections();
		TArray<FVector> SectionPositions;
		TArray<FVector> SectionNormals;
		TArray<FProcMeshTangent> SectionTangents;
		for (int32 SectionIndex = 0; SectionIndex < Source.Sections.Num(); ++SectionIndex)
		{
			const FSnkMeshSection& Section = Source.Sections[SectionIndex];
			const int32 NumVerts = Section.Positions.Num();
			SectionPositions.Reset(NumVerts);
			SectionNormals.Reset(NumVerts);
			SectionTangents.Reset(NumVerts);
			for (int32 Vert = 0; Vert < NumVerts; ++Vert)
			{
				const FVector Normal(Section.Normals[Vert]);
				SectionPositions.Add(FVector(Section.Positions[Vert]));
				SectionNormals.Add(Normal);
				// The kit material has no normal map, so any tangent perpendicular to the normal does.
				FVector TangentX = FVector::CrossProduct(Normal, FVector::UpVector);
				if (TangentX.SizeSquared() < 1.e-4) { TangentX = FVector::CrossProduct(Normal, FVector::ForwardVector); }
				SectionTangents.Add(FProcMeshTangent(TangentX.GetSafeNormal(), false));
			}
			Target->CreateMeshSection(SectionIndex, SectionPositions, Section.Indices, SectionNormals, Section.Paint, Section.Colors, SectionTangents, false);
		}
	}
}

FLinearColor ASnorkelerCharacter::GetResolvedSuitColor() const
{
	if (bHasReplaySuit) { return ReplaySuitColor; }
	return (Team == EUwhTeam::Black) ? BlackTeamSuitColor : WhiteTeamSuitColor;
}

FLinearColor ASnorkelerCharacter::GetResolvedGloveColor() const
{
	if (bHasReplayGlove) { return ReplayGloveColor; }
	if (bReferee) { return RefereeGloveColor; }
	return (Team == EUwhTeam::Black) ? BlackTeamGloveColor : GloveColor;
}

FLinearColor ASnorkelerCharacter::GetResolvedFinColor() const
{
	if (bHasReplayFin) { return ReplayFinColor; }
	return FLinearColor(0.90f, 0.78f, 0.05f);
}

FLinearColor ASnorkelerCharacter::ResolveSkinColor() const
{
	if (bHasReplaySkin) { return ReplaySkinColor; }
	if (!bVarySkinTone || (!bAiPawn && !bReferee)) { return SkinColor; }
	// Six tones from light to dark (linear albedo). Keyed off the actor name, so a bot keeps its tone
	// through every SetTeam re-tint and a given spawn order always looks the same.
	static const FLinearColor Tones[] =
	{
		FLinearColor(0.70f, 0.46f, 0.34f),
		FLinearColor(0.60f, 0.37f, 0.25f),
		FLinearColor(0.48f, 0.28f, 0.17f),
		FLinearColor(0.34f, 0.19f, 0.11f),
		FLinearColor(0.21f, 0.11f, 0.06f),
		FLinearColor(0.12f, 0.06f, 0.035f),
	};
	const uint32 Pick = FCrc::StrCrc32(*GetName()) % static_cast<uint32>(UE_ARRAY_COUNT(Tones));
	return Tones[Pick];
}

ESnkBuild ASnorkelerCharacter::ResolveBuild() const
{
	if (bHasReplayBuild) { return ReplayBuild; }
	if (!bVaryBuild || (!bAiPawn && !bReferee)) { return ESnkBuild::Athletic; }
	// Half the swimmers are athletic, a quarter lean and a quarter stocky, by a salted name hash like the
	// body type's. Looks only: nothing in the movement or the skills reads it.
	const uint32 Roll = FCrc::StrCrc32(*((Skills.Name.IsEmpty() ? GetName() : Skills.Name) + TEXT("#build"))) % 4u;
	return (Roll < 2u) ? ESnkBuild::Athletic : ((Roll == 2u) ? ESnkBuild::Lean : ESnkBuild::Stocky);
}

int32 ASnorkelerCharacter::ResolveFace() const
{
	if (bHasReplayFace) { return FMath::Clamp(ReplayFace, 0, FSnkHeadOptions::NumFaces - 1); }
	if (!bAiPawn && !bReferee) { return FMath::Clamp(FaceShape, 0, FSnkHeadOptions::NumFaces - 1); }
	const uint32 Hash = FCrc::StrCrc32(*((Skills.Name.IsEmpty() ? GetName() : Skills.Name) + TEXT("#face")));
	return static_cast<int32>(Hash % static_cast<uint32>(FSnkHeadOptions::NumFaces));
}

void ASnorkelerCharacter::ResolveFaceColors(FLinearColor& OutHair, FLinearColor& OutEyes) const
{
	if (bHasReplayHair && bHasReplayEye)
	{
		OutHair = ReplayHairColor;
		OutEyes = ReplayEyeColor;
		return;
	}
	OutHair = bHasReplayHair ? ReplayHairColor : HairColor;
	OutEyes = bHasReplayEye ? ReplayEyeColor : EyeColor;
	if (!bAiPawn && !bReferee) { return; }
	// Dark to light; only fair skin draws from the whole range, dark skin from the first two.
	static const FLinearColor Hairs[] =
	{
		FLinearColor(0.008f, 0.006f, 0.005f),
		FLinearColor(0.030f, 0.018f, 0.011f),
		FLinearColor(0.10f, 0.055f, 0.025f),
		FLinearColor(0.13f, 0.035f, 0.012f),
		FLinearColor(0.26f, 0.16f, 0.07f),
	};
	static const FLinearColor Eyes[] =
	{
		FLinearColor(0.035f, 0.016f, 0.009f),
		FLinearColor(0.10f, 0.045f, 0.018f),
		FLinearColor(0.16f, 0.17f, 0.08f),
		FLinearColor(0.14f, 0.24f, 0.34f),
	};
	const uint32 Hash = FCrc::StrCrc32(*((Skills.Name.IsEmpty() ? GetName() : Skills.Name) + TEXT("#hair")));
	const bool bFair = ResolveSkinColor().R > 0.55f;
	if (!bHasReplayHair) { OutHair = Hairs[Hash % (bFair ? static_cast<uint32>(UE_ARRAY_COUNT(Hairs)) : 2u)]; }
	if (!bHasReplayEye) { OutEyes = Eyes[(Hash >> 8) % (bFair ? static_cast<uint32>(UE_ARRAY_COUNT(Eyes)) : 2u)]; }
}

float ASnorkelerCharacter::ResolveStubble() const
{
	if (BodyType == ESnorkelerBodyType::Female) { return 0.f; }
	if (bHasReplayStubble) { return FMath::Clamp(ReplayStubble, 0.f, 1.f); }
	if (!bAiPawn && !bReferee) { return StubbleAmount; }
	const uint32 Hash = FCrc::StrCrc32(*((Skills.Name.IsEmpty() ? GetName() : Skills.Name) + TEXT("#stubble")));
	return static_cast<float>(Hash % 1000u) / 1000.f;
}

void ASnorkelerCharacter::RebuildSkinnedBody()
{
	if (!SkinnedBody || !HeadSkin || bHasSkeletalBody) { return; }
	// Nothing can draw it: leave both components empty. The headless sim (-nullrhi) never pays for the
	// geometry or the per-tick skinning, and no gameplay code reads either component.
	if (IsRunningDedicatedServer() || !FApp::CanEverRender()) { return; }
	const int32 Tier = FMath::Clamp(CurrentDetailTier, 0, 2);
	const bool bFemale = (BodyType == ESnorkelerBodyType::Female);
	const int32 Build = static_cast<int32>(ResolveBuild());
	const bool bFine = bCloseUpMesh && Tier == 0;
	// The officials at the referees' table (AI spectators) wear no cap or mask.
	const bool bBare = bAiPawn && bSpectator;
	const int32 Face = ResolveFace();
	const int32 Variant = (bFemale ? 1 : 0) | (IsLeftHanded() ? 2 : 0) | (bFine ? 4 : 0) | (Build << 3) | (Face << 5) | (bBare ? 0x80 : 0);
	if (SkinnedBodyMesh.IsValid() && SkinnedBodyTier == Tier && SkinnedBodyVariant == Variant) { return; }

	FSnkBodyBuildOptions Options;
	Options.Tier = Tier;
	Options.bReferee = bReferee;
	Options.bSuitCoversTorso = bSuitCoversTorso;
	Options.bFemale = bFemale;
	Options.bLeftHanded = IsLeftHanded();
	Options.bFine = bFine;
	Options.Build = Build;
	const TSharedPtr<const FSnkBodyMesh> BodyData = FSnorkelerBodyMeshBuilder::GetBody(Options);
	auto HeadAt = [bFemale, bBare, Face](int32 AtTier, bool bAtFine)
	{
		FSnkHeadOptions Head;
		// A bare face is what one looks at, and the officials are pinned to tier 1: show it whole there.
		Head.Tier = (bBare && AtTier == 1) ? 0 : AtTier;
		Head.bFine = bAtFine;
		Head.bFemale = bFemale;
		Head.bBare = bBare;
		Head.Face = Face;
		return FSnorkelerBodyMeshBuilder::GetHead(Head);
	};
	const TSharedPtr<const FSnkBodyMesh> HeadData = HeadAt(Tier, bFine);
	if (!BodyData.IsValid() || !HeadData.IsValid()) { return; }

	if (!SkinnedBodyMesh.IsValid())
	{
		// First build, at BeginPlay: fill the shared cache with this swimmer's other levels of detail now.
		// The close-up mesh takes tens of milliseconds to sculpt, which must not land mid-game.
		FSnkBodyBuildOptions Other = Options;
		for (int32 OtherTier = 0; OtherTier < 3; ++OtherTier)
		{
			Other.Tier = OtherTier;
			Other.bFine = (OtherTier == 0);
			FSnorkelerBodyMeshBuilder::GetBody(Other);
			HeadAt(OtherTier, Other.bFine);
		}
	}
	SkinnedBodyMesh = BodyData;
	SnkUploadSections(SkinnedBody, *BodyData);
	SnkUploadSections(HeadSkin, *HeadData);
	SkinnedBodyTier = Tier;
	SkinnedBodyVariant = Variant;
	// The material can be older than the swimmer's name or body type, which these are picked by.
	FLinearColor Hair, Eyes;
	ResolveFaceColors(Hair, Eyes);
	for (UProceduralMeshComponent* SkinPart : { SkinnedBody.Get(), HeadSkin.Get() })
	{
		if (UMaterialInstanceDynamic* const SkinMid = Cast<UMaterialInstanceDynamic>(SkinPart->GetMaterial(0)))
		{
			SkinMid->SetScalarParameterValue(TEXT("Stubble"), ResolveStubble());
			SkinMid->SetVectorParameterValue(TEXT("HairColor"), Hair);
			SkinMid->SetVectorParameterValue(TEXT("EyeColor"), Eyes);
		}
	}
	bSkinPoseDirty = true;
	UE_LOG(LogSnorkeler, Verbose, TEXT("%s: skinned body tier %d%s - body %d tris / %d verts / %d sections, head %d tris."),
		*GetName(), Tier, bFine ? TEXT(" close-up") : TEXT(""), BodyData->NumTriangles(), BodyData->NumVertices(), BodyData->NumDrawnSections(), HeadData->NumTriangles());
}

void ASnorkelerCharacter::SetFinVisualParent(bool bUseVisualRoot)
{
	if (bFinsOnVisualRoot == bUseVisualRoot || !FinVisualRootL || !FinVisualRootR || !FootGearL || !FootGearR)
	{
		return;
	}
	const FAttachmentTransformRules Rules = FAttachmentTransformRules::KeepRelativeTransform;
	for (UStaticMeshComponent* Part : FinMeshes)
	{
		if (!Part) { continue; }
		// Leave distal two-part blades attached to their proximal blade hinge.
		if ((Part == CachedFinBladeBL && CachedFinBladeAL && Part->GetAttachParent() == CachedFinBladeAL) ||
		    (Part == CachedFinBladeBR && CachedFinBladeAR && Part->GetAttachParent() == CachedFinBladeAR))
		{
			continue;
		}
		const FString N = Part->GetName();
		if (N.EndsWith(TEXT("L")))
		{
			Part->AttachToComponent(bUseVisualRoot ? FinVisualRootL.Get() : FootGearL.Get(), Rules);
		}
		else if (N.EndsWith(TEXT("R")))
		{
			Part->AttachToComponent(bUseVisualRoot ? FinVisualRootR.Get() : FootGearR.Get(), Rules);
		}
	}
	bFinsOnVisualRoot = bUseVisualRoot;
}

void ASnorkelerCharacter::SetHeadVisualParent(bool bUseVisualRoot)
{
	if (bHeadOnVisualRoot == bUseVisualRoot || !HeadVisualRoot || !HeadGear)
	{
		return;
	}
	const FAttachmentTransformRules Rules = FAttachmentTransformRules::KeepRelativeTransform;
	USceneComponent* Target = bUseVisualRoot ? HeadVisualRoot.Get() : HeadGear.Get();
	if (HeadSkin)
	{
		HeadSkin->AttachToComponent(Target, Rules);
	}
	for (UStaticMeshComponent* Part : GearMeshes)
	{
		if (!Part) { continue; }
		// SnorkelTop is a gameplay anchor read by UBreathComponent; never move it off HeadGear.
		// Hide only its tiny tip sphere while HeadVisualRoot is offset so it never floats off SnorkelTube.
		if (Part->GetFName() == FName(TEXT("SnorkelTop")))
		{
			Part->SetVisibility(!bUseVisualRoot && !IsHiddenByDetailTier(Part));
			continue;
		}
		USceneComponent* Parent = Part->GetAttachParent();
		if (Parent == HeadGear || Parent == HeadVisualRoot)
		{
			Part->AttachToComponent(Target, Rules);
		}
	}
	bHeadOnVisualRoot = bUseVisualRoot;
	if (!bUseVisualRoot) { HeadVisualZeroHoldSec = 0.f; }
}

void ASnorkelerCharacter::SetStickVisualParent(bool bUseVisualRoot)
{
	if (bStickOnVisualRoot == bUseVisualRoot || !StickVisualRoot || !StickRoot)
	{
		return;
	}
	const FAttachmentTransformRules Rules = FAttachmentTransformRules::KeepRelativeTransform;
	USceneComponent* Target = bUseVisualRoot ? StickVisualRoot.Get() : StickRoot.Get();
	for (UStaticMeshComponent* Part : StickMeshes)
	{
		if (!Part) { continue; }
		// StickBladeTip stays untouched on StickRoot; only visual StickMeshes move onto StickVisualRoot.
		Part->AttachToComponent(Target, Rules);
	}
	bStickOnVisualRoot = bUseVisualRoot;
}

void ASnorkelerCharacter::UpdateSkinnedBody(float DeltaSeconds, bool bUploadMesh)
{
	if (!SkinnedBody || !SkinnedBodyMesh.IsValid() || bHasSkeletalBody) { return; }

	// Rate: every tick up close; at most 30 Hz from tier 1 and 15 Hz from tier 2, where a limb is a few
	// pixels; 4 Hz while nothing has drawn the body for a quarter of a second (off screen or behind
	// the camera), which keeps its bounds near enough to the pose for it to be found again.
	const int32 SampleMode = CVarSnorkelerSampleVisualTurn.GetValueOnGameThread();
	const bool bSampleVisualTurn = SampleMode != 0;
	SkinUpdateAge += DeltaSeconds;
	if (!bSkinPoseDirty && SampleMode < 2)
	{
		const float DetailMult = FMath::Clamp(USnorkelerGraphicsSettings::GetActivePawnDetailMultiplier(), 0.25f, 2.0f);
		const float Interval = (CurrentDetailTier >= 2) ? (1.f / (15.f * DetailMult)) : ((CurrentDetailTier == 1) ? (1.f / (30.f * DetailMult)) : 0.f);
		if (SkinUpdateAge < Interval) { return; }
		if (SkinUpdateAge < 0.25f && !SkinnedBody->WasRecentlyRendered(0.25f)) { return; }
	}
	const float UnclampedSkinDt = SkinUpdateAge;
	const float RawSkinDt = FMath::Clamp(SkinUpdateAge, 0.f, 0.15f);
	const float PoseDt = FMath::Clamp(SkinUpdateAge, 0.f, 1.f / 20.f);
	SkinUpdateAge = 0.f;
	bSkinPoseDirty = false;

	const USceneComponent* SnorkelAnchor = nullptr;
	FVector AnchorsBefore[4];
	auto ReadTurnAnchors = [&](FVector (&Out)[4])
	{
		Out[0] = StickBladeTip ? StickBladeTip->GetComponentLocation() : FVector::ZeroVector;
		Out[1] = SnorkelAnchor ? SnorkelAnchor->GetComponentLocation() : FVector::ZeroVector;
		Out[2] = HeadGear ? HeadGear->GetComponentTransform().TransformPosition(FpvEyeOffset) : FVector::ZeroVector;
		Out[3] = FirstPersonCamera ? FirstPersonCamera->GetComponentLocation() : FVector::ZeroVector;
	};
	if (bSampleVisualTurn)
	{
		LastTurnFinSweepMicroseconds = 0.f;
		for (const UStaticMeshComponent* Gear : GearMeshes)
		{
			if (Gear && Gear->GetFName() == FName(TEXT("SnorkelTop"))) { SnorkelAnchor = Gear; break; }
		}
		ReadTurnAnchors(AnchorsBefore);
	}

	// ESnkBodyBone order.
	const USceneComponent* const Joints[] =
	{
		BodyRoot, JointPelvis, JointSpine, JointChest, JointNeck, HeadGear,
		JointHipL, JointKneeL, FootGearL,
		JointHipR, JointKneeR, FootGearR,
		JointShoulderL, JointElbowL, JointHandL,
		JointShoulderR, JointElbowR, JointHandR,
	};
	constexpr int32 NumBones = static_cast<int32>(ESnkBodyBone::Count);
	static_assert(static_cast<int32>(UE_ARRAY_COUNT(Joints)) == static_cast<int32>(ESnkBodyBone::Count), "Joints must list every ESnkBodyBone");

	// This frame's joints in body space (BodyRoot's frame, which is SkinnedBody's parent).
	FTransform BoneLocal[NumBones];
	FTransform BoneBody[NumBones];
	FTransform PreBottomBoneBody[NumBones];
	bool bHasPreBottomPose = false;
	for (int32 Bone = 1; Bone < NumBones; ++Bone)
	{
		BoneLocal[Bone] = Joints[Bone] ? Joints[Bone]->GetRelativeTransform()
			: FTransform(FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(Bone)));
	}
	// Compute unrolled body-space joint transforms first so limbs and head can stay locked to their
	// real USceneComponent joints (where pusher, fins and head mesh live) when torso roll is applied.
	FTransform UnrolledBody[NumBones];
	for (int32 Bone = 1; Bone < NumBones; ++Bone)
	{
		UnrolledBody[Bone] = BoneLocal[Bone] * UnrolledBody[FSnorkelerBodyMeshBuilder::GetParent(Bone)];
	}
	const ESwimState State = GetSwimState();
	const bool bSwimPose = State != ESwimState::None && SwimBlend > 0.01f && (!bFirstPerson || bAiPawn || bReferee);
	const bool bApplyTurnRoll = bSwimPose && bEnableVisualBodyRoll;
	const bool bHoldSignalPose = bReferee && (IsSignalling() || SignalBlend > 0.01f);
	const FTransform BodyWorld = BodyRoot->GetComponentTransform();
	const float SignalFlatness = bHoldSignalPose ? static_cast<float>(FMath::SmoothStep(15.0, 65.0,
		FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(BodyWorld.GetUnitAxis(EAxis::Z).Z, -1.0, 1.0))))) : 1.f;
	const bool bLeftStick = IsLeftHanded();
	const ESnkBodyBone FreeHandB = bLeftStick ? ESnkBodyBone::HandR : ESnkBodyBone::HandL;
	const ESnkBodyBone StickHandB = bLeftStick ? ESnkBodyBone::HandL : ESnkBodyBone::HandR;
	if (!bSwimPose)
	{
		CurrentEffectiveRoll = 0.f;
		CurrentEffectiveHipRoll = 0.f;
		CurrentEffectiveCurl = 0.f;
		LastTurnShoulderShiftCm = 0.f;
		LastTurnGirdleShiftCm = 0.f;
		LastUnsupportedTurnRoll = 0.f;
		bLastTurnRollCutByReach = false;
		bLastTurnRollCutByHeadKit = false;
		bLastTurnRollCutByFloor = false;
		TurnGirdleOffset = FVector::ZeroVector;
		SetFinVisualParent(false);
		SetHeadVisualParent(false);
		PackSepState.Reset();
		BottomPostureState.Reset();
		DiveSurfaceState.Reset();
		for (int32 Bone = 1; Bone < NumBones; ++Bone)
		{
			BoneBody[Bone] = UnrolledBody[Bone];
		}
	}
	else
	{
		FTransform BaseLocal[NumBones];
		for (int32 Bone = 1; Bone < NumBones; ++Bone) { BaseLocal[Bone] = BoneLocal[Bone]; }

		const ESnkBodyBone StickShoulderB = bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR;
		const ESnkBodyBone StickElbowB    = bLeftStick ? ESnkBodyBone::ElbowL    : ESnkBodyBone::ElbowR;
		const ESnkBodyBone FreeShoulderB  = bLeftStick ? ESnkBodyBone::ShoulderR : ESnkBodyBone::ShoulderL;
		const ESnkBodyBone FreeElbowB     = bLeftStick ? ESnkBodyBone::ElbowR    : ESnkBodyBone::ElbowL;
		const double MaxShoulderShift = FMath::Max(0.f, TurnMaxShoulderShift);
		const double MaxGirdleShift = FMath::Max(0.f, TurnMaxGirdleShift);
		const double CosMinBend = FMath::Cos(FMath::DegreesToRadians(2.0));
		const float LegTuck = bApplyTurnRoll && !bHoldSignalPose ? FMath::Clamp(CurrentLegTuck, 0.f, 1.f) : 0.f;
		const bool bReleasing = TurnReleaseWeight > 0.f;
		const float SignedTrail = bApplyTurnRoll
			? FMath::Clamp(bReleasing ? ReleaseTrail * TurnReleaseWeight : CurrentLegTurnDrive, -1.f, 1.f) : 0.f;
		const float SwayWeight = KickWeight * FMath::SmoothStep(15.f, 65.f, FMath::Abs(CurrentTilt)) * SignalFlatness;
		const float FreeSweep = bApplyTurnRoll && !bHoldSignalPose
			? CurrentFreeArmSweep * (1.f - GlovePlantWeight) : 0.f;
		const bool bPuckCurlOn = CVarSnorkelerPuckCurl.GetValueOnGameThread() != 0;
		const float CarryBlend = (bApplyTurnRoll && !bHoldSignalPose && !bReferee && bPuckCurlOn)
			? FMath::Clamp(CurrentCarryBlend, 0.f, 1.f) : 0.f;
		const float CarryLegWeight = CarryBlend * FMath::SmoothStep(0.10f, 0.55f, FMath::Abs(SignedTrail))
			* FMath::SmoothStep(15.f, 65.f, FMath::Abs(CurrentTilt));
		auto MeasureStickWristDeg = [&](const FTransform* Pose) -> float
		{
			const int32 ElIdx = static_cast<int32>(StickElbowB);
			const int32 HaIdx = static_cast<int32>(StickHandB);
			const FVector Lower = (Pose[HaIdx].GetLocation() - Pose[ElIdx].GetLocation()).GetSafeNormal();
			const FVector HandAxis = Pose[HaIdx].GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
			if (Lower.IsNearlyZero() || HandAxis.IsNearlyZero()) { return 0.f; }
			return static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Lower, HandAxis), -1.0, 1.0))));
		};
		const float BaseStickWristDeg = MeasureStickWristDeg(UnrolledBody);
		const int32 HeadIdx = static_cast<int32>(ESnkBodyBone::Head);
		const FTransform& HeadAnchor = UnrolledBody[HeadIdx];
		auto HeadKitOffset = [&](int32 Idx, const FVector& Location)
		{
			const FVector Center = HeadAnchor.InverseTransformPosition(Location);
			const FVector Base = HeadAnchor.InverseTransformPosition(UnrolledBody[Idx].GetLocation());
			const FVector Mask(9.4, 0.0, 0.7);
			const FVector Snorkel(4.0, -11.5, FMath::Clamp(Center.Z, -1.0, 28.0));
			const FVector BaseSnorkel(4.0, -11.5, FMath::Clamp(Base.Z, -1.0, 28.0));
			const double MaskDepth = FMath::Min(14.0, FVector::Distance(Base, Mask)) - FVector::Distance(Center, Mask);
			const double SnorkelDepth = FMath::Min(9.0, FVector::Distance(Base, BaseSnorkel)) - FVector::Distance(Center, Snorkel);
			const FVector Away = MaskDepth >= SnorkelDepth ? Center - Mask : Center - Snorkel;
			return HeadAnchor.TransformVectorNoScale(Away.GetSafeNormal()
				* FMath::Max(0.0, FMath::Max(MaskDepth, SnorkelDepth)));
		};

		auto MaxReachFor = [&](ESnkBodyBone RootB, ESnkBodyBone MidB, ESnkBodyBone EndB, double& OutL1, double& OutL2) -> double
		{
			OutL1 = (UnrolledBody[static_cast<int32>(MidB)].GetLocation() - UnrolledBody[static_cast<int32>(RootB)].GetLocation()).Size();
			OutL2 = (UnrolledBody[static_cast<int32>(EndB)].GetLocation() - UnrolledBody[static_cast<int32>(MidB)].GetLocation()).Size();
			return FMath::Sqrt(FMath::Max(0.0, OutL1 * OutL1 + OutL2 * OutL2 + 2.0 * OutL1 * OutL2 * CosMinBend));
		};

		// Real flexed fin blade tip in ankle-local space (matches SnorkelerGearMesh::SnkBladeX/Z + live blade flex).
		auto ComputeRealFinTipAnkleLocal = [&](bool bLeft) -> FVector
		{
			const UStaticMeshComponent* Prox = bLeft ? CachedFinBladeAL.Get() : CachedFinBladeAR.Get();
			const UStaticMeshComponent* Dist = bLeft ? CachedFinBladeBL.Get() : CachedFinBladeBR.Get();
			if (Prox && Dist && Dist->GetAttachParent() == Prox)
			{
				const FVector DistTipLocal(32.0, 0.0, -9.951);
				const FTransform DistToAnkle = Dist->GetRelativeTransform() * Prox->GetRelativeTransform();
				return DistToAnkle.TransformPosition(DistTipLocal);
			}
			return FVector(76.0, 0.0, -21.524);
		};
		const FVector RealFinTipL = ComputeRealFinTipAnkleLocal(true);
		const FVector RealFinTipR = ComputeRealFinTipAnkleLocal(false);

		auto ComposeLeg = [&](bool bLeftLeg, float FloorLift01, float SurfaceDrop01, float ExtraSepDeg, FTransform OutLocal[NumBones], FTransform OutBody[NumBones])
		{
			const int32 PelvisIdx = static_cast<int32>(ESnkBodyBone::Pelvis);
			const int32 HipIdx   = static_cast<int32>(bLeftLeg ? ESnkBodyBone::HipL   : ESnkBodyBone::HipR);
			const int32 KneeIdx  = static_cast<int32>(bLeftLeg ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
			const int32 AnkleIdx = static_cast<int32>(bLeftLeg ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);

			// Continuous outside-leg weight: 1 on outside leg, 0 on inside leg, 0.5 at zero crossing.
			const float LegSide = bLeftLeg ? -1.f : 1.f;
			const float OutsideWeight = FMath::Clamp(0.5f - 0.5f * SignedTrail * LegSide, 0.f, 1.f);
			// Share surface clearance between un-tucking the knee (80%) and a moderate hip drop (+16 deg)
			// so the thigh never points straight down while the upper fin tip stays under the water.
			const float EffTuck = FMath::Clamp(LegTuck * (1.f - 0.80f * SurfaceDrop01), 0.f, 1.f);

			// Natural hip lift (<= 28 deg) + mild knee-tuck assist for floor/kerb clearance; moderate drop for surface ceiling.
			const float HipPitchOffset = -28.f * FloorLift01 + 16.f * SurfaceDrop01;
			const float TrailDeg = FMath::Lerp(11.f, 25.f, OutsideWeight) * SignedTrail;
			// Outward abduction during turns keeps both foot pockets and 19.4 cm fin blades apart; zero at tuck 0.
			const float TuckHipPitch   = FMath::Lerp(4.f, 9.f, OutsideWeight) + HipPitchOffset;
			const float TuckHipRoll    = TrailDeg - LegSide * 5.5f;
			const float TuckKneePitch  = FMath::Lerp(-68.f, -76.f, OutsideWeight) + 18.f * FloorLift01;
			const float TuckAnklePitch = -66.f;
			const FQuat ThighTwist(FVector::UpVector, FMath::DegreesToRadians(12.f * SignedTrail));

			const FQuat BaseHipQ   = BaseLocal[HipIdx].GetRotation();
			const FQuat BaseKneeQ  = BaseLocal[KneeIdx].GetRotation();
			const FQuat BaseAnkleQ = BaseLocal[AnkleIdx].GetRotation();

			const FQuat TuckHipQ   = FRotator(TuckHipPitch, 0.f, TuckHipRoll).Quaternion() * ThighTwist;
			const FQuat TuckKneeQ  = ThighTwist.Inverse() * FRotator(TuckKneePitch, 0.f, 0.f).Quaternion();
			const FQuat TuckAnkleQ = FRotator(TuckAnklePitch, 0.f, 0.f).Quaternion();

			FQuat HipQ = FQuat::Slerp(BaseHipQ, TuckHipQ, EffTuck);
			if (CarryLegWeight > 0.001f && EffTuck < 0.99f)
			{
				// Bend thighs forward toward the chest side plus inward along the horizontal C-arc
				// so chest -> hips -> ankles form a continuous C (25..45 deg feet inside) while
				// keeping the live alternating flutter kick and keeping both fins separated.
				const float CurlW = CarryLegWeight * (1.f - EffTuck);
				const float BankF = FMath::SmoothStep(15.f, 60.f, FMath::Abs(CurrentEffectiveHipRoll));
				const float CarryHipFlexDeg = FMath::Lerp(14.f, 24.f, BankF) * CurlW;
				const FVector UnbankedDown = OutBody[PelvisIdx].GetRotation().Inverse().RotateVector(FVector::ForwardVector).GetSafeNormal();
				const float CarryArcDeg = FMath::Lerp(20.f, 28.f, OutsideWeight) * SignedTrail * CurlW;
				const float CarryAbdDeg = -LegSide * 5.0f * CurlW;
				const FQuat FlexQ = FRotator(CarryHipFlexDeg, 0.f, 0.f).Quaternion();
				const FQuat CarryArcQ(UnbankedDown, FMath::DegreesToRadians(CarryArcDeg));
				const FQuat AbdQ(FVector::ForwardVector, FMath::DegreesToRadians(CarryAbdDeg));
				HipQ = (CarryArcQ * FlexQ * AbdQ * HipQ).GetNormalized();
			}
			if (FMath::Abs(HipPitchOffset) > 0.01f && EffTuck < 0.99f)
			{
				HipQ = FRotator(HipPitchOffset * (1.f - EffTuck), 0.f, 0.f).Quaternion() * HipQ;
			}
			if (ExtraSepDeg > 0.001f)
			{
				HipQ = FRotator(0.f, 0.f, -LegSide * ExtraSepDeg).Quaternion() * HipQ;
			}
			FQuat KneeQ = FQuat::Slerp(BaseKneeQ, TuckKneeQ, EffTuck);
			if (SurfaceDrop01 > 0.001f)
			{
				// Gently relax any upward kick bend at the knee toward straight as part of the shared surface clearance.
				KneeQ = FQuat::Slerp(KneeQ, FQuat::Identity, FMath::Clamp(0.45f * SurfaceDrop01, 0.f, 0.45f));
			}
			OutLocal[HipIdx].SetRotation(HipQ);
			OutLocal[KneeIdx].SetRotation(KneeQ);
			OutLocal[AnkleIdx].SetRotation(FQuat::Slerp(BaseAnkleQ, TuckAnkleQ, EffTuck));

			OutBody[HipIdx]   = OutLocal[HipIdx]   * OutBody[PelvisIdx];
			OutBody[KneeIdx]  = OutLocal[KneeIdx]  * OutBody[HipIdx];
			OutBody[AnkleIdx] = OutLocal[AnkleIdx] * OutBody[KneeIdx];
		};

		FVector GirdleOffset = FVector::ZeroVector;
		const FVector GirdleReturn = TurnGirdleOffset * FMath::Exp(-9.f * PoseDt);
		auto ComposeAtRoll = [&](float RollDeg, float HipRollDeg, float CurlDeg, float ArmWeight, bool bSupportReach,
			FTransform OutLocal[NumBones], FTransform OutBody[NumBones], bool& bOutReachOk, float& OutShiftCm)
		{
			OutBody[0] = FTransform::Identity;
			for (int32 Bone = 1; Bone < NumBones; ++Bone) { OutLocal[Bone] = BaseLocal[Bone]; }

			const float PelvisSpinZ = (HipRollDeg + 4.5f * FMath::Sin(KickPhase) * SwayWeight) * SwimBlend;
			const float TorsoDelta  = RollDeg - HipRollDeg;
			const float SpineSpinZ  = TorsoDelta * 0.50f * SwimBlend;
			const float ChestSpinZ  = (TorsoDelta * 0.50f - 3.5f * FMath::Sin(KickPhase - 0.4f) * SwayWeight) * SwimBlend;
			const double InsideRibY = (FMath::Abs(CurlDeg) > 0.1f) ? (FMath::Sign(CurlDeg) * 15.0 * static_cast<double>(CarryBlend)) : 0.0;
			auto BendTorso = [CurlDeg, InsideRibY, this](FTransform& T, float DegZ, float CurlShare, double PivotZ)
			{
				const FQuat Curl(FVector::ForwardVector, FMath::DegreesToRadians(-CurlDeg * CurlShare * SwimBlend));
				const FVector Pivot(0.0, InsideRibY, PivotZ);
				T.AddToTranslation(T.GetRotation().RotateVector(Pivot - Curl.RotateVector(Pivot)));
				T.SetRotation(T.GetRotation() * Curl * FRotator(0.f, DegZ, 0.f).Quaternion());
			};
			const double PelvisCurlPivotZ = 52.0 * static_cast<double>(CarryBlend);
			const double SpineCurlPivotZ  = FMath::Lerp(18.0, 34.0, static_cast<double>(CarryBlend));
			BendTorso(OutLocal[static_cast<int32>(ESnkBodyBone::Pelvis)], PelvisSpinZ, 0.20f, PelvisCurlPivotZ);
			BendTorso(OutLocal[static_cast<int32>(ESnkBodyBone::Spine)], SpineSpinZ, FMath::Lerp(0.50f, 0.52f, CarryBlend), SpineCurlPivotZ);
			BendTorso(OutLocal[static_cast<int32>(ESnkBodyBone::Chest)], ChestSpinZ, FMath::Lerp(0.30f, 0.28f, CarryBlend), 0.0);

			for (int32 Bone = 1; Bone < NumBones; ++Bone)
			{
				OutBody[Bone] = OutLocal[Bone] * OutBody[FSnorkelerBodyMeshBuilder::GetParent(Bone)];
			}

			GirdleOffset = FVector::ZeroVector;
			const int32 SR = static_cast<int32>(StickShoulderB);
			const int32 FR = static_cast<int32>(FreeShoulderB);
			double L1 = 0.0, L2 = 0.0;
			const double MaxReach = MaxReachFor(StickShoulderB, StickElbowB, StickHandB, L1, L2);
			const FVector W = UnrolledBody[static_cast<int32>(StickHandB)].GetLocation();
			const FVector S = OutBody[SR].GetLocation();
			auto ShoulderShift = [&](const FVector& Center)
			{
				return (W - Center).GetClampedToMaxSize(FMath::Clamp(FVector::Distance(W, Center) - MaxReach, 0.0, MaxShoulderShift));
			};
			if (bSupportReach && !bReferee)
			{
				GirdleOffset = GirdleReturn;
				for (int32 Iter = 0; Iter < 4; ++Iter)
				{
					const FVector StickCenter = S + GirdleOffset;
					const FVector ToHand = W - StickCenter;
					GirdleOffset += ToHand.GetSafeNormal() * FMath::Max(0.0, ToHand.Size() - MaxReach - MaxShoulderShift);
					const FVector Supported = S + GirdleOffset;
					GirdleOffset += HeadKitOffset(SR, Supported + ShoulderShift(Supported));
					GirdleOffset += HeadKitOffset(FR, OutBody[FR].GetLocation() + GirdleOffset);
					GirdleOffset = GirdleOffset.GetClampedToMaxSize(MaxGirdleShift);
				}
				const int32 SpineIdx = static_cast<int32>(ESnkBodyBone::Spine);
				const int32 ChestIdx = static_cast<int32>(ESnkBodyBone::Chest);
				OutBody[SpineIdx].AddToTranslation(GirdleOffset * 0.4);
				OutBody[ChestIdx].AddToTranslation(GirdleOffset);
				OutBody[SR].AddToTranslation(GirdleOffset);
				OutBody[FR].AddToTranslation(GirdleOffset);
				OutBody[static_cast<int32>(ESnkBodyBone::Neck)].AddToTranslation(GirdleOffset);
				OutLocal[SpineIdx] = OutBody[SpineIdx] * OutBody[FSnorkelerBodyMeshBuilder::GetParent(SpineIdx)].Inverse();
				OutLocal[ChestIdx] = OutBody[ChestIdx] * OutBody[SpineIdx].Inverse();
			}

			// Spread roll undo across skin Neck and Head, ending exact on HeadGear (or looking along the
			// curve on HeadVisualRoot during a carrying curl, leaving HeadGear/FPV/SnorkelTop untouched).
			{
				const int32 NeckIdx = static_cast<int32>(ESnkBodyBone::Neck);
				const int32 ChestIdx = FSnorkelerBodyMeshBuilder::GetParent(NeckIdx);
				FQuat NeckQ = FQuat::Slerp(OutBody[NeckIdx].GetRotation(), UnrolledBody[NeckIdx].GetRotation(), 0.5f);
				FQuat HeadQ = UnrolledBody[HeadIdx].GetRotation();
				if (CarryBlend > 0.001f && FMath::Abs(CurlDeg) > 0.5f)
				{
					const float LookDeg = FMath::Clamp(CurlDeg * 0.60f, -22.f, 22.f) * CarryBlend * SwimBlend;
					const FQuat NeckLook(FVector::ForwardVector, FMath::DegreesToRadians(-LookDeg * 0.35f));
					const FQuat HeadLook(FVector::ForwardVector, FMath::DegreesToRadians(-LookDeg * 0.65f));
					NeckQ = (NeckLook * NeckQ).GetNormalized();
					HeadQ = (HeadLook * NeckLook * HeadQ).GetNormalized();
				}
				OutBody[NeckIdx] = FTransform(NeckQ, FMath::Lerp(OutBody[NeckIdx].GetLocation(), UnrolledBody[NeckIdx].GetLocation(), 0.60));
				OutBody[HeadIdx] = FTransform(HeadQ, UnrolledBody[HeadIdx].GetLocation());
				OutLocal[NeckIdx] = OutBody[NeckIdx] * OutBody[ChestIdx].Inverse();
				OutLocal[HeadIdx] = OutBody[HeadIdx] * OutBody[NeckIdx].Inverse();
			}

			// Local shrug stays capped independently of the temporary upper-torso support.
			bOutReachOk = true;
			OutShiftCm = 0.f;
			if (!bReferee)
			{
				const FVector Center = OutBody[SR].GetLocation();
				const FVector Shift = ShoulderShift(Center);
				bOutReachOk = FVector::Distance(W, Center + Shift) <= MaxReach + 1.e-5;
				OutShiftCm = static_cast<float>(Shift.Size());
				OutBody[SR].AddToTranslation(Shift);
			}

			// 2-bone analytic IK for arms keeping exact bone lengths and natural bend side from each unrolled hinge axis.
			auto PinArmEnd = [&](ESnkBodyBone RootB, ESnkBodyBone MidB, ESnkBodyBone EndB)
			{
				const int32 R = static_cast<int32>(RootB);
				const int32 M = static_cast<int32>(MidB);
				const int32 E = static_cast<int32>(EndB);
				const int32 P = FSnorkelerBodyMeshBuilder::GetParent(R);
				const FVector S = OutBody[R].GetLocation();
				const FVector W = UnrolledBody[E].GetLocation();
				const FVector S0 = UnrolledBody[R].GetLocation();
				const FVector M0 = UnrolledBody[M].GetLocation();
				const FVector D0Upper = M0 - S0;
				const FVector D0Lower = W - M0;
				const double L1 = D0Upper.Size();
				const double L2 = D0Lower.Size();
				if (L1 < 1.0 || L2 < 1.0) { return; }

				const double MaxDist = FMath::Sqrt(FMath::Max(0.0, L1 * L1 + L2 * L2 + 2.0 * L1 * L2 * CosMinBend));
				const FVector SW = W - S;
				const double Dist = FMath::Clamp(SW.Size(), FMath::Abs(L1 - L2) + 0.5, MaxDist);
				const FVector Dir = SW.GetSafeNormal();
				const double Along = (L1 * L1 + Dist * Dist - L2 * L2) / (2.0 * Dist);
				const double Perp = FMath::Sqrt(FMath::Max(0.0, L1 * L1 - Along * Along));

				const FVector HingeAxis = UnrolledBody[M].GetUnitAxis(EAxis::Y);
				FVector Pole = FVector::CrossProduct(HingeAxis, Dir);
				if (!Pole.Normalize())
				{
					Pole = (M0 - S) - Dir * FVector::DotProduct(M0 - S, Dir);
					if (!Pole.Normalize())
					{
						Pole = FVector::CrossProduct(Dir, FVector::RightVector).GetSafeNormal();
						if (Pole.IsNearlyZero()) { Pole = FVector::UpVector; }
					}
				}
				const FVector MNew = S + Dir * Along + Pole * Perp;

				const FVector UpperDir = (MNew - S).GetSafeNormal();
				const FVector LowerDir = (W - MNew).GetSafeNormal();
				FQuat QRoot = FQuat::FindBetweenNormals(D0Upper.GetSafeNormal(), UpperDir) * UnrolledBody[R].GetRotation();
				FQuat QMid = FQuat::FindBetweenNormals(D0Lower.GetSafeNormal(), LowerDir) * UnrolledBody[M].GetRotation();
				const FQuat ChestDelta = OutBody[P].GetRotation() * UnrolledBody[P].GetRotation().Inverse();
				FQuat Swing, UpperTwist, LowerTwist;
				ChestDelta.ToSwingTwist(UpperDir, Swing, UpperTwist);
				ChestDelta.ToSwingTwist(LowerDir, Swing, LowerTwist);
				QRoot = FQuat::Slerp(FQuat::Identity, UpperTwist, 0.68) * QRoot;
				QMid = FQuat::Slerp(FQuat::Identity, LowerTwist, 0.30) * QMid;

				OutBody[R] = FTransform(QRoot, S);
				OutBody[M] = FTransform(QMid, MNew);
				OutBody[E] = UnrolledBody[E];

				OutLocal[R] = OutBody[R] * OutBody[P].Inverse();
				OutLocal[M] = OutBody[M] * OutBody[R].Inverse();
				OutLocal[E] = OutBody[E] * OutBody[M].Inverse();
			};

			if (!bReferee || bHoldSignalPose)
			{
				PinArmEnd(StickShoulderB, StickElbowB, StickHandB);
				if (CarryBlend > 0.01f && !bReferee && bOutReachOk)
				{
					const float WristDeg = MeasureStickWristDeg(OutBody);
					const float WristCap = FMath::Max(44.5f, BaseStickWristDeg + 0.5f);
					if (WristDeg > WristCap) { bOutReachOk = false; }
				}
			}
			const int32 R = static_cast<int32>(FreeShoulderB);
			const int32 M = static_cast<int32>(FreeElbowB);
			const int32 E = static_cast<int32>(FreeHandB);
			const int32 Chest = FSnorkelerBodyMeshBuilder::GetParent(R);
			// Trail the relaxed hand toward the hip, less outboard on the lower side of the bank;
			// during a carrying curl, keep the free arm close to the torso with soft elbow, forearm
			// along the chest or slightly forward, and hand straight in line with the forearm.
			const float Side = bLeftStick ? 1.f : -1.f;
			const float RaisedSide = FMath::SmoothStep(-20.f, 25.f, RollDeg * Side);
			const FVector FreeTurnDir = FVector(-0.48, Side * FMath::Lerp(0.23f, 0.48f, RaisedSide), -0.84).GetSafeNormal();
			const float HighSide = FMath::SmoothStep(-15.f, 25.f, -RollDeg * Side);
			const FVector CarryBalDir = FMath::Lerp(
				FVector(0.20, Side * 0.14, -0.95),
				FVector(0.28, Side * 0.18, -0.92),
				HighSide).GetSafeNormal();
			const FVector Direction = FMath::Lerp(FreeTurnDir, CarryBalDir, CarryBlend).GetSafeNormal();
			const FQuat SweepQ = FQuat::FindBetweenNormals(-FVector::UpVector, Direction);
			const float FreeElbowBend = FMath::Lerp(32.f, FMath::Lerp(48.f, 54.f, HighSide), CarryBlend);
			const FQuat FreeWristTarget = FQuat::Slerp(FRotator(4.f, 0.f, 8.f * Side).Quaternion(), FQuat::Identity, CarryBlend);
			OutLocal[R].SetRotation(FQuat::Slerp(BaseLocal[R].GetRotation(), SweepQ, ArmWeight));
			OutLocal[M].SetRotation(FQuat::Slerp(BaseLocal[M].GetRotation(), FRotator(FreeElbowBend, 0.f, 0.f).Quaternion(), ArmWeight));
			OutLocal[E].SetRotation(FQuat::Slerp(BaseLocal[E].GetRotation(), FreeWristTarget, ArmWeight));
			const float Plant = bHoldSignalPose ? 1.f : GlovePlantWeight;
			if (Plant > 0.f)
			{
				const FTransform SweepShoulder = OutLocal[R], SweepElbow = OutLocal[M], SweepHand = OutLocal[E];
				PinArmEnd(FreeShoulderB, FreeElbowB, FreeHandB);
				const FTransform PinnedShoulder = OutLocal[R], PinnedElbow = OutLocal[M], PinnedHand = OutLocal[E];
				OutLocal[R].Blend(SweepShoulder, PinnedShoulder, Plant);
				OutLocal[M].Blend(SweepElbow, PinnedElbow, Plant);
				OutLocal[E].Blend(SweepHand, PinnedHand, Plant);
			}
			OutBody[R] = OutLocal[R] * OutBody[Chest];
			OutBody[M] = OutLocal[M] * OutBody[R];
			OutBody[E] = OutLocal[E] * OutBody[M];

			ComposeLeg(true,  0.f, 0.f, 0.f, OutLocal, OutBody);
			ComposeLeg(false, 0.f, 0.f, 0.f, OutLocal, OutBody);
		};

		const float RequestedRoll = bApplyTurnRoll ? CurrentBodyRoll * SignalFlatness : 0.f;
		const float RequestedHipRoll = bApplyTurnRoll ? CurrentHipRoll * SignalFlatness : 0.f;
		const float RequestedCurl = bApplyTurnRoll ? CurrentTurnCurl * SignalFlatness : 0.f;
		float EffectiveRoll = RequestedRoll;
		float EffectiveHipRoll = RequestedHipRoll;
		float EffectiveCurl = RequestedCurl;
		bool bReachOk = true;
		float ShiftCm = 0.f;
		bool bCutByReach = false;
		bool bCutByFloor = false;
		bool bCutByHeadKit = false;
		auto IsHeadKitClear = [&]()
		{
			for (const ESnkBodyBone Shoulder : { ESnkBodyBone::ShoulderL, ESnkBodyBone::ShoulderR })
			{
				const int32 Idx = static_cast<int32>(Shoulder);
				if (!HeadKitOffset(Idx, BoneBody[Idx].GetLocation()).IsNearlyZero())
				{
					return false;
				}
			}
			return true;
		};
		bool bSupportReach = false;
		auto ComposeScaledPose = [&](float Scale, float ArmWeight)
		{
			EffectiveRoll = RequestedRoll * Scale;
			const float HipScale = FMath::Lerp(Scale, FMath::Sqrt(FMath::Clamp(Scale, 0.f, 1.f)), CarryBlend);
			const float HipRollLimit = FMath::Abs(EffectiveRoll) + 22.f * CarryBlend;
			EffectiveHipRoll = FMath::Clamp(RequestedHipRoll * HipScale, -HipRollLimit, HipRollLimit);
			EffectiveCurl = RequestedCurl * Scale;
			if (bTurnPoseDecaying)
			{
				const float HipCap = FMath::Abs(CurrentEffectiveHipRoll);
				const float CurlCap = FMath::Abs(CurrentEffectiveCurl);
				EffectiveHipRoll = FMath::Clamp(EffectiveHipRoll, -HipCap, HipCap);
				EffectiveCurl = FMath::Clamp(EffectiveCurl, -CurlCap, CurlCap);
			}
			ComposeAtRoll(EffectiveRoll, EffectiveHipRoll, EffectiveCurl, ArmWeight, bSupportReach, BoneLocal, BoneBody, bReachOk, ShiftCm);
		};
		auto ComposeScaledTurn = [&](float Scale) { ComposeScaledPose(Scale, FreeSweep); };
		float TurnScale = 1.f;
		ComposeScaledTurn(TurnScale);

		// Reduce curl and roll together if the stick runs out of reach or the shoulder meets the fixed head kit.
		if (bApplyTurnRoll)
		{
			bCutByReach = !bReachOk;
			bCutByHeadKit = !IsHeadKitClear();
		}
		if (bCutByReach || bCutByHeadKit)
		{
			float Lo = 0.f;
			float Hi = 1.f;
			for (int32 Iter = 0; Iter < 6; ++Iter)
			{
				const float Mid = 0.5f * (Lo + Hi);
				ComposeScaledTurn(Mid);
				if (bReachOk && IsHeadKitClear()) { Lo = Mid; } else { Hi = Mid; }
			}
			TurnScale = Lo;
			ComposeScaledTurn(TurnScale);
		}

		LastUnsupportedTurnRoll = EffectiveRoll;
		auto ComposeLimitedTurn = [&](float SafeScale, auto IsSupportClear)
		{
			if (!bApplyTurnRoll || FMath::IsNearlyZero(RequestedRoll)) { return; }
			const float LimitedRoll = FMath::FInterpConstantTo(CurrentEffectiveRoll, RequestedRoll * SafeScale, PoseDt, TurnRollSpeed);
			const float LimitedScale = FMath::Clamp(LimitedRoll / RequestedRoll, 0.f, 1.f);
			auto IsClear = [&]() { return bReachOk && IsHeadKitClear() && IsSupportClear(); };
			bSupportReach = LimitedScale > SafeScale || !GirdleReturn.IsNearlyZero(0.01);
			if (!bSupportReach && EffectiveRoll == RequestedRoll * LimitedScale && IsClear()) { return; }
			ComposeScaledTurn(LimitedScale);
			if (IsClear()) { return; }

			bSupportReach = false;
			ComposeScaledTurn(SafeScale);
			if (LimitedScale > SafeScale)
			{
				float Lo = SafeScale;
				float Hi = LimitedScale;
				bSupportReach = true;
				for (int32 Iter = 0; Iter < 6; ++Iter)
				{
					const float Mid = (Lo + Hi) * 0.5f;
					ComposeScaledTurn(Mid);
					if (IsClear()) { Lo = Mid; } else { Hi = Mid; }
				}
				if (Lo > SafeScale) { ComposeScaledTurn(Lo); return; }
			}
			else if (LimitedScale < SafeScale)
			{
				bSupportReach = false;
				ComposeScaledTurn(LimitedScale);
				if (IsClear()) { return; }
			}

			bSupportReach = false;
			ComposeScaledTurn(SafeScale);
		};

		const bool bCheckUpperTurn = FMath::Abs(EffectiveRoll) > 0.5f || FMath::Abs(EffectiveHipRoll) > 0.5f
			|| FMath::Abs(EffectiveCurl) > 0.5f || FreeSweep > 0.02f || LegTuck > 0.02f;
		const bool bTurningNearBottom = bApplyTurnRoll && (bCheckUpperTurn || GlovePlantWeight > 0.01f)
			&& SnorkelerMovement && SnorkelerMovement->bHasWater
			&& GetActorLocation().Z < SnorkelerMovement->WaterBounds.Min.Z + 110.0;
		if (bTurningNearBottom)
		{
			const double BasinFloorZ = SnorkelerMovement->WaterBounds.Min.Z;
			const UWorld* World = GetWorld();
			const FCollisionQueryParams Params(SCENE_QUERY_STAT(SnorkelerTurnFloor), false, this);
			FCollisionObjectQueryParams Objects;
			Objects.AddObjectTypesToQuery(ECC_WorldStatic);
			auto ProbeFloorZ = [&](const FVector& WorldPt) -> double
			{
				double FloorZ = BasinFloorZ;
				if (World)
				{
					const FVector TraceStart(WorldPt.X, WorldPt.Y, FMath::Max(GetActorLocation().Z, WorldPt.Z + 60.0));
					const FVector TraceEnd(WorldPt.X, WorldPt.Y, BasinFloorZ - 60.0);
					FHitResult Hit;
					if (World->LineTraceSingleByObjectType(Hit, TraceStart, TraceEnd, Objects, Params) && Hit.ImpactNormal.Z >= 0.7f)
					{
						FloorZ = Hit.ImpactPoint.Z;
					}
				}
				return FloorZ;
			};

			// Overlapping bounds for the palm/thumb and fingers; keep the deliberate slow palm plant.
			struct FFloorCheckPt { ESnkBodyBone Bone; double Radius; };
			const FFloorCheckPt CheckPts[] =
			{
				{ ESnkBodyBone::ShoulderL, 7.0 },
				{ ESnkBodyBone::ShoulderR, 7.0 },
				{ FreeElbowB, 4.5 },
				{ StickElbowB, 4.5 },
			};
			auto PredictPoint = [&](const FVector& Point, double Seconds) -> FVector
			{
				const FVector Origin = GetActorLocation();
				const FVector Velocity = GetVelocity();
				const double Yaw = FMath::Clamp(VisualYawRate, -360.f, 360.f) * Seconds;
				return Origin + (Point - Origin).RotateAngleAxis(Yaw, FVector::UpVector)
					+ FVector(Velocity.X, Velocity.Y, 0.0).RotateAngleAxis(Yaw * 0.5, FVector::UpVector) * Seconds;
			};
			auto IsUpperClear = [&](bool bPredict) -> bool
			{
				for (const FFloorCheckPt& Pt : CheckPts)
				{
					const int32 Idx = static_cast<int32>(Pt.Bone);
					const FVector Center = BodyWorld.TransformPosition(BoneBody[Idx].GetLocation());
					const double Bottom = Center.Z - Pt.Radius;
					if (Bottom > BasinFloorZ + 40.0) { continue; }
					const double Here = ProbeFloorZ(Center);
					const double Floor = bPredict ? FMath::Max(Here, ProbeFloorZ(PredictPoint(Center, 0.10))) : Here;
					const double UnrolledBottom = BodyWorld.TransformPosition(UnrolledBody[Idx].GetLocation()).Z - Pt.Radius;
					if (Bottom < FMath::Min(Floor, UnrolledBottom) - 0.1)
					{
						return false;
					}
				}
				return true;
			};
			float FloorScale = 1.f;
			if (bCheckUpperTurn && !IsUpperClear(true))
			{
				bCutByFloor = true;
				float Lo = 0.f;
				float Hi = TurnScale;
				for (int32 Iter = 0; Iter < 6; ++Iter)
				{
					const float Mid = 0.5f * (Lo + Hi);
					ComposeScaledTurn(Mid);
					if (bReachOk && IsHeadKitClear() && IsUpperClear(true)) { Lo = Mid; } else { Hi = Mid; }
				}
				FloorScale = Lo / FMath::Max(TurnScale, UE_KINDA_SMALL_NUMBER);
			}
			UpperFloorTurnScale = FMath::FInterpConstantTo(UpperFloorTurnScale, FloorScale, PoseDt, 2.8f);
			ComposeLimitedTurn(TurnScale * UpperFloorTurnScale,
				[&]() { return GirdleOffset.IsNearlyZero() || IsUpperClear(false); });

			// Use the swept palm/finger footprint to retract the free arm, not the torso.
			const int32 R = static_cast<int32>(FreeShoulderB);
			const int32 M = static_cast<int32>(FreeElbowB);
			const int32 E = static_cast<int32>(FreeHandB);
			const FTransform FreeBase = BoneBody[R];
			const FVector Arm = BoneBody[E].GetLocation() - FreeBase.GetLocation();
			const FVector UpBody = BodyWorld.InverseTransformVectorNoScale(FVector::UpVector);
			const FVector LiftAxis = FVector::CrossProduct(Arm, UpBody).GetSafeNormal();
			const double MaxArmLift = FMath::Min(82.0, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(
				FVector::DotProduct(Arm.GetSafeNormal(), UpBody), -1.0, 1.0))));
			auto PoseFreeArm = [&](float Amount)
			{
				BoneBody[R] = FreeBase;
				BoneBody[R].SetRotation(FQuat(LiftAxis, FMath::DegreesToRadians(MaxArmLift * Amount)) * FreeBase.GetRotation());
				BoneLocal[R] = BoneBody[R] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(R)].Inverse();
				BoneBody[M] = BoneLocal[M] * BoneBody[R];
				BoneBody[E] = BoneLocal[E] * BoneBody[M];
			};
			float HandLift = 0.f;
			if (!bHoldSignalPose && !LiftAxis.IsNearlyZero())
			{
				double HandFloor[FSnorkelerBodyMeshBuilder::FreeHandFloorBoundCount];
				const double Margin = FMath::Lerp(0.3, 0.05, static_cast<double>(GlovePlantWeight)) + 4.7 * FreeSweep;
				for (int32 Index = 0; Index < UE_ARRAY_COUNT(HandFloor); ++Index)
				{
					FVector Offset;
					double Radius;
					FSnorkelerBodyMeshBuilder::GetFreeHandFloorBound(Index, !bLeftStick, Offset, Radius);
					const FVector Center = BodyWorld.TransformPosition(BoneBody[E].TransformPosition(Offset));
					HandFloor[Index] = BasinFloorZ;
					if (World && Center.Z - Radius < BasinFloorZ + 50.0)
					{
						const FVector WithLead = PredictPoint(Center, 0.16);
						const FVector Mid = (Center + WithLead) * 0.5;
						FHitResult Hit;
						const FVector Start(Mid.X, Mid.Y, FMath::Max(GetActorLocation().Z, Center.Z + 55.0));
						const FVector End(Mid.X, Mid.Y, BasinFloorZ - 10.0);
						const FVector Extent = (WithLead - Center).GetAbs() * 0.5 + FVector(Radius, Radius, 0.5);
						if (World->SweepSingleByObjectType(Hit, Start, End, FQuat::Identity, Objects, FCollisionShape::MakeBox(Extent), Params))
						{
							HandFloor[Index] = FMath::Max(HandFloor[Index], Hit.Location.Z - Extent.Z);
						}
					}
				}
				auto IsHandClear = [&](bool bPredicted)
				{
					for (int32 Index = 0; Index < UE_ARRAY_COUNT(HandFloor); ++Index)
					{
						FVector Offset;
						double Radius;
						FSnorkelerBodyMeshBuilder::GetFreeHandFloorBound(Index, !bLeftStick, Offset, Radius);
						const FVector Center = BodyWorld.TransformPosition(BoneBody[E].TransformPosition(Offset));
						const double Floor = bPredicted ? HandFloor[Index] : ProbeFloorZ(Center);
						if (Center.Z - Radius < Floor + (bPredicted ? Margin : 0.02)) { return false; }
					}
					return true;
				};
				auto FindHandLift = [&](float Lo, bool bPredicted)
				{
					float Hi = 1.f;
					for (int32 Iter = 0; Iter < 6; ++Iter)
					{
						const float Mid = 0.5f * (Lo + Hi);
						PoseFreeArm(Mid);
						if (IsHandClear(bPredicted)) { Hi = Mid; } else { Lo = Mid; }
					}
					return Hi;
				};
				if (!IsHandClear(true))
				{
					HandLift = FindHandLift(0.f, true);
				}
				FreeArmAvoidance = FMath::Lerp(FreeArmAvoidance, HandLift,
					1.f - FMath::Exp(-PoseDt * (HandLift > FreeArmAvoidance ? 18.f : 9.f)));
				PoseFreeArm(FreeArmAvoidance);
				// Contact is a hard bound for the hand alone; prediction usually keeps the eased pose clear.
				if (!IsHandClear(false))
				{
					FreeArmAvoidance = FindHandLift(FreeArmAvoidance, false);
					PoseFreeArm(FreeArmAvoidance);
				}
			}
			else
			{
				FreeArmAvoidance = 0.f;
			}

			const float TurnFloorWeight = bHoldSignalPose ? 0.f : FMath::Max(
				FMath::SmoothStep(2.f, 10.f, FMath::Max(FMath::Abs(EffectiveRoll), FMath::Abs(EffectiveHipRoll))),
				FMath::SmoothStep(0.05f, 0.25f, LegTuck));
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const bool bLeftLeg = (Side == 0);
				const int32 KneeIdx  = static_cast<int32>(bLeftLeg ? ESnkBodyBone::KneeL  : ESnkBodyBone::KneeR);
				const int32 AnkleIdx = static_cast<int32>(bLeftLeg ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);
				const FVector& TipLocal = bLeftLeg ? RealFinTipL : RealFinTipR;
				float& SmoothedLift = bLeftLeg ? CurrentLegFloorLiftL : CurrentLegFloorLiftR;

				float TargetLift = 0.f;
				if (TurnFloorWeight > 0.001f)
				{
					const UStaticMeshComponent* Prox = bLeftLeg ? CachedFinBladeAL.Get() : CachedFinBladeAR.Get();
					const UStaticMeshComponent* Dist = bLeftLeg ? CachedFinBladeBL.Get() : CachedFinBladeBR.Get();
					const FVector BladeRoot(14.0, 0.0, -5.9);
					const FTransform ProxToAnkle = Prox ? Prox->GetRelativeTransform() : FTransform::Identity;
					const bool bSplitBlade = Prox && Dist && Dist->GetAttachParent() == Prox;
					const FVector BladeStations[] = {
						ProxToAnkle.TransformPosition(BladeRoot),
						bSplitBlade ? (Dist->GetRelativeTransform() * ProxToAnkle).GetLocation() : FVector(44.0, 0.0, -10.5),
						TipLocal,
					};
					const FVector KneeW  = BodyWorld.TransformPosition(BoneBody[KneeIdx].GetLocation());
					const FVector AnkleW = BodyWorld.TransformPosition(BoneBody[AnkleIdx].GetLocation());
					const double KneeFloorZ  = ProbeFloorZ(KneeW);
					const double AnkleFloorZ = ProbeFloorZ(AnkleW);
					const FTransform AnkleWorld = BoneBody[AnkleIdx] * BodyWorld;
					FVector Centers[3], Extents[3];
					FQuat Orientations[3];
					double FloorZ[3];
					// Continuous strips cover the pocket and both blade sections. Expand their footprints
					// over the predicted translation and yaw, including the sideways swing of the fin tips.
					Centers[0] = FVector(9.8, 0.0, -2.9);
					Extents[0] = FVector(15.4, 5.9, 5.2);
					Orientations[0] = FQuat::Identity;
					for (int32 Section = 1; Section < 3; ++Section)
					{
						const FVector A = BladeStations[Section - 1], B = BladeStations[Section];
						Centers[Section] = (A + B) * 0.5;
						Extents[Section] = FVector(0.5 * FVector::Distance(A, B) + 0.7, 9.7, 1.9);
						Orientations[Section] = FQuat(FRotationMatrix::MakeFromXY(B - A, FVector::RightVector));
					}
					for (int32 Section = 0; Section < 3; ++Section)
					{
						const FQuat Orientation = AnkleWorld.GetRotation() * Orientations[Section];
						const FVector Center = AnkleWorld.TransformPosition(Centers[Section]);
						const FVector UpLocal = Orientation.UnrotateVector(FVector::UpVector).GetAbs();
						FloorZ[Section] = BasinFloorZ;
						if (World && Center.Z - FVector::DotProduct(UpLocal, Extents[Section]) < BasinFloorZ + 60.0)
						{
							const FVector Lead = PredictPoint(Center, 0.18);
							const FVector Mid = (Center + Lead) * 0.5;
							const FVector EndOffset = Orientation.GetAxisX() * Extents[Section].X;
							const FVector SideOffset = Orientation.GetAxisY() * Extents[Section].Y;
							const FVector YawSpan = Orientation.UnrotateVector(PredictPoint(Center + EndOffset, 0.18) - Lead - EndOffset).GetAbs()
								+ Orientation.UnrotateVector(PredictPoint(Center + SideOffset, 0.18) - Lead - SideOffset).GetAbs();
							const FVector Extent = Extents[Section] + Orientation.UnrotateVector((Lead - Center) * 0.5).GetAbs()
								+ YawSpan;
							const double ZExtent = FVector::DotProduct(UpLocal, Extent);
							const FVector Start(Mid.X, Mid.Y, FMath::Max(Mid.Z, BasinFloorZ + 65.0 + ZExtent));
							const FVector End(Mid.X, Mid.Y, BasinFloorZ - 10.0);
							FHitResult Hit;
							const double StartSeconds = bSampleVisualTurn ? FPlatformTime::Seconds() : 0.0;
							if (World->SweepSingleByObjectType(Hit, Start, End, Orientation, Objects, FCollisionShape::MakeBox(Extent), Params))
							{
								const double ContactZ = Hit.Location.Z - ZExtent;
								FloorZ[Section] = FMath::Max(FloorZ[Section], ContactZ + (ContactZ > BasinFloorZ + 1.0 ? 3.0 : 0.5));
							}
							if (bSampleVisualTurn)
							{
								LastTurnFinSweepMicroseconds += static_cast<float>((FPlatformTime::Seconds() - StartSeconds) * 1.e6);
							}
						}
					}

					auto LegPenetration = [&]() -> double
					{
						const FVector KW = BodyWorld.TransformPosition(BoneBody[KneeIdx].GetLocation());
						const FVector AW = BodyWorld.TransformPosition(BoneBody[AnkleIdx].GetLocation());
						double Penetration = FMath::Max((KneeFloorZ + 6.5) - KW.Z, (AnkleFloorZ + 5.5) - AW.Z);
						const FTransform Pose = BoneBody[AnkleIdx] * BodyWorld;
						for (int32 Section = 0; Section < 3; ++Section)
						{
							const FQuat Orientation = Pose.GetRotation() * Orientations[Section];
							const double ZExtent = FVector::DotProduct(Orientation.UnrotateVector(FVector::UpVector).GetAbs(), Extents[Section]);
							Penetration = FMath::Max(Penetration, FloorZ[Section] + ZExtent - Pose.TransformPosition(Centers[Section]).Z);
						}
						return Penetration;
					};

					const double Pen0 = LegPenetration();
					if (Pen0 > 0.0)
					{
						ComposeLeg(bLeftLeg, 1.f, 0.f, 0.f, BoneLocal, BoneBody);
						const double Pen1 = LegPenetration();
						if (Pen1 <= 0.0)
						{
							float Lo = 0.f;
							float Hi = 1.f;
							for (int32 Iter = 0; Iter < 5; ++Iter)
							{
								const float Mid = 0.5f * (Lo + Hi);
								ComposeLeg(bLeftLeg, Mid, 0.f, 0.f, BoneLocal, BoneBody);
								if (LegPenetration() <= 0.0) { Hi = Mid; } else { Lo = Mid; }
							}
							TargetLift = Hi;
						}
						else
						{
							TargetLift = Pen1 < Pen0 ? 1.f : 0.f;
						}
					}
				}
				SmoothedLift = FMath::Lerp(SmoothedLift, TargetLift,
					1.f - FMath::Exp(-PoseDt * (TargetLift > SmoothedLift ? 15.f : 6.f)));
			}
		}
		else
		{
			ComposeLimitedTurn(TurnScale, []() { return true; });
			UpperFloorTurnScale = 1.f;
			FreeArmAvoidance = 0.f;
			CurrentLegFloorLiftL *= FMath::Exp(-PoseDt * 6.f);
			CurrentLegFloorLiftR *= FMath::Exp(-PoseDt * 6.f);
			if (CurrentLegFloorLiftL < 0.001f) { CurrentLegFloorLiftL = 0.f; }
			if (CurrentLegFloorLiftR < 0.001f) { CurrentLegFloorLiftR = 0.f; }
		}

		// Surface turn water-ceiling check: faded in strictly with turns so normal surface kicking is unchanged at tuck 0.
		{
			const float LegDt = FMath::Clamp(DeltaSeconds, 1.f / 120.f, 1.f / 20.f);
			const bool bAtSurface = (GetSwimState() == ESwimState::Surface) && SnorkelerMovement && SnorkelerMovement->bHasWater;
			const float SurfaceTurnWeight = bApplyTurnRoll && !bHoldSignalPose && bAtSurface
				? FMath::Max(
					FMath::SmoothStep(2.f, 10.f, FMath::Max(FMath::Abs(EffectiveRoll), FMath::Abs(EffectiveHipRoll))),
					FMath::SmoothStep(0.03f, 0.20f, LegTuck))
				: 0.f;
			if (SurfaceTurnWeight > 0.001f)
			{
				const double WaterZ = SnorkelerMovement->WaterBounds.Max.Z;
				for (int32 Side = 0; Side < 2; ++Side)
				{
					const bool bLeftLeg = (Side == 0);
					const int32 AnkleIdx = static_cast<int32>(bLeftLeg ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR);
					const FVector& TipLocal = bLeftLeg ? RealFinTipL : RealFinTipR;
					float& SmoothedDrop = bLeftLeg ? CurrentLegSurfaceDropL : CurrentLegSurfaceDropR;

					auto AboveWater = [&]() -> double
					{
						const FVector AW = BodyWorld.TransformPosition(BoneBody[AnkleIdx].GetLocation());
						const FVector TW = BodyWorld.TransformPosition(BoneBody[AnkleIdx].TransformPosition(TipLocal));
						return FMath::Max(AW.Z - (WaterZ - 5.0), TW.Z - (WaterZ - 3.0));
					};

					float TargetDrop = 0.f;
					ComposeLeg(bLeftLeg, bLeftLeg ? CurrentLegFloorLiftL : CurrentLegFloorLiftR, 0.f, 0.f, BoneLocal, BoneBody);
					if (AboveWater() > 0.0)
					{
						ComposeLeg(bLeftLeg, bLeftLeg ? CurrentLegFloorLiftL : CurrentLegFloorLiftR, 1.f, 0.f, BoneLocal, BoneBody);
						if (AboveWater() <= 0.0)
						{
							float Lo = 0.f;
							float Hi = 1.f;
							for (int32 Iter = 0; Iter < 5; ++Iter)
							{
								const float Mid = 0.5f * (Lo + Hi);
								ComposeLeg(bLeftLeg, bLeftLeg ? CurrentLegFloorLiftL : CurrentLegFloorLiftR, Mid, 0.f, BoneLocal, BoneBody);
								if (AboveWater() <= 0.0) { Hi = Mid; } else { Lo = Mid; }
							}
							TargetDrop = Hi * SurfaceTurnWeight;
						}
						else
						{
							TargetDrop = SurfaceTurnWeight;
						}
					}
					SmoothedDrop = FMath::FInterpTo(SmoothedDrop, TargetDrop, LegDt, (TargetDrop > SmoothedDrop) ? 12.f : 8.5f);
					if (SmoothedDrop < 0.001f && TargetDrop == 0.f) { SmoothedDrop = 0.f; }
				}
			}
			else
			{
				CurrentLegSurfaceDropL = FMath::FInterpTo(CurrentLegSurfaceDropL, 0.f, LegDt, 8.5f);
				CurrentLegSurfaceDropR = FMath::FInterpTo(CurrentLegSurfaceDropR, 0.f, LegDt, 8.5f);
				if (CurrentLegSurfaceDropL < 0.001f) { CurrentLegSurfaceDropL = 0.f; }
				if (CurrentLegSurfaceDropR < 0.001f) { CurrentLegSurfaceDropR = 0.f; }
			}
		}

		// Final leg composition with smoothed floor/surface clearance + turn-only continuous smoothed fin-separation guard.
		// At tuck 0 the separation guard releases back to the plain kick with sway.
		{
			const float LegDt = FMath::Clamp(DeltaSeconds, 1.f / 120.f, 1.f / 20.f);
			const float SepWeight = FMath::SmoothStep(0.05f, 0.35f, LegTuck);
			float TargetExtraSep = 0.f;
			if (SepWeight > 0.001f)
			{
				const int32 AnkleLIdx = static_cast<int32>(ESnkBodyBone::AnkleL);
				const int32 AnkleRIdx = static_cast<int32>(ESnkBodyBone::AnkleR);
				const FVector MidBladeLocal(42.0, 0.0, -10.5);
				auto MinFinClearance = [&](float TestSepDeg) -> double
				{
					ComposeLeg(true,  CurrentLegFloorLiftL, CurrentLegSurfaceDropL, TestSepDeg, BoneLocal, BoneBody);
					ComposeLeg(false, CurrentLegFloorLiftR, CurrentLegSurfaceDropR, TestSepDeg, BoneLocal, BoneBody);
					const FVector AL = BoneBody[AnkleLIdx].GetLocation();
					const FVector AR = BoneBody[AnkleRIdx].GetLocation();
					const FVector ML = BoneBody[AnkleLIdx].TransformPosition(MidBladeLocal);
					const FVector MR = BoneBody[AnkleRIdx].TransformPosition(MidBladeLocal);
					const FVector TL = BoneBody[AnkleLIdx].TransformPosition(RealFinTipL);
					const FVector TR = BoneBody[AnkleRIdx].TransformPosition(RealFinTipR);
					const double MinSep = FMath::Min3((AL - AR).Size(), (ML - MR).Size(), (TL - TR).Size());
					const double CrossSep = FMath::Min((ML - AR).Size(), (MR - AL).Size());
					return FMath::Min(MinSep, CrossSep) - 21.0;
				};
				if (MinFinClearance(0.f) < 0.0)
				{
					constexpr float MaxSepDeg = 16.f;
					if (MinFinClearance(MaxSepDeg) >= 0.0)
					{
						float Lo = 0.f;
						float Hi = MaxSepDeg;
						for (int32 Iter = 0; Iter < 6; ++Iter)
						{
							const float Mid = 0.5f * (Lo + Hi);
							if (MinFinClearance(Mid) >= 0.0) { Hi = Mid; } else { Lo = Mid; }
						}
						TargetExtraSep = Hi * SepWeight;
					}
					else
					{
						TargetExtraSep = MaxSepDeg * SepWeight;
					}
				}
			}
			CurrentLegExtraSepDeg = FMath::FInterpTo(CurrentLegExtraSepDeg, TargetExtraSep, LegDt, (TargetExtraSep > CurrentLegExtraSepDeg) ? 14.f : 6.f);
			if (CurrentLegExtraSepDeg < 0.01f && TargetExtraSep == 0.f) { CurrentLegExtraSepDeg = 0.f; }
			ComposeLeg(true,  CurrentLegFloorLiftL, CurrentLegSurfaceDropL, CurrentLegExtraSepDeg, BoneLocal, BoneBody);
			ComposeLeg(false, CurrentLegFloorLiftR, CurrentLegSurfaceDropR, CurrentLegExtraSepDeg, BoneLocal, BoneBody);
		}

		CurrentEffectiveRoll = EffectiveRoll;
		CurrentEffectiveHipRoll = EffectiveHipRoll;
		CurrentEffectiveCurl = EffectiveCurl;
		LastTurnShoulderShiftCm = ShiftCm;
		TurnGirdleOffset = GirdleOffset;
		LastTurnGirdleShiftCm = static_cast<float>(GirdleOffset.Size());
		bLastTurnRollCutByReach = bCutByReach;
		bLastTurnRollCutByHeadKit = bCutByHeadKit;
		bLastTurnRollCutByFloor = bCutByFloor;

		const bool bLogSteps = FSnorkelerPackContact::IsPoseStepLogEnabled();
		FTransform StepBaseLocal[NumBones], StepDiveLocal[NumBones], StepBottomLocal[NumBones], StepPackLocal[NumBones];
		for (int32 b = 0; b < NumBones; ++b) { StepBaseLocal[b] = BoneLocal[b]; }

		// Visual-only dive & surfacing posture (runs before bottom posture and pack separation;
		// skipped in FPV, on deck, during referee signal poses, and under -nullrhi).
		if (!bHoldSignalPose && FSnorkelerPackContact::IsDiveSurfacingEnabled())
		{
			FSnorkelerPackContact::ApplyDiveSurfacingPosture(
				this, bLeftStick, bHoldSignalPose, CurrentTilt, PoseDt,
				UnrolledBody, BoneLocal, BoneBody, BodyWorld, RealFinTipL, RealFinTipR, DiveSurfaceState);
		}
		else
		{
			DiveSurfaceState.Reset();
		}

		if (bLogSteps)
		{
			for (int32 b = 0; b < NumBones; ++b) { StepDiveLocal[b] = BoneLocal[b]; }
		}
		if (FSnorkelerPackContact::IsBottomPostureLogEnabled())
		{
			for (int32 b = 0; b < NumBones; ++b) { PreBottomBoneBody[b] = BoneBody[b]; }
			bHasPreBottomPose = true;
		}
		// Visual-only low bottom swimming posture (runs before pack separation so pack capsules see
		// the lowered body; never runs in FPV, during referee signals, or under -nullrhi).
		if (!bHoldSignalPose && FSnorkelerPackContact::IsBottomPostureEnabled())
		{
			FSnorkelerPackContact::ApplyBottomPosture(
				this, bLeftStick, BodyType == ESnorkelerBodyType::Female, bHoldSignalPose,
				CurrentTilt, EffectiveRoll, FMath::Max(LegTuck, CarryLegWeight), PoseDt,
				UnrolledBody, BoneLocal, BoneBody, BodyWorld, RealFinTipL, RealFinTipR, BottomPostureState);
		}
		else
		{
			BottomPostureState.Reset();
		}

		if (bLogSteps)
		{
			for (int32 b = 0; b < NumBones; ++b) { StepBottomLocal[b] = BoneLocal[b]; }
		}
		// Visual-only pack contact separation and upright-in-pack pose fix (never runs in FPV or
		// during referee signals; keeps StickHandB locked to UnrolledBody[StickHandB]).
		if (!bHoldSignalPose && FSnorkelerPackContact::IsSeparationEnabled())
		{
			FSnorkelerPackContact::ApplyVisualSeparation(
				this, bLeftStick, CurrentTilt, UnderwaterIdleTilt, PoseDt,
				UnrolledBody, BoneLocal, BoneBody, BodyWorld, RealFinTipL, RealFinTipR, PackSepState);
		}
		else
		{
			PackSepState.Reset();
		}

		if (bLogSteps)
		{
			for (int32 b = 0; b < NumBones; ++b) { StepPackLocal[b] = BoneLocal[b]; }
		}
		// Rate-limit layer rotational offsets before the final floor/kerb safety clamp so the clamp
		// remains the last writer and referee signal poses pass through untouched.
		if (!bHoldSignalPose)
		{
			const bool bIsDiveNow = (DiveSurfaceState.DiveElapsed >= 0.f) || (DiveSurfaceState.DiveWeight > 0.02f);
			FSnorkelerPackContact::ApplyDrawnPoseStepLimiter(
				this, StepBaseLocal, UnrolledBody, BoneLocal, BoneBody, PoseStepState, bIsDiveNow, RawSkinDt);
		}
		else
		{
			PoseStepState = FSnkPoseStepState();
		}
		// Final floor/kerb/trough safety clamp when bottom posture is active so neither lowering,
		// pack separation, nor offset smoothing can push any body part, mask, fin, or free hand through the floor or kerb.
		if (!bHoldSignalPose && FSnorkelerPackContact::IsBottomPostureEnabled())
		{
			FSnorkelerPackContact::EnforceBottomFloorClearance(
				this, bLeftStick, BodyType == ESnorkelerBodyType::Female, EffectiveRoll,
				UnrolledBody, BoneLocal, BoneBody, BodyWorld, RealFinTipL, RealFinTipR);
		}
		if (bLogSteps)
		{
			const uint8 CutFlags = (bLastTurnRollCutByReach ? 1u : 0u) | (bLastTurnRollCutByFloor ? 2u : 0u) | (bLastTurnRollCutByHeadKit ? 4u : 0u);
			FSnorkelerPackContact::RecordPoseStepMeasurement(
				this, StepBaseLocal, StepDiveLocal, StepBottomLocal, StepPackLocal, BoneLocal,
				DiveSurfaceState.DiveWeight, DiveSurfaceState.DiveElapsed, BottomPostureState.Weight,
				!PackSepState.IsNearlyZero(0.05f), EffectiveRoll, UnclampedSkinDt, CurrentDetailTier, CutFlags);
		}

		// Sync visual-only fin and head roots to skinned joints while keeping gameplay anchors
		// (FootGearL/R, HeadGear, FirstPersonCamera, SnorkelTop, StickRoot) untouched.
		SetFinVisualParent(true);
		if (FinVisualRootL) { FinVisualRootL->SetRelativeTransform(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleL)]); }
		if (FinVisualRootR) { FinVisualRootR->SetRelativeTransform(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)]); }
		// Hysteresis prevents rapid re-parenting and SnorkelTop flicker near the zero boundary:
		// enter at a larger offset (0.25), leave only after both layers stay near zero (0.05) for 0.25 s.
		const bool bCarryHeadOffset = CarryBlend > 0.01f && FMath::Abs(EffectiveCurl) > 1.0f;
		const bool bAnyOffsetEnter = !PackSepState.IsNearlyZero(0.25f) || !BottomPostureState.IsNearlyZero(0.25f) || !DiveSurfaceState.IsNearlyZero(0.25f) || bCarryHeadOffset;
		const bool bAllZeroLeave   =  PackSepState.IsNearlyZero(0.05f) &&  BottomPostureState.IsNearlyZero(0.05f) &&  DiveSurfaceState.IsNearlyZero(0.05f) && !bCarryHeadOffset;
		bool bHeadOffsetActive = bHeadOnVisualRoot;
		if (!bHeadOnVisualRoot)
		{
			if (bAnyOffsetEnter)
			{
				bHeadOffsetActive = true;
				HeadVisualZeroHoldSec = 0.f;
			}
		}
		else
		{
			if (bAllZeroLeave)
			{
				HeadVisualZeroHoldSec += FMath::Clamp(PoseDt, 0.f, 0.1f);
				if (HeadVisualZeroHoldSec >= 0.25f)
				{
					bHeadOffsetActive = false;
					HeadVisualZeroHoldSec = 0.f;
				}
			}
			else
			{
				HeadVisualZeroHoldSec = 0.f;
			}
		}
		SetHeadVisualParent(bHeadOffsetActive);
		if (bHeadOffsetActive && HeadVisualRoot)
		{
			HeadVisualRoot->SetRelativeTransform(BoneBody[static_cast<int32>(ESnkBodyBone::Head)]);
		}
	}

	// ---- Visual-only flick & bump animation (3P and FPV; inert under -nullrhi or snorkeler.FlickAnim 0) ----
	bool bFlickVisualActive = false;
	bLastFlickSnapActive = false;
	LastDrawnFlickPuckBladeErrCm = 0.f;
	LastDrawnFlickWristDeg = 0.f;
	const bool bCanFlickAnim = IsFlickAnimEnabled() && !bReferee && !bHoldSignalPose
		&& State != ESwimState::None && SwimBlend > 0.01f && StickRoot != nullptr;
	if (!bCanFlickAnim)
	{
		FlickVisualLoad = 0.f;
		FlickVisualMode = 0;
		FlickVisualAge = 100.f;
		if (APuckActor* Held = CarriedPuck.Get()) { Held->ClearVisualBladeFollow(); }
		FlickVisualPuck = nullptr;
	}
	else
	{
		const float FlickDt = FMath::Clamp(UnclampedSkinDt, 0.f, 0.05f);
		const float TargetLoad = bReplayPlayback
			? (((ReplayAnimFlagsPrev & UwhReplay::Anim_FlickLoad) != 0u) ? 0.7f : 0.f)
			: ((bFlickPrimed && CarriedPuck.IsValid()) ? GetFlickPower() : 0.f);
		FlickVisualLoad = FMath::FInterpTo(FlickVisualLoad, TargetLoad, FlickDt, 11.f);
		if (FlickVisualLoad < 0.002f && TargetLoad == 0.f) { FlickVisualLoad = 0.f; }
		if (FlickVisualMode != 0)
		{
			FlickVisualAge += FMath::Max(0.f, UnclampedSkinDt);
		}

		float WLoad = 0.f, WDrive = 0.f, WSnap = 0.f, WFollow = 0.f, WBump = 0.f;
		float BladeRollU = 0.f;
		bool bDrivePuckFollow = false;
		const float P = FMath::Lerp(0.55f, 1.f, FMath::Clamp(FlickVisualPower, 0.f, 1.f));

		if (FlickVisualMode == 1)
		{
			const float t = FlickVisualAge;
			const float DriveDur = bFirstPerson ? 0.080f : 0.065f;
			const float SnapStart = bFirstPerson ? 0.068f : 0.030f;
			const float SnapDur = bFirstPerson ? 0.052f : 0.045f;
			if (t < DriveDur)
			{
				const float u = FMath::SmoothStep(0.f, 1.f, t / DriveDur);
				WLoad = FlickVisualLoadAtRelease * (1.f - u);
				WDrive = u * P;
				WSnap = FMath::SmoothStep(0.f, 1.f, (t - SnapStart) / SnapDur) * P;
				BladeRollU = u;
				bDrivePuckFollow = true;
			}
			else if (t < 0.135f)
			{
				const float u = FMath::SmoothStep(0.f, 1.f, (t - DriveDur) / FMath::Max(0.01f, 0.135f - DriveDur));
				WDrive = (1.f - 0.25f * u) * P;
				WSnap = bFirstPerson
					? FMath::SmoothStep(0.f, 1.f, (t - SnapStart) / SnapDur) * P
					: (1.f - 0.18f * u) * P;
				WFollow = u * P;
				BladeRollU = 1.f;
			}
			else if (t < 0.240f)
			{
				const float u = FMath::SmoothStep(0.f, 1.f, (t - 0.120f) / 0.120f);
				WDrive = 0.70f * (1.f - 0.40f * u) * P;
				WSnap = 0.82f * (1.f - 0.45f * u) * P;
				WFollow = P;
				BladeRollU = 1.f;
			}
			else if (t < 0.500f)
			{
				const float u = FMath::SmoothStep(0.f, 1.f, (t - 0.240f) / 0.260f);
				const float k = 1.f - u;
				WDrive = 0.42f * P * k;
				WSnap = 0.45f * P * k;
				WFollow = P * k;
				BladeRollU = 1.f;
			}
			else
			{
				FlickVisualMode = 0;
				FlickVisualPuck = nullptr;
			}
		}
		else if (FlickVisualMode == 2)
		{
			const float t = FlickVisualAge;
			const float BP = FMath::Lerp(0.55f, 0.90f, FMath::Clamp(FlickVisualPower, 0.f, 1.f));
			if (t < 0.032f)
			{
				const float u = FMath::SmoothStep(0.f, 1.f, t / 0.032f);
				WLoad = 0.58f * BP * u;
				bDrivePuckFollow = true;
			}
			else if (t < 0.090f)
			{
				const float u = FMath::SmoothStep(0.f, 1.f, (t - 0.032f) / 0.058f);
				WLoad = 0.58f * BP * (1.f - u);
				WDrive = 0.88f * BP * u;
				WSnap = FMath::SmoothStep(0.f, 1.f, (t - 0.050f) / 0.040f) * 0.88f * BP;
				BladeRollU = u;
				bDrivePuckFollow = (t < 0.065f);
			}
			else if (t < 0.190f)
			{
				const float u = FMath::SmoothStep(0.f, 1.f, (t - 0.090f) / 0.100f);
				WDrive = 0.88f * BP * (1.f - 0.45f * u);
				WSnap = 0.88f * BP * (1.f - 0.40f * u);
				WFollow = 0.80f * BP;
				BladeRollU = 1.f;
			}
			else if (t < 0.380f)
			{
				const float k = 1.f - FMath::SmoothStep(0.f, 1.f, (t - 0.190f) / 0.190f);
				WDrive = 0.48f * BP * k;
				WSnap = 0.53f * BP * k;
				WFollow = 0.80f * BP * k;
				BladeRollU = 1.f;
			}
			else
			{
				FlickVisualMode = 0;
				FlickVisualPuck = nullptr;
			}
		}
		else if (FlickVisualMode == 3)
		{
			const float t = FlickVisualAge;
			if (t < 0.075f) { WBump = FMath::SmoothStep(0.f, 1.f, t / 0.075f); }
			else if (t < 0.260f) { WBump = 1.f - FMath::SmoothStep(0.f, 1.f, (t - 0.075f) / 0.185f); }
			else { FlickVisualMode = 0; }
		}
		else
		{
			WLoad = FlickVisualLoad;
		}

		const float TotalW = FMath::Max(FMath::Max(WLoad, WDrive), FMath::Max3(WSnap, WFollow, WBump));
		if (TotalW > 0.005f)
		{
			bFlickVisualActive = true;
			bLastFlickSnapActive = (WSnap > 0.05f);
			const float Side = bLeftStick ? -1.f : 1.f;
			const int32 ChIdx = static_cast<int32>(ESnkBodyBone::Chest);
			const int32 StSh = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR);
			const int32 StEl = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowL : ESnkBodyBone::ElbowR);
			const int32 StHa = static_cast<int32>(StickHandB);
			const int32 FrSh = static_cast<int32>(bLeftStick ? ESnkBodyBone::ShoulderR : ESnkBodyBone::ShoulderL);
			const int32 FrEl = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowR : ESnkBodyBone::ElbowL);
			const int32 FrHa = static_cast<int32>(FreeHandB);

			if (bSwimPose)
			{
				const float ChestYawDeg = Side * (10.f * WLoad - 7.f * (WDrive + 0.5f * WFollow));
				const float ChestPitchDeg = -5.f * WLoad + 2.f * WFollow;
				const FQuat ChestAdd = (FQuat(FVector::UpVector, FMath::DegreesToRadians(ChestYawDeg))
					* FQuat(FVector::RightVector, FMath::DegreesToRadians(ChestPitchDeg))).GetNormalized();
				BoneLocal[ChIdx].SetRotation((ChestAdd * BoneLocal[ChIdx].GetRotation()).GetNormalized());
				BoneBody[ChIdx] = BoneLocal[ChIdx] * BoneBody[static_cast<int32>(ESnkBodyBone::Spine)];
				BoneBody[static_cast<int32>(ESnkBodyBone::Neck)] = BoneLocal[static_cast<int32>(ESnkBodyBone::Neck)] * BoneBody[ChIdx];
				BoneBody[static_cast<int32>(ESnkBodyBone::Head)] = BoneLocal[static_cast<int32>(ESnkBodyBone::Head)] * BoneBody[static_cast<int32>(ESnkBodyBone::Neck)];
				if (bHeadOnVisualRoot && HeadVisualRoot)
				{
					HeadVisualRoot->SetRelativeTransform(BoneBody[static_cast<int32>(ESnkBodyBone::Head)]);
				}
				BoneBody[StSh] = BoneLocal[StSh] * BoneBody[ChIdx];
				BoneBody[StEl] = BoneLocal[StEl] * BoneBody[StSh];
				BoneBody[StHa] = BoneLocal[StHa] * BoneBody[StEl];
				if (WLoad > 0.01f)
				{
					const FQuat FrShAdd = FQuat(FVector::RightVector, FMath::DegreesToRadians(16.f * WLoad));
					const FQuat FrElAdd = FQuat(FVector::RightVector, FMath::DegreesToRadians(20.f * WLoad));
					BoneLocal[FrSh].SetRotation((FrShAdd * BoneLocal[FrSh].GetRotation()).GetNormalized());
					BoneLocal[FrEl].SetRotation((FrElAdd * BoneLocal[FrEl].GetRotation()).GetNormalized());
				}
				BoneBody[FrSh] = BoneLocal[FrSh] * BoneBody[ChIdx];
				BoneBody[FrEl] = BoneLocal[FrEl] * BoneBody[FrSh];
				BoneBody[FrHa] = BoneLocal[FrHa] * BoneBody[FrEl];
				if (SnorkelerMovement && SnorkelerMovement->bHasWater)
				{
					const double FloorMinZ = SnorkelerMovement->WaterBounds.Min.Z + 5.5;
					const FVector FrHaW = BodyWorld.TransformPosition(BoneBody[FrHa].GetLocation());
					if (FrHaW.Z < FloorMinZ)
					{
						const double Lift = FloorMinZ - FrHaW.Z;
						BoneBody[FrHa].AddToTranslation(BodyWorld.InverseTransformVectorNoScale(FVector(0.0, 0.0, Lift)));
					}
				}
			}

			FVector FwdW = GetActorForwardVector();
			FwdW.Z = 0.0;
			FwdW = FwdW.GetSafeNormal();
			if (FwdW.IsNearlyZero()) { FwdW = FVector::ForwardVector; }
			const FVector RightW = FVector::CrossProduct(FVector::UpVector, FwdW).GetSafeNormal() * static_cast<double>(Side);
			const FVector FwdB   = BodyWorld.InverseTransformVectorNoScale(FwdW).GetSafeNormal();
			const FVector RightB = BodyWorld.InverseTransformVectorNoScale(RightW).GetSafeNormal();
			const FVector UpB    = BodyWorld.InverseTransformVectorNoScale(FVector::UpVector).GetSafeNormal();

			const FVector ShPos = BoneBody[StSh].GetLocation();
			const FVector BaseHandPos = BoneBody[StHa].GetLocation();
			const double L1 = (UnrolledBody[StEl].GetLocation() - UnrolledBody[StSh].GetLocation()).Size();
			const double L2 = (UnrolledBody[StHa].GetLocation() - UnrolledBody[StEl].GetLocation()).Size();

			FVector HandOffsetB = FVector::ZeroVector;
			if (bFirstPerson)
			{
				// FPV: start closer to the lower-right mask edge so the hand sweeps into view over 3-4 frames,
				// and stay lower during drive so the blade tip remains behind and under the puck until clear.
				HandOffsetB += FwdB   * static_cast<double>(-14.f * WLoad + 11.f * WDrive + 14.f * WFollow + 8.0f * WBump);
				HandOffsetB += RightB * static_cast<double>(  4.5f * WLoad -  2.0f * WDrive -  1.5f * WFollow);
				HandOffsetB += UpB    * static_cast<double>( -8.0f * WLoad -  2.0f * WDrive +  6.5f * WFollow - 3.0f * WBump);
			}
			else
			{
				// 3P: lower hand during load so the blade's lower edge sits 0.5-2 cm above the tile against the puck.
				HandOffsetB += FwdB   * static_cast<double>(-20.f * WLoad + 12.f * WDrive + 14.f * WFollow + 8.0f * WBump);
				HandOffsetB += RightB * static_cast<double>(  5.0f * WLoad -  2.5f * WDrive -  2.0f * WFollow);
				HandOffsetB += UpB    * static_cast<double>( -6.0f * WLoad +  5.0f * WDrive + 12.5f * WFollow - 3.0f * WBump);
			}

			FVector TargetHandPos = BaseHandPos + HandOffsetB;

			if (bFirstPerson && FirstPersonCamera)
			{
				FVector HandW = BodyWorld.TransformPosition(TargetHandPos);
				const FVector CamPos = FirstPersonCamera->GetComponentLocation();
				const FVector CamFwd = FirstPersonCamera->GetForwardVector();
				const double AlongCam = FVector::DotProduct(HandW - CamPos, CamFwd);
				if (AlongCam < 20.0)
				{
					HandW += CamFwd * (20.0 - AlongCam);
				}
				if (HandW.Z > CamPos.Z - 7.0)
				{
					HandW.Z = CamPos.Z - 7.0;
				}
				TargetHandPos = BodyWorld.InverseTransformPosition(HandW);
			}

			const FQuat BaseHandRot = BoneBody[StHa].GetRotation();
			// Right-hand rule about RightB (+Y for RH): negative angle pitches the forward stick tip UP (+Z) along the flight.
			const float ForearmRollDeg = Side * ((bFirstPerson ? -24.f : -32.f) * WSnap - 16.f * WFollow);
			const float BladePitchDeg  = bFirstPerson
				? (10.f * WLoad - 18.f * WSnap - 20.f * WFollow - 12.f * WBump)
				: (18.f * WLoad - 34.f * WSnap - 36.f * WFollow - 14.f * WBump);
			const float BladeYawDeg    = Side * (8.f * WLoad - 12.f * WSnap - 8.f * WFollow);
			// Pitch axis is always world +Right (RightB * Side) so negative BladePitchDeg lifts the blade UP for both hands.
			const FVector PitchAxisB = RightB * static_cast<double>(Side);
			const FQuat HandAddB = (
				FQuat(FwdB,       FMath::DegreesToRadians(ForearmRollDeg)) *
				FQuat(PitchAxisB, FMath::DegreesToRadians(BladePitchDeg)) *
				FQuat(UpB,        FMath::DegreesToRadians(BladeYawDeg))
			).GetNormalized();
			const FQuat TargetHandRot = (HandAddB * BaseHandRot).GetNormalized();

			auto SolveFlickArmIK = [&](const FVector& GoalPos, const FQuat& GoalRot)
			{
				const FVector ToGoal = GoalPos - ShPos;
				const double MaxReach = FMath::Max(1.0, (L1 + L2) * 0.985);
				const double MinReach = FMath::Max(4.0, FMath::Abs(L1 - L2) + 2.0);
				const double Dist = FMath::Clamp(ToGoal.Size(), MinReach, MaxReach);
				const FVector Dir = ToGoal.GetSafeNormal();
				if (Dir.IsNearlyZero()) { return; }
				FVector Pole = (RightB * 0.80 - UpB * 0.45 - FwdB * 0.35);
				Pole -= Dir * FVector::DotProduct(Pole, Dir);
				Pole = Pole.GetSafeNormal();
				if (Pole.IsNearlyZero()) { Pole = FVector::CrossProduct(Dir, UpB).GetSafeNormal(); }

				const double CosA = FMath::Clamp((L1 * L1 + Dist * Dist - L2 * L2) / (2.0 * L1 * Dist), -1.0, 1.0);
				const double SinA = FMath::Sqrt(FMath::Max(0.0, 1.0 - CosA * CosA));
				FVector ElbowPos = ShPos + Dir * (L1 * CosA) + Pole * (L1 * SinA);
				if (SnorkelerMovement && SnorkelerMovement->bHasWater)
				{
					const double ElbowMinZ = SnorkelerMovement->WaterBounds.Min.Z + 5.0;
					FVector ElW = BodyWorld.TransformPosition(ElbowPos);
					if (ElW.Z < ElbowMinZ)
					{
						ElW.Z = ElbowMinZ;
						ElbowPos = BodyWorld.InverseTransformPosition(ElW);
					}
				}
				const FVector ClampedHand = ShPos + Dir * Dist;

				const FVector UDir = (ElbowPos - ShPos).GetSafeNormal();
				const FVector LDir = (ClampedHand - ElbowPos).GetSafeNormal();
				const FQuat BaseShQ = BoneBody[StSh].GetRotation();
				const FVector CurU = BaseShQ.RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
				const FQuat ShQ = (FQuat::FindBetweenNormals(CurU, UDir) * BaseShQ).GetNormalized();

				const FVector CurL = ShQ.RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
				const FQuat ElQ = (FQuat::FindBetweenNormals(CurL, LDir) * ShQ).GetNormalized();

				FQuat HaQ = GoalRot;
				const FVector HAxis = HaQ.RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
				const float WristDeg = static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(LDir, HAxis), -1.0, 1.0))));
				const float WristCap = bLastFlickSnapActive ? 58.f : 44.5f;
				if (WristDeg > WristCap && WristDeg > 0.1f)
				{
					const FQuat AlignQ = FQuat::FindBetweenNormals(HAxis, LDir);
					const float Pull = (WristDeg - WristCap) / WristDeg;
					HaQ = (FQuat::Slerp(FQuat::Identity, AlignQ, Pull) * HaQ).GetNormalized();
				}

				BoneBody[StSh] = FTransform(ShQ, ShPos);
				BoneBody[StEl] = FTransform(ElQ, ElbowPos);
				BoneBody[StHa] = FTransform(HaQ, ClampedHand);
				BoneLocal[StSh] = BoneBody[StSh].GetRelativeTransform(BoneBody[ChIdx]);
				BoneLocal[StEl] = BoneBody[StEl].GetRelativeTransform(BoneBody[StSh]);
				BoneLocal[StHa] = BoneBody[StHa].GetRelativeTransform(BoneBody[StEl]);
			};

			SolveFlickArmIK(TargetHandPos, TargetHandRot);

			const float BasinFloorZ = (SnorkelerMovement && SnorkelerMovement->bHasWater)
				? static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z) : -300.f;
			const TArray<FVector>& HullPts = SnorkelerStickMesh::GetMK1HullPoints();
			if (HullPts.Num() > 0)
			{
				const double MirrorY = bLeftStick ? -1.0 : 1.0;
				auto MeasureBladeMinZ = [&]()
				{
					const FTransform DrawnStickW = StickRoot->GetRelativeTransform() * BoneBody[StHa] * BodyWorld;
					double Lowest = TNumericLimits<double>::Max();
					for (const FVector& Pt : HullPts)
					{
						Lowest = FMath::Min(Lowest, DrawnStickW.TransformPosition(FVector(Pt.X, Pt.Y * MirrorY, Pt.Z)).Z);
					}
					return Lowest;
				};
				const double TargetMinZ = static_cast<double>(BasinFloorZ) + 1.0;
				const bool bSeatOnTile = (!bFirstPerson && FlickVisualMode == 0 && WLoad > 0.05f);
				const int32 MaxIters = bSeatOnTile ? 3 : 1;
				for (int32 Iter = 0; Iter < MaxIters; ++Iter)
				{
					const double MinZ = MeasureBladeMinZ();
					if (MinZ < TargetMinZ)
					{
						TargetHandPos = BoneBody[StHa].GetLocation() + UpB * (TargetMinZ - MinZ);
						SolveFlickArmIK(TargetHandPos, TargetHandRot);
					}
					else if (bSeatOnTile && MinZ > TargetMinZ + 0.3)
					{
						// Seat the blade's lower edge 0.8-1.5 cm above the tile during load so the puck touches its face.
						const double DeltaZ = (TargetMinZ - MinZ) * static_cast<double>(FMath::Clamp(WLoad * 1.4f, 0.f, 1.f));
						TargetHandPos = BoneBody[StHa].GetLocation() + UpB * DeltaZ;
						SolveFlickArmIK(TargetHandPos, TargetHandRot);
					}
					else
					{
						break;
					}
				}
			}

			const FVector FinalLDir = (BoneBody[StHa].GetLocation() - BoneBody[StEl].GetLocation()).GetSafeNormal();
			const FVector FinalHAxis = BoneBody[StHa].GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
			LastDrawnFlickWristDeg = (!FinalLDir.IsNearlyZero() && !FinalHAxis.IsNearlyZero())
				? static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(FinalLDir, FinalHAxis), -1.0, 1.0))))
				: 0.f;

			const FTransform FinalStickW = StickRoot->GetRelativeTransform() * BoneBody[StHa] * BodyWorld;
			const float AlongEnd = bFirstPerson ? (PuckCarryAlongStick + 13.5f) : (PuckCarryAlongStick + 10.5f);
			const float AlongStick = FMath::Lerp(PuckCarryAlongStick - 3.5f, AlongEnd, BladeRollU);
			const FVector ContactW = FinalStickW.TransformPosition(FVector(AlongStick, 0.0, 0.0));
			FVector AlongW = FinalStickW.GetUnitAxis(EAxis::X);
			AlongW.Z = 0.0;
			FVector FrontW = FVector::CrossProduct(FVector::UpVector, AlongW).GetSafeNormal();
			if (FVector::DotProduct(FrontW, FwdW) < 0.0) { FrontW = -FrontW; }
			if (FrontW.IsNearlyZero()) { FrontW = FwdW; }
			LastDrawnBladeCradleWorld = ContactW + FrontW * static_cast<double>(PuckCarryStandoff);
			if (bFirstPerson && bDrivePuckFollow)
			{
				// Keep drawn puck ahead and slightly above the rising blade tip so it visibly leaves from the tip.
				LastDrawnBladeCradleWorld += FwdW * static_cast<double>(3.5f * BladeRollU)
					+ FVector::UpVector * static_cast<double>(2.0f * BladeRollU);
			}

			if (APuckActor* Held = CarriedPuck.Get())
			{
				if (WLoad > 0.005f)
				{
					Held->SetVisualBladeFollowPosition(LastDrawnBladeCradleWorld, false);
					// Measure true 3D distance from drawn puck edge (radius 4.0 cm, half-height 1.5 cm) to closest blade hull point.
					const FVector PuckW = Held->GetDrawnPuckWorldLocation();
					double BestEdgeDist = TNumericLimits<double>::Max();
					const double MirrorY = bLeftStick ? -1.0 : 1.0;
					for (const FVector& Pt : HullPts)
					{
						const FVector HW = FinalStickW.TransformPosition(FVector(Pt.X, Pt.Y * MirrorY, Pt.Z));
						const double dxy = FMath::Max(0.0, FVector::Dist2D(PuckW, HW) - 4.0);
						const double dz  = FMath::Max(0.0, FMath::Abs(PuckW.Z - HW.Z) - 1.5);
						BestEdgeDist = FMath::Min(BestEdgeDist, FMath::Sqrt(dxy * dxy + dz * dz));
					}
					LastDrawnFlickPuckBladeErrCm = (BestEdgeDist < 1000.0)
						? static_cast<float>(BestEdgeDist)
						: static_cast<float>(FVector::Distance(PuckW, LastDrawnBladeCradleWorld));
				}
				else
				{
					Held->ClearVisualBladeFollow();
				}
			}
			else if (bDrivePuckFollow)
			{
				if (APuckActor* RelPuck = FlickVisualPuck.Get())
				{
					const float FollowDriveDur = (FlickVisualMode == 1 && bFirstPerson) ? 0.080f : 0.065f;
					RelPuck->SetVisualBladeFollowPosition(LastDrawnBladeCradleWorld, true, FollowDriveDur);
				}
			}
		}
		else if (APuckActor* Held = CarriedPuck.Get())
		{
			Held->ClearVisualBladeFollow();
		}
	}

	const bool bStickDiveVisual = (bSwimPose && !bReferee && !bHoldSignalPose && !DiveSurfaceState.IsNearlyZero(0.02f) && StickRoot);
	const bool bUseStickVisualRoot = (bStickDiveVisual || bFlickVisualActive) && StickRoot != nullptr;
	SetStickVisualParent(bUseStickVisualRoot);
	if (bUseStickVisualRoot && StickVisualRoot && StickRoot)
	{
		const FTransform DrawnHand = BoneBody[static_cast<int32>(StickHandB)];
		StickVisualRoot->SetRelativeTransform(StickRoot->GetRelativeTransform() * DrawnHand);
	}

	if (bSwimPose)
	{
		const int32 StEl = static_cast<int32>(bLeftStick ? ESnkBodyBone::ElbowL : ESnkBodyBone::ElbowR);
		const int32 StHa = static_cast<int32>(StickHandB);
		const FVector LowDir = (BoneBody[StHa].GetLocation() - BoneBody[StEl].GetLocation()).GetSafeNormal();
		const FVector HAxis  = BoneBody[StHa].GetRotation().RotateVector(FVector(0.0, 0.0, -1.0)).GetSafeNormal();
		LastDrawnStickWristDeg = (!LowDir.IsNearlyZero() && !HAxis.IsNearlyZero())
			? static_cast<float>(FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(LowDir, HAxis), -1.0, 1.0))))
			: 0.f;
		LastDrawnStickHandLockErrorCm = static_cast<float>(FVector::Distance(BoneBody[StHa].GetLocation(), UnrolledBody[StHa].GetLocation()));
		const FVector HipLW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::HipL)].GetLocation());
		const FVector HipRW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::HipR)].GetLocation());
		const float FloorZ = (SnorkelerMovement && SnorkelerMovement->bHasWater) ? static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z) : -300.f;
		LastDrawnLowHipHeightCm = static_cast<float>(FMath::Min(HipLW.Z, HipRW.Z)) - FloorZ;
		LastDrawnAnkleZ = static_cast<float>(BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)].GetLocation()).Z);
		const FVector ChestW  = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::Chest)].GetLocation());
		const FVector PelvisW = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::Pelvis)].GetLocation());
		const FVector MidAnkW = 0.5 * (
			BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleL)].GetLocation()) +
			BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)].GetLocation()));
		const FVector2D Uch = FVector2D(PelvisW.X - ChestW.X, PelvisW.Y - ChestW.Y).GetSafeNormal();
		const FVector2D Uha = FVector2D(MidAnkW.X - PelvisW.X, MidAnkW.Y - PelvisW.Y).GetSafeNormal();
		if (!Uch.IsNearlyZero() && !Uha.IsNearlyZero())
		{
			const double CrossZ = Uch.X * Uha.Y - Uch.Y * Uha.X;
			const double DotXY  = Uch.X * Uha.X + Uch.Y * Uha.Y;
			// Same sign as EffectiveCurl: >0 when feet are right (inside right turn), <0 for left turn.
			LastDrawnCurlCAngleDeg = static_cast<float>(-FMath::RadiansToDegrees(FMath::Atan2(CrossZ, DotXY)));
		}
		else
		{
			LastDrawnCurlCAngleDeg = 0.f;
		}
	}

	if (bSampleVisualTurn)
	{
		LastDrawnStickGripErrorCm = 0.f;
		LastDrawnStickArmLengthErrorCm = 0.f;
		if (StickRoot && !bReferee)
		{
			const int32 Hand = static_cast<int32>(StickHandB);
			const int32 Elbow = FSnorkelerBodyMeshBuilder::GetParent(Hand);
			const int32 Shoulder = FSnorkelerBodyMeshBuilder::GetParent(Elbow);
			const FTransform DrawnHand = BoneBody[Hand] * BodyWorld;
			const FTransform DrawnGrip = StickRoot->GetRelativeTransform() * DrawnHand;
			LastDrawnStickGripErrorCm = static_cast<float>(FVector::Distance(DrawnGrip.GetLocation(),
				StickRoot->GetComponentLocation()));
			const auto SegmentError = [&](int32 A, int32 B)
			{
				return FMath::Abs(FVector::Distance(BoneBody[A].GetLocation(), BoneBody[B].GetLocation())
					- FVector::Distance(UnrolledBody[A].GetLocation(), UnrolledBody[B].GetLocation()));
			};
			LastDrawnStickArmLengthErrorCm = static_cast<float>(FMath::Max(SegmentError(Shoulder, Elbow), SegmentError(Elbow, Hand)));
		}
		const int32 HandIdx = static_cast<int32>(FreeHandB);
		VisualTurnFloorPoints.Reset(8);
		for (int32 Index = 0; Index < FSnorkelerBodyMeshBuilder::FreeHandFloorBoundCount; ++Index)
		{
			FVector Center;
			double Radius;
			FSnorkelerBodyMeshBuilder::GetFreeHandFloorBound(Index, !bLeftStick, Center, Radius);
			const FVector Bottom = BodyWorld.TransformPosition(BoneBody[HandIdx].TransformPosition(Center)) - FVector(0.0, 0.0, Radius);
			if (Index < 2) { VisualTurnFloorPoints.Add(Bottom); }
			else if (Bottom.Z < VisualTurnFloorPoints[0].Z) { VisualTurnFloorPoints[0] = Bottom; }
		}
		for (const ESnkBodyBone Bone : {ESnkBodyBone::ElbowL, ESnkBodyBone::ElbowR, ESnkBodyBone::ShoulderL,
			ESnkBodyBone::ShoulderR, ESnkBodyBone::KneeL, ESnkBodyBone::KneeR})
		{
			VisualTurnFloorPoints.Add(BodyWorld.TransformPosition(BoneBody[static_cast<int32>(Bone)].GetLocation()));
		}
		FVector AnchorsAfter[4];
		ReadTurnAnchors(AnchorsAfter);
		VisualTurnAnchorPositions.Reset(UE_ARRAY_COUNT(AnchorsAfter));
		VisualTurnAnchorDeltas.Reset(UE_ARRAY_COUNT(AnchorsBefore));
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(AnchorsBefore); ++Index)
		{
			VisualTurnAnchorPositions.Add(AnchorsAfter[Index]);
			VisualTurnAnchorDeltas.Add(static_cast<float>(FVector::Distance(AnchorsBefore[Index], AnchorsAfter[Index])));
		}
	}

	if (FSnorkelerPackContact::IsOverlapLogEnabled())
	{
		auto ComputeMeasureFinTip = [&](bool bLeft) -> FVector
		{
			const UStaticMeshComponent* Prox = bLeft ? CachedFinBladeAL.Get() : CachedFinBladeAR.Get();
			const UStaticMeshComponent* Dist = bLeft ? CachedFinBladeBL.Get() : CachedFinBladeBR.Get();
			if (Prox && Dist && Dist->GetAttachParent() == Prox)
			{
				return (Dist->GetRelativeTransform() * Prox->GetRelativeTransform()).TransformPosition(FVector(32.0, 0.0, -9.951));
			}
			return FVector(76.0, 0.0, -21.524);
		};
		FSnorkelerPackContact::RecordFinalPoseForMeasurement(this, BoneBody, BodyWorld,
			ComputeMeasureFinTip(true), ComputeMeasureFinTip(false), DeltaSeconds, bLeftStick);
	}
	if (FSnorkelerPackContact::IsBottomPostureLogEnabled())
	{
		auto ComputeBpFinTip = [&](bool bLeft) -> FVector
		{
			const UStaticMeshComponent* Prox = bLeft ? CachedFinBladeAL.Get() : CachedFinBladeAR.Get();
			const UStaticMeshComponent* Dist = bLeft ? CachedFinBladeBL.Get() : CachedFinBladeBR.Get();
			if (Prox && Dist && Dist->GetAttachParent() == Prox)
			{
				return (Dist->GetRelativeTransform() * Prox->GetRelativeTransform()).TransformPosition(FVector(32.0, 0.0, -9.951));
			}
			return FVector(76.0, 0.0, -21.524);
		};
		FSnorkelerPackContact::RecordBottomPostureMeasurement(
			this, bLeftStick, BodyType == ESnorkelerBodyType::Female,
			CurrentEffectiveRoll, VisualYawRate, BoneBody, BodyWorld,
			ComputeBpFinTip(true), ComputeBpFinTip(false), BottomPostureState.Weight, !PackSepState.IsNearlyZero(0.5f),
			bHasPreBottomPose ? PreBottomBoneBody : nullptr);
	}

	{
		auto ComputeSnapFinTip = [&](bool bLeft) -> FVector
		{
			const UStaticMeshComponent* Prox = bLeft ? CachedFinBladeAL.Get() : CachedFinBladeAR.Get();
			const UStaticMeshComponent* Dist = bLeft ? CachedFinBladeBL.Get() : CachedFinBladeBR.Get();
			if (Prox && Dist && Dist->GetAttachParent() == Prox)
			{
				return (Dist->GetRelativeTransform() * Prox->GetRelativeTransform()).TransformPosition(FVector(32.0, 0.0, -9.951));
			}
			return FVector(76.0, 0.0, -21.524);
		};
		LastDrawnLimbs.Head = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::Head)].GetLocation());
		LastDrawnLimbs.HandL = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::HandL)].GetLocation());
		LastDrawnLimbs.HandR = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::HandR)].GetLocation());
		LastDrawnLimbs.StickTip = StickBladeTip ? StickBladeTip->GetComponentLocation() : (bLeftStick ? LastDrawnLimbs.HandL : LastDrawnLimbs.HandR);
		LastDrawnLimbs.KneeL = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::KneeL)].GetLocation());
		LastDrawnLimbs.KneeR = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::KneeR)].GetLocation());
		LastDrawnLimbs.FinTipL = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleL)].TransformPosition(ComputeSnapFinTip(true)));
		LastDrawnLimbs.FinTipR = BodyWorld.TransformPosition(BoneBody[static_cast<int32>(ESnkBodyBone::AnkleR)].TransformPosition(ComputeSnapFinTip(false)));
		LastDrawnLimbs.bValid = true;
	}
	if (!bUploadMesh) { return; }

	const FSnkBodyMesh& BindData = *SkinnedBodyMesh;
	SkinPalette.SetNum(BindData.Keys.Num(), EAllowShrinking::No);
	for (int32 KeyIndex = 0; KeyIndex < BindData.Keys.Num(); ++KeyIndex)
	{
		const FSnkSkinKey& SkinKey = BindData.Keys[KeyIndex];
		const int32 Bone = SkinKey.Bone;
		FTransform Posed = BoneBody[Bone];
		if (Bone > 0 && SkinKey.Blend < 0.999f)
		{
			// Part of the joint's own rotation about its centre (and of any change to its offset, e.g.
			// the stick-reach shrug), on top of the parent's full transform: a bent knee stays round.
			const FVector BindOffset(FSnorkelerBodyMeshBuilder::GetBindOffset(Bone));
			const FTransform Partial(
				FSnorkelerBodyMeshBuilder::PartialRotation(Bone, BoneLocal[Bone].GetRotation(), SkinKey.Blend),
				FMath::Lerp(BindOffset, BoneLocal[Bone].GetLocation(), static_cast<double>(SkinKey.Blend)));
			Posed = Partial * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(Bone)];
		}
		// Bind rotations are identity, so "into the joint's bind frame" is just a translation.
		const FVector BindPosition(FSnorkelerBodyMeshBuilder::GetBindPosition(Bone));
		SkinPalette[KeyIndex] = (FTransform(-BindPosition) * Posed).ToMatrixNoScale();
	}

	const FTransform& Chest = BoneBody[static_cast<int32>(ESnkBodyBone::Chest)];
	auto ShoulderSkinPose = [&](ESnkBodyBone Side, double Sign)
	{
		const int32 Index = static_cast<int32>(Side);
		const FVector Shift = BoneLocal[Index].GetLocation() - FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(Index));
		return FSnorkelerBodyMeshBuilder::MakeShoulderSkinPose(Chest.TransformVectorNoScale(Shift),
			Chest.GetUnitAxis(EAxis::Y) * Sign, Chest.GetUnitAxis(EAxis::Z), CurrentDetailTier);
	};
	const FSnkShoulderSkinPose ShoulderSkinL = ShoulderSkinPose(ESnkBodyBone::ShoulderL, -1.0);
	const FSnkShoulderSkinPose ShoulderSkinR = ShoulderSkinPose(ESnkBodyBone::ShoulderR, 1.0);
	const bool bMoveSkinL = !ShoulderSkinL.Shift.IsNearlyZero();
	const bool bMoveSkinR = !ShoulderSkinR.Shift.IsNearlyZero();
	const FVector ArmUpL = BoneBody[static_cast<int32>(ESnkBodyBone::ShoulderL)].GetUnitAxis(EAxis::Z);
	const FVector ArmUpR = BoneBody[static_cast<int32>(ESnkBodyBone::ShoulderR)].GetUnitAxis(EAxis::Z);
	const TArray<FVector2D> NoUVs;
	const TArray<FProcMeshTangent> NoTangents;
	for (int32 SectionIndex = 0; SectionIndex < BindData.Sections.Num(); ++SectionIndex)
	{
		const FSnkMeshSection& Section = BindData.Sections[SectionIndex];
		const int32 NumVerts = Section.Positions.Num();
		if (NumVerts == 0) { continue; }
		SkinScratchPositions.SetNum(NumVerts, EAllowShrinking::No);
		SkinScratchNormals.SetNum(NumVerts, EAllowShrinking::No);
		for (int32 Vert = 0; Vert < NumVerts; ++Vert)
		{
			const FMatrix& Skin = SkinPalette[Section.KeyIndex[Vert]];
			const FVector3f& P = Section.Positions[Vert];
			const FVector3f& Nrm = Section.Normals[Vert];
			// UE matrices are row-vector: v' = v.X * row0 + v.Y * row1 + v.Z * row2 (+ row3 for a point).
			SkinScratchPositions[Vert] = FVector(
				P.X * Skin.M[0][0] + P.Y * Skin.M[1][0] + P.Z * Skin.M[2][0] + Skin.M[3][0],
				P.X * Skin.M[0][1] + P.Y * Skin.M[1][1] + P.Z * Skin.M[2][1] + Skin.M[3][1],
				P.X * Skin.M[0][2] + P.Y * Skin.M[1][2] + P.Z * Skin.M[2][2] + Skin.M[3][2]);
			SkinScratchNormals[Vert] = FVector(
				Nrm.X * Skin.M[0][0] + Nrm.Y * Skin.M[1][0] + Nrm.Z * Skin.M[2][0],
				Nrm.X * Skin.M[0][1] + Nrm.Y * Skin.M[1][1] + Nrm.Z * Skin.M[2][1],
				Nrm.X * Skin.M[0][2] + Nrm.Y * Skin.M[1][2] + Nrm.Z * Skin.M[2][2]);
		}
		if (bMoveSkinL || bMoveSkinR)
		{
			for (const FSnkShoulderSkin& Skin : Section.ShoulderSkin)
			{
				if (Skin.bLeft ? bMoveSkinL : bMoveSkinR)
				{
					FSnorkelerBodyMeshBuilder::ApplyShoulderSkin(Skin, Skin.bLeft ? ShoulderSkinL : ShoulderSkinR,
						SkinScratchPositions[Skin.Vertex], SkinScratchNormals[Skin.Vertex]);
				}
			}
			for (const FSnkShoulderCapSkin& Skin : Section.ShoulderCapSkin)
			{
				if (Skin.bLeft ? bMoveSkinL : bMoveSkinR)
				{
					FSnorkelerBodyMeshBuilder::ApplyShoulderCapSkin(Skin, Skin.bLeft ? ShoulderSkinL : ShoulderSkinR,
						Skin.bLeft ? ArmUpL : ArmUpR, SkinScratchPositions[Skin.Vertex], SkinScratchNormals[Skin.Vertex]);
				}
			}
		}
		// Same vertex count as the section was created with, so this is an in-place buffer update
		// (no proxy rebuild), plus a bounds refresh.
		SkinnedBody->UpdateMeshSection(SectionIndex, SkinScratchPositions, SkinScratchNormals, NoUVs, Section.Colors, NoTangents);
	}
}

void ASnorkelerCharacter::ApplyGearMaterials()
{
	UMaterialInterface* Base = GearMaterial.LoadSynchronous();
	if (!Base)
	{
		Base = Cast<UMaterialInterface>(StaticLoadObject(UMaterialInterface::StaticClass(), nullptr,
			TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet));
	}
	if (!Base) { return; }

	auto MID = [&](const FLinearColor& C, float Roughness)
	{
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, this);
		M->SetVectorParameterValue(TEXT("Color"), C);
		M->SetScalarParameterValue(TEXT("Roughness"), Roughness);
		return M;
	};
	UMaterialInterface* Black  = MID(FLinearColor(0.02f, 0.02f, 0.025f), 0.5f);
	// Clear glass; without its asset, dark tempered glass that reads by its reflections.
	UMaterialInterface* Lens = MaskGlassMaterial.LoadSynchronous();
	if (!Lens) { Lens = MID(FLinearColor(0.025f, 0.04f, 0.05f), 0.04f); }
	UMaterialInterface* FinCol = MID(GetResolvedFinColor(), 0.45f);   // high-visibility yellow blades
	// CMAS caps are white or black by team; the AI opponent plays Black, so its cap, suit and glove
	// are tinted from the Gear|Team colours and read as a different swimmer at a glance.
	const bool bBlackTeam = (Team == EUwhTeam::Black);
	UMaterialInterface* Suit   = MID(GetResolvedSuitColor(), 0.6f);
	// Skin gets its own base when it exists (subsurface scattering; see M_Skin in build_level.py).
	UMaterialInterface* Skin = nullptr;
	if (UMaterialInterface* SkinBase = SkinMaterial.LoadSynchronous())
	{
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(SkinBase, this);
		M->SetVectorParameterValue(TEXT("Color"), ResolveSkinColor());
		M->SetScalarParameterValue(TEXT("Roughness"), SkinRoughness);
		M->SetScalarParameterValue(TEXT("Stubble"), ResolveStubble());
		FLinearColor Hair, Eyes;
		ResolveFaceColors(Hair, Eyes);
		M->SetVectorParameterValue(TEXT("HairColor"), Hair);
		M->SetVectorParameterValue(TEXT("EyeColor"), Eyes);
		Skin = M;
	}
	if (!Skin) { Skin = MID(ResolveSkinColor(), SkinRoughness); }   // wet skin: smoother than the old 0.7
	// CapTint is the per-swimmer shade (1,1,1 = the plain team colour): it is what tells two bots in
	// the same kit apart. FLinearColor's operator* is component-wise, alpha included, and both
	// operands carry alpha 1.
	UMaterialInterface* CapCol = MID((bBlackTeam ? BlackTeamCapColor : WhiteTeamCapColor) * CapTint, 0.45f);
	// The whole kit follows the team: White swims in white (suit, headgear, stick), Black in black. The
	// glove keeps a contrasting colour, as CMAS requires it to contrast with the stick.
	UMaterialInterface* StickCol = MID(bBlackTeam ? StickColor : WhiteTeamStickColor, 0.35f);
	UMaterialInterface* GloveCol = MID(GetResolvedGloveColor(), 0.55f);  // contrasting, never orange
	UMaterialInterface* HeadgearCol = MID(bBlackTeam ? BlackTeamHeadgearColor : WhiteTeamHeadgearColor, 0.45f);

	for (UStaticMeshComponent* C : GearMeshes)
	{
		const FString N = C->GetName();
		UMaterialInterface* M = HeadgearCol;     // mask frame, strap, snorkel, ear guards
		if (N.Contains(TEXT("Lens")))            { M = Lens; }
		else if (N.Contains(TEXT("CapEar")))     { M = HeadgearCol; }
		else if (N.Contains(TEXT("Cap")))        { M = CapCol; }
		C->SetMaterial(0, M);
	}
	for (UStaticMeshComponent* C : FinMeshes)
	{
		C->SetMaterial(0, C->GetName().Contains(TEXT("Pocket")) ? Black : FinCol);
	}
	for (UStaticMeshComponent* C : StickMeshes)
	{
		C->SetMaterial(0, StickCol);
	}
	// Skin, suit and glove are sections of the one skinned body, so the whole team kit is four slot
	// assignments; the shirt slot takes the suit colour unless ApplyRefereeKit (below) paints it. The
	// slots can be set before BeginPlay has generated any sections (SetTeam on a deferred spawn).
	// Behind a real mannequin both meshes are hidden.
	if (SkinnedBody)
	{
		SkinnedBody->SetMaterial(static_cast<int32>(ESnkBodySection::Skin), Skin);
		SkinnedBody->SetMaterial(static_cast<int32>(ESnkBodySection::Suit), Suit);
		SkinnedBody->SetMaterial(static_cast<int32>(ESnkBodySection::Glove), GloveCol);
		SkinnedBody->SetMaterial(static_cast<int32>(ESnkBodySection::Top), Suit);
		SkinnedBody->SetVisibility(!bHasSkeletalBody);
	}
	if (HeadSkin)
	{
		HeadSkin->SetMaterial(0, Skin);
		HeadSkin->SetVisibility(!bHasSkeletalBody);
	}
	LastPushedSkinWetness = -1.f;
	// A referee's cap / gloves are re-tinted over the team colours every time (SetTeam re-runs this
	// after BeginPlay); the kit itself is only built once, so the call is idempotent.
	if (bReferee && HasActorBegunPlay()) { ApplyRefereeKit(); }
}

void ASnorkelerCharacter::AttachGearToSkeleton()
{
	// A real mannequin was found: the procedural segments are hidden, so lift the three gear roots
	// back onto GetMesh() and let UpdateGear() park them on the animated head / foot sockets.
	// Gear space (X forward, Y right, Z up) is mesh space yawed +90, exactly as body space is.
	if (!GetMesh()) { return; }
	const FAttachmentTransformRules Rules(EAttachmentRule::KeepRelative, false);
	if (HeadGear)
	{
		HeadGear->AttachToComponent(GetMesh(), Rules);
		HeadGear->SetRelativeRotation(FRotator(0.f, 90.f, 0.f));
		HeadGear->SetRelativeLocation(FVector(0.f, 0.f, 167.f));
	}
	SetFinVisualParent(false);
	if (FootGearL)
	{
		FootGearL->AttachToComponent(GetMesh(), Rules);
		FootGearL->SetRelativeRotation(FRotator(0.f, 90.f, 0.f));
		FootGearL->SetRelativeLocation(FVector(10.f, 0.f, 8.f));
	}
	if (FootGearR)
	{
		FootGearR->AttachToComponent(GetMesh(), Rules);
		FootGearR->SetRelativeRotation(FRotator(0.f, 90.f, 0.f));
		FootGearR->SetRelativeLocation(FVector(-10.f, 0.f, 8.f));
	}
	if (StickRoot)
	{
		// The whole pusher assembly (and with it StickBladeTip, so GetStickPoint keeps working)
		// moves onto the mannequin's right hand. UpdateGear stops applying the grip transform.
		StickRoot->AttachToComponent(GetMesh(), Rules);
		StickRoot->SetRelativeRotation(FRotator(55.f, 0.f, 0.f));
		StickRoot->SetRelativeLocation(FVector(-26.f, 12.f, 84.f));
	}
}

void ASnorkelerCharacter::UpdateGear()
{
	if (bHasSkeletalBody && GetMesh())
	{
		// Keep the gear roots on the animated bones (location only; rotation follows the body tilt).
		if (HeadGear && GetMesh()->DoesSocketExist(TEXT("head")))
		{
			HeadGear->SetRelativeLocation(GetMesh()->GetSocketTransform(TEXT("head"), RTS_Component).GetLocation() + FVector(0.f, 0.f, 8.f));
		}
		if (FootGearL && GetMesh()->DoesSocketExist(TEXT("foot_l")))
		{
			FootGearL->SetRelativeLocation(GetMesh()->GetSocketTransform(TEXT("foot_l"), RTS_Component).GetLocation());
		}
		if (FootGearR && GetMesh()->DoesSocketExist(TEXT("foot_r")))
		{
			FootGearR->SetRelativeLocation(GetMesh()->GetSocketTransform(TEXT("foot_r"), RTS_Component).GetLocation());
		}
	}
	const bool bInWater = GetSwimState() != ESwimState::None;
	for (UStaticMeshComponent* C : FinMeshes) { if (C->IsVisible() != bInWater) C->SetVisibility(bInWater); }

	// Re-apply the grip and the puck anchor every tick so both stay tunable in the details panel
	// while PIE is running. With a mannequin the grip lives on the hand bone instead (see
	// AttachGearToSkeleton), so only the anchor is refreshed.
	// The grip tunables are written for the right hand; a left-hander takes their mirror image (offset Y,
	// yaw and roll negated - the wind-up is a pitch, so it mirrors onto itself).
	LastStickFloorLiftDeg = 0.f;
	if (StickRoot && !bHasSkeletalBody)
	{
		FVector GripOffset = StickGripOffset;
		// While a flick is primed the blade tilts back a few degrees as a wind-up.
		FRotator Grip = StickGripRotation;
		Grip.Pitch += FlickWindupPitch * FlickWindupBlend;
		if (IsLeftHanded()) { GripOffset.Y = -GripOffset.Y; }
		StickRoot->SetRelativeLocationAndRotation(GripOffset, ToHandSide(Grip));
		// With this frame's grip (and wind-up) in place: keep the blade out of the floor. Before the carry
		// anchor below, so the puck follows the stick where it is actually drawn.
		if (bInWater) { KeepStickAboveFloor(); }
	}
	if (StickBladeTip)
	{
		FVector Anchor = StickAnchorOffset;
		if (IsLeftHanded()) { Anchor.Y = -Anchor.Y; }
		StickBladeTip->SetRelativeLocation(Anchor);

		// Carry anchor: the puck rides touching the FRONT of the stick (the side facing the way the
		// swimmer faces) PuckCarryAlongStick along it from the handle centre - about an inch past the
		// glove's edge - pushed out by PuckCarryStandoff so its rim touches the stick. Worked out in
		// world space every tick, so it holds whatever the grip, the flick wind-up or the body pose do
		// to the stick frame, and "front" never depends on the sign conventions of that frame.
		if (StickRoot && bCarryPuckInFrontOfStick)
		{
			const FTransform StickXf = StickRoot->GetComponentTransform();
			const FVector Contact = StickXf.TransformPosition(FVector(PuckCarryAlongStick, 0.f, 0.f));
			FVector Along = StickXf.GetUnitAxis(EAxis::X);
			Along.Z = 0.f;
			FVector Front = FVector::CrossProduct(FVector::UpVector, Along).GetSafeNormal();
			FVector Facing = GetActorForwardVector();
			Facing.Z = 0.f;
			if (FVector::DotProduct(Front, Facing) < 0.f) { Front = -Front; }
			if (!Front.IsNearlyZero())
			{
				StickBladeTip->SetWorldLocation(Contact + Front * PuckCarryStandoff);
			}
		}
	}
	// The pusher is part of the kit, not a pickup: it is carried whenever the player is in the
	// water and stowed on the deck. (The old rule showed it only while a puck was held, which made
	// it pop into existence on contact.)
	// ...except for the pieces the current detail tier has dropped: SetDetailTier owns those, so ask
	// before re-showing or this per-tick rewrite would undo the LOD on the next frame.
	for (UStaticMeshComponent* C : StickMeshes)
	{
		const bool bWant = bInWater && !IsHiddenByDetailTier(C);
		if (C->IsVisible() != bWant) { C->SetVisibility(bWant); }
	}
}

// ---------------------------------------------------------------------------
// Body animation - deterministic, tick-driven, no anim assets.
//
//  - flutter kick while swimming: hips lead, knees follow with a phase lag and a
//    bigger amplitude, ankles/fins trail further still; frequency and amplitude
//    scale with speed and fade to a lazy sway when the swimmer is holding still.
//  - a plain walk cycle with counter-swinging arms on the deck.
//  - stick arm held forward along the body axis and angled at the floor; the
//    other arm trails along the flank and sculls.
//  - head yaws / pitches toward the control rotation, clamped and interpolated,
//    plus a lift off the spine that grows with the prone tilt.
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::UpdateBodyAnimation(float DeltaSeconds)
{
	if (bHasSkeletalBody || !BodyRoot || DeltaSeconds <= 0.f) { return; }

	const ESwimState State = GetSwimState();
	const bool bInWater = (State != ESwimState::None);
	const FVector Vel = GetVelocity();
	const float Speed = Vel.Size();
	const float GroundSpeed = FVector(Vel.X, Vel.Y, 0.f).Size();

	// ---- drive weights ------------------------------------------------------
	SwimBlend = FMath::FInterpTo(SwimBlend, bInWater ? 1.f : 0.f, DeltaSeconds, PoseBlendSpeed);
	KickWeight = FMath::FInterpTo(KickWeight, bInWater ? Ramp01(Speed, KickSpeedMin, KickSpeedFull) : 0.f, DeltaSeconds, KickBlendSpeed);
	WalkWeight = FMath::FInterpTo(WalkWeight, (!bInWater && GroundSpeed > 10.f) ? 1.f : 0.f, DeltaSeconds, ArmInterpSpeed);

	// ---- phases -------------------------------------------------------------
	const float DriveHz = FMath::Lerp(KickFrequencyMin, KickFrequencyMax, Ramp01(Speed, KickSpeedFull, KickSpeedSprint));
	const float KickHz = FMath::Lerp(IdleSwayFrequency, DriveHz, KickWeight);
	const bool bReplaySurfaceTread = (State == ESwimState::Surface && Speed < 45.f);
	if (bReplayPlayback && bReplayHasKickPhase && !bReplaySurfaceTread)
	{
		KickPhase = ReplayKickPhase;
	}
	else
	{
		KickPhase = FMath::Fmod(KickPhase + 2.f * UE_PI * KickHz * DeltaSeconds, 2.f * UE_PI);
	}

	const float WalkHz = FMath::Max(0.35f, GroundSpeed / FMath::Max(WalkStrideLength, 1.f));
	WalkPhase = FMath::Fmod(WalkPhase + 2.f * UE_PI * WalkHz * DeltaSeconds, 2.f * UE_PI);

	// ---- flutter kick -------------------------------------------------------
	const float HipAmp   = FMath::Lerp(IdleSwayAmplitude, KickHipAmplitude, KickWeight);
	const float KneeAmp  = FMath::Lerp(IdleSwayAmplitude * 0.5f, KickKneeAmplitude, KickWeight);
	const float AnkleAmp = FMath::Lerp(IdleSwayAmplitude * 0.5f, KickAnkleAmplitude, KickWeight);

	const float SwimHipL  =  HipAmp * FMath::Sin(KickPhase);
	const float SwimHipR  =  HipAmp * FMath::Sin(KickPhase + UE_PI);
	// A knee only ever bends one way (heel toward the back), hence the -(1 + sin)/2 shaping.
	const float SwimKneeL = -KneeAmp * 0.5f * (1.f + FMath::Sin(KickPhase - KickKneeLag));
	const float SwimKneeR = -KneeAmp * 0.5f * (1.f + FMath::Sin(KickPhase + UE_PI - KickKneeLag));
	const float SwimAnkL  = -SwimPlantarflex + AnkleAmp * FMath::Sin(KickPhase - KickAnkleLag);
	const float SwimAnkR  = -SwimPlantarflex + AnkleAmp * FMath::Sin(KickPhase + UE_PI - KickAnkleLag);

	// ---- walk cycle ---------------------------------------------------------
	const float WL = FMath::Sin(WalkPhase);
	const float WR = FMath::Sin(WalkPhase + UE_PI);
	const float WalkHipLDeg  =  WalkHipAmplitude * WL * WalkWeight;
	const float WalkHipRDeg  =  WalkHipAmplitude * WR * WalkWeight;
	const float WalkKneeLDeg = -WalkKneeAmplitude * FMath::Max(0.f, -WL) * WalkWeight;
	const float WalkKneeRDeg = -WalkKneeAmplitude * FMath::Max(0.f, -WR) * WalkWeight;
	const float WalkAnkLDeg  =  WalkAnkleAmplitude * WL * WalkWeight;
	const float WalkAnkRDeg  =  WalkAnkleAmplitude * WR * WalkWeight;

	// ---- legs: set straight from the (already continuous) blended sines -----
	auto SetPitch = [](USceneComponent* J, float Deg)
	{
		if (J) { J->SetRelativeRotation(FRotator(Deg, 0.f, 0.f)); }
	};
	// ---- waiting / idling surface treading & sculling (per-swimmer phase) ---
	const bool bIdleTreading = (State == ESwimState::Surface && Speed < 45.f);
	const float TargetTreadWeight = bIdleTreading ? (1.f - Ramp01(Speed, 15.f, 45.f)) : 0.f;
	SmoothedTreadWeight = FMath::FInterpTo(SmoothedTreadWeight, TargetTreadWeight, DeltaSeconds, 5.f);
	const float TreadWeight = SmoothedTreadWeight;
	const float TreadHz = 0.72f + 0.22f * FMath::Sin(IdlePhaseOffset * 1.7f);
	if (bReplayPlayback && bReplayHasKickPhase && bIdleTreading)
	{
		IdleTreadPhase = FMath::Fmod(ReplayKickPhase - IdlePhaseOffset + 2.f * UE_PI, 2.f * UE_PI);
	}
	else
	{
		IdleTreadPhase = FMath::Fmod(IdleTreadPhase + 2.f * UE_PI * TreadHz * DeltaSeconds, 2.f * UE_PI);
	}
	const float TP = (bReplayPlayback && bReplayHasKickPhase && bIdleTreading) ? ReplayKickPhase : (IdleTreadPhase + IdlePhaseOffset);
	const float TreadHipL  = (14.f + 24.f * FMath::Sin(TP)) * TreadWeight;
	const float TreadHipR  = (14.f + 24.f * FMath::Sin(TP + UE_PI * 0.95f)) * TreadWeight;
	const float TreadKneeL = -36.f * (0.5f + 0.5f * FMath::Sin(TP - 0.85f)) * TreadWeight;
	const float TreadKneeR = -36.f * (0.5f + 0.5f * FMath::Sin(TP + UE_PI * 0.95f - 0.85f)) * TreadWeight;
	const float TreadAnkL  = 16.f * FMath::Sin(TP - 1.5f) * TreadWeight;
	const float TreadAnkR  = 16.f * FMath::Sin(TP + UE_PI * 0.95f - 1.5f) * TreadWeight;

	SetPitch(JointHipL,  FMath::Lerp(WalkHipLDeg,  SwimHipL + TreadHipL,  SwimBlend));
	SetPitch(JointHipR,  FMath::Lerp(WalkHipRDeg,  SwimHipR + TreadHipR,  SwimBlend));
	SetPitch(JointKneeL, FMath::Lerp(WalkKneeLDeg, SwimKneeL + TreadKneeL, SwimBlend));
	SetPitch(JointKneeR, FMath::Lerp(WalkKneeRDeg, SwimKneeR + TreadKneeR, SwimBlend));
	SetPitch(FootGearL,  FMath::Lerp(WalkAnkLDeg,  SwimAnkL + TreadAnkL,  SwimBlend));
	SetPitch(FootGearR,  FMath::Lerp(WalkAnkRDeg,  SwimAnkR + TreadAnkR,  SwimBlend));

	// ---- fin blade flex (cached pointers, proximal + lagging distal tip, more at speed) ---
	if (CachedFinBladeBL || CachedFinBladeBR)
	{
		const float SpeedFlex = Ramp01(Speed, 30.f, 260.f);
		const float FlexScale = SwimBlend * (0.25f * TreadWeight + (0.40f + 0.85f * SpeedFlex) * KickWeight) * (1.f - 0.70f * CurrentLegTuck);
		const float ProxAmp = 9.f * FlexScale;
		const float DistAmp = 12.f * FlexScale;
		const float PhaseL = bIdleTreading ? TP : (KickPhase - KickAnkleLag);
		const float PhaseR = bIdleTreading ? (TP + UE_PI * 0.92f) : (KickPhase + UE_PI - KickAnkleLag);
		if (CachedFinBladeAL) { CachedFinBladeAL->SetRelativeRotation(FRotator(ProxAmp * FMath::Sin(PhaseL - 0.45f), 0.f, 0.f)); }
		if (CachedFinBladeAR) { CachedFinBladeAR->SetRelativeRotation(FRotator(ProxAmp * FMath::Sin(PhaseR - 0.45f), 0.f, 0.f)); }
		if (CachedFinBladeBL) { CachedFinBladeBL->SetRelativeRotation(FRotator(DistAmp * FMath::Sin(PhaseL - 0.95f), 0.f, 0.f)); }
		if (CachedFinBladeBR) { CachedFinBladeBR->SetRelativeRotation(FRotator(DistAmp * FMath::Sin(PhaseR - 0.95f), 0.f, 0.f)); }
	}

	// ---- arms ---------------------------------------------------------------
	const float Scull = SwimTrailArmScull * FMath::Sin(KickPhase * 0.5f) * KickWeight
		+ (18.f + 22.f * FMath::Sin(TP * 0.85f + 0.6f)) * TreadWeight;
	const float TreadScullRoll = (16.f + 24.f * FMath::Cos(TP * 0.85f)) * TreadWeight;
	// Stick arm. Underwater it is held forward toward the tile (SwimStickArmPitch). At the surface that
	// same pitch pointed the arm up and out of the water - a floating swimmer is nearly upright
	// (SurfaceIdleTilt 22) - so there the arm hangs DOWN into the water instead. With the tilt about
	// the body's right axis, the arm's world direction depends only on (pitch - tilt): pitch == tilt
	// points straight down, and SurfaceStickArmForwardAngle tips it that far forward of vertical,
	// whatever the surface tilt is doing. PoseStickShoulder's interp blends the change of state.
	const float StickArmPitch = (GetSwimState() == ESwimState::Surface)
		? CurrentTilt + SurfaceStickArmForwardAngle + 6.f * FMath::Sin(TP * 0.75f + 1.4f) * TreadWeight
		: SwimStickArmPitch;
	// Every arm pose below is in the right-handed frame the tunables are written in (stick arm = the
	// right arm's values, free arm = the left's); ToHandSide mirrors them onto the other arms for a
	// left-hander when they are written to the joints.
	const bool bLeftHand = IsLeftHanded();
	const FRotator SwimStickShoulder(StickArmPitch, 0.f, SwimStickArmRoll - TreadScullRoll * 0.55f);
	const FRotator SwimFreeShoulder(SwimTrailArmPitch + Scull, 0.f, SwimTrailArmRoll + TreadScullRoll);
	const FRotator SwimStickElbow(SwimStickElbowBend, 0.f, 0.f);
	const FRotator SwimFreeElbow(SwimTrailElbowBend + (26.f + 18.f * FMath::Sin(TP * 0.85f)) * TreadWeight, 0.f, 0.f);

	// On the deck the arms counter-swing the legs: each arm with the opposite leg. The swing phase
	// belongs to the physical arm (WL is the left leg's), so a left-hander's stick arm - the left arm -
	// swings with the right leg.
	const float StickArmSwing = bLeftHand ? WR : WL;
	const float FreeArmSwing = bLeftHand ? WL : WR;
	const FRotator WalkStickShoulder(WalkArmAmplitude * StickArmSwing * WalkWeight, 0.f, -7.f);
	const FRotator WalkFreeShoulder(WalkArmAmplitude * FreeArmSwing * WalkWeight, 0.f, 7.f);
	const FRotator WalkStickElbow(12.f * WalkWeight, 0.f, 0.f);
	const FRotator WalkFreeElbow(12.f * WalkWeight, 0.f, 0.f);

	PoseStickShoulder = FMath::RInterpTo(PoseStickShoulder, BlendRot(WalkStickShoulder, SwimStickShoulder, SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseFreeShoulder  = FMath::RInterpTo(PoseFreeShoulder,  BlendRot(WalkFreeShoulder,  SwimFreeShoulder,  SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseStickElbow    = FMath::RInterpTo(PoseStickElbow,    BlendRot(WalkStickElbow,    SwimStickElbow,    SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseFreeElbow     = FMath::RInterpTo(PoseFreeElbow,     BlendRot(WalkFreeElbow,     SwimFreeElbow,     SwimBlend), DeltaSeconds, ArmInterpSpeed);

	// ---- stick-button reach -------------------------------------------------
	// A quick sine pulse out and back on every stick press (StartStickReach), layered on top of the
	// interpolated pose so ArmInterpSpeed cannot smear it: the shoulder swings toward straight along
	// the body, pushes toward the head and the elbow straightens. Water only - on the deck the stick
	// is stowed.
	StickReachAge += DeltaSeconds;
	float ReachWeight = 0.f;
	if (bReplayPlayback)
	{
		ReachWeight = FMath::Clamp(ReplayReachWeight, 0.f, 1.f) * SwimBlend;
	}
	else if (StickReachSeconds > UE_KINDA_SMALL_NUMBER && StickReachAge < StickReachSeconds)
	{
		ReachWeight = FMath::Sin(UE_PI * StickReachAge / StickReachSeconds) * SwimBlend;
	}

	USceneComponent* StickShoulderJoint = nullptr;
	USceneComponent* StickElbowJoint = nullptr;
	USceneComponent* StickHandJoint = nullptr;
	USceneComponent* FreeShoulderJoint = nullptr;
	USceneComponent* FreeElbowJoint = nullptr;
	USceneComponent* FreeHandJoint = nullptr;
	GetArmJoints(true, StickShoulderJoint, StickElbowJoint, StickHandJoint);
	GetArmJoints(false, FreeShoulderJoint, FreeElbowJoint, FreeHandJoint);
	// (0, +/-19, 0) is where BuildBody hangs the shoulders off the chest.
	const float StickShoulderY = bLeftHand ? -19.f : 19.f;

	if (StickShoulderJoint)
	{
		FRotator ReachShoulder = PoseStickShoulder;
		ReachShoulder.Pitch += StickReachShoulderPitch * ReachWeight;
		StickShoulderJoint->SetRelativeRotation(ToHandSide(ReachShoulder));
		StickShoulderJoint->SetRelativeLocation(FVector(0.f, StickShoulderY, StickReachShrug * ReachWeight));
	}
	if (FreeShoulderJoint)
	{
		FreeShoulderJoint->SetRelativeRotation(ToHandSide(PoseFreeShoulder));
		// Rewritten every tick as well, so switching hands mid-reach cannot leave a shrug behind.
		FreeShoulderJoint->SetRelativeLocation(FVector(0.f, -StickShoulderY, 0.f));
	}
	if (StickElbowJoint)
	{
		FRotator ReachElbow = PoseStickElbow;
		ReachElbow.Pitch *= (1.f - ReachWeight);
		StickElbowJoint->SetRelativeRotation(ToHandSide(ReachElbow));
	}
	if (FreeElbowJoint) { FreeElbowJoint->SetRelativeRotation(ToHandSide(PoseFreeElbow)); }

	// ---- glove floor contact ------------------------------------------------
	// At the bottom and nearly stationary the free hand (the left, or the right for a left-hander) goes down onto the tile: in this
	// sport the glove is a load-bearing contact used to brake, pivot and prop, not just a
	// manipulator. Purely visual - movement is untouched.
	const bool bPlanting = IsAtPoolBottom() && GroundSpeed < GloveFloorContactSpeed;
	GlovePlantWeight = FMath::FInterpTo(GlovePlantWeight, bPlanting ? 1.f : 0.f, DeltaSeconds, GloveFloorContactBlendSpeed);
	if (GlovePlantWeight > UE_KINDA_SMALL_NUMBER && FreeShoulderJoint && FreeElbowJoint)
	{
		// One-DOF servo on the shoulder pitch. Prone, body +X points straight at the floor, so more
		// pitch lowers the hand; reading back last frame's hand height keeps this independent of the
		// body tilt, the arm lengths and the elbow bend, and the clamp stops it ever winding up. Pitch
		// mirrors onto itself, so the same servo drives either free arm.
		if (FreeHandJoint && SnorkelerMovement && SnorkelerMovement->bHasWater)
		{
			const float TargetHandZ = static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z) + GloveFloorClearance + GloveFloorPalmDrop;
			const float Err = static_cast<float>(FreeHandJoint->GetComponentLocation().Z) - TargetHandZ;
			GlovePlantPitchAdj = FMath::Clamp(GlovePlantPitchAdj + Err * GloveFloorServoGain * DeltaSeconds,
				-GloveFloorPitchAdjMax, GloveFloorPitchAdjMax);
		}
		const FRotator PlantShoulder(GloveFloorArmPitch + GlovePlantPitchAdj, 0.f, GloveFloorArmRoll);
		const FRotator PlantElbow(GloveFloorElbowBend, 0.f, 0.f);
		PoseFreeShoulder = BlendRot(PoseFreeShoulder, PlantShoulder, GlovePlantWeight);
		PoseFreeElbow    = BlendRot(PoseFreeElbow,    PlantElbow,    GlovePlantWeight);
		FreeShoulderJoint->SetRelativeRotation(ToHandSide(PoseFreeShoulder));
		FreeElbowJoint->SetRelativeRotation(ToHandSide(PoseFreeElbow));
	}
	else
	{
		GlovePlantPitchAdj = FMath::FInterpTo(GlovePlantPitchAdj, 0.f, DeltaSeconds, 3.f);
	}

	// ---- wrists -------------------------------------------------------------
	// Pronation about the forearm axis (the hand joint's own Z). The stick wrist turns its palm
	// toward the floor so the blade stands upright and reaches forward across the midline; the free
	// wrist only rotates while it is planted, so its palm meets the tile flat.
	PoseStickWrist = FMath::RInterpTo(PoseStickWrist, BlendRot(FRotator::ZeroRotator, SwimStickWristRotation, SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseFreeWrist  = FMath::RInterpTo(PoseFreeWrist,  BlendRot(FRotator::ZeroRotator, GloveFloorWristRotation, GlovePlantWeight), DeltaSeconds, ArmInterpSpeed);
	if (StickHandJoint) { StickHandJoint->SetRelativeRotation(ToHandSide(PoseStickWrist)); }
	if (FreeHandJoint)  { FreeHandJoint->SetRelativeRotation(ToHandSide(PoseFreeWrist)); }

	// ---- head look-at -------------------------------------------------------
	// BodyRoot's orientation relative to the ACTOR is exactly the prone tilt: GetMesh() carries
	// (Tilt * yaw-90) and BodyRoot adds yaw+90, so the two yaws cancel. Conjugating the clamped
	// actor-space look delta by that tilt gives the head's local rotation, which behaves correctly
	// at every tilt: standing it is a plain yaw/pitch, prone it becomes a roll about the spine
	// (exactly how a face-down swimmer turns to look sideways) plus a pitch about the right axis.
	FRotator LookDelta = FRotator::ZeroRotator;
	if (Controller)
	{
		LookDelta = (GetControlRotation() - GetActorRotation()).GetNormalized();
	}
	const float LookYaw   = FMath::Clamp(static_cast<float>(LookDelta.Yaw),   -HeadYawLimit,   HeadYawLimit);
	const float LookPitch = FMath::Clamp(static_cast<float>(LookDelta.Pitch), -HeadPitchLimit, HeadPitchLimit);

	const FQuat TiltQuat(FVector::RightVector, FMath::DegreesToRadians(CurrentTilt));
	const FQuat DeltaQuat = FRotator(LookPitch, LookYaw, 0.f).Quaternion();
	// Lift off the spine grows with the tilt so a prone swimmer looks ahead rather than at the floor.
	const float ProneAlpha = FMath::Clamp(CurrentTilt / 90.f, 0.f, 1.f);
	const FQuat LiftQuat = FRotator(HeadProneLift * ProneAlpha, 0.f, 0.f).Quaternion();

	const FQuat TargetHead = (TiltQuat.Inverse() * DeltaQuat * TiltQuat) * LiftQuat;
	const float HeadAlpha = FMath::Clamp(DeltaSeconds * HeadInterpSpeed, 0.f, 1.f);
	PoseHead = FQuat::Slerp(PoseHead, TargetHead, HeadAlpha).GetNormalized();

	// Split the turn between neck and skull. Both halves are slerps of the same quaternion, so they
	// share an axis and compose back to exactly PoseHead.
	const float NeckShare = FMath::Clamp(HeadNeckShare, 0.f, 1.f);
	if (JointNeck) { JointNeck->SetRelativeRotation(FQuat::Slerp(FQuat::Identity, PoseHead, NeckShare).GetNormalized()); }
	if (HeadGear)  { HeadGear->SetRelativeRotation(FQuat::Slerp(FQuat::Identity, PoseHead, 1.f - NeckShare).GetNormalized()); }
}

// ---------------------------------------------------------------------------
// Assets
// ---------------------------------------------------------------------------
namespace
{
	template <typename T>
	T* TryLoadFirst(const TArray<FString>& Paths)
	{
		for (const FString& P : Paths)
		{
			if (T* Obj = Cast<T>(StaticLoadObject(T::StaticClass(), nullptr, *P, nullptr, LOAD_NoWarn | LOAD_Quiet)))
			{
				return Obj;
			}
		}
		return nullptr;
	}

	FAssetData FindAssetByName(const FTopLevelAssetPath& ClassPath, const FName& AssetName)
	{
		FAssetRegistryModule& ARM = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry");
		FARFilter Filter;
		Filter.ClassPaths.Add(ClassPath);
		Filter.bRecursiveClasses = true;
		Filter.PackagePaths.Add(TEXT("/Game"));
		Filter.bRecursivePaths = true;
		TArray<FAssetData> Found;
		ARM.Get().GetAssets(Filter, Found);
		for (const FAssetData& A : Found)
		{
			if (A.AssetName == AssetName) { return A; }
		}
		return FAssetData();
	}
}

void ASnorkelerCharacter::ResolveBodyAssets()
{
	USkeletalMesh* BodySkel = BodyMesh.LoadSynchronous();
	if (!BodySkel)
	{
		BodySkel = TryLoadFirst<USkeletalMesh>({
			TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny.SKM_Manny"),
			TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"),
			TEXT("/Game/Characters/Mannequins/Meshes/SKM_Quinn.SKM_Quinn"),
		});
	}
	if (!BodySkel)
	{
		for (const TCHAR* Name : { TEXT("SKM_Manny"), TEXT("SKM_Manny_Simple"), TEXT("SKM_Quinn"), TEXT("SKM_Quinn_Simple") })
		{
			const FAssetData A = FindAssetByName(USkeletalMesh::StaticClass()->GetClassPathName(), FName(Name));
			if (A.IsValid()) { BodySkel = Cast<USkeletalMesh>(A.GetAsset()); if (BodySkel) break; }
		}
	}
	bHasSkeletalBody = (BodySkel != nullptr);
	if (BodySkel)
	{
		GetMesh()->SetSkeletalMesh(BodySkel);
		UE_LOG(LogSnorkeler, Log, TEXT("Snorkeler body mesh: %s"), *BodySkel->GetPathName());
	}
	else
	{
		UE_LOG(LogSnorkeler, Log, TEXT("No mannequin mesh found; using the procedural underwater-hockey body."));
	}
	if (bHasSkeletalBody)
	{
		AttachGearToSkeleton();
	}

	UClass* AnimClass = BodyAnimClass.LoadSynchronous();
	if (!AnimClass)
	{
		AnimClass = TryLoadFirst<UClass>({
			TEXT("/Game/Characters/Mannequins/Animations/ABP_Manny.ABP_Manny_C"),
			TEXT("/Game/Characters/Mannequins/Anims/ABP_Manny.ABP_Manny_C"),
			TEXT("/Game/Characters/Mannequins/Animations/ABP_Quinn.ABP_Quinn_C"),
			TEXT("/Game/Characters/Mannequins/Anims/ABP_Quinn.ABP_Quinn_C"),
		});
	}
	if (!AnimClass)
	{
		for (const TCHAR* Name : { TEXT("ABP_Manny"), TEXT("ABP_Quinn"), TEXT("ABP_Manny_C"), TEXT("ABP_Quinn_C") })
		{
			FAssetData A = FindAssetByName(UAnimBlueprint::StaticClass()->GetClassPathName(), FName(Name));
			if (A.IsValid())
			{
				if (UAnimBlueprint* ABP = Cast<UAnimBlueprint>(A.GetAsset())) { AnimClass = ABP->GeneratedClass; }
			}
			if (!AnimClass)
			{
				A = FindAssetByName(UAnimBlueprintGeneratedClass::StaticClass()->GetClassPathName(), FName(Name));
				if (A.IsValid()) { AnimClass = Cast<UClass>(A.GetAsset()); }
			}
			if (AnimClass) break;
		}
	}
	if (AnimClass && BodySkel)
	{
		GetMesh()->SetAnimInstanceClass(AnimClass);
		UE_LOG(LogSnorkeler, Log, TEXT("Snorkeler anim class: %s"), *AnimClass->GetPathName());
	}
}

void ASnorkelerCharacter::FindPoolAndRegisterWater()
{
	if (!SnorkelerMovement) { return; }
	// First pool only. Not a for-with-return: clang (Android and Apple) errors on a loop whose
	// increment can never run (-Werror,-Wunreachable-code-loop-increment), which breaks the
	// Android and iOS builds.
	if (TActorIterator<AOlympicPoolActor> It(GetWorld()); It)
	{
		SnorkelerMovement->SetWaterBounds(It->GetWaterBounds());
		UE_LOG(LogSnorkeler, Log, TEXT("Registered pool water bounds: %s"), *It->GetWaterBounds().ToString());
		return;
	}
	UE_LOG(LogSnorkeler, Warning, TEXT("No OlympicPoolActor in level; swimming disabled."));
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::BuildInputAssets()
{
	if (MappingContext) { return; }

	MappingContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Snorkeler"));

	MoveAction = NewObject<UInputAction>(this, TEXT("IA_Move"));
	MoveAction->ValueType = EInputActionValueType::Axis2D;

	LookAction = NewObject<UInputAction>(this, TEXT("IA_Look"));
	LookAction->ValueType = EInputActionValueType::Axis2D;

	DescendAction = NewObject<UInputAction>(this, TEXT("IA_Descend"));
	DescendAction->ValueType = EInputActionValueType::Boolean;

	AscendAction = NewObject<UInputAction>(this, TEXT("IA_Ascend"));
	AscendAction->ValueType = EInputActionValueType::Boolean;

	SprintAction = NewObject<UInputAction>(this, TEXT("IA_Sprint"));
	SprintAction->ValueType = EInputActionValueType::Boolean;

	ToggleViewAction = NewObject<UInputAction>(this, TEXT("IA_ToggleView"));
	ToggleViewAction->ValueType = EInputActionValueType::Boolean;

	StickAction = NewObject<UInputAction>(this, TEXT("IA_Stick"));
	StickAction->ValueType = EInputActionValueType::Boolean;

	auto MakeSwizzle = [this]() { return NewObject<UInputModifierSwizzleAxis>(this); }; // default YXZ
	auto MakeNegate = [this](bool bX, bool bY, bool bZ)
	{
		UInputModifierNegate* N = NewObject<UInputModifierNegate>(this);
		N->bX = bX; N->bY = bY; N->bZ = bZ;
		return N;
	};

	// WASD -> (X = right, Y = forward)
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::W); M.Modifiers.Add(MakeSwizzle()); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::S); M.Modifiers.Add(MakeNegate(true, true, true)); M.Modifiers.Add(MakeSwizzle()); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::A); M.Modifiers.Add(MakeNegate(true, true, true)); }
	{ MappingContext->MapKey(MoveAction, EKeys::D); }
	// Gamepad left stick, for free.
	{ MappingContext->MapKey(MoveAction, EKeys::Gamepad_Left2D); }

	// Mouse look (invert Y so pushing the mouse forward looks up).
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(LookAction, EKeys::Mouse2D); M.Modifiers.Add(MakeNegate(false, true, false)); }
	// Right stick: the same sense as the mouse (stick up looks up, so Y is negated like Mouse2D), and a
	// RATE rather than a per-frame delta. Unscaled it turned the view by one mouse-unit per FRAME, i.e.
	// twice as fast at 120 Hz as at 60 Hz; ScaleByDeltaTime x 60 keeps the old 60 Hz speed at any rate.
	{
		FEnhancedActionKeyMapping& M = MappingContext->MapKey(LookAction, EKeys::Gamepad_Right2D);
		M.Modifiers.Add(MakeNegate(false, true, false));
		M.Modifiers.Add(NewObject<UInputModifierScaleByDeltaTime>(this));
		UInputModifierScalar* PerSecond = NewObject<UInputModifierScalar>(this);
		PerSecond->Scalar = FVector(60.0, 60.0, 1.0);
		M.Modifiers.Add(PerSecond);
	}

	// Space = jump on the deck / hold to descend in the water; Left Ctrl = hold to rise.
	MappingContext->MapKey(DescendAction, EKeys::SpaceBar);
	MappingContext->MapKey(DescendAction, EKeys::Gamepad_FaceButton_Bottom);
	MappingContext->MapKey(AscendAction, EKeys::LeftControl);
	MappingContext->MapKey(AscendAction, EKeys::Gamepad_FaceButton_Right);
	MappingContext->MapKey(SprintAction, EKeys::LeftShift);
	MappingContext->MapKey(SprintAction, EKeys::Gamepad_LeftShoulder);
	// Tab (or clicking the right stick) swaps third person <-> the mask view.
	MappingContext->MapKey(ToggleViewAction, EKeys::Tab);
	MappingContext->MapKey(ToggleViewAction, EKeys::Gamepad_RightThumbstick);
	// Left mouse button (or the right trigger): click = bump the puck 24 in, hold FlickHoldTime
	// and release = flick it 4 ft. The trigger is an analog key; Enhanced Input's default Down
	// trigger actuates at 0.5, so a resting trigger cannot fire it.
	MappingContext->MapKey(StickAction, EKeys::LeftMouseButton);
	MappingContext->MapKey(StickAction, EKeys::Gamepad_RightTrigger);
}

void ASnorkelerCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	BuildInputAssets();

	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (ULocalPlayer* LP = PC->GetLocalPlayer())
		{
			if (UEnhancedInputLocalPlayerSubsystem* Sub = LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
			{
				Sub->AddMappingContext(MappingContext, 0);
			}
		}
		if (PC->PlayerCameraManager)
		{
			PC->PlayerCameraManager->ViewPitchMin = -85.f;
			PC->PlayerCameraManager->ViewPitchMax = 85.f;
		}
	}

	if (UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		EIC->BindAction(MoveAction, ETriggerEvent::Triggered, this, &ASnorkelerCharacter::Input_Move);
		EIC->BindAction(LookAction, ETriggerEvent::Triggered, this, &ASnorkelerCharacter::Input_Look);
		// Started fires on the press, Triggered every frame the key stays down (so entering the
		// water with Space already held starts the descent), Completed/Canceled on the release.
		EIC->BindAction(DescendAction, ETriggerEvent::Started, this, &ASnorkelerCharacter::Input_DescendStarted);
		EIC->BindAction(DescendAction, ETriggerEvent::Triggered, this, &ASnorkelerCharacter::Input_DescendTriggered);
		EIC->BindAction(DescendAction, ETriggerEvent::Completed, this, &ASnorkelerCharacter::Input_DescendCompleted);
		EIC->BindAction(DescendAction, ETriggerEvent::Canceled, this, &ASnorkelerCharacter::Input_DescendCompleted);
		EIC->BindAction(AscendAction, ETriggerEvent::Started, this, &ASnorkelerCharacter::Input_AscendStarted);
		EIC->BindAction(AscendAction, ETriggerEvent::Triggered, this, &ASnorkelerCharacter::Input_AscendTriggered);
		EIC->BindAction(AscendAction, ETriggerEvent::Completed, this, &ASnorkelerCharacter::Input_AscendCompleted);
		EIC->BindAction(AscendAction, ETriggerEvent::Canceled, this, &ASnorkelerCharacter::Input_AscendCompleted);
		EIC->BindAction(SprintAction, ETriggerEvent::Started, this, &ASnorkelerCharacter::Input_SprintStart);
		// Also while held: SetAutoPilot clears bSprinting at the buzzer, and a Shift (or a touch stick at the
		// rim) held across it never fires Started again. Same idea as the Descend / Ascend Triggered bindings.
		EIC->BindAction(SprintAction, ETriggerEvent::Triggered, this, &ASnorkelerCharacter::Input_SprintStart);
		EIC->BindAction(SprintAction, ETriggerEvent::Completed, this, &ASnorkelerCharacter::Input_SprintEnd);
		EIC->BindAction(ToggleViewAction, ETriggerEvent::Started, this, &ASnorkelerCharacter::ToggleCameraView);
		// Stick: Started arms the hold clock, Triggered keeps the flag alive, Completed/Canceled
		// decide bump vs flick from how long it was down.
		EIC->BindAction(StickAction, ETriggerEvent::Started, this, &ASnorkelerCharacter::Input_StickStarted);
		EIC->BindAction(StickAction, ETriggerEvent::Triggered, this, &ASnorkelerCharacter::Input_StickTriggered);
		EIC->BindAction(StickAction, ETriggerEvent::Completed, this, &ASnorkelerCharacter::Input_StickCompleted);
		EIC->BindAction(StickAction, ETriggerEvent::Canceled, this, &ASnorkelerCharacter::Input_StickCompleted);
	}
	else
	{
		UE_LOG(LogSnorkeler, Error, TEXT("EnhancedInputComponent missing - check DefaultInput.ini DefaultInputComponentClass."));
	}
}

void ASnorkelerCharacter::Input_Move(const FInputActionValue& Value)
{
	const FVector2D Axis = Value.Get<FVector2D>();
	if (!Controller) { return; }
	if (bAutoPilot) { return; }   // dead ball: the pawn is swimming itself back to the wall

	const FRotator ControlRot = Controller->GetControlRotation();
	const FRotator YawRot(0.f, ControlRot.Yaw, 0.f);
	const FVector Right = FRotationMatrix(YawRot).GetUnitAxis(EAxis::Y);

	FVector Forward;
	const ESwimState Swim = GetSwimState();
	const bool bLookToSwim = SnorkelerMovement && SnorkelerMovement->bLookDrivesVertical;
	if (Swim == ESwimState::Underwater || (Swim == ESwimState::Surface && bLookToSwim))
	{
		// Full 3D. PhysSwim keeps the vertical part only under look-to-swim (first person); otherwise
		// the held DIVE / RISE own depth. At the surface the pitch is what triggers a look-dive.
		Forward = ControlRot.Vector();
	}
	else
	{
		Forward = FRotationMatrix(YawRot).GetUnitAxis(EAxis::X);
	}
	AddMovementInput(Forward, Axis.Y);
	AddMovementInput(Right, Axis.X);
}

void ASnorkelerCharacter::Input_Look(const FInputActionValue& Value)
{
	const FVector2D Axis = Value.Get<FVector2D>();
	AddControllerYawInput(Axis.X);
	AddControllerPitchInput(Axis.Y);
}

// Space. On the deck it is still the jump key; in the water it is held to descend - the first
// frame of the hold at the surface duck-dives, and PhysSwim keeps sinking while it is down.
void ASnorkelerCharacter::Input_DescendStarted()
{
	if (!SnorkelerMovement) { return; }
	if (bAutoPilot) { return; }
	if (SnorkelerMovement->IsSwimmingCustom())
	{
		SnorkelerMovement->SetDescendHeld(true);
	}
	else
	{
		Jump();
	}
}

void ASnorkelerCharacter::Input_DescendTriggered()
{
	// Held. Also covers jumping in off the deck with Space still down: as soon as the swim
	// state turns on, the hold becomes a descend without the player re-pressing anything.
	if (bAutoPilot) { return; }
	if (SnorkelerMovement && SnorkelerMovement->IsSwimmingCustom())
	{
		SnorkelerMovement->SetDescendHeld(true);
	}
}

void ASnorkelerCharacter::Input_DescendCompleted()
{
	StopJumping();
	if (SnorkelerMovement) { SnorkelerMovement->SetDescendHeld(false); }
}

// Left Ctrl: hold to rise. Does nothing on the deck.
void ASnorkelerCharacter::Input_AscendStarted()
{
	if (bAutoPilot) { return; }
	if (SnorkelerMovement && SnorkelerMovement->IsSwimmingCustom()) { SnorkelerMovement->SetAscendHeld(true); }
}

void ASnorkelerCharacter::Input_AscendTriggered()
{
	if (bAutoPilot) { return; }
	if (SnorkelerMovement && SnorkelerMovement->IsSwimmingCustom()) { SnorkelerMovement->SetAscendHeld(true); }
}

void ASnorkelerCharacter::Input_AscendCompleted()
{
	// The auto-pilot owns the ascend while it is on; a release must not cut its held rise short.
	if (bAutoPilot) { return; }
	if (SnorkelerMovement) { SnorkelerMovement->SetAscendHeld(false); }
}

void ASnorkelerCharacter::Input_SprintStart() { if (SnorkelerMovement && !bAutoPilot) SnorkelerMovement->bSprinting = true; }
void ASnorkelerCharacter::Input_SprintEnd()   { if (SnorkelerMovement && !bAutoPilot) SnorkelerMovement->bSprinting = false; }

// Left mouse button / right trigger / touch STICK. A tap (released within FlickTapMaxSeconds)
// bumps the puck along the view direction; holding past the tap window builds flick power (HUD
// FLICK n% marker + a growing wind-up on the blade) up to full at FlickHoldTime (1 s), and the
// release flicks with that power. With no puck on the stick, or off the bottom, it does nothing
// but the arm reach.
float ASnorkelerCharacter::GetFlickPower() const
{
	const float Held = StickHeldSeconds();
	const float Tap = FMath::Max(0.f, FlickTapMaxSeconds);
	if (Held <= Tap) { return 0.f; }
	const float Span = FMath::Max(KINDA_SMALL_NUMBER, FlickHoldTime - Tap);
	const float Ramp = FMath::Clamp((Held - Tap) / Span, 0.f, 1.f);
	return FMath::Lerp(FMath::Clamp(FlickMinPower, 0.f, 1.f), 1.f, Ramp);
}

float ASnorkelerCharacter::StickHeldSeconds() const
{
	if (!bStickHeld) { return 0.f; }
	const UWorld* World = GetWorld();
	if (!World) { return 0.f; }
	// GetTimeSeconds() is a double; only the difference is narrowed.
	return static_cast<float>(World->GetTimeSeconds() - StickPressTime);
}

void ASnorkelerCharacter::Input_StickStarted()
{
	// Dead ball: the stick does nothing until the buzzer.
	if (bAutoPilot) { return; }

	// Subbed off (docs/substitutions.md): the stick button is CALL SUB and does nothing else. The press is
	// spent, so its release cannot bump anything either.
	if (!IsActivePlayer())
	{
		bStickHeld = false;
		bFlickPrimed = false;
		bStickPressConsumed = true;
		if (UWorld* World = GetWorld())
		{
			if (ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
			{
				GM->RequestSubReturn(this);
			}
		}
		return;
	}

	// Every press throws the stick arm out, steal or not, so players can see what the button does.
	StartStickReach();

	// Pressing the stick button next to a puck somebody else is carrying is a STEAL, and that is all
	// this press does: bStickHeld stays false, so the release is not read as a bump or a flick on the
	// puck we have just taken. With nothing to steal this is the unchanged bump/flick path.
	if (!CarriedPuck.IsValid() && TryStealPuck())
	{
		bStickHeld = false;
		bFlickPrimed = false;
		bStickPressConsumed = true;
		return;
	}

	bStickPressConsumed = false;
	bStickHeld = true;
	bFlickPrimed = false;
	StickPressTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
}

void ASnorkelerCharacter::Input_StickTriggered()
{
	// Held. The priming clock lives in UpdatePuckInteraction; this only keeps the flag alive if a
	// Started was ever missed (entering the water with the button already down). A press that has
	// already been spent on a steal stays spent until it is released.
	if (bAutoPilot || bStickPressConsumed) { return; }
	if (!bStickHeld)
	{
		// The hold starts now. StickPressTime still holds the LAST press's stamp, so without this a
		// button carried across the buzzer (or into the water) read as held for that whole gap and
		// primed a full-power flick on the first frame.
		bStickHeld = true;
		bFlickPrimed = false;
		StickPressTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	}
}

void ASnorkelerCharacter::Input_StickCompleted()
{
	if (bAutoPilot)
	{
		// A press that started before the goal (or during the dead ball) is simply dropped.
		bStickPressConsumed = false;
		bStickHeld = false;
		bFlickPrimed = false;
		return;
	}
	if (bStickPressConsumed)
	{
		// This press stole a puck; releasing it must not also bump the puck we just won.
		bStickPressConsumed = false;
		bStickHeld = false;
		bFlickPrimed = false;
		return;
	}
	if (!bStickHeld)
	{
		bFlickPrimed = false;
		return;
	}
	// Tap = bump; anything held past the tap window is a flick at the power the hold built up.
	const bool bFlickIt = StickHeldSeconds() > FlickTapMaxSeconds;
	const float Power = GetFlickPower();   // read before bStickHeld clears the hold clock
	bStickHeld = false;
	bFlickPrimed = false;
	ReleasePuckWithStick(bFlickIt, bFlickIt ? Power : 1.f);
}

void ASnorkelerCharacter::ReleasePuckWithStick(bool bFlickIt, float FlickPower)
{
	ReleasePuckWithStickRange(bFlickIt, -1.f, FlickPower);
}

void ASnorkelerCharacter::ReleasePuckWithStickRange(bool bFlickIt, float WantedRange, float FlickPower)
{
	ReleasePuckWithStickAlong(bFlickIt, WantedRange, FVector::ZeroVector, FlickPower);
}

void ASnorkelerCharacter::ReleasePuckWithStickAlong(bool bFlickIt, float WantedRange, const FVector& AimDirection,
	float FlickPower)
{
	APuckActor* Held = CarriedPuck.Get();
	if (!Held || !IsAtPoolBottom())
	{
		return;   // swinging at open water: no-op
	}

	FVector Dir = AimDirection;
	Dir.Z = 0.0;
	Dir = Dir.GetSafeNormal();
	if (Dir.IsNearlyZero()) { Dir = GetStickPushDirection(); }
	// The puck is a shared actor, so its own BumpDistance / FlickDistance are only fallbacks: how
	// far this shot goes belongs to whoever is holding the stick, and is passed explicitly here.
	// A WantedRange >= 0 (an aimed pass) shortens it, never lengthens it.
	if (bFlickIt)
	{
		const float FullRange = (Skills.FlickDistance > 0.f) ? Skills.FlickDistance : Held->FlickDistance;
		// Held power scales the shot: a short hold is a soft lob, a full second the carrier's whole
		// flick. Clamped above 0 so Flick() never reads the range as "use the puck default".
		const float Power = FMath::Clamp(FlickPower, 0.05f, 1.f);
		float Range = FullRange * Power;
		// An aimed pass (WantedRange >= 0) asks for its own range instead, never past the full flick.
		const bool bAimed = WantedRange >= 0.f;
		if (bAimed) { Range = FMath::Clamp(WantedRange, 30.f, FullRange); }
		// The apex is the puck's FlickPeakHeight (2.5 ft) at full range, scaled with the range actually
		// flicked, so a soft or short flick is a low lob and a full one clears a lying defender.
		const float RangeFraction = (FullRange > KINDA_SMALL_NUMBER) ? FMath::Clamp(Range / FullRange, 0.f, 1.f) : Power;
		const float Peak = FMath::Max(1.f, Held->FlickPeakHeight * RangeFraction);
		// The swimmer's own speed along the aim goes with the puck (forward only), so flicking on the
		// move carries further than flicking from a standstill. Dir is horizontal and unit length.
		// Not for an aimed pass: that range was chosen to stop AT the receiver.
		const FVector SwimVel = GetVelocity();
		const float ForwardSpeed = bAimed ? 0.f : FMath::Max(0.f, static_cast<float>(SwimVel.X * Dir.X + SwimVel.Y * Dir.Y));
		Held->Flick(Dir, Range, Peak, ForwardSpeed);
		if (IsFlickAnimEnabled() && !bReferee)
		{
			FlickVisualMode = bAiPawn ? 2 : 1;
			FlickVisualAge = 0.f;
			FlickVisualPower = FMath::Clamp(RangeFraction, 0.1f, 1.f);
			FlickVisualLoadAtRelease = bAiPawn ? 0.f : FMath::Max(FlickVisualLoad, 0.25f * FlickVisualPower);
			FlickVisualPuck = Held;
		}
		UE_LOG(LogSnorkeler, Log, TEXT("Flick %.0f cm (peak %.0f cm, power %.0f%%) along %s [%s]"),
			Range, Peak, RangeFraction * 100.f, *Dir.ToCompactString(), *Skills.Name);
	}
	else
	{
		float Range = (Skills.BumpDistance > 0.f) ? Skills.BumpDistance : Held->BumpDistance;
		if (WantedRange >= 0.f) { Range = FMath::Clamp(WantedRange, 30.f, Range); }
		Held->Bump(Dir, Range);
		if (IsFlickAnimEnabled() && !bReferee)
		{
			FlickVisualMode = 3;
			FlickVisualAge = 0.f;
			FlickVisualPower = 1.f;
			FlickVisualLoadAtRelease = 0.f;
			FlickVisualPuck = nullptr;
		}
		UE_LOG(LogSnorkeler, Log, TEXT("Bump %.0f cm along %s [%s]"),
			Range, *Dir.ToCompactString(), *Skills.Name);
	}
	// APuckActor::Bump / Flick already drop both sides of the carry; belt and braces.
	CarriedPuck = nullptr;
}

// ---------------------------------------------------------------------------
// Auto-pilot (dead-ball restarts, docs/referees.md)
//
// After a goal the human's pawn swims itself back to its wall spot exactly as the bots do: the
// move / stick / dive handlers above are muted while bAutoPilot, the look stays with the player
// (the camera is never yanked), and UpdateAutoPilot drives the movement component from Tick.
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::SetAutoPilot(bool bOn, FVector Target)
{
	if (bOn)
	{
		AutoPilotTarget = Target;
		// Whatever the hands were doing is over: no held press can bump the puck on release, and
		// the pawn's own vertical intent is replaced by the auto-pilot's from this frame on.
		bStickHeld = false;
		bFlickPrimed = false;
		bStickPressConsumed = false;
		if (SnorkelerMovement)
		{
			SnorkelerMovement->SetDescendHeld(false);
			SnorkelerMovement->bSprinting = false;
		}
		if (!bAutoPilot)
		{
			UE_LOG(LogSnorkeler, Log, TEXT("Auto-pilot on: %s to %s"), *GetName(), *Target.ToCompactString());
		}
		bAutoPilot = true;
		return;
	}
	if (bAutoPilot)
	{
		// Hand the controls back with nothing latched: Ctrl / Space / Shift are read fresh.
		if (SnorkelerMovement)
		{
			SnorkelerMovement->SetAscendHeld(false);
			SnorkelerMovement->SetDescendHeld(false);
			SnorkelerMovement->bSprinting = false;
		}
		UE_LOG(LogSnorkeler, Log, TEXT("Auto-pilot off: %s"), *GetName());
	}
	bAutoPilot = false;
}

void ASnorkelerCharacter::UpdateAutoPilot(float DeltaSeconds)
{
	if (!bAutoPilot || !SnorkelerMovement) { return; }
	if (bSpectator) { return; }                  // parked outside the match: never steered anywhere
	const ESwimState Swim = GetSwimState();
	if (Swim == ESwimState::None) { return; }   // on the deck: nothing to steer

	// 1. Up first: hold the ascend until the swim state is Surface (the movement component
	//    auto-surfaces on arrival), then let it go.
	const bool bAtSurface = (Swim == ESwimState::Surface);
	SnorkelerMovement->SetDescendHeld(false);
	SnorkelerMovement->SetAscendHeld(!bAtSurface);

	// 2. Toward the spot in the horizontal plane: full input beyond 150 cm, proportional inside,
	//    none inside 60 cm. Sprint across a long leg so the swim back does not eat the restart.
	FVector ToSpot = AutoPilotTarget - GetActorLocation();
	ToSpot.Z = 0.0;
	const float Dist = static_cast<float>(ToSpot.Size());
	if (Dist > 60.f)
	{
		const FVector Dir = ToSpot.GetSafeNormal();
		const float Scale = (Dist >= 150.f) ? 1.f : FMath::Clamp(Dist / 150.f, 0.f, 1.f);
		AddMovementInput(Dir, Scale);
		SnorkelerMovement->bSprinting = (Dist > 500.f);
		return;
	}
	SnorkelerMovement->bSprinting = false;

	// 3. On the spot: turn the BODY toward the centre of the pitch. Only the actor rotation, never
	//    the control rotation, so the player's camera is left exactly where they were looking. (The
	//    movement component keeps the current facing while the swimmer is drifting, so this sticks.)
	FVector Centre = FVector(2500.0, 1250.0, 0.0);
	if (const UWorld* World = GetWorld())
	{
		if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			const FBox Arena = GM->GetArena();
			Centre = FVector((Arena.Min.X + Arena.Max.X) * 0.5, (Arena.Min.Y + Arena.Max.Y) * 0.5, 0.0);
		}
	}
	FVector Face = Centre - GetActorLocation();
	Face.Z = 0.0;
	if (!Face.IsNearlyZero())
	{
		const FRotator Wanted(0.f, static_cast<float>(Face.Rotation().Yaw), 0.f);
		const FRotator Current = GetActorRotation();
		const FRotator Next = FMath::RInterpConstantTo(Current, Wanted, DeltaSeconds, 120.f);
		SetActorRotation(FRotator(Current.Pitch, Next.Yaw, Current.Roll));
	}
}

// ---------------------------------------------------------------------------
// Per-frame presentation
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::UpdateCamera(float DeltaSeconds)
{
	const ESwimState State = GetSwimState();

	float TargetArm = WalkArmLength;
	FVector TargetOffset = WalkCameraOffset;
	if (State == ESwimState::Surface)         { TargetArm = SurfaceArmLength;    TargetOffset = SurfaceCameraOffset; }
	else if (State == ESwimState::Underwater) { TargetArm = UnderwaterArmLength; TargetOffset = UnderwaterCameraOffset; }

	CameraBoom->TargetArmLength = FMath::FInterpTo(CameraBoom->TargetArmLength, TargetArm, DeltaSeconds, CameraBlendSpeed);
	CameraBoom->SocketOffset = FMath::VInterpTo(CameraBoom->SocketOffset, TargetOffset, DeltaSeconds, CameraBlendSpeed);

	// Underwater is decided by where the camera the player is actually looking through is, so
	// peeking under the surface from above works in third person, and in FPV the tint breaks at the
	// eye rather than at the capsule (which floats SurfaceFloatDepth = 55 cm under the plane).
	const UCameraComponent* Active = (bFirstPerson && FirstPersonCamera) ? FirstPersonCamera.Get() : FollowCamera.Get();
	const float TargetBlend = UnderwaterBlendForCamera(Active);
	bCameraUnderwater = (TargetBlend > 0.5f);

	UnderwaterBlend = FMath::FInterpTo(UnderwaterBlend, TargetBlend, DeltaSeconds, 10.f);
	FollowCamera->PostProcessBlendWeight = bFirstPerson ? 0.f : UnderwaterBlend;
	FollowCamera->SetFieldOfView(FMath::Lerp(SurfaceFOV, UnderwaterFOV, UnderwaterBlend));

	if (FirstPersonCamera)
	{
		// The mask vignette has to survive above the waterline, so the FPV settings block is weighted
		// fully whenever that camera is live and the *underwater* half of it - the PP material and the
		// tint/fringe grade - is what gets scaled by UnderwaterBlend instead. Above water that leaves
		// neutral saturation, no fringe and just the mask border.
		FirstPersonCamera->PostProcessBlendWeight = bFirstPerson ? 1.f : 0.f;
		FPostProcessSettings& S = FirstPersonCamera->PostProcessSettings;
		S.ColorSaturation = FVector4(FMath::Lerp(1.f, 0.85f, UnderwaterBlend),
		                             FMath::Lerp(1.f, 0.95f, UnderwaterBlend),
		                             FMath::Lerp(1.f, 1.05f, UnderwaterBlend), 1.f);
		S.SceneFringeIntensity = 1.5f * UnderwaterBlend;
		S.VignetteIntensity = FpvVignette;
		for (FWeightedBlendable& B : S.WeightedBlendables.Array) { B.Weight = UnderwaterBlend; }
		FirstPersonCamera->SetFieldOfView(FpvFOV);
	}
}

float ASnorkelerCharacter::UnderwaterBlendForCamera(const UCameraComponent* Cam) const
{
	if (!Cam || !SnorkelerMovement || !SnorkelerMovement->bHasWater) { return 0.f; }
	// IsPointInWater is the XY box plus P.Z <= GetWaterSurfaceZ(), i.e. exactly "is this eye under
	// the water plane".
	return SnorkelerMovement->IsPointInWater(Cam->GetComponentLocation()) ? 1.f : 0.f;
}

void ASnorkelerCharacter::ConfigureCameraPostProcess(UCameraComponent* Cam, bool bFpv)
{
	if (!Cam) { return; }
	if (UMaterialInterface* PP = UnderwaterPostProcessMaterial.LoadSynchronous())
	{
		Cam->PostProcessSettings.WeightedBlendables.Array.Add(FWeightedBlendable(1.f, PP));
	}
	// Cheap always-available underwater grade, layered under the PP material.
	FPostProcessSettings& S = Cam->PostProcessSettings;
	S.bOverride_ColorSaturation = true;      S.ColorSaturation = FVector4(0.85f, 0.95f, 1.05f, 1.f);
	S.bOverride_SceneFringeIntensity = true; S.SceneFringeIntensity = 1.5f;
	// Third person keeps the grade's own vignette; the mask view gets the (softer, wider) mask border.
	S.bOverride_VignetteIntensity = true;    S.VignetteIntensity = bFpv ? FpvVignette : 0.55f;
	Cam->PostProcessBlendWeight = 0.f;
	if (UWorld* W = GetWorld()) { for (TActorIterator<ASnorkelerVenue> VIt(W); VIt; ++VIt) { if (IsValid(*VIt)) { (*VIt)->ApplyUnderwaterPostProcessForVenue((*VIt)->GetVenue()); break; } } }
}

// ---------------------------------------------------------------------------
// First-person (mask) view
//
// The eye point rides HeadGear, the skull joint, so the mask view inherits the head lift, the
// prone tilt and the kick for free. The ROTATION does not: PoseHead is clamped to HeadYawLimit /
// HeadPitchLimit so the third-person mask and snorkel turn believably, and the player needs to be
// able to look further than that - so the camera takes the raw control rotation, plus the roll
// coupling and the bob. The body's head keeps tracking exactly as before.
// ---------------------------------------------------------------------------
float ASnorkelerCharacter::BodyRollDegrees() const
{
	// BodyRoot's +Y is the swimmer's right in every posture: BodyRoot's rotation relative to the
	// actor IS the prone tilt, and that tilt is a pitch about the same +Y axis. So how far the
	// body's right axis has dipped out of the horizontal plane is exactly the bank - zero standing,
	// zero prone-and-level, non-zero the moment anything rolls the mesh about its forward axis.
	// Returned in FRotator roll convention: rolling onto the RIGHT shoulder is negative, which is
	// the sign that tips a camera's up vector to the right.
	if (!BodyRoot) { return 0.f; }
	const float RightZ = FMath::Clamp(static_cast<float>(BodyRoot->GetRightVector().Z), -1.f, 1.f);
	return FMath::RadiansToDegrees(FMath::Asin(RightZ));
}

void ASnorkelerCharacter::UpdateFirstPersonCamera(float DeltaSeconds)
{
	const float ActorYaw = static_cast<float>(GetActorRotation().Yaw);
	if (!FirstPersonCamera || !bFirstPerson)
	{
		FpvPrevYaw = ActorYaw;   // so the first frame after a swap never sees a huge yaw rate
		return;
	}

	const bool bInWater = (GetSwimState() != ESwimState::None);
	const float Speed = GetVelocity().Size();

	// ---- head bob -----------------------------------------------------------
	// Reuse the procedural body's own kick phase so the bob is locked to the kick you can see in
	// third person. With a skeletal mannequin driving the body UpdateBodyAnimation never runs and
	// KickPhase is dead, so keep an equivalent accumulator off the same KickFrequency tunables.
	float Phase = KickPhase;
	float Intensity = KickWeight;
	if (bHasSkeletalBody)
	{
		Intensity = bInWater ? Ramp01(Speed, KickSpeedMin, KickSpeedFull) : 0.f;
		const float Hz = FMath::Lerp(KickFrequencyMin, KickFrequencyMax, Ramp01(Speed, KickSpeedFull, KickSpeedSprint));
		FpvBobPhase = FMath::Fmod(FpvBobPhase + 2.f * UE_PI * Hz * DeltaSeconds, 2.f * UE_PI);
		Phase = FpvBobPhase;
	}
	if (!bInWater) { Intensity = 0.f; }
	Intensity = FMath::Clamp(Intensity, 0.f, 1.4f);

	// Twice the kick frequency: a flutter kick bobs the head once per leg, i.e. twice per cycle.
	const float BobRiseCm   = FpvBobAmplitude * FMath::Sin(2.f * Phase) * Intensity;
	const float BobPitchDeg = FpvBobPitch * FMath::Sin(2.f * Phase + UE_PI * 0.5f) * Intensity;

	// ---- roll coupling ------------------------------------------------------
	float YawRate = 0.f;
	if (DeltaSeconds > UE_KINDA_SMALL_NUMBER)
	{
		YawRate = static_cast<float>(FRotator::NormalizeAxis(ActorYaw - FpvPrevYaw)) / DeltaSeconds;
	}
	FpvPrevYaw = ActorYaw;
	// Bank INTO the turn: a right turn (positive yaw rate) drops the camera's right side, which is
	// POSITIVE roll in FRotator terms (a positive roll puts the right vector's Z below zero). The
	// old minus sign banked the horizon out of the turn.
	const float TurnBank = FpvTurnBank * FMath::Clamp(YawRate / 90.f, -1.5f, 1.5f) * Intensity;
	const float RollTarget = FMath::Clamp(FpvRollCoupling * (BodyRollDegrees() + TurnBank), -FpvRollLimit, FpvRollLimit);
	FpvRoll = FMath::FInterpTo(FpvRoll, RollTarget, DeltaSeconds, FpvRollInterpSpeed);

	// ---- place the eye ------------------------------------------------------
	FRotator Want = Controller ? GetControlRotation() : GetActorRotation();
	Want.Pitch = FRotator::NormalizeAxis(Want.Pitch) + BobPitchDeg;
	Want.Roll  = FpvRoll;
	FirstPersonCamera->SetWorldRotation(Want);

	FVector Eye = HeadGear
		? HeadGear->GetComponentTransform().TransformPosition(FpvEyeOffset)
		: GetActorLocation() + FVector(0.f, 0.f, MeshHalfHeight * 0.8f);
	Eye += Want.Quaternion().GetUpVector() * BobRiseCm;

	if (SnorkelerMovement && SnorkelerMovement->bHasWater)
	{
		const float FloorZ = static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z);
		const float Clearance = static_cast<float>(GetActorLocation().Z) - FloorZ;

		// Prone on the bottom the skull lands ~6 cm ABOVE the capsule centre (UnderwaterIdleTilt 88),
		// so the eye sits 40 cm off the tile where a real bottom-player eye sits ~30. Drop it
		// by up to ProneEyeDrop, blended in over the last 20 cm of floor clearance so nothing snaps.
		if (GetSwimState() == ESwimState::Underwater)
		{
			const float ProneEyeDrop = 10.f;
			const float Prone = 1.f - FMath::Clamp((Clearance - 40.f) / 20.f, 0.f, 1.f);
			// ...and only while the body is actually FLAT. Mid duck-dive the skull is already the
			// lowest thing on the swimmer, and dropping the eye a further 10 cm just runs it into
			// the floor clamp below (measured: 0.1 s of the eye pinned to FloorZ + 6 on a steep
			// descent). Fade the drop out over the first 20 deg of head-down tilt.
			const float LevelGate = 1.f - FMath::Clamp((CurrentTilt - 90.f) / 20.f, 0.f, 1.f);
			Eye.Z -= ProneEyeDrop * Prone * LevelGate;
		}

		// Floating at the surface a snorkeler is face-down with the mask IN the water. The skull rides
		// higher than that in the surface pose, but it is hidden in FPV, so the lens is simply held
		// FpvSurfaceEyeDepth under the plane - which also puts the camera under the water for
		// UnderwaterBlendForCamera, so the view reads as looking through the mask into the pool.
		if (GetSwimState() == ESwimState::Surface)
		{
			Eye.Z = FMath::Min(Eye.Z, SnorkelerMovement->GetWaterSurfaceZ() - FpvSurfaceEyeDepth);
		}

		// Floor clamp for the mask view. It has to clear the near clip plane, not just the tile: at the
		// old FloorZ + 6 the tile in front of the lens was clipped away and a steep dive looked through
		// the bottom of the pool. CalcCamera repeats this after movement has run for the frame.
		Eye.Z = FMath::Max(Eye.Z, FloorZ + FpvFloorClearance);
	}
	FirstPersonCamera->SetWorldLocation(Eye);
}

void ASnorkelerCharacter::CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult)
{
	Super::CalcCamera(DeltaTime, OutResult);

	// UpdateFirstPersonCamera places the eye in Tick, but the character movement component moves the
	// capsule AFTER the pawn has ticked, so on a fast dive the rendered eye could land a frame's worth
	// of descent under that clamp - and through the tile. The camera manager calls this after every
	// tick, so it is the last word on the view: never closer to the floor than the near clip plane
	// plus a margin, otherwise the tile in front of the lens is clipped away.
	if (bFirstPerson && SnorkelerMovement && SnorkelerMovement->bHasWater)
	{
		const float FloorZ = static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z);
		const float MinEyeZ = FloorZ + FMath::Max(FpvFloorClearance, OutResult.GetFinalPerspectiveNearClipPlane() + 4.f);
		if (OutResult.Location.Z < MinEyeZ)
		{
			OutResult.Location.Z = MinEyeZ;
		}
	}
}

void ASnorkelerCharacter::ToggleCameraView()
{
	SetFirstPerson(!bFirstPerson);
}

void ASnorkelerCharacter::SetFirstPerson(bool bEnable)
{
	bFirstPerson = bEnable;

	// AActor::CalcCamera takes the FIRST ACTIVE camera component, so exactly one may be active.
	if (FollowCamera)      { FollowCamera->SetActive(!bEnable); }
	if (FirstPersonCamera) { FirstPersonCamera->SetActive(bEnable); }
	ApplyFirstPersonVisibility();

	if (bEnable)
	{
		// Entering the mask view in the water settles on the reference's bottom-play pitch - but only
		// from a near-level look, so an existing up/down glance is never yanked away.
		if (Controller && GetSwimState() != ESwimState::None)
		{
			FRotator Look = Controller->GetControlRotation();
			if (FMath::Abs(static_cast<float>(FRotator::NormalizeAxis(Look.Pitch))) < FpvDefaultPitchWindow)
			{
				Look.Pitch = FpvDefaultPitch;
				Controller->SetControlRotation(Look);
			}
		}
		UpdateFirstPersonCamera(0.f);   // snap the eye into place so the swap has no stale frame
	}
	UE_LOG(LogSnorkeler, Log, TEXT("Camera view: %s"), bEnable ? TEXT("first person (mask)") : TEXT("third person"));
}

void ASnorkelerCharacter::ApplyFirstPersonVisibility()
{
	// In the mask view the player is inside their own skull, so everything hung off HeadGear - the
	// head mesh, the cap and its ear guards, the mask, lens and strap, and the snorkel - is hidden
	// from the OWNER only (SetOwnerNoSee), which leaves the third-person silhouette and any other
	// viewer untouched. The skinned body - arms, hands, glove - and the pusher stay visible on
	// purpose: per the reference doc they are what a real player sees of themselves and they are the
	// FPV's only body reference. (The head is its own component for exactly this reason.)
	const bool bHide = bFirstPerson;
	for (UStaticMeshComponent* C : GearMeshes)
	{
		if (C) { C->SetOwnerNoSee(bHide); }
	}
	if (HeadSkin) { HeadSkin->SetOwnerNoSee(bHide); }
}

void ASnorkelerCharacter::UpdateMeshPose(float DeltaSeconds)
{
	const ESwimState State = GetSwimState();
	float TargetTilt = 0.f;

	if (State != ESwimState::None && SnorkelerMovement)
	{
		const FVector Vel = GetVelocity();
		const float Speed = Vel.Size();
		if (State == ESwimState::Surface)
		{
			TargetTilt = (Speed > 40.f) ? SurfaceSwimTilt : SurfaceIdleTilt;
		}
		else
		{
			if (Speed > 40.f)
			{
				const FVector LocalVel = GetActorQuat().UnrotateVector(Vel);
				const float VelPitch = FMath::RadiansToDegrees(FMath::Atan2(LocalVel.Z, FMath::Max(LocalVel.X, 1.f)));
				// +90 lays the body prone with the head leading; subtracting VelPitch pitches the head down when diving, up when surfacing.
				TargetTilt = 90.f - FMath::Clamp(VelPitch, -75.f, 75.f);
			}
			else
			{
				TargetTilt = UnderwaterIdleTilt;
			}
		}
	}

	// ---- keep the head out of the tile ---------------------------------------------------
	// The mesh pivots about the CAPSULE CENTRE with MeshHalfHeight (90) as the lever, while the
	// swim capsule is only 40 cm half-height. At CurrentTilt 165 (a steep duck-dive) that swings
	// the skull ~75 cm below the capsule centre - 35 cm UNDER a floor the capsule is still legally
	// 40 cm above, which is what punched the FPV eye (and the third-person head) through the tile.
	// So clamp only the HEAD-DOWN half of the tilt (whatever is past 90) to what the floor
	// clearance allows: with the skull at most Lever out from the pivot its height is
	//     Pivot.Z - sin(Extra) * Lever  >=  FloorZ + HeadFloorMargin.
	// Head-UP (surfacing) is deliberately left completely free - the clamp is asymmetric.
	if (State != ESwimState::None && SnorkelerMovement && SnorkelerMovement->bHasWater)
	{
		const float HeadFloorMargin = 12.f;                    // cm of tile the skull always keeps
		const float Lever = FMath::Max(MeshHalfHeight, 1.f);   // worst-case skull distance from the pivot
		const float FloorZ = static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z);
		const float Clearance = static_cast<float>(GetActorLocation().Z) - FloorZ;
		const float MaxSin = FMath::Clamp((Clearance - HeadFloorMargin) / Lever, 0.f, 1.f);
		const float MaxHeadDownTilt = 90.f + FMath::RadiansToDegrees(FMath::Asin(MaxSin));
		TargetTilt = FMath::Min(TargetTilt, MaxHeadDownTilt);
		CurrentTilt = FMath::FInterpTo(CurrentTilt, TargetTilt, DeltaSeconds, TiltInterpSpeed);
		// Clamp again AFTER the interp: sinking fast, CurrentTilt still carries the tilt that was
		// legal at the clearance of a few frames ago and would lag straight down through the floor.
		CurrentTilt = FMath::Min(CurrentTilt, MaxHeadDownTilt);
	}
	else
	{
		CurrentTilt = FMath::FInterpTo(CurrentTilt, TargetTilt, DeltaSeconds, TiltInterpSpeed);
	}
	if (bReplayPlayback && bReplayHasTilt)
	{
		CurrentTilt = ReplayTilt;
	}

	// ---- capsule height ------------------------------------------------------------------
	// Walking needs a 180 cm capsule (half-height 90); in the water that same capsule bottoms the
	// swimmer out with their centre 90 cm off the tile, so the prone body, the planted glove and
	// the pusher all float a body-height above the floor (they hang off the capsule centre).
	// While swimming, shrink it to a near-sphere - 40 cm half-height on the 38 cm radius - so the
	// body actually lies on the bottom, and restore the walking height on the deck. Done here
	// rather than through CharacterMovementComponent's crouch, which is not used at all in the
	// custom swim modes. No new members: 90 is MeshHalfHeight, 40 is the swim half-height.
	if (UCapsuleComponent* Cap = GetCapsuleComponent())
	{
		const float SwimHalfHeight = 40.f;
		const float WantHalf = (State != ESwimState::None) ? SwimHalfHeight : MeshHalfHeight;
		const float HaveHalf = Cap->GetUnscaledCapsuleHalfHeight();
		if (!FMath::IsNearlyEqual(HaveHalf, WantHalf, 0.05f))
		{
			Cap->SetCapsuleHalfHeight(WantHalf, true);
			if (WantHalf > HaveHalf)
			{
				// Growing back (climb-out / leaving the water): lift the actor by the delta so the
				// feet stay where they were instead of the capsule sinking through the deck.
				// Shrinking needs no offset - in the water there is nothing to stand on.
				AddActorWorldOffset(FVector(0.f, 0.f, WantHalf - HaveHalf), false, nullptr, ETeleportType::TeleportPhysics);
			}
		}
	}

	if (FApp::CanEverRender())
	{
		const float NowYaw = GetActorRotation().Yaw;
		const FVector NowLoc = GetActorLocation();
		const float YawDelta = bTurnStateValid ? FRotator::NormalizeAxis(NowYaw - BodyPrevYaw) : 0.f;
		const double PosJumpSq = bTurnStateValid ? FVector::DistSquared(NowLoc, BodyPrevLocation) : 0.0;
		const bool bReset = !bTurnStateValid
			|| (SnorkelerMovement && SnorkelerMovement->bJustTeleported)
			|| FMath::Abs(YawDelta) > 45.f
			|| PosJumpSq > 250.0 * 250.0;
		BodyPrevYaw = NowYaw;
		BodyPrevLocation = NowLoc;
		bTurnStateValid = true;

		if (bReset)
		{
			ResetTurnVisualState();
			bTurnStateValid = true;
		}
		else if (bEnableVisualBodyRoll && State != ESwimState::None && (!bFirstPerson || bAiPawn || bReferee))
		{
			// Cap filter time step (<= 50 ms) so a single long frame never snaps the turn filters to target.
			const float FilterDt = FMath::Min(DeltaSeconds, 1.f / 20.f);
			float RawDrive = 0.f;
			float EffectiveRate = 0.f;
			float SpeedFactor = 0.f;
			if (State != ESwimState::None && DeltaSeconds > UE_KINDA_SMALL_NUMBER)
			{
				const float YawRate = YawDelta / DeltaSeconds;
				VisualYawRate = YawRate;
				constexpr float DeadZoneDegPerSec = 8.f;
				const float AbsRate = FMath::Abs(YawRate);
				EffectiveRate = (AbsRate > DeadZoneDegPerSec)
					? FMath::Sign(YawRate) * (AbsRate - DeadZoneDegPerSec) : 0.f;
				float OwnSwimSpeed = 105.f;
				if (SnorkelerMovement)
				{
					OwnSwimSpeed = (State == ESwimState::Surface)
						? SnorkelerMovement->MaxSurfaceSwimSpeed
						: SnorkelerMovement->MaxUnderwaterSwimSpeed;
				}
				OwnSwimSpeed = FMath::Max(OwnSwimSpeed, 40.f);
				SpeedFactor = FMath::Clamp(static_cast<float>(GetVelocity().Size()) / OwnSwimSpeed, 0.f, 1.f);
				RawDrive = FMath::Clamp(EffectiveRate / 110.f, -1.f, 1.f) * SpeedFactor;
			}
			constexpr float GapGrace = 0.10f;
			const float PreviousGap = TurnInputGap;
			TurnInputGap = RawDrive == 0.f ? FMath::Min(PreviousGap + FilterDt, GapGrace + 1.f / 20.f) : 0.f;
			if (RawDrive != 0.f) { LastTurnInput = RawDrive; }
			const bool bHoldGap = RawDrive == 0.f && TurnInputGap <= GapGrace + UE_KINDA_SMALL_NUMBER;
			const float Input = bHoldGap ? LastTurnInput : RawDrive;
			const float DriveDt = RawDrive == 0.f ? FMath::Clamp(TurnInputGap - GapGrace, 0.f, FilterDt) : FilterDt;
			const bool bPreserveTurnDrive = RawDrive == 0.f
				&& (bHoldGap || TurnReleaseProgress < 1.f || !FMath::IsNearlyZero(CurrentBodyRoll));
			const float FollowDt = bPreserveTurnDrive ? 0.f : DriveDt;
			const bool bEntering = FMath::Abs(RawDrive) > FMath::Abs(CurrentTurnDrive)
				&& (RawDrive * CurrentTurnDrive >= 0.f);
			const float SmoothRate = bEntering ? 5.5f : 3.2f;
			if (FollowDt > 0.f)
			{
				const float DriveAlpha = 1.f - FMath::Pow(1.f - SmoothRate / 30.f, FollowDt * 30.f);
				CurrentTurnDrive = FMath::Lerp(CurrentTurnDrive, RawDrive, DriveAlpha);
			}

			if (FMath::Abs(EffectiveRate) > 0.f && SpeedFactor > 0.1f)
			{
				const float StepArc = YawDelta * SpeedFactor;
				if (CurrentTurnArcDeg * StepArc < 0.f)
				{
					SteadyTurnSeconds = 0.f;
					CurrentTurnArcDeg = FMath::FInterpTo(CurrentTurnArcDeg, 0.f, FilterDt, 5.f) + StepArc;
				}
				else
				{
					SteadyTurnSeconds = FMath::Min(SteadyTurnSeconds + FilterDt, 2.5f);
					CurrentTurnArcDeg = FMath::Clamp(CurrentTurnArcDeg + StepArc, -120.f, 120.f);
				}
			}
			else if (!bHoldGap)
			{
				SteadyTurnSeconds = 0.f;
				CurrentTurnArcDeg = FMath::FInterpTo(CurrentTurnArcDeg, 0.f, FollowDt, 4.5f);
			}

			const bool bAtSurface = State == ESwimState::Surface;
			const bool bCarryCurlEligible = (CVarSnorkelerPuckCurl.GetValueOnGameThread() != 0)
				&& (SkinnedBody != nullptr) && !bReferee && (!bFirstPerson || bAiPawn);
			const float CarryTarget = (bCarryCurlEligible && CarriedPuck.IsValid() && !bAtSurface) ? 1.f : 0.f;
			CurrentCarryBlend = FMath::FInterpTo(CurrentCarryBlend, CarryTarget, FilterDt, 5.5f);
			if (CurrentCarryBlend < 0.001f && CarryTarget == 0.f) { CurrentCarryBlend = 0.f; }
			const float Flatness = FMath::SmoothStep(15.f, 65.f, FMath::Abs(CurrentTilt));
			const float FreeArcScale = FMath::SmoothStep(40.f, 90.f, FMath::Abs(CurrentTurnArcDeg));
			const float CarryArcScale = FMath::SmoothStep(15.f, 55.f, FMath::Abs(CurrentTurnArcDeg));
			const float ArcScale = FMath::Lerp(FreeArcScale, CarryArcScale, CurrentCarryBlend);
			const float FreeTightness = FMath::SmoothStep(0.48f, 0.90f, FMath::Abs(CurrentTurnDrive));
			const float CarryTightness = FMath::SmoothStep(0.20f, 0.72f, FMath::Abs(CurrentTurnDrive));
			const float Tightness = FMath::Lerp(FreeTightness, CarryTightness, CurrentCarryBlend);
			const float BaseMaxUnderwater = FMath::Clamp(TurnMaxRollUnderwater, 0.f, 70.f);
			const float MaxUnderwater = FMath::Lerp(BaseMaxUnderwater, 82.f, CurrentCarryBlend);
			const float MaxRoll = bAtSurface ? FMath::Clamp(TurnMaxRollSurface, 0.f, 20.f)
				: FMath::Lerp(FMath::Min(30.f, MaxUnderwater), MaxUnderwater, ArcScale * Tightness);
			const float RollTarget = CurrentTurnDrive * MaxRoll * Flatness;
			const float FreeCurlDeg = FMath::Lerp(6.f, 15.f, FreeArcScale);
			const float CarryCurlDeg = FMath::Lerp(24.f, 38.f, CarryArcScale);
			const float CurlTarget = CurrentTurnDrive * Flatness * (bAtSurface ? 5.f : FMath::Lerp(FreeCurlDeg, CarryCurlDeg, CurrentCarryBlend));
			const float HipFollow = FMath::Lerp(0.65f, 0.82f, CurrentCarryBlend);
			const float HipCap = FMath::Lerp(25.f, 58.f, CurrentCarryBlend);
			const float HipRefRoll = FMath::Lerp(CurrentEffectiveRoll, CurrentBodyRoll, CurrentCarryBlend);
			const float HipTarget = FMath::Clamp(HipRefRoll * HipFollow, -HipCap, HipCap);
			const float PreviousTrail = CurrentLegTurnDrive;
			const bool bLegEntering = FMath::Abs(CurrentTurnDrive) > FMath::Abs(CurrentLegTurnDrive)
				&& (CurrentTurnDrive * CurrentLegTurnDrive >= 0.f);
			CurrentLegTurnDrive = FMath::FInterpTo(CurrentLegTurnDrive, CurrentTurnDrive, FollowDt, bLegEntering ? 4.5f : 7.0f);
			const bool bHoldSignalPose = bReferee && (IsSignalling() || SignalBlend > 0.01f);
			const float SurfaceMask = bAtSurface ? 0.28f : 1.f;
			const float KeepTuck = 1.f - FMath::SmoothStep(1.5f, 2.2f, SteadyTurnSeconds);
			// Carrying curls keep the legs kicking instead of tucking still.
			const float RawLegTuck = FMath::SmoothStep(0.28f, 0.80f, FMath::Abs(CurrentLegTurnDrive))
				* FreeArcScale * Flatness * SurfaceMask * KeepTuck * (bAtSurface ? 1.f : 0.82f) * (1.f - CurrentCarryBlend);
			const float TuckTarget = Input * CurrentLegTurnDrive > 0.f ? RawLegTuck : 0.f;
			if (TurnReleaseProgress < 1.f && Input * ReleaseRoll > 0.f)
			{
				TurnReleaseProgress = 1.f;
				TurnRecoveryTime = 0.f;
				CurrentBodyRoll = CurrentEffectiveRoll;
				CurrentHipRoll = CurrentEffectiveHipRoll;
				CurrentTurnCurl = CurrentEffectiveCurl;
			}
			if (TurnReleaseProgress >= 1.f && FMath::Abs(CurrentBodyRoll) > UE_KINDA_SMALL_NUMBER
				&& (Input * CurrentBodyRoll < 0.f || (!bHoldGap && Input == 0.f)))
			{
				TurnReleaseProgress = 0.f;
				TurnReleaseSpeed = 0.f;
				ReleaseRoll = CurrentEffectiveRoll;
				ReleaseHipRoll = CurrentEffectiveHipRoll;
				ReleaseCurl = CurrentEffectiveCurl;
				ReleaseTuck = CurrentLegTuck;
				ReleaseTrail = PreviousTrail;
			}
			const bool bReleaseStep = TurnReleaseProgress < 1.f;
			bTurnPoseDecaying = bReleaseStep;
			if (bReleaseStep)
			{
				// Normalized travel: 100 ms acceleration, 300 ms cruise, 100 ms braking.
				// On a reversal, carry the velocity through flat instead of braking there.
				constexpr float CruiseSpeed = TurnRollSpeed / 70.f;
				constexpr float Accel = CruiseSpeed / TurnRampSeconds;
				const bool bReverse = Input * ReleaseRoll < 0.f || (Input != 0.f && FMath::IsNearlyZero(ReleaseRoll));
				const float Dt = Input == 0.f ? DriveDt : FilterDt;
				const float Remaining = 1.f - TurnReleaseProgress;
				const float HalfStep = 0.5f * Accel * Dt;
				const float BrakeSpeed = FMath::Sqrt(FMath::Max(0.f, HalfStep * HalfStep
					+ Accel * (2.f * Remaining - Dt * TurnReleaseSpeed))) - HalfStep;
				const float NextSpeed = FMath::FInterpConstantTo(TurnReleaseSpeed,
					bReverse ? CruiseSpeed : FMath::Clamp(BrakeSpeed, 0.f, CruiseSpeed), Dt, Accel);
				TurnReleaseProgress += 0.5f * (TurnReleaseSpeed + NextSpeed) * Dt;
				TurnReleaseSpeed = NextSpeed;
				if (TurnReleaseProgress >= 1.f - UE_KINDA_SMALL_NUMBER || FMath::IsNearlyZero(ReleaseRoll))
				{
					const float Carry = bReverse && Input * RollTarget > 0.f
						? FMath::Min(FMath::Max(0.f, TurnReleaseProgress - 1.f) * FMath::Abs(ReleaseRoll), FMath::Abs(RollTarget)) : 0.f;
					TurnReleaseProgress = 1.f;
					TurnRecoveryTime = TurnRampSeconds;
					CurrentBodyRoll = FMath::Sign(Input) * Carry;
					if (Input == 0.f)
					{
						CurrentTurnDrive = 0.f;
						CurrentTurnArcDeg = 0.f;
						CurrentLegTurnDrive = 0.f;
					}
				}
				TurnReleaseWeight = 1.f - TurnReleaseProgress;
				if (TurnReleaseWeight > 0.f) { CurrentBodyRoll = ReleaseRoll * TurnReleaseWeight; }
				CurrentHipRoll = ReleaseHipRoll * TurnReleaseWeight;
				CurrentTurnCurl = ReleaseCurl * TurnReleaseWeight;
				CurrentLegTuck = ReleaseTuck * TurnReleaseWeight;
			}
			else if (!bHoldGap)
			{
				TurnReleaseWeight = 0.f;
				const bool bActiveTurn = Input * CurrentTurnDrive > 0.f;
				const float PreviousRecovery = TurnRecoveryTime;
				TurnRecoveryTime = FMath::Min(TurnRecoveryTime + FilterDt, TurnRampSeconds);
				const float Recovery = (PreviousRecovery + TurnRecoveryTime) / (2.f * TurnRampSeconds);
				const float PreviousRoll = CurrentBodyRoll;
				CurrentBodyRoll = FMath::FInterpConstantTo(CurrentBodyRoll, bActiveTurn ? RollTarget : 0.f, FilterDt, TurnRollSpeed * Recovery);
				CurrentTurnCurl = FMath::Lerp(CurrentTurnCurl, bActiveTurn ? CurlTarget : 0.f, 1.f - FMath::Exp(-7.f * FilterDt));
				const bool bHipEntering = FMath::Abs(HipTarget) > FMath::Abs(CurrentHipRoll) && HipTarget * CurrentHipRoll >= 0.f;
				CurrentHipRoll = FMath::FInterpTo(CurrentHipRoll, HipTarget, FilterDt, bHipEntering ? 3.5f : 6.f);
				bTurnPoseDecaying = FMath::Abs(CurrentBodyRoll) < FMath::Abs(PreviousRoll);
				CurrentLegTuck = FMath::Lerp(CurrentLegTuck, TuckTarget,
					1.f - FMath::Exp(-FilterDt * (TuckTarget > CurrentLegTuck ? 8.5f : 5.f)));
			}
			if (bReplayPlayback && bReplayHasBodyRoll)
			{
				CurrentBodyRoll = ReplayBodyRoll;
				CurrentHipRoll = FMath::Clamp(ReplayBodyRoll * 0.65f, -58.f, 58.f);
				CurrentTurnCurl = FMath::Clamp(ReplayBodyRoll * 0.35f, -38.f, 38.f);
			}
			const float ArmDrive = bReleaseStep ? 0.f : FMath::SmoothStep(0.05f, 0.65f, FMath::Abs(Input));
			const float ArmTarget = FMath::SmoothStep(0.f, 1.f, ArmDrive) * Flatness * (bAtSurface ? 0.55f : 1.f);
			// Invert smoothstep so the phase filter still eases at both ends and reaches the exact amplitude.
			const float ArmPhaseTarget = 0.5f - FMath::Sin(FMath::Asin(1.f - 2.f * ArmTarget) / 3.f);
			FreeArmSweepPhase = FMath::FInterpConstantTo(FreeArmSweepPhase, ArmPhaseTarget, FilterDt, 1.f / 0.36f);
			CurrentFreeArmSweep = FMath::SmoothStep(0.f, 1.f, FreeArmSweepPhase);
			if (bHoldSignalPose)
			{
				CurrentLegTuck = 0.f;
				CurrentFreeArmSweep = 0.f;
				FreeArmSweepPhase = 0.f;
				CurrentLegFloorLiftL = CurrentLegFloorLiftR = 0.f;
				CurrentLegSurfaceDropL = CurrentLegSurfaceDropR = 0.f;
				CurrentLegExtraSepDeg = 0.f;
			}
		}
		else
		{
			ResetTurnVisualState();
			bTurnStateValid = true;
		}
	}

	// Base mannequin orientation, then tilt about the actor's right axis (gameplay-invariant).
	const FQuat Base = FRotator(0.f, -90.f, 0.f).Quaternion();
	const FQuat Tilt(FVector::RightVector, FMath::DegreesToRadians(CurrentTilt));
	const FQuat Final = Tilt * Base;
	const FVector Centre = Tilt.RotateVector(FVector(0.f, 0.f, MeshHalfHeight));
	GetMesh()->SetRelativeRotation(Final);
	GetMesh()->SetRelativeLocation(-Centre);
}

void ASnorkelerCharacter::ResetTurnVisualState()
{
	CurrentTurnDrive = 0.f;
	CurrentBodyRoll = 0.f;
	CurrentEffectiveRoll = 0.f;
	CurrentEffectiveHipRoll = 0.f;
	CurrentHipRoll = 0.f;
	CurrentLegTurnDrive = 0.f;
	CurrentLegTuck = 0.f;
	CurrentLegFloorLiftL = 0.f;
	CurrentLegFloorLiftR = 0.f;
	CurrentLegSurfaceDropL = 0.f;
	CurrentLegSurfaceDropR = 0.f;
	CurrentLegExtraSepDeg = 0.f;
	CurrentTurnArcDeg = 0.f;
	CurrentTurnCurl = 0.f;
	CurrentCarryBlend = 0.f;
	CurrentEffectiveCurl = 0.f;
	CurrentFreeArmSweep = 0.f;
	FreeArmSweepPhase = 0.f;
	FreeArmAvoidance = 0.f;
	UpperFloorTurnScale = 1.f;
	TurnGirdleOffset = FVector::ZeroVector;
	VisualYawRate = 0.f;
	LastTurnInput = 0.f;
	TurnInputGap = 0.f;
	TurnRecoveryTime = TurnRampSeconds;
	TurnReleaseProgress = 1.f;
	TurnReleaseSpeed = 0.f;
	TurnReleaseWeight = 0.f;
	bTurnPoseDecaying = false;
	SteadyTurnSeconds = 0.f;
	LastTurnShoulderShiftCm = 0.f;
	LastTurnGirdleShiftCm = 0.f;
	LastUnsupportedTurnRoll = 0.f;
	bLastTurnRollCutByReach = false;
	bLastTurnRollCutByHeadKit = false;
	bLastTurnRollCutByFloor = false;
	bTurnStateValid = false;
}

void ASnorkelerCharacter::UpdateSkinWetness(float DeltaSeconds)
{
	if (!FApp::CanEverRender()) { return; }
	const ESwimState State = GetSwimState();
	if (State == ESwimState::Underwater)
	{
		bHasBeenInWater = true;
		// Submerged skin should look soft, not glossy.
		SkinWetness = FMath::FInterpTo(SkinWetness, 0.f, DeltaSeconds, 8.f);
	}
	else if (State == ESwimState::Surface)
	{
		bHasBeenInWater = true;
		// Above-water shoulders/head of a swimmer in the pool glisten.
		SkinWetness = FMath::FInterpTo(SkinWetness, 0.85f, DeltaSeconds, 4.f);
	}
	else
	{
		// On deck: trigger wet gloss ONCE on exiting the water, then dry monotonically to 0.
		if (bHasBeenInWater)
		{
			if (PrevWetSwimState != ESwimState::None) { SkinWetness = 0.95f; }
			SkinWetness = FMath::FInterpConstantTo(SkinWetness, 0.f, DeltaSeconds, 1.f / 35.f);
		}
		else
		{
			SkinWetness = 0.f;
		}
	}
	PrevWetSwimState = State;

	if (FMath::Abs(SkinWetness - LastPushedSkinWetness) > 0.01f)
	{
		LastPushedSkinWetness = SkinWetness;
		auto PushWet = [this](UProceduralMeshComponent* Comp)
		{
			if (!Comp) { return; }
			if (UMaterialInstanceDynamic* MID = Cast<UMaterialInstanceDynamic>(Comp->GetMaterial(0)))
			{
				MID->SetScalarParameterValue(TEXT("Wetness"), SkinWetness);
			}
		};
		PushWet(SkinnedBody);
		PushWet(HeadSkin);
	}
}

void ASnorkelerCharacter::SetAmbienceMuted(bool bMuted)
{
	bAmbienceMuted = bMuted;
	// Muted: both WAV beds to zero and the procedural water voice silenced through its own audio
	// component's multiplier (its MasterVolume is re-read every tick, so it is left alone). Unmuted:
	// the beds go straight back to the levels UpdateAmbience would settle at for the current depth,
	// so there is no fade-in from silence; UpdateAmbience resumes the fine control next tick.
	if (SurfaceAmbience)
	{
		SurfaceAmbience->SetVolumeMultiplier(bMuted ? 0.f : SurfaceAmbienceVolume * (1.f - UnderwaterBlend));
	}
	if (UnderwaterAmbience)
	{
		UnderwaterAmbience->SetVolumeMultiplier(bMuted ? 0.f : UnderwaterAmbienceVolume * UnderwaterBlend);
	}
	if (WaterAudio)
	{
		WaterAudio->SetVolumeMultiplier(bMuted ? 0.f : 1.f);
	}
}

void ASnorkelerCharacter::UpdateAmbience(float DeltaSeconds)
{
	// Silenced from outside (the camera rig setup): the beds stay at zero until SetAmbienceMuted(false).
	if (bAmbienceMuted) { return; }
	const float Under = UnderwaterBlend;
	// With the procedural water voice running (docs/audio.md) the underwater sound is its job: the WAV
	// surface bed drops to faint distant air (SurfaceAmbienceWaterVoiceScale) and closes down through a
	// low-pass as the ears go under, instead of being a constant noise wash on top of the water voice.
	const bool bWaterVoice = WaterAudio && WaterAudio->IsVoiceRunning();
	if (SurfaceAmbience->IsPlaying())
	{
		const float SurfaceTarget = bWaterVoice
			? SurfaceAmbienceVolume * SurfaceAmbienceWaterVoiceScale * FMath::Lerp(1.f, SurfaceAmbienceMuffledVolume, Under)
			: SurfaceAmbienceVolume * (1.f - Under);
		SurfaceAmbience->SetVolumeMultiplier(FMath::FInterpTo(SurfaceAmbience->VolumeMultiplier, SurfaceTarget, DeltaSeconds, AmbienceFadeSpeed));
		if (bWaterVoice)
		{
			// Log-interpolated so the muffle sweeps evenly; only re-sent when it moves by more than 2%.
			const float Cutoff = FMath::Exp(FMath::Lerp(FMath::Loge(20000.f), FMath::Loge(FMath::Max(SurfaceAmbienceMuffledCutoff, 20.f)), Under));
			if (FMath::Abs(Cutoff - SurfaceAmbienceCutoffSent) > SurfaceAmbienceCutoffSent * 0.02f)
			{
				SurfaceAmbience->SetLowPassFilterEnabled(true);
				SurfaceAmbience->SetLowPassFilterFrequency(Cutoff);
				SurfaceAmbienceCutoffSent = Cutoff;
			}
		}
	}
	if (UnderwaterAmbience->IsPlaying())
	{
		UnderwaterAmbience->SetVolumeMultiplier(FMath::FInterpTo(UnderwaterAmbience->VolumeMultiplier, UnderwaterAmbienceVolume * Under, DeltaSeconds, AmbienceFadeSpeed));
	}
}
