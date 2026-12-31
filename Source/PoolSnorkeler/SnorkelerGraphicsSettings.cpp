#include "SnorkelerGraphicsSettings.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerRefTable.h"
#include "SnorkelerVenue.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/TextRenderComponent.h"
#include "DeviceProfiles/DeviceProfile.h"
#include "DeviceProfiles/DeviceProfileManager.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/GameUserSettings.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "UObject/SoftObjectPath.h"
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

#if !UE_BUILD_SHIPPING
// Test-only hook: when non-zero, simulates RunHardwareBenchmark returning 0 (failed/nonsense score).
static TAutoConsoleVariable<int32> CVarSnorkelerTestBenchmarkFail(
	TEXT("snorkeler.TestBenchmarkFail"),
	0,
	TEXT("Test-only: force PC hardware benchmark to return 0 (invalid) to exercise the High fallback path."),
	ECVF_Default);
#endif

namespace
{
	// Distinctive prefix: UBT unity-builds the module into one translation unit.
	const TCHAR* const SnkGraphicsConfigSection = TEXT("/Script/PoolSnorkeler.SnorkelerGraphicsSettings");
	const TCHAR* const SnkBenchmarkGpuKey = TEXT("BenchmarkGpuScore");
	const TCHAR* const SnkBenchmarkCpuKey = TEXT("BenchmarkCpuScore");

	// ECVF_SetByGameOverride (0x09000000) outranks ECVF_SetByDeviceProfile (0x07),
	// ECVF_SetBySystemSettingsIni (0x05) and ECVF_SetByScalability (0x02), while remaining below
	// ECVF_SetByCommandline (0x0D) and ECVF_SetByConsole (0x10) so console users can still override by hand.
	constexpr EConsoleVariableFlags SnkGraphicsSetByFlags = ECVF_SetByGameOverride;

	UwhGraphics::SavedState GSnkGraphicsSaved;
	bool GSnkGraphicsLoaded = false;
	UwhGraphics::Platform GSnkGraphicsLoadedPlatform = UwhGraphics::Platform::Desktop;
	float GSnkActivePawnDetailMultiplier = 1.0f;
	bool GSnkActiveSceneryMinimal = false;

	// PC hardware benchmark state (stored separately from the player's Preset choice).
	bool GSnkBenchmarkLoaded = false;
	bool GSnkBenchmarkValid = false;
	bool GSnkBenchmarkSessionFallbackHigh = false;
	bool GSnkBenchmarkAttemptedThisSession = false;
	float GSnkBenchmarkGpuScore = -1.f;
	float GSnkBenchmarkCpuScore = -1.f;
	float GSnkBenchmarkLastElapsedMs = 0.f;

	struct FSnkSavedCVar
	{
		FString Value;
		EConsoleVariableFlags SetBy = ECVF_SetByConstructor;
	};

	// Captured once before our first write to each CVar so returning to PC Auto or ending PIE
	// restores exact pre-write values and SetBy priorities without relying on CVar history / Unset().
	TMap<FString, FSnkSavedCVar> GSnkSavedCVars;
	FDelegateHandle GSnkWorldCleanupHandle;

	struct FSnkHiddenOfficialRecord
	{
		TWeakObjectPtr<ASnorkelerCharacter> Official;
		bool bPrevTickEnabled = true;
	};

	const TCHAR* const SnkQualityMpcPath = TEXT("/Game/Pool/Materials/MPC_Quality.MPC_Quality");
	const FName SnkMpcWaterQualityName(TEXT("WaterQuality"));
	const FName SnkMpcLightShaftSamplesName(TEXT("LightShaftSamples"));

	TWeakObjectPtr<UMaterialParameterCollection> GSnkQualityMpc;
	bool GSnkQualityMpcMissingWarned = false;

	// Pending PC resolution confirmation (reverts automatically if not confirmed within deadline).
	bool GSnkResConfirmPending = false;
	double GSnkResConfirmDeadline = 0.0;
	FIntPoint GSnkPendingPrevRes = FIntPoint::ZeroValue;
	EWindowMode::Type GSnkPendingPrevMode = EWindowMode::Windowed;

	struct FSnkWorldGraphicsState
	{
		TMap<TWeakObjectPtr<ASnorkelerVenue>, TArray<TWeakObjectPtr<UPrimitiveComponent>>> HiddenVenueComps;
		TArray<FSnkHiddenOfficialRecord> HiddenOfficials;
		TWeakObjectPtr<UDirectionalLightComponent> SunLight;
		TWeakObjectPtr<UMaterialInterface> SavedCausticMaterial;
		bool bCausticMaterialCached = false;
		bool bQualityMpcSaved = false;
		float SavedWaterQuality = 1.0f;
		float SavedLightShaftSamples = 16.0f;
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

	void SnapshotCVarOnce(const TCHAR* Name, IConsoleVariable* Var)
	{
		if (!Var) { return; }
		const FString Key(Name);
		if (GSnkSavedCVars.Contains(Key)) { return; }
		FSnkSavedCVar Rec;
		Rec.Value = Var->GetString();
		Rec.SetBy = static_cast<EConsoleVariableFlags>(Var->GetFlags() & ECVF_SetByMask);
		GSnkSavedCVars.Add(Key, MoveTemp(Rec));
	}

	void SetCVarInt(const TCHAR* Name, int32 Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			SnapshotCVarOnce(Name, Var);
			Var->Set(Value, SnkGraphicsSetByFlags);
		}
	}

