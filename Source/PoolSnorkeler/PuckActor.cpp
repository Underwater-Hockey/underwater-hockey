#include "PuckActor.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerGameMode.h"
#include "UwhPlaybookSubsystem.h"
#include "UwhPuckSkid.h"
#include "UwhPuckIntercept.h"
#include "UwhPuckRebound.h"
#include "UwhGoalActor.h"
#include "Components/BoxComponent.h"
#include "HAL/IConsoleManager.h"
#include "UwhSignalSynth.h"

#include "Components/AudioComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInterface.h"
#include "Math/RotationMatrix.h"
#include "Misc/App.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundWaveProcedural.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogPuck, Log, All);

static TAutoConsoleVariable<int32> CVarSnorkelerPuckIntercept(
	TEXT("snorkeler.PuckIntercept"),
	1,
	TEXT("Enable swept pass/shot interception by bottom swimmers' blades (0 = disabled, exact pre-interception behaviour)."),
	ECVF_Default);

bool APuckActor::IsPuckInterceptEnabled()
{
	return CVarSnorkelerPuckIntercept.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarSnorkelerPuckWallRebound(
	TEXT("snorkeler.PuckWallRebound"),
	1,
	TEXT("Enable deterministic split-step wall rebounds for sliding and flying pucks (0 = disabled, exact pre-rebound behaviour)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerPuckBodyDeflect(
	TEXT("snorkeler.PuckBodyDeflect"),
	1,
	TEXT("Enable gameplay-capsule swimmer body deflections for sliding and low-flying pucks (0 = disabled)."),
	ECVF_Default);

bool APuckActor::IsPuckWallReboundEnabled()
{
	return CVarSnorkelerPuckWallRebound.GetValueOnGameThread() != 0;
}

bool APuckActor::IsPuckBodyDeflectEnabled()
{
	return CVarSnorkelerPuckBodyDeflect.GetValueOnGameThread() != 0;
}

namespace
{
	// /Engine/BasicShapes/Cylinder is 100 cm tall and 100 cm across.
	constexpr float PuckDiameterScale = 0.08f;   //  80 mm
	constexpr float PuckThicknessScale = 0.03f;  //  30 mm

	/** Lying flat, yawed to face Dir: the cylinder axis (local +Z) stays vertical. */
	FQuat PuckFlatOrientation(const FVector& Dir)
	{
		return FRotationMatrix::MakeFromXZ(Dir, FVector::UpVector).ToQuat();
	}

	/** Stood on edge like a rolling coin: the cylinder axis is laid along Dir, so the two flat
		faces look forward and back. Built by rotating the flat pose 90 deg about the travel-right
		axis (UE quat order: A * B applies B first, then A). */
	/** Stood on its edge EDGE-FIRST, like a rolling coin: the flat disc turned 90 deg about the travel
	    direction, so the cylinder axis lies sideways, the thin edge leads and the flat faces look left
	    and right. (It used to turn about the sideways axis, which put a flat face into the water.) */
	FQuat PuckEdgeOrientation(const FVector& Dir)
	{
		const FVector Fwd = Dir.GetSafeNormal2D();
		if (Fwd.IsNearlyZero())
		{
			return PuckFlatOrientation(Dir);
		}
		return FQuat(Fwd, FMath::DegreesToRadians(90.f)) * PuckFlatOrientation(Dir);
	}

	/** Share of a flick's range covered at normalised flight time U: quick off the stick, slowing as
	    water drag bites (1 - e^-kU) / (1 - e^-k); straight-line for k ~ 0. */
	float SnorkelerPuckFlickAlong(float U, float Drag)
	{
		const float T = FMath::Clamp(U, 0.f, 1.f);
		if (Drag < 0.01f) { return T; }
		return (1.f - FMath::Exp(-Drag * T)) / (1.f - FMath::Exp(-Drag));
	}

	/** Share of the apex height at normalised flight time U: an ease-out climb to the apex over
	    ApexFrac, then a glide that turns into a sink, 1 - s^SinkExp, back down to the tile. */
	float SnorkelerPuckFlickHeight(float U, float ApexFrac, float SinkExp)
	{
		const float T = FMath::Clamp(U, 0.f, 1.f);
		const float A = FMath::Clamp(ApexFrac, 0.05f, 0.9f);
		if (T <= A)
		{
			return FMath::Sin(0.5f * UE_PI * T / A);
		}
		const float S = (T - A) / (1.f - A);
		return 1.f - FMath::Pow(S, FMath::Max(0.5f, SinkExp));
	}

	/** The landing skid of a flick with this range and flight time: it carries on at the drag curve's
	    own touchdown speed and stops within SlideDistance cm and SlideSeconds s (UwhPuckSkid.h). */
	FUwhPuckSkid SnorkelerPuckLandingSkid(float Range, float Duration, float Drag, float SlideDistance, float SlideSeconds)
	{
		// Unclamped: a 40 cm/s floor used to speed a soft flick (~27 cm/s at 40% power) up at touchdown.
		return UwhComputePuckSkid(UwhFlickTouchdownSpeed(Range, Duration, Drag), FMath::Max(0.f, SlideDistance), SlideSeconds);
	}
}

APuckActor::APuckActor()
{
	PrimaryActorTick.bCanEverTick = true;

	PuckMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PuckMesh"));
	SetRootComponent(PuckMesh);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	if (CylFinder.Succeeded())
	{
		PuckMesh->SetStaticMesh(CylFinder.Object);
	}
	PuckMesh->SetRelativeScale3D(FVector(PuckDiameterScale, PuckDiameterScale, PuckThicknessScale));
	PuckMesh->SetMobility(EComponentMobility::Movable);
	// Kinematic: the swimmer never bumps it around, gameplay code moves it.
	PuckMesh->SetSimulatePhysics(false);
	PuckMesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	// WorldDynamic (it moves) and overlap-everything, so the goal triggers see it arrive.
	PuckMesh->SetCollisionObjectType(ECC_WorldDynamic);
	PuckMesh->SetCollisionResponseToAllChannels(ECR_Overlap);
	PuckMesh->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Overlap);
	PuckMesh->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	PuckMesh->SetGenerateOverlapEvents(true);
	PuckMesh->bCastDynamicShadow = true;

	PuckVisualMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PuckVisualMesh"));
	PuckVisualMesh->SetupAttachment(PuckMesh);
	if (CylFinder.Succeeded())
	{
		PuckVisualMesh->SetStaticMesh(CylFinder.Object);
	}
	PuckVisualMesh->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
	PuckVisualMesh->SetRelativeScale3D(FVector::OneVector);
	PuckVisualMesh->SetMobility(EComponentMobility::Movable);
	PuckVisualMesh->SetSimulatePhysics(false);
	PuckVisualMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	PuckVisualMesh->SetGenerateOverlapEvents(false);
	PuckVisualMesh->bCastDynamicShadow = true;

	ImpactAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("PuckImpactAudio"));
	ImpactAudio->SetupAttachment(PuckMesh);
	ImpactAudio->bAutoActivate = false;
	ImpactAudio->bOverrideAttenuation = true;
	ImpactAudio->AttenuationOverrides.bAttenuate = true;
	ImpactAudio->AttenuationOverrides.bSpatialize = true;
	ImpactAudio->AttenuationOverrides.AttenuationShapeExtents = FVector(120.f);
	ImpactAudio->AttenuationOverrides.FalloffDistance = 2400.f;

	SlideAudio = CreateDefaultSubobject<UAudioComponent>(TEXT("PuckSlideAudio"));
	SlideAudio->SetupAttachment(PuckMesh);
	SlideAudio->bAutoActivate = false;
	SlideAudio->bOverrideAttenuation = true;
	SlideAudio->AttenuationOverrides.bAttenuate = true;
	SlideAudio->AttenuationOverrides.bSpatialize = true;
	SlideAudio->AttenuationOverrides.AttenuationShapeExtents = FVector(100.f);
	SlideAudio->AttenuationOverrides.FalloffDistance = 1800.f;
}

void APuckActor::InitPuckAudio()
{
	if (!FApp::CanEverRender()) { return; }
	{
		TArray<float> Samples;
		UwhSignalSynth::AddPuckStickHit(Samples, SoundSeed++);
		UwhSignalSynth::ToPcm16(Samples, 0.88f, HitPcm);
	}
	{
		TArray<float> Samples;
		UwhSignalSynth::AddPuckGoalLanding(Samples, SoundSeed++);
		UwhSignalSynth::ToPcm16(Samples, 0.92f, GoalPcm);
	}
	{
		TArray<float> Samples;
		UwhSignalSynth::RenderPuckTileSlideLoop(Samples, 1.2f, SoundSeed++);
		UwhSignalSynth::ToPcm16(Samples, 0.55f, SlidePcm);
		SlideWave = NewObject<USoundWaveProcedural>(this);
		SlideWave->SetSampleRate(UwhSignalSynth::SampleRate);
		SlideWave->NumChannels = 1;
		SlideWave->Duration = INDEFINITELY_LOOPING_DURATION;
		SlideWave->bLooping = false;
		if (SlideAudio) { SlideAudio->SetSound(SlideWave); }
	}
}

void APuckActor::PlayStickHitSound(float Velocity)
{
	if (!ImpactAudio || HitPcm.IsEmpty() || !FApp::CanEverRender()) { return; }
	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
	Wave->SetSampleRate(UwhSignalSynth::SampleRate);
	Wave->NumChannels = 1;
	Wave->Duration = static_cast<float>(HitPcm.Num() / 2) / static_cast<float>(UwhSignalSynth::SampleRate);
	Wave->QueueAudio(HitPcm.GetData(), HitPcm.Num());
	ImpactAudio->SetSound(Wave);
	ImpactAudio->SetVolumeMultiplier(FMath::Clamp(Velocity, 0.2f, 1.0f) * 0.72f);
	ImpactAudio->SetPitchMultiplier(FMath::FRandRange(0.93f, 1.08f));
	ImpactAudio->Play();
}

