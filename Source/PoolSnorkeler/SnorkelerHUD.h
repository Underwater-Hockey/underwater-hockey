// PoolSnorkeler - canvas HUD, touch overlay and menus (no UMG assets).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "Fonts/SlateFontInfo.h"
#include "SnorkelerHUD.generated.h"

class ASnorkelerGameMode;
class UBreathComponent;
class UFont;
struct FCanvasUVTri;
struct FSnorkelerTouchState;
struct FSnorkelerMenuState;
struct FSnorkelerMenuItem;
struct FSnorkelerRigStatus;

/** Draws the score plate at the top centre, the AIR gauge top-left (beside MENU), the FLICK pill under
	the screen centre, the GOAL / READY / PLAY! banner plates, the touch overlay (docs/touch_controls.md)
	and - instead of all of that while it is open - the setup / pause menu.

	Everything is sized in points (GetPointScale(): viewport pixels per iOS point, from the view itself on
	an iPhone, from an 874 x 402 pt phone-sized reference elsewhere) and inset by
	ASnorkelerPlayerController::GetUiSafeArea(). Text is Roboto from the engine's own runtime font drawn at
	its real pixel size through FSlateFontInfo, so it stays sharp at any scale; nothing is smaller than
	11 pt. Shapes are translucent triangle lists (discs, rings, arcs, rounded plates), so overlapping
	scanlines never double up the alpha. No texture, material, UMG or new .uasset. */
UCLASS()
class POOLSNORKELER_API ASnorkelerHUD : public AHUD
{
	GENERATED_BODY()

public:
	ASnorkelerHUD();

	virtual void DrawHUD() override;

	/** Viewport pixels per point, refreshed at the top of every DrawHUD. 3 on a 3x iPhone at native
	    resolution; ~1.5 in a 1280 x 720 PIE window. */
	UFUNCTION(BlueprintPure, Category = "HUD") float GetPointScale() const { return PointScale; }

