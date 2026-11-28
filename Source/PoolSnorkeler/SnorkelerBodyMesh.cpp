// Underwater Hockey - generated skin-and-suit body mesh (see SnorkelerBodyMesh.h).
//
// How the shape is made: every part is a LOFT, a stack of closed cross-section rings joined into a
// tube. A ring is a superellipse with separate radii on each side of its centre (front / back and
// left / right), so a calf can bulge behind, a chest in front and a palm on its palm side. Rings
// whose radii are all zero are poles, which round the tube off. Normals are smoothed over the whole
// loft BEFORE it is split into material sections, so a waistband or a glove cuff is a colour change
// on one smooth surface, not a crease.
//
// Why the parts overlap where they do: the torso / neck, both arms (shoulder to fingertips' base)
// and both legs (hip to heel) are each one loft with the joints INSIDE them, and the rings around a
// knee, an elbow, the wrist, the neck and the top of the thigh are skinned to a partial rotation of
// the joint (FSnkSkinKey::Blend), so those joints bend as smooth skin. The shoulder and the hip are
// ball joints that swing up to 180 degrees (the stick arm reaches along the body, a referee's arm goes
// straight up), which no skinning of a single surface survives, so there the limb's rounded top is
// buried in the torso and rotates rigidly inside it - the same trick a real deltoid plays. Feet,
// fingers, the thumb and the glove padding are separate small closed lofts riding one joint each.
//
// Sizes are for the rig's ~180 cm athlete and are all body-space centimetres (heights are Z above the
// soles). Joint positions come from BuildBody and must stay in step with SnkBoneOffsets below.

#include "SnorkelerBodyMesh.h"

namespace
{
	constexpr int32 SnkBoneCount = static_cast<int32>(ESnkBodyBone::Count);
	constexpr uint8 SnkSkin = static_cast<uint8>(ESnkBodySection::Skin);
	constexpr uint8 SnkSuit = static_cast<uint8>(ESnkBodySection::Suit);
	constexpr uint8 SnkGlove = static_cast<uint8>(ESnkBodySection::Glove);
	constexpr uint8 SnkTop = static_cast<uint8>(ESnkBodySection::Top);
	/** Where the two bust lobes peak, radians off the front centre line (~26 degrees). */
	constexpr float SnkLobeAngle = 0.45f;

	/** Parent of each bone in ESnkBodyBone order; mirrors the joint tree BuildBody makes. */
	const int8 SnkBoneParents[SnkBoneCount] =
	{
		-1,          // Root (BodyRoot)
		0,           // Pelvis
		1,           // Spine
		2,           // Chest
		3,           // Neck
		4,           // Head (HeadGear)
		1, 6, 7,     // HipL, KneeL, AnkleL (FootGearL)
		1, 9, 10,    // HipR, KneeR, AnkleR (FootGearR)
		3, 12, 13,   // ShoulderL, ElbowL, HandL
		3, 15, 16,   // ShoulderR, ElbowR, HandR
	};

	/** MakeJoint offsets from BuildBody, same order. */
	FVector3f SnkBoneOffset(int32 Bone)
	{
		switch (static_cast<ESnkBodyBone>(Bone))
		{
		case ESnkBodyBone::Pelvis:    return FVector3f(0.f, 0.f, 90.f);
		case ESnkBodyBone::Chest:     return FVector3f(0.f, 0.f, 58.f);
		case ESnkBodyBone::Neck:      return FVector3f(0.f, 0.f, 4.f);
		case ESnkBodyBone::Head:      return FVector3f(0.f, 0.f, 16.f);
		case ESnkBodyBone::HipL:      return FVector3f(0.f, -9.5f, 0.f);
		case ESnkBodyBone::HipR:      return FVector3f(0.f, 9.5f, 0.f);
		case ESnkBodyBone::KneeL:
		case ESnkBodyBone::KneeR:     return FVector3f(0.f, 0.f, -42.f);
		case ESnkBodyBone::AnkleL:
		case ESnkBodyBone::AnkleR:    return FVector3f(0.f, 0.f, -40.f);
		case ESnkBodyBone::ShoulderL: return FVector3f(0.f, -19.f, 0.f);
		case ESnkBodyBone::ShoulderR: return FVector3f(0.f, 19.f, 0.f);
		case ESnkBodyBone::ElbowL:
		case ESnkBodyBone::ElbowR:    return FVector3f(0.f, 0.f, -30.f);
		case ESnkBodyBone::HandL:
		case ESnkBodyBone::HandR:     return FVector3f(0.f, 0.f, -27.f);
		default:                      return FVector3f::ZeroVector;   // Root, Spine
		}
	}

	/** The left-side twin of a right-side bone (tables below are written for the right side). */
	ESnkBodyBone SnkMirrorBone(ESnkBodyBone Bone, bool bLeft)
	{
		if (!bLeft) { return Bone; }
		switch (Bone)
		{
		case ESnkBodyBone::HipR:      return ESnkBodyBone::HipL;
		case ESnkBodyBone::KneeR:     return ESnkBodyBone::KneeL;
		case ESnkBodyBone::AnkleR:    return ESnkBodyBone::AnkleL;
		case ESnkBodyBone::ShoulderR: return ESnkBodyBone::ShoulderL;
		case ESnkBodyBone::ElbowR:    return ESnkBodyBone::ElbowL;
		case ESnkBodyBone::HandR:     return ESnkBodyBone::HandL;
		default:                      return Bone;
		}
	}

	/** One cross-section. Radii are measured from Centre along +/-AxisU and +/-AxisV; all four zero
	    makes a pole. Section is the material of the band from this ring to the NEXT one. */
	struct FSnkRing
	{
		FVector3f Centre = FVector3f::ZeroVector;
		FVector3f AxisU = FVector3f(0.f, 1.f, 0.f);
		FVector3f AxisV = FVector3f(1.f, 0.f, 0.f);
		float UPos = 0.f;
		float UNeg = 0.f;
		float VPos = 0.f;
		float VNeg = 0.f;
		/** Superellipse exponent: 2 is an ellipse, higher is boxier (a torso is ~2.4). */
		float Exponent = 2.f;
		/** Extra push along +AxisV concentrated in a ~12 degree wedge: the nose. */
		float NoseAmp = 0.f;
		/** Extra push along +AxisV in two soft lobes SnkLobeAngle either side of the front centre line,
		    with a shallow dip between them: the bust on the female torso. */
		float LobeAmp = 0.f;
		uint16 Key = 0;
		uint8 Section = 0;

		bool IsPole() const { return UPos <= 0.f && UNeg <= 0.f && VPos <= 0.f && VNeg <= 0.f; }
	};

	/** A ring spec in a table: At is the position along the loft (a body Z for vertical parts). */
	struct FSnkRow
	{
		float At;
		float UPos;
		float UNeg;
		float VPos;
		float VNeg;
		float OffV;
		ESnkBodyBone Bone;
		float Blend;
		/** Highest detail tier that still keeps this ring. */
		int32 MaxTier;
	};

	struct FSnkTri
	{
		int32 A;
		int32 B;
		int32 C;
		uint8 Section;
	};

	class FSnkMeshWriter
	{
	public:
		explicit FSnkMeshWriter(FSnkBodyMesh& InTarget) : Target(InTarget)
		{
			Target.Sections.SetNum(static_cast<int32>(ESnkBodySection::Count));
		}

