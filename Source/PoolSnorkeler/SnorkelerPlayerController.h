// PoolSnorkeler - player controller that owns the on-screen touch controls (iPhone / iPad, and the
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
#include "SnorkelerPlayerController.generated.h"

class ASnorkelerCharacter;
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
	Menu    UMETA(DisplayName = "MENU (settings)"),
	Count   UMETA(Hidden),
};

/** The rows of the in-game settings panel, top to bottom. */
enum class ESnorkelerMenuRow : uint8
{
	SignalMode,
	TestStart,
	TestStop,
	Resume,
	Count,
};

/** One row's hit box, in viewport pixels. Plain struct: the HUD draws it, nothing reflects it. */
struct FSnorkelerMenuRowRect
{
	ESnorkelerMenuRow Row = ESnorkelerMenuRow::Resume;
	FVector2D Min = FVector2D::ZeroVector;
	FVector2D Max = FVector2D::ZeroVector;

	bool Contains(const FVector2D& Point) const
	{
		return Point.X >= Min.X && Point.X <= Max.X && Point.Y >= Min.Y && Point.Y <= Max.Y;
	}
};

/** Everything ASnorkelerHUD needs to draw the settings panel; the controller owns the layout, the
    selection and the input, exactly as it owns the touch overlay. */
struct FSnorkelerSettingsMenuState
{
	bool bOpen = false;
	/** Index into Rows of the highlighted row. */
	int32 Selected = 0;
	FVector2D PanelMin = FVector2D::ZeroVector;
	FVector2D PanelMax = FVector2D::ZeroVector;
	/** Viewport pixels per 1280x720 reference pixel. */
	float UiScale = 1.f;
	TArray<FSnorkelerMenuRowRect> Rows;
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

	/** The pawn is on auto-pilot (a dead-ball restart): input is being ignored, so the HUD greys the
	    "active" tint out rather than lying about what the buttons are doing. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") bool bAutoPilot = false;

	/** Viewport pixels per 1280x720 reference pixel, so the HUD draws labels at the same scale. */
	UPROPERTY(BlueprintReadOnly, Category = "Touch") float UiScale = 1.f;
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
};

/**
 * Player controller with the touch control scheme. Set as ASnorkelerGameMode's PlayerControllerClass.
 *
 * Layout in landscape (see docs/touch_controls.md for the diagram):
 *   - left LeftSplitFraction of the screen: a floating virtual thumbstick -> IA_Move (+ IA_Sprint
 *     once the deflection passes SprintThreshold, because there is no fourth finger for a sprint
 *     button on a phone);
 *   - the rest: a free look drag -> IA_Look;
 *   - up the right edge, bottom to top: DIVE (IA_Descend, held), RISE (IA_Ascend, held) and a large
 *     STICK button (IA_Stick - tap bumps, hold past FlickHoldTime and release flicks);
 *   - small VIEW button top-right (IA_ToggleView).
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

	// ---- settings menu ------------------------------------------------------
	// A canvas panel drawn by ASnorkelerHUD (no UMG, like everything else here). Opening it pauses
	// the game, shows the cursor and pushes an input component of its own, so the swimmer's own
	// bindings are untouched: O / Escape / the gamepad menu button toggle it, arrows or WASD move,
	// Enter or A choose, the mouse hovers and clicks, and a finger works on the phone (MENU button).
	UFUNCTION(Exec, BlueprintCallable, Category = "Settings") void ToggleSettingsMenu();
	UFUNCTION(BlueprintCallable, Category = "Settings") void OpenSettingsMenu();
	UFUNCTION(BlueprintCallable, Category = "Settings") void CloseSettingsMenu();
	UFUNCTION(BlueprintPure, Category = "Settings") bool IsSettingsMenuOpen() const { return SettingsMenu.bOpen; }

	/** What the HUD draws. Like GetTouchState, deliberately not a UFUNCTION (reference return). */
	const FSnorkelerSettingsMenuState& GetSettingsMenu() const { return SettingsMenu; }
	/** Re-layout for the current viewport and update the mouse hover. Called from ASnorkelerHUD every
	    frame, because a paused controller does not run PlayerTick at all - only its input. */
	void TickSettingsMenu();

	/** Safe-area insets for a viewport of this size, in viewport pixels: the platform's own title-safe
	    padding (the Dynamic Island / home indicator on an iPhone) scaled from display pixels into
	    viewport pixels, with FallbackFraction of each dimension as a floor so there is always a
	    margin on a desktop monitor, which reports no safe zone at all. Static and cached, so the HUD
	    can call it for the scoreboard without going through a controller cast. */
	static FSnorkelerSafeArea GetSafeAreaPadding(int32 ViewportX, int32 ViewportY, float FallbackFraction);

	// ---- tunables -----------------------------------------------------------
	// Every pixel size below is quoted at the same 1280x720 reference the breath bar uses and is
	// multiplied by min(ViewportX / 1280, ViewportY / 720) before it is drawn or hit-tested.

	/** Fraction of the screen width that belongs to the move stick. The rest is the look area. */
	UPROPERTY(EditAnywhere, Category = "Touch") float LeftSplitFraction = 0.45f;
	/** Full deflection of the floating thumbstick, reference px. */
	UPROPERTY(EditAnywhere, Category = "Touch") float StickRadius = 70.f;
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
	/** Radius of the DIVE and RISE buttons, reference px. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonRadius = 46.f;
	/** Radius of the big STICK button, reference px. */
	UPROPERTY(EditAnywhere, Category = "Touch") float StickButtonRadius = 62.f;
	/** Radius of the small VIEW button, top-right, reference px. The MENU button beside it matches. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ViewButtonRadius = 28.f;
	/** Gap between stacked buttons, reference px. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonSpacing = 22.f;
	/** Distance from the (safe) right edge to the centre of the button column, reference px. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonMarginX = 62.f;
	/** Distance from the (safe) bottom edge to the bottom of the DIVE button, reference px. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonMarginY = 34.f;
	/** How much bigger than the drawn disc a button's touch target is. Fingers are not cursors. */
	UPROPERTY(EditAnywhere, Category = "Touch") float ButtonHitSlop = 1.2f;
	/** Floor on the safe-area inset as a fraction of the corresponding viewport dimension, used when
	    the platform reports no safe zone (every desktop monitor). */
	UPROPERTY(EditAnywhere, Category = "Touch") float SafeAreaFallbackFraction = 0.04f;
	/** How many fingers are tracked at once. Stick + look + two buttons is the realistic worst case. */
	UPROPERTY(EditAnywhere, Category = "Touch") int32 MaxTouchPoints = 5;

