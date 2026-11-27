#include "SnorkelerGearMesh.h"

#include "Engine/StaticMesh.h"
#include "MeshDescription.h"
#include "MeshDescriptionBuilder.h"
#include "StaticMeshAttributes.h"
#include "Misc/App.h"
#include "UObject/Package.h"

// ---------------------------------------------------------------------------
// Worn kit, generated (docs: CLAUDE.md "Procedural body", the kit paragraph).
//
// The fins used to be a cylinder for the foot pocket and two flat boxes for the blade, and the mask a
// solid box with a thinner box for the lens - the parts that read most as "primitives" once the body
// itself became a smooth skinned mesh. These are the same parts as real shapes:
//   * the foot pocket is a loft of rounded (superellipse) rings that follows the generated foot from
//     the heel to past the toes, smooth-shaded like rubber;
//   * the blade is a thin plate extruded along a centre line that bends progressively toward the sole
//     (freediving blades sit ~20 deg off the foot and flex further at the tip), tapering in thickness,
//     with side rails that fade out along the blade and a rounded tip;
//   * the mask is a low-volume twin-lens frame: a skirt lofted from a curve that wraps the face back
//     to a slightly curved front, with a nose pocket, a bezel across the front, and two lens panes.
// All in the joint frames the old primitives hung from, so ResolveBodyShapes only has to reset the
// part to the frame origin at unit scale.
// ---------------------------------------------------------------------------
namespace
{
	// Prefixed names: UBT unity-builds the module into one translation unit.

	/** Mesh description + builder with shared (smooth) or per-face (flat) vertices, one polygon group. */
	struct FSnkGearWriter
	{
		FMeshDescription Description;
		FMeshDescriptionBuilder Builder;
		FPolygonGroupID Group;
		FName Slot;

		explicit FSnkGearWriter(const TCHAR* InSlot)
			: Slot(InSlot)
		{
			FStaticMeshAttributes Attributes(Description);
			Attributes.Register();
			Builder.SetMeshDescription(&Description);
			Builder.EnablePolyGroups();
			Builder.SetNumUVLayers(1);
			Group = Builder.AppendPolygonGroup(Slot);
		}

		FVertexInstanceID Vertex(const FVector& P, const FVector& N, const FVector2D& UV)
		{
			FVector Normal = N.GetSafeNormal();
			if (Normal.IsNearlyZero()) { Normal = FVector::UpVector; }
			FVector Tangent = FVector::ForwardVector - Normal * FVector::DotProduct(FVector::ForwardVector, Normal);
			if (!Tangent.Normalize()) { Tangent = FVector::RightVector; }
			const FVertexInstanceID I = Builder.AppendInstance(Builder.AppendVertex(P));
			Builder.SetInstanceTangentSpace(I, Normal, Tangent, 1.f);
			Builder.SetInstanceUV(I, UV, 0);
			return I;
		}

		/** Triangle whose front face looks along Facing, whatever order the corners come in. UE draws
		    (a, b, c) front-facing when Cross(b - a, c - a) points AWAY from the normal (the convention
		    SnorkelerStickMesh and UKismetProceduralMeshLibrary::GenerateBoxMesh follow). */
		void Tri(FVertexInstanceID A, FVertexInstanceID B, FVertexInstanceID C,
			const FVector& PA, const FVector& PB, const FVector& PC, const FVector& Facing)
		{
			const double D = FVector::DotProduct(FVector::CrossProduct(PB - PA, PC - PA), Facing);
			if (D > 0.0) { Builder.AppendTriangle(A, C, B, Group); }
			else         { Builder.AppendTriangle(A, B, C, Group); }
		}

