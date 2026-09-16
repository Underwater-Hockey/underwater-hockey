#include "SnorkelerHUD.h"
#include "PoolSnorkeler.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerCameraRig.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerLocalization.h"
#include "SnorkelerPlayerController.h"
#include "SnorkelerPlayerProfile.h"
#include "SnorkelerVenue.h"
#include "UwhDeckRefereeStation.h"
#include "BreathComponent.h"
#include "UwhTypes.h"

#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineFontServices.h"
#include "Fonts/FontMeasure.h"
#include "GameFramework/PlayerController.h"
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

	/** The colour with its alpha multiplied by Opacity. */
	FLinearColor SnorkelerHudFade(FLinearColor InColor, float Opacity)
	{
		InColor.A *= FMath::Clamp(Opacity, 0.f, 1.f);
		return InColor;
	}

	/** A Roboto line is this many sizes tall (ascender + descender). */
	constexpr float SnorkelerHudLineHeight = 1.17f;

	const TCHAR* SnorkelerHudSetupLabel(EUwhGameSetup Setup)
	{
		switch (Setup)
		{
		case EUwhGameSetup::FreeSwim:    return SnkText(ESnorkelerText::SetupFreeSwim);
		case EUwhGameSetup::OneVOne:     return SnkText(ESnorkelerText::SetupOneVOne);
		case EUwhGameSetup::ThreeVThree: return SnkText(ESnorkelerText::SetupThreeVThree);
		case EUwhGameSetup::SixVSix:     return SnkText(ESnorkelerText::SetupSixVSix);
		case EUwhGameSetup::CameraRig:   return SnkText(ESnorkelerText::SetupCameraRig);
		default:                         return TEXT("");
		}
	}
}

