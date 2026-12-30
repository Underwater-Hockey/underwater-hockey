// Underwater Hockey - the coach-mode play runtime (docs/coach_mode.md "Part 1 runtime"): one loaded
// play per team, the phase state machine, the play clock, edge-triggered events, expectation
// scoring, the formation override, and the per-bot "what does the play want me to do this tick".
//
// Ownership (M1): UwhPlaybookSubsystem.cpp implements this file. It also registers the Coach.*
// console commands (FAutoConsoleCommandWithWorldAndArgs) and the puck / game-mode delegate
// bindings. ASnorkelerAIController::Tick asks GetActiveRule() and runs the resolved action.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "UwhTypes.h"
#include "UwhPlaybook.h"
#include "UwhPlaybookSubsystem.generated.h"

class ASnorkelerCharacter;
class APuckActor;
class ASnorkelerGameMode;

/**
 * A rule's action with every point already resolved to world space for one bot, this tick. The
 * controller executes it without knowing anything about the play format.
 */
struct FUwhResolvedAction
{
	EUwhPlayVerb Verb = EUwhPlayVerb::Default;
	FString PhaseId;
	FString RuleId;
	/** The position whose rule list this came from ("LW"), so the HUD can label the human's cue
	    without parsing the rule id. */
	FString Position;
	bool bHasTarget = false;
	FVector Target = FVector::ZeroVector;
	bool bHasFace = false;
	FVector Face = FVector::ZeroVector;
	EUwhPlaySpeed Speed = EUwhPlaySpeed::Cruise;
	EUwhPlayDepth Depth = EUwhPlayDepth::Auto;
	EUwhCarryStyle Style = EUwhCarryStyle::Direct;
	EUwhPassKind Kind = EUwhPassKind::Auto;
	EUwhContainSide Contain = EUwhContainSide::None;
	float Lead = -1.f;
	bool bRequireClearLane = false;
	TWeakObjectPtr<ASnorkelerCharacter> Receiver;
	TWeakObjectPtr<ASnorkelerCharacter> ScreenOpponent;
	bool bDumpAwayFromThreat = false;

	bool IsDefault() const { return Verb == EUwhPlayVerb::Default; }
};

/**
 * One line of the ghost preview the coach sees before Coach.Run (docs/coach_mode.md "Part 2"): a
 * position's first-phase intent, resolved against the staged picture. From is where the swimmer
 * stands, To the point its first matching rule steers to (bHasTo false for a verb with no point,
 * e.g. wait / chase_puck, where Label alone is drawn), Verb the verb, Label what the HUD writes.
 */
struct FUwhGhostLine
{
	FString Position;
	EUwhPlayVerb Verb = EUwhPlayVerb::Default;
	FVector From = FVector::ZeroVector;
	FVector To = FVector::ZeroVector;
	bool bHasTo = false;
	FString Label;
};

/** One expectation's live state. */
struct FUwhExpectResult
{
	FString Id;
	FString Text;
	/** -1 pending, 0 failed, 1 passed. */
	int32 State = -1;
	/** Play time it was decided at (s), or -1. */
	float At = -1.f;
};

/**
 * Per-world coach-mode runtime. Only exists in game worlds (PIE / -game). Idle and free when no play
 * is loaded: nothing in the bots' tick changes until LoadPlay + Start.
 *
 * Advancing: the play is advanced ONCE PER FRAME, lazily on the first GetActiveRule() call of that
 * frame (keyed on GFrameCounter), so it is guaranteed to be up to date before any controller reads
 * it whatever the tick order; Tick() advances it as a fallback in frames where no bot asked.
 * Advancing = clock, events collected since the last advance, phase transitions (first true `next`
 * wins), then expectations.
 */
