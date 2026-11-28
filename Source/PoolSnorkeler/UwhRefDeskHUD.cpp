#include "UwhRefDeskHUD.h"
#include "SnorkelerPlayerController.h"
#include "UwhRefDesk.h"
#include "UwhRefDeskGameMode.h"

#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"

using UwhRefDeskText::ToF;
using UwhRefDeskText::ToStd;

namespace
{
	FLinearColor RefHudMix(const FLinearColor& A, const FLinearColor& B, float T)
	{
		const float Alpha = FMath::Clamp(T, 0.f, 1.f);
		return FLinearColor(FMath::Lerp(A.R, B.R, Alpha), FMath::Lerp(A.G, B.G, Alpha), FMath::Lerp(A.B, B.B, Alpha), FMath::Lerp(A.A, B.A, Alpha));
	}

	FLinearColor RefHudAlpha(FLinearColor Color, float Alpha)
	{
		Color.A = FMath::Clamp(Alpha, 0.f, 1.f);
		return Color;
	}

	FString RefHudClock(int64 Value, bool bTenths = false)
	{
		return ToF(UwhRef::FormatClock(Value, bTenths));
	}

	/** Seven-segment masks, bit 0 = top, then clockwise (top-right, bottom-right, bottom, bottom-left,
	    top-left), bit 6 = middle. */
	const uint8 RefHudSegments[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };

	const float RefHudWidth = 1280.f;
	const float RefHudHeight = 720.f;

	int32 RefHudPageCount(int32 Items, int32 PerPage)
	{
		return FMath::Max(1, (Items + PerPage - 1) / FMath::Max(1, PerPage));
	}

	/** The events the log shows by default: what a score sheet records, not every buzzer. */
	bool RefHudIsKeyEvent(UwhRef::EventKind Kind)
	{
		switch (Kind)
		{
		case UwhRef::EventKind::PlayStart:
		case UwhRef::EventKind::PlayStop:
		case UwhRef::EventKind::EndsSwapped:
		case UwhRef::EventKind::TimeoutEnd:
		case UwhRef::EventKind::PenaltyServing:
		case UwhRef::EventKind::PenaltyShotStarted:
			return false;
		default:
			return true;
		}
	}
}

AUwhRefDeskHUD::AUwhRefDeskHUD()
{
	PrimaryActorTick.bCanEverTick = false;
}

// =================================================================================================
// Frame
// =================================================================================================
FVector2D AUwhRefDeskHUD::ToReference(const FVector2D& Screen) const
{
	const float Scale = FMath::Max(0.01f, RefScale);
	return FVector2D((static_cast<float>(Screen.X) - OriginX) / Scale, (static_cast<float>(Screen.Y) - OriginY) / Scale);
}

void AUwhRefDeskHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas || !GEngine) { return; }

	DeskPC = Cast<AUwhRefDeskPlayerController>(PlayerOwner);
	Desk = DeskPC ? DeskPC->GetDesk() : nullptr;
	DeskFont = GEngine->GetLargeFont();
	if (!Desk || !DeskFont) { return; }
	DeskPC->NotifyHudDrawn();
	FrameSeconds = FUwhRefDesk::RealSeconds();

	// --- fit the 1280x720 reference frame inside the safe area (Dynamic Island, home indicator).
	const FSnorkelerSafeArea Safe = ASnorkelerPlayerController::GetSafeAreaPadding(
		FMath::RoundToInt(Canvas->ClipX), FMath::RoundToInt(Canvas->ClipY), SafeAreaFallbackFraction);
	const float AvailW = FMath::Max(1.f, static_cast<float>(Canvas->ClipX) - Safe.Left - Safe.Right);
	const float AvailH = FMath::Max(1.f, static_cast<float>(Canvas->ClipY) - Safe.Top - Safe.Bottom);
	RefScale = FMath::Max(0.1f, FMath::Min(AvailW / RefHudWidth, AvailH / RefHudHeight));
	OriginX = Safe.Left + (AvailW - RefHudWidth * RefScale) * 0.5f;
	OriginY = Safe.Top + (AvailH - RefHudHeight * RefScale) * 0.5f;

	FrameTaps.Reset();
	for (const FUwhDeskTap& Tap : DeskPC->TakeTaps())
	{
		FUwhDeskTap Reference;
		Reference.Down = ToReference(Tap.Down);
		Reference.Up = ToReference(Tap.Up);
		FrameTaps.Add(Reference);
	}

	DrawRect(BackgroundColor, 0.f, 0.f, static_cast<float>(Canvas->ClipX), static_cast<float>(Canvas->ClipY));
	DrawFlashTint();

	const bool bSheet = Desk->Sheet != EUwhDeskSheet::None;
	bInputEnabled = !bSheet;
	switch (Desk->Screen)
	{
	case EUwhDeskScreen::Home:      DrawHome(); break;
	case EUwhDeskScreen::Setup:     DrawSetup(); break;
	case EUwhDeskScreen::Live:      DrawLive(); break;
	case EUwhDeskScreen::Log:       DrawLog(); break;
	case EUwhDeskScreen::Report:    DrawReport(); break;
	case EUwhDeskScreen::Teams:     DrawTeams(); break;
	case EUwhDeskScreen::Roster:    DrawRoster(); break;
	case EUwhDeskScreen::Standings: DrawStandings(); break;
	case EUwhDeskScreen::Rules:     DrawRules(); break;
	}

	// A button above may have opened a sheet this very frame; it is drawn from the next one.
	if (bSheet && Desk->Sheet != EUwhDeskSheet::None)
	{
		DrawRect(FLinearColor(0.f, 0.f, 0.f, 0.72f), 0.f, 0.f, static_cast<float>(Canvas->ClipX), static_cast<float>(Canvas->ClipY));
		bInputEnabled = true;
		DrawSheet();
	}
	DrawBanner();
	DrawFlashBorder();
	FrameTaps.Reset();
}

// =================================================================================================
// Widgets
// =================================================================================================
float AUwhRefDeskHUD::Pulse(float Hz) const
{
	return 0.5f + 0.5f * FMath::Sin(static_cast<float>(FrameSeconds) * 2.f * UE_PI * Hz);
}

void AUwhRefDeskHUD::Fill(const FUwhDeskRect& Rect, const FLinearColor& Color)
{
	if (Color.A <= 0.f || Rect.W <= 0.f || Rect.H <= 0.f) { return; }
	DrawRect(Color, OriginX + Rect.X * RefScale, OriginY + Rect.Y * RefScale, Rect.W * RefScale, Rect.H * RefScale);
}

void AUwhRefDeskHUD::Outline(const FUwhDeskRect& Rect, const FLinearColor& Color, float Thickness)
{
	const float Line = FMath::Max(0.5f, Thickness);
	Fill(FUwhDeskRect(Rect.X, Rect.Y, Rect.W, Line), Color);
	Fill(FUwhDeskRect(Rect.X, Rect.Bottom() - Line, Rect.W, Line), Color);
	Fill(FUwhDeskRect(Rect.X, Rect.Y + Line, Line, Rect.H - 2.f * Line), Color);
	Fill(FUwhDeskRect(Rect.Right() - Line, Rect.Y + Line, Line, Rect.H - 2.f * Line), Color);
}

float AUwhRefDeskHUD::TextWidth(const FString& Text, float Size) const
{
	if (!DeskFont || Text.IsEmpty()) { return 0.f; }
	const float CharHeight = FMath::Max(1.f, DeskFont->GetMaxCharHeight());
	return static_cast<float>(DeskFont->GetStringSize(*Text)) * (Size / CharHeight);
}

void AUwhRefDeskHUD::Label(const FString& Text, float X, float Y, float Size, const FLinearColor& Color, EUwhDeskAlign Align, float MaxWidth)
{
	if (!DeskFont || Text.IsEmpty() || Color.A <= 0.f) { return; }
	float DrawSize = Size;
	const float Width = TextWidth(Text, Size);
	if (MaxWidth > 0.f && Width > MaxWidth) { DrawSize = Size * MaxWidth / Width; }
	const float DrawWidth = TextWidth(Text, DrawSize);
	float Left = X;
	if (Align == EUwhDeskAlign::Centre) { Left -= DrawWidth * 0.5f; }
	else if (Align == EUwhDeskAlign::Right) { Left -= DrawWidth; }
	// When the text was shrunk it is re-centred on the line it was asked for.
	const float Top = Y + (Size - DrawSize) * 0.5f;
	const float FontScale = DrawSize * RefScale / FMath::Max(1.f, DeskFont->GetMaxCharHeight());
	DrawText(Text, Color, OriginX + Left * RefScale, OriginY + Top * RefScale, DeskFont, FontScale);
}

void AUwhRefDeskHUD::LabelIn(const FString& Text, const FUwhDeskRect& Rect, float Size, const FLinearColor& Color, EUwhDeskAlign Align)
{
	TArray<FString> Lines;
	Text.ParseIntoArray(Lines, TEXT("\n"), false);
	if (Lines.Num() == 0) { return; }
	const float Pad = FMath::Min(14.f, Rect.W * 0.08f);
	const float LineHeight = FMath::Min(Size, (Rect.H - 4.f) / static_cast<float>(Lines.Num()));
	const float BlockHeight = LineHeight * static_cast<float>(Lines.Num());
	float LineY = Rect.Y + (Rect.H - BlockHeight) * 0.5f;
	for (const FString& Line : Lines)
	{
		const float X = Align == EUwhDeskAlign::Left ? Rect.X + Pad : (Align == EUwhDeskAlign::Right ? Rect.Right() - Pad : Rect.X + Rect.W * 0.5f);
		Label(Line, X, LineY, LineHeight, Color, Align, Rect.W - 2.f * Pad);
		LineY += LineHeight;
	}
}

FLinearColor AUwhRefDeskHUD::StyleFace(EUwhDeskStyle Style) const
{
	switch (Style)
	{
	case EUwhDeskStyle::Primary:   return FLinearColor(0.07f, 0.50f, 0.25f, 1.f);
	case EUwhDeskStyle::Danger:    return FLinearColor(0.70f, 0.10f, 0.10f, 1.f);
	case EUwhDeskStyle::Warn:      return FLinearColor(0.90f, 0.58f, 0.05f, 1.f);
	case EUwhDeskStyle::Return:    return FLinearColor(0.04f, 0.62f, 0.72f, 1.f);
	case EUwhDeskStyle::Timeout:   return FLinearColor(0.38f, 0.22f, 0.68f, 1.f);
	case EUwhDeskStyle::Ghost:     return FLinearColor(0.03f, 0.045f, 0.07f, 1.f);
	case EUwhDeskStyle::Selected:  return FLinearColor(0.08f, 0.44f, 0.78f, 1.f);
	case EUwhDeskStyle::TeamWhite: return FLinearColor(0.93f, 0.95f, 0.98f, 1.f);
	case EUwhDeskStyle::TeamBlack: return FLinearColor(0.f, 0.f, 0.f, 1.f);
	case EUwhDeskStyle::Normal:
	default:                       return FLinearColor(0.11f, 0.16f, 0.23f, 1.f);
	}
}

FLinearColor AUwhRefDeskHUD::StyleText(EUwhDeskStyle Style) const
{
	switch (Style)
	{
	case EUwhDeskStyle::Warn:
	case EUwhDeskStyle::TeamWhite: return FLinearColor(0.03f, 0.03f, 0.04f, 1.f);
	default:                       return TextColor;
	}
}

bool AUwhRefDeskHUD::IsHeld(const FUwhDeskRect& Rect) const
{
	if (!DeskPC) { return false; }
	for (const FUwhDeskPointer& Pointer : DeskPC->GetPointers())
	{
		if (Rect.Contains(ToReference(Pointer.Down)) && Rect.Contains(ToReference(Pointer.Current))) { return true; }
	}
	return false;
}

bool AUwhRefDeskHUD::HitArea(const FUwhDeskRect& Rect)
{
	if (!bInputEnabled) { return false; }
	for (int32 Index = 0; Index < FrameTaps.Num(); ++Index)
	{
		if (Rect.Contains(FrameTaps[Index].Down) && Rect.Contains(FrameTaps[Index].Up))
		{
			FrameTaps.RemoveAt(Index);
			if (Desk) { Desk->TapFeedback(); }
			return true;
		}
	}
	return false;
}

