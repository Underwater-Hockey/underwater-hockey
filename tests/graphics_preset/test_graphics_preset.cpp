// Unit tests for UwhGraphicsPreset (plain C++17, no Unreal Engine required).
// Run via: python3 tests/test_graphics_preset.py
#include "UwhGraphicsPreset.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

using namespace UwhGraphics;

namespace
{
	int GChecks = 0;
	int GFailures = 0;

	void Expect(bool Cond, const char* Expr, int Line)
	{
		++GChecks;
		if (!Cond)
		{
			++GFailures;
			std::fprintf(stderr, "FAIL line %d: %s\n", Line, Expr);
		}
	}

	#define EXPECT(expr) Expect((expr), #expr, __LINE__)

	float EffectiveMobileScaleCost(float Factor)
	{
		// 0 means native panel resolution (highest cost, strictly above 1.5x / 2.0x).
		return (Factor <= 0.0f) ? 99.0f : Factor;
	}

	int EffectiveFrameCapCost(int Fps)
	{
		// 0 means uncapped / display rate (highest cost).
		return (Fps <= 0) ? 1000 : Fps;
	}

	void TestMonotonicDesktop()
	{
		const Preset Order[4] = { Preset::Low, Preset::Medium, Preset::High, Preset::Ultra };
		for (int I = 0; I < 4; ++I)
		{
			EXPECT(IsPresetOffered(Platform::Desktop, Order[I]));
			const Settings S = PresetSettings(Platform::Desktop, Order[I]);
			EXPECT(S.PostProcessQuality >= 1);
			EXPECT(S.ScreenPercentage >= 50.0f && S.ScreenPercentage <= 100.0f);
			if (I > 0)
			{
				const Settings Prev = PresetSettings(Platform::Desktop, Order[I - 1]);
				EXPECT(S.ScreenPercentage >= Prev.ScreenPercentage);
				EXPECT(EffectiveFrameCapCost(S.FrameCap) >= EffectiveFrameCapCost(Prev.FrameCap));
				EXPECT(S.ShadowQuality >= Prev.ShadowQuality);
				EXPECT(S.GlobalIlluminationQuality >= Prev.GlobalIlluminationQuality);
				EXPECT(S.ReflectionQuality >= Prev.ReflectionQuality);
				EXPECT(S.PostProcessQuality >= Prev.PostProcessQuality);
				EXPECT(S.AntiAliasingQuality >= Prev.AntiAliasingQuality);
				EXPECT(static_cast<int>(S.VolumetricFog) >= static_cast<int>(Prev.VolumetricFog));
				EXPECT(static_cast<int>(S.Water) >= static_cast<int>(Prev.Water));
				EXPECT(S.LightShaftSamples >= Prev.LightShaftSamples);
				EXPECT(static_cast<int>(S.CausticLightFunction) >= static_cast<int>(Prev.CausticLightFunction));
				EXPECT(S.PawnDetailMultiplier >= Prev.PawnDetailMultiplier);
				EXPECT(static_cast<int>(S.Scenery) >= static_cast<int>(Prev.Scenery));
			}
		}
	}

