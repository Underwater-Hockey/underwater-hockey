#include "SnorkelerPlayerController.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerSettings.h"
#include "UwhDeckRefereeStation.h"

#include "Components/InputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/InputSettings.h"
#include "GenericPlatform/GenericApplication.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "InputAction.h"

// ---------------------------------------------------------------------------
// Enablement
// ---------------------------------------------------------------------------
// -1 auto: on for a platform that wants virtual joysticks (iOS / Android), off everywhere else.
// 0 / 1 force it. 1 is how the overlay is tested in PIE on Windows - see docs/touch_controls.md.
// File scope, and deliberately distinctively named: UBT unity-builds the module into one
// translation unit (see the note in SnorkelerHUD.cpp).
static TAutoConsoleVariable<int32> CVarSnorkelerTouchControls(
	TEXT("snorkeler.TouchControls"),
	-1,
	TEXT("On-screen touch controls. -1 = auto (mobile only), 0 = off, 1 = on (also switches the\n")
	TEXT("editor into mouse-as-touch so the overlay can be driven with the mouse in PIE)."),
	ECVF_Default);

namespace
{
	/** The 1280x720 reference scale the whole HUD is quoted at. */
	float SnorkelerTouchUiScale(int32 ViewportX, int32 ViewportY)
	{
		if (ViewportX <= 0 || ViewportY <= 0) { return 1.f; }
		return FMath::Clamp(FMath::Min(ViewportX / 1280.f, ViewportY / 720.f), 0.5f, 4.f);
	}
}

ASnorkelerPlayerController::ASnorkelerPlayerController()
{
	// A touch game has no cursor, and nothing in this project uses click / mouse-over events on
	// actors. Touch events themselves are on so the engine delivers ETouchType::Began/Moved/Ended.
	bShowMouseCursor = false;
	bEnableClickEvents = false;
	bEnableMouseOverEvents = false;
	bEnableTouchEvents = true;
	bEnableTouchOverEvents = true;

	TouchState.Buttons.SetNum(static_cast<int32>(ESnorkelerTouchButton::Count));
	for (int32 Index = 0; Index < TouchState.Buttons.Num(); ++Index)
	{
		TouchState.Buttons[Index].Button = static_cast<ESnorkelerTouchButton>(Index);
	}
}

void ASnorkelerPlayerController::BeginPlay()
{
	Super::BeginPlay();
	RefreshEnabled();
	UpdateLayout();
}

void ASnorkelerPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// Never leave the session paused, cursor-locked or with the menu's input component on the stack.
	if (SettingsMenu.bOpen)
	{
		CloseSettingsMenu();
	}

	// Leave the editor exactly as we found it: a PIE session that forced mouse-as-touch on must not
	// leave the next one (or the editor viewport) in that mode.
	if (bTouchEmulationApplied)
	{
		if (UInputSettings* Settings = UInputSettings::GetInputSettings())
		{
			Settings->bUseMouseForTouch = bRestoreUseMouseForTouch;
		}
		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().SetGameIsFakingTouchEvents(bRestoreUseMouseForTouch);
		}
		bTouchEmulationApplied = false;
	}
	Super::EndPlay(EndPlayReason);
}

void ASnorkelerPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	if (!InputComponent) { return; }

	// BindTouch rather than an InputTouch() override: the delegate signature
	// (ETouchIndex::Type, FVector) has been stable for a decade, while APlayerController::InputTouch
	// has picked up extra parameters more than once. ETouchType::Moved and ::Stationary both arrive
	// as IE_Repeat - and a finger that is not moving sends nothing at all, which is exactly why the
	// tracked positions below are kept in a table and read from PlayerTick rather than acted on in
	// the event.
	// bExecuteWhenPaused on all three: the settings menu pauses the game and is still worked with a
	// finger, and a finger that lifts while paused must not stay in the tracking table.
	InputComponent->BindTouch(EInputEvent::IE_Pressed, this, &ASnorkelerPlayerController::OnTouchBegin).bExecuteWhenPaused = true;
	InputComponent->BindTouch(EInputEvent::IE_Repeat, this, &ASnorkelerPlayerController::OnTouchMoved).bExecuteWhenPaused = true;
	InputComponent->BindTouch(EInputEvent::IE_Released, this, &ASnorkelerPlayerController::OnTouchEnd).bExecuteWhenPaused = true;

	// The settings toggle lives on the controller's own always-on input component. None of these keys
	// is one the swimmer uses (Escape is the packaged build's menu key; in PIE it stops the session,
	// which is why O is there as well).
	const FKey ToggleKeys[] = { EKeys::O, EKeys::Escape, EKeys::Gamepad_Special_Right };
	for (const FKey& ToggleKey : ToggleKeys)
	{
		InputComponent->BindKey(ToggleKey, EInputEvent::IE_Pressed, this,
			&ASnorkelerPlayerController::ToggleSettingsMenu).bExecuteWhenPaused = true;
	}
}

