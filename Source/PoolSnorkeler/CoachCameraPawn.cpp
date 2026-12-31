// Underwater Hockey - the coach-mode demonstration camera. See CoachCameraPawn.h and docs/coach_mode.md
// "Part 2 of the runtime: showing it to a group".
//
// This is the Python coach-cam recipe (claude_sim._overhead_setup / _overhead_follow) made native:
// that recipe hid the actor labelled "PoolWater", stretched the human's camera boom to 900 cm,
// parked the hidden pawn over the puck and pitched the control rotation to -89. It only ever worked
// from the editor, needed a PIE session and a Python callback per frame, and it borrowed the
// swimmer's own boom - so it could not be shown to a group from a packaged build or a phone.

#include "CoachCameraPawn.h"

#include "PoolSnorkeler.h"
#include "PuckActor.h"
#include "SnorkelerAIController.h"
#include "SnorkelerAiFormationTable.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerVenue.h"
#include "UwhPlaybook.h"

#include "Camera/CameraComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"

#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputActionValue.h"
#include "InputMappingContext.h"
#include "InputModifiers.h"

namespace
{
	// Distinctive names: UBT unity-builds the module, so every file's anonymous namespace is merged
	// into one (see the note in SnorkelerHUD.cpp).

	/** The CMAS court when there is no game mode to ask (CLAUDE.md "Conventions"). */
	const FBox CoachCamDefaultCourt(FVector(1250.0, 500.0, -300.0), FVector(3750.0, 2000.0, -10.0));

	/** How far outside the court a focus point may be panned, so the corners can still be centred. */
	constexpr double CoachCamPanMargin = 600.0;
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
ACoachCameraPawn::ACoachCameraPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	// No mesh, no collision, no physics: this pawn is a point of view and nothing else. It must
	// never block a swimmer, the puck or a sweep.
	SetActorEnableCollision(false);
	bCollideWhenPlacing = false;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("CoachCamera"));
	Camera->SetupAttachment(SceneRoot);
	// Tick() writes the whole transform, so the control rotation must not also steer it: otherwise
	// a mouse move in Overhead would tip the straight-down view.
	Camera->bUsePawnControlRotation = false;

	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;
	// APawn::CalcCamera then uses the camera component's own world transform.
	bFindCameraComponentWhenViewTarget = true;

	AutoPossessPlayer = EAutoReceiveInput::Disabled;
	AutoPossessAI = EAutoPossessAI::Disabled;
	SpawnCollisionHandlingMethod = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	// Soft, exactly as ASnorkelerCharacter does: a missing asset means no tint, never a crash.
	UnderwaterPostProcessMaterial = TSoftObjectPtr<UMaterialInterface>(
		FSoftObjectPath(TEXT("/Game/Pool/Materials/PP_Underwater.PP_Underwater")));
}

void ACoachCameraPawn::BeginPlay()
{
	Super::BeginPlay();

	// The coach's side defaults to whoever the human plays, which is the side whose play is being
	// shown in every case we have (the coach loads a play for their own team).
	if (const ASnorkelerGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
	{
		CoachTeam = GM->PlayerTeam;
	}

	if (!bPostProcessConfigured && Camera)
	{
		bPostProcessConfigured = true;
		if (UMaterialInterface* PP = UnderwaterPostProcessMaterial.LoadSynchronous())
		{
			Camera->PostProcessSettings.WeightedBlendables.Array.Add(FWeightedBlendable(1.f, PP));
		}
		// The same cheap grade the swimmer's cameras carry (ASnorkelerCharacter::ConfigureCameraPostProcess).
		// That function is a protected member of the character and reads the character's own soft
		// pointer, so it cannot be called from here; these are the same four values.
		FPostProcessSettings& S = Camera->PostProcessSettings;
		S.bOverride_ColorSaturation = true;      S.ColorSaturation = FVector4(0.85f, 0.95f, 1.05f, 1.f);
		S.bOverride_SceneFringeIntensity = true; S.SceneFringeIntensity = 1.5f;
		S.bOverride_VignetteIntensity = true;    S.VignetteIntensity = 0.45f;
		Camera->PostProcessBlendWeight = 0.f;
	if (UWorld* W = GetWorld()) { for (TActorIterator<ASnorkelerVenue> VIt(W); VIt; ++VIt) { if (IsValid(*VIt)) { (*VIt)->ApplyUnderwaterPostProcessForVenue((*VIt)->GetVenue()); break; } } }
	}
}

void ACoachCameraPawn::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RemoveCoachMappingContext(GetController());
	// Never leave the level's water plane hidden behind us.
	ApplyWaterHidden(false);
	Super::EndPlay(EndPlayReason);
}

