// Underwater Hockey - selectable venues: what surrounds the one pool (docs/venues.md).
//
// There is exactly one level, /Game/Pool/Maps/PoolLevel, built once by Scripts/build_level.py in
// the Windows editor. A venue is therefore not a map: it is runtime dressing layered onto that
// level. The pool, the water, the court, the kerbs and the goals are identical in every venue; only
// the surroundings, the sky and the lighting change.
//
//   INDOOR POOL   a covered hall: deck-coloured floor out to four walls, a tiled band, a high
//                 glazing strip, a roof with frosted roof-lights, steel trusses, light fittings and
//                 a stand along the north side. Sun and sky light turned down, clouds hidden.
//   OUTDOOR POOL  the level's own look (grass, open sky), plus a fenced lawn: a changing block, trees,
//                 umbrellas and loungers, deck showers.
//
// Every venue also gets the pool-deck kit (BuildDeck): lifeguard chair, team benches, pace clocks,
// lane-rope reels, a kickboard rack, lifebuoys, bins and painted NO DIVING / depth markings.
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
class USkyAtmosphereComponent;
class UPointLightComponent;
class APostProcessVolume;

/** The surroundings of the pool. Order is the order of the tiles on the settings page. */
UENUM(BlueprintType)
enum class EUwhVenue : uint8
{
	Indoor  UMETA(DisplayName = "Indoor pool"),
	Outdoor UMETA(DisplayName = "Outdoor pool"),
	Beach      UMETA(DisplayName = "Beach pool"),
	Night      UMETA(DisplayName = "Club pool at night"),
	Natatorium UMETA(DisplayName = "University natatorium"),
	Count      UMETA(Hidden),
};

/** What the level looked like before any venue touched it. Plain struct, never reflected: it only
    holds weak pointers to level components and the values to put back. */
struct FSnorkelerVenueWorldSnapshot
{
	bool bTaken = false;

	TWeakObjectPtr<UDirectionalLightComponent> Sun;
	float SunIntensity = 0.f;
	FColor SunColor = FColor::White;
	bool bSunAtmosphere = true;
	bool bSunCastShadows = true;
	TWeakObjectPtr<UMaterialInterface> SunLightFunction;

	TWeakObjectPtr<USkyAtmosphereComponent> SkyAtmosphere;
	FLinearColor SkyLuminanceFactor = FLinearColor::White;
	float RayleighScatteringScale = 0.0331f;
	float MieScatteringScale = 0.003996f;

	TWeakObjectPtr<APostProcessVolume> GlobalPP;
	bool bHadAutoExpMin = false;
	float AutoExpMin = 0.8f;
	bool bHadAutoExpMax = false;
	float AutoExpMax = 6.0f;

	TWeakObjectPtr<USkyLightComponent> SkyLight;
	float SkyIntensity = 0.f;
	FColor SkyColor = FColor::White;
	bool bSkyLowerHemisphereIsBlack = true;
	FLinearColor SkyLowerHemisphereColor = FLinearColor::Black;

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
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** True while a short non-time-sliced SkyLight capture flush is running after a venue switch. */
	bool IsSkyCaptureFlushing() const { return SkyCaptureFlushFrames > 0; }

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
	/** Rebuild the pool-edge deck kit (benches, chair, clocks, reels, lifebuoys, markings) for a new pool box. */
	void RebuildDeckForPool(const FBox& PoolBox);
	/** Clear interior roof height in cm for enclosed venues (Indoor 1050, Natatorium 1420), or <= 0 if open sky. */
	float GetCoachCameraRoofLimitZ() const;
#if !UE_BUILD_SHIPPING
	const FSnorkelerVenueWorldSnapshot& GetWorldSnapshotForTest() const { return Snapshot; }
	int32 GetVisiblePartCountForTest(EUwhVenue ForVenue) const;
	int32 GetBuiltMaterialCountForTest() const { return BuiltMaterials.Num(); }
	int32 GetNightPoolPartCountForTest() const { return NightPoolParts.Num(); }
	int32 GetNightLightCountForTest() const { return NightLights.Num(); }
	const TArray<FVector>& GetNightMastPositionsForTest() const { return NightMastPositions; }
	TArray<FVector> GetNightDeckLightPositionsForTest() const;
#endif
	/** Re-apply venue underwater post-process MID to every active camera in the world. */
	void ApplyUnderwaterPostProcessForVenue(EUwhVenue NewVenue);
	static void ApplyUnderwaterPostProcessToWorld(UWorld* World);

