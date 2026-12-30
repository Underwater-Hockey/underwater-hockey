#include "SnorkelerWaterVfx.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "OlympicPoolActor.h"
#include "RHIDefinitions.h"
#include "SnorkelerCharacter.h"

static TAutoConsoleVariable<int32> CVarWaterVfxQuality(
	TEXT("snorkeler.WaterVfxQuality"),
	-1,
	TEXT("Water bubble/splash VFX quality: -1=auto (1 on ES3.1/mobile, 2 on desktop), 0=off, 1=low/phone, 2=high/desktop."),
	ECVF_Default);

namespace
{
	constexpr float FinPoolShare = 0.32f;
	constexpr float ExhalePoolShare = 0.22f;
	constexpr float FinAvgBubbleLife = 3.35f;
	constexpr float ExhaleAvgBubbleLife = 4.8f;
	constexpr float NominalExhalePlumeCount = 18.0f;
	constexpr int32 ExhaleMinPlumeHigh = 6;
	constexpr int32 ExhaleMinPlumeLow = 4;
	constexpr float BudgetScaleDownSpeed = 6.0f;
	constexpr float BudgetScaleUpSpeed = 2.0f;
}

ASnorkelerWaterVfx::ASnorkelerWaterVfx()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	BubbleISM = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("BubbleISM"));
	BubbleISM->SetupAttachment(Root);
	BubbleISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	BubbleISM->SetCastShadow(false);
	BubbleISM->bAffectDistanceFieldLighting = false;
	BubbleISM->bReceivesDecals = false;

	SplashISM = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("SplashISM"));
	SplashISM->SetupAttachment(Root);
	SplashISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SplashISM->SetCastShadow(false);
	SplashISM->bAffectDistanceFieldLighting = false;
	SplashISM->bReceivesDecals = false;
	SplashISM->SetNumCustomDataFloats(1);

	Rng.Initialize(1337);
}

int32 ASnorkelerWaterVfx::ResolveEffectiveQuality() const
{
	const int32 Override = CVarWaterVfxQuality.GetValueOnGameThread();
	if (Override >= 0)
	{
		return FMath::Clamp(Override, 0, 2);
	}
#if PLATFORM_IOS || PLATFORM_ANDROID
	return 1;
#else
	if (const UWorld* W = GetWorld())
	{
		if (W->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1)
		{
			return 1;
		}
	}
	return 2;
#endif
}

bool ASnorkelerWaterVfx::IsPointInView(
	const FVector& Point,
	const FVector& CamLoc,
	const FVector& CamFwd,
	bool bHasCam,
	float CullDistSq) const
{
	if (!bHasCam)
	{
		return true;
	}
	const FVector ToPoint = Point - CamLoc;
	const float DistSq = ToPoint.SizeSquared();
	if (DistSq > CullDistSq)
	{
		return false;
	}
	const float NearSq = AlwaysSpawnNearDistance * AlwaysSpawnNearDistance;
	if (DistSq <= NearSq)
	{
		return true;
	}
	const float Dist = FMath::Sqrt(DistSq);
	return (FVector::DotProduct(ToPoint, CamFwd) / Dist) >= ViewCullCosAngle;
}

void ASnorkelerWaterVfx::TrimPoolsToLimit(int32 BubbleLimit, int32 RingLimit)
{
	bool bBubbleDirty = false;
	while (Bubbles.Num() > BubbleLimit)
	{
		const int32 Last = Bubbles.Num() - 1;
		Bubbles.Pop();
		BubbleISM->RemoveInstance(Last);
		bBubbleDirty = true;
	}
	if (bBubbleDirty)
	{
		BubbleISM->MarkRenderStateDirty();
	}

	bool bRingDirty = false;
	while (Rings.Num() > RingLimit)
	{
		const int32 Last = Rings.Num() - 1;
		Rings.Pop();
		SplashISM->RemoveInstance(Last);
		bRingDirty = true;
	}
	if (bRingDirty)
	{
		SplashISM->MarkRenderStateDirty();
	}
}