ASnorkelerHUD::ASnorkelerHUD()
{
	PrimaryActorTick.bCanEverTick = false;
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
void ASnorkelerHUD::DrawHUD()
{
	Super::DrawHUD();

	if (!Canvas) { return; }
	UWorld* World = GetWorld();
	if (!World) { return; }
	ASnorkelerGameMode* GM = Cast<ASnorkelerGameMode>(UGameplayStatics::GetGameMode(World));
	if (!GM) { return; }

	ResolveUiFont();
	if (!UiFont && !(GEngine && GEngine->GetLargeFont())) { return; }
	UpdateFrameMetrics();

	// The menu covers everything else: the pause menu carries its own score line.
	const ASnorkelerPlayerController* SnorkelerPC = Cast<ASnorkelerPlayerController>(PlayerOwner);
	if (SnorkelerPC && SnorkelerPC->GetMenuState().bOpen)
	{
		DrawSetupMenu(SnorkelerPC->GetMenuState());
		return;
	}

	const FSnorkelerTouchState* TouchState = (SnorkelerPC && SnorkelerPC->GetTouchState().bEnabled) ? &SnorkelerPC->GetTouchState() : nullptr;
	const ASnorkelerCharacter* Swimmer = PlayerOwner ? Cast<ASnorkelerCharacter>(PlayerOwner->GetPawn()) : nullptr;
	const ASnorkelerCameraRigPawn* Rig = PlayerOwner ? Cast<ASnorkelerCameraRigPawn>(PlayerOwner->GetPawn()) : nullptr;

	DrawScorePlate(*GM);
	if (Rig)
	{
		// CAMERA RIG (docs/camera_rig.md): the operator's readouts instead of the swimmer's (no AIR, no
		// FLICK, no bench prompt: none of them mean anything to a camera). The touch overlay and the
		// banners still draw below.
		DrawCameraRigHud(Rig->GetStatus(), TouchState);
	}
	else if (Swimmer)
	{
		DrawBreathGauge(Swimmer->GetBreath(), TouchState);
		if (Swimmer->IsFlickPrimed())
		{
			DrawFlickPill(Swimmer->GetFlickPower());
		}
		DrawSubPrompt(*GM, TouchState);
	}
	// On top of the readouts and under the banners. The controller owns the layout and the finger
	// tracking; this only paints what it reports.
	if (TouchState)
	{
		DrawTouchControls(*TouchState);
	}
	DrawBanners(*GM, *World);
}

void ASnorkelerHUD::UpdateFrameMetrics()
{
	// UGameViewportClient draws every HUD inside UCanvas::ApplySafeZoneTransform. On an iPhone that
	// canvas is already shrunk to the safe region with its origin moved in by the left / top insets
	// (124 px in X on a 2x iPhone 16 Pro in landscape). The controller's button centres, menu tiles and
	// finger positions are in full-viewport pixels - the space touches arrive in - so they are converted
	// with this origin, and the insets below are re-expressed from the canvas edges rather than applied
	// a second time on top of the engine's.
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

	PointScale = ASnorkelerPlayerController::GetPointScale(FullX, FullY);
	const FSnorkelerSafeArea Safe = ASnorkelerPlayerController::GetUiSafeArea(FullX, FullY);
	const float CanvasLeft = static_cast<float>(CanvasOrigin.X);
	const float CanvasTop = static_cast<float>(CanvasOrigin.Y);
	SafeAreaLeft = FMath::Max(0.f, Safe.Left - CanvasLeft);
	SafeAreaTop = FMath::Max(0.f, Safe.Top - CanvasTop);
	SafeAreaRight = FMath::Max(0.f, Safe.Right - (static_cast<float>(FullX) - CanvasLeft - Canvas->ClipX));
	SafeAreaBottom = FMath::Max(0.f, Safe.Bottom - (static_cast<float>(FullY) - CanvasTop - Canvas->ClipY));
}

// ---------------------------------------------------------------------------
// Score, breath, flick, banners
// ---------------------------------------------------------------------------
void ASnorkelerHUD::DrawScorePlate(const ASnorkelerGameMode& GM)
{
	const bool bPlayerIsWhite = (GM.PlayerTeam == EUwhTeam::White);
	const FString WhiteWord(SnkText(ESnorkelerText::TeamWhite));
	const FString BlackWord(SnkText(ESnorkelerText::TeamBlack));
	const FString ScoreWords = FString::Printf(TEXT("%d : %d"), GM.ScoreWhite, GM.ScoreBlack);

	const float NamePt = 14.f;
	const float ScorePt = 22.f;
	const float PipRadius = Pt(5.5f);
	const float Spacing = Pt(9.f);
	const float WhiteW = static_cast<float>(MeasureUiText(WhiteWord, NamePt, true).X);
	const float BlackW = static_cast<float>(MeasureUiText(BlackWord, NamePt, true).X);
	const float ScoreW = static_cast<float>(MeasureUiText(ScoreWords, ScorePt, true).X);

	// pip, WHITE, score, BLACK, pip: 4 pip radii, 5 spacings (the two round the score are 1.5x).
	const float PlateW = PipRadius * 4.f + Spacing * 5.f + WhiteW + ScoreW + BlackW + Pt(32.f);
	const float PlateH = Pt(44.f);
	const float PlateLeft = Canvas->ClipX * 0.5f - PlateW * 0.5f;
	const float PlateTop = SafeAreaTop;
	DrawPlate(PlateLeft, PlateTop, PlateW, PlateH, Pt(10.f), UiPlateColor);

	const float MidY = PlateTop + PlateH * 0.5f;
	float CursorX = PlateLeft + Pt(16.f);
	DrawTeamPip(FVector2D(CursorX + PipRadius, MidY), PipRadius, true, bPlayerIsWhite);
	CursorX += PipRadius * 2.f + Spacing;
	DrawUiText(WhiteWord, CursorX, MidY, NamePt, true, bPlayerIsWhite ? UiAccentColor : UiTextColor, 0.f, 0.5f);
	CursorX += WhiteW + Spacing * 1.5f;
	DrawUiText(ScoreWords, CursorX, MidY, ScorePt, true, UiTextColor, 0.f, 0.5f);
	CursorX += ScoreW + Spacing * 1.5f;
	DrawUiText(BlackWord, CursorX, MidY, NamePt, true, bPlayerIsWhite ? UiTextColor : UiAccentColor, 0.f, 0.5f);
	CursorX += BlackW + Spacing;
	DrawTeamPip(FVector2D(CursorX + PipRadius, MidY), PipRadius, false, !bPlayerIsWhite);

	// The game being played, as a caption under the plate, plus the game speed whenever it is not normal
	// ("3 v 3   SLOW MOTION x0.50"), so a slowed match never looks like a stutter.
	const float GameSpeed = USnorkelerPlayerProfile::GetGameSpeed();
	const bool bOffSpeed = !FMath::IsNearlyEqual(GameSpeed, 1.f, 0.001f);
	if (GM.HasChosenSetup() || bOffSpeed)
	{
		FString Caption = GM.HasChosenSetup() ? FString(SnorkelerHudSetupLabel(GM.GetSetup())) : FString();
		if (bOffSpeed)
		{
			Caption += FString::Printf(TEXT("%s%s x%.2f"), Caption.IsEmpty() ? TEXT("") : TEXT("   "),
				USnorkelerPlayerProfile::GetGameSpeedCaption(GameSpeed), GameSpeed);
		}
		DrawUiText(Caption, Canvas->ClipX * 0.5f, PlateTop + PlateH + Pt(10.f), 11.f, true,
			SnorkelerHudFade(UiTextColor, 0.9f), 0.5f, 0.5f, true);
	}

	// The chief referee's signal while it sounds (docs/signals.md): which rig it came from and whether
	// it starts or stops play, pulsing on every blast / strike. Not optional: a player with the sound
	// off would otherwise miss the one cue the whole restart turns on.
	if (const AUwhDeckRefereeStation* Station = GM.GetSignalStation())
	{
		FString SignalText;
		float SignalPulse = 0.f;
		if (Station->GetCaption(SignalText, SignalPulse))
		{
			DrawUiText(SignalText, Canvas->ClipX * 0.5f, PlateTop + PlateH + Pt(26.f), 12.f, true,
				SnorkelerHudFade(UiAccentColor, FMath::Lerp(0.55f, 1.f, FMath::Clamp(SignalPulse, 0.f, 1.f))),
				0.5f, 0.5f, true);
		}
	}
}

// The AIR gauge: a plate beside the MENU button (top-left, where no thumb rests), "AIR", a bar running
// light cyan -> amber -> red as the lungs empty and pulsing once IsLow(), then the seconds left (or
// "surface"). A centred SURFACE! once the swimmer is out of air. Everything is read through the
// component's BlueprintPure getters, so it works for whatever pawn the player is possessing.
void ASnorkelerHUD::DrawBreathGauge(const UBreathComponent* BreathComp, const FSnorkelerTouchState* TouchState)
{
	if (!BreathComp) { return; }

	const float Fraction = FMath::Clamp(BreathComp->GetBreathFraction(), 0.f, 1.f);
	const bool bUnder = BreathComp->IsSnorkelSubmerged();

	float PulseAlpha = 1.f;
	if (const UWorld* World = GetWorld())
	{
		const float Now = static_cast<float>(World->GetTimeSeconds());
		const float Wave = FMath::Sin(2.f * UE_PI * FMath::Max(0.f, BreathPulseHz) * Now) * 0.5f + 0.5f;
		PulseAlpha = FMath::Lerp(FMath::Clamp(BreathPulseMinAlpha, 0.f, 1.f), 1.f, Wave);
	}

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

	// Beside MENU when the touch overlay is up; otherwise in the same corner on its own.
	const float GaugeW = Pt(FMath::Max(120.f, BreathGaugeWidth));
	const float GaugeH = Pt(36.f);
	float GaugeLeft = SafeAreaLeft;
	float GaugeMidY = SafeAreaTop + Pt(24.f);
	if (TouchState && TouchState->Buttons.IsValidIndex(static_cast<int32>(ESnorkelerTouchButton::Menu)))
	{
		const FSnorkelerTouchButtonState& MenuButton = TouchState->Buttons[static_cast<int32>(ESnorkelerTouchButton::Menu)];
		if (MenuButton.Radius > 0.f)
		{
			GaugeLeft = static_cast<float>(MenuButton.Centre.X - CanvasOrigin.X) + MenuButton.Radius + Pt(10.f);
			GaugeMidY = static_cast<float>(MenuButton.Centre.Y - CanvasOrigin.Y);
		}
	}
	const float GaugeTop = GaugeMidY - GaugeH * 0.5f;
	DrawPlate(GaugeLeft, GaugeTop, GaugeW, GaugeH, Pt(10.f), UiPlateColor);
	if (BreathComp->IsOutOfBreath())
	{
		DrawPlateOutline(GaugeLeft, GaugeTop, GaugeW, GaugeH, Pt(10.f), Pt(1.5f), SnorkelerHudFade(BreathLowColor, PulseAlpha));
	}

	const FString AirWord(SnkText(ESnorkelerText::HudAir));
	float CursorX = GaugeLeft + Pt(12.f);
	CursorX += static_cast<float>(DrawUiText(AirWord, CursorX, GaugeMidY, 11.f, true, UiSecondaryTextColor, 0.f, 0.5f).X) + Pt(9.f);

	// The readout gets a fixed slot so the bar does not change length as the digits do.
	const float Seconds = FMath::Clamp(BreathComp->GetSecondsRemaining(), 0.f, 99.f);
	const FString SurfaceWord(SnkText(ESnorkelerText::HudSurfaceReadout));
	const FString Readout = bUnder
		? (Seconds < 9.95f ? FString::Printf(TEXT("%.1f s"), Seconds) : FString::Printf(TEXT("%.0f s"), Seconds))
		: SurfaceWord;
	const float ReadoutSlot = FMath::Max(static_cast<float>(MeasureUiText(TEXT("88 s"), 15.f, true).X),
		static_cast<float>(MeasureUiText(SurfaceWord, 13.f, true).X));
	const float ReadoutRight = GaugeLeft + GaugeW - Pt(12.f);
	const float TrackRight = ReadoutRight - ReadoutSlot - Pt(9.f);
	const float TrackW = FMath::Max(Pt(10.f), TrackRight - CursorX);
	const float TrackH = Pt(10.f);
	DrawPlate(CursorX, GaugeMidY - TrackH * 0.5f, TrackW, TrackH, TrackH * 0.5f, BreathTrackColor);
	if (Fraction > 0.f)
	{
		const float FillW = TrackW * Fraction;
		DrawPlate(CursorX, GaugeMidY - TrackH * 0.5f, FillW, TrackH, FMath::Min(TrackH * 0.5f, FillW * 0.5f), FillColor);
	}
	DrawUiText(Readout, ReadoutRight, GaugeMidY, bUnder ? 15.f : 13.f, true, bUnder ? UiTextColor : UiSecondaryTextColor, 1.f, 0.5f);

	// The SUB BOOST bar hangs under the AIR plate while it matters.
	if (BreathComp->IsSubBoostCharging() || BreathComp->HasSubBoost())
	{
		DrawSubBoostGauge(BreathComp, GaugeLeft, GaugeTop + GaugeH + Pt(6.f), GaugeW);
	}

	// SURFACE!: the lungs are empty and BreathComponent is already pushing the swimmer up.
	if (BreathComp->IsOutOfBreath())
	{
		DrawUiText(SnkText(ESnorkelerText::HudSurfaceWarning), Canvas->ClipX * 0.5f, Canvas->ClipY * FMath::Clamp(BreathWarnScreenY, 0.f, 1.f), 30.f, true,
			SnorkelerHudFade(BreathLowColor, PulseAlpha), 0.5f, 0.5f, true);
	}
}

// SUB BOOST (docs/substitutions.md): the extra air a substitution's rest gives. While the swimmer rests in
// the box the bar fills and reads its percentage; out of it, "+15%" says the speed bonus is on until the
// bar is spent.
void ASnorkelerHUD::DrawSubBoostGauge(const UBreathComponent* BreathComp, float GaugeLeft, float GaugeTop, float GaugeW)
{
	if (!BreathComp) { return; }
	const float Fraction = FMath::Clamp(BreathComp->GetSubBoostFraction(), 0.f, 1.f);
	const bool bCharging = BreathComp->IsSubBoostCharging();

	const float GaugeH = Pt(30.f);
	const float MidY = GaugeTop + GaugeH * 0.5f;
	DrawPlate(GaugeLeft, GaugeTop, GaugeW, GaugeH, Pt(10.f), UiPlateColor);
	if (bCharging && Fraction >= 1.f)
	{
		DrawPlateOutline(GaugeLeft, GaugeTop, GaugeW, GaugeH, Pt(10.f), Pt(1.5f), SubBoostColor);
	}

	float CursorX = GaugeLeft + Pt(12.f);
	const FString BoostWord = FitUiText(SnkText(ESnorkelerText::HudBoost), 11.f, true, GaugeW * 0.35f);
	CursorX += static_cast<float>(DrawUiText(BoostWord, CursorX, MidY, 11.f, true, UiSecondaryTextColor, 0.f, 0.5f).X) + Pt(9.f);

	const FString Readout = bCharging
		? FString::Printf(TEXT("%d%%"), FMath::FloorToInt(Fraction * 100.f))
		: FString::Printf(TEXT("+%d%%"), FMath::RoundToInt((FMath::Max(1.f, BreathComp->SubBoostSpeedMultiplier) - 1.f) * 100.f));
	const float ReadoutSlot = static_cast<float>(MeasureUiText(TEXT("100%"), 13.f, true).X);
	const float ReadoutRight = GaugeLeft + GaugeW - Pt(12.f);
	const float TrackW = FMath::Max(Pt(10.f), ReadoutRight - ReadoutSlot - Pt(9.f) - CursorX);
	const float TrackH = Pt(8.f);
	DrawPlate(CursorX, MidY - TrackH * 0.5f, TrackW, TrackH, TrackH * 0.5f, BreathTrackColor);
	if (Fraction > 0.f)
	{
		const float FillW = TrackW * Fraction;
		DrawPlate(CursorX, MidY - TrackH * 0.5f, FillW, TrackH, FMath::Min(TrackH * 0.5f, FillW * 0.5f), SubBoostColor);
	}
	DrawUiText(Readout, ReadoutRight, MidY, 13.f, true, bCharging ? UiTextColor : SubBoostColor, 1.f, 0.5f);
}

// The human's side of a substitution, at the bottom centre between the thumbs.
void ASnorkelerHUD::DrawSubPrompt(const ASnorkelerGameMode& GM, const FSnorkelerTouchState* TouchState)
{
	const EUwhBenchState State = GM.GetHumanBenchState();
	if (State == EUwhBenchState::None) { return; }

	FString Headline;
	FString Detail;
	FLinearColor HeadlineColor = UiAccentColor;
	switch (State)
	{
	case EUwhBenchState::SubbedOff:
		Headline = SnkText(ESnorkelerText::HudSubbedOff);
		Detail = SnkText(ESnorkelerText::HudSubbedOffDetail);
		break;
	case EUwhBenchState::SubCalled:
	{
		Headline = SnkText(ESnorkelerText::HudSubCalled);
		HeadlineColor = UiTextColor;
		const ASnorkelerCharacter* const StandIn = GM.GetHumanStandIn();
		if (StandIn)
		{
			const FBox Box = GM.GetSubBox(GM.PlayerTeam);
			const FVector Loc = StandIn->GetActorLocation();
			const double DX = FMath::Max3(Box.Min.X - Loc.X, 0.0, Loc.X - Box.Max.X);
			const double DY = FMath::Max3(Box.Min.Y - Loc.Y, 0.0, Loc.Y - Box.Max.Y);
			const float Metres = static_cast<float>(FMath::Sqrt(DX * DX + DY * DY)) / 100.f;
			Detail = USnorkelerLocalization::Format(ESnorkelerText::HudSubCalledDetail,
				{ FString::Printf(TEXT("%.0f"), FMath::Max(0.f, Metres)) });
		}
		else
		{
			Detail = SnkText(ESnorkelerText::HudSubOnTheWay);
		}
		break;
	}
	case EUwhBenchState::FreeToRejoin:
	default:
		Headline = SnkText(ESnorkelerText::HudYoureUp);
		HeadlineColor = PlayBannerColor;
		Detail = SnkText(ESnorkelerText::HudYoureUpDetail);
		break;
	}

	const float HeadPt = 15.f;
	const float DetailPt = 12.f;
	const float PlateW = FMath::Min(Canvas->ClipX - SafeAreaLeft - SafeAreaRight,
		FMath::Max(Pt(220.f), static_cast<float>(FMath::Max(MeasureUiText(Headline, HeadPt, true).X, MeasureUiText(Detail, DetailPt, false).X)) + Pt(32.f)));
	const float PlateH = Pt(50.f);
	const float PlateLeft = Canvas->ClipX * 0.5f - PlateW * 0.5f;
	const float PlateTop = Canvas->ClipY - SafeAreaBottom - Pt(SubPromptBottomPoints) - PlateH;
	DrawPlate(PlateLeft, PlateTop, PlateW, PlateH, Pt(10.f), UiPlateColor);
	DrawUiText(FitUiText(Headline, HeadPt, true, PlateW - Pt(24.f)), Canvas->ClipX * 0.5f, PlateTop + Pt(16.f), HeadPt, true, HeadlineColor, 0.5f, 0.5f);
	DrawUiText(FitUiText(Detail, DetailPt, false, PlateW - Pt(24.f)), Canvas->ClipX * 0.5f, PlateTop + Pt(35.f), DetailPt, false,
		UiSecondaryTextColor, 0.5f, 0.5f);
}

// The local swimmer has held the stick button past the tap window: letting go flicks instead of bumps,
// and the bar says how hard.
void ASnorkelerHUD::DrawFlickPill(float Power)
{
	const float PillW = Pt(110.f);
	const float PillH = Pt(26.f);
	const float PillLeft = Canvas->ClipX * 0.5f - PillW * 0.5f;
	const float PillTop = Canvas->ClipY * 0.5f + Pt(FlickDropPoints);
	const float MidY = PillTop + PillH * 0.5f;
	DrawPlate(PillLeft, PillTop, PillW, PillH, PillH * 0.5f, UiPlateColor);

	const FString FlickWord = FitUiText(SnkText(ESnorkelerText::HudFlick), 11.f, true, PillW * 0.6f);
	const float WordW = static_cast<float>(DrawUiText(FlickWord, PillLeft + Pt(10.f), MidY, 11.f, true, FlickPrimedColor, 0.f, 0.5f).X);
	const float BarLeft = PillLeft + Pt(10.f) + WordW + Pt(7.f);
	const float BarW = FMath::Max(Pt(6.f), PillLeft + PillW - Pt(10.f) - BarLeft);
	const float BarH = Pt(6.f);
	DrawPlate(BarLeft, MidY - BarH * 0.5f, BarW, BarH, BarH * 0.5f, BreathTrackColor);
	const float FillW = BarW * FMath::Clamp(Power, 0.f, 1.f);
	if (FillW > 0.f)
	{
		DrawPlate(BarLeft, MidY - BarH * 0.5f, FillW, BarH, FMath::Min(BarH * 0.5f, FillW * 0.5f), FlickPrimedColor);
	}
}

// Restart banners (docs/referees.md): GOAL while the referee signals and returns the puck, READY, then a
// PLAY! that fades after the buzzer.
void ASnorkelerHUD::DrawBanners(const ASnorkelerGameMode& GM, const UWorld& World)
{
	// LastGoalText is the scoring team's UwhTeamName ("WHITE" / "BLACK"), the untranslated token the logs and
	// the sims read; the banner names the team in the player's language.
	FString ScorerLine;
	if (!GM.LastGoalText.IsEmpty())
	{
		ScorerLine = SnkText(GM.LastGoalText.Equals(UwhTeamName(EUwhTeam::Black), ESearchCase::IgnoreCase)
			? ESnorkelerText::BlackScores : ESnorkelerText::WhiteScores);
	}
	const FString GoalWord(SnkText(ESnorkelerText::HudGoal));

	const EUwhMatchPhase Phase = GM.GetMatchPhase();
	if (Phase == EUwhMatchPhase::GoalSignal || Phase == EUwhMatchPhase::PuckReturn)
	{
		// Held solid for the whole of the referee's signal and the puck's return.
		if (!GM.LastGoalText.IsEmpty())
		{
			DrawBannerPlate(ScorerLine, GoalWord, GoalBannerColor, SnkText(ESnorkelerText::HudGoalDetail), 1.f);
		}
		return;
	}
	if (Phase == EUwhMatchPhase::Ready)
	{
		DrawBannerPlate(FString(), SnkText(ESnorkelerText::HudReady), ReadyBannerColor, SnkText(ESnorkelerText::HudReadyDetail), 1.f);
		return;
	}

	// Playing: PLAY! fading out after the buzzer, else the GOAL fade of a goal without restart phases
	// (free swim). The timestamps are floats and GetTimeSeconds() a double, so on the frame itself Since
	// comes out at about -2e-5 and a "< 0" guard would swallow the first frame; the guard only exists to
	// catch a genuinely stale / never-set timestamp, so it gets a small tolerance.
	if (PlayFlashSeconds > 0.f)
	{
		const float SinceBuzzer = static_cast<float>(World.GetTimeSeconds() - GM.LastBuzzerTime);
		if (SinceBuzzer >= -0.05f && SinceBuzzer < PlayFlashSeconds)
		{
			DrawBannerPlate(FString(), SnkText(ESnorkelerText::HudPlay), PlayBannerColor, FString(), 1.f - FMath::Max(SinceBuzzer, 0.f) / PlayFlashSeconds);
			return;
		}
	}
	if (GM.LastGoalText.IsEmpty() || GoalFlashSeconds <= 0.f) { return; }
	const float SinceGoal = static_cast<float>(World.GetTimeSeconds() - GM.LastGoalTime);
	if (SinceGoal < -0.05f || SinceGoal >= GoalFlashSeconds) { return; }
	DrawBannerPlate(ScorerLine, GoalWord, GoalBannerColor, FString(), 1.f - FMath::Max(SinceGoal, 0.f) / GoalFlashSeconds);
}

void ASnorkelerHUD::DrawBannerPlate(const FString& Eyebrow, const FString& Headline, const FLinearColor& HeadlineColor, const FString& Detail, float Opacity)
{
	const float Fade = FMath::Clamp(Opacity, 0.f, 1.f);
	if (Fade <= 0.f) { return; }

	const float EyebrowPt = 11.f;
	const float HeadlinePt = 46.f;
	const float DetailPt = 13.f;
	const float LineGap = Pt(4.f);
	const float PlatePad = Pt(18.f);
	const FVector2D HeadlineSize = MeasureUiText(Headline, HeadlinePt, true);
	const FVector2D EyebrowSize = Eyebrow.IsEmpty() ? FVector2D::ZeroVector : MeasureUiText(Eyebrow, EyebrowPt, true);
	const FVector2D DetailSize = Detail.IsEmpty() ? FVector2D::ZeroVector : MeasureUiText(Detail, DetailPt, false);

	// At least 310 pt, never wider than the safe area.
	const float WidestLine = static_cast<float>(FMath::Max3(HeadlineSize.X, EyebrowSize.X, DetailSize.X));
	const float SafeWidth = Canvas->ClipX - SafeAreaLeft - SafeAreaRight;
	const float PlateW = FMath::Min(SafeWidth, FMath::Max(Pt(310.f), WidestLine + Pt(48.f)));
	float PlateH = PlatePad * 2.f + static_cast<float>(HeadlineSize.Y);
	if (!Eyebrow.IsEmpty()) { PlateH += static_cast<float>(EyebrowSize.Y) + LineGap; }
	if (!Detail.IsEmpty()) { PlateH += static_cast<float>(DetailSize.Y) + LineGap; }

	const float CentreX = Canvas->ClipX * 0.5f;
	const float PlateTop = Canvas->ClipY * 0.4f - PlateH * 0.5f;
	FLinearColor PlateTint = UiPlateColor;
	PlateTint.A = FMath::Min(1.f, UiPlateColor.A * 1.2f) * Fade;
	DrawPlate(CentreX - PlateW * 0.5f, PlateTop, PlateW, PlateH, Pt(12.f), PlateTint);

	float CursorY = PlateTop + PlatePad;
	if (!Eyebrow.IsEmpty())
	{
		DrawUiText(Eyebrow, CentreX, CursorY, EyebrowPt, true, SnorkelerHudFade(UiSecondaryTextColor, Fade), 0.5f, 0.f);
		CursorY += static_cast<float>(EyebrowSize.Y) + LineGap;
	}
	DrawUiText(Headline, CentreX, CursorY, HeadlinePt, true, SnorkelerHudFade(HeadlineColor, Fade), 0.5f, 0.f);
	CursorY += static_cast<float>(HeadlineSize.Y) + LineGap;
	if (!Detail.IsEmpty())
	{
		DrawUiText(FitUiText(Detail, DetailPt, false, PlateW - Pt(24.f)), CentreX, CursorY, DetailPt, false,
			SnorkelerHudFade(UiTextColor, 0.88f * Fade), 0.5f, 0.f);
	}
}

// ---------------------------------------------------------------------------
// Touch overlay
// ---------------------------------------------------------------------------
// The floating move stick on the left (ring where the thumb landed, thumb disc where it is now, a SPRINT
// ring once it is out at the rim), the STICK / DIVE / RISE thumb cluster bottom-right and VIEW / MENU in
// the top corners. The STICK button carries a filling arc that closes at FlickHoldTime and a green ring
// while a press would steal the puck.
//
// Nothing here decides anything: every position, radius and pressed flag comes from
// ASnorkelerPlayerController::GetTouchState(), which is also what the fingers are hit-tested against.
// ---------------------------------------------------------------------------
// Camera rig
// ---------------------------------------------------------------------------
// The operator's plate at the bottom centre (docs/camera_rig.md). Everything is drawn in the OPERATOR'S
// frame: the camera hangs on the south wall looking north, so +X (east, the Black goal) is on the LEFT
// of the strip and the west wall (the White goal) on the RIGHT, exactly as the operator sees the pool.
// Pan 0 is drawn straight up the strip; a positive pan (right in the picture) turns the wedge clockwise,
// toward the west end. The strip is one-dimensional on purpose: a top-down map at the strip's scale
// would be 150 pt tall, and the belt only has the one axis anyway.
void ASnorkelerHUD::DrawCameraRigHud(const FSnorkelerRigStatus& Status, const FSnorkelerTouchState* TouchState)
{
	const float Inset = Pt(16.f);
	const float SafeW = Canvas->ClipX - SafeAreaLeft - SafeAreaRight;
	const float PlateW = FMath::Clamp(Pt(RigStripWidth), FMath::Min(Pt(200.f), SafeW), FMath::Max(Pt(200.f), SafeW - Pt(24.f)));
	const float PlateH = Pt(104.f);
	const float PlateLeft = Canvas->ClipX * 0.5f - PlateW * 0.5f;
	const float PlateTop = Canvas->ClipY - SafeAreaBottom - Pt(10.f) - PlateH;
	const float PlateRight = PlateLeft + PlateW;
	DrawPlate(PlateLeft, PlateTop, PlateW, PlateH, Pt(10.f), UiPlateColor);

	// --- readouts along the top: BELT (metres from the west wall, the sport's way of placing things),
	// PAN and TILT (signed whole degrees), ZOOM. Four equal slots; a translated label that does not fit
	// beside its value is ellipsised rather than pushed into the next slot.
	struct FRigReadout { const TCHAR* Label; FString Value; };
	const FRigReadout Readouts[] =
	{
		{ SnkText(ESnorkelerText::HudRigBelt), FString::Printf(TEXT("%.1f m"), Status.BeltX / 100.f) },
		{ SnkText(ESnorkelerText::HudRigPan),  FString::Printf(TEXT("%+d\u00B0"), FMath::RoundToInt(Status.PanDegrees)) },
		{ SnkText(ESnorkelerText::HudRigTilt), FString::Printf(TEXT("%+d\u00B0"), FMath::RoundToInt(Status.TiltDegrees)) },
		{ SnkText(ESnorkelerText::HudRigZoom), FString::Printf(TEXT("%.1fx"), Status.Zoom) },
	};
	const float RowY = PlateTop + Pt(15.f);
	const float SlotW = (PlateW - Inset * 2.f) / static_cast<float>(UE_ARRAY_COUNT(Readouts));
	for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(Readouts)); ++Index)
	{
		const float SlotLeft = PlateLeft + Inset + SlotW * Index;
		const float ValueW = static_cast<float>(MeasureUiText(Readouts[Index].Value, 13.f, true).X);
		const float LabelRoom = FMath::Max(Pt(12.f), SlotW - ValueW - Pt(12.f));
		const FString Label = FitUiText(Readouts[Index].Label, 11.f, true, LabelRoom);
		const float LabelW = static_cast<float>(DrawUiText(Label, SlotLeft, RowY, 11.f, true, UiSecondaryTextColor, 0.f, 0.5f).X);
		DrawUiText(Readouts[Index].Value, SlotLeft + LabelW + Pt(5.f), RowY, 13.f, true, UiTextColor, 0.f, 0.5f);
	}

	// --- the position strip: the pool as a bar, the court as the lighter span inside it, a goal pip at
	// each goal line (white defends the west end, on the right), the carriage where the belt has it.
	const float GaugeCentreX = PlateRight - Inset - Pt(6.f);
	const float BandLeft = PlateLeft + Inset;
	const float BandRight = GaugeCentreX - Pt(28.f);
	const float BandW = FMath::Max(Pt(40.f), BandRight - BandLeft);
	const float BandH = Pt(8.f);
	const float BandTop = PlateTop + Pt(62.f);
	const float BandMid = BandTop + BandH * 0.5f;
	const float PoolLength = FMath::Max(1.f, Status.PoolLengthX);
	auto StripX = [&](float WorldX)
	{
		return BandRight - FMath::Clamp(WorldX / PoolLength, 0.f, 1.f) * BandW;
	};
	DrawPlate(BandLeft, BandTop, BandW, BandH, BandH * 0.5f, SnorkelerHudFade(UiSecondaryTextColor, 0.35f));
	const float CourtLeft = StripX(Status.CourtMaxX);
	const float CourtRight = StripX(Status.CourtMinX);
	if (CourtRight - CourtLeft > 1.f)
	{
		DrawPlate(CourtLeft, BandTop, CourtRight - CourtLeft, BandH, Pt(2.f), SnorkelerHudFade(UiTextColor, 0.5f));
	}
	DrawTeamPip(FVector2D(CourtRight, BandMid), Pt(4.f), true, false);
	DrawTeamPip(FVector2D(CourtLeft, BandMid), Pt(4.f), false, false);

	// The wedge: apex on the carriage, opening = the horizontal field of view, centre line = the vector the
	// lens points along. Screen angles: 0 is screen-right and they grow clockwise, so straight up is -90
	// and the pan adds to it (see the note above). Its length is what fits between the band and the
	// readouts, which a pan of 120 deg still keeps inside the plate.
	const FVector2D Carriage(StripX(Status.BeltX), BandMid);
	const float WedgeLength = Pt(34.f);
	const float AimAngle = -90.f + Status.PanDegrees;
	const float HalfFov = FMath::Clamp(Status.FieldOfView * 0.5f, 2.f, 90.f);
	DrawWedge(Carriage, WedgeLength, AimAngle - HalfFov, AimAngle + HalfFov, RigWedgeColor);
	const FVector2D AimTip = Carriage + FVector2D(FMath::Cos(FMath::DegreesToRadians(AimAngle)), FMath::Sin(FMath::DegreesToRadians(AimAngle))) * WedgeLength;
	DrawThickLine(Carriage, AimTip, Pt(1.5f), RigAimColor);
	DrawDisc(Carriage, Pt(4.5f), UiTextColor);
	DrawRing(Carriage, Pt(6.5f), Pt(1.5f), RigAimColor);
	if (Status.bPuckTracked)
	{
		DrawDisc(FVector2D(StripX(static_cast<float>(Status.PuckLocation.X)), BandMid), Pt(3.5f), UiAccentColor);
	}

	// --- the tilt gauge: a side view with the camera on the right looking left into the pool, an arc over
	// the tilt range, the horizon as a faint line and the needle at the current tilt (up = positive).
	// "Left and up by t" is screen angle 180 + t.
	const FVector2D GaugeCentre(GaugeCentreX, BandMid);
	DrawArcBetween(GaugeCentre, Pt(15.f), Pt(1.5f), 180.f + Status.TiltMinDegrees, 180.f + Status.TiltMaxDegrees, SnorkelerHudFade(UiSecondaryTextColor, 0.6f));
	DrawThickLine(GaugeCentre, GaugeCentre + FVector2D(-Pt(13.f), 0.0), Pt(1.f), SnorkelerHudFade(UiSecondaryTextColor, 0.5f));
	const float TiltAngle = FMath::DegreesToRadians(180.f + FMath::Clamp(Status.TiltDegrees, Status.TiltMinDegrees, Status.TiltMaxDegrees));
	DrawThickLine(GaugeCentre, GaugeCentre + FVector2D(FMath::Cos(TiltAngle), FMath::Sin(TiltAngle)) * Pt(17.f), Pt(2.f), RigAimColor);
	DrawDisc(GaugeCentre, Pt(2.5f), UiTextColor);

	// --- the mode word, bottom-left under the strip: AUTO TRACKING in the accent (the rig is driving
	// itself), MANUAL in the secondary tint.
	const FString ModeWord(SnkText(Status.bAutoTracking ? ESnorkelerText::HudRigAutoOn : ESnorkelerText::HudRigManual));
	DrawUiText(FitUiText(ModeWord, 11.f, true, PlateW - Inset * 2.f), PlateLeft + Inset, PlateTop + PlateH - Pt(12.f), 11.f, true,
		Status.bAutoTracking ? UiAccentColor : UiSecondaryTextColor, 0.f, 0.5f);

	// --- desktop: the key hints above the plate, only when there is no touch overlay to explain itself.
	if (!TouchState)
	{
		const FString Hints = FitUiText(SnkText(ESnorkelerText::HudRigKeyHints), 11.f, false, SafeW - Pt(16.f));
		DrawUiText(Hints, Canvas->ClipX * 0.5f, PlateTop - Pt(8.f), 11.f, false, SnorkelerHudFade(UiTextColor, 0.8f), 0.5f, 1.f, true);
	}
}

