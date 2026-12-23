// Builds the generated swimmer (body, head, fins, mask, pusher) from the real source files and either
// checks it or renders it. Driven by tests/test_body_mesh.py (checks) and tests/body_mesh/render.py
// (pictures); compiled against UEStub.h, so no engine is involved.
//
//     harness test
//     harness render <out.ppm> <view> <pose> <key=value ...>
//
// The renderer is a small path-free ray tracer (sun with a soft shadow, sky and floor occlusion). Its
// skin shading copies the graph of M_Skin (Scripts/build_level.py) closely enough to judge shape and
// colour; it is a preview, not the engine's image.
#include "SnorkelerBodyMesh.h"
#include "SnorkelerGearMesh.h"
#include "SnorkelerStickMesh.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <thread>

typedef FSnorkelerBodyMeshBuilder Builder;
static const int32 NumBones = (int32)ESnkBodyBone::Count;

// ---------------------------------------------------------------------------------------------------
// Posing: the same row-vector convention as FTransform (v' = v * R + T).
// ---------------------------------------------------------------------------------------------------
struct Xf
{
	double M[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
	FVector T;
	FVector Dir(const FVector& V) const
	{
		return FVector(V.X * M[0][0] + V.Y * M[1][0] + V.Z * M[2][0], V.X * M[0][1] + V.Y * M[1][1] + V.Z * M[2][1],
			V.X * M[0][2] + V.Y * M[1][2] + V.Z * M[2][2]);
	}
	FVector Point(const FVector& V) const { return Dir(V) + T; }
};

/** A then B. */
static Xf Then(const Xf& A, const Xf& B)
{
	Xf R;
	for (int I = 0; I < 3; ++I) { for (int J = 0; J < 3; ++J) { R.M[I][J] = A.M[I][0] * B.M[0][J] + A.M[I][1] * B.M[1][J] + A.M[I][2] * B.M[2][J]; } }
	R.T = B.Point(A.T);
	return R;
}
static Xf Move(const FVector& T) { Xf R; R.T = T; return R; }

/** FRotationMatrix(FRotator(Pitch, Yaw, Roll)), degrees. */
static Xf Rot(double Pitch, double Yaw = 0, double Roll = 0)
{
	const double D = 3.14159265358979 / 180.0;
	const double SP = sin(Pitch * D), CP = cos(Pitch * D), SY = sin(Yaw * D), CY = cos(Yaw * D), SR = sin(Roll * D), CR = cos(Roll * D);
	Xf R;
	const double M[3][3] = { { CP * CY, CP * SY, SP }, { SR * SP * CY - CR * SY, SR * SP * SY + CR * CY, -SR * CP },
		{ -(CR * SP * CY + SR * SY), CY * SR - CR * SP * SY, CR * CP } };
	memcpy(R.M, M, sizeof(M));
	return R;
}
static FQuat ToQuat(const Xf& X)
{
	// Row-vector matrix, so the off-diagonal differences are transposed against the textbook form.
	const double W2 = 1 + X.M[0][0] + X.M[1][1] + X.M[2][2];
	if (W2 > 1.e-4)
	{
		const double W = sqrt(W2) * 0.5;
		return FQuat((X.M[1][2] - X.M[2][1]) / (4 * W), (X.M[2][0] - X.M[0][2]) / (4 * W), (X.M[0][1] - X.M[1][0]) / (4 * W), W);
	}
	return FQuat(sqrt(FMath::Max(0., (X.M[0][0] + 1) * 0.5)), sqrt(FMath::Max(0., (X.M[1][1] + 1) * 0.5)), sqrt(FMath::Max(0., (X.M[2][2] + 1) * 0.5)), 0);
}
static Xf FromQuat(const FQuat& Q)
{
	Xf R;
	const double M[3][3] = {
		{ 1 - 2 * (Q.Y * Q.Y + Q.Z * Q.Z), 2 * (Q.X * Q.Y + Q.Z * Q.W), 2 * (Q.X * Q.Z - Q.Y * Q.W) },
		{ 2 * (Q.X * Q.Y - Q.Z * Q.W), 1 - 2 * (Q.X * Q.X + Q.Z * Q.Z), 2 * (Q.Y * Q.Z + Q.X * Q.W) },
		{ 2 * (Q.X * Q.Z + Q.Y * Q.W), 2 * (Q.Y * Q.Z - Q.X * Q.W), 1 - 2 * (Q.X * Q.X + Q.Y * Q.Y) } };
	memcpy(R.M, M, sizeof(M));
	return R;
}
static FQuat Partial(int32 Bone, const FQuat& Q, float Blend)
{
#ifdef SNK_BASELINE
	(void)Bone;
	const double Half = acos(FMath::Min(1.0, fabs(Q.W)));
	const FVector A = FVector(Q.X, Q.Y, Q.Z) * (Q.W < 0 ? -1.0 : 1.0);
	return A.Size() < 1.e-9 ? FQuat() : FQuat(A.GetSafeNormal(), 2 * Half * Blend);
#else
	return Builder::PartialRotation(Bone, Q, Blend);
#endif
}

struct Pose { Xf Local[NumBones]; Xf Root; };

/** Joint rotations of UpdateBodyAnimation's poses (SnorkelerCharacter.h, Body|Animation defaults). */
static Pose MakePose(const std::string& Name)
{
	Pose P;
	auto Set = [&P](ESnkBodyBone B, const Xf& R) { P.Local[(int32)B] = R; };
	typedef ESnkBodyBone E;
	if (Name == "swim" || Name == "reach")
	{
		const double Extra = (Name == "reach") ? 32 : 0;
		Set(E::ShoulderR, Rot(145 + Extra, 0, -12)); Set(E::ElbowR, Rot(Extra > 0 ? 0 : 10)); Set(E::HandR, Rot(0, -90));
		Set(E::ShoulderL, Rot(-8, 0, 14)); Set(E::ElbowL, Rot(12));
		Set(E::HipL, Rot(14)); Set(E::HipR, Rot(-14)); Set(E::KneeL, Rot(-8)); Set(E::KneeR, Rot(-30));
		Set(E::AnkleL, Rot(-55)); Set(E::AnkleR, Rot(-70));
		Set(E::Neck, Rot(22)); Set(E::Head, Rot(33));
	}
	else if (Name == "raise")
	{
		Set(E::ShoulderR, Rot(178, 0, 0)); Set(E::ShoulderL, Rot(178, 0, 0));
	}
	else if (Name == "walk")
	{
		Set(E::ShoulderR, Rot(16, 0, -7)); Set(E::ShoulderL, Rot(-16, 0, 7)); Set(E::ElbowR, Rot(12)); Set(E::ElbowL, Rot(12));
		Set(E::HipL, Rot(18)); Set(E::HipR, Rot(-18)); Set(E::KneeR, Rot(-24));
	}
	else
	{
		Set(E::ShoulderR, Rot(0, 0, -11)); Set(E::ShoulderL, Rot(0, 0, 11)); Set(E::ElbowR, Rot(8)); Set(E::ElbowL, Rot(8));
	}
	for (int32 B = 0; B < NumBones; ++B) { P.Local[B].T = FVector(Builder::GetBindOffset(B)); }
	return P;
}

struct Vtx { FVector P, N; float C[4]; float Paint[2] = { 0, 0 }; };
struct Mat { FVector Color; float Rough; int Kind; };   // Kind 0 plain, 1 skin, 2 floor, 3 glass
struct Tri { int A, B, C, M; };
struct Scene { std::vector<Vtx> V; std::vector<Tri> T; std::vector<Mat> M; };

static void PoseBones(const Pose& P, Xf* Body)
{
	Body[0] = P.Local[0];
	for (int32 B = 1; B < NumBones; ++B) { Body[B] = Then(P.Local[B], Body[Builder::GetParent(B)]); }
}
static std::vector<Xf> MakePalette(const FSnkBodyMesh& Mesh, const Pose& P)
{
	Xf Body[NumBones];
	PoseBones(P, Body);
	std::vector<Xf> Out;
	for (const FSnkSkinKey& K : Mesh.Keys)
	{
		Xf Posed = Body[K.Bone];
		if (K.Bone > 0 && K.Blend < 0.999f)
		{
			Xf Part = FromQuat(Partial(K.Bone, ToQuat(P.Local[K.Bone]), K.Blend));
			Part.T = FVector(Builder::GetBindOffset(K.Bone)) * (1 - K.Blend) + P.Local[K.Bone].T * K.Blend;
			Posed = Then(Part, Body[Builder::GetParent(K.Bone)]);
		}
		Out.push_back(Then(Move(-FVector(Builder::GetBindPosition(K.Bone))), Posed));
	}
	return Out;
}
static void AddMesh(Scene& S, const FSnkBodyMesh& Mesh, const std::vector<Xf>& Palette, const int* MatOf)
{
	for (int32 Sec = 0; Sec < Mesh.Sections.Num(); ++Sec)
	{
		const FSnkMeshSection& Src = Mesh.Sections[Sec];
		const int Base = (int)S.V.size();
		for (int32 I = 0; I < Src.Positions.Num(); ++I)
		{
			const Xf& X = Palette[Src.KeyIndex[I]];
			Vtx V{ X.Point(FVector(Src.Positions[I])), X.Dir(FVector(Src.Normals[I])), { 0, 1, 0, 0.5f } };
#ifndef SNK_BASELINE
			const FColor& C = Src.Colors[I];
			V.C[0] = C.R / 255.f; V.C[1] = C.G / 255.f; V.C[2] = C.B / 255.f; V.C[3] = C.A / 255.f;
			if (Src.Paint.Num() > 0) { V.Paint[0] = (float)Src.Paint[I].X; V.Paint[1] = (float)Src.Paint[I].Y; }
#endif
			S.V.push_back(V);
		}
		for (int32 I = 0; I < Src.Indices.Num(); I += 3) { S.T.push_back({ Base + Src.Indices[I], Base + Src.Indices[I + 1], Base + Src.Indices[I + 2], MatOf[Sec] }); }
	}
}
static void AddStatic(Scene& S, const UStaticMesh* Mesh, const Xf& X, int M)
{
	const int Base = (int)S.V.size();
	for (size_t I = 0; I < Mesh->Mesh.P.size(); ++I) { S.V.push_back(Vtx{ X.Point(Mesh->Mesh.P[I]), X.Dir(Mesh->Mesh.N[I]), { 0, 1, 0, .5f } }); }
	for (size_t I = 0; I + 2 < Mesh->Mesh.Idx.size(); I += 3) { S.T.push_back({ Base + Mesh->Mesh.Idx[I], Base + Mesh->Mesh.Idx[I + 1], Base + Mesh->Mesh.Idx[I + 2], M }); }
}
/** The engine sphere / cylinder at BuildBody's scale (a 100 cm primitive). */
static void AddPrimitive(Scene& S, bool bCylinder, const Xf& X, const FVector& Centre, const Xf& Turn, const FVector& Scale, int M)
{
	const int NU = 40, NV = bCylinder ? 1 : 20;
	const int Base = (int)S.V.size();
	for (int V = 0; V <= NV; ++V)
	{
		for (int U = 0; U <= NU; ++U)
		{
			const double A = 2 * UE_PI * U / NU, Ph = UE_PI * V / NV;
			const FVector L = bCylinder ? FVector(cos(A) * 50, sin(A) * 50, V ? 50 : -50) : FVector(cos(A) * sin(Ph) * 50, sin(A) * sin(Ph) * 50, cos(Ph) * 50);
			const FVector N = bCylinder ? FVector(cos(A) / Scale.X, sin(A) / Scale.Y, 0) : FVector(L.X / Scale.X, L.Y / Scale.Y, L.Z / Scale.Z);
			S.V.push_back({ X.Point(Turn.Dir(FVector(L.X * Scale.X, L.Y * Scale.Y, L.Z * Scale.Z)) + Centre), X.Dir(Turn.Dir(N.GetSafeNormal())), { 0, 1, 0, .5f } });
		}
	}
	for (int V = 0; V < NV; ++V) { for (int U = 0; U < NU; ++U) { const int A = Base + V * (NU + 1) + U; S.T.push_back({ A, A + 1, A + NU + 2, M }); S.T.push_back({ A, A + NU + 2, A + NU + 1, M }); } }
	if (bCylinder)
	{
		for (int End = 0; End < 2; ++End)
		{
			const int R = (int)S.V.size();
			const FVector N = X.Dir(Turn.Dir(FVector(0, 0, End ? 1 : -1)));
			for (int U = 0; U <= NU; ++U) { Vtx Q = S.V[Base + End * (NU + 1) + U]; Q.N = N; S.V.push_back(Q); }
			for (int U = 1; U + 1 < NU; ++U) { S.T.push_back({ R, R + U, R + U + 1, M }); }
		}
	}
}

#include "raytrace.inl"
#include "checks.inl"

int main(int Argc, char** Argv)
{
	if (Argc >= 2 && !strcmp(Argv[1], "test")) { return RunChecks(); }
	if (Argc >= 5 && !strcmp(Argv[1], "render")) { return RunRender(Argc, Argv); }
	fprintf(stderr, "usage: harness test | harness render out.ppm view pose [key=value ...]\n");
	return 2;
}
