// Underwater Hockey - Club Pool at Night venue (ASnorkelerVenue::BuildNight / ApplyNightWorldLook).
// Kept in its own translation unit so edits to SnorkelerVenue.cpp stay minimal.
#include "SnorkelerVenue.h"
#include "PoolSnorkeler.h"

#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	// Outer deck shell (same fixed footprint as BuildOutdoor / BuildIndoor / BuildBeach).
	constexpr double SnkNightDeckX0 = -630.0;
	constexpr double SnkNightDeckX1 = 5630.0;
	constexpr double SnkNightDeckY0 = -630.0;
	constexpr double SnkNightDeckY1 = 3130.0;
	constexpr double SnkNightGroundZ = -20.0;

	/** Adds an instanced BasicShapes/Plane quad (100x100 cm in local XY, normal +Z) for M_SoftGlow. */
	void SnkNightAddGlowQuad(UInstancedStaticMeshComponent* GlowPart, const FVector& Centre,
		double SizeXCm, double SizeYCm, const FRotator& Rot = FRotator::ZeroRotator)
	{
		if (!GlowPart) { return; }
		GlowPart->AddInstance(FTransform(Rot, Centre, FVector(SizeXCm / 100.0, SizeYCm / 100.0, 1.0)), true);
	}

	UMaterialInstanceDynamic* SnkNightMakeGlowMID(UObject* Outer, UMaterialInterface* SoftGlowBase,
		TArray<TObjectPtr<UMaterialInstanceDynamic>>& BuiltMaterials,
		const FLinearColor& Color, float Strength, float FalloffPower, float RectMode)
	{
		if (!SoftGlowBase) { return nullptr; }
		UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(SoftGlowBase, Outer);
		if (!MID) { return nullptr; }
		MID->SetVectorParameterValue(TEXT("GlowColor"), Color);
		MID->SetScalarParameterValue(TEXT("GlowStrength"), Strength);
		MID->SetScalarParameterValue(TEXT("FalloffPower"), FalloffPower);
		MID->SetScalarParameterValue(TEXT("RectMode"), RectMode);
		BuiltMaterials.Add(MID);
		return MID;
	}
}

#if !UE_BUILD_SHIPPING
TArray<FVector> ASnorkelerVenue::GetNightDeckLightPositionsForTest() const
{
	TArray<FVector> Out;
	// First 4 NightLights are underwater; the remaining 6 are the mast-aligned deck lights.
	for (int32 i = 4; i < NightLights.Num(); ++i)
	{
		if (IsValid(NightLights[i]))
		{
			Out.Add(NightLights[i]->GetComponentLocation());
		}
	}
	return Out;
}
#endif

void ASnorkelerVenue::BeginSkyCaptureFlush(float SettledSkyIntensity, bool bDeferIntensity)
{
	USkyLightComponent* Sky = Snapshot.SkyLight.Get();
	UWorld* World = GetWorld();
	if (!Sky || !World || !FApp::CanEverRender() || !Sky->IsRealTimeCaptureEnabled())
	{
		bPendingSettledSkyIntensity = false;
		// No capture to wait for, so a held intensity must become the settled one now.
		if (bDeferIntensity && Sky)
		{
			Sky->Intensity = SettledSkyIntensity;
			Sky->MarkRenderStateDirty();
		}
		return;
	}

	const bool bEs31 = World->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1;
	if (IConsoleVariable* TimeSliceCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkyLight.RealTimeReflectionCapture.TimeSlice")))
	{
		if (!bHasSavedSkyTimeSlice)
		{
			SavedSkyTimeSlice = TimeSliceCVar->GetInt();
			bHasSavedSkyTimeSlice = true;
		}
		if (TimeSliceCVar->GetInt() != 0)
		{
			TimeSliceCVar->Set(0, ECVF_SetByCode);
		}
	}

	// PC updates real-time sky irradiance synchronously on the full capture frame (2 frames safety margin).
	// ES3.1 enqueues an async GPU readback (MobileSkyLightRealTimeCaptureIrradianceReadBackQueries),
	// so 4 full-capture frames flush any queued daytime readbacks before applying Night's 4.6x intensity.
	SkyCaptureFlushFrames = bEs31 ? 4 : 2;
	bPendingSettledSkyIntensity = bDeferIntensity;
	PendingSettledSkyIntensity = SettledSkyIntensity;
	SetActorTickEnabled(true);
}

void ASnorkelerVenue::RestoreSkyCaptureTimeSlice()
{
	if (bHasSavedSkyTimeSlice)
	{
		if (IConsoleVariable* TimeSliceCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SkyLight.RealTimeReflectionCapture.TimeSlice")))
		{
			TimeSliceCVar->Set(SavedSkyTimeSlice, ECVF_SetByCode);
		}
		bHasSavedSkyTimeSlice = false;
	}
	SkyCaptureFlushFrames = 0;
	bPendingSettledSkyIntensity = false;
	SetActorTickEnabled(false);
}

void ASnorkelerVenue::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (SkyCaptureFlushFrames <= 0)
	{
		RestoreSkyCaptureTimeSlice();
		return;
	}
	--SkyCaptureFlushFrames;
	if (SkyCaptureFlushFrames == 0)
	{
		if (bPendingSettledSkyIntensity)
		{
			if (USkyLightComponent* Sky = Snapshot.SkyLight.Get())
			{
				Sky->Intensity = PendingSettledSkyIntensity;
				Sky->MarkRenderStateDirty();
			}
			bPendingSettledSkyIntensity = false;
		}
		RestoreSkyCaptureTimeSlice();
	}
}

void ASnorkelerVenue::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RestoreSkyCaptureTimeSlice();
	Super::EndPlay(EndPlayReason);
}