// ---------------------------------------------------------------------------
// Modes
// ---------------------------------------------------------------------------
const TCHAR* ACoachCameraPawn::ModeName(ECoachCameraMode InMode)
{
	switch (InMode)
	{
	case ECoachCameraMode::Overhead: return TEXT("overhead");
	case ECoachCameraMode::Follow:   return TEXT("follow");
	case ECoachCameraMode::Eye:      return TEXT("eye");
	case ECoachCameraMode::Free:     return TEXT("free");
	default:                         return TEXT("off");
	}
}

FString ACoachCameraPawn::GetModeName() const
{
	return FString(ModeName(Mode));
}

bool ACoachCameraPawn::ModeFromString(const FString& Text, ECoachCameraMode& OutMode)
{
	const FString T = Text.TrimStartAndEnd().ToLower();
	if (T == TEXT("overhead") || T == TEXT("top") || T == TEXT("coach")) { OutMode = ECoachCameraMode::Overhead; return true; }
	if (T == TEXT("follow") || T == TEXT("chase"))                      { OutMode = ECoachCameraMode::Follow;   return true; }
	if (T == TEXT("eye") || T == TEXT("player") || T == TEXT("fpv"))    { OutMode = ECoachCameraMode::Eye;      return true; }
	if (T == TEXT("free") || T == TEXT("fly"))                          { OutMode = ECoachCameraMode::Free;     return true; }
	if (T == TEXT("off") || T == TEXT("none"))                          { OutMode = ECoachCameraMode::Off;      return true; }
	return false;
}

void ACoachCameraPawn::SetMode(ECoachCameraMode NewMode)
{
	if (Mode == NewMode) { return; }

	const ECoachCameraMode Old = Mode;
	Mode = NewMode;

	// Free starts from wherever the previous mode left the camera, so switching to it never jumps.
	if (Mode == ECoachCameraMode::Free && Old != ECoachCameraMode::Free)
	{
		FreeRotation = Camera ? Camera->GetComponentRotation() : GetActorRotation();
		// Straight down is a useless starting attitude for a fly camera: tilt it to something a
		// coach can steer with.
		if (FreeRotation.Pitch < -80.f) { FreeRotation.Pitch = -35.f; }
		FreeRotation.Roll = 0.f;
	}

	// Eye hands the view to the swimmer's own camera; every other mode is this pawn's.
	if (Old == ECoachCameraMode::Eye && Mode != ECoachCameraMode::Eye)
	{
		EyePawn = nullptr;
		if (APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			PC->SetViewTargetWithBlend(this, 0.f);
		}
	}

	ApplyWaterHidden(bHideWaterInOverhead && Mode == ECoachCameraMode::Overhead);

	if (Camera)
	{
		switch (Mode)
		{
		case ECoachCameraMode::Overhead: Camera->SetFieldOfView(OverheadFOV); break;
		case ECoachCameraMode::Follow:   Camera->SetFieldOfView(FollowFOV);   break;
		case ECoachCameraMode::Free:     Camera->SetFieldOfView(FreeFOV);     break;
		default: break;
		}
	}

	// Snap rather than glide into the first frame of a new mode.
	bHasSmoothFocus = false;

	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] camera %s (%s team, follow-puck %s)"),
		ModeName(Mode), UwhTeamName(CoachTeam), bFollowPuck ? TEXT("on") : TEXT("off"));
}

void ACoachCameraPawn::SetCoachTeam(EUwhTeam Team)
{
	if (CoachTeam == Team) { return; }
	CoachTeam = Team;
	// The overhead yaw is derived from it, so the picture flips on the next tick.
	bHasSmoothFocus = false;
}

// ---------------------------------------------------------------------------
// Zoom / pan / orbit
// ---------------------------------------------------------------------------
void ACoachCameraPawn::SetOverheadHeight(float Height)
{
	OverheadHeight = FMath::Clamp(Height, OverheadMinHeight, OverheadMaxHeight);
}

void ACoachCameraPawn::Zoom(float DeltaCm)
{
	switch (Mode)
	{
	case ECoachCameraMode::Overhead:
		SetOverheadHeight(OverheadHeight - DeltaCm);   // wheel forward (positive) goes closer
		break;
	case ECoachCameraMode::Follow:
		FollowDistance = FMath::Clamp(FollowDistance - DeltaCm, FollowMinDistance, FollowMaxDistance);
		break;
	case ECoachCameraMode::Free:
		SetActorLocation(GetActorLocation() + FreeRotation.Vector() * DeltaCm);
		break;
	default:
		break;
	}
}

void ACoachCameraPawn::SetFollowPuck(bool bOn)
{
	if (bFollowPuck == bOn) { return; }
	bFollowPuck = bOn;
	bHasSmoothFocus = false;
	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] camera follow-puck %s"), bOn ? TEXT("on") : TEXT("off"));
}

void ACoachCameraPawn::SetFocusPoint(FVector World)
{
	FocusPoint = ClampToCourt(World);
}

