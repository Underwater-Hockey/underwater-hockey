// PoolSnorkeler - Graphics settings preset table, custom-override resolution and ini serialization.
// Design and CVar priority notes: docs/graphics_settings.md.
//
// Plain C++17 on purpose (no UObject, no engine header): the same file compiles inside the module
// and stand-alone under tests/graphics_preset/ (`python3 tests/test_graphics_preset.py`), so every
// monotonicity invariant, clamping rule, custom-detection rule and ini round-trip is unit tested
// without Unreal.
//
// Naming: the module unity-builds every .cpp into one translation unit with UE and windows.h macros
// in scope, so nothing here uses check / verify / IN / OUT / min / max as bare identifiers.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace UwhGraphics
{
	enum class Platform : std::uint8_t
	{
		Desktop = 0,
		IOS     = 1,
		Android = 2,
	};

	inline bool IsPhone(Platform Plat)
	{
		return Plat == Platform::IOS || Plat == Platform::Android;
	}

	/** Low..Ultra are concrete presets; Auto follows snorkeler.DefaultQuality (or platform default);
	    Custom means one or more toggles differ from the active base preset. */
	enum class Preset : std::uint8_t
	{
		Low    = 0,
		Medium = 1,
		High   = 2,
		Ultra  = 3,
		Auto   = 4,
		Custom = 5,
	};

	enum class WaterQuality : std::uint8_t
	{
		Simple = 0,
		Full   = 1,
	};

	enum class SceneryQuality : std::uint8_t
	{
		Minimal = 0,
		Full    = 1,
	};

	/** Resolved graphics configuration for one platform. */
	struct Settings
	{
		// Phone render scale (r.MobileContentScaleFactor: 1.0, 1.5, 2.0 on iOS, 0.0 = native Android).
		// Unused (0.0) on Desktop.
		float MobileContentScaleFactor = 0.0f;

		// PC render scale (r.ScreenPercentage: 67, 83, 100). Kept at 100 on phones so it never stacks
		// with r.MobileContentScaleFactor.
		float ScreenPercentage = 100.0f;

		// Frame cap (t.MaxFPS): 0 = display rate / uncapped, 30, 60, ...
		int FrameCap = 0;

		// Core scalability groups (0..3). PostProcessQuality is NEVER below 1 (underwater tint breaks).
		int ShadowQuality             = 3;
		int GlobalIlluminationQuality = 3;
		int ReflectionQuality         = 3;
		int PostProcessQuality        = 3;
		int AntiAliasingQuality       = 3;

		// Phone scalability groups moved out of IOSDeviceProfiles.ini / AndroidDeviceProfiles.ini.
		// -1 on Desktop means "leave engine default untouched".
		int ViewDistanceQuality = -1;
		int TextureQuality      = -1;
		int EffectsQuality      = -1;
		int FoliageQuality      = -1;
		int ShadingQuality      = -1;

		// Feature toggles.
		bool           VolumetricFog        = true;                 // PC only (false on phones)
		WaterQuality   Water                = WaterQuality::Full;   // Stored & reported; material switch in #26
		int            LightShaftSamples    = 16;                   // PC only (0/8/16); material switch in #26
		bool           CausticLightFunction = true;                 // PC only; applied via sun LightFunctionMaterial
		float          PawnDetailMultiplier = 1.0f;                 // Scales UpdateDetailLod distances & skinning Hz
		SceneryQuality Scenery              = SceneryQuality::Full; // Minimal hides deck kit, trees, stands, banners, table officials
	};

	/** Persisted user state in GameUserSettings.ini. Overrides are written only when they differ
	    from the base preset. */
	struct SavedState
	{
		Preset SelectedPreset = Preset::Auto;

		std::optional<float>          RenderScale;               // ScreenPercentage on Desktop, MobileContentScaleFactor on Phone
		std::optional<int>            FrameCap;
		std::optional<int>            ShadowQuality;
		std::optional<int>            GlobalIlluminationQuality;
		std::optional<int>            ReflectionQuality;
		std::optional<int>            PostProcessQuality;
		std::optional<int>            AntiAliasingQuality;
		std::optional<bool>           VolumetricFog;
		std::optional<WaterQuality>   Water;
		std::optional<int>            LightShaftSamples;
		std::optional<bool>           CausticLightFunction;
		std::optional<float>          PawnDetailMultiplier;
		std::optional<SceneryQuality> Scenery;

		void ClearOverrides();
		bool HasAnyOverride() const;
	};

	/** True when the preset is offered on Plat (Ultra is PC-only). */
	bool IsPresetOffered(Platform Plat, Preset P);

	/** Concrete preset resolved for Auto given snorkeler.DefaultQuality (-1 = unset) and an optional
	    PC hardware benchmark quality (-1 = unset / not run). On phones, AutoBenchmarkQuality is ignored. */
	Preset ResolveAutoPreset(Platform Plat, int DefaultQualityCvar, int AutoBenchmarkQuality = -1);

	// UE 5.8 BaseScalability.ini GPU PerfIndex thresholds ("GPU 18 42 115").
	constexpr float BenchmarkThresholdMedium = 18.0f;
	constexpr float BenchmarkThresholdHigh   = 42.0f;
	constexpr float BenchmarkThresholdUltra  = 115.0f;

	/** True when a hardware benchmark GPU score is finite and strictly positive. */
	bool IsValidBenchmarkScore(float GpuScore);

	/** Map a PC hardware benchmark GPU score to a concrete Desktop preset.
	    Invalid (<= 0, NaN, Inf) scores fall back to Preset::High. */
	Preset PresetFromBenchmarkScore(float GpuScore);

	/** Table lookup for a concrete preset (Low..Ultra). Non-concrete or unoffered values clamp safely. */
	Settings PresetSettings(Platform Plat, Preset ConcretePreset);

	/** Clamp/normalize a raw render scale for Plat.
	    Desktop: accepts 0.5..1.0 (converted to 50..100%) or 50..100%.
	    Phone:   0 = native, else clamped to [0.5, 3.0]. */
	float SanitizeRenderScale(Platform Plat, float RawValue);

	/** Clamp/normalize a frame cap: 0 = display rate / uncapped, else clamped to [15, 240]. */
	int SanitizeFrameCap(int RawFps);

	/** Frame-rate cap options offered by the menu for a display whose max refresh rate is DisplayMaxHz.
	    Only rates the display supports are returned (from 30 / 60 / 90 / 120, plus 0 = display rate on PC).
	    Never defaults above 60. */
	std::vector<int> SupportedFrameRatesForDisplay(Platform Plat, int DisplayMaxHz);

	/** Build a Custom SavedState seeded from the actual Settings currently in use (e.g. when the player
	    edits one toggle while PC Auto passthrough is active), so changing a single row does not jump
	    every other toggle to Ultra. */
	SavedState SeedCustomFromActive(Platform Plat, const Settings& ActiveNow);

	/** Resolve the effective Settings for Plat given Saved, snorkeler.DefaultQuality, and optional
	    PC benchmark quality (-1 = unset; only affects SelectedPreset == Auto on PC). */
	Settings Resolve(Platform Plat, const SavedState& Saved, int DefaultQualityCvar, int AutoBenchmarkQuality = -1);

	/** Returns true when two resolved Settings match on every toggle relevant to Plat. */
	bool SettingsEqualForPlatform(Platform Plat, const Settings& A, const Settings& B);

	/** Effective preset label: Auto when SelectedPreset == Auto with no differing overrides,
	    Low/Medium/High/Ultra when matching that concrete preset, or Custom when any toggle differs. */
	Preset EffectivePreset(Platform Plat, const SavedState& Saved, int DefaultQualityCvar, int AutoBenchmarkQuality = -1);

	/** Canonical ini key/value map. Writes Preset plus only those toggle keys that differ from the
	    base preset. */
	std::map<std::string, std::string> SerializeToIni(Platform Plat, const SavedState& Saved, int DefaultQualityCvar, int AutoBenchmarkQuality = -1);

	/** Parses a key/value map read from GameUserSettings.ini. Unknown or broken values are ignored
	    safely; PostProcessQuality is never below 1; Ultra on Phone clamps to High. */
	SavedState DeserializeFromIni(Platform Plat, const std::map<std::string, std::string>& Kv);

	/** Every ini key owned by this section, so writers can delete stale override keys on save. */
	const std::vector<std::string>& AllIniKeys();

	// Token helpers (lowercase canonical tokens).
	const char* PresetToken(Preset P);
	bool        ParsePresetToken(const std::string& Text, Preset& OutPreset);
	const char* WaterToken(WaterQuality W);
	bool        ParseWaterToken(const std::string& Text, WaterQuality& OutWater);
	const char* SceneryToken(SceneryQuality S);
	bool        ParseSceneryToken(const std::string& Text, SceneryQuality& OutScenery);
}
