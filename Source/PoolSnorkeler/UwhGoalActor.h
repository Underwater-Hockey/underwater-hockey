// Underwater Hockey - goal trigger for the underwater-hockey court.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "UwhTypes.h"
#include "UwhGoalActor.generated.h"

class UBoxComponent;
class APuckActor;

/**
 * An overlap-only box sitting in one of the two goal troughs on the pool floor.
 *
 * The puck is kinematic and driven by SetActorLocation, so the begin-overlap event fires when it
 * is pushed in; but a puck that is *left* sitting in the trough generates nothing, so Tick also
 * polls IsOverlappingActor(). A short re-arm window keeps one goal from scoring twice.
 */
UCLASS()
class POOLSNORKELER_API AUwhGoalActor : public AActor
{
	GENERATED_BODY()

public:
	AUwhGoalActor();

	virtual void Tick(float DeltaSeconds) override;
	virtual void OnConstruction(const FTransform& Transform) override;

	/** The team whose goal this is. The *other* team scores when the puck arrives. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") EUwhTeam DefendingTeam = EUwhTeam::White;

	/** Half-size of the trigger box, cm: 34 cm of trough depth, 3 m wide, ~24 cm off the floor. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") FVector TriggerExtent = FVector(17.f, 150.f, 12.f);

	/** Seconds before this goal can score again (one puck arrival must not fire twice). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "UWH") float ReArmSeconds = 0.5f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "UWH") TObjectPtr<UBoxComponent> Trigger;

protected:
	virtual void BeginPlay() override;

	UFUNCTION()
	void OnTriggerBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor,
		UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	/** Report the goal to the game mode, respecting the re-arm window. */
	void RegisterGoal(APuckActor* Puck);

	void ApplyTriggerExtent();

	/** World time of the last accepted goal. */
	float LastGoalWorldTime = -1000.f;

	/** The puck whose goal has already been counted. It sits in the trough until the goal referee
	    lifts it out (or the restart timeout re-spots it), so the Tick poll has to keep ignoring it
	    until it actually stops overlapping - the short time guard alone would score it again (the
	    game mode also refuses every goal while play is not live). */
	TWeakObjectPtr<APuckActor> LastScoringPuck;
};
