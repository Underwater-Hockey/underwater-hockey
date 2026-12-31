#include "SnorkelerAIController.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerGameMode.h"
#include "PuckActor.h"
#include "BreathComponent.h"
// The formation tables live in their own header now, so the coach-mode subsystem can read the same
// rows; the data itself is still file-static below.
#include "SnorkelerAiFormationTable.h"
// Coach mode (docs/coach_mode.md "Part 1 runtime"): the play runtime this file asks for a scripted
// action once per tick. Everything about it is null-safe - with no play loaded the subsystem hands
// back nothing and the tree below runs exactly as it always did.
#include "UwhPlaybookSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	/** Minimum time a chosen evasive carrying heading is held before another can replace it. */
	constexpr float CarryHeadingHoldSeconds = 0.7f;
	/** How far the carrier's capsule centre rides off the kerb in a wall drive (cm): capsule radius
	    38 plus a little water, so the shoulder is on the wall and the puck beside it. */
	constexpr float WallHugBodyDistance = 62.f;
	/** How long a swing played at a receiver stays "pending" while the puck is in flight. Beyond this
	    the receiver forgets about it and plays the puck normally, so a swing that never arrived cannot
	    make him carry sideways ten seconds later. */
	constexpr float SwingPassWindowSeconds = 2.f;
	/** In the Steal approach, once the body is this close (cm) to the spot that puts the blade on
	    the puck, the AI stops pushing and lets the last few centimetres happen. (A plain constant
	    rather than a UPROPERTY so it can be tuned under Live Coding.) */
	constexpr float StealHoldDistance = 20.f;

	/** Candidate carry headings, in degrees off the direction to the goal I am attacking.
	    Index 0 is "straight at it"; the last entry is the full 180 shield, which puts my body
	    between the opponent and the puck. With opponents on BOTH sides the exposure term shows the
	    shield is still exposed - which is the classic two-man press, and the intended behaviour. */
	constexpr int32 NumCarryHeadings = 8;
	constexpr float CarryHeadingAngles[NumCarryHeadings] =
	{
		0.f, -35.f, 35.f, -70.f, 70.f, -110.f, 110.f, 180.f
	};

	/** Spelled out rather than using the engine's PI macro: the wander phases are the only place
	    this file needs it, and a local constant cannot be shadowed by a header. */
	constexpr float TwoPi = 6.28318530718f;

	/** One swimmer in a ranking (chase / press claim, or a role group). Sorting an array of THESE
	    rather than an array of pointers is deliberate: TArray<T*>::Sort dereferences through
	    TDereferenceWrapper and hands the predicate T&, which is easy to get wrong. */
	struct FSnorkelerRank
	{
		ASnorkelerCharacter* Who = nullptr;
		FString Name;
		float Cost = 0.f;
	};

	/** Cheaper than FVector::Dist2D when both points are already known to be finite; kept for
	    readability at the call sites below. */
	FORCEINLINE float Dist2Df(const FVector& A, const FVector& B)
	{
		return static_cast<float>(FVector::Dist2D(A, B));
	}

	/** Where a screening swimmer stands off the man being screened, on the line to the point being
	    protected (cm). A play's "screen" verb is the only caller. */
	constexpr float SnorkelerAiScreenStandDistance = 120.f;

	/** Does this resolved play action want the swimmer on the BOTTOM? The early-surface team rule
	    reads it: a bot the coach has sent to the tile must not nip up for a top-up half way there,
	    any more than the man on the puck may (docs/coach_mode.md "Part 1 runtime"). A genuinely empty
	    chest still overrides everything - that branch is untouched. */
	/** True when the play is driving this bot's depth and the tree's own early top-up must not cut in.
	    A `surface` verb or `depth: "surface"` counts: the play put the swimmer up on purpose, and
	    letting the breath rule take over there sent it drifting off station over the puck. */
	bool SnorkelerAiScriptOwnsDepth(const FUwhResolvedAction& Action)
	{
		if (Action.Depth == EUwhPlayDepth::Surface) { return true; }
		if (Action.Verb == EUwhPlayVerb::Surface) { return true; }
		switch (Action.Verb)
		{
		case EUwhPlayVerb::GoTo:
		case EUwhPlayVerb::Hold:
			// These two are only "down" jobs when the play said so.
			return Action.Depth == EUwhPlayDepth::Bottom;
		case EUwhPlayVerb::CarryTo:
		case EUwhPlayVerb::Press:
		case EUwhPlayVerb::Steal:
		case EUwhPlayVerb::ChasePuck:
		case EUwhPlayVerb::Screen:
		case EUwhPlayVerb::StayDown:
		case EUwhPlayVerb::Dive:
		case EUwhPlayVerb::Shoot:
		case EUwhPlayVerb::PassTo:
		case EUwhPlayVerb::Dump:
			return true;
		default:
			return false;
		}
	}

	/** The puck as it was at the start of this engine frame: carrier and location, cached on
	    GFrameCounter so every bot in a frame decides from the same picture whatever order they tick in.
	    Refreshed by the first bot to ask each frame. */
	struct FSnorkelerAiPuckFrame
	{
		uint64 Frame = 0;
		TWeakObjectPtr<APuckActor> Puck;
		TWeakObjectPtr<ASnorkelerCharacter> Carrier;
		FVector Location = FVector::ZeroVector;
		bool bValid = false;
	};
	FSnorkelerAiPuckFrame GSnorkelerAiPuckFrame;

	void SnorkelerAiRefreshPuckFrame(APuckActor* Puck)
	{
		if (GSnorkelerAiPuckFrame.Frame == GFrameCounter && GSnorkelerAiPuckFrame.Puck.Get() == Puck) { return; }
		GSnorkelerAiPuckFrame.Frame = GFrameCounter;
		GSnorkelerAiPuckFrame.Puck = Puck;
		GSnorkelerAiPuckFrame.Carrier = Puck ? Puck->GetCarrier() : nullptr;
		GSnorkelerAiPuckFrame.Location = Puck ? Puck->GetActorLocation() : FVector::ZeroVector;
		GSnorkelerAiPuckFrame.bValid = (Puck != nullptr);
	}

	ASnorkelerCharacter* SnorkelerAiFrameCarrier(APuckActor* Puck)
	{
		SnorkelerAiRefreshPuckFrame(Puck);
		return GSnorkelerAiPuckFrame.Carrier.Get();
	}

	bool SnorkelerAiFrameHasPuckLoc(APuckActor* Puck)
	{
		SnorkelerAiRefreshPuckFrame(Puck);
		return GSnorkelerAiPuckFrame.bValid;
	}

	FVector SnorkelerAiFramePuckLoc(APuckActor* Puck)
	{
		SnorkelerAiRefreshPuckFrame(Puck);
		return GSnorkelerAiPuckFrame.Location;
	}

	/** Smallest angle (deg) between two horizontal unit vectors. */
	float SnorkelerAiAngleBetween2D(const FVector& A, const FVector& B)
	{
		const FVector U = A.GetSafeNormal2D();
		const FVector V = B.GetSafeNormal2D();
		if (U.IsNearlyZero() || V.IsNearlyZero()) { return 180.f; }
		const double Dot = FMath::Clamp(FVector::DotProduct(U, V), -1.0, 1.0);
		return FMath::RadiansToDegrees(static_cast<float>(FMath::Acos(Dot)));
	}
}

// ===========================================================================
// H. The formation tables.
//
// Every slot is a pair (Ahead, Side) in the PLAY FRAME:
//   Ahead - centimetres along A, the unit attack direction (+ = toward the goal we attack);
//   Side  - centimetres along S, the unit vector from the puck toward the side wall it is
//           NEAREST ("the strong side"), so + is the wall side and - is the open water.
// Because the frame is anchored on the strong side, every table mirrors by itself when play
// switches walls, which is exactly how the wiki phrases 3-3 ("play on the left mirrors").
// The R* positions are therefore the strong-side players and the L* the weak-side ones.
//
// The row types moved to SnorkelerAiFormationTable.h so the coach-mode subsystem can read them; the
// data stays here and stays file-static. The two lookups are external on purpose (the subsystem
// calls them), so they sit OUTSIDE the anonymous namespace above - the names are distinctive because
// UBT unity-builds the module (see the note in SnorkelerHUD.cpp).
// ===========================================================================

// Declared in formation order: offensive-leaning players first, then defensive. Bots take these
// in order by their index inside the team, so the first entry is the one a human occupies.
static const FSnorkelerAiFormationDef SnorkelerAiFormationTable[] =
{
	// ---- 3-3: LF, CF, RF | LB, CB, RB -------------------------------------
	// Play on the strong side: the centre and strong-side forwards drop together ahead of the
	// puck to take passes from the backs; the weak-side forward sits off the wall for a wall
	// pass or to support the weak-side back. The strong-side and centre backs cycle so one of
	// them is always down; the weak-side back stays deep for the deep swing.
	{
		EUwhFormation::F_3_3, 6,
		{
			{ EUwhPosition::LF, EUwhPositionClass::Forward, { 300.f, -300.f }, { 250.f, -350.f }, { 250.f, -300.f }, false, false, true  },
			{ EUwhPosition::CF, EUwhPositionClass::Forward, { 450.f,    0.f }, { 420.f,   80.f }, { 350.f,    0.f }, false, false, false },
			{ EUwhPosition::RF, EUwhPositionClass::Forward, { 350.f,  250.f }, { 300.f,  280.f }, { 300.f,  250.f }, false, false, false },
			{ EUwhPosition::LB, EUwhPositionClass::Back,    {-400.f, -250.f }, {-350.f, -280.f }, {-400.f, -250.f }, false, true,  false },
			{ EUwhPosition::CB, EUwhPositionClass::Back,    {-350.f,    0.f }, {-300.f,    0.f }, {-320.f,    0.f }, true,  false, false },
			{ EUwhPosition::RB, EUwhPositionClass::Back,    {-250.f,  250.f }, {-250.f,  250.f }, {-250.f,  220.f }, true,  false, false },
		}
	},
	// ---- 2-3-1: LF, RF | LW, C, RW | FB -----------------------------------
	// Forwards stay ahead of the puck to receive and advance and pinch 2-on-1; the strong-side
	// wing drives the puck from behind it; the weak-side wing waits for the swing; the centre
	// distributes from the middle; the full back is the stopper and starts the deep swings.
	{
		EUwhFormation::F_2_3_1, 6,
		{
			{ EUwhPosition::LF, EUwhPositionClass::Forward,  { 350.f, -280.f }, { 320.f, -320.f }, { 300.f, -260.f }, false, false, false },
			{ EUwhPosition::RF, EUwhPositionClass::Forward,  { 400.f,  250.f }, { 350.f,  280.f }, { 330.f,  220.f }, false, false, false },
			{ EUwhPosition::LW, EUwhPositionClass::Wing,     {   0.f, -350.f }, { -60.f, -380.f }, {   0.f, -320.f }, false, false, true  },
			{ EUwhPosition::C,  EUwhPositionClass::Centre,   {-150.f,    0.f }, {-180.f,    0.f }, {-180.f,    0.f }, false, false, false },
			{ EUwhPosition::RW, EUwhPositionClass::Wing,     { -50.f,  300.f }, { -80.f,  320.f }, { -50.f,  280.f }, true,  false, false },
			{ EUwhPosition::FB, EUwhPositionClass::FullBack, {-500.f,    0.f }, {-450.f,  -60.f }, {-500.f,    0.f }, false, true,  false },
		}
	},
	// ---- 3-2-1: LF, CF, RF | LW, RW | FB ----------------------------------
	{
		EUwhFormation::F_3_2_1, 6,
		{
			{ EUwhPosition::LF, EUwhPositionClass::Forward,  { 320.f, -300.f }, { 280.f, -330.f }, { 260.f, -280.f }, false, false, false },
			{ EUwhPosition::CF, EUwhPositionClass::Forward,  { 450.f,    0.f }, { 420.f,   60.f }, { 350.f,    0.f }, false, false, false },
			{ EUwhPosition::RF, EUwhPositionClass::Forward,  { 350.f,  250.f }, { 320.f,  280.f }, { 300.f,  240.f }, false, false, false },
			{ EUwhPosition::LW, EUwhPositionClass::Wing,     { -30.f, -330.f }, { -80.f, -350.f }, { -30.f, -300.f }, false, false, true  },
			{ EUwhPosition::RW, EUwhPositionClass::Wing,     { -80.f,  280.f }, {-100.f,  300.f }, { -80.f,  250.f }, true,  false, false },
			{ EUwhPosition::FB, EUwhPositionClass::FullBack, {-480.f,    0.f }, {-430.f,  -60.f }, {-480.f,    0.f }, false, true,  false },
		}
	},
	// ---- 3-1-2: LF, CF, RF | C | LB, RB -----------------------------------
	{
		EUwhFormation::F_3_1_2, 6,
		{
			{ EUwhPosition::LF, EUwhPositionClass::Forward, { 320.f, -300.f }, { 280.f, -330.f }, { 260.f, -280.f }, false, false, false },
			{ EUwhPosition::CF, EUwhPositionClass::Forward, { 450.f,    0.f }, { 420.f,   60.f }, { 350.f,    0.f }, false, false, false },
			{ EUwhPosition::RF, EUwhPositionClass::Forward, { 350.f,  250.f }, { 320.f,  280.f }, { 300.f,  240.f }, false, false, false },
			{ EUwhPosition::C,  EUwhPositionClass::Centre,  {-120.f,    0.f }, {-150.f,   40.f }, {-150.f,    0.f }, false, false, false },
			{ EUwhPosition::LB, EUwhPositionClass::Back,    {-400.f, -260.f }, {-360.f, -290.f }, {-400.f, -250.f }, false, true,  true  },
			{ EUwhPosition::RB, EUwhPositionClass::Back,    {-330.f,  240.f }, {-300.f,  260.f }, {-300.f,  220.f }, true,  false, false },
		}
	},
	// ---- 2-2-2: LF, RF | LW, RW | LB, RB ----------------------------------
	{
		EUwhFormation::F_2_2_2, 6,
		{
			{ EUwhPosition::LF, EUwhPositionClass::Forward, { 340.f, -280.f }, { 300.f, -320.f }, { 280.f, -260.f }, false, false, false },
			{ EUwhPosition::RF, EUwhPositionClass::Forward, { 380.f,  240.f }, { 350.f,  270.f }, { 320.f,  230.f }, false, false, false },
			{ EUwhPosition::LW, EUwhPositionClass::Wing,    { -20.f, -330.f }, { -70.f, -350.f }, { -20.f, -300.f }, false, false, true  },
			{ EUwhPosition::RW, EUwhPositionClass::Wing,    { -60.f,  300.f }, { -90.f,  320.f }, { -60.f,  270.f }, true,  false, false },
			{ EUwhPosition::LB, EUwhPositionClass::Back,    {-420.f, -240.f }, {-380.f, -270.f }, {-420.f, -230.f }, false, true,  false },
			{ EUwhPosition::RB, EUwhPositionClass::Back,    {-350.f,  220.f }, {-320.f,  240.f }, {-330.f,  200.f }, true,  false, false },
		}
	},
};

static constexpr int32 SnorkelerAiFormationCount = UE_ARRAY_COUNT(SnorkelerAiFormationTable);

const FSnorkelerAiFormationDef& SnorkelerAiGetFormation(EUwhFormation Formation)
{
	for (int32 i = 0; i < SnorkelerAiFormationCount; ++i)
	{
		if (SnorkelerAiFormationTable[i].Formation == Formation) { return SnorkelerAiFormationTable[i]; }
	}
	return SnorkelerAiFormationTable[0];
}

const FSnorkelerAiPositionDef* SnorkelerAiFindPosition(EUwhFormation Formation, EUwhPosition Position)
{
	const FSnorkelerAiFormationDef& Def = SnorkelerAiGetFormation(Formation);
	for (int32 i = 0; i < Def.Count && i < 6; ++i)
	{
		if (Def.Positions[i].Position == Position) { return &Def.Positions[i]; }
	}
	return nullptr;
}

ASnorkelerAIController::ASnorkelerAIController(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = true;

	// This controller aims its own control rotation every tick, because the pawn reads the
	// controller's yaw when it bumps the puck (ASnorkelerCharacter::GetStickPushDirection). Left at
	// its default, AAIController would overwrite that with the pawn's own facing, which lags the
	// heading by the body-yaw rate and would send shots off target.
	bSetControlRotationFromPawnOrientation = false;
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
void ASnorkelerAIController::SyncCourtBoundsFromGameMode()
{
	const UWorld* World = GetWorld();
	const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	if (!GM) { return; }
	const UwhCourt::CourtGeometry& G = GM->GetCourtGeometry();
	CourtMinX = static_cast<float>(G.court.min.x);
	CourtMaxX = static_cast<float>(G.court.max.x);
	CourtMinY = static_cast<float>(G.court.min.y);
	CourtMaxY = static_cast<float>(G.court.max.y);
	WestGoalX = static_cast<float>(G.west_goal_x);
	EastGoalX = static_cast<float>(G.east_goal_x);
	GoalY     = static_cast<float>(G.goal_y);
}

void ASnorkelerAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	SyncCourtBoundsFromGameMode();

	Swimmer = Cast<ASnorkelerCharacter>(InPawn);
	SeedRandom(InPawn);
	// Roles are dealt from the bot's rank inside its own team. The roster may still be filling up at
	// possession time (the game mode spawns bots one at a time), so this is re-derived in Tick
	// whenever the team size changes - see AssignRole.
	AssignRole(Swimmer.Get());
	// H. the position layer deals the match position from the same roster (and re-derives AiRole from
	// its class); like the role it is re-derived in Tick while the line-up is still being spawned.
	AssignPosition(Swimmer.Get());
	ResetAiState();
	if (InPawn)
	{
		// Start looking the way the pawn was spawned facing (down the pool at the centre).
		SetControlRotation(FRotator(0.f, static_cast<float>(InPawn->GetActorRotation().Yaw), 0.f));
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] Possessed %s"), InPawn ? *InPawn->GetName() : TEXT("nothing"));
}

void ASnorkelerAIController::OnUnPossess()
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

void ASnorkelerAIController::ResetAiState()
{
	State = EUwhAiState::Idle;
	SubState.Reset();
	StateTime = 0.f;
	StealTimer = 0.f;
	ShootTimer = 0.f;
	StuckTimer = 0.f;
	RecoverTimer = 0.f;
	bBreathRecovering = false;
	CachedPuck = nullptr;
	CarryHeadingAge = 0.f;

	// G. roles / formation.
	bIsChaser = false;
	bIsDoubleChaser = false;
	bIsPresser = false;
	bWasOnPuck = false;
	FormationMembers.Reset();
	CurrentSlot = FVector::ZeroVector;
	CurrentSlotName.Reset();
	bHasSlot = false;
	TickTeammatesDown = 0;
	TickPuckLoc = FVector::ZeroVector;
	bTickHasPuck = false;

	// Tactical state.
	ReactionTimer = 0.f;
	bHasHeldSteer = false;
	HeldSteerTarget = FVector::ZeroVector;
	HeldInputScale = 1.f;
	bHeldSprint = false;
	bHeldDescend = false;
	bHeldAscend = false;
	CarryHeadingIndex = 0;
	Teammates.Reset();
	Opponents.Reset();
	LastCarrier = nullptr;
	bHadCarrier = false;
	PuckVelocity = FVector::ZeroVector;
	LastPuckLoc = FVector::ZeroVector;
	bHasLastPuckLoc = false;
	bLoggedStayDown = false;
	bLoggedHolding = false;
	bTickPassiveTeam = false;
	TickCoachAvoid = 0;

	// H. strategy.
	bInWallDrive = false;
	WallDriveTimer = 0.f;
	WallDriveStartAlong = 0.f;
	SwingCarryTimer = 0.f;
	bSwingPending = false;
	SwingPendingTimer = 0.f;
	bSwingWasDeep = false;
	SwingCarryDir = FVector::ZeroVector;
	bLoggedWallDrive = false;
	TickHolder = nullptr;
	bTickPuckLoose = false;
	TickStrongSide = FVector(0.0, 1.0, 0.0);
	TickWallDist = 1.0e9f;
	bTickOwnCorner = false;
	bTickTheirCorner = false;
	TickCorner = FVector::ZeroVector;
	TickThird = EUwhThird::Centre;
	bTickWallStacked = false;

	// A restart (kickoff or a goal reset) is an event like any other: nobody moves on the whistle.
	TriggerReaction(Swimmer.Get(), TEXT("restart"));
}

void ASnorkelerAIController::BeginReturnToWall()
{
	// Whatever the bot was doing is over: no held steering to re-issue, no reaction in flight, no
	// sprint. The ReturnToWall behaviour itself runs off the game mode's phase from the next tick.
	ReactionTimer = 0.f;
	bHasHeldSteer = false;
	bHeldSprint = false;
	if (ASnorkelerCharacter* Me = Swimmer.Get())
	{
		if (USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement()) { MC->bSprinting = false; }
	}
	EnterState(EUwhAiState::ReturnToWall);
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: dead ball - returning to the wall"), *NameOf(Swimmer.Get()));
}

void ASnorkelerAIController::OnBuzzer()
{
	// The kickoff: exactly the opening state a teleported restart gets (timers, claims, slots and the
	// tactical hold all cleared, and a fresh "restart" reaction delay sampled), minus the teleport -
	// the bot swam back to its wall itself. ResetAiState never moves the pawn, so it IS that part.
	ResetAiState();
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: buzzer - play"), *NameOf(Swimmer.Get()));
}

FString ASnorkelerAIController::StateToString(EUwhAiState S)
{
	switch (S)
	{
	case EUwhAiState::BreatheUp:  return TEXT("BreatheUp");
	case EUwhAiState::ChasePuck:  return TEXT("ChasePuck");
	case EUwhAiState::Steal:      return TEXT("Steal");
	case EUwhAiState::AttackGoal: return TEXT("AttackGoal");
	case EUwhAiState::Recover:    return TEXT("Recover");
	case EUwhAiState::Position:   return TEXT("Position");
	case EUwhAiState::ReturnToWall: return TEXT("ReturnToWall");
	case EUwhAiState::Bench:      return TEXT("Bench");
	case EUwhAiState::Scripted:   return TEXT("Scripted");
	case EUwhAiState::Idle:
	default:                      return TEXT("Idle");
	}
}

FString ASnorkelerAIController::RoleToString(EUwhAiRole R)
{
	return (R == EUwhAiRole::Back) ? TEXT("Back") : TEXT("Forward");
}

FString ASnorkelerAIController::GetAiStateName() const
{
	return StateToString(State);
}

FString ASnorkelerAIController::GetRoleName() const
{
	return RoleToString(AiRole);
}

FString ASnorkelerAIController::GetAiDetail() const
{
	if (SubState.IsEmpty())
	{
		return StateToString(State);
	}
	return FString::Printf(TEXT("%s(%s)"), *StateToString(State), *SubState);
}

void ASnorkelerAIController::EnterState(EUwhAiState NewState)
{
	if (NewState == State) { return; }
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s (%s/%s) %s -> %s"), *NameOf(Swimmer.Get()),
		UwhPositionName(AssignedPosition), *RoleToString(AiRole),
		*StateToString(State), *StateToString(NewState));
	State = NewState;
	StateTime = 0.f;
	SubState.Reset();
	if (NewState != EUwhAiState::Position)
	{
		// The held slot belongs to the Position state; coming back to it re-picks one from scratch.
		bHasSlot = false;
		CurrentSlotName.Reset();
	}
}

void ASnorkelerAIController::SetSubState(const FString& NewSub)
{
	if (SubState == NewSub) { return; }
	SubState = NewSub;
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s now %s"), *NameOf(Swimmer.Get()), *GetAiDetail());
}

// ---------------------------------------------------------------------------
// A. Reaction randomness
// ---------------------------------------------------------------------------
namespace
{
	/** The run seed, while one is pinned; see ASnorkelerAIController::SetDeterministicSeed. */
	int32 GSnorkelerRunSeed = 0;
	bool bGSnorkelerHasRunSeed = false;
}

