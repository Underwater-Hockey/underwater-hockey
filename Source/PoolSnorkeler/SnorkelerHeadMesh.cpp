// Underwater Hockey - generated head (see SnorkelerBodyMesh.h, FSnkHeadOptions).
//
// How the face is made: the head is described as a solid (a smooth blend of simple shapes: skull, face,
// jaw, cheekbones, brow, nose, lips, lids; minus sockets, nostrils and creases) and its surface is found
// by casting one ray per grid point outward-in from around the head. A lofted tube with bumps on it, which
// is how the rest of the body is made, cannot hold a face: features meet at angles to the rings.
//
// Three things keep it sharp on few triangles:
//   * the grid is packed toward the face, and there toward the eyes, nose and mouth;
//   * grid points next to the edge of an eyelid or the line of the mouth are moved onto it, so those edges
//     are drawn by triangle edges and not by a staircase;
//   * the eyeballs are parts of their own, and the pupil, iris and white are drawn per pixel by M_Skin
//     from the angle stored in FSnkMeshSection::Paint.
//
// Space: HeadGear (origin at the skull centre, +X face, +Y right, +Z up), centimetres. The head is mirror
// symmetric; everything below describes the +Y half. The kit it has to fit is in BuildBody and
// SnorkelerGearMesh.cpp: the skull stays inside the cap's ellipsoid (centre (-1, 0, 4.5), radii 11.3 x 9.5
// x 9.5), the nose inside the mask, and the mouth is where the snorkel's mouthpiece starts (Z -7.4).

#include "SnorkelerBodyMesh.h"

namespace
{
	/** Proportions of one face. The numbers are centimetres added to the average face, or factors. */
	struct FSnkFace
	{
		float JawWide = 0.f;      // at the corners of the jaw
		float ChinOut = 0.f;      // chin forward
		float ChinWide = 0.f;
		float CheekOut = 0.f;     // cheekbones
		float CheekFull = 0.f;    // flesh below them
		float NoseOut = 0.f;      // tip forward
		float NoseLong = 0.f;     // tip down
		float NoseWide = 0.f;     // wings
		float BridgeWide = 0.f;
		float BridgeOut = 0.f;
		float LipFull = 1.f;
		float MouthWide = 0.f;
		float BrowOut = 0.f;      // brow ridge
		float BrowThick = 1.f;    // hair of the brow
		float BrowArch = 0.f;
		float EyeOpen = 1.f;
		float EyeTilt = 0.f;      // outer corner up
	};

	const FSnkFace& SnkGetFace(bool bFemale, int32 Face)
	{
		static const FSnkFace Male[FSnkHeadOptions::NumFaces] =
		{
			// jaw    chin          cheek        nose                      bridge        lip   mouth  brow                eye
			{  0.0f,  0.0f,  0.0f,  0.0f, 0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, 1.0f,  0.0f,  0.0f, 1.0f, 0.0f,  1.0f,  0.04f },
			{  0.5f,  0.3f,  0.3f,  0.1f, 0.2f, -0.2f,  0.1f,  0.28f, 0.12f,-0.15f, 1.3f,  0.15f,  0.1f, 1.15f,-0.05f, 0.95f, 0.0f },
			{ -0.4f, -0.1f, -0.2f,  0.2f,-0.3f,  0.3f,  0.3f, -0.08f,-0.05f, 0.25f, 0.85f,-0.1f,   0.0f, 0.85f, 0.1f,  0.95f, 0.02f },
			{  0.2f,  0.1f,  0.1f,  0.3f, 0.1f, -0.25f,-0.1f,  0.12f, 0.05f,-0.25f, 1.1f,  0.0f,  -0.2f, 0.9f, 0.0f,  0.82f, 0.12f },
		};
		static const FSnkFace Female[FSnkHeadOptions::NumFaces] =
		{
			{ -0.7f, -0.35f,-0.35f, 0.0f, 0.1f, -0.35f,-0.25f,-0.18f,-0.12f,-0.1f, 1.15f,-0.15f, -0.35f, 0.62f, 0.2f,  1.08f, 0.06f },
			{ -0.5f, -0.25f,-0.2f,  0.1f, 0.25f,-0.45f,-0.15f, 0.08f, 0.0f, -0.25f, 1.4f,  0.0f,  -0.3f, 0.7f, 0.15f, 1.05f, 0.04f },
			{ -0.9f, -0.3f, -0.4f,  0.2f,-0.1f, -0.1f,  0.0f, -0.2f, -0.15f, 0.05f, 1.0f, -0.2f,  -0.3f, 0.55f, 0.25f, 1.08f, 0.05f },
			{ -0.6f, -0.35f,-0.25f, 0.25f,0.2f, -0.5f, -0.25f,-0.05f,-0.05f,-0.35f, 1.15f,-0.1f,  -0.45f, 0.6f, 0.1f,  0.95f, 0.13f },
		};
		const int32 Index = FMath::Clamp(Face, 0, FSnkHeadOptions::NumFaces - 1);
		return bFemale ? Female[Index] : Male[Index];
	}

