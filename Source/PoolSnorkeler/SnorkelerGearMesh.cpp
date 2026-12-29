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

namespace
{
	UStaticMesh* SnkBuildFinBladeSlice(int32 S0, int32 S1, const FVector& Origin, const TCHAR* MeshName,
		bool bCapRoot = true, bool bCapTip = true, float RootOverlapCm = 0.f)
	{
		TArray<TArray<FVector>> Sections;
		for (int32 s = S0; s <= S1; ++s)
		{
			const float X = SnkBladeX[s] - ((s == S0) ? RootOverlapCm : 0.f);
			const float U = FMath::Clamp((X - 14.f) / 62.f, 0.f, 1.f);
			const float W = SnkBladeHalfW[s] * ((s == S0 && RootOverlapCm > 0.f) ? 0.992f : 1.f);
			const float HalfT = FMath::Lerp(0.30f, 0.09f, U) * ((s == S0 && RootOverlapCm > 0.f) ? 0.95f : 1.f);
			const float Rail = FMath::Max(HalfT, FMath::Lerp(0.55f, 0.10f, FMath::Clamp(U / 0.8f, 0.f, 1.f)));
			const float RailW = FMath::Min(0.9f, W * 0.2f);
			const float Z = SnkBladeZ(X);
			const float Yv[] = { -W, -W + RailW, -W + 2.f * RailW, W - 2.f * RailW, W - RailW, W,
			                      W - RailW, W - 2.f * RailW, -W + 2.f * RailW, -W + RailW };
			const float Zv[] = { 0.f, Rail, HalfT, HalfT, Rail, 0.f, -Rail, -HalfT, -HalfT, -Rail };
			TArray<FVector>& Sec = Sections.AddDefaulted_GetRef();
			for (int32 k = 0; k < 10; ++k) { Sec.Add(FVector(X, Yv[k], Z + Zv[k]) - Origin); }
		}
		FSnkGearWriter Wr(TEXT("Blade"));
		const int32 Count = Sections.Num();
		for (int32 s = 0; s + 1 < Count; ++s)
		{
			const int32 gs = S0 + s;
			const FVector Mid = (FVector(SnkBladeX[gs], 0.f, SnkBladeZ(SnkBladeX[gs]))
				+ FVector(SnkBladeX[gs + 1], 0.f, SnkBladeZ(SnkBladeX[gs + 1]))) * 0.5 - Origin;
			for (int32 k = 0; k < 10; ++k)
			{
				const int32 k1 = (k + 1) % 10;
				const FVector A = Sections[s][k], B = Sections[s + 1][k], C = Sections[s + 1][k1], D = Sections[s][k1];
				const FVector Facing = (A + B + C + D) * 0.25 - Mid;
				Wr.FlatQuad(A, B, C, D, FVector(0.0, Facing.Y, Facing.Z * 6.0), 1.f / 80.f);
			}
		}
		if (bCapRoot)
		{
			const TArray<FVector>& Sec = Sections[0];
			for (int32 k = 1; k + 1 < 10; ++k) { Wr.FlatQuad(Sec[0], Sec[k], Sec[k + 1], Sec[k + 1], FVector(-1.0, 0.0, 0.0), 1.f / 80.f); }
		}
		if (bCapTip)
		{
			const TArray<FVector>& Sec = Sections.Last();
			for (int32 k = 1; k + 1 < 10; ++k) { Wr.FlatQuad(Sec[0], Sec[k], Sec[k + 1], Sec[k + 1], FVector(1.0, 0.0, 0.0), 1.f / 80.f); }
		}
		return Wr.Finish(MeshName);
	}
}

UStaticMesh* SnorkelerGearMesh::GetFinBlade()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }
	return Cached = SnkBuildFinBladeSlice(0, UE_ARRAY_COUNT(SnkBladeX) - 1, FVector::ZeroVector, TEXT("SM_SnorkelerFinBlade"));
}

FVector SnorkelerGearMesh::GetFinBladeProximalHinge()
{
	return FVector(18.f, 0.f, SnkBladeZ(18.f));
}

FVector SnorkelerGearMesh::GetFinBladeDistalHinge()
{
	return FVector(44.f - 18.f, 0.f, SnkBladeZ(44.f) - SnkBladeZ(18.f));
}