void ASnorkelerHUD::DrawTouchControls(const FSnorkelerTouchState& State)
{
	// --- the floating move stick. Drawn only while a thumb is down: an empty ring sitting in the
	// corner of the screen would be a lie, since the stick appears wherever the thumb lands.
	if (State.bStickActive && State.StickRadius > 0.f)
	{
		const FVector2D StickAnchorLocal = State.StickAnchor - CanvasOrigin;
		const FVector2D StickThumbLocal = State.StickThumb - CanvasOrigin;
		DrawRing(StickAnchorLocal, State.StickRadius, Pt(2.f), TouchOutlineColor);

		const bool bDeflected = !State.StickValue.IsNearlyZero() && !State.bAutoPilot;
		DrawDisc(StickThumbLocal, State.StickRadius * 0.45f,
			bDeflected ? SnorkelerHudFade(TouchActiveColor, 0.7f) : SnorkelerHudFade(UiTextColor, 0.3f));

		// Auto-sprint has no button of its own, so it needs a tell.
		if (State.bSprinting && !State.bAutoPilot)
		{
			DrawRing(StickAnchorLocal, State.StickRadius + Pt(4.f), Pt(2.5f), TouchSprintColor);
			DrawUiText(SnkText(ESnorkelerText::TouchSprint), static_cast<float>(StickAnchorLocal.X), static_cast<float>(StickAnchorLocal.Y) - State.StickRadius - Pt(16.f),
				11.f, true, TouchSprintColor, 0.5f, 0.5f, true);
		}
	}

	// --- the buttons. During a dead-ball restart the pawn ignores move / stick / dive input, so the
	// gameplay buttons dim and never light up; MENU and VIEW keep working and stay as they are.
	const float AutoPilotOpacity = FMath::Clamp(TouchAutoPilotOpacity, 0.f, 1.f);
	for (const FSnorkelerTouchButtonState& Button : State.Buttons)
	{
		if (Button.Radius <= 0.f) { continue; }

		const FVector2D ButtonCentre = Button.Centre - CanvasOrigin;
		const float CentreX = static_cast<float>(ButtonCentre.X);
		const float CentreY = static_cast<float>(ButtonCentre.Y);
		const bool bGameplayButton = (Button.Button == ESnorkelerTouchButton::Dive
			|| Button.Button == ESnorkelerTouchButton::Rise
			|| Button.Button == ESnorkelerTouchButton::Stick);
		const bool bIgnored = State.bAutoPilot && bGameplayButton;
		const float Opacity = bIgnored ? AutoPilotOpacity : 1.f;
		const bool bAutoButton = (Button.Button == ESnorkelerTouchButton::Auto);
		// AUTO is a mode, not a held control: it stays lit for as long as the rig is tracking.
		const bool bLit = (Button.bPressed || (bAutoButton && State.bAutoTracking)) && !bIgnored;
		const bool bStickButton = (Button.Button == ESnorkelerTouchButton::Stick);

		const FLinearColor Face = bLit ? SnorkelerHudFade(TouchActiveColor, 0.5f) : (bStickButton ? TouchStickFaceColor : TouchFaceColor);
		DrawDisc(ButtonCentre, Button.Radius, SnorkelerHudFade(Face, Opacity));
		DrawRing(ButtonCentre, Button.Radius - Pt(0.75f), Pt(1.5f), SnorkelerHudFade(bLit ? TouchActiveColor : TouchOutlineColor, Opacity));

		// STEAL available: another swimmer's puck is inside StealRadius of the blade, so pressing STICK
		// takes it. A bold ring just outside the disc, so it reads at a glance during play.
		if (bStickButton && State.bStealAvailable && !bIgnored)
		{
			DrawRing(ButtonCentre, Button.Radius + Pt(4.5f), Pt(3.f), TouchStealColor);
		}
		// The arc closes as the hold approaches FlickHoldTime; a release after that is a full flick.
		if (bStickButton && State.StickHoldFraction > 0.f)
		{
			DrawArc(ButtonCentre, Button.Radius - Pt(2.5f), Pt(4.f), State.StickHoldFraction, SnorkelerHudFade(TouchFlickArcColor, Opacity));
		}

		const FLinearColor Ink = SnorkelerHudFade(UiTextColor, Opacity);
		// Labels stay inside the disc in every language: 1.6 radii is the chord a line of text clears just
		// below the centre.
		const float LabelMaxW = Button.Radius * 1.6f;
		switch (Button.Button)
		{
		case ESnorkelerTouchButton::Dive:
			DrawChevron(FVector2D(CentreX, CentreY - Pt(5.f)), FVector2D(0.0, 1.0), Pt(6.f), Pt(2.5f), Ink);
			DrawUiText(FitUiText(SnkText(ESnorkelerText::TouchDive), 11.f, true, LabelMaxW), CentreX, CentreY + Pt(10.f), 11.f, true, Ink, 0.5f, 0.5f);
			break;
		case ESnorkelerTouchButton::Rise:
			DrawChevron(FVector2D(CentreX, CentreY - Pt(7.f)), FVector2D(0.0, -1.0), Pt(6.f), Pt(2.5f), Ink);
			DrawUiText(FitUiText(SnkText(ESnorkelerText::TouchRise), 11.f, true, LabelMaxW), CentreX, CentreY + Pt(10.f), 11.f, true, Ink, 0.5f, 0.5f);
			break;
		case ESnorkelerTouchButton::Stick:
		{
			if (State.bStickCallsSub)
			{
				// Subbed off (docs/substitutions.md): CALL SUB on two lines, ringed in the accent while a press
				// would call the sub back.
				const FLinearColor SubInk = SnorkelerHudFade(UiTextColor, State.bSubCallAvailable ? Opacity : Opacity * 0.45f);
				if (State.bSubCallAvailable)
				{
					DrawRing(ButtonCentre, Button.Radius + Pt(4.5f), Pt(3.f), SnorkelerHudFade(UiAccentColor, Opacity));
				}
				const FString CallTop(SnkText(ESnorkelerText::TouchCallSubTop));
				const FString CallBottom(SnkText(ESnorkelerText::TouchCallSubBottom));
				const float BottomPt = FitUiTextSize(CallBottom, 15.f, 11.f, true, LabelMaxW);
				DrawUiText(FitUiText(CallTop, 11.f, true, LabelMaxW), CentreX, CentreY - Pt(8.f), 11.f, true, SubInk, 0.5f, 0.5f);
				DrawUiText(FitUiText(CallBottom, BottomPt, true, LabelMaxW), CentreX, CentreY + Pt(8.f), BottomPt, true, SubInk, 0.5f, 0.5f);
			}
			else
			{
				const FString StickWord(SnkText(ESnorkelerText::TouchStick));
				const float StickPt = FitUiTextSize(StickWord, 15.f, 11.f, true, LabelMaxW);
				DrawUiText(FitUiText(StickWord, StickPt, true, LabelMaxW), CentreX, CentreY, StickPt, true, Ink, 0.5f, 0.5f);
			}
			break;
		}
		case ESnorkelerTouchButton::View:
			// A camera: body outline and lens.
			DrawPlateOutline(CentreX - Pt(10.f), CentreY - Pt(6.5f), Pt(20.f), Pt(13.f), Pt(3.f), Pt(2.25f), Ink);
			DrawRing(ButtonCentre, Pt(3.f), Pt(2.f), Ink);
			break;
		case ESnorkelerTouchButton::Menu:
			for (int32 Bar = -1; Bar <= 1; ++Bar)
			{
				DrawPlate(CentreX - Pt(9.f), CentreY + Bar * Pt(6.f) - Pt(1.25f), Pt(18.f), Pt(2.5f), Pt(1.25f), Ink);
			}
			break;
		case ESnorkelerTouchButton::Auto:
		{
			// CAMERA RIG: the tracker is on, so the button wears the same bold outer ring the steal uses,
			// in the active tint, and the whole disc stays lit until the next press (or any manual input).
			if (State.bAutoTracking)
			{
				DrawRing(ButtonCentre, Button.Radius + Pt(4.5f), Pt(3.f), TouchActiveColor);
			}
			const FString AutoWord(SnkText(ESnorkelerText::TouchAuto));
			const float AutoPt = FitUiTextSize(AutoWord, 15.f, 11.f, true, LabelMaxW);
			DrawUiText(FitUiText(AutoWord, AutoPt, true, LabelMaxW), CentreX, CentreY, AutoPt, true, Ink, 0.5f, 0.5f);
			break;
		}
		default:
			break;
		}
	}

	// --- CAMERA RIG: the vertical ZOOM slider up the right edge above AUTO (docs/camera_rig.md). A slim
	// rounded track (the touch target is wider, ZoomTrackWidth), filled from the 1x end up to the knob,
	// the knob where the zoom is (the rig's own zoom when no finger holds it), "ZOOM" and the two end
	// values as labels. The knob lights while a finger is on it, like a deflected move stick.
	if (State.bCameraRig && State.ZoomTrackBottom.Y > State.ZoomTrackTop.Y)
	{
		const FVector2D TrackTop = State.ZoomTrackTop - CanvasOrigin;
		const FVector2D TrackBottom = State.ZoomTrackBottom - CanvasOrigin;
		const float TrackX = static_cast<float>(TrackTop.X);
		const float TopY = static_cast<float>(TrackTop.Y);
		const float BottomY = static_cast<float>(TrackBottom.Y);
		const float TrackLength = BottomY - TopY;
		const float TrackW = FMath::Max(Pt(6.f), State.ZoomTrackWidth * 0.25f);
		DrawPlate(TrackX - TrackW * 0.5f, TopY, TrackW, TrackLength, TrackW * 0.5f, TouchFaceColor);
		DrawPlateOutline(TrackX - TrackW * 0.5f, TopY, TrackW, TrackLength, TrackW * 0.5f, Pt(1.f), TouchOutlineColor);

		const float Fraction = FMath::Clamp(State.ZoomFraction, 0.f, 1.f);
		const float KnobY = BottomY - TrackLength * Fraction;
		if (BottomY - KnobY > TrackW)
		{
			DrawPlate(TrackX - TrackW * 0.5f, KnobY, TrackW, BottomY - KnobY, TrackW * 0.5f, SnorkelerHudFade(TouchActiveColor, 0.45f));
		}
		const FVector2D Knob(TrackX, KnobY);
		const float KnobR = Pt(11.f);
		DrawDisc(Knob, KnobR, State.bZoomActive ? SnorkelerHudFade(TouchActiveColor, 0.7f) : TouchStickFaceColor);
		DrawRing(Knob, KnobR - Pt(0.75f), Pt(1.5f), State.bZoomActive ? TouchActiveColor : TouchOutlineColor);

		// Labels clear of the knob at either end (its radius is 11 pt): the top value and ZOOM above, "1x" below.
		const FLinearColor LabelInk = SnorkelerHudFade(UiTextColor, 0.9f);
		DrawUiText(FString::Printf(TEXT("%.0fx"), FMath::Max(1.f, State.MaxZoom)), TrackX, TopY - Pt(18.f), 11.f, true, LabelInk, 0.5f, 0.5f, true);
		DrawUiText(SnkText(ESnorkelerText::TouchZoom), TrackX, TopY - Pt(32.f), 11.f, true, LabelInk, 0.5f, 0.5f, true);
		DrawUiText(TEXT("1x"), TrackX, BottomY + Pt(18.f), 11.f, true, LabelInk, 0.5f, 0.5f, true);
	}

	// --- flick aim: the finger holding STICK has slid far enough to steer the view. A line from the
	// button to the finger and a ring under it; both brighten once the hold has become a full flick.
	if (State.bStickAiming && State.Buttons.IsValidIndex(static_cast<int32>(ESnorkelerTouchButton::Stick)))
	{
		const FSnorkelerTouchButtonState& StickButton = State.Buttons[static_cast<int32>(ESnorkelerTouchButton::Stick)];
		const FVector2D AimFrom = StickButton.Centre - CanvasOrigin;
		const FVector2D AimTo = State.StickAimPoint - CanvasOrigin;
		const FLinearColor AimColor = SnorkelerHudFade(TouchFlickArcColor, (State.StickHoldFraction >= 1.f) ? 1.f : 0.55f);
		DrawThickLine(AimFrom, AimTo, Pt(2.f), AimColor);
		DrawRing(AimTo, Pt(14.f), Pt(2.f), AimColor);
	}

	// --- snorkeler.TouchDebug: a magenta crosshair wherever the engine says a finger is (after
	// snorkeler.TouchScale), and a readout of the last press. A crosshair that is not under the finger
	// means the touch Location and the viewport are in different pixel spaces.
	if (State.bDebug)
	{
		const FLinearColor DebugColor(1.f, 0.1f, 0.9f, 1.f);
		const float Arm = Pt(14.f);
		for (const FVector2D& Finger : State.DebugFingers)
		{
			const FVector2D FingerLocal = Finger - CanvasOrigin;
			DrawThickLine(FingerLocal - FVector2D(Arm, 0.0), FingerLocal + FVector2D(Arm, 0.0), Pt(1.5f), DebugColor);
			DrawThickLine(FingerLocal - FVector2D(0.0, Arm), FingerLocal + FVector2D(0.0, Arm), Pt(1.5f), DebugColor);
		}

		const FString Readout = FString::Printf(
			TEXT("touch raw %.0f,%.0f  x%.3f -> %.0f,%.0f   viewport %.0fx%.0f   canvas %.0fx%.0f @ %.0f,%.0f   %.2f px/pt"),
			State.DebugLastRaw.X, State.DebugLastRaw.Y, State.DebugTouchScale.X,
			State.DebugLastScaled.X, State.DebugLastScaled.Y,
			State.DebugViewport.X, State.DebugViewport.Y, Canvas->ClipX, Canvas->ClipY,
			CanvasOrigin.X, CanvasOrigin.Y, PointScale);
		const float ReadoutTop = Canvas->ClipY * 0.5f;
		const FVector2D ReadoutSize = DrawUiText(Readout, SafeAreaLeft + Pt(8.f), ReadoutTop, 11.f, false, DebugColor, 0.f, 0.f, true);

		// Why the steal ring is or is not lit: a steal needs the flat distance inside the radius AND the
		// swimmer on the bottom.
		const FString StealText = (State.DebugStealDistance < 0.f)
			? FString(TEXT("steal: nobody else is carrying the puck"))
			: FString::Printf(TEXT("steal: %.0f cm flat (need <= %.0f)   on bottom: %s   ring: %s"),
				State.DebugStealDistance, State.DebugStealRadius,
				State.bDebugAtBottom ? TEXT("yes") : TEXT("NO"),
				State.bStealAvailable ? TEXT("ON") : TEXT("off"));
		DrawUiText(StealText, SafeAreaLeft + Pt(8.f), ReadoutTop + static_cast<float>(ReadoutSize.Y) + Pt(2.f), 11.f, false, DebugColor, 0.f, 0.f, true);
	}
}

