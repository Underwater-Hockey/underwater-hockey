// Underwater Hockey - one underwater-hockey bot: a tick-driven decision tree, no behaviour-tree assets.
// Bots play on EITHER team, so nothing in here may assume Black: every query goes through
// Me->GetTeam() and ASnorkelerGameMode::GetTeamPlayers().
#pragma once

#include "CoreMinimal.h"
#include "Math/RandomStream.h"
#include "AIController.h"
#include "UwhTypes.h"
#include "SnorkelerAIController.generated.h"

class ASnorkelerCharacter;
class ASnorkelerGameMode;
class APuckActor;
class USnorkelerMovementComponent;
class UBreathComponent;

// Coach mode (docs/coach_mode.md "Part 1 runtime"). Declared rather than included: the play data
// model is plain C++ that changes under Live Coding, and nothing in this header needs its layout -
// only SnorkelerAIController.cpp, which includes UwhPlaybookSubsystem.h. The two enums are
// opaque-enum-declared (they have a fixed underlying type), which is all a parameter needs.
struct FUwhResolvedAction;
struct FSnorkelerAiPositionDef;
enum class EUwhPassKind : uint8;
enum class EUwhContainSide : uint8;

/** What the bot is doing this tick. Evaluated top-down every frame in Tick(). */
UENUM(BlueprintType)
enum class EUwhAiState : uint8
{
	/** No pawn, no puck, or nothing to do yet. */
	Idle		UMETA(DisplayName = "Idle"),
	/** Out of breath: up to the surface and stay there until the lungs are full again. */
	BreatheUp	UMETA(DisplayName = "Breathe up"),
	/** The puck is loose and this bot has the claim on it (or is the second man in): go and get it. */
	ChasePuck	UMETA(DisplayName = "Chase puck"),
	/** An OPPONENT is carrying it: close in and take it off their stick. */
	Steal		UMETA(DisplayName = "Steal"),
	/** Carrying it: run it along the bottom at the opponent's goal and bump it in. */
	AttackGoal	UMETA(DisplayName = "Attack goal"),
	/** Wedged somewhere: rise for a moment and try again. */
	Recover		UMETA(DisplayName = "Recover"),
	/** Not on the puck: hold a formation slot on the bottom, relative to the puck and the attack
	    direction (forward slots ahead of the puck, back / cover slots goal-side of it). */
	Position	UMETA(DisplayName = "Position"),
	/** Dead ball (a goal has been scored, the buzzer has not gone): surface and swim back to my own
	    restart spot on the wall, stop there facing the centre. The whole tree is bypassed while the
	    game mode says play is not live (docs/referees.md). */
	ReturnToWall	UMETA(DisplayName = "Return to wall"),
	/** Not in the game (docs/substitutions.md): swim at the surface to my spot in the team's substitution
	    box and wait there. Bypasses the whole tree, the dead-ball ReturnToWall included. */
	Bench		UMETA(DisplayName = "Bench"),
	/** A coach-mode play has a rule for me this tick and it is not "default": the whole tree below is
	    bypassed and the rule's verb is executed instead (docs/coach_mode.md "Part 1 runtime"). The
	    sub-state is the rule's address, so GetAiDetail() reads "Scripted(<phase>/<rule>)".
	    APPENDED on purpose: this enum is reflected and its values are written into sample rows, so
	    the existing ones must not shift. */
	Scripted	UMETA(DisplayName = "Scripted")
};

/**
 * Which half of the team this swimmer plays. Real underwater hockey is 3 forwards + 3 backs: the
 * forwards work AHEAD of the puck toward the goal they attack, the backs cover the ground BETWEEN
 * the puck and their own goal. The whole formation layer is phrased in these terms.
 */
UENUM(BlueprintType)
enum class EUwhAiRole : uint8
{
	Forward	UMETA(DisplayName = "Forward"),
	Back	UMETA(DisplayName = "Back")
};

/**
 * Which slot table the formation layer is using this tick. Not reflected - it is only ever a
 * parameter of the C++ helpers below.
 *   Formation - the puck is loose: spread around it.
 *   Cover     - an opponent carries it: backs drop goal-side as a second line, forwards hold.
 *   Receive   - a teammate (or the human) carries it: receiving slots for the pass.
 */
enum class EUwhFormationMode : uint8
{
	Formation,
	Cover,
	Receive
};

/**
 * Which third of the pool the puck is in, measured from MY own goal along the attack line. The
 * Willamette zone rules hang off this: defensive third - put the puck on the nearest side wall and
 * never carry or pass through the middle in front of our own goal; centre third - bring it off the
 * wall and swing to the open side when the wall is stacked; offensive third - attack the wide front
 * of the goal and stay out of the opponents' corners. Not reflected: a C++ parameter only.
 */
enum class EUwhThird : uint8
{
	Defensive,
	Centre,
	Offensive
};

/**
 * AI for one underwater-hockey player. Bots play on either team - as teammates of the human on
 * White or as opponents on Black - so every decision is phrased as "my team" / "their team".
 *
 * Everything is procedural C++: no behaviour tree, no blackboard, no navmesh. Each tick the
 * controller picks a state from the decision tree below, turns that into a single horizontal
 * desired direction, and drives the pawn with AddMovementInput + the movement component's held
 * descend / ascend flags (never a vertical movement input - the swim physics owns the Z axis).
 * The control rotation is pointed along that direction every tick, because
 * ASnorkelerCharacter::GetStickPushDirection() reads the controller's yaw when the puck is bumped.
 *
 * Priority order:
 *   1. BreatheUp   - UBreathComponent says low (or fraction < LowBreathFraction, or an early surface
 *                    is allowed by the team's "always two down" rule): surface, and stay until the
 *                    fraction is back over RecoverBreathFraction.
 *   2. Recover     - stuck (under StuckSpeed for StuckSeconds while off the surface): rise briefly.
 *   3. AttackGoal  - I carry the puck (threat-aware heading + handoff when the air runs low).
 *   4. Steal       - an OPPONENT carries it AND I am one of the PressCount nearest (a presser).
 *   5. ChasePuck   - it is loose AND I hold the claim on it (or I am the second man in).
 *   6. Position    - everything else: hold a formation slot on the bottom (see G below).
 *
 * On top of that tree sit seven tactical layers, all tunable under "UWH|AI|Tactics" (and
 * "UWH|AI|Formation" for G):
 *   A. a random reaction delay sampled per event from the pawn's FSnorkelerSkills, during which the
 *      bot holds its last steering and takes no new decision, plus a subtle wandering heading noise;
 *   B. per-tick team awareness (Teammates / Opponents / who is down / who threatens the puck);
 *   C. threat-aware carrying: a scored candidate heading set around the goal direction, including a
 *      full 180 shield, with hysteresis;
 *   D. a handoff to a teammate who is down before the air runs out, lane-safety checked;
 *   E. breathing coordination so the team keeps DesiredDown swimmers on the bottom;
 *   F. support positioning when somebody else on my team has the puck;
 *   G. roles (Forward / Back), formation slots and depth discipline: exactly ONE bot chases a loose
 *      puck (two if an opponent is nearer), exactly PressCount press a carrier, and everybody else
 *      holds a slot measured off the puck and the attack direction. A bot that is DOWN stays down
 *      and travels along the bottom; the surface is for breathing, not for crossing the pool.
 *   H. STRATEGY ("UWH|AI|Strategy"): a data-driven formation system (3-3, 2-3-1, 3-2-1, 3-1-2,
 *      2-2-2) whose slots are expressed in the play frame - ahead along the attack direction A, and
 *      to the side toward the "strong side", the wall the puck is nearest - so every table mirrors
 *      itself when play switches walls; wall play (a shield bonus for driving up the wall, a wall
 *      shadow in the exposure model, a defensive-third wall bias, containment from the open water);
 *      swings (lateral and deep) when a wall drive is contained, the lane is blocked or the wall is
 *      stacked, with a swing-receiver slot and an opposing forward cutting the lane; corner play at
 *      both ends with a containment slot that is never left empty; and the three zone rules.
 */
