#include "SnorkelerMovementComponent.h"
#include "SnorkelerCharacter.h"
#include "GameFramework/Character.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "CollisionQueryParams.h"

using namespace SnorkelerMove;

USnorkelerMovementComponent::USnorkelerMovementComponent()
{
	bOrientRotationToMovement = true;
	RotationRate = FRotator(0.f, WalkYawRate, 0.f);
	MaxAcceleration = 1200.f;
	JumpZVelocity = 420.f;
	AirControl = 0.35f;
	MaxWalkSpeed = 380.f;
	BrakingDecelerationWalking = 2000.f;
	GroundFriction = 8.f;
	WaterBounds.Init();
}

void USnorkelerMovementComponent::SetWaterBounds(const FBox& InBounds)
{
	WaterBounds = InBounds;
	bHasWater = InBounds.IsValid != 0;
}

ESwimState USnorkelerMovementComponent::GetSwimState() const
{
	if (MovementMode == MOVE_Custom)
	{
		if (CustomMovementMode == CMOVE_Surface)    return ESwimState::Surface;
		if (CustomMovementMode == CMOVE_Underwater) return ESwimState::Underwater;
	}
	return ESwimState::None;
}

bool USnorkelerMovementComponent::IsPointInWater(const FVector& P) const
{
	return bHasWater && WaterBounds.IsInsideXY(P) && P.Z <= WaterBounds.Max.Z && P.Z >= WaterBounds.Min.Z - 100.f;
}

float USnorkelerMovementComponent::GetMaxSpeed() const
{
	switch (GetSwimState())
	{
	case ESwimState::Surface:    return SpeedBoostMultiplier * (bSprinting ? MaxSurfaceSwimSpeed * SprintMultiplier : MaxSurfaceSwimSpeed);
	case ESwimState::Underwater: return SpeedBoostMultiplier * (bSprinting ? MaxUnderwaterSwimSpeed * SprintMultiplier : MaxUnderwaterSwimSpeed);
	default: break;
	}
	const float Base = Super::GetMaxSpeed();
	return (bSprinting && IsMovingOnGround()) ? Base * WalkSprintMultiplier : Base;
}

void USnorkelerMovementComponent::SetConfineXY(bool bOn, const FBox2D& Area)
{
	bConfineXY = bOn && Area.bIsValid;
	ConfineArea = Area;
}

// ---------------------------------------------------------------------------
// Vertical intent (held inputs)
// ---------------------------------------------------------------------------
void USnorkelerMovementComponent::StartDiveFromSurface()
{
	if (GetSwimState() != ESwimState::Surface) { return; }

	bDiving = true;
	// Push down and a little forward, like a duck-dive.
	FVector Fwd = Velocity.GetSafeNormal2D();
	if (Fwd.IsNearlyZero() && CharacterOwner) { Fwd = CharacterOwner->GetActorForwardVector(); }
	Velocity = FVector(Fwd.X * 60.f, Fwd.Y * 60.f, -DiveImpulse);
	SetMovementMode(MOVE_Custom, CMOVE_Underwater);
}

void USnorkelerMovementComponent::SetDescendHeld(bool bHeld)
{
	bDescendHeld = bHeld;
	if (!bHeld) { return; }

	switch (GetSwimState())
	{
	case ESwimState::Surface:
		// First frame of the hold at the surface: duck-dive, then PhysSwim keeps sinking.
		StartDiveFromSurface();
		break;
	case ESwimState::Underwater:
		bDiving = true;
		break;
	default:
		// On the deck the character jumps instead; nothing to do here.
		break;
	}
}

void USnorkelerMovementComponent::SetAscendHeld(bool bHeld)
{
	bAscendHeld = bHeld;
	// Deliberately does not clear bDiving: releasing Ctrl mid-water should leave the swimmer
	// hovering with the slow DivingResidualRise drift, not shoot them to the surface.
}

