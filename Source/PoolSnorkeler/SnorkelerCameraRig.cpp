// Underwater Hockey - the belt camera rig pawn (docs/camera_rig.md). See the header for the design; this
// file is the motor, the head, the tracker, the runtime-built input and the primitive dressing.
#include "SnorkelerCameraRig.h"
#include "PoolSnorkeler.h"
#include "PuckActor.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerVenue.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/AudioComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/LocalPlayer.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Sound/SoundBase.h"
#include "Misc/App.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"

namespace
{
	// Distinctively named: UBT unity-builds the module, which merges every file's anonymous namespace
	// (see the note in SnorkelerHUD.cpp).

	/** The rig's mapping context sits ABOVE the swimmer's (priority 0). ASnorkelerCharacter adds
	    IMC_Snorkeler to the local player and never removes it, so while the rig is possessed the
	    swimmer's context is still registered; Enhanced Input lets a higher-priority context's consuming
	    actions take a key away from a lower one, so this is what stops the parked swimmer's A / D /
	    Space / Mouse2D mappings competing for the same keys. The rig removes its own context in
	    UnPossessed, so the swimmer gets everything back. */
	constexpr int32 SnorkelerCameraRigMappingPriority = 1;

	/** A puck that moved faster than this between two frames was re-spotted (a goal's ResetTo), not
	    flicked (~200 cm/s); its velocity estimate is dropped so the lead point does not jump. */
	constexpr float SnorkelerCameraRigMaxPuckSpeed = 800.f;

	/** Front face of the lens, along the head's +X, where RigCamera sits (cm from the sphere centre). */
	constexpr double SnorkelerCameraRigLensFront = 7.0;
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
ASnorkelerCameraRigPawn::ASnorkelerCameraRigPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	// The game mode possesses the rig (EnterCameraRig); nothing may grab it on spawn.
	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	AutoPossessAI = EAutoPossessAI::Disabled;
	// The head is rotated by hand from Pan / Tilt (ApplyTransforms), never from the controller.
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;

	Carriage = CreateDefaultSubobject<USceneComponent>(TEXT("Carriage"));
	RootComponent = Carriage;

	BeltRoot = CreateDefaultSubobject<USceneComponent>(TEXT("BeltRoot"));
	BeltRoot->SetupAttachment(Carriage);
	// Absolute so the strands, pulleys and brackets do not travel with the carriage.
	BeltRoot->SetUsingAbsoluteLocation(true);
	BeltRoot->SetUsingAbsoluteRotation(true);
	BeltRoot->SetUsingAbsoluteScale(true);

	PanTiltHead = CreateDefaultSubobject<USceneComponent>(TEXT("PanTiltHead"));
	PanTiltHead->SetupAttachment(Carriage);

	RigCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("RigCamera"));
	RigCamera->SetupAttachment(PanTiltHead);
	RigCamera->bUsePawnControlRotation = false;
	RigCamera->FieldOfView = BaseFieldOfView;
	RigCamera->SetRelativeLocation(FVector(SnorkelerCameraRigLensFront, 0.0, 0.0));
	RigCamera->PostProcessBlendWeight = 0.f;

	// One 2D bed: the lens never leaves the water, so there is no surface / underwater crossfade.
	Ambience = CreateDefaultSubobject<UAudioComponent>(TEXT("Ambience"));
	Ambience->SetupAttachment(RigCamera);
	Ambience->bAutoActivate = false;
	Ambience->bAllowSpatialization = false;

	UnderwaterPostProcessMaterial = TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(TEXT("/Game/Pool/Materials/PP_Underwater.PP_Underwater")));
	UnderwaterAmbienceSound = TSoftObjectPtr<USoundBase>(FSoftObjectPath(TEXT("/Game/Pool/Audio/S_AmbientUnderwater.S_AmbientUnderwater")));
}

void ASnorkelerCameraRigPawn::BeginPlay()
{
	Super::BeginPlay();

	// The pool length and the goal lines come off the game mode so the HUD's position strip matches
	// whatever level is loaded; the header defaults are the shipped 50 m pool and 25 m court.
	SyncPoolAndCourtFromGameMode();

	// Presentation only: a render-less process (-nullrhi, the sim harness) keeps the maths, the input
	// and the possession and builds no meshes and plays no audio.
	if (FApp::CanEverRender())
	{
		BuildDressing();
		if (USoundBase* S = UnderwaterAmbienceSound.LoadSynchronous())
		{
			Ambience->SetSound(S);
			Ambience->SetVolumeMultiplier(UnderwaterAmbienceVolume);
			Ambience->Play();
		}
	}
	ConfigureCameraPostProcess();
	ApplyTransforms();
}