UCLASS()
class POOLSNORKELER_API ASnorkelerAIController : public AAIController
{
	GENERATED_BODY()

public:
	ASnorkelerAIController(const FObjectInitializer& ObjectInitializer);

	virtual void Tick(float DeltaSeconds) override;

	// ---- reproducibility ------------------------------------------------------
	/** Pin every bot's own random stream to (run seed, profile name).
	    Without this a controller mixed a draw from the engine's GLOBAL generator into its seed, so
	    its stream depended on how many draws everything before it had taken - which in the warm
	    `-SimServe` process means the runs EARLIER IN THE BATCH. That is what made the same play,
	    the same seed and the same clock score differently from one batch to the next
	    (`tests/coach_eval/plays/_findings/_reproducibility.md`). The profile name already tells two
	    bots apart on its own, so the global draw was only ever buying variety BETWEEN SESSIONS,
	    which is what `Clear` restores. Set by USimScenarioLibrary::SetupScenario and by coach mode's
	    demo tuning; normal play never calls it.
	    Pass a World to re-seed the controllers that already exist under the new rule; the sim
	    harness spawns its bots afterwards and so passes none. */
	static void SetDeterministicSeed(int32 Seed, UWorld* World = nullptr);
	static void ClearDeterministicSeed();

	// ---- state --------------------------------------------------------------
	UFUNCTION(BlueprintPure, Category = "UWH|AI") EUwhAiState GetState() const { return State; }
	/** Human-readable state, for the log and for a HUD readout.
	    NOTE: the reflected (Blueprint-visible) name is GetAiStateName, not GetStateName: AController
	    already has its own FName GetStateName() for the controller state machine, and declaring a
	    UFUNCTION of that name on a subclass is asking UHT to reconcile two different signatures.
	    GetStateName() below is the plain C++ spelling, which merely hides the base one for callers
	    holding an ASnorkelerAIController*. */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") FString GetAiStateName() const;
	/** State plus the tactical sub-state, for the HUD and the log: "AttackGoal(shield180)",
	    "AttackGoal(wall-drive)", "AttackGoal(swing-lateral)", "AttackGoal(corner-defend)",
	    "Position(RF)", "Position(swing-recv)", "Position(contain)", "Position(cut-swing)",
	    "ChasePuck(claim)", "Steal(press-contain)", "BreatheUp(waiting-3down)". Just the state name
	    when there is no sub-state. */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") FString GetAiDetail() const;
	/** "Forward" / "Back" - which half of the team this bot plays. Derived from the position's class
	    (Forward / Wing -> Forward, Centre / Back / FullBack -> Back) and kept for older callers. */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") FString GetRoleName() const;
	UFUNCTION(BlueprintPure, Category = "UWH|AI") EUwhAiRole GetAiRole() const { return AiRole; }
	/** This bot's position for the match (LF / CF / RF / LW / C / RW / LB / CB / RB / FB). */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") EUwhPosition GetAssignedPosition() const { return AssignedPosition; }
	/** The position a player preference maps to in a formation: the first entry of the preference's
	    fallback list that the formation fields (docs/player_profile.md), or the formation's first slot
	    for Any. Never fails - every list ends on a position all five formations have. */
	static EUwhPosition ResolvePreferredPosition(EUwhFormation Formation, EUwhPreferredPosition Preference);
	UFUNCTION(BlueprintPure, Category = "UWH|AI") FString GetPositionName() const;
	/** The formation my team is playing this match ("3-3", "2-3-1", ...). */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") FString GetFormationName() const;
	UFUNCTION(BlueprintPure, Category = "UWH|AI") EUwhFormation GetMyFormation() const;
	/** Told by the passer that the puck coming at me is a SWING, so that on winning it I carry on
	    across into the open water for SwingCarrySeconds before turning at the goal. Null-safe: it is
	    a plain setter and does nothing else. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") void NotifySwingPass(bool bDeep, FVector OpenDir);
	/** Re-deal this bot's position from the roster and the team's formation. Called by the game mode
	    when the formation is changed live; harmless at any other time. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") void RefreshAssignedPosition();
	/** Pin this bot to a position for good (clears bAutoAssignPosition) and derive the legacy role
	    from it. A staged scenario names every bot's position in its run spec ("position", built by
	    FUwhPlayLoader::BuildRunSpec), because dealing by roster index only matches the spec's
	    intent when the roster is a prefix of the formation order. Logged. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") void PinPosition(EUwhPosition Position);
	/** How many of my team should be on the bottom right now: max(DesiredDown, ceil(TeamSize x DownFraction)). */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") int32 GetDesiredDown() const { return EffectiveDesiredDown; }
	/** Back to the opening state and all timers cleared; called by the game mode after a goal. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") void ResetAiState();
	/** A goal has been scored: swim back to my wall spot (state ReturnToWall) until the buzzer. The
	    dead ball itself is read off the game mode's phase every tick, so this only clears the
	    tactical hold and logs; called by ASnorkelerGameMode::BeginRestart. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") void BeginReturnToWall();
	/** The restart buzzer: leave ReturnToWall and run the kickoff reaction (ResetAiState semantics -
	    it never teleports; the game mode does that at a match start). */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") void OnBuzzer();

