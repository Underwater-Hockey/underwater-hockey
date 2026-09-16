// PoolSnorkeler - underwater-hockey puck.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "UwhTypes.h"
#include "PuckActor.generated.h"

class UStaticMeshComponent;
class UMaterialInterface;
class ASnorkelerCharacter;

/**
 * What the puck is doing this frame. Only a Resting puck can be picked up; Sliding and Flying
 * pucks are "loose" and belong to nobody until they come to rest.
 */
UENUM(BlueprintType)
enum class EPuckMotion : uint8
{
	/** Sitting on the tile, doing nothing. */
	Resting UMETA(DisplayName = "Resting"),
	/** Following a carrier's stick point. */
	Carried UMETA(DisplayName = "Carried"),
	/** Skidding flat along the floor after a bump, or after a flick has landed. */
	Sliding UMETA(DisplayName = "Sliding"),
	/** On a flick's ballistic arc, stood up on its edge across the travel direction. */
	Flying UMETA(DisplayName = "Flying")
};

/** The puck left a stick: a bump (bFlick false), a flick (true), or a carrier simply losing it by
    leaving the bottom (false). `By` is whoever was holding it, captured before the carry is dropped. */
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnPuckReleased, ASnorkelerCharacter* /*By*/, EUwhPuckRelease /*Kind*/);
/** A swimmer picked the puck up off the tile (it had no carrier before). */
DECLARE_MULTICAST_DELEGATE_OneParam(FOnPuckPickedUp, ASnorkelerCharacter* /*By*/);
/** Possession changed hands through TransferTo (a steal). `From` may be null. */
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnPuckTransferred, ASnorkelerCharacter* /*From*/, ASnorkelerCharacter* /*To*/);

/**
 * A lead-cored underwater-hockey puck (~80 mm across, ~30 mm thick).
 *
 * It is kinematic: no physics simulation, QueryOnly collision. It rests on the pool
 * floor and stays exactly where it was left. While a swimmer carries it, the puck
 * interpolates toward that swimmer's stick point, snapped to the floor. A bump or a
 * flick detaches it and Tick drives the resulting slide / arc, still with plain
 * (non-teleport) kinematic moves so the goal triggers keep seeing it.
 */
UCLASS()
class POOLSNORKELER_API APuckActor : public AActor
{
	GENERATED_BODY()

public:
	APuckActor();

	virtual void Tick(float DeltaSeconds) override;

	// ---- events ------------------------------------------------------------
	// Plain (non-dynamic) multicast delegates: the listeners are C++ only (the coach-mode playbook
	// runtime, UUwhPlaybookSubsystem, turns them into the play's pass_sent / pass_received / steal /
	// turnover events), and a dynamic delegate would need the puck to know about them by name.
	// A re-spot (ResetTo) deliberately raises nothing: it is the referee's doing, not a play.
	FOnPuckReleased OnPuckReleased;
	FOnPuckPickedUp OnPuckPickedUp;
	FOnPuckTransferred OnPuckTransferred;

	/** How quickly the puck chases the carrier's stick point (VInterpTo speed). */
	UPROPERTY(EditAnywhere, Category = "Puck") float FollowInterpSpeed = 8.f;
	/** Pool floor height; the puck rests at FloorZ + half its thickness. */
	UPROPERTY(EditAnywhere, Category = "Puck") float FloorZ = -300.f;
	/** Optional override; falls back to /Game/Pool/Materials/M_Puck then M_Plastic. */
	UPROPERTY(EditAnywhere, Category = "Puck") TSoftObjectPtr<UMaterialInterface> PuckMaterial;

	// ---- bump / flick tuning (cm, cm/s^2, s) --------------------------------
	/** How far a bump (a short click) sends the puck: 24 in. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float BumpDistance = 122.f;   // ~4 ft skid
	/** Floor friction for every slide. The launch speed is picked from it so the slide covers
		exactly the requested distance: v0 = sqrt(2 * a * d). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float SlideDeceleration = 250.f;
	/** Range of a flick's arc, measured from the launch point to touchdown: 4 ft. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickDistance = 122.f;
	/** Apex of the flick arc above the rest height. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickPeakHeight = 25.f;
	/** Effective underwater gravity for a flick (cm/s^2, positive = pulls down). A real puck is
		lead-cored and drops fast; this is tuned for a snappy flight, not for air. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float PuckGravity = 600.f;
	/** How far the puck skids on after a flick touches down. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float LandingSlideDistance = 15.f;
	/** No pick-up for this long after a bump / flick comes to rest, so the striker cannot instantly regrab. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float PickupCooldown = 0.25f;
	/** After a steal, the player the puck was taken FROM may not pick it up again for this long.
		The thief is never blocked (TransferTo clears the pick-up lock for them). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float StealProtectSeconds = 1.0f;
	/** Time taken to roll up onto the edge at the start of a flick. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickRiseTime = 0.15f;
	/** Time taken to settle flat again once a flick has landed. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickSettleTime = 0.2f;
	/** Clearance kept from the basin walls while the puck is loose (cm). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float WallInset = 10.f;

	UFUNCTION(BlueprintCallable, Category = "Puck") void SetCarrier(ASnorkelerCharacter* NewCarrier);
	UFUNCTION(BlueprintCallable, Category = "Puck") void ClearCarrier();
	/** Take the puck off whoever is holding it and give it to NewCarrier (a steal). Both sides of the
		old carry are dropped, both sides of the new one are set, the motion state goes back to
		Carried and the pick-up lock is cleared for the thief but armed against the victim for
		StealProtectSeconds. Returns false if NewCarrier is null or already holds it. */
	UFUNCTION(BlueprintCallable, Category = "Puck") bool TransferTo(ASnorkelerCharacter* NewCarrier);
	/** Drop the carrier and re-spot the puck (Z is snapped to GetRestZ()). Used after a goal. */
	UFUNCTION(BlueprintCallable, Category = "Puck") void ResetTo(const FVector& NewLocation);

