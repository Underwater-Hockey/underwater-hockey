// Checks for harness.cpp (included there, not compiled on its own). They hold the generated swimmer to
// what the rest of the game assumes of it: a sound surface, the triangle budget, and kit that still fits.
#include <chrono>

static int GFailures = 0;
#define EXPECT(Cond, ...) do { if (!(Cond)) { ++GFailures; printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #Cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct FCase { FSnkBodyBuildOptions O; std::string Name; };

static std::vector<FCase> AllCases()
{
	std::vector<FCase> Out;
	for (int Tier = 0; Tier < 3; ++Tier)
	{
		for (int Bits = 0; Bits < 32; ++Bits)
		{
			for (int Build = 0; Build < (int)ESnkBuild::Count; ++Build)
			{
				FCase C;
				C.O.Tier = Tier; C.O.bFemale = Bits & 1; C.O.bReferee = Bits & 2; C.O.bSuitCoversTorso = Bits & 4;
				C.O.bLeftHanded = Bits & 8; C.O.bFine = Bits & 16; C.O.Build = Build;
				if (C.O.bFine && Tier > 0) { continue; }
				char Buf[96];
				snprintf(Buf, sizeof(Buf), "tier%d%s%s%s%s%s build%d", Tier, C.O.bFine ? " fine" : "", C.O.bFemale ? " female" : " male",
					C.O.bReferee ? " referee" : "", C.O.bSuitCoversTorso ? " fullsuit" : "", C.O.bLeftHanded ? " left" : "", Build);
				C.Name = Buf;
				Out.push_back(C);
			}
		}
	}
	return Out;
}

/** Parallel arrays, unit normals facing the same way as the triangles, and no open edges. */
static void CheckSurface(const FSnkBodyMesh& Mesh, const std::string& Name)
{
	std::map<std::array<long, 3>, int> Weld;
	std::map<std::pair<int, int>, int> Edges;
	double Against = 0, Total = 0;
	for (const FSnkMeshSection& S : Mesh.Sections)
	{
		const int32 N = S.Positions.Num();
		EXPECT(S.Normals.Num() == N && S.KeyIndex.Num() == N && S.Colors.Num() == N, "%s", Name.c_str());
		std::vector<int> Id(N);
		for (int32 V = 0; V < N; ++V)
		{
			const FVector3f& P = S.Positions[V];
			EXPECT(std::isfinite(P.X + P.Y + P.Z), "%s", Name.c_str());
			EXPECT(fabs(S.Normals[V].Size() - 1.f) < 1e-3f, "%s normal length %f", Name.c_str(), S.Normals[V].Size());
			EXPECT(S.KeyIndex[V] < Mesh.Keys.Num(), "%s", Name.c_str());
			const std::array<long, 3> K = { lround(P.X * 2000), lround(P.Y * 2000), lround(P.Z * 2000) };
			Id[V] = Weld.emplace(K, (int)Weld.size()).first->second;
		}
		for (int32 I = 0; I < S.Indices.Num(); I += 3)
		{
			const int32 T[3] = { S.Indices[I], S.Indices[I + 1], S.Indices[I + 2] };
			for (int E = 0; E < 3; ++E) { const int A = Id[T[E]], B = Id[T[(E + 1) % 3]]; ++Edges[{ FMath::Min(A, B), FMath::Max(A, B) }]; }
			// UE draws the side Cross(B - A, C - A) points away from.
			const FVector3f Face = -FVector3f::CrossProduct(S.Positions[T[1]] - S.Positions[T[0]], S.Positions[T[2]] - S.Positions[T[0]]);
			const FVector3f Avg = S.Normals[T[0]] + S.Normals[T[1]] + S.Normals[T[2]];
			Total += Face.Size();
			if (FVector3f::DotProduct(Face, Avg) < 0) { Against += Face.Size(); }
		}
	}
	int Open = 0;
	for (const auto& E : Edges) { Open += E.second & 1; }
	EXPECT(Open == 0, "%s: %d open edges", Name.c_str(), Open);
	EXPECT(Against < 0.004 * Total, "%s: %.2f%% of the surface is turned inside out", Name.c_str(), 100 * Against / Total);
}

static bool InsideAlong(const FVector3f& P, const std::vector<FVector>& Pts, const std::vector<int32>& Idx, const FVector& Dir)
{
	int Hits = 0;
	const FVector O(P);
	for (size_t I = 0; I + 2 < Idx.size(); I += 3)
	{
		const FVector A = Pts[Idx[I]], E1 = Pts[Idx[I + 1]] - A, E2 = Pts[Idx[I + 2]] - A, Q = FVector::CrossProduct(Dir, E2);
		const double Det = FVector::DotProduct(E1, Q);
		if (fabs(Det) < 1e-12) { continue; }
		const FVector S = O - A; const double U = FVector::DotProduct(S, Q) / Det;
		const FVector R = FVector::CrossProduct(S, E1); const double V = FVector::DotProduct(Dir, R) / Det;
		if (U >= 0 && V >= 0 && U + V <= 1 && FVector::DotProduct(E2, R) / Det > 0) { ++Hits; }
	}
	return Hits & 1;
}