	// ---- tunables -----------------------------------------------------------
	/** Blade-tip distance at which a steal is attempted. 30.48 cm = 12 in, matching the pawn's own
	    ASnorkelerCharacter::StealRadius, which is what actually decides whether it lands. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float StealRadius = 60.96f;   // matches the pawn's doubled 24 in
	/** Seconds between steal attempts, so a failed one is not retried every frame. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float StealCooldownSeconds = 0.3f;
	/** Horizontal distance to the puck at which the AI stops surface-swimming and dives (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float DiveDistance = 250.f;
	/** Distance from the goal mouth at which a carried puck is bumped at it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float ShootDistance = 230.f;
	/** Seconds before another shot is taken (the puck needs its slide). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float ShootCooldownSeconds = 0.8f;
	/** Breath fraction at or below which the AI breaks off and surfaces. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float LowBreathFraction = 0.25f;
	/** Breath fraction it waits for at the surface before going back down. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float RecoverBreathFraction = 0.9f;
	/** Beyond this horizontal distance to the target the AI sprints (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float SprintDistance = 500.f;
	/** Below this speed, off the surface, the stuck timer runs (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float StuckSpeed = 10.f;
	/** Seconds of that before the AI decides it is wedged. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float StuckSeconds = 2.f;
	/** How long it rises for when it does. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float UnstickRiseSeconds = 1.5f;
	/** Every steering target is kept this far inside the basin walls (cm), so the AI never swims
	    into an end wall at the surface - which is the climb-out gesture. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float BoundsInset = 200.f;
	/** The same, inside the arena kerb (a 40 cm barrier, not a pool wall): just capsule room. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float ArenaBoundsInset = 55.f;
	/** Dead ball: the bot stops swimming back once inside this of its wall spot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float ReturnToWallStopDistance = 60.f;
	/** Players go round the water referees: horizontal repulsion inside this radius (cm; 0 = off),
	    only from referees within RefereeClearanceDepth of the bot's own depth, weighted
	    RefereeAvoidGain * (1 - d / RefereeClearance)^2 and added to the steer direction. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float RefereeClearance = 200.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float RefereeClearanceDepth = 130.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float RefereeAvoidGain = 1.4f;
	/** Coach mode only (a play is running): swimmers who are not contesting each other steer round each
	    other instead of meeting head-on. A passive / static side (the "cones") goes round the side
	    running the play; the side running the play goes round everybody in its way. Only a
	    body AHEAD of the swimmer and nearer than its target bends the line, and the push is sideways,
	    so progress is kept. 0 = off. Without it a passive forward on its way to its slot met the wall
	    swing's finisher head-on, both stopped dead, and the stuck watchdog lifted the finisher off the
	    puck. A live (default) side running no play never avoids anybody: contact stays in the game. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Coach") float CoachBodyClearance = 180.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Coach") float CoachBodyAvoidGain = 1.8f;
	/** ...and the bend is never more than this many degrees off the line the bot wanted, so going round
	    somebody can never become going the other way. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Coach") float CoachBodyAvoidMaxAngle = 45.f;
	/** How far off the line to the target a body still counts as being in the way (cm). Two swim
	    capsules are 76 cm across, so anything beyond about a metre is simply beside the path. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Coach") float CoachBodyCorridor = 110.f;
	/** Coach mode only: a chase for a loose puck stops sprinting and eases its input off inside this
	    distance (cm; 0 = off), so a receiver arrives at a landing pass instead of orbiting it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Coach") float CoachArriveDistance = 200.f;
	/** ...and holds station once the target is this close (cm), which for a loose puck means inside
	    ArmReach, so the pick-up fires whichever way the blade happens to point. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Coach") float CoachArriveStopDistance = 80.f;
	/** ...except once the puck has actually come to REST, when the receiver closes to this instead
	    (cm). The hold above exists so a receiver does not orbit a puck that is still travelling; on a
	    puck that has stopped it was a handicap, because the pick-up goes to whoever is nearest when
	    the lock expires and a converging defender only had to be willing to close the last 80 cm
	    (`_findings/swing-when-stacked.md`: their RF won a landed flick by 2 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Coach") float CoachArriveRestStopDistance = 25.f;

	// ---- court geometry (cm; see CLAUDE.md "Conventions") -------------------
	/** Goal line defended by White (the human). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float WestGoalX = 1250.f;
	/** Goal line defended by Black (the AI). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float EastGoalX = 3750.f;
	/** Both goals are centred on the pool's centre line. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") float GoalY = 1250.f;
	/** Used only if no pool has registered water bounds on the pawn. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") FVector FallbackPoolMin = FVector(0.f, 0.f, -300.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") FVector FallbackPoolMax = FVector(5000.f, 2500.f, -10.f);

	// =========================================================================
	// Tactics (A-F). Everything here is EditAnywhere so a match can be tuned live.
	// =========================================================================

	// ---- A. reaction randomness --------------------------------------------
	/** Used only when the pawn's FSnorkelerSkills leaves ReactionMin/Max at zero or inverted. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ReactionMinFallback = 0.15f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ReactionMaxFallback = 0.7f;
	/** Peak wander put on the MOVEMENT heading (deg). The control rotation - which is what a bump or a
	    flick is aimed along - is never noised, so shots and passes stay honest. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float SteeringNoiseDegrees = 6.f;
	/** How slowly that wander drifts (Hz). Two incommensurate harmonics, so it does not read as a sine. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float SteeringNoiseFrequency = 0.25f;

	// ---- B. threat ----------------------------------------------------------
	/** An opponent counts as a threat with their blade tip this close to the puck (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ThreatRadius = 180.f;
	/** ...or with their BODY inside ThreatRadius + this, and closing on the puck (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ThreatBodyMargin = 100.f;

	// ---- C. threat-aware carrying ------------------------------------------
	/** Weight on cos(angle between the candidate heading and the goal direction). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ProgressWeight = 1.f;
	/** Weight on the predicted exposure of the puck to opponents' blades. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ExposurePenalty = 2.5f;
	/** How far ahead the carry scorer predicts (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float LookaheadSeconds = 0.8f;
	/** A new candidate heading has to beat the current one by this much to be adopted (score units). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float SwitchMargin = 0.15f;
	/** How far ahead of the capsule the carried puck rides, for the prediction (cm). Matches the
	    ~1.2 m the real stick point sits at. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float CarryLeadDistance = 120.f;
	/** Floor under my own speed in the prediction, so a carrier who has just stopped still scores the
	    candidates apart (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float CarryPredictMinSpeed = 80.f;
	/** Floor under an opponent's assumed closing speed in every prediction (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float OpponentClosingMinSpeed = 100.f;
	/** Exposure falls to zero at StealRadius x this. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ExposureRadiusFactor = 3.f;
	/** How far along a non-zero candidate heading the steering target is placed (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float CarrySteerDistance = 400.f;

	// ---- D. handoff ---------------------------------------------------------
	/** Below this breath fraction a carrier starts looking for somebody to give the puck to. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float HandoffBreathFraction = 0.45f;
	/** Pass range = Skills.FlickDistance x this, so a bump or a flick can reach the receiver. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float PassRangeFactor = 1.6f;
	/** Points sampled along a pass lane when testing it for interception. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") int32 PassLaneSamples = 5;
	/** A lane point is unsafe if a predicted opponent blade is within StealRadius x this of it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float PassLaneClearFactor = 2.f;
	/** Lead the receiver by their velocity x this (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float PassLeadSeconds = 0.5f;
	/** Aim this far in front of the receiver's blade tip (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float PassAimAhead = 60.f;
	/** Assumed puck speed along a pass lane, used only to time the interception prediction (cm/s).
	    A bump leaves the stick at sqrt(2 * SlideDeceleration * BumpDistance) ~ 175. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float PassSpeedEstimate = 175.f;
	/** At or below this breath fraction (or once UBreathComponent reports out-of-breath) a cornered
	    carrier stops holding and dumps the puck away from the nearest opponent. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ForcedReleaseFraction = 0.05f;
	/** A receiver leads a sliding / flying puck by its velocity x this (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ReceiveLeadSeconds = 0.5f;

	// ---- E. breathing coordination -----------------------------------------
	/** How many of my team should be on the bottom at any moment. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") int32 DesiredDown = 2;
	/** Breath fraction at which a bot would LIKE to top up - allowed only if enough teammates stay down. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float EarlySurfaceFraction = 0.6f;

	// ---- F. support positioning --------------------------------------------
	/** How far ahead of the carrier (toward the goal) a receiving slot sits (cm). Also the distance
	    over which the approach to any slot eases its input off. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float SupportDistance = 250.f;
	/** How far off the carrier's line to the goal that spot is swung (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float SupportSideAngle = 45.f;
	/** Legacy hold radius for the old single support spot. The formation layer uses SlotHoldDistance
	    instead; this is kept so a saved asset that set it still loads. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float SupportHoldDistance = 80.f;
	/** Hysteresis on the chase / press claim: once I am on the puck I keep the job unless a teammate's
	    predicted intercept beats mine by more than this (cm). Without it two bots swap claims every
	    few frames. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Tactics") float ChaseClaimMargin = 100.f;

	// =========================================================================
	// G. Roles, formation slots and depth discipline ("UWH|AI|Formation")
	// =========================================================================
	/** Which half of the team this bot plays. Assigned at possession from the bot's rank inside its
	    own team (F, B, F, B, ... down a name-sorted roster) unless bAutoAssignRole is cleared, in
	    which case whatever is set here in the editor stands.
	    NOTE the spelling: it CANNOT be called `Role`. AActor already owns a reflected property of that
	    name (the private ENetRole behind GetLocalRole()), and UHT refuses a UPROPERTY that shadows one
	    in a parent class. GetAiRole() / GetRoleName() are the accessors. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") EUwhAiRole AiRole = EUwhAiRole::Forward;
	/** Clear this to pin AiRole by hand in the editor / in Blueprint. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") bool bAutoAssignRole = true;

	/** How many teammates press a carried puck. The rest cover or hold. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") int32 PressCount = 2;
	/** Fraction of the team that should be on the bottom at any moment; DesiredDown becomes
	    max(DesiredDown, ceil(TeamSize x this)) - a 6-a-side team keeps 3 down. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float DownFraction = 0.5f;
	/** A surfaced bot dives early (before RecoverBreathFraction) once the team is short of bodies on
	    the bottom, provided it has at least this much air. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float EarlyDiveBreathFraction = 0.6f;
	/** A surfaced bot also dives when the PUCK comes this close, whatever its slot is doing (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float PuckDiveDistance = 450.f;
	/** Penalty added to a swimmer's intercept distance when they are not already down, so the claim
	    goes to somebody who is on the bottom rather than somebody who still has to dive (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float SurfaceChasePenalty = 150.f;

	// ---- slot geometry, all measured off the puck along the attack direction A --
	/** Forward wing slots: A x this, swung +/- ForwardSlotSide across it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float ForwardSlotAhead = 350.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float ForwardSlotSide = 250.f;
	/** The centre forward, furthest up the pool (cm ahead of the puck). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float ForwardCentreAhead = 500.f;
	/** Back wing slots: goal-side of the puck by this, swung +/- BackSlotSide (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float BackSlotBehind = 300.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float BackSlotSide = 250.f;
	/** The deepest back (cm goal-side of the puck). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float BackCentreBehind = 500.f;
	/** Cover slots taken by the backs who are NOT pressing a carrier: goal-side of the puck by this,
	    +/- CoverSide across it, so the carrier's break runs into a second line (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float CoverDistance = 250.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float CoverSide = 200.f;
	/** Trailing slot behind a teammate who is carrying: the safety pass (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float TrailDistance = 250.f;
	/** The long option: one forward this far up the pool from the carrier (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float LongOptionDistance = 450.f;
	/** Only re-target a slot once it has drifted this far from the one being held (cm). Without the
	    hysteresis a bot chases the slot around as the puck moves and never settles. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float SlotRefresh = 120.f;
	/** Inside this the bot is "at" its slot: no movement input at all, just face the puck (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float SlotHoldDistance = 70.f;

	// ---- court, for clamping slots (cm; CMAS pitch, see CLAUDE.md "Conventions") --
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float CourtMinX = 1250.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float CourtMaxX = 3750.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float CourtMinY = 500.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float CourtMaxY = 2000.f;
	/** No slot is ever placed within this of either goal mouth - standing in the trough is not a
	    position, it is a penalty (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Formation") float GoalKeepOut = 250.f;

	// =========================================================================
	// H. Strategy: positions, wall play, swings, corners and zone rules
	//    ("UWH|AI|Strategy"). Everything here is measured in the PLAY frame:
	//    A = the unit attack direction, S = the unit vector from the puck toward
	//    the side wall it is nearest ("the strong side").
	// =========================================================================
	/** This bot's position for the match. Dealt from its index inside the team roster against the
	    team's formation table (the human, if there is one, takes the first slot) unless
	    bAutoAssignPosition is cleared. AiRole is derived from the position's class. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") EUwhPosition AssignedPosition = EUwhPosition::LF;
	/** Clear this to pin AssignedPosition by hand in the editor / in Blueprint. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") bool bAutoAssignPosition = true;
	/** Formation used when there is no ASnorkelerGameMode to ask (a test map). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") EUwhFormation FallbackFormation = EUwhFormation::F_3_3;
	/** Clear to fall back on the old Forward / Back slot tables (layer G) instead of the position
	    tables. Kept so the two layers can be compared in an experiment. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") bool bUseFormationPositions = true;

	// ---- wall play ----------------------------------------------------------
	/** A side wall (pool Y min / Y max) closer than this to the puck makes the carrier a wall player (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float WallAffinityDistance = 450.f;
	/** Score bonus for a heading that drives ALONG the wall toward the goal with my body between the
	    wall and the nearest opponent - the curl the wiki's wall-play page describes. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float WallShieldBonus = 0.6f;
	/** Inside this of the wall, an opponent's blade cannot get between the puck and the wall, so that
	    side is dropped from the exposure model (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float WallBladeShadow = 60.f;
	/** In my DEFENSIVE third the carrier prefers the nearest side wall over the middle by this much:
	    never carry through the open water in front of our own goal. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float DefensiveWallBias = 0.8f;
	/** How far from my own goal line that rule applies (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float DefensiveThirdDepth = 1250.f;
	/** Length of one third of the pool along the attack line, for the zone rules (cm). The goals are
	    2500 apart, so 833 gives three real bands. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float ThirdLength = 833.f;
	/** A presser containing a wall carrier offsets its approach toward the pool centre while the puck
	    is this close to a wall (cm): contain from the open-water side, never from behind. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float WallContainDistance = 120.f;
	/** How far toward the pool centre that offset is (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float PressContainOffset = 90.f;

	// ---- swings -------------------------------------------------------------
	/** A wall drive that has lasted this long counts as contained, and the carrier looks to swing (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float WallStallSeconds = 2.5f;
	/** ...provided it has made less than this much ground along the wall toward the goal (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float WallStallProgress = 60.f;
	/** A deep swing leaves at least this far back from the attack line A (deg): the window is
	    180 - SwingAngleMax .. 180 - SwingAngleMin off A, i.e. 100..150 deg by default. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingAngleMin = 30.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingAngleMax = 80.f;
	/** A LATERAL swing is a pass straight across: within this of 90 deg off A (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingLateralHalfAngle = 25.f;
	/** At or beyond this angle off A the swing is logged as deep rather than lateral (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingDeepAngle = 105.f;
	/** How long the receiver of a swing keeps carrying across into the open water before turning at
	    the goal (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingCarrySeconds = 2.f;
	/** How far off the attack line that continuation runs (deg toward the open side). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingCarryAngle = 45.f;
	/** The weak-side wing / weak-side back hold a swing-receiver slot this far from the puck (cm)... */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingSlotDistance = 180.f;
	/** ...swung this far BACK from the puck toward the open side (deg off -A). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingSlotAngle = 45.f;
	/** How far down the predicted swing lane an intercepting forward sits (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float SwingCutDistance = 250.f;
	/** The wall counts as stacked with this many opponents inside WallStackRadius of the puck on the
	    wall side - swing to the open side rather than pushing straight. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") int32 WallStackCount = 2;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float WallStackRadius = 250.f;

	// ---- corners ------------------------------------------------------------
	/** The puck is "in the corner" within this of a POOL corner (cm). The court's own lines are floor
	    markings; the real walls - and the real corners - are the pool's. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float CornerRadius = 500.f;
	/** The containment slot sits this far out of the corner toward the centre of the pool (cm). It is
	    never left empty while the puck is in a corner: it is what stops the breakaway. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float CornerContainDistance = 350.f;
	/** A forward waits this far up the wall from the corner for the exit pass (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float CornerExitDistance = 500.f;
	/** How far off the wall that waiting forward stands (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float CornerWallBand = 150.f;
	/** Penalty on any heading that takes the puck off the wall into the open water in front of our own
	    goal while it is in OUR corner. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float CornerOpenWaterPenalty = 1.5f;
	/** Bonus for taking a puck won in THEIR corner up the end wall at the goal, or 45 deg out of the
	    corner into space and back at it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float CornerAttackBonus = 0.7f;
	/** In the offensive third, a penalty on headings that carry the puck into the opponents' corners,
	    where they are strong. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI|Strategy") float OffensiveCornerAvoid = 0.5f;

	/** Refresh CourtMinX/MaxX/MinY/MaxY and West/EastGoalX/GoalY from ASnorkelerGameMode's active court. */
	void SyncCourtBoundsFromGameMode();

protected:
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