	/** How long the GOAL! plate stays up after a goal that has no restart phases (free swim), fading. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float GoalFlashSeconds = 2.f;
	/** How long PLAY! stays up after the buzzer (fading). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float PlayFlashSeconds = 1.5f;
	/** How far under the screen centre the FLICK pill's top edge sits, pt. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") float FlickDropPoints = 19.f;

	// ---- palette -------------------------------------------------------------
	// Authored as sRGB bytes (FColor), which is how they are specified in the design; the canvas
	// converts back on output.
	/** Plates behind world-overlay readouts: score, AIR, FLICK, banners. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiPlateColor = FLinearColor(FColor(6, 33, 58, 184));
	/** Menu tiles and rows. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiTileColor = FLinearColor(FColor(11, 51, 80, 240));
	/** The tile that is chosen / being played (it also gets the accent outline and pill). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiTileSelectedColor = FLinearColor(FColor(16, 70, 104, 245));
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiTextColor = FLinearColor(FColor(242, 248, 251, 255));
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiSecondaryTextColor = FLinearColor(FColor(169, 199, 214, 255));
	/** Court-line yellow: the selection, the primary button, the player's own team. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiAccentColor = FLinearColor(FColor(255, 210, 63, 255));
	/** Text and icons drawn on top of the accent. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiOnAccentColor = FLinearColor(FColor(10, 28, 42, 255));
	/** END GAME. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiDangerColor = FLinearColor(FColor(255, 122, 107, 255));
	/** 1 pt drop shadow under every piece of text drawn straight over the 3D view. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor UiShadowColor = FLinearColor(FColor(0, 12, 22, 225));
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor MenuDimColor = FLinearColor(FColor(4, 18, 31, 214));
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor GoalBannerColor = FLinearColor(FColor(255, 210, 63, 255));
	/** READY (the referees' one arm up). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor ReadyBannerColor = FLinearColor(FColor(242, 248, 251, 255));
	/** PLAY! flash on the buzzer. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor PlayBannerColor = FLinearColor(FColor(110, 240, 150, 255));
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Style") FLinearColor FlickPrimedColor = FLinearColor(FColor(91, 240, 176, 255));

	// ---- breath (the AIR gauge) ---------------------------------------------
	/** Gauge plate width, pt. It sits beside the MENU button (top-left), clear of the move-stick thumb. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathGaugeWidth = 190.f;
	/** Height of the SURFACE! warning as a fraction of the viewport height (0 = top, 1 = bottom). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathWarnScreenY = 0.62f;
	/** Flash rate of the low-breath pulse, Hz. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathPulseHz = 2.2f;
	/** Alpha the pulse dips to at its darkest (it always peaks at 1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float BreathPulseMinAlpha = 0.35f;
	/** Fill at a full lungful. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathFullColor = FLinearColor(FColor(125, 232, 247, 255));
	/** Fill at 50% (amber), blended to from BreathFullColor over 1.0 -> 0.5. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathMidColor = FLinearColor(FColor(255, 176, 32, 255));
	/** Fill at 25% and below (red), blended to from BreathMidColor over 0.5 -> 0.25. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathLowColor = FLinearColor(FColor(255, 74, 61, 255));
	/** The empty part of the bar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor BreathTrackColor = FLinearColor(FColor(0, 0, 0, 90));
	/** SUB BOOST bar fill (docs/substitutions.md). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") FLinearColor SubBoostColor = FLinearColor(FColor(168, 242, 92, 255));
	/** How far above the safe bottom edge the bench prompt plate sits, pt (clear of the thumbs). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Breath") float SubPromptBottomPoints = 24.f;

	// ---- touch overlay ------------------------------------------------------
	// Geometry comes entirely from ASnorkelerPlayerController (it owns the layout and the finger
	// tracking); everything here is colour.
	/** DIVE / RISE / VIEW / MENU face. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchFaceColor = FLinearColor(FColor(6, 33, 58, 158));
	/** STICK face, a little more solid because it is the button pressed most. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchStickFaceColor = FLinearColor(FColor(6, 33, 58, 190));
	/** Button rims and the move-stick ring. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchOutlineColor = FLinearColor(FColor(242, 248, 251, 140));
	/** Tint of a held button / a deflected thumb. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchActiveColor = FLinearColor(FColor(95, 227, 245, 255));
	/** The STICK button's filling arc, which reaches all the way round at FlickHoldTime. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchFlickArcColor = FLinearColor(FColor(91, 240, 176, 255));
	/** Ring round STICK while a press would steal the puck another swimmer is carrying. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchStealColor = FLinearColor(FColor(46, 255, 82, 255));
	/** Ring and caption on the move stick once the thumb is past SprintThreshold. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") FLinearColor TouchSprintColor = FLinearColor(FColor(255, 210, 63, 255));
	/** Opacity multiplier on DIVE / RISE / STICK while the pawn is on auto-pilot (a dead-ball restart,
	    when the pawn ignores that input). MENU and VIEW keep working, so they are not dimmed. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Touch") float TouchAutoPilotOpacity = 0.4f;

	// ---- camera rig (docs/camera_rig.md) ------------------------------------
	/** Width of the bottom-centre position strip plate, pt (clamped to the safe width). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Camera rig") float RigStripWidth = 340.f;
	/** The field-of-view wedge drawn from the carriage marker along the pan direction. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Camera rig") FLinearColor RigWedgeColor = FLinearColor(FColor(95, 227, 245, 90));
	/** The wedge's centre line (the vector the lens points along) and the tilt needle. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD|Camera rig") FLinearColor RigAimColor = FLinearColor(FColor(95, 227, 245, 255));

protected:
	// ---- the pieces ----------------------------------------------------------
	/** CanvasOrigin, PointScale and the safe-area insets for this frame. */
	void UpdateFrameMetrics();
	/** [pip] WHITE  1 : 0  BLACK [pip] on a plate at the top centre, the game type underneath. */
	void DrawScorePlate(const ASnorkelerGameMode& GM);
	/** AIR gauge (bar + seconds) beside the MENU button, and the SURFACE! warning when the lungs are
	    empty. Draws nothing without a breath component. */
	void DrawBreathGauge(const UBreathComponent* BreathComp, const FSnorkelerTouchState* TouchState);
	/** FLICK pill with its power bar, under the screen centre. */
	void DrawFlickPill(float Power);
	/** SUB BOOST bar under the AIR plate, while it is charging or has anything left. */
	void DrawSubBoostGauge(const UBreathComponent* BreathComp, float GaugeLeft, float GaugeTop, float GaugeW);
	/** SUBBED OFF / SUB CALLED / YOU'RE UP plate at the bottom centre while the human is subbed off. */
	void DrawSubPrompt(const ASnorkelerGameMode& GM, const FSnorkelerTouchState* TouchState);
	/** GOAL / READY / PLAY! plates, off the game mode's match phase and timestamps. */
	void DrawBanners(const ASnorkelerGameMode& GM, const UWorld& World);
	void DrawBannerPlate(const FString& Eyebrow, const FString& Headline, const FLinearColor& HeadlineColor, const FString& Detail, float Opacity);
	/** Move stick, the STICK / DIVE / RISE cluster, VIEW and MENU, flick aim and the TouchDebug readout; on
	    the camera rig AUTO and the ZOOM slider instead of the cluster. */
	void DrawTouchControls(const FSnorkelerTouchState& State);
	/** CAMERA RIG (docs/camera_rig.md): the bottom-centre position strip (pool, court, goals, carriage, the
	    pan / FOV wedge, the puck), the tilt gauge beside it, the BELT / PAN / TILT / ZOOM readouts and the
	    AUTO TRACKING / MANUAL word; the desktop key hints when TouchState is null. */
	void DrawCameraRigHud(const FSnorkelerRigStatus& Status, const FSnorkelerTouchState* TouchState);
	/** The whole setup / pause / settings / player menu, over a dimmed screen. */
	void DrawSetupMenu(const FSnorkelerMenuState& Menu);
	void DrawMenuItem(const FSnorkelerMenuItem& Item);

