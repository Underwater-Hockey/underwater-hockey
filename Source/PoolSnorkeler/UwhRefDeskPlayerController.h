// PoolSnorkeler - Ref Desk player controller: owns the desk (FUwhRefDesk), ticks it against the
// wall clock, turns fingers and the mouse into taps for the HUD, and plays the desk's haptics
// (iOS Taptic Engine through FPlatformMisc's mobile haptics; a no-op on desktop, where the screen
// flash and the banners carry the same information). docs/tournament_manager.md.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "UwhRefDesk.h"
#include "UwhRefDeskPlayerController.generated.h"

/** A finished tap: where the finger (or the mouse) went down and where it came up, viewport px.
    A button fires only when both are inside it, so sliding a wet finger off a button cancels it. */
struct FUwhDeskTap
{
	FVector2D Down = FVector2D::ZeroVector;
	FVector2D Up = FVector2D::ZeroVector;
};

/** One finger / the mouse while it is held. File scope so UHT never has to look at it. */
struct FUwhDeskPointer
{
	int32 Id = INDEX_NONE;
	FVector2D Down = FVector2D::ZeroVector;
	FVector2D Current = FVector2D::ZeroVector;
	double DownSeconds = 0.0;
};

UCLASS()
class POOLSNORKELER_API AUwhRefDeskPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AUwhRefDeskPlayerController();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void SetupInputComponent() override;
	virtual void PlayerTick(float DeltaTime) override;

	FUwhRefDesk* GetDesk() const { return Desk.Get(); }
	/** Taps completed since the last call (the HUD takes them once per frame). */
	TArray<FUwhDeskTap> TakeTaps();
	/** Where pointers are held right now, for the pressed look of a button. */
	const TArray<FUwhDeskPointer>& GetPointers() const { return Pointers; }
	/** The HUD calls this from DrawHUD; the controller uses it to make sure switching the 3D world
	    off never leaves the deck staring at a black screen. */
	void NotifyHudDrawn();

	/** A press that travels further than this fraction of the viewport height is a drag, not a tap. */
	UPROPERTY(EditAnywhere, Category = "RefDesk") float TapSlopFraction = 0.08f;
	/** A press held longer than this is not a tap (a palm resting on the glass). */
	UPROPERTY(EditAnywhere, Category = "RefDesk") float TapMaxSeconds = 2.0f;
	/** Stop rendering the pool behind the desk (battery and heat over a whole tournament day).
	    Undone automatically, for the rest of the session, if the HUD then misses 30 frames running. */
	UPROPERTY(EditAnywhere, Category = "RefDesk") bool bDisableWorldRendering = true;

protected:
	void OnTouchBegin(ETouchIndex::Type FingerIndex, FVector Location);
	void OnTouchMoved(ETouchIndex::Type FingerIndex, FVector Location);
	void OnTouchEnd(ETouchIndex::Type FingerIndex, FVector Location);
	void OnMouseDown();
	void OnMouseUp();
	/** Space bar = the buzzer, for a desk run on a laptop. */
	void OnSpaceBar();

	void PointerDown(int32 PointerId, const FVector2D& Screen);
	void PointerMoved(int32 PointerId, const FVector2D& Screen);
	void PointerUp(int32 PointerId, const FVector2D& Screen);
	FVector2D MouseScreenPosition() const;

	void ScheduleHaptics();
	void FireDueHaptics();
	static void PlayHaptic(EUwhDeskHaptic Type);
	void UpdateWorldRendering();
	void SetWorldRendering(bool bOn);

	TUniquePtr<FUwhRefDesk> Desk;
	TArray<FUwhDeskPointer> Pointers;
	TArray<FUwhDeskTap> Taps;
	/** (fire time in FPlatformTime::Seconds, pulse). */
	TArray<TPair<double, EUwhDeskHaptic>> ScheduledHaptics;

	/** PlayerTicks since DrawHUD last ran (reset by NotifyHudDrawn). */
	int32 TicksSinceHudDraw = 0;
	bool bHudHasDrawn = false;
	bool bWorldRenderingOff = false;
	/** Switching the world off once stopped the HUD drawing: never try again this session. */
	bool bWorldRenderingGaveUp = false;
	/** Mouse presses that arrive right after a touch are the same finger echoed (Windows touch
	    screens send both), so they are dropped. */
	double LastTouchSeconds = -1000.0;
};