		/** Palette index for a (bone, blend) pair, de-duplicated. A zero blend is the parent, rigidly. */
		uint16 Key(ESnkBodyBone Bone, float Blend)
		{
			int32 BoneIndex = static_cast<int32>(Bone);
			float W = FMath::Clamp(Blend, 0.f, 1.f);
			if (W <= 0.001f && SnkBoneParents[BoneIndex] >= 0)
			{
				BoneIndex = SnkBoneParents[BoneIndex];
				W = 1.f;
			}
			W = FMath::RoundToFloat(W * 64.f) / 64.f;
			for (int32 Index = 0; Index < Target.Keys.Num(); ++Index)
			{
				if (Target.Keys[Index].Bone == BoneIndex && FMath::IsNearlyEqual(Target.Keys[Index].Blend, W, 0.001f))
				{
					return static_cast<uint16>(Index);
				}
			}
			FSnkSkinKey NewKey;
			NewKey.Bone = static_cast<uint8>(BoneIndex);
			NewKey.Blend = W;
			return static_cast<uint16>(Target.Keys.Add(NewKey));
		}

		/** Joins Rings into one closed surface with Radial vertices per ring. */
		void Loft(const TArray<FSnkRing>& Rings, int32 Radial)
		{
			const int32 NumSides = FMath::Max(Radial, 3);
			TArray<FVector3f> Pos;
			TArray<uint16> VertKey;
			TArray<int32> RingStart;
			RingStart.Reserve(Rings.Num());

			for (const FSnkRing& Ring : Rings)
			{
				RingStart.Add(Pos.Num());
				if (Ring.IsPole())
				{
					Pos.Add(Ring.Centre);
					VertKey.Add(Ring.Key);
					continue;
				}
				const float Shape = 2.f / FMath::Max(Ring.Exponent, 0.5f);
				for (int32 Side = 0; Side < NumSides; ++Side)
				{
					// Theta 0 is +AxisV (the front of a vertical part), 90 degrees is +AxisU.
					const float Theta = 2.f * UE_PI * static_cast<float>(Side) / static_cast<float>(NumSides);
					const float SinT = FMath::Sin(Theta);
					const float CosT = FMath::Cos(Theta);
					const float AlongU = FMath::Sign(SinT) * FMath::Pow(FMath::Abs(SinT), Shape) * (SinT >= 0.f ? Ring.UPos : Ring.UNeg);
					float AlongV = FMath::Sign(CosT) * FMath::Pow(FMath::Abs(CosT), Shape) * (CosT >= 0.f ? Ring.VPos : Ring.VNeg);
					if (Ring.NoseAmp > 0.f && CosT > 0.f)
					{
						AlongV += Ring.NoseAmp * FMath::Pow(CosT, 32.f);
					}
					if (Ring.LobeAmp > 0.f && CosT > 0.f)
					{
						// cos^10 of the distance from the nearer lobe centre: ~1 at the lobe, ~0.34 on the
						// centre line between them, ~0 by the side of the ribs. Symmetric, so a mirrored
						// U axis gives the same shape.
						const float FromFront = FMath::Abs(FMath::Atan2(SinT, CosT));
						AlongV += Ring.LobeAmp * FMath::Pow(FMath::Max(FMath::Cos(FromFront - SnkLobeAngle), 0.f), 10.f);
					}
					Pos.Add(Ring.Centre + Ring.AxisU * AlongU + Ring.AxisV * AlongV);
					VertKey.Add(Ring.Key);
				}
			}

			TArray<FSnkTri> Tris;
			// Each triangle is oriented on its own against a point inside the part, so neither the
			// ring order nor a mirrored axis can ever turn a surface inside out. UE draws the side a
			// triangle's Cross(B - A, C - A) points AWAY from (see
			// UKismetProceduralMeshLibrary::GenerateBoxMesh: its +Z face's cross product is -Z).
			auto AddTri = [&Tris, &Pos](int32 IA, int32 IB, int32 IC, uint8 Section, const FVector3f& Inside)
			{
				const FVector3f Cross = FVector3f::CrossProduct(Pos[IB] - Pos[IA], Pos[IC] - Pos[IA]);
				if (Cross.SizeSquared() < 1.e-10f) { return; }
				const FVector3f Centroid = (Pos[IA] + Pos[IB] + Pos[IC]) / 3.f;
				FSnkTri Tri;
				Tri.A = IA;
				Tri.B = IB;
				Tri.C = IC;
				Tri.Section = Section;
				if (FVector3f::DotProduct(Cross, Centroid - Inside) > 0.f) { Swap(Tri.B, Tri.C); }
				Tris.Add(Tri);
			};

			for (int32 RingIndex = 0; RingIndex + 1 < Rings.Num(); ++RingIndex)
			{
				const FSnkRing& Lower = Rings[RingIndex];
				const FSnkRing& Upper = Rings[RingIndex + 1];
				const bool bLowerPole = Lower.IsPole();
				const bool bUpperPole = Upper.IsPole();
				if (bLowerPole && bUpperPole) { continue; }
				const int32 S0 = RingStart[RingIndex];
				const int32 S1 = RingStart[RingIndex + 1];
				if (!bLowerPole && !bUpperPole)
				{
					const FVector3f Inside = (Lower.Centre + Upper.Centre) * 0.5f;
					for (int32 Side = 0; Side < NumSides; ++Side)
					{
						const int32 Next = (Side + 1) % NumSides;
						AddTri(S0 + Side, S0 + Next, S1 + Next, Lower.Section, Inside);
						AddTri(S0 + Side, S1 + Next, S1 + Side, Lower.Section, Inside);
					}
				}
				else if (bLowerPole)
				{
					for (int32 Side = 0; Side < NumSides; ++Side)
					{
						AddTri(S0, S1 + Side, S1 + (Side + 1) % NumSides, Lower.Section, Upper.Centre);
					}
				}
				else
				{
					for (int32 Side = 0; Side < NumSides; ++Side)
					{
						AddTri(S0 + Side, S0 + (Side + 1) % NumSides, S1, Lower.Section, Lower.Centre);
					}
				}
			}

			// Smooth, area-weighted normals over the whole loft (the negated front-face cross product
			// points out of the surface).
			TArray<FVector3f> Nrm;
			Nrm.Init(FVector3f::ZeroVector, Pos.Num());
			for (const FSnkTri& Tri : Tris)
			{
				const FVector3f Face = -FVector3f::CrossProduct(Pos[Tri.B] - Pos[Tri.A], Pos[Tri.C] - Pos[Tri.A]);
				Nrm[Tri.A] += Face;
				Nrm[Tri.B] += Face;
				Nrm[Tri.C] += Face;
			}
			for (FVector3f& Normal : Nrm)
			{
				Normal = Normal.GetSafeNormal(1.e-6f, FVector3f(0.f, 0.f, 1.f));
			}

			// Split into sections. A ring shared by two materials is emitted into both, with the same
			// position, key and normal, so the seam is watertight at every pose.
			TArray<int32> Remap;
			for (int32 SectionIndex = 0; SectionIndex < Target.Sections.Num(); ++SectionIndex)
			{
				FSnkMeshSection& Dst = Target.Sections[SectionIndex];
				Remap.Init(INDEX_NONE, Pos.Num());
				for (const FSnkTri& Tri : Tris)
				{
					if (Tri.Section != SectionIndex) { continue; }
					for (const int32 Corner : { Tri.A, Tri.B, Tri.C })
					{
						if (Remap[Corner] == INDEX_NONE)
						{
							Remap[Corner] = Dst.Positions.Add(Pos[Corner]);
							Dst.Normals.Add(Nrm[Corner]);
							Dst.KeyIndex.Add(VertKey[Corner]);
						}
						Dst.Indices.Add(Remap[Corner]);
					}
				}
			}
		}

