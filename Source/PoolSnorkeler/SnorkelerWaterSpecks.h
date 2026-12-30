// Underwater Hockey - fine suspended specks in the water round the camera.
//
// Looks only: one instanced mesh with no collision and no shadow, nothing any gameplay code reads.
// Where each speck is comes from SnorkelerWaterSpecksMath.h. Design, numbers and what was measured:
// docs/water_specks.md. Console: snorkeler.WaterSpecks 0 turns them off, snorkeler.WaterSpecksLog 1
// logs what an update costs.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"
#include "SnorkelerWaterSpecks.generated.h"

class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;

UCLASS()
class POOLSNORKELER_API ASnorkelerWaterSpecks : public AActor
{
	GENERATED_BODY()

public:
	ASnorkelerWaterSpecks();

	virtual void Tick(float DeltaSeconds) override;

	/** Off here, or snorkeler.WaterSpecks 0, draws nothing and costs one branch a frame. */
	UPROPERTY(EditAnywhere, Category = "Specks") bool bSpecks = true;
	/** Specks in the box round the camera. A competition pool is clear: keep this low. */
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0", ClampMax = "2000")) int32 SpeckCount = 180;
	/** Phones and the ES3.1 renderer draw this share of SpeckCount. */
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.0", ClampMax = "1.0")) float MobileCountScale = 0.6f;
	/** Side of the box of specks that follows the camera, cm. */
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "100.0")) float FieldSize = 500.f;
	/** Longest side of the smallest and the largest speck, cm. */
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.01")) float SizeMin = 0.18f;
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.01")) float SizeMax = 0.45f;
	/** Nothing is drawn nearer the lens than the first; full size from the second, cm. */
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.0")) float NearFadeStart = 25.f;
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.0")) float NearFadeEnd = 70.f;
	/** Slow common drift of the water, cm/s, and how far a speck wanders round its place, cm. */
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.0")) float DriftSpeed = 1.f;
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.0")) float WanderAmplitude = 3.f;
	UPROPERTY(EditAnywhere, Category = "Specks") FLinearColor SpeckColor = FLinearColor(0.95f, 0.97f, 0.96f);
	UPROPERTY(EditAnywhere, Category = "Specks", meta = (ClampMin = "0.0", ClampMax = "1.0")) float SpeckRoughness = 0.6f;

	/** Soft paths: a missing material falls back to the engine's basic shape material, a missing mesh
	    means no specks. */
	UPROPERTY(EditAnywhere, Category = "Specks|Assets") FSoftObjectPath SpeckMeshPath;
	UPROPERTY(EditAnywhere, Category = "Specks|Assets") FSoftObjectPath SpeckMaterialPath;

protected:
	virtual void BeginPlay() override;

	UPROPERTY(VisibleAnywhere, Category = "Specks") TObjectPtr<UInstancedStaticMeshComponent> SpeckISM;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> SpeckMID;

private:
	bool bReady = false;
	bool bShown = false;
	int32 ActiveCount = 0;
	FBox WaterBounds = FBox(ForceInit);
	float WaterZ = -10.f;
	TArray<FTransform> Transforms;
	double StatSeconds = 0.0;
	int32 StatUpdates = 0;
	double StatNextLog = 0.0;
};

/** Puts one ASnorkelerWaterSpecks in every match world that can render. */
UCLASS()
class POOLSNORKELER_API USnorkelerWaterSpecksSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
};
