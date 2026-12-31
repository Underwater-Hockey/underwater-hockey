// Underwater Hockey - single-player underwater-hockey match rules (score, match phases, dead-ball
// restarts, the water referees). Design contract: docs/referees.md.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "UwhCourtGeometry.h"
#include "UwhTypes.h"
#include "SnorkelerGameMode.generated.h"

class ASnorkelerCharacter;
class ASnorkelerAIController;
class ASnorkelerRefereeController;
class AUwhDeckRefereeStation;
class ASnorkelerCameraRigPawn;

/** What the player picked on the game setup menu. */
UENUM(BlueprintType)
enum class EUwhGameSetup : uint8
{
	/** The player, the puck and the goals: no bots, no referees, play never stops. */
	FreeSwim     UMETA(DisplayName = "Free swim"),
	OneVOne      UMETA(DisplayName = "1 v 1"),
	ThreeVThree  UMETA(DisplayName = "3 v 3"),
	SixVSix      UMETA(DisplayName = "6 v 6"),
	/** The player operates the belt camera and films a bots-only match (docs/camera_rig.md). Appended
	    after SixVSix so the menu's setup actions 0..3 keep their values; this is action 4. */
	CameraRig    UMETA(DisplayName = "Camera rig"),
	/** Coach mode from the menu (docs/coach_mode.md "In the app"): an empty pool the player controller then
	    stages a playbook play into and watches through the coach camera. Appended: action 5. */
	Coach        UMETA(DisplayName = "Coach"),
};

/** A goal has just been counted for `Scoring`, before the restart timer is armed. Plain (non-dynamic)
    multicast: the only listener is C++, the coach-mode playbook runtime (UUwhPlaybookSubsystem),
    which turns it into the play's event.goal / event.goal_against. */
DECLARE_MULTICAST_DELEGATE_OneParam(FOnUwhGoal, EUwhTeam /*Scoring*/);

