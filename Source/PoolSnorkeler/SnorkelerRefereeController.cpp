#include "SnorkelerRefereeController.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerGameMode.h"
#include "PuckActor.h"
#include "BreathComponent.h"

#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	// Prefixed names: UBT unity-builds the module and merges every file's anonymous namespace (see
	// the note in SnorkelerHUD.cpp).

	/** Bearings (deg, world XY, 0 = +X) of the three roles around the puck: the goal referees sit on
	    the puck's own half, 120 deg apart from the side referee on the far side, so the play is always
	    between them and each goal referee stays goal-side of the puck. Mirrored for the south half. */
	constexpr float SnorkelerRefBearingNorth[3] = { 150.f, 30.f, 270.f };
	constexpr float SnorkelerRefBearingSouth[3] = { 210.f, 330.f, 90.f };

	/** Yaw the goal referee faces while signalling: toward +Y, the chief referee's (north) sideline. */
	constexpr float SnorkelerRefSignalYaw = 90.f;

	/** A goal referee that cannot reach the surface in this long signals anyway (a wedged capsule
	    must not hold the match; the game mode has its own backstop on top). */
	constexpr float SnorkelerRefSurfaceGiveUpSeconds = 6.f;

	/** How much of the referee's steering the player avoidance may take while it is fetching or
	    carrying the puck back to the centre spot. The carry has to finish - dead-ball timings are the
	    game mode's business - so the avoidance only nudges there and the hard-clearance override is
	    suppressed; during Playing and on the way to the restart spot it has the full say. */
	constexpr float SnorkelerRefCarryAvoidWeight = 0.35f;

	/** ComputeCoverTarget may push its target this far past TriangleRadius to get it off the players,
	    stepping out in SnorkelerRefCoverPushStep increments. */
	constexpr float SnorkelerRefCoverPushOut = 250.f;
	constexpr float SnorkelerRefCoverPushStep = 50.f;

	/** "No player anywhere near this" (cm). Also what a caller passes as NearestPlayer to suppress the
	    hard-clearance override. */
	constexpr float SnorkelerRefNoPlayerDist = 1.0e9f;

	/** Urgency above which Cover reports its sub-state as "avoid" (docs/referees.md). */
	constexpr float SnorkelerRefAvoidSubStateUrgency = 0.5f;

	FORCEINLINE float SnorkelerRefDist2D(const FVector& A, const FVector& B)
	{
		return static_cast<float>(FVector::Dist2D(A, B));
	}

	/** Smallest horizontal distance from Point to any of Predicted; SnorkelerRefNoPlayerDist if none. */
	float SnorkelerRefClosestDist(const TArray<FVector>& Predicted, const FVector& Point)
	{
		float Best = SnorkelerRefNoPlayerDist;
		for (const FVector& P : Predicted)
		{
			Best = FMath::Min(Best, SnorkelerRefDist2D(Point, P));
		}
		return Best;
	}
}

ASnorkelerRefereeController::ASnorkelerRefereeController(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;
	// Same convention as ASnorkelerAIController: the controller aims its own control rotation (the
	// head look) every tick rather than having AAIController copy the pawn's facing back into it.
	bSetControlRotationFromPawnOrientation = false;
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
void ASnorkelerRefereeController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	Swimmer = Cast<ASnorkelerCharacter>(InPawn);
	CachedPuck = nullptr;
	ResetRefState();
	if (InPawn)
	{
		SetControlRotation(FRotator(0.f, static_cast<float>(InPawn->GetActorRotation().Yaw), 0.f));
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Ref] Possessed %s"), InPawn ? *InPawn->GetName() : TEXT("nothing"));
}

void ASnorkelerRefereeController::OnUnPossess()
{
	// Never leave a held descend / ascend latched on a pawn we are walking away from.
	if (ASnorkelerCharacter* Me = Swimmer.Get())
	{
		if (USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
		{
			MC->SetDescendHeld(false);
			MC->SetAscendHeld(false);
			MC->bSprinting = false;
		}
	}
	Swimmer = nullptr;
	Super::OnUnPossess();
}

void ASnorkelerRefereeController::ResetRefState()
{
	EnterState(ERefState::ToSpot);
	StateTime = 0.f;
	bGoalReferee = false;
	GoalSignalStep = 0;
	SignalTimer = 0.f;
	bBreathing = false;
	bHasSideChoice = false;
	bReadySignalled = false;
	if (ASnorkelerCharacter* Me = Swimmer.Get())
	{
		if (USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
		{
			MC->bSprinting = false;
		}
	}
}

void ASnorkelerRefereeController::OnGoalScored(bool bIsGoalReferee)
{
	bGoalReferee = bIsGoalReferee;
	GoalSignalStep = 0;
	SignalTimer = 0.f;
	bBreathing = false;
	bReadySignalled = false;
	UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s): goal - %s"), *NameOf(Swimmer.Get()), *GetRoleName(),
		bIsGoalReferee ? TEXT("signalling and fetching the puck") : TEXT("to the restart spot"));
	// The state itself is picked from the match phase on the next tick.
}

void ASnorkelerRefereeController::OnBuzzer()
{
	bGoalReferee = false;
	GoalSignalStep = 0;
	SignalTimer = 0.f;
	bReadySignalled = false;
	// Start from the bearing table the restart spots were laid out with (KickoffVertex's default, the
	// south one), so the hysteresis carries on from the formation the referees are already standing in
	// rather than re-deciding on a puck sitting exactly on the centre line.
	bHasSideChoice = true;
	bPuckNorth = false;
	// Hold the kickoff vertex until somebody plays the puck (TickCover).
	bHoldKickoff = true;
	bHasKickoffPuck = false;
	EnterState(ERefState::Cover);
}