void USnorkelerMovementComponent::ToggleDive()
{
	// Legacy entry point (kept for Blueprint / older callers). The player-facing inputs are held.
	switch (GetSwimState())
	{
	case ESwimState::Surface:
		StartDiveFromSurface();
		break;
	case ESwimState::Underwater:
		bDiving = !bDiving;
		break;
	default:
		break;
	}
}

void USnorkelerMovementComponent::ResetToSurfaceAt(const FVector& NewLocation)
{
	bDescendHeld = false;
	bAscendHeld = false;
	bSnappedToBottom = false;
	bDiving = false;
	bSprinting = false;
	BobTime = 0.f;

	Velocity = FVector::ZeroVector;
	ClearAccumulatedForces();

	if (UpdatedComponent)
	{
		UpdatedComponent->SetWorldLocation(NewLocation, false, nullptr, ETeleportType::TeleportPhysics);
	}
	else if (CharacterOwner)
	{
		CharacterOwner->SetActorLocation(NewLocation, false, nullptr, ETeleportType::TeleportPhysics);
	}

	bJustTeleported = true;
	if (ASnorkelerCharacter* Snk = Cast<ASnorkelerCharacter>(CharacterOwner)) { Snk->ResetTurnVisualState(); }
	SetMovementMode(MOVE_Custom, CMOVE_Surface);
}

void USnorkelerMovementComponent::ResetToBottomAt(const FVector& NewLocation)
{
	// Same clean slate as ResetToSurfaceAt, but landing in the underwater state with the diving
	// intent on, so PhysSwim hovers (DivingResidualRise) rather than bobbing back up as a fall-in
	// would (PassiveBuoyancyRise).
	bDescendHeld = false;
	bAscendHeld = false;
	bSnappedToBottom = false;
	bDiving = true;
	bSprinting = false;
	BobTime = 0.f;

	Velocity = FVector::ZeroVector;
	ClearAccumulatedForces();

	if (UpdatedComponent)
	{
		UpdatedComponent->SetWorldLocation(NewLocation, false, nullptr, ETeleportType::TeleportPhysics);
	}
	else if (CharacterOwner)
	{
		CharacterOwner->SetActorLocation(NewLocation, false, nullptr, ETeleportType::TeleportPhysics);
	}

	bJustTeleported = true;
	if (ASnorkelerCharacter* Snk = Cast<ASnorkelerCharacter>(CharacterOwner)) { Snk->ResetTurnVisualState(); }
	SetMovementMode(MOVE_Custom, CMOVE_Underwater);
}

FRotator USnorkelerMovementComponent::ComputeOrientToMovementRotation(const FRotator& CurrentRotation, float DeltaTime, FRotator& DeltaRotation) const
{
	if (GetSwimState() != ESwimState::None)
	{
		// Follow where the swimmer is actually going (the carved heading), not the raw stick direction.
		const FVector Planar(Velocity.X, Velocity.Y, 0.f);
		if (Planar.SizeSquared() < FMath::Square(SwimTurnSnapSpeed))
		{
			return CurrentRotation;   // drifting/idle: hold the current facing
		}
		return Planar.GetSafeNormal().Rotation();
	}
	return Super::ComputeOrientToMovementRotation(CurrentRotation, DeltaTime, DeltaRotation);
}

void USnorkelerMovementComponent::OnMovementModeChanged(EMovementMode PreviousMovementMode, uint8 PreviousCustomMode)
{
	Super::OnMovementModeChanged(PreviousMovementMode, PreviousCustomMode);
	// Slow, weighty body yaw in the water; snappy on the deck.
	RotationRate = FRotator(0.f, (MovementMode == MOVE_Custom) ? SwimYawRate : WalkYawRate, 0.f);
	if (MovementMode == MOVE_Custom)
	{
		bCrouchMaintainsBaseLocation = false;
		if (CharacterOwner && CharacterOwner->bIsCrouched) { UnCrouch(); }
		BobTime = 0.f;
	}
}

