#include "UwhLaneFloatMesh.h"

#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "MeshDescriptionBuilder.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshResources.h"
#include "Misc/App.h"
#include "UObject/Package.h"

namespace
{
	// Prefixed names: UBT unity-builds the module into one translation unit.

	void UwhFloatAddSmoothQuad(
		FMeshDescriptionBuilder& Builder,
		FPolygonGroupID Group,
		const FVector& A, const FVector& B, const FVector& C, const FVector& D,
		const FVector& NA, const FVector& NB, const FVector& NC, const FVector& ND)
	{
		auto Corner = [&](const FVector& Pos, const FVector& Nrm) -> FVertexInstanceID
		{
			const FVertexID V = Builder.AppendVertex(Pos);
			const FVertexInstanceID VI = Builder.AppendInstance(V);
			Builder.SetInstanceNormal(VI, Nrm.GetSafeNormal());
			Builder.SetInstanceUV(VI, FVector2D(0.0, 0.0), 0);
			return VI;
		};
		const FVertexInstanceID IA = Corner(A, NA);
		const FVertexInstanceID IB = Corner(B, NB);
		const FVertexInstanceID IC = Corner(C, NC);
		const FVertexInstanceID ID = Corner(D, ND);
		const FVector AvgN = (NA + NB + NC + ND).GetSafeNormal();
		const bool bAlong = FVector::DotProduct(FVector::CrossProduct(C - A, D - B), AvgN) > 0.0;
		if (bAlong)
		{
			Builder.AppendTriangle(IA, IC, IB, Group);
			Builder.AppendTriangle(IA, ID, IC, Group);
		}
		else
		{
			Builder.AppendTriangle(IA, IB, IC, Group);
			Builder.AppendTriangle(IA, IC, ID, Group);
		}
	}

	void UwhFloatAddQuad(
		FMeshDescriptionBuilder& Builder,
		FPolygonGroupID Group,
		const FVector& A, const FVector& B, const FVector& C, const FVector& D,
		const FVector& Normal)
	{
		const FVector UnitN = Normal.GetSafeNormal();
		UwhFloatAddSmoothQuad(Builder, Group, A, B, C, D, UnitN, UnitN, UnitN, UnitN);
	}

	void UwhFloatAddTri(
		FMeshDescriptionBuilder& Builder,
		FPolygonGroupID Group,
		const FVector& A, const FVector& B, const FVector& C,
		const FVector& Normal)
	{
		const FVector UnitN = Normal.GetSafeNormal();
		auto Corner = [&](const FVector& Pos) -> FVertexInstanceID
		{
			const FVertexID V = Builder.AppendVertex(Pos);
			const FVertexInstanceID VI = Builder.AppendInstance(V);
			Builder.SetInstanceNormal(VI, UnitN);
			Builder.SetInstanceUV(VI, FVector2D(0.0, 0.0), 0);
			return VI;
		};
		const FVertexInstanceID IA = Corner(A);
		const FVertexInstanceID IB = Corner(B);
		const FVertexInstanceID IC = Corner(C);
		const bool bAlong = FVector::DotProduct(FVector::CrossProduct(B - A, C - A), UnitN) > 0.0;
		if (bAlong)
		{
			Builder.AppendTriangle(IA, IC, IB, Group);
		}
		else
		{
			Builder.AppendTriangle(IA, IB, IC, Group);
		}
	}

	void UwhFloatBuildLod0(FMeshDescription& OutDesc)
	{
		FStaticMeshAttributes Attrs(OutDesc);
		Attrs.Register();

		FMeshDescriptionBuilder Builder;
		Builder.SetMeshDescription(&OutDesc);
		Builder.EnablePolyGroups();
		Builder.SetNumUVLayers(1);
		const FPolygonGroupID Group = Builder.AppendPolygonGroup(FName(TEXT("Float")));

		// Canonical 100 cm diameter x 100 cm length along +Z (matches /Engine/BasicShapes/Cylinder).
		// Ribbed racing wave-quelling disc chain (368 tris total):
		//   - Slim 16-sided central hub along the cable (32 tris, smooth radial normals)
		//   - 3 thin 16-sided circular discs spaced across the length with wide open gaps (288 tris,
		//     smooth normals around each rim, hard flat normals on the side faces)
		//   - 8 radial wave-quelling vanes joining the discs across the gaps (48 tris, hard normals)
		constexpr int32 Sides     = 16;
		constexpr int32 NumVanes  = 8;
		constexpr double HubR     = 13.0;
		constexpr double HubZ     = 50.0;
		constexpr double DiscOutR = 50.0;
		constexpr double DiscHalfT = 5.0;  // 10 units thick (1.0 cm on a 10 cm float) -> 2.4 cm clear gaps
		constexpr double DiscCenters[3] = { -34.0, 0.0, 34.0 };
		constexpr double VaneOutR  = 40.0; // slightly inset from DiscOutR so ribs protrude cleanly
		constexpr double VaneHalfT = 2.4;

		auto RingPt = [](double Radius, double Angle, double Z) -> FVector
		{
			return FVector(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle), Z);
		};