void ACoachCameraPawn::Pan(FVector2D Delta)
{
	if (Delta.IsNearlyZero()) { return; }

	if (Mode == ECoachCameraMode::Free)
	{
		// In Free a "pan" is a strafe in the camera's own plane.
		const FRotationMatrix Basis(FreeRotation);
		const FVector Move = Basis.GetUnitAxis(EAxis::Y) * Delta.X + Basis.GetUnitAxis(EAxis::X) * Delta.Y;
		SetActorLocation(GetActorLocation() + Move);
		return;
	}

	// Overhead (and anything else that steers a focus point): a pan is a deliberate "stop following
	// the puck and look over there", so the pin comes off.
	if (bFollowPuck)
	{
		if (const APuckActor* Puck = FindPuck())
		{
			FocusPoint = Puck->GetActorLocation();
		}
		SetFollowPuck(false);
	}

	// Screen right / screen up in world terms, read off the camera we are actually using so the
	// Black-side (180 deg) picture pans the way it looks.
	const FRotationMatrix Basis(FRotator(-90.f, OverheadYaw(), 0.f));
	const FVector ScreenRight = Basis.GetUnitAxis(EAxis::Y);
	const FVector ScreenUp = Basis.GetUnitAxis(EAxis::Z);
	FocusPoint = ClampToCourt(FocusPoint + ScreenRight * Delta.X + ScreenUp * Delta.Y);
}

void ACoachCameraPawn::Orbit(FVector2D Delta)
{
	if (Delta.IsNearlyZero()) { return; }

	switch (Mode)
	{
	case ECoachCameraMode::Overhead:
	{
		// Drag the picture: the world moves with the finger, so the focus moves the other way. The
		// step scales with the height, so a drag covers the same fraction of the screen at any zoom.
		const float Scale = PanSensitivity * FMath::Max(1.f, OverheadHeight) / 900.f;
		// Both axes negated: the LookAction mapping already flips mouse Y so "forward" is up, and
		// a drag moves the picture with the finger, so the focus goes the other way on both axes.
		Pan(FVector2D(-Delta.X * Scale, -Delta.Y * Scale));
		break;
	}
	case ECoachCameraMode::Follow:
		FollowYawOffset = FMath::UnwindDegrees(FollowYawOffset + Delta.X * OrbitSensitivity);
		break;
	case ECoachCameraMode::Free:
		FreeRotation.Yaw = FMath::UnwindDegrees(FreeRotation.Yaw + Delta.X * OrbitSensitivity);
		// + not -: the mapping's negate on mouse Y already makes forward = up, as the swimmer's look does.
		FreeRotation.Pitch = FMath::Clamp(FreeRotation.Pitch + Delta.Y * OrbitSensitivity, -85.f, 85.f);
		FreeRotation.Roll = 0.f;
		break;
	default:
		break;
	}
}

// ---------------------------------------------------------------------------
// Eye mode
// ---------------------------------------------------------------------------
void ACoachCameraPawn::SetEyePosition(EUwhPosition Position)
{
	EyePosition = Position;
	EyePawn = nullptr;   // re-resolved on the next tick
}

bool ACoachCameraPawn::SetEyePositionByName(const FString& Name)
{
	EUwhPosition Parsed = EUwhPosition::C;
	if (!UwhPositionFromName(Name.TrimStartAndEnd(), Parsed)) { return false; }
	SetEyePosition(Parsed);
	return true;
}

FString ACoachCameraPawn::GetEyePositionName() const
{
	return FString(UwhPositionName(EyePosition));
}

ASnorkelerCharacter* ACoachCameraPawn::GetEyePawn() const
{
	return EyePawn.Get();
}

void ACoachCameraPawn::CycleEyePosition(int32 Step)
{
	TArray<EUwhPosition> Positions;
	TArray<ASnorkelerCharacter*> Pawns;
	GatherCoachTeam(Positions, Pawns);
	if (Positions.Num() == 0) { return; }

	int32 Index = Positions.IndexOfByKey(EyePosition);
	if (Index == INDEX_NONE) { Index = 0; }
	else { Index = (Index + Step) % Positions.Num(); }
	if (Index < 0) { Index += Positions.Num(); }

	SetEyePosition(Positions[Index]);
	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] eye on %s %s"), UwhTeamName(CoachTeam), *GetEyePositionName());
}

// ---------------------------------------------------------------------------
// World lookups
// ---------------------------------------------------------------------------
APuckActor* ACoachCameraPawn::FindPuck() const
{
	if (APuckActor* Cached = CachedPuck.Get()) { return Cached; }

	UWorld* World = GetWorld();
	if (!World) { return nullptr; }
	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		if (IsValid(*It))
		{
			CachedPuck = *It;
			return *It;
		}
	}
	return nullptr;
}

ASnorkelerCharacter* ACoachCameraPawn::FindFollowSubject() const
{
	if (const APuckActor* Puck = FindPuck())
	{
		if (ASnorkelerCharacter* Carrier = Puck->GetCarrier()) { return Carrier; }
	}
	return nullptr;
}