void USnorkelerMovementComponent::PhysCustom(float DeltaTime, int32 Iterations)
{
	Super::PhysCustom(DeltaTime, Iterations);
	if (CustomMovementMode == CMOVE_Surface)         { PhysSwim(DeltaTime, Iterations, true); }
	else if (CustomMovementMode == CMOVE_Underwater) { PhysSwim(DeltaTime, Iterations, false); }
	else                                             { SetMovementMode(MOVE_Falling); StartNewPhysics(DeltaTime, Iterations); }
}

void USnorkelerMovementComponent::PhysSwim(float DeltaTime, int32 Iterations, bool bSurface)
{
	if (DeltaTime < MIN_TICK_TIME || !CharacterOwner || !UpdatedComponent) { return; }
	if (!bHasWater)
	{
		SetMovementMode(MOVE_Falling);
		StartNewPhysics(DeltaTime, Iterations);
		return;
	}

	Iterations++;
	bJustTeleported = false;

	const FVector OldLocation = UpdatedComponent->GetComponentLocation();
	const float WaterZ = GetWaterSurfaceZ();

	// --- bottom snap -----------------------------------------------------------
	// A diver who comes down onto the bottom stays there: players hug the tile in this sport, and
	// without this the residual rise, a slightly-up look or a tiny heading error floated them off it.
	// Rise held, or the human looking up past BottomUnsnapPitch, lets go (so does running out of floor).
	float SnapCentreZ = 0.f;
	if (bSurface)
	{
		bSnappedToBottom = false;
	}
	else
	{
		const bool bUnsnapAsked = bAscendHeld || bLookUpUnsnap;
		const bool bHasFloor = ProbeFloorBelow(OldLocation, SnapCentreZ);
		if (bSnappedToBottom && (bUnsnapAsked || !bHasFloor))
		{
			bSnappedToBottom = false;
		}
		else if (!bSnappedToBottom && !bUnsnapAsked && bHasFloor
			&& OldLocation.Z <= SnapCentreZ + BottomSnapDistance
			&& (Velocity.Z < -5.f || bDescendHeld))
		{
			bSnappedToBottom = true;
		}
	}

	// --- desired velocity from input ----------------------------------------
	const float InputMag = FMath::Clamp(Acceleration.Size() / FMath::Max(MaxAcceleration, 1.f), 0.f, 1.f);
	FVector WishDir = Acceleration.GetSafeNormal();
	if (bSurface || bSnappedToBottom) { WishDir.Z = 0.f; WishDir = WishDir.GetSafeNormal(); }
	const float TargetSpeed = GetMaxSpeed() * InputMag;
	const float Interp = (InputMag > UE_KINDA_SMALL_NUMBER) ? SwimResponsiveness : WaterDrag;

	// --- carve, don't snap ------------------------------------------------------
	// Speed and heading are blended separately. The heading (current velocity direction) may only
	// rotate toward the input direction at SwimTurnRate deg/s, so a sideways tap bends the path into
	// an arc the way a swimmer actually turns; a plain VInterpTo of the velocity vector shortcuts
	// through zero and reads as a jerky sidestep. At the surface only the horizontal heading carves;
	// the vertical axis is handled below.
	const FVector PlanarVel = (bSurface || bSnappedToBottom) ? FVector(Velocity.X, Velocity.Y, 0.f) : Velocity;
	const float CurSpeed = PlanarVel.Size();
	FVector Heading = (CurSpeed > UE_KINDA_SMALL_NUMBER) ? PlanarVel / CurSpeed : FVector::ZeroVector;
	if (InputMag > UE_KINDA_SMALL_NUMBER && !WishDir.IsNearlyZero())
	{
		if (CurSpeed < SwimTurnSnapSpeed || Heading.IsNearlyZero())
		{
			Heading = WishDir;
		}
		else
		{
			const float AngleRad = FMath::Acos(FMath::Clamp(FVector::DotProduct(Heading, WishDir), -1.f, 1.f));
			const float MaxStep = FMath::DegreesToRadians(SwimTurnRate) * DeltaTime;
			if (AngleRad <= MaxStep)
			{
				Heading = WishDir;
			}
			else
			{
				FVector Axis = FVector::CrossProduct(Heading, WishDir);
				if (!Axis.Normalize()) { Axis = FVector::UpVector; }   // exact reversal: pivot about up
				Heading = FQuat(Axis, MaxStep).RotateVector(Heading).GetSafeNormal();
			}
		}
	}
	const float NewSpeed = FMath::FInterpTo(CurSpeed, TargetSpeed, DeltaTime, Interp);
	FVector NewVel = Heading * NewSpeed;
	if (bSurface) { NewVel.Z = Velocity.Z; }

	// Look-to-swim at the surface: forward input aimed far enough below the horizon is a dive. The
	// input keeps the view pitch (Input_Move feeds ControlRot.Vector()) even though WishDir above was
	// flattened for the surface crawl.
	bLookDiving = false;
	if (bSurface && bLookDrivesVertical && InputMag >= LookDiveMinInput)
	{
		const FVector Aim = Acceleration.GetSafeNormal();
		const float MinPitchRad = FMath::DegreesToRadians(FMath::Clamp(LookDiveMinPitch, 1.f, 89.f));
		bLookDiving = Aim.Z < -FMath::Sin(MinPitchRad);
	}

	if (bSurface)
	{
		if (bDescendHeld || bLookDiving)
		{
			// A held descend owns the vertical axis even at the surface. Without this the float
			// spring fights the duck-dive and, above ~32 fps, no single frame can cover the 8 cm
			// that OnMovementUpdated's auto-surface band requires, so the dive never starts.
			// OnMovementUpdated hands over to CMOVE_Underwater once the capsule is clear of the band.
			BobTime = 0.f;
			NewVel.Z = FMath::FInterpTo(Velocity.Z, -DescendSpeed, DeltaTime, VerticalResponsiveness);
		}
		else
		{
			// Spring the capsule to its float height plus a gentle bob.
			BobTime += DeltaTime;
			const float TargetZ = WaterZ - SurfaceFloatDepth + BobAmplitude * FMath::Sin(BobTime * BobFrequency * 2.f * UE_PI);
			const float Err = TargetZ - OldLocation.Z;
			NewVel.Z = Velocity.Z + (Err * SurfaceSpring - Velocity.Z * SurfaceDamping) * DeltaTime;
		}
	}
	else
	{
		// Underwater the two held keys own the vertical axis:
		//   Space     -> sink at DescendSpeed
		//   Left Ctrl -> rise at AscendSpeed (OnMovementUpdated hands over to Surface on arrival)
		//   neither   -> hover, damped toward the slow residual drift up
		//   look-to-swim with move input -> the carved 3D heading's own vertical part
		const bool bLookSteers = bLookDrivesVertical && !bDescendHeld && !bAscendHeld && InputMag > UE_KINDA_SMALL_NUMBER;
		if (bSnappedToBottom)
		{
			// Glued to the bottom: ride the floor under the capsule (plus BottomSnapGap), whatever the
			// look, the dive key or the hover drift would say. Horizontal swimming is unchanged.
			NewVel.Z = FMath::Clamp((SnapCentreZ - static_cast<float>(OldLocation.Z)) / FMath::Max(DeltaTime, KINDA_SMALL_NUMBER),
				-BottomSnapSpeed, BottomSnapSpeed);
			bDiving = true;
		}
		else if (bLookSteers)
		{
			// The heading carved above already turns toward the 3D view direction at SwimTurnRate, so
			// its Z is kept as is: look down to go deeper, look up to rise (OnMovementUpdated surfaces
			// the swimmer on arrival). Letting go of the stick hovers rather than bobbing up.
			bDiving = true;
		}
		else
		{
			float TargetZ;
			if (bDescendHeld)
			{
				TargetZ = -DescendSpeed;
			}
			else if (bAscendHeld)
			{
				TargetZ = AscendSpeed;
			}
			else
			{
				// bDiving == false means the swimmer never meant to be under (fell/dived in from
				// the deck), so they bob back up briskly instead of hovering.
				TargetZ = bDiving ? DivingResidualRise : PassiveBuoyancyRise;
			}
			NewVel.Z = FMath::FInterpTo(Velocity.Z, TargetZ, DeltaTime, VerticalResponsiveness);
		}
	}

	Velocity = NewVel;

	// --- move -----------------------------------------------------------------
	const FVector Delta = Velocity * DeltaTime;
	FHitResult Hit(1.f);
	SafeMoveUpdatedComponent(Delta, UpdatedComponent->GetComponentQuat(), true, Hit);

	if (Hit.IsValidBlockingHit())
	{
		if (bSurface && TryClimbOut(Hit)) { return; }
		HandleImpact(Hit, DeltaTime, Delta);
		SlideAlongSurface(Delta, 1.f - Hit.Time, Hit.Normal, Hit, true);
	}
	else if (bSurface && !bDescendHeld && !bLookDiving && InputMag > 0.2f)
	{
		// A swimmer already resting against the pool wall barely moves, and the sweep for that
		// sub-millimetre step comes back as an initial overlap (bStartPenetrating), which is NOT
		// an IsValidBlockingHit() - so the climb-out above never saw the wall at all. Probe for it
		// explicitly whenever there is horizontal input at the surface.
		const FVector PushDir = Acceleration.GetSafeNormal2D();
		UWorld* World = GetWorld();
		if (World && !PushDir.IsNearlyZero())
		{
			const float R = CharacterOwner->GetSimpleCollisionRadius();
			const FVector P = UpdatedComponent->GetComponentLocation();
			FCollisionQueryParams WallParams(SCENE_QUERY_STAT(SnorkelerWallProbe), false, CharacterOwner);
			FCollisionObjectQueryParams WallObjects;
			WallObjects.AddObjectTypesToQuery(ECC_WorldStatic);
			WallObjects.AddObjectTypesToQuery(ECC_WorldDynamic);
			FHitResult WallProbe;
			if (World->LineTraceSingleByObjectType(WallProbe, P, P + PushDir * (R + 14.f), WallObjects, WallParams)
				&& TryClimbOut(WallProbe))
			{
				return;
			}
		}
	}

	// A subbed-off player waits inside the substitution box: clamp the capsule centre back into it and
	// kill the velocity pushing outward. Before the read-back below, so the measured velocity agrees.
	if (bConfineXY && UpdatedComponent)
	{
		const FVector P = UpdatedComponent->GetComponentLocation();
		const FVector Clamped(FMath::Clamp(P.X, ConfineArea.Min.X, ConfineArea.Max.X),
			FMath::Clamp(P.Y, ConfineArea.Min.Y, ConfineArea.Max.Y), P.Z);
		if (!Clamped.Equals(P, 0.01))
		{
			UpdatedComponent->SetWorldLocation(Clamped, false, nullptr, ETeleportType::None);
			if (!FMath::IsNearlyEqual(Clamped.X, P.X)) { Velocity.X = 0.0; }
			if (!FMath::IsNearlyEqual(Clamped.Y, P.Y)) { Velocity.Y = 0.0; }
		}
	}

	if (!bJustTeleported)
	{
		// Read the velocity back off the actual displacement, but never trust it past twice what
		// the swimmer could possibly be doing: an external SetActorLocation (a respawn, a debug
		// jump, an editor teleport) shows up here as a single enormous frame delta and would
		// otherwise launch the pawn clean out of the pool.
		const FVector Measured = (UpdatedComponent->GetComponentLocation() - OldLocation) / DeltaTime;
		const float SpeedCap = 2.f * FMath::Max(GetMaxSpeed(),
			FMath::Max3(DiveImpulse, DescendSpeed, AscendSpeed));
		Velocity = (Measured.SizeSquared() > FMath::Square(SpeedCap))
			? Measured.GetClampedToMaxSize(SpeedCap)
			: Measured;
	}
}