void APuckActor::PlayGoalLandingSound()
{
	if (!ImpactAudio || GoalPcm.IsEmpty() || !FApp::CanEverRender()) { return; }
	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
	Wave->SetSampleRate(UwhSignalSynth::SampleRate);
	Wave->NumChannels = 1;
	Wave->Duration = static_cast<float>(GoalPcm.Num() / 2) / static_cast<float>(UwhSignalSynth::SampleRate);
	Wave->QueueAudio(GoalPcm.GetData(), GoalPcm.Num());
	ImpactAudio->SetSound(Wave);
	ImpactAudio->SetVolumeMultiplier(0.90f);
	ImpactAudio->SetPitchMultiplier(FMath::FRandRange(0.97f, 1.03f));
	ImpactAudio->Play();
}

void APuckActor::UpdateSlideAudio(float DeltaSeconds)
{
	if (!SlideAudio || !SlideWave || SlidePcm.IsEmpty() || !FApp::CanEverRender()) { return; }
	const bool bSlidingOnTile = (Motion == EPuckMotion::Sliding && SlideSpeed > 18.f);
	if (!bSlidingOnTile)
	{
		if (SlideAudio->IsPlaying()) { SlideAudio->Stop(); }
		if (SlideWave->GetAvailableAudioByteCount() > 0) { SlideWave->ResetAudio(); }
		return;
	}
	// Muffle further when the listener camera is above water.
	float AirScale = 1.f;
	if (const UWorld* World = GetWorld())
	{
		if (const APlayerController* PC = World->GetFirstPlayerController())
		{
			FVector CamLoc; FRotator CamRot;
			PC->GetPlayerViewPoint(CamLoc, CamRot);
			if (bHasWaterBox && CamLoc.Z > WaterBox.Max.Z) { AirScale = 0.22f; }
		}
	}
	const float SpeedFrac = FMath::Clamp((SlideSpeed - 18.f) / 240.f, 0.f, 1.f);
	SlideAudio->SetVolumeMultiplier(SpeedFrac * 0.42f * AirScale);
	SlideAudio->SetPitchMultiplier(0.85f + 0.30f * SpeedFrac);
	if (SlideWave->GetAvailableAudioByteCount() < SlidePcm.Num())
	{
		SlideWave->QueueAudio(SlidePcm.GetData(), SlidePcm.Num());
	}
	if (!SlideAudio->IsPlaying())
	{
		SlideAudio->Play();
	}
}

float APuckActor::GetRestZ() const
{
	const float HalfThickness = 50.f * (PuckMesh ? PuckMesh->GetRelativeScale3D().Z : PuckThicknessScale);
	return FloorZ + HalfThickness;
}

void APuckActor::BeginPlay()
{
	Super::BeginPlay();
	InitPuckAudio();
	ApplyPuckMaterial();
	if (PuckVisualMesh)
	{
		if (!FApp::CanEverRender())
		{
			PuckVisualMesh->SetVisibility(false, false);
		}
		else
		{
			PuckMesh->SetVisibility(false, false);
			PuckVisualMesh->SetVisibility(true, false);
		}
	}

	// Settle onto the floor in case the level placed it a little high or low.
	FVector L = GetActorLocation();
	L.Z = GetRestZ();
	SetActorLocation(L);

	Motion = EPuckMotion::Resting;
}

void APuckActor::ApplyPuckMaterial()
{
	if (!PuckMesh) { return; }

	UMaterialInterface* M = PuckMaterial.LoadSynchronous();
	if (!M)
	{
		// Soft paths with graceful fallbacks; never hard-crash on a missing asset.
		const TCHAR* Paths[] = {
			TEXT("/Game/Pool/Materials/M_Puck.M_Puck"),
			TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"),
			TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"),
		};
		for (const TCHAR* P : Paths)
		{
			M = Cast<UMaterialInterface>(StaticLoadObject(UMaterialInterface::StaticClass(), nullptr, P, nullptr, LOAD_NoWarn | LOAD_Quiet));
			if (M) { break; }
		}
	}
	if (M) { PuckMesh->SetMaterial(0, M); if (PuckVisualMesh) { PuckVisualMesh->SetMaterial(0, M); } }
}

void APuckActor::SetCarrier(ASnorkelerCharacter* NewCarrier)
{
	// Tick after whoever carries the puck, so the carry reads the stick point the carrier placed THIS
	// frame instead of last frame's (a frame of trail at swimming speed was part of the elastic feel).
	if (ASnorkelerCharacter* Old = Carrier.Get())
	{
		if (Old != NewCarrier) { RemoveTickPrerequisiteActor(Old); }
	}
	// Who had it BEFORE, so a pick-up off the tile can be told from a hand-over: TransferTo comes
	// through here too, and raises OnPuckTransferred of its own.
	ASnorkelerCharacter* const Previous = Carrier.Get();
	Carrier = NewCarrier;
	if (NewCarrier)
	{
		AddTickPrerequisiteActor(NewCarrier);
		CarryTime = 0.f;
		bLandingSkid = false;
		Motion = EPuckMotion::Carried;
		SlideSpeed = 0.f;
		FlightTime = 0.f;
		FlightDuration = 0.f;
		EdgeBlend = 0.f;
		ResetVisualPresentation();

		if (!Previous)
		{
			OnPuckPickedUp.Broadcast(NewCarrier);
		}
	}
}

void APuckActor::ClearCarrier()
{
	if (ASnorkelerCharacter* Old = Carrier.Get()) { RemoveTickPrerequisiteActor(Old); }
	ASnorkelerCharacter* const Previous = Carrier.Get();
	Carrier = nullptr;
	if (Motion == EPuckMotion::Carried)
	{
		Motion = EPuckMotion::Resting;
	}

	// A carrier losing it (leaving the bottom, surfacing, being reset) is a release with no push
	// behind it, so the play sees the puck come loose. Bump and Flick never come through here -
	// BeginLaunch detaches by hand and raises the event itself - and neither does a re-spot
	// (ResetTo clears the carrier directly, because a referee putting the puck back is not a play).
	if (Previous)
	{
		// The character's own back-pointer is cleared here as well, before anybody hears about the
		// release: every caller clears it on the line after this call, and a listener that looked at
		// Previous->CarriedPuck during the broadcast would otherwise see the stale puck.
		Previous->CarriedPuck = nullptr;
		OnPuckReleased.Broadcast(Previous, EUwhPuckRelease::Drop);
	}
}

bool APuckActor::IsCarriable() const
{
	return !Carrier.IsValid() && Motion == EPuckMotion::Resting && PickupLock <= 0.f;
}

bool APuckActor::IsCarriableBy(const ASnorkelerCharacter* Who) const
{
	if (!IsCarriable()) { return false; }
	// A player who is not in the game (on the bench or swimming to it) never touches the puck.
	if (Who && !Who->bReferee && !Who->IsActivePlayer()) { return false; }
	const UWorld* World = GetWorld();

	// Match phase (docs/referees.md): while play is live only a PLAYER may pick the puck up - a
	// water referee never does; during the dead ball after a goal nobody may, except the referee
	// bringing it back to the centre spot, and only in the PuckReturn phase.
	// Coach mode (docs/coach_mode.md): a bot on a Static or Passive side is a cone in the picture,
	// so it never takes a puck that slides into its stick - otherwise every pass across a "passive"
	// defence ended on the first defender in the lane. Humans and Default-mode bots are untouched.
	if (Who && World && Who->bAiPawn)
	{
		if (const UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(World))
		{
			if (Playbook->GetTeamMode(Who->GetTeam()) != EUwhOpponentMode::Default) { return false; }
			// A pass to a named receiver is theirs to take: neither the passer nor a teammate may
			// scoop it while it is still on its way, and the defence may not take it off the floor
			// once it has stopped with the receiver standing over it (PassArrivalRadius). A pass
			// still travelling is a fair contest.
			if (Playbook->IsPassReservedAgainst(Who)) { return false; }
		}
	}

	if (Who && World)
	{
		if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			const EUwhMatchPhase Phase = GM->GetMatchPhase();
			if (Who->bReferee)
			{
				// ...and only until it has been placed: once it sits on the centre spot the referee
				// swimming off to its restart spot must not scoop it straight back up (it did - the
				// puck rode along and was dropped a metre off the spot when the referee surfaced).
				if (Phase != EUwhMatchPhase::PuckReturn || GM->IsPuckPlaced()) { return false; }
			}
			else if (Phase != EUwhMatchPhase::Playing)
			{
				return false;
			}
		}
	}

	// The player it was just taken from has to work for it again rather than grabbing it back the
	// moment the thief loses it.
	if (Who && Who == StealVictim.Get())
	{
		if (World && World->GetTimeSeconds() < StealProtectUntil) { return false; }
	}
	return true;
}

bool APuckActor::CanTransferTo(const ASnorkelerCharacter* NewCarrier) const
{
	if (!NewCarrier || NewCarrier == Carrier.Get()) { return false; }

	const UWorld* World = GetWorld();

	// Coach mode: a fresh carrier gets CoachCarryGraceSeconds to make their first touch (see the
	// property). Only while a play is actually running, so match play is untouched.
	if (CarryTime < CoachCarryGraceSeconds && Carrier.IsValid())
	{
		if (const UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(World))
		{
			if (Playbook->IsActive(EUwhTeam::White) || Playbook->IsActive(EUwhTeam::Black)) { return false; }
		}
	}

	// The player it was just taken from cannot snatch it straight back: the same StealProtectSeconds
	// lock that IsCarriableBy applies to a pick-up applies to a counter-steal, so possession really
	// does change hands for a moment and the victim has to re-engage.
	if (NewCarrier == StealVictim.Get() && World && World->GetTimeSeconds() < StealProtectUntil)
	{
		return false;
	}
	return true;
}