	/** Current state; transitions are logged. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|AI") EUwhAiState State = EUwhAiState::Idle;
	/** Tactical sub-state inside the current state ("shield180", "support", "waiting-2down", ...).
	    Empty when there is nothing to add. Changes are logged. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|AI") FString SubState;

	/** The pawn, cast once on possession. */
	UPROPERTY() TWeakObjectPtr<ASnorkelerCharacter> Swimmer;

	// ---- helpers ------------------------------------------------------------
	/** Nearest puck in the level (cached; the level has exactly one). */
	APuckActor* FindPuck();
	/** Feed one horizontal desired direction to the pawn and aim the control rotation along it.
	    bNoise adds the subtle wandering offset to the MOVEMENT direction only. */
	void SteerToward(ASnorkelerCharacter* Me, const FVector& TargetPoint, bool bSprint, float InputScale = 1.f, bool bNoise = true);
	/** Held vertical intent. Always both, every tick, so nothing is left latched. Not const: it also
	    records what was held, so a reaction delay can re-issue exactly this. */
	void SetVertical(USnorkelerMovementComponent* MC, bool bDescend, bool bAscend);
	/** Swim to the puck. Thin wrapper over SwimToPoint with the chase / press rules on. */
	void SwimToPuck(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const FVector& PuckLoc);
	/** Move to (and then hold) a slot: travel there under the depth rules, stop pushing inside
	    SlotHoldDistance and face FaceTarget so a pass can be taken on the blade. */
	void SwimToSupport(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const FVector& Support, const FVector& FaceTarget);