		/** A closed ellipsoid: Rings latitude rings between two poles on AxisW. */
		void Ellipsoid(const FVector3f& Centre, const FVector3f& AxisU, const FVector3f& AxisV, const FVector3f& AxisW,
			float RadiusU, float RadiusV, float RadiusW, int32 Rings, int32 Radial, uint16 SkinKey, uint8 Section)
		{
			TArray<FSnkRing> Out;
			for (int32 Lat = 0; Lat <= Rings + 1; ++Lat)
			{
				const float Phi = UE_PI * static_cast<float>(Lat) / static_cast<float>(Rings + 1);
				FSnkRing Ring;
				Ring.Centre = Centre - AxisW * (FMath::Cos(Phi) * RadiusW);
				Ring.AxisU = AxisU;
				Ring.AxisV = AxisV;
				if (Lat > 0 && Lat <= Rings)
				{
					const float Around = FMath::Sin(Phi);
					Ring.UPos = Ring.UNeg = RadiusU * Around;
					Ring.VPos = Ring.VNeg = RadiusV * Around;
				}
				Ring.Key = SkinKey;
				Ring.Section = Section;
				Out.Add(Ring);
			}
			Loft(Out, Radial);
		}

		/** A two-segment digit (finger or thumb): from Base along DirA for LenA, then along DirB for
		    LenB, with a rounded tip. Width is the breadth across the hand's +X, Thick the other way. */
		void Digit(const FVector3f& Base, const FVector3f& DirA, float LenA, const FVector3f& DirB, float LenB,
			float Width, float Thick, int32 Radial, uint16 SkinKey, uint8 Section)
		{
			const FVector3f DA = DirA.GetSafeNormal();
			const FVector3f DB = DirB.GetSafeNormal();
			const FVector3f Knuckle = Base + DA * LenA;
			const FVector3f Tip = Knuckle + DB * LenB;
			const FVector3f DMid = (DA + DB).GetSafeNormal(1.e-6f, DA);

			TArray<FSnkRing> Out;
			auto AddRing = [&Out, SkinKey, Section, Width, Thick](const FVector3f& At, const FVector3f& Along, float Scale)
			{
				// Width runs across the hand (+X) wherever the digit allows it; the thumb leans toward
				// +X, so the axis is +X made perpendicular to the digit.
				FVector3f AcrossU = FVector3f(1.f, 0.f, 0.f) - Along * Along.X;
				AcrossU = AcrossU.GetSafeNormal(1.e-6f, FVector3f(0.f, 1.f, 0.f));
				FSnkRing Ring;
				Ring.Centre = At;
				Ring.AxisU = AcrossU;
				Ring.AxisV = FVector3f::CrossProduct(Along, AcrossU).GetSafeNormal();
				Ring.UPos = Ring.UNeg = Width * 0.5f * Scale;
				Ring.VPos = Ring.VNeg = Thick * 0.5f * Scale;
				Ring.Key = SkinKey;
				Ring.Section = Section;
				Out.Add(Ring);
			};
			AddRing(Base - DA * (Thick * 0.55f), DA, 0.f);        // pole, buried in the palm
			AddRing(Base - DA * 0.2f, DA, 1.f);
			AddRing(Base + DA * (LenA * 0.5f), DA, 0.97f);
			AddRing(Knuckle, DMid, 0.93f);
			AddRing(Knuckle + DB * (LenB * 0.5f), DB, 0.88f);
			AddRing(Tip - DB * (Thick * 0.3f), DB, 0.78f);
			AddRing(Tip + DB * (Thick * 0.2f), DB, 0.f);          // pole: the fingertip
			Loft(Out, Radial);
		}

		/** A vertical part (torso, arm, leg) from a table. Side is +1 right / -1 left: it mirrors the
		    table's +U (the outer side) and swaps right-side bones for their left twins. */
		void VerticalPart(const TArray<FSnkRow>& Rows, int32 Tier, int32 Radial, float Side, float CentreY,
			float Exponent, TFunctionRef<uint8(float BandFrom, float BandTo)> SectionOf,
			TFunctionRef<float(float At)> InflateAt, TFunctionRef<float(float At)> LobeAt)
		{
			const bool bLeft = Side < 0.f;
			TArray<const FSnkRow*> Kept;
			for (const FSnkRow& Row : Rows)
			{
				if (Row.MaxTier >= Tier) { Kept.Add(&Row); }
			}
			TArray<FSnkRing> Out;
			for (int32 Index = 0; Index < Kept.Num(); ++Index)
			{
				const FSnkRow& Row = *Kept[Index];
				FSnkRing Ring;
				Ring.Centre = FVector3f(Row.OffV, CentreY, Row.At);
				Ring.AxisU = FVector3f(0.f, Side, 0.f);
				Ring.AxisV = FVector3f(1.f, 0.f, 0.f);
				const bool bPole = (Row.UPos <= 0.f && Row.UNeg <= 0.f && Row.VPos <= 0.f && Row.VNeg <= 0.f);
				const float Extra = bPole ? 0.f : InflateAt(Row.At);
				Ring.UPos = bPole ? 0.f : Row.UPos + Extra;
				Ring.UNeg = bPole ? 0.f : Row.UNeg + Extra;
				Ring.VPos = bPole ? 0.f : Row.VPos + Extra;
				Ring.VNeg = bPole ? 0.f : Row.VNeg + Extra;
				Ring.LobeAmp = bPole ? 0.f : LobeAt(Row.At);
				Ring.Exponent = Exponent;
				Ring.Key = Key(SnkMirrorBone(Row.Bone, bLeft), Row.Blend);
				Ring.Section = (Index + 1 < Kept.Num()) ? SectionOf(Row.At, Kept[Index + 1]->At) : SnkSkin;
				Out.Add(Ring);
			}
			Loft(Out, Radial);
		}

	private:
		FSnkBodyMesh& Target;
	};