void ACoachCameraPawn::GatherCoachTeam(TArray<EUwhPosition>& OutPositions, TArray<ASnorkelerCharacter*>& OutPawns) const
{
	OutPositions.Reset();
	OutPawns.Reset();

	UWorld* World = GetWorld();
	ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	if (!GM) { return; }

	const TArray<ASnorkelerCharacter*> Roster = GM->GetTeamPlayers(CoachTeam);
	const FSnorkelerAiFormationDef& Def = SnorkelerAiGetFormation(GM->GetFormation(CoachTeam));

	TMap<EUwhPosition, ASnorkelerCharacter*> Found;
	for (ASnorkelerCharacter* C : Roster)
	{
		if (!IsValid(C) || C->bSpectator || C->bReferee) { continue; }
		if (const ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(C->GetController()))
		{
			Found.Add(AI->GetAssignedPosition(), C);
		}
		else if (Def.Count > 0)
		{
			// The human is index 0 of the position roster, so it holds the formation's first
			// position - the same rule UwhPlaybookBuildTick uses for the human's rules.
			Found.Add(Def.Positions[0].Position, C);
		}
	}

	// Formation order, so Tab walks the line-up the way a coach reads it (offensive first).
	for (int32 Index = 0; Index < Def.Count && Index < 6; ++Index)
	{
		const EUwhPosition Position = Def.Positions[Index].Position;
		if (ASnorkelerCharacter** Pawn = Found.Find(Position))
		{
			OutPositions.Add(Position);
			OutPawns.Add(*Pawn);
			Found.Remove(Position);
		}
	}
	// Anybody pinned to a position outside this formation still deserves a slot in the cycle.
	for (const TPair<EUwhPosition, ASnorkelerCharacter*>& Pair : Found)
	{
		OutPositions.Add(Pair.Key);
		OutPawns.Add(Pair.Value);
	}
}

FVector ACoachCameraPawn::ClampToCourt(const FVector& World) const
{
	const UWorld* W = GetWorld();
	const ASnorkelerGameMode* GM = W ? W->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const FBox Court = (GM && GM->UsesArena()) ? GM->GetArena() : CoachCamDefaultCourt;

	FVector Out = World;
	Out.X = FMath::Clamp(Out.X, Court.Min.X - CoachCamPanMargin, Court.Max.X + CoachCamPanMargin);
	Out.Y = FMath::Clamp(Out.Y, Court.Min.Y - CoachCamPanMargin, Court.Max.Y + CoachCamPanMargin);
	return Out;
}

// ---------------------------------------------------------------------------
// The overhead frame
//
// We want a picture that reads like the wiki's pitch diagrams: the coach's team attacks UP the
// screen. White attacks +X, so for White world +X has to be screen up.
//
// UE's camera basis is X = forward, Y = right, Z = up, and the projection puts camera +Y on the
// right of the image and camera +Z at the top. So we need forward (0,0,-1) - straight down - with
// up = +X for White.
//
// FRotator(Pitch, Yaw, Roll) = (-90, 0, 0) gives exactly that:
//     forward = (cos p cos y, cos p sin y, sin p) = (0, 0, -1)
//     right   = (-sin y, cos y, 0)               = (0, 1, 0)
//     up      = (-sin p cos y, -sin p sin y, cos p) = (1, 0, 0)
// and the basis is consistent (forward x right = up in UE's left-handed convention), so the image
// is not mirrored: world +Y lands on the right of the screen.
//
// Black attacks -X, so its picture is the same view yawed 180: Pitch -90, Yaw 180 gives up = -X,
// right = -Y. (Yaw 90 would put world +Y up the screen instead, which is neither team's attack.)
// ---------------------------------------------------------------------------
float ACoachCameraPawn::OverheadYaw() const
{
	if (bOverheadYawOverride) { return OverheadYawOverrideDeg; }
	return (CoachTeam == EUwhTeam::White) ? 0.f : 180.f;
}

void ACoachCameraPawn::SetOverheadYawOverride(bool bEnable, float YawDeg)
{
	bOverheadYawOverride = bEnable;
	OverheadYawOverrideDeg = YawDeg;
}

static double CoachCamClampRoofZ(UWorld* World, double DesiredZ)
{
	if (!World) { return DesiredZ; }
	for (TActorIterator<ASnorkelerVenue> It(World); It; ++It)
	{
		if (IsValid(*It))
		{
			const float Limit = It->GetCoachCameraRoofLimitZ();
			if (Limit > 0.f) { return FMath::Min(DesiredZ, static_cast<double>(Limit)); }
			break;
		}
	}
	return DesiredZ;
}

void ACoachCameraPawn::SnapOverheadPose()
{
	SmoothFocus = bOverheadYawOverride ? FocusPoint : ClampToCourt(FocusPoint);
	bHasSmoothFocus = true;
	SetActorLocation(FVector(SmoothFocus.X, SmoothFocus.Y, CoachCamClampRoofZ(GetWorld(), WaterSurfaceZ + OverheadHeight)));
	SetActorRotation(FRotator(-90.f, OverheadYaw(), 0.f));
	if (Camera) { Camera->SetRelativeRotation(FRotator::ZeroRotator); }
}