void ASnorkelerAIController::SetDeterministicSeed(int32 Seed, UWorld* World)
{
	GSnorkelerRunSeed = Seed;
	bGSnorkelerHasRunSeed = true;
	// Anything already possessed was seeded under the old rule, so give it the new one now.
	if (World)
	{
		for (TActorIterator<ASnorkelerAIController> It(World); It; ++It)
		{
			ASnorkelerAIController* AI = *It;
			if (IsValid(AI)) { AI->SeedRandom(AI->GetPawn()); }
		}
	}
}

void ASnorkelerAIController::ClearDeterministicSeed()
{
	bGSnorkelerHasRunSeed = false;
}

void ASnorkelerAIController::SeedRandom(const APawn* ForPawn)
{
	// The profile name ("Bot-White-3"), not the actor name: the engine numbers actors per spawn, so
	// hashing that gave every re-spawned line-up fresh reaction delays.
	uint32 H = ForPawn ? GetTypeHash(NameOf(Cast<ASnorkelerCharacter>(ForPawn))) : 0u;
	if (bGSnorkelerHasRunSeed)
	{
		// A run seed is pinned (the sim harness, or coach mode's demo profile): the stream is a pure
		// function of (seed, profile name). It deliberately does NOT touch the engine's global
		// generator, because in the warm -SimServe process that generator carries the draws of every
		// run before this one, and mixing it in was what made the same spec score differently from
		// one batch to the next (_findings/_reproducibility.md).
		H = HashCombine(H, GetTypeHash(GSnorkelerRunSeed));
	}
	else
	{
		// Normal play: a draw from the engine's global generator, which is seeded from the clock at
		// start-up, so two sessions of the same match do not play out identically.
		H ^= static_cast<uint32>(FMath::Rand()) * 40503u;
	}

	Rng.Initialize(static_cast<int32>(H & 0x7fffffffu));
	bRngSeeded = true;

	NoisePhaseA = Rng.FRandRange(0.f, TwoPi);
	NoisePhaseB = Rng.FRandRange(0.f, TwoPi);
	NoiseRateB  = Rng.FRandRange(1.4f, 2.3f);
	bSupportLeft = (Rng.FRand() < 0.5f);
}

void ASnorkelerAIController::TriggerReaction(const ASnorkelerCharacter* Me, const TCHAR* Why)
{
	if (!bRngSeeded) { SeedRandom(GetPawn()); }

	float Lo = ReactionMinFallback;
	float Hi = ReactionMaxFallback;
	if (Me)
	{
		const FSnorkelerSkills& S = Me->GetSkills();
		if (S.ReactionMin >= 0.f && S.ReactionMax > 0.f && S.ReactionMax >= S.ReactionMin)
		{
			Lo = S.ReactionMin;
			Hi = S.ReactionMax;
		}
	}
	Lo = FMath::Max(0.f, Lo);
	Hi = FMath::Max(Lo, Hi);

	const float Delay = (Hi <= 0.f) ? 0.f : Rng.FRandRange(Lo, Hi);
	// Never shorten a delay already running: a second event during one does not make the bot faster.
	ReactionTimer = FMath::Max(ReactionTimer, Delay);
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: %s - reacting in %.2f s"), *NameOf(Me), Why, ReactionTimer);
}

// ---------------------------------------------------------------------------
// B. Team awareness
// ---------------------------------------------------------------------------
void ASnorkelerAIController::GatherTeam(ASnorkelerCharacter* Me)
{
	Teammates.Reset();
	Opponents.Reset();
	if (!Me) { return; }

	const EUwhTeam MyTeam = Me->GetTeam();
	UWorld* World = GetWorld();
	ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;

	if (GM)
	{
		// GetTeamPlayers returns every live swimmer on that side, the human included.
		for (ASnorkelerCharacter* C : GM->GetTeamPlayers(MyTeam))
		{
			if (IsValid(C) && C != Me) { Teammates.Add(C); }
		}
		for (ASnorkelerCharacter* C : GM->GetTeamPlayers(UwhOtherTeam(MyTeam)))
		{
			if (IsValid(C)) { Opponents.Add(C); }
		}
		return;
	}

	// No ASnorkelerGameMode (a test map, or a different mode): read the level directly.
	if (!World) { return; }
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		ASnorkelerCharacter* C = *It;
		if (!IsValid(C) || C == Me) { continue; }
		if (C->GetTeam() == MyTeam) { Teammates.Add(C); }
		else                        { Opponents.Add(C); }
	}
}

bool ASnorkelerAIController::IsDown(const ASnorkelerCharacter* C)
{
	return C != nullptr && C->GetSwimState() == ESwimState::Underwater;
}

bool ASnorkelerAIController::IsDownOrDiving(const ASnorkelerCharacter* C)
{
	if (!C) { return false; }
	if (C->GetSwimState() == ESwimState::Underwater) { return true; }
	if (const USnorkelerMovementComponent* MC = C->GetSnorkelerMovement())
	{
		return MC->bDiving || MC->bDescendHeld;
	}
	return false;
}

FString ASnorkelerAIController::NameOf(const ASnorkelerCharacter* C)
{
	if (!C) { return TEXT("nobody"); }
	const FString& N = C->GetSkills().Name;
	return N.IsEmpty() ? C->GetName() : N;
}

float ASnorkelerAIController::BreathFractionOf(const ASnorkelerCharacter* C)
{
	if (!C) { return 1.f; }
	if (const UBreathComponent* B = C->GetBreath())
	{
		return B->GetBreathFraction();
	}
	return 1.f;
}

int32 ASnorkelerAIController::CountTeammatesDown() const
{
	int32 N = 0;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
	{
		if (IsDown(W.Get())) { ++N; }
	}
	return N;
}

int32 ASnorkelerAIController::CountTeammatesStayingDown() const
{
	int32 N = 0;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
	{
		const ASnorkelerCharacter* Mate = W.Get();
		if (!IsDown(Mate)) { continue; }
		const ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(Mate->GetController());
		if (AI && AI->IsRecoveringBreath()) { continue; }
		++N;
	}
	return N;
}

ASnorkelerCharacter* ASnorkelerAIController::FindNearestThreat(const FVector& PuckLoc, float& OutDist) const
{
	OutDist = 0.f;
	ASnorkelerCharacter* Best = nullptr;
	float BestDist = TNumericLimits<float>::Max();

	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Opponents)
	{
		ASnorkelerCharacter* O = W.Get();
		if (!O) { continue; }

		const float BladeDist = static_cast<float>(FVector::Dist2D(O->GetStickPoint(), PuckLoc));
		bool bThreat = (BladeDist <= ThreatRadius);
		if (!bThreat)
		{
			FVector ToPuck = PuckLoc - O->GetActorLocation();
			ToPuck.Z = 0.0;
			const float BodyDist = static_cast<float>(ToPuck.Size());
			if (BodyDist <= ThreatRadius + ThreatBodyMargin)
			{
				FVector V = O->GetVelocity();
				V.Z = 0.0;
				bThreat = (FVector::DotProduct(V, ToPuck) > 0.0);   // closing on the puck
			}
		}

		if (bThreat && BladeDist < BestDist)
		{
			BestDist = BladeDist;
			Best = O;
		}
	}

	if (Best) { OutDist = BestDist; }
	return Best;
}

FVector ASnorkelerAIController::PredictOpponentBlade(const ASnorkelerCharacter* Opp, const FVector& Toward, float T) const
{
	if (!Opp) { return Toward; }

	const FVector Blade = Opp->GetStickPoint();
	FVector Dir = Toward - Opp->GetActorLocation();
	Dir.Z = 0.0;
	Dir = Dir.GetSafeNormal();
	if (Dir.IsNearlyZero()) { return Blade; }

	// Assume they swim at whatever they are doing now, but never slower than OpponentClosingMinSpeed.
	const float Speed = FMath::Max(static_cast<float>(Opp->GetVelocity().Size2D()), OpponentClosingMinSpeed);
	return Blade + Dir * static_cast<double>(Speed * FMath::Max(0.f, T));
}

// ---------------------------------------------------------------------------
// C. Threat-aware carrying
// ---------------------------------------------------------------------------
int32 ASnorkelerAIController::ScoreCarryHeadings(const ASnorkelerCharacter* Me, const FVector& PuckLoc,
	const FVector& GoalDir, float MySpeed, int32 CurrentIndex) const
{
	if (!Me) { return 0; }

	const FVector Body = Me->GetActorLocation();
	const float T = FMath::Max(0.f, LookaheadSeconds);
	const float Speed = FMath::Max(MySpeed, CarryPredictMinSpeed);
	const float ExposureRadius = FMath::Max(1.f, StealRadius * ExposureRadiusFactor);

	// ---- H. the wall, the corners and the zone rules -----------------------
	// S points from the puck at the side wall it is nearest; the wall itself is |TickWallDist| away
	// along it. "Along the wall toward the goal" is the component of a heading on the wall's tangent
	// in the attack direction.
	const FVector Wall = TickStrongSide;                 // toward the near side wall
	const FVector Open = -Wall;                          // toward the open water
	const FVector A = GetAttackDir(Me);
	const bool bNearWall = (TickWallDist <= FMath::Max(0.f, WallAffinityDistance));
	const bool bHasThreat = (Opponents.Num() > 0);
	// Is the nearest opponent on the open-water side of me? Then driving up the wall puts my body
	// between them and the wall, which is the curl the wall-play page describes.
	bool bOpponentOutside = false;
	{
		float NearestD = TNumericLimits<float>::Max();
		for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Opponents)
		{
			const ASnorkelerCharacter* O = W.Get();
			if (!O) { continue; }
			const float D = Dist2Df(O->GetActorLocation(), PuckLoc);
			if (D < NearestD)
			{
				NearestD = D;
				FVector Off = O->GetActorLocation() - PuckLoc;
				Off.Z = 0.0;
				bOpponentOutside = (FVector::DotProduct(Off, Open) > 0.0);
			}
		}
	}
	// Defensive third: prefer the nearest side wall over the middle, and never curl through the open
	// water in front of our own goal. Scale DefensiveThirdDepth proportionally with court length
	// (2500 cm on standard -> exact value unchanged; 2100 cm on club -> 1050 cm, still half-court).
	const FVector OwnGoal = GetOwnGoalPoint(Me);
	const double CourtSpan = FMath::Max(1.0, FMath::Abs(GetAttackGoalPoint(Me).X - OwnGoal.X));
	const float EffectiveDefensiveDepth = FMath::Max(0.f, DefensiveThirdDepth) * static_cast<float>(CourtSpan / 2500.0);
	const bool bDefensiveThird = (FMath::Abs(static_cast<float>(PuckLoc.X - OwnGoal.X)) < EffectiveDefensiveDepth);
	// Their corner: the exit is up the end wall at the goal, or 45 deg out of the corner into space.
	FVector CornerGoalDir = FVector::ZeroVector;
	FVector CornerWallDir = FVector::ZeroVector;
	if (bTickTheirCorner)
	{
		FVector ToGoal = GetAttackGoalPoint(Me) - PuckLoc;
		ToGoal.Z = 0.0;
		CornerGoalDir = ToGoal.GetSafeNormal2D();
		// Up the END wall: along the wall the corner is on, toward the goal's own Y.
		CornerWallDir = FVector(0.0, (PuckLoc.Y < static_cast<double>(GoalY)) ? 1.0 : -1.0, 0.0);
	}
	// Our corner: the middle in front of our own goal is off limits.
	FVector ToCentreLine = FVector::ZeroVector;
	if (bTickOwnCorner)
	{
		ToCentreLine = FVector(0.0, (PuckLoc.Y < static_cast<double>(GoalY)) ? 1.0 : -1.0, 0.0);
	}

	int32 BestIndex = 0;
	float BestScore = -TNumericLimits<float>::Max();
	float CurrentScore = -TNumericLimits<float>::Max();

	for (int32 i = 0; i < NumCarryHeadings; ++i)
	{
		const float Angle = CarryHeadingAngles[i];
		const FVector Heading = GoalDir.RotateAngleAxis(Angle, FVector::UpVector).GetSafeNormal2D();
		if (Heading.IsNearlyZero()) { continue; }

		// Where the puck ends up after T seconds down this heading: it rides CarryLeadDistance ahead
		// of the capsule, and capsule + puck travel together at Speed.
		const FVector PuckPred = Body + Heading * static_cast<double>(CarryLeadDistance + Speed * T);
		// How far that predicted point would be from the wall (negative would be through it).
		const float PredWallDist = TickWallDist - static_cast<float>(FVector::DotProduct(PuckPred - PuckLoc, Wall));

		float Exposure = 0.f;
		for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Opponents)
		{
			const ASnorkelerCharacter* O = W.Get();
			if (!O) { continue; }
			const FVector BladePred = PredictOpponentBlade(O, PuckLoc, T);
			// Wall shadow: with the puck inside WallBladeShadow of the wall there is no water on that
			// side for a blade to be in, so an opponent whose blade is nearer the wall than the puck
			// cannot actually reach it. Drop that term instead of pretending the puck is surrounded.
			if (PredWallDist <= FMath::Max(0.f, WallBladeShadow)
				&& FVector::DotProduct(BladePred - PuckPred, Wall) > 0.0)
			{
				continue;
			}
			const float D = static_cast<float>(FVector::Dist2D(BladePred, PuckPred));
			Exposure += FMath::Clamp(1.f - D / ExposureRadius, 0.f, 1.f);
		}

		float Score = ProgressWeight * FMath::Cos(FMath::DegreesToRadians(Angle))
			- ExposurePenalty * Exposure;

		// Wall drive: run ALONG the wall toward the goal with my body on the open-water side of it.
		if (bNearWall && bHasThreat && bOpponentOutside)
		{
			const float AlongWall = static_cast<float>(FVector::DotProduct(Heading, A));
			const float IntoWall = static_cast<float>(FVector::DotProduct(Heading, Wall));
			if (AlongWall > 0.5f && IntoWall > -0.35f)
			{
				Score += FMath::Max(0.f, WallShieldBonus) * AlongWall;
			}
		}
		// Defensive third: get it to the nearest side wall, never through the middle.
		if (bDefensiveThird && TickWallDist > FMath::Max(0.f, WallBladeShadow))
		{
			const float TowardWall = static_cast<float>(FVector::DotProduct(Heading, Wall));
			if (TowardWall > 0.f) { Score += FMath::Max(0.f, DefensiveWallBias) * TowardWall; }
		}
		// Our own corner: keep it on the wall, do not come off into the open water in front of goal.
		if (bTickOwnCorner && !ToCentreLine.IsNearlyZero())
		{
			const float ToMiddle = static_cast<float>(FVector::DotProduct(Heading, ToCentreLine));
			if (ToMiddle > 0.f) { Score -= FMath::Max(0.f, CornerOpenWaterPenalty) * ToMiddle; }
		}
		// Their corner: up the end wall at the goal, or 45 deg out of it and back at the goal.
		if (bTickTheirCorner)
		{
			float Best = 0.f;
			if (!CornerGoalDir.IsNearlyZero())
			{
				Best = FMath::Max(Best, static_cast<float>(FVector::DotProduct(Heading, CornerGoalDir)));
			}
			if (!CornerWallDir.IsNearlyZero())
			{
				Best = FMath::Max(Best, static_cast<float>(FVector::DotProduct(Heading, CornerWallDir)));
			}
			Score += FMath::Max(0.f, CornerAttackBonus) * Best;
		}
		// Offensive third, out of the corners: they are strong there, so do not carry into one.
		else if (TickThird == EUwhThird::Offensive && OffensiveCornerAvoid > 0.f)
		{
			FVector CornerAt = PuckPred;
			if (IsInCorner(Me, PuckPred, /*bOurEnd=*/false, CornerAt))
			{
				Score -= OffensiveCornerAvoid;
			}
		}

		if (Score > BestScore) { BestScore = Score; BestIndex = i; }
		if (i == CurrentIndex) { CurrentScore = Score; }
	}

	// Hysteresis: only swap headings when the new one is clearly better, or the path would flicker.
	if (CurrentIndex >= 0 && CurrentIndex < NumCarryHeadings
		&& CurrentScore > -TNumericLimits<float>::Max()
		&& BestScore < CurrentScore + SwitchMargin)
	{
		return CurrentIndex;
	}
	return BestIndex;
}

// ---------------------------------------------------------------------------
// D. Passing
// ---------------------------------------------------------------------------
bool ASnorkelerAIController::IsLaneSafe(const FVector& From, const FVector& To) const
{
	const int32 Samples = FMath::Clamp(PassLaneSamples, 2, 16);
	const float LaneLen = static_cast<float>(FVector::Dist2D(From, To));
	const float Clear = FMath::Max(1.f, StealRadius * PassLaneClearFactor);
	const float Flight = LaneLen / FMath::Max(1.f, PassSpeedEstimate);

	for (int32 i = 0; i < Samples; ++i)
	{
		const float F = static_cast<float>(i) / static_cast<float>(Samples - 1);
		const FVector P = FMath::Lerp(From, To, static_cast<double>(F));
		const float T = Flight * F;

		for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Opponents)
		{
			const ASnorkelerCharacter* O = W.Get();
			if (!O) { continue; }
			const FVector BladePred = PredictOpponentBlade(O, P, T);
			if (FVector::Dist2D(BladePred, P) <= static_cast<double>(Clear))
			{
				return false;
			}
		}
	}
	return true;
}

ASnorkelerCharacter* ASnorkelerAIController::FindHandoffTarget(const ASnorkelerCharacter* Me,
	FVector& OutAimPoint, float& OutDist) const
{
	OutAimPoint = FVector::ZeroVector;
	OutDist = 0.f;
	if (!Me) { return nullptr; }

	const FVector MyStick = Me->GetStickPoint();
	// A bump or a flick has to be able to reach: FlickDistance is the longer of the two.
	const float PassRange = FMath::Max(50.f, Me->GetSkills().FlickDistance * PassRangeFactor);

	ASnorkelerCharacter* Best = nullptr;
	float BestDist = TNumericLimits<float>::Max();
	FVector BestAim = FVector::ZeroVector;

	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
	{
		ASnorkelerCharacter* Mate = W.Get();
		if (!Mate || !IsDownOrDiving(Mate)) { continue; }
		// No point handing it to somebody who is about to surface themselves: the receiver needs a
		// real margin over the low mark, or it just turns the puck over a second later (seen in the
		// 2v1 press test: a pass to a mate at 0.33 who hit 0.25 before he could carry it anywhere).
		if (BreathFractionOf(Mate) < FMath::Max(LowBreathFraction + 0.15f, 0.4f)) { continue; }

		// Put the puck ~PassAimAhead in front of their blade, led by where they are going.
		const FVector MateStick = Mate->GetStickPoint();
		FVector Face = MateStick - Mate->GetActorLocation();
		Face.Z = 0.0;
		Face = Face.GetSafeNormal();
		if (Face.IsNearlyZero()) { Face = Mate->GetActorForwardVector().GetSafeNormal2D(); }
		if (Face.IsNearlyZero()) { Face = FVector::ForwardVector; }

		FVector MateVel = Mate->GetVelocity();
		MateVel.Z = 0.0;

		FVector Aim = MateStick
			+ Face * static_cast<double>(PassAimAhead)
			+ MateVel * static_cast<double>(FMath::Max(0.f, PassLeadSeconds));
		Aim.Z = MyStick.Z;

		const float D = static_cast<float>(FVector::Dist2D(MyStick, Aim));
		if (D > PassRange || D >= BestDist) { continue; }
		if (!IsLaneSafe(MyStick, Aim)) { continue; }

		Best = Mate;
		BestDist = D;
		BestAim = Aim;
	}

	if (Best)
	{
		OutAimPoint = BestAim;
		OutDist = BestDist;
	}
	return Best;
}

bool ASnorkelerAIController::PassToReceiver(ASnorkelerCharacter* Me, ASnorkelerCharacter* Receiver,
	EUwhPassKind Kind, float Lead, bool bRequireClearLane, bool bAimedRelease)
{
	if (!Me || !Receiver) { return false; }
	if (!Me->CarriedPuck.IsValid() || !Me->IsAtPoolBottom()) { return false; }

	// Put the puck ~PassAimAhead in front of their blade, led by where they are going: the identical
	// aim point FindHandoffTarget / FindSwingTarget compute when they pick a receiver, so routing the
	// handoff through here changes nothing about where the puck is sent.
	const FVector MyStick = Me->GetStickPoint();
	const FVector MateStick = Receiver->GetStickPoint();
	FVector Face = MateStick - Receiver->GetActorLocation();
	Face.Z = 0.0;
	Face = Face.GetSafeNormal();
	if (Face.IsNearlyZero()) { Face = Receiver->GetActorForwardVector().GetSafeNormal2D(); }
	if (Face.IsNearlyZero()) { Face = FVector::ForwardVector; }

	FVector MateVel = Receiver->GetVelocity();
	MateVel.Z = 0.0;

	// A play may ask for its own lead; anything negative means "the controller's own".
	const float LeadSeconds = FMath::Max(0.f, (Lead < 0.f) ? PassLeadSeconds : Lead);
	FVector Aim = MateStick
		+ Face * static_cast<double>(PassAimAhead)
		+ MateVel * static_cast<double>(LeadSeconds);
	Aim.Z = MyStick.Z;

	// A scripted pass leads a moving receiver by at least the puck's own travel time, so the two meet:
	// a 3 m flick is ~1.1 s in the water, and a 0.3 s lead put it 2 m behind a sprinting receiver.
	// Two passes of the estimate (the travel time depends on the distance it gives). The tree's own
	// handoff (bAimedRelease false) keeps its lead, unchanged.
	if (bAimedRelease && MateVel.SizeSquared() > 400.0)
	{
		const float BumpRangeEst = FMath::Max(10.f, Me->GetSkills().BumpDistance);
		const float FlickRangeEst = FMath::Max(10.f, Me->GetSkills().FlickDistance);
		const APuckActor* Held = Me->CarriedPuck.Get();
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			const float D = static_cast<float>(FVector::Dist2D(MyStick, Aim));
			const bool bFlickEst = (Kind == EUwhPassKind::Flick) || (Kind == EUwhPassKind::Auto && D > BumpRangeEst);
			float Travel = 0.f;
			if (bFlickEst && Held)
			{
				Travel = Held->FlickFlightSeconds * FMath::Sqrt(FMath::Clamp(D / FlickRangeEst, 0.05f, 1.f)) + 0.2f;
			}
			else if (Held)
			{
				Travel = FMath::Sqrt(2.f * D / FMath::Max(1.f, Held->SlideDeceleration));
			}
			const float UseLead = FMath::Max(LeadSeconds, Travel);
			Aim = MateStick + Face * static_cast<double>(PassAimAhead) + MateVel * static_cast<double>(UseLead);
			Aim.Z = MyStick.Z;
		}
	}

	if (bRequireClearLane && !IsLaneSafe(MyStick, Aim)) { return false; }

	// The puck leaves from the blade, so the bump line is stick -> aim point, and the control
	// rotation is what ReleasePuckWithStick sends it along.
	FVector ToAim = Aim - MyStick;
	ToAim.Z = 0.0;
	if (!ToAim.IsNearlyZero())
	{
		SetControlRotation(FRotator(0.f, static_cast<float>(ToAim.Rotation().Yaw), 0.f));
	}

	// The puck leaves along the BLADE (capsule -> StickBladeTip) unless the release is given a
	// direction, and the body only turns toward the control rotation at its yaw rate. A scripted pass
	// therefore releases ALONG THE AIM: at a strike the carrier has ~0.2 s before the other striker's
	// blade arrives, which is not enough to turn a body, and waiting sent "slide it back to CB" 150 cm
	// forward instead (tests/coach_eval/plays/_findings/strike-releases-go-forward.md). The body still
	// turns to the receiver, so it looks like a pass; the puck no longer waits for it.

	const float Dist = static_cast<float>(FVector::Dist2D(MyStick, Aim));
	const float BumpRange = FMath::Max(10.f, Me->GetSkills().BumpDistance);
	bool bFlickIt = (Dist > BumpRange);
	if (Kind == EUwhPassKind::Bump)       { bFlickIt = false; }
	else if (Kind == EUwhPassKind::Flick) { bFlickIt = true; }

	// The puck stops at the aim point instead of running the skill's full range past the receiver, and
	// travels along the aim (the tree's own handoff passes no direction and keeps the blade's line).
	Me->ReleasePuckWithStickAlong(bFlickIt, Dist, bAimedRelease ? ToAim : FVector::ZeroVector);
	return true;
}