		/** Flat-shaded quad (own vertices), corners in order round it. */
		void FlatQuad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Facing, float UVScale)
		{
			FVector N = FVector::CrossProduct(C - A, D - B).GetSafeNormal();
			if (FVector::DotProduct(N, Facing) < 0.0) { N = -N; }
			if (N.IsNearlyZero()) { N = Facing.GetSafeNormal(); }
			auto UV = [UVScale](const FVector& P) { return FVector2D(P.X * UVScale, P.Y * UVScale); };
			const FVertexInstanceID IA = Vertex(A, N, UV(A));
			const FVertexInstanceID IB = Vertex(B, N, UV(B));
			const FVertexInstanceID IC = Vertex(C, N, UV(C));
			const FVertexInstanceID ID = Vertex(D, N, UV(D));
			Tri(IA, IB, IC, A, B, C, N);
			Tri(IA, IC, ID, A, C, D, N);
		}

		UStaticMesh* Finish(const TCHAR* MeshName)
		{
			UPackage* const Package = GetTransientPackage();
			UStaticMesh* const Mesh = NewObject<UStaticMesh>(Package,
				MakeUniqueObjectName(Package, UStaticMesh::StaticClass(), FName(MeshName)), RF_Transient);
			FStaticMaterial MaterialSlot(nullptr, Slot);
#if WITH_EDITORONLY_DATA
			MaterialSlot.ImportedMaterialSlotName = Slot;
#endif
			Mesh->GetStaticMaterials().Add(MaterialSlot);
			UStaticMesh::FBuildMeshDescriptionsParams Params;
			Params.bBuildSimpleCollision = false;   // decoration only: the pawn's parts have no collision
			Params.bFastBuild = true;
			Params.bCommitMeshDescription = false;
			TArray<const FMeshDescription*> Descriptions;
			Descriptions.Add(&Description);
			if (!Mesh->BuildFromMeshDescriptions(Descriptions, Params)) { return nullptr; }
			Mesh->AddToRoot();   // shared by every swimmer for the life of the process
			return Mesh;
		}
	};

	/**
	 * Smooth loft: Rings[i][j] is point j of ring i (every ring the same count, closed round j),
	 * Inside[i] a point inside ring i. Normals are the area-weighted face normals round each vertex,
	 * each face oriented away from the inside points of its two rings, so a ring that collapses to a
	 * pole still gets a correct cap. bCloseFirst / bCloseLast add a fan to the ring's inside point
	 * (for rings that do not already collapse).
	 */
	void SnkGearLoft(FSnkGearWriter& W, const TArray<TArray<FVector>>& Rings, const TArray<FVector>& Inside,
		float UVScale, bool bCloseFirst, bool bCloseLast)
	{
		const int32 NR = Rings.Num();
		if (NR < 2) { return; }
		const int32 NP = Rings[0].Num();
		TArray<FVector> Normals;
		Normals.SetNumZeroed(NR * NP);
		struct FTri { int32 A, B, C; FVector In; };
		TArray<FTri> Tris;
		auto P = [&Rings, NP](int32 Idx) { return Rings[Idx / NP][Idx % NP]; };
		for (int32 i = 0; i + 1 < NR; ++i)
		{
			const FVector In = (Inside[i] + Inside[i + 1]) * 0.5;
			for (int32 j = 0; j < NP; ++j)
			{
				const int32 j1 = (j + 1) % NP;
				Tris.Add({ i * NP + j, (i + 1) * NP + j, (i + 1) * NP + j1, In });
				Tris.Add({ i * NP + j, (i + 1) * NP + j1, i * NP + j1, In });
			}
		}
		for (const FTri& T : Tris)
		{
			const FVector PA = P(T.A), PB = P(T.B), PC = P(T.C);
			FVector N = FVector::CrossProduct(PB - PA, PC - PA);   // |N| = 2 x area: area weighting for free
			if (FVector::DotProduct(N, (PA + PB + PC) / 3.0 - T.In) < 0.0) { N = -N; }
			Normals[T.A] += N; Normals[T.B] += N; Normals[T.C] += N;
		}
		TArray<FVertexInstanceID> Ids;
		Ids.SetNum(NR * NP);
		for (int32 i = 0; i < NR; ++i)
		{
			for (int32 j = 0; j < NP; ++j)
			{
				const FVector Pos = Rings[i][j];
				Ids[i * NP + j] = W.Vertex(Pos, Normals[i * NP + j], FVector2D(Pos.X * UVScale, (float)j / NP));
			}
		}
		for (const FTri& T : Tris)
		{
			const FVector PA = P(T.A), PB = P(T.B), PC = P(T.C);
			if (FVector::CrossProduct(PB - PA, PC - PA).SizeSquared() < 1e-10) { continue; }   // pole slivers
			W.Tri(Ids[T.A], Ids[T.B], Ids[T.C], PA, PB, PC, (PA + PB + PC) / 3.0 - T.In);
		}
		for (const bool bFirst : { true, false })
		{
			if ((bFirst && !bCloseFirst) || (!bFirst && !bCloseLast)) { continue; }
			const int32 i = bFirst ? 0 : NR - 1;
			const int32 iNext = bFirst ? 1 : NR - 2;
			const FVector Facing = (Inside[i] - Inside[iNext]).GetSafeNormal();
			const FVertexInstanceID C = W.Vertex(Inside[i], Facing, FVector2D(0.5, 0.5));
			for (int32 j = 0; j < NP; ++j)
			{
				const int32 j1 = (j + 1) % NP;
				const FVertexInstanceID A = W.Vertex(Rings[i][j], Facing, FVector2D(0, 0));
				const FVertexInstanceID B = W.Vertex(Rings[i][j1], Facing, FVector2D(1, 0));
				W.Tri(C, A, B, Inside[i], Rings[i][j], Rings[i][j1], Facing);
			}
		}
	}

	/** Superellipse point: angle T, half-axes A (Y) and B (Z), exponent E (2 = ellipse, higher = squarer). */
	FVector2D SnkSuperEllipse(float T, float A, float B, float E)
	{
		const float C = FMath::Cos(T), S = FMath::Sin(T);
		const float Pw = 2.f / E;
		return FVector2D(A * FMath::Sign(C) * FMath::Pow(FMath::Abs(C), Pw), B * FMath::Sign(S) * FMath::Pow(FMath::Abs(S), Pw));
	}

	// ---------------------------------------------------------------------------------------------
	// Fin pocket. Rows: X, half-width, up, down, centre Z (ankle frame). The foot it covers (SnkFootRows):
	// heel X -3.8, top Z +1.0 at X 0, instep top -0.8 at X 4, ball 4.9 wide at X 13.5, sole ~-6.5, toes
	// at 20.8. The pocket clears it by ~0.5-1 cm everywhere and carries on past the toes into the blade.
	// ---------------------------------------------------------------------------------------------
	struct FSnkPocketRow { float X, HalfW, Up, Down, CentreZ; };
	const FSnkPocketRow SnkPocketRows[] = {
		{ -5.6f, 0.0f, 0.0f, 0.0f, -3.2f },   // heel pole
		{ -5.0f, 2.6f, 2.9f, 2.9f, -3.2f },
		{ -3.4f, 3.6f, 4.2f, 3.8f, -2.9f },   // round the heel
		{  0.0f, 4.1f, 4.9f, 4.4f, -2.7f },   // the mouth the ankle comes out of
		{  4.0f, 4.4f, 4.1f, 3.9f, -3.5f },   // instep
		{  9.0f, 5.0f, 3.5f, 3.3f, -4.3f },
		{ 13.5f, 5.7f, 2.8f, 2.7f, -5.0f },   // ball of the foot
		{ 17.5f, 5.4f, 2.4f, 2.3f, -5.3f },
		{ 21.0f, 4.8f, 1.9f, 1.9f, -5.5f },   // toes
		{ 24.0f, 4.2f, 1.1f, 1.2f, -5.8f },   // tapering into the blade root
		{ 25.2f, 0.0f, 0.0f, 0.0f, -5.9f },   // toe pole
	};

	// ---------------------------------------------------------------------------------------------
	// Blade. Stations along X with half-width; thickness and rails come from how far along it is.
	// ---------------------------------------------------------------------------------------------
	const float SnkBladeX[] =     { 14.f, 18.f, 23.f, 29.f, 36.f, 44.f, 52.f, 60.f, 67.f, 72.f, 74.5f, 76.f };
	const float SnkBladeHalfW[] = { 4.0f, 6.0f, 7.9f, 9.0f, 9.5f, 9.7f, 9.7f, 9.6f, 9.4f, 8.9f, 7.6f,  5.2f };

	/** Centre-line Z at X: starts under the toes and bends toward the sole ever more steeply. */
	float SnkBladeZ(float X)
	{
		const float U = FMath::Clamp((X - 14.f) / 62.f, 0.f, 1.f);
		// slope -0.14 at the root, -0.42 at the tip; integrated: z = z0 + L*(a*u + b*u^2.5/2.5)
		return -5.9f - 62.f * (0.14f * U + 0.28f * FMath::Pow(U, 2.5f) / 2.5f);
	}
}

