// PoolSnorkeler - canvas scoreboard (no UMG assets).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "SnorkelerHUD.generated.h"

class UBreathComponent;
class UFont;

/** Draws "WHITE n : n BLACK" at the top of the screen, a fading GOAL! banner, the FLICK
	marker under the crosshair while the local swimmer has a flick primed, and the breath-hold
	bar bottom-left. */
UCLASS()
class POOLSNORKELER_API ASnorkelerHUD : public AHUD
{
	GENERATED_BODY()

public:
	ASnorkelerHUD();

	virtual void DrawHUD() override;

	/** How long the GOAL! banner stays up (it fades out over this window). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float GoalFlashSeconds = 2.f;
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

protected:
	/** Bottom-left breath bar + readouts, and the centred SURFACE! warning. Draws nothing at all if
	    BreathComp is null, so a pawn without the component simply has no breath UI. */
	void DrawBreathIndicator(const UBreathComponent* BreathComp, UFont* InFont, float InUiScale);
};