bool APuckActor::TransferTo(ASnorkelerCharacter* NewCarrier)
{
	if (!CanTransferTo(NewCarrier)) { return false; }
	const UWorld* World = GetWorld();

	ASnorkelerCharacter* Old = Carrier.Get();
	if (Old && Old->CarriedPuck.Get() == this) { Old->CarriedPuck = nullptr; }

	// The thief takes it cleanly: cancel any slide / flight bookkeeping and clear the pick-up lock
	// so nothing left over from a bump can block the new carry...
	SlideSpeed = 0.f;
	FlightTime = 0.f;
	FlightDuration = 0.f;
	EdgeBlend = 0.f;
	PickupLock = 0.f;

	// ...but arm the same lock against the player it came off, so a steal cannot be undone instantly.
	StealVictim = Old;
	StealProtectUntil = (World ? World->GetTimeSeconds() : 0.0) + static_cast<double>(FMath::Max(0.f, StealProtectSeconds));

	SetCarrier(NewCarrier);                 // Motion -> Carried
	NewCarrier->CarriedPuck = this;
	// Possession changed hands: the thief's team counts a steal, the victim's a turnover.
	OnPuckTransferred.Broadcast(Old, NewCarrier);
	// Keep the basin cached off the new carrier; Tick then follows their stick point exactly as it
	// does after a normal pick-up (no snap - the thief is within StealRadius already).
	RefreshWaterBounds();

	UE_LOG(LogPuck, Log, TEXT("Puck taken from %s by %s at %s"),
		Old ? *Old->GetName() : TEXT("nobody"), *NewCarrier->GetName(), *GetActorLocation().ToCompactString());
	return true;
}

void APuckActor::ResetTo(const FVector& NewLocation)
{
	// Drop BOTH sides of the carry. Clearing only the puck's own Carrier left the swimmer holding
	// a stale CarriedPuck until the 1.5x ArmReach release check happened to fire (~3 s), during
	// which they could not pick the re-spotted puck up again.
	if (ASnorkelerCharacter* C = Carrier.Get())
	{
		if (C->CarriedPuck.Get() == this) { C->CarriedPuck = nullptr; }
		RemoveTickPrerequisiteActor(C);
	}
	// Cleared directly rather than through ClearCarrier(): a re-spot is the referee putting the puck
	// back on the centre spot, not a player releasing it, so it raises no OnPuckReleased.
	Carrier = nullptr;

	// A re-spot also cancels any bump / flick in flight, and is immediately pickable again.
	Motion = EPuckMotion::Resting;
	SlideSpeed = 0.f;
	FlightTime = 0.f;
	FlightDuration = 0.f;
	EdgeBlend = 0.f;
	PickupLock = 0.f;
	bLandingSkid = false;
	LastLauncher = nullptr;
	LastLaunchWorldTime = -1000.0;
	InterceptLockUntil = -1000.0;
	BodyDeflectLockUntil = -1000.0;

	FVector L = NewLocation;
	L.Z = GetRestZ();
	SetActorLocation(L, false, nullptr, ETeleportType::TeleportPhysics);
	SetActorRotation(FRotator::ZeroRotator);
	ResetVisualPresentation();
	UE_LOG(LogPuck, Log, TEXT("Puck re-spotted at %s"), *L.ToCompactString());
}

// ---------------------------------------------------------------------------
// Bump and flick
// ---------------------------------------------------------------------------
void APuckActor::MoveKinematic(const FVector& NewLocation)
{
	// No sweep and no teleport flag: a plain kinematic move still updates overlaps, which is what
	// lets AUwhGoalActor's begin-overlap fire when a bumped or flicked puck reaches a trough.
	SetActorLocation(NewLocation, false, nullptr, ETeleportType::None);
}

void APuckActor::RefreshWaterBounds()
{
	// The bounded pitch wins over the pool basin: the kerb barrier is what the puck slides into.
	if (UWorld* W = GetWorld())
	{
		if (const ASnorkelerGameMode* GM = W->GetAuthGameMode<ASnorkelerGameMode>())
		{
			if (GM->UsesArena())
			{
				WaterBox = GM->GetArena();
				bHasWaterBox = true;
				return;
			}
		}
	}
	if (const ASnorkelerCharacter* C = Carrier.Get())
	{
		if (const USnorkelerMovementComponent* MC = C->GetSnorkelerMovement())
		{
			if (MC->bHasWater)
			{
				WaterBox = MC->WaterBounds;
				bHasWaterBox = true;
				return;
			}
		}
	}
	if (bHasWaterBox) { return; }

	// Loose and nothing cached yet (a puck bumped on the very first carry): ask any swimmer that
	// has registered water. Only ever runs while the cache is cold, so it is not a per-frame walk.
	UWorld* World = GetWorld();
	if (!World) { return; }
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		const ASnorkelerCharacter* Swimmer = *It;
		if (!Swimmer) { continue; }
		if (const USnorkelerMovementComponent* MC = Swimmer->GetSnorkelerMovement())
		{
			if (MC->bHasWater)
			{
				WaterBox = MC->WaterBounds;
				bHasWaterBox = true;
				return;
			}
		}
	}
}

bool APuckActor::ClampToWater(FVector& InOutLocation) const
{
	if (!bHasWaterBox) { return false; }

	const FBox Basin = WaterBox.ExpandBy(FVector(-WallInset, -WallInset, 0.f));
	const double WasX = InOutLocation.X;
	const double WasY = InOutLocation.Y;
	InOutLocation.X = FMath::Clamp(InOutLocation.X, Basin.Min.X, Basin.Max.X);
	InOutLocation.Y = FMath::Clamp(InOutLocation.Y, Basin.Min.Y, Basin.Max.Y);
	return !FMath::IsNearlyEqual(WasX, InOutLocation.X, 0.01) || !FMath::IsNearlyEqual(WasY, InOutLocation.Y, 0.01);
}

FVector APuckActor::GetPredictedRestLocation() const
{
	FVector L = GetActorLocation();
	if (IsPuckWallReboundEnabled() && bHasWaterBox && (Motion == EPuckMotion::Sliding || Motion == EPuckMotion::Flying))
	{
		const FBox Basin = WaterBox.ExpandBy(FVector(-WallInset, -WallInset, 0.f));
		const FUwhArenaBox2D Arena{ Basin.Min.X, Basin.Max.X, Basin.Min.Y, Basin.Max.Y };
		FUwhWallReboundParams WParams;
		WParams.NormalRestitution = static_cast<double>(WallNormalRestitution);
		WParams.TangentRetention  = static_cast<double>(WallTangentRetention);
		WParams.MinReboundSpeed   = static_cast<double>(WallMinReboundSpeed);

		if (Motion == EPuckMotion::Sliding)
		{
			const double Decel = static_cast<double>(FMath::Max(1.f, bLandingSkid ? SkidDecel : SlideDeceleration));
			const FUwhSlideReboundResult Res = UwhStepSlideWithWallRebounds(
				L.X, L.Y, MotionDir.X, MotionDir.Y, static_cast<double>(SlideSpeed), Decel, 1e6, Arena, WParams);
			return FVector(Res.EndX, Res.EndY, static_cast<double>(GetRestZ()));
		}
		else
		{
			// Check if the flight hits a wall mid-air before touchdown.
			const FVector Touchdown = FlightOrigin + MotionDir * static_cast<double>(FlightRange);
			const FUwhWallHit2D FHit = UwhFindFirstWallHit2D(FlightOrigin.X, FlightOrigin.Y, Touchdown.X, Touchdown.Y, Arena);
			if (FHit.bHit)
			{
				FUwhPuckStepSpeed FSpd;
				FSpd.Kind = EUwhPuckStepKind::Flying;
				FSpd.FlightRange = static_cast<double>(FlightRange);
				FSpd.FlightDuration = static_cast<double>(FlightDuration);
				FSpd.WaterDrag = static_cast<double>(FlickWaterDrag);
				FSpd.Along0 = 0.0;
				FSpd.Along1 = 1.0;
				const double VHit = UwhPuckSpeedAtU(FSpd, FHit.TimeU);
				double Rvx = 0.0, Rvy = 0.0;
				UwhReflectWallVelocity2D(MotionDir.X * VHit, MotionDir.Y * VHit, FHit, WParams, Rvx, Rvy);
				const double NewV = std::hypot(Rvx, Rvy);
				if (NewV < WParams.MinReboundSpeed)
				{
					return FVector(FHit.HitX, FHit.HitY, static_cast<double>(GetRestZ()));
				}
				const double BounceV = std::min(NewV, static_cast<double>(FlickWallMaxBounceSpeed));
				const FUwhSlideReboundResult Res = UwhStepSlideWithWallRebounds(
					FHit.HitX + FHit.NormalX * WParams.PushInEpsilon,
					FHit.HitY + FHit.NormalY * WParams.PushInEpsilon,
					Rvx / NewV, Rvy / NewV, BounceV, static_cast<double>(FMath::Max(1.f, SlideDeceleration)), 1e6, Arena, WParams);
				return FVector(Res.EndX, Res.EndY, static_cast<double>(GetRestZ()));
			}
			const FUwhPuckSkid Skid = SnorkelerPuckLandingSkid(FlightRange, FlightDuration, FlickWaterDrag,
				LandingSlideDistance, LandingSlideSeconds);
			if (Skid.Distance > 0.f && Skid.Decel > 0.f)
			{
				const FUwhSlideReboundResult Res = UwhStepSlideWithWallRebounds(
					Touchdown.X, Touchdown.Y, MotionDir.X, MotionDir.Y,
					static_cast<double>(Skid.Speed), static_cast<double>(Skid.Decel), 1e6, Arena, WParams);
				return FVector(Res.EndX, Res.EndY, static_cast<double>(GetRestZ()));
			}
			FVector Out = Touchdown;
			Out.Z = GetRestZ();
			ClampToWater(Out);
			return Out;
		}
	}

	if (Motion == EPuckMotion::Sliding)
	{
		const float Decel = FMath::Max(1.f, bLandingSkid ? SkidDecel : SlideDeceleration);
		L += MotionDir * static_cast<double>(SlideSpeed * SlideSpeed / (2.f * Decel));
	}
	else if (Motion == EPuckMotion::Flying)
	{
		// The same skid TickFlight will start at touchdown, which is shorter than LandingSlideDistance
		// after a slow landing.
		const FUwhPuckSkid Skid = SnorkelerPuckLandingSkid(FlightRange, FlightDuration, FlickWaterDrag,
			LandingSlideDistance, LandingSlideSeconds);
		L = FlightOrigin + MotionDir * static_cast<double>(FlightRange + Skid.Distance);
	}
	L.Z = GetRestZ();
	ClampToWater(L);
	return L;
}

