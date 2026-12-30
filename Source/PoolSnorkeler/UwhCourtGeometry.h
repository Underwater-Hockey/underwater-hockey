// Underwater Hockey - single source of truth for pool and court geometry.
// Engine-free plain C++17 so gameplay, AI, referees, playbook, scenario editor,
// replays, sim harness, and standalone unit tests all read the exact same numbers.
//
// CMAS reference: International Rules for Underwater Hockey, Rules of Play,
// Version 13.0 (February 2025):
//   - Section 1.1.2: playing area 21-25 m long x 12-15 m wide.
//     * Standard: 25 x 15 m (2500 x 1500 cm)
//     * Club:     21 x 12 m (2100 x 1200 cm), same centre (2500, 1250)
//   - Section 1.1.7-1.1.10 (fixed, do NOT scale with court size):
//     * 3 m solid goal area semi-circle, 6 m dotted penalty shot semi-circle,
//       penalty spot on the 3 m arc apex, 1 m corner arcs, centre spot at centre.
//   - Section 2.3 (fixed, does NOT scale):
//     * 3 m goal trough centred on each end line.
//   - Volume 1 / Section 15.2 (fixed, does NOT scale):
//     * Team substitution area 5 m from defending end line, 5 m long, 3 m deep
//       outside the sideline kerb (10 cm gap for the 8 cm kerb).
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>

namespace UwhCourt
{

enum class ECourtSize : uint8_t
{
	Standard = 0, // 25 x 15 m (CMAS championship maximum)
	Club     = 1, // 21 x 12 m (CMAS club minimum)
};

struct Vec3
{
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
};

struct Box3
{
	Vec3 min;
	Vec3 max;

	double LengthX() const { return max.x - min.x; }
	double WidthY() const  { return max.y - min.y; }
	double HeightZ() const { return max.z - min.z; }

	Vec3 Center() const
	{
		return Vec3{
			0.5 * (min.x + max.x),
			0.5 * (min.y + max.y),
			0.5 * (min.z + max.z)
		};
	}

	bool ContainsXY(double px, double py) const
	{
		return px >= min.x && px <= max.x && py >= min.y && py <= max.y;
	}
};

struct CourtGeometry
{
	ECourtSize size = ECourtSize::Standard;
	const char* id = "standard";

	// Pool water volume (50 x 25 m FR pool, floor -300 cm, surface -10 cm).
	Box3 pool;

	// Playing area (goal line to goal line, sideline to sideline).
	Box3 court;

	// Kerb inner boundary (36 cm behind each goal line to enclose the troughs,
	// flush with the sidelines).
	Box3 arena;

	// Goal lines & fixed CMAS goal geometry (cm).
	double west_goal_x = 1250.0;
	double east_goal_x = 3750.0;
	double goal_y = 1250.0;
	double goal_width = 300.0;          // 3 m trough (CMAS 2.3)
	double goal_trough_offset = 36.0;   // kerb inner face offset behind goal line
	double goal_trigger_inset = 17.25;  // trigger centre outward from goal line
	Vec3   goal_trigger_extent{ 17.0, 150.0, 12.0 };
	Box3   west_goal_box;
	Box3   east_goal_box;

	// Fixed CMAS floor markings (cm; do NOT scale with court size).
	double goal_arc_radius = 300.0;     // 3 m solid semi-circle (CMAS 1.1.7)
	double penalty_arc_radius = 600.0;  // 6 m dashed semi-circle (CMAS 1.1.7)
	double corner_arc_radius = 100.0;   // 1 m corner arc (CMAS 1.1.10)
	Vec3   centre_spot{ 2500.0, 1250.0, -300.0 };
	Vec3   west_penalty_spot{ 1550.0, 1250.0, -300.0 };
	Vec3   east_penalty_spot{ 3450.0, 1250.0, -300.0 };

	// Restart spots & park spot (cm).
	double arena_wall_inset = 150.0;
	double white_restart_x = 1364.0;
	double black_restart_x = 3636.0;
	double default_restart_y = 1375.0;  // centre of lane 5 (pool mid Y + 125)
	Vec3   human_park_spot{ 600.0, 1250.0, -65.0 };

	// Default north-side substitution boxes (CMAS Vol. 1 / 15.2).
	Box3 white_sub_box;
	Box3 black_sub_box;

	double CourtLength() const { return court.LengthX(); }
	double CourtWidth() const  { return court.WidthY(); }
	double FloorZ() const      { return pool.min.z; }
	double SurfaceZ() const    { return pool.max.z; }

	double GoalX(bool bBlackTeam) const
	{
		return bBlackTeam ? east_goal_x : west_goal_x;
	}

	double RestartX(bool bBlackTeam) const
	{
		return bBlackTeam ? black_restart_x : white_restart_x;
	}

