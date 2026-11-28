// Underwater Hockey - one water referee: holds the coverage triangle during play, signals goals,
// carries the puck back to the centre spot and gives the READY signal. Design contract:
// docs/referees.md "Referee bots". Procedural C++ like ASnorkelerAIController: no behaviour tree,
// no blackboard, no navmesh.
#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "SnorkelerRefereeController.generated.h"

class ASnorkelerCharacter;
class ASnorkelerGameMode;
class APuckActor;
class USnorkelerMovementComponent;

/** What the referee is doing this tick; picked from the game mode's match phase every frame. */
UENUM(BlueprintType)
enum class ERefState : uint8
{
	/** Playing: on the bottom at the triangle target, facing the puck. */
	Cover		UMETA(DisplayName = "Cover"),
	/** GoalSignal, goal referee only: surface where it is, STOP wave then both arms up. */
	SignalGoal	UMETA(DisplayName = "Signal goal"),
	/** PuckReturn, goal referee: dive to the puck and pick it up. */
	FetchPuck	UMETA(DisplayName = "Fetch puck"),
	/** PuckReturn, goal referee: carry it along the bottom to the centre spot and drop it there. */
	Carry		UMETA(DisplayName = "Carry"),
	/** Swim (at the surface) to the restart spot, face the centre, hold. */
	ToSpot		UMETA(DisplayName = "To spot"),
	/** Ready: one arm up on the spot; the buzzer sends it back to Cover. */
	SignalReady	UMETA(DisplayName = "Signal ready")
};

/**
 * AI for one water referee (roles by RoleIndex: 0 West, 1 East, 2 Side).
 *
 * Movement conventions are ASnorkelerAIController's: bSetControlRotationFromPawnOrientation is
 * false and the controller aims its own control rotation every tick (the look target - the puck in
 * Cover, the centre spot on the restart spot, the chief referee's sideline while signalling); the
 * pawn is driven with AddMovementInput and the movement component's held descend / ascend flags,
 * both re-asserted every tick; sprinting is the movement component's bSprinting.
 *
 * Cover keeps the three referees 120 deg apart around the puck (docs/referees.md bearing table with
 * hysteresis about the centre line), each goal referee goal-side of the puck, so the play is always
 * between them. A referee never picks the puck up during play and never steals - the pawn's own
 * pick-up refuses a referee outside PuckReturn (APuckActor::IsCarriableBy).
 */
UCLASS()
class POOLSNORKELER_API ASnorkelerRefereeController : public AAIController
{
	GENERATED_BODY()

public:
	ASnorkelerRefereeController(const FObjectInitializer& ObjectInitializer);

	virtual void Tick(float DeltaSeconds) override;

	// ---- role -----------------------------------------------------------------
	/** 0 = West (watches the West goal), 1 = East, 2 = Side (the sideline referee). Set by the game mode. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") int32 RoleIndex = 0;
	/** "West" / "East" / "Side". */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") FString GetRoleName() const;

	// ---- state ----------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") ERefState GetRefState() const { return State; }
	/** "Cover", "SignalGoal", "FetchPuck", "Carry", "ToSpot", "SignalReady". */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") FString GetRefStateName() const;
	/** "State(sub)" - "Cover(breathe)", "SignalGoal(stop)", "ToSpot(hold)" ... - or just the state. */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") FString GetRefDetail() const;
	/** True for the referee the game mode picked to signal and fetch the last goal. */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") bool IsGoalReferee() const { return bGoalReferee; }
	/** True once the STOP + GOAL sequence has run its course (always true for a non-goal referee). */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") bool IsGoalSignalDone() const;
	/** Within the game mode's RefereeReadyRadius of this role's restart spot (horizontal). */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") bool IsAtSpot() const;
	/** This role's restart spot, Z at the surface capsule height. */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") FVector GetSpot() const;
	/** Where role RoleIndex stands in the cover triangle around a puck resting at PuckLoc - no velocity
	    lead, no push-out off the players - using the class-default tunables and the same bearing table,
	    radius shrink and arena inset as ComputeCoverTarget. The game mode uses it as the restart spot,
	    so the formation the referees wait in at a restart IS the one they cover from; bNorthTable picks
	    the bearing table (a puck on the centre line uses the south one, as ComputeCoverTarget does). */
	static FVector KickoffVertex(int32 RoleIndex, const FVector& PuckLoc, const FBox& Arena, bool bNorthTable = false);

