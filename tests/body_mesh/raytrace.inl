// Preview renderer for harness.cpp (included there, not compiled on its own).

struct F3 { float x, y, z; };
static F3 operator+(F3 a, F3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
static F3 operator-(F3 a, F3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
static F3 operator*(F3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
static F3 operator*(F3 a, F3 b) { return { a.x * b.x, a.y * b.y, a.z * b.z }; }
static float Dot(F3 a, F3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static F3 Cross(F3 a, F3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
static F3 Norm(F3 a) { return a * (1.f / sqrtf(FMath::Max(Dot(a, a), 1e-20f))); }
static F3 ToF3(const FVector& V) { return { (float)V.X, (float)V.Y, (float)V.Z }; }
static F3 Mix(F3 a, F3 b, float t) { return a * (1 - t) + b * t; }

struct Bvh
{
	struct Node { F3 Lo, Hi; int Left, Count; };
	struct T3 { F3 A, E1, E2; int Id; };
	std::vector<Node> N;
	std::vector<T3> T;
	/** The scene's glass, or everything but. */
	void Build(const Scene& S, bool bGlass)
	{
		for (size_t I = 0; I < S.T.size(); ++I)
		{
			if ((S.M[S.T[I].M].Kind == 3) != bGlass) { continue; }
			const F3 A = ToF3(S.V[S.T[I].A].P), B = ToF3(S.V[S.T[I].B].P), C = ToF3(S.V[S.T[I].C].P);
			T.push_back({ A, B - A, C - A, (int)I });
		}
		N.reserve(T.size() * 2 + 2);
		N.push_back({});
		if (T.empty()) { N[0] = { { 1e9f, 1e9f, 1e9f }, { 1e9f, 1e9f, 1e9f }, 0, 0 }; return; }
		Split(0, 0, (int)T.size());
	}
	void Split(int Index, int From, int To)
	{
		Node Nd; Nd.Lo = { 1e9f, 1e9f, 1e9f }; Nd.Hi = { -1e9f, -1e9f, -1e9f };
		for (int I = From; I < To; ++I)
		{
			for (const F3& P : { T[I].A, T[I].A + T[I].E1, T[I].A + T[I].E2 })
			{
				Nd.Lo = { fminf(Nd.Lo.x, P.x), fminf(Nd.Lo.y, P.y), fminf(Nd.Lo.z, P.z) };
				Nd.Hi = { fmaxf(Nd.Hi.x, P.x), fmaxf(Nd.Hi.y, P.y), fmaxf(Nd.Hi.z, P.z) };
			}
		}
		if (To - From <= 4) { Nd.Left = From; Nd.Count = To - From; N[Index] = Nd; return; }
		const F3 D = Nd.Hi - Nd.Lo;
		const int Ax = (D.x > D.y && D.x > D.z) ? 0 : (D.y > D.z ? 1 : 2);
		const int Mid = (From + To) / 2;
		auto Key = [Ax](const T3& Q) { const F3 C = Q.A * 3.f + Q.E1 + Q.E2; return Ax == 0 ? C.x : (Ax == 1 ? C.y : C.z); };
		std::nth_element(T.begin() + From, T.begin() + Mid, T.begin() + To, [&](const T3& A, const T3& B) { return Key(A) < Key(B); });
		Nd.Left = (int)N.size(); Nd.Count = 0; N[Index] = Nd;
		N.push_back({}); N.push_back({});
		const int L = Nd.Left;
		Split(L, From, Mid); Split(L + 1, Mid, To);
	}
	bool Hit(F3 O, F3 D, float& Best, int& Id, float& U, float& V, bool bAny) const
	{
		const F3 Inv = { 1.f / D.x, 1.f / D.y, 1.f / D.z };
		int Stack[64]; int Sp = 0; Stack[Sp++] = 0;
		bool bHit = false;
		while (Sp)
		{
			const Node& Q = N[Stack[--Sp]];
			const float x0 = (Q.Lo.x - O.x) * Inv.x, x1 = (Q.Hi.x - O.x) * Inv.x, y0 = (Q.Lo.y - O.y) * Inv.y, y1 = (Q.Hi.y - O.y) * Inv.y, z0 = (Q.Lo.z - O.z) * Inv.z, z1 = (Q.Hi.z - O.z) * Inv.z;
			const float Near = fmaxf(fmaxf(fminf(x0, x1), fminf(y0, y1)), fminf(z0, z1)), Far = fminf(fminf(fmaxf(x0, x1), fmaxf(y0, y1)), fmaxf(z0, z1));
			if (Far < fmaxf(Near, 0.f) || Near > Best) { continue; }
			if (T.empty()) { return false; }
			if (Q.Count == 0) { Stack[Sp++] = Q.Left; Stack[Sp++] = Q.Left + 1; continue; }
			for (int I = Q.Left; I < Q.Left + Q.Count; ++I)
			{
				const F3 P = Cross(D, T[I].E2);
				const float Det = Dot(T[I].E1, P);
				if (fabsf(Det) < 1e-12f) { continue; }
				const float Iv = 1.f / Det; const F3 S = O - T[I].A; const float u = Dot(S, P) * Iv;
				if (u < 0 || u > 1) { continue; }
				const F3 R = Cross(S, T[I].E1); const float v = Dot(D, R) * Iv;
				if (v < 0 || u + v > 1) { continue; }
				const float t = Dot(T[I].E2, R) * Iv;
				if (t > 1e-4f && t < Best) { Best = t; Id = T[I].Id; U = u; V = v; bHit = true; if (bAny) { return true; } }
			}
		}
		return bHit;
	}
};

struct Rng { uint32 S; float F() { S ^= S << 13; S ^= S >> 17; S ^= S << 5; return (S & 0xffffff) / 16777216.f; } };

static F3 GSun = { 0, 0, 1 };

/** M_Skin's per-swimmer parameters. */
struct FLook { float Stubble; F3 Hair, Iris; };

static float Step01(float A, float B, float V) { const float T = FMath::Clamp((V - A) / (B - A), 0.f, 1.f); return T * T * (3 - 2 * T); }

static F3 Shade(const Scene& S, const Bvh& B, F3 P, F3 N, F3 View, const Mat& M, const float* C, const float* Paint, const FLook& Look, Rng& R)
{
	const F3 SunDir = GSun;
	F3 Base = ToF3(M.Color);
	float Rough = M.Rough;
	const bool bSkin = M.Kind == 1;
	if (M.Kind == 2)
	{
		const float Gx = fabsf(P.x / 5.f - floorf(P.x / 5.f) - .5f), Gy = fabsf(P.y / 5.f - floorf(P.y / 5.f) - .5f);
		if (Gx > 0.46f || Gy > 0.46f) { Base = Base * 0.72f; }
	}
	if (bSkin)
	{
		// M_Skin's vertex colours: flush (R), openness (G), stubble (B), shine (A).
		Base = Base * Mix({ 1, 1, 1 }, { 1.06f, 0.70f, 0.66f }, C[0]);
		Base = Base * Mix({ 0.62f, 0.46f, 0.42f }, { 1, 1, 1 }, C[1]);
		Base = Mix(Base, Base * F3{ 0.50f, 0.52f, 0.58f }, C[2] * Look.Stubble);
		Base = Mix(Base, Look.Hair * (0.35f + 0.65f * C[1]), Step01(0.15f, 0.85f, Paint[0]));
		Rough = FMath::Clamp(Rough + (0.5f - C[3]) * 0.4f, 0.15f, 1.f);
		if (Paint[1] > 0.5f)
		{
			const float Off = (Paint[1] - 1) * 90;
			F3 Eye = Mix(Look.Iris * 0.45f, Look.Iris * 1.35f, Step01(7, 19, Off));
			Eye = Eye * Step01(8.f, 9.5f, Off) * (1 - 0.7f * Step01(18, 22, Off));
			Eye = Mix(Eye, Mix({ .74f, .71f, .68f }, { .66f, .46f, .42f }, Step01(35, 65, Off)), Step01(20.5f, 23, Off));
			Base = Eye * C[1];
			Rough = 0.1f;
		}
	}
	const F3 Org = P + N * 0.12f;   // clear of the flat facets under the smooth normal, as a shadow bias is
	// Sun, one jittered shadow ray per sample.
	F3 L = Norm(SunDir + F3{ R.F() - .5f, R.F() - .5f, R.F() - .5f } * 0.10f);
	float T = 1e9f, u, v; int Id;
	const float Sh = B.Hit(Org, L, T, Id, u, v, true) ? 0.f : 1.f;
	const float NL = Dot(N, SunDir);
	F3 Diff = { FMath::Max(NL, 0.f), FMath::Max(NL, 0.f), FMath::Max(NL, 0.f) };
	if (bSkin)
	{
		auto W = [NL](float w) { return FMath::Max((NL + w) / ((1 + w) * (1 + w)), 0.f) * (1 + w); };
		Diff = { W(0.20f), W(0.09f), W(0.06f) };
	}
	F3 Col = Base * Diff * F3{ 1.9f, 1.82f, 1.7f } * Sh;
	// Sky and floor, cosine-sampled.
	const int NA = 6;
	const F3 Tan = Norm(fabsf(N.z) < 0.9f ? Cross(N, { 0, 0, 1 }) : Cross(N, { 1, 0, 0 })), Bit = Cross(N, Tan);
	F3 Amb = { 0, 0, 0 };
	for (int I = 0; I < NA; ++I)
	{
		const float R1 = 6.2831853f * R.F(), R2 = (I + R.F()) / NA, Sq = sqrtf(R2);
		const F3 D = Tan * (cosf(R1) * Sq) + Bit * (sinf(R1) * Sq) + N * sqrtf(1 - R2);
		float Td = 1e9f;
		if (B.Hit(Org, D, Td, Id, u, v, false))
		{
			const F3 HitCol = ToF3(S.M[S.T[Id].M].Color);
			Amb = Amb + HitCol * 0.22f;
			continue;
		}
		Amb = Amb + Mix({ 0.42f, 0.45f, 0.47f }, { 0.55f, 0.72f, 0.88f }, D.z * .5f + .5f);
	}
	Col = Col + Base * Amb * (0.85f / NA);
	// GGX highlight of the sun plus a broad sky sheen.
	const F3 H = Norm(SunDir + View);
	const float A2 = powf(Rough, 4.f), NH = FMath::Max(Dot(N, H), 0.f), NV = FMath::Max(Dot(N, View), 0.02f), Dn = NH * NH * (A2 - 1) + 1;
	const float F0 = bSkin ? 0.028f : 0.04f, Fr = F0 + (1 - F0) * powf(1 - FMath::Max(Dot(H, View), 0.f), 5.f);
	const float K = Rough * Rough * 0.5f, G = (1 / (NV * (1 - K) + K)) * (1 / (FMath::Max(NL, 0.02f) * (1 - K) + K));
	const float Sp = A2 / (3.14159f * Dn * Dn) * Fr * G * 0.25f * FMath::Max(NL, 0.f) * Sh;
	Col = Col + F3{ 1.9f, 1.82f, 1.7f } * (Sp * 3.14159f);
	const float Fv = (F0 + (1 - F0) * powf(1 - NV, 5.f)) * (1 - Rough * 0.75f);
	return Col + F3{ 0.5f, 0.62f, 0.72f } * Fv;
}

static double Opt(int Argc, char** Argv, const char* Key, double Def)
{
	const size_t L = strlen(Key);
	for (int I = 5; I < Argc; ++I) { if (!strncmp(Argv[I], Key, L) && Argv[I][L] == '=') { return atof(Argv[I] + L + 1); } }
	return Def;
}

/** Adds one posed swimmer in full kit, its body space placed in the world by Root. */
static void AddSwimmer(Scene& S, const FSnkBodyBuildOptions& O, const std::string& PoseName, Xf Root, const FVector& Skin, bool bBlack, bool bKit, bool bFins, float SkinRough, int Face)
{
	Pose P = MakePose(PoseName);
	P.Local[0] = Root;
	const TSharedPtr<const FSnkBodyMesh> Body = Builder::GetBody(O);
#ifdef SNK_BASELINE
	const TSharedPtr<const FSnkBodyMesh> Head = Builder::GetHead(O.Tier, O.bFemale);
#else
	FSnkHeadOptions HeadO;
	HeadO.Tier = O.Tier; HeadO.bFine = O.bFine; HeadO.bFemale = O.bFemale; HeadO.bBare = !bKit; HeadO.Face = Face;
	const TSharedPtr<const FSnkBodyMesh> Head = Builder::GetHead(HeadO);
#endif
	const int M0 = (int)S.M.size();
	const FVector Team = bBlack ? FVector(0.03, 0.03, 0.04) : FVector(0.86, 0.87, 0.89);
	S.M.push_back({ Skin, SkinRough, 1 });
	S.M.push_back({ bBlack ? FVector(.02, .02, .03) : Team, 0.6f, 0 });
	S.M.push_back({ O.bReferee ? FVector(1, .35, .02) : (bBlack ? FVector(.85, .06, .06) : FVector(.05, .5, .95)), 0.55f, 0 });
	S.M.push_back({ FVector(1, .35, .02), 0.6f, 0 });
	S.M.push_back({ O.bReferee ? FVector(.8, .03, .03) : Team, 0.45f, 0 });
	S.M.push_back({ FVector(.80, .90, .92), 0.05f, 3 });
	S.M.push_back({ FVector(.02, .02, .025), 0.5f, 0 });
	S.M.push_back({ FVector(.9, .78, .05), 0.45f, 0 });
	const int BodyMat[] = { M0, M0 + 1, M0 + 2, M0 + 3 };
	AddMesh(S, *Body, MakePalette(*Body, P), BodyMat);
	Xf J[NumBones];
	PoseBones(P, J);
	const Xf& HeadX = J[(int32)ESnkBodyBone::Head];
	AddMesh(S, *Head, std::vector<Xf>(Head->Keys.Num(), HeadX), BodyMat);
	if (bKit)
	{
		AddStatic(S, SnorkelerGearMesh::GetMaskFrame(), HeadX, M0 + 4);
		AddStatic(S, SnorkelerGearMesh::GetMaskLens(), HeadX, M0 + 5);
		AddStatic(S, SnorkelerGearMesh::GetCap(), HeadX, M0 + 4);
		AddStatic(S, SnorkelerGearMesh::GetMaskStrap(), HeadX, M0 + 4);
		AddStatic(S, SnorkelerGearMesh::GetSnorkelBend(), HeadX, M0 + 4);
		for (double Side : { -1., 1. }) { AddPrimitive(S, true, HeadX, FVector(-1, 9.2 * Side, .5), Rot(0, 0, 90), FVector(.09, .09, .035), M0 + 4); }
		AddPrimitive(S, true, HeadX, FVector(4, -11.5, 13), Rot(0), FVector(.027, .027, .30), M0 + 4);
	}
	if (bKit && !O.bReferee && (PoseName == "swim" || PoseName == "reach"))
	{
		const Xf Grip = Then(Rot(-36, 0, 90), Move(FVector(.4, -3.2, -11.3)));
		AddStatic(S, SnorkelerStickMesh::GetMK1(), Then(Grip, J[(int32)ESnkBodyBone::HandR]), M0 + 4);
	}
	if (bFins)
	{
		for (ESnkBodyBone B : { ESnkBodyBone::AnkleL, ESnkBodyBone::AnkleR })
		{
			AddStatic(S, SnorkelerGearMesh::GetFinPocket(), J[(int32)B], M0 + 6);
			AddStatic(S, SnorkelerGearMesh::GetFinBlade(), J[(int32)B], M0 + 7);
		}
	}
}

static int RunRender(int Argc, char** Argv)
{
	const std::string PoseName = Argv[4];
	FSnkBodyBuildOptions O;
	O.Tier = (int32)Opt(Argc, Argv, "tier", 0);
	O.bFemale = Opt(Argc, Argv, "female", 0) > 0;
	O.bReferee = Opt(Argc, Argv, "referee", 0) > 0;
#ifndef SNK_BASELINE
	O.bFine = Opt(Argc, Argv, "fine", 1) > 0;
	O.Build = (int32)Opt(Argc, Argv, "build", 0);
#endif
	const bool bKit = Opt(Argc, Argv, "kit", 1) > 0, bProne = Opt(Argc, Argv, "prone", 0) > 0, bBlack = Opt(Argc, Argv, "black", 0) > 0;
	static const FVector Tones[] = { { .70, .46, .34 }, { .60, .37, .25 }, { .48, .28, .17 }, { .34, .19, .11 }, { .21, .11, .06 }, { .12, .06, .035 } };
	const FVector Skin = Tones[(int)Opt(Argc, Argv, "tone", 0) % 6];
	Scene S;
	Xf Root;
	// Prone: belly 25 cm off the tile, as on the pool floor. Pitch -90 lays body +Z along +X, face down.
	if (bProne) { Root = Then(Rot(-90), Move(FVector(-90, 0, 38))); }
	AddSwimmer(S, O, PoseName, Root, Skin, bBlack, bKit, Opt(Argc, Argv, "fins", bKit ? 1 : 0) > 0, (float)Opt(Argc, Argv, "rough", .45), (int)Opt(Argc, Argv, "face", 0));
	const int Floor = (int)S.M.size();
	S.M.push_back({ bProne ? FVector(.55, .62, .62) : FVector(.42, .44, .46), 0.7f, bProne ? 2 : 0 });
	const double Fz = Opt(Argc, Argv, "floor", bProne ? 0 : -0.2), Big = 3000;
	const int Base = (int)S.V.size();
	for (int I = 0; I < 4; ++I) { S.V.push_back({ FVector(I & 1 ? Big : -Big, I & 2 ? Big : -Big, Fz), FVector(0, 0, 1), { 0, 1, 0, .5f } }); }
	S.T.push_back({ Base, Base + 1, Base + 3, Floor }); S.T.push_back({ Base, Base + 3, Base + 2, Floor });
	Bvh B; B.Build(S, false);
	Bvh Glass; Glass.Build(S, true);

	// view = azimuth,elevation,distance,targetX,targetY,targetZ,fov
	double Cam[7] = { 0, 5, 400, 0, 0, 90, 30 };
	sscanf(Argv[3], "%lf,%lf,%lf,%lf,%lf,%lf,%lf", Cam, Cam + 1, Cam + 2, Cam + 3, Cam + 4, Cam + 5, Cam + 6);
	const double Az = Cam[0] * UE_PI / 180, El = Cam[1] * UE_PI / 180;
	const F3 Target = { (float)Cam[3], (float)Cam[4], (float)Cam[5] };
	const F3 Back = { (float)(cos(Az) * cos(El)), (float)(sin(Az) * cos(El)), (float)sin(El) };
	const F3 Eye = Target + Back * (float)Cam[2], Fwd = Back * -1.f;
	// The sun stands off the camera's left shoulder, so every view is lit from the front quarter.
	const double Sa = Az + Opt(Argc, Argv, "sun", -50) * UE_PI / 180;
	GSun = Norm({ (float)cos(Sa), (float)sin(Sa), 1.0f });
	// Left-handed world (UE): the picture's right is Up x Forward.
	const F3 Right = Norm(Cross({ 0, 0, 1 }, Fwd)), Up = Cross(Fwd, Right);
	const int W = (int)Opt(Argc, Argv, "w", 700), H = (int)Opt(Argc, Argv, "h", 900), Spp = (int)Opt(Argc, Argv, "spp", 6);
	const float Tn = tanf((float)Cam[6] * UE_PI / 360);
	static const F3 Hairs[] = { { .030f, .018f, .011f }, { .008f, .006f, .005f }, { .10f, .055f, .025f }, { .26f, .16f, .07f }, { .13f, .035f, .012f } };
	static const F3 Irises[] = { { .10f, .045f, .018f }, { .14f, .24f, .34f }, { .16f, .17f, .08f }, { .035f, .016f, .009f } };
	const FLook Look = { (float)Opt(Argc, Argv, "stubble", 0), Hairs[(int)Opt(Argc, Argv, "hair", 0) % 5], Irises[(int)Opt(Argc, Argv, "iris", 0) % 4] };
	std::vector<uint8> Img(W * H * 3);
	auto Work = [&](int Start, int Step)
	{
		for (int Y = Start; Y < H; Y += Step)
		{
			Rng R{ (uint32)(Y * 7919 + 17) };
			for (int X = 0; X < W; ++X)
			{
				F3 Sum = { 0, 0, 0 };
				for (int Q = 0; Q < Spp; ++Q)
				{
					const float Px = ((X + R.F()) * 2 / W - 1) * Tn * W / H, Py = (1 - (Y + R.F()) * 2 / H) * Tn;
					const F3 D = Norm(Fwd + Right * Px + Up * Py);
					float T = 1e9f, u = 0, v = 0; int Id = -1;
					F3 C = { 0.55f, 0.63f, 0.68f };
					if (B.Hit(Eye, D, T, Id, u, v, false))
					{
						const Tri& Tr = S.T[Id];
						const Vtx &A = S.V[Tr.A], &Bv = S.V[Tr.B], &Cv = S.V[Tr.C];
						F3 N = Norm(ToF3(A.N) * (1 - u - v) + ToF3(Bv.N) * u + ToF3(Cv.N) * v);
						if (Dot(N, D) > 0 && S.M[Tr.M].Kind == 2) { N = N * -1.f; }
						float VC[4], Pt[2];
						for (int I = 0; I < 2; ++I) { Pt[I] = A.Paint[I] * (1 - u - v) + Bv.Paint[I] * u + Cv.Paint[I] * v; }
						for (int I = 0; I < 4; ++I) { VC[I] = A.C[I] * (1 - u - v) + Bv.C[I] * u + Cv.C[I] * v; }
						C = Shade(S, B, Eye + D * T, N, D * -1.f, S.M[Tr.M], VC, Pt, Look, R);
						if (Tr.M == Floor) { C = Mix(C, { 0.55f, 0.63f, 0.68f }, 1 - expf(-FMath::Max(T - (float)Cam[2], 0.f) / 900)); }
					}
					// The mask's glass: a light tint and the sky and sun in it (M_MaskGlass).
					float Tg = T;
					if (Glass.Hit(Eye, D, Tg, Id, u, v, false))
					{
						const Tri& Tr = S.T[Id];
						const F3 N = Norm(ToF3(S.V[Tr.A].N) * (1 - u - v) + ToF3(S.V[Tr.B].N) * u + ToF3(S.V[Tr.C].N) * v);
						const float Nv = FMath::Clamp(-Dot(N, D), 0.f, 1.f), Fr = 0.04f + 0.96f * powf(1 - Nv, 5.f);
						const F3 Rf = D - N * (2 * Dot(N, D));
						C = C * ToF3(S.M[Tr.M].Color) * (1 - Fr) + Mix({ 0.42f, 0.45f, 0.47f }, { 0.6f, 0.78f, 0.95f }, Rf.z * .5f + .5f) * Fr;
						C = C + F3{ 1, .95f, .9f } * (6 * powf(FMath::Max(Dot(Rf, GSun), 0.f), 600));
					}
					Sum = Sum + C;
				}
				for (int I = 0; I < 3; ++I)
				{
					float c = (I == 0 ? Sum.x : (I == 1 ? Sum.y : Sum.z)) / Spp * 0.62f;
					c = c * (2.51f * c + .03f) / (c * (2.43f * c + .59f) + .14f);   // filmic
					Img[(Y * W + X) * 3 + I] = (uint8)(powf(FMath::Clamp(c, 0.f, 1.f), 1 / 2.2f) * 255 + .5f);
				}
			}
		}
	};
	const int NT = FMath::Max(1, (int)std::thread::hardware_concurrency());
	std::vector<std::thread> Th;
	for (int I = 0; I < NT; ++I) { Th.emplace_back(Work, I, NT); }
	for (std::thread& T : Th) { T.join(); }
	FILE* F = fopen(Argv[2], "wb");
	if (!F) { return 1; }
	fprintf(F, "P6\n%d %d\n255\n", W, H);
	fwrite(Img.data(), 1, Img.size(), F);
	fclose(F);
	return 0;
}