// ---------------------------------------------------------------------------
// Menu
// ---------------------------------------------------------------------------
// Same rules as the touch overlay: the controller lays the page out in viewport pixels and hit-tests it;
// this only paints, subtracting CanvasOrigin because the HUD canvas sits inside the engine's safe-zone
// transform.
void ASnorkelerHUD::DrawSetupMenu(const FSnorkelerMenuState& Menu)
{
	// Dim the whole screen, safe-zone margins included (the canvas origin is inset, so start behind it).
	const float OriginX = static_cast<float>(CanvasOrigin.X);
	const float OriginY = static_cast<float>(CanvasOrigin.Y);
	DrawRect(MenuDimColor, -OriginX, -OriginY, Canvas->ClipX + OriginX * 2.f + 4.f, Canvas->ClipY + OriginY * 2.f + 4.f);

	// Text blocks the controller laid out for English get their widths checked here, since only the HUD can
	// measure text: the header note first (it is right-aligned), then the title gets what is left of its line.
	const float TextLimit = (Menu.TitleMaxWidth > 0.f) ? Menu.TitleMaxWidth : Canvas->ClipX;
	FString NoteText;
	float NoteLeft = Canvas->ClipX;
	if (!Menu.Note.IsEmpty())
	{
		NoteText = FitUiText(Menu.Note, 13.f, false, Canvas->ClipX * 0.45f);
		NoteLeft = static_cast<float>((Menu.NoteAnchor - CanvasOrigin).X) - static_cast<float>(MeasureUiText(NoteText, 13.f, false).X);
	}
	if (!Menu.Eyebrow.IsEmpty())
	{
		const FVector2D EyebrowLocal = Menu.EyebrowAnchor - CanvasOrigin;
		DrawUiText(FitUiText(Menu.Eyebrow, 11.f, true, TextLimit), static_cast<float>(EyebrowLocal.X), static_cast<float>(EyebrowLocal.Y), 11.f, true, UiSecondaryTextColor, 0.f, 0.5f);
	}
	if (!Menu.Title.IsEmpty())
	{
		const FVector2D TitleLocal = Menu.TitleAnchor - CanvasOrigin;
		float TitleLimit = TextLimit;
		if (!NoteText.IsEmpty())
		{
			TitleLimit = FMath::Min(TitleLimit, NoteLeft - Pt(16.f) - static_cast<float>(TitleLocal.X));
		}
		// Shrunk to fit (a translated wordmark such as SUBAQUATIQUE is far longer than HOCKEY), both wordmark
		// lines at the same size.
		const float WantedPt = FMath::Max(11.f, Menu.TitleSize);
		float TitlePt = FitUiTextSize(Menu.Title, WantedPt, 17.f, true, TitleLimit);
		if (!Menu.TitleAccent.IsEmpty())
		{
			TitlePt = FMath::Min(TitlePt, FitUiTextSize(Menu.TitleAccent, WantedPt, 17.f, true, TitleLimit));
		}
		DrawUiText(FitUiText(Menu.Title, TitlePt, true, TitleLimit), static_cast<float>(TitleLocal.X), static_cast<float>(TitleLocal.Y), TitlePt, true, UiTextColor);
		if (!Menu.TitleAccent.IsEmpty())
		{
			DrawUiText(FitUiText(Menu.TitleAccent, TitlePt, true, TitleLimit), static_cast<float>(TitleLocal.X), static_cast<float>(TitleLocal.Y) + Pt(TitlePt * 1.06f), TitlePt, true, UiAccentColor);
		}
	}
	if (!Menu.Subtitle.IsEmpty())
	{
		const FVector2D SubtitleLocal = Menu.SubtitleAnchor - CanvasOrigin;
		DrawUiText(FitUiText(Menu.Subtitle, 15.f, false, TextLimit), static_cast<float>(SubtitleLocal.X), static_cast<float>(SubtitleLocal.Y), 15.f, false, UiSecondaryTextColor, 0.f, 0.5f);
	}
	if (Menu.bShowScore)
	{
		const FVector2D ScoreLocal = Menu.ScoreAnchor - CanvasOrigin;
		const float MidY = static_cast<float>(ScoreLocal.Y);
		const float PipRadius = Pt(5.5f);
		float CursorX = static_cast<float>(ScoreLocal.X);
		DrawTeamPip(FVector2D(CursorX + PipRadius, MidY), PipRadius, true, Menu.bPlayerIsWhite);
		CursorX += PipRadius * 2.f + Pt(8.f);
		CursorX += static_cast<float>(DrawUiText(SnkText(ESnorkelerText::TeamWhite), CursorX, MidY, 15.f, true, Menu.bPlayerIsWhite ? UiAccentColor : UiTextColor, 0.f, 0.5f).X) + Pt(10.f);
		CursorX += static_cast<float>(DrawUiText(FString::Printf(TEXT("%d : %d"), Menu.ScoreWhite, Menu.ScoreBlack), CursorX, MidY, 20.f, true, UiTextColor, 0.f, 0.5f).X) + Pt(10.f);
		CursorX += static_cast<float>(DrawUiText(SnkText(ESnorkelerText::TeamBlack), CursorX, MidY, 15.f, true, Menu.bPlayerIsWhite ? UiTextColor : UiAccentColor, 0.f, 0.5f).X) + Pt(8.f);
		DrawTeamPip(FVector2D(CursorX + PipRadius, MidY), PipRadius, false, !Menu.bPlayerIsWhite);
	}
	if (!NoteText.IsEmpty())
	{
		const FVector2D NoteLocal = Menu.NoteAnchor - CanvasOrigin;
		DrawUiText(NoteText, static_cast<float>(NoteLocal.X), static_cast<float>(NoteLocal.Y), 13.f, false, UiSecondaryTextColor, 1.f, 0.5f);
	}
	const float SafeRight = Canvas->ClipX - SafeAreaRight;
	for (const FSnorkelerMenuHeading& Heading : Menu.Headings)
	{
		const FVector2D HeadingLocal = Heading.Anchor - CanvasOrigin;
		const FVector2D HeadingSize = DrawUiText(Heading.Text, static_cast<float>(HeadingLocal.X), static_cast<float>(HeadingLocal.Y), 11.f, true, UiSecondaryTextColor, 0.f, 0.5f);
		if (!Heading.Detail.IsEmpty())
		{
			const float DetailLeft = static_cast<float>(HeadingLocal.X + HeadingSize.X) + Pt(8.f);
			DrawUiText(FitUiText(Heading.Detail, 13.f, false, SafeRight - DetailLeft), DetailLeft, static_cast<float>(HeadingLocal.Y), 13.f, false, UiSecondaryTextColor, 0.f, 0.5f);
		}
	}

	for (const FSnorkelerMenuItem& Item : Menu.Items)
	{
		DrawMenuItem(Item);
	}

	// PLAYER page: this game's skills, one column per value.
	if (Menu.Stats.Num() > 0 && Menu.StatsSize.X > 0.0 && Menu.StatsSize.Y > 0.0)
	{
		const FVector2D StatsLocal = Menu.StatsTopLeft - CanvasOrigin;
		const float StripLeft = static_cast<float>(StatsLocal.X);
		const float StripTop = static_cast<float>(StatsLocal.Y);
		const float StripW = static_cast<float>(Menu.StatsSize.X);
		const float StripH = static_cast<float>(Menu.StatsSize.Y);
		DrawPlate(StripLeft, StripTop, StripW, StripH, Pt(10.f), UiTileColor);
		const float ColumnW = StripW / Menu.Stats.Num();
		for (int32 Index = 0; Index < Menu.Stats.Num(); ++Index)
		{
			const float ColumnLeft = StripLeft + Index * ColumnW + Pt(14.f);
			const float MaxW = ColumnW - Pt(18.f);
			DrawUiText(FitUiText(Menu.Stats[Index].Value, 17.f, true, MaxW), ColumnLeft, StripTop + StripH * 0.38f, 17.f, true, UiTextColor, 0.f, 0.5f);
			DrawUiText(FitUiText(Menu.Stats[Index].Label, 11.f, true, MaxW), ColumnLeft, StripTop + StripH * 0.76f, 11.f, true, UiSecondaryTextColor, 0.f, 0.5f);
		}
	}
}

