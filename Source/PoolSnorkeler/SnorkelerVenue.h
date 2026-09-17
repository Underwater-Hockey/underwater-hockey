// PoolSnorkeler - selectable venues: what surrounds the one pool (docs/venues.md).
//
// There is exactly one level, /Game/Pool/Maps/PoolLevel, built once by Scripts/build_level.py in
// the Windows editor. A venue is therefore not a map: it is runtime dressing layered onto that
// level. The pool, the water, the court, the kerbs and the goals are identical in every venue; only
// the surroundings, the sky and the lighting change.
//
//   INDOOR POOL   a covered hall: deck-coloured floor out to four walls, a tiled band, a high
//                 glazing strip, a roof with frosted roof-lights, steel trusses, light fittings and
//                 a stand along the north side. Sun and sky light turned down, clouds hidden.
//   OUTDOOR POOL  the level exactly as build_level.py saved it (grass, open sky). Nothing is added.
//   BEACH POOL    sand instead of grass, a shore ramp down to an opaque sea to the south, palms,
//                 parasols with loungers and a lifeguard tower. Warmer, brighter sun, clearer air.
//
// All dressing is instanced static meshes of the engine's basic shapes, one component per
// (mesh, material) pair, so each venue adds a handful of draw calls rather than hundreds. The
// level's own lights, fog, clouds, grass and water material are found at runtime and adjusted; their
// original values are captured on the first switch and put back exactly when OUTDOOR is chosen.
//
// The deck beside the south long side, X 2150..2850, Y -450..-80, Z 0..300, is reserved for the
// referees' table and scoreboard: every instance is checked against that box and refused if it
// would intrude (GetReservedDeckBox).
//
// Render-less processes (-nullrhi, the headless sim batches) never spawn this actor.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SnorkelerVenue.generated.h"

class UInstancedStaticMeshComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UDirectionalLightComponent;
class USkyLightComponent;
class UExponentialHeightFogComponent;
class USceneComponent;

/** The surroundings of the pool. Order is the order of the tiles on the settings page. */
UENUM(BlueprintType)
enum class EUwhVenue : uint8
{
	Indoor  UMETA(DisplayName = "Indoor pool"),
	Outdoor UMETA(DisplayName = "Outdoor pool"),
	Beach   UMETA(DisplayName = "Beach pool"),
	Count   UMETA(Hidden),
};

/** What the level looked like before any venue touched it. Plain struct, never reflected: it only
    holds weak pointers to level components and the values to put back. */
struct FSnorkelerVenueWorldSnapshot
{
	bool bTaken = false;

	TWeakObjectPtr<UDirectionalLightComponent> Sun;
	float SunIntensity = 0.f;
	FColor SunColor = FColor::White;

	TWeakObjectPtr<USkyLightComponent> SkyLight;
	float SkyIntensity = 0.f;
	FColor SkyColor = FColor::White;

	TWeakObjectPtr<UExponentialHeightFogComponent> Fog;
	float FogDensity = 0.f;
	float FogStartDistance = 0.f;
	FLinearColor FogColor = FLinearColor::White;

	/** Volumetric cloud components and whether each was visible. */
	TArray<TWeakObjectPtr<USceneComponent>> Clouds;
	TArray<bool> CloudVisible;

	/** The grass planes around the deck and whether each was visible. */
	TArray<TWeakObjectPtr<UStaticMeshComponent>> Ground;
	TArray<bool> GroundVisible;

	/** The pool's water plane and the material it was saved with. */
	TWeakObjectPtr<UStaticMeshComponent> Water;
	TWeakObjectPtr<UMaterialInterface> WaterMaterial;
};

/**
 * Builds and switches the venue dressing. One per world, spawned on demand by
 * ASnorkelerPlayerController (FindOrSpawn), which also owns the settings page that picks it.
 * The choice persists in GameUserSettings.ini (section /Script/PoolSnorkeler.SnorkelerVenue,
 * key Venue), which on an iPhone lives under the app's own Documents / Library container and
 * survives relaunches and app updates.
 */
UCLASS(NotPlaceable)
class POOLSNORKELER_API ASnorkelerVenue : public AActor
{
	GENERATED_BODY()

public:
	ASnorkelerVenue();

	/** Applies the saved venue (OUTDOOR when nothing is saved), via ApplySavedVenueOnce. */
	virtual void BeginPlay() override;