static int RunChecks()
{
	const std::vector<FCase> Cases = AllCases();
	double Slowest = 0;
	int32 Most[4] = { 0, 0, 0, 0 };
	for (const FCase& C : Cases)
	{
		const auto T0 = std::chrono::steady_clock::now();
		const TSharedPtr<const FSnkBodyMesh> Body = Builder::GetBody(C.O);
		Slowest = FMath::Max(Slowest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count());
		CheckSurface(*Body, C.Name);
		const int Level = C.O.bFine ? 0 : C.O.Tier + 1;
		Most[Level] = FMath::Max(Most[Level], Body->NumTriangles());
		EXPECT(Body->NumDrawnSections() <= 4, "%s", C.Name.c_str());
		EXPECT(Body->NumVertices() < 65535, "%s", C.Name.c_str());

		// The two sides are mirror images as far as the kit allows: same height, and nothing below the soles.
		FVector3f Lo(1e9, 1e9, 1e9), Hi(-1e9, -1e9, -1e9);
		for (const FSnkMeshSection& S : Body->Sections) { for (const FVector3f& P : S.Positions) {
			Lo = FVector3f(FMath::Min(Lo.X, P.X), FMath::Min(Lo.Y, P.Y), FMath::Min(Lo.Z, P.Z)); Hi = FVector3f(FMath::Max(Hi.X, P.X), FMath::Max(Hi.Y, P.Y), FMath::Max(Hi.Z, P.Z)); } }
		EXPECT(Lo.Z > 0.f && Hi.Z < 172.f, "%s Z %.1f..%.1f", C.Name.c_str(), Lo.Z, Hi.Z);
		EXPECT(fabs(Hi.Y + Lo.Y) < 1.2f && Hi.Y < 28.f, "%s Y %.1f..%.1f", C.Name.c_str(), Lo.Y, Hi.Y);

		// The foot stays inside the fin pocket: everything on the ankle joint that is past the pocket's mouth.
		const UStaticMesh* Pocket = SnorkelerGearMesh::GetFinPocket();
		const FVector3f Ankle = Builder::GetBindPosition((int32)ESnkBodyBone::AnkleR);
		int Out = 0;
		for (const FSnkMeshSection& S : Body->Sections)
		{
			for (int32 V = 0; V < S.Positions.Num(); ++V)
			{
				const FSnkSkinKey& K = Body->Keys[S.KeyIndex[V]];
				const FVector3f P = S.Positions[V] - Ankle;
				if (K.Bone == (uint8)ESnkBodyBone::AnkleR && K.Blend > 0.999f && P.Z < -1.5f && !InsideAlong(P, Pocket->Mesh.P, Pocket->Mesh.Idx, FVector(0.13, 0.61, 0.78))) { ++Out; }
			}
		}
		EXPECT(Out == 0, "%s: %d foot vertices poke through the fin pocket", C.Name.c_str(), Out);
	}

	for (int Tier = 0; Tier < 3; ++Tier) { for (int Bits = 0; Bits < 4; ++Bits)
	{
		const bool bFemale = Bits & 1, bFine = Bits & 2;
		if (bFine && Tier > 0) { continue; }
		const TSharedPtr<const FSnkBodyMesh> Head = Builder::GetHead(Tier, bFemale, bFine);
		const std::string Name = std::string(bFemale ? "female" : "male") + " head tier" + std::to_string(Tier) + (bFine ? " fine" : "");
		CheckSurface(*Head, Name);
		EXPECT(Head->NumTriangles() < (bFine ? 7000 : (Tier == 0 ? 1800 : 300)), "%s %d", Name.c_str(), Head->NumTriangles());
		const FSnkMeshSection& S = Head->Sections[0];
		float LipFlush = 0, BrowFlush = 0, Beard = 0;
		for (int32 V = 0; V < S.Positions.Num(); ++V)
		{
			const FVector3f& P = S.Positions[V];
			// Above the ears and behind the face, the skull is under the cap (CapEllipsoid in BuildBody:
			// centre (-1, 0, 4.5), radii 11.3 x 9.5 x 9.5), clear of a low-poly sphere's flat facets.
			if (P.Z > 4.5f && P.X < 5.f)
			{
				const float R = FMath::Square((P.X + 1.f) / 11.3f) + FMath::Square(P.Y / 9.5f) + FMath::Square((P.Z - 4.5f) / 9.5f);
				EXPECT(R < 0.92f, "%s skull at (%.1f %.1f %.1f) is %.2f of the cap", Name.c_str(), P.X, P.Y, P.Z, R);
			}
			// Nothing on the face reaches the mask's glass (X 12.5 at the bridge, curving back).
			EXPECT(P.X < 12.1f - 1.4f * FMath::Square(P.Y / 7.8f), "%s face at (%.1f %.1f %.1f) is through the lens", Name.c_str(), P.X, P.Y, P.Z);
			if (P.X > 7.f && fabs(P.Y) < 1.f && P.Z < -6.4f && P.Z > -8.3f) { LipFlush = FMath::Max(LipFlush, S.Colors[V].R / 255.f); }
			if (P.X > 7.f && P.Z > 6.f) { BrowFlush = FMath::Max(BrowFlush, S.Colors[V].R / 255.f); }
			if (P.X > 4.f && P.Z < -9.5f) { Beard = FMath::Max(Beard, S.Colors[V].B / 255.f); }
			if (P.Z > 0.f) { EXPECT(S.Colors[V].B == 0, "%s stubble on the forehead", Name.c_str()); }
		}
		if (Tier == 0) { EXPECT(LipFlush > BrowFlush + 0.3f, "%s lips %.2f brow %.2f", Name.c_str(), LipFlush, BrowFlush); EXPECT(Beard > 0.5f, "%s", Name.c_str()); }
	} }

	// Budgets (docs/ios_rendering.md 0.2): up to 16 pawns at tier 0, a few of them close enough for fine.
	EXPECT(Most[0] < 24000, "fine body %d tris", Most[0]);
	EXPECT(Most[1] < 7500, "tier 0 body %d tris", Most[1]);
	EXPECT(Most[2] < 2300, "tier 1 body %d tris", Most[2]);
	EXPECT(Most[3] < 900, "tier 2 body %d tris", Most[3]);

	// Physiques differ in girth and nothing else.
	auto Girth = [](int Build, float Z) { FSnkBodyBuildOptions O; O.Build = Build; float M = 0; for (const FVector3f& P : Builder::GetBody(O)->Sections[0].Positions) { if (fabs(P.Z - Z) < 2.f && fabs(P.Y) < 12.f) { M = FMath::Max(M, P.X); } } return M; };
	EXPECT(Girth(1, 112) < Girth(0, 112) && Girth(0, 112) < Girth(2, 112), "belly %.1f %.1f %.1f", Girth(1, 112), Girth(0, 112), Girth(2, 112));

	// The skin round a shoulder follows a swing smoothly past straight overhead, and by its share before it.
	for (const ESnkBodyBone Shoulder : { ESnkBodyBone::ShoulderL, ESnkBodyBone::ShoulderR })
	{
		FVector Last;
		for (int Deg = 0; Deg <= 230; Deg += 2)
		{
			const FVector P = FromQuat(Builder::PartialRotation((int32)Shoulder, ToQuat(Rot(Deg)), 0.3f)).Dir(FVector(0, 0, -10));
			if (Deg > 0) { EXPECT((P - Last).Size() < 0.2, "shoulder skin jumps %.2f cm at %d degrees", (P - Last).Size(), Deg); }
			Last = P;
		}
		EXPECT(Last.X > 5, "a long forward swing carries the skin forward (%.1f)", Last.X);
	}
	const FVector Knee = FromQuat(Builder::PartialRotation((int32)ESnkBodyBone::KneeL, ToQuat(Rot(-60)), 0.5f)).Dir(FVector(0, 0, -10));
	EXPECT((Knee - Rot(-30).Dir(FVector(0, 0, -10))).Size() < 0.01, "half of a 60 degree bend is 30");

	auto V = [](int Tier, bool bFine) { FSnkBodyBuildOptions O; O.Tier = Tier; O.bFine = bFine; const auto B = Builder::GetBody(O); const auto H = Builder::GetHead(Tier, false, bFine); printf("  tier %d%s: body %d tris / %d verts / %d keys, head %d tris / %d verts\n", Tier, bFine ? " close-up" : "", B->NumTriangles(), B->NumVertices(), B->Keys.Num(), H->NumTriangles(), H->NumVertices()); };
	V(0, true); V(0, false); V(1, false); V(2, false);
	printf("%d body variants, slowest built in %.1f ms\n%s\n", (int)Cases.size(), Slowest, GFailures ? "FAIL" : "PASS");
	return GFailures ? 1 : 0;
}