void ASnorkelerHUD::DrawMenuItem(const FSnorkelerMenuItem& Item)
{
	const FVector2D ItemCentre = Item.Centre - CanvasOrigin;
	const float CentreX = static_cast<float>(ItemCentre.X);
	const float CentreY = static_cast<float>(ItemCentre.Y);
	const float ItemW = static_cast<float>(Item.HalfSize.X) * 2.f;
	const float ItemH = static_cast<float>(Item.HalfSize.Y) * 2.f;
	const float ItemLeft = CentreX - ItemW * 0.5f;
	const float ItemTop = CentreY - ItemH * 0.5f;
	const float Corner = FMath::Min(Pt(10.f), ItemH * 0.5f);
	const bool bShowPill = Item.bCurrent && !Item.Badge.IsEmpty();

	switch (Item.Style)
	{
	case ESnorkelerMenuItemStyle::GameTile:
	{
		DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, Corner, Item.bCurrent ? UiTileSelectedColor : UiTileColor);
		if (Item.bCurrent)
		{
			DrawPlateOutline(ItemLeft, ItemTop, ItemW, ItemH, Corner, Pt(2.f), UiAccentColor);
		}

		const float Inset = Pt(18.f);
		const float LabelPt = (ItemH < Pt(120.f)) ? 22.f : 26.f;
		const float PillRoom = bShowPill ? static_cast<float>(MeasureUiText(Item.Badge, 11.f, true).X) + Pt(26.f) : 0.f;
		const float LabelMaxW = ItemW - Inset * 2.f - PillRoom;
		const float FittedLabelPt = FitUiTextSize(Item.Label, LabelPt, 17.f, true, LabelMaxW);
		DrawUiText(FitUiText(Item.Label, FittedLabelPt, true, LabelMaxW), ItemLeft + Inset, ItemTop + Pt(16.f), FittedLabelPt, true, UiTextColor);
		const float DetailTop = ItemTop + Pt(16.f) + Pt(LabelPt * SnorkelerHudLineHeight) + Pt(4.f);
		DrawWrappedUiText(Item.Detail, ItemLeft + Inset, DetailTop, ItemW - Inset * 2.f, 13.f, false, UiSecondaryTextColor,
			(ItemH >= Pt(130.f)) ? 2 : 1);

		// Team pips along the bottom: the player's side first (the first pip is "you"), "v", the other side.
		const int32 PipTotal = Item.PipsOwnTeam + Item.PipsOtherTeam;
		if (PipTotal > 0)
		{
			const bool bSmallPips = PipTotal > 6;
			const float PipRadius = Pt(bSmallPips ? 4.f : 5.5f);
			const float PipGap = Pt(bSmallPips ? 4.f : 5.f);
			const float PipY = ItemTop + ItemH - Pt(18.f) - PipRadius;
			float CursorX = ItemLeft + Inset + Pt(2.f);
			for (int32 Pip = 0; Pip < Item.PipsOwnTeam; ++Pip)
			{
				DrawTeamPip(FVector2D(CursorX + PipRadius, PipY), PipRadius, true, Pip == 0 && Item.bPipsShowYou);
				CursorX += PipRadius * 2.f + PipGap;
			}
			if (Item.PipsOtherTeam > 0)
			{
				CursorX += static_cast<float>(DrawUiText(SnkText(ESnorkelerText::Versus), CursorX + Pt(1.f), PipY, 11.f, false, UiSecondaryTextColor, 0.f, 0.5f).X) + Pt(6.f);
				for (int32 Pip = 0; Pip < Item.PipsOtherTeam; ++Pip)
				{
					DrawTeamPip(FVector2D(CursorX + PipRadius, PipY), PipRadius, false, false);
					CursorX += PipRadius * 2.f + PipGap;
				}
			}
			if (!Item.PipsCaption.IsEmpty())
			{
				DrawUiText(Item.PipsCaption, CursorX + Pt(2.f), PipY, 11.f, false, UiSecondaryTextColor, 0.f, 0.5f);
			}
		}
		if (bShowPill)
		{
			DrawPill(Item.Badge, ItemLeft + ItemW - Pt(12.f), ItemTop + Pt(12.f));
		}
		break;
	}

	case ESnorkelerMenuItemStyle::ChoiceTile:
	{
		DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, Corner, Item.bCurrent ? UiTileSelectedColor : UiTileColor);
		if (Item.bCurrent)
		{
			DrawPlateOutline(ItemLeft, ItemTop, ItemW, ItemH, Corner, Pt(2.f), UiAccentColor);
		}
		const float Inset = Pt(14.f);
		const float TextW = ItemW - Inset * 2.f;

		if (Item.Art == ESnorkelerMenuArt::Venue)
		{
			// A little picture of the venue: sky / roof, the far side, the pool, in bands.
			struct FVenueBand { float From; float To; FColor BandColor; };
			static const FVenueBand IndoorBands[] = { { 0.f, 0.42f, FColor(195, 204, 209) }, { 0.42f, 0.5f, FColor(142, 154, 161) }, { 0.5f, 1.f, FColor(42, 159, 192) } };
			static const FVenueBand OutdoorBands[] = { { 0.f, 0.4f, FColor(143, 211, 245) }, { 0.4f, 0.54f, FColor(79, 154, 69) }, { 0.54f, 1.f, FColor(42, 163, 194) } };
			static const FVenueBand BeachBands[] = { { 0.f, 0.34f, FColor(143, 211, 245) }, { 0.34f, 0.46f, FColor(45, 127, 176) }, { 0.46f, 0.62f, FColor(232, 210, 160) }, { 0.62f, 1.f, FColor(42, 163, 194) } };
			const EUwhVenue TileVenue = static_cast<EUwhVenue>(Item.ArtValue);
			const FVenueBand* Bands = OutdoorBands;
			int32 BandCount = UE_ARRAY_COUNT(OutdoorBands);
			if (TileVenue == EUwhVenue::Indoor) { Bands = IndoorBands; BandCount = UE_ARRAY_COUNT(IndoorBands); }
			else if (TileVenue == EUwhVenue::Beach) { Bands = BeachBands; BandCount = UE_ARRAY_COUNT(BeachBands); }

			const float SwatchInset = Pt(6.f);
			const float SwatchH = ItemH * 0.47f - SwatchInset;
			for (int32 Band = 0; Band < BandCount; ++Band)
			{
				DrawRect(FLinearColor(Bands[Band].BandColor), ItemLeft + SwatchInset, ItemTop + SwatchInset + SwatchH * Bands[Band].From,
					ItemW - SwatchInset * 2.f, SwatchH * (Bands[Band].To - Bands[Band].From));
			}
			const float TextTop = ItemTop + ItemH * 0.47f + Pt(8.f);
			const float VenueLabelPt = FitUiTextSize(Item.Label, 17.f, 13.f, true, TextW);
			DrawUiText(FitUiText(Item.Label, VenueLabelPt, true, TextW), ItemLeft + Inset, TextTop, VenueLabelPt, true, UiTextColor);
			DrawUiText(FitUiText(Item.Detail, 13.f, false, TextW), ItemLeft + Inset, TextTop + Pt(17.f * SnorkelerHudLineHeight) + Pt(2.f), 13.f, false, UiSecondaryTextColor);
		}
		else if (Item.Art == ESnorkelerMenuArt::Formation)
		{
			// Rows of dots, forwards at the top, read straight off the formation's own name ("2-3-1").
			const EUwhFormation TileFormation = static_cast<EUwhFormation>(FMath::Clamp(Item.ArtValue, 0, static_cast<int32>(EUwhFormation::F_2_2_2)));
			TArray<int32, TInlineAllocator<4>> RowCounts;
			for (const TCHAR Ch : FString(UwhFormationName(TileFormation)))
			{
				if (FChar::IsDigit(Ch)) { RowCounts.Add(Ch - TEXT('0')); }
			}
			const float DotRadius = Pt(5.f);
			const float DotStep = Pt(22.f);
			const float RowStep = Pt(19.f);
			const float DiagramTop = ItemTop + Pt(38.f);
			const float DiagramBottom = ItemTop + ItemH - Pt(42.f);
			const float FirstRowY = (DiagramTop + DiagramBottom) * 0.5f - (RowCounts.Num() - 1) * RowStep * 0.5f;
			for (int32 RowIndex = 0; RowIndex < RowCounts.Num(); ++RowIndex)
			{
				const int32 Dots = RowCounts[RowIndex];
				for (int32 Dot = 0; Dot < Dots; ++Dot)
				{
					DrawDisc(FVector2D(CentreX + (Dot - (Dots - 1) * 0.5f) * DotStep, FirstRowY + RowIndex * RowStep), DotRadius, UiTextColor);
				}
			}
			DrawUiText(Item.Label, CentreX, ItemTop + ItemH - Pt(22.f), 17.f, true, UiTextColor, 0.5f, 0.5f);
		}
		else
		{
			// Label and detail sit low in the tile, so the pill in the top-right corner never covers them.
			const float ChoiceLabelPt = FitUiTextSize(Item.Label, 17.f, 13.f, true, TextW);
			DrawUiText(FitUiText(Item.Label, ChoiceLabelPt, true, TextW), ItemLeft + Inset, ItemTop + ItemH - Pt(40.f), ChoiceLabelPt, true, UiTextColor, 0.f, 0.5f);
			DrawUiText(FitUiText(Item.Detail, 13.f, false, TextW), ItemLeft + Inset, ItemTop + ItemH - Pt(19.f), 13.f, false, UiSecondaryTextColor, 0.f, 0.5f);
		}
		if (bShowPill)
		{
			DrawPill(Item.Badge, ItemLeft + ItemW - Pt(12.f), ItemTop + Pt(12.f));
		}
		break;
	}

	case ESnorkelerMenuItemStyle::Row:
	{
		DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, Corner, UiTileColor);
		DrawChevron(FVector2D(ItemLeft + ItemW - Pt(18.f), CentreY), FVector2D(1.0, 0.0), Pt(4.5f), Pt(2.f), UiSecondaryTextColor);
		const float Inset = Pt(14.f);
		const float RowTextW = ItemW - Inset - Pt(30.f);
		if (Item.Detail.IsEmpty())
		{
			DrawUiText(FitUiText(Item.Label, 13.f, true, RowTextW), ItemLeft + Inset, CentreY, 13.f, true, UiTextColor, 0.f, 0.5f);
		}
		else
		{
			DrawUiText(FitUiText(Item.Label, 12.f, true, RowTextW), ItemLeft + Inset, CentreY - Pt(8.f), 12.f, true, UiTextColor, 0.f, 0.5f);
			DrawUiText(FitUiText(Item.Detail, 13.f, false, RowTextW), ItemLeft + Inset, CentreY + Pt(9.f), 13.f, false, UiSecondaryTextColor, 0.f, 0.5f);
		}
		break;
	}

	case ESnorkelerMenuItemStyle::Primary:
	{
		DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, Corner, UiAccentColor);
		const float IconW = Pt(11.f);
		const FString PrimaryLabel = FitUiText(Item.Label, 17.f, true, ItemW - IconW - Pt(34.f));
		const float LabelW = static_cast<float>(MeasureUiText(PrimaryLabel, 17.f, true).X);
		const float GroupLeft = CentreX - (IconW + Pt(10.f) + LabelW) * 0.5f;
		// A play triangle.
		AddShapeTri(FVector2D(GroupLeft, CentreY - Pt(7.f)), FVector2D(GroupLeft + IconW, CentreY), FVector2D(GroupLeft, CentreY + Pt(7.f)), UiOnAccentColor);
		FlushShapes();
		DrawUiText(PrimaryLabel, GroupLeft + IconW + Pt(10.f), CentreY, 17.f, true, UiOnAccentColor, 0.f, 0.5f);
		break;
	}

	case ESnorkelerMenuItemStyle::Danger:
	{
		const float DangerTextW = ItemW - Pt(16.f);
		if (Item.bCurrent)
		{
			// Armed: filled, and the second line says what a second press does.
			DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, Corner, SnorkelerHudFade(UiDangerColor, 0.95f));
			const bool bTwoLines = !Item.Detail.IsEmpty();
			DrawUiText(FitUiText(Item.Label, 13.f, true, DangerTextW), CentreX, CentreY - (bTwoLines ? Pt(7.f) : 0.f), 13.f, true, UiOnAccentColor, 0.5f, 0.5f);
			if (bTwoLines)
			{
				DrawUiText(FitUiText(Item.Detail, 11.f, false, DangerTextW), CentreX, CentreY + Pt(9.f), 11.f, false, UiOnAccentColor, 0.5f, 0.5f);
			}
		}
		else
		{
			DrawPlateOutline(ItemLeft, ItemTop, ItemW, ItemH, Corner, Pt(1.5f), SnorkelerHudFade(UiDangerColor, 0.6f));
			DrawUiText(FitUiText(Item.Label, 13.f, true, DangerTextW), CentreX, CentreY, 13.f, true, UiDangerColor, 0.5f, 0.5f);
		}
		break;
	}

	case ESnorkelerMenuItemStyle::Back:
	{
		DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, ItemH * 0.5f, UiTileColor);
		const FString BackLabel = FitUiText(Item.Label, 13.f, true, ItemW - Pt(26.f));
		const float LabelW = static_cast<float>(MeasureUiText(BackLabel, 13.f, true).X);
		const float GroupLeft = CentreX - (Pt(5.f) + Pt(8.f) + LabelW) * 0.5f;
		DrawChevron(FVector2D(GroupLeft + Pt(2.5f), CentreY), FVector2D(-1.0, 0.0), Pt(4.5f), Pt(2.f), UiTextColor);
		DrawUiText(BackLabel, GroupLeft + Pt(13.f), CentreY, 13.f, true, UiTextColor, 0.f, 0.5f);
		break;
	}

	case ESnorkelerMenuItemStyle::Slider:
	{
		// GAME SPEED over the value ("x0.50 slow motion") on the left, then the track: filled in the accent
		// between x1 and the value, a labelled mark every SliderMarkStep, the thumb on top.
		DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, Corner, UiTileColor);
		const float Inset = Pt(14.f);
		const float TrackLeft = Item.SliderTrackLeft - static_cast<float>(CanvasOrigin.X);
		const float TrackRight = Item.SliderTrackRight - static_cast<float>(CanvasOrigin.X);
		DrawUiText(Item.Label, ItemLeft + Inset, CentreY - Pt(10.f), 11.f, true, UiSecondaryTextColor, 0.f, 0.5f);
		const FVector2D ValueSize = DrawUiText(FString::Printf(TEXT("x%.2f"), Item.SliderValue), ItemLeft + Inset, CentreY + Pt(8.f), 17.f, true,
			Item.bCurrent ? UiAccentColor : UiTextColor, 0.f, 0.5f);
		const float WordLeft = ItemLeft + Inset + static_cast<float>(ValueSize.X) + Pt(6.f);
		const float WordW = TrackLeft - Pt(22.f) - WordLeft;
		if (WordW > Pt(20.f))
		{
			DrawUiText(FitUiText(Item.Detail, 13.f, false, WordW), WordLeft, CentreY + Pt(9.f), 13.f, false, UiSecondaryTextColor, 0.f, 0.5f);
		}

		if (TrackRight > TrackLeft)
		{
			const float Range = FMath::Max(Item.SliderMax - Item.SliderMin, KINDA_SMALL_NUMBER);
			auto TrackX = [&Item, Range, TrackLeft, TrackRight](float Value)
			{
				return FMath::Lerp(TrackLeft, TrackRight, FMath::Clamp((Value - Item.SliderMin) / Range, 0.f, 1.f));
			};
			const float TrackY = CentreY - Pt(6.f);
			const float TrackThickness = Pt(4.f);
			DrawPlate(TrackLeft, TrackY - TrackThickness * 0.5f, TrackRight - TrackLeft, TrackThickness, TrackThickness * 0.5f,
				SnorkelerHudFade(UiSecondaryTextColor, 0.35f));
			const float NormalX = TrackX(1.f);
			const float ThumbX = TrackX(Item.SliderValue);
			if (FMath::Abs(ThumbX - NormalX) > 1.f)
			{
				DrawPlate(FMath::Min(ThumbX, NormalX), TrackY - TrackThickness * 0.5f, FMath::Abs(ThumbX - NormalX), TrackThickness,
					TrackThickness * 0.5f, UiAccentColor);
			}
			if (Item.SliderMarkStep > 0.f)
			{
				const int32 MarkCount = FMath::FloorToInt(Range / Item.SliderMarkStep + 0.001f);
				for (int32 Mark = 0; Mark <= MarkCount; ++Mark)
				{
					const float MarkValue = Item.SliderMin + Mark * Item.SliderMarkStep;
					const float MarkX = TrackX(MarkValue);
					const bool bNormalMark = FMath::IsNearlyEqual(MarkValue, 1.f, 0.001f);
					const FLinearColor MarkColor = bNormalMark ? UiTextColor : UiSecondaryTextColor;
					DrawDisc(FVector2D(MarkX, TrackY), Pt(bNormalMark ? 3.f : 2.f), MarkColor);
					DrawUiText(bNormalMark ? FString(TEXT("x1")) : FString::Printf(TEXT("x%.2f"), MarkValue),
						MarkX, CentreY + Pt(14.f), 11.f, bNormalMark, MarkColor, 0.5f, 0.5f);
				}
			}
			DrawDisc(FVector2D(ThumbX, TrackY), Pt(9.f), UiTextColor);
			if (Item.bCurrent)
			{
				DrawRing(FVector2D(ThumbX, TrackY), Pt(9.f), Pt(2.f), UiAccentColor);
			}
		}
		break;
	}

	default:
		break;
	}
}

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
void ASnorkelerHUD::ResolveUiFont()
{
	if (bUiFontResolved) { return; }
	bUiFontResolved = true;

	// The engine's own Roboto composite (Regular / Bold / Italic / Light faces). It is the engine's default
	// small and medium font, so it is always loaded and cooked; no project asset involved.
	UFont* Candidate = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto"));
	if (!Candidate && GEngine)
	{
		Candidate = GEngine->GetMediumFont();
	}
	const bool bRuntimeFont = Candidate && Candidate->FontCacheType == EFontCacheType::Runtime;
	if (bRuntimeFont && FEngineFontServices::IsInitialized() && FEngineFontServices::Get().GetFontMeasure().IsValid())
	{
		UiFont = Candidate;
	}
	else
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[HUD] Roboto runtime font unavailable - drawing with the scaled engine font"));
	}
}