void ASnorkelerWaterVfx::ResolveAssets()
{
	UStaticMesh* Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Pool/Meshes/SM_SphereLow.SM_SphereLow"));
	if (!Sphere)
	{
		Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	}
	if (Sphere)
	{
		BubbleISM->SetStaticMesh(Sphere);
	}
	if (UMaterialInterface* BubbleMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Bubble.M_Bubble")))
	{
		BubbleISM->SetMaterial(0, BubbleMat);
	}

	if (UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")))
	{
		SplashISM->SetStaticMesh(Plane);
	}
	if (UMaterialInterface* RingMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_SplashRing.M_SplashRing")))
	{
		SplashISM->SetMaterial(0, RingMat);
	}
}

void ASnorkelerWaterVfx::BeginPlay()
{
	Super::BeginPlay();

	if (!FApp::CanEverRender())
	{
		SetActorTickEnabled(false);
		return;
	}

	ResolveAssets();

	if (UWorld* W = GetWorld())
	{
		for (TActorIterator<AOlympicPoolActor> It(W); It; ++It)
		{
			WaterZ = It->GetWaterSurfaceZ();
			WaterBounds = It->GetWaterBounds();
			break;
		}
	}

	const int32 Quality = ResolveEffectiveQuality();
	const int32 InitialBubbleCap = (Quality == 0) ? 0 : ((Quality == 1) ? FMath::Max(1, MaxBubbles / 2) : MaxBubbles);
	const int32 InitialRingCap = (Quality == 0) ? 0 : ((Quality == 1) ? FMath::Max(1, MaxSplashRings / 2) : MaxSplashRings);
	Bubbles.Reserve(InitialBubbleCap);
	Rings.Reserve(InitialRingCap);
}

void ASnorkelerWaterVfx::SpawnBubble(
	const FVector& Pos,
	const FVector& Vel,
	float Radius,
	float MaxLife,
	int32 BubbleLimit,
	bool bPriority)
{
	if (BubbleLimit <= 0 || Pos.Z >= WaterZ - 1.5f || Pos.Z <= WaterBounds.Min.Z + 1.0f)
	{
		return;
	}
	if (Bubbles.Num() >= BubbleLimit && !bPriority)
	{
		return;
	}

	FBubble B;
	B.Pos = Pos;
	B.Vel = Vel;
	B.Radius = Radius * BubbleScaleMultiplier;
	B.Age = 0.0f;
	B.MaxLife = MaxLife;
	B.WobblePhase = Rng.FRandRange(0.0f, 2.0f * PI);
	B.WobbleFreq = Rng.FRandRange(3.2f, 6.2f);
	B.WobbleAmp = Rng.FRandRange(5.0f, 13.0f);

	const FVector Scale(B.Radius * 1.12f / 50.0f, B.Radius * 1.12f / 50.0f, B.Radius * 0.76f / 50.0f);
	const FTransform Xf(FQuat::Identity, B.Pos, Scale);

	if (Bubbles.Num() >= BubbleLimit)
	{
		int32 Slot = 0;
		float MinRemaining = Bubbles[0].MaxLife - Bubbles[0].Age;
		for (int32 i = 1; i < Bubbles.Num(); ++i)
		{
			const float Rem = Bubbles[i].MaxLife - Bubbles[i].Age;
			if (Rem < MinRemaining)
			{
				MinRemaining = Rem;
				Slot = i;
			}
		}
		Bubbles[Slot] = B;
		BubbleISM->UpdateInstanceTransform(Slot, Xf, true, false, true);
	}
	else
	{
		Bubbles.Add(B);
		BubbleISM->AddInstance(Xf, true);
	}
}

void ASnorkelerWaterVfx::SpawnSplashRing(
	float X,
	float Y,
	float StartDiam,
	float EndDiam,
	float Duration,
	int32 RingLimit,
	bool bPriority)
{
	if (RingLimit <= 0 || X < WaterBounds.Min.X || X > WaterBounds.Max.X || Y < WaterBounds.Min.Y || Y > WaterBounds.Max.Y)
	{
		return;
	}
	if (Rings.Num() >= RingLimit && !bPriority)
	{
		return;
	}

	FSplashRing R;
	R.Pos = FVector(X, Y, WaterZ + 1.4f);
	R.Age = 0.0f;
	R.Duration = FMath::Max(0.2f, Duration);
	R.StartDiameter = StartDiam;
	R.EndDiameter = EndDiam;
	R.Yaw = Rng.FRandRange(0.0f, 360.0f);

	const float S = R.StartDiameter / 100.0f;
	const FTransform Xf(FRotator(0.0f, R.Yaw, 0.0f).Quaternion(), R.Pos, FVector(S, S, 1.0f));

	if (Rings.Num() >= RingLimit)
	{
		int32 Slot = 0;
		float MaxFrac = Rings[0].Age / Rings[0].Duration;
		for (int32 i = 1; i < Rings.Num(); ++i)
		{
			const float Frac = Rings[i].Age / Rings[i].Duration;
			if (Frac > MaxFrac)
			{
				MaxFrac = Frac;
				Slot = i;
			}
		}
		Rings[Slot] = R;
		SplashISM->UpdateInstanceTransform(Slot, Xf, true, false, true);
		SplashISM->SetCustomDataValue(Slot, 0, 0.0f, false);
	}
	else
	{
		const int32 Slot = SplashISM->AddInstance(Xf, true);
		Rings.Add(R);
		SplashISM->SetCustomDataValue(Slot, 0, 0.0f, false);
	}
}

void ASnorkelerWaterVfx::SpawnDiveBurst(
	const ASnorkelerCharacter* Swimmer,
	float BurstScale,
	int32 BubbleLimit,
	int32 RingLimit)
{
	const FVector Loc = Swimmer->GetActorLocation();
	const FVector Vel = Swimmer->GetVelocity();
	const FVector HeadPos = Swimmer->GetHeadGear() ? Swimmer->GetHeadGear()->GetComponentLocation() : Loc;
	SpawnSplashRing(Loc.X, Loc.Y, 58.0f, 230.0f, 2.1f, RingLimit, true);

	const int32 BaseCount = Rng.RandRange(28, 38);
	const int32 Count = FMath::Max(12, FMath::RoundToInt(static_cast<float>(BaseCount) * BurstScale));
	for (int32 i = 0; i < Count; ++i)
	{
		const float Blend = Rng.FRand();
		FVector P = FMath::Lerp(HeadPos, Loc, Blend) + FVector(
			Rng.FRandRange(-24.0f, 24.0f),
			Rng.FRandRange(-24.0f, 24.0f),
			Rng.FRandRange(-14.0f, 18.0f));
		P.Z = FMath::Min(P.Z, WaterZ - 3.0f);
		const FVector V = Vel * Rng.FRandRange(0.25f, 0.55f) + FVector(
			Rng.FRandRange(-25.0f, 25.0f),
			Rng.FRandRange(-25.0f, 25.0f),
			Rng.FRandRange(-15.0f, 15.0f));
		const float Rad = (Rng.FRand() < 0.25f) ? Rng.FRandRange(1.8f, 3.1f) : Rng.FRandRange(0.75f, 1.7f);
		SpawnBubble(P, V, Rad, Rng.FRandRange(3.0f, 5.5f), BubbleLimit, true);
	}
}

void ASnorkelerWaterVfx::SpawnSurfaceBurst(
	const ASnorkelerCharacter* Swimmer,
	float BurstScale,
	int32 BubbleLimit,
	int32 RingLimit)
{
	const FVector Loc = Swimmer->GetActorLocation();
	const FVector HeadPos = Swimmer->GetHeadGear() ? Swimmer->GetHeadGear()->GetComponentLocation() : Loc;
	SpawnSplashRing(HeadPos.X, HeadPos.Y, 52.0f, 200.0f, 1.9f, RingLimit, true);

	const int32 BaseCount = Rng.RandRange(12, 18);
	const int32 Count = FMath::Max(6, FMath::RoundToInt(static_cast<float>(BaseCount) * BurstScale));
	for (int32 i = 0; i < Count; ++i)
	{
		FVector P = HeadPos + FVector(
			Rng.FRandRange(-16.0f, 16.0f),
			Rng.FRandRange(-16.0f, 16.0f),
			Rng.FRandRange(-22.0f, -4.0f));
		P.Z = FMath::Min(P.Z, WaterZ - 3.0f);
		const FVector V(Rng.FRandRange(-30.0f, 30.0f), Rng.FRandRange(-30.0f, 30.0f), Rng.FRandRange(10.0f, 35.0f));
		SpawnBubble(P, V, Rng.FRandRange(0.8f, 2.5f), Rng.FRandRange(1.5f, 3.2f), BubbleLimit, true);
	}
}

void ASnorkelerWaterVfx::SpawnExhalePlume(
	const ASnorkelerCharacter* Swimmer,
	float CountScale,
	int32 MinPlumeCount,
	int32 BubbleLimit)
{
	if (Bubbles.Num() >= BubbleLimit)
	{
		return;
	}
	const USceneComponent* Head = Swimmer->GetHeadGear();
	if (!Head)
	{
		return;
	}
	const FVector BasePos = Head->GetComponentTransform().TransformPosition(FVector(7.0f, -8.0f, -2.0f));
	const FVector SwimmerVel = Swimmer->GetVelocity();
	const int32 BaseCount = Rng.RandRange(14, 22);
	const int32 Count = (CountScale >= 0.999f)
		? BaseCount
		: FMath::Max(MinPlumeCount, FMath::RoundToInt(static_cast<float>(BaseCount) * CountScale));
	const int32 LargeCount = FMath::Max(1, FMath::RoundToInt(3.0f * FMath::Clamp(CountScale, 0.0f, 1.0f)));
	for (int32 i = 0; i < Count; ++i)
	{
		if (Bubbles.Num() >= BubbleLimit)
		{
			break;
		}
		const FVector P = BasePos + FVector(
			Rng.FRandRange(-6.0f, 6.0f),
			Rng.FRandRange(-6.0f, 6.0f),
			Rng.FRandRange(-4.0f, 6.0f));
		const FVector V = SwimmerVel * 0.25f + FVector(
			Rng.FRandRange(-18.0f, 18.0f),
			Rng.FRandRange(-18.0f, 18.0f),
			Rng.FRandRange(8.0f, 28.0f));
		const float Rad = (i < LargeCount) ? Rng.FRandRange(1.8f, 2.8f) : Rng.FRandRange(0.65f, 1.55f);
		SpawnBubble(P, V, Rad, Rng.FRandRange(3.5f, 6.5f), BubbleLimit, false);
	}
}

void ASnorkelerWaterVfx::SpawnFinBubble(
	const USceneComponent* FootComp,
	const FVector& SwimmerVel,
	int32 BubbleLimit)
{
	if (!FootComp || Bubbles.Num() >= BubbleLimit)
	{
		return;
	}
	const float AlongBlade = Rng.FRandRange(28.0f, 70.0f);
	const FVector P = FootComp->GetComponentTransform().TransformPosition(
		FVector(AlongBlade, Rng.FRandRange(-9.0f, 9.0f), Rng.FRandRange(-5.0f, 5.0f)));
	const FVector V = SwimmerVel * 0.15f + FVector(
		Rng.FRandRange(-16.0f, 16.0f),
		Rng.FRandRange(-16.0f, 16.0f),
		Rng.FRandRange(-10.0f, 14.0f));
	SpawnBubble(P, V, Rng.FRandRange(0.45f, 1.35f), Rng.FRandRange(2.2f, 4.5f), BubbleLimit, false);
}

void ASnorkelerWaterVfx::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	const float Dt = FMath::Clamp(DeltaSeconds, 0.0f, 0.1f);
	if (Dt <= SMALL_NUMBER)
	{
		return;
	}

	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}

	const int32 Quality = ResolveEffectiveQuality();
	if (Quality == 0)
	{
		if (Bubbles.Num() > 0 || Rings.Num() > 0)
		{
			TrimPoolsToLimit(0, 0);
		}
		Tracks.Reset();
		return;
	}

	const bool bLow = (Quality == 1);
	const int32 EffMaxBubbles = bLow ? FMath::Max(1, MaxBubbles / 2) : MaxBubbles;
	const int32 EffMaxRings = bLow ? FMath::Max(1, MaxSplashRings / 2) : MaxSplashRings;
	const float FinRateScale = bLow ? 0.50f : 1.0f;
	const float DiveBurstScale = bLow ? 0.60f : 1.0f;
	const float SurfaceBurstScale = bLow ? 0.65f : 1.0f;
	const float ExhaleSourceScale = bLow ? 0.55f : 1.0f;
	const int32 ExhaleMinPlume = bLow ? ExhaleMinPlumeLow : ExhaleMinPlumeHigh;
	const float WakeIntervalScale = bLow ? 1.60f : 1.0f;
	const float PopSplashChance = bLow ? 0.10f : 0.25f;
	const float CullDist = bLow ? MobileCullDistance : DesktopCullDistance;
	const float CullDistSq = CullDist * CullDist;

	if (Bubbles.Num() > EffMaxBubbles || Rings.Num() > EffMaxRings)
	{
		TrimPoolsToLimit(EffMaxBubbles, EffMaxRings);
	}

	FVector CamLoc = FVector::ZeroVector;
	FVector CamFwd = FVector::ForwardVector;
	bool bHasCam = false;
	if (const APlayerController* PC = W->GetFirstPlayerController())
	{
		FRotator CamRot = FRotator::ZeroRotator;
		PC->GetPlayerViewPoint(CamLoc, CamRot);
		CamFwd = CamRot.Vector();
		bHasCam = true;
	}

	TrackPruneTimer += Dt;
	if (TrackPruneTimer >= 2.0f)
	{
		TrackPruneTimer = 0.0f;
		for (auto It = Tracks.CreateIterator(); It; ++It)
		{
			if (!It.Key().IsValid())
			{
				It.RemoveCurrent();
			}
		}
	}

	int32 UnderwaterCount = 0;
	float TotalFinDemand = 0.0f;
	for (TActorIterator<ASnorkelerCharacter> It(W); It; ++It)
	{
		const ASnorkelerCharacter* Swimmer = *It;
		if (!IsValid(Swimmer) || Swimmer->IsHidden() || Swimmer->bSpectator
			|| Swimmer->GetSwimState() != ESwimState::Underwater)
		{
			continue;
		}
		if (!IsPointInView(Swimmer->GetActorLocation(), CamLoc, CamFwd, bHasCam, CullDistSq))
		{
			continue;
		}
		++UnderwaterCount;
		const float Speed = Swimmer->GetVelocity().Size();
		const float Kick = Swimmer->GetKickWeight();
		if (Speed > 30.0f && Kick > 0.12f)
		{
			const float Effort = FMath::Clamp(Speed / 115.0f, 0.25f, 1.4f) * FMath::Clamp(Kick, 0.2f, 1.0f);
			TotalFinDemand += FinBubbleRateAtSprint * FinRateScale * Effort;
		}
	}
	const float FinRateBudget = (static_cast<float>(EffMaxBubbles) * FinPoolShare) / FinAvgBubbleLife;
	const float TargetFinScale = (TotalFinDemand > FinRateBudget && TotalFinDemand > SMALL_NUMBER)
		? (FinRateBudget / TotalFinDemand)
		: 1.0f;
	const float FinInterpSpeed = (TargetFinScale < SmoothedFinScale) ? BudgetScaleDownSpeed : BudgetScaleUpSpeed;
	SmoothedFinScale = FMath::FInterpTo(SmoothedFinScale, TargetFinScale, Dt, FinInterpSpeed);
	const float FinBudgetScale = SmoothedFinScale * FinRateScale;

	const float AvgExhaleInterval = FMath::Max(0.2f, 0.5f * (ExhaleIntervalMin + ExhaleIntervalMax));
	const float TotalExhaleDemand = static_cast<float>(UnderwaterCount) * ((NominalExhalePlumeCount * ExhaleSourceScale) / AvgExhaleInterval);
	const float ExhaleRateBudget = (static_cast<float>(EffMaxBubbles) * ExhalePoolShare) / ExhaleAvgBubbleLife;
	const float TargetExhaleScale = (TotalExhaleDemand > ExhaleRateBudget && TotalExhaleDemand > SMALL_NUMBER)
		? (ExhaleRateBudget / TotalExhaleDemand)
		: 1.0f;
	const float ExhaleInterpSpeed = (TargetExhaleScale < SmoothedExhaleScale) ? BudgetScaleDownSpeed : BudgetScaleUpSpeed;
	SmoothedExhaleScale = FMath::FInterpTo(SmoothedExhaleScale, TargetExhaleScale, Dt, ExhaleInterpSpeed);
	const float MinCountScale = static_cast<float>(ExhaleMinPlume) / NominalExhalePlumeCount;
	const float ExhaleCountScale = FMath::Max(SmoothedExhaleScale * ExhaleSourceScale, MinCountScale);
	const float ExhaleIntervalScale = (SmoothedExhaleScale > 0.05f)
		? FMath::Max(1.0f, ExhaleCountScale / (SmoothedExhaleScale * ExhaleSourceScale))
		: 4.0f;

	for (TActorIterator<ASnorkelerCharacter> It(W); It; ++It)
	{
		ASnorkelerCharacter* Swimmer = *It;
		if (!IsValid(Swimmer) || Swimmer->IsHidden() || Swimmer->bSpectator)
		{
			continue;
		}

		FSwimmerTrack& Tr = Tracks.FindOrAdd(Swimmer);
		const ESwimState State = Swimmer->GetSwimState();
		const FVector Loc = Swimmer->GetActorLocation();

		if (!Tr.bInitialized)
		{
			Tr.PrevState = State;
			Tr.PrevPos = Loc;
			Tr.bInitialized = true;
			Tr.ExhaleTimer = Rng.FRandRange(0.25f, ExhaleIntervalMax);
			continue;
		}

		if (!IsPointInView(Loc, CamLoc, CamFwd, bHasCam, CullDistSq))
		{
			Tr.PrevState = State;
			Tr.PrevPos = Loc;
			Tr.FinAccum = 0.0f;
			continue;
		}

		const FVector Vel = Swimmer->GetVelocity();
		const float Speed = Vel.Size();
		const bool bTeleported = FVector::DistSquared(Loc, Tr.PrevPos) > 250.0f * 250.0f;
		if (!bTeleported)
		{
			if (State == ESwimState::Underwater && Tr.PrevState != ESwimState::Underwater)
			{
				SpawnDiveBurst(Swimmer, DiveBurstScale, EffMaxBubbles, EffMaxRings);
			}
			else if (State == ESwimState::Surface && Tr.PrevState == ESwimState::Underwater)
			{
				SpawnSurfaceBurst(Swimmer, SurfaceBurstScale, EffMaxBubbles, EffMaxRings);
			}
		}

		if (State == ESwimState::Underwater)
		{
			Tr.ExhaleTimer -= Dt;
			if (Tr.ExhaleTimer <= 0.0f)
			{
				SpawnExhalePlume(Swimmer, ExhaleCountScale, ExhaleMinPlume, EffMaxBubbles);
				Tr.ExhaleTimer = Rng.FRandRange(ExhaleIntervalMin, ExhaleIntervalMax) * ExhaleIntervalScale;
			}

			const float Kick = Swimmer->GetKickWeight();
			if (Speed > 30.0f && Kick > 0.12f && Bubbles.Num() < EffMaxBubbles)
			{
				const float Effort = FMath::Clamp(Speed / 115.0f, 0.25f, 1.4f) * FMath::Clamp(Kick, 0.2f, 1.0f);
				Tr.FinAccum += FinBubbleRateAtSprint * FinBudgetScale * Effort * Dt;
				while (Tr.FinAccum >= 1.0f)
				{
					Tr.FinAccum -= 1.0f;
					if (Bubbles.Num() >= EffMaxBubbles)
					{
						Tr.FinAccum = 0.0f;
						break;
					}
					const USceneComponent* Foot = (Rng.FRand() < 0.5f) ? Swimmer->GetDrawnFinL() : Swimmer->GetDrawnFinR();
					SpawnFinBubble(Foot, Vel, EffMaxBubbles);
				}
			}
		}
		else if (State == ESwimState::Surface)
		{
			if (Speed > 30.0f)
			{
				Tr.WakeTimer -= Dt;
				if (Tr.WakeTimer <= 0.0f)
				{
					SpawnSplashRing(Loc.X, Loc.Y, 40.0f, 155.0f, 1.55f, EffMaxRings, false);
					Tr.WakeTimer = SurfaceWakeInterval * WakeIntervalScale * Rng.FRandRange(0.8f, 1.25f);
				}
			}
		}

		Tr.PrevState = State;
		Tr.PrevPos = Loc;
	}

	const float Drag = FMath::Exp(-3.4f * Dt);
	bool bBubbleDirty = false;
	for (int32 i = Bubbles.Num() - 1; i >= 0; --i)
	{
		FBubble& B = Bubbles[i];
		B.Age += Dt;
		const float RiseTarget = 16.0f + 15.0f * B.Radius;
		B.Vel.X *= Drag;
		B.Vel.Y *= Drag;
		B.Vel.Z = FMath::FInterpTo(B.Vel.Z, RiseTarget, Dt, 4.0f);

		const float Ang = B.Age * B.WobbleFreq + B.WobblePhase;
		const FVector Wobble(FMath::Cos(Ang) * B.WobbleAmp, FMath::Sin(Ang) * B.WobbleAmp, 0.0f);
		B.Pos += (B.Vel + Wobble) * Dt;

		if (B.Age >= B.MaxLife || B.Pos.Z >= WaterZ - 1.0f)
		{
			if (B.Pos.Z >= WaterZ - 1.0f && B.Radius >= 2.0f && Rng.FRand() < PopSplashChance
				&& IsPointInView(B.Pos, CamLoc, CamFwd, bHasCam, CullDistSq))
			{
				SpawnSplashRing(B.Pos.X, B.Pos.Y, 10.0f, 45.0f, 0.65f, EffMaxRings, false);
			}
			const int32 Last = Bubbles.Num() - 1;
			if (i != Last)
			{
				Bubbles[i] = Bubbles[Last];
				const FBubble& Moved = Bubbles[i];
				const FVector Scale(Moved.Radius * 1.12f / 50.0f, Moved.Radius * 1.12f / 50.0f, Moved.Radius * 0.76f / 50.0f);
				BubbleISM->UpdateInstanceTransform(i, FTransform(FQuat::Identity, Moved.Pos, Scale), true, false, true);
			}
			Bubbles.Pop();
			BubbleISM->RemoveInstance(Last);
			bBubbleDirty = true;
			continue;
		}

		const FVector Scale(B.Radius * 1.12f / 50.0f, B.Radius * 1.12f / 50.0f, B.Radius * 0.76f / 50.0f);
		BubbleISM->UpdateInstanceTransform(i, FTransform(FQuat::Identity, B.Pos, Scale), true, false, true);
		bBubbleDirty = true;
	}
	if (bBubbleDirty)
	{
		BubbleISM->MarkRenderStateDirty();
	}

	bool bRingDirty = false;
	for (int32 i = Rings.Num() - 1; i >= 0; --i)
	{
		FSplashRing& R = Rings[i];
		R.Age += Dt;
		if (R.Age >= R.Duration)
		{
			const int32 Last = Rings.Num() - 1;
			if (i != Last)
			{
				Rings[i] = Rings[Last];
				const FSplashRing& Moved = Rings[i];
				const float Alpha = FMath::Clamp(Moved.Age / Moved.Duration, 0.0f, 1.0f);
				const float Diam = FMath::Lerp(Moved.StartDiameter, Moved.EndDiameter, FMath::Sqrt(Alpha));
				const float S = Diam / 100.0f;
				SplashISM->UpdateInstanceTransform(i, FTransform(FRotator(0.0f, Moved.Yaw, 0.0f).Quaternion(), Moved.Pos, FVector(S, S, 1.0f)), true, false, true);
				SplashISM->SetCustomDataValue(i, 0, Alpha, false);
			}
			Rings.Pop();
			SplashISM->RemoveInstance(Last);
			bRingDirty = true;
			continue;
		}

		const float Alpha = FMath::Clamp(R.Age / R.Duration, 0.0f, 1.0f);
		const float Diam = FMath::Lerp(R.StartDiameter, R.EndDiameter, FMath::Sqrt(Alpha));
		const float S = Diam / 100.0f;
		SplashISM->UpdateInstanceTransform(i, FTransform(FRotator(0.0f, R.Yaw, 0.0f).Quaternion(), R.Pos, FVector(S, S, 1.0f)), true, false, true);
		SplashISM->SetCustomDataValue(i, 0, Alpha, false);
		bRingDirty = true;
	}
	if (bRingDirty)
	{
		SplashISM->MarkRenderStateDirty();
	}
}
