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
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	constexpr double SnkNightDeckX0 = -630.0;
	constexpr double SnkNightDeckX1 = 5630.0;
	constexpr double SnkNightDeckY0 = -630.0;
	constexpr double SnkNightDeckY1 = 3130.0;
	constexpr double SnkNightGroundZ = -20.0;

	void SnkNightAddGlowDisc(UInstancedStaticMeshComponent* GlowPart, const FVector& Centre, double RadiusCm, const FRotator& Rot = FRotator::ZeroRotator)
	{
		if (!GlowPart) { return; }
		// BasicShapes/Cube is 100 cm; flattened Z=0.01 acts as an instanced quad for M_SplashRing.
		const double S = RadiusCm / 50.0;
		const int32 Idx = GlowPart->AddInstance(FTransform(Rot, Centre, FVector(S, S, 0.01)), true);
		if (Idx != INDEX_NONE)
		{
			GlowPart->SetCustomDataValue(Idx, 0, 0.08f, false);
		}
	}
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
		// Night underwater: no sun shafts, no sun glow, weak soft ripples only, clear luminous pool lamps.
		UnderwaterPPMID->SetScalarParameterValue(TEXT("ShaftStrength"), 0.0f);
		UnderwaterPPMID->SetScalarParameterValue(TEXT("SunGlow"), 0.0f);
		UnderwaterPPMID->SetScalarParameterValue(TEXT("CausticStrength"), 0.12f);
		UnderwaterPPMID->SetScalarParameterValue(TEXT("CausticDispersion"), 0.02f);
		UnderwaterPPMID->SetVectorParameterValue(TEXT("FogUp"), FLinearColor(0.08f, 0.36f, 0.50f, 1.f));
		UnderwaterPPMID->SetVectorParameterValue(TEXT("FogDeep"), FLinearColor(0.02f, 0.14f, 0.24f, 1.f));
		UnderwaterPPMID->SetVectorParameterValue(TEXT("AbsorbDistance"), FLinearColor(950.f, 2400.f, 3200.f, 1.f));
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
	// Night sky: remove the sun disc and tint the SkyAtmosphere to deep midnight blue (works on PC
	// and ES3.1 MobileSkySphere with smooth atmospheric gradient and zero banding).
	if (UDirectionalLightComponent* Sun = Snapshot.Sun.Get())
	{
		Sun->SetAtmosphereSunLight(false);
		Sun->SetCastShadows(false);
		Sun->SetLightFunctionMaterial(nullptr);
		Sun->SetWorldRotation(FRotator(-78.f, 35.f, 0.f));
		Sun->Intensity = Snapshot.SunIntensity * 0.36f;
		Sun->LightColor = FLinearColor(0.76f, 0.90f, 1.0f).ToFColor(true);
		Sun->MarkRenderStateDirty();
	}
	if (USkyAtmosphereComponent* Atmos = Snapshot.SkyAtmosphere.Get())
	{
		Atmos->SetSkyLuminanceFactor(FLinearColor(0.018f, 0.038f, 0.115f));
		Atmos->SetRayleighScatteringScale(0.015f);
		Atmos->SetMieScatteringScale(0.001f);
	}
	if (USkyLightComponent* Sky = Snapshot.SkyLight.Get())
	{
		Sky->Intensity = Snapshot.SkyIntensity * 0.44f;
		Sky->LightColor = FLinearColor(0.45f, 0.68f, 0.95f).ToFColor(true);
		Sky->MarkRenderStateDirty();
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
		PPV->Settings.AutoExposureMinBrightness = 0.65f;
		PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
		PPV->Settings.AutoExposureMaxBrightness = 2.4f;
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
				WaterMID->SetVectorParameterValue(TEXT("SkyHorizonColor"), FLinearColor(0.03f, 0.07f, 0.16f, 1.f));
				WaterMID->SetVectorParameterValue(TEXT("SkyZenithColor"), FLinearColor(0.01f, 0.03f, 0.08f, 1.f));
				WaterMID->SetScalarParameterValue(TEXT("SkyStrength"), 0.65f);
				WaterMID->SetScalarParameterValue(TEXT("GlitterStrength"), 0.0f);
				WaterMID->SetScalarParameterValue(TEXT("SunUnderStrength"), 0.0f);
				WaterMID->SetVectorParameterValue(TEXT("WaterColor"), FLinearColor(0.08f, 0.56f, 0.72f, 1.f));
				WaterMID->SetVectorParameterValue(TEXT("SnellColor"), FLinearColor(0.16f, 0.52f, 0.68f, 1.f));
				WaterMID->SetScalarParameterValue(TEXT("SnellStrength"), 2.4f);
				WaterMID->SetVectorParameterValue(TEXT("TirFloorColor"), FLinearColor(0.18f, 0.58f, 0.72f, 1.f));
				WaterMID->SetScalarParameterValue(TEXT("TirStrength"), 0.55f);
				if (WaterPlane->GetMaterial(0) != WaterMID) { WaterPlane->SetMaterial(0, WaterMID); }
			}
		}
	}
}

