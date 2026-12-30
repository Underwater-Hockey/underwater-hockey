// Standalone engine-free C++17 unit tests for UwhScenarioEditor.
// Compiled and executed by tests/test_scenario_editor.py (no Unreal Engine required).
#include "UwhScenarioEditor.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace
{
	int g_checks = 0;
	int g_failures = 0;

	void Check(bool cond, const char* expr, int line)
	{
		++g_checks;
		if (!cond)
		{
			++g_failures;
			std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
		}
	}

#define CHECK(expr) Check((expr), #expr, __LINE__)

	std::string ReadTextFile(const std::string& path)
	{
		std::ifstream f(path, std::ios::binary);
		if (!f) { return std::string(); }
		std::ostringstream ss;
		ss << f.rdbuf();
		return ss.str();
	}

	void TestFrameAndMirroredTeams()
	{
		double x = 0.0, y = 0.0, u = 0.0, v = 0.0;
		UwhScenario::UVToWorld(0.0, 0.0, false, x, y);
		CHECK(std::fabs(x - 1250.0) < 1e-6 && std::fabs(y - 500.0) < 1e-6);
		UwhScenario::UVToWorld(1.0, 1.0, false, x, y);
		CHECK(std::fabs(x - 3750.0) < 1e-6 && std::fabs(y - 2000.0) < 1e-6);

		// Black mirrors both axes (same as FUwhPlayFrame & claude_playbook.py).
		UwhScenario::UVToWorld(0.0, 0.0, true, x, y);
		CHECK(std::fabs(x - 3750.0) < 1e-6 && std::fabs(y - 2000.0) < 1e-6);
		UwhScenario::UVToWorld(1.0, 1.0, true, x, y);
		CHECK(std::fabs(x - 1250.0) < 1e-6 && std::fabs(y - 500.0) < 1e-6);

		// Round-trip for both teams across court.
		for (int t = 0; t < 2; ++t)
		{
			bool black = (t == 1);
			for (double tu : {0.1, 0.35, 0.5, 0.88})
			{
				for (double tv : {0.12, 0.5, 0.91})
				{
					UwhScenario::UVToWorld(tu, tv, black, x, y);
					UwhScenario::WorldToUV(x, y, black, u, v);
					CHECK(std::fabs(u - tu) < 1e-9 && std::fabs(v - tv) < 1e-9);
				}
			}
		}

		// White and Black at same (u, v) mirror through court centre (2500, 1250).
		double wx = 0.0, wy = 0.0, bx = 0.0, by = 0.0;
		UwhScenario::UVToWorld(0.62, 0.85, false, wx, wy);
		UwhScenario::UVToWorld(0.62, 0.85, true, bx, by);
		CHECK(std::fabs((wx + bx) - 5000.0) < 1e-6);
		CHECK(std::fabs((wy + by) - 2500.0) < 1e-6);
	}

	void TestLimitsClampingAndSeparation()
	{
		UwhScenario::Editor ed;
		ed.NewBlank(false, "3-3");
		CHECK(ed.CountTeam(false) == 0);
		CHECK(ed.CountTeam(true) == 0);

		// Empty court cannot be saved until both sides have 1..6 swimmers.
		std::vector<std::string> errs;
		CHECK(!ed.ValidateForSave(errs));

		// Add up to 6 attacking swimmers; 7th is refused.
		int ids[6];
		for (int i = 0; i < 6; ++i)
		{
			ids[i] = ed.AddSwimmer(false, 0.4, 0.5);
			CHECK(ids[i] > 0);
		}
		CHECK(ed.CountTeam(false) == 6);
		CHECK(ed.AddSwimmer(false, 0.4, 0.5) == -1);

		// Verify all swimmers stayed inside court bounds and separated from each other.
		const auto& sws = ed.GetState().swimmers;
		for (size_t i = 0; i < sws.size(); ++i)
		{
			CHECK(sws[i].u >= UwhScenario::kSwimmerMarginU - 1e-9);
			CHECK(sws[i].u <= 1.0 - UwhScenario::kSwimmerMarginU + 1e-9);
			CHECK(sws[i].v >= UwhScenario::kSwimmerMarginV - 1e-9);
			CHECK(sws[i].v <= 1.0 - UwhScenario::kSwimmerMarginV + 1e-9);
			for (size_t j = i + 1; j < sws.size(); ++j)
			{
				double x1 = 0, y1 = 0, x2 = 0, y2 = 0;
				UwhScenario::UVToWorld(sws[i].u, sws[i].v, false, x1, y1);
				UwhScenario::UVToWorld(sws[j].u, sws[j].v, false, x2, y2);
				double dist = std::hypot(x1 - x2, y1 - y2);
				CHECK(dist >= UwhScenario::kMinSwimmerSeparationCm - 1.0);
			}
		}

		// Out-of-bounds move clamps to court.
		CHECK(ed.MoveSwimmer(ids[0], -5.0, 9.0));
		const UwhScenario::Swimmer* s0 = ed.FindSwimmer(ids[0]);
		CHECK(s0 != nullptr);
		CHECK(s0->u >= UwhScenario::kSwimmerMarginU - 1e-9);
		CHECK(s0->v <= 1.0 - UwhScenario::kSwimmerMarginV + 1e-9);

		// Remove down to 1; removing the last swimmer on a side is refused.
		for (int i = 1; i < 6; ++i)
		{
			CHECK(ed.RemoveSwimmer(ids[i]));
		}
		CHECK(ed.CountTeam(false) == 1);
		CHECK(!ed.RemoveSwimmer(ids[0]));

		// Add 1 opponent -> now valid to save!
		int opp1 = ed.AddSwimmer(true, 0.75, 0.5);
		CHECK(opp1 > 0);
		CHECK(ed.ValidateForSave(errs));

		// Referees and seconds clamp cleanly.
		ed.SetReferees(-2);
		CHECK(ed.GetState().referees == 0);
		ed.SetReferees(9);
		CHECK(ed.GetState().referees == 3);
		ed.SetSeconds(2);
		CHECK(ed.GetState().seconds == 10);
		ed.SetSeconds(999);
		CHECK(ed.GetState().seconds == 120);
	}

	void TestUndoAtLeast20()
	{
		UwhScenario::Editor ed;
		ed.NewBlank(false, "3-3");
		int s1 = ed.AddSwimmer(false, 0.3, 0.3);
		int o1 = ed.AddSwimmer(true, 0.7, 0.7);
		CHECK(s1 > 0 && o1 > 0);

		// Perform 25 distinct moves and verify at least 20 undos work cleanly.
		std::vector<double> expected_u;
		for (int i = 0; i < 25; ++i)
		{
			expected_u.push_back(ed.FindSwimmer(s1)->u);
			ed.MoveSwimmer(s1, 0.15 + 0.025 * i, 0.3);
		}
		CHECK(ed.UndoCount() >= 25);
		for (int i = 24; i >= 0; --i)
		{
			CHECK(ed.Undo());
			CHECK(std::fabs(ed.FindSwimmer(s1)->u - expected_u[static_cast<size_t>(i)]) < 1e-6);
		}

		// Drag session collapses multiple preview moves into a single undo step.
		size_t before = ed.UndoCount();
		double start_u = ed.FindSwimmer(s1)->u;
		ed.BeginDrag();
		ed.MoveSwimmerPreview(s1, 0.4, 0.4);
		ed.MoveSwimmerPreview(s1, 0.5, 0.5);
		ed.MoveSwimmerPreview(s1, 0.55, 0.52);
		ed.EndDrag(true);
		CHECK(ed.UndoCount() == before + 1);
		CHECK(ed.Undo());
		CHECK(std::fabs(ed.FindSwimmer(s1)->u - start_u) < 1e-6);
	}

	void TestJobsPositionsAndExport()
	{
		UwhScenario::Editor ed;
		ed.NewBlank(false, "2-3-1");
		ed.SetName("my-3v2-drill");
		ed.SetDescription("3v2 right wall drill");
		int a1 = ed.AddSwimmer(false, 0.45, 0.75);
		int a2 = ed.AddSwimmer(false, 0.45, 0.30);
		int a3 = ed.AddSwimmer(false, 0.30, 0.50);
		int d1 = ed.AddSwimmer(true, 0.65, 0.65);
		int d2 = ed.AddSwimmer(true, 0.70, 0.35);
		CHECK(a1 > 0 && a2 > 0 && a3 > 0 && d1 > 0 && d2 > 0);

		CHECK(ed.SetSwimmerPosition(a1, "RW"));
		CHECK(ed.SetSwimmerPosition(a2, "LW"));
		CHECK(ed.SetCarrier(a1));
		CHECK(ed.FindSwimmer(a1)->down);
		CHECK(ed.SetSwimmerJob(a1, UwhScenario::SwimmerJob::PassTo));
		CHECK(ed.SetSwimmerPassTarget(a1, "LW"));
		CHECK(ed.SetSwimmerJob(a2, UwhScenario::SwimmerJob::CarryToGoal));
		CHECK(ed.SetSwimmerJobTarget(a3, 0.55, 0.50));
		CHECK(ed.SetSwimmerDown(d2, false));
		CHECK(ed.SetOpponentsMode("passive"));
		CHECK(ed.SetBreathMode("off"));
		ed.SetReferees(1);
		ed.SetSeconds(25);

		std::string saved, err;
		CHECK(ed.SaveToJson(saved, err));
		CHECK(err.empty());

		// Reload and verify everything came back cleanly.
		UwhScenario::Editor ed2;
		CHECK(ed2.LoadFromJson(saved, err, false, "my-3v2-drill.json"));
		CHECK(ed2.GetState().name == "my-3v2-drill");
		CHECK(ed2.GetState().formation == "2-3-1");
		CHECK(ed2.CountTeam(false) == 3);
		CHECK(ed2.CountTeam(true) == 2);
		CHECK(ed2.GetState().opponents == "passive");
		CHECK(ed2.GetState().breath == "off");
		CHECK(ed2.GetState().referees == 1);
		CHECK(ed2.GetState().seconds == 25);
		CHECK(ed2.GetState().carrier_id > 0);
	}

	void TestFilenameSafetyAndBrokenFiles()
	{
		// Valid filenames.
		CHECK(UwhScenario::IsSafePlayFilename("my-drill.json"));
		CHECK(UwhScenario::IsSafePlayFilename("play_01.json"));
		CHECK(UwhScenario::IsSafePlayFilename("3v2-wall.json"));

		// Unsafe / reserved Windows filenames.
		const char* bad_names[] = {
			"", ".json", "a.txt", ".hidden.json", "trailing..json", " lead.json", "trail .json",
			"../escape.json", "dir/play.json", "dir\\play.json", "C:play.json",
			"bad*name.json", "bad?name.json", "bad<name.json", "bad>name.json", "bad|name.json",
			"con.json", "CON.json", "prn.json", "aux.json", "nul.json",
			"com1.json", "COM9.json", "lpt1.json", "LPT5.json", "con.extra.json",
			"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.json" // 65 chars stem > 64
		};
		for (const char* bn : bad_names)
		{
			CHECK(!UwhScenario::IsSafePlayFilename(bn));
		}

		// Sanitize always yields a safe filename.
		for (const char* raw : {"", "CON", "NUL", "../evil/path", "My 3v2 Drill!!", "   "})
		{
			std::string safe = UwhScenario::SanitizePlayFilename(raw);
			CHECK(UwhScenario::IsSafePlayFilename(safe));
		}

		// Broken / malformed / oversized JSON rejected without crashing.
		UwhScenario::Editor ed;
		std::string err;
		CHECK(!ed.LoadFromJson("", err));
		CHECK(!ed.LoadFromJson("{not json", err));
		CHECK(!ed.LoadFromJson("[]", err));
		CHECK(!ed.LoadFromJson("{}", err)); // missing name
		CHECK(!ed.LoadFromJson("{\"name\": \"\"}", err)); // empty name

		// Oversized file.
		std::string huge(UwhScenario::kMaxPlayFileBytes + 16, ' ');
		huge[0] = '{';
		huge.back() = '}';
		CHECK(!ed.LoadFromJson(huge, err));

		// Excessive nesting depth.
		std::string deep;
		for (int i = 0; i < 64; ++i) { deep += "{\"a\":"; }
		deep += "1";
		for (int i = 0; i < 64; ++i) { deep += "}"; }
		CHECK(!ed.LoadFromJson(deep, err));
	}

	void TestShippedPlaysLosslessRoundTrip(const std::string& playbook_dir)
	{
		const char* shipped[] = {
			"corner-exit-45.json",
			"formation-backs-deep.json",
			"strike-33-flick-right.json",
			"two-on-one.json",
			"wall-swing.json"
		};

		for (const char* fname : shipped)
		{
			const std::string full = playbook_dir + "/" + fname;
			const std::string orig_text = ReadTextFile(full);
			CHECK(!orig_text.empty());

			UwhScenario::JsonValue orig_dom;
			std::string err;
			CHECK(UwhScenario::ParseJson(orig_text, orig_dom, err));

			// Load -> Save -> Load without any loss.
			UwhScenario::Editor ed;
			CHECK(ed.LoadFromJson(orig_text, err, true, fname));
			CHECK(ed.IsShipped());

			std::string saved_text;
			CHECK(ed.SaveToJson(saved_text, err));

			UwhScenario::JsonValue saved_dom;
			CHECK(UwhScenario::ParseJson(saved_text, saved_dom, err));
			CHECK(orig_dom.Equals(saved_dom));

			// Second round-trip.
			UwhScenario::Editor ed2;
			CHECK(ed2.LoadFromJson(saved_text, err, false, fname));
			std::string saved_text2;
			CHECK(ed2.SaveToJson(saved_text2, err));
			UwhScenario::JsonValue saved_dom2;
			CHECK(UwhScenario::ParseJson(saved_text2, saved_dom2, err));
			CHECK(orig_dom.Equals(saved_dom2));
		}

		// Multi-phase edit preservation: edit one swimmer's job in phase 0 of wall-swing.json
		// and verify phases[1..], expect, notes, points, and unknown keys stay identical!
		const std::string ws_text = ReadTextFile(playbook_dir + "/wall-swing.json");
		UwhScenario::JsonValue ws_dom;
		std::string err;
		CHECK(UwhScenario::ParseJson(ws_text, ws_dom, err));
		ws_dom.Set("custom_coach_tag", UwhScenario::JsonValue::MakeString("keep-me-verbatim"));
		const std::string ws_with_unknown = UwhScenario::SerializeJson(ws_dom, true);

		UwhScenario::Editor ed;
		CHECK(ed.LoadFromJson(ws_with_unknown, err, true, "wall-swing.json"));
		CHECK(ed.HasLaterPhases());
		CHECK(ed.LoadedPhaseCount() >= 3);

		// Edit one swimmer's phase-0 job.
		int target_id = -1;
		for (const auto& sw : ed.GetState().swimmers)
		{
			if (!sw.is_opponent && sw.pos == "C") { target_id = sw.id; break; }
		}
		CHECK(target_id > 0);
		CHECK(ed.SetSwimmerJob(target_id, UwhScenario::SwimmerJob::ChasePuck));

		std::string edited_text;
		CHECK(ed.SaveToJson(edited_text, err));
		UwhScenario::JsonValue edited_dom;
		CHECK(UwhScenario::ParseJson(edited_text, edited_dom, err));

		// Unknown key, expect, notes, points, and phases[1..] must match verbatim!
		CHECK(edited_dom.Find("custom_coach_tag") != nullptr);
		CHECK(edited_dom.Find("custom_coach_tag")->str == "keep-me-verbatim");
		CHECK(edited_dom.Find("expect")->Equals(*ws_dom.Find("expect")));
		CHECK(edited_dom.Find("points")->Equals(*ws_dom.Find("points")));
		if (ws_dom.Find("notes"))
		{
			CHECK(edited_dom.Find("notes")->Equals(*ws_dom.Find("notes")));
		}
		const auto* orig_phases = ws_dom.Find("phases");
		const auto* new_phases = edited_dom.Find("phases");
		CHECK(orig_phases && new_phases && orig_phases->arr.size() == new_phases->arr.size());
		for (size_t i = 1; i < orig_phases->arr.size(); ++i)
		{
			CHECK(orig_phases->arr[i].Equals(new_phases->arr[i]));
		}
	}

	void TestBlackAttackingTeamFieldAndOwnLimit()
	{
		UwhScenario::Editor ed;
		ed.NewBlank(false, "3-3");
		ed.AddSwimmer(false, 0.30, 0.50);
		ed.AddSwimmer(true, 0.70, 0.50);
		ed.SetAttackingTeam(true);

		std::string json, err;
		CHECK(ed.SaveToJson(json, err));
		CHECK(json.find("\"team\": \"Black\"") != std::string::npos);
		CHECK(json.find("attacking_team") == std::string::npos);

		UwhScenario::Editor reloaded;
		CHECK(reloaded.LoadFromJson(json, err, false, "black-test.json"));
		CHECK(reloaded.GetState().attacking_black == true);
		CHECK(UwhScenario::kMaxOwnPlays >= 20 && UwhScenario::kMaxOwnPlays <= 100);
	}

	void TestClubCourtGeometryAndRelativePoints()
	{
		const UwhCourt::CourtGeometry club = UwhCourt::MakeCourtGeometry(UwhCourt::ECourtSize::Club);
		double x = 0.0, y = 0.0, u = 0.0, v = 0.0;
		UwhScenario::UVToWorld(0.0, 0.0, false, x, y, club);
		CHECK(std::fabs(x - 1450.0) < 1e-6 && std::fabs(y - 650.0) < 1e-6);
		UwhScenario::UVToWorld(1.0, 1.0, false, x, y, club);
		CHECK(std::fabs(x - 3550.0) < 1e-6 && std::fabs(y - 1850.0) < 1e-6);
		UwhScenario::WorldToUV(2500.0, 1250.0, true, u, v, club);
		CHECK(std::fabs(u - 0.5) < 1e-6 && std::fabs(v - 0.5) < 1e-6);

		// Relative cm distances ("ahead", "behind", "side") must divide by club length/width (2100/1200)
		// so the world distance matches exactly on club.
		const std::string rel_json = R"({
			"version": 1,
			"name": "club-rel",
			"formation": "3-3",
			"setup": {
				"puck": { "u": 0.5, "v": 0.5 },
				"players": {
					"CF": { "at": { "u": 0.5, "v": 0.5 }, "down": true },
					"CB": { "at": { "from": "puck", "behind": 210, "side": 120 }, "down": true }
				}
			},
			"phases": [{ "id": "p0", "rules": {} }]
		})";
		UwhScenario::Editor ed;
		ed.SetCourtGeometry(club);
		std::string err;
		CHECK(ed.LoadFromJson(rel_json, err, false, "club-rel.json"));
		const UwhScenario::Swimmer* cb = nullptr;
		for (const auto& s : ed.GetState().swimmers)
		{
			if (!s.is_opponent && s.pos == "CB") { cb = &s; }
		}
		CHECK(cb != nullptr);
		if (cb)
		{
			CHECK(std::fabs(cb->u - 0.40) < 1e-5); // 0.5 - 210/2100
			CHECK(std::fabs(cb->v - 0.60) < 1e-5); // 0.5 + 120/1200
			UwhScenario::UVToWorld(cb->u, cb->v, false, x, y, club);
			CHECK(std::fabs(x - (2500.0 - 210.0)) < 1e-4);
			CHECK(std::fabs(y - (1250.0 + 120.0)) < 1e-4);
		}
	}
} // namespace

int main(int argc, char** argv)
{
	std::string playbook_dir = (argc > 1) ? argv[1] : "Content/Playbook";
	TestFrameAndMirroredTeams();
	TestLimitsClampingAndSeparation();
	TestUndoAtLeast20();
	TestJobsPositionsAndExport();
	TestFilenameSafetyAndBrokenFiles();
	TestShippedPlaysLosslessRoundTrip(playbook_dir);
	TestBlackAttackingTeamFieldAndOwnLimit();
	TestClubCourtGeometryAndRelativePoints();

	std::printf("scenario_editor_cpp: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures == 0 ? 0 : 1;
}
