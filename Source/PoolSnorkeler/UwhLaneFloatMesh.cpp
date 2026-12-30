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

	void UwhFloatAddQuad(
		FMeshDescriptionBuilder& Builder,
		FPolygonGroupID Group,
		const FVector& A, const FVector& B, const FVector& C, const FVector& D,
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
		const FVertexInstanceID ID = Corner(D);
		const bool bAlong = FVector::DotProduct(FVector::CrossProduct(C - A, D - B), UnitN) > 0.0;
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
		constexpr int32 N = 10;                // 10 radial vanes and 10-sided hub/rim -> 196 tris total
		constexpr double HubR    = 11.0;       // central hub radius around the cable
		constexpr double HubZ    = 50.0;       // full half-length so hubs butt tight along the rope
		constexpr double RimInR  = 39.5;       // inner radius of outer rim ring
		constexpr double RimOutR = 50.0;       // outer radius (diameter = 100)
		constexpr double RimZ    = 43.5;       // slightly recessed axially so each disc articulates
		constexpr double VaneZ   = 41.5;       // radial vane half-length
		constexpr double VaneHalfT = 2.2;      // vane half-thickness, leaving wide open water gaps

		auto RingPt = [](double Radius, double Angle, double Z) -> FVector
		{
			return FVector(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle), Z);
		};

		// 1. Central hub: 10 side quads (20 tris) + 2 end-cap fans (16 tris) = 36 tris.
		for (int32 i = 0; i < N; ++i)
		{
			const double A0 = (2.0 * UE_DOUBLE_PI * i) / N;
			const double A1 = (2.0 * UE_DOUBLE_PI * (i + 1)) / N;
			const double Am = 0.5 * (A0 + A1);
			const FVector OutN(FMath::Cos(Am), FMath::Sin(Am), 0.0);
			UwhFloatAddQuad(Builder, Group,
				RingPt(HubR, A0, -HubZ), RingPt(HubR, A1, -HubZ),
				RingPt(HubR, A1,  HubZ), RingPt(HubR, A0,  HubZ), OutN);
		}
		for (int32 i = 1; i + 1 < N; ++i)
		{
			const double A0 = 0.0;
			const double A1 = (2.0 * UE_DOUBLE_PI * i) / N;
			const double A2 = (2.0 * UE_DOUBLE_PI * (i + 1)) / N;
			UwhFloatAddTri(Builder, Group,
				RingPt(HubR, A0, HubZ), RingPt(HubR, A1, HubZ), RingPt(HubR, A2, HubZ),
				FVector(0.0, 0.0, 1.0));
			UwhFloatAddTri(Builder, Group,
				RingPt(HubR, A0, -HubZ), RingPt(HubR, A2, -HubZ), RingPt(HubR, A1, -HubZ),
				FVector(0.0, 0.0, -1.0));
		}

		// 2. Outer rim ring: outer wall + inner wall + front/back annular faces = 80 tris.
		for (int32 i = 0; i < N; ++i)
		{
			const double A0 = (2.0 * UE_DOUBLE_PI * i) / N;
			const double A1 = (2.0 * UE_DOUBLE_PI * (i + 1)) / N;
			const double Am = 0.5 * (A0 + A1);
			const FVector OutN(FMath::Cos(Am), FMath::Sin(Am), 0.0);

			// Outer band
			UwhFloatAddQuad(Builder, Group,
				RingPt(RimOutR, A0, -RimZ), RingPt(RimOutR, A1, -RimZ),
				RingPt(RimOutR, A1,  RimZ), RingPt(RimOutR, A0,  RimZ), OutN);
			// Inner band (faces inward toward the hub, visible through the open gaps)
			UwhFloatAddQuad(Builder, Group,
				RingPt(RimInR, A1, -RimZ), RingPt(RimInR, A0, -RimZ),
				RingPt(RimInR, A0,  RimZ), RingPt(RimInR, A1,  RimZ), -OutN);
			// Front annular face (+Z)
			UwhFloatAddQuad(Builder, Group,
				RingPt(RimInR,  A0, RimZ), RingPt(RimOutR, A0, RimZ),
				RingPt(RimOutR, A1, RimZ), RingPt(RimInR,  A1, RimZ), FVector(0.0, 0.0, 1.0));
			// Back annular face (-Z)
			UwhFloatAddQuad(Builder, Group,
				RingPt(RimOutR, A0, -RimZ), RingPt(RimInR,  A0, -RimZ),
				RingPt(RimInR,  A1, -RimZ), RingPt(RimOutR, A1, -RimZ), FVector(0.0, 0.0, -1.0));
		}

		// 3. 10 radial wave-quelling vanes with wide open gaps between them = 80 tris.
		// Radial ends bury slightly into the hub and rim ring so there are no interior slivers.
		constexpr double VaneR0 = HubR - 0.8;
		constexpr double VaneR1 = RimInR + 0.8;
		for (int32 i = 0; i < N; ++i)
		{
			const double Ang = (2.0 * UE_DOUBLE_PI * i) / N;
			const FVector Rad(FMath::Cos(Ang), FMath::Sin(Ang), 0.0);
			const FVector Tan(-Rad.Y, Rad.X, 0.0);

			const FVector P0 = Rad * VaneR0;
			const FVector P1 = Rad * VaneR1;
			const FVector Off = Tan * VaneHalfT;

			const FVector I_Pos_Top = P0 + Off + FVector(0.0, 0.0,  VaneZ);
			const FVector I_Pos_Bot = P0 + Off + FVector(0.0, 0.0, -VaneZ);
			const FVector O_Pos_Top = P1 + Off + FVector(0.0, 0.0,  VaneZ);
			const FVector O_Pos_Bot = P1 + Off + FVector(0.0, 0.0, -VaneZ);

			const FVector I_Neg_Top = P0 - Off + FVector(0.0, 0.0,  VaneZ);
			const FVector I_Neg_Bot = P0 - Off + FVector(0.0, 0.0, -VaneZ);
			const FVector O_Neg_Top = P1 - Off + FVector(0.0, 0.0,  VaneZ);
			const FVector O_Neg_Bot = P1 - Off + FVector(0.0, 0.0, -VaneZ);

			// Two tangential side faces + two axial end faces (+Z, -Z)
			UwhFloatAddQuad(Builder, Group, I_Pos_Bot, O_Pos_Bot, O_Pos_Top, I_Pos_Top,  Tan);
			UwhFloatAddQuad(Builder, Group, O_Neg_Bot, I_Neg_Bot, I_Neg_Top, O_Neg_Top, -Tan);
			UwhFloatAddQuad(Builder, Group, I_Neg_Top, I_Pos_Top, O_Pos_Top, O_Neg_Top, FVector(0.0, 0.0,  1.0));
			UwhFloatAddQuad(Builder, Group, I_Pos_Bot, I_Neg_Bot, O_Neg_Bot, O_Pos_Bot, FVector(0.0, 0.0, -1.0));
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

		// Coarser 8-sided closed cylinder (28 tris) for distant ropes.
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
			const double Am = 0.5 * (A0 + A1);
			const FVector OutN(FMath::Cos(Am), FMath::Sin(Am), 0.0);
			UwhFloatAddQuad(Builder, Group, Pt(A0, -HalfZ), Pt(A1, -HalfZ), Pt(A1, HalfZ), Pt(A0, HalfZ), OutN);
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