bool AUwhRefDeskHUD::Button(const FUwhDeskRect& Rect, const FString& Text, EUwhDeskStyle Style, bool bEnabled, float TextSize, bool bPulse)
{
	FLinearColor Face = StyleFace(Style);
	FLinearColor Ink = StyleText(Style);
	if (!bEnabled)
	{
		Face = RefHudMix(Face, BackgroundColor, 0.65f);
		Ink = RefHudAlpha(Ink, 0.38f);
	}
	else if (bInputEnabled && IsHeld(Rect))
	{
		Face = RefHudMix(Face, FLinearColor::White, 0.30f);
	}
	else if (bPulse)
	{
		Face = RefHudMix(Face, FLinearColor::White, 0.28f * Pulse(1.6f));
	}
	Fill(Rect, Face);
	Outline(Rect, Style == EUwhDeskStyle::TeamBlack ? FLinearColor(0.85f, 0.88f, 0.92f, 1.f) : RefHudMix(Face, FLinearColor::White, 0.18f), 2.f);
	if (!Text.IsEmpty()) { LabelIn(Text, Rect, TextSize, Ink); }
	return bEnabled && HitArea(Rect);
}

void AUwhRefDeskHUD::SevenSegment(const FString& Text, const FUwhDeskRect& Rect, const FLinearColor& Color)
{
	if (Text.IsEmpty()) { return; }
	float Height = Rect.H;
	auto GlyphWidth = [](TCHAR Ch, float H) { return (Ch == TEXT(':') || Ch == TEXT('.')) ? H * 0.20f : H * 0.56f; };
	auto TotalWidth = [&Text, &GlyphWidth](float H)
	{
		float Total = 0.f;
		for (int32 Index = 0; Index < Text.Len(); ++Index) { Total += GlyphWidth(Text[Index], H) + H * 0.10f; }
		return Total - H * 0.10f;
	};
	if (TotalWidth(Height) > Rect.W) { Height *= Rect.W / TotalWidth(Height); }
	const float Thick = Height * 0.12f;
	const float Gap = Thick * 0.18f;
	const FLinearColor Unlit = RefHudAlpha(Color, 0.07f);
	float CursorX = Rect.X + (Rect.W - TotalWidth(Height)) * 0.5f;
	const float Top = Rect.Y + (Rect.H - Height) * 0.5f;

	for (int32 Index = 0; Index < Text.Len(); ++Index)
	{
		const TCHAR Ch = Text[Index];
		const float GlyphW = GlyphWidth(Ch, Height);
		if (Ch >= TEXT('0') && Ch <= TEXT('9'))
		{
			const uint8 Mask = RefHudSegments[Ch - TEXT('0')];
			const float Half = Height * 0.5f;
			const float VerticalH = Half - 1.5f * Thick;
			const FUwhDeskRect Segments[7] =
			{
				FUwhDeskRect(CursorX + Thick + Gap, Top, GlyphW - 2.f * (Thick + Gap), Thick),                                   // top
				FUwhDeskRect(CursorX + GlyphW - Thick, Top + Thick + Gap, Thick, VerticalH - Gap),                              // top right
				FUwhDeskRect(CursorX + GlyphW - Thick, Top + Half + 0.5f * Thick + Gap, Thick, VerticalH - Gap),                // bottom right
				FUwhDeskRect(CursorX + Thick + Gap, Top + Height - Thick, GlyphW - 2.f * (Thick + Gap), Thick),                 // bottom
				FUwhDeskRect(CursorX, Top + Half + 0.5f * Thick + Gap, Thick, VerticalH - Gap),                                  // bottom left
				FUwhDeskRect(CursorX, Top + Thick + Gap, Thick, VerticalH - Gap),                                               // top left
				FUwhDeskRect(CursorX + Thick + Gap, Top + Half - 0.5f * Thick, GlyphW - 2.f * (Thick + Gap), Thick),            // middle
			};
			for (int32 Segment = 0; Segment < 7; ++Segment)
			{
				Fill(Segments[Segment], (Mask & (1 << Segment)) ? Color : Unlit);
			}
		}
		else if (Ch == TEXT(':'))
		{
			Fill(FUwhDeskRect(CursorX + (GlyphW - Thick) * 0.5f, Top + Height * 0.28f, Thick, Thick), Color);
			Fill(FUwhDeskRect(CursorX + (GlyphW - Thick) * 0.5f, Top + Height * 0.66f, Thick, Thick), Color);
		}
		else if (Ch == TEXT('.'))
		{
			Fill(FUwhDeskRect(CursorX + (GlyphW - Thick) * 0.5f, Top + Height - Thick, Thick, Thick), Color);
		}
		CursorX += GlyphW + Height * 0.10f;
	}
}

// =================================================================================================
// Shared pieces
// =================================================================================================
bool AUwhRefDeskHUD::DrawTopBar(const FString& Title, const FString& BackLabel)
{
	Fill(FUwhDeskRect(0.f, 0.f, RefHudWidth, 64.f), PanelColor);
	Label(Title, RefHudWidth * 0.5f, 16.f, 30.f, TextColor, EUwhDeskAlign::Centre, 760.f);
	if (BackLabel.IsEmpty()) { return false; }
	return Button(FUwhDeskRect(16.f, 8.f, 180.f, 48.f), BackLabel, EUwhDeskStyle::Normal, true, 22.f);
}

void AUwhRefDeskHUD::DrawPager(int32& Page, int32 PageCount, float X, float W, float Y)
{
	Page = FMath::Clamp(Page, 0, FMath::Max(0, PageCount - 1));
	if (PageCount <= 1) { return; }
	if (Button(FUwhDeskRect(X, Y, 180.f, 56.f), TEXT("PREV"), EUwhDeskStyle::Normal, Page > 0, 22.f)) { --Page; }
	if (Button(FUwhDeskRect(X + W - 180.f, Y, 180.f, 56.f), TEXT("NEXT"), EUwhDeskStyle::Normal, Page < PageCount - 1, 22.f)) { ++Page; }
	Label(FString::Printf(TEXT("PAGE %d / %d"), Page + 1, PageCount), X + W * 0.5f, Y + 16.f, 22.f, DimTextColor, EUwhDeskAlign::Centre);
}

bool AUwhRefDeskHUD::DrawStepper(const FUwhDeskRect& Row, const FString& Name, const FString& Value, int32& OutDelta)
{
	OutDelta = 0;
	Fill(Row, PanelColor);
	LabelIn(Name, FUwhDeskRect(Row.X, Row.Y, Row.W - 260.f, Row.H), 20.f, TextColor, EUwhDeskAlign::Left);
	const float ButtonsX = Row.Right() - 256.f;
	if (Button(FUwhDeskRect(ButtonsX, Row.Y + 4.f, 64.f, Row.H - 8.f), TEXT("-"), EUwhDeskStyle::Normal, true, 30.f)) { OutDelta = -1; }
	LabelIn(Value, FUwhDeskRect(ButtonsX + 64.f, Row.Y, 128.f, Row.H), 22.f, TextColor);
	if (Button(FUwhDeskRect(ButtonsX + 192.f, Row.Y + 4.f, 64.f, Row.H - 8.f), TEXT("+"), EUwhDeskStyle::Normal, true, 30.f)) { OutDelta = 1; }
	return OutDelta != 0;
}

void AUwhRefDeskHUD::DrawFlashTint()
{
	if (Desk->FlashSeconds <= 0.f) { return; }
	const float Age = static_cast<float>(FrameSeconds - Desk->FlashStart);
	if (Age < 0.f || Age > Desk->FlashSeconds) { return; }
	const float Strength = 1.f - Age / Desk->FlashSeconds;
	DrawRect(RefHudAlpha(Desk->FlashColor, 0.30f * Strength), 0.f, 0.f, static_cast<float>(Canvas->ClipX), static_cast<float>(Canvas->ClipY));
}

void AUwhRefDeskHUD::DrawFlashBorder()
{
	if (Desk->FlashSeconds <= 0.f) { return; }
	const float Age = static_cast<float>(FrameSeconds - Desk->FlashStart);
	if (Age < 0.f || Age > Desk->FlashSeconds) { return; }
	const float Strength = 1.f - Age / Desk->FlashSeconds;
	// A thick frame round the very edge of the glass: visible in peripheral vision while the ref
	// watches the water, and it never covers a number.
	const float Thick = FMath::Max(8.f, static_cast<float>(Canvas->ClipY) * 0.03f);
	const FLinearColor Edge = RefHudAlpha(Desk->FlashColor, 0.95f * Strength);
	const float ClipW = static_cast<float>(Canvas->ClipX);
	const float ClipH = static_cast<float>(Canvas->ClipY);
	DrawRect(Edge, 0.f, 0.f, ClipW, Thick);
	DrawRect(Edge, 0.f, ClipH - Thick, ClipW, Thick);
	DrawRect(Edge, 0.f, Thick, Thick, ClipH - 2.f * Thick);
	DrawRect(Edge, ClipW - Thick, Thick, Thick, ClipH - 2.f * Thick);
}

void AUwhRefDeskHUD::DrawBanner()
{
	const FUwhDeskBanner& Banner = Desk->GetBanner();
	if (!Banner.IsActive(FrameSeconds) || Banner.Text.IsEmpty()) { return; }
	const float Age = static_cast<float>(FrameSeconds - Banner.StartSeconds);
	const float Fade = FMath::Clamp((Banner.DurationSeconds - Age) / 0.6f, 0.f, 1.f);
	const bool bLiveStrip = Desk->Screen == EUwhDeskScreen::Live && Desk->Sheet == EUwhDeskSheet::None;
	// Elsewhere the toast takes the title's place in the top bar, between the back button (x < 196)
	// and the right-hand buttons (x >= 1000), so it never hides a control.
	const FUwhDeskRect Strip = bLiveStrip ? FUwhDeskRect(16.f, 616.f, 1248.f, 96.f) : FUwhDeskRect(208.f, 4.f, 784.f, 56.f);
	const float Glow = Banner.bCritical ? 0.25f * Pulse(2.f) : 0.f;
	Fill(Strip, RefHudAlpha(RefHudMix(BackgroundColor, Banner.Color, 0.22f + Glow), 0.97f * Fade));
	Outline(Strip, RefHudAlpha(Banner.Color, Fade), 3.f);
	LabelIn(Banner.Text, Strip.Inset(6.f), bLiveStrip ? 34.f : 24.f, RefHudAlpha(Banner.Color, Fade));
}