	// ---- materials (soft, with the engine's BasicShapeMaterial as the last resort) ------------
	/** Base of every tinted part: needs Color / Roughness parameters. */
	UPROPERTY(EditAnywhere, Category = "Venue|Materials") TSoftObjectPtr<UMaterialInterface> PlasticMaterial;
	/** The hall floor continues the deck. */
	UPROPERTY(EditAnywhere, Category = "Venue|Materials") TSoftObjectPtr<UMaterialInterface> DeckMaterial;
	/** Trusses and mullions. */
	UPROPERTY(EditAnywhere, Category = "Venue|Materials") TSoftObjectPtr<UMaterialInterface> MetalMaterial;
	/** Additive unlit soft radial/rectangular glow (M_SoftGlow) for night lamps, deck pools, windows, and daylight glass. */
	UPROPERTY(EditAnywhere, Category = "Venue|Materials") TSoftObjectPtr<UMaterialInterface> SoftGlowMaterial;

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

	// ---- pool deck: the kit every pool has, shown in every venue (BuildDeck) ---------------------
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckWhiteColor = FLinearColor(0.90f, 0.90f, 0.88f);
	/** Lifebuoys, the lifeguard chair's rescue tube and the pace clocks' sweep hands. */
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckRescueColor = FLinearColor(0.92f, 0.22f, 0.04f);
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckWoodColor = FLinearColor(0.40f, 0.25f, 0.13f);
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckKickboardBlue = FLinearColor(0.04f, 0.20f, 0.62f);
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckKickboardYellow = FLinearColor(0.95f, 0.72f, 0.05f);
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckBinColor = FLinearColor(0.05f, 0.20f, 0.11f);
	/** Clock rims and hands, reel wheels, bin lids, shower drains. */
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckDarkColor = FLinearColor(0.03f, 0.03f, 0.035f);
	/** Lane-rope floats wound on the storage reels (the same FR colours the pool's ropes use). */
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckRopeRed = FLinearColor(0.75f, 0.06f, 0.05f);
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckRopeBlue = FLinearColor(0.03f, 0.12f, 0.55f);
	/** The painted NO DIVING / depth markings along both long sides. */
	UPROPERTY(EditAnywhere, Category = "Venue|Deck") FLinearColor DeckMarkingColor = FLinearColor(0.40f, 0.015f, 0.012f);

	// ---- outdoor extras (BuildOutdoor) ---------------------------------------------------------
	UPROPERTY(EditAnywhere, Category = "Venue|Outdoor") FLinearColor OutdoorFenceColor = FLinearColor(0.08f, 0.18f, 0.11f);
	UPROPERTY(EditAnywhere, Category = "Venue|Outdoor") FLinearColor OutdoorBuildingColor = FLinearColor(0.84f, 0.80f, 0.71f);
	UPROPERTY(EditAnywhere, Category = "Venue|Outdoor") FLinearColor OutdoorRoofColor = FLinearColor(0.28f, 0.29f, 0.31f);
	UPROPERTY(EditAnywhere, Category = "Venue|Outdoor") FLinearColor OutdoorDoorColor = FLinearColor(0.07f, 0.26f, 0.52f);
	UPROPERTY(EditAnywhere, Category = "Venue|Outdoor") FLinearColor OutdoorTrunkColor = FLinearColor(0.26f, 0.19f, 0.12f);
	UPROPERTY(EditAnywhere, Category = "Venue|Outdoor") FLinearColor OutdoorLeafColor = FLinearColor(0.10f, 0.30f, 0.08f);
	UPROPERTY(EditAnywhere, Category = "Venue|Outdoor") FLinearColor OutdoorUmbrellaColor = FLinearColor(0.06f, 0.33f, 0.68f);
	/** Club banners on the hall's long walls (indoor). */
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorBannerColorA = FLinearColor(0.70f, 0.08f, 0.08f);
	UPROPERTY(EditAnywhere, Category = "Venue|Indoor") FLinearColor IndoorBannerColorB = FLinearColor(0.04f, 0.18f, 0.50f);

protected:
	/** Finds the level's sun, sky light, fog, clouds, grass and water once and remembers their values. */
	void CaptureWorld();
	/** Sun, sky light, fog, clouds, grass and the water material for NewVenue (OUTDOOR = the snapshot). */
	void ApplyWorldLook(EUwhVenue NewVenue);