	// ---------------------------------------------------------------------------------------------
	// Torso + neck: one loft from the crotch up into the skull. Z ascending. U = half-width (Y),
	// V = front (+X) / back (-X), OffV = centre X. The neck's top two rings and its closing pole sit
	// inside the head mesh, which is a separate component so the mask view can hide it.
	// ---------------------------------------------------------------------------------------------
	const TArray<FSnkRow>& SnkTorsoRows()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			//  Z      half-W half-W front  back   cx     bone      blend tier
			{  78.5f,  0.0f,  0.0f,  0.0f,  0.0f, -1.0f, B::Pelvis, 1.00f, 2 },   // crotch
			{  81.0f,  9.0f,  9.0f,  6.5f,  7.5f, -1.0f, B::Pelvis, 1.00f, 2 },
			{  85.0f, 14.5f, 14.5f,  9.0f, 11.0f, -1.0f, B::Pelvis, 1.00f, 1 },
			{  90.0f, 16.8f, 16.8f, 10.0f, 12.5f, -0.5f, B::Pelvis, 1.00f, 2 },   // hips, seat
			{  96.0f, 16.5f, 16.5f, 10.0f, 12.0f,  0.0f, B::Pelvis, 1.00f, 1 },
			{ 102.0f, 15.2f, 15.2f, 10.0f, 10.5f,  0.0f, B::Spine,  0.50f, 1 },
			{ 104.0f, 14.8f, 14.8f,  9.8f, 10.2f,  0.0f, B::Spine,  0.80f, 2 },   // waistband
			{ 109.0f, 14.0f, 14.0f,  9.6f,  9.6f,  0.0f, B::Spine,  1.00f, 1 },   // waist
			{ 116.0f, 14.2f, 14.2f, 10.4f,  9.8f,  0.0f, B::Spine,  1.00f, 2 },
			{ 124.0f, 14.9f, 14.9f, 11.4f, 10.4f,  0.0f, B::Spine,  1.00f, 1 },   // lower ribs
			{ 132.0f, 15.4f, 15.4f, 12.0f, 11.0f,  0.0f, B::Spine,  1.00f, 2 },   // chest
			{ 139.0f, 16.2f, 16.2f, 11.6f, 11.4f,  0.0f, B::Chest,  0.50f, 1 },
			{ 145.0f, 17.2f, 17.2f, 10.0f, 10.4f,  0.0f, B::Chest,  1.00f, 2 },   // shoulder line
			{ 149.0f, 15.6f, 15.6f,  8.0f,  8.8f, -0.2f, B::Chest,  1.00f, 2 },   // neckline
			{ 152.0f, 11.5f, 11.5f,  6.6f,  7.2f, -0.4f, B::Neck,   0.35f, 1 },   // trapezius
			{ 154.5f,  7.4f,  7.4f,  6.0f,  6.4f, -0.6f, B::Neck,   0.70f, 2 },
			{ 157.0f,  6.2f,  6.2f,  5.8f,  5.8f, -0.8f, B::Neck,   1.00f, 1 },   // neck
			{ 161.0f,  5.9f,  5.9f,  5.6f,  5.6f, -1.3f, B::Head,   0.35f, 2 },
			{ 165.0f,  5.6f,  5.6f,  5.3f,  5.4f, -1.5f, B::Head,   0.75f, 1 },
			{ 170.5f,  0.0f,  0.0f,  0.0f,  0.0f, -1.5f, B::Head,   1.00f, 2 },   // inside the skull
		};
		return Rows;
	}

	// ---------------------------------------------------------------------------------------------
	// Female torso + neck: the same loft on the same joints, reshaped. Against the male table the
	// seat and hips are ~1 cm wider and fuller behind, the waist ~1.2 cm narrower and flatter, the
	// shoulder line ~1.4 cm narrower with a slimmer neck and trapezius, and the chest has one extra
	// ring (122 / 128 / 133 replace 124 / 132) so the bust (LobeAt, see SnkTorsoLobeFemale) has an
	// under-bust line. Every ring whose Z the section rules key on (104, 145, 149) is kept.
	// ---------------------------------------------------------------------------------------------
	const TArray<FSnkRow>& SnkTorsoRowsFemale()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			//  Z      half-W half-W front  back   cx     bone      blend tier
			{  78.5f,  0.0f,  0.0f,  0.0f,  0.0f, -1.2f, B::Pelvis, 1.00f, 2 },   // crotch
			{  81.0f,  9.4f,  9.4f,  6.4f,  8.0f, -1.2f, B::Pelvis, 1.00f, 2 },
			{  85.0f, 15.4f, 15.4f,  9.0f, 11.8f, -1.2f, B::Pelvis, 1.00f, 1 },
			{  90.0f, 17.8f, 17.8f,  9.8f, 13.6f, -0.8f, B::Pelvis, 1.00f, 2 },   // hips, seat
			{  96.0f, 17.3f, 17.3f,  9.6f, 12.8f, -0.3f, B::Pelvis, 1.00f, 1 },
			{ 102.0f, 15.4f, 15.4f,  9.2f, 10.8f,  0.0f, B::Spine,  0.50f, 1 },
			{ 104.0f, 14.6f, 14.6f,  9.0f, 10.2f,  0.0f, B::Spine,  0.80f, 2 },
			{ 109.0f, 12.8f, 12.8f,  8.6f,  8.8f,  0.0f, B::Spine,  1.00f, 1 },   // waist
			{ 116.0f, 12.9f, 12.9f,  9.0f,  8.8f,  0.0f, B::Spine,  1.00f, 2 },
			{ 122.0f, 13.5f, 13.5f,  9.7f,  9.3f,  0.0f, B::Spine,  1.00f, 1 },   // under the bust
			{ 128.0f, 14.1f, 14.1f, 10.4f,  9.7f,  0.0f, B::Spine,  1.00f, 2 },   // bust
			{ 133.0f, 14.5f, 14.5f, 10.6f, 10.0f,  0.0f, B::Spine,  1.00f, 1 },
			{ 139.0f, 14.9f, 14.9f, 10.2f, 10.3f,  0.0f, B::Chest,  0.50f, 1 },
			{ 145.0f, 15.8f, 15.8f,  9.0f,  9.6f,  0.0f, B::Chest,  1.00f, 2 },   // shoulder line
			{ 149.0f, 14.2f, 14.2f,  7.4f,  8.2f, -0.2f, B::Chest,  1.00f, 2 },   // neckline
			{ 152.0f, 10.4f, 10.4f,  6.0f,  6.6f, -0.4f, B::Neck,   0.35f, 1 },   // trapezius
			{ 154.5f,  6.6f,  6.6f,  5.5f,  5.9f, -0.6f, B::Neck,   0.70f, 2 },
			{ 157.0f,  5.5f,  5.5f,  5.3f,  5.3f, -0.8f, B::Neck,   1.00f, 1 },   // neck
			{ 161.0f,  5.3f,  5.3f,  5.1f,  5.1f, -1.3f, B::Head,   0.35f, 2 },
			{ 165.0f,  5.0f,  5.0f,  4.9f,  5.0f, -1.5f, B::Head,   0.75f, 1 },
			{ 170.5f,  0.0f,  0.0f,  0.0f,  0.0f, -1.5f, B::Head,   1.00f, 2 },   // inside the skull
		};
		return Rows;
	}

	/** Bust lobes on the female torso, cm of extra front at a ring's Z (0 below 118 and above 142). */
	float SnkTorsoLobeFemale(float At)
	{
		if (At >= 126.f && At <= 135.f) { return (At < 131.f) ? 2.6f : 2.2f; }
		if (At > 118.f && At < 126.f)   { return 0.6f; }
		if (At > 135.f && At < 142.f)   { return 0.9f; }
		return 0.f;
	}

	/** Multiplies every radius of a row table by Scale(At) (poles stay poles). The female arms, legs
	    and feet are the male tables slimmed this way, so their joint-relative layout is unchanged. */
	void SnkScaleRows(TArray<FSnkRow>& Rows, TFunctionRef<float(float At)> Scale)
	{
		for (FSnkRow& Row : Rows)
		{
			const float K = Scale(Row.At);
			Row.UPos *= K;
			Row.UNeg *= K;
			Row.VPos *= K;
			Row.VNeg *= K;
		}
	}

	/** Female arm radii against the male table, by body Z: deltoid and upper arm, forearm, hand. */
	float SnkArmScaleFemale(float At)
	{
		if (At >= 121.f) { return 0.86f; }
		if (At >= 100.f) { return 0.87f; }
		return 0.9f;
	}

	/** Female leg radii against the male table, by body Z: full at the hip and thigh root, tapering
	    to a slimmer knee, calf and ankle. */
	float SnkLegScaleFemale(float At)
	{
		if (At >= 80.f) { return 1.0f; }
		if (At >= 56.f) { return FMath::Lerp(0.93f, 1.0f, (At - 56.f) / 24.f); }
		if (At >= 44.f) { return 0.92f; }
		if (At >= 20.f) { return 0.9f; }
		return 0.88f;
	}

	// ---------------------------------------------------------------------------------------------
	// Arm, RIGHT side (mirrored for the left), Z descending from the top of the deltoid to the end of
	// the palm. U+ = outer side of the arm / back of the hand, U- = inner side / palm, V+ = front
	// (the thumb side, hand +X). The top is rigid to the shoulder: a rounded cap centred on the joint
	// that swings inside the torso. The palm rows are the hand-joint frame (joint at Z 91).
	// ---------------------------------------------------------------------------------------------
	const TArray<FSnkRow>& SnkArmRows()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			//  Z      outer  inner  front  back   cx     bone          blend tier
			{ 152.3f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f, B::ShoulderR, 1.00f, 2 },   // top of the deltoid
			{ 151.3f,  3.6f,  3.6f,  3.6f,  3.8f,  0.0f, B::ShoulderR, 1.00f, 1 },
			{ 149.6f,  5.6f,  5.4f,  5.8f,  6.0f,  0.0f, B::ShoulderR, 1.00f, 2 },
			{ 147.0f,  6.3f,  6.0f,  6.3f,  6.4f,  0.0f, B::ShoulderR, 1.00f, 1 },
			{ 142.0f,  6.0f,  5.4f,  5.8f,  5.8f,  0.0f, B::ShoulderR, 1.00f, 2 },
			{ 136.0f,  5.2f,  4.6f,  5.0f,  4.8f,  0.0f, B::ShoulderR, 1.00f, 1 },
			{ 129.0f,  4.6f,  4.3f,  5.0f,  4.5f,  0.2f, B::ShoulderR, 1.00f, 2 },   // biceps
			{ 123.0f,  4.3f,  4.1f,  4.4f,  4.3f,  0.2f, B::ShoulderR, 1.00f, 1 },
			{ 120.5f,  4.1f,  4.0f,  3.9f,  4.2f,  0.0f, B::ElbowR,    0.20f, 2 },
			{ 118.0f,  4.0f,  3.9f,  3.7f,  4.3f,  0.0f, B::ElbowR,    0.50f, 1 },   // elbow
			{ 115.5f,  4.2f,  4.0f,  4.0f,  4.0f,  0.0f, B::ElbowR,    0.80f, 2 },
			{ 112.0f,  4.4f,  4.2f,  4.4f,  4.0f,  0.2f, B::ElbowR,    1.00f, 1 },   // forearm
			{ 106.0f,  4.0f,  3.8f,  4.0f,  3.6f,  0.2f, B::ElbowR,    1.00f, 2 },
			{ 100.0f,  3.2f,  3.1f,  3.3f,  3.1f,  0.2f, B::HandR,     0.10f, 1 },
			{  97.0f,  2.9f,  2.8f,  3.15f, 2.95f, 0.25f, B::HandR,    0.35f, 2 },   // glove cuff edge
			{  95.5f,  2.4f,  2.4f,  3.0f,  2.8f,  0.3f, B::HandR,     0.55f, 1 },
			{  92.0f,  1.95f, 1.95f, 2.8f,  2.6f,  0.35f, B::HandR,    0.90f, 2 },   // wrist
			{  90.0f,  1.3f,  1.5f,  3.6f,  3.2f,  0.4f, B::HandR,     1.00f, 2 },   // heel of the hand
			{  87.5f,  1.35f, 1.8f,  4.3f,  3.9f,  0.4f, B::HandR,     1.00f, 1 },
			{  84.5f,  1.3f,  1.6f,  4.4f,  4.0f,  0.4f, B::HandR,     1.00f, 2 },
			{  82.0f,  1.2f,  1.3f,  4.3f,  4.0f,  0.4f, B::HandR,     1.00f, 2 },   // knuckles
		};
		return Rows;
	}

	/** End of the palm where separate fingers attach (tier 0 only). */
	const TArray<FSnkRow>& SnkPalmEndRows()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			{ 80.4f, 0.9f, 1.0f, 3.6f, 3.3f, 0.4f, B::HandR, 1.f, 0 },
			{ 79.6f, 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, B::HandR, 1.f, 0 },
		};
		return Rows;
	}

	/** Mitten end for tiers 1 and 2: the fingers become one rounded paddle. */
	const TArray<FSnkRow>& SnkMittenEndRows()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			{ 79.8f, 1.0f, 1.3f, 3.9f, 3.6f, 0.4f, B::HandR, 1.f, 2 },
			{ 77.6f, 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, B::HandR, 1.f, 2 },
		};
		return Rows;
	}

	// ---------------------------------------------------------------------------------------------
	// Leg, RIGHT side, Z descending from inside the pelvis to the heel. U+ = outer, U- = inner,
	// V+ = front, V- = back. The top rings blend from the pelvis into the hip so the thigh's root
	// stays buried in the seat when the leg kicks; knee and ankle bend as skin.
	// ---------------------------------------------------------------------------------------------
	const TArray<FSnkRow>& SnkLegRows()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			//  Z      outer  inner  front  back   cx     bone       blend tier
			{  99.5f,  0.0f,  0.0f,  0.0f,  0.0f, -0.5f, B::HipR,   0.00f, 2 },
			{  97.5f,  6.0f,  5.5f,  6.5f,  7.5f, -0.5f, B::HipR,   0.00f, 2 },
			{  93.0f,  8.2f,  7.4f,  8.0f,  9.2f, -0.5f, B::HipR,   0.25f, 1 },
			{  88.0f,  8.8f,  7.8f,  8.2f,  9.4f, -0.3f, B::HipR,   0.55f, 2 },
			{  82.0f,  8.6f,  7.6f,  8.0f,  8.6f, -0.2f, B::HipR,   0.85f, 1 },
			{  75.0f,  8.0f,  7.0f,  7.6f,  7.6f,  0.0f, B::HipR,   1.00f, 2 },
			{  67.0f,  7.2f,  6.2f,  7.0f,  6.8f,  0.0f, B::HipR,   1.00f, 1 },
			{  60.0f,  6.4f,  5.5f,  6.3f,  6.0f,  0.0f, B::HipR,   1.00f, 2 },   // jammer hem
			{  54.0f,  5.6f,  5.0f,  5.6f,  5.2f,  0.0f, B::HipR,   1.00f, 1 },
			{  51.0f,  5.2f,  4.9f,  5.3f,  4.9f,  0.0f, B::KneeR,  0.20f, 2 },
			{  48.0f,  5.1f,  4.9f,  5.4f,  4.8f,  0.2f, B::KneeR,  0.50f, 1 },   // knee
			{  45.0f,  5.0f,  4.8f,  5.0f,  5.0f,  0.0f, B::KneeR,  0.80f, 2 },
			{  41.0f,  5.0f,  4.9f,  4.6f,  5.6f, -0.2f, B::KneeR,  1.00f, 1 },
			{  35.0f,  5.2f,  5.2f,  4.4f,  6.4f, -0.3f, B::KneeR,  1.00f, 2 },   // calf
			{  28.0f,  4.6f,  4.6f,  4.0f,  5.4f, -0.3f, B::KneeR,  1.00f, 1 },
			{  20.0f,  3.7f,  3.7f,  3.4f,  3.9f,  0.0f, B::KneeR,  1.00f, 2 },
			{  13.0f,  3.0f,  3.1f,  3.0f,  3.1f,  0.0f, B::KneeR,  1.00f, 1 },
			{  10.0f,  3.0f,  3.1f,  3.1f,  3.3f, -0.2f, B::AnkleR, 0.30f, 2 },
			{   7.5f,  3.2f,  3.3f,  3.2f,  3.4f, -0.4f, B::AnkleR, 0.70f, 1 },   // ankle
			{   5.0f,  2.8f,  2.8f,  3.0f,  3.0f, -0.4f, B::AnkleR, 1.00f, 2 },
			{   2.5f,  0.0f,  0.0f,  0.0f,  0.0f, -0.5f, B::AnkleR, 1.00f, 2 },   // heel, inside the foot
		};
		return Rows;
	}

	// ---------------------------------------------------------------------------------------------
	// Foot, in the ankle joint's frame, lofted heel -> toes along +X. At = X, U+ = outer side, U- =
	// inner, V+ = up, V- = down, OffV = centre Z below the ankle. Sole at -6.5 (body Z 1.5), toes at
	// +20.8, all inside the fin pocket (radius 6.5 about Z -3, X -4..22).
	// ---------------------------------------------------------------------------------------------
	const TArray<FSnkRow>& SnkFootRows()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			//  X      outer  inner  up     down   centreZ bone      blend tier
			{ -3.8f,  0.0f,  0.0f,  0.0f,  0.0f,  -3.6f,  B::AnkleR, 1.f, 2 },
			{ -2.6f,  2.5f,  2.5f,  2.65f, 2.65f, -3.45f, B::AnkleR, 1.f, 2 },   // heel
			{  0.0f,  3.1f,  3.0f,  3.75f, 3.75f, -2.75f, B::AnkleR, 1.f, 1 },
			{  4.0f,  3.6f,  3.4f,  2.9f,  2.9f,  -3.7f,  B::AnkleR, 1.f, 2 },   // instep
			{  9.0f,  4.2f,  3.9f,  2.0f,  2.0f,  -4.6f,  B::AnkleR, 1.f, 1 },
			{ 13.5f,  4.9f,  4.4f,  1.4f,  1.4f,  -5.1f,  B::AnkleR, 1.f, 2 },   // ball of the foot
			{ 17.0f,  4.5f,  4.1f,  1.05f, 1.05f, -5.25f, B::AnkleR, 1.f, 1 },
			{ 19.5f,  3.5f,  3.4f,  0.8f,  0.8f,  -5.3f,  B::AnkleR, 1.f, 2 },   // toes
			{ 20.8f,  0.0f,  0.0f,  0.0f,  0.0f,  -5.3f,  B::AnkleR, 1.f, 2 },
		};
		return Rows;
	}

	void SnkBuildFoot(FSnkMeshWriter& Writer, int32 Tier, float Side, float RadiusScale)
	{
		const bool bLeft = Side < 0.f;
		const FVector3f Ankle = FSnorkelerBodyMeshBuilder::GetBindPosition(
			static_cast<int32>(bLeft ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR));
		const uint16 FootKey = Writer.Key(bLeft ? ESnkBodyBone::AnkleL : ESnkBodyBone::AnkleR, 1.f);
		TArray<FSnkRing> Out;
		for (const FSnkRow& Row : SnkFootRows())
		{
			if (Row.MaxTier < Tier) { continue; }
			FSnkRing Ring;
			Ring.Centre = Ankle + FVector3f(Row.At, 0.f, Row.OffV);
			Ring.AxisU = FVector3f(0.f, Side, 0.f);
			Ring.AxisV = FVector3f(0.f, 0.f, 1.f);
			Ring.UPos = Row.UPos * RadiusScale;
			Ring.UNeg = Row.UNeg * RadiusScale;
			Ring.VPos = Row.VPos * RadiusScale;
			Ring.VNeg = Row.VNeg * RadiusScale;
			Ring.Exponent = 2.3f;
			Ring.Key = FootKey;
			Ring.Section = SnkSkin;
			Out.Add(Ring);
		}
		const int32 Radial = (Tier == 0) ? 10 : (Tier == 1 ? 8 : 6);
		Writer.Loft(Out, Radial);
	}

	/** Arm + hand for one side. Fingers, thumb and padding follow BuildBody's old hand layout, in the
	    hand joint's frame: +X thumb side, -Z along the fingers, palm facing PalmSign along Y. */
	void SnkBuildArm(FSnkMeshWriter& Writer, const FSnkBodyBuildOptions& Options, float Side)
	{
		const bool bLeft = Side < 0.f;
		// The stick side is the right hand, or the left for a left-hander; everything about the hand
		// below keys on it rather than on the side, and the side itself only mirrors the geometry.
		const bool bStickSide = (bLeft == Options.bLeftHanded);
		const bool bGloved = bStickSide || Options.bReferee;
		const bool bPadded = bStickSide;
		// Stick hand: fist wrapped round the pusher handle; referee: open signalling hand; other: relaxed.
		const float Curl = !bStickSide ? 0.28f : (Options.bReferee ? 0.1f : 1.0f);
		const uint8 HandSection = bGloved ? SnkGlove : SnkSkin;
		const int32 Tier = Options.Tier;
		const int32 Radial = (Tier == 0) ? 12 : (Tier == 1 ? 8 : 6);
		// Female hands are ~10% narrower with ~7% shorter fingers. The palm keeps its length, so the
		// fingers still start where the fist closes round the handle (StickGripOffset).
		const float HandK = Options.bFemale ? 0.9f : 1.f;
		const float FingerK = Options.bFemale ? 0.93f : 1.f;

		TArray<FSnkRow> Rows = SnkArmRows();
		Rows.Append(Tier == 0 ? SnkPalmEndRows() : SnkMittenEndRows());
		if (Options.bFemale) { SnkScaleRows(Rows, [](float At) -> float { return SnkArmScaleFemale(At); }); }

		// The glove is a few millimetres of padding over the skin, and its cuff flares over the wrist.
		auto Inflate = [bGloved](float At) -> float
		{
			if (!bGloved || At > 96.9f) { return 0.f; }
			return (At > 91.f) ? 0.4f : 0.3f;
		};
		auto SectionOf = [HandSection](float BandFrom, float BandTo) -> uint8
		{
			return (FMath::Min(BandFrom, BandTo) < 96.9f) ? HandSection : SnkSkin;
		};
		auto NoLobe = [](float) -> float { return 0.f; };
		Writer.VerticalPart(Rows, Tier, Radial, Side, 19.f * Side, 2.1f, SectionOf, Inflate, NoLobe);

		const FVector3f HandJoint = FSnorkelerBodyMeshBuilder::GetBindPosition(
			static_cast<int32>(bLeft ? ESnkBodyBone::HandL : ESnkBodyBone::HandR));
		const uint16 HandKey = Writer.Key(bLeft ? ESnkBodyBone::HandL : ESnkBodyBone::HandR, 1.f);
		const float PalmSign = bLeft ? 1.f : -1.f;
		const float Pad = bGloved ? 0.25f : 0.f;
		const FVector3f AxisX(1.f, 0.f, 0.f);
		const FVector3f AxisY(0.f, 1.f, 0.f);
		const FVector3f AxisZ(0.f, 0.f, 1.f);

		// Thenar eminence: the ball of the thumb on the palm side.
		if (Tier <= 1)
		{
			Writer.Ellipsoid(HandJoint + FVector3f(3.0f * HandK, PalmSign * 0.8f, -3.6f), AxisX, AxisY, AxisZ,
				1.8f * HandK + Pad, 1.6f * HandK + Pad, 2.5f * HandK + Pad, Tier == 0 ? 4 : 3, Tier == 0 ? 8 : 6, HandKey, HandSection);
		}
		if (Tier == 0)
		{
			// Glove padding: a back-of-hand panel and a knuckle bar.
			if (bPadded)
			{
				Writer.Ellipsoid(HandJoint + FVector3f(0.4f, -PalmSign * 1.9f * HandK, -5.0f), AxisX, AxisY, AxisZ,
					3.9f * HandK, 0.75f, 3.8f * HandK, 3, 8, HandKey, SnkGlove);
				Writer.Ellipsoid(HandJoint + FVector3f(0.4f, -PalmSign * 1.5f * HandK, -9.7f), AxisX, AxisY, AxisZ,
					3.9f * HandK, 1.3f, 1.5f, 3, 8, HandKey, SnkGlove);
			}

			// Thumb: leans off the index side and folds toward the palm.
			{
				const float C0 = FMath::DegreesToRadians(FMath::Lerp(20.f, 64.f, Curl));
				const float C1 = FMath::DegreesToRadians(FMath::Lerp(40.f, 118.f, Curl));
				Writer.Digit(HandJoint + FVector3f(3.6f * HandK, PalmSign * 1.2f, -2.6f),
					FVector3f(0.45f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), 4.0f * FingerK,
					FVector3f(0.25f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), 3.2f * FingerK,
					2.0f * HandK + 2.f * Pad, 1.9f * HandK + 2.f * Pad, 6, HandKey, HandSection);
			}
			// Four fingers, index (+X) to little (-X), curling toward the palm about the hand's X axis.
			const float FingerX[4]    = {  2.7f,  0.9f, -0.9f, -2.7f };
			const float FingerLen0[4] = {  3.9f,  4.2f,  4.0f,  3.4f };
			const float FingerLen1[4] = {  3.1f,  3.4f,  3.2f,  2.7f };
			const float FingerW[4]    = {  1.7f,  1.7f,  1.6f,  1.4f };
			const float C0 = FMath::DegreesToRadians(FMath::Lerp(14.f, 58.f, Curl));
			const float C1 = FMath::DegreesToRadians(FMath::Lerp(30.f, 122.f, Curl));
			for (int32 Finger = 0; Finger < 4; ++Finger)
			{
				Writer.Digit(HandJoint + FVector3f(FingerX[Finger] * HandK, PalmSign * 0.2f, -10.f),
					FVector3f(0.f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), FingerLen0[Finger] * FingerK,
					FVector3f(0.f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), FingerLen1[Finger] * FingerK,
					FingerW[Finger] * HandK + 2.f * Pad, 1.6f * HandK + 2.f * Pad, 6, HandKey, HandSection);
			}
		}
	}

	void SnkBuildBodyMesh(const FSnkBodyBuildOptions& Options, FSnkBodyMesh& Out)
	{
		FSnkMeshWriter Writer(Out);
		const int32 Tier = FMath::Clamp(Options.Tier, 0, 2);

		const bool bFemale = Options.bFemale;

		// ---- torso + neck ----
		{
			// Male: jammers to the waistband, then a bare chest, a suit top (bSuitCoversTorso) or the
			// referee shirt up to the neckline. Female: a one-piece from the crotch to the shoulder line
			// (a high-necked racer back), or to the neckline under a referee shirt / with the full suit.
			const uint8 UpperTorso = Options.bReferee ? SnkTop : ((bFemale || Options.bSuitCoversTorso) ? SnkSuit : SnkSkin);
			const float UpperTop = (bFemale && !Options.bReferee && !Options.bSuitCoversTorso) ? 144.9f : 148.9f;
			auto SectionOf = [UpperTorso, UpperTop](float BandFrom, float BandTo) -> uint8
			{
				const float Bottom = FMath::Min(BandFrom, BandTo);
				if (Bottom < 103.9f) { return SnkSuit; }      // jammers / one-piece up to the waistband
				if (Bottom < UpperTop) { return UpperTorso; } // chest to the shoulder line or neckline
				return SnkSkin;
			};
			auto NoInflate = [](float) -> float { return 0.f; };
			auto TorsoLobe = [bFemale](float At) -> float { return bFemale ? SnkTorsoLobeFemale(At) : 0.f; };
			const int32 Radial = (Tier == 0) ? 18 : (Tier == 1 ? 12 : 8);
			Writer.VerticalPart(bFemale ? SnkTorsoRowsFemale() : SnkTorsoRows(), Tier, Radial, 1.f, 0.f, 2.4f,
				SectionOf, NoInflate, TorsoLobe);
		}

		// ---- limbs ----
		TArray<FSnkRow> LegRows = SnkLegRows();
		if (bFemale) { SnkScaleRows(LegRows, [](float At) -> float { return SnkLegScaleFemale(At); }); }
		// Jammer legs end at mid-thigh (Z 60). The female one-piece is cut high on the leg, just above
		// the crotch line, unless the full suit (bSuitCoversTorso) gives her the same mid-thigh legs.
		const float SuitLegBottom = (bFemale && !Options.bSuitCoversTorso) ? 81.9f : 59.9f;
		for (const float Side : { -1.f, 1.f })
		{
			SnkBuildArm(Writer, Options, Side);

			auto LegSection = [SuitLegBottom](float BandFrom, float BandTo) -> uint8
			{
				return (FMath::Min(BandFrom, BandTo) >= SuitLegBottom) ? SnkSuit : SnkSkin;
			};
			auto NoInflate = [](float) -> float { return 0.f; };
			auto NoLobe = [](float) -> float { return 0.f; };
			const int32 Radial = (Tier == 0) ? 12 : (Tier == 1 ? 8 : 6);
			Writer.VerticalPart(LegRows, Tier, Radial, Side, 9.5f * Side, 2.1f, LegSection, NoInflate, NoLobe);
			SnkBuildFoot(Writer, Tier, Side, bFemale ? 0.92f : 1.f);
		}
	}

	// ---------------------------------------------------------------------------------------------
	// Head, in HeadGear space (origin at the skull centre, +X face, +Y right, +Z up), lofted chin ->
	// crown. U = half-width, V+ = face, V- = back of the skull, OffV = centre X. Sized so the cap,
	// ear guards, mask and strap in BuildBody fit over it (breadth 16.4, length ~19.5, height 24.6):
	// the face comes out through the front of the cap's ellipsoid, the nose sits inside the mask,
	// the mouth under it at the snorkel's mouthpiece.
	// ---------------------------------------------------------------------------------------------
	struct FSnkHeadRow { float Z; float HalfW; float Front; float Back; float CentreX; float Exp; float Nose; int32 MaxTier; };

	/** The female head: ~6% narrower and ~4% shorter front to back, a narrower rounder jaw and chin, a
	    smaller nose and a softer brow, with the same ring count. The face still reaches X ~9 at the eyes
	    and the nose tip ~10, inside the mask frame (X 7..12), the cranium sits deeper inside the cap than
	    the male one does, and the head's sides still meet the ear guards' inner faces (Y 7.45). */
	const FSnkHeadRow SnkHeadRowsFemale[] =
	{
		//  z      half-W front back  cx    exp   nose  tier
		{ -11.0f, 0.0f,  0.0f, 0.0f,  2.6f, 2.0f,  0.0f, 2 },   // under the chin
		{ -10.1f, 3.2f,  4.1f, 2.8f,  3.0f, 2.0f,  0.0f, 2 },   // chin
		{  -8.2f, 5.0f,  5.0f, 6.0f,  2.4f, 2.0f,  0.0f, 1 },   // jaw
		{  -5.8f, 6.3f,  7.4f, 7.6f,  1.0f, 2.05f, 0.0f, 2 },   // mouth
		{  -3.4f, 6.9f,  8.0f, 8.5f,  0.6f, 2.1f,  1.4f, 1 },   // nose tip
		{  -0.9f, 7.25f, 8.4f, 9.2f,  0.3f, 2.15f, 1.2f, 2 },   // cheekbones
		{   2.0f, 7.55f, 8.95f, 9.6f, 0.0f, 2.15f, 0.5f, 1 },   // eyes, bridge of the nose
		{   5.0f, 7.7f,  9.05f, 9.75f, -0.1f, 2.1f, 0.0f, 2 },  // brow
		{   8.0f, 7.35f, 8.6f, 9.3f, -0.3f, 2.05f, 0.0f, 1 },   // forehead
		{  10.4f, 6.0f,  6.9f, 7.6f, -0.4f, 2.0f,  0.0f, 2 },
		{  11.8f, 3.8f,  4.2f, 4.6f, -0.4f, 2.0f,  0.0f, 1 },
		{  12.7f, 0.0f,  0.0f, 0.0f, -0.4f, 2.0f,  0.0f, 2 },   // crown
	};

	void SnkBuildHeadMesh(int32 Tier, bool bFemale, FSnkBodyMesh& Out)
	{
		static const FSnkHeadRow MaleRows[] =
		{
			//  z      half-W front back  cx    exp   nose  tier
			{ -11.6f, 0.0f, 0.0f, 0.0f,  2.5f, 2.0f, 0.0f, 2 },   // under the chin
			{ -10.6f, 3.8f, 4.5f, 3.0f,  3.0f, 2.0f, 0.0f, 2 },   // chin
			{  -8.5f, 5.8f, 5.2f, 6.5f,  2.5f, 2.2f, 0.0f, 1 },   // jaw
			{  -6.0f, 6.9f, 7.8f, 8.0f,  1.0f, 2.2f, 0.0f, 2 },   // mouth
			{  -3.5f, 7.4f, 8.4f, 8.9f,  0.6f, 2.3f, 1.9f, 1 },   // nose tip
			{  -1.0f, 7.7f, 8.8f, 9.6f,  0.3f, 2.3f, 1.6f, 2 },   // cheekbones
			{   2.0f, 8.0f, 9.3f, 10.0f, 0.0f, 2.3f, 0.7f, 1 },   // eyes, bridge of the nose
			{   5.0f, 8.2f, 9.5f, 10.1f, -0.1f, 2.2f, 0.0f, 2 },  // brow
			{   8.0f, 7.8f, 8.9f, 9.6f, -0.3f, 2.1f, 0.0f, 1 },   // forehead
			{  10.5f, 6.4f, 7.2f, 7.9f, -0.4f, 2.0f, 0.0f, 2 },
			{  12.0f, 4.0f, 4.4f, 4.8f, -0.4f, 2.0f, 0.0f, 1 },
			{  13.0f, 0.0f, 0.0f, 0.0f, -0.4f, 2.0f, 0.0f, 2 },   // crown
		};
		FSnkMeshWriter Writer(Out);
		const uint16 HeadKey = Writer.Key(ESnkBodyBone::Head, 1.f);
		TArray<FSnkRing> Rings;
		const TArrayView<const FSnkHeadRow> Rows = bFemale
			? TArrayView<const FSnkHeadRow>(SnkHeadRowsFemale, UE_ARRAY_COUNT(SnkHeadRowsFemale))
			: TArrayView<const FSnkHeadRow>(MaleRows, UE_ARRAY_COUNT(MaleRows));
		for (const FSnkHeadRow& Row : Rows)
		{
			if (Row.MaxTier < Tier) { continue; }
			FSnkRing Ring;
			Ring.Centre = FVector3f(Row.CentreX, 0.f, Row.Z);
			Ring.AxisU = FVector3f(0.f, 1.f, 0.f);
			Ring.AxisV = FVector3f(1.f, 0.f, 0.f);
			Ring.UPos = Ring.UNeg = Row.HalfW;
			Ring.VPos = Row.Front;
			Ring.VNeg = Row.Back;
			Ring.Exponent = Row.Exp;
			Ring.NoseAmp = Row.Nose;
			Ring.Key = HeadKey;
			Ring.Section = SnkSkin;
			Rings.Add(Ring);
		}
		Writer.Loft(Rings, (Tier == 0) ? 20 : (Tier == 1 ? 12 : 8));
	}
}

