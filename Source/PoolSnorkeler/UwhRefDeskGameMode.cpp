#include "UwhRefDeskGameMode.h"
#include "PoolSnorkeler.h"
#include "SnorkelerGameMode.h"
#include "UwhRefDeskHUD.h"
#include "UwhRefDeskPlayerController.h"

#include "GameFramework/SpectatorPawn.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Kismet/GameplayStatics.h"

AUwhRefDeskGameMode::AUwhRefDeskGameMode()
{
	PlayerControllerClass = AUwhRefDeskPlayerController::StaticClass();
	HUDClass = AUwhRefDeskHUD::StaticClass();
	// A spectator rather than no pawn at all: the controller gets a view target and the engine has
	// nothing to complain about. It never moves - the desk binds no movement input.
	DefaultPawnClass = ASpectatorPawn::StaticClass();
}

void AUwhRefDeskGameMode::BeginPlay()
{
	Super::BeginPlay();
	// A ref's phone sits on the deck for an hour: it must not lock itself mid-half.
	FPlatformApplicationMisc::ControlScreensaver(FGenericPlatformApplicationMisc::EScreenSaverAction::Disable);
	UE_LOG(LogSnorkeler, Log, TEXT("[RefDesk] mode started (screen lock disabled)"));
}

void AUwhRefDeskGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	FPlatformApplicationMisc::ControlScreensaver(FGenericPlatformApplicationMisc::EScreenSaverAction::Enable);
	Super::EndPlay(EndPlayReason);
}

void AUwhRefDeskGameMode::OpenRefDesk(const UObject* WorldContextObject)
{
	if (!WorldContextObject) { return; }
	const FString LevelName = UGameplayStatics::GetCurrentLevelName(WorldContextObject, true);
	UE_LOG(LogSnorkeler, Log, TEXT("[RefDesk] opening %s in Ref Desk mode"), *LevelName);
	UGameplayStatics::OpenLevel(WorldContextObject, FName(*LevelName), true,
		FString(TEXT("game=")) + AUwhRefDeskGameMode::StaticClass()->GetPathName());
}

void AUwhRefDeskGameMode::ExitToGame(const UObject* WorldContextObject)
{
	if (!WorldContextObject) { return; }
	const FString LevelName = UGameplayStatics::GetCurrentLevelName(WorldContextObject, true);
	UGameplayStatics::OpenLevel(WorldContextObject, FName(*LevelName), true,
		FString(TEXT("game=")) + ASnorkelerGameMode::StaticClass()->GetPathName());
}

void AUwhRefDeskGameMode::ExitRefDesk()
{
	ExitToGame(this);
}
