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

static FSnkHeadOptions HeadOpt(int Tier, bool bFemale, bool bFine, int Face = 0, bool bBare = false)
{
	FSnkHeadOptions O;
	O.Tier = Tier; O.bFemale = bFemale; O.bFine = bFine; O.Face = Face; O.bBare = bBare;
	return O;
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
		EXPECT(S.Paint.Num() == 0 || S.Paint.Num() == N, "%s", Name.c_str());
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

static int CheckShoulderSeat(const FSnkBodyMesh& Mesh, const FCase& Case)
{
	const bool bLeft = Case.O.bLeftHanded;
	const double Side = bLeft ? -1.0 : 1.0;
	const int32 Shoulder = (int32)(bLeft ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR);
	Pose P = MakePose("rest");
	P.Local[Shoulder] = Rot(177, 0, -12 * Side);
	const FVector Shift = FVector(0.0, 0.0, 9.0) + P.Local[Shoulder].Dir(FVector(0.0, 0.0, -8.0));
	P.Local[Shoulder].T = FVector(Builder::GetBindOffset(Shoulder)) + Shift;
	const FSnkShoulderSkinPose Support = Builder::MakeShoulderSkinPose(Shift, FVector(0.0, Side, 0.0), FVector(0.0, 0.0, 1.0), Case.O.Tier);
	const std::vector<Xf> Palette = MakePalette(Mesh, P);
	const FVector ArmUp = P.Local[Shoulder].Dir(FVector(0.0, 0.0, 1.0));
	std::vector<FVector> Torso, Uncompensated, Cap, UncompensatedCap;
	std::vector<int32> Tris;
	for (const FSnkMeshSection& S : Mesh.Sections)
	{
		const int32 Start = (int32)Torso.size();
		for (int32 V = 0; V < S.Positions.Num(); ++V)
		{
			Torso.push_back(Palette[S.KeyIndex[V]].Point(FVector(S.Positions[V])));
		}
		Uncompensated.insert(Uncompensated.end(), Torso.begin() + Start, Torso.end());
		for (int32 I = 0; I < S.TorsoIndexCount; ++I) { Tris.push_back(Start + S.Indices[I]); }
		for (const FSnkShoulderSkin& Skin : S.ShoulderSkin)
		{
			if (Skin.bLeft != bLeft) { continue; }
			FVector Normal = Palette[S.KeyIndex[Skin.Vertex]].Dir(FVector(S.Normals[Skin.Vertex]));
			Builder::ApplyShoulderSkin(Skin, Support, Torso[Start + Skin.Vertex], Normal);
		}
		for (const FSnkShoulderCapSkin& Skin : S.ShoulderCapSkin)
		{
			if (Skin.bLeft != bLeft) { continue; }
			FVector Normal = Palette[S.KeyIndex[Skin.Vertex]].Dir(FVector(S.Normals[Skin.Vertex]));
			Builder::ApplyShoulderCapSkin(Skin, Support, ArmUp, Torso[Start + Skin.Vertex], Normal);
		}
		for (const int32 V : S.ShoulderRootVertices)
		{
			if (S.Positions[V].Y * Side > 0.0)
			{
				Cap.push_back(Torso[Start + V]);
				UncompensatedCap.push_back(Uncompensated[Start + V]);
			}
		}
	}
	int Outside = 0, OutsideUncompensated = 0;
	const FVector Ray(1.0, 0.234, -0.171);
	for (size_t I = 0; I < Cap.size(); ++I)
	{
		Outside += !InsideAlong(FVector3f(Cap[I]), Torso, Tris, Ray);
		OutsideUncompensated += !InsideAlong(FVector3f(UncompensatedCap[I]), Uncompensated, Tris, Ray);
	}
	EXPECT(Cap.size() > 4 && !Tris.empty(), "%s shoulder samples missing", Case.Name.c_str());
	EXPECT(Outside == 0, "%s: %d / %d shifted deltoid-root vertices outside (old skin %d)",
		Case.Name.c_str(), Outside, (int)Cap.size(), OutsideUncompensated);
	return OutsideUncompensated;
}

static int RunChecks()
{
	const std::vector<FCase> Cases = AllCases();
	double Slowest = 0;
	int32 Most[4] = { 0, 0, 0, 0 };
	int UnseatedWithoutSupport = 0;
	for (const FCase& C : Cases)
	{
		const auto T0 = std::chrono::steady_clock::now();
		const TSharedPtr<const FSnkBodyMesh> Body = Builder::GetBody(C.O);
		Slowest = FMath::Max(Slowest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count());
		CheckSurface(*Body, C.Name);
		UnseatedWithoutSupport += CheckShoulderSeat(*Body, C);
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

		if (!C.O.bReferee)
		{
			const int32 FreeHand = (int32)(C.O.bLeftHanded ? ESnkBodyBone::HandR : ESnkBodyBone::HandL);
			const FVector3f Wrist = Builder::GetBindPosition(FreeHand);
			int OutsideFloorBounds = 0;
			for (const FSnkMeshSection& S : Body->Sections)
			{
				for (int32 V = 0; V < S.Positions.Num(); ++V)
				{
					const FSnkSkinKey& K = Body->Keys[S.KeyIndex[V]];
					if (K.Bone != FreeHand || K.Blend < 0.999f) { continue; }
					const FVector P(S.Positions[V] - Wrist);
					bool bCovered = false;
					for (int32 Index = 0; Index < Builder::FreeHandFloorBoundCount; ++Index)
					{
						FVector Center;
						double Radius;
						Builder::GetFreeHandFloorBound(Index, !C.O.bLeftHanded, Center, Radius);
						bCovered |= (P - Center).Size() <= Radius;
					}
					if (!bCovered) { ++OutsideFloorBounds; }
				}
			}
			EXPECT(OutsideFloorBounds == 0, "%s: %d free hand vertices outside the turn floor guard", C.Name.c_str(), OutsideFloorBounds);
		}
	}

	double SlowestHead = 0;
	std::set<std::string> Noses;
	for (int Tier = 0; Tier < 3; ++Tier) { for (int Bits = 0; Bits < 8; ++Bits) { for (int Face = 0; Face < FSnkHeadOptions::NumFaces; ++Face)
	{
		const bool bFemale = Bits & 1, bFine = Bits & 2, bBare = Bits & 4;
		if (bFine && Tier > 0) { continue; }
		const auto T0 = std::chrono::steady_clock::now();
		const TSharedPtr<const FSnkBodyMesh> Head = Builder::GetHead(HeadOpt(Tier, bFemale, bFine, Face, bBare));
		SlowestHead = FMath::Max(SlowestHead, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count());
		const std::string Name = std::string(bFemale ? "female" : "male") + " head tier" + std::to_string(Tier) + (bFine ? " fine" : "") + (bBare ? " bare" : "") + " face" + std::to_string(Face);
		CheckSurface(*Head, Name);
		EXPECT(Head->NumTriangles() < (bFine ? 14000 : (Tier == 0 ? 2800 : 300)) + (bBare ? 1500 : 0), "%s %d", Name.c_str(), Head->NumTriangles());
		EXPECT(Head->NumDrawnSections() == 1, "%s", Name.c_str());
		const FSnkMeshSection& S = Head->Sections[0];
		float LipFlush = 0, BrowFlush = 0, Beard = 0, BrowHair = 0, NoseX = 0;
		for (int32 V = 0; V < S.Positions.Num(); ++V)
		{
			const FVector3f& P = S.Positions[V];
			// Above the ears and behind the face, the skull is under the cap (GetCap: an ellipsoid at
			// (-1, 0, 4.15), radii 10.65 x 8.35 x 9.2), clear of the flat of its facets.
			if (!bBare && P.Z > 4.8f && P.X < 5.f)
			{
				const float R = FMath::Square((P.X + 1.f) / 10.65f) + FMath::Square(P.Y / 8.35f) + FMath::Square((P.Z - 4.15f) / 9.2f);
				EXPECT(R < 0.97f, "%s skull at (%.1f %.1f %.1f) is %.2f of the cap", Name.c_str(), P.X, P.Y, P.Z, R);
			}
			// Nothing on the face reaches the mask's glass (X 12.4 at the bridge, curving back).
			EXPECT(P.X < 12.1f - 1.4f * FMath::Square(P.Y / 7.8f), "%s face at (%.1f %.1f %.1f) is through the lens", Name.c_str(), P.X, P.Y, P.Z);
			if (P.X > 7.f && fabs(P.Y) < 1.f && P.Z < -6.6f && P.Z > -8.1f) { LipFlush = FMath::Max(LipFlush, S.Colors[V].R / 255.f); }
			if (P.X > 7.f && P.Z > 5.f) { BrowFlush = FMath::Max(BrowFlush, S.Colors[V].R / 255.f); }
			if (P.X > 4.f && P.Z < -9.5f) { Beard = FMath::Max(Beard, S.Colors[V].B / 255.f); }
			if (P.X > 6.f && P.Z > 2.4f && P.Z < 5.f && fabs(P.Y) > 1.5f) { BrowHair = FMath::Max(BrowHair, (float)S.Paint[V].X); }
			if (P.Z > 0.f) { EXPECT(S.Colors[V].B == 0, "%s stubble on the forehead", Name.c_str()); }
			NoseX = FMath::Max(NoseX, P.X);
		}
		if (Tier > 0) { continue; }
		EXPECT(LipFlush > BrowFlush + 0.3f, "%s lips %.2f brow %.2f", Name.c_str(), LipFlush, BrowFlush);
		EXPECT(Beard > 0.5f, "%s", Name.c_str());
		EXPECT(BrowHair > 0.4f, "%s eyebrows %.2f", Name.c_str(), BrowHair);
		if (bFine && !bBare) { char Buf[32]; snprintf(Buf, sizeof(Buf), "%d %.2f", bFemale, NoseX); Noses.insert(Buf); }

		// Both eyes are open, and seen through the mask: walking in from in front of the pupil, the lens comes
		// first, then the eyeball, with no lid, frame, cap or strap on the way.
		for (const float Side : { -1.f, 1.f })
		{
			FVector3f Pupil(0, 0, 0);
			for (int32 V = 0; V < S.Positions.Num(); ++V) { if (S.Paint[V].Y == 1.f && S.Positions[V].Y * Side > 0.f) { Pupil = S.Positions[V]; } }
			EXPECT(Pupil.X > 5.f, "%s has no eye", Name.c_str());
			auto First = [&Pupil](float DY, float DZ, auto At, const auto& Idx, int Num)
			{
				// Nearest crossing of the ray (20, Y, Z) -> -X; -1e9 if none.
				float Best = -1e9f;
				const float Y = Pupil.Y + DY, Z = Pupil.Z + DZ;
				for (int I = 0; I + 2 < Num; I += 3)
				{
					const FVector A(At(Idx[I])), B(At(Idx[I + 1])), C(At(Idx[I + 2]));
					const double Det = (B.Y - A.Y) * (C.Z - A.Z) - (C.Y - A.Y) * (B.Z - A.Z);
					if (fabs(Det) < 1e-12) { continue; }
					const double U = ((Y - A.Y) * (C.Z - A.Z) - (C.Y - A.Y) * (Z - A.Z)) / Det, W = ((B.Y - A.Y) * (Z - A.Z) - (Y - A.Y) * (B.Z - A.Z)) / Det;
					if (U >= 0 && W >= 0 && U + W <= 1) { Best = FMath::Max(Best, (float)(A.X + (B.X - A.X) * U + (C.X - A.X) * W)); }
				}
				return Best;
			};
			auto Static = [&First](const UStaticMesh* M, float DY, float DZ) { return First(DY, DZ, [M](int I) { return M->Mesh.P[I]; }, M->Mesh.Idx, (int)M->Mesh.Idx.size()); };
			for (const float Off : { -0.25f, 0.f, 0.25f })
			{
				const float Face1 = First(Off, 0.f, [&S](int I) { return FVector(S.Positions[I]); }, S.Indices, S.Indices.Num());
				EXPECT(fabs(Face1 - Pupil.X) < 0.12f, "%s something at X %.2f covers the eye at X %.2f", Name.c_str(), Face1, Pupil.X);
				EXPECT(Static(SnorkelerGearMesh::GetMaskLens(), Off, 0.f) > Pupil.X + 1.f, "%s the lens is not in front of the eye", Name.c_str());
				for (const UStaticMesh* Kit : { SnorkelerGearMesh::GetMaskFrame(), SnorkelerGearMesh::GetCap(), SnorkelerGearMesh::GetMaskStrap() })
				{
					EXPECT(Static(Kit, Off, 0.f) < Pupil.X, "%s: kit covers the eye", Name.c_str());
				}
			}
		}
	} } }
	EXPECT((int)Noses.size() == 2 * FSnkHeadOptions::NumFaces, "%d different faces", (int)Noses.size());

	printf("Shoulder seat: %d cap vertices outside with the old translation weights\n", UnseatedWithoutSupport);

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

	auto V = [](int Tier, bool bFine) { FSnkBodyBuildOptions O; O.Tier = Tier; O.bFine = bFine; const auto B = Builder::GetBody(O); const auto H = Builder::GetHead(HeadOpt(Tier, false, bFine)); printf("  tier %d%s: body %d tris / %d verts / %d keys, head %d tris / %d verts\n", Tier, bFine ? " close-up" : "", B->NumTriangles(), B->NumVertices(), B->Keys.Num(), H->NumTriangles(), H->NumVertices()); };
	V(0, true); V(0, false); V(1, false); V(2, false);
	printf("%d body variants, slowest built in %.1f ms; slowest head %.1f ms\n", (int)Cases.size(), Slowest, SlowestHead);
	printf("  mask frame %d tris, lens %d, cap %d, strap %d, snorkel bend %d\n%s\n", (int)SnorkelerGearMesh::GetMaskFrame()->Mesh.Idx.size() / 3, (int)SnorkelerGearMesh::GetMaskLens()->Mesh.Idx.size() / 3,
		(int)SnorkelerGearMesh::GetCap()->Mesh.Idx.size() / 3, (int)SnorkelerGearMesh::GetMaskStrap()->Mesh.Idx.size() / 3, (int)SnorkelerGearMesh::GetSnorkelBend()->Mesh.Idx.size() / 3, GFailures ? "FAIL" : "PASS");
	return GFailures ? 1 : 0;
}
