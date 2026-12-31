// Underwater Hockey - player controller that owns the on-screen touch controls (iPhone / iPad, and the
// Windows editor with snorkeler.TouchControls 1).
//
// Why a controller and not the pawn: touches are a *screen* concern, they outlive any one pawn, and
// the pawn is already the busiest file in the project. The controller tracks the raw touch points,
// turns them into a floating thumbstick + a look drag + four buttons, and feeds the result straight
// back into the pawn's own Enhanced Input actions with InjectInputVectorForAction - so every touch
// goes down exactly the same code path as the keyboard and the gamepad (including the stick button's
// Started / Triggered / Completed chain, which is what makes the 0.5 s flick hold work). Nothing
// here duplicates gameplay logic.
//
// ASnorkelerHUD draws the overlay from GetTouchState(); the controller never draws anything.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
// ECoachCameraMode is a UENUM parameter of SetCoachCamera, so UHT needs the whole type.
#include "CoachCameraPawn.h"
#include "UwhReplaySubsystem.h"
#include "UwhScenarioEditorUI.h"
#include "SnorkelerPlayerController.generated.h"

class ASnorkelerCharacter;
class ASnorkelerCameraRigPawn;
class UInputAction;
class UEnhancedInputLocalPlayerSubsystem;

/** The on-screen buttons, in the order they are laid out up the right edge. */
UENUM(BlueprintType)
enum class ESnorkelerTouchButton : uint8
{
	Dive    UMETA(DisplayName = "DIVE (hold to descend)"),
	Rise    UMETA(DisplayName = "RISE (hold to ascend)"),
	Stick   UMETA(DisplayName = "STICK (tap = bump, hold = flick)"),
	View    UMETA(DisplayName = "VIEW (first / third person)"),
	Menu    UMETA(DisplayName = "MENU (game setup)"),
	/** CAMERA RIG only (docs/camera_rig.md): takes STICK's spot; DIVE / RISE / STICK / VIEW get radius 0. */
	Auto    UMETA(DisplayName = "AUTO (track the puck)"),
	/** Coach camera only (docs/coach_mode.md "In the app"): a row along the bottom-right; the swimmer's
	    DIVE / RISE / STICK / VIEW get radius 0 while it is up. Each is an action on press, not a held control. */
	CoachReplay  UMETA(DisplayName = "REPLAY (stage the play again)"),
	CoachPlay    UMETA(DisplayName = "PLAY / PAUSE"),
	CoachNext    UMETA(DisplayName = "NEXT (step to the next phase)"),
	CoachSpeed   UMETA(DisplayName = "SPEED (x1 / x0.5 / x0.25)"),
	CoachCamera  UMETA(DisplayName = "CAMERA (top / follow)"),
	/** Opens the Ref Desk (docs/tournament_manager.md). Under MENU, top-left; radius 0 in the rig and coach camera. */
	Ref     UMETA(DisplayName = "REF (open the Ref Desk)"),
	Count   UMETA(Hidden),
};

/** One on-screen button, in viewport pixels, as the HUD needs to draw it. */
USTRUCT(BlueprintType)
struct FSnorkelerTouchButtonState
{
	GENERATED_BODY()