	void SetCVarFloat(const TCHAR* Name, float Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			SnapshotCVarOnce(Name, Var);
			Var->Set(Value, SnkGraphicsSetByFlags);
		}
	}

	int32 RestoreSavedCVars()
	{
		if (GSnkSavedCVars.Num() == 0) { return 0; }

		auto RestoreOne = [](const FString& Name, const FSnkSavedCVar& Rec) -> bool
		{
			IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Name);
			if (!Var) { return false; }
			const EConsoleVariableFlags CurrentSetBy =
				static_cast<EConsoleVariableFlags>(Var->GetFlags() & ECVF_SetByMask);
			// Never clobber a higher-priority override (e.g. Commandline or interactive Console).
			if (CurrentSetBy != SnkGraphicsSetByFlags) { return false; }
			// ClearFlags + Set works in all build configurations including Shipping (no Unset/history needed),
			// and re-runs sg.* scalability group callbacks so sub-cvars are restored too.
			Var->ClearFlags(ECVF_SetByMask);
			Var->Set(*Rec.Value, Rec.SetBy);
			return true;
		};

		int32 Restored = 0;
		// Restore sg.* scalability groups first so direct CVar restores (e.g. r.ScreenPercentage, r.VolumetricFog)
		// run after group callbacks and end with their exact pre-write values and SetBy flags.
		for (const auto& Pair : GSnkSavedCVars)
		{
			if (Pair.Key.StartsWith(TEXT("sg.")))
			{
				if (RestoreOne(Pair.Key, Pair.Value)) { ++Restored; }
			}
		}
		for (const auto& Pair : GSnkSavedCVars)
		{
			if (!Pair.Key.StartsWith(TEXT("sg.")))
			{
				if (RestoreOne(Pair.Key, Pair.Value)) { ++Restored; }
			}
		}
		GSnkSavedCVars.Reset();
		return Restored;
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

	void LoadBenchmarkOnce()
	{
		if (GSnkBenchmarkLoaded) { return; }
		GSnkBenchmarkLoaded = true;
		GSnkBenchmarkValid = false;
		GSnkBenchmarkGpuScore = -1.f;
		GSnkBenchmarkCpuScore = -1.f;

		if (!GConfig) { return; }
		FString GpuStr;
		if (!GConfig->GetString(SnkGraphicsConfigSection, SnkBenchmarkGpuKey, GpuStr, GGameUserSettingsIni))
		{
			return;
		}
		GpuStr.TrimStartAndEndInline();
		if (GpuStr.IsEmpty() || !FCString::IsNumeric(*GpuStr))
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Graphics] ignoring broken saved BenchmarkGpuScore='%s'"), *GpuStr);
			return;
		}
		const float GpuVal = FCString::Atof(*GpuStr);
		if (!UwhGraphics::IsValidBenchmarkScore(GpuVal))
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Graphics] ignoring invalid saved BenchmarkGpuScore=%.3f"), GpuVal);
			return;
		}
		GSnkBenchmarkGpuScore = GpuVal;
		GSnkBenchmarkValid = true;
		FString CpuStr;
		if (GConfig->GetString(SnkGraphicsConfigSection, SnkBenchmarkCpuKey, CpuStr, GGameUserSettingsIni))
		{
			CpuStr.TrimStartAndEndInline();
			if (!CpuStr.IsEmpty() && FCString::IsNumeric(*CpuStr))
			{
				const float CpuVal = FCString::Atof(*CpuStr);
				if (UwhGraphics::IsValidBenchmarkScore(CpuVal))
				{
					GSnkBenchmarkCpuScore = CpuVal;
				}
			}
		}
	}

	void SaveBenchmarkToIni(bool bValid)
	{
		if (!GConfig) { return; }
		if (bValid && UwhGraphics::IsValidBenchmarkScore(GSnkBenchmarkGpuScore))
		{
			GConfig->SetString(SnkGraphicsConfigSection, SnkBenchmarkGpuKey, *FString::Printf(TEXT("%.2f"), GSnkBenchmarkGpuScore), GGameUserSettingsIni);
			if (UwhGraphics::IsValidBenchmarkScore(GSnkBenchmarkCpuScore))
			{
				GConfig->SetString(SnkGraphicsConfigSection, SnkBenchmarkCpuKey, *FString::Printf(TEXT("%.2f"), GSnkBenchmarkCpuScore), GGameUserSettingsIni);
			}
			else
			{
				GConfig->RemoveKey(SnkGraphicsConfigSection, SnkBenchmarkCpuKey, GGameUserSettingsIni);
			}
		}
		else
		{
			GConfig->RemoveKey(SnkGraphicsConfigSection, SnkBenchmarkGpuKey, GGameUserSettingsIni);
			GConfig->RemoveKey(SnkGraphicsConfigSection, SnkBenchmarkCpuKey, GGameUserSettingsIni);
		}
		GConfig->Flush(false, GGameUserSettingsIni);
	}

	int32 GetEffectivePcBenchmarkQuality(const UWorld* World)
	{
		const UwhGraphics::Platform Plat = USnorkelerGraphicsSettings::GetCurrentPlatform(World);
		if (UwhGraphics::IsPhone(Plat) || USnorkelerGraphicsSettings::IsPcEditorOrPie(World))
		{
			return -1;
		}
		LoadBenchmarkOnce();
		if (GSnkBenchmarkValid)
		{
			return static_cast<int32>(UwhGraphics::PresetFromBenchmarkScore(GSnkBenchmarkGpuScore));
		}
		if (GSnkBenchmarkSessionFallbackHigh)
		{
			return static_cast<int32>(UwhGraphics::Preset::High);
		}
		return -1;
	}

	bool RunPcHardwareBenchmarkInternal(UWorld* World, bool bForceRerun, bool bApplyIfAuto, float* OutElapsedMs)
	{
		if (OutElapsedMs) { *OutElapsedMs = 0.f; }
		if (!USnorkelerGraphicsSettings::ShouldApplyGraphics()) { return false; }
		const UwhGraphics::Platform Plat = USnorkelerGraphicsSettings::GetCurrentPlatform(World);
		if (UwhGraphics::IsPhone(Plat) || USnorkelerGraphicsSettings::IsPcEditorOrPie(World))
		{
			return false;
		}

		LoadBenchmarkOnce();
		const bool bHadValidBefore = GSnkBenchmarkValid;
		if (!bForceRerun && bHadValidBefore)
		{
			return true;
		}

		GSnkBenchmarkAttemptedThisSession = true;
		UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr;
		if (!GUS)
		{
			if (bForceRerun && bHadValidBefore)
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Graphics] forced benchmark rerun skipped (no GameUserSettings); keeping previous valid score %.2f"), GSnkBenchmarkGpuScore);
				return false;
			}
			GSnkBenchmarkValid = false;
			GSnkBenchmarkSessionFallbackHigh = true;
			SaveBenchmarkToIni(false);
			UE_LOG(LogSnorkeler, Warning, TEXT("[Graphics] benchmark skipped (no GameUserSettings); falling back to high"));
			return false;
		}

		const double StartSec = FPlatformTime::Seconds();
		GUS->RunHardwareBenchmark(10, 1.0f, 1.0f);
		const float ElapsedMs = static_cast<float>((FPlatformTime::Seconds() - StartSec) * 1000.0);
		GSnkBenchmarkLastElapsedMs = ElapsedMs;
		if (OutElapsedMs) { *OutElapsedMs = ElapsedMs; }

		float GpuScore = GUS->GetLastGPUBenchmarkResult();
		float CpuScore = GUS->GetLastCPUBenchmarkResult();