UStaticMesh* SnorkelerGearMesh::GetFinBladeProximal()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }
	return Cached = SnkBuildFinBladeSlice(0, 5, GetFinBladeProximalHinge(), TEXT("SM_SnorkelerFinBladeProx"), true, false, 0.f);
}

UStaticMesh* SnorkelerGearMesh::GetFinBladeDistal()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }
	return Cached = SnkBuildFinBladeSlice(5, UE_ARRAY_COUNT(SnkBladeX) - 1, FVector(44.f, 0.f, SnkBladeZ(44.f)), TEXT("SM_SnorkelerFinBladeDist"), false, true, 1.4f);
}

namespace
{
	// ---------------------------------------------------------------------------------------------
	// Mask geometry in the skull frame. The generated head (SnorkelerBodyMesh) is 16.4 cm across with
	// the face at X ~9.3 at the eyes and the nose tip at X ~10.9, Z -3.5; the cap covers the brow.
	// Outline (Y, Z) of the frame seen from the front: a rounded, slightly wider-at-the-top rectangle
	// 15.6 cm across and ~8 cm tall with a pocket dipping down over the nose.
	// ---------------------------------------------------------------------------------------------
	constexpr int32 SnkMaskNP = 64;
	constexpr float SnkMaskCentreZ = 1.0f;

	FVector2D SnkMaskOutline(int32 j, float Scale)
	{
		const float T = 2.f * UE_PI * j / SnkMaskNP;
		const bool bTop = FMath::Sin(T) >= 0.f;
		// Points at even angles round the middle, not SnkSuperEllipse's: those thin out at the nose.
		constexpr float Power = 3.4f;
		const float DirY = FMath::Cos(T), DirZ = FMath::Sin(T);
		const float R = FMath::Pow(FMath::Pow(FMath::Abs(DirY) / 7.8f, Power) + FMath::Pow(FMath::Abs(DirZ) / (bTop ? 4.4f : 3.4f), Power), -1.f / Power);
		FVector2D Q(DirY * R, DirZ * R);
		if (!bTop)
		{
			// Smooth rounded nose pocket: lower edge dips ~2.15 cm in the middle with a broad Gaussian bell.
			Q.Y -= 2.15f * FMath::Exp(-FMath::Square(Q.X / 2.95f));
		}
		return FVector2D(Q.X * Scale, SnkMaskCentreZ + Q.Y * Scale);
	}

	/** Low-volume skirt seated cleanly into the face and sleek front bezel with a smooth rounded nose pocket. */
	float SnkMaskBackX(float Y)  { return 6.2f - 4.7f * FMath::Square(Y / 7.8f); }
	float SnkMaskFrontX(float Y) { return 11.15f - 2.05f * FMath::Square(Y / 7.8f); }
	float SnkMaskNoseBump(float Y, float Z)
	{
		const float Lat = FMath::Exp(-FMath::Square(Y / 2.95f));
		const float Vert = 1.f - FMath::SmoothStep(-2.4f, 0.8f, Z);
		return 0.85f * Lat * Vert;
	}
	float SnkMaskSurfaceX(float Y, float Z) { return SnkMaskFrontX(Y) + SnkMaskNoseBump(Y, Z); }
	FVector SnkMaskSurfaceNormal(float Y, float Z)
	{
		constexpr float E = 0.15f;
		const float dXdY = (SnkMaskSurfaceX(Y + E, Z) - SnkMaskSurfaceX(Y - E, Z)) / (2.f * E);
		const float dXdZ = (SnkMaskSurfaceX(Y, Z + E) - SnkMaskSurfaceX(Y, Z - E)) / (2.f * E);
		return FVector(1.0, -dXdY, -dXdZ).GetSafeNormal();
	}

	/** Lens outline: one lobe each side of the nose bridge. The point of it in the direction (DirY, DirZ)
	    from the lens's middle. Side = -1 / +1. */
	FVector2D SnkLensMiddle(float Side) { return FVector2D(Side * 3.85f, SnkMaskCentreZ + 0.70f); }
	FVector2D SnkLensOutline(float Side, float DirY, float DirZ)
	{
		constexpr float Power = 3.2f;
		const float Sum = FMath::Pow(FMath::Abs(DirY) / 3.25f, Power) + FMath::Pow(FMath::Abs(DirZ) / 2.55f, Power);
		const float R = FMath::Pow(FMath::Max(Sum, 1.e-9f), -1.f / Power);
		const FVector2D Middle = SnkLensMiddle(Side);
		return FVector2D(Middle.X + DirY * R, Middle.Y + DirZ * R);
	}