	/** Centre in viewport pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") FVector2D Centre = FVector2D::ZeroVector;
	/** Radius in viewport pixels (already multiplied by the UI scale). */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") float Radius = 0.f;
	/** A finger is on it right now. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bPressed = false;
	UPROPERTY(BlueprintReadOnly, Category = "Touch") ESnorkelerTouchButton Button = ESnorkelerTouchButton::Dive;
};

/** Which page of the home menu is showing. */
UENUM(BlueprintType)
enum class ESnorkelerMenuPage : uint8
{
	/** RESUME, the four game setups, SETTINGS. */
	Main,
	/** GAME SETTINGS: VENUE (indoor / outdoor / beach) and FORMATION (3 v 3 / 6 v 6), the LANGUAGE chip, BACK. */
	Settings,
	/** PLAYER: BODY / STICK HAND and PREFERRED POSITION (docs/player_profile.md), then BACK. */
	Player,
	/** LANGUAGE, under GAME SETTINGS: one tile per language (docs/localization.md); BACK returns to GAME SETTINGS. */
	Language,
	/** PLAYBOOK, from the COACH tile: one tile per play in Content/Playbook (docs/coach_mode.md "In the app"). */
	Coach,
	/** GRAPHICS, under GAME SETTINGS (docs/graphics_settings.md); BACK returns to GAME SETTINGS. */
	Graphics,
	/** REPLAYS, under COACH (docs/replays.md); BACK returns to COACH. */
	Replays,
};

/** FSnorkelerMenuItem::Action values. 0..4 are EUwhGameSetup values; everything else is listed here.
    A plain (non-UENUM) enum so it converts to the int32 Action field without casts. Each choice group
    owns a block of ten, so a group can grow without renumbering the next. */
enum ESnorkelerMenuAction : int32
{
	SnorkelerMenuAction_Resume = -1,
	SnorkelerMenuAction_OpenSettings = 100,
	SnorkelerMenuAction_Back = 101,
	/** Home page: the PLAYER page. */
	SnorkelerMenuAction_OpenPlayer = 102,
	/** Pause menu: END GAME. The first press arms it, a second within a few seconds ends the game. */
	SnorkelerMenuAction_EndGame = 103,
	/** GAME SETTINGS: the LANGUAGE page. */
	SnorkelerMenuAction_OpenLanguage = 104,
	/** SnorkelerMenuAction_VenueFirst + EUwhVenue value. */
	SnorkelerMenuAction_VenueFirst = 200,
	/** SnorkelerMenuAction_BodyFirst + ESnorkelerBodyType value (300 male, 301 female). */
	SnorkelerMenuAction_BodyFirst = 300,
	/** SnorkelerMenuAction_HandFirst + ESnorkelerHandedness value (310 right, 311 left). */
	SnorkelerMenuAction_HandFirst = 310,
	/** SnorkelerMenuAction_PositionFirst + EUwhPreferredPosition value (320 any .. 324 back). */
	SnorkelerMenuAction_PositionFirst = 320,
	/** SnorkelerMenuAction_FormationFirst + EUwhFormation value (330 3-3 .. 334 2-2-2). */
	SnorkelerMenuAction_FormationFirst = 330,
	/** GAME SETTINGS: the GAME SPEED slider. Its value comes from where it is pressed, not from the action. */
	SnorkelerMenuAction_GameSpeed = 340,
	/** SnorkelerMenuAction_LanguageFirst + ESnorkelerLanguage value (350 English .. 359 Chinese). */
	SnorkelerMenuAction_LanguageFirst = 350,
	/** GAME SETTINGS: toggles the underwater signal between the electronic buzzer and the deck
	    referee's pipe (docs/signals.md). There are only two, so the row is a toggle, not a page. */
	SnorkelerMenuAction_Signal = 360,
	/** GAME SETTINGS: toggles the court size between STANDARD (25x15 m) and CLUB (21x12 m). */
	SnorkelerMenuAction_Court = 361,
	SnorkelerMenuAction_Pool = 362,
	/** Home menu: the PRIVACY POLICY / TERMS OF USE chips open the app's web page in the system browser. */
	SnorkelerMenuAction_OpenPrivacy = 370,
	SnorkelerMenuAction_OpenTerms = 371,
	/** Home page: the COACH tile, which opens the PLAYBOOK page. */
	SnorkelerMenuAction_OpenCoach = 105,
	/** GRAPHICS page (docs/graphics_settings.md): free block 380..399. */
	SnorkelerMenuAction_OpenGraphics = 380,
	SnorkelerMenuAction_GraphicsPresetAuto = 381,
	SnorkelerMenuAction_GraphicsPresetLow = 382,
	SnorkelerMenuAction_GraphicsPresetMedium = 383,
	SnorkelerMenuAction_GraphicsPresetHigh = 384,
	SnorkelerMenuAction_GraphicsPresetUltra = 385,
	SnorkelerMenuAction_GraphicsRenderScale = 386,
	SnorkelerMenuAction_GraphicsFrameRate = 387,
	SnorkelerMenuAction_GraphicsShadows = 388,
	SnorkelerMenuAction_GraphicsWater = 389,
	SnorkelerMenuAction_GraphicsPlayerDetail = 390,
	SnorkelerMenuAction_GraphicsScenery = 391,
	SnorkelerMenuAction_GraphicsLumen = 392,
	SnorkelerMenuAction_GraphicsAntiAliasing = 393,
	SnorkelerMenuAction_GraphicsVSync = 394,
	SnorkelerMenuAction_GraphicsWindowMode = 395,
	SnorkelerMenuAction_GraphicsResolution = 396,
	SnorkelerMenuAction_GraphicsConfirmResolution = 397,
	SnorkelerMenuAction_GraphicsRevertResolution = 398,
	SnorkelerMenuAction_GraphicsRerunBenchmark = 399,
	/** PLAYBOOK: SnorkelerMenuAction_PlayFirst + index into the scanned play list (400 .. 499). */
	SnorkelerMenuAction_PlayFirst = 400,
	SnorkelerMenuAction_PlayLast = 499,
	/** REPLAYS (docs/replays.md): free block 500..689. */
	SnorkelerMenuAction_OpenReplays = 500,
	SnorkelerMenuAction_WatchLastReplay = 501,
	SnorkelerMenuAction_ReplayWatchFirst = 510,
	SnorkelerMenuAction_ReplayWatchLast = 599,
	SnorkelerMenuAction_ReplayDeleteFirst = 600,
	SnorkelerMenuAction_ReplayDeleteLast = 689,
	/** SCENARIO EDITOR (docs/coach_mode.md): free block 700..899. */
	SnorkelerMenuAction_ContinueDraft = 699,
	SnorkelerMenuAction_NewScenario = 700,
	SnorkelerMenuAction_CoachEditFirst = 701,
	SnorkelerMenuAction_CoachEditLast = 799,
	SnorkelerMenuAction_CoachDeleteFirst = 800,
	SnorkelerMenuAction_CoachDeleteLast = 899,
	SnorkelerMenuAction_CoachPagePrev = 900,
	SnorkelerMenuAction_CoachPageNext = 901,
	SnorkelerMenuAction_ReplayPagePrev = 902,
	SnorkelerMenuAction_ReplayPageNext = 903,
};

/** How ASnorkelerHUD draws a menu item. */
UENUM(BlueprintType)
enum class ESnorkelerMenuItemStyle : uint8
{
	/** Home page game tile: big label, wrapped detail, team pips along the bottom. */
	GameTile,
	/** Settings / player choice: optional art on top (venue swatch, formation dots), label and detail. */
	ChoiceTile,
	/** Slim row: small label, the current value underneath, a chevron. */
	Row,
	/** The filled, accent-coloured main action (RESUME). */
	Primary,
	/** Outlined destructive action (END GAME); filled while bCurrent (armed). */
	Danger,
	/** BACK chip at the top-left of a sub-page. */
	Back,
	/** Full-width slider (GAME SPEED): label and value on the left, a draggable track with value marks. */
	Slider,
};

/** Optional picture on a ChoiceTile. */
UENUM(BlueprintType)
enum class ESnorkelerMenuArt : uint8
{
	None,
	/** Colour bands of the venue; ArtValue is an EUwhVenue. */
	Venue,
	/** Rows of dots, forwards at the top; ArtValue is an EUwhFormation. */
	Formation,
};

/** One tile, row or button of the menu, in viewport pixels. */
USTRUCT(BlueprintType)
struct FSnorkelerMenuItem
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Label;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Detail;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D Centre = FVector2D::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D HalfSize = FVector2D::ZeroVector;
	/** An ESnorkelerMenuAction: -1 resume, 0..4 an EUwhGameSetup, 100 settings, 101 back, 200+ a venue,
	    300+ a body type, 310+ a stick hand, 320+ a preferred position, 330+ a formation. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") int32 Action = -1;
	/** The setup being played / the choice in use right now (for Danger: armed). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") bool bCurrent = false;
	/** Pill drawn in the top-right corner of a bCurrent tile ("PLAYING", "CURRENT"). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Badge;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") ESnorkelerMenuItemStyle Style = ESnorkelerMenuItemStyle::ChoiceTile;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") ESnorkelerMenuArt Art = ESnorkelerMenuArt::None;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") int32 ArtValue = 0;
	/** GameTile: team pips along the bottom, the player's side first (the first pip is "you"). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") int32 PipsOwnTeam = 0;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") int32 PipsOtherTeam = 0;
	/** Small words after the pips ("solo practice"). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString PipsCaption;
	/** GameTile: ring the first own-team pip as "you". Off for CAMERA RIG, where the player films and swims for nobody. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") bool bPipsShowYou = true;
	/** Slider: the value, its range, and the track's left / right ends in viewport pixels. The controller
	    hit-tests and the HUD draws against the same ends, so the thumb is always under the finger. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float SliderValue = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float SliderMin = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float SliderMax = 1.f;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float SliderTrackLeft = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float SliderTrackRight = 0.f;
	/** Slider: a value mark (and its label) every this much. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float SliderMarkStep = 0.f;
	/** Slider: value from which the accent fill starts (1.0 for GAME SPEED; SliderMin for graphics sliders). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float SliderAnchorValue = 1.f;
	/** Slider: formatted value text when non-empty (falls back to x%.2f for GAME SPEED). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString SliderValueText;
	/** Slider: explicit mark labels spaced evenly along the track when non-empty. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") TArray<FString> SliderMarkLabels;
};

/** A section heading on a menu page ("VENUE"), left-aligned; Anchor is its left edge and vertical centre. */
USTRUCT(BlueprintType)
struct FSnorkelerMenuHeading
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Text;
	/** Plain-case explanation drawn after the heading ("Your team in 3 v 3 and 6 v 6"). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Detail;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D Anchor = FVector2D::ZeroVector;
};

/** One value on the PLAYER page's skill strip. */
USTRUCT(BlueprintType)
struct FSnorkelerMenuStat
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Label;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Value;
};

/** The menu as ASnorkelerHUD draws it. Laid out by the controller, which also hit-tests it. Every
    position is in viewport pixels; text anchors are left edge + vertical centre unless noted. */
