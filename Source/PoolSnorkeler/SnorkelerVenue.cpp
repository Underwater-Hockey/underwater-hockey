#include "SnorkelerVenue.h"
#include "PoolSnorkeler.h"
#include "SnorkelerLocalization.h"
#include "SnorkelerGraphicsSettings.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/PointLightComponent.h"
#include "Camera/CameraComponent.h"
#include "Engine/PostProcessVolume.h"
#include "Components/TextRenderComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "UObject/ConstructorHelpers.h"

// Everything in here is prefixed SnorkelerVenue: UBT unity-builds the module into one translation
// unit, so an anonymous-namespace helper called `DeckX0` would collide with somebody else's.
namespace
{
	const TCHAR* SnorkelerVenueConfigSection = TEXT("/Script/PoolSnorkeler.SnorkelerVenue");
	const TCHAR* SnorkelerVenueConfigKey = TEXT("Venue");
	/** Component tag on parts that block the player while their venue is shown. */
	const FName SnorkelerVenueBlockTag(TEXT("VenueBlock"));

	// Outer edge of AOlympicPoolActor's deck ring: WallThickness 30 + DeckWidth 600 past the basin
	// (X 0..5000, Y 0..2500), deck top at Z 0. build_level.py's grass starts at exactly this edge.
	constexpr double SnorkelerVenueDeckX0 = -630.0;
	constexpr double SnorkelerVenueDeckX1 = 5630.0;
	constexpr double SnorkelerVenueDeckY0 = -630.0;
	constexpr double SnorkelerVenueDeckY1 = 3130.0;
	/** The grass planes sit here (-DECK_THICK in build_level.py); sand replaces them at the same height. */
	constexpr double SnorkelerVenueGroundZ = -20.0;
}

ASnorkelerVenue::ASnorkelerVenue()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.bTickEvenWhenPaused = true;
	SetCanBeDamaged(false);
	bReplicates = false;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	SetRootComponent(Root);

	// The same three engine assets AOlympicPoolActor finds, so they are already in the cook.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> PlaneFinder(TEXT("/Engine/BasicShapes/Plane.Plane"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MatFinder(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	CubeMesh = CubeFinder.Object;
	CylinderMesh = CylFinder.Object;
	PlaneMesh = PlaneFinder.Object;
	FallbackMaterial = MatFinder.Object;

	// Soft paths; every one of these is referenced by PoolLevel itself (pool actor properties), so
	// the cooker ships them without a DirectoriesToAlwaysCook entry.
	auto Soft = [](const TCHAR* Path) { return TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Path)); };
	PlasticMaterial  = Soft(TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"));
	DeckMaterial     = Soft(TEXT("/Game/Pool/Materials/M_Deck.M_Deck"));
	MetalMaterial    = Soft(TEXT("/Game/Pool/Materials/M_Metal.M_Metal"));
	SoftGlowMaterial = Soft(TEXT("/Game/Pool/Materials/M_SoftGlow.M_SoftGlow"));
}

// ---------------------------------------------------------------------------
// Names, persistence, lookup
// ---------------------------------------------------------------------------
const TCHAR* ASnorkelerVenue::GetVenueLabel(EUwhVenue ForVenue)
{
	switch (ForVenue)
	{
	case EUwhVenue::Indoor:  return SnkText(ESnorkelerText::VenueIndoor);
	case EUwhVenue::Beach:      return SnkText(ESnorkelerText::VenueBeach);
	case EUwhVenue::Night:      return SnkText(ESnorkelerText::VenueNight);
	case EUwhVenue::Natatorium: return SnkText(ESnorkelerText::VenueNatatorium);
	default:                 return SnkText(ESnorkelerText::VenueOutdoor);
	}
}

const TCHAR* ASnorkelerVenue::GetVenueShortLabel(EUwhVenue ForVenue)
{
	switch (ForVenue)
	{
	case EUwhVenue::Indoor:  return SnkText(ESnorkelerText::VenueIndoorShort);
	case EUwhVenue::Beach:      return SnkText(ESnorkelerText::VenueBeachShort);
	case EUwhVenue::Night:      return SnkText(ESnorkelerText::VenueNightShort);
	case EUwhVenue::Natatorium: return SnkText(ESnorkelerText::VenueNatatoriumShort);
	default:                 return SnkText(ESnorkelerText::VenueOutdoorShort);
	}
}

const TCHAR* ASnorkelerVenue::GetVenueDetail(EUwhVenue ForVenue)
{
	switch (ForVenue)
	{
	case EUwhVenue::Indoor:  return SnkText(ESnorkelerText::VenueIndoorDetail);
	case EUwhVenue::Beach:      return SnkText(ESnorkelerText::VenueBeachDetail);
	case EUwhVenue::Night:      return SnkText(ESnorkelerText::VenueNightDetail);
	case EUwhVenue::Natatorium: return SnkText(ESnorkelerText::VenueNatatoriumDetail);
	default:                 return SnkText(ESnorkelerText::VenueOutdoorDetail);
	}
}

const TCHAR* ASnorkelerVenue::GetVenueToken(EUwhVenue ForVenue)
{
	switch (ForVenue)
	{
	case EUwhVenue::Indoor:  return TEXT("Indoor");
	case EUwhVenue::Beach:      return TEXT("Beach");
	case EUwhVenue::Night:      return TEXT("Night");
	case EUwhVenue::Natatorium: return TEXT("Natatorium");
	default:                 return TEXT("Outdoor");
	}
}

bool ASnorkelerVenue::ParseVenueName(const FString& VenueName, EUwhVenue& OutVenue)
{
	const FString Token = VenueName.TrimStartAndEnd().ToLower();
	if (Token == TEXT("indoor") || Token == TEXT("indoors") || Token == TEXT("hall") || Token == TEXT("0"))
	{
		OutVenue = EUwhVenue::Indoor;
		return true;
	}
	if (Token == TEXT("outdoor") || Token == TEXT("outdoors") || Token == TEXT("outside") || Token == TEXT("1"))
	{
		OutVenue = EUwhVenue::Outdoor;
		return true;
	}
	if (Token == TEXT("beach") || Token == TEXT("sea") || Token == TEXT("2"))
	{
		OutVenue = EUwhVenue::Beach;
		return true;
	}
	if (Token == TEXT("night") || Token == TEXT("club") || Token == TEXT("clubnight") || Token == TEXT("evening") || Token == TEXT("3"))
	{
		OutVenue = EUwhVenue::Night;
		return true;
	}
	if (Token == TEXT("natatorium") || Token == TEXT("university") || Token == TEXT("uni") || Token == TEXT("4"))
	{
		OutVenue = EUwhVenue::Natatorium;
		return true;
	}
	return false;
}

EUwhVenue ASnorkelerVenue::LoadSavedVenue()
{
	FString Saved;
	EUwhVenue Parsed = EUwhVenue::Outdoor;
	if (GConfig && GConfig->GetString(SnorkelerVenueConfigSection, SnorkelerVenueConfigKey, Saved, GGameUserSettingsIni)
		&& ParseVenueName(Saved, Parsed))
	{
		return Parsed;
	}
	return EUwhVenue::Outdoor;
}

void ASnorkelerVenue::SaveVenueChoice(EUwhVenue ChosenVenue)
{
	if (!GConfig) { return; }
	// GameUserSettings.ini is the engine's own per-user settings file: Saved/Config/<Platform>/ on
	// desktop, and inside the app container on iOS (IOSPlatformFile maps writes to Documents /
	// Library, never Library/Caches, so the OS does not purge it). Flushed at once so a force-quit
	// straight after choosing still remembers it.
	GConfig->SetString(SnorkelerVenueConfigSection, SnorkelerVenueConfigKey, GetVenueToken(ChosenVenue), GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

FBox ASnorkelerVenue::GetReservedDeckBox()
{
	return FBox(FVector(2150.0, -450.0, 0.0), FVector(2850.0, -80.0, 300.0));
}

void ASnorkelerVenue::RebuildDeckForPool(const FBox& PoolBox)
{
	if (ActivePoolBox.Min.Equals(PoolBox.Min, 0.5) && ActivePoolBox.Max.Equals(PoolBox.Max, 0.5) && DeckParts.Num() > 0)
	{
		return;
	}
	ActivePoolBox = PoolBox;
	if (!FApp::CanEverRender()) { return; }
	for (UInstancedStaticMeshComponent* Part : DeckParts)
	{
		if (IsValid(Part)) { Part->DestroyComponent(); }
	}
	DeckParts.Empty();
	for (UTextRenderComponent* Text : DeckTexts)
	{
		if (IsValid(Text)) { Text->DestroyComponent(); }
	}
	DeckTexts.Empty();
	BuildDeck();
	ShowParts(DeckParts, true);
	if (bNightBuilt)
	{
		RebuildNightPoolLights(ActivePoolBox);
		ShowParts(NightPoolParts, CurrentVenue == EUwhVenue::Night);
	}
}

float ASnorkelerVenue::GetCoachCameraRoofLimitZ() const
{
	if (CurrentVenue == EUwhVenue::Indoor)     { return 1050.f; }
	if (CurrentVenue == EUwhVenue::Natatorium) { return 1420.f; }
	return 0.f;
}

ASnorkelerVenue* ASnorkelerVenue::FindOrSpawn(UWorld* World)
{
	if (!World || !FApp::CanEverRender()) { return nullptr; }
	for (TActorIterator<ASnorkelerVenue> It(World); It; ++It)
	{
		if (IsValid(*It)) { return *It; }
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transient;
	ASnorkelerVenue* Spawned = World->SpawnActor<ASnorkelerVenue>(ASnorkelerVenue::StaticClass(), FTransform::Identity, Params);
	if (Spawned) { Spawned->ApplySavedVenueOnce(); }
	return Spawned;
}

/** Radius of the mobile sky dome, cm. */
static constexpr double SkyDomeRadiusCm = 2000000.0;

void ASnorkelerVenue::BeginPlay()
{
	Super::BeginPlay();
	ApplySavedVenueOnce();
	// The mobile renderer draws the SkyAtmosphere only through a sky mesh: a mesh whose material is
	// tagged IsSky and reads the atmosphere through the SkyAtmosphere material nodes. Without one the
	// sky is black on the phone (first store captures, 2026-09-16) and a Development build prints
	// "On mobile the SkyAtmosphere component needs a mesh with a material tagged as IsSky ..." over the
	// game. The engine ships exactly that material, SkyAtmosphere_MaterialSkyDome (unlit, opaque, IsSky:
	// the atmosphere's view luminance, the sun disk and a thin 2D cloud layer lit by the sun), so it
	// goes on the engine's inward-facing sky sphere, both cooked via DirectoriesToAlwaysCook
	// /Engine/EngineSky in DefaultGame.ini. It replaced BP_Sky_Sphere, the classic hand-painted sky,
	// which is not an IsSky material, so the warning stayed and the sky did not follow the atmosphere.
	// Keyed off the world's feature level, not the platform, so the editor's mobile preview and a
	// desktop -featureleveles31 run show the same sky; the deferred desktop renderer draws the
	// atmosphere itself and gets nothing.
	if (UWorld* World = GetWorld(); World && FApp::CanEverRender() && World->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1)
	{
		UStaticMesh* const DomeMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/EngineSky/SM_SkySphere.SM_SkySphere"));
		UMaterialInterface* const DomeMaterial = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Engine/EngineSky/SkyAtmosphere/SkyAtmosphere_MaterialSkyDome.SkyAtmosphere_MaterialSkyDome"));
		if (DomeMesh && DomeMaterial)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Params.ObjectFlags |= RF_Transient;
			if (AStaticMeshActor* const Dome = World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), FTransform::Identity, Params))
			{
				UStaticMeshComponent* const DomeComponent = Dome->GetStaticMeshComponent();
				DomeComponent->SetMobility(EComponentMobility::Movable);
				DomeComponent->SetStaticMesh(DomeMesh);
				DomeComponent->SetMaterial(0, DomeMaterial);
				DomeComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				DomeComponent->SetCastShadow(false);
				DomeComponent->bVisibleInReflectionCaptures = true;
				DomeComponent->bVisibleInRealTimeSkyCaptures = true;
				DomeComponent->MarkRenderStateDirty();
				// An IsSky material is drawn behind everything whatever its depth, but the mesh still has to
				// enclose the camera and survive culling: 20 km, twice the far horizon ring the ground runs to.
				const double MeshRadius = FMath::Max(1.0, static_cast<double>(DomeMesh->GetBounds().SphereRadius));
				Dome->SetActorScale3D(FVector(SkyDomeRadiusCm / MeshRadius));
				MobileSkySphere = Dome;
				UE_LOG(LogSnorkeler, Log, TEXT("[Venue] mobile sky dome spawned (%s): mesh radius %.0f cm, scale %.0f"),
					*Dome->GetName(), MeshRadius, SkyDomeRadiusCm / MeshRadius);
			}
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Venue] mobile sky dome assets not found (mesh %s, material %s) - the sky will be black on this device"),
				DomeMesh ? TEXT("yes") : TEXT("NO"), DomeMaterial ? TEXT("yes") : TEXT("NO"));
		}
	}
}