// =================================================================================================
// HOME - the tournament
// =================================================================================================
void AUwhRefDeskHUD::DrawHome()
{
	UwhRef::Tournament& Tourney = Desk->GetTournament();
	Fill(FUwhDeskRect(0.f, 0.f, RefHudWidth, 64.f), PanelColor);
	if (Button(FUwhDeskRect(16.f, 8.f, 880.f, 48.f), ToF(Tourney.Name) + TEXT("   (rename)"), EUwhDeskStyle::Ghost, true, 26.f))
	{
		Desk->RenameTournament();
	}
	if (Button(FUwhDeskRect(1084.f, 8.f, 180.f, 48.f), TEXT("EXIT TO GAME"), EUwhDeskStyle::Normal, true, 20.f))
	{
		Desk->Shutdown();
		AUwhRefDeskGameMode::ExitToGame(this);
		return;
	}

	float ListTop = 80.f;
	if (const UwhRef::Match* Game = Desk->GetMatch())
	{
		const FString Resume = Game->IsFinal()
			? FString::Printf(TEXT("FINAL  %s %d : %d %s  -  TAP TO FILE AND CLOSE"), *ToF(Game->GetSetup().WhiteName), Game->State().Score[0], Game->State().Score[1], *ToF(Game->GetSetup().BlackName))
			: FString::Printf(TEXT("MATCH IN PROGRESS  %s  -  %s %s  -  TAP TO RETURN"), *ToF(Game->GetSetup().Label), *ToF(UwhRef::PeriodName(Game->State().Per)), *RefHudClock(Game->DisplayMs()));
		if (Button(FUwhDeskRect(16.f, ListTop, 1248.f, 64.f), Resume, Game->IsFinal() ? EUwhDeskStyle::Primary : EUwhDeskStyle::Warn, true, 26.f, true))
		{
			Desk->Screen = EUwhDeskScreen::Live;
		}
		ListTop += 76.f;
	}

	// --- fixtures, left.
	Label(TEXT("FIXTURES"), 24.f, ListTop, 22.f, DimTextColor);
	const float RowsTop = ListTop + 32.f;
	const float RowH = 58.f;
	const int32 PerPage = FMath::Max(1, FMath::FloorToInt((620.f - RowsTop) / (RowH + 6.f)));
	const int32 Count = static_cast<int32>(Tourney.Fixtures.size());
	DrawPager(Desk->HomePage, RefHudPageCount(Count, PerPage), 16.f, 840.f, 636.f);
	if (Count == 0)
	{
		Fill(FUwhDeskRect(16.f, RowsTop, 840.f, RowH * 2.f), PanelColor);
		LabelIn(TEXT("No fixtures yet.\nQUICK MATCH plays one now, ADD FIXTURE builds the schedule."), FUwhDeskRect(16.f, RowsTop, 840.f, RowH * 2.f), 24.f, DimTextColor);
	}
	for (int32 Slot = 0; Slot < PerPage; ++Slot)
	{
		const int32 Index = Desk->HomePage * PerPage + Slot;
		if (Index >= Count) { break; }
		const UwhRef::Fixture& Game = Tourney.Fixtures[static_cast<size_t>(Index)];
		const FUwhDeskRect Row(16.f, RowsTop + static_cast<float>(Slot) * (RowH + 6.f), 840.f, RowH);
		const bool bLive = Game.Status == UwhRef::FixtureStatus::Live;
		const bool bFinal = Game.Status == UwhRef::FixtureStatus::Final;
		Fill(Row, bLive ? RefHudMix(PanelColor, StyleFace(EUwhDeskStyle::Warn), 0.25f) : PanelColor);
		Outline(Row, EdgeColor, 1.f);

		// Small buttons first, so they take their taps before the row does.
		bool bHandled = false;
		if (!bLive)
		{
			if (Button(FUwhDeskRect(Row.Right() - 84.f, Row.Y + 6.f, 76.f, RowH - 12.f), TEXT("DEL"), EUwhDeskStyle::Ghost, true, 18.f))
			{
				Desk->RequestDeleteFixture(Index);
				bHandled = true;
			}
			if (!bFinal && Button(FUwhDeskRect(Row.Right() - 168.f, Row.Y + 6.f, 76.f, RowH - 12.f), TEXT("EDIT"), EUwhDeskStyle::Ghost, true, 18.f))
			{
				Desk->OpenSetupForFixture(Index, true);
				bHandled = true;
			}
		}
		Label(Game.Time.empty() ? FString(TEXT("--")) : ToF(Game.Time), Row.X + 14.f, Row.Y + 17.f, 22.f, DimTextColor, EUwhDeskAlign::Left, 90.f);
		Label(ToF(Game.Label) + (Game.Knockout ? TEXT("  (KO)") : TEXT("")), Row.X + 112.f, Row.Y + 15.f, 26.f, TextColor, EUwhDeskAlign::Left, 420.f);
		FString Status = TEXT("TAP TO START");
		FLinearColor StatusColor = DimTextColor;
		if (bLive) { Status = FString::Printf(TEXT("LIVE %d-%d"), Game.ScoreWhite, Game.ScoreBlack); StatusColor = StyleFace(EUwhDeskStyle::Warn); }
		if (bFinal)
		{
			Status = FString::Printf(TEXT("FINAL %d-%d"), Game.ScoreWhite, Game.ScoreBlack);
			if (Game.Result != UwhRef::ResultKind::Regulation && Game.Result != UwhRef::ResultKind::Draw) { Status += TEXT(" ") + ToF(UwhRef::ResultName(Game.Result)).ToUpper(); }
			StatusColor = ClockRunningColor;
		}
		Label(Status, Row.Right() - (bLive ? 14.f : (bFinal ? 98.f : 182.f)), Row.Y + 18.f, 20.f, StatusColor, EUwhDeskAlign::Right, 220.f);

		if (!bHandled && HitArea(Row))
		{
			if (bLive) { Desk->Screen = EUwhDeskScreen::Live; }
			else if (bFinal) { Desk->OpenReportForFixture(Index); }
			else { Desk->OpenSetupForFixture(Index, false); }
		}
	}

	// --- actions, right.
	const float ColX = 880.f;
	const float ColW = 384.f;
	float ButtonY = RowsTop;
	auto Next = [&ButtonY](float Height) { const float Y = ButtonY; ButtonY += Height + 12.f; return Y; };
	if (Button(FUwhDeskRect(ColX, Next(84.f), ColW, 84.f), TEXT("QUICK MATCH"), EUwhDeskStyle::Primary, true, 32.f)) { Desk->OpenSetupQuickMatch(); }
	if (Button(FUwhDeskRect(ColX, Next(64.f), ColW, 64.f), TEXT("ADD FIXTURE"), EUwhDeskStyle::Normal)) { Desk->OpenSetupAddFixture(); }
	if (Button(FUwhDeskRect(ColX, Next(64.f), ColW, 64.f), FString::Printf(TEXT("TEAMS (%d)"), static_cast<int32>(Tourney.Teams.size())), EUwhDeskStyle::Normal)) { Desk->TeamsPage = 0; Desk->Screen = EUwhDeskScreen::Teams; }
	if (Button(FUwhDeskRect(ColX, Next(64.f), ColW, 64.f), TEXT("STANDINGS"), EUwhDeskStyle::Normal)) { Desk->Screen = EUwhDeskScreen::Standings; }
	if (Button(FUwhDeskRect(ColX, Next(64.f), ColW, 64.f), TEXT("RULES: ") + ToF(Tourney.DefaultRules.Name), EUwhDeskStyle::Normal, true, 22.f)) { Desk->Screen = EUwhDeskScreen::Rules; }
	const float HalfW = (ColW - 12.f) * 0.5f;
	const float ToggleY = Next(56.f);
	if (Button(FUwhDeskRect(ColX, ToggleY, HalfW, 56.f), Tourney.HapticsEnabled ? TEXT("HAPTICS ON") : TEXT("HAPTICS OFF"), Tourney.HapticsEnabled ? EUwhDeskStyle::Selected : EUwhDeskStyle::Ghost, true, 20.f)) { Desk->ToggleHaptics(); }
	if (Button(FUwhDeskRect(ColX + HalfW + 12.f, ToggleY, HalfW, 56.f), Tourney.FlashEnabled ? TEXT("FLASH ON") : TEXT("FLASH OFF"), Tourney.FlashEnabled ? EUwhDeskStyle::Selected : EUwhDeskStyle::Ghost, true, 20.f)) { Desk->ToggleFlash(); }
	Label(TEXT("Files: Saved/RefDesk (iPhone: Files app > PoolSnorkeler)"), ColX + ColW * 0.5f, 650.f, 16.f, DimTextColor, EUwhDeskAlign::Centre, ColW);
}

// =================================================================================================
// SETUP - teams, rules, ends, officials
// =================================================================================================
void AUwhRefDeskHUD::DrawSetup()
{
	FUwhDeskSetupDraft& Draft = Desk->Draft;
	UwhRef::Tournament& Tourney = Desk->GetTournament();
	const bool bFixtureEdit = Draft.Mode == EUwhDeskSetupMode::AddFixture || Draft.Mode == EUwhDeskSetupMode::EditFixture;
	const TCHAR* Title = Draft.Mode == EUwhDeskSetupMode::QuickMatch ? TEXT("NEW MATCH")
		: Draft.Mode == EUwhDeskSetupMode::StartFixture ? TEXT("START FIXTURE")
		: Draft.Mode == EUwhDeskSetupMode::AddFixture ? TEXT("ADD FIXTURE") : TEXT("EDIT FIXTURE");
	if (DrawTopBar(Title, TEXT("CANCEL"))) { Desk->ReturnHome(); return; }

	const int32 TeamCount = static_cast<int32>(Tourney.Teams.size());
	auto TeamName = [&Tourney, TeamCount](int32 Index, const TCHAR* Fallback)
	{
		return (Index >= 0 && Index < TeamCount) ? ToF(Tourney.Teams[static_cast<size_t>(Index)].Name) : FString(Fallback);
	};
	auto Cycle = [TeamCount](int32 Index, int32 Step)
	{
		const int32 Slots = TeamCount + 1;   // INDEX_NONE (plain cap colour) + every team
		return ((Index + 1 + Step) % Slots + Slots) % Slots - 1;
	};

	float RowY = 80.f;
	const float RowH = 56.f;
	auto RowLabel = [this, &RowY, RowH](const TCHAR* Name)
	{
		LabelIn(FString(Name), FUwhDeskRect(24.f, RowY, 240.f, RowH), 22.f, DimTextColor, EUwhDeskAlign::Left);
	};
	auto TeamRow = [&](const TCHAR* Name, int32& Index, const TCHAR* Fallback, EUwhDeskStyle Style)
	{
		RowLabel(Name);
		if (Button(FUwhDeskRect(272.f, RowY, 70.f, RowH), TEXT("<"), EUwhDeskStyle::Normal, TeamCount > 0, 30.f)) { Index = Cycle(Index, -1); }
		Button(FUwhDeskRect(350.f, RowY, 440.f, RowH), TeamName(Index, Fallback), Style, true, 26.f);
		if (Button(FUwhDeskRect(798.f, RowY, 70.f, RowH), TEXT(">"), EUwhDeskStyle::Normal, TeamCount > 0, 30.f)) { Index = Cycle(Index, 1); }
		if (Button(FUwhDeskRect(880.f, RowY, 200.f, RowH), TEXT("+ NEW TEAM"), EUwhDeskStyle::Ghost, true, 20.f)) { Desk->AddTeam(); }
		RowY += RowH + 10.f;
	};
	TeamRow(TEXT("WHITE CAPS"), Draft.WhiteTeam, TEXT("WHITE"), EUwhDeskStyle::TeamWhite);
	TeamRow(TEXT("BLACK CAPS"), Draft.BlackTeam, TEXT("BLACK"), EUwhDeskStyle::TeamBlack);

	auto TextRow = [&](const TCHAR* Name, FString& Field, const TCHAR* Placeholder, const TCHAR* KeyboardTitle)
	{
		RowLabel(Name);
		if (Button(FUwhDeskRect(272.f, RowY, 808.f, RowH), Field.IsEmpty() ? FString(Placeholder) : Field, EUwhDeskStyle::Ghost, true, 24.f))
		{
			FString* Target = &Field;
			Desk->OpenKeyboard(KeyboardTitle, Field, [Target](const FString& Value) { *Target = Value; });
		}
		RowY += RowH + 10.f;
	};
	TextRow(TEXT("LABEL"), Draft.Label, TEXT("(automatic: WHITE v BLACK)"), TEXT("MATCH LABEL"));
	if (bFixtureEdit) { TextRow(TEXT("TIME"), Draft.Time, TEXT("(e.g. 10:30 or SAT 09:00)"), TEXT("SCHEDULED TIME")); }

	RowLabel(TEXT("KNOCKOUT"));
	if (Button(FUwhDeskRect(272.f, RowY, 300.f, RowH), Draft.bKnockout ? TEXT("YES - needs a winner") : TEXT("NO - a draw stands"), Draft.bKnockout ? EUwhDeskStyle::Selected : EUwhDeskStyle::Normal, true, 22.f))
	{
		Draft.bKnockout = !Draft.bKnockout;
	}
	RowY += RowH + 10.f;

	if (!bFixtureEdit)
	{
		RowLabel(TEXT("RULES"));
		const int32 Choices = UwhRef::PresetCount() + 1;
		const FString RulesName = Draft.RulesChoice <= 0 ? TEXT("Tournament: ") + ToF(Tourney.DefaultRules.Name) : ToF(UwhRef::PresetRules(Draft.RulesChoice - 1).Name);
		if (Button(FUwhDeskRect(272.f, RowY, 70.f, RowH), TEXT("<"), EUwhDeskStyle::Normal, true, 30.f)) { Draft.RulesChoice = (Draft.RulesChoice + Choices - 1) % Choices; }
		Button(FUwhDeskRect(350.f, RowY, 440.f, RowH), RulesName, EUwhDeskStyle::Ghost, true, 22.f);
		if (Button(FUwhDeskRect(798.f, RowY, 70.f, RowH), TEXT(">"), EUwhDeskStyle::Normal, true, 30.f)) { Draft.RulesChoice = (Draft.RulesChoice + 1) % Choices; }
		const UwhRef::Rules Shown = Draft.RulesChoice <= 0 ? Tourney.DefaultRules : UwhRef::PresetRules(Draft.RulesChoice - 1);
		LabelIn(FString::Printf(TEXT("2 x %s, HT %s\n%s"), *RefHudClock(Shown.HalfMs), *RefHudClock(Shown.HalfTimeMs), *ToF(UwhRef::ClockPolicyName(Shown.Clock))),
			FUwhDeskRect(880.f, RowY, 384.f, RowH), 18.f, DimTextColor, EUwhDeskAlign::Left);
		RowY += RowH + 10.f;

		RowLabel(TEXT("WHITE STARTS"));
		if (Button(FUwhDeskRect(272.f, RowY, 300.f, RowH), Draft.bWhiteStartsLeft ? TEXT("LEFT END (as you face the pool)") : TEXT("RIGHT END (as you face the pool)"), EUwhDeskStyle::Normal, true, 20.f))
		{
			Draft.bWhiteStartsLeft = !Draft.bWhiteStartsLeft;
		}
		if (Button(FUwhDeskRect(584.f, RowY, 206.f, RowH), TEXT("COIN TOSS"), EUwhDeskStyle::Ghost, true, 22.f)) { Desk->CoinToss(); }
		RowY += RowH + 10.f;

		RowLabel(TEXT("OFFICIALS"));
		// Not "Role": AActor has a member of that name and the module builds with hiding as an error.
		auto Official = [this](const FUwhDeskRect& Rect, const TCHAR* RoleName, FString& Field)
		{
			if (Button(Rect, FString(RoleName) + TEXT(": ") + (Field.IsEmpty() ? FString(TEXT("-")) : Field), EUwhDeskStyle::Ghost, true, 20.f))
			{
				FString* Target = &Field;
				Desk->OpenKeyboard(FString(RoleName), Field, [Target](const FString& Value) { *Target = Value; });
			}
		};
		Official(FUwhDeskRect(272.f, RowY, 400.f, RowH), TEXT("CHIEF REF"), Draft.ChiefReferee);
		Official(FUwhDeskRect(680.f, RowY, 400.f, RowH), TEXT("TIMEKEEPER"), Draft.Timekeeper);
		RowY += RowH + 10.f;
		Official(FUwhDeskRect(272.f, RowY, 808.f, RowH), TEXT("WATER REFS"), Draft.WaterReferees);
	}

	if (Button(FUwhDeskRect(16.f, 640.f, 240.f, 70.f), TEXT("CANCEL"), EUwhDeskStyle::Ghost)) { Desk->ReturnHome(); return; }
	if (bFixtureEdit)
	{
		if (Button(FUwhDeskRect(880.f, 640.f, 384.f, 70.f), TEXT("SAVE FIXTURE"), EUwhDeskStyle::Primary, true, 28.f)) { Desk->SaveFixtureFromDraft(); }
	}
	else if (Button(FUwhDeskRect(880.f, 640.f, 384.f, 70.f), TEXT("START MATCH"), EUwhDeskStyle::Primary, true, 30.f))
	{
		Desk->StartMatchFromDraft();
	}
}