// ---------------------------------------------------------------------------
// Names and state
// ---------------------------------------------------------------------------
FString ASnorkelerRefereeController::StateToString(ERefState S)
{
	switch (S)
	{
	case ERefState::Cover:       return TEXT("Cover");
	case ERefState::SignalGoal:  return TEXT("SignalGoal");
	case ERefState::FetchPuck:   return TEXT("FetchPuck");
	case ERefState::Carry:       return TEXT("Carry");
	case ERefState::SignalReady: return TEXT("SignalReady");
	case ERefState::ToSpot:
	default:                     return TEXT("ToSpot");
	}
}

FString ASnorkelerRefereeController::GetRoleName() const
{
	switch (FMath::Abs(RoleIndex) % 3)
	{
	case 0:  return TEXT("West");
	case 1:  return TEXT("East");
	default: return TEXT("Side");
	}
}

FString ASnorkelerRefereeController::GetRefStateName() const
{
	return StateToString(State);
}

FString ASnorkelerRefereeController::GetRefDetail() const
{
	if (SubState.IsEmpty())
	{
		return StateToString(State);
	}
	return FString::Printf(TEXT("%s(%s)"), *StateToString(State), *SubState);
}

FString ASnorkelerRefereeController::NameOf(const ASnorkelerCharacter* C)
{
	if (!C) { return TEXT("nobody"); }
	const FString& N = C->GetSkills().Name;
	return N.IsEmpty() ? C->GetName() : N;
}

void ASnorkelerRefereeController::EnterState(ERefState NewState)
{
	if (NewState == State) { return; }
	UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s) %s -> %s"), *NameOf(Swimmer.Get()), *GetRoleName(),
		*StateToString(State), *StateToString(NewState));
	State = NewState;
	StateTime = 0.f;
	SubState.Reset();
	if (NewState == ERefState::SignalReady) { bReadySignalled = false; }
	if (NewState == ERefState::SignalGoal)  { GoalSignalStep = 0; SignalTimer = 0.f; bHasSignalSpot = false; }
}

void ASnorkelerRefereeController::SetSubState(const FString& NewSub)
{
	if (SubState == NewSub) { return; }
	SubState = NewSub;
	UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s) now %s"), *NameOf(Swimmer.Get()), *GetRoleName(), *GetRefDetail());
}