void ASnorkelerVenue::ApplySavedVenueOnce()
{
	if (bSavedVenueApplied || !FApp::CanEverRender()) { return; }
	bSavedVenueApplied = true;
	SetVenue(LoadSavedVenue(), false);
}

// ---------------------------------------------------------------------------
// Switching
// ---------------------------------------------------------------------------
void ASnorkelerVenue::SetVenue(EUwhVenue NewVenue, bool bSaveChoice)
{
	if (NewVenue >= EUwhVenue::Count) { NewVenue = EUwhVenue::Outdoor; }
	if (bSaveChoice) { SaveVenueChoice(NewVenue); }

	PreviousVenue = CurrentVenue;
	CurrentVenue = NewVenue;
	if (!FApp::CanEverRender()) { return; }

	CaptureWorld();
	EnsureBuilt(NewVenue);
	ShowParts(DeckParts, true);
	ShowParts(OutdoorParts, NewVenue == EUwhVenue::Outdoor);
	for (UTextRenderComponent* Sign : OutdoorTexts) { if (IsValid(Sign)) { Sign->SetVisibility(NewVenue == EUwhVenue::Outdoor); } }
	ShowParts(IndoorParts, NewVenue == EUwhVenue::Indoor);
	ShowParts(BeachParts, NewVenue == EUwhVenue::Beach);
	ShowParts(NightParts, NewVenue == EUwhVenue::Night);
	ShowParts(NightPoolParts, NewVenue == EUwhVenue::Night);
	for (UPointLightComponent* Light : NightLights) { if (IsValid(Light)) { Light->SetVisibility(NewVenue == EUwhVenue::Night); } }
	ShowParts(NatatoriumParts, NewVenue == EUwhVenue::Natatorium);
	for (UTextRenderComponent* Sign : NatatoriumTexts) { if (IsValid(Sign)) { Sign->SetVisibility(NewVenue == EUwhVenue::Natatorium); } }
	ApplyWorldLook(NewVenue);
	USnorkelerGraphicsSettings::ApplySceneryToWorld(GetWorld(), true);

	UE_LOG(LogSnorkeler, Log, TEXT("[Venue] %s (%d indoor parts, %d beach parts)"),
		GetVenueToken(NewVenue), IndoorParts.Num(), BeachParts.Num());
}

void ASnorkelerVenue::CaptureWorld()
{
	if (Snapshot.bTaken) { return; }
	UWorld* World = GetWorld();
	if (!World) { return; }
	Snapshot.bTaken = true;

	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* LevelActor = *It;
		if (!IsValid(LevelActor) || LevelActor == this || LevelActor->IsA<APawn>()) { continue; }
		if (APostProcessVolume* PPV = Cast<APostProcessVolume>(LevelActor))
		{
			if (PPV->bUnbound && !Snapshot.GlobalPP.IsValid())
			{
				Snapshot.GlobalPP = PPV;
				Snapshot.bHadAutoExpMin = PPV->Settings.bOverride_AutoExposureMinBrightness;
				Snapshot.AutoExpMin = PPV->Settings.AutoExposureMinBrightness;
				Snapshot.bHadAutoExpMax = PPV->Settings.bOverride_AutoExposureMaxBrightness;
				Snapshot.AutoExpMax = PPV->Settings.AutoExposureMaxBrightness;
			}
		}

		TInlineComponentArray<UActorComponent*> ActorParts;
		LevelActor->GetComponents(ActorParts);
		for (UActorComponent* Part : ActorParts)
		{
			if (UDirectionalLightComponent* DirLight = Cast<UDirectionalLightComponent>(Part))
			{
				// The brightest directional light is the sun (the level has exactly one).
				if (!Snapshot.Sun.IsValid() || DirLight->Intensity > Snapshot.SunIntensity)
				{
					Snapshot.Sun = DirLight;
					Snapshot.SunIntensity = DirLight->Intensity;
					Snapshot.SunColor = DirLight->LightColor;
					Snapshot.bSunAtmosphere = DirLight->bAtmosphereSunLight;
					Snapshot.bSunCastShadows = DirLight->CastShadows;
					Snapshot.SunLightFunction = DirLight->LightFunctionMaterial;
				}
			}
			else if (USkyLightComponent* Sky = Cast<USkyLightComponent>(Part))
			{
				if (!Snapshot.SkyLight.IsValid())
				{
					Snapshot.SkyLight = Sky;
					Snapshot.SkyIntensity = Sky->Intensity;
					Snapshot.SkyColor = Sky->LightColor;
					Snapshot.bSkyLowerHemisphereIsBlack = Sky->bLowerHemisphereIsBlack;
					Snapshot.SkyLowerHemisphereColor = Sky->LowerHemisphereColor;
				}
			}
			else if (UExponentialHeightFogComponent* HeightFog = Cast<UExponentialHeightFogComponent>(Part))
			{
				if (!Snapshot.Fog.IsValid())
				{
					Snapshot.Fog = HeightFog;
					Snapshot.FogDensity = HeightFog->FogDensity;
					Snapshot.FogStartDistance = HeightFog->StartDistance;
					Snapshot.FogColor = HeightFog->FogInscatteringLuminance;
				}
			}
			else if (UVolumetricCloudComponent* Cloud = Cast<UVolumetricCloudComponent>(Part))
			{
				Snapshot.Clouds.Add(Cloud);
				Snapshot.CloudVisible.Add(Cloud->GetVisibleFlag());
			}
			else if (USkyAtmosphereComponent* Atmos = Cast<USkyAtmosphereComponent>(Part))
			{
				if (!Snapshot.SkyAtmosphere.IsValid())
				{
					Snapshot.SkyAtmosphere = Atmos;
					Snapshot.SkyLuminanceFactor = Atmos->SkyLuminanceFactor;
					Snapshot.RayleighScatteringScale = Atmos->RayleighScatteringScale;
					Snapshot.MieScatteringScale = Atmos->MieScatteringScale;
				}
			}
			else if (UStaticMeshComponent* MeshPart = Cast<UStaticMeshComponent>(Part))
			{
				// Only the plain planes build_level.py spawned: the grass strips and the water. ISMs
				// (the pool, every pawn part) and the court's cubes are never touched.
				if (MeshPart->IsA<UInstancedStaticMeshComponent>()) { continue; }
				const UStaticMesh* Mesh = MeshPart->GetStaticMesh();
				if (!Mesh || Mesh->GetName() != TEXT("Plane")) { continue; }

				// Non-const: UMaterialInterface::GetBaseMaterial is not marked const.
				UMaterialInterface* Mat = MeshPart->GetMaterial(0);
				const UMaterial* BaseMat = Mat ? Mat->GetBaseMaterial() : nullptr;
				const FString MatName = BaseMat ? BaseMat->GetName() : (Mat ? Mat->GetName() : FString());
				const double PlaneZ = MeshPart->GetComponentLocation().Z;

				if (MatName.Contains(TEXT("Water")))
				{
					if (!Snapshot.Water.IsValid())
					{
						Snapshot.Water = MeshPart;
						Snapshot.WaterMaterial = MeshPart->GetMaterial(0);
					}
				}
				else if (MatName.Contains(TEXT("Grass"))
					|| (FMath::Abs(PlaneZ - SnorkelerVenueGroundZ) < 5.0
						&& FMath::Max(MeshPart->Bounds.BoxExtent.X, MeshPart->Bounds.BoxExtent.Y) > 2000.0))
				{
					Snapshot.Ground.Add(MeshPart);
					Snapshot.GroundVisible.Add(MeshPart->GetVisibleFlag());
				}
			}
		}
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[Venue] captured level: sun %s, sky light %s, fog %s, %d cloud(s), %d ground plane(s), water %s"),
		Snapshot.Sun.IsValid() ? TEXT("yes") : TEXT("NO"), Snapshot.SkyLight.IsValid() ? TEXT("yes") : TEXT("NO"),
		Snapshot.Fog.IsValid() ? TEXT("yes") : TEXT("NO"), Snapshot.Clouds.Num(), Snapshot.Ground.Num(),
		Snapshot.Water.IsValid() ? TEXT("yes") : TEXT("NO"));
}

