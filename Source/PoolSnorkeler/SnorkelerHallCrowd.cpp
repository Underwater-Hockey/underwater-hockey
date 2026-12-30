#include "SnorkelerHallCrowd.h"
#include "SnorkelerBodyMesh.h"

#include "Components/SceneComponent.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Math/RandomStream.h"
#include "Misc/App.h"
#include "ProceduralMeshComponent.h"

// Everything file-local is prefixed SnkCrowd: the module is unity-built into one translation unit.
namespace
{
	struct FSnkCrowdSkin
	{
		FLinearColor Skin;
		FLinearColor Hair;
		FLinearColor Eyes;
	};
	// Skin tone with a hair and eye colour that goes with it. One draw call each.
	const FSnkCrowdSkin SnkCrowdSkins[] =
	{
		{ FLinearColor(0.66f, 0.43f, 0.32f), FLinearColor(0.12f, 0.065f, 0.03f), FLinearColor(0.14f, 0.20f, 0.26f) },
		{ FLinearColor(0.44f, 0.26f, 0.16f), FLinearColor(0.010f, 0.008f, 0.006f), FLinearColor(0.05f, 0.025f, 0.012f) },
		{ FLinearColor(0.19f, 0.10f, 0.055f), FLinearColor(0.008f, 0.006f, 0.005f), FLinearColor(0.035f, 0.016f, 0.009f) },
	};
	// Street clothes, muted and mixed so nobody reads as a team: tops, then trousers, then shoes.
	const FLinearColor SnkCrowdTops[] =
	{
		FLinearColor(0.46f, 0.47f, 0.46f),   // grey marl
		FLinearColor(0.07f, 0.11f, 0.17f),   // slate navy
		FLinearColor(0.21f, 0.25f, 0.15f),   // olive
		FLinearColor(0.36f, 0.16f, 0.13f),   // faded brick
	};
	const FLinearColor SnkCrowdTrousers[] =
	{
		FLinearColor(0.035f, 0.055f, 0.10f), // dark denim
		FLinearColor(0.27f, 0.24f, 0.19f),   // stone
	};
	const FLinearColor SnkCrowdShoes[] =
	{
		FLinearColor(0.045f, 0.045f, 0.05f),
	};
	constexpr int32 SnkCrowdNumSkins = UE_ARRAY_COUNT(SnkCrowdSkins);
	constexpr int32 SnkCrowdNumTops = UE_ARRAY_COUNT(SnkCrowdTops);
	constexpr int32 SnkCrowdNumTrousers = UE_ARRAY_COUNT(SnkCrowdTrousers);
	constexpr int32 SnkCrowdNumShoes = UE_ARRAY_COUNT(SnkCrowdShoes);
	constexpr int32 SnkCrowdTopBase = SnkCrowdNumSkins;
	constexpr int32 SnkCrowdTrouserBase = SnkCrowdTopBase + SnkCrowdNumTops;
	constexpr int32 SnkCrowdShoeBase = SnkCrowdTrouserBase + SnkCrowdNumTrousers;
	constexpr int32 SnkCrowdNumGroups = SnkCrowdShoeBase + SnkCrowdNumShoes;

	// The rig's lengths (SnkBoneOffset): thigh, shin, ankle joint above the sole.
	constexpr float SnkCrowdThigh = 42.f;
	constexpr float SnkCrowdShin = 40.f;
	constexpr float SnkCrowdAnkle = 8.f;
	/** Hip joint above the surface somebody sits on. */
	constexpr float SnkCrowdHipAboveSeat = 9.f;

	struct FSnkCrowdGroup
	{
		TArray<FVector> Positions;
		TArray<FVector> Normals;
		TArray<FVector2D> UVs;
		TArray<FColor> Colors;
		TArray<int32> Indices;
	};

	// M_Skin's "nothing special here": no flush, open skin, no stubble, the material's own roughness.
	const FColor SnkCrowdPlainSkin(0, 255, 0, 128);