float ASnorkelerHUD::GetCanvasDpi() const
{
	return (Canvas && Canvas->Canvas) ? FMath::Max(0.01f, Canvas->Canvas->GetDPIScale()) : 1.f;
}

FSlateFontInfo ASnorkelerHUD::MakeUiFont(float SizePt, bool bBold) const
{
	static const FName BoldFace(TEXT("Bold"));
	static const FName RegularFace(TEXT("Regular"));
	// Slate sizes are points at 96 DPI (x 4/3 to pixels) and the canvas renders glyphs at its DPI scale,
	// so this is the size that comes out at exactly SizePt * PointScale canvas pixels.
	const float PixelSize = FMath::Max(1.f, SizePt * PointScale);
	return FSlateFontInfo(UiFont, FMath::Max(1.f, PixelSize * 0.75f / GetCanvasDpi()), bBold ? BoldFace : RegularFace);
}

FVector2D ASnorkelerHUD::MeasureUiText(const FString& Text, float SizePt, bool bBold) const
{
	if (Text.IsEmpty()) { return FVector2D::ZeroVector; }
	if (UiFont)
	{
		const TSharedPtr<FSlateFontMeasure> FontMeasure = FEngineFontServices::Get().GetFontMeasure();
		if (FontMeasure.IsValid())
		{
			const FVector2f Measured = FontMeasure->Measure(Text, MakeUiFont(SizePt, bBold), GetCanvasDpi());
			return FVector2D(Measured.X, Measured.Y);
		}
	}
	const UFont* LegacyFont = GEngine ? GEngine->GetLargeFont() : nullptr;
	if (!LegacyFont || LegacyFont->GetMaxCharHeight() <= 0.f) { return FVector2D::ZeroVector; }
	const float LegacyScale = SizePt * PointScale * SnorkelerHudLineHeight / LegacyFont->GetMaxCharHeight();
	return FVector2D(LegacyFont->GetStringSize(*Text) * LegacyScale, LegacyFont->GetMaxCharHeight() * LegacyScale);
}