UStaticMesh* SnorkelerGearMesh::GetFinPocket()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	constexpr int32 NP = 16;
	TArray<TArray<FVector>> Rings;
	TArray<FVector> Inside;
	for (const FSnkPocketRow& R : SnkPocketRows)
	{
		TArray<FVector>& Ring = Rings.AddDefaulted_GetRef();
		for (int32 j = 0; j < NP; ++j)
		{
			const float T = 2.f * UE_PI * j / NP;
			const bool bTop = FMath::Sin(T) >= 0.f;
			const FVector2D Q = SnkSuperEllipse(T, R.HalfW, bTop ? R.Up : R.Down, 2.6f);
			Ring.Add(FVector(R.X, Q.X, R.CentreZ + Q.Y));
		}
		Inside.Add(FVector(R.X, 0.f, R.CentreZ));
	}
	// The pole rows sit on the axis; nudge their inside points outward along X so the cap faces point out.
	Inside[0].X += 1.0f;
	Inside.Last().X -= 1.0f;
	FSnkGearWriter W(TEXT("Pocket"));
	SnkGearLoft(W, Rings, Inside, 1.f / 30.f, false, false);
	return Cached = W.Finish(TEXT("SM_SnorkelerFinPocket"));
}

UStaticMesh* SnorkelerGearMesh::GetFinBlade()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	// Cross-section (Y, Z about the centre line), closed: flat faces between rails that stand proud of
	// the plate at both edges. Rails and thickness fade toward the tip, where a blade is thinnest.
	const int32 NS = UE_ARRAY_COUNT(SnkBladeX);
	TArray<TArray<FVector>> Sections;
	for (int32 s = 0; s < NS; ++s)
	{
		const float X = SnkBladeX[s];
		const float U = FMath::Clamp((X - 14.f) / 62.f, 0.f, 1.f);
		const float W = SnkBladeHalfW[s];
		const float HalfT = FMath::Lerp(0.30f, 0.09f, U);
		const float Rail = FMath::Max(HalfT, FMath::Lerp(0.55f, 0.10f, FMath::Clamp(U / 0.8f, 0.f, 1.f)));
		const float RailW = FMath::Min(0.9f, W * 0.2f);
		const float Z = SnkBladeZ(X);
		const float Yv[] = { -W, -W + RailW, -W + 2.f * RailW, W - 2.f * RailW, W - RailW, W,
		                      W - RailW, W - 2.f * RailW, -W + 2.f * RailW, -W + RailW };
		const float Zv[] = { 0.f, Rail, HalfT, HalfT, Rail, 0.f, -Rail, -HalfT, -HalfT, -Rail };
		TArray<FVector>& Sec = Sections.AddDefaulted_GetRef();
		for (int32 k = 0; k < 10; ++k) { Sec.Add(FVector(X, Yv[k], Z + Zv[k])); }
	}
	FSnkGearWriter Wr(TEXT("Blade"));
	for (int32 s = 0; s + 1 < NS; ++s)
	{
		const FVector Mid = (FVector(SnkBladeX[s], 0.f, SnkBladeZ(SnkBladeX[s])) + FVector(SnkBladeX[s + 1], 0.f, SnkBladeZ(SnkBladeX[s + 1]))) * 0.5;
		for (int32 k = 0; k < 10; ++k)
		{
			const int32 k1 = (k + 1) % 10;
			const FVector A = Sections[s][k], B = Sections[s + 1][k], C = Sections[s + 1][k1], D = Sections[s][k1];
			// Facing: away from the centre line, measured in the section plane.
			const FVector Facing = (A + B + C + D) * 0.25 - Mid;
			Wr.FlatQuad(A, B, C, D, FVector(0.0, Facing.Y, Facing.Z * 6.0), 1.f / 80.f);
		}
	}
	// End caps: the root is inside the pocket; the tip is the thin rounded end.
	for (const bool bTip : { false, true })
	{
		const TArray<FVector>& Sec = bTip ? Sections.Last() : Sections[0];
		const FVector Facing(bTip ? 1.0 : -1.0, 0.0, 0.0);
		for (int32 k = 1; k + 1 < 10; ++k) { Wr.FlatQuad(Sec[0], Sec[k], Sec[k + 1], Sec[k + 1], Facing, 1.f / 80.f); }
	}
	return Cached = Wr.Finish(TEXT("SM_SnorkelerFinBlade"));
}