	FVector SnkMaskFrontNormal(float Y) { return FVector(1.0, 2.0 * 2.05 * Y / (7.8 * 7.8), 0.0).GetSafeNormal(); }
}

UStaticMesh* SnorkelerGearMesh::GetMaskFrame()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	// Low-volume skirt rings hugging the face (D 0) to the sleek front bezel (D 1).
	const float Depths[] = { 0.f, 0.35f, 0.75f, 1.f };
	const float Scales[] = { 1.00f, 1.00f, 0.99f, 0.97f };
	TArray<TArray<FVector>> Rings;
	TArray<FVector> Inside;
	for (int32 i = 0; i < UE_ARRAY_COUNT(Depths); ++i)
	{
		TArray<FVector>& Ring = Rings.AddDefaulted_GetRef();
		for (int32 j = 0; j < SnkMaskNP; ++j)
		{
			const FVector2D Q = SnkMaskOutline(j, Scales[i]);
			const float FrontX = SnkMaskSurfaceX(Q.X, Q.Y);
			const float Brow = FMath::SmoothStep(2.6f, 4.8f, static_cast<float>(Q.Y));
			// The upper seal turns inward under the cap rather than running tangent to its brow.
			const float Depth = FMath::Lerp(Depths[i], FMath::Square(Depths[i]), Brow);
			Ring.Add(FVector(FMath::Lerp(SnkMaskBackX(Q.X), FrontX, Depth), Q.X, Q.Y));
		}
		Inside.Add(FVector(FMath::Lerp(SnkMaskBackX(0.f), SnkMaskFrontX(0.f), Depths[i]) - 2.6f, 0.f, SnkMaskCentreZ));
	}
	FSnkGearWriter W(TEXT("Frame"));
	// Open at the face (it is pressed into the skin there), closed across the front by the bezel.
	SnkGearLoft(W, Rings, Inside, 1.f / 16.f, false, false);
	// Bezel: the front face with an opening for each lens, so the eyes show through the glass. Each half
	// is a strip from the front ring (closed down the middle of the bridge) to that side's lens outline,
	// pairing every point with the outline point in the same direction from the lens's middle.
	const TArray<FVector>& Front = Rings.Last();
	const FVector Facing(1.0, 0.0, 0.0);
	constexpr float RimDepth = 0.45f;
	constexpr int32 BridgeSteps = 10;
	for (const float Side : { -1.f, 1.f })
	{
		TArray<FVector> Outer;
		const int32 Quarter = SnkMaskNP / 4;    // j Quarter is the top of the bridge, 3 Quarter the bottom
		for (int32 Step = 0; Step <= SnkMaskNP / 2; ++Step)
		{
			const int32 j = (Side > 0.f) ? (3 * Quarter + Step) % SnkMaskNP : 3 * Quarter - Step;
			Outer.Add(Front[j]);
		}
		const FVector Top = Outer.Last();
		const FVector Bottom = Outer[0];
		for (int32 Step = 1; Step < BridgeSteps; ++Step)
		{
			FVector BP = FMath::Lerp(Top, Bottom, static_cast<float>(Step) / BridgeSteps);
			BP.X = SnkMaskSurfaceX(BP.Y, BP.Z);
			Outer.Add(BP);
		}
		const FVector2D Middle = SnkLensMiddle(Side);
		const int32 Num = Outer.Num();
		for (int32 Index = 0; Index < Num; ++Index)
		{
			const FVector& P0 = Outer[Index];
			const FVector& P1 = Outer[(Index + 1) % Num];
			const FVector2D L0 = SnkLensOutline(Side, P0.Y - Middle.X, P0.Z - Middle.Y);
			const FVector2D L1 = SnkLensOutline(Side, P1.Y - Middle.X, P1.Z - Middle.Y);
			const FVector Q0(SnkMaskFrontX(L0.X), L0.X, L0.Y), Q1(SnkMaskFrontX(L1.X), L1.X, L1.Y);
			// Mid-bezel ring sampled on SnkMaskSurfaceX eliminates the diagonal V-crease across the nose pocket.
			FVector M0 = (P0 + Q0) * 0.5; M0.X = SnkMaskSurfaceX(M0.Y, M0.Z);
			FVector M1 = (P1 + Q1) * 0.5; M1.X = SnkMaskSurfaceX(M1.Y, M1.Z);
			const FVertexInstanceID A  = W.Vertex(P0, SnkMaskSurfaceNormal(P0.Y, P0.Z), FVector2D(0, 0));
			const FVertexInstanceID B  = W.Vertex(P1, SnkMaskSurfaceNormal(P1.Y, P1.Z), FVector2D(1, 0));
			const FVertexInstanceID MA = W.Vertex(M0, SnkMaskSurfaceNormal(M0.Y, M0.Z), FVector2D(0, 0.5));
			const FVertexInstanceID MB = W.Vertex(M1, SnkMaskSurfaceNormal(M1.Y, M1.Z), FVector2D(1, 0.5));
			const FVertexInstanceID C  = W.Vertex(Q1, SnkMaskFrontNormal(Q1.Y), FVector2D(1, 1));
			const FVertexInstanceID D  = W.Vertex(Q0, SnkMaskFrontNormal(Q0.Y), FVector2D(0, 1));
			W.Tri(A,  B,  MB, P0, P1, M1, Facing);
			W.Tri(A,  MB, MA, P0, M1, M0, Facing);
			W.Tri(MA, MB, C,  M0, M1, Q1, Facing);
			W.Tri(MA, C,  D,  M0, Q1, Q0, Facing);
			// The opening's edge, going in.
			const FVector In(RimDepth, 0.0, 0.0);
			W.FlatQuad(Q0, Q1, Q1 - In, Q0 - In, FVector(0.0, Middle.X - Q0.Y, Middle.Y - Q0.Z), 1.f / 16.f);
		}
	}
	// The inside of the skirt, seen through the glass.
	for (int32 j = 0; j < SnkMaskNP; ++j)
	{
		const FVector2D F0 = SnkMaskOutline(j, 0.95f), F1 = SnkMaskOutline((j + 1) % SnkMaskNP, 0.95f);
		const FVector2D B0 = SnkMaskOutline(j, 1.01f), B1 = SnkMaskOutline((j + 1) % SnkMaskNP, 1.01f);
		W.FlatQuad(FVector(SnkMaskSurfaceX(F0.X, F0.Y) - 0.1f, F0.X, F0.Y), FVector(SnkMaskSurfaceX(F1.X, F1.Y) - 0.1f, F1.X, F1.Y),
			FVector(SnkMaskBackX(B1.X), B1.X, B1.Y), FVector(SnkMaskBackX(B0.X), B0.X, B0.Y),
			FVector(0.0, -F0.X, SnkMaskCentreZ - F0.Y), 1.f / 16.f);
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
		// A hair inside the bezel, and a little larger than its opening.
		auto At = [](const FVector2D& Q) { return FVector(SnkMaskFrontX(Q.X) - 0.12f, Q.X, Q.Y); };
		const FVector2D HubQ = SnkLensMiddle(Side);
		const FVector Hub = At(HubQ);
		const FVertexInstanceID HubId = W.Vertex(Hub, SnkMaskFrontNormal(HubQ.X), FVector2D(0.5, 0.5));
		auto Rim = [Side, &HubQ](int32 j)
		{
			const float T = 2.f * UE_PI * j / N;
			const FVector2D Q = SnkLensOutline(Side, FMath::Cos(T), FMath::Sin(T));
			return FVector2D(HubQ.X + (Q.X - HubQ.X) * 1.02f, HubQ.Y + (Q.Y - HubQ.Y) * 1.02f);
		};
		for (int32 j = 0; j < N; ++j)
		{
			const FVector2D Q0 = Rim(j), Q1 = Rim((j + 1) % N);
			const FVector P0 = At(Q0), P1 = At(Q1);
			const FVertexInstanceID A = W.Vertex(P0, SnkMaskFrontNormal(Q0.X), FVector2D(0, 0));
			const FVertexInstanceID B = W.Vertex(P1, SnkMaskFrontNormal(Q1.X), FVector2D(1, 0));
			W.Tri(HubId, A, B, Hub, P0, P1, FVector(1.0, 0.0, 0.0));
		}
	}
	return Cached = W.Finish(TEXT("SM_SnorkelerMaskLens"));
}

