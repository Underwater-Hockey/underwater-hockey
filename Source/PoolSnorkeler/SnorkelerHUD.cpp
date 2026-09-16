#include "SnorkelerHUD.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerPlayerController.h"
#include "SnorkelerSettings.h"
#include "UwhDeckRefereeStation.h"
#include "BreathComponent.h"

#include "GameFramework/PlayerController.h"

#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"

namespace
{
	/** Component-wise colour blend. Spelled out rather than FMath::Lerp so there is no dependence on
	    a scalar-times-FLinearColor overload, and named distinctively because UBT unity-builds the
	    module's .cpp files into one translation unit (see PoolSnorkeler.h on the log category). */
	FLinearColor SnorkelerHudBlendColor(const FLinearColor& A, const FLinearColor& B, float T)
	{
		const float BlendAlpha = FMath::Clamp(T, 0.f, 1.f);
		return FLinearColor(
			FMath::Lerp(A.R, B.R, BlendAlpha),
			FMath::Lerp(A.G, B.G, BlendAlpha),
			FMath::Lerp(A.B, B.B, BlendAlpha),
			FMath::Lerp(A.A, B.A, BlendAlpha));
	}

	/** The word drawn inside each touch button. Same distinctive-naming rule as above. */
	const TCHAR* SnorkelerHudTouchButtonLabel(ESnorkelerTouchButton Button)
	{
		switch (Button)
		{
		case ESnorkelerTouchButton::Dive:  return TEXT("DIVE");
		case ESnorkelerTouchButton::Rise:  return TEXT("RISE");
		case ESnorkelerTouchButton::Stick: return TEXT("STICK");
		case ESnorkelerTouchButton::View:  return TEXT("VIEW");
		case ESnorkelerTouchButton::Menu:  return TEXT("MENU");
		default:                           return TEXT("");
		}
	}
}

ASnorkelerHUD::ASnorkelerHUD()
{
	PrimaryActorTick.bCanEverTick = false;
}

float ASnorkelerHUD::GetUiScale() const
{
	if (!Canvas) { return 1.f; }
	const float Lo = FMath::Max(0.05f, UiScaleMin);
	const float Hi = FMath::Max(Lo, UiScaleMax);
	return FMath::Clamp(FMath::Min(Canvas->ClipX / 1280.f, Canvas->ClipY / 720.f), Lo, Hi);
}

void ASnorkelerHUD::DrawHUD()
{
	Super::DrawHUD();

	if (!Canvas || !GEngine) { return; }

	// The controller cannot do this for itself: a paused player controller ticks its input and
	// nothing else, and the settings panel pauses the game.
	ASnorkelerPlayerController* MenuPC = Cast<ASnorkelerPlayerController>(PlayerOwner);
	if (MenuPC) { MenuPC->TickSettingsMenu(); }

	DrawMatchHUD();

	// Last, over everything, including the dead-ball banners (which return early below).
	if (MenuPC && MenuPC->IsSettingsMenuOpen())
	{
		if (UFont* MenuFont = GEngine->GetLargeFont())
		{
			DrawSettingsMenu(MenuPC->GetSettingsMenu(), MenuFont, GetUiScale());
		}
	}
}