// ---------------------------------------------------------------------------
// Enablement + the PIE mouse-as-touch shim
// ---------------------------------------------------------------------------
void ASnorkelerPlayerController::RefreshEnabled()
{
	const int32 Mode = CVarSnorkelerTouchControls.GetValueOnGameThread();

	bool bWanted;
	if (Mode == 0)
	{
		bWanted = false;
	}
	else if (Mode > 0)
	{
		bWanted = true;
	}
	else
	{
#if PLATFORM_IOS || PLATFORM_ANDROID
		bWanted = true;
#else
		// The platform macro covers the shipped case; the runtime query also catches a desktop
		// build launched with -faketouches or a platform that decides it wants virtual sticks.
		bWanted = FPlatformMisc::GetUseVirtualJoysticks();
#endif
	}

	if (bWanted == bTouchControlsEnabled) { return; }

	bTouchControlsEnabled = bWanted;
	TouchState.bEnabled = bWanted;
	UE_LOG(LogSnorkeler, Log, TEXT("Touch controls %s (snorkeler.TouchControls %d)"),
		bWanted ? TEXT("ON") : TEXT("OFF"), Mode);

	if (!bWanted)
	{
		ReleaseAllTouches();
	}

#if !PLATFORM_IOS && !PLATFORM_ANDROID
	// Desktop convenience: forcing the controls on also puts Slate into mouse-as-touch, so a single
	// mouse button becomes finger 1 and the overlay can be driven in PIE without touching Project
	// Settings. Only one finger at a time, of course (see docs/touch_controls.md).
	if (UInputSettings* Settings = UInputSettings::GetInputSettings())
	{
		if (bWanted && !bTouchEmulationApplied)
		{
			bRestoreUseMouseForTouch = Settings->bUseMouseForTouch;
			bTouchEmulationApplied = true;
			Settings->bUseMouseForTouch = true;     // runtime only - deliberately never SaveConfig()'d
			if (FSlateApplication::IsInitialized())
			{
				FSlateApplication::Get().SetGameIsFakingTouchEvents(true);
			}
		}
		else if (!bWanted && bTouchEmulationApplied)
		{
			Settings->bUseMouseForTouch = bRestoreUseMouseForTouch;
			if (FSlateApplication::IsInitialized())
			{
				FSlateApplication::Get().SetGameIsFakingTouchEvents(bRestoreUseMouseForTouch);
			}
			bTouchEmulationApplied = false;
		}
	}
#endif
}