	enum class ESnkCrowdLimb : uint8 { Trunk, Leg, Foot, UpperArm, Forearm, Hand };

	ESnkCrowdLimb SnkCrowdLimbOf(int32 Bone)
	{
		switch (static_cast<ESnkBodyBone>(Bone))
		{
		case ESnkBodyBone::HipL: case ESnkBodyBone::HipR: case ESnkBodyBone::KneeL: case ESnkBodyBone::KneeR: return ESnkCrowdLimb::Leg;
		case ESnkBodyBone::AnkleL: case ESnkBodyBone::AnkleR: return ESnkCrowdLimb::Foot;
		case ESnkBodyBone::ShoulderL: case ESnkBodyBone::ShoulderR: return ESnkCrowdLimb::UpperArm;
		case ESnkBodyBone::ElbowL: case ESnkBodyBone::ElbowR: return ESnkCrowdLimb::Forearm;
		case ESnkBodyBone::HandL: case ESnkBodyBone::HandR: return ESnkCrowdLimb::Hand;
		default: return ESnkCrowdLimb::Trunk;
		}
	}

	/** What one person wears: which draw group each part of the body goes to. */
	struct FSnkCrowdOutfit
	{
		int32 Skin = 0;
		int32 Top = 0;
		int32 Trousers = 0;
		int32 Shoes = 0;
		bool bLongTrousers = true;
		bool bLongSleeves = false;
	};

