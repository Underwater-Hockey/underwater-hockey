#include "SnorkelerWaterSpecks.h"
#include "SnorkelerWaterSpecksMath.h"
#include "OlympicPoolActor.h"
#include "PoolSnorkeler.h"
#include "SnorkelerGameMode.h"

#include "Camera/PlayerCameraManager.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"

static TAutoConsoleVariable<int32> CVarSnorkelerWaterSpecks(
	TEXT("snorkeler.WaterSpecks"), 1,
	TEXT("1: fine suspended specks drift in the water round an underwater camera. 0: none."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerWaterSpecksLog(
	TEXT("snorkeler.WaterSpecksLog"), 0,
	TEXT("1: log every 2 s how many specks are updated and what one update costs on the game thread."),
	ECVF_Default);

ASnorkelerWaterSpecks::ASnorkelerWaterSpecks()
{
	PrimaryActorTick.bCanEverTick = true;
	// After the camera manager has moved the view for this frame.
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	// The pause menu shows the pool behind it, and a paused view can still be moved (photo mode, captures).
	PrimaryActorTick.bTickEvenWhenPaused = true;

	SpeckMeshPath = FSoftObjectPath(TEXT("/Engine/BasicShapes/Cube.Cube"));
	SpeckMaterialPath = FSoftObjectPath(TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"));

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	SpeckISM = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("SpeckISM"));
	SpeckISM->SetupAttachment(Root);
	SpeckISM->SetMobility(EComponentMobility::Movable);
	SpeckISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SpeckISM->SetGenerateOverlapEvents(false);
	SpeckISM->SetCanEverAffectNavigation(false);
	SpeckISM->SetCastShadow(false);
	SpeckISM->bAffectDistanceFieldLighting = false;
	SpeckISM->bAffectDynamicIndirectLighting = false;
	SpeckISM->bVisibleInRayTracing = false;
	SpeckISM->bReceivesDecals = false;
	SpeckISM->SetVisibility(false);
}

void ASnorkelerWaterSpecks::BeginPlay()
{
	Super::BeginPlay();

	UWorld* World = GetWorld();
	if (!World || !FApp::CanEverRender())
	{
		SetActorTickEnabled(false);
		return;
	}

	bool bFoundPool = false;
	for (TActorIterator<AOlympicPoolActor> It(World); It; ++It)
	{
		WaterZ = It->GetWaterSurfaceZ();
		WaterBounds = It->GetWaterBounds();
		bFoundPool = true;
		break;
	}
	UStaticMesh* Mesh = Cast<UStaticMesh>(SpeckMeshPath.TryLoad());
	if (!bFoundPool || !Mesh)
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Specks] off: %s"), bFoundPool ? TEXT("no speck mesh") : TEXT("no pool in this level"));
		SetActorTickEnabled(false);
		return;
	}

	UMaterialInterface* Base = Cast<UMaterialInterface>(SpeckMaterialPath.TryLoad());
	if (!Base) { Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")); }
	SpeckISM->SetStaticMesh(Mesh);
	if (Base)
	{
		SpeckMID = UMaterialInstanceDynamic::Create(Base, this);
		SpeckMID->SetVectorParameterValue(TEXT("Color"), SpeckColor);
		SpeckMID->SetScalarParameterValue(TEXT("Roughness"), SpeckRoughness);
		SpeckISM->SetMaterial(0, SpeckMID);
	}

	const bool bMobile = PLATFORM_IOS || PLATFORM_ANDROID || World->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1;
	ActiveCount = FMath::Clamp(FMath::RoundToInt32(SpeckCount * (bMobile ? MobileCountScale : 1.f)), 0, 2000);
	if (ActiveCount <= 0)
	{
		SetActorTickEnabled(false);
		return;
	}

	// The instances exist from here on and are only ever moved; an instance that should not show is
	// given zero size.
	Transforms.Init(FTransform(FQuat::Identity, WaterBounds.GetCenter(), FVector::ZeroVector), ActiveCount);
	SpeckISM->AddInstances(Transforms, /*bShouldReturnIndices*/ false, /*bWorldSpace*/ true, /*bUpdateNavigation*/ false);
	bReady = true;
	UE_LOG(LogSnorkeler, Log, TEXT("[Specks] %d specks in a %.0f cm box round the camera (%s)"),
		ActiveCount, FieldSize, bMobile ? TEXT("mobile count") : TEXT("desktop count"));
}

void ASnorkelerWaterSpecks::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!bReady) { return; }

	// Only an underwater lens sees them: from the deck they would be far below one pixel.
	UWorld* World = GetWorld();
	const APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	const APlayerCameraManager* CameraManager = PC ? PC->PlayerCameraManager : nullptr;
	const FVector Camera = CameraManager ? CameraManager->GetCameraLocation() : FVector::ZeroVector;
	const bool bWanted = bSpecks && CameraManager && CVarSnorkelerWaterSpecks.GetValueOnGameThread() != 0
		&& Camera.Z < WaterZ && Camera.Z > WaterBounds.Min.Z
		&& Camera.X > WaterBounds.Min.X && Camera.X < WaterBounds.Max.X
		&& Camera.Y > WaterBounds.Min.Y && Camera.Y < WaterBounds.Max.Y;
	if (bWanted != bShown)
	{
		bShown = bWanted;
		SpeckISM->SetVisibility(bWanted);
	}
	if (!bWanted) { return; }

	const double StartSeconds = FPlatformTime::Seconds();

	SnorkelerSpecks::FField Field;
	Field.BoxSize = FMath::Max(FieldSize, 100.f);
	Field.NearFadeStart = NearFadeStart;
	Field.NearFadeEnd = FMath::Max(NearFadeEnd, NearFadeStart + 1.f);
	Field.WanderAmplitude = WanderAmplitude;
	Field.DriftSpeed = DriftSpeed;
	SnorkelerSpecks::FWater Water;
	Water.MinX = WaterBounds.Min.X; Water.MaxX = WaterBounds.Max.X;
	Water.MinY = WaterBounds.Min.Y; Water.MaxY = WaterBounds.Max.Y;
	Water.FloorZ = WaterBounds.Min.Z; Water.SurfaceZ = WaterZ;
	const SnorkelerSpecks::FVec3 Eye{ Camera.X, Camera.Y, Camera.Z };
	const double Seconds = World->GetTimeSeconds();

	for (int32 Index = 0; Index < ActiveCount; ++Index)
	{
		const SnorkelerSpecks::FSpeck Speck = SnorkelerSpecks::Evaluate(Field, Water, static_cast<std::uint32_t>(Index), Eye, Seconds);
		// A crumb, not a ball: the engine cube is 100 cm, and its three sides are 1 : 0.8 : 0.55.
		const double Side = Speck.Visibility * FMath::Lerp(static_cast<double>(SizeMin), static_cast<double>(SizeMax), Speck.Size) * 0.01;
		Transforms[Index] = FTransform(
			FQuat(FVector(Speck.SpinAxis.X, Speck.SpinAxis.Y, Speck.SpinAxis.Z), Speck.Spin),
			FVector(Speck.Position.X, Speck.Position.Y, Speck.Position.Z),
			FVector(Side, Side * 0.8, Side * 0.55));
	}
	// No MarkRenderStateDirty: that rebuilds the whole scene proxy. Each changed transform is already
	// noted by the component's instance data manager, which sends just the instance data at the end of
	// the frame (UInstancedStaticMeshComponent::SendRenderInstanceData_Concurrent).
	SpeckISM->BatchUpdateInstancesTransforms(0, Transforms, /*bWorldSpace*/ true, /*bMarkRenderStateDirty*/ false, /*bTeleport*/ true);

	if (CVarSnorkelerWaterSpecksLog.GetValueOnGameThread() != 0)
	{
		StatSeconds += FPlatformTime::Seconds() - StartSeconds;
		++StatUpdates;
		if (Seconds >= StatNextLog)
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[Specks] %d specks, %.1f microseconds per update over %d updates"),
				ActiveCount, StatSeconds * 1.0e6 / StatUpdates, StatUpdates);
			StatSeconds = 0.0;
			StatUpdates = 0;
			StatNextLog = Seconds + 2.0;
		}
	}
}

bool USnorkelerWaterSpecksSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer) || !FApp::CanEverRender()) { return false; }
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
}

void USnorkelerWaterSpecksSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	// The match only: the Ref Desk draws no world.
	if (!FApp::CanEverRender() || !Cast<ASnorkelerGameMode>(InWorld.GetAuthGameMode())) { return; }

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	InWorld.SpawnActor<ASnorkelerWaterSpecks>(ASnorkelerWaterSpecks::StaticClass(), FTransform::Identity, Params);
}
