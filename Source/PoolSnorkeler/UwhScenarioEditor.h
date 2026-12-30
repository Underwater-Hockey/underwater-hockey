// Underwater Hockey - engine-free scenario editor data model, lossless play JSON DOM/serializer,
// pitch-frame clamping & collision resolution, undo stack, and filename safety checks.
//
// Deliberately free of every Unreal Engine header so it compiles both inside PoolSnorkeler and
// standalone in tests/scenario_editor/test_scenario_editor.cpp (and tests/test_scenario_editor.py).
// Format contract: docs/coach_mode.md and docs/coach_play.schema.json.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "UwhCourtGeometry.h"

namespace UwhScenario
{
	// Court geometry (CLAUDE.md "Conventions" & FUwhPlayFrame).
	inline constexpr double kCourtMinX = 1250.0;
	inline constexpr double kCourtMaxX = 3750.0;
	inline constexpr double kCourtMinY = 500.0;
	inline constexpr double kCourtMaxY = 2000.0;
	inline constexpr double kCourtLength = kCourtMaxX - kCourtMinX; // 2500 cm
	inline constexpr double kCourtWidth = kCourtMaxY - kCourtMinY;  // 1500 cm
	inline constexpr double kFloorZ = -300.0;
	inline constexpr double kBottomZ = -260.0;
	inline constexpr double kSurfaceZ = -65.0;

	// Editor placement bounds & spacing.
	inline constexpr double kSwimmerMarginU = 0.03; // 75 cm inside goal lines
	inline constexpr double kSwimmerMarginV = 0.04; // 60 cm inside side walls
	inline constexpr double kPuckMarginU = 0.02;    // 50 cm inside goal lines
	inline constexpr double kPuckMarginV = 0.03;    // 45 cm inside side walls
	inline constexpr double kMinSwimmerSeparationCm = 110.0;

	// Limits.
	inline constexpr int kMinTeamSwimmers = 1;
	inline constexpr int kMaxTeamSwimmers = 6;
	inline constexpr int kMinReferees = 0;
	inline constexpr int kMaxReferees = 3;
	inline constexpr int kMinSeconds = 10;
	inline constexpr int kMaxSeconds = 120;
	inline constexpr size_t kMaxUndoDepth = 40;
	inline constexpr size_t kMaxPlayFileBytes = 512u * 1024u;
	inline constexpr int kMaxOwnPlays = 30;
	inline constexpr int kMaxJsonDepth = 32;
	inline constexpr size_t kMaxBaseFilenameLen = 64;
	inline constexpr size_t kMaxPlayNameLen = 64;

	// ---- Lossless JSON DOM --------------------------------------------------

	enum class JsonType : uint8_t
	{
		Null = 0,
		Bool,
		Number,
		String,
		Array,
		Object
	};

	struct JsonValue
	{
		JsonType type = JsonType::Null;
		bool b = false;
		double num = 0.0;
		bool is_int = false;
		int64_t i64 = 0;
		std::string str;
		std::vector<JsonValue> arr;
		std::vector<std::pair<std::string, JsonValue>> obj;

		static JsonValue MakeNull();
		static JsonValue MakeBool(bool v);
		static JsonValue MakeInt(int64_t v);
		static JsonValue MakeNumber(double v);
		static JsonValue MakeString(std::string v);
		static JsonValue MakeArray();
		static JsonValue MakeObject();

		bool IsNull() const { return type == JsonType::Null; }
		bool IsBool() const { return type == JsonType::Bool; }
		bool IsNumber() const { return type == JsonType::Number; }
		bool IsString() const { return type == JsonType::String; }
		bool IsArray() const { return type == JsonType::Array; }
		bool IsObject() const { return type == JsonType::Object; }

		const JsonValue* Find(const std::string& key) const;
		JsonValue* Find(const std::string& key);
		JsonValue& Set(const std::string& key, JsonValue val);
		bool Erase(const std::string& key);
		bool Equals(const JsonValue& other, double eps = 1e-6) const;
	};

