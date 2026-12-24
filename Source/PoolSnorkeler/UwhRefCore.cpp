// PoolSnorkeler - Ref Desk core. See UwhRefCore.h for the contract and docs/tournament_manager.md
// for the rules basis. Plain C++17: this file is also compiled stand-alone by tests/test_ref_core.py.
#include "UwhRefCore.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace UwhRef
{
	// =============================================================================================
	// Small helpers (file-local, distinctively named for the module's unity build)
	// =============================================================================================
	namespace
	{
		std::string RefStrFormat(const char* Format, ...)
		{
			char Buffer[1024];
			va_list Args;
			va_start(Args, Format);
			const int Written = std::vsnprintf(Buffer, sizeof(Buffer), Format, Args);
			va_end(Args);
			if (Written < 0) { return std::string(); }
			return std::string(Buffer, static_cast<size_t>(std::min(Written, static_cast<int>(sizeof(Buffer)) - 1)));
		}

		Ms RefClampMs(Ms Value, Ms Lo, Ms Hi) { return Value < Lo ? Lo : (Value > Hi ? Hi : Value); }

		/** ceil(Value / 1000) for Value >= 0. */
		int RefCeilSeconds(Ms Value) { return Value <= 0 ? 0 : static_cast<int>((Value + 999) / 1000); }

		long long RefLL(std::int64_t Value) { return static_cast<long long>(Value); }

		const char* RefSideCode(Side Team) { return Team == Side::White ? "w" : (Team == Side::Black ? "b" : "-"); }
		Side RefParseSide(const std::string& Code) { return Code == "w" ? Side::White : (Code == "b" ? Side::Black : Side::None); }

		// ---- the save format: one record per line, tokens separated by spaces, strings quoted ----
		std::string RefQuote(const std::string& Text)
		{
			std::string Out = "\"";
			for (const char Ch : Text)
			{
				switch (Ch)
				{
				case '\\': Out += "\\\\"; break;
				case '"':  Out += "\\\""; break;
				case '\n': Out += "\\n"; break;
				case '\r': Out += "\\r"; break;
				case '\t': Out += "\\t"; break;
				default:   Out += Ch; break;
				}
			}
			Out += "\"";
			return Out;
		}

		std::vector<std::string> RefTokenize(const std::string& Line)
		{
			std::vector<std::string> Tokens;
			size_t Pos = 0;
			while (Pos < Line.size())
			{
				while (Pos < Line.size() && (Line[Pos] == ' ' || Line[Pos] == '\t' || Line[Pos] == '\r')) { ++Pos; }
				if (Pos >= Line.size()) { break; }
				std::string Token;
				if (Line[Pos] == '"')
				{
					++Pos;
					while (Pos < Line.size() && Line[Pos] != '"')
					{
						if (Line[Pos] == '\\' && Pos + 1 < Line.size())
						{
							const char Next = Line[Pos + 1];
							Token += (Next == 'n') ? '\n' : (Next == 'r') ? '\r' : (Next == 't') ? '\t' : Next;
							Pos += 2;
						}
						else
						{
							Token += Line[Pos++];
						}
					}
					++Pos;   // closing quote (or end of line)
				}
				else
				{
					while (Pos < Line.size() && Line[Pos] != ' ' && Line[Pos] != '\t' && Line[Pos] != '\r') { Token += Line[Pos++]; }
				}
				Tokens.push_back(Token);
			}
			return Tokens;
		}

		std::vector<std::string> RefSplitLines(const std::string& Text)
		{
			std::vector<std::string> Lines;
			size_t Start = 0;
			while (Start <= Text.size())
			{
				const size_t End = Text.find('\n', Start);
				if (End == std::string::npos)
				{
					if (Start < Text.size()) { Lines.push_back(Text.substr(Start)); }
					break;
				}
				Lines.push_back(Text.substr(Start, End - Start));
				Start = End + 1;
			}
			return Lines;
		}

		long long RefToLL(const std::string& Text) { return std::strtoll(Text.c_str(), nullptr, 10); }

		/** "key value key value ..." from token Begin on. Returns the value for Key, or Fallback. */
		struct RefKeyValues
		{
			std::vector<std::string> Keys;
			std::vector<std::string> Values;

			RefKeyValues(const std::vector<std::string>& Tokens, size_t Begin)
			{
				for (size_t Index = Begin; Index + 1 < Tokens.size(); Index += 2)
				{
					Keys.push_back(Tokens[Index]);
					Values.push_back(Tokens[Index + 1]);
				}
			}
			const std::string* Find(const char* Key) const
			{
				for (size_t Index = 0; Index < Keys.size(); ++Index)
				{
					if (Keys[Index] == Key) { return &Values[Index]; }
				}
				return nullptr;
			}
			void Get(const char* Key, std::string& Out) const { if (const std::string* V = Find(Key)) { Out = *V; } }
			void Get(const char* Key, Ms& Out) const { if (const std::string* V = Find(Key)) { Out = RefToLL(*V); } }
			void Get(const char* Key, int& Out) const { if (const std::string* V = Find(Key)) { Out = static_cast<int>(RefToLL(*V)); } }
			void Get(const char* Key, bool& Out) const { if (const std::string* V = Find(Key)) { Out = RefToLL(*V) != 0; } }
		};

		std::string RefRulesLine(const Rules& R)
		{
			return std::string("rules")
				+ " name " + RefQuote(R.Name)
				+ RefStrFormat(" half %lld ht %lld clock %d window %lld goalstop %d", RefLL(R.HalfMs), RefLL(R.HalfTimeMs), static_cast<int>(R.Clock), RefLL(R.StopTimeWindowMs), R.GoalStopsClock ? 1 : 0)
				+ RefStrFormat(" to %d toms %lld towarn %lld toot %d", R.TimeoutsPerHalf, RefLL(R.TimeoutMs), RefLL(R.TimeoutWarningMs), R.TimeoutsInOvertime ? 1 : 0)
				+ RefStrFormat(" ot %d otb %lld oth %lld otht %lld sd %d sdb %lld", R.OvertimeEnabled ? 1 : 0, RefLL(R.OvertimeBreakMs), RefLL(R.OvertimeHalfMs), RefLL(R.OvertimeHalfTimeMs), R.SuddenDeathEnabled ? 1 : 0, RefLL(R.SuddenDeathBreakMs))
				+ RefStrFormat(" ps %lld psposs %lld penwarn %lld penaward %d ejectshort %d restart %lld", RefLL(R.PenaltyShotMs), RefLL(R.PenaltyShotPossessionMs), RefLL(R.PenaltyReturnWarningMs), R.PenaltyStartsOnAward ? 1 : 0, R.EjectionLeavesTeamShort ? 1 : 0, RefLL(R.GoalRestartMs))
				+ RefStrFormat(" onemin %lld countdown %lld breakwarn %lld players %d win %d draw %d loss %d", RefLL(R.OneMinuteWarningMs), RefLL(R.FinalCountdownMs), RefLL(R.BreakWarningMs), R.PlayersInWater, R.PointsWin, R.PointsDraw, R.PointsLoss);
		}

		void RefReadRules(const RefKeyValues& KV, Rules& R)
		{
			KV.Get("name", R.Name);
			KV.Get("half", R.HalfMs);
			KV.Get("ht", R.HalfTimeMs);
			int ClockValue = static_cast<int>(R.Clock);
			KV.Get("clock", ClockValue);
			R.Clock = static_cast<ClockPolicy>(std::max(0, std::min(2, ClockValue)));
			KV.Get("window", R.StopTimeWindowMs);
			KV.Get("goalstop", R.GoalStopsClock);
			KV.Get("to", R.TimeoutsPerHalf);
			KV.Get("toms", R.TimeoutMs);
			KV.Get("towarn", R.TimeoutWarningMs);
			KV.Get("toot", R.TimeoutsInOvertime);
			KV.Get("ot", R.OvertimeEnabled);
			KV.Get("otb", R.OvertimeBreakMs);
			KV.Get("oth", R.OvertimeHalfMs);
			KV.Get("otht", R.OvertimeHalfTimeMs);
			KV.Get("sd", R.SuddenDeathEnabled);
			KV.Get("sdb", R.SuddenDeathBreakMs);
			KV.Get("ps", R.PenaltyShotMs);
			KV.Get("psposs", R.PenaltyShotPossessionMs);
			KV.Get("penwarn", R.PenaltyReturnWarningMs);
			KV.Get("penaward", R.PenaltyStartsOnAward);
			KV.Get("ejectshort", R.EjectionLeavesTeamShort);
			KV.Get("restart", R.GoalRestartMs);
			KV.Get("onemin", R.OneMinuteWarningMs);
			KV.Get("countdown", R.FinalCountdownMs);
			KV.Get("breakwarn", R.BreakWarningMs);
			KV.Get("players", R.PlayersInWater);
			KV.Get("win", R.PointsWin);
			KV.Get("draw", R.PointsDraw);
			KV.Get("loss", R.PointsLoss);
		}

		/** The play period a break leads into. */
		Period RefNextPlayPeriod(Period Break)
		{
			switch (Break)
			{
			case Period::HalfTime:         return Period::SecondHalf;
			case Period::OvertimeBreak:    return Period::OvertimeFirst;
			case Period::OvertimeHalfTime: return Period::OvertimeSecond;
			case Period::SuddenDeathBreak: return Period::SuddenDeath;
			default:                       return Period::FirstHalf;
			}
		}

		const char* RefGoalKindName(std::int64_t Kind)
		{
			switch (static_cast<GoalKind>(Kind))
			{
			case GoalKind::PenaltyGoal: return "penalty goal";
			case GoalKind::PenaltyShot: return "penalty shot";
			default:                    return "";
			}
		}
	}

	// =============================================================================================
	// Names
	// =============================================================================================
	const char* SideName(Side Team)
	{
		switch (Team)
		{
		case Side::White: return "WHITE";
		case Side::Black: return "BLACK";
		default:          return "";
		}
	}

	bool IsPlayPeriod(Period Per)
	{
		return Per == Period::FirstHalf || Per == Period::SecondHalf || Per == Period::OvertimeFirst
			|| Per == Period::OvertimeSecond || Per == Period::SuddenDeath;
	}

	bool IsBreakPeriod(Period Per)
	{
		return Per == Period::HalfTime || Per == Period::OvertimeBreak || Per == Period::OvertimeHalfTime
			|| Per == Period::SuddenDeathBreak;
	}

	const char* PeriodName(Period Per)
	{
		switch (Per)
		{
		case Period::PreGame:          return "PRE-GAME";
		case Period::FirstHalf:        return "1ST HALF";
		case Period::HalfTime:         return "HALF TIME";
		case Period::SecondHalf:       return "2ND HALF";
		case Period::OvertimeBreak:    return "OVERTIME BREAK";
		case Period::OvertimeFirst:    return "OVERTIME 1";
		case Period::OvertimeHalfTime: return "OVERTIME HALF TIME";
		case Period::OvertimeSecond:   return "OVERTIME 2";
		case Period::SuddenDeathBreak: return "SUDDEN DEATH BREAK";
		case Period::SuddenDeath:      return "SUDDEN DEATH";
		case Period::Final:            return "FINAL";
		}
		return "";
	}

	const char* PeriodShort(Period Per)
	{
		switch (Per)
		{
		case Period::PreGame:          return "PRE";
		case Period::FirstHalf:        return "1H";
		case Period::HalfTime:         return "HT";
		case Period::SecondHalf:       return "2H";
		case Period::OvertimeBreak:    return "OTB";
		case Period::OvertimeFirst:    return "OT1";
		case Period::OvertimeHalfTime: return "OTH";
		case Period::OvertimeSecond:   return "OT2";
		case Period::SuddenDeathBreak: return "SDB";
		case Period::SuddenDeath:      return "SD";
		case Period::Final:            return "FT";
		}
		return "";
	}

	const char* ClockPolicyName(ClockPolicy Policy)
	{
		switch (Policy)
		{
		case ClockPolicy::RunningTime:         return "running time";
		case ClockPolicy::StopTimeLastMinutes: return "stop time at the end";
		case ClockPolicy::StopTimeAlways:      return "stop time always";
		}
		return "";
	}

	const char* StopReasonName(StopReason Reason)
	{
		switch (Reason)
		{
		case StopReason::None:           return "";
		case StopReason::Infringement:   return "INFRINGEMENT";
		case StopReason::Goal:           return "GOAL";
		case StopReason::TeamTimeout:    return "TIME-OUT";
		case StopReason::RefereeTimeout: return "REFEREE TIME-OUT";
		case StopReason::PenaltyShot:    return "PENALTY SHOT";
		case StopReason::PeriodEnd:      return "END OF PERIOD";
		}
		return "";
	}

	const char* PenaltyStateName(PenaltyState State)
	{
		switch (State)
		{
		case PenaltyState::Pending:  return "TO BOX";
		case PenaltyState::Serving:  return "SERVING";
		case PenaltyState::Complete: return "RETURN";
		case PenaltyState::Released: return "RELEASED";
		case PenaltyState::Ejected:  return "EJECTED";
		case PenaltyState::Caution:  return "CAUTION";
		case PenaltyState::Voided:   return "VOID";
		}
		return "";
	}

	const char* ResultName(ResultKind Result)
	{
		switch (Result)
		{
		case ResultKind::None:        return "";
		case ResultKind::Regulation:  return "regulation";
		case ResultKind::Overtime:    return "after overtime";
		case ResultKind::SuddenDeath: return "sudden death";
		case ResultKind::Draw:        return "draw";
		case ResultKind::Forfeit:     return "forfeit";
		case ResultKind::Abandoned:   return "abandoned";
		}
		return "";
	}

	namespace
	{
		struct RefCommandName { CommandKind Kind; const char* Name; };
		const RefCommandName RefCommandNames[] =
		{
			{ CommandKind::StartPlay, "start" },
			{ CommandKind::StopPlay, "stop" },
			{ CommandKind::Goal, "goal" },
			{ CommandKind::Penalty, "penalty" },
			{ CommandKind::PenaltyInBox, "inbox" },
			{ CommandKind::ReleasePlayer, "release" },
			{ CommandKind::TeamTimeout, "timeout" },
			{ CommandKind::RefereeTimeout, "reftimeout" },
			{ CommandKind::PenaltyShotAward, "shotaward" },
			{ CommandKind::PenaltyShotStart, "shotstart" },
			{ CommandKind::PenaltyShotResult, "shotresult" },
			{ CommandKind::AdjustClock, "adjust" },
			{ CommandKind::SetCap, "setcap" },
			{ CommandKind::VoidEvent, "void" },
			{ CommandKind::EndPeriod, "endperiod" },
			{ CommandKind::SwapEnds, "swapends" },
			{ CommandKind::Forfeit, "forfeit" },
			{ CommandKind::Abandon, "abandon" },
			{ CommandKind::Note, "note" },
		};
	}

	const char* CommandKindName(CommandKind Kind)
	{
		for (const RefCommandName& Entry : RefCommandNames)
		{
			if (Entry.Kind == Kind) { return Entry.Name; }
		}
		return "note";
	}

	bool ParseCommandKind(const std::string& KindName, CommandKind& OutKind)
	{
		for (const RefCommandName& Entry : RefCommandNames)
		{
			if (KindName == Entry.Name) { OutKind = Entry.Kind; return true; }
		}
		return false;
	}

	const char* EventKindName(EventKind Kind)
	{
		switch (Kind)
		{
		case EventKind::PeriodStart:        return "period start";
		case EventKind::PeriodEnd:          return "period end";
		case EventKind::PlayStart:          return "play";
		case EventKind::PlayStop:           return "stop";
		case EventKind::Goal:               return "goal";
		case EventKind::Penalty:            return "sanction";
		case EventKind::PenaltyServing:     return "in box";
		case EventKind::PenaltyComplete:    return "penalty served";
		case EventKind::PlayerReleased:     return "player released";
		case EventKind::TeamTimeout:        return "time-out";
		case EventKind::TimeoutEnd:         return "time-out end";
		case EventKind::RefereeTimeout:     return "referee time-out";
		case EventKind::PenaltyShotAwarded: return "penalty shot awarded";
		case EventKind::PenaltyShotStarted: return "penalty shot start";
		case EventKind::PenaltyShotResult:  return "penalty shot result";
		case EventKind::ClockAdjusted:      return "clock adjusted";
		case EventKind::EndsSwapped:        return "ends swapped";
		case EventKind::CapChanged:         return "cap corrected";
		case EventKind::EventVoided:        return "voided";
		case EventKind::MatchEnd:           return "match end";
		case EventKind::Note:               return "note";
		}
		return "";
	}

	// =============================================================================================
	// Presets
	// =============================================================================================
	Rules CmasChampionshipRules()
	{
		return Rules();
	}

	Rules ClubTournamentRules()
	{
		Rules R;
		R.Name = "Club tournament";
		R.HalfMs = MinutesMs(10);
		R.HalfTimeMs = MinutesMs(2);
		R.StopTimeWindowMs = MinutesMs(1);
		R.OvertimeEnabled = false;
		R.SuddenDeathEnabled = true;
		R.SuddenDeathBreakMs = MinutesMs(1);
		return R;
	}

	Rules ScrimmageRules()
	{
		Rules R;
		R.Name = "Scrimmage";
		R.HalfMs = MinutesMs(10);
		R.HalfTimeMs = MinutesMs(2);
		R.Clock = ClockPolicy::RunningTime;
		R.TimeoutsPerHalf = 0;
		R.OvertimeEnabled = false;
		R.SuddenDeathEnabled = false;
		return R;
	}

	int PresetCount() { return 3; }

	Rules PresetRules(int Index)
	{
		switch (((Index % 3) + 3) % 3)
		{
		case 1:  return ClubTournamentRules();
		case 2:  return ScrimmageRules();
		default: return CmasChampionshipRules();
		}
	}

	// =============================================================================================
	// Formatting
	// =============================================================================================
	std::string FormatClock(Ms Value, bool bTenths)
	{
		const Ms Clamped = Value < 0 ? 0 : Value;
		if (bTenths && Clamped < MinutesMs(1))
		{
			return RefStrFormat("%lld.%lld", RefLL(Clamped / 1000), RefLL((Clamped % 1000) / 100));
		}
		const Ms TotalSeconds = Clamped / 1000;
		return RefStrFormat("%lld:%02lld", RefLL(TotalSeconds / 60), RefLL(TotalSeconds % 60));
	}

	std::string FormatMmSs(Ms Value)
	{
		const Ms TotalSeconds = (Value < 0 ? 0 : Value) / 1000;
		return RefStrFormat("%02lld:%02lld", RefLL(TotalSeconds / 60), RefLL(TotalSeconds % 60));
	}

	std::string FormatUtc(Ms UtcMs)
	{
		// Howard Hinnant's days-from-civil inverse, valid for any date after 1970.
		const long long TotalSeconds = RefLL(UtcMs < 0 ? 0 : UtcMs / 1000);
		long long DayNumber = TotalSeconds / 86400;
		const long long SecondsOfDay = TotalSeconds % 86400;
		DayNumber += 719468;
		const long long Era = DayNumber / 146097;
		const long long DayOfEra = DayNumber - Era * 146097;
		const long long YearOfEra = (DayOfEra - DayOfEra / 1460 + DayOfEra / 36524 - DayOfEra / 146096) / 365;
		long long Year = YearOfEra + Era * 400;
		const long long DayOfYear = DayOfEra - (365 * YearOfEra + YearOfEra / 4 - YearOfEra / 100);
		const long long MonthIndex = (5 * DayOfYear + 2) / 153;
		const long long Day = DayOfYear - (153 * MonthIndex + 2) / 5 + 1;
		const long long Month = MonthIndex < 10 ? MonthIndex + 3 : MonthIndex - 9;
		if (Month <= 2) { ++Year; }
		return RefStrFormat("%04lld-%02lld-%02lld %02lld:%02lld UTC", Year, Month, Day, SecondsOfDay / 3600, (SecondsOfDay % 3600) / 60);
	}

	std::string PenaltyLabel(PenaltyType Type, Ms DurationMs)
	{
		switch (Type)
		{
		case PenaltyType::Caution:  return "CAUTION";
		case PenaltyType::Ejection: return "EJECTION";
		case PenaltyType::Timed:
		default:
			if (DurationMs > 0 && DurationMs % MinutesMs(1) == 0)
			{
				return RefStrFormat("%lld MIN", RefLL(DurationMs / MinutesMs(1)));
			}
			return FormatClock(DurationMs, false);
		}
	}

	// =============================================================================================
	// Match - construction, alerts, events
	// =============================================================================================
	Match::Match()
	{
		S.WhiteOnLeft = Setup.WhiteStartsLeft;
	}

	Match::Match(const MatchSetup& InSetup)
		: Setup(InSetup)
	{
		S.WhiteOnLeft = Setup.WhiteStartsLeft;
	}

	std::vector<Alert> Match::TakeAlerts()
	{
		std::vector<Alert> Out;
		Out.swap(Alerts);
		return Out;
	}

	void Match::Raise(AlertKind Kind, AlertLevel Level, const std::string& Text, Side Team, int Cap, int Value)
	{
		if (bMuted) { return; }
		Alert NewAlert;
		NewAlert.Kind = Kind;
		NewAlert.Level = Level;
		NewAlert.Team = Team;
		NewAlert.Cap = Cap;
		NewAlert.Value = Value;
		NewAlert.AtMs = NowMs;
		NewAlert.Text = Text;
		Alerts.push_back(NewAlert);
	}

	int Match::AddEvent(EventKind Kind, Side Team, int Cap, std::int64_t A, std::int64_t B, const std::string& Text)
	{
		Event NewEvent;
		NewEvent.Id = NextEventId++;
		NewEvent.Kind = Kind;
		NewEvent.AtMs = NowMs;
		NewEvent.Per = S.Per;
		NewEvent.GameMs = S.PeriodElapsedMs;
		NewEvent.Team = Team;
		NewEvent.Cap = Cap;
		NewEvent.A = A;
		NewEvent.B = B;
		NewEvent.Text = Text;
		EventLog.push_back(NewEvent);
		return NewEvent.Id;
	}

	const Event* Match::FindEvent(int EventId) const
	{
		for (const Event& Entry : EventLog) { if (Entry.Id == EventId) { return &Entry; } }
		return nullptr;
	}

	Event* Match::FindEventMutable(int EventId)
	{
		for (Event& Entry : EventLog) { if (Entry.Id == EventId) { return &Entry; } }
		return nullptr;
	}

	const PenaltyEntry* Match::FindPenalty(int PenaltyId) const
	{
		for (const PenaltyEntry& Entry : PenaltyBox) { if (Entry.Id == PenaltyId) { return &Entry; } }
		return nullptr;
	}

	PenaltyEntry* Match::FindPenaltyMutable(int PenaltyId)
	{
		for (PenaltyEntry& Entry : PenaltyBox) { if (Entry.Id == PenaltyId) { return &Entry; } }
		return nullptr;
	}

	std::string Match::Who(Side Team, int Cap) const
	{
		if (Cap > 0) { return RefStrFormat("%s #%d", SideName(Team), Cap); }
		return std::string(SideName(Team)) + " (team)";
	}

	const std::string& Match::TeamName(Side Team) const
	{
		return Team == Side::Black ? Setup.BlackName : Setup.WhiteName;
	}

	// =============================================================================================
	// Match - derived state
	// =============================================================================================
	Ms Match::PeriodLengthMs(Period Per) const
	{
		const Rules& R = Setup.MatchRules;
		switch (Per)
		{
		case Period::FirstHalf:
		case Period::SecondHalf:       return R.HalfMs;
		case Period::HalfTime:         return R.HalfTimeMs;
		case Period::OvertimeBreak:    return R.OvertimeBreakMs;
		case Period::OvertimeFirst:
		case Period::OvertimeSecond:   return R.OvertimeHalfMs;
		case Period::OvertimeHalfTime: return R.OvertimeHalfTimeMs;
		case Period::SuddenDeathBreak: return R.SuddenDeathBreakMs;
		default:                       return 0;
		}
	}

	Ms Match::DisplayMs() const
	{
		if (S.Per == Period::PreGame) { return Setup.MatchRules.HalfMs; }
		if (S.Per == Period::Final) { return 0; }
		if (CountsUp()) { return S.PeriodElapsedMs; }
		const Ms Len = PeriodLengthMs(S.Per);
		return Len > S.PeriodElapsedMs ? Len - S.PeriodElapsedMs : 0;
	}

	bool Match::InStopWindow() const
	{
		const Rules& R = Setup.MatchRules;
		if (!IsPlayPeriod(S.Per)) { return false; }
		switch (R.Clock)
		{
		case ClockPolicy::StopTimeAlways: return true;
		case ClockPolicy::RunningTime:    return false;
		case ClockPolicy::StopTimeLastMinutes:
		default:
			if (S.Per == Period::SuddenDeath) { return true; }
			if (S.Per == Period::SecondHalf || S.Per == Period::OvertimeSecond)
			{
				return PeriodLengthMs(S.Per) - S.PeriodElapsedMs <= R.StopTimeWindowMs;
			}
			return false;
		}
	}

	bool Match::StopStopsClock(StopReason Reason) const
	{
		switch (Reason)
		{
		case StopReason::TeamTimeout:
		case StopReason::RefereeTimeout:
		case StopReason::PenaltyShot:
		case StopReason::PeriodEnd:
			return true;
		case StopReason::Goal:
			return Setup.MatchRules.GoalStopsClock;
		case StopReason::Infringement:
		case StopReason::None:
		default:
			return InStopWindow();
		}
	}

	bool Match::ClockRunning() const
	{
		if (!IsPlayPeriod(S.Per)) { return false; }
		if (S.TimeoutTeam != Side::None || S.RefTimeout || S.Shot != ShotState::None) { return false; }
		const Ms Len = PeriodLengthMs(S.Per);
		if (Len > 0 && S.PeriodElapsedMs >= Len) { return false; }
		return S.Live || !StopStopsClock(S.Stop);
	}

	int Match::Strength(Side Team) const
	{
		int Out = 0;
		for (const PenaltyEntry& Entry : PenaltyBox)
		{
			if (Entry.Team != Team) { continue; }
			if (Entry.IsActive() || (Entry.State == PenaltyState::Ejected && Setup.MatchRules.EjectionLeavesTeamShort)) { ++Out; }
		}
		return std::max(0, Setup.MatchRules.PlayersInWater - Out);
	}

	namespace
	{
		bool RefTimeoutsAllowedIn(Period Per, const Rules& R)
		{
			if (Per == Period::FirstHalf || Per == Period::SecondHalf) { return true; }
			return R.TimeoutsInOvertime && (Per == Period::OvertimeFirst || Per == Period::OvertimeSecond || Per == Period::SuddenDeath);
		}
	}

	int Match::TimeoutsLeft(Side Team) const
	{
		if (Team == Side::None) { return 0; }
		const Rules& R = Setup.MatchRules;
		// Before the match and in breaks, show what the next half will have.
		const Period Ref = IsPlayPeriod(S.Per) ? S.Per : (S.Per == Period::PreGame ? Period::FirstHalf : (IsBreakPeriod(S.Per) ? RefNextPlayPeriod(S.Per) : S.Per));
		if (!RefTimeoutsAllowedIn(Ref, R)) { return 0; }
		const int Used = IsPlayPeriod(S.Per) ? S.TimeoutsUsed[SideIndex(Team)] : 0;
		return std::max(0, R.TimeoutsPerHalf - Used);
	}

	bool Match::CanCallTimeout(Side Team) const
	{
		if (Team == Side::None || !IsPlayPeriod(S.Per)) { return false; }
		if (!RefTimeoutsAllowedIn(S.Per, Setup.MatchRules)) { return false; }
		if (S.TimeoutTeam != Side::None || S.Shot != ShotState::None) { return false; }
		return S.TimeoutsUsed[SideIndex(Team)] < Setup.MatchRules.TimeoutsPerHalf;
	}

	std::string Match::StatusLine() const
	{
		if (S.Per == Period::PreGame) { return "READY - START begins the 1ST HALF"; }
		if (S.Shot != ShotState::None && S.ShotAfterBuzzer)
		{
			return std::string("PENALTY SHOT ") + SideName(S.ShotTeam) + " after the buzzer";
		}
		if (S.Per == Period::Final) { return std::string("FINAL - ") + ResultName(S.Result); }
		if (IsBreakPeriod(S.Per))
		{
			return std::string("BREAK - START begins the ") + PeriodName(RefNextPlayPeriod(S.Per));
		}
		switch (S.Shot)
		{
		case ShotState::Setup:   return std::string("PENALTY SHOT ") + SideName(S.ShotTeam) + " - setting up";
		case ShotState::Running: return std::string("PENALTY SHOT ") + SideName(S.ShotTeam);
		case ShotState::TimeUp:  return "PENALTY SHOT - TIME - result?";
		default: break;
		}
		if (S.TimeoutTeam != Side::None) { return std::string("TEAM TIME-OUT ") + SideName(S.TimeoutTeam) + " - clock stopped"; }
		if (S.RefTimeout) { return "REFEREE TIME-OUT - clock stopped"; }
		if (S.Live) { return InStopWindow() ? "PLAY ON - STOP TIME" : "PLAY ON"; }
		return std::string("STOPPED - ") + StopReasonName(S.Stop) + (ClockRunning() ? " - clock running" : " - clock stopped");
	}

	int Match::SanctionCount(Side Team, int Cap) const
	{
		if (Cap <= 0) { return 0; }
		int Count = 0;
		for (const PenaltyEntry& Entry : PenaltyBox)
		{
			if (Entry.Team == Team && Entry.Cap == Cap && Entry.State != PenaltyState::Voided) { ++Count; }
		}
		return Count;
	}

	void Match::PeriodScore(Period Per, int& OutWhite, int& OutBlack) const
	{
		OutWhite = 0;
		OutBlack = 0;
		for (const Event& Entry : EventLog)
		{
			if (Entry.Kind != EventKind::Goal || Entry.Voided || Entry.Per != Per) { continue; }
			if (Entry.Team == Side::White) { ++OutWhite; } else if (Entry.Team == Side::Black) { ++OutBlack; }
		}
	}

	// =============================================================================================
	// Match - the clock engine
	// =============================================================================================
	void Match::AdvanceTo(Ms InNowMs)
	{
		if (InNowMs <= NowMs) { FireDue(); return; }
		Step(InNowMs - NowMs);
	}

	void Match::CatchUpSilently(Ms InNowMs)
	{
		const bool bWasMuted = bMuted;
		bMuted = true;
		AdvanceTo(InNowMs);
		bMuted = bWasMuted;
	}

	void Match::Step(Ms DeltaMs)
	{
		FireDue();
		Ms Left = DeltaMs;
		// Every chunk ends on a threshold (or the end of the step) and FireDue resolves it, so this
		// terminates; the guard only protects the app against a logic error turning into a hang.
		for (int Guard = 0; Left > 0 && Guard < 1000000; ++Guard)
		{
			const Ms Next = NextThresholdMs();
			const Ms Chunk = (Next > 0 && Next < Left) ? Next : Left;
			ApplyDelta(Chunk);
			Left -= Chunk;
			FireDue();
		}
		if (Left > 0) { NowMs += Left; }
	}

	namespace
	{
		bool RefStopWindowApplies(Period Per, const Rules& R)
		{
			return R.Clock == ClockPolicy::StopTimeLastMinutes && (Per == Period::SecondHalf || Per == Period::OvertimeSecond);
		}
	}

	Ms Match::NextThresholdMs() const
	{
		const Rules& R = Setup.MatchRules;
		Ms Best = -1;
		auto Consider = [&Best](Ms Delta)
		{
			if (Delta > 0 && (Best < 0 || Delta < Best)) { Best = Delta; }
		};

		if (ClockRunning())
		{
			const Ms Len = PeriodLengthMs(S.Per);
			if (Len > 0)
			{
				const Ms Rem = Len - S.PeriodElapsedMs;
				Consider(Rem);
				if (!S.OneMinuteFired) { Consider(Rem - R.OneMinuteWarningMs); }
				if (S.NextCountdownSecond > 0) { Consider(Rem - SecondsMs(S.NextCountdownSecond)); }
				if (!S.StopWindowFired && RefStopWindowApplies(S.Per, R)) { Consider(Rem - R.StopTimeWindowMs); }
			}
			for (const PenaltyEntry& Entry : PenaltyBox)
			{
				if (Entry.State != PenaltyState::Serving) { continue; }
				Consider(Entry.RemainingMs());
				if (!Entry.ReturnWarned) { Consider(Entry.RemainingMs() - R.PenaltyReturnWarningMs); }
			}
		}
		if (S.TimeoutTeam != Side::None)
		{
			Consider(R.TimeoutMs - S.TimeoutElapsedMs);
			if (!S.TimeoutWarned) { Consider(R.TimeoutMs - R.TimeoutWarningMs - S.TimeoutElapsedMs); }
		}
		if (S.Shot == ShotState::Running)
		{
			if (R.PenaltyShotMs > 0) { Consider(R.PenaltyShotMs - S.ShotElapsedMs); }
			if (!S.ShotPossessionWarned && R.PenaltyShotPossessionMs > 0) { Consider(R.PenaltyShotPossessionMs - S.ShotElapsedMs); }
		}
		if (S.GoalRestartActive && !S.GoalRestartWarned && R.GoalRestartMs > 0)
		{
			Consider(R.GoalRestartMs - S.GoalRestartElapsedMs);
		}
		if (IsBreakPeriod(S.Per))
		{
			const Ms BreakRem = PeriodLengthMs(S.Per) - S.PeriodElapsedMs;
			Consider(BreakRem);
			if (!S.BreakWarned) { Consider(BreakRem - R.BreakWarningMs); }
		}
		return Best;
	}

	void Match::ApplyDelta(Ms DeltaMs)
	{
		if (DeltaMs <= 0) { return; }
		if (ClockRunning())
		{
			S.PeriodElapsedMs += DeltaMs;
			for (PenaltyEntry& Entry : PenaltyBox)
			{
				if (Entry.State == PenaltyState::Serving) { Entry.ServedMs = std::min(Entry.DurationMs, Entry.ServedMs + DeltaMs); }
			}
		}
		if (IsBreakPeriod(S.Per))
		{
			S.PeriodElapsedMs = std::min(PeriodLengthMs(S.Per), S.PeriodElapsedMs + DeltaMs);
		}
		if (S.TimeoutTeam != Side::None) { S.TimeoutElapsedMs += DeltaMs; }
		if (S.RefTimeout) { S.RefTimeoutElapsedMs += DeltaMs; }
		if (S.Shot == ShotState::Running) { S.ShotElapsedMs += DeltaMs; }
		if (S.GoalRestartActive) { S.GoalRestartElapsedMs += DeltaMs; }
		if (IsPlayPeriod(S.Per) && !S.Live) { S.StoppedElapsedMs += DeltaMs; }
		NowMs += DeltaMs;
	}

	void Match::FireDue()
	{
		const Rules& R = Setup.MatchRules;

		// ---- the period clock ---------------------------------------------------------------
		if (IsPlayPeriod(S.Per))
		{
			const Ms Len = PeriodLengthMs(S.Per);
			if (Len > 0)
			{
				const Ms Rem = Len - S.PeriodElapsedMs;
				if (!S.StopWindowFired && RefStopWindowApplies(S.Per, R) && Rem <= R.StopTimeWindowMs)
				{
					S.StopWindowFired = true;
					if (Rem > 0)
					{
						Raise(AlertKind::StopTimeWindow, AlertLevel::Notice,
							RefStrFormat("STOP TIME - last %s, the clock stops at every break except a goal", FormatClock(R.StopTimeWindowMs, false).c_str()));
					}
				}
				if (!S.OneMinuteFired && Rem <= R.OneMinuteWarningMs)
				{
					S.OneMinuteFired = true;
					if (Rem > 0)
					{
						Raise(AlertKind::OneMinute, AlertLevel::Major, std::string("1 MINUTE LEFT - ") + PeriodName(S.Per));
					}
				}
				if (S.NextCountdownSecond > 0 && Rem <= SecondsMs(S.NextCountdownSecond))
				{
					const int Shown = RefCeilSeconds(Rem);
					if (Rem > 0) { Raise(AlertKind::CountdownTick, AlertLevel::Info, RefStrFormat("%d", Shown), Side::None, 0, Shown); }
					S.NextCountdownSecond = Rem > 0 ? Shown - 1 : 0;
				}
				// A shot stops the clock, so the clock only ever runs out with no shot pending.
				if (Rem <= 0)
				{
					S.PeriodElapsedMs = Len;
					EndCurrentPeriod(false);
				}
			}
		}

		// ---- the penalty box ----------------------------------------------------------------
		for (PenaltyEntry& Entry : PenaltyBox)
		{
			if (Entry.State != PenaltyState::Serving) { continue; }
			const Ms PenRem = Entry.RemainingMs();
			if (PenRem <= 0)
			{
				Entry.State = PenaltyState::Complete;
				AddEvent(EventKind::PenaltyComplete, Entry.Team, Entry.Cap, Entry.Id, 0, "");
				Raise(AlertKind::PenaltyComplete, AlertLevel::Critical,
					Who(Entry.Team, Entry.Cap) + " PENALTY SERVED - may return", Entry.Team, Entry.Cap, Entry.Id);
			}
			else if (!Entry.ReturnWarned && PenRem <= R.PenaltyReturnWarningMs)
			{
				Entry.ReturnWarned = true;
				Raise(AlertKind::PenaltyReturnSoon, AlertLevel::Notice,
					RefStrFormat("%s back in %d s - get them to the wall", Who(Entry.Team, Entry.Cap).c_str(), RefCeilSeconds(PenRem)),
					Entry.Team, Entry.Cap, Entry.Id);
			}
		}

		// ---- team time-out ------------------------------------------------------------------
		if (S.TimeoutTeam != Side::None)
		{
			const Ms TimeoutRem = R.TimeoutMs - S.TimeoutElapsedMs;
			if (TimeoutRem <= 0)
			{
				const Side Team = S.TimeoutTeam;
				S.TimeoutTeam = Side::None;
				S.TimeoutEventId = 0;
				AddEvent(EventKind::TimeoutEnd, Team, 0, 0, 0, "");
				Raise(AlertKind::TimeoutOver, AlertLevel::Critical,
					std::string("TIME-OUT OVER - ") + SideName(Team) + " - restart play", Team);
			}
			else if (!S.TimeoutWarned && TimeoutRem <= R.TimeoutWarningMs)
			{
				S.TimeoutWarned = true;
				Raise(AlertKind::TimeoutWarning, AlertLevel::Notice,
					RefStrFormat("%d s left in the %s time-out", RefCeilSeconds(TimeoutRem), SideName(S.TimeoutTeam)), S.TimeoutTeam);
			}
		}

		// ---- penalty shot -------------------------------------------------------------------
		if (S.Shot == ShotState::Running)
		{
			if (!S.ShotPossessionWarned && R.PenaltyShotPossessionMs > 0 && S.ShotElapsedMs >= R.PenaltyShotPossessionMs)
			{
				S.ShotPossessionWarned = true;
				Raise(AlertKind::PenaltyShotPossession, AlertLevel::Info,
					RefStrFormat("%d s - possession taken? (otherwise defended)", RefCeilSeconds(R.PenaltyShotPossessionMs)), S.ShotTeam);
			}
			if (R.PenaltyShotMs > 0 && S.ShotElapsedMs >= R.PenaltyShotMs)
			{
				S.Shot = ShotState::TimeUp;
				Raise(AlertKind::PenaltyShotTimeUp, AlertLevel::Critical, "PENALTY SHOT TIME - goal or defended?", S.ShotTeam);
			}
		}

		// ---- goal restart (CMAS 15.1.6) -----------------------------------------------------
		if (S.GoalRestartActive && !S.GoalRestartWarned && R.GoalRestartMs > 0 && S.GoalRestartElapsedMs >= R.GoalRestartMs)
		{
			S.GoalRestartWarned = true;
			Raise(AlertKind::GoalRestartDue, AlertLevel::Major,
				RefStrFormat("%d s since the goal - restart play", RefCeilSeconds(R.GoalRestartMs)));
		}

		// ---- breaks -------------------------------------------------------------------------
		if (IsBreakPeriod(S.Per))
		{
			const Ms BreakRem = PeriodLengthMs(S.Per) - S.PeriodElapsedMs;
			if (!S.BreakWarned && BreakRem <= R.BreakWarningMs)
			{
				S.BreakWarned = true;
				if (BreakRem > 0)
				{
					Raise(AlertKind::BreakWarning, AlertLevel::Major,
						RefStrFormat("%d s - teams to the walls for the %s", RefCeilSeconds(BreakRem), PeriodName(RefNextPlayPeriod(S.Per))));
				}
			}
			if (!S.BreakOverFired && BreakRem <= 0)
			{
				S.BreakOverFired = true;
				Raise(AlertKind::BreakOver, AlertLevel::Critical,
					std::string(PeriodName(S.Per)) + " OVER - START the " + PeriodName(RefNextPlayPeriod(S.Per)));
			}
		}
	}

	void Match::ResetPeriodFlags()
	{
		const Rules& R = Setup.MatchRules;
		const Ms Len = PeriodLengthMs(S.Per);
		const bool bTimedPlay = IsPlayPeriod(S.Per) && Len > 0;
		S.OneMinuteFired = !bTimedPlay || Len <= R.OneMinuteWarningMs;
		S.StopWindowFired = !bTimedPlay || !RefStopWindowApplies(S.Per, R) || Len <= R.StopTimeWindowMs;
		const int Countdown = static_cast<int>(R.FinalCountdownMs / 1000);
		S.NextCountdownSecond = bTimedPlay && Countdown > 0 ? std::min(Countdown, RefCeilSeconds(Len) - 1) : 0;
		const bool bBreak = IsBreakPeriod(S.Per);
		S.BreakWarned = !bBreak || Len <= R.BreakWarningMs;
		S.BreakOverFired = !bBreak || Len <= 0;
	}

	void Match::RecomputePeriodFlags()
	{
		const Rules& R = Setup.MatchRules;
		const Ms Len = PeriodLengthMs(S.Per);
		const Ms Rem = Len - S.PeriodElapsedMs;
		if (IsPlayPeriod(S.Per) && Len > 0)
		{
			S.OneMinuteFired = Rem <= R.OneMinuteWarningMs;
			S.StopWindowFired = !RefStopWindowApplies(S.Per, R) || Rem <= R.StopTimeWindowMs;
			const int Countdown = static_cast<int>(R.FinalCountdownMs / 1000);
			S.NextCountdownSecond = (Countdown > 0 && Rem > 0) ? std::min(Countdown, RefCeilSeconds(Rem) - 1) : 0;
		}
		if (IsBreakPeriod(S.Per))
		{
			S.BreakWarned = Rem <= R.BreakWarningMs;
			S.BreakOverFired = Rem <= 0;
		}
	}

	// =============================================================================================
	// Match - period transitions
	// =============================================================================================
	void Match::EnterPlayPeriod(Period Per)
	{
		S.Per = Per;
		S.LastPlayPeriod = Per;
		S.PeriodElapsedMs = 0;
		S.Live = true;
		S.Stop = StopReason::None;
		S.StoppedElapsedMs = 0;
		S.TimeoutsUsed[0] = 0;
		S.TimeoutsUsed[1] = 0;
		S.TimeoutTeam = Side::None;
		S.TimeoutEventId = 0;
		S.RefTimeout = false;
		S.GoalRestartActive = false;
		ResetPeriodFlags();
		AddEvent(EventKind::PeriodStart, Side::None, 0, static_cast<int>(Per), 0, PeriodName(Per));
		Raise(AlertKind::PeriodStarted, AlertLevel::Major, std::string(PeriodName(Per)) + " - PLAY", Side::None, 0, static_cast<int>(Per));
	}

	void Match::EnterBreakPeriod(Period Per)
	{
		S.Per = Per;
		S.PeriodElapsedMs = 0;
		S.Live = false;
		S.Stop = StopReason::PeriodEnd;
		ResetPeriodFlags();
		// Teams change ends at half time (and at the overtime half time).
		if (Per == Period::HalfTime || Per == Period::OvertimeHalfTime)
		{
			S.WhiteOnLeft = !S.WhiteOnLeft;
			AddEvent(EventKind::EndsSwapped, Side::None, 0, 1, 0, "");
		}
	}

	void Match::EndCurrentPeriod(bool bManual)
	{
		const Period Ended = S.Per;
		if (!IsPlayPeriod(Ended)) { return; }
		const Rules& R = Setup.MatchRules;

		S.Live = false;
		S.Stop = StopReason::PeriodEnd;
		S.TimeoutTeam = Side::None;
		S.TimeoutEventId = 0;
		S.RefTimeout = false;
		S.GoalRestartActive = false;
		AddEvent(EventKind::PeriodEnd, Side::None, 0, static_cast<int>(Ended), bManual ? 1 : 0, PeriodName(Ended));

		Period Next = Period::Final;
		switch (Ended)
		{
		case Period::FirstHalf:
			Next = Period::HalfTime;
			break;
		case Period::SecondHalf:
			if (Tied() && Setup.NeedsWinner)
			{
				Next = R.OvertimeEnabled ? Period::OvertimeBreak : (R.SuddenDeathEnabled ? Period::SuddenDeathBreak : Period::Final);
			}
			break;
		case Period::OvertimeFirst:
			Next = Period::OvertimeHalfTime;
			break;
		case Period::OvertimeSecond:
			if (Tied() && R.SuddenDeathEnabled) { Next = Period::SuddenDeathBreak; }
			break;
		default:
			break;
		}

		if (Next == Period::Final)
		{
			ResultKind Kind = ResultKind::Regulation;
			if (Tied()) { Kind = ResultKind::Draw; }
			else if (Ended == Period::SuddenDeath) { Kind = ResultKind::SuddenDeath; }
			else if (Ended == Period::OvertimeFirst || Ended == Period::OvertimeSecond) { Kind = ResultKind::Overtime; }
			FinishMatch(Kind);
			return;
		}

		std::string Text;
		switch (Next)
		{
		case Period::HalfTime:         Text = "HALF TIME - change ends"; break;
		case Period::OvertimeBreak:    Text = "FULL TIME - TIED - overtime next"; break;
		case Period::OvertimeHalfTime: Text = "OVERTIME HALF TIME - change ends"; break;
		case Period::SuddenDeathBreak: Text = "TIED - SUDDEN DEATH next, first goal wins"; break;
		default:                       Text = std::string("END OF ") + PeriodName(Ended); break;
		}
		Raise(AlertKind::PeriodEnded, AlertLevel::Critical, Text, Side::None, 0, static_cast<int>(Ended));
		EnterBreakPeriod(Next);
	}

	void Match::FinishMatch(ResultKind Kind)
	{
		S.Per = Period::Final;
		S.Live = false;
		S.Stop = StopReason::PeriodEnd;
		S.TimeoutTeam = Side::None;
		S.TimeoutEventId = 0;
		S.RefTimeout = false;
		S.Shot = ShotState::None;
		S.GoalRestartActive = false;
		S.Result = Kind;
		if (Kind == ResultKind::Draw || Kind == ResultKind::Abandoned) { S.Winner = Side::None; }
		else { S.Winner = S.Score[0] > S.Score[1] ? Side::White : (S.Score[1] > S.Score[0] ? Side::Black : Side::None); }
		AddEvent(EventKind::MatchEnd, S.Winner, 0, static_cast<int>(Kind), 0, ResultName(Kind));
		Raise(AlertKind::MatchFinished, AlertLevel::Critical,
			RefStrFormat("FULL TIME  %s %d : %d %s  (%s)", Setup.WhiteName.c_str(), S.Score[0], S.Score[1], Setup.BlackName.c_str(), ResultName(Kind)),
			S.Winner);
	}

	void Match::StopPlayInternal(StopReason Reason)
	{
		if (!S.Live)
		{
			// Already stopped: the stoppage takes on the stronger reason. A goal break stays a goal
			// break if a penalty is handed out during it ("excepting a goal"); time-outs and penalty
			// shots always take over.
			if (!(Reason == StopReason::Infringement && S.Stop == StopReason::Goal)) { S.Stop = Reason; }
			return;
		}
		S.Live = false;
		S.Stop = Reason;
		S.StoppedElapsedMs = 0;
		AddEvent(EventKind::PlayStop, Side::None, 0, static_cast<int>(Reason), 0, StopReasonName(Reason));
	}

	void Match::BeginGoalRestart()
	{
		S.GoalRestartActive = true;
		S.GoalRestartElapsedMs = 0;
		S.GoalRestartWarned = false;
	}

	void Match::CreditLateGoal(int EventId)
	{
		const Period Credit = S.LastPlayPeriod;
		Event* Late = FindEventMutable(EventId);
		if (Late)
		{
			Late->Per = Credit;
			Late->GameMs = Credit == Period::SuddenDeath ? Late->GameMs : PeriodLengthMs(Credit);
		}
		const Side Team = Late ? Late->Team : Side::None;
		const int Cap = Late ? Late->Cap : 0;
		Raise(AlertKind::GoalScored, AlertLevel::Major,
			RefStrFormat("LATE GOAL %s credited to the %s   %d : %d", Who(Team, Cap).c_str(), PeriodName(Credit), S.Score[0], S.Score[1]),
			Team, Cap, EventId);
		if (S.Per == Period::Final || S.Per == Period::OvertimeBreak || S.Per == Period::SuddenDeathBreak)
		{
			ReevaluateResult();
		}
	}

	void Match::ReevaluateResult()
	{
		const Rules& R = Setup.MatchRules;
		const Period Last = S.LastPlayPeriod;

		// What the end of Last would have led to with the score as it stands now.
		Period Next = Period::Final;
		if (Tied() && Setup.NeedsWinner)
		{
			if (Last == Period::SecondHalf)
			{
				Next = R.OvertimeEnabled ? Period::OvertimeBreak : (R.SuddenDeathEnabled ? Period::SuddenDeathBreak : Period::Final);
			}
			else if (Last == Period::OvertimeSecond || Last == Period::SuddenDeath)
			{
				Next = R.SuddenDeathEnabled ? Period::SuddenDeathBreak : Period::Final;
			}
		}

		if (Next == Period::Final)
		{
			if (S.Per == Period::Final || S.Per == Period::OvertimeBreak || S.Per == Period::SuddenDeathBreak)
			{
				ResultKind Kind = ResultKind::Regulation;
				if (Tied()) { Kind = ResultKind::Draw; }
				else if (Last == Period::SuddenDeath) { Kind = ResultKind::SuddenDeath; }
				else if (Last == Period::OvertimeFirst || Last == Period::OvertimeSecond) { Kind = ResultKind::Overtime; }
				if (S.Per == Period::Final && S.Result == Kind
					&& S.Winner == (S.Score[0] > S.Score[1] ? Side::White : (S.Score[1] > S.Score[0] ? Side::Black : Side::None)))
				{
					return;   // same outcome, different margin: nothing to re-announce
				}
				FinishMatch(Kind);
			}
			return;
		}
		if (S.Per == Next) { return; }
		// The late goal (or the void) leaves a knockout game tied: back to extra time.
		S.Result = ResultKind::None;
		S.Winner = Side::None;
		Raise(AlertKind::PeriodEnded, AlertLevel::Critical,
			std::string("TIED - ") + PeriodName(Next) + " next", Side::None, 0, static_cast<int>(Last));
		EnterBreakPeriod(Next);
	}

	// =============================================================================================
	// Match - commands
	// =============================================================================================
	bool Match::Apply(const Command& Cmd, std::string* OutError)
	{
		Command Stamped = Cmd;
		if (Stamped.AtMs < NowMs) { Stamped.AtMs = NowMs; }
		AdvanceTo(Stamped.AtMs);

		std::string Error;
		if (!Execute(Stamped, Error))
		{
			if (OutError) { *OutError = Error; }
			Raise(AlertKind::Rejected, AlertLevel::Notice, Error);
			return false;
		}
		Log.push_back(Stamped);
		FireDue();
		return true;
	}

	bool Match::Execute(const Command& Cmd, std::string& OutError)
	{
		const Rules& R = Setup.MatchRules;
		const bool bPlay = IsPlayPeriod(S.Per);
		const bool bTeam = Cmd.Team == Side::White || Cmd.Team == Side::Black;
		const int TeamIdx = SideIndex(Cmd.Team);

		switch (Cmd.Kind)
		{
		// ---- the buzzer ---------------------------------------------------------------------
		case CommandKind::StartPlay:
		{
			if (S.Per == Period::Final) { OutError = "the match is over"; return false; }
			if (S.Shot != ShotState::None) { OutError = "finish the penalty shot first"; return false; }
			if (S.Per == Period::PreGame) { EnterPlayPeriod(Period::FirstHalf); return true; }
			if (IsBreakPeriod(S.Per)) { EnterPlayPeriod(RefNextPlayPeriod(S.Per)); return true; }
			if (S.Live) { OutError = "play is already live"; return false; }
			if (S.TimeoutTeam != Side::None)
			{
				AddEvent(EventKind::TimeoutEnd, S.TimeoutTeam, 0, 1, 0, "ended early");
				S.TimeoutTeam = Side::None;
				S.TimeoutEventId = 0;
			}
			S.RefTimeout = false;
			S.GoalRestartActive = false;
			S.Live = true;
			S.Stop = StopReason::None;
			AddEvent(EventKind::PlayStart, Side::None, 0, 0, 0, "");
			Raise(AlertKind::PlayResumed, AlertLevel::Info, "PLAY");
			return true;
		}

		case CommandKind::StopPlay:
		{
			if (!bPlay || !S.Live) { OutError = "play is not live"; return false; }
			StopPlayInternal(StopReason::Infringement);
			Raise(AlertKind::PlayStopped, AlertLevel::Info, InStopWindow() ? "STOPPED - clock stopped (stop time)" : "STOPPED");
			return true;
		}

		// ---- goals --------------------------------------------------------------------------
		case CommandKind::Goal:
		{
			if (!bTeam) { OutError = "which team scored?"; return false; }
			if (S.Per == Period::PreGame) { OutError = "the match has not started"; return false; }
			if (S.Per == Period::Final && (S.Result == ResultKind::Forfeit || S.Result == ResultKind::Abandoned))
			{
				OutError = "the match was forfeited / abandoned";
				return false;
			}
			if (S.Shot != ShotState::None) { OutError = "record the penalty shot result instead"; return false; }
			const std::int64_t Kind = std::max<std::int64_t>(0, std::min<std::int64_t>(2, Cmd.A));
			// The stoppage is logged first so the goal is the newest entry in the record.
			if (bPlay) { StopPlayInternal(StopReason::Goal); }
			++S.Score[TeamIdx];
			const int EventId = AddEvent(EventKind::Goal, Cmd.Team, Cmd.Cap, Kind, Cmd.B, RefGoalKindName(Kind));
			if (bPlay)
			{
				BeginGoalRestart();
				Raise(AlertKind::GoalScored, AlertLevel::Major,
					RefStrFormat("GOAL %s   %d : %d", Who(Cmd.Team, Cmd.Cap).c_str(), S.Score[0], S.Score[1]), Cmd.Team, Cmd.Cap, EventId);
				if (S.Per == Period::SuddenDeath) { EndCurrentPeriod(false); }
				return true;
			}
			// A goal recorded during a break (or after the final buzzer) was scored at the buzzer.
			CreditLateGoal(EventId);
			return true;
		}

		// ---- sanctions ----------------------------------------------------------------------
		case CommandKind::Penalty:
		{
			if (!bTeam) { OutError = "which team?"; return false; }
			if (S.Per == Period::Final) { OutError = "the match is over"; return false; }
			const PenaltyType Type = static_cast<PenaltyType>(std::max<std::int64_t>(0, std::min<std::int64_t>(2, Cmd.A)));
			const Ms Duration = Type == PenaltyType::Timed ? RefClampMs(Cmd.B, 0, MinutesMs(60)) : 0;
			if (Type == PenaltyType::Timed && Duration <= 0) { OutError = "a time penalty needs a duration"; return false; }
			if (bPlay && S.Live) { StopPlayInternal(StopReason::Infringement); }

			const int EventId = AddEvent(EventKind::Penalty, Cmd.Team, Cmd.Cap, static_cast<int>(Type), Duration, Cmd.Text);
			PenaltyEntry Entry;
			Entry.Id = NextPenaltyId++;
			Entry.EventId = EventId;
			Entry.Team = Cmd.Team;
			Entry.Cap = Cmd.Cap;
			Entry.Type = Type;
			Entry.DurationMs = Duration;
			Entry.Infringement = Cmd.Text;
			Entry.AwardedPer = S.Per;
			Entry.AwardedGameMs = S.PeriodElapsedMs;
			Entry.ReturnWarned = Duration <= R.PenaltyReturnWarningMs;
			switch (Type)
			{
			case PenaltyType::Caution:  Entry.State = PenaltyState::Caution; break;
			case PenaltyType::Ejection: Entry.State = PenaltyState::Ejected; break;
			case PenaltyType::Timed:
			default:                    Entry.State = R.PenaltyStartsOnAward ? PenaltyState::Serving : PenaltyState::Pending; break;
			}
			PenaltyBox.push_back(Entry);
			LastAwardedPenaltyId = Entry.Id;

			const int Count = SanctionCount(Cmd.Team, Cmd.Cap);
			std::string Text = Who(Cmd.Team, Cmd.Cap) + "  " + PenaltyLabel(Type, Duration);
			if (!Cmd.Text.empty()) { Text += "  " + Cmd.Text; }
			if (Entry.State == PenaltyState::Pending) { Text += " - tap IN BOX when seated"; }
			if (Count >= 2) { Text += RefStrFormat("  (sanction %d for this player)", Count); }
			Raise(AlertKind::PenaltyAwarded, Type == PenaltyType::Caution ? AlertLevel::Notice : AlertLevel::Major, Text, Cmd.Team, Cmd.Cap, Entry.Id);
			if (Entry.State == PenaltyState::Serving)
			{
				AddEvent(EventKind::PenaltyServing, Cmd.Team, Cmd.Cap, Entry.Id, 0, "");
			}
			return true;
		}

		case CommandKind::PenaltyInBox:
		{
			PenaltyEntry* Entry = FindPenaltyMutable(static_cast<int>(Cmd.A));
			if (!Entry || Entry->State != PenaltyState::Pending) { OutError = "that penalty is not waiting for the box"; return false; }
			Entry->State = PenaltyState::Serving;
			AddEvent(EventKind::PenaltyServing, Entry->Team, Entry->Cap, Entry->Id, 0, "");
			Raise(AlertKind::PenaltyServing, AlertLevel::Info,
				Who(Entry->Team, Entry->Cap) + " in the box - " + FormatClock(Entry->RemainingMs(), false) + " to serve", Entry->Team, Entry->Cap, Entry->Id);
			return true;
		}

		case CommandKind::ReleasePlayer:
		{
			PenaltyEntry* Entry = FindPenaltyMutable(static_cast<int>(Cmd.A));
			if (!Entry || Entry->State != PenaltyState::Complete) { OutError = "that player has not served the penalty yet"; return false; }
			Entry->State = PenaltyState::Released;
			AddEvent(EventKind::PlayerReleased, Entry->Team, Entry->Cap, Entry->Id, 0, "");
			Raise(AlertKind::PlayerReleased, AlertLevel::Info, Who(Entry->Team, Entry->Cap) + " back in the water", Entry->Team, Entry->Cap, Entry->Id);
			return true;
		}

		// ---- time-outs ----------------------------------------------------------------------
		case CommandKind::TeamTimeout:
		{
			if (!bTeam) { OutError = "which team?"; return false; }
			if (!bPlay) { OutError = "time-outs are only called during a half"; return false; }
			if (!RefTimeoutsAllowedIn(S.Per, R)) { OutError = "no time-outs in overtime or sudden death"; return false; }
			if (S.TimeoutTeam != Side::None) { OutError = "a time-out is already running"; return false; }
			if (S.Shot != ShotState::None) { OutError = "not during a penalty shot"; return false; }
			if (S.TimeoutsUsed[TeamIdx] >= R.TimeoutsPerHalf)
			{
				OutError = R.TimeoutsPerHalf <= 0 ? std::string("time-outs are not allowed in these rules")
					: std::string(SideName(Cmd.Team)) + " has no time-out left this half";
				return false;
			}
			StopPlayInternal(StopReason::TeamTimeout);
			S.TimeoutTeam = Cmd.Team;
			S.TimeoutElapsedMs = 0;
			S.TimeoutWarned = R.TimeoutMs <= R.TimeoutWarningMs;
			++S.TimeoutsUsed[TeamIdx];
			S.TimeoutEventId = AddEvent(EventKind::TeamTimeout, Cmd.Team, 0, static_cast<int>(S.Per), 0, "");
			Raise(AlertKind::TimeoutStarted, AlertLevel::Major,
				std::string("TIME-OUT ") + SideName(Cmd.Team) + " - " + FormatClock(R.TimeoutMs, false), Cmd.Team);
			return true;
		}

		case CommandKind::RefereeTimeout:
		{
			if (!bPlay) { OutError = "referee time-outs are only called during play"; return false; }
			if (S.RefTimeout) { OutError = "a referee time-out is already running"; return false; }
			if (S.Shot != ShotState::None) { OutError = "not during a penalty shot"; return false; }
			StopPlayInternal(StopReason::RefereeTimeout);
			S.RefTimeout = true;
			S.RefTimeoutElapsedMs = 0;
			AddEvent(EventKind::RefereeTimeout, Side::None, 0, 0, 0, Cmd.Text);
			Raise(AlertKind::RefereeTimeout, AlertLevel::Major, "REFEREE TIME-OUT - clock stopped");
			return true;
		}

		// ---- penalty shot -------------------------------------------------------------------
		case CommandKind::PenaltyShotAward:
		{
			if (!bTeam) { OutError = "awarded to which team?"; return false; }
			const bool bAfterBuzzer = !bPlay;
			if (S.Per == Period::PreGame) { OutError = "the match has not started"; return false; }
			if (S.Per == Period::Final && (S.Result == ResultKind::Forfeit || S.Result == ResultKind::Abandoned))
			{
				OutError = "the match was forfeited / abandoned";
				return false;
			}
			if (S.Shot != ShotState::None) { OutError = "a penalty shot is already in progress"; return false; }
			if (S.TimeoutTeam != Side::None) { OutError = "not during a time-out"; return false; }
			if (bPlay) { StopPlayInternal(StopReason::PenaltyShot); }
			S.RefTimeout = false;
			S.ShotAfterBuzzer = bAfterBuzzer;
			S.Shot = ShotState::Setup;
			S.ShotTeam = Cmd.Team;
			S.ShotElapsedMs = 0;
			S.ShotPossessionWarned = false;
			S.ShotEventId = AddEvent(EventKind::PenaltyShotAwarded, Cmd.Team, Cmd.Cap, 0, 0, Cmd.Text);
			Raise(AlertKind::PenaltyShotAwarded, AlertLevel::Major,
				std::string("PENALTY SHOT to ") + SideName(Cmd.Team) + (bAfterBuzzer ? " after the buzzer" : "") + " - set up, then START SHOT",
				Cmd.Team, Cmd.Cap, S.ShotEventId);
			return true;
		}

		case CommandKind::PenaltyShotStart:
		{
			if (S.Shot != ShotState::Setup) { OutError = "no penalty shot is set up"; return false; }
			S.Shot = ShotState::Running;
			S.ShotElapsedMs = 0;
			AddEvent(EventKind::PenaltyShotStarted, S.ShotTeam, 0, 0, 0, "");
			Raise(AlertKind::PenaltyShotStarted, AlertLevel::Notice,
				R.PenaltyShotMs > 0 ? std::string("SHOT - ") + FormatClock(R.PenaltyShotMs, false) : std::string("SHOT"), S.ShotTeam);
			return true;
		}

		case CommandKind::PenaltyShotResult:
		{
			if (S.Shot == ShotState::None) { OutError = "no penalty shot in progress"; return false; }
			const bool bGoal = Cmd.A != 0;
			const Side Team = S.ShotTeam;
			const bool bAfterBuzzer = S.ShotAfterBuzzer;
			int GoalEventId = 0;
			if (bGoal)
			{
				++S.Score[SideIndex(Team)];
				GoalEventId = AddEvent(EventKind::Goal, Team, Cmd.Cap, static_cast<int>(GoalKind::PenaltyShot), 0, RefGoalKindName(static_cast<int>(GoalKind::PenaltyShot)));
			}
			AddEvent(EventKind::PenaltyShotResult, Team, Cmd.Cap, bGoal ? 1 : 0, S.ShotEventId, bGoal ? "goal" : "defended");
			S.Shot = ShotState::None;
			S.ShotTeam = Side::None;
			S.ShotAfterBuzzer = false;
			if (bAfterBuzzer)
			{
				if (bGoal) { CreditLateGoal(GoalEventId); }
				else { Raise(AlertKind::PenaltyShotResult, AlertLevel::Notice, "PENALTY SHOT DEFENDED", Team, Cmd.Cap); }
				return true;
			}
			S.Stop = bGoal ? StopReason::Goal : StopReason::Infringement;
			if (bGoal) { BeginGoalRestart(); }
			Raise(AlertKind::PenaltyShotResult, bGoal ? AlertLevel::Major : AlertLevel::Notice,
				bGoal ? RefStrFormat("PENALTY SHOT GOAL %s   %d : %d", SideName(Team), S.Score[0], S.Score[1])
				      : std::string("PENALTY SHOT DEFENDED"), Team, Cmd.Cap);
			if (bGoal && S.Per == Period::SuddenDeath) { EndCurrentPeriod(false); }
			return true;
		}

		// ---- corrections --------------------------------------------------------------------
		case CommandKind::AdjustClock:
		{
			const Ms Len = PeriodLengthMs(S.Per);
			if (bPlay)
			{
				if (S.Per == Period::SuddenDeath) { S.PeriodElapsedMs = std::max<Ms>(0, S.PeriodElapsedMs + Cmd.A); }
				else { S.PeriodElapsedMs = RefClampMs(S.PeriodElapsedMs - Cmd.A, 0, Len); }
			}
			else if (IsBreakPeriod(S.Per))
			{
				S.PeriodElapsedMs = RefClampMs(S.PeriodElapsedMs - Cmd.A, 0, Len);
			}
			else
			{
				OutError = "there is no clock running to adjust";
				return false;
			}
			RecomputePeriodFlags();
			AddEvent(EventKind::ClockAdjusted, Side::None, 0, Cmd.A, 0, "");
			Raise(AlertKind::ClockAdjusted, AlertLevel::Info,
				std::string("CLOCK ") + (Cmd.A >= 0 ? "+" : "-") + FormatClock(Cmd.A >= 0 ? Cmd.A : -Cmd.A, false) + "  now " + FormatClock(DisplayMs(), true));
			return true;
		}

		case CommandKind::SetCap:
		{
			Event* Target = FindEventMutable(static_cast<int>(Cmd.A));
			if (!Target || Target->Voided) { OutError = "no such entry"; return false; }
			if (Target->Kind != EventKind::Goal && Target->Kind != EventKind::Penalty && Target->Kind != EventKind::PenaltyShotAwarded)
			{
				OutError = "only goals and sanctions carry a cap number";
				return false;
			}
			const int OldCap = Target->Cap;
			Target->Cap = std::max(0, Cmd.Cap);
			for (PenaltyEntry& Entry : PenaltyBox)
			{
				if (Entry.EventId == Target->Id) { Entry.Cap = Target->Cap; }
			}
			// Copied out first: AddEvent can grow the log and move Target.
			const Event Changed = *Target;
			AddEvent(EventKind::CapChanged, Changed.Team, Changed.Cap, Changed.Id, OldCap, "");
			Raise(AlertKind::CapChanged, AlertLevel::Info,
				RefStrFormat("%s: cap %d -> %d", EventKindName(Changed.Kind), OldCap, Changed.Cap), Changed.Team, Changed.Cap);
			return true;
		}

		case CommandKind::VoidEvent:
		{
			Event* Target = FindEventMutable(static_cast<int>(Cmd.A));
			if (!Target || Target->Voided) { OutError = "no such entry"; return false; }
			switch (Target->Kind)
			{
			case EventKind::Goal:
				if (S.Per == Period::Final && (S.Result == ResultKind::Forfeit || S.Result == ResultKind::Abandoned))
				{
					OutError = "the match was forfeited / abandoned";
					return false;
				}
				--S.Score[SideIndex(Target->Team)];
				break;
			case EventKind::Penalty:
				for (PenaltyEntry& Entry : PenaltyBox)
				{
					if (Entry.EventId == Target->Id) { Entry.State = PenaltyState::Voided; }
				}
				break;
			case EventKind::TeamTimeout:
				if (S.TimeoutTeam == Target->Team && S.TimeoutEventId == Target->Id)
				{
					S.TimeoutTeam = Side::None;
					S.TimeoutEventId = 0;
					if (S.Stop == StopReason::TeamTimeout)
					{
						S.Stop = S.RefTimeout ? StopReason::RefereeTimeout
							: (S.GoalRestartActive ? StopReason::Goal : StopReason::Infringement);
					}
				}
				if (static_cast<Period>(Target->A) == S.Per && S.TimeoutsUsed[SideIndex(Target->Team)] > 0) { --S.TimeoutsUsed[SideIndex(Target->Team)]; }
				break;
			case EventKind::PenaltyShotAwarded:
				if (S.Shot == ShotState::None || S.ShotEventId != Target->Id) { OutError = "that shot was taken - void its goal instead"; return false; }
				S.Shot = ShotState::None;
				S.ShotTeam = Side::None;
				if (!S.ShotAfterBuzzer) { S.Stop = StopReason::Infringement; }
				S.ShotAfterBuzzer = false;
				break;
			case EventKind::Note:
				break;
			default:
				OutError = "that entry cannot be voided";
				return false;
			}
			Target->Voided = true;
			// Copied out first: AddEvent can grow the log and move Target.
			const Event Voided = *Target;
			AddEvent(EventKind::EventVoided, Voided.Team, Voided.Cap, Voided.Id, 0, EventKindName(Voided.Kind));
			Raise(AlertKind::EventVoided, AlertLevel::Notice,
				std::string("VOIDED: ") + EventKindName(Voided.Kind) + " " + Who(Voided.Team, Voided.Cap), Voided.Team, Voided.Cap);
			if (Voided.Kind == EventKind::Goal
				&& (S.Per == Period::Final || S.Per == Period::OvertimeBreak || S.Per == Period::SuddenDeathBreak))
			{
				ReevaluateResult();
			}
			return true;
		}

		case CommandKind::EndPeriod:
		{
			if (!bPlay)
			{
				OutError = IsBreakPeriod(S.Per) ? "in a break, START begins the next period" : "no period is running";
				return false;
			}
			if (S.Shot != ShotState::None) { OutError = "finish the penalty shot first"; return false; }
			S.PeriodElapsedMs = std::max(S.PeriodElapsedMs, PeriodLengthMs(S.Per));
			EndCurrentPeriod(true);
			return true;
		}

		case CommandKind::SwapEnds:
		{
			if (S.Per == Period::Final) { OutError = "the match is over"; return false; }
			S.WhiteOnLeft = !S.WhiteOnLeft;
			AddEvent(EventKind::EndsSwapped, Side::None, 0, 0, 0, "");
			Raise(AlertKind::EndsSwapped, AlertLevel::Info, std::string(SideName(LeftSide())) + " now on the left");
			return true;
		}

		case CommandKind::Forfeit:
		{
			if (!bTeam) { OutError = "which team wins by forfeit?"; return false; }
			if (S.Per == Period::Final) { OutError = "the match is over"; return false; }
			if (!Cmd.Text.empty()) { AddEvent(EventKind::Note, Side::None, 0, 0, 0, std::string("forfeit: ") + Cmd.Text); }
			FinishMatch(ResultKind::Forfeit);
			S.Winner = Cmd.Team;
			if (!EventLog.empty()) { EventLog.back().Team = Cmd.Team; }
			return true;
		}

		case CommandKind::Abandon:
		{
			if (S.Per == Period::Final) { OutError = "the match is over"; return false; }
			if (!Cmd.Text.empty()) { AddEvent(EventKind::Note, Side::None, 0, 0, 0, std::string("abandoned: ") + Cmd.Text); }
			FinishMatch(ResultKind::Abandoned);
			return true;
		}

		case CommandKind::Note:
		{
			if (Cmd.Text.empty()) { OutError = "empty note"; return false; }
			AddEvent(EventKind::Note, Cmd.Team, Cmd.Cap, 0, 0, Cmd.Text);
			return true;
		}
		}
		OutError = "unknown command";
		return false;
	}

	std::string Match::DescribeCommand(const Command& Cmd) const
	{
		switch (Cmd.Kind)
		{
		case CommandKind::StartPlay:         return "START (buzzer)";
		case CommandKind::StopPlay:          return "STOP (buzzer)";
		case CommandKind::Goal:              return std::string(Cmd.A == static_cast<int>(GoalKind::PenaltyGoal) ? "PENALTY GOAL " : "GOAL ") + Who(Cmd.Team, Cmd.Cap);
		case CommandKind::Penalty:           return PenaltyLabel(static_cast<PenaltyType>(Cmd.A), Cmd.B) + " " + Who(Cmd.Team, Cmd.Cap);
		case CommandKind::PenaltyInBox:
		case CommandKind::ReleasePlayer:
		{
			const PenaltyEntry* Entry = FindPenalty(static_cast<int>(Cmd.A));
			const std::string Target = Entry ? Who(Entry->Team, Entry->Cap) : std::string("penalty");
			return (Cmd.Kind == CommandKind::PenaltyInBox ? "IN BOX " : "RELEASE ") + Target;
		}
		case CommandKind::TeamTimeout:       return std::string("TIME-OUT ") + SideName(Cmd.Team);
		case CommandKind::RefereeTimeout:    return "REFEREE TIME-OUT";
		case CommandKind::PenaltyShotAward:  return std::string("PENALTY SHOT to ") + SideName(Cmd.Team);
		case CommandKind::PenaltyShotStart:  return "START SHOT";
		case CommandKind::PenaltyShotResult: return Cmd.A != 0 ? "PENALTY SHOT GOAL" : "PENALTY SHOT DEFENDED";
		case CommandKind::AdjustClock:       return std::string("CLOCK ") + (Cmd.A >= 0 ? "+" : "-") + FormatClock(Cmd.A >= 0 ? Cmd.A : -Cmd.A, false);
		case CommandKind::SetCap:            return RefStrFormat("CAP -> #%d", Cmd.Cap);
		case CommandKind::VoidEvent:
		{
			const Event* Target = FindEvent(static_cast<int>(Cmd.A));
			return std::string("VOID ") + (Target ? EventKindName(Target->Kind) : "entry");
		}
		case CommandKind::EndPeriod:         return "END PERIOD";
		case CommandKind::SwapEnds:          return "SWAP ENDS";
		case CommandKind::Forfeit:           return std::string("FORFEIT - ") + SideName(Cmd.Team) + " wins";
		case CommandKind::Abandon:           return "ABANDON MATCH";
		case CommandKind::Note:              return "NOTE";
		}
		return "";
	}

	std::string Match::DescribeEvent(const Event& Entry) const
	{
		const std::string Player = Who(Entry.Team, Entry.Cap);
		std::string Out;
		switch (Entry.Kind)
		{
		case EventKind::PeriodStart:        Out = std::string("START ") + PeriodName(static_cast<Period>(Entry.A)); break;
		case EventKind::PeriodEnd:          Out = std::string("END ") + PeriodName(static_cast<Period>(Entry.A)) + (Entry.B ? " (ended by hand)" : ""); break;
		case EventKind::PlayStart:          Out = "PLAY"; break;
		case EventKind::PlayStop:           Out = std::string("STOP  ") + StopReasonName(static_cast<StopReason>(Entry.A)); break;
		case EventKind::Goal:
			Out = std::string(Entry.A == static_cast<int>(GoalKind::PenaltyGoal) ? "PENALTY GOAL  " : "GOAL  ") + Player;
			if (Entry.A == static_cast<int>(GoalKind::PenaltyShot)) { Out += "  penalty shot"; }
			if (Entry.A == static_cast<int>(GoalKind::PenaltyGoal) && Entry.B > 0) { Out += RefStrFormat("  (foul by #%lld)", RefLL(Entry.B)); }
			break;
		case EventKind::Penalty:
			Out = PenaltyLabel(static_cast<PenaltyType>(Entry.A), Entry.B) + "  " + Player;
			if (!Entry.Text.empty()) { Out += "  " + Entry.Text; }
			break;
		case EventKind::PenaltyServing:     Out = "IN BOX  " + Player; break;
		case EventKind::PenaltyComplete:    Out = "PENALTY SERVED  " + Player; break;
		case EventKind::PlayerReleased:     Out = "BACK IN  " + Player; break;
		case EventKind::TeamTimeout:        Out = std::string("TIME-OUT  ") + SideName(Entry.Team); break;
		case EventKind::TimeoutEnd:         Out = std::string("TIME-OUT END  ") + SideName(Entry.Team) + (Entry.A ? " (early)" : ""); break;
		case EventKind::RefereeTimeout:     Out = "REFEREE TIME-OUT"; break;
		case EventKind::PenaltyShotAwarded: Out = std::string("PENALTY SHOT to ") + SideName(Entry.Team) + (Entry.Cap > 0 ? RefStrFormat("  (foul by #%d)", Entry.Cap) : std::string()); break;
		case EventKind::PenaltyShotStarted: Out = "PENALTY SHOT START"; break;
		case EventKind::PenaltyShotResult:  Out = std::string("PENALTY SHOT ") + (Entry.A ? "GOAL" : "DEFENDED"); break;
		case EventKind::ClockAdjusted:      Out = std::string("CLOCK ") + (Entry.A >= 0 ? "+" : "-") + FormatClock(Entry.A >= 0 ? Entry.A : -Entry.A, false); break;
		case EventKind::EndsSwapped:        Out = Entry.A ? "ENDS CHANGED (half time)" : "ENDS SWAPPED"; break;
		case EventKind::CapChanged:         Out = RefStrFormat("CAP CORRECTED  #%lld -> #%d", RefLL(Entry.B), Entry.Cap); break;
		case EventKind::EventVoided:        Out = "VOIDED  " + Entry.Text + "  " + Player; break;
		case EventKind::MatchEnd:           Out = std::string("FINAL  ") + ResultName(static_cast<ResultKind>(Entry.A)); break;
		case EventKind::Note:               Out = "NOTE  " + Entry.Text; break;
		}
		return Out;
	}

	std::string Match::DescribeLastCommand() const
	{
		return Log.empty() ? std::string() : DescribeCommand(Log.back());
	}

	bool Match::Undo(Ms InNowMs)
	{
		if (Log.empty()) { return false; }
		const std::string Description = DescribeLastCommand();
		Match Rebuilt(Setup);
		Rebuilt.bMuted = true;
		for (size_t Index = 0; Index + 1 < Log.size(); ++Index)
		{
			Rebuilt.Apply(Log[Index]);
		}
		Rebuilt.AdvanceTo(std::max(InNowMs, NowMs));
		Rebuilt.bMuted = false;
		Rebuilt.Alerts.clear();
		*this = Rebuilt;
		Raise(AlertKind::Undone, AlertLevel::Notice, "UNDONE: " + Description);
		return true;
	}

	// =============================================================================================
	// Match - report, CSV, save format
	// =============================================================================================
	std::string Match::ReportText() const
	{
		std::string Out;
		Out += "UNDERWATER HOCKEY MATCH REPORT\n";
		if (!Setup.TournamentName.empty()) { Out += Setup.TournamentName + "\n"; }
		if (!Setup.Label.empty()) { Out += Setup.Label + "\n"; }
		Out += "Created: " + FormatUtc(Setup.CreatedUtcMs) + "\n";
		Out += "Rules: " + Setup.MatchRules.Name
			+ RefStrFormat(" - 2 x %s, half time %s, %s", FormatClock(Setup.MatchRules.HalfMs, false).c_str(),
				FormatClock(Setup.MatchRules.HalfTimeMs, false).c_str(), ClockPolicyName(Setup.MatchRules.Clock))
			+ (Setup.NeedsWinner ? ", knockout" : "") + "\n\n";

		Out += "WHITE: " + Setup.WhiteName + "\n";
		Out += "BLACK: " + Setup.BlackName + "\n";
		Out += RefStrFormat("SCORE: %s %d : %d %s", Setup.WhiteName.c_str(), S.Score[0], S.Score[1], Setup.BlackName.c_str());
		if (S.Per == Period::Final)
		{
			Out += std::string("  (") + ResultName(S.Result) + ")";
			if (S.Winner != Side::None) { Out += "  winner: " + TeamName(S.Winner); }
		}
		else
		{
			Out += std::string("  (in progress, ") + PeriodName(S.Per) + ")";
		}
		Out += "\n";

		const Period PlayPeriods[] = { Period::FirstHalf, Period::SecondHalf, Period::OvertimeFirst, Period::OvertimeSecond, Period::SuddenDeath };
		std::string ByPeriod;
		for (const Period Per : PlayPeriods)
		{
			bool bPlayed = false;
			for (const Event& Entry : EventLog)
			{
				if (Entry.Kind == EventKind::PeriodStart && static_cast<Period>(Entry.A) == Per) { bPlayed = true; break; }
			}
			if (!bPlayed) { continue; }
			int White = 0;
			int Black = 0;
			PeriodScore(Per, White, Black);
			ByPeriod += RefStrFormat("%s%s %d-%d", ByPeriod.empty() ? "" : " | ", PeriodShort(Per), White, Black);
		}
		if (!ByPeriod.empty()) { Out += "By period: " + ByPeriod + "\n"; }

		auto Line = [](const Event& Entry)
		{
			return RefStrFormat("  %-3s %s  %-5s #%-3s", PeriodShort(Entry.Per), FormatMmSs(Entry.GameMs).c_str(), SideName(Entry.Team),
				Entry.Cap > 0 ? RefStrFormat("%d", Entry.Cap).c_str() : "-");
		};

		Out += "\nGOALS\n";
		int Count = 0;
		for (const Event& Entry : EventLog)
		{
			if (Entry.Kind != EventKind::Goal) { continue; }
			++Count;
			Out += Line(Entry);
			if (!Entry.Text.empty()) { Out += "  " + Entry.Text; }
			if (Entry.Voided) { Out += "  [VOIDED]"; }
			Out += "\n";
		}
		if (Count == 0) { Out += "  none\n"; }

		Out += "\nSANCTIONS\n";
		Count = 0;
		for (const PenaltyEntry& Pen : PenaltyBox)
		{
			const Event* Source = FindEvent(Pen.EventId);
			if (!Source) { continue; }
			++Count;
			Out += Line(*Source) + "  " + PenaltyLabel(Pen.Type, Pen.DurationMs);
			if (!Pen.Infringement.empty()) { Out += "  " + Pen.Infringement; }
			Out += std::string("  ") + PenaltyStateName(Pen.State);
			if (Pen.Type == PenaltyType::Timed && Pen.State != PenaltyState::Voided) { Out += "  served " + FormatMmSs(Pen.ServedMs); }
			Out += "\n";
		}
		if (Count == 0) { Out += "  none\n"; }

		Out += "\nTIME-OUTS AND PENALTY SHOTS\n";
		Count = 0;
		for (const Event& Entry : EventLog)
		{
			if (Entry.Kind == EventKind::TeamTimeout)
			{
				++Count;
				Out += Line(Entry) + "  team time-out" + (Entry.Voided ? "  [VOIDED]" : "") + "\n";
			}
			else if (Entry.Kind == EventKind::RefereeTimeout)
			{
				++Count;
				Out += RefStrFormat("  %-3s %s  referee time-out %s\n", PeriodShort(Entry.Per), FormatMmSs(Entry.GameMs).c_str(), Entry.Text.c_str());
			}
			else if (Entry.Kind == EventKind::PenaltyShotAwarded)
			{
				++Count;
				Out += Line(Entry) + "  penalty shot awarded" + (Entry.Text.empty() ? "" : "  " + Entry.Text) + (Entry.Voided ? "  [VOIDED]" : "") + "\n";
			}
			else if (Entry.Kind == EventKind::PenaltyShotResult)
			{
				++Count;
				Out += Line(Entry) + "  penalty shot " + Entry.Text + "\n";
			}
		}
		if (Count == 0) { Out += "  none\n"; }

		std::string Notes;
		for (const Event& Entry : EventLog)
		{
			if (Entry.Kind == EventKind::Note && !Entry.Voided) { Notes += RefStrFormat("  %-3s %s  ", PeriodShort(Entry.Per), FormatMmSs(Entry.GameMs).c_str()) + Entry.Text + "\n"; }
			if (Entry.Kind == EventKind::ClockAdjusted) { Notes += RefStrFormat("  %-3s %s  clock adjusted %s%s\n", PeriodShort(Entry.Per), FormatMmSs(Entry.GameMs).c_str(), Entry.A >= 0 ? "+" : "-", FormatClock(Entry.A >= 0 ? Entry.A : -Entry.A, false).c_str()); }
		}
		if (!Notes.empty()) { Out += "\nNOTES\n" + Notes; }

		Out += "\nOFFICIALS\n";
		Out += "  Chief referee: " + (Setup.ChiefReferee.empty() ? std::string("-") : Setup.ChiefReferee) + "\n";
		Out += "  Water referees: " + (Setup.WaterReferees.empty() ? std::string("-") : Setup.WaterReferees) + "\n";
		Out += "  Timekeeper: " + (Setup.Timekeeper.empty() ? std::string("-") : Setup.Timekeeper) + "\n";
		Out += "\nSIGNATURES\n  Chief referee ____________   White captain ____________   Black captain ____________\n";
		return Out;
	}

	std::string Match::ReportCsv() const
	{
		std::string Out = "id,period,game_time,wall_s,kind,team,cap,detail,voided\n";
		for (const Event& Entry : EventLog)
		{
			std::string Detail = Entry.Text;
			if (Entry.Kind == EventKind::Penalty)
			{
				Detail = PenaltyLabel(static_cast<PenaltyType>(Entry.A), Entry.B) + (Entry.Text.empty() ? "" : " " + Entry.Text);
			}
			for (char& Ch : Detail) { if (Ch == ',' || Ch == '\n' || Ch == '"') { Ch = ' '; } }
			Out += RefStrFormat("%d,%s,%s,%lld,%s,%s,%d,", Entry.Id, PeriodShort(Entry.Per), FormatMmSs(Entry.GameMs).c_str(),
				RefLL(Entry.AtMs / 1000), EventKindName(Entry.Kind), SideName(Entry.Team), Entry.Cap);
			Out += Detail + (Entry.Voided ? ",1\n" : ",0\n");
		}
		return Out;
	}

	std::string Match::Serialize() const
	{
		std::string Out = "UWHREF-MATCH 1\n";
		Out += "setup id " + RefQuote(Setup.Id) + " label " + RefQuote(Setup.Label) + " tournament " + RefQuote(Setup.TournamentName)
			+ " fixture " + RefQuote(Setup.FixtureId) + " white " + RefQuote(Setup.WhiteName) + " black " + RefQuote(Setup.BlackName)
			+ RefStrFormat(" knockout %d whiteleft %d created %lld", Setup.NeedsWinner ? 1 : 0, Setup.WhiteStartsLeft ? 1 : 0, RefLL(Setup.CreatedUtcMs))
			+ " chief " + RefQuote(Setup.ChiefReferee) + " water " + RefQuote(Setup.WaterReferees) + " timekeeper " + RefQuote(Setup.Timekeeper) + "\n";
		Out += RefRulesLine(Setup.MatchRules) + "\n";
		for (const Command& Cmd : Log)
		{
			Out += RefStrFormat("cmd %lld %s %s %d %lld %lld ", RefLL(Cmd.AtMs), CommandKindName(Cmd.Kind), RefSideCode(Cmd.Team), Cmd.Cap, RefLL(Cmd.A), RefLL(Cmd.B));
			Out += RefQuote(Cmd.Text) + "\n";
		}
		return Out;
	}

	bool Match::Deserialize(const std::string& Text, Match& Out, std::string* OutError)
	{
		const std::vector<std::string> Lines = RefSplitLines(Text);
		if (Lines.empty() || Lines[0].rfind("UWHREF-MATCH", 0) != 0)
		{
			if (OutError) { *OutError = "not a Ref Desk match file"; }
			return false;
		}
		MatchSetup Loaded;
		std::vector<Command> Replay;
		for (size_t LineIndex = 1; LineIndex < Lines.size(); ++LineIndex)
		{
			const std::vector<std::string> Tokens = RefTokenize(Lines[LineIndex]);
			if (Tokens.empty()) { continue; }
			if (Tokens[0] == "setup")
			{
				const RefKeyValues KV(Tokens, 1);
				KV.Get("id", Loaded.Id);
				KV.Get("label", Loaded.Label);
				KV.Get("tournament", Loaded.TournamentName);
				KV.Get("fixture", Loaded.FixtureId);
				if (!Loaded.Id.empty() && !IsValidId(Loaded.Id))
				{
					if (OutError) { *OutError = "invalid match id"; }
					return false;
				}
				if (!Loaded.FixtureId.empty() && !IsValidId(Loaded.FixtureId))
				{
					if (OutError) { *OutError = "invalid fixture id"; }
					return false;
				}
				KV.Get("white", Loaded.WhiteName);
				KV.Get("black", Loaded.BlackName);
				KV.Get("knockout", Loaded.NeedsWinner);
				KV.Get("whiteleft", Loaded.WhiteStartsLeft);
				KV.Get("created", Loaded.CreatedUtcMs);
				KV.Get("chief", Loaded.ChiefReferee);
				KV.Get("water", Loaded.WaterReferees);
				KV.Get("timekeeper", Loaded.Timekeeper);
			}
			else if (Tokens[0] == "rules")
			{
				RefReadRules(RefKeyValues(Tokens, 1), Loaded.MatchRules);
			}
			else if (Tokens[0] == "cmd" && Tokens.size() >= 7)
			{
				Command Cmd;
				Cmd.AtMs = RefToLL(Tokens[1]);
				if (!ParseCommandKind(Tokens[2], Cmd.Kind))
				{
					if (OutError) { *OutError = "unknown command '" + Tokens[2] + "'"; }
					return false;
				}
				Cmd.Team = RefParseSide(Tokens[3]);
				Cmd.Cap = static_cast<int>(RefToLL(Tokens[4]));
				Cmd.A = RefToLL(Tokens[5]);
				Cmd.B = RefToLL(Tokens[6]);
				if (Tokens.size() >= 8) { Cmd.Text = Tokens[7]; }
				Replay.push_back(Cmd);
			}
		}

		Match Rebuilt(Loaded);
		Rebuilt.bMuted = true;
		for (const Command& Cmd : Replay)
		{
			std::string Error;
			if (!Rebuilt.Apply(Cmd, &Error))
			{
				if (OutError) { *OutError = "replay rejected '" + std::string(CommandKindName(Cmd.Kind)) + "': " + Error; }
				return false;
			}
		}
		Rebuilt.bMuted = false;
		Rebuilt.Alerts.clear();
		Out = Rebuilt;
		return true;
	}

	// =============================================================================================
	// Tournament
	// =============================================================================================
	std::string TeamEntry::PlayerName(int Cap) const
	{
		for (const RosterEntry& Entry : Roster) { if (Entry.Cap == Cap) { return Entry.Name; } }
		return std::string();
	}

	TeamEntry* Tournament::FindTeam(const std::string& TeamName)
	{
		for (TeamEntry& Entry : Teams) { if (Entry.Name == TeamName) { return &Entry; } }
		return nullptr;
	}

	const TeamEntry* Tournament::FindTeam(const std::string& TeamName) const
	{
		for (const TeamEntry& Entry : Teams) { if (Entry.Name == TeamName) { return &Entry; } }
		return nullptr;
	}

	Fixture* Tournament::FindFixture(const std::string& FixtureId)
	{
		if (FixtureId.empty()) { return nullptr; }
		for (Fixture& Entry : Fixtures) { if (Entry.Id == FixtureId) { return &Entry; } }
		return nullptr;
	}

	bool Tournament::RenameTeam(const std::string& OldName, const std::string& NewName)
	{
		if (NewName.empty() || OldName == NewName || FindTeam(NewName)) { return false; }
		TeamEntry* Entry = FindTeam(OldName);
		if (!Entry) { return false; }
		Entry->Name = NewName;
		for (Fixture& Game : Fixtures)
		{
			if (Game.White == OldName) { Game.White = NewName; }
			if (Game.Black == OldName) { Game.Black = NewName; }
		}
		return true;
	}

	void Tournament::RecordResult(const Match& Played)
	{
		Fixture* Game = FindFixture(Played.GetSetup().FixtureId);
		if (!Game) { return; }
		Game->MatchId = Played.GetSetup().Id;
		Game->ScoreWhite = Played.State().Score[0];
		Game->ScoreBlack = Played.State().Score[1];
		if (Played.IsFinal())
		{
			Game->Status = FixtureStatus::Final;
			Game->Result = Played.State().Result;
			Game->Winner = Played.State().Winner;
		}
		else
		{
			Game->Status = FixtureStatus::Live;
		}
	}

	std::vector<StandingRow> Tournament::Standings() const
	{
		std::vector<StandingRow> Rows;
		auto RowFor = [&Rows](const std::string& TeamName) -> StandingRow&
		{
			for (StandingRow& Row : Rows) { if (Row.Team == TeamName) { return Row; } }
			StandingRow NewRow;
			NewRow.Team = TeamName;
			Rows.push_back(NewRow);
			return Rows.back();
		};
		for (const TeamEntry& Entry : Teams) { RowFor(Entry.Name); }

		for (const Fixture& Game : Fixtures)
		{
			if (Game.Status != FixtureStatus::Final || Game.Result == ResultKind::Abandoned) { continue; }
			// Only games between registered teams count: a quick match between plain WHITE and BLACK
			// caps is filed (it has a report) but is not a tournament result.
			if (!FindTeam(Game.White) || !FindTeam(Game.Black)) { continue; }
			// RowFor can grow the vector, so both rows exist before either reference is taken.
			RowFor(Game.White);
			RowFor(Game.Black);
			StandingRow& WhiteRow = RowFor(Game.White);
			StandingRow& Black = RowFor(Game.Black);
			++WhiteRow.Played;
			++Black.Played;
			WhiteRow.GoalsFor += Game.ScoreWhite;
			WhiteRow.GoalsAgainst += Game.ScoreBlack;
			Black.GoalsFor += Game.ScoreBlack;
			Black.GoalsAgainst += Game.ScoreWhite;
			if (Game.Winner == Side::White)
			{
				++WhiteRow.Won; ++Black.Lost;
				WhiteRow.Points += DefaultRules.PointsWin;
				Black.Points += DefaultRules.PointsLoss;
			}
			else if (Game.Winner == Side::Black)
			{
				++Black.Won; ++WhiteRow.Lost;
				Black.Points += DefaultRules.PointsWin;
				WhiteRow.Points += DefaultRules.PointsLoss;
			}
			else
			{
				++WhiteRow.Drawn; ++Black.Drawn;
				WhiteRow.Points += DefaultRules.PointsDraw;
				Black.Points += DefaultRules.PointsDraw;
			}
		}

		std::stable_sort(Rows.begin(), Rows.end(), [](const StandingRow& Lhs, const StandingRow& Rhs)
		{
			if (Lhs.Points != Rhs.Points) { return Lhs.Points > Rhs.Points; }
			if (Lhs.GoalDifference() != Rhs.GoalDifference()) { return Lhs.GoalDifference() > Rhs.GoalDifference(); }
			if (Lhs.GoalsFor != Rhs.GoalsFor) { return Lhs.GoalsFor > Rhs.GoalsFor; }
			return Lhs.Team < Rhs.Team;
		});
		return Rows;
	}

	std::string Tournament::Serialize() const
	{
		std::string Out = "UWHREF-TOURNAMENT 1\n";
		Out += "name " + RefQuote(Name) + "\n";
		Out += RefStrFormat("settings haptics %d flash %d current ", HapticsEnabled ? 1 : 0, FlashEnabled ? 1 : 0) + RefQuote(CurrentMatchId) + "\n";
		Out += RefRulesLine(DefaultRules) + "\n";
		for (const TeamEntry& Entry : Teams)
		{
			Out += "team " + RefQuote(Entry.Name) + "\n";
			for (const RosterEntry& Player : Entry.Roster)
			{
				Out += "roster " + RefQuote(Entry.Name) + RefStrFormat(" %d ", Player.Cap) + RefQuote(Player.Name) + "\n";
			}
		}
		for (const Fixture& Game : Fixtures)
		{
			Out += "fixture id " + RefQuote(Game.Id) + " label " + RefQuote(Game.Label) + " white " + RefQuote(Game.White)
				+ " black " + RefQuote(Game.Black) + " time " + RefQuote(Game.Time)
				+ RefStrFormat(" knockout %d status %d sw %d sb %d result %d winner %d match ", Game.Knockout ? 1 : 0,
					static_cast<int>(Game.Status), Game.ScoreWhite, Game.ScoreBlack, static_cast<int>(Game.Result), static_cast<int>(Game.Winner))
				+ RefQuote(Game.MatchId) + "\n";
		}
		return Out;
	}

	bool Tournament::Deserialize(const std::string& Text, Tournament& Out, std::string* OutError)
	{
		const std::vector<std::string> Lines = RefSplitLines(Text);
		if (Lines.empty() || Lines[0].rfind("UWHREF-TOURNAMENT", 0) != 0)
		{
			if (OutError) { *OutError = "not a Ref Desk tournament file"; }
			return false;
		}
		Tournament Loaded;
		for (size_t LineIndex = 1; LineIndex < Lines.size(); ++LineIndex)
		{
			const std::vector<std::string> Tokens = RefTokenize(Lines[LineIndex]);
			if (Tokens.empty()) { continue; }
			if (Tokens[0] == "name" && Tokens.size() >= 2)
			{
				Loaded.Name = Tokens[1];
			}
			else if (Tokens[0] == "settings")
			{
				const RefKeyValues KV(Tokens, 1);
				KV.Get("haptics", Loaded.HapticsEnabled);
				KV.Get("flash", Loaded.FlashEnabled);
				KV.Get("current", Loaded.CurrentMatchId);
				if (!Loaded.CurrentMatchId.empty() && !IsValidId(Loaded.CurrentMatchId))
				{
					if (OutError) { *OutError = "invalid current match id"; }
					return false;
				}
			}
			else if (Tokens[0] == "rules")
			{
				RefReadRules(RefKeyValues(Tokens, 1), Loaded.DefaultRules);
			}
			else if (Tokens[0] == "team" && Tokens.size() >= 2)
			{
				if (!Loaded.FindTeam(Tokens[1]))
				{
					TeamEntry Entry;
					Entry.Name = Tokens[1];
					Loaded.Teams.push_back(Entry);
				}
			}
			else if (Tokens[0] == "roster" && Tokens.size() >= 4)
			{
				if (TeamEntry* Entry = Loaded.FindTeam(Tokens[1]))
				{
					RosterEntry Player;
					Player.Cap = static_cast<int>(RefToLL(Tokens[2]));
					Player.Name = Tokens[3];
					Entry->Roster.push_back(Player);
				}
			}
			else if (Tokens[0] == "fixture")
			{
				const RefKeyValues KV(Tokens, 1);
				Fixture Game;
				KV.Get("id", Game.Id);
				KV.Get("label", Game.Label);
				KV.Get("white", Game.White);
				KV.Get("black", Game.Black);
				KV.Get("time", Game.Time);
				KV.Get("knockout", Game.Knockout);
				int Status = 0;
				int Result = 0;
				int Winner = static_cast<int>(Side::None);
				KV.Get("status", Status);
				KV.Get("sw", Game.ScoreWhite);
				KV.Get("sb", Game.ScoreBlack);
				KV.Get("result", Result);
				KV.Get("winner", Winner);
				KV.Get("match", Game.MatchId);
				if (!Game.Id.empty() && !IsValidId(Game.Id))
				{
					if (OutError) { *OutError = "invalid fixture id"; }
					return false;
				}
				if (!Game.MatchId.empty() && !IsValidId(Game.MatchId))
				{
					if (OutError) { *OutError = "invalid match id"; }
					return false;
				}
				Game.Status = static_cast<FixtureStatus>(std::max(0, std::min(2, Status)));
				Game.Result = static_cast<ResultKind>(std::max(0, std::min(6, Result)));
				Game.Winner = static_cast<Side>(std::max(0, std::min(2, Winner)));
				Loaded.Fixtures.push_back(Game);
			}
		}
		Out = Loaded;
		return true;
	}

	bool IsValidId(const std::string& Id)
	{
		if (Id.empty() || Id.size() > 64) { return false; }
		for (const char Ch : Id)
		{
			const unsigned char U = static_cast<unsigned char>(Ch);
			const bool bOk = (U >= 'A' && U <= 'Z')
				|| (U >= 'a' && U <= 'z')
				|| (U >= '0' && U <= '9')
				|| U == '_' || U == '-';
			if (!bOk) { return false; }
		}
		return true;
	}
}