	void TestMonotonicPhonesAndUltraNotOffered()
	{
		const Platform Phones[2] = { Platform::IOS, Platform::Android };
		const Preset Order[3] = { Preset::Low, Preset::Medium, Preset::High };

		for (Platform Plat : Phones)
		{
			EXPECT(IsPhone(Plat));
			EXPECT(!IsPresetOffered(Plat, Preset::Ultra));
			// Requesting Ultra on phone clamps to High.
			EXPECT(SettingsEqualForPlatform(Plat,
				PresetSettings(Plat, Preset::Ultra),
				PresetSettings(Plat, Preset::High)));

			for (int I = 0; I < 3; ++I)
			{
				EXPECT(IsPresetOffered(Plat, Order[I]));
				const Settings S = PresetSettings(Plat, Order[I]);
				EXPECT(S.PostProcessQuality >= 1);
				EXPECT(S.GlobalIlluminationQuality == 0);
				EXPECT(S.ReflectionQuality == 0);
				EXPECT(!S.VolumetricFog);
				EXPECT(S.LightShaftSamples == 0);
				EXPECT(!S.CausticLightFunction);
				EXPECT(std::fabs(S.ScreenPercentage - 100.0f) < 1e-3f);

				if (I > 0)
				{
					const Settings Prev = PresetSettings(Plat, Order[I - 1]);
					EXPECT(EffectiveMobileScaleCost(S.MobileContentScaleFactor)
						>= EffectiveMobileScaleCost(Prev.MobileContentScaleFactor));
					EXPECT(EffectiveFrameCapCost(S.FrameCap) >= EffectiveFrameCapCost(Prev.FrameCap));
					EXPECT(S.ShadowQuality >= Prev.ShadowQuality);
					EXPECT(S.PostProcessQuality >= Prev.PostProcessQuality);
					EXPECT(S.AntiAliasingQuality >= Prev.AntiAliasingQuality);
					EXPECT(S.ViewDistanceQuality >= Prev.ViewDistanceQuality);
					EXPECT(S.TextureQuality >= Prev.TextureQuality);
					EXPECT(S.EffectsQuality >= Prev.EffectsQuality);
					EXPECT(S.FoliageQuality >= Prev.FoliageQuality);
					EXPECT(S.ShadingQuality >= Prev.ShadingQuality);
					EXPECT(static_cast<int>(S.Water) >= static_cast<int>(Prev.Water));
					EXPECT(S.PawnDetailMultiplier >= Prev.PawnDetailMultiplier);
					EXPECT(static_cast<int>(S.Scenery) >= static_cast<int>(Prev.Scenery));
				}
			}
		}

		// Phone and PC columns are separate (Medium water is Simple on phone, Full on PC; High scale differs iOS vs Android).
		EXPECT(PresetSettings(Platform::IOS, Preset::Medium).Water == WaterQuality::Simple);
		EXPECT(PresetSettings(Platform::Desktop, Preset::Medium).Water == WaterQuality::Full);
		EXPECT(std::fabs(PresetSettings(Platform::IOS, Preset::High).MobileContentScaleFactor - 2.0f) < 1e-3f);
		EXPECT(std::fabs(PresetSettings(Platform::Android, Preset::High).MobileContentScaleFactor - 0.0f) < 1e-3f);
	}

	void TestAutoResolution()
	{
		// Unset cvar (-1): Desktop defaults to Ultra (matches main), phones default to Medium.
		EXPECT(ResolveAutoPreset(Platform::Desktop, -1) == Preset::Ultra);
		EXPECT(ResolveAutoPreset(Platform::IOS, -1) == Preset::Medium);
		EXPECT(ResolveAutoPreset(Platform::Android, -1) == Preset::Medium);

		// Explicit snorkeler.DefaultQuality values.
		EXPECT(ResolveAutoPreset(Platform::Android, 0) == Preset::Low);
		EXPECT(ResolveAutoPreset(Platform::Android, 1) == Preset::Medium);
		EXPECT(ResolveAutoPreset(Platform::Android, 2) == Preset::High);
		EXPECT(ResolveAutoPreset(Platform::Android, 3) == Preset::High); // clamped on phone
		EXPECT(ResolveAutoPreset(Platform::IOS, 99) == Preset::High);
		EXPECT(ResolveAutoPreset(Platform::Desktop, 0) == Preset::Low);
		EXPECT(ResolveAutoPreset(Platform::Desktop, 1) == Preset::Medium);
		EXPECT(ResolveAutoPreset(Platform::Desktop, 2) == Preset::High);
		EXPECT(ResolveAutoPreset(Platform::Desktop, 3) == Preset::Ultra);
		EXPECT(ResolveAutoPreset(Platform::Desktop, 99) == Preset::Ultra);
	}