void ASnorkelerVenue::RebuildNightPoolLights(const FBox& PoolBox)
{
	for (UInstancedStaticMeshComponent* Part : NightPoolParts)
	{
		if (IsValid(Part)) { Part->DestroyComponent(); }
	}
	NightPoolParts.Empty();

	for (UPointLightComponent* Light : NightLights)
	{
		if (IsValid(Light)) { Light->DestroyComponent(); }
	}
	NightLights.Empty();

	if (!CubeMesh || !CylinderMesh) { return; }

	UMaterialInterface* const Plastic = LoadMaterial(PlasticMaterial);
	UMaterialInterface* const Metal = LoadMaterial(MetalMaterial);
	UMaterialInterface* const SplashBase = LoadMaterial(SplashRingMaterial);

	UInstancedStaticMeshComponent* const Bezel = MakePart(NightPoolParts, TEXT("NightLampBezel"), CubeMesh, Metal, false);
	UInstancedStaticMeshComponent* const Lens = MakePart(NightPoolParts, TEXT("NightLampLens"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.62f, 0.96f, 1.0f), 0.12f), false);

	UMaterialInstanceDynamic* UwGlowMat = nullptr;
	if (SplashBase && SplashBase != FallbackMaterial)
	{
		UwGlowMat = UMaterialInstanceDynamic::Create(SplashBase, this);
		if (UwGlowMat)
		{
			UwGlowMat->SetVectorParameterValue(TEXT("FoamColor"), FLinearColor(0.35f, 0.92f, 1.0f, 1.f));
			UwGlowMat->SetScalarParameterValue(TEXT("FoamStrength"), 1.35f);
			BuiltMaterials.Add(UwGlowMat);
		}
	}
	UInstancedStaticMeshComponent* const UwGlow = UwGlowMat
		? MakePart(NightPoolParts, TEXT("NightUwLampGlow"), CubeMesh, UwGlowMat, false)
		: nullptr;
	if (UwGlow) { UwGlow->NumCustomDataFloats = 1; }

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
		// South wall recessed underwater lamp
		AddBox(Bezel, FVector(X, MinY + 1.5, LampZ), FVector(56.0, 3.0, 26.0));
		AddBox(Lens,  FVector(X, MinY + 3.2, LampZ), FVector(46.0, 1.5, 18.0));
		SnkNightAddGlowDisc(UwGlow, FVector(X, MinY + 5.0, LampZ), 75.0, FRotator(0.f, 0.f, 90.f));

		// North wall recessed underwater lamp
		AddBox(Bezel, FVector(X, MaxY - 1.5, LampZ), FVector(56.0, 3.0, 26.0));
		AddBox(Lens,  FVector(X, MaxY - 3.2, LampZ), FVector(46.0, 1.5, 18.0));
		SnkNightAddGlowDisc(UwGlow, FVector(X, MaxY - 5.0, LampZ), 75.0, FRotator(0.f, 0.f, -90.f));
	}

	// Two lamps on each end wall
	for (int32 i = 0; i < 2; ++i)
	{
		const double Y = MinY + (MaxY - MinY) * (static_cast<double>(i) + 0.5) / 2.0;
		AddBox(Bezel, FVector(MinX + 1.5, Y, LampZ), FVector(3.0, 56.0, 26.0));
		AddBox(Lens,  FVector(MinX + 3.2, Y, LampZ), FVector(1.5, 46.0, 18.0));
		SnkNightAddGlowDisc(UwGlow, FVector(MinX + 5.0, Y, LampZ), 70.0, FRotator(90.f, 0.f, 0.f));

		AddBox(Bezel, FVector(MaxX - 1.5, Y, LampZ), FVector(3.0, 56.0, 26.0));
		AddBox(Lens,  FVector(MaxX - 3.2, Y, LampZ), FVector(1.5, 46.0, 18.0));
		SnkNightAddGlowDisc(UwGlow, FVector(MaxX - 5.0, Y, LampZ), 70.0, FRotator(-90.f, 0.f, 0.f));
	}

	FinishParts(NightPoolParts);

	// PC-only non-shadow-casting point lights (r.MobileNumDynamicPointLights=0 on ES3.1 skips them).
	UWorld* World = GetWorld();
	const bool bDesktop = World && World->GetFeatureLevel() > ERHIFeatureLevel::ES3_1;
	if (bDesktop)
	{
		auto AddNightLight = [&](const TCHAR* Name, const FVector& Loc, const FLinearColor& Col, float Intensity, float Radius)
		{
			UPointLightComponent* PL = NewObject<UPointLightComponent>(this, Name);
			PL->SetupAttachment(RootComponent);
			PL->SetMobility(EComponentMobility::Movable);
			PL->SetWorldLocation(Loc);
			PL->SetCastShadows(false);
			PL->bUseInverseSquaredFalloff = false;
			PL->LightFalloffExponent = 2.0f;
			PL->SetIntensityUnits(ELightUnits::Unitless);
			PL->SetIntensity(Intensity);
			PL->SetAttenuationRadius(Radius);
			PL->SetLightColor(Col);
			PL->SetVisibility(CurrentVenue == EUwhVenue::Night);
			PL->RegisterComponent();
			NightLights.Add(PL);
		};

		// 6 underwater wall-side pool lights (3 south, 3 north)
		for (int32 i = 0; i < 3; ++i)
		{
			const double X = MinX + SpanX * (static_cast<double>(i) + 0.5) / 3.0;
			AddNightLight(*FString::Printf(TEXT("NightUwLightS_%d"), i), FVector(X, MinY + 60.0, -140.0),
				FLinearColor(0.45f, 0.88f, 1.0f), 14.0f, 1900.f);
			AddNightLight(*FString::Printf(TEXT("NightUwLightN_%d"), i), FVector(X, MaxY - 60.0, -140.0),
				FLinearColor(0.45f, 0.88f, 1.0f), 14.0f, 1900.f);
		}
		// 4 warm floodlight deck pools (2 south, 2 north)
		const double MastXs[2] = { 1200.0, 3800.0 };
		for (int32 i = 0; i < 2; ++i)
		{
			AddNightLight(*FString::Printf(TEXT("NightDeckLightS_%d"), i), FVector(MastXs[i], SnkNightDeckY0 + 180.0, 480.0),
				FLinearColor(1.0f, 0.80f, 0.52f), 10.0f, 2200.f);
			AddNightLight(*FString::Printf(TEXT("NightDeckLightN_%d"), i), FVector(MastXs[i], SnkNightDeckY1 - 180.0, 480.0),
				FLinearColor(1.0f, 0.80f, 0.52f), 10.0f, 2200.f);
		}
	}
}