	// ---- text ------------------------------------------------------------------
	/** Loads the engine's Roboto composite font once. Falls back to GEngine's large font (scaled, legacy
	    path) if the runtime font or the engine font services are unavailable. */
	void ResolveUiFont();
	FSlateFontInfo MakeUiFont(float SizePt, bool bBold) const;
	float GetCanvasDpi() const;
	/** Canvas-pixel size of Text at SizePt. */
	FVector2D MeasureUiText(const FString& Text, float SizePt, bool bBold) const;
	/** Draws Text with (AnchorX, AnchorY) at the fraction (AlignX, AlignY) of its box: 0,0 top-left,
	    0.5,0.5 centred, 1,0.5 right-aligned. Returns the measured size. */
	FVector2D DrawUiText(const FString& Text, float AnchorX, float AnchorY, float SizePt, bool bBold,
		const FLinearColor& TextColor, float AlignX = 0.f, float AlignY = 0.f, bool bShadow = false);
	/** Text shortened with "..." until it fits MaxWidth. */
	FString FitUiText(const FString& Text, float SizePt, bool bBold, float MaxWidth) const;
	/** The size, between MinPt and SizePt, at which Text fits MaxWidth (MinPt if it never does). For labels a
	    translation can make much longer than the English they were laid out for. */
	float FitUiTextSize(const FString& Text, float SizePt, float MinPt, bool bBold, float MaxWidth) const;
	/** Greedy word wrap into at most MaxLines lines (the last one ellipsised); a run too wide for a line on its
	    own (Japanese and Chinese have no spaces) breaks between characters. Returns the lines drawn. */
	int32 DrawWrappedUiText(const FString& Text, float TextLeft, float TextTop, float MaxWidth, float SizePt,
		bool bBold, const FLinearColor& TextColor, int32 MaxLines);

