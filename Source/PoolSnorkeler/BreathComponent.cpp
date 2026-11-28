// Underwater Hockey - breath-hold model. See BreathComponent.h for the contract and the tuning table.
//
// Deliberately pawn-agnostic: everything it needs is found on its own owner by class or by
// component name, so an AI-driven ASnorkelerCharacter runs the identical model with no
// PlayerController, no camera and no input bindings involved.

#include "BreathComponent.h"

#include "PoolSnorkeler.h"
#include "SnorkelerMovementComponent.h"

#include "Components/SceneComponent.h"
#include "GameFramework/Actor.h"
#include "UObject/UObjectGlobals.h"

UBreathComponent::UBreathComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	// The character poses the rig from its own Tick (TG_PrePhysics), and the snorkel hangs off that
	// pose, so read it after the pose has been written rather than a frame behind it.
	PrimaryComponentTick.TickGroup = TG_PostPhysics;

	bAutoActivate = true;
}

void UBreathComponent::BeginPlay()
{
	Super::BeginPlay();

	Breath = 1.f;
	SubmergedSeconds = 0.f;
	CurrentDrainPerSecond = 0.f;
	CurrentEffort = 1.f;
	bSnorkelSubmerged = false;
	bOutOfBreath = false;
	bForcingAscend = false;
	ForcedAscendAccum = 0.f;

	ResolveReferences();

	if (!CachedSnorkelTop.IsValid() && !CachedHead.IsValid())
	{
		UE_LOG(LogSnorkeler, Warning,
			TEXT("[Breath] %s has neither a '%s' nor a '%s' component; falling back to the capsule centre."),
			*GetNameSafe(GetOwner()), *SnorkelTopComponentName.ToString(), *HeadComponentName.ToString());
	}
}

void UBreathComponent::ResolveReferences()
{
	AActor* OwningActor = GetOwner();
	if (!OwningActor) { return; }

	if (!CachedMovement.IsValid())
	{
		CachedMovement = OwningActor->FindComponentByClass<USnorkelerMovementComponent>();
	}

	if (!CachedSnorkelTop.IsValid() || !CachedHead.IsValid())
	{
		TInlineComponentArray<USceneComponent*> SceneComps(OwningActor);
		for (USceneComponent* Comp : SceneComps)
		{
			if (!Comp) { continue; }
			const FName CompName = Comp->GetFName();
			if (!CachedSnorkelTop.IsValid() && CompName == SnorkelTopComponentName) { CachedSnorkelTop = Comp; }
			if (!CachedHead.IsValid() && CompName == HeadComponentName) { CachedHead = Comp; }
		}
	}
}

float UBreathComponent::GetSnorkelTopWorldZ() const
{
	// 1. The rig's own snorkel mouth, if it has one (the procedural kit builds "SnorkelTop").
	if (const USceneComponent* Top = CachedSnorkelTop.Get())
	{
		return static_cast<float>(Top->GetComponentLocation().Z);
	}

	// 2. The skull joint plus the tube length. Rides the prone tilt and the head lift for free.
	if (const USceneComponent* Head = CachedHead.Get())
	{
		return static_cast<float>(Head->GetComponentLocation().Z) + SnorkelTopOffset;
	}

	// 3. No rig at all: the capsule centre floats SurfaceFloatDepth under the plane while at the
	//    surface, so add that back before the tube length - otherwise a floating swimmer would read
	//    as permanently submerged and never recover.
	const AActor* OwningActor = GetOwner();
	if (!OwningActor) { return 0.f; }

	const USnorkelerMovementComponent* Move = CachedMovement.Get();
	const float FloatDepth = Move ? Move->SurfaceFloatDepth : 55.f;
	return static_cast<float>(OwningActor->GetActorLocation().Z) + FloatDepth + SnorkelTopOffset;
}

void UBreathComponent::SetBreathFraction(float NewFraction)
{
	Breath = FMath::Clamp(NewFraction, 0.f, 1.f);

	// Mirror the surface-recovery branch of TickComponent: a real lungful back means the forced
	// ascent is over, and whatever ascend input it was holding is released so the swimmer (or its
	// AI) is not left rising against its will.
	if (bOutOfBreath && Breath > RecoveredThreshold)
	{
		bOutOfBreath = false;
	}
	if (!bOutOfBreath && bForcingAscend)
	{
		bForcingAscend = false;
		ForcedAscendAccum = 0.f;
		ResolveReferences();
		if (USnorkelerMovementComponent* Move = CachedMovement.Get()) { Move->SetAscendHeld(false); }
	}
}

