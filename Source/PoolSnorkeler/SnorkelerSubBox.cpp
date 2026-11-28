// Underwater Hockey - substitution box marker. See SnorkelerSubBox.h and docs/substitutions.md.
//
// NOTE on unity builds: every file-local helper carries a "SnkSubBox" prefix, because UBT merges the
// module's anonymous namespaces into one translation unit.

#include "SnorkelerSubBox.h"
#include "PoolSnorkeler.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	/** Rope cross-section and floor-line size (cm). */
	constexpr float SnkSubBoxRopeThickness = 5.f;
	constexpr float SnkSubBoxFloorLineWidth = 5.f;
	constexpr float SnkSubBoxFloatDiameter = 12.f;
	constexpr float SnkSubBoxBuoyDiameter = 26.f;
	/** Sign board: 200 x 4 x 50, its bottom 20 cm above the water, on two posts. */
	constexpr float SnkSubBoxBoardWidth = 200.f;
	constexpr float SnkSubBoxBoardDepth = 4.f;
	constexpr float SnkSubBoxBoardHeight = 50.f;
	constexpr float SnkSubBoxBoardLift = 20.f;
	constexpr float SnkSubBoxPostSize = 6.f;
	constexpr float SnkSubBoxTextSize = 30.f;

	UInstancedStaticMeshComponent* SnkSubBoxMakeParts(AActor* Owner, USceneComponent* Parent, const TCHAR* Name, UStaticMesh* Mesh)
	{
		UInstancedStaticMeshComponent* C = Owner->CreateDefaultSubobject<UInstancedStaticMeshComponent>(Name);
		C->SetupAttachment(Parent);
		if (Mesh) { C->SetStaticMesh(Mesh); }
		C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		C->SetCanEverAffectNavigation(false);
		C->SetCastShadow(false);
		return C;
	}

	/** An instance by centre and full size (the engine cube and sphere are 100 cm). */
	void SnkSubBoxAdd(UInstancedStaticMeshComponent* ISM, const FVector& Centre, const FVector& Size)
	{
		if (ISM) { ISM->AddInstance(FTransform(FQuat::Identity, Centre, Size / 100.0), /*bWorldSpace=*/true); }
	}

	void SnkSubBoxTint(UPrimitiveComponent* Part, const FLinearColor& Color)
	{
		if (!Part) { return; }
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr,
			TEXT("/Game/Pool/Materials/M_Plastic.M_Plastic"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Base)
		{
			Base = LoadObject<UMaterialInterface>(nullptr,
				TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"), nullptr, LOAD_NoWarn | LOAD_Quiet);
		}
		if (!Base) { return; }
		UMaterialInstanceDynamic* M = UMaterialInstanceDynamic::Create(Base, Part);
		M->SetVectorParameterValue(TEXT("Color"), Color);
		M->SetScalarParameterValue(TEXT("Roughness"), 0.5f);
		Part->SetMaterial(0, M);
	}
}

ASnorkelerSubBox::ASnorkelerSubBox()
{
	PrimaryActorTick.bCanEverTick = false;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> SnkSubBoxCube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> SnkSubBoxSphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	CubeMesh = SnkSubBoxCube.Object;
	SphereMesh = SnkSubBoxSphere.Object;

	BoxRoot = CreateDefaultSubobject<USceneComponent>(TEXT("BoxRoot"));
	SetRootComponent(BoxRoot);

	TeamParts = SnkSubBoxMakeParts(this, BoxRoot, TEXT("TeamParts"), CubeMesh);
	FloatParts = SnkSubBoxMakeParts(this, BoxRoot, TEXT("FloatParts"), SphereMesh);

	LabelText = CreateDefaultSubobject<UTextRenderComponent>(TEXT("LabelText"));
	LabelText->SetupAttachment(BoxRoot);
	LabelText->SetHorizontalAlignment(EHTA_Center);
	LabelText->SetVerticalAlignment(EVRTA_TextCenter);
	LabelText->SetWorldSize(SnkSubBoxTextSize);
	LabelText->SetCastShadow(false);
	LabelText->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	LabelText->SetCanEverAffectNavigation(false);
}