void ASnorkelerVenue::ApplyWorldLook(EUwhVenue NewVenue)
{
	if (UDirectionalLightComponent* Sun = Snapshot.Sun.Get())
	{
		Sun->SetAtmosphereSunLight(Snapshot.bSunAtmosphere);
		Sun->SetCastShadows(Snapshot.bSunCastShadows);
		if (Sun->LightFunctionMaterial != Snapshot.SunLightFunction.Get())
		{
			Sun->SetLightFunctionMaterial(Snapshot.SunLightFunction.Get());
		}
	}
	if (USkyLightComponent* Sky = Snapshot.SkyLight.Get())
	{
		Sky->bLowerHemisphereIsBlack = Snapshot.bSkyLowerHemisphereIsBlack;
		Sky->SetLowerHemisphereColor(Snapshot.SkyLowerHemisphereColor);
	}
	if (USkyAtmosphereComponent* Atmos = Snapshot.SkyAtmosphere.Get())
	{
		Atmos->SetSkyLuminanceFactor(Snapshot.SkyLuminanceFactor);
		Atmos->SetRayleighScatteringScale(Snapshot.RayleighScatteringScale);
		Atmos->SetMieScatteringScale(Snapshot.MieScatteringScale);
	}
	if (APostProcessVolume* PPV = Snapshot.GlobalPP.Get())
	{
		PPV->Settings.bOverride_AutoExposureMinBrightness = Snapshot.bHadAutoExpMin;
		PPV->Settings.AutoExposureMinBrightness = Snapshot.AutoExpMin;
		PPV->Settings.bOverride_AutoExposureMaxBrightness = Snapshot.bHadAutoExpMax;
		PPV->Settings.AutoExposureMaxBrightness = Snapshot.AutoExpMax;
	}
	ApplyUnderwaterPostProcessForVenue(NewVenue);

	if (NewVenue == EUwhVenue::Night)
	{
		ApplyNightWorldLook();
		return;
	}
	if (NewVenue == EUwhVenue::Natatorium)
	{
		ApplyNatatoriumWorldLook();
		return;
	}

	const bool bIndoor = (NewVenue == EUwhVenue::Indoor);
	const bool bBeach = (NewVenue == EUwhVenue::Beach);

	// Lights: the fields are written directly and the render state rebuilt, rather than going
	// through SetLightColor, because that round-trips the colour through sRGB and OUTDOOR has to
	// put back the exact FColor the level was saved with.
	if (UDirectionalLightComponent* Sun = Snapshot.Sun.Get())
	{
		float IntensityScale = 1.f;
		FColor Colour = Snapshot.SunColor;
		if (bIndoor) { IntensityScale = IndoorSunIntensityScale; Colour = IndoorSunColor.ToFColor(true); }
		if (bBeach)  { IntensityScale = BeachSunIntensityScale;  Colour = BeachSunColor.ToFColor(true); }
		Sun->Intensity = Snapshot.SunIntensity * FMath::Max(0.f, IntensityScale);
		Sun->LightColor = Colour;
		Sun->MarkRenderStateDirty();
	}
	if (USkyLightComponent* Sky = Snapshot.SkyLight.Get())
	{
		float IntensityScale = 1.f;
		FColor Colour = Snapshot.SkyColor;
		if (bIndoor) { IntensityScale = IndoorSkyIntensityScale; Colour = IndoorSkyColor.ToFColor(true); }
		if (bBeach)  { IntensityScale = BeachSkyIntensityScale; }
		Sky->Intensity = Snapshot.SkyIntensity * FMath::Max(0.f, IntensityScale);
		Sky->LightColor = Colour;
		Sky->MarkRenderStateDirty();
		if (PreviousVenue == EUwhVenue::Night || PreviousVenue == EUwhVenue::Natatorium)
		{
			BeginSkyCaptureFlush(Sky->Intensity, false);
		}
	}
	if (UExponentialHeightFogComponent* HeightFog = Snapshot.Fog.Get())
	{
		float DensityScale = 1.f;
		float FogStart = Snapshot.FogStartDistance;
		FLinearColor FogColour = Snapshot.FogColor;
		if (bIndoor) { DensityScale = IndoorFogDensityScale; FogStart = IndoorFogStartDistance; FogColour = IndoorFogColor; }
		if (bBeach)  { DensityScale = BeachFogDensityScale; FogColour = BeachFogColor; }
		HeightFog->SetFogDensity(Snapshot.FogDensity * FMath::Max(0.f, DensityScale));
		HeightFog->SetStartDistance(FogStart);
		HeightFog->SetFogInscatteringColor(FogColour);
	}

	// Clouds: nobody can see them through a roof, and hiding them is GPU time back on a phone.
	for (int32 Index = 0; Index < Snapshot.Clouds.Num(); ++Index)
	{
		if (USceneComponent* Cloud = Snapshot.Clouds[Index].Get())
		{
			Cloud->SetVisibility(bIndoor ? false : Snapshot.CloudVisible[Index]);
		}
	}

	// Grass: under the hall floor, or replaced by sand. Hidden rather than moved; its collision stays
	// at Z -20 underneath, exactly where the floor / sand is anyway.
	for (int32 Index = 0; Index < Snapshot.Ground.Num(); ++Index)
	{
		if (UStaticMeshComponent* Grass = Snapshot.Ground[Index].Get())
		{
			Grass->SetVisibility(NewVenue == EUwhVenue::Outdoor ? Snapshot.GroundVisible[Index] : false);
		}
	}

	// Water: OUTDOOR gets the saved material back untouched; the others a MID over it whose emissive
	// "sky" reflection matches what is actually overhead (build_water_material's parameters).
	if (UStaticMeshComponent* WaterPlane = Snapshot.Water.Get())
	{
		UMaterialInterface* Original = Snapshot.WaterMaterial.Get();
		if (NewVenue == EUwhVenue::Outdoor || !Original)
		{
			if (Original && WaterPlane->GetMaterial(0) != Original) { WaterPlane->SetMaterial(0, Original); }
		}
		else
		{
			if (!WaterMID) { WaterMID = UMaterialInstanceDynamic::Create(Original, this); }
			if (WaterMID)
			{
				WaterMID->ClearParameterValues();
				WaterMID->SetVectorParameterValue(TEXT("SkyHorizonColor"), bIndoor ? IndoorWaterHorizonColor : BeachWaterHorizonColor);
				WaterMID->SetVectorParameterValue(TEXT("SkyZenithColor"), bIndoor ? IndoorWaterZenithColor : BeachWaterZenithColor);
				WaterMID->SetScalarParameterValue(TEXT("SkyStrength"), bIndoor ? IndoorWaterSkyStrength : BeachWaterSkyStrength);
				WaterMID->SetScalarParameterValue(TEXT("GlitterStrength"), bIndoor ? IndoorWaterGlitterStrength : BeachWaterGlitterStrength);
				if (WaterPlane->GetMaterial(0) != WaterMID) { WaterPlane->SetMaterial(0, WaterMID); }
			}
		}
	}
}

// ---------------------------------------------------------------------------
// Parts
// ---------------------------------------------------------------------------
void ASnorkelerVenue::EnsureBuilt(EUwhVenue ForVenue)
{
	// The deck kit belongs to every venue: built with whichever venue comes first, shown always.
	if (!bDeckBuilt)
	{
		bDeckBuilt = true;
		BuildDeck();
	}
	if (ForVenue == EUwhVenue::Outdoor && !bOutdoorBuilt)
	{
		bOutdoorBuilt = true;
		BuildOutdoor();
	}
	if (ForVenue == EUwhVenue::Indoor && !bIndoorBuilt)
	{
		bIndoorBuilt = true;
		BuildIndoor();
	}
	else if (ForVenue == EUwhVenue::Beach && !bBeachBuilt)
	{
		bBeachBuilt = true;
		BuildBeach();
	}
	else if (ForVenue == EUwhVenue::Night && !bNightBuilt)
	{
		bNightBuilt = true;
		BuildNight();
	}
	else if (ForVenue == EUwhVenue::Natatorium && !bNatatoriumBuilt)
	{
		bNatatoriumBuilt = true;
		BuildNatatorium();
	}
}

void ASnorkelerVenue::ShowParts(const TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Parts, bool bShow)
{
	for (UInstancedStaticMeshComponent* Part : Parts)
	{
		if (!IsValid(Part)) { continue; }
		Part->SetVisibility(bShow);
		if (Part->ComponentHasTag(SnorkelerVenueBlockTag))
		{
			Part->SetCollisionEnabled(bShow ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
		}
	}
}

UMaterialInterface* ASnorkelerVenue::LoadMaterial(const TSoftObjectPtr<UMaterialInterface>& Soft) const
{
	if (UMaterialInterface* Loaded = Soft.LoadSynchronous()) { return Loaded; }
	UE_LOG(LogSnorkeler, Warning, TEXT("[Venue] %s missing, using the engine's basic shape material"), *Soft.ToString());
	return FallbackMaterial;
}

UMaterialInterface* ASnorkelerVenue::MakeTint(UMaterialInterface* Base, const FLinearColor& TintColor, float RoughnessValue)
{
	if (!Base) { return nullptr; }
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, this);
	if (!MID) { return Base; }
	MID->SetVectorParameterValue(TEXT("Color"), TintColor);
	MID->SetScalarParameterValue(TEXT("Roughness"), RoughnessValue);
	BuiltMaterials.Add(MID);
	return MID;
}

UInstancedStaticMeshComponent* ASnorkelerVenue::MakePart(TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Into, const TCHAR* PartName,
	UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision)
{
	const FName UniqueName = MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(PartName));
	UInstancedStaticMeshComponent* Part = NewObject<UInstancedStaticMeshComponent>(this, UniqueName, RF_Transient);
	Part->SetMobility(EComponentMobility::Static);
	Part->SetStaticMesh(Mesh);
	if (Material) { Part->SetMaterial(0, Material); }
	// No shadow casting anywhere: every caster is a second draw in the shadow-depth pass, and a
	// roof that shadowed the hall would leave it lit by one mobile cascade's worth of luck.
	Part->SetCastShadow(false);
	Part->SetCanEverAffectNavigation(false);
	if (bCollision)
	{
		Part->ComponentTags.Add(SnorkelerVenueBlockTag);
		Part->SetCollisionProfileName(TEXT("BlockAll"));
		Part->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	}
	else
	{
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	Part->SetupAttachment(GetRootComponent());
	Into.Add(Part);
	return Part;
}

void ASnorkelerVenue::FinishParts(const TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Parts)
{
	// Registered only once every instance is in, so each part builds its render state once.
	for (UInstancedStaticMeshComponent* Part : Parts)
	{
		if (!IsValid(Part) || Part->IsRegistered()) { continue; }
		Part->RegisterComponent();
		AddInstanceComponent(Part);
	}
}

void ASnorkelerVenue::AddChecked(UInstancedStaticMeshComponent* Part, const FTransform& Transform)
{
	if (!Part) { return; }
	// Every shape used here (engine Cube / Cylinder) is a 100 cm unit centred on its pivot.
	const FBox InstanceBounds = FBox(FVector(-50.0), FVector(50.0)).TransformBy(Transform);
	// Shrunk by a centimetre so a part that only touches the reserve (the hall floor's edge) passes.
	const FBox Reserve = FBox(FVector(2150.0, ActivePoolBox.Min.Y - 450.0, 0.0), FVector(2850.0, ActivePoolBox.Min.Y - 80.0, 300.0)).ExpandBy(-1.0);
	if (InstanceBounds.Intersect(Reserve))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Venue] %s instance at %s would stand in the referees' table area; skipped"),
			*Part->GetName(), *Transform.GetLocation().ToString());
		return;
	}
	Part->AddInstance(Transform);
}

void ASnorkelerVenue::AddSpan(UInstancedStaticMeshComponent* Part, const FVector& MinCorner, const FVector& MaxCorner)
{
	const FVector Size = (MaxCorner - MinCorner).GetAbs();
	if (Size.X <= 0.0 || Size.Y <= 0.0 || Size.Z <= 0.0) { return; }
	AddChecked(Part, FTransform(FQuat::Identity, (MinCorner + MaxCorner) * 0.5, Size / 100.0));
}

void ASnorkelerVenue::AddTiledSpan(UInstancedStaticMeshComponent* Part, const FVector& MinCorner, const FVector& MaxCorner, double TileSize)
{
	const double Tile = FMath::Max(100.0, TileSize);
	const int32 CountX = FMath::Max(1, FMath::CeilToInt((MaxCorner.X - MinCorner.X) / Tile));
	const int32 CountY = FMath::Max(1, FMath::CeilToInt((MaxCorner.Y - MinCorner.Y) / Tile));
	const double StepX = (MaxCorner.X - MinCorner.X) / CountX;
	const double StepY = (MaxCorner.Y - MinCorner.Y) / CountY;
	// Neighbouring tiles overlap by a centimetre: same material, same plane, so no seam and no fight.
	for (int32 IndexX = 0; IndexX < CountX; ++IndexX)
	{
		for (int32 IndexY = 0; IndexY < CountY; ++IndexY)
		{
			const FVector TileMin(MinCorner.X + StepX * IndexX - (IndexX > 0 ? 1.0 : 0.0),
				MinCorner.Y + StepY * IndexY - (IndexY > 0 ? 1.0 : 0.0), MinCorner.Z);
			const FVector TileMax(MinCorner.X + StepX * (IndexX + 1), MinCorner.Y + StepY * (IndexY + 1), MaxCorner.Z);
			AddSpan(Part, TileMin, TileMax);
		}
	}
}