// ---------------------------------------------------------------------------
// Safe area
// ---------------------------------------------------------------------------
// FDisplayMetrics::RebuildDisplayMetrics walks the monitor list, so the platform half of this is
// cached against the viewport size rather than rebuilt for every HUD element every frame. The
// padding it returns is in *display* pixels; on iOS with r.MobileContentScaleFactor below 1 the
// viewport is smaller than the display, so it is scaled across.
FSnorkelerSafeArea ASnorkelerPlayerController::GetSafeAreaPadding(int32 ViewportX, int32 ViewportY, float FallbackFraction)
{
	static int32 CachedViewportX = -1;
	static int32 CachedViewportY = -1;
	static FSnorkelerSafeArea CachedPlatformPad;

	FSnorkelerSafeArea Pad;

	if (ViewportX > 0 && ViewportY > 0)
	{
		if (ViewportX != CachedViewportX || ViewportY != CachedViewportY)
		{
			CachedViewportX = ViewportX;
			CachedViewportY = ViewportY;
			CachedPlatformPad = FSnorkelerSafeArea();

			FDisplayMetrics Metrics;
			FDisplayMetrics::RebuildDisplayMetrics(Metrics);
			if (Metrics.PrimaryDisplayWidth > 0 && Metrics.PrimaryDisplayHeight > 0)
			{
				// TitleSafePaddingSize is (left, top, right, bottom) in display pixels.
				const float ScaleX = static_cast<float>(ViewportX) / static_cast<float>(Metrics.PrimaryDisplayWidth);
				const float ScaleY = static_cast<float>(ViewportY) / static_cast<float>(Metrics.PrimaryDisplayHeight);
				CachedPlatformPad.Left = static_cast<float>(Metrics.TitleSafePaddingSize.X) * ScaleX;
				CachedPlatformPad.Top = static_cast<float>(Metrics.TitleSafePaddingSize.Y) * ScaleY;
				CachedPlatformPad.Right = static_cast<float>(Metrics.TitleSafePaddingSize.Z) * ScaleX;
				CachedPlatformPad.Bottom = static_cast<float>(Metrics.TitleSafePaddingSize.W) * ScaleY;
			}
		}
		Pad = CachedPlatformPad;
	}

	// A desktop monitor reports no safe zone at all, and even on a phone the notch inset alone would
	// jam the buttons against the glass - so every side gets a floor.
	const float Fraction = FMath::Clamp(FallbackFraction, 0.f, 0.25f);
	const float FloorX = ViewportX * Fraction;
	const float FloorY = ViewportY * Fraction;
	Pad.Left = FMath::Max(Pad.Left, FloorX);
	Pad.Right = FMath::Max(Pad.Right, FloorX);
	Pad.Top = FMath::Max(Pad.Top, FloorY);
	Pad.Bottom = FMath::Max(Pad.Bottom, FloorY);

	// A corrupt metric must never eat the whole screen.
	Pad.Left = FMath::Clamp(Pad.Left, 0.f, ViewportX * 0.25f);
	Pad.Right = FMath::Clamp(Pad.Right, 0.f, ViewportX * 0.25f);
	Pad.Top = FMath::Clamp(Pad.Top, 0.f, ViewportY * 0.25f);
	Pad.Bottom = FMath::Clamp(Pad.Bottom, 0.f, ViewportY * 0.25f);
	return Pad;
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
void ASnorkelerPlayerController::UpdateLayout()
{
	int32 SizeX = 0;
	int32 SizeY = 0;
	GetViewportSize(SizeX, SizeY);
	if (SizeX <= 0 || SizeY <= 0) { return; }

	LayoutViewportX = SizeX;
	LayoutViewportY = SizeY;

	const float UiScale = SnorkelerTouchUiScale(SizeX, SizeY);
	TouchState.UiScale = UiScale;
	TouchState.StickRadius = FMath::Max(8.f, StickRadius * UiScale);

	const FSnorkelerSafeArea Safe = GetSafeAreaPadding(SizeX, SizeY, SafeAreaFallbackFraction);

	if (TouchState.Buttons.Num() != static_cast<int32>(ESnorkelerTouchButton::Count))
	{
		TouchState.Buttons.SetNum(static_cast<int32>(ESnorkelerTouchButton::Count));
		for (int32 Index = 0; Index < TouchState.Buttons.Num(); ++Index)
		{
			TouchState.Buttons[Index].Button = static_cast<ESnorkelerTouchButton>(Index);
		}
	}

	const float DiveR = FMath::Max(8.f, ButtonRadius * UiScale);
	const float RiseR = DiveR;
	const float StickR = FMath::Max(8.f, StickButtonRadius * UiScale);
	const float ViewR = FMath::Max(6.f, ViewButtonRadius * UiScale);
	const float Gap = FMath::Max(0.f, ButtonSpacing * UiScale);

	// Right edge, stacked bottom to top: DIVE, RISE, STICK. The column centre is one ButtonMarginX
	// in from the safe right edge so the big STICK disc still clears the glass.
	const float ColumnX = SizeX - Safe.Right - ButtonMarginX * UiScale;
	const float BottomY = SizeY - Safe.Bottom - ButtonMarginY * UiScale;

	FSnorkelerTouchButtonState& DiveButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Dive)];
	DiveButton.Radius = DiveR;
	DiveButton.Centre = FVector2D(ColumnX, BottomY - DiveR);

	FSnorkelerTouchButtonState& RiseButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Rise)];
	RiseButton.Radius = RiseR;
	RiseButton.Centre = FVector2D(ColumnX, DiveButton.Centre.Y - DiveR - Gap - RiseR);

	FSnorkelerTouchButtonState& StickButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Stick)];
	StickButton.Radius = StickR;
	StickButton.Centre = FVector2D(ColumnX, RiseButton.Centre.Y - RiseR - Gap - StickR);

	FSnorkelerTouchButtonState& ViewButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::View)];
	ViewButton.Radius = ViewR;
	ViewButton.Centre = FVector2D(SizeX - Safe.Right - ViewR, Safe.Top + ViewR);

	// MENU sits beside VIEW, along the top edge: a finger has no Escape key.
	FSnorkelerTouchButtonState& MenuButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Menu)];
	MenuButton.Radius = ViewR;
	MenuButton.Centre = FVector2D(ViewButton.Centre.X - ViewR * 2.f - Gap, ViewButton.Centre.Y);
}

// ---------------------------------------------------------------------------
// Touch events
// ---------------------------------------------------------------------------
FSnorkelerTouchPoint* ASnorkelerPlayerController::FindTouch(int32 FingerIndex)
{
	for (FSnorkelerTouchPoint& Point : Touches)
	{
		if (Point.FingerIndex == FingerIndex) { return &Point; }
	}
	return nullptr;
}