// ---------------------------------------------------------------------------
// Input (the swimmer's conventions: ASnorkelerCharacter::BuildInputAssets / Input_Look)
// ---------------------------------------------------------------------------
void ASnorkelerCameraRigPawn::BuildInputAssets()
{
	if (RigMappingContext) { return; }

	RigMappingContext = NewObject<UInputMappingContext>(this, TEXT("IMC_CameraRig"));

	RigMoveAction = NewObject<UInputAction>(this, TEXT("IA_RigMove"));
	RigMoveAction->ValueType = EInputActionValueType::Axis2D;

	RigLookAction = NewObject<UInputAction>(this, TEXT("IA_RigLook"));
	RigLookAction->ValueType = EInputActionValueType::Axis2D;

	RigStickLookAction = NewObject<UInputAction>(this, TEXT("IA_RigStickLook"));
	RigStickLookAction->ValueType = EInputActionValueType::Axis2D;

	RigZoomAction = NewObject<UInputAction>(this, TEXT("IA_RigZoom"));
	RigZoomAction->ValueType = EInputActionValueType::Axis1D;

	RigWheelZoomAction = NewObject<UInputAction>(this, TEXT("IA_RigWheelZoom"));
	RigWheelZoomAction->ValueType = EInputActionValueType::Axis1D;

	RigAutoAction = NewObject<UInputAction>(this, TEXT("IA_RigAuto"));
	RigAutoAction->ValueType = EInputActionValueType::Boolean;

	auto MakeNegate = [this](bool bX, bool bY, bool bZ)
	{
		UInputModifierNegate* N = NewObject<UInputModifierNegate>(this);
		N->bX = bX; N->bY = bY; N->bZ = bZ;
		return N;
	};

	// A / D -> X (the belt axis); the same keys and sign as the swimmer's strafe. Y is ignored.
	{ FEnhancedActionKeyMapping& M = RigMappingContext->MapKey(RigMoveAction, EKeys::A); M.Modifiers.Add(MakeNegate(true, true, true)); }
	{ RigMappingContext->MapKey(RigMoveAction, EKeys::D); }
	{ RigMappingContext->MapKey(RigMoveAction, EKeys::Gamepad_Left2D); }

	// Mouse look with the swimmer's inverted Y, so pushing the mouse forward tilts the camera up
	// exactly as it makes the swimmer look up.
	{ FEnhancedActionKeyMapping& M = RigMappingContext->MapKey(RigLookAction, EKeys::Mouse2D); M.Modifiers.Add(MakeNegate(false, true, false)); }
	// Right stick: same sense as the mouse (stick up tilts up), on its own action because it is a RATE: it
	// used to share RigLookAction as a per-frame delta, so the pan sped up with the frame rate.
	{ FEnhancedActionKeyMapping& M = RigMappingContext->MapKey(RigStickLookAction, EKeys::Gamepad_Right2D); M.Modifiers.Add(MakeNegate(false, true, false)); }

	// Zoom rate: E / right trigger in, Q / left trigger out. The triggers are analog keys, so half a pull
	// is half the rate.
	{ RigMappingContext->MapKey(RigZoomAction, EKeys::E); }
	{ FEnhancedActionKeyMapping& M = RigMappingContext->MapKey(RigZoomAction, EKeys::Q); M.Modifiers.Add(MakeNegate(true, true, true)); }
	// The wheel is a per-notch step on its own action (WheelZoomPerNotch), not part of the rate.
	{ RigMappingContext->MapKey(RigWheelZoomAction, EKeys::MouseWheelAxis); }
	{ RigMappingContext->MapKey(RigZoomAction, EKeys::Gamepad_RightTrigger); }
	{ FEnhancedActionKeyMapping& M = RigMappingContext->MapKey(RigZoomAction, EKeys::Gamepad_LeftTrigger); M.Modifiers.Add(MakeNegate(true, true, true)); }

	// AUTO: the swimmer's dive key and face button, which have no other meaning on the rig.
	RigMappingContext->MapKey(RigAutoAction, EKeys::SpaceBar);
	RigMappingContext->MapKey(RigAutoAction, EKeys::Gamepad_FaceButton_Bottom);
}

