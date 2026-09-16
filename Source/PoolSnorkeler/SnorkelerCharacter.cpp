#include "SnorkelerCharacter.h"
#include "PoolSnorkeler.h"
#include "OlympicPoolActor.h"
#include "PuckActor.h"
#include "SnorkelerGameMode.h"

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
	TEXT("   0: full detail (72 static mesh components per pawn)\n")
	TEXT("   1: no fingers / glove padding / stick detail / mask + snorkel + ear detail (37)\n")
	TEXT("   2: tier 1 plus no hands at all (33)"),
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
	Out.SwimSpeed = Rng.FRandRange(125.f, 175.f);            // +/- 17% on the 150 cm/s cruise
	Out.SprintMultiplier = Rng.FRandRange(1.4f, 1.8f);
	Out.FlickDistance = Rng.FRandRange(95.f, 160.f);         // ~3 ft to ~5 ft
	Out.BumpDistance = Rng.FRandRange(100.f, 150.f);
	Out.Reach = Rng.FRandRange(125.f, 175.f);                // BladeReach follows at 0.3x (see ApplySkills)
	Out.LungCapacitySeconds = Rng.FRandRange(18.f, 32.f);
	Out.AirRecoverySeconds = Rng.FRandRange(3.f, 6.f);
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
// Lifecycle
// ---------------------------------------------------------------------------
void ASnorkelerCharacter::BeginPlay()
{
	Super::BeginPlay();
	ResolveBodyShapes();                   // low-poly sphere / cylinder if build_level.py made them
	ResolveBodyAssets();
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
		if (USoundBase* S = SurfaceAmbienceSound.LoadSynchronous())
		{
			SurfaceAmbience->SetSound(S);
			SurfaceAmbience->SetVolumeMultiplier(SurfaceAmbienceVolume);
			SurfaceAmbience->Play();
		}
		if (USoundBase* S = UnderwaterAmbienceSound.LoadSynchronous())
		{
			UnderwaterAmbience->SetSound(S);
			UnderwaterAmbience->SetVolumeMultiplier(0.f);
			UnderwaterAmbience->Play();
		}
		// Both cameras get the same underwater blendable and the same cheap grade under it, so the
		// tint / caustics work whichever view the player is in; only the vignette differs (the FPV one
		// is the mask border).
		ConfigureCameraPostProcess(FollowCamera, false);
		ConfigureCameraPostProcess(FirstPersonCamera, true);
		// Apply the persisted view choice (third person unless someone flipped bFirstPerson in defaults).
		SetFirstPerson(bFirstPerson);
	}
	else
	{
		bFirstPerson = false;
		// No camera, and no per-frame collision probe for a boom nobody looks through.
		if (FollowCamera)      { FollowCamera->SetActive(false); }
		if (FirstPersonCamera) { FirstPersonCamera->SetActive(false); }
		if (CameraBoom)        { CameraBoom->SetComponentTickEnabled(false); }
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
	UpdateMeshPose(DeltaSeconds);
	UpdateBodyAnimation(DeltaSeconds);
	UpdateSignalPose(DeltaSeconds);   // referee hand signals override the arm joints just written (SnorkelerCharacterReferee.cpp)
	UpdateGear();
	// Distance LOD: re-measured every DetailLodInterval (0.25 s), not every frame, and a no-op when
	// the tier does not change. Presentation only - it hides visual meshes and never touches a
	// component gameplay reads (StickBladeTip and SnorkelTop keep their transforms either way).
	UpdateDetailLod(DeltaSeconds);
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
// Range is measured from the blade tip, not the body, because that is what actually reaches the
// puck (the carrier holds it 5 cm off their own blade's inner face). StealRadius is 12 in, about
// a blade and a half - close enough that it takes a real approach, loose enough that the two
// pushers do not have to touch.
// ---------------------------------------------------------------------------
APuckActor* ASnorkelerCharacter::FindStealTarget(float& OutDistance) const
{
	OutDistance = 0.f;
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }

	const FVector Blade = StickBladeTip ? StickBladeTip->GetComponentLocation() : GetStickPoint();

	APuckActor* Best = nullptr;
	float BestDist = StealRadius;
	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		APuckActor* P = *It;
		if (!P) { continue; }
		const ASnorkelerCharacter* Holder = P->GetCarrier();
		if (!Holder || Holder == this) { continue; }   // loose pucks are a pick-up, not a steal
		if (Holder->bReferee) { continue; }            // the referee carrying it back is never a target
		const float D = static_cast<float>(FVector::Dist(Blade, P->GetActorLocation()));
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
	float Dist = 0.f;
	return FindStealTarget(Dist) != nullptr;
}