bool ASnorkelerAIController::TryHandoff(ASnorkelerCharacter* Me)
{
	if (!Me || !Me->CarriedPuck.IsValid() || !Me->IsAtPoolBottom()) { return false; }

	FVector Aim = FVector::ZeroVector;
	float Dist = 0.f;
	ASnorkelerCharacter* Mate = FindHandoffTarget(Me, Aim, Dist);
	if (!Mate) { return false; }

	// One aiming path: PassToReceiver re-derives the same aim point from the same receiver. The lane
	// was already tested by FindHandoffTarget, so it is not tested twice.
	if (!PassToReceiver(Me, Mate, EUwhPassKind::Auto, /*Lead=*/-1.f, /*bRequireClearLane=*/false))
	{
		return false;
	}

	const float BumpRange = FMath::Max(10.f, Me->GetSkills().BumpDistance);
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: handoff to %s at %.0f cm (%s)"),
		*NameOf(Me), *NameOf(Mate), Dist, (Dist > BumpRange) ? TEXT("flick") : TEXT("bump"));
	return true;
}

// ---------------------------------------------------------------------------
// F. Support positioning
// ---------------------------------------------------------------------------
FVector ASnorkelerAIController::ComputeSupportPoint(const ASnorkelerCharacter* Me, const FVector& Anchor) const
{
	const FVector Goal = GetAttackGoalPoint(Me);
	FVector GoalDir = Goal - Anchor;
	GoalDir.Z = 0.0;
	GoalDir = GoalDir.GetSafeNormal();
	if (GoalDir.IsNearlyZero()) { GoalDir = FVector::ForwardVector; }

	// Take the side with fewer opponents on it; if they are even, this bot's own preferred side
	// (drawn from its stream at possession, so two bots do not pick the same one).
	int32 Left = 0;
	int32 Right = 0;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Opponents)
	{
		const ASnorkelerCharacter* O = W.Get();
		if (!O) { continue; }
		FVector Off = O->GetActorLocation() - Anchor;
		Off.Z = 0.0;
		const double CrossZ = GoalDir.X * Off.Y - GoalDir.Y * Off.X;
		if (CrossZ > 0.0) { ++Right; } else { ++Left; }
	}
	const bool bLeft = (Left == Right) ? bSupportLeft : (Left < Right);
	const float Angle = bLeft ? -SupportSideAngle : SupportSideAngle;

	FVector P = Anchor + GoalDir.RotateAngleAxis(Angle, FVector::UpVector) * static_cast<double>(SupportDistance);
	P.Z = Anchor.Z;
	return P;
}

bool ASnorkelerAIController::ShouldChaseLoosePuck(const ASnorkelerCharacter* Me, const FVector& PuckLoc) const
{
	if (!Me) { return false; }

	const float MyDist = static_cast<float>(FVector::Dist2D(Me->GetActorLocation(), PuckLoc));
	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
	{
		const ASnorkelerCharacter* Mate = W.Get();
		if (!Mate || !IsDownOrDiving(Mate)) { continue; }
		const float D = static_cast<float>(FVector::Dist2D(Mate->GetActorLocation(), PuckLoc));
		if (D + ChaseClaimMargin < MyDist)
		{
			return false;   // clearly nearer than me: it is theirs, I go and support
		}
	}
	// Nobody else is down, or nobody is clearly nearer: it is mine.
	return true;
}

FVector ASnorkelerAIController::PredictPuckRest(const FVector& PuckLoc) const
{
	// Coach mode: the puck's own exact stopping point. A receiver led by the velocity alone ran on past
	// a flick that had already landed behind it (the 2-on-1's RF, 1.5 m past the puck when their back
	// picked it up). Match play keeps the velocity estimate, byte for byte.
	if (TickCoachAvoid != 0)
	{
		if (const APuckActor* P = CachedPuck.Get())
		{
			if (P->IsLoose()) { return P->GetPredictedRestLocation(); }
		}
	}
	FVector V = PuckVelocity;
	V.Z = 0.0;
	return PuckLoc + V * static_cast<double>(FMath::Max(0.f, ReceiveLeadSeconds));
}

// ---------------------------------------------------------------------------
// G. Roles, formation slots and depth discipline
// ---------------------------------------------------------------------------
int32 ASnorkelerAIController::GetTeamRoster(const ASnorkelerCharacter* Me, TArray<ASnorkelerCharacter*>& Out) const
{
	Out.Reset();
	if (!Me) { return INDEX_NONE; }

	ASnorkelerCharacter* MePtr = const_cast<ASnorkelerCharacter*>(Me);

	const UWorld* World = GetWorld();
	const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	if (GM)
	{
		for (ASnorkelerCharacter* C : GM->GetTeamPlayers(Me->GetTeam()))
		{
			if (IsValid(C)) { Out.AddUnique(C); }
		}
	}
	else
	{
		// No game mode to ask (a test map): fall back on this tick's gathered team.
		for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
		{
			if (ASnorkelerCharacter* C = W.Get()) { Out.AddUnique(C); }
		}
	}
	Out.AddUnique(MePtr);

	// Deterministic order, identical on every bot: sort a value array rather than the pointer array,
	// because TArray<T*>::Sort feeds the predicate dereferenced elements.
	TArray<FSnorkelerRank> Ranks;
	Ranks.Reserve(Out.Num());
	for (ASnorkelerCharacter* C : Out)
	{
		FSnorkelerRank R;
		R.Who = C;
		R.Name = NameOf(C);
		Ranks.Add(R);
	}
	Ranks.Sort([](const FSnorkelerRank& L, const FSnorkelerRank& R)
	{
		return L.Name.Compare(R.Name, ESearchCase::CaseSensitive) < 0;
	});

	Out.Reset();
	int32 MyIndex = INDEX_NONE;
	for (int32 i = 0; i < Ranks.Num(); ++i)
	{
		Out.Add(Ranks[i].Who);
		if (Ranks[i].Who == MePtr) { MyIndex = i; }
	}
	return MyIndex;
}

EUwhAiRole ASnorkelerAIController::ComputeRoleFor(const ASnorkelerCharacter* C) const
{
	if (!C) { return EUwhAiRole::Forward; }
	TArray<ASnorkelerCharacter*> Roster;
	const int32 Index = GetTeamRoster(C, Roster);
	if (Index == INDEX_NONE)
	{
		// Not on the roster at all (mid-spawn): fall back on the name hash, which is still
		// deterministic and still differs from bot to bot.
		return ((GetTypeHash(NameOf(C)) & 1u) == 0u) ? EUwhAiRole::Forward : EUwhAiRole::Back;
	}
	// F, B, F, B, ... down the roster: a 6-a-side team is 3 forwards + 3 backs.
	return ((Index % 2) == 0) ? EUwhAiRole::Forward : EUwhAiRole::Back;
}

EUwhAiRole ASnorkelerAIController::RoleOf(const ASnorkelerCharacter* C) const
{
	if (!C) { return EUwhAiRole::Forward; }
	if (const ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(C->GetController()))
	{
		// Its own AiRole - which is normally the same rule, but may have been pinned in the editor.
		return AI->AiRole;
	}
	// The human has no AI controller: derive it from the same roster rule so the two halves of the
	// formation still add up.
	return ComputeRoleFor(C);
}

void ASnorkelerAIController::AssignRole(ASnorkelerCharacter* Me)
{
	if (!Me) { return; }
	TArray<ASnorkelerCharacter*> Roster;
	const int32 Index = GetTeamRoster(Me, Roster);
	RoleTeamSize = Roster.Num();
	if (!bAutoAssignRole) { return; }

	const EUwhAiRole NewRole = ComputeRoleFor(Me);
	if (NewRole == AiRole && bRoleLogged) { return; }

	AiRole = NewRole;
	bRoleLogged = true;
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: role %s (%d of %d on %s)"),
		*NameOf(Me), *RoleToString(AiRole), Index + 1, Roster.Num(), UwhTeamName(Me->GetTeam()));
}

FVector ASnorkelerAIController::GetAttackDir(const ASnorkelerCharacter* Me) const
{
	// White defends the WEST goal and attacks the EAST one, so its attack direction is +X; Black is
	// the mirror. Taken from the pawn rather than assumed, because bots play on either side.
	const EUwhTeam MyTeam = Me ? Me->GetTeam() : EUwhTeam::Black;
	return (MyTeam == EUwhTeam::White) ? FVector(1.0, 0.0, 0.0) : FVector(-1.0, 0.0, 0.0);
}

FVector ASnorkelerAIController::ClampSlot(const ASnorkelerCharacter* Me, const FVector& P) const
{
	FVector Q = P;

	// Inside the court...
	const double MinX = static_cast<double>(FMath::Min(CourtMinX, CourtMaxX));
	const double MaxX = static_cast<double>(FMath::Max(CourtMinX, CourtMaxX));
	const double MinY = static_cast<double>(FMath::Min(CourtMinY, CourtMaxY));
	const double MaxY = static_cast<double>(FMath::Max(CourtMinY, CourtMaxY));
	Q.X = FMath::Clamp(Q.X, MinX, MaxX);
	Q.Y = FMath::Clamp(Q.Y, MinY, MaxY);

	// ...and inside the basin, which SteerToward would clamp to anyway.
	const FBox Bounds = GetPlayBounds(Me);
	Q.X = FMath::Clamp(Q.X, Bounds.Min.X, Bounds.Max.X);
	Q.Y = FMath::Clamp(Q.Y, Bounds.Min.Y, Bounds.Max.Y);

	// Out of both goal troughs. Radially, falling back on "along the court axis, toward the centre"
	// when the slot lands exactly on the goal spot.
	const double KeepOut = static_cast<double>(FMath::Max(0.f, GoalKeepOut));
	const double CentreX = (MinX + MaxX) * 0.5;
	const double GoalXs[2] = { static_cast<double>(WestGoalX), static_cast<double>(EastGoalX) };
	for (int32 i = 0; i < 2; ++i)
	{
		const FVector G(GoalXs[i], static_cast<double>(GoalY), Q.Z);
		FVector Off = Q - G;
		Off.Z = 0.0;
		const double D = Off.Size();
		if (D >= KeepOut) { continue; }

		FVector Dir = (D > 1.0) ? (Off / D) : FVector((CentreX > GoalXs[i]) ? 1.0 : -1.0, 0.0, 0.0);
		Q = G + Dir * KeepOut;
		Q.X = FMath::Clamp(Q.X, MinX, MaxX);
		Q.Y = FMath::Clamp(Q.Y, MinY, MaxY);
	}

	Q.Z = P.Z;
	return Q;
}

float ASnorkelerAIController::InterceptCost(const ASnorkelerCharacter* C, const FVector& Target) const
{
	if (!C) { return TNumericLimits<float>::Max(); }
	float Cost = Dist2Df(C->GetActorLocation(), Target);
	if (!IsDownOrDiving(C))
	{
		// Somebody at the surface still has to get down before they can touch it.
		Cost += FMath::Max(0.f, SurfaceChasePenalty);
	}
	return Cost;
}

void ASnorkelerAIController::UpdateAssignments(ASnorkelerCharacter* Me, const FVector& PuckLoc,
	ASnorkelerCharacter* Holder, bool bPuckLoose)
{
	const bool bWasOnPuckLastTick = bWasOnPuck;
	bIsChaser = false;
	bIsDoubleChaser = false;
	bIsPresser = false;
	FormationMembers.Reset();
	if (!Me) { bWasOnPuck = false; return; }

	const bool bOpponentHolds = (Holder != nullptr && Holder->GetTeam() != Me->GetTeam());

	TArray<ASnorkelerCharacter*> Roster;
	GetTeamRoster(Me, Roster);

	// A loose puck is chased where it will STOP, not where it is.
	const FVector Target = bPuckLoose ? PredictPuckRest(PuckLoc) : PuckLoc;

	TArray<FSnorkelerRank> Ranks;
	Ranks.Reserve(Roster.Num());
	for (ASnorkelerCharacter* C : Roster)
	{
		if (!IsValid(C) || C == Holder) { continue; }            // the carrier never chases himself
		if (BreathFractionOf(C) < LowBreathFraction) { continue; } // on the way up: not available
		const bool bBot = (Cast<ASnorkelerAIController>(C->GetController()) != nullptr);
		// The human is only counted on when they are actually engaged. An idle human floating at the
		// surface must never hold the claim on the puck and leave the whole team standing.
		if (!bBot && !IsDownOrDiving(C)) { continue; }

		FSnorkelerRank R;
		R.Who = C;
		R.Name = NameOf(C);
		R.Cost = InterceptCost(C, Target);
		Ranks.Add(R);
	}
	Ranks.Sort([](const FSnorkelerRank& L, const FSnorkelerRank& R)
	{
		// Ties (the same intercept to the centimetre) are broken by name, so every bot on the team
		// works out the same ordering.
		if (!FMath::IsNearlyEqual(L.Cost, R.Cost, 0.01f)) { return L.Cost < R.Cost; }
		return L.Name.Compare(R.Name, ESearchCase::CaseSensitive) < 0;
	});

	int32 MyRank = INDEX_NONE;
	for (int32 i = 0; i < Ranks.Num(); ++i)
	{
		if (Ranks[i].Who == Me) { MyRank = i; break; }
	}

	// How many of us go to the puck at all.
	int32 GoCount = 0;
	if (bPuckLoose)
	{
		GoCount = 1;
		// A second man goes in only when an opponent is nearer the puck than our nearest - otherwise
		// the claim is safe and the other five are better employed holding shape.
		float BestOpp = TNumericLimits<float>::Max();
		for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Opponents)
		{
			if (const ASnorkelerCharacter* O = W.Get())
			{
				BestOpp = FMath::Min(BestOpp, Dist2Df(O->GetActorLocation(), Target));
			}
		}
		const float BestMine = (Ranks.Num() > 0) ? Ranks[0].Cost : TNumericLimits<float>::Max();
		if (BestOpp < BestMine) { GoCount = 2; }
	}
	else if (bOpponentHolds)
	{
		GoCount = FMath::Max(1, PressCount);
	}
	// A teammate (or I) carrying: nobody chases, everybody else forms up.
	GoCount = FMath::Clamp(GoCount, 0, Ranks.Num());

	// ChaseClaimMargin: once I am on the puck I keep the job unless somebody beats my intercept by
	// more than the margin. Swapping me back in displaces the man on the edge of the go-set.
	if (GoCount > 0 && bWasOnPuckLastTick && MyRank != INDEX_NONE && MyRank >= GoCount)
	{
		const float Edge = Ranks[GoCount - 1].Cost;
		if (Ranks[MyRank].Cost - Edge <= FMath::Max(0.f, ChaseClaimMargin))
		{
			Ranks.Swap(MyRank, GoCount - 1);
			MyRank = GoCount - 1;
		}
	}

	if (MyRank != INDEX_NONE && MyRank < GoCount)
	{
		if (bPuckLoose)
		{
			bIsChaser = (MyRank == 0);
			bIsDoubleChaser = (MyRank > 0);
		}
		else if (bOpponentHolds)
		{
			bIsPresser = true;
		}
	}
	bWasOnPuck = (bIsChaser || bIsDoubleChaser || bIsPresser);

	// Everybody who is not on the puck holds a slot. Swimmers left out of the ranking (low on air, or
	// a human idling at the surface) are left out of the formation too: their slot would sit empty.
	for (int32 i = GoCount; i < Ranks.Num(); ++i)
	{
		FormationMembers.Add(Ranks[i].Who);
	}
}

void ASnorkelerAIController::BuildSlotsForRole(const ASnorkelerCharacter* Me, const FVector& Anchor,
	EUwhAiRole ForRole, EUwhFormationMode Mode, TArray<FVector>& OutPoints, TArray<FString>& OutNames) const
{
	OutPoints.Reset();
	OutNames.Reset();

	const FVector A = GetAttackDir(Me);
	// +X forward / +Y right / +Z up: Up x A is the swimmer's RIGHT when looking along the attack
	// direction, so -Side is the left wing.
	FVector Side = FVector::CrossProduct(FVector::UpVector, A).GetSafeNormal();
	if (Side.IsNearlyZero()) { Side = FVector(0.0, 1.0, 0.0); }

	auto Add = [&](const FVector& Offset, const TCHAR* Name)
	{
		FVector P = Anchor + Offset;
		P.Z = Anchor.Z;
		OutPoints.Add(ClampSlot(Me, P));
		OutNames.Add(FString(Name));
	};

	if (ForRole == EUwhAiRole::Forward)
	{
		switch (Mode)
		{
		case EUwhFormationMode::Receive:
			// Ahead-left / ahead-right of the carrier, plus one man long: 2-3 receivers, always.
			Add(A.RotateAngleAxis(-SupportSideAngle, FVector::UpVector) * static_cast<double>(SupportDistance), TEXT("recv-L"));
			Add(A.RotateAngleAxis( SupportSideAngle, FVector::UpVector) * static_cast<double>(SupportDistance), TEXT("recv-R"));
			Add(A * static_cast<double>(LongOptionDistance), TEXT("recv-long"));
			break;

		case EUwhFormationMode::Cover:
		case EUwhFormationMode::Formation:
		default:
			// Forwards always work AHEAD of the puck, toward the goal we attack - including while the
			// other side has it, so the turnover is played forward immediately.
			Add(A * static_cast<double>(ForwardSlotAhead) - Side * static_cast<double>(ForwardSlotSide), TEXT("fwd-L"));
			Add(A * static_cast<double>(ForwardSlotAhead) + Side * static_cast<double>(ForwardSlotSide), TEXT("fwd-R"));
			Add(A * static_cast<double>(ForwardCentreAhead), TEXT("fwd-C"));
			break;
		}
		return;
	}

	// Backs.
	switch (Mode)
	{
	case EUwhFormationMode::Receive:
		// One man trailing the carrier for the safety pass; the rest hold the back line.
		Add(-A * static_cast<double>(TrailDistance), TEXT("trail"));
		Add(-A * static_cast<double>(BackSlotBehind) - Side * static_cast<double>(BackSlotSide), TEXT("back-L"));
		Add(-A * static_cast<double>(BackSlotBehind) + Side * static_cast<double>(BackSlotSide), TEXT("back-R"));
		break;

	case EUwhFormationMode::Cover:
		// Goal-side of the puck and tight, so a carrier who shields or breaks runs into a second line.
		Add(-A * static_cast<double>(CoverDistance) - Side * static_cast<double>(CoverSide), TEXT("cover-L"));
		Add(-A * static_cast<double>(CoverDistance) + Side * static_cast<double>(CoverSide), TEXT("cover-R"));
		Add(-A * static_cast<double>(BackCentreBehind), TEXT("back-C"));
		break;

	case EUwhFormationMode::Formation:
	default:
		Add(-A * static_cast<double>(BackSlotBehind) - Side * static_cast<double>(BackSlotSide), TEXT("back-L"));
		Add(-A * static_cast<double>(BackSlotBehind) + Side * static_cast<double>(BackSlotSide), TEXT("back-R"));
		Add(-A * static_cast<double>(BackCentreBehind), TEXT("back-C"));
		break;
	}
}

FVector ASnorkelerAIController::ChooseFormationSlot(const ASnorkelerCharacter* Me, const FVector& Anchor,
	EUwhFormationMode Mode, FString& OutName) const
{
	OutName.Reset();
	if (!Me) { return Anchor; }

	ASnorkelerCharacter* MePtr = const_cast<ASnorkelerCharacter*>(Me);

	TArray<FVector> Points;
	TArray<FString> Names;
	BuildSlotsForRole(Me, Anchor, AiRole, Mode, Points, Names);
	if (Points.Num() == 0)
	{
		return ClampSlot(Me, Anchor);
	}

	// My role group, in name order, so every bot on the team runs the same greedy assignment and
	// arrives at the same answer.
	TArray<FSnorkelerRank> Group;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : FormationMembers)
	{
		ASnorkelerCharacter* C = W.Get();
		if (!IsValid(C) || RoleOf(C) != AiRole) { continue; }
		FSnorkelerRank R;
		R.Who = C;
		R.Name = NameOf(C);
		Group.Add(R);
	}
	const bool bMeListed = Group.ContainsByPredicate([MePtr](const FSnorkelerRank& R) { return R.Who == MePtr; });
	if (!bMeListed)
	{
		FSnorkelerRank R;
		R.Who = MePtr;
		R.Name = NameOf(Me);
		Group.Add(R);
	}
	Group.Sort([](const FSnorkelerRank& L, const FSnorkelerRank& R)
	{
		return L.Name.Compare(R.Name, ESearchCase::CaseSensitive) < 0;
	});

	int32 MyIndex = INDEX_NONE;
	for (int32 i = 0; i < Group.Num(); ++i)
	{
		if (Group[i].Who == MePtr) { MyIndex = i; break; }
	}

	// Nearest-slot greedy: repeatedly take the closest (swimmer, free slot) pair. Ties resolve to the
	// earlier swimmer (name order) and then the earlier slot, so it is deterministic.
	TArray<bool> SlotTaken;
	SlotTaken.Init(false, Points.Num());
	TArray<bool> Done;
	Done.Init(false, Group.Num());

	int32 MySlot = INDEX_NONE;
	// With formation positions each swimmer's slot IS their position (Points[i] was built from
	// PositionOf(Group[i])), and the overrides above already replaced specific members' slots. The
	// nearest-slot greedy below is only for the legacy role-slot mode: run on top of positions it
	// handed a right back the centre-forward's slot whenever that happened to be nearer (seen in
	// the 3-3 study: "RB holding Position(CF)"), which is exactly the stacking it was meant to stop.
	const bool bFixedByPosition = bUseFormationPositions && Points.IsValidIndex(MyIndex);
	const int32 Steps = bFixedByPosition ? 0 : FMath::Min(Group.Num(), Points.Num());
	if (bFixedByPosition) { MySlot = MyIndex; }
	for (int32 Step = 0; Step < Steps; ++Step)
	{
		int32 BestM = INDEX_NONE;
		int32 BestS = INDEX_NONE;
		float BestD = TNumericLimits<float>::Max();
		for (int32 m = 0; m < Group.Num(); ++m)
		{
			if (Done[m] || !Group[m].Who) { continue; }
			for (int32 s = 0; s < Points.Num(); ++s)
			{
				if (SlotTaken[s]) { continue; }
				const float D = Dist2Df(Group[m].Who->GetActorLocation(), Points[s]);
				if (D < BestD - 0.01f)
				{
					BestD = D;
					BestM = m;
					BestS = s;
				}
			}
		}
		if (BestM == INDEX_NONE || BestS == INDEX_NONE) { break; }
		Done[BestM] = true;
		SlotTaken[BestS] = true;
		if (BestM == MyIndex)
		{
			MySlot = BestS;
			break;
		}
	}

	if (MySlot == INDEX_NONE)
	{
		// More swimmers in this role group than slots for it: take the nearest slot anyway rather
		// than standing still.
		float BestD = TNumericLimits<float>::Max();
		for (int32 s = 0; s < Points.Num(); ++s)
		{
			const float D = Dist2Df(Me->GetActorLocation(), Points[s]);
			if (D < BestD) { BestD = D; MySlot = s; }
		}
	}

	MySlot = FMath::Clamp(MySlot, 0, Points.Num() - 1);
	OutName = Names[MySlot];
	return Points[MySlot];
}

// ---------------------------------------------------------------------------
// H. Positions and the formation system
// ---------------------------------------------------------------------------
EUwhFormation ASnorkelerAIController::GetTeamFormation(const ASnorkelerCharacter* C) const
{
	if (!C) { return FallbackFormation; }
	const UWorld* World = GetWorld();
	const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	return GM ? GM->GetFormation(C->GetTeam()) : FallbackFormation;
}

EUwhFormation ASnorkelerAIController::GetMyFormation() const
{
	return GetTeamFormation(Swimmer.Get());
}

FString ASnorkelerAIController::GetFormationName() const
{
	return FString(UwhFormationName(GetMyFormation()));
}

FString ASnorkelerAIController::GetPositionName() const
{
	return FString(UwhPositionName(AssignedPosition));
}