	// ---- G. depth discipline ------------------------------------------------
	/** Decide (and assert) this tick's vertical intent, and report whether the bot is travelling along
	    the bottom. DOWN with air stays down, whatever the distance; at the surface it dives only when
	    the target is inside DiveDistance (plus the head-on closing term for a chase / press), or the
	    puck is inside PuckDiveDistance, and only with the air for it. */
	bool UpdateDepth(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, float TargetDist, bool bChaseOrPress);
	/** Travel to a point under those rules: cruise along the bottom, sprint only for a chase / press
	    inside SprintDistance (or across a long surface leg). */
	void SwimToPoint(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const FVector& Point, bool bChaseOrPress);
	/** At the slot: no movement input, hold the depth, put the nose on FaceTarget. */
	void HoldStation(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const FVector& FaceTarget);
	/** The dead-ball behaviour, run INSTEAD of the tree while play is not live: surface, swim to my own
	    wall spot (ASnorkelerGameMode::GetTeamStartLocationAt with my RestartWallY), stop inside
	    ReturnToWallStopDistance, face the centre, keep the ascend held. Sub-state "swim" / "wall". */
	void TickReturnToWall(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const ASnorkelerGameMode* GM);
	/** Bench: to my bench spot in the substitution box at the surface (sprinting across a long leg when
	    called off), then face the pitch and wait. Sub-state "to-box" / "to-spot" / "box". */
	void TickBench(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, const ASnorkelerGameMode* GM);
	/** The basin the AI is allowed to swim in, shrunk by BoundsInset. */
	FBox GetPlayBounds(const ASnorkelerCharacter* Me) const;
	/** Point in the goal the AI is attacking (the goal its opponents defend). */
	FVector GetAttackGoalPoint(const ASnorkelerCharacter* Me) const;
	void EnterState(EUwhAiState NewState);
	static FString StateToString(EUwhAiState S);
	/** Set the sub-state, logging the change. */
	void SetSubState(const FString& NewSub);