// -------------------------------------------------------------------------------------------------
// FSnkBodyMesh
// -------------------------------------------------------------------------------------------------
int32 FSnkBodyMesh::NumTriangles() const
{
	int32 Total = 0;
	for (const FSnkMeshSection& Section : Sections) { Total += Section.Indices.Num() / 3; }
	return Total;
}

int32 FSnkBodyMesh::NumVertices() const
{
	int32 Total = 0;
	for (const FSnkMeshSection& Section : Sections) { Total += Section.Positions.Num(); }
	return Total;
}

int32 FSnkBodyMesh::NumDrawnSections() const
{
	int32 Total = 0;
	for (const FSnkMeshSection& Section : Sections) { Total += (Section.Indices.Num() > 0) ? 1 : 0; }
	return Total;
}

// -------------------------------------------------------------------------------------------------
// FSnorkelerBodyMeshBuilder
// -------------------------------------------------------------------------------------------------
int32 FSnorkelerBodyMeshBuilder::GetParent(int32 Bone)
{
	return (Bone >= 0 && Bone < SnkBoneCount) ? SnkBoneParents[Bone] : INDEX_NONE;
}

FVector3f FSnorkelerBodyMeshBuilder::GetBindOffset(int32 Bone)
{
	return (Bone >= 0 && Bone < SnkBoneCount) ? SnkBoneOffset(Bone) : FVector3f::ZeroVector;
}