namespace
{
	// ---------------------------------------------------------------------------------------------
	// Mask geometry in the skull frame. The generated head (SnorkelerBodyMesh) is 16.4 cm across with
	// the face at X ~9.3 at the eyes and the nose tip at X ~10.9, Z -3.5; the cap covers the brow.
	// Outline (Y, Z) of the frame seen from the front: a rounded, slightly wider-at-the-top rectangle
	// 15.6 cm across and ~8 cm tall with a pocket dipping down over the nose.
	// ---------------------------------------------------------------------------------------------
	constexpr int32 SnkMaskNP = 40;
	constexpr float SnkMaskCentreZ = 1.0f;

	FVector2D SnkMaskOutline(int32 j, float Scale)
	{
		const float T = 2.f * UE_PI * j / SnkMaskNP;
		const bool bTop = FMath::Sin(T) >= 0.f;
		FVector2D Q = SnkSuperEllipse(T, 7.8f, bTop ? 4.1f : 3.4f, 3.4f);
		if (!bTop)
		{
			// nose pocket: the lower edge dips ~2.3 cm in the middle
			Q.Y -= 2.3f * FMath::Exp(-FMath::Square(Q.X / 2.1f));
		}
		return FVector2D(Q.X * Scale, SnkMaskCentreZ + Q.Y * Scale);
	}

