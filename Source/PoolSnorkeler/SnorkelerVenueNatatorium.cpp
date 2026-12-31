// Underwater Hockey - University Natatorium venue (ASnorkelerVenue::BuildNatatorium / ApplyNatatoriumWorldLook).
// Kept in its own translation unit so edits to SnorkelerVenue.cpp stay minimal.
// Made-up university name and colours: CORALBAY UNIVERSITY (navy & gold). Proper name stays identical in all 10 languages.
#include "SnorkelerVenue.h"
#include "PoolSnorkeler.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

namespace
{
	constexpr double SnkNatDeckX0 = -630.0;
	constexpr double SnkNatDeckX1 = 5630.0;
	constexpr double SnkNatDeckY0 = -630.0;
	constexpr double SnkNatDeckY1 = 3130.0;

	// Grand modern hall: 94 m x 74 m, clear truss bottom at Z = 1480, roof ridge at Z = 1780 (6 m higher than Indoor Pool).
	constexpr double SnkNatX0 = -2200.0;
	constexpr double SnkNatX1 = 7200.0;
	constexpr double SnkNatY0 = -2000.0;
	constexpr double SnkNatY1 = 5400.0;
	constexpr double SnkNatTrussBottomZ = 1480.0;
	constexpr double SnkNatRoofZ = 1780.0;
	constexpr double SnkNatTileLen = 1400.0;
}

void ASnorkelerVenue::ApplyNatatoriumWorldLook()
{
	// Bright modern architectural daylight through the full-length south glass curtain wall + skylights.
	// LowerHemisphereColor provides upward bounce light on ES3.1 (no Lumen GI) so the ceiling
	// underside and triangular roof trusses stay bright and readable on both renderers.
	if (UDirectionalLightComponent* Sun = Snapshot.Sun.Get())
	{
		Sun->Intensity = Snapshot.SunIntensity * 0.76f;
		Sun->LightColor = FLinearColor(0.97f, 0.98f, 1.0f).ToFColor(true);
		Sun->MarkRenderStateDirty();
	}
	if (USkyLightComponent* Sky = Snapshot.SkyLight.Get())
	{
		Sky->bLowerHemisphereIsBlack = true;
		Sky->SetLowerHemisphereColor(FLinearColor(0.62f, 0.67f, 0.72f));
		Sky->Intensity = Snapshot.SkyIntensity * 1.25f;
		Sky->LightColor = FLinearColor(0.92f, 0.96f, 1.0f).ToFColor(true);
		Sky->MarkRenderStateDirty();
		BeginSkyCaptureFlush(Sky->Intensity, false);
	}
	if (UExponentialHeightFogComponent* HeightFog = Snapshot.Fog.Get())
	{
		HeightFog->SetFogDensity(Snapshot.FogDensity * 0.35f);
		HeightFog->SetStartDistance(2400.f);
		HeightFog->SetFogInscatteringColor(FLinearColor(0.58f, 0.64f, 0.70f, 1.f));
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
				WaterMID->SetVectorParameterValue(TEXT("SkyHorizonColor"), FLinearColor(0.72f, 0.78f, 0.84f, 1.f));
				WaterMID->SetVectorParameterValue(TEXT("SkyZenithColor"), FLinearColor(0.52f, 0.60f, 0.68f, 1.f));
				WaterMID->SetScalarParameterValue(TEXT("SkyStrength"), 1.25f);
				WaterMID->SetScalarParameterValue(TEXT("GlitterStrength"), 1.8f);
				if (WaterPlane->GetMaterial(0) != WaterMID) { WaterPlane->SetMaterial(0, WaterMID); }
			}
		}
	}
}

