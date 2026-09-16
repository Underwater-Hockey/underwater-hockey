// PoolSnorkeler - single-player underwater-hockey match rules (score, match phases, dead-ball
// restarts, the water referees). Design contract: docs/referees.md.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "UwhTypes.h"
#include "SnorkelerGameMode.generated.h"

class ASnorkelerCharacter;
class ASnorkelerAIController;
class ASnorkelerRefereeController;
class AUwhDeckRefereeStation;

UCLASS()
class POOLSNORKELER_API ASnorkelerGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ASnorkelerGameMode();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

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
	UFUNCTION(BlueprintPure, Category = "UWH|Match") bool IsPlayLive() const { return MatchPhase == EUwhMatchPhase::Playing; }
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

	// ---- underwater signals (docs/signals.md) ----------------------------------------
	/** Spawn the chief (deck) referee's station at BeginPlay: table, chair, the seated referee and,
	    per the user's settings, the underwater buzzer or the half-submerged pipe. Presentation only,
	    and never spawned under -nullrhi, so the headless sim batches are unchanged. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal") bool bSpawnSignalStation = true;
	/** The chief referee's reaction time between a goal and the stop signal (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH|Signal") float StopSignalDelay = 0.35f;
	/** The deck referee's station, or null (none spawned / -nullrhi). */
	UFUNCTION(BlueprintPure, Category = "UWH|Signal") AUwhDeckRefereeStation* GetSignalStation() const { return SignalStation.Get(); }
	/** The mode chosen in the settings (USnorkelerSettings::SignalMode). */
	UFUNCTION(BlueprintPure, Category = "UWH|Signal") EUwhSignalMode GetSignalMode() const;
	/** Console: `SetSignalMode buzzer` / `SetSignalMode pipe` - same as the settings menu, and saved. */
	UFUNCTION(Exec) void SetSignalMode(const FString& ModeName);
	/** Console: `TestSignal start` / `TestSignal stop` - sound it now in the current mode. */
	UFUNCTION(Exec) void TestSignal(const FString& KindName);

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

	// ---- underwater signals ---------------------------------------------------
	/** Find the station already in the level, or build one on the south deck at the middle of the
	    pitch (off the pool actor's own transform). No-op without a renderer. */
	void SpawnSignalStation();
	/** Ask the station for a signal; silently does nothing when there is no station. */
	void SoundSignal(EUwhSignalKind Kind, float DelaySeconds, bool bPreview = false);
	TWeakObjectPtr<AUwhDeckRefereeStation> SignalStation;

	/** Set by PlacePuckAtCentre / ResetMatch, cleared by ScoreGoal. */
	bool bPuckPlaced = true;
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
	float DefaultWallY() const { return PoolWidthY * 0.5f + 125.f; }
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
};
