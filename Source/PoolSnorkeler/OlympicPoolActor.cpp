#include "OlympicPoolActor.h"
#include "UwhLaneFloatMesh.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogOlympicPool, Log, All);

namespace
{
	const FLinearColor RopeRed   (0.85f, 0.05f, 0.03f);
	const FLinearColor RopeBlue  (0.03f, 0.18f, 0.75f);
	const FLinearColor RopeYellow(0.95f, 0.78f, 0.05f);
	const FLinearColor RopeGreen (0.05f, 0.55f, 0.12f);
	const FLinearColor RopeDark  (0.03f, 0.03f, 0.03f);
	const FLinearColor White     (0.92f, 0.92f, 0.92f);
	const FLinearColor BlockGrey (0.80f, 0.81f, 0.84f);
	const FLinearColor PadYellow (0.90f, 0.72f, 0.06f);
}

AOlympicPoolActor::AOlympicPoolActor()
{
	PrimaryActorTick.bCanEverTick = false;

	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Static);
	SetRootComponent(Root);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MatFinder(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	CubeMesh = CubeFinder.Object;
	CylinderMesh = CylFinder.Object;
	SphereMesh = SphereFinder.Object;
	FallbackMaterial = MatFinder.Object;

	DepthProfile.Add({ 0.f, 300.f });
	DepthProfile.Add({ 5000.f, 300.f });

	auto Soft = [](const TCHAR* Path) { return TSoftObjectPtr<UMaterialInterface>(FSoftObjectPath(Path)); };
	TileMaterial    = Soft(TEXT("/Game/Pool/Materials/M_PoolTile.M_PoolTile"));
	DeckMaterial    = Soft(TEXT("/Game/Pool/Materials/M_Deck.M_Deck"));
	PlasticMaterial = Soft(TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"));
	MetalMaterial   = Soft(TEXT("/Game/Pool/Materials/M_Metal.M_Metal"));
	GrateMaterial   = Soft(TEXT("/Game/Pool/Materials/M_Grate.M_Grate"));
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------
float AOlympicPoolActor::GetDepthAtX(float X) const
{
	if (DepthProfile.Num() == 0) { return 300.f; }
	if (DepthProfile.Num() == 1 || X <= DepthProfile[0].X) { return DepthProfile[0].Depth; }
	for (int32 i = 1; i < DepthProfile.Num(); ++i)
	{
		const FPoolDepthKey& A = DepthProfile[i - 1];
		const FPoolDepthKey& B = DepthProfile[i];
		if (X <= B.X)
		{
			const float T = (B.X > A.X) ? (X - A.X) / (B.X - A.X) : 0.f;
			return FMath::Lerp(A.Depth, B.Depth, T);
		}
	}
	return DepthProfile.Last().Depth;
}

float AOlympicPoolActor::GetMaxDepth() const
{
	float D = 200.f;
	for (const FPoolDepthKey& K : DepthProfile) { D = FMath::Max(D, K.Depth); }
	return D;
}

FBox AOlympicPoolActor::GetWaterBounds() const
{
	const FBox Local(FVector(0.f, 0.f, -GetMaxDepth()), FVector(PoolLength, PoolWidth, GetWaterSurfaceZ()));
	return Local.TransformBy(GetActorTransform());
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
void AOlympicPoolActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	Rebuild();
}

void AOlympicPoolActor::BeginPlay()
{
	Super::BeginPlay();
	if (BuiltComponents.Num() == 0) { BuildAll(); }
}

void AOlympicPoolActor::Rebuild()
{
	ClearBuilt();
	BuildAll();
}

void AOlympicPoolActor::ApplyPoolLayout(const FBox& WorldPoolBox, int32 InLaneCount, float InLaneSideMargin,
	const FVector2D& InOuterDeckMin, const FVector2D& InOuterDeckMax, bool bMatchOuterDeck)
{
	const float NewL = FMath::Max(100.f, static_cast<float>(WorldPoolBox.Max.X - WorldPoolBox.Min.X));
	const float NewW = FMath::Max(100.f, static_cast<float>(WorldPoolBox.Max.Y - WorldPoolBox.Min.Y));
	const float NewDepth = FMath::Max(100.f, static_cast<float>(-WorldPoolBox.Min.Z));
	const FVector TargetLoc(WorldPoolBox.Min.X, WorldPoolBox.Min.Y, 0.0);

	const bool bSame = FMath::IsNearlyEqual(PoolLength, NewL, 0.5f)
		&& FMath::IsNearlyEqual(PoolWidth, NewW, 0.5f)
		&& LaneCount == FMath::Max(1, InLaneCount)
		&& FMath::IsNearlyEqual(LaneSideMargin, FMath::Max(0.f, InLaneSideMargin), 0.5f)
		&& bUseOuterDeckBounds == bMatchOuterDeck
		&& GetActorLocation().Equals(TargetLoc, 0.5);
	if (bSame && BuiltComponents.Num() > 0) { return; }

	if (RootComponent && RootComponent->Mobility != EComponentMobility::Movable)
	{
		RootComponent->SetMobility(EComponentMobility::Movable);
	}
	ClearBuilt();
	SetActorLocation(TargetLoc);
	PoolLength = NewL;
	PoolWidth = NewW;
	LaneRopeGapMinX = FMath::Clamp(1250.f - static_cast<float>(WorldPoolBox.Min.X), 0.f, PoolLength);
	LaneRopeGapMaxX = FMath::Clamp(3750.f - static_cast<float>(WorldPoolBox.Min.X), 0.f, PoolLength);
	LaneCount = FMath::Max(1, InLaneCount);
	LaneSideMargin = FMath::Max(0.f, InLaneSideMargin);
	WaterLevelBelowDeck = FMath::Max(0.f, static_cast<float>(-WorldPoolBox.Max.Z));
	DepthProfile.Reset();
	DepthProfile.Add({ 0.f, NewDepth });
	DepthProfile.Add({ PoolLength, NewDepth });
	bUseOuterDeckBounds = bMatchOuterDeck;
	OuterDeckMinWorld = InOuterDeckMin;
	OuterDeckMaxWorld = InOuterDeckMax;
	BuildAll();
}

void AOlympicPoolActor::ClearBuilt()
{
	for (UInstancedStaticMeshComponent* C : BuiltComponents)
	{
		if (IsValid(C)) { C->DestroyComponent(); }
	}
	BuiltComponents.Empty();
	BuiltMaterials.Empty();
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
UMaterialInterface* AOlympicPoolActor::LoadOrFallback(const TSoftObjectPtr<UMaterialInterface>& Soft) const
{
	UMaterialInterface* M = Soft.IsNull() ? nullptr : Soft.LoadSynchronous();
	return M ? M : FallbackMaterial.Get();
}

UMaterialInterface* AOlympicPoolActor::Tinted(UMaterialInterface* Base, const FLinearColor& Tint, const TCHAR* ParamName)
{
	if (!Base) { return nullptr; }
	UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(Base, this);
	MID->SetVectorParameterValue(FName(ParamName), Tint);
	if (FCString::Strcmp(ParamName, TEXT("Color")) != 0) { MID->SetVectorParameterValue(TEXT("Color"), Tint); }
	BuiltMaterials.Add(MID);
	return MID;
}

UInstancedStaticMeshComponent* AOlympicPoolActor::MakeISM(const TCHAR* Name, UStaticMesh* Mesh, UMaterialInterface* Material, bool bCollision)
{
	const FName UniqueName = MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(Name));
	UInstancedStaticMeshComponent* C = NewObject<UInstancedStaticMeshComponent>(this, UniqueName, RF_Transient);
	C->CreationMethod = EComponentCreationMethod::UserConstructionScript;
	C->SetMobility(RootComponent ? RootComponent->Mobility.GetValue() : EComponentMobility::Static);
	C->SetStaticMesh(Mesh);
	if (Material) { C->SetMaterial(0, Material); }
	if (bCollision)
	{
		C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		C->SetCollisionProfileName(TEXT("BlockAll"));
	}
	else
	{
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	C->SetCanEverAffectNavigation(false);
	C->SetupAttachment(RootComponent);
	C->RegisterComponent();
	BuiltComponents.Add(C);
	return C;
}

void AOlympicPoolActor::AddBox(UInstancedStaticMeshComponent* ISM, const FVector& Centre, const FVector& Size, const FRotator& Rot)
{
	if (!ISM) { return; }
	ISM->AddInstance(FTransform(Rot, Centre, Size / 100.f));
}

void AOlympicPoolActor::AddCylinder(UInstancedStaticMeshComponent* ISM, const FVector& Start, const FVector& End, float Diameter)
{
	if (!ISM) { return; }
	const FVector Dir = End - Start;
	const float Len = Dir.Size();
	if (Len < UE_KINDA_SMALL_NUMBER) { return; }
	const FQuat Rot = FRotationMatrix::MakeFromZ(Dir / Len).ToQuat();
	ISM->AddInstance(FTransform(Rot, (Start + End) * 0.5f, FVector(Diameter / 100.f, Diameter / 100.f, Len / 100.f)));
}

void AOlympicPoolActor::AddSphere(UInstancedStaticMeshComponent* ISM, const FVector& Centre, float Diameter)
{
	if (!ISM) { return; }
	ISM->AddInstance(FTransform(FQuat::Identity, Centre, FVector(Diameter / 100.f)));
}

// ---------------------------------------------------------------------------
// Build
// ---------------------------------------------------------------------------
void AOlympicPoolActor::BuildAll()
{
	if (!CubeMesh || !CylinderMesh) { UE_LOG(LogOlympicPool, Error, TEXT("Engine basic shapes missing.")); return; }
	if (DepthProfile.Num() == 0) { DepthProfile.Add({ 0.f, 300.f }); }
	DepthProfile.Sort([](const FPoolDepthKey& A, const FPoolDepthKey& B) { return A.X < B.X; });

	UMaterialInterface* TileBase = LoadOrFallback(TileMaterial);
	UMaterialInterface* Tile     = Tinted(TileBase, TileTint);
	UMaterialInterface* Dark     = Tinted(TileBase, LaneLineTint);
	UMaterialInterface* Coping   = Tinted(TileBase, CopingTint);
	UMaterialInterface* Deck     = LoadOrFallback(DeckMaterial);
	UMaterialInterface* Plastic  = LoadOrFallback(PlasticMaterial);
	UMaterialInterface* Metal    = LoadOrFallback(MetalMaterial);
	UMaterialInterface* Grate    = LoadOrFallback(GrateMaterial);

	BuildShell(Tile, Coping, Deck, Grate);
	if (bLaneMarkings)     BuildLaneMarkings(Dark);
	if (bLaneRopes)        BuildLaneRopes(Plastic, Metal);
	if (bStartingBlocks)   BuildStartingBlocks(Plastic, Metal);
	if (bBackstrokeFlags)  BuildBackstrokeFlags(Plastic, Metal);
	if (bTouchpads)        BuildTouchpads(Plastic);
	if (bLadders)          BuildLadders(Metal);

	int32 Instances = 0;
	for (const UInstancedStaticMeshComponent* C : BuiltComponents) { Instances += C ? C->GetInstanceCount() : 0; }
	UE_LOG(LogOlympicPool, Log, TEXT("Olympic pool built: %d components, %d instances, %.0fx%.0f cm, max depth %.0f cm"),
		BuiltComponents.Num(), Instances, PoolLength, PoolWidth, GetMaxDepth());
}

void AOlympicPoolActor::BuildShell(UMaterialInterface* Tile, UMaterialInterface* Coping, UMaterialInterface* Deck, UMaterialInterface* Grate)
{
	const float L = PoolLength, W = PoolWidth, T = WallThickness;
	const float D = GetMaxDepth();
	const float WallH = D + 60.f;
	const float GrateW = 25.f;
	const float Lip = 4.f;

	UInstancedStaticMeshComponent* TileISM   = MakeISM(TEXT("Tile"), CubeMesh, Tile, true);
	UInstancedStaticMeshComponent* CopingISM = MakeISM(TEXT("Coping"), CubeMesh, Coping, true);
	UInstancedStaticMeshComponent* DeckISM   = MakeISM(TEXT("Deck"), CubeMesh, Deck, true);
	UInstancedStaticMeshComponent* GrateISM  = MakeISM(TEXT("Grate"), CubeMesh, Grate, true);

	// Floor: one slab per profile segment, 50 cm thick, top face through the profile line.
	TArray<FPoolDepthKey> Keys = DepthProfile;
	if (Keys[0].X > 0.f)       { Keys.Insert({ 0.f, Keys[0].Depth }, 0); }
	if (Keys.Last().X < L)     { Keys.Add({ L, Keys.Last().Depth }); }
	if (Keys.Num() == 1)       { Keys.Add({ L, Keys[0].Depth }); }
	for (int32 i = 1; i < Keys.Num(); ++i)
	{
		const float X0 = Keys[i - 1].X, X1 = FMath::Min(Keys[i].X, L);
		if (X1 <= X0) continue;
		const float Z0 = -Keys[i - 1].Depth, Z1 = -Keys[i].Depth;
		const float DX = X1 - X0, DZ = Z1 - Z0;
		const float Len = FMath::Sqrt(DX * DX + DZ * DZ);
		const FRotator Rot(FMath::RadiansToDegrees(FMath::Atan2(DZ, DX)), 0.f, 0.f);
		const FVector LocalUp = Rot.RotateVector(FVector::UpVector);
		const FVector Mid((X0 + X1) * 0.5f, W * 0.5f, (Z0 + Z1) * 0.5f);
		AddBox(TileISM, Mid - LocalUp * 25.f, FVector(Len + 2.f, W + 2.f * T + 2.f, 50.f), Rot);
	}

	// Walls (tile on every face, coping lip on top).
	AddBox(TileISM, FVector(-T * 0.5f, W * 0.5f, -WallH * 0.5f),     FVector(T, W + 2.f * T, WallH));
	AddBox(TileISM, FVector(L + T * 0.5f, W * 0.5f, -WallH * 0.5f),  FVector(T, W + 2.f * T, WallH));
	AddBox(TileISM, FVector(L * 0.5f, -T * 0.5f, -WallH * 0.5f),     FVector(L, T, WallH));
	AddBox(TileISM, FVector(L * 0.5f, W + T * 0.5f, -WallH * 0.5f),  FVector(L, T, WallH));

	AddBox(CopingISM, FVector(-T * 0.5f, W * 0.5f, Lip * 0.5f),      FVector(T + 8.f, W + 2.f * T + 8.f, Lip));
	AddBox(CopingISM, FVector(L + T * 0.5f, W * 0.5f, Lip * 0.5f),   FVector(T + 8.f, W + 2.f * T + 8.f, Lip));
	AddBox(CopingISM, FVector(L * 0.5f, -T * 0.5f, Lip * 0.5f),      FVector(L - 8.f, T + 8.f, Lip));
	AddBox(CopingISM, FVector(L * 0.5f, W + T * 0.5f, Lip * 0.5f),   FVector(L - 8.f, T + 8.f, Lip));

	// Overflow gutter grates just outside the coping, flush-ish with the deck.
	const float GIn = T + 4.f;                    // inner edge of the grate, from the water edge
	const float GOut = GIn + GrateW;              // outer edge
	const float GThick = DeckThickness + 1.f;
	if (bGutterGrates)
	{
		AddBox(GrateISM, FVector(-GIn - GrateW * 0.5f, W * 0.5f, 0.5f - GThick * 0.5f),     FVector(GrateW, W + 2.f * GOut, GThick));
		AddBox(GrateISM, FVector(L + GIn + GrateW * 0.5f, W * 0.5f, 0.5f - GThick * 0.5f),  FVector(GrateW, W + 2.f * GOut, GThick));
		AddBox(GrateISM, FVector(L * 0.5f, -GIn - GrateW * 0.5f, 0.5f - GThick * 0.5f),     FVector(L + 2.f * GIn, GrateW, GThick));
		AddBox(GrateISM, FVector(L * 0.5f, W + GIn + GrateW * 0.5f, 0.5f - GThick * 0.5f),  FVector(L + 2.f * GIn, GrateW, GThick));
	}

	// Deck ring (extends to the level outer deck cutout when bUseOuterDeckBounds is set).
	const float DeckIn = GOut;
	const float Zc = -DeckThickness * 0.5f;
	if (bUseOuterDeckBounds)
	{
		const FVector Origin = GetActorLocation();
		const float MinX = FMath::Min(-DeckIn - 10.f, OuterDeckMinWorld.X - static_cast<float>(Origin.X));
		const float MaxX = FMath::Max(L + DeckIn + 10.f, OuterDeckMaxWorld.X - static_cast<float>(Origin.X));
		const float MinY = FMath::Min(-DeckIn - 10.f, OuterDeckMinWorld.Y - static_cast<float>(Origin.Y));
		const float MaxY = FMath::Max(W + DeckIn + 10.f, OuterDeckMaxWorld.Y - static_cast<float>(Origin.Y));
		const float SpanW = (-DeckIn) - MinX;
		const float SpanE = MaxX - (L + DeckIn);
		const float SpanS = (-DeckIn) - MinY;
		const float SpanN = MaxY - (W + DeckIn);
		AddBox(DeckISM, FVector(MinX + SpanW * 0.5f, 0.5f * (MinY + MaxY), Zc),      FVector(SpanW, MaxY - MinY, DeckThickness));
		AddBox(DeckISM, FVector(L + DeckIn + SpanE * 0.5f, 0.5f * (MinY + MaxY), Zc), FVector(SpanE, MaxY - MinY, DeckThickness));
		AddBox(DeckISM, FVector(L * 0.5f, MinY + SpanS * 0.5f, Zc),                   FVector(L + 2.f * DeckIn, SpanS, DeckThickness));
		AddBox(DeckISM, FVector(L * 0.5f, W + DeckIn + SpanN * 0.5f, Zc),             FVector(L + 2.f * DeckIn, SpanN, DeckThickness));
	}
	else
	{
		const float DeckOut = T + DeckWidth;
		const float DeckSpan = DeckOut - DeckIn;
		AddBox(DeckISM, FVector(-DeckIn - DeckSpan * 0.5f, W * 0.5f, Zc),     FVector(DeckSpan, W + 2.f * DeckOut, DeckThickness));
		AddBox(DeckISM, FVector(L + DeckIn + DeckSpan * 0.5f, W * 0.5f, Zc),  FVector(DeckSpan, W + 2.f * DeckOut, DeckThickness));
		AddBox(DeckISM, FVector(L * 0.5f, -DeckIn - DeckSpan * 0.5f, Zc),     FVector(L + 2.f * DeckIn, DeckSpan, DeckThickness));
		AddBox(DeckISM, FVector(L * 0.5f, W + DeckIn + DeckSpan * 0.5f, Zc),  FVector(L + 2.f * DeckIn, DeckSpan, DeckThickness));
	}
}

void AOlympicPoolActor::BuildLaneMarkings(UMaterialInterface* Dark)
{
	const float L = PoolLength, W = PoolWidth;
	const float LineW = 25.f, Proud = 1.2f;
	const float EndGap = 200.f;                   // FR 2.9: lines stop 2.0 m from the end walls
	const float WaterZ = GetWaterSurfaceZ();
	UInstancedStaticMeshComponent* ISM = MakeISM(TEXT("LaneMarkings"), CubeMesh, Dark, false);

	TArray<FPoolDepthKey> Keys = DepthProfile;
	if (Keys[0].X > 0.f)   { Keys.Insert({ 0.f, Keys[0].Depth }, 0); }
	if (Keys.Last().X < L) { Keys.Add({ L, Keys.Last().Depth }); }
	if (Keys.Num() == 1)   { Keys.Add({ L, Keys[0].Depth }); }

	auto FloorFrame = [&](float X, FVector& OutPos, FRotator& OutRot, FVector& OutUp)
	{
		OutPos = FVector(X, 0.f, -GetDepthAtX(X));
		OutRot = FRotator::ZeroRotator;
		for (int32 i = 1; i < Keys.Num(); ++i)
		{
			if (X <= Keys[i].X)
			{
				const float DX = Keys[i].X - Keys[i - 1].X;
				const float DZ = -Keys[i].Depth + Keys[i - 1].Depth;
				OutRot = FRotator(FMath::RadiansToDegrees(FMath::Atan2(DZ, FMath::Max(DX, 1.f))), 0.f, 0.f);
				break;
			}
		}
		OutUp = OutRot.RotateVector(FVector::UpVector);
	};

	for (int32 Lane = 0; Lane < LaneCount; ++Lane)
	{
		const float Yc = GetLaneCentreY(Lane);

		// Centre line, following the floor profile segment by segment.
		for (int32 i = 1; i < Keys.Num(); ++i)
		{
			const float X0 = FMath::Max(Keys[i - 1].X, EndGap);
			const float X1 = FMath::Min(Keys[i].X, L - EndGap);
			if (X1 <= X0) continue;
			FVector P0, P1, Up; FRotator Rot;
			FloorFrame(X0, P0, Rot, Up);
			FloorFrame(X1, P1, Rot, Up);
			const float Len = FVector::Dist(FVector(X0, 0, P0.Z), FVector(X1, 0, P1.Z));
			const FVector Mid((X0 + X1) * 0.5f, Yc, (P0.Z + P1.Z) * 0.5f);
			AddBox(ISM, Mid + Up * (Proud * 0.5f), FVector(Len, LineW, Proud), Rot);
		}
		// T ends: 1.0 m cross line, 25 cm wide, at each end of the centre line.
		for (float Xt : { EndGap + LineW * 0.5f, L - EndGap - LineW * 0.5f })
		{
			FVector P, Up; FRotator Rot;
			FloorFrame(Xt, P, Rot, Up);
			AddBox(ISM, FVector(Xt, Yc, P.Z) + Up * (Proud * 0.5f), FVector(LineW, 100.f, Proud), Rot);
		}
		// Wall targets: 25 cm stripe floor-to-coping plus a 50 cm cross bar 30 cm below the surface.
		const float D0 = GetDepthAtX(0.f), D1 = GetDepthAtX(L);
		AddBox(ISM, FVector(Proud * 0.5f, Yc, -D0 * 0.5f),          FVector(Proud, LineW, D0));
		AddBox(ISM, FVector(Proud * 0.5f, Yc, WaterZ - 30.f),       FVector(Proud, 50.f, LineW));
		AddBox(ISM, FVector(L - Proud * 0.5f, Yc, -D1 * 0.5f),      FVector(Proud, LineW, D1));
		AddBox(ISM, FVector(L - Proud * 0.5f, Yc, WaterZ - 30.f),   FVector(Proud, 50.f, LineW));
	}
}

void AOlympicPoolActor::BuildLaneRopes(UMaterialInterface* Plastic, UMaterialInterface* Metal)
{
	const float L = PoolLength;
	const float WaterZ = GetWaterSurfaceZ();
	const float FD = FMath::Max(LaneRopeFloatDiameter, 4.f);
	const float FL = FMath::Clamp(LaneRopeFloatLength, 4.f, 20.f);
	const float LaneW = GetLaneWidth();

	// Procedural ribbed wave-quelling float (368 tris LOD 0, 28 tris LOD 1), with the engine cylinder as fallback.
	UStaticMesh* FloatMesh = UwhLaneFloatMesh::Get();
	if (!FloatMesh) { FloatMesh = CylinderMesh; }

	UInstancedStaticMeshComponent* Red    = MakeISM(TEXT("FloatsRed"),    FloatMesh, Colored(Plastic, RopeRed), false);
	UInstancedStaticMeshComponent* Blue   = MakeISM(TEXT("FloatsBlue"),   FloatMesh, Colored(Plastic, RopeBlue), false);
	UInstancedStaticMeshComponent* Yellow = MakeISM(TEXT("FloatsYellow"), FloatMesh, Colored(Plastic, RopeYellow), false);
	UInstancedStaticMeshComponent* Green  = MakeISM(TEXT("FloatsGreen"),  FloatMesh, Colored(Plastic, RopeGreen), false);
	UInstancedStaticMeshComponent* DarkF  = MakeISM(TEXT("FloatsDark"),   FloatMesh, Colored(Plastic, RopeDark), false);
	UInstancedStaticMeshComponent* Cable  = MakeISM(TEXT("RopeCable"),    CylinderMesh, Metal, false);
	UInstancedStaticMeshComponent* Hooks  = MakeISM(TEXT("RopeHooks"),    CylinderMesh, Metal, false);

	const int32 Ropes = LaneCount - 1;
	const int32 FloatsPerRope = FMath::FloorToInt(L / FL);
	const float FloatZ = WaterZ;                  // floats sit half in the water

	// Clear water over the underwater-hockey court: skip every float and split the cable so no
	// rope crosses X in [LaneRopeGapMinX, LaneRopeGapMaxX]. A real UWH pitch has the ropes pulled.
	const float GapMin = FMath::Clamp(LaneRopeGapMinX, 0.f, L);
	const float GapMax = FMath::Clamp(LaneRopeGapMaxX, 0.f, L);
	const bool bRopeGap = GapMax > GapMin;

	const FQuat CableAxisRot = FRotationMatrix::MakeFromZ(FVector::ForwardVector).ToQuat();

	for (int32 K = 1; K <= Ropes; ++K)
	{
		const float Y = LaneSideMargin + K * LaneW;
		// World Aquatics FR 2.6 colours: green next to the outer lanes, blue, yellow across the centre.
		UInstancedStaticMeshComponent* LaneColour = Blue;
		const int32 FromEdge = FMath::Min(K, Ropes + 1 - K);   // 1 = outermost rope
		if (FromEdge == 1) LaneColour = Green;
		else if (FromEdge >= 4 && Ropes >= 7) LaneColour = Yellow;

		if (bRopeGap)
		{
			if (GapMin > 0.f) { AddCylinder(Cable, FVector(0.f, Y, FloatZ), FVector(GapMin, Y, FloatZ), 1.4f); }
			if (GapMax < L)   { AddCylinder(Cable, FVector(GapMax, Y, FloatZ), FVector(L, Y, FloatZ), 1.4f); }
		}
		else
		{
			AddCylinder(Cable, FVector(0.f, Y, FloatZ), FVector(L, Y, FloatZ), 1.4f);
		}
		AddCylinder(Hooks, FVector(-4.f, Y, WaterZ + 3.f), FVector(10.f, Y, WaterZ + 3.f), 3.f);
		AddCylinder(Hooks, FVector(L - 10.f, Y, WaterZ + 3.f), FVector(L + 4.f, Y, WaterZ + 3.f), 3.f);

		for (int32 i = 0; i < FloatsPerRope; ++i)
		{
			const float X0 = i * FL, X1 = X0 + FL * 0.98f;
			const float Xc = 0.5f * (X0 + X1);
			if (bRopeGap && X1 > GapMin && X0 < GapMax) { continue; }   // over the court: no rope
			UInstancedStaticMeshComponent* Target = LaneColour;
			if (Xc < 500.f || Xc > L - 500.f)                      Target = Red;    // 5 m red at each end
			else if (FMath::Abs(Xc - 1500.f) < FL || FMath::Abs(Xc - (L - 1500.f)) < FL) Target = DarkF; // 15 m marks
			else if (FMath::Abs(Xc - L * 0.5f) < FL)               Target = DarkF;  // 25 m mid mark
			// Fixed-seed rotation about the cable so consecutive floats do not look stamped.
			FRandomStream RollRng(17001 + K * 1009 + i * 37);
			const float RollRad = RollRng.FRandRange(0.f, 2.f * PI);
			const FQuat FloatRot = CableAxisRot * FQuat(FVector::UpVector, RollRad);
			Target->AddInstance(FTransform(FloatRot, FVector(Xc, Y, FloatZ), FVector(FD / 100.f, FD / 100.f, (X1 - X0) / 100.f)));
		}
	}
}

void AOlympicPoolActor::BuildStartingBlocks(UMaterialInterface* Plastic, UMaterialInterface* Metal)
{
	const float L = PoolLength;
	const float WaterZ = GetWaterSurfaceZ();
	UInstancedStaticMeshComponent* Body  = MakeISM(TEXT("BlockBody"),  CubeMesh,     Colored(Plastic, BlockGrey), true);
	UInstancedStaticMeshComponent* Plate = MakeISM(TEXT("BlockPlate"), CubeMesh,     Colored(Plastic, White), true);
	UInstancedStaticMeshComponent* Bars  = MakeISM(TEXT("BlockBars"),  CylinderMesh, Metal, false);

	const float PedestalH = 55.f;                 // + 4 cm coping = 59 above deck = 69 cm above water (FR 2.7: 0.5-0.75 m)
	const float Lip = 4.f;

	for (int32 Lane = 0; Lane < LaneCount; ++Lane)
	{
		const float Yc = GetLaneCentreY(Lane);
		for (int32 End = 0; End < (bStartingBlocksBothEnds ? 2 : 1); ++End)
		{
			const float Sign = (End == 0) ? 1.f : -1.f;
			const float Xb = (End == 0) ? -30.f : L + 30.f;
			AddBox(Body, FVector(Xb, Yc, Lip + PedestalH * 0.5f), FVector(50.f, 50.f, PedestalH));
			AddBox(Plate, FVector(Xb + Sign * 3.f, Yc, Lip + PedestalH + 2.f), FVector(64.f, 62.f, 4.f), FRotator(-8.f * Sign, 0.f, 0.f));
			// Foot wedge (angled rear footrest)
			AddBox(Body, FVector(Xb - Sign * 12.f, Yc, Lip + PedestalH + 9.f), FVector(16.f, 40.f, 10.f), FRotator(-25.f * Sign, 0.f, 0.f));
			// Backstroke grip bar just below the block over the water
			const float Xbar = (End == 0) ? 2.f : L - 2.f;
			AddCylinder(Bars, FVector(Xbar, Yc - 20.f, WaterZ + 38.f), FVector(Xbar, Yc + 20.f, WaterZ + 38.f), 3.2f);
			AddCylinder(Bars, FVector((End == 0) ? 0.f : L, Yc - 20.f, WaterZ + 38.f), FVector(Xbar, Yc - 20.f, WaterZ + 38.f), 2.4f);
			AddCylinder(Bars, FVector((End == 0) ? 0.f : L, Yc + 20.f, WaterZ + 38.f), FVector(Xbar, Yc + 20.f, WaterZ + 38.f), 2.4f);
		}
	}
}

void AOlympicPoolActor::BuildBackstrokeFlags(UMaterialInterface* Plastic, UMaterialInterface* Metal)
{
	const float L = PoolLength, W = PoolWidth, T = WallThickness;
	const float WaterZ = GetWaterSurfaceZ();
	const float RopeZ = WaterZ + 180.f;           // FR 2.10: 1.8 m above the water, 5 m from each end wall
	const float PostY0 = -T - 4.f - 25.f - 45.f;  // on the deck beyond the gutter
	const float PostY1 = W - PostY0;

	UInstancedStaticMeshComponent* Posts = MakeISM(TEXT("FlagPosts"), CylinderMesh, Metal, true);
	UInstancedStaticMeshComponent* Rope  = MakeISM(TEXT("FlagRope"),  CylinderMesh, Metal, false);
	UInstancedStaticMeshComponent* FlagA = MakeISM(TEXT("FlagsRed"),   CubeMesh, Colored(Plastic, RopeRed), false);
	UInstancedStaticMeshComponent* FlagB = MakeISM(TEXT("FlagsWhite"), CubeMesh, Colored(Plastic, White), false);
	UInstancedStaticMeshComponent* FlagC = MakeISM(TEXT("FlagsBlue"),  CubeMesh, Colored(Plastic, RopeBlue), false);
	UInstancedStaticMeshComponent* Flags[3] = { FlagA, FlagB, FlagC };

	for (float X : { 500.f, L - 500.f })
	{
		AddCylinder(Posts, FVector(X, PostY0, 0.f), FVector(X, PostY0, RopeZ + 6.f), 6.f);
		AddCylinder(Posts, FVector(X, PostY1, 0.f), FVector(X, PostY1, RopeZ + 6.f), 6.f);
		AddCylinder(Rope, FVector(X, PostY0, RopeZ), FVector(X, PostY1, RopeZ), 1.f);
		int32 i = 0;
		for (float Y = 12.5f; Y < W; Y += 25.f, ++i)
		{
			// Pennant approximated by a tapered stack of two thin slabs.
			AddBox(Flags[i % 3], FVector(X, Y, RopeZ - 12.f), FVector(20.f, 0.6f, 24.f));
			AddBox(Flags[i % 3], FVector(X, Y, RopeZ - 31.f), FVector(10.f, 0.6f, 16.f));
		}
	}
}

void AOlympicPoolActor::BuildTouchpads(UMaterialInterface* Plastic)
{
	const float L = PoolLength;
	const float WaterZ = GetWaterSurfaceZ();
	UInstancedStaticMeshComponent* Pads = MakeISM(TEXT("Touchpads"), CubeMesh, Colored(Plastic, PadYellow), true);
	UInstancedStaticMeshComponent* Trim = MakeISM(TEXT("TouchpadTrim"), CubeMesh, Colored(Plastic, RopeDark), false);
	const float PadW = FMath::Min(240.f, GetLaneWidth() - 10.f), PadH = 90.f, PadT = 1.6f;
	for (int32 Lane = 0; Lane < LaneCount; ++Lane)
	{
		const float Yc = GetLaneCentreY(Lane);
		const float Zc = WaterZ + 30.f - PadH * 0.5f;
		AddBox(Pads, FVector(PadT * 0.5f, Yc, Zc), FVector(PadT, PadW, PadH));
		AddBox(Trim, FVector(PadT + 0.2f, Yc, WaterZ + 30.f - 4.f), FVector(0.4f, PadW, 8.f));
		AddBox(Pads, FVector(L - PadT * 0.5f, Yc, Zc), FVector(PadT, PadW, PadH));
		AddBox(Trim, FVector(L - PadT - 0.2f, Yc, WaterZ + 30.f - 4.f), FVector(0.4f, PadW, 8.f));
	}
}

void AOlympicPoolActor::BuildLadders(UMaterialInterface* Metal)
{
	const float L = PoolLength, W = PoolWidth;
	UInstancedStaticMeshComponent* Rails = MakeISM(TEXT("LadderRails"), CylinderMesh, Metal, true);
	UInstancedStaticMeshComponent* Rungs = MakeISM(TEXT("LadderRungs"), CylinderMesh, Metal, true);

	const float RailD = 4.2f, RungD = 3.2f, HalfSpan = 24.f;
	const float LadderX = (L < 3500.f) ? 350.f : 1000.f;
	for (float X : { LadderX, L - LadderX })
	{
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const float Sign = (Side == 0) ? 1.f : -1.f;
			const float YIn = (Side == 0) ? 7.f : W - 7.f;          // just off the wall face, inside the pool
			const float YOut = YIn - Sign * 62.f;                    // over the deck
			for (float Dx : { -HalfSpan, HalfSpan })
			{
				const float Xr = X + Dx;
				AddCylinder(Rails, FVector(Xr, YIn, -175.f), FVector(Xr, YIn, 95.f), RailD);
				AddCylinder(Rails, FVector(Xr, YIn, 95.f), FVector(Xr, YOut, 95.f), RailD);
				AddCylinder(Rails, FVector(Xr, YOut, 95.f), FVector(Xr, YOut, 0.f), RailD);
			}
			for (float Z = -160.f; Z <= -20.f; Z += 28.f)
			{
				AddCylinder(Rungs, FVector(X - HalfSpan, YIn, Z), FVector(X + HalfSpan, YIn, Z), RungD);
			}
		}
	}
}