bool ASnorkelerRefereeController::IsGoalSignalDone() const
{
	return !bGoalReferee || GoalSignalStep >= 3;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
ASnorkelerGameMode* ASnorkelerRefereeController::GetGameMode() const
{
	const UWorld* World = GetWorld();
	return World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
}

APuckActor* ASnorkelerRefereeController::FindPuck()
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

float ASnorkelerRefereeController::BreathFractionOf(const ASnorkelerCharacter* C)
{
	if (!C) { return 1.f; }
	if (const UBreathComponent* B = C->GetBreath()) { return B->GetBreathFraction(); }
	return 1.f;
}

FBox ASnorkelerRefereeController::GetBounds(float Inset) const
{
	const ASnorkelerGameMode* PoolGM = GetGameMode();
	FBox Box = PoolGM ? PoolGM->GetPoolBounds() : FBox(FVector(0.0, 0.0, -300.0), FVector(5000.0, 2500.0, -10.0));
	if (PoolGM)
	{
		Box = PoolGM->GetArena();
	}
	else if (const ASnorkelerCharacter* Me = Swimmer.Get())
	{
		if (const USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
		{
			if (MC->bHasWater) { Box = MC->WaterBounds; }
		}
	}
	// Walls only; the floor and the surface are the movement component's business. Guard a box too
	// small for the inset so Clamp is never handed Min > Max.
	const double In = static_cast<double>(FMath::Max(0.f, Inset));
	const double HalfX = (Box.Max.X - Box.Min.X) * 0.5;
	const double HalfY = (Box.Max.Y - Box.Min.Y) * 0.5;
	const double InX = FMath::Min(In, FMath::Max(0.0, HalfX - 1.0));
	const double InY = FMath::Min(In, FMath::Max(0.0, HalfY - 1.0));
	return FBox(FVector(Box.Min.X + InX, Box.Min.Y + InY, Box.Min.Z),
	            FVector(Box.Max.X - InX, Box.Max.Y - InY, Box.Max.Z));
}

FVector ASnorkelerRefereeController::GetSpot() const
{
	const ASnorkelerGameMode* GM = GetGameMode();
	// Without a game mode: the shipped spots on the shipped court.
	FVector Spot(2500.0, 1940.0, -65.0);
	if (GM)
	{
		Spot = GM->GetRefereeSpot(RoleIndex);
	}
	else
	{
		switch (FMath::Abs(RoleIndex) % 3)
		{
		case 0:  Spot = FVector(1750.0, 700.0, -65.0); break;
		case 1:  Spot = FVector(3250.0, 700.0, -65.0); break;
		default: break;
		}
	}
	// Z: the surface capsule height of this pawn.
	if (const ASnorkelerCharacter* Me = Swimmer.Get())
	{
		if (const USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
		{
			if (MC->bHasWater)
			{
				Spot.Z = static_cast<double>(MC->GetWaterSurfaceZ() - MC->SurfaceFloatDepth);
			}
		}
	}
	return Spot;
}

bool ASnorkelerRefereeController::IsAtSpot() const
{
	const ASnorkelerCharacter* Me = Swimmer.Get();
	if (!Me) { return true; }   // nothing to wait for
	const ASnorkelerGameMode* GM = GetGameMode();
	const float Radius = GM ? FMath::Max(0.f, GM->RefereeReadyRadius) : 100.f;
	return SnorkelerRefDist2D(Me->GetActorLocation(), GetSpot()) <= Radius;
}

void ASnorkelerRefereeController::SetVertical(USnorkelerMovementComponent* MC, bool bDescend, bool bAscend)
{
	if (!MC) { return; }
	// Both, every tick: the flags are held state, so anything not re-asserted must be cleared.
	MC->SetDescendHeld(bDescend);
	MC->SetAscendHeld(bAscend);
}

void ASnorkelerRefereeController::LookAt(const ASnorkelerCharacter* Me, const FVector& Point)
{
	if (!Me) { return; }
	FVector Aim = Point - Me->GetActorLocation();
	Aim.Z = 0.0;
	if (Aim.IsNearlyZero()) { return; }
	SetControlRotation(FRotator(0.f, static_cast<float>(Aim.Rotation().Yaw), 0.f));
}

void ASnorkelerRefereeController::LookYaw(float Yaw)
{
	SetControlRotation(FRotator(0.f, Yaw, 0.f));
}

float ASnorkelerRefereeController::SwimToward(ASnorkelerCharacter* Me, const FVector& Target, float Inset, bool bMaySprint,
	float DeadZoneOverride)
{
	if (!Me) { return 0.f; }
	USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement();

	// Keep every target off the kerb: at the surface, swimming into a wall is the climb-out gesture.
	const FBox Bounds = GetBounds(Inset);
	FVector Clamped = Target;
	Clamped.X = FMath::Clamp(Clamped.X, Bounds.Min.X, Bounds.Max.X);
	Clamped.Y = FMath::Clamp(Clamped.Y, Bounds.Min.Y, Bounds.Max.Y);

	FVector Dir = Clamped - Me->GetActorLocation();
	Dir.Z = 0.0;
	const float D = static_cast<float>(Dir.Size());
	const float Stop = (DeadZoneOverride >= 0.f) ? DeadZoneOverride : FMath::Max(0.f, DeadZone);
	if (D <= Stop)
	{
		if (MC) { MC->bSprinting = false; }
		return D;
	}
	Dir = Dir.GetSafeNormal();
	if (Dir.IsNearlyZero()) { return D; }

	// Arrive easing: full input beyond ArriveDistance, proportional inside it.
	const float Scale = (D >= ArriveDistance) ? 1.f : FMath::Clamp(D / FMath::Max(1.f, ArriveDistance), 0.f, 1.f);
	Me->AddMovementInput(Dir, Scale);
	if (MC) { MC->bSprinting = bMaySprint && (D > SprintDistance); }
	return D;
}

void ASnorkelerRefereeController::HoldStill(ASnorkelerCharacter* Me)
{
	if (!Me) { return; }
	if (USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement()) { MC->bSprinting = false; }
}

// ---------------------------------------------------------------------------
// Player avoidance (docs/referees.md "Player avoidance")
// ---------------------------------------------------------------------------
void ASnorkelerRefereeController::GatherPlayerPredictions(TArray<FVector>& OutPredicted) const
{
	OutPredicted.Reset();
	const ASnorkelerGameMode* GM = GetGameMode();
	if (!GM) { return; }

	const double Lead = static_cast<double>(FMath::Max(0.f, PlayerAvoidLookahead));
	const ASnorkelerCharacter* Me = Swimmer.Get();
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		// GetTeamPlayers is every live swimmer on that side, the human included, with spectators and
		// referees already skipped - exactly the set a referee has to keep out of the way of.
		const TArray<ASnorkelerCharacter*> Team = GM->GetTeamPlayers(Pass == 0 ? EUwhTeam::White : EUwhTeam::Black);
		for (const ASnorkelerCharacter* P : Team)
		{
			if (!IsValid(P) || P == Me) { continue; }
			FVector Vel = P->GetVelocity();
			Vel.Z = 0.0;   // the lead is horizontal only, so the prediction keeps the player's real depth
			// Where they are going, not where they are: the referee has to be gone before they arrive.
			OutPredicted.Add(P->GetActorLocation() + Vel * Lead);
		}
	}
}

FVector ASnorkelerRefereeController::PlayerAvoidance(const ASnorkelerCharacter* Me, float& OutUrgency,
	float* OutNearestDist) const
{
	OutUrgency = 0.f;
	float Nearest = SnorkelerRefNoPlayerDist;
	FVector Push = FVector::ZeroVector;
	if (!Me)
	{
		if (OutNearestDist) { *OutNearestDist = Nearest; }
		return Push;
	}

	TArray<FVector> Predicted;
	GatherPlayerPredictions(Predicted);

	const float Clearance = FMath::Max(1.f, PlayerClearance);
	const float Gain = FMath::Max(0.f, PlayerAvoidGain);
	const float Band = FMath::Max(0.f, PlayerAvoidDepthBand);
	const FVector MyLoc = Me->GetActorLocation();

	for (const FVector& P : Predicted)
	{
		// A swimmer well above or below us is not in our way (and we are not in theirs): fade them out
		// over PlayerAvoidDepthBand so a referee on the tile ignores the surface traffic overhead.
		float Depth = 1.f;
		if (Band > 0.f)
		{
			const float DZ = static_cast<float>(FMath::Abs(P.Z - MyLoc.Z));
			Depth = FMath::Clamp(1.f - DZ / Band, 0.f, 1.f);
		}
		if (Depth <= 0.f) { continue; }

		FVector Away = MyLoc - P;
		Away.Z = 0.0;
		const float D = static_cast<float>(Away.Size());
		// Only players we actually give way to count toward the nearest distance, and they count at
		// their depth-faded distance: somebody half faded out has to be twice as close before the hard
		// clearance (and the lift off the bottom) fires on them.
		Nearest = FMath::Min(Nearest, D / Depth);
		if (D >= Clearance) { continue; }

		const float T = 1.f - D / Clearance;               // 0 at the clearance ring, 1 on top of them
		OutUrgency = FMath::Max(OutUrgency, T * Depth);
		FVector Dir = Away.GetSafeNormal();
		if (Dir.IsNearlyZero()) { Dir = Me->GetActorForwardVector().GetSafeNormal2D(); }
		if (Dir.IsNearlyZero()) { Dir = FVector::ForwardVector; }
		Push += Dir * static_cast<double>(Gain * T * T * Depth);
	}

	if (OutNearestDist) { *OutNearestDist = Nearest; }
	Push.Z = 0.0;
	// Sum first, clamp after: caught between two players the two repulsions partly cancel and what is
	// left is the perpendicular slide out from between them.
	if (Push.SizeSquared() > 1.0) { Push = Push.GetSafeNormal(); }
	OutUrgency = FMath::Clamp(OutUrgency, 0.f, 1.f);
	return Push;
}

float ASnorkelerRefereeController::SwimTowardAvoiding(ASnorkelerCharacter* Me, const FVector& Target, float Inset,
	bool bMaySprint, const FVector& Avoid, float Urgency, float NearestPlayer, float DeadZoneOverride)
{
	if (!Me) { return 0.f; }
	USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement();

	// Same wall clamp SwimToward uses: at the surface, swimming into a wall is the climb-out gesture.
	const FBox Bounds = GetBounds(Inset);
	FVector Clamped = Target;
	Clamped.X = FMath::Clamp(Clamped.X, Bounds.Min.X, Bounds.Max.X);
	Clamped.Y = FMath::Clamp(Clamped.Y, Bounds.Min.Y, Bounds.Max.Y);

	FVector Dir = Clamped - Me->GetActorLocation();
	Dir.Z = 0.0;
	const float D = static_cast<float>(Dir.Size());

	// Inside PlayerHardClearance nothing else matters: drop the target, swim straight away, full input.
	if (NearestPlayer < FMath::Max(0.f, PlayerHardClearance))
	{
		const FVector AwayDir = Avoid.GetSafeNormal();
		if (!AwayDir.IsNearlyZero())
		{
			Me->AddMovementInput(AwayDir, 1.f);
			if (MC) { MC->bSprinting = false; }
			return D;
		}
	}

	const float Stop = (DeadZoneOverride >= 0.f) ? DeadZoneOverride : FMath::Max(0.f, DeadZone);
	const float U = FMath::Clamp(Urgency, 0.f, 1.f);
	// Arrive easing: full input beyond ArriveDistance, proportional inside it, nothing inside the dead
	// zone - but a referee holding on its target still slides out of the way if somebody closes on it.
	FVector Wanted = FVector::ZeroVector;
	if (D > Stop)
	{
		const FVector DirN = Dir.GetSafeNormal();
		if (!DirN.IsNearlyZero())
		{
			const float Scale = (D >= ArriveDistance) ? 1.f : FMath::Clamp(D / FMath::Max(1.f, ArriveDistance), 0.f, 1.f);
			Wanted = DirN * static_cast<double>(Scale * (1.f - U));
		}
	}
	const FVector Blend = Wanted + Avoid * static_cast<double>(U);
	const FVector BlendDir = Blend.GetSafeNormal();
	if (BlendDir.IsNearlyZero())
	{
		if (MC) { MC->bSprinting = false; }
		return D;
	}
	Me->AddMovementInput(BlendDir, FMath::Min(1.f, static_cast<float>(Blend.Size())));
	// Never sprint while dodging: the whole point is to end up somewhere else, gently.
	if (MC) { MC->bSprinting = bMaySprint && (D > SprintDistance) && (U <= 0.f); }
	return D;
}

FVector ASnorkelerRefereeController::KickoffVertex(int32 RoleIndex, const FVector& PuckLoc, const FBox& Arena, bool bNorthTable)
{
	const ASnorkelerRefereeController* Def = GetDefault<ASnorkelerRefereeController>();
	const int32 RoleSlot = FMath::Abs(RoleIndex) % 3;
	const float BearingDeg = bNorthTable ? SnorkelerRefBearingNorth[RoleSlot] : SnorkelerRefBearingSouth[RoleSlot];

	// Same radius shrink near the walls as ComputeCoverTarget.
	const float WallDist = static_cast<float>(FMath::Min(
		FMath::Min(PuckLoc.X - Arena.Min.X, Arena.Max.X - PuckLoc.X),
		FMath::Min(PuckLoc.Y - Arena.Min.Y, Arena.Max.Y - PuckLoc.Y)));
	const float NearWall = FMath::Max(1.f, Def->TriangleRadiusNearWall);
	const float Radius = FMath::Lerp(Def->TriangleRadiusNearWall, Def->TriangleRadius, FMath::Clamp(WallDist / NearWall, 0.f, 1.f));

	const float Rad = FMath::DegreesToRadians(BearingDeg);
	FVector Target = PuckLoc + FVector(static_cast<double>(FMath::Cos(Rad)), static_cast<double>(FMath::Sin(Rad)), 0.0) * static_cast<double>(Radius);

	// Same clamp as ComputeCoverTarget's ClampInside: the arena shrunk by ArenaInset on the walls only.
	const double In = static_cast<double>(FMath::Max(0.f, Def->ArenaInset));
	const double InX = FMath::Min(In, FMath::Max(0.0, (Arena.Max.X - Arena.Min.X) * 0.5 - 1.0));
	const double InY = FMath::Min(In, FMath::Max(0.0, (Arena.Max.Y - Arena.Min.Y) * 0.5 - 1.0));
	Target.X = FMath::Clamp(Target.X, Arena.Min.X + InX, Arena.Max.X - InX);
	Target.Y = FMath::Clamp(Target.Y, Arena.Min.Y + InY, Arena.Max.Y - InY);
	Target.Z = PuckLoc.Z;
	return Target;
}

FVector ASnorkelerRefereeController::ComputeCoverTarget(const ASnorkelerCharacter* Me, const FVector& PuckLoc)
{
	const FBox Arena = GetBounds(0.f);
	const double CentreY = (Arena.Min.Y + Arena.Max.Y) * 0.5;

	// Which half the bearing table is for, with SideFlipHysteresis about the centre line so the side
	// referee does not flip-flop across the pool every time the puck crosses it.
	const double Hyst = static_cast<double>(FMath::Max(0.f, SideFlipHysteresis));
	if (!bHasSideChoice)
	{
		bPuckNorth = (PuckLoc.Y > CentreY);
		bHasSideChoice = true;
	}
	else if (bPuckNorth && PuckLoc.Y < CentreY - Hyst)
	{
		bPuckNorth = false;
	}
	else if (!bPuckNorth && PuckLoc.Y > CentreY + Hyst)
	{
		bPuckNorth = true;
	}

	const int32 RoleSlot = FMath::Abs(RoleIndex) % 3;
	const float BearingDeg = bPuckNorth ? SnorkelerRefBearingNorth[RoleSlot] : SnorkelerRefBearingSouth[RoleSlot];

	// The triangle shrinks toward TriangleRadiusNearWall as the puck comes within that distance of
	// any arena wall, so the targets stay inside the pitch instead of piling up on the kerb.
	const float WallDist = static_cast<float>(FMath::Min(
		FMath::Min(PuckLoc.X - Arena.Min.X, Arena.Max.X - PuckLoc.X),
		FMath::Min(PuckLoc.Y - Arena.Min.Y, Arena.Max.Y - PuckLoc.Y)));
	const float NearWall = FMath::Max(1.f, TriangleRadiusNearWall);
	const float Radius = FMath::Lerp(TriangleRadiusNearWall, TriangleRadius, FMath::Clamp(WallDist / NearWall, 0.f, 1.f));

	const float Rad = FMath::DegreesToRadians(BearingDeg);
	const FVector Bearing(static_cast<double>(FMath::Cos(Rad)), static_cast<double>(FMath::Sin(Rad)), 0.0);

	const FBox Inner = GetBounds(ArenaInset);
	auto ClampInside = [&Inner](FVector V) -> FVector
	{
		V.X = FMath::Clamp(V.X, Inner.Min.X, Inner.Max.X);
		V.Y = FMath::Clamp(V.Y, Inner.Min.Y, Inner.Max.Y);
		return V;
	};
	FVector Target = ClampInside(PuckLoc + Bearing * static_cast<double>(Radius));

	// Keep the triangle itself off the players: if the clamped target sits inside PlayerClearance of
	// somebody's predicted position, walk it radially out from the puck (same bearing, so the triangle
	// keeps its shape) up to TriangleRadius + SnorkelerRefCoverPushOut. If nothing out there is clear
	// either - a crowded corner - leave the original target and let the steering avoidance sort it out.
	const float Clearance = FMath::Max(0.f, PlayerClearance);
	if (Clearance > 0.f)
	{
		TArray<FVector> Predicted;
		GatherPlayerPredictions(Predicted);
		if (Predicted.Num() > 0 && SnorkelerRefClosestDist(Predicted, Target) < Clearance)
		{
			const float MaxRadius = TriangleRadius + SnorkelerRefCoverPushOut;
			for (float R = Radius + SnorkelerRefCoverPushStep; R <= MaxRadius; R += SnorkelerRefCoverPushStep)
			{
				const FVector Candidate = ClampInside(PuckLoc + Bearing * static_cast<double>(R));
				if (SnorkelerRefClosestDist(Predicted, Candidate) >= Clearance)
				{
					Target = Candidate;
					break;
				}
			}
		}
	}

	Target.Z = Me ? Me->GetActorLocation().Z : PuckLoc.Z;
	return Target;
}

// ---------------------------------------------------------------------------
// The state machine
// ---------------------------------------------------------------------------
void ASnorkelerRefereeController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	ASnorkelerCharacter* Me = Swimmer.Get();
	if (!Me)
	{
		Me = Cast<ASnorkelerCharacter>(GetPawn());
		Swimmer = Me;
	}
	USnorkelerMovementComponent* MC = Me ? Me->GetSnorkelerMovement() : nullptr;
	if (!Me || !MC) { return; }

	StateTime += DeltaSeconds;

	ASnorkelerGameMode* GM = GetGameMode();
	APuckActor* Puck = FindPuck();
	const FVector PuckLoc = Puck ? Puck->GetActorLocation() : Me->GetActorLocation();
	const EUwhMatchPhase Phase = GM ? GM->GetMatchPhase() : EUwhMatchPhase::Playing;

	// ---- the state follows the match phase --------------------------------------
	ERefState Want = ERefState::Cover;
	switch (Phase)
	{
	case EUwhMatchPhase::GoalSignal:
		Want = bGoalReferee ? ERefState::SignalGoal : ERefState::ToSpot;
		break;
	case EUwhMatchPhase::PuckReturn:
		if (bGoalReferee && GM && !GM->IsPuckPlaced() && Puck)
		{
			Want = Me->CarriedPuck.IsValid() ? ERefState::Carry : ERefState::FetchPuck;
		}
		else
		{
			Want = ERefState::ToSpot;
		}
		break;
	case EUwhMatchPhase::Ready:
		Want = ERefState::SignalReady;
		break;
	case EUwhMatchPhase::Playing:
	default:
		Want = ERefState::Cover;
		break;
	}
	EnterState(Want);

	// ---- act ---------------------------------------------------------------------
	switch (State)
	{
	case ERefState::Cover:       TickCover(Me, MC, PuckLoc, DeltaSeconds); break;
	case ERefState::SignalGoal:  TickSignalGoal(Me, MC, DeltaSeconds);     break;
	case ERefState::FetchPuck:   TickFetchPuck(Me, MC, Puck);              break;
	case ERefState::Carry:       TickCarry(Me, MC, Puck, GM);              break;
	case ERefState::SignalReady: TickSignalReady(Me, MC, GM);              break;
	case ERefState::ToSpot:
	default:                     TickToSpot(Me, MC);                       break;
	}
}

void ASnorkelerRefereeController::TickCover(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	const FVector& PuckLoc, float /*DeltaSeconds*/)
{
	// Breath: up at LowBreath, back down at RecoverBreath, tracking the target either way.
	const float Frac = BreathFractionOf(Me);
	if (!bBreathing && Frac <= LowBreath)
	{
		bBreathing = true;
		UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s): breath %.0f%% - surfacing"), *NameOf(Me), *GetRoleName(), Frac * 100.f);
	}
	else if (bBreathing && Frac >= RecoverBreath)
	{
		bBreathing = false;
	}

	// Lead the puck: the triangle is anchored on where the puck will be in CoverLeadSeconds, not
	// where it is. The refs cruise at ~135 cm/s against a puck that averages ~160, so a triangle
	// built on the current puck position was always trailing it (measured: 86 deg smallest gap in
	// open water against the ideal 120). The velocity is estimated here from the last tick.
	FVector PuckVel = FVector::ZeroVector;
	{
		const UWorld* World = GetWorld();
		const double Now = World ? World->GetTimeSeconds() : 0.0;
		if (bHasPrevPuck && Now > PrevPuckTime + 1.0e-4)
		{
			PuckVel = (PuckLoc - PrevPuckLoc) / (Now - PrevPuckTime);
			PuckVel.Z = 0.0;
			PuckVel = PuckVel.GetClampedToMaxSize(400.0);
		}
		PrevPuckLoc = PuckLoc;
		PrevPuckTime = Now;
		bHasPrevPuck = true;
	}
	// Kickoff hold: from the buzzer until somebody plays the puck, stay on the vertex we waited on at
	// the restart (GetSpot IS that vertex, KickoffVertex around the centre spot), just dropped to the
	// bottom. The led, pushed-out cover target used to start moving the moment the buzzer went, while
	// the puck had not been touched - so the triangle the referees restarted in and the one they then
	// swam to looked like two different formations.
	if (bHoldKickoff)
	{
		const APuckActor* Puck = FindPuck();
		if (!bHasKickoffPuck)
		{
			KickoffPuckLoc = PuckLoc;
			bHasKickoffPuck = true;
		}
		const bool bPlayed = !Puck
			|| Puck->GetMotionState() != EPuckMotion::Resting
			|| SnorkelerRefDist2D(PuckLoc, KickoffPuckLoc) > 25.f;
		if (bPlayed)
		{
			bHoldKickoff = false;
			UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s): puck in play - covering"), *NameOf(Me), *GetRoleName());
		}
	}

	FVector Target;
	if (bHoldKickoff)
	{
		Target = GetSpot();
		Target.Z = Me->GetActorLocation().Z;
	}
	else
	{
		const FVector Anchor = PuckLoc + PuckVel * static_cast<double>(CoverLeadSeconds);
		Target = ComputeCoverTarget(Me, Anchor);
	}
	if (bBreathing)
	{
		// Breathe OUTSIDE the play: while up for air the referee is not covering anything, and its
		// triangle vertex sits right where the backs and forwards hold their formation slots (half of
		// all referee-player contacts were a breathing referee being swum through by a surfacing
		// player). Push the vertex BreatheBackOff further out from the puck, still clamped to the pitch.
		FVector Out = Target - PuckLoc;
		Out.Z = 0.0;
		Out = Out.GetSafeNormal();
		if (!Out.IsNearlyZero())
		{
			const FBox Inner = GetBounds(ArenaInset);
			Target += Out * static_cast<double>(BreatheBackOff);
			Target.X = FMath::Clamp(Target.X, Inner.Min.X, Inner.Max.X);
			Target.Y = FMath::Clamp(Target.Y, Inner.Min.Y, Inner.Max.Y);
		}
	}

	// Stay out of the players' way (docs/referees.md "Player avoidance"). One call per tick: the push
	// steers the swim, the nearest distance decides the hard override and the lift off the bottom.
	float Urgency = 0.f;
	float Nearest = SnorkelerRefNoPlayerDist;
	const FVector Avoid = PlayerAvoidance(Me, Urgency, &Nearest);

	// On the bottom (descend held) unless breathing; the surface state ignores a held ascend, and a
	// held descend at the surface is the duck-dive. With a player right on top of us, hold neither and
	// float up instead - a real referee lifts off the tile and lets the play pass underneath - then
	// settle back on the bottom as soon as it is clear.
	// With a player inside the hard clearance the lift is ACTIVE (ascend held), not a passive float:
	// the residual rise is too slow to open 130 cm of depth before a sprinting player arrives.
	const bool bLift = !bBreathing && (Nearest < FMath::Max(0.f, PlayerHardClearance));
	SetVertical(MC, !bBreathing && !bLift, bBreathing || bLift);
	const float D = SwimTowardAvoiding(Me, Target, ArenaInset, true, Avoid, Urgency, Nearest);
	// Face the puck at all times, whichever way the body is swimming.
	LookAt(Me, PuckLoc);

	if (bBreathing)                                        { SetSubState(TEXT("breathe")); }
	else if (Urgency > SnorkelerRefAvoidSubStateUrgency)   { SetSubState(TEXT("avoid")); }
	else if (bHoldKickoff)                                 { SetSubState(TEXT("kickoff")); }
	else if (D > DeadZone)                                 { SetSubState(TEXT("move")); }
	else                                                   { SetSubState(TEXT("hold")); }
}

