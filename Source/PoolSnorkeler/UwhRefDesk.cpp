// PoolSnorkeler - Ref Desk app model. See UwhRefDesk.h and docs/tournament_manager.md.
#include "UwhRefDesk.h"
#include "PoolSnorkeler.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

using UwhRefDeskText::ToF;
using UwhRefDeskText::ToStd;

namespace
{
	// Banner / flash palette. Colour follows the KIND of event, not the team: a black-cap flash on a
	// dark deck screen would be invisible, and "green = goal, red = period over" reads at a glance.
	const FLinearColor RefDeskInfoColor(0.70f, 0.80f, 0.92f, 1.f);
	const FLinearColor RefDeskGoalColor(0.25f, 1.f, 0.45f, 1.f);
	const FLinearColor RefDeskWarnColor(1.f, 0.72f, 0.12f, 1.f);
	const FLinearColor RefDeskEndColor(1.f, 0.24f, 0.20f, 1.f);
	const FLinearColor RefDeskReturnColor(0.25f, 0.95f, 1.f, 1.f);
	const FLinearColor RefDeskTimeoutColor(0.72f, 0.50f, 1.f, 1.f);

	const TCHAR* const RefDeskInfringements[] =
	{
		TEXT("Obstruction"), TEXT("Free hand"), TEXT("Stick on player"), TEXT("Barging"),
		TEXT("Holding"), TEXT("Unsporting"), TEXT("Illegal sub"), TEXT("Delay of game"),
		TEXT("Dangerous play"), TEXT("Off the wall"),
	};

	FString RefDeskClock(int64 Value, bool bTenths = false)
	{
		return ToF(UwhRef::FormatClock(Value, bTenths));
	}
}

FUwhRefDesk::FUwhRefDesk()
{
}

int32 FUwhRefDesk::InfringementCount()
{
	return static_cast<int32>(UE_ARRAY_COUNT(RefDeskInfringements));
}

FString FUwhRefDesk::InfringementName(int32 Index)
{
	return (Index >= 0 && Index < InfringementCount()) ? FString(RefDeskInfringements[Index]) : FString();
}

// =================================================================================================
// Clock, lifecycle, persistence
// =================================================================================================
int64 FUwhRefDesk::NowUtcMs()
{
	const FTimespan SinceEpoch = FDateTime::UtcNow() - FDateTime(1970, 1, 1);
	const int64 WallMs = static_cast<int64>(SinceEpoch.GetTotalMilliseconds());
	// A clock correction mid-match must never run the game clock backwards.
	LastUtcMs = FMath::Max(LastUtcMs, WallMs);
	return LastUtcMs;
}

double FUwhRefDesk::RealSeconds()
{
	return FPlatformTime::Seconds();
}

int64 FUwhRefDesk::MatchNowMs()
{
	return NowUtcMs() - Game.GetSetup().CreatedUtcMs;
}

void FUwhRefDesk::Init()
{
	// On iOS the project's Saved directory is inside the app's Documents folder, which
	// bSupportsFilesApp exposes in the Files app - that is how a report gets off the phone.
	SaveDir = FPaths::ProjectSavedDir() / TEXT("RefDesk");
	IFileManager::Get().MakeDirectory(*(SaveDir / TEXT("matches")), true);
	IFileManager::Get().MakeDirectory(*(SaveDir / TEXT("reports")), true);
	LastTickUtcMs = NowUtcMs();

	const FString TourneyPath = SaveDir / TEXT("tournament.uwhref");
	FString Text;
	if (FFileHelper::LoadFileToString(Text, *TourneyPath))
	{
		std::string Error;
		UwhRef::Tournament Loaded;
		if (UwhRef::Tournament::Deserialize(ToStd(Text), Loaded, &Error))
		{
			Tourney = Loaded;
		}
		else
		{
			// Set the unreadable file aside before anything saves over it: the desk starts on an empty
			// tournament and Shutdown / SaveMatch write tournament.uwhref unconditionally, which used to
			// wipe every team, fixture and result in it for good.
			const FString AsidePath = TourneyPath + TEXT(".unreadable-") + FDateTime::UtcNow().ToString();
			const bool bMoved = IFileManager::Get().Move(*AsidePath, *TourneyPath);
			UE_LOG(LogSnorkeler, Warning, TEXT("[RefDesk] could not read %s: %s - %s %s"), *TourneyPath, *ToF(Error),
				bMoved ? TEXT("kept it as") : TEXT("could not move it to"), *AsidePath);
			// If it could not be moved, the original is still the only copy: leave it untouched for this session.
			bTournamentSaveBlocked = !bMoved;
			ShowBanner(bMoved
				? TEXT("COULD NOT READ the tournament file - it was kept aside, starting a new one")
				: TEXT("COULD NOT READ the tournament file - it is left as it was and nothing will be saved over it"),
				RefDeskWarnColor, 8.f, true);
		}
	}
	else
	{
		SaveTournament();
	}

	if (!Tourney.CurrentMatchId.empty())
	{
		UwhRef::Match Loaded;
		if (LoadMatchFile(ToF(Tourney.CurrentMatchId), Loaded))
		{
			Game = Loaded;
			bHasMatch = true;
			bMatchFiled = false;
			// The real match went on while the app was closed, so the clock catches up to the wall
			// clock - silently, because the state it lands in already says what happened.
			Game.CatchUpSilently(MatchNowMs());
			Screen = EUwhDeskScreen::Live;
			ShowBanner(TEXT("RESUMED - the clock caught up with the time the app was closed"), RefDeskWarnColor, 6.f);
			QueueHaptics({ { EUwhDeskHaptic::Warning, 0.f } });
			UE_LOG(LogSnorkeler, Log, TEXT("[RefDesk] resumed match %s (%s)"), *ToF(Tourney.CurrentMatchId), *ToF(Game.StatusLine()));
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[RefDesk] match %s in progress but its file is missing"), *ToF(Tourney.CurrentMatchId));
			Tourney.CurrentMatchId.clear();
			SaveTournament();
		}
	}
}

void FUwhRefDesk::Shutdown()
{
	if (bHasMatch) { SaveMatch(); }
	SaveTournament();
}

