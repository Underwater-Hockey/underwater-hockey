// Unit tests for Source/PoolSnorkeler/UwhRefCore.* - the Ref Desk match engine.
// Built and run by tests/test_ref_core.py (g++ or clang++, -Wall -Wextra -Wshadow -Werror), no engine.
#include "UwhRefCore.h"

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

using namespace UwhRef;

namespace
{
	int GFailures = 0;
	int GChecks = 0;
	const char* GCurrentTest = "";

#define EXPECT_TRUE(Cond) do { ++GChecks; if (!(Cond)) { ++GFailures; std::printf("  FAIL %s:%d [%s] %s\n", __FILE__, __LINE__, GCurrentTest, #Cond); } } while (0)
#define EXPECT_EQ(A, B) do { ++GChecks; const long long VA = static_cast<long long>(A); const long long VB = static_cast<long long>(B); if (VA != VB) { ++GFailures; std::printf("  FAIL %s:%d [%s] %s == %s  (%lld vs %lld)\n", __FILE__, __LINE__, GCurrentTest, #A, #B, VA, VB); } } while (0)
#define EXPECT_STR(A, B) do { ++GChecks; const std::string VA = (A); const std::string VB = (B); if (VA != VB) { ++GFailures; std::printf("  FAIL %s:%d [%s] %s == %s  (\"%s\" vs \"%s\")\n", __FILE__, __LINE__, GCurrentTest, #A, #B, VA.c_str(), VB.c_str()); } } while (0)
#define EXPECT_CONTAINS(Hay, Needle) do { ++GChecks; const std::string VH = (Hay); if (VH.find(Needle) == std::string::npos) { ++GFailures; std::printf("  FAIL %s:%d [%s] \"%s\" not in output\n", __FILE__, __LINE__, GCurrentTest, Needle); } } while (0)

	/** A match plus a wall clock, so a test reads like a timeline. */
	struct Desk
	{
		Match M;
		Ms T = 0;
		std::vector<Alert> Seen;

		explicit Desk(const Rules& R, bool bKnockout = false)
		{
			MatchSetup Setup;
			Setup.Id = "M1";
			Setup.Label = "Pool A game 1";
			Setup.TournamentName = "Test Cup";
			Setup.WhiteName = "Sharks";
			Setup.BlackName = "Rays";
			Setup.NeedsWinner = bKnockout;
			Setup.CreatedUtcMs = 1761134400000LL;   // 2025-10-22 12:00 UTC
			Setup.MatchRules = R;
			M = Match(Setup);
		}

		void Wait(Ms Delta) { T += Delta; M.AdvanceTo(T); Drain(); }
		bool Do(CommandKind Kind, Side Team = Side::None, int Cap = 0, long long A = 0, long long B = 0, const std::string& Text = "")
		{
			Command Cmd;
			Cmd.Kind = Kind;
			Cmd.AtMs = T;
			Cmd.Team = Team;
			Cmd.Cap = Cap;
			Cmd.A = A;
			Cmd.B = B;
			Cmd.Text = Text;
			const bool bOk = M.Apply(Cmd);
			Drain();
			return bOk;
		}
		void Drain() { for (const Alert& A : M.TakeAlerts()) { Seen.push_back(A); } }
		int Count(AlertKind Kind) const { int N = 0; for (const Alert& A : Seen) { if (A.Kind == Kind) { ++N; } } return N; }
		const Alert* Last(AlertKind Kind) const { const Alert* Found = nullptr; for (const Alert& A : Seen) { if (A.Kind == Kind) { Found = &A; } } return Found; }
		void ClearSeen() { Seen.clear(); }
		Ms Elapsed() const { return M.State().PeriodElapsedMs; }
		Period Per() const { return M.State().Per; }
	};

	void Run(const char* Name, const std::function<void()>& Body)
	{
		GCurrentTest = Name;
		const int Before = GFailures;
		Body();
		std::printf("%s %s\n", GFailures == Before ? "ok  " : "FAIL", Name);
	}

	// ---------------------------------------------------------------------------------------------

	void TestFormatting()
	{
		EXPECT_STR(FormatClock(MinutesMs(15), true), "15:00");
		EXPECT_STR(FormatClock(MinutesMs(1) + 5000, true), "1:05");
		EXPECT_STR(FormatClock(59999, true), "59.9");
		EXPECT_STR(FormatClock(400, true), "0.4");
		EXPECT_STR(FormatClock(59999, false), "0:59");
		EXPECT_STR(FormatClock(-5, true), "0.0");
		EXPECT_STR(FormatMmSs(SecondsMs(442)), "07:22");
		EXPECT_STR(FormatUtc(1761134400000LL), "2025-10-22 12:00 UTC");
		EXPECT_STR(FormatUtc(951782400000LL), "2000-02-29 00:00 UTC");
		EXPECT_STR(PenaltyLabel(PenaltyType::Timed, MinutesMs(2)), "2 MIN");
		EXPECT_STR(PenaltyLabel(PenaltyType::Timed, SecondsMs(90)), "1:30");
		EXPECT_STR(PenaltyLabel(PenaltyType::Ejection, 0), "EJECTION");
	}

