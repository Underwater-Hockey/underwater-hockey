#include "SnorkelerGraphicsSettings.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerRefTable.h"
#include "SnorkelerVenue.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"

// Default quality preset set by Config/IOS/IOSDeviceProfiles.ini and Config/Android/AndroidDeviceProfiles.ini.
// -1 = unset (Desktop Auto resolves to Ultra to match main; Phone Auto resolves to Medium).
static TAutoConsoleVariable<int32> CVarSnorkelerDefaultQuality(
	TEXT("snorkeler.DefaultQuality"),
	-1,
	TEXT("Default graphics quality preset for Auto (0=Low, 1=Medium, 2=High, 3=Ultra PC-only, -1=platform default). Set by device profiles."),
	ECVF_Default);

namespace
{
	// Distinctive prefix: UBT unity-builds the module into one translation unit.
	const TCHAR* const SnkGraphicsConfigSection = TEXT("/Script/PoolSnorkeler.SnorkelerGraphicsSettings");

	// ECVF_SetByGameOverride (0x09000000) outranks ECVF_SetByDeviceProfile (0x07),
	// ECVF_SetBySystemSettingsIni (0x05) and ECVF_SetByScalability (0x02), while remaining below
	// ECVF_SetByCommandline (0x0D) and ECVF_SetByConsole (0x10) so console users can still override by hand.
	constexpr EConsoleVariableFlags SnkGraphicsSetByFlags = ECVF_SetByGameOverride;

	UwhGraphics::SavedState GSnkGraphicsSaved;
	bool GSnkGraphicsLoaded = false;
	UwhGraphics::Platform GSnkGraphicsLoadedPlatform = UwhGraphics::Platform::Desktop;
	float GSnkActivePawnDetailMultiplier = 1.0f;
	bool GSnkActiveSceneryMinimal = false;

	struct FSnkHiddenCompRecord
	{
		TWeakObjectPtr<UPrimitiveComponent> Component;
		ECollisionEnabled::Type PrevCollision = ECollisionEnabled::NoCollision;
	};

	struct FSnkHiddenOfficialRecord
	{
		TWeakObjectPtr<ASnorkelerCharacter> Official;
		bool bPrevTickEnabled = true;
	};

	struct FSnkWorldGraphicsState
	{
		TMap<TWeakObjectPtr<ASnorkelerVenue>, TArray<FSnkHiddenCompRecord>> HiddenVenueComps;
		TArray<FSnkHiddenOfficialRecord> HiddenOfficials;
		TWeakObjectPtr<UDirectionalLightComponent> SunLight;
		TWeakObjectPtr<UMaterialInterface> SavedCausticMaterial;
		bool bCausticMaterialCached = false;
	};

	TMap<TWeakObjectPtr<UWorld>, FSnkWorldGraphicsState> GSnkWorldGraphics;