void FUwhRefDesk::Tick()
{
	// The gap is measured on the wall clock: FPlatformTime (mach time on iOS) stops while the phone
	// sleeps, so it would under-report exactly the absences this is about.
	const int64 NowUtc = NowUtcMs();
	const double Gap = LastTickUtcMs > 0 ? static_cast<double>(NowUtc - LastTickUtcMs) / 1000.0 : 0.0;
	LastTickUtcMs = NowUtc;
	if (!bHasMatch) { return; }

	if (Gap > 5.0)
	{
		// The app was in the background (or the phone was locked): catch up without replaying
		// every buzz that was missed, then say so once.
		Game.CatchUpSilently(MatchNowMs());
		Game.TakeAlerts();
		if (!Game.IsFinal())
		{
			ShowBanner(FString::Printf(TEXT("CAUGHT UP %s - the app was paused"), *RefDeskClock(static_cast<int64>(Gap * 1000.0))), RefDeskWarnColor, 6.f);
			QueueHaptics({ { EUwhDeskHaptic::Warning, 0.f } });
		}
	}
	Game.AdvanceTo(MatchNowMs());
	DrainAlerts();

	if (Game.IsFinal() && !bMatchFiled) { FileFinishedMatch(); }
	if (!Game.IsFinal()) { bMatchFiled = false; }
}

FString FUwhRefDesk::MatchFilePath(const FString& MatchId) const
{
	if (!UwhRef::IsValidId(ToStd(MatchId))) { return FString(); }
	return SaveDir / TEXT("matches") / (MatchId + TEXT(".uwhref"));
}

FString FUwhRefDesk::ReportFilePath(const FString& MatchId, const TCHAR* Extension) const
{
	if (!UwhRef::IsValidId(ToStd(MatchId))) { return FString(); }
	return SaveDir / TEXT("reports") / (MatchId + Extension);
}

bool FUwhRefDesk::SaveTournament()
{
	const FString Path = SaveDir / TEXT("tournament.uwhref");
	if (bTournamentSaveBlocked)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[RefDesk] not saving %s: it could not be read and could not be kept aside"), *Path);
		ShowBanner(TEXT("TOURNAMENT NOT SAVED - its file could not be read; keep a paper sheet"), RefDeskEndColor, 6.f, true);
		return false;
	}
	if (!FFileHelper::SaveStringToFile(ToF(Tourney.Serialize()), *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[RefDesk] could not write %s"), *Path);
		ShowBanner(TEXT("COULD NOT SAVE the tournament file - keep a paper sheet"), RefDeskEndColor, 6.f, true);
		return false;
	}
	return true;
}

void FUwhRefDesk::SaveMatch()
{
	if (!bHasMatch) { return; }
	const FString Path = MatchFilePath(ToF(Game.GetSetup().Id));
	if (Path.IsEmpty() || !FFileHelper::SaveStringToFile(ToF(Game.Serialize()), *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[RefDesk] could not write %s"), *Path);
		ShowBanner(TEXT("COULD NOT SAVE the match file - keep a paper sheet"), RefDeskEndColor, 6.f, true);
	}
	Tourney.RecordResult(Game);
	SaveTournament();
}

bool FUwhRefDesk::LoadMatchFile(const FString& MatchId, UwhRef::Match& Out) const
{
	FString Text;
	const FString Path = MatchFilePath(MatchId);
	if (Path.IsEmpty() || !FFileHelper::LoadFileToString(Text, *Path)) { return false; }
	std::string Error;
	if (!UwhRef::Match::Deserialize(ToStd(Text), Out, &Error))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[RefDesk] could not replay match %s: %s"), *MatchId, *ToF(Error));
		return false;
	}
	return true;
}

