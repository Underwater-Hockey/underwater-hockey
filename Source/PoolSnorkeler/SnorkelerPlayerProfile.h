// Underwater Hockey - the human player's own choices: body type, stick hand and preferred position.
//
// Three small persisted settings the home menu's SETTINGS page edits (docs/player_profile.md). They
// live in GameUserSettings.ini next to the venue choice (SnorkelerVenue.*), flushed on every change,
// so they survive an app restart on iOS. Every setter also applies the choice to the live match:
//   - body type and stick hand re-rig the human's pawn in place (no level reload);
//   - the preferred position re-deals the positions on the human's team straight away (the same
//     re-deal `SetFormation` already does live), and is re-read at every ResetMatch / StartSetup.
//
// Only the human uses the profile. Bots and water referees get a deterministic mix of bodies keyed
// off their names (ASnorkelerCharacter::PickBodyTypeForName) and stay right-handed unless the game
// mode's BotLeftHandedFraction says otherwise.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "UwhTypes.h"
#include "SnorkelerPlayerProfile.generated.h"

class ASnorkelerCharacter;

UCLASS()
class POOLSNORKELER_API USnorkelerPlayerProfile : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	// ---- read (persisted value; the defaults are Male / Right / Any) -----------------------------
	UFUNCTION(BlueprintPure, Category = "Player Profile") static ESnorkelerBodyType GetBodyType();
	UFUNCTION(BlueprintPure, Category = "Player Profile") static ESnorkelerHandedness GetHandedness();
	UFUNCTION(BlueprintPure, Category = "Player Profile") static EUwhPreferredPosition GetPreferredPosition();
	/** The shape the human's own team plays in 3 v 3 and 6 v 6 (default 3-3). */
	UFUNCTION(BlueprintPure, Category = "Player Profile") static EUwhFormation GetPreferredFormation();

	// ---- write: persist, then apply to the human's pawn in WorldContextObject's world ------------
	/** Saves and re-rigs the human's body now (the pawn rebuilds its skinned mesh). */
	UFUNCTION(BlueprintCallable, Category = "Player Profile", meta = (WorldContext = "WorldContextObject"))
	static void SetBodyType(const UObject* WorldContextObject, ESnorkelerBodyType NewBodyType);
	/** Saves and moves the pusher, glove and stick-arm pose to the chosen hand now. */
	UFUNCTION(BlueprintCallable, Category = "Player Profile", meta = (WorldContext = "WorldContextObject"))
	static void SetHandedness(const UObject* WorldContextObject, ESnorkelerHandedness NewHandedness);
	/** Saves and re-deals the positions on the human's team now (a no-op in free swim). */
	UFUNCTION(BlueprintCallable, Category = "Player Profile", meta = (WorldContext = "WorldContextObject"))
	static void SetPreferredPosition(const UObject* WorldContextObject, EUwhPreferredPosition NewPreference);
	/** Saves, and if a 3 v 3 or 6 v 6 game is running sets the human's team to it and re-deals now
	    (ASnorkelerGameMode::ApplyPreferredFormation). 1 v 1 and free swim keep it for the next game. */
	UFUNCTION(BlueprintCallable, Category = "Player Profile", meta = (WorldContext = "WorldContextObject"))
	static void SetPreferredFormation(const UObject* WorldContextObject, EUwhFormation NewFormation);

	// ---- game speed (slow motion) -----------------------------------------------------------------
	/** Multiplier on the normal game speed, GetMinGameSpeed()..GetMaxGameSpeed() in GameSpeedStep steps
	    (default 1). Applied as the world's global time dilation, so the whole match - swimmers, bots,
	    referees, puck, breath and restart timers - runs slower (or faster) together. */
	UFUNCTION(BlueprintPure, Category = "Player Profile") static float GetGameSpeed();
	/** Clamps and snaps NewSpeed, stores it and applies it to WorldContextObject's world now. bFlush
	    writes GameUserSettings.ini to disk; the menu slider passes false while a finger is dragging and
	    flushes once on release. */
	UFUNCTION(BlueprintCallable, Category = "Player Profile", meta = (WorldContext = "WorldContextObject"))
	static void SetGameSpeed(const UObject* WorldContextObject, float NewSpeed, bool bFlush = true);
	/** Sets the saved speed as the world's time dilation. Does nothing in a render-less process or the
	    headless sim harness (-SimSpec=), whose batches must always run at 1. */
	UFUNCTION(BlueprintCallable, Category = "Player Profile", meta = (WorldContext = "WorldContextObject"))
	static void ApplyGameSpeed(const UObject* WorldContextObject);
	static float GetMinGameSpeed() { return 0.25f; }
	static float GetMaxGameSpeed() { return 1.5f; }
	static float GetGameSpeedStep() { return 0.05f; }
	/** Clamped to the range and snapped to GetGameSpeedStep(). */
	static float SanitizeGameSpeed(float Speed);
	/** "slow motion" below 1, "normal" at 1, "faster" above, in English (logs, console). */
	static const TCHAR* GetGameSpeedWord(float Speed);
	/** The same word in the current language for the GAME SPEED slider, and in capitals for the in-game
	    score caption (empty at normal speed). */
	static const TCHAR* GetGameSpeedLabel(float Speed);
	static const TCHAR* GetGameSpeedCaption(float Speed);

	/** Pushes all three persisted choices onto Pawn (the human). Called by the pawn's BeginPlay and by
	    the game mode on every ResetMatch; safe to call again at any time. */
	UFUNCTION(BlueprintCallable, Category = "Player Profile") static void ApplyToPawn(ASnorkelerCharacter* Pawn);

	/** The position the preference gives the human in their team's current formation, e.g. CF for
	    Forward in 3-3. False when there is no match to ask (no game mode / no human pawn). */
	UFUNCTION(BlueprintPure, Category = "Player Profile", meta = (WorldContext = "WorldContextObject"))
	static bool GetResolvedPosition(const UObject* WorldContextObject, EUwhPosition& OutPosition, EUwhFormation& OutFormation);

	// ---- menu text --------------------------------------------------------------------------------
	// All menu text is in the current language (SnorkelerLocalization.h).
	/** Tile label: "MALE", "LEFT-HANDED", "FORWARD" ... */
	static FString GetBodyTypeLabel(ESnorkelerBodyType Value);
	static FString GetHandednessLabel(ESnorkelerHandedness Value);
	static FString GetPreferredPositionLabel(EUwhPreferredPosition Value);
	/** Second line of a body tile ("Jammers") and of a stick-hand tile ("Stick in the left hand"). */
	static const TCHAR* GetBodyTypeDetail(ESnorkelerBodyType Value);
	static const TCHAR* GetHandednessDetail(ESnorkelerHandedness Value);
	/** Short second line for a preferred-position tile ("CF, else LF / RF"). */
	static const TCHAR* GetPreferredPositionDetail(EUwhPreferredPosition Value);
	/** Formation tile label ("2-3-1") and its line-up for the second line ("LF RF | LW C RW | FB"). */
	static FString GetFormationLabel(EUwhFormation Value);
	static const TCHAR* GetFormationDetail(EUwhFormation Value);
	/** How many formations there are (EUwhFormation has no Count entry). */
	static int32 GetFormationCount() { return static_cast<int32>(EUwhFormation::F_2_2_2) + 1; }
	static bool ParsePreferredFormation(const FString& Text, EUwhFormation& Out);
	/** One-line summary for the home page's PLAYER row: "Female, left-handed, back". */
	static FString GetSummary();

	// ---- parsing (console commands, the ini; English labels in every language) --------------------
	static bool ParseBodyType(const FString& Text, ESnorkelerBodyType& Out);
	static bool ParseHandedness(const FString& Text, ESnorkelerHandedness& Out);
	static bool ParsePreferredPosition(const FString& Text, EUwhPreferredPosition& Out);

private:
	static ASnorkelerCharacter* FindHumanPawn(const UObject* WorldContextObject);
};