void ASnorkelerSubBox::Configure(EUwhTeam InTeam, const FBox& Box, bool bCourtTowardMinY)
{
	if (!TeamParts || !FloatParts || !LabelText || !Box.IsValid) { return; }
	TeamParts->ClearInstances();
	FloatParts->ClearInstances();

	const bool bWhite = (InTeam == EUwhTeam::White);
	const double WaterZ = Box.Max.Z;
	const double FloorZ = Box.Min.Z;
	const double X0 = Box.Min.X, X1 = Box.Max.X, Y0 = Box.Min.Y, Y1 = Box.Max.Y;
	const double Len = X1 - X0;
	const double Wid = Y1 - Y0;
	const double CX = (X0 + X1) * 0.5;
	const double CY = (Y0 + Y1) * 0.5;

	// ---- floating rope and the floor outline: four sides each -------------------------------------
	const double T = SnkSubBoxRopeThickness;
	SnkSubBoxAdd(TeamParts, FVector(CX, Y0, WaterZ), FVector(Len + T, T, T));
	SnkSubBoxAdd(TeamParts, FVector(CX, Y1, WaterZ), FVector(Len + T, T, T));
	SnkSubBoxAdd(TeamParts, FVector(X0, CY, WaterZ), FVector(T, Wid + T, T));
	SnkSubBoxAdd(TeamParts, FVector(X1, CY, WaterZ), FVector(T, Wid + T, T));
	const double W = SnkSubBoxFloorLineWidth;
	const double LineZ = FloorZ + 1.5;   // over the tiles and the court lines' 1 cm
	SnkSubBoxAdd(TeamParts, FVector(CX, Y0, LineZ), FVector(Len + W, W, 1.0));
	SnkSubBoxAdd(TeamParts, FVector(CX, Y1, LineZ), FVector(Len + W, W, 1.0));
	SnkSubBoxAdd(TeamParts, FVector(X0, CY, LineZ), FVector(W, Wid + W, 1.0));
	SnkSubBoxAdd(TeamParts, FVector(X1, CY, LineZ), FVector(W, Wid + W, 1.0));

	// ---- floats along the rope, a bigger buoy on every corner --------------------------------------
	const double Spacing = FMath::Max(10.0, static_cast<double>(FloatSpacing));
	const FVector FloatSize(SnkSubBoxFloatDiameter);
	for (int32 Side = 0; Side < 4; ++Side)
	{
		const bool bAlongX = (Side < 2);
		const double SideLen = bAlongX ? Len : Wid;
		const int32 Count = FMath::Max(1, FMath::FloorToInt(SideLen / Spacing));
		for (int32 i = 1; i < Count; ++i)
		{
			const double S = SideLen * static_cast<double>(i) / static_cast<double>(Count);
			const FVector At = bAlongX
				? FVector(X0 + S, (Side == 0) ? Y0 : Y1, WaterZ)
				: FVector((Side == 2) ? X0 : X1, Y0 + S, WaterZ);
			SnkSubBoxAdd(FloatParts, At, FloatSize);
		}
	}
	const FVector BuoySize(SnkSubBoxBuoyDiameter);
	SnkSubBoxAdd(FloatParts, FVector(X0, Y0, WaterZ), BuoySize);
	SnkSubBoxAdd(FloatParts, FVector(X1, Y0, WaterZ), BuoySize);
	SnkSubBoxAdd(FloatParts, FVector(X0, Y1, WaterZ), BuoySize);
	SnkSubBoxAdd(FloatParts, FVector(X1, Y1, WaterZ), BuoySize);

	// ---- the sign on the back rope, facing the pitch --------------------------------------------------
	const double BackY = bCourtTowardMinY ? Y1 : Y0;
	const double FaceSign = bCourtTowardMinY ? -1.0 : 1.0;
	const double BoardBottom = WaterZ + SnkSubBoxBoardLift;
	const double BoardZ = BoardBottom + SnkSubBoxBoardHeight * 0.5;
	SnkSubBoxAdd(TeamParts, FVector(CX, BackY, BoardZ), FVector(SnkSubBoxBoardWidth, SnkSubBoxBoardDepth, SnkSubBoxBoardHeight));
	const double PostBottom = WaterZ - 30.0;
	const double PostHeight = BoardBottom - PostBottom;
	for (const double Side : { -1.0, 1.0 })
	{
		SnkSubBoxAdd(TeamParts, FVector(CX + Side * (SnkSubBoxBoardWidth * 0.5 - 15.0), BackY, PostBottom + PostHeight * 0.5),
			FVector(static_cast<double>(SnkSubBoxPostSize), static_cast<double>(SnkSubBoxPostSize), PostHeight));
	}

	// TextRender faces its local +X: yaw 90 faces +Y, -90 faces -Y (and then reads left to right for a
	// viewer on that side, see SnorkelerRefTable.cpp).
	LabelText->SetWorldLocationAndRotation(
		FVector(CX, BackY + FaceSign * (SnkSubBoxBoardDepth * 0.5 + 1.0), BoardZ),
		FRotator(0.f, bCourtTowardMinY ? -90.f : 90.f, 0.f));
	LabelText->SetText(FText::FromString(bWhite ? TEXT("WHITE SUBS") : TEXT("BLACK SUBS")));
	LabelText->SetTextRenderColor(bWhite ? FColor(10, 28, 42) : FColor(242, 248, 251));

	SnkSubBoxTint(TeamParts, bWhite ? WhiteTeamColor : BlackTeamColor);
	SnkSubBoxTint(FloatParts, FloatColor);

	UE_LOG(LogSnorkeler, Log, TEXT("[Subs] %s substitution box X %.0f..%.0f, Y %.0f..%.0f"),
		UwhTeamName(InTeam), X0, X1, Y0, Y1);
}

void ASnorkelerSubBox::SetShown(bool bShow)
{
	SetActorHiddenInGame(!bShow);
}