int32 ASnorkelerAIController::GetPositionRoster(const ASnorkelerCharacter* C, TArray<ASnorkelerCharacter*>& Out) const
{
	// The same roster GetTeamRoster builds, re-ordered so that a HUMAN comes first: the human takes
	// the formation's first slot by default and the bots fill the rest in name order. Every bot runs
	// the identical sort over the identical inputs, so the whole team agrees on the line-up.
	Out.Reset();
	if (!C) { return INDEX_NONE; }

	TArray<ASnorkelerCharacter*> Roster;
	GetTeamRoster(C, Roster);     // already name-sorted and deterministic

	struct FEntry
	{
		ASnorkelerCharacter* Who = nullptr;
		FString Name;
		bool bBot = true;
	};
	TArray<FEntry> Entries;
	Entries.Reserve(Roster.Num());
	for (ASnorkelerCharacter* Who : Roster)
	{
		if (!IsValid(Who)) { continue; }
		FEntry E;
		E.Who = Who;
		E.Name = NameOf(Who);
		// A bot standing in for the subbed-off human sorts where the human would, so it takes the human's
		// slot and every other position on the team stays put (docs/substitutions.md).
		E.bBot = (Cast<ASnorkelerAIController>(Who->GetController()) != nullptr) && !Who->SubStandInFor.IsValid();
		Entries.Add(E);
	}
	Entries.Sort([](const FEntry& L, const FEntry& R)
	{
		if (L.bBot != R.bBot) { return !L.bBot; }   // humans first
		return L.Name.Compare(R.Name, ESearchCase::CaseSensitive) < 0;
	});

	int32 MyIndex = INDEX_NONE;
	for (int32 i = 0; i < Entries.Num(); ++i)
	{
		Out.Add(Entries[i].Who);
		if (Entries[i].Who == C) { MyIndex = i; }
	}
	return MyIndex;
}

EUwhPosition ASnorkelerAIController::ResolvePreferredPosition(EUwhFormation Formation, EUwhPreferredPosition Preference)
{
	// Ordered fallbacks per preference (docs/player_profile.md has the table per formation). Each list
	// ends on a position every formation fields (LF, or RF / LB via 3-3 / 2-2-2), so it always resolves.
	//   Forward: CF, LF, RF          -> CF in 3-3 / 3-2-1 / 3-1-2, LF in 2-3-1 / 2-2-2
	//   Wing:    LW, RW, LF, RF      -> LW where there are wings, else LF (3-3's weak-side forward is the
	//                                   swing receiver, which is the wing's job)
	//   Centre:  C, CB, FB, RW, LF   -> C in 2-3-1 / 3-1-2, CB in 3-3, FB in 3-2-1, RW in 2-2-2
	//   Back:    CB, FB, RB, LB, LF  -> CB in 3-3, FB in 2-3-1 / 3-2-1, RB in 3-1-2 / 2-2-2
	using P = EUwhPosition;
	static const P Forward[] = { P::CF, P::LF, P::RF };
	static const P Wing[]    = { P::LW, P::RW, P::LF, P::RF };
	static const P Centre[]  = { P::C, P::CB, P::FB, P::RW, P::LF };
	static const P Back[]    = { P::CB, P::FB, P::RB, P::LB, P::LF };

	const FSnorkelerAiFormationDef& Def = SnorkelerAiGetFormation(Formation);
	TArrayView<const P> Order;
	switch (Preference)
	{
	case EUwhPreferredPosition::Forward: Order = MakeArrayView(Forward, UE_ARRAY_COUNT(Forward)); break;
	case EUwhPreferredPosition::Wing:    Order = MakeArrayView(Wing, UE_ARRAY_COUNT(Wing)); break;
	case EUwhPreferredPosition::Centre:  Order = MakeArrayView(Centre, UE_ARRAY_COUNT(Centre)); break;
	case EUwhPreferredPosition::Back:    Order = MakeArrayView(Back, UE_ARRAY_COUNT(Back)); break;
	default: break;
	}
	for (const P Candidate : Order)
	{
		if (SnorkelerAiFindPosition(Def.Formation, Candidate)) { return Candidate; }
	}
	return Def.Positions[0].Position;
}

EUwhPosition ASnorkelerAIController::ComputePositionFor(const ASnorkelerCharacter* C) const
{
	if (!C) { return EUwhPosition::LF; }

	// The dealing order. Normally the built-in table's own order (offensive-leaning players first);
	// a coach-mode formation override may name its own, which is the only way a "custom" line-up can
	// say who takes the first slot. Inline-allocated: PositionOf() asks this every tick for the human.
	TArray<EUwhPosition, TInlineAllocator<6>> Order;
	if (const UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(GetWorld()))
	{
		if (const FUwhFormationOverride* Override = Playbook->GetFormationOverride(C->GetTeam()))
		{
			Order.Append(Override->Order);
		}
	}
	if (Order.Num() == 0)
	{
		const FSnorkelerAiFormationDef& Def = SnorkelerAiGetFormation(GetTeamFormation(C));
		const int32 N = FMath::Clamp(Def.Count, 1, 6);
		for (int32 i = 0; i < N; ++i) { Order.Add(Def.Positions[i].Position); }
	}
	const int32 Count = FMath::Max(1, Order.Num());

	TArray<ASnorkelerCharacter*> Roster;
	int32 Index = GetPositionRoster(C, Roster);
	if (Index == INDEX_NONE)
	{
		// Not on the roster yet (mid-spawn): still deterministic, still different per bot.
		Index = static_cast<int32>(GetTypeHash(NameOf(C)) % static_cast<uint32>(Count));
	}

	// The dealing order is the formation's table order, except that a human at the head of the roster
	// with a preferred position takes that position and the table closes up behind it. Every bot sorts
	// the same roster and reads the same pawn property, so the whole team still agrees on the line-up;
	// with no human on the side (or no preference) the order is exactly the table, as it always was.
	// A coach-mode override's own order gets the same treatment; a preference it does not field is ignored.
	const ASnorkelerCharacter* const Head = (Roster.Num() > 0) ? Roster[0] : nullptr;
	// A stand-in at the head plays the subbed-off human's preference, not its own.
	const ASnorkelerCharacter* const HeadHuman = (Head && Head->SubStandInFor.IsValid()) ? Head->SubStandInFor.Get() : Head;
	if (Head && HeadHuman
		&& (Cast<ASnorkelerAIController>(Head->GetController()) == nullptr || Head->SubStandInFor.IsValid())
		&& HeadHuman->PreferredPosition != EUwhPreferredPosition::Any)
	{
		const EUwhPosition Preferred = ResolvePreferredPosition(GetTeamFormation(C), HeadHuman->PreferredPosition);
		int32 From = 0;
		while (From < Count && Order[From] != Preferred) { ++From; }
		if (From < Count)
		{
			for (int32 Slot = From; Slot > 0; --Slot) { Order[Slot] = Order[Slot - 1]; }
			Order[0] = Preferred;
		}
	}
	// More swimmers than the formation has positions: wrap, so an 8-a-side scratch game still works.
	return Order[Index % Count];
}

bool ASnorkelerAIController::GetPositionDef(const ASnorkelerCharacter* C, EUwhPosition Position,
	FSnorkelerAiPositionDef& Out) const
{
	const EUwhFormation Formation = GetTeamFormation(C);
	const EUwhTeam Team = C ? C->GetTeam() : (Swimmer.IsValid() ? Swimmer->GetTeam() : EUwhTeam::White);

	if (const UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(GetWorld()))
	{
		FUwhSlotXY Loose, TeamCarries, OpponentCarries;
		bool bCycles = false;
		bool bDeepSwingStarter = false;
		bool bSwingReceiver = false;
		EUwhPositionClass Cls = EUwhPositionClass::Forward;
		if (Playbook->GetPositionSlots(Team, Formation, Position, Loose, TeamCarries, OpponentCarries,
			bCycles, bDeepSwingStarter, bSwingReceiver, Cls))
		{
			Out.Position = Position;
			Out.Class = Cls;
			Out.Loose.Ahead = Loose.Ahead;
			Out.Loose.Side = Loose.Side;
			Out.TeamCarries.Ahead = TeamCarries.Ahead;
			Out.TeamCarries.Side = TeamCarries.Side;
			Out.OpponentCarries.Ahead = OpponentCarries.Ahead;
			Out.OpponentCarries.Side = OpponentCarries.Side;
			Out.bStrongSideCycles = bCycles;
			Out.bDeepSwingStarter = bDeepSwingStarter;
			Out.bSwingReceiver = bSwingReceiver;
			return true;
		}
		// It said no. With a formation override in force that is an answer - a custom line-up may
		// simply not field this position - so take it. Without one it can only mean "no play loaded",
		// and the built-in table below is the answer.
		if (Playbook->GetFormationOverride(Team) != nullptr) { return false; }
	}

	if (const FSnorkelerAiPositionDef* Def = SnorkelerAiFindPosition(Formation, Position))
	{
		Out = *Def;
		return true;
	}
	return false;
}

EUwhPosition ASnorkelerAIController::PositionOf(const ASnorkelerCharacter* C) const
{
	if (!C) { return EUwhPosition::LF; }
	if (const ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(C->GetController()))
	{
		return AI->AssignedPosition;   // may have been pinned by hand in the editor
	}
	return ComputePositionFor(C);      // the human has no AI controller
}

EUwhPositionClass ASnorkelerAIController::ClassOf(const ASnorkelerCharacter* C) const
{
	if (!C) { return EUwhPositionClass::Forward; }
	FSnorkelerAiPositionDef Def;
	return GetPositionDef(C, PositionOf(C), Def) ? Def.Class : EUwhPositionClass::Forward;
}

EUwhAiRole ASnorkelerAIController::RoleForClass(EUwhPositionClass InClass)
{
	// AiRole survives as the coarse "which half of the team" answer older code asks for. Wings play
	// as mids but work off the puck like forwards, so they fall on the Forward side.
	switch (InClass)
	{
	case EUwhPositionClass::Centre:
	case EUwhPositionClass::Back:
	case EUwhPositionClass::FullBack:
		return EUwhAiRole::Back;
	case EUwhPositionClass::Forward:
	case EUwhPositionClass::Wing:
	default:
		return EUwhAiRole::Forward;
	}
}

void ASnorkelerAIController::AssignPosition(ASnorkelerCharacter* Me)
{
	if (!Me) { return; }
	TArray<ASnorkelerCharacter*> Roster;
	const int32 Index = GetPositionRoster(Me, Roster);
	PositionTeamSize = Roster.Num();
	if (!bAutoAssignPosition) { return; }

	const EUwhPosition NewPos = ComputePositionFor(Me);
	const bool bChanged = (NewPos != AssignedPosition) || !bPositionLogged;
	AssignedPosition = NewPos;

	// Keep the legacy role in step with the position's class, unless it has been pinned by hand.
	if (bAutoAssignRole)
	{
		AiRole = RoleForClass(ClassOf(Me));
		bRoleLogged = true;
	}

	if (bChanged)
	{
		bPositionLogged = true;
		UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: position %s (%s), %d of %d on %s, formation %s"),
			*NameOf(Me), UwhPositionName(AssignedPosition),
			UwhPositionClassName(ClassOf(Me)), Index + 1, Roster.Num(),
			UwhTeamName(Me->GetTeam()), UwhFormationName(GetTeamFormation(Me)));
	}
}

// ---------------------------------------------------------------------------
// H. Field geometry: walls, strong side, corners, thirds
// ---------------------------------------------------------------------------
FBox ASnorkelerAIController::GetBasin(const ASnorkelerCharacter* Me) const
{
	// "The walls" are the arena's kerb barrier when the game mode has one (the pitch sits in a
	// 25 m pool, so the pool walls are 5 m outside the play); the basin is the fallback.
	if (const UWorld* W = GetWorld())
	{
		if (const ASnorkelerGameMode* GM = W->GetAuthGameMode<ASnorkelerGameMode>())
		{
			if (GM->UsesArena()) { return GM->GetArena(); }
		}
	}
	if (Me)
	{
		if (const USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
		{
			if (MC->bHasWater) { return MC->WaterBounds; }
		}
	}
	if (const ASnorkelerGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<ASnorkelerGameMode>() : nullptr) { return GM->GetPoolBounds(); }
	return FBox(FallbackPoolMin, FallbackPoolMax);
}

float ASnorkelerAIController::GetSideWallDistance(const ASnorkelerCharacter* Me, const FVector& P,
	FVector& OutToWall) const
{
	// The SIDE walls are the long ones, at pool Y 0 and Y 2500 (the end walls are X 0 / 5000).
	const FBox B = GetBasin(Me);
	const double LowGap = P.Y - B.Min.Y;
	const double HighGap = B.Max.Y - P.Y;
	if (LowGap <= HighGap)
	{
		OutToWall = FVector(0.0, -1.0, 0.0);
		return static_cast<float>(FMath::Max(0.0, LowGap));
	}
	OutToWall = FVector(0.0, 1.0, 0.0);
	return static_cast<float>(FMath::Max(0.0, HighGap));
}

FVector ASnorkelerAIController::GetStrongSideDir(const ASnorkelerCharacter* Me, const FVector& P) const
{
	FVector ToWall = FVector(0.0, 1.0, 0.0);
	GetSideWallDistance(Me, P, ToWall);
	return ToWall;
}

FVector ASnorkelerAIController::GetOwnGoalPoint(const ASnorkelerCharacter* Me) const
{
	const EUwhTeam MyTeam = Me ? Me->GetTeam() : EUwhTeam::Black;
	const double X = static_cast<double>((MyTeam == EUwhTeam::White) ? WestGoalX : EastGoalX);
	double FloorZ = FallbackPoolMin.Z;
	if (Me)
	{
		if (const USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
		{
			if (MC->bHasWater) { FloorZ = MC->WaterBounds.Min.Z; }
		}
	}
	return FVector(X, static_cast<double>(GoalY), FloorZ);
}

EUwhThird ASnorkelerAIController::GetThird(const ASnorkelerCharacter* Me, const FVector& P) const
{
	const FVector OwnGoal = GetOwnGoalPoint(Me);
	const FVector Goal = GetAttackGoalPoint(Me);
	const FVector A = GetAttackDir(Me);
	// Distance up the attack line from our own goal line. Scale ThirdLength proportionally with court
	// length so it stays one real third on any court (exact value unchanged on 2500 cm standard).
	const double Along = FVector::DotProduct(P - OwnGoal, A);
	const double Span = FMath::Max(1.0, FVector::DotProduct(Goal - OwnGoal, A));
	const double Third = static_cast<double>(FMath::Clamp(ThirdLength, 50.f, 100000.f)) * (Span / 2500.0);

	if (Along < Third)          { return EUwhThird::Defensive; }
	if (Along > Span - Third)   { return EUwhThird::Offensive; }
	return EUwhThird::Centre;
}

bool ASnorkelerAIController::IsInCorner(const ASnorkelerCharacter* Me, const FVector& P, bool bOurEnd,
	FVector& OutCorner) const
{
	OutCorner = P;
	const FBox B = GetBasin(Me);
	// Our end is the end wall behind the goal we defend; theirs is behind the goal we attack.
	const FVector Ref = bOurEnd ? GetOwnGoalPoint(Me) : GetAttackGoalPoint(Me);
	const double EndX = (FMath::Abs(Ref.X - B.Min.X) <= FMath::Abs(Ref.X - B.Max.X)) ? B.Min.X : B.Max.X;

	const double R = static_cast<double>(FMath::Max(1.f, CornerRadius));
	const double Ys[2] = { B.Min.Y, B.Max.Y };
	for (int32 i = 0; i < 2; ++i)
	{
		const FVector Corner(EndX, Ys[i], P.Z);
		if (FVector::Dist2D(Corner, P) <= R)
		{
			OutCorner = Corner;
			return true;
		}
	}
	return false;
}

bool ASnorkelerAIController::IsWallStacked(const ASnorkelerCharacter* Me, const FVector& P) const
{
	FVector ToWall = FVector(0.0, 1.0, 0.0);
	const float WallDist = GetSideWallDistance(Me, P, ToWall);
	if (WallDist > FMath::Max(1.f, WallAffinityDistance)) { return false; }

	const double R = static_cast<double>(FMath::Max(1.f, WallStackRadius));
	int32 N = 0;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Opponents)
	{
		const ASnorkelerCharacter* O = W.Get();
		if (!O) { continue; }
		const FVector Off = O->GetActorLocation() - P;
		if (FVector::DotProduct(FVector(Off.X, Off.Y, 0.0), ToWall) < -50.0) { continue; }  // open-water side
		if (FVector::Dist2D(O->GetActorLocation(), P) <= R) { ++N; }
	}
	return N >= FMath::Max(1, WallStackCount);
}

void ASnorkelerAIController::UpdateFieldContext(const ASnorkelerCharacter* Me, const FVector& PuckLoc)
{
	FVector ToWall = FVector(0.0, 1.0, 0.0);
	TickWallDist = GetSideWallDistance(Me, PuckLoc, ToWall);
	TickStrongSide = ToWall;
	TickThird = GetThird(Me, PuckLoc);
	bTickWallStacked = IsWallStacked(Me, PuckLoc);

	FVector Corner = PuckLoc;
	bTickOwnCorner = IsInCorner(Me, PuckLoc, /*bOurEnd=*/true, Corner);
	if (bTickOwnCorner)
	{
		TickCorner = Corner;
		bTickTheirCorner = false;
	}
	else
	{
		bTickTheirCorner = IsInCorner(Me, PuckLoc, /*bOurEnd=*/false, Corner);
		TickCorner = bTickTheirCorner ? Corner : PuckLoc;
	}
}

// ---------------------------------------------------------------------------
// H. Swings
// ---------------------------------------------------------------------------
void ASnorkelerAIController::PinPosition(EUwhPosition Position)
{
	bAutoAssignPosition = false;
	AssignedPosition = Position;
	bPositionLogged = true;
	ASnorkelerCharacter* Me = Cast<ASnorkelerCharacter>(GetPawn());
	if (bAutoAssignRole && Me)
	{
		AiRole = RoleForClass(ClassOf(Me));
		bRoleLogged = true;
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: position pinned to %s (%s)"),
		Me ? *NameOf(Me) : *GetName(), UwhPositionName(AssignedPosition),
		Me ? UwhPositionClassName(ClassOf(Me)) : TEXT("?"));
}

void ASnorkelerAIController::RefreshAssignedPosition()
{
	bPositionLogged = false;
	PositionTeamSize = 0;
	AssignPosition(Swimmer.Get());
	// The held slot belongs to the old shape.
	bHasSlot = false;
	CurrentSlotName.Reset();
}

void ASnorkelerAIController::NotifySwingPass(bool bDeep, FVector OpenDir)
{
	// The puck is still in flight: arm the offer, and start the carry in Tick once it is on my stick.
	bSwingPending = true;
	SwingPendingTimer = SwingPassWindowSeconds;
	bSwingWasDeep = bDeep;
	OpenDir.Z = 0.0;
	SwingCarryDir = OpenDir.GetSafeNormal();
	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: a %s swing is coming - will carry it across for %.1f s"),
		*NameOf(Swimmer.Get()), bSwingWasDeep ? TEXT("deep") : TEXT("lateral"),
		FMath::Max(0.f, SwingCarrySeconds));
}

ASnorkelerCharacter* ASnorkelerAIController::FindSwingTarget(const ASnorkelerCharacter* Me,
	FVector& OutAimPoint, float& OutDist, bool& bOutDeep) const
{
	OutAimPoint = FVector::ZeroVector;
	OutDist = 0.f;
	bOutDeep = false;
	if (!Me) { return nullptr; }

	const FVector MyStick = Me->GetStickPoint();
	const FVector A = GetAttackDir(Me);
	// The OPEN side is away from the strong side: a swing moves the puck to where the water is.
	const FVector Open = -TickStrongSide;
	const float PassRange = FMath::Max(50.f, Me->GetSkills().FlickDistance * PassRangeFactor);

	// Deep window: SwingAngleMin..SwingAngleMax degrees BACK from A, i.e. 180-Max .. 180-Min off A.
	const float DeepLo = FMath::Clamp(180.f - FMath::Max(SwingAngleMin, SwingAngleMax), 0.f, 180.f);
	const float DeepHi = FMath::Clamp(180.f - FMath::Min(SwingAngleMin, SwingAngleMax), 0.f, 180.f);
	// Lateral window: straight across, within SwingLateralHalfAngle of 90 deg off A.
	const float LatLo = FMath::Clamp(90.f - FMath::Abs(SwingLateralHalfAngle), 0.f, 180.f);
	const float LatHi = FMath::Clamp(90.f + FMath::Abs(SwingLateralHalfAngle), 0.f, 180.f);

	ASnorkelerCharacter* Best = nullptr;
	float BestScore = -TNumericLimits<float>::Max();
	FVector BestAim = FVector::ZeroVector;
	float BestDist = 0.f;
	bool bBestDeep = false;

	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
	{
		ASnorkelerCharacter* Mate = W.Get();
		if (!Mate || !IsDownOrDiving(Mate)) { continue; }
		if (BreathFractionOf(Mate) < FMath::Max(LowBreathFraction + 0.15f, 0.4f)) { continue; }

		// Aim the same way a handoff does: in front of their blade, led by where they are going.
		const FVector MateStick = Mate->GetStickPoint();
		FVector Face = MateStick - Mate->GetActorLocation();
		Face.Z = 0.0;
		Face = Face.GetSafeNormal();
		if (Face.IsNearlyZero()) { Face = Mate->GetActorForwardVector().GetSafeNormal2D(); }
		if (Face.IsNearlyZero()) { Face = FVector::ForwardVector; }

		FVector MateVel = Mate->GetVelocity();
		MateVel.Z = 0.0;

		FVector Aim = MateStick
			+ Face * static_cast<double>(PassAimAhead)
			+ MateVel * static_cast<double>(FMath::Max(0.f, PassLeadSeconds));
		Aim.Z = MyStick.Z;

		FVector Lane = Aim - MyStick;
		Lane.Z = 0.0;
		const float D = static_cast<float>(Lane.Size());
		if (D < 40.f || D > PassRange) { continue; }

		// It has to actually go to the OPEN side - a "swing" into the wall is not a swing.
		if (FVector::DotProduct(Lane.GetSafeNormal2D(), Open) <= 0.1) { continue; }

		const float Angle = SnorkelerAiAngleBetween2D(Lane, A);
		const bool bDeepWindow = (Angle >= DeepLo && Angle <= DeepHi);
		const bool bLatWindow = (Angle >= LatLo && Angle <= LatHi);
		if (!bDeepWindow && !bLatWindow) { continue; }

		if (!IsLaneSafe(MyStick, Aim)) { continue; }

		// Prefer the man who is furthest into the open water, and prefer the designated receivers:
		// the weak-side wing / forward for a lateral swing, the deepest back for a deep one.
		FSnorkelerAiPositionDef Def;
		const bool bHasDef = GetPositionDef(Mate, PositionOf(Mate), Def);
		const bool bDeep = (Angle >= FMath::Clamp(SwingDeepAngle, 0.f, 180.f))
			|| (bHasDef && Def.bDeepSwingStarter && bDeepWindow);
		float Score = static_cast<float>(FVector::DotProduct(
			Mate->GetActorLocation() - Me->GetActorLocation(), Open));
		if (bHasDef)
		{
			if (Def.bSwingReceiver && !bDeep)    { Score += 200.f; }
			if (Def.bDeepSwingStarter && bDeep)  { Score += 200.f; }
		}

		if (Score > BestScore)
		{
			BestScore = Score;
			Best = Mate;
			BestAim = Aim;
			BestDist = D;
			bBestDeep = bDeep;
		}
	}

	if (Best)
	{
		OutAimPoint = BestAim;
		OutDist = BestDist;
		bOutDeep = bBestDeep;
	}
	return Best;
}

