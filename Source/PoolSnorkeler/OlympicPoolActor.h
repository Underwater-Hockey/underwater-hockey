// Underwater Hockey - procedurally assembled Olympic (World Aquatics FR) 50 m pool.
// Geometry is built from instanced engine primitives so it lights/collides like normal static meshes.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "OlympicPoolActor.generated.h"

class UInstancedStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class UMaterialInstanceDynamic;

USTRUCT(BlueprintType)
struct FPoolDepthKey
{
	GENERATED_BODY()
	/** Distance from the starting-block end wall, cm. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite) float X = 0.f;
	/** Water depth at that point, cm. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite) float Depth = 300.f;
};

UCLASS(HideCategories = (Rendering, Replication, Collision, HLOD, Physics, Networking, Input, Actor, Cooking, LOD))
class POOLSNORKELER_API AOlympicPoolActor : public AActor
{
	GENERATED_BODY()

public:
	AOlympicPoolActor();

	// ---- dimensions (World Aquatics FR 2) -----------------------------------
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions") float PoolLength = 5000.f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions") float PoolWidth = 2500.f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions", meta = (ClampMin = 1)) int32 LaneCount = 10;
	/** Extra water strip outside the outer lanes on each side, cm (0 for 50 m; 50 for 25 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions", meta = (ClampMin = 0)) float LaneSideMargin = 0.f;
	/** Overflow (deck-level) pools run the water a few cm below the coping. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions") float WaterLevelBelowDeck = 10.f;
	/** Depth profile along X. One entry = uniform depth. Default 3.0 m (FR 2.3 for Olympic Games / Worlds). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions") TArray<FPoolDepthKey> DepthProfile;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions") float WallThickness = 30.f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions") float DeckWidth = 600.f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Pool|Dimensions") float DeckThickness = 20.f;

	// ---- features -------------------------------------------------------------
	// Off since device playtesting: no lane-rope floats, cable or wall hooks in the pool (a UWH pitch has
	// the ropes pulled anyway). The pieces are built at runtime (BeginPlay -> BuildAll), so this default
	// reaches the cooked level; set it true to bring the ropes back (with the court gap below).
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bLaneRopes = false;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bStartingBlocks = true;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bStartingBlocksBothEnds = true;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bBackstrokeFlags = true;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bLaneMarkings = true;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bTouchpads = true;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bLadders = true;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") bool bGutterGrates = true;
	UPROPERTY(EditAnywhere, Category = "Pool|Features") float LaneRopeFloatDiameter = 12.f;

	// ---- lane ropes -----------------------------------------------------------
	/** Lane ropes are omitted between these two X values (cm from the west end wall), floats and
	    cable alike, so the underwater-hockey court below is clear water - real UWH play areas
	    never have ropes strung over them. The ropes still run in the two end sections, so the
	    pool still reads as an Olympic pool. Defaults to the CMAS court footprint, X 1250..3750.
	    Set Min >= Max for uninterrupted full-length ropes. */
	UPROPERTY(EditAnywhere, Category = "Pool|Lanes") float LaneRopeGapMinX = 1250.f;
	UPROPERTY(EditAnywhere, Category = "Pool|Lanes") float LaneRopeGapMaxX = 3750.f;
	/** Length of each ribbed lane-rope float along the cable (cm; wave-quelling discs are 8-12 cm). */
	UPROPERTY(EditAnywhere, Category = "Pool|Lanes") float LaneRopeFloatLength = 10.f;

	// ---- materials (soft refs, produced by Scripts/build_level.py) ----------
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") TSoftObjectPtr<UMaterialInterface> TileMaterial;
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") TSoftObjectPtr<UMaterialInterface> DeckMaterial;
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") TSoftObjectPtr<UMaterialInterface> PlasticMaterial;
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") TSoftObjectPtr<UMaterialInterface> MetalMaterial;
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") TSoftObjectPtr<UMaterialInterface> GrateMaterial;
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") FLinearColor TileTint = FLinearColor(0.62f, 0.86f, 0.95f);
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") FLinearColor LaneLineTint = FLinearColor(0.02f, 0.05f, 0.22f);
	UPROPERTY(EditAnywhere, Category = "Pool|Materials") FLinearColor CopingTint = FLinearColor(0.92f, 0.92f, 0.90f);

