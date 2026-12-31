#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerWaterVfx.generated.h"

class ASnorkelerCharacter;
class UInstancedStaticMeshComponent;

UCLASS()
class POOLSNORKELER_API ASnorkelerWaterVfx : public AActor
{
	GENERATED_BODY()

public:
	ASnorkelerWaterVfx();
	void SetWaterBounds(const FBox& InBounds) { WaterBounds = InBounds; WaterZ = static_cast<float>(InBounds.Max.Z); }

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(EditAnywhere, Category = "VFX|Water") int32 MaxBubbles = 560;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") int32 MaxSplashRings = 48;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") int32 MaxSpoutDrops = 96;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float ExhaleIntervalMin = 0.9f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float ExhaleIntervalMax = 1.9f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float FinBubbleRateAtSprint = 38.0f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float SurfaceWakeInterval = 0.36f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float BubbleScaleMultiplier = 1.55f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float DesktopCullDistance = 3200.0f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float MobileCullDistance = 1600.0f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float AlwaysSpawnNearDistance = 400.0f;
	UPROPERTY(EditAnywhere, Category = "VFX|Water") float ViewCullCosAngle = 0.20f;

protected:
	UPROPERTY(VisibleAnywhere, Category = "VFX|Water") TObjectPtr<UInstancedStaticMeshComponent> BubbleISM;
	UPROPERTY(VisibleAnywhere, Category = "VFX|Water") TObjectPtr<UInstancedStaticMeshComponent> SplashISM;
	UPROPERTY(VisibleAnywhere, Category = "VFX|Water") TObjectPtr<UInstancedStaticMeshComponent> SpoutISM;

private:
	struct FBubble
	{
		FVector Pos = FVector::ZeroVector;
		FVector Vel = FVector::ZeroVector;
		float Radius = 1.2f;
		float Age = 0.0f;
		float MaxLife = 4.5f;
		float WobblePhase = 0.0f;
		float WobbleFreq = 4.5f;
		float WobbleAmp = 8.0f;
	};

	struct FSpoutDrop
	{
		FVector Pos = FVector::ZeroVector;
		FVector Vel = FVector::ZeroVector;
		float Radius = 0.45f;
		float Age = 0.0f;
		float MaxLife = 0.50f;
	};

	struct FSplashRing
	{
		FVector Pos = FVector::ZeroVector;
		float Age = 0.0f;
		float Duration = 1.3f;
		float StartDiameter = 32.0f;
		float EndDiameter = 145.0f;
		float Yaw = 0.0f;
	};

	struct FSwimmerTrack
	{
		ESwimState PrevState = ESwimState::None;
		FVector PrevPos = FVector::ZeroVector;
		bool bInitialized = false;
		float ExhaleTimer = 0.6f;
		float FinAccum = 0.0f;
		float WakeTimer = 0.2f;
		float SubmergedTime = 0.0f;
		float AscentExhaleTimer = 0.0f;
		float SpoutDelayTimer = -1.0f;
		float SpoutActiveTimer = 0.0f;
		float SpoutEmitAccum = 0.0f;
		float SpoutStrength = 0.0f;
	};

	int32 ResolveEffectiveQuality() const;
	bool IsPointInView(const FVector& Point, const FVector& CamLoc, const FVector& CamFwd, bool bHasCam, float CullDistSq) const;
	void TrimPoolsToLimit(int32 BubbleLimit, int32 RingLimit);
	void ResolveAssets();
	void SpawnBubble(const FVector& Pos, const FVector& Vel, float Radius, float MaxLife, int32 BubbleLimit, bool bPriority);
	void SpawnDiveBurst(const ASnorkelerCharacter* Swimmer, float BurstScale, int32 BubbleLimit, int32 RingLimit);
	void SpawnSurfaceBurst(const ASnorkelerCharacter* Swimmer, float BurstScale, int32 BubbleLimit, int32 RingLimit);
	void SpawnExhalePlume(const ASnorkelerCharacter* Swimmer, float CountScale, int32 MinPlumeCount, int32 BubbleLimit);
	void SpawnFinBubble(const USceneComponent* FootComp, const FVector& SwimmerVel, int32 BubbleLimit);
	void SpawnSplashRing(float X, float Y, float StartDiam, float EndDiam, float Duration, int32 RingLimit, bool bPriority);
	void SpawnAscentExhale(const ASnorkelerCharacter* Swimmer, int32 BubbleLimit);
	void SpawnSnorkelSpoutDrop(const ASnorkelerCharacter* Swimmer, float Strength);

	float WaterZ = -10.0f;
	FBox WaterBounds = FBox(FVector(0.0f, 0.0f, -300.0f), FVector(5000.0f, 2500.0f, -10.0f));
	TArray<FBubble> Bubbles;
	TArray<FSplashRing> Rings;
	TArray<FSpoutDrop> SpoutDrops;
	TMap<TWeakObjectPtr<ASnorkelerCharacter>, FSwimmerTrack> Tracks;
	float TrackPruneTimer = 0.0f;
	float SmoothedFinScale = 1.0f;
	float SmoothedExhaleScale = 1.0f;
	FRandomStream Rng;
};
