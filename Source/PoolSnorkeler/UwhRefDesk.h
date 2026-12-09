// PoolSnorkeler - Ref Desk: the tournament manager / officiating mode (docs/tournament_manager.md).
//
// FUwhRefDesk is the app behind the screens. It owns the tournament and the match in progress (the
// rules engine itself is UwhRefCore.*), saves both after every accepted action, resumes a match
// that was in progress when the app was closed, turns the engine's alerts into haptic pulses,
// banners and screen flashes, and holds the navigation / draft state the HUD draws from.
//
// Plain C++ (not reflected): AUwhRefDeskPlayerController owns one, ticks it and plays its haptics;
// AUwhRefDeskHUD draws it and calls its actions. Neither has to know a single rule.
#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"
#include "UwhRefCore.h"

#include <string>

/** std::string (UTF-8, what the core speaks) <-> FString. */
namespace UwhRefDeskText
{
	inline FString ToF(const std::string& Text) { return FString(UTF8_TO_TCHAR(Text.c_str())); }
	inline std::string ToStd(const FString& Text) { return std::string(TCHAR_TO_UTF8(*Text)); }
}

enum class EUwhDeskScreen : uint8
{
	Home,        // tournament: fixtures, quick match, teams, standings, rules
	Setup,       // pick teams / rules / ends / officials, then start (or save a fixture)
	Live,        // the officiating console (also shows breaks and the final whistle)
	Log,         // the match record, with cap corrections and voids
	Report,      // the printable match report
	Teams,
	Roster,
	Standings,
	Rules,
};

/** A modal card drawn over the current screen. */
enum class EUwhDeskSheet : uint8
{
	None,
	CapPad,       // cap number entry
	PenaltyKind,  // infringement + sanction
	Menu,         // live-match menu
	Clock,        // clock correction
	Confirm,
	Keyboard,
};

enum class EUwhDeskCapPurpose : uint8 { Goal, Penalty, SetCap };

enum class EUwhDeskSetupMode : uint8 { QuickMatch, StartFixture, AddFixture, EditFixture };

/** One pulse, in the vocabulary of iOS's feedback generators (FPlatformMisc::PrepareMobileHaptics). */
enum class EUwhDeskHaptic : uint8 { Selection, Light, Medium, Heavy, Success, Warning, Error };

struct FUwhDeskHapticPulse
{
	EUwhDeskHaptic Type = EUwhDeskHaptic::Light;
	/** From the moment the pattern was queued. */
	float DelaySeconds = 0.f;
};

struct FUwhDeskBanner
{
	FString Text;
	FLinearColor Color = FLinearColor::White;
	double StartSeconds = -1000.0;
	float DurationSeconds = 0.f;
	bool bCritical = false;
	bool IsActive(double NowSeconds) const { return NowSeconds - StartSeconds < DurationSeconds; }
};

struct FUwhDeskSetupDraft
{
	EUwhDeskSetupMode Mode = EUwhDeskSetupMode::QuickMatch;
	FString FixtureId;
	/** Index into the tournament's teams; INDEX_NONE = the plain cap colour ("WHITE" / "BLACK"). */
	int32 WhiteTeam = INDEX_NONE;
	int32 BlackTeam = INDEX_NONE;
	bool bKnockout = false;
	/** 0 = the tournament's own rules, 1..N = UwhRef::PresetRules(N - 1). */
	int32 RulesChoice = 0;
	bool bWhiteStartsLeft = true;
	FString Label;
	FString Time;
	FString ChiefReferee;
	FString WaterReferees;
	FString Timekeeper;
};

class FUwhRefDesk
{
public:
	FUwhRefDesk();

	/** Load the tournament and resume the match in progress, if any. */
	void Init();
	/** Save everything. */
	void Shutdown();
	/** Advance the match to the wall clock and turn its alerts into feedback. Every frame. */
	void Tick();