	void PruneStaleWorlds()
	{
		for (auto It = GSnkWorldGraphics.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid())
			{
				It.RemoveCurrent();
			}
		}
	}

	FSnkWorldGraphicsState& GetWorldState(UWorld* World)
	{
		PruneStaleWorlds();
		return GSnkWorldGraphics.FindOrAdd(World);
	}

	void SetCVarInt(const TCHAR* Name, int32 Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			Var->Set(Value, SnkGraphicsSetByFlags);
		}
	}

	void SetCVarFloat(const TCHAR* Name, float Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			Var->Set(Value, SnkGraphicsSetByFlags);
		}
	}

	void LoadGraphicsOnce(UwhGraphics::Platform Plat)
	{
		if (GSnkGraphicsLoaded && GSnkGraphicsLoadedPlatform == Plat) { return; }
		GSnkGraphicsLoaded = true;
		GSnkGraphicsLoadedPlatform = Plat;
		GSnkGraphicsSaved = UwhGraphics::SavedState{};

		if (!GConfig) { return; }

		std::map<std::string, std::string> Kv;
		for (const std::string& Key : UwhGraphics::AllIniKeys())
		{
			const FString UKey = UTF8_TO_TCHAR(Key.c_str());
			FString Val;
			if (GConfig->GetString(SnkGraphicsConfigSection, *UKey, Val, GGameUserSettingsIni))
			{
				Kv[Key] = std::string(TCHAR_TO_UTF8(*Val));
			}
		}
		GSnkGraphicsSaved = UwhGraphics::DeserializeFromIni(Plat, Kv);
	}

	void SaveGraphicsToIni(UwhGraphics::Platform Plat)
	{
		if (!GConfig) { return; }
		const int32 DefaultQ = USnorkelerGraphicsSettings::GetDefaultQualityCvar();
		const std::map<std::string, std::string> Kv = UwhGraphics::SerializeToIni(Plat, GSnkGraphicsSaved, DefaultQ);

		for (const std::string& Key : UwhGraphics::AllIniKeys())
		{
			const FString UKey = UTF8_TO_TCHAR(Key.c_str());
			auto It = Kv.find(Key);
			if (It != Kv.end())
			{
				GConfig->SetString(SnkGraphicsConfigSection, *UKey, UTF8_TO_TCHAR(It->second.c_str()), GGameUserSettingsIni);
			}
			else
			{
				GConfig->RemoveKey(SnkGraphicsConfigSection, *UKey, GGameUserSettingsIni);
			}
		}
		GConfig->Flush(false, GGameUserSettingsIni);
	}

	bool IsMinimalHideableVenueComponent(const UPrimitiveComponent* Comp)
	{
		if (!Comp) { return false; }
		if (Comp->IsA<UTextRenderComponent>())
		{
			// Deck markings and outdoor changing-block sign.
			return true;
		}
		if (!Comp->IsA<UInstancedStaticMeshComponent>())
		{
			return false;
		}
		const FString Name = Comp->GetName();
		// Deck kit, outdoor trees/fence/changing block/umbrellas, indoor banners, beach showers:
		if (Name.StartsWith(TEXT("VenueKit"))) { return true; }
		// Outdoor changing-block path:
		if (Name.StartsWith(TEXT("OutdoorPath"))) { return true; }
		// Indoor spectator stand:
		if (Name.StartsWith(TEXT("IndoorStand"))) { return true; }
		// Beach palm trees and parasol canopies:
		if (Name.StartsWith(TEXT("BeachTrunks")) || Name.StartsWith(TEXT("BeachFronds")) || Name.StartsWith(TEXT("BeachCanopies")))
		{
			return true;
		}
		return false;
	}

	void ApplyCausticLightFunction(UWorld* World, bool bEnable)
	{
		if (!World) { return; }
		FSnkWorldGraphicsState& State = GetWorldState(World);

		if (!State.SunLight.IsValid())
		{
			UDirectionalLightComponent* BestSun = nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (!IsValid(Actor)) { continue; }
				TInlineComponentArray<UDirectionalLightComponent*> Lights;
				Actor->GetComponents(Lights);
				for (UDirectionalLightComponent* Dir : Lights)
				{
					if (!Dir) { continue; }
					if (!BestSun || Dir->Intensity > BestSun->Intensity)
					{
						BestSun = Dir;
					}
				}
			}
			State.SunLight = BestSun;
			State.bCausticMaterialCached = false;
			State.SavedCausticMaterial = nullptr;
		}

		UDirectionalLightComponent* Sun = State.SunLight.Get();
		if (!Sun) { return; }

		if (!State.bCausticMaterialCached)
		{
			State.SavedCausticMaterial = Sun->LightFunctionMaterial;
			State.bCausticMaterialCached = true;
		}

		if (bEnable)
		{
			if (Sun->LightFunctionMaterial != State.SavedCausticMaterial.Get())
			{
				Sun->SetLightFunctionMaterial(State.SavedCausticMaterial.Get());
			}
		}
		else
		{
			if (Sun->LightFunctionMaterial != nullptr)
			{
				Sun->SetLightFunctionMaterial(nullptr);
			}
		}
	}

	void RestoreVenueRecords(TArray<FSnkHiddenCompRecord>& Records)
	{
		for (const FSnkHiddenCompRecord& Rec : Records)
		{
			if (UPrimitiveComponent* Comp = Rec.Component.Get())
			{
				Comp->SetVisibility(true);
				Comp->SetCollisionEnabled(Rec.PrevCollision);
			}
		}
		Records.Reset();
	}

	void HideVenueScenery(ASnorkelerVenue* Venue, TArray<FSnkHiddenCompRecord>& OutRecords)
	{
		if (!IsValid(Venue)) { return; }
		TInlineComponentArray<UPrimitiveComponent*> Prims;
		Venue->GetComponents(Prims);
		for (UPrimitiveComponent* Prim : Prims)
		{
			if (!IsValid(Prim) || !IsMinimalHideableVenueComponent(Prim)) { continue; }
			if (!Prim->IsVisible()) { continue; }
			FSnkHiddenCompRecord Rec;
			Rec.Component = Prim;
			Rec.PrevCollision = Prim->GetCollisionEnabled();
			OutRecords.Add(Rec);
			Prim->SetVisibility(false);
			if (Rec.PrevCollision != ECollisionEnabled::NoCollision)
			{
				Prim->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			}
		}
	}
}

