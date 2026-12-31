// Underwater Hockey - engine-free C++17 unit tests for Source/PoolSnorkeler/UwhReplay.*.
// Built and run by tests/test_replay.py (no Unreal Engine required).
#include "UwhReplay.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{
	int g_checks = 0;
	int g_failures = 0;

	void Check(bool cond, const char* name)
	{
		++g_checks;
		if (!cond)
		{
			++g_failures;
			std::fprintf(stderr, "FAIL: %s\n", name);
		}
	}

	bool Near(double a, double b, double eps = 1e-3)
	{
		return std::fabs(a - b) <= eps;
	}

	void TestAngles()
	{
		Check(Near(UwhReplay::NormalizeAngleDeg(0.0), 0.0), "norm_0");
		Check(Near(UwhReplay::NormalizeAngleDeg(180.0), 180.0), "norm_180");
		Check(Near(UwhReplay::NormalizeAngleDeg(-180.0), 180.0), "norm_neg180");
		Check(Near(UwhReplay::NormalizeAngleDeg(370.0), 10.0), "norm_370");
		Check(Near(UwhReplay::NormalizeAngleDeg(-190.0), 170.0), "norm_neg190");

		// Shortest arc across the +/-180 seam: 170 -> -170 is +20 deg, midpoint is 180.
		Check(Near(UwhReplay::ShortestAngleDeltaDeg(170.0, -170.0), 20.0), "short_170_to_neg170");
		Check(Near(UwhReplay::ShortestAngleDeltaDeg(-170.0, 170.0), -20.0), "short_neg170_to_170");
		Check(Near(std::fabs(UwhReplay::LerpAngleDeg(170.0, -170.0, 0.5)), 180.0), "lerp_170_neg170_mid");
		Check(Near(UwhReplay::LerpAngleDeg(170.0, -170.0, 0.25), 175.0), "lerp_170_neg170_q1");
		Check(Near(UwhReplay::LerpAngleDeg(170.0, -170.0, 0.75), -175.0), "lerp_170_neg170_q3");
		Check(Near(UwhReplay::LerpAngleDeg(-10.0, 10.0, 0.5), 0.0), "lerp_neg10_10_mid");
	}

	void TestFilenameSafetyAndRetention()
	{
		Check(UwhReplay::IsSafeReplayFilename("uwh_replay_20261230_180000_6v6.json"), "safe_owned");
		Check(UwhReplay::IsSafeReplayFilename("kickoff_33_r0.json"), "safe_sim");
		Check(!UwhReplay::IsSafeReplayFilename(""), "unsafe_empty");
		Check(!UwhReplay::IsSafeReplayFilename(".hidden.json"), "unsafe_dot");
		Check(!UwhReplay::IsSafeReplayFilename("../secret.json"), "unsafe_parent");
		Check(!UwhReplay::IsSafeReplayFilename("sub/file.json"), "unsafe_slash");
		Check(!UwhReplay::IsSafeReplayFilename("sub\\file.json"), "unsafe_backslash");
		Check(!UwhReplay::IsSafeReplayFilename("C:file.json"), "unsafe_drive");
		Check(!UwhReplay::IsSafeReplayFilename("foo..bar.json"), "unsafe_dotdot");
		Check(!UwhReplay::IsSafeReplayFilename("not_json.txt"), "unsafe_ext");
		Check(!UwhReplay::IsSafeReplayFilename(std::string("bad\x01.json")), "unsafe_ctrl");

		Check(UwhReplay::IsOwnedReplayFilename("uwh_replay_20261230_180000_6v6.json"), "owned_true");
		Check(!UwhReplay::IsOwnedReplayFilename("kickoff_33_r0.json"), "owned_false_sim");
		Check(!UwhReplay::IsOwnedReplayFilename("uwh_replay_.json"), "owned_false_empty_suffix");

		std::vector<UwhReplay::ReplayFileEntry> files = {
			{"uwh_replay_20261230_100001_6v6.json", 1001},
			{"uwh_replay_20261230_100002_6v6.json", 1002},
			{"uwh_replay_20261230_100003_6v6.json", 1003},
			{"uwh_replay_20261230_100004_6v6.json", 1004},
			{"notes.txt", 500},
			{"custom_sim_run.json", 600},
			{"../escape.json", 100},
		};
		const auto prune = UwhReplay::PlanRetentionPrune(files, 2);
		Check(prune.size() == 2, "prune_count_2");
		Check(prune[0] == "uwh_replay_20261230_100002_6v6.json", "prune_oldest_0");
		Check(prune[1] == "uwh_replay_20261230_100001_6v6.json", "prune_oldest_1");
	}

	void TestRoundTripAndInterpolation()
	{
		UwhReplay::ReplayData orig;
		orig.header.format_version = UwhReplay::kFormatVersion;
		orig.header.name = "test_match";
		orig.header.date = "2026-12-30T18:00:00Z";
		orig.header.mode = "live";
		orig.header.setup = "6v6";
		orig.header.venue = "indoor";
		orig.header.score_white = 1;
		orig.header.score_black = 0;
		orig.header.duration = 2.0;
		orig.header.sample_hz = 10.0;

		UwhReplay::RosterEntry r1;
		r1.name = "Player";
		r1.team = "WHITE";
		r1.ai = false;
		r1.body = "female";
		r1.hand = "left";
		r1.pos = "CF";
		r1.has_cap = true;
		r1.cap_r = 0.88;
		r1.cap_g = 0.88;
		r1.cap_b = 0.90;
		orig.roster.push_back(r1);

		// Row 0 at t=0.0
		{
			UwhReplay::ReplayRow row;
			row.t = 0.0;
			row.has_clock = true;
			row.clock = 0.0;
			row.phase = "Playing";
			row.puck = {2500.0, 1250.0, -298.5};
			row.has_puck_rot = true;
			row.puck_rot = {0.0, 170.0, 0.0};
			row.motion = 3; // Flying
			row.score_white = 0;
			row.score_black = 0;

			UwhReplay::PawnSample p;
			p.name = "Player";
			p.team = "WHITE";
			p.ai = false;
			p.loc = {2400.0, 1250.0, -260.0};
			p.swim = 2;
			p.breath = 0.9;
			p.speed = 150.0;
			p.carry = false;
			p.pos = "CF";
			p.has_yaw = true;
			p.yaw = 170.0;
			p.has_tilt = true;
			p.tilt = 90.0;
			p.dive_flags = UwhReplay::Dive_Diving | UwhReplay::Dive_SnappedToBottom;
			p.anim_flags = UwhReplay::Anim_FlickDrive;
			p.reach = 0.5;
			row.pawns.push_back(p);

			UwhReplay::PawnSample ref;
			ref.name = "Ref-1";
			ref.team = "REF";
			ref.ai = true;
			ref.loc = {2500.0, 800.0, -65.0};
			ref.swim = 1;
			ref.pos = "South";
			ref.has_yaw = true;
			ref.yaw = 90.0;
			ref.has_signal = true;
			ref.signal = 0;
			row.pawns.push_back(ref);
			orig.rows.push_back(row);
		}
		// Row 1 at t=0.2 (smooth motion across +/-180 yaw)
		{
			UwhReplay::ReplayRow row;
			row.t = 0.2;
			row.has_clock = true;
			row.clock = 0.2;
			row.phase = "Playing";
			row.puck = {2540.0, 1250.0, -240.5};
			row.has_puck_rot = true;
			row.puck_rot = {90.0, -170.0, 0.0};
			row.motion = 3;
			row.score_white = 0;
			row.score_black = 0;

			UwhReplay::PawnSample p;
			p.name = "Player";
			p.team = "WHITE";
			p.ai = false;
			p.loc = {2440.0, 1250.0, -260.0};
			p.swim = 2;
			p.breath = 0.88;
			p.speed = 200.0;
			p.pos = "CF";
			p.has_yaw = true;
			p.yaw = -170.0;
			p.has_tilt = true;
			p.tilt = 110.0;
			row.pawns.push_back(p);

			UwhReplay::PawnSample ref;
			ref.name = "Ref-1";
			ref.team = "REF";
			ref.ai = true;
			ref.loc = {2500.0, 800.0, -65.0};
			ref.swim = 1;
			ref.pos = "South";
			ref.has_yaw = true;
			ref.yaw = 90.0;
			ref.has_signal = true;
			ref.signal = 2; // Stop (foul)
			row.pawns.push_back(ref);
			orig.rows.push_back(row);
		}
		// Row 2 at t=0.4: Goal + discontinuity teleport back to wall!
		{
			UwhReplay::ReplayRow row;
			row.t = 0.4;
			row.has_clock = true;
			row.clock = 0.4;
			row.phase = "GoalSignal";
			row.puck = {3750.0, 1250.0, -298.5};
			row.has_puck_rot = true;
			row.puck_rot = {0.0, 0.0, 0.0};
			row.motion = 0;
			row.score_white = 1;
			row.score_black = 0;
			row.discontinuity = true;

			UwhReplay::PawnSample p;
			p.name = "Player";
			p.team = "WHITE";
			p.ai = false;
			p.loc = {1300.0, 1250.0, -65.0}; // jumped > 1000 cm
			p.swim = 1;
			p.pos = "CF";
			p.has_yaw = true;
			p.yaw = 0.0;
			p.has_tilt = true;
			p.tilt = 15.0;
			row.pawns.push_back(p);

			UwhReplay::PawnSample ref;
			ref.name = "Ref-1";
			ref.team = "REF";
			ref.ai = true;
			ref.loc = {2500.0, 800.0, -65.0};
			ref.swim = 1;
			ref.pos = "South";
			ref.has_yaw = true;
			ref.yaw = 90.0;
			ref.has_signal = true;
			ref.signal = 3; // Goal
			row.pawns.push_back(ref);
			orig.rows.push_back(row);
		}

		const std::string json = UwhReplay::SerializeReplayJson(orig);
		UwhReplay::ReplayData parsed;
		std::string err;
		Check(UwhReplay::ParseReplayJson(json, parsed, err), "roundtrip_parse");
		Check(parsed.header.format_version == UwhReplay::kFormatVersion, "roundtrip_ver");
		Check(parsed.header.venue == "indoor", "roundtrip_venue");
		{
			for (const char* v : { "night", "natatorium" })
			{
				UwhReplay::ReplayData nv = orig;
				nv.header.venue = v;
				std::string nj = UwhReplay::SerializeReplayJson(nv);
				UwhReplay::ReplayData np;
				std::string nerr;
				Check(UwhReplay::ParseReplayJson(nj, np, nerr) && np.header.venue == v, "roundtrip_new_venue");
			}
		}
		Check(parsed.missing_fields == UwhReplay::Missing_None, "roundtrip_no_missing");
		Check(parsed.roster.size() >= 1 && parsed.roster[0].hand == "left", "roundtrip_roster");
		Check(parsed.rows.size() == 3, "roundtrip_rows");
		Check(parsed.events.size() == 2, "derived_2_events_foul_and_goal");

		// Midpoint between row 0 and row 1 (t=0.1): smooth interpolation + short-way yaw!
		UwhReplay::SampledFrame mid;
		Check(UwhReplay::SampleReplayAt(parsed, 0.1, mid), "sample_mid");
		Check(!mid.snapped, "mid_not_snapped");
		Check(Near(mid.puck.x, 2520.0), "mid_puck_x");
		Check(Near(mid.puck.z, -269.5), "mid_puck_z");
		Check(mid.has_puck_rot && Near(mid.puck_rot.pitch, 45.0), "mid_puck_pitch");
		Check(Near(std::fabs(mid.puck_rot.yaw), 180.0), "mid_puck_yaw_short_arc");
		Check(mid.pawns.size() == 2, "mid_pawns_2");
		Check(Near(mid.pawns[0].loc.x, 2420.0), "mid_pawn_x");
		Check(Near(mid.pawns[0].velocity.x, 200.0), "mid_pawn_vx");
		Check(Near(std::fabs(mid.pawns[0].yaw), 180.0), "mid_pawn_yaw_short_arc");
		Check(mid.pawns[0].has_tilt && Near(mid.pawns[0].tilt, 100.0), "mid_pawn_tilt");

		// Across discontinuity (t=0.25 -> snap to row 1, t=0.35 -> snap to row 2, zero smear!).
		UwhReplay::SampledFrame snap_before;
		Check(UwhReplay::SampleReplayAt(parsed, 0.25, snap_before), "sample_snap_before");
		Check(snap_before.snapped, "snap_before_flag");
		Check(Near(snap_before.pawns[0].loc.x, 2440.0), "snap_before_no_smear");
		Check(Near(snap_before.pawns[0].velocity.x, 0.0), "snap_before_zero_vel");

		UwhReplay::SampledFrame snap_after;
		Check(UwhReplay::SampleReplayAt(parsed, 0.35, snap_after), "sample_snap_after");
		Check(snap_after.snapped, "snap_after_flag");
		Check(Near(snap_after.pawns[0].loc.x, 1300.0), "snap_after_no_smear");
		Check(snap_after.pawns[1].signal == 3, "snap_after_ref_goal_signal");

		// Event jumping (next / prev).
		UwhReplay::ReplayEvent ev;
		Check(UwhReplay::FindNextEvent(parsed, 0.0, +1, ev) && ev.kind == "foul" && Near(ev.t, 0.2), "next_event_foul");
		Check(UwhReplay::FindNextEvent(parsed, 0.2, +1, ev) && ev.kind == "goal" && Near(ev.t, 0.4), "next_event_goal");
		Check(UwhReplay::FindNextEvent(parsed, 0.4, +1, ev) && ev.kind == "foul" && Near(ev.t, 0.2), "next_event_wrap");
		Check(UwhReplay::FindNextEvent(parsed, 0.4, -1, ev) && ev.kind == "foul" && Near(ev.t, 0.2), "prev_event_foul");
	}

	void TestLegacySimHarnessFile()
	{
		const std::string legacy = R"({
			"name": "kickoff_old",
			"hz": 30,
			"sample_hz": 10,
			"rows": [
				{"t": 0.1, "phase": "Playing", "puck": [2500, 1250, -298.5], "carrier": "", "motion": 0, "score": [0, 0],
				 "pawns": [
					{"n": "Bot-White-1", "team": "WHITE", "ai": true, "x": 2000, "y": 1250, "z": -260, "swim": 2, "breath": 0.9, "speed": 100, "carry": 0, "state": "ChasePuck", "detail": "", "pos": "CF", "blade": 500},
					{"n": "Ref-1", "team": "REF", "ai": true, "x": 2500, "y": 800, "z": -65, "swim": 1, "breath": 1, "speed": 0, "carry": 0, "state": "Cover", "detail": "", "pos": "South", "blade": 500}
				 ]},
				{"t": 0.2, "phase": "GoalSignal", "puck": [3750, 1250, -298.5], "carrier": "", "motion": 0, "score": [1, 0],
				 "pawns": [
					{"n": "Bot-White-1", "team": "WHITE", "ai": true, "x": 2020, "y": 1250, "z": -260, "swim": 2, "breath": 0.89, "speed": 100, "carry": 0, "state": "ChasePuck", "detail": "", "pos": "CF", "blade": 500},
					{"n": "Ref-1", "team": "REF", "ai": true, "x": 2500, "y": 800, "z": -65, "swim": 1, "breath": 1, "speed": 0, "carry": 0, "state": "Goal", "detail": "", "pos": "South", "blade": 500}
				 ]}
			]
		})";

		UwhReplay::ReplayData data;
		std::string err;
		Check(UwhReplay::ParseReplayJson(legacy, data, err), "legacy_parse_ok");
		Check(data.header.format_version == 0, "legacy_ver_0");
		Check((data.missing_fields & UwhReplay::Missing_Yaw) != 0, "legacy_missing_yaw");
		Check((data.missing_fields & UwhReplay::Missing_PuckRot) != 0, "legacy_missing_puck_rot");
		Check(!UwhReplay::DescribeMissingFields(data.missing_fields).empty(), "legacy_desc_nonempty");
		Check(data.events.size() == 1 && data.events[0].kind == "goal", "legacy_goal_derived");

		UwhReplay::SampledFrame f;
		Check(UwhReplay::SampleReplayAt(data, 0.15, f), "legacy_sample");
		Check(Near(f.pawns[0].yaw, 0.0), "legacy_inferred_yaw_east");
		Check(f.pawns[1].signal == 0 || f.pawns[1].signal == 3, "legacy_inferred_ref_sig");
	}

	void TestMalformedAndForeignFiles()
	{
		UwhReplay::ReplayData data;
		std::string err;

		Check(!UwhReplay::ParseReplayJson("", data, err) && !err.empty(), "reject_empty");
		Check(!UwhReplay::ParseReplayJson("{", data, err) && !err.empty(), "reject_cut_object");
		Check(!UwhReplay::ParseReplayJson("{\"format_version\":1,\"rows\":[{\"t\":0.1,\"puck\":[1,2", data, err), "reject_truncated");
		Check(!UwhReplay::ParseReplayJson("{\"hello\":\"world\"}", data, err), "reject_foreign_json");
		Check(!UwhReplay::ParseReplayJson("[]", data, err), "reject_array_root");
		Check(!UwhReplay::ParseReplayJson("{\"format_version\":99,\"rows\":[{\"t\":0,\"puck\":[0,0,0],\"pawns\":[]}]}", data, err), "reject_future_version");
		Check(!UwhReplay::ParseReplayJson("{\"format_version\":1,\"rows\":[]}", data, err), "reject_empty_rows");
		Check(!UwhReplay::ParseReplayJson("{\"format_version\":1,\"rows\":[{\"t\":1.0,\"puck\":[0,0,0],\"pawns\":[]},{\"t\":0.5,\"puck\":[0,0,0],\"pawns\":[]}]}", data, err), "reject_backwards_t");
		Check(!UwhReplay::ParseReplayJson("not json at all \x01\x02", data, err), "reject_binary_garbage");

		// Deeply nested JSON must fail cleanly without stack overflow.
		std::string deep;
		for (int i = 0; i < 64; ++i) { deep += "{\"a\":"; }
		deep += "1";
		for (int i = 0; i < 64; ++i) { deep += "}"; }
		Check(!UwhReplay::ParseReplayJson(deep, data, err), "reject_deep_nesting");
	}
	void TestV2CompactHeaderPrefixRosterAndPuckSub()
	{
		UwhReplay::ReplayData src;
		src.header.format_version = UwhReplay::kFormatVersion;
		src.header.name = "v2_full";
		src.header.date = "2026-12-30T19:00:00Z";
		src.header.mode = "live";
		src.header.setup = "6v6";
		src.header.venue = "indoor";
		src.header.duration = 0.2;
		src.header.score_white = 2;
		src.header.score_black = 1;
		src.header.truncated = true;
		src.header.dropped_rows = 42;

		UwhReplay::RosterEntry re;
		re.name = "Player_0";
		re.team = "WHITE";
		re.body = "female";
		re.hand = "left";
		re.pos = "CF";
		re.ai = false;
		re.has_suit_covers_torso = true;
		re.suit_covers_torso = true;
		re.has_build = true;
		re.build = 2;
		re.has_face = true;
		re.face = 3;
		re.has_stubble = true;
		re.stubble = 0.25;
		re.scale = 1.05;
		re.cap_number = 7;
		re.has_cap = true; re.cap_r = 0.8; re.cap_g = 0.85; re.cap_b = 0.9;
		re.has_skin = true; re.skin = {0.48, 0.28, 0.17};
		re.has_hair = true; re.hair = {0.10, 0.055, 0.025};
		re.has_eye = true; re.eye = {0.14, 0.24, 0.34};
		re.has_suit = true; re.suit = {0.86, 0.87, 0.89};
		re.has_glove = true; re.glove = {0.05, 0.50, 0.95};
		re.has_fin = true; re.fin = {0.90, 0.78, 0.05};
		src.roster.push_back(re);

		// Simulate a puck wall bounce mid-interval between t=0.0 and t=0.1 using 30 Hz sub-samples:
		// t=0.0: (2000, 100, -295) -> t=0.05: hits wall (2000, 0, -295) -> t=0.10: bounces back (2000, 100, -295)
		UwhReplay::ReplayRow r0;
		r0.t = 0.0; r0.has_clock = true; r0.clock = 0.0;
		r0.puck = {2000.0, 100.0, -295.0}; r0.has_puck_rot = true; r0.motion = 2;
		r0.score_white = 2; r0.score_black = 1;
		UwhReplay::PawnSample p0;
		p0.name = "Player_0"; p0.team = "WHITE"; p0.pos = "CF"; p0.ai = false;
		p0.loc = {1950.0, 150.0, -250.0}; p0.has_yaw = true; p0.yaw = 90.0; p0.has_tilt = true; p0.tilt = 80.0;
		p0.swim = 2; p0.breath = 0.77; p0.speed = 160.0; p0.dive_flags = UwhReplay::Dive_Diving;
		r0.pawns.push_back(p0);
		r0.puck_sub.push_back({0.03, {2000.0, 40.0, -295.0}, true, {0.0, 0.0, 0.0}, 2});
		r0.puck_sub.push_back({0.05, {2000.0, 0.0, -295.0}, true, {0.0, 180.0, 0.0}, 2});
		r0.puck_sub.push_back({0.07, {2000.0, 40.0, -295.0}, true, {0.0, 180.0, 0.0}, 2});
		src.rows.push_back(r0);

		UwhReplay::ReplayRow r1 = r0;
		r1.t = 0.1; r1.clock = 0.1;
		r1.puck_sub.clear();
		r1.puck = {2000.0, 100.0, -295.0};
		src.rows.push_back(r1);

		const std::string json = UwhReplay::SerializeReplayJson(src);
		Check(json.find("\"r\":[") != std::string::npos, "v2_uses_compact_r");

		// Fast header-only prefix parse using only the first 512 bytes (cut well before rows end).
		UwhReplay::ReplayHeader hdr;
		std::string err;
		const std::string prefix = json.substr(0, std::min<size_t>(json.size(), 512u));
		Check(UwhReplay::ParseReplayHeaderPrefix(prefix, hdr, err), "header_prefix_ok");
		Check(hdr.format_version == 2, "header_prefix_ver");
		Check(hdr.setup == "6v6" && hdr.venue == "indoor", "header_prefix_setup_venue");
		Check(hdr.score_white == 2 && hdr.score_black == 1, "header_prefix_score");
		Check(hdr.truncated && hdr.dropped_rows == 42, "header_prefix_truncated");
		Check(Near(hdr.duration, 0.2, 1e-2), "header_prefix_duration");

		// Reject foreign/malformed prefix cleanly.
		Check(!UwhReplay::ParseReplayHeaderPrefix("{\"hello\":\"world\"}", hdr, err), "header_prefix_reject_foreign");
		Check(!UwhReplay::ParseReplayHeaderPrefix("not json", hdr, err), "header_prefix_reject_garbage");

		// Full parse round-trips full roster appearance & puck sub-samples.
		UwhReplay::ReplayData parsed;
		Check(UwhReplay::ParseReplayJson(json, parsed, err), "v2_parse_ok");
		Check(parsed.header.truncated && parsed.header.dropped_rows == 42, "v2_truncated_roundtrip");
		Check(parsed.roster.size() == 1, "v2_roster_size");
		const UwhReplay::RosterEntry& pr = parsed.roster[0];
		Check(pr.body == "female" && pr.hand == "left" && !pr.ai, "v2_roster_profile");
		Check(pr.has_suit_covers_torso && pr.suit_covers_torso, "v2_roster_suit_torso");
		Check(pr.has_build && pr.build == 2 && pr.has_face && pr.face == 3, "v2_roster_build_face");
		Check(pr.has_stubble && Near(pr.stubble, 0.25, 1e-2), "v2_roster_stubble");
		Check(Near(pr.scale, 1.05, 1e-2) && pr.cap_number == 7, "v2_roster_scale_capnum");
		Check(pr.has_skin && Near(pr.skin.r, 0.48, 1e-2), "v2_roster_skin");
		Check(pr.has_hair && Near(pr.hair.r, 0.10, 1e-2), "v2_roster_hair");
		Check(pr.has_eye && Near(pr.eye.b, 0.34, 1e-2), "v2_roster_eye");
		Check(pr.has_suit && Near(pr.suit.r, 0.86, 1e-2), "v2_roster_suit");
		Check(pr.has_glove && Near(pr.glove.b, 0.95, 1e-2), "v2_roster_glove");
		Check(pr.has_fin && Near(pr.fin.r, 0.90, 1e-2), "v2_roster_fin");

		// Mid-interval bounce check: at t=0.05 without sub-samples puck would be at y=100; with sub-samples y=0!
		UwhReplay::SampledFrame fb;
		Check(UwhReplay::SampleReplayAt(parsed, 0.05, fb), "v2_puck_sub_sample_ok");
		Check(Near(fb.puck.y, 0.0, 0.2), "v2_puck_sub_hits_wall");
		Check(UwhReplay::SampleReplayAt(parsed, 0.04, fb), "v2_puck_sub_interp_ok");
		Check(Near(fb.puck.y, 20.0, 0.5), "v2_puck_sub_interp_mid");

		// Kick phase compact round-trip and circular forward interpolation across 2*pi wrap.
		UwhReplay::ReplayData kp;
		kp.header.format_version = UwhReplay::kFormatVersion;
		kp.header.date = "2026-04-15T12:00:00Z";
		kp.header.setup = "1v1";
		kp.header.sample_hz = 10.0;
		UwhReplay::RosterEntry kre;
		kre.name = "W1"; kre.team = "WHITE";
		kp.roster.push_back(kre);
		UwhReplay::ReplayRow kr0, kr1;
		kr0.t = 0.0; kr1.t = 0.1;
		UwhReplay::PawnSample kp0, kp1;
		kp0.name = "W1"; kp0.team = "WHITE"; kp0.has_yaw = true; kp0.has_tilt = true;
		kp0.has_kick_phase = true; kp0.kick_phase = 350.0 * (3.14159265358979323846 / 180.0);
		kp0.has_body_roll = true; kp0.body_roll = -20.0;
		kp1 = kp0; kp1.kick_phase = 30.0 * (3.14159265358979323846 / 180.0);
		kp1.body_roll = 40.0;
		kr0.pawns.push_back(kp0); kr1.pawns.push_back(kp1);
		kp.rows.push_back(kr0); kp.rows.push_back(kr1);
		const std::string kjson = UwhReplay::SerializeReplayJson(kp);
		UwhReplay::ReplayData kparsed;
		Check(UwhReplay::ParseReplayJson(kjson, kparsed, err), "v2_kick_phase_parse_ok");
		Check(kparsed.rows.size() == 2 && kparsed.rows[0].pawns[0].has_kick_phase, "v2_kick_phase_present");
		UwhReplay::SampledFrame kf;
		Check(UwhReplay::SampleReplayAt(kparsed, 0.05, kf), "v2_kick_phase_sample_ok");
		Check(kf.pawns.size() == 1 && kf.pawns[0].has_kick_phase, "v2_kick_phase_sampled_flag");
		const double kdeg = kf.pawns[0].kick_phase * (180.0 / 3.14159265358979323846);
		Check(Near(kdeg, 10.0, 1.0), "v2_kick_phase_wrap_interp");
		Check(kf.pawns[0].has_body_roll && Near(kf.pawns[0].body_roll, 10.0, 1.0), "v2_body_roll_interp");
		Check(UwhReplay::kMaxRecordedRowsMobile >= 33u * 60u * 10u, "mobile_cap_covers_33min_match");
		Check(UwhReplay::kMaxRecordedRowsPc >= UwhReplay::kMaxRecordedRowsMobile, "pc_cap_ge_mobile_cap");
	}
} // namespace

int main()
{
	TestAngles();
	TestFilenameSafetyAndRetention();
	TestRoundTripAndInterpolation();
	TestLegacySimHarnessFile();
	TestMalformedAndForeignFiles();
	TestV2CompactHeaderPrefixRosterAndPuckSub();

	std::printf("test_replay: %d checks, %d failures\n", g_checks, g_failures);
	return (g_failures == 0) ? 0 : 1;
}