	/** Wall clock, UTC ms since 1970, never going backwards within a session. */
	int64 NowUtcMs();
	/** FPlatformTime::Seconds - animation time for pulses, flashes and banners. */
	static double RealSeconds();

	// ---- data ---------------------------------------------------------------------------------
	UwhRef::Tournament& GetTournament() { return Tourney; }
	const UwhRef::Tournament& GetTournament() const { return Tourney; }
	UwhRef::Match* GetMatch() { return bHasMatch ? &Game : nullptr; }
	const UwhRef::Match* GetMatch() const { return bHasMatch ? &Game : nullptr; }
	bool HasMatch() const { return bHasMatch; }
	/** Display name of a side: the team name when one was chosen, else WHITE / BLACK. */
	FString TeamLabel(UwhRef::Side Team) const;
	FString SaveDirectory() const { return SaveDir; }

	// ---- navigation / drafts (the HUD reads and writes these directly) -----------------------
	EUwhDeskScreen Screen = EUwhDeskScreen::Home;
	EUwhDeskSheet Sheet = EUwhDeskSheet::None;
	/** Screen to go back to from Log / Report / Teams / ... */
	EUwhDeskScreen ReturnScreen = EUwhDeskScreen::Home;
	FUwhDeskSetupDraft Draft;

	// cap pad
	EUwhDeskCapPurpose CapPurpose = EUwhDeskCapPurpose::Goal;
	UwhRef::Side CapTeam = UwhRef::Side::White;
	int32 CapEventId = 0;
	FString CapDigits;
	// penalty sheet
	int32 PenaltyCap = 0;
	int32 PenaltyInfringement = INDEX_NONE;
	// confirm sheet
	FString ConfirmText;
	FString ConfirmButton;
	TFunction<void()> ConfirmAction;
	// keyboard sheet
	FString KeyboardTitle;
	FString KeyboardText;
	bool bKeyboardLower = false;
	int32 KeyboardMaxLength = 40;
	TFunction<void(const FString&)> KeyboardDone;
	// lists
	int32 HomePage = 0;
	int32 LogPage = 0;
	bool bLogShowAll = false;
	int32 ReportPage = 0;
	int32 TeamsPage = 0;
	int32 RosterTeam = 0;
	int32 RulesPresetCursor = 0;
	/** What the Report screen shows, one entry per line. */
	TArray<FString> ReportLines;
	FString ReportTitle;
	/** The text COPY puts on the clipboard. */
	FString ReportText;

	// ---- sheets -------------------------------------------------------------------------------
	/** The infringement chips on the penalty sheet (CMAS foul names, shortened for a button). */
	static int32 InfringementCount();
	static FString InfringementName(int32 Index);

	void OpenCapPad(EUwhDeskCapPurpose Purpose, UwhRef::Side Team, int32 EventId = 0);
	void CapPadKey(const FString& Key);   // "0".."9", "DEL", "CLR"
	/** OK on the pad (bNoCap = the NO CAP button: the team / captain to designate). */
	void CapPadConfirm(bool bNoCap);
	void OpenConfirm(const FString& Text, const FString& Button, TFunction<void()> Action);
	void RunConfirm();
	void OpenKeyboard(const FString& Title, const FString& Initial, TFunction<void(const FString&)> Done, int32 MaxLength = 40);
	void KeyboardKey(const FString& Key);   // a character, "SPACE", "DEL", "CASE"
	void KeyboardConfirm();
	void CloseSheet();

	// ---- live actions (all no-ops without a match; a refused one shows why) -------------------
	FString BuzzerLabel() const;
	bool IsBuzzerStop() const;
	void Buzzer();
	void AwardPenalty(UwhRef::PenaltyType Type, int64 DurationMs);
	void AwardPenaltyGoal();
	void AwardPenaltyShot();
	void TeamTimeout(UwhRef::Side Team);
	void RefereeTimeout();
	void ShotResult(bool bGoal);
	void PenaltyEntryTapped(int32 PenaltyId);
	void AdjustClock(int64 DeltaMs);
	void RequestUndo();
	void RequestEndPeriod();
	void SwapEnds();
	void RequestForfeit(UwhRef::Side Winner);
	void RequestAbandon();
	void AddNote();
	void VoidEvent(int32 EventId);