	// ---- events from the game mode --------------------------------------------
	/** A goal has just been scored. The goal referee signals it and fetches the puck; the others go
	    to their spots. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") void OnGoalScored(bool bIsGoalReferee);
	/** The restart buzzer: back to covering the play. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") void OnBuzzer();
	/** After a teleport to the spot (ResetMatch / the restart timeout): timers and flags cleared. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") void ResetRefState();

	// ---- tunables -------------------------------------------------------------
	/** Distance from the puck to the triangle target in open water (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float TriangleRadius = 650.f;
	/** ...shrinking to this when the puck is within TriangleRadiusNearWall of an arena wall (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float TriangleRadiusNearWall = 300.f;
	/** The north / south bearing table only flips once the puck is this far past the centre line (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float SideFlipHysteresis = 150.f;
	/** Cover targets are clamped this far inside the arena (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float ArenaInset = 120.f;
	/** Breath fraction at which a covering referee surfaces to breathe. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float LowBreath = 0.3f;
	/** ...and at which it dives again. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float RecoverBreath = 0.9f;
	/** Beyond this horizontal distance to the target the referee sprints (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float SprintDistance = 300.f;
	/** Seconds of puck velocity the cover triangle is led by (0 = anchor on the puck itself). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float CoverLeadSeconds = 1.0f;
	/** Full input beyond this distance to the target, proportional inside it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float ArriveDistance = 250.f;
	/** No movement input at all inside this of the target (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float DeadZone = 60.f;
	/** Clearance kept from the kerb for the fetch / carry / spot targets (capsule room), cm. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float WallClearance = 60.f;

	// ---- player avoidance (docs/referees.md "Player avoidance") ----------------
	/** The horizontal distance a referee tries to keep from every player (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float PlayerClearance = 330.f;
	/** Seconds of a player's velocity used to predict where they are going. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float PlayerAvoidLookahead = 0.6f;
	/** Strength of one player's repulsion right on top of them; the sum is clamped to length 1. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float PlayerAvoidGain = 2.0f;
	/** Inside this the avoidance takes over completely: the referee drops its target and swims
	    straight away at full input, and while covering it also lifts off the bottom (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float PlayerHardClearance = 190.f;
	/** A player more than this far above or below the referee is ignored by the avoidance, fading in
	    linearly from there (cm). Without it a referee on the tile flees from every surface swimmer
	    that passes overhead - which is not a collision and not what a referee does. Set it very large
	    for a purely horizontal rule. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float PlayerAvoidDepthBand = 120.f;
	/** How far toward the nearer sideline the goal referee slides while surfacing to signal a goal
	    (cm), so it does not come up in the middle of the players swimming back to their wall. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float SignalClearance = 300.f;
	/** Extra distance from the puck a referee takes while up for air (cm), out past the formation slots. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Referee") float BreatheBackOff = 300.f;

protected:
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

	/** Current state; transitions are logged. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Referee") ERefState State = ERefState::ToSpot;
	/** Sub-state inside the state ("breathe", "stop", "goal", "dive", "hold", ...); changes are logged. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Referee") FString SubState;

	/** The pawn, cast once on possession. */
	UPROPERTY() TWeakObjectPtr<ASnorkelerCharacter> Swimmer;

	// ---- helpers ----------------------------------------------------------------
	void EnterState(ERefState NewState);
	void SetSubState(const FString& NewSub);
	static FString StateToString(ERefState S);
	/** Skills.Name if it has one, else the actor name. For logs. */
	static FString NameOf(const ASnorkelerCharacter* C);
	ASnorkelerGameMode* GetGameMode() const;
	/** The puck (cached; the level has exactly one). */
	APuckActor* FindPuck();
	/** Breath fraction, 1 with no breath component. */
	static float BreathFractionOf(const ASnorkelerCharacter* C);
	/** The arena (or the basin) shrunk by Inset on the walls only. */
	FBox GetBounds(float Inset) const;
	/** Held vertical intent, both flags every tick. */
	void SetVertical(USnorkelerMovementComponent* MC, bool bDescend, bool bAscend);
	/** Aim the control rotation (yaw only) at a world point. */
	void LookAt(const ASnorkelerCharacter* Me, const FVector& Point);
	/** Aim the control rotation at a yaw. */
	void LookYaw(float Yaw);
	/** Horizontal swim toward Target (clamped Inset inside the walls) with arrive easing: full input
	    beyond ArriveDistance, proportional inside, nothing inside DeadZone; sprint beyond
	    SprintDistance when allowed. Returns the remaining horizontal distance. Does not touch the
	    control rotation - the caller decides what the referee looks at. DeadZoneOverride >= 0
	    replaces DeadZone for this call (the carry needs a finer stop). */
	float SwimToward(ASnorkelerCharacter* Me, const FVector& Target, float Inset, bool bMaySprint,
		float DeadZoneOverride = -1.f);