	/** Builds a venue's dressing the first time it is needed. */
	void EnsureBuilt(EUwhVenue ForVenue);
	void BuildIndoor();
	void BuildBeach();
	void BuildNight();
	void RebuildNightPoolLights(const FBox& PoolBox);
	void ApplyNightWorldLook();
	void BeginSkyCaptureFlush(float SettledSkyIntensity, bool bDeferIntensity);
	void RestoreSkyCaptureTimeSlice();
	void BuildNatatorium();
	void ApplyNatatoriumWorldLook();
	/** Deck kit common to every pool (all venues): lifeguard chair, team benches, pace clocks, lane-rope
	    reels, kickboard rack, lifebuoys, bins and the painted deck markings. */
	void BuildDeck();
	/** OUTDOOR extras on the grass: perimeter fence with a gate, changing block, trees, lawn umbrellas
	    and loungers, deck showers. */
	void BuildOutdoor();

	/** One ISM per (group, mesh, colour, roughness), made on first use: a tinted M_Plastic, or M_Metal
	    when bMetal. Parts land in Into and are registered by FinishParts. */
	UInstancedStaticMeshComponent* KitPart(TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Into, UStaticMesh* Mesh,
		const FLinearColor& Color, float RoughnessValue, bool bMetal = false);
	/** A unit-cylinder instance from A to B (engine cylinder: 100 cm tall along Z, 100 cm across). */
	void AddRod(UInstancedStaticMeshComponent* Part, const FVector& A, const FVector& B, double Radius);
	/** Box centred at Centre, Size in cm, optional rotation. */
	void AddBox(UInstancedStaticMeshComponent* Part, const FVector& Centre, const FVector& Size, const FQuat& Rotation = FQuat::Identity);
	/** A deck shower column (post, arm, head, button, drain plate) standing at Base, arm toward Facing. */
	void AddShower(TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Into, const FVector& Base, const FVector& Facing);
	/** A flat, upward-facing painted marking read by someone standing on the deck facing the pool. */
	void AddDeckText(const FString& Text, const FVector& Location, const FVector& ReadDirection, float WorldSize);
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
	UPROPERTY() TObjectPtr<UStaticMesh> PlaneMesh;
	UPROPERTY() TObjectPtr<UMaterialInterface> FallbackMaterial;

	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> IndoorParts;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> BeachParts;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> NightParts;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> NightPoolParts;
	UPROPERTY(Transient) TArray<TObjectPtr<UPointLightComponent>> NightLights;
	TArray<FVector> NightMastPositions;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> NightLensMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> NightUwCoreMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> NightUwHaloMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> NightDeckGlowMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> NightFloodHaloMID;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> NightFloodHeadMID;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> NatatoriumParts;
	UPROPERTY(Transient) TArray<TObjectPtr<class UTextRenderComponent>> NatatoriumTexts;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> UnderwaterPPMID;
	TWeakObjectPtr<UMaterialInterface> OriginalUnderwaterPP;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> DeckParts;
	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> OutdoorParts;
	UPROPERTY(Transient) TArray<TObjectPtr<class UTextRenderComponent>> DeckTexts;
	/** Text shown with the OUTDOOR venue only (the changing block's sign). */
	UPROPERTY(Transient) TArray<TObjectPtr<class UTextRenderComponent>> OutdoorTexts;
	FBox ActivePoolBox = FBox(FVector(0.0, 0.0, -300.0), FVector(5000.0, 2500.0, -10.0));
	UPROPERTY(Transient) TMap<FString, TObjectPtr<UInstancedStaticMeshComponent>> KitCache;
	/** Low-poly sphere (SM_SphereLow from build_level.py) for tree canopies; the engine sphere if missing. */
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> BuiltMaterials;
	/** The water plane's venue MID (created on the first non-outdoor switch). */
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> WaterMID;

	FSnorkelerVenueWorldSnapshot Snapshot;
	EUwhVenue CurrentVenue = EUwhVenue::Outdoor;
	EUwhVenue PreviousVenue = EUwhVenue::Outdoor;
	int32 SkyCaptureFlushFrames = 0;
	int32 SavedSkyTimeSlice = 1;
	bool bHasSavedSkyTimeSlice = false;
	bool bPendingSettledSkyIntensity = false;
	float PendingSettledSkyIntensity = 0.f;
	bool bIndoorBuilt = false;
	bool bBeachBuilt = false;
	bool bNightBuilt = false;
	bool bNatatoriumBuilt = false;
	bool bDeckBuilt = false;
	bool bOutdoorBuilt = false;
	bool bSavedVenueApplied = false;
};