void ACoachCameraPawn::SetInputBlocked(bool bBlocked)
{
	bInputBlocked = bBlocked;
	if (bBlocked)
	{
		MoveInput = FVector2D::ZeroVector;
		UpDownInput = 0.f;
		bDragHeld = false;
		bFastHeld = false;
	}
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------
void ACoachCameraPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// Held keys are applied HERE, not in the input handler: Enhanced Input's Triggered fires once
	// per frame while a key is down, so a per-event step would pan twice as far at 120 fps as at 60.
	// Free does its own integration in TickFree.
	if (Mode != ECoachCameraMode::Free)
	{
		if (!MoveInput.IsNearlyZero())
		{
			// Scaled by the height, so one second of held key covers the same fraction of the screen
			// however far out the coach has zoomed.
			const float Step = PanKeySpeed * DeltaSeconds * FMath::Max(1.f, OverheadHeight) / 900.f;
			Pan(MoveInput * Step);
		}
		if (!FMath::IsNearlyZero(UpDownInput))
		{
			Zoom(UpDownInput * ZoomKeySpeed * DeltaSeconds);
		}
	}

	switch (Mode)
	{
	case ECoachCameraMode::Overhead: TickOverhead(DeltaSeconds); break;
	case ECoachCameraMode::Follow:   TickFollow(DeltaSeconds);   break;
	case ECoachCameraMode::Eye:      TickEye(DeltaSeconds);      break;
	case ECoachCameraMode::Free:     TickFree(DeltaSeconds);     break;
	default: break;
	}

	UpdateUnderwaterPostProcess();

	// Input is edge-consumed: an axis that stopped firing this frame means the key came up.
	MoveInput = FVector2D::ZeroVector;
	UpDownInput = 0.f;
}

void ACoachCameraPawn::TickOverhead(float DeltaSeconds)
{
	FVector Target = FocusPoint;
	if (bFollowPuck)
	{
		if (const APuckActor* Puck = FindPuck())
		{
			Target = Puck->GetActorLocation();
		}
	}
	if (!bOverheadYawOverride) { Target = ClampToCourt(Target); }

	if (!bHasSmoothFocus)
	{
		SmoothFocus = Target;
		bHasSmoothFocus = true;
	}
	else
	{
		SmoothFocus = FMath::VInterpTo(SmoothFocus, Target, DeltaSeconds, FMath::Max(0.1f, OverheadInterpSpeed));
	}

	SetActorLocation(FVector(SmoothFocus.X, SmoothFocus.Y, CoachCamClampRoofZ(GetWorld(), WaterSurfaceZ + OverheadHeight)));
	SetActorRotation(FRotator(-90.f, OverheadYaw(), 0.f));
	if (Camera) { Camera->SetRelativeRotation(FRotator::ZeroRotator); }
}

void ACoachCameraPawn::TickFollow(float DeltaSeconds)
{
	const APuckActor* Puck = FindPuck();
	const ASnorkelerCharacter* Subject = FindFollowSubject();

	FVector LookAt = Puck ? Puck->GetActorLocation() : FocusPoint;
	FVector Behind = FVector(1, 0, 0);

	if (Subject)
	{
		LookAt = Puck ? Puck->GetActorLocation() : Subject->GetActorLocation();
		const FVector Velocity = Subject->GetVelocity();
		Behind = (Velocity.SizeSquared2D() > 100.0) ? Velocity.GetSafeNormal2D() : Subject->GetActorForwardVector();
	}
	else if (Puck)
	{
		// A loose puck has no heading of its own worth trusting; look down the coach team's attack
		// direction so the goal we are attacking is ahead.
		Behind = (CoachTeam == EUwhTeam::White) ? FVector(1, 0, 0) : FVector(-1, 0, 0);
	}
	Behind = Behind.GetSafeNormal2D();
	if (Behind.IsNearlyZero()) { Behind = FVector(1, 0, 0); }
	Behind = Behind.RotateAngleAxis(FollowYawOffset, FVector::UpVector);

	const FVector Desired = LookAt - Behind * FollowDistance + FVector(0, 0, FollowHeight);

	const FVector Now = bHasSmoothFocus
		? FMath::VInterpTo(GetActorLocation(), Desired, DeltaSeconds, FMath::Max(0.1f, FollowInterpSpeed))
		: Desired;
	bHasSmoothFocus = true;

	SetActorLocation(Now);
	const FVector ToTarget = LookAt - Now;
	if (!ToTarget.IsNearlyZero())
	{
		SetActorRotation(ToTarget.Rotation());
	}
	if (Camera) { Camera->SetRelativeRotation(FRotator::ZeroRotator); }
}

