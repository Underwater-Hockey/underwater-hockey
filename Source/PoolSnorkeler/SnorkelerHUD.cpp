#include "SnorkelerHUD.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerAIController.h"
#include "SnorkelerPlayerController.h"
#include "BreathComponent.h"
#include "UwhPlaybook.h"
#include "UwhPlaybookSubsystem.h"

#include "GameFramework/PlayerController.h"

#include "Components/SceneComponent.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"

// ---------------------------------------------------------------------------
// Coach overlay switches (docs/coach_mode.md "Part 2"). File scope and distinctively named: UBT
// unity-builds the module into one translation unit, so a short name here would collide with
// another .cpp's. Polled on every draw, so they take effect live from the PIE console.
// ---------------------------------------------------------------------------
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

	/** The word drawn inside each touch button. Same distinctive-naming rule as above. */
	const TCHAR* SnorkelerHudTouchButtonLabel(ESnorkelerTouchButton Button)
	{
		switch (Button)
		{
		case ESnorkelerTouchButton::Dive:  return TEXT("DIVE");
		case ESnorkelerTouchButton::Rise:  return TEXT("RISE");
		case ESnorkelerTouchButton::Stick: return TEXT("STICK");
		case ESnorkelerTouchButton::View:  return TEXT("VIEW");
		default:                           return TEXT("");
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

	// --- coach overlay, under the player's own readouts: these are annotations on the world (labels
	// over swimmers, lines on the floor), so the breath bar and the touch buttons must stay on top
	// of them. Returns immediately when no play is loaded, i.e. in an ordinary match.
	DrawCoachOverlay(Font, UiScale);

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
		const float ScoreTextScale = FMath::Max(0.1f, ScoreScale) * UiScale;
		float BlockY = SafeAreaTop + ScoreTopMargin * UiScale
			+ InFont->GetMaxCharHeight() * ScoreTextScale            // the scoreboard line
			+ InFont->GetMaxCharHeight() * ScoreTextScale * 0.55f    // the skill caption under it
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
			const float BlockX = Canvas->ClipX - SafeAreaRight - CoachExpectMargin * UiScale - BlockWidth;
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
