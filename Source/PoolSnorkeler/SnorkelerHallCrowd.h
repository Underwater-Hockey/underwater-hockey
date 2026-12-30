#pragma once

#include "CoreMinimal.h"

class AActor;
class UMaterialInterface;
class UProceduralMeshComponent;
class USceneComponent;

/** Where the spectators of the indoor hall sit: a stepped stand along the north wall. Tier T is a
    tread whose top is at FloorZ + (T + 1) * TierHeight, running back from Y = FrontY + T * TierDepth,
    with a seat bench BenchDepth deep and BenchHeight high along the back of it. People sit on the
    bench facing -Y with their feet on the same tread. */
struct FSnorkelerHallCrowdSpec
{
	double MinX = 0.0;
	double MaxX = 0.0;
	double FrontY = 0.0;
	double FloorZ = 0.0;
	double TierDepth = 150.0;
	double TierHeight = 60.0;
	int32 Tiers = 6;
	double BenchDepth = 45.0;
	double BenchHeight = 42.0;
	/** People to seat. They come in small groups with empty bench between them. */
	int32 Count = 0;
	int32 Seed = 1;
	/** What they look toward (the middle of the pitch), give or take. */
	FVector LookAt = FVector::ZeroVector;
	/** Body mesh detail, as FSnkBodyBuildOptions::Tier (1 or 2). */
	int32 MeshTier = 2;
	/** M_Skin (optional) and M_Plastic. Without M_Skin the skin is tinted plastic. */
	UMaterialInterface* SkinBase = nullptr;
	UMaterialInterface* ClothBase = nullptr;
};

struct FSnorkelerHallCrowdStats
{
	int32 People = 0;
	int32 Triangles = 0;
	int32 Sections = 0;
};

namespace SnorkelerHallCrowd
{
	/** One seat: bench slot Slot (SlotWidth apart from Spec.MinX) on tier Tier. */
	struct FSeat
	{
		int32 Tier = 0;
		int32 Slot = 0;
	};
	constexpr double SlotWidth = 64.0;

	/** Picks the seats: groups of one to five side by side, an empty seat between groups, nobody twice on a seat, nobody outside the
	    stand, the middle tiers fuller than the first and the last. Pure, so it can be reasoned about and
	    reused; the same Spec gives the same seats. */
	TArray<FSeat> PickSeats(const FSnorkelerHallCrowdSpec& Spec);

	/** Builds every spectator into ONE static procedural mesh (a section per skin tone and per clothing
	    colour, so a full stand costs the same draw calls as one person) attached to Parent. The people
	    are the game's own generated body and head, posed sitting; nothing ticks afterwards. Returns null
	    when nothing can be drawn (no renderer, no seats, no body mesh). */
	UProceduralMeshComponent* Build(AActor* Owner, USceneComponent* Parent, const FSnorkelerHallCrowdSpec& Spec,
		FSnorkelerHallCrowdStats* OutStats = nullptr);
}
