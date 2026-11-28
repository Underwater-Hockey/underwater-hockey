#include "SnorkelerStickMesh.h"

#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "MeshDescriptionBuilder.h"
#include "StaticMeshAttributes.h"
#include "Misc/App.h"
#include "UObject/Package.h"

// ---------------------------------------------------------------------------
// The pusher (docs: CLAUDE.md "Procedural body", the pusher paragraph).
//
// A single thin plate, no separate handle, guard or blade pieces. The outline is traced from a side
// render of the stick (the reference picked on 2026-09-17; the app icon is drawn from the same trace,
// _STICK_TRACE in Scripts/gen_store_assets.py) and scaled to the CMAS 35 cm length: a straight ~3 cm
// handle whose lower edge dips slightly, a small step where it meets the blade, then a blade whose
// top edge rises in a long S-curve while the hook side hollows out and sweeps back into a rounded
// hook tip - 35 x 6.9 cm, 2 cm thick at the grip, inside the CMAS 350 x 100 x 50 mm box. The puck is
// played on the blade - see ASnorkelerCharacter::PuckCarryAlongStick.
//
// The plate is extruded along its centre line in stations, each station a rectangle (centre Y,
// half-width, centre Z, half-thickness), placed at the outline table's own X values (denser at the
// two ends and the step) and closed with a flat face at each end. Faces are flat-shaded quads
// (separate vertices per face) so the thin edges read crisply under the pool lights: 47 segments x 4
// faces + 2 end faces = 380 triangles.
// ---------------------------------------------------------------------------
namespace
{
	// Prefixed names: UBT unity-builds the module into one translation unit.

	constexpr int32 SnkStickCount = 48;
	/** Along the stick (cm, handle centre = 0): butt at -6.47, handle-to-blade step at 6.4, hook tip at 28.5. */
	const float SnkStickX[SnkStickCount] = {
		-6.47f, -6.30f, -6.00f, -5.50f, -4.90f, -4.20f, -3.50f, -2.50f, -1.50f, -0.50f, 0.50f, 1.50f,
		2.50f, 3.50f, 4.50f, 5.50f, 5.90f, 6.40f, 6.50f, 6.90f, 7.50f, 8.50f, 9.50f, 10.50f,
		11.50f, 12.50f, 13.50f, 14.50f, 15.50f, 16.50f, 17.50f, 18.50f, 19.50f, 20.50f, 21.50f, 22.50f,
		23.50f, 24.50f, 25.50f, 26.00f, 26.50f, 27.00f, 27.40f, 27.75f, 28.00f, 28.20f, 28.35f, 28.50f
	};
	/** Centre line across the stick (cm): 0 at the grip, rising along the blade (the top edge's S-curve
	    and the hollow on the hook side both move it toward +Y) and falling back into the hook tip. */
	const float SnkStickCentreY[SnkStickCount] = {
		0.69f, 0.83f, 0.76f, 0.65f, 0.54f, 0.42f, 0.33f, 0.22f, 0.11f, 0.03f, -0.02f, -0.03f,
		-0.01f, 0.05f, 0.17f, 0.34f, 0.42f, 0.53f, 0.56f, 0.66f, 0.81f, 1.08f, 1.37f, 1.63f,
		1.85f, 2.03f, 2.17f, 2.28f, 2.37f, 2.42f, 2.45f, 2.44f, 2.39f, 2.31f, 2.17f, 1.99f,
		1.76f, 1.44f, 1.03f, 0.77f, 0.51f, 0.27f, 0.18f, 0.20f, 0.20f, 0.19f, 0.18f, 0.16f
	};
	/** Half the plate's width (cm): ~1.5 at the handle, ~1.7 along the blade, 3 across the hook tip. */
	const float SnkStickHalfWidth[SnkStickCount] = {
		0.23f, 0.63f, 0.88f, 1.13f, 1.33f, 1.46f, 1.52f, 1.53f, 1.52f, 1.50f, 1.50f, 1.51f,
		1.55f, 1.61f, 1.69f, 1.78f, 1.81f, 1.85f, 1.85f, 1.87f, 1.90f, 1.91f, 1.87f, 1.83f,
		1.78f, 1.75f, 1.73f, 1.71f, 1.70f, 1.69f, 1.70f, 1.72f, 1.77f, 1.83f, 1.93f, 2.06f,
		2.22f, 2.45f, 2.73f, 2.88f, 3.01f, 3.05f, 2.85f, 2.51f, 2.12f, 1.69f, 1.25f, 0.45f
	};

	struct FSnkStickStation
	{
		float X = 0.f;
		float CentreY = 0.f;
		float HalfWidth = 0.f;
		float CentreZ = 0.f;
		float HalfThick = 0.f;
	};