FVector APuckActor::BeginLaunch(const FVector& Direction)
{
	// The basin is read off the carrier while we still have one - a loose puck has nobody to ask.
	RefreshWaterBounds();

	// Drop both sides of the carry, exactly as ResetTo does.
	if (ASnorkelerCharacter* C = Carrier.Get())
	{
		if (C->CarriedPuck.Get() == this) { C->CarriedPuck = nullptr; }
		RemoveTickPrerequisiteActor(C);
	}
	Carrier = nullptr;
	bLandingSkid = false;

	FVector Dir = Direction;
	Dir.Z = 0.f;
	Dir = Dir.GetSafeNormal();
	if (Dir.IsNearlyZero()) { Dir = GetActorForwardVector().GetSafeNormal2D(); }
	if (Dir.IsNearlyZero()) { Dir = FVector::ForwardVector; }

	// Start flat on the floor, facing the way we are about to travel.
	FVector L = GetActorLocation();
	L.Z = GetRestZ();
	ClampToWater(L);
	MoveKinematic(L);
	SetActorRotation(PuckFlatOrientation(Dir));
	return Dir;
}

void APuckActor::Bump(const FVector& Direction, float Distance)
{
	const float Dist = (Distance > 0.f) ? Distance : BumpDistance;
	const float Decel = FMath::Max(1.f, SlideDeceleration);

	// Captured before BeginLaunch drops the carry, so the play knows whose bump this was.
	ASnorkelerCharacter* const By = Carrier.Get();

	MotionDir = BeginLaunch(Direction);
	// v0 = sqrt(2 a d) makes the constant-deceleration skid stop exactly Dist cm away.
	SlideSpeed = FMath::Sqrt(2.f * Decel * FMath::Max(0.f, Dist));
	EdgeBlend = 0.f;
	Motion = EPuckMotion::Sliding;
	PickupLock = PickupCooldown;
	ResetVisualPresentation();
	PlayStickHitSound(FMath::Clamp(SlideSpeed / 260.f, 0.45f, 0.95f));
	LastLauncher = By;
	LastLaunchWorldTime = GetWorld() ? GetWorld()->GetTimeSeconds() : -1000.0;
	OnPuckReleased.Broadcast(By, EUwhPuckRelease::Bump);

	UE_LOG(LogPuck, Log, TEXT("Bump %.0f cm from %s along %s (v0 %.0f cm/s, %.2f s)"),
		Dist, *GetActorLocation().ToCompactString(), *MotionDir.ToCompactString(), SlideSpeed, SlideSpeed / Decel);
}

void APuckActor::Flick(const FVector& Direction, float Distance, float PeakHeight, float CarrierForwardSpeed)
{
	const float Range = (Distance > 0.f) ? Distance : FlickDistance;
	const float Peak = (PeakHeight > 0.f) ? PeakHeight : FlickPeakHeight;

	// Captured before BeginLaunch drops the carry, as the bump does.
	ASnorkelerCharacter* const By = Carrier.Get();

	MotionDir = BeginLaunch(Direction);
	FlightOrigin = GetActorLocation();
	FlightRange = FMath::Max(0.f, Range);
	FlightPeak = FMath::Max(1.f, Peak);
	// A lower flick spends less time in the water, the way a smaller lift would under a real sink rate.
	const float HeightShare = FMath::Clamp(FlightPeak / FMath::Max(1.f, FlickPeakHeight), 0.05f, 1.5f);
	FlightDuration = FMath::Max(0.2f, FlickFlightSeconds * FMath::Sqrt(HeightShare));
	// Momentum from the swimmer: the requested range is the flick itself, relative to the release
	// point, and a forward-swimming flicker's speed carries the puck further on top of it.
	const float CarryBonus = FMath::Max(0.f, CarrierForwardSpeed) * FMath::Max(0.f, FlickCarrierSpeedFactor) * FlightDuration;
	FlightRange += CarryBonus;
	FlightTime = 0.f;
	bLandingSkid = false;
	Motion = EPuckMotion::Flying;
	PickupLock = PickupCooldown;
	if (FApp::CanEverRender() && ASnorkelerCharacter::IsFlickAnimEnabled())
	{
		const float PowerScale = FMath::Clamp(FlightPeak / FMath::Max(1.f, FlickPeakHeight), 0.35f, 1.f);
		VisualSpinDeg = 0.f;
		VisualSpinRateDegPerSec = 1800.f * PowerScale;
		VisualCatchupTime = 0.f;
		bVisualCatchupLatched = false;
		VisualCatchupStartOffset = bHasVisualBladeTarget ? (VisualBladeTargetWorld - FlightOrigin) : FVector::ZeroVector;
	}
	else
	{
		ResetVisualPresentation();
	}
	PlayStickHitSound(1.0f);
	LastLauncher = By;
	LastLaunchWorldTime = GetWorld() ? GetWorld()->GetTimeSeconds() : -1000.0;
	OnPuckReleased.Broadcast(By, EUwhPuckRelease::Flick);

	UE_LOG(LogPuck, Log, TEXT("Flick %.0f cm (incl. %.0f cm from %.0f cm/s swim speed) from %s along %s (peak %.0f cm, %.2f s in the water)"),
		FlightRange, CarryBonus, CarrierForwardSpeed, *FlightOrigin.ToCompactString(), *MotionDir.ToCompactString(), FlightPeak, FlightDuration);
}

void APuckActor::EnterResting()
{
	bLandingSkid = false;
	Motion = EPuckMotion::Resting;
	SlideSpeed = 0.f;
	FlightTime = 0.f;
	FlightDuration = 0.f;
	// A puck that has just come to rest cannot be scooped straight back up.
	PickupLock = FMath::Max(PickupLock, PickupCooldown);

	FVector L = GetActorLocation();
	L.Z = GetRestZ();
	MoveKinematic(L);
	EdgeBlend = 0.f;
	SetActorRotation(PuckFlatOrientation(MotionDir));
	ResetVisualPresentation();
}

void APuckActor::UpdateEdgeOrientation(float DeltaSeconds, float TargetBlend, float BlendTime)
{
	const float Rate = (BlendTime > 0.001f) ? (1.f / BlendTime) : 1000.f;
	EdgeBlend = FMath::FInterpConstantTo(EdgeBlend, FMath::Clamp(TargetBlend, 0.f, 1.f), DeltaSeconds, Rate);
	SetActorRotation(FQuat::Slerp(PuckFlatOrientation(MotionDir), PuckEdgeOrientation(MotionDir), EdgeBlend).GetNormalized());
}