	UFUNCTION(BlueprintCallable, CallInEditor, Category = "Pool") void Rebuild();
	/** Reconfigure and rebuild the basin at runtime for a new pool box (world cm) and lane layout. */
	void ApplyPoolLayout(const FBox& WorldPoolBox, int32 InLaneCount, float InLaneSideMargin, const FVector2D& InOuterDeckMin, const FVector2D& InOuterDeckMax, bool bMatchOuterDeck);

	/** World-space water box. Max.Z is the surface. */
	UFUNCTION(BlueprintPure, Category = "Pool") FBox GetWaterBounds() const;
	UFUNCTION(BlueprintPure, Category = "Pool") float GetWaterSurfaceZ() const { return -WaterLevelBelowDeck; }
	UFUNCTION(BlueprintPure, Category = "Pool") float GetDepthAtX(float X) const;
	UFUNCTION(BlueprintPure, Category = "Pool") float GetMaxDepth() const;
	UFUNCTION(BlueprintPure, Category = "Pool") float GetLaneWidth() const { return FMath::Max(1.f, (PoolWidth - 2.f * LaneSideMargin) / FMath::Max(LaneCount, 1)); }
	UFUNCTION(BlueprintPure, Category = "Pool") float GetLaneCentreY(int32 Lane) const { return LaneSideMargin + (Lane + 0.5f) * GetLaneWidth(); }

protected:
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;

	UPROPERTY() TObjectPtr<UStaticMesh> CubeMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> CylinderMesh;
	UPROPERTY() TObjectPtr<UStaticMesh> SphereMesh;
	UPROPERTY() TObjectPtr<UMaterialInterface> FallbackMaterial;

	UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> BuiltComponents;
	UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> BuiltMaterials;
	bool bUseOuterDeckBounds = false;
	FVector2D OuterDeckMinWorld = FVector2D(-630.f, -630.f);
	FVector2D OuterDeckMaxWorld = FVector2D(5630.f, 3130.f);

	UInstancedStaticMeshComponent* MakeISM(const TCHAR* Name, UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision);
	UMaterialInterface* Tinted(UMaterialInterface* Base, const FLinearColor& Tint, const TCHAR* ParamName = TEXT("Tint"));
	UMaterialInterface* Colored(UMaterialInterface* Base, const FLinearColor& Color) { return Tinted(Base, Color, TEXT("Color")); }
	UMaterialInterface* LoadOrFallback(const TSoftObjectPtr<UMaterialInterface>& Soft) const;

	// Instance helpers; all coordinates are actor-local (X along lanes, Y across, Z up, deck top = 0).
	static void AddBox(UInstancedStaticMeshComponent* ISM, const FVector& Centre, const FVector& Size, const FRotator& Rot = FRotator::ZeroRotator);
	static void AddCylinder(UInstancedStaticMeshComponent* ISM, const FVector& Start, const FVector& End, float Diameter);
	static void AddSphere(UInstancedStaticMeshComponent* ISM, const FVector& Centre, float Diameter);

	void BuildShell(UMaterialInterface* Tile, UMaterialInterface* Coping, UMaterialInterface* Deck, UMaterialInterface* Grate);
	void BuildLaneMarkings(UMaterialInterface* Dark);
	void BuildLaneRopes(UMaterialInterface* Plastic, UMaterialInterface* Metal);
	void BuildStartingBlocks(UMaterialInterface* Plastic, UMaterialInterface* Metal);
	void BuildBackstrokeFlags(UMaterialInterface* Plastic, UMaterialInterface* Metal);
	void BuildTouchpads(UMaterialInterface* Plastic);
	void BuildLadders(UMaterialInterface* Metal);

	void BuildAll();
	void ClearBuilt();
};
