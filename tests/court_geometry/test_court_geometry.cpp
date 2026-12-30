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

	// 3. ParseCourtSize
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
	}

	std::printf("court_geometry_cpp: %d checks, %d failures\n", g_checks, g_fails);
	return g_fails ? 1 : 0;
}