bool USnorkelerGraphicsSettings::ShouldApplyGraphics()
{
	static const bool bShouldApply = []() -> bool
	{
		if (IsRunningDedicatedServer() || !FApp::CanEverRender()) { return false; }
		FString SimSpecArg;
		if (FParse::Value(FCommandLine::Get(), TEXT("-SimSpec="), SimSpecArg)
			|| FParse::Value(FCommandLine::Get(), TEXT("SimSpec="), SimSpecArg))
		{
			return false;
		}
		return true;
	}();
	return bShouldApply;
}

UwhGraphics::Platform USnorkelerGraphicsSettings::GetCurrentPlatform(const UWorld* World)
{
#if PLATFORM_IOS
	(void)World;
	return UwhGraphics::Platform::IOS;
#elif PLATFORM_ANDROID
	(void)World;
	return UwhGraphics::Platform::Android;
#else
	if (World && World->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1)
	{
		return UwhGraphics::Platform::Android;
	}
	return UwhGraphics::Platform::Desktop;
#endif
}

int32 USnorkelerGraphicsSettings::GetDefaultQualityCvar()
{
	return CVarSnorkelerDefaultQuality.GetValueOnGameThread();
}

UwhGraphics::Preset USnorkelerGraphicsSettings::GetEffectivePreset(const UWorld* World)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	return UwhGraphics::EffectivePreset(Plat, GSnkGraphicsSaved, GetDefaultQualityCvar());
}

UwhGraphics::Settings USnorkelerGraphicsSettings::GetResolvedSettings(const UWorld* World)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	return UwhGraphics::Resolve(Plat, GSnkGraphicsSaved, GetDefaultQualityCvar());
}

float USnorkelerGraphicsSettings::GetActivePawnDetailMultiplier()
{
	if (!ShouldApplyGraphics()) { return 1.0f; }
	return GSnkActivePawnDetailMultiplier;
}

bool USnorkelerGraphicsSettings::IsSceneryMinimal()
{
	if (!ShouldApplyGraphics()) { return false; }
	return GSnkActiveSceneryMinimal;
}