		// 1. Slim central hub (smooth normals around circumference): 16 quads = 32 tris.
		for (int32 i = 0; i < Sides; ++i)
		{
			const double A0 = (2.0 * UE_DOUBLE_PI * i) / Sides;
			const double A1 = (2.0 * UE_DOUBLE_PI * (i + 1)) / Sides;
			const FVector N0(FMath::Cos(A0), FMath::Sin(A0), 0.0);
			const FVector N1(FMath::Cos(A1), FMath::Sin(A1), 0.0);
			UwhFloatAddSmoothQuad(Builder, Group,
				RingPt(HubR, A0, -HubZ), RingPt(HubR, A1, -HubZ),
				RingPt(HubR, A1,  HubZ), RingPt(HubR, A0,  HubZ),
				N0, N1, N1, N0);
		}

		// 2. Three thin circular ribs/discs with open gaps between them: 3 * 96 = 288 tris.
		for (double Zc : DiscCenters)
		{
			const double Z0 = Zc - DiscHalfT;
			const double Z1 = Zc + DiscHalfT;
			for (int32 i = 0; i < Sides; ++i)
			{
				const double A0 = (2.0 * UE_DOUBLE_PI * i) / Sides;
				const double A1 = (2.0 * UE_DOUBLE_PI * (i + 1)) / Sides;
				const FVector N0(FMath::Cos(A0), FMath::Sin(A0), 0.0);
				const FVector N1(FMath::Cos(A1), FMath::Sin(A1), 0.0);

				// Smooth cylindrical outer rim
				UwhFloatAddSmoothQuad(Builder, Group,
					RingPt(DiscOutR, A0, Z0), RingPt(DiscOutR, A1, Z0),
					RingPt(DiscOutR, A1, Z1), RingPt(DiscOutR, A0, Z1),
					N0, N1, N1, N0);
				// Hard flat front side face (+Z)
				UwhFloatAddQuad(Builder, Group,
					RingPt(HubR, A0, Z1), RingPt(DiscOutR, A0, Z1),
					RingPt(DiscOutR, A1, Z1), RingPt(HubR, A1, Z1),
					FVector(0.0, 0.0, 1.0));
				// Hard flat back side face (-Z)
				UwhFloatAddQuad(Builder, Group,
					RingPt(DiscOutR, A0, Z0), RingPt(HubR, A0, Z0),
					RingPt(HubR, A1, Z0), RingPt(DiscOutR, A1, Z0),
					FVector(0.0, 0.0, -1.0));
			}
		}