bool USnorkelerMovementComponent::ProbeFloorBelow(const FVector& Loc, float& OutRestCentreZ) const
{
	OutRestCentreZ = 0.f;
	const UWorld* World = GetWorld();
	if (!World || !CharacterOwner) { return false; }

	const float HalfH = CharacterOwner->GetSimpleCollisionHalfHeight();
	FCollisionQueryParams Params(SCENE_QUERY_STAT(SnorkelerBottomProbe), false, CharacterOwner);
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FHitResult Hit;
	// Far enough below to find the floor from the snap band, plus some slack for a kerb or trough edge.
	const FVector End = Loc - FVector(0.0, 0.0, static_cast<double>(HalfH + BottomSnapDistance + 40.f));
	if (!World->LineTraceSingleByObjectType(Hit, Loc, End, Objects, Params)) { return false; }
	if (Hit.ImpactNormal.Z < 0.7f) { return false; }   // a wall or a steep ramp is not a bottom to rest on
	OutRestCentreZ = static_cast<float>(Hit.ImpactPoint.Z) + HalfH + FMath::Max(0.f, BottomSnapGap);
	return true;
}

bool USnorkelerMovementComponent::TryClimbOut(const FHitResult& WallHit)
{
	// Only the human player climbs out onto the deck; bots and water referees stay in the water.
	if (!CharacterOwner || !UpdatedComponent || !CharacterOwner->IsPlayerControlled()) { return false; }
	if (const ASnorkelerCharacter* Swimmer = Cast<ASnorkelerCharacter>(CharacterOwner))
	{
		if (Swimmer->IsAutoPilot()) { return false; }
	}

	// Must be a wall, not the floor or a ceiling.
	FVector WallNormal = WallHit.ImpactNormal;
	if (WallNormal.IsNearlyZero()) { WallNormal = WallHit.Normal; }
	if (WallNormal.IsNearlyZero() || FMath::Abs(WallNormal.Z) > 0.3f) { return false; }

	FVector Fwd = -WallNormal;
	Fwd.Z = 0.f;
	if (!Fwd.Normalize()) { return false; }

	// Only when the player is actually pushing into that wall.
	const FVector Push = Acceleration.GetSafeNormal2D();
	if (Push.IsNearlyZero() || FVector::DotProduct(Push, Fwd) < 0.5f) { return false; }

	UWorld* World = GetWorld();
	if (!World) { return false; }

	const float WaterZ = GetWaterSurfaceZ();
	const FVector Loc = UpdatedComponent->GetComponentLocation();
	// ...and only from the float band at the surface, never from 2 m down.
	if (Loc.Z < WaterZ - SurfaceFloatDepth - 45.f) { return false; }

	const float Radius = CharacterOwner->GetSimpleCollisionRadius();

	// The destination has to fit the WALKING capsule (half-height 90), not the near-spherical swim
	// capsule (40) the character shrinks to in the water: ASnorkelerCharacter grows it back the
	// moment the swim state ends, so a spot that only fits the small one puts the head in the coping.
	float WalkHalfH = CharacterOwner->GetSimpleCollisionHalfHeight();
	if (const ACharacter* CDO = CharacterOwner->GetClass() ? CharacterOwner->GetClass()->GetDefaultObject<ACharacter>() : nullptr)
	{
		if (const UCapsuleComponent* DefaultCapsule = CDO->GetCapsuleComponent())
		{
			WalkHalfH = FMath::Max(WalkHalfH, DefaultCapsule->GetUnscaledCapsuleHalfHeight());
		}
	}

	FCollisionQueryParams Params(SCENE_QUERY_STAT(SnorkelerClimb), false, CharacterOwner);
	FCollisionObjectQueryParams ObjParams;
	ObjParams.AddObjectTypesToQuery(ECC_WorldStatic);
	ObjParams.AddObjectTypesToQuery(ECC_WorldDynamic);

	// Step outward from where the capsule touches the wall. The pool edge is a stack: 4 cm coping
	// lip (top Z +4, 38 cm wide), then the gutter grate (top Z +0.5, 25 cm), then the deck (top Z 0).
	// The old single probe at Radius + 40 cm was a coin flip across that stack and on a trace channel
	// the geometry did not have to answer; walk several distances and take the first walkable hit.
	static const float ProbeDistances[] = { 30.f, 60.f, 90.f, 120.f };
	const FVector WallPoint = Loc + Fwd * Radius;

	FVector DeckXY = FVector::ZeroVector;
	float DeckZ = 0.f;
	bool bFound = false;
	FString Report;
	for (float ProbeDist : ProbeDistances)
	{
		const FVector XY = WallPoint + Fwd * ProbeDist;
		FHitResult DeckHit;
		const FVector Start(XY.X, XY.Y, WaterZ + ClimbOutMaxLedge + 20.f);
		const FVector End(XY.X, XY.Y, WaterZ - 20.f);
		if (!World->LineTraceSingleByObjectType(DeckHit, Start, End, ObjParams, Params))
		{
			Report += FString::Printf(TEXT(" [%.0f: no hit]"), ProbeDist);
			continue;
		}
		const float Z = DeckHit.ImpactPoint.Z;
		if (DeckHit.ImpactNormal.Z < 0.7f)
		{
			Report += FString::Printf(TEXT(" [%.0f: Z=%.1f not walkable n.z=%.2f]"), ProbeDist, Z, DeckHit.ImpactNormal.Z);
			continue;
		}
		if (Z < WaterZ - 5.f || Z > WaterZ + ClimbOutMaxLedge)
		{
			Report += FString::Printf(TEXT(" [%.0f: Z=%.1f out of band]"), ProbeDist, Z);
			continue;
		}
		// Room for the STANDING capsule up there?
		const FVector TestCentre(XY.X, XY.Y, Z + WalkHalfH + 4.f);
		const FCollisionShape Standing = FCollisionShape::MakeCapsule(Radius * 0.9f, WalkHalfH * 0.98f);
		if (World->OverlapBlockingTestByChannel(TestCentre, FQuat::Identity, UpdatedComponent->GetCollisionObjectType(), Standing, Params))
		{
			Report += FString::Printf(TEXT(" [%.0f: Z=%.1f blocked]"), ProbeDist, Z);
			continue;
		}
		// Keep going and take the OUTERMOST valid probe rather than the first: at a plain wall the
		// 30 cm probe lands on the 38 cm coping lip and leaves the capsule half over the water, while
		// a further probe puts the swimmer squarely on the deck. Probes that fail (inside a starting
		// block, out of band, no room) are still skipped, so the last one that passed wins.
		DeckXY = XY;
		DeckZ = Z;
		bFound = true;
		Report += FString::Printf(TEXT(" [%.0f: Z=%.1f OK]"), ProbeDist, Z);
	}

	if (!bFound)
	{
		// Throttled: this runs every frame the swimmer leans on a wall with nowhere to go.
		static double LastFailLog = -1000.0;
		const double Now = World->GetTimeSeconds();
		if (Now - LastFailLog > 1.0)
		{
			LastFailLog = Now;
			UE_LOG(LogTemp, Log, TEXT("[ClimbOut] no ledge at (%.0f, %.0f) fwd (%.2f, %.2f):%s"),
				Loc.X, Loc.Y, Fwd.X, Fwd.Y, *Report);
		}
		return false;
	}

	// Grow to the walking capsule BEFORE the move: ASnorkelerCharacter resizes it from the swim
	// state in Tick and lifts the actor by the delta when it grows, which would shove the pawn
	// 50 cm up through whatever is above it. Doing it here means Tick finds the size already right.
	if (UCapsuleComponent* Capsule = CharacterOwner->GetCapsuleComponent())
	{
		if (!FMath::IsNearlyEqual(Capsule->GetUnscaledCapsuleHalfHeight(), WalkHalfH, 0.05f))
		{
			Capsule->SetCapsuleHalfHeight(WalkHalfH, true);
		}
	}

	const FVector Dest(DeckXY.X, DeckXY.Y, DeckZ + WalkHalfH + 2.f);
	Velocity = FVector::ZeroVector;
	ClearAccumulatedForces();
	bDiving = false;
	bDescendHeld = false;
	bAscendHeld = false;
	bSnappedToBottom = false;

	UpdatedComponent->SetWorldLocation(Dest, false, nullptr, ETeleportType::TeleportPhysics);
	bJustTeleported = true;
	SetMovementMode(MOVE_Walking);

	UE_LOG(LogTemp, Log, TEXT("[ClimbOut] out of the water at (%.0f, %.0f, %.0f) -> deck Z %.1f, capsule half-height %.0f"),
		Dest.X, Dest.Y, Dest.Z, DeckZ, WalkHalfH);
	return true;
}