FVector3f FSnorkelerBodyMeshBuilder::GetBindPosition(int32 Bone)
{
	FVector3f Sum = FVector3f::ZeroVector;
	// Bind rotations are all identity, so a joint's body position is just the sum of the offsets.
	int32 Walk = Bone;
	int32 Guard = 0;
	while (Walk >= 0 && Walk < SnkBoneCount && Guard < SnkBoneCount)
	{
		Sum += SnkBoneOffset(Walk);
		Walk = SnkBoneParents[Walk];
		++Guard;
	}
	return Sum;
}

TSharedPtr<const FSnkBodyMesh> FSnorkelerBodyMeshBuilder::GetBody(const FSnkBodyBuildOptions& Options)
{
	// Game thread only (pawn BeginPlay / detail-tier changes). Every pawn with the same options shares
	// one bind-pose mesh; only the skinned output is per pawn.
	static TMap<uint32, TSharedPtr<const FSnkBodyMesh>> Cache;
	const int32 Tier = FMath::Clamp(Options.Tier, 0, 2);
	const uint32 CacheKey = static_cast<uint32>(Tier) | (Options.bReferee ? 0x10u : 0u) | (Options.bSuitCoversTorso ? 0x20u : 0u)
		| (Options.bFemale ? 0x40u : 0u) | (Options.bLeftHanded ? 0x80u : 0u);
	if (const TSharedPtr<const FSnkBodyMesh>* Found = Cache.Find(CacheKey)) { return *Found; }

	TSharedRef<FSnkBodyMesh> Mesh = MakeShared<FSnkBodyMesh>();
	FSnkBodyBuildOptions Clamped = Options;
	Clamped.Tier = Tier;
	SnkBuildBodyMesh(Clamped, Mesh.Get());
	TSharedPtr<const FSnkBodyMesh> Shared = Mesh;
	Cache.Add(CacheKey, Shared);
	return Shared;
}

TSharedPtr<const FSnkBodyMesh> FSnorkelerBodyMeshBuilder::GetHead(int32 Tier, bool bFemale)
{
	static TMap<int32, TSharedPtr<const FSnkBodyMesh>> Cache;
	const int32 Clamped = FMath::Clamp(Tier, 0, 2);
	const int32 CacheKey = Clamped | (bFemale ? 0x10 : 0);
	if (const TSharedPtr<const FSnkBodyMesh>* Found = Cache.Find(CacheKey)) { return *Found; }

	TSharedRef<FSnkBodyMesh> Mesh = MakeShared<FSnkBodyMesh>();
	SnkBuildHeadMesh(Clamped, bFemale, Mesh.Get());
	TSharedPtr<const FSnkBodyMesh> Shared = Mesh;
	Cache.Add(CacheKey, Shared);
	return Shared;
}