		// 3. Eight radial vanes joining the 3 discs across the open gaps: 8 * 6 = 48 tris.
		constexpr double VaneR0 = HubR - 1.0;
		constexpr double VaneZ0 = DiscCenters[0];
		constexpr double VaneZ1 = DiscCenters[2];
		for (int32 i = 0; i < NumVanes; ++i)
		{
			const double Ang = (2.0 * UE_DOUBLE_PI * i) / NumVanes;
			const FVector Rad(FMath::Cos(Ang), FMath::Sin(Ang), 0.0);
			const FVector Tan(-Rad.Y, Rad.X, 0.0);

			const FVector P0 = Rad * VaneR0;
			const FVector P1 = Rad * VaneOutR;
			const FVector Off = Tan * VaneHalfT;

			const FVector I_Pos_Bot = P0 + Off + FVector(0.0, 0.0, VaneZ0);
			const FVector I_Pos_Top = P0 + Off + FVector(0.0, 0.0, VaneZ1);
			const FVector O_Pos_Bot = P1 + Off + FVector(0.0, 0.0, VaneZ0);
			const FVector O_Pos_Top = P1 + Off + FVector(0.0, 0.0, VaneZ1);

			const FVector I_Neg_Bot = P0 - Off + FVector(0.0, 0.0, VaneZ0);
			const FVector I_Neg_Top = P0 - Off + FVector(0.0, 0.0, VaneZ1);
			const FVector O_Neg_Bot = P1 - Off + FVector(0.0, 0.0, VaneZ0);
			const FVector O_Neg_Top = P1 - Off + FVector(0.0, 0.0, VaneZ1);

			// Two hard tangential side faces + outer radial edge face
			UwhFloatAddQuad(Builder, Group, I_Pos_Bot, O_Pos_Bot, O_Pos_Top, I_Pos_Top,  Tan);
			UwhFloatAddQuad(Builder, Group, O_Neg_Bot, I_Neg_Bot, I_Neg_Top, O_Neg_Top, -Tan);
			UwhFloatAddQuad(Builder, Group, O_Neg_Bot, O_Pos_Bot, O_Pos_Top, O_Neg_Top,  Rad);
		}
	}

	void UwhFloatBuildLod1(FMeshDescription& OutDesc)
	{
		FStaticMeshAttributes Attrs(OutDesc);
		Attrs.Register();

		FMeshDescriptionBuilder Builder;
		Builder.SetMeshDescription(&OutDesc);
		Builder.EnablePolyGroups();
		Builder.SetNumUVLayers(1);
		const FPolygonGroupID Group = Builder.AppendPolygonGroup(FName(TEXT("Float")));

		// Coarser 8-sided closed cylinder (28 tris) with smooth barrel normals for distant ropes.
		constexpr int32 N = 8;
		constexpr double R = 50.0;
		constexpr double HalfZ = 46.0;
		auto Pt = [](double Angle, double Z) -> FVector
		{
			return FVector(R * FMath::Cos(Angle), R * FMath::Sin(Angle), Z);
		};
		for (int32 i = 0; i < N; ++i)
		{
			const double A0 = (2.0 * UE_DOUBLE_PI * i) / N;
			const double A1 = (2.0 * UE_DOUBLE_PI * (i + 1)) / N;
			const FVector N0(FMath::Cos(A0), FMath::Sin(A0), 0.0);
			const FVector N1(FMath::Cos(A1), FMath::Sin(A1), 0.0);
			UwhFloatAddSmoothQuad(Builder, Group,
				Pt(A0, -HalfZ), Pt(A1, -HalfZ), Pt(A1, HalfZ), Pt(A0, HalfZ),
				N0, N1, N1, N0);
		}
		for (int32 i = 1; i + 1 < N; ++i)
		{
			const double A0 = 0.0;
			const double A1 = (2.0 * UE_DOUBLE_PI * i) / N;
			const double A2 = (2.0 * UE_DOUBLE_PI * (i + 1)) / N;
			UwhFloatAddTri(Builder, Group, Pt(A0, HalfZ), Pt(A1, HalfZ), Pt(A2, HalfZ), FVector(0.0, 0.0, 1.0));
			UwhFloatAddTri(Builder, Group, Pt(A0, -HalfZ), Pt(A2, -HalfZ), Pt(A1, -HalfZ), FVector(0.0, 0.0, -1.0));
		}
	}
}

UStaticMesh* UwhLaneFloatMesh::Get()
{
	if (!FApp::CanEverRender())
	{
		return nullptr;
	}

	static UStaticMesh* Cached = nullptr;
	if (IsValid(Cached))
	{
		return Cached;
	}

	FMeshDescription Lod0Desc;
	FMeshDescription Lod1Desc;
	UwhFloatBuildLod0(Lod0Desc);
	UwhFloatBuildLod1(Lod1Desc);

	UPackage* const Package = GetTransientPackage();
	UStaticMesh* const Mesh = NewObject<UStaticMesh>(Package,
		MakeUniqueObjectName(Package, UStaticMesh::StaticClass(), FName(TEXT("SM_LaneRopeFloat"))), RF_Transient);

	FStaticMaterial FloatSlot(nullptr, FName(TEXT("Float")));
#if WITH_EDITORONLY_DATA
	FloatSlot.ImportedMaterialSlotName = FName(TEXT("Float"));
#endif
	Mesh->GetStaticMaterials().Add(FloatSlot);

	UStaticMesh::FBuildMeshDescriptionsParams Params;
	Params.bBuildSimpleCollision = false;
	Params.bFastBuild = true;
	Params.bCommitMeshDescription = false;
	TArray<const FMeshDescription*> Descriptions;
	Descriptions.Add(&Lod0Desc);
	Descriptions.Add(&Lod1Desc);
	if (!Mesh->BuildFromMeshDescriptions(Descriptions, Params))
	{
		return nullptr;
	}

	if (FStaticMeshRenderData* RenderData = Mesh->GetRenderData())
	{
		RenderData->ScreenSize[0].Default = 1.0f;
		RenderData->ScreenSize[1].Default = 0.045f;
	}

	Mesh->AddToRoot();
	Cached = Mesh;
	return Mesh;
}
