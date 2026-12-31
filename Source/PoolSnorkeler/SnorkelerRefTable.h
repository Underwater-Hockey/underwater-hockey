// Underwater Hockey - the referees' (officials') table on the south deck: a live scoreboard facing the
// pool and the two table officials who man it. Presentation only - no match logic reads any of it.
// Placement, scoreboard, officials and the draw-call budget: docs/ref_table.md.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AIController.h"
#include "SnorkelerRefTable.generated.h"

class UInstancedStaticMeshComponent;
class UTextRenderComponent;
class UMaterialInterface;
class UStaticMesh;
class ASnorkelerCharacter;
class ASnorkelerGameMode;
class APuckActor;

/**
 * The brain of a table official: stands still and watches the puck.
 *
 * ASnorkelerCharacter's head look turns the skull toward the controller's control rotation (clamped
 * to +/-70 yaw, +/-45 pitch), and the pawn has bUseControllerRotationYaw off, so aiming the control
 * rotation at the puck turns the official's head to follow the play while the body keeps facing the
 * pool. It never issues movement input and never calls FaceRotation.
 */
UCLASS()
class POOLSNORKELER_API ASnorkelerTableOfficialController : public AAIController
{
	GENERATED_BODY()

public:
	ASnorkelerTableOfficialController();

	/** Aims the control rotation at the puck (or straight out over the pool without one). */
	virtual void UpdateControlRotation(float DeltaTime, bool bUpdatePawn = true) override;

	/** How quickly the look follows the puck (1/s). The two officials get slightly different values
	    so they do not turn their heads in lockstep. */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") float LookInterpSpeed = 3.f;

protected:
	/** The puck being watched; searched for at most every 2 s while there is none. */
	TWeakObjectPtr<APuckActor> WatchedPuck;
	double NextPuckSearchTime = 0.0;
};

/**
 * The officials' table: a 320 x 80 cm table on the south deck at the centre line, a scoreboard
 * sitting on it facing the pool (+Y), and two table officials standing behind it.
 *
 * Spawned once per level by ASnorkelerGameMode::BeginPlay (never under -nullrhi). The actor puts
 * itself at DeckSpot, with Z taken from a trace onto the deck, so the game mode spawns it at the
 * origin and needs to know nothing about the layout.
 *
 * The scoreboard is five UTextRenderComponents (WHITE n on a dark panel in white, BLACK n on a
 * light panel in black, and one amber status line: CHOOSE A GAME / FREE SWIM / READY / PLAY /
 * GOAL WHITE), refreshed from the game mode every RefreshInterval and only re-meshed when a string
 * actually changes. The table and the board housing are two instanced cube components (one per
 * colour), so the whole table is 7 base-pass draws.
 *
 * The officials are ordinary ASnorkelerCharacter pawns with bAiPawn and bSpectator set before
 * FinishSpawning, and NOT bReferee: GetTeamPlayers, the formations, the threat scans, the referee
 * list, the sim sampler and the restart checks all skip them. They stand on the deck (walking, no
 * input) so the swim / puck code never sees them in the water.
 */
UCLASS()
class POOLSNORKELER_API ASnorkelerRefTable : public AActor
{
	GENERATED_BODY()

public:
	ASnorkelerRefTable();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;

	// ---- placement ----------------------------------------------------------------------------
	/** Move to DeckSpot at BeginPlay. Off = stay wherever the actor was spawned or placed. */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") bool bPlaceAtDeckSpot = true;
	/** Table centre on the deck (cm). South deck (pool wall at Y 0, grate out to Y -59), on the court
	    centre line; the table spans Y -230..-310 so the climb-out probes (<= 120 cm past the wall)
	    and a surface swimmer's camera boom never reach it. Z is replaced by a trace onto the deck
	    when one hits, else used as the deck height. Keep inside X 2150..2850, Y -450..-80. */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") FVector DeckSpot = FVector(2500.f, -270.f, 0.f);

