// PoolSnorkeler - Ref Desk game mode: the tournament manager / officiating mode
// (docs/tournament_manager.md). No swimmers, no bots, no referees - the level only provides a
// world for the HUD to draw over, and the desk switches the 3D rendering off to save the battery.
//
// Entered from the game with the REF touch button or the `RefDesk` console command, which reopen
// the current level with ?game=<this class>; left with EXIT TO GAME (or `ExitRefDesk`).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "UwhRefDeskGameMode.generated.h"

UCLASS()
class POOLSNORKELER_API AUwhRefDeskGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AUwhRefDeskGameMode();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** Reopen the current level in Ref Desk mode. */
	static void OpenRefDesk(const UObject* WorldContextObject);
	/** Reopen the current level with the normal match (ASnorkelerGameMode). */
	static void ExitToGame(const UObject* WorldContextObject);

	/** Console: `ExitRefDesk`. */
	UFUNCTION(Exec) void ExitRefDesk();
};
