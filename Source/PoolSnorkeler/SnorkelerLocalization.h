// Underwater Hockey - the language the menus and the HUD are drawn in (docs/localization.md).
//
// Ten languages, picked for where underwater hockey is played: English, French, Spanish, German, Dutch,
// Italian, Portuguese, Turkish, Japanese and Simplified Chinese. Every string the player can read lives in
// one table in SnorkelerLocalization.cpp, a row per string with a column per language, so a translation
// is reviewed next to its English source. The table is checked at compile time: rows in ESnorkelerText
// order, no empty cell.
//
// Deliberately not UE's FText / .locres pipeline: that needs a gather-and-compile step through the
// Localization Dashboard and binary .locres assets, while this project keeps everything as diffable C++
// with no new .uassets. The HUD already draws FString through Slate fonts, and the engine's Roboto
// composite falls back to its cooked DroidSansFallback face for Japanese and Chinese glyphs.
//
// The choice is saved in GameUserSettings.ini next to the venue and the player profile. Until the player
// picks one, the game follows the device language (FPlatformMisc::GetDefaultLanguage), English when the
// device language is not one of the ten.
#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "SnorkelerLocalization.generated.h"

/** The languages the game is translated into, in the order the LANGUAGE page shows them. The ini stores
    the language code (GetLanguageCode), never this index, so the order can change freely. */
UENUM(BlueprintType)
enum class ESnorkelerLanguage : uint8
{
	English,
	French,
	Spanish,
	German,
	Dutch,
	Italian,
	Portuguese,
	Turkish,
	Japanese,
	ChineseSimplified,
	Count UMETA(Hidden),
};

/** Every translated string. SnorkelerLocalization.cpp has one row per value, in this order. */
enum class ESnorkelerText : uint16
{
	// ---- teams, games, HUD ----------------------------------------------------------------------
	TeamWhite,
	TeamBlack,
	WhiteScores,
	BlackScores,
	SetupFreeSwim,
	SetupOneVOne,
	SetupThreeVThree,
	SetupSixVSix,
	/** Between the team pips on a game tile ("v"). */
	Versus,
	HudAir,
	HudSurfaceReadout,
	HudSurfaceWarning,
	HudFlick,
	HudGoal,
	HudGoalDetail,
	HudReady,
	HudReadyDetail,
	HudPlay,
	TouchSprint,
	TouchDive,
	TouchRise,
	TouchStick,
	/** Substitutions (docs/substitutions.md): the SUB BOOST bar, the bench prompt, the touch CALL SUB label
	    (a small top line and a big bottom line). */
	HudBoost,
	HudSubbedOff,
	HudSubbedOffDetail,
	HudSubCalled,
	/** {0} metres. */
	HudSubCalledDetail,
	HudSubOnTheWay,
	HudYoureUp,
	HudYoureUpDetail,
	TouchCallSubTop,
	TouchCallSubBottom,

	// ---- menu, shared ---------------------------------------------------------------------------
	MenuBack,
	MenuCurrent,
	MenuPlaying,
	MenuChangesApply,
	MenuChangesApplyCourtNext,

	// ---- home / pause page ----------------------------------------------------------------------
	HomeWordmarkTop,
	HomeWordmarkBottom,
	HomeEyebrow,
	HomeSubtitle,
	HomePaused,
	HomeResume,
	HomeEndGame,
	HomeEndGameArmed,
	HomeEndGameArmedDetail,
	HomeFreeSwimDetail,
	HomeFreeSwimCaption,
	HomeOneVOneDetail,
	HomeThreeVThreeDetail,
	HomeSixVSixDetail,
	HomeRestartDetail,
	HomeGameSettings,
	/** {0} venue, {1} formation. */
	HomeSettingsSummary,
	/** {0} venue, {1} formation, {2} game speed ("x0.50"), when the speed is not normal. */
	HomeSettingsSummarySpeed,
	HomePlayer,
	/** {0}, {1}, {2}: the list punctuation of the language. */
	SummaryList,

	// ---- GAME SETTINGS page ---------------------------------------------------------------------
	SettingsKeys,
	SettingsVenue,
	SettingsFormation,
	SettingsFormationDetail,
	SettingsLanguage,
	SettingsGameSpeed,
	/** The word beside the GAME SPEED value, sentence case. */
	GameSpeedNormal,
	GameSpeedSlow,
	GameSpeedFast,
	/** The same in capitals, for the in-game score caption ("3 v 3   SLOW MOTION x0.50"). */
	GameSpeedSlowCaption,
	GameSpeedFastCaption,
	VenueIndoor,
	VenueOutdoor,
	VenueBeach,
	VenueNight,
	VenueNatatorium,
	VenueIndoorShort,
	VenueOutdoorShort,
	VenueBeachShort,
	VenueNightShort,
	VenueNatatoriumShort,
	VenueIndoorDetail,
	VenueOutdoorDetail,
	VenueBeachDetail,
	VenueNightDetail,
	VenueNatatoriumDetail,
	/** Underwater signalling (docs/signals.md): the GAME SETTINGS row, the two modes with a line each,
	    and the two words the in-game caption pairs with the mode's name. They sit together here, with
	    the rest of the settings strings, rather than split across the HUD block above. */
	SettingsSignal,
	SettingsPool,
	Pool50m,
	Pool25m,
	Pool25mClubOnly,
	SettingsCourt,
	CourtStandard,
	CourtClub,
	CourtNextGame,
	SignalBuzzer,
	SignalBuzzerDetail,
	SignalPipe,
	SignalPipeDetail,
	HudSignalStart,
	HudSignalStop,
	/** Home menu: the two legal links (Privacy Policy, Terms of Use), which open the web page in Safari. */
	HomePrivacy,
	HomeTerms,