void ASnorkelerVenue::ApplyUnderwaterPostProcessForVenue(EUwhVenue NewVenue)
{
	UWorld* World = GetWorld();
	if (!World) { return; }

	const bool bNight = (NewVenue == EUwhVenue::Night);

	if (bNight && !UnderwaterPPMID)
	{
		UMaterialInterface* BasePP = OriginalUnderwaterPP.Get();
		if (!BasePP)
		{
			BasePP = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/PP_Underwater.PP_Underwater"));
			OriginalUnderwaterPP = BasePP;
		}
		if (BasePP)
		{
			UnderwaterPPMID = UMaterialInstanceDynamic::Create(BasePP, this);
		}
	}

	if (bNight && UnderwaterPPMID)
	{
		// Night underwater: no sun shafts, no sun glow, weak soft ripples only, rich evening cyan
		// tint so the floor stays darker than white-team swimmers while black team and puck stay crisp.
		UnderwaterPPMID->SetScalarParameterValue(TEXT("ShaftStrength"), 0.0f);
		UnderwaterPPMID->SetScalarParameterValue(TEXT("SunGlow"), 0.0f);
		UnderwaterPPMID->SetScalarParameterValue(TEXT("CausticStrength"), 0.08f);
		UnderwaterPPMID->SetScalarParameterValue(TEXT("CausticDispersion"), 0.015f);
		UnderwaterPPMID->SetVectorParameterValue(TEXT("FogUp"), FLinearColor(0.04f, 0.23f, 0.36f, 1.f));
		UnderwaterPPMID->SetVectorParameterValue(TEXT("FogDeep"), FLinearColor(0.015f, 0.09f, 0.18f, 1.f));
		UnderwaterPPMID->SetVectorParameterValue(TEXT("AbsorbDistance"), FLinearColor(900.f, 2200.f, 3000.f, 1.f));
	}

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (!IsValid(Actor)) { continue; }
		TInlineComponentArray<UCameraComponent*> Cams;
		Actor->GetComponents(Cams);
		for (UCameraComponent* Cam : Cams)
		{
			if (!IsValid(Cam)) { continue; }
			for (FWeightedBlendable& WB : Cam->PostProcessSettings.WeightedBlendables.Array)
			{
				UMaterialInterface* Mat = Cast<UMaterialInterface>(WB.Object);
				if (!Mat) { continue; }
				const UMaterial* Base = Mat->GetBaseMaterial();
				const FString Name = Base ? Base->GetName() : Mat->GetName();
				if (!Name.Contains(TEXT("PP_Underwater"))) { continue; }
				if (!OriginalUnderwaterPP.IsValid() && !Mat->IsA<UMaterialInstanceDynamic>())
				{
					OriginalUnderwaterPP = Mat;
				}
				if (bNight && UnderwaterPPMID)
				{
					WB.Object = UnderwaterPPMID;
				}
				else if (!bNight && OriginalUnderwaterPP.IsValid())
				{
					WB.Object = OriginalUnderwaterPP.Get();
				}
			}
		}
	}
}

