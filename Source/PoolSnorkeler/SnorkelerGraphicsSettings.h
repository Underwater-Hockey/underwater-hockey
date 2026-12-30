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
#include "GameFramework/GameUserSettings.h"
#include "SnorkelerGraphicsSettings.generated.h"

class ASnorkelerVenue;
class UWorld;

/**
 * Project UGameUserSettings subclass that leaves [ScalabilityGroups] (sg.*)
 * under the player's own control: neither ApplySettings() nor SaveSettings()
 * (including UGameEngine::PreExit()) overwrites or persists our runtime
 * ECVF_SetByGameOverride graphics preset into sg.*.
 */
UCLASS(config=GameUserSettings)
class POOLSNORKELER_API USnorkelerGameUserSettings : public UGameUserSettings
{
	GENERATED_BODY()

public:
	USnorkelerGameUserSettings(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());
	virtual void LoadSettings(bool bForceReload = false) override;
	virtual void SaveSettings() override;
};

UCLASS()
class POOLSNORKELER_API USnorkelerGraphicsSettings : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** True when graphics settings should be applied (false under -nullrhi, -SimSpec=, or dedicated server). */
	static bool ShouldApplyGraphics();

	/** True when running in the Unreal Editor or PIE (PC Auto remains passthrough and no benchmark runs). */
	static bool IsPcEditorOrPie(const UWorld* World = nullptr);

	/** Platform column for this process/world (IOS, Android, or Desktop; ES3.1 preview on PC uses Phone). */
	static UwhGraphics::Platform GetCurrentPlatform(const UWorld* World = nullptr);

	/** Current value of snorkeler.DefaultQuality (-1 = unset). */
	static int32 GetDefaultQualityCvar();

	/** Effective preset (Auto, Low, Medium, High, Ultra, or Custom) for World. */
	static UwhGraphics::Preset GetEffectivePreset(const UWorld* World = nullptr);

	/** True when PC Auto passthrough is active (Editor / PIE with Preset=Auto, no overrides, DefaultQuality unset). */
	static bool IsPcAutoPassthrough(const UWorld* World = nullptr);

	/** PC hardware benchmark state (separate from player Preset choice). */
	static bool HasValidPcBenchmark();
	static bool DidPcBenchmarkFallbackHigh();
	static float GetPcBenchmarkGpuScore();
	static float GetPcBenchmarkCpuScore();
	static float GetPcBenchmarkLastElapsedMs();
	/** Concrete preset that PC Auto resolves to right now (benchmarked preset, High on failure, or cvar/Ultra). */
	static UwhGraphics::Preset GetPcAutoResolvedPreset(const UWorld* World = nullptr);
	/** Run (or re-run) UGameUserSettings::RunHardwareBenchmark on PC game builds. Never runs in PIE/-SimSpec/-nullrhi.
	    Updates saved BenchmarkGpuScore without changing a player's non-Auto preset; re-applies live if on Auto. */
	static bool RunPcHardwareBenchmark(UWorld* World, bool bForceRerun = false, float* OutElapsedMs = nullptr);

	/** Resolve real UE 5.8 UDeviceProfileManager parent chains for named iOS/Android profiles and verify
	    snorkeler.DefaultQuality, startup r.MobileContentScaleFactor, and inherited base CVars. */
	UFUNCTION(BlueprintCallable, Category = "Graphics")
	static bool VerifyDeviceProfileChains();

	/** Resolved settings for World (table + saved overrides). */
	static UwhGraphics::Settings GetResolvedSettings(const UWorld* World = nullptr);

	/** Settings actually in use right now: when PC Auto passthrough is active, reads live CVars/scene
	    state instead of the Ultra table so the menu reflects real values and Custom starts from them. */
	static UwhGraphics::Settings GetActiveSettings(const UWorld* World = nullptr);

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

	/** Override shadow quality (0..2 on phone, 0..3 on PC), save, and apply. */
	static void SetShadowQuality(UWorld* World, int32 Quality, bool bSaveChoice = true);

	/** Override water front-face quality (Simple / Full), save, and apply. */
	static void SetWaterQuality(UWorld* World, UwhGraphics::WaterQuality Water, bool bSaveChoice = true);

	/** Override pawn detail distance / skinning-Hz multiplier, save, and apply. */
	static void SetPawnDetailMultiplier(UWorld* World, float Multiplier, bool bSaveChoice = true);

	/** Override scenery quality (Minimal / Full), save, and apply. */
	static void SetSceneryQuality(UWorld* World, UwhGraphics::SceneryQuality Scenery, bool bSaveChoice = true);

	/** PC only: toggle Lumen GI & reflections (Off = 0/0, On = 2/2), save, and apply. */
	static void SetLumenEnabled(UWorld* World, bool bEnabled, bool bSaveChoice = true);

	/** PC only: override anti-aliasing quality (0 = Off, 1 = FXAA, 2/3 = TSR), save, and apply. */
	static void SetAntiAliasingQuality(UWorld* World, int32 Quality, bool bSaveChoice = true);

	/** Supported frame-rate caps for this platform and display (30/60/90/120 up to display rate; +0 on PC). */
	static TArray<int32> GetSupportedFrameRates(const UWorld* World = nullptr);

	/** PC display settings owned by UGameUserSettings (never touches ScalabilityGroups or our preset). */
	static bool GetVSyncEnabled();
	static void SetVSyncEnabled(bool bEnable);
	static EWindowMode::Type GetWindowMode();
	static void SetWindowMode(EWindowMode::Type Mode);
	static FIntPoint GetScreenResolution();
	static TArray<FIntPoint> GetSupportedResolutions();
	/** Apply a new PC resolution with a confirmation countdown; reverts automatically unless confirmed. */
	static constexpr float DefaultResolutionConfirmSeconds = 10.f;
	static void SetScreenResolutionPending(FIntPoint NewResolution, float ConfirmSeconds = DefaultResolutionConfirmSeconds);
	static void ConfirmPendingResolution();
	static void RevertPendingResolution();
	static bool IsResolutionConfirmPending();
	static float GetResolutionConfirmRemainingSeconds();
	static bool TickResolutionConfirm();

	/** Apply Scenery Full/Minimal to all venue dressing and table officials in World.
	    Set bVenueJustReset = true when called directly from ASnorkelerVenue::SetVenue after it has
	    re-applied the active venue's Full visibility state. */
	static void ApplySceneryToWorld(UWorld* World, bool bVenueJustReset = false);

	/** Log a concise summary of the current preset, resolved settings and active CVar SetBy owners. */
	static void LogStatus(const UWorld* World);
};