bool ASnorkelerAIController::TrySwing(ASnorkelerCharacter* Me, bool& bOutDeep)
{
	bOutDeep = false;
	if (!Me || !Me->CarriedPuck.IsValid() || !Me->IsAtPoolBottom()) { return false; }

	FVector Aim = FVector::ZeroVector;
	float Dist = 0.f;
	ASnorkelerCharacter* Mate = FindSwingTarget(Me, Aim, Dist, bOutDeep);
	if (!Mate) { return false; }

	const FVector MyStick = Me->GetStickPoint();
	FVector ToAim = Aim - MyStick;
	ToAim.Z = 0.0;
	if (!ToAim.IsNearlyZero())
	{
		SetControlRotation(FRotator(0.f, static_cast<float>(ToAim.Rotation().Yaw), 0.f));
	}

	const float BumpRange = FMath::Max(10.f, Me->GetSkills().BumpDistance);
	const bool bFlickIt = (Dist > BumpRange);
	Me->ReleasePuckWithStick(bFlickIt);

	// Tell the receiver to keep the swing going rather than turning straight back at the goal.
	if (ASnorkelerAIController* MateAI = Cast<ASnorkelerAIController>(Mate->GetController()))
	{
		// Hand over the open-water direction as I see it, so the receiver keeps the swing going the
		// same way across the pool rather than re-deriving it off its own nearest wall.
		MateAI->NotifySwingPass(bOutDeep, -TickStrongSide);
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: swing (%s) to %s at %.0f cm (%s)"),
		*NameOf(Me), bOutDeep ? TEXT("deep") : TEXT("lateral"), *NameOf(Mate), Dist,
		bFlickIt ? TEXT("flick") : TEXT("bump"));

	// The drive is over either way.
	bInWallDrive = false;
	WallDriveTimer = 0.f;
	return true;
}

bool ASnorkelerAIController::ShouldLookForSwing(const ASnorkelerCharacter* Me, const FVector& PuckLoc,
	bool bThreatened) const
{
	if (!Me) { return false; }

	// 1. A wall drive that has been contained: 2.5 s of pushing for less than 60 cm of ground.
	if (bInWallDrive && WallDriveTimer >= FMath::Max(0.f, WallStallSeconds))
	{
		const FVector A = GetAttackDir(Me);
		const float Along = static_cast<float>(FVector::DotProduct(PuckLoc, A));
		if (Along - WallDriveStartAlong < FMath::Max(0.f, WallStallProgress)) { return true; }
	}

	// 2. The forward lane is blocked.
	if (bThreatened)
	{
		const FVector MyStick = Me->GetStickPoint();
		FVector GoalDir = GetAttackGoalPoint(Me) - MyStick;
		GoalDir.Z = 0.0;
		GoalDir = GoalDir.GetSafeNormal();
		if (!GoalDir.IsNearlyZero())
		{
			const float BumpRange = FMath::Max(10.f, Me->GetSkills().BumpDistance);
			if (!IsLaneSafe(MyStick, MyStick + GoalDir * static_cast<double>(BumpRange))) { return true; }
		}
	}

	// 3. Zone rule: outside the offensive third, swing when the wall is stacked, push when it is not.
	if (TickThird != EUwhThird::Offensive && bTickWallStacked) { return true; }

	// 4. Our own corner: the exit is up the wall or a 45 deg pass out of it, never a curl through the
	//    open water in front of our goal.
	if (bTickOwnCorner && bThreatened) { return true; }

	return false;
}

FVector ASnorkelerAIController::PredictOpponentSwingPoint(const ASnorkelerCharacter* Me, const FVector& PuckLoc) const
{
	// Their attack direction is the mirror of mine; their open side is the mirror of the strong side.
	const FVector TheirA = -GetAttackDir(Me);
	const FVector Open = -TickStrongSide;
	// A swing leaves about 120 deg off their attack line toward the open water.
	const FVector Lane = (TheirA * FMath::Cos(FMath::DegreesToRadians(120.f))
		+ Open * FMath::Sin(FMath::DegreesToRadians(120.f))).GetSafeNormal2D();
	FVector P = PuckLoc + (Lane.IsNearlyZero() ? Open : Lane)
		* static_cast<double>(FMath::Max(50.f, SwingCutDistance));
	P.Z = PuckLoc.Z;
	return P;
}

// ---------------------------------------------------------------------------
// H. Position slots
// ---------------------------------------------------------------------------
FVector ASnorkelerAIController::BuildPositionSlot(const ASnorkelerCharacter* Me, const FVector& Anchor,
	const FVector& A, const FVector& StrongSide, EUwhPosition Position, EUwhFormationMode Mode,
	FString& OutName) const
{
	OutName = FString(UwhPositionName(Position));

	// Through GetPositionDef, so a coach-mode formation override is honoured here and nowhere else.
	FSnorkelerAiPositionDef Def;
	const bool bHasDef = GetPositionDef(Me, Position, Def);
	FSnorkelerAiSlotXY XY;
	if (bHasDef)
	{
		switch (Mode)
		{
		case EUwhFormationMode::Receive: XY = Def.TeamCarries;      break;
		case EUwhFormationMode::Cover:   XY = Def.OpponentCarries;  break;
		case EUwhFormationMode::Formation:
		default:                         XY = Def.Loose;            break;
		}
	}

	// The weak-side swing receiver drops off the wall into the open water while the puck is on a wall
	// and one of ours has it: SwingSlotAngle back from the puck, SwingSlotDistance out.
	if (bHasDef && Def.bSwingReceiver
		&& (Mode == EUwhFormationMode::Receive || Mode == EUwhFormationMode::Formation)
		&& TickWallDist <= FMath::Max(1.f, WallAffinityDistance))
	{
		const float Ang = FMath::Clamp(SwingSlotAngle, 0.f, 90.f);
		const FVector Open = -StrongSide;
		const FVector Dir = (-A * static_cast<double>(FMath::Cos(FMath::DegreesToRadians(Ang)))
			+ Open * static_cast<double>(FMath::Sin(FMath::DegreesToRadians(Ang)))).GetSafeNormal2D();
		if (!Dir.IsNearlyZero())
		{
			FVector P = Anchor + Dir * static_cast<double>(FMath::Max(50.f, SwingSlotDistance));
			P.Z = Anchor.Z;
			OutName = TEXT("swing-recv");
			return ClampSlot(Me, P);
		}
	}

	FVector P = Anchor
		+ A * static_cast<double>(XY.Ahead)
		+ StrongSide * static_cast<double>(XY.Side);
	P.Z = Anchor.Z;
	return ClampSlot(Me, P);
}

FVector ASnorkelerAIController::ChoosePositionSlot(const ASnorkelerCharacter* Me, const FVector& Anchor,
	EUwhFormationMode Mode, FString& OutName) const
{
	OutName.Reset();
	if (!Me) { return Anchor; }

	ASnorkelerCharacter* MePtr = const_cast<ASnorkelerCharacter*>(Me);

	const FVector A = GetAttackDir(Me);
	const FVector S = TickStrongSide;

	// Everybody on my side who is holding shape this tick, in name order so every bot runs the same
	// greedy over the same list and arrives at the same answer.
	TArray<FSnorkelerRank> Group;
	for (const TWeakObjectPtr<ASnorkelerCharacter>& W : FormationMembers)
	{
		ASnorkelerCharacter* C = W.Get();
		if (!IsValid(C)) { continue; }
		FSnorkelerRank R;
		R.Who = C;
		R.Name = NameOf(C);
		Group.Add(R);
	}
	if (!Group.ContainsByPredicate([MePtr](const FSnorkelerRank& R) { return R.Who == MePtr; }))
	{
		FSnorkelerRank R;
		R.Who = MePtr;
		R.Name = NameOf(Me);
		Group.Add(R);
	}
	Group.Sort([](const FSnorkelerRank& L, const FSnorkelerRank& R)
	{
		return L.Name.Compare(R.Name, ESearchCase::CaseSensitive) < 0;
	});

	// One slot per swimmer: their own position's slot for this mode.
	TArray<FVector> Points;
	TArray<FString> Names;
	Points.Reserve(Group.Num());
	Names.Reserve(Group.Num());
	for (const FSnorkelerRank& R : Group)
	{
		FString N;
		Points.Add(BuildPositionSlot(Me, Anchor, A, S, PositionOf(R.Who), Mode, N));
		Names.Add(N);
	}
	if (Points.Num() == 0) { return ClampSlot(Me, Anchor); }

	// ---- overrides. Each one replaces ONE swimmer's slot, chosen deterministically (nearest, ties
	// broken by the name order the group is already in), so every bot works out the same override.
	auto ClaimNearest = [&Group, &Points, &Names](const FVector& Where, bool bForwardsOnly,
		const TCHAR* SlotName, const ASnorkelerAIController* Self) -> int32
	{
		int32 BestI = INDEX_NONE;
		float BestD = TNumericLimits<float>::Max();
		for (int32 i = 0; i < Group.Num(); ++i)
		{
			if (!Group[i].Who) { continue; }
			if (bForwardsOnly && Self)
			{
				const EUwhPositionClass Cls = Self->ClassOf(Group[i].Who);
				if (Cls != EUwhPositionClass::Forward && Cls != EUwhPositionClass::Wing) { continue; }
			}
			const float D = Dist2Df(Group[i].Who->GetActorLocation(), Where);
			if (D < BestD - 0.01f) { BestD = D; BestI = i; }
		}
		if (BestI == INDEX_NONE)
		{
			// Nobody of that class available: take whoever is nearest, rather than leaving it empty.
			for (int32 i = 0; i < Group.Num(); ++i)
			{
				if (!Group[i].Who) { continue; }
				const float D = Dist2Df(Group[i].Who->GetActorLocation(), Where);
				if (D < BestD - 0.01f) { BestD = D; BestI = i; }
			}
		}
		if (BestI != INDEX_NONE && Points.IsValidIndex(BestI))
		{
			Points[BestI] = Where;
			Names[BestI] = FString(SlotName);
		}
		return BestI;
	};

	const FBox Basin = GetBasin(Me);
	const FVector PoolCentre((Basin.Min.X + Basin.Max.X) * 0.5, (Basin.Min.Y + Basin.Max.Y) * 0.5, Anchor.Z);

	if (bTickOwnCorner || bTickTheirCorner)
	{
		// The containment slot: out of the corner toward the centre of the pool, between the puck and
		// the open water. It is filled FIRST and never left empty - it is what stops the breakaway.
		FVector OutOfCorner = PoolCentre - TickCorner;
		OutOfCorner.Z = 0.0;
		OutOfCorner = OutOfCorner.GetSafeNormal();
		if (OutOfCorner.IsNearlyZero()) { OutOfCorner = GetAttackDir(Me); }
		FVector Contain = TickCorner + OutOfCorner * static_cast<double>(FMath::Max(50.f, CornerContainDistance));
		Contain.Z = Anchor.Z;
		Contain = ClampSlot(Me, Contain);
		const int32 Contained = ClaimNearest(Contain, /*bForwardsOnly=*/bTickTheirCorner, TEXT("contain"), this);

		if (bTickOwnCorner)
		{
			// Defending our own corner: a forward waits up the WALL for the exit pass, tight to it.
			const FVector Wall = TickStrongSide;
			FVector Exit = TickCorner
				+ GetAttackDir(Me) * static_cast<double>(FMath::Max(50.f, CornerExitDistance))
				- Wall * static_cast<double>(FMath::Max(0.f, CornerWallBand));
			Exit.Z = Anchor.Z;
			Exit = ClampSlot(Me, Exit);
			// Never give the same swimmer both jobs.
			int32 BestI = INDEX_NONE;
			float BestD = TNumericLimits<float>::Max();
			for (int32 i = 0; i < Group.Num(); ++i)
			{
				if (i == Contained || !Group[i].Who) { continue; }
				const EUwhPositionClass Cls = ClassOf(Group[i].Who);
				if (Cls != EUwhPositionClass::Forward && Cls != EUwhPositionClass::Wing) { continue; }
				const float D = Dist2Df(Group[i].Who->GetActorLocation(), Exit);
				if (D < BestD - 0.01f) { BestD = D; BestI = i; }
			}
			if (BestI != INDEX_NONE && Points.IsValidIndex(BestI))
			{
				Points[BestI] = Exit;
				Names[BestI] = TEXT("wall-exit");
			}
		}
	}
	else if (Mode == EUwhFormationMode::Cover && TickWallDist <= FMath::Max(1.f, WallAffinityDistance)
		&& bTickWallStacked)
	{
		// They have it on the wall and we have it contained: the nearest of our forwards steps into
		// the lane their swing would take.
		FVector Cut = PredictOpponentSwingPoint(Me, Anchor);
		Cut.Z = Anchor.Z;
		Cut = ClampSlot(Me, Cut);
		ClaimNearest(Cut, /*bForwardsOnly=*/true, TEXT("cut-swing"), this);
	}

	// ---- nearest-slot greedy, exactly as layer G does it, so two bots never share a slot.
	int32 MyIndex = INDEX_NONE;
	for (int32 i = 0; i < Group.Num(); ++i)
	{
		if (Group[i].Who == MePtr) { MyIndex = i; break; }
	}

	TArray<bool> SlotTaken;
	SlotTaken.Init(false, Points.Num());
	TArray<bool> Done;
	Done.Init(false, Group.Num());

	int32 MySlot = INDEX_NONE;
	// With formation positions each swimmer's slot IS their position (Points[i] was built from
	// PositionOf(Group[i])), and the overrides above already replaced specific members' slots. The
	// nearest-slot greedy below is only for the legacy role-slot mode: run on top of positions it
	// handed a right back the centre-forward's slot whenever that happened to be nearer (seen in
	// the 3-3 study: "RB holding Position(CF)"), which is exactly the stacking it was meant to stop.
	const bool bFixedByPosition = bUseFormationPositions && Points.IsValidIndex(MyIndex);
	const int32 Steps = bFixedByPosition ? 0 : FMath::Min(Group.Num(), Points.Num());
	if (bFixedByPosition) { MySlot = MyIndex; }
	for (int32 Step = 0; Step < Steps; ++Step)
	{
		int32 BestM = INDEX_NONE;
		int32 BestS = INDEX_NONE;
		float BestD = TNumericLimits<float>::Max();
		for (int32 m = 0; m < Group.Num(); ++m)
		{
			if (Done[m] || !Group[m].Who) { continue; }
			for (int32 s = 0; s < Points.Num(); ++s)
			{
				if (SlotTaken[s]) { continue; }
				const float D = Dist2Df(Group[m].Who->GetActorLocation(), Points[s]);
				if (D < BestD - 0.01f) { BestD = D; BestM = m; BestS = s; }
			}
		}
		if (BestM == INDEX_NONE || BestS == INDEX_NONE) { break; }
		Done[BestM] = true;
		SlotTaken[BestS] = true;
		if (BestM == MyIndex) { MySlot = BestS; break; }
	}

	if (MySlot == INDEX_NONE)
	{
		float BestD = TNumericLimits<float>::Max();
		for (int32 s = 0; s < Points.Num(); ++s)
		{
			const float D = Dist2Df(Me->GetActorLocation(), Points[s]);
			if (D < BestD) { BestD = D; MySlot = s; }
		}
	}
	MySlot = FMath::Clamp(MySlot, 0, Points.Num() - 1);
	OutName = Names[MySlot];
	return Points[MySlot];
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
APuckActor* ASnorkelerAIController::FindPuck()
{
	if (APuckActor* Cached = CachedPuck.Get())
	{
		return Cached;
	}
	UWorld* World = GetWorld();
	if (!World) { return nullptr; }

	const FVector From = GetPawn() ? GetPawn()->GetActorLocation() : FVector::ZeroVector;
	APuckActor* Best = nullptr;
	double BestD2 = TNumericLimits<double>::Max();
	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		APuckActor* P = *It;
		if (!P) { continue; }
		const double D2 = FVector::DistSquared(From, P->GetActorLocation());
		if (D2 < BestD2) { BestD2 = D2; Best = P; }
	}
	CachedPuck = Best;
	return Best;
}

FBox ASnorkelerAIController::GetPlayBounds(const ASnorkelerCharacter* Me) const
{
	const FBox Box = GetBasin(Me);
	// Inside the kerb the inset only has to keep the capsule off the barrier; the 200 cm pool
	// inset (a swimmer pushing into a pool wall at the surface is the climb-out gesture) does not
	// apply to a 40 cm kerb, and would keep every bot 2 m off the wall play we want.
	bool bArena = false;
	if (const UWorld* W = GetWorld())
	{
		if (const ASnorkelerGameMode* GM = W->GetAuthGameMode<ASnorkelerGameMode>()) { bArena = GM->UsesArena(); }
	}
	const double Inset = static_cast<double>(FMath::Max(0.f, bArena ? ArenaBoundsInset : BoundsInset));
	// Only the walls matter; the floor and the surface are the movement component's business.
	return FBox(FVector(Box.Min.X + Inset, Box.Min.Y + Inset, Box.Min.Z),
	            FVector(Box.Max.X - Inset, Box.Max.Y - Inset, Box.Max.Z));
}