bool APuckActor::TrySweptIntercept(const FVector& P0, const FVector& P1, const FUwhPuckStepSpeed& StepSpeed)
{
	const bool bBladeEnabled = IsPuckInterceptEnabled();
	const bool bBodyEnabled  = IsPuckBodyDeflectEnabled();
	if (!bBladeEnabled && !bBodyEnabled) { return false; }
	UWorld* World = GetWorld();
	if (!World) { return false; }
	const double NowCheck = World->GetTimeSeconds();
	const bool bCanBlade = bBladeEnabled && (NowCheck >= InterceptLockUntil);
	const bool bCanBody  = bBodyEnabled  && (NowCheck >= BodyDeflectLockUntil);
	if (!bCanBlade && !bCanBody) { return false; }

	// Only live play: respect PuckReturn and every dead ball.
	if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
	{
		if (GM->GetMatchPhase() != EUwhMatchPhase::Playing) { return false; }
	}

	const UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(World);
	const double Now = World->GetTimeSeconds();
	const double RestZ = static_cast<double>(GetRestZ());

	const FUwhVec3 VP0{ P0.X, P0.Y, P0.Z };
	const FUwhVec3 VP1{ P1.X, P1.Y, P1.Z };

	if (!bGoalsCached)
	{
		CachedGoals.Reset();
		for (TActorIterator<AUwhGoalActor> GIt(World); GIt; ++GIt)
		{
			if (*GIt) { CachedGoals.Add(*GIt); }
		}
		bGoalsCached = (CachedGoals.Num() > 0);
	}
	// Goal-first ordering inside one step: if the puck enters a goal trough before reaching a blade, the goal counts.
	double EarliestGoalU = 2.0;
	for (const TWeakObjectPtr<AUwhGoalActor>& GoalPtr : CachedGoals)
	{
		const AUwhGoalActor* Goal = GoalPtr.Get();
		if (!Goal || !Goal->Trigger) { continue; }
		const FBox Box = Goal->Trigger->Bounds.GetBox();
		const double U = UwhSweptSegmentBoxEntryU(
			VP0, VP1,
			FUwhVec3{ Box.Min.X, Box.Min.Y, Box.Min.Z },
			FUwhVec3{ Box.Max.X, Box.Max.Y, Box.Max.Z });
		if (U < EarliestGoalU) { EarliestGoalU = U; }
	}

	FUwhInterceptParams Params;
	Params.HorizontalRadiusCm      = static_cast<double>(FMath::Max(0.f, InterceptRadius));
	Params.MaxHeightAboveFloorCm   = static_cast<double>(FMath::Max(0.f, InterceptMaxHeight));
	Params.CleanTakeSpeedCmPerSec  = static_cast<double>(FMath::Max(0.f, InterceptCleanTakeSpeed));
	Params.FacingTakeSpeedCmPerSec = static_cast<double>(FMath::Max(0.f, InterceptFacingTakeSpeed));
	Params.MinFacingDot            = static_cast<double>(InterceptMinFacingDot);

	FUwhBodyDeflectParams BodyParams;
	BodyParams.CapsuleRadiusCm       = static_cast<double>(FMath::Max(1.f, BodyCapsuleRadius));
	BodyParams.FrontExtentCm         = static_cast<double>(FMath::Max(0.f, BodyFrontExtent));
	BodyParams.BackExtentCm          = static_cast<double>(FMath::Max(0.f, BodyBackExtent));
	BodyParams.MaxHeightAboveFloorCm = static_cast<double>(FMath::Max(0.f, BodyMaxHeight));
	BodyParams.NormalRestitution     = static_cast<double>(BodyNormalRestitution);
	BodyParams.TangentRetention      = static_cast<double>(BodyTangentRetention);
	BodyParams.MinDeflectSpeed       = static_cast<double>(BodyMinDeflectSpeed);
	BodyParams.PushOutClearanceCm    = static_cast<double>(BodyPushOutClearance);

	ASnorkelerCharacter* BestSwimmer = nullptr;
	FUwhInterceptHit BestHit;
	BestHit.TimeU = 2.0;

	ASnorkelerCharacter* BestBodySwimmer = nullptr;
	FUwhBodyDeflectHit BestBodyHit;
	BestBodyHit.TimeU = 2.0;

	const ASnorkelerCharacter* Launcher = LastLauncher.Get();
	const ASnorkelerCharacter* Victim = StealVictim.Get();

	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		ASnorkelerCharacter* Swimmer = *It;
		if (!Swimmer || Swimmer->bReferee || Swimmer->bSpectator || !Swimmer->IsActivePlayer()) { continue; }
		if (!Swimmer->IsAtPoolBottom() || Swimmer->CarriedPuck.IsValid()) { continue; }

		// Passer cannot intercept their own pass for InterceptPasserGraceSeconds.
		if (Swimmer == Launcher && (Now - LastLaunchWorldTime) < static_cast<double>(FMath::Max(PickupCooldown, InterceptPasserGraceSeconds)))
		{
			continue;
		}
		// Respect StealProtectSeconds.
		if (Swimmer == Victim && Now < StealProtectUntil)
		{
			continue;
		}
		// Respect coach-mode Static/Passive opponent mode and pass reservations.
		if (Playbook && Swimmer->bAiPawn)
		{
			if (Playbook->GetTeamMode(Swimmer->GetTeam()) != EUwhOpponentMode::Default) { continue; }
			if (Playbook->IsPassReservedAgainst(Swimmer)) { continue; }
		}

		if (bCanBlade)
		{
			const FVector B0 = Swimmer->GetPrevStickPoint();
			const FVector B1 = Swimmer->GetStickPoint();
			const FVector Fwd = Swimmer->GetStickPushDirection();
			const FUwhInterceptHit Hit = UwhSweptBladeIntercept(
				VP0, VP1,
				FUwhVec3{ B0.X, B0.Y, B0.Z },
				FUwhVec3{ B1.X, B1.Y, B1.Z },
				RestZ,
				StepSpeed,
				Fwd.X, Fwd.Y,
				Params);
			if (Hit.bHit)
			{
				const bool bEarlier = (Hit.TimeU < BestHit.TimeU - 1e-6);
				const bool bSameTimeCloser = (FMath::Abs(Hit.TimeU - BestHit.TimeU) <= 1e-6)
					&& (Hit.DistXY < BestHit.DistXY - 1e-4
						|| (FMath::Abs(Hit.DistXY - BestHit.DistXY) <= 1e-4 && BestSwimmer && Swimmer->GetName() < BestSwimmer->GetName()));
				if (!BestSwimmer || bEarlier || bSameTimeCloser)
				{
					BestSwimmer = Swimmer;
					BestHit = Hit;
				}
			}
		}

		if (bCanBody)
		{
			// Gameplay-space torso+thighs capsule from actor location & heading (matches headless & rendered).
			const FVector Loc = Swimmer->GetActorLocation();
			FVector BFwd = Swimmer->GetActorForwardVector().GetSafeNormal2D();
			if (BFwd.IsNearlyZero()) { BFwd = FVector::ForwardVector; }
			FUwhBodyCapsule2D Cap;
			Cap.Ax = Loc.X - BFwd.X * BodyParams.BackExtentCm;
			Cap.Ay = Loc.Y - BFwd.Y * BodyParams.BackExtentCm;
			Cap.Bx = Loc.X + BFwd.X * BodyParams.FrontExtentCm;
			Cap.By = Loc.Y + BFwd.Y * BodyParams.FrontExtentCm;
			Cap.Radius = BodyParams.CapsuleRadiusCm;

			const FUwhBodyDeflectHit BHit = UwhSweptBodyDeflect(VP0, VP1, Cap, RestZ, StepSpeed, BodyParams);
			if (BHit.bHit)
			{
				const bool bEarlier = (BHit.TimeU < BestBodyHit.TimeU - 1e-6);
				const bool bTieName = (FMath::Abs(BHit.TimeU - BestBodyHit.TimeU) <= 1e-6)
					&& BestBodySwimmer && Swimmer->GetName() < BestBodySwimmer->GetName();
				if (!BestBodySwimmer || bEarlier || bTieName)
				{
					BestBodySwimmer = Swimmer;
					BestBodyHit = BHit;
				}
			}
		}
	}

	const double EarliestContactU = FMath::Min(BestHit.TimeU, BestBodyHit.TimeU);
	if ((!BestSwimmer && !BestBodySwimmer) || EarliestGoalU <= EarliestContactU) { return false; }

	// If a body deflection happens strictly earlier than any blade interception, handle body deflection.
	if (BestBodySwimmer && (!BestSwimmer || BestBodyHit.TimeU < BestHit.TimeU - 1e-6))
	{
		const float HitHeightAboveFloor = static_cast<float>(FMath::Max(0.0, BestBodyHit.OutPos.Z - RestZ));
		FVector SafeLoc(BestBodyHit.OutPos.X, BestBodyHit.OutPos.Y, RestZ);
		ClampToWater(SafeLoc);
		MoveKinematic(SafeLoc);
		if (Motion != EPuckMotion::Sliding && Motion != EPuckMotion::Flying) { return true; }

		const float HitSpeed = static_cast<float>(BestBodyHit.SpeedAtHit);
		PlayStickHitSound(FMath::Clamp(HitSpeed / 260.f, 0.35f, 0.85f) * 0.55f);

		BodyDeflectLockUntil = Now + static_cast<double>(FMath::Max(0.02f, BodyDeflectCooldown));
		UE_LOG(LogPuck, Log, TEXT("[BodyDeflect] by=%s from=%s in_v=%.1f out_v=%.1f u=%.3f at=%s"),
			*BestBodySwimmer->GetName(), Launcher ? *Launcher->GetName() : TEXT("none"),
			HitSpeed, static_cast<float>(BestBodyHit.OutSpeed), BestBodyHit.TimeU, *SafeLoc.ToCompactString());

		if (BestBodyHit.bStopped)
		{
			EnterResting();
		}
		else
		{
			bLandingSkid = false;
			Motion = EPuckMotion::Sliding;
			MotionDir = FVector(BestBodyHit.OutDirX, BestBodyHit.OutDirY, 0.0).GetSafeNormal();
			SlideSpeed = static_cast<float>(BestBodyHit.OutSpeed);
			FlightTime = 0.f;
			FlightDuration = 0.f;
			EdgeBlend = 0.f;
			SetActorRotation(PuckFlatOrientation(MotionDir));
			ResetVisualPresentation();
		}
		if (FApp::CanEverRender() && PuckVisualMesh && HitHeightAboveFloor > 0.25f)
		{
			KnockdownVisualZOffset = HitHeightAboveFloor;
			KnockdownVisualAge = 0.f;
			PuckVisualMesh->SetRelativeRotation(FRotator::ZeroRotator);
			PuckVisualMesh->SetWorldLocation(GetActorLocation() + FVector(0.0, 0.0, static_cast<double>(KnockdownVisualZOffset)));
		}
		return true;
	}

	FVector HitLoc(BestHit.PuckPos.X, BestHit.PuckPos.Y, RestZ);
	ClampToWater(HitLoc);
	MoveKinematic(HitLoc);
	// If moving to the hit point already scored (e.g. edge of trough), stop here.
	if (Motion != EPuckMotion::Sliding && Motion != EPuckMotion::Flying) { return true; }

	const float HitSpeed = static_cast<float>(BestHit.SpeedAtHit);
	PlayStickHitSound(FMath::Clamp(HitSpeed / 260.f, 0.45f, 1.0f));

	const TCHAR* InterceptRole = TEXT("free");
	if (Launcher)
	{
		InterceptRole = (Launcher->GetTeam() != BestSwimmer->GetTeam()) ? TEXT("defender") : TEXT("teammate");
	}

	if (BestHit.Outcome == EUwhInterceptOutcome::CleanTake)
	{
		SlideSpeed = 0.f;
		FlightTime = 0.f;
		FlightDuration = 0.f;
		EdgeBlend = 0.f;
		bLandingSkid = false;
		PickupLock = 0.f;
		ResetVisualPresentation();
		SetCarrier(BestSwimmer);
		BestSwimmer->CarriedPuck = this;
		RefreshWaterBounds();
		UE_LOG(LogPuck, Log, TEXT("[Intercept] kind=take role=%s by=%s from=%s speed=%.1f d=%.1f u=%.3f at=%s"),
			InterceptRole, *BestSwimmer->GetName(), Launcher ? *Launcher->GetName() : TEXT("none"),
			HitSpeed, BestHit.DistXY, BestHit.TimeU, *HitLoc.ToCompactString());
	}
	else
	{
		// Fast shot knocked down: deflect away from or along the blade (never straight through the swimmer)
		// and leave loose with PickupCooldown so nobody hoovers up a hard shot.
		const FVector Fwd = BestSwimmer->GetStickPushDirection();
		double OutDirX = MotionDir.X, OutDirY = MotionDir.Y;
		UwhComputeKnockdownDir2D(
			MotionDir.X, MotionDir.Y,
			Fwd.X, Fwd.Y,
			BestHit.PuckPos.X - BestHit.BladePos.X, BestHit.PuckPos.Y - BestHit.BladePos.Y,
			OutDirX, OutDirY);
		MotionDir = FVector(OutDirX, OutDirY, 0.0).GetSafeNormal();
		const float HitHeightAboveFloor = static_cast<float>(FMath::Max(0.0, BestHit.PuckPos.Z - RestZ));

		bLandingSkid = false;
		Motion = EPuckMotion::Sliding;
		SlideSpeed = FMath::Max(0.f, InterceptKnockdownSpeed);
		FlightTime = 0.f;
		FlightDuration = 0.f;
		EdgeBlend = 0.f;
		PickupLock = PickupCooldown;
		InterceptLockUntil = Now + static_cast<double>(PickupCooldown);
		SetActorRotation(PuckFlatOrientation(MotionDir));
		ResetVisualPresentation();
		if (FApp::CanEverRender() && PuckVisualMesh && HitHeightAboveFloor > 0.25f)
		{
			KnockdownVisualZOffset = HitHeightAboveFloor;
			KnockdownVisualAge = 0.f;
			PuckVisualMesh->SetRelativeRotation(FRotator::ZeroRotator);
			PuckVisualMesh->SetWorldLocation(GetActorLocation() + FVector(0.0, 0.0, static_cast<double>(KnockdownVisualZOffset)));
		}
		UE_LOG(LogPuck, Log, TEXT("[Intercept] kind=knockdown role=%s by=%s from=%s speed=%.1f d=%.1f u=%.3f at=%s dir=(%.2f,%.2f)"),
			InterceptRole, *BestSwimmer->GetName(), Launcher ? *Launcher->GetName() : TEXT("none"),
			HitSpeed, BestHit.DistXY, BestHit.TimeU, *HitLoc.ToCompactString(), MotionDir.X, MotionDir.Y);
	}
	return true;
}