FVector2D ASnorkelerHUD::DrawUiText(const FString& Text, float AnchorX, float AnchorY, float SizePt, bool bBold,
	const FLinearColor& TextColor, float AlignX, float AlignY, bool bShadow)
{
	if (!Canvas || Text.IsEmpty() || TextColor.A <= 0.f) { return FVector2D::ZeroVector; }

	const FVector2D Extent = MeasureUiText(Text, SizePt, bBold);
	const FVector2D DrawAt(AnchorX - Extent.X * AlignX, AnchorY - Extent.Y * AlignY);
	const FLinearColor ShadowTint = SnorkelerHudFade(UiShadowColor, TextColor.A);
	const FVector2D ShadowOffset(0.0, FMath::Max(1.0, static_cast<double>(PointScale)));

	if (UiFont)
	{
		FCanvasTextItem TextItem(DrawAt, FText::FromString(Text), MakeUiFont(SizePt, bBold), TextColor);
		if (bShadow) { TextItem.EnableShadow(ShadowTint, ShadowOffset); }
		Canvas->DrawItem(TextItem);
		return Extent;
	}

	const UFont* LegacyFont = GEngine ? GEngine->GetLargeFont() : nullptr;
	if (!LegacyFont || LegacyFont->GetMaxCharHeight() <= 0.f) { return Extent; }
	const float LegacyScale = SizePt * PointScale * SnorkelerHudLineHeight / LegacyFont->GetMaxCharHeight();
	FCanvasTextItem TextItem(DrawAt, FText::FromString(Text), LegacyFont, TextColor);
	TextItem.Scale = FVector2D(LegacyScale, LegacyScale);
	if (bShadow) { TextItem.EnableShadow(ShadowTint, ShadowOffset); }
	Canvas->DrawItem(TextItem);
	return Extent;
}

FString ASnorkelerHUD::FitUiText(const FString& Text, float SizePt, bool bBold, float MaxWidth) const
{
	if (MaxWidth <= 0.f || MeasureUiText(Text, SizePt, bBold).X <= MaxWidth) { return Text; }
	FString Trimmed = Text;
	while (Trimmed.Len() > 1)
	{
		Trimmed.LeftChopInline(1);
		Trimmed.TrimEndInline();
		const FString Candidate = Trimmed + TEXT("...");
		if (MeasureUiText(Candidate, SizePt, bBold).X <= MaxWidth) { return Candidate; }
	}
	return TEXT("...");
}

float ASnorkelerHUD::FitUiTextSize(const FString& Text, float SizePt, float MinPt, bool bBold, float MaxWidth) const
{
	if (MaxWidth <= 0.f || MinPt >= SizePt) { return SizePt; }
	const float Width = static_cast<float>(MeasureUiText(Text, SizePt, bBold).X);
	if (Width <= MaxWidth || Width <= 0.f) { return SizePt; }
	// Width grows in proportion to the size (hinting rounds it a little, hence the 2 % margin), so one
	// proportional step lands on the size that fits.
	return FMath::Max(MinPt, SizePt * (MaxWidth / Width) * 0.98f);
}

int32 ASnorkelerHUD::DrawWrappedUiText(const FString& Text, float TextLeft, float TextTop, float MaxWidth, float SizePt,
	bool bBold, const FLinearColor& TextColor, int32 MaxLines)
{
	TArray<FString> Words;
	Text.ParseIntoArray(Words, TEXT(" "), true);
	if (Words.Num() == 0) { return 0; }

	TArray<FString> Lines;
	FString Current;
	for (const FString& Word : Words)
	{
		const FString Candidate = Current.IsEmpty() ? Word : (Current + TEXT(" ") + Word);
		if (MeasureUiText(Candidate, SizePt, bBold).X <= MaxWidth)
		{
			Current = Candidate;
			continue;
		}
		if (!Current.IsEmpty() && MeasureUiText(Word, SizePt, bBold).X <= MaxWidth)
		{
			Lines.Add(Current);
			Current = Word;
			continue;
		}
		// Too wide for a line on its own: a Japanese or Chinese sentence is one "word" with no spaces in it.
		// Break it between characters, carrying on from the line already started.
		FString Line = Current.IsEmpty() ? FString() : (Current + TEXT(" "));
		for (const TCHAR Character : Word)
		{
			FString Next = Line;
			Next.AppendChar(Character);
			if (!Line.TrimEnd().IsEmpty() && MeasureUiText(Next, SizePt, bBold).X > MaxWidth)
			{
				Lines.Add(Line.TrimEnd());
				Line = FString::Chr(Character);
			}
			else
			{
				Line = MoveTemp(Next);
			}
		}
		Current = Line;
	}
	if (!Current.IsEmpty())
	{
		Lines.Add(Current);
	}
	if (Lines.Num() == 0) { return 0; }

	const int32 LineLimit = FMath::Max(1, MaxLines);
	if (Lines.Num() > LineLimit)
	{
		FString LastLine = Lines[LineLimit - 1];
		for (int32 Extra = LineLimit; Extra < Lines.Num(); ++Extra)
		{
			LastLine += TEXT(" ") + Lines[Extra];
		}
		Lines.SetNum(LineLimit);
		Lines[LineLimit - 1] = LastLine;
	}

	const float LineStep = Pt(SizePt * SnorkelerHudLineHeight * 0.95f);
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
	{
		DrawUiText(FitUiText(Lines[Index], SizePt, bBold, MaxWidth), TextLeft, TextTop + Index * LineStep, SizePt, bBold, TextColor);
	}
	return Lines.Num();
}

// ---------------------------------------------------------------------------
// Shapes
// ---------------------------------------------------------------------------
// AHUD's own DrawRect / DrawLine overlap at their seams, which doubles a translucent colour's alpha
// along every join. Everything round or rounded is therefore one translucent triangle list whose
// triangles only share edges, drawn on the canvas's white texture - still no texture, material or
// new .uasset of our own.

void ASnorkelerHUD::AddShapeTri(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FLinearColor& TriColor)
{
	FCanvasUVTri& Tri = ShapeTris.AddDefaulted_GetRef();
	Tri.V0_Pos = A;
	Tri.V1_Pos = B;
	Tri.V2_Pos = C;
	Tri.V0_UV = FVector2D::ZeroVector;
	Tri.V1_UV = FVector2D::ZeroVector;
	Tri.V2_UV = FVector2D::ZeroVector;
	Tri.V0_Color = TriColor;
	Tri.V1_Color = TriColor;
	Tri.V2_Color = TriColor;
}