	// =========================================================================
	// Tactics helpers (implementations in the .cpp; all null-safe)
	// =========================================================================
	/** Seed the per-controller stream off the pawn's profile name (plus the run seed when one has
	    been set, else a draw from the engine's global generator), so two bots that share a class
	    still differ. Also picks this bot's noise phases and its preferred support side. */
	void SeedRandom(const APawn* ForPawn);
	/** Sample a fresh reaction delay from the pawn's skills and log it. */
	void TriggerReaction(const ASnorkelerCharacter* Me, const TCHAR* Why);
	/** Refill Teammates / Opponents from the game mode (or, failing that, from the level). */
	void GatherTeam(ASnorkelerCharacter* Me);

	/** "Down" = in the Underwater swim state. */
	static bool IsDown(const ASnorkelerCharacter* C);
	/** Down, or on the way down (descend held / diving intent). */
	static bool IsDownOrDiving(const ASnorkelerCharacter* C);
	/** Skills.Name if it has one, else the actor name. For logs. */
	static FString NameOf(const ASnorkelerCharacter* C);
	/** Breath fraction, 1 when there is no breath component to ask. */
	static float BreathFractionOf(const ASnorkelerCharacter* C);
	/** How many of my teammates (me excluded, the human included) are down right now. */
	int32 CountTeammatesDown() const;
	/** Teammates on the bottom who are NOT already on their way up to breathe (a bot that decided to
	    surface this tick is still Underwater for a second or two). The early-surface and cycle rules
	    read this, so several bots deciding in the same tick cannot all leave on the same head-count. */
	int32 CountTeammatesStayingDown() const;
	/** True while this bot has decided to go up and breathe (or is up breathing). */
	bool IsRecoveringBreath() const { return bBreathRecovering; }

	/** Nearest opponent threatening the puck at PuckLoc, or null. OutDist is that opponent's blade
	    distance to the puck. */
	ASnorkelerCharacter* FindNearestThreat(const FVector& PuckLoc, float& OutDist) const;
	/** Where an opponent's blade tip is predicted to be after T seconds of closing on Toward. */
	FVector PredictOpponentBlade(const ASnorkelerCharacter* Opp, const FVector& Toward, float T) const;
	/** Index into the candidate heading table (see the .cpp) that best carries the puck right now. */
	int32 ScoreCarryHeadings(const ASnorkelerCharacter* Me, const FVector& PuckLoc, const FVector& GoalDir,
		float MySpeed, int32 CurrentIndex) const;
	/** True if no predicted opponent blade comes within StealRadius * PassLaneClearFactor of any of
	    PassLaneSamples points along From -> To. */
	bool IsLaneSafe(const FVector& From, const FVector& To) const;
	/** A teammate who is down (or diving), inside pass range, with a safe lane. Null if there is none. */
	ASnorkelerCharacter* FindHandoffTarget(const ASnorkelerCharacter* Me, FVector& OutAimPoint, float& OutDist) const;
	/** Aim at the receiver and bump or flick the puck to them. True if the puck actually left the stick. */
	bool TryHandoff(ASnorkelerCharacter* Me);
	/** The spot ~SupportDistance ahead-and-to-the-side of Anchor, toward the goal I attack.
	    SUPERSEDED by the Receive slot table in G (which places both sides at once instead of picking
	    one); kept because it is the geometry those slots are built from and is handy for tuning. */
	FVector ComputeSupportPoint(const ASnorkelerCharacter* Me, const FVector& Anchor) const;
	/** True when this bot is the one who should go for the loose puck (nobody on my team is clearly
	    nearer). SUPERSEDED by UpdateAssignments, which ranks the whole team rather than comparing
	    pairwise - the pairwise rule let every bot inside the margin go, which is what produced the
	    stack of three or four swimmers on the puck in the 6v6 study. */
	bool ShouldChaseLoosePuck(const ASnorkelerCharacter* Me, const FVector& PuckLoc) const;
	/** Where a loose puck is heading: its position plus the measured velocity x ReceiveLeadSeconds. */
	FVector PredictPuckRest(const FVector& PuckLoc) const;

	// =========================================================================
	// G. Roles and formation slots
	// =========================================================================
	/** Every live swimmer on my side (me included), in a deterministic name-sorted order. Returns my
	    own index in that roster, or INDEX_NONE. */
	int32 GetTeamRoster(const ASnorkelerCharacter* Me, TArray<ASnorkelerCharacter*>& Out) const;
	/** F, B, F, B, ... down the name-sorted roster: deterministic, and different for each bot. */
	EUwhAiRole ComputeRoleFor(const ASnorkelerCharacter* C) const;
	/** A bot's own AiRole when it has an ASnorkelerAIController pinned by hand, else ComputeRoleFor. */
	EUwhAiRole RoleOf(const ASnorkelerCharacter* C) const;
	/** (Re)assign AiRole from the roster; logged. Does nothing when bAutoAssignRole is false. */
	void AssignRole(ASnorkelerCharacter* Me);
	static FString RoleToString(EUwhAiRole R);

	/** Unit vector toward the goal I attack: +X for White (attacks EAST), -X for Black. */
	FVector GetAttackDir(const ASnorkelerCharacter* Me) const;
	/** Keep a slot inside the court and out of both goal troughs. */
	FVector ClampSlot(const ASnorkelerCharacter* Me, const FVector& P) const;
	/** Predicted intercept cost of a swimmer for a point: 2D distance, plus SurfaceChasePenalty when
	    they still have to get down. Huge for somebody who cannot go. */
	float InterceptCost(const ASnorkelerCharacter* C, const FVector& Target) const;
	/** Work out who chases / presses and who forms up, from the whole team's intercept costs. Fills
	    bIsChaser / bIsDoubleChaser / bIsPresser and FormationMembers. */
	void UpdateAssignments(ASnorkelerCharacter* Me, const FVector& PuckLoc, ASnorkelerCharacter* Holder, bool bPuckLoose);
	/** The slot table for one role in one mode, measured off Anchor along the attack direction. */
	void BuildSlotsForRole(const ASnorkelerCharacter* Me, const FVector& Anchor, EUwhAiRole ForRole,
		EUwhFormationMode Mode, TArray<FVector>& OutPoints, TArray<FString>& OutNames) const;
	/** My slot out of that table: nearest-slot greedy over everybody in my role group, so two bots
	    never share one. OutName is the sub-state ("fwd-L", "cover-R", ...). */
	FVector ChooseFormationSlot(const ASnorkelerCharacter* Me, const FVector& Anchor,
		EUwhFormationMode Mode, FString& OutName) const;

