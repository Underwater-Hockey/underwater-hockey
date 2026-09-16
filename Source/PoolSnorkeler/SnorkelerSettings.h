// PoolSnorkeler - per-user game settings (the in-game SETTINGS menu, and Project Settings > Game >
// Pool Snorkeler in the editor). Stored in the user's GameUserSettings.ini, so a choice survives
// restarts and never touches the checked-in Config/Default*.ini files.
#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "UwhTypes.h"
#include "SnorkelerSettings.generated.h"

UCLASS(Config = GameUserSettings, meta = (DisplayName = "Pool Snorkeler"))
class POOLSNORKELER_API USnorkelerSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	/** How play is started and stopped underwater (docs/signals.md): an electronic underwater buzzer,
	    or the deck referee striking a half-submerged 5 ft pipe with a 12 in pipe. Read when each
	    signal sounds, so a change applies from the next signal on. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Match")
	EUwhSignalMode SignalMode = EUwhSignalMode::Buzzer;

	virtual FName GetCategoryName() const override { return TEXT("Game"); }

	/** The settings object (the class default object - there is only ever one). */
	static USnorkelerSettings* Get() { return GetMutableDefault<USnorkelerSettings>(); }

	UFUNCTION(BlueprintPure, Category = "Settings")
	static EUwhSignalMode GetSignalMode();

	/** Set and save to GameUserSettings.ini. */
	UFUNCTION(BlueprintCallable, Category = "Settings")
	static void SetSignalMode(EUwhSignalMode NewMode);
};