#if !UE_BUILD_SHIPPING
		if (CVarSnorkelerTestBenchmarkFail.GetValueOnGameThread() != 0)
		{
			GpuScore = 0.f;
		}
#endif

		if (UwhGraphics::IsValidBenchmarkScore(GpuScore))
		{
			GSnkBenchmarkValid = true;
			GSnkBenchmarkSessionFallbackHigh = false;
			GSnkBenchmarkGpuScore = GpuScore;
			GSnkBenchmarkCpuScore = CpuScore;
			SaveBenchmarkToIni(true);
			const UwhGraphics::Preset Picked = UwhGraphics::PresetFromBenchmarkScore(GpuScore);
			UE_LOG(LogSnorkeler, Log,
				TEXT("[Graphics] benchmark gpu=%.2f cpu=%.2f preset=%hs elapsed=%.1fms forced=%d"),
				GpuScore, CpuScore, UwhGraphics::PresetToken(Picked), ElapsedMs, bForceRerun ? 1 : 0);
			if (bApplyIfAuto
				&& GSnkGraphicsSaved.SelectedPreset == UwhGraphics::Preset::Auto
				&& !GSnkGraphicsSaved.HasAnyOverride())
			{
				USnorkelerGraphicsSettings::Apply(World);
			}
			return true;
		}

		if (bForceRerun && bHadValidBefore)
		{
			UE_LOG(LogSnorkeler, Warning,
				TEXT("[Graphics] forced benchmark rerun failed (gpu=%.2f cpu=%.2f elapsed=%.1fms); keeping previous valid score %.2f"),
				GpuScore, CpuScore, ElapsedMs, GSnkBenchmarkGpuScore);
			return false;
		}

		GSnkBenchmarkValid = false;
		GSnkBenchmarkSessionFallbackHigh = true;
		GSnkBenchmarkGpuScore = -1.f;
		GSnkBenchmarkCpuScore = -1.f;
		SaveBenchmarkToIni(false);
		UE_LOG(LogSnorkeler, Warning,
			TEXT("[Graphics] benchmark failed (gpu=%.2f cpu=%.2f elapsed=%.1fms forced=%d); falling back to high and retrying next start"),
			GpuScore, CpuScore, ElapsedMs, bForceRerun ? 1 : 0);
		if (bApplyIfAuto
			&& GSnkGraphicsSaved.SelectedPreset == UwhGraphics::Preset::Auto
			&& !GSnkGraphicsSaved.HasAnyOverride())
		{
			USnorkelerGraphicsSettings::Apply(World);
		}
		return false;
	}

	void SaveGraphicsToIni(UwhGraphics::Platform Plat)
	{
		if (!GConfig) { return; }
		const int32 DefaultQ = USnorkelerGraphicsSettings::GetDefaultQualityCvar();
		const int32 BenchQ = (!UwhGraphics::IsPhone(Plat) && GSnkBenchmarkValid)
			? static_cast<int32>(UwhGraphics::PresetFromBenchmarkScore(GSnkBenchmarkGpuScore))
			: (GSnkBenchmarkSessionFallbackHigh ? static_cast<int32>(UwhGraphics::Preset::High) : -1);
		const std::map<std::string, std::string> Kv = UwhGraphics::SerializeToIni(Plat, GSnkGraphicsSaved, DefaultQ, BenchQ);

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
		if (Name.StartsWith(TEXT("NatatoriumStand")) || Name.StartsWith(TEXT("NightTrunks")) || Name.StartsWith(TEXT("NightCrowns"))) { return true; }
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

		bool bVenueDisablesCaustics = false;
		for (TActorIterator<ASnorkelerVenue> VIt(World); VIt; ++VIt)
		{
			if (IsValid(*VIt)) { bVenueDisablesCaustics = ((*VIt)->GetVenue() == EUwhVenue::Night); break; }
		}
		if (bEnable && !bVenueDisablesCaustics)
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

	void RestoreVenueRecords(TArray<TWeakObjectPtr<UPrimitiveComponent>>& Records)
	{
		for (const TWeakObjectPtr<UPrimitiveComponent>& CompPtr : Records)
		{
			if (UPrimitiveComponent* Comp = CompPtr.Get())
			{
				Comp->SetVisibility(true);
			}
		}
		Records.Reset();
	}

	void HideVenueScenery(ASnorkelerVenue* Venue, TArray<TWeakObjectPtr<UPrimitiveComponent>>& OutRecords)
	{
		if (!IsValid(Venue)) { return; }
		TInlineComponentArray<UPrimitiveComponent*> Prims;
		Venue->GetComponents(Prims);
		for (UPrimitiveComponent* Prim : Prims)
		{
			if (!IsValid(Prim) || !IsMinimalHideableVenueComponent(Prim)) { continue; }
			if (!Prim->IsVisible()) { continue; }
			OutRecords.Add(Prim);
			// Visibility only: a graphics setting must never alter collision.
			Prim->SetVisibility(false);
		}
	}

	void RestoreCausticLightIfCached(UWorld* World)
	{
		if (!World) { return; }
		if (FSnkWorldGraphicsState* State = GSnkWorldGraphics.Find(World))
		{
			if (State->bCausticMaterialCached)
			{
				if (UDirectionalLightComponent* Sun = State->SunLight.Get())
				{
					if (Sun->LightFunctionMaterial != State->SavedCausticMaterial.Get())
					{
						Sun->SetLightFunctionMaterial(State->SavedCausticMaterial.Get());
					}
				}
			}
		}
	}

	UMaterialParameterCollection* LoadQualityMpc()
	{
		if (UMaterialParameterCollection* Cached = GSnkQualityMpc.Get())
		{
			return Cached;
		}
		UMaterialParameterCollection* Loaded =
			Cast<UMaterialParameterCollection>(FSoftObjectPath(SnkQualityMpcPath).TryLoad());
		if (Loaded)
		{
			GSnkQualityMpc = Loaded;
			GSnkQualityMpcMissingWarned = false;
			return Loaded;
		}
		if (!GSnkQualityMpcMissingWarned)
		{
			GSnkQualityMpcMissingWarned = true;
			UE_LOG(LogSnorkeler, Warning,
				TEXT("[Graphics] MPC_Quality not found at %s; water/shaft material switches stay at compiled defaults"),
				SnkQualityMpcPath);
		}
		return nullptr;
	}

	void ApplyQualityMpc(UWorld* World, UwhGraphics::WaterQuality Water, int32 LightShaftSamples)
	{
		if (!World) { return; }
		UMaterialParameterCollection* Mpc = LoadQualityMpc();
		if (!Mpc) { return; }
		UMaterialParameterCollectionInstance* Inst = World->GetParameterCollectionInstance(Mpc);
		if (!Inst) { return; }

		FSnkWorldGraphicsState& State = GetWorldState(World);
		if (!State.bQualityMpcSaved)
		{
			float CurWater = 1.0f;
			float CurShafts = 16.0f;
			Inst->GetScalarParameterValue(SnkMpcWaterQualityName, CurWater);
			Inst->GetScalarParameterValue(SnkMpcLightShaftSamplesName, CurShafts);
			State.SavedWaterQuality = CurWater;
			State.SavedLightShaftSamples = CurShafts;
			State.bQualityMpcSaved = true;
		}

		const float WaterVal = (Water == UwhGraphics::WaterQuality::Full) ? 1.0f : 0.0f;
		const float ShaftsVal = static_cast<float>(FMath::Clamp(LightShaftSamples, 0, 16));
		Inst->SetScalarParameterValue(SnkMpcWaterQualityName, WaterVal);
		Inst->SetScalarParameterValue(SnkMpcLightShaftSamplesName, ShaftsVal);
	}

	void RestoreQualityMpcIfSaved(UWorld* World)
	{
		if (!World) { return; }
		FSnkWorldGraphicsState* State = GSnkWorldGraphics.Find(World);
		if (!State || !State->bQualityMpcSaved) { return; }
		// Use cached pointer only so world teardown never triggers a synchronous asset load.
		if (UMaterialParameterCollection* Mpc = GSnkQualityMpc.Get())
		{
			if (UMaterialParameterCollectionInstance* Inst = World->GetParameterCollectionInstance(Mpc))
			{
				Inst->SetScalarParameterValue(SnkMpcWaterQualityName, State->SavedWaterQuality);
				Inst->SetScalarParameterValue(SnkMpcLightShaftSamplesName, State->SavedLightShaftSamples);
			}
		}
		State->bQualityMpcSaved = false;
	}

	void OnWorldCleanupRestore(UWorld* World, bool /*bSessionEnded*/, bool /*bCleanupResources*/)
	{
		if (!World) { return; }
		RestoreCausticLightIfCached(World);
		RestoreQualityMpcIfSaved(World);
		GSnkWorldGraphics.Remove(World);

		if (World->WorldType == EWorldType::PIE)
		{
			if (GSnkResConfirmPending) { USnorkelerGraphicsSettings::RevertPendingResolution(); }
			const int32 Restored = RestoreSavedCVars();
			GSnkActivePawnDetailMultiplier = 1.0f;
			GSnkActiveSceneryMinimal = false;
			GSnkGraphicsLoaded = false;
			UE_LOG(LogSnorkeler, Log,
				TEXT("[Graphics] PIE ended: restored %d CVar(s) and reset active detail/scenery state"),
				Restored);
		}
	}

	void EnsureWorldCleanupRegistered()
	{
		if (!GSnkWorldCleanupHandle.IsValid())
		{
			GSnkWorldCleanupHandle = FWorldDelegates::OnWorldCleanup.AddStatic(&OnWorldCleanupRestore);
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

bool USnorkelerGraphicsSettings::IsPcEditorOrPie(const UWorld* World)
{
	if (World)
	{
		return World->WorldType == EWorldType::PIE
			|| World->WorldType == EWorldType::Editor
			|| World->WorldType == EWorldType::EditorPreview;
	}
	return GIsEditor;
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
	return UwhGraphics::EffectivePreset(Plat, GSnkGraphicsSaved, GetDefaultQualityCvar(), GetEffectivePcBenchmarkQuality(World));
}

bool USnorkelerGraphicsSettings::IsPcAutoPassthrough(const UWorld* World)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	return !UwhGraphics::IsPhone(Plat)
		&& IsPcEditorOrPie(World)
		&& GetDefaultQualityCvar() < 0
		&& GSnkGraphicsSaved.SelectedPreset == UwhGraphics::Preset::Auto
		&& !GSnkGraphicsSaved.HasAnyOverride();
}

bool USnorkelerGraphicsSettings::HasValidPcBenchmark()
{
	LoadBenchmarkOnce();
	return GSnkBenchmarkValid;
}

bool USnorkelerGraphicsSettings::DidPcBenchmarkFallbackHigh()
{
	return GSnkBenchmarkSessionFallbackHigh;
}

float USnorkelerGraphicsSettings::GetPcBenchmarkGpuScore()
{
	LoadBenchmarkOnce();
	return GSnkBenchmarkGpuScore;
}

float USnorkelerGraphicsSettings::GetPcBenchmarkCpuScore()
{
	LoadBenchmarkOnce();
	return GSnkBenchmarkCpuScore;
}

float USnorkelerGraphicsSettings::GetPcBenchmarkLastElapsedMs()
{
	return GSnkBenchmarkLastElapsedMs;
}

UwhGraphics::Preset USnorkelerGraphicsSettings::GetPcAutoResolvedPreset(const UWorld* World)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	return UwhGraphics::ResolveAutoPreset(Plat, GetDefaultQualityCvar(), GetEffectivePcBenchmarkQuality(World));
}

bool USnorkelerGraphicsSettings::RunPcHardwareBenchmark(UWorld* World, bool bForceRerun, float* OutElapsedMs)
{
	return RunPcHardwareBenchmarkInternal(World, bForceRerun, /*bApplyIfAuto=*/true, OutElapsedMs);
}

bool USnorkelerGraphicsSettings::VerifyDeviceProfileChains()
{
	// Load the real UE 5.8 platform DeviceProfiles config hierarchy for IOS and Android
	// (Engine/Config/BaseDeviceProfiles.ini + Engine platform ini + Project/Config/<Plat>/<Plat>DeviceProfiles.ini),
	// matching what each target platform loads on device.
	FConfigFile IosConfig;
	FConfigFile AndroidConfig;
	const FConfigFile* IosIni = FConfigCacheIni::FindOrLoadPlatformConfig(IosConfig, TEXT("DeviceProfiles"), TEXT("IOS"));
	const FConfigFile* AndroidIni = FConfigCacheIni::FindOrLoadPlatformConfig(AndroidConfig, TEXT("DeviceProfiles"), TEXT("Android"));

	if (!IosIni || !AndroidIni)
	{
		UE_LOG(LogSnorkeler, Error, TEXT("[DeviceProfileCheck] FAIL could not load platform DeviceProfiles config (IOS=%d Android=%d)"),
			IosIni != nullptr ? 1 : 0, AndroidIni != nullptr ? 1 : 0);
		return false;
	}

	auto ResolveChain = [](const FConfigFile& Ini, const FString& ProfileName, FString& OutChain, TMap<FString, FString>& OutCVars) -> bool
	{
		TArray<FString> Order;
		TSet<FString> Visited;
		FString Cur = ProfileName;
		while (!Cur.IsEmpty())
		{
			if (Visited.Contains(Cur)) { return false; }
			Visited.Add(Cur);
			const FString Section = Cur + TEXT(" DeviceProfile");
			if (!Ini.FindSection(Section))
			{
				return false;
			}
			Order.Add(Cur);
			FString ParentName;
			Ini.GetString(*Section, TEXT("BaseProfileName"), ParentName);
			ParentName.TrimStartAndEndInline();
			Cur = ParentName;
		}

		OutChain = FString::Join(Order, TEXT(" -> "));
		// Apply from root parent down to leaf child (child CVars override parent CVars, matching UDeviceProfile).
		for (int32 i = Order.Num() - 1; i >= 0; --i)
		{
			const FString Section = Order[i] + TEXT(" DeviceProfile");
			TArray<FString> CVars;
			Ini.GetArray(*Section, TEXT("CVars"), CVars);
			for (const FString& Entry : CVars)
			{
				FString Key, Val;
				if (Entry.Split(TEXT("="), &Key, &Val))
				{
					OutCVars.Add(Key.TrimStartAndEnd(), Val.TrimStartAndEnd());
				}
			}
		}
		return true;
	};

	struct FExpectedProfile
	{
		const TCHAR* Name;
		UwhGraphics::Platform Plat;
		int32 ExpectedQuality;
		const TCHAR* RequiredInheritedCVar;
		const TCHAR* RequiredInheritedValue;
	};

	static const FExpectedProfile ProfilesToCheck[] = {
		{ TEXT("IOS"),                     UwhGraphics::Platform::IOS,     1, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone12"),                UwhGraphics::Platform::IOS,     1, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhoneSE3"),               UwhGraphics::Platform::IOS,     1, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone14Pro"),             UwhGraphics::Platform::IOS,     1, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone15"),                UwhGraphics::Platform::IOS,     1, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone15Pro"),             UwhGraphics::Platform::IOS,     2, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone15ProMax"),          UwhGraphics::Platform::IOS,     2, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone16"),                UwhGraphics::Platform::IOS,     2, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone16Pro"),             UwhGraphics::Platform::IOS,     2, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone17Pro"),             UwhGraphics::Platform::IOS,     2, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("iPhone18Pro"),             UwhGraphics::Platform::IOS,     2, TEXT("r.EarlyZPass"),                   TEXT("0") },
		{ TEXT("Android"),                 UwhGraphics::Platform::Android, 1, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Low"),             UwhGraphics::Platform::Android, 0, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Mid"),             UwhGraphics::Platform::Android, 1, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Default"),         UwhGraphics::Platform::Android, 1, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_High"),            UwhGraphics::Platform::Android, 2, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Epic"),            UwhGraphics::Platform::Android, 2, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Adreno6xx_Vulkan"),UwhGraphics::Platform::Android, 2, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Adreno7xx_Vulkan"),UwhGraphics::Platform::Android, 2, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Mali_G710_Vulkan"),UwhGraphics::Platform::Android, 2, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Unknown_Vulkan"),  UwhGraphics::Platform::Android, 1, TEXT("r.Vulkan.RobustBufferAccess"),    TEXT("1") },
		{ TEXT("Android_Emulator"),        UwhGraphics::Platform::Android, 0, TEXT("r.Vulkan.UseChunkedPSOCache"),    TEXT("0") },
	};

	int32 Failures = 0;
	for (const FExpectedProfile& Entry : ProfilesToCheck)
	{
		const FConfigFile& Ini = (Entry.Plat == UwhGraphics::Platform::IOS) ? *IosIni : *AndroidIni;
		FString Chain;
		TMap<FString, FString> CVars;
		if (!ResolveChain(Ini, Entry.Name, Chain, CVars))
		{
			UE_LOG(LogSnorkeler, Error, TEXT("[DeviceProfileCheck] FAIL missing or cyclic profile '%s'"), Entry.Name);
			++Failures;
			continue;
		}

		const FString* QStr = CVars.Find(TEXT("snorkeler.DefaultQuality"));
		const FString* ScaleStr = CVars.Find(TEXT("r.MobileContentScaleFactor"));
		const FString* InheritedVal = CVars.Find(Entry.RequiredInheritedCVar);

		const int32 ResolvedQ = QStr ? FCString::Atoi(**QStr) : -999;
		const float ResolvedScale = ScaleStr ? FCString::Atof(**ScaleStr) : -999.f;

		const UwhGraphics::Settings TableSettings =
			UwhGraphics::PresetSettings(Entry.Plat, static_cast<UwhGraphics::Preset>(Entry.ExpectedQuality));
		const float ExpectedScale = TableSettings.MobileContentScaleFactor;

		const bool bOk = (QStr != nullptr) && (ResolvedQ == Entry.ExpectedQuality)
			&& (ScaleStr != nullptr) && FMath::IsNearlyEqual(ResolvedScale, ExpectedScale, 1e-3f)
			&& (InheritedVal != nullptr) && InheritedVal->Equals(Entry.RequiredInheritedValue);

		UE_LOG(LogSnorkeler, Log,
			TEXT("[DeviceProfileCheck] %s %s | chain=%s | DefaultQuality=%d (exp %d) | Scale=%.2f (exp %.2f) | %s=%s"),
			bOk ? TEXT("PASS") : TEXT("FAIL"),
			Entry.Name, *Chain,
			ResolvedQ, Entry.ExpectedQuality,
			ResolvedScale, ExpectedScale,
			Entry.RequiredInheritedCVar, InheritedVal ? **InheritedVal : TEXT("<missing>"));
		if (!bOk) { ++Failures; }
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[DeviceProfileCheck] DONE checked=%d failures=%d"),
		static_cast<int32>(UE_ARRAY_COUNT(ProfilesToCheck)), Failures);
	return Failures == 0;
}