void APuckActor::TickSlide(float DeltaSeconds)
{
	if (IsPuckWallReboundEnabled() && bHasWaterBox)
	{
		const FBox Basin = WaterBox.ExpandBy(FVector(-WallInset, -WallInset, 0.f));
		const FUwhArenaBox2D Arena{ Basin.Min.X, Basin.Max.X, Basin.Min.Y, Basin.Max.Y };
		FUwhWallReboundParams WParams;
		WParams.NormalRestitution = static_cast<double>(WallNormalRestitution);
		WParams.TangentRetention  = static_cast<double>(WallTangentRetention);
		WParams.MinReboundSpeed   = static_cast<double>(WallMinReboundSpeed);

		float RemDt = DeltaSeconds;
		for (int32 Bounce = 0; Bounce < 6 && RemDt > 1e-6f && SlideSpeed > 0.f; ++Bounce)
		{
			const float Decel = FMath::Max(1.f, bLandingSkid ? SkidDecel : SlideDeceleration);
			const float TimeToStop = SlideSpeed / Decel;
			const float Step = FMath::Min(RemDt, TimeToStop);
			const float Travel = FMath::Max(0.f, SlideSpeed * Step - 0.5f * Decel * Step * Step);

			const FVector P0 = GetActorLocation();
			FVector Cand = P0 + MotionDir * Travel;
			Cand.Z = GetRestZ();

			const FUwhWallHit2D WallHit = UwhFindFirstWallHit2D(P0.X, P0.Y, Cand.X, Cand.Y, Arena);
			if (!WallHit.bHit)
			{
				if (bLandingSkid)
				{
					SkidTravelled += Travel;
					SkidTime += Step;
					const float Progress = (SkidTotal > KINDA_SMALL_NUMBER) ? FMath::Clamp(SkidTravelled / SkidTotal, 0.f, 1.f) : 1.f;
					const float BounceShare = 0.45f;
					if (Progress < BounceShare)
					{
						Cand.Z += static_cast<double>(FMath::Max(0.f, LandingBounceHeight) * FMath::Sin(UE_PI * Progress / BounceShare));
					}
					const float TipShare = FMath::Clamp(LandingTipOverFraction, 0.05f, 1.f);
					EdgeBlend = FMath::Clamp((1.f - Progress) / TipShare, 0.f, 1.f);
					const float Wobble = LandingWobbleDegrees * (1.f - Progress)
						* FMath::Sin(2.f * UE_PI * FMath::Max(0.f, LandingWobbleHz) * SkidTime);
					const FVector Fwd = MotionDir.GetSafeNormal2D();
					const float TiltDeg = 90.f * EdgeBlend + Wobble * EdgeBlend;
					SetActorRotation((FQuat(Fwd.IsNearlyZero() ? FVector::ForwardVector : Fwd, FMath::DegreesToRadians(TiltDeg))
						* PuckFlatOrientation(MotionDir)).GetNormalized());
				}

				FUwhPuckStepSpeed StepSpeed;
				StepSpeed.Kind = EUwhPuckStepKind::Sliding;
				StepSpeed.Speed0 = static_cast<double>(SlideSpeed);
				StepSpeed.Decel = static_cast<double>(Decel);
				StepSpeed.Travel = static_cast<double>(Travel);
				if (TrySweptIntercept(P0, Cand, StepSpeed)) { return; }
				MoveKinematic(Cand);
				if (Motion != EPuckMotion::Sliding) { return; }

				SlideSpeed = FMath::Max(0.f, SlideSpeed - Decel * Step);
				if (SlideSpeed < 1.f) { SlideSpeed = 0.f; }
				if (!bLandingSkid) { UpdateEdgeOrientation(Step, 0.f, FlickSettleTime); }
				RemDt = 0.f;
				break;
			}

			// Split step cleanly at the exact wall hit time.
			const double HitDist = WallHit.TimeU * static_cast<double>(Travel);
			const double VHit = std::sqrt(std::max(0.0, static_cast<double>(SlideSpeed) * static_cast<double>(SlideSpeed) - 2.0 * static_cast<double>(Decel) * HitDist));
			const float HitDt = static_cast<float>(std::clamp((static_cast<double>(SlideSpeed) - VHit) / static_cast<double>(Decel), 0.0, static_cast<double>(Step)));
			const FVector HitPt(WallHit.HitX, WallHit.HitY, static_cast<double>(GetRestZ()));

			FUwhPuckStepSpeed SubStepSpeed;
			SubStepSpeed.Kind = EUwhPuckStepKind::Sliding;
			SubStepSpeed.Speed0 = static_cast<double>(SlideSpeed);
			SubStepSpeed.Decel = static_cast<double>(Decel);
			SubStepSpeed.Travel = HitDist;
			if (TrySweptIntercept(P0, HitPt, SubStepSpeed)) { return; }
			MoveKinematic(HitPt);
			// If moving to the end wall entered a goal trough, the goal already fired and won!
			if (Motion != EPuckMotion::Sliding) { return; }

			double Rvx = 0.0, Rvy = 0.0;
			UwhReflectWallVelocity2D(MotionDir.X * VHit, MotionDir.Y * VHit, WallHit, WParams, Rvx, Rvy);
			const double NewV = std::hypot(Rvx, Rvy);
			PlayStickHitSound(FMath::Clamp(static_cast<float>(VHit) / 260.f, 0.35f, 0.85f) * 0.55f);

			if (NewV < WParams.MinReboundSpeed)
			{
				UE_LOG(LogPuck, Log, TEXT("Puck stopped against the wall at %s"), *HitPt.ToCompactString());
				EnterResting();
				return;
			}

			bLandingSkid = false;
			MotionDir = FVector(Rvx / NewV, Rvy / NewV, 0.0).GetSafeNormal();
			SlideSpeed = static_cast<float>(NewV);
			UpdateEdgeOrientation(HitDt, 0.f, FlickSettleTime);
			const FVector Nudged(
				FMath::Clamp(HitPt.X + WallHit.NormalX * WParams.PushInEpsilon, Arena.MinX, Arena.MaxX),
				FMath::Clamp(HitPt.Y + WallHit.NormalY * WParams.PushInEpsilon, Arena.MinY, Arena.MaxY),
				static_cast<double>(GetRestZ()));
			MoveKinematic(Nudged);
			if (Motion != EPuckMotion::Sliding) { return; }

			UE_LOG(LogPuck, Log, TEXT("[WallRebound] kind=slide in_v=%.1f out_v=%.1f corner=%d at=%s"),
				static_cast<float>(VHit), SlideSpeed, (WallHit.bHitX && WallHit.bHitY) ? 1 : 0, *HitPt.ToCompactString());
			RemDt = FMath::Max(0.f, RemDt - HitDt);
		}

		if (SlideSpeed <= 0.f)
		{
			EnterResting();
		}
		return;
	}

	const float Decel = FMath::Max(1.f, bLandingSkid ? SkidDecel : SlideDeceleration);
	const float TimeToStop = SlideSpeed / Decel;
	const float Step = FMath::Min(DeltaSeconds, TimeToStop);
	// Exact constant-deceleration integration, so the total skid is v0^2 / 2a to the centimetre.
	const float Travel = FMath::Max(0.f, SlideSpeed * Step - 0.5f * Decel * Step * Step);

	const FVector P0 = GetActorLocation();
	FVector L = P0 + MotionDir * Travel;
	L.Z = GetRestZ();

	if (bLandingSkid)
	{
		// After a flick: still on its edge, one small bounce over the first stretch of the skid, a
		// side-to-side wobble that dies away, and over the last LandingTipOverFraction it tips flat.
		// All of it is a function of how far the skid has gone, so it plays the same at any frame rate.
		SkidTravelled += Travel;
		SkidTime += DeltaSeconds;
		const float Progress = (SkidTotal > KINDA_SMALL_NUMBER) ? FMath::Clamp(SkidTravelled / SkidTotal, 0.f, 1.f) : 1.f;

		const float BounceShare = 0.45f;
		if (Progress < BounceShare)
		{
			L.Z += static_cast<double>(FMath::Max(0.f, LandingBounceHeight) * FMath::Sin(UE_PI * Progress / BounceShare));
		}

		const float TipShare = FMath::Clamp(LandingTipOverFraction, 0.05f, 1.f);
		EdgeBlend = FMath::Clamp((1.f - Progress) / TipShare, 0.f, 1.f);
		const float Wobble = LandingWobbleDegrees * (1.f - Progress)
			* FMath::Sin(2.f * UE_PI * FMath::Max(0.f, LandingWobbleHz) * SkidTime);
		const FVector Fwd = MotionDir.GetSafeNormal2D();
		const float TiltDeg = 90.f * EdgeBlend + Wobble * EdgeBlend;
		SetActorRotation((FQuat(Fwd.IsNearlyZero() ? FVector::ForwardVector : Fwd, FMath::DegreesToRadians(TiltDeg))
			* PuckFlatOrientation(MotionDir)).GetNormalized());
	}

	const bool bWall = ClampToWater(L);
	FUwhPuckStepSpeed StepSpeed;
	StepSpeed.Kind = EUwhPuckStepKind::Sliding;
	StepSpeed.Speed0 = static_cast<double>(SlideSpeed);
	StepSpeed.Decel = static_cast<double>(Decel);
	StepSpeed.Travel = static_cast<double>(Travel);
	if (TrySweptIntercept(P0, L, StepSpeed)) { return; }
	MoveKinematic(L);
	// The move can score a goal, and in free swim a goal re-spots the puck (ResetTo) from inside the
	// overlap callback. It is then Resting on the centre spot and this skid is over.
	if (Motion != EPuckMotion::Sliding) { return; }

	// A float epsilon left in SlideSpeed kept the puck Sliding - and therefore un-carriable - on the
	// spot for the rest of the run (seen twice in 1510 coach runs). Under 1 cm/s it has stopped.
	SlideSpeed = FMath::Max(0.f, SlideSpeed - Decel * Step);
	if (SlideSpeed < 1.f) { SlideSpeed = 0.f; }

	if (!bLandingSkid)
	{
		// A bump skids flat; keep settling flat in case anything left it tilted.
		UpdateEdgeOrientation(DeltaSeconds, 0.f, FlickSettleTime);
	}

	if (bWall)
	{
		UE_LOG(LogPuck, Log, TEXT("Puck stopped against the wall at %s"), *L.ToCompactString());
		EnterResting();
		return;
	}
	if (SlideSpeed <= 0.f)
	{
		EnterResting();
	}
}

