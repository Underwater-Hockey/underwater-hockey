// Engine-free C++17 unit tests for Source/PoolSnorkeler/UwhCourtGeometry.h.
#include "UwhCourtGeometry.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

static int g_checks = 0;
static int g_fails = 0;

#define CHECK(cond) do { \
	++g_checks; \
	if (!(cond)) { \
		++g_fails; \
		std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #cond); \
	} \
} while (0)

#define CHECK_NEAR(a, b, tol) CHECK(std::fabs((a) - (b)) <= (tol))

int main()
{
	using namespace UwhCourt;

	// 1. Standard court (25 x 15 m): every value must match the shipped constants verbatim.
	{
		const CourtGeometry s = MakeCourtGeometry(ECourtSize::Standard);
		CHECK(s.size == ECourtSize::Standard);
		CHECK(std::strcmp(s.id, "standard") == 0);

		CHECK_NEAR(s.pool.min.x, 0.0, 1e-9);
		CHECK_NEAR(s.pool.min.y, 0.0, 1e-9);
		CHECK_NEAR(s.pool.min.z, -300.0, 1e-9);
		CHECK_NEAR(s.pool.max.x, 5000.0, 1e-9);
		CHECK_NEAR(s.pool.max.y, 2500.0, 1e-9);
		CHECK_NEAR(s.pool.max.z, -10.0, 1e-9);

		CHECK_NEAR(s.court.min.x, 1250.0, 1e-9);
		CHECK_NEAR(s.court.min.y, 500.0, 1e-9);
		CHECK_NEAR(s.court.max.x, 3750.0, 1e-9);
		CHECK_NEAR(s.court.max.y, 2000.0, 1e-9);
		CHECK_NEAR(s.CourtLength(), 2500.0, 1e-9);
		CHECK_NEAR(s.CourtWidth(), 1500.0, 1e-9);

		CHECK_NEAR(s.arena.min.x, 1214.0, 1e-9);
		CHECK_NEAR(s.arena.min.y, 500.0, 1e-9);
		CHECK_NEAR(s.arena.max.x, 3786.0, 1e-9);
		CHECK_NEAR(s.arena.max.y, 2000.0, 1e-9);

		CHECK_NEAR(s.west_goal_x, 1250.0, 1e-9);
		CHECK_NEAR(s.east_goal_x, 3750.0, 1e-9);
		CHECK_NEAR(s.goal_y, 1250.0, 1e-9);
		CHECK_NEAR(s.goal_width, 300.0, 1e-9);
		CHECK_NEAR(s.west_goal_box.Center().x, 1232.75, 1e-9);
		CHECK_NEAR(s.east_goal_box.Center().x, 3767.25, 1e-9);
		CHECK_NEAR(s.west_goal_box.WidthY(), 300.0, 1e-9);
		CHECK_NEAR(s.east_goal_box.WidthY(), 300.0, 1e-9);

		CHECK_NEAR(s.centre_spot.x, 2500.0, 1e-9);
		CHECK_NEAR(s.centre_spot.y, 1250.0, 1e-9);
		CHECK_NEAR(s.west_penalty_spot.x, 1550.0, 1e-9);
		CHECK_NEAR(s.east_penalty_spot.x, 3450.0, 1e-9);
		CHECK_NEAR(s.goal_arc_radius, 300.0, 1e-9);
		CHECK_NEAR(s.penalty_arc_radius, 600.0, 1e-9);
		CHECK_NEAR(s.corner_arc_radius, 100.0, 1e-9);

		CHECK_NEAR(s.white_restart_x, 1364.0, 1e-9);
		CHECK_NEAR(s.black_restart_x, 3636.0, 1e-9);
		CHECK_NEAR(s.default_restart_y, 1375.0, 1e-9);

		CHECK_NEAR(s.white_sub_box.min.x, 1750.0, 1e-9);
		CHECK_NEAR(s.white_sub_box.max.x, 2250.0, 1e-9);
		CHECK_NEAR(s.white_sub_box.min.y, 2010.0, 1e-9);
		CHECK_NEAR(s.white_sub_box.max.y, 2310.0, 1e-9);
		CHECK_NEAR(s.black_sub_box.min.x, 2750.0, 1e-9);
		CHECK_NEAR(s.black_sub_box.max.x, 3250.0, 1e-9);
		CHECK_NEAR(s.black_sub_box.min.y, 2010.0, 1e-9);
		CHECK_NEAR(s.black_sub_box.max.y, 2310.0, 1e-9);
	}

	// 2. Club court (21 x 12 m): same centre, CMAS fixed markings & 3 m goals do not scale.
	{
		const CourtGeometry c = MakeCourtGeometry(ECourtSize::Club);
		CHECK(c.size == ECourtSize::Club);
		CHECK(std::strcmp(c.id, "club") == 0);

		CHECK_NEAR(c.court.min.x, 1450.0, 1e-9);
		CHECK_NEAR(c.court.min.y, 650.0, 1e-9);
		CHECK_NEAR(c.court.max.x, 3550.0, 1e-9);
		CHECK_NEAR(c.court.max.y, 1850.0, 1e-9);
		CHECK_NEAR(c.CourtLength(), 2100.0, 1e-9);
		CHECK_NEAR(c.CourtWidth(), 1200.0, 1e-9);
		CHECK_NEAR(c.court.Center().x, 2500.0, 1e-9);
		CHECK_NEAR(c.court.Center().y, 1250.0, 1e-9);

		CHECK_NEAR(c.arena.min.x, 1414.0, 1e-9);
		CHECK_NEAR(c.arena.min.y, 650.0, 1e-9);
		CHECK_NEAR(c.arena.max.x, 3586.0, 1e-9);
		CHECK_NEAR(c.arena.max.y, 1850.0, 1e-9);

		CHECK_NEAR(c.west_goal_x, 1450.0, 1e-9);
		CHECK_NEAR(c.east_goal_x, 3550.0, 1e-9);
		CHECK_NEAR(c.goal_width, 300.0, 1e-9);
		CHECK_NEAR(c.west_goal_box.Center().x, 1432.75, 1e-9);
		CHECK_NEAR(c.east_goal_box.Center().x, 3567.25, 1e-9);
		CHECK_NEAR(c.west_goal_box.WidthY(), 300.0, 1e-9);
		CHECK_NEAR(c.east_goal_box.WidthY(), 300.0, 1e-9);

		// Fixed CMAS markings (do not scale)
		CHECK_NEAR(c.goal_arc_radius, 300.0, 1e-9);
		CHECK_NEAR(c.penalty_arc_radius, 600.0, 1e-9);
		CHECK_NEAR(c.corner_arc_radius, 100.0, 1e-9);
		CHECK_NEAR(c.west_penalty_spot.x, 1750.0, 1e-9);
		CHECK_NEAR(c.east_penalty_spot.x, 3250.0, 1e-9);
		CHECK_NEAR(c.centre_spot.x, 2500.0, 1e-9);
		CHECK_NEAR(c.centre_spot.y, 1250.0, 1e-9);

		// Restarts inside club arena
		CHECK_NEAR(c.white_restart_x, 1564.0, 1e-9);
		CHECK_NEAR(c.black_restart_x, 3436.0, 1e-9);
		CHECK(c.arena.ContainsXY(c.white_restart_x, c.default_restart_y));
		CHECK(c.arena.ContainsXY(c.black_restart_x, c.default_restart_y));

		// Substitution boxes: 5 m from end line, 5 m long, non-overlapping and inside pool
		CHECK_NEAR(c.white_sub_box.min.x, 1950.0, 1e-9);
		CHECK_NEAR(c.white_sub_box.max.x, 2450.0, 1e-9);
		CHECK_NEAR(c.white_sub_box.min.y, 1860.0, 1e-9);
		CHECK_NEAR(c.white_sub_box.max.y, 2160.0, 1e-9);
		CHECK_NEAR(c.black_sub_box.min.x, 2550.0, 1e-9);
		CHECK_NEAR(c.black_sub_box.max.x, 3050.0, 1e-9);
		CHECK(c.white_sub_box.max.x < c.black_sub_box.min.x);
		CHECK(c.pool.ContainsXY(c.white_sub_box.min.x, c.white_sub_box.max.y));
		CHECK(c.pool.ContainsXY(c.black_sub_box.max.x, c.black_sub_box.max.y));

		// Entire club court + arena + goal boxes sit strictly inside standard court/pool
		CHECK(c.pool.ContainsXY(c.arena.min.x, c.arena.min.y));
		CHECK(c.pool.ContainsXY(c.arena.max.x, c.arena.max.y));
		CHECK(c.arena.ContainsXY(c.west_goal_box.min.x, c.west_goal_box.min.y));
		CHECK(c.arena.ContainsXY(c.east_goal_box.max.x, c.east_goal_box.max.y));
	}

	// 3. ParseCourtSize & ParsePoolSize
	{
		ECourtSize sz = ECourtSize::Club;
		CHECK(ParseCourtSize("", sz) && sz == ECourtSize::Standard);
		CHECK(ParseCourtSize("standard", sz) && sz == ECourtSize::Standard);
		CHECK(ParseCourtSize("STANDARD", sz) && sz == ECourtSize::Standard);
		CHECK(ParseCourtSize("25x15", sz) && sz == ECourtSize::Standard);
		CHECK(ParseCourtSize("club", sz) && sz == ECourtSize::Club);
		CHECK(ParseCourtSize(" Club ", sz) && sz == ECourtSize::Club);
		CHECK(ParseCourtSize("21x12", sz) && sz == ECourtSize::Club);
		CHECK(!ParseCourtSize("olympic", sz));
		CHECK(!ParseCourtSize("10x10", sz));

		EPoolSize ps = EPoolSize::Pool25m;
		CHECK(ParsePoolSize("", ps) && ps == EPoolSize::Pool50m);
		CHECK(ParsePoolSize("50m", ps) && ps == EPoolSize::Pool50m);
		CHECK(ParsePoolSize("50", ps) && ps == EPoolSize::Pool50m);
		CHECK(ParsePoolSize("olympic", ps) && ps == EPoolSize::Pool50m);
		CHECK(ParsePoolSize("25m", ps) && ps == EPoolSize::Pool25m);
		CHECK(ParsePoolSize(" 25 ", ps) && ps == EPoolSize::Pool25m);
		CHECK(ParsePoolSize("short", ps) && ps == EPoolSize::Pool25m);
		CHECK(!ParsePoolSize("33m", ps));
		CHECK(EffectiveCourtSize(EPoolSize::Pool25m, ECourtSize::Standard) == ECourtSize::Club);
		CHECK(EffectiveCourtSize(EPoolSize::Pool25m, ECourtSize::Club) == ECourtSize::Club);
		CHECK(EffectiveCourtSize(EPoolSize::Pool50m, ECourtSize::Standard) == ECourtSize::Standard);
	}

	// 4. 25 m club pool (25 x 16 m, 6 lanes x 2.5 m + 0.5 m side margins, club court only).
	{
		const CourtGeometry p25 = MakeCourtGeometry(ECourtSize::Standard, EPoolSize::Pool25m);
		CHECK(p25.pool_size == EPoolSize::Pool25m);
		CHECK(std::strcmp(p25.pool_id, "25m") == 0);
		CHECK(p25.size == ECourtSize::Club); // Standard coerced to Club in 25 m pool
		CHECK(std::strcmp(p25.id, "club") == 0);

		CHECK_NEAR(p25.pool.min.x, 1250.0, 1e-9);
		CHECK_NEAR(p25.pool.max.x, 3750.0, 1e-9);
		CHECK_NEAR(p25.pool.min.y, 590.0, 1e-9);
		CHECK_NEAR(p25.pool.max.y, 2190.0, 1e-9);
		CHECK_NEAR(p25.PoolLength(), 2500.0, 1e-9);
		CHECK_NEAR(p25.PoolWidth(), 1600.0, 1e-9);
		CHECK(p25.lane_count == 6);
		CHECK_NEAR(p25.lane_width, 250.0, 1e-9);
		CHECK_NEAR(p25.lane_side_margin, 50.0, 1e-9);
		CHECK_NEAR(p25.LaneCentreY(0), 765.0, 1e-9);
		CHECK_NEAR(p25.LaneCentreY(5), 2015.0, 1e-9);
		CHECK_NEAR(p25.lane_side_margin * 2.0 + p25.lane_count * p25.lane_width, p25.PoolWidth(), 1e-9);

		// Club court & arena unchanged, with room behind kerbs (outer X 1406 / 3594, south Y 642)
		CHECK_NEAR(p25.court.min.x, 1450.0, 1e-9);
		CHECK_NEAR(p25.court.max.x, 3550.0, 1e-9);
		CHECK_NEAR(p25.court.min.y, 650.0, 1e-9);
		CHECK_NEAR(p25.court.max.y, 1850.0, 1e-9);
		CHECK(p25.arena.min.x - 8.0 > p25.pool.min.x + 100.0);
		CHECK(p25.pool.max.x - (p25.arena.max.x + 8.0) > 100.0);
		CHECK(p25.arena.min.y - 8.0 > p25.pool.min.y + 40.0);

		// Sub boxes stay completely in the water (Y 1860..2160 inside Y 590..2190)
		CHECK(p25.pool.ContainsXY(p25.white_sub_box.min.x, p25.white_sub_box.max.y));
		CHECK(p25.pool.ContainsXY(p25.black_sub_box.max.x, p25.black_sub_box.max.y));
		CHECK_NEAR(p25.white_sub_box.max.y, 2160.0, 1e-9);

		// Human park spot inside 25 m pool, clear of court
		CHECK(p25.pool.ContainsXY(p25.human_park_spot.x, p25.human_park_spot.y));
		CHECK(!p25.arena.ContainsXY(p25.human_park_spot.x, p25.human_park_spot.y));

		// Belt camera inside 25 m pool, covering both goals
		CHECK(p25.belt_min_x > p25.pool.min.x && p25.belt_min_x < p25.west_goal_x);
		CHECK(p25.belt_max_x < p25.pool.max.x && p25.belt_max_x > p25.east_goal_x);
		CHECK_NEAR(p25.belt_y, 616.0, 1e-6);
		CHECK(p25.belt_y - 16.0 > p25.pool.min.y);
		CHECK(p25.belt_y + 16.0 < p25.court.min.y - 8.0);

		// Deck fixtures sit south of the 25 m south wall (Y = 590)
		CHECK_NEAR(p25.ref_table_spot.y, 320.0, 1e-9);
		CHECK_NEAR(p25.signal_station_spot.y, 590.0, 1e-9);
		CHECK(p25.reserved_deck_box.max.y < p25.pool.min.y);
	}

	std::printf("court_geometry_cpp: %d checks, %d failures\n", g_checks, g_fails);
	return g_fails ? 1 : 0;
}