void ASnorkelerVenue::ApplyNightWorldLook()
{
	UWorld* World = GetWorld();
	const bool bEs31 = World && World->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1;

	// Night sky: remove the sun disc, shadows, and caustic light function; keep a low evening
	// ambient directional level so horizontal deck/floor do not read as daylight.
	// Note: the level's DirectionalLight is not Movable, so we do not rotate it.
	if (UDirectionalLightComponent* Sun = Snapshot.Sun.Get())
	{
		Sun->SetAtmosphereSunLight(false);
		Sun->SetCastShadows(false);
		Sun->SetLightFunctionMaterial(nullptr);
		Sun->Intensity = Snapshot.SunIntensity * (bEs31 ? 0.13f : 0.07f);
		Sun->LightColor = FLinearColor(0.76f, 0.90f, 1.0f).ToFColor(true);
		Sun->MarkRenderStateDirty();
	}
	if (USkyAtmosphereComponent* Atmos = Snapshot.SkyAtmosphere.Get())
	{
		Atmos->SetSkyLuminanceFactor(FLinearColor(0.018f, 0.038f, 0.115f));
		Atmos->SetRayleighScatteringScale(0.015f);
		Atmos->SetMieScatteringScale(0.001f);
	}
	// SkyLight has RealTimeCapture=true, so capturing the 0.018..0.115 night sky makes its cubemap
	// very dim, and its default black lower hemisphere leaves vertical/back-facing surfaces
	// (referees, scoreboard, fence, clubhouse, masts) near black on ES3.1 where there is no Lumen GI
	// or dynamic point lights. Raising SkyLight intensity and setting a non-black lower hemisphere
	// bounce restores clear floodlit readability on ES3.1 while keeping the dark night sky.
	if (USkyLightComponent* Sky = Snapshot.SkyLight.Get())
	{
		Sky->bLowerHemisphereIsBlack = true;
		Sky->SetLowerHemisphereColor(bEs31
			? FLinearColor(0.32f, 0.40f, 0.48f)
			: FLinearColor(0.11f, 0.17f, 0.24f));
		const float SettledIntensity = Snapshot.SkyIntensity * (bEs31 ? 4.6f : 1.15f);
		// On ES3.1, real-time sky light irradiance readback is async (1-3 frames behind). Hold a low
		// initial intensity matching the old daytime cubemap until the non-time-sliced capture flushes
		// the mobile readback queue, preventing a pale-blue daylight flash on Outdoor -> Night.
		const bool bDeferEs31Intensity = bEs31 && (PreviousVenue != EUwhVenue::Night);
		Sky->Intensity = bDeferEs31Intensity ? (Snapshot.SkyIntensity * 0.35f) : SettledIntensity;
		Sky->LightColor = FLinearColor(0.78f, 0.88f, 1.0f).ToFColor(true);
		Sky->MarkRenderStateDirty();
		BeginSkyCaptureFlush(SettledIntensity, bDeferEs31Intensity);
	}
	if (UExponentialHeightFogComponent* HeightFog = Snapshot.Fog.Get())
	{
		HeightFog->SetFogDensity(Snapshot.FogDensity * 0.42f);
		HeightFog->SetStartDistance(1800.f);
		HeightFog->SetFogInscatteringColor(FLinearColor(0.035f, 0.065f, 0.14f, 1.f));
	}
	if (APostProcessVolume* PPV = Snapshot.GlobalPP.Get())
	{
		PPV->Settings.bOverride_AutoExposureMinBrightness = true;
		PPV->Settings.AutoExposureMinBrightness = 1.40f;
		PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
		PPV->Settings.AutoExposureMaxBrightness = 2.0f;
	}

	for (int32 Index = 0; Index < Snapshot.Clouds.Num(); ++Index)
	{
		if (USceneComponent* Cloud = Snapshot.Clouds[Index].Get())
		{
			Cloud->SetVisibility(false);
		}
	}
	for (int32 Index = 0; Index < Snapshot.Ground.Num(); ++Index)
	{
		if (UStaticMeshComponent* Grass = Snapshot.Ground[Index].Get())
		{
			Grass->SetVisibility(false);
		}
	}

	if (UStaticMeshComponent* WaterPlane = Snapshot.Water.Get())
	{
		UMaterialInterface* Original = Snapshot.WaterMaterial.Get();
		if (Original)
		{
			if (!WaterMID) { WaterMID = UMaterialInstanceDynamic::Create(Original, this); }
			if (WaterMID)
			{
				WaterMID->ClearParameterValues();
				WaterMID->SetVectorParameterValue(TEXT("SkyHorizonColor"), FLinearColor(0.025f, 0.06f, 0.14f, 1.f));
				WaterMID->SetVectorParameterValue(TEXT("SkyZenithColor"), FLinearColor(0.01f, 0.025f, 0.07f, 1.f));
				WaterMID->SetScalarParameterValue(TEXT("SkyStrength"), 0.55f);
				WaterMID->SetScalarParameterValue(TEXT("GlitterStrength"), 0.0f);
				WaterMID->SetScalarParameterValue(TEXT("SunUnderStrength"), 0.0f);
				WaterMID->SetVectorParameterValue(TEXT("WaterColor"), FLinearColor(0.06f, 0.48f, 0.64f, 1.f));
				WaterMID->SetVectorParameterValue(TEXT("SnellColor"), FLinearColor(0.12f, 0.44f, 0.60f, 1.f));
				WaterMID->SetScalarParameterValue(TEXT("SnellStrength"), 2.0f);
				WaterMID->SetVectorParameterValue(TEXT("TirFloorColor"), FLinearColor(0.14f, 0.50f, 0.64f, 1.f));
				WaterMID->SetScalarParameterValue(TEXT("TirStrength"), 0.48f);
				if (WaterPlane->GetMaterial(0) != WaterMID) { WaterPlane->SetMaterial(0, WaterMID); }
			}
		}
	}
}