void ASnorkelerPlayerController::OnTouchBegin(ETouchIndex::Type FingerIndex, FVector Location)
{
	// The settings panel is on top of everything: a finger on it works the menu and is not tracked as
	// a gameplay touch at all (so nothing is left held when the panel closes).
	if (SettingsMenu.bOpen)
	{
		const FVector2D Point(Location.X, Location.Y);
		for (int32 Index = 0; Index < SettingsMenu.Rows.Num(); ++Index)
		{
			if (SettingsMenu.Rows[Index].Contains(Point))
			{
				SettingsMenu.Selected = Index;
				ActivateMenuRow(Index);
				return;
			}
		}
		return;
	}

	if (!bTouchControlsEnabled) { return; }

	// The very first touch of a session can land before any PlayerTick has run.
	if (LayoutViewportX <= 0 || LayoutViewportY <= 0) { UpdateLayout(); }
	if (LayoutViewportX <= 0) { return; }

	const int32 Index = static_cast<int32>(FingerIndex);
	if (FindTouch(Index)) { return; }                                    // a Began without an Ended
	if (Touches.Num() >= FMath::Max(1, MaxTouchPoints)) { return; }

	const FVector2D Screen(Location.X, Location.Y);

	FSnorkelerTouchPoint Point;
	Point.FingerIndex = Index;
	Point.Anchor = Screen;
	Point.Current = Screen;
	Point.Previous = Screen;

	// Buttons are on top of everything, so they are tested first even though they sit in the look
	// area. Fingers are not cursors: the target is ButtonHitSlop bigger than the drawn disc.
	const float Slop = FMath::Max(1.f, ButtonHitSlop);
	for (const FSnorkelerTouchButtonState& Button : TouchState.Buttons)
	{
		if (Button.Radius <= 0.f) { continue; }
		if (FVector2D::Distance(Screen, Button.Centre) <= Button.Radius * Slop)
		{
			// MENU opens the panel there and then; it is not a held gameplay button.
			if (Button.Button == ESnorkelerTouchButton::Menu)
			{
				OpenSettingsMenu();
				return;
			}
			Point.Role = ESnorkelerTouchRole::Button;
			Point.Button = Button.Button;
			Touches.Add(Point);
			return;
		}
	}

	const bool bLeftSide = Screen.X < LayoutViewportX * FMath::Clamp(LeftSplitFraction, 0.1f, 0.9f);
	if (bLeftSide)
	{
		// The stick floats: it is anchored wherever the thumb happened to land. A second finger on
		// the left while the stick is already held is ignored rather than stealing it.
		if (!TouchState.bStickActive)
		{
			Point.Role = ESnorkelerTouchRole::MoveStick;
			TouchState.bStickActive = true;
			TouchState.StickAnchor = Screen;
			TouchState.StickThumb = Screen;
			Touches.Add(Point);
		}
		return;
	}

	if (!TouchState.bLookActive)
	{
		Point.Role = ESnorkelerTouchRole::Look;
		TouchState.bLookActive = true;
		TouchState.LookPoint = Screen;
		Touches.Add(Point);
	}
}

void ASnorkelerPlayerController::OnTouchMoved(ETouchIndex::Type FingerIndex, FVector Location)
{
	if (FSnorkelerTouchPoint* Point = FindTouch(static_cast<int32>(FingerIndex)))
	{
		Point->Current = FVector2D(Location.X, Location.Y);
	}
}

void ASnorkelerPlayerController::OnTouchEnd(ETouchIndex::Type FingerIndex, FVector Location)
{
	const int32 Index = static_cast<int32>(FingerIndex);
	for (int32 Slot = 0; Slot < Touches.Num(); ++Slot)
	{
		if (Touches[Slot].FingerIndex != Index) { continue; }

		switch (Touches[Slot].Role)
		{
		case ESnorkelerTouchRole::MoveStick:
			TouchState.bStickActive = false;
			TouchState.StickValue = FVector2D::ZeroVector;
			TouchState.bSprinting = false;
			bSprintLatched = false;
			break;
		case ESnorkelerTouchRole::Look:
			TouchState.bLookActive = false;
			break;
		default:
			break;
		}
		Touches.RemoveAt(Slot);
		return;
	}
}

void ASnorkelerPlayerController::ReleaseAllTouches()
{
	Touches.Reset();
	TouchState.bStickActive = false;
	TouchState.bLookActive = false;
	TouchState.StickValue = FVector2D::ZeroVector;
	TouchState.bSprinting = false;
	TouchState.StickHoldFraction = 0.f;
	bSprintLatched = false;
	bStickButtonHeld = false;
	bViewInjectedThisPress = false;
	for (FSnorkelerTouchButtonState& Button : TouchState.Buttons)
	{
		Button.bPressed = false;
	}
}

// ---------------------------------------------------------------------------
// Injection
// ---------------------------------------------------------------------------
ASnorkelerCharacter* ASnorkelerPlayerController::GetSnorkeler() const
{
	return Cast<ASnorkelerCharacter>(GetPawn());
}

UEnhancedInputLocalPlayerSubsystem* ASnorkelerPlayerController::GetEnhancedSubsystem() const
{
	if (ULocalPlayer* LP = GetLocalPlayer())
	{
		return LP->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	}
	return nullptr;
}

