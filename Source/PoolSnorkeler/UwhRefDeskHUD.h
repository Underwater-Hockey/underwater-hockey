// PoolSnorkeler - Ref Desk HUD: every screen of the tournament manager, drawn on the canvas (no UMG,
// no textures, no new .uasset - the house rule), as an immediate-mode UI: each frame lays the
// current screen out in a 1280x720 reference frame fitted inside the safe area, draws it, and asks
// each button whether the tap that just finished landed on it. Screen-by-screen spec:
// docs/tournament_manager.md "The screens".
//
// The game clock and the scores are drawn as seven-segment digits built from rectangles, so they
// stay razor sharp at any size and read in direct sunlight on a pool deck (the engine's bitmap
// fonts go soft when scaled up to scoreboard size).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "UwhRefCore.h"
#include "UwhRefDeskPlayerController.h"
#include "UwhRefDeskHUD.generated.h"

class FUwhRefDesk;
class UFont;

/** A rectangle in the 1280x720 reference frame. */
struct FUwhDeskRect
{
	float X = 0.f;
	float Y = 0.f;
	float W = 0.f;
	float H = 0.f;

	FUwhDeskRect() {}
	FUwhDeskRect(float InX, float InY, float InW, float InH) : X(InX), Y(InY), W(InW), H(InH) {}

	float Right() const { return X + W; }
	float Bottom() const { return Y + H; }
	bool Contains(const FVector2D& Point) const
	{
		const float PointX = static_cast<float>(Point.X);
		const float PointY = static_cast<float>(Point.Y);
		return PointX >= X && PointX <= X + W && PointY >= Y && PointY <= Y + H;
	}
	FUwhDeskRect Inset(float Amount) const { return FUwhDeskRect(X + Amount, Y + Amount, W - 2.f * Amount, H - 2.f * Amount); }
};

enum class EUwhDeskStyle : uint8
{
	Normal,
	Primary,    // go: START, OK, GOAL
	Danger,     // STOP, destructive confirms
	Warn,       // penalties, things that need attention
	Return,     // a served penalty: send the player back in
	Timeout,
	Ghost,      // secondary / cancel
	Selected,   // a chosen chip
	TeamWhite,
	TeamBlack,
};

enum class EUwhDeskAlign : uint8 { Left, Centre, Right };

UCLASS()
class POOLSNORKELER_API AUwhRefDeskHUD : public AHUD
{
	GENERATED_BODY()

public:
	AUwhRefDeskHUD();

	virtual void DrawHUD() override;

	// ---- palette (high contrast for a sunlit deck; everything stays editable) -------------------
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor BackgroundColor = FLinearColor(0.012f, 0.02f, 0.035f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor PanelColor = FLinearColor(0.045f, 0.065f, 0.095f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor EdgeColor = FLinearColor(0.20f, 0.27f, 0.36f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor TextColor = FLinearColor(0.93f, 0.96f, 1.f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor DimTextColor = FLinearColor(0.56f, 0.64f, 0.74f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor ClockRunningColor = FLinearColor(0.80f, 1.f, 0.84f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor ClockStoppedColor = FLinearColor(1.f, 0.74f, 0.18f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor ClockBreakColor = FLinearColor(0.45f, 0.88f, 1.f, 1.f);
	UPROPERTY(EditAnywhere, Category = "RefDesk") FLinearColor ClockUrgentColor = FLinearColor(1.f, 0.25f, 0.22f, 1.f);
	/** Floor on the safe-area inset where the platform reports none (desktop). */
	UPROPERTY(EditAnywhere, Category = "RefDesk") float SafeAreaFallbackFraction = 0.02f;

protected:
	// ---- screens ------------------------------------------------------------------------------
	void DrawHome();
	void DrawSetup();
	void DrawLive();
	void DrawTeamPanel(UwhRef::Match& Game, UwhRef::Side Team, float PanelX);
	void DrawLog();
	void DrawReport();
	void DrawTeams();
	void DrawRoster();
	void DrawStandings();
	void DrawRules();

	// ---- sheets -------------------------------------------------------------------------------
	void DrawSheet();
	void DrawCapPadSheet();
	void DrawPenaltySheet();
	void DrawMenuSheet();
	void DrawClockSheet();
	void DrawConfirmSheet();
	void DrawKeyboardSheet();
	/** The card a sheet sits on; returns its rect. */
	FUwhDeskRect SheetCard(const FString& Title);

	// ---- overlays -----------------------------------------------------------------------------
	void DrawFlashTint();
	void DrawFlashBorder();
	/** The banner: in its own strip at the bottom of the live screen, as a toast at the top elsewhere. */
	void DrawBanner();

	// ---- shared pieces ------------------------------------------------------------------------
	/** Title bar; returns true when its back button (BackLabel, if any) was tapped. */
	bool DrawTopBar(const FString& Title, const FString& BackLabel);
	/** PREV / NEXT under a list spanning X..X+W. Page is clamped into range. */
	void DrawPager(int32& Page, int32 PageCount, float X, float W, float Y);
	/** "-  value  +" on one row; OutDelta is -1 / +1 on the frame a side is tapped. */
	bool DrawStepper(const FUwhDeskRect& Row, const FString& Name, const FString& Value, int32& OutDelta);

	// ---- widgets ------------------------------------------------------------------------------
	bool Button(const FUwhDeskRect& Rect, const FString& Text, EUwhDeskStyle Style, bool bEnabled = true, float TextSize = 26.f, bool bPulse = false);
	/** An invisible tap target (rows that draw their own content). */
	bool HitArea(const FUwhDeskRect& Rect);
	bool IsHeld(const FUwhDeskRect& Rect) const;
	void Fill(const FUwhDeskRect& Rect, const FLinearColor& Color);
	void Outline(const FUwhDeskRect& Rect, const FLinearColor& Color, float Thickness);
	/** Text with its top at Y; Size is the line height in reference px; MaxWidth (if > 0) shrinks it to fit. */
	void Label(const FString& Text, float X, float Y, float Size, const FLinearColor& Color, EUwhDeskAlign Align = EUwhDeskAlign::Left, float MaxWidth = 0.f);
	/** Text centred vertically in Rect (multi-line on '\n'), shrunk to fit its width. */
	void LabelIn(const FString& Text, const FUwhDeskRect& Rect, float Size, const FLinearColor& Color, EUwhDeskAlign Align = EUwhDeskAlign::Centre);
	float TextWidth(const FString& Text, float Size) const;
	/** "14:59", "59.4", "12": digits, ':' and '.' as seven-segment glyphs, centred in Rect. */
	void SevenSegment(const FString& Text, const FUwhDeskRect& Rect, const FLinearColor& Color);
	FLinearColor StyleFace(EUwhDeskStyle Style) const;
	FLinearColor StyleText(EUwhDeskStyle Style) const;
	/** 0..1 oscillation for things that want attention. */
	float Pulse(float Hz = 2.f) const;
	FVector2D ToReference(const FVector2D& Screen) const;

	// ---- per-frame state ----------------------------------------------------------------------
	FUwhRefDesk* Desk = nullptr;
	AUwhRefDeskPlayerController* DeskPC = nullptr;
	UFont* DeskFont = nullptr;
	float RefScale = 1.f;
	float OriginX = 0.f;
	float OriginY = 0.f;
	/** This frame's finished taps, in reference coordinates. A button that fires consumes its tap. */
	TArray<FUwhDeskTap> FrameTaps;
	/** False while a sheet is up and the screen under it is being drawn. */
	bool bInputEnabled = true;
	double FrameSeconds = 0.0;
};