void ASnorkelerHUD::DrawMatchHUD()
{
	if (!Canvas || !GEngine) { return; }

	UWorld* World = GetWorld();
	if (!World) { return; }

	ASnorkelerGameMode* GM = Cast<ASnorkelerGameMode>(UGameplayStatics::GetGameMode(World));
	if (!GM) { return; }

	UFont* Font = GEngine->GetLargeFont();
	if (!Font) { return; }

	const float CentreX = Canvas->ClipX * 0.5f;

	// --- one scale and one set of safe-area insets for the whole HUD. Everything below is quoted at
	// 1280x720 and multiplied by UiScale; the insets keep the score out from under the Dynamic
	// Island and the breath bar off the home indicator. On a desktop monitor the platform reports no
	// safe zone, so this is the 4% fallback and the layout is unchanged in spirit, just inset.
	const float UiScale = GetUiScale();
	{
		const FSnorkelerSafeArea Safe = ASnorkelerPlayerController::GetSafeAreaPadding(
			FMath::RoundToInt(Canvas->ClipX), FMath::RoundToInt(Canvas->ClipY), SafeAreaFallbackFraction);
		SafeAreaLeft = Safe.Left;
		SafeAreaTop = Safe.Top;
		SafeAreaRight = Safe.Right;
		SafeAreaBottom = Safe.Bottom;
	}

	// --- "WHITE  n  :  n  BLACK", drawn in three pieces so one side can be highlighted.
	const FString LeftText = FString::Printf(TEXT("WHITE  %d"), GM->ScoreWhite);
	const FString MidText = TEXT("  :  ");
	const FString RightText = FString::Printf(TEXT("%d  BLACK"), GM->ScoreBlack);

	// Local names are deliberately not X / Y / Scale: the module builds with
	// ShadowVariableWarningLevel=Error and short names in an AActor subclass are a trap.
	const float TextScale = FMath::Max(0.1f, ScoreScale) * UiScale;
	const float LeftW = static_cast<float>(Font->GetStringSize(*LeftText)) * TextScale;
	const float MidW = static_cast<float>(Font->GetStringSize(*MidText)) * TextScale;
	const float RightW = static_cast<float>(Font->GetStringSize(*RightText)) * TextScale;

	float DrawX = CentreX - (LeftW + MidW + RightW) * 0.5f;
	const float DrawY = SafeAreaTop + ScoreTopMargin * UiScale;

	const bool bPlayerIsWhite = (GM->PlayerTeam == EUwhTeam::White);
	DrawText(LeftText, bPlayerIsWhite ? PlayerTeamColor : NeutralColor, DrawX, DrawY, Font, TextScale);
	DrawX += LeftW;
	DrawText(MidText, NeutralColor, DrawX, DrawY, Font, TextScale);
	DrawX += MidW;
	DrawText(RightText, bPlayerIsWhite ? NeutralColor : PlayerTeamColor, DrawX, DrawY, Font, TextScale);

	// --- everything below is read off the pawn the player is actually possessing.
	if (PlayerOwner)
	{
		const ASnorkelerCharacter* Swimmer = Cast<ASnorkelerCharacter>(PlayerOwner->GetPawn());

		// --- one line of the player's own skill profile under the score, so the loadout this match
		// dealt them is readable without opening the log. Drawn at a little over half the score
		// scale and slightly dimmed, so it reads as a caption rather than a second scoreboard.
		if (Swimmer && !Swimmer->GetSkills().Name.IsEmpty())
		{
			const FSnorkelerSkills& Profile = Swimmer->GetSkills();
			const FString ProfileText = FString::Printf(
				TEXT("%s:  swim %.0f   sprint x%.2f   flick %.0f   bump %.0f   lungs %.0f s"),
				*Profile.Name.ToUpper(), Profile.SwimSpeed, Profile.SprintMultiplier,
				Profile.FlickDistance, Profile.BumpDistance, Profile.LungCapacitySeconds);

			const float ProfileScale = FMath::Max(0.1f, TextScale * 0.55f);
			const float ProfileW = static_cast<float>(Font->GetStringSize(*ProfileText)) * ProfileScale;
			FLinearColor ProfileColor = NeutralColor;
			ProfileColor.A *= 0.75f;
			DrawText(ProfileText, ProfileColor, CentreX - ProfileW * 0.5f,
				DrawY + Font->GetMaxCharHeight() * TextScale + 2.f * UiScale, Font, ProfileScale);
		}

		// --- FLICK marker: the local swimmer has held the stick button past FlickHoldTime and letting
		// go now will send the puck on an arc instead of a skid. Small, just under the screen centre.
		if (Swimmer && Swimmer->IsFlickPrimed())
		{
			const FString PrimeText = TEXT("FLICK");
			const float PrimeScale = FMath::Max(0.1f, FlickScale) * UiScale;
			const float PrimeW = static_cast<float>(Font->GetStringSize(*PrimeText)) * PrimeScale;
			DrawText(PrimeText, FlickPrimedColor, CentreX - PrimeW * 0.5f,
				Canvas->ClipY * 0.5f + FlickDropPixels * UiScale, Font, PrimeScale);
		}

		// --- Breath bar, bottom-left. Null-safe all the way down: no pawn, not a snorkeler, or a
		// snorkeler without a UBreathComponent all simply draw nothing.
		if (Swimmer)
		{
			DrawBreathIndicator(Swimmer->GetBreath(), Font, UiScale);
		}

		// --- touch overlay, on top of the readouts and under the banners. The controller owns the
		// layout and the finger tracking; this only paints what it reports.
		if (const ASnorkelerPlayerController* TouchPC = Cast<ASnorkelerPlayerController>(PlayerOwner))
		{
			const FSnorkelerTouchState& TouchState = TouchPC->GetTouchState();
			if (TouchState.bEnabled)
			{
				DrawTouchControls(TouchState, Font, UiScale);
			}
			// --- where the settings live, for a build with no MENU button under the thumb. One faint
			// line in the bottom-right corner, and not while the panel itself is up.
			else if (!TouchPC->IsSettingsMenuOpen())
			{
				const FString HintText = TEXT("[O]  SETTINGS");
				const float HintScale = FMath::Max(0.1f, 0.7f * UiScale);
				const float HintW = static_cast<float>(Font->GetStringSize(*HintText)) * HintScale;
				const float HintH = Font->GetMaxCharHeight() * HintScale;
				DrawText(HintText, SettingsHintColor,
					Canvas->ClipX - SafeAreaRight - HintW - 12.f * UiScale,
					Canvas->ClipY - SafeAreaBottom - HintH - 10.f * UiScale, Font, HintScale);
			}
		}
	}

	// --- what the chief referee just sounded, under the scoreboard: the signal is the one piece of
	// the match a player can miss entirely with the sound off, and the headless clips have none.
	if (const AUwhDeckRefereeStation* Station = GM->GetSignalStation())
	{
		FString SignalText;
		float SignalPulse = 0.f;
		if (Station->GetCaption(SignalText, SignalPulse))
		{
			const float SignalScale = FMath::Max(0.1f, TextScale * 0.6f);
			const float SignalW = static_cast<float>(Font->GetStringSize(*SignalText)) * SignalScale;
			FLinearColor SignalColor = SignalCaptionColor;
			SignalColor.A *= FMath::Lerp(0.45f, 1.f, FMath::Clamp(SignalPulse, 0.f, 1.f));
			DrawText(SignalText, SignalColor, CentreX - SignalW * 0.5f,
				DrawY + Font->GetMaxCharHeight() * TextScale * 1.75f, Font, SignalScale);
		}
	}

	// --- restart banners (docs/referees.md): one of GOAL! / READY / PLAY!, centred a third down.
	const float BannerScale = FMath::Max(0.1f, GoalScale) * UiScale;
	const float BannerY = Canvas->ClipY * 0.33f;
	auto DrawBanner = [&](const FString& Banner, FLinearColor BannerColor, float Alpha)
	{
		BannerColor.A = FMath::Clamp(Alpha, 0.f, 1.f);
		const float BannerW = static_cast<float>(Font->GetStringSize(*Banner)) * BannerScale;
		DrawText(Banner, BannerColor, CentreX - BannerW * 0.5f, BannerY, Font, BannerScale);
	};

	const EUwhMatchPhase Phase = GM->GetMatchPhase();
	if (Phase == EUwhMatchPhase::GoalSignal || Phase == EUwhMatchPhase::PuckReturn)
	{
		// Held solid for the whole of the referee's signal and the puck's return.
		if (!GM->LastGoalText.IsEmpty())
		{
			DrawBanner(FString::Printf(TEXT("GOAL!  %s  -  returning to walls"), *GM->LastGoalText), GoalBannerColor, 1.f);
		}
		return;
	}
	if (Phase == EUwhMatchPhase::Ready)
	{
		DrawBanner(TEXT("READY"), ReadyBannerColor, 1.f);
		return;
	}

	// Playing: PLAY! fading out after the buzzer, else the old GOAL! fade (a goal without referees
	// and without a restart phase, e.g. a game mode with the phases driven from outside).
	// The timestamps are floats and GetTimeSeconds() a double, so on the frame itself Since comes
	// out at about -2e-5 and a "< 0" guard would swallow the first frame; the guard only exists to
	// catch a genuinely stale / never-set timestamp, so it gets a small tolerance.
	if (PlayFlashSeconds > 0.f)
	{
		const float SinceBuzzer = static_cast<float>(World->GetTimeSeconds() - GM->LastBuzzerTime);
		if (SinceBuzzer >= -0.05f && SinceBuzzer < PlayFlashSeconds)
		{
			DrawBanner(TEXT("PLAY!"), PlayBannerColor, 1.f - FMath::Max(SinceBuzzer, 0.f) / PlayFlashSeconds);
			return;
		}
	}
	if (GM->LastGoalText.IsEmpty() || GoalFlashSeconds <= 0.f) { return; }
	const float Since = static_cast<float>(World->GetTimeSeconds() - GM->LastGoalTime);
	if (Since < -0.05f || Since >= GoalFlashSeconds) { return; }
	DrawBanner(FString::Printf(TEXT("GOAL!  %s"), *GM->LastGoalText), GoalBannerColor,
		1.f - FMath::Max(Since, 0.f) / GoalFlashSeconds);
}