void ASnorkelerPlayerController::InjectVector(const UInputAction* Action, const FVector& Value)
{
	if (!Action) { return; }
	UEnhancedInputLocalPlayerSubsystem* Subsystem = GetEnhancedSubsystem();
	if (!Subsystem) { return; }

	// Empty modifier / trigger lists: the value injected here is already final. The key mappings'
	// own modifiers (the swizzle on WASD, the negate on Mouse2D) exist to turn *keys* into that same
	// final value, and must not be applied a second time.
	static const TArray<UInputModifier*> NoModifiers;
	static const TArray<UInputTrigger*> NoTriggers;
	Subsystem->InjectInputVectorForAction(Action, Value, NoModifiers, NoTriggers);
}

// Turns the tracked fingers into one frame of input. Injection is per-frame by design: an action
// that is injected this frame and not the next fires Started -> Triggered -> Completed exactly as a
// held key does, which is what preserves the stick button's bump / flick timing.
void ASnorkelerPlayerController::InjectTouchInput()
{
	ASnorkelerCharacter* Swimmer = GetSnorkeler();
	if (!Swimmer) { return; }

	const float UiScale = FMath::Max(0.01f, TouchState.UiScale);
	const float RadiusPx = FMath::Max(1.f, TouchState.StickRadius);

	bool bStickButtonDown = false;
	bool bViewDown = false;

	for (FSnorkelerTouchButtonState& Button : TouchState.Buttons)
	{
		Button.bPressed = false;
	}

	for (FSnorkelerTouchPoint& Point : Touches)
	{
		switch (Point.Role)
		{
		case ESnorkelerTouchRole::MoveStick:
		{
			// Offset from the anchor, clamped into the ring. Screen Y grows downward, so "up the
			// screen" is -Y and Input_Move's forward axis (Value.Y) is the negated screen delta.
			FVector2D Offset = Point.Current - Point.Anchor;
			// FVector2D is double-precision in UE5 (LWC); the touch maths is all screen pixels, so
			// it is narrowed explicitly rather than implicitly.
			const float Length = static_cast<float>(Offset.Size());
			if (Length > RadiusPx)
			{
				Offset *= RadiusPx / Length;
			}
			TouchState.StickAnchor = Point.Anchor;
			TouchState.StickThumb = Point.Anchor + Offset;

			float Magnitude = FMath::Clamp(static_cast<float>(Offset.Size()) / RadiusPx, 0.f, 1.f);
			const float DeadZone = FMath::Clamp(StickDeadZone, 0.f, 0.9f);
			if (Magnitude <= DeadZone)
			{
				TouchState.StickValue = FVector2D::ZeroVector;
				bSprintLatched = false;
				break;
			}
			// Rescale the live band back to 0..1 so the first millimetre past the dead zone is a
			// crawl rather than a jump.
			Magnitude = (Magnitude - DeadZone) / (1.f - DeadZone);

			const FVector2D Direction = Offset.GetSafeNormal();
			// Input_Move's convention (BuildInputAssets: D maps straight through, W is swizzled):
			// Value.X = right, Value.Y = forward.
			TouchState.StickValue = FVector2D(Direction.X * Magnitude, -Direction.Y * Magnitude);
			InjectVector(Swimmer->GetMoveAction(), FVector(TouchState.StickValue.X, TouchState.StickValue.Y, 0.f));

			// Auto-sprint: there is no fourth thumb for a sprint button on a phone, so a stick
			// pushed to the rim is the sprint. Hysteresis so it does not chatter on the threshold.
			const float On = FMath::Clamp(SprintThreshold, 0.05f, 1.f);
			const float Off = FMath::Clamp(FMath::Min(SprintReleaseThreshold, On), 0.f, On);
			bSprintLatched = bSprintLatched ? (Magnitude >= Off) : (Magnitude >= On);
			if (bSprintLatched)
			{
				InjectButton(Swimmer->GetSprintAction());
			}
			break;
		}

		case ESnorkelerTouchRole::Look:
		{
			// Per-frame drag, in reference pixels so the sensitivity is resolution independent.
			const FVector2D Delta = (Point.Current - Point.Previous) / UiScale;
			TouchState.LookPoint = Point.Current;
			if (!Delta.IsNearlyZero())
			{
				const float YSign = bInvertLookY ? -1.f : 1.f;
				// Input_Look feeds AddControllerYawInput / AddControllerPitchInput directly, so this
				// is the same value a mouse produces: +X yaws right, +Y (finger dragged DOWN the
				// screen) pitches down.
				InjectVector(Swimmer->GetLookAction(),
					FVector(Delta.X * LookSensitivity, Delta.Y * LookSensitivity * YSign, 0.f));
			}
			break;
		}

		case ESnorkelerTouchRole::Button:
		{
			const int32 Slot = static_cast<int32>(Point.Button);
			if (TouchState.Buttons.IsValidIndex(Slot))
			{
				TouchState.Buttons[Slot].bPressed = true;
			}
			switch (Point.Button)
			{
			case ESnorkelerTouchButton::Dive:
				// Injected every frame it is held: Input_DescendStarted duck-dives, then
				// Input_DescendTriggered keeps SetDescendHeld(true) alive, exactly like Space.
				InjectButton(Swimmer->GetDescendAction());
				break;
			case ESnorkelerTouchButton::Rise:
				InjectButton(Swimmer->GetAscendAction());
				break;
			case ESnorkelerTouchButton::Stick:
				InjectButton(Swimmer->GetStickAction());
				bStickButtonDown = true;
				break;
			case ESnorkelerTouchButton::View:
				bViewDown = true;
				break;
			default:
				break;
			}
			break;
		}

		default:
			break;
		}

		Point.Previous = Point.Current;
	}

	// VIEW is bound to ETriggerEvent::Started only, so one injected frame per press: holding the
	// button must not flip the camera back and forth.
	if (bViewDown && !bViewInjectedThisPress)
	{
		InjectButton(Swimmer->GetToggleViewAction());
		bViewInjectedThisPress = true;
	}
	else if (!bViewDown)
	{
		bViewInjectedThisPress = false;
	}

	// Flick arc: how far through FlickHoldTime the STICK button is. Clocked here rather than read off
	// the pawn because the pawn only knows it is primed once it already is - the point of the arc is
	// to show the wait.
	const UWorld* World = GetWorld();
	const double Now = World ? World->GetTimeSeconds() : 0.0;
	if (bStickButtonDown && !bStickButtonHeld)
	{
		StickButtonPressTime = Now;
	}
	bStickButtonHeld = bStickButtonDown;
	if (bStickButtonHeld && Swimmer->FlickHoldTime > 0.f)
	{
		TouchState.StickHoldFraction =
			FMath::Clamp(static_cast<float>(Now - StickButtonPressTime) / Swimmer->FlickHoldTime, 0.f, 1.f);
	}
	else
	{
		TouchState.StickHoldFraction = 0.f;
	}

	TouchState.bSprinting = bSprintLatched;
	TouchState.bAutoPilot = Swimmer->IsAutoPilot();
}