// ---------------------------------------------------------------------------
// INDOOR POOL - a covered hall
// ---------------------------------------------------------------------------
// Plan (cm): hall interior X -1600..6600, Y -1500..4300, i.e. ~9.7 m of floor beyond the deck at
// the ends, ~8.7 m on the south (the referees' side - kept clear), a 6-tier stand on the north.
// Walls 40 thick: tiled band Z 0..220, wall 220..650, glazing 650..950, wall 950..1150; roof slab
// 1150..1190 with two frosted roof-light strips over the water, trusses and fittings below it.
void ASnorkelerVenue::BuildIndoor()
{
	constexpr double HallX0 = -1600.0;
	constexpr double HallX1 = 6600.0;
	constexpr double HallY0 = -1500.0;
	constexpr double HallY1 = 4300.0;
	constexpr double WallT = 40.0;
	constexpr double RoofZ = 1150.0;
	constexpr double TileLen = 2000.0;

	UMaterialInterface* Plastic = LoadMaterial(PlasticMaterial);
	UMaterialInterface* Deck = LoadMaterial(DeckMaterial);
	UMaterialInterface* Metal = LoadMaterial(MetalMaterial);

	// One component per (mesh, material) pair = one draw call each (see docs/venues.md).
	UInstancedStaticMeshComponent* Floor = MakePart(IndoorParts, TEXT("IndoorFloor"), CubeMesh, Deck, true);
	UInstancedStaticMeshComponent* Wall = MakePart(IndoorParts, TEXT("IndoorWall"), CubeMesh, MakeTint(Plastic, IndoorWallColor, 0.85f), true);
	UInstancedStaticMeshComponent* Band = MakePart(IndoorParts, TEXT("IndoorTileBand"), CubeMesh, MakeTint(Plastic, IndoorTileBandColor, 0.25f), true);
	UInstancedStaticMeshComponent* Glass = MakePart(IndoorParts, TEXT("IndoorGlass"), CubeMesh, MakeTint(Plastic, IndoorGlassColor, 0.08f), false);
	UInstancedStaticMeshComponent* Steel = MakePart(IndoorParts, TEXT("IndoorSteel"), CubeMesh, Metal, false);
	UInstancedStaticMeshComponent* Seats = MakePart(IndoorParts, TEXT("IndoorStand"), CubeMesh, MakeTint(Plastic, IndoorSeatColor, 0.55f), true);
	UInstancedStaticMeshComponent* Fittings = MakePart(IndoorParts, TEXT("IndoorFittings"), CubeMesh, MakeTint(Plastic, IndoorFixtureColor, 1.f), false);

	// --- floor: the deck ring continued out to the walls, top at Z 0 like the deck.
	AddTiledSpan(Floor, FVector(HallX0, HallY0, -20.0), FVector(HallX1, SnorkelerVenueDeckY0, 0.0), TileLen);
	AddTiledSpan(Floor, FVector(HallX0, SnorkelerVenueDeckY1, -20.0), FVector(HallX1, HallY1, 0.0), TileLen);
	AddTiledSpan(Floor, FVector(HallX0, SnorkelerVenueDeckY0, -20.0), FVector(SnorkelerVenueDeckX0, SnorkelerVenueDeckY1, 0.0), TileLen);
	AddTiledSpan(Floor, FVector(SnorkelerVenueDeckX1, SnorkelerVenueDeckY0, -20.0), FVector(HallX1, SnorkelerVenueDeckY1, 0.0), TileLen);

	// --- the four walls, one horizontal course at a time. South / north runs own the corners.
	auto WallCourse = [&](UInstancedStaticMeshComponent* Part, double Z0, double Z1)
	{
		AddTiledSpan(Part, FVector(HallX0 - WallT, HallY0 - WallT, Z0), FVector(HallX1 + WallT, HallY0, Z1), TileLen);
		AddTiledSpan(Part, FVector(HallX0 - WallT, HallY1, Z0), FVector(HallX1 + WallT, HallY1 + WallT, Z1), TileLen);
		AddTiledSpan(Part, FVector(HallX0 - WallT, HallY0, Z0), FVector(HallX0, HallY1, Z1), TileLen);
		AddTiledSpan(Part, FVector(HallX1, HallY0, Z0), FVector(HallX1 + WallT, HallY1, Z1), TileLen);
	};
	WallCourse(Band, 0.0, 220.0);
	WallCourse(Wall, 220.0, 650.0);
	WallCourse(Glass, 650.0, 950.0);
	WallCourse(Wall, 950.0, RoofZ);

	// --- mullions every 6 m across the glazing, standing 10 cm proud of it.
	for (double PosX = HallX0 + 600.0; PosX < HallX1; PosX += 600.0)
	{
		AddSpan(Steel, FVector(PosX - 10.0, HallY0 - WallT, 650.0), FVector(PosX + 10.0, HallY0 + 10.0, 950.0));
		AddSpan(Steel, FVector(PosX - 10.0, HallY1 - 10.0, 650.0), FVector(PosX + 10.0, HallY1 + WallT, 950.0));
	}
	for (double PosY = HallY0 + 600.0; PosY < HallY1; PosY += 600.0)
	{
		AddSpan(Steel, FVector(HallX0 - WallT, PosY - 10.0, 650.0), FVector(HallX0 + 10.0, PosY + 10.0, 950.0));
		AddSpan(Steel, FVector(HallX1 - 10.0, PosY - 10.0, 650.0), FVector(HallX1 + WallT, PosY + 10.0, 950.0));
	}

	// --- roof: solid slab with two frosted roof-light strips along the pool (Y 250..750, 1750..2250).
	const double RoofBands[6] = { HallY0 - WallT, 250.0, 750.0, 1750.0, 2250.0, HallY1 + WallT };
	for (int32 BandIndex = 0; BandIndex < 5; ++BandIndex)
	{
		UInstancedStaticMeshComponent* RoofPart = (BandIndex % 2 == 1) ? Glass : Wall;
		AddTiledSpan(RoofPart, FVector(HallX0 - WallT, RoofBands[BandIndex], RoofZ),
			FVector(HallX1 + WallT, RoofBands[BandIndex + 1], RoofZ + 40.0), TileLen);
	}

	// --- trusses across the hall every 8.2 m, purlins along the roof-light edges.
	for (double PosX = HallX0 + 410.0; PosX < HallX1; PosX += 820.0)
	{
		AddTiledSpan(Steel, FVector(PosX - 15.0, HallY0, 1060.0), FVector(PosX + 15.0, HallY1, RoofZ), TileLen);
	}
	for (int32 EdgeIndex = 1; EdgeIndex < 5; ++EdgeIndex)
	{
		const double EdgeY = RoofBands[EdgeIndex];
		AddTiledSpan(Steel, FVector(HallX0, EdgeY - 10.0, 1120.0), FVector(HallX1, EdgeY + 10.0, RoofZ), TileLen);
	}

	// --- light fittings: three rows of long slim boxes hung under the trusses.
	for (double RowY : { 0.0, 1250.0, 2500.0 })
	{
		for (double PosX = 200.0; PosX <= 4800.0; PosX += 766.0)
		{
			AddSpan(Fittings, FVector(PosX - 120.0, RowY - 20.0, 980.0), FVector(PosX + 120.0, RowY + 20.0, 1000.0));
		}
	}

	// --- spectator stand on the north side: six stepped tiers against the wall.
	for (int32 Tier = 0; Tier < 6; ++Tier)
	{
		AddTiledSpan(Seats, FVector(400.0, 3330.0 + Tier * 150.0, 0.0), FVector(4600.0, HallY1, 60.0 * (Tier + 1)), TileLen);
	}

	// --- club banners on the long walls, above the tiled band: 2 cm proud of the wall, two colours
	// with a white stripe across the middle.
	{
		UInstancedStaticMeshComponent* const BannerA = KitPart(IndoorParts, CubeMesh, IndoorBannerColorA, 0.8f);
		UInstancedStaticMeshComponent* const BannerB = KitPart(IndoorParts, CubeMesh, IndoorBannerColorB, 0.8f);
		UInstancedStaticMeshComponent* const Stripe = KitPart(IndoorParts, CubeMesh, DeckWhiteColor, 0.8f);
		int32 Index = 0;
		for (double PosX = 250.0; PosX <= 4750.0; PosX += 900.0, ++Index)
		{
			for (const double WallY : { HallY0 + 2.0, HallY1 - 2.0 })
			{
				if (WallY > 0.0 && PosX > 350.0 && PosX < 4650.0) { continue; }   // the north stand hides the middle
				UInstancedStaticMeshComponent* const Banner = (Index % 2 == 0) ? BannerA : BannerB;
				AddBox(Banner, FVector(PosX, WallY, 440.0), FVector(170.0, 2.0, 300.0));
				AddBox(Stripe, FVector(PosX, WallY + (WallY < 0.0 ? 1.5 : -1.5), 470.0), FVector(170.0, 1.0, 36.0));
			}
		}
	}

	FinishParts(IndoorParts);
}