// ---------------------------------------------------------------------------
// Settings panel
// ---------------------------------------------------------------------------
// Canvas only, like everything else here. ASnorkelerPlayerController owns the layout, the selection
// and the input; this paints the rows it reports and reads the one setting they change.
void ASnorkelerHUD::DrawSettingsMenu(const FSnorkelerSettingsMenuState& State, UFont* InFont, float InUiScale)
{
	if (!Canvas || !InFont || !State.bOpen) { return; }

	const float UiScale = FMath::Max(0.01f, InUiScale);
	const float PanelX = static_cast<float>(State.PanelMin.X);
	const float PanelY = static_cast<float>(State.PanelMin.Y);
	const float PanelW = static_cast<float>(State.PanelMax.X - State.PanelMin.X);
	const float PanelH = static_cast<float>(State.PanelMax.Y - State.PanelMin.Y);
	const float Line = FMath::Max(1.f, 2.f * UiScale);

	DrawRect(MenuDimColor, 0.f, 0.f, Canvas->ClipX, Canvas->ClipY);
	DrawRect(MenuPanelColor, PanelX, PanelY, PanelW, PanelH);
	DrawLine(PanelX, PanelY, PanelX + PanelW, PanelY, MenuAccentColor, Line);
	DrawLine(PanelX, PanelY + PanelH, PanelX + PanelW, PanelY + PanelH, MenuAccentColor, Line);
	DrawLine(PanelX, PanelY, PanelX, PanelY + PanelH, MenuAccentColor, Line);
	DrawLine(PanelX + PanelW, PanelY, PanelX + PanelW, PanelY + PanelH, MenuAccentColor, Line);

	// --- title, and a reminder that the match is standing still behind it.
	const float TitleScale = 1.4f * UiScale;
	DrawText(TEXT("SETTINGS"), MenuAccentColor, PanelX + 30.f * UiScale, PanelY + 20.f * UiScale, InFont, TitleScale);
	{
		const FString PausedText = TEXT("PAUSED");
		const float PausedScale = 0.7f * UiScale;
		const float PausedW = static_cast<float>(InFont->GetStringSize(*PausedText)) * PausedScale;
		FLinearColor PausedColor = NeutralColor;
		PausedColor.A *= 0.6f;
		DrawText(PausedText, PausedColor, PanelX + PanelW - 30.f * UiScale - PausedW,
			PanelY + 26.f * UiScale, InFont, PausedScale);
	}

	const EUwhSignalMode SignalMode = USnorkelerSettings::GetSignalMode();
	const float RowScale = 0.95f * UiScale;
	const float RowTextH = InFont->GetMaxCharHeight() * RowScale;

	for (int32 Index = 0; Index < State.Rows.Num(); ++Index)
	{
		const FSnorkelerMenuRowRect& Row = State.Rows[Index];
		const bool bSelected = (Index == State.Selected);
		const float RowX = static_cast<float>(Row.Min.X);
		const float RowY = static_cast<float>(Row.Min.Y);
		const float RowW = static_cast<float>(Row.Max.X - Row.Min.X);
		const float RowH = static_cast<float>(Row.Max.Y - Row.Min.Y);

		DrawRect(bSelected ? MenuRowSelectedColor : MenuRowColor, RowX, RowY, RowW, RowH);
		if (bSelected)
		{
			DrawRect(MenuAccentColor, RowX, RowY, 4.f * UiScale, RowH);
		}
		const float TextY = RowY + (RowH - RowTextH) * 0.5f;

		FString Label;
		FString Value;
		switch (Row.Row)
		{
		case ESnorkelerMenuRow::SignalMode:
			Label = TEXT("Underwater signal");
			Value = FString::Printf(TEXT("<    %s    >"), UwhSignalModeName(SignalMode));
			break;
		case ESnorkelerMenuRow::TestStart: Label = TEXT("Test the start signal"); break;
		case ESnorkelerMenuRow::TestStop:  Label = TEXT("Test the stop signal");  break;
		default:                           Label = TEXT("Resume match");          break;
		}

		DrawText(Label, bSelected ? MenuAccentColor : NeutralColor, RowX + 18.f * UiScale, TextY, InFont, RowScale);
		if (!Value.IsEmpty())
		{
			const float ValueW = static_cast<float>(InFont->GetStringSize(*Value)) * RowScale;
			DrawText(Value, bSelected ? MenuAccentColor : NeutralColor,
				RowX + RowW - 18.f * UiScale - ValueW, TextY, InFont, RowScale);
		}

		// --- two lines under the mode row saying what the chosen mode actually is.
		if (Row.Row == ESnorkelerMenuRow::SignalMode)
		{
			const TCHAR* DescA = (SignalMode == EUwhSignalMode::Pipe)
				? TEXT("The deck referee strikes a 5 ft steel pipe, standing half submerged")
				: TEXT("An underwater speaker on the pool wall, keyed from the referees' table.");
			const TCHAR* DescB = (SignalMode == EUwhSignalMode::Pipe)
				? TEXT("against the wall, with a 12 in pipe: one strike starts play, a fast series stops it.")
				: TEXT("One long blast starts play; a series of short blasts stops it.");
			const float DescScale = FMath::Max(0.1f, 0.62f * UiScale);
			const float DescH = InFont->GetMaxCharHeight() * DescScale;
			FLinearColor DescColor = NeutralColor;
			DescColor.A *= 0.75f;
			DrawText(DescA, DescColor, RowX + 18.f * UiScale, RowY + RowH + 10.f * UiScale, InFont, DescScale);
			DrawText(DescB, DescColor, RowX + 18.f * UiScale, RowY + RowH + 10.f * UiScale + DescH * 1.25f, InFont, DescScale);
		}
	}

	// --- key hints along the bottom of the panel.
	{
		const FString HelpText = TEXT("Up / Down  select      Left / Right  change      Enter  choose      O or Esc  close");
		const float HelpScale = FMath::Max(0.1f, 0.6f * UiScale);
		const float HelpW = static_cast<float>(InFont->GetStringSize(*HelpText)) * HelpScale;
		const float HelpH = InFont->GetMaxCharHeight() * HelpScale;
		FLinearColor HelpColor = NeutralColor;
		HelpColor.A *= 0.6f;
		DrawText(HelpText, HelpColor, PanelX + (PanelW - HelpW) * 0.5f,
			PanelY + PanelH - HelpH - 14.f * UiScale, InFont, HelpScale);
	}
}