FVector ASnorkelerAIController::GetAttackGoalPoint(const ASnorkelerCharacter* Me) const
{
	// White defends the WEST goal and attacks the east one; Black is the mirror. Bots play on either
	// team, so this is always asked of the pawn rather than assumed.
	const EUwhTeam MyTeam = Me ? Me->GetTeam() : EUwhTeam::Black;
	const double X = static_cast<double>((MyTeam == EUwhTeam::White) ? EastGoalX : WestGoalX);

	double FloorZ = FallbackPoolMin.Z;
	if (Me)
	{
		if (const USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
		{
			if (MC->bHasWater) { FloorZ = MC->WaterBounds.Min.Z; }
		}
	}
	return FVector(X, static_cast<double>(GoalY), FloorZ);
}

void ASnorkelerAIController::SetVertical(USnorkelerMovementComponent* MC, bool bDescend, bool bAscend)
{
	// In the 25 m pool, help active bots clear the 40 cm kerb when they end up on the floor
	// in the narrow gap between a kerb and the closer pool wall; 50 m AI behaviour stays untouched.
	if (const ASnorkelerCharacter* Me = Swimmer.Get())
	{
		const UWorld* W = Me->GetWorld();
		const ASnorkelerGameMode* GM = W ? W->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		if (GM && GM->GetPoolSize() == EUwhPoolSize::Pool25m && Me->IsActivePlayer() && !Me->bReferee && !Me->bSpectator)
		{
			const FBox Arena = GetBasin(Me);
			const FVector L = Me->GetActorLocation();
			if (Arena.IsValid && !Arena.IsInsideXY(L) && L.Z < Arena.Min.Z + 95.0)
			{
				bDescend = false;
				bAscend = true;
			}
		}
	}
	// Remembered so a reaction delay can re-issue exactly what was being held.
	bHeldDescend = bDescend;
	bHeldAscend = bAscend;
	if (!MC) { return; }
	// Both, every tick: the flags are held state, so anything not re-asserted must be cleared.
	MC->SetDescendHeld(bDescend);
	MC->SetAscendHeld(bAscend);
}

void ASnorkelerAIController::SteerToward(ASnorkelerCharacter* Me, const FVector& TargetPoint, bool bSprint,
	float InputScale, bool bNoise)
{
	if (!Me) { return; }

	// Keep every target off the walls: at the surface, swimming into one is the climb-out gesture.
	const FBox Bounds = GetPlayBounds(Me);
	FVector Target = TargetPoint;
	Target.X = FMath::Clamp(Target.X, Bounds.Min.X, Bounds.Max.X);
	Target.Y = FMath::Clamp(Target.Y, Bounds.Min.Y, Bounds.Max.Y);

	FVector Dir = Target - Me->GetActorLocation();
	Dir.Z = 0.f;
	if (Dir.SizeSquared() < 1.0)
	{
		// Sitting on the target: hold the current heading rather than spinning on noise.
		Dir = FRotator(0.f, static_cast<float>(GetControlRotation().Yaw), 0.f).Vector();
	}
	Dir = Dir.GetSafeNormal();
	if (Dir.IsNearlyZero()) { Dir = Me->GetActorForwardVector().GetSafeNormal2D(); }
	if (Dir.IsNearlyZero()) { Dir = FVector::ForwardVector; }

	// Aim first, off the CLEAN direction. The control rotation is the line a bump or a flick travels
	// along (ASnorkelerCharacter::GetStickPushDirection), so the wander below must never touch it.
	// Yaw only: pitch would tilt the head-look pose and buys nothing.
	SetControlRotation(FRotator(0.f, static_cast<float>(Dir.Rotation().Yaw), 0.f));

	FVector MoveDir = Dir;
	if (bNoise && SteeringNoiseDegrees > 0.f)
	{
		// Two slow, incommensurate harmonics: a few degrees of wander so the path is not a ruler line.
		const float Offset = SteeringNoiseDegrees * (0.7f * FMath::Sin(NoisePhaseA) + 0.3f * FMath::Sin(NoisePhaseB));
		MoveDir = Dir.RotateAngleAxis(Offset, FVector::UpVector);
	}

	// Go round the water referees, not through them: a short-range repulsion from every referee at a
	// similar depth (they lift off the tile to let play pass underneath, so a big vertical gap means no
	// conflict). Deliberately weak and short - it bends the last metre of a line, it never changes
	// where a bot is going. Together with the referees' own avoidance this is what keeps the
	// referee-player contact metric down (docs/referees.md, "Player avoidance").
	if (RefereeClearance > 0.f)
	{
		const UWorld* W = GetWorld();
		if (const ASnorkelerGameMode* GM = W ? W->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
		{
			const FVector MyLoc = Me->GetActorLocation();
			FVector Push = FVector::ZeroVector;
			for (const ASnorkelerCharacter* Ref : GM->GetReferees())
			{
				if (!IsValid(Ref)) { continue; }
				const FVector RefLoc = Ref->GetActorLocation();
				if (FMath::Abs(RefLoc.Z - MyLoc.Z) > static_cast<double>(RefereeClearanceDepth)) { continue; }
				FVector Away = MyLoc - RefLoc;
				Away.Z = 0.0;
				const float D = static_cast<float>(Away.Size());
				if (D >= RefereeClearance || D < 1.f) { continue; }
				const float Weight = RefereeAvoidGain * FMath::Square(1.f - D / RefereeClearance);
				Push += Away / static_cast<double>(D) * static_cast<double>(Weight);
			}
			if (!Push.IsNearlyZero())
			{
				MoveDir = (MoveDir + Push).GetSafeNormal();
				if (MoveDir.IsNearlyZero()) { MoveDir = Dir; }
			}
		}
	}
	// Coach mode: go round bodies that are not contesting me (see CoachBodyClearance).
	if (TickCoachAvoid != 0 && CoachBodyClearance > 0.f)
	{
		const UWorld* W = GetWorld();
		const ASnorkelerGameMode* GM = W ? W->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		const UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(W);
		if (GM && Book)
		{
			const FVector MyLoc = Me->GetActorLocation();
			const double TargetDist = FVector::Dist2D(MyLoc, Target);
			const EUwhTeam MyTeam = Me->GetTeam();
			FVector Push = FVector::ZeroVector;
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const EUwhTeam Team = (Side == 0) ? MyTeam : UwhOtherTeam(MyTeam);
				const bool bMine = (Side == 0);
				// Cones avoid the side running the play; the play goes round everybody who is not its
				// target (a body at or beyond the steer point never bends the line, so a press still
				// closes on its carrier). A live forward running across the strike stopped RF dead
				// 2.3 m short of the flick meant for him.
				if (TickCoachAvoid == 1 && bMine) { continue; }
				for (const ASnorkelerCharacter* Other : GM->GetTeamPlayers(Team))
				{
					if (!IsValid(Other) || Other == Me) { continue; }
					const FVector OtherLoc = Other->GetActorLocation();
					if (FMath::Abs(OtherLoc.Z - MyLoc.Z) > static_cast<double>(RefereeClearanceDepth)) { continue; }
					FVector To = OtherLoc - MyLoc;
					To.Z = 0.0;
					const double D = To.Size();
					if (D >= CoachBodyClearance || D < 1.0 || D > TargetDist) { continue; }
					const double Ahead = FVector::DotProduct(To / D, Dir);
					if (Ahead <= 0.0) { continue; }
					// Only a body actually IN THE WAY - inside a corridor a bit wider than two swimmers -
					// bends the line. Repelling from bodies merely beside the corridor made a receiver
					// with a defender either side circle away from the puck instead of going past them.
					const double Lateral = (To - Dir * FVector::DotProduct(To, Dir)).Size();
					if (Lateral > CoachBodyCorridor) { continue; }
					// ...and the last stretch to the target is never given up: at the target itself the
					// avoidance is off, blending in again over the following metre.
					const double Near = FMath::Clamp((TargetDist - 80.0) / 200.0, 0.0, 1.0);
					if (Near <= 0.0) { continue; }
					// Sideways, away from the body; dead ahead breaks to my right so two swimmers meeting
					// head-on both keep right and pass.
					FVector Away = -(To - Dir * FVector::DotProduct(To, Dir));
					if (Away.Size() < 15.0) { Away = FVector::CrossProduct(FVector::UpVector, Dir); }
					const double Weight = CoachBodyAvoidGain * Ahead * Near * FMath::Square(1.0 - D / CoachBodyClearance);
					Push += Away.GetSafeNormal() * Weight;
				}
			}
			if (!Push.IsNearlyZero())
			{
				FVector Bent = (MoveDir + Push).GetSafeNormal();
				// Never more than CoachBodyAvoidMaxAngle off the line we actually want. Unclamped, a
				// carrier shadowed by two defenders was pushed a few degrees further every frame and
				// swam a full circle: the wall swing's finisher carried the puck from u 0.54 back to
				// u 0.12 - toward our own goal - at full speed.
				if (!Bent.IsNearlyZero())
				{
					const float Off = SnorkelerAiAngleBetween2D(Dir, Bent);
					if (Off > CoachBodyAvoidMaxAngle)
					{
						const double Sign = (FVector::CrossProduct(Dir, Bent).Z >= 0.0) ? 1.0 : -1.0;
						Bent = Dir.RotateAngleAxis(Sign * CoachBodyAvoidMaxAngle, FVector::UpVector).GetSafeNormal2D();
					}
					if (!Bent.IsNearlyZero()) { MoveDir = Bent; }
				}
			}
		}
	}

	Me->AddMovementInput(MoveDir, FMath::Clamp(InputScale, 0.f, 1.f));

	if (USnorkelerMovementComponent* MC = Me->GetSnorkelerMovement())
	{
		MC->bSprinting = bSprint;
	}

	// Remember it, so a reaction delay starting next frame holds this steering.
	HeldSteerTarget = TargetPoint;
	HeldInputScale = InputScale;
	bHeldSprint = bSprint;
	bHasHeldSteer = true;
}

bool ASnorkelerAIController::UpdateDepth(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	float TargetDist, bool bChaseOrPress)
{
	if (!Me) { return false; }

	const ESwimState Swim = Me->GetSwimState();
	const float Frac = BreathFractionOf(Me);

	// THE depth rule. A player who is down STAYS down and moves along the bottom to wherever he is
	// going - chase, press or slot - for as long as he has air. The old code surfaced whenever the
	// target was further than DiveDistance, which is what produced the yo-yo: by the time the bot
	// arrived overhead the puck had moved, so it went up again and never played the bottom at all.
	if (Swim == ESwimState::Underwater && Frac >= LowBreathFraction)
	{
		SetVertical(MC, true, false);
		return true;
	}

	// At the surface (breathing). Swim there on the top, and dive when it is worth it.
	float DiveAt = DiveDistance;
	if (bChaseOrPress)
	{
		// A puck coming AT us closes faster than we can dive: from the surface it takes ~2.5 s to be
		// on the bottom, and a carrier at 150 cm/s covers 375 cm in that time. Moving the dive point
		// out by the closing speed x the dive time puts the presser on the tile in wait instead of
		// arriving after the puck has gone past.
		FVector ToMe = Me->GetActorLocation() - TickPuckLoc;
		ToMe.Z = 0.0;
		ToMe = ToMe.GetSafeNormal();
		const float Closing = FMath::Max(0.f, static_cast<float>(FVector::DotProduct(PuckVelocity, ToMe)));
		DiveAt += Closing * 2.5f;
	}

	const bool bPuckNear = bTickHasPuck
		&& Dist2Df(Me->GetActorLocation(), TickPuckLoc) <= FMath::Max(0.f, PuckDiveDistance);
	// Normally we top right up before going back down; if the team is short of bodies on the bottom
	// we cut the recovery short instead.
	const bool bTeamShort = (TickTeammatesDown < EffectiveDesiredDown);
	const bool bAirForIt = (Frac >= RecoverBreathFraction)
		|| (bTeamShort && Frac >= EarlyDiveBreathFraction);

	if ((TargetDist <= DiveAt || bPuckNear) && bAirForIt)
	{
		SetVertical(MC, true, false);
		return true;
	}

	SetVertical(MC, false, Swim == ESwimState::Underwater);
	return false;
}

void ASnorkelerAIController::SwimToPoint(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	const FVector& Point, bool bChaseOrPress)
{
	if (!Me) { return; }
	const FVector MyLoc = Me->GetActorLocation();
	const float D = Dist2Df(MyLoc, Point);

	const bool bOnTheBottom = UpdateDepth(Me, MC, D, bChaseOrPress);

	// Bottom travel is at cruise - sprinting along the tile burns the lungful that keeps the bot down
	// in the first place. The one exception is the last stretch of a chase or a press, where the
	// sprint is what wins the puck.
	const bool bSprint = bOnTheBottom
		? (bChaseOrPress && D <= SprintDistance)
		: (D > SprintDistance);

	// Coach mode: arrive rather than fly past. A sprinting receiver reached a flick's landing spot
	// before the puck's pick-up lock ran out, sailed on at 2.4 m/s and orbited it at its turn radius
	// while a teammate took it (the wall swing's LW). Full speed until CoachArriveDistance, then no
	// sprint, a brake over the last stretch, and a hold once the point is inside CoachArriveStopDistance
	// - which for a loose puck is inside the body's own ArmReach, so the pick-up fires whichever way
	// the blade points. (Aiming the body a stick-length short of the puck instead left the receiver
	// 1.6-2.0 m away: the stick sits ~35 degrees off the body axis, so its length is not a distance
	// along the approach.)
	float Scale = 1.f;
	bool bSprintNow = bSprint;
	if (bChaseOrPress && TickCoachAvoid != 0 && CoachArriveDistance > 1.f && D < CoachArriveDistance)
	{
		bSprintNow = bSprint && D > 150.f;
		// Sprint in, brake over the last 90 cm: a taper spread over the whole arrive distance crawled
		// in at a third of cruise and a live defender beat the receiver to the landing spot.
		float Stop = CoachArriveStopDistance;
		// A puck that has STOPPED is not going to be overshot, and standing off it loses it: the
		// pick-up goes to whoever is nearest on the frame the lock expires, so a receiver holding at
		// 80 cm was beaten by every defender willing to close the last stretch. Go and get it.
		if (const APuckActor* P = CachedPuck.Get())
		{
			if (P->GetMotionState() == EPuckMotion::Resting && !P->IsCarried()
				&& Dist2Df(Point, P->GetActorLocation()) < 60.f)
			{
				Stop = FMath::Min(Stop, FMath::Max(0.f, CoachArriveRestStopDistance));
			}
		}
		if (D <= Stop)
		{
			// On the spot: hold it, facing the puck, rather than coasting through. Drifting 20 cm while
			// the puck's pick-up lock ran out was enough to lose a landed pass to a defender's blade.
			// Holding station is not "stuck" either, so the watchdog must not lift the receiver.
			HoldStation(Me, MC, Point);
			StuckTimer = 0.f;
			return;
		}
		Scale = FMath::Clamp((D - Stop) / 90.f, 0.2f, 1.f);
	}

	// Z is irrelevant to SteerToward (it zeroes the direction's Z), but keeping it on our own plane
	// makes the intent obvious: this is a horizontal steer, the vertical axis is UpdateDepth's.
	SteerToward(Me, FVector(Point.X, Point.Y, MyLoc.Z), bSprintNow, Scale);
}

void ASnorkelerAIController::HoldStation(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	const FVector& FaceTarget)
{
	if (!Me) { return; }

	// At the slot: hold the depth, give no movement input at all, and keep the nose on the puck so a
	// pass can be taken on the blade.
	UpdateDepth(Me, MC, 0.f, false);

	FVector Aim = FaceTarget - Me->GetActorLocation();
	Aim.Z = 0.0;
	if (!Aim.IsNearlyZero())
	{
		SetControlRotation(FRotator(0.f, static_cast<float>(Aim.Rotation().Yaw), 0.f));
	}
	if (MC) { MC->bSprinting = false; }

	// Nothing to re-issue if a reaction delay starts next frame: holding station IS the behaviour.
	// (The gate re-asserts the held vertical intent on its own.)
	bHasHeldSteer = false;
	bHeldSprint = false;
}

void ASnorkelerAIController::TickReturnToWall(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	const ASnorkelerGameMode* GM)
{
	if (!Me || !GM) { return; }
	EnterState(EUwhAiState::ReturnToWall);

	// My OWN spot on my wall: the Y I was spawned at, exactly where a teleported restart puts me.
	const FVector MyLoc = Me->GetActorLocation();
	FVector Spot = GM->GetTeamStartLocationAt(Me->GetTeam(), Me->RestartWallY);
	Spot.Z = MyLoc.Z;
	const float D = Dist2Df(MyLoc, Spot);

	// At the surface the whole way: ascend held, never descend. (A held ascend at the surface is
	// harmless; a bot that was on the bottom rises and auto-surfaces.)
	SetVertical(MC, false, true);

	if (D > FMath::Max(1.f, ReturnToWallStopDistance))
	{
		// Arrive easing over the last 2.5 m so the bot settles on the spot; sprint across a long leg.
		// No wander noise: the walls are close and the spot is small.
		const float Scale = FMath::Clamp(D / 250.f, 0.35f, 1.f);
		SteerToward(Me, Spot, D > SprintDistance, Scale, /*bNoise=*/false);
		SetSubState(TEXT("swim"));
	}
	else
	{
		// On the spot: no input, face the centre of the pitch, wait for the buzzer.
		const FBox Arena = GM->GetArena();
		const FVector Centre((Arena.Min.X + Arena.Max.X) * 0.5, (Arena.Min.Y + Arena.Max.Y) * 0.5, MyLoc.Z);
		FVector Aim = Centre - MyLoc;
		Aim.Z = 0.0;
		if (!Aim.IsNearlyZero())
		{
			SetControlRotation(FRotator(0.f, static_cast<float>(Aim.Rotation().Yaw), 0.f));
		}
		if (MC) { MC->bSprinting = false; }
		bHasHeldSteer = false;
		bHeldSprint = false;
		SetSubState(TEXT("wall"));
	}
}

void ASnorkelerAIController::TickBench(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	const ASnorkelerGameMode* GM)
{
	if (!Me) { return; }
	EnterState(EUwhAiState::Bench);
	ReactionTimer = 0.f;
	bHasHeldSteer = false;
	bHeldSprint = false;

	// At the surface the whole way, like the swim back to the wall.
	SetVertical(MC, false, true);
	if (!GM)
	{
		if (MC) { MC->bSprinting = false; }
		SetSubState(TEXT("box"));
		return;
	}

	const FVector MyLoc = Me->GetActorLocation();
	const FVector Spot = GM->GetBenchSpot(Me);
	const float D = Dist2Df(MyLoc, Spot);
	const bool bCalledOff = (Me->GetSubStatus() == EUwhSubStatus::ToBench);

	if (D > 30.f)
	{
		// Not SteerToward: it clamps every target inside the arena kerb, and the box is outside it.
		FVector Dir = Spot - MyLoc;
		Dir.Z = 0.0;
		Dir = Dir.GetSafeNormal();
		if (!Dir.IsNearlyZero())
		{
			SetControlRotation(FRotator(0.f, static_cast<float>(Dir.Rotation().Yaw), 0.f));
			Me->AddMovementInput(Dir, FMath::Clamp(D / 250.f, 0.3f, 1.f));
		}
		if (MC) { MC->bSprinting = bCalledOff && (D > SprintDistance); }
		SetSubState(bCalledOff ? TEXT("to-box") : TEXT("to-spot"));
		return;
	}

	// On the spot: face the pitch and wait.
	const FBox Arena = GM->GetArena();
	FVector Aim = FVector((Arena.Min.X + Arena.Max.X) * 0.5, (Arena.Min.Y + Arena.Max.Y) * 0.5, MyLoc.Z) - MyLoc;
	Aim.Z = 0.0;
	if (!Aim.IsNearlyZero())
	{
		SetControlRotation(FRotator(0.f, static_cast<float>(Aim.Rotation().Yaw), 0.f));
	}
	if (MC) { MC->bSprinting = false; }
	SetSubState(TEXT("box"));
}

void ASnorkelerAIController::SwimToPuck(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const FVector& PuckLoc)
{
	SwimToPoint(Me, MC, PuckLoc, /*bChaseOrPress=*/true);
}

void ASnorkelerAIController::SwimToSupport(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	const FVector& Support, const FVector& FaceTarget)
{
	if (!Me) { return; }
	const FVector MyLoc = Me->GetActorLocation();
	const float D = Dist2Df(MyLoc, Support);

	if (D <= FMath::Max(1.f, SlotHoldDistance))
	{
		HoldStation(Me, MC, FaceTarget);
		// Parked on the slot is deliberate stillness, not "stuck". The watchdog in Tick counts any
		// underwater swimmer under StuckSpeed, so without this a bot holding its slot on the bottom
		// was lifted off the tile for UnstickRiseSeconds every StuckSeconds. (The coach-mode arrive
		// and the scripted hold verbs already reset it the same way.)
		StuckTimer = 0.f;
		return;
	}

	// Exactly one AddMovementInput per tick: the depth decision and the steer are separate axes.
	const bool bOnTheBottom = UpdateDepth(Me, MC, D, /*bChaseOrPress=*/false);
	const bool bSprint = !bOnTheBottom && (D > SprintDistance);
	// Ease the input off over the last stretch so the bot settles on the slot instead of
	// overshooting it and sliding back and forth across it.
	const float Scale = FMath::Clamp(D / FMath::Max(1.f, SupportDistance), 0.35f, 1.f);
	SteerToward(Me, FVector(Support.X, Support.Y, MyLoc.Z), bSprint, Scale);
}

void ASnorkelerAIController::TickSteal(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	bool bAttemptSteal, EUwhContainSide Contain)
{
	bPressHolding = false;   // set again below only by the close press hold
	if (!Me) { return; }

	const FVector MyLoc = Me->GetActorLocation();
	const FVector PuckLoc = bTickHasPuck ? TickPuckLoc : MyLoc;

	// Far off: the same approach as a loose puck. Close in: it is the BLADE that has to land on
	// the puck, not the body, and the blade rides ~1.2 m ahead of the capsule. Steering the body
	// at the puck therefore sails the blade straight past it and the swimmer ends up orbiting.
	// So aim the body at the point that puts the blade on the puck, ease off as it closes, and
	// let it drift the last few centimetres with no input at all.
	// H. contain wall play from the OPEN-WATER side. With the puck tight to a wall, approaching
	// down the wall itself just shepherds the carrier along it; the containing line is between the
	// puck and the middle of the pool, which is where the carrier wants to come off the wall.
	// A play may name the side instead (docs/coach_mode.md, "press" / "steal" with "contain");
	// EUwhContainSide::None is the tree's own rule and is what every unscripted bot uses.
	FVector ContainDir = FVector::ZeroVector;
	if (Contain == EUwhContainSide::Open)      { ContainDir = -TickStrongSide; }
	else if (Contain == EUwhContainSide::Wall) { ContainDir = TickStrongSide; }
	else if (TickWallDist <= FMath::Max(0.f, WallContainDistance)) { ContainDir = -TickStrongSide; }
	const bool bContainWall = !ContainDir.IsNearlyZero();

	const float HDist = static_cast<float>(FVector::Dist2D(MyLoc, PuckLoc));
	// Faded out over the last 2 m, so containment shapes the APPROACH without ever holding the
	// blade off the puck once it is in range to take it.
	const float ContainScale = bContainWall
		? FMath::Clamp((HDist - StealRadius * 2.f) / 200.f, 0.f, 1.f)
		: 0.f;
	const FVector ContainOffset =
		ContainDir * static_cast<double>(FMath::Max(0.f, PressContainOffset) * ContainScale);

	// The sub-state belongs to the Steal STATE. Under a play the sub-state is the rule's address, so
	// the verb leaves it alone.
	const bool bNameIt = (State == EUwhAiState::Steal);
	if (HDist > DiveDistance)
	{
		if (bNameIt) { SetSubState(bContainWall ? TEXT("press-contain") : TEXT("press")); }
		SwimToPuck(Me, MC, PuckLoc + ContainOffset);
	}
	else
	{
		if (bNameIt) { SetSubState(bContainWall ? TEXT("blade-contain") : TEXT("blade")); }
		FVector BladeOffset = Me->GetStickPoint() - MyLoc;
		BladeOffset.Z = 0.f;
		// Lead a moving puck: a carrier under pressure is swimming at ~150 cm/s, so aiming at where
		// the puck IS parks the blade where it WAS. PuckVelocity is differenced by the controller.
		FVector PuckVel2D = PuckVelocity;
		PuckVel2D.Z = 0.f;
		const float PuckSpeed = static_cast<float>(PuckVel2D.Size());
		FVector BodyTarget = PuckLoc + PuckVel2D * 0.35f - BladeOffset + ContainOffset;
		BodyTarget.Z = PuckLoc.Z;
		const float TDist = static_cast<float>(FVector::Dist2D(MyLoc, BodyTarget));
		SetVertical(MC, true, false);
		// A puck that is moving away is never "close enough to hold": keep pushing (and sprint
		// when it is pulling away), otherwise the carrier simply swims out of the hold.
		const bool bPuckMoving = PuckSpeed > 30.f;
		bPressHolding = !(TDist > StealHoldDistance || bPuckMoving);
		if (TDist > StealHoldDistance || bPuckMoving)
		{
			const float Scale = bPuckMoving ? 1.f : FMath::Clamp(TDist / 150.f, 0.35f, 1.f);
			SteerToward(Me, BodyTarget, bPuckMoving && PuckSpeed > 120.f, Scale);
		}
		else
		{
			// Close enough: hold still (no input) but keep the nose on the puck. A deliberate hold, so
			// the stuck watchdog must not lift the presser off the bottom (see SwimToSupport).
			StuckTimer = 0.f;
			// Nothing to replay during a reaction delay: forget the approach steer.
			bHasHeldSteer = false;
			bHeldSprint = false;
			FVector Aim = PuckLoc - MyLoc;
			Aim.Z = 0.f;
			if (!Aim.IsNearlyZero())
			{
				SetControlRotation(FRotator(0.f, static_cast<float>(Aim.Rotation().Yaw), 0.f));
			}
			if (MC) { MC->bSprinting = false; }
		}
	}

	// Attempt only from inside StealRadius, and at most every StealCooldownSeconds so a miss is
	// not retried every frame. The pawn re-checks the range itself and owns the transfer.
	// A "passive" team (coach mode) covers and presses but never takes the puck off anybody.
	if (!bAttemptSteal || bTickPassiveTeam) { return; }
	const float BladeDist = static_cast<float>(FVector::Dist(Me->GetStickPoint(), PuckLoc));
	if (StealTimer <= 0.f && (BladeDist <= StealRadius || Me->CanStealNow()))
	{
		StealTimer = StealCooldownSeconds;
		// Same visible reach a human press gets, so a bot's steal attempts read on screen too.
		Me->StartStickReach();
		if (Me->TryStealPuck())
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s stole the puck at %s"), *NameOf(Me), *PuckLoc.ToCompactString());
		}
	}
}