UwhGraphics::Settings USnorkelerGraphicsSettings::GetResolvedSettings(const UWorld* World)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	return UwhGraphics::Resolve(Plat, GSnkGraphicsSaved, GetDefaultQualityCvar(), GetEffectivePcBenchmarkQuality(World));
}

UwhGraphics::Settings USnorkelerGraphicsSettings::GetActiveSettings(const UWorld* World)
{
	if (!IsPcAutoPassthrough(World))
	{
		return GetResolvedSettings(World);
	}

	// PC Auto passthrough: report the actual CVars and scene state currently in use, not the Ultra table.
	UwhGraphics::Settings S = UwhGraphics::PresetSettings(UwhGraphics::Platform::Desktop, UwhGraphics::Preset::Ultra);
	auto ReadInt = [](const TCHAR* Name, int32 Fallback) -> int32
	{
		if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			return Var->GetInt();
		}
		return Fallback;
	};
	auto ReadFloat = [](const TCHAR* Name, float Fallback) -> float
	{
		if (const IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			return Var->GetFloat();
		}
		return Fallback;
	};

	const float RawSp = ReadFloat(TEXT("r.ScreenPercentage"), 0.f);
	S.ScreenPercentage = (RawSp <= 0.f) ? 100.f : UwhGraphics::SanitizeRenderScale(UwhGraphics::Platform::Desktop, RawSp);
	const float RawFps = ReadFloat(TEXT("t.MaxFPS"), 0.f);
	S.FrameCap = (RawFps <= 0.5f) ? 0 : UwhGraphics::SanitizeFrameCap(FMath::RoundToInt(RawFps));
	S.ShadowQuality             = FMath::Clamp(ReadInt(TEXT("sg.ShadowQuality"), S.ShadowQuality), 0, 3);
	S.GlobalIlluminationQuality = FMath::Clamp(ReadInt(TEXT("sg.GlobalIlluminationQuality"), S.GlobalIlluminationQuality), 0, 3);
	S.ReflectionQuality         = FMath::Clamp(ReadInt(TEXT("sg.ReflectionQuality"), S.ReflectionQuality), 0, 3);
	S.PostProcessQuality        = FMath::Clamp(ReadInt(TEXT("sg.PostProcessQuality"), S.PostProcessQuality), 1, 3);
	S.AntiAliasingQuality       = FMath::Clamp(ReadInt(TEXT("sg.AntiAliasingQuality"), S.AntiAliasingQuality), 0, 3);
	S.VolumetricFog             = (ReadInt(TEXT("r.VolumetricFog"), 1) != 0);

	if (const IConsoleVariable* AaMethod = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AntiAliasingMethod")))
	{
		const int32 Method = AaMethod->GetInt();
		if (Method == 0)      { S.AntiAliasingQuality = 0; }
		else if (Method == 1) { S.AntiAliasingQuality = 1; }
	}

	if (World)
	{
		if (UMaterialParameterCollection* Mpc = GSnkQualityMpc.Get())
		{
			if (UMaterialParameterCollectionInstance* Inst = const_cast<UWorld*>(World)->GetParameterCollectionInstance(Mpc))
			{
				float WaterVal = 1.f;
				float ShaftsVal = 16.f;
				Inst->GetScalarParameterValue(SnkMpcWaterQualityName, WaterVal);
				Inst->GetScalarParameterValue(SnkMpcLightShaftSamplesName, ShaftsVal);
				S.Water = (WaterVal >= 0.5f) ? UwhGraphics::WaterQuality::Full : UwhGraphics::WaterQuality::Simple;
				S.LightShaftSamples = FMath::RoundToInt(ShaftsVal);
			}
		}
	}

	S.PawnDetailMultiplier = GSnkActivePawnDetailMultiplier;
	S.Scenery = GSnkActiveSceneryMinimal ? UwhGraphics::SceneryQuality::Minimal : UwhGraphics::SceneryQuality::Full;
	return S;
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
	EnsureWorldCleanupRegistered();

	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	const int32 DefaultQ = GetDefaultQualityCvar();

	// On PC game builds with Preset=Auto (no overrides) and snorkeler.DefaultQuality unset,
	// run the hardware benchmark once on first start (or retry if no valid score was saved).
	if (!UwhGraphics::IsPhone(Plat)
		&& !IsPcEditorOrPie(World)
		&& DefaultQ < 0
		&& GSnkGraphicsSaved.SelectedPreset == UwhGraphics::Preset::Auto
		&& !GSnkGraphicsSaved.HasAnyOverride())
	{
		LoadBenchmarkOnce();
		if (!GSnkBenchmarkValid && !GSnkBenchmarkAttemptedThisSession)
		{
			RunPcHardwareBenchmarkInternal(World, /*bForceRerun=*/false, /*bApplyIfAuto=*/false, nullptr);
		}
	}

	const int32 BenchQ = GetEffectivePcBenchmarkQuality(World);
	const UwhGraphics::Settings S = UwhGraphics::Resolve(Plat, GSnkGraphicsSaved, DefaultQ, BenchQ);
	const UwhGraphics::Preset Eff = UwhGraphics::EffectivePreset(Plat, GSnkGraphicsSaved, DefaultQ, BenchQ);

	// In Editor / PIE with Preset=Auto (no overrides) and DefaultQuality unset (-1),
	// leave engine/user CVars, sun light function, and 1.0 detail distance untouched; if we wrote earlier, restore them.
	if (!UwhGraphics::IsPhone(Plat)
		&& IsPcEditorOrPie(World)
		&& DefaultQ < 0
		&& GSnkGraphicsSaved.SelectedPreset == UwhGraphics::Preset::Auto
		&& !GSnkGraphicsSaved.HasAnyOverride())
	{
		const int32 Restored = RestoreSavedCVars();
		RestoreCausticLightIfCached(World);
		RestoreQualityMpcIfSaved(World);
		GSnkActivePawnDetailMultiplier = 1.0f;
		GSnkActiveSceneryMinimal = false;
		ApplySceneryToWorld(World, false);
		UE_LOG(LogSnorkeler, Log,
			TEXT("[Graphics] passthrough preset=auto (plat=%d defaultQ=%d restored=%d) detail=1.00x scenery=full"),
			static_cast<int32>(Plat),
			DefaultQ,
			Restored);
		return;
	}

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
		// Map AntiAliasingQuality to UE AA method on PC: 0=Off, 1=FXAA, 2/3=TSR (UE 5.8 default).
		const int32 AaMethod = (S.AntiAliasingQuality <= 0) ? 0 : (S.AntiAliasingQuality == 1 ? 1 : 4);
		SetCVarInt(TEXT("r.AntiAliasingMethod"), AaMethod);
		ApplyCausticLightFunction(World, S.CausticLightFunction);
	}

	SetCVarFloat(TEXT("t.MaxFPS"), static_cast<float>(S.FrameCap));
	SetCVarInt(TEXT("sg.ShadowQuality"), S.ShadowQuality);
	// Hard floor at 1: PostProcessQuality 0 disables enough of the post chain that PP_Underwater breaks.
	SetCVarInt(TEXT("sg.PostProcessQuality"), FMath::Max(1, S.PostProcessQuality));
	SetCVarInt(TEXT("sg.AntiAliasingQuality"), S.AntiAliasingQuality);

	ApplyQualityMpc(World, S.Water, S.LightShaftSamples);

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