void ASnorkelerCameraRigPawn::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	BuildInputAssets();

	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (ULocalPlayer* LP = PC->GetLocalPlayer())
		{
			if (UEnhancedInputLocalPlayerSubsystem* Sub = LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
			{
				Sub->AddMappingContext(RigMappingContext, SnorkelerCameraRigMappingPriority);
			}
		}
		// The control rotation mirrors the head (ApplyTransforms); the manager's pitch clamp must not
		// fight the tilt range. The swimmer sets +/-85 for itself again when it is repossessed.
		if (PC->PlayerCameraManager)
		{
			PC->PlayerCameraManager->ViewPitchMin = -89.f;
			PC->PlayerCameraManager->ViewPitchMax = 89.f;
		}
	}

	if (UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		EIC->BindAction(RigMoveAction, ETriggerEvent::Triggered, this, &ASnorkelerCameraRigPawn::Input_Move);
		EIC->BindAction(RigLookAction, ETriggerEvent::Triggered, this, &ASnorkelerCameraRigPawn::Input_Look);
		EIC->BindAction(RigStickLookAction, ETriggerEvent::Triggered, this, &ASnorkelerCameraRigPawn::Input_StickLook);
		EIC->BindAction(RigZoomAction, ETriggerEvent::Triggered, this, &ASnorkelerCameraRigPawn::Input_Zoom);
		EIC->BindAction(RigWheelZoomAction, ETriggerEvent::Triggered, this, &ASnorkelerCameraRigPawn::Input_WheelZoom);
		EIC->BindAction(RigAutoAction, ETriggerEvent::Started, this, &ASnorkelerCameraRigPawn::Input_AutoStarted);
	}
	else
	{
		UE_LOG(LogSnorkeler, Error, TEXT("[CameraRig] EnhancedInputComponent missing - check DefaultInput.ini DefaultInputComponentClass."));
	}
}

void ASnorkelerCameraRigPawn::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	// Possession copies the actor rotation into the control rotation; put the head's back at once so
	// the first frame's look delta starts from where the camera actually points.
	ApplyTransforms();
}