USTRUCT(BlueprintType)
struct FSnorkelerMenuState
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Menu") bool bOpen = false;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") ESnorkelerMenuPage Page = ESnorkelerMenuPage::Main;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") TArray<FSnorkelerMenuItem> Items;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") TArray<FSnorkelerMenuHeading> Headings;
	/** Small caps line above the title ("PAUSED"). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Eyebrow;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D EyebrowAnchor = FVector2D::ZeroVector;
	/** Title; TitleAccent, when set, is a second line in the accent colour (the home wordmark). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Title;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString TitleAccent;
	/** Top-left of the title's first line. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D TitleAnchor = FVector2D::ZeroVector;
	/** Title size, pt. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float TitleSize = 24.f;
	/** Widest the title (both lines), the eyebrow and the subtitle may be, viewport px; 0 = no limit. The HUD
	    shrinks the title to fit (a translated wordmark can be twice as long) before it ellipsises. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float TitleMaxWidth = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Subtitle;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D SubtitleAnchor = FVector2D::ZeroVector;
	/** Right-aligned header note; NoteAnchor is its RIGHT edge and vertical centre. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FString Note;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D NoteAnchor = FVector2D::ZeroVector;
	/** Pause menu: the score line. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") bool bShowScore = false;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") int32 ScoreWhite = 0;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") int32 ScoreBlack = 0;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") bool bPlayerIsWhite = true;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D ScoreAnchor = FVector2D::ZeroVector;
	/** PLAYER page: this game's skill profile, drawn as one strip. */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") TArray<FSnorkelerMenuStat> Stats;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D StatsTopLeft = FVector2D::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Menu") FVector2D StatsSize = FVector2D::ZeroVector;
	/** Viewport pixels per point (ASnorkelerPlayerController::GetPointScale). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") float PointScale = 1.f;
	/** Gamepad focus: the index into Items the D-pad / left stick has selected, INDEX_NONE when the menu is
	    being used by touch or mouse (the HUD then draws no focus ring). */
	UPROPERTY(BlueprintReadOnly, Category = "Menu") int32 FocusIndex = INDEX_NONE;
};

/** Everything ASnorkelerHUD needs to draw the touch overlay. Rebuilt every PlayerTick, all in
    viewport pixels so the HUD can draw it without knowing any of the tunables. */
USTRUCT(BlueprintType)
struct FSnorkelerTouchState
{
	GENERATED_BODY()

	/** False on desktop unless snorkeler.TouchControls 1; the HUD then draws no overlay at all. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bEnabled = false;

	// ---- floating move stick (left side) ------------------------------------
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bStickActive = false;
	/** Where the finger first landed - the stick floats to the thumb rather than sitting still. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") FVector2D StickAnchor = FVector2D::ZeroVector;
	/** Current thumb position, already clamped into StickRadius of the anchor. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") FVector2D StickThumb = FVector2D::ZeroVector;
	/** Radius of the base ring in viewport pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") float StickRadius = 0.f;
	/** The deflection actually injected into IA_Move: X = right, Y = forward, each -1..1. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") FVector2D StickValue = FVector2D::ZeroVector;
	/** The stick is past SprintThreshold, so IA_Sprint is being injected too. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bSprinting = false;

	// ---- look drag (right side) ---------------------------------------------
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bLookActive = false;
	UPROPERTY(BlueprintReadOnly, Category = "Touch") FVector2D LookPoint = FVector2D::ZeroVector;

	// ---- buttons -------------------------------------------------------------
	/** Always ESnorkelerTouchButton::Count entries, in enum order. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") TArray<FSnorkelerTouchButtonState> Buttons;

	/** 0..1 of the way to ASnorkelerCharacter::FlickHoldTime while the STICK button is held, so the
	    HUD can draw the filling arc that tells the player when a release becomes a flick. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") float StickHoldFraction = 0.f;

	/** The finger holding STICK has slid past FlickAimDeadZone and its horizontal drag is turning the
	    view (flick aim); StickAimPoint is where that finger is now. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bStickAiming = false;
	UPROPERTY(BlueprintReadOnly, Category = "Touch") FVector2D StickAimPoint = FVector2D::ZeroVector;

	/** A STICK press right now would take the puck off the swimmer carrying it
	    (ASnorkelerCharacter::CanStealNow), so the HUD outlines the button green. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bStealAvailable = false;

	/** The human is subbed off (docs/substitutions.md): STICK is the CALL SUB button... */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bStickCallsSub = false;
	/** ...and a press right now would call the stand-in back (false once it is already on its way). */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bSubCallAvailable = false;

	/** The pawn is on auto-pilot (a dead-ball restart): input is being ignored, so the HUD greys the
	    "active" tint out rather than lying about what the buttons are doing. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bAutoPilot = false;

	// ---- camera rig (docs/camera_rig.md) ---------------------------------------
	/** The possessed pawn is the belt camera rig: the HUD draws AUTO and the ZOOM slider instead of the
	    swimmer's cluster (those buttons have radius 0), and none of the swimmer flags above mean anything. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") bool bCameraRig = false;
	/** AUTO is on (ASnorkelerCameraRigPawn::IsAutoTracking), so the button is lit. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") bool bAutoTracking = false;
	/** The vertical ZOOM track's centre line, top (3x) to bottom (1x), viewport pixels; zero-length off the rig. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") FVector2D ZoomTrackTop = FVector2D::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") FVector2D ZoomTrackBottom = FVector2D::ZeroVector;
	/** The track's touch target width, viewport pixels (the drawn track is narrower). */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") float ZoomTrackWidth = 0.f;
	/** 0..1 up the track: 0 = 1x at the bottom, 1 = MaxZoom at the top. The rig's own zoom when no finger holds it. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") float ZoomFraction = 0.f;
	/** A finger is on the slider right now. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") bool bZoomActive = false;
	/** The zoom at the top of the track (FSnorkelerRigStatus::MaxZoom), for the "3x" end label. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Camera rig") float MaxZoom = 3.f;

	// ---- coach camera (docs/coach_mode.md "In the app") ------------------------------
	/** The coach camera is possessed: the HUD draws the coach row instead of the swimmer's cluster. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Coach") bool bCoachControls = false;
	/** The play is moving (started, not paused, not over), so the middle button offers PAUSE. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Coach") bool bCoachRunning = false;
	/** Play speed, for the SPEED button's "x0.5". */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Coach") float CoachSpeed = 1.f;
	/** The camera is in Follow (else Overhead), for the CAMERA button's word. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Coach") bool bCoachFollowCam = false;

	/** Viewport pixels per 1280x720 reference pixel. Only the look drag and the flick-aim dead zone are
	    still measured in these, so the look feel is unchanged. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") float UiScale = 1.f;
	/** Viewport pixels per point (ASnorkelerPlayerController::GetPointScale); every button size is in points. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") float PointScale = 1.f;

	// ---- snorkeler.TouchDebug -------------------------------------------------
	/** Draw where the engine says each finger is, so a coordinate-space mismatch is visible on device. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") bool bDebug = false;
	/** Every tracked finger this frame, after TouchLocationScale, in viewport pixels. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") TArray<FVector2D> DebugFingers;
	/** Where the most recent finger landed: raw engine location, and after TouchLocationScale. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") FVector2D DebugLastRaw = FVector2D(-1.0, -1.0);
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") FVector2D DebugLastScaled = FVector2D(-1.0, -1.0);
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") FVector2D DebugViewport = FVector2D::ZeroVector;
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") FVector2D DebugTouchScale = FVector2D(1.0, 1.0);
	/** Flat cm from my stick point to the nearest puck another swimmer carries (-1 = none), the steal
	    radius it is compared against, and whether I count as on the bottom (a steal needs both). */
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") float DebugStealDistance = -1.f;
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") float DebugStealRadius = 0.f;
	UPROPERTY(BlueprintReadOnly, Category = "Touch|Debug") bool bDebugAtBottom = false;
};

