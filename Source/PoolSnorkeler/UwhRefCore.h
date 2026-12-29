// PoolSnorkeler - Ref Desk core: the underwater-hockey match clock, the penalty box, team and
// referee time-outs, penalty shots, the event log, the match report and the tournament table.
// Design, rules basis and the screen-by-screen UX: docs/tournament_manager.md.
//
// Plain C++17 on purpose (std::string / std::vector, no UObject, no engine header): the very same
// file compiles inside the module and stand-alone under tests/ref_core/, so every timing rule is
// unit tested without an engine (`python3 tests/test_ref_core.py`). The Unreal side
// (UwhRefDesk.h/.cpp, UwhRefDeskHUD.*, UwhRefDeskPlayerController.*) owns persistence, input,
// drawing and haptics and only ever talks to this file through Match / Tournament.
//
// Three properties everything below is built around:
//   - Integer milliseconds. No float clock, so no drift and exact threshold crossings.
//   - Event sourcing. A match is its setup plus the list of accepted Commands, each stamped with
//     the wall time it was issued at. State is a pure function of that list and "now": the save
//     file is the command list, resuming after the app was killed is a replay followed by
//     AdvanceTo(now) (the real match kept going while the phone was off, so the clock does too),
//     and UNDO is "drop the last command and replay".
//   - Alerts are produced by the core (crossing one minute left, a penalty expiring, half time...)
//     and drained by the UI, which turns them into haptics and flashes. A replay is muted, so a
//     resume or an undo never re-buzzes the whole match.
//
// Naming: the module unity-builds every .cpp into one translation unit with the engine's macros
// in scope, so nothing here is called check / verify / IN / OUT / DrawText / Rectangle or any
// other name UE or windows.h defines as a macro.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace UwhRef
{
	using Ms = std::int64_t;

	constexpr Ms SecondsMs(Ms Value) { return Value * 1000; }
	constexpr Ms MinutesMs(Ms Value) { return Value * 60000; }

	// ---------------------------------------------------------------------------------------------
	// Enums
	// ---------------------------------------------------------------------------------------------

	/** The two CMAS teams by cap colour. None is "no team" (a referee time-out, a note). */
	enum class Side : std::uint8_t { White = 0, Black = 1, None = 2 };
	inline int SideIndex(Side Team) { return Team == Side::Black ? 1 : 0; }
	inline Side OtherSide(Side Team) { return Team == Side::White ? Side::Black : (Team == Side::Black ? Side::White : Side::None); }
	const char* SideName(Side Team);

	/** Where the match is. Play periods run the game clock; break periods run a break countdown. */
	enum class Period : std::uint8_t
	{
		PreGame,
		FirstHalf,
		HalfTime,
		SecondHalf,
		OvertimeBreak,      // the break before the first overtime period
		OvertimeFirst,
		OvertimeHalfTime,
		OvertimeSecond,
		SuddenDeathBreak,
		SuddenDeath,        // no time limit; the first goal wins (the clock counts up)
		Final,
	};
	bool IsPlayPeriod(Period Per);
	bool IsBreakPeriod(Period Per);
	/** "1ST HALF", "HALF TIME", ... (upper case, the scoreboard reads it). */
	const char* PeriodName(Period Per);
	/** "1H", "HT", "2H", "OTB", "OT1", "OTH", "OT2", "SDB", "SD", "FT", "PRE" for the log and report. */
	const char* PeriodShort(Period Per);

	/** When the game clock stops for a break in play.
	    CMAS: running time, except that "the match clock will be stopped during all breaks in play
	    excepting a goal" in the last two minutes of the second half, of the second overtime period
	    and throughout sudden death. Time-outs and penalty shots stop it under every policy. */
	enum class ClockPolicy : std::uint8_t { RunningTime, StopTimeLastMinutes, StopTimeAlways };
	const char* ClockPolicyName(ClockPolicy Policy);

	/** Why play is stopped. */
	enum class StopReason : std::uint8_t { None, Infringement, Goal, TeamTimeout, RefereeTimeout, PenaltyShot, PeriodEnd };
	const char* StopReasonName(StopReason Reason);

	enum class PenaltyType : std::uint8_t { Caution, Timed, Ejection };

	/** Pending = awarded, player not in the box yet (CMAS: the time "does not start until the
	    infringing player is in the penalty box"). Serving = counting down with the game clock.
	    Complete = served, waiting for the timekeeper to send the player back in. */
	enum class PenaltyState : std::uint8_t { Pending, Serving, Complete, Released, Ejected, Caution, Voided };
	const char* PenaltyStateName(PenaltyState State);

	enum class GoalKind : std::uint8_t { Normal, PenaltyGoal, PenaltyShot };

	/** Setup = awarded, players positioning; Running = the shot clock is going; TimeUp = expired,
	    waiting for the referee's result. */
	enum class ShotState : std::uint8_t { None, Setup, Running, TimeUp };

	enum class ResultKind : std::uint8_t { None, Regulation, Overtime, SuddenDeath, Draw, Forfeit, Abandoned };
	const char* ResultName(ResultKind Result);

	// ---------------------------------------------------------------------------------------------
	// Rules
	// ---------------------------------------------------------------------------------------------

	/** Every number the clock depends on. Defaults are the CMAS championship format; the presets
	    below cover the common club formats. Rule numbers and the editions they come from are in
	    docs/tournament_manager.md - several are tournament choices, which is why all of it is data. */
	struct Rules
	{
		std::string Name = "CMAS championship";

		Ms HalfMs = MinutesMs(15);
		Ms HalfTimeMs = MinutesMs(3);

		ClockPolicy Clock = ClockPolicy::StopTimeLastMinutes;
		/** StopTimeLastMinutes: how long before the end of the 2nd half / 2nd overtime the clock
		    starts stopping at every break in play. */
		Ms StopTimeWindowMs = MinutesMs(2);
		/** CMAS stops the clock for every break "excepting a goal". Some leagues stop for goals too. */
		bool GoalStopsClock = false;

		int TimeoutsPerHalf = 1;
		Ms TimeoutMs = SecondsMs(60);
		/** Heads-up this long before a team time-out ends. */
		Ms TimeoutWarningMs = SecondsMs(15);
		/** CMAS: no time-out in either overtime period or in sudden death. */
		bool TimeoutsInOvertime = false;

		/** Only applied to a match that needs a winner (a knockout fixture) and is tied. */
		bool OvertimeEnabled = true;
		Ms OvertimeBreakMs = MinutesMs(3);
		Ms OvertimeHalfMs = MinutesMs(5);
		Ms OvertimeHalfTimeMs = MinutesMs(1);
		bool SuddenDeathEnabled = true;
		Ms SuddenDeathBreakMs = MinutesMs(1);

		Ms PenaltyShotMs = SecondsMs(30);
		/** CMAS: an attacker must take possession within five seconds or the shot is defended. */
		Ms PenaltyShotPossessionMs = SecondsMs(5);

		/** Heads-up this long before a time penalty is served, so the player is ready at the wall. */
		Ms PenaltyReturnWarningMs = SecondsMs(10);
		/** False (CMAS): the penalty clock waits for the IN BOX tap. True: it starts on the award. */
		bool PenaltyStartsOnAward = false;
		/** Whether an ejected player leaves the team a player short for the rest of the game. A
		    tournament decision; the core only changes the "in water" count shown to the deck. */
		bool EjectionLeavesTeamShort = false;

		/** CMAS 15.1.6: restart "when the scoring team is ready or thirty (30) seconds after a goal". */
		Ms GoalRestartMs = SecondsMs(30);

		Ms OneMinuteWarningMs = MinutesMs(1);
		/** Haptic tick on each of the last N seconds of a timed play period. */
		Ms FinalCountdownMs = SecondsMs(10);
		/** "Teams to the walls" this long before a break ends. */
		Ms BreakWarningMs = SecondsMs(30);

		int PlayersInWater = 6;

		int PointsWin = 3;
		int PointsDraw = 1;
		int PointsLoss = 0;
	};

	/** 2 x 15 min, 3 min half time, stop time in the last 2 min, 1 time-out per half, overtime 2 x 5
	    then sudden death for knockout games. */
	Rules CmasChampionshipRules();
	/** 2 x 10 min, 2 min half time, stop time in the last minute, 1 time-out per half, sudden death
	    after a 1 min break for knockout games. */
	Rules ClubTournamentRules();
	/** 2 x 10 min running time, 2 min half time, no time-outs, no overtime. */
	Rules ScrimmageRules();
	int PresetCount();
	Rules PresetRules(int Index);

	// ---------------------------------------------------------------------------------------------
	// Commands (input), events (the record), penalties, alerts (output)
	// ---------------------------------------------------------------------------------------------

	enum class CommandKind : std::uint8_t
	{
		StartPlay,          // the buzzer: start a period, end a break, restart after a stoppage
		StopPlay,           // the buzzer: stop play for an infringement
		Goal,               // Team scored, Cap = scorer (0 unknown), A = GoalKind, B = offending cap (penalty goal)
		Penalty,            // Team offended, Cap = player (0 = team / captain to designate), A = PenaltyType, B = duration ms, Text = infringement
		PenaltyInBox,       // A = penalty id: the player is in the box, the time starts
		ReleasePlayer,      // A = penalty id: served time, player sent back in
		TeamTimeout,        // Team
		RefereeTimeout,
		PenaltyShotAward,   // Team = awarded to (attacking), Cap = offender, Text = infringement
		PenaltyShotStart,
		PenaltyShotResult,  // A = 1 goal / 0 defended, Cap = scorer
		AdjustClock,        // A = change to the displayed time, ms (+ = more time left on a countdown)
		SetCap,             // A = event id, Cap = corrected cap number
		VoidEvent,          // A = event id
		EndPeriod,          // manual end of a play period, or skip the rest of a break
		SwapEnds,
		Forfeit,            // Team = winner, Text = reason
		Abandon,            // Text = reason
		Note,               // Text
	};
	const char* CommandKindName(CommandKind Kind);
	bool ParseCommandKind(const std::string& Name, CommandKind& OutKind);

	struct Command
	{
		CommandKind Kind = CommandKind::Note;
		/** Wall time, ms since the match was created. */
		Ms AtMs = 0;
		Side Team = Side::None;
		int Cap = 0;
		std::int64_t A = 0;
		std::int64_t B = 0;
		std::string Text;
	};

	enum class EventKind : std::uint8_t
	{
		PeriodStart, PeriodEnd, PlayStart, PlayStop, Goal, Penalty, PenaltyServing, PenaltyComplete,
		PlayerReleased, TeamTimeout, TimeoutEnd, RefereeTimeout, PenaltyShotAwarded, PenaltyShotStarted,
		PenaltyShotResult, ClockAdjusted, EndsSwapped, CapChanged, EventVoided, MatchEnd, Note,
	};
	const char* EventKindName(EventKind Kind);

	/** One line of the match record. GameMs is the game time elapsed in Per when it happened. */
	struct Event
	{
		int Id = 0;
		EventKind Kind = EventKind::Note;
		Ms AtMs = 0;
		Period Per = Period::PreGame;
		Ms GameMs = 0;
		Side Team = Side::None;
		int Cap = 0;
		std::int64_t A = 0;
		std::int64_t B = 0;
		std::string Text;
		bool Voided = false;
	};

	struct PenaltyEntry
	{
		int Id = 0;
		/** The Penalty event this entry came from. */
		int EventId = 0;
		Side Team = Side::None;
		int Cap = 0;
		PenaltyType Type = PenaltyType::Timed;
		PenaltyState State = PenaltyState::Pending;
		Ms DurationMs = 0;
		Ms ServedMs = 0;
		std::string Infringement;
		Period AwardedPer = Period::PreGame;
		Ms AwardedGameMs = 0;
		bool ReturnWarned = false;
		Ms RemainingMs() const { return DurationMs > ServedMs ? DurationMs - ServedMs : 0; }
		/** Still keeping a player out of the water. */
		bool IsActive() const { return State == PenaltyState::Pending || State == PenaltyState::Serving || State == PenaltyState::Complete; }
	};

	enum class AlertKind : std::uint8_t
	{
		PeriodStarted, PlayResumed, PlayStopped, GoalScored, PenaltyAwarded, PenaltyServing,
		PenaltyReturnSoon, PenaltyComplete, PlayerReleased, OneMinute, StopTimeWindow, CountdownTick,
		PeriodEnded, BreakWarning, BreakOver, TimeoutStarted, TimeoutWarning,
		TimeoutOver, RefereeTimeout, PenaltyShotAwarded, PenaltyShotStarted, PenaltyShotPossession,
		PenaltyShotTimeUp, PenaltyShotResult, GoalRestartDue, MatchFinished, EventVoided, CapChanged,
		ClockAdjusted, EndsSwapped, Undone, Rejected, Info,
	};

	/** How hard the UI should shout. Tap: a button acknowledgement. Info: logged, a light tick.
	    Notice: banner. Major: banner + flash + strong haptic. Critical: the same, and it stays
	    until acted on (a served penalty, the end of a period). */
	enum class AlertLevel : std::uint8_t { Tap, Info, Notice, Major, Critical };

	struct Alert
	{
		AlertKind Kind = AlertKind::Info;
		AlertLevel Level = AlertLevel::Info;
		Side Team = Side::None;
		int Cap = 0;
		/** Kind-specific: the countdown second, the penalty id, the period... */
		int Value = 0;
		Ms AtMs = 0;
		std::string Text;
	};

	// ---------------------------------------------------------------------------------------------
	// Match
	// ---------------------------------------------------------------------------------------------

	struct MatchSetup
	{
		std::string Id;
		std::string Label;
		std::string TournamentName;
		std::string FixtureId;
		std::string WhiteName = "WHITE";
		std::string BlackName = "BLACK";
		/** A knockout game: a tie at full time goes to overtime / sudden death. */
		bool NeedsWinner = false;
		/** Which end White starts at, as the deck sees it (the coin toss). Swapped at half time. */
		bool WhiteStartsLeft = true;
		std::string ChiefReferee;
		std::string WaterReferees;
		std::string Timekeeper;
		/** Wall clock (UTC ms since 1970) the match was created; every Command.AtMs is relative to it. */
		Ms CreatedUtcMs = 0;
		Rules MatchRules;
	};

	/** Everything that changes. Plain data; Match is the only writer. */
	struct MatchState
	{
		Period Per = Period::PreGame;
		/** Game time elapsed in a play period; break time elapsed in a break period. */
		Ms PeriodElapsedMs = 0;
		/** The last play period entered (a late goal recorded during a break is credited to it). */
		Period LastPlayPeriod = Period::PreGame;
		bool Live = false;
		StopReason Stop = StopReason::None;
		/** Wall time since play last stopped (for "stopped 0:12" on the deck). */
		Ms StoppedElapsedMs = 0;
		int Score[2] = { 0, 0 };
		bool WhiteOnLeft = true;

		int TimeoutsUsed[2] = { 0, 0 };
		Side TimeoutTeam = Side::None;
		int TimeoutEventId = 0;
		Ms TimeoutElapsedMs = 0;
		bool TimeoutWarned = false;

		bool RefTimeout = false;
		Ms RefTimeoutElapsedMs = 0;

		ShotState Shot = ShotState::None;
		Side ShotTeam = Side::None;
		int ShotEventId = 0;
		Ms ShotElapsedMs = 0;
		bool ShotPossessionWarned = false;
		/** Awarded after the buzzer (in a break, or once the match was final) for a foul before it:
		    CMAS "once a penalty shot has been awarded, it must be played, even if the match clock has
		    expired". A goal from it is credited to the period that just ended. During play the shot
		    simply stops the game clock, so the clock can never run out under a pending shot. */
		bool ShotAfterBuzzer = false;

		bool GoalRestartActive = false;
		Ms GoalRestartElapsedMs = 0;
		bool GoalRestartWarned = false;

		bool OneMinuteFired = false;
		bool StopWindowFired = false;
		/** Next whole second of the final countdown that gets a tick (0 = done). */
		int NextCountdownSecond = 0;
		bool BreakWarned = false;
		bool BreakOverFired = false;

		ResultKind Result = ResultKind::None;
		Side Winner = Side::None;
	};

	class Match
	{
	public:
		Match();
		explicit Match(const MatchSetup& InSetup);

		const MatchSetup& GetSetup() const { return Setup; }
		const Rules& GetRules() const { return Setup.MatchRules; }
		const MatchState& State() const { return S; }
		/** Wall time (ms since creation) the state has been advanced to. */
		Ms Now() const { return NowMs; }

		/** Run every clock forward to NowMs (never backwards), firing whatever crosses on the way. */
		void AdvanceTo(Ms InNowMs);
		/** Advance to Cmd.AtMs (clamped to Now()), then execute. Rejected commands change nothing,
		    are not logged and raise a Rejected alert; OutError (optional) says why. */
		bool Apply(const Command& Cmd, std::string* OutError = nullptr);

		bool CanUndo() const { return !Log.empty(); }
		/** "GOAL WHITE #7", for the undo confirmation. */
		std::string DescribeCommand(const Command& Cmd) const;
		std::string DescribeLastCommand() const;
		/** One line for the log screen: "GOAL  WHITE #7  penalty shot", "2 MIN  BLACK #3  Obstruction". */
		std::string DescribeEvent(const Event& Entry) const;
		/** Drop the last accepted command and rebuild by replaying the rest up to InNowMs. */
		bool Undo(Ms InNowMs);
		/** AdvanceTo without raising any alert: a resume after the app was closed. The deck sees
		    the state it lands in rather than a burst of every buzz it missed. */
		void CatchUpSilently(Ms InNowMs);

		const std::vector<Command>& Commands() const { return Log; }
		const std::vector<Event>& Events() const { return EventLog; }
		const std::vector<PenaltyEntry>& Penalties() const { return PenaltyBox; }
		const Event* FindEvent(int EventId) const;
		const PenaltyEntry* FindPenalty(int PenaltyId) const;
		/** Id of the entry the last accepted Penalty command created (0 if none yet). */
		int LastPenaltyId() const { return LastAwardedPenaltyId; }
		/** Hand the alerts raised since the last call to the UI. */
		std::vector<Alert> TakeAlerts();

		// ---- derived state ---------------------------------------------------------------------
		Ms PeriodLengthMs(Period Per) const;
		/** True in sudden death: the clock shows time played, not time left. */
		bool CountsUp() const { return S.Per == Period::SuddenDeath; }
		/** Time left in the period / break (or time played in sudden death). */
		Ms DisplayMs() const;
		bool ClockRunning() const;
		bool InStopWindow() const;
		/** Players this team may have in the water right now. */
		int Strength(Side Team) const;
		int TimeoutsLeft(Side Team) const;
		bool CanCallTimeout(Side Team) const;
		bool IsFinal() const { return S.Per == Period::Final; }
		Side LeftSide() const { return S.WhiteOnLeft ? Side::White : Side::Black; }
		const std::string& TeamName(Side Team) const;
		/** "RUNNING", "STOPPED - GOAL", "TIME-OUT WHITE", ... */
		std::string StatusLine() const;
		/** Number of times this cap has been sanctioned (cautions included), voids excluded. */
		int SanctionCount(Side Team, int Cap) const;
		/** Goals per team in a given play period (voids excluded). */
		void PeriodScore(Period Per, int& OutWhite, int& OutBlack) const;

		// ---- output ----------------------------------------------------------------------------
		std::string ReportText() const;
		std::string ReportCsv() const;
		std::string Serialize() const;
		static bool Deserialize(const std::string& Text, Match& Out, std::string* OutError);

	private:
		bool Execute(const Command& Cmd, std::string& OutError);
		/** Advance the clocks by DeltaMs exactly, stopping at every threshold on the way. */
		void Step(Ms DeltaMs);
		/** Fire every threshold that is due in the current state. */
		void FireDue();
		Ms NextThresholdMs() const;
		void ApplyDelta(Ms DeltaMs);

		bool StopStopsClock(StopReason Reason) const;
		void ResetPeriodFlags();
		void EnterPlayPeriod(Period Per);
		void EnterBreakPeriod(Period Per);
		void EndCurrentPeriod(bool bManual);
		void FinishMatch(ResultKind Kind);
		void StopPlayInternal(StopReason Reason);
		void BeginGoalRestart();
		/** A goal was added or voided after the period that decides the match ended (a late goal,
		    a goal from an after-the-buzzer penalty shot, a void in a final): finish, reopen for
		    extra time, or correct the result, whichever the new score calls for. */
		void ReevaluateResult();
		/** Credit a goal recorded outside play (EventId already added) to the last play period. */
		void CreditLateGoal(int EventId);
		/** Recompute the warning flags after the clock jumped (an adjustment). */
		void RecomputePeriodFlags();
		bool Tied() const { return S.Score[0] == S.Score[1]; }

		int AddEvent(EventKind Kind, Side Team, int Cap, std::int64_t A, std::int64_t B, const std::string& Text);
		Event* FindEventMutable(int EventId);
		PenaltyEntry* FindPenaltyMutable(int PenaltyId);
		void Raise(AlertKind Kind, AlertLevel Level, const std::string& Text, Side Team = Side::None, int Cap = 0, int Value = 0);
		std::string Who(Side Team, int Cap) const;

		MatchSetup Setup;
		MatchState S;
		Ms NowMs = 0;
		std::vector<Command> Log;
		std::vector<Event> EventLog;
		std::vector<PenaltyEntry> PenaltyBox;
		std::vector<Alert> Alerts;
		int NextEventId = 1;
		int NextPenaltyId = 1;
		int LastAwardedPenaltyId = 0;
		bool bMuted = false;
	};

	// ---------------------------------------------------------------------------------------------
	// Tournament
	// ---------------------------------------------------------------------------------------------

	struct RosterEntry
	{
		int Cap = 0;
		std::string Name;
	};

	struct TeamEntry
	{
		std::string Name;
		std::vector<RosterEntry> Roster;
		/** "J SMITH" for a cap, or "" when the roster does not list it. */
		std::string PlayerName(int Cap) const;
	};

	enum class FixtureStatus : std::uint8_t { Scheduled = 0, Live = 1, Final = 2 };

	struct Fixture
	{
		std::string Id;
		std::string Label;
		std::string White;
		std::string Black;
		/** Free text, as printed on the schedule ("10:30", "Sat 09:00"). */
		std::string Time;
		bool Knockout = false;
		FixtureStatus Status = FixtureStatus::Scheduled;
		int ScoreWhite = 0;
		int ScoreBlack = 0;
		ResultKind Result = ResultKind::None;
		Side Winner = Side::None;
		/** Id of the match that played it (its saved log and report are named after it). */
		std::string MatchId;
	};

	struct StandingRow
	{
		std::string Team;
		int Played = 0, Won = 0, Drawn = 0, Lost = 0, GoalsFor = 0, GoalsAgainst = 0, Points = 0;
		int GoalDifference() const { return GoalsFor - GoalsAgainst; }
	};

	struct Tournament
	{
		std::string Name = "Tournament";
		/** The rules every new match starts from. */
		Rules DefaultRules;
		std::vector<TeamEntry> Teams;
		std::vector<Fixture> Fixtures;
		/** Id of the match in progress, so the desk resumes it at launch. */
		std::string CurrentMatchId;
		bool HapticsEnabled = true;
		bool FlashEnabled = true;

		TeamEntry* FindTeam(const std::string& TeamName);
		const TeamEntry* FindTeam(const std::string& TeamName) const;
		Fixture* FindFixture(const std::string& FixtureId);
		/** Rename everywhere (fixtures included). False if the new name is taken or empty. */
		bool RenameTeam(const std::string& OldName, const std::string& NewName);
		/** Copy a finished (or abandoned / forfeited) match's result into its fixture. */
		void RecordResult(const Match& Played);
		/** Points, then goal difference, then goals for, then name. Only Final fixtures between two
		    registered teams count, and an abandoned one does not. */
		std::vector<StandingRow> Standings() const;

		std::string Serialize() const;
		static bool Deserialize(const std::string& Text, Tournament& Out, std::string* OutError);
	};

	// ---------------------------------------------------------------------------------------------
	// Formatting helpers (shared by the report and the UI, so they say the same thing)
	// ---------------------------------------------------------------------------------------------

	/** Clock face: "15:00", "1:05", and under a minute "59.4" when bTenths (truncated, never rounded up). */
	std::string FormatClock(Ms Value, bool bTenths);
	/** Always "mm:ss" (truncated), for the log and the report. */
	std::string FormatMmSs(Ms Value);
	/** "2026-10-22 13:05 UTC" from UTC ms since 1970. */
	std::string FormatUtc(Ms UtcMs);
	/** "2 MIN", "1:30", "EJECTION", "CAUTION". */
	std::string PenaltyLabel(PenaltyType Type, Ms DurationMs);
	/** True when Id is non-empty, <= 64 chars, and contains only ASCII letters, digits, '_' or '-'. */
	bool IsValidId(const std::string& Id);
}