void USnorkelerGraphicsSettings::Apply(UWorld* World)
{
	if (!ShouldApplyGraphics()) { return; }

	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	const int32 DefaultQ = GetDefaultQualityCvar();
	const UwhGraphics::Settings S = UwhGraphics::Resolve(Plat, GSnkGraphicsSaved, DefaultQ);
	const UwhGraphics::Preset Eff = UwhGraphics::EffectivePreset(Plat, GSnkGraphicsSaved, DefaultQ);

	if (UwhGraphics::IsPhone(Plat))
	{
		SetCVarFloat(TEXT("r.MobileContentScaleFactor"), S.MobileContentScaleFactor);
		SetCVarFloat(TEXT("r.ScreenPercentage"), 100.f);
		SetCVarInt(TEXT("sg.GlobalIlluminationQuality"), 0);
		SetCVarInt(TEXT("sg.ReflectionQuality"), 0);
		if (S.ViewDistanceQuality >= 0) { SetCVarInt(TEXT("sg.ViewDistanceQuality"), S.ViewDistanceQuality); }
		if (S.TextureQuality >= 0)      { SetCVarInt(TEXT("sg.TextureQuality"), S.TextureQuality); }
		if (S.EffectsQuality >= 0)      { SetCVarInt(TEXT("sg.EffectsQuality"), S.EffectsQuality); }
		if (S.FoliageQuality >= 0)      { SetCVarInt(TEXT("sg.FoliageQuality"), S.FoliageQuality); }
		if (S.ShadingQuality >= 0)      { SetCVarInt(TEXT("sg.ShadingQuality"), S.ShadingQuality); }
	}
	else
	{
		SetCVarFloat(TEXT("r.ScreenPercentage"), S.ScreenPercentage);
		SetCVarInt(TEXT("sg.GlobalIlluminationQuality"), S.GlobalIlluminationQuality);
		SetCVarInt(TEXT("sg.ReflectionQuality"), S.ReflectionQuality);
		SetCVarInt(TEXT("r.VolumetricFog"), S.VolumetricFog ? 1 : 0);
		ApplyCausticLightFunction(World, S.CausticLightFunction);
	}

	SetCVarFloat(TEXT("t.MaxFPS"), static_cast<float>(S.FrameCap));
	SetCVarInt(TEXT("sg.ShadowQuality"), S.ShadowQuality);
	// Hard floor at 1: PostProcessQuality 0 disables enough of the post chain that PP_Underwater breaks.
	SetCVarInt(TEXT("sg.PostProcessQuality"), FMath::Max(1, S.PostProcessQuality));
	SetCVarInt(TEXT("sg.AntiAliasingQuality"), S.AntiAliasingQuality);

	GSnkActivePawnDetailMultiplier = S.PawnDetailMultiplier;
	GSnkActiveSceneryMinimal = (S.Scenery == UwhGraphics::SceneryQuality::Minimal);

	ApplySceneryToWorld(World, false);

	UE_LOG(LogSnorkeler, Log,
		TEXT("[Graphics] applied preset=%hs (plat=%d defaultQ=%d) scale=%.2f sp=%.0f%% fps=%d shadow=%d gi=%d refl=%d pp=%d aa=%d volfog=%d water=%hs shafts=%d caustic=%d detail=%.2fx scenery=%hs"),
		UwhGraphics::PresetToken(Eff),
		static_cast<int32>(Plat),
		DefaultQ,
		S.MobileContentScaleFactor,
		S.ScreenPercentage,
		S.FrameCap,
		S.ShadowQuality,
		S.GlobalIlluminationQuality,
		S.ReflectionQuality,
		FMath::Max(1, S.PostProcessQuality),
		S.AntiAliasingQuality,
		S.VolumetricFog ? 1 : 0,
		UwhGraphics::WaterToken(S.Water),
		S.LightShaftSamples,
		S.CausticLightFunction ? 1 : 0,
		S.PawnDetailMultiplier,
		UwhGraphics::SceneryToken(S.Scenery));
}