void ASnorkelerRefereeController::TickSignalGoal(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, float DeltaSeconds)
{
	const ASnorkelerGameMode* GM = GetGameMode();
	const float StopSeconds = GM ? FMath::Max(0.05f, GM->StopSignalSeconds) : 1.5f;
	const float GoalSeconds = GM ? FMath::Max(0.05f, GM->GoalSignalSeconds) : 2.0f;

	// Up, tread upright, face the chief referee's sideline. While surfacing the referee slides
	// sideways out of the goal-mouth traffic (toward the nearer sideline, SignalClearance cm) - a
	// referee that came up exactly where the scrum was got swum through by every player heading
	// back to the wall (214 contact samples per three 150 s games were in this phase alone).
	SetVertical(MC, false, true);
	LookYaw(SnorkelerRefSignalYaw);

	switch (GoalSignalStep)
	{
	case 0:
	{
		SetSubState(TEXT("surfacing"));
		if (!bHasSignalSpot)
		{
			const FBox Arena = GetBounds(0.f);
			const FVector Here = Me->GetActorLocation();
			const double MidY = (Arena.Min.Y + Arena.Max.Y) * 0.5;
			const double Sign = (Here.Y >= MidY) ? 1.0 : -1.0;
			SignalSpot = Here + FVector(0.0, Sign * static_cast<double>(SignalClearance), 0.0);
			bHasSignalSpot = true;
		}
		float Urgency = 0.f;
		float Nearest = SnorkelerRefNoPlayerDist;
		const FVector Avoid = PlayerAvoidance(Me, Urgency, &Nearest);
		const float D = SwimTowardAvoiding(Me, SignalSpot, ArenaInset, false, Avoid, Urgency, Nearest);
		if (Me->GetSwimState() == ESwimState::Surface && (D <= DeadZone || StateTime >= SnorkelerRefSurfaceGiveUpSeconds))
		{
			GoalSignalStep = 1;
			SignalTimer = StopSeconds;
			Me->SetSignal(ESnorkelerSignal::Stop, StopSeconds);
			UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s): STOP signal"), *NameOf(Me), *GetRoleName());
		}
		break;
	}
	case 1:
		HoldStill(Me);
		SetSubState(TEXT("stop"));
		SignalTimer -= DeltaSeconds;
		if (SignalTimer <= 0.f)
		{
			GoalSignalStep = 2;
			SignalTimer = GoalSeconds;
			Me->SetSignal(ESnorkelerSignal::Goal, GoalSeconds);
			UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s): GOAL signal"), *NameOf(Me), *GetRoleName());
		}
		break;
	case 2:
		HoldStill(Me);
		SetSubState(TEXT("goal"));
		SignalTimer -= DeltaSeconds;
		if (SignalTimer <= 0.f)
		{
			GoalSignalStep = 3;
			UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s): goal signal done"), *NameOf(Me), *GetRoleName());
		}
		break;
	default:
		HoldStill(Me);
		SetSubState(TEXT("done"));
		break;
	}
}