	// =========================================================================
	// H. Positions, wall play, swings, corners, zones
	// =========================================================================
	/** The formation C's team is playing, from the game mode; FallbackFormation if there is none. */
	EUwhFormation GetTeamFormation(const ASnorkelerCharacter* C) const;
	/** Every live swimmer on C's side in POSITION order: the human (if any) first, then the bots in
	    name order, so the whole team derives the same line-up. Returns C's index, or INDEX_NONE. */
	int32 GetPositionRoster(const ASnorkelerCharacter* C, TArray<ASnorkelerCharacter*>& Out) const;
	/** C's position: its index in that roster against its team's formation table. */
	EUwhPosition ComputePositionFor(const ASnorkelerCharacter* C) const;
	/** C's own AssignedPosition when it is a bot, else ComputePositionFor (the human). */
	EUwhPosition PositionOf(const ASnorkelerCharacter* C) const;
	/** (Re)assign AssignedPosition (and the derived AiRole) from the roster; logged. */
	void AssignPosition(ASnorkelerCharacter* Me);
	/** The behaviour class of a position in a formation; Forward if the table has nothing to say. */
	EUwhPositionClass ClassOf(const ASnorkelerCharacter* C) const;
	static EUwhAiRole RoleForClass(EUwhPositionClass InClass);

	// ---- field geometry -----------------------------------------------------
	/** The basin itself (NOT inset, unlike GetPlayBounds): the pool walls are what wall play is about. */
	FBox GetBasin(const ASnorkelerCharacter* Me) const;
	/** Distance from P to the nearer SIDE wall (pool Y min / Y max); OutToWall is the unit vector at
	    that wall. Falls back to (0,1,0) and a huge distance if there is no basin. */
	float GetSideWallDistance(const ASnorkelerCharacter* Me, const FVector& P, FVector& OutToWall) const;
	/** The play frame's S axis: from P toward the side wall it is nearest ("the strong side"). */
	FVector GetStrongSideDir(const ASnorkelerCharacter* Me, const FVector& P) const;
	/** The goal MY team defends (the mirror of GetAttackGoalPoint). */
	FVector GetOwnGoalPoint(const ASnorkelerCharacter* Me) const;
	/** Which third of the pool P is in, measured from my own goal along the attack line. */
	EUwhThird GetThird(const ASnorkelerCharacter* Me, const FVector& P) const;
	/** True if P is within CornerRadius of a POOL corner at the end given (ours or theirs). OutCorner
	    is that corner. */
	bool IsInCorner(const ASnorkelerCharacter* Me, const FVector& P, bool bOurEnd, FVector& OutCorner) const;
	/** WallStackCount or more opponents inside WallStackRadius of P on the wall side of it. */
	bool IsWallStacked(const ASnorkelerCharacter* Me, const FVector& P) const;
	/** Refresh the per-tick field context (wall, strong side, corners, third) off the puck. */
	void UpdateFieldContext(const ASnorkelerCharacter* Me, const FVector& PuckLoc);

	// ---- swings -------------------------------------------------------------
	/** A teammate in the open water at a swing angle with a safe lane. bOutDeep says whether it is a
	    deep swing (a kick-back at an angle) rather than a lateral one (straight across). */
	ASnorkelerCharacter* FindSwingTarget(const ASnorkelerCharacter* Me, FVector& OutAimPoint,
		float& OutDist, bool& bOutDeep) const;
	/** Aim, release (bump or flick by distance) and tell the receiver it is a swing. */
	bool TrySwing(ASnorkelerCharacter* Me, bool& bOutDeep);
	/** True when the carrier should be looking for a swing at all: a contained wall drive, a blocked
	    lane, or a stacked wall outside the offensive third. */
	bool ShouldLookForSwing(const ASnorkelerCharacter* Me, const FVector& PuckLoc, bool bThreatened) const;
	/** Where a swing by the OPPOSING carrier at PuckLoc would most likely go, for the cut-off slot. */
	FVector PredictOpponentSwingPoint(const ASnorkelerCharacter* Me, const FVector& PuckLoc) const;

	// ---- position slots -----------------------------------------------------
	/** One position's slot in world space for the mode given, in the play frame (A / S). */
	FVector BuildPositionSlot(const ASnorkelerCharacter* Me, const FVector& Anchor, const FVector& A,
		const FVector& StrongSide, EUwhPosition Position, EUwhFormationMode Mode, FString& OutName) const;
	/** My slot from the POSITION tables, with the corner / swing / cut-off overrides applied and the
	    same nearest-slot greedy over everybody holding shape, so two bots never share one. */
	FVector ChoosePositionSlot(const ASnorkelerCharacter* Me, const FVector& Anchor,
		EUwhFormationMode Mode, FString& OutName) const;

	// =========================================================================
	// Coach mode: scripted plays (docs/coach_mode.md "Part 1 runtime")
	//
	// A play is a LAYER over this tree, never a replacement for it. Everything below is dead code
	// until UUwhPlaybookSubsystem has a play loaded and started: GetActiveRule() then hands back one
	// already-resolved action per bot per tick, and the hook in Tick runs it instead of the state
	// machine. A "default" rule (or no rule at all) falls straight through, so a bot with no play
	// behaves exactly as it always has.
	// =========================================================================
	/** Execute one resolved play action. Every verb maps onto the helpers above (SwimToPoint,
	    SwimToSupport, HoldStation, SwimToPuck, TickSteal, ScoreCarryHeadings, PassToReceiver...), and
	    every one of them asserts this tick's vertical intent, exactly as the tree's states do. */
	void ExecuteScriptedAction(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC,
		const FUwhResolvedAction& Action, float DeltaSeconds);
	/** The Steal approach - the blade-on-the-puck geometry, the containment offset and (optionally)
	    the attempt itself. Shared by the Steal STATE and by a play's "press" / "steal" verbs, which
	    differ only in whether the steal is attempted and which side the contain comes from.
	    EUwhContainSide::None keeps the tree's own rule (contain a wall carrier from the open water).
	    The sub-state is only written while State is Steal: under a play it is the rule's address. */
	void TickSteal(ASnorkelerCharacter* Me, USnorkelerMovementComponent* MC, bool bAttemptSteal,
		EUwhContainSide Contain);
	/** Aim at a CHOSEN receiver's blade (led by Lead seconds of their velocity, PassLeadSeconds when
	    Lead < 0) and release. The aiming half of TryHandoff / TrySwing, factored out so there is one
	    aiming path: Kind Auto bumps inside Skills.BumpDistance and flicks beyond it. False (and
	    nothing released) if we are not carrying, are off the bottom, or bRequireClearLane and the
    lane is not safe. Logs nothing - the callers say what the pass was for.
	    bAimedRelease (a scripted `pass_to`): lead a moving receiver by the puck's own travel time and
	    send the puck ALONG THE AIM rather than along the blade, so the pass goes where the coach drew
	    it without waiting for the body to turn. The tree's own handoff leaves it false. */
	bool PassToReceiver(ASnorkelerCharacter* Me, ASnorkelerCharacter* Receiver, EUwhPassKind Kind,
		float Lead, bool bRequireClearLane, bool bAimedRelease = false);
	/** A position's effective slot row: the playbook's formation override for C's team when there is
	    one, else the built-in table. EVERY read of a position's slots, flags or class inside this
	    controller goes through here, so a Tier-1 formation override needs no other change. */
	bool GetPositionDef(const ASnorkelerCharacter* C, EUwhPosition Position, FSnorkelerAiPositionDef& Out) const;

