#include "SnorkelerHUD.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerPlayerController.h"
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
		// UGameViewportClient draws every HUD inside UCanvas::ApplySafeZoneTransform. On an iPhone that
		// canvas is already shrunk to the safe region with its origin moved in by the left / top insets
		// (124 px in X on a 2x iPhone 16 Pro in landscape). The controller's button centres and finger
		// positions are in full-viewport pixels - the space touches arrive in - so they are converted
		// with this origin, and the insets below are re-expressed from the canvas edges rather than
		// applied a second time on top of the engine's.
		const FVector TransformOrigin = Canvas->Canvas ? Canvas->Canvas->GetTransform().GetOrigin() : FVector::ZeroVector;
		CanvasOrigin = FVector2D(TransformOrigin.X, TransformOrigin.Y);

		int32 FullX = 0;
		int32 FullY = 0;
		if (PlayerOwner) { PlayerOwner->GetViewportSize(FullX, FullY); }
		if (FullX <= 0 || FullY <= 0)
		{
			FullX = FMath::RoundToInt(Canvas->ClipX + static_cast<float>(CanvasOrigin.X));
			FullY = FMath::RoundToInt(Canvas->ClipY + static_cast<float>(CanvasOrigin.Y));
		}

		const FSnorkelerSafeArea Safe = ASnorkelerPlayerController::GetSafeAreaPadding(FullX, FullY, SafeAreaFallbackFraction);
		const float CanvasLeft = static_cast<float>(CanvasOrigin.X);
		const float CanvasTop = static_cast<float>(CanvasOrigin.Y);
		SafeAreaLeft = FMath::Max(0.f, Safe.Left - CanvasLeft);
		SafeAreaTop = FMath::Max(0.f, Safe.Top - CanvasTop);
		SafeAreaRight = FMath::Max(0.f, Safe.Right - (static_cast<float>(FullX) - CanvasLeft - Canvas->ClipX));
		SafeAreaBottom = FMath::Max(0.f, Safe.Bottom - (static_cast<float>(FullY) - CanvasTop - Canvas->ClipY));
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
			// Power builds while the button is held; the number tells the player how hard it will go.
			const FString PrimeText = FString::Printf(TEXT("FLICK %d%%"),
				FMath::RoundToInt(Swimmer->GetFlickPower() * 100.f));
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
			// The setup menu covers everything else - touch controls and banners included.
			if (TouchPC->GetMenuState().bOpen)
			{
				DrawSetupMenu(TouchPC->GetMenuState(), Font);
				return;
			}
			const FSnorkelerTouchState& TouchState = TouchPC->GetTouchState();
			if (TouchState.bEnabled)
			{
				// The controller's own scale (full viewport), not the HUD's (safe-zone canvas), so the
				// labels match the radii they sit in.
				DrawTouchControls(TouchState, Font, TouchState.UiScale);
			}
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
	// Every position in State is in full-viewport pixels; the canvas may be the engine's safe-zone
	// canvas, offset by CanvasOrigin (see DrawHUD).
	if (State.bStickActive && State.StickRadius > 0.f)
	{
		const FVector2D StickAnchorLocal = State.StickAnchor - CanvasOrigin;
		const FVector2D StickThumbLocal = State.StickThumb - CanvasOrigin;

		DrawRing(StickAnchorLocal, State.StickRadius, Line, Tint(TouchBaseColor, BaseAlpha));

		const float ThumbRadius = FMath::Max(4.f, State.StickRadius * FMath::Clamp(TouchThumbFraction, 0.1f, 1.f));
		const bool bDeflected = !State.StickValue.IsNearlyZero();
		const FLinearColor ThumbColor = (bDeflected && !State.bAutoPilot) ? TouchActiveColor : TouchBaseColor;
		DrawDisc(StickThumbLocal, ThumbRadius, Tint(ThumbColor, bDeflected ? ActiveAlpha : BaseAlpha));

		// SPRINT pip: auto-sprint has no button of its own, so it needs a tell.
		if (State.bSprinting && !State.bAutoPilot)
		{
			DrawRing(StickAnchorLocal, State.StickRadius + Line * 2.f, Line, Tint(TouchSprintColor, ActiveAlpha));
			DrawCentredText(FString(TEXT("SPRINT")),
				FVector2D(StickAnchorLocal.X, StickAnchorLocal.Y - State.StickRadius - 14.f * UiScale),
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

		// Hit-tested in viewport pixels, drawn on the (possibly safe-zone-offset) canvas.
		const FVector2D ButtonCentre = Button.Centre - CanvasOrigin;
		const bool bLit = Button.bPressed && !State.bAutoPilot;
		const FLinearColor Face = bLit ? TouchActiveColor : TouchBaseColor;

		// A filled disc only while held; otherwise a faint fill plus the outline, so the button is
		// legible against bright water without ever hiding the pool.
		DrawDisc(ButtonCentre, Button.Radius, Tint(Face, bLit ? ActiveAlpha * 0.55f : BaseAlpha * 0.35f));
		DrawRing(ButtonCentre, Button.Radius, Line, Tint(Face, bLit ? ActiveAlpha : BaseAlpha));

		// STEAL available: another swimmer's puck is inside StealRadius of the blade, so pressing
		// STICK takes it. A bold outline (TouchStealColor, green) just outside the disc, at full
		// opacity so it reads at a glance during play.
		if (Button.Button == ESnorkelerTouchButton::Stick && State.bStealAvailable)
		{
			DrawRing(ButtonCentre, Button.Radius + Line * 2.f, Line * 3.f, TouchStealColor);
		}

		// STICK: the arc closes as the hold approaches FlickHoldTime; a release after it completes
		// is a flick instead of a bump.
		if (Button.Button == ESnorkelerTouchButton::Stick && State.StickHoldFraction > 0.f)
		{
			DrawArc(ButtonCentre, Button.Radius - Line, Line * 2.f, State.StickHoldFraction,
				Tint(TouchFlickArcColor, ActiveAlpha));
		}

		DrawCentredText(FString(SnorkelerHudTouchButtonLabel(Button.Button)), ButtonCentre, InFont,
			(Button.Button == ESnorkelerTouchButton::View || Button.Button == ESnorkelerTouchButton::Menu) ? LabelScale * 0.8f : LabelScale,
			Tint(TouchLabelColor, bLit ? 1.f : FMath::Max(BaseAlpha * 2.2f, 0.55f)));
	}

	// --- flick aim: the finger holding STICK has slid far enough to steer the view. A thin line from the
	// button to the finger and a small ring under it say "this slide is aiming"; both brighten once the
	// hold has become a flick (the arc on STICK is closed), which is the moment aiming matters.
	if (State.bStickAiming && State.Buttons.IsValidIndex(static_cast<int32>(ESnorkelerTouchButton::Stick)))
	{
		const FSnorkelerTouchButtonState& StickButton = State.Buttons[static_cast<int32>(ESnorkelerTouchButton::Stick)];
		const FVector2D From = StickButton.Centre - CanvasOrigin;
		const FVector2D To = State.StickAimPoint - CanvasOrigin;
		const float AimAlpha = (State.StickHoldFraction >= 1.f) ? ActiveAlpha : BaseAlpha;
		const FLinearColor AimColor = Tint(TouchFlickArcColor, AimAlpha);
		DrawLine(static_cast<float>(From.X), static_cast<float>(From.Y), static_cast<float>(To.X), static_cast<float>(To.Y), AimColor, Line);
		DrawRing(To, 14.f * UiScale, Line, AimColor);
	}

	// --- snorkeler.TouchDebug: a magenta crosshair wherever the engine says a finger is (after
	// snorkeler.TouchScale), and a readout of the last press. A crosshair that is not under the finger
	// means the touch Location and the viewport are in different pixel spaces.
	if (State.bDebug)
	{
		const FLinearColor DebugColor(1.f, 0.1f, 0.9f, 1.f);
		const float Arm = 24.f * UiScale;
		for (const FVector2D& Finger : State.DebugFingers)
		{
			const float FX = static_cast<float>(Finger.X - CanvasOrigin.X);
			const float FY = static_cast<float>(Finger.Y - CanvasOrigin.Y);
			DrawLine(FX - Arm, FY, FX + Arm, FY, DebugColor, Line);
			DrawLine(FX, FY - Arm, FX, FY + Arm, DebugColor, Line);
		}

		const FString Readout = FString::Printf(
			TEXT("touch raw %.0f,%.0f  x%.3f -> %.0f,%.0f   viewport %.0fx%.0f   canvas %.0fx%.0f @ %.0f,%.0f"),
			State.DebugLastRaw.X, State.DebugLastRaw.Y, State.DebugTouchScale.X,
			State.DebugLastScaled.X, State.DebugLastScaled.Y,
			State.DebugViewport.X, State.DebugViewport.Y, Canvas->ClipX, Canvas->ClipY,
			CanvasOrigin.X, CanvasOrigin.Y);
		const float ReadoutScale = FMath::Max(0.1f, TouchLabelScale) * UiScale * 0.8f;
		DrawText(Readout, DebugColor, SafeAreaLeft + 8.f * UiScale, Canvas->ClipY * 0.5f, InFont, ReadoutScale);

		// Why the STICK outline is or is not lit: a steal needs the flat distance inside the radius
		// AND the swimmer on the bottom.
		const FString StealText = (State.DebugStealDistance < 0.f)
			? FString(TEXT("steal: nobody else is carrying the puck"))
			: FString::Printf(TEXT("steal: %.0f cm flat (need <= %.0f)   on bottom: %s   outline: %s"),
				State.DebugStealDistance, State.DebugStealRadius,
				State.bDebugAtBottom ? TEXT("yes") : TEXT("NO"),
				State.bStealAvailable ? TEXT("ON") : TEXT("off"));
		DrawText(StealText, DebugColor, SafeAreaLeft + 8.f * UiScale,
			Canvas->ClipY * 0.5f + InFont->GetMaxCharHeight() * ReadoutScale + 4.f * UiScale, InFont, ReadoutScale);
	}
}

// ---------------------------------------------------------------------------
// Game setup menu
// ---------------------------------------------------------------------------
// Same rules as the touch overlay: the controller lays the tiles out in viewport pixels and
// hit-tests them; this only paints, subtracting CanvasOrigin because the HUD canvas sits inside the
// engine's safe-zone transform.
void ASnorkelerHUD::DrawSetupMenu(const FSnorkelerMenuState& Menu, UFont* InFont)
{
	if (!Canvas || !InFont) { return; }
	const float MenuScale = FMath::Max(0.1f, Menu.UiScale);

	// Dim the whole screen, safe-zone margins included (the canvas origin is inset, so start behind it).
	const float OriginX = static_cast<float>(CanvasOrigin.X);
	const float OriginY = static_cast<float>(CanvasOrigin.Y);
	DrawRect(MenuDimColor, -OriginX, -OriginY, Canvas->ClipX + OriginX * 2.f + 4.f, Canvas->ClipY + OriginY * 2.f + 4.f);

	const FString TitleText = Menu.Title.IsEmpty() ? FString(TEXT("POOL SNORKELER")) : Menu.Title;
	DrawCentredText(TitleText, Menu.TitleCentre - CanvasOrigin, InFont, 1.5f * MenuScale, MenuTextColor);
	if (!Menu.Subtitle.IsEmpty())
	{
		DrawCentredText(Menu.Subtitle,
			FVector2D(Menu.TitleCentre.X, Menu.TitleCentre.Y + 38.f * MenuScale) - CanvasOrigin, InFont, 0.7f * MenuScale, MenuDetailColor);
	}
	// Section headings ("VENUE") in the outline colour, so they read as labels rather than buttons.
	for (const FSnorkelerMenuHeading& Heading : Menu.Headings)
	{
		DrawCentredText(Heading.Text, Heading.Centre - CanvasOrigin, InFont, 0.8f * MenuScale, MenuOutlineColor);
	}

	const float Line = FMath::Max(1.f, 2.f * MenuScale);
	for (const FSnorkelerMenuItem& Item : Menu.Items)
	{
		const FVector2D TileCentre = Item.Centre - CanvasOrigin;
		const float Left = static_cast<float>(TileCentre.X - Item.HalfSize.X);
		const float Top = static_cast<float>(TileCentre.Y - Item.HalfSize.Y);
		const float Right = static_cast<float>(TileCentre.X + Item.HalfSize.X);
		const float Bottom = static_cast<float>(TileCentre.Y + Item.HalfSize.Y);

		DrawRect(Item.bCurrent ? MenuCurrentColor : MenuTileColor, Left, Top, Right - Left, Bottom - Top);
		DrawLine(Left, Top, Right, Top, MenuOutlineColor, Line);
		DrawLine(Right, Top, Right, Bottom, MenuOutlineColor, Line);
		DrawLine(Right, Bottom, Left, Bottom, MenuOutlineColor, Line);
		DrawLine(Left, Bottom, Left, Top, MenuOutlineColor, Line);

		// A slim tile (RESUME, SETTINGS, BACK) packs its two lines tighter than a full-height one. A slim
		// tile that can carry a badge (the PLAYER choices on the settings page) keeps a third line free for
		// it at the bottom, decided by the badge STRING rather than bCurrent so a whole row lines up.
		const bool bSlimTile = Item.HalfSize.Y < 50.f * MenuScale;
		const bool bSlimWithBadge = bSlimTile && !Item.Badge.IsEmpty();
		if (Item.Detail.IsEmpty())
		{
			DrawCentredText(Item.Label, FVector2D(TileCentre.X, TileCentre.Y - (bSlimWithBadge ? 7.f : 0.f) * MenuScale),
				InFont, 0.95f * MenuScale, MenuTextColor);
		}
		else if (bSlimWithBadge)
		{
			DrawCentredText(Item.Label, FVector2D(TileCentre.X, TileCentre.Y - 13.f * MenuScale), InFont, 0.9f * MenuScale, MenuTextColor);
			DrawCentredText(Item.Detail, FVector2D(TileCentre.X, TileCentre.Y + 8.f * MenuScale), InFont, 0.5f * MenuScale, MenuDetailColor);
		}
		else if (bSlimTile)
		{
			DrawCentredText(Item.Label, FVector2D(TileCentre.X, TileCentre.Y - 10.f * MenuScale), InFont, 0.95f * MenuScale, MenuTextColor);
			DrawCentredText(Item.Detail, FVector2D(TileCentre.X, TileCentre.Y + 17.f * MenuScale), InFont, 0.5f * MenuScale, MenuDetailColor);
		}
		else
		{
			DrawCentredText(Item.Label, FVector2D(TileCentre.X, TileCentre.Y - 16.f * MenuScale), InFont, 1.15f * MenuScale, MenuTextColor);
			DrawCentredText(Item.Detail, FVector2D(TileCentre.X, TileCentre.Y + 26.f * MenuScale), InFont, 0.55f * MenuScale, MenuDetailColor);
		}
		if (Item.bCurrent && !Item.Badge.IsEmpty())
		{
			DrawCentredText(Item.Badge,
				FVector2D(TileCentre.X, Bottom - (bSlimWithBadge ? 10.f : 12.f) * MenuScale), InFont, 0.45f * MenuScale, MenuOutlineColor);
		}
	}
}