void ASnorkelerRefereeController::TickFetchPuck(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, APuckActor* Puck)
{
	if (!Puck)
	{
		SetSubState(TEXT("no-puck"));
		SetVertical(MC, false, false);
		HoldStill(Me);
		return;
	}
	const FVector PuckLoc = Puck->GetActorLocation();

	// A referee out of air surfaces first (the breath component would force it anyway, and the
	// puck is dropped on leaving the bottom); the fetch resumes at RecoverBreath.
	const float Frac = BreathFractionOf(Me);
	if (!bBreathing && Frac <= LowBreath)      { bBreathing = true; }
	else if (bBreathing && Frac >= RecoverBreath) { bBreathing = false; }

	// Weak avoidance only, and no hard override (SnorkelerRefNoPlayerDist): the players are swimming
	// back to their walls across the whole pitch during PuckReturn and the puck has to reach the centre
	// spot regardless, so the referee only leans around them. The dead-ball timings are unchanged.
	float Urgency = 0.f;
	const FVector Avoid = PlayerAvoidance(Me, Urgency);
	const float SoftUrgency = Urgency * SnorkelerRefCarryAvoidWeight;

	if (bBreathing)
	{
		SetSubState(TEXT("breathe"));
		SetVertical(MC, false, true);
		SwimTowardAvoiding(Me, PuckLoc, WallClearance, false, Avoid, SoftUrgency, SnorkelerRefNoPlayerDist);
		LookAt(Me, PuckLoc);
		return;
	}

	// Dive onto it and swim along the bottom; the pawn's own pick-up (UpdatePuckInteraction) takes
	// it once the body is inside ArmReach at the bottom - a referee is allowed to in PuckReturn.
	SetVertical(MC, true, false);
	SwimTowardAvoiding(Me, PuckLoc, WallClearance, true, Avoid, SoftUrgency, SnorkelerRefNoPlayerDist);
	LookAt(Me, PuckLoc);
	SetSubState(Me->GetSwimState() == ESwimState::Underwater ? TEXT("approach") : TEXT("dive"));
}