	/** Appends one posed section, each triangle sent to the draw group of what covers it. The body mesh
	    only knows skin, swimsuit and shirt; sleeves, trouser legs and shoes are the limb's own skin
	    surface, recoloured by the joint it hangs off and lifted a few millimetres so it reads as cloth. */
	void SnkCrowdAppend(FSnkCrowdGroup* Groups, const FSnkMeshSection& Section, int32 SectionIndex, const TArray<FSnkSkinKey>* Keys,
		const TArray<FTransform>* Palette, const FTransform& Rigid, const FTransform& ToWorld, const FSnkCrowdOutfit& Outfit)
	{
		const int32 Num = Section.Positions.Num();
		const bool bColors = Section.Colors.Num() == Num;
		const bool bPaint = Section.Paint.Num() == Num;
		const bool bSkinned = Keys && Palette && Section.KeyIndex.Num() == Num;

		TArray<FVector> Pos;
		TArray<FVector> Nrm;
		TArray<ESnkCrowdLimb> Limb;
		Pos.SetNumUninitialized(Num);
		Nrm.SetNumUninitialized(Num);
		Limb.SetNumUninitialized(Num);
		for (int32 I = 0; I < Num; ++I)
		{
			const int32 K = bSkinned ? Section.KeyIndex[I] : INDEX_NONE;
			const FTransform& T = (bSkinned && Palette->IsValidIndex(K)) ? (*Palette)[K] : Rigid;
			Pos[I] = T.TransformPosition(FVector(Section.Positions[I]));
			Nrm[I] = T.TransformVectorNoScale(FVector(Section.Normals[I]));
			Limb[I] = (bSkinned && Keys->IsValidIndex(K)) ? SnkCrowdLimbOf((*Keys)[K].Bone) : ESnkCrowdLimb::Trunk;
		}

		// One remap per group this section can feed, so shared vertices stay shared inside a group.
		TMap<int64, int32> Remap;
		auto Emit = [&](int32 Group, int32 Vertex, float Lift, bool bCloth) -> int32
		{
			const int64 Key = (static_cast<int64>(Group) << 32) | static_cast<int64>(Vertex);
			if (const int32* Found = Remap.Find(Key)) { return *Found; }
			FSnkCrowdGroup& G = Groups[Group];
			const int32 NewIndex = G.Positions.Num();
			G.Positions.Add(ToWorld.TransformPosition(Pos[Vertex] + Nrm[Vertex] * Lift));
			G.Normals.Add(ToWorld.TransformVectorNoScale(Nrm[Vertex]));
			G.UVs.Add((!bCloth && bPaint) ? Section.Paint[Vertex] : FVector2D::ZeroVector);
			G.Colors.Add((!bCloth && bColors) ? Section.Colors[Vertex] : SnkCrowdPlainSkin);
			Remap.Add(Key, NewIndex);
			return NewIndex;
		};

		for (int32 T = 0; T + 2 < Section.Indices.Num(); T += 3)
		{
			const int32 V[3] = { Section.Indices[T], Section.Indices[T + 1], Section.Indices[T + 2] };
			if (!Pos.IsValidIndex(V[0]) || !Pos.IsValidIndex(V[1]) || !Pos.IsValidIndex(V[2])) { continue; }
			int32 Group = Outfit.Skin;
			float Lift = 0.f;
			bool bCloth = false;
			if (SectionIndex == static_cast<int32>(ESnkBodySection::Top))
			{
				Group = Outfit.Top; bCloth = true;
			}
			else if (SectionIndex == static_cast<int32>(ESnkBodySection::Suit))
			{
				Group = Outfit.Trousers; bCloth = true; Lift = 0.3f;
			}
			else if (bSkinned)
			{
				auto Any = [&](ESnkCrowdLimb L) { return Limb[V[0]] == L || Limb[V[1]] == L || Limb[V[2]] == L; };
				auto All = [&](ESnkCrowdLimb L) { return Limb[V[0]] == L && Limb[V[1]] == L && Limb[V[2]] == L; };
				if (All(ESnkCrowdLimb::Foot)) { Group = Outfit.Shoes; bCloth = true; Lift = 0.7f; }
				else if (Any(ESnkCrowdLimb::Leg) && Outfit.bLongTrousers) { Group = Outfit.Trousers; bCloth = true; Lift = 0.5f; }
				else if (Any(ESnkCrowdLimb::UpperArm) && !Any(ESnkCrowdLimb::Forearm) && !Any(ESnkCrowdLimb::Hand)) { Group = Outfit.Top; bCloth = true; Lift = 0.4f; }
				else if ((Any(ESnkCrowdLimb::UpperArm) || Any(ESnkCrowdLimb::Forearm)) && !Any(ESnkCrowdLimb::Hand) && Outfit.bLongSleeves) { Group = Outfit.Top; bCloth = true; Lift = 0.4f; }
			}
			FSnkCrowdGroup& G = Groups[Group];
			const int32 A = Emit(Group, V[0], Lift, bCloth);
			const int32 B = Emit(Group, V[1], Lift, bCloth);
			const int32 C = Emit(Group, V[2], Lift, bCloth);
			G.Indices.Add(A); G.Indices.Add(B); G.Indices.Add(C);
		}
	}

	FQuat SnkCrowdRot(float Pitch, float Yaw = 0.f, float Roll = 0.f) { return FRotator(Pitch, Yaw, Roll).Quaternion(); }
}

TArray<SnorkelerHallCrowd::FSeat> SnorkelerHallCrowd::PickSeats(const FSnorkelerHallCrowdSpec& Spec)
{
	TArray<FSeat> Seats;
	const int32 Slots = FMath::FloorToInt32((Spec.MaxX - Spec.MinX) / SlotWidth);
	if (Spec.Count <= 0 || Spec.Tiers <= 0 || Slots <= 0) { return Seats; }
	const int32 Wanted = FMath::Min(Spec.Count, Spec.Tiers * Slots / 2);

	FRandomStream Rng(Spec.Seed);
	TSet<int32> Taken;
	for (int32 Attempt = 0; Attempt < 400 && Seats.Num() < Wanted; ++Attempt)
	{
		// The first row is at the splash line and the back rows are a climb: the middle fills first.
		const int32 Tier = FMath::Clamp(FMath::RoundToInt32((Rng.FRand() + Rng.FRand()) * 0.5f * static_cast<float>(Spec.Tiers) - 0.5f), 0, Spec.Tiers - 1);
		const int32 Size = FMath::Min(Rng.RandRange(1, 5), Wanted - Seats.Num());
		const int32 First = Rng.RandRange(0, FMath::Max(0, Slots - Size));
		bool bFree = First + Size <= Slots;
		// One empty seat either side, so groups read as groups.
		for (int32 S = First - 1; bFree && S <= First + Size; ++S) { bFree = !Taken.Contains(Tier * Slots + S); }
		if (!bFree) { continue; }
		for (int32 S = First; S < First + Size; ++S)
		{
			Taken.Add(Tier * Slots + S);
			Seats.Add({ Tier, S });
		}
	}
	return Seats;
}