	void TestRegulationFlowAndHalfTime()
	{
		Desk D(CmasChampionshipRules());
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::PreGame));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(15));
		EXPECT_TRUE(!D.Do(CommandKind::Goal, Side::White, 7));   // not started
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::FirstHalf));
		EXPECT_TRUE(D.M.ClockRunning());
		EXPECT_TRUE(D.M.State().WhiteOnLeft);

		D.Wait(MinutesMs(5));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(10));
		EXPECT_TRUE(D.Do(CommandKind::Goal, Side::White, 7));
		EXPECT_EQ(D.M.State().Score[0], 1);
		EXPECT_TRUE(!D.M.State().Live);
		EXPECT_TRUE(D.M.ClockRunning());   // running time: a goal never stops it
		D.Wait(SecondsMs(20));
		EXPECT_EQ(D.Elapsed(), MinutesMs(5) + SecondsMs(20));
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));

		D.Wait(SecondsMs(40));
		EXPECT_TRUE(D.Do(CommandKind::StopPlay));
		EXPECT_TRUE(D.M.ClockRunning());   // first half, running time: an infringement does not stop it
		D.Wait(SecondsMs(10));
		EXPECT_EQ(D.Elapsed(), MinutesMs(6) + SecondsMs(10));
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));

		// Run the half out in one jump: exactly one 1-minute alert, ten countdown ticks, then half time.
		D.ClearSeen();
		D.Wait(MinutesMs(9));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::HalfTime));
		EXPECT_EQ(D.Count(AlertKind::OneMinute), 1);
		EXPECT_EQ(D.Count(AlertKind::CountdownTick), 10);
		EXPECT_EQ(D.Count(AlertKind::PeriodEnded), 1);
		EXPECT_TRUE(!D.M.State().WhiteOnLeft);   // ends changed
		EXPECT_EQ(D.Elapsed(), SecondsMs(10));   // the half ended 8:50 into the jump; 10 s of half time since
		const Alert* Tick = D.Last(AlertKind::CountdownTick);
		EXPECT_TRUE(Tick && Tick->Value == 1);

		// Half time: warning 30 s before the end, then BREAK OVER; START begins the second half.
		D.ClearSeen();
		D.Wait(MinutesMs(3));
		EXPECT_EQ(D.Count(AlertKind::BreakWarning), 1);
		EXPECT_EQ(D.Count(AlertKind::BreakOver), 1);
		EXPECT_EQ(D.M.DisplayMs(), 0);
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::SecondHalf));
		EXPECT_EQ(D.M.TimeoutsLeft(Side::White), 1);

		D.Wait(MinutesMs(15));
		EXPECT_TRUE(D.M.IsFinal());
		EXPECT_EQ(static_cast<int>(D.M.State().Result), static_cast<int>(ResultKind::Regulation));
		EXPECT_EQ(static_cast<int>(D.M.State().Winner), static_cast<int>(Side::White));
		EXPECT_EQ(D.Count(AlertKind::MatchFinished), 1);
	}

	void TestStopTimeWindow()
	{
		Desk D(CmasChampionshipRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(15));
		D.Wait(MinutesMs(3));
		D.Do(CommandKind::StartPlay);
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::SecondHalf));

		// Stopped at 2:10 left: the clock runs on, and stops by itself exactly at 2:00.
		D.Wait(MinutesMs(12) + SecondsMs(50));
		EXPECT_TRUE(D.Do(CommandKind::StopPlay));
		EXPECT_TRUE(D.M.ClockRunning());
		D.ClearSeen();
		D.Wait(SecondsMs(30));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(2));
		EXPECT_TRUE(!D.M.ClockRunning());
		EXPECT_EQ(D.Count(AlertKind::StopTimeWindow), 1);
		EXPECT_TRUE(D.M.InStopWindow());

		D.Do(CommandKind::StartPlay);
		D.Wait(SecondsMs(20));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(1) + SecondsMs(40));
		// A goal in the window does not stop the clock ("excepting a goal")...
		D.Do(CommandKind::Goal, Side::Black, 4);
		EXPECT_TRUE(D.M.ClockRunning());
		D.Wait(SecondsMs(15));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(1) + SecondsMs(25));
		D.Do(CommandKind::StartPlay);
		// ...but a penalty does, and a penalty awarded inside a goal stoppage keeps the goal reason.
		D.Wait(SecondsMs(5));
		D.Do(CommandKind::Penalty, Side::White, 3, static_cast<int>(PenaltyType::Timed), MinutesMs(2), "Obstruction");
		EXPECT_TRUE(!D.M.ClockRunning());
		D.Wait(SecondsMs(40));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(1) + SecondsMs(20));
	}

	void TestClockPolicies()
	{
		Rules Running = ScrimmageRules();
		Desk A(Running);
		A.Do(CommandKind::StartPlay);
		A.Wait(MinutesMs(9) + SecondsMs(30));
		A.Do(CommandKind::StopPlay);
		A.Wait(SecondsMs(10));
		EXPECT_EQ(A.M.DisplayMs(), SecondsMs(20));   // running time all the way
		EXPECT_TRUE(!A.Do(CommandKind::TeamTimeout, Side::White));   // scrimmage: no time-outs

		Rules Always = CmasChampionshipRules();
		Always.Clock = ClockPolicy::StopTimeAlways;
		Desk B(Always);
		B.Do(CommandKind::StartPlay);
		B.Wait(MinutesMs(1));
		B.Do(CommandKind::StopPlay);
		B.Wait(SecondsMs(30));
		EXPECT_EQ(B.Elapsed(), MinutesMs(1));
		B.Do(CommandKind::Goal, Side::White, 1);   // the stoppage becomes a goal: clock runs again
		B.Wait(SecondsMs(10));
		EXPECT_EQ(B.Elapsed(), MinutesMs(1) + SecondsMs(10));

		Always.GoalStopsClock = true;
		Desk C(Always);
		C.Do(CommandKind::StartPlay);
		C.Wait(MinutesMs(1));
		C.Do(CommandKind::Goal, Side::White, 1);
		C.Wait(SecondsMs(10));
		EXPECT_EQ(C.Elapsed(), MinutesMs(1));
	}

	void TestRefereeTimeout()
	{
		Desk D(ScrimmageRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(2));
		EXPECT_TRUE(D.Do(CommandKind::RefereeTimeout));
		D.Wait(MinutesMs(3));
		EXPECT_EQ(D.Elapsed(), MinutesMs(2));   // stopped even under running time
		EXPECT_EQ(D.M.State().RefTimeoutElapsedMs, MinutesMs(3));
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));
		D.Wait(SecondsMs(1));
		EXPECT_EQ(D.Elapsed(), MinutesMs(2) + SecondsMs(1));
	}

	void TestPenaltyBox()
	{
		Desk D(CmasChampionshipRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(3));
		EXPECT_EQ(D.M.Strength(Side::Black), 6);
		EXPECT_TRUE(D.Do(CommandKind::Penalty, Side::Black, 3, static_cast<int>(PenaltyType::Timed), MinutesMs(2), "Obstruction"));
		const int Pid = D.M.LastPenaltyId();
		EXPECT_TRUE(Pid > 0);
		EXPECT_EQ(D.M.Strength(Side::Black), 5);
		EXPECT_EQ(static_cast<int>(D.M.FindPenalty(Pid)->State), static_cast<int>(PenaltyState::Pending));
		EXPECT_TRUE(!D.M.State().Live);   // the award stopped play

		D.Wait(SecondsMs(20));   // walking to the box: nothing served yet
		EXPECT_EQ(D.M.FindPenalty(Pid)->ServedMs, 0);
		EXPECT_TRUE(!D.Do(CommandKind::ReleasePlayer, Side::None, 0, Pid));   // not served
		EXPECT_TRUE(D.Do(CommandKind::PenaltyInBox, Side::None, 0, Pid));
		D.Do(CommandKind::StartPlay);
		D.Wait(SecondsMs(105));
		EXPECT_EQ(D.M.FindPenalty(Pid)->RemainingMs(), SecondsMs(15));
		EXPECT_EQ(D.Count(AlertKind::PenaltyReturnSoon), 0);
		D.Wait(SecondsMs(5));
		EXPECT_EQ(D.Count(AlertKind::PenaltyReturnSoon), 1);
		D.Wait(SecondsMs(10));
		EXPECT_EQ(D.Count(AlertKind::PenaltyComplete), 1);
		EXPECT_EQ(static_cast<int>(D.M.FindPenalty(Pid)->State), static_cast<int>(PenaltyState::Complete));
		EXPECT_EQ(D.M.Strength(Side::Black), 5);   // still out until the timekeeper sends them in
		EXPECT_TRUE(D.Do(CommandKind::ReleasePlayer, Side::None, 0, Pid));
		EXPECT_EQ(D.M.Strength(Side::Black), 6);

		// A caution is logged and never touches the strength; a second sanction is flagged.
		EXPECT_TRUE(D.Do(CommandKind::Penalty, Side::Black, 3, static_cast<int>(PenaltyType::Caution), 0, "Unsporting"));
		EXPECT_EQ(D.M.Strength(Side::Black), 6);
		EXPECT_EQ(D.M.SanctionCount(Side::Black, 3), 2);
		const Alert* Awarded = D.Last(AlertKind::PenaltyAwarded);
		EXPECT_TRUE(Awarded && Awarded->Text.find("sanction 2") != std::string::npos);

		// Two at once on one team: 4 in the water.
		D.Do(CommandKind::Penalty, Side::White, 5, static_cast<int>(PenaltyType::Timed), MinutesMs(1));
		D.Do(CommandKind::Penalty, Side::White, 6, static_cast<int>(PenaltyType::Timed), MinutesMs(5));
		EXPECT_EQ(D.M.Strength(Side::White), 4);
		EXPECT_TRUE(!D.Do(CommandKind::Penalty, Side::White, 6, static_cast<int>(PenaltyType::Timed), 0));   // no duration
	}

	void TestPenaltyCarriesOverHalfTimeAndStopsWithClock()
	{
		Desk D(CmasChampionshipRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(14));
		D.Do(CommandKind::Penalty, Side::White, 9, static_cast<int>(PenaltyType::Timed), MinutesMs(2));
		const int Pid = D.M.LastPenaltyId();
		D.Do(CommandKind::PenaltyInBox, Side::None, 0, Pid);
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(1));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::HalfTime));
		EXPECT_EQ(D.M.FindPenalty(Pid)->ServedMs, MinutesMs(1));
		D.Wait(MinutesMs(3));                      // the break does not count
		EXPECT_EQ(D.M.FindPenalty(Pid)->ServedMs, MinutesMs(1));
		D.Do(CommandKind::StartPlay);
		D.Wait(SecondsMs(30));
		D.Do(CommandKind::TeamTimeout, Side::Black);   // a time-out stops the penalty clock with the game clock
		D.Wait(SecondsMs(20));
		EXPECT_EQ(D.M.FindPenalty(Pid)->ServedMs, MinutesMs(1) + SecondsMs(30));
		D.Do(CommandKind::StartPlay);
		D.Wait(SecondsMs(30));
		EXPECT_EQ(static_cast<int>(D.M.FindPenalty(Pid)->State), static_cast<int>(PenaltyState::Complete));
		EXPECT_EQ(D.M.FindPenalty(Pid)->ServedMs, MinutesMs(2));

		Rules OnAward = CmasChampionshipRules();
		OnAward.PenaltyStartsOnAward = true;
		Desk E(OnAward);
		E.Do(CommandKind::StartPlay);
		E.Do(CommandKind::Penalty, Side::White, 2, static_cast<int>(PenaltyType::Timed), MinutesMs(1));
		E.Wait(SecondsMs(10));
		EXPECT_EQ(E.M.FindPenalty(E.M.LastPenaltyId())->ServedMs, SecondsMs(10));
	}

	void TestTeamTimeouts()
	{
		Desk D(CmasChampionshipRules());
		EXPECT_TRUE(!D.Do(CommandKind::TeamTimeout, Side::White));   // pre-game
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(4));
		EXPECT_TRUE(D.Do(CommandKind::TeamTimeout, Side::White));
		EXPECT_TRUE(!D.M.ClockRunning());
		EXPECT_EQ(D.M.TimeoutsLeft(Side::White), 0);
		EXPECT_TRUE(!D.Do(CommandKind::TeamTimeout, Side::Black));   // one at a time
		D.Wait(SecondsMs(44));
		EXPECT_EQ(D.Count(AlertKind::TimeoutWarning), 0);
		D.Wait(SecondsMs(1));
		EXPECT_EQ(D.Count(AlertKind::TimeoutWarning), 1);
		D.Wait(SecondsMs(15));
		EXPECT_EQ(D.Count(AlertKind::TimeoutOver), 1);
		EXPECT_EQ(static_cast<int>(D.M.State().TimeoutTeam), static_cast<int>(Side::None));
		EXPECT_TRUE(!D.M.ClockRunning());   // still stopped until the restart buzzer
		EXPECT_EQ(D.Elapsed(), MinutesMs(4));
		D.Do(CommandKind::StartPlay);
		D.Wait(SecondsMs(10));
		EXPECT_TRUE(!D.Do(CommandKind::TeamTimeout, Side::White));   // used this half
		EXPECT_TRUE(D.Do(CommandKind::TeamTimeout, Side::Black));
		D.Wait(SecondsMs(5));
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));   // the referee may restart early
		EXPECT_EQ(static_cast<int>(D.M.State().TimeoutTeam), static_cast<int>(Side::None));
		D.Wait(MinutesMs(15));
		D.Wait(MinutesMs(3));
		D.Do(CommandKind::StartPlay);
		EXPECT_EQ(D.M.TimeoutsLeft(Side::White), 1);   // fresh half
		EXPECT_TRUE(D.Do(CommandKind::TeamTimeout, Side::White));
	}

	void TestPenaltyShot()
	{
		Desk D(CmasChampionshipRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(7));
		EXPECT_TRUE(D.Do(CommandKind::PenaltyShotAward, Side::Black, 11, 0, 0, "Defender over the goal"));
		EXPECT_TRUE(!D.M.ClockRunning());
		EXPECT_TRUE(!D.Do(CommandKind::StartPlay));   // must be played first
		D.Wait(SecondsMs(40));   // setting up: no shot clock yet
		EXPECT_EQ(D.M.State().ShotElapsedMs, 0);
		EXPECT_TRUE(D.Do(CommandKind::PenaltyShotStart));
		D.Wait(SecondsMs(5));
		EXPECT_EQ(D.Count(AlertKind::PenaltyShotPossession), 1);
		D.Wait(SecondsMs(25));
		EXPECT_EQ(D.Count(AlertKind::PenaltyShotTimeUp), 1);
		EXPECT_EQ(static_cast<int>(D.M.State().Shot), static_cast<int>(ShotState::TimeUp));
		EXPECT_EQ(D.Elapsed(), MinutesMs(7));   // the game clock never moved
		EXPECT_TRUE(D.Do(CommandKind::PenaltyShotResult, Side::None, 8, 1));
		EXPECT_EQ(D.M.State().Score[1], 1);
		EXPECT_TRUE(D.M.ClockRunning());   // a goal stoppage under running time
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));

		// Awarded after the half-time buzzer: played in the break, the goal is credited to the 1st half.
		D.Wait(MinutesMs(8));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::HalfTime));
		EXPECT_TRUE(D.Do(CommandKind::PenaltyShotAward, Side::White, 2));
		EXPECT_TRUE(!D.Do(CommandKind::StartPlay));
		D.Do(CommandKind::PenaltyShotStart);
		D.Wait(SecondsMs(12));
		EXPECT_TRUE(D.Do(CommandKind::PenaltyShotResult, Side::None, 10, 1));
		int W = 0, B = 0;
		D.M.PeriodScore(Period::FirstHalf, W, B);
		EXPECT_EQ(W, 1);
		EXPECT_EQ(B, 1);
		EXPECT_TRUE(D.Do(CommandKind::StartPlay));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::SecondHalf));
	}

	void TestKnockoutOvertimeAndSuddenDeath()
	{
		Desk D(CmasChampionshipRules(), true);
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(15));
		D.Wait(MinutesMs(3));
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(15));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::OvertimeBreak));
		EXPECT_TRUE(!D.M.State().WhiteOnLeft);   // swapped once at half time, not again before overtime
		D.Wait(MinutesMs(3));
		D.Do(CommandKind::StartPlay);
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::OvertimeFirst));
		EXPECT_TRUE(!D.Do(CommandKind::TeamTimeout, Side::White));   // none in overtime
		EXPECT_EQ(D.M.TimeoutsLeft(Side::White), 0);
		D.Wait(MinutesMs(5));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::OvertimeHalfTime));
		EXPECT_TRUE(D.M.State().WhiteOnLeft);   // and back at the overtime half time
		D.Wait(MinutesMs(1));
		D.Do(CommandKind::StartPlay);
		// Stop time in the last two minutes of the second overtime period too.
		D.Wait(MinutesMs(4));
		D.Do(CommandKind::StopPlay);
		D.Wait(SecondsMs(30));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(1));
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(1));
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::SuddenDeathBreak));
		D.Wait(MinutesMs(1));
		D.Do(CommandKind::StartPlay);
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::SuddenDeath));
		EXPECT_TRUE(D.M.CountsUp());
		D.Wait(MinutesMs(2));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(2));
		D.Do(CommandKind::StopPlay);   // stop time throughout sudden death
		D.Wait(SecondsMs(30));
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(2));
		D.Do(CommandKind::StartPlay);
		D.Wait(SecondsMs(10));
		EXPECT_TRUE(D.Do(CommandKind::Goal, Side::Black, 12));
		EXPECT_TRUE(D.M.IsFinal());
		EXPECT_EQ(static_cast<int>(D.M.State().Result), static_cast<int>(ResultKind::SuddenDeath));
		EXPECT_EQ(static_cast<int>(D.M.State().Winner), static_cast<int>(Side::Black));
	}

	void TestDrawAndLateGoals()
	{
		Desk D(ClubTournamentRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(10));
		// Scored at the buzzer: recorded at half time, credited to the first half.
		EXPECT_TRUE(D.Do(CommandKind::Goal, Side::White, 4));
		const Event* Late = D.M.FindEvent(D.M.Events().back().Id);
		EXPECT_TRUE(Late && Late->Per == Period::FirstHalf && Late->GameMs == MinutesMs(10));
		D.Wait(MinutesMs(2));
		D.Do(CommandKind::StartPlay);
		D.Do(CommandKind::Goal, Side::Black, 1);
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(10));
		EXPECT_TRUE(D.M.IsFinal());
		EXPECT_EQ(static_cast<int>(D.M.State().Result), static_cast<int>(ResultKind::Draw));
		// A goal allowed at the final buzzer turns the draw into a win.
		EXPECT_TRUE(D.Do(CommandKind::Goal, Side::Black, 1));
		EXPECT_TRUE(D.M.IsFinal());
		EXPECT_EQ(static_cast<int>(D.M.State().Result), static_cast<int>(ResultKind::Regulation));
		EXPECT_EQ(static_cast<int>(D.M.State().Winner), static_cast<int>(Side::Black));

		// Knockout: a late equaliser in a final reopens the match for sudden death (club rules: no OT).
		Desk K(ClubTournamentRules(), true);
		K.Do(CommandKind::StartPlay);
		K.Do(CommandKind::Goal, Side::White, 1);
		K.Do(CommandKind::StartPlay);
		K.Wait(MinutesMs(10));
		K.Wait(MinutesMs(2));
		K.Do(CommandKind::StartPlay);
		K.Wait(MinutesMs(10));
		EXPECT_TRUE(K.M.IsFinal());
		EXPECT_TRUE(K.Do(CommandKind::Goal, Side::Black, 7));
		EXPECT_EQ(static_cast<int>(K.Per()), static_cast<int>(Period::SuddenDeathBreak));
		// ...and voiding that goal again settles it in regulation.
		int FoundGoal = 0;
		for (const Event& E : K.M.Events()) { if (E.Kind == EventKind::Goal && E.Team == Side::Black) { FoundGoal = E.Id; } }
		EXPECT_TRUE(FoundGoal > 0);
		EXPECT_TRUE(K.Do(CommandKind::VoidEvent, Side::None, 0, FoundGoal));
		EXPECT_TRUE(K.M.IsFinal());
		EXPECT_EQ(static_cast<int>(K.M.State().Winner), static_cast<int>(Side::White));
	}

	void TestGoalRestartAndStatus()
	{
		Desk D(CmasChampionshipRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(1));
		D.Do(CommandKind::Goal, Side::White, 3);
		EXPECT_CONTAINS(D.M.StatusLine(), "STOPPED - GOAL");
		D.Wait(SecondsMs(29));
		EXPECT_EQ(D.Count(AlertKind::GoalRestartDue), 0);
		D.Wait(SecondsMs(1));
		EXPECT_EQ(D.Count(AlertKind::GoalRestartDue), 1);
		D.Do(CommandKind::StartPlay);
		EXPECT_STR(D.M.StatusLine(), "PLAY ON");
	}

	void TestCorrections()
	{
		Desk D(CmasChampionshipRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(13) + SecondsMs(30));
		D.ClearSeen();
		EXPECT_TRUE(D.Do(CommandKind::AdjustClock, Side::None, 0, SecondsMs(60)));   // +1:00 on the display
		EXPECT_EQ(D.M.DisplayMs(), MinutesMs(2) + SecondsMs(30));
		D.Wait(MinutesMs(1) + SecondsMs(30) + 1);
		EXPECT_EQ(D.Count(AlertKind::OneMinute), 1);   // re-armed by the adjustment
		EXPECT_TRUE(D.Do(CommandKind::AdjustClock, Side::None, 0, -MinutesMs(5)));     // overshoot ends the half
		EXPECT_EQ(static_cast<int>(D.Per()), static_cast<int>(Period::HalfTime));

		Desk E(CmasChampionshipRules());
		E.Do(CommandKind::StartPlay);
		E.Do(CommandKind::Penalty, Side::Black, 3, static_cast<int>(PenaltyType::Timed), MinutesMs(2));
		const int Pid = E.M.LastPenaltyId();
		const int PenEvent = E.M.FindPenalty(Pid)->EventId;
		EXPECT_EQ(E.M.Strength(Side::Black), 5);
		EXPECT_TRUE(E.Do(CommandKind::SetCap, Side::None, 13, PenEvent));
		EXPECT_EQ(E.M.FindPenalty(Pid)->Cap, 13);
		EXPECT_TRUE(E.Do(CommandKind::VoidEvent, Side::None, 0, PenEvent));
		EXPECT_EQ(E.M.Strength(Side::Black), 6);
		EXPECT_TRUE(!E.Do(CommandKind::VoidEvent, Side::None, 0, PenEvent));   // twice
		E.Do(CommandKind::StartPlay);
		E.Do(CommandKind::Goal, Side::White, 1);
		const int GoalEvent = E.M.Events().back().Id;
		EXPECT_EQ(E.M.State().Score[0], 1);
		EXPECT_TRUE(E.Do(CommandKind::VoidEvent, Side::None, 0, GoalEvent));
		EXPECT_EQ(E.M.State().Score[0], 0);
		E.Do(CommandKind::StartPlay);
		E.Do(CommandKind::TeamTimeout, Side::White);
		const int TimeoutEvent = E.M.Events().back().Id;
		EXPECT_TRUE(!E.M.ClockRunning());
		EXPECT_TRUE(E.Do(CommandKind::VoidEvent, Side::None, 0, TimeoutEvent));
		EXPECT_EQ(E.M.TimeoutsLeft(Side::White), 1);   // refunded
		EXPECT_EQ(static_cast<int>(E.M.State().Stop), static_cast<int>(StopReason::Infringement));
		EXPECT_TRUE(E.M.ClockRunning());   // running-time half resumes counting after voiding the timeout
		EXPECT_TRUE(E.Do(CommandKind::SwapEnds));
		EXPECT_TRUE(!E.M.State().WhiteOnLeft);

		// Voiding a timeout called during a goal stoppage preserves StopReason::Goal and keeps the clock stopped.
		Rules GoalStopRules = CmasChampionshipRules();
		GoalStopRules.GoalStopsClock = true;
		Desk G(GoalStopRules);
		G.Do(CommandKind::StartPlay);
		G.Do(CommandKind::Goal, Side::White, 4);
		EXPECT_EQ(static_cast<int>(G.M.State().Stop), static_cast<int>(StopReason::Goal));
		EXPECT_TRUE(!G.M.ClockRunning());
		G.Do(CommandKind::TeamTimeout, Side::Black);
		const int GoalTimeoutEvent = G.M.Events().back().Id;
		EXPECT_TRUE(G.Do(CommandKind::VoidEvent, Side::None, 0, GoalTimeoutEvent));
		EXPECT_EQ(static_cast<int>(G.M.State().Stop), static_cast<int>(StopReason::Goal));
		EXPECT_TRUE(!G.M.ClockRunning());

		// Voiding an earlier half's timeout must not cancel a currently active timeout for the same team.
		Desk H(CmasChampionshipRules());
		H.Do(CommandKind::StartPlay);
		H.Do(CommandKind::TeamTimeout, Side::White);
		const int FirstHalfTimeout = H.M.Events().back().Id;
		H.Do(CommandKind::StartPlay);
		H.Do(CommandKind::EndPeriod);   // -> HalfTime
		H.Do(CommandKind::StartPlay);   // -> SecondHalf
		H.Do(CommandKind::TeamTimeout, Side::White);
		EXPECT_TRUE(H.Do(CommandKind::VoidEvent, Side::None, 0, FirstHalfTimeout));
		EXPECT_EQ(static_cast<int>(H.M.State().TimeoutTeam), static_cast<int>(Side::White));
		EXPECT_EQ(static_cast<int>(H.M.State().Stop), static_cast<int>(StopReason::TeamTimeout));
		EXPECT_TRUE(!H.M.ClockRunning());

		// Back-to-back team timeouts without resuming play: voiding both still clears StopReason::TeamTimeout.
		Desk J(CmasChampionshipRules());
		J.Do(CommandKind::StartPlay);
		J.Do(CommandKind::TeamTimeout, Side::White);
		const int FirstTo = J.M.Events().back().Id;
		J.Wait(MinutesMs(1) + SecondsMs(1));   // first timeout expires while play stays stopped
		J.Do(CommandKind::TeamTimeout, Side::Black);
		const int SecondTo = J.M.Events().back().Id;
		EXPECT_TRUE(J.Do(CommandKind::VoidEvent, Side::None, 0, FirstTo));
		EXPECT_TRUE(J.Do(CommandKind::VoidEvent, Side::None, 0, SecondTo));
		EXPECT_EQ(static_cast<int>(J.M.State().Stop), static_cast<int>(StopReason::Infringement));
		EXPECT_TRUE(J.M.ClockRunning());
	}

	void TestUndoReplayAndSaveFile()
	{
		Desk D(CmasChampionshipRules());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(2));
		D.Do(CommandKind::Goal, Side::White, 7);
		D.Wait(SecondsMs(10));
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(3));
		D.Do(CommandKind::Penalty, Side::Black, 2, static_cast<int>(PenaltyType::Timed), MinutesMs(1), "Free hand \"grab\"");
		D.Do(CommandKind::PenaltyInBox, Side::None, 0, D.M.LastPenaltyId());
		D.Do(CommandKind::StartPlay);
		D.Wait(SecondsMs(30));
		D.Do(CommandKind::Note, Side::None, 0, 0, 0, "Pool light failed, line 2\nresolved");
		D.Wait(MinutesMs(1));

		// Save, load, compare.
		const std::string Saved = D.M.Serialize();
		Match Loaded;
		std::string Error;
		EXPECT_TRUE(Match::Deserialize(Saved, Loaded, &Error));
		EXPECT_STR(Error, "");
		Loaded.CatchUpSilently(D.T);
		EXPECT_TRUE(Loaded.TakeAlerts().empty());
		EXPECT_EQ(Loaded.State().PeriodElapsedMs, D.Elapsed());
		EXPECT_EQ(Loaded.State().Score[0], 1);
		EXPECT_EQ(Loaded.Events().size(), D.M.Events().size());
		EXPECT_EQ(static_cast<int>(Loaded.Penalties()[0].State), static_cast<int>(PenaltyState::Complete));
		EXPECT_STR(Loaded.Serialize(), Saved);
		EXPECT_STR(Loaded.ReportText(), D.M.ReportText());
		std::string NoteText;
		for (const Event& E : Loaded.Events()) { if (E.Kind == EventKind::Note) { NoteText = E.Text; } }
		EXPECT_STR(NoteText, "Pool light failed, line 2\nresolved");

		// Resume after the phone was off for twenty minutes: the real match went on without us.
		Match Resumed;
		Match::Deserialize(Saved, Resumed, nullptr);
		Resumed.CatchUpSilently(D.T + MinutesMs(20));
		EXPECT_EQ(static_cast<int>(Resumed.State().Per), static_cast<int>(Period::HalfTime));
		EXPECT_TRUE(Resumed.TakeAlerts().empty());

		// Undo the note, then the release-less penalty chain, then the goal.
		EXPECT_STR(D.M.DescribeLastCommand(), "NOTE");
		EXPECT_TRUE(D.M.Undo(D.T));
		EXPECT_STR(D.M.DescribeLastCommand(), "START (buzzer)");
		D.M.Undo(D.T);   // the restart after the penalty
		D.M.Undo(D.T);   // in box
		EXPECT_EQ(static_cast<int>(D.M.Penalties()[0].State), static_cast<int>(PenaltyState::Pending));
		D.M.Undo(D.T);   // the penalty
		EXPECT_TRUE(D.M.Penalties().empty());
		EXPECT_EQ(D.M.Strength(Side::Black), 6);
		// The penalty stopped play and now never happened: play was live all along.
		EXPECT_TRUE(D.M.State().Live);
		EXPECT_EQ(D.Elapsed(), MinutesMs(2) + SecondsMs(10) + MinutesMs(3) + SecondsMs(30) + MinutesMs(1));
		D.M.Undo(D.T);   // the restart after the goal
		D.M.Undo(D.T);   // the goal
		EXPECT_EQ(D.M.State().Score[0], 0);
		const std::vector<Alert> UndoAlerts = D.M.TakeAlerts();
		EXPECT_TRUE(!UndoAlerts.empty() && UndoAlerts.back().Kind == AlertKind::Undone);

		Match Garbage;
		EXPECT_TRUE(!Match::Deserialize("hello", Garbage, &Error));
	}

	void TestReport()
	{
		Desk D(CmasChampionshipRules());
		D.M = Match([] {
			MatchSetup S2;
			S2.Id = "M2"; S2.Label = "Final"; S2.WhiteName = "Sharks"; S2.BlackName = "Rays";
			S2.ChiefReferee = "A Chief"; S2.Timekeeper = "T Keeper"; S2.CreatedUtcMs = 1761134400000LL;
			return S2;
		}());
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(3) + SecondsMs(12));
		D.Do(CommandKind::Goal, Side::White, 7);
		D.Do(CommandKind::Penalty, Side::Black, 3, static_cast<int>(PenaltyType::Timed), MinutesMs(2), "Obstruction");
		D.Do(CommandKind::StartPlay);
		D.Wait(MinutesMs(1));
		D.Do(CommandKind::TeamTimeout, Side::Black);
		D.Do(CommandKind::Forfeit, Side::White, 0, 0, 0, "Black left the pool");
		const std::string Report = D.M.ReportText();
		EXPECT_CONTAINS(Report, "SCORE: Sharks 1 : 0 Rays  (forfeit)  winner: Sharks");
		EXPECT_CONTAINS(Report, "1H  03:12  WHITE #7");
		EXPECT_CONTAINS(Report, "2 MIN  Obstruction  TO BOX");
		EXPECT_CONTAINS(Report, "team time-out");
		EXPECT_CONTAINS(Report, "forfeit: Black left the pool");
		EXPECT_CONTAINS(Report, "Chief referee: A Chief");
		EXPECT_CONTAINS(Report, "Created: 2025-10-22 12:00 UTC");
		std::string Described;
		for (const Event& E : D.M.Events()) { Described += D.M.DescribeEvent(E) + "\n"; }
		EXPECT_CONTAINS(Described, "GOAL  WHITE #7\n");
		EXPECT_CONTAINS(Described, "2 MIN  BLACK #3  Obstruction");
		EXPECT_CONTAINS(Described, "TIME-OUT  BLACK");
		EXPECT_CONTAINS(Described, "FINAL  forfeit");
		const std::string Csv = D.M.ReportCsv();
		EXPECT_CONTAINS(Csv, "id,period,game_time");
		EXPECT_CONTAINS(Csv, ",goal,WHITE,7,");
		size_t Lines = 0;
		for (const char Ch : Csv) { if (Ch == '\n') { ++Lines; } }
		EXPECT_EQ(Lines, D.M.Events().size() + 1);
	}

	void TestTournament()
	{
		Tournament T;
		T.Name = "Autumn Cup";
		for (const char* TeamName : { "Sharks", "Rays", "Orcas" })
		{
			TeamEntry Entry;
			Entry.Name = TeamName;
			T.Teams.push_back(Entry);
		}
		T.Teams[0].Roster.push_back(RosterEntry{ 7, "J Smith" });
		auto AddFixture = [&T](const char* Id, const char* White, const char* Black)
		{
			Fixture Game;
			Game.Id = Id; Game.White = White; Game.Black = Black; Game.Label = std::string(White) + " v " + Black; Game.Time = "10:00";
			T.Fixtures.push_back(Game);
		};
		AddFixture("f1", "Sharks", "Rays");
		AddFixture("f2", "Rays", "Orcas");
		AddFixture("f3", "Orcas", "Sharks");

		auto Play = [&T](const char* FixtureId, int GoalsWhite, int GoalsBlack)
		{
			MatchSetup Setup;
			Setup.Id = std::string("m_") + FixtureId;
			Setup.FixtureId = FixtureId;
			Setup.MatchRules = ScrimmageRules();
			Match Game(Setup);
			Ms Now = 0;
			auto Cmd = [&Game, &Now](CommandKind Kind, Side Team)
			{
				Command C; C.Kind = Kind; C.AtMs = Now; C.Team = Team; C.Cap = 1;
				Game.Apply(C);
			};
			Cmd(CommandKind::StartPlay, Side::None);
			for (int Index = 0; Index < GoalsWhite; ++Index) { Cmd(CommandKind::Goal, Side::White); Cmd(CommandKind::StartPlay, Side::None); }
			for (int Index = 0; Index < GoalsBlack; ++Index) { Cmd(CommandKind::Goal, Side::Black); Cmd(CommandKind::StartPlay, Side::None); }
			Now += MinutesMs(30);
			Game.AdvanceTo(Now);
			Cmd(CommandKind::StartPlay, Side::None);
			Now += MinutesMs(30);
			Game.AdvanceTo(Now);
			T.RecordResult(Game);
		};
		Play("f1", 3, 1);   // Sharks win
		Play("f2", 2, 2);   // draw
		EXPECT_EQ(static_cast<int>(T.FindFixture("f1")->Status), static_cast<int>(FixtureStatus::Final));
		EXPECT_EQ(static_cast<int>(T.FindFixture("f2")->Result), static_cast<int>(ResultKind::Draw));
		EXPECT_EQ(static_cast<int>(T.FindFixture("f3")->Status), static_cast<int>(FixtureStatus::Scheduled));

		std::vector<StandingRow> Table = T.Standings();
		EXPECT_EQ(Table.size(), 3);
		EXPECT_STR(Table[0].Team, "Sharks");
		EXPECT_EQ(Table[0].Points, 3);
		EXPECT_EQ(Table[0].GoalDifference(), 2);
		EXPECT_STR(Table[1].Team, "Orcas");   // 1 point, GD 0, GF 2
		EXPECT_STR(Table[2].Team, "Rays");    // 1 point, GD -2
		EXPECT_EQ(Table[2].Played, 2);

		EXPECT_TRUE(T.RenameTeam("Rays", "Manta Rays"));
		EXPECT_STR(T.FindFixture("f2")->White, "Manta Rays");
		EXPECT_TRUE(!T.RenameTeam("Sharks", "Orcas"));

		// A quick match between unregistered caps is filed but never enters the table.
		Fixture Friendly;
		Friendly.Id = "f4"; Friendly.White = "WHITE"; Friendly.Black = "BLACK";
		T.Fixtures.push_back(Friendly);
		Play("f4", 5, 0);
		EXPECT_EQ(static_cast<int>(T.FindFixture("f4")->Status), static_cast<int>(FixtureStatus::Final));
		EXPECT_EQ(T.Standings().size(), 3);
		EXPECT_EQ(T.Standings()[0].Points, 3);

		T.CurrentMatchId = "m_live";
		T.HapticsEnabled = false;
		const std::string Saved = T.Serialize();
		Tournament Loaded;
		EXPECT_TRUE(Tournament::Deserialize(Saved, Loaded, nullptr));
		EXPECT_STR(Loaded.Serialize(), Saved);
		EXPECT_STR(Loaded.Teams[0].PlayerName(7), "J Smith");
		EXPECT_TRUE(!Loaded.HapticsEnabled);
		EXPECT_STR(Loaded.CurrentMatchId, "m_live");
		EXPECT_EQ(Loaded.Standings()[0].Points, 3);
	}

	void TestRulesRoundTrip()
	{
		Rules R = ClubTournamentRules();
		R.Name = "Odd \"quoted\" rules";
		R.Clock = ClockPolicy::StopTimeAlways;
		R.TimeoutsPerHalf = 2;
		R.PenaltyShotMs = SecondsMs(45);
		MatchSetup Setup;
		Setup.MatchRules = R;
		Setup.WhiteName = "A B";
		const Match Game(Setup);
		Match Loaded;
		EXPECT_TRUE(Match::Deserialize(Game.Serialize(), Loaded, nullptr));
		EXPECT_STR(Loaded.GetRules().Name, R.Name);
		EXPECT_EQ(static_cast<int>(Loaded.GetRules().Clock), static_cast<int>(ClockPolicy::StopTimeAlways));
		EXPECT_EQ(Loaded.GetRules().TimeoutsPerHalf, 2);
		EXPECT_EQ(Loaded.GetRules().PenaltyShotMs, SecondsMs(45));
		EXPECT_EQ(Loaded.GetRules().HalfMs, MinutesMs(10));
		EXPECT_STR(Loaded.GetSetup().WhiteName, "A B");
		EXPECT_EQ(PresetCount(), 3);
		EXPECT_STR(PresetRules(1).Name, "Club tournament");
		EXPECT_STR(PresetRules(-1).Name, "Scrimmage");
	}

	/** Same commands applied in one go or with the clock advanced in small steps give the same state:
	    the threshold engine is exact, not frame-rate dependent. */
	void TestStepIndependence()
	{
		auto Script = [](Desk& D, Ms Granularity)
		{
			auto WaitIn = [&D, Granularity](Ms Total) { for (Ms Done = 0; Done < Total; Done += Granularity) { D.Wait(std::min(Granularity, Total - Done)); } };
			D.Do(CommandKind::StartPlay);
			WaitIn(MinutesMs(14) + 333);
			D.Do(CommandKind::Penalty, Side::White, 9, static_cast<int>(PenaltyType::Timed), MinutesMs(2));
			D.Do(CommandKind::PenaltyInBox, Side::None, 0, D.M.LastPenaltyId());
			D.Do(CommandKind::StartPlay);
			WaitIn(MinutesMs(20));
			D.Do(CommandKind::StartPlay);
			WaitIn(MinutesMs(12) + SecondsMs(47));
			D.Do(CommandKind::StopPlay);
			WaitIn(SecondsMs(77));
		};
		Desk A(CmasChampionshipRules());
		Desk B(CmasChampionshipRules());
		Script(A, MinutesMs(60));
		Script(B, 16);
		EXPECT_EQ(A.Elapsed(), B.Elapsed());
		EXPECT_EQ(static_cast<int>(A.Per()), static_cast<int>(B.Per()));
		EXPECT_EQ(A.M.Penalties()[0].ServedMs, B.M.Penalties()[0].ServedMs);
		EXPECT_EQ(A.Seen.size(), B.Seen.size());
		EXPECT_EQ(A.Count(AlertKind::CountdownTick), B.Count(AlertKind::CountdownTick));
		EXPECT_EQ(A.M.DisplayMs(), MinutesMs(2));   // stopped at 2:13 left, then stopped by the window at 2:00
	}

	void TestIdValidation()
	{
		std::string Error;
		for (const char* Bad : { "../x", "a/b", "a\\b", "C:x", "..", "a.b", "m 1" })
		{
			{
				Tournament T;
				T.CurrentMatchId = Bad;
				Tournament Loaded;
				Error.clear();
				EXPECT_TRUE(!Tournament::Deserialize(T.Serialize(), Loaded, &Error));
				EXPECT_TRUE(!Error.empty());
			}
			{
				Tournament T;
				Fixture F;
				F.Id = Bad;
				T.Fixtures.push_back(F);
				Tournament Loaded;
				Error.clear();
				EXPECT_TRUE(!Tournament::Deserialize(T.Serialize(), Loaded, &Error));
				EXPECT_TRUE(!Error.empty());
			}
			{
				Tournament T;
				Fixture F;
				F.Id = "F1";
				F.MatchId = Bad;
				T.Fixtures.push_back(F);
				Tournament Loaded;
				Error.clear();
				EXPECT_TRUE(!Tournament::Deserialize(T.Serialize(), Loaded, &Error));
				EXPECT_TRUE(!Error.empty());
			}
			{
				MatchSetup Setup;
				Setup.Id = Bad;
				const Match Game(Setup);
				Match Loaded;
				Error.clear();
				EXPECT_TRUE(!Match::Deserialize(Game.Serialize(), Loaded, &Error));
				EXPECT_TRUE(!Error.empty());
			}
			{
				MatchSetup Setup;
				Setup.Id = "M1";
				Setup.FixtureId = Bad;
				const Match Game(Setup);
				Match Loaded;
				Error.clear();
				EXPECT_TRUE(!Match::Deserialize(Game.Serialize(), Loaded, &Error));
				EXPECT_TRUE(!Error.empty());
			}
		}

		// Standard generated and alphanumeric IDs still round-trip cleanly.
		{
			MatchSetup Setup;
			Setup.Id = "M170000000000001";
			Setup.FixtureId = "F170000000000002";
			const Match Game(Setup);
			Match Loaded;
			EXPECT_TRUE(Match::Deserialize(Game.Serialize(), Loaded, &Error));
			EXPECT_STR(Loaded.GetSetup().Id, Setup.Id);
			EXPECT_STR(Loaded.GetSetup().FixtureId, Setup.FixtureId);
		}

		// Length boundaries for IsValidId (1..64 characters).
		EXPECT_TRUE(!IsValidId(""));
		EXPECT_TRUE(IsValidId(std::string(64, 'a')));
		EXPECT_TRUE(!IsValidId(std::string(65, 'a')));
	}
}

int main()
{
	Run("formatting", TestFormatting);
	Run("regulation flow and half time", TestRegulationFlowAndHalfTime);
	Run("stop-time window", TestStopTimeWindow);
	Run("clock policies", TestClockPolicies);
	Run("referee time-out", TestRefereeTimeout);
	Run("penalty box", TestPenaltyBox);
	Run("penalty carries over half time", TestPenaltyCarriesOverHalfTimeAndStopsWithClock);
	Run("team time-outs", TestTeamTimeouts);
	Run("penalty shot", TestPenaltyShot);
	Run("knockout overtime and sudden death", TestKnockoutOvertimeAndSuddenDeath);
	Run("draws and late goals", TestDrawAndLateGoals);
	Run("goal restart and status", TestGoalRestartAndStatus);
	Run("corrections", TestCorrections);
	Run("undo, replay and save file", TestUndoReplayAndSaveFile);
	Run("report", TestReport);
	Run("tournament", TestTournament);
	Run("rules round trip", TestRulesRoundTrip);
	Run("step independence", TestStepIndependence);
	Run("id validation", TestIdValidation);
	std::printf("\n%d checks, %d failures\n", GChecks, GFailures);
	return GFailures == 0 ? 0 : 1;
}