void ASnorkelerCameraRigPawn::UnPossessed()
{
	APlayerController* PC = Cast<APlayerController>(GetController());
	Super::UnPossessed();
	if (PC && RigMappingContext)
	{
		if (ULocalPlayer* LP = PC->GetLocalPlayer())
		{
			if (UEnhancedInputLocalPlayerSubsystem* Sub = LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
			{
				Sub->RemoveMappingContext(RigMappingContext);
			}
		}
	}
}

void ASnorkelerCameraRigPawn::Input_Move(const FInputActionValue& Value)
{
	const FVector2D Axis = Value.Get<FVector2D>();
	const float BeltAxis = FMath::Clamp(static_cast<float>(Axis.X), -1.f, 1.f);
	// Cruise control: a deliberate push takes the rig back; a resting stick's noise does not.
	if (bAutoTracking && FMath::Abs(BeltAxis) > AutoCancelMoveAxis) { SetAutoTracking(false); }
	if (!bAutoTracking) { PendingBeltAxis = BeltAxis; }
}

void ASnorkelerCameraRigPawn::Input_Look(const FInputActionValue& Value)
{
	const FVector2D Axis = Value.Get<FVector2D>();
	if (bAutoTracking && Axis.Size() > static_cast<double>(AutoCancelLookUnits)) { SetAutoTracking(false); }
	if (bAutoTracking) { return; }
	ApplyLook(Axis);
}

void ASnorkelerCameraRigPawn::Input_StickLook(const FInputActionValue& Value)
{
	// The takeover test reads the raw deflection, so it fires the same at any frame rate; only the motion
	// is a rate (x 60 keeps the old 60 Hz speed, when the stick was one look unit per frame).
	const FVector2D Axis = Value.Get<FVector2D>();
	if (bAutoTracking && Axis.Size() > static_cast<double>(AutoCancelLookUnits)) { SetAutoTracking(false); }
	if (bAutoTracking) { return; }
	const UWorld* World = GetWorld();
	const float Dt = World ? World->GetDeltaSeconds() : 0.f;
	ApplyLook(Axis * (60.0 * Dt));
}

void ASnorkelerCameraRigPawn::ApplyLook(const FVector2D& Units)
{
	// 1 / Zoom: a zoomed-in picture covers fewer degrees, so the same mouse travel moves the frame by
	// the same fraction of the picture. Signs are the swimmer's: X right = yaw right = pan +; the
	// swimmer hands Y to AddControllerPitchInput, where a positive value pitches the view DOWN with
	// the engine default, so a positive Y is a tilt down here too.
	const float Scale = LookDegreesPerUnit / FMath::Max(Zoom, 1.f);
	PanDegrees = FMath::Clamp(PanDegrees + static_cast<float>(Units.X) * Scale, -PanLimitDegrees, PanLimitDegrees);
	TiltDegrees = FMath::Clamp(TiltDegrees - static_cast<float>(Units.Y) * Scale, TiltMinDegrees, TiltMaxDegrees);
}

void ASnorkelerCameraRigPawn::Input_Zoom(const FInputActionValue& Value)
{
	const float Axis = Value.Get<float>();
	if (bAutoTracking && FMath::Abs(Axis) > AutoCancelZoomAxis) { SetAutoTracking(false); }
	if (!bAutoTracking) { PendingZoomAxis = Axis; }
}

void ASnorkelerCameraRigPawn::Input_WheelZoom(const FInputActionValue& Value)
{
	// One notch = one fixed step on the commanded zoom, whatever the frame rate. Turning the wheel is a
	// deliberate zoom, so it takes the lens back from AUTO like any other zoom input past its threshold.
	const float Notches = Value.Get<float>();
	if (FMath::IsNearlyZero(Notches)) { return; }
	if (bAutoTracking && FMath::Abs(Notches) > AutoCancelZoomAxis) { SetAutoTracking(false); }
	if (!bAutoTracking) { ZoomTarget = FMath::Clamp(ZoomTarget + Notches * WheelZoomPerNotch, 1.f, MaxZoom); }
}

void ASnorkelerCameraRigPawn::Input_AutoStarted(const FInputActionValue& /*Value*/)
{
	ToggleAutoTracking();
}

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------
void ASnorkelerCameraRigPawn::SetAutoTracking(bool bOn)
{
	if (bAutoTracking == bOn) { return; }
	bAutoTracking = bOn;
	// Off: the motor ramps down from wherever AUTO left it and the lens stops where it is, so the
	// hand-over is a coast, not a jump.
	PendingBeltAxis = 0.f;
	PendingZoomAxis = 0.f;
	if (!bOn) { ZoomTarget = Zoom; }
	UE_LOG(LogSnorkeler, Log, TEXT("[CameraRig] AUTO %s"), bOn ? TEXT("on") : TEXT("off"));
}

void ASnorkelerCameraRigPawn::SetZoom(float NewZoom)
{
	if (bAutoTracking) { SetAutoTracking(false); }
	ZoomTarget = FMath::Clamp(NewZoom, 1.f, MaxZoom);
}

void ASnorkelerCameraRigPawn::SyncPoolAndCourtFromGameMode()
{
	if (const ASnorkelerGameMode* GM = Cast<ASnorkelerGameMode>(UGameplayStatics::GetGameMode(this)))
	{
		const UwhCourt::CourtGeometry& Geom = GM->GetCourtGeometry();
		PoolMinX = static_cast<float>(Geom.pool.min.x);
		PoolMinY = static_cast<float>(Geom.pool.min.y);
		PoolLengthX = static_cast<float>(Geom.PoolLength());
		BeltMinX = static_cast<float>(Geom.belt_min_x);
		BeltMaxX = static_cast<float>(Geom.belt_max_x);
		RigY = static_cast<float>(Geom.belt_y);
		RigZ = static_cast<float>(Geom.belt_z);
		CourtMinX = static_cast<float>(Geom.west_goal_x);
		CourtMaxX = static_cast<float>(Geom.east_goal_x);
	}
	else
	{
		BeltMaxX = FMath::Min(BeltMaxX, PoolMinX + PoolLengthX - (BeltMinX - PoolMinX));
	}
	BeltX = FMath::Clamp(BeltX, BeltMinX, BeltMaxX);
	if (DressingParts.Num() > 0 && FApp::CanEverRender())
	{
		for (UStaticMeshComponent* Part : DressingParts)
		{
			if (IsValid(Part)) { Part->DestroyComponent(); }
		}
		DressingParts.Empty();
		BuildDressing();
	}
	ApplyTransforms();
}

void ASnorkelerCameraRigPawn::ResetRig(float StartX)
{
	BeltX = FMath::Clamp(StartX, BeltMinX, BeltMaxX);
	BeltVelocity = 0.f;
	PendingBeltAxis = 0.f;
	PendingZoomAxis = 0.f;
	PanDegrees = 0.f;
	TiltDegrees = 0.f;
	ZoomTarget = 1.f;
	Zoom = 1.f;
	bAutoTracking = false;
	if (RigCamera) { RigCamera->SetFieldOfView(ZoomToFieldOfView(Zoom, BaseFieldOfView)); }
	ApplyTransforms();
}

FSnorkelerRigStatus ASnorkelerCameraRigPawn::GetStatus() const
{
	FSnorkelerRigStatus S;
	S.BeltX = BeltX;
	S.BeltMinX = BeltMinX;
	S.BeltMaxX = BeltMaxX;
	S.BeltVelocity = BeltVelocity;
	S.BeltMaxSpeed = BeltMaxSpeed;
	S.PanDegrees = PanDegrees;
	S.TiltDegrees = TiltDegrees;
	S.PanLimitDegrees = PanLimitDegrees;
	S.TiltMinDegrees = TiltMinDegrees;
	S.TiltMaxDegrees = TiltMaxDegrees;
	S.Zoom = Zoom;
	S.MaxZoom = MaxZoom;
	S.FieldOfView = ZoomToFieldOfView(Zoom, BaseFieldOfView);
	S.bAutoTracking = bAutoTracking;
	S.bPuckTracked = bPuckTracked;
	S.Location = RigCamera ? RigCamera->GetComponentLocation() : GetPivotLocation();
	S.AimDirection = AimDirectionFor(PanDegrees, TiltDegrees);
	S.PoolMinX = PoolMinX;
	S.PoolLengthX = PoolLengthX;
	S.CourtMinX = CourtMinX;
	S.CourtMaxX = CourtMaxX;
	S.PuckLocation = LastPuckLocation;
	return S;
}

// ---------------------------------------------------------------------------
// Tick: tracker -> motor -> lens -> transforms
// ---------------------------------------------------------------------------
void ASnorkelerCameraRigPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	const float Dt = FMath::Max(DeltaSeconds, 0.f);

	// The puck is followed whether or not AUTO is on: the HUD draws its dot either way, and switching
	// AUTO on then starts from a warm velocity estimate.
	UpdatePuckTracking(Dt);
	if (bAutoTracking) { UpdateAutoTracking(Dt); }

	// Belt motor. RigMoveAction's + is toward -X (right of the picture at pan 0), the velocity is
	// world +X, hence the sign flip into the sign-agnostic ramp.
	BeltVelocity = StepBeltVelocity(BeltVelocity, -PendingBeltAxis, BeltMaxSpeed, BeltAccelSeconds, Dt);
	BeltX = StepBeltPosition(BeltX, BeltVelocity, BeltMinX, BeltMaxX, Dt);

	// Lens: the commanded zoom integrates the rate, the displayed zoom eases after it like a motor.
	ZoomTarget = FMath::Clamp(ZoomTarget + PendingZoomAxis * ZoomPerSecond * Dt, 1.f, MaxZoom);
	Zoom = FMath::FInterpTo(Zoom, ZoomTarget, Dt, ZoomInterpSpeed);
	if (RigCamera) { RigCamera->SetFieldOfView(ZoomToFieldOfView(Zoom, BaseFieldOfView)); }

	ApplyTransforms();

	// Axes are per-frame commands: nothing held means nothing commanded next frame.
	PendingBeltAxis = 0.f;
	PendingZoomAxis = 0.f;
}