// ---------------------------------------------------------------------------
// BEACH POOL - sand, sea, palms
// ---------------------------------------------------------------------------
// The sea lies to the south, behind the referees' side, so the long TV-style shot across the pool
// ends in a horizon. Sand replaces the grass at the same Z -20 out to ~200 m; a shore ramp drops it
// to Z -80 between Y -2400 and -3200 and the (opaque, glossy) sea plane at Z -60 takes over at
// about Y -2930, where a strip of foam marks the waterline. Opaque on purpose: a translucent sea
// would be a second full-screen overdraw layer on top of the pool's.
// Past ~200 m a coarse ring of sand and sea runs on to 10 km (HorizonFar), the same as the grass ring
// in build_level.py: wherever the ground stops above the horizon, the sky atmosphere's own dark
// planet ground shows through as a dark band standing on the horizon.
void ASnorkelerVenue::BuildBeach()
{
	constexpr double SandFar = 20000.0;
	constexpr double SandTile = 5000.0;
	/** 10 km: below the horizon from any eye height the game uses (the edge must be further than
	    height / sqrt(2 height / planet radius), ~2.5 km at 3 m and ~10 km at 30 m). */
	constexpr double HorizonFar = 1000000.0;
	/** Big tiles: the ring is only ever a sliver at the horizon, so a few instances do. With vertex fog
	    on iOS its fog is interpolated from corners kilometres away, which reads as haze out there. */
	constexpr double HorizonTile = 250000.0;
	constexpr double ShoreTopY = -2400.0;
	constexpr double ShoreBottomY = -3200.0;
	constexpr double SeaZ = -60.0;
	constexpr double WaterlineY = -2933.0;     // where the ramp (Z -20 -> -80) crosses Z -60

	UMaterialInterface* Plastic = LoadMaterial(PlasticMaterial);

	UInstancedStaticMeshComponent* Sand = MakePart(BeachParts, TEXT("BeachSand"), CubeMesh, MakeTint(Plastic, BeachSandColor, 1.f), true);
	UInstancedStaticMeshComponent* Sea = MakePart(BeachParts, TEXT("BeachSea"), CubeMesh, MakeTint(Plastic, BeachSeaColor, 0.06f), true);
	UInstancedStaticMeshComponent* White = MakePart(BeachParts, TEXT("BeachWhite"), CubeMesh, MakeTint(Plastic, BeachWhiteColor, 0.6f), false);
	UInstancedStaticMeshComponent* Trunks = MakePart(BeachParts, TEXT("BeachTrunks"), CubeMesh, MakeTint(Plastic, BeachTrunkColor, 0.9f), false);
	UInstancedStaticMeshComponent* Fronds = MakePart(BeachParts, TEXT("BeachFronds"), CubeMesh, MakeTint(Plastic, BeachFrondColor, 0.7f), false);
	UInstancedStaticMeshComponent* Canopies = MakePart(BeachParts, TEXT("BeachCanopies"), CylinderMesh, MakeTint(Plastic, BeachCanopyColor, 0.65f), false);

	const double GroundTop = SnorkelerVenueGroundZ;
	const double GroundBottom = SnorkelerVenueGroundZ - 40.0;

	// --- sand: the grass strips' footprint, plus the beach running down to the shore on the south.
	AddTiledSpan(Sand, FVector(-SandFar, ShoreTopY, GroundBottom), FVector(SandFar + 5000.0, SnorkelerVenueDeckY0, GroundTop), SandTile);
	AddTiledSpan(Sand, FVector(-SandFar, SnorkelerVenueDeckY1, GroundBottom), FVector(SandFar + 5000.0, SandFar, GroundTop), SandTile);
	AddTiledSpan(Sand, FVector(-SandFar, SnorkelerVenueDeckY0, GroundBottom), FVector(SnorkelerVenueDeckX0, SnorkelerVenueDeckY1, GroundTop), SandTile);
	AddTiledSpan(Sand, FVector(SnorkelerVenueDeckX1, SnorkelerVenueDeckY0, GroundBottom), FVector(SandFar + 5000.0, SnorkelerVenueDeckY1, GroundTop), SandTile);
	// Outer ring to the horizon: north past the near sand, and west / east from the waterline north. It
	// starts at WaterlineY rather than at the top of the shore ramp, so the coast runs straight on past
	// the near beach instead of stepping ~5 m inland there (a notch, visible from the air).
	AddTiledSpan(Sand, FVector(-SandFar, SandFar, GroundBottom), FVector(SandFar + 5000.0, HorizonFar, GroundTop), HorizonTile);
	AddTiledSpan(Sand, FVector(-HorizonFar, WaterlineY, GroundBottom), FVector(-SandFar, HorizonFar, GroundTop), HorizonTile);
	AddTiledSpan(Sand, FVector(SandFar + 5000.0, WaterlineY, GroundBottom), FVector(HorizonFar, HorizonFar, GroundTop), HorizonTile);

	// --- shore ramp: tilted about X so its top face runs from (ShoreTopY, -20) down to (ShoreBottomY, -80).
	{
		const double Run = ShoreTopY - ShoreBottomY;                       // 800
		const double Drop = GroundTop - (-80.0);                            // 60
		const double Slope = FMath::Atan2(Drop, Run);
		const double Length = FMath::Sqrt(Run * Run + Drop * Drop);
		const FQuat Tilt(FVector::XAxisVector, Slope);                      // local +Y leans up toward the deck
		const FVector LocalUp = Tilt.RotateVector(FVector::UpVector);
		const double MidY = (ShoreTopY + ShoreBottomY) * 0.5;
		const double MidZ = (GroundTop - 80.0) * 0.5;
		for (double PosX = -SandFar + SandTile * 0.5; PosX < SandFar + 5000.0; PosX += SandTile)
		{
			const FVector Centre = FVector(PosX, MidY, MidZ) - LocalUp * 20.0;
			AddChecked(Sand, FTransform(Tilt, Centre, FVector((SandTile + 2.0) / 100.0, (Length + 4.0) / 100.0, 0.4)));
		}
	}

	// --- sea and the foam line at the water's edge, then the sea's outer ring: south to the horizon, and
	// west / east of the near beach up to the shore line, where the outer sand takes over.
	constexpr double SeaNearY = -60000.0;
	AddTiledSpan(Sea, FVector(-SandFar, SeaNearY, SeaZ - 20.0), FVector(SandFar + 5000.0, -2700.0, SeaZ), SandTile);
	AddTiledSpan(Sea, FVector(-HorizonFar, -HorizonFar, SeaZ - 20.0), FVector(HorizonFar, SeaNearY, SeaZ), HorizonTile);
	AddTiledSpan(Sea, FVector(-HorizonFar, SeaNearY, SeaZ - 20.0), FVector(-SandFar, ShoreTopY, SeaZ), HorizonTile);
	AddTiledSpan(Sea, FVector(SandFar + 5000.0, SeaNearY, SeaZ - 20.0), FVector(HorizonFar, ShoreTopY, SeaZ), HorizonTile);
	AddTiledSpan(White, FVector(-SandFar, WaterlineY - 60.0, SeaZ - 1.0), FVector(SandFar + 5000.0, WaterlineY + 60.0, SeaZ + 2.0), SandTile);

	// --- palms: a few on the beach side (none in front of the referees' table), more along the
	// north and at the ends. (base X, base Y, height, lean toward yaw, lean degrees)
	struct FSnorkelerVenuePalm { double PosX; double PosY; double Height; double LeanYaw; double Lean; };
	static const FSnorkelerVenuePalm Palms[] =
	{
		{ -1100.0, -1300.0, 820.0, 200.0, 14.0 }, {  900.0, -1750.0, 760.0, 250.0, 10.0 },
		{  4150.0, -1650.0, 880.0, 290.0, 12.0 }, { 6150.0, -1250.0, 780.0, 320.0, 16.0 },
		{   300.0,  3950.0, 900.0, 110.0, 12.0 }, { 1900.0,  4400.0, 760.0,  70.0,  8.0 },
		{  3300.0,  4000.0, 840.0, 100.0, 14.0 }, { 4900.0,  4500.0, 800.0,  60.0, 10.0 },
		{ -1500.0,  3500.0, 860.0, 150.0, 18.0 }, { 6500.0,  3600.0, 780.0,  30.0, 12.0 },
		{ -1600.0,  1100.0, 820.0, 180.0, 10.0 }, { 6600.0,  1400.0, 900.0,   0.0, 14.0 },
	};
	for (int32 PalmIndex = 0; PalmIndex < static_cast<int32>(UE_ARRAY_COUNT(Palms)); ++PalmIndex)
	{
		const FSnorkelerVenuePalm& Palm = Palms[PalmIndex];
		AddPalm(Trunks, Fronds, FVector(Palm.PosX, Palm.PosY, GroundTop), Palm.Height, Palm.LeanYaw, Palm.Lean, PalmIndex);
	}

	// --- parasols with a pair of loungers each, on the north sand.
	for (double PosX = 700.0; PosX <= 4700.0; PosX += 1000.0)
	{
		const double PosY = 3600.0;
		AddSpan(White, FVector(PosX - 4.0, PosY - 4.0, GroundTop), FVector(PosX + 4.0, PosY + 4.0, GroundTop + 250.0));
		AddChecked(Canopies, FTransform(FQuat::Identity, FVector(PosX, PosY, GroundTop + 250.0), FVector(2.6, 2.6, 0.14)));
		for (const double Side : { -95.0, 95.0 })
		{
			const double SeatX = PosX + Side;
			AddSpan(White, FVector(SeatX - 33.0, PosY - 70.0, GroundTop), FVector(SeatX + 33.0, PosY + 110.0, GroundTop + 30.0));
			// Backrest raised toward the pool (south), 55 degrees up.
			const FQuat Back(FVector::XAxisVector, FMath::DegreesToRadians(-55.0));
			AddChecked(White, FTransform(Back, FVector(SeatX, PosY - 90.0, GroundTop + 55.0), FVector(0.66, 0.75, 0.08)));
		}
	}

	// --- lifeguard tower on the beach, west of the referees' side.
	{
		constexpr double TowerX = -300.0;
		constexpr double TowerY = -1950.0;
		for (const double LegX : { -80.0, 80.0 })
		{
			for (const double LegY : { -80.0, 80.0 })
			{
				AddSpan(White, FVector(TowerX + LegX - 6.0, TowerY + LegY - 6.0, GroundTop),
					FVector(TowerX + LegX + 6.0, TowerY + LegY + 6.0, GroundTop + 320.0));
			}
		}
		AddSpan(White, FVector(TowerX - 110.0, TowerY - 110.0, GroundTop + 320.0), FVector(TowerX + 110.0, TowerY + 110.0, GroundTop + 336.0));
		AddSpan(White, FVector(TowerX - 60.0, TowerY - 100.0, GroundTop + 336.0), FVector(TowerX + 60.0, TowerY - 90.0, GroundTop + 420.0));
		AddChecked(Canopies, FTransform(FQuat::Identity, FVector(TowerX, TowerY, GroundTop + 520.0), FVector(2.8, 2.8, 0.12)));
		AddSpan(White, FVector(TowerX - 4.0, TowerY - 4.0, GroundTop + 336.0), FVector(TowerX + 4.0, TowerY + 4.0, GroundTop + 514.0));
	}

	// --- deck showers at the two north corners, arms toward the pool.
	AddShower(BeachParts, FVector(-330.0, 2980.0, 0.0), FVector(1.0, -1.0, 0.0));
	AddShower(BeachParts, FVector(5330.0, 2980.0, 0.0), FVector(-1.0, -1.0, 0.0));

	FinishParts(BeachParts);
}

void ASnorkelerVenue::AddPalm(UInstancedStaticMeshComponent* Trunk, UInstancedStaticMeshComponent* Fronds,
	const FVector& Base, double Height, double LeanYawDeg, double LeanDeg, int32 Seed)
{
	constexpr int32 Segments = 5;
	const double SegmentLen = Height / Segments;
	const double YawRad = FMath::DegreesToRadians(LeanYawDeg);

	// Trunk: the lean grows segment by segment, so it curves instead of standing like a pole.
	FVector Cursor = Base;
	FVector Direction = FVector::UpVector;
	for (int32 Segment = 0; Segment < Segments; ++Segment)
	{
		const double LeanRad = FMath::DegreesToRadians(LeanDeg * (Segment + 1) / Segments);
		Direction = FVector(FMath::Sin(LeanRad) * FMath::Cos(YawRad), FMath::Sin(LeanRad) * FMath::Sin(YawRad), FMath::Cos(LeanRad));
		const double Thickness = FMath::Lerp(44.0, 28.0, static_cast<double>(Segment) / (Segments - 1));
		const FQuat SegmentRot = FRotationMatrix::MakeFromZ(Direction).ToQuat();
		AddChecked(Trunk, FTransform(SegmentRot, Cursor + Direction * (SegmentLen * 0.5),
			FVector(Thickness / 100.0, Thickness / 100.0, (SegmentLen + 8.0) / 100.0)));
		Cursor += Direction * SegmentLen;
	}

	// Crown: eight fronds drooping alternately 18 and 36 degrees, turned a little per palm.
	constexpr int32 FrondCount = 8;
	const double Twist = 11.0 * Seed;
	for (int32 Frond = 0; Frond < FrondCount; ++Frond)
	{
		const double FrondYaw = FMath::DegreesToRadians(Twist + Frond * (360.0 / FrondCount));
		const double Droop = FMath::DegreesToRadians((Frond % 2 == 0) ? 18.0 : 36.0);
		const FVector FrondDir(FMath::Cos(Droop) * FMath::Cos(FrondYaw), FMath::Cos(Droop) * FMath::Sin(FrondYaw), -FMath::Sin(Droop));
		const FQuat FrondRot = FRotationMatrix::MakeFromXZ(FrondDir, FVector::UpVector).ToQuat();
		AddChecked(Fronds, FTransform(FrondRot, Cursor + FrondDir * 165.0, FVector(3.4, 0.8, 0.06)));
	}
}