	float SnkStickSmoothStep(float Edge0, float Edge1, float Value)
	{
		const float T = FMath::Clamp((Value - Edge0) / (Edge1 - Edge0), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	/** A 2 cm thick handle centred on the grip, a 1.2 cm blade set 1.2 cm lower so it rides on the tile,
	    and a short smooth step between them over X 5.6..7.2 - the notch in the reference render's edge. */
	void SnkStickThickness(float At, float& OutCentreZ, float& OutHalfThick)
	{
		const float Blend = SnkStickSmoothStep(5.6f, 7.2f, At);
		OutCentreZ = FMath::Lerp(0.f, -1.2f, Blend);
		OutHalfThick = FMath::Lerp(1.0f, 0.6f, Blend);
	}

	/** One station per outline table entry: the table is already sampled densely where the outline turns. */
	void SnkStickBuildStations(TArray<FSnkStickStation>& Out)
	{
		for (int32 Index = 0; Index < SnkStickCount; ++Index)
		{
			FSnkStickStation Station;
			Station.X = SnkStickX[Index];
			Station.CentreY = SnkStickCentreY[Index];
			Station.HalfWidth = SnkStickHalfWidth[Index];
			SnkStickThickness(Station.X, Station.CentreZ, Station.HalfThick);
			Out.Add(Station);
		}
	}

	/** Outward horizontal normal of an edge running From -> To; bLeft is the -Y (hook) edge. */
	FVector SnkStickEdgeNormal(const FVector& From, const FVector& To, bool bLeft)
	{
		const double DX = To.X - From.X;
		const double DY = To.Y - From.Y;
		FVector Normal = bLeft ? FVector(DY, -DX, 0.0) : FVector(-DY, DX, 0.0);
		if (!Normal.Normalize()) { Normal = FVector(0.0, bLeft ? -1.0 : 1.0, 0.0); }
		return Normal;
	}
}

const TArray<FVector>& SnorkelerStickMesh::GetMK1HullPoints()
{
	static TArray<FVector> Hull;
	if (Hull.Num() == 0)
	{
		TArray<FSnkStickStation> Stations;
		SnkStickBuildStations(Stations);
		for (int32 Index = 0; Index < Stations.Num(); ++Index)
		{
			// Every station, both ends included: the table is densest exactly where the plate turns
			// (the hook tip), which is also where it is most likely to touch the floor.
			const FSnkStickStation& Station = Stations[Index];
			for (const double SideY : { -1.0, 1.0 })
			{
				for (const double SideZ : { -1.0, 1.0 })
				{
					Hull.Add(FVector(Station.X, Station.CentreY + SideY * Station.HalfWidth, Station.CentreZ + SideZ * Station.HalfThick));
				}
			}
		}
	}
	return Hull;
}

UStaticMesh* SnorkelerStickMesh::GetMK1()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	TArray<FSnkStickStation> Stations;
	SnkStickBuildStations(Stations);

	FMeshDescription Description;
	FStaticMeshAttributes Attributes(Description);
	Attributes.Register();

	FMeshDescriptionBuilder Builder;
	Builder.SetMeshDescription(&Description);
	Builder.EnablePolyGroups();
	Builder.SetNumUVLayers(1);
	const FPolygonGroupID Group = Builder.AppendPolygonGroup(FName(TEXT("Stick")));

	// One flat-shaded quad with its corners A, B, C, D in order round it, facing Normal. The winding is
	// picked from the geometry, so a face is front-facing along Normal whatever order its corners come
	// in: UE draws a triangle (a, b, c) front-facing when Cross(b - a, c - a) points AWAY from its normal
	// (the convention UKismetProceduralMeshLibrary::GenerateBoxMesh follows). The quad's own facing is
	// taken from its diagonals, which stays right when a cap quad collapses to a triangle.
	auto AddQuad = [&Builder, Group](const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Normal)
	{
		FVector Tangent = FVector::ForwardVector - Normal * FVector::DotProduct(FVector::ForwardVector, Normal);
		if (!Tangent.Normalize()) { Tangent = FVector::RightVector; }
		auto Corner = [&Builder, &Normal, &Tangent](const FVector& Position)
		{
			const FVertexInstanceID Instance = Builder.AppendInstance(Builder.AppendVertex(Position));
			Builder.SetInstanceTangentSpace(Instance, Normal, Tangent, 1.f);
			Builder.SetInstanceUV(Instance, FVector2D(Position.X / 35.0 + 0.2, Position.Y / 35.0 + 0.5), 0);
			return Instance;
		};
		const FVertexInstanceID IA = Corner(A);
		const FVertexInstanceID IB = Corner(B);
		const FVertexInstanceID IC = Corner(C);
		const FVertexInstanceID ID = Corner(D);
		const bool bGeometryAlongNormal = FVector::DotProduct(FVector::CrossProduct(C - A, D - B), Normal) > 0.0;
		if (bGeometryAlongNormal)
		{
			Builder.AppendTriangle(IA, IC, IB, Group);
			Builder.AppendTriangle(IA, ID, IC, Group);
		}
		else
		{
			Builder.AppendTriangle(IA, IB, IC, Group);
			Builder.AppendTriangle(IA, IC, ID, Group);
		}
	};

	for (int32 Index = 0; Index + 1 < Stations.Num(); ++Index)
	{
		const FSnkStickStation& S0 = Stations[Index];
		const FSnkStickStation& S1 = Stations[Index + 1];

		const FVector LeftTop0(S0.X, S0.CentreY - S0.HalfWidth, S0.CentreZ + S0.HalfThick);
		const FVector RightTop0(S0.X, S0.CentreY + S0.HalfWidth, S0.CentreZ + S0.HalfThick);
		const FVector LeftBottom0(S0.X, S0.CentreY - S0.HalfWidth, S0.CentreZ - S0.HalfThick);
		const FVector RightBottom0(S0.X, S0.CentreY + S0.HalfWidth, S0.CentreZ - S0.HalfThick);
		const FVector LeftTop1(S1.X, S1.CentreY - S1.HalfWidth, S1.CentreZ + S1.HalfThick);
		const FVector RightTop1(S1.X, S1.CentreY + S1.HalfWidth, S1.CentreZ + S1.HalfThick);
		const FVector LeftBottom1(S1.X, S1.CentreY - S1.HalfWidth, S1.CentreZ - S1.HalfThick);
		const FVector RightBottom1(S1.X, S1.CentreY + S1.HalfWidth, S1.CentreZ - S1.HalfThick);

		// Top and bottom follow the step's slope along X.
		const double Run = FMath::Max(0.01, static_cast<double>(S1.X - S0.X));
		const FVector TopNormal = FVector(-(LeftTop1.Z - LeftTop0.Z) / Run, 0.0, 1.0).GetSafeNormal();
		const FVector BottomNormal = FVector((LeftBottom1.Z - LeftBottom0.Z) / Run, 0.0, -1.0).GetSafeNormal();

		AddQuad(LeftTop0, LeftTop1, RightTop1, RightTop0, TopNormal);
		AddQuad(LeftBottom0, RightBottom0, RightBottom1, LeftBottom1, BottomNormal);
		AddQuad(LeftTop0, LeftBottom0, LeftBottom1, LeftTop1, SnkStickEdgeNormal(LeftTop0, LeftTop1, true));
		AddQuad(RightTop0, RightTop1, RightBottom1, RightBottom0, SnkStickEdgeNormal(RightTop0, RightTop1, false));
	}

	// Flat end faces: the traced outline ends in a short square-cut butt and a narrow end on the hook tip.
	for (const bool bButt : { true, false })
	{
		const FSnkStickStation& S = bButt ? Stations[0] : Stations.Last();
		const FVector LeftTop(S.X, S.CentreY - S.HalfWidth, S.CentreZ + S.HalfThick);
		const FVector RightTop(S.X, S.CentreY + S.HalfWidth, S.CentreZ + S.HalfThick);
		const FVector RightBottom(S.X, S.CentreY + S.HalfWidth, S.CentreZ - S.HalfThick);
		const FVector LeftBottom(S.X, S.CentreY - S.HalfWidth, S.CentreZ - S.HalfThick);
		AddQuad(LeftTop, RightTop, RightBottom, LeftBottom, FVector(bButt ? -1.0 : 1.0, 0.0, 0.0));
	}

	UPackage* const Package = GetTransientPackage();
	UStaticMesh* const Mesh = NewObject<UStaticMesh>(Package,
		MakeUniqueObjectName(Package, UStaticMesh::StaticClass(), FName(TEXT("SM_SnorkelerStickMK1"))), RF_Transient);
	// One slot. FStaticMaterial's imported-slot-name parameter only exists WITH_EDITORONLY_DATA (it is
	// what the polygon group's name is matched against in the editor), so it is set separately there.
	FStaticMaterial StickSlot(nullptr, FName(TEXT("Stick")));
#if WITH_EDITORONLY_DATA
	StickSlot.ImportedMaterialSlotName = FName(TEXT("Stick"));
#endif
	Mesh->GetStaticMaterials().Add(StickSlot);

	UStaticMesh::FBuildMeshDescriptionsParams Params;
	Params.bBuildSimpleCollision = false;   // decoration only: the pawn's parts have no collision
	Params.bFastBuild = true;
	Params.bCommitMeshDescription = false;
	TArray<const FMeshDescription*> Descriptions;
	Descriptions.Add(&Description);
	if (!Mesh->BuildFromMeshDescriptions(Descriptions, Params))
	{
		return nullptr;
	}

	// Shared by every swimmer for the life of the process.
	Mesh->AddToRoot();
	Cached = Mesh;
	return Mesh;
}