// ---------------------------------------------------------------------------
// Breath indicator
// ---------------------------------------------------------------------------
// Bottom-left bar with a dark backing, the fill running light cyan -> amber -> red as the lungs
// empty and pulsing once IsLow(); "BREATH  12.3 s" (or "BREATH  surface") over it, "effort x1.6"
// beside that while under, and a centred SURFACE! once the swimmer is out of air. Everything is
// read through the component's BlueprintPure getters, so it works for whatever pawn the player
// happens to be possessing.
void ASnorkelerHUD::DrawBreathIndicator(const UBreathComponent* BreathComp, UFont* InFont, float InUiScale)
{
	if (!BreathComp || !InFont || !Canvas) { return; }

	const float UiScale = FMath::Max(0.01f, InUiScale);
	const float Fraction = FMath::Clamp(BreathComp->GetBreathFraction(), 0.f, 1.f);
	const bool bUnder = BreathComp->IsSnorkelSubmerged();

	// --- pulse: a slow flash once the lungs are running out, and on the warning text.
	float PulseAlpha = 1.f;
	if (const UWorld* World = GetWorld())
	{
		const float Now = static_cast<float>(World->GetTimeSeconds());
		const float Wave = FMath::Sin(2.f * UE_PI * FMath::Max(0.f, BreathPulseHz) * Now) * 0.5f + 0.5f;
		PulseAlpha = FMath::Lerp(FMath::Clamp(BreathPulseMinAlpha, 0.f, 1.f), 1.f, Wave);
	}

	// --- fill colour: cyan at full, amber by 50%, red by 25% and below.
	FLinearColor FillColor;
	if (Fraction >= 0.5f)
	{
		FillColor = SnorkelerHudBlendColor(BreathMidColor, BreathFullColor, (Fraction - 0.5f) * 2.f);
	}
	else if (Fraction >= 0.25f)
	{
		FillColor = SnorkelerHudBlendColor(BreathLowColor, BreathMidColor, (Fraction - 0.25f) * 4.f);
	}
	else
	{
		FillColor = BreathLowColor;
	}
	if (BreathComp->IsLow())
	{
		FillColor.A *= PulseAlpha;
	}

	// --- geometry, all quoted at 1280x720 and scaled from there.
	const float BarW = FMath::Max(1.f, BreathBarWidth * UiScale);
	const float BarH = FMath::Max(1.f, BreathBarHeight * UiScale);
	// Inset by the safe area so the bar clears the home indicator in landscape on a phone.
	const float BarX = SafeAreaLeft + BreathBarMarginX * UiScale;
	const float BarY = Canvas->ClipY - SafeAreaBottom - BreathBarMarginY * UiScale - BarH;
	const float Border = FMath::Max(0.f, BreathBarBorder * UiScale);

	DrawRect(BreathBackingColor, BarX - Border, BarY - Border, BarW + Border * 2.f, BarH + Border * 2.f);
	if (Fraction > 0.f)
	{
		DrawRect(FillColor, BarX, BarY, BarW * Fraction, BarH);
	}

	// --- "BREATH  12.3 s" / "BREATH  surface", sitting on top of the bar.
	const FString LabelText = bUnder
		? FString::Printf(TEXT("BREATH  %.1f s"), FMath::Clamp(BreathComp->GetSecondsRemaining(), 0.f, 999.f))
		: FString(TEXT("BREATH  surface"));

	const float LabelScale = FMath::Max(0.1f, BreathTextScale) * UiScale;
	const float LabelH = InFont->GetMaxCharHeight() * LabelScale;
	const float LabelY = BarY - Border - LabelH - 3.f * UiScale;
	DrawText(LabelText, BreathLabelColor, BarX, LabelY, InFont, LabelScale);

	// --- "effort x1.6" beside it, only while there is a drain to attribute it to.
	if (bUnder)
	{
		const float LabelW = static_cast<float>(InFont->GetStringSize(*LabelText)) * LabelScale;
		const FString EffortText = FString::Printf(TEXT("effort x%.1f"), BreathComp->GetEffort());
		const float EffortScale = FMath::Max(0.1f, BreathEffortScale) * UiScale;
		const float EffortH = InFont->GetMaxCharHeight() * EffortScale;
		DrawText(EffortText, BreathEffortColor, BarX + LabelW + 12.f * UiScale,
			LabelY + (LabelH - EffortH), InFont, EffortScale);
	}

	// --- SURFACE!: the lungs are empty and BreathComponent is already pushing the swimmer up.
	if (BreathComp->IsOutOfBreath())
	{
		const FString WarnText = TEXT("SURFACE!");
		const float WarnScale = FMath::Max(0.1f, BreathWarnScale) * UiScale;
		const float WarnW = static_cast<float>(InFont->GetStringSize(*WarnText)) * WarnScale;
		FLinearColor WarnColor = BreathLowColor;
		WarnColor.A = PulseAlpha;
		DrawText(WarnText, WarnColor, Canvas->ClipX * 0.5f - WarnW * 0.5f,
			Canvas->ClipY * FMath::Clamp(BreathWarnScreenY, 0.f, 1.f), InFont, WarnScale);
	}
}