void USnorkelerMovementComponent::OnMovementUpdated(float DeltaSeconds, const FVector& OldLocation, const FVector& OldVelocity)
{
	Super::OnMovementUpdated(DeltaSeconds, OldLocation, OldVelocity);
	if (!bHasWater || !CharacterOwner || !UpdatedComponent) { return; }

	const FVector Loc = UpdatedComponent->GetComponentLocation();
	const float HalfH = CharacterOwner->GetSimpleCollisionHalfHeight();
	const float WaterZ = GetWaterSurfaceZ();
	const bool bInXY = WaterBounds.IsInsideXY(Loc);

	if (MovementMode == MOVE_Walking || MovementMode == MOVE_Falling)
	{
		// Entering the water: capsule centre well below the surface.
		if (bInXY && Loc.Z < WaterZ - HalfH * 0.35f)
		{
			bDiving = false;
			const bool bDeepEntry = Velocity.Z < -350.f;
			Velocity *= 0.45f; // splash absorbs energy
			SetMovementMode(MOVE_Custom, bDeepEntry ? CMOVE_Underwater : CMOVE_Surface);
		}
	}
	else if (MovementMode == MOVE_Custom)
	{
		if (!bInXY || Loc.Z < WaterBounds.Min.Z - 200.f)
		{
			bDiving = false;
			SetMovementMode(MOVE_Falling);
			return;
		}
		const float SurfaceCentreZ = WaterZ - SurfaceFloatDepth;
		if (CustomMovementMode == CMOVE_Surface)
		{
			// PhysSwim's surface branch drives the capsule down while descend is held; as soon as
			// it is clear of the auto-surface band, hand the swimmer over to the underwater state.
			// Frame-rate independent, unlike relying on the DiveImpulse to cover the band in one frame.
			if ((bDescendHeld || bLookDiving) && Loc.Z < SurfaceCentreZ - 8.f)
			{
				bDiving = true;
				SetMovementMode(MOVE_Custom, CMOVE_Underwater);
			}
		}
		else if (CustomMovementMode == CMOVE_Underwater)
		{
			// Only auto-surface when the swimmer is actually on their way up (or resting) and is not
			// asking to go down. Without the first two clauses this fires on the very first frame of
			// a duck-dive - the capsule starts only 8 cm above the threshold - and cancels the dive.
			if (!bDescendHeld && Velocity.Z > -1.f && Loc.Z >= SurfaceCentreZ - 8.f)
			{
				// Reached the surface (rose under Ctrl, drifted up, or swam up).
				bDiving = false;
				SetMovementMode(MOVE_Custom, CMOVE_Surface);
			}
		}
	}
}