static void SeedCustomIfPcAuto(const UWorld* World)
{
	const UwhGraphics::Platform Plat = USnorkelerGraphicsSettings::GetCurrentPlatform(World);
	if (!UwhGraphics::IsPhone(Plat)
		&& GSnkGraphicsSaved.SelectedPreset == UwhGraphics::Preset::Auto
		&& !GSnkGraphicsSaved.HasAnyOverride())
	{
		GSnkGraphicsSaved = UwhGraphics::SeedCustomFromActive(Plat, USnorkelerGraphicsSettings::GetActiveSettings(World));
	}
}

void USnorkelerGraphicsSettings::SetRenderScale(UWorld* World, float RawScale, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	GSnkGraphicsSaved.RenderScale = UwhGraphics::SanitizeRenderScale(Plat, RawScale);
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetFrameCap(UWorld* World, int32 RawFps, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	GSnkGraphicsSaved.FrameCap = UwhGraphics::SanitizeFrameCap(RawFps);
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetShadowQuality(UWorld* World, int32 Quality, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	GSnkGraphicsSaved.ShadowQuality = FMath::Clamp(Quality, 0, UwhGraphics::IsPhone(Plat) ? 2 : 3);
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetWaterQuality(UWorld* World, UwhGraphics::WaterQuality Water, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	GSnkGraphicsSaved.Water = Water;
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetPawnDetailMultiplier(UWorld* World, float Multiplier, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	GSnkGraphicsSaved.PawnDetailMultiplier = FMath::Clamp(Multiplier, 0.25f, 2.0f);
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetSceneryQuality(UWorld* World, UwhGraphics::SceneryQuality Scenery, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	GSnkGraphicsSaved.Scenery = Scenery;
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetLumenEnabled(UWorld* World, bool bEnabled, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	if (UwhGraphics::IsPhone(Plat)) { return; }
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	const int32 Level = bEnabled ? 2 : 0;
	GSnkGraphicsSaved.GlobalIlluminationQuality = Level;
	GSnkGraphicsSaved.ReflectionQuality = Level;
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}

void USnorkelerGraphicsSettings::SetAntiAliasingQuality(UWorld* World, int32 Quality, bool bSaveChoice)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	LoadGraphicsOnce(Plat);
	SeedCustomIfPcAuto(World);
	GSnkGraphicsSaved.AntiAliasingQuality = FMath::Clamp(Quality, 0, UwhGraphics::IsPhone(Plat) ? 2 : 3);
	if (bSaveChoice) { SaveGraphicsToIni(Plat); }
	Apply(World);
}
TArray<int32> USnorkelerGraphicsSettings::GetSupportedFrameRates(const UWorld* World)
{
	const UwhGraphics::Platform Plat = GetCurrentPlatform(World);
	const int32 MaxHz = FPlatformMisc::GetMaxRefreshRate();
	const std::vector<int> StdRates = UwhGraphics::SupportedFrameRatesForDisplay(Plat, MaxHz);
	TArray<int32> Out;
	Out.Reserve(static_cast<int32>(StdRates.size()));
	for (int Rate : StdRates) { Out.Add(Rate); }
	return Out;
}

USnorkelerGameUserSettings::USnorkelerGameUserSettings(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	bEnableScalabilitySettings = false;
}

void USnorkelerGameUserSettings::LoadSettings(bool bForceReload)
{
	// If a player already has [/Script/Engine.GameUserSettings] from before this
	// subclass existed and no subclass section yet, seed from the base section first.
	if (GConfig && !GConfig->DoesSectionExist(*GetClass()->GetPathName(), GGameUserSettingsIni)
		&& GConfig->DoesSectionExist(TEXT("/Script/Engine.GameUserSettings"), GGameUserSettingsIni))
	{
		LoadConfig(UGameUserSettings::StaticClass(), *GGameUserSettingsIni);
	}
	Super::LoadSettings(bForceReload);
	bEnableScalabilitySettings = false;
}

void USnorkelerGameUserSettings::SaveSettings()
{
	// While a resolution confirmation is open, write the last confirmed resolution and
	// window mode to disk while leaving the live object on the unconfirmed preview mode.
	// That way VSync/WindowMode saves or engine shutdown (PreExit) never persist an
	// unconfirmed mode, and pressing KEEP still saves what is currently on screen.
	if (GSnkResConfirmPending && GSnkPendingPrevRes.X > 0 && GSnkPendingPrevRes.Y > 0)
	{
		const FIntPoint LiveRes = GetScreenResolution();
		const EWindowMode::Type LiveMode = GetFullscreenMode();
		SetScreenResolution(GSnkPendingPrevRes);
		SetFullscreenMode(GSnkPendingPrevMode);
		Super::SaveSettings();
		SetScreenResolution(LiveRes);
		SetFullscreenMode(LiveMode);
		return;
	}
	Super::SaveSettings();
}

bool USnorkelerGraphicsSettings::GetVSyncEnabled()
{
	const UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	return GUS ? GUS->IsVSyncEnabled() : false;
}

void USnorkelerGraphicsSettings::SetVSyncEnabled(bool bEnable)
{
	if (!ShouldApplyGraphics()) { return; }
	UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!GUS) { return; }
	GUS->SetVSyncEnabled(bEnable);
	FString ConfigSection = TEXT("SystemSettings");
#if WITH_EDITOR
	if (GIsEditor) { ConfigSection = TEXT("SystemSettingsEditor"); }
#endif
	int32 UnusedVSync = 0;
	if (!GConfig || !GConfig->GetInt(*ConfigSection, TEXT("r.Vsync"), UnusedVSync, GEngineIni))
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync")))
		{
			Var->Set(bEnable ? 1 : 0, ECVF_SetByGameSetting);
		}
	}
	GUS->SaveSettings();
}

EWindowMode::Type USnorkelerGraphicsSettings::GetWindowMode()
{
	const UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	return GUS ? GUS->GetFullscreenMode() : EWindowMode::Windowed;
}

void USnorkelerGraphicsSettings::SetWindowMode(EWindowMode::Type Mode)
{
	if (!ShouldApplyGraphics()) { return; }
	UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!GUS) { return; }
	GUS->SetFullscreenMode(Mode);
	GUS->ApplyResolutionSettings(false);
	if (!GSnkResConfirmPending)
	{
		GUS->ConfirmVideoMode();
	}
	GUS->SaveSettings();
}

FIntPoint USnorkelerGraphicsSettings::GetScreenResolution()
{
	const UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (GUS)
	{
		const FIntPoint Res = GUS->GetScreenResolution();
		if (Res.X > 0 && Res.Y > 0) { return Res; }
	}
	return FIntPoint(1280, 720);
}

TArray<FIntPoint> USnorkelerGraphicsSettings::GetSupportedResolutions()
{
	TArray<FIntPoint> Raw;
	UKismetSystemLibrary::GetSupportedFullscreenResolutions(Raw);
	TArray<FIntPoint> Filtered;
	for (const FIntPoint& Res : Raw)
	{
		if (Res.X >= 1280 && Res.Y >= 720 && !Filtered.Contains(Res)) { Filtered.Add(Res); }
	}
	if (Filtered.Num() == 0)
	{
		Filtered = { FIntPoint(1280, 720), FIntPoint(1600, 900), FIntPoint(1920, 1080), FIntPoint(2560, 1440), FIntPoint(3840, 2160) };
	}
	const FIntPoint Current = GetScreenResolution();
	if (Current.X > 0 && Current.Y > 0 && !Filtered.Contains(Current)) { Filtered.Add(Current); }
	Filtered.Sort([](const FIntPoint& A, const FIntPoint& B) { return (A.X != B.X) ? (A.X < B.X) : (A.Y < B.Y); });
	return Filtered;
}

void USnorkelerGraphicsSettings::SetScreenResolutionPending(FIntPoint NewResolution, float ConfirmSeconds)
{
	if (!ShouldApplyGraphics() || NewResolution.X <= 0 || NewResolution.Y <= 0) { return; }
	UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!GUS) { return; }
	if (!GSnkResConfirmPending)
	{
		GSnkPendingPrevRes = GetScreenResolution();
		GSnkPendingPrevMode = GUS->GetFullscreenMode();
		GUS->ConfirmVideoMode();
	}
	GUS->SetScreenResolution(NewResolution);
	GUS->ApplyResolutionSettings(false);
	GSnkResConfirmPending = true;
	GSnkResConfirmDeadline = FPlatformTime::Seconds() + FMath::Max(3.0, static_cast<double>(ConfirmSeconds));
}

void USnorkelerGraphicsSettings::ConfirmPendingResolution()
{
	if (!GSnkResConfirmPending) { return; }
	GSnkResConfirmPending = false;
	GSnkResConfirmDeadline = 0.0;
	if (UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr)
	{
		GUS->ConfirmVideoMode();
		GUS->SaveSettings();
	}
}

void USnorkelerGraphicsSettings::RevertPendingResolution()
{
	if (!GSnkResConfirmPending) { return; }
	GSnkResConfirmPending = false;
	GSnkResConfirmDeadline = 0.0;
	if (UGameUserSettings* GUS = GEngine ? GEngine->GetGameUserSettings() : nullptr)
	{
		if (GSnkPendingPrevRes.X > 0 && GSnkPendingPrevRes.Y > 0)
		{
			GUS->SetScreenResolution(GSnkPendingPrevRes);
			GUS->SetFullscreenMode(GSnkPendingPrevMode);
			GUS->ApplyResolutionSettings(false);
			GUS->ConfirmVideoMode();
			GUS->SaveSettings();
		}
	}
}

bool USnorkelerGraphicsSettings::IsResolutionConfirmPending() { return GSnkResConfirmPending; }

float USnorkelerGraphicsSettings::GetResolutionConfirmRemainingSeconds()
{
	return GSnkResConfirmPending ? static_cast<float>(FMath::Max(0.0, GSnkResConfirmDeadline - FPlatformTime::Seconds())) : 0.f;
}

bool USnorkelerGraphicsSettings::TickResolutionConfirm()
{
	if (!GSnkResConfirmPending) { return false; }
	if (FPlatformTime::Seconds() >= GSnkResConfirmDeadline)
	{
		RevertPendingResolution();
		return true;
	}
	return false;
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
		TArray<TWeakObjectPtr<UPrimitiveComponent>>& Records = State.HiddenVenueComps.FindOrAdd(Venue);
		if (bVenueJustReset)
		{
			// SetVenue just re-applied Full visibility for DeckParts/Outdoor/Indoor/Beach/OutdoorTexts,
			// but does not re-show DeckTexts (DeckMarking_*) because they are venue-independent.
			// Keep DeckMarking records so restoring Full brings them back after a venue switch.
			Records.RemoveAll([](const TWeakObjectPtr<UPrimitiveComponent>& CompPtr)
			{
				UPrimitiveComponent* Comp = CompPtr.Get();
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

	FString MpcSummary = TEXT("mpc=<missing>");
	if (World)
	{
		if (UMaterialParameterCollection* Mpc = LoadQualityMpc())
		{
			if (UMaterialParameterCollectionInstance* Inst = World->GetParameterCollectionInstance(Mpc))
			{
				float WVal = -1.0f;
				float SVal = -1.0f;
				Inst->GetScalarParameterValue(SnkMpcWaterQualityName, WVal);
				Inst->GetScalarParameterValue(SnkMpcLightShaftSamplesName, SVal);
				MpcSummary = FString::Printf(TEXT("mpc(water=%.0f shafts=%.0f)"), WVal, SVal);
			}
		}
	}

	UE_LOG(LogSnorkeler, Log,
		TEXT("[Graphics] status preset=%hs plat=%d defaultQ=%d water=%hs shafts=%d %s caustic=%d detail=%.2fx scenery=%hs | %s %s %s %s %s %s %s %s"),
		UwhGraphics::PresetToken(Eff),
		static_cast<int32>(Plat),
		DefaultQ,
		UwhGraphics::WaterToken(S.Water),
		S.LightShaftSamples,
		*MpcSummary,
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