// ---------------------------------------------------------------------------
// Settings menu
// ---------------------------------------------------------------------------
// Canvas only, like the rest of this game's UI: the controller owns the layout, the selection and
// the input, and ASnorkelerHUD paints what GetSettingsMenu() reports. Opening it pauses the game and
// pushes an input component of its own on top of the stack, so the swimmer's Enhanced Input bindings
// need no "is a menu open?" test anywhere.
void ASnorkelerPlayerController::ToggleSettingsMenu()
{
	if (SettingsMenu.bOpen) { CloseSettingsMenu(); }
	else                    { OpenSettingsMenu(); }
}

void ASnorkelerPlayerController::OpenSettingsMenu()
{
	if (SettingsMenu.bOpen) { return; }

	if (!SettingsMenuInput)
	{
		UClass* ComponentClass = UInputSettings::GetDefaultInputComponentClass();
		if (!ComponentClass) { ComponentClass = UInputComponent::StaticClass(); }
		SettingsMenuInput = NewObject<UInputComponent>(this, ComponentClass, TEXT("SettingsMenuInput"));

		// Everything here is bExecuteWhenPaused: the game is paused for as long as the panel is up.
		auto BindMenuKey = [this](const FKey& Key, EInputEvent Event, void (ASnorkelerPlayerController::* Handler)())
		{
			SettingsMenuInput->BindKey(Key, Event, this, Handler).bExecuteWhenPaused = true;
		};
		const FKey UpKeys[]     = { EKeys::Up, EKeys::W, EKeys::Gamepad_DPad_Up };
		const FKey DownKeys[]   = { EKeys::Down, EKeys::S, EKeys::Gamepad_DPad_Down };
		const FKey LeftKeys[]   = { EKeys::Left, EKeys::A, EKeys::Gamepad_DPad_Left };
		const FKey RightKeys[]  = { EKeys::Right, EKeys::D, EKeys::Gamepad_DPad_Right };
		const FKey AcceptKeys[] = { EKeys::Enter, EKeys::SpaceBar, EKeys::Gamepad_FaceButton_Bottom };
		const FKey BackKeys[]   = { EKeys::BackSpace, EKeys::Gamepad_FaceButton_Right };
		for (const FKey& Key : UpKeys)     { BindMenuKey(Key, IE_Pressed, &ASnorkelerPlayerController::Menu_Up); }
		for (const FKey& Key : DownKeys)   { BindMenuKey(Key, IE_Pressed, &ASnorkelerPlayerController::Menu_Down); }
		for (const FKey& Key : LeftKeys)   { BindMenuKey(Key, IE_Pressed, &ASnorkelerPlayerController::Menu_Left); }
		for (const FKey& Key : RightKeys)  { BindMenuKey(Key, IE_Pressed, &ASnorkelerPlayerController::Menu_Right); }
		for (const FKey& Key : AcceptKeys) { BindMenuKey(Key, IE_Pressed, &ASnorkelerPlayerController::Menu_Accept); }
		for (const FKey& Key : BackKeys)   { BindMenuKey(Key, IE_Pressed, &ASnorkelerPlayerController::Menu_Back); }
		// On RELEASE, so the click that closes the panel cannot also reach the pusher on the way out.
		BindMenuKey(EKeys::LeftMouseButton, IE_Released, &ASnorkelerPlayerController::Menu_Click);
	}

	SettingsMenu.bOpen = true;
	SettingsMenu.Selected = 0;
	// Whatever was being held goes: the pawn will not see input again until the panel closes.
	ReleaseAllTouches();
	PushInputComponent(SettingsMenuInput);

	bMenuPausedGame = !IsPaused() && SetPause(true);

	bShowMouseCursor = true;
	FInputModeGameAndUI MenuInputMode;
	MenuInputMode.SetHideCursorDuringCapture(false);
	MenuInputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	SetInputMode(MenuInputMode);

	int32 SizeX = 0;
	int32 SizeY = 0;
	GetViewportSize(SizeX, SizeY);
	UpdateSettingsMenuLayout(SizeX, SizeY);
	double MouseX = 0.0;
	double MouseY = 0.0;
	if (GetMousePosition(MouseX, MouseY)) { LastMenuMouse = FVector2D(MouseX, MouseY); }

	UE_LOG(LogSnorkeler, Log, TEXT("[Settings] menu open (signal: %s)"),
		UwhSignalModeName(USnorkelerSettings::GetSignalMode()));
}

