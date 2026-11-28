#include "UwhRefDeskPlayerController.h"
#include "PoolSnorkeler.h"

#include "Components/InputComponent.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GenericPlatform/GenericPlatformMisc.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"

namespace
{
	/** Pointer id of the mouse; touch indices are 0..ETouchIndex::MAX_TOUCHES. */
	const int32 RefDeskMousePointerId = 1000;
}

AUwhRefDeskPlayerController::AUwhRefDeskPlayerController()
{
	bShowMouseCursor = true;
	bEnableClickEvents = false;
	bEnableMouseOverEvents = false;
	bEnableTouchEvents = true;
	bEnableTouchOverEvents = false;
}

void AUwhRefDeskPlayerController::BeginPlay()
{
	Super::BeginPlay();

	if (IsLocalController())
	{
		Desk = MakeUnique<FUwhRefDesk>();
		Desk->Init();

		// Clicks must reach the controller's key bindings with the cursor visible and free.
		FInputModeGameAndUI InputMode;
		InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		InputMode.SetHideCursorDuringCapture(false);
		SetInputMode(InputMode);
	}
}

void AUwhRefDeskPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Desk) { Desk->Shutdown(); }
	// The viewport client outlives the level: leaving the world switched off would black out the
	// game the deck goes back to.
	SetWorldRendering(true);
	Super::EndPlay(EndPlayReason);
}

void AUwhRefDeskPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	if (!InputComponent) { return; }

	// Same plumbing as ASnorkelerPlayerController: BindTouch keeps a stable (ETouchIndex, FVector)
	// signature, and positions are viewport pixels.
	InputComponent->BindTouch(EInputEvent::IE_Pressed, this, &AUwhRefDeskPlayerController::OnTouchBegin);
	InputComponent->BindTouch(EInputEvent::IE_Repeat, this, &AUwhRefDeskPlayerController::OnTouchMoved);
	InputComponent->BindTouch(EInputEvent::IE_Released, this, &AUwhRefDeskPlayerController::OnTouchEnd);
	InputComponent->BindKey(EKeys::LeftMouseButton, EInputEvent::IE_Pressed, this, &AUwhRefDeskPlayerController::OnMouseDown);
	InputComponent->BindKey(EKeys::LeftMouseButton, EInputEvent::IE_Released, this, &AUwhRefDeskPlayerController::OnMouseUp);
	InputComponent->BindKey(EKeys::SpaceBar, EInputEvent::IE_Pressed, this, &AUwhRefDeskPlayerController::OnSpaceBar);
}

// =================================================================================================
// Pointers -> taps
// =================================================================================================
void AUwhRefDeskPlayerController::OnTouchBegin(ETouchIndex::Type FingerIndex, FVector Location)
{
	LastTouchSeconds = FPlatformTime::Seconds();
	PointerDown(static_cast<int32>(FingerIndex), FVector2D(Location.X, Location.Y));
}

void AUwhRefDeskPlayerController::OnTouchMoved(ETouchIndex::Type FingerIndex, FVector Location)
{
	PointerMoved(static_cast<int32>(FingerIndex), FVector2D(Location.X, Location.Y));
}

void AUwhRefDeskPlayerController::OnTouchEnd(ETouchIndex::Type FingerIndex, FVector Location)
{
	LastTouchSeconds = FPlatformTime::Seconds();
	PointerUp(static_cast<int32>(FingerIndex), FVector2D(Location.X, Location.Y));
}

FVector2D AUwhRefDeskPlayerController::MouseScreenPosition() const
{
	float MouseX = 0.f;
	float MouseY = 0.f;
	GetMousePosition(MouseX, MouseY);
	return FVector2D(MouseX, MouseY);
}

void AUwhRefDeskPlayerController::OnMouseDown()
{
	if (FPlatformTime::Seconds() - LastTouchSeconds < 0.5) { return; }
	PointerDown(RefDeskMousePointerId, MouseScreenPosition());
}

void AUwhRefDeskPlayerController::OnMouseUp()
{
	PointerUp(RefDeskMousePointerId, MouseScreenPosition());
}

void AUwhRefDeskPlayerController::OnSpaceBar()
{
	if (Desk && Desk->Screen == EUwhDeskScreen::Live && Desk->Sheet == EUwhDeskSheet::None)
	{
		Desk->TapFeedback();
		Desk->Buzzer();
	}
}

void AUwhRefDeskPlayerController::PointerDown(int32 PointerId, const FVector2D& Screen)
{
	for (const FUwhDeskPointer& Held : Pointers)
	{
		if (Held.Id == PointerId) { return; }
	}
	FUwhDeskPointer Pointer;
	Pointer.Id = PointerId;
	Pointer.Down = Screen;
	Pointer.Current = Screen;
	Pointer.DownSeconds = FPlatformTime::Seconds();
	Pointers.Add(Pointer);
}

void AUwhRefDeskPlayerController::PointerMoved(int32 PointerId, const FVector2D& Screen)
{
	for (FUwhDeskPointer& Held : Pointers)
	{
		if (Held.Id == PointerId) { Held.Current = Screen; }
	}
}

void AUwhRefDeskPlayerController::PointerUp(int32 PointerId, const FVector2D& Screen)
{
	for (int32 Index = 0; Index < Pointers.Num(); ++Index)
	{
		if (Pointers[Index].Id != PointerId) { continue; }
		const FUwhDeskPointer Released = Pointers[Index];
		Pointers.RemoveAt(Index);

		int32 SizeX = 0;
		int32 SizeY = 0;
		GetViewportSize(SizeX, SizeY);
		const float Slop = FMath::Max(8.f, static_cast<float>(SizeY) * FMath::Clamp(TapSlopFraction, 0.f, 0.5f));
		const bool bShortEnough = FPlatformTime::Seconds() - Released.DownSeconds <= TapMaxSeconds;
		if (bShortEnough && FVector2D::Distance(Released.Down, Screen) <= Slop)
		{
			FUwhDeskTap Tap;
			Tap.Down = Released.Down;
			Tap.Up = Screen;
			Taps.Add(Tap);
		}
		return;
	}
}

