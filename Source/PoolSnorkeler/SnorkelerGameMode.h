// PoolSnorkeler - single-player underwater-hockey match rules (score, goal reset).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "UwhTypes.h"
#include "SnorkelerGameMode.generated.h"

class ASnorkelerCharacter;
class ASnorkelerAIController;

UCLASS()
class POOLSNORKELER_API ASnorkelerGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ASnorkelerGameMode();

	virtual void BeginPlay() override;

	// ---- score --------------------------------------------------------------
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Score") int32 ScoreWhite = 0;
	UPROPERTY(BlueprintReadOnly, Category = "UWH|Score") int32 ScoreBlack = 0;

	/** The side the human plays for. White defends the WEST goal (X ~ 1250) and attacks the EAST one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") EUwhTeam PlayerTeam = EUwhTeam::White;

	/** Seconds between the goal and the restart. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") float GoalResetDelay = 1.5f;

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
	/** The arena if enabled, else the pool basin (floor to surface). */
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") FBox GetArena() const;
	UFUNCTION(BlueprintPure, Category = "UWH|Arena") bool UsesArena() const { return bUseArena; }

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
	/** Called by AUwhGoalActor. Increments, logs, flashes the HUD and queues the restart. */
	UFUNCTION(BlueprintCallable, Category = "UWH") void ScoreGoal(EUwhTeam ScoringTeam);

	/** Puck to the centre spot, and both swimmers against their own end wall at the surface facing
	    the centre (the AI's state machine is reset with it). */
	UFUNCTION(BlueprintCallable, Category = "UWH") void ResetAfterGoal();

	/** Console: `ResetMatch` - zero the score and restart the positions. */
	UFUNCTION(Exec) void ResetMatch();

	UFUNCTION(BlueprintPure, Category = "UWH") FVector GetTeamStartLocation(EUwhTeam Team) const;
	UFUNCTION(BlueprintPure, Category = "UWH") float GetTeamStartYaw(EUwhTeam Team) const;

protected:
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

	FTimerHandle GoalResetTimer;
};
