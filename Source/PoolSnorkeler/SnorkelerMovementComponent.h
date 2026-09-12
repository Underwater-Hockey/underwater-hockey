// PoolSnorkeler - custom swim movement (surface + underwater) built on CharacterMovementComponent.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "SnorkelerMovementComponent.generated.h"

UENUM(BlueprintType)
enum class ESwimState : uint8
{
	None		UMETA(DisplayName = "Not swimming"),
	Surface		UMETA(DisplayName = "Surface"),
	Underwater	UMETA(DisplayName = "Underwater"),
};

namespace SnorkelerMove
{
	constexpr uint8 CMOVE_Surface = 1;
	constexpr uint8 CMOVE_Underwater = 2;
}

/**
 * Swimming is implemented as MOVE_Custom so it does not depend on brush PhysicsVolumes.
 * The pool actor hands us a world-space box whose Max.Z is the water surface.
 *
 * Vertical control in the water is *held*, not toggled:
 *   Space     -> bDescendHeld: dive from the surface, then sink at DescendSpeed.
 *   Left Ctrl -> bAscendHeld:  rise at AscendSpeed (and auto-surface on arrival).
 *   neither   -> hover, with the small DivingResidualRise drift up.
 */
UCLASS()
class POOLSNORKELER_API USnorkelerMovementComponent : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	USnorkelerMovementComponent();

	/** World-space water region. Max.Z == water surface. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim")
	FBox WaterBounds;

	UPROPERTY(BlueprintReadOnly, Category = "Swim")
	bool bHasWater = false;

	UFUNCTION(BlueprintCallable, Category = "Swim")
	void SetWaterBounds(const FBox& InBounds);

	// ---- tuning -------------------------------------------------------------
	/** Leisurely surface crawl, cm/s (1.8 m/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float MaxSurfaceSwimSpeed = 180.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float MaxUnderwaterSwimSpeed = 150.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float SprintMultiplier = 1.6f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float WalkSprintMultiplier = 1.5f;
	/** Interp speed toward the desired velocity while input is held (feel of water resistance). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float SwimResponsiveness = 1.8f;
	/** Interp speed toward zero when no input (glide). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float WaterDrag = 1.0f;
	/** Max rate (deg/s) the swimmer's HEADING (velocity direction) can carve toward the input direction.
	    A/D therefore bend the path into an arc instead of snapping sideways. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Turning") float SwimTurnRate = 110.f;
	/** Below this speed (cm/s) the heading may snap straight to the input (starting from rest). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Turning") float SwimTurnSnapSpeed = 25.f;
	/** Body yaw rate (deg/s) while swimming; the body follows the VELOCITY direction, not raw input. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Turning") float SwimYawRate = 120.f;
	/** Body yaw rate (deg/s) while walking on the deck. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Turning") float WalkYawRate = 400.f;

	/** How far the capsule centre floats below the surface while at the surface. Head stays out of the water. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Surface") float SurfaceFloatDepth = 55.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Surface") float SurfaceSpring = 7.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Surface") float SurfaceDamping = 4.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Surface") float BobAmplitude = 3.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Surface") float BobFrequency = 0.5f;
	/** Highest ledge (above the water surface) the swimmer can pull themselves out onto. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Surface") float ClimbOutMaxLedge = 70.f;

	/** Initial downward speed when diving from the surface. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Underwater") float DiveImpulse = 260.f;
	/** Steady sink rate while the descend key (Space) is held underwater, cm/s. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Underwater") float DescendSpeed = 110.f;
	/** Steady rise rate while the ascend key (Left Ctrl) is held underwater, cm/s. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Underwater") float AscendSpeed = 120.f;
	/** How fast the vertical speed converges on the held target (1/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Underwater") float VerticalResponsiveness = 3.f;
	/** Rise speed for a swimmer who never intended to be under (a dive-in from the deck bobs back up). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Underwater") float PassiveBuoyancyRise = 70.f;
	/** Hover drift: with neither key held a diver still floats up very slowly. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Underwater") float DivingResidualRise = 6.f;

	// ---- state --------------------------------------------------------------
	/** Internal "underwater intent": true from the moment the player asks to descend until they
	    reach the surface again. Nothing has to be pressed twice - see SetDescendHeld/SetAscendHeld. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim") bool bDiving = false;
	/** Space (or gamepad A) is down and we are in the water. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim") bool bDescendHeld = false;
	/** Left Ctrl (or gamepad B) is down and we are in the water. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim") bool bAscendHeld = false;
	UPROPERTY(BlueprintReadWrite, Category = "Swim") bool bSprinting = false;

	UFUNCTION(BlueprintPure, Category = "Swim") ESwimState GetSwimState() const;
	UFUNCTION(BlueprintPure, Category = "Swim") bool IsSwimmingCustom() const { return GetSwimState() != ESwimState::None; }
	UFUNCTION(BlueprintPure, Category = "Swim") float GetWaterSurfaceZ() const { return WaterBounds.Max.Z; }
	UFUNCTION(BlueprintPure, Category = "Swim") bool IsPointInWater(const FVector& P) const;

	/** Space held/released while in the water. Pressing at the surface starts the dive. */
	UFUNCTION(BlueprintCallable, Category = "Swim") void SetDescendHeld(bool bHeld);
	/** Left Ctrl held/released while in the water. */
	UFUNCTION(BlueprintCallable, Category = "Swim") void SetAscendHeld(bool bHeld);
	/** Duck-dive off the surface: forward carry plus DiveImpulse downward. */
	UFUNCTION(BlueprintCallable, Category = "Swim") void StartDiveFromSurface();
	/** Teleport into the water at NewLocation and come to rest floating at the surface. */
	UFUNCTION(BlueprintCallable, Category = "Swim") void ResetToSurfaceAt(const FVector& NewLocation);
	/** Teleport into the water at NewLocation and land there in the Underwater state with the
	    diving intent set, at rest, nothing held (the sim harness places scenario bots on the bottom
	    with this; Z ~ floor + the 40 cm swim capsule half height = -260). The auto-surface in
	    OnMovementUpdated only fires near the float band, so a bottom placement stays down until
	    something asks to rise. */
	UFUNCTION(BlueprintCallable, Category = "Swim") void ResetToBottomAt(const FVector& NewLocation);
	/** Legacy one-shot dive/release toggle. Kept so older callers keep compiling; the held
	    Space/Ctrl inputs (SetDescendHeld / SetAscendHeld) are what the player actually uses. */
	UFUNCTION(BlueprintCallable, Category = "Swim") void ToggleDive();

	virtual float GetMaxSpeed() const override;
	virtual bool ShouldRemainVertical() const override { return true; }
	/** While swimming, orient the body to the velocity direction (arcing turns) instead of the raw input. */
	virtual FRotator ComputeOrientToMovementRotation(const FRotator& CurrentRotation, float DeltaTime, FRotator& DeltaRotation) const override;

protected:
	virtual void PhysCustom(float DeltaTime, int32 Iterations) override;
	virtual void OnMovementUpdated(float DeltaSeconds, const FVector& OldLocation, const FVector& OldVelocity) override;
	virtual void OnMovementModeChanged(EMovementMode PreviousMovementMode, uint8 PreviousCustomMode) override;

	void PhysSwim(float DeltaTime, int32 Iterations, bool bSurface);
	bool TryClimbOut(const FHitResult& WallHit);

	float BobTime = 0.f;
};