void USnorkelerGraphicsSettings::SetPreset(UWorld* World, UwhGraphics::Preset NewPreset, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);

	if (UwhGraphics::IsPhone(Plat) && NewPreset == UwhGraphics::Preset::Ultra)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Graphics] 'ultra' is not offered on phones; using 'high'"));
		NewPreset = UwhGraphics::Preset::High;
	}
	if (NewPreset == UwhGraphics::Preset::Custom)
	{
		NewPreset = UwhGraphics::Preset::Auto;
	}

	GSnkGraphicsSaved.SelectedPreset = NewPreset;
	GSnkGraphicsSaved.ClearOverrides();

	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetRenderScale(UWorld* World, float RawScale, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);

	GSnkGraphicsSaved.RenderScale = UwhGraphics::SanitizeRenderScale(Plat, RawScale);

	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetFrameCap(UWorld* World, int32 RawFps, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);

	GSnkGraphicsSaved.FrameCap = UwhGraphics::SanitizeFrameCap(RawFps);

	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::ApplySceneryToWorld(UWorld* World, bool bVenueJustReset)
{
	if (!World || !ShouldApplyGraphics()) { return; }

	FSnkWorldGraphicsState& State = GetWorldState(World);

	if (!GSnkActiveSceneryMinimal)
	{
		// Restore all previously hidden venue components and table officials.
		for (auto& Pair : State.HiddenVenueComps)
		{
			RestoreVenueRecords(Pair.Value);
		}
		State.HiddenVenueComps.Reset();

		for (const FSnkHiddenOfficialRecord& Rec : State.HiddenOfficials)
		{
			if (ASnorkelerCharacter* Official = Rec.Official.Get())
			{
				Official->SetActorHiddenInGame(false);
				Official->SetActorTickEnabled(Rec.bPrevTickEnabled);
			}
		}
		State.HiddenOfficials.Reset();
		return;
	}

	// Scenery Minimal: hide deck kit, trees, stands, banners on every venue actor.
	for (TActorIterator<ASnorkelerVenue> It(World); It; ++It)
	{
		ASnorkelerVenue* Venue = *It;
		if (!IsValid(Venue)) { continue; }
		TArray<FSnkHiddenCompRecord>& Records = State.HiddenVenueComps.FindOrAdd(Venue);
		if (bVenueJustReset)
		{
			// SetVenue just re-applied Full visibility for DeckParts/Outdoor/Indoor/Beach/OutdoorTexts,
			// but does not re-show DeckTexts (DeckMarking_*) because they are venue-independent.
			// Keep DeckMarking records so restoring Full brings them back after a venue switch.
			Records.RemoveAll([](const FSnkHiddenCompRecord& Rec)
			{
				UPrimitiveComponent* Comp = Rec.Component.Get();
				return !IsValid(Comp) || !Comp->GetName().StartsWith(TEXT("DeckMarking"));
			});
		}
		HideVenueScenery(Venue, Records);
	}

	// Hide the two table officials (table and live scoreboard stay visible).
	for (TActorIterator<ASnorkelerRefTable> It(World); It; ++It)
	{
		ASnorkelerRefTable* Table = *It;
		if (!IsValid(Table)) { continue; }
		for (ASnorkelerCharacter* Official : Table->GetOfficials())
		{
			if (!IsValid(Official) || Official->IsHidden()) { continue; }
			const bool bAlreadyRecorded = State.HiddenOfficials.ContainsByPredicate(
				[Official](const FSnkHiddenOfficialRecord& R) { return R.Official.Get() == Official; });
			if (!bAlreadyRecorded)
			{
				FSnkHiddenOfficialRecord Rec;
				Rec.Official = Official;
				Rec.bPrevTickEnabled = Official->IsActorTickEnabled();
				State.HiddenOfficials.Add(Rec);
			}
			Official->SetActorHiddenInGame(true);
			Official->SetActorTickEnabled(false);
		}
	}
}

void USnorkelerGraphicsSettings::LogStatus(const UWorld* World)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	const int32 DefaultQ = GetDefaultQualityCvar();
	const UwhGraphics::Settings S = UwhGraphics::Resolve(Plat, GSnkGraphicsSaved, DefaultQ);
	const UwhGraphics::Preset Eff = UwhGraphics::EffectivePreset(Plat, GSnkGraphicsSaved, DefaultQ);

	auto DescribeCVar = [](const TCHAR* Name) -> FString
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			return FString::Printf(TEXT("%s=%s(%s)"), Name, *Var->GetString(), GetConsoleVariableSetByName(Var->GetFlags()));
		}
		return FString::Printf(TEXT("%s=<missing>"), Name);
	};

	UE_LOG(LogSnorkeler, Log,
		TEXT("[Graphics] status preset=%hs plat=%d defaultQ=%d water=%hs(pending#26) shafts=%d(pending#26) caustic=%d detail=%.2fx scenery=%hs | %s %s %s %s %s %s %s %s"),
		UwhGraphics::PresetToken(Eff),
		static_cast<int32>(Plat),
		DefaultQ,
		UwhGraphics::WaterToken(S.Water),
		S.LightShaftSamples,
		S.CausticLightFunction ? 1 : 0,
		S.PawnDetailMultiplier,
		UwhGraphics::SceneryToken(S.Scenery),
		*DescribeCVar(TEXT("r.ScreenPercentage")),
		*DescribeCVar(TEXT("r.MobileContentScaleFactor")),
		*DescribeCVar(TEXT("t.MaxFPS")),
		*DescribeCVar(TEXT("sg.ShadowQuality")),
		*DescribeCVar(TEXT("sg.GlobalIlluminationQuality")),
		*DescribeCVar(TEXT("sg.PostProcessQuality")),
		*DescribeCVar(TEXT("sg.AntiAliasingQuality")),
		*DescribeCVar(TEXT("r.VolumetricFog")));
}