void UBreathComponent::SetBreathMode(uint8 Mode)
{
	BreathMode = Mode;

	// "Off" means nobody is ever pushed up. Anything the model was already doing about an empty
	// chest is therefore let go of here, the same way SetBreathFraction lets go of it.
	if (BreathMode == 2)
	{
		// Off also refills: a swimmer already low when the mode is switched would otherwise stay low
		// forever (nothing drains, nothing recovers past where it was) and an unscripted bot would
		// surface on IsLow() every tick of the demo.
		SetBreathFraction(1.f);
		bOutOfBreath = false;
		if (bForcingAscend)
		{
			bForcingAscend = false;
			ForcedAscendAccum = 0.f;
			ResolveReferences();
			if (USnorkelerMovementComponent* Move = CachedMovement.Get()) { Move->SetAscendHeld(false); }
		}
	}
}

float UBreathComponent::GetSecondsRemaining() const
{
	if (!bSnorkelSubmerged || CurrentDrainPerSecond <= UE_KINDA_SMALL_NUMBER)
	{
		return 999.f;
	}
	// The sub boost is air too, and it is used first.
	return (Breath + SubBoost * FMath::Max(0.f, SubBoostCapacity)) / CurrentDrainPerSecond;
}

void UBreathComponent::SetSubBoostCharging(bool bCharging)
{
	bSubBoostCharging = bCharging;
}

void UBreathComponent::ClearSubBoost()
{
	SubBoost = 0.f;
	bSubBoostCharging = false;
	ResolveReferences();
	if (USnorkelerMovementComponent* Move = CachedMovement.Get()) { Move->SpeedBoostMultiplier = 1.f; }
}

void UBreathComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (DeltaTime <= 0.f) { return; }

	ResolveReferences();
	USnorkelerMovementComponent* Move = CachedMovement.Get();

	// ---- effort: how hard this swimmer is working right now ------------------
	float Speed = 0.f;
	float MaxSwimSpeed = FallbackMaxSwimSpeed;
	if (Move)
	{
		Speed = static_cast<float>(Move->Velocity.Size());
		if (Move->MaxUnderwaterSwimSpeed > UE_KINDA_SMALL_NUMBER)
		{
			// Against the boosted cruise, so the sub boost's extra speed does not also cost extra air.
			MaxSwimSpeed = Move->MaxUnderwaterSwimSpeed * FMath::Max(1.f, Move->SpeedBoostMultiplier);
		}
	}
	else if (const AActor* OwningActor = GetOwner())
	{
		Speed = static_cast<float>(OwningActor->GetVelocity().Size());
	}

	// Sprinting needs no special case: it shows up as a speed above MaxUnderwaterSwimSpeed, so the
	// ratio simply passes 1 and the effort keeps climbing.
	const float SpeedRatio = (MaxSwimSpeed > UE_KINDA_SMALL_NUMBER) ? (Speed / MaxSwimSpeed) : 0.f;
	CurrentEffort = 1.f + FMath::Max(0.f, EffortSpeedFactor) * FMath::Max(0.f, SpeedRatio);

	// ---- is the snorkel under? ----------------------------------------------
	bool bNowSubmerged = false;
	if (Move && Move->MovementMode == MOVE_Custom && Move->CustomMovementMode == SnorkelerMove::CMOVE_Underwater)
	{
		// Diving is diving, whatever the geometry says about the tube.
		bNowSubmerged = true;
	}
	else if (Move && bBreatheInSurfaceState && Move->GetSwimState() == ESwimState::Surface)
	{
		// ...and floating is breathing. See bBreatheInSurfaceState for why the rig cannot be trusted
		// to agree while the surface crawl pose has the body lying under the plane.
		bNowSubmerged = false;
	}
	else if (Move && Move->bHasWater)
	{
		const float SurfaceZ = Move->GetWaterSurfaceZ();
		const float Hysteresis = FMath::Max(0.f, SubmergeHysteresis);
		// Asymmetric band: dip SubmergeHysteresis below the plane to go under, clear the same amount
		// above it to start breathing again, so bobbing at the waterline cannot chatter the state.
		const float Threshold = bSnorkelSubmerged ? (SurfaceZ + Hysteresis) : (SurfaceZ - Hysteresis);
		bNowSubmerged = (GetSnorkelTopWorldZ() < Threshold);
	}
	bSnorkelSubmerged = bNowSubmerged;

	// ---- drain / recover -----------------------------------------------------
	if (bSnorkelSubmerged)
	{
		SubmergedSeconds += DeltaTime;

		float Drain = (BaseHoldSeconds > UE_KINDA_SMALL_NUMBER) ? (CurrentEffort / BaseHoldSeconds) : 1.f;
		if (MinHoldSecondsAtSprint > UE_KINDA_SMALL_NUMBER)
		{
			Drain = FMath::Min(Drain, 1.f / MinHoldSecondsAtSprint);
		}
		// Coach mode's staging rule, applied here rather than to the tunables so Real is untouched:
		// Generous doubles the lungful (half the drain, floor included), Off never spends any of it.
		if (BreathMode == 1)      { Drain *= 0.5f; }
		else if (BreathMode == 2) { Drain = 0.f; }
		CurrentDrainPerSecond = Drain;

		// The sub boost is spent before the lungs: it is the extra air a substitution's rest gave.
		float Need = Drain * DeltaTime;
		const float BoostCapacity = FMath::Max(0.f, SubBoostCapacity);
		if (SubBoost > 0.f && BoostCapacity > UE_KINDA_SMALL_NUMBER)
		{
			const float FromBoost = FMath::Min(Need, SubBoost * BoostCapacity);
			SubBoost = FMath::Max(0.f, SubBoost - FromBoost / BoostCapacity);
			Need -= FromBoost;
			if (SubBoost <= 0.f)
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Breath] %s: sub boost used up, back to normal speed."), *GetNameSafe(GetOwner()));
			}
		}
		else
		{
			SubBoost = 0.f;
		}

		Breath = FMath::Clamp(Breath - Need, 0.f, 1.f);

		if (BreathMode != 2 && Breath <= 0.f)
		{
			if (!bOutOfBreath)
			{
				bOutOfBreath = true;
				ForcedAscendAccum = ForcedAscendInterval;   // push on this very frame
				UE_LOG(LogSnorkeler, Log, TEXT("[Breath] %s is out of air after %.1f s under; forcing a surface."),
					*GetNameSafe(GetOwner()), SubmergedSeconds);
			}

			// A nudge rather than a lock: re-asserting the held ascend input once a second lets the
			// swimmer drift up on their own without stealing the whole axis from the player/AI.
			ForcedAscendAccum += DeltaTime;
			if (Move && ForcedAscendAccum >= FMath::Max(0.05f, ForcedAscendInterval))
			{
				ForcedAscendAccum = 0.f;
				Move->SetAscendHeld(true);
				bForcingAscend = true;
			}
		}
	}
	else
	{
		SubmergedSeconds = 0.f;
		CurrentDrainPerSecond = 0.f;

		// Generous halves the recovery time as well; Real and Off leave it exactly as it is tuned.
		const float Recover = (BreathMode == 1) ? (RecoverSeconds * 0.5f) : RecoverSeconds;
		Breath = (Recover > UE_KINDA_SMALL_NUMBER)
			? FMath::Clamp(Breath + DeltaTime / Recover, 0.f, 1.f)
			: 1.f;

		// Resting in the substitution box: the sub boost fills. Nowhere else.
		if (bSubBoostCharging && SubBoost < 1.f)
		{
			SubBoost = (SubBoostChargeSeconds > UE_KINDA_SMALL_NUMBER)
				? FMath::Min(1.f, SubBoost + DeltaTime / SubBoostChargeSeconds)
				: 1.f;
		}

		// Held until there is a real lungful back, so an empty swimmer cannot tap the surface and
		// dive straight down again.
		if (bOutOfBreath && Breath > RecoveredThreshold)
		{
			bOutOfBreath = false;
		}
	}

	// The sub boost's speed bonus lasts exactly as long as the bar has anything in it.
	if (Move)
	{
		Move->SpeedBoostMultiplier = (SubBoost > 0.f) ? FMath::Max(1.f, SubBoostSpeedMultiplier) : 1.f;
	}

	if (!bOutOfBreath && bForcingAscend)
	{
		// Let go of what we took. This can also clear an ascend the player is holding, which costs
		// them one keypress at the moment they get their breath back.
		bForcingAscend = false;
		ForcedAscendAccum = 0.f;
		if (Move) { Move->SetAscendHeld(false); }
	}
}