bool ASnorkelerCharacter::TryStealPuck()
{
	// Dead ball: nobody plays the puck between a goal and the buzzer (docs/referees.md), and a
	// referee never takes it off anybody.
	if (bReferee) { return false; }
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

	// Wind-up blend for the pusher; UpdateGear reads it next frame.
	FlickWindupBlend = FMath::FInterpTo(FlickWindupBlend, bFlickPrimed ? 1.f : 0.f, DeltaSeconds, FlickWindupSpeed);

	if (APuckActor* Held = CarriedPuck.Get())
	{
		// Priming is timed here rather than in the input handler: Enhanced Input hands the callback
		// no delta, and a per-frame clock also primes correctly if the puck is picked up mid-hold.
		if (bStickHeld && !bFlickPrimed && bAtBottom && StickHeldSeconds() >= FlickHoldTime)
		{
			bFlickPrimed = true;
			UE_LOG(LogSnorkeler, Log, TEXT("Flick primed"));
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
// Everything below is built from engine primitives in the constructor. Body
// space (BodyRoot and every joint under it at rest) is +X forward, +Y right,
// +Z up, origin at the soles. Limbs hang along their parent's -Z, so a positive
// pitch on a joint swings that limb forward.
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

	// ---- flesh and suit -----------------------------------------------------
	PrimitiveBody.Add(MakePart(this, TEXT("PB_Hips"),   Cyl,    JointPelvis, FVector(0.f, 0.f, -4.f),  FRotator::ZeroRotator, FVector(0.30f, 0.21f, 0.22f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_Belly"),  Cyl,    JointSpine,  FVector(0.f, 0.f, 20.f),  FRotator::ZeroRotator, FVector(0.31f, 0.215f, 0.30f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_Chest"),  Cyl,    JointChest,  FVector(0.f, 0.f, -12.f), FRotator::ZeroRotator, FVector(0.36f, 0.245f, 0.30f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ChestTop"), Sphere, JointChest, FVector(0.f, 0.f, 0.f),  FRotator::ZeroRotator, FVector(0.34f, 0.235f, 0.20f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_Neck"),   Cyl,    JointNeck,   FVector(0.f, 0.f, 8.f),   FRotator::ZeroRotator, FVector(0.105f, 0.105f, 0.17f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_Head"),   Sphere, HeadGear,    FVector(0.f, 0.f, 0.f),   FRotator::ZeroRotator, FVector(0.205f, 0.21f, 0.24f)));

	PrimitiveBody.Add(MakePart(this, TEXT("PB_ShoulderL"), Sphere, JointShoulderL, FVector::ZeroVector, FRotator::ZeroRotator, FVector(0.135f, 0.135f, 0.135f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ShoulderR"), Sphere, JointShoulderR, FVector::ZeroVector, FRotator::ZeroRotator, FVector(0.135f, 0.135f, 0.135f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_UpperArmL"), Cyl, JointShoulderL, FVector(0.f, 0.f, -15.f), FRotator::ZeroRotator, FVector(0.105f, 0.105f, 0.30f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_UpperArmR"), Cyl, JointShoulderR, FVector(0.f, 0.f, -15.f), FRotator::ZeroRotator, FVector(0.105f, 0.105f, 0.30f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ElbowL"), Sphere, JointElbowL, FVector::ZeroVector, FRotator::ZeroRotator, FVector(0.095f, 0.095f, 0.095f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ElbowR"), Sphere, JointElbowR, FVector::ZeroVector, FRotator::ZeroRotator, FVector(0.095f, 0.095f, 0.095f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ForearmL"), Cyl, JointElbowL, FVector(0.f, 0.f, -13.5f), FRotator::ZeroRotator, FVector(0.09f, 0.09f, 0.27f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ForearmR"), Cyl, JointElbowR, FVector(0.f, 0.f, -13.5f), FRotator::ZeroRotator, FVector(0.09f, 0.09f, 0.27f)));

	PrimitiveBody.Add(MakePart(this, TEXT("PB_ThighL"), Cyl, JointHipL, FVector(0.f, 0.f, -21.f), FRotator::ZeroRotator, FVector(0.155f, 0.155f, 0.42f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ThighR"), Cyl, JointHipR, FVector(0.f, 0.f, -21.f), FRotator::ZeroRotator, FVector(0.155f, 0.155f, 0.42f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_KneeL"), Sphere, JointKneeL, FVector::ZeroVector, FRotator::ZeroRotator, FVector(0.125f, 0.125f, 0.125f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_KneeR"), Sphere, JointKneeR, FVector::ZeroVector, FRotator::ZeroRotator, FVector(0.125f, 0.125f, 0.125f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ShinL"), Cyl, JointKneeL, FVector(0.f, 0.f, -20.f), FRotator::ZeroRotator, FVector(0.125f, 0.125f, 0.40f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_ShinR"), Cyl, JointKneeR, FVector(0.f, 0.f, -20.f), FRotator::ZeroRotator, FVector(0.125f, 0.125f, 0.40f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_FootL"), Cube, FootGearL, FVector(7.f, 0.f, -3.5f), FRotator::ZeroRotator, FVector(0.20f, 0.09f, 0.06f)));
	PrimitiveBody.Add(MakePart(this, TEXT("PB_FootR"), Cube, FootGearR, FVector(7.f, 0.f, -3.5f), FRotator::ZeroRotator, FVector(0.20f, 0.09f, 0.06f)));

	// ---- hands --------------------------------------------------------------
	// Hand space (a hand joint at rest): +X = thumb side (anterior), +Y = right, -Z = along the
	// fingers. A right hand hanging at the flank has its palm facing -Y, a left hand +Y; PalmSign
	// is that direction, so the same code builds both. Fingers curl toward the palm, which is a
	// rotation about the hand's own X axis - and a positive UE roll sends -Z toward -Y, so the
	// curl angle is measured with PalmSign folded into the Y component.
	//
	// Per hand: 1 palm + 1 thenar pad + 2 thumb segments + 4 fingers x 2 segments (+2 glove
	// padding boxes on the stick hand) = 12-14 boxes. Trivial poly count, all engine primitives.
	auto Seg = [&](const FString& Name, USceneComponent* Parent, const FVector& Start, const FVector& Dir,
				   float Len, float Width, float Thick) -> FVector
	{
		const FVector D = Dir.GetSafeNormal();
		const FVector Mid = Start + D * (Len * 0.5f);
		// MakeFromZ puts local +Z on -D, so the box's local -Z (its "length" axis) runs along D.
		UStaticMeshComponent* C = MakePart(this, *Name, Cube, Parent, Mid,
			FRotationMatrix::MakeFromZ(-D).Rotator(),
			FVector(Width * 0.01f, Thick * 0.01f, Len * 0.01f));
		HandMeshes.Add(C);
		// Every Seg call is a finger or thumb segment - 1.5-4 cm boxes, sub-pixel past ~8 m, so they
		// are the first thing the distance LOD drops (docs/ios_rendering.md).
		DetailTier1Parts.Add(C);
		return Start + D * Len;
	};

	auto BuildHand = [&](USceneComponent* HandJoint, const TCHAR* Prefix, float PalmSign, float Curl, bool bPadded)
	{
		if (!HandJoint) { return; }
		const float PalmLen = 9.f;          // wrist -> knuckles
		const float PalmBreadth = 8.f;      // index -> little finger
		const float PalmThick = 2.5f;

		// Palm and thenar are the hand's silhouette: they survive tier 1 and only go at tier 2,
		// where the whole hand disappears.
		UStaticMeshComponent* Palm = MakePart(this, *FString::Printf(TEXT("%sPalm"), Prefix), Cube, HandJoint,
			FVector(0.4f, 0.f, -(PalmLen * 0.5f + 1.f)), FRotator::ZeroRotator,
			FVector(PalmBreadth * 0.01f, PalmThick * 0.01f, PalmLen * 0.01f));
		HandMeshes.Add(Palm);
		DetailTier2Parts.Add(Palm);

		if (bPadded)
		{
			// Padded back-of-hand panel and a knuckle bar - the abrasion protection that makes the
			// glove a load-bearing floor contact rather than just a grip.
			UStaticMeshComponent* Pad = MakePart(this, *FString::Printf(TEXT("%sPad"), Prefix), Cube, HandJoint,
				FVector(0.4f, -PalmSign * 1.85f, -5.0f), FRotator::ZeroRotator, FVector(0.078f, 0.014f, 0.076f));
			UStaticMeshComponent* Knuckle = MakePart(this, *FString::Printf(TEXT("%sKnuckle"), Prefix), Cube, HandJoint,
				FVector(0.4f, -PalmSign * 1.4f, -9.7f), FRotator::ZeroRotator, FVector(0.078f, 0.026f, 0.030f));
			HandMeshes.Add(Pad);
			HandMeshes.Add(Knuckle);
			DetailTier1Parts.Add(Pad);
			DetailTier1Parts.Add(Knuckle);
		}

		// Thenar eminence + thumb: leans off the index side and folds toward the palm.
		UStaticMeshComponent* Thenar = MakePart(this, *FString::Printf(TEXT("%sThenar"), Prefix), Sphere, HandJoint,
			FVector(3.0f, PalmSign * 0.8f, -3.6f), FRotator::ZeroRotator, FVector(0.036f, 0.032f, 0.050f));
		HandMeshes.Add(Thenar);
		DetailTier2Parts.Add(Thenar);
		{
			const float C0 = FMath::DegreesToRadians(FMath::Lerp(20.f, 64.f, Curl));
			const float C1 = FMath::DegreesToRadians(FMath::Lerp(40.f, 118.f, Curl));
			FVector P(3.6f, PalmSign * 1.2f, -2.6f);
			P = Seg(FString::Printf(TEXT("%sThumb0"), Prefix), HandJoint, P,
				FVector(0.45f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), 4.0f, 2.0f, 1.9f);
			Seg(FString::Printf(TEXT("%sThumb1"), Prefix), HandJoint, P,
				FVector(0.25f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), 3.2f, 1.8f, 1.7f);
		}

		// Four fingers, index (+X) to little (-X).
		const float FingerX[4]    = {  2.7f,  0.9f, -0.9f, -2.7f };
		const float FingerLen0[4] = {  3.9f,  4.2f,  4.0f,  3.4f };
		const float FingerLen1[4] = {  3.1f,  3.4f,  3.2f,  2.7f };
		const float FingerW[4]    = {  1.7f,  1.7f,  1.6f,  1.4f };
		for (int32 F = 0; F < 4; ++F)
		{
			const float C0 = FMath::DegreesToRadians(FMath::Lerp(14.f, 58.f, Curl));
			const float C1 = FMath::DegreesToRadians(FMath::Lerp(30.f, 122.f, Curl));
			FVector P(FingerX[F], PalmSign * 0.2f, -(PalmLen + 1.f));
			P = Seg(FString::Printf(TEXT("%sF%dA"), Prefix, F), HandJoint, P,
				FVector(0.f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), FingerLen0[F], FingerW[F], 1.6f);
			Seg(FString::Printf(TEXT("%sF%dB"), Prefix, F), HandJoint, P,
				FVector(0.f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), FingerLen1[F], FingerW[F] * 0.92f, 1.5f);
		}
	};

	BuildHand(JointHandL, TEXT("HandL_"),   1.f, 0.28f, false);   // free hand: relaxed, slightly open
	BuildHand(JointHandR, TEXT("GloveR_"), -1.f, 1.00f, true);    // stick hand: gloved, fingers wrapped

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
	// Mask + twin lens + strap, offsets relative to the skull centre.
	Gear(TEXT("Mask"),      Cube, FVector(9.5f, 0.f, 1.5f),  FRotator::ZeroRotator, FVector(0.05f, 0.19f, 0.085f),   false);
	Gear(TEXT("MaskLens"),  Cube, FVector(12.5f, 0.f, 1.5f), FRotator::ZeroRotator, FVector(0.012f, 0.165f, 0.065f), true);
	Gear(TEXT("MaskStrap"), Cyl,  FVector(0.5f, 0.f, 2.5f),  FRotator::ZeroRotator, FVector(0.245f, 0.245f, 0.03f),  true);
	// Short wide-bore snorkel down the left side of the head.
	{
		const FVector BendStart(9.f, -6.f, -5.5f), BendEnd(4.f, -11.5f, -1.5f);
		const FVector Dir = (BendEnd - BendStart);
		Gear(TEXT("SnorkelBend"), Cyl, (BendStart + BendEnd) * 0.5f,
			FRotationMatrix::MakeFromZ(Dir.GetSafeNormal()).Rotator(), FVector(0.027f, 0.027f, Dir.Size() / 100.f), true);
	}
	Gear(TEXT("SnorkelTube"), Cyl,    FVector(4.f, -11.5f, 13.f), FRotator::ZeroRotator, FVector(0.027f, 0.027f, 0.30f), true);
	// NB SnorkelTop is a GAMEPLAY component as well as a visual one - UBreathComponent reads its
	// world Z to decide whether the snorkel is under the surface. The LOD only ever hides it
	// (SetVisibility), so its transform keeps updating and breathing is bit-identical at every tier.
	Gear(TEXT("SnorkelTop"),  Sphere, FVector(4.f, -11.5f, 28.f), FRotator::ZeroRotator, FVector(0.04f, 0.04f, 0.05f), true);
	// Water-polo cap with rigid ear guards.
	Gear(TEXT("Cap"),     Sphere, FVector(-2.f, 0.f, 3.5f),  FRotator::ZeroRotator,    FVector(0.225f, 0.235f, 0.20f), false);
	Gear(TEXT("CapEarL"), Cyl,    FVector(-1.f, -11.f, 0.f), FRotator(0.f, 0.f, 90.f), FVector(0.09f, 0.09f, 0.035f),  true);
	Gear(TEXT("CapEarR"), Cyl,    FVector(-1.f,  11.f, 0.f), FRotator(0.f, 0.f, 90.f), FVector(0.09f, 0.09f, 0.035f),  true);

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
	//     +Y   the side the hook curves toward, i.e. the concave pushing face looks +Y
	//     +Z   up: the blade's 45 mm height, so the pushing face is a vertical wall
	// StickGripRotation seats that frame in the hand (roll 90 stands the blade up, pitch -18 is
	// the handle's cant off the across-the-palm axis) and is re-applied every tick by UpdateGear
	// so it can be tuned live in the details panel.
	StickRoot = MakeJoint(this, TEXT("StickRoot"), JointHandR, StickGripOffset);
	StickRoot->SetRelativeRotation(StickGripRotation);

	// Straight handle: 12.5 cm, rounded off with a butt swell, with two finger-groove ridges.
	StickMeshes.Add(MakePart(this, TEXT("StickHandle"), Cube, StickRoot, FVector::ZeroVector,
		FRotator::ZeroRotator, FVector(0.125f, 0.030f, 0.025f)));
	StickMeshes.Add(MakePart(this, TEXT("StickButt"), Sphere, StickRoot, FVector(-6.2f, 0.f, 0.f),
		FRotator::ZeroRotator, FVector(0.034f, 0.032f, 0.028f)));
	// Grooves and guard are 1.6-3.4 cm trim on a 35 cm stick: tier-1 detail.
	{
		UStaticMeshComponent* G0 = MakePart(this, TEXT("StickGroove0"), Cyl, StickRoot, FVector(-2.6f, 0.f, -1.0f),
			FRotator(0.f, 0.f, 90.f), FVector(0.016f, 0.016f, 0.032f));
		UStaticMeshComponent* G1 = MakePart(this, TEXT("StickGroove1"), Cyl, StickRoot, FVector(1.4f, 0.f, -1.0f),
			FRotator(0.f, 0.f, 90.f), FVector(0.016f, 0.016f, 0.032f));
		// Knuckle guard: the taller flange between the grip and the blade.
		UStaticMeshComponent* Guard = MakePart(this, TEXT("StickGuard"), Cube, StickRoot, FVector(7.4f, 0.f, 0.2f),
			FRotator::ZeroRotator, FVector(0.030f, 0.034f, 0.048f));
		StickMeshes.Add(G0);
		StickMeshes.Add(G1);
		StickMeshes.Add(Guard);
		DetailTier1Parts.Add(G0);
		DetailTier1Parts.Add(G1);
		DetailTier1Parts.Add(Guard);
	}

	// Blade: four overlapping 6 cm boxes stepped along a shallow arc that turns 56 deg toward -Y.
	// 4.8 cm of advance each gives ~19 cm of arc; 45 mm tall and 18 mm thick, so the concave (-Y)
	// face is a flat wall a puck can be cradled against. Overall span works out at ~35 cm, ~9.5 cm
	// of hook and 4.8 cm of height - just inside the CMAS 350 x 100 x 50 mm box.
	// The turn is NEGATIVE on purpose: a real pusher has "a hook at the end, curved towards the
	// player" (wiki.atlantissports.org/game/gear-setup/sticks), and the standard grip puts "the
	// stick's back-side ... facing the player ... the thumb pressed to the back-side (or hook-side)
	// of the stick's handle" (.../puck_handling/standard_grip). Combined with StickGripRotation's
	// pitch this lays the stick across the front of the swimmer at ~43 deg to the body axis with
	// the hook curling back and inward toward their chest, so the puck is cradled in the crook of
	// the hook rather than trapped on the far side of a forward-facing scoop.
	{
		const float BladeStartX = 9.0f;
		const float StepLen = 4.8f;
		const float TurnDeg = -14.f;
		const float SegLen = 6.0f;
		float Heading = 0.f;
		FVector2D P(BladeStartX, 0.f);
		for (int32 i = 0; i < 4; ++i)
		{
			const float MidDeg = Heading + TurnDeg * 0.5f;
			const float MidRad = FMath::DegreesToRadians(MidDeg);
			const FVector2D Dir(FMath::Cos(MidRad), FMath::Sin(MidRad));
			const FVector2D Centre2D = P + Dir * (StepLen * 0.5f);
			UStaticMeshComponent* Blade = MakePart(this, *FString::Printf(TEXT("StickBlade%d"), i), Cube, StickRoot,
				FVector(Centre2D.X, Centre2D.Y, 0.f), FRotator(0.f, MidDeg, 0.f),
				FVector(SegLen * 0.01f, 0.018f, 0.045f));
			StickMeshes.Add(Blade);
			// The four boxes overlap along the arc, so one of them alone still reads as a blade at
			// distance: keep Blade0 at every tier and drop the three that only round off the hook.
			if (i > 0) { DetailTier1Parts.Add(Blade); }
			P += Dir * StepLen;
			Heading += TurnDeg;
		}
	}

	// Puck anchor: the middle of the hook's concave (-Y) face, pushed 5 cm off it (puck radius
	// 4 cm + 1 cm gap), i.e. in the crook of the hook on the player's side of the blade.
	// GetStickPoint() returns this, so the puck is cradled by the hook instead of sitting under
	// the hand or on the far side of the blade.
	StickBladeTip = MakeJoint(this, TEXT("StickBladeTip"), StickRoot, StickAnchorOffset);

	for (UStaticMeshComponent* C : StickMeshes) { C->SetVisibility(false); }
	for (UStaticMeshComponent* C : PrimitiveBody) { C->SetVisibility(false); }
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
	SwapIn(PrimitiveBody);
	SwapIn(HandMeshes);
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
	Apply(PrimitiveBody);
	Apply(HandMeshes);
	Apply(GearMeshes);
	Apply(FinMeshes);
	Apply(StickMeshes);
	Apply(VestMeshes);   // referee vest; empty on a player pawn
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
	// override them. The pusher is stowed on the deck (UpdateGear), the hands and the flesh go away
	// behind a real mannequin (ApplyGearMaterials), and a referee's fist and pusher are held down by
	// bHiddenInGame, which SetVisibility cannot undo anyway.
	const bool bInWater = GetSwimState() != ESwimState::None;
	auto Apply = [&](const TArray<TObjectPtr<UStaticMeshComponent>>& Parts, int32 HideFromTier)
	{
		const bool bTierHidden = (CurrentDetailTier >= HideFromTier);
		for (UStaticMeshComponent* C : Parts)
		{
			if (!C) { continue; }
			bool bWant = !bTierHidden;
			if (bWant)
			{
				if (StickMeshes.Contains(C))     { bWant = bInWater; }
				else if (HandMeshes.Contains(C)) { bWant = !bHasSkeletalBody; }
			}
			if (C->IsVisible() != bWant) { C->SetVisibility(bWant); }
		}
	};
	Apply(DetailTier1Parts, 1);
	Apply(DetailTier2Parts, 2);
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

	// snorkeler.PawnDetail pins every pawn to a tier so a `stat rhi` reading can be attributed.
	const int32 Forced = CVarSnorkelerPawnDetail.GetValueOnGameThread();
	if (Forced >= 0) { SetDetailTier(Forced); return; }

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
	UMaterialInterface* Lens   = MID(FLinearColor(0.35f, 0.55f, 0.7f), 0.05f);
	UMaterialInterface* Orange = MID(FLinearColor(0.95f, 0.42f, 0.03f), 0.4f);
	UMaterialInterface* FinCol = MID(FLinearColor(0.90f, 0.78f, 0.05f), 0.45f);   // high-visibility yellow blades
	// CMAS caps are white or black by team; the AI opponent plays Black, so its cap, suit and glove
	// are tinted from the Gear|Team colours and read as a different swimmer at a glance.
	const bool bBlackTeam = (Team == EUwhTeam::Black);
	UMaterialInterface* Suit   = MID(bBlackTeam ? BlackTeamSuitColor : WhiteTeamSuitColor, 0.6f);
	UMaterialInterface* Skin   = MID(FLinearColor(0.72f, 0.5f, 0.38f), 0.7f);
	// CapTint is the per-swimmer shade (1,1,1 = the plain team colour): it is what tells two bots in
	// the same kit apart. FLinearColor's operator* is component-wise, alpha included, and both
	// operands carry alpha 1.
	UMaterialInterface* CapCol = MID((bBlackTeam ? BlackTeamCapColor : WhiteTeamCapColor) * CapTint, 0.45f);
	UMaterialInterface* StickCol = MID(StickColor, 0.35f);                        // team black pusher
	UMaterialInterface* GloveCol = MID(bBlackTeam ? BlackTeamGloveColor : GloveColor, 0.55f);  // contrasting, never orange

	for (UStaticMeshComponent* C : GearMeshes)
	{
		const FString N = C->GetName();
		UMaterialInterface* M = Black;
		if (N.Contains(TEXT("Lens")))            { M = Lens; }
		else if (N.Contains(TEXT("Snorkel")))    { M = Orange; }
		else if (N.Contains(TEXT("CapEar")))     { M = Black; }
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
	// Hands ride the procedural joints, so they follow the primitive body's visibility.
	// (SetTeam re-runs this at any time, so - like UpdateGear - it has to leave parts the current
	// detail tier has dropped alone rather than re-showing them.)
	for (UStaticMeshComponent* C : HandMeshes)
	{
		C->SetMaterial(0, C->GetName().StartsWith(TEXT("GloveR")) ? GloveCol : Skin);
		C->SetVisibility(!bHasSkeletalBody && !IsHiddenByDetailTier(C));
	}
	for (UStaticMeshComponent* C : PrimitiveBody)
	{
		const FString N = C->GetName();
		const bool bSuit = N.Contains(TEXT("Chest")) || N.Contains(TEXT("Belly")) || N.Contains(TEXT("Hips"));
		C->SetMaterial(0, bSuit ? Suit : Skin);
		C->SetVisibility(!bHasSkeletalBody && !IsHiddenByDetailTier(C));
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
	if (StickRoot && !bHasSkeletalBody)
	{
		StickRoot->SetRelativeLocation(StickGripOffset);
		// While a flick is primed the blade tilts back a few degrees as a wind-up.
		FRotator Grip = StickGripRotation;
		Grip.Pitch += FlickWindupPitch * FlickWindupBlend;
		StickRoot->SetRelativeRotation(Grip);
	}
	if (StickBladeTip)
	{
		StickBladeTip->SetRelativeLocation(StickAnchorOffset);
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
	const FRotator SwimShoulderR(SwimStickArmPitch, 0.f, SwimStickArmRoll);
	const FRotator SwimShoulderL(SwimTrailArmPitch + Scull, 0.f, SwimTrailArmRoll);
	const FRotator SwimElbowR(SwimStickElbowBend, 0.f, 0.f);
	const FRotator SwimElbowL(SwimTrailElbowBend, 0.f, 0.f);

	// On the deck the arms counter-swing the legs: right arm with the left leg.
	const FRotator WalkShoulderR(WalkArmAmplitude * WL * WalkWeight, 0.f, 5.f);
	const FRotator WalkShoulderL(WalkArmAmplitude * WR * WalkWeight, 0.f, -5.f);
	const FRotator WalkElbowR(12.f * WalkWeight, 0.f, 0.f);
	const FRotator WalkElbowL(12.f * WalkWeight, 0.f, 0.f);

	PoseShoulderR = FMath::RInterpTo(PoseShoulderR, BlendRot(WalkShoulderR, SwimShoulderR, SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseShoulderL = FMath::RInterpTo(PoseShoulderL, BlendRot(WalkShoulderL, SwimShoulderL, SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseElbowR    = FMath::RInterpTo(PoseElbowR,    BlendRot(WalkElbowR,    SwimElbowR,    SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseElbowL    = FMath::RInterpTo(PoseElbowL,    BlendRot(WalkElbowL,    SwimElbowL,    SwimBlend), DeltaSeconds, ArmInterpSpeed);

	if (JointShoulderR) { JointShoulderR->SetRelativeRotation(PoseShoulderR); }
	if (JointShoulderL) { JointShoulderL->SetRelativeRotation(PoseShoulderL); }
	if (JointElbowR)    { JointElbowR->SetRelativeRotation(PoseElbowR); }
	if (JointElbowL)    { JointElbowL->SetRelativeRotation(PoseElbowL); }

	// ---- glove floor contact ------------------------------------------------
	// At the bottom and nearly stationary the free (left) hand goes down onto the tile: in this
	// sport the glove is a load-bearing contact used to brake, pivot and prop, not just a
	// manipulator. Purely visual - movement is untouched.
	const bool bPlanting = IsAtPoolBottom() && GroundSpeed < GloveFloorContactSpeed;
	GlovePlantWeight = FMath::FInterpTo(GlovePlantWeight, bPlanting ? 1.f : 0.f, DeltaSeconds, GloveFloorContactBlendSpeed);
	if (GlovePlantWeight > UE_KINDA_SMALL_NUMBER && JointShoulderL && JointElbowL)
	{
		// One-DOF servo on the shoulder pitch. Prone, body +X points straight at the floor, so more
		// pitch lowers the hand; reading back last frame's hand height keeps this independent of the
		// body tilt, the arm lengths and the elbow bend, and the clamp stops it ever winding up.
		if (JointHandL && SnorkelerMovement && SnorkelerMovement->bHasWater)
		{
			const float TargetHandZ = static_cast<float>(SnorkelerMovement->WaterBounds.Min.Z) + GloveFloorClearance + GloveFloorPalmDrop;
			const float Err = static_cast<float>(JointHandL->GetComponentLocation().Z) - TargetHandZ;
			GlovePlantPitchAdj = FMath::Clamp(GlovePlantPitchAdj + Err * GloveFloorServoGain * DeltaSeconds,
				-GloveFloorPitchAdjMax, GloveFloorPitchAdjMax);
		}
		const FRotator PlantShoulder(GloveFloorArmPitch + GlovePlantPitchAdj, 0.f, GloveFloorArmRoll);
		const FRotator PlantElbow(GloveFloorElbowBend, 0.f, 0.f);
		PoseShoulderL = BlendRot(PoseShoulderL, PlantShoulder, GlovePlantWeight);
		PoseElbowL    = BlendRot(PoseElbowL,    PlantElbow,    GlovePlantWeight);
		JointShoulderL->SetRelativeRotation(PoseShoulderL);
		JointElbowL->SetRelativeRotation(PoseElbowL);
	}
	else
	{
		GlovePlantPitchAdj = FMath::FInterpTo(GlovePlantPitchAdj, 0.f, DeltaSeconds, 3.f);
	}

	// ---- wrists -------------------------------------------------------------
	// Pronation about the forearm axis (the hand joint's own Z). The stick wrist turns its palm
	// toward the floor so the blade stands upright and reaches forward across the midline; the free
	// wrist only rotates while it is planted, so its palm meets the tile flat.
	PoseWristR = FMath::RInterpTo(PoseWristR, BlendRot(FRotator::ZeroRotator, SwimStickWristRotation, SwimBlend), DeltaSeconds, ArmInterpSpeed);
	PoseWristL = FMath::RInterpTo(PoseWristL, BlendRot(FRotator::ZeroRotator, GloveFloorWristRotation, GlovePlantWeight), DeltaSeconds, ArmInterpSpeed);
	if (JointHandR) { JointHandR->SetRelativeRotation(PoseWristR); }
	if (JointHandL) { JointHandL->SetRelativeRotation(PoseWristL); }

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
	// The level has one pool, so only the first hit matters. Written as an if rather than a for
	// that always returns, because Apple clang promotes -Wunreachable-code-loop-increment to an
	// error under the engine's -Werror and refuses the loop form.
	TActorIterator<AOlympicPoolActor> It(GetWorld());
	if (It)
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
	{ MappingContext->MapKey(LookAction, EKeys::Gamepad_Right2D); }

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
	if (GetSwimState() == ESwimState::Underwater)
	{
		Forward = ControlRot.Vector();               // full 3D: look down to dive deeper, up to ascend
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

// Left mouse button / right trigger. A click bumps the puck 24 in along the stick; holding past
// FlickHoldTime primes a flick (HUD marker + a wind-up on the blade) and releasing sends it 4 ft
// on a low arc. With no puck on the stick, or off the bottom, it does nothing - there is room here
// for a cosmetic poke animation later.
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
	bStickHeld = true;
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
	const bool bFlickIt = StickHeldSeconds() >= FlickHoldTime;
	bStickHeld = false;
	bFlickPrimed = false;
	ReleasePuckWithStick(bFlickIt);
}

void ASnorkelerCharacter::ReleasePuckWithStick(bool bFlickIt)
{
	ReleasePuckWithStickRange(bFlickIt, -1.f);
}

void ASnorkelerCharacter::ReleasePuckWithStickRange(bool bFlickIt, float WantedRange)
{
	APuckActor* Held = CarriedPuck.Get();
	if (!Held || !IsAtPoolBottom())
	{
		return;   // swinging at open water: no-op
	}

	const FVector Dir = GetStickPushDirection();
	// The puck is a shared actor, so its own BumpDistance / FlickDistance are only fallbacks: how
	// far this shot goes belongs to whoever is holding the stick, and is passed explicitly here.
	// A WantedRange >= 0 (an aimed pass) shortens it, never lengthens it.
	if (bFlickIt)
	{
		float Range = (Skills.FlickDistance > 0.f) ? Skills.FlickDistance : Held->FlickDistance;
		if (WantedRange >= 0.f) { Range = FMath::Clamp(WantedRange, 30.f, Range); }
		// The apex scales with the range off the shipped pair (25 cm at 122 cm), so a longer flick
		// arcs higher instead of turning into a flat skimmer.
		const float Peak = 25.f * Range / 122.f;
		Held->Flick(Dir, Range, Peak);
		UE_LOG(LogSnorkeler, Log, TEXT("Flick %.0f cm (peak %.0f cm) along %s [%s]"),
			Range, Peak, *Dir.ToCompactString(), *Skills.Name);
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
		// so the eye sits 40 cm off the tile where docs/fpv/fpv_reference.md 2.1 asks for ~30. Drop it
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

		// Last line of defence for the mask view: whatever the pose, the bob and the drop above do,
		// the eye never goes under the tile. UpdateMeshPose already keeps the skull 12 cm clear, so
		// this should never actually bite - but it is the only thing between the player and a frame
		// rendered from inside the floor. FPV only; the boom camera is untouched.
		Eye.Z = FMath::Max(Eye.Z, FloorZ + 6.f);
	}
	FirstPersonCamera->SetWorldLocation(Eye);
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
	// head sphere, the cap and its ear guards, the mask, lens and strap, and the snorkel - is hidden
	// from the OWNER only (SetOwnerNoSee), which leaves the third-person silhouette and any other
	// viewer untouched. Arms, hands, glove and pusher stay visible on purpose: per the reference doc
	// they are what a real player sees of themselves and they are the FPV's only body reference.
	const bool bHide = bFirstPerson;
	for (UStaticMeshComponent* C : GearMeshes)
	{
		if (C) { C->SetOwnerNoSee(bHide); }
	}
	for (UStaticMeshComponent* C : PrimitiveBody)
	{
		if (C && C->GetName().Contains(TEXT("Head"))) { C->SetOwnerNoSee(bHide); }
	}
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

void ASnorkelerCharacter::UpdateAmbience(float DeltaSeconds)
{
	const float Under = UnderwaterBlend;
	if (SurfaceAmbience->IsPlaying())
	{
		SurfaceAmbience->SetVolumeMultiplier(FMath::FInterpTo(SurfaceAmbience->VolumeMultiplier, SurfaceAmbienceVolume * (1.f - Under), DeltaSeconds, AmbienceFadeSpeed));
	}
	if (UnderwaterAmbience->IsPlaying())
	{
		UnderwaterAmbience->SetVolumeMultiplier(FMath::FInterpTo(UnderwaterAmbience->VolumeMultiplier, UnderwaterAmbienceVolume * Under, DeltaSeconds, AmbienceFadeSpeed));
	}
}