	/** Detach and skid flat along Direction, coming to rest Distance cm away (<= 0 uses BumpDistance). */
	UFUNCTION(BlueprintCallable, Category = "Puck") void Bump(const FVector& Direction, float Distance);
	/** Detach and fly edge-on along Direction: range Distance with apex PeakHeight above the rest
		height (<= 0 uses FlickDistance / FlickPeakHeight), then a short landing skid. */
	UFUNCTION(BlueprintCallable, Category = "Puck") void Flick(const FVector& Direction, float Distance, float PeakHeight);

	UFUNCTION(BlueprintPure, Category = "Puck") bool IsCarried() const { return Carrier.IsValid(); }
	bool IsCarriedBy(const ASnorkelerCharacter* Who) const { return Carrier.IsValid() && Carrier.Get() == Who; }
	/** Whoever is pushing the puck right now, or null. */
	UFUNCTION(BlueprintPure, Category = "Puck") ASnorkelerCharacter* GetCarrier() const { return Carrier.Get(); }
	/** True only when the puck is at rest, unheld and past its post-bump pick-up cooldown. */
	UFUNCTION(BlueprintPure, Category = "Puck") bool IsCarriable() const;
	/** IsCarriable(), plus the post-steal block on the player it was just taken from. */
	UFUNCTION(BlueprintPure, Category = "Puck") bool IsCarriableBy(const ASnorkelerCharacter* Who) const;
	/** True while the puck is travelling on its own (sliding or flying). */
	UFUNCTION(BlueprintPure, Category = "Puck") bool IsLoose() const { return Motion == EPuckMotion::Sliding || Motion == EPuckMotion::Flying; }
	UFUNCTION(BlueprintPure, Category = "Puck") EPuckMotion GetMotionState() const { return Motion; }

	UFUNCTION(BlueprintPure, Category = "Puck") float GetRestZ() const;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Puck") TObjectPtr<UStaticMeshComponent> PuckMesh;

protected:
	virtual void BeginPlay() override;

	/** The swimmer currently pushing the puck, if any. */
	UPROPERTY(BlueprintReadOnly, Category = "Puck") TWeakObjectPtr<ASnorkelerCharacter> Carrier;
	/** Current motion state; see EPuckMotion. */
	UPROPERTY(BlueprintReadOnly, Category = "Puck") EPuckMotion Motion = EPuckMotion::Resting;

	void ApplyPuckMaterial();

	/** Shared launch bookkeeping: cache the basin, drop both sides of the carry, snap to the floor,
		and return the sanitised horizontal direction. */
	FVector BeginLaunch(const FVector& Direction);
	void TickSlide(float DeltaSeconds);
	void TickFlight(float DeltaSeconds);
	/** Come to rest here and arm the pick-up cooldown. */
	void EnterResting();
	/** Blend the puck between lying flat and standing on its edge across MotionDir. */
	void UpdateEdgeOrientation(float DeltaSeconds, float TargetBlend, float BlendTime);
	/** Clamp XY into the basin; returns true if a wall clipped the move. */
	bool ClampToWater(FVector& InOutLocation) const;
	/** Cache the water box off the carrier, or (only if nothing is cached yet) off any swimmer. */
	void RefreshWaterBounds();
	/** Plain kinematic move - no sweep, no teleport flag - so overlaps still update for the goals. */
	void MoveKinematic(const FVector& NewLocation);

	// ---- motion state -------------------------------------------------------
	/** Horizontal unit vector the current bump / flick travels along. */
	FVector MotionDir = FVector::ForwardVector;
	/** Remaining skid speed (cm/s) while Sliding. */
	float SlideSpeed = 0.f;
	/** Launch point and ballistic parameters of the flick in progress. */
	FVector FlightOrigin = FVector::ZeroVector;
	float FlightTime = 0.f;
	float FlightDuration = 0.f;
	float FlightSpeedXY = 0.f;
	float FlightSpeedZ = 0.f;
	/** 0 = lying flat, 1 = stood on edge across MotionDir (flat faces pointing fore/aft). */
	float EdgeBlend = 0.f;
	/** Counts down after a bump / flick; blocks pick-up while > 0. */
	float PickupLock = 0.f;
	/** The player the puck was last stolen from; blocked from re-grabbing until StealProtectUntil.
		Plain members: GetTimeSeconds() is a double in 5.8 and none of this needs reflecting. */
	TWeakObjectPtr<ASnorkelerCharacter> StealVictim;
	double StealProtectUntil = -1000.0;
	/** Basin bounds. A loose puck has no carrier to ask, so they are cached while it is carried. */
	FBox WaterBox = FBox(ForceInit);
	bool bHasWaterBox = false;
};