UCLASS()
class POOLSNORKELER_API UUwhPlaybookSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	// ---- lifecycle ----------------------------------------------------------
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickable() const override;

	/** The subsystem for a world, or null (no world / not a game world). */
	static UUwhPlaybookSubsystem* Get(const UWorld* World);

	// ---- loading ------------------------------------------------------------
	/** Parse + validate + install for Team (replacing any play there). Does not start it. */
	bool LoadPlay(EUwhTeam Team, const FString& Json, FString& OutError);
	/** Path relative to <Project>/Content/Playbook (".json" optional) or absolute. */
	bool LoadPlayFromFile(EUwhTeam Team, const FString& Path, FString& OutError);
	void UnloadPlay(EUwhTeam Team);
	void UnloadAll();
	bool HasPlay(EUwhTeam Team) const;
	const FUwhPlay* GetPlay(EUwhTeam Team) const;

	// ---- running ------------------------------------------------------------
	/** Start every loaded play: phase 0, clocks 0, expectations pending, events cleared. */
	void Start();
	void Pause();
	void Resume();
	bool IsPaused() const { return bPaused; }
	/** Fire a "manual" transition on the next advance (Coach.Next). */
	void Step();
	/** Re-stage the setup (BuildRunSpec -> USimScenarioLibrary::SetupScenarioFromObject with "plays"
	    stripped, then apply team modes / breath mode) and Start(). False with an error if there is no
	    play or the staging failed. */
	bool Restart(FString& OutError);
	bool IsStarted() const { return bStarted; }
	/** End every started play now (the run is over): pending "never" expectations pass, pending
	    "by" ones fail, exactly as when a play runs out of time. Idempotent. The harness calls it
	    before writing a run file so no verdict is left null. */
	void EndAllPlays();
	/** Loaded, started and not yet ended for that team. */
	bool IsActive(EUwhTeam Team) const;
	FString GetPhaseId(EUwhTeam Team) const;
	FString GetCaption(EUwhTeam Team) const;
	float GetPlayTime(EUwhTeam Team) const;
	TArray<FUwhExpectResult> GetExpectResults(EUwhTeam Team) const;
	/** JSON for the HUD / Python: {"loaded": {...per team...}, "started", "paused", "white": {"phase",
	    "caption", "t", "ended", "expect": [...]}, "black": {...}}. */
	FString GetStatusJson() const;

	// ---- M2: presentation ---------------------------------------------------
	/** The first phase's intent per position for the loaded play of Team, resolved against the world
	    as it is now (call after Restart's staging, before Start): one line per swimmer whose first
	    matching rule has a point, plus label-only entries for the rest. False if no play is loaded. */
	bool GetGhostPreview(EUwhTeam Team, TArray<FUwhGhostLine>& Out) const;
	/** Demo mode (docs/coach_mode.md "Demo profile"): a fixed 1/60 s engine step while a play runs in
	    PIE, SteeringNoiseDegrees 0 on every AI controller, the play's seed applied; Off restores the
	    match tuning and the variable step. Coach.Demo 0|1; Coach.Run turns it on. */
	void SetDemoMode(bool bOn);
	bool IsDemoMode() const { return bDemoMode; }
	/** Play speed = global time dilation while a play is loaded (Coach.Speed 0.25); 1 restores. */
	void SetPlaySpeed(float Speed);
	float GetPlaySpeed() const { return PlaySpeed; }

	// ---- what the bots ask -------------------------------------------------
	/** The play's action for this bot this tick, resolved to world space, or null when there is no
	    active play for its team, the bot has no position in it, or nothing matched. A returned action
	    with Verb Default means "fall through to the normal tree". Advances the play first if this is
	    the first call of the frame. Pointer valid until the next advance. Also answers for the HUMAN
	    pawn (its position's rules resolved exactly like a bot's) so the HUD can draw it as a cue; the
	    human's controller never executes it. */
	const FUwhResolvedAction* GetActiveRule(const ASnorkelerCharacter* Bot);
	/** Team behaviour mode for a side without (or beside) a script: Static holds position, Passive
	    positions but never steals. Set from the play's setup.opponents on Start / Restart; Default
	    when no play is loaded. */
	EUwhOpponentMode GetTeamMode(EUwhTeam Team) const;
	void SetTeamMode(EUwhTeam Team, EUwhOpponentMode Mode);
	/** Breath rule in force (from the play's setup; Real when nothing is loaded). The breath
	    component multiplies its capacity by 2 / recovery by 0.5 under Generous and never drains under Off. */
	EUwhBreathMode GetBreathMode() const { return BreathMode; }
	/** Formation override for a team, or null. The AI controller's position lookup asks this first. */
	const FUwhFormationOverride* GetFormationOverride(EUwhTeam Team) const;
	/** A position's effective slot row: the built-in FSnorkelerAiPositionDef fields with the override
	    applied. False if the position is not in the (overridden) formation. Kept here so the controller
	    has one call. */
	bool GetPositionSlots(EUwhTeam Team, EUwhFormation Formation, EUwhPosition Position,
		FUwhSlotXY& OutLoose, FUwhSlotXY& OutTeamCarries, FUwhSlotXY& OutOpponentCarries,
		bool& bOutCycles, bool& bOutDeepSwingStarter, bool& bOutSwingReceiver, EUwhPositionClass& OutClass) const;

	/** True while a pass this swimmer released to a named receiver is still on its way (the receive
	    window): the puck's pick-up refuses them, so their own tree cannot scoop the pass back. */
	bool IsPendingPasser(const ASnorkelerCharacter* Who) const;

	/** True while a pass of Who's team to a named receiver is on its way and Who is not that receiver
	    (the passer included): the pick-up refuses them, so a teammate on the normal tree running
	    through the lane cannot take a pass the coach gave to somebody else (the wall swing's RF took
	    LW's swing). The other side is refused only in the one case the pass has already been won:
	    the puck has come to REST and the named receiver is standing inside PassArrivalRadius of it.
	    A pass still travelling is anybody's. */
	bool IsPassReservedAgainst(const ASnorkelerCharacter* Who) const;

	// ---- events (bound to APuckActor / ASnorkelerGameMode delegates) -------
	void NotifyPuckReleased(ASnorkelerCharacter* By, EUwhPuckRelease Kind);
	void NotifyPuckPickedUp(ASnorkelerCharacter* By);
	void NotifyPuckTransferred(ASnorkelerCharacter* From, ASnorkelerCharacter* To);
	void NotifyGoal(EUwhTeam ScoringTeam);

	// ---- validation / vocabulary (static, for the console and Python) -------
	/** "" when the play is valid, else the errors joined with "; ". */
	static FString ValidateJson(const FString& Json);

	/** Seconds after a release within which a pick-up by a teammate counts as a received pass. */
	UPROPERTY(EditAnywhere, Category = "UWH|Playbook") float PassWindowSeconds = 5.f;
	/** How close the named receiver has to be to a pass that has COME TO REST for the pass to be his
	    (cm; 0 = off). A pass in flight is anybody's - a defender who reads it and gets there first has
	    earned it - but once the puck has stopped with the man it was aimed at standing over it, the
	    pick-up was a coin toss decided by a few centimetres, and a converging defender won it about
	    four times in ten (`_findings/swing-when-stacked.md`, `_findings/strike-33-flick-right.md`).
	    Coach mode only, and only for a pass named by a `pass_to`. */
	UPROPERTY(EditAnywhere, Category = "UWH|Playbook") float PassArrivalRadius = 120.f;
	/** Demo mode may take the engine onto a fixed 1/60 s step (Coach.Run in PIE). The menu's coach session
	    turns this off: on a phone the frame rate is the display's, and a fixed step at 120 Hz is double speed. */
	UPROPERTY(EditAnywhere, Category = "UWH|Playbook") bool bDemoUsesFixedStep = true;
	/** Log every phase transition, rule change and expectation decision under LogSnorkeler. */
	UPROPERTY(EditAnywhere, Category = "UWH|Playbook") bool bVerboseLog = true;