// ---------------------------------------------------------------------------
// Kit helpers
// ---------------------------------------------------------------------------
UInstancedStaticMeshComponent* ASnorkelerVenue::KitPart(TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Into, UStaticMesh* Mesh,
	const FLinearColor& Color, float RoughnessValue, bool bMetal)
{
	// One component per (group, mesh, material) - the whole deck kit is a dozen draws, not hundreds.
	const FString Key = FString::Printf(TEXT("%p|%s|%s|%.2f|%d"), &Into, Mesh ? *Mesh->GetName() : TEXT("-"),
		*Color.ToString(), RoughnessValue, bMetal ? 1 : 0);
	if (TObjectPtr<UInstancedStaticMeshComponent>* Found = KitCache.Find(Key)) { return *Found; }
	UMaterialInterface* const Material = bMetal ? LoadMaterial(MetalMaterial) : MakeTint(LoadMaterial(PlasticMaterial), Color, RoughnessValue);
	UInstancedStaticMeshComponent* const Part = MakePart(Into, TEXT("VenueKit"), Mesh, Material, false);
	KitCache.Add(Key, Part);
	return Part;
}

void ASnorkelerVenue::AddBox(UInstancedStaticMeshComponent* Part, const FVector& Centre, const FVector& Size, const FQuat& Rotation)
{
	AddChecked(Part, FTransform(Rotation, Centre, Size / 100.0));
}

void ASnorkelerVenue::AddRod(UInstancedStaticMeshComponent* Part, const FVector& A, const FVector& B, double Radius)
{
	const FVector Delta = B - A;
	const double Length = Delta.Size();
	if (Length < 0.01) { return; }
	const FQuat Rotation = FRotationMatrix::MakeFromZ(Delta / Length).ToQuat();
	AddChecked(Part, FTransform(Rotation, (A + B) * 0.5, FVector(Radius * 2.0 / 100.0, Radius * 2.0 / 100.0, Length / 100.0)));
}

void ASnorkelerVenue::AddShower(TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Into, const FVector& Base, const FVector& Facing)
{
	UInstancedStaticMeshComponent* const Steel = KitPart(Into, CylinderMesh, FLinearColor::White, 0.3f, true);
	UInstancedStaticMeshComponent* const Dark = KitPart(Into, CubeMesh, DeckDarkColor, 0.5f);
	const FVector Dir = FVector(Facing.X, Facing.Y, 0.0).GetSafeNormal();
	const FVector Top = Base + FVector(0.0, 0.0, 225.0);
	AddRod(Steel, Base, Top, 4.5);                                                  // column
	AddRod(Steel, Top - FVector(0.0, 0.0, 4.0), Top + Dir * 38.0, 2.5);             // arm
	AddRod(Steel, Top + Dir * 38.0 - FVector(0.0, 0.0, 2.0), Top + Dir * 38.0 - FVector(0.0, 0.0, 8.0), 9.0);   // rose
	AddBox(Dark, Base + Dir * 6.0 + FVector(0.0, 0.0, 120.0), FVector(8.0, 8.0, 8.0));   // push button
	AddBox(Dark, Base + Dir * 38.0 + FVector(0.0, 0.0, 0.3), FVector(46.0, 46.0, 0.8));  // drain plate
}

void ASnorkelerVenue::AddDeckText(const FString& Text, const FVector& Location, const FVector& ReadDirection, float WorldSize)
{
	// TextRender faces its local +X and reads along local -Y with local +Z up the letters. Painted on the
	// deck it faces up (+Z) and reads along ReadDirection, so local Y = -ReadDirection.
	const FName UniqueName = MakeUniqueObjectName(this, UTextRenderComponent::StaticClass(), FName(TEXT("DeckMarking")));
	UTextRenderComponent* const Marking = NewObject<UTextRenderComponent>(this, UniqueName, RF_Transient);
	Marking->SetupAttachment(GetRootComponent());
	Marking->SetText(FText::FromString(Text));
	Marking->SetHorizontalAlignment(EHTA_Center);
	Marking->SetVerticalAlignment(EVRTA_TextCenter);
	Marking->SetWorldSize(WorldSize);
	Marking->SetTextRenderColor(DeckMarkingColor.ToFColor(true));
	Marking->SetCastShadow(false);
	Marking->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Marking->SetCanEverAffectNavigation(false);
	Marking->SetWorldLocationAndRotation(Location, FRotationMatrix::MakeFromXY(FVector::UpVector, -ReadDirection).Rotator());
	Marking->RegisterComponent();
	AddInstanceComponent(Marking);
	DeckTexts.Add(Marking);
}