void ASnorkelerPlayerController::CloseSettingsMenu()
{
	if (!SettingsMenu.bOpen) { return; }

	SettingsMenu.bOpen = false;
	if (SettingsMenuInput) { PopInputComponent(SettingsMenuInput); }
	if (bMenuPausedGame)
	{
		SetPause(false);
		bMenuPausedGame = false;
	}
	bShowMouseCursor = false;
	SetInputMode(FInputModeGameOnly());
}

void ASnorkelerPlayerController::UpdateSettingsMenuLayout(int32 SizeX, int32 SizeY)
{
	if (SizeX <= 0 || SizeY <= 0) { return; }
	MenuLayoutX = SizeX;
	MenuLayoutY = SizeY;

	// Same 1280x720 reference every other piece of UI is quoted at.
	const float UiScale = SnorkelerTouchUiScale(SizeX, SizeY);
	SettingsMenu.UiScale = UiScale;

	const float PanelW = 640.f * UiScale;
	const float PanelH = 400.f * UiScale;
	const FVector2D Centre(SizeX * 0.5f, SizeY * 0.5f);
	SettingsMenu.PanelMin = Centre - FVector2D(PanelW, PanelH) * 0.5;
	SettingsMenu.PanelMax = SettingsMenu.PanelMin + FVector2D(PanelW, PanelH);

	const float RowLeft = static_cast<float>(SettingsMenu.PanelMin.X) + 30.f * UiScale;
	const float RowRight = static_cast<float>(SettingsMenu.PanelMax.X) - 30.f * UiScale;
	const float Top = static_cast<float>(SettingsMenu.PanelMin.Y);

	// Row tops / bottoms in reference pixels; the mode row leaves room for its two description lines.
	const float Bands[static_cast<int32>(ESnorkelerMenuRow::Count)][2] =
	{
		{ 78.f, 126.f },     // SignalMode  (description 132..192)
		{ 204.f, 246.f },    // TestStart
		{ 252.f, 294.f },    // TestStop
		{ 310.f, 352.f },    // Resume
	};

	SettingsMenu.Rows.SetNum(static_cast<int32>(ESnorkelerMenuRow::Count));
	for (int32 Index = 0; Index < SettingsMenu.Rows.Num(); ++Index)
	{
		FSnorkelerMenuRowRect& Row = SettingsMenu.Rows[Index];
		Row.Row = static_cast<ESnorkelerMenuRow>(Index);
		Row.Min = FVector2D(RowLeft, Top + Bands[Index][0] * UiScale);
		Row.Max = FVector2D(RowRight, Top + Bands[Index][1] * UiScale);
	}
}