// ---------------------------------------------------------------------------
// Coach mode: executing one scripted action (docs/coach_mode.md "Verbs")
//
// Every verb is a thin arrangement of the helpers above - nothing here re-implements swimming,
// breathing, depth discipline or wall clamps, which is the whole point of adjustment A in the
// design: the play says WHICH and WHEN, the C++ keeps owning HOW.
// ---------------------------------------------------------------------------
void ASnorkelerAIController::ExecuteScriptedAction(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
	const FUwhResolvedAction& Action, float DeltaSeconds)
{
	// Standing still because the play says so is not being wedged: a scripted hold / wait / face /
	// screen on the bottom sits under StuckSpeed for longer than StuckSeconds by design, and the
	// watchdog was lifting every receiver 2 s into its hold (the corner exit's CB was rising when
	// the pass came and the aim led a body going up). Only the verbs that move keep the watchdog.
	switch (Action.Verb)
	{
	case EUwhPlayVerb::Hold:
	case EUwhPlayVerb::Wait:
	case EUwhPlayVerb::Face:
	case EUwhPlayVerb::Screen:
	case EUwhPlayVerb::StayDown:
	case EUwhPlayVerb::Surface:
	case EUwhPlayVerb::Dive:
		StuckTimer = 0.f;
		break;
	default:
		break;
	}

	if (!Me) { return; }

	const FVector MyLoc = Me->GetActorLocation();
	const FVector PuckLoc = bTickHasPuck ? TickPuckLoc : MyLoc;
	const float MySpeed = static_cast<float>(Me->GetVelocity().Size());
	const bool bSprint = (Action.Speed == EUwhPlaySpeed::Sprint);
	const bool bCarrying = Me->CarriedPuck.IsValid();
	// Where a "face" parameter points, defaulting to the puck: a receiver has to have the blade out.
	const FVector FacePoint = Action.bHasFace ? Action.Face : PuckLoc;
	// Every point the subsystem resolves is on the floor plane; steering is horizontal, so the target
	// is taken onto my own plane exactly as SwimToPoint does.
	auto OnMyPlane = [&MyLoc](const FVector& P) { return FVector(P.X, P.Y, MyLoc.Z); };

	// The vertical axis. A play may pin it (bottom / surface); "auto" hands it back to UpdateDepth's
	// own rule, which is what the tree uses. Returns whether we are travelling along the bottom.
	auto ApplyDepth = [&](float Dist, bool bChaseOrPress) -> bool
	{
		if (Action.Depth == EUwhPlayDepth::Bottom)  { SetVertical(MC, true, false); return true; }
		if (Action.Depth == EUwhPlayDepth::Surface) { SetVertical(MC, false, true); return false; }
		return UpdateDepth(Me, MC, Dist, bChaseOrPress);
	};
	// For the verbs that go through a helper which decides the depth itself (SwimToSupport,
	// SwimToPuck, HoldStation): re-assert the pinned intent afterwards, so the play still wins.
	auto ReassertDepth = [&]()
	{
		if (Action.Depth == EUwhPlayDepth::Bottom)       { SetVertical(MC, true, false); }
		else if (Action.Depth == EUwhPlayDepth::Surface) { SetVertical(MC, false, true); }
	};
	// A pass, a shot, a dump and a carry all happen on the tile; the only way out of that is a play
	// that explicitly asked for the surface.
	auto HoldBottom = [&]()
	{
		SetVertical(MC, Action.Depth != EUwhPlayDepth::Surface, Action.Depth == EUwhPlayDepth::Surface);
	};
	// "Not carrying yet" is never an error: a carry_to / pass_to / shoot rule that arrives before the
	// pick-up simply goes and gets the puck, so a phase can be written in the order a coach says it.
	auto GoAndGetIt = [&]()
	{
		SwimToPuck(Me, MC, PredictPuckRest(PuckLoc));
		ReassertDepth();
	};
	// Where the puck is aimed when there is no explicit target.
	auto TargetOr = [&Action](const FVector& Fallback)
	{
		return Action.bHasTarget ? Action.Target : Fallback;
	};

	switch (Action.Verb)
	{
	case EUwhPlayVerb::GoTo:
	{
		const FVector P = TargetOr(MyLoc);
		ApplyDepth(Dist2Df(MyLoc, P), /*bChaseOrPress=*/false);
		SteerToward(Me, OnMyPlane(P), bSprint);
		break;
	}

	case EUwhPlayVerb::Hold:
	{
		const FVector P = TargetOr(MyLoc);
		SwimToSupport(Me, MC, OnMyPlane(P), FacePoint);
		ReassertDepth();
		break;
	}

	case EUwhPlayVerb::ChasePuck:
		GoAndGetIt();
		break;

	case EUwhPlayVerb::Press:
	case EUwhPlayVerb::Steal:
		TickSteal(Me, MC, /*bAttemptSteal=*/Action.Verb == EUwhPlayVerb::Steal, Action.Contain);
		ReassertDepth();
		break;

	case EUwhPlayVerb::CarryTo:
	{
		if (!bCarrying) { GoAndGetIt(); break; }

		const FVector Goal = TargetOr(GetAttackGoalPoint(Me));
		FVector GoalDir = Goal - MyLoc;
		GoalDir.Z = 0.0;
		GoalDir = GoalDir.GetSafeNormal();
		if (GoalDir.IsNearlyZero()) { GoalDir = Me->GetActorForwardVector().GetSafeNormal2D(); }
		if (GoalDir.IsNearlyZero()) { GoalDir = FVector::ForwardVector; }

		FVector SteerTarget = OnMyPlane(Goal);
		if (Action.Style == EUwhCarryStyle::Wall)
		{
			// The wall drive, exactly as AttackGoal runs it: converge onto a lateral line
			// WallHugBodyDistance off the kerb and run along it toward the target, so the body is
			// between the wall and the open water with the puck riding beside it.
			const FBox Basin = GetBasin(Me);
			FVector ToWall = FVector::ZeroVector;
			GetSideWallDistance(Me, PuckLoc, ToWall);
			const double WallY = (ToWall.Y < 0.0) ? Basin.Min.Y : Basin.Max.Y;
			const double HugY = WallY - ToWall.Y * static_cast<double>(FMath::Max(45.f, WallHugBodyDistance));
			FVector Hug = MyLoc + GoalDir * static_cast<double>(CarrySteerDistance);
			Hug.Y = HugY;
			Hug.Z = MyLoc.Z;
			SteerTarget = Hug;
		}
		else if (Action.Style == EUwhCarryStyle::Shield)
		{
			// The threat-aware heading scorer with the play's target standing in for the goal, with
			// the same commitment window the tree uses so the swimmer does not zig-zag on the spot.
			int32 NewIndex = ScoreCarryHeadings(Me, PuckLoc, GoalDir, MySpeed, CarryHeadingIndex);
			CarryHeadingAge += DeltaSeconds;
			if (NewIndex != CarryHeadingIndex && CarryHeadingAge < CarryHeadingHoldSeconds
				&& !FMath::IsNearlyZero(CarryHeadingAngles[CarryHeadingIndex]))
			{
				NewIndex = CarryHeadingIndex;
			}
			if (NewIndex != CarryHeadingIndex)
			{
				CarryHeadingAge = 0.f;
				CarryHeadingIndex = NewIndex;
			}
			const float Angle = CarryHeadingAngles[CarryHeadingIndex];
			if (!FMath::IsNearlyZero(Angle))
			{
				const FVector Heading = GoalDir.RotateAngleAxis(Angle, FVector::UpVector).GetSafeNormal2D();
				SteerTarget = MyLoc + Heading * static_cast<double>(CarrySteerDistance);
				SteerTarget.Z = MyLoc.Z;
			}
		}

		HoldBottom();
		SteerToward(Me, SteerTarget, bSprint);
		break;
	}

	case EUwhPlayVerb::PassTo:
	{
		if (!bCarrying) { GoAndGetIt(); break; }

		ASnorkelerCharacter* Receiver = Action.Receiver.Get();
		if (!Receiver)
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[AI] %s: pass_to: no receiver"), *NameOf(Me));
		}
		else if (ShootTimer <= 0.f
			&& PassToReceiver(Me, Receiver, Action.Kind, Action.Lead, Action.bRequireClearLane, /*bAimedRelease=*/true))
		{
			ShootTimer = ShootCooldownSeconds;
		}
		// Either way: hold the tile facing the receiver (or the puck), rather than swimming off the
		// pass. A lane that was not clear simply gets tried again next tick.
		HoldStation(Me, MC, Receiver ? Receiver->GetActorLocation() : FacePoint);
		HoldBottom();
		break;
	}

	case EUwhPlayVerb::Shoot:
	{
		if (!bCarrying) { GoAndGetIt(); break; }

		const FVector Goal = TargetOr(GetAttackGoalPoint(Me));
		const float GoalDist = static_cast<float>(FVector::Dist2D(MyLoc, Goal));
		if (GoalDist <= ShootDistance && ShootTimer <= 0.f && Me->IsAtPoolBottom())
		{
			// Aim explicitly at the goal mouth: the bump goes along the control rotation, which is
			// not necessarily where the body was steering.
			const FVector MyStick = Me->GetStickPoint();
			FVector ShotDir = Goal - MyStick;
			ShotDir.Z = 0.0;
			ShotDir = ShotDir.GetSafeNormal();
			if (ShotDir.IsNearlyZero()) { ShotDir = Me->GetActorForwardVector().GetSafeNormal2D(); }
			if (!ShotDir.IsNearlyZero())
			{
				SetControlRotation(FRotator(0.f, static_cast<float>(ShotDir.Rotation().Yaw), 0.f));
			}
			Me->ReleasePuckWithStick(false);
			ShootTimer = ShootCooldownSeconds;
			UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: scripted shot from %.0f cm at %s"),
				*NameOf(Me), GoalDist, *Goal.ToCompactString());
			HoldBottom();
			if (MC) { MC->bSprinting = false; }
		}
		else
		{
			// Out of range: carry at it, which is what pairing shoot with a carry_to would do anyway.
			HoldBottom();
			SteerToward(Me, OnMyPlane(Goal), bSprint);
		}
		break;
	}

	case EUwhPlayVerb::Dump:
	{
		if (!bCarrying || !Me->IsAtPoolBottom())
		{
			HoldStation(Me, MC, FacePoint);
			HoldBottom();
			break;
		}

		const FVector MyStick = Me->GetStickPoint();
		FVector Away = FVector::ZeroVector;
		if (Action.bDumpAwayFromThreat)
		{
			float ThreatDist = 0.f;
			if (const ASnorkelerCharacter* Threat = FindNearestThreat(PuckLoc, ThreatDist))
			{
				Away = MyStick - Threat->GetActorLocation();
				Away.Z = 0.0;
				Away = Away.GetSafeNormal();
			}
		}
		if (Away.IsNearlyZero() && Action.bHasTarget)
		{
			Away = Action.Target - MyStick;
			Away.Z = 0.0;
			Away = Away.GetSafeNormal();
		}
		if (Away.IsNearlyZero())
		{
			Away = GetAttackGoalPoint(Me) - MyStick;
			Away.Z = 0.0;
			Away = Away.GetSafeNormal();
		}
		if (Away.IsNearlyZero()) { Away = GetAttackDir(Me); }

		if (ShootTimer <= 0.f)
		{
			SetControlRotation(FRotator(0.f, static_cast<float>(Away.Rotation().Yaw), 0.f));
			Me->ReleasePuckWithStick(false);
			ShootTimer = ShootCooldownSeconds;
		}
		HoldBottom();
		if (MC) { MC->bSprinting = false; }
		bHasHeldSteer = false;
		bHeldSprint = false;
		break;
	}

	case EUwhPlayVerb::Surface:
		SetVertical(MC, false, true);
		if (MC) { MC->bSprinting = false; }
		bHasHeldSteer = false;
		bHeldSprint = false;
		break;

	case EUwhPlayVerb::Dive:
	case EUwhPlayVerb::StayDown:
		SetVertical(MC, true, false);
		if (MC) { MC->bSprinting = false; }
		bHasHeldSteer = false;
		bHeldSprint = false;
		break;

	case EUwhPlayVerb::Screen:
	{
		// Stand on the line between the man being screened and the point being protected, near him,
		// and face him: a body in the lane, which is what a screen is.
		const FVector Anchor = TargetOr(PuckLoc);
		ASnorkelerCharacter* Opp = Action.ScreenOpponent.Get();
		if (!Opp)
		{
			SwimToSupport(Me, MC, OnMyPlane(Anchor), FacePoint);
			ReassertDepth();
			break;
		}
		const FVector OppLoc = Opp->GetActorLocation();
		FVector Dir = Anchor - OppLoc;
		Dir.Z = 0.0;
		Dir = Dir.GetSafeNormal();
		if (Dir.IsNearlyZero()) { Dir = GetAttackDir(Me); }
		FVector Spot = OppLoc + Dir * static_cast<double>(SnorkelerAiScreenStandDistance);
		Spot.Z = MyLoc.Z;
		SwimToSupport(Me, MC, ClampSlot(Me, Spot), OppLoc);
		ReassertDepth();
		break;
	}

	case EUwhPlayVerb::Face:
	{
		// Control rotation only: no movement input at all.
		ApplyDepth(0.f, /*bChaseOrPress=*/false);
		FVector Aim = FacePoint - MyLoc;
		Aim.Z = 0.0;
		if (!Aim.IsNearlyZero())
		{
			SetControlRotation(FRotator(0.f, static_cast<float>(Aim.Rotation().Yaw), 0.f));
		}
		if (MC) { MC->bSprinting = false; }
		bHasHeldSteer = false;
		bHeldSprint = false;
		break;
	}

	case EUwhPlayVerb::Wait:
	case EUwhPlayVerb::Default:
	default:
		HoldStation(Me, MC, FacePoint);
		ReassertDepth();
		break;
	}
}