void ASnorkelerCameraRigPawn::UpdatePuckTracking(float DeltaSeconds)
{
	APuckActor* Puck = FindPuck();
	if (!Puck)
	{
		bPuckTracked = false;
		bHavePuckHistory = false;
		PuckVelocity = FVector::ZeroVector;
		return;
	}
	const FVector Loc = Puck->GetActorLocation();
	if (bHavePuckHistory && DeltaSeconds > KINDA_SMALL_NUMBER)
	{
		const FVector Vel = (Loc - LastPuckLocation) / static_cast<double>(DeltaSeconds);
		// A re-spot is a teleport, not a velocity (see SnorkelerCameraRigMaxPuckSpeed).
		PuckVelocity = (Vel.Size() > static_cast<double>(SnorkelerCameraRigMaxPuckSpeed)) ? FVector::ZeroVector : Vel;
	}
	LastPuckLocation = Loc;
	bHavePuckHistory = true;
	bPuckTracked = true;
}

void ASnorkelerCameraRigPawn::UpdateAutoTracking(float DeltaSeconds)
{
	if (!bPuckTracked)
	{
		// Nothing to follow: the rig holds still (the motor coasts to a stop).
		PendingBeltAxis = 0.f;
		return;
	}
	const FVector Target = AutoTargetPoint(LastPuckLocation, PuckVelocity, AutoLeadSeconds);
	PendingBeltAxis = AutoBeltAxis(BeltX, static_cast<float>(Target.X), AutoBeltSlowdownDistance, AutoBeltDeadBand);

	float WantPan = 0.f;
	float WantTilt = 0.f;
	SolveAim(GetPivotLocation(), Target, WantPan, WantTilt);
	WantPan = FMath::Clamp(WantPan, -PanLimitDegrees, PanLimitDegrees);
	WantTilt = FMath::Clamp(WantTilt, TiltMinDegrees, TiltMaxDegrees);

	// Exponential approach (AutoAimInterpSpeed x the error per second, so a small error is a gentle
	// drift) with the step capped at the head's slew rate, so a puck flicked across the frame is
	// followed at a believable pan speed rather than snapped to.
	const float MaxStep = AutoSlewDegreesPerSecond * DeltaSeconds;
	const float SmoothPan = FMath::FInterpTo(PanDegrees, WantPan, DeltaSeconds, AutoAimInterpSpeed);
	const float SmoothTilt = FMath::FInterpTo(TiltDegrees, WantTilt, DeltaSeconds, AutoAimInterpSpeed);
	PanDegrees += FMath::Clamp(SmoothPan - PanDegrees, -MaxStep, MaxStep);
	TiltDegrees += FMath::Clamp(SmoothTilt - TiltDegrees, -MaxStep, MaxStep);

	const float Distance = static_cast<float>(FVector::Dist(GetPivotLocation(), Target));
	ZoomTarget = AutoZoomFor(Distance, AutoZoomDistance, MaxZoom);
}

