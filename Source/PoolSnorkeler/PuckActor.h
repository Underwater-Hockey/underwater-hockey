// Underwater Hockey - underwater-hockey puck.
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

	/** A carried puck is locked to the carrier's stick point every frame; this is only the ease onto
	    the stick at the moment of a pick-up or steal (s). It replaced a VInterpTo chase that felt elastic. */
	UPROPERTY(EditAnywhere, Category = "Puck") float CarrySettleSeconds = 0.1f;
	// ---- events ------------------------------------------------------------
	// Plain (non-dynamic) multicast delegates: the listeners are C++ only (the coach-mode playbook
	// runtime, UUwhPlaybookSubsystem, turns them into the play's pass_sent / pass_received / steal /
	// turnover events), and a dynamic delegate would need the puck to know about them by name.
	// A re-spot (ResetTo) deliberately raises nothing: it is the referee's doing, not a play.
	FOnPuckReleased OnPuckReleased;
	FOnPuckPickedUp OnPuckPickedUp;
	FOnPuckTransferred OnPuckTransferred;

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
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickDistance = 152.5f;   // 122 cm + 25%
	/** Share of the flicker's forward swim speed the puck keeps through the flight: extra range =
		speed along the aim x flight time x this. 1 = the full momentum with no loss to the water;
		0.5 at a 150 cm/s swim and a 1.1 s flight adds ~80 cm, ~130 cm at a sprint. Swimming away
		from the aim never shortens a flick. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickCarrierSpeedFactor = 0.5f;
	/** Apex of the flick arc above the rest height. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickPeakHeight = 76.2f;   // 2.5 ft at full power
	/** A flick's path through the water is not a gravity arc: it climbs fast off the stick, glides over
		the apex, then sinks, while water drag bleeds the horizontal speed off. The whole path is a
		function of normalised flight time, so it lands on the requested range and height at any frame
		rate. Flight time of a full-height flick (s); lower flicks are shorter (sqrt of the height share). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickFlightSeconds = 1.1f;
	/** Share of the flight spent climbing to the apex (the rest is the glide and the sink). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickApexFraction = 0.3f;
	/** How hard water drag slows the puck along its path: 0 = constant speed, larger = quick off the
		stick and slow at touchdown. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickWaterDrag = 2.0f;
	/** Shape of the sink after the apex: 1 = straight down at a steady rate, higher = a longer glide
		near the apex, then a steeper drop. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickSinkExponent = 1.7f;
	/** How far the puck carries on after a flick touches down (12 in): still on its edge, one small
		bounce and a decaying wobble, then it tips over flat. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float LandingSlideDistance = 30.5f;
	/** The landing skid stops within this many seconds even when the touchdown was slow (it then simply
	    skids less far than LandingSlideDistance). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float LandingSlideSeconds = 0.5f;
	/** Height of the single bounce at touchdown (cm). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float LandingBounceHeight = 5.f;
	/** Peak side-to-side wobble while it skids on its edge (deg), decaying to nothing by the end. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float LandingWobbleDegrees = 18.f;
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float LandingWobbleHz = 5.f;
	/** Last share of the landing skid over which the puck tips from its edge down flat. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float LandingTipOverFraction = 0.4f;
	/** No pick-up for this long after a bump / flick comes to rest, so the striker cannot instantly regrab. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float PickupCooldown = 0.25f;
	/** After a steal, the player the puck was taken FROM may not pick it up again for this long.
		The thief is never blocked (TransferTo clears the pick-up lock for them). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float StealProtectSeconds = 1.0f;
	/** Coach mode only (a play is running): a swimmer who has just won the puck cannot have it taken
	    off them for this long. Both strikers reach a kick-off within 0.15 s of each other, so without
	    it winning the puck meant holding it for 0.2 s - no coached first touch (a slide back, a curl,
	    a square pass) was expressible. Match play is untouched. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float CoachCarryGraceSeconds = 0.7f;
	/** Time taken to roll up onto the edge at the start of a flick. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickRiseTime = 0.15f;
	/** Time taken to settle flat again once a flick has landed. */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float FlickSettleTime = 0.2f;
	/** Clearance kept from the basin walls while the puck is loose (cm). */
	UPROPERTY(EditAnywhere, Category = "Puck|Motion") float WallInset = 10.f;

	// ---- swept pass interception (UwhPuckIntercept.h; gated by snorkeler.PuckIntercept) ----
	/** Horizontal blade+puck capture radius (cm). Close to real blade size, not ArmReach / StealRadius. */
	UPROPERTY(EditAnywhere, Category = "Puck|Intercept") float InterceptRadius = 26.f;
	/** Max height above floor rest Z (cm) a bottom swimmer's blade can cover; higher flicks pass over. */
	UPROPERTY(EditAnywhere, Category = "Puck|Intercept") float InterceptMaxHeight = 22.f;
	/** Puck speed (cm/s) at or below which any blade contact is a clean take. */
	UPROPERTY(EditAnywhere, Category = "Puck|Intercept") float InterceptCleanTakeSpeed = 100.f;
	/** Puck speed (cm/s) at or below which a facing blade takes the puck cleanly; faster shots knock down. */
	UPROPERTY(EditAnywhere, Category = "Puck|Intercept") float InterceptFacingTakeSpeed = 170.f;
	/** Minimum dot(BladeForward2D, -PuckDir2D) for a facing clean take. */
	UPROPERTY(EditAnywhere, Category = "Puck|Intercept") float InterceptMinFacingDot = 0.35f;
	/** Grace time (s) after launching during which the passer cannot intercept their own pass. */
	UPROPERTY(EditAnywhere, Category = "Puck|Intercept") float InterceptPasserGraceSeconds = 0.35f;
	/** Short residual slide speed (cm/s) after a fast shot is knocked down loose near the blade. */
	UPROPERTY(EditAnywhere, Category = "Puck|Intercept") float InterceptKnockdownSpeed = 45.f;
	static bool IsPuckInterceptEnabled();

	// ---- wall rebounds & body deflections (UwhPuckRebound.h; gated by separate cvars) ----
	/** Fraction of normal (into-wall) speed kept after wall reflection (0.25..0.40). */
	UPROPERTY(EditAnywhere, Category = "Puck|Rebound") float WallNormalRestitution = 0.32f;
	/** Fraction of tangential (along-wall) speed kept after wall reflection (0.70..0.85). */
	UPROPERTY(EditAnywhere, Category = "Puck|Rebound") float WallTangentRetention = 0.78f;
	/** Below this post-reflection speed (cm/s), the puck stops against the wall. */
	UPROPERTY(EditAnywhere, Category = "Puck|Rebound") float WallMinReboundSpeed = 35.f;
	/** Maximum post-wall horizontal bounce speed (cm/s) when a flying flick hits a wall. */
	UPROPERTY(EditAnywhere, Category = "Puck|Rebound") float FlickWallMaxBounceSpeed = 140.f;
	/** Gameplay body capsule radius (cm) for prone bottom swimmers (torso/thighs + puck). */
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyCapsuleRadius = 22.f;
	/** Gameplay body capsule extent forward/backward from actor center along forward axis (cm). */
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyFrontExtent = 35.f;
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyBackExtent = 55.f;
	/** Max puck height above floor rest Z (cm) blocked by a prone bottom swimmer's body. */
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyMaxHeight = 32.f;
	/** Strong speed loss on body deflection (0.20..0.35). */
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyNormalRestitution = 0.25f;
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyTangentRetention = 0.35f;
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyMinDeflectSpeed = 20.f;
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyPushOutClearance = 2.f;
	UPROPERTY(EditAnywhere, Category = "Puck|BodyDeflect") float BodyDeflectCooldown = 0.12f;
	static bool IsPuckWallReboundEnabled();
	static bool IsPuckBodyDeflectEnabled();

	UFUNCTION(BlueprintCallable, Category = "Puck") void SetCarrier(ASnorkelerCharacter* NewCarrier);
	UFUNCTION(BlueprintCallable, Category = "Puck") void ClearCarrier();
	/** Take the puck off whoever is holding it and give it to NewCarrier (a steal). Both sides of the
		old carry are dropped, both sides of the new one are set, the motion state goes back to
		Carried and the pick-up lock is cleared for the thief but armed against the victim for
		StealProtectSeconds. Returns false if NewCarrier is null or already holds it. */
	UFUNCTION(BlueprintCallable, Category = "Puck") bool TransferTo(ASnorkelerCharacter* NewCarrier);
	/** Whether TransferTo(NewCarrier) would succeed right now (not already theirs, and not the swimmer
	    it was just stolen from inside StealProtectSeconds). Lets the HUD's steal prompt match the press. */
	UFUNCTION(BlueprintPure, Category = "Puck") bool CanTransferTo(const ASnorkelerCharacter* NewCarrier) const;
	/** Drop the carrier and re-spot the puck (Z is snapped to GetRestZ()). Used after a goal. */
	UFUNCTION(BlueprintCallable, Category = "Puck") void ResetTo(const FVector& NewLocation);

	/** Detach and skid flat along Direction, coming to rest Distance cm away (<= 0 uses BumpDistance). */
	UFUNCTION(BlueprintCallable, Category = "Puck") void Bump(const FVector& Direction, float Distance);
	/** Detach and fly edge-on along Direction: range Distance with apex PeakHeight above the rest
		height (<= 0 uses FlickDistance / FlickPeakHeight), then a short landing skid. */
	/** CarrierForwardSpeed: how fast the flicker was swimming along Direction at release (cm/s, >= 0).
		The puck keeps FlickCarrierSpeedFactor of that momentum for the whole flight, so a flick from a
		swimmer moving forward carries further than the same flick from a standstill. */
	UFUNCTION(BlueprintCallable, Category = "Puck") void Flick(const FVector& Direction, float Distance, float PeakHeight, float CarrierForwardSpeed = 0.f);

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

	/** Where the puck will come to rest if nobody touches it: exact for a bump (v^2 / 2a) and for a flick
	    (launch point + range + landing skid), clamped to the basin like the motion itself; the current
	    location when it is resting or carried. Coach-mode receivers run to this instead of guessing
	    from the velocity. */
	UFUNCTION(BlueprintPure, Category = "Puck") FVector GetPredictedRestLocation() const;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Puck") TObjectPtr<UStaticMeshComponent> PuckMesh;
	/** Visual-only child mesh for presentation-only flick cradle offset and in-flight axle spin.
	    PuckMesh stays the untouched RootComponent for all gameplay transforms and overlaps. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Puck") TObjectPtr<UStaticMeshComponent> PuckVisualMesh;

	/** Presentation-only: place the drawn puck on the drawn blade during flick load/drive (never moves actor). */
	void SetVisualBladeFollowPosition(const FVector& DrawnWorldPos, bool bFromDrive, float InDriveDur = 0.065f);
	void ClearVisualBladeFollow();
	UFUNCTION(BlueprintPure, Category = "Puck") FVector GetDrawnPuckWorldLocation() const;
	UFUNCTION(BlueprintPure, Category = "Puck") float GetVisualOffsetCm() const;
	UFUNCTION(BlueprintPure, Category = "Puck") float GetVisualSpinDeg() const { return VisualSpinDeg; }
	UFUNCTION(BlueprintPure, Category = "Puck") float GetVisualSpinRateDegPerSec() const { return VisualSpinRateDegPerSec; }

	// ---- replay playback (docs/replays.md) -----------------------------------
	void SetReplayPlayback(bool bOn);
	bool IsReplayPlayback() const { return bReplayPlayback; }
	void ApplyReplayState(const FVector& NewLocation, bool bHasRotation, const FRotator& NewRotation,
		EPuckMotion NewMotion, ASnorkelerCharacter* NewCarrier);