// ---------------------------------------------------------------------------
// The decision tree
// ---------------------------------------------------------------------------
void ASnorkelerAIController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	SyncCourtBoundsFromGameMode();

	ASnorkelerCharacter* Me = Swimmer.Get();
	if (!Me)
	{
		Me = Cast<ASnorkelerCharacter>(GetPawn());
		Swimmer = Me;
	}
	USnorkelerMovementComponent* MC = Me ? Me->GetSnorkelerMovement() : nullptr;
	if (!Me || !MC)
	{
		EnterState(EUwhAiState::Idle);
		return;
	}
	if (!bRngSeeded) { SeedRandom(Me); }

	// ---- substitutions --------------------------------------------------------
	// Not in the game (on the bench, or called off and swimming to the box): nothing else applies, not
	// even the dead-ball swim back to the wall.
	if (!Me->IsActivePlayer())
	{
		const UWorld* World = GetWorld();
		TickBench(Me, MC, World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr);
		return;
	}

	// ---- dead ball --------------------------------------------------------------
	// Between a goal and the buzzer the whole tree is bypassed: nobody chases, steals, positions or
	// breathes tactically - everybody swims back to its wall (docs/referees.md). The reaction timer
	// is not run down here either; the buzzer seeds a fresh one.
	{
		const UWorld* World = GetWorld();
		const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		if (GM && !GM->IsPlayLive())
		{
			TickReturnToWall(Me, MC, GM);
			return;
		}
	}

	StateTime += DeltaSeconds;
	StealTimer = FMath::Max(0.f, StealTimer - DeltaSeconds);
	ShootTimer = FMath::Max(0.f, ShootTimer - DeltaSeconds);
	RecoverTimer = FMath::Max(0.f, RecoverTimer - DeltaSeconds);
	ReactionTimer = FMath::Max(0.f, ReactionTimer - DeltaSeconds);

	// A. slow steering wander, advanced whether or not it is used this frame.
	const float NoiseStep = DeltaSeconds * TwoPi * FMath::Max(0.f, SteeringNoiseFrequency);
	NoisePhaseA = FMath::Fmod(NoisePhaseA + NoiseStep, TwoPi);
	NoisePhaseB = FMath::Fmod(NoisePhaseB + NoiseStep * NoiseRateB, TwoPi);

	const FVector MyLoc = Me->GetActorLocation();
	const ESwimState Swim = Me->GetSwimState();
	const float Speed = static_cast<float>(Me->GetVelocity().Size());

	// ---- B. team awareness --------------------------------------------------
	GatherTeam(Me);

	// G. roles. The roster is still filling up while the game mode spawns the line-up, so the role is
	// re-derived whenever the team's size changes; after that it is stable for the match.
	if (bAutoAssignRole && RoleTeamSize != Teammates.Num() + 1)
	{
		AssignRole(Me);
	}
	// H. positions. Same rule: re-dealt while the roster is still filling, stable afterwards. This
	// also re-derives AiRole from the position's class, so the two layers never disagree.
	if (bAutoAssignPosition && PositionTeamSize != Teammates.Num() + 1)
	{
		AssignPosition(Me);
	}

	// E/G. how many of us should be on the bottom: half a full team, never fewer than DesiredDown.
	const int32 TeamSize = Teammates.Num() + 1;
	EffectiveDesiredDown = FMath::Max(DesiredDown,
		FMath::CeilToInt(static_cast<float>(TeamSize) * FMath::Clamp(DownFraction, 0.f, 1.f)));

	// ---- stuck watchdog -----------------------------------------------------
	// Barely moving, under the surface, for StuckSeconds: come up for a moment and try again.
	if (Swim == ESwimState::Underwater && Speed < StuckSpeed)
	{
		StuckTimer += DeltaSeconds;
	}
	else
	{
		StuckTimer = 0.f;
	}
	if (StuckTimer >= StuckSeconds)
	{
		StuckTimer = 0.f;
		RecoverTimer = UnstickRiseSeconds;
		UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s stuck at %s (%.1f cm/s); rising for %.1f s"),
			*NameOf(Me), *MyLoc.ToCompactString(), Speed, UnstickRiseSeconds);
	}

	// ---- who has the puck ---------------------------------------------------
	// Read from ONE per-frame snapshot, not live: a bot that ticks after a pick-up saw the new carrier
	// this frame while a bot that ticked before it saw the old one, so the two started their reaction
	// a frame apart. Tick order is not stable between runs (the bots are respawned per scenario), which
	// made two identical headless runs of the same spec diverge within half a second and a play's
	// verdicts a lottery. Everybody now decides from the same picture; the actions themselves (a
	// pick-up, a steal) still happen the moment they are taken.
	APuckActor* Puck = FindPuck();
	ASnorkelerCharacter* Holder = SnorkelerAiFrameCarrier(Puck);
	const bool bIHoldIt = (Holder != nullptr && Holder == Me);
	const bool bTeammateHolds = (Holder != nullptr && Holder != Me && Holder->GetTeam() == Me->GetTeam());
	const bool bOpponentHolds = (Holder != nullptr && Holder->GetTeam() != Me->GetTeam());
	const FVector PuckLoc = SnorkelerAiFrameHasPuckLoc(Puck) ? SnorkelerAiFramePuckLoc(Puck) : MyLoc;

	// The puck is kinematic, so AActor::GetVelocity reports nothing: difference it ourselves.
	if (Puck)
	{
		if (bHasLastPuckLoc && DeltaSeconds > 0.0001f)
		{
			const FVector Raw = (PuckLoc - LastPuckLoc) / static_cast<double>(DeltaSeconds);
			PuckVelocity = FMath::VInterpTo(PuckVelocity, Raw, DeltaSeconds, 12.f);
		}
		LastPuckLoc = PuckLoc;
		bHasLastPuckLoc = true;
	}
	else
	{
		bHasLastPuckLoc = false;
		PuckVelocity = FVector::ZeroVector;
	}

	// ---- A. events that deserve a beat of hesitation ------------------------
	if (Puck && Holder != LastCarrier.Get())
	{
		// Winning it myself is never a surprise; everything else is.
		if (Holder != Me)
		{
			TriggerReaction(Me, (Holder == nullptr) ? TEXT("puck loose") : TEXT("carrier changed"));
		}
		LastCarrier = Holder;
		bHadCarrier = (Holder != nullptr);
		CarryHeadingIndex = 0;
		CarryHeadingAge = 0.f;
	}

	// ---- G. who goes to the puck, and who holds shape -----------------------
	// Done before the breath rule, because a bot that is the claim on a loose puck (or one of the
	// pressers) is not allowed to nip up for a top-up.
	const bool bPuckLoose = (Puck != nullptr && Holder == nullptr);
	TickPuckLoc = PuckLoc;
	bTickHasPuck = (Puck != nullptr);
	TickHolder = Holder;
	bTickPuckLoose = bPuckLoose;
	// H. one field-context refresh per tick: the near side wall and the strong side, which third of
	// the pool the puck is in, whether it is in a corner and whether that wall is stacked. Everything
	// in layer H reads these rather than recomputing them.
	UpdateFieldContext(Me, PuckLoc);
	UpdateAssignments(Me, PuckLoc, Holder, bPuckLoose);
	const bool bOnThePuck = (bIsChaser || bIsDoubleChaser || bIsPresser);

	// H. a swing played at me: the carry across only starts once I actually win the puck, and the
	// offer expires if it never arrives.
	if (bSwingPending)
	{
		SwingPendingTimer = FMath::Max(0.f, SwingPendingTimer - DeltaSeconds);
		if (bIHoldIt)
		{
			bSwingPending = false;
			SwingPendingTimer = 0.f;
			SwingCarryTimer = FMath::Max(0.f, SwingCarrySeconds);
		}
		else if (SwingPendingTimer <= 0.f || Holder != nullptr)
		{
			bSwingPending = false;   // it went astray, or somebody else picked it up
			SwingPendingTimer = 0.f;
		}
	}
	// The swing continuation only survives while I actually have the puck.
	if (SwingCarryTimer > 0.f)
	{
		SwingCarryTimer = bIHoldIt ? FMath::Max(0.f, SwingCarryTimer - DeltaSeconds) : 0.f;
	}
	// H. wall-drive containment bookkeeping. Only a carrier drives a wall.
	if (bIHoldIt && TickWallDist <= FMath::Max(0.f, WallAffinityDistance))
	{
		const float Along = static_cast<float>(FVector::DotProduct(PuckLoc, GetAttackDir(Me)));
		if (!bInWallDrive)
		{
			bInWallDrive = true;
			WallDriveTimer = 0.f;
			WallDriveStartAlong = Along;
		}
		else
		{
			WallDriveTimer += DeltaSeconds;
		}
	}
	else
	{
		bInWallDrive = false;
		WallDriveTimer = 0.f;
		bLoggedWallDrive = false;
	}

	// ---- coach mode: what does the play want of me this tick? ---------------
	// Asked HERE, above the breath rule, because the early-surface rule below has to know: a bot the
	// coach has sent to the bottom must not nip up for a top-up half way there, exactly as the man on
	// the puck may not. GetActiveRule advances the play at most once a frame and hands back a cached
	// per-bot answer, so asking early costs nothing. Null the whole way down when no play is loaded,
	// which is what leaves every unscripted bot's tick byte-identical.
	UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(GetWorld());
	const FUwhResolvedAction* ScriptAction = Playbook ? Playbook->GetActiveRule(Me) : nullptr;
	if (ScriptAction && ScriptAction->IsDefault())
	{
		// "default" means: play normally this tick. Treated as no rule at all from here on.
		ScriptAction = nullptr;
	}
	const EUwhOpponentMode TeamMode = Playbook
		? Playbook->GetTeamMode(Me->GetTeam()) : EUwhOpponentMode::Default;
	bTickPassiveTeam = (TeamMode == EUwhOpponentMode::Passive);
	TickCoachAvoid = 0;
	if (Playbook && (Playbook->IsActive(EUwhTeam::White) || Playbook->IsActive(EUwhTeam::Black)))
	{
		if (TeamMode == EUwhOpponentMode::Passive || TeamMode == EUwhOpponentMode::Static) { TickCoachAvoid = 1; }
		else if (Playbook->IsActive(Me->GetTeam()))                                          { TickCoachAvoid = 2; }
	}
	const bool bScriptOwnsMyDepth = (ScriptAction != nullptr) && SnorkelerAiScriptOwnsDepth(*ScriptAction);

	// ---- breath, and E. the team's "always DesiredDown down" rule -----------
	const UBreathComponent* Breath = Me->GetBreath();
	const float BreathFrac = Breath ? Breath->GetBreathFraction() : 1.f;
	const bool bOutOfAir = Breath ? Breath->IsOutOfBreath() : false;
	const int32 TeammatesDown = CountTeammatesDown();
	TickTeammatesDown = TeammatesDown;

	// H. play-side breathing cycle. The wiki's 3-3 page has the strong-side and centre backs cycling
	// behind each other so one of them is always down. Positions flagged bStrongSideCycles therefore
	// alternate: if my cycle partner is already up, I stay on the bottom whatever the head-count says.
	bool bCycleBlocked = false;
	{
		FSnorkelerAiPositionDef MyDef;
		if (GetPositionDef(Me, AssignedPosition, MyDef) && MyDef.bStrongSideCycles)
		{
			for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
			{
				ASnorkelerCharacter* Mate = W.Get();
				if (!Mate) { continue; }
				FSnorkelerAiPositionDef MateDef;
				if (!GetPositionDef(Mate, PositionOf(Mate), MateDef) || !MateDef.bStrongSideCycles) { continue; }
				// A partner who has already decided to go up counts as up, even while still under.
				const ASnorkelerAIController* MateAI = Cast<ASnorkelerAIController>(Mate->GetController());
				const bool bMateUp = !IsDownOrDiving(Mate) || (MateAI && MateAI->IsRecoveringBreath());
				if (bMateUp)
				{
					bCycleBlocked = true;
					break;
				}
				// Both down: the one with less air goes first. Otherwise the fuller one topped up early
				// while the emptier one was held down until it hit the low mark, and the two came up
				// back to back (the backs-deep shape lost its last back on the bottom that way).
				const UBreathComponent* MateBreath = Mate->GetBreath();
				const UBreathComponent* MyBreath = Me->GetBreath();
				if (MateBreath && MyBreath && MateBreath->GetBreathFraction() + 0.02f < MyBreath->GetBreathFraction())
				{
					bCycleBlocked = true;
					break;
				}
			}
		}
	}

	// ...and whatever the table says, the last back still on the bottom does not go up for a top-up:
	// "never leave the goal unattended" is the backs' job, and without it the three backs' early
	// top-ups could line up so that none of them was down.
	{
		FSnorkelerAiPositionDef MyDef;
		if (!bCycleBlocked && GetPositionDef(Me, AssignedPosition, MyDef)
			&& (MyDef.Class == EUwhPositionClass::Back || MyDef.Class == EUwhPositionClass::FullBack))
		{
			bool bAnotherBackDown = false;
			for (const TWeakObjectPtr<ASnorkelerCharacter>& W : Teammates)
			{
				const ASnorkelerCharacter* Mate = W.Get();
				FSnorkelerAiPositionDef MateDef;
				if (!Mate || !IsDown(Mate) || !GetPositionDef(Mate, PositionOf(Mate), MateDef)) { continue; }
				if (MateDef.Class != EUwhPositionClass::Back && MateDef.Class != EUwhPositionClass::FullBack) { continue; }
				const ASnorkelerAIController* MateAI = Cast<ASnorkelerAIController>(Mate->GetController());
				if (MateAI && MateAI->IsRecoveringBreath()) { continue; }
				bAnotherBackDown = true;
				break;
			}
			bCycleBlocked = !bAnotherBackDown;
		}
	}

	if (Breath)
	{
		if (Breath->IsLow() || BreathFrac < LowBreathFraction)
		{
			// Genuinely low: surface regardless of who else is down. The backstop is the breath
			// component's own forced ascent at zero.
			bBreathRecovering = true;
			bLoggedStayDown = false;
		}
		else if (!bBreathRecovering && BreathFrac < EarlySurfaceFraction && !bIHoldIt && !bOnThePuck
			&& !bScriptOwnsMyDepth)
		{
			// Would like to top up. Allowed only if the team still has DesiredDown on the bottom
			// once I have gone - and never while I am the man on the puck, while a play has sent me
			// to the bottom, or while my cycle partner on the play side is already up.
			if (bCycleBlocked)
			{
				if (!bLoggedStayDown)
				{
					bLoggedStayDown = true;
					UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s (%s): staying down - my cycle partner is up or goes first"),
						*NameOf(Me), UwhPositionName(AssignedPosition));
				}
			}
			else if (CountTeammatesStayingDown() >= EffectiveDesiredDown)
			{
				bBreathRecovering = true;
				bLoggedStayDown = false;
				UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: surfacing early: %d teammates down (want %d)"),
					*NameOf(Me), TeammatesDown, EffectiveDesiredDown);
			}
			else if (!bLoggedStayDown)
			{
				bLoggedStayDown = true;
				UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: staying down: only %d down (want %d)"),
					*NameOf(Me), TeammatesDown, EffectiveDesiredDown);
			}
		}
		else if (bBreathRecovering && TeammatesDown < FMath::Min(EffectiveDesiredDown, TeamSize - 1)
			&& BreathFrac >= EarlyDiveBreathFraction)
		{
			// The bottom is short of bodies: cut the recovery short and go back down early. "Short"
			// is measured against what the rest of the team can actually field: EffectiveDesiredDown
			// never drops below DesiredDown (2), so a lone bot (1v1) has no teammate who could ever be
			// down and used to count as short for ever, cutting every recovery at
			// EarlyDiveBreathFraction instead of RecoverBreathFraction (docs/ai_tactics.md E).
			bBreathRecovering = false;
			bLoggedStayDown = false;
		}
		else if (bBreathRecovering && BreathFrac >= RecoverBreathFraction
			&& (TeammatesDown < EffectiveDesiredDown || BreathFrac >= 0.995f))
		{
			// Back down as soon as the team needs a body on the bottom; otherwise fill right up first.
			bBreathRecovering = false;
			bLoggedStayDown = false;
		}
	}
	else
	{
		bBreathRecovering = false;
	}

	// ---- A. reaction gate ---------------------------------------------------
	// While it runs the bot keeps doing what it was doing and takes no new decision. Running out of
	// air is the one thing that cuts through it - nobody fails to notice an empty chest.
	if (ReactionTimer > 0.f && Puck && !bBreathRecovering)
	{
		SetSubState(TEXT("reacting"));
		if (bHasHeldSteer)
		{
			SetVertical(MC, bHeldDescend, bHeldAscend);
			SteerToward(Me, HeldSteerTarget, bHeldSprint, HeldInputScale);
		}
		else
		{
			// Nothing to steer (holding station, or a restart): keep the vertical intent that was in
			// force. Clearing it here would float a bot off the bottom every time it hesitated.
			SetVertical(MC, bHeldDescend, bHeldAscend);
			MC->bSprinting = false;
		}
		// A bot parked on its slot, holding a press, or on a coach-mode Static side is still holding
		// station while it hesitates. Events can keep re-arming the delay, so without this the
		// watchdog could lift it off the tile mid-hold (see SwimToSupport). A bot away from its slot,
		// or a presser that was still closing in, stays under the watchdog.
		const bool bOnSlot = State == EUwhAiState::Position && bHasSlot
			&& Dist2Df(MyLoc, CurrentSlot) <= FMath::Max(1.f, SlotHoldDistance);
		const bool bStaticHold = State == EUwhAiState::Scripted && TeamMode == EUwhOpponentMode::Static;
		const bool bPressHold = State == EUwhAiState::Steal && bPressHolding;
		if (bOnSlot || bStaticHold || bPressHold)
		{
			StuckTimer = 0.f;
		}
		return;
	}
	ReactionTimer = 0.f;

	// ---- coach mode: the script takes the tick ------------------------------
	// What still wins over a play, in order (docs/coach_mode.md "The hook in Tick"):
	//   1. the dead ball, handled at the top of this function and untouched;
	//   2. a genuinely empty chest - unless the play turned breathing off, in which case there is
	//      nothing to recover from and the swimmer would only be standing up in the middle of a demo;
	//   3. the stuck watchdog;
	//   4. the reaction gate, which the demo profile sets to zero anyway (it has already returned).
	// Everything else the tree does - the early-surface rule, the claim / press assignment, the slot
	// tables, the threat-aware carry - is INSIDE the tree and is therefore bypassed by a rule.
	{
		const bool bBreathWins = bBreathRecovering
			&& (!Playbook || Playbook->GetBreathMode() != EUwhBreathMode::Off);
		if (!bBreathWins && RecoverTimer <= 0.f)
		{
			if (ScriptAction)
			{
				EnterState(EUwhAiState::Scripted);
				// "<phase>/<rule>", so GetAiDetail() reads Scripted(drive/RW#1) and every existing log,
				// sample row and metric keeps working.
				// The loader's default rule ids already carry the phase ("drive/RW#1"); only prefix
				// a hand-written id that does not.
				SetSubState(ScriptAction->RuleId.StartsWith(ScriptAction->PhaseId + TEXT("/"))
					? ScriptAction->RuleId
					: FString::Printf(TEXT("%s/%s"), *ScriptAction->PhaseId, *ScriptAction->RuleId));
				ExecuteScriptedAction(Me, MC, *ScriptAction, DeltaSeconds);
				return;
			}
			if (TeamMode == EUwhOpponentMode::Static)
			{
				// A side told to hold still holds still: it stays exactly where the setup put it and
				// keeps the depth it is at (down stays down, surfaced stays up), facing the puck, so a
				// coach can teach shape against a frozen picture.
				const bool bDownNow = (Swim == ESwimState::Underwater);
				EnterState(EUwhAiState::Scripted);
				SetSubState(TEXT("static"));   // a team-mode hold, not a play rule: the rows show "static"
				HoldStation(Me, MC, bTickHasPuck ? TickPuckLoc : MyLoc);
				SetVertical(MC, bDownNow, !bDownNow);
				// Holding still is the whole point: without this the stuck watchdog lifted a Static
				// side off the bottom every StuckSeconds, and the Recover state then swam it at the puck.
				StuckTimer = 0.f;
				return;
			}
		}
	}

	// ---- pick the state -----------------------------------------------------
	EUwhAiState Want = EUwhAiState::Idle;
	if (!Puck)                        { Want = EUwhAiState::Idle; }
	else if (bBreathRecovering)       { Want = EUwhAiState::BreatheUp; }
	else if (RecoverTimer > 0.f)      { Want = EUwhAiState::Recover; }
	else if (bIHoldIt)                { Want = EUwhAiState::AttackGoal; }
	// A "passive" side (coach mode) covers the carrier from its slot but never goes for the puck.
	else if (bOpponentHolds)          { Want = (bIsPresser && !bTickPassiveTeam) ? EUwhAiState::Steal : EUwhAiState::Position; }
	else if (bTeammateHolds)          { Want = EUwhAiState::Position; }
	else                              { Want = bOnThePuck ? EUwhAiState::ChasePuck : EUwhAiState::Position; }
	EnterState(Want);

	// ---- act ----------------------------------------------------------------
	switch (State)
	{
	case EUwhAiState::BreatheUp:
	{
		// A real player does not surface with the puck on the stick. In order of preference: give it
		// to a teammate who is down, push it on toward the goal, or - if both lanes are covered -
		// keep it and turn away until the lungs actually force the issue.
		FString Sub;
		bool bHoldOnToIt = false;

		if (bIHoldIt && Me->IsAtPoolBottom() && Me->CarriedPuck.IsValid())
		{
			const FVector Goal = GetAttackGoalPoint(Me);
			const FVector MyStick = Me->GetStickPoint();
			float ThreatDist = 0.f;
			ASnorkelerCharacter* Threat = FindNearestThreat(PuckLoc, ThreatDist);

			if (TryHandoff(Me))
			{
				ShootTimer = ShootCooldownSeconds;
				Sub = TEXT("handoff");
			}
			else
			{
				FVector GoalDir = Goal - MyStick;
				GoalDir.Z = 0.0;
				GoalDir = GoalDir.GetSafeNormal();
				if (GoalDir.IsNearlyZero()) { GoalDir = Me->GetActorForwardVector().GetSafeNormal2D(); }
				if (GoalDir.IsNearlyZero()) { GoalDir = FVector::ForwardVector; }

				const float BumpRange = FMath::Max(10.f, Me->GetSkills().BumpDistance);
				const bool bGoalLaneSafe = IsLaneSafe(MyStick, MyStick + GoalDir * static_cast<double>(BumpRange));

				if (bGoalLaneSafe)
				{
					SetControlRotation(FRotator(0.f, static_cast<float>(GoalDir.Rotation().Yaw), 0.f));
					Me->ReleasePuckWithStick(false);
					ShootTimer = ShootCooldownSeconds;
					Sub = TEXT("parting-shot");
					UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: parting shot toward the goal from %.0f cm before surfacing"),
						*NameOf(Me), static_cast<float>(FVector::Dist2D(MyLoc, Goal)));
				}
				else if (bOutOfAir || BreathFrac <= ForcedReleaseFraction)
				{
					// Last moment: dump it away from the nearest opponent rather than into them.
					FVector Away = GoalDir;
					if (Threat)
					{
						FVector A = MyStick - Threat->GetActorLocation();
						A.Z = 0.0;
						A = A.GetSafeNormal();
						if (!A.IsNearlyZero()) { Away = A; }
					}
					SetControlRotation(FRotator(0.f, static_cast<float>(Away.Rotation().Yaw), 0.f));
					Me->ReleasePuckWithStick(false);
					ShootTimer = ShootCooldownSeconds;
					Sub = TEXT("forced-dump");
					UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: out of air and boxed in - dumping the puck away from %s"),
						*NameOf(Me), *NameOf(Threat));
				}
				else
				{
					// No safe pass and no safe shot, but still some air: keep it, turn away.
					bHoldOnToIt = true;
					Sub = TEXT("holding");
					if (!bLoggedHolding)
					{
						bLoggedHolding = true;
						UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: no safe pass and no safe shot - holding the puck (breath %.0f%%)"),
							*NameOf(Me), BreathFrac * 100.f);
					}
					FVector Away = FVector::ZeroVector;
					if (Threat)
					{
						Away = MyLoc - Threat->GetActorLocation();
						Away.Z = 0.0;
					}
					if (Away.IsNearlyZero()) { Away = GoalDir; }
					Away = Away.GetSafeNormal();
					if (Away.IsNearlyZero()) { Away = FVector::ForwardVector; }

					SetVertical(MC, true, false);
					SteerToward(Me, MyLoc + Away * static_cast<double>(CarrySteerDistance), false);
				}
			}
		}

		if (!bHoldOnToIt)
		{
			bLoggedHolding = false;
			if (Sub.IsEmpty())
			{
				if (BreathFrac >= RecoverBreathFraction && TeammatesDown >= EffectiveDesiredDown)
				{
					// Topped up, but the bottom is covered: fill right up before going back down.
					Sub = FString::Printf(TEXT("waiting-%ddown"), TeammatesDown);
				}
				else
				{
					Sub = TEXT("recovering");
				}
			}
			// Let go of the descend, hold the ascend (the movement component auto-surfaces on
			// arrival) and drift toward the spot this role will come back down into - ahead of the
			// puck for a forward, goal-side of it for a back - so six recovering swimmers do not all
			// stack up over the puck and then all dive onto it together.
			// H. drift toward MY POSITION's own loose-puck slot, not just a role-wide bias, so a
			// recovering 3-3 line-up comes back down spread across its shape.
			FVector Drift;
			if (bUseFormationPositions)
			{
				FString DriftName;
				Drift = BuildPositionSlot(Me, PuckLoc, GetAttackDir(Me), TickStrongSide,
					AssignedPosition, EUwhFormationMode::Formation, DriftName);
			}
			else
			{
				const FVector A = GetAttackDir(Me);
				const float Bias = (AiRole == EUwhAiRole::Forward) ? ForwardSlotAhead : -BackSlotBehind;
				Drift = ClampSlot(Me, PuckLoc + A * static_cast<double>(Bias));
			}
			Drift.Z = MyLoc.Z;
			SetVertical(MC, false, true);
			SteerToward(Me, FVector(Drift.X, Drift.Y, MyLoc.Z), false);
		}
		SetSubState(Sub);
		break;
	}

	case EUwhAiState::Recover:
		SetSubState(FString());
		SetVertical(MC, false, true);
		SteerToward(Me, FVector(PuckLoc.X, PuckLoc.Y, MyLoc.Z), false);
		break;

	case EUwhAiState::AttackGoal:
	{
		const FVector Goal = GetAttackGoalPoint(Me);
		FVector GoalDir = Goal - MyLoc;
		GoalDir.Z = 0.0;
		GoalDir = GoalDir.GetSafeNormal();
		if (GoalDir.IsNearlyZero()) { GoalDir = Me->GetActorForwardVector().GetSafeNormal2D(); }
		if (GoalDir.IsNearlyZero()) { GoalDir = FVector::ForwardVector; }

		float ThreatDist = 0.f;
		ASnorkelerCharacter* Threat = FindNearestThreat(PuckLoc, ThreatDist);

		// D. running short of air: give it to somebody who is down before it is taken off me.
		if (BreathFrac < HandoffBreathFraction && TryHandoff(Me))
		{
			ShootTimer = ShootCooldownSeconds;
			SetSubState(TEXT("handoff"));
			SetVertical(MC, true, false);
			MC->bSprinting = false;
			break;
		}

		const float GoalDistNow = static_cast<float>(FVector::Dist2D(MyLoc, Goal));

		// H. I have just taken a swing: carry it on across into the open water for SwingCarrySeconds
		// before turning at the goal. That is the whole point of a swing - the receiver cuts up-pool
		// from the open side, not back into the traffic the puck has just left.
		if (SwingCarryTimer > 0.f && GoalDistNow > ShootDistance)
		{
			// The open side as the PASSER saw it (latched), falling back on my own read of it.
			FVector Open = SwingCarryDir;
			if (Open.IsNearlyZero()) { Open = -TickStrongSide; }
			const float Ang = FMath::Clamp(SwingCarryAngle, 0.f, 89.f);
			FVector Heading = (GoalDir * static_cast<double>(FMath::Cos(FMath::DegreesToRadians(Ang)))
				+ Open * static_cast<double>(FMath::Sin(FMath::DegreesToRadians(Ang)))).GetSafeNormal2D();
			if (Heading.IsNearlyZero()) { Heading = GoalDir; }
			FVector Target = MyLoc + Heading * static_cast<double>(CarrySteerDistance);
			Target.Z = MyLoc.Z;
			SetSubState(TEXT("swing"));
			SetVertical(MC, true, false);
			SteerToward(Me, Target, false);
			break;
		}

		// H. swing the puck to the open side when the wall drive is contained, the forward lane is
		// blocked, the wall is stacked, or we are pinned in our own corner.
		if (ShootTimer <= 0.f && ShouldLookForSwing(Me, PuckLoc, Threat != nullptr))
		{
			bool bDeepSwing = false;
			if (TrySwing(Me, bDeepSwing))
			{
				ShootTimer = ShootCooldownSeconds;
				SetSubState(bDeepSwing ? TEXT("swing-deep") : TEXT("swing-lateral"));
				SetVertical(MC, true, false);
				MC->bSprinting = false;
				break;
			}
		}

		// C. pick a carrying heading. H: the scorer also runs with NOBODY near when the ZONE has
		// something to say - the defensive third's wall bias, either corner, or a stacked wall - so a
		// clear carrier still takes the puck to the wall instead of straight through the middle.
		const bool bZoneShapesHeading = bTickOwnCorner || bTickTheirCorner
			|| (TickThird == EUwhThird::Defensive)
			|| (bTickWallStacked && TickWallDist <= FMath::Max(0.f, WallAffinityDistance));

		FString Sub;
		FVector SteerTarget = Goal;
		if (Threat || bZoneShapesHeading)
		{
			int32 NewIndex = ScoreCarryHeadings(Me, PuckLoc, GoalDir, Speed, CarryHeadingIndex);
			// Commit to a break for a moment: with a presser 30-40 cm off the puck the +35 / -35
			// scores trade places every few frames and the swimmer zig-zags on the spot (seen in
			// the 2v1 press test: eight heading changes in 2 s). A fresh choice is held for
			// CarryHeadingHoldSeconds unless the current one has become clearly bad.
			CarryHeadingAge += DeltaSeconds;
			if (NewIndex != CarryHeadingIndex && CarryHeadingAge < CarryHeadingHoldSeconds
				&& !FMath::IsNearlyZero(CarryHeadingAngles[CarryHeadingIndex]))
			{
				NewIndex = CarryHeadingIndex;
			}
			if (NewIndex != CarryHeadingIndex)
			{
				CarryHeadingAge = 0.f;
				const float NewAngle = CarryHeadingAngles[NewIndex];
				FString What;
				if (FMath::Abs(NewAngle) >= 179.f)      { What = TEXT("shielding 180 deg"); }
				else if (FMath::IsNearlyZero(NewAngle)) { What = TEXT("straight at the goal"); }
				else                                    { What = FString::Printf(TEXT("breaking %+.0f deg"), NewAngle); }
				UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: carry: %s, threat %s at %.0f cm"),
					*NameOf(Me), *What, *NameOf(Threat), ThreatDist);
				CarryHeadingIndex = NewIndex;
			}

			const float Angle = CarryHeadingAngles[CarryHeadingIndex];
			if (FMath::IsNearlyZero(Angle))
			{
				SteerTarget = Goal;
				Sub = Threat ? TEXT("pressing") : TEXT("clear");
			}
			else
			{
				const FVector Heading = GoalDir.RotateAngleAxis(Angle, FVector::UpVector).GetSafeNormal2D();
				SteerTarget = MyLoc + Heading * static_cast<double>(CarrySteerDistance);
				SteerTarget.Z = MyLoc.Z;
				Sub = (FMath::Abs(Angle) >= 179.f)
					? FString(TEXT("shield180"))
					: FString::Printf(TEXT("break%+.0f"), Angle);
			}
		}
		else
		{
			// Nobody near: straight at the goal, exactly as before.
			CarryHeadingIndex = 0;
			CarryHeadingAge = 0.f;
			SteerTarget = Goal;
			Sub = TEXT("clear");
		}

		// H. name the wall and corner states, so they can be measured out of a sample dump. The
		// heading itself has already been shaped by the wall / corner / zone terms in
		// ScoreCarryHeadings; this only labels what is happening.
		if (bTickOwnCorner)
		{
			Sub = TEXT("corner-defend");
		}
		else if (bTickTheirCorner)
		{
			Sub = TEXT("corner-attack");
		}
		else if (Threat && TickWallDist <= FMath::Max(0.f, WallAffinityDistance))
		{
			FVector Run = SteerTarget - MyLoc;
			Run.Z = 0.0;
			Run = Run.GetSafeNormal();
			if (!Run.IsNearlyZero() && FVector::DotProduct(Run, GetAttackDir(Me)) > 0.5)
			{
				// Actually HUG the kerb: a heading candidate merely runs parallel to the wall at
				// whatever distance the puck happened to be, which is not wall play (the 3-3 arena
				// study logged 17 "wall drives" and the puck spent 1% of the time inside 150 cm of a
				// wall). Steer along the attack direction at a lateral line WallHugBodyDistance off
				// the kerb, so the body converges onto the wall and the puck rides beside it with
				// the torso to the middle of the pool - the containment geometry the pressers work
				// against, and the stall that triggers a swing.
				const FBox Basin = GetBasin(Me);
				FVector ToWall = FVector::ZeroVector;
				GetSideWallDistance(Me, PuckLoc, ToWall);
				const double WallY = (ToWall.Y < 0.0) ? Basin.Min.Y : Basin.Max.Y;
				const double HugY = WallY - ToWall.Y * static_cast<double>(FMath::Max(45.f, WallHugBodyDistance));
				FVector Hug = MyLoc + GetAttackDir(Me) * static_cast<double>(CarrySteerDistance);
				Hug.Y = HugY;
				Hug.Z = MyLoc.Z;
				SteerTarget = Hug;
				Sub = TEXT("wall-drive");
				if (!bLoggedWallDrive)
				{
					bLoggedWallDrive = true;
					UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: carry: wall drive, %.0f cm off the wall, threat %s at %.0f cm"),
						*NameOf(Me), TickWallDist, *NameOf(Threat), ThreatDist);
				}
			}
		}
		SetSubState(Sub);

		// Stay down with it.
		SetVertical(MC, true, false);
		SteerToward(Me, SteerTarget, false);

		const float GoalDist = static_cast<float>(FVector::Dist2D(MyLoc, Goal));
		if (GoalDist <= ShootDistance && ShootTimer <= 0.f && Me->IsAtPoolBottom() && Me->CarriedPuck.IsValid())
		{
			const FVector MyStick = Me->GetStickPoint();
			FVector ShotDir = Goal - MyStick;
			ShotDir.Z = 0.0;
			ShotDir = ShotDir.GetSafeNormal();
			if (ShotDir.IsNearlyZero()) { ShotDir = GoalDir; }

			const float BumpRange = FMath::Max(10.f, Me->GetSkills().BumpDistance);
			if (!Threat || IsLaneSafe(MyStick, MyStick + ShotDir * static_cast<double>(BumpRange)))
			{
				// Aim explicitly at the goal: while shielding, the steering heading is NOT the shot
				// line, and the bump goes along the control rotation.
				SetControlRotation(FRotator(0.f, static_cast<float>(ShotDir.Rotation().Yaw), 0.f));
				Me->ReleasePuckWithStick(false);
				ShootTimer = ShootCooldownSeconds;
				UE_LOG(LogSnorkeler, Log, TEXT("[AI] %s: shot from %.0f cm at the goal on %s"),
					*NameOf(Me), GoalDist, *Goal.ToCompactString());
			}
		}
		break;
	}

	case EUwhAiState::Steal:
		// The whole approach - the containment offset, the blade-on-the-puck geometry and the attempt
		// itself - lives in TickSteal, because a play's "press" / "steal" verbs run the same thing.
		// EUwhContainSide::None is this tree's own rule: contain a wall carrier from the open water.
		TickSteal(Me, MC, /*bAttemptSteal=*/true, EUwhContainSide::None);
		break;

	case EUwhAiState::ChasePuck:
	{
		// I hold the claim on a loose puck (or I am the second man in because an opponent is nearer
		// than our nearest). Everybody else on my side is in Position.
		// A puck that is sliding or flying is very often a pass: go to where it will stop.
		const bool bSliding = (Puck != nullptr && Puck->IsLoose() && PuckVelocity.Size2D() > 30.0);
		const FVector Target = PredictPuckRest(PuckLoc);

		SetSubState(bSliding
			? FString(TEXT("receive"))
			: (bIsDoubleChaser ? FString(TEXT("double")) : FString(TEXT("claim"))));
		SwimToPuck(Me, MC, Target);
		break;
	}

	case EUwhAiState::Position:
	{
		// G. Not on the puck: hold a slot. Where the slots sit depends on who has it.
		EUwhFormationMode Mode = EUwhFormationMode::Formation;
		FVector Anchor = PuckLoc;
		FVector Face = PuckLoc;
		if (bTeammateHolds && Holder)
		{
			// Never stack on a teammate who is carrying (human or bot): forwards show ahead-left and
			// ahead-right for the pass with one man long, a back trails for the safety ball.
			Mode = EUwhFormationMode::Receive;
			Anchor = Holder->GetActorLocation();
			Face = Anchor;
		}
		else if (bOpponentHolds && Holder)
		{
			// Two are pressing; the backs drop goal-side of the puck as a second line and the
			// forwards hold their slots, ready for the turnover.
			Mode = EUwhFormationMode::Cover;
			Anchor = PuckLoc;
			Face = PuckLoc;
		}
		else if (bIHoldIt)
		{
			// Shouldn't happen (carrying is AttackGoal), but a slot off my own puck is harmless.
			Mode = EUwhFormationMode::Receive;
			Anchor = MyLoc;
			Face = MyLoc;
		}
		else
		{
			// Loose: spread around where it is going to stop.
			Anchor = PredictPuckRest(PuckLoc);
			Face = Anchor;
		}

		FString SlotName;
		// H. the position tables replace the old Forward / Back tables; clear bUseFormationPositions
		// to fall back on layer G for an A/B experiment.
		const FVector Wanted = bUseFormationPositions
			? ChoosePositionSlot(Me, Anchor, Mode, SlotName)
			: ChooseFormationSlot(Me, Anchor, Mode, SlotName);
		// Hysteresis: re-target only when the slot has genuinely moved, otherwise the bot spends the
		// whole match creeping after a slot that shifts a few centimetres every frame.
		if (!bHasSlot || SlotName != CurrentSlotName || Dist2Df(Wanted, CurrentSlot) > FMath::Max(1.f, SlotRefresh))
		{
			CurrentSlot = Wanted;
			CurrentSlotName = SlotName;
			bHasSlot = true;
		}
		SetSubState(CurrentSlotName);
		SwimToSupport(Me, MC, CurrentSlot, Face);
		break;
	}

	case EUwhAiState::Idle:
	default:
		SetSubState(FString());
		SetVertical(MC, false, false);
		MC->bSprinting = false;
		break;
	}
}