	/** Predicted position (location + horizontal velocity * PlayerAvoidLookahead) of every live
	    non-referee, non-spectator player on both teams (GM->GetTeamPlayers already skips referees and
	    spectators). Empty without a game mode. */
	void GatherPlayerPredictions(TArray<FVector>& OutPredicted) const;
	/** Sum of the horizontal repulsions from every player's predicted position - magnitude
	    PlayerAvoidGain * (1 - d / PlayerClearance)^2 for d < PlayerClearance, direction away from the
	    prediction - clamped to length 1, so two players on opposite sides leave a perpendicular slide.
	    Every term is weighted by a depth fade (1 at the referee's own depth, 0 at PlayerAvoidDepthBand
	    above or below it). OutUrgency = max over players of (1 - d / PlayerClearance) * fade, 0 when
	    everybody is clear. OutNearestDist, when given, receives the smallest depth-faded distance
	    d / fade - what PlayerHardClearance is tested against - or a very large number if nobody counts. */
	FVector PlayerAvoidance(const ASnorkelerCharacter* Me, float& OutUrgency, float* OutNearestDist = nullptr) const;
	/** SwimToward blended with an avoidance the caller has already computed (one PlayerAvoidance call
	    per tick): Dir = Dir * Scale * (1 - Urgency) + Avoid * Urgency, input magnitude clamped to 1.
	    With NearestPlayer inside PlayerHardClearance the target is dropped entirely and the referee
	    swims straight away at full input; pass a huge NearestPlayer to suppress that (the puck carry
	    has to reach the centre spot whatever is in the way). Returns the remaining horizontal distance
	    to the target, exactly like SwimToward, so the caller's sub-state logic is unchanged. */
	float SwimTowardAvoiding(ASnorkelerCharacter* Me, const FVector& Target, float Inset, bool bMaySprint,
		const FVector& Avoid, float Urgency, float NearestPlayer, float DeadZoneOverride = -1.f);

	/** Surface swim to the restart spot with arrive easing; true once inside DeadZone of it (then
	    facing the centre spot). Shared by ToSpot (which avoids the players swimming back to their
	    walls) and SignalReady (which does not - the referee stands still and signals). */
	bool MoveToSpot(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, bool bAvoidPlayers);
	/** No movement input, no sprint. */
	void HoldStill(ASnorkelerCharacter* Me);

	/** The Cover triangle target for this role around PuckLoc (docs/referees.md bearing table). */
	FVector ComputeCoverTarget(const ASnorkelerCharacter* Me, const FVector& PuckLoc);

	// ---- per-state ticks ---------------------------------------------------------
	void TickCover(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const FVector& PuckLoc, float DeltaSeconds);
	void TickSignalGoal(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, float DeltaSeconds);
	void TickFetchPuck(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, APuckActor* Puck);
	void TickCarry(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, APuckActor* Puck, ASnorkelerGameMode* GM);
	void TickToSpot(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC);
	void TickSignalReady(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, ASnorkelerGameMode* GM);

	// ---- state ---------------------------------------------------------------------
	float StateTime = 0.f;
	TWeakObjectPtr<APuckActor> CachedPuck;
	/** Cover: which half of the arena the bearing table is using (true = puck in the north half). */
	bool bPuckNorth = false;
	bool bHasSideChoice = false;
	/** Last puck position / time seen by TickCover, for the velocity lead. */
	FVector PrevPuckLoc = FVector::ZeroVector;
	double PrevPuckTime = 0.0;
	bool bHasPrevPuck = false;
	/** Cover: surfaced for air; cleared at RecoverBreath. */
	bool bBreathing = false;
	/** Goal referee bookkeeping for the restart in progress. */
	bool bGoalReferee = false;
	/** Where the goal referee surfaces to signal (chosen once per SignalGoal entry). */
	FVector SignalSpot = FVector::ZeroVector;
	bool bHasSignalSpot = false;
	/** 0 = surfacing, 1 = STOP wave, 2 = GOAL arms, 3 = done. */
	int32 GoalSignalStep = 0;
	float SignalTimer = 0.f;
	/** So the "ready" signal is issued once per Ready phase. */
	bool bReadySignalled = false;
	/** From the buzzer until the puck is first touched (carried, bumped, or moved off its spot) the
	    referee holds its kickoff vertex instead of chasing the led, pushed-out cover target. */
	bool bHoldKickoff = false;
	/** Where the puck was when that hold began (captured on the first Cover tick). */
	FVector KickoffPuckLoc = FVector::ZeroVector;
	bool bHasKickoffPuck = false;
};