namespace
{
	// The cap follows the skull (SnorkelerHeadMesh.cpp: an ellipsoid at (-1, 0, 4.15), radii 10.1 x 7.85 x
	// 8.7) half a centimetre out.
	const FVector SnkCapCentre(-1.0, 0.0, 4.15);
	const FVector SnkCapRadii(10.65, 8.35, 9.2);

	/** Height of the cap's edge at an angle round the head (0 = front, pi = back): across the forehead under
	    the top of the mask, down in front of the ears, and round to the nape. */
	float SnkCapEdgeZ(float Around)
	{
		const float A = FMath::Abs(Around) * 180.f / UE_PI;
		auto Ease = [A](float From, float To) { const float T = FMath::Clamp((A - From) / (To - From), 0.f, 1.f); return T * T * (3.f - 2.f * T); };
		const float Brow = FMath::Lerp(4.42f, 3.55f, Ease(36.f, 58.f));
		return FMath::Lerp(FMath::Lerp(Brow, -1.8f, Ease(58.f, 82.f)), -4.6f, Ease(100.f, 140.f));
	}

	FVector SnkCapPoint(float Around, float Z, float Out)
	{
		const float S = FMath::Clamp((Z - static_cast<float>(SnkCapCentre.Z)) / static_cast<float>(SnkCapRadii.Z), -1.f, 1.f);
		const float C = FMath::Sqrt(FMath::Max(1.f - S * S, 0.f));
		return FVector(SnkCapCentre.X + (SnkCapRadii.X + Out) * C * FMath::Cos(Around), (SnkCapRadii.Y + Out) * C * FMath::Sin(Around), Z);
	}
}