void ASnorkelerCameraRigPawn::ApplyTransforms()
{
	SetActorLocation(FVector(BeltX, RigY, RigZ), false, nullptr, ETeleportType::TeleportPhysics);
	// Pan 0 looks +Y (yaw 90); positive pan turns toward -X; positive tilt is up (FRotator pitch).
	const FRotator HeadRot(TiltDegrees, 90.f + PanDegrees, 0.f);
	if (PanTiltHead) { PanTiltHead->SetWorldRotation(HeadRot); }
	if (BeltRoot) { BeltRoot->SetWorldLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator); }
	// The controller's rotation follows the head so anything that reads it (the touch scheme's look
	// bookkeeping, the camera manager's clamp) agrees with the picture.
	if (AController* C = GetController()) { C->SetControlRotation(HeadRot); }
}

FVector ASnorkelerCameraRigPawn::GetPivotLocation() const
{
	return FVector(BeltX, RigY, RigZ);
}

APuckActor* ASnorkelerCameraRigPawn::FindPuck()
{
	if (TrackedPuck.IsValid()) { return TrackedPuck.Get(); }
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }
	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		if (IsValid(*It))
		{
			TrackedPuck = *It;
			return *It;
		}
	}
	return nullptr;
}

// ---------------------------------------------------------------------------
// The maths (pinned down by SnorkelerCameraRigTests.cpp)
// ---------------------------------------------------------------------------
float ASnorkelerCameraRigPawn::StepBeltVelocity(float Velocity, float Axis, float MaxSpeed, float AccelSeconds, float Dt)
{
	const float Target = FMath::Clamp(Axis, -1.f, 1.f) * MaxSpeed;
	if (AccelSeconds <= 0.f) { return Target; }
	const float MaxDelta = MaxSpeed / AccelSeconds * FMath::Max(Dt, 0.f);
	return Velocity + FMath::Clamp(Target - Velocity, -MaxDelta, MaxDelta);
}

float ASnorkelerCameraRigPawn::StepBeltPosition(float X, float& Velocity, float MinX, float MaxX, float Dt)
{
	float NewX = X + Velocity * Dt;
	if (NewX < MinX)      { NewX = MinX; Velocity = 0.f; }
	else if (NewX > MaxX) { NewX = MaxX; Velocity = 0.f; }
	return NewX;
}

float ASnorkelerCameraRigPawn::ZoomToFieldOfView(float Zoom, float BaseFov)
{
	const float SafeZoom = FMath::Max(Zoom, 0.01f);
	const float HalfTan = FMath::Tan(FMath::DegreesToRadians(BaseFov * 0.5f)) / SafeZoom;
	return 2.f * FMath::RadiansToDegrees(FMath::Atan(HalfTan));
}

void ASnorkelerCameraRigPawn::SolveAim(const FVector& RigLocation, const FVector& Target, float& OutPanDegrees, float& OutTiltDegrees)
{
	const FVector D = Target - RigLocation;
	const float DX = static_cast<float>(D.X);
	const float DY = static_cast<float>(D.Y);
	const float DZ = static_cast<float>(D.Z);
	// Pan 0 is +Y; a target at -X is pan +90 (right in the picture for a camera facing north).
	OutPanDegrees = FMath::RadiansToDegrees(FMath::Atan2(-DX, DY));
	OutTiltDegrees = FMath::RadiansToDegrees(FMath::Atan2(DZ, FMath::Sqrt(DX * DX + DY * DY)));
}

FVector ASnorkelerCameraRigPawn::AimDirectionFor(float PanDegrees, float TiltDegrees)
{
	const float P = FMath::DegreesToRadians(PanDegrees);
	const float T = FMath::DegreesToRadians(TiltDegrees);
	// World yaw is 90 + pan: cos(90 + p) = -sin p, sin(90 + p) = cos p.
	return FVector(-FMath::Cos(T) * FMath::Sin(P), FMath::Cos(T) * FMath::Cos(P), FMath::Sin(T));
}

float ASnorkelerCameraRigPawn::AutoBeltAxis(float X, float TargetX, float SlowdownDistance, float DeadBand)
{
	const float Error = TargetX - X;
	if (FMath::Abs(Error) <= DeadBand) { return 0.f; }
	// + axis drives toward -X, so a target at +X wants a negative axis.
	if (SlowdownDistance <= 0.f) { return (Error > 0.f) ? -1.f : 1.f; }
	return FMath::Clamp(-Error / SlowdownDistance, -1.f, 1.f);
}