	bool ParseJson(const std::string& text, JsonValue& out, std::string& out_error,
		size_t max_bytes = kMaxPlayFileBytes, int max_depth = kMaxJsonDepth);
	std::string SerializeJson(const JsonValue& val, bool pretty = true);

	// ---- Pitch frame & formations -------------------------------------------

	void UVToWorld(double u, double v, bool attacking_black, double& out_x, double& out_y,
		const UwhCourt::CourtGeometry& court = UwhCourt::MakeCourtGeometry(UwhCourt::ECourtSize::Standard));
	void WorldToUV(double x, double y, bool attacking_black, double& out_u, double& out_v,
		const UwhCourt::CourtGeometry& court = UwhCourt::MakeCourtGeometry(UwhCourt::ECourtSize::Standard));
	void ClampSwimmerUV(double& u, double& v);
	void ClampPuckUV(double& u, double& v);

	const std::vector<std::string>& KnownFormations();
	const std::vector<std::string>& FormationPositions(const std::string& formation);
	bool IsKnownFormation(const std::string& formation);
	bool IsKnownPosition(const std::string& pos);
	bool IsKnownOpponentsMode(const std::string& mode);
	bool IsKnownBreathMode(const std::string& mode);

	// ---- Filename & path safety ---------------------------------------------

	bool IsReservedWindowsName(const std::string& stem);
	bool IsSafePlayFilename(const std::string& filename);
	std::string SanitizePlayFilename(const std::string& display_name);
	std::string MakeDisplayTitle(const std::string& name_or_stem);

	// ---- Editor model -------------------------------------------------------

	enum class SwimmerJob : uint8_t
	{
		Normal = 0,     // "default"
		Hold,           // hold here, face puck
		GoTo,           // go_to tapped point (target_u, target_v), depth bottom
		ChasePuck,      // "chase_puck"
		CarryToGoal,    // carry_to their_goal (when carrying) else chase_puck
		PassTo,         // pass_to pass_target (when carrying) else default
		Preserved       // untouched custom rule from loaded play
	};

	const char* JobName(SwimmerJob job);

	struct Swimmer
	{
		int id = 0;
		bool is_opponent = false;
		std::string pos;
		double u = 0.5;
		double v = 0.5;
		bool down = true;
		double breath = -1.0; // < 0 = omitted / full
		SwimmerJob job = SwimmerJob::Normal;
		double target_u = 0.75;
		double target_v = 0.5;
		std::string pass_target;
		// Editing-fidelity tracking for lossless round-trip of loaded plays.
		bool pos_edited = true;
		bool job_edited = false;
		std::string original_pos;
	};

	struct State
	{
		std::string name = "custom-play";
		std::string description;
		std::string team_spec = "White"; // "any" | "White" | "Black"
		bool attacking_black = false;
		std::string formation = "3-3";
		std::string opponents = "default"; // "default" | "passive" | "static" | "scripted"
		std::string breath = "generous";   // "real" | "generous" | "off"
		int referees = 0;
		int seconds = 30;
		int seed = 7;
		bool kickoff = false;
		double puck_u = 0.5;
		double puck_v = 0.5;
		bool puck_edited = false;
		int carrier_id = -1; // Swimmer::id or -1 for loose puck
		std::vector<Swimmer> swimmers;
		int next_swimmer_id = 1;
		int selected_id = -1; // -1 none, -2 puck, >= 1 swimmer id

		bool dirty_meta = false;
		bool dirty_setup = false;
		bool dirty_phases = false;
		bool team_changed = false;
	};

	class Editor
	{
	public:
		Editor();

		/** Start a blank scenario (empty court, puck at centre, 3-3, White attacking). */
		void NewBlank(bool attacking_black = false, const std::string& formation = "3-3");

		/** Load an existing play JSON into the editor, preserving all untouched fields/phases. */
		bool LoadFromJson(const std::string& json_text, std::string& out_error,
			bool is_shipped = false, const std::string& filename = "");