/** Safe-area insets in viewport pixels. Plain struct on purpose - no reflection, no allocation; it
    is only ever a return value. */
struct FSnorkelerSafeArea
{
	float Left = 0.f;
	float Top = 0.f;
	float Right = 0.f;
	float Bottom = 0.f;
};

/** What a tracked finger is doing. Decided once, when it lands, and kept until it lifts - so
    dragging the look finger over a button does not press it, and dragging the stick finger into the
    right half does not turn it into a look. */
enum class ESnorkelerTouchRole : uint8
{
	None,
	MoveStick,
	Look,
	Button,
	/** CAMERA RIG: the finger on the vertical ZOOM track; its Y sets the zoom directly (not a button, not a look). */
	ZoomSlider,
	/** Coach camera only: a SECOND finger on the right half, whose vertical drag is the zoom. It is
	    never handed out while an ordinary swimmer is possessed, so the swimming scheme is unchanged. */
	CoachZoom,
};

/** One tracked finger. Plain struct, file scope rather than nested in the UCLASS so UHT never has
    to think about it. */
struct FSnorkelerTouchPoint
{
	int32 FingerIndex = INDEX_NONE;
	ESnorkelerTouchRole Role = ESnorkelerTouchRole::None;
	ESnorkelerTouchButton Button = ESnorkelerTouchButton::Dive;
	/** Where it landed. For the move stick this is the anchor the deflection is measured from. */
	FVector2D Anchor = FVector2D::ZeroVector;
	FVector2D Current = FVector2D::ZeroVector;
	/** Position at the end of the previous tick; the look drag is the difference. */
	FVector2D Previous = FVector2D::ZeroVector;
	/** InjectTouchInput has fed this finger to Enhanced Input at least once. */
	bool bInjected = false;
	/** STICK finger only: it has slid past FlickAimDeadZone, so its horizontal drag now aims. */
	bool bAiming = false;
	/** The finger lifted before it was ever injected (a tap shorter than a frame). The point is kept
	    for exactly one InjectTouchInput so the press still reaches the pawn, then dropped. */
	bool bReleasePending = false;
};

/** One play on the PLAYBOOK page. File is the name under Content/Playbook, as LoadPlayFromFile takes it.
    File scope and unreflected, like FSnorkelerTouchPoint. */
struct FSnorkelerCoachPlayEntry
{
	FString File;
	FString Filename;
	FString FullPath;
	FString Title;
	FString Description;
	bool bIsOwn = false;
};

/**
 * Player controller with the touch control scheme. Set as ASnorkelerGameMode's PlayerControllerClass.
 *
 * Layout in landscape (see docs/touch_controls.md for the diagram):
 *   - left LeftSplitFraction of the screen: a floating virtual thumbstick -> IA_Move (+ IA_Sprint
 *     once the deflection passes SprintThreshold, because there is no fourth finger for a sprint
 *     button on a phone);
 *   - the rest: a free look drag -> IA_Look;
 *   - bottom-right, a thumb cluster: a large STICK button (IA_Stick - tap bumps, hold past FlickHoldTime
 *     and release flicks) where the right thumb rests, with DIVE (IA_Descend, held) to its left and
 *     RISE (IA_Ascend, held) above it;
 *   - VIEW top-right (IA_ToggleView) and MENU top-left, 48 pt each;
 *   - REF under MENU, the same size: opens the Ref Desk, the officiating mode (docs/tournament_manager.md).
 *
 * All four buttons, the stick and the look can be held at once (MaxTouchPoints fingers).
 */