	Box3 SubBox(bool bBlackTeam, bool bNorthSide = true,
	            double startFromGoal = 500.0, double length = 500.0,
	            double depth = 300.0, double gap = 10.0) const
	{
		const double gx = bBlackTeam ? east_goal_x : west_goal_x;
		const double toward = bBlackTeam ? -1.0 : 1.0;
		const double xa = gx + toward * std::max(0.0, startFromGoal);
		const double xb = xa + toward * std::max(50.0, length);
		const double d = std::max(80.0, depth);
		const double g = std::max(0.0, gap);

		double ya = bNorthSide ? (arena.max.y + g) : (arena.min.y - g);
		double yb = bNorthSide ? (ya + d) : (ya - d);
		if (bNorthSide && yb > pool.max.y)
		{
			yb = pool.max.y;
			ya = std::min(ya, yb - d);
		}
		if (!bNorthSide && yb < pool.min.y)
		{
			yb = pool.min.y;
			ya = std::max(ya, yb + d);
		}
		return Box3{
			Vec3{ std::min(xa, xb), std::min(ya, yb), pool.min.z },
			Vec3{ std::max(xa, xb), std::max(ya, yb), pool.max.z }
		};
	}
};

inline const char* CourtSizeId(ECourtSize size)
{
	return (size == ECourtSize::Club) ? "club" : "standard";
}

inline bool ParseCourtSize(const std::string& raw, ECourtSize& out)
{
	std::string s;
	s.reserve(raw.size());
	for (unsigned char c : raw)
	{
		if (!std::isspace(c))
		{
			s.push_back(static_cast<char>(std::tolower(c)));
		}
	}
	if (s.empty() || s == "standard" || s == "std" || s == "25x15" || s == "25x15m")
	{
		out = ECourtSize::Standard;
		return true;
	}
	if (s == "club" || s == "21x12" || s == "21x12m")
	{
		out = ECourtSize::Club;
		return true;
	}
	return false;
}

inline CourtGeometry MakeCourtGeometry(ECourtSize size)
{
	CourtGeometry g;
	g.size = size;
	g.id = CourtSizeId(size);

	g.pool = Box3{ Vec3{ 0.0, 0.0, -300.0 }, Vec3{ 5000.0, 2500.0, -10.0 } };

	const double cx = 0.5 * (g.pool.min.x + g.pool.max.x); // 2500
	const double cy = 0.5 * (g.pool.min.y + g.pool.max.y); // 1250
	const double len = (size == ECourtSize::Club) ? 2100.0 : 2500.0;
	const double wid = (size == ECourtSize::Club) ? 1200.0 : 1500.0;

	const double x0 = cx - 0.5 * len; // 1250 (standard) / 1450 (club)
	const double x1 = cx + 0.5 * len; // 3750 (standard) / 3550 (club)
	const double y0 = cy - 0.5 * wid; //  500 (standard) /  650 (club)
	const double y1 = cy + 0.5 * wid; // 2000 (standard) / 1850 (club)

	g.court = Box3{ Vec3{ x0, y0, g.pool.min.z }, Vec3{ x1, y1, g.pool.max.z } };

	g.goal_trough_offset = 36.0;
	g.arena = Box3{
		Vec3{ x0 - g.goal_trough_offset, y0, g.pool.min.z },
		Vec3{ x1 + g.goal_trough_offset, y1, g.pool.max.z }
	};

	g.west_goal_x = x0;
	g.east_goal_x = x1;
	g.goal_y = cy;
	g.goal_width = 300.0;
	g.goal_trigger_inset = 17.25;
	g.goal_trigger_extent = Vec3{ 17.0, 150.0, 12.0 };

	const double wcx = x0 - g.goal_trigger_inset;
	const double ecx = x1 + g.goal_trigger_inset;
	const double trig_z = g.pool.min.z + g.goal_trigger_extent.z;
	g.west_goal_box = Box3{
		Vec3{ wcx - g.goal_trigger_extent.x, cy - g.goal_trigger_extent.y, trig_z - g.goal_trigger_extent.z },
		Vec3{ wcx + g.goal_trigger_extent.x, cy + g.goal_trigger_extent.y, trig_z + g.goal_trigger_extent.z }
	};
	g.east_goal_box = Box3{
		Vec3{ ecx - g.goal_trigger_extent.x, cy - g.goal_trigger_extent.y, trig_z - g.goal_trigger_extent.z },
		Vec3{ ecx + g.goal_trigger_extent.x, cy + g.goal_trigger_extent.y, trig_z + g.goal_trigger_extent.z }
	};

	g.goal_arc_radius = 300.0;
	g.penalty_arc_radius = 600.0;
	g.corner_arc_radius = 100.0;
	g.centre_spot = Vec3{ cx, cy, g.pool.min.z };
	g.west_penalty_spot = Vec3{ x0 + g.goal_arc_radius, cy, g.pool.min.z };
	g.east_penalty_spot = Vec3{ x1 - g.goal_arc_radius, cy, g.pool.min.z };

	g.arena_wall_inset = 150.0;
	g.white_restart_x = g.arena.min.x + g.arena_wall_inset;
	g.black_restart_x = g.arena.max.x - g.arena_wall_inset;
	g.default_restart_y = cy + 125.0; // 1375 (centre of lane 5)
	g.human_park_spot = Vec3{ 600.0, cy, -65.0 };

	g.white_sub_box = g.SubBox(false, true);
	g.black_sub_box = g.SubBox(true, true);

	return g;
}

} // namespace UwhCourt
