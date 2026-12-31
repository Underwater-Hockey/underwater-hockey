// Underwater Hockey - engine-free replay data model, JSON reader/writer, validator, interpolator,
// event finder, filename safety checks and ring-retention planner.
//
// Deliberately free of every Unreal Engine header so it compiles both inside PoolSnorkeler and
// standalone in tests/replay/test_replay.cpp (and tests/test_replay.py). Format specification:
// docs/replays.md.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace UwhReplay
{
	inline constexpr int32_t kFormatVersion = 2;
	inline constexpr double kDefaultSampleHz = 10.0;
	inline constexpr double kPuckSubSampleHz = 30.0;
	inline constexpr double kTeleportThresholdCm = 350.0;
	inline constexpr double kMaxInterpStepSeconds = 1.0;

	// Bounded memory & disk retention limits (docs/replays.md).
	// A full CMAS championship match is 2 x 15 min = 30 min (+ 3 min halftime + 2 x 5 min overtime = 43 min).
	// Compact in-memory recording rows (~520 B/row for 6v6 + 3 refs) fit:
	//   - PC:     27,000 rows = 45 min at 10 Hz (~14 MB RAM)
	//   - Mobile: 19,800 rows = 33 min at 10 Hz (~10.3 MB RAM, under 12 MB mobile budget)
	inline constexpr size_t kMaxRecordedRowsPc = 27000;      // 45 min at 10 Hz
	inline constexpr size_t kMaxRecordedRowsMobile = 19800;  // 33 min at 10 Hz (full regulation match)
	inline constexpr size_t kMaxSavedReplaysPc = 10;
	inline constexpr size_t kMaxSavedReplaysMobile = 5;
	inline constexpr size_t kMaxJsonBytes = 64u * 1024u * 1024u;
	inline constexpr size_t kHeaderPrefixBytes = 4096u;
	inline constexpr int kMaxJsonDepth = 32;
	inline constexpr const char* kOwnedFilePrefix = "uwh_replay_";

	enum PawnDiveFlags : uint32_t
	{
		Dive_None = 0u,
		Dive_Diving = 1u << 0,
		Dive_SnappedToBottom = 1u << 1,
	};

	enum PawnAnimFlags : uint32_t
	{
		Anim_None = 0u,
		Anim_StickReach = 1u << 0,
		Anim_FlickLoad = 1u << 1,
		Anim_FlickDrive = 1u << 2,
		Anim_FlickFollow = 1u << 3,
	};

	enum MissingFieldBits : uint32_t
	{
		Missing_None = 0u,
		Missing_FormatVersion = 1u << 0,
		Missing_Yaw = 1u << 1,
		Missing_Tilt = 1u << 2,
		Missing_PuckRot = 1u << 3,
		Missing_Signal = 1u << 4,
		Missing_Anim = 1u << 5,
		Missing_Venue = 1u << 6,
		Missing_Roster = 1u << 7,
	};

	struct Vec3
	{
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;
	};

	struct Rot3
	{
		double pitch = 0.0;
		double yaw = 0.0;
		double roll = 0.0;
	};

	struct Color3
	{
		double r = 0.0;
		double g = 0.0;
		double b = 0.0;
	};

	struct RosterEntry
	{
		std::string name;
		std::string team;
		std::string body;   // "male" | "female" | ""
		std::string hand;   // "right" | "left" | ""
		std::string pos;
		bool ai = true;
		bool suit_covers_torso = false;
		bool has_suit_covers_torso = false;
		int32_t build = 0;  // 0=Athletic, 1=Lean, 2=Stocky
		bool has_build = false;
		int32_t face = 0;   // 0..3
		bool has_face = false;
		double stubble = 0.0;
		bool has_stubble = false;
		double scale = 1.0;
		int32_t cap_number = -1;
		bool has_cap = false;
		double cap_r = 0.88;
		double cap_g = 0.88;
		double cap_b = 0.90;
		bool has_skin = false;
		Color3 skin;
		bool has_hair = false;
		Color3 hair;
		bool has_eye = false;
		Color3 eye;
		bool has_suit = false;
		Color3 suit;
		bool has_glove = false;
		Color3 glove;
		bool has_fin = false;
		Color3 fin;
	};

	struct PuckSubSample
	{
		double t = 0.0;
		Vec3 loc;
		bool has_rot = false;
		Rot3 rot;
		int32_t motion = 0;
	};

	struct PawnSample
	{
		std::string name;
		std::string team;
		std::string pos;
		std::string state;
		std::string detail;
		std::string rule;
		bool ai = true;
		Vec3 loc;
		int32_t swim = 1;       // ESwimState: 0 None, 1 Surface, 2 Underwater
		double breath = 1.0;
		double speed = 0.0;
		bool carry = false;
		double blade = 0.0;
		bool has_yaw = false;
		double yaw = 0.0;
		bool has_tilt = false;
		double tilt = 0.0;
		uint32_t dive_flags = 0u;
		uint32_t anim_flags = 0u;
		double reach = 0.0;
		bool has_signal = false;
		int32_t signal = 0;     // ESnorkelerSignal: 0 None, 1 Ready, 2 Stop, 3 Goal
		bool has_kick_phase = false;
		double kick_phase = 0.0; // radians [0, 2*pi)
		bool has_body_roll = false;
		double body_roll = 0.0;  // degrees [-90, 90]
	};

	struct ReplayRow
	{
		double t = 0.0;
		bool has_clock = false;
		double clock = 0.0;
		std::string phase = "Playing";
		std::string carrier;
		Vec3 puck;
		bool has_puck_rot = false;
		Rot3 puck_rot;
		int32_t motion = 0;     // EPuckMotion: 0 Resting, 1 Carried, 2 Sliding, 3 Flying
		int32_t score_white = 0;
		int32_t score_black = 0;
		bool discontinuity = false;
		std::string play_phase_white;
		std::string play_phase_black;
		std::vector<PawnSample> pawns;
		std::vector<PuckSubSample> puck_sub;
	};

	struct ReplayEvent
	{
		double t = 0.0;
		std::string kind;    // "goal" | "foul"
		std::string team;    // "WHITE" | "BLACK" | ""
		std::string detail;
	};

	struct ReplayHeader
	{
		int32_t format_version = 0;
		std::string name;
		std::string date;
		std::string mode;    // "live" | "bot" | "sim" | "coach"
		std::string setup;   // "1v1" | "3v3" | "6v6" | "camera" | "free" | "sim"
		std::string venue;   // "outdoor" | "indoor" | "beach" | "night" | "natatorium"
		std::string court = "standard"; // "standard" | "club"
		std::string pool = "50m";       // "50m" | "25m"
		std::string team_white = "White";
		std::string team_black = "Black";
		int32_t score_white = 0;
		int32_t score_black = 0;
		double duration = 0.0;
		double sample_hz = kDefaultSampleHz;
		bool truncated = false;
		int32_t dropped_rows = 0;
	};

	struct ReplayData
	{
		ReplayHeader header;
		std::vector<RosterEntry> roster;
		std::vector<ReplayEvent> events;
		std::vector<ReplayRow> rows;
		uint32_t missing_fields = Missing_None;
	};

	struct SampledPawn
	{
		std::string name;
		std::string team;
		std::string pos;
		std::string state;
		std::string detail;
		std::string rule;
		bool ai = true;
		Vec3 loc;
		Vec3 velocity;
		int32_t swim = 1;
		double breath = 1.0;
		double speed = 0.0;
		bool carry = false;
		double yaw = 0.0;
		bool has_tilt = false;
		double tilt = 0.0;
		uint32_t dive_flags = 0u;
		uint32_t anim_flags = 0u;
		double reach = 0.0;
		int32_t signal = 0;
		bool has_kick_phase = false;
		double kick_phase = 0.0;
		bool has_body_roll = false;
		double body_roll = 0.0;
		bool snapped = false;
	};

	struct SampledFrame
	{
		double t = 0.0;
		double clock = 0.0;
		std::string phase = "Playing";
		std::string carrier;
		Vec3 puck;
		Vec3 puck_velocity;
		bool has_puck_rot = false;
		Rot3 puck_rot;
		int32_t motion = 0;
		int32_t score_white = 0;
		int32_t score_black = 0;
		bool snapped = false;
		size_t row_index = 0;
		std::vector<SampledPawn> pawns;
	};

	struct ReplayFileEntry
	{
		std::string filename;
		int64_t mtime_epoch = 0;
	};

	// ---- Angles ---------------------------------------------------------------------------------
	double NormalizeAngleDeg(double deg);
	double ShortestAngleDeltaDeg(double from_deg, double to_deg);
	double LerpAngleDeg(double from_deg, double to_deg, double alpha);

	// ---- Filename safety & retention ------------------------------------------------------------
	/** True iff filename is a bare `.json` name with no directory separators, drive prefixes,
	    parent traversal (`..`), leading dot or control characters. */
	bool IsSafeReplayFilename(const std::string& filename);
	/** True iff filename is both safe AND owned by this game (`uwh_replay_*.json`). */
	bool IsOwnedReplayFilename(const std::string& filename);
	/** Return the filenames of oldest owned replays to remove so at most `max_keep` owned replays
	    remain. Non-owned files are never returned. */
	std::vector<std::string> PlanRetentionPrune(const std::vector<ReplayFileEntry>& entries, size_t max_keep);

	// ---- Legacy compatibility description -------------------------------------------------------
	/** Human-readable English summary of what fields were absent (empty when none). */
	std::string DescribeMissingFields(uint32_t missing_bits);

	// ---- Parse / Validate / Serialize -----------------------------------------------------------
	bool ParseReplayJson(const std::string& json_text, ReplayData& out, std::string& out_error);
	/** Fast header-only parse from the first kHeaderPrefixBytes of a v1/v2 replay file.
	    Stops at the first large array ("roster", "events", "rows", "r") without needing the rest
	    of the file. Returns false on malformed/foreign files or legacy v0 files without a leading
	    format_version header. */
	bool ParseReplayHeaderPrefix(const std::string& prefix_text, ReplayHeader& out_header, std::string& out_error);
	bool ValidateReplay(const ReplayData& data, std::string& out_error);
	/** Serializes ReplayData in compact format_version 2 JSON (header first, full roster, compact
	    array rows "r", optional 30 Hz puck sub-samples). */
	std::string SerializeReplayJson(const ReplayData& data);

	// ---- Events & Playback Interpolation --------------------------------------------------------
	void DeriveEventsFromRows(const std::vector<ReplayRow>& rows, std::vector<ReplayEvent>& out_events);
	bool SampleReplayAt(const ReplayData& data, double time_sec, SampledFrame& out);
	/** Find the next (direction >= 0) or previous (direction < 0) goal/foul event relative to
	    `current_time`. Returns false if the replay has no events. */
	bool FindNextEvent(const ReplayData& data, double current_time, int direction, ReplayEvent& out_event);
}