// ---------------------------------------------------------------------------
// POOL DECK - what every pool has, in every venue
// ---------------------------------------------------------------------------
// Placed round what is already on the deck: backstroke-flag posts at X 500 / 4500 and ladders at
// X 1000 / 4000 on both long sides, starting blocks along both end walls (lanes Y 250..2250), the
// referees' table box (X 2150..2850, Y -450..-80) and the chief referee's station at X ~2950 on the
// south deck. The sub boxes are in the water off the north side (White X 1750..2250, Black
// 2750..3250), so the team benches sit on the deck behind them with the lifeguard chair between.
// Nothing here has collision (a swimmer who climbs out walks through a bench rather than snagging the
// camera on it) or casts a shadow.
void ASnorkelerVenue::BuildDeck()
{
	UInstancedStaticMeshComponent* const White = KitPart(DeckParts, CubeMesh, DeckWhiteColor, 0.45f);
	UInstancedStaticMeshComponent* const WhiteRod = KitPart(DeckParts, CylinderMesh, DeckWhiteColor, 0.45f);
	UInstancedStaticMeshComponent* const Rescue = KitPart(DeckParts, CubeMesh, DeckRescueColor, 0.5f);
	UInstancedStaticMeshComponent* const Wood = KitPart(DeckParts, CubeMesh, DeckWoodColor, 0.7f);
	UInstancedStaticMeshComponent* const Steel = KitPart(DeckParts, CubeMesh, FLinearColor::White, 0.3f, true);
	UInstancedStaticMeshComponent* const SteelRod = KitPart(DeckParts, CylinderMesh, FLinearColor::White, 0.3f, true);
	UInstancedStaticMeshComponent* const Dark = KitPart(DeckParts, CubeMesh, DeckDarkColor, 0.4f);
	UInstancedStaticMeshComponent* const DarkRod = KitPart(DeckParts, CylinderMesh, DeckDarkColor, 0.4f);
	UInstancedStaticMeshComponent* const Blue = KitPart(DeckParts, CubeMesh, DeckKickboardBlue, 0.5f);
	UInstancedStaticMeshComponent* const Yellow = KitPart(DeckParts, CubeMesh, DeckKickboardYellow, 0.5f);
	UInstancedStaticMeshComponent* const Bin = KitPart(DeckParts, CylinderMesh, DeckBinColor, 0.6f);
	UInstancedStaticMeshComponent* const RopeRed = KitPart(DeckParts, CylinderMesh, DeckRopeRed, 0.5f);
	UInstancedStaticMeshComponent* const RopeBlue = KitPart(DeckParts, CylinderMesh, DeckRopeBlue, 0.5f);

	const double PX0 = ActivePoolBox.Min.X, PX1 = ActivePoolBox.Max.X;
	const double PY0 = ActivePoolBox.Min.Y, PY1 = ActivePoolBox.Max.Y;
	const double PoolLen = PX1 - PX0, PoolWid = PY1 - PY0;
	const double PoolMidX = 0.5 * (PX0 + PX1), PoolMidY = 0.5 * (PY0 + PY1);
	const bool bShortPool = PoolLen < 3500.0;

	// --- lifeguard chair: north side, midway between the two teams' benches, facing the pool (-Y).
	{
		const FVector Base(PoolMidX, PY1 + 340.0, 0.0);
		const double SeatZ = 175.0;
		for (const double SX : { -1.0, 1.0 })
		{
			for (const double SY : { -1.0, 1.0 })
			{
				AddRod(WhiteRod, Base + FVector(SX * 52.0, SY * 44.0, 0.0), Base + FVector(SX * 38.0, SY * 30.0, SeatZ), 3.5);
			}
			// side rails and armrests
			AddRod(WhiteRod, Base + FVector(SX * 45.0, -37.0, 90.0), Base + FVector(SX * 45.0, 37.0, 90.0), 2.5);
			AddRod(WhiteRod, Base + FVector(SX * 40.0, -32.0, SeatZ + 28.0), Base + FVector(SX * 40.0, 30.0, SeatZ + 28.0), 2.5);
			AddRod(WhiteRod, Base + FVector(SX * 40.0, -32.0, SeatZ), Base + FVector(SX * 40.0, -32.0, SeatZ + 28.0), 2.5);
		}
		AddBox(White, Base + FVector(0.0, 0.0, SeatZ + 3.0), FVector(86.0, 70.0, 6.0));                  // seat
		AddBox(White, Base + FVector(0.0, 34.0, SeatZ + 45.0), FVector(86.0, 5.0, 70.0));                 // backrest
		AddBox(White, Base + FVector(0.0, -62.0, 95.0), FVector(70.0, 22.0, 4.0));                        // footrest
		for (double RungZ = 35.0; RungZ < SeatZ; RungZ += 35.0)                                           // ladder at the back
		{
			AddRod(WhiteRod, Base + FVector(-38.0, 50.0 - RungZ * 0.08, RungZ), Base + FVector(38.0, 50.0 - RungZ * 0.08, RungZ), 2.2);
		}
		AddBox(Rescue, Base + FVector(0.0, 37.5, SeatZ + 60.0), FVector(40.0, 1.5, 14.0));                // red band on the back
		AddBox(Rescue, Base + FVector(52.0, -10.0, SeatZ + 10.0), FVector(12.0, 90.0, 10.0),
			FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-30.0)));                                  // rescue tube, propped
	}

	// --- team benches on the north deck behind each team's sub box, backs to the pool's far side.
	for (const double CentreX : { PoolMidX - 500.0, PoolMidX + 500.0 })
	{
		const double Y = PY1 + 400.0;
		for (int32 Slat = 0; Slat < 3; ++Slat)
		{
			AddBox(Wood, FVector(CentreX, Y - 14.0 + Slat * 14.0, 45.0), FVector(560.0, 12.0, 4.0));
		}
		AddBox(Wood, FVector(CentreX, Y + 26.0, 72.0), FVector(560.0, 3.0, 12.0));
		AddBox(Wood, FVector(CentreX, Y + 26.0, 88.0), FVector(560.0, 3.0, 12.0));
		for (double LegX = CentreX - 250.0; LegX <= CentreX + 250.0; LegX += 125.0)
		{
			AddBox(Steel, FVector(LegX, Y, 21.0), FVector(5.0, 40.0, 42.0));
			AddBox(Steel, FVector(LegX, Y + 26.0, 70.0), FVector(5.0, 3.0, 56.0));
		}
	}

	// --- pace clocks at the west end (north corner) and the east end (south corner), facing the pool.
	for (const FVector& ClockBase : { FVector(PX0 - 430.0, PY1 + 280.0, 0.0), FVector(PX1 + 430.0, PY0 - 280.0, 0.0) })
	{
		const FVector Face = (ClockBase.X < PoolMidX) ? FVector::ForwardVector : FVector::BackwardVector;
		const FVector Up = FVector::UpVector;
		const FVector Side = FVector::CrossProduct(Up, Face);
		const FVector Centre = ClockBase + FVector(0.0, 0.0, 250.0);
		AddBox(Steel, ClockBase + FVector(0.0, 0.0, 2.0), FVector(50.0, 50.0, 4.0));
		AddRod(SteelRod, ClockBase, Centre - Up * 40.0, 5.0);
		AddRod(DarkRod, Centre - Face * 5.0, Centre + Face * 1.0, 52.0);                              // rim / body
		AddRod(WhiteRod, Centre + Face * 1.0, Centre + Face * 2.0, 46.0);                             // dial
		for (int32 Tick = 0; Tick < 12; ++Tick)
		{
			const double Angle = Tick * UE_TWO_PI / 12.0;
			const FVector Radial = Up * FMath::Cos(Angle) + Side * FMath::Sin(Angle);
			const bool bQuarter = (Tick % 3 == 0);
			const FQuat Along = FRotationMatrix::MakeFromXZ(Face, Radial).ToQuat();                   // local Z along the radius
			AddBox(Dark, Centre + Face * 2.4 + Radial * (bQuarter ? 38.0 : 40.0), FVector(0.6, bQuarter ? 3.0 : 1.6, bQuarter ? 10.0 : 6.0), Along);
		}
		// hands: minute, second (sweep, in the rescue colour) and a centre boss
		const FVector Minute = (Up * FMath::Cos(1.1) + Side * FMath::Sin(1.1));
		const FVector Second = (Up * FMath::Cos(3.6) + Side * FMath::Sin(3.6));
		AddBox(Dark, Centre + Face * 3.0 + Minute * 16.0, FVector(0.6, 3.0, 34.0), FRotationMatrix::MakeFromXZ(Face, Minute).ToQuat());
		AddBox(Rescue, Centre + Face * 3.6 + Second * 17.0, FVector(0.6, 1.4, 42.0), FRotationMatrix::MakeFromXZ(Face, Second).ToQuat());
		AddRod(DarkRod, Centre + Face * 2.0, Centre + Face * 4.5, 2.5);
	}

	// --- lane-rope storage reels on the east end deck: the ropes are off over the court (UWH), so
	// they are wound up here in their FR colours. Axle along Y, on an A-frame with wheels.
	for (const double ReelY : { PY0 + 0.224 * PoolWid, PY1 - 0.224 * PoolWid })
	{
		const FVector Axle(PX1 + 360.0, ReelY, 78.0);
		const double HalfW = 100.0;
		AddRod(SteelRod, Axle - FVector(0.0, HalfW + 16.0, 0.0), Axle + FVector(0.0, HalfW + 16.0, 0.0), 4.0);
		for (const double SY : { -1.0, 1.0 })
		{
			const FVector End = Axle + FVector(0.0, SY * HalfW, 0.0);
			AddRod(WhiteRod, End - FVector(0.0, 2.0, 0.0), End + FVector(0.0, 2.0, 0.0), 64.0);         // flange
			for (const double SX : { -1.0, 1.0 })                                                       // A-frame legs
			{
				const FVector Foot = End + FVector(SX * 55.0, SY * 12.0, -66.0);
				AddRod(SteelRod, End + FVector(0.0, SY * 12.0, 0.0), Foot, 3.0);
				AddRod(DarkRod, Foot + FVector(0.0, -5.0, 0.0), Foot + FVector(0.0, 5.0, 0.0), 12.0);   // wheel
			}
		}
		// wound rope: three ropes side by side, the float colours alternating as they do on a real reel
		UInstancedStaticMeshComponent* const Bands[3] = { RopeBlue, WhiteRod, RopeRed };
		for (int32 Band = 0; Band < 3; ++Band)
		{
			const double Y0 = -HalfW + 2.0 + Band * (2.0 * HalfW - 4.0) / 3.0;
			const double Y1 = Y0 + (2.0 * HalfW - 4.0) / 3.0 - 1.0;
			AddRod(Bands[Band], Axle + FVector(0.0, Y0, 0.0), Axle + FVector(0.0, Y1, 0.0), 52.0 - Band * 3.0);
		}
	}

	// --- kickboard rack on the west end deck, south corner.
	{
		const FVector Base(PX0 - 420.0, PY0 + 330.0, 0.0);
		for (const double SX : { -1.0, 1.0 })
		{
			for (const double SY : { -1.0, 1.0 })
			{
				AddRod(SteelRod, Base + FVector(SX * 28.0, SY * 62.0, 0.0), Base + FVector(SX * 28.0, SY * 62.0, 105.0), 2.0);
			}
		}
		for (const double ShelfZ : { 12.0, 58.0 })
		{
			AddBox(Steel, Base + FVector(0.0, 0.0, ShelfZ), FVector(58.0, 126.0, 2.0));
			for (const double StackY : { -30.0, 30.0 })
			{
				for (int32 Board = 0; Board < 9; ++Board)
				{
					UInstancedStaticMeshComponent* const Colour = ((Board + (StackY > 0.0 ? 1 : 0)) % 2 == 0) ? Blue : Yellow;
					AddBox(Colour, Base + FVector(0.0, StackY, ShelfZ + 2.6 + Board * 3.3), FVector(46.0, 52.0, 3.0),
						FQuat(FVector::UpVector, FMath::DegreesToRadians(((Board * 7) % 5 - 2) * 1.5)));   // not perfectly stacked
				}
			}
		}
		AddBox(Steel, Base + FVector(0.0, 0.0, 104.0), FVector(58.0, 126.0, 2.0));
	}

	// --- lifebuoys on posts, two per long side, facing the water.
	const double LbSouthW = bShortPool ? (PX0 + 550.0) : 1500.0;
	const double LbSouthE = bShortPool ? (PX1 - 400.0) : 3650.0;
	const double LbNorthW = bShortPool ? (PX0 + 350.0) : 1450.0;
	const double LbNorthE = bShortPool ? (PX1 - 350.0) : 3550.0;
	for (const FVector& PostBase : { FVector(LbSouthW, PY0 - 300.0, 0.0), FVector(LbSouthE, PY0 - 300.0, 0.0),
		FVector(LbNorthW, PY1 + 320.0, 0.0), FVector(LbNorthE, PY1 + 320.0, 0.0) })
	{
		const FVector Face = (PostBase.Y < PoolMidY) ? FVector::RightVector : FVector::LeftVector;
		const FVector Centre = PostBase + FVector(0.0, 0.0, 135.0) + Face * 6.0;
		AddRod(SteelRod, PostBase, PostBase + FVector(0.0, 0.0, 180.0), 3.5);
		constexpr int32 Segments = 12;
		constexpr double RingRadius = 30.0;
		for (int32 Segment = 0; Segment < Segments; ++Segment)
		{
			const double Angle = (Segment + 0.5) * UE_TWO_PI / Segments;
			const FVector Radial = FVector::UpVector * FMath::Cos(Angle) + FVector::ForwardVector * FMath::Sin(Angle);
			const FVector Tangent = FVector::CrossProduct(Face, Radial);
			AddBox((Segment / 2) % 2 == 0 ? Rescue : White, Centre + Radial * RingRadius, FVector(12.0, 12.0, RingRadius * UE_TWO_PI / Segments + 1.5),
				FRotationMatrix::MakeFromZY(Tangent, Face).ToQuat());
		}
	}

	// --- bins at the four deck corners.
	for (const FVector& BinBase : { FVector(PX0 - 520.0, PY0 - 520.0, 0.0), FVector(PX0 - 520.0, PY1 + 520.0, 0.0),
		FVector(PX1 + 520.0, PY1 + 520.0, 0.0), FVector(PX1 + 520.0, PY0 - 520.0, 0.0) })
	{
		AddRod(Bin, BinBase, BinBase + FVector(0.0, 0.0, 88.0), 24.0);
		AddRod(DarkRod, BinBase + FVector(0.0, 0.0, 88.0), BinBase + FVector(0.0, 0.0, 93.0), 26.0);
	}

	// --- painted deck markings along both long sides, read standing on the deck facing the water:
	// NO DIVING alternating with the depth (the basin is 3 m throughout, water 2.9 m below the coping).
	for (int32 Index = 0; Index < 4; ++Index)
	{
		static const double MarkFrac[4] = { 0.15, 0.36, 0.66, 0.85 };
		const double SouthX = PX0 + MarkFrac[Index] * PoolLen;
		const double NorthX = PX1 - MarkFrac[Index] * PoolLen;
		const bool bDepth = (Index % 2 == 1);
		const FString Text = bDepth ? TEXT("3.0 M") : TEXT("NO DIVING");
		const float Size = bDepth ? 60.f : 44.f;
		AddDeckText(Text, FVector(SouthX, PY0 - 175.0, 0.4), FVector::BackwardVector, Size); // south side
		AddDeckText(Text, FVector(NorthX, PY1 + 175.0, 0.4), FVector::ForwardVector, Size);  // north side
	}

	FinishParts(DeckParts);
}