	// ---- match lifecycle ----------------------------------------------------------------------
	void OpenSetupQuickMatch();
	void OpenSetupForFixture(int32 FixtureIndex, bool bEdit);
	void OpenSetupAddFixture();
	void StartMatchFromDraft();
	void SaveFixtureFromDraft();
	/** Leave the live screen: a final match is filed, a running one stays resumable. */
	void ReturnHome();
	/** File a finished match (or abandon an unfinished one after a confirm) and clear it. */
	void RequestCloseMatch();
	void OpenLog();
	void OpenReportForCurrent();
	void OpenReportForFixture(int32 FixtureIndex);
	void CopyReport();
	void SaveReportFiles();
	void CoinToss();

	// ---- tournament edits ---------------------------------------------------------------------
	void RenameTournament();
	void AddTeam();
	void RenameTeam(int32 TeamIndex);
	void RequestDeleteTeam(int32 TeamIndex);
	void EditRosterName(int32 TeamIndex, int32 Cap);
	void RequestDeleteFixture(int32 FixtureIndex);
	/** False when nothing was written (blocked, or the write failed); a critical banner says so. */
	bool SaveTournament();
	void ApplyRulesPreset(int32 PresetIndex);
	void ToggleHaptics();
	void ToggleFlash();

	// ---- feedback -----------------------------------------------------------------------------
	/** The selection tick every button gives. */
	void TapFeedback();
	TArray<FUwhDeskHapticPulse> TakeHaptics();
	const FUwhDeskBanner& GetBanner() const { return Banner; }
	FLinearColor FlashColor = FLinearColor::Transparent;
	double FlashStart = -1000.0;
	float FlashSeconds = 0.f;
	/** Info line under the buttons ("Saved to ..."); fades on its own. */
	void ShowBanner(const FString& Text, const FLinearColor& Color, float Seconds, bool bCritical = false);

private:
	bool Run(UwhRef::CommandKind Kind, UwhRef::Side Team = UwhRef::Side::None, int32 Cap = 0, int64 A = 0, int64 B = 0, const FString& Text = FString());
	int64 MatchNowMs();
	void DrainAlerts();
	void OnAlert(const UwhRef::Alert& Alert);
	void QueueHaptics(const TArray<FUwhDeskHapticPulse>& Pattern);
	void Flash(const FLinearColor& Color, float Seconds);
	void SaveMatch();
	bool LoadMatchFile(const FString& MatchId, UwhRef::Match& Out) const;
	FString MatchFilePath(const FString& MatchId) const;
	FString ReportFilePath(const FString& MatchId, const TCHAR* Extension) const;
	void FileFinishedMatch();
	void SetReportFrom(const UwhRef::Match& Source);
	UwhRef::MatchSetup BuildSetupFromDraft() const;
	FString DraftTeamName(int32 TeamIndex, UwhRef::Side Team) const;
	FString NewId(const TCHAR* Prefix);

	UwhRef::Tournament Tourney;
	UwhRef::Match Game;
	bool bHasMatch = false;
	/** The finished match has been written to its fixture and its report files. */
	bool bMatchFiled = false;
	/** tournament.uwhref could not be read AND could not be moved aside: never write over it this session. */
	bool bTournamentSaveBlocked = false;

	FString SaveDir;
	int64 LastUtcMs = 0;
	/** Wall clock of the previous Tick, for spotting a resume from the background. */
	int64 LastTickUtcMs = 0;
	int32 IdCounter = 0;

	FUwhDeskBanner Banner;
	TArray<FUwhDeskHapticPulse> PendingHaptics;
};