protected:
	// ---- touch plumbing ------------------------------------------------------
	void OnTouchBegin(ETouchIndex::Type FingerIndex, FVector Location);
	void OnTouchMoved(ETouchIndex::Type FingerIndex, FVector Location);
	void OnTouchEnd(ETouchIndex::Type FingerIndex, FVector Location);
	FSnorkelerTouchPoint* FindTouch(int32 FingerIndex);

	/** Reads the cvar / platform and flips the scheme on or off, including the editor's mouse-as-touch
	    emulation so the overlay can be driven with the mouse in PIE. */
	void RefreshEnabled();
	/** Recomputes the button positions for the current viewport. Cheap and idempotent. */
	void UpdateLayout();
	/** Turns the tracked fingers into injected input. Called before Super::PlayerTick so the
	    injection is consumed by the same frame's ProcessInputStack. */
	void InjectTouchInput();
	/** Drops every finger and stops injecting (cvar turned off, possession lost, level ended). */
	void ReleaseAllTouches();

	ASnorkelerCharacter* GetSnorkeler() const;
	UEnhancedInputLocalPlayerSubsystem* GetEnhancedSubsystem() const;
	/** InjectInputVectorForAction with empty modifier / trigger lists, null-safe on the action. */
	void InjectVector(const UInputAction* Action, const FVector& Value);
	/** A boolean action: injecting (1,0,0) for one frame is a press, not injecting is a release. */
	void InjectButton(const UInputAction* Action) { InjectVector(Action, FVector(1.f, 0.f, 0.f)); }

	// ---- settings menu -------------------------------------------------------
	/** Rebuild the panel and row rectangles for a viewport of this size. */
	void UpdateSettingsMenuLayout(int32 SizeX, int32 SizeY);
	/** Key / button handlers, bound on SettingsMenuInput while the menu is open. */
	void Menu_Up();
	void Menu_Down();
	void Menu_Left();
	void Menu_Right();
	void Menu_Accept();
	void Menu_Back();
	void Menu_Click();
	/** Do what row RowIndex says (change the mode, test a signal, resume). */
	void ActivateMenuRow(int32 RowIndex);
	/** Buzzer <-> pipe, saved to the user settings straight away. */
	void CycleSignalMode();
	/** Ask the deck referee's station for a test signal; no-op without one. */
	void PreviewSignal(bool bStopSignal);

	FSnorkelerSettingsMenuState SettingsMenu;
	/** Pushed on top of the input stack while the menu is open, so none of the swimmer's own bindings
	    have to know about it. Built on the first open. */
	UPROPERTY(Transient) TObjectPtr<UInputComponent> SettingsMenuInput;
	/** True when opening the menu is what paused the game (so closing it unpauses). */
	bool bMenuPausedGame = false;
	/** Last mouse position, so a mouse that has not moved does not fight the keyboard selection. */
	FVector2D LastMenuMouse = FVector2D::ZeroVector;
	int32 MenuLayoutX = 0;
	int32 MenuLayoutY = 0;

	/** Drawn state, handed to the HUD. */
	UPROPERTY(VisibleInstanceOnly, Category = "Touch") FSnorkelerTouchState TouchState;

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

	/** Viewport size the current layout was built for. */
	int32 LayoutViewportX = 0;
	int32 LayoutViewportY = 0;

	/** On desktop, forcing the controls on also switches Slate into mouse-as-touch mode; this is the
	    setting we found so it can be put back. */
	bool bRestoreUseMouseForTouch = false;
	bool bTouchEmulationApplied = false;
};
