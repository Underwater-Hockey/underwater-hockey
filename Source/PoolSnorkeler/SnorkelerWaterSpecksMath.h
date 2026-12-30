// Underwater Hockey - where the suspended specks in the water are, as plain C++17 with no Unreal types,
// so tests/test_water_specks.py can compile and check it without the engine.
//
// Even a well-filtered pool carries a little fine matter (lint, skin, dust), and a diver sees the
// nearest of it drift past the mask. It is the cue that says "I am moving through water" when the
// floor and the walls are too far away to show it. The field here is a box of specks that repeats in X
// and Y: each speck has a home in the box, and it is drawn at whichever repeat of that home is nearest
// the camera. So a speck stays where it is in the world while the camera swims past it, and only the
// set of specks being drawn follows the camera. A speck is shrunk to nothing before it reaches the
// edge of the box, so the jump to the next repeat is never seen, and shrunk to nothing close to the
// lens, so none can grow into a blob across the view. Design and budget: docs/water_specks.md.
#pragma once

#include <cmath>
#include <cstdint>

namespace SnorkelerSpecks
{
	struct FVec3
	{
		double X = 0.0, Y = 0.0, Z = 0.0;
	};

	/** The water the specks may be drawn in. */
	struct FWater
	{
		double MinX = 0.0, MaxX = 0.0, MinY = 0.0, MaxY = 0.0;
		double FloorZ = 0.0, SurfaceZ = 0.0;
	};

	struct FField
	{
		/** Side of the repeating box in X and Y, cm. Specks are drawn at most half of this from the camera. */
		double BoxSize = 500.0;
		/** A speck nearer the lens than NearFadeStart is not drawn; it is full size from NearFadeEnd. */
		double NearFadeStart = 25.0, NearFadeEnd = 80.0;
		/** Fractions of the half box (largest of |dx|, |dy|) over which a speck shrinks away before it wraps. */
		double EdgeFadeStart = 0.70, EdgeFadeEnd = 0.94;
		/** Kept clear of the floor and the surface, and where the fade toward a wall ends, cm. */
		double Margin = 6.0;
		/** How far a speck wanders round its home (cm), and the common slow drift of the water (cm/s). */
		double WanderAmplitude = 3.0;
		double DriftSpeed = 1.0;
		std::uint32_t Seed = 20261;
	};

	struct FSpeck
	{
		FVec3 Position;          // world, cm
		double Visibility = 0.0; // 0 = not drawn .. 1 = full size
		double Size = 0.0;       // 0..1, this speck's own size between the smallest and the largest
		double Spin = 0.0;       // radians about SpinAxis at this time
		FVec3 SpinAxis;          // unit
	};

	inline std::uint32_t Hash(std::uint32_t V)
	{
		V ^= V >> 16; V *= 0x7feb352dU;
		V ^= V >> 15; V *= 0x846ca68bU;
		V ^= V >> 16;
		return V;
	}

	/** A fixed number in [0, 1) for speck Index and one of its properties. */
	inline double Unit(std::uint32_t Seed, std::uint32_t Index, std::uint32_t Property)
	{
		const std::uint32_t H = Hash(Hash(Seed ^ (Index * 0x9e3779b9U)) + Property * 0x85ebca6bU);
		return static_cast<double>(H >> 8) / 16777216.0;
	}

	inline double SmoothStep(double A, double B, double V)
	{
		if (B <= A) { return V >= B ? 1.0 : 0.0; }
		double T = (V - A) / (B - A);
		T = T < 0.0 ? 0.0 : (T > 1.0 ? 1.0 : T);
		return T * T * (3.0 - 2.0 * T);
	}

	/** The value congruent to Home (mod Box) that is nearest Centre. */
	inline double WrapNear(double Home, double Centre, double Box)
	{
		return Home + Box * std::floor((Centre - Home) / Box + 0.5);
	}

	inline FSpeck Evaluate(const FField& Field, const FWater& Water, std::uint32_t Index, const FVec3& Camera, double Seconds)
	{
		const double TwoPi = 6.283185307179586;
		const auto U = [&Field, Index](std::uint32_t Property) { return Unit(Field.Seed, Index, Property); };

		FSpeck Out;
		Out.Size = U(3);

		// Home, a slow wander round it (three unrelated periods of 7..16 s), and the drift everything shares.
		const double DriftHeading = TwoPi * Unit(Field.Seed, 0xffffffU, 1);
		double Px = U(0) * Field.BoxSize + Field.DriftSpeed * std::cos(DriftHeading) * Seconds;
		double Py = U(1) * Field.BoxSize + Field.DriftSpeed * std::sin(DriftHeading) * Seconds;
		const double Lo = Water.FloorZ + Field.Margin, Hi = Water.SurfaceZ - Field.Margin;
		double Pz = Lo + (Hi - Lo) * U(2);
		Px += Field.WanderAmplitude * std::sin(TwoPi * (Seconds / (7.0 + 9.0 * U(4)) + U(5)));
		Py += Field.WanderAmplitude * std::sin(TwoPi * (Seconds / (7.0 + 9.0 * U(6)) + U(7)));
		Pz += 0.5 * Field.WanderAmplitude * std::sin(TwoPi * (Seconds / (7.0 + 9.0 * U(8)) + U(9)));
		Pz = Pz < Lo ? Lo : (Pz > Hi ? Hi : Pz);

		Out.Position.X = WrapNear(Px, Camera.X, Field.BoxSize);
		Out.Position.Y = WrapNear(Py, Camera.Y, Field.BoxSize);
		Out.Position.Z = Pz;

		// A slow tumble, so a flake catches the light now and then.
		const double Az = 2.0 * U(10) - 1.0, Aa = TwoPi * U(11), Ar = std::sqrt(1.0 - Az * Az);
		Out.SpinAxis = FVec3{ Ar * std::cos(Aa), Ar * std::sin(Aa), Az };
		Out.Spin = TwoPi * (U(12) + Seconds / (5.0 + 10.0 * U(13)));

		const double Dx = Out.Position.X - Camera.X, Dy = Out.Position.Y - Camera.Y, Dz = Out.Position.Z - Camera.Z;
		const double Distance = std::sqrt(Dx * Dx + Dy * Dy + Dz * Dz);
		const double Edge = std::fmax(std::fabs(Dx), std::fabs(Dy)) / (0.5 * Field.BoxSize);
		// Nothing is drawn in a wall: a speck that drifts toward one shrinks away over the last 20 cm.
		const double Inside = std::fmin(
			std::fmin(Out.Position.X - Water.MinX, Water.MaxX - Out.Position.X),
			std::fmin(Out.Position.Y - Water.MinY, Water.MaxY - Out.Position.Y)) - Field.Margin;
		Out.Visibility = SmoothStep(Field.NearFadeStart, Field.NearFadeEnd, Distance)
			* (1.0 - SmoothStep(Field.EdgeFadeStart, Field.EdgeFadeEnd, Edge))
			* SmoothStep(0.0, 20.0, Inside);
		return Out;
	}
}
