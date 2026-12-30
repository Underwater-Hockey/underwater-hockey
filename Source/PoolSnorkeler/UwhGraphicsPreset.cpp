#include "UwhGraphicsPreset.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace UwhGraphics
{
	namespace
	{
		std::string TrimLower(const std::string& In)
		{
			std::size_t Begin = 0;
			while (Begin < In.size() && std::isspace(static_cast<unsigned char>(In[Begin]))) { ++Begin; }
			std::size_t End = In.size();
			while (End > Begin && std::isspace(static_cast<unsigned char>(In[End - 1]))) { --End; }
			std::string Out;
			Out.reserve(End - Begin);
			for (std::size_t I = Begin; I < End; ++I)
			{
				Out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(In[I]))));
			}
			return Out;
		}

		bool ParseIntStrict(const std::string& Text, int& OutValue)
		{
			const std::string Clean = TrimLower(Text);
			if (Clean.empty()) { return false; }
			char* EndPtr = nullptr;
			const long Parsed = std::strtol(Clean.c_str(), &EndPtr, 10);
			if (EndPtr == Clean.c_str() || *EndPtr != '\0') { return false; }
			OutValue = static_cast<int>(Parsed);
			return true;
		}

		bool ParseFloatStrict(const std::string& Text, float& OutValue)
		{
			const std::string Clean = TrimLower(Text);
			if (Clean.empty()) { return false; }
			char* EndPtr = nullptr;
			const double Parsed = std::strtod(Clean.c_str(), &EndPtr);
			if (EndPtr == Clean.c_str() || *EndPtr != '\0' || !std::isfinite(Parsed)) { return false; }
			OutValue = static_cast<float>(Parsed);
			return true;
		}

		bool ParseBoolStrict(const std::string& Text, bool& OutValue)
		{
			const std::string Clean = TrimLower(Text);
			if (Clean == "1" || Clean == "true" || Clean == "on" || Clean == "yes")
			{
				OutValue = true;
				return true;
			}
			if (Clean == "0" || Clean == "false" || Clean == "off" || Clean == "no")
			{
				OutValue = false;
				return true;
			}
			return false;
		}

		int ClampInt(int Value, int Lo, int Hi)
		{
			return Value < Lo ? Lo : (Value > Hi ? Hi : Value);
		}

		float ClampFloat(float Value, float Lo, float Hi)
		{
			return Value < Lo ? Lo : (Value > Hi ? Hi : Value);
		}

		bool NearlyEqual(float A, float B, float Eps = 1e-3f)
		{
			return std::fabs(A - B) <= Eps;
		}

		int SanitizeLightShaftSamples(int Raw)
		{
			if (Raw <= 0) { return 0; }
			if (Raw <= 8) { return 8; }
			return 16;
		}

		std::string FormatFloat(float Value)
		{
			char Buf[32];
			std::snprintf(Buf, sizeof(Buf), "%.2f", static_cast<double>(Value));
			std::string Str(Buf);
			while (Str.size() > 1 && Str.back() == '0' && Str.find('.') != std::string::npos)
			{
				Str.pop_back();
			}
			if (!Str.empty() && Str.back() == '.')
			{
				Str.pop_back();
			}
			return Str;
		}

		Preset BasePresetForSaved(Platform Plat, const SavedState& Saved, int DefaultQualityCvar, int AutoBenchmarkQuality)
		{
			if (Saved.SelectedPreset == Preset::Auto)
			{
				return ResolveAutoPreset(Plat, DefaultQualityCvar, AutoBenchmarkQuality);
			}
			if (Saved.SelectedPreset == Preset::Custom)
			{
				// Custom overrides are always relative to the fixed platform base so re-running
				// the PC benchmark never silently shifts a player's saved Custom toggles.
				return ResolveAutoPreset(Plat, DefaultQualityCvar, -1);
			}
			if (IsPhone(Plat) && Saved.SelectedPreset == Preset::Ultra)
			{
				return Preset::High;
			}
			return Saved.SelectedPreset;
		}
	}

	void SavedState::ClearOverrides()
	{
		RenderScale.reset();
		FrameCap.reset();
		ShadowQuality.reset();
		GlobalIlluminationQuality.reset();
		ReflectionQuality.reset();
		PostProcessQuality.reset();
		AntiAliasingQuality.reset();
		VolumetricFog.reset();
		Water.reset();
		LightShaftSamples.reset();
		CausticLightFunction.reset();
		PawnDetailMultiplier.reset();
		Scenery.reset();
	}

	bool SavedState::HasAnyOverride() const
	{
		return RenderScale.has_value()
			|| FrameCap.has_value()
			|| ShadowQuality.has_value()
			|| GlobalIlluminationQuality.has_value()
			|| ReflectionQuality.has_value()
			|| PostProcessQuality.has_value()
			|| AntiAliasingQuality.has_value()
			|| VolumetricFog.has_value()
			|| Water.has_value()
			|| LightShaftSamples.has_value()
			|| CausticLightFunction.has_value()
			|| PawnDetailMultiplier.has_value()
			|| Scenery.has_value();
	}

	bool IsPresetOffered(Platform Plat, Preset P)
	{
		switch (P)
		{
		case Preset::Low:
		case Preset::Medium:
		case Preset::High:
		case Preset::Auto:
			return true;
		case Preset::Ultra:
			return !IsPhone(Plat);
		case Preset::Custom:
			return true;
		}
		return false;
	}

	bool IsValidBenchmarkScore(float GpuScore)
	{
		return std::isfinite(GpuScore) && GpuScore > 0.0f;
	}

	Preset PresetFromBenchmarkScore(float GpuScore)
	{
		if (!IsValidBenchmarkScore(GpuScore))
		{
			return Preset::High;
		}
		if (GpuScore < BenchmarkThresholdMedium) { return Preset::Low; }
		if (GpuScore < BenchmarkThresholdHigh)   { return Preset::Medium; }
		if (GpuScore < BenchmarkThresholdUltra)  { return Preset::High; }
		return Preset::Ultra;
	}

	Preset ResolveAutoPreset(Platform Plat, int DefaultQualityCvar, int AutoBenchmarkQuality)
	{
		if (IsPhone(Plat))
		{
			if (DefaultQualityCvar < 0) { return Preset::Medium; }
			const int Clamped = ClampInt(DefaultQualityCvar, 0, 2);
			return static_cast<Preset>(Clamped);
		}
		if (DefaultQualityCvar >= 0)
		{
			const int Clamped = ClampInt(DefaultQualityCvar, 0, 3);
			return static_cast<Preset>(Clamped);
		}
		if (AutoBenchmarkQuality >= 0)
		{
			const int Clamped = ClampInt(AutoBenchmarkQuality, 0, 3);
			return static_cast<Preset>(Clamped);
		}
		// On PC with no DefaultQuality override or benchmark result (e.g. Editor / PIE), match main (Ultra).
		return Preset::Ultra;
	}

	Settings PresetSettings(Platform Plat, Preset ConcretePreset)
	{
		if (ConcretePreset == Preset::Auto || ConcretePreset == Preset::Custom)
		{
			ConcretePreset = ResolveAutoPreset(Plat, -1);
		}
		if (IsPhone(Plat) && ConcretePreset == Preset::Ultra)
		{
			ConcretePreset = Preset::High;
		}

		Settings S;
		if (!IsPhone(Plat))
		{
			// Desktop (PC) columns.
			S.MobileContentScaleFactor = 0.0f;
			S.ViewDistanceQuality = -1;
			S.TextureQuality      = -1;
			S.EffectsQuality      = -1;
			S.FoliageQuality      = -1;
			S.ShadingQuality      = -1;

			switch (ConcretePreset)
			{
			case Preset::Low:
				S.ScreenPercentage          = 67.0f;
				S.FrameCap                  = 30;
				S.ShadowQuality             = 0;
				S.GlobalIlluminationQuality = 0;
				S.ReflectionQuality         = 0;
				S.PostProcessQuality        = 1;
				S.AntiAliasingQuality       = 0;
				S.VolumetricFog             = false;
				S.Water                     = WaterQuality::Simple;
				S.LightShaftSamples         = 0;
				S.CausticLightFunction      = false;
				S.PawnDetailMultiplier      = 0.5f;
				S.Scenery                   = SceneryQuality::Minimal;
				break;
			case Preset::Medium:
				S.ScreenPercentage          = 83.0f;
				S.FrameCap                  = 60;
				S.ShadowQuality             = 1;
				S.GlobalIlluminationQuality = 1;
				S.ReflectionQuality         = 1;
				S.PostProcessQuality        = 1;
				S.AntiAliasingQuality       = 1;
				S.VolumetricFog             = false;
				S.Water                     = WaterQuality::Full;
				S.LightShaftSamples         = 8;
				S.CausticLightFunction      = true;
				S.PawnDetailMultiplier      = 0.75f;
				S.Scenery                   = SceneryQuality::Full;
				break;
			case Preset::High:
				S.ScreenPercentage          = 100.0f;
				S.FrameCap                  = 60;
				S.ShadowQuality             = 2;
				S.GlobalIlluminationQuality = 2;
				S.ReflectionQuality         = 2;
				S.PostProcessQuality        = 2;
				S.AntiAliasingQuality       = 2;
				S.VolumetricFog             = true;
				S.Water                     = WaterQuality::Full;
				S.LightShaftSamples         = 16;
				S.CausticLightFunction      = true;
				S.PawnDetailMultiplier      = 1.0f;
				S.Scenery                   = SceneryQuality::Full;
				break;
			case Preset::Ultra:
			default:
				S.ScreenPercentage          = 100.0f;
				S.FrameCap                  = 0;
				S.ShadowQuality             = 3;
				S.GlobalIlluminationQuality = 3;
				S.ReflectionQuality         = 3;
				S.PostProcessQuality        = 3;
				S.AntiAliasingQuality       = 3;
				S.VolumetricFog             = true;
				S.Water                     = WaterQuality::Full;
				S.LightShaftSamples         = 16;
				S.CausticLightFunction      = true;
				S.PawnDetailMultiplier      = 1.5f;
				S.Scenery                   = SceneryQuality::Full;
				break;
			}
			return S;
		}

		// Phone (iOS & Android) columns.
		S.ScreenPercentage          = 100.0f;
		S.GlobalIlluminationQuality = 0;
		S.ReflectionQuality         = 0;
		S.ViewDistanceQuality       = 2;
		S.TextureQuality            = 2;
		S.FoliageQuality            = 0;
		S.VolumetricFog             = false;
		S.LightShaftSamples         = 0;
		S.CausticLightFunction      = false;

		switch (ConcretePreset)
		{
		case Preset::Low:
			S.MobileContentScaleFactor = 1.0f;
			S.FrameCap                 = 30;
			S.ShadowQuality            = 0;
			S.PostProcessQuality       = 1;
			S.AntiAliasingQuality      = 0;
			S.EffectsQuality           = 1;
			S.ShadingQuality           = 1;
			S.Water                    = WaterQuality::Simple;
			S.PawnDetailMultiplier     = 0.5f;
			S.Scenery                  = SceneryQuality::Minimal;
			break;
		case Preset::Medium:
			S.MobileContentScaleFactor = 1.5f;
			S.FrameCap                 = 60;
			S.ShadowQuality            = 1;
			S.PostProcessQuality       = 1;
			S.AntiAliasingQuality      = 1;
			S.EffectsQuality           = 1;
			S.ShadingQuality           = 1;
			S.Water                    = WaterQuality::Simple;
			S.PawnDetailMultiplier     = 0.75f;
			S.Scenery                  = SceneryQuality::Full;
			break;
		case Preset::High:
		default:
			S.MobileContentScaleFactor = (Plat == Platform::IOS) ? 2.0f : 0.0f;
			S.FrameCap                 = 60;
			S.ShadowQuality            = 2;
			S.PostProcessQuality       = 2;
			S.AntiAliasingQuality      = 2;
			S.EffectsQuality           = 2;
			S.ShadingQuality           = 2;
			S.Water                    = WaterQuality::Full;
			S.PawnDetailMultiplier     = 1.0f;
			S.Scenery                  = SceneryQuality::Full;
			break;
		}
		return S;
	}

	float SanitizeRenderScale(Platform Plat, float RawValue)
	{
		if (!std::isfinite(RawValue))
		{
			return IsPhone(Plat) ? 1.5f : 100.0f;
		}
		if (IsPhone(Plat))
		{
			if (RawValue <= 0.0f) { return 0.0f; } // 0 = native backing resolution
			return ClampFloat(RawValue, 0.5f, 3.0f);
		}
		// Desktop: accept fraction (0.5..1.0 -> 50..100%) or percentage (50..100).
		const float Pct = (RawValue > 0.0f && RawValue <= 2.0f) ? (RawValue * 100.0f) : RawValue;
		return ClampFloat(Pct, 50.0f, 100.0f);
	}

	int SanitizeFrameCap(int RawFps)
	{
		if (RawFps <= 0) { return 0; }
		return ClampInt(RawFps, 15, 240);
	}

	std::vector<int> SupportedFrameRatesForDisplay(Platform Plat, int DisplayMaxHz)
	{
		const int MaxHz = (DisplayMaxHz >= 30) ? DisplayMaxHz : 60;
		std::vector<int> Rates;
		Rates.push_back(30);
		if (MaxHz >= 60)  { Rates.push_back(60); }
		if (MaxHz >= 90)  { Rates.push_back(90); }
		if (MaxHz >= 120) { Rates.push_back(120); }
		if (!IsPhone(Plat))
		{
			// 0 = display rate / uncapped (PC Ultra default).
			Rates.push_back(0);
		}
		return Rates;
	}

	SavedState SeedCustomFromActive(Platform Plat, const Settings& ActiveNow)
	{
		SavedState State;
		State.SelectedPreset = Preset::Custom;
		const int MaxGroup = IsPhone(Plat) ? 2 : 3;

		if (IsPhone(Plat))
		{
			State.RenderScale = SanitizeRenderScale(Plat, ActiveNow.MobileContentScaleFactor);
		}
		else
		{
			State.RenderScale               = SanitizeRenderScale(Plat, ActiveNow.ScreenPercentage);
			State.GlobalIlluminationQuality = ClampInt(ActiveNow.GlobalIlluminationQuality, 0, 3);
			State.ReflectionQuality         = ClampInt(ActiveNow.ReflectionQuality, 0, 3);
			State.VolumetricFog             = ActiveNow.VolumetricFog;
			State.LightShaftSamples         = SanitizeLightShaftSamples(ActiveNow.LightShaftSamples);
			State.CausticLightFunction      = ActiveNow.CausticLightFunction;
		}

		State.FrameCap             = SanitizeFrameCap(ActiveNow.FrameCap);
		State.ShadowQuality        = ClampInt(ActiveNow.ShadowQuality, 0, MaxGroup);
		State.PostProcessQuality   = ClampInt(ActiveNow.PostProcessQuality, 1, MaxGroup);
		State.AntiAliasingQuality  = ClampInt(ActiveNow.AntiAliasingQuality, 0, MaxGroup);
		State.Water                = ActiveNow.Water;
		State.PawnDetailMultiplier = std::isfinite(ActiveNow.PawnDetailMultiplier)
			? ClampFloat(ActiveNow.PawnDetailMultiplier, 0.25f, 2.0f)
			: 1.0f;
		State.Scenery              = ActiveNow.Scenery;
		return State;
	}

	Settings Resolve(Platform Plat, const SavedState& Saved, int DefaultQualityCvar, int AutoBenchmarkQuality)
	{
		const Preset Base = BasePresetForSaved(Plat, Saved, DefaultQualityCvar, AutoBenchmarkQuality);
		Settings S = PresetSettings(Plat, Base);

		if (Saved.RenderScale.has_value())
		{
			if (IsPhone(Plat))
			{
				S.MobileContentScaleFactor = SanitizeRenderScale(Plat, *Saved.RenderScale);
			}
			else
			{
				S.ScreenPercentage = SanitizeRenderScale(Plat, *Saved.RenderScale);
			}
		}
		if (Saved.FrameCap.has_value())
		{
			S.FrameCap = SanitizeFrameCap(*Saved.FrameCap);
		}
		if (Saved.ShadowQuality.has_value())
		{
			S.ShadowQuality = ClampInt(*Saved.ShadowQuality, 0, IsPhone(Plat) ? 2 : 3);
		}
		if (Saved.PostProcessQuality.has_value())
		{
			// Never below 1: underwater tint stops reading at 0.
			S.PostProcessQuality = ClampInt(*Saved.PostProcessQuality, 1, IsPhone(Plat) ? 2 : 3);
		}
		if (Saved.AntiAliasingQuality.has_value())
		{
			S.AntiAliasingQuality = ClampInt(*Saved.AntiAliasingQuality, 0, IsPhone(Plat) ? 2 : 3);
		}
		if (Saved.Water.has_value())
		{
			S.Water = *Saved.Water;
		}
		if (Saved.PawnDetailMultiplier.has_value() && std::isfinite(*Saved.PawnDetailMultiplier))
		{
			S.PawnDetailMultiplier = ClampFloat(*Saved.PawnDetailMultiplier, 0.25f, 2.0f);
		}
		if (Saved.Scenery.has_value())
		{
			S.Scenery = *Saved.Scenery;
		}

		if (!IsPhone(Plat))
		{
			if (Saved.GlobalIlluminationQuality.has_value())
			{
				S.GlobalIlluminationQuality = ClampInt(*Saved.GlobalIlluminationQuality, 0, 3);
			}
			if (Saved.ReflectionQuality.has_value())
			{
				S.ReflectionQuality = ClampInt(*Saved.ReflectionQuality, 0, 3);
			}
			if (Saved.VolumetricFog.has_value())
			{
				S.VolumetricFog = *Saved.VolumetricFog;
			}
			if (Saved.LightShaftSamples.has_value())
			{
				S.LightShaftSamples = SanitizeLightShaftSamples(*Saved.LightShaftSamples);
			}
			if (Saved.CausticLightFunction.has_value())
			{
				S.CausticLightFunction = *Saved.CausticLightFunction;
			}
		}

		return S;
	}

	bool SettingsEqualForPlatform(Platform Plat, const Settings& A, const Settings& B)
	{
		if (IsPhone(Plat))
		{
			if (!NearlyEqual(A.MobileContentScaleFactor, B.MobileContentScaleFactor)) { return false; }
		}
		else
		{
			if (!NearlyEqual(A.ScreenPercentage, B.ScreenPercentage, 0.05f)) { return false; }
			if (A.GlobalIlluminationQuality != B.GlobalIlluminationQuality) { return false; }
			if (A.ReflectionQuality != B.ReflectionQuality) { return false; }
			if (A.VolumetricFog != B.VolumetricFog) { return false; }
			if (A.LightShaftSamples != B.LightShaftSamples) { return false; }
			if (A.CausticLightFunction != B.CausticLightFunction) { return false; }
		}

		return A.FrameCap == B.FrameCap
			&& A.ShadowQuality == B.ShadowQuality
			&& A.PostProcessQuality == B.PostProcessQuality
			&& A.AntiAliasingQuality == B.AntiAliasingQuality
			&& A.Water == B.Water
			&& NearlyEqual(A.PawnDetailMultiplier, B.PawnDetailMultiplier)
			&& A.Scenery == B.Scenery;
	}

	Preset EffectivePreset(Platform Plat, const SavedState& Saved, int DefaultQualityCvar, int AutoBenchmarkQuality)
	{
		const Preset Base = BasePresetForSaved(Plat, Saved, DefaultQualityCvar, AutoBenchmarkQuality);
		const Settings BaseSettings = PresetSettings(Plat, Base);
		const Settings Resolved = Resolve(Plat, Saved, DefaultQualityCvar, AutoBenchmarkQuality);
		if (!SettingsEqualForPlatform(Plat, Resolved, BaseSettings))
		{
			return Preset::Custom;
		}
		if (Saved.SelectedPreset == Preset::Auto)
		{
			return Preset::Auto;
		}
		return Base;
	}

	std::map<std::string, std::string> SerializeToIni(Platform Plat, const SavedState& Saved, int DefaultQualityCvar, int AutoBenchmarkQuality)
	{
		const Settings Resolved = Resolve(Plat, Saved, DefaultQualityCvar, AutoBenchmarkQuality);
		const Preset Effective = EffectivePreset(Plat, Saved, DefaultQualityCvar, AutoBenchmarkQuality);
		// When Effective is Custom, Preset=custom is written and reloads against the fixed platform base
		// (ignoring AutoBenchmarkQuality), so diff against that fixed base to guarantee a lossless round trip
		// that never shifts if a later benchmark produces a different score.
		const Preset DiffBase = (Effective == Preset::Custom)
			? ResolveAutoPreset(Plat, DefaultQualityCvar, -1)
			: BasePresetForSaved(Plat, Saved, DefaultQualityCvar, AutoBenchmarkQuality);
		const Settings BaseSettings = PresetSettings(Plat, DiffBase);

		std::map<std::string, std::string> Out;
		Out["Preset"] = PresetToken(Effective);

		if (IsPhone(Plat))
		{
			if (!NearlyEqual(Resolved.MobileContentScaleFactor, BaseSettings.MobileContentScaleFactor))
			{
				Out["RenderScale"] = FormatFloat(Resolved.MobileContentScaleFactor);
			}
		}
		else
		{
			if (!NearlyEqual(Resolved.ScreenPercentage, BaseSettings.ScreenPercentage, 0.05f))
			{
				Out["RenderScale"] = FormatFloat(Resolved.ScreenPercentage);
			}
			if (Resolved.GlobalIlluminationQuality != BaseSettings.GlobalIlluminationQuality)
			{
				Out["GlobalIlluminationQuality"] = std::to_string(Resolved.GlobalIlluminationQuality);
			}
			if (Resolved.ReflectionQuality != BaseSettings.ReflectionQuality)
			{
				Out["ReflectionQuality"] = std::to_string(Resolved.ReflectionQuality);
			}
			if (Resolved.VolumetricFog != BaseSettings.VolumetricFog)
			{
				Out["VolumetricFog"] = Resolved.VolumetricFog ? "true" : "false";
			}
			if (Resolved.LightShaftSamples != BaseSettings.LightShaftSamples)
			{
				Out["LightShaftSamples"] = std::to_string(Resolved.LightShaftSamples);
			}
			if (Resolved.CausticLightFunction != BaseSettings.CausticLightFunction)
			{
				Out["CausticLightFunction"] = Resolved.CausticLightFunction ? "true" : "false";
			}
		}

		if (Resolved.FrameCap != BaseSettings.FrameCap)
		{
			Out["FrameCap"] = std::to_string(Resolved.FrameCap);
		}
		if (Resolved.ShadowQuality != BaseSettings.ShadowQuality)
		{
			Out["ShadowQuality"] = std::to_string(Resolved.ShadowQuality);
		}
		if (Resolved.PostProcessQuality != BaseSettings.PostProcessQuality)
		{
			Out["PostProcessQuality"] = std::to_string(Resolved.PostProcessQuality);
		}
		if (Resolved.AntiAliasingQuality != BaseSettings.AntiAliasingQuality)
		{
			Out["AntiAliasingQuality"] = std::to_string(Resolved.AntiAliasingQuality);
		}
		if (Resolved.Water != BaseSettings.Water)
		{
			Out["Water"] = WaterToken(Resolved.Water);
		}
		if (!NearlyEqual(Resolved.PawnDetailMultiplier, BaseSettings.PawnDetailMultiplier))
		{
			Out["PawnDetailMultiplier"] = FormatFloat(Resolved.PawnDetailMultiplier);
		}
		if (Resolved.Scenery != BaseSettings.Scenery)
		{
			Out["Scenery"] = SceneryToken(Resolved.Scenery);
		}

		return Out;
	}

	SavedState DeserializeFromIni(Platform Plat, const std::map<std::string, std::string>& Kv)
	{
		SavedState State;
		auto Find = [&](const char* Key) -> const std::string*
		{
			auto It = Kv.find(Key);
			return (It != Kv.end()) ? &It->second : nullptr;
		};

		if (const std::string* Val = Find("Preset"))
		{
			Preset Parsed = Preset::Auto;
			if (ParsePresetToken(*Val, Parsed))
			{
				if (IsPhone(Plat) && Parsed == Preset::Ultra) { Parsed = Preset::High; }
				State.SelectedPreset = Parsed;
			}
		}

		if (const std::string* Val = Find("RenderScale"))
		{
			float F = 0.0f;
			if (ParseFloatStrict(*Val, F))
			{
				State.RenderScale = SanitizeRenderScale(Plat, F);
			}
		}
		if (const std::string* Val = Find("FrameCap"))
		{
			int I = 0;
			if (ParseIntStrict(*Val, I))
			{
				State.FrameCap = SanitizeFrameCap(I);
			}
		}
		if (const std::string* Val = Find("ShadowQuality"))
		{
			int I = 0;
			if (ParseIntStrict(*Val, I))
			{
				State.ShadowQuality = ClampInt(I, 0, IsPhone(Plat) ? 2 : 3);
			}
		}
		if (const std::string* Val = Find("GlobalIlluminationQuality"))
		{
			int I = 0;
			if (!IsPhone(Plat) && ParseIntStrict(*Val, I))
			{
				State.GlobalIlluminationQuality = ClampInt(I, 0, 3);
			}
		}
		if (const std::string* Val = Find("ReflectionQuality"))
		{
			int I = 0;
			if (!IsPhone(Plat) && ParseIntStrict(*Val, I))
			{
				State.ReflectionQuality = ClampInt(I, 0, 3);
			}
		}
		if (const std::string* Val = Find("PostProcessQuality"))
		{
			int I = 0;
			if (ParseIntStrict(*Val, I))
			{
				State.PostProcessQuality = ClampInt(I, 1, IsPhone(Plat) ? 2 : 3);
			}
		}
		if (const std::string* Val = Find("AntiAliasingQuality"))
		{
			int I = 0;
			if (ParseIntStrict(*Val, I))
			{
				State.AntiAliasingQuality = ClampInt(I, 0, IsPhone(Plat) ? 2 : 3);
			}
		}
		if (const std::string* Val = Find("VolumetricFog"))
		{
			bool B = false;
			if (!IsPhone(Plat) && ParseBoolStrict(*Val, B))
			{
				State.VolumetricFog = B;
			}
		}
		if (const std::string* Val = Find("Water"))
		{
			WaterQuality W = WaterQuality::Full;
			if (ParseWaterToken(*Val, W))
			{
				State.Water = W;
			}
		}
		if (const std::string* Val = Find("LightShaftSamples"))
		{
			int I = 0;
			if (!IsPhone(Plat) && ParseIntStrict(*Val, I))
			{
				State.LightShaftSamples = SanitizeLightShaftSamples(I);
			}
		}
		if (const std::string* Val = Find("CausticLightFunction"))
		{
			bool B = false;
			if (!IsPhone(Plat) && ParseBoolStrict(*Val, B))
			{
				State.CausticLightFunction = B;
			}
		}
		if (const std::string* Val = Find("PawnDetailMultiplier"))
		{
			float F = 1.0f;
			if (ParseFloatStrict(*Val, F))
			{
				State.PawnDetailMultiplier = ClampFloat(F, 0.25f, 2.0f);
			}
		}
		if (const std::string* Val = Find("Scenery"))
		{
			SceneryQuality Sc = SceneryQuality::Full;
			if (ParseSceneryToken(*Val, Sc))
			{
				State.Scenery = Sc;
			}
		}

		return State;
	}

	const std::vector<std::string>& AllIniKeys()
	{
		static const std::vector<std::string> Keys = {
			"Preset",
			"RenderScale",
			"FrameCap",
			"ShadowQuality",
			"GlobalIlluminationQuality",
			"ReflectionQuality",
			"PostProcessQuality",
			"AntiAliasingQuality",
			"VolumetricFog",
			"Water",
			"LightShaftSamples",
			"CausticLightFunction",
			"PawnDetailMultiplier",
			"Scenery",
		};
		return Keys;
	}

	const char* PresetToken(Preset P)
	{
		switch (P)
		{
		case Preset::Low:    return "low";
		case Preset::Medium: return "medium";
		case Preset::High:   return "high";
		case Preset::Ultra:  return "ultra";
		case Preset::Auto:   return "auto";
		case Preset::Custom: return "custom";
		}
		return "auto";
	}

	bool ParsePresetToken(const std::string& Text, Preset& OutPreset)
	{
		const std::string Clean = TrimLower(Text);
		if (Clean == "low" || Clean == "0")    { OutPreset = Preset::Low;    return true; }
		if (Clean == "medium" || Clean == "med" || Clean == "1") { OutPreset = Preset::Medium; return true; }
		if (Clean == "high" || Clean == "2")   { OutPreset = Preset::High;   return true; }
		if (Clean == "ultra" || Clean == "3")  { OutPreset = Preset::Ultra;  return true; }
		if (Clean == "auto")                   { OutPreset = Preset::Auto;   return true; }
		if (Clean == "custom")                 { OutPreset = Preset::Custom; return true; }
		return false;
	}

	const char* WaterToken(WaterQuality W)
	{
		return (W == WaterQuality::Simple) ? "simple" : "full";
	}

	bool ParseWaterToken(const std::string& Text, WaterQuality& OutWater)
	{
		const std::string Clean = TrimLower(Text);
		if (Clean == "simple" || Clean == "0") { OutWater = WaterQuality::Simple; return true; }
		if (Clean == "full" || Clean == "1")   { OutWater = WaterQuality::Full;   return true; }
		return false;
	}

	const char* SceneryToken(SceneryQuality S)
	{
		return (S == SceneryQuality::Minimal) ? "minimal" : "full";
	}

	bool ParseSceneryToken(const std::string& Text, SceneryQuality& OutScenery)
	{
		const std::string Clean = TrimLower(Text);
		if (Clean == "minimal" || Clean == "min" || Clean == "0") { OutScenery = SceneryQuality::Minimal; return true; }
		if (Clean == "full" || Clean == "1")                      { OutScenery = SceneryQuality::Full;    return true; }
		return false;
	}
}