void ASnorkelerVenue::BuildNight()
{
	if (!CubeMesh || !CylinderMesh) { return; }

	UMaterialInterface* const Plastic = LoadMaterial(PlasticMaterial);
	UMaterialInterface* const Metal = LoadMaterial(MetalMaterial);
	UMaterialInterface* const SplashBase = LoadMaterial(SplashRingMaterial);

	// Dark night club grounds surrounding the outer deck ring (replaces daytime bright grass).
	UInstancedStaticMeshComponent* const Ground = MakePart(NightParts, TEXT("NightGround"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.025f, 0.055f, 0.035f), 0.96f), false);
	AddTiledSpan(Ground, FVector(-20000.0, -20000.0, SnkNightGroundZ - 20.0), FVector(25000.0, SnkNightDeckY0, SnkNightGroundZ), 4000.0);
	AddTiledSpan(Ground, FVector(-20000.0, SnkNightDeckY1, SnkNightGroundZ - 20.0), FVector(25000.0, 22500.0, SnkNightGroundZ), 4000.0);
	AddTiledSpan(Ground, FVector(-20000.0, SnkNightDeckY0, SnkNightGroundZ - 20.0), FVector(SnkNightDeckX0, SnkNightDeckY1, SnkNightGroundZ), 4000.0);
	AddTiledSpan(Ground, FVector(SnkNightDeckX1, SnkNightDeckY0, SnkNightGroundZ - 20.0), FVector(25000.0, SnkNightDeckY1, SnkNightGroundZ), 4000.0);

	// Low perimeter fence around the club grounds.
	UInstancedStaticMeshComponent* const Fence = MakePart(NightParts, TEXT("NightFence"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.04f, 0.06f, 0.08f), 0.7f), false);
	const double FX0 = SnkNightDeckX0 - 90.0;
	const double FX1 = SnkNightDeckX1 + 90.0;
	const double FY0 = SnkNightDeckY0 - 90.0;
	const double FY1 = SnkNightDeckY1 + 90.0;
	AddSpan(Fence, FVector(FX0, FY0 - 8.0, 0.0), FVector(FX1, FY0 + 8.0, 145.0));
	AddSpan(Fence, FVector(FX0, FY1 - 8.0, 0.0), FVector(FX1, FY1 + 8.0, 145.0));
	AddSpan(Fence, FVector(FX1 - 8.0, FY0, 0.0), FVector(FX1 + 8.0, FY1, 145.0));
	AddSpan(Fence, FVector(FX0 - 8.0, FY0, 0.0), FVector(FX0 + 8.0, 1080.0, 145.0));
	AddSpan(Fence, FVector(FX0 - 8.0, 1420.0, 0.0), FVector(FX0 + 8.0, FY1, 145.0));

	// Clubhouse on the west side with dark evening walls, overhanging roof, and warm lit windows.
	UInstancedStaticMeshComponent* const ClubWall = MakePart(NightParts, TEXT("NightClubWall"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.14f, 0.13f, 0.12f), 0.85f), false);
	UInstancedStaticMeshComponent* const ClubRoof = MakePart(NightParts, TEXT("NightClubRoof"), CubeMesh,
		MakeTint(Plastic, FLinearColor(0.06f, 0.07f, 0.09f), 0.75f), false);
	UInstancedStaticMeshComponent* const LitWindow = MakePart(NightParts, TEXT("NightLitWindow"), CubeMesh,
		MakeTint(Plastic, FLinearColor(1.0f, 0.84f, 0.44f), 0.12f), false);
	UInstancedStaticMeshComponent* const Frame = MakePart(NightParts, TEXT("NightFrame"), CubeMesh, Metal, false);

	AddSpan(ClubWall, FVector(-3100.0, 150.0, SnkNightGroundZ), FVector(-1950.0, 2350.0, 360.0));
	AddSpan(ClubRoof, FVector(-3260.0, 20.0, 360.0), FVector(-1720.0, 2480.0, 405.0));
	// Porch pillars
	for (const double PY : { 220.0, 950.0, 1550.0, 2280.0 })
	{
		AddBox(Frame, FVector(-1760.0, PY, 180.0), FVector(16.0, 16.0, 360.0));
	}
	// Warm lit windows + entrance doors facing the pool
	for (const double WY : { 420.0, 740.0, 1250.0, 1760.0, 2080.0 })
	{
		const double WinW = (FMath::Abs(WY - 1250.0) < 10.0) ? 260.0 : 210.0;
		const double WinZ0 = (FMath::Abs(WY - 1250.0) < 10.0) ? 10.0 : 115.0;
		AddSpan(Frame,     FVector(-1956.0, WY - WinW * 0.5 - 8.0, WinZ0 - 8.0), FVector(-1944.0, WY + WinW * 0.5 + 8.0, 295.0));
		AddSpan(LitWindow, FVector(-1950.0, WY - WinW * 0.5, WinZ0),             FVector(-1940.0, WY + WinW * 0.5, 287.0));
	}

	// Warm additive glow material (M_SplashRing) for deck pools of light & floodlight halos (PC + ES3.1!).
	UMaterialInstanceDynamic* WarmGlowMat = nullptr;
	if (SplashBase && SplashBase != FallbackMaterial)
	{
		WarmGlowMat = UMaterialInstanceDynamic::Create(SplashBase, this);
		if (WarmGlowMat)
		{
			WarmGlowMat->SetVectorParameterValue(TEXT("FoamColor"), FLinearColor(1.0f, 0.76f, 0.36f, 1.f));
			WarmGlowMat->SetScalarParameterValue(TEXT("FoamStrength"), 0.52f);
			BuiltMaterials.Add(WarmGlowMat);
		}
	}
	UInstancedStaticMeshComponent* const WarmGlow = WarmGlowMat
		? MakePart(NightParts, TEXT("NightWarmGlow"), CubeMesh, WarmGlowMat, false)
		: nullptr;
	if (WarmGlow) { WarmGlow->NumCustomDataFloats = 1; }

	// Warm window glow on the clubhouse walkway
	for (const double WY : { 580.0, 1250.0, 1920.0 })
	{
		SnkNightAddGlowDisc(WarmGlow, FVector(-1650.0, WY, 2.0), 340.0);
		SnkNightAddGlowDisc(WarmGlow, FVector(-1932.0, WY, 190.0), 140.0, FRotator(90.f, 0.f, 0.f));
	}

	// 6 tall floodlight masts around the deck (3 south, 3 north) with warm lit heads and warm deck pools.
	UInstancedStaticMeshComponent* const MastPole = MakePart(NightParts, TEXT("NightMastPole"), CylinderMesh, Metal, false);
	UInstancedStaticMeshComponent* const LampFace = MakePart(NightParts, TEXT("NightFloodHead"), CubeMesh,
		MakeTint(Plastic, FLinearColor(1.0f, 0.95f, 0.80f), 0.1f), false);

	const double MastXs[3] = { 650.0, 2500.0, 4350.0 };
	const double MastYs[2] = { SnkNightDeckY0 + 55.0, SnkNightDeckY1 - 55.0 };
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const double Y = MastYs[Side];
		const double InwardY = (Side == 0) ? 1.0 : -1.0;
		for (int32 i = 0; i < 3; ++i)
		{
			const double X = MastXs[i];
			// Keep clear of the south referees' table box (X 2150..2850, Y -450..-80).
			const double PostY = (Side == 0 && i == 1) ? (SnkNightDeckY0 + 25.0) : Y;
			AddRod(MastPole, FVector(X, PostY, 0.0), FVector(X, PostY, 740.0), 12.0);
			// Crossbar + dual floodlight housings angled toward the pool
			AddBox(Frame, FVector(X, PostY + InwardY * 22.0, 740.0), FVector(150.0, 14.0, 14.0));
			for (const double DX : { -48.0, 48.0 })
			{
				AddBox(Frame, FVector(X + DX, PostY + InwardY * 32.0, 738.0), FVector(46.0, 24.0, 30.0));
				AddBox(LampFace, FVector(X + DX, PostY + InwardY * 45.0, 734.0), FVector(40.0, 6.0, 24.0));
				SnkNightAddGlowDisc(WarmGlow, FVector(X + DX, PostY + InwardY * 52.0, 732.0), 42.0,
					FRotator(0.f, 0.f, Side == 0 ? 90.f : -90.f));
			}
			// Warm pool of light on the deck beneath each mast (visible on both PC & ES3.1!)
			SnkNightAddGlowDisc(WarmGlow, FVector(X, PostY + InwardY * 240.0, 2.0), 420.0);
		}
	}

	// Dark silhouette trees around the outer perimeter lawn.
	if (!SphereMesh)
	{
		SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Pool/Meshes/SM_SphereLow.SM_SphereLow"));
		if (!SphereMesh) { SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")); }
	}
	UStaticMesh* const CrownMesh = SphereMesh ? SphereMesh.Get() : CubeMesh.Get();
	UInstancedStaticMeshComponent* const Trunks = MakePart(NightParts, TEXT("NightTrunks"), CylinderMesh,
		MakeTint(Plastic, FLinearColor(0.06f, 0.045f, 0.03f), 0.95f), false);
	UInstancedStaticMeshComponent* const Crowns = MakePart(NightParts, TEXT("NightCrowns"), CrownMesh,
		MakeTint(Plastic, FLinearColor(0.02f, 0.055f, 0.03f), 0.92f), false);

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
