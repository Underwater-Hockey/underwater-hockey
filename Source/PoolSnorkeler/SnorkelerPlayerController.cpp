#include "SnorkelerPlayerController.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCameraRig.h"
#include "SnorkelerCharacter.h"
#include "UwhRefDeskGameMode.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerSubBox.h"
#include "OlympicPoolActor.h"
#include "SnorkelerAIController.h"
#include "SnorkelerLocalization.h"
#include "SnorkelerPlayerProfile.h"
#include "SnorkelerVenue.h"
#include "SnorkelerSettings.h"
#include "SnorkelerGraphicsSettings.h"
#include "CoachCameraPawn.h"
#include "UwhPlaybookSubsystem.h"
#include "UwhGoalActor.h"
#include "Components/BoxComponent.h"
#include "RHIStats.h"
#include "PuckActor.h"
#include "SimHarness.h"
#include "SnorkelerMovementComponent.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "TimerManager.h"
#include "GameFramework/GameModeBase.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGameMode.h"

#include "Components/InputComponent.h"
#include "Containers/Ticker.h"
#include "EngineUtils.h"
#include "PuckActor.h"
#include "UnrealClient.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "HAL/PlatformProcess.h"

/** The app's Privacy Policy / Terms of Use page (Store/web/privacy-and-terms.html on Vercel); /privacy and /terms
    redirect to the two sections. */
static const TCHAR* const SnorkelerLegalUrl = TEXT("https://underwater-hockey.vercel.app");
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/PlatformTime.h"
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
#include "Misc/App.h"

#if PLATFORM_IOS
// Objective-C: UBT compiles every .cpp as Objective-C++ on Apple platforms.
#include "IOS/IOSAppDelegate.h"
#include "IOS/IOSView.h"
#endif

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

// Diagnostics for the on-device "right-edge buttons never register" report: a crosshair on every
// finger plus a readout of the raw touch Location, the scaled one and the viewport size, and one log
// line per press. If the crosshair is not under the finger, the touch and the viewport are in
// different pixel spaces and snorkeler.TouchScale is the knob.
static TAutoConsoleVariable<int32> CVarSnorkelerTouchDebug(
	TEXT("snorkeler.TouchDebug"),
	0,
	TEXT("1 = draw a crosshair where the engine reports each finger and log every touch press."),
	ECVF_Default);

static TAutoConsoleVariable<float> CVarSnorkelerTouchScale(
	TEXT("snorkeler.TouchScale"),
	0.f,
	TEXT("Multiplier applied to every touch Location before it is hit-tested against the on-screen\n")
	TEXT("controls. 0 = automatic (1.0 unless the platform reports a mismatch)."),
	ECVF_Default);

namespace
{
	/** The 1280x720 reference scale the look drag and the flick-aim dead zone are still tuned in. */
	float SnorkelerTouchUiScale(int32 ViewportX, int32 ViewportY)
	{
		if (ViewportX <= 0 || ViewportY <= 0) { return 1.f; }
		return FMath::Clamp(FMath::Min(ViewportX / 1280.f, ViewportY / 720.f), 0.5f, 4.f);
	}

	/** Floors on the UI safe area, pt. A desktop window reports no insets at all, and a phone's top and
	    bottom insets in landscape can be zero. */
	constexpr float SnorkelerUiSafeSidePoints = 16.f;
	constexpr float SnorkelerUiSafeTopPoints = 10.f;
	constexpr float SnorkelerUiSafeBottomPoints = 10.f;

	/** MenuSliderPointer / HandleMenuPress pointer id of the mouse (finger indices are 0 and up). */
	constexpr int32 SnorkelerMenuMousePointer = -2;

	/** A touch and a mouse press on the menu this close together are one click seen twice (mouse-as-touch;
	    both halves land in the same input pass). Short, so a deliberate second click (END GAME's
	    confirmation) is never mistaken for the echo of the first. */
	constexpr double SnorkelerMenuDuplicatePressSeconds = 0.15;

	/** The value a slider item takes at viewport X, clamped to its track. */
	float SnorkelerMenuSliderValueAt(const FSnorkelerMenuItem& Item, double ScreenX)
	{
		const float Span = Item.SliderTrackRight - Item.SliderTrackLeft;
		const float Alpha = (Span > 1.f) ? FMath::Clamp(static_cast<float>(ScreenX - Item.SliderTrackLeft) / Span, 0.f, 1.f) : 0.f;
		return FMath::Lerp(Item.SliderMin, Item.SliderMax, Alpha);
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

	// The pause menu: while the game is paused this controller keeps a full tick (PlayerTick lays the menu
	// out and polls the cvar) and its own menu bindings keep firing (bExecuteWhenPaused in
	// SetupInputComponent). The pawn's Enhanced Input actions do not trigger while paused, and nothing is
	// injected while the menu is open, so the swimmer stays still.
	PrimaryActorTick.bTickEvenWhenPaused = true;
	bShouldPerformFullTickWhenPaused = true;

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
	// The saved venue is dressed at level start, behind the setup menu (docs/venues.md). Does
	// nothing in a render-less process.
	GetVenueActor();
	// The saved GAME SPEED (slow motion) as the world's time dilation; also a no-op without rendering.
	if (IsLocalController())
	{
		USnorkelerPlayerProfile::ApplyGameSpeed(this);
		USnorkelerGraphicsSettings::Apply(GetWorld());
	}
#if !UE_BUILD_SHIPPING
	// Store-screenshot automation (docs/app_store_assets.md 5.2): a one-line trigger file dropped
	// into the app's Saved dir runs one PhotoMode shot a few seconds after launch, then is deleted.
	{
		const FString TriggerPath = FPaths::ProjectSavedDir() / TEXT("photoshot.txt");
		FString Trigger;
		if (IsLocalController() && FFileHelper::LoadFileToString(Trigger, *TriggerPath))
		{
			IFileManager::Get().Delete(*TriggerPath);
			Trigger = Trigger.TrimStartAndEnd();
			UE_LOG(LogSnorkeler, Log, TEXT("[Photo] trigger file: '%s'"), *Trigger);
			FTimerHandle TriggerTimer;
			GetWorldTimerManager().SetTimer(TriggerTimer,
				FTimerDelegate::CreateWeakLambda(this, [this, Trigger]() { PhotoMode(Trigger); }), 3.0f, false);
		}
	}
#endif
}

void ASnorkelerPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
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
	// All three also run while the game is paused, so the pause menu can be tapped.
	InputComponent->BindTouch(EInputEvent::IE_Pressed, this, &ASnorkelerPlayerController::OnTouchBegin).bExecuteWhenPaused = true;
	InputComponent->BindTouch(EInputEvent::IE_Repeat, this, &ASnorkelerPlayerController::OnTouchMoved).bExecuteWhenPaused = true;
	InputComponent->BindTouch(EInputEvent::IE_Released, this, &ASnorkelerPlayerController::OnTouchEnd).bExecuteWhenPaused = true;

	// Game setup / pause menu on keyboard / mouse / gamepad (touch goes through OnTouchBegin). None of
	// these consume the key: LMB is also the pawn's stick button, and the pawn's Enhanced Input mappings
	// must keep seeing it. Every one of them works while paused - that is when the pause menu is up.
	auto MenuBinding = [](FInputBinding& Binding)
	{
		Binding.bConsumeInput = false;
		Binding.bExecuteWhenPaused = true;
	};
	MenuBinding(InputComponent->BindKey(EKeys::M, IE_Pressed, this, &ASnorkelerPlayerController::ToggleMenu));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_Special_Right, IE_Pressed, this, &ASnorkelerPlayerController::ToggleMenu));
	MenuBinding(InputComponent->BindKey(EKeys::One, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey1));
	MenuBinding(InputComponent->BindKey(EKeys::Two, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey2));
	MenuBinding(InputComponent->BindKey(EKeys::Three, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey3));
	MenuBinding(InputComponent->BindKey(EKeys::Four, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey4));
	MenuBinding(InputComponent->BindKey(EKeys::Five, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey5));
	MenuBinding(InputComponent->BindKey(EKeys::Six, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey6));
	MenuBinding(InputComponent->BindKey(EKeys::Seven, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey7));
	MenuBinding(InputComponent->BindKey(EKeys::Eight, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey8));
	MenuBinding(InputComponent->BindKey(EKeys::Nine, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey9));
	MenuBinding(InputComponent->BindKey(EKeys::Zero, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuKey0));
	MenuBinding(InputComponent->BindKey(EKeys::BackSpace, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuBack));
	MenuBinding(InputComponent->BindKey(EKeys::Escape, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuBack));
	MenuBinding(InputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuMouseClick));
	// Gamepad: without these a pad could open the menu (Start) but choose nothing in it, so a gamepad-only
	// player could not even start a game. Each handler returns at once while the menu is closed, so A / B
	// still reach the swimmer's dive / rise mappings in play.
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_DPad_Up, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadUp));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_DPad_Down, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadDown));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_DPad_Left, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadLeft));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_DPad_Right, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadRight));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_LeftStick_Up, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadUp));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_LeftStick_Down, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadDown));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_LeftStick_Left, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadLeft));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_LeftStick_Right, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadRight));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_FaceButton_Bottom, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadAccept));
	MenuBinding(InputComponent->BindKey(EKeys::Gamepad_FaceButton_Right, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadBack));
	MenuBinding(InputComponent->BindKey(EKeys::Up, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadUp));
	MenuBinding(InputComponent->BindKey(EKeys::Down, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadDown));
	MenuBinding(InputComponent->BindKey(EKeys::Left, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadLeft));
	MenuBinding(InputComponent->BindKey(EKeys::Right, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadRight));
	MenuBinding(InputComponent->BindKey(EKeys::Enter, IE_Pressed, this, &ASnorkelerPlayerController::OnMenuPadAccept));

	// The coach row on a keyboard (docs/coach_mode.md "In the app"). None of these letters is one the coach
	// camera or the swimmer maps, and each handler returns at once unless the coach camera is up. P also works
	// while the world is frozen, which is the point of it.
	MenuBinding(InputComponent->BindKey(EKeys::P, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeyPlay));
	MenuBinding(InputComponent->BindKey(EKeys::N, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeyNext));
	MenuBinding(InputComponent->BindKey(EKeys::R, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeyReplay));
	MenuBinding(InputComponent->BindKey(EKeys::X, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeySpeed));
	MenuBinding(InputComponent->BindKey(EKeys::C, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeyCamera));
	MenuBinding(InputComponent->BindKey(EKeys::G, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeyNextEvent));
	MenuBinding(InputComponent->BindKey(EKeys::RightBracket, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeyNextEvent));
	MenuBinding(InputComponent->BindKey(EKeys::LeftBracket, IE_Pressed, this, &ASnorkelerPlayerController::OnCoachKeyPrevEvent));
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
namespace
{
	/** Bumped whenever the platform's safe-area insets change (see GetSafeAreaPadding). */
	uint32 GSnorkelerSafeAreaRevision = 0;
#if PLATFORM_ANDROID
	/** How often Android re-reads the insets at an unchanged viewport size. */
	constexpr double SnorkelerSafeAreaRequerySeconds = 0.5;
#endif
}

uint32 ASnorkelerPlayerController::GetSafeAreaRevision()
{
	return GSnorkelerSafeAreaRevision;
}

// FDisplayMetrics::RebuildDisplayMetrics walks the monitor list, so the platform half of this is
// cached against the viewport size rather than rebuilt for every HUD element every frame. The
// padding it returns is in *display* pixels; on iOS with r.MobileContentScaleFactor below 1 the
// viewport is smaller than the display, so it is scaled across.
FSnorkelerSafeArea ASnorkelerPlayerController::GetSafeAreaPadding(int32 ViewportX, int32 ViewportY, float FallbackFraction)
{
	static int32 CachedViewportX = -1;
	static int32 CachedViewportY = -1;
	static FSnorkelerSafeArea CachedPlatformPad;
#if PLATFORM_ANDROID
	static double LastQuerySeconds = -1.0;
#endif

	FSnorkelerSafeArea Pad;

	if (ViewportX > 0 && ViewportY > 0)
	{
		// Android also has to be asked again while the viewport stays the same size. The build is
		// SensorLandscape with bUseDisplayCutout, and a cutout inset is one-sided: turning the phone
		// over keeps the viewport size but moves the cutout to the other edge. The insets also arrive
		// from Java after the window is laid out, which can be after the first HUD frame, and a zero
		// cached then was kept for good. So it is re-read twice a second. iOS landscape insets are
		// symmetric, and desktop monitors report none, so both keep the one-off read.
		static float CachedDebugTitleRatio = -1.f;
		const float DebugTitleRatioNow = FDisplayMetrics::GetDebugTitleSafeZoneRatio();
		bool bRequery = (ViewportX != CachedViewportX || ViewportY != CachedViewportY
			|| !FMath::IsNearlyEqual(DebugTitleRatioNow, CachedDebugTitleRatio, 0.0001f));
#if PLATFORM_ANDROID
		const double NowSeconds = FPlatformTime::Seconds();
		bRequery = bRequery || LastQuerySeconds < 0.0 || (NowSeconds - LastQuerySeconds) > SnorkelerSafeAreaRequerySeconds;
#endif
		if (bRequery)
		{
#if PLATFORM_ANDROID
			LastQuerySeconds = NowSeconds;
#endif
			const FSnorkelerSafeArea PreviousPad = CachedPlatformPad;
			CachedViewportX = ViewportX;
			CachedViewportY = ViewportY;
			CachedDebugTitleRatio = DebugTitleRatioNow;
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
			// Anything laid out once from these insets (the touch cluster) watches this counter.
			if (!FMath::IsNearlyEqual(PreviousPad.Left, CachedPlatformPad.Left, 0.5f)
				|| !FMath::IsNearlyEqual(PreviousPad.Right, CachedPlatformPad.Right, 0.5f)
				|| !FMath::IsNearlyEqual(PreviousPad.Top, CachedPlatformPad.Top, 0.5f)
				|| !FMath::IsNearlyEqual(PreviousPad.Bottom, CachedPlatformPad.Bottom, 0.5f))
			{
				++GSnorkelerSafeAreaRevision;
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

float ASnorkelerPlayerController::GetPointScale(int32 ViewportX, int32 ViewportY)
{
	if (ViewportX <= 0 || ViewportY <= 0) { return 1.f; }

#if PLATFORM_IOS
	// The game view fills the screen and its frame is in points, so viewport pixels / frame points is the
	// real scale whatever r.MobileContentScaleFactor renders at. Read from the game thread exactly as
	// FDisplayMetrics::RebuildDisplayMetrics (GetSafeAreaPadding) already reads the same view. Only a
	// successful measurement is cached, so a view that is not laid out yet is simply asked again.
	static int32 CachedViewportX = -1;
	static int32 CachedViewportY = -1;
	static float CachedPointScale = 0.f;
	if (ViewportX != CachedViewportX || ViewportY != CachedViewportY)
	{
		if (IOSAppDelegate* Delegate = [IOSAppDelegate GetDelegate])
		{
			if (FIOSView* View = Delegate.IOSView)
			{
				const CGSize FrameSize = View.frame.size;
				const double LongSidePoints = FMath::Max(static_cast<double>(FrameSize.width), static_cast<double>(FrameSize.height));
				if (LongSidePoints > 100.0)
				{
					const float Measured = static_cast<float>(static_cast<double>(FMath::Max(ViewportX, ViewportY)) / LongSidePoints);
					if (Measured > 0.5f && Measured < 6.f)
					{
						CachedViewportX = ViewportX;
						CachedViewportY = ViewportY;
						CachedPointScale = Measured;
					}
				}
			}
		}
	}
	if (ViewportX == CachedViewportX && ViewportY == CachedViewportY && CachedPointScale > 0.f)
	{
		return CachedPointScale;
	}
#endif

	// Everywhere else the window is treated as a landscape iPhone 16 Pro (874 x 402 pt), so PIE shows the
	// layout the phone gets.
	return FMath::Clamp(FMath::Min(ViewportX / 874.f, ViewportY / 402.f), 0.75f, 4.f);
}

FSnorkelerSafeArea ASnorkelerPlayerController::GetUiSafeArea(int32 ViewportX, int32 ViewportY)
{
	FSnorkelerSafeArea Pad = GetSafeAreaPadding(ViewportX, ViewportY, 0.f);
	const float PointPx = GetPointScale(ViewportX, ViewportY);
	Pad.Left = FMath::Max(Pad.Left, SnorkelerUiSafeSidePoints * PointPx);
	Pad.Right = FMath::Max(Pad.Right, SnorkelerUiSafeSidePoints * PointPx);
	Pad.Top = FMath::Max(Pad.Top, SnorkelerUiSafeTopPoints * PointPx);
	Pad.Bottom = FMath::Max(Pad.Bottom, SnorkelerUiSafeBottomPoints * PointPx);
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
	LayoutSafeAreaRevision = GetSafeAreaRevision();

	const float PointPx = GetPointScale(SizeX, SizeY);
	TouchState.UiScale = SnorkelerTouchUiScale(SizeX, SizeY);
	TouchState.PointScale = PointPx;
	TouchState.StickRadius = FMath::Max(8.f, StickRadius * PointPx);

	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);

	if (TouchState.Buttons.Num() != static_cast<int32>(ESnorkelerTouchButton::Count))
	{
		TouchState.Buttons.SetNum(static_cast<int32>(ESnorkelerTouchButton::Count));
		for (int32 Index = 0; Index < TouchState.Buttons.Num(); ++Index)
		{
			TouchState.Buttons[Index].Button = static_cast<ESnorkelerTouchButton>(Index);
		}
	}

	const float SideR = FMath::Max(8.f, ButtonRadius * PointPx);
	const float StickR = FMath::Max(8.f, StickButtonRadius * PointPx);
	const float ViewR = FMath::Max(6.f, ViewButtonRadius * PointPx);
	const float Gap = FMath::Max(0.f, ButtonSpacing * PointPx);
	const float SafeRight = static_cast<float>(SizeX) - Safe.Right;
	const float SafeBottom = static_cast<float>(SizeY) - Safe.Bottom;

	// CAMERA RIG (docs/camera_rig.md): the right thumb has AUTO where STICK sits and a vertical ZOOM track
	// above it; the swimmer's DIVE / RISE / STICK / VIEW get radius 0, which both the hit test and
	// DrawTouchControls already read as "not there". MENU is the same in both.
	const bool bRig = (GetCameraRig() != nullptr);
	bLayoutForCameraRig = bRig;
	TouchState.bCameraRig = bRig;

	// The thumb cluster: STICK, the button pressed most, where the right thumb rests in the bottom-right
	// corner; DIVE and RISE fanned round it at DiveButtonAngle / RiseButtonAngle, one ButtonSpacing clear.
	FSnorkelerTouchButtonState& StickButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Stick)];
	StickButton.Radius = StickR;
	StickButton.Centre = FVector2D(SafeRight - ButtonMarginX * PointPx - StickR, SafeBottom - ButtonMarginY * PointPx - StickR);

	auto PlaceAroundStick = [&](ESnorkelerTouchButton Which, float AngleDegrees)
	{
		FSnorkelerTouchButtonState& Placed = TouchState.Buttons[static_cast<int32>(Which)];
		const float AngleRad = FMath::DegreesToRadians(AngleDegrees);
		const float CentreDistance = StickR + Gap + SideR;
		// Screen Y grows downward, so a counter-clockwise angle subtracts its sine.
		const float PlacedX = FMath::Min(static_cast<float>(StickButton.Centre.X) + FMath::Cos(AngleRad) * CentreDistance, SafeRight - SideR);
		const float PlacedY = FMath::Clamp(static_cast<float>(StickButton.Centre.Y) - FMath::Sin(AngleRad) * CentreDistance,
			Safe.Top + SideR, SafeBottom - SideR);
		Placed.Radius = SideR;
		Placed.Centre = FVector2D(PlacedX, PlacedY);
	};
	PlaceAroundStick(ESnorkelerTouchButton::Dive, DiveButtonAngle);
	PlaceAroundStick(ESnorkelerTouchButton::Rise, RiseButtonAngle);

	FSnorkelerTouchButtonState& ViewButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::View)];
	ViewButton.Radius = ViewR;
	ViewButton.Centre = FVector2D(SafeRight - ViewR, Safe.Top + ViewR);

	// MENU: the same small disc as VIEW, mirrored into the top-left corner.
	FSnorkelerTouchButtonState& MenuButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Menu)];
	MenuButton.Radius = ViewR;
	MenuButton.Centre = FVector2D(Safe.Left + ViewR, Safe.Top + ViewR);

	// REF (the Ref Desk, docs/tournament_manager.md): the same small disc, straight under MENU. The AIR gauge
	// runs to MENU's right, so the left edge below it is the free spot.
	FSnorkelerTouchButtonState& RefButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Ref)];
	RefButton.Radius = ViewR;
	RefButton.Centre = FVector2D(Safe.Left + ViewR, Safe.Top + ViewR * 3.f + Gap);

	// AUTO and the ZOOM track. AUTO takes STICK's disc (same spot, same radius: it is the rig's most-pressed
	// button and the thumb already knows where that is). The track stands on the safe right edge above it,
	// 1x at the bottom and MaxZoom at the top, with room under it for the "1x" end label; on a short screen
	// it is cut down rather than run into the top-right corner.
	FSnorkelerTouchButtonState& AutoButton = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Auto)];
	if (bRig)
	{
		AutoButton.Radius = StickButton.Radius;
		AutoButton.Centre = StickButton.Centre;
		StickButton.Radius = 0.f;
		TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Dive)].Radius = 0.f;
		TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Rise)].Radius = 0.f;
		ViewButton.Radius = 0.f;
		RefButton.Radius = 0.f;

		const float TrackX = SafeRight - FMath::Max(0.f, ZoomSliderMarginX) * PointPx;
		const float TrackBottom = static_cast<float>(AutoButton.Centre.Y) - AutoButton.Radius - 26.f * PointPx;
		const float TrackTopLimit = Safe.Top + 40.f * PointPx;
		const float TrackTop = FMath::Max(TrackTopLimit, TrackBottom - FMath::Max(0.f, ZoomSliderLength) * PointPx);
		TouchState.ZoomTrackTop = FVector2D(TrackX, TrackTop);
		TouchState.ZoomTrackBottom = FVector2D(TrackX, TrackBottom);
		TouchState.ZoomTrackWidth = FMath::Max(8.f, ZoomSliderWidth * PointPx);
	}
	else
	{
		AutoButton.Radius = 0.f;
		AutoButton.Centre = StickButton.Centre;
		TouchState.ZoomTrackTop = FVector2D::ZeroVector;
		TouchState.ZoomTrackBottom = FVector2D::ZeroVector;
		TouchState.ZoomTrackWidth = 0.f;
	}

	// The coach row (docs/coach_mode.md "In the app"): REPLAY, PLAY / PAUSE, NEXT, SPEED, CAMERA along the
	// bottom-right, right-aligned where the thumb cluster sits, PLAY / PAUSE a size up. The left of the screen
	// stays the pan stick and the right the orbit drag, as InjectCoachTouchInput already reads them; MENU is
	// unchanged. The swimmer's cluster and VIEW are radius 0 while it is up.
	const bool bCoach = IsCoachCameraActive();
	bLayoutForCoach = bCoach;
	TouchState.bCoachControls = bCoach;
	static const ESnorkelerTouchButton CoachRow[] =
	{
		ESnorkelerTouchButton::CoachReplay, ESnorkelerTouchButton::CoachPlay, ESnorkelerTouchButton::CoachNext,
		ESnorkelerTouchButton::CoachSpeed, ESnorkelerTouchButton::CoachCamera,
	};
	if (bCoach)
	{
		StickButton.Radius = 0.f;
		TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Dive)].Radius = 0.f;
		TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Rise)].Radius = 0.f;
		ViewButton.Radius = 0.f;
		AutoButton.Radius = 0.f;
		RefButton.Radius = 0.f;

		const float SmallR = FMath::Max(8.f, CoachButtonRadius * PointPx);
		const float PlayR = FMath::Max(SmallR, CoachPlayButtonRadius * PointPx);
		const float RowY = SafeBottom - ButtonMarginY * PointPx - PlayR;
		float RightEdge = SafeRight - ButtonMarginX * PointPx;
		for (int32 Index = UE_ARRAY_COUNT(CoachRow) - 1; Index >= 0; --Index)
		{
			FSnorkelerTouchButtonState& Placed = TouchState.Buttons[static_cast<int32>(CoachRow[Index])];
			Placed.Radius = (CoachRow[Index] == ESnorkelerTouchButton::CoachPlay) ? PlayR : SmallR;
			Placed.Centre = FVector2D(RightEdge - Placed.Radius, RowY);
			RightEdge -= Placed.Radius * 2.f + Gap;
		}
	}
	else
	{
		for (const ESnorkelerTouchButton Which : CoachRow)
		{
			TouchState.Buttons[static_cast<int32>(Which)].Radius = 0.f;
		}
	}
}

// ---------------------------------------------------------------------------
// Touch events
// ---------------------------------------------------------------------------
FSnorkelerTouchPoint* ASnorkelerPlayerController::FindTouch(int32 FingerIndex)
{
	for (FSnorkelerTouchPoint& Point : Touches)
	{
		if (Point.FingerIndex == FingerIndex && !Point.bReleasePending) { return &Point; }
	}
	return nullptr;
}

FVector2D ASnorkelerPlayerController::GetTouchLocationScale() const
{
	const float Override = CVarSnorkelerTouchScale.GetValueOnGameThread();
	if (Override > 0.f)
	{
		return FVector2D(Override, Override);
	}

#if PLATFORM_IOS
	// FIOSView scales every UITouch by _ViewSize / frame.size (IOSView.cpp), and _ViewSize has more
	// than one writer. FIOSWindow::OnScaleFactorChanged - the r.MobileContentScaleFactor sink, which
	// fires when the device profile applies 2.0 after the view already exists - recomputes it from
	// [View frame], i.e. in POINTS, while the viewport keeps rendering at points x 2. Until something
	// calls FDisplayMetrics::RebuildDisplayMetrics again every touch then arrives at half its real
	// position, and the buttons up the right edge are simply out of reach. Reading ViewSize back and
	// scaling by viewport / ViewSize is exact in both states (1.0 when they already agree).
	if (LayoutViewportX > 0 && LayoutViewportY > 0)
	{
		if (IOSAppDelegate* Delegate = [IOSAppDelegate GetDelegate])
		{
			if (FIOSView* View = Delegate.IOSView)
			{
				const CGSize ViewSize = View.ViewSize;
				if (ViewSize.width > 0.0 && ViewSize.height > 0.0)
				{
					// A sane band only: anything outside it is a half-initialised view, not a real scale.
					const double ScaleX = static_cast<double>(LayoutViewportX) / ViewSize.width;
					const double ScaleY = static_cast<double>(LayoutViewportY) / ViewSize.height;
					if (ScaleX > 0.2 && ScaleX < 5.0 && ScaleY > 0.2 && ScaleY < 5.0)
					{
						return FVector2D(ScaleX, ScaleY);
					}
				}
			}
		}
	}
#endif

	return FVector2D(1.0, 1.0);
}

FVector2D ASnorkelerPlayerController::TouchToViewport(const FVector& Location) const
{
	const FVector2D Scale = GetTouchLocationScale();
	return FVector2D(Location.X * Scale.X, Location.Y * Scale.Y);
}

void ASnorkelerPlayerController::OnTouchBegin(ETouchIndex::Type FingerIndex, FVector Location)
{
	if (ScenarioEditor.IsOpen())
	{
		const double Now = FPlatformTime::Seconds();
		if (Now - LastMenuMousePressSeconds < SnorkelerMenuDuplicatePressSeconds)
		{
			LastMenuMousePressSeconds = -1.0;
			return;
		}
		LastMenuTouchPressSeconds = Now;
		ScenarioEditor.HandlePointerDown(this, TouchToViewport(Location), true, static_cast<int32>(FingerIndex));
		return;
	}
	// The setup menu takes every press while it is open; nothing reaches the controls underneath.
	if (MenuState.bOpen)
	{
		const double Now = FPlatformTime::Seconds();
		if (Now - LastMenuMousePressSeconds < SnorkelerMenuDuplicatePressSeconds)
		{
			// The mouse half of a mouse-as-touch click already pressed this item; the pair is used up.
			LastMenuMousePressSeconds = -1.0;
			return;
		}
		LastMenuTouchPressSeconds = Now;
		HandleMenuPress(TouchToViewport(Location), static_cast<int32>(FingerIndex));
		return;
	}

	if (!bTouchControlsEnabled) { return; }

	// The very first touch of a session can land before any PlayerTick has run.
	if (LayoutViewportX <= 0 || LayoutViewportY <= 0) { UpdateLayout(); }
	if (LayoutViewportX <= 0) { return; }

	const FVector2D Screen = TouchToViewport(Location);

	TouchState.DebugLastRaw = FVector2D(Location.X, Location.Y);
	TouchState.DebugLastScaled = Screen;
	if (CVarSnorkelerTouchDebug.GetValueOnGameThread() > 0)
	{
		const FSnorkelerTouchButtonState& StickBtn = TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Stick)];
		UE_LOG(LogSnorkeler, Log,
			TEXT("[Touch] press finger %d raw (%.0f, %.0f) -> (%.0f, %.0f) scale (%.3f, %.3f)  viewport %dx%d  STICK btn (%.0f, %.0f) r %.0f"),
			static_cast<int32>(FingerIndex), Location.X, Location.Y, Screen.X, Screen.Y,
			GetTouchLocationScale().X, GetTouchLocationScale().Y, LayoutViewportX, LayoutViewportY,
			StickBtn.Centre.X, StickBtn.Centre.Y, StickBtn.Radius);
	}

	const int32 Index = static_cast<int32>(FingerIndex);
	if (FindTouch(Index)) { return; }                                    // a Began without an Ended
	int32 LiveCount = 0;
	for (const FSnorkelerTouchPoint& Existing : Touches)
	{
		if (!Existing.bReleasePending) { ++LiveCount; }
	}
	if (LiveCount >= FMath::Max(1, MaxTouchPoints)) { return; }

	FSnorkelerTouchPoint Point;
	Point.FingerIndex = Index;
	Point.Anchor = Screen;
	Point.Current = Screen;
	Point.Previous = Screen;

	// Buttons are on top of everything, so they are tested first even though they sit in the look
	// area. Fingers are not cursors: the target is ButtonHitSlop bigger than the drawn disc. In the thumb
	// cluster those enlarged targets overlap, so the press goes to the button the finger is most inside
	// (smallest distance / radius), not simply the first one in the list.
	const float Slop = FMath::Max(1.f, ButtonHitSlop);
	const FSnorkelerTouchButtonState* HitButton = nullptr;
	float HitRelativeDistance = TNumericLimits<float>::Max();
	for (const FSnorkelerTouchButtonState& Button : TouchState.Buttons)
	{
		if (Button.Radius <= 0.f) { continue; }
		const float RelativeDistance = static_cast<float>(FVector2D::Distance(Screen, Button.Centre)) / Button.Radius;
		if (RelativeDistance <= Slop && RelativeDistance < HitRelativeDistance)
		{
			HitRelativeDistance = RelativeDistance;
			HitButton = &Button;
		}
	}
	if (HitButton)
	{
		// MENU is an action, not a held control: open the menu and track nothing.
		if (HitButton->Button == ESnorkelerTouchButton::Menu)
		{
			// Counts as a menu press, so the mouse half of a mouse-as-touch click cannot also press whatever
			// the freshly opened menu has under the MENU button.
			LastMenuTouchPressSeconds = FPlatformTime::Seconds();
			OpenMenu();
			return;
		}
		// REF is an action too: it reopens the level as the Ref Desk, so nothing after it matters.
		if (HitButton->Button == ESnorkelerTouchButton::Ref)
		{
			AUwhRefDeskGameMode::OpenRefDesk(this);
			return;
		}
		const ESnorkelerTouchButton HitWhich = HitButton->Button;
		// The coach row acts on the press; the finger is still tracked so the disc lights while it is down.
		if (HitWhich >= ESnorkelerTouchButton::CoachReplay && HitWhich <= ESnorkelerTouchButton::CoachCamera)
		{
			PressCoachButton(HitWhich);
			if (FindTouch(Index)) { return; }
			Point.Role = ESnorkelerTouchRole::Button;
			Point.Button = HitWhich;
			Touches.Add(Point);
			return;
		}
		Point.Role = ESnorkelerTouchRole::Button;
		Point.Button = HitButton->Button;
		Touches.Add(Point);
		return;
	}

	// REPLAY: timeline scrubber & next-event button at the bottom of the screen.
	if (TryHandleReplayTimelineInput(Screen, true))
	{
		return;
	}

	// CAMERA RIG: the ZOOM track is a strip, not a disc, so it gets its own test, before the left / right
	// split because it lives in the look area. One finger at a time; the zoom follows its Y from this
	// very frame (InjectRigTouchInput reads Point.Current), so a tap on the track is a jump to that zoom.
	if (TouchState.bCameraRig && TouchState.ZoomTrackBottom.Y > TouchState.ZoomTrackTop.Y)
	{
		const float HalfW = TouchState.ZoomTrackWidth * 0.5f * FMath::Max(1.f, ButtonHitSlop);
		const float EndSlop = TouchState.ZoomTrackWidth * 0.5f;
		const bool bOnTrack = FMath::Abs(static_cast<float>(Screen.X - TouchState.ZoomTrackTop.X)) <= HalfW
			&& Screen.Y >= TouchState.ZoomTrackTop.Y - EndSlop
			&& Screen.Y <= TouchState.ZoomTrackBottom.Y + EndSlop;
		if (bOnTrack)
		{
			if (!TouchState.bZoomActive)
			{
				Point.Role = ESnorkelerTouchRole::ZoomSlider;
				TouchState.bZoomActive = true;
				Touches.Add(Point);
			}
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
		return;
	}

	// Coach camera only: a SECOND finger on the right half is the zoom (its vertical drag). A
	// swimmer has no use for one, so this is the only place the scheme differs, and it is gated on
	// the coach camera being the possessed pawn.
	if (IsCoachCameraActive())
	{
		Point.Role = ESnorkelerTouchRole::CoachZoom;
		Touches.Add(Point);
	}
}

void ASnorkelerPlayerController::OnTouchMoved(ETouchIndex::Type FingerIndex, FVector Location)
{
	if (ScenarioEditor.IsOpen())
	{
		ScenarioEditor.HandlePointerMove(this, TouchToViewport(Location), static_cast<int32>(FingerIndex));
		return;
	}
	if (bDraggingReplayTimeline && !MenuState.bOpen)
	{
		TryHandleReplayTimelineInput(TouchToViewport(Location), false);
		return;
	}
	if (MenuState.bOpen && MenuSliderPointer == static_cast<int32>(FingerIndex))
	{
		DragMenuSlider(TouchToViewport(Location).X);
		return;
	}
	if (FSnorkelerTouchPoint* Point = FindTouch(static_cast<int32>(FingerIndex)))
	{
		Point->Current = TouchToViewport(Location);
	}
}

void ASnorkelerPlayerController::ClearRoleState(ESnorkelerTouchRole InRole)
{
	switch (InRole)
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
	case ESnorkelerTouchRole::ZoomSlider:
		TouchState.bZoomActive = false;
		break;
	default:
		break;
	}
}

void ASnorkelerPlayerController::OnTouchEnd(ETouchIndex::Type FingerIndex, FVector Location)
{
	if (ScenarioEditor.IsOpen())
	{
		ScenarioEditor.HandlePointerUp(this, TouchToViewport(Location), static_cast<int32>(FingerIndex));
		return;
	}
	const int32 Index = static_cast<int32>(FingerIndex);
	if (MenuSliderPointer == Index)
	{
		EndMenuSliderDrag();
	}
	for (int32 Slot = 0; Slot < Touches.Num(); ++Slot)
	{
		FSnorkelerTouchPoint& Point = Touches[Slot];
		if (Point.FingerIndex != Index || Point.bReleasePending) { continue; }

		// Touch delegates fire from ProcessInputStack inside Super::PlayerTick, i.e. AFTER this frame's
		// InjectTouchInput. A tap whose press and release land in the same frame would otherwise be
		// added and removed without a single injected frame, so a button press is held back for one.
		if (Point.Role == ESnorkelerTouchRole::Button && !Point.bInjected)
		{
			Point.bReleasePending = true;
			return;
		}

		ClearRoleState(Point.Role);
		Touches.RemoveAt(Slot);
		return;
	}
}

void ASnorkelerPlayerController::ReleaseAllTouches()
{
	ScenarioEditor.CancelDrag();
	Touches.Reset();
	TouchState.bStickActive = false;
	TouchState.bLookActive = false;
	TouchState.StickValue = FVector2D::ZeroVector;
	TouchState.bSprinting = false;
	TouchState.StickHoldFraction = 0.f;
	TouchState.bStickAiming = false;
	TouchState.bZoomActive = false;
	bSprintLatched = false;
	bStickButtonHeld = false;
	bViewInjectedThisPress = false;
	bAutoInjectedThisPress = false;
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

ASnorkelerCameraRigPawn* ASnorkelerPlayerController::GetCameraRig() const
{
	// A cast of the possessed pawn rather than a game-mode query, so the touch scheme follows whatever
	// the controller is actually driving (EnterCameraRig / LeaveCameraRig swap the pawn under it).
	return Cast<ASnorkelerCameraRigPawn>(GetPawn());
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
	// CAMERA RIG: a different pawn with different actions; the swimmer path below never sees it.
	if (ASnorkelerCameraRigPawn* Rig = GetCameraRig())
	{
		InjectRigTouchInput(Rig);
		return;
	}
	TouchState.bCameraRig = false;
	TouchState.bAutoTracking = false;
	TouchState.bZoomActive = false;

	ASnorkelerCharacter* Swimmer = GetSnorkeler();
	if (!Swimmer)
	{
		// Nothing to inject into; a tap that lifted meanwhile must not linger until a pawn arrives.
		Touches.RemoveAll([](const FSnorkelerTouchPoint& Point) { return Point.bReleasePending; });
		TouchState.bStealAvailable = false;
		return;
	}

	const float UiScale = FMath::Max(0.01f, TouchState.UiScale);
	const float RadiusPx = FMath::Max(1.f, TouchState.StickRadius);

	bool bStickButtonDown = false;
	bool bViewDown = false;
	// Every finger's look contribution this frame (the look drag and the flick aim), injected once
	// after the loop: two injections into one action in one frame would not simply add up.
	FVector2D PendingLook = FVector2D::ZeroVector;
	TouchState.bStickAiming = false;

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
				PendingLook += FVector2D(Delta.X * LookSensitivity, Delta.Y * LookSensitivity * YSign);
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
			{
				InjectButton(Swimmer->GetStickAction());
				bStickButtonDown = true;
				// Flick aim. The right thumb is on STICK, so it cannot also look-drag: once the finger
				// holding STICK has slid FlickAimDeadZone from where it landed, its horizontal drag turns
				// the view (yaw only, at the look drag's sensitivity). A release then bumps or flicks along
				// the new heading, because GetStickPushDirection reads the controller yaw at release. The
				// dead zone keeps a tap a clean bump; bump vs flick is still decided by the hold time alone.
				if (!Point.bAiming
					&& static_cast<float>(FVector2D::Distance(Point.Current, Point.Anchor)) / UiScale >= FMath::Max(0.f, FlickAimDeadZone))
				{
					Point.bAiming = true;
				}
				if (Point.bAiming)
				{
					PendingLook.X += static_cast<float>((Point.Current.X - Point.Previous.X) / UiScale) * LookSensitivity;
					TouchState.bStickAiming = true;
					TouchState.StickAimPoint = Point.Current;
				}
				break;
			}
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
		Point.bInjected = true;
	}

	// A released-before-injected tap has now had its one frame; the next frame's missing injection is
	// the release (Completed), exactly as for a longer press.
	Touches.RemoveAll([](const FSnorkelerTouchPoint& Point) { return Point.bReleasePending; });

	if (!PendingLook.IsNearlyZero())
	{
		InjectVector(Swimmer->GetLookAction(), FVector(PendingLook.X, PendingLook.Y, 0.0));
	}

	TouchState.bDebug = CVarSnorkelerTouchDebug.GetValueOnGameThread() > 0;
	TouchState.DebugFingers.Reset();
	if (TouchState.bDebug)
	{
		for (const FSnorkelerTouchPoint& Point : Touches)
		{
			TouchState.DebugFingers.Add(Point.Current);
		}
		TouchState.DebugViewport = FVector2D(static_cast<double>(LayoutViewportX), static_cast<double>(LayoutViewportY));
		TouchState.DebugTouchScale = GetTouchLocationScale();
		TouchState.DebugStealDistance = Swimmer->GetStealDebugDistance();
		TouchState.DebugStealRadius = Swimmer->StealRadius;
		TouchState.bDebugAtBottom = Swimmer->IsAtPoolBottom();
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
	// Same test the press itself runs, so the green outline never promises a steal that would fail.
	TouchState.bStealAvailable = Swimmer->CanStealNow();

	// Subbed off: STICK becomes CALL SUB, with no flick arc (docs/substitutions.md).
	const ASnorkelerGameMode* const SubsMode = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const EUwhBenchState BenchState = SubsMode ? SubsMode->GetHumanBenchState() : EUwhBenchState::None;
	TouchState.bStickCallsSub = (BenchState != EUwhBenchState::None);
	TouchState.bSubCallAvailable = (BenchState == EUwhBenchState::SubbedOff);
	if (TouchState.bStickCallsSub)
	{
		TouchState.StickHoldFraction = 0.f;
	}
}

// The CAMERA RIG's frame of input (docs/camera_rig.md). Mirrors the swimmer path above shape for shape:
// the floating stick goes into the rig's move action (X = belt axis, no sprint latch: the belt motor has
// one speed), the look drag into its look action with the same sensitivity and inversion (the rig
// divides by its zoom itself, so a zoomed picture pans at the same apparent rate), the ZOOM slider finger
// sets the zoom absolutely from its Y on the track, and AUTO toggles once per press like VIEW.
void ASnorkelerPlayerController::InjectRigTouchInput(ASnorkelerCameraRigPawn* Rig)
{
	const FSnorkelerRigStatus Status = Rig->GetStatus();
	const float UiScale = FMath::Max(0.01f, TouchState.UiScale);
	const float RadiusPx = FMath::Max(1.f, TouchState.StickRadius);
	const float TrackLength = FMath::Max(1.f, static_cast<float>(TouchState.ZoomTrackBottom.Y - TouchState.ZoomTrackTop.Y));
	const float MaxZoom = FMath::Max(1.f, Status.MaxZoom);

	bool bAutoDown = false;
	bool bZoomFingerDown = false;
	FVector2D PendingLook = FVector2D::ZeroVector;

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
			FVector2D Offset = Point.Current - Point.Anchor;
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
				break;
			}
			Magnitude = (Magnitude - DeadZone) / (1.f - DeadZone);
			const FVector2D Direction = Offset.GetSafeNormal();
			// Same axes as the swimmer's stick: X = right (the belt toward the right of the picture), Y =
			// up the screen. The rig only reads X; Y goes along so the readout on the ring is honest.
			TouchState.StickValue = FVector2D(Direction.X * Magnitude, -Direction.Y * Magnitude);
			InjectVector(Rig->GetMoveAction(), FVector(TouchState.StickValue.X, TouchState.StickValue.Y, 0.f));
			break;
		}

		case ESnorkelerTouchRole::Look:
		{
			const FVector2D Delta = (Point.Current - Point.Previous) / UiScale;
			TouchState.LookPoint = Point.Current;
			if (!Delta.IsNearlyZero())
			{
				const float YSign = bInvertLookY ? -1.f : 1.f;
				PendingLook += FVector2D(Delta.X * LookSensitivity, Delta.Y * LookSensitivity * YSign);
			}
			break;
		}

		case ESnorkelerTouchRole::ZoomSlider:
		{
			// Top of the track = MaxZoom, bottom = 1x; the finger may run past either end and just pins there.
			const float Fraction = FMath::Clamp(static_cast<float>(TouchState.ZoomTrackBottom.Y - Point.Current.Y) / TrackLength, 0.f, 1.f);
			Rig->SetZoom(1.f + Fraction * (MaxZoom - 1.f));
			TouchState.ZoomFraction = Fraction;
			bZoomFingerDown = true;
			break;
		}

		case ESnorkelerTouchRole::Button:
		{
			const int32 Slot = static_cast<int32>(Point.Button);
			if (TouchState.Buttons.IsValidIndex(Slot))
			{
				TouchState.Buttons[Slot].bPressed = true;
			}
			if (Point.Button == ESnorkelerTouchButton::Auto)
			{
				bAutoDown = true;
			}
			// A swimmer button pressed before the pawn swap (a stale finger) has nothing to drive here.
			break;
		}

		default:
			break;
		}

		Point.Previous = Point.Current;
		Point.bInjected = true;
	}

	Touches.RemoveAll([](const FSnorkelerTouchPoint& Point) { return Point.bReleasePending; });

	if (!PendingLook.IsNearlyZero())
	{
		InjectVector(Rig->GetLookAction(), FVector(PendingLook.X, PendingLook.Y, 0.0));
	}

	// AUTO: one toggle per press, however long the thumb stays down (the same latch VIEW uses).
	if (bAutoDown && !bAutoInjectedThisPress)
	{
		Rig->ToggleAutoTracking();
		bAutoInjectedThisPress = true;
	}
	else if (!bAutoDown)
	{
		bAutoInjectedThisPress = false;
	}

	// What the HUD draws. With no finger on the slider the knob shows the rig's commanded zoom (AUTO
	// and the keyboard move it too); none of the swimmer's flags apply, so they read as off.
	if (!bZoomFingerDown)
	{
		TouchState.ZoomFraction = FMath::Clamp((Rig->GetZoom() - 1.f) / FMath::Max(0.01f, MaxZoom - 1.f), 0.f, 1.f);
	}
	TouchState.bZoomActive = bZoomFingerDown;
	TouchState.MaxZoom = MaxZoom;
	TouchState.bCameraRig = true;
	TouchState.bAutoTracking = Rig->IsAutoTracking();
	TouchState.bSprinting = false;
	bSprintLatched = false;
	bStickButtonHeld = false;
	TouchState.StickHoldFraction = 0.f;
	TouchState.bStickAiming = false;
	TouchState.bAutoPilot = false;
	TouchState.bStealAvailable = false;
	TouchState.bStickCallsSub = false;
	TouchState.bSubCallAvailable = false;

	TouchState.bDebug = CVarSnorkelerTouchDebug.GetValueOnGameThread() > 0;
	TouchState.DebugFingers.Reset();
	if (TouchState.bDebug)
	{
		for (const FSnorkelerTouchPoint& Point : Touches)
		{
			TouchState.DebugFingers.Add(Point.Current);
		}
		TouchState.DebugViewport = FVector2D(static_cast<double>(LayoutViewportX), static_cast<double>(LayoutViewportY));
		TouchState.DebugTouchScale = GetTouchLocationScale();
		// The steal line is the swimmer's; -1 reads as "nobody else is carrying", which is true enough here.
		TouchState.DebugStealDistance = -1.f;
		TouchState.DebugStealRadius = 0.f;
		TouchState.bDebugAtBottom = false;
	}
}

// ---------------------------------------------------------------------------
// Coach camera (docs/coach_mode.md "Part 2 of the runtime: showing it to a group")
// ---------------------------------------------------------------------------
bool ASnorkelerPlayerController::IsCoachCameraActive() const
{
	return CoachCamera != nullptr && GetPawn() == CoachCamera;
}

void ASnorkelerPlayerController::SetCoachCamera(ECoachCameraMode Mode)
{
	UWorld* World = GetWorld();
	if (!World) { return; }

	// ---- Off: give the swimmer back ----------------------------------------
	if (Mode == ECoachCameraMode::Off)
	{
		if (!CoachCamera || GetPawn() != CoachCamera)
		{
			if (CoachCamera) { CoachCamera->SetMode(ECoachCameraMode::Off); }
			return;
		}
		if (CoachCamera)
		{
			// Puts the water plane back and drops the eye view target before we stop looking.
			CoachCamera->SetMode(ECoachCameraMode::Off);
			CoachCamera->SetActorHiddenInGame(true);
		}

		if (ASnorkelerCharacter* Swimmer = ParkedPawn)
		{
			// While a play is loaded the staging parked the human on purpose (a spectator is not on
			// the roster the positions are dealt from); un-parking it mid-demo would shift every
			// bot's position. The flags are put back by Coach.Unload / ResetMatch instead.
			const UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World);
			const bool bPlayLoaded = Book && (Book->HasPlay(EUwhTeam::White) || Book->HasPlay(EUwhTeam::Black));
			if (!bPlayLoaded)
			{
				Swimmer->bSpectator = bParkedWasSpectator;
				Swimmer->SetActorHiddenInGame(bParkedWasHidden);
				Swimmer->SetActorEnableCollision(bParkedHadCollision);
			}
			Possess(Swimmer);
			SetViewTargetWithBlend(Swimmer, 0.f);
			// The view is the swimmer's again, so are its ears (muted while parked, below).
			Swimmer->SetAmbienceMuted(false);
			UE_LOG(LogSnorkeler, Log, TEXT("[Coach] camera off - back on the swimmer%s."),
				bPlayLoaded ? TEXT(" (still parked as a spectator while a play is loaded)") : TEXT(""));
		}
		else
		{
			// Nothing to go back to (never parked, or the pawn was destroyed): a hidden camera pawn
			// would be a black screen, so ask the game mode for a fresh swimmer.
			UnPossess();
			if (AGameModeBase* GM = World->GetAuthGameMode<AGameModeBase>()) { GM->RestartPlayer(this); }
			UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] camera off with no parked swimmer - restarted the player."));
		}
		ParkedPawn = nullptr;
		// Fingers that were panning the camera must not carry over into the swimmer's scheme.
		ReleaseAllTouches();
		return;
	}

	// ---- spawn the camera pawn once ----------------------------------------
	if (!CoachCamera)
	{
		FActorSpawnParameters Params;
		Params.Owner = this;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		// Start it where the current view is, so the first frame is not a jump from the origin.
		FVector Where(2500.0, 1250.0, 900.0);
		FRotator Facing = FRotator::ZeroRotator;
		GetPlayerViewPoint(Where, Facing);
		CoachCamera = World->SpawnActor<ACoachCameraPawn>(ACoachCameraPawn::StaticClass(), Where, Facing, Params);
		if (!CoachCamera)
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] the camera pawn could not be spawned."));
			return;
		}
	}
	CoachCamera->SetActorHiddenInGame(false);

	// ---- park the human, once ----------------------------------------------
	if (!ParkedPawn)
	{
		if (ASnorkelerCharacter* Swimmer = Cast<ASnorkelerCharacter>(GetPawn()))
		{
			ParkedPawn = Swimmer;
			bParkedWasSpectator = Swimmer->bSpectator;
			bParkedWasHidden = Swimmer->IsHidden();
			bParkedHadCollision = Swimmer->GetActorEnableCollision();

			// Same parking the harness does: out of every roster, out of sight, out of the way.
			Swimmer->SetAutoPilot(false);
			Swimmer->bSpectator = true;
			Swimmer->SetActorHiddenInGame(true);
			Swimmer->SetActorEnableCollision(false);
			// And out of earshot: the parked swimmer's own water voice and beds follow ITS state (surface
			// slosh, snorkel breathing) and would play over the overhead view, as the camera rig mutes them.
			Swimmer->SetAmbienceMuted(true);
		}
	}

	if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
	{
		CoachCamera->SetCoachTeam(GM->PlayerTeam);
	}

	if (GetPawn() != CoachCamera)
	{
		Possess(CoachCamera);
		SetViewTargetWithBlend(CoachCamera, 0.f);
		ReleaseAllTouches();
	}
	CoachCamera->SetMode(Mode);
}

// The coach camera is driven directly rather than through InjectInputVectorForAction: there is no
// press / release chain to preserve here (nothing in the camera cares how long a finger was down),
// and the camera pawn's own Enhanced Input actions are the KEYBOARD path, which a touch device has
// no keys for anyway.
void ASnorkelerPlayerController::InjectCoachTouchInput(ACoachCameraPawn* Cam, float DeltaTime)
{
	if (!Cam) { return; }

	const float UiScale = FMath::Max(0.01f, TouchState.UiScale);
	const float RadiusPx = FMath::Max(1.f, TouchState.StickRadius);

	// None of the swimming buttons mean anything to a camera; leave them untinted.
	for (FSnorkelerTouchButtonState& Button : TouchState.Buttons)
	{
		Button.bPressed = false;
	}
	TouchState.StickHoldFraction = 0.f;
	TouchState.bAutoPilot = false;
	TouchState.bSprinting = false;
	bSprintLatched = false;
	bStickButtonHeld = false;

	for (FSnorkelerTouchPoint& Point : Touches)
	{
		switch (Point.Role)
		{
		case ESnorkelerTouchRole::MoveStick:
		{
			FVector2D Offset = Point.Current - Point.Anchor;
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
				break;
			}
			Magnitude = (Magnitude - DeadZone) / (1.f - DeadZone);

			const FVector2D Direction = Offset.GetSafeNormal();
			// Screen Y grows downward, so "up the screen" is -Y, exactly as the swimmer's stick.
			TouchState.StickValue = FVector2D(Direction.X * Magnitude, -Direction.Y * Magnitude);
			Cam->Pan(TouchState.StickValue * CoachPanSpeed * DeltaTime);
			break;
		}

		case ESnorkelerTouchRole::Look:
		{
			const FVector2D Delta = (Point.Current - Point.Previous) / UiScale;
			TouchState.LookPoint = Point.Current;
			if (!Delta.IsNearlyZero())
			{
				Cam->Orbit(FVector2D(static_cast<float>(Delta.X) * CoachLookSensitivity,
					static_cast<float>(Delta.Y) * CoachLookSensitivity));
			}
			break;
		}

		case ESnorkelerTouchRole::Button:
			TouchState.Buttons[static_cast<int32>(Point.Button)].bPressed = true;
			break;

		case ESnorkelerTouchRole::CoachZoom:
		{
			// Drag the second finger UP to zoom in, which is the pinch-out direction one-handed.
			const float Delta = static_cast<float>(Point.Current.Y - Point.Previous.Y) / UiScale;
			if (!FMath::IsNearlyZero(Delta))
			{
				Cam->Zoom(-Delta * CoachZoomPerPixel);
			}
			break;
		}

		default:
			break;
		}

		Point.Previous = Point.Current;
		Point.bInjected = true;
	}

	// Same bookkeeping as the swimmer path: OnTouchEnd holds back a button finger that has not been
	// injected yet (bReleasePending), and only this loop lets it go. This path never set bInjected, so
	// EVERY tap on the coach row left a pending point behind for good and that button stayed lit.
	Touches.RemoveAll([](const FSnorkelerTouchPoint& Point) { return Point.bReleasePending; });
}

// ---------------------------------------------------------------------------
// Coach session from the menu (docs/coach_mode.md "In the app")
// ---------------------------------------------------------------------------
// The console path (Coach.Load / Coach.Run / Coach.Cam) needs a console, and a Shipping build has none.
// This is the same runtime driven from the COACH tile and the coach row: StartCoachPlay loads a play for
// White, stages its setup (UUwhPlaybookSubsystem::Restart, which parks the swimmer as a spectator exactly as
// the harness does) and hands the view to the overhead coach camera; LeaveCoachMode undoes all of it.
namespace
{
	/** The side the menu loads plays for. The home menu's player is White, and so is every example play. */
	constexpr EUwhTeam SnorkelerCoachTeam = EUwhTeam::White;

	/** "wall-swing" -> "WALL SWING": a play's file-style name as a tile label. */
	FString SnorkelerCoachTitle(const FString& Name)
	{
		FString Title = Name.Replace(TEXT("-"), TEXT(" ")).Replace(TEXT("_"), TEXT(" "));
		Title.TrimStartAndEndInline();
		return Title.ToUpper();
	}
}

void ASnorkelerPlayerController::ScanCoachPlays()
{
	CoachPlays.Reset();
	OwnPlayCount = 0;
	CoachDeleteArmedIndex = INDEX_NONE;
	CoachDeleteArmedUntil = 0.0;

	auto ScanDir = [this](const FString& Directory, bool bIsOwn)
	{
		if (!IFileManager::Get().DirectoryExists(*Directory)) { return; }
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *FPaths::Combine(Directory, TEXT("*.json")), true, false);
		Files.Sort();

		for (const FString& FileName : Files)
		{
			if (CoachPlays.Num() > SnorkelerMenuAction_PlayLast - SnorkelerMenuAction_PlayFirst) { break; }
			if (bIsOwn)
			{
				// Enforce strict filename + size safety on user files.
				const std::string StdName(TCHAR_TO_UTF8(*FileName));
				if (!UwhScenario::IsSafePlayFilename(StdName)) { continue; }
			}
			const FString FullPath = FPaths::Combine(Directory, FileName);
			const int64 Size = IFileManager::Get().FileSize(*FullPath);
			if (Size <= 0 || static_cast<size_t>(Size) > UwhScenario::kMaxPlayFileBytes) { continue; }

			FString Json;
			if (!FFileHelper::LoadFileToString(Json, *FullPath)) { continue; }

			TSharedPtr<FJsonObject> Root;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
			if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
			{
				// Broken user files are safely skipped without crashing.
				if (bIsOwn) { continue; }
			}
			if (bIsOwn && (!Root.IsValid() || !Root->HasTypedField<EJson::Array>(TEXT("phases"))))
			{
				// Skip non-play helper files such as Saved/Playbook/vocabulary.json.
				continue;
			}

			FSnorkelerCoachPlayEntry Entry;
			Entry.File = FPaths::GetBaseFilename(FileName);
			Entry.Filename = FileName;
			Entry.FullPath = FullPath;
			Entry.bIsOwn = bIsOwn;
			if (Root.IsValid())
			{
				FString Name;
				if (Root->TryGetStringField(TEXT("name"), Name)) { Entry.Title = SnorkelerCoachTitle(Name); }
				Root->TryGetStringField(TEXT("description"), Entry.Description);
			}
			if (Entry.Title.IsEmpty()) { Entry.Title = SnorkelerCoachTitle(Entry.File); }
			if (bIsOwn) { ++OwnPlayCount; }
			CoachPlays.Add(MoveTemp(Entry));
		}
	};

	// User-authored plays first (marked as OWN), followed by shipped read-only plays.
	ScanDir(FUwhScenarioEditorUI::GetOwnPlaybookDir(), true);
	ScanDir(FUwhScenarioEditorUI::GetShippedPlaybookDir(), false);
	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] playbook: %d play(s) scanned"), CoachPlays.Num());
}

bool ASnorkelerPlayerController::StartCoachPlay(int32 PlayIndex)
{
	UWorld* World = GetWorld();
	ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World);

	auto Fail = [this](const FString& Why)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] could not start the play: %s"), *Why);
		USnorkelerPlayerProfile::ApplyGameSpeed(this);
		CoachMenuError = SnkText(ESnorkelerText::CoachPlayFailed);
		bMenuRequested = true;
		MenuState.Page = ESnorkelerMenuPage::Coach;
		UpdateMenuState();
		return false;
	};

	if (!GM || !Book) { return Fail(TEXT("no game mode or playbook runtime in this world")); }
	if (!CoachPlays.IsValidIndex(PlayIndex)) { return Fail(FString::Printf(TEXT("no play at index %d"), PlayIndex)); }
	const FSnorkelerCoachPlayEntry Entry = CoachPlays[PlayIndex];

	const int64 Size = IFileManager::Get().FileSize(*Entry.FullPath);
	if (Size <= 0 || static_cast<size_t>(Size) > UwhScenario::kMaxPlayFileBytes)
	{
		return Fail(TEXT("play file missing or too large"));
	}
	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *Entry.FullPath))
	{
		return Fail(TEXT("could not read play file"));
	}

	EUwhTeam PlayTeam = SnorkelerCoachTeam;
	{
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		if (FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())
		{
			FString TeamField;
			if (Root->TryGetStringField(TEXT("team"), TeamField) && TeamField.Equals(TEXT("black"), ESearchCase::IgnoreCase))
			{
				PlayTeam = EUwhTeam::Black;
			}
		}
	}

	FString Error;
	if (!StartCoachPlayFromJson(PlayTeam, Json, false, Error))
	{
		return Fail(Error);
	}
	ActiveCoachPlayFile = Entry.File;
	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] '%s' started from the menu."), *Entry.File);
	return true;
}

bool ASnorkelerPlayerController::StartCoachPlayFromJson(EUwhTeam Team, const FString& Json, bool bFromEditor, FString& OutError)
{
	OutError.Reset();
	UWorld* World = GetWorld();
	ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World);
	if (!GM || !Book)
	{
		OutError = TEXT("no game mode or playbook runtime in this world");
		return false;
	}

	// A running world: nothing frozen by the last play, no pause left by the menu.
	if (bCoachFrozen)
	{
		bCoachFrozen = false;
		UGameplayStatics::SetGamePaused(this, false);
	}
	SetMenuPause(false);

	// Load first, so a broken file fails before the current game is torn down.
	Book->UnloadAll();
	if (!Book->LoadPlay(Team, Json, OutError))
	{
		// Every failure after the load has unloaded the play, which may have left the world at its play speed:
		// hand the dilation back to GAME SPEED (a no-op while a play is still loaded).
		USnorkelerPlayerProfile::ApplyGameSpeed(this);
		return false;
	}

	// An empty pool (no line-up, no referees) that the play's own setup then fills. StartSetup also hands a
	// camera rig back and resets the match; a swimmer already parked by an earlier play stays parked.
	GM->StartSetup(EUwhGameSetup::Coach);

	// The demo profile (no steering noise, the play's seed) so REPLAY is a replay, but on the frame clock the
	// rest of the game uses: a fixed 1/60 step would run a 120 Hz iPhone at double speed.
	Book->bDemoUsesFixedStep = false;
	Book->SetDemoMode(true);
	if (!Book->Restart(OutError))
	{
		Book->UnloadAll();
		USnorkelerPlayerProfile::ApplyGameSpeed(this);
		return false;
	}
	// A play starts at x1 on the coach row, so the world must run at x1 too. UnloadAll and Restart only touch
	// the dilation when the play speed was off x1, so without this a player whose GAME SPEED is x0.50 watched
	// every play in slow motion while the SPEED button read x1 (and its first press "to x0.5" changed nothing).
	Book->SetPlaySpeed(1.f);

	SetCoachCamera(ECoachCameraMode::Overhead);
	if (!IsCoachCameraActive())
	{
		Book->UnloadAll();
		USnorkelerPlayerProfile::ApplyGameSpeed(this);
		OutError = TEXT("the coach camera could not be possessed");
		return false;
	}
	// PAUSE freezes the world; the camera must still pan and zoom over the frozen picture.
	CoachCamera->SetTickableWhenPaused(true);
	CoachCamera->SetCoachTeam(Team);
	CoachCamera->SetFollowPuck(true);

	ActiveCoachPlayTeam = Team;
	bCoachPlayFromEditor = bFromEditor;
	ActiveCoachPlayFile = bFromEditor ? TEXT("__editor__") : ActiveCoachPlayFile;
	CoachMenuError.Reset();
	bMenuRequested = false;
	MenuState.Page = ESnorkelerMenuPage::Main;
	UpdateMenuState();
	UpdateLayout();
	return true;
}

void ASnorkelerPlayerController::OpenCoachPlaybookMenu()
{
	ScanCoachPlays();
	bMenuRequested = true;
	UpdateMenuState();
	MenuState.Page = ESnorkelerMenuPage::Coach;
	UpdateMenuState();
}

void ASnorkelerPlayerController::ReturnToScenarioEditor()
{
	bCoachPlayFromEditor = false;
	CoachEditBtnRect = FBox2D(ForceInit);
	if (bCoachFrozen)
	{
		bCoachFrozen = false;
		UGameplayStatics::SetGamePaused(this, false);
	}
	if (UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(GetWorld()))
	{
		Book->UnloadAll();
	}
	ActiveCoachPlayFile.Reset();
	ScenarioEditor.ResumeFromTryIt(this);
}

bool ASnorkelerPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
	if (ScenarioEditor.IsOpen())
	{
		if (Params.Key == EKeys::LeftMouseButton || Params.Key == EKeys::MouseX || Params.Key == EKeys::MouseY || Params.Key.IsTouch())
		{
			return Super::InputKey(Params);
		}
		ScenarioEditor.HandleKey(this, Params.Key, Params.Event);
		return true;
	}
	return Super::InputKey(Params);
}

bool ASnorkelerPlayerController::StartReplayPlayback(const FString& FilenameOrPath, bool bAllowAbsolutePath, FString& OutError)
{
	OutError.Reset();
	UWorld* World = GetWorld();
	UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld());
	if (!Replay)
	{
		OutError = TEXT("no replay subsystem");
		return false;
	}

	if (bCoachFrozen)
	{
		bCoachFrozen = false;
		UGameplayStatics::SetGamePaused(this, false);
	}
	SetMenuPause(false);

	if (!Replay->StartReplayFromFile(FilenameOrPath, bAllowAbsolutePath, OutError))
	{
		return false;
	}

	SetCoachCamera(ECoachCameraMode::Overhead);
	if (!IsCoachCameraActive())
	{
		Replay->StopReplay();
		OutError = TEXT("the coach camera could not be possessed");
		return false;
	}
	CoachCamera->SetTickableWhenPaused(true);
	CoachCamera->SetFollowPuck(true);

	ActiveCoachPlayFile.Reset();
	CoachMenuError.Reset();
	ReplayMenuError.Reset();
	ReplayDeleteArmedIndex = INDEX_NONE;
	ReplayDeleteArmedUntil = 0.0;
	bMenuRequested = false;
	MenuState.Page = ESnorkelerMenuPage::Main;
	UpdateMenuState();
	UpdateLayout();
	return true;
}

void ASnorkelerPlayerController::LeaveCoachMode()
{
	UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld());
	const bool bReplayUp = Replay && Replay->IsPlaybackActive();
	const bool bCameraUp = IsCoachCameraActive() || ParkedPawn != nullptr;
	if (ActiveCoachPlayFile.IsEmpty() && !bCameraUp && !bReplayUp) { return; }
	if (bReplayUp)
	{
		Replay->StopReplay();
	}
	bDraggingReplayTimeline = false;

	if (bCoachFrozen)
	{
		bCoachFrozen = false;
		UGameplayStatics::SetGamePaused(this, false);
	}

	// Unloading also puts the play speed, the demo tuning and the breath rule back to the match's.
	if (UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(GetWorld()))
	{
		Book->UnloadAll();
		Book->bDemoUsesFixedStep = true;
	}

	if (bCameraUp)
	{
		SetCoachCamera(ECoachCameraMode::Off);
	}
	// SetCoachCamera(Off) restores the flags it found, and the staging had already parked the swimmer by then;
	// a menu session always starts from a swimmer in play, so that is what it goes back to.
	if (ASnorkelerCharacter* Swimmer = GetSnorkeler())
	{
		Swimmer->bSpectator = false;
		Swimmer->SetActorHiddenInGame(false);
		Swimmer->SetActorEnableCollision(true);
	}

	ActiveCoachPlayFile.Reset();
	bCoachPlayFromEditor = false;
	CoachEditBtnRect = FBox2D(ForceInit);
	// UnloadAll set the world back to x1; the player's own GAME SPEED is what a match runs at.
	USnorkelerPlayerProfile::ApplyGameSpeed(this);
	ReleaseAllTouches();
	UpdateLayout();
	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] session ended."));
}

void ASnorkelerPlayerController::CoachPlayPause()
{
	if (!IsCoachCameraActive()) { return; }
	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()); Replay && Replay->IsPlaybackActive())
	{
		Replay->TogglePlaybackPause();
		return;
	}
	UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(GetWorld());
	if (!Book || !Book->HasPlay(ActiveCoachPlayTeam)) { return; }

	// Over (or never started): PLAY is a replay.
	if (!Book->IsStarted() || !Book->IsActive(ActiveCoachPlayTeam))
	{
		CoachReplay();
		return;
	}
	// Frozen by us, or held by a pause_on_enter phase: carry on.
	if (bCoachFrozen || Book->IsPaused())
	{
		if (bCoachFrozen)
		{
			bCoachFrozen = false;
			UGameplayStatics::SetGamePaused(this, false);
		}
		Book->Resume();
		return;
	}
	// The play clock stops AND the picture freezes: Pause on its own only stops the clock and lets the swimmers
	// swim on, which is not what a coach pointing at the screen means.
	Book->Pause();
	bCoachFrozen = UGameplayStatics::SetGamePaused(this, true);
}

void ASnorkelerPlayerController::CoachNext()
{
	if (!IsCoachCameraActive()) { return; }
	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()); Replay && Replay->IsPlaybackActive())
	{
		Replay->StepPlaybackFrame(+1);
		return;
	}
	UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(GetWorld());
	if (!Book || !Book->HasPlay(ActiveCoachPlayTeam) || !Book->IsStarted()) { return; }
	// The step is taken on the next advance, and nothing advances in a frozen world.
	if (bCoachFrozen)
	{
		bCoachFrozen = false;
		UGameplayStatics::SetGamePaused(this, false);
		Book->Resume();
	}
	Book->Step();
}

void ASnorkelerPlayerController::CoachReplay()
{
	if (!IsCoachCameraActive()) { return; }
	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()); Replay && Replay->IsPlaybackActive())
	{
		Replay->RestartPlayback();
		ReleaseAllTouches();
		return;
	}
	UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(GetWorld());
	if (!Book || !Book->HasPlay(ActiveCoachPlayTeam)) { return; }
	if (bCoachFrozen)
	{
		bCoachFrozen = false;
		UGameplayStatics::SetGamePaused(this, false);
	}
	FString Error;
	if (!Book->Restart(Error))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] replay failed: %s"), *Error);
	}
	ReleaseAllTouches();
}

void ASnorkelerPlayerController::CoachCycleSpeed()
{
	if (!IsCoachCameraActive()) { return; }
	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()); Replay && Replay->IsPlaybackActive())
	{
		Replay->CyclePlaybackSpeed();
		return;
	}
	UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(GetWorld());
	if (!Book) { return; }
	// x1 -> x0.5 -> x0.25 -> x1: slow enough to talk over, and every step reads at a glance.
	const float Now = Book->GetPlaySpeed();
	const float Next = (Now > 0.75f) ? 0.5f : ((Now > 0.375f) ? 0.25f : 1.f);
	Book->SetPlaySpeed(Next);
}

void ASnorkelerPlayerController::CoachCycleCamera()
{
	if (!IsCoachCameraActive() || !CoachCamera) { return; }
	const bool bFollowNow = (CoachCamera->GetMode() == ECoachCameraMode::Follow);
	CoachCamera->SetMode(bFollowNow ? ECoachCameraMode::Overhead : ECoachCameraMode::Follow);
}

void ASnorkelerPlayerController::PressCoachButton(ESnorkelerTouchButton Button)
{
	switch (Button)
	{
	case ESnorkelerTouchButton::CoachReplay: CoachReplay(); break;
	case ESnorkelerTouchButton::CoachPlay:   CoachPlayPause(); break;
	case ESnorkelerTouchButton::CoachNext:   CoachNext(); break;
	case ESnorkelerTouchButton::CoachSpeed:  CoachCycleSpeed(); break;
	case ESnorkelerTouchButton::CoachCamera: CoachCycleCamera(); break;
	default: break;
	}
}

void ASnorkelerPlayerController::OnCoachKeyPlay()   { if (!MenuState.bOpen) { CoachPlayPause(); } }
void ASnorkelerPlayerController::OnCoachKeyNext()   { if (!MenuState.bOpen) { CoachNext(); } }
void ASnorkelerPlayerController::OnCoachKeyReplay() { if (!MenuState.bOpen) { CoachReplay(); } }
void ASnorkelerPlayerController::OnCoachKeySpeed()  { if (!MenuState.bOpen) { CoachCycleSpeed(); } }
void ASnorkelerPlayerController::OnCoachKeyCamera() { if (!MenuState.bOpen) { CoachCycleCamera(); } }
void ASnorkelerPlayerController::CoachNextEvent()
{
	if (!IsCoachCameraActive()) { return; }
	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()); Replay && Replay->IsPlaybackActive())
	{
		Replay->JumpToEvent(+1);
	}
}
void ASnorkelerPlayerController::CoachPrevEvent()
{
	if (!IsCoachCameraActive()) { return; }
	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()); Replay && Replay->IsPlaybackActive())
	{
		Replay->JumpToEvent(-1);
	}
}
void ASnorkelerPlayerController::OnCoachKeyNextEvent()
{
	if (MenuState.bOpen) { return; }
	if (IsInputKeyDown(EKeys::LeftShift) || IsInputKeyDown(EKeys::RightShift)) { CoachPrevEvent(); }
	else { CoachNextEvent(); }
}
void ASnorkelerPlayerController::OnCoachKeyPrevEvent()
{
	if (!MenuState.bOpen) { CoachPrevEvent(); }
}

bool ASnorkelerPlayerController::TryHandleReplayTimelineInput(const FVector2D& Pos, bool bIsPress)
{
	if (!MenuState.bOpen && bIsPress && bCoachPlayFromEditor && CoachEditBtnRect.bIsValid && CoachEditBtnRect.IsInside(Pos))
	{
		ReturnToScenarioEditor();
		return true;
	}
	UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld());
	if (!Replay || !Replay->IsPlaybackActive() || MenuState.bOpen)
	{
		bDraggingReplayTimeline = false;
		return false;
	}
	if (bIsPress && ReplayLeaveBtnRect.bIsValid && ReplayLeaveBtnRect.IsInside(Pos))
	{
		LeaveCoachMode();
		OpenMenu();
		return true;
	}
	if (bIsPress && ReplayEventBtnRect.bIsValid && ReplayEventBtnRect.IsInside(Pos))
	{
		Replay->JumpToEvent(+1);
		return true;
	}
	if (ReplayScrubRect.bIsValid && (bDraggingReplayTimeline || (bIsPress && ReplayScrubRect.IsInside(Pos))))
	{
		const double W = FMath::Max(1.0, ReplayScrubRect.Max.X - ReplayScrubRect.Min.X);
		const double Frac = FMath::Clamp((Pos.X - ReplayScrubRect.Min.X) / W, 0.0, 1.0);
		const double TargetT = Replay->GetPlaybackStartTime() + Frac * Replay->GetPlaybackDuration();
		Replay->SeekPlayback(TargetT);
		if (bIsPress) { bDraggingReplayTimeline = true; }
		return true;
	}
	return false;
}

void ASnorkelerPlayerController::ScanSavedReplays()
{
	SavedReplays = UUwhReplaySubsystem::ListSavedReplays();
	ReplayDeleteArmedIndex = INDEX_NONE;
	ReplayDeleteArmedUntil = 0.0;
}

void ASnorkelerPlayerController::GraphicsMenuSmokeTest(const FString& Options)
{
#if UE_BUILD_SHIPPING
	UE_LOG(LogSnorkeler, Warning, TEXT("[GraphicsMenuSmoke] not available in Shipping."));
#else
	const bool bQuitWhenDone = Options.Contains(TEXT("quit"));
	const bool bBannerStills = Options.Contains(TEXT("banner_stills"));
	const bool bStillsMode = !bBannerStills && Options.Contains(TEXT("stills"));
	const bool bVerifyResQuit = Options.Contains(TEXT("verify_res_quit"));
	const bool bResQuit = !bVerifyResQuit && Options.Contains(TEXT("res_quit"));
	const bool bVerifyRestart = Options.Contains(TEXT("verify_restart"));
	FString Prefix = TEXT("i27");
	FParse::Value(*Options, TEXT("prefix="), Prefix);
	int32 ExpectW = 0, ExpectH = 0, ExpectMode = -1;
	FParse::Value(*Options, TEXT("expect_w="), ExpectW);
	FParse::Value(*Options, TEXT("expect_h="), ExpectH);
	FParse::Value(*Options, TEXT("expect_mode="), ExpectMode);

	struct FState
	{
		int32 Stage = 0;
		int32 Failures = 0;
		double StageTime = 0.0;
		int32 LangIdx = 0;
		FIntPoint TimeoutExpectRes = FIntPoint::ZeroValue;
		EWindowMode::Type TimeoutExpectMode = EWindowMode::Windowed;
		int32 PresetShadowNow = 0;
	};
	TSharedRef<FState> State = MakeShared<FState>();
	State->StageTime = FPlatformTime::Seconds();
	TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, State, bQuitWhenDone, bBannerStills, bStillsMode, bVerifyResQuit, bResQuit, bVerifyRestart, Prefix, ExpectW, ExpectH, ExpectMode](float) -> bool
	{
		ASnorkelerPlayerController* PC = WeakThis.Get();
		if (!PC) { return false; }
		UWorld* World = PC->GetWorld();
		const double Now = FPlatformTime::Seconds();
		const double InStage = Now - State->StageTime;

		auto Check = [State](bool bOk, const FString& What)
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[GraphicsMenuSmoke] %s %s"), bOk ? TEXT("PASS") : TEXT("FAIL"), *What);
			if (!bOk) { ++State->Failures; }
		};
		auto ReadIniDisplay = [](FIntPoint& OutRes, int32& OutMode, bool& OutVSync) -> bool
		{
			const FString IniPath = FPaths::FileExists(GGameUserSettingsIni)
				? GGameUserSettingsIni
				: (FPaths::GeneratedConfigDir() / ANSI_TO_TCHAR(FPlatformProperties::PlatformName()) / TEXT("GameUserSettings.ini"));
			FString Text;
			if (!FFileHelper::LoadFileToString(Text, *IniPath)) { return false; }
			TArray<FString> Lines;
			Text.ParseIntoArrayLines(Lines);
			bool bInSection = false;
			bool bHasX = false, bHasY = false, bHasMode = false, bHasVSync = false;
			for (const FString& Raw : Lines)
			{
				const FString Line = Raw.TrimStartAndEnd();
				if (Line.StartsWith(TEXT("[")))
				{
					bInSection = Line.Equals(TEXT("[/Script/PoolSnorkeler.SnorkelerGameUserSettings]"), ESearchCase::IgnoreCase);
					continue;
				}
				if (!bInSection) { continue; }
				FString K, V;
				if (!Line.Split(TEXT("="), &K, &V)) { continue; }
				K.TrimStartAndEndInline();
				V.TrimStartAndEndInline();
				if (K == TEXT("ResolutionSizeX")) { OutRes.X = FCString::Atoi(*V); bHasX = true; }
				else if (K == TEXT("ResolutionSizeY")) { OutRes.Y = FCString::Atoi(*V); bHasY = true; }
				else if (K == TEXT("FullscreenMode")) { OutMode = FCString::Atoi(*V); bHasMode = true; }
				else if (K == TEXT("bUseVSync")) { OutVSync = V.Equals(TEXT("True"), ESearchCase::IgnoreCase) || V == TEXT("1"); bHasVSync = true; }
			}
			return bHasX && bHasY && bHasMode && bHasVSync;
		};
		auto TouchAction = [PC](int32 Action) -> bool
		{
			for (const FSnorkelerMenuItem& Item : PC->MenuState.Items)
			{
				if (Item.Action == Action)
				{
					const FVector2D Pos = (Item.Style == ESnorkelerMenuItemStyle::Slider)
						? FVector2D(FMath::Lerp(Item.SliderTrackLeft, Item.SliderTrackRight, 0.5f), Item.Centre.Y)
						: Item.Centre;
					const bool bHit = PC->HandleMenuPress(Pos, 0);
					if (Item.Style == ESnorkelerMenuItemStyle::Slider) { PC->EndMenuSliderDrag(); }
					return bHit;
				}
			}
			return false;
		};
		auto Finish = [PC, State, bQuitWhenDone]() -> bool
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[GraphicsMenuSmoke] DONE failures=%d"), State->Failures);
			if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
			return false;
		};

		if (bBannerStills)
		{
			const FString ShotDir = FPaths::ScreenShotDir() / TEXT("Issue27");
			IFileManager::Get().MakeDirectory(*ShotDir, true);
			if (State->Stage == 0)
			{
				if (InStage < 0.8) { return true; }
				USnorkelerLocalization::SetLanguage(ESnorkelerLanguage::English);
				PC->OpenGraphics();
				State->Stage = 1;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 1)
			{
				if (InStage < 0.7) { return true; }
				// Open confirmation banner at current 1280x720 so the offscreen render target stays 1280x720.
				USnorkelerGraphicsSettings::SetScreenResolutionPending(FIntPoint(1280, 720), USnorkelerGraphicsSettings::DefaultResolutionConfirmSeconds);
				PC->UpdateMenuState();
				State->Stage = 2;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 2)
			{
				if (InStage < 0.25) { return true; }
				const FString ShotName = ShotDir / TEXT("pc_720p_confirm_en.png");
				FScreenshotRequest::RequestScreenshot(ShotName, true, false);
				UE_LOG(LogSnorkeler, Log, TEXT("[GraphicsMenuSmoke] screenshot %s"), *ShotName);
				State->Stage = 3;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 3)
			{
				if (InStage < 0.25) { return true; }
				USnorkelerLocalization::SetLanguage(ESnorkelerLanguage::German);
				PC->UpdateMenuState();
				State->Stage = 4;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 4)
			{
				if (InStage < 0.25) { return true; }
				const FString ShotName = ShotDir / TEXT("pc_720p_confirm_de.png");
				FScreenshotRequest::RequestScreenshot(ShotName, true, false);
				UE_LOG(LogSnorkeler, Log, TEXT("[GraphicsMenuSmoke] screenshot %s"), *ShotName);
				State->Stage = 5;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 5)
			{
				if (InStage < 0.25) { return true; }
				USnorkelerGraphicsSettings::RevertPendingResolution();
				USnorkelerLocalization::SetLanguage(ESnorkelerLanguage::English);
				PC->ChooseMenuItem(SnorkelerMenuAction_GraphicsPresetAuto);
				PC->ChooseMenuItem(SnorkelerMenuAction_GraphicsScenery);
				PC->UpdateMenuState();
				State->Stage = 6;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 6)
			{
				if (InStage < 0.25) { return true; }
				const FString ShotName = ShotDir / TEXT("pc_720p_custom_en.png");
				FScreenshotRequest::RequestScreenshot(ShotName, true, false);
				UE_LOG(LogSnorkeler, Log, TEXT("[GraphicsMenuSmoke] screenshot %s"), *ShotName);
				State->Stage = 7;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 7)
			{
				if (InStage < 0.3) { return true; }
				return Finish();
			}
			return Finish();
		}

		if (bResQuit)
		{
			if (InStage < 0.8) { return true; }
			PC->OpenGraphics();
			PC->UpdateMenuState();
			const FIntPoint Res0 = USnorkelerGraphicsSettings::GetScreenResolution();
			const EWindowMode::Type Mode0 = USnorkelerGraphicsSettings::GetWindowMode();
			Check(TouchAction(SnorkelerMenuAction_GraphicsResolution), TEXT("seq5_touch_res"));
			Check(USnorkelerGraphicsSettings::IsResolutionConfirmPending(), TEXT("seq5_pending_before_quit"));
			Check(USnorkelerGraphicsSettings::GetScreenResolution() != Res0, TEXT("seq5_live_changed_before_quit"));
			UE_LOG(LogSnorkeler, Log, TEXT("[GraphicsMenuSmoke] SEQ5_EXPECT w=%d h=%d mode=%d"), Res0.X, Res0.Y, static_cast<int32>(Mode0));
			// Exit immediately while confirmation is pending (exercises UGameEngine::PreExit -> SaveSettings).
			return Finish();
		}

		if (bVerifyResQuit)
		{
			if (InStage < 0.5) { return true; }
			const FIntPoint LiveRes = USnorkelerGraphicsSettings::GetScreenResolution();
			const int32 LiveMode = static_cast<int32>(USnorkelerGraphicsSettings::GetWindowMode());
			FIntPoint IniRes = FIntPoint::ZeroValue;
			int32 IniMode = -1;
			bool IniVSync = false;
			const bool bRead = ReadIniDisplay(IniRes, IniMode, IniVSync);
			Check(bRead, TEXT("seq5_restart_ini_read"));
			Check(LiveRes == FIntPoint(ExpectW, ExpectH), FString::Printf(TEXT("seq5_restart_live_res (%dx%d==%dx%d)"), LiveRes.X, LiveRes.Y, ExpectW, ExpectH));
			Check(LiveMode == ExpectMode, FString::Printf(TEXT("seq5_restart_live_mode (%d==%d)"), LiveMode, ExpectMode));
			Check(IniRes == FIntPoint(ExpectW, ExpectH), FString::Printf(TEXT("seq5_restart_ini_res (%dx%d==%dx%d)"), IniRes.X, IniRes.Y, ExpectW, ExpectH));
			Check(IniMode == ExpectMode, FString::Printf(TEXT("seq5_restart_ini_mode (%d==%d)"), IniMode, ExpectMode));
			return Finish();
		}

		if (bVerifyRestart)
		{
			if (InStage < 0.5) { return true; }
			const UwhGraphics::Preset Eff = USnorkelerGraphicsSettings::GetEffectivePreset(World);
			const UwhGraphics::Settings Active = USnorkelerGraphicsSettings::GetActiveSettings(World);
			const bool bPhone = UwhGraphics::IsPhone(USnorkelerGraphicsSettings::GetCurrentPlatform(World));
			Check(Eff == UwhGraphics::Preset::Custom, FString::Printf(TEXT("restart_preset_custom (got %hs)"), UwhGraphics::PresetToken(Eff)));
			Check(Active.Scenery == UwhGraphics::SceneryQuality::Minimal, TEXT("restart_scenery_minimal"));
			if (!bPhone)
			{
				Check(Active.Water == UwhGraphics::WaterQuality::Simple, TEXT("restart_water_simple"));
			}
			return Finish();
		}

		if (bStillsMode)
		{
			static const ESnorkelerLanguage Langs[] = {
				ESnorkelerLanguage::English,
				ESnorkelerLanguage::German,
				ESnorkelerLanguage::French,
				ESnorkelerLanguage::Turkish,
				ESnorkelerLanguage::Japanese,
			};
			static const TCHAR* Codes[] = { TEXT("en"), TEXT("de"), TEXT("fr"), TEXT("tr"), TEXT("ja") };
			if (State->Stage == 0)
			{
				if (InStage < 0.8) { return true; }
				PC->OpenGraphics();
				State->Stage = 1;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 1)
			{
				// Wait >= 0.65s so the ~2 Hz live FPS readout populates.
				if (InStage < 0.7) { return true; }
				Check(!PC->GraphicsPerfReadout.IsEmpty(), FString::Printf(TEXT("live_fps_readout='%s'"), *PC->GraphicsPerfReadout));
				// Verify every touch target height >= 44 pt.
				const float PointPx = FMath::Max(0.01f, PC->MenuState.PointScale);
				float MinPtH = 999.f;
				for (const FSnorkelerMenuItem& Item : PC->MenuState.Items)
				{
					MinPtH = FMath::Min(MinPtH, static_cast<float>(Item.HalfSize.Y * 2.0) / PointPx);
				}
				Check(MinPtH >= 43.9f, FString::Printf(TEXT("min_touch_target_height_pt=%.1f"), MinPtH));
				State->Stage = 2;
				State->LangIdx = 0;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 2)
			{
				if (State->LangIdx >= UE_ARRAY_COUNT(Langs))
				{
					USnorkelerLocalization::SetLanguage(ESnorkelerLanguage::English);
					return Finish();
				}
				USnorkelerLocalization::SetLanguage(Langs[State->LangIdx]);
				PC->UpdateMenuState();
				State->Stage = 3;
				State->StageTime = Now;
				return true;
			}
			if (State->Stage == 3)
			{
				if (InStage < 0.25) { return true; }
				const FString ShotDir = FPaths::ScreenShotDir() / TEXT("Issue27");
				IFileManager::Get().MakeDirectory(*ShotDir, true);
				const FString ShotName = ShotDir / FString::Printf(TEXT("%s_%s.png"), *Prefix, Codes[State->LangIdx]);
				FScreenshotRequest::RequestScreenshot(ShotName, true, false);
				UE_LOG(LogSnorkeler, Log, TEXT("[GraphicsMenuSmoke] screenshot %s"), *ShotName);
				++State->LangIdx;
				State->Stage = 2;
				State->StageTime = Now;
				return true;
			}
			return Finish();
		}

		// Full interactive functional test (actions + touch hits + live values + ini + BACK).
		if (State->Stage == 0)
		{
			if (InStage < 0.8) { return true; }
			const bool bPhone = UwhGraphics::IsPhone(USnorkelerGraphicsSettings::GetCurrentPlatform(World));
			PC->OpenSettings();
			PC->UpdateMenuState();
			Check(PC->MenuState.Page == ESnorkelerMenuPage::Settings, TEXT("open_settings"));
			Check(TouchAction(SnorkelerMenuAction_OpenGraphics), TEXT("touch_graphics_chip"));
			Check(PC->MenuState.Page == ESnorkelerMenuPage::Graphics, TEXT("page_is_graphics"));

			// Verify platform-appropriate item visibility.
			auto HasItem = [PC](int32 Act)
			{
				return PC->MenuState.Items.ContainsByPredicate([Act](const FSnorkelerMenuItem& I) { return I.Action == Act; });
			};
			Check(HasItem(SnorkelerMenuAction_GraphicsPresetUltra) == !bPhone, TEXT("ultra_pc_only"));
			Check(HasItem(SnorkelerMenuAction_GraphicsWater) == !bPhone, TEXT("water_pc_only"));
			Check(HasItem(SnorkelerMenuAction_GraphicsRenderScale) == !bPhone, TEXT("render_scale_pc_only"));
			Check(HasItem(SnorkelerMenuAction_GraphicsLumen) == !bPhone, TEXT("lumen_pc_only"));
			Check(HasItem(SnorkelerMenuAction_GraphicsVSync) == !bPhone, TEXT("vsync_pc_only"));
			Check(HasItem(SnorkelerMenuAction_GraphicsWindowMode) == !bPhone, TEXT("window_mode_pc_only"));
			Check(HasItem(SnorkelerMenuAction_GraphicsResolution) == !bPhone, TEXT("resolution_pc_only"));
			const bool bExpectBenchRow = !bPhone && !USnorkelerGraphicsSettings::IsPcEditorOrPie(World);
			Check(HasItem(SnorkelerMenuAction_GraphicsRerunBenchmark) == bExpectBenchRow, TEXT("rerun_benchmark_pc_only"));

			// Test PC Auto -> Custom starts from live active values, NOT Ultra.
			if (!bPhone)
			{
				PC->ChooseMenuItem(SnorkelerMenuAction_GraphicsPresetAuto);
				const UwhGraphics::Settings BeforeAuto = USnorkelerGraphicsSettings::GetActiveSettings(World);
				Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Auto, TEXT("pc_auto_active"));
				Check(TouchAction(SnorkelerMenuAction_GraphicsScenery), TEXT("touch_scenery_from_auto"));
				const UwhGraphics::Settings AfterToggle = USnorkelerGraphicsSettings::GetActiveSettings(World);
				Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Custom, TEXT("auto_to_custom"));
				Check(AfterToggle.Scenery != BeforeAuto.Scenery, TEXT("scenery_flipped"));
				Check(AfterToggle.ShadowQuality == BeforeAuto.ShadowQuality,
					FString::Printf(TEXT("auto_to_custom_kept_shadow (%d==%d)"), AfterToggle.ShadowQuality, BeforeAuto.ShadowQuality));
				Check(AfterToggle.GlobalIlluminationQuality == BeforeAuto.GlobalIlluminationQuality,
					FString::Printf(TEXT("auto_to_custom_kept_gi (%d==%d)"), AfterToggle.GlobalIlluminationQuality, BeforeAuto.GlobalIlluminationQuality));
			}

			// Exercise presets by menu action and touch hit.
			PC->ChooseMenuItem(SnorkelerMenuAction_GraphicsPresetLow);
			Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Low, TEXT("action_low"));
			Check(TouchAction(SnorkelerMenuAction_GraphicsPresetMedium), TEXT("touch_medium"));
			Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Medium, TEXT("preset_is_medium"));
			Check(TouchAction(SnorkelerMenuAction_GraphicsPresetHigh), TEXT("touch_high"));
			Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::High, TEXT("preset_is_high"));
			if (!bPhone)
			{
				Check(TouchAction(SnorkelerMenuAction_GraphicsPresetUltra), TEXT("touch_ultra"));
				Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Ultra, TEXT("preset_is_ultra"));
			}

			// Exercise sliders and every toggle by touch hit position.
			Check(TouchAction(SnorkelerMenuAction_GraphicsFrameRate), TEXT("touch_frame_rate_slider"));
			const int32 ShadowBefore = USnorkelerGraphicsSettings::GetActiveSettings(World).ShadowQuality;
			Check(TouchAction(SnorkelerMenuAction_GraphicsShadows), TEXT("touch_shadows"));
			Check(USnorkelerGraphicsSettings::GetActiveSettings(World).ShadowQuality != ShadowBefore, TEXT("shadows_changed"));

			const float DetailBefore = USnorkelerGraphicsSettings::GetActiveSettings(World).PawnDetailMultiplier;
			Check(TouchAction(SnorkelerMenuAction_GraphicsPlayerDetail), TEXT("touch_player_detail"));
			Check(!FMath::IsNearlyEqual(USnorkelerGraphicsSettings::GetActiveSettings(World).PawnDetailMultiplier, DetailBefore), TEXT("detail_changed"));

			Check(TouchAction(SnorkelerMenuAction_GraphicsScenery), TEXT("touch_scenery"));
			Check(USnorkelerGraphicsSettings::GetActiveSettings(World).Scenery == UwhGraphics::SceneryQuality::Minimal, TEXT("scenery_minimal"));

			if (!bPhone)
			{
				Check(TouchAction(SnorkelerMenuAction_GraphicsRenderScale), TEXT("touch_render_scale_slider"));
				Check(FMath::IsNearlyEqual(USnorkelerGraphicsSettings::GetActiveSettings(World).ScreenPercentage, 75.f, 1.f), TEXT("render_scale_75"));
				Check(TouchAction(SnorkelerMenuAction_GraphicsWater), TEXT("touch_water"));
				Check(USnorkelerGraphicsSettings::GetActiveSettings(World).Water == UwhGraphics::WaterQuality::Simple, TEXT("water_simple"));

				const bool LumenBefore = USnorkelerGraphicsSettings::GetActiveSettings(World).GlobalIlluminationQuality > 0;
				Check(TouchAction(SnorkelerMenuAction_GraphicsLumen), TEXT("touch_lumen"));
				Check((USnorkelerGraphicsSettings::GetActiveSettings(World).GlobalIlluminationQuality > 0) != LumenBefore, TEXT("lumen_toggled"));

				const int32 AaBefore = USnorkelerGraphicsSettings::GetActiveSettings(World).AntiAliasingQuality;
				Check(TouchAction(SnorkelerMenuAction_GraphicsAntiAliasing), TEXT("touch_aa"));
				Check(USnorkelerGraphicsSettings::GetActiveSettings(World).AntiAliasingQuality != AaBefore, TEXT("aa_changed"));

				// Verify VSync, WindowMode, and Resolution confirmation sequences (live + ini on disk).
				State->PresetShadowNow = USnorkelerGraphicsSettings::GetActiveSettings(World).ShadowQuality;
				FIntPoint IniRes = FIntPoint::ZeroValue;
				int32 IniMode = -1;
				bool IniVSync = false;

				// Baseline: toggle VSync and WindowMode once outside confirmation so ini has a known baseline.
				const bool VSyncInit = USnorkelerGraphicsSettings::GetVSyncEnabled();
				Check(TouchAction(SnorkelerMenuAction_GraphicsVSync), TEXT("touch_vsync"));
				Check(USnorkelerGraphicsSettings::GetVSyncEnabled() != VSyncInit, TEXT("vsync_toggled"));
				Check(TouchAction(SnorkelerMenuAction_GraphicsWindowMode), TEXT("touch_window_mode"));

				// Seq 1: RES -> VSYNC -> KEEP
				const FIntPoint Seq1Res0 = USnorkelerGraphicsSettings::GetScreenResolution();
				const EWindowMode::Type Seq1Mode0 = USnorkelerGraphicsSettings::GetWindowMode();
				const bool Seq1VSync0 = USnorkelerGraphicsSettings::GetVSyncEnabled();
				Check(TouchAction(SnorkelerMenuAction_GraphicsResolution), TEXT("seq1_res"));
				const FIntPoint Seq1Res1 = USnorkelerGraphicsSettings::GetScreenResolution();
				Check(USnorkelerGraphicsSettings::IsResolutionConfirmPending() && Seq1Res1 != Seq1Res0, TEXT("seq1_res_pending"));
				Check(TouchAction(SnorkelerMenuAction_GraphicsVSync), TEXT("seq1_vsync"));
				Check(USnorkelerGraphicsSettings::IsResolutionConfirmPending(), TEXT("seq1_still_pending_after_vsync"));
				Check(USnorkelerGraphicsSettings::GetScreenResolution() == Seq1Res1, TEXT("seq1_live_res_kept_after_vsync"));
				const bool bS1a = ReadIniDisplay(IniRes, IniMode, IniVSync);
				Check(bS1a && IniRes == Seq1Res0 && IniMode == static_cast<int32>(Seq1Mode0) && IniVSync == !Seq1VSync0,
					FString::Printf(TEXT("seq1_ini_old_res_new_vsync (ini=%dx%d m=%d v=%d)"), IniRes.X, IniRes.Y, IniMode, IniVSync ? 1 : 0));
				Check(TouchAction(SnorkelerMenuAction_GraphicsConfirmResolution), TEXT("seq1_keep"));
				Check(!USnorkelerGraphicsSettings::IsResolutionConfirmPending(), TEXT("seq1_not_pending_after_keep"));
				Check(USnorkelerGraphicsSettings::GetScreenResolution() == Seq1Res1 && USnorkelerGraphicsSettings::GetVSyncEnabled() == !Seq1VSync0, TEXT("seq1_live_after_keep"));
				const bool bS1b = ReadIniDisplay(IniRes, IniMode, IniVSync);
				Check(bS1b && IniRes == Seq1Res1 && IniMode == static_cast<int32>(Seq1Mode0) && IniVSync == !Seq1VSync0,
					FString::Printf(TEXT("seq1_ini_after_keep (ini=%dx%d m=%d v=%d)"), IniRes.X, IniRes.Y, IniMode, IniVSync ? 1 : 0));

				// Seq 2: RES -> WINDOW MODE -> REVERT
				const FIntPoint Seq2Res0 = USnorkelerGraphicsSettings::GetScreenResolution();
				const EWindowMode::Type Seq2Mode0 = USnorkelerGraphicsSettings::GetWindowMode();
				Check(TouchAction(SnorkelerMenuAction_GraphicsResolution), TEXT("seq2_res"));
				const FIntPoint Seq2Res1 = USnorkelerGraphicsSettings::GetScreenResolution();
				Check(TouchAction(SnorkelerMenuAction_GraphicsWindowMode), TEXT("seq2_winmode"));
				const EWindowMode::Type Seq2Mode1 = USnorkelerGraphicsSettings::GetWindowMode();
				Check(USnorkelerGraphicsSettings::IsResolutionConfirmPending() && Seq2Res1 != Seq2Res0 && Seq2Mode1 != Seq2Mode0, TEXT("seq2_live_changed_pending"));
				const bool bS2a = ReadIniDisplay(IniRes, IniMode, IniVSync);
				Check(bS2a && IniRes == Seq2Res0 && IniMode == static_cast<int32>(Seq2Mode0),
					FString::Printf(TEXT("seq2_ini_kept_old_during_pending (ini=%dx%d m=%d)"), IniRes.X, IniRes.Y, IniMode));
				Check(TouchAction(SnorkelerMenuAction_GraphicsRevertResolution), TEXT("seq2_revert"));
				Check(!USnorkelerGraphicsSettings::IsResolutionConfirmPending(), TEXT("seq2_not_pending_after_revert"));
				Check(USnorkelerGraphicsSettings::GetScreenResolution() == Seq2Res0 && USnorkelerGraphicsSettings::GetWindowMode() == Seq2Mode0, TEXT("seq2_live_reverted_both"));
				Check(ReadIniDisplay(IniRes, IniMode, IniVSync) && IniRes == Seq2Res0 && IniMode == static_cast<int32>(Seq2Mode0),
					FString::Printf(TEXT("seq2_ini_reverted_both (ini=%dx%d m=%d)"), IniRes.X, IniRes.Y, IniMode));

				// Seq 4: RES -> RES -> REVERT (back to the first one)
				const FIntPoint Seq4Res0 = USnorkelerGraphicsSettings::GetScreenResolution();
				const EWindowMode::Type Seq4Mode0 = USnorkelerGraphicsSettings::GetWindowMode();
				Check(TouchAction(SnorkelerMenuAction_GraphicsResolution), TEXT("seq4_res_first"));
				const FIntPoint Seq4Res1 = USnorkelerGraphicsSettings::GetScreenResolution();
				Check(TouchAction(SnorkelerMenuAction_GraphicsResolution), TEXT("seq4_res_second"));
				const FIntPoint Seq4Res2 = USnorkelerGraphicsSettings::GetScreenResolution();
				Check(USnorkelerGraphicsSettings::IsResolutionConfirmPending() && Seq4Res1 != Seq4Res0 && Seq4Res2 != Seq4Res1, TEXT("seq4_two_distinct_res"));
				Check(TouchAction(SnorkelerMenuAction_GraphicsRevertResolution), TEXT("seq4_revert"));
				Check(!USnorkelerGraphicsSettings::IsResolutionConfirmPending(), TEXT("seq4_not_pending_after_revert"));
				Check(USnorkelerGraphicsSettings::GetScreenResolution() == Seq4Res0 && USnorkelerGraphicsSettings::GetWindowMode() == Seq4Mode0,
					FString::Printf(TEXT("seq4_live_back_to_first (%dx%d==%dx%d)"), USnorkelerGraphicsSettings::GetScreenResolution().X, USnorkelerGraphicsSettings::GetScreenResolution().Y, Seq4Res0.X, Seq4Res0.Y));
				const bool bS4 = ReadIniDisplay(IniRes, IniMode, IniVSync);
				Check(bS4 && IniRes == Seq4Res0 && IniMode == static_cast<int32>(Seq4Mode0),
					FString::Printf(TEXT("seq4_ini_back_to_first (ini=%dx%d m=%d)"), IniRes.X, IniRes.Y, IniMode));

				// Seq 3: RES -> WINDOW MODE -> timeout (10 s countdown ticks in Stage 1)
				State->TimeoutExpectRes = USnorkelerGraphicsSettings::GetScreenResolution();
				State->TimeoutExpectMode = USnorkelerGraphicsSettings::GetWindowMode();
				Check(TouchAction(SnorkelerMenuAction_GraphicsResolution), TEXT("seq3_res"));
				Check(TouchAction(SnorkelerMenuAction_GraphicsWindowMode), TEXT("seq3_winmode"));
				Check(USnorkelerGraphicsSettings::IsResolutionConfirmPending()
					&& USnorkelerGraphicsSettings::GetScreenResolution() != State->TimeoutExpectRes
					&& USnorkelerGraphicsSettings::GetWindowMode() != State->TimeoutExpectMode, TEXT("seq3_pending_live_changed"));
				Check(ReadIniDisplay(IniRes, IniMode, IniVSync) && IniRes == State->TimeoutExpectRes && IniMode == static_cast<int32>(State->TimeoutExpectMode),
					TEXT("seq3_ini_kept_old_during_pending"));
				State->Stage = 1;
				State->StageTime = Now;
				return true;
			}

			// Phone path finishes here.
			Check(TouchAction(SnorkelerMenuAction_Back), TEXT("touch_back"));
			Check(PC->MenuState.Page == ESnorkelerMenuPage::Settings, TEXT("back_returned_to_settings"));
			Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Custom, TEXT("back_kept_custom"));
			return Finish();
		}

		if (State->Stage == 1)
		{
			// Wait for the real 10 s resolution confirmation timeout in PlayerTick.
			if (USnorkelerGraphicsSettings::IsResolutionConfirmPending())
			{
				if (InStage < 12.5) { return true; }
				Check(false, TEXT("seq3_timeout_did_not_fire_within_12.5s"));
			}
			else
			{
				Check(InStage >= 9.0, FString::Printf(TEXT("seq3_timeout_fired_at_%.1fs"), InStage));
			}
			FIntPoint IniRes = FIntPoint::ZeroValue;
			int32 IniMode = -1;
			bool IniVSync = false;
			Check(USnorkelerGraphicsSettings::GetScreenResolution() == State->TimeoutExpectRes
				&& USnorkelerGraphicsSettings::GetWindowMode() == State->TimeoutExpectMode, TEXT("seq3_live_reverted_both"));
			const bool bS3 = ReadIniDisplay(IniRes, IniMode, IniVSync);
			Check(bS3
				&& IniRes == State->TimeoutExpectRes
				&& IniMode == static_cast<int32>(State->TimeoutExpectMode),
				FString::Printf(TEXT("seq3_ini_reverted_both (ini=%dx%d m=%d)"), IniRes.X, IniRes.Y, IniMode));

			const IConsoleVariable* ShadowCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ShadowQuality"));
			Check(ShadowCVar && ShadowCVar->GetInt() == State->PresetShadowNow, TEXT("gus_did_not_undo_preset_shadow"));

			// Verify RERUN BENCHMARK enters Measuring state, completes, and does NOT switch away from Custom
			// (skipped in PIE/editor where the row is hidden and benchmarks never run).
			if (!USnorkelerGraphicsSettings::IsPcEditorOrPie(World))
			{
				Check(TouchAction(SnorkelerMenuAction_GraphicsRerunBenchmark), TEXT("touch_rerun_benchmark"));
				Check(PC->bGraphicsBenchmarkPending, TEXT("rerun_benchmark_measuring_state"));
				State->Stage = 2;
				State->StageTime = Now;
				return true;
			}
			Check(TouchAction(SnorkelerMenuAction_Back), TEXT("touch_back"));
			Check(PC->MenuState.Page == ESnorkelerMenuPage::Settings, TEXT("back_returned_to_settings"));
			Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Custom, TEXT("back_kept_custom"));
			return Finish();
		}

		if (State->Stage == 2)
		{
			if (PC->bGraphicsBenchmarkPending)
			{
				if (InStage < 10.0) { return true; }
				Check(false, TEXT("rerun_benchmark_did_not_complete"));
			}
			Check(!PC->bGraphicsBenchmarkPending, TEXT("rerun_benchmark_completed"));
			Check(USnorkelerGraphicsSettings::HasValidPcBenchmark(), TEXT("rerun_benchmark_valid_score"));
			Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Custom, TEXT("rerun_benchmark_kept_custom"));

			// Verify BACK returns to Settings and keeps the saved state.
			Check(TouchAction(SnorkelerMenuAction_Back), TEXT("touch_back"));
			Check(PC->MenuState.Page == ESnorkelerMenuPage::Settings, TEXT("back_returned_to_settings"));
			Check(USnorkelerGraphicsSettings::GetEffectivePreset(World) == UwhGraphics::Preset::Custom, TEXT("back_kept_custom"));
			return Finish();
		}
		return Finish();
	}));
#endif
}

void ASnorkelerPlayerController::ReplaySmokeTest(const FString& Options)
{
#if UE_BUILD_SHIPPING
	UE_LOG(LogSnorkeler, Warning, TEXT("[ReplaySmoke] not available in Shipping."));
#else
	const bool bQuitWhenDone = Options.Contains(TEXT("quit"));
	const FString ShotDir = FPaths::ProjectSavedDir() / TEXT("Screenshots/WindowsEditor/Issue18");
	IFileManager::Get().MakeDirectory(*ShotDir, true);

	if (Options.Contains(TEXT("menu")))
	{
		FString LangStr = TEXT("en");
		FString OutFile = TEXT("replays_menu.png");
		FParse::Value(*Options, TEXT("lang="), LangStr);
		FParse::Value(*Options, TEXT("out="), OutFile);

		ESnorkelerLanguage Lang = ESnorkelerLanguage::English;
		if (LangStr.Equals(TEXT("de"), ESearchCase::IgnoreCase)) { Lang = ESnorkelerLanguage::German; }
		else if (LangStr.Equals(TEXT("ja"), ESearchCase::IgnoreCase)) { Lang = ESnorkelerLanguage::Japanese; }
		USnorkelerLocalization::SetLanguage(Lang);

		TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
		struct FMenuShotState { int32 Stage = 0; double T0 = 0.0; FString Out; };
		TSharedRef<FMenuShotState> MState = MakeShared<FMenuShotState>();
		MState->Out = ShotDir / OutFile;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, MState, bQuitWhenDone](float) -> bool
		{
			ASnorkelerPlayerController* PC = WeakThis.Get();
			if (!PC) { return false; }
			const double Now = FPlatformTime::Seconds();
			if (MState->Stage == 0)
			{
				PC->bMenuRequested = true;
				PC->ScanSavedReplays();
				PC->MenuState.Page = ESnorkelerMenuPage::Replays;
				PC->UpdateMenuState();
				int32 SX = 0, SY = 0;
				PC->GetViewportSize(SX, SY);
				const float Pt = PC->GetPointScale(SX, SY);
				float MinPt = 999.f;
				for (const FSnorkelerMenuItem& It : PC->MenuState.Items)
				{
					MinPt = FMath::Min(MinPt, static_cast<float>(It.HalfSize.Y * 2.0) / FMath::Max(0.01f, Pt));
				}
				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayMenuShot] items=%d min_touch_target_height_pt=%.1f"), PC->MenuState.Items.Num(), MinPt);
				MState->Stage = 1;
				MState->T0 = Now;
				return true;
			}
			if (MState->Stage == 1)
			{
				if (Now - MState->T0 < 0.3) { return true; }
				FScreenshotRequest::RequestScreenshot(MState->Out, true, false);
				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayMenuShot] screenshot %s"), *MState->Out);
				MState->Stage = 2;
				MState->T0 = Now;
				return true;
			}
			if (Now - MState->T0 < 0.3) { return true; }
			if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
			return false;
		}));
		return;
	}

	if (Options.Contains(TEXT("fullmatch")))
	{
		TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, bQuitWhenDone](float) -> bool
		{
			ASnorkelerPlayerController* PC = WeakThis.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(World);
			if (!PC || !World || !GM || !Replay) { return false; }

			Replay->SetRecordingEnabled(true);
			PC->bMenuRequested = false;
			GM->StartSetup(EUwhGameSetup::SixVSix);
			GM->OnBuzzer();
			PC->UpdateMenuState();

			Replay->AppendTestSamples(World, 19799, 0.1);
			const FUwhReplayRecordStats Stats33 = Replay->GetRecordingStats();
			FString FullFile;
			const double TSave0 = FPlatformTime::Seconds();
			const bool bSaved = Replay->StopAndSaveRecording(&FullFile, FString(), false);
			const double SaveGameThreadMs = (FPlatformTime::Seconds() - TSave0) * 1000.0;
			Replay->FlushPendingSaves();
			const double TotalSaveWaitMs = (FPlatformTime::Seconds() - TSave0) * 1000.0;

			const FString Dir = UUwhReplaySubsystem::GetReplaysDirectory();
			const FString FullPath = FPaths::Combine(Dir, FullFile);
			const int64 FileBytes = IFileManager::Get().FileSize(*FullPath);

			TArray<FString> TempCopies;
			for (int32 i = 1; i <= 9; ++i)
			{
				const FString CopyName = FString::Printf(TEXT("uwh_replay_20260101_0000%02d_full33m.json"), i);
				const FString CopyPath = FPaths::Combine(Dir, CopyName);
				if (IFileManager::Get().Copy(*CopyPath, *FullPath) == COPY_OK)
				{
					TempCopies.Add(CopyName);
				}
			}

			double ListMaxMs = 0.0, ListSumMs = 0.0;
			int32 ListedValid = 0;
			for (int32 Run = 0; Run < 5; ++Run)
			{
				const double TL0 = FPlatformTime::Seconds();
				const TArray<FUwhReplayListEntry> Listed = UUwhReplaySubsystem::ListSavedReplays();
				const double DtMs = (FPlatformTime::Seconds() - TL0) * 1000.0;
				ListSumMs += DtMs;
				if (DtMs > ListMaxMs) { ListMaxMs = DtMs; }
				ListedValid = 0;
				for (const FUwhReplayListEntry& E : Listed) { if (E.bValid) { ++ListedValid; } }
			}
			const double ListAvgMs = ListSumMs / 5.0;

			Replay->StartRecording(TEXT("match"), TEXT("6v6"));
			Replay->AppendTestSamples(World, 30050, 0.1);
			FString TruncFile;
			Replay->StopAndSaveRecording(&TruncFile, FString(), true);
			bool bSawTruncated = false;
			int32 SawDropped = 0;
			for (const FUwhReplayListEntry& E : UUwhReplaySubsystem::ListSavedReplays())
			{
				if (E.Filename.Equals(TruncFile, ESearchCase::IgnoreCase))
				{
					bSawTruncated = E.bTruncated;
					SawDropped = E.DroppedRows;
					break;
				}
			}

			FString DelErr;
			UUwhReplaySubsystem::DeleteSavedReplay(FullFile, DelErr);
			UUwhReplaySubsystem::DeleteSavedReplay(TruncFile, DelErr);
			for (const FString& C : TempCopies) { UUwhReplaySubsystem::DeleteSavedReplay(C, DelErr); }

			const bool bPass = bSaved && FileBytes > 0 && SaveGameThreadMs < 50.0 && ListMaxMs < 50.0 && bSawTruncated && SawDropped > 0;
			UE_LOG(LogSnorkeler, Log, TEXT("[ReplayFullMatch] rows=19800 mem_mb=%.2f file_mb=%.2f save_gt_ms=%.2f save_bg_total_ms=%.2f list_10files_avg_ms=%.2f list_10files_max_ms=%.2f listed_valid=%d trunc_flag=%d dropped=%d PASS=%d"),
				static_cast<double>(Stats33.EstimatedMemoryBytes) / (1024.0 * 1024.0),
				static_cast<double>(FileBytes) / (1024.0 * 1024.0),
				SaveGameThreadMs, TotalSaveWaitMs, ListAvgMs, ListMaxMs, ListedValid,
				bSawTruncated ? 1 : 0, SawDropped, bPass ? 1 : 0);

			if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
			return false;
		}));
		return;
	}

	if (Options.Contains(TEXT("fidelity")))
	{
		IConsoleVariable* SampleTurnCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("snorkeler.SampleVisualTurn"));
		const int32 PrevSampleTurn = SampleTurnCVar ? SampleTurnCVar->GetInt() : 0;
		if (SampleTurnCVar) { SampleTurnCVar->Set(2, ECVF_SetByCode); }
		TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
		struct FLivePawnSnap
		{
			FString Name;
			FVector Loc;
			float Yaw = 0.f;
			bool bRef = false;
			ASnorkelerCharacter::FDrawnLimbSnapshot Limbs;
		};
		struct FLiveFrameSnap { double T = 0.0; FVector PuckLoc; TArray<FLivePawnSnap> Pawns; };
		struct FLimbErrBuckets
		{
			TArray<double> Head, HandL, HandR, StickTip, KneeL, KneeR, FinTipL, FinTipR;
			void Add(const ASnorkelerCharacter::FDrawnLimbSnapshot& A, const ASnorkelerCharacter::FDrawnLimbSnapshot& B, bool bIncludeStick)
			{
				if (!A.bValid || !B.bValid) { return; }
				Head.Add(FVector::Dist(A.Head, B.Head));
				HandL.Add(FVector::Dist(A.HandL, B.HandL));
				HandR.Add(FVector::Dist(A.HandR, B.HandR));
				if (bIncludeStick) { StickTip.Add(FVector::Dist(A.StickTip, B.StickTip)); }
				KneeL.Add(FVector::Dist(A.KneeL, B.KneeL));
				KneeR.Add(FVector::Dist(A.KneeR, B.KneeR));
				FinTipL.Add(FVector::Dist(A.FinTipL, B.FinTipL));
				FinTipR.Add(FVector::Dist(A.FinTipR, B.FinTipR));
			}
		};
		struct FFidelityState
		{
			int32 Stage = 0;
			double StartWorld = 0.0;
			FString SavedFile;
			TArray<FLiveFrameSnap> Frames;
			int32 DiveFrames = 0;
			int32 FastPuckFrames = 0;
			int32 ContMatchedFrames = 0;
			double LastContT = -1.0;
			TArray<double> SwimPosErrs, SwimYawErrs, PuckPosErrs;
			FLimbErrBuckets ContLimbs;
			FLimbErrBuckets JumpLimbs;
			TArray<double> JumpSeekMs;
		};
		TSharedRef<FFidelityState> FState = MakeShared<FFidelityState>();

		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, FState, bQuitWhenDone, SampleTurnCVar, PrevSampleTurn](float) -> bool
		{
			ASnorkelerPlayerController* PC = WeakThis.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(World);
			if (!PC || !World || !GM || !Replay) { return false; }

			auto Pct = [](TArray<double>& Arr, double P) -> double
			{
				if (Arr.Num() == 0) { return 0.0; }
				Arr.Sort();
				const int32 Idx = FMath::Clamp(FMath::FloorToInt(P * (Arr.Num() - 1)), 0, Arr.Num() - 1);
				return Arr[Idx];
			};
			auto LogLimbs = [&](const TCHAR* Tag, FLimbErrBuckets& B)
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[%s] samples=%d | Head(%.2f/%.2f/%.2f) HandL(%.2f/%.2f/%.2f) HandR(%.2f/%.2f/%.2f) StickTip(%.2f/%.2f/%.2f) KneeL(%.2f/%.2f/%.2f) KneeR(%.2f/%.2f/%.2f) FinTipL(%.2f/%.2f/%.2f) FinTipR(%.2f/%.2f/%.2f)"),
					Tag, B.Head.Num(),
					Pct(B.Head, 0.50), Pct(B.Head, 0.95), Pct(B.Head, 1.0),
					Pct(B.HandL, 0.50), Pct(B.HandL, 0.95), Pct(B.HandL, 1.0),
					Pct(B.HandR, 0.50), Pct(B.HandR, 0.95), Pct(B.HandR, 1.0),
					Pct(B.StickTip, 0.50), Pct(B.StickTip, 0.95), Pct(B.StickTip, 1.0),
					Pct(B.KneeL, 0.50), Pct(B.KneeL, 0.95), Pct(B.KneeL, 1.0),
					Pct(B.KneeR, 0.50), Pct(B.KneeR, 0.95), Pct(B.KneeR, 1.0),
					Pct(B.FinTipL, 0.50), Pct(B.FinTipL, 0.95), Pct(B.FinTipL, 1.0),
					Pct(B.FinTipR, 0.50), Pct(B.FinTipR, 0.95), Pct(B.FinTipR, 1.0));
			};

			if (FState->Stage == 0)
			{
				Replay->SetRecordingEnabled(true);
				PC->bMenuRequested = false;
				GM->StartSetup(EUwhGameSetup::SixVSix);
				GM->OnBuzzer();
				PC->UpdateMenuState();
				FState->StartWorld = World->GetTimeSeconds();
				FState->Stage = 1;
				return true;
			}
			if (FState->Stage == 1)
			{
				const double RecT = Replay->GetRecordingElapsedTime();
				FLiveFrameSnap Snap;
				Snap.T = RecT;
				for (TActorIterator<APuckActor> It(World); It; ++It)
				{
					Snap.PuckLoc = It->GetActorLocation();
					const EPuckMotion M = It->GetMotionState();
					if (M == EPuckMotion::Sliding || M == EPuckMotion::Flying) { ++FState->FastPuckFrames; }
					break;
				}
				for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
				{
					if (!IsValid(*It) || It->bSpectator || !It->GetBreath()) { continue; }
					FLivePawnSnap PS;
					PS.Name = It->Skills.Name.IsEmpty() ? It->GetName() : It->Skills.Name;
					PS.Loc = It->GetActorLocation();
					PS.Yaw = FRotator::NormalizeAxis(It->GetActorRotation().Yaw);
					PS.bRef = It->bReferee;
					PS.Limbs = It->GetDrawnLimbSnapshot();
					if (It->GetReplayDiveFlags() != 0u) { ++FState->DiveFrames; }
					Snap.Pawns.Add(MoveTemp(PS));
				}
				if (FState->Frames.Num() == 0 || RecT > FState->Frames.Last().T + 1e-5)
				{
					FState->Frames.Add(MoveTemp(Snap));
				}
				if (RecT < 20.0 || (FState->FastPuckFrames == 0 && RecT < 45.0)) { return true; }

				Replay->StopAndSaveRecording(&FState->SavedFile, FString(), true);
				FString Err;
				if (!PC->StartReplayPlayback(FState->SavedFile, false, Err))
				{
					UE_LOG(LogSnorkeler, Error, TEXT("[ReplayFidelity] playback failed: %s"), *Err);
					if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
					return false;
				}
				// Stage 2: run 20 s of continuous unpaused playback at 1.0x and compare every frame's drawn limbs.
				Replay->SetPlaybackSpeed(1.0f);
				Replay->SetPlaybackPaused(false);
				FState->Stage = 2;
				return true;
			}
			if (FState->Stage == 2)
			{
				const double PlayT = Replay->GetPlaybackTime();
				const double EndT = Replay->GetPlaybackEndTime();
				if (PlayT > FState->LastContT + 1e-4 && FState->Frames.Num() > 0)
				{
					FState->LastContT = PlayT;
					// Binary-search nearest live frame to PlayT.
					int32 Lo = 0, Hi = FState->Frames.Num() - 1;
					while (Lo < Hi)
					{
						const int32 Mid = (Lo + Hi) / 2;
						if (FState->Frames[Mid].T < PlayT) { Lo = Mid + 1; }
						else { Hi = Mid; }
					}
					int32 BestIdx = Lo;
					if (Lo > 0 && FMath::Abs(FState->Frames[Lo - 1].T - PlayT) < FMath::Abs(FState->Frames[Lo].T - PlayT))
					{
						BestIdx = Lo - 1;
					}
					const FLiveFrameSnap& F = FState->Frames[BestIdx];
					if (FMath::Abs(F.T - PlayT) <= 0.025)
					{
						++FState->ContMatchedFrames;
						for (TActorIterator<APuckActor> It(World); It; ++It)
						{
							FState->PuckPosErrs.Add(FVector::Dist(F.PuckLoc, It->GetActorLocation()));
							break;
						}
						for (const FLivePawnSnap& PS : F.Pawns)
						{
							if (const ASnorkelerCharacter* Act = Replay->FindReplayActor(PS.Name))
							{
								FState->SwimPosErrs.Add(FVector::Dist(PS.Loc, Act->GetActorLocation()));
								const float DYaw = FMath::Abs(FRotator::NormalizeAxis(PS.Yaw - Act->GetActorRotation().Yaw));
								FState->SwimYawErrs.Add(static_cast<double>(DYaw));
								FState->ContLimbs.Add(PS.Limbs, Act->GetDrawnLimbSnapshot(), !PS.bRef);
							}
						}
					}
				}
				if (!Replay->IsPlaybackAtEnd() && PlayT < EndT - 0.05)
				{
					return true;
				}

				// Stage 3: 20 deterministic random jumps across the recording, measuring jump cost & settled limbs.
				Replay->SetPlaybackPaused(true);
				const double StartT = Replay->GetPlaybackStartTime();
				TArray<int32> ValidIndices;
				ValidIndices.Reserve(FState->Frames.Num());
				for (int32 i = 0; i < FState->Frames.Num(); ++i)
				{
					if (FState->Frames[i].T >= StartT && FState->Frames[i].T <= EndT)
					{
						ValidIndices.Add(i);
					}
				}
				uint32 Rng = 0x5EED2026u;
				const int32 NumJumps = FMath::Min(20, ValidIndices.Num());
				for (int32 j = 0; j < NumJumps; ++j)
				{
					Rng = Rng * 1664525u + 1013904223u;
					const int32 PickIdx = ValidIndices[static_cast<int32>(Rng % static_cast<uint32>(ValidIndices.Num()))];
					const FLiveFrameSnap& F = FState->Frames[PickIdx];
					Replay->SeekPlayback(F.T);
					FState->JumpSeekMs.Add(Replay->GetLastSeekMs());
					for (const FLivePawnSnap& PS : F.Pawns)
					{
						if (const ASnorkelerCharacter* Act = Replay->FindReplayActor(PS.Name))
						{
							FState->JumpLimbs.Add(PS.Limbs, Act->GetDrawnLimbSnapshot(), !PS.bRef);
						}
					}
				}

				double SeekSum = 0.0, SeekMax = 0.0;
				for (double Ms : FState->JumpSeekMs) { SeekSum += Ms; SeekMax = FMath::Max(SeekMax, Ms); }
				const double SeekAvg = FState->JumpSeekMs.Num() > 0 ? (SeekSum / FState->JumpSeekMs.Num()) : 0.0;

				const double SwimPosMed = Pct(FState->SwimPosErrs, 0.50), SwimPosP95 = Pct(FState->SwimPosErrs, 0.95), SwimPosMax = Pct(FState->SwimPosErrs, 1.0);
				const double SwimYawMed = Pct(FState->SwimYawErrs, 0.50), SwimYawP95 = Pct(FState->SwimYawErrs, 0.95), SwimYawMax = Pct(FState->SwimYawErrs, 1.0);
				const double PuckPosMed = Pct(FState->PuckPosErrs, 0.50), PuckPosP95 = Pct(FState->PuckPosErrs, 0.95), PuckPosMax = Pct(FState->PuckPosErrs, 1.0);

				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayFidelity] live_frames=%d cont_matched=%d dive_frames=%d fast_puck_frames=%d | swimmer_pos_cm(med=%.2f p95=%.2f max=%.2f) | swimmer_yaw_deg(med=%.2f p95=%.2f max=%.2f) | puck_pos_cm(med=%.2f p95=%.2f max=%.2f)"),
					FState->Frames.Num(), FState->ContMatchedFrames, FState->DiveFrames, FState->FastPuckFrames,
					SwimPosMed, SwimPosP95, SwimPosMax,
					SwimYawMed, SwimYawP95, SwimYawMax,
					PuckPosMed, PuckPosP95, PuckPosMax);
				LogLimbs(TEXT("ReplayLimbsContinuous"), FState->ContLimbs);
				LogLimbs(TEXT("ReplayLimbsJumps"), FState->JumpLimbs);
				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayJumpCost] jumps=%d avg_ms=%.2f max_ms=%.2f PASS=%d"),
					FState->JumpSeekMs.Num(), SeekAvg, SeekMax, (SeekMax < 50.0) ? 1 : 0);

				if (SampleTurnCVar) { SampleTurnCVar->Set(PrevSampleTurn, ECVF_SetByCode); }
				PC->EndGameNow();
				FString DelErr;
				UUwhReplaySubsystem::DeleteSavedReplay(FState->SavedFile, DelErr);
				if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
				return false;
			}
			return false;
		}));
		return;
	}

	if (Options.Contains(TEXT("appearance")))
	{
		TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
		struct FAppSnap
		{
			FString Name;
			bool bRef = false;
			bool bHuman = false;
			ESnorkelerBodyType Body = ESnorkelerBodyType::Male;
			ESnorkelerHandedness Hand = ESnorkelerHandedness::Right;
			bool bTorso = false;
			int32 Build = 0;
			int32 Face = 0;
			float Stubble = 0.f;
			float Scale = 1.f;
			FLinearColor Cap, Skin, Hair, Eye, Suit, Glove, Fin;
		};
		struct FAppState
		{
			int32 Stage = 0;
			double WaitUntil = 0.0;
			ESnorkelerBodyType OrigBody = ESnorkelerBodyType::Male;
			ESnorkelerHandedness OrigHand = ESnorkelerHandedness::Right;
			TArray<FAppSnap> LiveSnaps;
			FString SavedFile;
		};
		TSharedRef<FAppState> AState = MakeShared<FAppState>();

		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, AState, bQuitWhenDone](float) -> bool
		{
			ASnorkelerPlayerController* PC = WeakThis.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(World);
			if (!PC || !World || !GM || !Replay) { return false; }
			const double Now = FPlatformTime::Seconds();

			if (AState->Stage == 0)
			{
				AState->OrigBody = USnorkelerPlayerProfile::GetBodyType();
				AState->OrigHand = USnorkelerPlayerProfile::GetHandedness();
				USnorkelerPlayerProfile::SetBodyType(World, ESnorkelerBodyType::Female);
				USnorkelerPlayerProfile::SetHandedness(World, ESnorkelerHandedness::Left);

				Replay->SetRecordingEnabled(true);
				PC->bMenuRequested = false;
				GM->StartSetup(EUwhGameSetup::SixVSix);
				GM->OnBuzzer();
				PC->UpdateMenuState();
				AState->WaitUntil = Now + 1.5;
				AState->Stage = 1;
				return true;
			}
			if (AState->Stage == 1)
			{
				if (Now < AState->WaitUntil) { return true; }
				for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
				{
					if (!IsValid(*It) || It->bSpectator || !It->GetBreath()) { continue; }
					FAppSnap S;
					S.Name = It->Skills.Name.IsEmpty() ? It->GetName() : It->Skills.Name;
					S.bRef = It->bReferee;
					S.bHuman = (!It->bAiPawn && !It->bReferee);
					S.Body = It->GetBodyType();
					S.Hand = It->GetHandedness();
					S.bTorso = It->GetSuitCoversTorso();
					S.Build = static_cast<int32>(It->GetResolvedBuild());
					S.Face = It->GetResolvedFace();
					S.Stubble = It->GetResolvedStubble();
					S.Scale = static_cast<float>(It->GetActorScale3D().X);
					S.Cap = It->CapTint;
					S.Skin = It->GetResolvedSkinColor();
					It->GetResolvedFaceColors(S.Hair, S.Eye);
					S.Suit = It->GetResolvedSuitColor();
					S.Glove = It->GetResolvedGloveColor();
					S.Fin = It->GetResolvedFinColor();
					AState->LiveSnaps.Add(MoveTemp(S));
				}

				Replay->StopAndSaveRecording(&AState->SavedFile, FString(), true);

				USnorkelerPlayerProfile::SetBodyType(World, ESnorkelerBodyType::Male);
				USnorkelerPlayerProfile::SetHandedness(World, ESnorkelerHandedness::Right);

				FString Err;
				if (!PC->StartReplayPlayback(AState->SavedFile, false, Err))
				{
					UE_LOG(LogSnorkeler, Error, TEXT("[ReplayAppearance] playback failed: %s"), *Err);
					USnorkelerPlayerProfile::SetBodyType(World, AState->OrigBody);
					USnorkelerPlayerProfile::SetHandedness(World, AState->OrigHand);
					if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
					return false;
				}
				Replay->SetPlaybackPaused(true);
				AState->WaitUntil = Now + 0.2;
				AState->Stage = 2;
				return true;
			}
			if (AState->Stage == 2)
			{
				if (Now < AState->WaitUntil) { return true; }
				auto NearCol = [](const FLinearColor& A, const FLinearColor& B)
				{
					return FMath::Abs(A.R - B.R) < 0.015f && FMath::Abs(A.G - B.G) < 0.015f && FMath::Abs(A.B - B.B) < 0.015f;
				};
				int32 ActorsChecked = 0, PropsChecked = 0, Mismatches = 0, HumanChecked = 0, RefChecked = 0;
				for (const FAppSnap& S : AState->LiveSnaps)
				{
					const ASnorkelerCharacter* Act = Replay->FindReplayActor(S.Name);
					if (!Act)
					{
						UE_LOG(LogSnorkeler, Error, TEXT("[ReplayAppearance] MISSING actor %s"), *S.Name);
						++Mismatches;
						continue;
					}
					++ActorsChecked;
					if (S.bHuman) { ++HumanChecked; }
					if (S.bRef) { ++RefChecked; }

					FLinearColor RHair, REye;
					Act->GetResolvedFaceColors(RHair, REye);
					auto CheckProp = [&](const TCHAR* Field, bool bOk)
					{
						++PropsChecked;
						if (!bOk)
						{
							++Mismatches;
							UE_LOG(LogSnorkeler, Error, TEXT("[ReplayAppearance] MISMATCH %s.%s"), *S.Name, Field);
						}
					};
					CheckProp(TEXT("body"), Act->GetBodyType() == S.Body);
					CheckProp(TEXT("hand"), Act->GetHandedness() == S.Hand);
					CheckProp(TEXT("suit_covers_torso"), Act->GetSuitCoversTorso() == S.bTorso);
					CheckProp(TEXT("build"), static_cast<int32>(Act->GetResolvedBuild()) == S.Build);
					CheckProp(TEXT("face"), Act->GetResolvedFace() == S.Face);
					CheckProp(TEXT("stubble"), FMath::Abs(Act->GetResolvedStubble() - S.Stubble) < 0.02f);
					CheckProp(TEXT("scale"), FMath::Abs(static_cast<float>(Act->GetActorScale3D().X) - S.Scale) < 0.01f);
					if (!S.bRef) { CheckProp(TEXT("cap"), NearCol(Act->CapTint, S.Cap)); }
					CheckProp(TEXT("skin"), NearCol(Act->GetResolvedSkinColor(), S.Skin));
					CheckProp(TEXT("hair"), NearCol(RHair, S.Hair));
					CheckProp(TEXT("eye"), NearCol(REye, S.Eye));
					CheckProp(TEXT("suit"), NearCol(Act->GetResolvedSuitColor(), S.Suit));
					CheckProp(TEXT("glove"), NearCol(Act->GetResolvedGloveColor(), S.Glove));
					CheckProp(TEXT("fin"), NearCol(Act->GetResolvedFinColor(), S.Fin));
				}

				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayAppearance] actors=%d (human=%d ref=%d) props=%d mismatches=%d PASS=%d"),
					ActorsChecked, HumanChecked, RefChecked, PropsChecked, Mismatches, (Mismatches == 0 && ActorsChecked >= 15 && HumanChecked == 1 && RefChecked >= 3) ? 1 : 0);

				PC->EndGameNow();
				USnorkelerPlayerProfile::SetBodyType(World, AState->OrigBody);
				USnorkelerPlayerProfile::SetHandedness(World, AState->OrigHand);
				FString DelErr;
				UUwhReplaySubsystem::DeleteSavedReplay(AState->SavedFile, DelErr);
				if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
				return false;
			}
			return false;
		}));
		return;
	}

	if (Options.Contains(TEXT("touchshot")))
	{
		FString OutPath;
		FParse::Value(*Options, TEXT("out="), OutPath);
		if (OutPath.IsEmpty()) { OutPath = ShotDir / TEXT("replay_touch_es31.png"); }
		TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
		struct FTouchShotState
		{
			int32 Stage = 0;
			double WaitUntil = 0.0;
			FString SavedFile;
		};
		TSharedRef<FTouchShotState> TState = MakeShared<FTouchShotState>();

		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, TState, OutPath, bQuitWhenDone](float) -> bool
		{
			ASnorkelerPlayerController* PC = WeakThis.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(World);
			if (!PC || !World || !GM || !Replay) { return false; }
			const double Now = FPlatformTime::Seconds();

			if (TState->Stage == 0)
			{
				if (IConsoleVariable* TouchCV = IConsoleManager::Get().FindConsoleVariable(TEXT("snorkeler.TouchControls")))
				{
					TouchCV->Set(1, ECVF_SetByCode);
				}
				Replay->SetRecordingEnabled(true);
				PC->bMenuRequested = false;
				GM->StartSetup(EUwhGameSetup::SixVSix);
				GM->OnBuzzer();
				PC->UpdateMenuState();
				TState->WaitUntil = Now + 3.0;
				TState->Stage = 1;
				return true;
			}
			if (TState->Stage == 1)
			{
				if (Now < TState->WaitUntil) { return true; }
				Replay->StopAndSaveRecording(&TState->SavedFile, FString(), true);
				FString Err;
				PC->StartReplayPlayback(TState->SavedFile, false, Err);
				Replay->SetPlaybackPaused(false);
				TState->WaitUntil = Now + 0.6;
				TState->Stage = 2;
				return true;
			}
			if (TState->Stage == 2)
			{
				if (Now < TState->WaitUntil) { return true; }
				int32 VX = 0, VY = 0;
				PC->GetViewportSize(VX, VY);
				const float PtPx = FMath::Max(0.1f, PC->GetTouchState().PointScale);
				const FSnorkelerTouchState& TS = PC->GetTouchState();
				const ESnorkelerTouchButton Expected[] = {
					ESnorkelerTouchButton::Menu, ESnorkelerTouchButton::CoachReplay,
					ESnorkelerTouchButton::CoachPlay, ESnorkelerTouchButton::CoachNext,
					ESnorkelerTouchButton::CoachSpeed, ESnorkelerTouchButton::CoachCamera
				};
				float MinPt = 999.f;
				int32 ActiveBtns = 0;
				for (const ESnorkelerTouchButton B : Expected)
				{
					const FSnorkelerTouchButtonState& BS = TS.Buttons[static_cast<int32>(B)];
					if (BS.Radius > 0.f)
					{
						++ActiveBtns;
						MinPt = FMath::Min(MinPt, (BS.Radius * 2.f) / PtPx);
					}
				}
				const float LeaveH = PC->ReplayLeaveBtnRect.bIsValid ? static_cast<float>(PC->ReplayLeaveBtnRect.GetSize().Y) / PtPx : 0.f;
				const float EventH = PC->ReplayEventBtnRect.bIsValid ? static_cast<float>(PC->ReplayEventBtnRect.GetSize().Y) / PtPx : 0.f;
				const float ScrubH = PC->ReplayScrubRect.bIsValid ? static_cast<float>(PC->ReplayScrubRect.GetSize().Y) / PtPx : 0.f;
				MinPt = FMath::Min(MinPt, FMath::Min(LeaveH, FMath::Min(EventH, ScrubH)));
				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayTouchShot] viewport=%dx%d pt_px=%.3f enabled=%d coach=%d active_btns=%d leave_pt=%.1f event_pt=%.1f scrub_pt=%.1f min_target_pt=%.1f out=%s"),
					VX, VY, PtPx, TS.bEnabled ? 1 : 0, TS.bCoachControls ? 1 : 0, ActiveBtns, LeaveH, EventH, ScrubH, MinPt, *OutPath);
				FScreenshotRequest::RequestScreenshot(OutPath, true, false);
				TState->WaitUntil = Now + 0.35;
				TState->Stage = 3;
				return true;
			}
			if (Now < TState->WaitUntil) { return true; }
			PC->EndGameNow();
			FString DelErr;
			UUwhReplaySubsystem::DeleteSavedReplay(TState->SavedFile, DelErr);
			if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
			return false;
		}));
		return;
	}

	if (Options.Contains(TEXT("stills")))
	{
		TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
		struct FStillMoment
		{
			FString Tag;
			bool bCaptured = false;
			double ReplayT = 0.0;
			FVector CamLoc = FVector::ZeroVector;
			FRotator CamRot = FRotator::ZeroRotator;
		};
		struct FStillState
		{
			int32 Stage = 0;
			double StartWorld = 0.0;
			double WaitUntil = 0.0;
			FString SavedFile;
			FStillMoment Moments[3];
			int32 ReplayIdx = 0;
			int32 PendingLiveIdx = -1;
			bool bPendingUnpause = false;
		};
		TSharedRef<FStillState> SState = MakeShared<FStillState>();
		SState->Moments[0].Tag = TEXT("ref");
		SState->Moments[1].Tag = TEXT("dive");
		SState->Moments[2].Tag = TEXT("strike");

		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, SState, ShotDir, bQuitWhenDone](float) -> bool
		{
			ASnorkelerPlayerController* PC = WeakThis.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(World);
			if (!PC || !World || !GM || !Replay) { return false; }
			const double Now = FPlatformTime::Seconds();

			if (SState->Stage == 0)
			{
				Replay->SetRecordingEnabled(true);
				PC->bMenuRequested = false;
				GM->StartSetup(EUwhGameSetup::SixVSix);
				PC->SetCoachCamera(ECoachCameraMode::Free);
				if (PC->CoachCamera)
				{
					PC->CoachCamera->SetFreePose(FVector(0.f, -950.f, 450.f), FRotator(-32.f, 90.f, 0.f));
					PC->SetControlRotation(FRotator(-32.f, 90.f, 0.f));
				}
				GM->OnBuzzer();
				PC->UpdateMenuState();
				SState->StartWorld = World->GetTimeSeconds();
				SState->WaitUntil = Now + 0.2;
				SState->Stage = 1;
				return true;
			}
			if (SState->Stage == 1)
			{
				if (Now < SState->WaitUntil) { return true; }
				const double Elapsed = World->GetTimeSeconds() - SState->StartWorld;
				const double RecT = Replay->GetRecordingElapsedTime();

				// Check for moments: 0=ref signal, 1=dive, 2=strike/flick
				if (SState->bPendingUnpause)
				{
					SState->bPendingUnpause = false;
					UGameplayStatics::SetGamePaused(World, false);
					SState->WaitUntil = Now + 0.25;
					return true;
				}
				if (SState->PendingLiveIdx >= 0)
				{
					FStillMoment& M = SState->Moments[SState->PendingLiveIdx];
					M.ReplayT = Replay->GetRecordingElapsedTime();
					const FString Path = ShotDir / FString::Printf(TEXT("live_%s.png"), *M.Tag);
					FScreenshotRequest::RequestScreenshot(Path, false, false);
					UE_LOG(LogSnorkeler, Log, TEXT("[ReplayStills] LIVE %s t=%.3f"), *M.Tag, M.ReplayT);
					SState->PendingLiveIdx = -1;
					SState->bPendingUnpause = true;
					SState->WaitUntil = Now + 0.15;
					return true;
				}

				auto CaptureLive = [&](int32 Idx, const FVector& FocusLoc, const FVector& Offset)
				{
					FStillMoment& M = SState->Moments[Idx];
					M.bCaptured = true;
					M.ReplayT = RecT;
					M.CamLoc = FocusLoc + Offset;
					M.CamRot = (FocusLoc - M.CamLoc).Rotation();
					UGameplayStatics::SetGamePaused(World, true);
					if (PC->CoachCamera)
					{
						PC->CoachCamera->SetFreePose(M.CamLoc, M.CamRot);
						PC->SetControlRotation(M.CamRot);
					}
					SState->PendingLiveIdx = Idx;
					SState->WaitUntil = Now + 0.25;
				};

				if (!SState->Moments[0].bCaptured)
				{
					for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
					{
						if (It->bReferee && It->GetSignal() != ESnorkelerSignal::None)
						{
							CaptureLive(0, It->GetActorLocation(), FVector(0.f, -240.f, 40.f));
							return true;
						}
					}
				}
				if (!SState->Moments[1].bCaptured && Elapsed > 1.5)
				{
					for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
					{
						if (!It->bReferee && !It->bSpectator && It->GetReplayDiveFlags() != 0u)
						{
							CaptureLive(1, It->GetActorLocation(), FVector(0.f, -260.f, 60.f));
							return true;
						}
					}
				}
				if (!SState->Moments[2].bCaptured && Elapsed > 4.0)
				{
					APuckActor* Puck = nullptr;
					for (TActorIterator<APuckActor> It(World); It; ++It) { Puck = *It; break; }
					for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
					{
						if (!It->bReferee && !It->bSpectator && (It->GetReplayStickReachWeight() > 0.20f || (Puck && Puck->GetCarrier() == *It && Elapsed > 7.0)))
						{
							CaptureLive(2, It->GetActorLocation(), FVector(0.f, -240.f, 50.f));
							return true;
						}
					}
				}

				const bool bAllCaptured = SState->Moments[0].bCaptured && SState->Moments[1].bCaptured && SState->Moments[2].bCaptured;
				if (bAllCaptured || Elapsed > 25.0)
				{
					// Fallback if any moment wasn't caught: capture at current time around puck/ref
					for (int32 i = 0; i < 3; ++i)
					{
						if (!SState->Moments[i].bCaptured)
						{
							FVector Focus(0.f, 0.f, -150.f);
							for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
							{
								if ((i == 0 && It->bReferee) || (i != 0 && !It->bReferee && !It->bSpectator))
								{
									Focus = It->GetActorLocation();
									break;
								}
							}
							CaptureLive(i, Focus, FVector(0.f, -260.f, 50.f));
							return true;
						}
					}
					Replay->StopAndSaveRecording(&SState->SavedFile);
					FString Err;
					PC->StartReplayPlayback(SState->SavedFile, false, Err);
					PC->SetCoachCamera(ECoachCameraMode::Free);
					Replay->SetPlaybackPaused(true);
					SState->ReplayIdx = 0;
					SState->Stage = 2;
					SState->WaitUntil = Now + 0.3;
					return true;
				}
				return true;
			}
			if (SState->Stage == 2)
			{
				if (Now < SState->WaitUntil) { return true; }
				if (SState->ReplayIdx >= 3)
				{
					PC->EndGameNow();
					FString DelErr;
					UUwhReplaySubsystem::DeleteSavedReplay(SState->SavedFile, DelErr);
					UE_LOG(LogSnorkeler, Log, TEXT("[ReplayStills] DONE"));
					if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
					return false;
				}
				const FStillMoment& M = SState->Moments[SState->ReplayIdx];
				Replay->SeekPlayback(M.ReplayT);
				if (PC->CoachCamera)
				{
					PC->CoachCamera->SetFreePose(M.CamLoc, M.CamRot);
					PC->SetControlRotation(M.CamRot);
				}
				SState->Stage = 3;
				SState->WaitUntil = Now + 0.3;
				return true;
			}
			if (SState->Stage == 3)
			{
				if (Now < SState->WaitUntil) { return true; }
				const FStillMoment& M = SState->Moments[SState->ReplayIdx];
				const FString Path = ShotDir / FString::Printf(TEXT("replay_%s.png"), *M.Tag);
				FScreenshotRequest::RequestScreenshot(Path, false, false);
				UE_LOG(LogSnorkeler, Log, TEXT("[ReplayStills] REPLAY %s t=%.3f"), *M.Tag, M.ReplayT);
				++SState->ReplayIdx;
				SState->Stage = 2;
				SState->WaitUntil = Now + 0.3;
				return true;
			}
			return false;
		}));
		return;
	}

	double RecordSeconds = 60.0;
	FParse::Value(*Options, TEXT("seconds="), RecordSeconds);
	RecordSeconds = FMath::Clamp(RecordSeconds, 5.0, 120.0);

	TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
	struct FReplaySmokeState
	{
		int32 Stage = 0;
		int32 Failures = 0;
		int32 Checks = 0;
		double StageStartWorld = 0.0;
		double RecordSeconds = 60.0;
		FString SavedFile;
		double WorstPosErrCm = 0.0;
		double WorstYawErrDeg = 0.0;
		double WorstPuckErrCm = 0.0;
		TArray<double> CheckTimes;
	};
	TSharedRef<FReplaySmokeState> State = MakeShared<FReplaySmokeState>();
	State->RecordSeconds = RecordSeconds;

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, State, bQuitWhenDone](float) -> bool
	{
		ASnorkelerPlayerController* PC = WeakThis.Get();
		UWorld* World = PC ? PC->GetWorld() : nullptr;
		ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(World);
		if (!PC || !World || !GM || !Replay) { return false; }

		auto Check = [&](bool bOk, const FString& Label)
		{
			++State->Checks;
			if (!bOk) { ++State->Failures; }
			UE_LOG(LogSnorkeler, Log, TEXT("[ReplaySmoke] %s  %s"), bOk ? TEXT("PASS") : TEXT("FAIL"), *Label);
		};

		auto Finish = [&]() -> bool
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[ReplaySmoke] DONE checks=%d failures=%d max_pos_err_cm=%.3f max_yaw_err_deg=%.3f max_puck_err_cm=%.3f"),
				State->Checks, State->Failures, State->WorstPosErrCm, State->WorstYawErrDeg, State->WorstPuckErrCm);
			if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
			return false;
		};

		if (State->Stage == 0)
		{
			Replay->SetRecordingEnabled(true);
			PC->bMenuRequested = false;
			GM->StartSetup(EUwhGameSetup::SixVSix);
			GM->OnBuzzer();
			PC->UpdateMenuState();
			Check(Replay->IsRecording(), TEXT("recording_started_on_6v6"));
			State->StageStartWorld = World->GetTimeSeconds();
			State->Stage = 1;
			return true;
		}

		if (State->Stage == 1)
		{
			if (World->GetTimeSeconds() - State->StageStartWorld < State->RecordSeconds)
			{
				return true;
			}
			const FUwhReplayRecordStats Stats = Replay->GetRecordingStats();
			const double AvgUs = Stats.SamplesRecorded > 0 ? (Stats.TotalSampleUs / Stats.SamplesRecorded) : 0.0;
			UE_LOG(LogSnorkeler, Log, TEXT("[ReplaySmoke] RECORD_STATS samples=%d avg_us=%.1f max_us=%.1f mem_kb=%.1f"),
				Stats.SamplesRecorded, AvgUs, Stats.MaxSampleUs, static_cast<double>(Stats.EstimatedMemoryBytes) / 1024.0);

			const bool bSaved = Replay->StopAndSaveRecording(&State->SavedFile);
			Check(bSaved && !State->SavedFile.IsEmpty(), FString::Printf(TEXT("saved_replay (%s)"), *State->SavedFile));
			Replay->WaitForPendingSave(State->SavedFile);
			if (!bSaved) { return Finish(); }

			const FString FullPath = FPaths::Combine(UUwhReplaySubsystem::GetReplaysDirectory(), State->SavedFile);
			const int64 FileBytes = IFileManager::Get().FileSize(*FullPath);
			UE_LOG(LogSnorkeler, Log, TEXT("[ReplaySmoke] FILE_SIZE bytes=%lld"), FileBytes);
			Check(FileBytes > 1000, TEXT("replay_file_nonempty"));

			FString BadErr;
			Check(!PC->StartReplayPlayback(TEXT("../outside.json"), false, BadErr) && !BadErr.IsEmpty(), TEXT("reject_path_traversal"));

			FString LoadErr;
			Check(PC->StartReplayPlayback(State->SavedFile, false, LoadErr), FString::Printf(TEXT("start_playback (%s)"), *LoadErr));
			Check(Replay->IsPlaybackActive() && GM->IsReplayPlayback(), TEXT("playback_active_and_gm_locked"));
			Check(PC->IsCoachCameraActive(), TEXT("coach_camera_possessed"));

			const double Dur = Replay->GetPlaybackDuration();
			Check(Dur >= State->RecordSeconds - 2.0, FString::Printf(TEXT("duration_matches (%.1fs)"), Dur));
			for (int32 k = 0; k <= 10; ++k)
			{
				State->CheckTimes.Add(Replay->GetPlaybackStartTime() + Dur * (static_cast<double>(k) / 10.0));
			}
			State->Stage = 2;
			return true;
		}

		if (State->Stage == 2)
		{
			for (double T : State->CheckTimes)
			{
				Replay->SeekPlayback(T);
				double PosErr = 0.0, YawErr = 0.0, PuckErr = 0.0;
				Replay->MeasurePlaybackError(PosErr, YawErr, PuckErr);
				State->WorstPosErrCm = FMath::Max(State->WorstPosErrCm, PosErr);
				State->WorstYawErrDeg = FMath::Max(State->WorstYawErrDeg, YawErr);
				State->WorstPuckErrCm = FMath::Max(State->WorstPuckErrCm, PuckErr);
			}
			Check(State->WorstPosErrCm < 1.0, FString::Printf(TEXT("max_swimmer_pos_err (%.3f cm)"), State->WorstPosErrCm));
			Check(State->WorstYawErrDeg < 0.5, FString::Printf(TEXT("max_swimmer_yaw_err (%.3f deg)"), State->WorstYawErrDeg));
			Check(State->WorstPuckErrCm < 1.0, FString::Printf(TEXT("max_puck_pos_err (%.3f cm)"), State->WorstPuckErrCm));

			Replay->SeekPlayback(5.0);
			PC->CoachPlayPause();
			Check(Replay->IsPlaybackPaused(), TEXT("control_pause"));
			const double TBeforeStep = Replay->GetPlaybackTime();
			PC->CoachNext();
			Check(Replay->GetPlaybackTime() > TBeforeStep + 0.05, TEXT("control_step"));
			PC->CoachCycleSpeed();
			Check(FMath::IsNearlyEqual(Replay->GetPlaybackSpeed(), 0.5f, 0.01f), TEXT("control_speed_05"));
			PC->CoachCycleSpeed();
			Check(FMath::IsNearlyEqual(Replay->GetPlaybackSpeed(), 0.25f, 0.01f), TEXT("control_speed_025"));
			PC->CoachCycleSpeed();
			Check(FMath::IsNearlyEqual(Replay->GetPlaybackSpeed(), 2.0f, 0.01f), TEXT("control_speed_20"));
			Replay->SeekPlayback(Replay->GetPlaybackEndTime());
			Check(Replay->IsPlaybackAtEnd(), TEXT("control_end_of_file"));
			PC->CoachPlayPause();
			Check(!Replay->IsPlaybackPaused() && Replay->GetPlaybackTime() < 1.0, TEXT("control_play_from_end_restarts"));

			PC->EndGameNow();
			Check(!Replay->IsPlaybackActive() && !GM->IsReplayPlayback(), TEXT("left_replay_cleanly"));
			Check(PC->MenuState.bOpen, TEXT("returned_to_menu"));
			GM->StartSetup(EUwhGameSetup::ThreeVThree);
			GM->OnBuzzer();
			Check(GM->IsPlayLive() && !GM->IsReplayPlayback(), TEXT("new_match_normal"));
			Replay->DiscardRecording();

			FString DelErr;
			UUwhReplaySubsystem::DeleteSavedReplay(State->SavedFile, DelErr);
			return Finish();
		}
		return Finish();
	}));
#endif
}

void ASnorkelerPlayerController::CoachSmokeTest(const FString& Options)
{
#if UE_BUILD_SHIPPING
	UE_LOG(LogSnorkeler, Warning, TEXT("[CoachSmoke] not available in Shipping."));
#else
	const bool bQuitWhenDone = Options.Contains(TEXT("quit"));
	TWeakObjectPtr<ASnorkelerPlayerController> WeakThis(this);
	const double StartTime = FPlatformTime::Seconds();
	struct FSmokeState
	{
		int32 Stage = 0;
		double StageTime = 0.0;
		int32 Failures = 0;
		FVector PuckAtPause = FVector::ZeroVector;
		float PlayTimeAtPause = 0.f;
		FString PhaseBeforeNext;
	};
	TSharedRef<FSmokeState> State = MakeShared<FSmokeState>();
	State->StageTime = StartTime;

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakThis, State, bQuitWhenDone](float) -> bool
	{
		ASnorkelerPlayerController* PC = WeakThis.Get();
		if (!PC) { return false; }
		UWorld* World = PC->GetWorld();
		UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World);
		ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		const double Now = FPlatformTime::Seconds();
		const double InStage = Now - State->StageTime;

		auto Check = [State](bool bOk, const FString& What)
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[CoachSmoke] %s %s"), bOk ? TEXT("PASS") : TEXT("FAIL"), *What);
			if (!bOk) { ++State->Failures; }
		};
		auto Shot = [](const TCHAR* Name)
		{
			FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("CoachSmoke_%s"), Name), true, false);
			UE_LOG(LogSnorkeler, Log, TEXT("[CoachSmoke] screenshot %s"), Name);
		};
		auto Next = [State, Now]() { ++State->Stage; State->StageTime = Now; };
		// Under -nullrhi there is no viewport, so nothing is laid out: the actions are then called directly and
		// only the hit-testing goes unexercised.
		const bool bHeadless = !FApp::CanEverRender();
		auto PressMenuAction = [PC, bHeadless](int32 Action) -> bool
		{
			for (const FSnorkelerMenuItem& Item : PC->MenuState.Items)
			{
				if (Item.Action == Action) { return PC->HandleMenuPress(Item.Centre, 0); }
			}
			if (bHeadless && PC->MenuState.bOpen)
			{
				PC->ChooseMenuItem(Action);
				return true;
			}
			return false;
		};
		// A real finger: down on the button's centre, the frame's injection, up again.
		auto Tap = [PC, bHeadless](ESnorkelerTouchButton Which) -> bool
		{
			const FSnorkelerTouchButtonState& Button = PC->TouchState.Buttons[static_cast<int32>(Which)];
			if (Button.Radius <= 0.f && bHeadless)
			{
				if (Which == ESnorkelerTouchButton::Menu) { PC->OpenMenu(); }
				else { PC->PressCoachButton(Which); }
				return true;
			}
			if (Button.Radius <= 0.f) { return false; }
			const FVector2D Scale = PC->GetTouchLocationScale();
			const FVector Location(Button.Centre.X / FMath::Max(0.001, Scale.X), Button.Centre.Y / FMath::Max(0.001, Scale.Y), 0.0);
			PC->OnTouchBegin(ETouchIndex::Touch1, Location);
			PC->OnTouchEnd(ETouchIndex::Touch1, Location);
			return true;
		};
		// The first puck. An if, not a for-with-break: Apple clang rejects a loop whose increment never runs.
		const APuckActor* Puck = nullptr;
		if (World)
		{
			if (TActorIterator<APuckActor> It(World); It) { Puck = *It; }
		}

		switch (State->Stage)
		{
		case 0:
			if (InStage < 3.0) { return true; }
			// A render-less game skips the start menu (ASnorkelerGameMode::BeginPlay), so it is asked for there.
			if (bHeadless) { PC->OpenMenu(); }
			else { Check(PC->MenuState.bOpen, TEXT("the setup menu is open at level start")); }
			Check(PressMenuAction(SnorkelerMenuAction_OpenCoach), TEXT("the COACH tile is on the home page and takes a press"));
			Check(PC->MenuState.Page == ESnorkelerMenuPage::Coach, TEXT("COACH opens the PLAYBOOK page"));
			Check(PC->CoachPlays.Num() >= 5, FString::Printf(TEXT("the playbook lists the bundled plays (%d)"), PC->CoachPlays.Num()));
			Shot(TEXT("1_playbook"));
			Next();
			return true;
		case 1:
		{
			if (InStage < 1.0) { return true; }
			int32 WallSwing = INDEX_NONE;
			for (int32 Index = 0; Index < PC->CoachPlays.Num(); ++Index)
			{
				if (PC->CoachPlays[Index].File.Equals(TEXT("wall-swing"), ESearchCase::IgnoreCase)) { WallSwing = Index; }
			}
			Check(WallSwing != INDEX_NONE, TEXT("wall-swing is in the list"));
			Check(PressMenuAction(SnorkelerMenuAction_PlayFirst + FMath::Max(0, WallSwing)), TEXT("the play tile takes a press"));
			Check(!PC->MenuState.bOpen, TEXT("the menu closes once the play starts"));
			Check(PC->IsCoachCameraActive(), TEXT("the coach camera is possessed"));
			Check(Book && Book->HasPlay(EUwhTeam::White) && Book->IsStarted(), TEXT("the play is loaded for White and started"));
			Check(GM && GM->GetSetup() == EUwhGameSetup::Coach, TEXT("the game mode is in the COACH setup"));
			Check(GM && GM->GetTeamPlayers(EUwhTeam::White).Num() + GM->GetTeamPlayers(EUwhTeam::Black).Num() > 0, TEXT("the play staged a line-up"));
			Check(!FApp::UseFixedTimeStep(), TEXT("the menu session leaves the frame clock alone"));
			Next();
			return true;
		}
		case 2:
			if (InStage < 4.0) { return true; }
			if (!bHeadless)
			{
				Check(PC->TouchState.bCoachControls, TEXT("the touch state reports the coach row"));
				Check(PC->TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::CoachPlay)].Radius > 0.f
					&& PC->TouchState.Buttons[static_cast<int32>(ESnorkelerTouchButton::Stick)].Radius <= 0.f, TEXT("coach row laid out, swimmer cluster hidden"));
			}
			Check(PC->TouchState.bCoachRunning, TEXT("PLAY / PAUSE offers PAUSE while the play runs"));
			Check(Book && Book->GetPlayTime(EUwhTeam::White) > 1.f, FString::Printf(TEXT("the play clock runs (%.2f s, phase %s)"),
				Book ? Book->GetPlayTime(EUwhTeam::White) : -1.f, Book ? *Book->GetPhaseId(EUwhTeam::White) : TEXT("?")));
			Shot(TEXT("2_running"));
			Check(Tap(ESnorkelerTouchButton::CoachPlay), TEXT("PAUSE tapped"));
			State->PuckAtPause = Puck ? Puck->GetActorLocation() : FVector::ZeroVector;
			State->PlayTimeAtPause = Book ? Book->GetPlayTime(EUwhTeam::White) : 0.f;
			Next();
			return true;
		case 3:
			if (InStage < 1.5) { return true; }
			Check(World && World->IsPaused(), TEXT("PAUSE freezes the world"));
			Check(!PC->TouchState.bCoachRunning, TEXT("PLAY / PAUSE offers PLAY while paused"));
			Check(!Puck || FVector::Dist(Puck->GetActorLocation(), State->PuckAtPause) < 0.5, TEXT("the puck does not move while paused"));
			Check(Book && FMath::IsNearlyEqual(Book->GetPlayTime(EUwhTeam::White), State->PlayTimeAtPause, 0.01f), TEXT("the play clock does not move while paused"));
			Shot(TEXT("3_paused"));
			Check(Tap(ESnorkelerTouchButton::CoachSpeed), TEXT("SPEED tapped"));
			Check(Book && FMath::IsNearlyEqual(Book->GetPlaySpeed(), 0.5f), TEXT("SPEED goes x1 -> x0.5"));
			Check(Tap(ESnorkelerTouchButton::CoachCamera), TEXT("CAMERA tapped"));
			Check(PC->CoachCamera && PC->CoachCamera->GetMode() == ECoachCameraMode::Follow, TEXT("CAMERA goes TOP -> FOLLOW"));
			Check(Tap(ESnorkelerTouchButton::CoachPlay), TEXT("PLAY tapped"));
			Check(World && !World->IsPaused(), TEXT("PLAY unfreezes the world"));
			Next();
			return true;
		case 4:
			if (InStage < 3.0) { return true; }
			Shot(TEXT("4_follow_half_speed"));
			Check(Book && Book->GetPlayTime(EUwhTeam::White) > State->PlayTimeAtPause + 0.5f, TEXT("the clock runs again after PLAY"));
			State->PhaseBeforeNext = Book ? Book->GetPhaseId(EUwhTeam::White) : FString();
			Check(Tap(ESnorkelerTouchButton::CoachNext), TEXT("NEXT tapped"));
			Next();
			return true;
		case 5:
			if (InStage < 1.0) { return true; }
			UE_LOG(LogSnorkeler, Log, TEXT("[CoachSmoke] phase before NEXT '%s', after '%s' (a phase with no manual transition stays put)"),
				*State->PhaseBeforeNext, Book ? *Book->GetPhaseId(EUwhTeam::White) : TEXT("?"));
			Check(Tap(ESnorkelerTouchButton::CoachReplay), TEXT("REPLAY tapped"));
			Check(Book && Book->IsStarted() && Book->GetPlayTime(EUwhTeam::White) < 0.5f, TEXT("REPLAY restages and restarts the clock"));
			Next();
			return true;
		case 6:
			if (InStage < 2.0) { return true; }
			Check(Tap(ESnorkelerTouchButton::Menu) || (PC->OpenMenu(), true), TEXT("MENU tapped"));
			Check(PC->MenuState.bOpen, TEXT("the pause menu opens over the play"));
			Shot(TEXT("5_pause_menu"));
			Check(PressMenuAction(SnorkelerMenuAction_EndGame), TEXT("END GAME armed"));
			Check(PressMenuAction(SnorkelerMenuAction_EndGame), TEXT("END GAME confirmed"));
			Next();
			return true;
		case 7:
		{
			if (InStage < 1.5) { return true; }
			const ASnorkelerCharacter* Swimmer = PC->GetSnorkeler();
			Check(!PC->IsCoachCameraActive(), TEXT("END GAME hands the view back"));
			Check(Swimmer && !Swimmer->bSpectator && !Swimmer->IsHidden(), TEXT("the swimmer is back, visible and in the match"));
			Check(Book && !Book->HasPlay(EUwhTeam::White), TEXT("the play is unloaded"));
			Check(GM && GM->IsAwaitingSetup() && PC->MenuState.bOpen, TEXT("back on the setup menu"));
			Check(World && !World->IsPaused(), TEXT("the world is not left frozen"));
			Shot(TEXT("6_home_again"));
			Next();
			return true;
		}
		default:
			if (InStage < 1.0) { return true; }
			UE_LOG(LogSnorkeler, Log, TEXT("[CoachSmoke] DONE: %d failure(s)"), State->Failures);
			if (bQuitWhenDone) { FPlatformMisc::RequestExit(false); }
			return false;
		}
	}));
	UE_LOG(LogSnorkeler, Log, TEXT("[CoachSmoke] started"));
#endif
}

void ASnorkelerPlayerController::Pool(const FString& SizeName)
{
	if (UWorld* World = GetWorld())
	{
		if (ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			GM->Pool(SizeName);
		}
	}
}

void ASnorkelerPlayerController::CourtSizeSmokeTest(const FString& Options)
{
	const bool bQuit = Options.Contains(TEXT("quit"), ESearchCase::IgnoreCase);
	const bool bStills = Options.Contains(TEXT("stills"), ESearchCase::IgnoreCase);
	const FString Prefix = Options.Contains(TEXT("es31"), ESearchCase::IgnoreCase) ? TEXT("es31_") : TEXT("pc_");

	struct FCourtSmokeState
	{
		TWeakObjectPtr<ASnorkelerPlayerController> PC;
		bool bQuit = false;
		bool bStills = false;
		FString Prefix;
		int32 Step = 0;
		int32 WaitFrames = 2;
		int32 PassCount = 0;
		int32 FailCount = 0;
		double ClubFrameSumMs = 0.0;
		int64 ClubDrawSum = 0;
		int32 ClubSamples = 0;
		double StdFrameSumMs = 0.0;
		int64 StdDrawSum = 0;
		int32 StdSamples = 0;

		void Check(bool bCond, const TCHAR* Msg)
		{
			if (bCond)
			{
				++PassCount;
				UE_LOG(LogSnorkeler, Log, TEXT("[CourtSmoke] PASS: %s"), Msg);
			}
			else
			{
				++FailCount;
				UE_LOG(LogSnorkeler, Error, TEXT("[CourtSmoke] FAIL: %s"), Msg);
			}
		}

		void Shot(const FString& Name)
		{
			if (!bStills) { return; }
			const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots/WindowsEditor/CourtSizes"));
			IFileManager::Get().MakeDirectory(*Dir, true);
			const FString Path = FPaths::Combine(Dir, Prefix + Name + TEXT(".png"));
			FScreenshotRequest::RequestScreenshot(Path, true, false);
		}
	};

	TSharedRef<FCourtSmokeState> S = MakeShared<FCourtSmokeState>();
	S->PC = this;
	S->bQuit = bQuit;
	S->bStills = bStills;
	S->Prefix = Prefix;

	auto CountGoals = [](UWorld* World, bool bClubTag, int32& OutActive, int32& OutInactive)
	{
		OutActive = 0;
		OutInactive = 0;
		for (TActorIterator<AUwhGoalActor> It(World); It; ++It)
		{
			AUwhGoalActor* G = *It;
			if (!IsValid(G)) { continue; }
			if (G->Tags.Contains(FName(TEXT("RuntimeClubCourt"))) != bClubTag) { continue; }
			const bool bOn = G->IsActorTickEnabled() && G->GetActorEnableCollision()
				&& G->Trigger && G->Trigger->GetCollisionEnabled() != ECollisionEnabled::NoCollision;
			if (bOn) { ++OutActive; } else { ++OutInactive; }
		}
	};

	auto FindPuck = [](UWorld* World) -> APuckActor*
	{
		for (TActorIterator<APuckActor> It(World); It; ++It)
		{
			if (IsValid(*It)) { return *It; }
		}
		return nullptr;
	};

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([S, CountGoals, FindPuck](float DeltaTime) -> bool
	{
		ASnorkelerPlayerController* PC = S->PC.Get();
		UWorld* World = PC ? PC->GetWorld() : nullptr;
		ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		if (!PC || !World || !GM)
		{
			return false;
		}
		if (S->WaitFrames > 0)
		{
			--S->WaitFrames;
			return true;
		}

		// Step 0: Start clean on Standard, open GAME SETTINGS through real menu, press COURT -> CLUB.
		if (S->Step == 0)
		{
			GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
			PC->OpenMenu();
			PC->ChooseMenuItem(SnorkelerMenuAction_OpenSettings);
			S->Check(PC->GetMenuState().Page == ESnorkelerMenuPage::Settings, TEXT("opened GAME SETTINGS page"));

			// Find and press real COURT menu item
			bool bFoundCourt = false;
			for (const FSnorkelerMenuItem& Item : PC->GetMenuState().Items)
			{
				if (Item.Action == SnorkelerMenuAction_Court)
				{
					bFoundCourt = true;
					S->Check(Item.HalfSize.Y * 2.0 >= 43.0, TEXT("COURT row touch target >= 44 pt"));
					break;
				}
			}
			S->Check(bFoundCourt, TEXT("COURT item present on GAME SETTINGS"));
			PC->ChooseMenuItem(SnorkelerMenuAction_Court);
			S->Check(GM->GetPendingCourtSize() == EUwhCourtSize::Club, TEXT("COURT menu press selected CLUB"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 1: Capture settings page showing CLUB (21x12 m).
		if (S->Step == 1)
		{
			S->Shot(TEXT("settings_club"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 2: Close menu, start 3v3 match on CLUB.
		if (S->Step == 2)
		{
			PC->CloseMenu();
			GM->StartSetup(EUwhGameSetup::ThreeVThree);
			GM->OnBuzzer();
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 3: Verify CLUB geometry, actor visibility/collision/triggers, and position overhead camera.
		if (S->Step == 3)
		{
			S->Check(GM->GetCourtSize() == EUwhCourtSize::Club, TEXT("active court is CLUB after start"));
			const FBox Arena = GM->GetArena();
			S->Check(FMath::IsNearlyEqual(Arena.Min.X, 1414.0, 0.5) && FMath::IsNearlyEqual(Arena.Max.X, 3586.0, 0.5),
				TEXT("club arena X is 1414..3586"));
			S->Check(FMath::IsNearlyEqual(Arena.Min.Y, 650.0, 0.5) && FMath::IsNearlyEqual(Arena.Max.Y, 1850.0, 0.5),
				TEXT("club arena Y is 650..1850"));
			S->Check(FMath::IsNearlyEqual(GM->WestGoalX, 1450.f, 0.5f) && FMath::IsNearlyEqual(GM->EastGoalX, 3550.f, 0.5f),
				TEXT("club goal lines at 1450 / 3550"));

			int32 ShipOn = 0, ShipOff = 0, ClubOn = 0, ClubOff = 0;
			CountGoals(World, false, ShipOn, ShipOff);
			CountGoals(World, true, ClubOn, ClubOff);
			S->Check(ShipOn == 0 && ShipOff == 2, TEXT("shipped goal triggers disabled on CLUB"));
			S->Check(ClubOn == 2 && ClubOff == 0, TEXT("club goal triggers active on CLUB"));

			// Sub boxes check on Club: White 1950..2450, Black 2550..3050, Y 1860..2160
			const FBox WSub = GM->GetSubBox(EUwhTeam::White);
			const FBox BSub = GM->GetSubBox(EUwhTeam::Black);
			S->Check(FMath::IsNearlyEqual(WSub.Min.X, 1950.0, 1.0) && FMath::IsNearlyEqual(WSub.Max.X, 2450.0, 1.0)
				&& FMath::IsNearlyEqual(WSub.Min.Y, 1860.0, 1.0), TEXT("club White sub box at X 1950..2450, Y 1860..2160"));
			S->Check(FMath::IsNearlyEqual(BSub.Min.X, 2550.0, 1.0) && FMath::IsNearlyEqual(BSub.Max.X, 3050.0, 1.0),
				TEXT("club Black sub box at X 2550..3050"));

			// Spawn/activate CoachCamera in Free mode for overhead Club top view
			PC->SetCoachCamera(ECoachCameraMode::Free);
			if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
			{
				Cam->SetFreePose(FVector(2500.0, 1250.0, 2100.0), FRotator(-89.9f, -90.f, 0.f));
			}
			S->WaitFrames = 8;
			++S->Step;
			return true;
		}

		// Step 4: Sample Club perf at overhead pose, then capture Club top view.
		if (S->Step == 4)
		{
			S->ClubFrameSumMs += static_cast<double>(DeltaTime) * 1000.0;
			S->ClubDrawSum += GNumDrawCallsRHI[0];
			++S->ClubSamples;
			if (S->ClubSamples < 20) { return true; }

			S->Shot(TEXT("club_top"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 5: Move CoachCamera underwater toward Club East goal.
		if (S->Step == 5)
		{
			if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
			{
				Cam->SetFreePose(FVector(3080.0, 1250.0, -235.0), FRotator(-8.f, 0.f, 0.f));
			}
			S->WaitFrames = 4;
			++S->Step;
			return true;
		}

		// Step 6: Capture underwater Club goal still.
		if (S->Step == 6)
		{
			S->Shot(TEXT("club_goal"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 7: Return to human camera, test old Standard goal does NOT score.
		if (S->Step == 7)
		{
			PC->SetCoachCamera(ECoachCameraMode::Off);
			APuckActor* Puck = FindPuck(World);
			S->Check(Puck != nullptr, TEXT("puck exists on CLUB"));
			if (Puck)
			{
				// Place puck inside OLD Standard East trough (3767.25) -> must NOT score
				Puck->ResetTo(FVector(3767.25, 1250.0, -295.0));
			}
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 8: Confirm old goal did not score, now place puck inside CLUB East trough (3567.25).
		if (S->Step == 8)
		{
			S->Check(GM->ScoreWhite == 0 && GM->ScoreBlack == 0, TEXT("old standard goal did NOT score while CLUB active"));
			if (APuckActor* Puck = FindPuck(World))
			{
				Puck->ResetTo(FVector(3567.25, 1250.0, -295.0));
			}
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 9: Confirm White scored on Club East goal, restart, verify restart spots, score Club West goal.
		if (S->Step == 9)
		{
			S->Check(GM->ScoreWhite == 1, TEXT("scored at CLUB East goal (ScoreWhite == 1)"));
			GM->ResetAfterGoal();
			GM->OnBuzzer();
			if (ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn()))
			{
				const FVector Loc = Human->GetActorLocation();
				S->Check(Loc.X >= 1414.0 && Loc.X <= 1700.0 && Loc.Y >= 650.0 && Loc.Y <= 1850.0,
					TEXT("human restarted on CLUB West wall"));
			}
			if (APuckActor* Puck = FindPuck(World))
			{
				Puck->ResetTo(FVector(1432.75, 1250.0, -295.0));
			}
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 10: Confirm Black scored on Club West goal, restart, test Club substitution box.
		if (S->Step == 10)
		{
			S->Check(GM->ScoreBlack == 1, TEXT("scored at CLUB West goal (ScoreBlack == 1)"));
			GM->ResetAfterGoal();
			GM->OnBuzzer();

			// Move human into White's Club sub box -> substitution triggers
			if (ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn()))
			{
				const FBox WSub = GM->GetSubBox(EUwhTeam::White);
				const FVector C = WSub.GetCenter();
				Human->SetActorLocation(FVector(C.X, C.Y, -65.0));
			}
			S->WaitFrames = 4;
			++S->Step;
			return true;
		}

		// Step 11: Verify substitution occurred on Club, test packaged-build actor discovery parity
		// and Club Scenario Editor vs TRY IT world positions (wall-swing.json with cm distances),
		// then toggle COURT -> STANDARD mid-game (must defer!).
		if (S->Step == 11)
		{
			S->Check(GM->GetHumanBenchState() != EUwhBenchState::None, TEXT("substitution triggered in CLUB sub box"));

			// MUST FIX #6: packaged-build fallback (material + floor band) must find the exact same actor
			// set as editor UWH_* labels, and forcing snorkeler.CourtIgnoreActorNames=1 must still switch cleanly.
			int32 ByName = 0, ByFallback = 0, Diffs = 0;
			const bool bFallbackExact = GM->VerifyPackagedCourtFallback(ByName, ByFallback, Diffs);
			S->Check(bFallbackExact, *FString::Printf(
				TEXT("packaged fallback matches label discovery exactly (by_name=%d by_fallback=%d diffs=%d)"),
				ByName, ByFallback, Diffs));
			if (IConsoleVariable* IgnoreVar = IConsoleManager::Get().FindConsoleVariable(TEXT("snorkeler.CourtIgnoreActorNames")))
			{
				IgnoreVar->Set(1, ECVF_SetByCode);
				GM->ResetShippedCourtCaptureCache();
				GM->ApplyCourtSize(EUwhCourtSize::Standard);
				GM->ApplyCourtSize(EUwhCourtSize::Club);
				S->Check(GM->GetCourtSize() == EUwhCourtSize::Club,
					TEXT("switching to CLUB via packaged fallback (CourtIgnoreActorNames=1) succeeds"));
				IgnoreVar->Set(0, ECVF_SetByCode);
			}

			// MUST FIX #3: open shipped play with cm relative distances (two-on-one.json: RF go_to ahead=120, side=300)
			// in Scenario Editor on CLUB court, verify cm distance target resolves to exact Club world coordinates,
			// run TRY IT, and check every placed swimmer + puck by name against editor UV->World within 5 cm.
			const UwhCourt::CourtGeometry ClubGeom = GM->GetCourtGeometry();
			const FString TwoOnOnePath = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Playbook/two-on-one.json"));
			FString EdErr;
			const bool bOpened = PC->ScenarioEditor.OpenExisting(PC, TwoOnOnePath, true, TEXT("two-on-one.json"), EdErr);
			S->Check(bOpened, *FString::Printf(TEXT("ScenarioEditor opened two-on-one.json on CLUB (%s)"), *EdErr));
			if (bOpened)
			{
				const UwhScenario::State& EdState = PC->ScenarioEditor.Model().GetState();
				double PuckEx = 0.0, PuckEy = 0.0;
				UwhScenario::UVToWorld(EdState.puck_u, EdState.puck_v, EdState.attacking_black, PuckEx, PuckEy, ClubGeom);
				double RfTargetErrCm = 1e9;
				for (const UwhScenario::Swimmer& Sw : EdState.swimmers)
				{
					if (!Sw.is_opponent && Sw.pos == "RF")
					{
						double Tx = 0.0, Ty = 0.0;
						UwhScenario::UVToWorld(Sw.target_u, Sw.target_v, EdState.attacking_black, Tx, Ty, ClubGeom);
						RfTargetErrCm = FMath::Sqrt(FMath::Square(Tx - (PuckEx + 120.0)) + FMath::Square(Ty - (PuckEy + 300.0)));
					}
				}
				S->Check(RfTargetErrCm <= 1.0, *FString::Printf(
					TEXT("two-on-one on CLUB: RF ahead=120/side=300 target uses club geometry (err=%.2f cm <= 1 cm)"),
					RfTargetErrCm));

				FString TryErr;
				const bool bTried = PC->ScenarioEditor.TryIt(PC, TryErr);
				S->Check(bTried, *FString::Printf(TEXT("ScenarioEditor TRY IT succeeded on CLUB (%s)"), *TryErr));

				// Check immediately after TryIt (before bots swim away) for every placed swimmer by name + puck.
				// Note: two-on-one.json specifies formation "3-3" with opponent_players "FB", so C++ BuildRunSpec
				// spawns the single Black bot as N-LF (3-3 has no FB slot); match CF, RF by name and check puck.
				const TSet<FString> PlacedOur = { TEXT("CF"), TEXT("RF") };
				double MaxErrCm = 0.0;
				int32 MatchedCount = 0;
				for (const UwhScenario::Swimmer& Sw : EdState.swimmers)
				{
					const FString WantedPos = UTF8_TO_TCHAR(Sw.pos.c_str());
					if (Sw.is_opponent || !PlacedOur.Contains(WantedPos)) { continue; }
					double Ex = 0.0, Ey = 0.0;
					UwhScenario::UVToWorld(Sw.u, Sw.v, EdState.attacking_black, Ex, Ey, ClubGeom);
					const EUwhTeam WantedTeam = EdState.attacking_black ? EUwhTeam::Black : EUwhTeam::White;
					const FString Suffix = FString(TEXT("-")) + WantedPos;
					for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
					{
						ASnorkelerCharacter* Ch = *It;
						if (!IsValid(Ch) || !Ch->bAiPawn || Ch->bReferee || Ch->GetTeam() != WantedTeam) { continue; }
						if (Ch->Skills.Name.EndsWith(Suffix, ESearchCase::IgnoreCase))
						{
							const FVector Loc = Ch->GetActorLocation();
							const double ErrCm = FMath::Sqrt(FMath::Square(Loc.X - Ex) + FMath::Square(Loc.Y - Ey));
							MaxErrCm = FMath::Max(MaxErrCm, ErrCm);
							++MatchedCount;
							break;
						}
					}
				}
				double PuckErrCm = 1e9;
				if (APuckActor* Puck = FindPuck(World))
				{
					const FVector PL = Puck->GetActorLocation();
					PuckErrCm = FMath::Sqrt(FMath::Square(PL.X - PuckEx) + FMath::Square(PL.Y - PuckEy));
				}
				S->Check(MatchedCount == 2 && MaxErrCm <= 5.0 && PuckErrCm <= 5.0,
					*FString::Printf(TEXT("two-on-one on CLUB: editor vs TRY IT world by name matched=%d/2 max_err=%.2f cm puck_err=%.2f cm <= 5 cm"),
						MatchedCount, MaxErrCm, PuckErrCm));
			}

			// Also verify wall-swing.json (8 explicitly placed swimmers across both teams + cm phase distances)
			// on CLUB court: editor vs TRY IT world by name <= 5 cm.
			const FString WallSwingPath = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Playbook/wall-swing.json"));
			FString WsErr;
			const bool bWsOpened = PC->ScenarioEditor.OpenExisting(PC, WallSwingPath, true, TEXT("wall-swing.json"), WsErr);
			if (bWsOpened)
			{
				const UwhScenario::State& WsState = PC->ScenarioEditor.Model().GetState();
				FString WsTryErr;
				const bool bWsTried = PC->ScenarioEditor.TryIt(PC, WsTryErr);
				const TSet<FString> WsOur = { TEXT("RW"), TEXT("LW"), TEXT("C"), TEXT("RF"), TEXT("LF"), TEXT("FB") };
				const TSet<FString> WsOpp = { TEXT("LB"), TEXT("CB") };
				double WsMaxErr = 0.0;
				int32 WsMatched = 0;
				for (const UwhScenario::Swimmer& Sw : WsState.swimmers)
				{
					const FString WantedPos = UTF8_TO_TCHAR(Sw.pos.c_str());
					if (Sw.is_opponent ? !WsOpp.Contains(WantedPos) : !WsOur.Contains(WantedPos)) { continue; }
					double Ex = 0.0, Ey = 0.0;
					UwhScenario::UVToWorld(Sw.u, Sw.v, WsState.attacking_black, Ex, Ey, ClubGeom);
					const EUwhTeam WantedTeam = (Sw.is_opponent != WsState.attacking_black) ? EUwhTeam::Black : EUwhTeam::White;
					const FString Suffix = FString(TEXT("-")) + WantedPos;
					for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
					{
						ASnorkelerCharacter* Ch = *It;
						if (!IsValid(Ch) || !Ch->bAiPawn || Ch->bReferee || Ch->GetTeam() != WantedTeam) { continue; }
						if (Ch->Skills.Name.EndsWith(Suffix, ESearchCase::IgnoreCase))
						{
							const FVector Loc = Ch->GetActorLocation();
							WsMaxErr = FMath::Max(WsMaxErr, FMath::Sqrt(FMath::Square(Loc.X - Ex) + FMath::Square(Loc.Y - Ey)));
							++WsMatched;
							break;
						}
					}
				}
				S->Check(bWsTried && WsMatched == 8 && WsMaxErr <= 5.0,
					*FString::Printf(TEXT("wall-swing on CLUB: editor vs TRY IT world by name matched=%d/8 max_err=%.2f cm <= 5 cm"),
						WsMatched, WsMaxErr));
			}

			PC->LeaveCoachMode();
			GM->StartSetup(EUwhGameSetup::ThreeVThree);
			GM->OnBuzzer();
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}

		// Step 12: Test mid-game COURT -> STANDARD defer rule, then start next game.
		if (S->Step == 12)
		{
			PC->OpenMenu();
			PC->ChooseMenuItem(SnorkelerMenuAction_OpenSettings);
			PC->ChooseMenuItem(SnorkelerMenuAction_Court);
			S->Check(GM->GetCourtSize() == EUwhCourtSize::Club, TEXT("mid-game COURT change did NOT move walls during live match"));
			S->Check(GM->GetPendingCourtSize() == EUwhCourtSize::Standard && GM->HasPendingCourtSizeChange(),
				TEXT("mid-game COURT change queued STANDARD for next game"));
			PC->CloseMenu();

			// Now start next game -> switches to STANDARD!
			GM->StartSetup(EUwhGameSetup::ThreeVThree);
			GM->OnBuzzer();
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 13: Verify STANDARD restored (geometry, triggers, collision), position overhead camera.
		if (S->Step == 13)
		{
			S->Check(GM->GetCourtSize() == EUwhCourtSize::Standard, TEXT("next game switched active court back to STANDARD"));
			const FBox Arena = GM->GetArena();
			S->Check(FMath::IsNearlyEqual(Arena.Min.X, 1214.0, 0.5) && FMath::IsNearlyEqual(Arena.Max.X, 3786.0, 0.5),
				TEXT("standard arena X restored to 1214..3786"));
			S->Check(FMath::IsNearlyEqual(Arena.Min.Y, 500.0, 0.5) && FMath::IsNearlyEqual(Arena.Max.Y, 2000.0, 0.5),
				TEXT("standard arena Y restored to 500..2000"));

			int32 ShipOn = 0, ShipOff = 0, ClubOn = 0, ClubOff = 0;
			CountGoals(World, false, ShipOn, ShipOff);
			CountGoals(World, true, ClubOn, ClubOff);
			S->Check(ShipOn == 2 && ShipOff == 0, TEXT("shipped goal triggers restored on STANDARD"));
			S->Check(ClubOn == 0 && ClubOff == 2, TEXT("club goal triggers disabled on STANDARD"));

			PC->SetCoachCamera(ECoachCameraMode::Free);
			if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
			{
				Cam->SetFreePose(FVector(2500.0, 1250.0, 2100.0), FRotator(-89.9f, -90.f, 0.f));
			}
			S->WaitFrames = 8;
			++S->Step;
			return true;
		}

		// Step 14: Sample Standard perf at identical overhead pose, then capture Standard top view.
		if (S->Step == 14)
		{
			S->StdFrameSumMs += static_cast<double>(DeltaTime) * 1000.0;
			S->StdDrawSum += GNumDrawCallsRHI[0];
			++S->StdSamples;
			if (S->StdSamples < 20) { return true; }

			S->Shot(TEXT("standard_top"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 15: Score at Standard East goal.
		if (S->Step == 15)
		{
			PC->SetCoachCamera(ECoachCameraMode::Off);
			if (APuckActor* Puck = FindPuck(World))
			{
				Puck->ResetTo(FVector(3767.25, 1250.0, -295.0));
			}
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 16: Confirm Standard goal scored, log perf comparison, clean up and quit.
		S->Check(GM->ScoreWhite == 1, TEXT("scored at STANDARD East goal after switching back"));
		const double ClubMs = S->ClubSamples > 0 ? (S->ClubFrameSumMs / S->ClubSamples) : 0.0;
		const double ClubDC = S->ClubSamples > 0 ? (static_cast<double>(S->ClubDrawSum) / S->ClubSamples) : 0.0;
		const double StdMs  = S->StdSamples > 0 ? (S->StdFrameSumMs / S->StdSamples) : 0.0;
		const double StdDC  = S->StdSamples > 0 ? (static_cast<double>(S->StdDrawSum) / S->StdSamples) : 0.0;
		UE_LOG(LogSnorkeler, Log, TEXT("[CourtSmoke] PERF: standard(frame_ms=%.2f draw_calls=%.1f) club(frame_ms=%.2f draw_calls=%.1f)"),
			StdMs, StdDC, ClubMs, ClubDC);
		UE_LOG(LogSnorkeler, Log, TEXT("[CourtSmoke] SUMMARY: pass=%d fail=%d"), S->PassCount, S->FailCount);

		GM->SetCourtSize(EUwhCourtSize::Standard, /*bSaveChoice=*/true, /*bForceImmediate=*/true);
		if (S->bQuit)
		{
			FPlatformMisc::RequestExit(false);
		}
		return false;
	}), 0.f);
}


void ASnorkelerPlayerController::PoolSizeSmokeTest(const FString& Options)
{
#if UE_BUILD_SHIPPING
	(void)Options;
#else
	const bool bQuit = Options.Contains(TEXT("quit"), ESearchCase::IgnoreCase);
	const bool bStills = Options.Contains(TEXT("stills"), ESearchCase::IgnoreCase);
	if (Options.Contains(TEXT("perfbench"), ESearchCase::IgnoreCase))
	{
		struct FPerfBenchState
		{
			TWeakObjectPtr<ASnorkelerPlayerController> PC;
			bool bQuit = false;
			int32 Phase = 0; // 0..3: 3v3 swimmer view (50,25,50,25); 4..7: same deck view (50,25,50,25)
			int32 WaitFrames = 120;
			int32 Samples = 0;
			double SumMs = 0.0;
			int64 SumDC = 0;
			bool bConfigured = false;
		};
		TSharedRef<FPerfBenchState> B = MakeShared<FPerfBenchState>();
		B->PC = this;
		B->bQuit = bQuit;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([B](float DeltaTime) -> bool
		{
			ASnorkelerPlayerController* PC = B->PC.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			if (!PC || !World || !GM) { if (B->bQuit) { FPlatformMisc::RequestExit(false); } return false; }
			if (B->Phase >= 8) { if (B->bQuit) { FPlatformMisc::RequestExit(false); } return false; }
			if (!B->bConfigured)
			{
				const bool b25 = (B->Phase % 2 == 1);
				const bool bDeckView = (B->Phase >= 4);
				PC->CloseMenu();
				PC->SetCoachCamera(ECoachCameraMode::Off);
				GM->ApplyPoolAndCourtSize(b25 ? EUwhPoolSize::Pool25m : EUwhPoolSize::Pool50m,
					b25 ? EUwhCourtSize::Club : EUwhCourtSize::Standard);
				GM->StartSetup(bDeckView ? EUwhGameSetup::FreeSwim : EUwhGameSetup::ThreeVThree);
				if (bDeckView)
				{
					PC->SetCoachCamera(ECoachCameraMode::Free);
					if (ACoachCameraPawn* Cam = Cast<ACoachCameraPawn>(PC->GetPawn()))
					{
						const FVector Loc(-480.0, -480.0, 360.0);
						const FVector Look(2500.0, 1250.0, -20.0);
						Cam->SetFreePose(Loc, (Look - Loc).Rotation());
					}
				}
				else
				{
					GM->OnBuzzer();
					if (ASnorkelerCharacter* H = Cast<ASnorkelerCharacter>(PC->GetPawn()))
					{
						H->SetFirstPerson(true);
					}
				}
				int32 TotalPrims = 0, PoolPrims = 0, VenuePrims = 0;
				for (TActorIterator<AActor> It(World); It; ++It)
				{
					TArray<UPrimitiveComponent*> Comps;
					It->GetComponents<UPrimitiveComponent>(Comps);
					for (UPrimitiveComponent* C : Comps)
					{
						if (C && C->IsVisible())
						{
							++TotalPrims;
							if (It->IsA<AOlympicPoolActor>()) { ++PoolPrims; }
							else if (It->IsA<ASnorkelerVenue>()) { ++VenuePrims; }
						}
					}
				}
				UE_LOG(LogSnorkeler, Log, TEXT("[PoolPerfBench] Phase %d (%s, %s): visible_prims=%d (pool=%d venue=%d)"),
					B->Phase, bDeckView ? TEXT("deck") : TEXT("3v3_fpv"), b25 ? TEXT("25m") : TEXT("50m"),
					TotalPrims, PoolPrims, VenuePrims);
				B->bConfigured = true;
				B->WaitFrames = 120;
				B->Samples = 0;
				B->SumMs = 0.0;
				B->SumDC = 0;
				return true;
			}
			if (B->WaitFrames > 0) { --B->WaitFrames; return true; }
			B->SumMs += static_cast<double>(DeltaTime) * 1000.0;
			B->SumDC += GNumDrawCallsRHI[0];
			++B->Samples;
			if (B->Samples >= 2000)
			{
				const bool b25 = (B->Phase % 2 == 1);
				const bool bDeckView = (B->Phase >= 4);
				UE_LOG(LogSnorkeler, Log, TEXT("[PoolPerfBench] RESULT Phase %d (%s, %s, 2000f after 120f pause): frame_ms=%.3f draw_calls=%.1f"),
					B->Phase, bDeckView ? TEXT("deck") : TEXT("3v3_fpv"), b25 ? TEXT("25m") : TEXT("50m"),
					B->SumMs / B->Samples, static_cast<double>(B->SumDC) / B->Samples);
				++B->Phase;
				B->bConfigured = false;
			}
			return true;
		}), 0.f);
		return;
	}
	const FString Prefix = Options.Contains(TEXT("es31"), ESearchCase::IgnoreCase) ? TEXT("es31_") : TEXT("pc_");

	struct FPoolSmokeState
	{
		TWeakObjectPtr<ASnorkelerPlayerController> PC;
		bool bQuit = false;
		bool bStills = false;
		FString Prefix;
		int32 Step = 0;
		int32 WaitFrames = 4;
		int32 SubStep = 0;
		int32 SubTicks = 0;
		double SubElapsed = 0.0;
		int32 PassCount = 0;
		int32 FailCount = 0;
		int32 ShotIdx = 0;
		bool bShotPositioned = false;
		TWeakObjectPtr<ASnorkelerCharacter> TestBot;
		double P25FrameSumMs = 0.0;
		int64  P25DrawSum = 0;
		int32  P25Samples = 0;
		double P50FrameSumMs = 0.0;
		int64  P50DrawSum = 0;
		int32  P50Samples = 0;

		void Check(bool bCond, const TCHAR* Label)
		{
			if (bCond) { ++PassCount; UE_LOG(LogSnorkeler, Log, TEXT("[PoolSmoke] PASS: %s"), Label); }
			else       { ++FailCount; UE_LOG(LogSnorkeler, Error, TEXT("[PoolSmoke] FAIL: %s"), Label); }
		}

		void Shot(const FString& Name) const
		{
			if (!bStills) { return; }
			const FString Path = FPaths::ProjectSavedDir() / TEXT("Screenshots/WindowsEditor/Pool25m") / (Prefix + Name + TEXT(".png"));
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
			FScreenshotRequest::RequestScreenshot(Path, /*bShowUI=*/true, /*bAddUniqueSuffix=*/false);
		}
	};

	TSharedRef<FPoolSmokeState> S = MakeShared<FPoolSmokeState>();
	S->PC = this;
	S->bQuit = bQuit;
	S->bStills = bStills;
	S->Prefix = Prefix;

	auto FindPuck = [](UWorld* World) -> APuckActor*
	{
		for (TActorIterator<APuckActor> It(World); It; ++It) { return *It; }
		return nullptr;
	};
	auto FindPool = [](UWorld* World) -> AOlympicPoolActor*
	{
		for (TActorIterator<AOlympicPoolActor> It(World); It; ++It) { return *It; }
		return nullptr;
	};
	auto PoseCoachCam = [](ASnorkelerPlayerController* PC, const FVector& Loc, const FRotator& Rot)
	{
		PC->SetCoachCamera(ECoachCameraMode::Free);
		if (ACoachCameraPawn* Cam = Cast<ACoachCameraPawn>(PC->GetPawn()))
		{
			Cam->SetFreePose(Loc, Rot);
		}
	};
	auto DumpFreeSwimActors = [](UWorld* World, const TCHAR* Tag)
	{
		int32 Count = 0;
		for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
		{
			const ASnorkelerCharacter* C = *It;
			if (!IsValid(C)) { continue; }
			++Count;
			const FVector L = C->GetActorLocation();
			UE_LOG(LogSnorkeler, Log,
				TEXT("[PoolSmoke] %s Actor#%d: %s loc=(%.1f,%.1f,%.1f) hidden=%d ai=%d ref=%d spec=%d sub=%d"),
				Tag, Count, *C->GetName(), L.X, L.Y, L.Z,
				C->IsHidden() ? 1 : 0, C->bAiPawn ? 1 : 0, C->bReferee ? 1 : 0,
				C->bSpectator ? 1 : 0, static_cast<int32>(C->SubStatus));
		}
		UE_LOG(LogSnorkeler, Log, TEXT("[PoolSmoke] %s TotalASnorkelerCharacter=%d"), Tag, Count);
	};
	auto CheckRestartLineupY = [S](UWorld* World, ASnorkelerGameMode* GM, ASnorkelerPlayerController* PC, const TCHAR* Tag)
	{
		ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn());
		const bool bHumanAt1375 = Human && FMath::Abs(Human->GetActorLocation().Y - 1375.0) <= 2.0;
		double MinBotGap = 9999.0;
		for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
		{
			const ASnorkelerCharacter* C = *It;
			if (!IsValid(C) || C == Human || C->bReferee || C->bSpectator || !C->IsActivePlayer()) { continue; }
			if (C->GetTeam() == GM->PlayerTeam)
			{
				MinBotGap = FMath::Min(MinBotGap, FMath::Abs(C->GetActorLocation().Y - 1375.0));
			}
		}
		S->Check(bHumanAt1375, *FString::Printf(TEXT("%s: human starts at Y=1375 (actual=%.1f)"), Tag, Human ? Human->GetActorLocation().Y : -1.0));
		S->Check(MinBotGap >= 179.0, *FString::Printf(TEXT("%s: teammate bots keep >=180 cm gap from human (min=%.1f)"), Tag, MinBotGap));
	};

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([S, FindPuck, FindPool, PoseCoachCam, DumpFreeSwimActors, CheckRestartLineupY](float DeltaTime) -> bool
	{
		ASnorkelerPlayerController* PC = S->PC.Get();
		UWorld* World = PC ? PC->GetWorld() : nullptr;
		ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		if (!PC || !World || !GM)
		{
			if (S->bQuit) { FPlatformMisc::RequestExit(false); }
			return false;
		}
		if (S->WaitFrames > 0) { --S->WaitFrames; return true; }

		// Step 0: Open real GAME SETTINGS, check POOL & COURT rows, select 25 M, verify COURT locked to Club.
		if (S->Step == 0)
		{
			GM->SetCourtSize(EUwhCourtSize::Standard, /*bSaveChoice=*/true, /*bForceImmediate=*/true);
			GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
			PC->OpenMenu();
			PC->ChooseMenuItem(SnorkelerMenuAction_OpenSettings);
			S->Check(PC->GetMenuState().Page == ESnorkelerMenuPage::Settings, TEXT("opened GAME SETTINGS page"));

			bool bFoundPool = false;
			for (const FSnorkelerMenuItem& Item : PC->GetMenuState().Items)
			{
				if (Item.Action == SnorkelerMenuAction_Pool)
				{
					bFoundPool = true;
					S->Check(Item.HalfSize.Y * 2.0 >= 43.0, TEXT("POOL row touch target >= 44 pt"));
					break;
				}
			}
			S->Check(bFoundPool, TEXT("POOL item present on GAME SETTINGS"));

			PC->ChooseMenuItem(SnorkelerMenuAction_Pool);
			S->Check(GM->GetPendingPoolSize() == EUwhPoolSize::Pool25m, TEXT("POOL menu press selected 25 M"));
			S->Check(GM->GetPendingCourtSize() == EUwhCourtSize::Club, TEXT("25 M pool locked COURT to CLUB"));

			PC->ChooseMenuItem(SnorkelerMenuAction_Court);
			S->Check(GM->GetPendingCourtSize() == EUwhCourtSize::Club, TEXT("COURT press in 25 M pool cannot select Standard"));

			// Console "Court standard" in 25 m pool must refuse AND preserve saved Standard preference.
			GM->Court(TEXT("standard"));
			S->Check(GM->GetCourtSize() == EUwhCourtSize::Club, TEXT("console Court standard refused in 25 M pool"));
			S->Check(ASnorkelerGameMode::LoadSavedCourtSize() == EUwhCourtSize::Standard, TEXT("saved Standard court preference untouched in 25 M pool"));

			S->Shot(TEXT("settings_25m"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 1: Verify DefaultWallY = 1375 & bot gap in 1v1, 6v6, and 3v3 in the 25 m pool.
		if (S->Step == 1)
		{
			PC->CloseMenu();
			GM->StartSetup(EUwhGameSetup::OneVOne);
			CheckRestartLineupY(World, GM, PC, TEXT("25m 1v1"));
			GM->StartSetup(EUwhGameSetup::SixVSix);
			CheckRestartLineupY(World, GM, PC, TEXT("25m 6v6"));
			GM->StartSetup(EUwhGameSetup::ThreeVThree);
			CheckRestartLineupY(World, GM, PC, TEXT("25m 3v3"));
			GM->OnBuzzer();
			S->WaitFrames = 8;
			++S->Step;
			return true;
		}

		// Step 2: Verify WaterBounds, 6 lanes, floor & walls collision, sub boxes, puck wall clamp.
		if (S->Step == 2)
		{
			AOlympicPoolActor* Pool = FindPool(World);
			const UwhCourt::Box3& PG = GM->GetCourtGeometry().pool;
			const UwhCourt::CourtGeometry& CG = GM->GetCourtGeometry();
			S->Check(GM->GetPoolSize() == EUwhPoolSize::Pool25m, TEXT("active pool is 25 M after Start3v3"));
			S->Check(GM->GetCourtSize() == EUwhCourtSize::Club, TEXT("active court is Club in 25 M pool"));
			S->Check(Pool != nullptr, TEXT("OlympicPoolActor present"));
			if (Pool)
			{
				const FBox WB = Pool->GetWaterBounds();
				S->Check(FMath::IsNearlyEqual(WB.Min.X, 1250.0, 2.0) && FMath::IsNearlyEqual(WB.Max.X, 3750.0, 2.0),
					TEXT("25 M WaterBounds X == 1250..3750"));
				S->Check(FMath::IsNearlyEqual(WB.Min.Y, 590.0, 2.0) && FMath::IsNearlyEqual(WB.Max.Y, 2190.0, 2.0),
					TEXT("25 M WaterBounds Y == 590..2190"));
				S->Check(FMath::IsNearlyEqual(WB.Min.Z, -300.0, 2.0) && FMath::IsNearlyEqual(WB.Max.Z, -10.0, 2.0),
					TEXT("25 M WaterBounds Z == -300..-10"));
				S->Check(Pool->LaneCount == 6 && FMath::IsNearlyEqual(Pool->LaneSideMargin, 50.f, 1.f),
					TEXT("25 M pool has 6 lanes of 2.5 m + 0.5 m margins"));
				const float PoolY0 = static_cast<float>(Pool->GetActorLocation().Y);
				S->Check(FMath::IsNearlyEqual(PoolY0 + Pool->GetLaneCentreY(0), 765.f, 1.f) && FMath::IsNearlyEqual(PoolY0 + Pool->GetLaneCentreY(5), 2015.f, 1.f),
					TEXT("25 M lane centres 0 & 5 match 765 & 2015"));
			}

			FCollisionQueryParams QParams(SCENE_QUERY_STAT(PoolSmokeWall), false);
			FHitResult HitW, HitE, HitS, HitN, HitF;
			const bool bW = World->LineTraceSingleByChannel(HitW, FVector(1350, 1250, -150), FVector(1150, 1250, -150), ECC_WorldStatic, QParams);
			const bool bE = World->LineTraceSingleByChannel(HitE, FVector(3650, 1250, -150), FVector(3850, 1250, -150), ECC_WorldStatic, QParams);
			const bool bS = World->LineTraceSingleByChannel(HitS, FVector(2500, 690, -150),  FVector(2500, 490, -150),  ECC_WorldStatic, QParams);
			const bool bN = World->LineTraceSingleByChannel(HitN, FVector(2500, 2090, -150), FVector(2500, 2290, -150), ECC_WorldStatic, QParams);
			const bool bF = World->LineTraceSingleByChannel(HitF, FVector(2500, 1250, -100), FVector(2500, 1250, -360), ECC_WorldStatic, QParams);
			S->Check(bW && FMath::Abs(HitW.ImpactPoint.X - PG.min.x) < 15.0, TEXT("25 M West wall blocks at X=1250"));
			S->Check(bE && FMath::Abs(HitE.ImpactPoint.X - PG.max.x) < 15.0, TEXT("25 M East wall blocks at X=3750"));
			S->Check(bS && FMath::Abs(HitS.ImpactPoint.Y - PG.min.y) < 15.0, TEXT("25 M South wall blocks at Y=590"));
			S->Check(bN && FMath::Abs(HitN.ImpactPoint.Y - PG.max.y) < 15.0, TEXT("25 M North wall blocks at Y=2190"));
			S->Check(bF && FMath::Abs(HitF.ImpactPoint.Z - PG.min.z) < 15.0, TEXT("25 M floor blocks at Z=-300"));

			S->Check(CG.white_sub_box.min.y >= PG.min.y && CG.white_sub_box.max.y <= PG.max.y,
				TEXT("Club sub boxes lie inside 25 M pool water"));

			if (APuckActor* Puck = FindPuck(World))
			{
				Puck->ResetTo(FVector(1270.0, 1250.0, -295.0));
				S->Check(Puck->GetActorLocation().X >= PG.min.x, TEXT("puck stays inside 25 M pool walls"));
			}

			S->SubStep = 0;
			S->SubTicks = 0;
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}

		// Step 3: Real-input climb-out on ALL FOUR walls (West, East, South, North) via PhysSwim!
		if (S->Step == 3)
		{
			ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn());
			USnorkelerMovementComponent* Move = Human ? Cast<USnorkelerMovementComponent>(Human->GetCharacterMovement()) : nullptr;
			const UwhCourt::Box3& PG = GM->GetCourtGeometry().pool;
			struct FSideTest { const TCHAR* Name; FVector Pos; FVector Dir; };
			const FSideTest Sides[4] = {
				{ TEXT("real-input climb-out West wall lands on deck"),  FVector(PG.min.x + 48.0, 1250.0, -22.0), FVector(-1, 0, 0) },
				{ TEXT("real-input climb-out East wall lands on deck"),  FVector(PG.max.x - 48.0, 1250.0, -22.0), FVector( 1, 0, 0) },
				{ TEXT("real-input climb-out South wall lands on deck"), FVector(2500.0, PG.min.y + 48.0, -22.0), FVector( 0,-1, 0) },
				{ TEXT("real-input climb-out North wall lands on deck"), FVector(2500.0, PG.max.y - 48.0, -22.0), FVector( 0, 1, 0) },
			};
			if (!Human || !Move)
			{
				S->Check(false, TEXT("human pawn present for 4-side climb-out"));
				++S->Step;
				return true;
			}
			const FSideTest& T = Sides[S->SubStep];
			if (S->SubTicks == 0)
			{
				Human->SetAutoPilot(false);
				Move->ResetToSurfaceAt(T.Pos);
				Human->SetActorRotation(T.Dir.Rotation());
				PC->SetControlRotation(T.Dir.Rotation());
			}
			Human->AddMovementInput(T.Dir, 1.0f);
			++S->SubTicks;
			const bool bOnDeck = (Move->MovementMode == MOVE_Walking && Human->GetActorLocation().Z > 40.0);
			if (bOnDeck || S->SubTicks >= 45)
			{
				S->Check(bOnDeck, T.Name);
				Move->ResetToSurfaceAt(FVector(2500.0, 1375.0, -65.0));
				++S->SubStep;
				S->SubTicks = 0;
				if (S->SubStep >= 4)
				{
					S->SubStep = 0;
					S->WaitFrames = 3;
					++S->Step;
				}
			}
			return true;
		}

		// Step 4: Score a Club goal in 25 m pool & verify real restart (puck back at centre, all players at walls at buzzer).
		if (S->Step == 4)
		{
			if (S->SubStep == 0)
			{
				if (APuckActor* Puck = FindPuck(World))
				{
					Puck->ResetTo(FVector(3567.25, 1250.0, -295.0));
				}
				S->SubStep = 1;
				S->WaitFrames = 6;
				return true;
			}
			if (S->SubStep == 1)
			{
				S->Check(GM->ScoreWhite >= 1, TEXT("Club East goal counts in 25 M pool"));
				GM->ResetAfterGoal();
				GM->OnBuzzer();
				S->SubStep = 2;
				S->WaitFrames = 4;
				return true;
			}
			APuckActor* Puck = FindPuck(World);
			const UwhCourt::CourtGeometry& CG = GM->GetCourtGeometry();
			const bool bPuckCentre = Puck && FVector::Dist2D(Puck->GetActorLocation(), FVector(CG.centre_spot.x, CG.centre_spot.y, 0.0)) < 25.0;
			S->Check(bPuckCentre, TEXT("post-goal restart puts puck back on centre spot"));

			int32 ActivePlayers = 0;
			int32 AtWall = 0;
			for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
			{
				const ASnorkelerCharacter* C = *It;
				if (!IsValid(C) || C->bReferee || C->bSpectator || !C->IsActivePlayer()) { continue; }
				++ActivePlayers;
				const double TargetX = (C->GetTeam() == EUwhTeam::White) ? CG.white_restart_x : CG.black_restart_x;
				if (FMath::Abs(C->GetActorLocation().X - TargetX) <= 120.0) { ++AtWall; }
			}
			S->Check(ActivePlayers >= 6 && AtWall == ActivePlayers,
				*FString::Printf(TEXT("all %d active players at their restart walls at buzzer (at_wall=%d)"), ActivePlayers, AtWall));

			S->SubStep = 0;
			S->SubTicks = 0;
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}

		// Step 5: Real substitution in the sub box (human swims into box -> benched -> RequestSubReturn -> back in play).
		if (S->Step == 5)
		{
			ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn());
			USnorkelerMovementComponent* Move = Human ? Cast<USnorkelerMovementComponent>(Human->GetCharacterMovement()) : nullptr;
			const FBox WSub = GM->GetSubBox(EUwhTeam::White);
			if (!Human || !Move)
			{
				S->Check(false, TEXT("human present for sub-box test"));
				++S->Step;
				return true;
			}
			if (S->SubStep == 0)
			{
				Human->SetAutoPilot(false);
				Move->ResetToSurfaceAt(FVector(WSub.GetCenter().X, WSub.GetCenter().Y, -65.0));
				S->SubStep = 1;
				S->SubTicks = 0;
				return true;
			}
			if (S->SubStep == 1)
			{
				++S->SubTicks;
				const bool bBenched = (GM->GetHumanBenchState() == EUwhBenchState::SubbedOff);
				if (bBenched || S->SubTicks >= 90)
				{
					S->Check(bBenched, TEXT("human swimming into White sub box gets benched in 25 M pool"));
					GM->RequestSubReturn(Human);
					S->SubStep = 2;
					S->SubTicks = 0;
				}
				return true;
			}
			++S->SubTicks;
			const EUwhBenchState BState = GM->GetHumanBenchState();
			if (BState == EUwhBenchState::FreeToRejoin)
			{
				Human->AddMovementInput(FVector(0, -1, 0), 1.0f);
			}
			const bool bReturned = (BState == EUwhBenchState::None);
			if (bReturned || S->SubTicks >= 400)
			{
				S->Check(bReturned, TEXT("human calls sub return and swims back into play in 25 M pool"));
				S->SubStep = 0;
				S->SubTicks = 0;
				++S->Step;
			}
			return true;
		}

		// Step 6: Real kerb-wall crossover return for BOTH human AND bot in (a) West end gap and (b) 60 cm South gap!
		if (S->Step == 6)
		{
			ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn());
			USnorkelerMovementComponent* HMove = Human ? Cast<USnorkelerMovementComponent>(Human->GetCharacterMovement()) : nullptr;
			const UwhCourt::CourtGeometry& CG = GM->GetCourtGeometry();

			if (S->SubTicks == 0)
			{
				S->TestBot = nullptr;
				for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
				{
					ASnorkelerCharacter* C = *It;
					if (IsValid(C) && C != Human && C->bAiPawn && !C->bReferee && !C->bSpectator && C->IsActivePlayer() && C->GetTeam() == EUwhTeam::White)
					{
						S->TestBot = C;
						break;
					}
				}
				if (APuckActor* Puck = FindPuck(World))
				{
					Puck->ResetTo(FVector(CG.centre_spot.x, CG.centre_spot.y, -295.0));
				}
				if (S->SubStep == 0)
				{
					if (Human && HMove)
					{
						Human->SetAutoPilot(false);
						Human->SetActorLocation(FVector(1328.0, 1340.0, -255.0), false, nullptr, ETeleportType::TeleportPhysics);
						HMove->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
						HMove->Velocity = FVector::ZeroVector;
					}
					if (ASnorkelerCharacter* Bot = S->TestBot.Get())
					{
						Bot->SetActorLocation(FVector(1328.0, 1180.0, -255.0), false, nullptr, ETeleportType::TeleportPhysics);
						if (USnorkelerMovementComponent* BM = Bot->GetSnorkelerMovement())
						{
							BM->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
							BM->Velocity = FVector::ZeroVector;
						}
					}
				}
				else
				{
					if (Human && HMove)
					{
						Human->SetAutoPilot(false);
						Human->SetActorLocation(FVector(2400.0, 630.0, -215.0), false, nullptr, ETeleportType::TeleportPhysics);
						HMove->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
						HMove->Velocity = FVector::ZeroVector;
					}
					if (ASnorkelerCharacter* Bot = S->TestBot.Get())
					{
						Bot->SetActorLocation(FVector(2600.0, 630.0, -215.0), false, nullptr, ETeleportType::TeleportPhysics);
						if (USnorkelerMovementComponent* BM = Bot->GetSnorkelerMovement())
						{
							BM->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
							BM->Velocity = FVector::ZeroVector;
						}
					}
				}
			}

			if (S->SubTicks == 0) { S->SubElapsed = 0.0; }
			S->SubElapsed += static_cast<double>(DeltaTime);
			if (Human && HMove)
			{
				const FVector SwimDir = (S->SubStep == 0) ? FVector(1, 0, 0) : FVector(0, 1, 0);
				const bool bNeedLift = (Human->GetActorLocation().Z < CG.arena.min.z + 95.0);
				HMove->SetAscendHeld(bNeedLift);
				Human->AddMovementInput(SwimDir, 1.0f);
			}
			++S->SubTicks;

			ASnorkelerCharacter* Bot = S->TestBot.Get();
			const bool bHumanIn = Human && ((S->SubStep == 0) ? (Human->GetActorLocation().X > CG.arena.min.x + 10.0) : (Human->GetActorLocation().Y > CG.arena.min.y + 10.0));
			const bool bBotIn = Bot && ((S->SubStep == 0) ? (Bot->GetActorLocation().X > CG.arena.min.x + 10.0) : (Bot->GetActorLocation().Y > CG.arena.min.y + 10.0));

			if ((bHumanIn && bBotIn) || S->SubElapsed >= 4.0)
			{
				if (HMove) { HMove->SetAscendHeld(false); }
				if (S->SubStep == 0)
				{
					S->Check(bHumanIn, TEXT("human swims back into court from West end kerb-wall gap"));
					S->Check(bBotIn, TEXT("bot swims back into court from West end kerb-wall gap"));
					S->SubStep = 1;
					S->SubTicks = 0;
				}
				else
				{
					S->Check(bHumanIn, TEXT("human swims back into court from 60 cm South kerb-wall gap"));
					S->Check(bBotIn, TEXT("bot swims back into court from 60 cm South kerb-wall gap"));
					S->SubStep = 0;
					S->SubTicks = 0;
					++S->Step;
				}
			}
			return true;
		}

		// Step 7: Coach camera, mid-game defer rule, CameraRig belt/brackets verification.
		if (S->Step == 7)
		{
			PC->SetCoachCamera(ECoachCameraMode::Overhead);
			S->Check(PC->GetPawn() != nullptr && PC->GetPawn()->IsA(ACoachCameraPawn::StaticClass()), TEXT("coach camera opens in 25 M pool"));

			PC->OpenMenu();
			PC->ChooseMenuItem(SnorkelerMenuAction_OpenSettings);
			PC->ChooseMenuItem(SnorkelerMenuAction_Pool);
			S->Check(GM->GetPoolSize() == EUwhPoolSize::Pool25m, TEXT("mid-game POOL change did NOT move walls during live match"));
			S->Check(GM->GetPendingPoolSize() == EUwhPoolSize::Pool50m && GM->HasPendingPoolSizeChange(),
				TEXT("mid-game POOL change queued 50 M for next game"));
			PC->ChooseMenuItem(SnorkelerMenuAction_Pool);
			PC->CloseMenu();
			PC->SetCoachCamera(ECoachCameraMode::Off);

			GM->StartSetup(EUwhGameSetup::CameraRig);
			S->WaitFrames = 6;
			++S->Step;
			return true;
		}

		// Step 8: Verify CameraRig position (outside court, inside pool wall) + FreeSwim actor list.
		if (S->Step == 8)
		{
			const UwhCourt::CourtGeometry& CG = GM->GetCourtGeometry();
			ASnorkelerCameraRigPawn* Rig = nullptr;
			for (TActorIterator<ASnorkelerCameraRigPawn> It(World); It; ++It) { Rig = *It; break; }
			S->Check(Rig != nullptr, TEXT("CameraRig spawned in 25 M pool"));
			if (Rig)
			{
				const FVector RL = Rig->GetActorLocation();
				const bool bInGap = (RL.X >= CG.pool.min.x && RL.X <= CG.pool.max.x
					&& RL.Y - 16.0 > CG.pool.min.y
					&& RL.Y + 16.0 < CG.court.min.y - 8.0);
				S->Check(bInGap, *FString::Printf(TEXT("belt camera sphere clears south wall & kerb (Y=%.1f)"), RL.Y));
			}
			GM->StartSetup(EUwhGameSetup::FreeSwim);
			S->WaitFrames = 6;
			++S->Step;
			return true;
		}

		// Step 9: Verify FreeSwim spawn + log every ASnorkelerCharacter in the world (Item #5 diagnostic).
		if (S->Step == 9)
		{
			ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(PC->GetPawn());
			const UwhCourt::Box3& PG = GM->GetCourtGeometry().pool;
			S->Check(Human != nullptr && PG.ContainsXY(Human->GetActorLocation().X, Human->GetActorLocation().Y),
				TEXT("Free Swim spawns inside 25 M pool"));
			DumpFreeSwimActors(World, TEXT("AfterFreeSwim"));

			S->ShotIdx = 0;
			S->bShotPositioned = false;
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}

		// Step 10: Capture ALL 30 requested stills with ACoachCameraPawn::SetFreePose + HUD hidden + settled frames!
		if (S->Step == 10)
		{
			if (!S->bStills)
			{
				PoseCoachCam(PC, FVector(2500.0, 1390.0, 2200.0), FRotator(-89.5f, -90.f, 0.f));
				S->WaitFrames = 60;
				++S->Step;
				return true;
			}

			if (S->ShotIdx >= 30)
			{
				PC->ConsoleCommand(TEXT("snorkeler.HudHide 0"));
				for (TActorIterator<ASnorkelerVenue> VIt(World); VIt; ++VIt) { VIt->SetVenue(EUwhVenue::Outdoor, false); break; }
				PC->SetCoachCamera(ECoachCameraMode::Off);
				GM->SetPoolSize(EUwhPoolSize::Pool25m, /*bSaveChoice=*/false, /*bForceImmediate=*/true);
				GM->StartSetup(EUwhGameSetup::FreeSwim);
				PoseCoachCam(PC, FVector(2500.0, 1390.0, 2200.0), FRotator(-89.5f, -90.f, 0.f));
				S->WaitFrames = 60;
				++S->Step;
				return true;
			}

			auto ShotNameFor = [](int32 Idx) -> FString
			{
				static const TCHAR* VNames[3] = { TEXT("outdoor"), TEXT("indoor"), TEXT("beach") };
				static const TCHAR* ViewNames[6] = {
					TEXT("_deck_corner"), TEXT("_overhead"), TEXT("_underwater_endwall"),
					TEXT("_fpv_wall"), TEXT("_table_signal"), TEXT("_belt_cam")
				};
				if (Idx < 18) { return FString(VNames[Idx / 6]) + ViewNames[Idx % 6]; }
				if (Idx == 18) { return TEXT("closeup_table"); }
				if (Idx == 19) { return TEXT("closeup_signal"); }
				if (Idx == 20) { return TEXT("outer_sw"); }
				if (Idx == 21) { return TEXT("outer_se"); }
				if (Idx == 22) { return TEXT("outer_nw"); }
				if (Idx == 23) { return TEXT("outer_ne"); }
				return FString(TEXT("50m_outdoor")) + ViewNames[Idx - 24];
			};

			if (!S->bShotPositioned)
			{
				PC->ConsoleCommand(TEXT("snorkeler.HudHide 1"));
				static const EUwhVenue Venues[3] = { EUwhVenue::Outdoor, EUwhVenue::Indoor, EUwhVenue::Beach };

				if (S->ShotIdx < 18 && (S->ShotIdx % 6) == 0)
				{
					const int32 VIdx = S->ShotIdx / 6;
					for (TActorIterator<ASnorkelerVenue> VIt(World); VIt; ++VIt) { VIt->SetVenue(Venues[VIdx], false); break; }
					PC->SetCoachCamera(ECoachCameraMode::Off);
					GM->StartSetup(EUwhGameSetup::FreeSwim);
					DumpFreeSwimActors(World, *FString::Printf(TEXT("Venue%d_StartFreeSwim"), VIdx));
				}
				else if (S->ShotIdx == 18)
				{
					for (TActorIterator<ASnorkelerVenue> VIt(World); VIt; ++VIt) { VIt->SetVenue(EUwhVenue::Outdoor, false); break; }
					PC->SetCoachCamera(ECoachCameraMode::Off);
					GM->StartSetup(EUwhGameSetup::FreeSwim);
				}
				else if (S->ShotIdx == 24)
				{
					PC->SetCoachCamera(ECoachCameraMode::Off);
					GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
					GM->StartSetup(EUwhGameSetup::FreeSwim);
				}

				const UwhCourt::CourtGeometry& CG = GM->GetCourtGeometry();
				const UwhCourt::Box3& PG = CG.pool;
				const int32 View = (S->ShotIdx < 18) ? (S->ShotIdx % 6) : ((S->ShotIdx >= 24) ? (S->ShotIdx - 24) : -1);
				const bool bIndoor = (S->ShotIdx >= 6 && S->ShotIdx < 12);

				if (View == 0)
				{
					const FVector Loc(PG.min.x - 480.0, PG.min.y - 460.0, 340.0);
					const FVector Look(PG.Center().x + 150.0, PG.Center().y + 100.0, -30.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else if (View == 1)
				{
					const double Z = bIndoor ? 1010.0 : ((S->ShotIdx >= 24) ? 3800.0 : 2500.0);
					PoseCoachCam(PC, FVector(PG.Center().x, PG.Center().y, Z), FRotator(-89.5f, -90.f, 0.f));
				}
				else if (View == 2)
				{
					PoseCoachCam(PC, FVector(PG.min.x + 1150.0, PG.Center().y, -150.0), FRotator(-3.f, 180.f, 0.f));
				}
				else if (View == 3)
				{
					PC->SetCoachCamera(ECoachCameraMode::Off);
					if (ASnorkelerCharacter* H = Cast<ASnorkelerCharacter>(PC->GetPawn()))
					{
						H->SetFirstPerson(true);
						H->SetActorLocation(FVector(PG.min.x + 120.0, PG.Center().y, -170.0), false, nullptr, ETeleportType::TeleportPhysics);
						H->SetActorRotation(FRotator(0.f, 0.f, 0.f));
						if (USnorkelerMovementComponent* HM = H->GetSnorkelerMovement())
						{
							HM->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
							HM->Velocity = FVector::ZeroVector;
						}
						PC->SetControlRotation(FRotator(-8.f, 0.f, 0.f));
					}
					DumpFreeSwimActors(World, *FString::Printf(TEXT("Shot%d_FpvWall"), S->ShotIdx));
				}
				else if (View == 4)
				{
					const FVector Loc(CG.ref_table_spot.x + 760.0, PG.min.y + 380.0, 250.0);
					const FVector Look(CG.ref_table_spot.x + 180.0, CG.ref_table_spot.y + 80.0, 95.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else if (View == 5)
				{
					PC->SetCoachCamera(ECoachCameraMode::Off);
					GM->StartSetup(EUwhGameSetup::CameraRig);
					GM->OnBuzzer();
				}
				else if (S->ShotIdx == 18)
				{
					const FVector Loc(CG.ref_table_spot.x + 240.0, CG.ref_table_spot.y + 340.0, 170.0);
					const FVector Look(CG.ref_table_spot.x, CG.ref_table_spot.y, 95.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else if (S->ShotIdx == 19)
				{
					const FVector Loc(GM->SignalStationX + 260.0, PG.min.y + 290.0, 165.0);
					const FVector Look(GM->SignalStationX, PG.min.y - 40.0, 45.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else if (S->ShotIdx == 20)
				{
					const FVector Loc(CG.deck_outer.min.x + 180.0, CG.deck_outer.min.y + 180.0, 320.0);
					const FVector Look(PG.min.x, PG.min.y, 0.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else if (S->ShotIdx == 21)
				{
					const FVector Loc(CG.deck_outer.max.x - 180.0, CG.deck_outer.min.y + 180.0, 320.0);
					const FVector Look(PG.max.x, PG.min.y, 0.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else if (S->ShotIdx == 22)
				{
					const FVector Loc(CG.deck_outer.min.x + 180.0, CG.deck_outer.max.y - 180.0, 320.0);
					const FVector Look(PG.min.x, PG.max.y, 0.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else if (S->ShotIdx == 23)
				{
					const FVector Loc(CG.deck_outer.max.x - 180.0, CG.deck_outer.max.y - 180.0, 320.0);
					const FVector Look(PG.max.x, PG.max.y, 0.0);
					PoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}

				S->bShotPositioned = true;
				S->WaitFrames = 12;
				return true;
			}

			S->Shot(ShotNameFor(S->ShotIdx));
			S->bShotPositioned = false;
			++S->ShotIdx;
			S->WaitFrames = 2;
			return true;
		}

		// Step 11: Measure 25 m perf over 120 frames AFTER 60f pause, then restore 50 m & check 50 m lineups.
		if (S->Step == 11)
		{
			S->P25FrameSumMs += static_cast<double>(DeltaTime) * 1000.0;
			S->P25DrawSum += GNumDrawCallsRHI[0];
			++S->P25Samples;
			if (S->P25Samples < 120) { return true; }

			PC->SetCoachCamera(ECoachCameraMode::Off);
			GM->SetPoolSize(EUwhPoolSize::Pool50m, /*bSaveChoice=*/false, /*bForceImmediate=*/true);
			S->Check(GM->GetPoolSize() == EUwhPoolSize::Pool50m, TEXT("switched back to 50 M pool"));
			S->Check(GM->GetCourtSize() == EUwhCourtSize::Standard, TEXT("restored saved Standard court in 50 M pool"));
			if (AOlympicPoolActor* Pool = FindPool(World))
			{
				const FBox WB = Pool->GetWaterBounds();
				S->Check(FMath::IsNearlyEqual(WB.Min.X, 0.0, 2.0) && FMath::IsNearlyEqual(WB.Max.X, 5000.0, 2.0) && Pool->LaneCount == 10,
					TEXT("50 M pool WaterBounds & 10 lanes fully restored"));
			}
			GM->StartSetup(EUwhGameSetup::OneVOne);
			CheckRestartLineupY(World, GM, PC, TEXT("50m 1v1"));
			GM->StartSetup(EUwhGameSetup::ThreeVThree);
			CheckRestartLineupY(World, GM, PC, TEXT("50m 3v3"));
			GM->StartSetup(EUwhGameSetup::SixVSix);
			CheckRestartLineupY(World, GM, PC, TEXT("50m 6v6"));
			GM->StartSetup(EUwhGameSetup::FreeSwim);

			PoseCoachCam(PC, FVector(2500.0, 1390.0, 2200.0), FRotator(-89.5f, -90.f, 0.f));
			S->WaitFrames = 60;
			++S->Step;
			return true;
		}

		// Step 12: Measure 50 m perf over 120 frames AFTER 60f pause & finish.
		if (S->Step == 12)
		{
			S->P50FrameSumMs += static_cast<double>(DeltaTime) * 1000.0;
			S->P50DrawSum += GNumDrawCallsRHI[0];
			++S->P50Samples;
			if (S->P50Samples < 120) { return true; }

			PC->SetCoachCamera(ECoachCameraMode::Off);
			const double P25Ms = S->P25Samples > 0 ? (S->P25FrameSumMs / S->P25Samples) : 0.0;
			const double P25DC = S->P25Samples > 0 ? (static_cast<double>(S->P25DrawSum) / S->P25Samples) : 0.0;
			const double P50Ms = S->P50Samples > 0 ? (S->P50FrameSumMs / S->P50Samples) : 0.0;
			const double P50DC = S->P50Samples > 0 ? (static_cast<double>(S->P50DrawSum) / S->P50Samples) : 0.0;
			UE_LOG(LogSnorkeler, Log, TEXT("[PoolSmoke] PERF (after 60f pause, 120f avg): pool50m(frame_ms=%.2f draw_calls=%.1f) pool25m(frame_ms=%.2f draw_calls=%.1f)"),
				P50Ms, P50DC, P25Ms, P25DC);
			UE_LOG(LogSnorkeler, Log, TEXT("[PoolSmoke] SUMMARY: pass=%d fail=%d"), S->PassCount, S->FailCount);

			if (S->bQuit) { FPlatformMisc::RequestExit(false); }
			return false;
		}
		return false;
	}), 0.f);
#endif
}

void ASnorkelerPlayerController::ScenarioEditorSmokeTest(const FString& Options)
{
#if UE_BUILD_SHIPPING
	(void)Options;
#else
	const bool bQuit = Options.Contains(TEXT("quit"), ESearchCase::IgnoreCase);
	const bool bStills = Options.Contains(TEXT("stills"), ESearchCase::IgnoreCase);
	const bool bKeepSaved = Options.Contains(TEXT("keepsaved"), ESearchCase::IgnoreCase);
	const FString StillPrefix = Options.Contains(TEXT("es31"), ESearchCase::IgnoreCase) ? TEXT("es31_") : TEXT("pc_");

	struct FScenarioSmokeState
	{
		TWeakObjectPtr<ASnorkelerPlayerController> PC;
		bool bQuit = false;
		bool bStills = false;
		bool bKeepSaved = false;
		FString StillPrefix;
		int32 Step = 0;
		int32 WaitFrames = 0;
		int32 PassCount = 0;
		int32 FailCount = 0;
		TArray<FString> CreatedFiles;
		TArray<FString> CreatedSpecFiles;
		TArray<UwhScenario::Swimmer> ExpectedSwimmers;
		double ExpectedPuckU = 0.5;
		double ExpectedPuckV = 0.5;
		bool bExpectedBlack = false;
		FString SavedPlayPath;
		FString SavedBlackPath;
		int32 PreInsetWhiteCount = 0;
		ESnorkelerLanguage OrigLang = ESnorkelerLanguage::English;
		FTSTicker::FDelegateHandle Handle;

		void Check(bool bCond, const FString& Msg)
		{
			if (bCond)
			{
				++PassCount;
				UE_LOG(LogSnorkeler, Log, TEXT("[ScenarioSmoke] PASS: %s"), *Msg);
			}
			else
			{
				++FailCount;
				UE_LOG(LogSnorkeler, Error, TEXT("[ScenarioSmoke] FAIL: %s"), *Msg);
			}
		}

		void Shot(const FString& Name)
		{
			if (!bStills) { return; }
			const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Screenshots"), TEXT("WindowsEditor"), TEXT("ScenarioEditor"));
			IFileManager::Get().MakeDirectory(*Dir, true);
			const FString Path = FPaths::Combine(Dir, StillPrefix + Name + TEXT(".png"));
			FScreenshotRequest::RequestScreenshot(Path, true, false);
		}
	};

	TSharedRef<FScenarioSmokeState> S = MakeShared<FScenarioSmokeState>();
	S->PC = this;
	S->bQuit = bQuit;
	S->bStills = bStills;
	S->bKeepSaved = bKeepSaved;
	S->StillPrefix = StillPrefix;
	S->OrigLang = USnorkelerLocalization::GetLanguage();

	S->Handle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([S](float) -> bool
	{
		ASnorkelerPlayerController* PC = S->PC.Get();
		if (!PC) { return false; }
		if (S->WaitFrames > 0)
		{
			--S->WaitFrames;
			return true;
		}

		UWorld* World = PC->GetWorld();
		FUwhScenarioEditorUI& Ed = PC->GetScenarioEditor();
		const bool bTouchMode = PC->GetTouchState().bEnabled;

		auto PressBtn = [&](int32 BtnId) -> bool
		{
			FVector2D Center;
			if (!Ed.GetButtonCenter(BtnId, Center)) { return false; }
			Ed.HandlePointerDown(PC, Center, bTouchMode, 0);
			Ed.HandlePointerUp(PC, Center, 0);
			return true;
		};

		auto DragCourt = [&](double FromU, double FromV, double ToU, double ToV) -> bool
		{
			FVector2D A, B;
			if (!Ed.ProjectCourtUV(PC, FromU, FromV, A) || !Ed.ProjectCourtUV(PC, ToU, ToV, B)) { return false; }
			Ed.HandlePointerDown(PC, A, bTouchMode, 0);
			Ed.HandlePointerMove(PC, B, 0);
			Ed.HandlePointerUp(PC, B, 0);
			return true;
		};

		auto CheckCourtFits = [&](const FString& Label)
		{
			const FBox2D Free = Ed.GetFreeCourtRect();
			bool bAllInside = Free.bIsValid;
			const double Pts[6][2] = { {0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}, {0.0, 0.5}, {1.0, 0.5} };
			for (int32 i = 0; i < 6; ++i)
			{
				FVector2D P;
				if (!Ed.ProjectCourtUV(PC, Pts[i][0], Pts[i][1], P) || !Free.IsInside(P))
				{
					bAllInside = false;
					UE_LOG(LogSnorkeler, Warning, TEXT("[ScenarioSmoke] court pt (%.1f,%.1f) -> (%.1f,%.1f) outside free (%.1f,%.1f)-(%.1f,%.1f)"),
						Pts[i][0], Pts[i][1], P.X, P.Y, Free.Min.X, Free.Min.Y, Free.Max.X, Free.Max.Y);
				}
			}
			S->Check(bAllInside, Label);
		};

		switch (S->Step)
		{
		case 0:
		{
			Ed.OpenNew(PC);
			S->Check(Ed.IsOpen(), TEXT("editor opened blank"));
			S->Check(Ed.Model().GetState().swimmers.empty(), TEXT("blank editor has 0 swimmers"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 1:
		{
			S->Shot(TEXT("empty_court"));
			S->Check(Ed.GetLastMinButtonHeightPt() >= 44.f - 0.1f,
				FString::Printf(TEXT("editor min button height %.1f pt >= 44 pt"), Ed.GetLastMinButtonHeightPt()));
			CheckCourtFits(TEXT("whole court + both goals fit inside free area (blank)"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 2:
		{
			// Build 3 v 2 through REAL top-bar buttons (HandlePointerDown/Up at button centers).
			const bool bAdded = PressBtn(UwhEditorBtn::AddWhite) && PressBtn(UwhEditorBtn::AddWhite)
				&& PressBtn(UwhEditorBtn::AddWhite) && PressBtn(UwhEditorBtn::AddBlack)
				&& PressBtn(UwhEditorBtn::AddBlack);
			S->Check(bAdded && Ed.Model().CountTeam(false) == 3 && Ed.Model().CountTeam(true) == 2,
				TEXT("added 3 v 2 via real AddWhite/AddBlack button presses"));

			// Drag one White swimmer near own goal (u=0.06, v=0.50) and one Black swimmer near target goal (u=0.94, v=0.50).
			const auto StBefore = Ed.Model().GetState();
			const UwhScenario::Swimmer SwW0 = StBefore.swimmers[0];
			const UwhScenario::Swimmer SwB0 = StBefore.swimmers[3];
			S->Check(DragCourt(SwW0.u, SwW0.v, 0.06, 0.50), TEXT("dragged White swimmer to own goal via HandlePointerDown/Move/Up"));
			S->Check(DragCourt(SwB0.u, SwB0.v, 0.94, 0.50), TEXT("dragged Black swimmer to target goal via HandlePointerDown/Move/Up"));
			const UwhScenario::Swimmer* W0Now = Ed.Model().FindSwimmer(SwW0.id);
			const UwhScenario::Swimmer* B0Now = Ed.Model().FindSwimmer(SwB0.id);
			S->Check(W0Now && W0Now->u < 0.12 && B0Now && B0Now->u > 0.88,
				FString::Printf(TEXT("goal swimmers placed near both goals (W u=%.2f, B u=%.2f)"),
					W0Now ? W0Now->u : -1.0, B0Now ? B0Now->u : -1.0));

			// Second-finger test: finger 0 grabs W1, finger 1 tries to steal/move/lift, verify finger 0 keeps ownership!
			const UwhScenario::Swimmer SwW1 = Ed.Model().GetState().swimmers[1];
			FVector2D W1Screen, BogusScreen, TargetScreen;
			Ed.ProjectCourtUV(PC, SwW1.u, SwW1.v, W1Screen);
			Ed.ProjectCourtUV(PC, 0.80, 0.85, BogusScreen);
			Ed.ProjectCourtUV(PC, 0.28, 0.25, TargetScreen);
			Ed.HandlePointerDown(PC, W1Screen, true, 0);
			Ed.HandlePointerDown(PC, BogusScreen, true, 1);
			Ed.HandlePointerMove(PC, BogusScreen, 1);
			Ed.HandlePointerUp(PC, BogusScreen, 1);
			const UwhScenario::Swimmer* W1Mid = Ed.Model().FindSwimmer(SwW1.id);
			S->Check(Ed.IsDragging() && W1Mid && FMath::Abs(W1Mid->u - SwW1.u) < 0.03,
				TEXT("second finger ignored during active drag (ownership preserved)"));
			Ed.HandlePointerMove(PC, TargetScreen, 0);
			Ed.HandlePointerUp(PC, TargetScreen, 0);
			const UwhScenario::Swimmer* W1After = Ed.Model().FindSwimmer(SwW1.id);
			S->Check(!Ed.IsDragging() && W1After && FMath::Abs(W1After->u - 0.28) < 0.05,
				TEXT("owning finger 0 moved and released swimmer cleanly"));

			// Wait 1 frame so HUD Draw() rebuilds the top bar with UNDO enabled before pressing UNDO.
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 3:
		{
			// Real UNDO button press + re-drag.
			const UwhScenario::Swimmer SwW1 = Ed.Model().GetState().swimmers[1];
			const double PreUndoU = SwW1.u;
			S->Check(PressBtn(UwhEditorBtn::Undo), TEXT("pressed UNDO button at screen position"));
			const UwhScenario::Swimmer* W1Undone = Ed.Model().FindSwimmer(SwW1.id);
			S->Check(W1Undone && FMath::Abs(W1Undone->u - PreUndoU) > 0.02, TEXT("UNDO reverted pointer drag"));
			DragCourt(W1Undone->u, W1Undone->v, 0.36, 0.25);

			// Key blocking test: C/F/P/1/Tab must NOT open menu or change camera; M opens unsaved dialog (acts like BACK).
			FInputKeyEventArgs KeyArgs;
			KeyArgs.Event = IE_Pressed;
			for (const FKey& K : { EKeys::C, EKeys::F, EKeys::P, EKeys::One, EKeys::Tab, EKeys::MouseWheelAxis })
			{
				KeyArgs.Key = K;
				PC->InputKey(KeyArgs);
			}
			S->Check(!PC->MenuState.bOpen && Ed.IsOpen(), TEXT("editor consumed C/F/P/1/Tab/Wheel without opening menu"));
			KeyArgs.Key = EKeys::M;
			PC->InputKey(KeyArgs);
			S->Check(!PC->MenuState.bOpen && Ed.IsUnsavedDialogOpen(), TEXT("M acted like BACK (opened unsaved confirm, not menu)"));
			KeyArgs.Key = EKeys::Escape;
			PC->InputKey(KeyArgs);
			S->Check(!Ed.IsUnsavedDialogOpen() && Ed.IsOpen(), TEXT("Escape dismissed unsaved confirm"));

			// Deselect swimmer for clean 3v2 + goals still.
			FVector2D EmptyPt;
			Ed.ProjectCourtUV(PC, 0.50, 0.10, EmptyPt);
			Ed.HandlePointerDown(PC, EmptyPt, bTouchMode, 0);
			Ed.HandlePointerUp(PC, EmptyPt, 0);
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 4:
		{
			S->Shot(TEXT("drag_3v2_goals"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 5:
		{
			// Select White swimmer near own goal by clicking its projected screen position -> opens 2-row swimmer panel.
			const UwhScenario::Swimmer SwW0 = Ed.Model().GetState().swimmers[0];
			FVector2D W0Pt;
			Ed.ProjectCourtUV(PC, SwW0.u, SwW0.v, W0Pt);
			Ed.HandlePointerDown(PC, W0Pt, bTouchMode, 0);
			Ed.HandlePointerUp(PC, W0Pt, 0);
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 6:
		{
			// Assign puck + CarryToGoal via real swimmer panel buttons.
			S->Check(PressBtn(UwhEditorBtn::SwimmerPuck) && PressBtn(UwhEditorBtn::JobCarry),
				TEXT("assigned puck & CARRY job via real swimmer panel buttons"));
			CheckCourtFits(TEXT("whole court + both goals still fit with 2-row swimmer panel open"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 7:
		{
			S->Shot(TEXT("swimmer_panel"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 8:
		{
			if (S->bStills && S->StillPrefix == TEXT("pc_"))
			{
				USnorkelerLocalization::SetLanguage(ESnorkelerLanguage::German);
			}
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 9:
		{
			if (S->bStills && S->StillPrefix == TEXT("pc_"))
			{
				S->Shot(TEXT("editor_de"));
			}
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 10:
		{
			if (S->bStills && S->StillPrefix == TEXT("pc_"))
			{
				USnorkelerLocalization::SetLanguage(ESnorkelerLanguage::Japanese);
			}
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 11:
		{
			if (S->bStills && S->StillPrefix == TEXT("pc_"))
			{
				S->Shot(TEXT("editor_ja"));
			}
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 12:
		{
			USnorkelerLocalization::SetLanguage(S->OrigLang);
			// Open save dialog via real SAVE button press.
			S->Check(PressBtn(UwhEditorBtn::Save) && Ed.IsSaveDialogOpen(), TEXT("opened save dialog via real SAVE button"));
			Ed.SetTypingNameForTest(TEXT("smoke-editor-test"));
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 13:
		{
			S->Shot(TEXT("save_dialog"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 14:
		{
			// Confirm save via real SAVE confirm button, and export run spec via real EXPORT button.
			S->Check(PressBtn(UwhEditorBtn::SaveConfirm) && !Ed.IsSaveDialogOpen(),
				TEXT("saved scenario via real SaveConfirm button"));
			S->SavedPlayPath = FPaths::Combine(FUwhScenarioEditorUI::GetOwnPlaybookDir(), TEXT("smoke-editor-test.json"));
			if (IFileManager::Get().FileExists(*S->SavedPlayPath))
			{
				S->CreatedFiles.Add(TEXT("smoke-editor-test.json"));
			}
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 15:
		{
			S->Check(PressBtn(UwhEditorBtn::ExportSpec), TEXT("pressed real EXPORT button"));
			const FString ExpSpec = FPaths::Combine(FUwhScenarioEditorUI::GetRunSpecDir(), TEXT("smoke-editor-test-spec.json"));
			S->Check(IFileManager::Get().FileExists(*ExpSpec), TEXT("EXPORT created Saved/Playbook/specs/smoke-editor-test-spec.json"));
			if (IFileManager::Get().FileExists(*ExpSpec))
			{
				S->CreatedSpecFiles.Add(TEXT("smoke-editor-test-spec.json"));
			}

			// Simulated 124 px left safe-zone inset test (#3)!
			int32 FullX = 1280, FullY = 720;
			PC->GetViewportSize(FullX, FullY);
			const float DebugRatio = FMath::Clamp(1.f - (2.f * 124.f) / FMath::Max(400.f, static_cast<float>(FullX)), 0.70f, 0.99f);
			PC->ConsoleCommand(FString::Printf(TEXT("r.DebugSafeZone.TitleRatio %.4f"), DebugRatio));
			S->PreInsetWhiteCount = Ed.Model().CountTeam(false);
			S->WaitFrames = 4;
			++S->Step;
			return true;
		}
		case 16:
		{
			S->Shot(TEXT("phone_inset"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 17:
		{
			FVector2D AddWCenter;
			const bool bGotBtn = Ed.GetButtonCenter(UwhEditorBtn::AddWhite, AddWCenter);
			S->Check(bGotBtn && AddWCenter.X > 124.f,
				FString::Printf(TEXT("under 124px inset AddWhite center X=%.1f > 124"), AddWCenter.X));
			S->Check(PressBtn(UwhEditorBtn::AddWhite) && Ed.Model().CountTeam(false) == S->PreInsetWhiteCount + 1,
				TEXT("pressed real AddWhite viewport position under 124px inset"));
			S->Check(PressBtn(UwhEditorBtn::Undo) && Ed.Model().CountTeam(false) == S->PreInsetWhiteCount,
				TEXT("pressed real UNDO viewport position under 124px inset"));
			PC->ConsoleCommand(TEXT("r.DebugSafeZone.TitleRatio 1.0"));
			// Deselect swimmer so scenario settings row (ATTACK) is visible.
			FVector2D EmptyPt;
			Ed.ProjectCourtUV(PC, 0.50, 0.10, EmptyPt);
			Ed.HandlePointerDown(PC, EmptyPt, bTouchMode, 0);
			Ed.HandlePointerUp(PC, EmptyPt, 0);
			S->WaitFrames = 4;
			++S->Step;
			return true;
		}
		case 18:
		{
			// Toggle Black attacking via real ATTACK button!
			S->Check(PressBtn(UwhEditorBtn::AttackTeam) && Ed.Model().GetState().attacking_black,
				TEXT("toggled Black attacking via real ATTACK button"));
			FString BlackPath, BlackErr;
			const bool bSavedBlk = Ed.SaveCurrentWithName(TEXT("smoke-black-play"), BlackPath, BlackErr);
			S->Check(bSavedBlk, FString::Printf(TEXT("saved Black-attacking play (%s)"), bSavedBlk ? *BlackPath : *BlackErr));
			if (bSavedBlk)
			{
				S->SavedBlackPath = BlackPath;
				S->CreatedFiles.Add(FPaths::GetCleanFilename(BlackPath));
				FString BlkJson;
				FFileHelper::LoadFileToString(BlkJson, *BlackPath);
				S->Check(BlkJson.Contains(TEXT("\"team\": \"black\"")) && !BlkJson.Contains(TEXT("attacking_team")),
					TEXT("saved Black play uses existing 'team' field and has no invented 'attacking_team'"));
			}
			// Snapshot expected layout for 5 cm by-name comparison.
			const auto& St = Ed.Model().GetState();
			S->ExpectedSwimmers.Reset();
			for (const auto& Sw : St.swimmers) { S->ExpectedSwimmers.Add(Sw); }
			S->ExpectedPuckU = St.puck_u;
			S->ExpectedPuckV = St.puck_v;
			S->bExpectedBlack = St.attacking_black;
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 19:
		{
			S->Shot(TEXT("black_editor"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 20:
		{
			// Launch TRY IT via real TRY IT button!
			S->Check(PressBtn(UwhEditorBtn::TryIt) && !Ed.IsOpen(), TEXT("launched Black-attacking TRY IT via real TRY IT button"));

			// By-name 5 cm world comparison (#8)!
			const EUwhTeam AtkTeam = S->bExpectedBlack ? EUwhTeam::Black : EUwhTeam::White;
			const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			const FBox Court = GM ? GM->GetCourtBox() : FBox(FVector(1250.0, 500.0, -300.0), FVector(3750.0, 2000.0, -10.0));
			const FUwhPlayFrame Frame = FUwhPlayFrame::For(AtkTeam, Court);

			double MaxSwimmerErrCm = 0.0;
			int32 MatchedSwimmers = 0;
			for (const UwhScenario::Swimmer& Sw : S->ExpectedSwimmers)
			{
				const FVector ExpWorld = Frame.ToWorld(Sw.u, Sw.v, UwhScenario::kFloorZ);
				const EUwhTeam SwTeam = (Sw.is_opponent != S->bExpectedBlack) ? EUwhTeam::Black : EUwhTeam::White;
				const FString ExpPosName(UTF8_TO_TCHAR(Sw.pos.c_str()));
				double FoundErr = -1.0;
				for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
				{
					ASnorkelerCharacter* Ch = *It;
					if (!Ch || Ch->bSpectator || Ch->bReferee || Ch->GetTeam() != SwTeam) { continue; }
					const ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(Ch->GetController());
					const FString PosName = AI ? UwhPositionName(AI->GetAssignedPosition()) : FString();
					if (PosName.Equals(ExpPosName, ESearchCase::IgnoreCase))
					{
						FoundErr = FVector::Dist2D(Ch->GetActorLocation(), ExpWorld);
						break;
					}
				}
				if (FoundErr >= 0.0)
				{
					++MatchedSwimmers;
					MaxSwimmerErrCm = FMath::Max(MaxSwimmerErrCm, FoundErr);
				}
				else
				{
					UE_LOG(LogSnorkeler, Error, TEXT("[ScenarioSmoke] missing swimmer %s (%s)"),
						*ExpPosName, SwTeam == EUwhTeam::Black ? TEXT("Black") : TEXT("White"));
				}
			}

			double PuckErrCm = 1e9;
			const FVector ExpPuck = Frame.ToWorld(S->ExpectedPuckU, S->ExpectedPuckV, UwhScenario::kFloorZ);
			for (TActorIterator<APuckActor> It(World); It; ++It)
			{
				PuckErrCm = FMath::Min(PuckErrCm, FVector::Dist2D(It->GetActorLocation(), ExpPuck));
			}

			UE_LOG(LogSnorkeler, Log, TEXT("[ScenarioSmoke] by_name_start_pos: matched=%d/%d max_swimmer_err_cm=%.2f puck_err_cm=%.2f"),
				MatchedSwimmers, S->ExpectedSwimmers.Num(), MaxSwimmerErrCm, PuckErrCm);
			S->Check(MatchedSwimmers == S->ExpectedSwimmers.Num() && MaxSwimmerErrCm <= 5.0,
				FString::Printf(TEXT("every swimmer matched by name within 5 cm (matched=%d/%d max_err=%.2f cm)"),
					MatchedSwimmers, S->ExpectedSwimmers.Num(), MaxSwimmerErrCm));
			S->Check(PuckErrCm <= 5.0,
				FString::Printf(TEXT("puck start position within 5 cm (err=%.2f cm)"), PuckErrCm));

			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 21:
		{
			S->Shot(TEXT("black_tryit"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 22:
		{
			// Start saved Black-attacking play directly from PLAYBOOK (#2)!
			PC->LeaveCoachMode();
			PC->OpenCoachPlaybookMenu();
			int32 BlackIdx = INDEX_NONE;
			for (int32 i = 0; i < PC->CoachPlays.Num(); ++i)
			{
				if (PC->CoachPlays[i].bIsOwn && PC->CoachPlays[i].File.Equals(TEXT("smoke-black-play"), ESearchCase::IgnoreCase))
				{
					BlackIdx = i;
					break;
				}
			}
			S->Check(BlackIdx != INDEX_NONE && PC->StartCoachPlay(BlackIdx),
				TEXT("started saved Black-attacking play from PLAYBOOK"));
			UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World);
			S->Check(Book && Book->HasPlay(EUwhTeam::Black) && PC->ActiveCoachPlayTeam == EUwhTeam::Black,
				TEXT("PLAYBOOK launched Black-attacking play as Black (not White)"));

			// Unsaved draft preserved across TRY IT -> MENU -> END GAME (#4)!
			Ed.OpenNew(PC);
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 23:
		{
			PressBtn(UwhEditorBtn::AddWhite);
			PressBtn(UwhEditorBtn::AddBlack);
			S->Check(Ed.HasUnsavedDraft() && Ed.Model().GetState().swimmers.size() == 2, TEXT("created 2-swimmer unsaved draft"));
			PressBtn(UwhEditorBtn::TryIt);
			PC->OpenMenu();
			PC->EndGameNow();
			PC->OpenCoachPlaybookMenu();
			S->Check(Ed.HasUnsavedDraft(), TEXT("unsaved draft survived TRY IT -> MENU -> END GAME"));
			bool bHasContinueBtn = false;
			for (const FSnorkelerMenuItem& It : PC->MenuState.Items)
			{
				if (It.Action == SnorkelerMenuAction_ContinueDraft) { bHasContinueBtn = true; break; }
			}
			S->Check(bHasContinueBtn, TEXT("PLAYBOOK offers CONTINUE DRAFT button after END GAME"));
			PC->ChooseMenuItem(SnorkelerMenuAction_ContinueDraft);
			S->Check(Ed.IsOpen() && Ed.Model().GetState().swimmers.size() == 2,
				TEXT("CONTINUE DRAFT restored exact 2-swimmer unsaved layout"));

			// 12 own plays on 2+ pages (#7) with distinct names!
			FString SampleJson;
			FFileHelper::LoadFileToString(SampleJson, *S->SavedPlayPath);
			for (int32 i = 1; i <= 12; ++i)
			{
				const FString FName = FString::Printf(TEXT("smoke-page-%02d.json"), i);
				const FString PageJson = SampleJson.Replace(TEXT("smoke-editor-test"), *FString::Printf(TEXT("smoke-page-%02d"), i));
				FString OutP, OutE;
				if (FUwhScenarioEditorUI::WriteOwnFileAtomic(FName, PageJson, OutP, OutE))
				{
					S->CreatedFiles.Add(FName);
				}
			}
			Ed.Close(PC);
			PC->CoachMenuPage = 0;
			PC->OpenCoachPlaybookMenu();
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 24:
		{
			S->Shot(TEXT("playbook_12_p1"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 25:
		{
			bool bHasNext = false;
			for (const FSnorkelerMenuItem& It : PC->MenuState.Items)
			{
				if (It.Action == SnorkelerMenuAction_CoachPageNext) { bHasNext = true; break; }
			}
			S->Check(bHasNext, TEXT("PLAYBOOK with 12 own plays shows active NEXT page button"));
			PC->ChooseMenuItem(SnorkelerMenuAction_CoachPageNext);
			S->WaitFrames = 3;
			++S->Step;
			return true;
		}
		case 26:
		{
			S->Shot(TEXT("playbook_12_p2"));
			S->WaitFrames = 2;
			++S->Step;
			return true;
		}
		case 27:
		{
			// Step through remaining pages and verify shipped wall-swing is reachable!
			bool bFoundShipped = false;
			for (int32 PageGuard = 0; PageGuard < 8; ++PageGuard)
			{
				for (const FSnorkelerMenuItem& It : PC->MenuState.Items)
				{
					if (It.Action >= SnorkelerMenuAction_PlayFirst && It.Action <= SnorkelerMenuAction_PlayLast)
					{
						const int32 Idx = It.Action - SnorkelerMenuAction_PlayFirst;
						if (PC->CoachPlays.IsValidIndex(Idx) && !PC->CoachPlays[Idx].bIsOwn)
						{
							bFoundShipped = true;
							break;
						}
					}
				}
				if (bFoundShipped) { break; }
				bool bCanNext = false;
				for (const FSnorkelerMenuItem& It : PC->MenuState.Items)
				{
					if (It.Action == SnorkelerMenuAction_CoachPageNext) { bCanNext = true; break; }
				}
				if (!bCanNext) { break; }
				PC->ChooseMenuItem(SnorkelerMenuAction_CoachPageNext);
			}
			S->Check(bFoundShipped, TEXT("shipped plays remain reachable via PLAYBOOK paging with 12+ own plays"));

			// Edit a copy of shipped play wall-swing.json and verify shipped file untouched + later phases kept.
			const FString ShippedPath = FPaths::Combine(FUwhScenarioEditorUI::GetShippedPlaybookDir(), TEXT("wall-swing.json"));
			FString ShippedBefore;
			FFileHelper::LoadFileToString(ShippedBefore, *ShippedPath);
			FString OpenErr;
			const bool bOpenedShipped = Ed.OpenExisting(PC, ShippedPath, true, TEXT("wall-swing.json"), OpenErr);
			S->Check(bOpenedShipped, FString::Printf(TEXT("opened shipped wall-swing.json (%s)"), *OpenErr));
			S->Check(Ed.Model().HasLaterPhases(), TEXT("wall-swing.json flagged as having later phases"));

			FString CopyPath, CopyErr;
			const bool bSavedCopy = Ed.SaveCurrentWithName(TEXT("smoke-wall-swing-copy"), CopyPath, CopyErr);
			S->Check(bSavedCopy, FString::Printf(TEXT("saved copy of shipped play (%s)"), bSavedCopy ? *CopyPath : *CopyErr));
			if (bSavedCopy)
			{
				S->CreatedFiles.Add(FPaths::GetCleanFilename(CopyPath));
			}

			FString ShippedAfter;
			FFileHelper::LoadFileToString(ShippedAfter, *ShippedPath);
			S->Check(ShippedBefore == ShippedAfter, TEXT("shipped Content/Playbook/wall-swing.json was never modified"));

			// Clean up ONLY our own smoke-test files (unless keepsaved was requested for headless 3-seed test).
			if (!S->bKeepSaved)
			{
				for (const FString& FName : S->CreatedFiles)
				{
					FString DelErr;
					const bool bDel = FUwhScenarioEditorUI::DeleteOwnPlayFile(FName, DelErr);
					S->Check(bDel, FString::Printf(TEXT("deleted own smoke file %s"), *FName));
				}
				for (const FString& FName : S->CreatedSpecFiles)
				{
					FString DelErr;
					const bool bDel = FUwhScenarioEditorUI::DeleteRunSpecFile(FName, DelErr);
					S->Check(bDel, FString::Printf(TEXT("deleted own smoke spec %s"), *FName));
				}
			}

			Ed.Close(PC);
			UE_LOG(LogSnorkeler, Log, TEXT("[ScenarioSmoke] SUMMARY: pass=%d fail=%d"), S->PassCount, S->FailCount);
			if (S->bQuit)
			{
				UKismetSystemLibrary::QuitGame(World, PC, EQuitPreference::Quit, true);
			}
			return false;
		}
		default:
			return false;
		}
	}), 0.0f);
	UE_LOG(LogSnorkeler, Log, TEXT("[ScenarioSmoke] started"));
#endif
}

void ASnorkelerPlayerController::UpdateCoachLayout(int32 SizeX, int32 SizeY)
{
	const float PointPx = GetPointScale(SizeX, SizeY);
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	ResetMenuPage(PointPx);

	FString Note = CoachMenuError;
	if (Note.IsEmpty() && OwnPlayCount >= UwhScenario::kMaxOwnPlays)
	{
		Note = USnorkelerLocalization::Format(ESnorkelerText::EditorOwnLimitReached,
			{ FStringFormatArg(UwhScenario::kMaxOwnPlays) });
	}
	const float CursorY = AddMenuHeader(SnkText(ESnorkelerText::CoachPageTitle), Note, SizeX, SizeY) + 8.f * PointPx;

	// Top-right CONTINUE DRAFT (if unsaved), NEW SCENARIO, and REPLAYS chips (44 pt tall, inside safe area).
	{
		const float HeaderMidY = Safe.Top + 26.f * PointPx;
		const float ChipH = 44.f * PointPx;
		const float ChipGap = 8.f * PointPx;
		const float RepW = FMath::Clamp(124.f * PointPx, 104.f * PointPx, 150.f * PointPx);
		const float NewW = FMath::Clamp(196.f * PointPx, 160.f * PointPx, 224.f * PointPx);
		float RightCursor = static_cast<float>(SizeX) - Safe.Right;

		FSnorkelerMenuItem RepChip;
		RepChip.Style = ESnorkelerMenuItemStyle::Row;
		RepChip.Label = SnkText(ESnorkelerText::CoachReplays);
		RepChip.Action = SnorkelerMenuAction_OpenReplays;
		RepChip.HalfSize = FVector2D(RepW * 0.5f, ChipH * 0.5f);
		RepChip.Centre = FVector2D(RightCursor - RepW * 0.5f, HeaderMidY);
		MenuState.Items.Add(RepChip);
		RightCursor -= RepW + ChipGap;

		FSnorkelerMenuItem NewChip;
		NewChip.Style = ScenarioEditor.HasUnsavedDraft() ? ESnorkelerMenuItemStyle::Row : ESnorkelerMenuItemStyle::Primary;
		NewChip.Label = SnkText(ESnorkelerText::CoachNewScenario);
		NewChip.Action = SnorkelerMenuAction_NewScenario;
		NewChip.HalfSize = FVector2D(NewW * 0.5f, ChipH * 0.5f);
		NewChip.Centre = FVector2D(RightCursor - NewW * 0.5f, HeaderMidY);
		MenuState.Items.Add(NewChip);
		RightCursor -= NewW + ChipGap;

		if (ScenarioEditor.HasUnsavedDraft())
		{
			const float DraftW = FMath::Clamp(188.f * PointPx, 150.f * PointPx, 212.f * PointPx);
			FSnorkelerMenuItem DraftChip;
			DraftChip.Style = ESnorkelerMenuItemStyle::Primary;
			DraftChip.Label = SnkText(ESnorkelerText::EditorContinueDraft);
			DraftChip.Action = SnorkelerMenuAction_ContinueDraft;
			DraftChip.HalfSize = FVector2D(DraftW * 0.5f, ChipH * 0.5f);
			DraftChip.Centre = FVector2D(RightCursor - DraftW * 0.5f, HeaderMidY);
			MenuState.Items.Add(DraftChip);
		}
	}

	const float AreaLeft = Safe.Left;
	const float AreaRight = static_cast<float>(SizeX) - Safe.Right;
	const float AreaBottom = static_cast<float>(SizeY) - Safe.Bottom;
	const float AreaWidth = AreaRight - AreaLeft;
	const float Gap = 8.f * PointPx;
	const float RowH = FMath::Max(48.f * PointPx, 44.f * PointPx);
	const float EditW = FMath::Clamp(92.f * PointPx, 78.f * PointPx, 118.f * PointPx);
	const float DelW = FMath::Clamp(104.f * PointPx, 86.f * PointPx, 132.f * PointPx);

	const int32 MaxRowsNoPager = FMath::Max(1, FMath::FloorToInt((AreaBottom - CursorY + Gap) / (RowH + Gap)));
	const bool bNeedPager = (CoachPlays.Num() > MaxRowsNoPager);
	const float PagerH = 44.f * PointPx;
	const float ListBottom = bNeedPager ? (AreaBottom - PagerH - Gap) : AreaBottom;
	const int32 RowsPerPage = FMath::Max(1, FMath::FloorToInt((ListBottom - CursorY + Gap) / (RowH + Gap)));
	const int32 TotalPages = FMath::Max(1, (CoachPlays.Num() + RowsPerPage - 1) / RowsPerPage);
	CoachMenuPage = FMath::Clamp(CoachMenuPage, 0, TotalPages - 1);
	const int32 StartIdx = CoachMenuPage * RowsPerPage;
	const int32 EndIdx = FMath::Min(CoachPlays.Num(), StartIdx + RowsPerPage);

	const double Now = FPlatformTime::Seconds();
	if (CoachDeleteArmedIndex != INDEX_NONE && Now > CoachDeleteArmedUntil)
	{
		CoachDeleteArmedIndex = INDEX_NONE;
	}

	for (int32 Index = StartIdx; Index < EndIdx; ++Index)
	{
		const int32 RowSlot = Index - StartIdx;
		const FSnorkelerCoachPlayEntry& Entry = CoachPlays[Index];
		const float RowMidY = CursorY + RowH * 0.5f + RowSlot * (RowH + Gap);
		const float RightButtonsW = Entry.bIsOwn ? (EditW + DelW + Gap * 2.f) : (EditW + Gap);
		const float PlayW = FMath::Max(140.f * PointPx, AreaWidth - RightButtonsW);

		FSnorkelerMenuItem PlayItem;
		PlayItem.Style = ESnorkelerMenuItemStyle::Row;
		PlayItem.Label = Entry.bIsOwn
			? FString::Printf(TEXT("[%s] %s"), SnkText(ESnorkelerText::CoachOwnBadge), *Entry.Title)
			: Entry.Title;
		PlayItem.Detail = Entry.Description;
		PlayItem.Action = SnorkelerMenuAction_PlayFirst + Index;
		PlayItem.bCurrent = !ActiveCoachPlayFile.IsEmpty() && Entry.File == ActiveCoachPlayFile;
		PlayItem.Badge = SnkText(ESnorkelerText::MenuPlaying);
		PlayItem.HalfSize = FVector2D(PlayW * 0.5f, RowH * 0.5f);
		PlayItem.Centre = FVector2D(AreaLeft + PlayW * 0.5f, RowMidY);
		MenuState.Items.Add(PlayItem);

		const float EditX = AreaLeft + PlayW + Gap;
		FSnorkelerMenuItem EditBtn;
		EditBtn.Style = ESnorkelerMenuItemStyle::Row;
		EditBtn.Label = SnkText(ESnorkelerText::CoachEdit);
		EditBtn.Action = SnorkelerMenuAction_CoachEditFirst + Index;
		EditBtn.HalfSize = FVector2D(EditW * 0.5f, RowH * 0.5f);
		EditBtn.Centre = FVector2D(EditX + EditW * 0.5f, RowMidY);
		MenuState.Items.Add(EditBtn);

		if (Entry.bIsOwn)
		{
			const bool bArmed = (CoachDeleteArmedIndex == Index && Now <= CoachDeleteArmedUntil);
			FSnorkelerMenuItem DelBtn;
			DelBtn.Style = ESnorkelerMenuItemStyle::Danger;
			DelBtn.Label = SnkText(bArmed ? ESnorkelerText::ReplaysDeleteConfirm : ESnorkelerText::ReplaysDelete);
			DelBtn.Action = SnorkelerMenuAction_CoachDeleteFirst + Index;
			DelBtn.HalfSize = FVector2D(DelW * 0.5f, RowH * 0.5f);
			DelBtn.Centre = FVector2D(EditX + EditW + Gap + DelW * 0.5f, RowMidY);
			MenuState.Items.Add(DelBtn);
		}
	}

	if (bNeedPager)
	{
		const float PagerMidY = AreaBottom - PagerH * 0.5f;
		const float NavW = FMath::Clamp(128.f * PointPx, 100.f * PointPx, 160.f * PointPx);
		const float InfoW = FMath::Max(100.f * PointPx, AreaWidth - NavW * 2.f - Gap * 2.f);

		if (CoachMenuPage > 0)
		{
			FSnorkelerMenuItem PrevBtn;
			PrevBtn.Style = ESnorkelerMenuItemStyle::Row;
			PrevBtn.Label = SnkText(ESnorkelerText::MenuPagePrev);
			PrevBtn.Action = SnorkelerMenuAction_CoachPagePrev;
			PrevBtn.HalfSize = FVector2D(NavW * 0.5f, PagerH * 0.5f);
			PrevBtn.Centre = FVector2D(AreaLeft + NavW * 0.5f, PagerMidY);
			MenuState.Items.Add(PrevBtn);
		}

		FSnorkelerMenuItem PageLbl;
		PageLbl.Style = ESnorkelerMenuItemStyle::Row;
		PageLbl.Label = USnorkelerLocalization::Format(ESnorkelerText::MenuPageOf,
			{ FStringFormatArg(CoachMenuPage + 1), FStringFormatArg(TotalPages) });
		PageLbl.Action = -2;
		PageLbl.HalfSize = FVector2D(InfoW * 0.5f, PagerH * 0.5f);
		PageLbl.Centre = FVector2D(AreaLeft + NavW + Gap + InfoW * 0.5f, PagerMidY);
		MenuState.Items.Add(PageLbl);

		if (CoachMenuPage + 1 < TotalPages)
		{
			FSnorkelerMenuItem NextBtn;
			NextBtn.Style = ESnorkelerMenuItemStyle::Row;
			NextBtn.Label = SnkText(ESnorkelerText::MenuPageNext);
			NextBtn.Action = SnorkelerMenuAction_CoachPageNext;
			NextBtn.HalfSize = FVector2D(NavW * 0.5f, PagerH * 0.5f);
			NextBtn.Centre = FVector2D(AreaRight - NavW * 0.5f, PagerMidY);
			MenuState.Items.Add(NextBtn);
		}
	}
}

void ASnorkelerPlayerController::UpdateReplaysLayout(int32 SizeX, int32 SizeY)
{
	const float PointPx = GetPointScale(SizeX, SizeY);
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	ResetMenuPage(PointPx);

	FString Note = ReplayMenuError;
	if (Note.IsEmpty())
	{
		Note = SnkText(SavedReplays.Num() > 0 ? ESnorkelerText::ReplaysPageNote : ESnorkelerText::ReplaysNone);
	}
	const float CursorY = AddMenuHeader(SnkText(ESnorkelerText::ReplaysPageTitle), Note, SizeX, SizeY) + 8.f * PointPx;

	const float AreaLeft = Safe.Left;
	const float AreaRight = static_cast<float>(SizeX) - Safe.Right;
	const float AreaBottom = static_cast<float>(SizeY) - Safe.Bottom;
	const float AreaWidth = AreaRight - AreaLeft;
	const float Gap = 10.f * PointPx;
	const float RowH = FMath::Max(48.f * PointPx, 44.f * PointPx);
	const float DelW = FMath::Clamp(112.f * PointPx, 88.f * PointPx, 150.f * PointPx);
	const float WatchW = FMath::Max(120.f * PointPx, AreaWidth - DelW - Gap);
	const int32 MaxRowsNoPager = FMath::Max(1, FMath::FloorToInt((AreaBottom - CursorY + Gap) / (RowH + Gap)));
	const bool bNeedPager = (SavedReplays.Num() > MaxRowsNoPager);
	const float PagerH = 44.f * PointPx;
	const float ListBottom = bNeedPager ? (AreaBottom - PagerH - Gap) : AreaBottom;
	const int32 RowsPerPage = FMath::Max(1, FMath::FloorToInt((ListBottom - CursorY + Gap) / (RowH + Gap)));
	const int32 TotalPages = FMath::Max(1, (SavedReplays.Num() + RowsPerPage - 1) / RowsPerPage);
	ReplaysMenuPage = FMath::Clamp(ReplaysMenuPage, 0, TotalPages - 1);
	const int32 StartIdx = ReplaysMenuPage * RowsPerPage;
	const int32 EndIdx = FMath::Min(SavedReplays.Num(), StartIdx + RowsPerPage);

	const double Now = FPlatformTime::Seconds();
	if (ReplayDeleteArmedIndex != INDEX_NONE && Now > ReplayDeleteArmedUntil)
	{
		ReplayDeleteArmedIndex = INDEX_NONE;
	}

	for (int32 Index = StartIdx; Index < EndIdx; ++Index)
	{
		const int32 RowSlot = Index - StartIdx;
		const FUwhReplayListEntry& E = SavedReplays[Index];
		const float RowMidY = CursorY + RowH * 0.5f + RowSlot * (RowH + Gap);

		FSnorkelerMenuItem Watch;
		Watch.Style = ESnorkelerMenuItemStyle::Row;
		Watch.Action = SnorkelerMenuAction_ReplayWatchFirst + Index;
		Watch.HalfSize = FVector2D(WatchW * 0.5f, RowH * 0.5f);
		Watch.Centre = FVector2D(AreaLeft + WatchW * 0.5f, RowMidY);

		if (E.bValid)
		{
			FString DateDisp = E.Date;
			FDateTime UtcDt;
			if (FDateTime::ParseIso8601(*E.Date, UtcDt))
			{
				const int64 TzMinutes = FMath::RoundToInt64((FDateTime::Now() - FDateTime::UtcNow()).GetTotalMinutes());
				const FDateTime LocalDt = UtcDt + FTimespan::FromMinutes(static_cast<double>(TzMinutes));
				DateDisp = FString::Printf(TEXT("%04d-%02d-%02d %02d:%02d"),
					LocalDt.GetYear(), LocalDt.GetMonth(), LocalDt.GetDay(),
					LocalDt.GetHour(), LocalDt.GetMinute());
			}
			else
			{
				DateDisp.ReplaceInline(TEXT("T"), TEXT(" "));
				DateDisp.ReplaceInline(TEXT("Z"), TEXT(""));
				if (DateDisp.Len() > 16) { DateDisp = DateDisp.Left(16); }
			}
			const FString SetupDisp = E.Setup.IsEmpty() ? E.Mode.ToUpper() : E.Setup.ToUpper();
			const int32 DurSec = FMath::Max(0, FMath::RoundToInt32(E.Duration));
			const FString LenDisp = FString::Printf(TEXT("%d:%02d"), DurSec / 60, DurSec % 60);
			Watch.Label = DateDisp.IsEmpty()
				? FString::Printf(TEXT("%s  -  %s"), *SetupDisp, *E.Filename)
				: FString::Printf(TEXT("%s  -  %s"), *DateDisp, *SetupDisp);
			Watch.Detail = FString::Printf(TEXT("%s %d - %d %s  |  %s"),
				SnkText(ESnorkelerText::TeamWhite), E.ScoreWhite,
				E.ScoreBlack, SnkText(ESnorkelerText::TeamBlack), *LenDisp);
			if (E.bTruncated)
			{
				Watch.Detail += FString::Printf(TEXT("  |  %s"), SnkText(ESnorkelerText::ReplaysTruncated));
			}
		}
		else
		{
			Watch.Label = E.Filename;
			Watch.Detail = SnkText(ESnorkelerText::ReplaysInvalidFile);
		}
		MenuState.Items.Add(Watch);

		const bool bArmed = (ReplayDeleteArmedIndex == Index && Now <= ReplayDeleteArmedUntil);
		FSnorkelerMenuItem Del;
		Del.Style = ESnorkelerMenuItemStyle::Danger;
		Del.Label = SnkText(bArmed ? ESnorkelerText::ReplaysDeleteConfirm : ESnorkelerText::ReplaysDelete);
		Del.Action = SnorkelerMenuAction_ReplayDeleteFirst + Index;
		Del.bCurrent = bArmed;
		Del.HalfSize = FVector2D(DelW * 0.5f, RowH * 0.5f);
		Del.Centre = FVector2D(AreaRight - DelW * 0.5f, RowMidY);
		MenuState.Items.Add(Del);
	}

	if (bNeedPager)
	{
		const float PagerMidY = AreaBottom - PagerH * 0.5f;
		const float NavW = FMath::Clamp(128.f * PointPx, 100.f * PointPx, 160.f * PointPx);
		const float InfoW = FMath::Max(100.f * PointPx, AreaWidth - NavW * 2.f - Gap * 2.f);

		if (ReplaysMenuPage > 0)
		{
			FSnorkelerMenuItem PrevBtn;
			PrevBtn.Style = ESnorkelerMenuItemStyle::Row;
			PrevBtn.Label = SnkText(ESnorkelerText::MenuPagePrev);
			PrevBtn.Action = SnorkelerMenuAction_ReplayPagePrev;
			PrevBtn.HalfSize = FVector2D(NavW * 0.5f, PagerH * 0.5f);
			PrevBtn.Centre = FVector2D(AreaLeft + NavW * 0.5f, PagerMidY);
			MenuState.Items.Add(PrevBtn);
		}

		FSnorkelerMenuItem PageLbl;
		PageLbl.Style = ESnorkelerMenuItemStyle::Row;
		PageLbl.Label = USnorkelerLocalization::Format(ESnorkelerText::MenuPageOf,
			{ FStringFormatArg(ReplaysMenuPage + 1), FStringFormatArg(TotalPages) });
		PageLbl.Action = -2;
		PageLbl.HalfSize = FVector2D(InfoW * 0.5f, PagerH * 0.5f);
		PageLbl.Centre = FVector2D(AreaLeft + NavW + Gap + InfoW * 0.5f, PagerMidY);
		MenuState.Items.Add(PageLbl);

		if (ReplaysMenuPage + 1 < TotalPages)
		{
			FSnorkelerMenuItem NextBtn;
			NextBtn.Style = ESnorkelerMenuItemStyle::Row;
			NextBtn.Label = SnkText(ESnorkelerText::MenuPageNext);
			NextBtn.Action = SnorkelerMenuAction_ReplayPageNext;
			NextBtn.HalfSize = FVector2D(NavW * 0.5f, PagerH * 0.5f);
			NextBtn.Centre = FVector2D(AreaRight - NavW * 0.5f, PagerMidY);
			MenuState.Items.Add(NextBtn);
		}
	}
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Game setup menu
// ---------------------------------------------------------------------------
void ASnorkelerPlayerController::OpenMenu()
{
	bMenuRequested = true;
	UpdateMenuState();
}

void ASnorkelerPlayerController::CloseMenu()
{
	// The game mode keeps the menu up until a game has been chosen, whatever the player presses.
	USnorkelerGraphicsSettings::RevertPendingResolution();
	bMenuRequested = false;
	UpdateMenuState();
}

void ASnorkelerPlayerController::ToggleMenu()
{
	if (MenuState.bOpen) { CloseMenu(); }
	else                 { OpenMenu(); }
}

void ASnorkelerPlayerController::OpenSettings()
{
	// Open first (an open always lands on the home page), then turn to SETTINGS.
	bMenuRequested = true;
	UpdateMenuState();
	MenuState.Page = ESnorkelerMenuPage::Settings;
	UpdateMenuState();
}

void ASnorkelerPlayerController::OpenGraphics()
{
	bMenuRequested = true;
	UpdateMenuState();
	MenuState.Page = ESnorkelerMenuPage::Graphics;
	GraphicsPerfLastTickSeconds = 0.0;
	GraphicsPerfAccumSeconds = 0.0;
	GraphicsPerfAccumFrames = 0;
	GraphicsPerfReadout.Reset();
	UpdateMenuState();
}

ASnorkelerVenue* ASnorkelerPlayerController::GetVenueActor()
{
	if (!VenueActor.IsValid() && IsLocalController() && FApp::CanEverRender())
	{
		VenueActor = ASnorkelerVenue::FindOrSpawn(GetWorld());
	}
	return VenueActor.Get();
}

void ASnorkelerPlayerController::Venue(const FString& VenueName)
{
	EUwhVenue Parsed = EUwhVenue::Outdoor;
	if (!ASnorkelerVenue::ParseVenueName(VenueName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Venue: unknown '%s' - use indoor, outdoor or beach"), *VenueName);
		return;
	}
	if (ASnorkelerVenue* VenueNow = GetVenueActor())
	{
		VenueNow->SetVenue(Parsed, true);
	}
	else
	{
		ASnorkelerVenue::SaveVenueChoice(Parsed);
	}
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::Court(const FString& SizeName)
{
	EUwhCourtSize Parsed = EUwhCourtSize::Standard;
	if (!UwhCourtSizeFromString(SizeName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Court: unknown '%s' - use standard or club"), *SizeName);
		return;
	}
	if (UWorld* World = GetWorld())
	{
		if (ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			GM->SetCourtSize(Parsed, /*bSaveChoice=*/true, /*bForceImmediate=*/false);
		}
		else
		{
			ASnorkelerGameMode::SaveCourtSizeChoice(Parsed);
		}
	}
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::PlayerBody(const FString& BodyName)
{
	ESnorkelerBodyType Parsed = ESnorkelerBodyType::Male;
	if (!USnorkelerPlayerProfile::ParseBodyType(BodyName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("PlayerBody: unknown '%s' - use male or female"), *BodyName);
		return;
	}
	USnorkelerPlayerProfile::SetBodyType(this, Parsed);
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::PlayerHand(const FString& HandName)
{
	ESnorkelerHandedness Parsed = ESnorkelerHandedness::Right;
	if (!USnorkelerPlayerProfile::ParseHandedness(HandName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("PlayerHand: unknown '%s' - use right or left"), *HandName);
		return;
	}
	USnorkelerPlayerProfile::SetHandedness(this, Parsed);
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::PlayerPosition(const FString& PositionName)
{
	EUwhPreferredPosition Parsed = EUwhPreferredPosition::Any;
	if (!USnorkelerPlayerProfile::ParsePreferredPosition(PositionName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("PlayerPosition: unknown '%s' - use any, forward, wing, centre or back"), *PositionName);
		return;
	}
	USnorkelerPlayerProfile::SetPreferredPosition(this, Parsed);
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::PlayerFormation(const FString& FormationName)
{
	EUwhFormation Parsed = EUwhFormation::F_3_3;
	if (!USnorkelerPlayerProfile::ParsePreferredFormation(FormationName, Parsed))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("PlayerFormation: unknown '%s' - use 3-3, 2-3-1, 3-2-1, 3-1-2 or 2-2-2"), *FormationName);
		return;
	}
	USnorkelerPlayerProfile::SetPreferredFormation(this, Parsed);
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::Language(const FString& LanguageName)
{
	const FString Wanted = LanguageName.TrimStartAndEnd();
	if (Wanted.Equals(TEXT("auto"), ESearchCase::IgnoreCase) || Wanted.Equals(TEXT("device"), ESearchCase::IgnoreCase))
	{
		USnorkelerLocalization::FollowDeviceLanguage();
	}
	else
	{
		ESnorkelerLanguage Parsed = ESnorkelerLanguage::English;
		if (!USnorkelerLocalization::ParseLanguage(Wanted, Parsed))
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("Language: unknown '%s' - use en, fr, es, de, nl, it, pt, tr, ja, zh, a language name, or auto"), *LanguageName);
			return;
		}
		USnorkelerLocalization::SetLanguage(Parsed);
	}
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::GameSpeed(const FString& SpeedText)
{
	FString Text = SpeedText.TrimStartAndEnd();
	if (Text.IsEmpty())
	{
		UE_LOG(LogSnorkeler, Log, TEXT("GameSpeed: x%.2f (%s) - use 0.25 to 1.5, 1 is normal"),
			USnorkelerPlayerProfile::GetGameSpeed(), USnorkelerPlayerProfile::GetGameSpeedWord(USnorkelerPlayerProfile::GetGameSpeed()));
		return;
	}
	Text.RemoveFromStart(TEXT("x"), ESearchCase::IgnoreCase);
	Text.RemoveFromEnd(TEXT("x"), ESearchCase::IgnoreCase);
	if (Text.IsEmpty() || !Text.IsNumeric())
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("GameSpeed: '%s' is not a number - use 0.25 to 1.5, 1 is normal"), *SpeedText);
		return;
	}
	USnorkelerPlayerProfile::SetGameSpeed(this, FCString::Atof(*Text), true);
	if (MenuState.bOpen) { UpdateMenuState(); }
}

void ASnorkelerPlayerController::Graphics(const FString& PresetName)
{
	const FString Wanted = PresetName.TrimStartAndEnd();
	if (Wanted.IsEmpty())
	{
		USnorkelerGraphicsSettings::LogStatus(GetWorld());
		return;
	}
	UwhGraphics::Preset Parsed = UwhGraphics::Preset::Auto;
	if (!UwhGraphics::ParsePresetToken(std::string(TCHAR_TO_UTF8(*Wanted)), Parsed) || Parsed == UwhGraphics::Preset::Custom)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("Graphics: unknown '%s' - use low, medium, high, ultra or auto"), *PresetName);
		return;
	}
	USnorkelerGraphicsSettings::SetPreset(GetWorld(), Parsed, true);
}

void ASnorkelerPlayerController::GraphicsScale(const FString& ScaleText)
{
	const FString Text = ScaleText.TrimStartAndEnd();
	if (Text.IsEmpty())
	{
		USnorkelerGraphicsSettings::LogStatus(GetWorld());
		return;
	}
	if (!Text.IsNumeric())
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("GraphicsScale: '%s' is not a number - e.g. 0.75 (PC) or 1.5 (phone, 0 = native)"), *ScaleText);
		return;
	}
	USnorkelerGraphicsSettings::SetRenderScale(GetWorld(), FCString::Atof(*Text), true);
}

void ASnorkelerPlayerController::GraphicsFps(const FString& FpsText)
{
	const FString Text = FpsText.TrimStartAndEnd();
	if (Text.IsEmpty())
	{
		USnorkelerGraphicsSettings::LogStatus(GetWorld());
		return;
	}
	if (!Text.IsNumeric())
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("GraphicsFps: '%s' is not a number - use 0 (display rate), 30, 60, ..."), *FpsText);
		return;
	}
	USnorkelerGraphicsSettings::SetFrameCap(GetWorld(), FCString::Atoi(*Text), true);
}

void ASnorkelerPlayerController::EndGame()
{
	EndGameNow();
}

void ASnorkelerPlayerController::SetMenuPause(bool bPause)
{
	if (bPause == bPausedByMenu) { return; }
	if (bPause)
	{
		// SetGamePaused can be refused (a game mode's CanPause); only a pause that took is ours to undo.
		bPausedByMenu = UGameplayStatics::SetGamePaused(this, true);
	}
	else
	{
		UGameplayStatics::SetGamePaused(this, false);
		bPausedByMenu = false;
		// The coach had frozen the picture before the menu came up: closing the menu must not start it again.
		if (bCoachFrozen && IsCoachCameraActive())
		{
			UGameplayStatics::SetGamePaused(this, true);
		}
	}
}

// ---------------------------------------------------------------------------
// Photo mode (docs/app_store_assets.md 5.2): repeatable store-screenshot moments, dev builds only
// ---------------------------------------------------------------------------
namespace
{
	void SnorkelerSetCVarInt(const TCHAR* Name, int32 Value)
	{
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
		{
			Var->Set(Value, ECVF_SetByConsole);
		}
	}

#if !UE_BUILD_SHIPPING
	struct FSnorkelerPhotoShot
	{
		const TCHAR* Name;
		EUwhGameSetup Setup;
		const TCHAR* VenueName;
		/** USimScenarioLibrary spec (bots, place, puck, referees), or empty for the setup as it is. */
		const TCHAR* Spec;
		bool bPlaceHuman;
		FVector HumanAt;
		float HumanYaw;
		bool bHumanDown;
		bool bCarry;
		bool bFirstPerson;
		/** Control pitch (deg) after placing: negative looks down. */
		float Pitch;
		/** Control yaw relative to the body's yaw: the boom camera then sees the swimmer three-quarter on. */
		float ViewYawOffset;
		float Speed;
		/** The auto script: "<real seconds>:<descend|release|flick|bump|shot> ...". */
		const TCHAR* Script;
		const TCHAR* Hint;
	};

	// White attacks EAST (goal line X 3750, trough X 3750..3786); the court is X 1250..3750, Y 500..2000.
	// Surface capsule Z = water -10 - SurfaceFloatDepth 55; bottom capsule Z = -260 (the 40 cm swim capsule on the tile).
	const FSnorkelerPhotoShot GSnorkelerPhotoShots[] =
	{
		{ TEXT("dive"), EUwhGameSetup::FreeSwim, TEXT("outdoor"), TEXT(""),
		  true, FVector(2150.0, 1250.0, -65.0), 0.f, false, false, false, -22.f, 38.f, 0.25f,
		  TEXT("0.5:descend 1.6:shot 2.4:shot 3.2:shot 4.2:shot 5.2:shot 5.3:release"),
		  TEXT("hold DIVE; capture on the way down with the puck in view below") },
		{ TEXT("mask"), EUwhGameSetup::OneVOne, TEXT("outdoor"),
		  TEXT("{\"human\":\"keep\",\"referees\":3,\"bots\":[{\"team\":\"Black\",\"y\":1375}],")
		  TEXT("\"place\":[{\"bot\":0,\"x\":2760,\"y\":1250,\"z\":-260,\"yaw\":180,\"down\":true,\"breath\":1}],\"puck\":[2460,1250]}"),
		  true, FVector(2400.0, 1250.0, -260.0), 0.f, true, true, true, -22.f, 0.f, 0.5f,
		  TEXT("1.2:shot 2.0:shot 2.8:shot 3.6:shot"),
		  TEXT("first person, puck on the stick, the opponent ahead; capture at once") },
		{ TEXT("flick"), EUwhGameSetup::ThreeVThree, TEXT("outdoor"),
		  TEXT("{\"human\":\"keep\",\"referees\":3,\"bots\":[{\"team\":\"Black\",\"y\":1250},{\"team\":\"Black\",\"y\":625},{\"team\":\"Black\",\"y\":1875},")
		  TEXT("{\"team\":\"White\",\"y\":800},{\"team\":\"White\",\"y\":1900}],")
		  TEXT("\"place\":[{\"bot\":0,\"x\":2560,\"y\":1250,\"z\":-260,\"yaw\":180,\"down\":true,\"breath\":1}],\"puck\":[2320,1250]}"),
		  true, FVector(2260.0, 1250.0, -260.0), 0.f, true, true, true, -14.f, 0.f, 0.25f,
		  TEXT("0.8:flick 1.0:shot 1.3:shot 1.6:shot 1.9:shot 2.2:shot 2.6:shot"),
		  TEXT("mask view: a full flick from the script lifts the puck over the defender ahead") },
		{ TEXT("flick2"), EUwhGameSetup::ThreeVThree, TEXT("outdoor"),
		  TEXT("{\"human\":\"keep\",\"referees\":3,\"bots\":[{\"team\":\"Black\",\"y\":1250},{\"team\":\"Black\",\"y\":625},{\"team\":\"Black\",\"y\":1875},")
		  TEXT("{\"team\":\"White\",\"y\":800},{\"team\":\"White\",\"y\":1900}],")
		  TEXT("\"place\":[{\"bot\":0,\"x\":2400,\"y\":1250,\"z\":-260,\"yaw\":180,\"down\":true,\"breath\":1}],\"puck\":[2320,1250]}"),
		  true, FVector(2260.0, 1250.0, -260.0), 0.f, true, true, false, -8.f, 80.f, 0.25f,
		  TEXT("0.8:flick 1.2:shot 1.6:shot 2.0:shot 2.5:shot 3.0:shot"),
		  TEXT("side view of the same flick, the arc in profile over the defender") },
		{ TEXT("six"), EUwhGameSetup::SixVSix, TEXT("outdoor"), TEXT(""),
		  true, FVector(2130.0, 1250.0, -260.0), 0.f, true, true, false, -14.f, 40.f, 0.5f,
		  TEXT("14:shot 17:shot 20:shot 23:shot 26:shot"),
		  TEXT("on the bottom with the puck; the kickoff scrum forms on the human") },
		{ TEXT("goal"), EUwhGameSetup::OneVOne, TEXT("outdoor"),
		  TEXT("{\"human\":\"keep\",\"referees\":3,\"bots\":[{\"team\":\"Black\",\"y\":1375}],")
		  TEXT("\"place\":[{\"bot\":0,\"x\":1600,\"y\":1250,\"z\":-65,\"yaw\":0,\"down\":false}],\"puck\":[3660,1250]}"),
		  true, FVector(3600.0, 1250.0, -260.0), 0.f, true, true, true, -16.f, 0.f, 0.5f,
		  TEXT("0.6:bump 1.2:shot 1.5:shot 1.8:shot 2.2:shot 2.8:shot 3.5:shot"),
		  TEXT("mask view: the script bumps the puck into the trough; capture the GOAL banner with the goal ahead") },
		{ TEXT("venues"), EUwhGameSetup::FreeSwim, TEXT("beach"), TEXT(""),
		  true, FVector(2500.0, 1950.0, -65.0), -90.f, false, false, false, -12.f, 25.f, 1.0f,
		  TEXT("1.5:shot 2.5:shot"),
		  TEXT("at the surface facing south: palms, parasols and the sea; capture at once") },
		{ TEXT("player"), EUwhGameSetup::FreeSwim, nullptr, TEXT(""),
		  false, FVector::ZeroVector, 0.f, false, false, false, 0.f, 0.f, 1.0f,
		  TEXT("1.5:shot"),
		  TEXT("the PLAYER page is open; capture at once") },
		{ TEXT("setup"), EUwhGameSetup::FreeSwim, nullptr, TEXT(""),
		  false, FVector::ZeroVector, 0.f, false, false, false, 0.f, 0.f, 1.0f,
		  TEXT("1.5:shot"),
		  TEXT("the home menu is open; capture at once") },
	};
#endif
}

void ASnorkelerPlayerController::PhotoMode(const FString& ShotName)
{
#if UE_BUILD_SHIPPING
	UE_LOG(LogSnorkeler, Log, TEXT("PhotoMode: development builds only"));
#else
	// "<shot> [auto] [scale=<content scale factor>]"
	TArray<FString> Tokens;
	ShotName.TrimStartAndEnd().ToLower().ParseIntoArrayWS(Tokens);
	const FString Shot = Tokens.Num() > 0 ? Tokens[0] : FString();
	bool bAuto = false;
	float ContentScale = 0.f;
	for (int32 Index = 1; Index < Tokens.Num(); ++Index)
	{
		if (Tokens[Index] == TEXT("auto")) { bAuto = true; }
		else if (Tokens[Index].StartsWith(TEXT("scale="))) { ContentScale = FCString::Atof(*Tokens[Index].Mid(6)); }
	}

	if (Shot.IsEmpty() || Shot == TEXT("list") || Shot == TEXT("help"))
	{
		for (const FSnorkelerPhotoShot& S : GSnorkelerPhotoShots)
		{
			UE_LOG(LogSnorkeler, Log, TEXT("PhotoMode %s: %s"), S.Name, S.Hint);
		}
		UE_LOG(LogSnorkeler, Log, TEXT("PhotoMode <shot> auto [scale=3.28]: the shot's own script acts and captures; PhotoMode off: speed x1, HUD shown"));
		return;
	}
	if (Shot == TEXT("off"))
	{
		PhotoAutoSteps.Empty();
		bPhotoSession = false;
		bPhotoHoldHuman = false;
		USnorkelerPlayerProfile::SetGameSpeed(this, 1.f, false);
		SnorkelerSetCVarInt(TEXT("snorkeler.TouchDebug"), 0);
		SnorkelerSetCVarInt(TEXT("snorkeler.HudHide"), 0);
		UE_LOG(LogSnorkeler, Log, TEXT("PhotoMode: off"));
		return;
	}
	const FSnorkelerPhotoShot* Found = nullptr;
	for (const FSnorkelerPhotoShot& S : GSnorkelerPhotoShots)
	{
		if (Shot == FString(S.Name).ToLower()) { Found = &S; break; }
	}
	if (!Found)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("PhotoMode: unknown shot '%s' - PhotoMode list"), *ShotName);
		return;
	}
	UWorld* World = GetWorld();
	ASnorkelerGameMode* GM = World ? Cast<ASnorkelerGameMode>(UGameplayStatics::GetGameMode(World)) : nullptr;
	if (!GM)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("PhotoMode: no game mode"));
		return;
	}

	// Store screenshots show the game as it is played: the touch overlay stays, its debug crosshairs go.
	SnorkelerSetCVarInt(TEXT("snorkeler.TouchDebug"), 0);
	SnorkelerSetCVarInt(TEXT("snorkeler.HudHide"), 0);
	bPhotoSession = true;
	// The engine's own on-screen warnings (the mobile sky-atmosphere notice among them) would sit in every frame.
	ConsoleCommand(TEXT("DisableAllScreenMessages"));
	if (ContentScale > 0.f)
	{
		// The phone renders at r.MobileContentScaleFactor 2 (1748 x 804 on a 16 Pro); the store wants
		// 2868 x 1320. 3.28 x the 874-point width is exactly that, and a still does not care about fps.
		if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(TEXT("r.MobileContentScaleFactor")))
		{
			Var->Set(ContentScale, ECVF_SetByConsole);
		}
	}
	if (Found->VenueName) { Venue(Found->VenueName); }

	PhotoAutoSteps.Empty();
	auto ArmScript = [this, Found, bAuto]()
	{
		if (!bAuto) { return; }
		TArray<FString> Steps;
		FString(Found->Script).ParseIntoArrayWS(Steps);
		for (const FString& Step : Steps)
		{
			FString At, Action;
			if (Step.Split(TEXT(":"), &At, &Action))
			{
				PhotoAutoSteps.Emplace(FCString::Atod(*At), Action.ToLower());
			}
		}
		PhotoAutoSteps.Sort([](const TPair<double, FString>& A, const TPair<double, FString>& B) { return A.Key < B.Key; });
		PhotoAutoStart = FPlatformTime::Seconds();
		PhotoAutoNext = 0;
		PhotoAutoShot = Found->Name;
		bPhotoHoldHuman = Found->bPlaceHuman;
		UE_LOG(LogSnorkeler, Log, TEXT("[Photo] auto %s: %d steps"), Found->Name, PhotoAutoSteps.Num());
	};

	// The two menu shots: no game change, just the page.
	if (Shot == TEXT("player") || Shot == TEXT("setup"))
	{
		bMenuRequested = true;
		UpdateMenuState();
		MenuState.Page = (Shot == TEXT("player")) ? ESnorkelerMenuPage::Player : ESnorkelerMenuPage::Main;
		UpdateMenuState();
		UE_LOG(LogSnorkeler, Log, TEXT("PhotoMode %s: %s"), Found->Name, Found->Hint);
		ArmScript();
		return;
	}

	GM->StartSetup(Found->Setup);
	if (MenuState.bOpen) { CloseMenu(); }
	if (Found->Spec && *Found->Spec)
	{
		FString Error;
		if (!USimScenarioLibrary::SetupScenario(this, Found->Spec, Error))
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("PhotoMode %s: scenario failed: %s"), Found->Name, *Error);
		}
	}

	ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(GetPawn());
	TActorIterator<APuckActor> PuckIt(World);
	APuckActor* Puck = PuckIt ? *PuckIt : nullptr;
	if (Human && Found->bPlaceHuman)
	{
		Human->SetAutoPilot(false);
		if (USnorkelerMovementComponent* MC = Human->GetSnorkelerMovement())
		{
			if (Found->bHumanDown) { MC->ResetToBottomAt(Found->HumanAt); }
			else                   { MC->ResetToSurfaceAt(Found->HumanAt); }
		}
		else
		{
			Human->SetActorLocation(Found->HumanAt, false, nullptr, ETeleportType::TeleportPhysics);
		}
		Human->SetActorRotation(FRotator(0.f, Found->HumanYaw, 0.f));
		SetControlRotation(FRotator(Found->Pitch, Found->HumanYaw + Found->ViewYawOffset, 0.f));
		if (Puck && Found->bCarry)
		{
			// The spec re-spotted the puck just ahead of the stick; hand it over now. TransferTo is the
			// steal path and can refuse (play not live yet, a lock-out); then set both sides directly,
			// exactly what a pick-up does.
			bool bTaken = Puck->TransferTo(Human);
			if (!bTaken)
			{
				Puck->SetCarrier(Human);
				Human->CarriedPuck = Puck;
				bTaken = Puck->GetCarrier() == Human;
			}
			UE_LOG(LogSnorkeler, Log, TEXT("[Photo] puck handed to the human: %s"), bTaken ? TEXT("yes") : TEXT("no"));
		}
		if (Puck && Shot == TEXT("dive"))
		{
			Puck->ResetTo(FVector(2500.0, 1250.0, -298.5));
		}
	}
	if (Human)
	{
		Human->SetFirstPerson(Found->bFirstPerson);
	}
	USnorkelerPlayerProfile::SetGameSpeed(this, Found->Speed, false);
	UE_LOG(LogSnorkeler, Log, TEXT("PhotoMode %s (speed x%.2f): %s"), Found->Name, Found->Speed, Found->Hint);
	ArmScript();
#endif
}

void ASnorkelerPlayerController::TickPhotoAuto()
{
#if !UE_BUILD_SHIPPING
	if (PhotoAutoNext >= PhotoAutoSteps.Num()) { return; }
	if (bPhotoHoldHuman)
	{
		// A goal or a dead ball puts the human on auto-pilot (swim back to the wall); the shot wants it
		// where it was placed, looking where it was pointed.
		if (ASnorkelerCharacter* Held = Cast<ASnorkelerCharacter>(GetPawn())) { Held->SetAutoPilot(false); }
	}
	const double Elapsed = FPlatformTime::Seconds() - PhotoAutoStart;
	while (PhotoAutoNext < PhotoAutoSteps.Num() && PhotoAutoSteps[PhotoAutoNext].Key <= Elapsed)
	{
		const FString Action = PhotoAutoSteps[PhotoAutoNext].Value;
		const int32 StepIndex = PhotoAutoNext++;
		ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(GetPawn());
		USnorkelerMovementComponent* MC = Human ? Human->GetSnorkelerMovement() : nullptr;
		if (Action == TEXT("descend") && MC)      { MC->SetDescendHeld(true); }
		else if (Action == TEXT("release") && MC) { MC->SetDescendHeld(false); }
		else if (Action == TEXT("flick") && Human) { Human->ReleasePuckWithStick(true, 1.f); }
		else if (Action == TEXT("bump") && Human)  { Human->ReleasePuckWithStick(false); }
		else if (Action == TEXT("shot"))
		{
			const FString Name = FString::Printf(TEXT("photo_%s_%d"), *PhotoAutoShot, StepIndex);
			FScreenshotRequest::RequestScreenshot(Name, /*bShowUI*/ true, /*bAddFilenameSuffix*/ false);
			UE_LOG(LogSnorkeler, Log, TEXT("[Photo] shot %s at %.1f s -> %s"), *Name, Elapsed, *FPaths::ScreenShotDir());
			// One capture per frame: the next step waits for the following tick.
			break;
		}
	}
	if (PhotoAutoNext >= PhotoAutoSteps.Num())
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Photo] auto %s done"), *PhotoAutoShot);
	}
#endif
}

void ASnorkelerPlayerController::EndGameNow()
{
	EndGameArmedUntil = 0.0;
	bMenuRequested = false;
	if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()))
	{
		if (Replay->IsRecording())
		{
			Replay->StopAndSaveRecording();
		}
	}
	// A coach session hands the swimmer back first, so the reset below finds it un-parked.
	LeaveCoachMode();
	SetMenuPause(false);
	const UWorld* World = GetWorld();
	if (ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
	{
		// Awaiting a setup again, so UpdateMenuState keeps the menu open on its own.
		GM->ReturnToSetupMenu();
	}
	MenuState.Page = ESnorkelerMenuPage::Main;
	ReleaseAllTouches();
	UpdateMenuState();
}

void ASnorkelerPlayerController::UpdateMenuState()
{
	const UWorld* World = GetWorld();
	ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const bool bWantOpen = (GM && GM->IsAwaitingSetup()) || bMenuRequested;

	if (bWantOpen != MenuState.bOpen)
	{
		MenuState.bOpen = bWantOpen;
		// Every open (and every close) starts over on the home page, with END GAME disarmed and no slider held.
		MenuState.Page = ESnorkelerMenuPage::Main;
		EndGameArmedUntil = 0.0;
		EndMenuSliderDrag();
		// No finger may stay latched on a control across the menu (a held DIVE would keep diving).
		ReleaseAllTouches();
#if !PLATFORM_IOS && !PLATFORM_ANDROID
		bShowMouseCursor = bWantOpen;
#endif
		// Opened over a running game it is the pause menu: the world stops until RESUME, a new game or
		// END GAME. The setup menu at level start (awaiting a setup) never pauses - the pool lives on
		// behind it, as it always has.
		if (bWantOpen)
		{
			if (GM && GM->HasChosenSetup() && !GM->IsAwaitingSetup()) { SetMenuPause(true); }
		}
		else
		{
			SetMenuPause(false);
		}
	}
	if (MenuState.bOpen)
	{
		UpdateMenuLayout(GM);
	}
	ResolveMenuFocus();
}

void ASnorkelerPlayerController::ResetMenuPage(float PointPx)
{
	const bool bWasOpen = MenuState.bOpen;
	const ESnorkelerMenuPage PageNow = MenuState.Page;
	MenuState = FSnorkelerMenuState();
	MenuState.bOpen = bWasOpen;
	MenuState.Page = PageNow;
	MenuState.PointScale = PointPx;
}

float ASnorkelerPlayerController::AddMenuHeader(const FString& PageTitle, const FString& PageNote, int32 SizeX, int32 SizeY)
{
	const float PointPx = MenuState.PointScale;
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	const float HeaderMidY = Safe.Top + 26.f * PointPx;

	// BACK where iOS puts it: top-left, a 44 pt tall chip.
	FSnorkelerMenuItem BackItem;
	BackItem.Style = ESnorkelerMenuItemStyle::Back;
	BackItem.Label = SnkText(ESnorkelerText::MenuBack);
	BackItem.Action = SnorkelerMenuAction_Back;
	BackItem.HalfSize = FVector2D(46.f * PointPx, 22.f * PointPx);
	BackItem.Centre = FVector2D(Safe.Left + 46.f * PointPx, HeaderMidY);
	MenuState.Items.Add(BackItem);

	MenuState.Title = PageTitle;
	MenuState.TitleSize = 24.f;
	// Top of a Roboto line sits 0.585 of its size above the line's middle.
	MenuState.TitleAnchor = FVector2D(Safe.Left + (92.f + 16.f) * PointPx, HeaderMidY - 24.f * PointPx * 0.585f);
	MenuState.Note = PageNote;
	MenuState.NoteAnchor = FVector2D(static_cast<float>(SizeX) - Safe.Right, HeaderMidY);
	return Safe.Top + 60.f * PointPx;
}

void ASnorkelerPlayerController::UpdateMenuLayout(const ASnorkelerGameMode* GM)
{
	int32 SizeX = 0;
	int32 SizeY = 0;
	GetViewportSize(SizeX, SizeY);
	if (SizeX <= 0 || SizeY <= 0) { return; }

	if (MenuState.Page == ESnorkelerMenuPage::Settings)
	{
		UpdateSettingsLayout(SizeX, SizeY);
		return;
	}
	if (MenuState.Page == ESnorkelerMenuPage::Player)
	{
		UpdatePlayerLayout(SizeX, SizeY);
		return;
	}
	if (MenuState.Page == ESnorkelerMenuPage::Language)
	{
		UpdateLanguageLayout(SizeX, SizeY);
		return;
	}
	if (MenuState.Page == ESnorkelerMenuPage::Coach)
	{
		UpdateCoachLayout(SizeX, SizeY);
		return;
	}
	if (MenuState.Page == ESnorkelerMenuPage::Graphics)
	{
		UpdateGraphicsLayout(SizeX, SizeY);
		return;
	}
	if (MenuState.Page == ESnorkelerMenuPage::Replays)
	{
		UpdateReplaysLayout(SizeX, SizeY);
		return;
	}

	const float PointPx = GetPointScale(SizeX, SizeY);
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	ResetMenuPage(PointPx);

	const float AreaLeft = Safe.Left;
	const float AreaTop = Safe.Top;
	const float AreaRight = static_cast<float>(SizeX) - Safe.Right;
	const float AreaBottom = static_cast<float>(SizeY) - Safe.Bottom;
	const float AreaWidth = AreaRight - AreaLeft;
	const float AreaHeight = AreaBottom - AreaTop;
	const float Gap = 12.f * PointPx;

	const bool bCanResume = GM && GM->HasChosenSetup() && !GM->IsAwaitingSetup();
	const int32 CurrentSetup = bCanResume ? static_cast<int32>(GM->GetSetup()) : -100;

	// Left: the name, then (paused) the score, RESUME and END GAME, with the GAME SETTINGS and PLAYER rows
	// at the bottom. Right: the six games, three across each row, filling the rest of the safe area.
	const float ColumnW = FMath::Min(240.f * PointPx, AreaWidth * 0.32f);
	const float ColumnCentreX = AreaLeft + ColumnW * 0.5f;
	const float GridLeft = AreaLeft + ColumnW + 28.f * PointPx;
	const float GridTop = AreaTop + 20.f * PointPx;
	const float GridW = AreaRight - GridLeft;
	const float TileH = (AreaBottom - GridTop - Gap) * 0.5f;

	struct FSetupTile { EUwhGameSetup Setup; ESnorkelerText Label; ESnorkelerText Detail; int32 OwnTeam; int32 OtherTeam; ESnorkelerText Caption; bool bShowYou; };
	static const FSetupTile Tiles[] =
	{
		{ EUwhGameSetup::FreeSwim,    ESnorkelerText::SetupFreeSwim,    ESnorkelerText::HomeFreeSwimDetail,    1, 0, ESnorkelerText::HomeFreeSwimCaption,  true },
		{ EUwhGameSetup::OneVOne,     ESnorkelerText::SetupOneVOne,     ESnorkelerText::HomeOneVOneDetail,     1, 1, ESnorkelerText::Count,                true },
		{ EUwhGameSetup::ThreeVThree, ESnorkelerText::SetupThreeVThree, ESnorkelerText::HomeThreeVThreeDetail, 3, 3, ESnorkelerText::Count,                true },
		{ EUwhGameSetup::SixVSix,     ESnorkelerText::SetupSixVSix,     ESnorkelerText::HomeSixVSixDetail,     6, 6, ESnorkelerText::Count,                true },
		// CAMERA RIG (docs/camera_rig.md): the player films a 3 v 3 between bots, so no pip is "you".
		{ EUwhGameSetup::CameraRig,   ESnorkelerText::SetupCameraRig,   ESnorkelerText::HomeCameraRigDetail,   3, 3, ESnorkelerText::HomeCameraRigCaption, false },
		// COACH (docs/coach_mode.md "In the app"): opens the PLAYBOOK page rather than starting anything, so
		// choosing it again while a play runs never restarts it; no pips, the play decides the line-up.
		{ EUwhGameSetup::Coach,       ESnorkelerText::SetupCoach,       ESnorkelerText::HomeCoachDetail,       0, 0, ESnorkelerText::HomeCoachCaption,     false },
	};
	constexpr int32 TopRowCount = 3;
	for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(Tiles)); ++Index)
	{
		const int32 Row = (Index < TopRowCount) ? 0 : 1;
		const int32 Col = (Index < TopRowCount) ? Index : Index - TopRowCount;
		const int32 RowCount = (Row == 0) ? TopRowCount : static_cast<int32>(UE_ARRAY_COUNT(Tiles)) - TopRowCount;
		const float TileW = (GridW - Gap * (RowCount - 1)) / RowCount;
		FSnorkelerMenuItem Item;
		Item.Style = ESnorkelerMenuItemStyle::GameTile;
		Item.Label = SnkText(Tiles[Index].Label);
		const bool bCoachTile = (Tiles[Index].Setup == EUwhGameSetup::Coach);
		Item.Action = bCoachTile ? static_cast<int32>(SnorkelerMenuAction_OpenCoach) : static_cast<int32>(Tiles[Index].Setup);
		Item.bCurrent = (static_cast<int32>(Tiles[Index].Setup) == CurrentSetup);
		// Choosing the game being played starts it again from 0 : 0 (StartSetup -> ResetMatch); COACH only opens its page.
		Item.Detail = SnkText((Item.bCurrent && !bCoachTile) ? ESnorkelerText::HomeRestartDetail : Tiles[Index].Detail);
		Item.Badge = SnkText(ESnorkelerText::MenuPlaying);
		Item.PipsOwnTeam = Tiles[Index].OwnTeam;
		Item.PipsOtherTeam = Tiles[Index].OtherTeam;
		Item.PipsCaption = (Tiles[Index].Caption != ESnorkelerText::Count) ? FString(SnkText(Tiles[Index].Caption)) : FString();
		Item.bPipsShowYou = Tiles[Index].bShowYou;
		Item.HalfSize = FVector2D(TileW * 0.5f, TileH * 0.5f);
		Item.Centre = FVector2D(GridLeft + TileW * 0.5f + Col * (TileW + Gap), GridTop + TileH * 0.5f + Row * (TileH + Gap));
		MenuState.Items.Add(Item);
	}

	// GAME SETTINGS and PLAYER rows, from the bottom of the column up, each saying what is chosen now.
	const float RowH = 44.f * PointPx;
	FSnorkelerMenuItem PlayerRow;
	PlayerRow.Style = ESnorkelerMenuItemStyle::Row;
	PlayerRow.Label = SnkText(ESnorkelerText::HomePlayer);
	PlayerRow.Detail = USnorkelerPlayerProfile::GetSummary();
	PlayerRow.Action = SnorkelerMenuAction_OpenPlayer;
	PlayerRow.HalfSize = FVector2D(ColumnW * 0.5f, RowH * 0.5f);
	PlayerRow.Centre = FVector2D(ColumnCentreX, AreaBottom - RowH * 0.5f);

	const ASnorkelerVenue* VenueNow = GetVenueActor();
	const EUwhVenue VenueInUse = VenueNow ? VenueNow->GetVenue() : ASnorkelerVenue::LoadSavedVenue();
	FSnorkelerMenuItem SettingsRow;
	SettingsRow.Style = ESnorkelerMenuItemStyle::Row;
	SettingsRow.Label = SnkText(ESnorkelerText::HomeGameSettings);
	const FString VenueWords(ASnorkelerVenue::GetVenueShortLabel(VenueInUse));
	const FString FormationWords(UwhFormationName(USnorkelerPlayerProfile::GetPreferredFormation()));
	const float SpeedInUse = USnorkelerPlayerProfile::GetGameSpeed();
	// The speed only shows when it is not normal (and then "formation" goes, so the line still fits).
	SettingsRow.Detail = FMath::IsNearlyEqual(SpeedInUse, 1.f, 0.001f)
		? USnorkelerLocalization::Format(ESnorkelerText::HomeSettingsSummary, { VenueWords, FormationWords })
		: USnorkelerLocalization::Format(ESnorkelerText::HomeSettingsSummarySpeed,
			{ VenueWords, FormationWords, FString::Printf(TEXT("x%.2f"), SpeedInUse) });
	SettingsRow.Action = SnorkelerMenuAction_OpenSettings;
	SettingsRow.HalfSize = PlayerRow.HalfSize;
	SettingsRow.Centre = FVector2D(ColumnCentreX, PlayerRow.Centre.Y - RowH - 6.f * PointPx);
	MenuState.Items.Add(SettingsRow);
	MenuState.Items.Add(PlayerRow);

	// PRIVACY POLICY / TERMS OF USE: two short full-width rows above GAME SETTINGS on the home menu (the
	// paused column is full; half-width chips truncated the labels). They open the app's web page
	// (SnorkelerLegalUrl) in the system browser.
	if (!bCanResume)
	{
		const float LegalH = 30.f * PointPx;
		const float LegalGap = 6.f * PointPx;
		FSnorkelerMenuItem TermsRow;
		TermsRow.Style = ESnorkelerMenuItemStyle::Row;
		TermsRow.Label = SnkText(ESnorkelerText::HomeTerms);
		TermsRow.Action = SnorkelerMenuAction_OpenTerms;
		TermsRow.HalfSize = FVector2D(ColumnW * 0.5f, LegalH * 0.5f);
		TermsRow.Centre = FVector2D(ColumnCentreX, SettingsRow.Centre.Y - RowH * 0.5f - LegalGap - LegalH * 0.5f);
		FSnorkelerMenuItem PrivacyRow = TermsRow;
		PrivacyRow.Label = SnkText(ESnorkelerText::HomePrivacy);
		PrivacyRow.Action = SnorkelerMenuAction_OpenPrivacy;
		PrivacyRow.Centre = FVector2D(ColumnCentreX, TermsRow.Centre.Y - LegalH - LegalGap);
		MenuState.Items.Add(PrivacyRow);
		MenuState.Items.Add(TermsRow);
	}

	// The wordmark: the App Store name, the second line in the accent colour. A little smaller on the
	// pause menu (the score and two buttons share the column) and on a short screen.
	const bool bShortScreen = AreaHeight < 330.f * PointPx;
	MenuState.TitleSize = bCanResume ? (bShortScreen ? 24.f : 28.f) : (bShortScreen ? 28.f : 34.f);
	MenuState.Title = SnkText(ESnorkelerText::HomeWordmarkTop);
	MenuState.TitleAccent = SnkText(ESnorkelerText::HomeWordmarkBottom);
	MenuState.TitleMaxWidth = ColumnW;
	MenuState.EyebrowAnchor = FVector2D(AreaLeft, GridTop + 6.f * PointPx);
	MenuState.TitleAnchor = FVector2D(AreaLeft, GridTop + 20.f * PointPx);
	// Two lines: the second starts 1.06 sizes down, and a Roboto line is 1.17 sizes tall.
	const float TitleBottom = static_cast<float>(MenuState.TitleAnchor.Y) + MenuState.TitleSize * PointPx * (1.06f + 1.17f);

	if (!bCanResume)
	{
		MenuState.Eyebrow = SnkText(ESnorkelerText::HomeEyebrow);
		MenuState.Subtitle = SnkText(ESnorkelerText::HomeSubtitle);
		MenuState.SubtitleAnchor = FVector2D(AreaLeft, TitleBottom + 14.f * PointPx);

		if (const UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()))
		{
			const FUwhLastMatchReplay& Last = Replay->GetLastMatchReplay();
			if (Last.bValid && !Last.Filename.IsEmpty())
			{
				float LowestBottomItemTop = SettingsRow.Centre.Y - RowH * 0.5f;
				for (const FSnorkelerMenuItem& Existing : MenuState.Items)
				{
					if (Existing.Action == SnorkelerMenuAction_OpenPrivacy)
					{
						LowestBottomItemTop = FMath::Min(LowestBottomItemTop, static_cast<float>(Existing.Centre.Y - Existing.HalfSize.Y));
					}
				}
				const float WatchBtnH = 44.f * PointPx;
				const float ScoreBlockTop = TitleBottom + 10.f * PointPx;
				const float AvailH = LowestBottomItemTop - ScoreBlockTop - 10.f * PointPx;
				if (AvailH >= WatchBtnH + 34.f * PointPx)
				{
					MenuState.Subtitle.Reset();
					MenuState.bShowScore = true;
					MenuState.ScoreWhite = Last.ScoreWhite;
					MenuState.ScoreBlack = Last.ScoreBlack;
					MenuState.bPlayerIsWhite = (GM ? GM->PlayerTeam == EUwhTeam::White : true);
					MenuState.ScoreAnchor = FVector2D(AreaLeft, ScoreBlockTop);

					FSnorkelerMenuItem WatchLast;
					WatchLast.Style = ESnorkelerMenuItemStyle::Primary;
					WatchLast.Label = SnkText(ESnorkelerText::ReplaysWatch);
					WatchLast.Action = SnorkelerMenuAction_WatchLastReplay;
					WatchLast.HalfSize = FVector2D(ColumnW * 0.5f, WatchBtnH * 0.5f);
					WatchLast.Centre = FVector2D(ColumnCentreX, LowestBottomItemTop - 10.f * PointPx - WatchBtnH * 0.5f);
					MenuState.Items.Add(WatchLast);
				}
			}
		}
		return;
	}

	// Over a running game this is the pause menu: the score, RESUME as the one filled button and END GAME
	// under it. END GAME needs a second press within EndGameConfirmSeconds - the first only arms it - so a
	// stray tap next to RESUME cannot throw a game away.
	MenuState.Eyebrow = SnkText(ESnorkelerText::HomePaused);
	MenuState.bShowScore = true;
	MenuState.ScoreWhite = GM->ScoreWhite;
	MenuState.ScoreBlack = GM->ScoreBlack;
	MenuState.bPlayerIsWhite = (GM->PlayerTeam == EUwhTeam::White);
	MenuState.ScoreAnchor = FVector2D(AreaLeft, TitleBottom + 16.f * PointPx);

	const bool bArmed = FPlatformTime::Seconds() <= EndGameArmedUntil;
	FSnorkelerMenuItem EndItem;
	EndItem.Style = ESnorkelerMenuItemStyle::Danger;
	EndItem.Label = SnkText(bArmed ? ESnorkelerText::HomeEndGameArmed : ESnorkelerText::HomeEndGame);
	EndItem.Detail = bArmed ? FString(SnkText(ESnorkelerText::HomeEndGameArmedDetail)) : FString();
	EndItem.Action = SnorkelerMenuAction_EndGame;
	EndItem.bCurrent = bArmed;
	EndItem.HalfSize = FVector2D(ColumnW * 0.5f, 22.f * PointPx);
	const float SettingsTop = static_cast<float>(SettingsRow.Centre.Y) - RowH * 0.5f;
	EndItem.Centre = FVector2D(ColumnCentreX, SettingsTop - 12.f * PointPx - static_cast<float>(EndItem.HalfSize.Y));

	FSnorkelerMenuItem Resume;
	Resume.Style = ESnorkelerMenuItemStyle::Primary;
	Resume.Label = SnkText(ESnorkelerText::HomeResume);
	Resume.Action = SnorkelerMenuAction_Resume;
	Resume.HalfSize = FVector2D(ColumnW * 0.5f, 26.f * PointPx);
	Resume.Centre = FVector2D(ColumnCentreX, EndItem.Centre.Y - EndItem.HalfSize.Y - 8.f * PointPx - Resume.HalfSize.Y);
	MenuState.Items.Add(Resume);
	MenuState.Items.Add(EndItem);
}

void ASnorkelerPlayerController::UpdateSettingsLayout(int32 SizeX, int32 SizeY)
{
	const float PointPx = GetPointScale(SizeX, SizeY);
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	ResetMenuPage(PointPx);
	// The header's right-hand end holds the LANGUAGE chip, so the "changes apply" / keys note moves down
	// beside the VENUE heading.
	float CursorY = AddMenuHeader(SnkText(ESnorkelerText::HomeGameSettings), FString(), SizeX, SizeY);

	auto PresetLabelForChip = [](UwhGraphics::Preset P) -> const TCHAR*
	{
		switch (P)
		{
		case UwhGraphics::Preset::Low:    return SnkText(ESnorkelerText::GraphicsPresetLow);
		case UwhGraphics::Preset::Medium: return SnkText(ESnorkelerText::GraphicsPresetMedium);
		case UwhGraphics::Preset::High:   return SnkText(ESnorkelerText::GraphicsPresetHigh);
		case UwhGraphics::Preset::Ultra:  return SnkText(ESnorkelerText::GraphicsPresetUltra);
		case UwhGraphics::Preset::Custom: return SnkText(ESnorkelerText::GraphicsPresetCustom);
		case UwhGraphics::Preset::Auto:
		default:                          return SnkText(ESnorkelerText::GraphicsPresetAuto);
		}
	};

	// LANGUAGE and GRAPHICS chips at the right-hand end of the header (same 44 pt height & vertical centre as BACK).
	const float ChipHalfW = 78.f * PointPx;
	const float ChipGap = 8.f * PointPx;
	const float HeaderMidY = Safe.Top + 26.f * PointPx;
	const float RightEdge = static_cast<float>(SizeX) - Safe.Right;

	const ESnorkelerLanguage LanguageNow = USnorkelerLocalization::GetLanguage();
	FSnorkelerMenuItem LanguageRow;
	LanguageRow.Style = ESnorkelerMenuItemStyle::Row;
	LanguageRow.Label = SnkText(ESnorkelerText::SettingsLanguage);
	LanguageRow.Detail = USnorkelerLocalization::GetLanguageName(LanguageNow, LanguageNow);
	LanguageRow.Action = SnorkelerMenuAction_OpenLanguage;
	LanguageRow.HalfSize = FVector2D(ChipHalfW, 22.f * PointPx);
	LanguageRow.Centre = FVector2D(RightEdge - ChipHalfW, HeaderMidY);

	const UwhGraphics::Preset GraphicsPresetNow = USnorkelerGraphicsSettings::GetEffectivePreset(GetWorld());
	FSnorkelerMenuItem GraphicsRow;
	GraphicsRow.Style = ESnorkelerMenuItemStyle::Row;
	GraphicsRow.Label = SnkText(ESnorkelerText::SettingsGraphics);
	GraphicsRow.Detail = PresetLabelForChip(GraphicsPresetNow);
	GraphicsRow.Action = SnorkelerMenuAction_OpenGraphics;
	GraphicsRow.HalfSize = FVector2D(ChipHalfW, 22.f * PointPx);
	GraphicsRow.Centre = FVector2D(LanguageRow.Centre.X - ChipHalfW * 2.f - ChipGap, HeaderMidY);

	MenuState.Items.Add(GraphicsRow);
	MenuState.Items.Add(LanguageRow);
	// The title stops short of the leftmost header chip.
	MenuState.TitleMaxWidth = FMath::Max(40.f * PointPx,
		static_cast<float>(GraphicsRow.Centre.X - GraphicsRow.HalfSize.X - MenuState.TitleAnchor.X) - 16.f * PointPx);

	const ASnorkelerVenue* VenueNow = GetVenueActor();
	const EUwhVenue VenueInUse = VenueNow ? VenueNow->GetVenue() : ASnorkelerVenue::LoadSavedVenue();

	const float AreaLeft = Safe.Left;
	const float AreaBottom = static_cast<float>(SizeY) - Safe.Bottom;
	const float AreaWidth = static_cast<float>(SizeX) - Safe.Right - AreaLeft;
	const float Gap = 12.f * PointPx;
	const float HeadingH = 18.f * PointPx;

	// Venue row first, the GAME SPEED slider (no heading of its own) along the bottom, and the formation row
	// takes what is left (the dot diagrams like the height).
	const float SpeedH = 52.f * PointPx;
	// The SIGNAL row (docs/signals.md) sits between the formation dots and the speed slider.
	const float SignalH = 44.f * PointPx;
	const float Available = AreaBottom - CursorY - HeadingH * 2.f - Gap * 3.f - SpeedH - SignalH;
	const float VenueH = FMath::Clamp(Available * 0.48f, 84.f * PointPx, 118.f * PointPx);
	const float FormationH = FMath::Max(60.f * PointPx, Available - VenueH);

	// --- VENUE: choosing one applies it at once (the dimmed world behind the menu changes); the page stays.
	const ASnorkelerGameMode* GMForHeader = GetWorld() ? GetWorld()->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const bool bMatchRunningForSettings = GMForHeader && !GMForHeader->IsAwaitingSetup();
	FSnorkelerMenuHeading VenueHeading;
	VenueHeading.Text = SnkText(ESnorkelerText::SettingsVenue);
	VenueHeading.Detail = SnkText(bTouchControlsEnabled
		? (bMatchRunningForSettings ? ESnorkelerText::MenuChangesApplyCourtNext : ESnorkelerText::MenuChangesApply)
		: ESnorkelerText::SettingsKeys);
	VenueHeading.Anchor = FVector2D(AreaLeft, CursorY + 8.f * PointPx);
	MenuState.Headings.Add(VenueHeading);
	CursorY += HeadingH;

	const int32 VenueCount = static_cast<int32>(EUwhVenue::Count);
	const float VenueGap = 8.f * PointPx;
	const float VenueW = (AreaWidth - VenueGap * (VenueCount - 1)) / VenueCount;
	for (int32 Index = 0; Index < VenueCount; ++Index)
	{
		const EUwhVenue TileVenue = static_cast<EUwhVenue>(Index);
		FSnorkelerMenuItem Item;
		Item.Style = ESnorkelerMenuItemStyle::ChoiceTile;
		Item.Art = ESnorkelerMenuArt::Venue;
		Item.ArtValue = Index;
		Item.Label = ASnorkelerVenue::GetVenueLabel(TileVenue);
		Item.Detail = ASnorkelerVenue::GetVenueDetail(TileVenue);
		Item.Action = SnorkelerMenuAction_VenueFirst + Index;
		Item.bCurrent = (TileVenue == VenueInUse);
		Item.Badge = SnkText(ESnorkelerText::MenuCurrent);
		Item.HalfSize = FVector2D(VenueW * 0.5f, VenueH * 0.5f);
		Item.Centre = FVector2D(AreaLeft + VenueW * 0.5f + Index * (VenueW + VenueGap), CursorY + VenueH * 0.5f);
		MenuState.Items.Add(Item);
	}
	CursorY += VenueH + Gap;

	// --- FORMATION (docs/player_profile.md): the shape the player's own team plays in 3 v 3 and 6 v 6, drawn
	// as dots. Choosing one saves it and, in a running 3 v 3 / 6 v 6, re-shapes the team at once.
	FSnorkelerMenuHeading FormationHeading;
	FormationHeading.Text = SnkText(ESnorkelerText::SettingsFormation);
	FormationHeading.Detail = SnkText(ESnorkelerText::SettingsFormationDetail);
	FormationHeading.Anchor = FVector2D(AreaLeft, CursorY + 8.f * PointPx);
	MenuState.Headings.Add(FormationHeading);
	CursorY += HeadingH;

	const EUwhFormation FormationPreferred = USnorkelerPlayerProfile::GetPreferredFormation();
	const int32 FormationCount = USnorkelerPlayerProfile::GetFormationCount();
	const float FormationGap = 10.f * PointPx;
	const float FormationW = (AreaWidth - FormationGap * (FormationCount - 1)) / FormationCount;
	for (int32 Index = 0; Index < FormationCount; ++Index)
	{
		const EUwhFormation TileFormation = static_cast<EUwhFormation>(Index);
		FSnorkelerMenuItem Item;
		Item.Style = ESnorkelerMenuItemStyle::ChoiceTile;
		Item.Art = ESnorkelerMenuArt::Formation;
		Item.ArtValue = Index;
		Item.Label = USnorkelerPlayerProfile::GetFormationLabel(TileFormation);
		Item.Action = SnorkelerMenuAction_FormationFirst + Index;
		Item.bCurrent = (TileFormation == FormationPreferred);
		Item.Badge = SnkText(ESnorkelerText::MenuCurrent);
		Item.HalfSize = FVector2D(FormationW * 0.5f, FormationH * 0.5f);
		Item.Centre = FVector2D(AreaLeft + FormationW * 0.5f + Index * (FormationW + FormationGap), CursorY + FormationH * 0.5f);
		MenuState.Items.Add(Item);
	}
	CursorY += FormationH + Gap;

	// --- POOL (50 m / 25 m), COURT (25x15 m standard / 21x12 m club) and SIGNAL (buzzer / pipe) on the 44 pt row.
	const float TriW = (AreaWidth - 2.f * Gap) / 3.f;
	const ASnorkelerGameMode* GMForCourt = GetWorld() ? GetWorld()->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const EUwhPoolSize PoolChosen = GMForCourt ? GMForCourt->GetPendingPoolSize() : ASnorkelerGameMode::LoadSavedPoolSize();
	const bool bPoolPendingNextGame = GMForCourt && GMForCourt->HasPendingPoolSizeChange();
	const FString BasePoolLabel = SnkText(PoolChosen == EUwhPoolSize::Pool25m ? ESnorkelerText::Pool25m : ESnorkelerText::Pool50m);

	FSnorkelerMenuItem PoolRow;
	PoolRow.Style = ESnorkelerMenuItemStyle::Row;
	PoolRow.Label = SnkText(ESnorkelerText::SettingsPool);
	PoolRow.Detail = bPoolPendingNextGame
		? USnorkelerLocalization::Format(ESnorkelerText::CourtNextGame, { BasePoolLabel })
		: BasePoolLabel;
	PoolRow.Action = SnorkelerMenuAction_Pool;
	PoolRow.bCurrent = (PoolChosen == EUwhPoolSize::Pool25m);
	PoolRow.HalfSize = FVector2D(TriW * 0.5f, SignalH * 0.5f);
	PoolRow.Centre = FVector2D(AreaLeft + TriW * 0.5f, CursorY + SignalH * 0.5f);
	MenuState.Items.Add(PoolRow);

	const bool bPool25mLocked = (PoolChosen == EUwhPoolSize::Pool25m);
	const EUwhCourtSize CourtChosen = bPool25mLocked
		? EUwhCourtSize::Club
		: (GMForCourt ? GMForCourt->GetPendingCourtSize() : ASnorkelerGameMode::LoadSavedCourtSize());
	const bool bCourtPendingNextGame = GMForCourt && GMForCourt->HasPendingCourtSizeChange();
	const FString BaseCourtLabel = bPool25mLocked
		? SnkText(ESnorkelerText::Pool25mClubOnly)
		: SnkText(CourtChosen == EUwhCourtSize::Club ? ESnorkelerText::CourtClub : ESnorkelerText::CourtStandard);

	FSnorkelerMenuItem CourtRow;
	CourtRow.Style = ESnorkelerMenuItemStyle::Row;
	CourtRow.Label = SnkText(ESnorkelerText::SettingsCourt);
	CourtRow.Detail = bCourtPendingNextGame
		? USnorkelerLocalization::Format(ESnorkelerText::CourtNextGame, { BaseCourtLabel })
		: BaseCourtLabel;
	CourtRow.Action = SnorkelerMenuAction_Court;
	CourtRow.bCurrent = (!bPool25mLocked && CourtChosen == EUwhCourtSize::Club);
	CourtRow.HalfSize = FVector2D(TriW * 0.5f, SignalH * 0.5f);
	CourtRow.Centre = FVector2D(AreaLeft + TriW + Gap + TriW * 0.5f, CursorY + SignalH * 0.5f);
	MenuState.Items.Add(CourtRow);

	const EUwhSignalMode SignalNow = USnorkelerSettings::GetSignalMode();
	FSnorkelerMenuItem SignalRow;
	SignalRow.Style = ESnorkelerMenuItemStyle::Row;
	SignalRow.Label = SnkText(ESnorkelerText::SettingsSignal);
	SignalRow.Detail = USnorkelerSettings::GetSignalModeLabel(SignalNow);
	SignalRow.Action = SnorkelerMenuAction_Signal;
	SignalRow.HalfSize = FVector2D(TriW * 0.5f, SignalH * 0.5f);
	SignalRow.Centre = FVector2D(AreaLeft + 2.f * (TriW + Gap) + TriW * 0.5f, CursorY + SignalH * 0.5f);
	MenuState.Items.Add(SignalRow);
	CursorY += SignalH + Gap;

	// --- GAME SPEED (slow motion): x0.25 .. x1.50 of the normal speed, as the world's time dilation. Dragging
	// applies it at once (behind the setup menu the pool visibly slows; over a paused game it takes hold on
	// RESUME) and letting go saves it. Tapping the label / value on the left puts it back to x1.
	const float SpeedNow = USnorkelerPlayerProfile::GetGameSpeed();
	FSnorkelerMenuItem SpeedItem;
	SpeedItem.Style = ESnorkelerMenuItemStyle::Slider;
	SpeedItem.Label = SnkText(ESnorkelerText::SettingsGameSpeed);
	SpeedItem.Detail = USnorkelerPlayerProfile::GetGameSpeedLabel(SpeedNow);
	SpeedItem.Action = SnorkelerMenuAction_GameSpeed;
	SpeedItem.bCurrent = !FMath::IsNearlyEqual(SpeedNow, 1.f, 0.001f);
	SpeedItem.SliderValue = SpeedNow;
	SpeedItem.SliderMin = USnorkelerPlayerProfile::GetMinGameSpeed();
	SpeedItem.SliderMax = USnorkelerPlayerProfile::GetMaxGameSpeed();
	SpeedItem.SliderMarkStep = 0.25f;
	SpeedItem.HalfSize = FVector2D(AreaWidth * 0.5f, SpeedH * 0.5f);
	SpeedItem.Centre = FVector2D(AreaLeft + AreaWidth * 0.5f, CursorY + SpeedH * 0.5f);
	SpeedItem.SliderTrackLeft = AreaLeft + 176.f * PointPx;
	SpeedItem.SliderTrackRight = AreaLeft + AreaWidth - 28.f * PointPx;
	MenuState.Items.Add(SpeedItem);
}

void ASnorkelerPlayerController::UpdateLanguageLayout(int32 SizeX, int32 SizeY)
{
	const float PointPx = GetPointScale(SizeX, SizeY);
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	ResetMenuPage(PointPx);
	const bool bChosen = USnorkelerLocalization::HasChosenLanguage();
	ESnorkelerText NoteText = ESnorkelerText::LanguageKeys;
	if (bTouchControlsEnabled)
	{
		NoteText = bChosen ? ESnorkelerText::MenuChangesApply : ESnorkelerText::LanguageFollowingDevice;
	}
	float CursorY = AddMenuHeader(SnkText(ESnorkelerText::SettingsLanguage), SnkText(NoteText), SizeX, SizeY) + 8.f * PointPx;

	const float AreaLeft = Safe.Left;
	const float AreaBottom = static_cast<float>(SizeY) - Safe.Bottom;
	const float AreaWidth = static_cast<float>(SizeX) - Safe.Right - AreaLeft;
	const float Gap = 12.f * PointPx;

	// Two rows of five. Each tile names its language in that language, and underneath in the language the
	// menu is in now, so a player who lands in a language they cannot read still finds their own. Choosing
	// one applies it at once (the page redraws in it) and remembers it; the page stays open.
	const int32 LanguageCount = static_cast<int32>(ESnorkelerLanguage::Count);
	const int32 Columns = 5;
	const int32 Rows = (LanguageCount + Columns - 1) / Columns;
	const float TileW = (AreaWidth - Gap * (Columns - 1)) / Columns;
	const float TileH = FMath::Clamp((AreaBottom - CursorY - Gap * (Rows - 1)) / Rows, 56.f * PointPx, 130.f * PointPx);
	const ESnorkelerLanguage LanguageNow = USnorkelerLocalization::GetLanguage();
	for (int32 Index = 0; Index < LanguageCount; ++Index)
	{
		const ESnorkelerLanguage TileLanguage = static_cast<ESnorkelerLanguage>(Index);
		FSnorkelerMenuItem Item;
		Item.Style = ESnorkelerMenuItemStyle::ChoiceTile;
		Item.Label = USnorkelerLocalization::GetNativeLabel(TileLanguage);
		Item.Detail = USnorkelerLocalization::GetLanguageName(TileLanguage, LanguageNow);
		Item.Action = SnorkelerMenuAction_LanguageFirst + Index;
		Item.bCurrent = (TileLanguage == LanguageNow);
		Item.Badge = SnkText(ESnorkelerText::MenuCurrent);
		Item.HalfSize = FVector2D(TileW * 0.5f, TileH * 0.5f);
		Item.Centre = FVector2D(AreaLeft + TileW * 0.5f + (Index % Columns) * (TileW + Gap),
			CursorY + TileH * 0.5f + (Index / Columns) * (TileH + Gap));
		MenuState.Items.Add(Item);
	}
}

void ASnorkelerPlayerController::UpdateGraphicsLayout(int32 SizeX, int32 SizeY)
{
	const float PointPx = GetPointScale(SizeX, SizeY);
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	ResetMenuPage(PointPx);

	const UWorld* World = GetWorld();
	const UwhGraphics::Platform Plat = USnorkelerGraphicsSettings::GetCurrentPlatform(World);
	const bool bPhone = UwhGraphics::IsPhone(Plat);
	const UwhGraphics::Preset EffPreset = USnorkelerGraphicsSettings::GetEffectivePreset(World);
	const UwhGraphics::Settings Active = USnorkelerGraphicsSettings::GetActiveSettings(World);

	float CursorY = AddMenuHeader(SnkText(ESnorkelerText::SettingsGraphics), GraphicsPerfReadout, SizeX, SizeY) + 4.f * PointPx;

	const float AreaLeft = Safe.Left;
	const float AreaBottom = static_cast<float>(SizeY) - Safe.Bottom;
	const float AreaWidth = static_cast<float>(SizeX) - Safe.Right - AreaLeft;
	const float Gap = 10.f * PointPx;
	const float HeadingH = 16.f * PointPx;

	// --- Row 1: PRESETS (ChoiceTiles, with CURRENT pill; CUSTOM shown on heading when a toggle differs) ---
	FSnorkelerMenuHeading PresetHeading;
	PresetHeading.Text = SnkText(ESnorkelerText::GraphicsPresetHeading);
	if (EffPreset == UwhGraphics::Preset::Custom)
	{
		PresetHeading.Detail = SnkText(ESnorkelerText::GraphicsPresetCustom);
	}
	else
	{
		PresetHeading.Detail = SnkText((bTouchControlsEnabled || bPhone) ? ESnorkelerText::MenuChangesApply : ESnorkelerText::GraphicsKeys);
	}
	PresetHeading.Anchor = FVector2D(AreaLeft, CursorY + 7.f * PointPx);
	MenuState.Headings.Add(PresetHeading);
	CursorY += HeadingH;

	const bool bConfirmPending = !bPhone && USnorkelerGraphicsSettings::IsResolutionConfirmPending();
	const float SliderH = 52.f * PointPx;
	const float RowH = (bPhone ? 52.f : 48.f) * PointPx;
	const float BenchRowH = 44.f * PointPx;
	const float ConfirmH = bConfirmPending ? (44.f * PointPx + Gap) : 0.f;
	const float RowsBelowPresets = bPhone
		? (Gap + SliderH + Gap + RowH)
		: (Gap + SliderH + Gap + RowH + Gap + RowH + Gap + BenchRowH + ConfirmH);
	const float PresetH = FMath::Clamp(AreaBottom - CursorY - RowsBelowPresets, 58.f * PointPx, bPhone ? 88.f * PointPx : 82.f * PointPx);

	auto PresetShortText = [](UwhGraphics::Preset P) -> const TCHAR*
	{
		switch (P)
		{
		case UwhGraphics::Preset::Low:    return SnkText(ESnorkelerText::GraphicsValLow);
		case UwhGraphics::Preset::Medium: return SnkText(ESnorkelerText::GraphicsValMedium);
		case UwhGraphics::Preset::High:   return SnkText(ESnorkelerText::GraphicsValHigh);
		default:                          return SnkText(ESnorkelerText::GraphicsValUltra);
		}
	};

	struct FPresetTile { UwhGraphics::Preset PresetVal; ESnorkelerText Label; int32 Action; };
	TArray<FPresetTile, TInlineAllocator<5>> Presets;
	Presets.Add({ UwhGraphics::Preset::Auto,   ESnorkelerText::GraphicsPresetAuto,   SnorkelerMenuAction_GraphicsPresetAuto });
	Presets.Add({ UwhGraphics::Preset::Low,    ESnorkelerText::GraphicsPresetLow,    SnorkelerMenuAction_GraphicsPresetLow });
	Presets.Add({ UwhGraphics::Preset::Medium, ESnorkelerText::GraphicsPresetMedium, SnorkelerMenuAction_GraphicsPresetMedium });
	Presets.Add({ UwhGraphics::Preset::High,   ESnorkelerText::GraphicsPresetHigh,   SnorkelerMenuAction_GraphicsPresetHigh });
	if (!bPhone)
	{
		Presets.Add({ UwhGraphics::Preset::Ultra, ESnorkelerText::GraphicsPresetUltra, SnorkelerMenuAction_GraphicsPresetUltra });
	}

	const float PresetW = (AreaWidth - Gap * (Presets.Num() - 1)) / Presets.Num();
	for (int32 Index = 0; Index < Presets.Num(); ++Index)
	{
		FSnorkelerMenuItem Item;
		Item.Style = ESnorkelerMenuItemStyle::ChoiceTile;
		Item.Label = SnkText(Presets[Index].Label);
		if (Presets[Index].PresetVal == UwhGraphics::Preset::Auto)
		{
			if (bPhone)
			{
				Item.Detail = SnkText(ESnorkelerText::GraphicsAutoPhoneDetail);
			}
			else if (USnorkelerGraphicsSettings::IsPcEditorOrPie(World))
			{
				Item.Detail = SnkText(ESnorkelerText::GraphicsAutoEditorDetail);
			}
			else if (USnorkelerGraphicsSettings::HasValidPcBenchmark()
				|| USnorkelerGraphicsSettings::DidPcBenchmarkFallbackHigh()
				|| USnorkelerGraphicsSettings::GetDefaultQualityCvar() >= 0)
			{
				const UwhGraphics::Preset Picked = USnorkelerGraphicsSettings::GetPcAutoResolvedPreset(World);
				Item.Detail = USnorkelerLocalization::Format(ESnorkelerText::GraphicsAutoPickedDetail, { PresetShortText(Picked) });
			}
			else
			{
				Item.Detail = SnkText(ESnorkelerText::GraphicsAutoPcDetail);
			}
		}
		Item.Action = Presets[Index].Action;
		Item.bCurrent = (EffPreset == Presets[Index].PresetVal);
		Item.Badge = SnkText(ESnorkelerText::MenuCurrent);
		Item.HalfSize = FVector2D(PresetW * 0.5f, PresetH * 0.5f);
		Item.Centre = FVector2D(AreaLeft + PresetW * 0.5f + Index * (PresetW + Gap), CursorY + PresetH * 0.5f);
		MenuState.Items.Add(Item);
	}
	CursorY += PresetH + Gap;

	// --- Row 2: SLIDERS (PC: RENDER SCALE + FRAME RATE; Phone: FRAME RATE only; #28 owns live phone resize) ---
	const TArray<int32> Rates = USnorkelerGraphicsSettings::GetSupportedFrameRates(World);
	int32 RateIdx = 0;
	int32 BestRateDiff = MAX_int32;
	for (int32 i = 0; i < Rates.Num(); ++i)
	{
		if (Rates[i] == Active.FrameCap) { RateIdx = i; BestRateDiff = 0; break; }
		const int32 Diff = (Active.FrameCap == 0 || Rates[i] == 0) ? 10000 : FMath::Abs(Rates[i] - Active.FrameCap);
		if (Diff < BestRateDiff) { BestRateDiff = Diff; RateIdx = i; }
	}
	const FString FpsValText = (Active.FrameCap <= 0)
		? FString(SnkText(ESnorkelerText::GraphicsFrameRateDisplay))
		: FString::Printf(TEXT("%d FPS"), Active.FrameCap);

	auto MakeFrameRateSlider = [&](float LeftX, float Width)
	{
		FSnorkelerMenuItem FpsItem;
		FpsItem.Style = ESnorkelerMenuItemStyle::Slider;
		FpsItem.Label = SnkText(ESnorkelerText::GraphicsFrameRate);
		FpsItem.SliderValueText = FpsValText;
		FpsItem.Action = SnorkelerMenuAction_GraphicsFrameRate;
		FpsItem.bCurrent = (EffPreset == UwhGraphics::Preset::Custom);
		FpsItem.SliderValue = static_cast<float>(RateIdx);
		FpsItem.SliderMin = 0.f;
		FpsItem.SliderMax = static_cast<float>(FMath::Max(1, Rates.Num() - 1));
		FpsItem.SliderAnchorValue = 0.f;
		for (int32 Rate : Rates)
		{
			FpsItem.SliderMarkLabels.Add(Rate <= 0
				? FString(SnkText(ESnorkelerText::GraphicsFrameRateMax))
				: FString::Printf(TEXT("%d"), Rate));
		}
		FpsItem.HalfSize = FVector2D(Width * 0.5f, SliderH * 0.5f);
		FpsItem.Centre = FVector2D(LeftX + Width * 0.5f, CursorY + SliderH * 0.5f);
		const float LabelRoom = FMath::Min(156.f * PointPx, Width * 0.42f);
		FpsItem.SliderTrackLeft = LeftX + LabelRoom;
		FpsItem.SliderTrackRight = LeftX + Width - 20.f * PointPx;
		MenuState.Items.Add(FpsItem);
	};

	if (bPhone)
	{
		MakeFrameRateSlider(AreaLeft, AreaWidth);
	}
	else
	{
		const float HalfW = (AreaWidth - Gap) * 0.5f;
		FSnorkelerMenuItem ScaleItem;
		ScaleItem.Style = ESnorkelerMenuItemStyle::Slider;
		ScaleItem.Label = SnkText(ESnorkelerText::GraphicsRenderScale);
		ScaleItem.SliderValueText = FString::Printf(TEXT("%d%%"), FMath::RoundToInt(Active.ScreenPercentage));
		ScaleItem.Action = SnorkelerMenuAction_GraphicsRenderScale;
		ScaleItem.bCurrent = !FMath::IsNearlyEqual(Active.ScreenPercentage, 100.f, 0.5f);
		ScaleItem.SliderValue = FMath::Clamp(Active.ScreenPercentage, 50.f, 100.f);
		ScaleItem.SliderMin = 50.f;
		ScaleItem.SliderMax = 100.f;
		ScaleItem.SliderAnchorValue = 50.f;
		ScaleItem.SliderMarkLabels = { TEXT("50%"), TEXT("75%"), TEXT("100%") };
		ScaleItem.HalfSize = FVector2D(HalfW * 0.5f, SliderH * 0.5f);
		ScaleItem.Centre = FVector2D(AreaLeft + HalfW * 0.5f, CursorY + SliderH * 0.5f);
		const float LabelRoom = FMath::Min(156.f * PointPx, HalfW * 0.42f);
		ScaleItem.SliderTrackLeft = AreaLeft + LabelRoom;
		ScaleItem.SliderTrackRight = AreaLeft + HalfW - 20.f * PointPx;
		MenuState.Items.Add(ScaleItem);

		MakeFrameRateSlider(AreaLeft + HalfW + Gap, HalfW);
	}
	CursorY += SliderH + Gap;

	// --- Row 3: Core toggles (Phone: SHADOWS, PLAYER DETAIL, SCENERY; PC adds WATER) ---
	auto QualityLevelText = [](int32 Level) -> const TCHAR*
	{
		switch (Level)
		{
		case 0: return SnkText(ESnorkelerText::GraphicsOff);
		case 1: return SnkText(ESnorkelerText::GraphicsValLow);
		case 2: return SnkText(ESnorkelerText::GraphicsValHigh);
		default: return SnkText(ESnorkelerText::GraphicsValUltra);
		}
	};
	auto DetailLevelText = [](float Mult) -> const TCHAR*
	{
		if (Mult <= 0.625f) { return SnkText(ESnorkelerText::GraphicsValLow); }
		if (Mult <= 0.875f) { return SnkText(ESnorkelerText::GraphicsValMedium); }
		if (Mult <= 1.25f)  { return SnkText(ESnorkelerText::GraphicsValHigh); }
		return SnkText(ESnorkelerText::GraphicsValUltra);
	};

	struct FToggleChip { FString Label; FString Value; int32 Action; };
	TArray<FToggleChip, TInlineAllocator<5>> Row3;
	Row3.Add({ SnkText(ESnorkelerText::GraphicsShadows), QualityLevelText(Active.ShadowQuality), SnorkelerMenuAction_GraphicsShadows });
	if (!bPhone)
	{
		Row3.Add({ SnkText(ESnorkelerText::GraphicsWater),
			SnkText(Active.Water == UwhGraphics::WaterQuality::Full ? ESnorkelerText::GraphicsFull : ESnorkelerText::GraphicsSimple),
			SnorkelerMenuAction_GraphicsWater });
	}
	Row3.Add({ SnkText(ESnorkelerText::GraphicsPlayerDetail), DetailLevelText(Active.PawnDetailMultiplier), SnorkelerMenuAction_GraphicsPlayerDetail });
	Row3.Add({ SnkText(ESnorkelerText::GraphicsScenery),
		SnkText(Active.Scenery == UwhGraphics::SceneryQuality::Minimal ? ESnorkelerText::GraphicsMinimal : ESnorkelerText::GraphicsFull),
		SnorkelerMenuAction_GraphicsScenery });

	const float Row3W = (AreaWidth - Gap * (Row3.Num() - 1)) / Row3.Num();
	for (int32 i = 0; i < Row3.Num(); ++i)
	{
		FSnorkelerMenuItem Item;
		Item.Style = ESnorkelerMenuItemStyle::Row;
		Item.Label = Row3[i].Label;
		Item.Detail = Row3[i].Value;
		Item.Action = Row3[i].Action;
		Item.HalfSize = FVector2D(Row3W * 0.5f, RowH * 0.5f);
		Item.Centre = FVector2D(AreaLeft + Row3W * 0.5f + i * (Row3W + Gap), CursorY + RowH * 0.5f);
		MenuState.Items.Add(Item);
	}
	CursorY += RowH + Gap;

	// --- Row 4 (PC only): LUMEN, ANTI-ALIASING, VSYNC, WINDOW MODE, RESOLUTION ---
	if (!bPhone)
	{
		const bool bLumenOn = (Active.GlobalIlluminationQuality > 0 || Active.ReflectionQuality > 0);
		const FString AaText = (Active.AntiAliasingQuality <= 0)
			? FString(SnkText(ESnorkelerText::GraphicsOff))
			: ((Active.AntiAliasingQuality == 1) ? FString(TEXT("FXAA")) : FString(TEXT("TSR")));
		const bool bVSync = USnorkelerGraphicsSettings::GetVSyncEnabled();
		const EWindowMode::Type WinMode = USnorkelerGraphicsSettings::GetWindowMode();
		const TCHAR* WinModeText = SnkText(ESnorkelerText::GraphicsWindowed);
		if (WinMode == EWindowMode::Fullscreen)              { WinModeText = SnkText(ESnorkelerText::GraphicsWindowFullscreen); }
		else if (WinMode == EWindowMode::WindowedFullscreen) { WinModeText = SnkText(ESnorkelerText::GraphicsWindowBorderless); }
		const FIntPoint CurRes = USnorkelerGraphicsSettings::GetScreenResolution();
		const FString ResText = FString::Printf(TEXT("%dx%d"), CurRes.X, CurRes.Y);

		TArray<FToggleChip, TInlineAllocator<5>> Row4;
		Row4.Add({ SnkText(ESnorkelerText::GraphicsLumen), SnkText(bLumenOn ? ESnorkelerText::GraphicsOn : ESnorkelerText::GraphicsOff), SnorkelerMenuAction_GraphicsLumen });
		Row4.Add({ SnkText(ESnorkelerText::GraphicsAntiAliasing), AaText, SnorkelerMenuAction_GraphicsAntiAliasing });
		Row4.Add({ SnkText(ESnorkelerText::GraphicsVSync), SnkText(bVSync ? ESnorkelerText::GraphicsOn : ESnorkelerText::GraphicsOff), SnorkelerMenuAction_GraphicsVSync });
		Row4.Add({ SnkText(ESnorkelerText::GraphicsWindowMode), WinModeText, SnorkelerMenuAction_GraphicsWindowMode });
		Row4.Add({ SnkText(ESnorkelerText::GraphicsResolution), ResText, SnorkelerMenuAction_GraphicsResolution });

		const float Row4W = (AreaWidth - Gap * (Row4.Num() - 1)) / Row4.Num();
		for (int32 i = 0; i < Row4.Num(); ++i)
		{
			FSnorkelerMenuItem Item;
			Item.Style = ESnorkelerMenuItemStyle::Row;
			Item.Label = Row4[i].Label;
			Item.Detail = Row4[i].Value;
			Item.Action = Row4[i].Action;
			Item.HalfSize = FVector2D(Row4W * 0.5f, RowH * 0.5f);
			Item.Centre = FVector2D(AreaLeft + Row4W * 0.5f + i * (Row4W + Gap), CursorY + RowH * 0.5f);
			MenuState.Items.Add(Item);
		}
		CursorY += RowH + Gap;

		// --- Row 5 (PC standalone/game only; hidden in editor/PIE where benchmarks never run): RERUN BENCHMARK ---
		if (!USnorkelerGraphicsSettings::IsPcEditorOrPie(World))
		{
			FSnorkelerMenuItem BenchItem;
			BenchItem.Style = ESnorkelerMenuItemStyle::Row;
			BenchItem.Label = SnkText(ESnorkelerText::GraphicsRerunBenchmark);
			BenchItem.Action = SnorkelerMenuAction_GraphicsRerunBenchmark;
			if (bGraphicsBenchmarkPending)
			{
				BenchItem.Detail = SnkText(ESnorkelerText::GraphicsBenchmarkMeasuring);
				BenchItem.bCurrent = true;
			}
			else if (USnorkelerGraphicsSettings::DidPcBenchmarkFallbackHigh())
			{
				BenchItem.Detail = SnkText(ESnorkelerText::GraphicsBenchmarkFailed);
			}
			else if (USnorkelerGraphicsSettings::HasValidPcBenchmark())
			{
				const UwhGraphics::Preset Picked = USnorkelerGraphicsSettings::GetPcAutoResolvedPreset(World);
				BenchItem.Detail = USnorkelerLocalization::Format(ESnorkelerText::GraphicsAutoPickedDetail, { PresetShortText(Picked) });
			}
			else
			{
				BenchItem.Detail = SnkText(ESnorkelerText::GraphicsAutoPcDetail);
			}
			BenchItem.HalfSize = FVector2D(AreaWidth * 0.5f, BenchRowH * 0.5f);
			BenchItem.Centre = FVector2D(AreaLeft + AreaWidth * 0.5f, CursorY + BenchRowH * 0.5f);
			MenuState.Items.Add(BenchItem);
			CursorY += BenchRowH + Gap;
		}

		if (bConfirmPending)
		{
			const float BtnW = (AreaWidth - Gap) * 0.5f;
			const float BtnH = 44.f * PointPx;
			const int32 SecLeft = FMath::Max(1, FMath::CeilToInt(USnorkelerGraphicsSettings::GetResolutionConfirmRemainingSeconds()));

			FSnorkelerMenuItem KeepBtn;
			KeepBtn.Style = ESnorkelerMenuItemStyle::Primary;
			KeepBtn.Label = SnkText(ESnorkelerText::GraphicsKeepResolution);
			KeepBtn.Action = SnorkelerMenuAction_GraphicsConfirmResolution;
			KeepBtn.HalfSize = FVector2D(BtnW * 0.5f, BtnH * 0.5f);
			KeepBtn.Centre = FVector2D(AreaLeft + BtnW * 0.5f, CursorY + BtnH * 0.5f);
			MenuState.Items.Add(KeepBtn);

			FSnorkelerMenuItem RevertBtn;
			RevertBtn.Style = ESnorkelerMenuItemStyle::Danger;
			RevertBtn.bCurrent = true;
			RevertBtn.Label = USnorkelerLocalization::Format(ESnorkelerText::GraphicsRevertResolution, { SecLeft });
			RevertBtn.Action = SnorkelerMenuAction_GraphicsRevertResolution;
			RevertBtn.HalfSize = FVector2D(BtnW * 0.5f, BtnH * 0.5f);
			RevertBtn.Centre = FVector2D(AreaLeft + BtnW + Gap + BtnW * 0.5f, CursorY + BtnH * 0.5f);
			MenuState.Items.Add(RevertBtn);
		}
	}
}

void ASnorkelerPlayerController::UpdatePlayerLayout(int32 SizeX, int32 SizeY)
{
	const float PointPx = GetPointScale(SizeX, SizeY);
	const FSnorkelerSafeArea Safe = GetUiSafeArea(SizeX, SizeY);
	ResetMenuPage(PointPx);
	float CursorY = AddMenuHeader(SnkText(ESnorkelerText::HomePlayer),
		SnkText(bTouchControlsEnabled ? ESnorkelerText::MenuChangesApply : ESnorkelerText::PlayerKeys),
		SizeX, SizeY);

	const float AreaLeft = Safe.Left;
	const float AreaBottom = static_cast<float>(SizeY) - Safe.Bottom;
	const float AreaWidth = static_cast<float>(SizeX) - Safe.Right - AreaLeft;
	const float Gap = 12.f * PointPx;
	const float HeadingH = 18.f * PointPx;

	// The skill strip only exists with a swimmer to read it from.
	const ASnorkelerCharacter* Swimmer = GetSnorkeler();
	const bool bStats = (Swimmer != nullptr);
	const float StatsH = 48.f * PointPx;
	const float Available = AreaBottom - CursorY - HeadingH * (bStats ? 3.f : 2.f) - Gap * (bStats ? 2.f : 1.f) - (bStats ? StatsH : 0.f);
	const float ChoiceH = FMath::Clamp(Available * 0.5f, 56.f * PointPx, 110.f * PointPx);

	// Choosing a tile applies it at once through the player profile - the swimmer behind the menu re-rigs,
	// the team's positions are re-dealt - and remembers it; the page stays open.
	// Row 1: BODY and STICK HAND, two tiles each, the pairs a wider gap apart.
	{
		const float PairGap = 24.f * PointPx;
		const float PairTileW = (AreaWidth - Gap * 2.f - PairGap) / 4.f;
		const float SecondPairLeft = AreaLeft + PairTileW * 2.f + Gap + PairGap;
		const ESnorkelerBodyType BodyNow = USnorkelerPlayerProfile::GetBodyType();
		const ESnorkelerHandedness HandNow = USnorkelerPlayerProfile::GetHandedness();
		for (int32 Pair = 0; Pair < 2; ++Pair)
		{
			const float PairLeft = (Pair == 0) ? AreaLeft : SecondPairLeft;
			FSnorkelerMenuHeading PairHeading;
			PairHeading.Text = SnkText((Pair == 0) ? ESnorkelerText::PlayerBody : ESnorkelerText::PlayerStickHand);
			PairHeading.Anchor = FVector2D(PairLeft, CursorY + 8.f * PointPx);
			MenuState.Headings.Add(PairHeading);
			for (int32 Index = 0; Index < 2; ++Index)
			{
				FSnorkelerMenuItem Item;
				Item.Style = ESnorkelerMenuItemStyle::ChoiceTile;
				if (Pair == 0)
				{
					const ESnorkelerBodyType TileBody = static_cast<ESnorkelerBodyType>(Index);
					Item.Label = USnorkelerPlayerProfile::GetBodyTypeLabel(TileBody);
					Item.Detail = USnorkelerPlayerProfile::GetBodyTypeDetail(TileBody);
					Item.Action = SnorkelerMenuAction_BodyFirst + Index;
					Item.bCurrent = (TileBody == BodyNow);
				}
				else
				{
					const ESnorkelerHandedness TileHand = static_cast<ESnorkelerHandedness>(Index);
					Item.Label = USnorkelerPlayerProfile::GetHandednessLabel(TileHand);
					Item.Detail = USnorkelerPlayerProfile::GetHandednessDetail(TileHand);
					Item.Action = SnorkelerMenuAction_HandFirst + Index;
					Item.bCurrent = (TileHand == HandNow);
				}
				Item.Badge = SnkText(ESnorkelerText::MenuCurrent);
				Item.HalfSize = FVector2D(PairTileW * 0.5f, ChoiceH * 0.5f);
				Item.Centre = FVector2D(PairLeft + PairTileW * 0.5f + Index * (PairTileW + Gap), CursorY + HeadingH + ChoiceH * 0.5f);
				MenuState.Items.Add(Item);
			}
		}
		CursorY += HeadingH + ChoiceH + Gap;
	}

	// Row 2: PREFERRED POSITION, one tile per choice. With a match to ask, each tile's second line says
	// which position that choice gives the player in their team's formation right now.
	{
		const UWorld* const World = GetWorld();
		const ASnorkelerGameMode* const GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		EUwhPosition ResolvedNow = EUwhPosition::LF;
		EUwhFormation FormationNow = EUwhFormation::F_3_3;
		const bool bHaveFormation = USnorkelerPlayerProfile::GetResolvedPosition(this, ResolvedNow, FormationNow);
		FSnorkelerMenuHeading PositionHeading;
		PositionHeading.Text = SnkText(ESnorkelerText::PlayerPreferredPosition);
		if (GM && GM->IsFreeSwim())
		{
			PositionHeading.Detail = SnkText(ESnorkelerText::PlayerNoTeamInFreeSwim);
		}
		else if (bHaveFormation)
		{
			PositionHeading.Detail = USnorkelerLocalization::Format(ESnorkelerText::PlayerTeamPlays, { FString(UwhFormationName(FormationNow)) });
		}
		PositionHeading.Anchor = FVector2D(AreaLeft, CursorY + 8.f * PointPx);
		MenuState.Headings.Add(PositionHeading);

		const EUwhPreferredPosition PreferenceNow = USnorkelerPlayerProfile::GetPreferredPosition();
		const int32 PreferenceCount = static_cast<int32>(EUwhPreferredPosition::Count);
		const float PositionW = (AreaWidth - Gap * (PreferenceCount - 1)) / PreferenceCount;
		for (int32 Index = 0; Index < PreferenceCount; ++Index)
		{
			const EUwhPreferredPosition TilePreference = static_cast<EUwhPreferredPosition>(Index);
			FSnorkelerMenuItem Item;
			Item.Style = ESnorkelerMenuItemStyle::ChoiceTile;
			Item.Label = USnorkelerPlayerProfile::GetPreferredPositionLabel(TilePreference);
			Item.Detail = bHaveFormation
				? USnorkelerLocalization::Format(ESnorkelerText::PlayerPlays,
					{ FString(UwhPositionName(ASnorkelerAIController::ResolvePreferredPosition(FormationNow, TilePreference))) })
				: FString(USnorkelerPlayerProfile::GetPreferredPositionDetail(TilePreference));
			Item.Action = SnorkelerMenuAction_PositionFirst + Index;
			Item.bCurrent = (TilePreference == PreferenceNow);
			Item.Badge = SnkText(ESnorkelerText::MenuCurrent);
			Item.HalfSize = FVector2D(PositionW * 0.5f, ChoiceH * 0.5f);
			Item.Centre = FVector2D(AreaLeft + PositionW * 0.5f + Index * (PositionW + Gap), CursorY + HeadingH + ChoiceH * 0.5f);
			MenuState.Items.Add(Item);
		}
		CursorY += HeadingH + ChoiceH + Gap;
	}

	// Row 3: this game's skill profile (it used to be a caption under the in-game score).
	if (bStats)
	{
		const FSnorkelerSkills Profile = Swimmer->GetSkills();
		FSnorkelerMenuHeading StatsHeading;
		StatsHeading.Text = SnkText(ESnorkelerText::PlayerSkills);
		StatsHeading.Anchor = FVector2D(AreaLeft, CursorY + 8.f * PointPx);
		MenuState.Headings.Add(StatsHeading);
		CursorY += HeadingH;

		// The units (cm, cm/s, s) are SI symbols and read the same in every language.
		auto AddStat = [this](ESnorkelerText StatLabel, const FString& StatValue)
		{
			FSnorkelerMenuStat Stat;
			Stat.Label = SnkText(StatLabel);
			Stat.Value = StatValue;
			MenuState.Stats.Add(Stat);
		};
		AddStat(ESnorkelerText::StatSwim, FString::Printf(TEXT("%.0f cm/s"), Profile.SwimSpeed));
		AddStat(ESnorkelerText::StatSprint, FString::Printf(TEXT("x%.2f"), Profile.SprintMultiplier));
		AddStat(ESnorkelerText::StatFlick, FString::Printf(TEXT("%.0f cm"), Profile.FlickDistance));
		AddStat(ESnorkelerText::StatBump, FString::Printf(TEXT("%.0f cm"), Profile.BumpDistance));
		AddStat(ESnorkelerText::StatBreathHold, FString::Printf(TEXT("%.0f s"), Profile.LungCapacitySeconds));
		AddStat(ESnorkelerText::StatRecovery, FString::Printf(TEXT("%.1f s"), Profile.AirRecoverySeconds));
		MenuState.StatsTopLeft = FVector2D(AreaLeft, CursorY);
		MenuState.StatsSize = FVector2D(AreaWidth, FMath::Clamp(AreaBottom - CursorY, 40.f * PointPx, 56.f * PointPx));
	}
}

bool ASnorkelerPlayerController::HandleMenuPress(const FVector2D& ScreenPos, int32 PointerId)
{
	if (!MenuState.bOpen) { return false; }
	// A finger or the mouse is in use: the gamepad focus ring goes away until the pad is touched again.
	bMenuFocusActive = false;
	MenuFocusAction = INDEX_NONE;
	bMenuFocusOnSlider = false;
	MenuState.FocusIndex = INDEX_NONE;
	for (const FSnorkelerMenuItem& Item : MenuState.Items)
	{
		if (FMath::Abs(ScreenPos.X - Item.Centre.X) <= Item.HalfSize.X
			&& FMath::Abs(ScreenPos.Y - Item.Centre.Y) <= Item.HalfSize.Y)
		{
			if (Item.Style == ESnorkelerMenuItemStyle::Slider)
			{
				EndGameArmedUntil = 0.0;
				if (ScreenPos.X < Item.SliderTrackLeft - 16.f * MenuState.PointScale)
				{
					if (Item.Action == SnorkelerMenuAction_GraphicsRenderScale)
					{
						USnorkelerGraphicsSettings::SetRenderScale(GetWorld(), 100.f, true);
					}
					else if (Item.Action == SnorkelerMenuAction_GraphicsFrameRate)
					{
						const TArray<int32> Rates = USnorkelerGraphicsSettings::GetSupportedFrameRates(GetWorld());
						const int32 Cur = USnorkelerGraphicsSettings::GetActiveSettings(GetWorld()).FrameCap;
						int32 Idx = Rates.IndexOfByKey(Cur);
						Idx = (Idx == INDEX_NONE) ? 0 : ((Idx + 1) % FMath::Max(1, Rates.Num()));
						if (Rates.IsValidIndex(Idx)) { USnorkelerGraphicsSettings::SetFrameCap(GetWorld(), Rates[Idx], true); }
					}
					else
					{
						USnorkelerPlayerProfile::SetGameSpeed(this, 1.f, true);
					}
					UpdateMenuState();
					return true;
				}
				if (PointerId != SnorkelerMenuMousePointer || MenuSliderPointer == INDEX_NONE)
				{
					MenuSliderPointer = PointerId;
					MenuSliderAction = Item.Action;
				}
				DragMenuSlider(ScreenPos.X);
				return true;
			}
			ChooseMenuItem(Item.Action);
			return true;
		}
	}
	return false;
}

void ASnorkelerPlayerController::DragMenuSlider(double ScreenX)
{
	for (const FSnorkelerMenuItem& Item : MenuState.Items)
	{
		if (Item.Style != ESnorkelerMenuItemStyle::Slider) { continue; }
		if (MenuSliderAction != INDEX_NONE && Item.Action != MenuSliderAction) { continue; }
		const float Raw = SnorkelerMenuSliderValueAt(Item, ScreenX);
		if (Item.Action == SnorkelerMenuAction_GraphicsRenderScale)
		{
			const float Stepped = FMath::Clamp(FMath::RoundToFloat(Raw / 5.f) * 5.f, 50.f, 100.f);
			if (!FMath::IsNearlyEqual(Stepped, USnorkelerGraphicsSettings::GetActiveSettings(GetWorld()).ScreenPercentage, 0.5f))
			{
				USnorkelerGraphicsSettings::SetRenderScale(GetWorld(), Stepped, false);
				UpdateMenuState();
			}
		}
		else if (Item.Action == SnorkelerMenuAction_GraphicsFrameRate)
		{
			const TArray<int32> Rates = USnorkelerGraphicsSettings::GetSupportedFrameRates(GetWorld());
			const int32 Idx = FMath::Clamp(FMath::RoundToInt(Raw), 0, FMath::Max(0, Rates.Num() - 1));
			if (Rates.IsValidIndex(Idx) && Rates[Idx] != USnorkelerGraphicsSettings::GetActiveSettings(GetWorld()).FrameCap)
			{
				USnorkelerGraphicsSettings::SetFrameCap(GetWorld(), Rates[Idx], false);
				UpdateMenuState();
			}
		}
		else
		{
			const float Wanted = USnorkelerPlayerProfile::SanitizeGameSpeed(Raw);
			if (!FMath::IsNearlyEqual(Wanted, USnorkelerPlayerProfile::GetGameSpeed(), 0.001f))
			{
				USnorkelerPlayerProfile::SetGameSpeed(this, Wanted, false);
				UpdateMenuState();
			}
		}
		return;
	}
}

void ASnorkelerPlayerController::EndMenuSliderDrag()
{
	if (MenuSliderPointer == INDEX_NONE) { return; }
	const int32 FinishedAction = MenuSliderAction;
	MenuSliderPointer = INDEX_NONE;
	MenuSliderAction = INDEX_NONE;
	if (FinishedAction == SnorkelerMenuAction_GraphicsRenderScale)
	{
		USnorkelerGraphicsSettings::SetRenderScale(GetWorld(), USnorkelerGraphicsSettings::GetActiveSettings(GetWorld()).ScreenPercentage, true);
	}
	else if (FinishedAction == SnorkelerMenuAction_GraphicsFrameRate)
	{
		USnorkelerGraphicsSettings::SetFrameCap(GetWorld(), USnorkelerGraphicsSettings::GetActiveSettings(GetWorld()).FrameCap, true);
	}
	else
	{
		USnorkelerPlayerProfile::SetGameSpeed(this, USnorkelerPlayerProfile::GetGameSpeed(), true);
	}
}

void ASnorkelerPlayerController::StepGameSpeed(int32 Direction)
{
	// To the next quarter in that direction, so x0.80 steps to x0.75 or x1.00.
	const float Quarter = 0.25f;
	const float Now = USnorkelerPlayerProfile::GetGameSpeed();
	const float Next = (Direction < 0)
		? FMath::FloorToFloat((Now - 0.001f) / Quarter) * Quarter
		: FMath::CeilToFloat((Now + 0.001f) / Quarter) * Quarter;
	USnorkelerPlayerProfile::SetGameSpeed(this, Next, true);
	UpdateMenuState();
}

void ASnorkelerPlayerController::ChooseMenuItem(int32 Action)
{
	// Page turns and settings keep the menu open; only RESUME and a game setup close it, and END GAME
	// drops back to the setup menu. Any other press disarms a pending END GAME.
	if (Action == SnorkelerMenuAction_EndGame)
	{
		const double Now = FPlatformTime::Seconds();
		if (Now > EndGameArmedUntil)
		{
			EndGameArmedUntil = Now + FMath::Max(0.5f, EndGameConfirmSeconds);
			UpdateMenuState();
			return;
		}
		EndGameNow();
		return;
	}
	EndGameArmedUntil = 0.0;
	if (Action == SnorkelerMenuAction_ContinueDraft)
	{
		CoachMenuError.Reset();
		bMenuRequested = false;
		MenuState.Page = ESnorkelerMenuPage::Main;
		UpdateMenuState();
		ScenarioEditor.ResumeFromTryIt(this);
		return;
	}
	if (Action == SnorkelerMenuAction_CoachPagePrev)
	{
		CoachMenuPage = FMath::Max(0, CoachMenuPage - 1);
		UpdateMenuState();
		return;
	}
	if (Action == SnorkelerMenuAction_CoachPageNext)
	{
		++CoachMenuPage;
		UpdateMenuState();
		return;
	}
	if (Action == SnorkelerMenuAction_ReplayPagePrev)
	{
		ReplaysMenuPage = FMath::Max(0, ReplaysMenuPage - 1);
		UpdateMenuState();
		return;
	}
	if (Action == SnorkelerMenuAction_ReplayPageNext)
	{
		++ReplaysMenuPage;
		UpdateMenuState();
		return;
	}
	if (Action == SnorkelerMenuAction_NewScenario)
	{
		CoachMenuError.Reset();
		bMenuRequested = false;
		MenuState.Page = ESnorkelerMenuPage::Main;
		UpdateMenuState();
		ScenarioEditor.OpenNew(this);
		return;
	}
	if (Action >= SnorkelerMenuAction_CoachEditFirst && Action <= SnorkelerMenuAction_CoachEditLast)
	{
		const int32 Idx = Action - SnorkelerMenuAction_CoachEditFirst;
		if (CoachPlays.IsValidIndex(Idx))
		{
			const FSnorkelerCoachPlayEntry Entry = CoachPlays[Idx];
			FString Err;
			if (ScenarioEditor.OpenExisting(this, Entry.FullPath, !Entry.bIsOwn, Entry.Filename, Err))
			{
				CoachMenuError.Reset();
				bMenuRequested = false;
				MenuState.Page = ESnorkelerMenuPage::Main;
				UpdateMenuState();
			}
			else
			{
				CoachMenuError = Err.IsEmpty() ? FString(SnkText(ESnorkelerText::CoachPlayFailed)) : Err;
				UpdateMenuState();
			}
		}
		return;
	}
	if (Action >= SnorkelerMenuAction_CoachDeleteFirst && Action <= SnorkelerMenuAction_CoachDeleteLast)
	{
		const int32 Idx = Action - SnorkelerMenuAction_CoachDeleteFirst;
		if (CoachPlays.IsValidIndex(Idx) && CoachPlays[Idx].bIsOwn)
		{
			const double Now = FPlatformTime::Seconds();
			if (CoachDeleteArmedIndex == Idx && Now <= CoachDeleteArmedUntil)
			{
				FString Err;
				if (!FUwhScenarioEditorUI::DeleteOwnPlayFile(CoachPlays[Idx].Filename, Err))
				{
					CoachMenuError = Err;
				}
				else
				{
					CoachMenuError.Reset();
				}
				ScanCoachPlays();
			}
			else
			{
				CoachDeleteArmedIndex = Idx;
				CoachDeleteArmedUntil = Now + FMath::Max(1.0f, EndGameConfirmSeconds);
			}
			UpdateMenuState();
		}
		return;
	}
	if (Action >= SnorkelerMenuAction_PlayFirst && Action <= SnorkelerMenuAction_PlayLast)
	{
		// Closes the menu itself on success; on failure it stays on PLAYBOOK with the reason in the header.
		StartCoachPlay(Action - SnorkelerMenuAction_PlayFirst);
		return;
	}
	if (Action == SnorkelerMenuAction_WatchLastReplay)
	{
		if (UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()))
		{
			const FUwhLastMatchReplay Last = Replay->GetLastMatchReplay();
			if (Last.bValid && !Last.Filename.IsEmpty())
			{
				FString Err;
				if (!StartReplayPlayback(Last.Filename, false, Err))
				{
					ScanSavedReplays();
					ReplayMenuError = USnorkelerLocalization::Format(ESnorkelerText::ReplaysLoadFailed, { FStringFormatArg(Err) });
					MenuState.Page = ESnorkelerMenuPage::Replays;
					UpdateMenuState();
				}
			}
		}
		return;
	}
	if (Action >= SnorkelerMenuAction_ReplayWatchFirst && Action <= SnorkelerMenuAction_ReplayWatchLast)
	{
		const int32 Idx = Action - SnorkelerMenuAction_ReplayWatchFirst;
		if (SavedReplays.IsValidIndex(Idx))
		{
			FString Err;
			if (!StartReplayPlayback(SavedReplays[Idx].Filename, false, Err))
			{
				ReplayMenuError = USnorkelerLocalization::Format(ESnorkelerText::ReplaysLoadFailed, { FStringFormatArg(Err) });
				UpdateMenuState();
			}
		}
		return;
	}
	if (Action >= SnorkelerMenuAction_ReplayDeleteFirst && Action <= SnorkelerMenuAction_ReplayDeleteLast)
	{
		const int32 Idx = Action - SnorkelerMenuAction_ReplayDeleteFirst;
		if (SavedReplays.IsValidIndex(Idx))
		{
			const double Now = FPlatformTime::Seconds();
			if (ReplayDeleteArmedIndex == Idx && Now <= ReplayDeleteArmedUntil)
			{
				FString Err;
				if (!UUwhReplaySubsystem::DeleteSavedReplay(SavedReplays[Idx].Filename, Err))
				{
					ReplayMenuError = Err;
				}
				else
				{
					ReplayMenuError.Reset();
				}
				ScanSavedReplays();
			}
			else
			{
				ReplayDeleteArmedIndex = Idx;
				ReplayDeleteArmedUntil = Now + FMath::Max(1.0f, EndGameConfirmSeconds);
			}
			UpdateMenuState();
		}
		return;
	}
	if (Action == SnorkelerMenuAction_OpenSettings || Action == SnorkelerMenuAction_OpenPlayer
		|| Action == SnorkelerMenuAction_OpenLanguage || Action == SnorkelerMenuAction_OpenGraphics
		|| Action == SnorkelerMenuAction_OpenCoach || Action == SnorkelerMenuAction_OpenReplays
		|| Action == SnorkelerMenuAction_Back)
	{
		CoachMenuError.Reset();
		ReplayMenuError.Reset();
		ReplayDeleteArmedIndex = INDEX_NONE;
		if (MenuState.Page == ESnorkelerMenuPage::Graphics && Action != SnorkelerMenuAction_OpenGraphics)
		{
			USnorkelerGraphicsSettings::RevertPendingResolution();
		}
		switch (Action)
		{
		case SnorkelerMenuAction_OpenSettings: MenuState.Page = ESnorkelerMenuPage::Settings; break;
		case SnorkelerMenuAction_OpenPlayer:   MenuState.Page = ESnorkelerMenuPage::Player; break;
		case SnorkelerMenuAction_OpenLanguage: MenuState.Page = ESnorkelerMenuPage::Language; break;
		case SnorkelerMenuAction_OpenGraphics:
			GraphicsPerfLastTickSeconds = 0.0;
			GraphicsPerfAccumSeconds = 0.0;
			GraphicsPerfAccumFrames = 0;
			GraphicsPerfReadout.Reset();
			MenuState.Page = ESnorkelerMenuPage::Graphics;
			break;
		case SnorkelerMenuAction_OpenCoach:
			ScanCoachPlays();
			MenuState.Page = ESnorkelerMenuPage::Coach;
			break;
		case SnorkelerMenuAction_OpenReplays:
			ScanSavedReplays();
			MenuState.Page = ESnorkelerMenuPage::Replays;
			break;
		default:
			if (MenuState.Page == ESnorkelerMenuPage::Language || MenuState.Page == ESnorkelerMenuPage::Graphics)
			{
				MenuState.Page = ESnorkelerMenuPage::Settings;
			}
			else if (MenuState.Page == ESnorkelerMenuPage::Replays)
			{
				ScanCoachPlays();
				MenuState.Page = ESnorkelerMenuPage::Coach;
			}
			else
			{
				MenuState.Page = ESnorkelerMenuPage::Main;
			}
			break;
		}
		UpdateMenuState();
		return;
	}
	if (Action >= SnorkelerMenuAction_GraphicsPresetAuto && Action <= SnorkelerMenuAction_GraphicsRerunBenchmark)
	{
		UWorld* World = GetWorld();
		const UwhGraphics::Platform Plat = USnorkelerGraphicsSettings::GetCurrentPlatform(World);
		const bool bPhone = UwhGraphics::IsPhone(Plat);
		const UwhGraphics::Settings Active = USnorkelerGraphicsSettings::GetActiveSettings(World);
		switch (Action)
		{
		case SnorkelerMenuAction_GraphicsPresetAuto:   USnorkelerGraphicsSettings::SetPreset(World, UwhGraphics::Preset::Auto, true); break;
		case SnorkelerMenuAction_GraphicsPresetLow:    USnorkelerGraphicsSettings::SetPreset(World, UwhGraphics::Preset::Low, true); break;
		case SnorkelerMenuAction_GraphicsPresetMedium: USnorkelerGraphicsSettings::SetPreset(World, UwhGraphics::Preset::Medium, true); break;
		case SnorkelerMenuAction_GraphicsPresetHigh:   USnorkelerGraphicsSettings::SetPreset(World, UwhGraphics::Preset::High, true); break;
		case SnorkelerMenuAction_GraphicsPresetUltra:  USnorkelerGraphicsSettings::SetPreset(World, UwhGraphics::Preset::Ultra, true); break;
		case SnorkelerMenuAction_GraphicsShadows:
		{
			const int32 MaxShadow = bPhone ? 2 : 3;
			USnorkelerGraphicsSettings::SetShadowQuality(World, (Active.ShadowQuality + 1) % (MaxShadow + 1), true);
			break;
		}
		case SnorkelerMenuAction_GraphicsWater:
			if (!bPhone)
			{
				const UwhGraphics::WaterQuality NextW = (Active.Water == UwhGraphics::WaterQuality::Full)
					? UwhGraphics::WaterQuality::Simple : UwhGraphics::WaterQuality::Full;
				USnorkelerGraphicsSettings::SetWaterQuality(World, NextW, true);
			}
			break;
		case SnorkelerMenuAction_GraphicsPlayerDetail:
		{
			static const float PcSteps[] = { 0.5f, 0.75f, 1.0f, 1.5f };
			static const float PhoneSteps[] = { 0.5f, 0.75f, 1.0f };
			const float* Steps = bPhone ? PhoneSteps : PcSteps;
			const int32 Count = bPhone ? UE_ARRAY_COUNT(PhoneSteps) : UE_ARRAY_COUNT(PcSteps);
			int32 Best = 0;
			float BestDiff = 1e9f;
			for (int32 i = 0; i < Count; ++i)
			{
				const float D = FMath::Abs(Active.PawnDetailMultiplier - Steps[i]);
				if (D < BestDiff) { BestDiff = D; Best = i; }
			}
			USnorkelerGraphicsSettings::SetPawnDetailMultiplier(World, Steps[(Best + 1) % Count], true);
			break;
		}
		case SnorkelerMenuAction_GraphicsScenery:
		{
			const UwhGraphics::SceneryQuality NextS = (Active.Scenery == UwhGraphics::SceneryQuality::Minimal)
				? UwhGraphics::SceneryQuality::Full : UwhGraphics::SceneryQuality::Minimal;
			USnorkelerGraphicsSettings::SetSceneryQuality(World, NextS, true);
			break;
		}
		case SnorkelerMenuAction_GraphicsLumen:
			if (!bPhone)
			{
				const bool bLumenNow = (Active.GlobalIlluminationQuality > 0 || Active.ReflectionQuality > 0);
				USnorkelerGraphicsSettings::SetLumenEnabled(World, !bLumenNow, true);
			}
			break;
		case SnorkelerMenuAction_GraphicsAntiAliasing:
			if (!bPhone)
			{
				const int32 NextAA = (Active.AntiAliasingQuality <= 0) ? 1 : ((Active.AntiAliasingQuality == 1) ? 2 : 0);
				USnorkelerGraphicsSettings::SetAntiAliasingQuality(World, NextAA, true);
			}
			break;
		case SnorkelerMenuAction_GraphicsVSync:
			if (!bPhone) { USnorkelerGraphicsSettings::SetVSyncEnabled(!USnorkelerGraphicsSettings::GetVSyncEnabled()); }
			break;
		case SnorkelerMenuAction_GraphicsWindowMode:
			if (!bPhone)
			{
				const EWindowMode::Type Cur = USnorkelerGraphicsSettings::GetWindowMode();
				EWindowMode::Type Next = EWindowMode::WindowedFullscreen;
				if (Cur == EWindowMode::Fullscreen)             { Next = EWindowMode::WindowedFullscreen; }
				else if (Cur == EWindowMode::WindowedFullscreen) { Next = EWindowMode::Windowed; }
				else                                             { Next = EWindowMode::Fullscreen; }
				USnorkelerGraphicsSettings::SetWindowMode(Next);
			}
			break;
		case SnorkelerMenuAction_GraphicsResolution:
			if (!bPhone)
			{
				const TArray<FIntPoint> List = USnorkelerGraphicsSettings::GetSupportedResolutions();
				const FIntPoint Cur = USnorkelerGraphicsSettings::GetScreenResolution();
				int32 Idx = List.IndexOfByKey(Cur);
				Idx = (Idx == INDEX_NONE) ? 0 : ((Idx + 1) % FMath::Max(1, List.Num()));
				if (List.IsValidIndex(Idx)) { USnorkelerGraphicsSettings::SetScreenResolutionPending(List[Idx], USnorkelerGraphicsSettings::DefaultResolutionConfirmSeconds); }
			}
			break;
		case SnorkelerMenuAction_GraphicsConfirmResolution:
			USnorkelerGraphicsSettings::ConfirmPendingResolution();
			break;
		case SnorkelerMenuAction_GraphicsRevertResolution:
			USnorkelerGraphicsSettings::RevertPendingResolution();
			break;
		case SnorkelerMenuAction_GraphicsRerunBenchmark:
			if (!bPhone && !USnorkelerGraphicsSettings::IsPcEditorOrPie(World) && !bGraphicsBenchmarkPending)
			{
				bGraphicsBenchmarkPending = true;
				GraphicsBenchmarkDelayFrames = 2;
			}
			break;
		default:
			break;
		}
		UpdateMenuState();
		return;
	}
	if (Action == SnorkelerMenuAction_OpenPrivacy || Action == SnorkelerMenuAction_OpenTerms)
	{
		// The legal page lives on the web (Store/web, deployed with Vercel); Safari opens over the game.
		const FString Url = FString(SnorkelerLegalUrl) + ((Action == SnorkelerMenuAction_OpenPrivacy) ? TEXT("/privacy") : TEXT("/terms"));
		UE_LOG(LogSnorkeler, Log, TEXT("[Menu] opening %s"), *Url);
		FPlatformProcess::LaunchURL(*Url, nullptr, nullptr);
		return;
	}
	if (Action == SnorkelerMenuAction_Pool)
	{
		if (UWorld* World = GetWorld())
		{
			if (ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
			{
				const EUwhPoolSize Next = (GM->GetPendingPoolSize() == EUwhPoolSize::Pool50m)
					? EUwhPoolSize::Pool25m : EUwhPoolSize::Pool50m;
				GM->SetPoolSize(Next, /*bSaveChoice=*/true, /*bForceImmediate=*/false);
			}
		}
		UpdateMenuState();
		return;
	}
	if (Action == SnorkelerMenuAction_Court)
	{
		if (UWorld* World = GetWorld())
		{
			if (ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
			{
				if (GM->GetPendingPoolSize() == EUwhPoolSize::Pool25m)
				{
					// 25 m pool requires Club (21x12 m) court; ignore toggle to Standard.
					UpdateMenuState();
					return;
				}
				const EUwhCourtSize Next = (GM->GetPendingCourtSize() == EUwhCourtSize::Standard)
					? EUwhCourtSize::Club : EUwhCourtSize::Standard;
				GM->SetCourtSize(Next, /*bSaveChoice=*/true, /*bForceImmediate=*/false);
			}
		}
		UpdateMenuState();
		return;
	}
	if (Action == SnorkelerMenuAction_Signal)
	{
		// Two modes, so the row toggles. Saved at once, like the venue; the deck referee's station
		// re-dresses itself on its next tick and the next signal sounds in the new mode.
		const EUwhSignalMode Next = (USnorkelerSettings::GetSignalMode() == EUwhSignalMode::Buzzer)
			? EUwhSignalMode::Pipe : EUwhSignalMode::Buzzer;
		USnorkelerSettings::SetSignalMode(Next, true);
		UpdateMenuState();
		return;
	}
	if (Action >= SnorkelerMenuAction_LanguageFirst && Action < SnorkelerMenuAction_LanguageFirst + static_cast<int32>(ESnorkelerLanguage::Count))
	{
		// Every string is looked up as it is drawn, so the relaid page and the HUD are in the new language
		// from this frame on.
		USnorkelerLocalization::SetLanguage(static_cast<ESnorkelerLanguage>(Action - SnorkelerMenuAction_LanguageFirst));
		UpdateMenuState();
		return;
	}
	if (Action >= SnorkelerMenuAction_FormationFirst && Action < SnorkelerMenuAction_FormationFirst + USnorkelerPlayerProfile::GetFormationCount())
	{
		USnorkelerPlayerProfile::SetPreferredFormation(this, static_cast<EUwhFormation>(Action - SnorkelerMenuAction_FormationFirst));
		UpdateMenuState();
		return;
	}
	if (Action >= SnorkelerMenuAction_VenueFirst && Action < SnorkelerMenuAction_VenueFirst + static_cast<int32>(EUwhVenue::Count))
	{
		const EUwhVenue Chosen = static_cast<EUwhVenue>(Action - SnorkelerMenuAction_VenueFirst);
		if (ASnorkelerVenue* VenueNow = GetVenueActor())
		{
			VenueNow->SetVenue(Chosen, true);
		}
		else
		{
			ASnorkelerVenue::SaveVenueChoice(Chosen);
		}
		UpdateMenuState();
		return;
	}
	// PLAYER choices: persisted and applied now by the player profile; the page stays open and redraws
	// with the new "current" tile (and the swimmer behind the menu already re-rigged).
	if (Action >= SnorkelerMenuAction_BodyFirst && Action < SnorkelerMenuAction_BodyFirst + static_cast<int32>(ESnorkelerBodyType::Count))
	{
		USnorkelerPlayerProfile::SetBodyType(this, static_cast<ESnorkelerBodyType>(Action - SnorkelerMenuAction_BodyFirst));
		UpdateMenuState();
		return;
	}
	if (Action >= SnorkelerMenuAction_HandFirst && Action < SnorkelerMenuAction_HandFirst + static_cast<int32>(ESnorkelerHandedness::Count))
	{
		USnorkelerPlayerProfile::SetHandedness(this, static_cast<ESnorkelerHandedness>(Action - SnorkelerMenuAction_HandFirst));
		UpdateMenuState();
		return;
	}
	if (Action >= SnorkelerMenuAction_PositionFirst && Action < SnorkelerMenuAction_PositionFirst + static_cast<int32>(EUwhPreferredPosition::Count))
	{
		USnorkelerPlayerProfile::SetPreferredPosition(this, static_cast<EUwhPreferredPosition>(Action - SnorkelerMenuAction_PositionFirst));
		UpdateMenuState();
		return;
	}

	bMenuRequested = false;
	if (Action >= 0)
	{
		// Any other game ends a coach session first: the swimmer is handed back before StartSetup resets it.
		LeaveCoachMode();
		// A new game from the pause menu starts in a running world.
		SetMenuPause(false);
		const UWorld* World = GetWorld();
		if (ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
		{
			GM->StartSetup(static_cast<EUwhGameSetup>(Action));
		}
	}
	UpdateMenuState();
}

void ASnorkelerPlayerController::HandleMenuNumberKey(int32 Number)
{
	if (!MenuState.bOpen) { return; }

	if (MenuState.Page == ESnorkelerMenuPage::Replays)
	{
		if (Number == 0) { ChooseMenuItem(SnorkelerMenuAction_Back); }
		else if (SavedReplays.IsValidIndex(Number - 1)) { ChooseMenuItem(SnorkelerMenuAction_ReplayWatchFirst + Number - 1); }
		return;
	}


	if (MenuState.Page == ESnorkelerMenuPage::Graphics)
	{
		if (Number == 0) { ChooseMenuItem(SnorkelerMenuAction_Back); return; }
		const bool bPhone = UwhGraphics::IsPhone(USnorkelerGraphicsSettings::GetCurrentPlatform(GetWorld()));
		const int32 MaxPresetKey = bPhone ? 4 : 5;
		if (Number >= 1 && Number <= MaxPresetKey)
		{
			ChooseMenuItem(SnorkelerMenuAction_GraphicsPresetAuto + Number - 1);
		}
		return;
	}

	if (MenuState.Page == ESnorkelerMenuPage::Language)
	{
		// LANGUAGE: 1-9 the first nine languages and 0 the tenth, in the order of the keyboard's top row. 0 is
		// not BACK on this page; BackSpace is.
		const int32 LanguageIndex = (Number == 0) ? 9 : Number - 1;
		if (LanguageIndex >= 0 && LanguageIndex < static_cast<int32>(ESnorkelerLanguage::Count))
		{
			ChooseMenuItem(SnorkelerMenuAction_LanguageFirst + LanguageIndex);
		}
		return;
	}

	if (MenuState.Page == ESnorkelerMenuPage::Settings)
	{
		// GAME SETTINGS: 1-3 venue, 4 steps through the formations, 5 / 6 game speed down / up, 7 language, 0 back.
		if (Number == 0)
		{
			ChooseMenuItem(SnorkelerMenuAction_Back);
		}
		else if (Number == 5 || Number == 6)
		{
			StepGameSpeed(Number == 5 ? -1 : 1);
		}
		else if (Number == 7)
		{
			ChooseMenuItem(SnorkelerMenuAction_OpenLanguage);
		}
		else if (Number == 8)
		{
			ChooseMenuItem(SnorkelerMenuAction_OpenGraphics);
		}
		else if (Number == 9)
		{
			ChooseMenuItem(SnorkelerMenuAction_Court);
		}
		else if (Number >= 1 && Number <= 3) // Night & Natatorium are reachable via arrow keys + Enter, gamepad, mouse, touch, or console
		{
			ChooseMenuItem(SnorkelerMenuAction_VenueFirst + Number - 1);
		}
		else if (Number == 4)
		{
			const int32 NextFormation = (static_cast<int32>(USnorkelerPlayerProfile::GetPreferredFormation()) + 1)
				% USnorkelerPlayerProfile::GetFormationCount();
			ChooseMenuItem(SnorkelerMenuAction_FormationFirst + NextFormation);
		}
		return;
	}

	if (MenuState.Page == ESnorkelerMenuPage::Coach)
	{
		// PLAYBOOK: 1-9 the plays in the order they are shown, 0 back.
		if (Number == 0)
		{
			ChooseMenuItem(SnorkelerMenuAction_Back);
		}
		else if (CoachPlays.IsValidIndex(Number - 1))
		{
			ChooseMenuItem(SnorkelerMenuAction_PlayFirst + Number - 1);
		}
		return;
	}

	if (MenuState.Page == ESnorkelerMenuPage::Player)
	{
		// PLAYER: 1 toggles the body, 2 the stick hand, 3 steps through the preferred positions, 0 back.
		if (Number == 0)
		{
			ChooseMenuItem(SnorkelerMenuAction_Back);
		}
		else if (Number == 1)
		{
			const bool bFemaleNow = (USnorkelerPlayerProfile::GetBodyType() == ESnorkelerBodyType::Female);
			ChooseMenuItem(SnorkelerMenuAction_BodyFirst + static_cast<int32>(bFemaleNow ? ESnorkelerBodyType::Male : ESnorkelerBodyType::Female));
		}
		else if (Number == 2)
		{
			const bool bLeftNow = (USnorkelerPlayerProfile::GetHandedness() == ESnorkelerHandedness::Left);
			ChooseMenuItem(SnorkelerMenuAction_HandFirst + static_cast<int32>(bLeftNow ? ESnorkelerHandedness::Right : ESnorkelerHandedness::Left));
		}
		else if (Number == 3)
		{
			const int32 NextPreference = (static_cast<int32>(USnorkelerPlayerProfile::GetPreferredPosition()) + 1)
				% static_cast<int32>(EUwhPreferredPosition::Count);
			ChooseMenuItem(SnorkelerMenuAction_PositionFirst + NextPreference);
		}
		return;
	}

	const UWorld* World = GetWorld();
	const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const bool bGameRunning = GM && GM->HasChosenSetup() && !GM->IsAwaitingSetup();
	switch (Number)
	{
	case 1: ChooseMenuItem(static_cast<int32>(EUwhGameSetup::FreeSwim)); break;
	case 2: ChooseMenuItem(static_cast<int32>(EUwhGameSetup::OneVOne)); break;
	case 3: ChooseMenuItem(static_cast<int32>(EUwhGameSetup::ThreeVThree)); break;
	case 4: ChooseMenuItem(static_cast<int32>(EUwhGameSetup::SixVSix)); break;
	case 5: ChooseMenuItem(SnorkelerMenuAction_OpenSettings); break;
	case 6: ChooseMenuItem(SnorkelerMenuAction_OpenPlayer); break;
	case 7: ChooseMenuItem(static_cast<int32>(EUwhGameSetup::CameraRig)); break;
	case 8: ChooseMenuItem(SnorkelerMenuAction_OpenCoach); break;
	// END GAME only exists over a running game, and needs pressing twice like the tile.
	case 9: if (bGameRunning) { ChooseMenuItem(SnorkelerMenuAction_EndGame); } break;
	default: break;
	}
}

void ASnorkelerPlayerController::OnMenuKey0() { HandleMenuNumberKey(0); }
void ASnorkelerPlayerController::OnMenuKey1() { HandleMenuNumberKey(1); }
void ASnorkelerPlayerController::OnMenuKey2() { HandleMenuNumberKey(2); }
void ASnorkelerPlayerController::OnMenuKey3() { HandleMenuNumberKey(3); }
void ASnorkelerPlayerController::OnMenuKey4() { HandleMenuNumberKey(4); }
void ASnorkelerPlayerController::OnMenuKey5() { HandleMenuNumberKey(5); }
void ASnorkelerPlayerController::OnMenuKey6() { HandleMenuNumberKey(6); }
void ASnorkelerPlayerController::OnMenuKey7() { HandleMenuNumberKey(7); }
void ASnorkelerPlayerController::OnMenuKey8() { HandleMenuNumberKey(8); }
void ASnorkelerPlayerController::OnMenuKey9() { HandleMenuNumberKey(9); }

void ASnorkelerPlayerController::OnMenuBack()
{
	if (MenuState.bOpen && MenuState.Page != ESnorkelerMenuPage::Main)
	{
		ChooseMenuItem(SnorkelerMenuAction_Back);
	}
}

// ---------------------------------------------------------------------------
// Gamepad menu navigation
// ---------------------------------------------------------------------------
namespace
{
	/** An item a gamepad can land on: anything that does something when chosen. */
	bool SnorkelerMenuItemFocusable(const FSnorkelerMenuItem& Item)
	{
		return Item.Style == ESnorkelerMenuItemStyle::Slider || Item.Action >= 0
			|| Item.Action == SnorkelerMenuAction_Resume;
	}
}

void ASnorkelerPlayerController::ResolveMenuFocus()
{
	MenuState.FocusIndex = INDEX_NONE;
	if (!MenuState.bOpen)
	{
		bMenuFocusActive = false;
		MenuFocusAction = INDEX_NONE;
		bMenuFocusOnSlider = false;
		return;
	}
	if (!bMenuFocusActive) { return; }
	for (int32 Index = 0; Index < MenuState.Items.Num(); ++Index)
	{
		const FSnorkelerMenuItem& Item = MenuState.Items[Index];
		const bool bSlider = Item.Style == ESnorkelerMenuItemStyle::Slider;
		if (bMenuFocusOnSlider ? bSlider : (!bSlider && Item.Action == MenuFocusAction))
		{
			MenuState.FocusIndex = Index;
			return;
		}
	}
	// The focused item is not on this page (a page change): start again on the first focusable item.
	for (int32 Index = 0; Index < MenuState.Items.Num(); ++Index)
	{
		if (SnorkelerMenuItemFocusable(MenuState.Items[Index]))
		{
			MenuState.FocusIndex = Index;
			bMenuFocusOnSlider = MenuState.Items[Index].Style == ESnorkelerMenuItemStyle::Slider;
			MenuFocusAction = MenuState.Items[Index].Action;
			return;
		}
	}
	bMenuFocusActive = false;
	MenuFocusAction = INDEX_NONE;
	bMenuFocusOnSlider = false;
}

void ASnorkelerPlayerController::MoveMenuFocus(const FVector2D& Direction)
{
	if (!MenuState.bOpen) { return; }
	const int32 From = MenuState.FocusIndex;
	int32 Best = INDEX_NONE;
	if (!MenuState.Items.IsValidIndex(From))
	{
		// First pad input on this menu: just show the ring on the first item.
		for (int32 Index = 0; Index < MenuState.Items.Num() && Best == INDEX_NONE; ++Index)
		{
			if (SnorkelerMenuItemFocusable(MenuState.Items[Index])) { Best = Index; }
		}
	}
	else
	{
		// Nearest item whose centre lies ahead in that direction; sideways distance counts double, so a
		// press goes to the item in line before one diagonally closer.
		const FVector2D Origin = MenuState.Items[From].Centre;
		double BestScore = TNumericLimits<double>::Max();
		for (int32 Index = 0; Index < MenuState.Items.Num(); ++Index)
		{
			if (Index == From || !SnorkelerMenuItemFocusable(MenuState.Items[Index])) { continue; }
			const FVector2D Delta = MenuState.Items[Index].Centre - Origin;
			const double Along = Delta.X * Direction.X + Delta.Y * Direction.Y;
			if (Along <= 1.0) { continue; }
			const double Across = FMath::Abs(Delta.X * Direction.Y - Delta.Y * Direction.X);
			const double Score = Along + 2.0 * Across;
			if (Score < BestScore)
			{
				BestScore = Score;
				Best = Index;
			}
		}
	}
	if (Best == INDEX_NONE) { return; }
	bMenuFocusActive = true;
	MenuFocusAction = MenuState.Items[Best].Action;
	bMenuFocusOnSlider = MenuState.Items[Best].Style == ESnorkelerMenuItemStyle::Slider;
	MenuState.FocusIndex = Best;
}

void ASnorkelerPlayerController::OnMenuPadUp()    { MoveMenuFocus(FVector2D(0.0, -1.0)); }
void ASnorkelerPlayerController::OnMenuPadDown()  { MoveMenuFocus(FVector2D(0.0, 1.0)); }

static void StepFocusedMenuSlider(ASnorkelerPlayerController* PC, int32 Action, int32 Dir)
{
	if (Action == SnorkelerMenuAction_GraphicsRenderScale)
	{
		const float Cur = USnorkelerGraphicsSettings::GetActiveSettings(PC->GetWorld()).ScreenPercentage;
		const float Next = FMath::Clamp(FMath::RoundToFloat(Cur / 5.f) * 5.f + Dir * 5.f, 50.f, 100.f);
		USnorkelerGraphicsSettings::SetRenderScale(PC->GetWorld(), Next, true);
	}
	else if (Action == SnorkelerMenuAction_GraphicsFrameRate)
	{
		const TArray<int32> Rates = USnorkelerGraphicsSettings::GetSupportedFrameRates(PC->GetWorld());
		const int32 Cur = USnorkelerGraphicsSettings::GetActiveSettings(PC->GetWorld()).FrameCap;
		int32 Idx = 0;
		int32 BestDiff = MAX_int32;
		for (int32 i = 0; i < Rates.Num(); ++i)
		{
			if (Rates[i] == Cur) { Idx = i; break; }
			const int32 Diff = (Cur <= 0 || Rates[i] <= 0) ? 10000 : FMath::Abs(Rates[i] - Cur);
			if (Diff < BestDiff) { BestDiff = Diff; Idx = i; }
		}
		Idx = FMath::Clamp(Idx + Dir, 0, FMath::Max(0, Rates.Num() - 1));
		if (Rates.IsValidIndex(Idx)) { USnorkelerGraphicsSettings::SetFrameCap(PC->GetWorld(), Rates[Idx], true); }
	}
}

void ASnorkelerPlayerController::OnMenuPadLeft()
{
	if (MenuState.bOpen && bMenuFocusOnSlider && MenuState.Items.IsValidIndex(MenuState.FocusIndex))
	{
		const int32 Act = MenuState.Items[MenuState.FocusIndex].Action;
		if (Act == SnorkelerMenuAction_GameSpeed) { StepGameSpeed(-1); }
		else { StepFocusedMenuSlider(this, Act, -1); UpdateMenuState(); }
		return;
	}
	MoveMenuFocus(FVector2D(-1.0, 0.0));
}

void ASnorkelerPlayerController::OnMenuPadRight()
{
	if (MenuState.bOpen && bMenuFocusOnSlider && MenuState.Items.IsValidIndex(MenuState.FocusIndex))
	{
		const int32 Act = MenuState.Items[MenuState.FocusIndex].Action;
		if (Act == SnorkelerMenuAction_GameSpeed) { StepGameSpeed(1); }
		else { StepFocusedMenuSlider(this, Act, 1); UpdateMenuState(); }
		return;
	}
	MoveMenuFocus(FVector2D(1.0, 0.0));
}

void ASnorkelerPlayerController::OnMenuPadAccept()
{
	if (!MenuState.bOpen) { return; }
	if (!MenuState.Items.IsValidIndex(MenuState.FocusIndex))
	{
		MoveMenuFocus(FVector2D(0.0, 1.0));
		return;
	}
	const FSnorkelerMenuItem& Item = MenuState.Items[MenuState.FocusIndex];
	if (Item.Style == ESnorkelerMenuItemStyle::Slider)
	{
		if (Item.Action == SnorkelerMenuAction_GraphicsRenderScale)
		{
			USnorkelerGraphicsSettings::SetRenderScale(GetWorld(), 100.f, true);
		}
		else if (Item.Action == SnorkelerMenuAction_GraphicsFrameRate)
		{
			StepFocusedMenuSlider(this, Item.Action, 1);
		}
		else
		{
			USnorkelerPlayerProfile::SetGameSpeed(this, 1.f, true);
		}
		UpdateMenuState();
		return;
	}
	ChooseMenuItem(Item.Action);
}

void ASnorkelerPlayerController::OnMenuPadBack()
{
	if (!MenuState.bOpen) { return; }
	if (MenuState.Page != ESnorkelerMenuPage::Main)
	{
		ChooseMenuItem(SnorkelerMenuAction_Back);
		return;
	}
	// On the home page B resumes a paused game, like Start; the setup menu at level start stays up.
	CloseMenu();
}

void ASnorkelerPlayerController::OnMenuMouseClick()
{
	if (ScenarioEditor.IsOpen())
	{
		const double Now = FPlatformTime::Seconds();
		if (Now - LastMenuTouchPressSeconds < SnorkelerMenuDuplicatePressSeconds)
		{
			LastMenuTouchPressSeconds = -1.0;
			return;
		}
		LastMenuMousePressSeconds = Now;
		float MX = 0.f, MY = 0.f;
		if (GetMousePosition(MX, MY))
		{
			ScenarioEditor.HandlePointerDown(this, FVector2D(MX, MY), false, -1);
		}
		return;
	}
	if (!MenuState.bOpen)
	{
		float MX = 0.f, MY = 0.f;
		if (GetMousePosition(MX, MY))
		{
			TryHandleReplayTimelineInput(FVector2D(MX, MY), true);
		}
		return;
	}
	const double Now = FPlatformTime::Seconds();
	if (Now - LastMenuTouchPressSeconds < SnorkelerMenuDuplicatePressSeconds)
	{
		// The touch half of a mouse-as-touch click already pressed this item; the pair is used up.
		LastMenuTouchPressSeconds = -1.0;
		return;
	}
	LastMenuMousePressSeconds = Now;
	float MouseX = 0.f;
	float MouseY = 0.f;
	if (GetMousePosition(MouseX, MouseY))
	{
		HandleMenuPress(FVector2D(MouseX, MouseY), SnorkelerMenuMousePointer);
	}
}

void ASnorkelerPlayerController::PlayerTick(float DeltaTime)
{
#if !UE_BUILD_SHIPPING
	TickPhotoAuto();
#endif
	// The cvar is polled rather than watched so `snorkeler.TouchControls 1` takes effect live in PIE.
	RefreshEnabled();
	if (MenuState.bOpen && MenuState.Page == ESnorkelerMenuPage::Graphics)
	{
		const double NowSec = FPlatformTime::Seconds();
		if (GraphicsPerfLastTickSeconds > 0.0)
		{
			const double WallDt = FMath::Clamp(NowSec - GraphicsPerfLastTickSeconds, 0.0001, 1.0);
			GraphicsPerfAccumSeconds += WallDt;
			++GraphicsPerfAccumFrames;
			if (GraphicsPerfAccumSeconds >= 0.5 && GraphicsPerfAccumFrames > 0)
			{
				const double Fps = static_cast<double>(GraphicsPerfAccumFrames) / GraphicsPerfAccumSeconds;
				const double Ms = (GraphicsPerfAccumSeconds / static_cast<double>(GraphicsPerfAccumFrames)) * 1000.0;
				GraphicsPerfReadout = FString::Printf(TEXT("%.0f FPS  ·  %.1f ms"), Fps, Ms);
				GraphicsPerfAccumSeconds = 0.0;
				GraphicsPerfAccumFrames = 0;
			}
		}
		GraphicsPerfLastTickSeconds = NowSec;
		USnorkelerGraphicsSettings::TickResolutionConfirm();
		if (bGraphicsBenchmarkPending)
		{
			if (GraphicsBenchmarkDelayFrames > 0)
			{
				--GraphicsBenchmarkDelayFrames;
			}
			else
			{
				bGraphicsBenchmarkPending = false;
				USnorkelerGraphicsSettings::RunPcHardwareBenchmark(GetWorld(), /*bForceRerun=*/true);
			}
		}
	}
	UpdateMenuState();

	// A mouse drag on the GAME SPEED slider: the LMB binding only reports the press, so the held button is polled.
	if (MenuSliderPointer == SnorkelerMenuMousePointer)
	{
		float MouseX = 0.f;
		float MouseY = 0.f;
		if (MenuState.bOpen && IsInputKeyDown(EKeys::LeftMouseButton) && GetMousePosition(MouseX, MouseY))
		{
			DragMenuSlider(MouseX);
		}
		else
		{
			EndMenuSliderDrag();
		}
	}

	if (ScenarioEditor.IsOpen() && ScenarioEditor.IsDragging())
	{
		if (FSlateApplication::IsInitialized() && !FSlateApplication::Get().IsActive())
		{
			ScenarioEditor.CancelDrag();
		}
		else
		{
			float MX = 0.f, MY = 0.f;
			if (IsInputKeyDown(EKeys::LeftMouseButton) && GetMousePosition(MX, MY))
			{
				ScenarioEditor.HandlePointerMove(this, FVector2D(MX, MY), -1);
			}
			else if (!IsInputKeyDown(EKeys::LeftMouseButton))
			{
				GetMousePosition(MX, MY);
				ScenarioEditor.HandlePointerUp(this, FVector2D(MX, MY), -1);
			}
		}
	}

	if (bDraggingReplayTimeline)
	{
		float MX = 0.f, MY = 0.f;
		if (!MenuState.bOpen && IsInputKeyDown(EKeys::LeftMouseButton) && GetMousePosition(MX, MY))
		{
			TryHandleReplayTimelineInput(FVector2D(MX, MY), false);
		}
		else
		{
			bDraggingReplayTimeline = false;
		}
	}

	// The coach row's words (PLAY or PAUSE, x0.5, TOP or FOLLOW), read off the runtime every frame.
	if (IsCoachCameraActive())
	{
		if (const UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(GetWorld()); Replay && Replay->IsPlaybackActive())
		{
			TouchState.bCoachRunning = !Replay->IsPlaybackPaused() && !Replay->IsPlaybackAtEnd();
			TouchState.CoachSpeed = Replay->GetPlaybackSpeed();
			TouchState.bCoachFollowCam = CoachCamera && CoachCamera->GetMode() == ECoachCameraMode::Follow;
		}
		else
		{
			const UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(GetWorld());
			const bool bLive = Book && Book->HasPlay(ActiveCoachPlayTeam) && Book->IsStarted() && Book->IsActive(ActiveCoachPlayTeam);
			TouchState.bCoachRunning = bLive && !Book->IsPaused() && !bCoachFrozen;
			TouchState.CoachSpeed = Book ? Book->GetPlaySpeed() : 1.f;
			TouchState.bCoachFollowCam = CoachCamera && CoachCamera->GetMode() == ECoachCameraMode::Follow;
		}
	}
	else if (bCoachFrozen)
	{
		// The camera went away some other way (Coach.Cam off, a level change): never leave the world frozen.
		bCoachFrozen = false;
		UGameplayStatics::SetGamePaused(this, false);
	}

	if (bTouchControlsEnabled)
	{
		int32 SizeX = 0;
		int32 SizeY = 0;
		GetViewportSize(SizeX, SizeY);
		// Relaid for a new viewport, and when the pawn under the controller changes kind (the CAMERA RIG
		// swaps the swimmer's cluster for AUTO + ZOOM, EnterCameraRig / LeaveCameraRig swap it back).
		// The safe area is read first so a changed inset (an Android phone turned over, insets that
		// arrived late) bumps the revision this frame and the cluster moves off the cutout.
		if (SizeX > 0 && SizeY > 0) { GetSafeAreaPadding(SizeX, SizeY, 0.f); }
		if (SizeX != LayoutViewportX || SizeY != LayoutViewportY || (GetCameraRig() != nullptr) != bLayoutForCameraRig
			|| IsCoachCameraActive() != bLayoutForCoach || GetSafeAreaRevision() != LayoutSafeAreaRevision)
		{
			UpdateLayout();
		}
		// Injected *before* Super, so ProcessInputStack (which Super::PlayerTick drives) consumes it
		// on this frame instead of the next one. The touch table it reads is one frame old, though:
		// the BindTouch delegates that fill it fire inside that same ProcessInputStack. Taps shorter
		// than a frame survive that through FSnorkelerTouchPoint::bReleasePending.
		// Nothing is injected while the setup menu is up.
		if (!MenuState.bOpen)
		{
			if (IsCoachCameraActive())
			{
				InjectCoachTouchInput(CoachCamera, DeltaTime);
			}
			else
			{
				InjectTouchInput();
			}
		}
	}

	Super::PlayerTick(DeltaTime);
}
