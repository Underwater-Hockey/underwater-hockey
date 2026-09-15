#include "SnorkelerStickMesh.h"

#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "MeshDescriptionBuilder.h"
#include "StaticMeshAttributes.h"
#include "Misc/App.h"
#include "UObject/Package.h"

// ---------------------------------------------------------------------------
// The MK1 pusher (docs: CLAUDE.md "Procedural body", the pusher paragraph).
//
// The reference is Layer3D's MK1 (ebay item 155123242695): a single thin plate, no separate handle,
// guard or blade pieces. Seen edge-on it is a straight line with a small step where the handle meets
// the blade (the handle is the THICKER side of the step); seen face-on a narrow straight handle flows
// into a wider blade that bows away from the hook side and sweeps back into a rounded, upturned tip.
// The puck is played on the blade - see ASnorkelerCharacter::PuckCarryAlongStick. No dimensions are
// published, so the outline below is read off the product photos and scaled to the CMAS limit: 35 cm
// long, ~9 cm across the hook, 2 cm thick at the grip - inside the 350 x 100 x 50 mm box.
//
// The plate is extruded along its centre line in stations, each station a rectangle (centre Y,
// half-width, centre Z, half-thickness), with a quarter-round cap of stations at each end. Faces are
// flat-shaded quads (separate vertices per face) so the thin edges read crisply under the pool lights:
// ~60 stations x 4 faces = ~480 triangles.
// ---------------------------------------------------------------------------
namespace
{
	// Prefixed names: UBT unity-builds the module into one translation unit.

	constexpr int32 SnkStickCount = 10;
	/** Along the stick (cm, handle centre = 0). The first and last entries are where the rounded caps start. */
	const float SnkStickX[SnkStickCount]         = { -5.0f, -3.0f, 3.0f, 6.5f, 9.0f, 12.0f, 16.0f, 20.0f, 23.5f, 25.5f };
	/** Centre line across the stick (cm): the blade first bows AWAY from the hook (+Y), then sweeps back
	    past the handle line into the upturned tip on the hook side (-Y). The last turn is kept gentle
	    so the rounded tip grows out of the blade instead of reading as a separate bulb. */
	const float SnkStickCentreY[SnkStickCount]   = {  0.0f,  0.0f, 0.0f, 0.0f, 0.3f,  0.8f,  1.2f,  0.8f, -1.2f, -2.0f };
	/** Half the plate's width (cm): a 3 cm handle widening to a ~6 cm blade. */
	const float SnkStickHalfWidth[SnkStickCount] = {  1.5f,  1.5f, 1.5f, 1.5f, 1.9f,  2.5f,  2.9f,  3.1f,  3.1f,  3.0f };

	struct FSnkStickStation
	{
		float X = 0.f;
		float CentreY = 0.f;
		float HalfWidth = 0.f;
		float CentreZ = 0.f;
		float HalfThick = 0.f;
	};

	/** Catmull-Rom through (Xs[i], Ys[i]), clamped at both ends; Xs strictly increasing. */
	float SnkStickSpline(const float* Xs, const float* Ys, int32 Count, float At)
	{
		if (At <= Xs[0]) { return Ys[0]; }
		if (At >= Xs[Count - 1]) { return Ys[Count - 1]; }
		int32 Seg = 0;
		while (Seg < Count - 2 && At > Xs[Seg + 1]) { ++Seg; }
		const float T = (At - Xs[Seg]) / FMath::Max(KINDA_SMALL_NUMBER, Xs[Seg + 1] - Xs[Seg]);
		const float P0 = Ys[FMath::Max(Seg - 1, 0)];
		const float P1 = Ys[Seg];
		const float P2 = Ys[Seg + 1];
		const float P3 = Ys[FMath::Min(Seg + 2, Count - 1)];
		const float T2 = T * T;
		const float T3 = T2 * T;
		return 0.5f * ((2.f * P1) + (P2 - P0) * T + (2.f * P0 - 5.f * P1 + 4.f * P2 - P3) * T2
			+ (3.f * P1 - P0 - 3.f * P2 + P3) * T3);
	}

	float SnkStickSmoothStep(float Edge0, float Edge1, float Value)
	{
		const float T = FMath::Clamp((Value - Edge0) / (Edge1 - Edge0), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	/** A 2 cm thick handle centred on the grip, a 1.2 cm blade set 1.2 cm lower so it rides on the tile,
	    and a smooth step between them over X 6.5..11 - the small kink in the MK1's edge-on photo. */
	void SnkStickThickness(float At, float& OutCentreZ, float& OutHalfThick)
	{
		const float Blend = SnkStickSmoothStep(6.5f, 11.f, At);
		OutCentreZ = FMath::Lerp(0.f, -1.2f, Blend);
		OutHalfThick = FMath::Lerp(1.0f, 0.6f, Blend);
	}

	FSnkStickStation SnkStickMakeStation(float StationX, float WidthScale, float SampleX)
	{
		FSnkStickStation Station;
		Station.X = StationX;
		Station.CentreY = SnkStickSpline(SnkStickX, SnkStickCentreY, SnkStickCount, SampleX);
		Station.HalfWidth = SnkStickSpline(SnkStickX, SnkStickHalfWidth, SnkStickCount, SampleX) * WidthScale;
		SnkStickThickness(SampleX, Station.CentreZ, Station.HalfThick);
		return Station;
	}

	void SnkStickBuildStations(TArray<FSnkStickStation>& Out)
	{
		const float ButtX = SnkStickX[0];
		const float TipX = SnkStickX[SnkStickCount - 1];
		const int32 CapSteps = 5;

		// Rounded butt: a quarter circle of the handle's half-width behind the first station.
		const float ButtRadius = SnkStickHalfWidth[0];
		for (int32 CapStep = CapSteps; CapStep >= 1; --CapStep)
		{
			const float Angle = UE_HALF_PI * static_cast<float>(CapStep) / static_cast<float>(CapSteps);
			Out.Add(SnkStickMakeStation(ButtX - ButtRadius * FMath::Sin(Angle), FMath::Cos(Angle), ButtX));
		}

		const float BodySpacing = 0.75f;
		const int32 BodySteps = FMath::Max(1, FMath::CeilToInt((TipX - ButtX) / BodySpacing));
		for (int32 BodyStep = 0; BodyStep <= BodySteps; ++BodyStep)
		{
			const float StationX = FMath::Lerp(ButtX, TipX, static_cast<float>(BodyStep) / static_cast<float>(BodySteps));
			Out.Add(SnkStickMakeStation(StationX, 1.f, StationX));
		}

		// Rounded tip: a quarter circle of the blade's end half-width past the last station.
		const float TipRadius = SnkStickHalfWidth[SnkStickCount - 1];
		for (int32 CapStep = 1; CapStep <= CapSteps; ++CapStep)
		{
			const float Angle = UE_HALF_PI * static_cast<float>(CapStep) / static_cast<float>(CapSteps);
			Out.Add(SnkStickMakeStation(TipX + TipRadius * FMath::Sin(Angle), FMath::Cos(Angle), TipX));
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
			// Stations are 0.75 cm apart along the body, so every other one is plenty for a floor test;
			// the last (the very end of the tip cap) is always kept, the first is the end of the butt cap.
			if (Index % 2 != 0 && Index != Stations.Num() - 1) { continue; }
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
