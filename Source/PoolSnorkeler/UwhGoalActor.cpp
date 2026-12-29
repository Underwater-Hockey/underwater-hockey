#include "UwhGoalActor.h"
#include "PoolSnorkeler.h"
#include "PuckActor.h"
#include "SnorkelerGameMode.h"

#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"

AUwhGoalActor::AUwhGoalActor()
{
	PrimaryActorTick.bCanEverTick = true;

	Trigger = CreateDefaultSubobject<UBoxComponent>(TEXT("Trigger"));
	SetRootComponent(Trigger);
	Trigger->SetMobility(EComponentMobility::Movable);
	Trigger->SetBoxExtent(TriggerExtent, false);

	// Overlaps only: the puck must never be blocked by the scoring volume.
	Trigger->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Trigger->SetCollisionObjectType(ECC_WorldDynamic);
	Trigger->SetCollisionResponseToAllChannels(ECR_Ignore);
	Trigger->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Overlap);
	Trigger->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	Trigger->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Overlap);
	Trigger->SetGenerateOverlapEvents(true);
	Trigger->SetHiddenInGame(true);
}

void AUwhGoalActor::ApplyTriggerExtent()
{
	if (Trigger)
	{
		Trigger->SetBoxExtent(TriggerExtent, false);
	}
}

void AUwhGoalActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	ApplyTriggerExtent();
}

void AUwhGoalActor::BeginPlay()
{
	Super::BeginPlay();
	ApplyTriggerExtent();

	if (Trigger)
	{
		Trigger->OnComponentBeginOverlap.AddDynamic(this, &AUwhGoalActor::OnTriggerBeginOverlap);
	}

	UE_LOG(LogSnorkeler, Log, TEXT("UWH goal ready at %s defending %s (extent %s)"),
		*GetActorLocation().ToCompactString(), UwhTeamName(DefendingTeam), *TriggerExtent.ToCompactString());
}

void AUwhGoalActor::OnTriggerBeginOverlap(UPrimitiveComponent* /*OverlappedComponent*/, AActor* OtherActor,
	UPrimitiveComponent* /*OtherComp*/, int32 /*OtherBodyIndex*/, bool /*bFromSweep*/, const FHitResult& /*SweepResult*/)
{
	if (APuckActor* Puck = Cast<APuckActor>(OtherActor))
	{
		RegisterGoal(Puck);
	}
}

void AUwhGoalActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	UWorld* World = GetWorld();
	if (!World || !Trigger) { return; }

	// A puck pushed in and then left sitting there fires no further overlap events, so poll too.
	APuckActor* AlreadyCounted = LastScoringPuck.Get();
	for (TActorIterator<APuckActor> It(World); It; ++It)
	{
		APuckActor* Puck = *It;
		if (!Puck) { continue; }

		if (!Trigger->IsOverlappingActor(Puck))
		{
			// Out of the trough (knocked clear, or re-spotted after the goal): armed again.
			if (AlreadyCounted == Puck) { LastScoringPuck = nullptr; }
			continue;
		}
		if (AlreadyCounted == Puck) { continue; }   // its goal is already on the board

		RegisterGoal(Puck);
		return;
	}
}

void AUwhGoalActor::RegisterGoal(APuckActor* Puck)
{
	UWorld* World = GetWorld();
	if (!World || !Puck) { return; }

	const float Now = World->GetTimeSeconds();
	if (Now - LastGoalWorldTime < ReArmSeconds) { return; }
	LastGoalWorldTime = Now;
	LastScoringPuck = Puck;
	Puck->PlayGoalLandingSound();

	const EUwhTeam ScoringTeam = UwhOtherTeam(DefendingTeam);
	if (ASnorkelerGameMode* GM = Cast<ASnorkelerGameMode>(UGameplayStatics::GetGameMode(World)))
	{
		GM->ScoreGoal(ScoringTeam);
	}
	else
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Puck reached the %s goal but there is no ASnorkelerGameMode to score it."),
			UwhTeamName(DefendingTeam));
	}
}
