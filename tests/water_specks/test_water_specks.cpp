// Unit test for Source/PoolSnorkeler/SnorkelerWaterSpecksMath.h. Run by tests/test_water_specks.py.
#include "SnorkelerWaterSpecksMath.h"

#include <cstdio>
#include <vector>

namespace
{
	int Checks = 0, Failures = 0;

	void Check(bool bOk, const char* What)
	{
		++Checks;
		if (!bOk) { ++Failures; std::printf("FAIL: %s\n", What); }
	}

	// A tiny generator of our own, so the test's cameras do not share the specks' hash.
	struct FRng
	{
		std::uint64_t S = 0x1234567887654321ULL;
		double Next()
		{
			S ^= S << 13; S ^= S >> 7; S ^= S << 17;
			return static_cast<double>(S >> 11) / 9007199254740992.0;
		}
		double Range(double A, double B) { return A + (B - A) * Next(); }
	};

	double Distance(const SnorkelerSpecks::FVec3& A, const SnorkelerSpecks::FVec3& B)
	{
		const double X = A.X - B.X, Y = A.Y - B.Y, Z = A.Z - B.Z;
		return std::sqrt(X * X + Y * Y + Z * Z);
	}
}

int main()
{
	using namespace SnorkelerSpecks;
	const FField Field;
	const FWater Water{ 0.0, 5000.0, 0.0, 2500.0, -300.0, -10.0 };
	const std::uint32_t Count = 200;
	FRng Rng;

	bool bNearCamera = true, bInWater = true, bUnitRange = true, bNothingAtLens = true, bHiddenAtEdge = true;
	bool bStaysPut = true, bNoPopOnMove = true, bNoPopInTime = true, bCreeps = true, bSame = true, bAxisUnit = true;
	double SumVisible = 0.0, MaxVisibility = 0.0;
	int Samples = 0, SeenNearWall = 0;

	for (int Trial = 0; Trial < 400; ++Trial)
	{
		// Cameras all over the pool, including hard against the walls, the floor and the surface.
		const FVec3 Camera{ Rng.Range(1.0, 4999.0), Rng.Range(1.0, 2499.0), Rng.Range(-299.0, -11.0) };
		const double Seconds = Rng.Range(0.0, 3600.0);
		// A step a fast swimmer makes in one frame, and one a slow frame apart.
		const FVec3 Moved{ Camera.X + Rng.Range(-8.0, 8.0), Camera.Y + Rng.Range(-8.0, 8.0), Camera.Z };
		const double Later = Seconds + 1.0 / 30.0;

		for (std::uint32_t Index = 0; Index < Count; ++Index)
		{
			const FSpeck A = Evaluate(Field, Water, Index, Camera, Seconds);
			const FSpeck Again = Evaluate(Field, Water, Index, Camera, Seconds);
			const FSpeck B = Evaluate(Field, Water, Index, Moved, Seconds);
			const FSpeck C = Evaluate(Field, Water, Index, Camera, Later);

			bSame = bSame && A.Position.X == Again.Position.X && A.Position.Z == Again.Position.Z && A.Visibility == Again.Visibility;
			bUnitRange = bUnitRange && A.Visibility >= 0.0 && A.Visibility <= 1.0 && A.Size >= 0.0 && A.Size < 1.0;
			const double AxisLength = std::sqrt(A.SpinAxis.X * A.SpinAxis.X + A.SpinAxis.Y * A.SpinAxis.Y + A.SpinAxis.Z * A.SpinAxis.Z);
			bAxisUnit = bAxisUnit && std::fabs(AxisLength - 1.0) < 1e-9;

			// Drawn only within half a box of the camera...
			bNearCamera = bNearCamera
				&& std::fabs(A.Position.X - Camera.X) <= 0.5 * Field.BoxSize + 1e-6
				&& std::fabs(A.Position.Y - Camera.Y) <= 0.5 * Field.BoxSize + 1e-6;
			// ...and never showing where it is about to jump to the next repeat of the box.
			const double Edge = std::fmax(std::fabs(A.Position.X - Camera.X), std::fabs(A.Position.Y - Camera.Y)) / (0.5 * Field.BoxSize);
			if (Edge > 0.95) { bHiddenAtEdge = bHiddenAtEdge && A.Visibility == 0.0; }

			if (A.Visibility > 0.0)
			{
				bInWater = bInWater
					&& A.Position.X > Water.MinX && A.Position.X < Water.MaxX
					&& A.Position.Y > Water.MinY && A.Position.Y < Water.MaxY
					&& A.Position.Z > Water.FloorZ && A.Position.Z < Water.SurfaceZ;
				bNothingAtLens = bNothingAtLens && Distance(A.Position, Camera) > Field.NearFadeStart;
				const double ToWall = std::fmin(std::fmin(A.Position.X - Water.MinX, Water.MaxX - A.Position.X),
					std::fmin(A.Position.Y - Water.MinY, Water.MaxY - A.Position.Y));
				if (ToWall < 100.0) { ++SeenNearWall; }
			}

			// Moving the camera does not move a speck: either it is exactly where it was, or it went to
			// another repeat of the box, and then it was showing in neither place.
			const double Shift = Distance(A.Position, B.Position);
			if (Shift > 1e-6)
			{
				bStaysPut = bStaysPut && Shift > 0.5 * Field.BoxSize && A.Visibility == 0.0 && B.Visibility == 0.0;
			}
			// A camera step changes how much of any speck shows only a little (the near fade passing over it).
			bNoPopOnMove = bNoPopOnMove && std::fabs(A.Visibility - B.Visibility) < 0.5;

			// One frame later it has crept, not jumped, unless it was hidden at both ends.
			const double Crept = Distance(A.Position, C.Position);
			if (A.Visibility > 0.0 || C.Visibility > 0.0)
			{
				bCreeps = bCreeps && Crept < 5.0 / 30.0;   // under 5 cm/s
				bNoPopInTime = bNoPopInTime && std::fabs(A.Visibility - C.Visibility) < 0.05;
			}

			SumVisible += A.Visibility;
			MaxVisibility = std::fmax(MaxVisibility, A.Visibility);
			++Samples;
		}
	}

	Check(bSame, "the same inputs give the same speck");
	Check(bUnitRange, "visibility and size stay in 0..1");
	Check(bAxisUnit, "the spin axis is a unit vector");
	Check(bNearCamera, "every speck is drawn within half a box of the camera");
	Check(bHiddenAtEdge, "a speck at the edge of the box is hidden before it wraps");
	Check(bInWater, "a showing speck is inside the water");
	Check(bNothingAtLens, "no speck shows nearer the lens than the near fade");
	Check(bStaysPut, "moving the camera leaves a showing speck where it is in the world");
	Check(bNoPopOnMove, "a camera step never pops a speck in or out");
	Check(bCreeps, "a showing speck moves slower than 5 cm/s");
	Check(bNoPopInTime, "a speck does not pop in or out from one frame to the next");
	Check(MaxVisibility > 0.99, "some specks show at full size");
	std::printf("share of the field showing: %.2f\n", SumVisible / Samples);
	Check(SumVisible / Samples > 0.25 && SumVisible / Samples < 0.85, "neither nearly none nor nearly all of the field shows at any time");
	Check(SeenNearWall > 0, "specks still show near a wall");

	// Two specks are not the same speck, and the field is spread through the box and the depth.
	{
		const FVec3 Camera{ 2500.0, 1250.0, -150.0 };
		double MinZ = 0.0, MaxZ = -1000.0, MeanDx = 0.0;
		bool bDistinct = true;
		std::vector<FSpeck> All;
		for (std::uint32_t Index = 0; Index < Count; ++Index)
		{
			All.push_back(Evaluate(Field, Water, Index, Camera, 12.0));
			MinZ = std::fmin(MinZ, All.back().Position.Z);
			MaxZ = std::fmax(MaxZ, All.back().Position.Z);
			MeanDx += (All.back().Position.X - Camera.X) / Count;
		}
		for (std::uint32_t I = 1; I < Count; ++I) { bDistinct = bDistinct && Distance(All[I].Position, All[I - 1].Position) > 1e-3; }
		Check(bDistinct, "neighbouring specks are in different places");
		Check(MinZ < -250.0 && MaxZ > -60.0, "specks fill the water from near the floor to near the surface");
		Check(std::fabs(MeanDx) < 0.15 * Field.BoxSize, "the field is centred on the camera");
	}

	std::printf("%d checks, %d failures\n", Checks, Failures);
	return Failures == 0 ? 0 : 1;
}
