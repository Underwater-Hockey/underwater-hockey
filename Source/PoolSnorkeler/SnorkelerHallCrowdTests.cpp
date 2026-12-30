// Underwater Hockey - automation test for where the hall's spectators sit (SnorkelerHallCrowd::PickSeats,
// which is pure). No world, no meshes: run headless with
//   UnrealEditor-Cmd <uproject> -ExecCmds="Automation RunTests PoolSnorkeler.HallCrowd; Quit" -nullrhi
#include "Misc/AutomationTest.h"
#include "SnorkelerHallCrowd.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSnorkelerHallCrowdSeatsTest, "PoolSnorkeler.HallCrowd.Seats",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FSnorkelerHallCrowdSeatsTest::RunTest(const FString& /*Parameters*/)
{
	FSnorkelerHallCrowdSpec Spec;
	Spec.MinX = 520.0;
	Spec.MaxX = 4480.0;
	const int32 Slots = FMath::FloorToInt32((Spec.MaxX - Spec.MinX) / SnorkelerHallCrowd::SlotWidth);
	TestTrue(TEXT("the stand has seats"), Slots > 10);

	for (const int32 Count : { 1, 16, 34, 120, 5000 })
	{
		for (int32 Seed = 0; Seed < 12; ++Seed)
		{
			Spec.Count = Count;
			Spec.Seed = Seed * 100003;
			const TArray<SnorkelerHallCrowd::FSeat> Seats = SnorkelerHallCrowd::PickSeats(Spec);
			const FString What = FString::Printf(TEXT("count %d seed %d"), Count, Spec.Seed);
			TestTrue(What + TEXT(": somebody came"), Seats.Num() > 0);
			TestTrue(What + TEXT(": no more people than asked for"), Seats.Num() <= Count);
			TestTrue(What + TEXT(": at most half the stand"), Seats.Num() <= Spec.Tiers * Slots / 2);

			TSet<int32> Taken;
			bool bInside = true;
			for (const SnorkelerHallCrowd::FSeat& Seat : Seats)
			{
				bInside = bInside && Seat.Tier >= 0 && Seat.Tier < Spec.Tiers && Seat.Slot >= 0 && Seat.Slot < Slots;
				Taken.Add(Seat.Tier * Slots + Seat.Slot);
			}
			TestTrue(What + TEXT(": everybody inside the stand"), bInside);
			TestEqual(What + TEXT(": nobody shares a seat"), Taken.Num(), Seats.Num());

			// Groups keep an empty seat between them, so no unbroken row is longer than one group.
			int32 LongestRun = 0;
			for (int32 Tier = 0; Tier < Spec.Tiers; ++Tier)
			{
				int32 Run = 0;
				for (int32 Slot = 0; Slot < Slots; ++Slot)
				{
					Run = Taken.Contains(Tier * Slots + Slot) ? Run + 1 : 0;
					LongestRun = FMath::Max(LongestRun, Run);
				}
			}
			TestTrue(What + TEXT(": groups of at most five with a gap between them"), LongestRun <= 5);

			// The same spec seats the same crowd.
			const TArray<SnorkelerHallCrowd::FSeat> Again = SnorkelerHallCrowd::PickSeats(Spec);
			bool bSame = Again.Num() == Seats.Num();
			for (int32 I = 0; bSame && I < Seats.Num(); ++I) { bSame = Again[I].Tier == Seats[I].Tier && Again[I].Slot == Seats[I].Slot; }
			TestTrue(What + TEXT(": the same seed gives the same seats"), bSame);
		}
	}

	Spec.Count = 0;
	TestEqual(TEXT("nobody asked for, nobody seated"), SnorkelerHallCrowd::PickSeats(Spec).Num(), 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
