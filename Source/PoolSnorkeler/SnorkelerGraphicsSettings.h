// Underwater Hockey - Graphics quality settings: persistence, preset application and scenery control.
// Plain-C++ preset table & serialization: UwhGraphicsPreset.h/.cpp.
// Design, CVar SetBy priority findings and platform defaults: docs/graphics_settings.md.
//
// Persistence follows the same idiom as SnorkelerSettings / SnorkelerVenue / SnorkelerLocalization:
// static getters / setters over GConfig in GameUserSettings.ini, section
// /Script/PoolSnorkeler.SnorkelerGraphicsSettings, flushed on every change. PC window mode,
// resolution and VSync remain owned by UGameUserSettings.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "UwhGraphicsPreset.h"
#include "SnorkelerGraphicsSettings.generated.h"

class ASnorkelerVenue;
class UWorld;

UCLASS()
class POOLSNORKELER_API USnorkelerGraphicsSettings : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** True when graphics settings should be applied (false under -nullrhi, -SimSpec=, or dedicated server). */
	static bool ShouldApplyGraphics();

	/** Platform column for this process/world (IOS, Android, or Desktop; ES3.1 preview on PC uses Phone). */
	static UwhGraphics::Platform GetCurrentPlatform(const UWorld* World = nullptr);

	/** Current value of snorkeler.DefaultQuality (-1 = unset). */
	static int32 GetDefaultQualityCvar();

	/** Effective preset (Auto, Low, Medium, High, Ultra, or Custom) for World. */
	static UwhGraphics::Preset GetEffectivePreset(const UWorld* World = nullptr);

	/** Resolved settings for World. */
	static UwhGraphics::Settings GetResolvedSettings(const UWorld* World = nullptr);

	/** Active pawn detail distance / skinning-Hz multiplier (always 1.0 under -nullrhi or -SimSpec=). */
	static float GetActivePawnDetailMultiplier();

	/** True while Scenery Minimal is active in a rendered process. */
	static bool IsSceneryMinimal();

	/** Load from GameUserSettings.ini (once) and apply all active settings to World. No-op when headless. */
	static void Apply(UWorld* World);

	/** Select a preset (low, medium, high, ultra, auto), clear toggle overrides, optionally save, and apply. */
	static void SetPreset(UWorld* World, UwhGraphics::Preset NewPreset, bool bSaveChoice = true);

	/** Override render scale (PC: 0.5..1.0 or 50..100%; Phone: 0 = native or 0.5..3.0), save, and apply. */
	static void SetRenderScale(UWorld* World, float RawScale, bool bSaveChoice = true);

	/** Override frame cap (0 = display rate / uncapped, else 15..240), save, and apply. */
	static void SetFrameCap(UWorld* World, int32 RawFps, bool bSaveChoice = true);

	/** Apply Scenery Full/Minimal to all venue dressing and table officials in World.
	    Set bVenueJustReset = true when called directly from ASnorkelerVenue::SetVenue after it has
	    re-applied the active venue's Full visibility state. */
	static void ApplySceneryToWorld(UWorld* World, bool bVenueJustReset = false);

	/** Log a concise summary of the current preset, resolved settings and active CVar SetBy owners. */
	static void LogStatus(const UWorld* World);
};