protected:
	virtual void BeginPlay() override;

	/** The swimmer currently pushing the puck, if any. */
	UPROPERTY(BlueprintReadOnly, Category = "Puck") TWeakObjectPtr<ASnorkelerCharacter> Carrier;
	/** Current motion state; see EPuckMotion. */
	UPROPERTY(BlueprintReadOnly, Category = "Puck") EPuckMotion Motion = EPuckMotion::Resting;

	void ApplyPuckMaterial();

public:
	/** Play the underwater-muffled stainless-steel goal-landing clunk (called by AUwhGoalActor). */
	void PlayGoalLandingSound();

protected:
	void InitPuckAudio();
	void PlayStickHitSound(float Velocity);
	void UpdateSlideAudio(float DeltaSeconds);

	UPROPERTY(VisibleAnywhere, Category = "Puck|Audio") TObjectPtr<class UAudioComponent> ImpactAudio;
	UPROPERTY(VisibleAnywhere, Category = "Puck|Audio") TObjectPtr<class UAudioComponent> SlideAudio;
	TArray<uint8> HitPcm;
	TArray<uint8> GoalPcm;
	TArray<uint8> SlidePcm;
	UPROPERTY(Transient) TObjectPtr<class USoundWaveProcedural> SlideWave;
	int32 SoundSeed = 1337;

	/** Shared launch bookkeeping: cache the basin, drop both sides of the carry, snap to the floor,
		and return the sanitised horizontal direction. */
	FVector BeginLaunch(const FVector& Direction);
	void TickSlide(float DeltaSeconds);
	void TickFlight(float DeltaSeconds);
	/** Swept blade-vs-puck interception with goal-first ordering inside one step. Returns true if intercepted. */
	bool TrySweptIntercept(const FVector& P0, const FVector& P1, const struct FUwhPuckStepSpeed& StepSpeed);
	/** Come to rest here and arm the pick-up cooldown. */
	void EnterResting();
	/** Blend the puck between lying flat and standing on its edge across MotionDir. */
	void UpdateEdgeOrientation(float DeltaSeconds, float TargetBlend, float BlendTime);
	/** Clamp XY into the basin; returns true if a wall clipped the move. */
	bool ClampToWater(FVector& InOutLocation) const;
	/** Cache the water box off the carrier, or (only if nothing is cached yet) off any swimmer. */