// ---------------------------------------------------------------------------
// Canvas primitives
// ---------------------------------------------------------------------------
// AHUD hands us rectangles, lines and text. That is enough: a disc is a stack of horizontal
// scanline rectangles and a ring is a closed polyline. Doing it this way keeps the overlay free of
// any texture, material or Slate dependency - no new assets, which is the house rule.

void ASnorkelerHUD::DrawDisc(const FVector2D& Centre, float Radius, const FLinearColor& DiscColor)
{
	if (!Canvas || Radius <= 0.5f || DiscColor.A <= 0.f) { return; }

	// FVector2D is double-precision in UE5 (LWC) and every canvas call takes floats, so the centre is
	// narrowed once here rather than at a dozen call sites.
	const float CX = static_cast<float>(Centre.X);
	const float CY = static_cast<float>(Centre.Y);

	// One row every ~1 px is indistinguishable from a real circle at these sizes, and the row count
	// is clamped so a huge disc on a 4K screen still costs a bounded number of DrawRect calls.
	const int32 Rows = FMath::Clamp(FMath::CeilToInt(Radius), 8, 96);
	const float RowHeight = (Radius * 2.f) / static_cast<float>(Rows);

	for (int32 Row = 0; Row < Rows; ++Row)
	{
		// Half-width at the vertical centre of this row: sqrt(R^2 - dy^2).
		const float RowTop = CY - Radius + Row * RowHeight;
		const float DeltaY = (RowTop + RowHeight * 0.5f) - CY;
		const float HalfWidth = FMath::Sqrt(FMath::Max(0.f, Radius * Radius - DeltaY * DeltaY));
		if (HalfWidth <= 0.25f) { continue; }
		DrawRect(DiscColor, CX - HalfWidth, RowTop, HalfWidth * 2.f, RowHeight + 0.5f);
	}
}