	/** Applies the saved venue the first time it is called; later calls do nothing. FindOrSpawn calls
	    it straight after spawning, because an actor spawned while the world is still routing
	    BeginPlay (the player controller's own BeginPlay) is not guaranteed a BeginPlay of its own. */
	void ApplySavedVenueOnce();

	/** Switch the surroundings now - no level reload. bSaveChoice writes it to GameUserSettings.ini. */
	UFUNCTION(BlueprintCallable, Category = "Venue") void SetVenue(EUwhVenue NewVenue, bool bSaveChoice = true);
	UFUNCTION(BlueprintPure, Category = "Venue") EUwhVenue GetVenue() const { return CurrentVenue; }

	/** The venue actor of this world, spawned if there is none yet. Null in a render-less process. */
	static ASnorkelerVenue* FindOrSpawn(UWorld* World);

	/** Persistence (GConfig, GGameUserSettingsIni). */
	/** The IsSky sky dome spawned under the mobile renderer (see BeginPlay); null elsewhere. */
	UPROPERTY() TWeakObjectPtr<AActor> MobileSkySphere;
	static EUwhVenue LoadSavedVenue();
	static void SaveVenueChoice(EUwhVenue ChosenVenue);

	/** "INDOOR POOL" etc., for the settings page, in the current language (SnorkelerLocalization.h). */
	static const TCHAR* GetVenueLabel(EUwhVenue ForVenue);
	/** "Indoor pool" etc., sentence case, for the home page's GAME SETTINGS summary. */
	static const TCHAR* GetVenueShortLabel(EUwhVenue ForVenue);
	/** One short line under the label. */
	static const TCHAR* GetVenueDetail(EUwhVenue ForVenue);
	/** The token written to the ini ("Indoor" / "Outdoor" / "Beach"). */
	static const TCHAR* GetVenueToken(EUwhVenue ForVenue);
	/** Accepts indoor / outdoor / beach (any case, also hall / outside / sea, or 0 / 1 / 2). */
	static bool ParseVenueName(const FString& VenueName, EUwhVenue& OutVenue);

	/** The deck box another team's referees' table and scoreboard stand in. No dressing may intrude. */
	static FBox GetReservedDeckBox();

	// ---- materials (soft, with the engine's BasicShapeMaterial as the last resort) ------------
	/** Base of every tinted part: needs Color / Roughness parameters. */
	UPROPERTY(EditAnywhere, Category = "Venue|Materials") TSoftObjectPtr<UMaterialInterface> PlasticMaterial;
	/** The hall floor continues the deck. */
	UPROPERTY(EditAnywhere, Category = "Venue|Materials") TSoftObjectPtr<UMaterialInterface> DeckMaterial;
	/** Trusses and mullions. */
	UPROPERTY(EditAnywhere, Category = "Venue|Materials") TSoftObjectPtr<UMaterialInterface> MetalMaterial;

