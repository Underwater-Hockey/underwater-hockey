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
// Anatomy: the ring tables give each part its bulk; SCULPT BRUSHES (FSnkBrush) then push the lofted
// surface in or out along its normal for the muscles, tendons, bones and creases, and tint it where blood
// shows. The tables are resampled along smooth curves at tier 0, twice as densely again for the close-up
// mesh (bFine), so one description serves every level of detail.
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
		/** When set, the ring's vertices outright (one per side, before sculpting) instead of the
		    superellipse: a ring that runs along a curved hem rather than at one height. */
		TArray<FVector3f> Points;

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

	/** A capsule-shaped sculpting stroke from (AX, AY, AZ) to (BX, BY, BZ): the surface within Radius of it
	    moves Amp cm along its normal, and picks up Flush of blood colour, both fading smoothly to the edge.
	    Coordinates are the part's own: X forward, Z up, Y outward from the limb's axis (limbs) or from the
	    body's midline (torso and head, where every stroke applies to both sides). */
	struct FSnkBrush
	{
		float AX, AY, AZ;
		float BX, BY, BZ;
		float Radius;
		float Amp;
		float Flush;
	};

	/** How a loft's surface is finished. */
	struct FSnkSurface
	{
		const TArray<FSnkBrush>* Brushes = nullptr;
		/** Limbs: +1 right / -1 left, and the Y of the limb's axis. 0: symmetric about the midline. */
		float Side = 0.f;
		float CentreY = 0.f;
		/** Muscle definition: scales every brush. Cloth over the muscle hides some more of it. */
		float Amount = 1.f;
		float ClothAmount = 0.55f;
		/** Even flush over the whole part, 0..1. */
		float Flush = 0.f;
		bool bFace = false;
		/** Torso: skin near a shoulder joint follows part of the arm's swing. */
		bool bSoftShoulders = false;
		/** Packs vertices toward the front of the loft (the face), 0 = even. */
		float FrontBias = 0.f;
	};

	/** 0 outside [0, 1], smooth, 1 at 0. */
	float SnkFalloff(float T)
	{
		const float K = 1.f - T * T;
		return (T < 1.f) ? K * K : 0.f;
	}

	float SnkSmooth(float From, float To, float Value)
	{
		const float T = FMath::Clamp((Value - From) / (To - From), 0.f, 1.f);
		return T * T * (3.f - 2.f * T);
	}

	/** Blotchiness of real skin: three slow sine products, -1..1, a few centimetres across. */
	float SnkMottle(const FVector3f& P)
	{
		return (FMath::Sin(P.X * 0.83f + P.Z * 0.31f) * FMath::Sin(P.Y * 0.71f - P.Z * 0.47f + 1.3f)
			+ FMath::Sin(P.X * 1.57f - P.Y * 1.13f + 0.7f) * FMath::Sin(P.Z * 1.21f + P.Y * 0.53f)) * 0.5f;
	}

	uint8 SnkByte(float Value)
	{
		return static_cast<uint8>(FMath::RoundToInt32(FMath::Clamp(Value, 0.f, 1.f) * 255.f));
	}

	struct FSnkTri
	{
		int32 A;
		int32 B;
		int32 C;
		uint8 Section;
	};

	/** Angle of a ring's vertex: 0 is +AxisV (the front of a vertical part), 90 degrees is +AxisU. */
	float SnkSideAngle(int32 Side, int32 NumSides, float FrontBias)
	{
		const float Even = 2.f * UE_PI * static_cast<float>(Side) / static_cast<float>(NumSides);
		return Even - FrontBias * FMath::Sin(Even);
	}

	FVector3f SnkRingPoint(const FSnkRing& Ring, float Theta)
	{
		const float Shape = 2.f / FMath::Max(Ring.Exponent, 0.5f);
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
		return Ring.Centre + Ring.AxisU * AlongU + Ring.AxisV * AlongV;
	}

	bool SnkIsPole(const FSnkRow& Row)
	{
		return Row.UPos <= 0.f && Row.UNeg <= 0.f && Row.VPos <= 0.f && Row.VNeg <= 0.f;
	}

	/** Smooth interpolation through P1 (T 0) and P2 (T 1) at positions X0..X3, without overshooting: the
	    slope is flat at a local extreme (a monotone cubic), so a resampled table never bulges past its rows. */
	float SnkCurve(float X0, float X1, float X2, float X3, float P0, float P1, float P2, float P3, float T)
	{
		const float Span = X2 - X1;
		const float D0 = (P1 - P0) / (X1 - X0);
		const float D1 = (P2 - P1) / Span;
		const float D2 = (P3 - P2) / (X3 - X2);
		const float M1 = (D0 * D1 > 0.f) ? 2.f * D0 * D1 / (D0 + D1) : 0.f;
		const float M2 = (D1 * D2 > 0.f) ? 2.f * D1 * D2 / (D1 + D2) : 0.f;
		const float T2 = T * T;
		const float T3 = T2 * T;
		return (2.f * T3 - 3.f * T2 + 1.f) * P1 + (T3 - 2.f * T2 + T) * Span * M1
			+ (3.f * T2 - 2.f * T3) * P2 + (T3 - T2) * Span * M2;
	}

	/** The table's cross-section at any position along it. */
	FSnkRow SnkSampleRow(const TArray<FSnkRow>& Rows, float At)
	{
		const bool bDescending = Rows[0].At > Rows.Last().At;
		int32 Index = 0;
		while (Index + 2 < Rows.Num() && (bDescending ? At <= Rows[Index + 1].At : At >= Rows[Index + 1].At)) { ++Index; }
		const FSnkRow& A = Rows[Index];
		const FSnkRow& B = Rows[Index + 1];
		const float T = FMath::Clamp((At - A.At) / (B.At - A.At), 0.f, 1.f);
		FSnkRow Out = A;
		Out.At = At;
		// Skinning: the next joint down the chain takes over from zero, wherever the bone changes.
		if (A.Bone == B.Bone) { Out.Blend = FMath::Lerp(A.Blend, B.Blend, T); }
		else { Out.Bone = B.Bone; Out.Blend = B.Blend * T; }

		const bool bPoleA = SnkIsPole(A);
		const bool bPoleB = SnkIsPole(B);
		if (bPoleA || bPoleB)
		{
			const FSnkRow& Open = bPoleA ? B : A;
			const float In = bPoleA ? 1.f - T : T;
			const float Scale = (In > 0.9999f) ? 0.f : FMath::Sqrt(1.f - In * In);
			Out.UPos = Open.UPos * Scale;
			Out.UNeg = Open.UNeg * Scale;
			Out.VPos = Open.VPos * Scale;
			Out.VNeg = Open.VNeg * Scale;
			Out.OffV = FMath::Lerp(A.OffV, B.OffV, T);
			return Out;
		}
		// Neighbours for the slopes; a pole is no guide to the curve beside it.
		const FSnkRow& Prev = (Index > 0 && !SnkIsPole(Rows[Index - 1])) ? Rows[Index - 1] : A;
		const FSnkRow& Next = (Index + 2 < Rows.Num() && !SnkIsPole(Rows[Index + 2])) ? Rows[Index + 2] : B;
		const float X0 = (&Prev == &A) ? A.At - (B.At - A.At) : Prev.At;
		const float X3 = (&Next == &B) ? B.At + (B.At - A.At) : Next.At;
		auto Field = [&](float FSnkRow::* Member) -> float
		{
			return SnkCurve(X0, A.At, B.At, X3, Prev.*Member, A.*Member, B.*Member, Next.*Member, T);
		};
		Out.UPos = Field(&FSnkRow::UPos);
		Out.UNeg = Field(&FSnkRow::UNeg);
		Out.VPos = Field(&FSnkRow::VPos);
		Out.VNeg = Field(&FSnkRow::VNeg);
		Out.OffV = Field(&FSnkRow::OffV);
		return Out;
	}

	/** Bends the rings near a hem so the cloth's edge is a curve: a scooped neckline, a high-cut leg. Shift
	    gives cm up or down at an angle round the part (SnkSideAngle), full at At and fading to nothing Above
	    and Below it. Keep each reach over ~1.6x the largest shift toward it, or rings would cross. */
	struct FSnkHemCurve
	{
		float At = 0.f;
		float Above = 1.f;
		float Below = 1.f;
		float (*Shift)(float Theta) = nullptr;
	};

	/** Swimsuit top: scooped in front, cut lower between the shoulder blades, up over the shoulders. */
	float SnkSuitNeckline(float Theta)
	{
		const float Front = FMath::Max(FMath::Cos(Theta), 0.f);
		const float Back = FMath::Max(-FMath::Cos(Theta), 0.f);
		return -10.f * Front * Front * Front - 12.5f * Back * Back * Back;
	}

	/** Referee shirt: a shallow crew neck. */
	float SnkShirtNeckline(float Theta)
	{
		const float Front = FMath::Max(FMath::Cos(Theta), 0.f);
		return -2.5f * Front * Front;
	}

	/** One-piece leg opening: high over the outside of the hip, level at the seat and the inner thigh. */
	float SnkSuitLegLine(float Theta)
	{
		return 7.f * FMath::Square(FMath::Max(FMath::Cos(Theta - 1.05f), 0.f));
	}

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
			W = FMath::RoundToFloat(W * 128.f) / 128.f;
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

		/** Vertices emitted from here on belong to this part (for WeldNormals). */
		void BeginPart(int32 InPart) { Part = InPart; }
		int32 GetPart() const { return Part; }

		/** Two lofts that pass through each other (a thigh leaving the pelvis, an arm leaving the chest) meet
		    in a hard line, because each is shaded as if the other were not there. Turning the normals of
		    both toward each other near the join shades them as one skin. Bind pose only: the skin either
		    side of a hip or shoulder moves together closely enough for it to hold when the limb swings. */
		void WeldNormals(int32 PartA, int32 PartB, float Radius)
		{
			struct FRef { int32 Section; int32 Vert; FVector3f Pos; FVector3f Nrm; };
			TArray<FRef> Refs[2];
			for (int32 SectionIndex = 0; SectionIndex < Target.Sections.Num(); ++SectionIndex)
			{
				const FSnkMeshSection& Section = Target.Sections[SectionIndex];
				for (int32 Vert = 0; Vert < Section.Positions.Num(); ++Vert)
				{
					const int32 Owner = PartOf[SectionIndex][Vert];
					if (Owner != PartA && Owner != PartB) { continue; }
					Refs[Owner == PartA ? 0 : 1].Add({ SectionIndex, Vert, Section.Positions[Vert], Section.Normals[Vert] });
				}
			}
			// Only what lies inside the other part's box can be near it: a few hundred vertices a side.
			for (int32 Which = 0; Which < 2; ++Which)
			{
				if (Refs[1 - Which].Num() == 0) { return; }
				FVector3f Lo = Refs[1 - Which][0].Pos;
				FVector3f Hi = Lo;
				for (const FRef& Ref : Refs[1 - Which])
				{
					Lo = FVector3f(FMath::Min(Lo.X, Ref.Pos.X), FMath::Min(Lo.Y, Ref.Pos.Y), FMath::Min(Lo.Z, Ref.Pos.Z));
					Hi = FVector3f(FMath::Max(Hi.X, Ref.Pos.X), FMath::Max(Hi.Y, Ref.Pos.Y), FMath::Max(Hi.Z, Ref.Pos.Z));
				}
				TArray<FRef> Near;
				for (const FRef& Ref : Refs[Which])
				{
					if (Ref.Pos.X > Lo.X - Radius && Ref.Pos.Y > Lo.Y - Radius && Ref.Pos.Z > Lo.Z - Radius
						&& Ref.Pos.X < Hi.X + Radius && Ref.Pos.Y < Hi.Y + Radius && Ref.Pos.Z < Hi.Z + Radius) { Near.Add(Ref); }
				}
				Refs[Which] = MoveTemp(Near);
			}
			for (int32 Which = 0; Which < 2; ++Which)
			{
				for (const FRef& Mine : Refs[Which])
				{
					FVector3f Sum = FVector3f::ZeroVector;
					float Nearest = Radius;
					for (const FRef& Theirs : Refs[1 - Which])
					{
						const float DistanceSq = (Theirs.Pos - Mine.Pos).SizeSquared();
						if (DistanceSq >= Radius * Radius) { continue; }
						const float Distance = FMath::Sqrt(DistanceSq);
						Nearest = FMath::Min(Nearest, Distance);
						Sum += Theirs.Nrm * SnkFalloff(Distance / Radius);
					}
					const FVector3f Other = Sum.GetSafeNormal(1.e-8f, FVector3f::ZeroVector);
					FVector3f& Normal = Target.Sections[Mine.Section].Normals[Mine.Vert];
					Normal = (Mine.Nrm + Other * SnkFalloff(0.6f * Nearest / Radius)).GetSafeNormal(1.e-6f, Mine.Nrm);
				}
			}
		}

		/** Joins Rings into one closed surface with Radial vertices per ring. */
		void Loft(const TArray<FSnkRing>& Rings, int32 Radial, const FSnkSurface& Surface = FSnkSurface())
		{
			const int32 NumSides = FMath::Max(Radial, 3);
			TArray<FVector3f> Pos;
			TArray<uint16> VertKey;
			TArray<uint8> VertSection;
			TArray<int32> RingStart;
			RingStart.Reserve(Rings.Num());

			for (const FSnkRing& Ring : Rings)
			{
				RingStart.Add(Pos.Num());
				if (Ring.IsPole())
				{
					Pos.Add(Ring.Centre);
					VertKey.Add(Ring.Key);
					VertSection.Add(Ring.Section);
					continue;
				}
				for (int32 Side = 0; Side < NumSides; ++Side)
				{
					Pos.Add(Ring.Points.Num() == NumSides ? Ring.Points[Side] : SnkRingPoint(Ring, SnkSideAngle(Side, NumSides, Surface.FrontBias)));
					VertKey.Add(Ring.Key);
					VertSection.Add(Ring.Section);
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
					FVector3f Inside = (Lower.Centre + Upper.Centre) * 0.5f;
					const bool bFreeRing = (Lower.Points.Num() > 0 || Upper.Points.Num() > 0);
					for (int32 Side = 0; Side < NumSides; ++Side)
					{
						const int32 Next = (Side + 1) % NumSides;
						// A ring along a curved hem is not level: judge each quad from its own height.
						if (bFreeRing) { Inside.Z = (Pos[S0 + Side].Z + Pos[S0 + Next].Z + Pos[S1 + Side].Z + Pos[S1 + Next].Z) * 0.25f; }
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
			// points out of the surface). Taken once to sculpt along, then again for shading.
			TArray<FVector3f> Nrm;
			auto SmoothNormals = [&Nrm, &Pos, &Tris]()
			{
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
			};
			SmoothNormals();

			TArray<float> Flush;
			Flush.Init(Surface.Flush, Pos.Num());
			if (Surface.Brushes)
			{
				for (int32 Vert = 0; Vert < Pos.Num(); ++Vert)
				{
					const FVector3f At = ToPart(Pos[Vert], Surface);
					float Push = 0.f;
					for (const FSnkBrush& Brush : *Surface.Brushes)
					{
						const FVector3f From(Brush.AX, Brush.AY, Brush.AZ);
						const FVector3f Along = FVector3f(Brush.BX, Brush.BY, Brush.BZ) - From;
						const float LengthSq = Along.SizeSquared();
						const float T = (LengthSq > 1.e-6f) ? FMath::Clamp(FVector3f::DotProduct(At - From, Along) / LengthSq, 0.f, 1.f) : 0.f;
						const float DistanceSq = (At - From - Along * T).SizeSquared();
						if (DistanceSq >= Brush.Radius * Brush.Radius) { continue; }
						const float Weight = SnkFalloff(FMath::Sqrt(DistanceSq) / Brush.Radius);
						Push += Brush.Amp * Weight;
						Flush[Vert] += Brush.Flush * Weight;
					}
					Pos[Vert] += Nrm[Vert] * (Push * Surface.Amount * (VertSection[Vert] == SnkSkin ? 1.f : Surface.ClothAmount));
				}
				SmoothNormals();
			}

			// Openness: how far a vertex sits below the average of its neighbours, i.e. how deep in a crease.
			TArray<FVector3f> Around;
			TArray<float> Count;
			Around.Init(FVector3f::ZeroVector, Pos.Num());
			Count.Init(0.f, Pos.Num());
			for (const FSnkTri& Tri : Tris)
			{
				const int32 Corners[3] = { Tri.A, Tri.B, Tri.C };
				for (int32 Corner = 0; Corner < 3; ++Corner)
				{
					Around[Corners[Corner]] += Pos[Corners[(Corner + 1) % 3]] + Pos[Corners[(Corner + 2) % 3]];
					Count[Corners[Corner]] += 2.f;
				}
			}
			TArray<FColor> VertColor;
			VertColor.Reserve(Pos.Num());
			for (int32 Vert = 0; Vert < Pos.Num(); ++Vert)
			{
				const FVector3f At = ToPart(Pos[Vert], Surface);
				const FVector3f Offset = Around[Vert] / FMath::Max(Count[Vert], 1.f) - Pos[Vert];
				const float Depth = FVector3f::DotProduct(Offset, Nrm[Vert]) / FMath::Max(Offset.Size() + 0.25f, 0.01f);
				const float Mottle = SnkMottle(Pos[Vert]);
				float Stubble = 0.f;
				float Shine = 0.5f + 0.10f * Mottle;
				if (Surface.bFace)
				{
					// Beard line: jaw, chin, upper lip and the top of the throat, clear of the lips.
					Stubble = SnkSmooth(-2.6f, -5.0f, At.Z) * SnkSmooth(-2.0f, 2.0f, At.X);
					Stubble *= 1.f - FMath::Clamp(Flush[Vert] * 1.6f, 0.f, 1.f);
					Shine += 0.12f * SnkSmooth(6.f, 9.f, At.X);
				}
				VertColor.Add(FColor(SnkByte(Flush[Vert] + 0.05f + 0.07f * Mottle),
					SnkByte(1.f - 0.75f * FMath::Clamp(Depth, 0.f, 1.f)), SnkByte(Stubble), SnkByte(Shine)));
			}

			// Skin round the shoulder joints follows part of the arm: the deltoid, pectoral and shoulder blade
			// ride up with a reaching arm instead of the arm pivoting in a rigid chest.
			if (Surface.bSoftShoulders)
			{
				for (int32 Vert = 0; Vert < Pos.Num(); ++Vert)
				{
					const bool bLeft = Pos[Vert].Y < 0.f;
					const ESnkBodyBone Shoulder = bLeft ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR;
					const FVector3f Joint = FSnorkelerBodyMeshBuilder::GetBindPosition(static_cast<int32>(Shoulder));
					const float Weight = 0.30f * SnkFalloff((Pos[Vert] - Joint).Size() / 15.f) * SnkSmooth(152.f, 148.5f, Pos[Vert].Z);
					if (Weight > 0.004f) { VertKey[Vert] = Key(Shoulder, Weight); }
				}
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
							Dst.Colors.Add(VertColor[Corner]);
							PartOf[SectionIndex].Add(Part);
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
			auto AddRing = [&Out, SkinKey, Section, Width, Thick](const FVector3f& At, const FVector3f& Along, float Scale, float Flat = 1.f)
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
				Ring.VPos = Ring.VNeg = Thick * 0.5f * Scale * Flat;
				Ring.Exponent = 2.2f;
				Ring.Key = SkinKey;
				Ring.Section = Section;
				Out.Add(Ring);
			};
			if (Radial < 8)
			{
				AddRing(Base - DA * (Thick * 0.55f), DA, 0.f);        // pole, buried in the palm
				AddRing(Base - DA * 0.2f, DA, 1.f);
				AddRing(Base + DA * (LenA * 0.5f), DA, 0.97f);
				AddRing(Knuckle, DMid, 0.93f);
				AddRing(Knuckle + DB * (LenB * 0.5f), DB, 0.88f);
				AddRing(Tip - DB * (Thick * 0.3f), DB, 0.78f);
				AddRing(Tip + DB * (Thick * 0.2f), DB, 0.f);          // pole: the fingertip
				Loft(Out, Radial);
				return;
			}
			// Close up a finger is three bones: it narrows between the joints, swells at them, and ends in a
			// flattened pad. The last joint sits a little off the straight line to the tip, so it curls.
			const FVector3f Outward = (DA * FVector3f::DotProduct(DA, DB) - DB).GetSafeNormal(1.e-6f, FVector3f::ZeroVector) * -1.f;
			const FVector3f Last = Knuckle + DB * (LenB * 0.52f) - Outward * (LenB * 0.07f);
			const FVector3f DC = (Last - Knuckle).GetSafeNormal(1.e-6f, DB);
			const FVector3f DD = (Tip - Last).GetSafeNormal(1.e-6f, DB);
			const FVector3f DLast = (DC + DD).GetSafeNormal(1.e-6f, DB);
			AddRing(Base - DA * (Thick * 0.55f), DA, 0.f);
			AddRing(Base - DA * 0.2f, DA, 1.06f);
			AddRing(Base + DA * (LenA * 0.30f), DA, 0.98f);
			AddRing(Base + DA * (LenA * 0.62f), DA, 0.92f);
			AddRing(Knuckle - DA * (LenA * 0.13f), DA, 0.98f);
			AddRing(Knuckle, DMid, 1.02f);
			AddRing(Knuckle + DC * (LenB * 0.12f), DC, 0.95f);
			AddRing(Knuckle + DC * (LenB * 0.32f), DC, 0.86f);
			AddRing(Last, DLast, 0.90f);
			AddRing(Last + DD * (LenB * 0.16f), DD, 0.86f, 0.96f);
			AddRing(Last + DD * (LenB * 0.34f), DD, 0.80f, 0.88f);
			AddRing(Tip - DD * (Thick * 0.02f), DD, 0.58f, 0.80f);
			AddRing(Tip + DD * (Thick * 0.18f), DD, 0.f);
			TArray<FSnkBrush> Joints;
			Joints.Add({ Knuckle.X, Knuckle.Y, Knuckle.Z, Knuckle.X, Knuckle.Y, Knuckle.Z, Thick * 0.9f, 0.f, 0.35f });
			Joints.Add({ Tip.X, Tip.Y, Tip.Z, Tip.X, Tip.Y, Tip.Z, Thick * 1.1f, 0.f, 0.40f });
			FSnkSurface Surface;
			Surface.Brushes = &Joints;
			Surface.Side = 1.f;
			Surface.Flush = 0.12f;
			Loft(Out, Radial, Surface);
		}

		/** A vertical part (torso, arm, leg) from a table. Side is +1 right / -1 left: it mirrors the
		    table's +U (the outer side) and swaps right-side bones for their left twins. Step > 0 resamples
		    the table along smooth curves with a ring about every Step(At) cm; 0 uses its rows as they are.
		    Hems are the heights where cloth starts or ends: a ring lands exactly on each, and a resampled
		    part gets a second one a millimetre over, down on the skin, so the edge of the cloth is a real
		    step that catches the light. */
		void VerticalPart(const TArray<FSnkRow>& Rows, int32 Tier, int32 Radial, float Side, float CentreY,
			float Exponent, TFunctionRef<float(float At)> Step, const TArray<float>& Hems,
			TFunctionRef<uint8(float At)> SectionAt, TFunctionRef<float(float At)> InflateAt,
			TFunctionRef<float(float At)> LobeAt, const FSnkSurface& Surface, const FSnkHemCurve& HemCurve = FSnkHemCurve())
		{
			const bool bLeft = Side < 0.f;
			const bool bDescending = Rows[0].At > Rows.Last().At;
			const bool bResample = Step(Rows[0].At) > 0.f;
			constexpr float HemGap = 0.12f;
			TArray<FSnkRow> Kept;
			if (!bResample)
			{
				for (const FSnkRow& Row : Rows)
				{
					if (Row.MaxTier >= Tier) { Kept.Add(Row); }
				}
			}
			else
			{
				TArray<float> Stops;
				for (int32 Index = 0; Index + 1 < Rows.Num(); ++Index)
				{
					const float From = Rows[Index].At;
					const float To = Rows[Index + 1].At;
					const bool bCap = SnkIsPole(Rows[Index]) || SnkIsPole(Rows[Index + 1]);
					// A cap closes along a quarter ellipse, so it needs rings bunched toward its pole.
					const int32 Count = bCap ? 4 : FMath::Max(1, FMath::RoundToInt32(FMath::Abs(To - From) / Step((From + To) * 0.5f)));
					for (int32 Sub = 0; Sub < Count; ++Sub)
					{
						float T = static_cast<float>(Sub) / static_cast<float>(Count);
						if (bCap) { T = SnkIsPole(Rows[Index]) ? T * T : 1.f - (1.f - T) * (1.f - T); }
						Stops.Add(FMath::Lerp(From, To, T));
					}
				}
				Stops.Add(Rows.Last().At);
				for (int32 Index = 0; Index < Stops.Num(); ++Index)
				{
					// Rings nearly on a hem give way to the hem's own pair.
					bool bNearHem = false;
					for (const float Hem : Hems) { bNearHem |= FMath::Abs(Stops[Index] - Hem) < 0.35f; }
					if (!bNearHem) { Kept.Add(SnkSampleRow(Rows, Stops[Index])); }
					if (Index + 1 == Stops.Num()) { break; }
					const float Lo = FMath::Min(Stops[Index], Stops[Index + 1]);
					const float Hi = FMath::Max(Stops[Index], Stops[Index + 1]);
					for (const float Hem : Hems)
					{
						if (Hem < Lo || Hem >= Hi) { continue; }
						const float First = bDescending ? Hem + HemGap * 0.5f : Hem - HemGap * 0.5f;
						Kept.Add(SnkSampleRow(Rows, First));
						Kept.Add(SnkSampleRow(Rows, 2.f * Hem - First));
					}
				}
			}
			auto MakeRing = [&](const FSnkRow& Row, float Extra) -> FSnkRing
			{
				FSnkRing Ring;
				Ring.Centre = FVector3f(Row.OffV, CentreY, Row.At);
				Ring.AxisU = FVector3f(0.f, Side, 0.f);
				Ring.AxisV = FVector3f(1.f, 0.f, 0.f);
				const bool bPole = SnkIsPole(Row);
				Ring.UPos = bPole ? 0.f : Row.UPos + Extra;
				Ring.UNeg = bPole ? 0.f : Row.UNeg + Extra;
				Ring.VPos = bPole ? 0.f : Row.VPos + Extra;
				Ring.VNeg = bPole ? 0.f : Row.VNeg + Extra;
				Ring.LobeAmp = bPole ? 0.f : LobeAt(Row.At);
				Ring.Exponent = Exponent;
				return Ring;
			};
			TArray<FSnkRing> Out;
			for (int32 Index = 0; Index < Kept.Num(); ++Index)
			{
				const FSnkRow& Row = Kept[Index];
				const float Extra = InflateAt(Row.At);
				FSnkRing Ring = MakeRing(Row, Extra);
				const float Reach = (Row.At > HemCurve.At) ? HemCurve.Above : HemCurve.Below;
				const float Follow = (bResample && HemCurve.Shift && !SnkIsPole(Row)) ? SnkFalloff(FMath::Abs(Row.At - HemCurve.At) / Reach) : 0.f;
				if (Follow > 0.f)
				{
					// Slide each vertex along the part's own surface, so the ring bends with the hem and the
					// shape underneath stays exactly as the table has it.
					const int32 NumSides = FMath::Max(Radial, 3);
					for (int32 Vert = 0; Vert < NumSides; ++Vert)
					{
						const float Theta = SnkSideAngle(Vert, NumSides, Surface.FrontBias);
						Ring.Points.Add(SnkRingPoint(MakeRing(SnkSampleRow(Rows, Row.At + Follow * HemCurve.Shift(Theta)), Extra), Theta));
					}
				}
				Ring.Key = Key(SnkMirrorBone(Row.Bone, bLeft), Row.Blend);
				Ring.Section = (Index + 1 < Kept.Num()) ? SectionAt((Row.At + Kept[Index + 1].At) * 0.5f) : SectionAt(Row.At);
				Out.Add(Ring);
			}
			Loft(Out, Radial, Surface);
		}

	private:
		/** Body space to the coordinates the brushes are written in. */
		static FVector3f ToPart(const FVector3f& P, const FSnkSurface& Surface)
		{
			return FVector3f(P.X, Surface.Side == 0.f ? FMath::Abs(P.Y) : (P.Y - Surface.CentreY) * Surface.Side, P.Z);
		}

		FSnkBodyMesh& Target;
		int32 Part = 0;
		/** Part of every emitted vertex, per section. */
		TArray<int32> PartOf[static_cast<int32>(ESnkBodySection::Count)];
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
			{  79.0f,  0.0f,  0.0f,  0.0f,  0.0f, -1.0f, B::Pelvis, 1.00f, 2 },   // crotch
			{  81.0f,  5.5f,  5.5f,  5.4f,  5.4f, -1.0f, B::Pelvis, 1.00f, 2 },
			{  85.0f, 12.5f, 12.5f,  8.0f,  8.8f, -0.8f, B::Pelvis, 1.00f, 1 },
			{  90.0f, 16.6f, 16.6f,  9.3f, 11.0f, -0.5f, B::Pelvis, 1.00f, 2 },   // hips, seat
			{  96.0f, 16.6f, 16.6f, 10.0f, 11.4f,  0.0f, B::Pelvis, 1.00f, 1 },
			{ 102.0f, 15.0f, 15.0f,  9.8f, 10.0f,  0.0f, B::Spine,  0.50f, 1 },
			{ 104.0f, 14.6f, 14.6f,  9.7f,  9.7f,  0.0f, B::Spine,  0.80f, 2 },   // waistband
			{ 109.0f, 14.0f, 14.0f,  9.6f,  9.3f,  0.0f, B::Spine,  1.00f, 1 },   // waist
			{ 116.0f, 14.3f, 14.3f, 10.2f,  9.6f,  0.0f, B::Spine,  1.00f, 2 },
			{ 124.0f, 15.6f, 15.6f, 11.2f, 10.4f,  0.0f, B::Spine,  1.00f, 1 },   // lower ribs
			{ 132.0f, 17.0f, 17.0f, 11.5f, 11.0f,  0.0f, B::Spine,  1.00f, 2 },   // chest
			{ 139.0f, 18.3f, 18.3f, 10.8f, 11.0f,  0.0f, B::Chest,  0.50f, 1 },
			{ 145.0f, 19.2f, 19.2f,  8.9f, 10.0f, -0.4f, B::Chest,  1.00f, 2 },   // shoulder line
			{ 148.0f, 17.8f, 17.8f,  7.9f,  9.0f, -0.6f, B::Chest,  1.00f, 1 },
			{ 150.5f, 15.0f, 15.0f,  7.0f,  8.1f, -0.8f, B::Chest,  1.00f, 2 },   // neckline
			{ 152.5f, 11.8f, 11.8f,  6.4f,  7.4f, -1.0f, B::Neck,   0.35f, 1 },   // trapezius
			{ 155.0f,  8.4f,  8.4f,  6.0f,  6.8f, -1.1f, B::Neck,   0.70f, 2 },
			{ 158.0f,  6.6f,  6.6f,  5.8f,  6.1f, -1.2f, B::Neck,   1.00f, 1 },   // neck
			{ 161.0f,  6.0f,  6.0f,  5.6f,  5.8f, -1.4f, B::Head,   0.35f, 2 },
			{ 165.0f,  5.8f,  5.8f,  5.3f,  5.6f, -1.5f, B::Head,   0.75f, 1 },
			{ 170.5f,  0.0f,  0.0f,  0.0f,  0.0f, -1.5f, B::Head,   1.00f, 2 },   // inside the skull
		};
		return Rows;
	}

	// ---------------------------------------------------------------------------------------------
	// Female torso + neck: the same loft on the same joints, reshaped. Against the male table the
	// seat and hips are ~0.8 cm wider and fuller behind, the waist ~1.4 cm narrower and flatter, the
	// shoulder line ~1.6 cm narrower with a slimmer neck and trapezius, and the chest has one extra
	// ring (122 / 128 / 133 replace 124 / 132) so the bust (LobeAt, see SnkTorsoLobeFemale) has an
	// under-bust line. Every ring whose Z the section rules key on (104, 145, 149) is kept.
	// ---------------------------------------------------------------------------------------------
	const TArray<FSnkRow>& SnkTorsoRowsFemale()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			//  Z      half-W half-W front  back   cx     bone      blend tier
			{  79.0f,  0.0f,  0.0f,  0.0f,  0.0f, -1.2f, B::Pelvis, 1.00f, 2 },   // crotch
			{  81.0f,  5.8f,  5.8f,  5.2f,  5.8f, -1.2f, B::Pelvis, 1.00f, 2 },
			{  85.0f, 13.2f, 13.2f,  7.8f,  9.4f, -1.0f, B::Pelvis, 1.00f, 1 },
			{  90.0f, 17.4f, 17.4f,  9.1f, 11.8f, -0.8f, B::Pelvis, 1.00f, 2 },   // hips, seat
			{  96.0f, 17.2f, 17.2f,  9.5f, 12.0f, -0.3f, B::Pelvis, 1.00f, 1 },
			{ 102.0f, 15.0f, 15.0f,  9.0f, 10.2f,  0.0f, B::Spine,  0.50f, 1 },
			{ 104.0f, 14.2f, 14.2f,  8.8f,  9.6f,  0.0f, B::Spine,  0.80f, 2 },
			{ 109.0f, 12.6f, 12.6f,  8.5f,  8.5f,  0.0f, B::Spine,  1.00f, 1 },   // waist
			{ 116.0f, 12.7f, 12.7f,  8.9f,  8.6f,  0.0f, B::Spine,  1.00f, 2 },
			{ 122.0f, 13.5f, 13.5f,  9.5f,  9.1f,  0.0f, B::Spine,  1.00f, 1 },   // under the bust
			{ 128.0f, 14.5f, 14.5f, 10.1f,  9.6f,  0.0f, B::Spine,  1.00f, 2 },   // bust
			{ 133.0f, 15.3f, 15.3f, 10.2f,  9.8f,  0.0f, B::Spine,  1.00f, 1 },
			{ 139.0f, 16.6f, 16.6f,  9.5f,  9.8f,  0.0f, B::Chest,  0.50f, 1 },
			{ 145.0f, 17.7f, 17.7f,  8.0f,  9.0f, -0.4f, B::Chest,  1.00f, 2 },   // shoulder line
			{ 148.0f, 16.5f, 16.5f,  7.2f,  8.1f, -0.6f, B::Chest,  1.00f, 1 },
			{ 150.5f, 14.0f, 14.0f,  6.3f,  7.2f, -0.8f, B::Chest,  1.00f, 2 },   // neckline
			{ 152.5f, 10.8f, 10.8f,  5.7f,  6.5f, -1.0f, B::Neck,   0.35f, 1 },   // trapezius
			{ 155.0f,  7.3f,  7.3f,  5.4f,  6.0f, -1.1f, B::Neck,   0.70f, 2 },
			{ 158.0f,  5.7f,  5.7f,  5.2f,  5.5f, -1.2f, B::Neck,   1.00f, 1 },   // neck
			{ 161.0f,  5.3f,  5.3f,  5.0f,  5.2f, -1.4f, B::Head,   0.35f, 2 },
			{ 165.0f,  5.1f,  5.1f,  4.9f,  5.1f, -1.5f, B::Head,   0.75f, 1 },
			{ 170.5f,  0.0f,  0.0f,  0.0f,  0.0f, -1.5f, B::Head,   1.00f, 2 },   // inside the skull
		};
		return Rows;
	}

	/** Bust lobes on the female torso, cm of extra front at a ring's Z: fullest at 129, a firmer curve
	    below than above, as in a compressive suit. */
	float SnkTorsoLobeFemale(float At)
	{
		return 2.7f * SnkFalloff(FMath::Abs(At - 129.f) / (At > 129.f ? 15.f : 9.5f));
	}

	// ---------------------------------------------------------------------------------------------
	// Sculpt brushes. Male torso, front then back: the pectorals and the fold under them, the breastbone
	// and midline, the abdominals, ribs and flanks, the collarbones; the spine's furrow between the
	// erectors, the shoulder blades, trapezius and lats; the seat.
	// ---------------------------------------------------------------------------------------------
	const TArray<FSnkBrush>& SnkTorsoBrushes()
	{
		static const TArray<FSnkBrush> Brushes =
		{
			//  from                     to                       radius  amp    flush
			{  10.0f,  6.0f, 134.5f,   7.0f, 13.0f, 139.0f,  8.0f,  1.5f, 0.05f },   // pectoral
			{  11.6f,  3.0f, 128.0f,   9.4f, 12.0f, 129.6f,  3.0f, -0.6f, 0.00f },   // the fold under it
			{  11.6f,  0.0f, 142.0f,  12.0f,  0.0f, 124.0f,  2.8f, -0.8f, 0.00f },   // breastbone
			{  11.0f,  0.0f, 122.0f,   9.8f,  0.0f, 107.0f,  2.4f, -0.5f, 0.00f },   // midline
			{  10.6f,  3.4f, 120.6f,  10.6f,  3.6f, 120.6f,  3.3f,  0.5f, 0.00f },   // abdominals
			{  10.2f,  3.4f, 114.8f,  10.2f,  3.6f, 114.8f,  3.3f,  0.5f, 0.00f },
			{   9.8f,  3.2f, 109.0f,   9.8f,  3.4f, 109.0f,  3.3f,  0.4f, 0.00f },
			{   9.0f,  7.8f, 121.0f,   8.4f,  7.2f, 105.0f,  2.7f, -0.4f, 0.00f },   // their outer edge
			{  11.2f,  2.6f, 124.8f,   8.4f, 10.0f, 118.5f,  3.2f, -0.3f, 0.00f },   // rib arch
			{   3.0f, 13.6f, 108.0f,   4.6f, 13.0f, 113.0f,  5.5f,  0.6f, 0.00f },   // flank
			{   6.6f, 13.6f, 130.0f,   9.0f, 11.0f, 127.0f,  2.1f,  0.4f, 0.00f },   // serratus, three teeth
			{   6.0f, 13.6f, 126.0f,   8.4f, 11.0f, 123.0f,  2.1f,  0.4f, 0.00f },
			{   5.2f, 13.4f, 122.0f,   7.6f, 11.0f, 119.0f,  2.1f,  0.3f, 0.00f },
			{   5.8f,  2.4f, 149.6f,   4.0f, 14.5f, 150.0f,  2.0f,  0.6f, 0.04f },   // collarbone
			{   4.4f,  5.0f, 153.0f,   2.8f, 10.5f, 152.6f,  2.4f, -0.6f, 0.00f },   // hollow above it
			{   7.6f, 11.0f, 145.6f,   6.6f, 14.0f, 145.0f,  2.8f, -0.5f, 0.00f },   // hollow below it
			{   5.2f,  0.0f, 151.8f,   5.2f,  0.0f, 151.2f,  2.0f, -0.8f, 0.00f },   // notch of the throat
			{   3.6f,  4.8f, 160.0f,   5.0f,  1.6f, 152.5f,  1.8f,  0.5f, 0.00f },   // neck tendon
			{   4.4f,  0.0f, 160.0f,   4.6f,  0.0f, 158.8f,  1.5f,  0.5f, 0.00f },   // Adam's apple
			{   9.9f,  0.0f, 108.6f,   9.9f,  0.0f, 108.2f,  1.7f, -1.1f, 0.10f },   // navel
			{  10.4f,  9.2f, 132.6f,  10.4f,  9.2f, 132.6f,  1.9f,  0.1f, 1.00f },   // nipple

			{  -9.4f,  0.0f, 150.0f,  -9.2f,  0.0f, 109.0f,  3.2f, -1.2f, 0.00f },   // furrow of the spine
			{  -9.4f,  3.8f, 109.0f, -10.0f,  3.8f, 122.0f,  3.6f,  0.9f, 0.00f },   // erectors
			{ -10.4f,  3.8f, 122.0f, -11.0f,  3.6f, 134.0f,  3.4f,  0.5f, 0.00f },
			{  -9.0f, 11.6f, 139.0f,  -9.6f, 10.0f, 134.0f,  5.8f,  0.9f, 0.00f },   // shoulder blade
			{ -10.8f,  7.0f, 143.0f, -10.6f,  8.4f, 131.0f,  2.6f,  0.35f, 0.00f },   // its inner edge
			{ -11.0f,  4.6f, 141.0f, -11.0f,  5.2f, 133.0f,  2.6f, -0.25f, 0.00f },   // between edge and spine
			{  -8.8f,  8.0f, 145.8f,  -4.6f, 16.0f, 148.2f,  2.4f,  0.5f, 0.03f },   // its spine, to the shoulder
			{ -10.2f,  5.0f, 127.4f,  -8.4f, 12.0f, 127.0f,  3.4f, -0.35f, 0.00f },   // below the blade
			{  -5.0f, 15.0f, 133.0f,  -5.4f, 12.4f, 118.0f,  7.5f,  1.2f, 0.00f },   // latissimus
			{  -7.0f,  3.6f, 152.0f,  -4.4f, 12.0f, 149.6f,  4.5f,  0.9f, 0.00f },   // trapezius
			{ -10.6f,  2.2f, 140.0f, -10.2f,  1.6f, 128.0f,  3.0f,  0.3f, 0.00f },
			{  -6.6f,  1.8f, 158.0f,  -7.4f,  1.8f, 152.0f,  2.4f,  0.4f, 0.00f },   // nape
			{  -9.4f,  8.4f,  91.0f,  -9.0f,  8.6f,  88.0f,  9.0f,  1.9f, 0.00f },   // seat
			{ -12.0f,  0.0f,  99.0f, -11.0f,  0.0f,  85.0f,  3.4f, -2.6f, 0.00f },   // cleft
			{  -4.0f, 16.0f,  92.0f,  -3.4f, 16.0f,  88.0f,  4.0f, -0.5f, 0.00f },   // hollow of the hip
		};
		return Brushes;
	}

	/** Female torso: the same landmarks, softer (SnkMuscleAmount scales them down as well), no pectorals
	    under the bust, and a fuller seat. */
	const TArray<FSnkBrush>& SnkTorsoBrushesFemale()
	{
		static const TArray<FSnkBrush> Brushes =
		{
			//  from                     to                       radius  amp    flush
			{  11.0f,  0.0f, 141.0f,  12.0f,  0.0f, 124.0f,  2.8f, -0.7f, 0.00f },   // breastbone
			{   9.6f,  0.0f, 121.0f,   8.8f,  0.0f, 107.0f,  2.4f, -0.6f, 0.00f },   // midline
			{   9.6f,  2.6f, 122.6f,   7.6f,  9.0f, 117.0f,  3.0f, -0.4f, 0.00f },   // rib arch
			{   8.9f,  0.0f, 108.6f,   8.9f,  0.0f, 108.2f,  1.7f, -0.9f, 0.10f },   // navel
			{   5.2f,  2.2f, 149.6f,   3.4f, 13.4f, 150.0f,  1.9f,  0.9f, 0.05f },   // collarbone
			{   3.8f,  4.4f, 153.0f,   2.2f,  9.4f, 152.6f,  2.4f, -0.9f, 0.00f },   // hollow above it
			{   6.8f, 10.0f, 145.4f,   5.8f, 12.8f, 145.0f,  2.8f, -0.6f, 0.00f },   // hollow below it
			{   4.6f,  0.0f, 151.8f,   4.6f,  0.0f, 151.2f,  2.0f, -1.0f, 0.00f },   // notch of the throat
			{   3.2f,  4.2f, 160.0f,   4.6f,  1.5f, 152.5f,  1.8f,  0.7f, 0.00f },   // neck tendon
			{  -8.6f,  0.0f, 150.0f,  -8.4f,  0.0f, 103.0f,  3.2f, -1.6f, 0.00f },   // furrow of the spine
			{  -8.4f,  3.6f, 104.0f,  -9.0f,  3.6f, 122.0f,  3.4f,  0.9f, 0.00f },   // erectors
			{  -7.8f, 10.4f, 139.0f,  -8.4f,  9.2f, 134.0f,  5.4f,  1.0f, 0.00f },   // shoulder blade
			{  -9.6f,  6.4f, 143.0f,  -9.4f,  7.6f, 131.0f,  2.4f,  0.7f, 0.00f },   // its inner edge
			{  -7.8f,  7.4f, 145.8f,  -4.2f, 14.6f, 148.2f,  2.3f,  0.6f, 0.03f },   // its spine
			{  -9.0f,  5.0f, 127.4f,  -7.6f, 10.6f, 127.0f,  3.0f, -0.5f, 0.00f },   // below the blade
			{  -4.6f, 13.2f, 133.0f,  -5.0f, 11.2f, 119.0f,  6.5f,  1.0f, 0.00f },   // latissimus
			{  -6.2f,  3.2f, 152.0f,  -4.0f, 10.6f, 149.6f,  4.2f,  0.8f, 0.00f },   // trapezius
			{ -10.4f,  8.4f,  91.0f, -10.0f,  8.6f,  87.0f,  9.5f,  3.0f, 0.00f },   // seat
			{ -12.8f,  0.0f,  99.0f, -11.6f,  0.0f,  85.0f,  3.4f, -4.0f, 0.00f },   // cleft
		};
		return Brushes;
	}

	/** Arm (X forward, Y outer, about the limb's axis): deltoid, biceps, triceps, elbow, forearm, wrist and
	    the back of the hand. */
	const TArray<FSnkBrush>& SnkArmBrushes()
	{
		static const TArray<FSnkBrush> Brushes =
		{
			//  from                     to                       radius  amp    flush
			{   0.0f,  5.8f, 145.0f,   0.0f,  5.6f, 140.0f,  5.6f,  0.8f, 0.05f },   // deltoid, side
			{   4.8f,  2.0f, 145.0f,   3.8f,  3.4f, 139.0f,  4.6f,  0.5f, 0.00f },   // front
			{  -4.8f,  2.2f, 145.0f,  -3.6f,  3.6f, 139.0f,  4.6f,  0.5f, 0.00f },   // back
			{   1.4f,  5.0f, 134.6f,  -1.2f,  5.0f, 134.6f,  2.8f, -0.5f, 0.00f },   // where it tucks in
			{   4.9f,  0.2f, 133.0f,   5.0f, -0.4f, 125.6f,  4.0f,  0.9f, 0.00f },   // biceps
			{   4.2f, -0.2f, 119.8f,   4.2f,  0.4f, 119.4f,  2.7f, -0.6f, 0.05f },   // crook of the elbow
			{  -4.4f, -1.8f, 138.0f,  -4.5f, -1.4f, 127.6f,  3.8f,  0.7f, 0.00f },   // triceps, long head
			{  -3.2f,  3.6f, 137.0f,  -3.3f,  3.2f, 129.0f,  3.2f,  0.6f, 0.00f },   // outer head
			{  -4.6f,  0.8f, 125.0f,  -4.4f,  0.4f, 121.6f,  2.4f, -0.4f, 0.00f },   // its tendon
			{   0.4f,  4.8f, 132.0f,   0.4f,  4.4f, 122.6f,  2.2f, -0.5f, 0.00f },   // groove, outer
			{   0.2f, -4.6f, 134.0f,   0.4f, -4.2f, 122.6f,  2.2f, -0.5f, 0.00f },   // groove, inner
			{  -4.4f,  0.3f, 118.6f,  -4.4f,  0.3f, 117.8f,  2.1f,  0.8f, 0.45f },   // point of the elbow
			{   0.0f, -4.0f, 119.6f,   0.0f, -4.0f, 119.0f,  1.9f,  0.4f, 0.10f },   // inner knob
			{   2.4f,  3.4f, 118.6f,   3.4f,  1.8f, 109.0f,  3.6f,  0.9f, 0.00f },   // brachioradialis
			{   1.6f, -3.7f, 114.0f,   1.2f, -3.0f, 106.0f,  3.4f,  0.5f, 0.00f },   // flexors
			{  -2.4f,  3.2f, 114.0f,  -1.6f,  2.8f, 104.0f,  2.8f,  0.5f, 0.00f },   // extensors
			{  -3.9f,  0.0f, 114.0f,  -3.2f,  0.4f, 102.0f,  1.7f, -0.3f, 0.00f },   // edge of the ulna
			{  -2.4f,  1.6f,  95.2f,  -2.4f,  1.6f,  94.8f,  1.6f,  0.4f, 0.10f },   // ulnar knob
			{   0.9f, -2.7f, 101.0f,   0.8f, -2.2f,  95.0f,  1.1f,  0.2f, 0.00f },   // wrist tendon
			{   2.0f,  1.6f,  90.0f,   3.1f,  1.4f,  82.6f,  0.9f,  0.35f, 0.00f },   // tendons of the hand
			{   0.8f,  1.6f,  90.0f,   1.3f,  1.4f,  82.6f,  0.9f,  0.35f, 0.00f },
			{  -0.2f,  1.6f,  90.0f,  -0.5f,  1.4f,  82.6f,  0.9f,  0.35f, 0.00f },
			{  -1.2f,  1.6f,  90.0f,  -2.3f,  1.4f,  82.6f,  0.9f,  0.35f, 0.00f },
			{   3.1f,  1.3f,  81.6f,   3.1f,  1.3f,  81.6f,  1.4f,  0.6f, 0.50f },   // knuckles
			{   1.3f,  1.3f,  81.4f,   1.3f,  1.3f,  81.4f,  1.4f,  0.6f, 0.50f },
			{  -0.5f,  1.3f,  81.5f,  -0.5f,  1.3f,  81.5f,  1.4f,  0.6f, 0.50f },
			{  -2.3f,  1.3f,  81.8f,  -2.3f,  1.3f,  81.8f,  1.4f,  0.6f, 0.50f },
			{   0.0f, -1.5f,  88.0f,   0.0f, -1.5f,  83.0f,  4.0f,  0.0f, 0.25f },   // the palm is pinker
		};
		return Brushes;
	}

	/** Leg (X forward, Y outer, about the limb's axis): seat fold, quadriceps, hamstrings, knee, calf,
	    shin and ankle. */
	const TArray<FSnkBrush>& SnkLegBrushes()
	{
		static const TArray<FSnkBrush> Brushes =
		{
			//  from                     to                       radius  amp    flush
			{  -9.0f,  0.0f,  88.0f,  -9.0f,  0.4f,  84.0f,  7.0f,  1.0f, 0.00f },   // seat
			{  -8.6f, -3.6f,  77.6f,  -8.0f,  4.4f,  78.0f,  2.8f, -0.8f, 0.05f },   // the fold under it
			{   7.8f,  0.6f,  82.0f,   6.8f,  0.4f,  62.0f,  4.6f,  0.7f, 0.00f },   // thigh, front
			{   4.2f,  6.8f,  78.0f,   3.6f,  5.6f,  57.0f,  4.6f,  0.8f, 0.00f },   // outer
			{   4.2f, -4.6f,  62.0f,   4.2f, -4.2f,  56.0f,  3.7f,  1.0f, 0.00f },   // the teardrop over the knee
			{   6.2f, -2.6f,  74.0f,   5.8f, -2.4f,  60.0f,  2.4f, -0.3f, 0.00f },   // between front and inner
			{   5.8f,  0.4f,  54.4f,   5.6f,  0.2f,  52.6f,  2.6f, -0.5f, 0.00f },   // above the kneecap
			{   5.3f,  0.0f,  49.2f,   5.3f,  0.0f,  48.2f,  2.8f,  0.9f, 0.35f },   // kneecap
			{   4.8f,  2.8f,  46.4f,   4.6f,  2.8f,  45.4f,  1.9f, -0.5f, 0.00f },   // dimples below it
			{   4.8f, -2.8f,  46.4f,   4.6f, -2.8f,  45.4f,  1.9f, -0.5f, 0.00f },
			{   4.7f,  0.0f,  43.2f,   4.6f,  0.0f,  42.0f,  1.8f,  0.5f, 0.15f },   // top of the shin
			{  -6.4f,  3.0f,  74.0f,  -5.2f,  3.4f,  57.0f,  3.8f,  0.7f, 0.00f },   // hamstrings, outer
			{  -6.4f, -2.8f,  74.0f,  -5.0f, -3.2f,  57.0f,  3.8f,  0.7f, 0.00f },   // inner
			{  -7.2f,  0.2f,  70.0f,  -5.8f,  0.0f,  56.0f,  2.2f, -0.5f, 0.00f },   // between them
			{  -4.9f,  0.0f,  49.6f,  -4.9f,  0.0f,  46.6f,  3.0f, -0.9f, 0.08f },   // hollow of the knee
			{  -4.0f,  4.0f,  54.0f,  -3.8f,  4.0f,  46.6f,  1.7f,  0.6f, 0.00f },   // its tendons
			{  -4.0f, -4.0f,  54.0f,  -3.8f, -4.0f,  46.6f,  1.7f,  0.6f, 0.00f },
			{   0.0f,  7.6f,  72.0f,   0.0f,  5.6f,  54.0f,  2.6f, -0.4f, 0.00f },   // outer band
			{  -5.0f, -2.8f,  39.6f,  -5.0f, -2.6f,  32.0f,  3.9f,  1.2f, 0.00f },   // calf, inner head
			{  -5.0f,  2.8f,  40.6f,  -5.0f,  2.4f,  35.0f,  3.7f,  1.0f, 0.00f },   // outer head
			{  -6.4f,  0.0f,  42.0f,  -6.2f,  0.0f,  33.0f,  2.0f, -0.6f, 0.00f },   // between them
			{  -4.6f, -2.4f,  26.4f,  -4.6f,  1.8f,  29.0f,  2.8f, -0.5f, 0.00f },   // where they end
			{   4.1f, -0.8f,  40.0f,   3.3f, -0.4f,  18.0f,  1.7f,  0.4f, 0.10f },   // shin bone
			{   3.4f,  2.4f,  38.0f,   2.9f,  1.6f,  22.0f,  2.8f,  0.5f, 0.00f },   // muscle beside it
			{   2.4f, -3.4f,  36.0f,   1.8f, -2.8f,  18.0f,  2.4f, -0.3f, 0.00f },   // flat of the shin
			{  -3.7f,  0.0f,  20.0f,  -3.6f,  0.0f,   9.0f,  1.8f,  0.6f, 0.08f },   // Achilles tendon
			{  -2.2f,  2.6f,  12.6f,  -2.2f,  2.6f,  10.0f,  1.9f, -0.5f, 0.00f },   // hollows beside it
			{  -2.2f, -2.6f,  12.6f,  -2.2f, -2.6f,  10.0f,  1.9f, -0.5f, 0.00f },
			{  -0.2f,  3.1f,   9.0f,  -0.2f,  3.1f,   8.4f,  1.8f,  0.6f, 0.12f },   // ankle bones
			{   0.4f, -3.1f,  10.0f,   0.4f, -3.1f,   9.4f,  1.8f,  0.6f, 0.12f },
		};
		return Brushes;
	}

	/** Head (HeadGear space). The mask covers the eyes and nose and the cap the ears, so the work is in what
	    shows: the lips and the creases round them, chin, jaw, cheeks and the throat's edge. */
	const TArray<FSnkBrush>& SnkHeadBrushes()
	{
		static const TArray<FSnkBrush> Brushes =
		{
			//  from                     to                       radius  amp    flush
			{   9.2f,  0.0f,   2.6f,   9.8f,  0.0f,  -2.8f,  1.8f,  1.5f, 0.05f },   // bridge of the nose
			{  10.0f,  0.0f,  -3.2f,  10.0f,  0.0f,  -3.3f,  1.9f,  1.0f, 0.30f },   // tip
			{   8.9f,  1.3f,  -3.6f,   8.9f,  1.3f,  -3.7f,  1.3f,  0.5f, 0.25f },   // nostrils
			{   8.4f,  3.4f,   1.8f,   8.4f,  3.6f,   1.8f,  2.8f, -1.2f, 0.10f },   // eye sockets
			{   9.2f,  1.6f,   4.4f,   8.0f,  5.0f,   4.4f,  1.8f,  0.5f, 0.00f },   // brow
			{   6.8f,  4.8f,  -1.6f,   4.6f,  6.6f,  -0.8f,  3.4f,  0.4f, 0.22f },   // cheekbone
			{   6.0f,  5.6f,  -5.2f,   5.6f,  5.6f,  -6.6f,  3.0f, -0.05f, 0.08f },   // cheek
			{   8.2f,  2.2f,  -4.2f,   7.4f,  3.7f,  -6.6f,  1.5f, -0.12f, 0.00f },   // crease from nose to mouth
			{   8.6f,  0.0f,  -4.6f,   8.6f,  0.0f,  -5.8f,  0.8f, -0.2f, 0.00f },   // groove of the upper lip
			{   8.6f,  0.0f,  -6.7f,   7.8f,  2.1f,  -6.9f,  1.0f,  0.55f, 0.80f },  // upper lip
			{   8.4f,  0.0f,  -8.0f,   7.7f,  1.8f,  -7.8f,  1.1f,  0.70f, 0.80f },  // lower lip
			{   9.0f,  0.0f,  -7.35f,  8.0f,  1.9f,  -7.3f,  0.8f, -0.26f, 0.35f },  // the line between them
			{   7.6f,  0.0f,  -9.1f,   7.1f,  1.6f,  -9.0f,  1.0f, -0.4f, 0.00f },   // crease above the chin
			{   7.2f,  0.0f, -10.2f,   7.0f,  0.9f, -10.2f,  2.0f,  0.7f, 0.05f },   // chin
			{  -0.6f,  6.4f,  -6.6f,   4.6f,  4.8f,  -9.4f,  1.9f,  0.4f, 0.00f },   // jaw line
		};
		return Brushes;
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

	/** Limb girth of a physique, by how far the row is from the hand or foot (0 there: the glove and the
	    fin pocket are one size). */
	float SnkLimbBuildScale(int32 Build, float Away)
	{
		const float Full = (Build == static_cast<int32>(ESnkBuild::Lean)) ? 0.93f : ((Build == static_cast<int32>(ESnkBuild::Stocky)) ? 1.07f : 1.f);
		return FMath::Lerp(1.f, Full, FMath::Clamp(Away, 0.f, 1.f));
	}

	/** Trunk girth of a physique: lean is narrow at the waist, stocky carries padding round the middle. */
	void SnkBuildTorsoRows(TArray<FSnkRow>& Rows, int32 Build)
	{
		if (Build == static_cast<int32>(ESnkBuild::Athletic)) { return; }
		const bool bStocky = (Build == static_cast<int32>(ESnkBuild::Stocky));
		for (FSnkRow& Row : Rows)
		{
			// 1 round the waist, fading out at the hips and at the armpits, so legs and arms still meet it.
			const float Middle = SnkFalloff(FMath::Abs(Row.At - 111.f) / 28.f);
			const float Wide = 1.f + (bStocky ? 0.08f : -0.05f) * Middle;
			Row.UPos *= Wide;
			Row.UNeg *= Wide;
			Row.VPos *= 1.f + (bStocky ? 0.17f : -0.06f) * Middle;
			Row.VNeg *= 1.f + (bStocky ? 0.06f : -0.03f) * Middle;
		}
	}

	/** How strongly the muscles show. */
	float SnkMuscleAmount(const FSnkBodyBuildOptions& Options)
	{
		const float ByBuild = (Options.Build == static_cast<int32>(ESnkBuild::Lean)) ? 1.05f : ((Options.Build == static_cast<int32>(ESnkBuild::Stocky)) ? 0.6f : 1.f);
		return ByBuild * (Options.bFemale ? 0.62f : 1.f);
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
			{ 151.2f,  0.0f,  0.0f,  0.0f,  0.0f, -0.4f, B::ShoulderR, 1.00f, 2 },   // top of the deltoid
			{ 150.2f,  2.8f,  3.6f,  3.2f,  3.4f, -0.4f, B::ShoulderR, 1.00f, 1 },
			{ 148.4f,  4.6f,  5.2f,  5.1f,  5.4f, -0.3f, B::ShoulderR, 1.00f, 2 },
			{ 145.6f,  5.7f,  5.8f,  5.9f,  6.1f, -0.1f, B::ShoulderR, 1.00f, 1 },
			{ 141.0f,  5.9f,  5.4f,  5.8f,  5.8f,  0.0f, B::ShoulderR, 1.00f, 2 },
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
			{  84.5f,  1.25f, 1.5f,  4.3f,  3.9f,  0.4f, B::HandR,     1.00f, 2 },
			{  82.0f,  1.0f,  1.15f, 4.0f,  3.7f,  0.4f, B::HandR,     1.00f, 2 },   // knuckles
		};
		return Rows;
	}

	/** End of the palm where separate fingers attach (tier 0 only). */
	const TArray<FSnkRow>& SnkPalmEndRows()
	{
		using B = ESnkBodyBone;
		static const TArray<FSnkRow> Rows =
		{
			{ 81.2f, 0.7f, 0.85f, 3.6f, 3.3f, 0.4f, B::HandR, 1.f, 0 },
			{ 80.4f, 0.0f, 0.0f, 0.0f, 0.0f, 0.4f, B::HandR, 1.f, 0 },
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
			{  97.5f,  5.0f,  5.5f,  7.0f,  7.6f, -0.4f, B::HipR,   0.00f, 2 },
			{  93.0f,  7.0f,  7.6f,  9.1f, 10.2f, -0.4f, B::HipR,   0.25f, 1 },
			{  88.0f,  8.7f,  8.4f,  9.2f, 11.2f, -0.3f, B::HipR,   0.55f, 2 },
			{  82.0f,  8.9f,  8.6f,  8.8f, 10.4f, -0.2f, B::HipR,   0.85f, 1 },
			{  75.0f,  8.3f,  7.9f,  8.1f,  8.2f,  0.0f, B::HipR,   1.00f, 2 },
			{  67.0f,  7.5f,  6.8f,  7.4f,  7.0f,  0.0f, B::HipR,   1.00f, 1 },
			{  60.0f,  6.6f,  5.9f,  6.6f,  6.1f,  0.0f, B::HipR,   1.00f, 2 },   // jammer hem
			{  54.0f,  5.6f,  5.0f,  5.6f,  5.2f,  0.0f, B::HipR,   1.00f, 1 },
			{  51.0f,  5.2f,  4.9f,  5.3f,  4.9f,  0.0f, B::KneeR,  0.20f, 2 },
			{  48.0f,  5.1f,  4.9f,  5.4f,  4.8f,  0.2f, B::KneeR,  0.50f, 1 },   // knee
			{  45.0f,  5.0f,  4.8f,  5.0f,  5.0f,  0.0f, B::KneeR,  0.80f, 2 },
			{  41.0f,  5.0f,  4.9f,  4.6f,  5.6f, -0.2f, B::KneeR,  1.00f, 1 },
			{  35.0f,  5.1f,  5.1f,  4.4f,  6.0f, -0.3f, B::KneeR,  1.00f, 2 },   // calf
			{  28.0f,  4.5f,  4.4f,  4.0f,  5.2f, -0.3f, B::KneeR,  1.00f, 1 },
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
		const int32 Radial = (Tier == 0) ? (Options.bFine ? 26 : 14) : (Tier == 1 ? 8 : 6);
		// Female hands are ~10% narrower with ~7% shorter fingers. The palm keeps its length, so the
		// fingers still start where the fist closes round the handle (StickGripOffset).
		const float HandK = Options.bFemale ? 0.9f : 1.f;
		const float FingerK = Options.bFemale ? 0.93f : 1.f;

		TArray<FSnkRow> Rows = SnkArmRows();
		Rows.Append(Tier == 0 ? SnkPalmEndRows() : SnkMittenEndRows());
		if (Options.bFemale) { SnkScaleRows(Rows, [](float At) -> float { return SnkArmScaleFemale(At); }); }

		SnkScaleRows(Rows, [&Options](float At) -> float { return SnkLimbBuildScale(Options.Build, (At - 98.f) / 14.f); });

		// The glove is a few millimetres of padding over the skin, and its cuff flares over the wrist.
		constexpr float Cuff = 97.f;
		auto Inflate = [bGloved, Tier](float At) -> float
		{
			if (!bGloved || At > (Tier == 0 ? 97.f : 96.9f)) { return 0.f; }
			return (At > 91.f) ? 0.4f : 0.3f;
		};
		auto SectionAt = [HandSection](float At) -> uint8 { return (At < Cuff) ? HandSection : SnkSkin; };
		auto NoLobe = [](float) -> float { return 0.f; };
		const bool bFine = Options.bFine;
		auto Step = [Tier, bFine](float At) -> float
		{
			if (Tier > 0) { return 0.f; }
			return (At < 99.f) ? (bFine ? 0.9f : 1.8f) : (bFine ? 1.9f : 4.f);
		};
		FSnkSurface Surface;
		Surface.Brushes = &SnkArmBrushes();
		Surface.Side = Side;
		Surface.CentreY = 19.f * Side;
		Surface.Amount = SnkMuscleAmount(Options);
		Surface.ClothAmount = 0.35f;
		Surface.Flush = 0.06f;
		TArray<float> Hems;
		if (bGloved) { Hems.Add(Cuff); }
		Writer.VerticalPart(Rows, Tier, Radial, Side, 19.f * Side, 2.1f, Step, Hems, SectionAt, Inflate, NoLobe, Surface);

		const FVector3f HandJoint = FSnorkelerBodyMeshBuilder::GetBindPosition(
			static_cast<int32>(bLeft ? ESnkBodyBone::HandL : ESnkBodyBone::HandR));
		const uint16 HandKey = Writer.Key(bLeft ? ESnkBodyBone::HandL : ESnkBodyBone::HandR, 1.f);
		const float PalmSign = bLeft ? 1.f : -1.f;
		const float Pad = bGloved ? 0.25f : 0.f;
		const FVector3f AxisX(1.f, 0.f, 0.f);
		const FVector3f AxisY(0.f, 1.f, 0.f);
		const FVector3f AxisZ(0.f, 0.f, 1.f);

		// Digits, the ball of the thumb and the padding are a part of their own, so their roots can be shaded
		// into the palm (WeldNormals, below).
		constexpr int32 DigitPart = 5;   // left, right 6
		const int32 ArmPart = Writer.GetPart();
		Writer.BeginPart(DigitPart + (bLeft ? 0 : 1));

		// Thenar eminence: the ball of the thumb on the palm side.
		if (Tier <= 1)
		{
			Writer.Ellipsoid(HandJoint + FVector3f(3.0f * HandK, PalmSign * 0.8f, -3.6f), AxisX, AxisY, AxisZ,
				1.8f * HandK + Pad, 1.6f * HandK + Pad, 2.5f * HandK + Pad, Tier == 0 ? (bFine ? 7 : 4) : 3, Tier == 0 ? (bFine ? 16 : 8) : 6, HandKey, HandSection);
		}
		if (Tier == 0)
		{
			// Glove padding: a rib over each bone of the back of the hand, and a knuckle bar.
			if (bPadded)
			{
				for (const float RibX : { 2.7f, 0.9f, -0.9f, -2.7f })
				{
					Writer.Ellipsoid(HandJoint + FVector3f(RibX * HandK, -PalmSign * 1.55f * HandK, -5.4f), AxisX, AxisY, AxisZ,
						0.85f * HandK, 0.85f, 3.2f * HandK, bFine ? 6 : 3, bFine ? 10 : 6, HandKey, SnkGlove);
				}
				Writer.Ellipsoid(HandJoint + FVector3f(0.4f, -PalmSign * 1.5f * HandK, -9.7f), AxisX, AxisY, AxisZ,
					3.9f * HandK, 1.1f, 1.5f, bFine ? 6 : 3, bFine ? 16 : 8, HandKey, SnkGlove);
			}

			// Thumb: leans off the index side and folds toward the palm.
			{
				const float C0 = FMath::DegreesToRadians(FMath::Lerp(20.f, 64.f, Curl));
				const float C1 = FMath::DegreesToRadians(FMath::Lerp(40.f, 118.f, Curl));
				Writer.Digit(HandJoint + FVector3f(3.6f * HandK, PalmSign * 1.2f, -2.6f),
					FVector3f(0.45f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), 4.0f * FingerK,
					FVector3f(0.25f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), 3.2f * FingerK,
					2.0f * HandK + 2.f * Pad, 1.9f * HandK + 2.f * Pad, bFine ? 12 : 6, HandKey, HandSection);
			}
			// Four fingers, index (+X) to little (-X), curling toward the palm about the hand's X axis.
			const float FingerX[4]    = {  2.7f,  0.9f, -0.9f, -2.7f };
			const float FingerLen0[4] = {  3.9f,  4.2f,  4.0f,  3.4f };
			const float FingerLen1[4] = {  3.1f,  3.4f,  3.2f,  2.7f };
			const float FingerW[4]    = {  1.8f,  1.85f, 1.75f, 1.55f };
			const float C0 = FMath::DegreesToRadians(FMath::Lerp(14.f, 58.f, Curl));
			const float C1 = FMath::DegreesToRadians(FMath::Lerp(30.f, 122.f, Curl));
			// An open hand's fingers carry on from the back of the hand; a fist's start nearer the palm.
			const float RootY = FMath::Lerp(-0.35f, 0.1f, Curl);
			for (int32 Finger = 0; Finger < 4; ++Finger)
			{
				Writer.Digit(HandJoint + FVector3f(FingerX[Finger] * HandK, PalmSign * RootY, -9.6f),
					FVector3f(0.f, PalmSign * FMath::Sin(C0), -FMath::Cos(C0)), FingerLen0[Finger] * FingerK,
					FVector3f(0.f, PalmSign * FMath::Sin(C1), -FMath::Cos(C1)), FingerLen1[Finger] * FingerK,
					FingerW[Finger] * HandK + 2.f * Pad, 1.7f * HandK + 2.f * Pad, bFine ? 12 : 6, HandKey, HandSection);
			}
		}
		if (Tier == 0) { Writer.WeldNormals(ArmPart, DigitPart + (bLeft ? 0 : 1), bFine ? 1.3f : 1.8f); }
	}

	void SnkBuildBodyMesh(const FSnkBodyBuildOptions& Options, FSnkBodyMesh& Out)
	{
		FSnkMeshWriter Writer(Out);
		const int32 Tier = FMath::Clamp(Options.Tier, 0, 2);

		const bool bFemale = Options.bFemale;
		const bool bFine = Options.bFine;
		const float Muscle = SnkMuscleAmount(Options);

		// ---- torso + neck ----
		{
			// Male: jammers to the waistband, then a bare chest, a suit top (bSuitCoversTorso) or the
			// referee shirt up to the neckline. Female: a one-piece from the crotch to the shoulder line
			// with a scooped neck and back. A referee's shirt has a plain crew neck.
			const uint8 UpperTorso = Options.bReferee ? SnkTop : ((bFemale || Options.bSuitCoversTorso) ? SnkSuit : SnkSkin);
			constexpr float UpperTop = 150.4f;
			auto SectionAt = [UpperTorso](float At) -> uint8
			{
				if (At < 104.f) { return SnkSuit; }          // jammers / one-piece up to the waistband
				if (At < UpperTop) { return UpperTorso; }    // chest to the shoulder line or neckline
				return SnkSkin;
			};
			// Cloth stands a millimetre or two off the skin (close-up tiers only, where it can be seen).
			auto Inflate = [&SectionAt, Tier](float At) -> float { return (Tier == 0 && SectionAt(At) != SnkSkin) ? 0.16f : 0.f; };
			auto TorsoLobe = [bFemale](float At) -> float { return bFemale ? SnkTorsoLobeFemale(At) : 0.f; };
			const int32 Radial = (Tier == 0) ? (bFine ? 52 : 26) : (Tier == 1 ? 12 : 8);
			// The shoulders slope so shallowly that rings there need to be closer to cover the same skin.
			auto Step = [Tier, bFine](float At) -> float
			{
				if (Tier > 0) { return 0.f; }
				const bool bShoulderSlope = (At > 147.f && At < 156.f);
				return bFine ? (bShoulderSlope ? 0.6f : 1.5f) : (bShoulderSlope ? 1.6f : 4.f);
			};
			TArray<float> Hems;
			if (UpperTorso == SnkSkin) { Hems.Add(104.f); }
			else { Hems.Add(UpperTop); }
			TArray<FSnkRow> TorsoRows = bFemale ? SnkTorsoRowsFemale() : SnkTorsoRows();
			SnkBuildTorsoRows(TorsoRows, Options.Build);
			FSnkSurface Surface;
			Surface.Brushes = bFemale ? &SnkTorsoBrushesFemale() : &SnkTorsoBrushes();
			Surface.Amount = Muscle;
			Surface.bSoftShoulders = true;
			Writer.VerticalPart(TorsoRows, Tier, Radial, 1.f, 0.f, 2.4f, Step, Hems, SectionAt, Inflate, TorsoLobe, Surface,
				UpperTorso == SnkSkin ? FSnkHemCurve() : FSnkHemCurve{ UpperTop, 10.f, 30.f, Options.bReferee ? &SnkShirtNeckline : &SnkSuitNeckline });
		}

		// ---- limbs ----
		TArray<FSnkRow> LegRows = SnkLegRows();
		if (bFemale) { SnkScaleRows(LegRows, [](float At) -> float { return SnkLegScaleFemale(At); }); }
		SnkScaleRows(LegRows, [&Options](float At) -> float { return SnkLimbBuildScale(Options.Build, (At - 14.f) / 16.f); });
		// Jammer legs end at mid-thigh (Z 60). The female one-piece is cut high on the leg, just above
		// the crotch line, unless the full suit (bSuitCoversTorso) gives her the same mid-thigh legs.
		const float SuitLegBottom = (bFemale && !Options.bSuitCoversTorso) ? 82.f : 60.f;
		constexpr int32 TorsoPart = 0;
		constexpr int32 ArmPart = 1;    // left, right 2
		constexpr int32 LegPart = 3;    // left, right 4
		for (const float Side : { -1.f, 1.f })
		{
			Writer.BeginPart(ArmPart + (Side > 0.f ? 1 : 0));
			SnkBuildArm(Writer, Options, Side);
			Writer.BeginPart(LegPart + (Side > 0.f ? 1 : 0));

			auto LegSection = [SuitLegBottom](float At) -> uint8 { return (At > SuitLegBottom) ? SnkSuit : SnkSkin; };
			auto Inflate = [SuitLegBottom, Tier](float At) -> float { return (Tier == 0 && At > SuitLegBottom) ? 0.16f : 0.f; };
			auto NoLobe = [](float) -> float { return 0.f; };
			auto Step = [Tier, bFine](float) -> float { return (Tier > 0) ? 0.f : (bFine ? 1.9f : 4.2f); };
			const int32 Radial = (Tier == 0) ? (bFine ? 30 : 16) : (Tier == 1 ? 8 : 6);
			TArray<float> Hems;
			Hems.Add(SuitLegBottom);
			FSnkSurface Surface;
			Surface.Brushes = &SnkLegBrushes();
			Surface.Side = Side;
			Surface.CentreY = 9.5f * Side;
			Surface.Amount = Muscle;
			Surface.Flush = 0.05f;
			Writer.VerticalPart(LegRows, Tier, Radial, Side, 9.5f * Side, 2.1f, Step, Hems, LegSection, Inflate, NoLobe, Surface,
				SuitLegBottom > 70.f ? FSnkHemCurve{ SuitLegBottom, 14.f, 14.f, &SnkSuitLegLine } : FSnkHemCurve());
			SnkBuildFoot(Writer, Tier, Side, bFemale ? 0.92f : 1.f);
		}
		if (Tier == 0)
		{
			const float Reach = bFine ? 2.6f : 4.f;
			for (int32 Limb = ArmPart; Limb <= LegPart + 1; ++Limb) { Writer.WeldNormals(TorsoPart, Limb, Reach); }
			Writer.WeldNormals(LegPart, LegPart + 1, Reach * 0.6f);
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

	void SnkBuildHeadMesh(int32 Tier, bool bFemale, bool bFine, FSnkBodyMesh& Out)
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
		auto AddRing = [&Rings, HeadKey](const FSnkHeadRow& Row)
		{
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
		};
		if (Tier > 0)
		{
			for (const FSnkHeadRow& Row : Rows)
			{
				if (Row.MaxTier >= Tier) { AddRing(Row); }
			}
			Writer.Loft(Rings, (Tier == 1) ? 12 : 8);
			return;
		}

		// Tier 0: resample the table like the body's (its rows carry the same fields under other names)
		// and model the face with brushes; the nose is one of them, so the wedge in the rows is dropped.
		TArray<FSnkRow> Table;
		TArray<FSnkRow> Shape;
		for (const FSnkHeadRow& Row : Rows)
		{
			Table.Add({ Row.Z, Row.HalfW, Row.Exp, Row.Front, Row.Back, Row.CentreX, ESnkBodyBone::Head, 1.f, 2 });
		}
		for (int32 Index = 0; Index + 1 < Table.Num(); ++Index)
		{
			const float From = Table[Index].At;
			const float To = Table[Index + 1].At;
			const bool bCap = (Index == 0 || Index + 2 == Table.Num());
			// The mouth and chin are what a mask leaves showing, so that is where the rings go.
			const float Step = (From < -2.f) ? (bFine ? 0.42f : 0.95f) : (bFine ? 1.0f : 2.2f);
			const int32 Count = bCap ? 4 : FMath::Max(1, FMath::RoundToInt32((To - From) / Step));
			for (int32 Sub = 0; Sub < Count; ++Sub)
			{
				float T = static_cast<float>(Sub) / static_cast<float>(Count);
				if (bCap) { T = (Index == 0) ? T * T : 1.f - (1.f - T) * (1.f - T); }
				Shape.Add(SnkSampleRow(Table, FMath::Lerp(From, To, T)));
			}
		}
		Shape.Add(Table.Last());
		for (const FSnkRow& Row : Shape)
		{
			const bool bPole = (Row.UPos <= 0.f);
			AddRing({ Row.At, Row.UPos, bPole ? 0.f : Row.VPos, bPole ? 0.f : Row.VNeg, Row.OffV, 2.15f, 0.f, 0 });
		}
		FSnkSurface Surface;
		Surface.Brushes = &SnkHeadBrushes();
		Surface.Amount = bFemale ? 0.85f : 1.f;
		Surface.Flush = 0.10f;
		Surface.bFace = true;
		Surface.FrontBias = 0.5f;
		Writer.Loft(Rings, bFine ? 60 : 28, Surface);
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

FQuat FSnorkelerBodyMeshBuilder::PartialRotation(int32 Bone, const FQuat& Rotation, float Blend)
{
	// Axis and angle by hand rather than a Slerp from identity, because which way round matters here.
	const double Sign = (Rotation.W < 0.0) ? -1.0 : 1.0;
	FVector Axis(Rotation.X * Sign, Rotation.Y * Sign, Rotation.Z * Sign);
	const double SinHalf = Axis.Size();
	if (SinHalf < 1.e-9) { return FQuat(0.0, 0.0, 0.0, 1.0); }
	Axis = Axis / SinHalf;
	double Angle = 2.0 * FMath::Atan2(static_cast<float>(SinHalf), static_cast<float>(Rotation.W * Sign));
	// A forward swing (positive pitch) turns about -Y. Past straight overhead the short way round would
	// be backward; no arm gets 120 degrees behind the body, so there it is the forward swing gone long.
	const bool bShoulder = (Bone == static_cast<int32>(ESnkBodyBone::ShoulderL) || Bone == static_cast<int32>(ESnkBodyBone::ShoulderR));
	if (bShoulder && Axis.Y > 0.0 && Angle > 2.0 * UE_PI / 3.0)
	{
		Axis = -Axis;
		Angle = 2.0 * UE_PI - Angle;
	}
	return FQuat(Axis, Angle * Blend);
}

TSharedPtr<const FSnkBodyMesh> FSnorkelerBodyMeshBuilder::GetBody(const FSnkBodyBuildOptions& Options)
{
	// Game thread only (pawn BeginPlay / detail-tier changes). Every pawn with the same options shares
	// one bind-pose mesh; only the skinned output is per pawn.
	static TMap<uint32, TSharedPtr<const FSnkBodyMesh>> Cache;
	const int32 Tier = FMath::Clamp(Options.Tier, 0, 2);
	const int32 Build = FMath::Clamp(Options.Build, 0, static_cast<int32>(ESnkBuild::Count) - 1);
	const uint32 CacheKey = static_cast<uint32>(Tier) | (Options.bReferee ? 0x10u : 0u) | (Options.bSuitCoversTorso ? 0x20u : 0u)
		| (Options.bFemale ? 0x40u : 0u) | (Options.bLeftHanded ? 0x80u : 0u)
		| ((Options.bFine && Tier == 0) ? 0x100u : 0u) | (static_cast<uint32>(Build) << 12);
	if (const TSharedPtr<const FSnkBodyMesh>* Found = Cache.Find(CacheKey)) { return *Found; }

	TSharedRef<FSnkBodyMesh> Mesh = MakeShared<FSnkBodyMesh>();
	FSnkBodyBuildOptions Clamped = Options;
	Clamped.Tier = Tier;
	Clamped.Build = Build;
	Clamped.bFine = Options.bFine && Tier == 0;
	SnkBuildBodyMesh(Clamped, Mesh.Get());
	TSharedPtr<const FSnkBodyMesh> Shared = Mesh;
	Cache.Add(CacheKey, Shared);
	return Shared;
}

TSharedPtr<const FSnkBodyMesh> FSnorkelerBodyMeshBuilder::GetHead(int32 Tier, bool bFemale, bool bFine)
{
	static TMap<int32, TSharedPtr<const FSnkBodyMesh>> Cache;
	const int32 Clamped = FMath::Clamp(Tier, 0, 2);
	const bool bDense = bFine && Clamped == 0;
	const int32 CacheKey = Clamped | (bFemale ? 0x10 : 0) | (bDense ? 0x20 : 0);
	if (const TSharedPtr<const FSnkBodyMesh>* Found = Cache.Find(CacheKey)) { return *Found; }

	TSharedRef<FSnkBodyMesh> Mesh = MakeShared<FSnkBodyMesh>();
	SnkBuildHeadMesh(Clamped, bFemale, bDense, Mesh.Get());
	TSharedPtr<const FSnkBodyMesh> Shared = Mesh;
	Cache.Add(CacheKey, Shared);
	return Shared;
}