void ASnorkelerRefereeController::TickCarry(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	APuckActor* Puck, ASnorkelerGameMode* GM)
{
	FVector Centre(2500.0, 1250.0, -300.0);
	float PlaceRadius = 40.f;
	if (GM)
	{
		Centre = GM->GetCentreSpot();
		PlaceRadius = FMath::Max(1.f, GM->PuckPlaceRadius);
	}
	const FVector MyLoc = Me->GetActorLocation();
	const FVector PuckLoc = Puck ? Puck->GetActorLocation() : Me->GetStickPoint();

	// Stay on the bottom, or the puck is dropped where it is.
	SetVertical(MC, true, false);
	LookAt(Me, Centre);

	// Drop it on the spot as soon as it is inside PuckPlaceRadius. The carried puck rides ahead of
	// the capsule (RefereeCarryOffset), so the BODY is steered at the point that puts the puck on the
	// centre; the second test catches a puck lagging its stick point once the body has arrived.
	const float PuckDist = SnorkelerRefDist2D(PuckLoc, Centre);
	FVector Approach = Centre - MyLoc;
	Approach.Z = 0.0;
	Approach = Approach.GetSafeNormal();
	if (Approach.IsNearlyZero()) { Approach = Me->GetActorForwardVector().GetSafeNormal2D(); }
	if (Approach.IsNearlyZero()) { Approach = FVector::ForwardVector; }
	const FVector BodyTarget = Centre - Approach * static_cast<double>(FMath::Max(0.f, Me->RefereeCarryOffset));
	const float BodyDist = SnorkelerRefDist2D(MyLoc, BodyTarget);

	if (PuckDist <= PlaceRadius || (BodyDist <= DeadZone && PuckDist <= PlaceRadius * 2.f))
	{
		SetSubState(TEXT("place"));
		HoldStill(Me);
		if (GM) { GM->PlacePuckAtCentre(); }
		else if (Puck) { Puck->ResetTo(Centre); }
		UE_LOG(LogSnorkeler, Log, TEXT("[Ref] %s (%s): puck placed (%.0f cm off the spot)"),
			*NameOf(Me), *GetRoleName(), PuckDist);
		return;
	}

	// A finer dead zone than the cover triangle needs: the puck has to land inside 40 cm. Weak
	// avoidance, no hard override - the carry must reach the centre spot (see TickFetchPuck).
	float Urgency = 0.f;
	const FVector Avoid = PlayerAvoidance(Me, Urgency);
	SwimTowardAvoiding(Me, BodyTarget, WallClearance, false, Avoid, Urgency * SnorkelerRefCarryAvoidWeight,
		SnorkelerRefNoPlayerDist, FMath::Min(DeadZone, 20.f));
	SetSubState(TEXT("carry"));
}

