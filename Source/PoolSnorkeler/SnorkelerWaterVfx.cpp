#include "SnorkelerWaterVfx.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/App.h"
#include "OlympicPoolActor.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerPackContact.h"
#include "SnorkelerWaterAudio.h"
#include "SnorkelerWaterDsp.h"

namespace
{
	constexpr float FinPoolShare = 0.32f;
	constexpr float ExhalePoolShare = 0.22f;
	constexpr float FinAvgBubbleLife = 3.35f;
	constexpr float ExhaleAvgBubbleLife = 4.8f;
	constexpr float NominalExhalePlumeCount = 18.0f;
	constexpr int32 ExhaleMinPlumeCount = 6;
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

	SpoutISM = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("SpoutISM"));
	SpoutISM->SetupAttachment(Root);
	SpoutISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SpoutISM->SetCastShadow(false);
	SpoutISM->bAffectDistanceFieldLighting = false;
	SpoutISM->bReceivesDecals = false;

	Rng.Initialize(1337);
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

	if (Sphere)
	{
		SpoutISM->SetStaticMesh(Sphere);
	}
	if (UMaterialInterface* PlasticMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic")))
	{
		if (UMaterialInstanceDynamic* DropMat = UMaterialInstanceDynamic::Create(PlasticMat, this))
		{
			DropMat->SetVectorParameterValue(TEXT("Color"), FLinearColor(0.96f, 0.99f, 1.0f, 1.0f));
			DropMat->SetScalarParameterValue(TEXT("Roughness"), 0.08f);
			SpoutISM->SetMaterial(0, DropMat);
		}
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

	Bubbles.Reserve(MaxBubbles);
	Rings.Reserve(MaxSplashRings);
	SpoutDrops.Reserve(MaxSpoutDrops);
}

void ASnorkelerWaterVfx::SpawnBubble(const FVector& Pos, const FVector& Vel, float Radius, float MaxLife)
{
	if (Pos.Z >= WaterZ - 1.5f || Pos.Z <= WaterBounds.Min.Z + 1.0f)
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

	if (Bubbles.Num() >= MaxBubbles)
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

void ASnorkelerWaterVfx::SpawnSplashRing(float X, float Y, float StartDiam, float EndDiam, float Duration)
{
	if (X < WaterBounds.Min.X || X > WaterBounds.Max.X || Y < WaterBounds.Min.Y || Y > WaterBounds.Max.Y)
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

	if (Rings.Num() >= MaxSplashRings)
	{
		const int32 Slot = Rng.RandRange(0, Rings.Num() - 1);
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

void ASnorkelerWaterVfx::SpawnDiveBurst(const ASnorkelerCharacter* Swimmer)
{
	const FVector Loc = Swimmer->GetActorLocation();
	const FVector Vel = Swimmer->GetVelocity();
	const FVector HeadPos = Swimmer->GetHeadGear() ? Swimmer->GetHeadGear()->GetComponentLocation() : Loc;
	SpawnSplashRing(Loc.X, Loc.Y, 58.0f, 230.0f, 2.1f);

	const int32 Count = Rng.RandRange(28, 38);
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
		SpawnBubble(P, V, Rad, Rng.FRandRange(3.0f, 5.5f));
	}
}

void ASnorkelerWaterVfx::SpawnSurfaceBurst(const ASnorkelerCharacter* Swimmer)
{
	const FVector Loc = Swimmer->GetActorLocation();
	const FVector HeadPos = Swimmer->GetHeadGear() ? Swimmer->GetHeadGear()->GetComponentLocation() : Loc;
	SpawnSplashRing(HeadPos.X, HeadPos.Y, 52.0f, 200.0f, 1.9f);

	const int32 Count = Rng.RandRange(12, 18);
	for (int32 i = 0; i < Count; ++i)
	{
		FVector P = HeadPos + FVector(
			Rng.FRandRange(-16.0f, 16.0f),
			Rng.FRandRange(-16.0f, 16.0f),
			Rng.FRandRange(-22.0f, -4.0f));
		P.Z = FMath::Min(P.Z, WaterZ - 3.0f);
		const FVector V(Rng.FRandRange(-30.0f, 30.0f), Rng.FRandRange(-30.0f, 30.0f), Rng.FRandRange(10.0f, 35.0f));
		SpawnBubble(P, V, Rng.FRandRange(0.8f, 2.5f), Rng.FRandRange(1.5f, 3.2f));
	}
}

void ASnorkelerWaterVfx::SpawnExhalePlume(const ASnorkelerCharacter* Swimmer, float CountScale)
{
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
		: FMath::Max(ExhaleMinPlumeCount, FMath::RoundToInt(static_cast<float>(BaseCount) * CountScale));
	const int32 LargeCount = FMath::Max(1, FMath::RoundToInt(3.0f * FMath::Clamp(CountScale, 0.0f, 1.0f)));
	for (int32 i = 0; i < Count; ++i)
	{
		const FVector P = BasePos + FVector(
			Rng.FRandRange(-6.0f, 6.0f),
			Rng.FRandRange(-6.0f, 6.0f),
			Rng.FRandRange(-4.0f, 6.0f));
		const FVector V = SwimmerVel * 0.25f + FVector(
			Rng.FRandRange(-18.0f, 18.0f),
			Rng.FRandRange(-18.0f, 18.0f),
			Rng.FRandRange(8.0f, 28.0f));
		const float Rad = (i < LargeCount) ? Rng.FRandRange(1.8f, 2.8f) : Rng.FRandRange(0.65f, 1.55f);
		SpawnBubble(P, V, Rad, Rng.FRandRange(3.5f, 6.5f));
	}
}


void ASnorkelerWaterVfx::SpawnAscentExhale(const ASnorkelerCharacter* Swimmer)
{
	const USceneComponent* Head = Swimmer->GetDrawnHeadComponent();
	if (!Head) { return; }
	const FTransform HeadXf = Head->GetComponentTransform();
	const FVector MouthPos = HeadXf.TransformPosition(FVector(10.0f, 0.0f, -3.0f));
	const FVector SnorkelPos = HeadXf.TransformPosition(FVector(4.0f, -11.5f, 28.0f));
	const FVector SwimmerVel = Swimmer->GetVelocity();

	for (int32 i = 0; i < 6; ++i)
	{
		const FVector Origin = (i < 3) ? MouthPos : SnorkelPos;
		const FVector P = Origin + FVector(Rng.FRandRange(-3.5f, 3.5f), Rng.FRandRange(-3.5f, 3.5f), Rng.FRandRange(-2.5f, 3.5f));
		const FVector V = SwimmerVel * 0.20f + FVector(Rng.FRandRange(-16.0f, 16.0f), Rng.FRandRange(-16.0f, 16.0f), Rng.FRandRange(18.0f, 42.0f));
		SpawnBubble(P, V, Rng.FRandRange(0.75f, 1.9f), Rng.FRandRange(1.8f, 3.6f));
	}
}

namespace
{
	FTransform MakeSpoutDropTransform(const FVector& Pos, const FVector& Vel, float Radius)
	{
		const float Speed = static_cast<float>(Vel.Size());
		const FVector Dir = (Speed > 5.0f) ? (Vel / Speed) : FVector::UpVector;
		const FQuat Rot = FRotationMatrix::MakeFromZ(Dir).ToQuat();
		const float Stretch = FMath::Clamp(1.25f + Speed / 150.0f, 1.25f, 2.65f);
		const float R = Radius / 50.0f;
		return FTransform(Rot, Pos, FVector(R, R, R * Stretch));
	}
}

void ASnorkelerWaterVfx::SpawnSnorkelSpoutDrop(const ASnorkelerCharacter* Swimmer, float Strength)
{
	if (!SpoutISM) { return; }
	const USceneComponent* Head = Swimmer->GetDrawnHeadComponent();
	if (!Head) { return; }
	const FTransform HeadXf = Head->GetComponentTransform();
	const FVector SnorkelPos = HeadXf.TransformPosition(FVector(4.0f, -11.5f, 28.0f));
	// Only emit above-water spout droplets when the drawn snorkel top is clear of (or breaking) the surface
	if (SnorkelPos.Z < WaterZ - 4.0f) { return; }

	// Narrow vertical jet reaching 25..45 cm above the snorkel top (v0 = sqrt(2*g*H) ~ 220..295 cm/s)
	// falling back into the water under 980 cm/s^2 gravity within ~0.45..0.55 s.
	const FVector UpDir = (HeadXf.GetUnitAxis(EAxis::Z) * 0.40f + FVector::UpVector * 0.60f).GetSafeNormal();
	const float Speed = FMath::Lerp(205.0f, 260.0f, FMath::Clamp(Strength, 0.f, 1.f)) * Rng.FRandRange(0.80f, 1.06f);
	const FVector Spread(Rng.FRandRange(-14.0f, 14.0f), Rng.FRandRange(-14.0f, 14.0f), Rng.FRandRange(-8.0f, 12.0f));
	FVector HorizSwimmerVel = Swimmer->GetVelocity();
	HorizSwimmerVel.Z = 0.0;

	FSpoutDrop D;
	D.Vel = UpDir * Speed + Spread + HorizSwimmerVel * 0.15f;
	const float SubDt = Rng.FRandRange(0.0f, 0.032f);
	D.Pos = SnorkelPos + FVector(Rng.FRandRange(-1.0f, 1.0f), Rng.FRandRange(-1.0f, 1.0f), 0.5f) + D.Vel * SubDt;
	D.Vel.Z -= 980.0f * SubDt;
	// Diameter 0.5..1.5 cm -> Radius 0.25..0.75 cm
	D.Radius = Rng.FRandRange(0.28f, 0.72f);
	D.Age = 0.0f;
	D.MaxLife = Rng.FRandRange(0.42f, 0.58f);

	const FTransform Xf = MakeSpoutDropTransform(D.Pos, D.Vel, D.Radius);
	if (SpoutDrops.Num() >= MaxSpoutDrops)
	{
		int32 Slot = 0;
		float MinRem = SpoutDrops[0].MaxLife - SpoutDrops[0].Age;
		for (int32 i = 1; i < SpoutDrops.Num(); ++i)
		{
			const float Rem = SpoutDrops[i].MaxLife - SpoutDrops[i].Age;
			if (Rem < MinRem) { MinRem = Rem; Slot = i; }
		}
		SpoutDrops[Slot] = D;
		SpoutISM->UpdateInstanceTransform(Slot, Xf, true, false, true);
	}
	else
	{
		SpoutDrops.Add(D);
		SpoutISM->AddInstance(Xf, true);
	}
}

void ASnorkelerWaterVfx::SpawnFinBubble(const USceneComponent* FootComp, const FVector& SwimmerVel)
{
	if (!FootComp)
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
	SpawnBubble(P, V, Rng.FRandRange(0.45f, 1.35f), Rng.FRandRange(2.2f, 4.5f));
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
		++UnderwaterCount;
		const float Speed = Swimmer->GetVelocity().Size();
		const float Kick = Swimmer->GetKickWeight();
		if (Speed > 30.0f && Kick > 0.12f)
		{
			const float Effort = FMath::Clamp(Speed / 115.0f, 0.25f, 1.4f) * FMath::Clamp(Kick, 0.2f, 1.0f);
			TotalFinDemand += FinBubbleRateAtSprint * Effort;
		}
	}
	const float FinRateBudget = (static_cast<float>(MaxBubbles) * FinPoolShare) / FinAvgBubbleLife;
	const float TargetFinScale = (TotalFinDemand > FinRateBudget && TotalFinDemand > SMALL_NUMBER)
		? (FinRateBudget / TotalFinDemand)
		: 1.0f;
	const float FinInterpSpeed = (TargetFinScale < SmoothedFinScale) ? BudgetScaleDownSpeed : BudgetScaleUpSpeed;
	SmoothedFinScale = FMath::FInterpTo(SmoothedFinScale, TargetFinScale, Dt, FinInterpSpeed);
	const float FinBudgetScale = SmoothedFinScale;

	const float AvgExhaleInterval = FMath::Max(0.2f, 0.5f * (ExhaleIntervalMin + ExhaleIntervalMax));
	const float TotalExhaleDemand = static_cast<float>(UnderwaterCount) * (NominalExhalePlumeCount / AvgExhaleInterval);
	const float ExhaleRateBudget = (static_cast<float>(MaxBubbles) * ExhalePoolShare) / ExhaleAvgBubbleLife;
	const float TargetExhaleScale = (TotalExhaleDemand > ExhaleRateBudget && TotalExhaleDemand > SMALL_NUMBER)
		? (ExhaleRateBudget / TotalExhaleDemand)
		: 1.0f;
	const float ExhaleInterpSpeed = (TargetExhaleScale < SmoothedExhaleScale) ? BudgetScaleDownSpeed : BudgetScaleUpSpeed;
	SmoothedExhaleScale = FMath::FInterpTo(SmoothedExhaleScale, TargetExhaleScale, Dt, ExhaleInterpSpeed);
	const float MinCountScale = static_cast<float>(ExhaleMinPlumeCount) / NominalExhalePlumeCount;
	const float ExhaleCountScale = FMath::Max(SmoothedExhaleScale, MinCountScale);
	const float ExhaleIntervalScale = ExhaleCountScale / FMath::Max(SmoothedExhaleScale, 0.05f);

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
		const FVector Vel = Swimmer->GetVelocity();
		const float Speed = Vel.Size();

		if (!Tr.bInitialized)
		{
			Tr.PrevState = State;
			Tr.PrevPos = Loc;
			Tr.bInitialized = true;
			Tr.ExhaleTimer = Rng.FRandRange(0.25f, ExhaleIntervalMax);
			continue;
		}

		const bool bTeleported = FVector::DistSquared(Loc, Tr.PrevPos) > 250.0f * 250.0f;
		if (State == ESwimState::Underwater)
		{
			Tr.SubmergedTime += Dt;
		}
		if (!bTeleported)
		{
			if (State == ESwimState::Underwater && Tr.PrevState != ESwimState::Underwater)
			{
				SpawnDiveBurst(Swimmer);
				Tr.SpoutDelayTimer = -1.0f;
				Tr.SpoutActiveTimer = 0.0f;
			}
			else if (State == ESwimState::Surface && Tr.PrevState == ESwimState::Underwater)
			{
				SpawnSurfaceBurst(Swimmer);
				// Read SnorkelClearMinSubmerged from the swimmer's audio component (or CDO) and SnorkelClearDelaySec from DSP
				const USnorkelerWaterAudioComponent* AudioComp = Swimmer->FindComponentByClass<USnorkelerWaterAudioComponent>();
				const float MinSubmerged = AudioComp ? AudioComp->SnorkelClearMinSubmerged : GetDefault<USnorkelerWaterAudioComponent>()->SnorkelClearMinSubmerged;
				if (FSnorkelerPackContact::IsDiveSurfacingEnabled() && Tr.SubmergedTime >= MinSubmerged)
				{
					Tr.SpoutStrength = FMath::Clamp(0.55f + 0.45f * Tr.SubmergedTime / 4.0f, 0.0f, 1.0f);
					Tr.SpoutDelayTimer = FSnorkelerWaterDsp::SnorkelClearDelaySec;
					Tr.SpoutActiveTimer = 0.20f;
					Tr.SpoutEmitAccum = 0.0f;
				}
			}
		}
		else
		{
			Tr.SubmergedTime = 0.0f;
			Tr.SpoutDelayTimer = -1.0f;
			Tr.SpoutActiveTimer = 0.0f;
		}
		if (State != ESwimState::Underwater)
		{
			Tr.SubmergedTime = 0.0f;
		}

		if (State == ESwimState::Underwater)
		{
			// Pre-surface exhale bubbles from mouth and snorkel top while ascending toward the surface
			const float DepthCm = WaterZ - static_cast<float>(Loc.Z);
			if (FSnorkelerPackContact::IsDiveSurfacingEnabled() && Vel.Z > 30.0f && DepthCm < 150.0f && DepthCm > 12.0f && Tr.SubmergedTime >= 0.75f)
			{
				Tr.AscentExhaleTimer -= Dt;
				if (Tr.AscentExhaleTimer <= 0.0f)
				{
					SpawnAscentExhale(Swimmer);
					Tr.AscentExhaleTimer = 0.14f;
				}
			}
			Tr.ExhaleTimer -= Dt;
			if (Tr.ExhaleTimer <= 0.0f)
			{
				SpawnExhalePlume(Swimmer, ExhaleCountScale);
				Tr.ExhaleTimer = Rng.FRandRange(ExhaleIntervalMin, ExhaleIntervalMax) * ExhaleIntervalScale;
			}

			const float Kick = Swimmer->GetKickWeight();
			if (Speed > 30.0f && Kick > 0.12f)
			{
				const float Effort = FMath::Clamp(Speed / 115.0f, 0.25f, 1.4f) * FMath::Clamp(Kick, 0.2f, 1.0f);
				Tr.FinAccum += FinBubbleRateAtSprint * FinBudgetScale * Effort * Dt;
				while (Tr.FinAccum >= 1.0f)
				{
					Tr.FinAccum -= 1.0f;
					const USceneComponent* Foot = (Rng.FRand() < 0.5f) ? Swimmer->GetDrawnFinL() : Swimmer->GetDrawnFinR();
					SpawnFinBubble(Foot, Vel);
				}
			}
		}
		else if (State == ESwimState::Surface)
		{
			if (Tr.SpoutDelayTimer >= 0.0f)
			{
				Tr.SpoutDelayTimer -= Dt;
			}
			else if (Tr.SpoutActiveTimer > 0.0f)
			{
				Tr.SpoutActiveTimer -= Dt;
				Tr.SpoutEmitAccum += 175.0f * Dt;
				while (Tr.SpoutEmitAccum >= 1.0f)
				{
					Tr.SpoutEmitAccum -= 1.0f;
					SpawnSnorkelSpoutDrop(Swimmer, Tr.SpoutStrength);
				}
			}
			if (Speed > 30.0f)
			{
				Tr.WakeTimer -= Dt;
				if (Tr.WakeTimer <= 0.0f)
				{
					SpawnSplashRing(Loc.X, Loc.Y, 40.0f, 155.0f, 1.55f);
					Tr.WakeTimer = SurfaceWakeInterval * Rng.FRandRange(0.8f, 1.25f);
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
		bool bRemove = false;
		const float RiseTarget = 16.0f + 15.0f * B.Radius;
		B.Vel.X *= Drag;
		B.Vel.Y *= Drag;
		B.Vel.Z = FMath::FInterpTo(B.Vel.Z, RiseTarget, Dt, 4.0f);

		const float Ang = B.Age * B.WobbleFreq + B.WobblePhase;
		const FVector Wobble(FMath::Cos(Ang) * B.WobbleAmp, FMath::Sin(Ang) * B.WobbleAmp, 0.0f);
		B.Pos += (B.Vel + Wobble) * Dt;

		if (B.Age >= B.MaxLife || B.Pos.Z >= WaterZ - 1.0f)
		{
			if (B.Pos.Z >= WaterZ - 1.0f && B.Radius >= 2.0f && Rng.FRand() < 0.25f)
			{
				SpawnSplashRing(B.Pos.X, B.Pos.Y, 10.0f, 45.0f, 0.65f);
			}
			bRemove = true;
		}

		if (bRemove)
		{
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

	const float AirDrag = FMath::Exp(-0.85f * Dt);
	bool bSpoutDirty = false;
	for (int32 i = SpoutDrops.Num() - 1; i >= 0; --i)
	{
		FSpoutDrop& D = SpoutDrops[i];
		D.Age += Dt;
		D.Vel.X *= AirDrag;
		D.Vel.Y *= AirDrag;
		D.Vel.Z -= 980.0f * Dt;
		D.Pos += D.Vel * Dt;

		if (D.Age >= D.MaxLife || (D.Vel.Z < 0.0f && D.Pos.Z <= WaterZ))
		{
			if (D.Pos.Z <= WaterZ && Rng.FRand() < 0.18f)
			{
				SpawnSplashRing(D.Pos.X, D.Pos.Y, 5.0f, 22.0f, 0.38f);
			}
			const int32 Last = SpoutDrops.Num() - 1;
			if (i != Last)
			{
				SpoutDrops[i] = SpoutDrops[Last];
				const FSpoutDrop& Moved = SpoutDrops[i];
				SpoutISM->UpdateInstanceTransform(i, MakeSpoutDropTransform(Moved.Pos, Moved.Vel, Moved.Radius), true, false, true);
			}
			SpoutDrops.Pop();
			SpoutISM->RemoveInstance(Last);
			bSpoutDirty = true;
			continue;
		}

		const float Taper = FMath::Lerp(1.0f, 0.72f, FMath::Clamp(D.Age / D.MaxLife, 0.0f, 1.0f));
		SpoutISM->UpdateInstanceTransform(i, MakeSpoutDropTransform(D.Pos, D.Vel, D.Radius * Taper), true, false, true);
		bSpoutDirty = true;
	}
	if (bSpoutDirty && SpoutISM)
	{
		SpoutISM->MarkRenderStateDirty();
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
