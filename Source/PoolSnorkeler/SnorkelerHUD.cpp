#include "SnorkelerHUD.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerCharacter.h"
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
}

ASnorkelerHUD::ASnorkelerHUD()
{
	PrimaryActorTick.bCanEverTick = false;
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

	// --- "WHITE  n  :  n  BLACK", drawn in three pieces so one side can be highlighted.
	const FString LeftText = FString::Printf(TEXT("WHITE  %d"), GM->ScoreWhite);
	const FString MidText = TEXT("  :  ");
	const FString RightText = FString::Printf(TEXT("%d  BLACK"), GM->ScoreBlack);

	// Local names are deliberately not X / Y / Scale: the module builds with
	// ShadowVariableWarningLevel=Error and short names in an AActor subclass are a trap.
	const float TextScale = FMath::Max(0.1f, ScoreScale);
	const float LeftW = static_cast<float>(Font->GetStringSize(*LeftText)) * TextScale;
	const float MidW = static_cast<float>(Font->GetStringSize(*MidText)) * TextScale;
	const float RightW = static_cast<float>(Font->GetStringSize(*RightText)) * TextScale;

	float DrawX = CentreX - (LeftW + MidW + RightW) * 0.5f;
	const float DrawY = ScoreTopMargin;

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
				DrawY + Font->GetMaxCharHeight() * TextScale + 2.f, Font, ProfileScale);
		}

		// --- FLICK marker: the local swimmer has held the stick button past FlickHoldTime and letting
		// go now will send the puck on an arc instead of a skid. Small, just under the screen centre.
		if (Swimmer && Swimmer->IsFlickPrimed())
		{
			const FString PrimeText = TEXT("FLICK");
			const float PrimeScale = FMath::Max(0.1f, FlickScale);
			const float PrimeW = static_cast<float>(Font->GetStringSize(*PrimeText)) * PrimeScale;
			DrawText(PrimeText, FlickPrimedColor, CentreX - PrimeW * 0.5f,
				Canvas->ClipY * 0.5f + FlickDropPixels, Font, PrimeScale);
		}

		// --- Breath bar, bottom-left. Null-safe all the way down: no pawn, not a snorkeler, or a
		// snorkeler without a UBreathComponent all simply draw nothing.
		if (Swimmer)
		{
			const float UiScale = FMath::Clamp(
				FMath::Min(Canvas->ClipX / 1280.f, Canvas->ClipY / 720.f), 0.5f, 4.f);
			DrawBreathIndicator(Swimmer->GetBreath(), Font, UiScale);
		}
	}

	// --- GOAL! banner, fading out over GoalFlashSeconds.
	if (GM->LastGoalText.IsEmpty() || GoalFlashSeconds <= 0.f) { return; }

	// LastGoalTime is a float and GetTimeSeconds() a double, so on the scoring frame itself Since
	// comes out at about -2e-5 and a "< 0" guard would swallow the banner's first frame. The guard
	// only exists to catch a genuinely stale / never-set timestamp, so give it a small tolerance.
	const float Since = static_cast<float>(World->GetTimeSeconds() - GM->LastGoalTime);
	if (Since < -0.05f || Since >= GoalFlashSeconds) { return; }

	const float Alpha = FMath::Clamp(1.f - FMath::Max(Since, 0.f) / GoalFlashSeconds, 0.f, 1.f);
	const FString Banner = FString::Printf(TEXT("GOAL!  %s"), *GM->LastGoalText);
	const float BannerScale = FMath::Max(0.1f, GoalScale);
	const float BannerW = static_cast<float>(Font->GetStringSize(*Banner)) * BannerScale;

	FLinearColor BannerColor = GoalBannerColor;
	BannerColor.A = Alpha;
	DrawText(Banner, BannerColor, CentreX - BannerW * 0.5f, Canvas->ClipY * 0.33f, Font, BannerScale);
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
	const float BarX = BreathBarMarginX * UiScale;
	const float BarY = Canvas->ClipY - BreathBarMarginY * UiScale - BarH;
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