void ASnorkelerVenue::RebuildNightPoolLights(const FBox& PoolBox)
{
	if (!CubeMesh || !CylinderMesh) { return; }

	UStaticMesh* const GlowQuadMesh = PlaneMesh ? PlaneMesh.Get() : CubeMesh.Get();
	UMaterialInterface* const Plastic = LoadMaterial(PlasticMaterial);
	UMaterialInterface* const Metal = LoadMaterial(MetalMaterial);

	// Soft-load M_SoftGlow once with graceful fallback (no crash if missing).
	UMaterialInterface* SoftGlowBase = SoftGlowMaterial.LoadSynchronous();
	if (!SoftGlowBase)
	{
		static bool bLoggedMissingSoftGlow = false;
		if (!bLoggedMissingSoftGlow)
		{
			bLoggedMissingSoftGlow = true;
			UE_LOG(LogSnorkeler, Warning, TEXT("[Venue] %s missing; night additive glows skipped"), *SoftGlowMaterial.ToString());
		}
	}

	// Create reusable MIDs once so repeated pool-size switches never grow BuiltMaterials.
	if (!NightLensMID && Plastic)
	{
		NightLensMID = Cast<UMaterialInstanceDynamic>(MakeTint(Plastic, FLinearColor(0.75f, 0.98f, 1.0f), 0.10f));
	}
	if (!NightFloodHeadMID && Plastic)
	{
		NightFloodHeadMID = Cast<UMaterialInstanceDynamic>(MakeTint(Plastic, FLinearColor(1.0f, 0.95f, 0.80f), 0.10f));
	}
	if (SoftGlowBase)
	{
		if (!NightUwCoreMID)
		{
			NightUwCoreMID = SnkNightMakeGlowMID(this, SoftGlowBase, BuiltMaterials,
				FLinearColor(0.80f, 0.98f, 1.0f, 1.f), 3.2f, 3.6f, 0.0f);
		}
		if (!NightUwHaloMID)
		{
			NightUwHaloMID = SnkNightMakeGlowMID(this, SoftGlowBase, BuiltMaterials,
				FLinearColor(0.18f, 0.84f, 1.0f, 1.f), 1.15f, 2.3f, 0.0f);
		}
		if (!NightDeckGlowMID)
		{
			NightDeckGlowMID = SnkNightMakeGlowMID(this, SoftGlowBase, BuiltMaterials,
				FLinearColor(1.0f, 0.78f, 0.42f, 1.f), 0.48f, 2.5f, 0.0f);
		}
		if (!NightFloodHaloMID)
		{
			NightFloodHaloMID = SnkNightMakeGlowMID(this, SoftGlowBase, BuiltMaterials,
				FLinearColor(1.0f, 0.86f, 0.56f, 1.f), 1.05f, 2.8f, 0.0f);
		}
	}

	// Reuse the pool-dependent ISM components (ClearInstances instead of DestroyComponent + NewObject)
	// so component count stays constant across repeated pool-size switches.
	// Slots: 0=Bezel, 1=Lens, 2=MastPole, 3=MastFrame, 4=FloodHead, 5=UwCore, 6=UwHalo, 7=DeckGlow, 8=FloodHalo.
	if (NightPoolParts.Num() == 0)
	{
		MakePart(NightPoolParts, TEXT("NightLampBezel"), CubeMesh, Metal, false);
		MakePart(NightPoolParts, TEXT("NightLampLens"), CubeMesh, NightLensMID ? static_cast<UMaterialInterface*>(NightLensMID) : Plastic, false);
		MakePart(NightPoolParts, TEXT("NightMastPole"), CylinderMesh, Metal, false);
		MakePart(NightPoolParts, TEXT("NightMastFrame"), CubeMesh, Metal, false);
		MakePart(NightPoolParts, TEXT("NightFloodHead"), CubeMesh, NightFloodHeadMID ? static_cast<UMaterialInterface*>(NightFloodHeadMID) : Plastic, false);
		if (NightUwCoreMID)    { MakePart(NightPoolParts, TEXT("NightUwLampCore"), GlowQuadMesh, NightUwCoreMID, false); }
		if (NightUwHaloMID)    { MakePart(NightPoolParts, TEXT("NightUwLampHalo"), GlowQuadMesh, NightUwHaloMID, false); }
		if (NightDeckGlowMID)  { MakePart(NightPoolParts, TEXT("NightDeckGlow"),   GlowQuadMesh, NightDeckGlowMID, false); }
		if (NightFloodHaloMID) { MakePart(NightPoolParts, TEXT("NightFloodHalo"),  GlowQuadMesh, NightFloodHaloMID, false); }
		FinishParts(NightPoolParts);
	}
	else
	{
		for (UInstancedStaticMeshComponent* Part : NightPoolParts)
		{
			if (IsValid(Part)) { Part->ClearInstances(); }
		}
	}

	UInstancedStaticMeshComponent* const Bezel     = NightPoolParts.IsValidIndex(0) ? NightPoolParts[0].Get() : nullptr;
	UInstancedStaticMeshComponent* const Lens      = NightPoolParts.IsValidIndex(1) ? NightPoolParts[1].Get() : nullptr;
	UInstancedStaticMeshComponent* const MastPole  = NightPoolParts.IsValidIndex(2) ? NightPoolParts[2].Get() : nullptr;
	UInstancedStaticMeshComponent* const MastFrame = NightPoolParts.IsValidIndex(3) ? NightPoolParts[3].Get() : nullptr;
	UInstancedStaticMeshComponent* const FloodHead = NightPoolParts.IsValidIndex(4) ? NightPoolParts[4].Get() : nullptr;
	UInstancedStaticMeshComponent* const UwCore    = NightPoolParts.IsValidIndex(5) ? NightPoolParts[5].Get() : nullptr;
	UInstancedStaticMeshComponent* const UwHalo    = NightPoolParts.IsValidIndex(6) ? NightPoolParts[6].Get() : nullptr;
	UInstancedStaticMeshComponent* const DeckGlow  = NightPoolParts.IsValidIndex(7) ? NightPoolParts[7].Get() : nullptr;
	UInstancedStaticMeshComponent* const FloodHalo = NightPoolParts.IsValidIndex(8) ? NightPoolParts[8].Get() : nullptr;

	const double MinX = PoolBox.Min.X;
	const double MaxX = PoolBox.Max.X;
	const double MinY = PoolBox.Min.Y;
	const double MaxY = PoolBox.Max.Y;
	const double SpanX = MaxX - MinX;
	const double LampZ = -140.0;
	const int32 LampsPerLongWall = (SpanX > 3500.0) ? 6 : 4;

	for (int32 i = 0; i < LampsPerLongWall; ++i)
	{
		const double X = MinX + SpanX * (static_cast<double>(i) + 0.5) / static_cast<double>(LampsPerLongWall);
		// South wall recessed underwater lamp: bezel + bright core + large soft radial halo
		AddBox(Bezel, FVector(X, MinY + 1.5, LampZ), FVector(38.0, 3.0, 22.0));
		AddBox(Lens,  FVector(X, MinY + 3.0, LampZ), FVector(28.0, 1.5, 14.0));
		SnkNightAddGlowQuad(UwCore, FVector(X, MinY + 4.5, LampZ), 60.0, 42.0, FRotator(0.f, 0.f, 90.f));
		SnkNightAddGlowQuad(UwHalo, FVector(X, MinY + 5.5, LampZ), 260.0, 200.0, FRotator(0.f, 0.f, 90.f));

		// North wall recessed underwater lamp
		AddBox(Bezel, FVector(X, MaxY - 1.5, LampZ), FVector(38.0, 3.0, 22.0));
		AddBox(Lens,  FVector(X, MaxY - 3.0, LampZ), FVector(28.0, 1.5, 14.0));
		SnkNightAddGlowQuad(UwCore, FVector(X, MaxY - 4.5, LampZ), 60.0, 42.0, FRotator(0.f, 0.f, -90.f));
		SnkNightAddGlowQuad(UwHalo, FVector(X, MaxY - 5.5, LampZ), 260.0, 200.0, FRotator(0.f, 0.f, -90.f));
	}

	// Two lamps on each end wall
	for (int32 i = 0; i < 2; ++i)
	{
		const double Y = MinY + (MaxY - MinY) * (static_cast<double>(i) + 0.5) / 2.0;
		AddBox(Bezel, FVector(MinX + 1.5, Y, LampZ), FVector(3.0, 38.0, 22.0));
		AddBox(Lens,  FVector(MinX + 3.0, Y, LampZ), FVector(1.5, 28.0, 14.0));
		SnkNightAddGlowQuad(UwCore, FVector(MinX + 4.5, Y, LampZ), 42.0, 60.0, FRotator(90.f, 0.f, 0.f));
		SnkNightAddGlowQuad(UwHalo, FVector(MinX + 5.5, Y, LampZ), 200.0, 260.0, FRotator(90.f, 0.f, 0.f));

		AddBox(Bezel, FVector(MaxX - 1.5, Y, LampZ), FVector(3.0, 38.0, 22.0));
		AddBox(Lens,  FVector(MaxX - 3.0, Y, LampZ), FVector(1.5, 28.0, 14.0));
		SnkNightAddGlowQuad(UwCore, FVector(MaxX - 4.5, Y, LampZ), 42.0, 60.0, FRotator(-90.f, 0.f, 0.f));
		SnkNightAddGlowQuad(UwHalo, FVector(MaxX - 5.5, Y, LampZ), 200.0, 260.0, FRotator(-90.f, 0.f, 0.f));
	}

	// 6 floodlight masts derived from the active PoolBox (3 south, 3 north) so both 50 m and 25 m
	// pools have masts and lights aligned with the pool edges.
	NightMastPositions.Reset();
	const double MastFracX[3] = { 0.13, 0.50, 0.87 };
	const double SouthMastY = FMath::Max(SnkNightDeckY0 + 55.0, MinY - 560.0);
	const double NorthMastY = FMath::Min(SnkNightDeckY1 - 55.0, MaxY + 560.0);
	const double MastYs[2] = { SouthMastY, NorthMastY };

	for (int32 Side = 0; Side < 2; ++Side)
	{
		const double Y = MastYs[Side];
		const double InwardY = (Side == 0) ? 1.0 : -1.0;
		for (int32 i = 0; i < 3; ++i)
		{
			const double X = MinX + SpanX * MastFracX[i];
			// Keep south centre mast clear of the referees' table reserve (X 2150..2850, Y MinY-450..MinY-80).
			const double PostY = (Side == 0 && i == 1) ? FMath::Max(SnkNightDeckY0 + 25.0, MinY - 560.0) : Y;
			NightMastPositions.Add(FVector(X, PostY, 740.0));

			AddRod(MastPole, FVector(X, PostY, 0.0), FVector(X, PostY, 740.0), 12.0);
			AddBox(MastFrame, FVector(X, PostY + InwardY * 22.0, 740.0), FVector(150.0, 14.0, 14.0));
			for (const double DX : { -48.0, 48.0 })
			{
				AddBox(MastFrame, FVector(X + DX, PostY + InwardY * 32.0, 738.0), FVector(46.0, 24.0, 30.0));
				AddBox(FloodHead, FVector(X + DX, PostY + InwardY * 45.0, 734.0), FVector(40.0, 6.0, 24.0));
				SnkNightAddGlowQuad(FloodHalo, FVector(X + DX, PostY + InwardY * 50.0, 732.0), 100.0, 80.0,
					FRotator(0.f, 0.f, Side == 0 ? 90.f : -90.f));
			}
			// Soft radial warm pool of light on the deck directly beneath each mast (PC + ES3.1).
			SnkNightAddGlowQuad(DeckGlow, FVector(X, PostY + InwardY * 220.0, 1.8), 960.0, 960.0);
		}
	}

	// PC-only non-shadow-casting point lights (r.MobileNumDynamicPointLights=0 on ES3.1 skips them).
	// Created ONCE and moved on subsequent pool-size switches to avoid resource-cleanup hitches.
	UWorld* World = GetWorld();
	const bool bDesktop = World && World->GetFeatureLevel() > ERHIFeatureLevel::ES3_1;
	if (bDesktop)
	{
		TArray<FVector> LightLocs;
		TArray<FLinearColor> LightCols;
		TArray<float> LightIntensities;
		TArray<float> LightRadii;
		LightLocs.Reserve(10);
		LightCols.Reserve(10);
		LightIntensities.Reserve(10);
		LightRadii.Reserve(10);

		// 4 underwater pool lights (2 south, 2 north) - wide soft sources with SpecularScale=0
		// so they never create hard bright spots or specular streaks on the pool floor or belt cam.
		for (const double FracX : { 0.28, 0.72 })
		{
			const double X = MinX + SpanX * FracX;
			LightLocs.Add(FVector(X, MinY + 140.0, -130.0));
			LightCols.Add(FLinearColor(0.45f, 0.86f, 1.0f));
			LightIntensities.Add(4.5f);
			LightRadii.Add(2200.f);

			LightLocs.Add(FVector(X, MaxY - 140.0, -130.0));
			LightCols.Add(FLinearColor(0.45f, 0.86f, 1.0f));
			LightIntensities.Add(4.5f);
			LightRadii.Add(2200.f);
		}

		// 6 warm floodlight deck lights - one at every floodlight mast (matching NightMastPositions).
		for (int32 m = 0; m < NightMastPositions.Num(); ++m)
		{
			const FVector& MP = NightMastPositions[m];
			const double InwardY = (m < 3) ? 1.0 : -1.0;
			LightLocs.Add(FVector(MP.X, MP.Y + InwardY * 120.0, 560.0));
			LightCols.Add(FLinearColor(1.0f, 0.80f, 0.50f));
			LightIntensities.Add(3.6f);
			LightRadii.Add(1650.f);
		}

		if (NightLights.Num() == 0)
		{
			for (int32 idx = 0; idx < LightLocs.Num(); ++idx)
			{
				const FName UniqueName = MakeUniqueObjectName(this, UPointLightComponent::StaticClass(),
					*FString::Printf(TEXT("NightPointLight_%d"), idx));
				UPointLightComponent* PL = NewObject<UPointLightComponent>(this, UniqueName, RF_Transient);
				PL->SetupAttachment(RootComponent);
				PL->SetMobility(EComponentMobility::Movable);
				PL->SetCastShadows(false);
				PL->bUseInverseSquaredFalloff = false;
				PL->LightFalloffExponent = 1.4f;
				PL->SetIntensityUnits(ELightUnits::Unitless);
				PL->SetSpecularScale(0.0f);
				PL->SetSourceRadius(240.0f);
				PL->SetSoftSourceRadius(120.0f);
				PL->SetWorldLocation(LightLocs[idx]);
				PL->SetLightColor(LightCols[idx]);
				PL->SetIntensity(LightIntensities[idx]);
				PL->SetAttenuationRadius(LightRadii[idx]);
				PL->SetVisibility(CurrentVenue == EUwhVenue::Night);
				PL->RegisterComponent();
				AddInstanceComponent(PL);
				NightLights.Add(PL);
			}
		}
		else
		{
			for (int32 idx = 0; idx < NightLights.Num() && idx < LightLocs.Num(); ++idx)
			{
				if (UPointLightComponent* PL = NightLights[idx].Get())
				{
					PL->SetWorldLocation(LightLocs[idx]);
					PL->SetLightColor(LightCols[idx]);
					PL->SetIntensity(LightIntensities[idx]);
					PL->SetAttenuationRadius(LightRadii[idx]);
					PL->SetVisibility(CurrentVenue == EUwhVenue::Night);
				}
			}
		}
	}
}

