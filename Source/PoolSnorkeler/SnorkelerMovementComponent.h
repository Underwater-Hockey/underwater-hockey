// Underwater Hockey - custom swim movement (surface + underwater) built on CharacterMovementComponent.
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
 *
 * Look-to-swim (bLookDrivesVertical, set per frame by the character in first person): with neither
 * key held, forward input goes where the view points - underwater the 3D heading keeps its vertical
 * part, and at the surface looking LookDiveMinPitch below the horizon while pushing forward dives.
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
	/** Surface crawl, cm/s. Both swim speeds are 30% below the original 180 / 150 after device playtesting;
	    in play the per-swimmer FSnorkelerSkills::SwimSpeed overrides them through ApplySkills. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float MaxSurfaceSwimSpeed = 126.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float MaxUnderwaterSwimSpeed = 105.f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float SprintMultiplier = 1.6f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Speed") float WalkSprintMultiplier = 1.5f;
	/** Multiplier on both swim speeds, set every tick by UBreathComponent: its SubBoostSpeedMultiplier
	    while the sub boost has anything left, 1 otherwise (docs/substitutions.md). */
	UPROPERTY(Transient, BlueprintReadOnly, Category = "Swim|Speed") float SpeedBoostMultiplier = 1.f;

	/** Hold the capsule centre inside an XY rectangle while swimming (a subbed-off player waiting in the
	    substitution box). Depth is untouched. Off by default. */
	void SetConfineXY(bool bOn, const FBox2D& Area = FBox2D(ForceInit));
	bool IsConfinedXY() const { return bConfineXY; }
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
	/** Look-to-swim: at the surface, pushing forward while looking at least this far below the horizon
	    (deg) duck-dives exactly as holding DIVE does. Deeper than the mask view's -18 default pitch,
	    so cruising along the surface with the default look never dives by itself. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|LookToSwim") float LookDiveMinPitch = 30.f;
	/** ...and only with at least this much move input (0..1), so a resting thumb never dives. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|LookToSwim") float LookDiveMinInput = 0.3f;

	/** Bottom snap: an underwater swimmer that comes down (moving down, or holding dive) to within this
	    of the resting height over the floor snaps onto the bottom and stays there, swimming flat, until
	    rise is held or (the human player) the view pitches more than BottomUnsnapPitch up (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Bottom") float BottomSnapDistance = 15.f;
	/** Gap kept between the capsule and the floor while snapped (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Bottom") float BottomSnapGap = 1.f;
	/** Fastest the snap may move the capsule vertically to stay on the floor (cm/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Bottom") float BottomSnapSpeed = 250.f;
	/** Looking up more than this (deg above the horizon) lets go of the bottom. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Swim|Bottom") float BottomUnsnapPitch = 25.f;

	// ---- state --------------------------------------------------------------
	/** Internal "underwater intent": true from the moment the player asks to descend until they
	    reach the surface again. Nothing has to be pressed twice - see SetDescendHeld/SetAscendHeld. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim") bool bDiving = false;
	/** Space (or gamepad A) is down and we are in the water. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim") bool bDescendHeld = false;
	/** Left Ctrl (or gamepad B) is down and we are in the water. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim") bool bAscendHeld = false;
	UPROPERTY(BlueprintReadWrite, Category = "Swim") bool bSprinting = false;
	/** Set every frame by the owning character (human player, first person): the swimmer goes where
	    the view points. Underwater the 3D input heading keeps its vertical part instead of being
	    overridden by the hover target; at the surface a steep enough look plus forward input dives.
	    A held DIVE / RISE still wins. Bots never set it. */
	UPROPERTY(Transient, BlueprintReadWrite, Category = "Swim") bool bLookDrivesVertical = false;
	/** This frame's surface look-dive (PhysSwim), read by OnMovementUpdated's hand-over to Underwater. */
	bool bLookDiving = false;
	/** On the bottom and staying there (see BottomSnapDistance). Swimming is horizontal while set. */
	UPROPERTY(BlueprintReadOnly, Category = "Swim") bool bSnappedToBottom = false;
	UFUNCTION(BlueprintPure, Category = "Swim") bool IsSnappedToBottom() const { return bSnappedToBottom; }
	/** Set every frame by the owning character: the human player's view is pitched more than
	    BottomUnsnapPitch up, which lets go of the bottom. Bots and referees never set it. */
	UPROPERTY(Transient, BlueprintReadWrite, Category = "Swim") bool bLookUpUnsnap = false;
	/** Line trace straight down from Loc for walkable static geometry; true with the capsule-centre Z
	    that would rest BottomSnapGap above it. Follows the real floor (kerbs, goal troughs), not the
	    water box's Min.Z. */
	bool ProbeFloorBelow(const FVector& Loc, float& OutRestCentreZ) const;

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
#if !UE_BUILD_SHIPPING
public:
	bool TryClimbOutWithPush(const FHitResult& WallHit, const FVector& PushDir) { const FVector Saved = Acceleration; Acceleration = PushDir * 200.f; const bool bOk = TryClimbOut(WallHit); Acceleration = Saved; return bOk; }
protected:
#endif

	float BobTime = 0.f;
	/** See SetConfineXY. */
	bool bConfineXY = false;
	FBox2D ConfineArea = FBox2D(ForceInit);
};