UProceduralMeshComponent* SnorkelerHallCrowd::Build(AActor* Owner, USceneComponent* Parent, const FSnorkelerHallCrowdSpec& Spec,
	FSnorkelerHallCrowdStats* OutStats)
{
	if (OutStats) { *OutStats = FSnorkelerHallCrowdStats(); }
	if (!Owner || !Parent || !FApp::CanEverRender()) { return nullptr; }
	const TArray<FSeat> Seats = PickSeats(Spec);
	if (Seats.IsEmpty()) { return nullptr; }
	TSet<int32> Occupied;
	for (const FSeat& Seat : Seats) { Occupied.Add(Seat.Tier * 100000 + Seat.Slot); }

	constexpr int32 NumBones = static_cast<int32>(ESnkBodyBone::Count);
	auto Bone = [](ESnkBodyBone B) { return static_cast<int32>(B); };
	const FVector PelvisBind(FSnorkelerBodyMeshBuilder::GetBindPosition(Bone(ESnkBodyBone::Pelvis)));

	FSnkCrowdGroup Groups[SnkCrowdNumGroups];
	FRandomStream Rng(static_cast<int32>(static_cast<uint32>(Spec.Seed) * 7919u + 17u));
	int32 People = 0;
	for (const FSeat& Seat : Seats)
	{
		const bool bFemale = Rng.FRand() < 0.45f;
		FSnkBodyBuildOptions BodyOptions;
		BodyOptions.Tier = FMath::Clamp(Spec.MeshTier, 1, 2);
		BodyOptions.bReferee = true;          // a shirt over the trunk, open hands
		BodyOptions.bBareHands = true;
		BodyOptions.bFemale = bFemale;
		BodyOptions.bSuitCoversTorso = bFemale; // shorts to mid-thigh for both
		BodyOptions.Build = Rng.RandRange(0, static_cast<int32>(ESnkBuild::Count) - 1);
		FSnkHeadOptions HeadOptions;
		HeadOptions.Tier = BodyOptions.Tier;
		HeadOptions.bFemale = bFemale;
		HeadOptions.bBare = true;
		HeadOptions.Face = Rng.RandRange(0, FSnkHeadOptions::NumFaces - 1);
		FSnkCrowdOutfit Outfit;
		Outfit.Skin = Rng.RandRange(0, SnkCrowdNumSkins - 1);
		Outfit.Top = SnkCrowdTopBase + Rng.RandRange(0, SnkCrowdNumTops - 1);
		Outfit.Trousers = SnkCrowdTrouserBase + Rng.RandRange(0, SnkCrowdNumTrousers - 1);
		Outfit.Shoes = SnkCrowdShoeBase + Rng.RandRange(0, SnkCrowdNumShoes - 1);
		Outfit.bLongTrousers = Rng.FRand() < 0.75f;
		Outfit.bLongSleeves = Rng.FRand() < 0.4f;
		const int32 PoseKind = Rng.RandRange(0, 99);
		const float J0 = Rng.FRandRange(-1.f, 1.f);
		const float J1 = Rng.FRandRange(-1.f, 1.f);
		const float J2 = Rng.FRandRange(-1.f, 1.f);
		const float J3 = Rng.FRandRange(-1.f, 1.f);
		const float BodyYaw = Rng.FRandRange(-12.f, 12.f);
		const FVector LookJitter(Rng.FRandRange(-700.f, 700.f), Rng.FRandRange(-350.f, 350.f), 0.f);
		const float SeatJitterX = Rng.FRandRange(-7.f, 7.f);
		const float SeatJitterY = Rng.FRandRange(-4.f, 5.f);
		const float ShinL = Rng.FRandRange(-8.f, 30.f);   // degrees the shin leans forward of plumb
		const float ShinR = Rng.FRandRange(-8.f, 30.f);
		const float Height = bFemale ? Rng.FRandRange(0.90f, 0.98f) : Rng.FRandRange(0.96f, 1.05f);

		const TSharedPtr<const FSnkBodyMesh> Body = FSnorkelerBodyMeshBuilder::GetBody(BodyOptions);
		const TSharedPtr<const FSnkBodyMesh> Head = FSnorkelerBodyMeshBuilder::GetHead(HeadOptions);
		if (!Body.IsValid()) { continue; }

		// Somebody to turn to? Facing -Y, their right (body +Y) is world +X, the next slot up.
		const bool bNeighbourRight = Occupied.Contains(Seat.Tier * 100000 + Seat.Slot + 1);
		const bool bNeighbourLeft = Occupied.Contains(Seat.Tier * 100000 + Seat.Slot - 1);

		// --- the sitting pose. Limbs hang along -Z at rest and a positive pitch swings them forward; a
		// negative pitch on the spine leans the trunk forward.
		FQuat Local[NumBones];
		for (FQuat& Q : Local) { Q = FQuat::Identity; }
		enum { Upright, LeanIn, LeanBack, ArmsCrossed, Turned, HandsInLap } Pose = Upright;
		if (PoseKind < 18) { Pose = Upright; }
		else if (PoseKind < 36) { Pose = LeanIn; }
		else if (PoseKind < 54) { Pose = LeanBack; }
		else if (PoseKind < 72) { Pose = ArmsCrossed; }
		else if (PoseKind < 88) { Pose = (bNeighbourLeft || bNeighbourRight) ? Turned : LeanIn; }
		else { Pose = HandsInLap; }

		float Lean = 0.f;            // degrees the trunk leans forward
		float Twist = 0.f;           // degrees the chest turns to the body's right
		float ShoulderPitch = 0.f;
		float ShoulderIn = 0.f;      // degrees the upper arms turn in toward the lap
		float WristHeight = 0.f;     // where the wrists come to rest, above the hip joints
		bool bSolveElbows = true;
		switch (Pose)
		{
		case Upright:     Lean = 4.f + 5.f * J0;   ShoulderPitch = 4.f + 5.f * J1;   WristHeight = 11.f; break;
		case LeanIn:      Lean = 31.f + 7.f * J0;  ShoulderPitch = 42.f + 5.f * J1;  WristHeight = 12.f; ShoulderIn = 10.f + 8.f * J2; break;
		case LeanBack:    Lean = -21.f + 4.f * J0; ShoulderPitch = -40.f + 5.f * J1; WristHeight = -7.f; break;
		case ArmsCrossed: Lean = 1.f + 5.f * J0;   ShoulderPitch = 27.f + 3.f * J1;  bSolveElbows = false; break;
		case Turned:      Lean = 6.f + 4.f * J0;   ShoulderPitch = 6.f + 5.f * J1;   WristHeight = 11.f;
			Twist = ((bNeighbourRight && (!bNeighbourLeft || J2 > 0.f)) ? 1.f : -1.f) * (20.f + 6.f * J3); break;
		default:          Lean = 12.f + 4.f * J0;  ShoulderPitch = 14.f + 4.f * J1;  WristHeight = 10.f; ShoulderIn = 34.f + 6.f * J2; break;
		}
		Local[Bone(ESnkBodyBone::Spine)] = SnkCrowdRot(-0.6f * Lean, 0.4f * Twist);
		Local[Bone(ESnkBodyBone::Chest)] = SnkCrowdRot(-0.4f * Lean, 0.6f * Twist);

		// Legs: the hip joint sits a fixed height above the tread (bench height + the seat of the
		// trousers), so each thigh's angle follows from how far that shin leans, and the sole lands flat
		// on the step.
		const float HipAboveTread = (static_cast<float>(Spec.BenchHeight) + SnkCrowdHipAboveSeat) / Height;
		const float Spread = 6.f + 5.f * J3;
		// Leaning back goes with the feet pushed out in front.
		const float ShinLean[2] = { Pose == LeanBack ? 22.f + 0.4f * ShinL : ShinL, Pose == LeanBack ? 22.f + 0.4f * ShinR : ShinR };
		const ESnkBodyBone LegBones[2][3] = { { ESnkBodyBone::HipL, ESnkBodyBone::KneeL, ESnkBodyBone::AnkleL },
			{ ESnkBodyBone::HipR, ESnkBodyBone::KneeR, ESnkBodyBone::AnkleR } };
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const float Theta = ShinLean[Side];
			const float Drop = HipAboveTread - SnkCrowdAnkle - SnkCrowdShin * FMath::Cos(FMath::DegreesToRadians(Theta));
			const float HipPitch = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Drop / SnkCrowdThigh, -0.3f, 0.6f)));
			Local[Bone(LegBones[Side][0])] = SnkCrowdRot(HipPitch, (Side == 0 ? -1.f : 1.f) * Spread);
			Local[Bone(LegBones[Side][1])] = SnkCrowdRot(Theta - HipPitch);
			Local[Bone(LegBones[Side][2])] = SnkCrowdRot(-Theta);
		}

		if (Pose == ArmsCrossed)
		{
			// Upper arms a little forward and turned in, forearms across the chest, one over the other.
			// (The turn-in is about the arm's own length, so it goes on before the pitch: a yaw after it
			// would carry the elbow across the chest too.)
			Local[Bone(ESnkBodyBone::ShoulderL)] = SnkCrowdRot(ShoulderPitch + 5.f) * SnkCrowdRot(0.f, 78.f);
			Local[Bone(ESnkBodyBone::ShoulderR)] = SnkCrowdRot(ShoulderPitch - 3.f) * SnkCrowdRot(0.f, -78.f);
			Local[Bone(ESnkBodyBone::ElbowL)] = SnkCrowdRot(99.f);
			Local[Bone(ESnkBodyBone::ElbowR)] = SnkCrowdRot(90.f);
		}
		else
		{
			Local[Bone(ESnkBodyBone::ShoulderL)] = SnkCrowdRot(ShoulderPitch + 4.f * J3, ShoulderIn, -3.f - 2.f * J2);
			Local[Bone(ESnkBodyBone::ShoulderR)] = SnkCrowdRot(ShoulderPitch - 4.f * J3, -ShoulderIn, 3.f + 2.f * J2);
		}
		// Bend each elbow until the wrist rests where this pose puts it (on the thigh, in the lap, or on
		// the bench behind): hands held in the air are what makes a seated figure look like a dummy.
		for (int32 Side = 0; bSolveElbows && Side < 2; ++Side)
		{
			const bool bLeft = Side == 0;
			const ESnkBodyBone Chain[] = { ESnkBodyBone::Pelvis, ESnkBodyBone::Spine, ESnkBodyBone::Chest,
				bLeft ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR, bLeft ? ESnkBodyBone::ElbowL : ESnkBodyBone::ElbowR,
				bLeft ? ESnkBodyBone::HandL : ESnkBodyBone::HandR };
			float Best = 0.f;
			double BestError = TNumericLimits<double>::Max();
			for (float Bend = -5.f; Bend <= 115.f; Bend += 2.5f)
			{
				FTransform T = FTransform::Identity;
				for (const ESnkBodyBone C : Chain)
				{
					const FQuat Q = (C == Chain[4]) ? SnkCrowdRot(Bend) : (C == Chain[5]) ? FQuat::Identity : Local[Bone(C)];
					T = FTransform(Q, FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(Bone(C)))) * T;
				}
				const double Error = FMath::Abs(T.GetLocation().Z - (PelvisBind.Z + WristHeight));
				if (Error < BestError) { BestError = Error; Best = Bend; }
			}
			Local[Bone(Chain[4])] = SnkCrowdRot(Best);
		}

		// --- where they sit: on the bench at the back of their tier's tread, facing -Y, soles on the tread.
		const double SeatX = Spec.MinX + (static_cast<double>(Seat.Slot) + 0.5) * SlotWidth + SeatJitterX;
		const double SeatY = Spec.FrontY + static_cast<double>(Seat.Tier + 1) * Spec.TierDepth - Spec.BenchDepth + 13.0 + SeatJitterY;
		const double TreadZ = Spec.FloorZ + static_cast<double>(Seat.Tier + 1) * Spec.TierHeight;
		const FQuat Facing = FRotator(0.f, -90.f + BodyYaw, 0.f).Quaternion();
		const FVector HipBody(PelvisBind.X, PelvisBind.Y, PelvisBind.Z - HipAboveTread);   // the point of the tread under the hips
		const FTransform ToWorld(Facing, FVector(SeatX, SeatY, TreadZ + 0.4) - Facing.RotateVector(HipBody * Height), FVector(Height));

		// --- the head turns to the play, or to the neighbour. Body +Y (their right) is world +X here.
		const FVector Target = Spec.LookAt + LookJitter;
		float WantYaw = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(Target.X - SeatX), static_cast<float>(SeatY - Target.Y))) - BodyYaw - Twist;
		if (Pose == Turned) { WantYaw = FMath::Sign(Twist) * (34.f + 8.f * J1); }
		const float HeadYaw = FMath::Clamp(WantYaw, -60.f, 60.f);
		const float HeadPitch = Lean * 0.85f - (Pose == Turned ? 2.f : 10.f) + 4.f * J1;
		Local[Bone(ESnkBodyBone::Neck)] = SnkCrowdRot(0.4f * HeadPitch, 0.4f * HeadYaw);
		Local[Bone(ESnkBodyBone::Head)] = SnkCrowdRot(0.6f * HeadPitch, 0.6f * HeadYaw);

		FTransform BoneBody[NumBones];
		BoneBody[0] = FTransform::Identity;
		for (int32 B = 1; B < NumBones; ++B)
		{
			const FTransform LocalT(Local[B], FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(B)));
			BoneBody[B] = LocalT * BoneBody[FSnorkelerBodyMeshBuilder::GetParent(B)];
		}
		TArray<FTransform> Palette;
		Palette.SetNum(Body->Keys.Num());
		for (int32 K = 0; K < Body->Keys.Num(); ++K)
		{
			const FSnkSkinKey Key = Body->Keys[K];
			const int32 B = Key.Bone;
			const int32 ParentBone = FSnorkelerBodyMeshBuilder::GetParent(B);
			const FQuat Part = (B > 0) ? FSnorkelerBodyMeshBuilder::PartialRotation(B, Local[B], Key.Blend) : FQuat::Identity;
			const FTransform ParentT = (ParentBone >= 0) ? BoneBody[ParentBone] : FTransform::Identity;
			const FTransform Joint(Part, FVector(FSnorkelerBodyMeshBuilder::GetBindOffset(B)));
			Palette[K] = FTransform(FQuat::Identity, -FVector(FSnorkelerBodyMeshBuilder::GetBindPosition(B))) * (Joint * ParentT);
		}

		for (int32 S = 0; S < Body->Sections.Num(); ++S)
		{
			if (!Body->Sections[S].Positions.IsEmpty())
			{
				SnkCrowdAppend(Groups, Body->Sections[S], S, &Body->Keys, &Palette, FTransform::Identity, ToWorld, Outfit);
			}
		}
		if (Head.IsValid() && Head->Sections.Num() > 0 && !Head->Sections[0].Positions.IsEmpty())
		{
			SnkCrowdAppend(Groups, Head->Sections[0], static_cast<int32>(ESnkBodySection::Skin), nullptr, nullptr,
				BoneBody[Bone(ESnkBodyBone::Head)], ToWorld, Outfit);
		}
		++People;
	}
	if (People == 0) { return nullptr; }

	UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(Owner, TEXT("HallCrowd"));
	if (!Mesh) { return nullptr; }
	Mesh->SetupAttachment(Parent);
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->SetCanEverAffectNavigation(false);
	Mesh->RegisterComponent();

	int32 Triangles = 0;
	int32 Sections = 0;
	const TArray<FProcMeshTangent> NoTangents;
	for (int32 G = 0; G < SnkCrowdNumGroups; ++G)
	{
		const FSnkCrowdGroup& Group = Groups[G];
		if (Group.Indices.IsEmpty()) { continue; }
		Mesh->CreateMeshSection(Sections, Group.Positions, Group.Indices, Group.Normals, Group.UVs, Group.Colors, NoTangents, false);

		UMaterialInterface* Material = nullptr;
		if (G < SnkCrowdNumSkins)
		{
			const FSnkCrowdSkin& Look = SnkCrowdSkins[G];
			if (UMaterialInstanceDynamic* Skin = Spec.SkinBase ? UMaterialInstanceDynamic::Create(Spec.SkinBase, Mesh) : nullptr)
			{
				Skin->SetVectorParameterValue(TEXT("Color"), Look.Skin);
				Skin->SetVectorParameterValue(TEXT("HairColor"), Look.Hair);
				Skin->SetVectorParameterValue(TEXT("EyeColor"), Look.Eyes);
				Skin->SetScalarParameterValue(TEXT("Roughness"), 0.55f);
				Skin->SetScalarParameterValue(TEXT("Wetness"), 0.f);
				Material = Skin;
			}
			else if (UMaterialInstanceDynamic* Plain = Spec.ClothBase ? UMaterialInstanceDynamic::Create(Spec.ClothBase, Mesh) : nullptr)
			{
				Plain->SetVectorParameterValue(TEXT("Color"), Look.Skin);
				Plain->SetScalarParameterValue(TEXT("Roughness"), 0.6f);
				Material = Plain;
			}
		}
		else if (UMaterialInstanceDynamic* Cloth = Spec.ClothBase ? UMaterialInstanceDynamic::Create(Spec.ClothBase, Mesh) : nullptr)
		{
			const FLinearColor Color = G >= SnkCrowdShoeBase ? SnkCrowdShoes[G - SnkCrowdShoeBase]
				: G >= SnkCrowdTrouserBase ? SnkCrowdTrousers[G - SnkCrowdTrouserBase] : SnkCrowdTops[G - SnkCrowdTopBase];
			Cloth->SetVectorParameterValue(TEXT("Color"), Color);
			Cloth->SetScalarParameterValue(TEXT("Roughness"), G >= SnkCrowdShoeBase ? 0.6f : 0.92f);
			Material = Cloth;
		}
		if (Material) { Mesh->SetMaterial(Sections, Material); }
		Triangles += Group.Indices.Num() / 3;
		++Sections;
	}
	if (OutStats)
	{
		OutStats->People = People;
		OutStats->Triangles = Triangles;
		OutStats->Sections = Sections;
	}
	return Mesh;
}