// =================================================================================================
// LIVE - the officiating console
// =================================================================================================
void AUwhRefDeskHUD::DrawTeamPanel(UwhRef::Match& Game, UwhRef::Side Team, float PanelX)
{
	const UwhRef::MatchState& State = Game.State();
	const bool bWhite = Team == UwhRef::Side::White;
	const FUwhDeskRect Panel(PanelX, 72.f, 392.f, 384.f);
	Fill(Panel, PanelColor);
	const bool bWinner = Game.IsFinal() && State.Winner == Team;
	Outline(Panel, bWinner ? ClockRunningColor : EdgeColor, bWinner ? 4.f : 2.f);

	// Header in the cap colour.
	const FUwhDeskRect Header(PanelX, 72.f, 392.f, 54.f);
	Fill(Header, StyleFace(bWhite ? EUwhDeskStyle::TeamWhite : EUwhDeskStyle::TeamBlack));
	if (!bWhite) { Outline(Header, FLinearColor(0.85f, 0.88f, 0.92f, 1.f), 2.f); }
	const FLinearColor HeaderInk = StyleText(bWhite ? EUwhDeskStyle::TeamWhite : EUwhDeskStyle::TeamBlack);
	LabelIn(Desk->TeamLabel(Team).ToUpper(), FUwhDeskRect(PanelX, 72.f, 300.f, 54.f), 28.f, HeaderInk, EUwhDeskAlign::Left);
	LabelIn(ToF(UwhRef::SideName(Team)), FUwhDeskRect(PanelX + 292.f, 72.f, 100.f, 54.f), 18.f, RefHudAlpha(HeaderInk, 0.7f), EUwhDeskAlign::Right);

	SevenSegment(FString::FromInt(State.Score[UwhRef::SideIndex(Team)]), FUwhDeskRect(PanelX + 60.f, 136.f, 272.f, 112.f), TextColor);

	const int32 Strength = Game.Strength(Team);
	const bool bShort = Strength < Game.GetRules().PlayersInWater;
	Label(FString::Printf(TEXT("%d IN WATER"), Strength), PanelX + 16.f, 256.f, 24.f, bShort ? StyleFace(EUwhDeskStyle::Warn) : DimTextColor);
	const int32 TimeoutsLeft = Game.TimeoutsLeft(Team);
	Label(FString::Printf(TEXT("T/O %d"), TimeoutsLeft), PanelX + 376.f, 256.f, 24.f, TimeoutsLeft > 0 ? DimTextColor : RefHudAlpha(DimTextColor, 0.35f), EUwhDeskAlign::Right);

	// --- the penalty box: what needs a tap first, then what is counting down.
	TArray<const UwhRef::PenaltyEntry*> Rows;
	for (const UwhRef::PenaltyEntry& Entry : Game.Penalties())
	{
		if (Entry.Team != Team) { continue; }
		if (Entry.IsActive() || Entry.State == UwhRef::PenaltyState::Ejected) { Rows.Add(&Entry); }
	}
	auto Rank = [](const UwhRef::PenaltyEntry* Entry)
	{
		switch (Entry->State)
		{
		case UwhRef::PenaltyState::Complete: return 0;
		case UwhRef::PenaltyState::Pending:  return 1;
		case UwhRef::PenaltyState::Serving:  return 2;
		default:                             return 3;
		}
	};
	Rows.Sort([&Rank](const UwhRef::PenaltyEntry& A, const UwhRef::PenaltyEntry& B)
	{
		if (Rank(&A) != Rank(&B)) { return Rank(&A) < Rank(&B); }
		return A.RemainingMs() < B.RemainingMs();
	});
	const int32 Shown = FMath::Min(Rows.Num(), 3);
	for (int32 Slot = 0; Slot < Shown; ++Slot)
	{
		const UwhRef::PenaltyEntry& Entry = *Rows[Slot];
		const FUwhDeskRect Row(PanelX + 10.f, 292.f + static_cast<float>(Slot) * 54.f, 372.f, 48.f);
		const FString Who = Entry.Cap > 0 ? FString::Printf(TEXT("#%d"), Entry.Cap) : FString(TEXT("TEAM"));
		FString Right;
		EUwhDeskStyle Style = EUwhDeskStyle::Normal;
		bool bPulse = false;
		switch (Entry.State)
		{
		case UwhRef::PenaltyState::Pending:  Right = TEXT("TAP WHEN IN BOX"); Style = EUwhDeskStyle::Warn; bPulse = true; break;
		case UwhRef::PenaltyState::Complete: Right = TEXT("RETURN - TAP"); Style = EUwhDeskStyle::Return; bPulse = true; break;
		case UwhRef::PenaltyState::Ejected:  Right = TEXT("EJECTED"); Style = EUwhDeskStyle::Danger; break;
		default:
			Right = RefHudClock(Entry.RemainingMs());
			if (Entry.RemainingMs() <= Game.GetRules().PenaltyReturnWarningMs) { Style = EUwhDeskStyle::Warn; }
			break;
		}
		if (Button(Row, FString(), Style, Entry.State != UwhRef::PenaltyState::Ejected, 24.f, bPulse))
		{
			Desk->PenaltyEntryTapped(Entry.Id);
		}
		const FLinearColor Ink = StyleText(Style);
		Label(Who + TEXT("  ") + ToF(UwhRef::PenaltyLabel(Entry.Type, Entry.DurationMs)), Row.X + 12.f, Row.Y + 11.f, 26.f, Ink, EUwhDeskAlign::Left, 190.f);
		Label(Right, Row.Right() - 12.f, Row.Y + 11.f, 26.f, Ink, EUwhDeskAlign::Right, 170.f);
	}
	if (Rows.Num() > Shown)
	{
		Label(FString::Printf(TEXT("+%d more in the LOG"), Rows.Num() - Shown), PanelX + 196.f, 456.f - 22.f, 18.f, DimTextColor, EUwhDeskAlign::Centre);
	}
	else if (Rows.Num() == 0)
	{
		LabelIn(TEXT("penalty box empty"), FUwhDeskRect(PanelX, 292.f, 392.f, 150.f), 20.f, RefHudAlpha(DimTextColor, 0.5f));
	}

	// --- this team's actions. GOAL and PENALTY stay live after the buzzer: a goal scored on it is
	// credited to the period that ended, and a foul just before it can still earn a penalty shot.
	// The engine refuses whatever the rules do not allow and the banner says why.
	if (Button(FUwhDeskRect(PanelX, 468.f, 392.f, 64.f), TEXT("GOAL"), EUwhDeskStyle::Primary, State.Per != UwhRef::Period::PreGame, 34.f))
	{
		Desk->OpenCapPad(EUwhDeskCapPurpose::Goal, Team);
	}
	if (Button(FUwhDeskRect(PanelX, 540.f, 192.f, 64.f), TEXT("PENALTY"), EUwhDeskStyle::Warn, true, 26.f))
	{
		Desk->OpenCapPad(EUwhDeskCapPurpose::Penalty, Team);
	}
	if (Button(FUwhDeskRect(PanelX + 200.f, 540.f, 192.f, 64.f), TEXT("TIME-OUT"), EUwhDeskStyle::Timeout, Game.CanCallTimeout(Team), 26.f))
	{
		Desk->TeamTimeout(Team);
	}
}