void ASnorkelerHUD::DrawRing(const FVector2D& Centre, float Radius, float Thickness, const FLinearColor& RingColor)
{
	DrawArc(Centre, Radius, Thickness, 1.f, RingColor);
}

void ASnorkelerHUD::DrawArc(const FVector2D& Centre, float Radius, float Thickness, float Fraction, const FLinearColor& ArcColor)
{
	if (!Canvas || Radius <= 0.5f || ArcColor.A <= 0.f) { return; }

	const float Sweep = FMath::Clamp(Fraction, 0.f, 1.f);
	if (Sweep <= 0.f) { return; }

	const int32 Segments = FMath::Max(3, FMath::CeilToInt(FMath::Max(3, TouchCircleSegments) * Sweep));
	const float Line = FMath::Max(1.f, Thickness);
	const float CX = static_cast<float>(Centre.X);
	const float CY = static_cast<float>(Centre.Y);

	// Starts at 12 o'clock and sweeps clockwise, because that is how a filling timer reads.
	float PrevX = CX;
	float PrevY = CY - Radius;
	for (int32 Step = 1; Step <= Segments; ++Step)
	{
		const float Alpha = static_cast<float>(Step) / static_cast<float>(Segments);
		const float Angle = -(UE_PI * 0.5f) + Alpha * Sweep * 2.f * UE_PI;
		const float PointX = CX + FMath::Cos(Angle) * Radius;
		const float PointY = CY + FMath::Sin(Angle) * Radius;
		DrawLine(PrevX, PrevY, PointX, PointY, ArcColor, Line);
		PrevX = PointX;
		PrevY = PointY;
	}
}