	/** Where the skirt meets the face (wraps back toward the ears) and where the front sits (a slight curve). */
	float SnkMaskBackX(float Y)  { return 8.2f - 4.6f * FMath::Square(Y / 7.8f); }
	float SnkMaskFrontX(float Y) { return 12.5f - 1.4f * FMath::Square(Y / 7.8f); }

	/** Lens outline: one lobe each side of the nose bridge. Side = -1 / +1. */
	FVector2D SnkLensOutline(int32 j, int32 N, float Side)
	{
		const float T = 2.f * UE_PI * j / N;
		const FVector2D Q = SnkSuperEllipse(T, 3.25f, 2.55f, 3.2f);
		return FVector2D(Side * 3.85f + Q.X, SnkMaskCentreZ + 0.75f + Q.Y);
	}
}

UStaticMesh* SnorkelerGearMesh::GetMaskFrame()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	// Skirt rings from the face (D 0, flared) to the front bezel (D 1).
	const float Depths[] = { 0.f, 0.35f, 0.75f, 1.f };
	const float Scales[] = { 1.07f, 1.04f, 1.0f, 0.975f };
	TArray<TArray<FVector>> Rings;
	TArray<FVector> Inside;
	for (int32 i = 0; i < UE_ARRAY_COUNT(Depths); ++i)
	{
		TArray<FVector>& Ring = Rings.AddDefaulted_GetRef();
		for (int32 j = 0; j < SnkMaskNP; ++j)
		{
			const FVector2D Q = SnkMaskOutline(j, Scales[i]);
			Ring.Add(FVector(FMath::Lerp(SnkMaskBackX(Q.X), SnkMaskFrontX(Q.X), Depths[i]), Q.X, Q.Y));
		}
		Inside.Add(FVector(FMath::Lerp(SnkMaskBackX(0.f), SnkMaskFrontX(0.f), Depths[i]) - 3.0f, 0.f, SnkMaskCentreZ));
	}
	FSnkGearWriter W(TEXT("Frame"));
	// Open at the face (it is pressed into the skin there), closed across the front by the bezel.
	SnkGearLoft(W, Rings, Inside, 1.f / 16.f, false, false);
	// Bezel: a fan from the middle of the bridge out to the front ring. The lenses sit a hair in front.
	const TArray<FVector>& Front = Rings.Last();
	const FVector Hub(SnkMaskFrontX(0.f), 0.f, SnkMaskCentreZ);
	const FVector Facing(1.0, 0.0, 0.0);
	const FVertexInstanceID HubId = W.Vertex(Hub, Facing, FVector2D(0.5, 0.5));
	for (int32 j = 0; j < SnkMaskNP; ++j)
	{
		const int32 j1 = (j + 1) % SnkMaskNP;
		const FVector N0 = FVector(1.0, 2.0 * 1.4 * Front[j].Y / (7.8 * 7.8), 0.0);
		const FVector N1 = FVector(1.0, 2.0 * 1.4 * Front[j1].Y / (7.8 * 7.8), 0.0);
		const FVertexInstanceID A = W.Vertex(Front[j], N0, FVector2D(0, 0));
		const FVertexInstanceID B = W.Vertex(Front[j1], N1, FVector2D(1, 0));
		W.Tri(HubId, A, B, Hub, Front[j], Front[j1], Facing);
	}
	return Cached = W.Finish(TEXT("SM_SnorkelerMaskFrame"));
}