UCLASS()
class POOLSNORKELER_API ASnorkelerPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	ASnorkelerPlayerController();

	virtual void BeginPlay() override;
	virtual void SetupInputComponent() override;
	virtual void PlayerTick(float DeltaTime) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** What the HUD draws. Valid every frame; bEnabled is false when there are no touch controls.
	    Deliberately not a UFUNCTION: UHT will not take a reference return type, and copying the
	    button array once per frame for Blueprint's benefit would be silly when nothing needs it. */
	const FSnorkelerTouchState& GetTouchState() const { return TouchState; }
	UFUNCTION(BlueprintPure, Category = "Touch") bool AreTouchControlsEnabled() const { return bTouchControlsEnabled; }

	/** The game setup menu (Free swim / 1v1 / 3v3 / 6v6 and Resume), for the HUD. */
	const FSnorkelerMenuState& GetMenuState() const { return MenuState; }
	/** Console `ToggleMenu`, the M key, gamepad Start and the touch MENU button. The menu cannot be
	    closed before a game has been chosen. */
	UFUNCTION(Exec, BlueprintCallable, Category = "Menu") void ToggleMenu();
	UFUNCTION(BlueprintCallable, Category = "Menu") void OpenMenu();
	UFUNCTION(BlueprintCallable, Category = "Menu") void CloseMenu();
	/** Opens the menu on its SETTINGS page (key 5 on the home page, or the SETTINGS tile). */
	UFUNCTION(BlueprintCallable, Category = "Menu") void OpenSettings();
	/** Opens the menu on its GRAPHICS page (GAME SETTINGS -> GRAPHICS chip or key 8). */
	UFUNCTION(Exec, BlueprintCallable, Category = "Menu") void OpenGraphics();

	/** Console: `Venue indoor` / `Venue outdoor` / `Venue beach`. Applies now and is remembered. */
	UFUNCTION(Exec) void Venue(const FString& VenueName);
	/** Console: `Court standard` / `Court club`. Remembered; takes effect next game if a match is running. */
	UFUNCTION(Exec) void Court(const FString& SizeName);
	/** Console: `PlayerBody male` / `PlayerBody female`. Applies now and is remembered (USnorkelerPlayerProfile). */
	UFUNCTION(Exec) void PlayerBody(const FString& BodyName);
	/** Console: `PlayerHand right` / `PlayerHand left`. */
	UFUNCTION(Exec) void PlayerHand(const FString& HandName);
	/** Console: `PlayerPosition any|forward|wing|centre|back`. */
	UFUNCTION(Exec) void PlayerPosition(const FString& PositionName);
	/** Console: `PlayerFormation 2-3-1` (3-3, 2-3-1, 3-2-1, 3-1-2, 2-2-2). */
	UFUNCTION(Exec) void PlayerFormation(const FString& FormationName);
	/** Console: `Language fr` / `Language japanese` / `Language auto` (follow the device again). Applies now
	    and is remembered (USnorkelerLocalization). */
	UFUNCTION(Exec) void Language(const FString& LanguageName);
	/** Console: `GameSpeed 0.5` (or `x0.5`): slow motion down to 0.25, up to 1.5, 1 is normal. Saved. */
	UFUNCTION(Exec) void GameSpeed(const FString& SpeedText);
	UFUNCTION(Exec) void Graphics(const FString& PresetName = TEXT(""));
	UFUNCTION(Exec) void GraphicsScale(const FString& ScaleText = TEXT(""));
	UFUNCTION(Exec) void GraphicsFps(const FString& FpsText = TEXT(""));
	/** Console, Development builds only (docs/app_store_assets.md 5.2): `PhotoMode dive|mask|flick|six|goal|venues|player|setup`
	    stages one store-screenshot moment - game setup, venue, a scenario through USimScenarioLibrary
	    (bots placed, the puck on the human's stick), the human's spot and view, slow motion - and
	    switches the touch crosshairs off; `PhotoMode off` restores speed x1 and the crosshairs;
	    `PhotoMode list` prints the shots. Presentation only; a no-op in Shipping. */
	UFUNCTION(Exec) void PhotoMode(const FString& ShotName);
	/** PhotoMode's automated variant (`PhotoMode dive auto [scale=3.28]`, or the same text in
	    `<Saved>/photoshot.txt` at launch): after staging, a per-shot script performs the action
	    (dive, flick, bump) and takes HUD-inclusive engine screenshots at real-time offsets into
	    Saved/Screenshots/<Platform>/photo_<shot>_<n>.png, so a shot can be taken and pulled off a
	    phone from the Mac without touching it. Development builds only. */
	void TickPhotoAuto();
	/** True from a PhotoMode shot until `PhotoMode off`: the HUD then skips the SLOW MOTION caption, the
	    signal caption and the fading PLAY! banner, which would sit in every store screenshot. */
	bool IsPhotoSession() const { return bPhotoSession; }
	bool bPhotoSession = false;
	/** While a shot script runs: keep the human off auto-pilot (a goal would otherwise send it to the wall). */
	bool bPhotoHoldHuman = false;
	TArray<TPair<double, FString>> PhotoAutoSteps;
	double PhotoAutoStart = 0.0;
	int32 PhotoAutoNext = 0;
	FString PhotoAutoShot;
	/** Console: `EndGame` - END GAME without the confirmation tap. */
	UFUNCTION(Exec) void EndGame();
	/** This world's ASnorkelerVenue, spawned on first use. Null in a render-less process. */
	class ASnorkelerVenue* GetVenueActor();

	/** Safe-area insets for a viewport of this size, in viewport pixels: the platform's own title-safe
	    padding (the Dynamic Island / home indicator on an iPhone) scaled from display pixels into
	    viewport pixels, with FallbackFraction of each dimension as a floor so there is always a
	    margin on a desktop monitor, which reports no safe zone at all. Static and cached, so the HUD
	    can call it for the scoreboard without going through a controller cast. */
	static FSnorkelerSafeArea GetSafeAreaPadding(int32 ViewportX, int32 ViewportY, float FallbackFraction);
	/** Changes whenever GetSafeAreaPadding sees the platform insets change at runtime (Android re-reads
	    them twice a second: a cutout moves to the other edge when the phone is turned over). */
	static uint32 GetSafeAreaRevision();

	/** Viewport pixels per point. On iOS it is measured from the game view's frame (which is in points),
	    so 11 pt text is 11 pt on every iPhone whatever r.MobileContentScaleFactor renders at; elsewhere
	    it treats the window as an 874 x 402 pt phone (min(X / 874, Y / 402), clamped). Cached. */
	static float GetPointScale(int32 ViewportX, int32 ViewportY);
	/** The safe area every piece of UI lays out in: the platform's insets (GetSafeAreaPadding with no
	    fallback) floored at 16 pt left / right and 10 pt top / bottom, in viewport pixels. */
	static FSnorkelerSafeArea GetUiSafeArea(int32 ViewportX, int32 ViewportY);
	// ---- coach mode (docs/coach_mode.md "Part 2") ----------------------------
	/**
	 * Hand the view to the coach camera, or (Off) give it back.
	 *
	 * The human's pawn is PARKED exactly the way the headless harness parks it (SimHarness.cpp
	 * "4. the human"): bSpectator on, hidden, collision off, auto-pilot cleared - so no roster, no
	 * formation and no threat scan sees it while the demo runs - and the controller possesses an
	 * ACoachCameraPawn spawned lazily on the first call. Off restores every flag it changed, then
	 * re-possesses the swimmer; the camera pawn stays around (hidden and in Off) for the next call.
	 *
	 * Nothing here runs unless it is called: an ordinary match never touches any of it.
	 */
	UFUNCTION(BlueprintCallable, Category = "Coach|Camera") void SetCoachCamera(ECoachCameraMode Mode);
	/** The camera pawn, or null if SetCoachCamera has never been called. */
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") ACoachCameraPawn* GetCoachCamera() const { return CoachCamera; }
	/** The coach camera is the possessed pawn right now (so the HUD can swap its overlay). */
	UFUNCTION(BlueprintPure, Category = "Coach|Camera") bool IsCoachCameraActive() const;

	/** The menu's coach session (docs/coach_mode.md "In the app"): the COACH setup, the play loaded for
	    White and staged, the coach camera overhead. False (menu left open with the reason) if it fails. */
	bool StartCoachPlay(int32 PlayIndex);
	/** Load and run an in-memory coach play JSON (used by the Scenario Editor's TRY IT). */
	bool StartCoachPlayFromJson(EUwhTeam Team, const FString& Json, bool bFromEditor, FString& OutError);
	/** Open the COACH / PLAYBOOK menu page directly (used when closing the Scenario Editor). */
	void OpenCoachPlaybookMenu();
	/** Return from TRY IT playback directly to the Scenario Editor with the same layout & undo stack. */
	void ReturnToScenarioEditor();
	FUwhScenarioEditorUI& GetScenarioEditor() { return ScenarioEditor; }
	const FUwhScenarioEditorUI& GetScenarioEditor() const { return ScenarioEditor; }
	bool IsScenarioEditorOpen() const { return ScenarioEditor.IsOpen(); }
	bool IsCoachPlayFromEditor() const { return bCoachPlayFromEditor; }
	/** Ends a coach session started from the menu: play unloaded, world unfrozen, swimmer handed back and
	    un-parked, the saved GAME SPEED re-applied. A no-op when none is running. */
	void LeaveCoachMode();
	/** The coach row's actions, shared by the touch buttons and the desktop keys. */
	UFUNCTION(Exec, BlueprintCallable, Category = "Coach") void CoachPlayPause();
	UFUNCTION(Exec, BlueprintCallable, Category = "Coach") void CoachNext();
	UFUNCTION(Exec, BlueprintCallable, Category = "Coach") void CoachReplay();
	UFUNCTION(Exec, BlueprintCallable, Category = "Coach") void CoachCycleSpeed();
	UFUNCTION(Exec, BlueprintCallable, Category = "Coach") void CoachCycleCamera();
	UFUNCTION(Exec, BlueprintCallable, Category = "Coach") void CoachNextEvent();
	UFUNCTION(Exec, BlueprintCallable, Category = "Coach") void CoachPrevEvent();
	/** Load and play a saved replay under the coach camera (docs/replays.md). */
	bool StartReplayPlayback(const FString& FilenameOrPath, bool bAllowAbsolutePath, FString& OutError);
	/** Automated replay verification test (dev builds only): record 6v6, play back, measure error, controls, leave, new match. */
	UFUNCTION(Exec) void ReplaySmokeTest(const FString& Options = TEXT(""));
	/** Timeline scrubber & next-event button rects set by HUD during replay playback for click/touch seeking. */
	FBox2D ReplayScrubRect = FBox2D(ForceInit);
	FBox2D ReplayEventBtnRect = FBox2D(ForceInit);
	FBox2D ReplayLeaveBtnRect = FBox2D(ForceInit);
	/** EDIT button rect set by HUD during TRY IT coach playback to jump back into the Scenario Editor. */
	FBox2D CoachEditBtnRect = FBox2D(ForceInit);
	/** Automated scenario-editor verification test (dev builds only): build, save, reload, run, check cm error, edit shipped copy, clean up, quit. */
	UFUNCTION(Exec) void ScenarioEditorSmokeTest(const FString& Options = TEXT(""));
	/** End-to-end court-size test through the real menu: CLUB -> start -> score both goals -> restart ->
	    substitution -> mid-game change -> STANDARD -> start, checking positions/collision/triggers, stills,
	    and draw calls / frame time. Pass "stills" / "es31" / "quit". */
	UFUNCTION(Exec) void CourtSizeSmokeTest(const FString& Options = TEXT(""));
	/** Console: `Pool 50m|25m` (forwards to ASnorkelerGameMode::Pool). */
	UFUNCTION(Exec) void Pool(const FString& SizeName);
	/** End-to-end 25 m pool smoke test & still capture. */
	UFUNCTION(Exec) void PoolSizeSmokeTest(const FString& Options = TEXT(""));
	UFUNCTION(Exec) void VenueSmokeTest(const FString& Options = TEXT(""));
	virtual bool InputKey(const FInputKeyEventArgs& Params) override;
	/** Dev builds only (a no-op in Shipping): walks the COACH flow through the real menu and touch handlers -
	    PLAYBOOK, a play, the coach row, the pause menu, END GAME - logging "[CoachSmoke]" lines and saving a
	    screenshot per stage. `CoachSmokeTest quit` exits when done. Used to check the flow on a desktop. */
	UFUNCTION(Exec) void CoachSmokeTest(const FString& Options);
	/** Scripted offscreen verification of the GRAPHICS page (actions, touch hits, ini, resolution confirm). */
	UFUNCTION(Exec) void GraphicsMenuSmokeTest(const FString& Options = TEXT(""));

	// ---- tunables -----------------------------------------------------------
	// Sizes are in points (see GetPointScale), except LookSensitivity and FlickAimDeadZone, which keep
	// the 1280x720 reference pixels they were tuned in.

	/** Fraction of the screen width that belongs to the move stick. The rest is the look area. */
	UPROPERTY(EditAnywhere, Category = "Touch") float LeftSplitFraction = 0.45f;
	/** Full deflection of the floating thumbstick, pt. */
	UPROPERTY(EditAnywhere, Category = "Touch") float StickRadius = 40.f;
	/** Deflection below this is thrown away and the remainder rescaled to 0..1, so resting a thumb
	    on the glass does not creep the swimmer forward. */
	UPROPERTY(EditAnywhere, Category = "Touch") float StickDeadZone = 0.12f;
	/** Deflection at or above this also injects IA_Sprint. */
	UPROPERTY(EditAnywhere, Category = "Touch") float SprintThreshold = 0.85f;
	/** Sprint drops out below this (hysteresis, so it does not chatter at the threshold). */
	UPROPERTY(EditAnywhere, Category = "Touch") float SprintReleaseThreshold = 0.75f;
	/** IA_Look units per reference pixel of drag. The controller's legacy input scale (2.5) is applied
	    on top by AddControllerYawInput, so 0.15 is ~0.37 deg per reference pixel. */
	UPROPERTY(EditAnywhere, Category = "Touch") float LookSensitivity = 0.15f;
	/** Drag up looks up by default (the mouse convention, see BuildInputAssets' negate on Mouse2D). */
	UPROPERTY(EditAnywhere, Category = "Touch") bool bInvertLookY = false;
	/** Radius of the DIVE and RISE buttons, pt (60 pt across). */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonRadius = 30.f;
	/** Radius of the big STICK button, pt (84 pt across). */
	UPROPERTY(EditAnywhere, Category = "Touch") float StickButtonRadius = 42.f;
	/** Radius of the VIEW and MENU buttons, pt (48 pt across; Apple's minimum target is 44). */
	UPROPERTY(EditAnywhere, Category = "Touch") float ViewButtonRadius = 24.f;
	/** Gap between STICK and the DIVE / RISE discs around it, pt. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonSpacing = 10.f;
	/** Gap from the safe right edge to the STICK disc, pt. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonMarginX = 8.f;
	/** Gap from the safe bottom edge to the STICK disc, pt. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonMarginY = 8.f;
	/** Where DIVE sits around STICK, degrees counter-clockwise from screen-right (190 = left, a little low). */
	UPROPERTY(EditAnywhere, Category = "Touch") float DiveButtonAngle = 190.f;
	/** Where RISE sits around STICK, degrees counter-clockwise from screen-right (100 = up, a little left). */
	UPROPERTY(EditAnywhere, Category = "Touch") float RiseButtonAngle = 100.f;
	/** How much bigger than the drawn disc a button's touch target is. Fingers are not cursors. Where two
	    targets overlap, the press goes to the button whose centre is nearest relative to its size. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonHitSlop = 1.2f;
	/** How many fingers are tracked at once. Stick + look + two buttons is the realistic worst case. */
	UPROPERTY(EditAnywhere, Category = "Touch") int32 MaxTouchPoints = 5;
	/** Flick aim: how far (reference px) the finger holding STICK must slide from where it landed before
	    its horizontal drag turns the view, so a tap (a bump) never nudges the aim. The drag then yaws at
	    LookSensitivity, exactly like the look drag. */
	UPROPERTY(EditAnywhere, Category = "Touch") float FlickAimDeadZone = 14.f;
	/** Pause menu: how long the armed END GAME tile waits for its confirming second press (s). */
	UPROPERTY(EditAnywhere, Category = "Menu") float EndGameConfirmSeconds = 4.f;

	// ---- camera rig (docs/camera_rig.md) --------------------------------------
	/** Length of the vertical ZOOM track, pt (1x at the bottom, MaxZoom at the top). */
	UPROPERTY(EditAnywhere, Category = "Touch|Camera rig") float ZoomSliderLength = 150.f;
	/** Touch-target width of the ZOOM track, pt; the drawn track is a quarter of it. */
	UPROPERTY(EditAnywhere, Category = "Touch|Camera rig") float ZoomSliderWidth = 34.f;
	/** Gap from the safe right edge to the ZOOM track's centre line, pt. */
	UPROPERTY(EditAnywhere, Category = "Touch|Camera rig") float ZoomSliderMarginX = 22.f;

	// ---- coach row (docs/coach_mode.md "In the app") ---------------------------------
	/** Radius of the coach row's small buttons, pt (48 pt across), and of the PLAY / PAUSE one in the middle. */
	UPROPERTY(EditAnywhere, Category = "Touch|Coach") float CoachButtonRadius = 24.f;
	UPROPERTY(EditAnywhere, Category = "Touch|Coach") float CoachPlayButtonRadius = 30.f;

	// ---- coach-camera touch tunables (only read while the coach camera is possessed) ----------
	/** Centimetres of pan per second at full thumbstick deflection, at the default overhead height. */
	UPROPERTY(EditAnywhere, Category = "Touch|Coach") float CoachPanSpeed = 900.f;
	/** Orbit / drag units per reference pixel; the same scale the swimmer's look drag uses. */
	UPROPERTY(EditAnywhere, Category = "Touch|Coach") float CoachLookSensitivity = 0.15f;
	/** Centimetres of zoom per reference pixel of the second finger's vertical drag. */
	UPROPERTY(EditAnywhere, Category = "Touch|Coach") float CoachZoomPerPixel = 3.f;