	void TestCustomDetectionAndIniRoundTrip()
	{
		// Pure preset: only Preset key written.
		SavedState State;
		State.SelectedPreset = Preset::Medium;
		auto Kv = SerializeToIni(Platform::Desktop, State, -1);
		EXPECT(Kv.size() == 1);
		EXPECT(Kv["Preset"] == "medium");
		EXPECT(EffectivePreset(Platform::Desktop, State, -1) == Preset::Medium);

		// Changing one toggle makes it Custom and round-trips losslessly.
		State.FrameCap = 30;
		EXPECT(EffectivePreset(Platform::Desktop, State, -1) == Preset::Custom);
		Kv = SerializeToIni(Platform::Desktop, State, -1);
		EXPECT(Kv["Preset"] == "custom");
		EXPECT(Kv["FrameCap"] == "30");

		// Round-trip: deserialize and resolve matches Medium+FrameCap=30 identically.
		SavedState Loaded = DeserializeFromIni(Platform::Desktop, Kv);
		Settings Before = Resolve(Platform::Desktop, State, -1);
		EXPECT(SettingsEqualForPlatform(Platform::Desktop, Before, Resolve(Platform::Desktop, Loaded, -1)));
		EXPECT(EffectivePreset(Platform::Desktop, Loaded, -1) == Preset::Custom);
		SavedState AutoCustom;
		AutoCustom.SelectedPreset = Preset::Auto;
		AutoCustom.RenderScale = 0.75f; // 75% on PC
		AutoCustom.FrameCap = 45;
		auto AutoKv = SerializeToIni(Platform::Desktop, AutoCustom, -1);
		EXPECT(AutoKv["Preset"] == "custom");
		EXPECT(AutoKv["RenderScale"] == "75");
		EXPECT(AutoKv["FrameCap"] == "45");
		EXPECT(AutoKv.size() == 3);
		SavedState AutoLoaded = DeserializeFromIni(Platform::Desktop, AutoKv);
		EXPECT(SettingsEqualForPlatform(Platform::Desktop,
			Resolve(Platform::Desktop, AutoCustom, -1),
			Resolve(Platform::Desktop, AutoLoaded, -1)));
		EXPECT(EffectivePreset(Platform::Desktop, AutoLoaded, -1) == Preset::Custom);

		// Setting the toggle back to match the preset clears Custom status and drops the extra key.
		State.FrameCap = 60;
		EXPECT(EffectivePreset(Platform::Desktop, State, -1) == Preset::Medium);
		Kv = SerializeToIni(Platform::Desktop, State, -1);
		EXPECT(Kv.size() == 1);
		EXPECT(Kv["Preset"] == "medium");

		// Auto with no overrides stays Auto.
		SavedState AutoClean;
		AutoClean.SelectedPreset = Preset::Auto;
		EXPECT(EffectivePreset(Platform::IOS, AutoClean, 1) == Preset::Auto);
		auto PhoneKv = SerializeToIni(Platform::IOS, AutoClean, 1);
		EXPECT(PhoneKv.size() == 1);
		EXPECT(PhoneKv["Preset"] == "auto");
	}