UCLASS()
class POOLSNORKELER_API ASnorkelerGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ASnorkelerGameMode();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** Broadcast at the top of ScoreGoal (a goal that actually counted). */
	FOnUwhGoal OnGoal;

	// ---- score --------------------------------------------------------------
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Score") int32 ScoreWhite = 0;
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Score") int32 ScoreBlack = 0;

	/** The side the human plays for. White defends the WEST goal (X ~ 1250) and attacks the EAST one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") EUwhTeam PlayerTeam = EUwhTeam::White;

	// ---- match phase (docs/referees.md "Match phases") ------------------------
	/** Playing -> (goal) GoalSignal -> PuckReturn -> Ready -> (buzzer) Playing. Advanced by Tick. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Match") EUwhMatchPhase MatchPhase = EUwhMatchPhase::Playing;
	UFUNCTION(BlueprintPure, Category = "UWH|Match") EUwhMatchPhase GetMatchPhase() const { return MatchPhase; }
	/** True only in Playing: the puck may be played, steals happen, the human has control. */
	UFUNCTION(BlueprintPure, Category = "UWH|Match") bool IsPlayLive() const { return !bReplayPlayback && MatchPhase == EUwhMatchPhase::Playing; }
	/** Replay playback mode (docs/replays.md): AI, physics, referees and scoring are off. */
	void SetReplayPlayback(bool bOn);
	bool IsReplayPlayback() const { return bReplayPlayback; }
	/** True once the goal referee has dropped the puck on the centre spot (or ResetMatch put it there). */
	UFUNCTION(BlueprintPure, Category = "UWH|Match") bool IsPuckPlaced() const { return bPuckPlaced; }
	/** World time of the last buzzer; the HUD flashes PLAY! from here. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Match") float LastBuzzerTime = -1000.f;
	/** The side DEFENDING the goal the last puck went into (White = the West trough). */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Match") EUwhTeam LastGoalDefendingTeam = EUwhTeam::White;
	/** Goal-line X of the goal DefendingTeam defends (1250 West / 3750 East on the shipped court). */
	UFUNCTION(BlueprintPure, Category = "UWH|Match") float GetGoalX(EUwhTeam DefendingTeam) const;
	/** The referee that signalled the last goal and is bringing the puck back; null outside a restart. */
	UFUNCTION(BlueprintPure, Category = "UWH|Match") ASnorkelerCharacter* GetGoalReferee() const { return GoalReferee.Get(); }

	// ---- restart tunables (docs/referees.md) -----------------------------------
	/** STOP wave, then both arms up, given by the goal referee at the surface (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float StopSignalSeconds = 1.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float GoalSignalSeconds = 2.0f;
	/** READY signal (one arm up) after a goal, then the buzzer (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float ReadySignalSeconds = 1.5f;
	/** READY signal at a match start (BeginPlay / ResetMatch), then the buzzer (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float KickoffReadySeconds = 2.0f;
	/** Rule 15.1.6: the restart happens this long after the goal at the latest; stragglers are teleported (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float RestartTimeout = 30.f;
	/** The carried puck is dropped on the centre spot once inside this of it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float PuckPlaceRadius = 40.f;
	/** A referee counts as in position within this of its restart spot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float RefereeReadyRadius = 100.f;
	/** A player counts as back on its wall within this of its restart spot (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float PlayerReadyRadius = 150.f;
	/** Water referees fielded at BeginPlay / ResetMatch (0 = none; the puck is then re-spotted by the mode). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") int32 RefereeCount = 3;

	// ---- restart geometry (cm; see CLAUDE.md "Conventions") ------------------
	/** Pool interior: X 0..PoolLengthX, Y 0..PoolWidthY. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float PoolLengthX = 5000.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float PoolWidthY = 2500.f;
	/** How far off their own end wall the player restarts. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float WallInset = 140.f;
	/** Fallback capsule-centre height if the water bounds are unknown (water -10 - float depth 55). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") float FallbackSurfaceZ = -65.f;
	/** Where the puck is re-spotted (Z comes from the puck's own rest height). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Restart") FVector2D PuckResetXY = FVector2D(2500.f, 1250.f);

	// ---- arena ------------------------------------------------------------
	/** The bounded pitch: CMAS pitches are bounded on the sides by the pool walls OR a barrier, and
	    ours sits in a 25 m wide pool, so Scripts/build_level.py puts a 40 cm kerb barrier round the
	    court (inner faces X 1214 / 3786 behind the goal troughs, Y 500 / 2000). Everything that used
	    to read the pool basin as "the walls" (puck clamp, AI walls / corners / steering bounds,
	    restart spots) reads this box instead while bUseArena is set. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Arena") bool bUseArena = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Arena") FBox ArenaBounds = FBox(FVector(1214.f, 500.f, -300.f), FVector(3786.f, 2000.f, -10.f));
	/** Restart spots sit this far inside the arena end walls (the human's camera boom needs room). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Arena") float ArenaWallInset = 150.f;
	/** Goal lines of the CMAS court (the troughs sit just outside them, inside the arena kerb). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Arena") float WestGoalX = 1250.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Arena") float EastGoalX = 3750.f;
	/** The arena if enabled, else the pool basin (floor to surface). */
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") FBox GetArena() const;
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") bool UsesArena() const { return bUseArena; }
	/** Centre spot of the pitch (PuckResetXY), on the floor. */
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") FVector GetCentreSpot() const;
	/** Active pool basin water bounds (floor to water surface). */
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") FBox GetPoolBounds() const;
	/** Playing area (goal line to goal line, sideline to sideline, floor to water surface). */
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") FBox GetCourtBox() const;
	/** Penalty spot (apex of the 3 m goal arc) for DefendingTeam's end. */
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") FVector GetPenaltySpot(EUwhTeam DefendingTeam) const;

	// ---- court size (UwhCourtGeometry.h; standard 25x15 m / club 21x12 m) ----
	const UwhCourt::CourtGeometry& GetCourtGeometry() const { return CourtGeom; }
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") EUwhCourtSize GetCourtSize() const { return ActiveCourtSize; }
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") EUwhCourtSize GetPendingCourtSize() const { return PendingCourtSize; }
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") bool HasPendingCourtSizeChange() const { return PendingCourtSize != ActiveCourtSize; }
	/** Choose a court size. Saves to GameUserSettings.ini if bSaveChoice. Never moves the walls
	    under a running game unless bForceImmediate is true; returns true if applied immediately,
	    false if deferred until the next game. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Arena") bool SetCourtSize(EUwhCourtSize NewSize, bool bSaveChoice = true, bool bForceImmediate = false);
	/** Apply Size to the world immediately (without saving to GameUserSettings.ini). Used by
	    StartSetup/ResetMatch, SimHarness, and ReplaySubsystem. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Arena") void ApplyCourtSize(EUwhCourtSize Size);
	/** If a mid-game change is pending, apply it now (called at StartSetup / ResetMatch / ReturnToSetupMenu). */
	void ApplyPendingCourtSizeIfNeeded();
	/** Testable collector for shipped standard-court actors: bUseNameLabels=false runs the packaged-build
	    material+box fallback (also forced at runtime by snorkeler.CourtIgnoreActorNames 1). */
	int32 CollectShippedCourtActors(bool bUseNameLabels, TArray<AActor*>& OutActors) const;
	/** Verify that the packaged-build fallback finds the exact same actor set as the editor label path. */
	bool VerifyPackagedCourtFallback(int32& OutByNameCount, int32& OutByFallbackCount, int32& OutDiffCount) const;
	/** Reset captured shipped-court cache (for smoke testing both discovery paths). */
	void ResetShippedCourtCaptureCache() { bShippedCourtCaptured = false; }

	/** Console: `Court standard` / `Court club` (saves choice; defers if a match is running). */
	UFUNCTION(Exec) void Court(const FString& SizeName);
	static EUwhCourtSize LoadSavedCourtSize();
	static void SaveCourtSizeChoice(EUwhCourtSize Size);

	// ---- pool size (UwhCourtGeometry.h; 50 m Olympic / 25 m club pool) ----
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") EUwhPoolSize GetPoolSize() const { return ActivePoolSize; }
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") EUwhPoolSize GetPendingPoolSize() const { return PendingPoolSize; }
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") bool HasPendingPoolSizeChange() const { return PendingPoolSize != ActivePoolSize; }
	/** Choose a pool size (50 m / 25 m). 25 m requires the club court. Defers until next game when a match is running. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Arena") bool SetPoolSize(EUwhPoolSize NewSize, bool bSaveChoice = true, bool bForceImmediate = false);
	/** Apply PoolSize and CourtSize immediately (without saving to GameUserSettings.ini). */
	UFUNCTION(BlueprintCallable, Category = "UWH|Arena") void ApplyPoolAndCourtSize(EUwhPoolSize PoolSize, EUwhCourtSize CourtSize);
	/** Console: `Pool 50m` / `Pool 25m` (saves choice; defers if a match is running). */
	UFUNCTION(Exec) void Pool(const FString& SizeName);
	static EUwhPoolSize LoadSavedPoolSize();
	static void SavePoolSizeChoice(EUwhPoolSize Size);

	// ---- AI opponent --------------------------------------------------------
	/** The AI-controlled opponent (the other team). Null until it has spawned. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|AI") TWeakObjectPtr<ASnorkelerCharacter> Opponent;
	/** Spawn one AI opponent at BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") bool bSpawnOpponent = true;
	/** Pawn class for the opponent; defaults to ASnorkelerCharacter. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") TSubclassOf<ASnorkelerCharacter> OpponentClass;

	/** The AI opponent's pawn, for the HUD and for debugging. Null if there isn't one. */
	UFUNCTION(BlueprintPure, Category = "UWH|AI", meta = (WorldContext = "WorldContextObject"))
	static ASnorkelerCharacter* GetOpponent(const UObject* WorldContextObject);
	/** Same thing off an instance you already have. */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") ASnorkelerCharacter* GetOpponentPawn() const { return Opponent.Get(); }

	// ---- bots (any number, either team) ------------------------------------
	/** Every bot alive, in spawn order. `Opponent` stays pointed at the first Black bot for older callers. */
	UPROPERTY() TArray<TWeakObjectPtr<ASnorkelerCharacter>> Bots;
	/** How many bots to spawn at BeginPlay on each side (the human is White). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") int32 OpponentBotCount = 1;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") int32 TeammateBotCount = 0;
	/** Give every bot (and the human) a distinct random FSnorkelerSkills profile; SkillSeed 0 = time-seeded. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") bool bRandomizeSkills = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") int32 SkillSeed = 0;
	/** Spawn one bot on `Team` against that team's end wall at Y = WallY (clamped inside the pool), facing the
	    centre, with the given skills, and possess it with an ASnorkelerAIController. Returns the pawn. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") ASnorkelerCharacter* SpawnBot(EUwhTeam Team, float WallY, const FSnorkelerSkills& BotSkills);
	/** Destroy one bot (and its controller). */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") bool RemoveBot(ASnorkelerCharacter* Bot);
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") void RemoveAllBots();
	/** Every swimmer on `Team`, human included, alive right now. */
	UFUNCTION(BlueprintPure, Category = "UWH|AI") TArray<ASnorkelerCharacter*> GetTeamPlayers(EUwhTeam Team) const;
	/** Console: `AddBot Black 700` / `AddBot White` (random skills, default Y = restart spot), `RemoveBots`. */
	UFUNCTION(Exec) void AddBot(const FString& TeamName, float WallY = -1.f);
	UFUNCTION(Exec) void RemoveBots();

	// ---- water referees (docs/referees.md "Referee bots") ---------------------
	/** Every referee alive, in role order (0 West, 1 East, 2 Side). Not in `Bots`: RemoveAllBots and
	    the restarts leave them alone, and GetTeamPlayers never lists them. */
	UPROPERTY() TArray<TWeakObjectPtr<ASnorkelerCharacter>> Referees;
	/** Spawn referee `Index` (role Index % 3) floating at its restart spot, bAiPawn + bReferee set
	    before FinishSpawning, fixed skills ("Ref-N", swim 165, sprint x1.6, lungs 30 s, recovery 3 s,
	    reach 150), possessed by an ASnorkelerRefereeController. Returns the pawn. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") ASnorkelerCharacter* SpawnReferee(int32 Index);
	/** Spawn RefereeCount referees if none are alive. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") void SpawnReferees();
	/** The live referees, in role order. */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") TArray<ASnorkelerCharacter*> GetReferees() const;
	/** Destroy every referee (and its controller). */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") void RemoveAllReferees();
	/** Teleport every referee to its restart spot at the surface, facing the centre, state cleared. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Referee") void ResetRefereesToSpots();
	/** Restart spot of role `Index` (rule 15.1.4): West (goal line + 5 m, south sideline + 2 m),
	    East mirrored, Side at the centre of the north sideline 60 cm off the kerb. Z is the surface
	    fallback; the caller replaces it with GetSurfaceCapsuleZ once a pawn exists. */
	UFUNCTION(BlueprintPure, Category = "UWH|Referee") FVector GetRefereeSpot(int32 Index) const;
	/** Console: `AddReferee` (next role), `RemoveReferees`. */
	UFUNCTION(Exec) void AddReferee();
	UFUNCTION(Exec) void RemoveReferees();
	/** Referee names, per the contract: "Ref-1".."Ref-3". */
	static FString RefereeName(int32 Index) { return FString::Printf(TEXT("Ref-%d"), Index + 1); }

	// ---- formations ---------------------------------------------------------
	/** The shape each side plays. Bots take the formation's positions in order by their index inside
	    the team; a human on a side occupies the first position. See docs/ai_tactics.md. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") EUwhFormation WhiteFormation = EUwhFormation::F_3_3;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI") EUwhFormation BlackFormation = EUwhFormation::F_3_3;
	UFUNCTION(BlueprintPure, Category = "UWH|AI") EUwhFormation GetFormation(EUwhTeam Team) const
	{
		return (Team == EUwhTeam::White) ? WhiteFormation : BlackFormation;
	}
	/** Console: `SetFormation Black 2-3-1`, `SetFormation White 3-3`, `SetFormation both 2-2-2`.
	    Accepts 3-3, 2-3-1, 3-2-1, 3-1-2, 2-2-2 (dashes optional). Every bot on that side re-deals
	    its position immediately. */
	UFUNCTION(Exec) void SetFormation(const FString& TeamName, const FString& FormationName);

	// ---- underwater signals (docs/signals.md) ----------------------------------------
	/** Spawn the chief (deck) referee's station at BeginPlay: the seated referee beside the officials'
	    table with, per the setting, the underwater buzzer's speaker and control box or the
	    half-submerged pipe he strikes. Presentation only, and never under -nullrhi, exactly like the
	    officials' table itself. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal") bool bSpawnSignalStation = true;
	/** The chief referee's reaction time between a goal and the stop signal (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal") float StopSignalDelay = 0.35f;
	/** Where on the south wall the station stands (pool-local X, cm). East of the officials' table and
	    clear of the deck box it reserves (ASnorkelerVenue::GetReservedDeckBox, X 2150..2850). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal") float SignalStationX = 2950.f;
	/** The deck referee's station, or null (none spawned / -nullrhi). */
	UFUNCTION(BlueprintPure, Category = "UWH|Signal") AUwhDeckRefereeStation* GetSignalStation() const { return SignalStation.Get(); }
	/** The mode chosen in GAME SETTINGS (USnorkelerSettings::GetSignalMode). */
	UFUNCTION(BlueprintPure, Category = "UWH|Signal") EUwhSignalMode GetSignalMode() const;
	/** Console: `SetSignalMode buzzer` / `SetSignalMode pipe` - the settings row, from the console. */
	UFUNCTION(Exec) void SetSignalMode(const FString& ModeName);
	/** Console: `TestSignal start` / `TestSignal stop` - sound it now in the current mode. */
	UFUNCTION(Exec) void TestSignal(const FString& KindName);
	/** Re-deal every bot's position on both sides now (RefreshAssignedPosition), e.g. after the human's
	    preferred position changed (USnorkelerPlayerProfile::SetPreferredPosition). Safe mid-match: it is
	    the same re-deal SetFormation does live. Returns how many bots were re-dealt. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") int32 RedealPositions();
	/** The human's preferred formation (USnorkelerPlayerProfile) onto PlayerTeam's formation - only in a
	    chosen 3 v 3 or 6 v 6 with the human in the match and something rendering (1 v 1 has no teammates,
	    free swim no team, the headless sim no human). bRedeal re-deals at once if it changed anything,
	    exactly as SetFormation does live. Called by every ResetMatch and by the profile's setter.
	    Returns true if the formation changed. */
	UFUNCTION(BlueprintCallable, Category = "UWH|AI") bool ApplyPreferredFormation(bool bRedeal);
	/** END GAME on the pause menu (console `ReturnToSetupMenu`): back to the level-start state - no bots,
	    no referees, 0-0, puck on the centre spot, the human held on its spot, awaiting a setup, unpaused.
	    Leaves the referees' table, the venue and the player profile alone. */
	UFUNCTION(Exec, BlueprintCallable, Category = "UWH|Setup") void ReturnToSetupMenu();
	/** Share (0..1) of bots spawned left-handed, picked deterministically from each bot's name so a
	    sim spec always gets the same hands. 0 by default: the AI's wall drives, presses and
	    containment were tuned and measured with the pusher on the right, and every sim baseline was
	    taken that way; the mirrored rig itself is exercised by the human's left-handed option. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|AI", meta = (ClampMin = "0.0", ClampMax = "1.0")) float BotLeftHandedFraction = 0.f;

	// ---- HUD feed -----------------------------------------------------------
	/** World time of the last goal; ASnorkelerHUD fades its banner out from here. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Score") float LastGoalTime = -1000.f;
	/** "WHITE" / "BLACK" - who scored it. */
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Score") FString LastGoalText;

	// ---- api ----------------------------------------------------------------
	/** Called by AUwhGoalActor. Counts only while Playing; then logs, flashes the HUD, goes to
	    GoalSignal and sends everybody back to the walls (BeginRestart). */
	UFUNCTION(BlueprintCallable, Category = "UWH") void ScoreGoal(EUwhTeam ScoringTeam);

	/** TELEPORT helper (a match start, not a goal): puck to the centre spot and every swimmer against
	    its own end wall at the surface facing the centre (the AI's state machine is reset with it).
	    No longer called after a goal - the referee carries the puck back and the players swim. */
	UFUNCTION(BlueprintCallable, Category = "UWH") void ResetAfterGoal();

	/** Console: `ResetMatch` - zero the score, everybody teleported to the kickoff positions, phase
	    Ready with the KickoffReadySeconds timer, then the buzzer. */
	UFUNCTION(Exec) void ResetMatch();

	// ---- game setup menu ------------------------------------------------------
	/** Open the setup menu when the level starts (the player picks Free swim / 1v1 / 3v3 / 6v6) instead
	    of dropping straight into the default line-up. Never in a render-less process or a -SimSpec run. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Setup") bool bShowSetupMenuAtStart = true;
	/** True from BeginPlay until a setup is chosen (or ResetMatch / OnBuzzer is called from outside):
	    nothing is spawned, the human floats on its spot and the match phases do not advance. */
	UFUNCTION(BlueprintPure, Category = "UWH|Setup") bool IsAwaitingSetup() const { return bAwaitingSetup; }
	UFUNCTION(BlueprintPure, Category = "UWH|Setup") bool HasChosenSetup() const { return bSetupChosen; }
	UFUNCTION(BlueprintPure, Category = "UWH|Setup") EUwhGameSetup GetSetup() const { return CurrentSetup; }
	UFUNCTION(BlueprintPure, Category = "UWH|Setup") bool IsFreeSwim() const { return bSetupChosen && CurrentSetup == EUwhGameSetup::FreeSwim; }
	/** Tear down the bots and referees, set the line-up for Setup (Free swim 0 / 0 / no referees, 1v1
	    one opponent, 3v3 two teammates and three opponents, 6v6 five and six; referees in every match)
	    and start it with ResetMatch. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Setup") void StartSetup(EUwhGameSetup Setup);
	/** Console: `PlayMode free` / `PlayMode 1v1` / `PlayMode 3v3` / `PlayMode 6v6` / `PlayMode camera` / `PlayMode coach` (an empty pool; plays come from the COACH menu). */
	UFUNCTION(Exec) void PlayMode(const FString& ModeName);

	// ---- camera rig (docs/camera_rig.md) ---------------------------------------------
	/** Bots per side in the CAMERA RIG setup (the human is not on either roster there). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Setup", meta = (ClampMin = "1", ClampMax = "6")) int32 CameraRigTeamSize = 3;
	/** The pawn the player operates in that setup; defaults to ASnorkelerCameraRigPawn. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Setup") TSubclassOf<ASnorkelerCameraRigPawn> CameraRigClass;
	/** Park the human swimmer as a hidden spectator (exactly as the sim harness does), spawn the rig
	    and possess it. Idempotent. Must run BEFORE the bots spawn: the AI deals formation slots off
	    the roster as each bot is possessed, and GetHumanPawn is null only once the rig is possessed. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Setup") void EnterCameraRig();
	/** Repossess the swimmer (in the match again, shown, ambience back) and destroy the rig. Idempotent. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Setup") void LeaveCameraRig();
	UFUNCTION(BlueprintPure, Category = "UWH|Setup") ASnorkelerCameraRigPawn* GetCameraRig() const;
	/** True while a rig exists and the player controller is possessing it. */
	UFUNCTION(BlueprintPure, Category = "UWH|Setup") bool IsCameraRigActive() const;

	// ---- substitutions (docs/substitutions.md) ------------------------------------
	/** Bench bots per side, waiting in the team's substitution box. StartSetup sets it: 3 in a 3 v 3,
	    4 in a 6 v 6 (CMAS: a match roster is up to 10, six in the water), 0 otherwise. 0 = no boxes. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Subs") int32 SubstitutesPerTeam = 0;
	/** CMAS Volume 1: the substitution area starts this far from the end line of the goal the team
	    defends (5 m)... */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Subs") float SubBoxStartFromGoalLine = 500.f;
	/** ...and runs this far along the sideline (5 m, i.e. 5 to 10 m from the end line). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Subs") float SubBoxLength = 500.f;
	/** How far the in-water box reaches out from the sideline kerb into the pool (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Subs") float SubBoxDepth = 300.f;
	/** Gap between the kerb's inner face and the box: the kerb itself (8 cm) plus a hair. CMAS allows no
	    neutral area between the playing area and a substitution area. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Subs") float SubBoxSidelineGap = 10.f;
	/** Both boxes on the north sideline, opposite the officials' table on the south deck (CMAS's preferred
	    placement). False puts them on the south sideline. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Subs") bool bSubBoxesOnNorthSide = true;
	/** A subbed-off human who is free to go rejoins once they are this far outside the box (cm), so
	    bobbing on the line cannot flip them straight back to the bench. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Subs") float SubRejoinMargin = 40.f;

	/** The team's substitution box: floor to water surface, in world space. */
	UFUNCTION(BlueprintPure, Category = "UWH|Subs") FBox GetSubBox(EUwhTeam Team) const;
	/** This match has benches (a 3 v 3 / 6 v 6 is being played). */
	UFUNCTION(BlueprintPure, Category = "UWH|Subs") bool HasSubstitutes() const;
	/** Where a bench bot waits: its slot along the back of its team's box, at the surface fallback Z. */
	FVector GetBenchSpot(const ASnorkelerCharacter* Who) const;
	/** The subbed-off human presses CALL SUB: the bot playing their position leaves the game and swims to
	    the box, and reaching it frees the human to swim back in. False if there is nothing to call. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Subs") bool RequestSubReturn(ASnorkelerCharacter* Human);
	/** The human's side of a substitution, for the HUD. */
	UFUNCTION(BlueprintPure, Category = "UWH|Subs") EUwhBenchState GetHumanBenchState() const;
	/** The bot playing the subbed-off human's position (null while the human is in the game). */
	UFUNCTION(BlueprintPure, Category = "UWH|Subs") ASnorkelerCharacter* GetHumanStandIn() const { return HumanStandIn.Get(); }

	/** Console: `RefDesk` - reopen this level as the Ref Desk, the tournament manager / officiating
	    mode for a real match (AUwhRefDeskGameMode, docs/tournament_manager.md). The REF touch button
	    does the same on a phone. */
	UFUNCTION(Exec) void RefDesk();

	/** The restart buzzer: phase Playing, HUD flash, every player AI gets its kickoff reaction, the
	    human gets control back, referees go back to covering. Safe to call from any phase (the sim
	    harness uses it to make play live at once). */
	UFUNCTION(BlueprintCallable, Category = "UWH|Match") void OnBuzzer();
	/** The referee drops the puck on the centre spot: APuckActor::ResetTo (both sides of the carry
	    cleared) and bPuckPlaced. Also the fallback at the restart timeout. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Match") void PlacePuckAtCentre();

	UFUNCTION(BlueprintPure, Category = "UWH") FVector GetTeamStartLocation(EUwhTeam Team) const;
	UFUNCTION(BlueprintPure, Category = "UWH") float GetTeamStartYaw(EUwhTeam Team) const;
	/** Restart spot for `Team` at wall Y `WallY` (clamped inside the pitch); the bots' own spots, and
	    where they swim back to during a dead ball. Z is the surface fallback. */
	UFUNCTION(BlueprintPure, Category = "UWH") FVector GetTeamStartLocationAt(EUwhTeam Team, float WallY) const;