	// ---- shapes ----------------------------------------------------------------
	// Every shape is a translucent triangle list on the canvas's white texture.
	void DrawDisc(const FVector2D& Centre, float Radius, const FLinearColor& DiscColor);
	/** Ring of the given thickness centred on Radius. */
	void DrawRing(const FVector2D& Centre, float Radius, float Thickness, const FLinearColor& RingColor);
	/** Fraction (0..1) of a ring, starting at 12 o'clock and going clockwise. */
	void DrawArc(const FVector2D& Centre, float Radius, float Thickness, float Fraction, const FLinearColor& ArcColor);
	/** Part of a ring between two screen angles (degrees, 0 = screen-right, growing clockwise on screen). */
	void DrawArcBetween(const FVector2D& Centre, float Radius, float Thickness, float FromDegrees, float ToDegrees, const FLinearColor& ArcColor);
	/** Filled fan: Centre, then the arc of Radius between the two screen angles (a field-of-view wedge). */
	void DrawWedge(const FVector2D& Centre, float Radius, float FromDegrees, float ToDegrees, const FLinearColor& WedgeColor);
	/** Filled rounded rectangle. */
	void DrawPlate(float PlateLeft, float PlateTop, float PlateWidth, float PlateHeight, float Radius, const FLinearColor& PlateColor);
	/** Rounded-rectangle outline drawn inside the rectangle's edge. */
	void DrawPlateOutline(float PlateLeft, float PlateTop, float PlateWidth, float PlateHeight, float Radius, float Thickness, const FLinearColor& LineColor);
	void DrawThickLine(const FVector2D& From, const FVector2D& To, float Thickness, const FLinearColor& LineColor);
	/** A ">"-style chevron centred on Centre, pointing along Direction (unit vector). */
	void DrawChevron(const FVector2D& Centre, const FVector2D& Direction, float HalfSize, float Thickness, const FLinearColor& ChevronColor);
	/** One team pip: white or black disc, with the accent ring when it is the player. */
	void DrawTeamPip(const FVector2D& Centre, float Radius, bool bWhiteTeam, bool bYou);
	/** A yellow CURRENT / PLAYING pill whose top-right corner is at (RightX, TopY). */
	void DrawPill(const FString& Text, float RightX, float TopY);

	/** Adds one flat-coloured triangle to ShapeTris; FlushShapes hands them to the canvas. */
	void AddShapeTri(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FLinearColor& TriColor);
	void FlushShapes();
	/** Rounded-rectangle outline points, clockwise from the top-left corner, CornerSegments + 1 per corner
	    (so an outer and an inner outline built with the same count pair up vertex for vertex). */
	void BuildRoundedRectPoints(float RectLeft, float RectTop, float RectWidth, float RectHeight, float Radius, int32 CornerSegments, TArray<FVector2D>& OutPoints) const;
	int32 CircleSegmentsFor(float Radius) const;

	/** Shorthand: points to canvas pixels. */
	float Pt(float Points) const { return Points * PointScale; }

	// ---- per-frame metrics -------------------------------------------------------
	float PointScale = 1.f;
	/** Safe-area insets re-expressed from the canvas edges (the canvas may already be the engine's
	    safe-zone canvas, see UpdateFrameMetrics). */
	float SafeAreaLeft = 0.f;
	float SafeAreaTop = 0.f;
	float SafeAreaRight = 0.f;
	float SafeAreaBottom = 0.f;
	/** Where this frame's canvas origin sits in viewport pixels. UGameViewportClient wraps every HUD in
	    UCanvas::ApplySafeZoneTransform, so on a phone the canvas starts at the safe-area inset, not at
	    (0, 0). Everything handed over in viewport pixels (touch overlay, menu) subtracts this to draw. */
	FVector2D CanvasOrigin = FVector2D::ZeroVector;

	UPROPERTY(Transient) TObjectPtr<UFont> UiFont;
	bool bUiFontResolved = false;
	/** Scratch triangle list, reused every frame. */
	TArray<FCanvasUVTri> ShapeTris;
};