void ASnorkelerHUD::FlushShapes()
{
	if (Canvas && ShapeTris.Num() > 0 && Canvas->DefaultTexture)
	{
		if (const FTexture* WhiteResource = Canvas->DefaultTexture->GetResource())
		{
			FCanvasTriangleItem TriangleItem(ShapeTris, WhiteResource);
			TriangleItem.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(TriangleItem);
		}
	}
	ShapeTris.Reset();
}

int32 ASnorkelerHUD::CircleSegmentsFor(float Radius) const
{
	// Keeps the chord error around a third of a pixel from a 16 px dot to a 250 px disc.
	return FMath::Clamp(FMath::CeilToInt(Radius * 0.35f), 16, 72);
}

void ASnorkelerHUD::DrawDisc(const FVector2D& Centre, float Radius, const FLinearColor& DiscColor)
{
	if (Radius <= 0.25f || DiscColor.A <= 0.f) { return; }
	const int32 Segments = CircleSegmentsFor(Radius);
	FVector2D Previous = Centre + FVector2D(Radius, 0.0);
	for (int32 Step = 1; Step <= Segments; ++Step)
	{
		const float Angle = 2.f * UE_PI * Step / Segments;
		const FVector2D Next = Centre + FVector2D(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius);
		AddShapeTri(Centre, Previous, Next, DiscColor);
		Previous = Next;
	}
	FlushShapes();
}

void ASnorkelerHUD::DrawRing(const FVector2D& Centre, float Radius, float Thickness, const FLinearColor& RingColor)
{
	DrawArc(Centre, Radius, Thickness, 1.f, RingColor);
}

void ASnorkelerHUD::DrawArc(const FVector2D& Centre, float Radius, float Thickness, float Fraction, const FLinearColor& ArcColor)
{
	const float Sweep = FMath::Clamp(Fraction, 0.f, 1.f);
	if (Radius <= 0.25f || Sweep <= 0.f || ArcColor.A <= 0.f) { return; }
	const float Half = FMath::Max(0.5f, Thickness * 0.5f);
	const float Outer = Radius + Half;
	const float Inner = FMath::Max(0.f, Radius - Half);
	const int32 Segments = FMath::Max(3, FMath::CeilToInt(CircleSegmentsFor(Outer) * Sweep));

	// Starts at 12 o'clock and sweeps clockwise on screen (Y grows downward), as a filling timer reads.
	auto PointAt = [&Centre](float Angle, float AtRadius)
	{
		return Centre + FVector2D(FMath::Cos(Angle) * AtRadius, FMath::Sin(Angle) * AtRadius);
	};
	float Angle = -0.5f * UE_PI;
	FVector2D PrevOuter = PointAt(Angle, Outer);
	FVector2D PrevInner = PointAt(Angle, Inner);
	for (int32 Step = 1; Step <= Segments; ++Step)
	{
		Angle = -0.5f * UE_PI + 2.f * UE_PI * Sweep * Step / Segments;
		const FVector2D NextOuter = PointAt(Angle, Outer);
		const FVector2D NextInner = PointAt(Angle, Inner);
		AddShapeTri(PrevOuter, NextOuter, NextInner, ArcColor);
		AddShapeTri(PrevOuter, NextInner, PrevInner, ArcColor);
		PrevOuter = NextOuter;
		PrevInner = NextInner;
	}
	FlushShapes();
}

void ASnorkelerHUD::DrawArcBetween(const FVector2D& Centre, float Radius, float Thickness, float FromDegrees, float ToDegrees, const FLinearColor& ArcColor)
{
	const float SweepDegrees = ToDegrees - FromDegrees;
	if (Radius <= 0.25f || FMath::Abs(SweepDegrees) < 0.1f || ArcColor.A <= 0.f) { return; }
	const float Half = FMath::Max(0.5f, Thickness * 0.5f);
	const float Outer = Radius + Half;
	const float Inner = FMath::Max(0.f, Radius - Half);
	const int32 Segments = FMath::Max(3, FMath::CeilToInt(CircleSegmentsFor(Outer) * FMath::Abs(SweepDegrees) / 360.f));

	auto PointAt = [&Centre](float Degrees, float AtRadius)
	{
		const float Angle = FMath::DegreesToRadians(Degrees);
		return Centre + FVector2D(FMath::Cos(Angle) * AtRadius, FMath::Sin(Angle) * AtRadius);
	};
	FVector2D PrevOuter = PointAt(FromDegrees, Outer);
	FVector2D PrevInner = PointAt(FromDegrees, Inner);
	for (int32 Step = 1; Step <= Segments; ++Step)
	{
		const float Degrees = FromDegrees + SweepDegrees * Step / Segments;
		const FVector2D NextOuter = PointAt(Degrees, Outer);
		const FVector2D NextInner = PointAt(Degrees, Inner);
		AddShapeTri(PrevOuter, NextOuter, NextInner, ArcColor);
		AddShapeTri(PrevOuter, NextInner, PrevInner, ArcColor);
		PrevOuter = NextOuter;
		PrevInner = NextInner;
	}
	FlushShapes();
}

void ASnorkelerHUD::DrawWedge(const FVector2D& Centre, float Radius, float FromDegrees, float ToDegrees, const FLinearColor& WedgeColor)
{
	const float SweepDegrees = ToDegrees - FromDegrees;
	if (Radius <= 0.25f || FMath::Abs(SweepDegrees) < 0.1f || WedgeColor.A <= 0.f) { return; }
	const int32 Segments = FMath::Max(2, FMath::CeilToInt(CircleSegmentsFor(Radius) * FMath::Abs(SweepDegrees) / 360.f));
	auto PointAt = [&Centre, Radius](float Degrees)
	{
		const float Angle = FMath::DegreesToRadians(Degrees);
		return Centre + FVector2D(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius);
	};
	FVector2D Previous = PointAt(FromDegrees);
	for (int32 Step = 1; Step <= Segments; ++Step)
	{
		const FVector2D Next = PointAt(FromDegrees + SweepDegrees * Step / Segments);
		AddShapeTri(Centre, Previous, Next, WedgeColor);
		Previous = Next;
	}
	FlushShapes();
}

void ASnorkelerHUD::BuildRoundedRectPoints(float RectLeft, float RectTop, float RectWidth, float RectHeight, float Radius, int32 CornerSegments, TArray<FVector2D>& OutPoints) const
{
	OutPoints.Reset();
	const float CornerRadius = FMath::Clamp(Radius, 0.f, FMath::Min(RectWidth, RectHeight) * 0.5f);
	const int32 Segments = FMath::Max(1, CornerSegments);
	// Corner centres clockwise from the top-left, with the angle each corner's quarter starts at (screen
	// space: 180 = left, 270 = up).
	const FVector2D Centres[4] =
	{
		FVector2D(RectLeft + CornerRadius, RectTop + CornerRadius),
		FVector2D(RectLeft + RectWidth - CornerRadius, RectTop + CornerRadius),
		FVector2D(RectLeft + RectWidth - CornerRadius, RectTop + RectHeight - CornerRadius),
		FVector2D(RectLeft + CornerRadius, RectTop + RectHeight - CornerRadius),
	};
	for (int32 Corner = 0; Corner < 4; ++Corner)
	{
		const float StartAngle = UE_PI + Corner * 0.5f * UE_PI;
		for (int32 Step = 0; Step <= Segments; ++Step)
		{
			const float Angle = StartAngle + 0.5f * UE_PI * Step / Segments;
			OutPoints.Add(Centres[Corner] + FVector2D(FMath::Cos(Angle) * CornerRadius, FMath::Sin(Angle) * CornerRadius));
		}
	}
}

void ASnorkelerHUD::DrawPlate(float PlateLeft, float PlateTop, float PlateWidth, float PlateHeight, float Radius, const FLinearColor& PlateColor)
{
	if (PlateWidth <= 0.f || PlateHeight <= 0.f || PlateColor.A <= 0.f) { return; }
	TArray<FVector2D> Points;
	BuildRoundedRectPoints(PlateLeft, PlateTop, PlateWidth, PlateHeight, Radius, FMath::Clamp(FMath::CeilToInt(Radius * 0.35f), 2, 16), Points);
	// Convex, so a fan from the centre covers it exactly.
	const FVector2D Middle(PlateLeft + PlateWidth * 0.5f, PlateTop + PlateHeight * 0.5f);
	for (int32 Index = 0; Index < Points.Num(); ++Index)
	{
		AddShapeTri(Middle, Points[Index], Points[(Index + 1) % Points.Num()], PlateColor);
	}
	FlushShapes();
}

void ASnorkelerHUD::DrawPlateOutline(float PlateLeft, float PlateTop, float PlateWidth, float PlateHeight, float Radius, float Thickness, const FLinearColor& LineColor)
{
	if (PlateWidth <= 0.f || PlateHeight <= 0.f || LineColor.A <= 0.f) { return; }
	const float Line = FMath::Clamp(Thickness, 0.5f, FMath::Min(PlateWidth, PlateHeight) * 0.5f);
	const int32 CornerSegments = FMath::Clamp(FMath::CeilToInt(Radius * 0.35f), 2, 16);
	TArray<FVector2D> OuterPoints;
	TArray<FVector2D> InnerPoints;
	BuildRoundedRectPoints(PlateLeft, PlateTop, PlateWidth, PlateHeight, Radius, CornerSegments, OuterPoints);
	BuildRoundedRectPoints(PlateLeft + Line, PlateTop + Line, PlateWidth - Line * 2.f, PlateHeight - Line * 2.f,
		FMath::Max(0.f, Radius - Line), CornerSegments, InnerPoints);
	const int32 Count = FMath::Min(OuterPoints.Num(), InnerPoints.Num());
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const int32 Next = (Index + 1) % Count;
		AddShapeTri(OuterPoints[Index], OuterPoints[Next], InnerPoints[Next], LineColor);
		AddShapeTri(OuterPoints[Index], InnerPoints[Next], InnerPoints[Index], LineColor);
	}
	FlushShapes();
}

void ASnorkelerHUD::DrawThickLine(const FVector2D& From, const FVector2D& To, float Thickness, const FLinearColor& LineColor)
{
	const FVector2D Along = To - From;
	if (Along.IsNearlyZero() || LineColor.A <= 0.f) { return; }
	const FVector2D Across = FVector2D(-Along.Y, Along.X).GetSafeNormal() * FMath::Max(0.5f, Thickness * 0.5f);
	AddShapeTri(From + Across, To + Across, To - Across, LineColor);
	AddShapeTri(From + Across, To - Across, From - Across, LineColor);
	FlushShapes();
}

void ASnorkelerHUD::DrawChevron(const FVector2D& Centre, const FVector2D& Direction, float HalfSize, float Thickness, const FLinearColor& ChevronColor)
{
	const FVector2D Forward = Direction.GetSafeNormal();
	if (Forward.IsNearlyZero()) { return; }
	const FVector2D Side(-Forward.Y, Forward.X);
	const FVector2D Tip = Centre + Forward * (HalfSize * 0.5f);
	const FVector2D Back = Centre - Forward * (HalfSize * 0.5f);
	// Each arm runs a little past the tip so the two meet in a closed point.
	const FVector2D Overrun = Forward * (Thickness * 0.35f);
	DrawThickLine(Back + Side * HalfSize, Tip + Overrun, Thickness, ChevronColor);
	DrawThickLine(Back - Side * HalfSize, Tip + Overrun, Thickness, ChevronColor);
}

void ASnorkelerHUD::DrawTeamPip(const FVector2D& Centre, float Radius, bool bWhiteTeam, bool bYou)
{
	if (bYou)
	{
		DrawRing(Centre, Radius + Pt(2.f), Pt(2.f), UiAccentColor);
	}
	if (bWhiteTeam)
	{
		DrawDisc(Centre, Radius, UiTextColor);
	}
	else
	{
		DrawDisc(Centre, Radius, FLinearColor(FColor(11, 17, 22)));
		DrawRing(Centre, Radius - Pt(0.75f), Pt(1.5f), FLinearColor(FColor(125, 151, 166)));
	}
}

void ASnorkelerHUD::DrawPill(const FString& Text, float RightX, float TopY)
{
	const float TextW = static_cast<float>(MeasureUiText(Text, 11.f, true).X);
	const float PillH = Pt(19.f);
	const float PillW = TextW + Pt(14.f);
	DrawPlate(RightX - PillW, TopY, PillW, PillH, PillH * 0.5f, UiAccentColor);
	DrawUiText(Text, RightX - PillW * 0.5f, TopY + PillH * 0.5f, 11.f, true, UiOnAccentColor, 0.5f, 0.5f);
}