bool ASnorkelerRefereeController::MoveToSpot(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, bool bAvoidPlayers)
{
	// Referees wait at the SURFACE on their spots (the READY signal is given there), so the whole
	// leg is a surface swim: ascend held, face the way we are going, then face the centre spot. On the
	// way there (ToSpot) the referee gives way to the players swimming back to their own walls; once it
	// is signalling (SignalReady) it stands still and the avoidance is off.
	const FVector Spot = GetSpot();
	SetVertical(MC, false, true);
	float D = 0.f;
	if (bAvoidPlayers)
	{
		float Urgency = 0.f;
		float Nearest = SnorkelerRefNoPlayerDist;
		const FVector Avoid = PlayerAvoidance(Me, Urgency, &Nearest);
		D = SwimTowardAvoiding(Me, Spot, WallClearance, true, Avoid, Urgency, Nearest);
	}
	else
	{
		D = SwimToward(Me, Spot, WallClearance, true);
	}
	if (D > DeadZone)
	{
		LookAt(Me, Spot);
		return false;
	}
	const ASnorkelerGameMode* GM = GetGameMode();
	LookAt(Me, GM ? GM->GetCentreSpot() : FVector(2500.0, 1250.0, -300.0));
	return true;
}

void ASnorkelerRefereeController::TickToSpot(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC)
{
	SetSubState(MoveToSpot(Me, MC, /*bAvoidPlayers=*/true) ? TEXT("hold") : TEXT("swim"));
}

void ASnorkelerRefereeController::TickSignalReady(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, ASnorkelerGameMode* GM)
{
	// Hold the spot (still swimming there if the timeout caught us short) with one arm up. The game
	// mode raises the arm itself on entering Ready; this only covers a referee that was not told.
	MoveToSpot(Me, MC, /*bAvoidPlayers=*/false);
	if (!bReadySignalled)
	{
		bReadySignalled = true;
		if (Me->GetSignal() != ESnorkelerSignal::Ready)
		{
			Me->SetSignal(ESnorkelerSignal::Ready, GM ? FMath::Max(0.05f, GM->ReadySignalSeconds) : 1.5f);
		}
	}
	SetSubState(TEXT("ready"));
}
