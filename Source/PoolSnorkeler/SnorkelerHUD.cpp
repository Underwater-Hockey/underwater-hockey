#include "SnorkelerHUD.h"
#include "PoolSnorkeler.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerCameraRig.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerLocalization.h"
#include "SnorkelerAIController.h"
#include "SnorkelerPlayerController.h"
#include "SnorkelerPlayerProfile.h"
#include "SnorkelerVenue.h"
#include "UwhDeckRefereeStation.h"
#include "BreathComponent.h"
#include "UwhTypes.h"

#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "UwhPlaybook.h"
#include "UwhPlaybookSubsystem.h"
#include "UwhReplaySubsystem.h"

#include "GameFramework/PlayerController.h"

#include "Components/SceneComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineFontServices.h"
#include "Fonts/FontMeasure.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"

// ---------------------------------------------------------------------------
// Coach overlay switches (docs/coach_mode.md "Part 2"). File scope and distinctively named: UBT
// unity-builds the module into one translation unit, so a short name here would collide with
// another .cpp's. Polled on every draw, so they take effect live from the PIE console.
// ---------------------------------------------------------------------------
static TAutoConsoleVariable<int32> CVarSnorkelerHudHide(
	TEXT("snorkeler.HudHide"),
	0,
	TEXT("1 hides the whole canvas HUD (score, gauges, touch controls, menu) for clean art captures\n")
	TEXT("(docs/app_store_assets.md 5.2). Never for store screenshots: those show the HUD."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerCoachOverlay(
	TEXT("snorkeler.CoachOverlay"),
	-1,
	TEXT("Coach-mode HUD overlay (play name, caption, clock, labels, intent lines, expectations).\n")
	TEXT("  -1: automatic - on whenever a play is loaded for either team (default)\n")
	TEXT("   0: off\n")
	TEXT("   1: on whenever the playbook subsystem exists, play or no play"),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerCoachLabels(
	TEXT("snorkeler.CoachLabels"),
	1,
	TEXT("Position label floating over every swimmer while the coach overlay is up. 0 = off."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarSnorkelerCoachGhost(
	TEXT("snorkeler.CoachGhost"),
	1,
	TEXT("Dashed whiteboard preview of the first phase, drawn while a play is loaded but not yet\n")
	TEXT("started (before Coach.Run). 0 = off."),
	ECVF_Default);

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
		case EUwhGameSetup::Coach:       return SnkText(ESnorkelerText::SetupCoach);
		default:                         return TEXT("");
		}
	}

	/** The skull joint a coach label is anchored to. ASnorkelerCharacter::HeadGear is protected and
	    this class is not a friend, so it is found by name instead of by a getter - it is a
	    CreateDefaultSubobject, so the name is exact and never uniquified, and iterating the
	    component set allocates nothing. Null for a pawn whose body failed to build (the engine shape
	    assets are soft-referenced), which the caller falls back from. */
	const USceneComponent* SnorkelerHudFindSkull(const ASnorkelerCharacter* Swimmer)
	{
		if (!Swimmer) { return nullptr; }
		static const FName SkullName(TEXT("HeadGear"));
		for (UActorComponent* Component : Swimmer->GetComponents())
		{
			if (Component && Component->GetFName() == SkullName)
			{
				return Cast<USceneComponent>(Component);
			}
		}
		return nullptr;
	}

	/** Which breath rule the play put in force, for the status line. docs/coach_mode.md calls this
	    out explicitly: "the HUD always shows which is on", because `generous` silently doubles the
	    lungs and a coach watching a pattern work needs to know that is why. */
	const TCHAR* SnorkelerHudBreathModeName(EUwhBreathMode Mode)
	{
		switch (Mode)
		{
		case EUwhBreathMode::Generous: return TEXT("breath generous");
		case EUwhBreathMode::Off:      return TEXT("breath off");
		case EUwhBreathMode::Real:
		default:                       return TEXT("");
		}
	}

	/** The other side's behaviour when it is a set of cones rather than a team. */
	const TCHAR* SnorkelerHudTeamModeName(EUwhOpponentMode Mode)
	{
		switch (Mode)
		{
		case EUwhOpponentMode::Static:   return TEXT("them: static");
		case EUwhOpponentMode::Passive:  return TEXT("them: passive");
		case EUwhOpponentMode::Scripted: return TEXT("them: scripted");
		case EUwhOpponentMode::Default:
		default:                         return TEXT("");
		}
	}

	/** The position a resolved rule belongs to, read out of its id. FALLBACK ONLY: the subsystem
	    fills FUwhResolvedAction::Position, and that is what the caller prefers. This exists for an
	    action that arrives without it. The loader's default id is "<phase>/<POS>#<n>"
	    (UwhPlaybook.cpp), so the segment after the last '/' and before '#' is the position key -
	    unless the rule is under the "*" catch-all or names itself with "id", in which case nothing
	    matches a position name and the caller falls back to "YOU". */
	FString SnorkelerHudPositionFromRuleId(const FString& RuleId)
	{
		FString Tail = RuleId;
		int32 Slash = INDEX_NONE;
		if (Tail.FindLastChar(TEXT('/'), Slash)) { Tail = Tail.Mid(Slash + 1); }
		int32 Hash = INDEX_NONE;
		if (Tail.FindChar(TEXT('#'), Hash)) { Tail = Tail.Left(Hash); }

		EUwhPosition Parsed = EUwhPosition::LF;
		return UwhPositionFromName(Tail, Parsed) ? Tail : FString();
	}

	/** A rule that named itself ("id": "hold_off_the_far_wall") is the coach's own words, so it is
	    worth putting on screen next to the verb; a generated "<phase>/<POS>#2" is not. Returns the
	    prettified custom name, or an empty string for a generated id. */
	FString SnorkelerHudRuleLabel(const FString& RuleId)
	{
		FString Tail = RuleId;
		int32 Slash = INDEX_NONE;
		if (Tail.FindLastChar(TEXT('/'), Slash)) { Tail = Tail.Mid(Slash + 1); }
		if (Tail.IsEmpty() || Tail.Contains(TEXT("#"))) { return FString(); }
		return Tail.Replace(TEXT("_"), TEXT(" "));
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

	if (CVarSnorkelerHudHide.GetValueOnGameThread() > 0) { return; }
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
	bPhotoSession = SnorkelerPC && SnorkelerPC->IsPhotoSession();
	if (SnorkelerPC && SnorkelerPC->GetMenuState().bOpen)
	{
		if (ASnorkelerPlayerController* MutPC = Cast<ASnorkelerPlayerController>(PlayerOwner))
		{
			MutPC->ReplayScrubRect = FBox2D(ForceInit);
			MutPC->ReplayEventBtnRect = FBox2D(ForceInit);
			MutPC->ReplayLeaveBtnRect = FBox2D(ForceInit);
			MutPC->CoachEditBtnRect = FBox2D(ForceInit);
		}
		DrawSetupMenu(SnorkelerPC->GetMenuState());
		return;
	}
	if (ASnorkelerPlayerController* MutPC = Cast<ASnorkelerPlayerController>(PlayerOwner); MutPC && MutPC->IsScenarioEditorOpen())
	{
		MutPC->ReplayScrubRect = FBox2D(ForceInit);
		MutPC->ReplayEventBtnRect = FBox2D(ForceInit);
		MutPC->ReplayLeaveBtnRect = FBox2D(ForceInit);
		MutPC->CoachEditBtnRect = FBox2D(ForceInit);
		UFont* EdFont = UiFont ? UiFont.Get() : (GEngine ? GEngine->GetLargeFont() : nullptr);
		const FSnorkelerSafeArea FullSafe = ASnorkelerPlayerController::GetUiSafeArea(
			FMath::RoundToInt(ViewportFullX), FMath::RoundToInt(ViewportFullY));
		MutPC->GetScenarioEditor().Draw(MutPC, Canvas, EdFont, CanvasOrigin, ViewportFullX, ViewportFullY,
			PointScale, FullSafe.Left, FullSafe.Top, FullSafe.Right, FullSafe.Bottom);
		return;
	}

	const FSnorkelerTouchState* TouchState = (SnorkelerPC && SnorkelerPC->GetTouchState().bEnabled) ? &SnorkelerPC->GetTouchState() : nullptr;
	const ASnorkelerCharacter* Swimmer = PlayerOwner ? Cast<ASnorkelerCharacter>(PlayerOwner->GetPawn()) : nullptr;
	const ASnorkelerCameraRigPawn* Rig = PlayerOwner ? Cast<ASnorkelerCameraRigPawn>(PlayerOwner->GetPawn()) : nullptr;

	const bool bReplayActive = GM->IsReplayPlayback();
	if (!bReplayActive) { DrawScorePlate(*GM); }
	// Coach overlay (docs/coach_mode.md "Part 2"), under the player's own readouts: these are annotations
	// on the world (labels over swimmers, lines on the floor), so the gauges and the touch buttons stay on
	// top of them. Returns at once when no play is loaded, i.e. in an ordinary match. Its tunables are
	// quoted in reference pixels at 1280x720, hence its own scale rather than PointScale.
	{
		const float CoachUiScale = FMath::Clamp(FMath::Min(Canvas->ClipX / 1280.f, Canvas->ClipY / 720.f), 0.5f, 4.f);
		bCoachExpectOnLeft = TouchState && TouchState->bCoachControls;
		DrawCoachOverlay(GEngine ? GEngine->GetLargeFont() : nullptr, CoachUiScale);
		DrawReplayOverlay(GEngine ? GEngine->GetLargeFont() : nullptr, CoachUiScale);
	}
	if (ASnorkelerPlayerController* MutPC = Cast<ASnorkelerPlayerController>(PlayerOwner))
	{
		MutPC->CoachEditBtnRect = FBox2D(ForceInit);
		if (MutPC->IsCoachPlayFromEditor() && MutPC->IsCoachCameraActive() && !bReplayActive)
		{
			const float EditW = Pt(92.f);
			const float EditH = Pt(44.f);
			const float EditX = Canvas->ClipX - SafeAreaRight - Pt(8.f) - EditW;
			const float EditY = SafeAreaTop + Pt(8.f);
			DrawRect(FLinearColor(0.10f, 0.36f, 0.52f, 0.92f), EditX, EditY, EditW, EditH);
			DrawUiText(FitUiText(SnkText(ESnorkelerText::CoachEdit), 12.f, true, EditW - Pt(10.f)),
				EditX + EditW * 0.5f, EditY + EditH * 0.5f, 12.f, true, UiTextColor, 0.5f, 0.5f, true);
			MutPC->CoachEditBtnRect = FBox2D(FVector2D(EditX, EditY) + CanvasOrigin, FVector2D(EditX + EditW, EditY + EditH) + CanvasOrigin);
		}
	}
	// Coach camera on a desktop (docs/coach_mode.md "In the app"): the keys for the coach row, along the bottom,
	// only when there is no touch row to explain itself.
	if (!TouchState && SnorkelerPC && SnorkelerPC->IsCoachCameraActive())
	{
		const float HintW = Canvas->ClipX - SafeAreaLeft - SafeAreaRight - Pt(16.f);
		const UUwhReplaySubsystem* ReplayHints = UUwhReplaySubsystem::Get(World);
		const ESnorkelerText HintKey = (ReplayHints && ReplayHints->IsPlaybackActive()) ? ESnorkelerText::HudReplayKeyHints : ESnorkelerText::HudCoachKeyHints;
		const FString Hints = FitUiText(SnkText(HintKey), 11.f, false, HintW);
		DrawUiText(Hints, Canvas->ClipX * 0.5f, Canvas->ClipY - SafeAreaBottom - Pt(4.f), 11.f, false,
			SnorkelerHudFade(UiTextColor, 0.8f), 0.5f, 1.f, true);
	}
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
	if (!bReplayActive) { DrawBanners(*GM, *World); }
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

	ViewportFullX = static_cast<float>(FullX);
	ViewportFullY = static_cast<float>(FullY);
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
	// The speed the world is actually running at (the saved GAME SPEED, or a coach play's own speed while one
	// owns the dilation), so the caption can never disagree with the picture.
	const float GameSpeed = UGameplayStatics::GetGlobalTimeDilation(this);
	const bool bOffSpeed = !FMath::IsNearlyEqual(GameSpeed, 1.f, 0.001f) && !bPhotoSession;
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
	if (const AUwhDeckRefereeStation* Station = bPhotoSession ? nullptr : GM.GetSignalStation())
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
	if (PlayFlashSeconds > 0.f && !bPhotoSession)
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
	const ASnorkelerGameMode* RigGM = GetWorld() ? GetWorld()->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const float PoolMinX = RigGM ? static_cast<float>(RigGM->GetPoolBounds().Min.X) : 0.f;
	struct FRigReadout { const TCHAR* Label; FString Value; };
	const FRigReadout Readouts[] =
	{
		{ SnkText(ESnorkelerText::HudRigBelt), FString::Printf(TEXT("%.1f m"), (Status.BeltX - PoolMinX) / 100.f) },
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
		return BandRight - FMath::Clamp((WorldX - Status.PoolMinX) / PoolLength, 0.f, 1.f) * BandW;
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
		case ESnorkelerTouchButton::Ref:
			// The Ref Desk (docs/tournament_manager.md). "REF" is the sport's own word, so it is not translated.
			DrawUiText(FitUiText(TEXT("REF"), 13.f, true, LabelMaxW), CentreX, CentreY, 13.f, true, Ink, 0.5f, 0.5f);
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
		// ---- the coach row (docs/coach_mode.md "In the app"): an icon above a small word, like DIVE / RISE.
		case ESnorkelerTouchButton::CoachPlay:
		{
			const float IconY = CentreY - Pt(6.f);
			if (State.bCoachRunning)
			{
				// Two bars: pressing it pauses.
				DrawPlate(CentreX - Pt(7.f), IconY - Pt(8.f), Pt(5.f), Pt(16.f), Pt(1.5f), Ink);
				DrawPlate(CentreX + Pt(2.f), IconY - Pt(8.f), Pt(5.f), Pt(16.f), Pt(1.5f), Ink);
			}
			else
			{
				// A triangle pointing right: pressing it plays (or replays a play that is over).
				AddShapeTri(FVector2D(CentreX - Pt(6.f), IconY - Pt(9.f)), FVector2D(CentreX + Pt(9.f), IconY),
					FVector2D(CentreX - Pt(6.f), IconY + Pt(9.f)), Ink);
				FlushShapes();
			}
			const FString PlayWord(SnkText(State.bCoachRunning ? ESnorkelerText::TouchCoachPause : ESnorkelerText::TouchCoachPlay));
			DrawUiText(FitUiText(PlayWord, 11.f, true, LabelMaxW), CentreX, CentreY + Pt(13.f), 11.f, true, Ink, 0.5f, 0.5f);
			break;
		}
		case ESnorkelerTouchButton::CoachNext:
		{
			// A skip-forward: a small triangle into a bar.
			const float IconY = CentreY - Pt(6.f);
			AddShapeTri(FVector2D(CentreX - Pt(7.f), IconY - Pt(7.f)), FVector2D(CentreX + Pt(3.f), IconY),
				FVector2D(CentreX - Pt(7.f), IconY + Pt(7.f)), Ink);
			FlushShapes();
			DrawPlate(CentreX + Pt(4.f), IconY - Pt(7.f), Pt(3.f), Pt(14.f), Pt(1.f), Ink);
			DrawUiText(FitUiText(SnkText(ESnorkelerText::TouchCoachNext), 11.f, true, LabelMaxW), CentreX, CentreY + Pt(10.f), 11.f, true, Ink, 0.5f, 0.5f);
			break;
		}
		case ESnorkelerTouchButton::CoachReplay:
		{
			// A circular arrow: three quarters of a ring with a chevron on its open end.
			const FVector2D IconCentre(CentreX, CentreY - Pt(6.f));
			DrawArcBetween(IconCentre, Pt(6.5f), Pt(2.25f), -60.f, 210.f, Ink);
			DrawChevron(IconCentre + FVector2D(Pt(3.5f), -Pt(6.f)), FVector2D(1.0, 0.35), Pt(3.5f), Pt(2.f), Ink);
			const FString ReplayWord(SnkText(ESnorkelerText::TouchCoachReplay));
			const float ReplayPt = FitUiTextSize(ReplayWord, 11.f, 8.5f, true, LabelMaxW);
			DrawUiText(FitUiText(ReplayWord, ReplayPt, true, LabelMaxW), CentreX, CentreY + Pt(10.f), ReplayPt, true, Ink, 0.5f, 0.5f);
			break;
		}
		case ESnorkelerTouchButton::CoachSpeed:
		{
			// The speed itself is the icon: "x0.5".
			const float Speed = State.CoachSpeed;
			const FString SpeedWord = FMath::IsNearlyEqual(Speed, FMath::RoundToFloat(Speed), 0.01f)
				? FString::Printf(TEXT("x%d"), FMath::RoundToInt(Speed))
				: FString::Printf(TEXT("x%.2g"), Speed);
			const float SpeedPt = FitUiTextSize(SpeedWord, 15.f, 11.f, true, LabelMaxW);
			DrawUiText(FitUiText(SpeedWord, SpeedPt, true, LabelMaxW), CentreX, CentreY - Pt(5.f), SpeedPt, true, Ink, 0.5f, 0.5f);
			DrawUiText(FitUiText(SnkText(ESnorkelerText::TouchCoachSpeed), 11.f, false, LabelMaxW), CentreX, CentreY + Pt(10.f), 11.f, false, Ink, 0.5f, 0.5f);
			break;
		}
		case ESnorkelerTouchButton::CoachCamera:
		{
			// The same camera body as VIEW, with the mode it is in underneath.
			DrawPlateOutline(CentreX - Pt(8.f), CentreY - Pt(12.f), Pt(16.f), Pt(10.f), Pt(2.5f), Pt(2.f), Ink);
			DrawRing(FVector2D(CentreX, CentreY - Pt(7.f)), Pt(2.25f), Pt(1.75f), Ink);
			const FString CamWord(SnkText(State.bCoachFollowCam ? ESnorkelerText::TouchCoachCamFollow : ESnorkelerText::TouchCoachCamTop));
			DrawUiText(FitUiText(CamWord, 11.f, true, LabelMaxW), CentreX, CentreY + Pt(10.f), 11.f, true, Ink, 0.5f, 0.5f);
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
	// Dim the whole screen, safe-zone margins included: the canvas origin is inset by the left / top
	// insets, and the bottom / right insets are not the same size (on a phone in landscape the top inset
	// is 0 and the bottom one is the home indicator), so the rectangle runs from behind the origin to the
	// whole viewport (ViewportFullX / Y from the player's viewport: UCanvas::ApplySafeZoneTransform shrinks
	// the canvas's own SizeX / SizeY as well as ClipX / ClipY), plus a margin. Symmetric insets left the
	// home-indicator strip undimmed on the phone.
	const float OriginX = static_cast<float>(CanvasOrigin.X);
	const float OriginY = static_cast<float>(CanvasOrigin.Y);
	const float FullW = FMath::Max(ViewportFullX, Canvas->ClipX + OriginX * 2.f);
	const float FullH = FMath::Max(ViewportFullY, Canvas->ClipY + OriginY * 2.f);
	DrawRect(MenuDimColor, -OriginX - 4.f, -OriginY - 4.f, FullW + 8.f, FullH + 8.f);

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
	// Gamepad focus: a chalk ring just outside the focused item (the yellow outline already means "current").
	if (Menu.Items.IsValidIndex(Menu.FocusIndex))
	{
		const FSnorkelerMenuItem& Focus = Menu.Items[Menu.FocusIndex];
		const FVector2D FocusCentre = Focus.Centre - CanvasOrigin;
		const float RingW = static_cast<float>(Focus.HalfSize.X) * 2.f + Pt(8.f);
		const float RingH = static_cast<float>(Focus.HalfSize.Y) * 2.f + Pt(8.f);
		DrawPlateOutline(static_cast<float>(FocusCentre.X) - RingW * 0.5f, static_cast<float>(FocusCentre.Y) - RingH * 0.5f,
			RingW, RingH, FMath::Min(Pt(14.f), RingH * 0.5f), Pt(3.f), UiTextColor);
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
		const float ContentW = ItemW - Inset * 2.f;

		// Team pips along the bottom: the player's side first (the first pip is "you"), "v", the other side.
		// A 6 v 6 row is wider than a phone's tile, so the pips and their gaps shrink together until the row
		// fits, and a caption that no longer fits beside them moves up onto its own line.
		const int32 PipTotal = Item.PipsOwnTeam + Item.PipsOtherTeam;
		const float BottomRowY = ItemTop + ItemH - Pt(18.f) - Pt(5.5f);
		const float CaptionW = Item.PipsCaption.IsEmpty() ? 0.f : static_cast<float>(MeasureUiText(Item.PipsCaption, 11.f, false).X);
		float PipRadius = Pt((PipTotal > 6) ? 4.f : 5.5f);
		float PipGap = Pt((PipTotal > 6) ? 4.f : 5.f);
		float PipRowW = 0.f;
		const float PipRowLeft = ItemLeft + Inset + Pt(2.f);
		const float PipRowMaxW = ContentW - Pt(2.f);
		const float VersusW = (Item.PipsOtherTeam > 0) ? static_cast<float>(MeasureUiText(SnkText(ESnorkelerText::Versus), 11.f, false).X) + Pt(7.f) : 0.f;
		if (PipTotal > 0)
		{
			const float PipsW = PipTotal * (PipRadius * 2.f + PipGap) - PipGap;
			const float Squeeze = FMath::Clamp((PipRowMaxW - VersusW) / FMath::Max(PipsW, 1.f), 0.4f, 1.f);
			PipRadius *= Squeeze;
			PipGap *= Squeeze;
			PipRowW = PipTotal * (PipRadius * 2.f + PipGap) - PipGap + VersusW;
		}
		const bool bCaptionBesidePips = !Item.PipsCaption.IsEmpty()
			&& (PipTotal == 0 || PipRowW + Pt(6.f) + CaptionW <= PipRowMaxW);
		const bool bCaptionAbovePips = !Item.PipsCaption.IsEmpty() && !bCaptionBesidePips;
		const float CaptionAboveY = BottomRowY - Pt(5.5f) - Pt(11.f * SnorkelerHudLineHeight * 0.5f) - Pt(4.f);

		// The description takes every line the tile has room for above the bottom row, so "You and two
		// teammates against three" is not cut short while the tile below it sits empty.
		float DetailBottom = ItemTop + ItemH - Pt(12.f);
		if (PipTotal > 0 || !Item.PipsCaption.IsEmpty())
		{
			DetailBottom = (bCaptionAbovePips ? CaptionAboveY - Pt(11.f * SnorkelerHudLineHeight * 0.5f) : BottomRowY - Pt(5.5f)) - Pt(6.f);
		}
		const float DetailLineStep = Pt(13.f * SnorkelerHudLineHeight * 0.95f);
		const int32 DetailLines = FMath::Clamp(FMath::FloorToInt((DetailBottom - DetailTop) / DetailLineStep), 1, 4);
		DrawWrappedUiText(Item.Detail, ItemLeft + Inset, DetailTop, ContentW, 13.f, false, UiSecondaryTextColor, DetailLines);

		if (PipTotal > 0)
		{
			const float PipY = BottomRowY;
			float CursorX = PipRowLeft;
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
			if (bCaptionBesidePips)
			{
				DrawUiText(Item.PipsCaption, CursorX + Pt(2.f), PipY, 11.f, false, UiSecondaryTextColor, 0.f, 0.5f);
			}
		}
		else if (bCaptionBesidePips)
		{
			// No pips (COACH: the play decides the line-up): the caption alone, where the pips would start.
			DrawUiText(FitUiText(Item.PipsCaption, 11.f, false, ContentW), ItemLeft + Inset, BottomRowY, 11.f, false, UiSecondaryTextColor, 0.f, 0.5f);
		}
		if (bCaptionAbovePips)
		{
			DrawUiText(FitUiText(Item.PipsCaption, 11.f, false, ContentW), ItemLeft + Inset, CaptionAboveY, 11.f, false, UiSecondaryTextColor, 0.f, 0.5f);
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
			static const FVenueBand NightBands[] = { { 0.f, 0.42f, FColor(14, 28, 66) }, { 0.42f, 0.56f, FColor(225, 176, 86) }, { 0.56f, 1.f, FColor(38, 175, 206) } };
			static const FVenueBand NatatoriumBands[] = { { 0.f, 0.30f, FColor(186, 208, 224) }, { 0.30f, 0.46f, FColor(18, 42, 92) }, { 0.46f, 0.54f, FColor(224, 168, 44) }, { 0.54f, 1.f, FColor(42, 166, 198) } };
			const EUwhVenue TileVenue = static_cast<EUwhVenue>(Item.ArtValue);
			const FVenueBand* Bands = OutdoorBands;
			int32 BandCount = UE_ARRAY_COUNT(OutdoorBands);
			if (TileVenue == EUwhVenue::Indoor) { Bands = IndoorBands; BandCount = UE_ARRAY_COUNT(IndoorBands); }
			else if (TileVenue == EUwhVenue::Beach) { Bands = BeachBands; BandCount = UE_ARRAY_COUNT(BeachBands); }
			else if (TileVenue == EUwhVenue::Night) { Bands = NightBands; BandCount = UE_ARRAY_COUNT(NightBands); }
			else if (TileVenue == EUwhVenue::Natatorium) { Bands = NatatoriumBands; BandCount = UE_ARRAY_COUNT(NatatoriumBands); }

			const float SwatchInset = Pt(5.f);
			const float VenueInset = Pt(6.f);
			const float VenueTextW = ItemW - VenueInset * 2.f;
			const float SwatchH = ItemH * 0.45f - SwatchInset;
			for (int32 Band = 0; Band < BandCount; ++Band)
			{
				DrawRect(FLinearColor(Bands[Band].BandColor), ItemLeft + SwatchInset, ItemTop + SwatchInset + SwatchH * Bands[Band].From,
					ItemW - SwatchInset * 2.f, SwatchH * (Bands[Band].To - Bands[Band].From));
			}
			const float TextTop = ItemTop + ItemH * 0.45f + Pt(6.f);
			const float VenueLabelPt = FitUiTextSize(Item.Label, 15.f, 10.f, true, VenueTextW);
			const float VenueDetailPt = FitUiTextSize(Item.Detail, 11.5f, 9.f, false, VenueTextW);
			DrawUiText(FitUiText(Item.Label, VenueLabelPt, true, VenueTextW), ItemLeft + VenueInset, TextTop, VenueLabelPt, true, UiTextColor);
			DrawUiText(FitUiText(Item.Detail, VenueDetailPt, false, VenueTextW), ItemLeft + VenueInset, TextTop + Pt(VenueLabelPt * SnorkelerHudLineHeight) + Pt(2.f), VenueDetailPt, false, UiSecondaryTextColor);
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
		// Label over the value on the left, then the track: filled in the accent between SliderAnchorValue
		// and the value, labelled marks along the track, and the thumb on top.
		DrawPlate(ItemLeft, ItemTop, ItemW, ItemH, Corner, UiTileColor);
		const float Inset = Pt(14.f);
		const float TrackLeft = Item.SliderTrackLeft - static_cast<float>(CanvasOrigin.X);
		const float TrackRight = Item.SliderTrackRight - static_cast<float>(CanvasOrigin.X);
		const float LabelMaxW = FMath::Max(Pt(40.f), TrackLeft - Pt(14.f) - (ItemLeft + Inset));
		DrawUiText(FitUiText(Item.Label, 11.f, true, LabelMaxW), ItemLeft + Inset, CentreY - Pt(10.f), 11.f, true, UiSecondaryTextColor, 0.f, 0.5f);
		const FString ValueStr = Item.SliderValueText.IsEmpty()
			? FString::Printf(TEXT("x%.2f"), Item.SliderValue)
			: Item.SliderValueText;
		const float ValuePt = FitUiTextSize(ValueStr, 17.f, 13.f, true, LabelMaxW);
		const FVector2D ValueSize = DrawUiText(FitUiText(ValueStr, ValuePt, true, LabelMaxW), ItemLeft + Inset, CentreY + Pt(8.f), ValuePt, true,
			Item.bCurrent ? UiAccentColor : UiTextColor, 0.f, 0.5f);
		const float WordLeft = ItemLeft + Inset + static_cast<float>(ValueSize.X) + Pt(6.f);
		const float WordW = TrackLeft - Pt(22.f) - WordLeft;
		if (!Item.Detail.IsEmpty() && WordW > Pt(20.f))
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
			const float AnchorX = TrackX(Item.SliderAnchorValue);
			const float ThumbX = TrackX(Item.SliderValue);
			if (FMath::Abs(ThumbX - AnchorX) > 1.f)
			{
				DrawPlate(FMath::Min(ThumbX, AnchorX), TrackY - TrackThickness * 0.5f, FMath::Abs(ThumbX - AnchorX), TrackThickness,
					TrackThickness * 0.5f, UiAccentColor);
			}
			if (Item.SliderMarkLabels.Num() >= 2)
			{
				const int32 LastIdx = Item.SliderMarkLabels.Num() - 1;
				const float StepW = (TrackRight - TrackLeft) / static_cast<float>(LastIdx);
				for (int32 Mark = 0; Mark <= LastIdx; ++Mark)
				{
					const float Frac = static_cast<float>(Mark) / static_cast<float>(LastIdx);
					const float MarkX = FMath::Lerp(TrackLeft, TrackRight, Frac);
					const float MarkVal = FMath::Lerp(Item.SliderMin, Item.SliderMax, Frac);
					const bool bSelectedMark = FMath::IsNearlyEqual(MarkVal, Item.SliderValue, 0.01f);
					const FLinearColor MarkColor = bSelectedMark ? UiTextColor : UiSecondaryTextColor;
					DrawDisc(FVector2D(MarkX, TrackY), Pt(bSelectedMark ? 3.f : 2.f), MarkColor);
					const float AlignX = (Mark == 0) ? 0.f : ((Mark == LastIdx) ? 1.f : 0.5f);
					const float MarkMaxW = FMath::Max(Pt(28.f), StepW * 0.92f);
					DrawUiText(FitUiText(Item.SliderMarkLabels[Mark], 11.f, bSelectedMark, MarkMaxW),
						MarkX, CentreY + Pt(14.f), 11.f, bSelectedMark, MarkColor, AlignX, 0.5f);
				}
			}
			else if (Item.SliderMarkStep > 0.f)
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

#if !UE_BUILD_SHIPPING
float ASnorkelerHUD::MeasureUiTextWidthForTest(const FString& Text, float SizePt, bool bBold) const
{
	return static_cast<float>(MeasureUiText(Text, SizePt, bBold).X);
}

float ASnorkelerHUD::GetVenueTileTextWidthForTest(float TileWidthPx) const
{
	return TileWidthPx - Pt(6.f) * 2.f;
}
#endif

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
	if (Forward.IsNearlyZero() || HalfSize <= 0.f || ChevronColor.A <= 0.f) { return; }
	const FVector2D Side(-Forward.Y, Forward.X);
	const FVector2D Tip = Centre + Forward * (HalfSize * 0.5f);
	const FVector2D Back = Centre - Forward * (HalfSize * 0.5f);
	const float Half = FMath::Max(0.5f, Thickness * 0.5f);

	// One triangle list whose triangles only share edges, like every other shape here. It used to be two
	// DrawThickLine arms that overlapped past the tip, which doubled a translucent colour there (the
	// DIVE / RISE chevrons dimmed on auto-pilot showed a bright dot at the point). The arms now meet
	// in a mitre on the axis: both edges of each arm, offset by Half, cross the axis at
	// Tip +/- Forward * Half / sin(angle between the arm and the axis).
	const FVector2D ArmA = Back + Side * HalfSize;
	const FVector2D ArmB = Back - Side * HalfSize;
	const FVector2D AlongA = (Tip - ArmA).GetSafeNormal();
	const float SinToAxis = FMath::Max(0.2f, static_cast<float>(FMath::Abs(FVector2D::CrossProduct(AlongA, Forward))));
	const FVector2D MitreOuter = Tip + Forward * (Half / SinToAxis);
	const FVector2D MitreInner = Tip - Forward * (Half / SinToAxis);

	auto AddArm = [&](const FVector2D& Start)
	{
		const FVector2D Along = (Tip - Start).GetSafeNormal();
		FVector2D Normal(-Along.Y, Along.X);
		// Pair each end of the arm with the mitre point on the same edge.
		if (FVector2D::DotProduct(MitreOuter - Tip, Normal) < 0.0) { Normal = -Normal; }
		const FVector2D StartOuter = Start + Normal * Half;
		const FVector2D StartInner = Start - Normal * Half;
		AddShapeTri(StartOuter, MitreOuter, MitreInner, ChevronColor);
		AddShapeTri(StartOuter, MitreInner, StartInner, ChevronColor);
	};
	AddArm(ArmA);
	AddArm(ArmB);
	FlushShapes();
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
// ---------------------------------------------------------------------------
// Coach overlay
// ---------------------------------------------------------------------------
// docs/coach_mode.md "Part 2 of the runtime: showing it to a group". A play is a thing a coach
// shows to people standing round a screen, so the picture has to carry the whole story without the
// JSON: WHAT play is running, WHICH phase it is in, WHO is who, WHERE each of them is being sent,
// and WHETHER the thing the coach said would happen actually happened.
//
// Five layers, drawn back to front so the annotations never hide each other:
//   1. the ghost preview (dashed, only before Coach.Run)   - the whiteboard picture
//   2. intent lines from each scripted swimmer to its target
//   3. a position label over every swimmer, the carrier's boxed
//   4. the play name / caption / clock block, top centre
//   5. the expectation list, bottom right
//
// It reads UUwhPlaybookSubsystem and nothing else, and it never writes: the only subsystem call
// with a side effect is GetActiveRule(), which lazily advances the play at most once per frame
// whoever asks first (see the subsystem's class comment), so asking here is free and cannot
// double-step it.
//
// Everything is canvas primitives - DrawRect / DrawLine / DrawText and the DrawDisc / DrawRing /
// DrawCentredText built on them - at the same GetUiScale() and inside the same safe area as the
// score and the breath bar, because the coach's screen is as likely to be a phone as a monitor.
void ASnorkelerHUD::DrawCentredText(const FString& Text, const FVector2D& Centre, UFont* InFont, float InScale, const FLinearColor& TextColor)
{
	if (!InFont || Text.IsEmpty()) { return; }
	const float Scale = FMath::Max(0.05f, InScale);
	const float Width = static_cast<float>(InFont->GetStringSize(*Text)) * Scale;
	const float Height = InFont->GetMaxCharHeight() * Scale;
	DrawText(Text, TextColor, static_cast<float>(Centre.X) - Width * 0.5f,
		static_cast<float>(Centre.Y) - Height * 0.5f, InFont, Scale);
}

void ASnorkelerHUD::DrawReplayOverlay(UFont* InFont, float InUiScale)
{
	ASnorkelerPlayerController* PC = Cast<ASnorkelerPlayerController>(PlayerOwner);
	if (PC)
	{
		PC->ReplayScrubRect = FBox2D(ForceInit);
		PC->ReplayEventBtnRect = FBox2D(ForceInit);
		PC->ReplayLeaveBtnRect = FBox2D(ForceInit);
	}
	if (!Canvas || !InFont) { return; }
	UWorld* World = GetWorld();
	UUwhReplaySubsystem* Replay = UUwhReplaySubsystem::Get(World);
	if (!Replay || !Replay->IsPlaybackActive()) { return; }

	const UwhReplay::ReplayData& Data = Replay->GetReplayData();
	const UwhReplay::SampledFrame& Frame = Replay->GetCurrentFrame();

	const float TopY = SafeAreaTop + Pt(8.f);
	const float CentreX = Canvas->ClipX * 0.5f;
	const float LeaveW = Pt(88.f);
	const float LeaveH = Pt(44.f);
	const float LeaveX = Canvas->ClipX - SafeAreaRight - Pt(8.f) - LeaveW;
	const float SideClear = LeaveW + Pt(20.f);
	const float BannerW = FMath::Max(Pt(180.f), FMath::Min(Canvas->ClipX - SafeAreaLeft - SafeAreaRight - 2.f * SideClear, Pt(540.f)));
	const float BannerH = Pt(46.f);
	const float BannerX = CentreX - BannerW * 0.5f;
	DrawRect(FLinearColor(0.03f, 0.09f, 0.14f, 0.78f), BannerX, TopY, BannerW, BannerH);

	DrawRect(FLinearColor(0.36f, 0.12f, 0.12f, 0.88f), LeaveX, TopY, LeaveW, LeaveH);
	DrawUiText(FitUiText(SnkText(ESnorkelerText::MenuBack), 12.f, true, LeaveW - Pt(10.f)),
		LeaveX + LeaveW * 0.5f, TopY + LeaveH * 0.5f, 12.f, true, UiTextColor, 0.5f, 0.5f, true);
	if (PC)
	{
		PC->ReplayLeaveBtnRect = FBox2D(FVector2D(LeaveX, TopY) + CanvasOrigin, FVector2D(LeaveX + LeaveW, TopY + LeaveH) + CanvasOrigin);
	}

	const FString SetupTitle = !Data.header.setup.empty()
		? FString(UTF8_TO_TCHAR(Data.header.setup.c_str())).ToUpper()
		: SnkText(ESnorkelerText::CoachReplays);
	const int32 CurSec = FMath::Max(0, FMath::FloorToInt32(Replay->GetPlaybackTime() - Replay->GetPlaybackStartTime()));
	const int32 TotSec = FMath::Max(0, FMath::FloorToInt32(Replay->GetPlaybackDuration()));
	const FString TimeStr = FString::Printf(TEXT("%d:%02d / %d:%02d"), CurSec / 60, CurSec % 60, TotSec / 60, TotSec % 60);
	const FString SpeedStr = FString::Printf(TEXT("x%.2g"), Replay->GetPlaybackSpeed());
	FString StateStr;
	if (Replay->IsPlaybackAtEnd())
	{
		StateStr = TEXT("END");
	}
	else if (Replay->IsPlaybackPaused())
	{
		StateStr = SnkText(ESnorkelerText::TouchCoachPause);
	}

	const FString Line1 = StateStr.IsEmpty()
		? FString::Printf(TEXT("%s  |  %s %d - %d %s  |  %s  |  %s"),
			*SetupTitle,
			SnkText(ESnorkelerText::TeamWhite), Frame.score_white,
			Frame.score_black, SnkText(ESnorkelerText::TeamBlack),
			*TimeStr, *SpeedStr)
		: FString::Printf(TEXT("%s  |  %s %d - %d %s  |  %s  |  %s  |  %s"),
			*SetupTitle,
			SnkText(ESnorkelerText::TeamWhite), Frame.score_white,
			Frame.score_black, SnkText(ESnorkelerText::TeamBlack),
			*TimeStr, *SpeedStr, *StateStr);

	DrawUiText(FitUiText(Line1, 13.f, true, BannerW - Pt(16.f)), CentreX, TopY + BannerH * 0.5f, 13.f, true,
		UiTextColor, 0.5f, 0.5f, true);

	const FString& Notice = Replay->GetLegacyNotice();
	if (!Notice.IsEmpty())
	{
		const float NoticeY = TopY + BannerH + Pt(4.f);
		const float NoticeH = Pt(24.f);
		DrawRect(FLinearColor(0.28f, 0.16f, 0.03f, 0.82f), BannerX, NoticeY, BannerW, NoticeH);
		DrawUiText(FitUiText(Notice, 10.5f, false, BannerW - Pt(14.f)), CentreX, NoticeY + NoticeH * 0.5f, 10.5f, false,
			FLinearColor(1.f, 0.90f, 0.65f, 1.f), 0.5f, 0.5f, true);
	}

	const bool bHasTouchRow = PC && PC->GetTouchState().bEnabled && PC->GetTouchState().bCoachControls;
	const float BarH = Pt(44.f);
	float BarBottom = Canvas->ClipY - SafeAreaBottom - Pt(26.f);
	if (bHasTouchRow)
	{
		const FSnorkelerTouchState& TS = PC->GetTouchState();
		const int32 PlayIdx = static_cast<int32>(ESnorkelerTouchButton::CoachPlay);
		if (TS.Buttons.IsValidIndex(PlayIdx) && TS.Buttons[PlayIdx].Radius > 0.f)
		{
			BarBottom = static_cast<float>(TS.Buttons[PlayIdx].Centre.Y - CanvasOrigin.Y) - TS.Buttons[PlayIdx].Radius - Pt(12.f);
		}
		else
		{
			BarBottom = Canvas->ClipY - SafeAreaBottom - Pt(84.f);
		}
	}
	const float BarTop = BarBottom - BarH;
	const float AreaLeft = SafeAreaLeft + Pt(16.f);
	const float AreaRight = Canvas->ClipX - SafeAreaRight - Pt(16.f);
	const float EventW = Pt(118.f);
	const float Gap = Pt(10.f);
	const float ScrubLeft = AreaLeft;
	const float ScrubRight = FMath::Max(ScrubLeft + Pt(120.f), AreaRight - EventW - Gap);
	const float ScrubW = ScrubRight - ScrubLeft;

	DrawRect(FLinearColor(0.03f, 0.09f, 0.14f, 0.72f), ScrubLeft, BarTop, ScrubW, BarH);
	const float TrackPad = Pt(14.f);
	const float TrackLeft = ScrubLeft + TrackPad;
	const float TrackW = FMath::Max(1.f, ScrubW - 2.f * TrackPad);
	const float TrackY = BarTop + BarH * 0.5f;
	const float TrackH = Pt(6.f);
	DrawRect(FLinearColor(0.35f, 0.45f, 0.52f, 0.8f), TrackLeft, TrackY - TrackH * 0.5f, TrackW, TrackH);

	const double Dur = FMath::Max(0.001, Replay->GetPlaybackDuration());
	const double StartT = Replay->GetPlaybackStartTime();
	const float Frac = static_cast<float>(FMath::Clamp((Replay->GetPlaybackTime() - StartT) / Dur, 0.0, 1.0));
	DrawRect(FLinearColor(0.22f, 0.78f, 0.96f, 0.95f), TrackLeft, TrackY - TrackH * 0.5f, TrackW * Frac, TrackH);

	for (const UwhReplay::ReplayEvent& Ev : Data.events)
	{
		const float EF = static_cast<float>(FMath::Clamp((Ev.t - StartT) / Dur, 0.0, 1.0));
		const float EX = TrackLeft + TrackW * EF;
		const FLinearColor EvCol = (Ev.kind == "goal")
			? FLinearColor(1.0f, 0.82f, 0.18f, 0.95f)
			: FLinearColor(1.0f, 0.45f, 0.20f, 0.95f);
		DrawRect(EvCol, EX - Pt(2.f), TrackY - Pt(10.f), Pt(4.f), Pt(20.f));
	}

	const float KnobX = TrackLeft + TrackW * Frac;
	DrawRect(FLinearColor(1.f, 1.f, 1.f, 1.f), KnobX - Pt(4.f), TrackY - Pt(12.f), Pt(8.f), Pt(24.f));

	const float EvLeft = ScrubRight + Gap;
	const bool bHasEvents = !Data.events.empty();
	DrawRect(bHasEvents ? FLinearColor(0.10f, 0.34f, 0.46f, 0.88f) : FLinearColor(0.08f, 0.14f, 0.18f, 0.55f),
		EvLeft, BarTop, EventW, BarH);
	DrawUiText(FitUiText(SnkText(ESnorkelerText::HudReplayNextEvent), 11.5f, true, EventW - Pt(10.f)),
		EvLeft + EventW * 0.5f, BarTop + BarH * 0.5f, 11.5f, true,
		bHasEvents ? UiTextColor : SnorkelerHudFade(UiTextColor, 0.45f), 0.5f, 0.5f, true);

	if (PC)
	{
		PC->ReplayScrubRect = FBox2D(FVector2D(TrackLeft, BarTop) + CanvasOrigin, FVector2D(TrackLeft + TrackW, BarBottom) + CanvasOrigin);
		PC->ReplayEventBtnRect = FBox2D(FVector2D(EvLeft, BarTop) + CanvasOrigin, FVector2D(EvLeft + EventW, BarBottom) + CanvasOrigin);
	}
}

void ASnorkelerHUD::DrawCoachOverlay(UFont* InFont, float InUiScale)
{
	if (!Canvas || !InFont) { return; }

	UWorld* World = GetWorld();
	if (!World) { return; }

	UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World);
	if (!Book) { return; }

	// --- enablement, polled every draw so the console takes effect live (as the touch overlay does).
	const int32 OverlayMode = CVarSnorkelerCoachOverlay.GetValueOnGameThread();
	if (OverlayMode == 0) { return; }
	const bool bWhitePlay = Book->HasPlay(EUwhTeam::White);
	const bool bBlackPlay = Book->HasPlay(EUwhTeam::Black);
	if (OverlayMode < 0 && !bWhitePlay && !bBlackPlay) { return; }

	const float UiScale = FMath::Max(0.01f, InUiScale);
	const float CentreX = Canvas->ClipX * 0.5f;
	ASnorkelerGameMode* GM = Cast<ASnorkelerGameMode>(UGameplayStatics::GetGameMode(World));

	// --- whose play is this? The side the human is actually swimming for when it is on the pitch
	// (with human: "play"), else the side the game mode calls the player's - and if that side has no
	// play but the other one does, the coach is plainly watching the other one.
	const ASnorkelerCharacter* HumanSwimmer = PlayerOwner ? Cast<ASnorkelerCharacter>(PlayerOwner->GetPawn()) : nullptr;
	if (HumanSwimmer && (HumanSwimmer->bSpectator || HumanSwimmer->bReferee))
	{
		// Parked as a spectator behind the coach camera: still the human, but not a player.
		HumanSwimmer = nullptr;
	}
	EUwhTeam CoachTeam = HumanSwimmer ? HumanSwimmer->GetTeam() : (GM ? GM->PlayerTeam : EUwhTeam::White);
	if (!Book->HasPlay(CoachTeam) && Book->HasPlay(UwhOtherTeam(CoachTeam)))
	{
		CoachTeam = UwhOtherTeam(CoachTeam);
	}

	// ---- shared helpers -----------------------------------------------------
	// Project once per point and reject anything behind the eye: UCanvas::Project clamps Z to 0 for
	// a point with a non-positive view depth, so "Z > 0" is the in-front test, and it is also what
	// happens when there is no SceneView at all (a thumbnail capture), which is the safe answer.
	auto ProjectPoint = [this](const FVector& WorldLoc, FVector2D& OutScreen) -> bool
	{
		const FVector Projected = Canvas->Project(WorldLoc);
		if (Projected.Z <= 0.0) { return false; }
		OutScreen.X = Projected.X;
		OutScreen.Y = Projected.Y;
		return true;
	};

	auto IsOnScreen = [this](const FVector2D& Point, float Margin) -> bool
	{
		return Point.X > -Margin && Point.Y > -Margin
			&& Point.X < Canvas->ClipX + Margin && Point.Y < Canvas->ClipY + Margin;
	};

	// The ink a team's lines and discs are drawn in. Black's own colour is deliberately near-black so
	// its LABEL reads on a pale plate; a near-black line on the pool floor would be invisible, so
	// lines take the pale plate colour instead.
	auto TeamInk = [this](EUwhTeam Team) -> FLinearColor
	{
		return (Team == EUwhTeam::White) ? CoachWhiteTeamColor : CoachBlackOutlineColor;
	};

	auto Tint = [](FLinearColor InColor, float Alpha)
	{
		InColor.A *= FMath::Clamp(Alpha, 0.f, 1.f);
		return InColor;
	};

	// A dashed screen-space line: the run of short segments the ghost preview is drawn with. The
	// segment count is bounded so a line that happens to run the length of a 4K screen cannot turn
	// into thousands of DrawLine calls.
	auto DrawDashedLine = [this, UiScale](const FVector2D& From, const FVector2D& To, float Thickness, const FLinearColor& DashColor)
	{
		const float FromX = static_cast<float>(From.X);
		const float FromY = static_cast<float>(From.Y);
		const float DeltaX = static_cast<float>(To.X) - FromX;
		const float DeltaY = static_cast<float>(To.Y) - FromY;
		const float Length = FMath::Sqrt(DeltaX * DeltaX + DeltaY * DeltaY);
		if (Length < 2.f) { return; }

		const float Dash = FMath::Max(2.f, CoachGhostDash * UiScale);
		const float Step = Dash + FMath::Max(1.f, CoachGhostGap * UiScale);
		const float InvLength = 1.f / Length;
		const int32 Count = FMath::Clamp(FMath::CeilToInt(Length / Step), 1, 256);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const float Start = Index * Step;
			const float End = FMath::Min(Start + Dash, Length);
			DrawLine(FromX + DeltaX * InvLength * Start, FromY + DeltaY * InvLength * Start,
				FromX + DeltaX * InvLength * End, FromY + DeltaY * InvLength * End, DashColor, Thickness);
		}
	};

	// A text label on a plate, centred on a point. Returns the plate so the carrier's can be boxed.
	auto DrawPlatedText = [this, InFont](const FString& Text, const FVector2D& Centre, float Scale,
		const FLinearColor& Ink, const FLinearColor& Plate, float Padding, FVector2D& OutMin, FVector2D& OutMax)
	{
		const float Width = static_cast<float>(InFont->GetStringSize(*Text)) * Scale;
		const float Height = InFont->GetMaxCharHeight() * Scale;
		const float MinX = static_cast<float>(Centre.X) - Width * 0.5f - Padding;
		const float MinY = static_cast<float>(Centre.Y) - Height * 0.5f - Padding;
		const float PlateW = Width + Padding * 2.f;
		const float PlateH = Height + Padding * 2.f;
		DrawRect(Plate, MinX, MinY, PlateW, PlateH);
		DrawText(Text, Ink, MinX + Padding, MinY + Padding, InFont, Scale);
		OutMin = FVector2D(MinX, MinY);
		OutMax = FVector2D(MinX + PlateW, MinY + PlateH);
	};

	auto DrawBox = [this](const FVector2D& Min, const FVector2D& Max, float Thickness, const FLinearColor& BoxColor)
	{
		const float MinX = static_cast<float>(Min.X);
		const float MinY = static_cast<float>(Min.Y);
		const float MaxX = static_cast<float>(Max.X);
		const float MaxY = static_cast<float>(Max.Y);
		DrawLine(MinX, MinY, MaxX, MinY, BoxColor, Thickness);
		DrawLine(MaxX, MinY, MaxX, MaxY, BoxColor, Thickness);
		DrawLine(MaxX, MaxY, MinX, MaxY, BoxColor, Thickness);
		DrawLine(MinX, MaxY, MinX, MinY, BoxColor, Thickness);
	};

	// --- the swimmers the overlay talks about. GetTeamPlayers already skips referees and spectators
	// (docs/referees.md), which is exactly the set that gets no label.
	TArray<ASnorkelerCharacter*> Swimmers;
	if (GM)
	{
		Swimmers = GM->GetTeamPlayers(EUwhTeam::White);
		Swimmers.Append(GM->GetTeamPlayers(EUwhTeam::Black));
	}

	// --- the human's own cue, needed both as a line on the pitch and as text under the caption.
	const FUwhResolvedAction* HumanAction = HumanSwimmer ? Book->GetActiveRule(HumanSwimmer) : nullptr;
	if (HumanAction && HumanAction->IsDefault()) { HumanAction = nullptr; }

	// The resolved action names the position whose rule list it came from, and that is the
	// authoritative answer; the rule-id parse is kept only as a fallback for an action that does not
	// carry it. Neither can name a position for a "*" catch-all rule, where the label is just "YOU".
	FString HumanPosition;
	if (HumanAction)
	{
		HumanPosition = HumanAction->Position.IsEmpty()
			? SnorkelerHudPositionFromRuleId(HumanAction->RuleId)
			: HumanAction->Position;
	}
	if (HumanPosition.IsEmpty()) { HumanPosition = TEXT("YOU"); }

	// =========================================================================
	// 1. Ghost preview - the whiteboard picture, before Coach.Run
	// =========================================================================
	// Staged but not started: this is the only moment the coach can point at the plan rather than at
	// what the bots are doing, so it is drawn for BOTH teams that have a play, dashed and dimmed.
	if (!Book->IsStarted() && CVarSnorkelerCoachGhost.GetValueOnGameThread() != 0)
	{
		const float GhostAlpha = FMath::Clamp(CoachGhostOpacity, 0.f, 1.f);
		const float GhostThickness = FMath::Max(1.f, CoachIntentThickness * UiScale);
		const float GhostRadius = FMath::Max(2.f, CoachTargetRadius * UiScale);
		const float GhostLabelScale = FMath::Max(0.1f, CoachVerbScale) * UiScale;

		const double NowSeconds = FPlatformTime::Seconds();
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
			if (!bCachedGhostValid[Side] || NowSeconds - CachedGhostTime[Side] > 0.25)
			{
				CachedGhost[Side].Reset();
				bCachedGhostValid[Side] = Book->GetGhostPreview(Team, CachedGhost[Side]);
				CachedGhostTime[Side] = NowSeconds;
			}
			if (!bCachedGhostValid[Side]) { continue; }
			const TArray<FUwhGhostLine>& Ghost = CachedGhost[Side];

			const FLinearColor Ink = Tint(TeamInk(Team), GhostAlpha);
			for (const FUwhGhostLine& Line : Ghost)
			{
				FVector2D FromScreen;
				if (!ProjectPoint(Line.From, FromScreen)) { continue; }

				// Hollow at the start (where the swimmer stands now), filled at the end (where the
				// play wants them) - the same read as an arrow without needing an arrowhead.
				DrawRing(FromScreen, GhostRadius, GhostThickness, Ink);

				FVector2D ToScreen;
				if (Line.bHasTo && ProjectPoint(Line.To, ToScreen))
				{
					DrawDashedLine(FromScreen, ToScreen, GhostThickness, Ink);
					DrawDisc(ToScreen, GhostRadius, Ink);
				}

				const FString GhostText = Line.Label.IsEmpty()
					? FString::Printf(TEXT("%s  %s"), *Line.Position, UwhPlayVerbName(Line.Verb))
					: FString::Printf(TEXT("%s  %s"), *Line.Position, *Line.Label);
				DrawCentredText(GhostText,
					FVector2D(FromScreen.X, FromScreen.Y - GhostRadius - 9.f * UiScale),
					InFont, GhostLabelScale, Ink);
			}
		}
	}

	// =========================================================================
	// 2. Intent lines - where each scripted swimmer is being sent, right now
	// =========================================================================
	{
		const float IntentThickness = FMath::Max(1.f, CoachIntentThickness * UiScale);
		const float CueThickness = FMath::Max(1.f, CoachCueThickness * UiScale);
		const float TargetRadius = FMath::Max(2.f, CoachTargetRadius * UiScale);
		const float VerbScale = FMath::Max(0.1f, CoachVerbScale) * UiScale;

		// One line per swimmer, drawn on the floor plane: the target is always resolved to the floor
		// (FUwhPlayFrame::FloorZ), so flattening the swimmer's end to the same Z makes the line lie on
		// the tile instead of diving through it, which is what reads from the overhead camera.
		auto DrawIntent = [&](const ASnorkelerCharacter* Swimmer, const FUwhResolvedAction& Action, bool bIsHumanCue)
		{
			if (!Action.bHasTarget) { return; }

			const FVector Body = Swimmer->GetActorLocation();
			FVector2D FromScreen;
			FVector2D ToScreen;
			if (!ProjectPoint(FVector(Body.X, Body.Y, Action.Target.Z), FromScreen)) { return; }
			if (!ProjectPoint(Action.Target, ToScreen)) { return; }

			const FLinearColor Ink = bIsHumanCue ? CoachHumanCueColor : Tint(TeamInk(Swimmer->GetTeam()), 0.85f);
			const float Thickness = bIsHumanCue ? CueThickness : IntentThickness;
			DrawLine(static_cast<float>(FromScreen.X), static_cast<float>(FromScreen.Y),
				static_cast<float>(ToScreen.X), static_cast<float>(ToScreen.Y), Ink, Thickness);

			// The human's own target is a ring, not a disc: it is a place to swim to, not a place
			// something has been sent, and it has to stay tellable apart from the bots' at a glance.
			if (bIsHumanCue)
			{
				DrawRing(ToScreen, TargetRadius * 1.6f, Thickness, Ink);
			}
			else
			{
				DrawDisc(ToScreen, TargetRadius, Ink);
			}

			DrawCentredText(FString(UwhPlayVerbName(Action.Verb)),
				FVector2D((FromScreen.X + ToScreen.X) * 0.5f, (FromScreen.Y + ToScreen.Y) * 0.5f - 8.f * UiScale),
				InFont, VerbScale, Ink);
		};

		for (const ASnorkelerCharacter* Swimmer : Swimmers)
		{
			if (!Swimmer || Swimmer == HumanSwimmer) { continue; }
			const FUwhResolvedAction* Action = Book->GetActiveRule(Swimmer);
			if (!Action || Action->IsDefault()) { continue; }
			DrawIntent(Swimmer, *Action, false);
		}
		if (HumanSwimmer && HumanAction)
		{
			DrawIntent(HumanSwimmer, *HumanAction, true);
		}
	}

	// =========================================================================
	// 3. Position labels - who is who
	// =========================================================================
	// Six bodies in identical kit on the bottom of a pool are unreadable to somebody who has not
	// watched them line up. The label is anchored to the skull joint so it tracks the animated head
	// rather than the capsule, which matters most in exactly the pose it is needed in: face down on
	// the tile, where the capsule centre is 40 cm behind the head.
	if (CVarSnorkelerCoachLabels.GetValueOnGameThread() != 0)
	{
		const float LabelScale = FMath::Max(0.1f, CoachLabelScale) * UiScale;
		const float Padding = FMath::Max(0.f, CoachLabelPadding * UiScale);
		const float BoxThickness = FMath::Max(1.f, CoachIntentThickness * UiScale);

		for (const ASnorkelerCharacter* Swimmer : Swimmers)
		{
			if (!Swimmer) { continue; }

			// Belt and braces: GetTeamPlayers already drops these, but the rule is the rule.
			if (Swimmer->bReferee || Swimmer->bSpectator) { continue; }

			const USceneComponent* Skull = SnorkelerHudFindSkull(Swimmer);
			const FVector Anchor = (Skull ? Skull->GetComponentLocation() : Swimmer->GetActorLocation())
				+ FVector(0.f, 0.f, CoachLabelRise);

			FVector2D Screen;
			if (!ProjectPoint(Anchor, Screen)) { continue; }
			if (!IsOnScreen(Screen, 0.f)) { continue; }

			// Bots know their own position; the human's comes off the rule the play resolved for it,
			// and is "YOU" when there is no play or the rule is a "*" catch-all.
			FString LabelText;
			if (const ASnorkelerAIController* Bot = Cast<ASnorkelerAIController>(Swimmer->GetController()))
			{
				LabelText = Bot->GetPositionName();
			}
			else if (Swimmer == HumanSwimmer)
			{
				LabelText = HumanPosition;
			}
			else
			{
				LabelText = TEXT("?");
			}
			if (LabelText.IsEmpty()) { continue; }

			const bool bWhite = (Swimmer->GetTeam() == EUwhTeam::White);
			const FLinearColor Ink = bWhite ? CoachWhiteTeamColor : CoachBlackTeamColor;
			const FLinearColor Plate = bWhite ? CoachLabelBackingColor : CoachBlackOutlineColor;

			FVector2D PlateMin;
			FVector2D PlateMax;
			DrawPlatedText(LabelText, Screen, LabelScale, Ink, Plate, Padding, PlateMin, PlateMax);

			// The carrier is boxed: possession is the single most important fact on the screen and
			// it changes several times a play, so it gets an outline rather than another colour.
			if (Swimmer->CarriedPuck.IsValid())
			{
				DrawBox(PlateMin, PlateMax, BoxThickness, TeamInk(Swimmer->GetTeam()));
			}
		}
	}

	// =========================================================================
	// 4. Title block - play, phase caption, clock
	// =========================================================================
	// Placed under the score and the skill caption by measuring them rather than by a magic offset,
	// so it stays put if either of those changes scale.
	{
		float CaptionReserve = 0.f;
		if (GM)
		{
			if (GM->HasChosenSetup()) { CaptionReserve = Pt(20.f); }
			if (const AUwhDeckRefereeStation* Station = bPhotoSession ? nullptr : GM->GetSignalStation())
			{
				FString SigTmp;
				float SigPulseTmp = 0.f;
				if (Station->GetCaption(SigTmp, SigPulseTmp))
				{
					CaptionReserve = Pt(36.f);
				}
			}
		}
		float BlockY = SafeAreaTop + Pt(44.f) + CaptionReserve   // below score plate, setup and buzzer captions
			+ CoachTopGap * UiScale;

		auto DrawCentredLine = [&](const FString& Text, float Scale, const FLinearColor& LineColor)
		{
			if (Text.IsEmpty()) { return; }
			const float Width = static_cast<float>(InFont->GetStringSize(*Text)) * Scale;
			DrawText(Text, LineColor, CentreX - Width * 0.5f, BlockY, InFont, Scale);
			BlockY += InFont->GetMaxCharHeight() * Scale + 2.f * UiScale;
		};

		const bool bHasCoachPlay = Book->HasPlay(CoachTeam);
		const FUwhPlay* Play = Book->GetPlay(CoachTeam);
		const bool bEnded = bHasCoachPlay && Book->IsStarted() && !Book->IsActive(CoachTeam);

		if (bHasCoachPlay && Play)
		{
			const FString Title = Play->Name.IsEmpty() ? FString(TEXT("PLAY")) : Play->Name.ToUpper();
			DrawCentredLine(FString::Printf(TEXT("%s  -  %s"), *Title, UwhTeamName(CoachTeam)),
				FMath::Max(0.1f, CoachTitleScale) * UiScale, CoachTitleColor);

			// The caption is the sentence the coach reads out; the phase id is the fallback, because
			// a phase with no caption still has to be identifiable while it is on screen.
			FString Caption = Book->GetCaption(CoachTeam);
			if (Caption.IsEmpty()) { Caption = Book->GetPhaseId(CoachTeam); }
			if (Caption.IsEmpty() && !Play->Description.IsEmpty()) { Caption = Play->Description; }
			DrawCentredLine(Caption, FMath::Max(0.1f, CoachCaptionScale) * UiScale,
				Tint(CoachCaptionColor, bEnded ? 0.6f : 1.f));
		}

		// --- "t 7.3 s   PAUSED   x0.25   DEMO   breath generous   them: passive"
		{
			TArray<FString> Parts;
			if (bHasCoachPlay)
			{
				Parts.Add(FString::Printf(TEXT("t %.1f s"), Book->GetPlayTime(CoachTeam)));
				if (!Book->IsStarted()) { Parts.Add(TEXT("STAGED")); }
			}
			if (Book->IsPaused()) { Parts.Add(TEXT("PAUSED")); }

			const float Speed = Book->GetPlaySpeed();
			if (!FMath::IsNearlyEqual(Speed, 1.f, 0.005f))
			{
				Parts.Add(FString::Printf(TEXT("x%.2f"), Speed));
			}
			if (Book->IsDemoMode()) { Parts.Add(TEXT("DEMO")); }

			// docs/coach_mode.md: the breath rule and a cone-mode opposition change what the coach is
			// looking at, so they are never silent.
			const FString BreathText(SnorkelerHudBreathModeName(Book->GetBreathMode()));
			if (!BreathText.IsEmpty()) { Parts.Add(BreathText); }
			const FString ModeText(SnorkelerHudTeamModeName(Book->GetTeamMode(UwhOtherTeam(CoachTeam))));
			if (!ModeText.IsEmpty()) { Parts.Add(ModeText); }

			DrawCentredLine(FString::Join(Parts, TEXT("   ")),
				FMath::Max(0.1f, CoachClockScale) * UiScale, CoachClockColor);
		}

		// --- the verdict, once the play has run out of phases or out of time.
		if (bEnded)
		{
			const TArray<FUwhExpectResult> Results = Book->GetExpectResults(CoachTeam);
			int32 Met = 0;
			for (const FUwhExpectResult& Result : Results)
			{
				if (Result.State == 1) { ++Met; }
			}
			const bool bAllMet = (Results.Num() > 0 && Met == Results.Num());
			DrawCentredLine(FString::Printf(TEXT("PLAY OVER:  %d of %d expectations met"), Met, Results.Num()),
				FMath::Max(0.1f, CoachCaptionScale) * UiScale,
				bAllMet ? CoachExpectPassColor : CoachExpectFailColor);
		}

		// --- the human's own cue, in the coach's amber: "LW:  hold  off the far wall".
		if (HumanAction)
		{
			const FString RuleLabel = SnorkelerHudRuleLabel(HumanAction->RuleId);
			const FString CueText = RuleLabel.IsEmpty()
				? FString::Printf(TEXT("%s:  %s"), *HumanPosition, UwhPlayVerbName(HumanAction->Verb))
				: FString::Printf(TEXT("%s:  %s  %s"), *HumanPosition, UwhPlayVerbName(HumanAction->Verb), *RuleLabel);
			DrawCentredLine(CueText, FMath::Max(0.1f, CoachCueScale) * UiScale, CoachHumanCueColor);
		}
	}

	// =========================================================================
	// 5. Expectations - did the thing the coach said would happen, happen?
	// =========================================================================
	// Bottom right, opposite the breath bar. One row per expectation of the coach's team, a glyph
	// rather than a word for the verdict so the row is mostly the coach's own sentence, and the time
	// it was decided at once it has been - which is what turns "it worked" into "it worked at 2.3 s".
	if (Book->HasPlay(CoachTeam))
	{
		const TArray<FUwhExpectResult> Results = Book->GetExpectResults(CoachTeam);
		if (Results.Num() > 0)
		{
			// Floored at 0.8 so the list is still readable on a phone, where UiScale is well under 1.
			const float RowScale = FMath::Max(0.8f, FMath::Max(0.1f, CoachExpectScale) * UiScale);
			const float RowHeight = InFont->GetMaxCharHeight() * RowScale;
			const float RowGap = FMath::Max(0.f, CoachExpectRowGap * UiScale);
			const float IconRadius = FMath::Max(3.f, CoachExpectIconRadius * UiScale);
			const float IconGap = 8.f * UiScale;
			const float Padding = FMath::Max(2.f, CoachLabelPadding * UiScale) * 1.5f;

			// Measure first so the block can be right-aligned as a block and the rows left-aligned
			// inside it - a ragged left edge on a list of sentences is much harder to read.
			TArray<FString> Rows;
			Rows.Reserve(Results.Num());
			float TextWidth = 0.f;
			for (const FUwhExpectResult& Result : Results)
			{
				FString Row = Result.Text.IsEmpty() ? Result.Id : FString::Printf(TEXT("%s  %s"), *Result.Id, *Result.Text);
				if (Result.At >= 0.f) { Row += FString::Printf(TEXT("   at %.1f s"), Result.At); }
				TextWidth = FMath::Max(TextWidth, static_cast<float>(InFont->GetStringSize(*Row)) * RowScale);
				Rows.Add(MoveTemp(Row));
			}

			const FString Header = FString::Printf(TEXT("EXPECT  -  %s"), UwhTeamName(CoachTeam));
			const float HeaderScale = RowScale * 0.9f;
			const float HeaderHeight = InFont->GetMaxCharHeight() * HeaderScale;
			TextWidth = FMath::Max(TextWidth, static_cast<float>(InFont->GetStringSize(*Header)) * HeaderScale);

			const float BlockWidth = IconRadius * 2.f + IconGap + TextWidth + Padding * 2.f;
			const float BlockHeight = HeaderHeight + RowGap
				+ Rows.Num() * (RowHeight + RowGap) - RowGap + Padding * 2.f;
			const float BlockX = bCoachExpectOnLeft
				? SafeAreaLeft + CoachExpectMargin * UiScale
				: Canvas->ClipX - SafeAreaRight - CoachExpectMargin * UiScale - BlockWidth;
			const float BlockY = Canvas->ClipY - SafeAreaBottom - CoachExpectMargin * UiScale - BlockHeight;

			DrawRect(CoachLabelBackingColor, BlockX, BlockY, BlockWidth, BlockHeight);

			const float TextX = BlockX + Padding + IconRadius * 2.f + IconGap;
			DrawText(Header, CoachClockColor, TextX, BlockY + Padding, InFont, HeaderScale);

			// The three verdict glyphs, all built from DrawLine / DrawRing: a tick, a cross, and an
			// empty ring for "not decided yet". No font glyph, because the large engine font has no
			// dependable tick and a "-" would read as "failed".
			auto DrawVerdict = [this](float CX, float CY, float Radius, int32 State,
				const FLinearColor& PassColor, const FLinearColor& FailColor, const FLinearColor& PendingColor)
			{
				const float Weight = FMath::Max(1.f, Radius * 0.34f);
				if (State == 1)
				{
					DrawLine(CX - Radius * 0.65f, CY + Radius * 0.05f, CX - Radius * 0.15f, CY + Radius * 0.58f, PassColor, Weight);
					DrawLine(CX - Radius * 0.15f, CY + Radius * 0.58f, CX + Radius * 0.70f, CY - Radius * 0.62f, PassColor, Weight);
				}
				else if (State == 0)
				{
					DrawLine(CX - Radius * 0.6f, CY - Radius * 0.6f, CX + Radius * 0.6f, CY + Radius * 0.6f, FailColor, Weight);
					DrawLine(CX + Radius * 0.6f, CY - Radius * 0.6f, CX - Radius * 0.6f, CY + Radius * 0.6f, FailColor, Weight);
				}
				else
				{
					DrawRing(FVector2D(CX, CY), Radius * 0.75f, FMath::Max(1.f, Weight * 0.7f), PendingColor);
				}
			};

			float RowY = BlockY + Padding + HeaderHeight + RowGap;
			for (int32 Index = 0; Index < Rows.Num(); ++Index)
			{
				const int32 State = Results[Index].State;
				const FLinearColor RowInk = (State == 1) ? CoachExpectPassColor
					: (State == 0) ? CoachExpectFailColor : CoachExpectPendingColor;

				DrawVerdict(BlockX + Padding + IconRadius, RowY + RowHeight * 0.5f, IconRadius, State,
					CoachExpectPassColor, CoachExpectFailColor, CoachExpectPendingColor);
				DrawText(Rows[Index], RowInk, TextX, RowY, InFont, RowScale);
				RowY += RowHeight + RowGap;
			}
		}
	}
}