public:
	void RefreshWaterBounds();
protected:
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
	/** Range and apex height of the flick in progress (cm). */
	float FlightRange = 0.f;
	float FlightPeak = 0.f;
	/** 0 = lying flat, 1 = stood on its edge, edge-first along MotionDir. */
	float EdgeBlend = 0.f;
	/** The current slide is the skid after a flick lands (bounce, wobble, tip over) rather than a bump. */
	bool bLandingSkid = false;
	/** Landing skid bookkeeping: its length, how far it has gone, how long it has run, and its own
		deceleration (matched to the touchdown speed so the puck does not lurch when it lands). */
	float SkidTotal = 0.f;
	float SkidTravelled = 0.f;
	float SkidTime = 0.f;
	float SkidDecel = 0.f;
	/** Counts down after a bump / flick; blocks pick-up while > 0. */
	float PickupLock = 0.f;
	/** Seconds since the current carry began (SetCarrier); drives the CarrySettleSeconds ease. */
	float CarryTime = 0.f;
	/** The player the puck was last stolen from; blocked from re-grabbing until StealProtectUntil.
		Plain members: GetTimeSeconds() is a double in 5.8 and none of this needs reflecting. */
	TWeakObjectPtr<ASnorkelerCharacter> StealVictim;
	TWeakObjectPtr<ASnorkelerCharacter> LastLauncher;
	double LastLaunchWorldTime = -1000.0;
	double InterceptLockUntil = -1000.0;
	double BodyDeflectLockUntil = -1000.0;
	double StealProtectUntil = -1000.0;
	/** Basin bounds. A loose puck has no carrier to ask, so they are cached while it is carried. */
	FBox WaterBox = FBox(ForceInit);
	bool bHasWaterBox = false;
	TArray<TWeakObjectPtr<class AUwhGoalActor>> CachedGoals;
	bool bGoalsCached = false;

	// ---- visual-only flick presentation (never read by gameplay, inert under -nullrhi) ----
	void UpdateVisualPresentation(float DeltaSeconds);
	void ResetVisualPresentation();
	float VisualSpinDeg = 0.f;
	float VisualSpinRateDegPerSec = 0.f;
	float VisualCatchupTime = 100.f;
	float VisualDriveDuration = 0.065f;
	float KnockdownVisualZOffset = 0.f;
	float KnockdownVisualAge = 100.f;
	bool bHasVisualBladeTarget = false;
	bool bVisualBladeTargetFromDrive = false;
	FVector VisualBladeTargetWorld = FVector::ZeroVector;
	FVector VisualCatchupStartOffset = FVector::ZeroVector;
	bool bVisualCatchupLatched = false;
	bool bReplayPlayback = false;
};