UStaticMesh* SnorkelerGearMesh::GetCap()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	constexpr int32 Around = 44;
	constexpr int32 Steps = 8;
	FSnkGearWriter W(TEXT("Cap"));
	auto Normal = [](const FVector& P)
	{
		return FVector((P.X - SnkCapCentre.X) / (SnkCapRadii.X * SnkCapRadii.X), P.Y / (SnkCapRadii.Y * SnkCapRadii.Y),
			(P.Z - SnkCapCentre.Z) / (SnkCapRadii.Z * SnkCapRadii.Z)).GetSafeNormal();
	};
	const FVector Crown(SnkCapCentre.X, 0.0, SnkCapCentre.Z + SnkCapRadii.Z);
	const FVertexInstanceID CrownId = W.Vertex(Crown, FVector::UpVector, FVector2D(0.5, 0.5));
	TArray<FVector> Last, Ring;
	TArray<FVertexInstanceID> LastIds, Ids;
	for (int32 Step = 1; Step <= Steps + 1; ++Step)
	{
		Ring.Reset();
		Ids.Reset();
		const bool bTurnedIn = (Step > Steps);     // the edge's thickness, in to the skin
		for (int32 j = 0; j < Around; ++j)
		{
			const float T = 2.f * UE_PI * j / Around;
			const float Low = FMath::Asin((SnkCapEdgeZ(j <= Around / 2 ? T : T - 2.f * UE_PI) - static_cast<float>(SnkCapCentre.Z)) / static_cast<float>(SnkCapRadii.Z));
			const float Lat = FMath::Lerp(0.5f * UE_PI, Low, static_cast<float>(FMath::Min(Step, Steps)) / Steps);
			FVector P = SnkCapPoint(T, static_cast<float>(SnkCapCentre.Z) + static_cast<float>(SnkCapRadii.Z) * FMath::Sin(Lat), 0.f);
			const FVector N = Normal(P);
			if (bTurnedIn) { P = P - N * 0.9; }
			Ring.Add(P);
			Ids.Add(W.Vertex(P, bTurnedIn ? FVector(N.X * 0.3, N.Y * 0.3, -1.0) : N, FVector2D(static_cast<float>(j) / Around, static_cast<float>(Step) / Steps)));
		}
		for (int32 j = 0; j < Around; ++j)
		{
			const int32 j1 = (j + 1) % Around;
			if (Step == 1)
			{
				W.Tri(CrownId, Ids[j], Ids[j1], Crown, Ring[j], Ring[j1], FVector::UpVector);
				continue;
			}
			const FVector Facing = bTurnedIn ? FVector(0.0, 0.0, -1.0) : Normal((Last[j] + Ring[j1]) * 0.5);
			W.Tri(LastIds[j], Ids[j], Ids[j1], Last[j], Ring[j], Ring[j1], Facing);
			W.Tri(LastIds[j], Ids[j1], LastIds[j1], Last[j], Ring[j1], Last[j1], Facing);
		}
		Last = Ring;
		LastIds = Ids;
	}
	return Cached = W.Finish(TEXT("SM_SnorkelerCap"));
}

