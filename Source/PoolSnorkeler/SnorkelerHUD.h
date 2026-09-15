// PoolSnorkeler - canvas scoreboard (no UMG assets).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "SnorkelerHUD.generated.h"

class UBreathComponent;
class UFont;
struct FSnorkelerTouchState;

/** Draws "WHITE n : n BLACK" at the top of the screen, the restart banners ("GOAL! WHITE -
	returning to walls" while the referees restart the match, READY, then a PLAY! flash on the
	buzzer), the FLICK marker under the crosshair while the local swimmer has a flick primed, the
	breath-hold bar bottom-left, and - when ASnorkelerPlayerController says the touch controls are
	on - the on-screen touch overlay (docs/touch_controls.md).

	Everything is scaled by GetUiScale() (min(ClipX/1280, ClipY/720), the scale the breath bar always
	used) and inset by the platform's safe area, so the whole HUD reads the same on a 1280x720 window
	and on a 2556x1179 phone with a Dynamic Island. */
UCLASS()
class POOLSNORKELER_API ASnorkelerHUD : public AHUD
{
	GENERATED_BODY()

public:
	ASnorkelerHUD();

	virtual void DrawHUD() override;

	/** One scale for the whole HUD: min(ClipX / 1280, ClipY / 720), clamped. Every text scale and
	    every pixel size on this class is quoted at that 1280x720 reference and multiplied by this,
	    so the score, the banners, the FLICK marker, the breath bar and the touch overlay all grow
	    together. Before this existed only the breath bar scaled, and the scoreboard rendered at
	    ~60% of its intended relative size on a phone. Returns 1 with no canvas. */
	UFUNCTION(BlueprintPure, Category = "HUD") float GetUiScale() const;

	/** Clamp on GetUiScale(), so a tiny window or an 8K screen stays legible. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float UiScaleMin = 0.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float UiScaleMax = 4.f;
	/** Floor on the safe-area inset as a fraction of the viewport, used when the platform reports no
	    safe zone (any desktop monitor). Matches ASnorkelerPlayerController's own default. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float SafeAreaFallbackFraction = 0.04f;

	/** How long the GOAL! banner stays up (it fades out over this window). With the referee
	    restarts the banner is held for the whole GoalSignal / PuckReturn phase and this is only the
	    fade once play is live again. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float GoalFlashSeconds = 2.f;
	/** How long PLAY! stays up after the buzzer (fading). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float PlayFlashSeconds = 1.5f;
	/** Scoreboard text scale. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float ScoreScale = 1.6f;
	/** GOAL! banner text scale. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float GoalScale = 3.2f;
	/** Distance of the scoreboard baseline from the top of the viewport, in pixels. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float ScoreTopMargin = 24.f;
	/** Text scale of the primed-flick marker. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float FlickScale = 0.85f;
	/** How far under the screen centre the FLICK marker sits, in pixels. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float FlickDropPixels = 26.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") FLinearColor NeutralColor = FLinearColor(0.85f, 0.90f, 0.95f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") FLinearColor PlayerTeamColor = FLinearColor(1.f, 0.84f, 0.20f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") FLinearColor GoalBannerColor = FLinearColor(1.f, 0.92f, 0.35f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") FLinearColor FlickPrimedColor = FLinearColor(0.35f, 1.f, 0.75f, 1.f);
	/** READY banner (the referees' one arm up). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") FLinearColor ReadyBannerColor = FLinearColor(0.95f, 0.95f, 1.f, 1.f);
	/** PLAY! flash on the buzzer. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") FLinearColor PlayBannerColor = FLinearColor(0.35f, 1.f, 0.55f, 1.f);

	// ---- breath indicator ---------------------------------------------------
	// All pixel sizes below are quoted at a 1280x720 reference and multiplied by
	// min(ClipX / 1280, ClipY / 720) before they are drawn.
	/** Bar width at the reference resolution, px. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathBarWidth = 320.f;
	/** Bar height at the reference resolution, px. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathBarHeight = 18.f;
	/** Gap from the left edge of the viewport to the bar, reference px. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathBarMarginX = 28.f;
	/** Gap from the bottom edge of the viewport to the bottom of the bar, reference px. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathBarMarginY = 34.f;
	/** Thickness of the dark backing around the fill, reference px. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathBarBorder = 2.f;
	/** Text scale of the "BREATH  12.3 s" line above the bar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathTextScale = 1.0f;
	/** Text scale of the "effort x1.6" readout next to it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathEffortScale = 0.8f;
	/** Text scale of the centred SURFACE! warning. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathWarnScale = 2.4f;
	/** Height of the SURFACE! warning as a fraction of the viewport height (0 = top, 1 = bottom). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathWarnScreenY = 0.62f;
	/** Flash rate of the low-breath pulse, Hz. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathPulseHz = 2.2f;
	/** Alpha the pulse dips to at its darkest (it always peaks at 1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathPulseMinAlpha = 0.35f;

	/** Fill at a full lungful. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathFullColor = FLinearColor(0.55f, 0.95f, 1.f, 1.f);
	/** Fill at 50% and below (amber), lerped to from BreathFullColor over 1.0 -> 0.5. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathMidColor = FLinearColor(1.f, 0.72f, 0.15f, 1.f);
	/** Fill at 25% and below (red), lerped to from BreathMidColor over 0.5 -> 0.25. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathLowColor = FLinearColor(1.f, 0.24f, 0.18f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathBackingColor = FLinearColor(0.015f, 0.04f, 0.06f, 0.7f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathLabelColor = FLinearColor(0.85f, 0.90f, 0.95f, 0.95f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathEffortColor = FLinearColor(0.70f, 0.80f, 0.88f, 0.80f);

	// ---- touch overlay ------------------------------------------------------
	// Geometry comes entirely from ASnorkelerPlayerController (it owns the layout and the finger
	// tracking); everything here is colour and line weight. Reference pixels, as above.
	/** Base opacity of the stick ring and the button discs when nothing is touching them. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") float TouchOpacity = 0.26f;
	/** Opacity of a button (or the thumb disc) that is being held. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") float TouchActiveOpacity = 0.62f;
	/** Line weight of the stick ring and the button outlines, reference px. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") float TouchLineThickness = 2.f;
	/** Thumb disc radius as a fraction of the stick ring radius. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") float TouchThumbFraction = 0.42f;
	/** Button label text scale (multiplied by GetUiScale()). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") float TouchLabelScale = 0.72f;
	/** Segments used for a ring or an arc. 32 is already smooth at phone sizes. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") int32 TouchCircleSegments = 32;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchBaseColor = FLinearColor(0.92f, 0.96f, 1.f, 1.f);
	/** Tint of a held button / a deflected thumb. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchActiveColor = FLinearColor(0.45f, 0.95f, 1.f, 1.f);
	/** The STICK button's filling arc, which reaches all the way round at FlickHoldTime. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchFlickArcColor = FLinearColor(0.35f, 1.f, 0.75f, 1.f);
	/** Outline on STICK while a press would steal the puck another swimmer is carrying. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchStealColor = FLinearColor(0.18f, 1.f, 0.32f, 1.f);

	// ---- game setup menu ------------------------------------------------------
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Menu") FLinearColor MenuDimColor = FLinearColor(0.0f, 0.02f, 0.05f, 0.72f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Menu") FLinearColor MenuTileColor = FLinearColor(0.03f, 0.16f, 0.26f, 0.9f);
	/** The setup being played right now. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Menu") FLinearColor MenuCurrentColor = FLinearColor(0.05f, 0.36f, 0.48f, 0.95f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Menu") FLinearColor MenuOutlineColor = FLinearColor(0.55f, 0.95f, 1.f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Menu") FLinearColor MenuTextColor = FLinearColor(1.f, 1.f, 1.f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Menu") FLinearColor MenuDetailColor = FLinearColor(0.75f, 0.9f, 0.95f, 1.f);
	/** Tint of the SPRINT pip drawn on the stick ring once the thumb is past SprintThreshold. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchSprintColor = FLinearColor(1.f, 0.84f, 0.20f, 1.f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchLabelColor = FLinearColor(0.95f, 0.97f, 1.f, 0.9f);

protected:
	/** Bottom-left breath bar + readouts, and the centred SURFACE! warning. Draws nothing at all if
	    BreathComp is null, so a pawn without the component simply has no breath UI. */
	void DrawBreathIndicator(const UBreathComponent* BreathComp, UFont* InFont, float InUiScale);