	// ---- indoor --------------------------------------------------------------------------------
	/** Sun intensity as a fraction of the level's own. The roof casts no shadow (a shadowed hall
	    would hang on one mobile cascade), so this stands in for daylight through the glazing plus
	    the hall's own fittings - mobile forward shading renders no dynamic point lights at all
	    (r.MobileNumDynamicPointLights=0), so real lamps are not an option. */
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") float IndoorSunIntensityScale = 0.45f;
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorSunColor = FLinearColor(0.93f, 0.96f, 1.f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") float IndoorSkyIntensityScale = 0.8f;
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorSkyColor = FLinearColor(1.f, 0.95f, 0.88f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") float IndoorFogDensityScale = 0.5f;
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") float IndoorFogStartDistance = 1500.f;
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorFogColor = FLinearColor(0.42f, 0.42f, 0.40f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorWallColor = FLinearColor(0.80f, 0.78f, 0.73f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorTileBandColor = FLinearColor(0.16f, 0.50f, 0.58f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorGlassColor = FLinearColor(0.62f, 0.74f, 0.80f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorSeatColor = FLinearColor(0.08f, 0.22f, 0.52f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorFixtureColor = FLinearColor(1.f, 1.f, 0.97f);
	/** Pool-surface reflection indoors: the ceiling, not a blue sky. M_Water parameters. */
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorWaterHorizonColor = FLinearColor(0.55f, 0.56f, 0.54f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorWaterZenithColor = FLinearColor(0.36f, 0.38f, 0.40f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") float IndoorWaterSkyStrength = 1.0f;
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") float IndoorWaterGlitterStrength = 1.2f;

	// ---- beach ---------------------------------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") float BeachSunIntensityScale = 1.15f;
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachSunColor = FLinearColor(1.f, 0.91f, 0.76f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") float BeachSkyIntensityScale = 1.1f;
	/** Clearer air than the grass venue, so the sea horizon reads. */
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") float BeachFogDensityScale = 0.6f;
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachFogColor = FLinearColor(0.50f, 0.70f, 1.f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachSandColor = FLinearColor(0.78f, 0.66f, 0.46f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachSeaColor = FLinearColor(0.015f, 0.16f, 0.27f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachWhiteColor = FLinearColor(0.93f, 0.93f, 0.90f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachTrunkColor = FLinearColor(0.33f, 0.24f, 0.15f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachFrondColor = FLinearColor(0.10f, 0.40f, 0.09f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachCanopyColor = FLinearColor(0.86f, 0.16f, 0.10f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachWaterHorizonColor = FLinearColor(0.62f, 0.82f, 0.92f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") FLinearColor BeachWaterZenithColor = FLinearColor(0.10f, 0.34f, 0.72f);
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") float BeachWaterSkyStrength = 1.8f;
	UPROPERTY(EditAnywhere, Category = "Venue|Beach") float BeachWaterGlitterStrength = 3.5f;

protected:
	/** Finds the level's sun, sky light, fog, clouds, grass and water once and remembers their values. */
	void CaptureWorld();
	/** Sun, sky light, fog, clouds, grass and the water material for NewVenue (OUTDOOR = the snapshot). */
	void ApplyWorldLook(EUwhVenue NewVenue);

	/** Builds a venue's dressing the first time it is needed. */
	void EnsureBuilt(EUwhVenue ForVenue);
	void BuildIndoor();
	void BuildBeach();
	/** Shows / hides a venue's parts, turning their collision on and off with them. */
	void ShowParts(const TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Parts, bool bShow);

	/** One unregistered ISM for a (mesh, material) pair; FinishParts registers them once filled. */
	UInstancedStaticMeshComponent* MakePart(TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Into, const TCHAR* PartName,
		UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision);
	void FinishParts(const TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Parts);
	/** M_Plastic-style MID with Color / Roughness set. Falls back to Base itself. */
	UMaterialInterface* MakeTint(UMaterialInterface* Base, const FLinearColor& TintColor, float RoughnessValue);
	UMaterialInterface* LoadMaterial(const TSoftObjectPtr<UMaterialInterface>& Soft) const;

	/** Adds a unit-shape instance unless its bounds reach into GetReservedDeckBox(). */
	void AddChecked(UInstancedStaticMeshComponent* Part, const FTransform& Transform);
	/** Axis-aligned box between two corners. */
	void AddSpan(UInstancedStaticMeshComponent* Part, const FVector& MinCorner, const FVector& MaxCorner);
	/** The same box cut into tiles of at most TileSize in X and Y. Mobile shades fog per vertex, and
	    a 200 m triangle fogs as if all of it were as far away as its corners. */
	void AddTiledSpan(UInstancedStaticMeshComponent* Part, const FVector& MinCorner, const FVector& MaxCorner, double TileSize);
	/** A curved palm: a leaning trunk of cube segments plus a crown of drooping fronds. */
	void AddPalm(UInstancedStaticMeshComponent* Trunk, UInstancedStaticMeshComponent* Fronds,
		const FVector& Base, double Height, double LeanYawDeg, double LeanDeg, int32 Seed);

	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;
	UPROPERTY() TObjectPtr<UMaterialInterface> FallbackMaterial;

	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> IndoorParts;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> BeachParts;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> BuiltMaterials;
	/** The water plane's venue MID (created on the first non-outdoor switch). */
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> WaterMID;

	FSnorkelerVenueWorldSnapshot Snapshot;
	EUwhVenue CurrentVenue = EUwhVenue::Outdoor;
	bool bIndoorBuilt = false;
	bool bBeachBuilt = false;
	bool bSavedVenueApplied = false;
};
