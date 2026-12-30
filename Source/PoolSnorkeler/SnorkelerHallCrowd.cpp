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
		{ FLinearColor(0.70f, 0.46f, 0.34f), FLinearColor(0.10f, 0.055f, 0.025f), FLinearColor(0.14f, 0.24f, 0.34f) },
		{ FLinearColor(0.60f, 0.37f, 0.25f), FLinearColor(0.26f, 0.16f, 0.07f), FLinearColor(0.16f, 0.17f, 0.08f) },
		{ FLinearColor(0.42f, 0.24f, 0.14f), FLinearColor(0.008f, 0.006f, 0.005f), FLinearColor(0.035f, 0.016f, 0.009f) },
		{ FLinearColor(0.19f, 0.10f, 0.055f), FLinearColor(0.008f, 0.006f, 0.005f), FLinearColor(0.035f, 0.016f, 0.009f) },
	};
	// T-shirts: club colours and plain ones. Shorts: dark.
	const FLinearColor SnkCrowdTops[] =
	{
		FLinearColor(0.80f, 0.80f, 0.78f),
		FLinearColor(0.035f, 0.045f, 0.07f),
		FLinearColor(0.55f, 0.05f, 0.05f),
		FLinearColor(0.05f, 0.20f, 0.50f),
	};
	const FLinearColor SnkCrowdShorts[] =
	{
		FLinearColor(0.02f, 0.03f, 0.06f),
		FLinearColor(0.16f, 0.15f, 0.13f),
	};
	constexpr int32 SnkCrowdNumSkins = UE_ARRAY_COUNT(SnkCrowdSkins);
	constexpr int32 SnkCrowdNumTops = UE_ARRAY_COUNT(SnkCrowdTops);
	constexpr int32 SnkCrowdNumShorts = UE_ARRAY_COUNT(SnkCrowdShorts);
	constexpr int32 SnkCrowdNumGroups = SnkCrowdNumSkins + SnkCrowdNumTops + SnkCrowdNumShorts;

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

	/** Appends one bind-pose section, each vertex taken through its palette entry (or through Rigid when
	    there is no palette: the head) and then into the world. */
	void SnkCrowdAppend(FSnkCrowdGroup& Group, const FSnkMeshSection& Section, const TArray<FTransform>* Palette,
		const FTransform& Rigid, const FTransform& ToWorld)
	{
		const int32 Base = Group.Positions.Num();
		const int32 Num = Section.Positions.Num();
		const bool bColors = Section.Colors.Num() == Num;
		const bool bPaint = Section.Paint.Num() == Num;
		Group.Positions.Reserve(Base + Num);
		Group.Normals.Reserve(Base + Num);
		Group.UVs.Reserve(Base + Num);
		Group.Colors.Reserve(Base + Num);
		for (int32 I = 0; I < Num; ++I)
		{
			const FTransform& T = (Palette && Section.KeyIndex.IsValidIndex(I) && Palette->IsValidIndex(Section.KeyIndex[I]))
				? (*Palette)[Section.KeyIndex[I]] : Rigid;
			const FVector P = T.TransformPosition(FVector(Section.Positions[I]));
			const FVector N = T.TransformVectorNoScale(FVector(Section.Normals[I]));
			Group.Positions.Add(ToWorld.TransformPosition(P));
			Group.Normals.Add(ToWorld.TransformVectorNoScale(N));
			Group.UVs.Add(bPaint ? Section.Paint[I] : FVector2D::ZeroVector);
			Group.Colors.Add(bColors ? Section.Colors[I] : SnkCrowdPlainSkin);
		}
		Group.Indices.Reserve(Group.Indices.Num() + Section.Indices.Num());
		for (const int32 Index : Section.Indices) { Group.Indices.Add(Base + Index); }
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

	constexpr int32 NumBones = static_cast<int32>(ESnkBodyBone::Count);
	auto Bone = [](ESnkBodyBone B) { return static_cast<int32>(B); };
	const FVector PelvisBind(FSnorkelerBodyMeshBuilder::GetBindPosition(Bone(ESnkBodyBone::Pelvis)));

	FSnkCrowdGroup Groups[SnkCrowdNumGroups];
	FRandomStream Rng(Spec.Seed * 7919 + 17);
	int32 People = 0;
	for (const FSeat& Seat : Seats)
	{
		const bool bFemale = Rng.FRand() < 0.45f;
		FSnkBodyBuildOptions BodyOptions;
		BodyOptions.Tier = FMath::Clamp(Spec.MeshTier, 1, 2);
		BodyOptions.bReferee = true;          // a T-shirt, open hands
		BodyOptions.bBareHands = true;
		BodyOptions.bFemale = bFemale;
		BodyOptions.bSuitCoversTorso = bFemale; // gives her shorts to mid-thigh under the shirt
		BodyOptions.Build = Rng.RandRange(0, static_cast<int32>(ESnkBuild::Count) - 1);
		FSnkHeadOptions HeadOptions;
		HeadOptions.Tier = BodyOptions.Tier;
		HeadOptions.bFemale = bFemale;
		HeadOptions.bBare = true;
		HeadOptions.Face = Rng.RandRange(0, FSnkHeadOptions::NumFaces - 1);
		const int32 SkinPick = Rng.RandRange(0, SnkCrowdNumSkins - 1);
		const int32 TopPick = Rng.RandRange(0, SnkCrowdNumTops - 1);
		const int32 ShortsPick = Rng.RandRange(0, SnkCrowdNumShorts - 1);
		const int32 PoseKind = Rng.RandRange(0, 9);   // 0-4 upright, 5-7 elbows on knees, 8-9 leaning back
		const float J0 = Rng.FRandRange(-1.f, 1.f);
		const float J1 = Rng.FRandRange(-1.f, 1.f);
		const float J2 = Rng.FRandRange(-1.f, 1.f);
		const float J3 = Rng.FRandRange(-1.f, 1.f);
		const float BodyYaw = Rng.FRandRange(-10.f, 10.f);
		const FVector LookJitter(Rng.FRandRange(-700.f, 700.f), Rng.FRandRange(-350.f, 350.f), 0.f);
		const float SeatJitter = Rng.FRandRange(-5.f, 5.f);

		const TSharedPtr<const FSnkBodyMesh> Body = FSnorkelerBodyMeshBuilder::GetBody(BodyOptions);
		const TSharedPtr<const FSnkBodyMesh> Head = FSnorkelerBodyMeshBuilder::GetHead(HeadOptions);
		if (!Body.IsValid()) { continue; }

		// --- the sitting pose. Limbs hang along -Z at rest and a positive pitch swings them forward; a
		// negative pitch on the spine leans the trunk forward.
		FQuat Local[NumBones];
		for (FQuat& Q : Local) { Q = FQuat::Identity; }
		float Lean = 0.f;          // degrees the trunk leans forward
		float ShoulderPitch = 0.f;
		float WristHeight = 0.f;   // where the wrists come to rest, above the hip joints
		if (PoseKind <= 4)
		{
			Lean = 4.f + 5.f * J0;               // upright, hands on the thighs
			ShoulderPitch = 4.f + 5.f * J1;
			WristHeight = 11.f;
		}
		else if (PoseKind <= 7)
		{
			Lean = 30.f + 7.f * J0;              // leaning in, forearms on the knees
			ShoulderPitch = 42.f + 5.f * J1;
			WristHeight = 12.f;
		}
		else
		{
			Lean = -14.f + 4.f * J0;             // leaning back on straight arms
			ShoulderPitch = -34.f + 5.f * J1;
			WristHeight = -7.f;
		}
		Local[Bone(ESnkBodyBone::Spine)] = SnkCrowdRot(-0.6f * Lean);
		Local[Bone(ESnkBodyBone::Chest)] = SnkCrowdRot(-0.4f * Lean);
		const float Spread = 5.f + 4.f * J3;
		Local[Bone(ESnkBodyBone::HipL)] = SnkCrowdRot(86.f + 3.f * J1, -Spread);
		Local[Bone(ESnkBodyBone::HipR)] = SnkCrowdRot(86.f + 3.f * J2, Spread);
		Local[Bone(ESnkBodyBone::KneeL)] = SnkCrowdRot(-84.f + 8.f * J3);
		Local[Bone(ESnkBodyBone::KneeR)] = SnkCrowdRot(-84.f - 8.f * J0);
		Local[Bone(ESnkBodyBone::ShoulderL)] = SnkCrowdRot(ShoulderPitch + 4.f * J3, 0.f, -3.f - 2.f * J2);
		Local[Bone(ESnkBodyBone::ShoulderR)] = SnkCrowdRot(ShoulderPitch - 4.f * J3, 0.f, 3.f + 2.f * J2);
		// Bend each elbow until the wrist rests where this pose puts it (on the thigh, or on the bench
		// behind): hands held in the air are what makes a seated figure look like a dummy.
		for (const bool bLeft : { true, false })
		{
			const ESnkBodyBone Chain[] = { ESnkBodyBone::Pelvis, ESnkBodyBone::Spine, ESnkBodyBone::Chest,
				bLeft ? ESnkBodyBone::ShoulderL : ESnkBodyBone::ShoulderR, bLeft ? ESnkBodyBone::ElbowL : ESnkBodyBone::ElbowR,
				bLeft ? ESnkBodyBone::HandL : ESnkBodyBone::HandR };
			const double HipZ = PelvisBind.Z + FSnorkelerBodyMeshBuilder::GetBindOffset(Bone(ESnkBodyBone::HipL)).Z;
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
				const double Error = FMath::Abs(T.GetLocation().Z - (HipZ + WristHeight));
				if (Error < BestError) { BestError = Error; Best = Bend; }
			}
			Local[Bone(Chain[4])] = SnkCrowdRot(Best);
		}

		// --- where they sit: pelvis a hand above the bench, a little back from its front edge, facing -Y.
		const double SeatX = Spec.MinX + (static_cast<double>(Seat.Slot) + 0.5) * SlotWidth + SeatJitter;
		const double SeatY = Spec.FrontY + static_cast<double>(Seat.Tier) * Spec.TierDepth + 30.0;
		const double SeatZ = Spec.FloorZ + static_cast<double>(Seat.Tier + 1) * Spec.TierHeight;
		const FTransform ToWorld(FRotator(0.f, -90.f + BodyYaw, 0.f),
			FVector(SeatX, SeatY, SeatZ + 10.0) - FRotator(0.f, -90.f + BodyYaw, 0.f).RotateVector(PelvisBind));

		// --- the head turns to the play. Body +Y (their right) is world +X here.
		const FVector Target = Spec.LookAt + LookJitter;
		const float WantYaw = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(Target.X - SeatX), static_cast<float>(SeatY - Target.Y))) - BodyYaw;
		const float HeadYaw = FMath::Clamp(WantYaw, -55.f, 55.f);
		const float HeadPitch = Lean * 0.85f - 9.f + 4.f * J1;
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
			const FSnkMeshSection& Section = Body->Sections[S];
			if (Section.Positions.IsEmpty()) { continue; }
			int32 GroupIndex = SkinPick;   // skin, and the bare "glove" hands
			if (S == static_cast<int32>(ESnkBodySection::Top)) { GroupIndex = SnkCrowdNumSkins + TopPick; }
			else if (S == static_cast<int32>(ESnkBodySection::Suit)) { GroupIndex = SnkCrowdNumSkins + SnkCrowdNumTops + ShortsPick; }
			SnkCrowdAppend(Groups[GroupIndex], Section, &Palette, FTransform::Identity, ToWorld);
		}
		if (Head.IsValid() && Head->Sections.Num() > 0 && !Head->Sections[0].Positions.IsEmpty())
		{
			SnkCrowdAppend(Groups[SkinPick], Head->Sections[0], nullptr, BoneBody[Bone(ESnkBodyBone::Head)], ToWorld);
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
			const int32 C = G - SnkCrowdNumSkins;
			Cloth->SetVectorParameterValue(TEXT("Color"), C < SnkCrowdNumTops ? SnkCrowdTops[C] : SnkCrowdShorts[C - SnkCrowdNumTops]);
			Cloth->SetScalarParameterValue(TEXT("Roughness"), 0.9f);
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