void ACoachCameraPawn::TickEye(float DeltaSeconds)
{
	// Re-resolved every tick (cheaply: the roster is at most twelve pawns) because a scenario
	// re-stage respawns every bot, and the stored POSITION has to find whoever plays it now.
	TArray<EUwhPosition> Positions;
	TArray<ASnorkelerCharacter*> Pawns;
	GatherCoachTeam(Positions, Pawns);

	ASnorkelerCharacter* Want = nullptr;
	const int32 Index = Positions.IndexOfByKey(EyePosition);
	if (Pawns.IsValidIndex(Index)) { Want = Pawns[Index]; }

	if (!Want)
	{
		// Nobody plays it (a short-handed roster, or the bots have not spawned yet). Keep a picture
		// rather than a black screen: run the chase view from this pawn until somebody turns up.
		if (EyePawn.IsValid())
		{
			EyePawn = nullptr;
			if (APlayerController* PC = Cast<APlayerController>(GetController()))
			{
				PC->SetViewTargetWithBlend(this, 0.f);
			}
		}
		TickFollow(DeltaSeconds);
		return;
	}

	if (EyePawn.Get() != Want)
	{
		EyePawn = Want;
		if (APlayerController* PC = Cast<APlayerController>(GetController()))
		{
			// The swimmer's own cameras (boom or mask) do the rest - that is the whole point of the
			// mode: the group sees exactly what that player sees.
			PC->SetViewTargetWithBlend(Want, 0.f);
		}
	}
}

void ACoachCameraPawn::TickFree(float DeltaSeconds)
{
	const float Speed = FreeSpeed * (bFastHeld ? FMath::Max(1.f, FreeFastMultiplier) : 1.f);
	const FRotationMatrix Basis(FreeRotation);

	FVector Move = Basis.GetUnitAxis(EAxis::X) * MoveInput.Y + Basis.GetUnitAxis(EAxis::Y) * MoveInput.X;
	Move.Z += UpDownInput;   // Q / E are world up-down, which is what "fly up" means to everybody

	if (!Move.IsNearlyZero())
	{
		FVector Next = GetActorLocation() + Move.GetClampedToMaxSize(1.f) * Speed * DeltaSeconds;
		Next.Z = CoachCamClampRoofZ(GetWorld(), Next.Z);
		SetActorLocation(Next);
	}
	SetActorRotation(FreeRotation);
	if (Camera) { Camera->SetRelativeRotation(FRotator::ZeroRotator); }
}

void ACoachCameraPawn::UpdateUnderwaterPostProcess()
{
	if (!Camera) { return; }
	// The tint follows the camera, not a pawn state (CLAUDE.md "Conventions"): whichever mode we are
	// in, the eye is under the plane or it is not. Eye mode is the swimmer's own camera, so this one
	// is not even rendering then.
	const bool bUnder = (Mode != ECoachCameraMode::Eye)
		&& (Camera->GetComponentLocation().Z <= WaterSurfaceZ);
	Camera->PostProcessBlendWeight = bUnder ? 1.f : 0.f;
}

// ---------------------------------------------------------------------------
// The water plane
// ---------------------------------------------------------------------------
void ACoachCameraPawn::ApplyWaterHidden(bool bHide)
{
	if (bHide == bWaterHidden) { return; }

	UWorld* World = GetWorld();
	if (!World) { return; }

	if (bHide)
	{
		HiddenWaterActors.Reset();
		const FString Needle = WaterActorLabel.TrimStartAndEnd();
		if (Needle.IsEmpty()) { return; }

		for (TActorIterator<AActor> It(World); It; ++It)
		{
			AActor* A = *It;
			if (!IsValid(A) || A->IsHidden()) { continue; }

			// The Python recipe matched on the editor label; a packaged build has none, so the
			// actor NAME (which the level builder derives from the same label) is matched too.
			bool bMatch = A->GetName().Contains(Needle);
#if WITH_EDITOR
			bMatch = bMatch || A->GetActorLabel().Contains(Needle);
#endif
			if (!bMatch) { continue; }

			A->SetActorHiddenInGame(true);
			HiddenWaterActors.Add(A);
		}
		bWaterHidden = true;
		UE_LOG(LogSnorkeler, Verbose, TEXT("[Coach] hid %d water actor(s) for the overhead view."),
			HiddenWaterActors.Num());
		return;
	}

	for (const TWeakObjectPtr<AActor>& Weak : HiddenWaterActors)
	{
		if (AActor* A = Weak.Get()) { A->SetActorHiddenInGame(false); }
	}
	HiddenWaterActors.Reset();
	bWaterHidden = false;
}