	// ---- scoreboard ---------------------------------------------------------------------------
	/** Seconds between scoreboard reads of the game mode (the actor's tick interval). */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") float RefreshInterval = 0.2f;
	/** "PLAY!" is shown for this long after the buzzer, then "PLAY  <setup>" (s). */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") float BuzzerFlashSeconds = 3.f;
	UPROPERTY(EditAnywhere, Category = "UWH|Table") FColor WhiteTeamTextColor = FColor(250, 250, 250);
	UPROPERTY(EditAnywhere, Category = "UWH|Table") FColor BlackTeamTextColor = FColor(8, 8, 10);
	UPROPERTY(EditAnywhere, Category = "UWH|Table") FColor StatusTextColor = FColor(255, 168, 20);
	/** Table top and the Black team's score panel. */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") FLinearColor LightColor = FLinearColor(0.82f, 0.83f, 0.85f);
	/** Legs, front skirt, board base and housing (the White team's score panel). */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") FLinearColor DarkColor = FLinearColor(0.025f, 0.03f, 0.035f);

	// ---- officials ----------------------------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "UWH|Table") bool bSpawnOfficials = true;
	/** Officials stand this far either side of the table centre (cm), clear of the 188 cm board. */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") float OfficialSpacingX = 125.f;
	/** ... and this far behind it (cm, actor-local Y; the table's back edge is at -40). */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") float OfficialStandOffsetY = -95.f;
	/** Shirt (the suit section, torso and shorts) and gloves of the officials. */
	UPROPERTY(EditAnywhere, Category = "UWH|Table") FLinearColor OfficialShirtColor = FLinearColor(1.0f, 0.42f, 0.0f);

	/** The live table officials (0..2). */
	UFUNCTION(BlueprintPure, Category = "UWH|Table") TArray<ASnorkelerCharacter*> GetOfficials() const;
	/** Move the table and its standing officials to a new pool-edge DeckSpot at runtime. */
	void RepositionForPool(const FVector& NewDeckSpot);

protected:
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<USceneComponent> TableRoot;
	/** Table top + the Black score panel: one draw. */
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<UInstancedStaticMeshComponent> LightParts;
	/** Legs, skirt, board base and housing: one draw. */
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<UInstancedStaticMeshComponent> DarkParts;
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<UTextRenderComponent> WhiteLabelText;
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<UTextRenderComponent> WhiteScoreText;
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<UTextRenderComponent> BlackLabelText;
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<UTextRenderComponent> BlackScoreText;
	UPROPERTY(VisibleAnywhere, Category = "UWH|Table") TObjectPtr<UTextRenderComponent> StatusText;

	UPROPERTY() TArray<TWeakObjectPtr<ASnorkelerCharacter>> Officials;

	/** Trace onto the deck under DeckSpot and move there. */
	void PlaceOnDeck();
	/** Fill the two instanced components (once) and tint them. */
	void BuildTable();
	/** Read the game mode and push any changed string into the text components. */
	void RefreshScoreboard();
	/** The status line for the current match state. */
	FString MakeStatusLine(const ASnorkelerGameMode* GM) const;

	/** Spawn both officials; retried on a timer while the deck under them cannot be found. */
	void SpawnOfficials();
	/** One official at actor-local X LocalX. False = no floor under the spot yet (nothing spawned). */
	bool SpawnOfficial(int32 Seat, float LocalX, bool bAllowNoFloor);
	/** Orange shirt and gloves, mask / snorkel / cap hidden, detail tier pinned >= 1. */
	void DressOfficial(ASnorkelerCharacter* Official) const;
	/** Deck height under a point, if a trace finds one (the table itself ignored). */
	bool TraceDeckZ(const FVector& At, double& OutZ) const;

	UMaterialInterface* MakeTint(const FLinearColor& Color, float Roughness);

	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;

	/** Strings last pushed to the text components, so an unchanged board re-meshes nothing. */
	FString ShownWhiteScore;
	FString ShownBlackScore;
	FString ShownStatus;

	int32 OfficialSpawnAttempts = 0;
	FTimerHandle OfficialSpawnTimer;
};