void ASnorkelerPlayerController::TickSettingsMenu()
{
	int32 SizeX = 0;
	int32 SizeY = 0;
	GetViewportSize(SizeX, SizeY);
	if (SizeX != MenuLayoutX || SizeY != MenuLayoutY)
	{
		UpdateSettingsMenuLayout(SizeX, SizeY);
	}
	if (!SettingsMenu.bOpen) { return; }

	// Hover follows the mouse, but only once it has actually moved: otherwise a resting cursor would
	// fight the keyboard / gamepad selection every frame.
	double MouseX = 0.0;
	double MouseY = 0.0;
	if (!GetMousePosition(MouseX, MouseY)) { return; }
	const FVector2D Mouse(MouseX, MouseY);
	if (Mouse.Equals(LastMenuMouse, 0.5)) { return; }
	LastMenuMouse = Mouse;
	for (int32 Index = 0; Index < SettingsMenu.Rows.Num(); ++Index)
	{
		if (SettingsMenu.Rows[Index].Contains(Mouse))
		{
			SettingsMenu.Selected = Index;
			return;
		}
	}
}

void ASnorkelerPlayerController::Menu_Up()
{
	const int32 Count = SettingsMenu.Rows.Num();
	if (Count > 0) { SettingsMenu.Selected = (SettingsMenu.Selected + Count - 1) % Count; }
}

void ASnorkelerPlayerController::Menu_Down()
{
	const int32 Count = SettingsMenu.Rows.Num();
	if (Count > 0) { SettingsMenu.Selected = (SettingsMenu.Selected + 1) % Count; }
}

void ASnorkelerPlayerController::Menu_Left()
{
	if (SettingsMenu.Rows.IsValidIndex(SettingsMenu.Selected)
		&& SettingsMenu.Rows[SettingsMenu.Selected].Row == ESnorkelerMenuRow::SignalMode)
	{
		CycleSignalMode();
	}
}

void ASnorkelerPlayerController::Menu_Right()
{
	Menu_Left();   // two modes: either arrow is the same toggle
}

void ASnorkelerPlayerController::Menu_Accept()
{
	ActivateMenuRow(SettingsMenu.Selected);
}

void ASnorkelerPlayerController::Menu_Back()
{
	CloseSettingsMenu();
}

void ASnorkelerPlayerController::Menu_Click()
{
	if (!SettingsMenu.bOpen) { return; }
	double MouseX = 0.0;
	double MouseY = 0.0;
	if (!GetMousePosition(MouseX, MouseY)) { return; }
	const FVector2D Mouse(MouseX, MouseY);
	for (int32 Index = 0; Index < SettingsMenu.Rows.Num(); ++Index)
	{
		if (SettingsMenu.Rows[Index].Contains(Mouse))
		{
			SettingsMenu.Selected = Index;
			ActivateMenuRow(Index);
			return;
		}
	}
}

void ASnorkelerPlayerController::ActivateMenuRow(int32 RowIndex)
{
	if (!SettingsMenu.Rows.IsValidIndex(RowIndex)) { return; }
	switch (SettingsMenu.Rows[RowIndex].Row)
	{
	case ESnorkelerMenuRow::SignalMode: CycleSignalMode();   break;
	case ESnorkelerMenuRow::TestStart:  PreviewSignal(false); break;
	case ESnorkelerMenuRow::TestStop:   PreviewSignal(true);  break;
	default:                            CloseSettingsMenu();  break;
	}
}

void ASnorkelerPlayerController::CycleSignalMode()
{
	const EUwhSignalMode Current = USnorkelerSettings::GetSignalMode();
	const EUwhSignalMode Next = (Current == EUwhSignalMode::Buzzer) ? EUwhSignalMode::Pipe : EUwhSignalMode::Buzzer;
	// Saved straight away, and the station re-dresses itself on its next tick.
	USnorkelerSettings::SetSignalMode(Next);
}

void ASnorkelerPlayerController::PreviewSignal(bool bStopSignal)
{
	UWorld* World = GetWorld();
	if (!World) { return; }
	const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();
	if (!GM) { return; }
	if (AUwhDeckRefereeStation* Station = GM->GetSignalStation())
	{
		// bPreview: the game is paused behind the panel and the sound still has to be audible.
		Station->RequestSignal(bStopSignal ? EUwhSignalKind::Stop : EUwhSignalKind::Start, 0.f, true);
	}
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------
void ASnorkelerPlayerController::PlayerTick(float DeltaTime)
{
	// The cvar is polled rather than watched so `snorkeler.TouchControls 1` takes effect live in PIE.
	RefreshEnabled();

	if (bTouchControlsEnabled)
	{
		int32 SizeX = 0;
		int32 SizeY = 0;
		GetViewportSize(SizeX, SizeY);
		if (SizeX != LayoutViewportX || SizeY != LayoutViewportY)
		{
			UpdateLayout();
		}
		// Injected *before* Super, so ProcessInputStack (which Super::PlayerTick drives) consumes it
		// on this frame instead of the next one.
		InjectTouchInput();
	}

	Super::PlayerTick(DeltaTime);
}