	float SnkHeadSmooth(float From, float To, float V)
	{
		const float T = FMath::Clamp((V - From) / (To - From), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	/** Union and intersection of two solids with the seam rounded over a width K. */
	float SnkBlendMin(float A, float B, float K)
	{
		const float H = FMath::Max(K - FMath::Abs(A - B), 0.f) / K;
		return FMath::Min(A, B) - H * H * K * 0.25f;
	}
	float SnkBlendMax(float A, float B, float K) { return -SnkBlendMin(-A, -B, K); }

	/** Distance (near enough) to an ellipsoid and to a capsule whose radius runs from RA to RB. */
	float SnkEllipsoid(const FVector3f& P, const FVector3f& C, const FVector3f& R)
	{
		const FVector3f Q(P.X - C.X, P.Y - C.Y, P.Z - C.Z);
		const FVector3f A(Q.X / R.X, Q.Y / R.Y, Q.Z / R.Z);
		const FVector3f B(A.X / R.X, A.Y / R.Y, A.Z / R.Z);
		const float K0 = A.Size();
		const float K1 = B.Size();
		return (K1 < 1.e-5f) ? -FMath::Min(R.X, FMath::Min(R.Y, R.Z)) : K0 * (K0 - 1.f) / K1;
	}
	float SnkCapsule(const FVector3f& P, const FVector3f& A, const FVector3f& B, float RA, float RB)
	{
		const FVector3f PA = P - A;
		const FVector3f BA = B - A;
		const float T = FMath::Clamp(FVector3f::DotProduct(PA, BA) / BA.SizeSquared(), 0.f, 1.f);
		return (PA - BA * T).Size() - FMath::Lerp(RA, RB, T);
	}

	// ---- the solid --------------------------------------------------------------------------------
	constexpr float SnkEyeRadius = 1.62f;    // larger than life, so that the lids wrap a gentle curve
	constexpr float SnkLidThick = 0.17f;
	constexpr float SnkEyeHalfWidth = 1.60f;
	constexpr float SnkMouthZ = -7.3f;

	struct FSnkHeadShape
	{
		FSnkFace F;
		bool bFemale = false;
		bool bBare = false;
		FVector3f Eye;          // centre of the +Y eyeball
		float MouthHalf = 2.5f;

		FSnkHeadShape(const FSnkHeadOptions& Options)
			: F(SnkGetFace(Options.bFemale, Options.Face)), bFemale(Options.bFemale), bBare(Options.bBare)
			, Eye(bFemale ? 6.35f : 6.5f, bFemale ? 3.08f : 3.2f, 1.45f)
			, MouthHalf(2.5f + F.MouthWide)
		{
		}

		/** Height of the closed mouth at a distance from the middle. */
		float MouthLine(float Y) const { return SnkMouthZ + 0.10f * FMath::Square(Y / 2.5f) - 0.05f * FMath::Exp(-FMath::Square(Y / 0.5f)); }

		/** > 0 inside the red of the lips, in centimetres from its edge. */
		float LipDepth(float Y, float Z) const
		{
			const float S = Y / MouthHalf;
			if (S >= 1.f) { return -1.f; }
			const float Bow = 0.13f * FMath::Exp(-FMath::Square((Y - 0.62f) / 0.42f)) - 0.05f * FMath::Exp(-FMath::Square(Y / 0.3f));
			const float Top = SnkMouthZ + (0.66f * F.LipFull) * (1.f - FMath::Pow(S, 1.7f)) + Bow * (1.f - S);
			const float Low = SnkMouthZ - (0.92f * F.LipFull) * (1.f - FMath::Pow(S, 2.3f));
			return FMath::Min(Top - Z, Z - Low);
		}

		/** < 0 inside the opening between the lids, over Y (outward) and Z off the eye's centre. */
		float EyeOpening(float Y, float Z) const
		{
			const float S = FMath::Clamp(Y / SnkEyeHalfWidth, -1.6f, 1.6f);
			const float Lift = Z - Y * F.EyeTilt;
			// The upper lid peaks a little toward the nose, the lower one a little away from it.
			const float SU = S + 0.16f * (1.f - S * S);
			const float SL = S - 0.18f * (1.f - S * S);
			const float Upper = 0.78f * F.EyeOpen * (1.f - FMath::Pow(FMath::Abs(SU), 2.3f));
			const float Lower = -0.64f * F.EyeOpen * (1.f - FMath::Pow(FMath::Abs(SL), 2.1f));
			return FMath::Max(Lift - Upper, Lower - Lift);
		}

		/** Centimetres inside the hairline (negative on bare skin), roughly. */
		float HairDepth(const FVector3f& P) const
		{
			const float Y = FMath::Abs(P.Y);
			// Across the forehead, higher at the temples on men.
			const float Forehead = (bFemale ? 8.6f : 8.5f) + (bFemale ? -0.05f : 0.13f) * Y * SnkHeadSmooth(0.f, 5.f, Y);
			// Down the side: behind the temple, in front of the ear, over it, and behind it to the nape.
			const float Burn = bFemale ? 1.6f : -1.0f;
			float Side = FMath::Lerp(Burn, 4.6f, SnkHeadSmooth(1.5f, 2.7f, P.X));
			Side = FMath::Lerp(Side, 9.2f, SnkHeadSmooth(2.6f, 6.6f, P.X));
			Side = FMath::Lerp(2.3f, Side, SnkHeadSmooth(-0.2f, 0.9f, P.X));
			Side = FMath::Lerp(-5.0f, Side, SnkHeadSmooth(-4.0f, -2.4f, P.X));
			const float Line = FMath::Lerp(Forehead, Side, FMath::Max(SnkHeadSmooth(4.2f, 6.2f, Y), SnkHeadSmooth(4.5f, 1.f, P.X)));
			const float Ragged = 0.10f * FMath::Sin(P.Y * 3.3f + P.X * 2.3f) + 0.06f * FMath::Sin(P.Y * 7.7f - P.X * 5.1f);
			return P.Z - Line + Ragged;
		}
		float Hair(const FVector3f& P) const { return SnkHeadSmooth(-0.45f, 0.65f, HairDepth(P)); }

		/** A soft furrow along a line, for creases: cutting a capsule out would leave a V. */
		static float Furrow(const FVector3f& P, const FVector3f& A, const FVector3f& B, float Depth, float Width)
		{
			const float Away = SnkCapsule(P, A, B, 0.f, 0.f) / Width;
			return (Away > 3.f) ? 0.f : Depth * FMath::Exp(-Away * Away);
		}

		/** Distance to the hollow of the nostril. */
		float Nostril(const FVector3f& P) const
		{
			const float Slim = bFemale ? 0.78f : 0.95f;
			return SnkEllipsoid(P, FVector3f(9.2f + F.NoseOut * 0.5f, 0.70f * (bFemale ? 0.92f : 1.f) + F.NoseWide * 0.6f, -4.15f - F.NoseLong),
				FVector3f(0.66f * Slim, 0.33f * Slim, 0.60f * Slim));
		}

		/** The solid's distance, negative inside. P is on the +Y half. */
		float Distance(const FVector3f& In) const
		{
			// A hair's breadth of rounding instead of a crease where the two mirrored halves meet.
			const FVector3f P(In.X, FMath::Sqrt(In.Y * In.Y + 0.02f), In.Z);
			const float Small = bFemale ? 0.965f : 1.f;

			float D = 0.f;
			auto Dent = [&D, &P](const FVector3f& A, const FVector3f& B, float Depth, float Width) { D += Furrow(P, A, B, Depth, Width); };

			// Skull, face and jaw.
			D = SnkEllipsoid(P, FVector3f(-1.f, 0.f, 4.15f), FVector3f(10.1f * Small, 7.85f * Small, 8.7f * (bFemale ? 0.98f : 1.f)));
			D = SnkBlendMin(D, SnkEllipsoid(P, FVector3f(2.3f, 0.f, -1.2f), FVector3f(6.5f, 6.15f * Small, 8.6f)), 2.4f);
			D = SnkBlendMin(D, SnkCapsule(P, FVector3f(0.6f, (4.35f + F.JawWide) * Small, -5.0f), FVector3f(5.9f + F.ChinOut, 1.2f + F.ChinWide, -9.3f), 1.65f, 1.55f), 2.6f);
			D = SnkBlendMin(D, SnkEllipsoid(P, FVector3f(6.6f + F.ChinOut, 0.f, -9.75f), FVector3f(1.85f, 1.9f + F.ChinWide, 1.55f)), 1.4f);
			// The rounded front the teeth give the mouth.
			D = SnkBlendMin(D, SnkEllipsoid(P, FVector3f(4.6f, 0.f, -6.5f), FVector3f(4.05f, 3.7f, 3.5f)), 2.0f);
			// Cheekbones and the flesh under them.
			D = SnkBlendMin(D, SnkCapsule(P, FVector3f(6.0f, 4.1f, -1.5f), FVector3f(2.2f, 5.9f + F.CheekOut * 0.5f, -0.3f), 1.55f + F.CheekOut * 0.6f, 1.0f), 2.2f);
			D = SnkBlendMin(D, SnkEllipsoid(P, FVector3f(5.0f, 3.6f, -4.6f), FVector3f(2.3f + F.CheekFull, 1.9f + F.CheekFull, 2.6f)), 2.2f);
			// The temple, so that the brow's end does not stand over a hole.
			D = SnkBlendMin(D, SnkEllipsoid(P, FVector3f(3.6f, 4.3f * Small, 2.2f), FVector3f(3.1f, 2.75f, 3.4f)), 1.6f);
			// Brow.
			D = SnkBlendMin(D, SnkCapsule(P, FVector3f(8.0f + F.BrowOut, 1.6f, 3.35f), FVector3f(6.1f + F.BrowOut * 0.6f, 5.2f, 3.3f), 0.95f, 0.85f), 1.5f);

			// Sockets, then the lids closed round the eyeball.
			D = SnkBlendMax(D, -SnkEllipsoid(P, FVector3f(9.6f, 3.0f, 1.55f), FVector3f(2.35f, 2.05f, 1.35f)), 1.3f);
			const FVector3f ToEye = P - Eye;
			D = SnkBlendMin(D, ToEye.Size() - (SnkEyeRadius + SnkLidThick), 0.85f);
			// Fold above the upper lid, bag under the lower one, inner corner drawn in.
			Dent(FVector3f(Eye.X + 1.62f, Eye.Y - 1.1f, Eye.Z + 0.86f), FVector3f(Eye.X + 0.95f, Eye.Y + 1.5f, Eye.Z + 0.92f), 0.09f, 0.22f);
			Dent(FVector3f(Eye.X + 1.6f, Eye.Y - 1.4f, Eye.Z - 0.85f), FVector3f(Eye.X + 1.5f, Eye.Y + 0.5f, Eye.Z - 1.35f), 0.10f, 0.34f);

			// Nose: bridge, ball of the tip, wings, the strip between the nostrils.
			const float Slim = bFemale ? 0.88f : 1.f;
			const float TipX = 9.95f + F.NoseOut;
			const float TipZ = -3.0f - F.NoseLong;
			float Nose = SnkCapsule(P, FVector3f(8.05f + F.BridgeOut, 0.f, 2.7f), FVector3f(9.25f + F.BridgeOut * 0.6f + F.NoseOut * 0.5f, 0.f, -0.4f), (0.72f + F.BridgeWide) * Slim, (0.80f + F.BridgeWide) * Slim);
			Nose = SnkBlendMin(Nose, SnkCapsule(P, FVector3f(9.15f + F.BridgeOut * 0.6f + F.NoseOut * 0.5f, 0.f, -0.4f), FVector3f(TipX, 0.f, TipZ), (0.80f + F.BridgeWide) * Slim, (0.92f + F.NoseWide * 0.3f) * Slim), 1.0f);
			Nose = SnkBlendMin(Nose, SnkEllipsoid(P, FVector3f(8.75f, 1.22f + F.NoseWide, TipZ - 0.45f), FVector3f(1.10f, 0.62f, 0.76f)), 0.95f);
			Nose = SnkBlendMin(Nose, SnkCapsule(P, FVector3f(8.4f, 0.f, TipZ - 1.05f), FVector3f(TipX - 0.3f, 0.f, TipZ - 0.45f), 0.36f, 0.45f), 0.5f);
			D = SnkBlendMin(D, Nose, 1.25f);
			// The groove round the wing, and the nostril.
			Dent(FVector3f(8.8f, 2.0f + F.NoseWide, TipZ + 0.1f), FVector3f(8.4f, 1.95f + F.NoseWide, TipZ - 1.0f), 0.16f, 0.32f);
			D = SnkBlendMax(D, -Nostril(P), 0.22f);

			// Crease from the wing of the nose to the corner of the mouth, groove of the upper lip.
			Dent(FVector3f(8.35f, 2.35f + F.NoseWide, -4.2f), FVector3f(7.35f, 3.4f, -7.0f), bFemale ? 0.12f : 0.20f, 0.50f);
			Dent(FVector3f(8.7f, 0.f, -4.9f), FVector3f(8.75f, 0.f, -6.3f), 0.14f, 0.34f);

			// Lips.
			const float Full = F.LipFull;
			const float Wide = MouthHalf;
			const float Low = bFemale ? 7.98f : 8.16f;      // how far the lower lip comes forward
			D = SnkBlendMin(D, SnkCapsule(P, FVector3f(8.42f, 0.45f, -6.98f), FVector3f(7.05f, Wide - 0.25f, -7.18f), 0.42f * Full, 0.16f), 0.40f);
			D = SnkBlendMin(D, SnkCapsule(P, FVector3f(Low, 0.f, -7.80f), FVector3f(Low - 0.24f, 1.0f, -7.76f), 0.44f * Full, 0.42f * Full), 0.75f);
			D = SnkBlendMin(D, SnkCapsule(P, FVector3f(Low - 0.24f, 1.0f, -7.76f), FVector3f(7.0f, Wide - 0.3f, -7.4f), 0.42f * Full, 0.14f), 0.55f);
			// Corner of the mouth and the hollow under the lower lip.
			Dent(FVector3f(7.6f, Wide - 0.12f, SnkMouthZ), FVector3f(7.4f, Wide + 0.12f, SnkMouthZ - 0.12f), 0.10f, 0.34f);
			Dent(FVector3f(8.2f, 0.f, -8.85f), FVector3f(7.7f, 1.2f, -8.75f), bFemale ? 0.20f : 0.30f, 0.62f);

			if (bBare)
			{
				// Cropped hair, or longer hair tied back in a bun.
				const float Amount = SnkHeadSmooth(-0.4f, 2.2f, HairDepth(In));
				if (Amount > 0.f)
				{
					const float Tufts = 0.05f * FMath::Sin(In.X * 3.1f + In.Z * 1.7f) * FMath::Sin(In.Y * 3.7f + In.Z * 2.3f);
					D -= Amount * ((bFemale ? 0.42f : 0.30f) + 0.35f * SnkHeadSmooth(5.f, 12.f, In.Z) + Tufts);
				}
				if (bFemale) { D = SnkBlendMin(D, SnkEllipsoid(P, FVector3f(-11.6f, 0.f, 4.8f), FVector3f(2.7f, 2.9f, 2.7f)), 0.5f); }
			}
			return D;
		}

		FVector3f Normal(const FVector3f& P) const
		{
			// Four samples on a tetrahedron instead of six on the axes. The mirrored half is met by the rounding
			// in Distance, so the samples may cross Y 0.
			constexpr float E = 0.05f;
			const FVector3f K[4] = { FVector3f(1.f, -1.f, -1.f), FVector3f(-1.f, -1.f, 1.f), FVector3f(-1.f, 1.f, -1.f), FVector3f(1.f, 1.f, 1.f) };
			FVector3f N(0.f, 0.f, 0.f);
			for (const FVector3f& Dir : K) { N += Dir * Distance(P + Dir * E); }
			return N.GetSafeNormal(1.e-12f, FVector3f(1.f, 0.f, 0.f));
		}
	};

	// ---- casting ----------------------------------------------------------------------------------
	const FVector3f SnkHeadCentre(0.6f, 0.f, -0.9f);

	FVector3f SnkHeadRay(float Azimuth, float Elevation)
	{
		return FVector3f(FMath::Cos(Elevation) * FMath::Cos(Azimuth), FMath::Cos(Elevation) * FMath::Sin(Azimuth), FMath::Sin(Elevation));
	}

	/** Outermost point of the solid along a ray from the head's centre. */
	FVector3f SnkHeadCast(const FSnkHeadShape& Shape, const FVector3f& Dir)
	{
		float T = 18.f;
		for (int32 Step = 0; Step < 48; ++Step)
		{
			const float D = Shape.Distance(SnkHeadCentre + Dir * T);
			if (D < 0.004f) { break; }
			T -= D * 0.85f;
			if (T < 1.f) { T = 1.f; break; }
		}
		return SnkHeadCentre + Dir * T;
	}

	/** Where a ray meets the sphere of Radius round the eye (its nearest approach if it misses). */
	FVector3f SnkEyeCast(const FSnkHeadShape& Shape, const FVector3f& Dir, float Radius)
	{
		const FVector3f ToEye = Shape.Eye - SnkHeadCentre;
		const float Along = FVector3f::DotProduct(ToEye, Dir);
		const float Miss = ToEye.SizeSquared() - Along * Along;
		return SnkHeadCentre + Dir * (Along + FMath::Sqrt(FMath::Max(Radius * Radius - Miss, 0.f)));
	}

	float SnkEyeEdge(const FSnkHeadShape& Shape, const FVector3f& Dir)
	{
		if (Dir.X < 0.3f) { return 1.f; }
		const FVector3f Q = SnkEyeCast(Shape, Dir, SnkEyeRadius) - Shape.Eye;
		// Rays past the ball's side graze it at a small Y again; only its front counts.
		return (Q.X < 0.2f) ? 1.f : Shape.EyeOpening(Q.Y, Q.Z);
	}

	/** Splits From..To into Count steps whose size follows 1 / Density. */
	void SnkSpread(float From, float To, int32 Count, TFunctionRef<float(float)> Density, TArray<float>& Out)
	{
		constexpr int32 Fine = 720;
		TArray<float> Sum;
		Sum.Add(0.f);
		for (int32 Index = 0; Index < Fine; ++Index)
		{
			Sum.Add(Sum[Index] + Density(FMath::Lerp(From, To, (static_cast<float>(Index) + 0.5f) / Fine)));
		}
		int32 At = 0;
		for (int32 Index = 0; Index <= Count; ++Index)
		{
			const float Want = Sum[Fine] * static_cast<float>(Index) / static_cast<float>(Count);
			while (At < Fine - 1 && Sum[At + 1] < Want) { ++At; }
			const float Part = FMath::Clamp((Want - Sum[At]) / FMath::Max(Sum[At + 1] - Sum[At], 1.e-6f), 0.f, 1.f);
			Out.Add(FMath::Lerp(From, To, (static_cast<float>(At) + Part) / Fine));
		}
	}

	struct FSnkHeadWriter
	{
		FSnkMeshSection& S;

		int32 Vertex(const FVector3f& P, const FVector3f& N, const FColor& C, const FVector2D& Paint)
		{
			S.Positions.Add(P);
			S.Normals.Add(N);
			S.KeyIndex.Add(0);
			S.Colors.Add(C);
			S.Paint.Add(Paint);
			return S.Positions.Num() - 1;
		}

		/** UE's front side is the one Cross(B - A, C - A) points away from. Slivers at the poles are dropped. */
		void Triangle(int32 A, int32 B, int32 C)
		{
			if (A == B || B == C || A == C) { return; }
			S.Indices.Add(A);
			S.Indices.Add(B);
			S.Indices.Add(C);
		}
	};

	FColor SnkHeadColor(float Flush, float Open, float Beard, float Shine)
	{
		auto Byte = [](float V) -> uint8 { return static_cast<uint8>(FMath::RoundToInt32(FMath::Clamp(V, 0.f, 1.f) * 255.f)); };
		return FColor(Byte(Flush), Byte(Open), Byte(Beard), Byte(Shine));
	}

	/** Colour and hair of a point on the skin. */
	void SnkPaintFace(const FSnkHeadShape& Shape, const FVector3f& P, const FVector3f& N, bool bCoarse, FColor& OutColor, FVector2D& OutPaint)
	{
		const float Y = FMath::Abs(P.Y);
		const bool bFront = P.X > 5.f;
		const float Lip = bFront ? Shape.LipDepth(Y, P.Z) : -1.f;
		const float Red = SnkHeadSmooth(-0.10f, 0.14f, Lip);
		auto Spot = [&P, Y](float X, float SpotY, float Z, float R) -> float
		{
			return FMath::Exp(-(FMath::Square(P.X - X) + FMath::Square(Y - SpotY) + FMath::Square(P.Z - Z)) / (R * R));
		};
		float Flush = 0.10f + 0.24f * Spot(6.6f, 4.4f, -2.2f, 2.4f) + 0.30f * Spot(10.4f, 0.f, -3.4f, 1.3f) + 0.22f * Spot(9.f, 1.6f, -3.7f, 0.8f)
			+ 0.18f * Spot(Shape.Eye.X + 1.4f, Shape.Eye.Y, Shape.Eye.Z, 1.4f) + 0.10f * Spot(7.6f, 0.f, -10.f, 1.6f);
		Flush = FMath::Lerp(FMath::Clamp(Flush, 0.f, 0.5f), 0.78f, Red);

		// Openness from the solid itself: how far away the nearest surface is, seen from just above the skin.
		float Open = 1.f;
		for (const float Reach : { 0.35f, 0.9f })
		{
			const FVector3f Q = P + N * Reach;
			Open = FMath::Min(Open, FMath::Clamp(Shape.Distance(FVector3f(Q.X, FMath::Abs(Q.Y), Q.Z)) / (0.62f * Reach), 0.f, 1.f) * 0.65f + 0.35f);
		}
		// Up the nostrils it is dark.
		const float Nostril = Shape.Nostril(FVector3f(P.X, Y, P.Z));
		Open *= FMath::Lerp(bCoarse ? 0.45f : 0.15f, 1.f, SnkHeadSmooth(0.0f, 0.18f, Nostril));

		// Stubble: jaw, chin, upper lip and throat.
		const float Cheek = -4.6f + 0.42f * FMath::Max(Y - 3.4f, 0.f) + ((P.X < 4.f) ? 0.5f * (4.f - P.X) : 0.f);
		float Beard = SnkHeadSmooth(0.5f, -0.9f, P.Z - Cheek) * SnkHeadSmooth(-1.6f, 0.6f, P.X) * (1.f - SnkHeadSmooth(-0.25f, 0.02f, Lip));
		if (P.Z >= 0.f) { Beard = 0.f; }

		// Hair: scalp and brows.
		float Hair = Shape.Hair(FVector3f(P.X, Y, P.Z));
		if (bFront)
		{
			const float T = FMath::Clamp((Y - 1.15f) / 3.9f, 0.f, 1.f);
			const float Middle = 3.05f + Shape.F.BrowArch * 1.2f + (0.55f + Shape.F.BrowArch) * FMath::Sin(T * 2.4f) - 0.35f * T * T;
			const float Half = 0.40f * Shape.F.BrowThick * (1.f - 0.72f * FMath::Pow(T, 1.6f));
			const float Along = SnkHeadSmooth(0.85f, 2.1f, Y) * SnkHeadSmooth(5.25f, 4.4f, Y);
			const float Edge = bCoarse ? 0.48f : 0.30f;
			const float InnerRim = !Shape.bBare && !Shape.bFemale ? SnkHeadSmooth(2.55f, 3.45f, Y) : 1.f;
			Hair = FMath::Max(Hair, 0.85f * Along * InnerRim * SnkHeadSmooth(Edge, -Edge * 0.6f, FMath::Abs(P.Z - Middle) - Half));
		}
		float Shine = 0.52f + 0.16f * Red + 0.10f * Spot(10.4f, 0.f, -2.6f, 1.6f) + 0.05f * Spot(9.f, 0.f, 6.5f, 3.f);
		Shine = FMath::Lerp(Shine, 0.32f, FMath::Clamp(Hair, 0.f, 1.f));
		Shine = FMath::Lerp(0.f, Shine, SnkHeadSmooth(0.f, 0.25f, Nostril));
		OutColor = SnkHeadColor(Flush, Open, Beard, Shine);
		OutPaint = FVector2D(FMath::Clamp(Hair, 0.f, 1.f), 0.f);
	}

	/** The skin: a grid of rays, moved onto the edges of the lids and the line of the mouth. */
	void SnkBuildHeadSkin(const FSnkHeadShape& Shape, int32 Tier, bool bFine, FSnkHeadWriter& Writer)
	{
		constexpr float Deg = UE_PI / 180.f;
		const int32 Half = (Tier == 0) ? (bFine ? 44 : 20) : ((Tier == 1) ? 8 : 4);      // columns from nose to nape
		const int32 Rows = (Tier == 0) ? (bFine ? 76 : 32) : ((Tier == 1) ? 10 : 6);
		const bool bEyes = (Tier == 0);
		TArray<float> Cols, Lines;
		SnkSpread(0.f, 180.f, Half, [Tier](float A) -> float
		{
			return 1.f + ((Tier == 0) ? 4.6f : 1.f) * (1.f - SnkHeadSmooth(32.f, 62.f, A));
		}, Cols);
		SnkSpread(-90.f, 90.f, Rows, [Tier](float E) -> float
		{
			const float Face = SnkHeadSmooth(-62.f, -48.f, E) * (1.f - SnkHeadSmooth(26.f, 40.f, E));
			const float Mouth = SnkHeadSmooth(-48.f, -43.f, E) * (1.f - SnkHeadSmooth(-36.f, -32.f, E));
			const float Eyes = SnkHeadSmooth(7.f, 12.f, E) * (1.f - SnkHeadSmooth(23.f, 28.f, E));
			return 1.f + ((Tier == 0) ? 2.6f * Face + 1.6f * Mouth + 1.8f * Eyes : 0.4f * Face);
		}, Lines);

		enum : uint8 { Plain, Lid, Inside, Mouth };
		const int32 Stride = Half + 1;
		TArray<float> Az, El;
		TArray<uint8> Kind;
		for (int32 Row = 0; Row <= Rows; ++Row)
		{
			for (int32 Col = 0; Col <= Half; ++Col)
			{
				Az.Add(Cols[Col] * Deg);
				El.Add(Lines[Row] * Deg);
				Kind.Add(Plain);
			}
		}

		if (bEyes)
		{
			// The lids. Every grid edge that crosses the opening moves its nearer end onto the crossing.
			auto Edge = [&Shape](float A, float E) -> float { return SnkEyeEdge(Shape, SnkHeadRay(A, E)); };
			auto Snap = [&](int32 A, int32 B)
			{
				if (Kind[A] == Lid || Kind[B] == Lid) { return; }
				const float FromA = Edge(Az[A], El[A]);
				const float FromB = Edge(Az[B], El[B]);
				if ((FromA < 0.f) == (FromB < 0.f)) { return; }
				float Lo = 0.f, Hi = 1.f;
				for (int32 Step = 0; Step < 14; ++Step)
				{
					const float Mid = 0.5f * (Lo + Hi);
					const bool bSame = (Edge(FMath::Lerp(Az[A], Az[B], Mid), FMath::Lerp(El[A], El[B], Mid)) < 0.f) == (FromA < 0.f);
					(bSame ? Lo : Hi) = Mid;
				}
				const int32 Moved = (Hi < 0.5f) ? A : B;
				const float NewAz = FMath::Lerp(Az[A], Az[B], Hi);
				const float NewEl = FMath::Lerp(El[A], El[B], Hi);
				Az[Moved] = NewAz;
				El[Moved] = NewEl;
				Kind[Moved] = Lid;
			};
			for (int32 Row = 1; Row < Rows; ++Row)
			{
				for (int32 Col = 1; Col + 1 < Half; ++Col)
				{
					const int32 Here = Row * Stride + Col;
					if (Row + 1 < Rows) { Snap(Here, Here + Stride); }
				}
			}
			for (int32 Row = 1; Row < Rows; ++Row)
			{
				for (int32 Col = 1; Col + 1 < Half; ++Col) { Snap(Row * Stride + Col, Row * Stride + Col + 1); }
			}
			for (int32 Index = 0; Index < Kind.Num(); ++Index)
			{
				if (Kind[Index] == Plain && Edge(Az[Index], El[Index]) < 0.f) { Kind[Index] = Inside; }
			}

			// The mouth: one point of each column moves up or down onto the line between the lips.
			for (int32 Col = 0; Col < Half; ++Col)
			{
				if (Az[(Rows / 2) * Stride + Col] > 0.6f) { break; }
				float Best = 1.e9f;
				int32 BestRow = INDEX_NONE;
				float BestEl = 0.f;
				float LineEl = -40.f * Deg;
				const float A = Cols[Col] * Deg;
				bool bOnMouth = false;
				for (int32 Step = 0; Step < 5; ++Step)
				{
					const FVector3f P = SnkHeadCast(Shape, SnkHeadRay(A, LineEl));
					bOnMouth = P.Y < Shape.MouthHalf - 0.05f;
					LineEl += 0.9f * (Shape.MouthLine(P.Y) - P.Z) / 10.f;
				}
				if (!bOnMouth) { break; }
				for (int32 Row = 1; Row < Rows; ++Row)
				{
					const float Away = FMath::Abs(El[Row * Stride + Col] - LineEl);
					if (Away < Best) { Best = Away; BestRow = Row; BestEl = LineEl; }
				}
				El[BestRow * Stride + Col] = BestEl;
				Kind[BestRow * Stride + Col] = Mouth;
			}
		}

		// Cast, colour, and write both halves. The middle and back columns are shared.
		TArray<int32> Right, Left;
		int32 Poles[2] = { INDEX_NONE, INDEX_NONE };
		for (int32 Row = 0; Row <= Rows; ++Row)
		{
			for (int32 Col = 0; Col <= Half; ++Col)
			{
				const int32 Index = Row * Stride + Col;
				const bool bPole = (Row == 0 || Row == Rows);
				if (bPole && Poles[Row == 0 ? 0 : 1] != INDEX_NONE)
				{
					Right.Add(Poles[Row == 0 ? 0 : 1]);
					Left.Add(Poles[Row == 0 ? 0 : 1]);
					continue;
				}
				const bool bMiddle = (Col == 0 || Col == Half);
				const FVector3f Dir = SnkHeadRay(bMiddle ? (Col == 0 ? 0.f : UE_PI) : Az[Index], El[Index]);
				FVector3f P = SnkHeadCast(Shape, Dir);
				if (bMiddle || bPole) { P.Y = 0.f; }
				FVector3f N = Shape.Normal(P);
				FColor Color;
				FVector2D Paint;
				if (Kind[Index] == Inside)
				{
					// Behind the eyeball's surface: only there to carry the lid's edge inward.
					P = SnkEyeCast(Shape, Dir, SnkEyeRadius - 0.16f);
					N = (P - Shape.Eye).GetSafeNormal();
					Color = SnkHeadColor(0.8f, 0.35f, 0.f, 0.7f);
					Paint = FVector2D(0.f, 0.f);
				}
				else
				{
					SnkPaintFace(Shape, P, N, !bFine, Color, Paint);
					if (Tier > 0)
					{
						// No eyes on the coarse heads: a dark hollow stands for them.
						const float Near = FMath::Exp(-(FMath::Square((P.Y - Shape.Eye.Y) / 1.4f) + FMath::Square((P.Z - Shape.Eye.Z) / 1.1f)));
						if (P.X > 4.f) { Color.G = static_cast<uint8>(static_cast<float>(Color.G) * (1.f - 0.6f * Near)); }
					}
					if (Kind[Index] == Lid)
					{
						// Lashes: the upper edge is lined, the lower one only a little.
						const FVector3f Q = P - Shape.Eye;
						const bool bUpper = Q.Z - Q.Y * Shape.F.EyeTilt > 0.f;
						Paint.X = bUpper ? (Shape.bFemale ? 0.95f : 0.62f) : (Shape.bFemale ? 0.30f : 0.12f);
						Color.R = 150;
					}
					else if (Kind[Index] == Mouth)
					{
						P = P - N * 0.16f;
						Color = SnkHeadColor(1.f, 0.22f, 0.f, 0.5f);
					}
				}
				if (bMiddle) { N.Y = 0.f; N = N.GetSafeNormal(); }
				if (bPole) { N = FVector3f(0.f, 0.f, Row == 0 ? -1.f : 1.f); }
				const int32 R = Writer.Vertex(P, N, Color, Paint);
				Right.Add(R);
				if (bPole) { Poles[Row == 0 ? 0 : 1] = R; }
				Left.Add((bMiddle || bPole) ? R : Writer.Vertex(FVector3f(P.X, -P.Y, P.Z), FVector3f(N.X, -N.Y, N.Z), Color, Paint));
			}
		}
		for (int32 Row = 0; Row < Rows; ++Row)
		{
			for (int32 Col = 0; Col < Half; ++Col)
			{
				const int32 A = Row * Stride + Col;     // lower, nearer the nose
				const int32 B = A + 1;
				const int32 C = A + Stride;
				const int32 D = C + 1;
				// Never let a diagonal join the inside of an eye to the skin across its lid; otherwise the shorter one.
				auto Across = [&Kind](int32 P, int32 Q) { return (Kind[P] == Inside && Kind[Q] == Plain) || (Kind[P] == Plain && Kind[Q] == Inside); };
				const FSnkMeshSection& S = Writer.S;
				bool bAD = (S.Positions[Right[A]] - S.Positions[Right[D]]).SizeSquared() <= (S.Positions[Right[B]] - S.Positions[Right[C]]).SizeSquared();
				if (Across(A, D)) { bAD = false; }
				else if (Across(B, C)) { bAD = true; }
				else if (Kind[A] == Mouth && Kind[D] == Mouth) { bAD = true; }
				else if (Kind[B] == Mouth && Kind[C] == Mouth) { bAD = false; }
				if (bAD)
				{
					Writer.Triangle(Right[A], Right[D], Right[B]);
					Writer.Triangle(Right[A], Right[C], Right[D]);
					Writer.Triangle(Left[A], Left[B], Left[D]);
					Writer.Triangle(Left[A], Left[D], Left[C]);
				}
				else
				{
					Writer.Triangle(Right[A], Right[C], Right[B]);
					Writer.Triangle(Right[B], Right[C], Right[D]);
					Writer.Triangle(Left[A], Left[B], Left[C]);
					Writer.Triangle(Left[B], Left[D], Left[C]);
				}
			}
		}
	}

	/** One eyeball: a sphere with its pole at the pupil, so the angle off the gaze is exact along it. */
	void SnkBuildEye(const FSnkHeadShape& Shape, float Side, bool bFine, FSnkHeadWriter& Writer)
	{
		static const float Angles[] = { 0.f, 12.f, 24.f, 38.f, 54.f, 72.f, 110.f, 180.f };
		constexpr int32 NumAngles = UE_ARRAY_COUNT(Angles);
		const int32 Around = bFine ? 24 : 10;
		const FVector3f Centre(Shape.Eye.X, Shape.Eye.Y * Side, Shape.Eye.Z);
		TArray<int32> Last, Ring;
		for (int32 Index = 0; Index < NumAngles; ++Index)
		{
			if (!bFine && (Index == 1 || Index == 3)) { continue; }
			const float Off = Angles[Index] * UE_PI / 180.f;
			const bool bPole = (Index == 0 || Index + 1 == NumAngles);
			Ring.Reset();
			int32 Pole = INDEX_NONE;
			for (int32 Step = 0; Step < Around; ++Step)
			{
				if (bPole && Step > 0) { Ring.Add(Pole); continue; }
				const float Turn = 2.f * UE_PI * static_cast<float>(Step) / static_cast<float>(Around);
				const FVector3f N(FMath::Cos(Off), FMath::Sin(Off) * FMath::Cos(Turn), FMath::Sin(Off) * FMath::Sin(Turn));
				// The lids shade the ball, the upper one most.
				const float Edge = -Shape.EyeOpening(N.Y * Side * SnkEyeRadius, N.Z * SnkEyeRadius);
				const float Upper = SnkHeadSmooth(0.55f, 0.1f, N.Z * SnkEyeRadius);
				const float Open = FMath::Lerp(0.35f, 1.f, SnkHeadSmooth(-0.1f, 0.42f, Edge)) * FMath::Lerp(0.72f, 1.f, Upper);
				Pole = Writer.Vertex(Centre + N * SnkEyeRadius, N, SnkHeadColor(0.f, Open, 0.f, 1.f), FVector2D(0.f, 1.f + Angles[Index] / 90.f));
				Ring.Add(Pole);
			}
			for (int32 Step = 0; Step < Last.Num(); ++Step)
			{
				const int32 Next = (Step + 1) % Around;
				Writer.Triangle(Last[Step], Ring[Next], Ring[Step]);
				Writer.Triangle(Last[Step], Last[Next], Ring[Next]);
			}
			Last = Ring;
		}
	}

	/** One ear: a dished shell with a rolled rim, closed behind where it meets the head. */
	void SnkBuildEar(const FSnkHeadShape& Shape, float Side, bool bFine, FSnkHeadWriter& Writer)
	{
		static const float Rings[] = { 0.f, 0.22f, 0.40f, 0.54f, 0.66f, 0.76f, 0.86f, 0.95f, 1.0f };
		const int32 Around = bFine ? 32 : 14;
		const float Size = Shape.bFemale ? 0.92f : 1.f;
		// Attached along its front edge, standing off the head behind; the top leans back.
		const FVector3f Forward(0.89f, -0.42f, 0.16f);
		const FVector3f Up(-0.18f, 0.0f, 0.98f);
		const FVector3f Out(0.42f, 0.90f, 0.08f);
		const FVector3f Base(-0.9f, Shape.bFemale ? 7.35f : 7.65f, 0.1f);
		auto At = [&](float R, float Turn, bool bBack) -> FVector3f
		{
			const float C = FMath::Cos(Turn), Sn = FMath::Sin(Turn);
			// Egg-shaped, broad above, with a narrow lobe.
			const float U = R * 1.75f * C * (1.f + 0.22f * Sn);
			const float V = R * ((Sn > 0.f) ? 3.0f : 3.3f) * Sn;
			const float Low = SnkHeadSmooth(-1.6f, -2.5f, V);             // the lobe has no rim
			const float Front = SnkHeadSmooth(0.5f, 0.95f, C);            // nor does the edge at the cheek
			float H = 0.52f * FMath::Exp(-FMath::Square((R - 0.90f) / 0.10f)) * (1.f - Low) * (1.f - 0.6f * Front);
			H -= 0.18f * FMath::Exp(-FMath::Square((R - 0.74f) / 0.08f)) * (1.f - Low) * (1.f - Front);
			H += 0.34f * FMath::Exp(-FMath::Square((R - 0.56f) / 0.12f)) * SnkHeadSmooth(0.35f, -0.3f, C) * (1.f - Low);
			H -= 0.95f * FMath::Exp(-(FMath::Square((U - 0.35f) / 0.75f) + FMath::Square((V + 0.55f) / 0.95f)));
			H += 0.50f * FMath::Exp(-(FMath::Square((U - 1.35f) / 0.35f) + FMath::Square((V + 0.55f) / 0.55f)));
			H += 0.12f * Low;
			if (bBack) { H = -0.42f - 1.1f * (1.f - R); }
			const FVector3f P = Base + (Forward * U + Up * V + Out * H) * Size;
			return FVector3f(P.X, P.Y * Side, P.Z);
		};
		const int32 First = Writer.S.Positions.Num();
		const int32 FirstIndex = Writer.S.Indices.Num();
		TArray<int32> Last, Ring;
		const int32 NumFront = UE_ARRAY_COUNT(Rings);
		for (int32 Index = 0; Index < NumFront + 3; ++Index)
		{
			if (!bFine && Index < NumFront && (Index == 1 || Index == 3 || Index == 5)) { continue; }
			const bool bBack = Index >= NumFront;
			static const float BackRings[] = { 0.96f, 0.6f, 0.f };
			const float R = bBack ? BackRings[Index - NumFront] : Rings[Index];
			const bool bPole = (R <= 0.f);
			Ring.Reset();
			int32 Pole = INDEX_NONE;
			for (int32 Step = 0; Step < Around; ++Step)
			{
				if (bPole && Step > 0) { Ring.Add(Pole); continue; }
				const float Turn = 2.f * UE_PI * static_cast<float>(Step) / static_cast<float>(Around);
				const float C = FMath::Cos(Turn), Sn = FMath::Sin(Turn);
				const float U = R * 1.75f * C * (1.f + 0.22f * Sn), V = R * 3.f * Sn;
				const float Bowl = FMath::Exp(-(FMath::Square((U - 0.35f) / 0.8f) + FMath::Square((V + 0.55f) / 1.0f)));
				const float Open = bBack ? 0.6f : 1.f - 0.65f * Bowl - 0.25f * FMath::Exp(-FMath::Square((R - 0.74f) / 0.08f));
				Pole = Writer.Vertex(At(R, Turn, bBack), FVector3f(0.f, 0.f, 0.f), SnkHeadColor(0.34f + 0.2f * R, Open, 0.f, 0.5f), FVector2D(0.f, 0.f));
				Ring.Add(Pole);
			}
			for (int32 Step = 0; Step < Last.Num(); ++Step)
			{
				const int32 Next = (Step + 1) % Around;
				if (Side > 0.f)
				{
					Writer.Triangle(Last[Step], Ring[Step], Ring[Next]);
					Writer.Triangle(Last[Step], Ring[Next], Last[Next]);
				}
				else
				{
					Writer.Triangle(Last[Step], Ring[Next], Ring[Step]);
					Writer.Triangle(Last[Step], Last[Next], Ring[Next]);
				}
			}
			Last = Ring;
		}
		// Smooth normals from the faces.
		FSnkMeshSection& S = Writer.S;
		for (int32 Index = FirstIndex; Index < S.Indices.Num(); Index += 3)
		{
			const int32 A = S.Indices[Index], B = S.Indices[Index + 1], C = S.Indices[Index + 2];
			const FVector3f N = FVector3f::CrossProduct(S.Positions[C] - S.Positions[A], S.Positions[B] - S.Positions[A]);
			S.Normals[A] += N;
			S.Normals[B] += N;
			S.Normals[C] += N;
		}
		for (int32 Index = First; Index < S.Normals.Num(); ++Index)
		{
			S.Normals[Index] = S.Normals[Index].GetSafeNormal(1.e-12f, FVector3f(0.f, Side, 0.f));
		}
	}
}

TSharedPtr<const FSnkBodyMesh> FSnorkelerBodyMeshBuilder::GetHead(const FSnkHeadOptions& Options)
{
	// Game thread only, like GetBody.
	static TMap<int32, TSharedPtr<const FSnkBodyMesh>> Cache;
	FSnkHeadOptions Use = Options;
	Use.Tier = FMath::Clamp(Options.Tier, 0, 2);
	Use.bFine = Options.bFine && Use.Tier == 0;
	Use.Face = FMath::Clamp(Options.Face, 0, FSnkHeadOptions::NumFaces - 1);
	const int32 CacheKey = Use.Tier | (Use.bFemale ? 0x10 : 0) | (Use.bFine ? 0x20 : 0) | (Use.bBare ? 0x40 : 0) | (Use.Face << 8);
	if (const TSharedPtr<const FSnkBodyMesh>* Found = Cache.Find(CacheKey)) { return *Found; }

	TSharedRef<FSnkBodyMesh> Mesh = MakeShared<FSnkBodyMesh>();
	FSnkBodyMesh& Out = Mesh.Get();
	Out.Sections.SetNum(static_cast<int32>(ESnkBodySection::Count));
	FSnkSkinKey HeadKey;
	HeadKey.Bone = static_cast<uint8>(ESnkBodyBone::Head);
	HeadKey.Blend = 1.f;
	Out.Keys.Add(HeadKey);
	const FSnkHeadShape Shape(Use);
	FSnkHeadWriter Writer{ Out.Sections[static_cast<int32>(ESnkBodySection::Skin)] };
	SnkBuildHeadSkin(Shape, Use.Tier, Use.bFine, Writer);
	if (Use.Tier == 0)
	{
		for (const float Side : { -1.f, 1.f })
		{
			SnkBuildEye(Shape, Side, Use.bFine, Writer);
			if (Use.bBare) { SnkBuildEar(Shape, Side, Use.bFine, Writer); }
		}
	}
	TSharedPtr<const FSnkBodyMesh> Shared = Mesh;
	Cache.Add(CacheKey, Shared);
	return Shared;
}