	void TestUnknownAndBrokenIniValues()
	{
		std::map<std::string, std::string> Broken;
		Broken["Preset"] = "super_turbo";
		Broken["RenderScale"] = "not_a_number";
		Broken["FrameCap"] = "sixty";
		Broken["ShadowQuality"] = "999";
		Broken["PostProcessQuality"] = "0"; // MUST clamp to >= 1
		Broken["Water"] = "ocean";
		Broken["Scenery"] = "dense";
		Broken["UnknownKey"] = "whatever";

		SavedState Pc = DeserializeFromIni(Platform::Desktop, Broken);
		EXPECT(Pc.SelectedPreset == Preset::Auto);
		EXPECT(!Pc.RenderScale.has_value());
		EXPECT(!Pc.FrameCap.has_value());
		EXPECT(Pc.ShadowQuality.has_value() && *Pc.ShadowQuality == 3);
		EXPECT(Pc.PostProcessQuality.has_value() && *Pc.PostProcessQuality == 1);
		EXPECT(!Pc.Water.has_value());
		EXPECT(!Pc.Scenery.has_value());

		Settings ResolvedPc = Resolve(Platform::Desktop, Pc, -1);
		EXPECT(ResolvedPc.PostProcessQuality == 1);

		// Ultra in ini on Phone clamps to High; PC-only overrides are ignored on Phone.
		std::map<std::string, std::string> PhoneIni;
		PhoneIni["Preset"] = "ultra";
		PhoneIni["VolumetricFog"] = "true";
		PhoneIni["GlobalIlluminationQuality"] = "3";
		PhoneIni["PostProcessQuality"] = "-5";
		SavedState Phone = DeserializeFromIni(Platform::IOS, PhoneIni);
		EXPECT(Phone.SelectedPreset == Preset::High);
		EXPECT(!Phone.VolumetricFog.has_value());
		EXPECT(!Phone.GlobalIlluminationQuality.has_value());
		EXPECT(Phone.PostProcessQuality.has_value() && *Phone.PostProcessQuality == 1);
		Settings ResolvedPhone = Resolve(Platform::IOS, Phone, 1);
		EXPECT(ResolvedPhone.PostProcessQuality == 1);
		EXPECT(!ResolvedPhone.VolumetricFog);
		EXPECT(ResolvedPhone.GlobalIlluminationQuality == 0);
	}
	void TestPcAutoToCustomStartsFromActive()
	{
		Settings LivePc = PresetSettings(Platform::Desktop, Preset::Medium);
		LivePc.ShadowQuality = 1;
		LivePc.GlobalIlluminationQuality = 0;
		LivePc.ReflectionQuality = 0;
		LivePc.PostProcessQuality = 1;
		LivePc.AntiAliasingQuality = 1;
		LivePc.ScreenPercentage = 83.0f;
		LivePc.FrameCap = 60;
		LivePc.Scenery = SceneryQuality::Full;

		SavedState Seeded = SeedCustomFromActive(Platform::Desktop, LivePc);
		Seeded.Scenery = SceneryQuality::Minimal;

		EXPECT(EffectivePreset(Platform::Desktop, Seeded, -1) == Preset::Custom);
		Settings Resolved = Resolve(Platform::Desktop, Seeded, -1);
		EXPECT(Resolved.ShadowQuality == 1);
		EXPECT(Resolved.GlobalIlluminationQuality == 0);
		EXPECT(Resolved.ReflectionQuality == 0);
		EXPECT(Resolved.PostProcessQuality == 1);
		EXPECT(Resolved.AntiAliasingQuality == 1);
		EXPECT(Resolved.ScreenPercentage > 82.9f && Resolved.ScreenPercentage < 83.1f);
		EXPECT(Resolved.FrameCap == 60);
		EXPECT(Resolved.Scenery == SceneryQuality::Minimal);

		auto Ini = SerializeToIni(Platform::Desktop, Seeded, -1);
		EXPECT(Ini["Preset"] == "custom");
		SavedState Reloaded = DeserializeFromIni(Platform::Desktop, Ini);
		Settings ResolvedAgain = Resolve(Platform::Desktop, Reloaded, -1);
		EXPECT(SettingsEqualForPlatform(Platform::Desktop, Resolved, ResolvedAgain));
	}

	void TestSupportedFrameRatesForDisplay()
	{
		auto Phone60 = SupportedFrameRatesForDisplay(Platform::IOS, 60);
		EXPECT(Phone60.size() == 2 && Phone60[0] == 30 && Phone60[1] == 60);

		auto Phone120 = SupportedFrameRatesForDisplay(Platform::IOS, 120);
		EXPECT(Phone120.size() == 4 && Phone120[0] == 30 && Phone120[1] == 60 && Phone120[2] == 90 && Phone120[3] == 120);

		auto Pc60 = SupportedFrameRatesForDisplay(Platform::Desktop, 60);
		EXPECT(Pc60.size() == 3 && Pc60[0] == 30 && Pc60[1] == 60 && Pc60[2] == 0);

		auto Pc144 = SupportedFrameRatesForDisplay(Platform::Desktop, 144);
		EXPECT(Pc144.size() == 5 && Pc144[0] == 30 && Pc144[3] == 120 && Pc144[4] == 0);

		auto PhoneFallback = SupportedFrameRatesForDisplay(Platform::Android, 0);
		EXPECT(PhoneFallback.size() == 2 && PhoneFallback[0] == 30 && PhoneFallback[1] == 60);
	}