void AUwhRefDeskHUD::DrawLive()
{
	UwhRef::Match* Game = Desk->GetMatch();
	if (!Game) { Desk->ReturnHome(); return; }
	const UwhRef::MatchState& State = Game->State();
	const UwhRef::Rules& Rules = Game->GetRules();

	// --- top bar.
	Fill(FUwhDeskRect(0.f, 0.f, RefHudWidth, 64.f), PanelColor);
	if (Button(FUwhDeskRect(16.f, 8.f, 130.f, 48.f), TEXT("MENU"), EUwhDeskStyle::Normal, true, 22.f)) { Desk->Sheet = EUwhDeskSheet::Menu; }
	if (Button(FUwhDeskRect(154.f, 8.f, 130.f, 48.f), TEXT("HOME"), EUwhDeskStyle::Ghost, true, 22.f)) { Desk->ReturnHome(); return; }
	Label(ToF(Game->GetSetup().Label), 640.f, 8.f, 26.f, TextColor, EUwhDeskAlign::Centre, 680.f);
	Label(ToF(Rules.Name) + (Game->GetSetup().NeedsWinner ? TEXT("  -  knockout") : TEXT("")), 640.f, 38.f, 18.f, DimTextColor, EUwhDeskAlign::Centre, 680.f);
	if (Button(FUwhDeskRect(994.f, 8.f, 130.f, 48.f), TEXT("LOG"), EUwhDeskStyle::Normal, true, 22.f)) { Desk->OpenLog(); return; }
	if (Button(FUwhDeskRect(1134.f, 8.f, 130.f, 48.f), TEXT("UNDO"), EUwhDeskStyle::Warn, Game->CanUndo(), 22.f)) { Desk->RequestUndo(); }

	// --- the two ends, as the deck sees the pool.
	const UwhRef::Side LeftTeam = Game->LeftSide();
	DrawTeamPanel(*Game, LeftTeam, 16.f);
	DrawTeamPanel(*Game, UwhRef::OtherSide(LeftTeam), 872.f);

	// --- centre: period, clock, status.
	const bool bBreak = UwhRef::IsBreakPeriod(State.Per);
	const bool bRunning = Game->ClockRunning();
	FString PeriodText = ToF(UwhRef::PeriodName(State.Per));
	if (Game->InStopWindow()) { PeriodText += TEXT("  -  STOP TIME"); }
	Label(PeriodText, 640.f, 74.f, 30.f, Game->InStopWindow() ? ClockUrgentColor : TextColor, EUwhDeskAlign::Centre, 432.f);

	const FUwhDeskRect ClockRect(424.f, 112.f, 432.f, 132.f);
	if (Game->IsFinal())
	{
		const FString Headline = State.Result == UwhRef::ResultKind::Forfeit ? FString(TEXT("FORFEIT"))
			: State.Result == UwhRef::ResultKind::Abandoned ? FString(TEXT("ABANDONED")) : FString(TEXT("FULL TIME"));
		const FString Outcome = State.Winner == UwhRef::Side::None ? FString(State.Result == UwhRef::ResultKind::Abandoned ? TEXT("NO RESULT") : TEXT("DRAW"))
			: Desk->TeamLabel(State.Winner).ToUpper() + TEXT(" WIN");
		LabelIn(Headline + TEXT("\n") + Outcome, ClockRect, 52.f, ClockRunningColor);
	}
	else
	{
		const int64 Shown = Game->DisplayMs();
		FLinearColor ClockColor = bRunning ? ClockRunningColor : (bBreak ? ClockBreakColor : ClockStoppedColor);
		if (State.Per == UwhRef::Period::PreGame) { ClockColor = TextColor; }
		const bool bUrgent = (bRunning && !Game->CountsUp() && Shown <= UwhRef::SecondsMs(10)) || (bBreak && State.BreakOverFired);
		if (bUrgent) { ClockColor = RefHudMix(ClockUrgentColor, FLinearColor::White, 0.35f * Pulse(2.f)); }
		SevenSegment(RefHudClock(Shown, !bBreak), ClockRect, ClockColor);
	}

	Label(ToF(Game->StatusLine()), 640.f, 250.f, 20.f, DimTextColor, EUwhDeskAlign::Centre, 432.f);

	// --- the one timer that matters right now, under the status.
	FString SubTimer;
	FLinearColor SubColor = TextColor;
	if (State.TimeoutTeam != UwhRef::Side::None)
	{
		SubTimer = FString::Printf(TEXT("TIME-OUT %s  %s"), *ToF(UwhRef::SideName(State.TimeoutTeam)), *RefHudClock(Rules.TimeoutMs - State.TimeoutElapsedMs));
		SubColor = FLinearColor(0.78f, 0.62f, 1.f, 1.f);
	}
	else if (State.RefTimeout)
	{
		SubTimer = FString::Printf(TEXT("REFEREE TIME-OUT  %s"), *RefHudClock(State.RefTimeoutElapsedMs));
		SubColor = FLinearColor(0.78f, 0.62f, 1.f, 1.f);
	}
	else if (State.Shot == UwhRef::ShotState::Running)
	{
		SubTimer = Rules.PenaltyShotMs > 0 ? FString::Printf(TEXT("SHOT  %s"), *RefHudClock(Rules.PenaltyShotMs - State.ShotElapsedMs, true)) : FString(TEXT("SHOT IN PLAY"));
		if (State.ShotElapsedMs < Rules.PenaltyShotPossessionMs)
		{
			SubTimer += FString::Printf(TEXT("   possession %s"), *RefHudClock(Rules.PenaltyShotPossessionMs - State.ShotElapsedMs, true));
		}
		SubColor = StyleFace(EUwhDeskStyle::Warn);
	}
	else if (State.Shot == UwhRef::ShotState::Setup)
	{
		SubTimer = FString::Printf(TEXT("PENALTY SHOT TO %s - set up"), *ToF(UwhRef::SideName(State.ShotTeam)));
		SubColor = StyleFace(EUwhDeskStyle::Warn);
	}
	else if (State.GoalRestartActive)
	{
		SubTimer = FString::Printf(TEXT("RESTART  %s / %s"), *RefHudClock(State.GoalRestartElapsedMs), *RefHudClock(Rules.GoalRestartMs));
		SubColor = State.GoalRestartWarned ? StyleFace(EUwhDeskStyle::Warn) : TextColor;
	}
	else if (UwhRef::IsPlayPeriod(State.Per) && !State.Live)
	{
		SubTimer = FString::Printf(TEXT("stopped %s"), *RefHudClock(State.StoppedElapsedMs));
		SubColor = DimTextColor;
	}
	else if (State.Per == UwhRef::Period::HalfTime || State.Per == UwhRef::Period::OvertimeHalfTime)
	{
		SubTimer = TEXT("ENDS CHANGED - panels swapped");
		SubColor = ClockBreakColor;
	}
	Label(SubTimer, 640.f, 276.f, 24.f, SubColor, EUwhDeskAlign::Centre, 432.f);

	// --- the buzzer (or the shot result, or the paperwork once it is over).
	const FUwhDeskRect BuzzerRect(444.f, 310.f, 392.f, 144.f);
	if (Game->IsFinal() && State.Shot == UwhRef::ShotState::None)
	{
		if (Button(FUwhDeskRect(444.f, 310.f, 392.f, 68.f), TEXT("MATCH REPORT"), EUwhDeskStyle::Primary, true, 28.f)) { Desk->OpenReportForCurrent(); return; }
		if (Button(FUwhDeskRect(444.f, 386.f, 392.f, 68.f), TEXT("FILE + CLOSE MATCH"), EUwhDeskStyle::Normal, true, 26.f)) { Desk->RequestCloseMatch(); return; }
	}
	else if (State.Shot == UwhRef::ShotState::Running || State.Shot == UwhRef::ShotState::TimeUp)
	{
		const bool bTimeUp = State.Shot == UwhRef::ShotState::TimeUp;
		if (Button(FUwhDeskRect(444.f, 310.f, 192.f, 144.f), TEXT("SHOT\nGOAL"), EUwhDeskStyle::Primary, true, 38.f, bTimeUp)) { Desk->ShotResult(true); }
		if (Button(FUwhDeskRect(644.f, 310.f, 192.f, 144.f), TEXT("DEFENDED"), EUwhDeskStyle::Danger, true, 32.f, bTimeUp)) { Desk->ShotResult(false); }
	}
	else
	{
		const bool bStop = Desk->IsBuzzerStop();
		const bool bAttention = State.Per == UwhRef::Period::PreGame || (bBreak && State.BreakOverFired) || State.GoalRestartWarned
			|| State.Shot == UwhRef::ShotState::Setup || (State.TimeoutTeam == UwhRef::Side::None && State.Stop == UwhRef::StopReason::TeamTimeout && !State.Live);
		if (Button(BuzzerRect, Desk->BuzzerLabel(), bStop ? EUwhDeskStyle::Danger : EUwhDeskStyle::Primary, true, 44.f, bAttention))
		{
			Desk->Buzzer();
		}
	}

	// --- referee tools.
	const bool bOpen = !Game->IsFinal();
	if (Button(FUwhDeskRect(424.f, 468.f, 212.f, 64.f), TEXT("REF TIME-OUT"), EUwhDeskStyle::Timeout, bOpen && UwhRef::IsPlayPeriod(State.Per) && !State.RefTimeout, 22.f)) { Desk->RefereeTimeout(); }
	if (Button(FUwhDeskRect(644.f, 468.f, 212.f, 64.f), TEXT("CLOCK +/-"), EUwhDeskStyle::Normal, bOpen && State.Per != UwhRef::Period::PreGame, 22.f)) { Desk->Sheet = EUwhDeskSheet::Clock; }
	if (Button(FUwhDeskRect(424.f, 540.f, 212.f, 64.f), TEXT("NOTE"), EUwhDeskStyle::Normal, true, 22.f)) { Desk->AddNote(); }
	if (Button(FUwhDeskRect(644.f, 540.f, 212.f, 64.f), TEXT("REPORT"), EUwhDeskStyle::Normal, true, 22.f)) { Desk->OpenReportForCurrent(); return; }

	// --- bottom strip: the banner draws over this; otherwise the last two things recorded.
	const FUwhDeskBanner& Banner = Desk->GetBanner();
	if (!Banner.IsActive(FrameSeconds))
	{
		Fill(FUwhDeskRect(16.f, 616.f, 1248.f, 96.f), PanelColor);
		int32 Written = 0;
		const std::vector<UwhRef::Event>& Events = Game->Events();
		for (int32 Index = static_cast<int32>(Events.size()) - 1; Index >= 0 && Written < 2; --Index)
		{
			const UwhRef::Event& Entry = Events[static_cast<size_t>(Index)];
			if (!RefHudIsKeyEvent(Entry.Kind)) { continue; }
			const FString Line = FString::Printf(TEXT("%s %s   %s%s"), *ToF(UwhRef::PeriodShort(Entry.Per)), *ToF(UwhRef::FormatMmSs(Entry.GameMs)),
				*ToF(Game->DescribeEvent(Entry)), Entry.Voided ? TEXT("   [VOID]") : TEXT(""));
			Label(Line, 32.f, 626.f + static_cast<float>(Written) * 40.f, 28.f, Written == 0 ? TextColor : DimTextColor, EUwhDeskAlign::Left, 1216.f);
			++Written;
		}
		if (Written == 0) { LabelIn(TEXT("Goals, sanctions and time-outs appear here as you record them."), FUwhDeskRect(16.f, 616.f, 1248.f, 96.f), 24.f, DimTextColor); }
	}
}

// =================================================================================================
// LOG - the record, with corrections
// =================================================================================================
void AUwhRefDeskHUD::DrawLog()
{
	UwhRef::Match* Game = Desk->GetMatch();
	if (!Game) { Desk->ReturnHome(); return; }
	if (DrawTopBar(TEXT("MATCH LOG  -  ") + ToF(Game->GetSetup().Label), TEXT("BACK"))) { Desk->Screen = EUwhDeskScreen::Live; return; }
	if (Button(FUwhDeskRect(1064.f, 8.f, 200.f, 48.f), Desk->bLogShowAll ? TEXT("SHOW: ALL") : TEXT("SHOW: KEY"), EUwhDeskStyle::Normal, true, 20.f))
	{
		Desk->bLogShowAll = !Desk->bLogShowAll;
		Desk->LogPage = 0;
	}

	TArray<int32> Visible;   // newest first
	const std::vector<UwhRef::Event>& Events = Game->Events();
	for (int32 Index = static_cast<int32>(Events.size()) - 1; Index >= 0; --Index)
	{
		if (Desk->bLogShowAll || RefHudIsKeyEvent(Events[static_cast<size_t>(Index)].Kind)) { Visible.Add(Index); }
	}
	const int32 PerPage = 8;
	DrawPager(Desk->LogPage, RefHudPageCount(Visible.Num(), PerPage), 16.f, 1248.f, 636.f);
	for (int32 Slot = 0; Slot < PerPage; ++Slot)
	{
		const int32 VisibleIndex = Desk->LogPage * PerPage + Slot;
		if (VisibleIndex >= Visible.Num()) { break; }
		const UwhRef::Event& Entry = Events[static_cast<size_t>(Visible[VisibleIndex])];
		const FUwhDeskRect Row(16.f, 76.f + static_cast<float>(Slot) * 68.f, 1248.f, 62.f);
		Fill(Row, PanelColor);
		const FLinearColor Ink = Entry.Voided ? RefHudAlpha(DimTextColor, 0.6f) : TextColor;
		Label(FString::Printf(TEXT("%s %s"), *ToF(UwhRef::PeriodShort(Entry.Per)), *ToF(UwhRef::FormatMmSs(Entry.GameMs))), Row.X + 14.f, Row.Y + 17.f, 24.f, DimTextColor, EUwhDeskAlign::Left, 140.f);
		Label(ToF(Game->DescribeEvent(Entry)) + (Entry.Voided ? TEXT("   [VOID]") : TEXT("")), Row.X + 160.f, Row.Y + 16.f, 26.f, Ink, EUwhDeskAlign::Left, 790.f);

		const bool bCarriesCap = Entry.Kind == UwhRef::EventKind::Goal || Entry.Kind == UwhRef::EventKind::Penalty || Entry.Kind == UwhRef::EventKind::PenaltyShotAwarded;
		const bool bVoidable = !Entry.Voided && (Entry.Kind == UwhRef::EventKind::Goal || Entry.Kind == UwhRef::EventKind::Penalty
			|| Entry.Kind == UwhRef::EventKind::TeamTimeout || Entry.Kind == UwhRef::EventKind::Note
			|| (Entry.Kind == UwhRef::EventKind::PenaltyShotAwarded && Game->State().Shot != UwhRef::ShotState::None && Game->State().ShotEventId == Entry.Id));
		if (bCarriesCap && !Entry.Voided && Button(FUwhDeskRect(Row.Right() - 260.f, Row.Y + 7.f, 120.f, 48.f), TEXT("CAP #"), EUwhDeskStyle::Normal, true, 20.f))
		{
			Desk->OpenCapPad(EUwhDeskCapPurpose::SetCap, Entry.Team, Entry.Id);
		}
		if (bVoidable && Button(FUwhDeskRect(Row.Right() - 132.f, Row.Y + 7.f, 120.f, 48.f), TEXT("VOID"), EUwhDeskStyle::Danger, true, 20.f))
		{
			Desk->VoidEvent(Entry.Id);
		}
	}
	if (Visible.Num() == 0) { LabelIn(TEXT("Nothing recorded yet."), FUwhDeskRect(16.f, 200.f, 1248.f, 80.f), 28.f, DimTextColor); }
}