// ---------------------------------------------------------------------------
// OUTDOOR POOL - the grass, fenced, with a changing block, trees and a lawn
// ---------------------------------------------------------------------------
void ASnorkelerVenue::BuildOutdoor()
{
	const double G = SnorkelerVenueGroundZ;
	UInstancedStaticMeshComponent* const Fence = KitPart(OutdoorParts, CubeMesh, OutdoorFenceColor, 0.55f);
	UInstancedStaticMeshComponent* const Walls = KitPart(OutdoorParts, CubeMesh, OutdoorBuildingColor, 0.85f);
	UInstancedStaticMeshComponent* const Roof = KitPart(OutdoorParts, CubeMesh, OutdoorRoofColor, 0.7f);
	UInstancedStaticMeshComponent* const Doors = KitPart(OutdoorParts, CubeMesh, OutdoorDoorColor, 0.5f);
	UInstancedStaticMeshComponent* const Glass = KitPart(OutdoorParts, CubeMesh, FLinearColor(0.10f, 0.14f, 0.17f), 0.1f);
	UInstancedStaticMeshComponent* const Trunk = KitPart(OutdoorParts, CylinderMesh, OutdoorTrunkColor, 0.9f);
	UInstancedStaticMeshComponent* const Canopy = KitPart(OutdoorParts, CylinderMesh, OutdoorUmbrellaColor, 0.6f);
	UInstancedStaticMeshComponent* const White = KitPart(OutdoorParts, CubeMesh, DeckWhiteColor, 0.5f);
	UInstancedStaticMeshComponent* const WhiteRod = KitPart(OutdoorParts, CylinderMesh, DeckWhiteColor, 0.5f);
	UInstancedStaticMeshComponent* const Path = MakePart(OutdoorParts, TEXT("OutdoorPath"), CubeMesh, LoadMaterial(DeckMaterial), false);
	UStaticMesh* LeafMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Pool/Meshes/SM_SphereLow.SM_SphereLow"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!LeafMesh) { LeafMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"), nullptr, LOAD_NoWarn | LOAD_Quiet); }
	UInstancedStaticMeshComponent* const Leaves = LeafMesh ? KitPart(OutdoorParts, LeafMesh, OutdoorLeafColor, 0.8f) : nullptr;

	// --- perimeter fence 80 cm off the deck edge: posts every 2.5 m, top and bottom rails, pickets every
	// 15 cm, with a 3 m gate on the west side leading to the changing block.
	{
		constexpr double Off = 80.0;
		const double X0 = SnorkelerVenueDeckX0 - Off, X1 = SnorkelerVenueDeckX1 + Off;
		const double Y0 = SnorkelerVenueDeckY0 - Off, Y1 = SnorkelerVenueDeckY1 + Off;
		const double H = 150.0;
		const double GateY0 = 1100.0, GateY1 = 1400.0;
		auto Run = [&](const FVector& A, const FVector& B)
		{
			const FVector D = B - A;
			const double Len = D.Size();
			const FVector Dir = D / Len;
			const FQuat Rot = FRotationMatrix::MakeFromX(Dir).ToQuat();
			for (const double RailZ : { G + 12.0, G + H - 6.0 })
			{
				AddBox(Fence, (A + B) * 0.5 + FVector(0.0, 0.0, RailZ), FVector(Len, 4.0, 4.0), Rot);
			}
			const int32 Posts = FMath::Max(1, FMath::RoundToInt(Len / 250.0));
			for (int32 P = 0; P <= Posts; ++P)
			{
				AddBox(Fence, A + D * (double(P) / Posts) + FVector(0.0, 0.0, G + H * 0.5 + 5.0), FVector(7.0, 7.0, H + 10.0));
			}
			const int32 Pickets = FMath::FloorToInt(Len / 15.0);
			for (int32 P = 1; P < Pickets; ++P)
			{
				AddBox(Fence, A + Dir * (P * 15.0) + FVector(0.0, 0.0, G + H * 0.5), FVector(2.0, 2.0, H - 4.0));
			}
		};
		Run(FVector(X0, Y0, 0.0), FVector(X1, Y0, 0.0));
		Run(FVector(X0, Y1, 0.0), FVector(X1, Y1, 0.0));
		Run(FVector(X1, Y0, 0.0), FVector(X1, Y1, 0.0));
		Run(FVector(X0, Y0, 0.0), FVector(X0, GateY0, 0.0));
		Run(FVector(X0, GateY1, 0.0), FVector(X0, Y1, 0.0));
		// the path from the gate across the grass to the changing block's doors
		constexpr double BlockFaceX = -2000.0;   // the changing block's east (door) face, below
		AddBox(Path, FVector((BlockFaceX + X0) * 0.5, (GateY0 + GateY1) * 0.5, G + 1.0), FVector(X0 - BlockFaceX, GateY1 - GateY0, 4.0));
	}

	// --- changing block on the west lawn: walls, an overhanging flat roof, two doors and a window band
	// facing the pool, and a sign.
	{
		const double BX0 = -3200.0, BX1 = -2000.0, BY0 = 250.0, BY1 = 2250.0, H = 330.0;
		AddBox(Walls, FVector((BX0 + BX1) * 0.5, (BY0 + BY1) * 0.5, G + H * 0.5), FVector(BX1 - BX0, BY1 - BY0, H));
		AddBox(Roof, FVector((BX0 + BX1) * 0.5, (BY0 + BY1) * 0.5, G + H + 10.0), FVector(BX1 - BX0 + 80.0, BY1 - BY0 + 80.0, 20.0));
		for (const double DoorY : { 900.0, 1600.0 })
		{
			AddBox(Doors, FVector(BX1 + 2.0, DoorY, G + 105.0), FVector(4.0, 110.0, 210.0));
			AddBox(White, FVector(BX1 + 3.0, DoorY, G + 230.0), FVector(3.0, 120.0, 10.0));
		}
		AddBox(Glass, FVector(BX1 + 2.0, 380.0 + 250.0, G + 250.0), FVector(3.0, 500.0, 60.0));
		AddBox(Glass, FVector(BX1 + 2.0, 2120.0 - 250.0, G + 250.0), FVector(3.0, 500.0, 60.0));
		const FName SignName = MakeUniqueObjectName(this, UTextRenderComponent::StaticClass(), FName(TEXT("OutdoorSign")));
		UTextRenderComponent* const Sign = NewObject<UTextRenderComponent>(this, SignName, RF_Transient);
		Sign->SetupAttachment(GetRootComponent());
		Sign->SetText(FText::FromString(TEXT("CHANGING ROOMS")));
		Sign->SetHorizontalAlignment(EHTA_Center);
		Sign->SetVerticalAlignment(EVRTA_TextCenter);
		Sign->SetWorldSize(36.f);
		Sign->SetTextRenderColor(OutdoorDoorColor.ToFColor(true));
		Sign->SetCastShadow(false);
		Sign->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Sign->SetWorldLocationAndRotation(FVector(BX1 + 4.0, 1250.0, G + 295.0), FRotator(0.0, 0.0, 0.0));
		Sign->RegisterComponent();
		AddInstanceComponent(Sign);
		OutdoorTexts.Add(Sign);
	}

	// --- trees round the lawn, well outside the fence: a trunk and three overlapping crowns each.
	struct FSnorkelerVenueTree { double X, Y, Height, Crown; };
	static const FSnorkelerVenueTree Trees[] =
	{
		{ -2600.0, -1600.0, 420.0, 230.0 }, { -700.0, -2000.0, 380.0, 200.0 }, { 1300.0, -2300.0, 460.0, 250.0 },
		{ 3600.0, -2200.0, 400.0, 220.0 }, { 5900.0, -1800.0, 440.0, 240.0 }, { 7200.0, 300.0, 380.0, 210.0 },
		{ 7300.0, 2500.0, 470.0, 250.0 }, { 6000.0, 4500.0, 420.0, 230.0 }, { 3200.0, 4900.0, 450.0, 260.0 },
		{ 700.0, 4700.0, 400.0, 220.0 }, { -1900.0, 4000.0, 430.0, 240.0 }, { -3900.0, 3300.0, 390.0, 210.0 },
	};
	for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(Trees)); ++Index)
	{
		const FSnorkelerVenueTree& T = Trees[Index];
		const FVector Base(T.X, T.Y, G);
		const double Turn = Index * 1.73;
		const FVector Lean(FMath::Cos(Turn) * 26.0, FMath::Sin(Turn) * 26.0, 0.0);
		const FVector Fork = Base + Lean * 0.6 + FVector(0.0, 0.0, T.Height * 0.72);
		// Tapered two-stage trunk + 3 spreading primary boughs
		AddRod(Trunk, Base, Base + Lean * 0.35 + FVector(0.0, 0.0, T.Height * 0.48), 22.0);
		AddRod(Trunk, Base + Lean * 0.32 + FVector(0.0, 0.0, T.Height * 0.44), Fork + FVector(0.0, 0.0, T.Height * 0.34), 14.0);
		for (int32 B = 0; B < 3; ++B)
		{
			const double BA = Turn + B * (UE_TWO_PI / 3.0) + 0.4;
			const FVector BEnd = Fork + FVector(FMath::Cos(BA) * T.Crown * 0.58, FMath::Sin(BA) * T.Crown * 0.58, T.Crown * 0.45);
			AddRod(Trunk, Fork, BEnd, 8.5);
		}
		if (!Leaves) { continue; }
		// 14 overlapping irregular leaf-cluster boughs (lower skirt, mid ring, sunlit upper crown)
		const FVector CrownBase = Base + Lean + FVector(0.0, 0.0, T.Height);
		for (int32 C = 0; C < 14; ++C)
		{
			const double Layer = (C < 6) ? 0.0 : ((C < 11) ? 1.0 : 2.0);
			const double CountInLayer = (C < 6) ? 6.0 : ((C < 11) ? 5.0 : 3.0);
			const double LocalIdx = (C < 6) ? double(C) : ((C < 11) ? double(C - 6) : double(C - 11));
			const double A = Turn + Layer * 0.78 + LocalIdx * (UE_TWO_PI / CountInLayer) + 0.25 * FMath::Sin(double(Index * 7 + C * 3));
			const double RadialFrac = (Layer == 0.0) ? 0.62 : ((Layer == 1.0) ? 0.42 : 0.18);
			const double Jitter = 0.85 + 0.30 * (0.5 + 0.5 * FMath::Sin(double(Index * 11 + C * 5)));
			const FVector Offset(
				FMath::Cos(A) * T.Crown * RadialFrac * Jitter,
				FMath::Sin(A) * T.Crown * RadialFrac * Jitter,
				T.Crown * (0.04 + Layer * 0.28) + 18.0 * FMath::Cos(double(C * 2.3 + Index)));
			const double R = T.Crown * ((Layer == 0.0) ? 0.54 : ((Layer == 1.0) ? 0.50 : 0.44)) * (0.86 + 0.24 * (0.5 + 0.5 * FMath::Cos(double(C * 3.7 + Index))));
			const FRotator ClustRot(12.0 * FMath::Sin(double(C * 1.9 + Index)), FMath::RadiansToDegrees(A), 10.0 * FMath::Cos(double(C * 2.1)));
			AddChecked(Leaves, FTransform(ClustRot.Quaternion(), CrownBase + Offset,
				FVector(R * 1.12 / 50.0, R * 0.96 / 50.0, R * 0.72 / 50.0)));
		}
	}

	// --- lawn umbrellas with a pair of loungers each, north of the fence.
	for (double PosX = 800.0; PosX <= 4200.0; PosX += 1130.0)
	{
		const double PosY = 3750.0;
		AddRod(WhiteRod, FVector(PosX, PosY, G), FVector(PosX, PosY, G + 240.0), 3.0);
		AddChecked(Canopy, FTransform(FQuat::Identity, FVector(PosX, PosY, G + 240.0), FVector(2.4, 2.4, 0.12)));
		for (const double Side : { -90.0, 90.0 })
		{
			const double SeatX = PosX + Side;
			AddBox(White, FVector(SeatX, PosY + 20.0, G + 18.0), FVector(62.0, 170.0, 8.0));
			AddBox(White, FVector(SeatX, PosY - 80.0, G + 50.0), FVector(62.0, 70.0, 6.0), FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-50.0)));
			for (const double LegY : { -55.0, 95.0 })
			{
				AddBox(White, FVector(SeatX, PosY + LegY, G + 8.0), FVector(58.0, 4.0, 16.0));
			}
		}
	}

	// --- deck showers at the two north corners.
	AddShower(OutdoorParts, FVector(-330.0, 2980.0, 0.0), FVector(1.0, -1.0, 0.0));
	AddShower(OutdoorParts, FVector(5330.0, 2980.0, 0.0), FVector(-1.0, -1.0, 0.0));

	FinishParts(OutdoorParts);
}

void ASnorkelerVenue::ApplyUnderwaterPostProcessToWorld(UWorld* World)
{
	if (!World) { return; }
	for (TActorIterator<ASnorkelerVenue> VIt(World); VIt; ++VIt)
	{
		if (IsValid(*VIt))
		{
			(*VIt)->ApplyUnderwaterPostProcessForVenue((*VIt)->GetVenue());
			break;
		}
	}
}