protected:
	/** Per-team runtime state. Plain C++; the play itself is owned here. */
	struct FTeamState
	{
		bool bLoaded = false;
		FUwhPlay Play;
		FUwhPlayFrame Frame;
		int32 PhaseIndex = INDEX_NONE;
		float PlayTime = 0.f;
		float PhaseTime = 0.f;
		bool bEnded = false;
		bool bPauseRequested = false;
		TArray<FUwhExpectResult> Expect;
		/** After-gates armed, per expectation index. */
		TArray<bool> ExpectArmed;
		/** This frame's resolved action per bot (rebuilt on advance). */
		TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FUwhResolvedAction> Actions;
		/** Last logged rule id per bot, so changes log once. */
		TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FString> LastRuleId;
		EUwhOpponentMode Mode = EUwhOpponentMode::Default;
		/** The receiver a pass_to rule just released the puck toward: it gets an implicit chase_puck
		    while the puck is loose, until PendingReceiverUntil (play time), whatever its own rules say. */
		TWeakObjectPtr<ASnorkelerCharacter> PendingReceiver;
		float PendingReceiverUntil = -1.f;
		/** Who released that pass: while it is pending they hold (implicit wait) and may not take the
		    puck back (APuckActor::IsCarriableBy asks IsPendingPasser), so the receiver gets it. */
		TWeakObjectPtr<ASnorkelerCharacter> PendingPasser;
	};

	/** Events raised since the last advance, consumed into the tick context on advance. */
	struct FPendingEvents
	{
		TArray<TPair<TWeakObjectPtr<ASnorkelerCharacter>, EUwhPuckRelease>> Released;   // by, how
		TArray<TWeakObjectPtr<ASnorkelerCharacter>> PickedUp;
		TArray<TPair<TWeakObjectPtr<ASnorkelerCharacter>, TWeakObjectPtr<ASnorkelerCharacter>>> Transferred;
		TArray<EUwhTeam> Goals;
		void Reset() { Released.Reset(); PickedUp.Reset(); Transferred.Reset(); Goals.Reset(); }
	};

	FTeamState& TeamState(EUwhTeam Team) { return Team == EUwhTeam::White ? White : Black; }
	const FTeamState& TeamState(EUwhTeam Team) const { return Team == EUwhTeam::White ? White : Black; }

	/** Advance once per frame (see the class comment). */
	void AdvanceIfNeeded();
	void Advance(float DeltaSeconds);
	/** Bind to the puck's and the game mode's delegates (idempotent; called from Tick until it succeeds). */
	void BindWorldDelegates();
	/** Re-deal positions on every AI controller of a team (after a formation override changes). */
	void RefreshTeamPositions(EUwhTeam Team);

	FTeamState White;
	FTeamState Black;
	FPendingEvents Pending;
	bool bStarted = false;
	bool bPaused = false;
	bool bStepRequested = false;
	EUwhBreathMode BreathMode = EUwhBreathMode::Real;
	bool bDemoMode = false;
	float PlaySpeed = 1.f;
	uint64 LastAdvanceFrame = 0;
	bool bDelegatesBound = false;
	/** Last release, for the pass-received inference. */
	TWeakObjectPtr<ASnorkelerCharacter> LastReleaser;
	float LastReleaseTime = -1000.f;
	bool bLastReleaseWasFlick = false;
};

