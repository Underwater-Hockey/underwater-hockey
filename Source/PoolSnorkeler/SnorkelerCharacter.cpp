#include "SnorkelerCharacter.h"
#include "PoolSnorkeler.h"
#include "OlympicPoolActor.h"
#include "PuckActor.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerPlayerProfile.h"
#include "SnorkelerWaterAudio.h"
#include "SnorkelerStickMesh.h"
#include "SnorkelerGearMesh.h"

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
#include "HAL/IConsoleManager.h"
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
	return SnorkelerMovement ? SnorkelerMovement->GetSwimState() : ESwimState::None;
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
	if (!bAiPawn && !bReferee && bUsePlayerProfile && FApp::CanEverRender())
	{
		BodyType = USnorkelerPlayerProfile::GetBodyType();
		Handedness = USnorkelerPlayerProfile::GetHandedness();
		PreferredPosition = USnorkelerPlayerProfile::GetPreferredPosition();
	}
	else if (bAiPawn && bPickBodyTypeByName)
	{
		BodyType = PickBodyTypeForName(Skills.Name.IsEmpty() ? GetName() : Skills.Name);
	}
	ResolveBodyShapes();                   // low-poly sphere / cylinder if build_level.py made them
	ResolveBodyAssets();
	ApplyHandednessRig();                  // pusher onto the left hand for a left-hander (after the mannequin check)
	RebuildSkinnedBody();                  // generated skin-and-suit body + head (needs bReferee, a renderer, no mannequin)
	ApplyGearMaterials();
	if (bReferee) { ApplyRefereeKit(); }   // after the team tints: red cap, orange gloves, vest (SnorkelerCharacterReferee.cpp)
	// After the referee kit, so the vest and the open right hand it builds are covered too. The AI
	// and referee pawns lose their dynamic shadows here: 15 of the 16 pawns in the worst case, which
	// is where most of the shadow-depth pass goes (docs/ios_rendering.md).
	if (bAiPawn || bReferee) { bCastBodyShadows = false; }
	ApplyBodyShadowSettings();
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
	Gear(TEXT("SnorkelTube"), Cyl,    FVector(4.f, -11.5f, 13.f), FRotator::ZeroRotator, FVector(0.027f, 0.027f, 0.30f), true);
	// NB SnorkelTop is a GAMEPLAY component as well as a visual one - UBreathComponent reads its
	// world Z to decide whether the snorkel is under the surface. The LOD only ever hides it
	// (SetVisibility), so its transform keeps updating and breathing is bit-identical at every tier.
	Gear(TEXT("SnorkelTop"),  Sphere, FVector(4.f, -11.5f, 28.f), FRotator::ZeroRotator, FVector(0.04f, 0.04f, 0.05f), true);
	// Water-polo cap with rigid ear guards, fitted over the generated head: the cranium stays inside the
	// cap's ellipsoid above the ears and down to the nape, and the face comes out through its front
	// under the mask. The skull reaches at most 0.88 of the ellipsoid (in squared normalised radius),
	// which is inside the flat facets of SM_SphereLow (12 x 8, up to ~5% under the true surface), so
	// no skin shows through the low-poly cap. The guards sit on the sides of the head at ear height.
	Gear(TEXT("Cap"),     Sphere, FVector(-1.f, 0.f, 4.5f),   FRotator::ZeroRotator,    FVector(0.226f, 0.19f, 0.19f),  false);
	Gear(TEXT("CapEarL"), Cyl,    FVector(-1.f, -9.2f, 0.5f), FRotator(0.f, 0.f, 90.f), FVector(0.09f, 0.09f, 0.035f), true);
	Gear(TEXT("CapEarR"), Cyl,    FVector(-1.f,  9.2f, 0.5f), FRotator(0.f, 0.f, 90.f), FVector(0.09f, 0.09f, 0.035f), true);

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
		UStaticMesh* const Blade = SnorkelerGearMesh::GetFinBlade();
		for (UStaticMeshComponent* Part : FinMeshes)
		{
			if (!Part) { continue; }
			const FString N = Part->GetName();
			if (N.StartsWith(TEXT("FinPocket")))       { UseGenerated(Part, Pocket); }
			else if (N.StartsWith(TEXT("FinBladeA")))  { UseGenerated(Part, Blade); }
			else if (N.StartsWith(TEXT("FinBladeB")) && Blade) { Part->SetStaticMesh(nullptr); }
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
			if (C && static_cast<bool>(C->CastShadow) != bShadow) { C->SetCastShadow(bShadow); }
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
	float T1 = DetailTier1Distance;
	float T2 = FMath::Max(DetailTier2Distance, DetailTier1Distance);
	if (CurrentDetailTier >= 1) { T1 -= DetailTierHysteresis; }
	if (CurrentDetailTier >= 2) { T2 -= DetailTierHysteresis; }

	const float Distance = static_cast<float>(FVector::Dist(CamMgr->GetCameraLocation(), GetActorLocation()));
	const int32 Tier = (Distance > T2) ? 2 : ((Distance > T1) ? 1 : 0);
	SetDetailTier(Tier);

	// Very near the lens the skin itself gets the denser mesh. In the mask view the camera sits inside
	// this pawn's own head, and what it shows is the arms and hands, so that counts as near too.
	const float CloseUp = CloseUpMeshDistance + (bCloseUpMesh ? CloseUpMeshHysteresis : 0.f);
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

FLinearColor ASnorkelerCharacter::ResolveSkinColor() const
{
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
	if (!bVaryBuild || (!bAiPawn && !bReferee)) { return ESnkBuild::Athletic; }
	// Half the swimmers are athletic, a quarter lean and a quarter stocky, by a salted name hash like the
	// body type's. Looks only: nothing in the movement or the skills reads it.
	const uint32 Roll = FCrc::StrCrc32(*((Skills.Name.IsEmpty() ? GetName() : Skills.Name) + TEXT("#build"))) % 4u;
	return (Roll < 2u) ? ESnkBuild::Athletic : ((Roll == 2u) ? ESnkBuild::Lean : ESnkBuild::Stocky);
}

int32 ASnorkelerCharacter::ResolveFace() const
{
	if (!bAiPawn && !bReferee) { return FMath::Clamp(FaceShape, 0, FSnkHeadOptions::NumFaces - 1); }
	const uint32 Hash = FCrc::StrCrc32(*((Skills.Name.IsEmpty() ? GetName() : Skills.Name) + TEXT("#face")));
	return static_cast<int32>(Hash % static_cast<uint32>(FSnkHeadOptions::NumFaces));
}

void ASnorkelerCharacter::ResolveFaceColors(FLinearColor& OutHair, FLinearColor& OutEyes) const
{
	OutHair = HairColor;
	OutEyes = EyeColor;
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
	OutHair = Hairs[Hash % (bFair ? static_cast<uint32>(UE_ARRAY_COUNT(Hairs)) : 2u)];
	OutEyes = Eyes[(Hash >> 8) % (bFair ? static_cast<uint32>(UE_ARRAY_COUNT(Eyes)) : 2u)];
}

float ASnorkelerCharacter::ResolveStubble() const
{
	if (BodyType == ESnorkelerBodyType::Female) { return 0.f; }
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

void ASnorkelerCharacter::UpdateSkinnedBody(float DeltaSeconds)
{
	if (!SkinnedBody || !SkinnedBodyMesh.IsValid() || bHasSkeletalBody) { return; }

	// Rate: every tick up close; at most 30 Hz from tier 1 and 15 Hz from tier 2, where a limb is a few
	// pixels; 4 Hz while nothing has drawn the body for a quarter of a second (off screen or behind
	// the camera), which keeps its bounds near enough to the pose for it to be found again.
	SkinUpdateAge += DeltaSeconds;
	if (!bSkinPoseDirty)
	{
		const float Interval = (CurrentDetailTier >= 2) ? (1.f / 15.f) : ((CurrentDetailTier == 1) ? (1.f / 30.f) : 0.f);
		if (SkinUpdateAge < Interval) { return; }
		if (SkinUpdateAge < 0.25f && !SkinnedBody->WasRecentlyRendered(0.25f)) { return; }
	}
	SkinUpdateAge = 0.f;
	bSkinPoseDirty = false;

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
	for (int32 Bone = 1; Bone < NumBones; ++Bone)
	{
		BoneLocal[Bone] = Joints[Bone] ? Joints[Bone]->GetRelativeTransform()
			: FTransform(FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(Bone)));
		BoneBody[Bone] = BoneLocal[Bone] * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(Bone)];
	}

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
	UMaterialInterface* FinCol = MID(FLinearColor(0.90f, 0.78f, 0.05f), 0.45f);   // high-visibility yellow blades
	// CMAS caps are white or black by team; the AI opponent plays Black, so its cap, suit and glove
	// are tinted from the Gear|Team colours and read as a different swimmer at a glance.
	const bool bBlackTeam = (Team == EUwhTeam::Black);
	UMaterialInterface* Suit   = MID(bBlackTeam ? BlackTeamSuitColor : WhiteTeamSuitColor, 0.6f);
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
	UMaterialInterface* GloveCol = MID(bBlackTeam ? BlackTeamGloveColor : GloveColor, 0.55f);  // contrasting, never orange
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
	KickPhase = FMath::Fmod(KickPhase + 2.f * UE_PI * KickHz * DeltaSeconds, 2.f * UE_PI);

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
	SetPitch(JointHipL,  FMath::Lerp(WalkHipLDeg,  SwimHipL,  SwimBlend));
	SetPitch(JointHipR,  FMath::Lerp(WalkHipRDeg,  SwimHipR,  SwimBlend));
	SetPitch(JointKneeL, FMath::Lerp(WalkKneeLDeg, SwimKneeL, SwimBlend));
	SetPitch(JointKneeR, FMath::Lerp(WalkKneeRDeg, SwimKneeR, SwimBlend));
	SetPitch(FootGearL,  FMath::Lerp(WalkAnkLDeg,  SwimAnkL,  SwimBlend));
	SetPitch(FootGearR,  FMath::Lerp(WalkAnkRDeg,  SwimAnkR,  SwimBlend));

	// ---- arms ---------------------------------------------------------------
	const float Scull = SwimTrailArmScull * FMath::Sin(KickPhase * 0.5f) * KickWeight;
	// Stick arm. Underwater it is held forward toward the tile (SwimStickArmPitch). At the surface that
	// same pitch pointed the arm up and out of the water - a floating swimmer is nearly upright
	// (SurfaceIdleTilt 22) - so there the arm hangs DOWN into the water instead. With the tilt about
	// the body's right axis, the arm's world direction depends only on (pitch - tilt): pitch == tilt
	// points straight down, and SurfaceStickArmForwardAngle tips it that far forward of vertical,
	// whatever the surface tilt is doing. PoseStickShoulder's interp blends the change of state.
	const float StickArmPitch = (GetSwimState() == ESwimState::Surface)
		? CurrentTilt + SurfaceStickArmForwardAngle
		: SwimStickArmPitch;
	// Every arm pose below is in the right-handed frame the tunables are written in (stick arm = the
	// right arm's values, free arm = the left's); ToHandSide mirrors them onto the other arms for a
	// left-hander when they are written to the joints.
	const bool bLeftHand = IsLeftHanded();
	const FRotator SwimStickShoulder(StickArmPitch, 0.f, SwimStickArmRoll);
	const FRotator SwimFreeShoulder(SwimTrailArmPitch + Scull, 0.f, SwimTrailArmRoll);
	const FRotator SwimStickElbow(SwimStickElbowBend, 0.f, 0.f);
	const FRotator SwimFreeElbow(SwimTrailElbowBend, 0.f, 0.f);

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
	if (StickReachSeconds > UE_KINDA_SMALL_NUMBER && StickReachAge < StickReachSeconds)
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
		UE_LOG(LogSnorkeler, Log, TEXT("Flick %.0f cm (peak %.0f cm, power %.0f%%) along %s [%s]"),
			Range, Peak, RangeFraction * 100.f, *Dir.ToCompactString(), *Skills.Name);
	}
	else
	{
		float Range = (Skills.BumpDistance > 0.f) ? Skills.BumpDistance : Held->BumpDistance;
		if (WantedRange >= 0.f) { Range = FMath::Clamp(WantedRange, 30.f, Range); }
		Held->Bump(Dir, Range);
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

	// Base mannequin orientation, then tilt about the actor's right axis. Pivot around the body centre.
	// Convention: FQuat(RightVector, T) sends the mesh's +Z (head) to (sin T, 0, cos T) in actor space,
	// so POSITIVE CurrentTilt swings the head toward actor +X (forward) - i.e. the head leads, never the feet.
	const FQuat Base = FRotator(0.f, -90.f, 0.f).Quaternion();
	const FQuat Tilt(FVector::RightVector, FMath::DegreesToRadians(CurrentTilt));
	const FQuat Final = Tilt * Base;
	const FVector Centre = Tilt.RotateVector(FVector(0.f, 0.f, MeshHalfHeight));
	GetMesh()->SetRelativeRotation(Final);
	GetMesh()->SetRelativeLocation(-Centre);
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
