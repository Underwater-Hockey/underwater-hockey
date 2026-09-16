#include "PuckActor.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerGameMode.h"
#include "UwhPlaybookSubsystem.h"

#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "Math/RotationMatrix.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogPuck, Log, All);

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
	FQuat PuckEdgeOrientation(const FVector& Dir)
	{
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Dir).GetSafeNormal();
		if (Right.IsNearlyZero())
		{
			return PuckFlatOrientation(Dir);
		}
		return FQuat(Right, FMath::DegreesToRadians(90.f)) * PuckFlatOrientation(Dir);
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
}

float APuckActor::GetRestZ() const
{
	const float HalfThickness = 50.f * (PuckMesh ? PuckMesh->GetRelativeScale3D().Z : PuckThicknessScale);
	return FloorZ + HalfThickness;
}

void APuckActor::BeginPlay()
{
	Super::BeginPlay();
	ApplyPuckMaterial();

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
	if (M) { PuckMesh->SetMaterial(0, M); }
}

void APuckActor::SetCarrier(ASnorkelerCharacter* NewCarrier)
{
	// Who had it BEFORE, so a pick-up off the tile can be told from a hand-over: TransferTo comes
	// through here too, and raises OnPuckTransferred of its own.
	ASnorkelerCharacter* const Previous = Carrier.Get();
	Carrier = NewCarrier;
	if (NewCarrier)
	{
		Motion = EPuckMotion::Carried;
		SlideSpeed = 0.f;
		FlightTime = 0.f;
		FlightDuration = 0.f;
		EdgeBlend = 0.f;

		if (!Previous)
		{
			OnPuckPickedUp.Broadcast(NewCarrier);
		}
	}
}