protected:
	// ---- touch plumbing ------------------------------------------------------
	void OnTouchBegin(ETouchIndex::Type FingerIndex, FVector Location);
	void OnTouchMoved(ETouchIndex::Type FingerIndex, FVector Location);
	void OnTouchEnd(ETouchIndex::Type FingerIndex, FVector Location);
	/** The live (not release-pending) point for this finger, or null. */
	FSnorkelerTouchPoint* FindTouch(int32 FingerIndex);
	/** Clears the stick / look / sprint state a finger with this role was holding. */
	void ClearRoleState(ESnorkelerTouchRole InRole);
	/** Multiplier from the Location a BindTouch delegate receives to GetViewportSize() pixels.
	    snorkeler.TouchScale overrides it; otherwise (1, 1) unless the platform says otherwise. */
	FVector2D GetTouchLocationScale() const;
	/** Location from a touch delegate, in the viewport pixels the layout is built in. */
	FVector2D TouchToViewport(const FVector& Location) const;

	/** Reads the cvar / platform and flips the scheme on or off, including the editor's mouse-as-touch
	    emulation so the overlay can be driven with the mouse in PIE. */
	void RefreshEnabled();
	/** Recomputes the button positions for the current viewport. Cheap and idempotent. */
	void UpdateLayout();
	/** Turns the tracked fingers into injected input. Called before Super::PlayerTick so the
	    injection is consumed by the same frame's ProcessInputStack. */
	void InjectTouchInput();
	/** The CAMERA RIG half of InjectTouchInput: belt stick, pan / tilt drag, the ZOOM slider finger and AUTO,
	    into the rig pawn's own actions (docs/camera_rig.md). */
	void InjectRigTouchInput(ASnorkelerCameraRigPawn* Rig);
	/** The coach-camera half of the same job: the floating stick pans, the look drag orbits (which
	    in Overhead drags the picture) and a second right-side finger's vertical drag zooms. Nothing
	    is injected into Enhanced Input here - the camera pawn is driven directly, because there is
	    no per-frame press / release chain to preserve as there is for the stick button. */
	void InjectCoachTouchInput(ACoachCameraPawn* Cam, float DeltaTime);
	/** Drops every finger and stops injecting (cvar turned off, possession lost, level ended). */
	void ReleaseAllTouches();

	// ---- game setup menu -------------------------------------------------------
	/** Opens / closes the menu off the game mode (waiting for a choice) and the player's own request,
	    and lays it out while it is open. Called every PlayerTick. */
	void UpdateMenuState();
	void UpdateMenuLayout(const class ASnorkelerGameMode* GM);
	/** The GAME SETTINGS page: a VENUE row, a FORMATION row and the GAME SPEED slider; BACK at the top-left. */
	void UpdateSettingsLayout(int32 SizeX, int32 SizeY);
	/** The PLAYER page: BODY + STICK HAND row, a PREFERRED POSITION row and this game's skills; BACK at the top-left. */
	void UpdatePlayerLayout(int32 SizeX, int32 SizeY);
	/** The LANGUAGE page: two rows of five language tiles; BACK at the top-left. */
	void UpdateLanguageLayout(int32 SizeX, int32 SizeY);
	/** The GRAPHICS page: presets, sliders, toggles, live fps/ms readout; BACK at the top-left. */
	void UpdateGraphicsLayout(int32 SizeX, int32 SizeY);
	void UpdateReplaysLayout(int32 SizeX, int32 SizeY);
	void ScanSavedReplays();
	bool TryHandleReplayTimelineInput(const FVector2D& Pos, bool bIsPress);
	/** The PLAYBOOK page: one tile per play (name + description), the loaded one marked PLAYING; BACK at the top-left. */
	void UpdateCoachLayout(int32 SizeX, int32 SizeY);
	/** Lists the .json files in Content/Playbook into CoachPlays (name and description read from each file). Cheap enough to
	    run on every PLAYBOOK open, so a play copied in while the game runs shows up. */
	void ScanCoachPlays();
	/** Desktop keys for the coach row; each does nothing unless the coach camera is up. */
	void OnCoachKeyPlay();
	void OnCoachKeyNext();
	void OnCoachKeyReplay();
	void OnCoachKeySpeed();
	void OnCoachKeyCamera();
	void OnCoachKeyNextEvent();
	void OnCoachKeyPrevEvent();
	/** The touch button pressed, as the matching Coach* action. */
	void PressCoachButton(ESnorkelerTouchButton Button);
	/** Clears the laid-out page, keeping bOpen / Page, and sets the point scale. */
	void ResetMenuPage(float PointPx);
	/** Sub-page header: BACK chip at the top-left, the title beside it, Note right-aligned. Returns the
	    viewport Y where the page's content starts. */
	float AddMenuHeader(const FString& PageTitle, const FString& PageNote, int32 SizeX, int32 SizeY);
	/** Pauses the game while the menu is up over a running game, and undoes only a pause it made. */
	void SetMenuPause(bool bPause);
	/** END GAME, confirmed: unpause, ASnorkelerGameMode::ReturnToSetupMenu, home page. */
	void EndGameNow();
	/** Hit-tests a press (viewport pixels) against the menu tiles; true if it landed on one. PointerId is the
	    finger index, or SnorkelerMenuMousePointer for the mouse; a press on a slider track starts a drag with it. */
	bool HandleMenuPress(const FVector2D& ScreenPos, int32 PointerId);
	/** Moves the slider being dragged to ScreenX (live, not yet written to disk). */
	void DragMenuSlider(double ScreenX);
	/** Lets go of the slider, if one is held, and saves its value. */
	void EndMenuSliderDrag();
	/** Keys 5 / 6 on GAME SETTINGS: the next quarter down (-1) or up (+1). */
	void StepGameSpeed(int32 Direction);
	/** An ESnorkelerMenuAction (see FSnorkelerMenuItem::Action). */
	void ChooseMenuItem(int32 Action);
	/** Number keys: home 1-4 setups, 5 game settings, 6 player, 7 camera rig, 8 coach (PLAYBOOK: 1-9 plays, 0 back), 9 end game (twice); GAME SETTINGS 1-3
	    venue, 4 next formation, 5 / 6 game speed down / up, 7 language, 0 back; PLAYER 1 body, 2 stick hand,
	    3 next position, 0 back; LANGUAGE 1-9 and 0 the ten languages in order (BackSpace is back there).
	    Home key 7 is the CAMERA RIG tile. */
	void HandleMenuNumberKey(int32 Number);
	void OnMenuKey7();
	void OnMenuKey8();
	void OnMenuKey9();
	void OnMenuKey0();
	void OnMenuKey1();
	void OnMenuKey2();
	void OnMenuKey3();
	void OnMenuKey4();
	void OnMenuKey5();
	void OnMenuKey6();
	/** BackSpace: SETTINGS -> home page. */
	void OnMenuBack();
	void OnMenuMouseClick();

	/** Gamepad menu navigation: D-pad / left stick move a focus ring between items (nearest item in that
	    direction), A chooses the focused item, B goes back. Left / right on the GAME SPEED slider step it. */
	void OnMenuPadUp();
	void OnMenuPadDown();
	void OnMenuPadLeft();
	void OnMenuPadRight();
	void OnMenuPadAccept();
	void OnMenuPadBack();
	void MoveMenuFocus(const FVector2D& Direction);
	/** Re-finds the focused item after a layout rebuild (by its action) and writes MenuState.FocusIndex. */
	void ResolveMenuFocus();
	/** A gamepad focus ring is showing (false while touch / mouse is in use). Kept apart from the action,
	    because RESUME's action is -1 = INDEX_NONE. */
	bool bMenuFocusActive = false;
	/** The focused item's action (valid while bMenuFocusActive). */
	int32 MenuFocusAction = INDEX_NONE;
	/** The focused item's style, so the GAME SPEED slider (whose action is shared by nothing) is found again. */
	bool bMenuFocusOnSlider = false;

	/** The venue actor (weak: the world owns it). */
	TWeakObjectPtr<class ASnorkelerVenue> VenueActor;

	ASnorkelerCharacter* GetSnorkeler() const;
	/** The possessed pawn as the belt camera rig, or null while the player is a swimmer. */
	ASnorkelerCameraRigPawn* GetCameraRig() const;
	UEnhancedInputLocalPlayerSubsystem* GetEnhancedSubsystem() const;
	/** InjectInputVectorForAction with empty modifier / trigger lists, null-safe on the action. */
	void InjectVector(const UInputAction* Action, const FVector& Value);
	/** A boolean action: injecting (1,0,0) for one frame is a press, not injecting is a release. */
	void InjectButton(const UInputAction* Action) { InjectVector(Action, FVector(1.f, 0.f, 0.f)); }

	/** Drawn state, handed to the HUD. */
	UPROPERTY(VisibleInstanceOnly, Category = "Touch") FSnorkelerTouchState TouchState;
	/** Drawn menu, handed to the HUD. */
	UPROPERTY(VisibleInstanceOnly, Category = "Menu") FSnorkelerMenuState MenuState;
	/** The player asked for the menu (MENU button / M key / Start); the game mode can also hold it open. */
	bool bMenuRequested = false;
	/** The menu paused the game (and is the one to unpause it). */
	bool bPausedByMenu = false;
	/** Real time (FPlatformTime::Seconds) until which END GAME is armed; a press before then ends the game. */
	double EndGameArmedUntil = 0.0;
	/** The finger (or SnorkelerMenuMousePointer) dragging a menu slider; INDEX_NONE when none is. */
	int32 MenuSliderPointer = INDEX_NONE;
	/** Action of the slider currently being dragged (GameSpeed / GraphicsRenderScale / GraphicsFrameRate). */
	int32 MenuSliderAction = INDEX_NONE;
	/** Live FPS / frame-time readout for the GRAPHICS page header (updated ~2 Hz ONLY while open). */
	double GraphicsPerfLastTickSeconds = 0.0;
	double GraphicsPerfAccumSeconds = 0.0;
	int32 GraphicsPerfAccumFrames = 0;
	FString GraphicsPerfReadout;
	/** Deferred PC hardware benchmark trigger from RERUN BENCHMARK so "Measuring..." renders before running. */
	bool bGraphicsBenchmarkPending = false;
	int32 GraphicsBenchmarkDelayFrames = 0;
	/** Real time of the last menu press by a finger and by the mouse. With mouse-as-touch on (forced touch
	    controls in PIE, a Windows touchscreen) one click arrives as BOTH a touch and a LeftMouseButton
	    press; the second of the pair is dropped (SnorkelerMenuDuplicatePressSeconds); before that a single click
	    armed and fired END GAME at once, toggled SIGNAL twice (no change) and BACK went two pages. */
	double LastMenuTouchPressSeconds = -1.0;
	double LastMenuMousePressSeconds = -1.0;

	TArray<FSnorkelerTouchPoint> Touches;
	bool bTouchControlsEnabled = false;
	/** Sprint latch, so SprintThreshold / SprintReleaseThreshold form a hysteresis band. */
	bool bSprintLatched = false;
	/** World time the STICK button went down, for the flick arc. Doubles, like GetTimeSeconds(). */
	double StickButtonPressTime = 0.0;
	bool bStickButtonHeld = false;
	/** The VIEW button is bound to ETriggerEvent::Started only, so it is injected for exactly one
	    frame per press - a long hold must not toggle the camera twice. */
	bool bViewInjectedThisPress = false;
	/** The same latch for the rig's AUTO button: ToggleAutoTracking once per press, however long it is held. */
	bool bAutoInjectedThisPress = false;

	/** Viewport size the current layout was built for. */
	int32 LayoutViewportX = 0;
	int32 LayoutViewportY = 0;
	/** GetSafeAreaRevision() the current layout was built for. */
	uint32 LayoutSafeAreaRevision = 0;
	/** The layout was built for the camera rig (AUTO + ZOOM) rather than the swimmer's cluster; the pawn
	    class changing under the controller (EnterCameraRig / LeaveCameraRig) forces a relayout. */
	bool bLayoutForCameraRig = false;
	/** The same for the coach camera's row. */
	bool bLayoutForCoach = false;

	/** On desktop, forcing the controls on also switches Slate into mouse-as-touch mode; this is the
	    setting we found so it can be put back. */
	bool bRestoreUseMouseForTouch = false;
	bool bTouchEmulationApplied = false;

	// ---- coach camera --------------------------------------------------------
	/** Spawned on the first SetCoachCamera and kept for the session. */
	UPROPERTY(Transient) TObjectPtr<ACoachCameraPawn> CoachCamera;
	/** The swimmer that was possessed when the coach camera took over, and the three flags parking
	    it changed, so Off can put every one of them back exactly as it found them. */
	UPROPERTY(Transient) TObjectPtr<ASnorkelerCharacter> ParkedPawn;
	bool bParkedWasSpectator = false;
	bool bParkedWasHidden = false;
	bool bParkedHadCollision = true;

	// ---- coach session from the menu ------------------------------------------
	TArray<FSnorkelerCoachPlayEntry> CoachPlays;
	/** The file of the play the menu started, or empty. Non-empty is what "a coach session is running" means. */
	FString ActiveCoachPlayFile;
	/** Why the last StartCoachPlay failed, shown in the PLAYBOOK header until the page is left. */
	FString CoachMenuError;
	TArray<FUwhReplayListEntry> SavedReplays;
	FString ReplayMenuError;
	int32 ReplayDeleteArmedIndex = INDEX_NONE;
	double ReplayDeleteArmedUntil = 0.0;
	bool bDraggingReplayTimeline = false;
	/** PAUSE froze the world (SetGamePaused) as well as the play clock, so a menu closing over it re-freezes. */
	bool bCoachFrozen = false;
	FUwhScenarioEditorUI ScenarioEditor;
	bool bCoachPlayFromEditor = false;
	EUwhTeam ActiveCoachPlayTeam = EUwhTeam::White;
	int32 OwnPlayCount = 0;
	int32 CoachMenuPage = 0;
	int32 ReplaysMenuPage = 0;
	int32 CoachDeleteArmedIndex = INDEX_NONE;
	double CoachDeleteArmedUntil = 0.0;
};