void FUwhRefDesk::FileFinishedMatch()
{
	bMatchFiled = true;
	SaveMatch();
	const FString Id = ToF(Game.GetSetup().Id);
	const FString TxtPath = ReportFilePath(Id, TEXT(".txt"));
	const FString CsvPath = ReportFilePath(Id, TEXT(".csv"));
	if (!TxtPath.IsEmpty())
	{
		FFileHelper::SaveStringToFile(ToF(Game.ReportText()), *TxtPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
	if (!CsvPath.IsEmpty())
	{
		FFileHelper::SaveStringToFile(ToF(Game.ReportCsv()), *CsvPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[RefDesk] match %s final: %s"), *Id, *ToF(Game.StatusLine()));
}

FString FUwhRefDesk::NewId(const TCHAR* Prefix)
{
	IdCounter = (IdCounter + 1) % 100;
	return FString::Printf(TEXT("%s%lld%02d"), Prefix, static_cast<long long>(NowUtcMs()), IdCounter);
}

FString FUwhRefDesk::TeamLabel(UwhRef::Side Team) const
{
	if (bHasMatch) { return ToF(Game.TeamName(Team)); }
	return ToF(UwhRef::SideName(Team));
}

// =================================================================================================
// Feedback
// =================================================================================================
void FUwhRefDesk::ShowBanner(const FString& Text, const FLinearColor& Color, float Seconds, bool bCritical)
{
	// A critical banner is not knocked off the screen by the next routine one.
	if (Banner.bCritical && !bCritical && Banner.IsActive(RealSeconds())) { return; }
	Banner.Text = Text;
	Banner.Color = Color;
	Banner.StartSeconds = RealSeconds();
	Banner.DurationSeconds = Seconds;
	Banner.bCritical = bCritical;
}

void FUwhRefDesk::QueueHaptics(const TArray<FUwhDeskHapticPulse>& Pattern)
{
	if (!Tourney.HapticsEnabled) { return; }
	PendingHaptics.Append(Pattern);
}

void FUwhRefDesk::Flash(const FLinearColor& Color, float Seconds)
{
	if (!Tourney.FlashEnabled) { return; }
	FlashColor = Color;
	FlashStart = RealSeconds();
	FlashSeconds = Seconds;
}

TArray<FUwhDeskHapticPulse> FUwhRefDesk::TakeHaptics()
{
	TArray<FUwhDeskHapticPulse> Out = MoveTemp(PendingHaptics);
	PendingHaptics.Reset();
	return Out;
}

void FUwhRefDesk::TapFeedback()
{
	QueueHaptics({ { EUwhDeskHaptic::Selection, 0.f } });
}

void FUwhRefDesk::DrainAlerts()
{
	if (!bHasMatch) { return; }
	for (const UwhRef::Alert& Each : Game.TakeAlerts())
	{
		OnAlert(Each);
	}
}

// The feedback vocabulary (docs/tournament_manager.md "Feedback"): every alert the engine raises
// maps to one haptic pattern, one banner colour and, for the ones that change what the deck must
// do next, a full-screen flash. Patterns are spaced ~150-200 ms apart so each pulse is felt on its
// own through a pocket or a wet hand.
void FUwhRefDesk::OnAlert(const UwhRef::Alert& Alert)
{
	using UwhRef::AlertKind;
	const FString Text = ToF(Alert.Text);
	const EUwhDeskHaptic Heavy = EUwhDeskHaptic::Heavy;

	switch (Alert.Kind)
	{
	case AlertKind::CountdownTick:
		// The clock itself shows the number; the deck feels the last seconds tick away.
		QueueHaptics({ { Alert.Value <= 3 ? EUwhDeskHaptic::Medium : EUwhDeskHaptic::Light, 0.f } });
		return;

	case AlertKind::PlayResumed:
	case AlertKind::PlayStopped:
	case AlertKind::PenaltyServing:
	case AlertKind::PlayerReleased:
	case AlertKind::PenaltyShotPossession:
		QueueHaptics({ { EUwhDeskHaptic::Light, 0.f } });
		ShowBanner(Text, RefDeskInfoColor, 2.5f);
		return;

	case AlertKind::GoalScored:
		QueueHaptics({ { EUwhDeskHaptic::Success, 0.f }, { Heavy, 0.2f } });
		Flash(RefDeskGoalColor, 0.8f);
		ShowBanner(Text, RefDeskGoalColor, 5.f);
		return;

	case AlertKind::PenaltyAwarded:
		QueueHaptics({ { EUwhDeskHaptic::Warning, 0.f } });
		Flash(RefDeskWarnColor, 0.5f);
		ShowBanner(Text, RefDeskWarnColor, 5.f);
		return;

	case AlertKind::PenaltyReturnSoon:
		QueueHaptics({ { EUwhDeskHaptic::Medium, 0.f }, { EUwhDeskHaptic::Medium, 0.18f } });
		ShowBanner(Text, RefDeskReturnColor, 5.f);
		return;

	case AlertKind::PenaltyComplete:
		QueueHaptics({ { EUwhDeskHaptic::Success, 0.f }, { Heavy, 0.2f }, { Heavy, 0.4f } });
		Flash(RefDeskReturnColor, 1.2f);
		ShowBanner(Text + TEXT(" - tap the entry once they are back in"), RefDeskReturnColor, 8.f, true);
		return;

	case AlertKind::OneMinute:
		QueueHaptics({ { Heavy, 0.f }, { Heavy, 0.2f } });
		Flash(RefDeskWarnColor, 0.8f);
		ShowBanner(Text, RefDeskWarnColor, 5.f);
		return;

	case AlertKind::StopTimeWindow:
	case AlertKind::GoalRestartDue:
	case AlertKind::TimeoutWarning:
		QueueHaptics({ { EUwhDeskHaptic::Warning, 0.f }, { EUwhDeskHaptic::Medium, 0.2f } });
		ShowBanner(Text, Alert.Kind == AlertKind::TimeoutWarning ? RefDeskTimeoutColor : RefDeskWarnColor, 5.f);
		return;

	case AlertKind::PeriodStarted:
		QueueHaptics({ { Heavy, 0.f } });
		Flash(RefDeskGoalColor, 0.4f);
		ShowBanner(Text, RefDeskGoalColor, 3.f);
		return;

	case AlertKind::PeriodEnded:
	case AlertKind::BreakOver:
	case AlertKind::PenaltyShotTimeUp:
		// Long pattern: these change what the whole deck does next.
		QueueHaptics({ { Heavy, 0.f }, { Heavy, 0.18f }, { Heavy, 0.36f }, { EUwhDeskHaptic::Warning, 0.7f } });
		Flash(RefDeskEndColor, 1.5f);
		ShowBanner(Text, RefDeskEndColor, 10.f, true);
		return;

	case AlertKind::BreakWarning:
		QueueHaptics({ { EUwhDeskHaptic::Warning, 0.f }, { Heavy, 0.2f } });
		Flash(RefDeskWarnColor, 0.8f);
		ShowBanner(Text, RefDeskWarnColor, 6.f);
		return;

	case AlertKind::TimeoutStarted:
	case AlertKind::RefereeTimeout:
		QueueHaptics({ { EUwhDeskHaptic::Medium, 0.f }, { EUwhDeskHaptic::Medium, 0.18f } });
		Flash(RefDeskTimeoutColor, 0.5f);
		ShowBanner(Text, RefDeskTimeoutColor, 5.f);
		return;

	case AlertKind::TimeoutOver:
		QueueHaptics({ { Heavy, 0.f }, { Heavy, 0.18f }, { Heavy, 0.36f } });
		Flash(RefDeskTimeoutColor, 1.0f);
		ShowBanner(Text, RefDeskTimeoutColor, 8.f, true);
		return;

	case AlertKind::PenaltyShotAwarded:
		QueueHaptics({ { EUwhDeskHaptic::Warning, 0.f }, { Heavy, 0.2f } });
		Flash(RefDeskWarnColor, 0.6f);
		ShowBanner(Text, RefDeskWarnColor, 6.f);
		return;

	case AlertKind::PenaltyShotStarted:
		QueueHaptics({ { Heavy, 0.f } });
		ShowBanner(Text, RefDeskWarnColor, 3.f);
		return;

	case AlertKind::PenaltyShotResult:
		QueueHaptics({ { Alert.Text.find("GOAL") != std::string::npos ? EUwhDeskHaptic::Success : EUwhDeskHaptic::Light, 0.f } });
		ShowBanner(Text, RefDeskGoalColor, 5.f);
		return;

	case AlertKind::MatchFinished:
		QueueHaptics({ { EUwhDeskHaptic::Success, 0.f }, { EUwhDeskHaptic::Success, 0.25f }, { EUwhDeskHaptic::Success, 0.5f } });
		Flash(RefDeskGoalColor, 1.5f);
		ShowBanner(Text, RefDeskGoalColor, 12.f, true);
		return;

	case AlertKind::Rejected:
		QueueHaptics({ { EUwhDeskHaptic::Error, 0.f } });
		ShowBanner(Text, RefDeskEndColor, 4.f);
		return;

	case AlertKind::EventVoided:
	case AlertKind::CapChanged:
	case AlertKind::ClockAdjusted:
	case AlertKind::EndsSwapped:
	case AlertKind::Undone:
	case AlertKind::Info:
	default:
		QueueHaptics({ { EUwhDeskHaptic::Light, 0.f } });
		ShowBanner(Text, RefDeskInfoColor, 3.5f);
		return;
	}
}

// =================================================================================================
// Running commands
// =================================================================================================
bool FUwhRefDesk::Run(UwhRef::CommandKind Kind, UwhRef::Side Team, int32 Cap, int64 A, int64 B, const FString& Text)
{
	if (!bHasMatch) { return false; }
	UwhRef::Command Cmd;
	Cmd.Kind = Kind;
	Cmd.AtMs = MatchNowMs();
	Cmd.Team = Team;
	Cmd.Cap = Cap;
	Cmd.A = A;
	Cmd.B = B;
	Cmd.Text = ToStd(Text);
	// The ref has acted: a critical banner stops guarding the strip, so whatever this action
	// produces replaces it (otherwise "HALF TIME OVER" sat over the 2ND HALF - PLAY that answered it).
	Banner.bCritical = false;
	const bool bOk = Game.Apply(Cmd);
	DrainAlerts();
	if (bOk) { SaveMatch(); }
	return bOk;
}

FString FUwhRefDesk::BuzzerLabel() const
{
	if (!bHasMatch) { return FString(); }
	const UwhRef::MatchState& State = Game.State();
	if (State.Shot == UwhRef::ShotState::Setup) { return TEXT("START SHOT"); }
	if (State.Shot != UwhRef::ShotState::None) { return TEXT("SHOT IN PLAY"); }
	switch (State.Per)
	{
	case UwhRef::Period::Final:   return TEXT("MATCH OVER");
	case UwhRef::Period::PreGame: return TEXT("START 1ST HALF");
	default: break;
	}
	if (UwhRef::IsBreakPeriod(State.Per))
	{
		const UwhRef::Period Next = State.Per == UwhRef::Period::HalfTime ? UwhRef::Period::SecondHalf
			: State.Per == UwhRef::Period::OvertimeBreak ? UwhRef::Period::OvertimeFirst
			: State.Per == UwhRef::Period::OvertimeHalfTime ? UwhRef::Period::OvertimeSecond
			: UwhRef::Period::SuddenDeath;
		return FString(TEXT("START ")) + ToF(UwhRef::PeriodName(Next));
	}
	return State.Live ? FString(TEXT("STOP")) : FString(TEXT("PLAY"));
}

bool FUwhRefDesk::IsBuzzerStop() const
{
	return bHasMatch && Game.State().Live && UwhRef::IsPlayPeriod(Game.State().Per);
}

void FUwhRefDesk::Buzzer()
{
	if (!bHasMatch || Game.IsFinal()) { return; }
	const UwhRef::MatchState& State = Game.State();
	if (State.Shot == UwhRef::ShotState::Setup) { Run(UwhRef::CommandKind::PenaltyShotStart); return; }
	if (State.Shot != UwhRef::ShotState::None)
	{
		ShowBanner(TEXT("Record the penalty shot: SHOT GOAL or DEFENDED"), RefDeskWarnColor, 3.f);
		QueueHaptics({ { EUwhDeskHaptic::Error, 0.f } });
		return;
	}
	Run(State.Live ? UwhRef::CommandKind::StopPlay : UwhRef::CommandKind::StartPlay);
}

void FUwhRefDesk::PenaltyEntryTapped(int32 PenaltyId)
{
	const UwhRef::PenaltyEntry* Entry = bHasMatch ? Game.FindPenalty(PenaltyId) : nullptr;
	if (!Entry) { return; }
	switch (Entry->State)
	{
	case UwhRef::PenaltyState::Pending:
		Run(UwhRef::CommandKind::PenaltyInBox, UwhRef::Side::None, 0, PenaltyId);
		break;
	case UwhRef::PenaltyState::Complete:
		Run(UwhRef::CommandKind::ReleasePlayer, UwhRef::Side::None, 0, PenaltyId);
		break;
	case UwhRef::PenaltyState::Serving:
		ShowBanner(FString::Printf(TEXT("%s #%d - %s left (runs with the game clock)"), *ToF(UwhRef::SideName(Entry->Team)), Entry->Cap,
			*RefDeskClock(Entry->RemainingMs())), RefDeskInfoColor, 3.f);
		break;
	default:
		break;
	}
}

void FUwhRefDesk::AwardPenalty(UwhRef::PenaltyType Type, int64 DurationMs)
{
	Run(UwhRef::CommandKind::Penalty, CapTeam, PenaltyCap, static_cast<int64>(Type), DurationMs, InfringementName(PenaltyInfringement));
	CloseSheet();
}

void FUwhRefDesk::AwardPenaltyGoal()
{
	// A penalty goal is awarded TO the other team for a foul by this one; B carries the offender.
	Run(UwhRef::CommandKind::Goal, UwhRef::OtherSide(CapTeam), 0, static_cast<int64>(UwhRef::GoalKind::PenaltyGoal), PenaltyCap);
	CloseSheet();
}

void FUwhRefDesk::AwardPenaltyShot()
{
	Run(UwhRef::CommandKind::PenaltyShotAward, UwhRef::OtherSide(CapTeam), PenaltyCap, 0, 0, InfringementName(PenaltyInfringement));
	CloseSheet();
}

void FUwhRefDesk::TeamTimeout(UwhRef::Side Team)
{
	Run(UwhRef::CommandKind::TeamTimeout, Team);
}

void FUwhRefDesk::RefereeTimeout()
{
	Run(UwhRef::CommandKind::RefereeTimeout);
}

void FUwhRefDesk::ShotResult(bool bGoal)
{
	Run(UwhRef::CommandKind::PenaltyShotResult, UwhRef::Side::None, 0, bGoal ? 1 : 0);
}

void FUwhRefDesk::AdjustClock(int64 DeltaMs)
{
	Run(UwhRef::CommandKind::AdjustClock, UwhRef::Side::None, 0, DeltaMs);
}

void FUwhRefDesk::RequestUndo()
{
	if (!bHasMatch || !Game.CanUndo())
	{
		ShowBanner(TEXT("Nothing to undo"), RefDeskInfoColor, 2.f);
		return;
	}
	const UwhRef::Command& Last = Game.Commands().back();
	const int64 Ago = FMath::Max<int64>(0, MatchNowMs() - Last.AtMs);
	OpenConfirm(FString::Printf(TEXT("Undo %s?\n(entered %s ago - everything after it is recalculated)"),
			*ToF(Game.DescribeLastCommand()), *RefDeskClock(Ago)),
		TEXT("UNDO"),
		[this]()
		{
			Game.Undo(MatchNowMs());
			DrainAlerts();
			SaveMatch();
			if (!Game.IsFinal()) { bMatchFiled = false; }
		});
}

void FUwhRefDesk::RequestEndPeriod()
{
	if (!bHasMatch) { return; }
	OpenConfirm(FString::Printf(TEXT("End the %s now?\nThe clock shows %s."), *ToF(UwhRef::PeriodName(Game.State().Per)), *RefDeskClock(Game.DisplayMs(), true)),
		TEXT("END PERIOD"), [this]() { Run(UwhRef::CommandKind::EndPeriod); });
}

void FUwhRefDesk::SwapEnds()
{
	Run(UwhRef::CommandKind::SwapEnds);
}

void FUwhRefDesk::RequestForfeit(UwhRef::Side Winner)
{
	if (!bHasMatch) { return; }
	OpenConfirm(FString::Printf(TEXT("End the match by forfeit?\n%s (%s) is awarded the win."), *TeamLabel(Winner), *ToF(UwhRef::SideName(Winner))),
		TEXT("FORFEIT"), [this, Winner]() { Run(UwhRef::CommandKind::Forfeit, Winner, 0, 0, 0, TEXT("declared on the desk")); });
}

void FUwhRefDesk::RequestAbandon()
{
	if (!bHasMatch) { return; }
	OpenConfirm(TEXT("Abandon the match?\nIt is filed with the score as it stands and does not count in the table."),
		TEXT("ABANDON"), [this]() { Run(UwhRef::CommandKind::Abandon, UwhRef::Side::None, 0, 0, 0, TEXT("abandoned on the desk")); });
}

void FUwhRefDesk::AddNote()
{
	OpenKeyboard(TEXT("NOTE FOR THE MATCH REPORT"), FString(), [this](const FString& Note)
	{
		if (!Note.IsEmpty()) { Run(UwhRef::CommandKind::Note, UwhRef::Side::None, 0, 0, 0, Note); }
	}, 120);
}

void FUwhRefDesk::VoidEvent(int32 EventId)
{
	const UwhRef::Event* Target = bHasMatch ? Game.FindEvent(EventId) : nullptr;
	if (!Target) { return; }
	const FString What = FString::Printf(TEXT("%s %s%s"), *ToF(UwhRef::EventKindName(Target->Kind)), *ToF(UwhRef::SideName(Target->Team)),
		Target->Cap > 0 ? *FString::Printf(TEXT(" #%d"), Target->Cap) : TEXT(""));
	OpenConfirm(FString::Printf(TEXT("Void %s?\nIt stays in the record, struck out."), *What), TEXT("VOID"),
		[this, EventId]() { Run(UwhRef::CommandKind::VoidEvent, UwhRef::Side::None, 0, EventId); });
}

// =================================================================================================
// Sheets
// =================================================================================================
void FUwhRefDesk::OpenCapPad(EUwhDeskCapPurpose Purpose, UwhRef::Side Team, int32 EventId)
{
	CapPurpose = Purpose;
	CapTeam = Team;
	CapEventId = EventId;
	CapDigits.Reset();
	Sheet = EUwhDeskSheet::CapPad;
}

void FUwhRefDesk::CapPadKey(const FString& Key)
{
	if (Key == TEXT("DEL")) { CapDigits.LeftChopInline(1); return; }
	if (Key == TEXT("CLR")) { CapDigits.Reset(); return; }
	if (CapDigits.Len() >= 2) { return; }   // caps are 1..99
	if (CapDigits.IsEmpty() && Key == TEXT("0")) { return; }
	CapDigits += Key;
}

void FUwhRefDesk::CapPadConfirm(bool bNoCap)
{
	if (!bNoCap && CapDigits.IsEmpty())
	{
		ShowBanner(TEXT("Enter the cap number, or NO CAP"), RefDeskWarnColor, 2.5f);
		QueueHaptics({ { EUwhDeskHaptic::Error, 0.f } });
		return;
	}
	const int32 Cap = bNoCap ? 0 : FCString::Atoi(*CapDigits);
	switch (CapPurpose)
	{
	case EUwhDeskCapPurpose::Goal:
		CloseSheet();
		Run(UwhRef::CommandKind::Goal, CapTeam, Cap, static_cast<int64>(UwhRef::GoalKind::Normal));
		break;
	case EUwhDeskCapPurpose::Penalty:
		PenaltyCap = Cap;
		PenaltyInfringement = INDEX_NONE;
		Sheet = EUwhDeskSheet::PenaltyKind;
		break;
	case EUwhDeskCapPurpose::SetCap:
		CloseSheet();
		Run(UwhRef::CommandKind::SetCap, UwhRef::Side::None, Cap, CapEventId);
		break;
	}
}

void FUwhRefDesk::OpenConfirm(const FString& Text, const FString& Button, TFunction<void()> Action)
{
	ConfirmText = Text;
	ConfirmButton = Button;
	ConfirmAction = MoveTemp(Action);
	Sheet = EUwhDeskSheet::Confirm;
}

void FUwhRefDesk::RunConfirm()
{
	TFunction<void()> Action = MoveTemp(ConfirmAction);
	CloseSheet();
	if (Action) { Action(); }
}

void FUwhRefDesk::OpenKeyboard(const FString& Title, const FString& Initial, TFunction<void(const FString&)> Done, int32 MaxLength)
{
	KeyboardTitle = Title;
	KeyboardText = Initial;
	KeyboardDone = MoveTemp(Done);
	KeyboardMaxLength = FMath::Max(1, MaxLength);
	bKeyboardLower = false;
	Sheet = EUwhDeskSheet::Keyboard;
}

void FUwhRefDesk::KeyboardKey(const FString& Key)
{
	if (Key == TEXT("DEL")) { KeyboardText.LeftChopInline(1); return; }
	if (Key == TEXT("CASE")) { bKeyboardLower = !bKeyboardLower; return; }
	if (KeyboardText.Len() >= KeyboardMaxLength) { return; }
	if (Key == TEXT("SPACE")) { KeyboardText += TEXT(" "); return; }
	KeyboardText += bKeyboardLower ? Key.ToLower() : Key;
}

void FUwhRefDesk::KeyboardConfirm()
{
	TFunction<void(const FString&)> Done = MoveTemp(KeyboardDone);
	const FString Text = KeyboardText.TrimStartAndEnd();
	CloseSheet();
	if (Done) { Done(Text); }
}

void FUwhRefDesk::CloseSheet()
{
	Sheet = EUwhDeskSheet::None;
	ConfirmAction = nullptr;
	KeyboardDone = nullptr;
}

// =================================================================================================
// Match lifecycle
// =================================================================================================
FString FUwhRefDesk::DraftTeamName(int32 TeamIndex, UwhRef::Side Team) const
{
	if (TeamIndex >= 0 && TeamIndex < static_cast<int32>(Tourney.Teams.size()))
	{
		return ToF(Tourney.Teams[static_cast<size_t>(TeamIndex)].Name);
	}
	return ToF(UwhRef::SideName(Team));
}

UwhRef::MatchSetup FUwhRefDesk::BuildSetupFromDraft() const
{
	UwhRef::MatchSetup NewSetup;
	NewSetup.WhiteName = ToStd(DraftTeamName(Draft.WhiteTeam, UwhRef::Side::White));
	NewSetup.BlackName = ToStd(DraftTeamName(Draft.BlackTeam, UwhRef::Side::Black));
	NewSetup.Label = Draft.Label.IsEmpty() ? NewSetup.WhiteName + " v " + NewSetup.BlackName : ToStd(Draft.Label);
	NewSetup.TournamentName = Tourney.Name;
	NewSetup.FixtureId = ToStd(Draft.FixtureId);
	NewSetup.NeedsWinner = Draft.bKnockout;
	NewSetup.WhiteStartsLeft = Draft.bWhiteStartsLeft;
	NewSetup.ChiefReferee = ToStd(Draft.ChiefReferee);
	NewSetup.WaterReferees = ToStd(Draft.WaterReferees);
	NewSetup.Timekeeper = ToStd(Draft.Timekeeper);
	NewSetup.MatchRules = Draft.RulesChoice <= 0 ? Tourney.DefaultRules : UwhRef::PresetRules(Draft.RulesChoice - 1);
	return NewSetup;
}

void FUwhRefDesk::OpenSetupQuickMatch()
{
	Draft = FUwhDeskSetupDraft();
	Draft.Mode = EUwhDeskSetupMode::QuickMatch;
	Screen = EUwhDeskScreen::Setup;
}

void FUwhRefDesk::OpenSetupAddFixture()
{
	Draft = FUwhDeskSetupDraft();
	Draft.Mode = EUwhDeskSetupMode::AddFixture;
	Screen = EUwhDeskScreen::Setup;
}

void FUwhRefDesk::OpenSetupForFixture(int32 FixtureIndex, bool bEdit)
{
	if (FixtureIndex < 0 || FixtureIndex >= static_cast<int32>(Tourney.Fixtures.size())) { return; }
	const UwhRef::Fixture& Listed = Tourney.Fixtures[static_cast<size_t>(FixtureIndex)];
	Draft = FUwhDeskSetupDraft();
	Draft.Mode = bEdit ? EUwhDeskSetupMode::EditFixture : EUwhDeskSetupMode::StartFixture;
	Draft.FixtureId = ToF(Listed.Id);
	Draft.Label = ToF(Listed.Label);
	Draft.Time = ToF(Listed.Time);
	Draft.bKnockout = Listed.Knockout;
	for (int32 Index = 0; Index < static_cast<int32>(Tourney.Teams.size()); ++Index)
	{
		if (Tourney.Teams[static_cast<size_t>(Index)].Name == Listed.White) { Draft.WhiteTeam = Index; }
		if (Tourney.Teams[static_cast<size_t>(Index)].Name == Listed.Black) { Draft.BlackTeam = Index; }
	}
	Screen = EUwhDeskScreen::Setup;
}

void FUwhRefDesk::StartMatchFromDraft()
{
	if (bHasMatch && !Game.IsFinal())
	{
		ShowBanner(TEXT("A match is still in progress - finish or close it first"), RefDeskEndColor, 4.f);
		QueueHaptics({ { EUwhDeskHaptic::Error, 0.f } });
		Screen = EUwhDeskScreen::Live;
		return;
	}
	if (Draft.WhiteTeam != INDEX_NONE && Draft.WhiteTeam == Draft.BlackTeam)
	{
		ShowBanner(TEXT("Pick two different teams"), RefDeskEndColor, 3.f);
		QueueHaptics({ { EUwhDeskHaptic::Error, 0.f } });
		return;
	}
	if (bHasMatch)
	{
		if (!bMatchFiled) { FileFinishedMatch(); }
		bHasMatch = false;
	}

	UwhRef::MatchSetup NewSetup = BuildSetupFromDraft();
	// Every match is a fixture, so its report is one tap from the home screen. A quick match gets
	// one made for it; it only counts in the table if both sides are registered teams.
	if (NewSetup.FixtureId.empty())
	{
		UwhRef::Fixture Made;
		Made.Id = ToStd(NewId(TEXT("F")));
		Made.Label = NewSetup.Label;
		Made.White = NewSetup.WhiteName;
		Made.Black = NewSetup.BlackName;
		Made.Knockout = NewSetup.NeedsWinner;
		Tourney.Fixtures.push_back(Made);
		NewSetup.FixtureId = Made.Id;
	}
	NewSetup.Id = ToStd(NewId(TEXT("M")));
	NewSetup.CreatedUtcMs = NowUtcMs();

	Game = UwhRef::Match(NewSetup);
	bHasMatch = true;
	bMatchFiled = false;
	Tourney.CurrentMatchId = NewSetup.Id;
	SaveMatch();
	Screen = EUwhDeskScreen::Live;
	Sheet = EUwhDeskSheet::None;
	ShowBanner(FString::Printf(TEXT("%s - press START for the 1ST HALF"), *ToF(NewSetup.Label)), RefDeskGoalColor, 5.f);
	UE_LOG(LogSnorkeler, Log, TEXT("[RefDesk] new match %s: %s (%s)"), *ToF(NewSetup.Id), *ToF(NewSetup.Label), *ToF(NewSetup.MatchRules.Name));
}

void FUwhRefDesk::SaveFixtureFromDraft()
{
	if (Draft.WhiteTeam != INDEX_NONE && Draft.WhiteTeam == Draft.BlackTeam)
	{
		ShowBanner(TEXT("Pick two different teams"), RefDeskEndColor, 3.f);
		return;
	}
	const FString WhiteName = DraftTeamName(Draft.WhiteTeam, UwhRef::Side::White);
	const FString BlackName = DraftTeamName(Draft.BlackTeam, UwhRef::Side::Black);
	UwhRef::Fixture* Target = Tourney.FindFixture(ToStd(Draft.FixtureId));
	if (!Target)
	{
		UwhRef::Fixture Made;
		Made.Id = ToStd(NewId(TEXT("F")));
		Tourney.Fixtures.push_back(Made);
		Target = &Tourney.Fixtures.back();
	}
	Target->White = ToStd(WhiteName);
	Target->Black = ToStd(BlackName);
	Target->Label = Draft.Label.IsEmpty() ? ToStd(WhiteName + TEXT(" v ") + BlackName) : ToStd(Draft.Label);
	Target->Time = ToStd(Draft.Time);
	Target->Knockout = Draft.bKnockout;
	const bool bSaved = SaveTournament();
	Screen = EUwhDeskScreen::Home;
	// A failed save has already put up its own critical banner; "saved" would be untrue.
	if (bSaved) { ShowBanner(FString::Printf(TEXT("Fixture saved: %s"), *ToF(Target->Label)), RefDeskInfoColor, 3.f); }
}

void FUwhRefDesk::ReturnHome()
{
	Sheet = EUwhDeskSheet::None;
	Screen = EUwhDeskScreen::Home;
}

void FUwhRefDesk::RequestCloseMatch()
{
	if (!bHasMatch) { ReturnHome(); return; }
	auto CloseNow = [this]()
	{
		if (!bMatchFiled) { FileFinishedMatch(); }
		ShowBanner(FString::Printf(TEXT("Filed: %s  -  report in Saved/RefDesk/reports"), *ToF(Game.GetSetup().Label)), RefDeskInfoColor, 5.f);
		bHasMatch = false;
		Tourney.CurrentMatchId.clear();
		SaveTournament();
		ReturnHome();
	};
	if (Game.IsFinal()) { CloseNow(); return; }
	OpenConfirm(TEXT("The match is not finished.\nAbandon it and close?"), TEXT("ABANDON + CLOSE"), [this, CloseNow]()
	{
		Run(UwhRef::CommandKind::Abandon, UwhRef::Side::None, 0, 0, 0, TEXT("closed on the desk"));
		CloseNow();
	});
}

void FUwhRefDesk::OpenLog()
{
	if (!bHasMatch) { return; }
	ReturnScreen = Screen;
	LogPage = 0;
	Screen = EUwhDeskScreen::Log;
}

void FUwhRefDesk::SetReportFrom(const UwhRef::Match& Source)
{
	ReportText = ToF(Source.ReportText());
	ReportLines.Reset();
	ReportText.ParseIntoArray(ReportLines, TEXT("\n"), false);
	ReportTitle = ToF(Source.GetSetup().Label);
	ReportPage = 0;
}

void FUwhRefDesk::OpenReportForCurrent()
{
	if (!bHasMatch) { return; }
	SetReportFrom(Game);
	ReturnScreen = Screen == EUwhDeskScreen::Report ? ReturnScreen : Screen;
	Screen = EUwhDeskScreen::Report;
	Sheet = EUwhDeskSheet::None;
}

void FUwhRefDesk::OpenReportForFixture(int32 FixtureIndex)
{
	if (FixtureIndex < 0 || FixtureIndex >= static_cast<int32>(Tourney.Fixtures.size())) { return; }
	const UwhRef::Fixture& Played = Tourney.Fixtures[static_cast<size_t>(FixtureIndex)];
	if (bHasMatch && Game.GetSetup().Id == Played.MatchId) { OpenReportForCurrent(); return; }
	UwhRef::Match Loaded;
	if (!LoadMatchFile(ToF(Played.MatchId), Loaded))
	{
		ShowBanner(TEXT("No saved match for this fixture"), RefDeskWarnColor, 3.f);
		return;
	}
	SetReportFrom(Loaded);
	ReturnScreen = EUwhDeskScreen::Home;
	Screen = EUwhDeskScreen::Report;
}

void FUwhRefDesk::CopyReport()
{
	FPlatformApplicationMisc::ClipboardCopy(*ReportText);
	ShowBanner(TEXT("Report copied - paste it into a message or the results sheet"), RefDeskInfoColor, 4.f);
}

void FUwhRefDesk::SaveReportFiles()
{
	if (!bHasMatch) { return; }
	const FString Id = ToF(Game.GetSetup().Id);
	const FString TxtPath = ReportFilePath(Id, TEXT(".txt"));
	const FString CsvPath = ReportFilePath(Id, TEXT(".csv"));
	const bool bText = !TxtPath.IsEmpty() && FFileHelper::SaveStringToFile(ToF(Game.ReportText()), *TxtPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	const bool bCsv = !CsvPath.IsEmpty() && FFileHelper::SaveStringToFile(ToF(Game.ReportCsv()), *CsvPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	ShowBanner(bText && bCsv ? FString::Printf(TEXT("Saved RefDesk/reports/%s.txt and .csv"), *Id) : FString(TEXT("COULD NOT SAVE the report")),
		bText && bCsv ? RefDeskInfoColor : RefDeskEndColor, 5.f);
}

void FUwhRefDesk::CoinToss()
{
	const bool bWhiteWins = FMath::RandBool();
	const FString Winner = DraftTeamName(bWhiteWins ? Draft.WhiteTeam : Draft.BlackTeam, bWhiteWins ? UwhRef::Side::White : UwhRef::Side::Black);
	ShowBanner(FString::Printf(TEXT("COIN TOSS: %s (%s) wins - they choose the end"), *Winner, bWhiteWins ? TEXT("WHITE") : TEXT("BLACK")), RefDeskGoalColor, 6.f);
	QueueHaptics({ { EUwhDeskHaptic::Success, 0.f } });
}

// =================================================================================================
// Tournament edits
// =================================================================================================
void FUwhRefDesk::RenameTournament()
{
	OpenKeyboard(TEXT("TOURNAMENT NAME"), ToF(Tourney.Name), [this](const FString& NewName)
	{
		if (NewName.IsEmpty()) { return; }
		Tourney.Name = ToStd(NewName);
		SaveTournament();
	});
}

void FUwhRefDesk::AddTeam()
{
	OpenKeyboard(TEXT("NEW TEAM NAME"), FString(), [this](const FString& NewName)
	{
		if (NewName.IsEmpty()) { return; }
		if (Tourney.FindTeam(ToStd(NewName)))
		{
			ShowBanner(TEXT("There is already a team with that name"), RefDeskEndColor, 3.f);
			return;
		}
		UwhRef::TeamEntry Entry;
		Entry.Name = ToStd(NewName);
		Tourney.Teams.push_back(Entry);
		SaveTournament();
	}, 24);
}

void FUwhRefDesk::RenameTeam(int32 TeamIndex)
{
	if (TeamIndex < 0 || TeamIndex >= static_cast<int32>(Tourney.Teams.size())) { return; }
	const std::string OldName = Tourney.Teams[static_cast<size_t>(TeamIndex)].Name;
	OpenKeyboard(TEXT("RENAME TEAM"), ToF(OldName), [this, OldName](const FString& NewName)
	{
		if (NewName.IsEmpty() || ToStd(NewName) == OldName) { return; }
		if (!Tourney.RenameTeam(OldName, ToStd(NewName)))
		{
			ShowBanner(TEXT("That name is taken"), RefDeskEndColor, 3.f);
			return;
		}
		SaveTournament();
	}, 24);
}

void FUwhRefDesk::RequestDeleteTeam(int32 TeamIndex)
{
	if (TeamIndex < 0 || TeamIndex >= static_cast<int32>(Tourney.Teams.size())) { return; }
	const std::string TeamName = Tourney.Teams[static_cast<size_t>(TeamIndex)].Name;
	for (const UwhRef::Fixture& Listed : Tourney.Fixtures)
	{
		if (Listed.White == TeamName || Listed.Black == TeamName)
		{
			ShowBanner(TEXT("This team has fixtures - delete those first"), RefDeskWarnColor, 3.f);
			return;
		}
	}
	OpenConfirm(FString::Printf(TEXT("Delete team %s?"), *ToF(TeamName)), TEXT("DELETE"), [this, TeamName]()
	{
		for (size_t Index = 0; Index < Tourney.Teams.size(); ++Index)
		{
			if (Tourney.Teams[Index].Name == TeamName)
			{
				Tourney.Teams.erase(Tourney.Teams.begin() + static_cast<std::ptrdiff_t>(Index));
				break;
			}
		}
		SaveTournament();
	});
}

void FUwhRefDesk::EditRosterName(int32 TeamIndex, int32 Cap)
{
	if (TeamIndex < 0 || TeamIndex >= static_cast<int32>(Tourney.Teams.size())) { return; }
	const std::string TeamName = Tourney.Teams[static_cast<size_t>(TeamIndex)].Name;
	OpenKeyboard(FString::Printf(TEXT("%s  CAP %d  (empty clears)"), *ToF(TeamName), Cap),
		ToF(Tourney.Teams[static_cast<size_t>(TeamIndex)].PlayerName(Cap)),
		[this, TeamName, Cap](const FString& PlayerName)
		{
			UwhRef::TeamEntry* Entry = Tourney.FindTeam(TeamName);
			if (!Entry) { return; }
			for (size_t Index = 0; Index < Entry->Roster.size(); ++Index)
			{
				if (Entry->Roster[Index].Cap == Cap)
				{
					Entry->Roster.erase(Entry->Roster.begin() + static_cast<std::ptrdiff_t>(Index));
					break;
				}
			}
			if (!PlayerName.IsEmpty())
			{
				UwhRef::RosterEntry Player;
				Player.Cap = Cap;
				Player.Name = ToStd(PlayerName);
				Entry->Roster.push_back(Player);
			}
			SaveTournament();
		}, 24);
}

void FUwhRefDesk::RequestDeleteFixture(int32 FixtureIndex)
{
	if (FixtureIndex < 0 || FixtureIndex >= static_cast<int32>(Tourney.Fixtures.size())) { return; }
	const UwhRef::Fixture& Target = Tourney.Fixtures[static_cast<size_t>(FixtureIndex)];
	if (bHasMatch && Target.MatchId == Game.GetSetup().Id)
	{
		ShowBanner(TEXT("That fixture is being played - close the match first"), RefDeskWarnColor, 3.f);
		return;
	}
	const std::string FixtureId = Target.Id;
	OpenConfirm(FString::Printf(TEXT("Delete fixture %s?%s"), *ToF(Target.Label),
			Target.Status == UwhRef::FixtureStatus::Final ? TEXT("\nIts result leaves the table (the report file stays).") : TEXT("")),
		TEXT("DELETE"), [this, FixtureId]()
		{
			for (size_t Index = 0; Index < Tourney.Fixtures.size(); ++Index)
			{
				if (Tourney.Fixtures[Index].Id == FixtureId)
				{
					Tourney.Fixtures.erase(Tourney.Fixtures.begin() + static_cast<std::ptrdiff_t>(Index));
					break;
				}
			}
			SaveTournament();
		});
}

void FUwhRefDesk::ApplyRulesPreset(int32 PresetIndex)
{
	const UwhRef::Rules Preset = UwhRef::PresetRules(PresetIndex);
	OpenConfirm(FString::Printf(TEXT("Use the %s rules for new matches?\nA match already running keeps its own."), *ToF(Preset.Name)),
		TEXT("APPLY"), [this, Preset]()
		{
			Tourney.DefaultRules = Preset;
			SaveTournament();
		});
}

void FUwhRefDesk::ToggleHaptics()
{
	Tourney.HapticsEnabled = !Tourney.HapticsEnabled;
	SaveTournament();
	ShowBanner(Tourney.HapticsEnabled ? TEXT("Haptics on") : TEXT("Haptics off"), RefDeskInfoColor, 2.f);
	TapFeedback();
}

void FUwhRefDesk::ToggleFlash()
{
	Tourney.FlashEnabled = !Tourney.FlashEnabled;
	SaveTournament();
	ShowBanner(Tourney.FlashEnabled ? TEXT("Screen flashes on") : TEXT("Screen flashes off"), RefDeskInfoColor, 2.f);
}