	void TestBenchmarkScoreMappingAndAutoIndependence()
	{
		const float Nan = std::numeric_limits<float>::quiet_NaN();
		const float Inf = std::numeric_limits<float>::infinity();

		EXPECT(!IsValidBenchmarkScore(Nan));
		EXPECT(!IsValidBenchmarkScore(Inf));
		EXPECT(!IsValidBenchmarkScore(-Inf));
		EXPECT(!IsValidBenchmarkScore(-5.0f));
		EXPECT(!IsValidBenchmarkScore(0.0f));
		EXPECT(IsValidBenchmarkScore(0.001f));
		EXPECT(IsValidBenchmarkScore(115.0f));

		// Invalid scores fall back to High.
		EXPECT(PresetFromBenchmarkScore(Nan) == Preset::High);
		EXPECT(PresetFromBenchmarkScore(Inf) == Preset::High);
		EXPECT(PresetFromBenchmarkScore(-Inf) == Preset::High);
		EXPECT(PresetFromBenchmarkScore(-1.0f) == Preset::High);
		EXPECT(PresetFromBenchmarkScore(0.0f) == Preset::High);

		// Boundary checks against UE 5.8 BaseScalability.ini thresholds (18 / 42 / 115).
		EXPECT(PresetFromBenchmarkScore(0.001f) == Preset::Low);
		EXPECT(PresetFromBenchmarkScore(17.99f) == Preset::Low);
		EXPECT(PresetFromBenchmarkScore(18.0f)  == Preset::Medium);
		EXPECT(PresetFromBenchmarkScore(41.99f) == Preset::Medium);
		EXPECT(PresetFromBenchmarkScore(42.0f)  == Preset::High);
		EXPECT(PresetFromBenchmarkScore(114.99f) == Preset::High);
		EXPECT(PresetFromBenchmarkScore(115.0f) == Preset::Ultra);
		EXPECT(PresetFromBenchmarkScore(500.0f) == Preset::Ultra);

		// Auto resolution: PC uses benchmark when cvar unset; explicit cvar still wins; phones ignore benchmark.
		EXPECT(ResolveAutoPreset(Platform::Desktop, -1, 1) == Preset::Medium);
		EXPECT(ResolveAutoPreset(Platform::Desktop, -1, 2) == Preset::High);
		EXPECT(ResolveAutoPreset(Platform::Desktop, -1, 3) == Preset::Ultra);
		EXPECT(ResolveAutoPreset(Platform::Desktop, 0, 3)  == Preset::Low);
		EXPECT(ResolveAutoPreset(Platform::IOS, -1, 3)     == Preset::Medium);
		EXPECT(ResolveAutoPreset(Platform::Android, 2, 0)  == Preset::High);

		// Auto with benchmarked High keeps Preset=auto in ini while resolving to High.
		SavedState AutoState;
		AutoState.SelectedPreset = Preset::Auto;
		const Settings AutoHigh = Resolve(Platform::Desktop, AutoState, -1, 2);
		EXPECT(SettingsEqualForPlatform(Platform::Desktop, AutoHigh, PresetSettings(Platform::Desktop, Preset::High)));
		EXPECT(EffectivePreset(Platform::Desktop, AutoState, -1, 2) == Preset::Auto);
		const auto AutoKv = SerializeToIni(Platform::Desktop, AutoState, -1, 2);
		EXPECT(AutoKv.size() == 1 && AutoKv.at("Preset") == "auto");

		// Auto (High) -> Custom starts from High and stays immune if a later benchmark returns Ultra or Low.
		SavedState CustomFromHigh = SeedCustomFromActive(Platform::Desktop, AutoHigh);
		CustomFromHigh.Scenery = SceneryQuality::Minimal;
		const auto CustomKv = SerializeToIni(Platform::Desktop, CustomFromHigh, -1, 2);
		EXPECT(CustomKv.at("Preset") == "custom");
		const SavedState Reloaded = DeserializeFromIni(Platform::Desktop, CustomKv);
		const Settings AfterUltraBench = Resolve(Platform::Desktop, Reloaded, -1, 3);
		const Settings AfterLowBench   = Resolve(Platform::Desktop, Reloaded, -1, 0);
		EXPECT(AfterUltraBench.ShadowQuality == 2 && AfterUltraBench.FrameCap == 60 && AfterUltraBench.Scenery == SceneryQuality::Minimal);
		EXPECT(SettingsEqualForPlatform(Platform::Desktop, AfterUltraBench, AfterLowBench));
	}
}

int main()
{
	TestMonotonicDesktop();
	TestMonotonicPhonesAndUltraNotOffered();
	TestAutoResolution();
	TestCustomDetectionAndIniRoundTrip();
	TestUnknownAndBrokenIniValues();
	TestPcAutoToCustomStartsFromActive();
	TestSupportedFrameRatesForDisplay();
	TestBenchmarkScoreMappingAndAutoIndependence();

	std::printf("graphics_preset: %d checks, %d failures\n", GChecks, GFailures);
	return GFailures == 0 ? 0 : 1;
}