void ASnorkelerVenue::BuildNight()
{
	if (!CubeMesh || !CylinderMesh) { return; }

	UStaticMesh* const GlowQuadMesh = PlaneMesh ? PlaneMesh.Get() : CubeMesh.Get();
	UMaterialInterface* const Plastic = LoadMaterial(PlasticMaterial);
	UMaterialInterface* const Metal = LoadMaterial(MetalMaterial);
	UMaterialInterface* const SoftGlowBase = SoftGlowMaterial.LoadSynchronous();

	// Dark night club grounds surrounding the outer deck ring (replaces daytime bright grass).
	UInstancedStaticMeshComponent* const Ground = MakePart(NightParts, TEXT("NightGround"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.03f, 0.065f, 0.04f), 0.96f), false);
	AddTiledSpan(Ground, FVector(-20000.0, -20000.0, SnkNightGroundZ - 20.0), FVector(25000.0, SnkNightDeckY0, SnkNightGroundZ), 4000.0);
	AddTiledSpan(Ground, FVector(-20000.0, SnkNightDeckY1, SnkNightGroundZ - 20.0), FVector(25000.0, 22500.0, SnkNightGroundZ), 4000.0);
	AddTiledSpan(Ground, FVector(-20000.0, SnkNightDeckY0, SnkNightGroundZ - 20.0), FVector(SnkNightDeckX0, SnkNightDeckY1, SnkNightGroundZ), 4000.0);
	AddTiledSpan(Ground, FVector(SnkNightDeckX1, SnkNightDeckY0, SnkNightGroundZ - 20.0), FVector(25000.0, SnkNightDeckY1, SnkNightGroundZ), 4000.0);

	// Club perimeter fence: dark charcoal-slate metal posts, top/mid/bottom rails, and dark club
	// infill panels (replaces the plain pale wall).
	UInstancedStaticMeshComponent* const FencePost = MakePart(NightParts, TEXT("NightFencePosts"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.05f, 0.065f, 0.08f), 0.55f), false);
	UInstancedStaticMeshComponent* const FencePanel = MakePart(NightParts, TEXT("NightFencePanels"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.075f, 0.095f, 0.11f), 0.78f), false);
	const double FX0 = SnkNightDeckX0 - 90.0;
	const double FX1 = SnkNightDeckX1 + 90.0;
	const double FY0 = SnkNightDeckY0 - 90.0;
	const double FY1 = SnkNightDeckY1 + 90.0;

	auto AddFenceRunX = [&](double XStart, double XEnd, double Y)
	{
		AddTiledSpan(FencePanel, FVector(XStart, Y - 3.0, 12.0), FVector(XEnd, Y + 3.0, 138.0), 1200.0);
		AddTiledSpan(FencePost,  FVector(XStart, Y - 6.0, 138.0), FVector(XEnd, Y + 6.0, 148.0), 1200.0);
		AddTiledSpan(FencePost,  FVector(XStart, Y - 5.0, 68.0),  FVector(XEnd, Y + 5.0, 76.0), 1200.0);
		AddTiledSpan(FencePost,  FVector(XStart, Y - 6.0, 0.0),   FVector(XEnd, Y + 6.0, 14.0), 1200.0);
		for (double X = XStart; X <= XEnd + 1.0; X += 350.0)
		{
			AddBox(FencePost, FVector(X, Y, 80.0), FVector(12.0, 14.0, 160.0));
		}
	};
	auto AddFenceRunY = [&](double YStart, double YEnd, double X)
	{
		AddTiledSpan(FencePanel, FVector(X - 3.0, YStart, 12.0), FVector(X + 3.0, YEnd, 138.0), 1200.0);
		AddTiledSpan(FencePost,  FVector(X - 6.0, YStart, 138.0), FVector(X + 6.0, YEnd, 148.0), 1200.0);
		AddTiledSpan(FencePost,  FVector(X - 5.0, YStart, 68.0),  FVector(X + 5.0, YEnd, 76.0), 1200.0);
		AddTiledSpan(FencePost,  FVector(X - 6.0, YStart, 0.0),   FVector(X + 6.0, YEnd, 14.0), 1200.0);
		for (double Y = YStart; Y <= YEnd + 1.0; Y += 350.0)
		{
			AddBox(FencePost, FVector(X, Y, 80.0), FVector(14.0, 12.0, 160.0));
		}
	};
	AddFenceRunX(FX0, FX1, FY0);
	AddFenceRunX(FX0, FX1, FY1);
	AddFenceRunY(FY0, FY1, FX1);
	AddFenceRunY(FY0, 1080.0, FX0);
	AddFenceRunY(1420.0, FY1, FX0);

	// Clubhouse on the west side with evening masonry walls, overhanging roof, and crisp
	// rectangular warm-lit windows (no round discs over the windows).
	UInstancedStaticMeshComponent* const ClubWall = MakePart(NightParts, TEXT("NightClubWall"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.22f, 0.21f, 0.20f), 0.85f), false);
	UInstancedStaticMeshComponent* const ClubRoof = MakePart(NightParts, TEXT("NightClubRoof"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.09f, 0.10f, 0.12f), 0.75f), false);
	UInstancedStaticMeshComponent* const LitWindow = MakePart(NightParts, TEXT("NightLitWindow"), CubeMesh,
		MakeTint(Plastic, FLinearColor(1.0f, 0.84f, 0.44f), 0.12f), false);
	UInstancedStaticMeshComponent* const Frame = MakePart(NightParts, TEXT("NightFrame"), CubeMesh, Metal, false);

	AddSpan(ClubWall, FVector(-3100.0, 150.0, SnkNightGroundZ), FVector(-1950.0, 2350.0, 360.0));
	AddSpan(ClubRoof, FVector(-3260.0, 20.0, 360.0), FVector(-1720.0, 2480.0, 405.0));
	for (const double PY : { 220.0, 950.0, 1550.0, 2280.0 })
	{
		AddBox(Frame, FVector(-1760.0, PY, 180.0), FVector(16.0, 16.0, 360.0));
	}

	// Crisp rectangular additive window glow + subtle walkway spill on the ground outside.
	UMaterialInstanceDynamic* WindowGlowMat = SoftGlowBase
		? SnkNightMakeGlowMID(this, SoftGlowBase, BuiltMaterials, FLinearColor(1.0f, 0.80f, 0.36f, 1.f), 0.95f, 2.0f, 1.0f)
		: nullptr;
	UMaterialInstanceDynamic* PorchSpillMat = SoftGlowBase
		? SnkNightMakeGlowMID(this, SoftGlowBase, BuiltMaterials, FLinearColor(1.0f, 0.76f, 0.38f, 1.f), 0.28f, 2.4f, 0.0f)
		: nullptr;
	UInstancedStaticMeshComponent* const WindowGlow = WindowGlowMat
		? MakePart(NightParts, TEXT("NightWindowGlow"), GlowQuadMesh, WindowGlowMat, false)
		: nullptr;
	UInstancedStaticMeshComponent* const PorchSpill = PorchSpillMat
		? MakePart(NightParts, TEXT("NightPorchSpill"), GlowQuadMesh, PorchSpillMat, false)
		: nullptr;

	for (const double WY : { 420.0, 740.0, 1250.0, 1760.0, 2080.0 })
	{
		const bool bDoor = FMath::Abs(WY - 1250.0) < 10.0;
		const double WinW = bDoor ? 260.0 : 210.0;
		const double WinZ0 = bDoor ? 10.0 : 115.0;
		const double WinZ1 = 287.0;
		const double WinH = WinZ1 - WinZ0;
		AddSpan(Frame,     FVector(-1956.0, WY - WinW * 0.5 - 8.0, WinZ0 - 8.0), FVector(-1944.0, WY + WinW * 0.5 + 8.0, WinZ1 + 8.0));
		AddSpan(LitWindow, FVector(-1950.0, WY - WinW * 0.5, WinZ0),             FVector(-1940.0, WY + WinW * 0.5, WinZ1));
		// Central vertical mullion so each window reads as architectural glass
		AddSpan(Frame,     FVector(-1942.0, WY - 3.0, WinZ0),                    FVector(-1936.0, WY + 3.0, WinZ1));
		// Rectangular emissive pane right over the glass (no circular disc!)
		SnkNightAddGlowQuad(WindowGlow, FVector(-1938.0, WY, 0.5 * (WinZ0 + WinZ1)), WinH, WinW, FRotator(90.f, 0.f, 0.f));
		SnkNightAddGlowQuad(PorchSpill, FVector(-1720.0, WY, 1.8), 420.0, 380.0);
	}

	// Dark silhouette trees around the outer perimeter lawn (fixed outer-grounds shell).
	if (!SphereMesh)
	{
		SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Pool/Meshes/SM_SphereLow.SM_SphereLow"));
		if (!SphereMesh) { SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")); }
	}
	UStaticMesh* const CrownMesh = SphereMesh ? SphereMesh.Get() : CubeMesh.Get();
	UInstancedStaticMeshComponent* const Trunks = MakePart(NightParts, TEXT("NightTrunks"), CylinderMesh,
		MakeTint(Plastic, FLinearColor(0.10f, 0.075f, 0.05f), 0.95f), false);
	UInstancedStaticMeshComponent* const Crowns = MakePart(NightParts, TEXT("NightCrowns"), CrownMesh,
		MakeTint(Plastic, FLinearColor(0.05f, 0.12f, 0.06f), 0.92f), false);

	const FVector TreeSpots[] = {
		FVector(-1200.0, -1400.0, SnkNightGroundZ), FVector(1200.0, -1550.0, SnkNightGroundZ),
		FVector(3800.0, -1500.0, SnkNightGroundZ),  FVector(6400.0, -1200.0, SnkNightGroundZ),
		FVector(6500.0, 1250.0, SnkNightGroundZ),   FVector(6300.0, 3800.0, SnkNightGroundZ),
		FVector(3800.0, 4100.0, SnkNightGroundZ),   FVector(1200.0, 4050.0, SnkNightGroundZ),
		FVector(-1400.0, 3900.0, SnkNightGroundZ),
	};
	for (const FVector& Base : TreeSpots)
	{
		AddRod(Trunks, Base, Base + FVector(0.0, 0.0, 280.0), 22.0);
		Crowns->AddInstance(FTransform(FQuat::Identity, Base + FVector(0.0, 0.0, 420.0), FVector(3.4, 3.4, 3.0)), true);
		Crowns->AddInstance(FTransform(FQuat::Identity, Base + FVector(95.0, 60.0, 360.0), FVector(2.5, 2.5, 2.2)), true);
	}

	FinishParts(NightParts);
	RebuildNightPoolLights(ActivePoolBox);
}