FVector ASnorkelerCameraRigPawn::AutoTargetPoint(const FVector& PuckLocation, const FVector& PuckVelocity, float LeadSeconds)
{
	return PuckLocation + PuckVelocity * static_cast<double>(LeadSeconds);
}

float ASnorkelerCameraRigPawn::AutoZoomFor(float Distance, float ZoomDistance, float MaxZoom)
{
	if (ZoomDistance <= 0.f) { return 1.f; }
	return FMath::Clamp(Distance / ZoomDistance, 1.f, FMath::Max(MaxZoom, 1.f));
}

// ---------------------------------------------------------------------------
// Presentation
// ---------------------------------------------------------------------------
void ASnorkelerCameraRigPawn::ConfigureCameraPostProcess()
{
	// The swimmer's third-person grade (ASnorkelerCharacter::ConfigureCameraPostProcess): the same
	// PP_Underwater blendable and the same cheap grade under it, but weighted 1 for good - the lens
	// hangs at half depth and never surfaces, so there is nothing to crossfade.
	if (!RigCamera) { return; }
	if (UMaterialInterface* PP = UnderwaterPostProcessMaterial.LoadSynchronous())
	{
		RigCamera->PostProcessSettings.WeightedBlendables.Array.Add(FWeightedBlendable(1.f, PP));
	}
	FPostProcessSettings& S = RigCamera->PostProcessSettings;
	S.bOverride_ColorSaturation = true;      S.ColorSaturation = FVector4(0.85f, 0.95f, 1.05f, 1.f);
	S.bOverride_SceneFringeIntensity = true; S.SceneFringeIntensity = 1.5f;
	S.bOverride_VignetteIntensity = true;    S.VignetteIntensity = 0.35f;
	RigCamera->PostProcessBlendWeight = 1.f;
	if (UWorld* W = GetWorld()) { for (TActorIterator<ASnorkelerVenue> VIt(W); VIt; ++VIt) { if (IsValid(*VIt)) { (*VIt)->ApplyUnderwaterPostProcessForVenue((*VIt)->GetVenue()); break; } } }
}