// ---------------------------------------------------------------------------
// Input - built at runtime, no .uassets (exactly as ASnorkelerCharacter::BuildInputAssets does)
// ---------------------------------------------------------------------------
void ACoachCameraPawn::BuildInputAssets()
{
	if (MappingContext) { return; }

	MappingContext = NewObject<UInputMappingContext>(this, TEXT("IMC_CoachCamera"));

	MoveAction = NewObject<UInputAction>(this, TEXT("IA_CoachMove"));
	MoveAction->ValueType = EInputActionValueType::Axis2D;
	UpDownAction = NewObject<UInputAction>(this, TEXT("IA_CoachUpDown"));
	UpDownAction->ValueType = EInputActionValueType::Axis1D;
	LookAction = NewObject<UInputAction>(this, TEXT("IA_CoachLook"));
	LookAction->ValueType = EInputActionValueType::Axis2D;
	ZoomAction = NewObject<UInputAction>(this, TEXT("IA_CoachZoom"));
	ZoomAction->ValueType = EInputActionValueType::Axis1D;
	DragAction = NewObject<UInputAction>(this, TEXT("IA_CoachDrag"));
	DragAction->ValueType = EInputActionValueType::Boolean;
	FastAction = NewObject<UInputAction>(this, TEXT("IA_CoachFast"));
	FastAction->ValueType = EInputActionValueType::Boolean;
	FollowAction = NewObject<UInputAction>(this, TEXT("IA_CoachFollow"));
	FollowAction->ValueType = EInputActionValueType::Boolean;
	CycleAction = NewObject<UInputAction>(this, TEXT("IA_CoachCycle"));
	CycleAction->ValueType = EInputActionValueType::Boolean;
	Mode1Action = NewObject<UInputAction>(this, TEXT("IA_CoachMode1"));
	Mode1Action->ValueType = EInputActionValueType::Boolean;
	Mode2Action = NewObject<UInputAction>(this, TEXT("IA_CoachMode2"));
	Mode2Action->ValueType = EInputActionValueType::Boolean;
	Mode3Action = NewObject<UInputAction>(this, TEXT("IA_CoachMode3"));
	Mode3Action->ValueType = EInputActionValueType::Boolean;
	Mode4Action = NewObject<UInputAction>(this, TEXT("IA_CoachMode4"));
	Mode4Action->ValueType = EInputActionValueType::Boolean;

	auto MakeSwizzle = [this]() { return NewObject<UInputModifierSwizzleAxis>(this); };   // default YXZ
	auto MakeNegate = [this]()
	{
		UInputModifierNegate* N = NewObject<UInputModifierNegate>(this);
		N->bX = true; N->bY = true; N->bZ = true;
		return N;
	};

	// WASD and the arrow keys -> (X = right, Y = forward), the same convention IA_Move uses.
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::W); M.Modifiers.Add(MakeSwizzle()); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::Up); M.Modifiers.Add(MakeSwizzle()); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::S); M.Modifiers.Add(MakeNegate()); M.Modifiers.Add(MakeSwizzle()); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::Down); M.Modifiers.Add(MakeNegate()); M.Modifiers.Add(MakeSwizzle()); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::A); M.Modifiers.Add(MakeNegate()); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(MoveAction, EKeys::Left); M.Modifiers.Add(MakeNegate()); }
	{ MappingContext->MapKey(MoveAction, EKeys::D); }
	{ MappingContext->MapKey(MoveAction, EKeys::Right); }
	{ MappingContext->MapKey(MoveAction, EKeys::Gamepad_Left2D); }

	// Q down, E up.
	{ MappingContext->MapKey(UpDownAction, EKeys::E); }
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(UpDownAction, EKeys::Q); M.Modifiers.Add(MakeNegate()); }

	// Mouse look (negate Y so dragging the mouse forward looks up, as the swimmer's does), only
	// acted on while the right button is held.
	{ FEnhancedActionKeyMapping& M = MappingContext->MapKey(LookAction, EKeys::Mouse2D);
	  UInputModifierNegate* N = NewObject<UInputModifierNegate>(this); N->bX = false; N->bY = true; N->bZ = false;
	  M.Modifiers.Add(N); }
	{ MappingContext->MapKey(LookAction, EKeys::Gamepad_Right2D); }
	{ MappingContext->MapKey(DragAction, EKeys::RightMouseButton); }

	{ MappingContext->MapKey(ZoomAction, EKeys::MouseWheelAxis); }
	{ MappingContext->MapKey(FastAction, EKeys::LeftShift); }
	{ MappingContext->MapKey(FollowAction, EKeys::F); }
	{ MappingContext->MapKey(CycleAction, EKeys::Tab); }
	{ MappingContext->MapKey(Mode1Action, EKeys::One); }
	{ MappingContext->MapKey(Mode2Action, EKeys::Two); }
	{ MappingContext->MapKey(Mode3Action, EKeys::Three); }
	{ MappingContext->MapKey(Mode4Action, EKeys::Four); }
}