// =================================================================================================
// REPORT
// =================================================================================================
void AUwhRefDeskHUD::DrawReport()
{
	if (DrawTopBar(TEXT("MATCH REPORT  -  ") + Desk->ReportTitle, TEXT("BACK"))) { Desk->Screen = Desk->ReturnScreen; return; }
	const int32 PerPage = 15;
	Fill(FUwhDeskRect(16.f, 72.f, 1248.f, 552.f), PanelColor);
	for (int32 Slot = 0; Slot < PerPage; ++Slot)
	{
		const int32 Index = Desk->ReportPage * PerPage + Slot;
		if (!Desk->ReportLines.IsValidIndex(Index)) { break; }
		Label(Desk->ReportLines[Index], 32.f, 80.f + static_cast<float>(Slot) * 36.f, 26.f, TextColor, EUwhDeskAlign::Left, 1216.f);
	}
	const int32 Pages = RefHudPageCount(Desk->ReportLines.Num(), PerPage);
	Desk->ReportPage = FMath::Clamp(Desk->ReportPage, 0, Pages - 1);
	if (Button(FUwhDeskRect(16.f, 636.f, 160.f, 70.f), TEXT("PREV"), EUwhDeskStyle::Normal, Desk->ReportPage > 0, 22.f)) { --Desk->ReportPage; }
	if (Button(FUwhDeskRect(184.f, 636.f, 160.f, 70.f), TEXT("NEXT"), EUwhDeskStyle::Normal, Desk->ReportPage < Pages - 1, 22.f)) { ++Desk->ReportPage; }
	Label(FString::Printf(TEXT("PAGE %d / %d"), Desk->ReportPage + 1, Pages), 440.f, 658.f, 22.f, DimTextColor, EUwhDeskAlign::Centre);
	if (Button(FUwhDeskRect(560.f, 636.f, 340.f, 70.f), TEXT("COPY TO CLIPBOARD"), EUwhDeskStyle::Primary, true, 24.f)) { Desk->CopyReport(); }
	const bool bCurrent = Desk->HasMatch() && Desk->ReturnScreen != EUwhDeskScreen::Home;
	if (Button(FUwhDeskRect(908.f, 636.f, 356.f, 70.f), TEXT("SAVE .TXT + .CSV"), EUwhDeskStyle::Normal, bCurrent, 24.f)) { Desk->SaveReportFiles(); }
}

// =================================================================================================
// TEAMS / ROSTER / STANDINGS / RULES
// =================================================================================================
void AUwhRefDeskHUD::DrawTeams()
{
	UwhRef::Tournament& Tourney = Desk->GetTournament();
	if (DrawTopBar(TEXT("TEAMS"), TEXT("BACK"))) { Desk->ReturnHome(); return; }
	if (Button(FUwhDeskRect(1064.f, 8.f, 200.f, 48.f), TEXT("+ ADD TEAM"), EUwhDeskStyle::Primary, true, 22.f)) { Desk->AddTeam(); }
	const int32 PerPage = 8;
	const int32 Count = static_cast<int32>(Tourney.Teams.size());
	DrawPager(Desk->TeamsPage, RefHudPageCount(Count, PerPage), 16.f, 1248.f, 636.f);
	for (int32 Slot = 0; Slot < PerPage; ++Slot)
	{
		const int32 Index = Desk->TeamsPage * PerPage + Slot;
		if (Index >= Count) { break; }
		const UwhRef::TeamEntry& Team = Tourney.Teams[static_cast<size_t>(Index)];
		const FUwhDeskRect Row(16.f, 76.f + static_cast<float>(Slot) * 68.f, 1248.f, 62.f);
		Fill(Row, PanelColor);
		Label(ToF(Team.Name), Row.X + 18.f, Row.Y + 14.f, 30.f, TextColor, EUwhDeskAlign::Left, 640.f);
		Label(FString::Printf(TEXT("%d named caps"), static_cast<int32>(Team.Roster.size())), Row.X + 680.f, Row.Y + 20.f, 20.f, DimTextColor);
		if (Button(FUwhDeskRect(Row.Right() - 396.f, Row.Y + 7.f, 124.f, 48.f), TEXT("ROSTER"), EUwhDeskStyle::Normal, true, 20.f)) { Desk->RosterTeam = Index; Desk->Screen = EUwhDeskScreen::Roster; }
		if (Button(FUwhDeskRect(Row.Right() - 264.f, Row.Y + 7.f, 124.f, 48.f), TEXT("RENAME"), EUwhDeskStyle::Normal, true, 20.f)) { Desk->RenameTeam(Index); }
		if (Button(FUwhDeskRect(Row.Right() - 132.f, Row.Y + 7.f, 124.f, 48.f), TEXT("DELETE"), EUwhDeskStyle::Danger, true, 20.f)) { Desk->RequestDeleteTeam(Index); }
	}
	if (Count == 0) { LabelIn(TEXT("No teams yet - ADD TEAM, then build fixtures from them."), FUwhDeskRect(16.f, 200.f, 1248.f, 80.f), 28.f, DimTextColor); }
}

void AUwhRefDeskHUD::DrawRoster()
{
	UwhRef::Tournament& Tourney = Desk->GetTournament();
	const int32 Count = static_cast<int32>(Tourney.Teams.size());
	if (Count == 0) { Desk->Screen = EUwhDeskScreen::Teams; return; }
	Desk->RosterTeam = FMath::Clamp(Desk->RosterTeam, 0, Count - 1);
	const UwhRef::TeamEntry& Team = Tourney.Teams[static_cast<size_t>(Desk->RosterTeam)];
	if (DrawTopBar(TEXT("ROSTER  -  ") + ToF(Team.Name), TEXT("BACK"))) { Desk->Screen = EUwhDeskScreen::Teams; return; }
	if (Button(FUwhDeskRect(1000.f, 8.f, 128.f, 48.f), TEXT("< TEAM"), EUwhDeskStyle::Normal, Count > 1, 20.f)) { Desk->RosterTeam = (Desk->RosterTeam + Count - 1) % Count; }
	if (Button(FUwhDeskRect(1136.f, 8.f, 128.f, 48.f), TEXT("TEAM >"), EUwhDeskStyle::Normal, Count > 1, 20.f)) { Desk->RosterTeam = (Desk->RosterTeam + 1) % Count; }
	Label(TEXT("Tap a cap to name the player. Names appear on the cap pad and in the report."), 640.f, 78.f, 20.f, DimTextColor, EUwhDeskAlign::Centre);
	for (int32 Cap = 1; Cap <= 15; ++Cap)
	{
		const int32 Column = (Cap - 1) % 5;
		const int32 RowIndex = (Cap - 1) / 5;
		const FUwhDeskRect Cell(16.f + static_cast<float>(Column) * 250.f, 112.f + static_cast<float>(RowIndex) * 168.f, 240.f, 156.f);
		const FString PlayerName = ToF(Team.PlayerName(Cap));
		if (Button(Cell, FString(), PlayerName.IsEmpty() ? EUwhDeskStyle::Ghost : EUwhDeskStyle::Normal, true))
		{
			Desk->EditRosterName(Desk->RosterTeam, Cap);
		}
		SevenSegment(FString::FromInt(Cap), FUwhDeskRect(Cell.X, Cell.Y + 12.f, Cell.W, 80.f), PlayerName.IsEmpty() ? DimTextColor : TextColor);
		LabelIn(PlayerName.IsEmpty() ? FString(TEXT("(unnamed)")) : PlayerName, FUwhDeskRect(Cell.X, Cell.Y + 100.f, Cell.W, 48.f), 24.f, PlayerName.IsEmpty() ? DimTextColor : TextColor);
	}
}

void AUwhRefDeskHUD::DrawStandings()
{
	const UwhRef::Tournament& Tourney = Desk->GetTournament();
	if (DrawTopBar(TEXT("STANDINGS  -  ") + ToF(Tourney.Name), TEXT("BACK"))) { Desk->ReturnHome(); return; }
	const std::vector<UwhRef::StandingRow> Table = Tourney.Standings();
	const float Columns[] = { 40.f, 96.f, 560.f, 640.f, 720.f, 800.f, 880.f, 960.f, 1040.f, 1160.f };
	const TCHAR* Headers[] = { TEXT("#"), TEXT("TEAM"), TEXT("P"), TEXT("W"), TEXT("D"), TEXT("L"), TEXT("GF"), TEXT("GA"), TEXT("GD"), TEXT("PTS") };
	for (int32 Column = 0; Column < 10; ++Column)
	{
		Label(Headers[Column], Columns[Column], 80.f, 22.f, DimTextColor, Column == 1 ? EUwhDeskAlign::Left : EUwhDeskAlign::Centre);
	}
	const int32 Shown = FMath::Min(static_cast<int32>(Table.size()), 12);
	for (int32 RowIndex = 0; RowIndex < Shown; ++RowIndex)
	{
		const UwhRef::StandingRow& Row = Table[static_cast<size_t>(RowIndex)];
		const float RowY = 112.f + static_cast<float>(RowIndex) * 44.f;
		Fill(FUwhDeskRect(16.f, RowY - 4.f, 1248.f, 40.f), (RowIndex % 2) ? BackgroundColor : PanelColor);
		const FString Cells[] =
		{
			FString::FromInt(RowIndex + 1), ToF(Row.Team), FString::FromInt(Row.Played), FString::FromInt(Row.Won), FString::FromInt(Row.Drawn),
			FString::FromInt(Row.Lost), FString::FromInt(Row.GoalsFor), FString::FromInt(Row.GoalsAgainst),
			Row.GoalDifference() == 0 ? FString(TEXT("0")) : FString::Printf(TEXT("%+d"), Row.GoalDifference()), FString::FromInt(Row.Points),
		};
		for (int32 Column = 0; Column < 10; ++Column)
		{
			Label(Cells[Column], Columns[Column], RowY, 28.f, Column == 9 ? ClockRunningColor : TextColor,
				Column == 1 ? EUwhDeskAlign::Left : EUwhDeskAlign::Centre, Column == 1 ? 440.f : 0.f);
		}
	}
	if (Table.empty()) { LabelIn(TEXT("Add teams and play fixtures - finished games between registered teams count here."), FUwhDeskRect(16.f, 200.f, 1248.f, 80.f), 26.f, DimTextColor); }
	Label(FString::Printf(TEXT("Win %d  -  draw %d  -  loss %d points. Abandoned games do not count. Ties: goal difference, then goals for."),
		Tourney.DefaultRules.PointsWin, Tourney.DefaultRules.PointsDraw, Tourney.DefaultRules.PointsLoss), 640.f, 660.f, 18.f, DimTextColor, EUwhDeskAlign::Centre, 1240.f);
}