void APuckActor::ClearCarrier()
{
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
			// A pass to a named receiver is theirs to take: the passer may not scoop it back while
			// it is still on its way.
			if (Playbook->IsPendingPasser(Who)) { return false; }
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

bool APuckActor::TransferTo(ASnorkelerCharacter* NewCarrier)
{
	if (!NewCarrier || NewCarrier == Carrier.Get()) { return false; }

	// The player it was just taken from cannot snatch it straight back: the same StealProtectSeconds
	// lock that IsCarriableBy applies to a pick-up applies to a counter-steal, so possession really
	// does change hands for a moment and the victim has to re-engage.
	const UWorld* World = GetWorld();
	if (NewCarrier == StealVictim.Get() && World && World->GetTimeSeconds() < StealProtectUntil)
	{
		return false;
	}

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

	FVector L = NewLocation;
	L.Z = GetRestZ();
	SetActorLocation(L, false, nullptr, ETeleportType::TeleportPhysics);
	SetActorRotation(FRotator::ZeroRotator);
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

FVector APuckActor::BeginLaunch(const FVector& Direction)
{
	// The basin is read off the carrier while we still have one - a loose puck has nobody to ask.
	RefreshWaterBounds();

	// Drop both sides of the carry, exactly as ResetTo does.
	if (ASnorkelerCharacter* C = Carrier.Get())
	{
		if (C->CarriedPuck.Get() == this) { C->CarriedPuck = nullptr; }
	}
	Carrier = nullptr;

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
	OnPuckReleased.Broadcast(By, EUwhPuckRelease::Bump);

	UE_LOG(LogPuck, Log, TEXT("Bump %.0f cm from %s along %s (v0 %.0f cm/s, %.2f s)"),
		Dist, *GetActorLocation().ToCompactString(), *MotionDir.ToCompactString(), SlideSpeed, SlideSpeed / Decel);
}

void APuckActor::Flick(const FVector& Direction, float Distance, float PeakHeight)
{
	const float Range = (Distance > 0.f) ? Distance : FlickDistance;
	const float Peak = (PeakHeight > 0.f) ? PeakHeight : FlickPeakHeight;
	const float Grav = FMath::Max(1.f, PuckGravity);

	// Captured before BeginLaunch drops the carry, as the bump does.
	ASnorkelerCharacter* const By = Carrier.Get();

	MotionDir = BeginLaunch(Direction);
	FlightOrigin = GetActorLocation();
	// Apex Peak -> vz = sqrt(2 g h); flight time t = 2 vz / g; horizontal speed = Range / t.
	FlightSpeedZ = FMath::Sqrt(2.f * Grav * FMath::Max(1.f, Peak));
	FlightDuration = 2.f * FlightSpeedZ / Grav;
	FlightSpeedXY = (FlightDuration > 0.f) ? (Range / FlightDuration) : 0.f;
	FlightTime = 0.f;
	Motion = EPuckMotion::Flying;
	PickupLock = PickupCooldown;
	OnPuckReleased.Broadcast(By, EUwhPuckRelease::Flick);

	UE_LOG(LogPuck, Log, TEXT("Flick %.0f cm from %s along %s (peak %.0f cm, %.2f s, vxy %.0f cm/s, vz %.0f cm/s)"),
		Range, *FlightOrigin.ToCompactString(), *MotionDir.ToCompactString(), Peak, FlightDuration, FlightSpeedXY, FlightSpeedZ);
}

void APuckActor::EnterResting()
{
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
}

void APuckActor::UpdateEdgeOrientation(float DeltaSeconds, float TargetBlend, float BlendTime)
{
	const float Rate = (BlendTime > 0.001f) ? (1.f / BlendTime) : 1000.f;
	EdgeBlend = FMath::FInterpConstantTo(EdgeBlend, FMath::Clamp(TargetBlend, 0.f, 1.f), DeltaSeconds, Rate);
	SetActorRotation(FQuat::Slerp(PuckFlatOrientation(MotionDir), PuckEdgeOrientation(MotionDir), EdgeBlend).GetNormalized());
}

void APuckActor::TickSlide(float DeltaSeconds)
{
	const float Decel = FMath::Max(1.f, SlideDeceleration);
	const float TimeToStop = SlideSpeed / Decel;
	const float Step = FMath::Min(DeltaSeconds, TimeToStop);
	// Exact constant-deceleration integration, so the total skid is v0^2 / 2a to the centimetre.
	const float Travel = FMath::Max(0.f, SlideSpeed * Step - 0.5f * Decel * Step * Step);

	FVector L = GetActorLocation() + MotionDir * Travel;
	L.Z = GetRestZ();
	const bool bWall = ClampToWater(L);
	MoveKinematic(L);

	SlideSpeed = FMath::Max(0.f, SlideSpeed - Decel * Step);

	// Keep settling flat while the skid plays out (a landing skid starts on edge).
	UpdateEdgeOrientation(DeltaSeconds, 0.f, FlickSettleTime);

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
	const float Grav = FMath::Max(1.f, PuckGravity);
	FlightTime += DeltaSeconds;
	const float T = FMath::Min(FlightTime, FlightDuration);

	FVector L = FlightOrigin + MotionDir * (FlightSpeedXY * T);
	L.Z = FMath::Max<double>(FlightOrigin.Z + FlightSpeedZ * T - 0.5f * Grav * T * T, GetRestZ());

	if (ClampToWater(L))
	{
		// Into the basin wall mid-air: drop straight down where it hit and stop.
		L.Z = GetRestZ();
		MoveKinematic(L);
		UE_LOG(LogPuck, Log, TEXT("Flick hit the wall at %s"), *L.ToCompactString());
		EnterResting();
		return;
	}
	MoveKinematic(L);

	// Roll up onto the edge over the first FlickRiseTime and stay there for the rest of the arc.
	UpdateEdgeOrientation(DeltaSeconds, 1.f, FlickRiseTime);

	if (FlightTime >= FlightDuration)
	{
		UE_LOG(LogPuck, Log, TEXT("Flick landed at %s, %.0f cm from the launch point"),
			*L.ToCompactString(), static_cast<float>(FVector::Dist2D(FlightOrigin, L)));

		const float Skid = FMath::Max(0.f, LandingSlideDistance);
		if (Skid > 0.f)
		{
			SlideSpeed = FMath::Sqrt(2.f * FMath::Max(1.f, SlideDeceleration) * Skid);
			Motion = EPuckMotion::Sliding;
		}
		else
		{
			EnterResting();
		}
	}
}

// ---------------------------------------------------------------------------
void APuckActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (PickupLock > 0.f)
	{
		PickupLock = FMath::Max(0.f, PickupLock - DeltaSeconds);
	}

	if (Motion == EPuckMotion::Sliding)
	{
		TickSlide(DeltaSeconds);
		return;
	}
	if (Motion == EPuckMotion::Flying)
	{
		TickFlight(DeltaSeconds);
		return;
	}

	ASnorkelerCharacter* C = Carrier.Get();
	if (!C)
	{
		// Released: the puck stays exactly where it was left.
		if (Motion == EPuckMotion::Carried) { Motion = EPuckMotion::Resting; }
		if (EdgeBlend > 0.f) { UpdateEdgeOrientation(DeltaSeconds, 0.f, FlickSettleTime); }
		return;
	}

	Motion = EPuckMotion::Carried;
	FVector Target = C->GetStickPoint();
	Target.Z = GetRestZ();

	// Keep it inside the basin (and keep the box cached for when it is bumped loose).
	RefreshWaterBounds();
	ClampToWater(Target);

	const FVector Current = GetActorLocation();
	const FVector NewLoc = FMath::VInterpTo(Current, Target, DeltaSeconds, FollowInterpSpeed);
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
}