TArray<FUwhDeskTap> AUwhRefDeskPlayerController::TakeTaps()
{
	TArray<FUwhDeskTap> Out = MoveTemp(Taps);
	Taps.Reset();
	return Out;
}

// =================================================================================================
// Tick, haptics, world rendering
// =================================================================================================
void AUwhRefDeskPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);

	// The mouse sends no "moved" event through a key binding; keep the held position current so a
	// button only lights while the cursor is still over it.
	for (FUwhDeskPointer& Held : Pointers)
	{
		if (Held.Id == RefDeskMousePointerId) { Held.Current = MouseScreenPosition(); }
	}

	if (Desk)
	{
		Desk->Tick();
		ScheduleHaptics();
	}
	FireDueHaptics();
	UpdateWorldRendering();
}

void AUwhRefDeskPlayerController::ScheduleHaptics()
{
	const double Now = FPlatformTime::Seconds();
	for (const FUwhDeskHapticPulse& Pulse : Desk->TakeHaptics())
	{
		ScheduledHaptics.Add(TPair<double, EUwhDeskHaptic>(Now + FMath::Max(0.f, Pulse.DelaySeconds), Pulse.Type));
	}
	// A burst (several alerts in one frame) must not turn into a ten-second buzz.
	if (ScheduledHaptics.Num() > 12) { ScheduledHaptics.RemoveAt(0, ScheduledHaptics.Num() - 12); }
}

void AUwhRefDeskPlayerController::FireDueHaptics()
{
	// At most one pulse per frame, oldest first: two triggered in the same frame are felt as one
	// buzz, and the patterns are spaced 150 ms+ apart anyway.
	const double Now = FPlatformTime::Seconds();
	int32 Due = INDEX_NONE;
	for (int32 Index = 0; Index < ScheduledHaptics.Num(); ++Index)
	{
		if (ScheduledHaptics[Index].Key <= Now && (Due == INDEX_NONE || ScheduledHaptics[Index].Key < ScheduledHaptics[Due].Key)) { Due = Index; }
	}
	if (Due != INDEX_NONE)
	{
		PlayHaptic(ScheduledHaptics[Due].Value);
		ScheduledHaptics.RemoveAt(Due);
	}
}

void AUwhRefDeskPlayerController::PlayHaptic(EUwhDeskHaptic Type)
{
	EMobileHapticsType Mobile = EMobileHapticsType::ImpactLight;
	switch (Type)
	{
	case EUwhDeskHaptic::Selection: Mobile = EMobileHapticsType::SelectionChanged; break;
	case EUwhDeskHaptic::Light:     Mobile = EMobileHapticsType::ImpactLight; break;
	case EUwhDeskHaptic::Medium:    Mobile = EMobileHapticsType::ImpactMedium; break;
	case EUwhDeskHaptic::Heavy:     Mobile = EMobileHapticsType::ImpactHeavy; break;
	case EUwhDeskHaptic::Success:   Mobile = EMobileHapticsType::FeedbackSuccess; break;
	case EUwhDeskHaptic::Warning:   Mobile = EMobileHapticsType::FeedbackWarning; break;
	case EUwhDeskHaptic::Error:     Mobile = EMobileHapticsType::FeedbackError; break;
	}
	// iOS: UIImpact / UINotification / UISelectionFeedbackGenerator, all dispatched to the main
	// queue in order. Every other platform's implementation is the generic no-op.
	FPlatformMisc::PrepareMobileHaptics(Mobile);
	FPlatformMisc::TriggerMobileHaptics();
	FPlatformMisc::ReleaseMobileHaptics();
}

void AUwhRefDeskPlayerController::NotifyHudDrawn()
{
	TicksSinceHudDraw = 0;
	bHudHasDrawn = true;
}

void AUwhRefDeskPlayerController::SetWorldRendering(bool bOn)
{
	UWorld* World = GetWorld();
	UGameViewportClient* Viewport = World ? World->GetGameViewport() : nullptr;
	if (!Viewport) { return; }
	Viewport->bDisableWorldRendering = !bOn;
	bWorldRenderingOff = !bOn;
}

void AUwhRefDeskPlayerController::UpdateWorldRendering()
{
	// Counted in frames, not seconds: after the app comes back from the background (or the phone
	// is unlocked) the first tick sees a long wall-clock gap before the HUD has had a chance to
	// draw, and a time-based check would give up on the battery saving for nothing.
	++TicksSinceHudDraw;
	if (bWorldRenderingOff)
	{
		// Safety net: the HUD has not drawn for a run of frames since the world went off, so this
		// platform does not draw the HUD without the world - put it back and stop trying.
		if (TicksSinceHudDraw > 30)
		{
			SetWorldRendering(true);
			bWorldRenderingGaveUp = true;
			UE_LOG(LogSnorkeler, Warning, TEXT("[RefDesk] HUD stopped drawing with world rendering off - world rendering restored"));
		}
		return;
	}
	if (bDisableWorldRendering && !bWorldRenderingGaveUp && bHudHasDrawn && TicksSinceHudDraw <= 2)
	{
		SetWorldRendering(false);
		TicksSinceHudDraw = 0;
	}
}