	// ---- LANGUAGE page --------------------------------------------------------------------------
	LanguageKeys,
	LanguageFollowingDevice,

	// ---- GRAPHICS page (docs/graphics_settings.md) ----------------------------------------------
	SettingsGraphics,
	GraphicsKeys,
	GraphicsPresetHeading,
	GraphicsPresetAuto,
	GraphicsPresetLow,
	GraphicsPresetMedium,
	GraphicsPresetHigh,
	GraphicsPresetUltra,
	GraphicsPresetCustom,
	GraphicsAutoPcDetail,
	GraphicsAutoPhoneDetail,
	GraphicsRenderScale,
	GraphicsFrameRate,
	GraphicsFrameRateDisplay,
	GraphicsFrameRateMax,
	GraphicsShadows,
	GraphicsWater,
	GraphicsPlayerDetail,
	GraphicsScenery,
	GraphicsLumen,
	GraphicsAntiAliasing,
	GraphicsVSync,
	GraphicsWindowMode,
	GraphicsResolution,
	GraphicsOff,
	GraphicsOn,
	GraphicsSimple,
	GraphicsFull,
	GraphicsMinimal,
	GraphicsValLow,
	GraphicsValMedium,
	GraphicsValHigh,
	GraphicsValUltra,
	GraphicsWindowFullscreen,
	GraphicsWindowBorderless,
	GraphicsWindowed,
	GraphicsKeepResolution,
	GraphicsRevertResolution,
	GraphicsAutoPickedDetail,
	GraphicsAutoEditorDetail,
	GraphicsRerunBenchmark,
	GraphicsBenchmarkMeasuring,
	GraphicsBenchmarkFailed,

	// ---- REPLAYS page & playback (docs/replays.md) ----------------------------------------------
	CoachReplays,
	ReplaysPageTitle,
	ReplaysPageNote,
	ReplaysNone,
	ReplaysWatch,
	ReplaysDelete,
	ReplaysDeleteConfirm,
	ReplaysLoadFailed,
	ReplaysInvalidFile,
	ReplaysTruncated,
	ReplaysLastMatch,
	HudReplayKeyHints,
	HudReplayNextEvent,

	// ---- PLAYER page ----------------------------------------------------------------------------
	PlayerKeys,
	PlayerBody,
	PlayerStickHand,
	BodyMale,
	BodyFemale,
	BodyMaleShort,
	BodyFemaleShort,
	BodyMaleDetail,
	BodyFemaleDetail,
	HandRight,
	HandLeft,
	HandRightShort,
	HandLeftShort,
	HandRightDetail,
	HandLeftDetail,
	PlayerPreferredPosition,
	PlayerNoTeamInFreeSwim,
	/** {0} formation. */
	PlayerTeamPlays,
	/** {0} position abbreviation. */
	PlayerPlays,
	PositionAny,
	PositionForward,
	PositionWing,
	PositionCentre,
	PositionBack,
	PositionAnyShort,
	PositionForwardShort,
	PositionWingShort,
	PositionCentreShort,
	PositionBackShort,
	PositionAnyDetail,
	PositionForwardDetail,
	PositionWingDetail,
	PositionCentreDetail,
	PositionBackDetail,
	PlayerSkills,
	StatSwim,
	StatSprint,
	StatFlick,
	StatBump,
	StatBreathHold,
	StatRecovery,

	// ---- camera rig (docs/camera_rig.md) --------------------------------------------------------
	SetupCameraRig,
	HomeCameraRigDetail,
	HomeCameraRigCaption,
	/** The touch AUTO button and the ZOOM slider label. */
	TouchAuto,
	TouchZoom,
	/** The rig HUD's readout labels and its AUTO TRACKING / MANUAL mode word. */
	HudRigBelt,
	HudRigPan,
	HudRigTilt,
	HudRigZoom,
	HudRigAutoOn,
	HudRigManual,
	/** Desktop key hints under the rig HUD when the touch controls are off. */
	HudRigKeyHints,