void ASnorkelerHUD::DrawCentredText(const FString& Text, const FVector2D& Centre, UFont* InFont, float InScale, const FLinearColor& TextColor)
{
	if (!InFont || Text.IsEmpty()) { return; }
	const float Scale = FMath::Max(0.05f, InScale);
	const float Width = static_cast<float>(InFont->GetStringSize(*Text)) * Scale;
	const float Height = InFont->GetMaxCharHeight() * Scale;
	DrawText(Text, TextColor, static_cast<float>(Centre.X) - Width * 0.5f,
		static_cast<float>(Centre.Y) - Height * 0.5f, InFont, Scale);
}

// ---------------------------------------------------------------------------
// Touch overlay
// ---------------------------------------------------------------------------
// The floating move stick on the left (base ring where the thumb landed, thumb disc where it is
// now, a SPRINT pip once it is out at the rim), and the four buttons up the right edge. The STICK
// button carries a filling arc that closes at ASnorkelerCharacter::FlickHoldTime, so the player can
// see the flick coming instead of counting to half a second - the existing FLICK marker under the
// crosshair then confirms it is primed.
//
// Nothing here decides anything: every position, radius and pressed flag comes from
// ASnorkelerPlayerController::GetTouchState(), which is also what the fingers are hit-tested
// against. One source of truth for where the buttons are.
void ASnorkelerHUD::DrawTouchControls(const FSnorkelerTouchState& State, UFont* InFont, float InUiScale)
{
	if (!Canvas) { return; }

	const float UiScale = FMath::Max(0.01f, InUiScale);
	const float Line = FMath::Max(1.f, TouchLineThickness * UiScale);
	const float BaseAlpha = FMath::Clamp(TouchOpacity, 0.f, 1.f);
	const float ActiveAlpha = FMath::Clamp(TouchActiveOpacity, 0.f, 1.f);

	auto Tint = [](FLinearColor InColor, float Alpha)
	{
		InColor.A = Alpha;
		return InColor;
	};

	// --- the floating move stick. Drawn only while a thumb is down: an empty ring sitting in the
	// corner of the screen would be a lie, since the stick appears wherever the thumb lands.
	if (State.bStickActive && State.StickRadius > 0.f)
	{
		DrawRing(State.StickAnchor, State.StickRadius, Line, Tint(TouchBaseColor, BaseAlpha));

		const float ThumbRadius = FMath::Max(4.f, State.StickRadius * FMath::Clamp(TouchThumbFraction, 0.1f, 1.f));
		const bool bDeflected = !State.StickValue.IsNearlyZero();
		const FLinearColor ThumbColor = (bDeflected && !State.bAutoPilot) ? TouchActiveColor : TouchBaseColor;
		DrawDisc(State.StickThumb, ThumbRadius, Tint(ThumbColor, bDeflected ? ActiveAlpha : BaseAlpha));

		// SPRINT pip: auto-sprint has no button of its own, so it needs a tell.
		if (State.bSprinting && !State.bAutoPilot)
		{
			DrawRing(State.StickAnchor, State.StickRadius + Line * 2.f, Line, Tint(TouchSprintColor, ActiveAlpha));
			DrawCentredText(FString(TEXT("SPRINT")),
				FVector2D(State.StickAnchor.X, State.StickAnchor.Y - State.StickRadius - 14.f * UiScale),
				InFont, FMath::Max(0.1f, TouchLabelScale) * UiScale * 0.85f,
				Tint(TouchSprintColor, ActiveAlpha));
		}
	}

	// --- the buttons. A press tints and fills; on auto-pilot (a dead-ball restart, when the pawn
	// ignores move / stick / dive input anyway) the tint is held back so the overlay does not claim
	// to be doing something the pawn is discarding.
	const float LabelScale = FMath::Max(0.1f, TouchLabelScale) * UiScale;
	for (const FSnorkelerTouchButtonState& Button : State.Buttons)
	{
		if (Button.Radius <= 0.f) { continue; }

		const bool bLit = Button.bPressed && !State.bAutoPilot;
		const FLinearColor Face = bLit ? TouchActiveColor : TouchBaseColor;

		// A filled disc only while held; otherwise a faint fill plus the outline, so the button is
		// legible against bright water without ever hiding the pool.
		DrawDisc(Button.Centre, Button.Radius, Tint(Face, bLit ? ActiveAlpha * 0.55f : BaseAlpha * 0.35f));
		DrawRing(Button.Centre, Button.Radius, Line, Tint(Face, bLit ? ActiveAlpha : BaseAlpha));

		// STICK: the arc closes as the hold approaches FlickHoldTime; a release after it completes
		// is a flick instead of a bump.
		if (Button.Button == ESnorkelerTouchButton::Stick && State.StickHoldFraction > 0.f)
		{
			DrawArc(Button.Centre, Button.Radius - Line, Line * 2.f, State.StickHoldFraction,
				Tint(TouchFlickArcColor, ActiveAlpha));
		}

		DrawCentredText(FString(SnorkelerHudTouchButtonLabel(Button.Button)), Button.Centre, InFont,
			(Button.Button == ESnorkelerTouchButton::View) ? LabelScale * 0.8f : LabelScale,
			Tint(TouchLabelColor, bLit ? 1.f : FMath::Max(BaseAlpha * 2.2f, 0.55f)));
	}
}