	/** The whole touch overlay: the floating stick's base ring + thumb disc, the four button discs
	    with their labels, and the filling arc on STICK that shows the flick threshold approaching.
	    Called from DrawHUD only when the player controller reports the touch controls are on. */
	void DrawTouchControls(const FSnorkelerTouchState& State, UFont* InFont, float InUiScale);
	/** The game setup menu: a dimmed screen, the page's title / subtitle / section headings and the
	    controller's tiles (home page: Resume, Free swim, 1v1, 3v3, 6v6, Settings; settings page: the
	    three venues and Back). Drawn instead of the touch overlay and the banners while it is open. */
	void DrawSetupMenu(const struct FSnorkelerMenuState& Menu, UFont* InFont);

	// ---- canvas primitives --------------------------------------------------
	// AHUD gives us rectangles, lines and text and nothing else, so the discs and rings are built
	// out of those. Cheap at HUD sizes and completely free of texture / material dependencies.
	/** Filled circle, drawn as horizontal scanline rectangles. */
	void DrawDisc(const FVector2D& Centre, float Radius, const FLinearColor& DiscColor);
	/** Circle outline. */
	void DrawRing(const FVector2D& Centre, float Radius, float Thickness, const FLinearColor& RingColor);
	/** Fraction (0..1) of a circle outline, starting at 12 o'clock and going clockwise. */
	void DrawArc(const FVector2D& Centre, float Radius, float Thickness, float Fraction, const FLinearColor& ArcColor);
	/** Text centred on a point (the label inside a button). */
	void DrawCentredText(const FString& Text, const FVector2D& Centre, UFont* InFont, float InScale, const FLinearColor& TextColor);

	// ---- safe area ----------------------------------------------------------
	// Recomputed at the top of every DrawHUD from ASnorkelerPlayerController::GetSafeAreaPadding, in
	// viewport pixels, so the scoreboard clears the Dynamic Island and the breath bar clears the
	// home indicator. Plain floats rather than a struct member so this header pulls in nothing.
	float SafeAreaLeft = 0.f;
	float SafeAreaTop = 0.f;
	float SafeAreaRight = 0.f;
	float SafeAreaBottom = 0.f;

	/** Where this frame's canvas origin sits in viewport pixels. UGameViewportClient wraps every HUD in
	    UCanvas::ApplySafeZoneTransform, so on a phone the canvas starts at the safe-area inset, not at
	    (0, 0). Anything handed over in viewport pixels (the touch overlay) subtracts this to draw. */
	FVector2D CanvasOrigin = FVector2D::ZeroVector;
};