protected:
	// ---- underwater signals ---------------------------------------------------
	/** Find the station already in the level, or build one on the south deck clear of the officials'
	    table's reserved box. No-op without a renderer. */
	void SpawnSignalStation();
	/** Ask the station to sound; silently does nothing when there is no station. */
	void SoundSignal(EUwhSignalKind Kind, float DelaySeconds, bool bPreview = false);
	TWeakObjectPtr<AUwhDeckRefereeStation> SignalStation;

	// ---- match phases ---------------------------------------------------------
	/** Log + set the phase (and its start time). No-op if already there. */
	void EnterPhase(EUwhMatchPhase NewPhase);
	/** Phase Ready for Seconds, referees signalling READY for as long. */
	void EnterReady(float Seconds);
	/** Advance the dead-ball phases; called from Tick. */
	void UpdateMatchPhase(float DeltaSeconds);
	/** After a goal: every player AI to ReturnToWall, the human to auto-pilot, the goal referee picked. */
	void BeginRestart();
	/** The referee nearest the goal the puck went into, or null with no referees. */
	ASnorkelerCharacter* FindGoalReferee() const;
	/** Every referee within RefereeReadyRadius of its spot (true with no referees). */
	bool AreRefereesAtSpots() const;
	/** Every bot within PlayerReadyRadius of its wall spot, and the human of its own (a spectator is
	    never counted). */
	bool ArePlayersAtWalls() const;
	/** Restart timeout: place the puck if it still is not, teleport whoever is not back yet. */
	void ForceRestartPositions();
	/** Kickoff: the human on auto-pilot at its own spot (so nothing moves before the buzzer). */
	void HoldHumanForKickoff();
	/** The human's pawn if it is in the match (a spectator does not count), else null. */
	ASnorkelerCharacter* GetHumanPawn() const;

	// ---- substitutions ----------------------------------------------------------
	/** Per tick: the human reaching the box at the surface subs off, the called stand-in reaching it frees
	    the human, a free human leaving it rejoins; the box markers follow HasSubstitutes. */
	void UpdateSubstitutions();
	/** Everyone back where a match starts: the human in the game with no sub boost, every stand-in or
	    called-off bot on the bench. State only; ResetOpponentToOwnWall does the teleports. */
	void ResetSubstitutions();
	/** The human has reached the box at the surface: the nearest bench bot takes their position. */
	void SubOffHuman(ASnorkelerCharacter* Human);
	/** The called stand-in has reached the box (or is gone): the human may leave the box. */
	void UnlockHuman(ASnorkelerCharacter* Human);
	/** A free human has left the box: back in the game. */
	void RejoinHuman(ASnorkelerCharacter* Human);
	/** One off-court bot teleported to its bench spot at the surface, facing the pitch. */
	void ResetBotToBench(ASnorkelerCharacter* Bot);
	/** Bench slot bookkeeping (slot index = position along the back of the box). */
	TArray<TWeakObjectPtr<ASnorkelerCharacter>>& BenchSlotsFor(EUwhTeam Team) { return (Team == EUwhTeam::White) ? WhiteBenchSlots : BlackBenchSlots; }
	const TArray<TWeakObjectPtr<ASnorkelerCharacter>>& BenchSlotsFor(EUwhTeam Team) const { return (Team == EUwhTeam::White) ? WhiteBenchSlots : BlackBenchSlots; }
	int32 AssignBenchSlot(ASnorkelerCharacter* Bot);
	void ReleaseBenchSlot(const ASnorkelerCharacter* Bot);
	FVector BenchSpotForSlot(EUwhTeam Team, int32 Slot) const;
	/** Spawn the two box markers (render-capable processes only); shown only while HasSubstitutes. */
	void SpawnSubBoxMarkers();
	void RefreshSubBoxMarkers(bool bShow);
	/** SpawnBot's body; bBench puts the bot on the bench (off every roster from before BeginPlay). */
	ASnorkelerCharacter* SpawnBotInternal(EUwhTeam Team, float WallY, const FSnorkelerSkills& BotSkills, bool bBench);

	TWeakObjectPtr<ASnorkelerCharacter> HumanStandIn;
	/** The subbed-off human is held in the box until their stand-in gets there. */
	bool bHumanSubLocked = false;
	TArray<TWeakObjectPtr<ASnorkelerCharacter>> WhiteBenchSlots;
	TArray<TWeakObjectPtr<ASnorkelerCharacter>> BlackBenchSlots;
	UPROPERTY(Transient) TArray<TObjectPtr<AActor>> SubBoxMarkers;
	bool bSubBoxMarkersShown = false;

	/** The rig while the CAMERA RIG setup runs, and the swimmer it parked (repossessed by LeaveCameraRig). */
	TWeakObjectPtr<ASnorkelerCameraRigPawn> CameraRig;
	TWeakObjectPtr<ASnorkelerCharacter> CameraRigParkedHuman;

	/** Set by PlacePuckAtCentre / ResetMatch, cleared by ScoreGoal. */
	bool bPuckPlaced = true;
	/** See IsAwaitingSetup / HasChosenSetup / GetSetup. */
	bool bAwaitingSetup = false;
	bool bSetupChosen = false;
	EUwhGameSetup CurrentSetup = EUwhGameSetup::OneVOne;
	/** How long the current Ready phase lasts (ReadySignalSeconds after a goal, KickoffReadySeconds at a start). */
	float ReadyDuration = 2.f;
	/** World time the current phase was entered (a double: GetTimeSeconds() is one in 5.8). */
	double PhaseStartTime = 0.0;
	/** The goal referee of the restart in progress. */
	TWeakObjectPtr<ASnorkelerCharacter> GoalReferee;

	// ---- referees -------------------------------------------------------------
	/** Drop destroyed referees out of `Referees`. */
	void PruneReferees();
	/** One referee back to its spot. Null / destroyed referees are ignored. */
	void ResetRefereeToSpot(ASnorkelerCharacter* Ref, int32 Index);
	/** The referee controller driving Ref, or null. */
	static ASnorkelerRefereeController* RefereeBrainOf(const ASnorkelerCharacter* Ref);

	void ResetPuckToCentre();
	void ResetPlayerToOwnWall();
	/** Every live bot back to its own end wall at its own RestartWallY, facing the centre, AI state
	    cleared. (Named for the single opponent it used to move; it now walks `Bots`.) */
	void ResetOpponentToOwnWall();
	/** One bot back to its own wall. Null / destroyed bots are ignored. */
	void ResetBotToOwnWall(ASnorkelerCharacter* Bot);

	/** Spawn the opening line-up (OpponentBotCount + TeammateBotCount) and deal the skill profiles.
	    Returns false if the level is not ready yet (no pool actor), in which case BeginPlay retries
	    on the next tick. */
	bool SpawnOpponent();
	/** Timer shim for that retry (FTimerManager needs a void() member). */
	void SpawnOpponentDeferred();

	/** Deal the human a random profile off this match's seed. False = no player pawn yet. */
	bool ApplyHumanSkills();
	/** Timer shim for the one retry of the above. */
	void ApplyHumanSkillsDeferred();

	/** Restart spot for `Team` with the wall Y given, clamped inside the pool; Z is the surface
	    fallback (the caller replaces it with GetSurfaceCapsuleZ once a pawn exists). */
	FVector TeamStartLocationAt(EUwhTeam Team, float WallY) const;
	/** The classic single restart Y: the centre of lane 5, PoolWidthY * 0.5 + 125 = 1375. */
	float DefaultWallY() const { return static_cast<float>(CourtGeom.default_restart_y); }
	/** Wall Y of bot `Index` of `Count` on `Team`: 1375 for a lone bot (so the shipped single-opponent
	    spot is bit-for-bit unchanged), otherwise PoolWidthY * (Index + 1) / (Count + 1), nudged clear
	    of the human's own spot when it is the human's wall. */
	float BotWallY(EUwhTeam Team, int32 Index, int32 Count) const;
	/** Cap shade for the IndexOnTeam-th bot on a side (0 = the plain team colour). */
	FLinearColor BotCapTint(EUwhTeam Team, int32 IndexOnTeam) const;
	/** How many live bots are already on `Team`. */
	int32 CountBotsOnTeam(EUwhTeam Team) const;
	/** Drop destroyed bots out of `Bots`. */
	void PruneBots();

	/** Capsule-centre Z of a floating swimmer, read off the movement component when possible. */
	float GetSurfaceCapsuleZ(const ASnorkelerCharacter* Who) const;

	/** Seed actually used this match: SkillSeed, or a clock seed when that is 0. */
	int32 ResolvedSkillSeed = 0;
	/** So the human is only dealt a profile once, however often SpawnOpponent is retried. */
	bool bHumanSkillsApplied = false;
	bool bReplayPlayback = false;

	// ---- runtime court swap (level UWH_* actors <-> runtime club court) -----
	UwhCourt::CourtGeometry CourtGeom = UwhCourt::MakeCourtGeometry(UwhCourt::ECourtSize::Standard);
	EUwhCourtSize ActiveCourtSize = EUwhCourtSize::Standard;
	EUwhCourtSize PendingCourtSize = EUwhCourtSize::Standard;
	EUwhPoolSize ActivePoolSize = EUwhPoolSize::Pool50m;
	EUwhPoolSize PendingPoolSize = EUwhPoolSize::Pool50m;
	void ApplyPoolWorldVisualsAndBounds();
	bool bShippedCourtCaptured = false;
	TArray<TWeakObjectPtr<AActor>> ShippedCourtActors;
	TArray<bool> ShippedCourtActorCollides;
	UPROPERTY(Transient) TArray<TObjectPtr<AActor>> RuntimeClubCourtActors;
	TArray<bool> RuntimeClubCourtActorCollides;
	void CaptureShippedCourtActors();
	void EnsureClubCourtBuilt();
	void SetCourtActorSetActive(bool bUseClub);
	void RefreshSubBoxMarkerGeometry();
};