void ACoachCameraPawn::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	BuildInputAssets();

	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (ULocalPlayer* LP = PC->GetLocalPlayer())
		{
			if (UEnhancedInputLocalPlayerSubsystem* Sub = LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
			{
				// Priority 1: above the swimmer's own context, which stays registered while the
				// coach camera is possessed (its bindings are off the input stack, so nothing of
				// the swimmer's fires - but a higher priority keeps the intent honest).
				Sub->AddMappingContext(MappingContext, 1);
			}
		}
	}

	if (UEnhancedInputComponent* EIC = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		EIC->BindAction(MoveAction, ETriggerEvent::Triggered, this, &ACoachCameraPawn::Input_Move);
		EIC->BindAction(UpDownAction, ETriggerEvent::Triggered, this, &ACoachCameraPawn::Input_UpDown);
		EIC->BindAction(LookAction, ETriggerEvent::Triggered, this, &ACoachCameraPawn::Input_Look);
		EIC->BindAction(ZoomAction, ETriggerEvent::Triggered, this, &ACoachCameraPawn::Input_Zoom);
		EIC->BindAction(DragAction, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_DragStart);
		EIC->BindAction(DragAction, ETriggerEvent::Completed, this, &ACoachCameraPawn::Input_DragEnd);
		EIC->BindAction(DragAction, ETriggerEvent::Canceled, this, &ACoachCameraPawn::Input_DragEnd);
		EIC->BindAction(FastAction, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_FastStart);
		EIC->BindAction(FastAction, ETriggerEvent::Completed, this, &ACoachCameraPawn::Input_FastEnd);
		EIC->BindAction(FastAction, ETriggerEvent::Canceled, this, &ACoachCameraPawn::Input_FastEnd);
		EIC->BindAction(FollowAction, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_ToggleFollow);
		EIC->BindAction(CycleAction, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_Cycle);
		EIC->BindAction(Mode1Action, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_Mode1);
		EIC->BindAction(Mode2Action, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_Mode2);
		EIC->BindAction(Mode3Action, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_Mode3);
		EIC->BindAction(Mode4Action, ETriggerEvent::Started, this, &ACoachCameraPawn::Input_Mode4);
	}
	else
	{
		UE_LOG(LogSnorkeler, Error, TEXT("[Coach] EnhancedInputComponent missing - the coach camera has no keys."));
	}
}

// Both of these only RECORD: Tick applies them with the frame's dt (see the note there). In Free
// they fly the camera, everywhere else they pan and zoom.
void ACoachCameraPawn::Input_Move(const FInputActionValue& Value)
{
	if (bInputBlocked) { return; }
	MoveInput = Value.Get<FVector2D>();
}

void ACoachCameraPawn::Input_UpDown(const FInputActionValue& Value)
{
	if (bInputBlocked) { return; }
	UpDownInput = Value.Get<float>();
}

void ACoachCameraPawn::Input_Look(const FInputActionValue& Value)
{
	if (bInputBlocked || !bDragHeld) { return; }   // right-mouse drag, so a bare mouse move never disturbs the shot
	const FVector2D Axis = Value.Get<FVector2D>();
	Orbit(FVector2D(Axis.X, Axis.Y));
}

void ACoachCameraPawn::Input_Zoom(const FInputActionValue& Value)
{
	if (bInputBlocked) { return; }
	Zoom(Value.Get<float>() * ZoomStepCm);
}

void ACoachCameraPawn::Input_DragStart() { if (!bInputBlocked) { bDragHeld = true; } }
void ACoachCameraPawn::Input_DragEnd()   { bDragHeld = false; }
void ACoachCameraPawn::Input_FastStart() { if (!bInputBlocked) { bFastHeld = true; } }
void ACoachCameraPawn::Input_FastEnd()   { bFastHeld = false; }

void ACoachCameraPawn::Input_ToggleFollow() { if (!bInputBlocked) { SetFollowPuck(!bFollowPuck); } }
void ACoachCameraPawn::Input_Cycle()        { if (!bInputBlocked) { CycleEyePosition(1); } }
void ACoachCameraPawn::Input_Mode1()        { if (!bInputBlocked) { SetMode(ECoachCameraMode::Overhead); } }
void ACoachCameraPawn::Input_Mode2()        { if (!bInputBlocked) { SetMode(ECoachCameraMode::Follow); } }
void ACoachCameraPawn::Input_Mode3()        { if (!bInputBlocked) { SetMode(ECoachCameraMode::Eye); } }
void ACoachCameraPawn::Input_Mode4()        { if (!bInputBlocked) { SetMode(ECoachCameraMode::Free); } }

void ACoachCameraPawn::RemoveCoachMappingContext(AController* FromController)
{
	if (!MappingContext) { return; }
	const APlayerController* PC = Cast<APlayerController>(FromController);
	if (!PC) { return; }
	if (const ULocalPlayer* LP = PC->GetLocalPlayer())
	{
		if (UEnhancedInputLocalPlayerSubsystem* Sub = LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
		{
			Sub->RemoveMappingContext(MappingContext);
		}
	}
}

void ACoachCameraPawn::UnPossessed()
{
	// Controller is still set here; APawn::UnPossessed clears it.
	RemoveCoachMappingContext(GetController());
	Super::UnPossessed();
}