void ASnorkelerCameraRigPawn::BuildDressing()
{
	if (!DressingParts.IsEmpty()) { return; }

	// Engine primitives (100 cm), with the project's low-poly sphere / cylinder preferred exactly as
	// ASnorkelerCharacter::ResolveBodyShapes does; every load is soft and a miss just skips the part.
	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	UStaticMesh* Cylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Pool/Meshes/SM_CylinderLow.SM_CylinderLow"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Cylinder) { Cylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder"), nullptr, LOAD_NoWarn | LOAD_Quiet); }
	UStaticMesh* Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Pool/Meshes/SM_SphereLow.SM_SphereLow"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Sphere) { Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"), nullptr, LOAD_NoWarn | LOAD_Quiet); }
	if (!Cube && !Cylinder && !Sphere)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[CameraRig] no primitive meshes found - the rig is invisible (the feed still works)."));
		return;
	}

	UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Base) { Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet); }
	auto MID = [&](const FLinearColor& C, float Roughness) -> UMaterialInterface*
	{
		if (!Base) { return nullptr; }
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, this);
		M->SetVectorParameterValue(TEXT("Color"), C);
		M->SetScalarParameterValue(TEXT("Roughness"), Roughness);
		return M;
	};
	UMaterialInterface* Belt = MID(FLinearColor(0.05f, 0.05f, 0.055f), 0.7f);     // rubber belt
	UMaterialInterface* Steel = MID(FLinearColor(0.55f, 0.57f, 0.6f), 0.35f);     // pulleys, brackets, carriage
	UMaterialInterface* Plexi = MID(FLinearColor(0.85f, 0.92f, 0.96f), 0.08f);    // the housing
	UMaterialInterface* Body = MID(FLinearColor(0.03f, 0.03f, 0.035f), 0.45f);    // camera body
	UMaterialInterface* Lens = MID(FLinearColor(0.25f, 0.4f, 0.55f), 0.05f);      // lens glass

	auto MakePart = [&](const TCHAR* Name, UStaticMesh* Mesh, USceneComponent* Parent, const FVector& Loc,
		const FRotator& Rot, const FVector& Scale, UMaterialInterface* Mat, bool bOwnerNoSee) -> UStaticMeshComponent*
	{
		if (!Mesh || !Parent) { return nullptr; }
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this, Name);
		// UStaticMeshComponent defaults to Static mobility; everything here belongs to a pawn.
		C->SetMobility(EComponentMobility::Movable);
		C->SetStaticMesh(Mesh);
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCollisionProfileName(TEXT("NoCollision"));
		C->SetGenerateOverlapEvents(false);
		C->SetCastShadow(false);
		C->SetOwnerNoSee(bOwnerNoSee);
		if (Mat) { C->SetMaterial(0, Mat); }
		C->SetupAttachment(Parent);
		C->SetRelativeLocation(Loc);
		C->SetRelativeRotation(Rot);
		C->SetRelativeScale3D(Scale);
		C->RegisterComponent();
		DressingParts.Add(C);
		return C;
	};

	// ---- the belt loop along the wall (world-static, on BeltRoot) -----------------------------
	const float Radius = SphereDiameter * 0.5f;
	const float StrandZ = RigZ + Radius + 20.f;
	const float X0 = BeltMinX - BeltEndMargin;
	const float X1 = BeltMaxX + BeltEndMargin;
	const float MidX = 0.5f * (X0 + X1);
	const float Length = X1 - X0;
	const float HalfGap = BeltStrandSpacing * 0.5f;
	// Two strands, 2 cm wide and 0.8 cm thick, one on each side of the pulleys.
	MakePart(TEXT("BeltStrandNear"), Cube, BeltRoot, FVector(MidX, RigY - HalfGap, StrandZ), FRotator::ZeroRotator, FVector(Length / 100.0, 0.02, 0.008), Belt, false);
	MakePart(TEXT("BeltStrandFar"), Cube, BeltRoot, FVector(MidX, RigY + HalfGap, StrandZ), FRotator::ZeroRotator, FVector(Length / 100.0, 0.02, 0.008), Belt, false);
	// A pulley at each end (vertical axis, the strand spacing as its diameter) and a bracket from the
	// wall (Y = 0) out to it.
	const double PulleyScale = BeltStrandSpacing / 100.0;
	MakePart(TEXT("PulleyWest"), Cylinder, BeltRoot, FVector(X0, RigY, StrandZ), FRotator::ZeroRotator, FVector(PulleyScale, PulleyScale, 0.06), Steel, false);
	MakePart(TEXT("PulleyEast"), Cylinder, BeltRoot, FVector(X1, RigY, StrandZ), FRotator::ZeroRotator, FVector(PulleyScale, PulleyScale, 0.06), Steel, false);
	const float BracketLen = FMath::Max(1.f, RigY - PoolMinY);
	const float BracketMidY = PoolMinY + BracketLen * 0.5f;
	MakePart(TEXT("BracketWest"), Cube, BeltRoot, FVector(X0, BracketMidY, StrandZ), FRotator::ZeroRotator, FVector(0.04, BracketLen / 100.0, 0.03), Steel, false);
	MakePart(TEXT("BracketEast"), Cube, BeltRoot, FVector(X1, BracketMidY, StrandZ), FRotator::ZeroRotator, FVector(0.04, BracketLen / 100.0, 0.03), Steel, false);

	// ---- what travels: the carriage block on the far strand, the hanger, the sphere ----------
	const float BlockZ = StrandZ - RigZ;                 // relative to the sphere centre
	MakePart(TEXT("CarriageBlock"), Cube, Carriage, FVector(0.f, HalfGap, BlockZ), FRotator::ZeroRotator, FVector(0.08, 0.05, 0.05), Steel, false);
	// The rod runs from under the block down into the housing (the sphere swallows its end).
	const float RodTop = BlockZ - 2.5f;
	const float RodBottom = Radius - 2.f;
	MakePart(TEXT("HangerRod"), Cylinder, Carriage, FVector(0.f, HalfGap, 0.5f * (RodTop + RodBottom)), FRotator::ZeroRotator, FVector(0.015, 0.015, (RodTop - RodBottom) / 100.0), Steel, false);
	// The housing: owner-no-see, so the feed never shows the inside of its own sphere.
	MakePart(TEXT("Housing"), Sphere, Carriage, FVector::ZeroVector, FRotator::ZeroRotator, FVector(SphereDiameter / 100.0), Plexi, true);

	// ---- the camera inside, on the pan / tilt head (owner-no-see as well) --------------------
	MakePart(TEXT("CameraBody"), Cube, PanTiltHead, FVector(-2.0, 0.0, 0.0), FRotator::ZeroRotator, FVector(0.10, 0.06, 0.06), Body, true);
	// The engine cylinder stands along Z; pitched 90 it lies along the head's +X, the look direction.
	// Its front face is at SnorkelerCameraRigLensFront, which is where RigCamera sits.
	const double LensLength = 4.0;
	MakePart(TEXT("CameraLens"), Cylinder, PanTiltHead, FVector(SnorkelerCameraRigLensFront - 0.5 * LensLength, 0.0, 0.0), FRotator(90.f, 0.f, 0.f), FVector(0.035, 0.035, LensLength / 100.0), Lens, true);

	UE_LOG(LogSnorkeler, Verbose, TEXT("[CameraRig] dressing built: %d parts, belt X %.0f..%.0f at Y %.0f Z %.0f"),
		DressingParts.Num(), X0, X1, RigY, StrandZ);
}
