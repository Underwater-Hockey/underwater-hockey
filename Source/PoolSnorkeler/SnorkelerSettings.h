// Underwater Hockey - the underwater-signal setting (docs/signals.md): whether play is started and
// stopped by the electronic underwater buzzer or by the deck referee striking the pipe.
//
// Persistence follows the same idiom as the venue and the language (SnorkelerVenue.h,
// SnorkelerLocalization.h): a static getter / setter over GConfig in GameUserSettings.ini, section
// /Script/PoolSnorkeler.SnorkelerSettings, key SignalMode, flushed on every change. On an iPhone
// that file lives in the app's own container and survives relaunches and app updates.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "UwhTypes.h"
#include "SnorkelerSettings.generated.h"

UCLASS()
class POOLSNORKELER_API USnorkelerSettings : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** The chosen mode, read from the ini the first time and cached. Buzzer when nothing is saved. */
	UFUNCTION(BlueprintPure, Category = "Settings")
	static EUwhSignalMode GetSignalMode();

	/** Change it now; bSaveChoice writes GameUserSettings.ini. */
	UFUNCTION(BlueprintCallable, Category = "Settings")
	static void SetSignalMode(EUwhSignalMode NewMode, bool bSaveChoice = true);

	/** "ELECTRONIC BUZZER" / "PIPE", in the current language, for the settings page. */
	static const TCHAR* GetSignalModeLabel(EUwhSignalMode ForMode);
	/** One short line under the label, in the current language. */
	static const TCHAR* GetSignalModeDetail(EUwhSignalMode ForMode);
	/** The token written to the ini ("Buzzer" / "Pipe"). */
	static const TCHAR* GetSignalModeToken(EUwhSignalMode ForMode);
};