void ASnorkelerVenue::BuildNatatorium()
{
	if (!CubeMesh || !CylinderMesh) { return; }

	UStaticMesh* const GlowQuadMesh = PlaneMesh ? PlaneMesh.Get() : CubeMesh.Get();
	UMaterialInterface* const Plastic = LoadMaterial(PlasticMaterial);
	UMaterialInterface* const Deck = LoadMaterial(DeckMaterial);
	UMaterialInterface* const Metal = LoadMaterial(MetalMaterial);
	UMaterialInterface* const SoftGlowBase = SoftGlowMaterial.LoadSynchronous();

	// University palette: Coralbay University (deep navy, varsity gold, architectural concrete/stone, daylight glass).
	const FLinearColor ConcreteCol(0.86f, 0.86f, 0.84f);
	const FLinearColor AccentWallCol(0.28f, 0.33f, 0.40f);
	const FLinearColor GlassCol(0.72f, 0.88f, 0.98f);
	const FLinearColor TrussSteelCol(0.70f, 0.74f, 0.78f);
	const FLinearColor NavyCol(0.04f, 0.11f, 0.27f);
	const FLinearColor GoldCol(0.88f, 0.64f, 0.12f);
	const FLinearColor WhiteCol(0.95f, 0.96f, 0.98f);
	const FLinearColor ScoreDarkCol(0.03f, 0.04f, 0.06f);
	const FLinearColor LedAmberCol(1.0f, 0.76f, 0.16f);
	const FLinearColor LedCyanCol(0.35f, 0.88f, 1.0f);

	UInstancedStaticMeshComponent* const Floor = MakePart(NatatoriumParts, TEXT("NatatoriumFloor"), CubeMesh, Deck, true);
	UInstancedStaticMeshComponent* const Wall = MakePart(NatatoriumParts, TEXT("NatatoriumWall"), CubeMesh, MakeTint(Plastic, ConcreteCol, 0.78f), true);
	UInstancedStaticMeshComponent* const DarkWall = MakePart(NatatoriumParts, TEXT("NatatoriumAccent"), CubeMesh, MakeTint(Plastic, AccentWallCol, 0.65f), false);
	UInstancedStaticMeshComponent* const Glass = MakePart(NatatoriumParts, TEXT("NatatoriumGlass"), CubeMesh, MakeTint(Plastic, GlassCol, 0.08f), false);
	UInstancedStaticMeshComponent* const Steel = MakePart(NatatoriumParts, TEXT("NatatoriumSteel"), CubeMesh, Metal, false);
	// Light painted architectural steel for roof trusses so they read cleanly on both PC and ES3.1.
	UInstancedStaticMeshComponent* const TrussRod = MakePart(NatatoriumParts, TEXT("NatatoriumTrussRods"), CylinderMesh, MakeTint(Plastic, TrussSteelCol, 0.35f), false);
	UInstancedStaticMeshComponent* const SteelRod = MakePart(NatatoriumParts, TEXT("NatatoriumSteelRods"), CylinderMesh, Metal, false);
	UInstancedStaticMeshComponent* const Stand = MakePart(NatatoriumParts, TEXT("NatatoriumStand"), CubeMesh, MakeTint(Plastic, NavyCol, 0.50f), true);
	UInstancedStaticMeshComponent* const Gold = MakePart(NatatoriumParts, TEXT("NatatoriumGold"), CubeMesh, MakeTint(Plastic, GoldCol, 0.42f), false);
	UInstancedStaticMeshComponent* const White = MakePart(NatatoriumParts, TEXT("NatatoriumWhite"), CubeMesh, MakeTint(Plastic, WhiteCol, 0.72f), false);
	UInstancedStaticMeshComponent* const BoardDark = MakePart(NatatoriumParts, TEXT("NatatoriumBoardDark"), CubeMesh, MakeTint(Plastic, ScoreDarkCol, 0.35f), false);
	UInstancedStaticMeshComponent* const LedAmber = MakePart(NatatoriumParts, TEXT("NatatoriumLedAmber"), CubeMesh, MakeTint(Plastic, LedAmberCol, 0.15f), false);
	UInstancedStaticMeshComponent* const LedCyan = MakePart(NatatoriumParts, TEXT("NatatoriumLedCyan"), CubeMesh, MakeTint(Plastic, LedCyanCol, 0.15f), false);

	// Soft additive daylight sheen on the south curtain wall and roof skylights so they read as
	// bright daytime sky on ES3.1 (where the +Y interior south wall faces away from the sun).
	UMaterialInstanceDynamic* DaylightGlowMat = nullptr;
	if (SoftGlowBase)
	{
		DaylightGlowMat = UMaterialInstanceDynamic::Create(SoftGlowBase, this);
		if (DaylightGlowMat)
		{
			DaylightGlowMat->SetVectorParameterValue(TEXT("GlowColor"), FLinearColor(0.74f, 0.88f, 1.0f, 1.f));
			DaylightGlowMat->SetScalarParameterValue(TEXT("GlowStrength"), 0.72f);
			DaylightGlowMat->SetScalarParameterValue(TEXT("FalloffPower"), 2.0f);
			DaylightGlowMat->SetScalarParameterValue(TEXT("RectMode"), 1.0f);
			BuiltMaterials.Add(DaylightGlowMat);
		}
	}
	UInstancedStaticMeshComponent* const DaylightGlow = DaylightGlowMat
		? MakePart(NatatoriumParts, TEXT("NatatoriumDaylightGlow"), GlowQuadMesh, DaylightGlowMat, false)
		: nullptr;

	// 1. Surrounding hall floor out to walls (flush with deck top Z = 0).
	AddTiledSpan(Floor, FVector(SnkNatX0, SnkNatY0, -24.0), FVector(SnkNatX1, SnkNatDeckY0, 0.0), SnkNatTileLen);
	AddTiledSpan(Floor, FVector(SnkNatX0, SnkNatDeckY1, -24.0), FVector(SnkNatX1, SnkNatY1, 0.0), SnkNatTileLen);
	AddTiledSpan(Floor, FVector(SnkNatX0, SnkNatDeckY0, -24.0), FVector(SnkNatDeckX0, SnkNatDeckY1, 0.0), SnkNatTileLen);
	AddTiledSpan(Floor, FVector(SnkNatDeckX1, SnkNatDeckY0, -24.0), FVector(SnkNatX1, SnkNatDeckY1, 0.0), SnkNatTileLen);

	// 2. Perimeter walls (tiled for ES3.1 per-vertex fog accuracy, matching BuildIndoor):
	//    - South wall (Y = SnkNatY0): LONG FULL-HEIGHT GLASS CURTAIN WALL with architectural mullions!
	AddTiledSpan(Wall,     FVector(SnkNatX0, SnkNatY0 - 40.0, 0.0),    FVector(SnkNatX1, SnkNatY0, 180.0), SnkNatTileLen);
	AddTiledSpan(Glass,    FVector(SnkNatX0, SnkNatY0 - 20.0, 180.0),  FVector(SnkNatX1, SnkNatY0, 1480.0), SnkNatTileLen);
	AddTiledSpan(DarkWall, FVector(SnkNatX0, SnkNatY0 - 40.0, 1480.0), FVector(SnkNatX1, SnkNatY0, SnkNatRoofZ), SnkNatTileLen);
	// Curtain wall vertical mullions every 4 m + horizontal transoms + bright daylight glazing panels
	for (double X = SnkNatX0; X <= SnkNatX1 + 1.0; X += 400.0)
	{
		AddBox(Steel, FVector(X, SnkNatY0 + 10.0, 830.0), FVector(18.0, 26.0, 1300.0));
		if (DaylightGlow && X + 400.0 <= SnkNatX1 + 1.0)
		{
			DaylightGlow->AddInstance(FTransform(FRotator(0.f, 0.f, 90.f),
				FVector(X + 200.0, SnkNatY0 + 4.0, 830.0), FVector(3.82, 12.80, 1.0)), true);
		}
	}
	for (const double TZ : { 500.0, 820.0, 1140.0, 1465.0 })
	{
		AddTiledSpan(Steel, FVector(SnkNatX0, SnkNatY0 - 4.0, TZ - 8.0), FVector(SnkNatX1, SnkNatY0 + 22.0, TZ + 8.0), SnkNatTileLen);
	}

	// North wall
	AddTiledSpan(Wall,     FVector(SnkNatX0, SnkNatY1, 0.0),    FVector(SnkNatX1, SnkNatY1 + 40.0, 1280.0), SnkNatTileLen);
	AddTiledSpan(Glass,    FVector(SnkNatX0, SnkNatY1, 1280.0), FVector(SnkNatX1, SnkNatY1 + 20.0, 1520.0), SnkNatTileLen);
	AddTiledSpan(DarkWall, FVector(SnkNatX0, SnkNatY1, 1520.0), FVector(SnkNatX1, SnkNatY1 + 40.0, SnkNatRoofZ), SnkNatTileLen);

	// West & East end walls
	AddTiledSpan(Wall,     FVector(SnkNatX0 - 40.0, SnkNatY0, 0.0),    FVector(SnkNatX0, SnkNatY1, 1320.0), SnkNatTileLen);
	AddTiledSpan(DarkWall, FVector(SnkNatX0 - 40.0, SnkNatY0, 1320.0), FVector(SnkNatX0, SnkNatY1, SnkNatRoofZ), SnkNatTileLen);
	AddTiledSpan(Wall,     FVector(SnkNatX1, SnkNatY0, 0.0),           FVector(SnkNatX1 + 40.0, SnkNatY1, 1320.0), SnkNatTileLen);
	AddTiledSpan(DarkWall, FVector(SnkNatX1, SnkNatY0, 1320.0),        FVector(SnkNatX1 + 40.0, SnkNatY1, SnkNatRoofZ), SnkNatTileLen);

	// 3. High roof deck (Z = 1780..1820) with three longitudinal skylight bays + visible triangular trusses!
	AddTiledSpan(Wall,  FVector(SnkNatX0 - 40.0, SnkNatY0 - 40.0, SnkNatRoofZ), FVector(SnkNatX1 + 40.0, -300.0, SnkNatRoofZ + 40.0), SnkNatTileLen);
	AddTiledSpan(Glass, FVector(SnkNatX0, -300.0, SnkNatRoofZ),                 FVector(SnkNatX1, 350.0, SnkNatRoofZ + 25.0), SnkNatTileLen);
	AddTiledSpan(Wall,  FVector(SnkNatX0, 350.0, SnkNatRoofZ),                  FVector(SnkNatX1, 1000.0, SnkNatRoofZ + 40.0), SnkNatTileLen);
	AddTiledSpan(Glass, FVector(SnkNatX0, 1000.0, SnkNatRoofZ),                 FVector(SnkNatX1, 1650.0, SnkNatRoofZ + 25.0), SnkNatTileLen);
	AddTiledSpan(Wall,  FVector(SnkNatX0, 1650.0, SnkNatRoofZ),                 FVector(SnkNatX1, 2300.0, SnkNatRoofZ + 40.0), SnkNatTileLen);
	AddTiledSpan(Glass, FVector(SnkNatX0, 2300.0, SnkNatRoofZ),                 FVector(SnkNatX1, 2950.0, SnkNatRoofZ + 25.0), SnkNatTileLen);
	AddTiledSpan(Wall,  FVector(SnkNatX0 - 40.0, 2950.0, SnkNatRoofZ),          FVector(SnkNatX1 + 40.0, SnkNatY1 + 40.0, SnkNatRoofZ + 40.0), SnkNatTileLen);
	if (DaylightGlow)
	{
		for (const double SkyY : { 25.0, 1325.0, 2625.0 })
		{
			for (double X = SnkNatX0 + 700.0; X < SnkNatX1; X += 1400.0)
			{
				DaylightGlow->AddInstance(FTransform(FRotator::ZeroRotator,
					FVector(X, SkyY, SnkNatRoofZ - 4.0), FVector(13.6, 6.2, 1.0)), true);
			}
		}
	}

	// Visible triangular steel trusses spanning Y every 9.4 m (10 trusses across the hall)
	const double MidY = 0.5 * (SnkNatY0 + SnkNatY1); // 1700
	for (int32 T = 0; T < 10; ++T)
	{
		const double X = SnkNatX0 + 470.0 + T * 940.0;
		AddRod(TrussRod, FVector(X, SnkNatY0 + 30.0, SnkNatTrussBottomZ), FVector(X, SnkNatY1 - 30.0, SnkNatTrussBottomZ), 14.0);
		AddRod(TrussRod, FVector(X, SnkNatY0 + 30.0, SnkNatTrussBottomZ + 70.0), FVector(X, MidY, SnkNatRoofZ - 20.0), 15.0);
		AddRod(TrussRod, FVector(X, SnkNatY1 - 30.0, SnkNatTrussBottomZ + 70.0), FVector(X, MidY, SnkNatRoofZ - 20.0), 15.0);
		AddBox(Steel, FVector(X, SnkNatY0 + 32.0, SnkNatTrussBottomZ * 0.5), FVector(34.0, 34.0, SnkNatTrussBottomZ));
		AddBox(Steel, FVector(X, SnkNatY1 - 32.0, SnkNatTrussBottomZ * 0.5), FVector(34.0, 34.0, SnkNatTrussBottomZ));
		const int32 Bays = 8;
		for (int32 b = 0; b < Bays; ++b)
		{
			const double YA = FMath::Lerp(SnkNatY0 + 60.0, SnkNatY1 - 60.0, static_cast<double>(b) / Bays);
			const double YB = FMath::Lerp(SnkNatY0 + 60.0, SnkNatY1 - 60.0, static_cast<double>(b + 1) / Bays);
			const double YM = 0.5 * (YA + YB);
			const double TopZ = FMath::Lerp(SnkNatRoofZ - 20.0, SnkNatTrussBottomZ + 70.0, FMath::Abs(YM - MidY) / (MidY - SnkNatY0));
			AddRod(TrussRod, FVector(X, YA, SnkNatTrussBottomZ), FVector(X, YM, TopZ), 8.5);
			AddRod(TrussRod, FVector(X, YB, SnkNatTrussBottomZ), FVector(X, YM, TopZ), 8.5);
		}
		for (const double LY : { 450.0, 1250.0, 2050.0 })
		{
			AddBox(White, FVector(X, LY, SnkNatTrussBottomZ - 28.0), FVector(90.0, 210.0, 14.0));
		}
	}

	// 4. Raked spectator seating on the north side (Y 3320..5320, 10 stepped tiers up to Z = 720)
	//    with a central concrete staircase aisle (X 2340..2660) and steel front + centre handrails!
	const double StandX0 = -900.0;
	const double StandX1 = 5900.0;
	const double AisleX0 = 2340.0;
	const double AisleX1 = 2660.0;
	const int32 Tiers = 10;
	const double TierDepth = 195.0;
	const double TierRise = 72.0;
	const double StandBaseY = 3320.0;

	AddSpan(Wall, FVector(StandX0, StandBaseY - 24.0, 0.0), FVector(StandX1, StandBaseY, 105.0));
	AddSpan(Gold, FVector(StandX0, StandBaseY - 28.0, 88.0), FVector(StandX1, StandBaseY - 22.0, 105.0));
	AddRod(SteelRod, FVector(StandX0, StandBaseY - 12.0, 185.0), FVector(AisleX0, StandBaseY - 12.0, 185.0), 4.0);
	AddRod(SteelRod, FVector(AisleX1, StandBaseY - 12.0, 185.0), FVector(StandX1, StandBaseY - 12.0, 185.0), 4.0);
	AddRod(SteelRod, FVector(StandX0, StandBaseY - 12.0, 145.0), FVector(AisleX0, StandBaseY - 12.0, 145.0), 2.5);
	AddRod(SteelRod, FVector(AisleX1, StandBaseY - 12.0, 145.0), FVector(StandX1, StandBaseY - 12.0, 145.0), 2.5);
	for (double X = StandX0; X <= StandX1 + 1.0; X += 340.0)
	{
		if (X > AisleX0 + 10.0 && X < AisleX1 - 10.0) { continue; }
		AddRod(SteelRod, FVector(X, StandBaseY - 12.0, 105.0), FVector(X, StandBaseY - 12.0, 185.0), 3.0);
	}

	for (int32 t = 0; t < Tiers; ++t)
	{
		const double Y0 = StandBaseY + t * TierDepth;
		const double Y1 = Y0 + TierDepth;
		const double ZTop = (t + 1) * TierRise;
		AddSpan(Wall, FVector(StandX0, Y0, 0.0), FVector(StandX1, Y1, ZTop));
		UInstancedStaticMeshComponent* const SeatPart = (t == 4) ? Gold : Stand;
		AddSpan(SeatPart, FVector(StandX0 + 40.0, Y0 + 38.0, ZTop), FVector(AisleX0 - 30.0, Y0 + 96.0, ZTop + 40.0));
		AddSpan(SeatPart, FVector(AisleX1 + 30.0, Y0 + 38.0, ZTop), FVector(StandX1 - 40.0, Y0 + 96.0, ZTop + 40.0));
		AddSpan(DarkWall, FVector(AisleX0 + 10.0, Y0, ZTop - TierRise * 0.5), FVector(AisleX1 - 10.0, Y0 + TierDepth * 0.5, ZTop - TierRise * 0.5 + 10.0));
	}
	const double TopAisleY = StandBaseY + Tiers * TierDepth;
	const double TopAisleZ = Tiers * TierRise + 95.0;
	AddRod(SteelRod, FVector(2500.0, StandBaseY + 20.0, 110.0), FVector(2500.0, TopAisleY - 20.0, TopAisleZ), 4.5);
	for (int32 p = 0; p <= 5; ++p)
	{
		const double F = static_cast<double>(p) / 5.0;
		const double PY = FMath::Lerp(StandBaseY + 20.0, TopAisleY - 20.0, F);
		const double PZ = FMath::Lerp(TierRise, Tiers * TierRise, F);
		AddRod(SteelRod, FVector(2500.0, PY, PZ), FVector(2500.0, PY, PZ + 95.0), 3.0);
	}

	// 5. Big competition LED scoreboard on the EAST end wall (X = SnkNatX1 - 30)
	AddSpan(BoardDark, FVector(SnkNatX1 - 45.0, 480.0, 460.0),  FVector(SnkNatX1, 2020.0, 1080.0));
	AddSpan(Gold,      FVector(SnkNatX1 - 52.0, 470.0, 1045.0), FVector(SnkNatX1, 2030.0, 1090.0));
	AddSpan(Gold,      FVector(SnkNatX1 - 52.0, 470.0, 450.0),  FVector(SnkNatX1, 2030.0, 468.0));
	AddSpan(LedAmber, FVector(SnkNatX1 - 50.0, 600.0, 910.0), FVector(SnkNatX1 - 44.0, 1900.0, 955.0));
	for (int32 Row = 0; Row < 6; ++Row)
	{
		const double RZ = 515.0 + Row * 60.0;
		AddSpan(LedCyan,  FVector(SnkNatX1 - 50.0, 560.0, RZ),  FVector(SnkNatX1 - 44.0, 1360.0, RZ + 22.0));
		AddSpan(LedAmber, FVector(SnkNatX1 - 50.0, 1480.0, RZ), FVector(SnkNatX1 - 44.0, 1920.0, RZ + 22.0));
	}

	// 6. Record boards & lane-number panels on the WEST end wall (X = SnkNatX0 + 30)
	for (const double BoardY : { 560.0, 1940.0 })
	{
		AddSpan(Stand,    FVector(SnkNatX0, BoardY - 460.0, 390.0), FVector(SnkNatX0 + 36.0, BoardY + 460.0, 940.0));
		AddSpan(Gold,     FVector(SnkNatX0, BoardY - 470.0, 920.0), FVector(SnkNatX0 + 44.0, BoardY + 470.0, 955.0));
		AddSpan(Gold,     FVector(SnkNatX0, BoardY - 470.0, 380.0), FVector(SnkNatX0 + 44.0, BoardY + 470.0, 398.0));
		for (int32 Line = 0; Line < 7; ++Line)
		{
			const double LZ = 435.0 + Line * 66.0;
			AddSpan(White, FVector(SnkNatX0 + 36.0, BoardY - 400.0, LZ), FVector(SnkNatX0 + 42.0, BoardY + 400.0, LZ + 18.0));
		}
	}
	AddSpan(Stand, FVector(SnkNatX0, 1080.0, 520.0), FVector(SnkNatX0 + 40.0, 1420.0, 880.0));
	AddSpan(Gold,  FVector(SnkNatX0 + 38.0, 1130.0, 570.0), FVector(SnkNatX0 + 46.0, 1370.0, 830.0));
	AddSpan(Stand, FVector(SnkNatX0 + 44.0, 1175.0, 615.0), FVector(SnkNatX0 + 50.0, 1325.0, 785.0));

	// 7. Hanging university banners from roof trusses + north wall banners (CORALBAY UNIVERSITY navy & gold)
	for (int32 i = 0; i < 6; ++i)
	{
		const double BX = 100.0 + i * 960.0;
		const bool bNavy = (i % 2 == 0);
		AddSpan(bNavy ? Stand : Gold, FVector(BX - 110.0, SnkNatY1 - 28.0, 860.0), FVector(BX + 110.0, SnkNatY1 - 6.0, 1230.0));
		AddSpan(bNavy ? Gold : Stand, FVector(BX - 110.0, SnkNatY1 - 32.0, 1015.0), FVector(BX + 110.0, SnkNatY1 - 26.0, 1075.0));
		AddSpan(White,                FVector(BX - 110.0, SnkNatY1 - 34.0, 995.0), FVector(BX + 110.0, SnkNatY1 - 26.0, 1015.0));
	}
	for (const double FX : { 600.0, 1850.0, 3150.0, 4400.0 })
	{
		AddSpan(Stand, FVector(FX - 12.0, 3150.0, 1160.0), FVector(FX + 12.0, 3420.0, 1465.0));
		AddSpan(Gold,  FVector(FX - 15.0, 3220.0, 1220.0), FVector(FX + 15.0, 3350.0, 1405.0));
	}

	auto AddNatSign = [&](const FString& Label, const FVector& Loc, const FRotator& Rot, float Size, const FColor& Col)
	{
		UTextRenderComponent* Sign = NewObject<UTextRenderComponent>(this);
		Sign->SetupAttachment(RootComponent);
		Sign->SetMobility(EComponentMobility::Static);
		Sign->SetWorldLocationAndRotation(Loc, Rot);
		Sign->SetText(FText::FromString(Label));
		Sign->SetWorldSize(Size);
		Sign->SetHorizontalAlignment(EHTA_Center);
		Sign->SetVerticalAlignment(EVRTA_TextCenter);
		Sign->SetTextRenderColor(Col);
		Sign->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Sign->SetCastShadow(false);
		Sign->SetVisibility(CurrentVenue == EUwhVenue::Natatorium);
		Sign->RegisterComponent();
		NatatoriumTexts.Add(Sign);
	};
	AddSpan(Stand, FVector(SnkNatX1 - 46.0, 480.0, 1090.0), FVector(SnkNatX1, 2020.0, 1220.0));
	AddNatSign(TEXT("CORALBAY UNIVERSITY"), FVector(SnkNatX1 - 56.0, 1250.0, 1155.0), FRotator(0.f, 180.f, 0.f), 96.f, FColor(240, 196, 60));
	AddSpan(Stand, FVector(SnkNatX0, 480.0, 995.0), FVector(SnkNatX0 + 42.0, 2020.0, 1125.0));
	AddNatSign(TEXT("CORALBAY UNIVERSITY"), FVector(SnkNatX0 + 52.0, 1250.0, 1060.0), FRotator(0.f, 0.f, 0.f), 96.f, FColor(240, 196, 60));

	FinishParts(NatatoriumParts);
}