	// ---- state timers -------------------------------------------------------
	float StateTime = 0.f;
	float StealTimer = 0.f;
	float ShootTimer = 0.f;
	float StuckTimer = 0.f;
	float RecoverTimer = 0.f;
	/** Latched between "breath went low" and "breath is full again". */
	bool bBreathRecovering = false;

	TWeakObjectPtr<APuckActor> CachedPuck;

	// ---- A. reaction --------------------------------------------------------
	/** Per-controller stream: seeded in SeedRandom() from the profile name plus either the pinned
	    run seed (SetDeterministicSeed) or a draw from the engine's global generator. */
	FRandomStream Rng;
	bool bRngSeeded = false;
	/** Counts down; while positive the bot takes no new decision and re-issues its held steering. */
	float ReactionTimer = 0.f;
	/** The steering that was in force when the reaction delay started. */
	FVector HeldSteerTarget = FVector::ZeroVector;
	float HeldInputScale = 1.f;
	bool bHeldSprint = false;
	bool bHeldDescend = false;
	bool bHeldAscend = false;
	bool bHasHeldSteer = false;
	/** TickSteal's last decision was the close press hold (no input). The reaction gate reads it. */
	bool bPressHolding = false;
	/** Wander phases for the steering noise. */
	float NoisePhaseA = 0.f;
	float NoisePhaseB = 0.f;
	float NoiseRateB = 1.7f;
	/** Which side of the carrier this bot prefers to support on when the two sides are even. */
	bool bSupportLeft = false;

	// ---- B. team ------------------------------------------------------------
	// Weak pointers, so no UPROPERTY is needed to keep anything alive. Rebuilt every tick.
	TArray<TWeakObjectPtr<ASnorkelerCharacter>> Teammates;
	TArray<TWeakObjectPtr<ASnorkelerCharacter>> Opponents;

	// ---- C. carry hysteresis ------------------------------------------------
	int32 CarryHeadingIndex = 0;
	/** Seconds the current evasive carrying heading has been held. (Was a file-static map keyed on the
	    controller so the fix could go in under Live Coding; now a plain member, reset with the other
	    timers in ResetAiState.) */
	float CarryHeadingAge = 0.f;

	// ---- G. roles, assignments and the held slot ----------------------------
	/** Team size the AiRole was computed for, so the role is re-derived when bots join or leave. */
	int32 RoleTeamSize = 0;
	/** So the role is logged once, not every time the roster is re-counted. */
	bool bRoleLogged = false;
	/** max(DesiredDown, ceil(TeamSize x DownFraction)), recomputed every tick. */
	int32 EffectiveDesiredDown = 2;
	/** This tick's team-awareness snapshot, so the depth rules can be asked anywhere. */
	int32 TickTeammatesDown = 0;
	FVector TickPuckLoc = FVector::ZeroVector;
	bool bTickHasPuck = false;
	/** This tick's job: the claim on a loose puck, the second man in, or one of the pressers. */
	bool bIsChaser = false;
	bool bIsDoubleChaser = false;
	bool bIsPresser = false;
	/** Was I on the puck last tick? Drives the ChaseClaimMargin hysteresis. */
	bool bWasOnPuck = false;
	/** Everybody on my side who is holding a slot this tick (me included), for the greedy assignment. */
	TArray<TWeakObjectPtr<ASnorkelerCharacter>> FormationMembers;
	/** The slot currently being held, and its name; only re-targeted when it drifts SlotRefresh. */
	FVector CurrentSlot = FVector::ZeroVector;
	FString CurrentSlotName;
	bool bHasSlot = false;

	// ---- event detection ----------------------------------------------------
	TWeakObjectPtr<ASnorkelerCharacter> LastCarrier;
	bool bHadCarrier = false;
	/** Measured puck velocity (differenced across ticks - the puck is kinematic, so AActor::GetVelocity
	    reports nothing). Lightly smoothed. */
	FVector PuckVelocity = FVector::ZeroVector;
	FVector LastPuckLoc = FVector::ZeroVector;
	bool bHasLastPuckLoc = false;
	/** Log throttles, so a steady condition does not spam the log every frame. */
	bool bLoggedStayDown = false;
	bool bLoggedHolding = false;

	/** Coach mode: my team is running "passive" this tick (it positions and covers but never steals).
	    Refreshed once per tick from UUwhPlaybookSubsystem::GetTeamMode; false whenever no play is
	    loaded, which is what keeps the unscripted tree untouched. */
	bool bTickPassiveTeam = false;
	/** CoachBodyClearance mode for this tick: 0 off, 1 my side is a cone, 2 my side runs the play. */
	uint8 TickCoachAvoid = 0;

	// ---- H. strategy state --------------------------------------------------
	/** Team size AssignedPosition was computed for, so it is re-derived when bots join or leave. */
	int32 PositionTeamSize = 0;
	bool bPositionLogged = false;

	/** This tick's field context, refreshed by UpdateFieldContext off the puck. */
	TWeakObjectPtr<ASnorkelerCharacter> TickHolder;
	bool bTickPuckLoose = false;
	/** Unit vector from the puck toward the side wall it is nearest, and that distance (cm). */
	FVector TickStrongSide = FVector(0.0, 1.0, 0.0);
	float TickWallDist = 1.0e9f;
	/** The puck is inside CornerRadius of a pool corner at our end / at their end; TickCorner is it. */
	bool bTickOwnCorner = false;
	bool bTickTheirCorner = false;
	FVector TickCorner = FVector::ZeroVector;
	EUwhThird TickThird = EUwhThird::Centre;
	bool bTickWallStacked = false;

	/** Wall-drive containment: how long the carrier has been driving a wall and how much ground it has
	    made along it since that drive started. */
	bool bInWallDrive = false;
	float WallDriveTimer = 0.f;
	float WallDriveStartAlong = 0.f;
	/** A swing has been played AT me and is still on its way: the carry only starts once I win it. */
	bool bSwingPending = false;
	float SwingPendingTimer = 0.f;
	/** Counts down while a swing I have just received is still being carried across. */
	float SwingCarryTimer = 0.f;
	bool bSwingWasDeep = false;
	/** The open-water direction AS THE PASSER SAW IT. Latched, because once the puck has crossed the
	    pool the receiver's own nearest wall is the other one, and re-deriving "open" every tick would
	    turn the carry straight back into the traffic the swing just left. */
	FVector SwingCarryDir = FVector::ZeroVector;
	/** So the swing / wall-drive transitions are logged once, not every frame. */
	bool bLoggedWallDrive = false;
};