	// ---- coach mode (docs/coach_mode.md "In the app") ---------------------------------------------
	/** The home page's COACH tile, its detail and the caption where a game tile has its team pips. */
	SetupCoach,
	HomeCoachDetail,
	HomeCoachCaption,
	/** The PLAYBOOK page: title, the header note, and what it says when no play could be found / started. */
	CoachPageTitle,
	CoachPageNote,
	CoachNoPlays,
	CoachPlayFailed,
	/** The coach touch buttons (and the words the HUD draws on them). */
	TouchCoachPlay,
	TouchCoachPause,
	TouchCoachNext,
	TouchCoachReplay,
	TouchCoachSpeed,
	TouchCoachCamTop,
	TouchCoachCamFollow,
	/** Desktop key hints while the coach camera is up and the touch controls are off. */
	HudCoachKeyHints,

	// ---- scenario editor (docs/coach_mode.md) ----------------------------------------------------
	CoachNewScenario,
	CoachEdit,
	CoachOwnBadge,
	EditorTitle,
	EditorUndo,
	EditorAddWhite,
	EditorAddBlack,
	EditorTryIt,
	EditorSave,
	EditorExportSpec,
	EditorRemove,
	EditorDone,
	EditorBottom,
	EditorSurface,
	EditorHasPuck,
	EditorAttack,
	EditorFormation,
	EditorOpponents,
	EditorOppDefault,
	EditorOppPassive,
	EditorOppStatic,
	EditorBreath,
	EditorBreathReal,
	EditorBreathGenerous,
	EditorBreathOff,
	EditorRefs,
	EditorLength,
	EditorPos,
	EditorJob,
	EditorJobNormal,
	EditorJobHold,
	EditorJobGoTo,
	EditorJobChase,
	EditorJobCarry,
	EditorJobPass,
	EditorJobCustom,
	EditorTapPoint,
	EditorPassTo,
	EditorLaterPhasesKept,
	EditorUnsavedPrompt,
	EditorLeaveAnyway,
	EditorCancel,
	EditorSaveTitle,
	EditorSaveCopyTitle,
	EditorSaveNameHint,
	EditorSavedStatus,
	EditorSpecExported,
	EditorNeedSwimmers,
	EditorEmptyHint,
	EditorLoadError,
	EditorSaveError,
	EditorOwnLimitReached,
	EditorContinueDraft,
	MenuPagePrev,
	MenuPageNext,
	MenuPageOf,

	Count,
};

UCLASS()
class POOLSNORKELER_API USnorkelerLocalization : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** The language everything is drawn in: the saved choice, else the device language, else English. */
	UFUNCTION(BlueprintPure, Category = "Language") static ESnorkelerLanguage GetLanguage();
	/** The player has picked a language (otherwise the game follows the device). */
	UFUNCTION(BlueprintPure, Category = "Language") static bool HasChosenLanguage();
	/** Saves the choice and applies it from the next frame on (every string is looked up as it is drawn). */
	UFUNCTION(BlueprintCallable, Category = "Language") static void SetLanguage(ESnorkelerLanguage NewLanguage);
	/** Forgets the saved choice, so the game follows the device language again. */
	UFUNCTION(BlueprintCallable, Category = "Language") static void FollowDeviceLanguage();
	/** The device language mapped onto the ten, English when it is none of them. */
	UFUNCTION(BlueprintPure, Category = "Language") static ESnorkelerLanguage GetDeviceLanguage();

	/** The string in the current language. The pointer is to a static literal and never goes stale. */
	static const TCHAR* Get(ESnorkelerText Id);
	static const TCHAR* Get(ESnorkelerText Id, ESnorkelerLanguage InLanguage);
	/** The string in the current language with {0}, {1} ... replaced (FString::Format). */
	static FString Format(ESnorkelerText Id, const FStringFormatOrderedArguments& Args);

	/** "en", "fr" ... "zh-Hans": the ini token and the console name. */
	static const TCHAR* GetLanguageCode(ESnorkelerLanguage Language);
	/** The language's own name in capitals, for its tile ("FRANÇAIS", "日本語"). */
	static const TCHAR* GetNativeLabel(ESnorkelerLanguage Language);
	/** Language Of named in language In ("Spanisch" for Spanish in German). */
	static const TCHAR* GetLanguageName(ESnorkelerLanguage Of, ESnorkelerLanguage In);
	/** A code ("es", "pt-BR", "zh_Hans"), an English name ("spanish") or a native name ("español"),
	    case-insensitively. */
	static bool ParseLanguage(const FString& Text, ESnorkelerLanguage& OutLanguage);

private:
	/** Maps a BCP 47 / POSIX culture ("es-CO", "zh-Hant-TW", "pt_BR") by its primary subtag. */
	static bool LanguageFromCultureCode(const FString& CultureCode, ESnorkelerLanguage& OutLanguage);
};

/** Shorthand for USnorkelerLocalization::Get in the current language. */
inline const TCHAR* SnkText(ESnorkelerText Id)
{
	return USnorkelerLocalization::Get(Id);
}
