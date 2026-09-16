// PoolSnorkeler - breath-hold model for a snorkeler (player or AI).
// Contract shared by the AI (reads it) and the HUD (draws it). Implementation lives in BreathComponent.cpp.
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
// Included rather than forward-declared so the TWeakObjectPtr member below never sees an
// incomplete type; there is no cycle, the movement component knows nothing about breath.
#include "SnorkelerMovementComponent.h"
#include "BreathComponent.generated.h"

class USceneComponent;

UCLASS(ClassGroup = (Snorkeler), meta = (BlueprintSpawnableComponent))
class POOLSNORKELER_API UBreathComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UBreathComponent();

	/** 1 = full lungs, 0 = empty. */
	UFUNCTION(BlueprintPure, Category = "Breath") float GetBreathFraction() const { return Breath; }
	/** True when the snorkel top is below the water surface (no air available). */
	UFUNCTION(BlueprintPure, Category = "Breath") bool IsSnorkelSubmerged() const { return bSnorkelSubmerged; }
	/** Seconds the snorkel has been continuously submerged (0 while breathing). */
	UFUNCTION(BlueprintPure, Category = "Breath") float GetSubmergedSeconds() const { return SubmergedSeconds; }
	/** True below LowThreshold - the AI surfaces, the HUD pulses. */
	UFUNCTION(BlueprintPure, Category = "Breath") bool IsLow() const { return Breath <= LowThreshold; }
	/** Estimated seconds of breath left at the current drain rate (large number while breathing). */
	UFUNCTION(BlueprintPure, Category = "Breath") float GetSecondsRemaining() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath") float LowThreshold = 0.25f;

	// ---- added to the contract ----------------------------------------------
	/** True once the lungs are empty: the swimmer is being pushed to the surface (see ForcedAscendInterval). */
	UFUNCTION(BlueprintPure, Category = "Breath") bool IsOutOfBreath() const { return bOutOfBreath; }
	/** Work multiplier on the drain, 1 at rest and 1 + EffortSpeedFactor * (Speed / MaxUnderwaterSwimSpeed)
	    when moving. The HUD prints it as "effort x1.6". */
	UFUNCTION(BlueprintPure, Category = "Breath") float GetEffort() const { return CurrentEffort; }
	/** Fractions of a lungful consumed per second right now (0 while breathing). */
	UFUNCTION(BlueprintPure, Category = "Breath") float GetDrainPerSecond() const { return CurrentDrainPerSecond; }
	/** World Z of the top of the snorkel, from the rig if it can be found (see ResolveReferences). */
	UFUNCTION(BlueprintPure, Category = "Breath") float GetSnorkelTopWorldZ() const;
	/** Set the lungs directly (clamped 0..1) - the sim harness refills every swimmer at kickoff and
	    starts scenario bots part-drained. Going above RecoveredThreshold also clears the out-of-breath
	    latch and lets go of the forced ascend, exactly as the surface recovery in Tick does; going to
	    0 does NOT start a forced ascent by itself (the next submerged tick does that). */
	UFUNCTION(BlueprintCallable, Category = "Breath") void SetBreathFraction(float NewFraction);

	// ---- coach mode's breath rule (docs/coach_mode.md "setup.breath") --------
	/** How hard the breath model is being run, for a demonstration:
	      0 Real     - the model below, unchanged; this is the default and the only mode a match uses.
	      1 Generous - a lungful lasts twice as long and a surface recovery takes half as long.
	      2 Off      - the lungs never drain and nobody is ever forced up.
	    Applied as multipliers at drain / recovery time: the tuned values above are never written to,
	    so switching back to Real restores the match model exactly. UUwhPlaybookSubsystem pushes the
	    loaded play's setting onto every swimmer; a 40 s pattern demonstrated under real breath rules
	    simply cannot finish, and that is a staging decision, not a tuning one. */
	UFUNCTION(BlueprintCallable, Category = "Breath") void SetBreathMode(uint8 Mode);
	UFUNCTION(BlueprintPure, Category = "Breath") uint8 GetBreathMode() const { return BreathMode; }

	// ---- tuning -------------------------------------------------------------
	// Timings come from the UWH reference: a bottom phase runs 8-20 s and a surface recovery 2-6 s.
	//
	//   DrainPerSecond = (1 / BaseHoldSeconds) * (1 + EffortSpeedFactor * Speed / MaxUnderwaterSwimSpeed)
	//
	// At the defaults (BaseHoldSeconds 25, EffortSpeedFactor 1.2) and the movement component's
	// MaxUnderwaterSwimSpeed 150 / SprintMultiplier 1.6:
	//   still on the bottom (0 cm/s)      -> effort 1.00, 25.0 s
	//   easing along      (~30 cm/s)      -> effort 1.24, 20.2 s   <- a slow bottom phase
	//   working           (~100 cm/s)     -> effort 1.80, 13.9 s
	//   flat out          (240 cm/s)      -> effort 2.92,  8.6 s   <- raw curve, floored below
	// The raw curve bottoms out at 8.6 s, right at the bottom edge of the reference's 8-20 s band.
	// MinHoldSecondsAtSprint puts a floor under it - the drain is clamped so a full lungful can
	// never empty faster than this - which lands a sprinted bottom phase on the 10-12 s the design
	// asks for. Set it to 0 to let the raw effort curve run unclamped.

	/** Resting breath-hold, seconds: how long a motionless swimmer lasts on a full lungful. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Tuning") float BaseHoldSeconds = 25.f;
	/** Extra drain per unit of (Speed / MaxUnderwaterSwimSpeed). Sprinting counts through the actual speed. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Tuning") float EffortSpeedFactor = 1.2f;
	/** Hard floor on the hold (s). 0 disables the clamp. See the table above. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Tuning") float MinHoldSecondsAtSprint = 11.f;
	/** Seconds at the surface to refill empty lungs completely (the doc's 2-6 s recovery). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Tuning") float RecoverSeconds = 4.f;
	/** Breath fraction that has to be back before the forced ascent lets go. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Tuning") float RecoveredThreshold = 0.5f;
	/** Effort denominator (cm/s) used only when the owner has no USnorkelerMovementComponent to ask
	    for MaxUnderwaterSwimSpeed. Matches that component's own default. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Tuning") float FallbackMaxSwimSpeed = 150.f;

	// ---- submersion test ----------------------------------------------------
	/** Height of the snorkel top above the head-joint centre (cm), used when no explicit snorkel-top
	    component is found. The procedural rig's SnorkelTop sphere sits 28 cm up; 22 is the tube mouth. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Submersion") float SnorkelTopOffset = 22.f;
	/** Dead band around the water plane (cm), so chop at the waterline cannot chatter the state:
	    go under at SurfaceZ - this, come up at SurfaceZ + this. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Submersion") float SubmergeHysteresis = 2.f;
	/** A swimmer in the SURFACE swim state has the snorkel in the air by definition - that is what a
	    snorkel is for. The procedural rig disagrees: the prone surface pose (SurfaceSwimTilt 78)
	    rotates the whole body about the capsule centre, which floats SurfaceFloatDepth (55 cm) under
	    the plane, so the modelled snorkel top ends up ~37 cm UNDER the water while the swimmer is
	    crawling along the top of it (measured: snorkel top Z -47 against a surface at -10; the idle
	    float pose, tilt 22, correctly puts it at +32). Without this, breath would only recover while
	    floating nearly still or standing on the deck. Set false to trust the geometry alone. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Submersion") bool bBreatheInSurfaceState = true;
	/** Name of the scene component at the snorkel mouth, if the rig has one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Submersion") FName SnorkelTopComponentName = TEXT("SnorkelTop");
	/** Name of the head/skull joint, used with SnorkelTopOffset when there is no snorkel-top component. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Submersion") FName HeadComponentName = TEXT("HeadGear");

	// ---- forced surface -----------------------------------------------------
	/** How often the empty swimmer is told to rise (s). Re-asserted rather than latched so a player
	    fighting it still gets their input through between pushes. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Breath|Tuning") float ForcedAscendInterval = 1.f;

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	UPROPERTY(BlueprintReadOnly, Category = "Breath") float Breath = 1.f;
	UPROPERTY(BlueprintReadOnly, Category = "Breath") bool bSnorkelSubmerged = false;
	UPROPERTY(BlueprintReadOnly, Category = "Breath") float SubmergedSeconds = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Breath") float CurrentDrainPerSecond = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Breath") float CurrentEffort = 1.f;
	UPROPERTY(BlueprintReadOnly, Category = "Breath") bool bOutOfBreath = false;
	/** 0 Real / 1 Generous / 2 Off - see SetBreathMode. 0 is today's behaviour, byte for byte. */
	UPROPERTY(BlueprintReadOnly, Category = "Breath") uint8 BreathMode = 0;

	/** Find (once) the movement component and the two rig components the submersion test needs.
	    Everything is looked up by name on the owning actor, so this works for an AI-driven pawn and
	    never touches a PlayerController or a camera. */
	void ResolveReferences();

	// Weak, non-reflected: these are components of our own owner, so there is nothing to keep alive.
	TWeakObjectPtr<USnorkelerMovementComponent> CachedMovement;
	TWeakObjectPtr<USceneComponent> CachedSnorkelTop;
	TWeakObjectPtr<USceneComponent> CachedHead;

	/** True while we are the ones holding the ascend input down, so we know to release it. */
	bool bForcingAscend = false;
	/** Time since the last SetAscendHeld(true) push. */
	float ForcedAscendAccum = 0.f;
};