void AUwhRefDeskHUD::DrawRules()
{
	UwhRef::Tournament& Tourney = Desk->GetTournament();
	UwhRef::Rules& Rules = Tourney.DefaultRules;
	if (DrawTopBar(TEXT("RULES FOR NEW MATCHES"), TEXT("BACK"))) { Desk->ReturnHome(); return; }

	const int32 Presets = UwhRef::PresetCount();
	Desk->RulesPresetCursor = ((Desk->RulesPresetCursor % Presets) + Presets) % Presets;
	Label(TEXT("PRESET"), 24.f, 88.f, 22.f, DimTextColor);
	if (Button(FUwhDeskRect(140.f, 76.f, 64.f, 52.f), TEXT("<"), EUwhDeskStyle::Normal, true, 28.f)) { --Desk->RulesPresetCursor; }
	Button(FUwhDeskRect(212.f, 76.f, 420.f, 52.f), ToF(UwhRef::PresetRules(Desk->RulesPresetCursor).Name), EUwhDeskStyle::Ghost, true, 24.f);
	if (Button(FUwhDeskRect(640.f, 76.f, 64.f, 52.f), TEXT(">"), EUwhDeskStyle::Normal, true, 28.f)) { ++Desk->RulesPresetCursor; }
	if (Button(FUwhDeskRect(716.f, 76.f, 220.f, 52.f), TEXT("USE PRESET"), EUwhDeskStyle::Primary, true, 22.f)) { Desk->ApplyRulesPreset(Desk->RulesPresetCursor); }
	if (Button(FUwhDeskRect(948.f, 76.f, 316.f, 52.f), TEXT("NAME: ") + ToF(Rules.Name), EUwhDeskStyle::Ghost, true, 20.f))
	{
		Desk->OpenKeyboard(TEXT("RULES NAME"), ToF(Rules.Name), [this](const FString& NewName)
		{
			if (!NewName.IsEmpty()) { Desk->GetTournament().DefaultRules.Name = ToStd(NewName); Desk->SaveTournament(); }
		});
	}

	bool bChanged = false;
	int32 Delta = 0;
	float RowY = 140.f;
	float ColumnX = 16.f;
	auto NextRow = [&RowY, &ColumnX]()
	{
		const FUwhDeskRect Row(ColumnX, RowY, 616.f, 52.f);
		RowY += 58.f;
		if (RowY > 140.f + 58.f * 7.5f) { RowY = 140.f; ColumnX = 648.f; }
		return Row;
	};
	auto StepMs = [&bChanged, &Delta](UwhRef::Ms& Value, UwhRef::Ms Step, UwhRef::Ms Lo, UwhRef::Ms Hi)
	{
		Value = FMath::Clamp<UwhRef::Ms>(Value + static_cast<UwhRef::Ms>(Delta) * Step, Lo, Hi);
		bChanged = true;
	};
	auto StepInt = [&bChanged, &Delta](int& Value, int Lo, int Hi)
	{
		Value = FMath::Clamp(Value + Delta, Lo, Hi);
		bChanged = true;
	};
	auto OnOff = [](bool bValue) { return bValue ? FString(TEXT("ON")) : FString(TEXT("OFF")); };

	if (DrawStepper(NextRow(), TEXT("Half length"), RefHudClock(Rules.HalfMs), Delta)) { StepMs(Rules.HalfMs, UwhRef::MinutesMs(1), UwhRef::MinutesMs(1), UwhRef::MinutesMs(45)); }
	if (DrawStepper(NextRow(), TEXT("Half time"), RefHudClock(Rules.HalfTimeMs), Delta)) { StepMs(Rules.HalfTimeMs, UwhRef::SecondsMs(30), UwhRef::SecondsMs(30), UwhRef::MinutesMs(15)); }
	const TCHAR* ClockShort = Rules.Clock == UwhRef::ClockPolicy::RunningTime ? TEXT("RUNNING")
		: Rules.Clock == UwhRef::ClockPolicy::StopTimeAlways ? TEXT("ALL STOPS") : TEXT("LAST MINS");
	if (DrawStepper(NextRow(), TEXT("Clock stops for breaks"), FString(ClockShort), Delta))
	{
		Rules.Clock = static_cast<UwhRef::ClockPolicy>((static_cast<int32>(Rules.Clock) + 3 + Delta) % 3);
		bChanged = true;
	}
	if (DrawStepper(NextRow(), TEXT("Stop time: last"), RefHudClock(Rules.StopTimeWindowMs), Delta)) { StepMs(Rules.StopTimeWindowMs, UwhRef::SecondsMs(30), 0, UwhRef::MinutesMs(10)); }
	if (DrawStepper(NextRow(), TEXT("A goal stops the clock"), OnOff(Rules.GoalStopsClock), Delta)) { Rules.GoalStopsClock = !Rules.GoalStopsClock; bChanged = true; }
	if (DrawStepper(NextRow(), TEXT("Team time-outs per half"), FString::FromInt(Rules.TimeoutsPerHalf), Delta)) { StepInt(Rules.TimeoutsPerHalf, 0, 3); }
	if (DrawStepper(NextRow(), TEXT("Time-out length"), RefHudClock(Rules.TimeoutMs), Delta)) { StepMs(Rules.TimeoutMs, UwhRef::SecondsMs(15), UwhRef::SecondsMs(15), UwhRef::MinutesMs(5)); }
	if (DrawStepper(NextRow(), TEXT("Penalty shot time"), Rules.PenaltyShotMs > 0 ? RefHudClock(Rules.PenaltyShotMs) : FString(TEXT("none")), Delta)) { StepMs(Rules.PenaltyShotMs, UwhRef::SecondsMs(5), 0, UwhRef::MinutesMs(2)); }
	if (DrawStepper(NextRow(), TEXT("Overtime (knockout ties)"), OnOff(Rules.OvertimeEnabled), Delta)) { Rules.OvertimeEnabled = !Rules.OvertimeEnabled; bChanged = true; }
	if (DrawStepper(NextRow(), TEXT("Overtime period"), RefHudClock(Rules.OvertimeHalfMs), Delta)) { StepMs(Rules.OvertimeHalfMs, UwhRef::MinutesMs(1), UwhRef::MinutesMs(1), UwhRef::MinutesMs(15)); }
	if (DrawStepper(NextRow(), TEXT("Break before overtime"), RefHudClock(Rules.OvertimeBreakMs), Delta)) { StepMs(Rules.OvertimeBreakMs, UwhRef::SecondsMs(30), 0, UwhRef::MinutesMs(10)); }
	if (DrawStepper(NextRow(), TEXT("Sudden death"), OnOff(Rules.SuddenDeathEnabled), Delta)) { Rules.SuddenDeathEnabled = !Rules.SuddenDeathEnabled; bChanged = true; }
	if (DrawStepper(NextRow(), TEXT("Penalty clock starts"), Rules.PenaltyStartsOnAward ? FString(TEXT("ON AWARD")) : FString(TEXT("IN BOX")), Delta)) { Rules.PenaltyStartsOnAward = !Rules.PenaltyStartsOnAward; bChanged = true; }
	if (DrawStepper(NextRow(), TEXT("Ejection leaves team short"), OnOff(Rules.EjectionLeavesTeamShort), Delta)) { Rules.EjectionLeavesTeamShort = !Rules.EjectionLeavesTeamShort; bChanged = true; }
	if (DrawStepper(NextRow(), TEXT("Players in the water"), FString::FromInt(Rules.PlayersInWater), Delta)) { StepInt(Rules.PlayersInWater, 3, 6); }
	if (DrawStepper(NextRow(), TEXT("Points for a win"), FString::FromInt(Rules.PointsWin), Delta)) { StepInt(Rules.PointsWin, 1, 5); }

	if (bChanged) { Desk->SaveTournament(); }
	Label(TEXT("New matches start from these rules. A match already running keeps the rules it started with."), 640.f, 670.f, 18.f, DimTextColor, EUwhDeskAlign::Centre, 1240.f);
}

// =================================================================================================
// Sheets
// =================================================================================================
FUwhDeskRect AUwhRefDeskHUD::SheetCard(const FString& Title)
{
	const FUwhDeskRect Card(200.f, 60.f, 880.f, 600.f);
	Fill(Card, PanelColor);
	Outline(Card, EdgeColor, 3.f);
	Label(Title, Card.X + Card.W * 0.5f, Card.Y + 16.f, 30.f, TextColor, EUwhDeskAlign::Centre, Card.W - 40.f);
	return Card;
}

void AUwhRefDeskHUD::DrawSheet()
{
	switch (Desk->Sheet)
	{
	case EUwhDeskSheet::CapPad:      DrawCapPadSheet(); break;
	case EUwhDeskSheet::PenaltyKind: DrawPenaltySheet(); break;
	case EUwhDeskSheet::Menu:        DrawMenuSheet(); break;
	case EUwhDeskSheet::Clock:       DrawClockSheet(); break;
	case EUwhDeskSheet::Confirm:     DrawConfirmSheet(); break;
	case EUwhDeskSheet::Keyboard:    DrawKeyboardSheet(); break;
	default: break;
	}
}

void AUwhRefDeskHUD::DrawCapPadSheet()
{
	const UwhRef::Side Team = Desk->CapTeam;
	FString Title;
	switch (Desk->CapPurpose)
	{
	case EUwhDeskCapPurpose::Goal:    Title = FString::Printf(TEXT("GOAL  -  %s (%s)  -  scorer's cap"), *ToF(UwhRef::SideName(Team)), *Desk->TeamLabel(Team)); break;
	case EUwhDeskCapPurpose::Penalty: Title = FString::Printf(TEXT("PENALTY  -  %s (%s)  -  which player?"), *ToF(UwhRef::SideName(Team)), *Desk->TeamLabel(Team)); break;
	case EUwhDeskCapPurpose::SetCap:  Title = TEXT("CORRECT THE CAP NUMBER"); break;
	}
	const FUwhDeskRect Card = SheetCard(Title);

	const FUwhDeskRect Display(Card.X + 40.f, Card.Y + 80.f, 360.f, 150.f);
	Fill(Display, BackgroundColor);
	Outline(Display, EdgeColor, 2.f);
	if (Desk->CapDigits.IsEmpty()) { LabelIn(TEXT("--"), Display, 80.f, DimTextColor); }
	else { SevenSegment(Desk->CapDigits, Display.Inset(18.f), TextColor); }

	// Who that is, and whether they have been sanctioned before (a second sanction often escalates).
	FString Hint;
	if (!Desk->CapDigits.IsEmpty())
	{
		const int32 Cap = FCString::Atoi(*Desk->CapDigits);
		if (const UwhRef::Match* Game = Desk->GetMatch())
		{
			if (const UwhRef::TeamEntry* Entry = Desk->GetTournament().FindTeam(Game->TeamName(Team))) { Hint = ToF(Entry->PlayerName(Cap)); }
			const int32 Previous = Game->SanctionCount(Team, Cap);
			if (Previous > 0) { Hint += FString::Printf(TEXT("%s%d previous sanction%s"), Hint.IsEmpty() ? TEXT("") : TEXT("  -  "), Previous, Previous == 1 ? TEXT("") : TEXT("s")); }
		}
	}
	LabelIn(Hint, FUwhDeskRect(Display.X, Display.Bottom() + 6.f, Display.W, 40.f), 22.f, StyleFace(EUwhDeskStyle::Warn));

	if (Button(FUwhDeskRect(Display.X, Card.Y + 290.f, Display.W, 92.f), TEXT("OK"), EUwhDeskStyle::Primary, true, 38.f)) { Desk->CapPadConfirm(false); return; }
	if (Desk->CapPurpose != EUwhDeskCapPurpose::SetCap
		&& Button(FUwhDeskRect(Display.X, Card.Y + 392.f, Display.W, 76.f), Desk->CapPurpose == EUwhDeskCapPurpose::Penalty ? TEXT("NO CAP (team / captain)") : TEXT("NO CAP (unknown)"), EUwhDeskStyle::Normal, true, 22.f))
	{
		Desk->CapPadConfirm(true);
		return;
	}
	if (Button(FUwhDeskRect(Display.X, Card.Y + 500.f, Display.W, 76.f), TEXT("CANCEL"), EUwhDeskStyle::Ghost, true, 24.f)) { Desk->CloseSheet(); return; }

	const TCHAR* Keys[12] = { TEXT("1"), TEXT("2"), TEXT("3"), TEXT("4"), TEXT("5"), TEXT("6"), TEXT("7"), TEXT("8"), TEXT("9"), TEXT("CLR"), TEXT("0"), TEXT("DEL") };
	for (int32 Index = 0; Index < 12; ++Index)
	{
		const FUwhDeskRect Key(Card.X + 440.f + static_cast<float>(Index % 3) * 136.f, Card.Y + 80.f + static_cast<float>(Index / 3) * 124.f, 128.f, 116.f);
		const bool bDigit = Index != 9 && Index != 11;
		if (Button(Key, Keys[Index], bDigit ? EUwhDeskStyle::Normal : EUwhDeskStyle::Ghost, true, bDigit ? 48.f : 26.f)) { Desk->CapPadKey(Keys[Index]); }
	}
}