void APuckActor::TickFlight(float DeltaSeconds)
{
	const float U0 = (FlightDuration > 0.f) ? FMath::Min(FlightTime / FlightDuration, 1.f) : 1.f;
	FlightTime += DeltaSeconds;
	const float U = (FlightDuration > 0.f) ? FMath::Min(FlightTime / FlightDuration, 1.f) : 1.f;

	const FVector P0 = GetActorLocation();
	const float Along0 = SnorkelerPuckFlickAlong(U0, FlickWaterDrag);
	const float Along1 = SnorkelerPuckFlickAlong(U, FlickWaterDrag);
	// Evaluated from the launch point every frame (not integrated), so range and apex are exact.
	FVector L = FlightOrigin + MotionDir * static_cast<double>(FlightRange * Along1);
	L.Z = static_cast<double>(GetRestZ() + FlightPeak * SnorkelerPuckFlickHeight(U, FlickApexFraction, FlickSinkExponent));

	if (IsPuckWallReboundEnabled() && bHasWaterBox)
	{
		const FBox Basin = WaterBox.ExpandBy(FVector(-WallInset, -WallInset, 0.f));
		const FUwhArenaBox2D Arena{ Basin.Min.X, Basin.Max.X, Basin.Min.Y, Basin.Max.Y };
		const FUwhWallHit2D WallHit = UwhFindFirstWallHit2D(P0.X, P0.Y, L.X, L.Y, Arena);
		if (WallHit.bHit)
		{
			const FVector HitPt(
				WallHit.HitX,
				WallHit.HitY,
				FMath::Lerp(P0.Z, L.Z, WallHit.TimeU));
			FUwhPuckStepSpeed SubStepSpeed;
			SubStepSpeed.Kind = EUwhPuckStepKind::Flying;
			SubStepSpeed.FlightRange = static_cast<double>(FlightRange);
			SubStepSpeed.FlightDuration = static_cast<double>(FlightDuration);
			SubStepSpeed.WaterDrag = static_cast<double>(FlickWaterDrag);
			SubStepSpeed.Along0 = static_cast<double>(Along0);
			SubStepSpeed.Along1 = FMath::Lerp(static_cast<double>(Along0), static_cast<double>(Along1), WallHit.TimeU);
			if (TrySweptIntercept(P0, HitPt, SubStepSpeed)) { return; }

			// Check goal overlap at the wall contact before reflecting (a flick into a goal trough scores).
			MoveKinematic(HitPt);
			if (Motion != EPuckMotion::Flying) { return; }

			FUwhWallReboundParams WParams;
			WParams.NormalRestitution = static_cast<double>(WallNormalRestitution);
			WParams.TangentRetention  = static_cast<double>(WallTangentRetention);
			WParams.MinReboundSpeed   = static_cast<double>(WallMinReboundSpeed);

			const double VHit = UwhPuckSpeedAtU(SubStepSpeed, 1.0);
			double Rvx = 0.0, Rvy = 0.0;
			UwhReflectWallVelocity2D(MotionDir.X * VHit, MotionDir.Y * VHit, WallHit, WParams, Rvx, Rvy);
			const double NewV = std::hypot(Rvx, Rvy);
			PlayStickHitSound(FMath::Clamp(static_cast<float>(VHit) / 260.f, 0.35f, 0.85f) * 0.55f);

			const float HitHeightAboveFloor = static_cast<float>(FMath::Max(0.0, HitPt.Z - static_cast<double>(GetRestZ())));
			const FVector FloorPt(
				FMath::Clamp(HitPt.X + WallHit.NormalX * WParams.PushInEpsilon, Arena.MinX, Arena.MaxX),
				FMath::Clamp(HitPt.Y + WallHit.NormalY * WParams.PushInEpsilon, Arena.MinY, Arena.MaxY),
				static_cast<double>(GetRestZ()));
			MoveKinematic(FloorPt);
			if (Motion != EPuckMotion::Flying) { return; }

			if (NewV < WParams.MinReboundSpeed)
			{
				UE_LOG(LogPuck, Log, TEXT("Flick hit the wall at %s"), *FloorPt.ToCompactString());
				EnterResting();
			}
			else
			{
				bLandingSkid = false;
				Motion = EPuckMotion::Sliding;
				MotionDir = FVector(Rvx / NewV, Rvy / NewV, 0.0).GetSafeNormal();
				SlideSpeed = static_cast<float>(std::min(NewV, static_cast<double>(FlickWallMaxBounceSpeed)));
				FlightTime = 0.f;
				FlightDuration = 0.f;
				EdgeBlend = 0.f;
				SetActorRotation(PuckFlatOrientation(MotionDir));
				ResetVisualPresentation();
				UE_LOG(LogPuck, Log, TEXT("[WallRebound] kind=flick in_v=%.1f out_v=%.1f z=%.1f at=%s"),
					static_cast<float>(VHit), SlideSpeed, HitHeightAboveFloor, *FloorPt.ToCompactString());
			}
			if (FApp::CanEverRender() && PuckVisualMesh && HitHeightAboveFloor > 0.25f)
			{
				KnockdownVisualZOffset = HitHeightAboveFloor;
				KnockdownVisualAge = 0.f;
				PuckVisualMesh->SetRelativeRotation(FRotator::ZeroRotator);
			PuckVisualMesh->SetWorldLocation(GetActorLocation() + FVector(0.0, 0.0, static_cast<double>(KnockdownVisualZOffset)));
			}
			return;
		}
	}
	else if (ClampToWater(L))
	{
		// Into the basin wall mid-air: drop straight down where it hit and stop.
		L.Z = GetRestZ();
		MoveKinematic(L);
		UE_LOG(LogPuck, Log, TEXT("Flick hit the wall at %s"), *L.ToCompactString());
		EnterResting();
		return;
	}
	FUwhPuckStepSpeed StepSpeed;
	StepSpeed.Kind = EUwhPuckStepKind::Flying;
	StepSpeed.FlightRange = static_cast<double>(FlightRange);
	StepSpeed.FlightDuration = static_cast<double>(FlightDuration);
	StepSpeed.WaterDrag = static_cast<double>(FlickWaterDrag);
	StepSpeed.Along0 = static_cast<double>(Along0);
	StepSpeed.Along1 = static_cast<double>(Along1);
	if (TrySweptIntercept(P0, L, StepSpeed)) { return; }
	MoveKinematic(L);
	// As in TickSlide: a goal scored by this move may have re-spotted the puck (free swim). Without
	// this the rest of the frame tilted it onto its edge on the centre spot, or - on the flight's last
	// frame - started a landing skid from there.
	if (Motion != EPuckMotion::Flying) { return; }

	// Turn 90 deg up onto the edge, edge-first, over the first FlickRiseTime after release, and slice
	// through the water like that for the rest of the flight.
	UpdateEdgeOrientation(DeltaSeconds, 1.f, FlickRiseTime);

	if (U >= 1.f)
	{
		UE_LOG(LogPuck, Log, TEXT("Flick landed at %s, %.0f cm from the launch point"),
			*L.ToCompactString(), static_cast<float>(FVector::Dist2D(FlightOrigin, L)));

		// Carry on at the touchdown speed (the drag curve's own end speed), so the landing neither
		// lurches forward nor stops dead, and stop within LandingSlideDistance and LandingSlideSeconds,
		// however slowly it touched down. A soft landing used to creep for 1.5 s before the puck could
		// be picked up, which on top of the 1.1 s flight and the pick-up lock made a 3 m pass a
		// three-second affair and handed every contested pass to whoever was chasing it. A slow
		// touchdown skids LESS far: the speed used to be raised to sqrt(2 a d) to make the full
		// distance, which kicked the puck forward at touchdown (~43 -> ~72 cm/s on a default flick)
		// and broke the time limit (~0.84 s, not 0.5).
		const FUwhPuckSkid Skid = SnorkelerPuckLandingSkid(FlightRange, FlightDuration, FlickWaterDrag,
			LandingSlideDistance, LandingSlideSeconds);
		if (Skid.Distance > 0.f)
		{
			SkidDecel = Skid.Decel;
			SlideSpeed = Skid.Speed;
			SkidTotal = Skid.Distance;
			SkidTravelled = 0.f;
			SkidTime = 0.f;
			bLandingSkid = true;
			EdgeBlend = 1.f;
			Motion = EPuckMotion::Sliding;
		}
		else
		{
			EnterResting();
		}
	}
}

// ---------------------------------------------------------------------------
void APuckActor::SetReplayPlayback(bool bOn)
{
	bReplayPlayback = bOn;
	if (PuckMesh)
	{
		PuckMesh->SetGenerateOverlapEvents(!bOn);
	}
	if (bOn)
	{
		Carrier = nullptr;
		ResetVisualPresentation();
		if (SlideAudio && SlideAudio->IsPlaying()) { SlideAudio->Stop(); }
	}
}

void APuckActor::ApplyReplayState(const FVector& NewLocation, bool bHasRotation, const FRotator& NewRotation,
	EPuckMotion NewMotion, ASnorkelerCharacter* NewCarrier)
{
	if (!bReplayPlayback) { return; }
	Motion = NewMotion;
	Carrier = NewCarrier;
	SetActorLocationAndRotation(NewLocation, bHasRotation ? NewRotation : FRotator::ZeroRotator,
		false, nullptr, ETeleportType::TeleportPhysics);
	if (PuckVisualMesh)
	{
		PuckVisualMesh->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
	}
}

void APuckActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (bReplayPlayback) { return; }

	if (PickupLock > 0.f)
	{
		PickupLock = FMath::Max(0.f, PickupLock - DeltaSeconds);
	}

	if (Motion == EPuckMotion::Sliding)
	{
		TickSlide(DeltaSeconds);
		UpdateSlideAudio(DeltaSeconds);
		UpdateVisualPresentation(DeltaSeconds);
		return;
	}
	UpdateSlideAudio(DeltaSeconds);
	if (Motion == EPuckMotion::Flying)
	{
		TickFlight(DeltaSeconds);
		UpdateVisualPresentation(DeltaSeconds);
		return;
	}

	ASnorkelerCharacter* C = Carrier.Get();
	if (!C)
	{
		// Released: the puck stays exactly where it was left.
		if (Motion == EPuckMotion::Carried) { Motion = EPuckMotion::Resting; }
		if (EdgeBlend > 0.f) { UpdateEdgeOrientation(DeltaSeconds, 0.f, FlickSettleTime); }
		UpdateVisualPresentation(DeltaSeconds);
		return;
	}

	Motion = EPuckMotion::Carried;
	FVector Target = C->GetStickPoint();
	Target.Z = GetRestZ();

	// Keep it inside the basin (and keep the box cached for when it is bumped loose).
	RefreshWaterBounds();
	ClampToWater(Target);

	// Locked to the stick. The old VInterpTo chase (FollowInterpSpeed 8, plus a velocity lead to
	// cancel its trail) read as an elastic tether in play. A carried puck now sits exactly on the
	// stick point every frame; the only easing is CarrySettleSeconds at the moment it is picked up or
	// stolen, finishing exactly on the stick so it neither teleports there nor lags behind. The puck
	// ticks after its carrier (SetCarrier adds the tick prerequisite), so this is this frame's stick.
	const FVector Current = GetActorLocation();
	FVector NewLoc = Target;
	const float PrevCarryTime = CarryTime;
	CarryTime += DeltaSeconds;
	if (CarrySettleSeconds > KINDA_SMALL_NUMBER && PrevCarryTime < CarrySettleSeconds)
	{
		const float Remaining = FMath::Max(KINDA_SMALL_NUMBER, CarrySettleSeconds - PrevCarryTime);
		NewLoc = FMath::Lerp(Current, Target, FMath::Clamp(DeltaSeconds / Remaining, 0.f, 1.f));
	}
	MoveKinematic(NewLoc);

	// Cosmetic: face the direction of travel.
	FVector Travel = NewLoc - Current;
	Travel.Z = 0.f;
	if (Travel.SizeSquared() > 0.01f)
	{
		FRotator R = GetActorRotation();
		R.Yaw = Travel.Rotation().Yaw;
		SetActorRotation(R);
		MotionDir = Travel.GetSafeNormal();
	}
	UpdateVisualPresentation(DeltaSeconds);
}

void APuckActor::ResetVisualPresentation()
{
	VisualSpinDeg = 0.f;
	VisualSpinRateDegPerSec = 0.f;
	VisualCatchupTime = 100.f;
	VisualDriveDuration = 0.065f;
	KnockdownVisualZOffset = 0.f;
	KnockdownVisualAge = 100.f;
	bHasVisualBladeTarget = false;
	bVisualBladeTargetFromDrive = false;
	bVisualCatchupLatched = false;
	VisualCatchupStartOffset = FVector::ZeroVector;
	if (PuckVisualMesh && FApp::CanEverRender())
	{
		PuckVisualMesh->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
	}
}

void APuckActor::SetVisualBladeFollowPosition(const FVector& DrawnWorldPos, bool bFromDrive, float InDriveDur)
{
	if (!FApp::CanEverRender() || !PuckVisualMesh || !ASnorkelerCharacter::IsFlickAnimEnabled())
	{
		return;
	}
	VisualBladeTargetWorld = DrawnWorldPos;
	VisualBladeTargetWorld.Z = FMath::Max(VisualBladeTargetWorld.Z, static_cast<double>(GetRestZ()));
	bHasVisualBladeTarget = true;
	bVisualBladeTargetFromDrive = bFromDrive;
	if (bFromDrive && InDriveDur > 0.f)
	{
		VisualDriveDuration = InDriveDur;
	}
	UpdateVisualPresentation(0.f);
}

void APuckActor::ClearVisualBladeFollow()
{
	bHasVisualBladeTarget = false;
	bVisualBladeTargetFromDrive = false;
	if (Motion == EPuckMotion::Carried && PuckVisualMesh && FApp::CanEverRender())
	{
		PuckVisualMesh->SetRelativeLocation(FVector::ZeroVector);
	}
}

FVector APuckActor::GetDrawnPuckWorldLocation() const
{
	return (PuckVisualMesh && FApp::CanEverRender()) ? PuckVisualMesh->GetComponentLocation() : GetActorLocation();
}

float APuckActor::GetVisualOffsetCm() const
{
	return static_cast<float>(FVector::Distance(GetDrawnPuckWorldLocation(), GetActorLocation()));
}

void APuckActor::UpdateVisualPresentation(float DeltaSeconds)
{
	if (!FApp::CanEverRender() || !PuckVisualMesh) { return; }

	// Presentation-only ease-down after knocking down a flying puck so it does not pop to the floor in one frame.
	if (KnockdownVisualZOffset > 0.f && (Motion == EPuckMotion::Sliding || Motion == EPuckMotion::Resting))
	{
		const float KnockdownEaseDur = FMath::Clamp(0.10f + 0.0025f * KnockdownVisualZOffset, 0.10f, 0.24f);
		if (DeltaSeconds > 0.f) { KnockdownVisualAge += DeltaSeconds; }
		if (KnockdownVisualAge < KnockdownEaseDur)
		{
			const float U = FMath::SmoothStep(0.f, 1.f, KnockdownVisualAge / KnockdownEaseDur);
			const double ZOff = static_cast<double>(KnockdownVisualZOffset * (1.f - U));
			PuckVisualMesh->SetRelativeRotation(FRotator::ZeroRotator);
			PuckVisualMesh->SetWorldLocation(GetActorLocation() + FVector(0.0, 0.0, ZOff));
			return;
		}
		KnockdownVisualZOffset = 0.f;
		KnockdownVisualAge = 100.f;
	}

	if (!ASnorkelerCharacter::IsFlickAnimEnabled())
	{
		ResetVisualPresentation();
		return;
	}

	if (Motion == EPuckMotion::Carried)
	{
		VisualSpinDeg = 0.f;
		VisualSpinRateDegPerSec = 0.f;
		PuckVisualMesh->SetRelativeRotation(FRotator::ZeroRotator);
		if (bHasVisualBladeTarget && !bVisualBladeTargetFromDrive)
		{
			FVector W = VisualBladeTargetWorld;
			W.Z = static_cast<double>(GetRestZ());
			PuckVisualMesh->SetWorldLocation(W);
		}
		else
		{
			PuckVisualMesh->SetRelativeLocation(FVector::ZeroVector);
		}
		return;
	}

	if (Motion == EPuckMotion::Flying)
	{
		if (DeltaSeconds > 0.f)
		{
			VisualSpinDeg = FMath::Fmod(VisualSpinDeg + VisualSpinRateDegPerSec * DeltaSeconds, 360.f);
			VisualSpinRateDegPerSec *= FMath::Exp(-2.2f * DeltaSeconds);
			VisualCatchupTime += DeltaSeconds;
		}
		PuckVisualMesh->SetRelativeRotation(FQuat(FVector::UpVector, FMath::DegreesToRadians(VisualSpinDeg)));

		const float DriveDur = FMath::Clamp(VisualDriveDuration, 0.01f, 0.11f);
		constexpr float TotalCatchup = 0.120f;
		const FVector RealLoc = GetActorLocation();
		if (VisualCatchupTime < DriveDur && bHasVisualBladeTarget && bVisualBladeTargetFromDrive)
		{
			const float U = FMath::SmoothStep(0.f, 1.f, VisualCatchupTime / DriveDur);
			FVector W = FMath::Lerp(VisualBladeTargetWorld, RealLoc, 0.20f * U);
			W.Z = FMath::Max(W.Z, static_cast<double>(GetRestZ()));
			PuckVisualMesh->SetWorldLocation(W);
			VisualCatchupStartOffset = W - RealLoc;
			bVisualCatchupLatched = true;
		}
		else if (VisualCatchupTime < TotalCatchup)
		{
			if (!bVisualCatchupLatched)
			{
				VisualCatchupStartOffset = bHasVisualBladeTarget ? (VisualBladeTargetWorld - RealLoc) : VisualCatchupStartOffset;
				bVisualCatchupLatched = true;
			}
			const float T0 = bVisualBladeTargetFromDrive ? DriveDur : 0.f;
			const float U = FMath::SmoothStep(0.f, 1.f, (VisualCatchupTime - T0) / FMath::Max(0.01f, TotalCatchup - T0));
			FVector W = RealLoc + VisualCatchupStartOffset * static_cast<double>(1.f - U);
			W.Z = FMath::Max(W.Z, static_cast<double>(GetRestZ()));
			PuckVisualMesh->SetWorldLocation(W);
		}
		else
		{
			bHasVisualBladeTarget = false;
			bVisualBladeTargetFromDrive = false;
			PuckVisualMesh->SetRelativeLocation(FVector::ZeroVector);
		}
		return;
	}

	if (Motion == EPuckMotion::Sliding && bLandingSkid)
	{
		if (DeltaSeconds > 0.f)
		{
			VisualSpinDeg = FMath::Fmod(VisualSpinDeg + VisualSpinRateDegPerSec * DeltaSeconds, 360.f);
			VisualSpinRateDegPerSec *= FMath::Exp(-5.0f * DeltaSeconds);
		}
		PuckVisualMesh->SetRelativeLocation(FVector::ZeroVector);
		PuckVisualMesh->SetRelativeRotation(FQuat(FVector::UpVector, FMath::DegreesToRadians(VisualSpinDeg)));
		return;
	}

	PuckVisualMesh->SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);
}