/**
 * Reflected wrappers for editor Python / Blueprint (claude_playbook.py). All take a world context.
 */
UCLASS()
class POOLSNORKELER_API UUwhPlaybookLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** "" on success, else the error. Team is "White" / "Black". */
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static FString LoadPlay(UObject* WorldContextObject, const FString& Team, const FString& Json);
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static FString LoadPlayFile(UObject* WorldContextObject, const FString& Team, const FString& Path);
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static void UnloadPlays(UObject* WorldContextObject);
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static void StartPlays(UObject* WorldContextObject);
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static void PausePlays(UObject* WorldContextObject, bool bPause);
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static void StepPlays(UObject* WorldContextObject);
	/** Re-stage from the play's setup and start. "" on success. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static FString RestartPlays(UObject* WorldContextObject);
	UFUNCTION(BlueprintPure, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static FString GetPlaybookStatusJson(UObject* WorldContextObject);
	/** "" when valid, else the errors. No world needed. */
	UFUNCTION(BlueprintPure, Category = "UWH|Playbook")
	static FString ValidatePlay(const FString& Json);
	UFUNCTION(BlueprintPure, Category = "UWH|Playbook")
	static FString DumpVocabulary();
	/** The run spec (docs/sim_harness.md) a play's setup stages, as JSON. Team "White" / "Black", Court "standard" / "club". */
	UFUNCTION(BlueprintPure, Category = "UWH|Playbook")
	static FString PlayToRunSpec(const FString& Json, const FString& Team, const FString& RunName, const FString& Court = TEXT("standard"));

	// ---- M2: presentation (docs/coach_mode.md "Part 2") ---------------------
	/** Mode is "overhead" / "follow" / "eye" / "free" / "off"; Position ("RW", may be empty) is the
	    eye mode's target. "" on success, else what went wrong. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static FString SetCoachCamera(UObject* WorldContextObject, const FString& Mode, const FString& Position);
	/** Global time dilation while a play is loaded, clamped to 0.05 .. 2. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static void SetPlaySpeed(UObject* WorldContextObject, float Speed);
	UFUNCTION(BlueprintCallable, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static void SetDemoMode(UObject* WorldContextObject, bool bOn);
	/** The ghost preview as JSON: {"team", "lines": [{"position", "verb", "label", "from": [x,y,z],
	    "to": [x,y,z] | null}]}. Empty "lines" when no play is loaded. */
	UFUNCTION(BlueprintPure, Category = "UWH|Playbook", meta = (WorldContext = "WorldContextObject"))
	static FString GetGhostPreviewJson(UObject* WorldContextObject, const FString& Team);
};