void AUwhRefDeskHUD::DrawPenaltySheet()
{
	const UwhRef::Side Team = Desk->CapTeam;
	const UwhRef::Side Other = UwhRef::OtherSide(Team);
	const FString Who = Desk->PenaltyCap > 0 ? FString::Printf(TEXT("%s #%d"), *ToF(UwhRef::SideName(Team)), Desk->PenaltyCap)
		: FString::Printf(TEXT("%s (team)"), *ToF(UwhRef::SideName(Team)));
	const FUwhDeskRect Card = SheetCard(TEXT("SANCTION  -  ") + Who);

	Label(TEXT("INFRINGEMENT (optional)"), Card.X + 40.f, Card.Y + 66.f, 20.f, DimTextColor);
	const int32 Chips = FUwhRefDesk::InfringementCount();
	for (int32 Index = 0; Index < Chips; ++Index)
	{
		const FUwhDeskRect Chip(Card.X + 40.f + static_cast<float>(Index % 5) * 162.f, Card.Y + 94.f + static_cast<float>(Index / 5) * 62.f, 154.f, 54.f);
		const bool bSelected = Desk->PenaltyInfringement == Index;
		if (Button(Chip, FUwhRefDesk::InfringementName(Index), bSelected ? EUwhDeskStyle::Selected : EUwhDeskStyle::Ghost, true, 18.f))
		{
			Desk->PenaltyInfringement = bSelected ? INDEX_NONE : Index;
		}
	}

	Label(TEXT("SANCTION"), Card.X + 40.f, Card.Y + 230.f, 20.f, DimTextColor);
	struct FRefHudSanction { const TCHAR* Text; UwhRef::PenaltyType Type; int64 DurationMs; EUwhDeskStyle Style; };
	const FRefHudSanction Sanctions[] =
	{
		{ TEXT("CAUTION"), UwhRef::PenaltyType::Caution, 0, EUwhDeskStyle::Normal },
		{ TEXT("1 MIN"), UwhRef::PenaltyType::Timed, UwhRef::MinutesMs(1), EUwhDeskStyle::Warn },
		{ TEXT("2 MIN"), UwhRef::PenaltyType::Timed, UwhRef::MinutesMs(2), EUwhDeskStyle::Warn },
		{ TEXT("5 MIN"), UwhRef::PenaltyType::Timed, UwhRef::MinutesMs(5), EUwhDeskStyle::Warn },
		{ TEXT("EJECTION"), UwhRef::PenaltyType::Ejection, 0, EUwhDeskStyle::Danger },
	};
	for (int32 Index = 0; Index < 5; ++Index)
	{
		const FUwhDeskRect Slot(Card.X + 40.f + static_cast<float>(Index) * 162.f, Card.Y + 258.f, 154.f, 92.f);
		if (Button(Slot, Sanctions[Index].Text, Sanctions[Index].Style, true, 28.f))
		{
			Desk->AwardPenalty(Sanctions[Index].Type, Sanctions[Index].DurationMs);
			return;
		}
	}
	if (Button(FUwhDeskRect(Card.X + 40.f, Card.Y + 362.f, 397.f, 84.f), FString::Printf(TEXT("PENALTY GOAL\nto %s"), *ToF(UwhRef::SideName(Other))), EUwhDeskStyle::Primary, true, 26.f))
	{
		Desk->AwardPenaltyGoal();
		return;
	}
	if (Button(FUwhDeskRect(Card.X + 443.f, Card.Y + 362.f, 397.f, 84.f), FString::Printf(TEXT("PENALTY SHOT\nto %s"), *ToF(UwhRef::SideName(Other))), EUwhDeskStyle::Primary, true, 26.f))
	{
		Desk->AwardPenaltyShot();
		return;
	}
	LabelIn(TEXT("A time penalty starts counting when you tap IN BOX on its entry (CMAS: not until the player is in the penalty box)\nand runs with the game clock. Tap RETURN when the player is sent back in."),
		FUwhDeskRect(Card.X + 30.f, Card.Y + 452.f, Card.W - 60.f, 56.f), 18.f, DimTextColor);
	if (Button(FUwhDeskRect(Card.X + 40.f, Card.Y + 516.f, 800.f, 64.f), TEXT("CANCEL"), EUwhDeskStyle::Ghost, true, 24.f)) { Desk->CloseSheet(); }
}

void AUwhRefDeskHUD::DrawMenuSheet()
{
	const FUwhDeskRect Card = SheetCard(TEXT("MATCH MENU"));
	const UwhRef::Match* Game = Desk->GetMatch();
	const bool bOpen = Game && !Game->IsFinal();
	const bool bPlay = Game && UwhRef::IsPlayPeriod(Game->State().Per);
	const UwhRef::Tournament& Tourney = Desk->GetTournament();
	const float ColW = 392.f;
	auto Cell = [&Card, ColW](int32 Column, int32 RowIndex)
	{
		return FUwhDeskRect(Card.X + 40.f + static_cast<float>(Column) * (ColW + 16.f), Card.Y + 72.f + static_cast<float>(RowIndex) * 86.f, ColW, 74.f);
	};
	if (Button(Cell(0, 0), TEXT("END PERIOD NOW"), EUwhDeskStyle::Danger, bPlay)) { Desk->RequestEndPeriod(); return; }
	if (Button(Cell(1, 0), TEXT("SWAP ENDS"), EUwhDeskStyle::Normal, bOpen)) { Desk->CloseSheet(); Desk->SwapEnds(); return; }
	if (Button(Cell(0, 1), FString::Printf(TEXT("FORFEIT - %s WINS"), *Desk->TeamLabel(UwhRef::Side::White).ToUpper()), EUwhDeskStyle::Warn, bOpen, 22.f)) { Desk->RequestForfeit(UwhRef::Side::White); return; }
	if (Button(Cell(1, 1), FString::Printf(TEXT("FORFEIT - %s WINS"), *Desk->TeamLabel(UwhRef::Side::Black).ToUpper()), EUwhDeskStyle::Warn, bOpen, 22.f)) { Desk->RequestForfeit(UwhRef::Side::Black); return; }
	if (Button(Cell(0, 2), TEXT("ABANDON MATCH"), EUwhDeskStyle::Danger, bOpen)) { Desk->RequestAbandon(); return; }
	if (Button(Cell(1, 2), TEXT("FILE + CLOSE MATCH"), EUwhDeskStyle::Normal, Game != nullptr)) { Desk->CloseSheet(); Desk->RequestCloseMatch(); return; }
	if (Button(Cell(0, 3), Tourney.HapticsEnabled ? TEXT("HAPTICS: ON") : TEXT("HAPTICS: OFF"), Tourney.HapticsEnabled ? EUwhDeskStyle::Selected : EUwhDeskStyle::Ghost)) { Desk->ToggleHaptics(); }
	if (Button(Cell(1, 3), Tourney.FlashEnabled ? TEXT("SCREEN FLASH: ON") : TEXT("SCREEN FLASH: OFF"), Tourney.FlashEnabled ? EUwhDeskStyle::Selected : EUwhDeskStyle::Ghost)) { Desk->ToggleFlash(); }
	if (Button(Cell(0, 4), TEXT("TOURNAMENT HOME"), EUwhDeskStyle::Normal)) { Desk->ReturnHome(); return; }
	if (Button(Cell(1, 4), TEXT("ADD NOTE"), EUwhDeskStyle::Normal, Game != nullptr)) { Desk->AddNote(); return; }
	if (Button(FUwhDeskRect(Card.X + 40.f, Card.Bottom() - 88.f, 800.f, 68.f), TEXT("BACK TO THE MATCH"), EUwhDeskStyle::Primary, true, 26.f)) { Desk->CloseSheet(); }
}

void AUwhRefDeskHUD::DrawClockSheet()
{
	const FUwhDeskRect Card = SheetCard(TEXT("CORRECT THE CLOCK"));
	const UwhRef::Match* Game = Desk->GetMatch();
	if (!Game) { Desk->CloseSheet(); return; }
	SevenSegment(RefHudClock(Game->DisplayMs(), true), FUwhDeskRect(Card.X + 140.f, Card.Y + 80.f, 600.f, 150.f), Game->ClockRunning() ? ClockRunningColor : ClockStoppedColor);
	Label(ToF(UwhRef::PeriodName(Game->State().Per)) + (Game->ClockRunning() ? TEXT("  -  running") : TEXT("  -  stopped")), Card.X + Card.W * 0.5f, Card.Y + 240.f, 22.f, DimTextColor, EUwhDeskAlign::Centre);
	struct FRefHudStep { const TCHAR* Text; int64 Delta; };
	const FRefHudStep Steps[] =
	{
		{ TEXT("-1:00"), -UwhRef::MinutesMs(1) }, { TEXT("-0:10"), -UwhRef::SecondsMs(10) }, { TEXT("-0:01"), -UwhRef::SecondsMs(1) },
		{ TEXT("+0:01"), UwhRef::SecondsMs(1) }, { TEXT("+0:10"), UwhRef::SecondsMs(10) }, { TEXT("+1:00"), UwhRef::MinutesMs(1) },
	};
	for (int32 Index = 0; Index < 6; ++Index)
	{
		const FUwhDeskRect Step(Card.X + 40.f + static_cast<float>(Index) * 136.f, Card.Y + 290.f, 128.f, 96.f);
		if (Button(Step, Steps[Index].Text, Steps[Index].Delta < 0 ? EUwhDeskStyle::Normal : EUwhDeskStyle::Selected, true, 30.f)) { Desk->AdjustClock(Steps[Index].Delta); }
	}
	LabelIn(TEXT("Changes the time shown (+ gives time back). Every correction is logged in the report."), FUwhDeskRect(Card.X + 30.f, Card.Y + 400.f, Card.W - 60.f, 50.f), 20.f, DimTextColor);
	if (Button(FUwhDeskRect(Card.X + 240.f, Card.Bottom() - 104.f, 400.f, 80.f), TEXT("DONE"), EUwhDeskStyle::Primary, true, 30.f)) { Desk->CloseSheet(); }
}

void AUwhRefDeskHUD::DrawConfirmSheet()
{
	const FUwhDeskRect Card = SheetCard(TEXT("CONFIRM"));
	LabelIn(Desk->ConfirmText, FUwhDeskRect(Card.X + 40.f, Card.Y + 90.f, Card.W - 80.f, 300.f), 32.f, TextColor);
	if (Button(FUwhDeskRect(Card.X + 40.f, Card.Bottom() - 140.f, 390.f, 110.f), TEXT("CANCEL"), EUwhDeskStyle::Ghost, true, 30.f)) { Desk->CloseSheet(); return; }
	if (Button(FUwhDeskRect(Card.Right() - 430.f, Card.Bottom() - 140.f, 390.f, 110.f), Desk->ConfirmButton, EUwhDeskStyle::Danger, true, 30.f)) { Desk->RunConfirm(); }
}

void AUwhRefDeskHUD::DrawKeyboardSheet()
{
	const FUwhDeskRect Card = SheetCard(Desk->KeyboardTitle);
	const FUwhDeskRect Field(Card.X + 40.f, Card.Y + 66.f, Card.W - 80.f, 70.f);
	Fill(Field, BackgroundColor);
	Outline(Field, EdgeColor, 2.f);
	const bool bCaret = Pulse(1.2f) > 0.5f;
	LabelIn(Desk->KeyboardText + (bCaret ? TEXT("|") : TEXT(" ")), Field, 34.f, TextColor, EUwhDeskAlign::Left);

	const TCHAR* Rows[] = { TEXT("1234567890"), TEXT("QWERTYUIOP"), TEXT("ASDFGHJKL'"), TEXT("ZXCVBNM-.&") };
	const float KeyW = 76.f;
	const float KeyH = 70.f;
	for (int32 RowIndex = 0; RowIndex < 4; ++RowIndex)
	{
		const FString Keys(Rows[RowIndex]);
		for (int32 Column = 0; Column < Keys.Len(); ++Column)
		{
			const FString Key = FString::Chr(Keys[Column]);
			const FUwhDeskRect Rect(Card.X + 40.f + static_cast<float>(Column) * (KeyW + 4.f), Card.Y + 150.f + static_cast<float>(RowIndex) * (KeyH + 6.f), KeyW, KeyH);
			if (Button(Rect, Desk->bKeyboardLower ? Key.ToLower() : Key, EUwhDeskStyle::Normal, true, 30.f)) { Desk->KeyboardKey(Key); }
		}
	}
	const float BottomY = Card.Y + 150.f + 4.f * (KeyH + 6.f);
	if (Button(FUwhDeskRect(Card.X + 40.f, BottomY, 140.f, KeyH), Desk->bKeyboardLower ? TEXT("ABC") : TEXT("abc"), EUwhDeskStyle::Ghost, true, 24.f)) { Desk->KeyboardKey(TEXT("CASE")); }
	if (Button(FUwhDeskRect(Card.X + 188.f, BottomY, 336.f, KeyH), TEXT("SPACE"), EUwhDeskStyle::Normal, true, 24.f)) { Desk->KeyboardKey(TEXT("SPACE")); }
	if (Button(FUwhDeskRect(Card.X + 532.f, BottomY, 140.f, KeyH), TEXT("DEL"), EUwhDeskStyle::Ghost, true, 24.f)) { Desk->KeyboardKey(TEXT("DEL")); }
	if (Button(FUwhDeskRect(Card.X + 680.f, BottomY, 160.f, KeyH), TEXT("DONE"), EUwhDeskStyle::Primary, true, 26.f)) { Desk->KeyboardConfirm(); return; }
	if (Button(FUwhDeskRect(Card.X + 40.f, Card.Bottom() - 60.f, 800.f, 48.f), TEXT("CANCEL"), EUwhDeskStyle::Ghost, true, 22.f)) { Desk->CloseSheet(); }
}