UStaticMesh* SnorkelerGearMesh::GetMaskStrap()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	// A band over the cap from one side of the frame round the back to the other.
	constexpr int32 Steps = 22;
	const float From = 64.f * UE_PI / 180.f;
	FSnkGearWriter W(TEXT("Strap"));
	TArray<TArray<FVector>> Rings;
	TArray<FVector> Inside;
	for (int32 i = 0; i <= Steps; ++i)
	{
		const float T = FMath::Lerp(From, 2.f * UE_PI - From, static_cast<float>(i) / Steps);
		const float Front = FMath::Max(FMath::Cos(T) / FMath::Cos(From), 0.f);     // 1 at the frame, 0 from the ears back
		const float Middle = FMath::Lerp(3.4f, 1.7f, Front);
		const float Half = FMath::Lerp(1.35f, 0.9f, Front);
		TArray<FVector>& Ring = Rings.AddDefaulted_GetRef();
		for (int32 Corner = 0; Corner < 4; ++Corner)
		{
			const float Out = 0.95f * Front + ((Corner == 0 || Corner == 3) ? 0.38f : -0.1f);
			Ring.Add(SnkCapPoint(T, Middle + ((Corner < 2) ? Half : -Half), Out));
		}
		Inside.Add((Ring[0] + Ring[1] + Ring[2] + Ring[3]) * 0.25);
	}
	SnkGearLoft(W, Rings, Inside, 1.f / 30.f, true, true);
	return Cached = W.Finish(TEXT("SM_SnorkelerMaskStrap"));
}

UStaticMesh* SnorkelerGearMesh::GetSnorkelBend()
{
	static UStaticMesh* Cached = nullptr;
	if (Cached && IsValid(Cached)) { return Cached; }
	if (!FApp::CanEverRender()) { return nullptr; }

	// Slimmer mouthpiece seated directly between the lips (Z ~-6.1), curving cleanly round the cheek.
	struct FSnkBendPoint { FVector P; float Wide, Tall; };
	const FSnkBendPoint Path[] =
	{
		{ FVector(7.4, 0.0, -6.05),   1.35f, 0.34f },
		{ FVector(8.8, 0.0, -6.05),   1.30f, 0.42f },
		{ FVector(9.3, 0.0, -6.10),   1.40f, 0.68f },
		{ FVector(10.0, -0.5, -6.25), 1.08f, 0.80f },
		{ FVector(10.6, -1.8, -6.45), 0.96f, 0.92f },
		{ FVector(10.6, -4.0, -6.45), 0.98f, 0.98f },
		{ FVector(9.6, -6.8, -6.05),  1.00f, 1.00f },
		{ FVector(7.7, -9.2, -4.90),  1.00f, 1.00f },
		{ FVector(5.6, -10.8, -3.10), 1.00f, 1.00f },
		{ FVector(4.4, -11.4, -0.90), 0.98f, 0.98f },
		{ FVector(4.0, -11.5, 1.20),  0.96f, 0.96f },
	};
	constexpr int32 Num = UE_ARRAY_COUNT(Path);
	constexpr int32 Around = 12;
	FSnkGearWriter W(TEXT("Snorkel"));
	TArray<TArray<FVector>> Rings;
	TArray<FVector> Inside;
	FVector Across(0.0, 1.0, 0.0);
	for (int32 i = 0; i < Num; ++i)
	{
		const FVector Along = (Path[FMath::Min(i + 1, Num - 1)].P - Path[FMath::Max(i - 1, 0)].P).GetSafeNormal();
		// Carry the cross-section's axis along the path so the tube never twists.
		Across = (Across - Along * FVector::DotProduct(Across, Along)).GetSafeNormal();
		const FVector Up = FVector::CrossProduct(Along, Across);
		TArray<FVector>& Ring = Rings.AddDefaulted_GetRef();
		for (int32 j = 0; j < Around; ++j)
		{
			const float T = 2.f * UE_PI * j / Around;
			Ring.Add(Path[i].P + Across * (Path[i].Wide * FMath::Cos(T)) + Up * (Path[i].Tall * FMath::Sin(T)));
		}
		Inside.Add(Path[i].P);
	}
	SnkGearLoft(W, Rings, Inside, 1.f / 30.f, true, true);
	return Cached = W.Finish(TEXT("SM_SnorkelerBend"));
}