		/** Validate the current state for saving / running. */
		bool ValidateForSave(std::vector<std::string>& out_errors) const;

		/** Serialize to play JSON (passes FUwhPlayLoader::Load and test_playbook.py rules). */
		bool SaveToJson(std::string& out_json, std::string& out_error) const;

		// ---- Swimmers & puck ------------------------------------------------
		int AddSwimmer(bool is_opponent, double u, double v);
		bool RemoveSwimmer(int id);
		bool MoveSwimmer(int id, double u, double v);
		bool MovePuck(double u, double v);

		/** Drag session: BeginDrag captures one undo snapshot; Preview updates live; EndDrag finalizes. */
		void BeginDrag();
		bool MoveSwimmerPreview(int id, double u, double v);
		bool MovePuckPreview(double u, double v);
		void EndDrag(bool commit);

		bool SetSwimmerPosition(int id, const std::string& pos);
		bool CycleSwimmerPosition(int id, int delta);
		bool SetSwimmerDown(int id, bool down);
		bool SetCarrier(int id); // -1 clears carrier (loose puck)
		bool SetSwimmerJob(int id, SwimmerJob job);
		bool SetSwimmerJobTarget(int id, double u, double v);
		bool SetSwimmerPassTarget(int id, const std::string& teammate_pos);
		bool CycleSwimmerPassTarget(int id, int delta);

		void Select(int id) { state_.selected_id = id; }
		int SelectedId() const { return state_.selected_id; }

		// ---- Scenario settings ----------------------------------------------
		void SetCourtGeometry(const UwhCourt::CourtGeometry& court) { court_ = court; }
		const UwhCourt::CourtGeometry& GetCourtGeometry() const { return court_; }
		void SetAttackingTeam(bool attacking_black);
		bool SetFormation(const std::string& formation);
		bool SetOpponentsMode(const std::string& mode);
		bool SetBreathMode(const std::string& mode);
		void SetReferees(int count);
		void SetSeconds(int seconds);
		void SetName(const std::string& name);
		void SetDescription(const std::string& desc);

		// ---- Undo & dirty tracking ------------------------------------------
		bool CanUndo() const { return !undo_stack_.empty(); }
		size_t UndoCount() const { return undo_stack_.size(); }
		bool Undo();
		bool HasUnsavedChanges() const { return revision_ != clean_revision_; }
		void MarkSaved(const std::string& filename);

		// ---- Queries --------------------------------------------------------
		const State& GetState() const { return state_; }
		const Swimmer* FindSwimmer(int id) const;
		Swimmer* FindSwimmer(int id);
		int CountTeam(bool is_opponent) const;
		bool IsShipped() const { return is_shipped_; }
		const std::string& SourceFilename() const { return source_filename_; }
		int LoadedPhaseCount() const { return loaded_phase_count_; }
		bool HasLaterPhases() const { return loaded_phase_count_ > 1; }

	private:
		void PushUndo();
		void PushUndoSnapshot(const State& snap);
		void ResolveSeparation(int moved_id);
		std::string PickNextFreePosition(bool is_opponent) const;
		std::string PickDefaultPassTarget(int swimmer_id) const;
		void EnsureValidPassTargets();
		bool ResolvePointFromBase(const JsonValue& pt, const JsonValue* points_obj,
			double puck_u, double puck_v, double& out_u, double& out_v) const;

		State state_;
		UwhCourt::CourtGeometry court_ = UwhCourt::MakeCourtGeometry(UwhCourt::ECourtSize::Standard);
		JsonValue base_json_;
		bool has_base_ = false;
		bool is_shipped_ = false;
		std::string source_filename_;
		int loaded_phase_count_ = 0;

		std::vector<State> undo_stack_;
		bool drag_active_ = false;
		bool drag_changed_ = false;
		State drag_start_state_;

		int revision_ = 0;
		int clean_revision_ = 0;
	};
}