UStaticMesh* SnorkelerGearMesh::GetMaskLens()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	constexpr int32 N = 24;
	FSnkGearWriter W(TEXT("Lens"));
	for (const float Side : { -1.f, 1.f })
	{
		auto At = [](const FVector2D& Q)
		{
			return FVector(SnkMaskFrontX(Q.X) + 0.18f, Q.X, Q.Y);
		};
		auto Nrm = [](const FVector2D& Q) { return FVector(1.0, 2.0 * 1.4 * Q.X / (7.8 * 7.8), 0.0); };
		const FVector2D HubQ(Side * 3.85f, SnkMaskCentreZ + 0.75f);
		const FVector Hub = At(HubQ);
		const FVertexInstanceID HubId = W.Vertex(Hub, Nrm(HubQ), FVector2D(0.5, 0.5));
		for (int32 j = 0; j < N; ++j)
		{
			const FVector2D Q0 = SnkLensOutline(j, N, Side), Q1 = SnkLensOutline((j + 1) % N, N, Side);
			const FVector P0 = At(Q0), P1 = At(Q1);
			const FVertexInstanceID A = W.Vertex(P0, Nrm(Q0), FVector2D(0, 0));
			const FVertexInstanceID B = W.Vertex(P1, Nrm(Q1), FVector2D(1, 0));
			W.Tri(HubId, A, B, Hub, P0, P1, FVector(1.0, 0.0, 0.0));
		}
	}
	return Cached = W.Finish(TEXT("SM_SnorkelerMaskLens"));
}
