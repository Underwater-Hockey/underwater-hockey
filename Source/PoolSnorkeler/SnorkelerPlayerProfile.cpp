// PoolSnorkeler - the human player's persisted choices (see SnorkelerPlayerProfile.h).

#include "SnorkelerPlayerProfile.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerAIController.h"
#include "SnorkelerGameMode.h"

#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Parse.h"

namespace
{
	// Names are distinctive because UBT unity-builds the module into one translation unit, which
	// merges every file's anonymous namespace (see the note in SnorkelerHUD.cpp).
	const TCHAR* const SnorkelerProfileSection = TEXT("/Script/PoolSnorkeler.SnorkelerPlayerProfile");
	const TCHAR* const SnorkelerProfileBodyKey = TEXT("BodyType");
	const TCHAR* const SnorkelerProfileHandKey = TEXT("Handedness");
	const TCHAR* const SnorkelerProfilePositionKey = TEXT("PreferredPosition");
	const TCHAR* const SnorkelerProfileFormationKey = TEXT("PreferredFormation");
	const TCHAR* const SnorkelerProfileGameSpeedKey = TEXT("GameSpeed");

	/** The ini token for an enum value: the UENUM name without the type prefix ("Female", "Left"). */
	template <typename TEnum>
	FString SnorkelerProfileToken(TEnum Value)
	{
		const UEnum* const EnumType = StaticEnum<TEnum>();
		return EnumType ? EnumType->GetNameStringByValue(static_cast<int64>(Value)) : FString();
	}

	/** Accepts the ini token ("Female") or its menu label ("FEMALE", "LEFT-HANDED") exactly, or an
	    unambiguous prefix of either ("f", "lefth"), case-insensitively, ignoring dashes and spaces.
	    Values from 0 to Count - 1 only, so the hidden Count never matches. Works in cooked builds: it
	    reads the UENUM names (always present) and the label functions below, never UMETA metadata,
	    which a non-editor build strips. */
	template <typename TEnum>
	bool SnorkelerProfileParse(const FString& Text, TFunctionRef<FString(TEnum)> LabelOf, TEnum& Out)
	{
		FString Wanted = Text.TrimStartAndEnd();
		Wanted.ReplaceInline(TEXT("-"), TEXT(""));
		Wanted.ReplaceInline(TEXT(" "), TEXT(""));
		if (Wanted.IsEmpty()) { return false; }

		int32 Matches = 0;
		TEnum Found = static_cast<TEnum>(0);
		for (int32 Index = 0; Index < static_cast<int32>(TEnum::Count); ++Index)
		{
			const TEnum Value = static_cast<TEnum>(Index);
			const FString Token = SnorkelerProfileToken(Value);
			FString Label = LabelOf(Value);
			Label.ReplaceInline(TEXT("-"), TEXT(""));
			Label.ReplaceInline(TEXT(" "), TEXT(""));
			if (Token.Equals(Wanted, ESearchCase::IgnoreCase) || Label.Equals(Wanted, ESearchCase::IgnoreCase))
			{
				Out = Value;
				return true;
			}
			if (Token.StartsWith(Wanted, ESearchCase::IgnoreCase) || Label.StartsWith(Wanted, ESearchCase::IgnoreCase))
			{
				++Matches;
				Found = Value;
			}
		}
		if (Matches == 1)
		{
			Out = Found;
			return true;
		}
		return false;
	}

	/** The saved token for Key, or Default if there is none or it is not one of the values. */
	template <typename TEnum>
	TEnum SnorkelerProfileLoad(const TCHAR* Key, TEnum Default)
	{
		FString Saved;
		if (!GConfig || !GConfig->GetString(SnorkelerProfileSection, Key, Saved, GGameUserSettingsIni)) { return Default; }
		Saved.TrimStartAndEndInline();
		for (int32 Index = 0; Index < static_cast<int32>(TEnum::Count); ++Index)
		{
			const TEnum Value = static_cast<TEnum>(Index);
			if (SnorkelerProfileToken(Value).Equals(Saved, ESearchCase::IgnoreCase)) { return Value; }
		}
		return Default;
	}

	template <typename TEnum>
	void SnorkelerProfileSave(const TCHAR* Key, TEnum Value)
	{
		if (!GConfig) { return; }
		// Same file and the same flush-at-once rule as the venue choice (SnorkelerVenue.cpp): on iOS
		// GameUserSettings.ini lives inside the app container, which the OS never purges, so a
		// force-quit straight after choosing still remembers it.
		GConfig->SetString(SnorkelerProfileSection, Key, *SnorkelerProfileToken(Value), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
}

// ---------------------------------------------------------------------------
// Read
// ---------------------------------------------------------------------------
ESnorkelerBodyType USnorkelerPlayerProfile::GetBodyType()
{
	const ESnorkelerBodyType Value = SnorkelerProfileLoad(SnorkelerProfileBodyKey, ESnorkelerBodyType::Male);
	return (Value < ESnorkelerBodyType::Count) ? Value : ESnorkelerBodyType::Male;
}

ESnorkelerHandedness USnorkelerPlayerProfile::GetHandedness()
{
	const ESnorkelerHandedness Value = SnorkelerProfileLoad(SnorkelerProfileHandKey, ESnorkelerHandedness::Right);
	return (Value < ESnorkelerHandedness::Count) ? Value : ESnorkelerHandedness::Right;
}

EUwhPreferredPosition USnorkelerPlayerProfile::GetPreferredPosition()
{
	const EUwhPreferredPosition Value = SnorkelerProfileLoad(SnorkelerProfilePositionKey, EUwhPreferredPosition::Any);
	return (Value < EUwhPreferredPosition::Count) ? Value : EUwhPreferredPosition::Any;
}

EUwhFormation USnorkelerPlayerProfile::GetPreferredFormation()
{
	// Saved as the formation's own name ("2-3-1"), read back through the same parser the console uses.
	FString Saved;
	EUwhFormation Parsed = EUwhFormation::F_3_3;
	if (GConfig && GConfig->GetString(SnorkelerProfileSection, SnorkelerProfileFormationKey, Saved, GGameUserSettingsIni)
		&& UwhFormationFromString(Saved, Parsed))
	{
		return Parsed;
	}
	return EUwhFormation::F_3_3;
}

// ---------------------------------------------------------------------------
// Write + apply
// ---------------------------------------------------------------------------
void USnorkelerPlayerProfile::SetPreferredFormation(const UObject* WorldContextObject, EUwhFormation NewFormation)
{
	if (static_cast<int32>(NewFormation) >= GetFormationCount()) { return; }
	if (GConfig)
	{
		GConfig->SetString(SnorkelerProfileSection, SnorkelerProfileFormationKey, UwhFormationName(NewFormation), GGameUserSettingsIni);
		GConfig->Flush(false, GGameUserSettingsIni);
	}
	// Live only in a running 3 v 3 / 6 v 6; the game mode decides (and re-deals if it changed anything).
	const UWorld* const World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (ASnorkelerGameMode* const GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
	{
		GM->ApplyPreferredFormation(true);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Profile] preferred formation %s"), UwhFormationName(NewFormation));
}

// ---------------------------------------------------------------------------
// Game speed
// ---------------------------------------------------------------------------
float USnorkelerPlayerProfile::SanitizeGameSpeed(float Speed)
{
	if (!FMath::IsFinite(Speed)) { return 1.f; }
	const float Step = GetGameSpeedStep();
	const float Snapped = FMath::RoundToFloat(Speed / Step) * Step;
	return FMath::Clamp(Snapped, GetMinGameSpeed(), GetMaxGameSpeed());
}

const TCHAR* USnorkelerPlayerProfile::GetGameSpeedWord(float Speed)
{
	if (FMath::IsNearlyEqual(Speed, 1.f, 0.001f)) { return TEXT("normal"); }
	return (Speed < 1.f) ? TEXT("slow motion") : TEXT("faster");
}

float USnorkelerPlayerProfile::GetGameSpeed()
{
	float Saved = 1.f;
	if (GConfig && GConfig->GetFloat(SnorkelerProfileSection, SnorkelerProfileGameSpeedKey, Saved, GGameUserSettingsIni))
	{
		return SanitizeGameSpeed(Saved);
	}
	return 1.f;
}

void USnorkelerPlayerProfile::SetGameSpeed(const UObject* WorldContextObject, float NewSpeed, bool bFlush)
{
	const float Speed = SanitizeGameSpeed(NewSpeed);
	if (GConfig)
	{
		// Always into the in-memory config (GetGameSpeed reads it back, so a drag shows its value live);
		// only written to disk when asked, so a slider drag does not hit the file every frame.
		GConfig->SetFloat(SnorkelerProfileSection, SnorkelerProfileGameSpeedKey, Speed, GGameUserSettingsIni);
		if (bFlush)
		{
			GConfig->Flush(false, GGameUserSettingsIni);
		}
	}
	ApplyGameSpeed(WorldContextObject);
	if (bFlush)
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Profile] game speed x%.2f"), Speed);
	}
}

void USnorkelerPlayerProfile::ApplyGameSpeed(const UObject* WorldContextObject)
{
	// Headless batches are measured at a fixed 30 Hz step and compared against baselines taken at x1.
	if (!FApp::CanEverRender()) { return; }
	FString SimSpecArg;
	if (FParse::Value(FCommandLine::Get(), TEXT("-SimSpec="), SimSpecArg)) { return; }

	UWorld* const World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World || !World->IsGameWorld()) { return; }
	// AWorldSettings::TimeDilation. Pause is separate (SetGamePaused), so the pause menu is unaffected
	// and a speed chosen while paused takes hold on RESUME.
	UGameplayStatics::SetGlobalTimeDilation(World, GetGameSpeed());
}

ASnorkelerCharacter* USnorkelerPlayerProfile::FindHumanPawn(const UObject* WorldContextObject)
{
	const UWorld* const World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World) { return nullptr; }
	const APlayerController* const PC = World->GetFirstPlayerController();
	ASnorkelerCharacter* const Pawn = PC ? Cast<ASnorkelerCharacter>(PC->GetPawn()) : nullptr;
	// The sim harness parks its human as a spectator; it is not the player and never takes the profile.
	return (IsValid(Pawn) && !Pawn->bAiPawn && !Pawn->bReferee && !Pawn->bSpectator) ? Pawn : nullptr;
}

void USnorkelerPlayerProfile::SetBodyType(const UObject* WorldContextObject, ESnorkelerBodyType NewBodyType)
{
	if (NewBodyType >= ESnorkelerBodyType::Count) { return; }
	SnorkelerProfileSave(SnorkelerProfileBodyKey, NewBodyType);
	if (ASnorkelerCharacter* const Human = FindHumanPawn(WorldContextObject))
	{
		Human->SetBodyType(NewBodyType);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Profile] body type %s"), *SnorkelerProfileToken(NewBodyType));
}

void USnorkelerPlayerProfile::SetHandedness(const UObject* WorldContextObject, ESnorkelerHandedness NewHandedness)
{
	if (NewHandedness >= ESnorkelerHandedness::Count) { return; }
	SnorkelerProfileSave(SnorkelerProfileHandKey, NewHandedness);
	if (ASnorkelerCharacter* const Human = FindHumanPawn(WorldContextObject))
	{
		Human->SetHandedness(NewHandedness);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Profile] stick hand %s"), *SnorkelerProfileToken(NewHandedness));
}

void USnorkelerPlayerProfile::SetPreferredPosition(const UObject* WorldContextObject, EUwhPreferredPosition NewPreference)
{
	if (NewPreference >= EUwhPreferredPosition::Count) { return; }
	SnorkelerProfileSave(SnorkelerProfilePositionKey, NewPreference);
	ASnorkelerCharacter* const Human = FindHumanPawn(WorldContextObject);
	if (Human)
	{
		Human->PreferredPosition = NewPreference;
		// Re-deal the human's side now. This is exactly what `SetFormation` does live, so it is safe
		// mid-match; with no bots (free swim) there is nobody to re-deal and it does nothing.
		if (UWorld* const World = Human->GetWorld())
		{
			if (ASnorkelerGameMode* const GM = World->GetAuthGameMode<ASnorkelerGameMode>())
			{
				GM->RedealPositions();
			}
		}
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Profile] preferred position %s"), UwhPreferredPositionName(NewPreference));
}

void USnorkelerPlayerProfile::ApplyToPawn(ASnorkelerCharacter* Pawn)
{
	if (!IsValid(Pawn)) { return; }
	// The setters no-op when nothing changes, so re-applying on every ResetMatch costs nothing.
	Pawn->PreferredPosition = GetPreferredPosition();
	Pawn->SetBodyType(GetBodyType());
	Pawn->SetHandedness(GetHandedness());
}

bool USnorkelerPlayerProfile::GetResolvedPosition(const UObject* WorldContextObject, EUwhPosition& OutPosition, EUwhFormation& OutFormation)
{
	const UWorld* const World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	const ASnorkelerGameMode* const GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	if (!GM) { return false; }
	const ASnorkelerCharacter* const Human = FindHumanPawn(WorldContextObject);
	const EUwhTeam Team = Human ? Human->GetTeam() : EUwhTeam::White;
	OutFormation = GM->GetFormation(Team);
	OutPosition = ASnorkelerAIController::ResolvePreferredPosition(OutFormation, GetPreferredPosition());
	return true;
}

// ---------------------------------------------------------------------------
// Menu text
// ---------------------------------------------------------------------------
// Literal strings rather than UEnum::GetDisplayValueAsText: UMETA(DisplayName) is editor metadata and a
// cooked iOS build strips it, so the enum would read "Female" there. These match the UMETA names.
FString USnorkelerPlayerProfile::GetBodyTypeLabel(ESnorkelerBodyType Value)
{
	return (Value == ESnorkelerBodyType::Female) ? TEXT("FEMALE") : TEXT("MALE");
}

FString USnorkelerPlayerProfile::GetHandednessLabel(ESnorkelerHandedness Value)
{
	return (Value == ESnorkelerHandedness::Left) ? TEXT("LEFT-HANDED") : TEXT("RIGHT-HANDED");
}

FString USnorkelerPlayerProfile::GetPreferredPositionLabel(EUwhPreferredPosition Value)
{
	switch (Value)
	{
	case EUwhPreferredPosition::Forward: return TEXT("FORWARD");
	case EUwhPreferredPosition::Wing:    return TEXT("WING");
	case EUwhPreferredPosition::Centre:  return TEXT("CENTRE");
	case EUwhPreferredPosition::Back:    return TEXT("BACK");
	case EUwhPreferredPosition::Any:
	default:                             return TEXT("ANY");
	}
}

const TCHAR* USnorkelerPlayerProfile::GetPreferredPositionDetail(EUwhPreferredPosition Value)
{
	switch (Value)
	{
	case EUwhPreferredPosition::Forward: return TEXT("CF, else LF");
	case EUwhPreferredPosition::Wing:    return TEXT("LW / RW, else LF");
	case EUwhPreferredPosition::Centre:  return TEXT("C, else CB / FB / RW");
	case EUwhPreferredPosition::Back:    return TEXT("CB, else FB / RB");
	case EUwhPreferredPosition::Any:
	default:                             return TEXT("first free slot");
	}
}

FString USnorkelerPlayerProfile::GetFormationLabel(EUwhFormation Value)
{
	return UwhFormationName(Value);
}

const TCHAR* USnorkelerPlayerProfile::GetFormationDetail(EUwhFormation Value)
{
	switch (Value)
	{
	case EUwhFormation::F_2_3_1: return TEXT("LF RF | LW C RW | FB");
	case EUwhFormation::F_3_2_1: return TEXT("LF CF RF | LW RW | FB");
	case EUwhFormation::F_3_1_2: return TEXT("LF CF RF | C | LB RB");
	case EUwhFormation::F_2_2_2: return TEXT("LF RF | LW RW | LB RB");
	case EUwhFormation::F_3_3:
	default:                     return TEXT("LF CF RF | LB CB RB");
	}
}

bool USnorkelerPlayerProfile::ParsePreferredFormation(const FString& Text, EUwhFormation& Out)
{
	return UwhFormationFromString(Text, Out);
}

FString USnorkelerPlayerProfile::GetSummary()
{
	return FString::Printf(TEXT("%s, %s, %s"),
		*GetBodyTypeLabel(GetBodyType()).ToLower(),
		*GetHandednessLabel(GetHandedness()).ToLower(),
		*GetPreferredPositionLabel(GetPreferredPosition()).ToLower());
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------
bool USnorkelerPlayerProfile::ParseBodyType(const FString& Text, ESnorkelerBodyType& Out)
{
	return SnorkelerProfileParse<ESnorkelerBodyType>(Text,
		[](ESnorkelerBodyType Value) -> FString { return GetBodyTypeLabel(Value); }, Out);
}

bool USnorkelerPlayerProfile::ParseHandedness(const FString& Text, ESnorkelerHandedness& Out)
{
	return SnorkelerProfileParse<ESnorkelerHandedness>(Text,
		[](ESnorkelerHandedness Value) -> FString { return GetHandednessLabel(Value); }, Out);
}

bool USnorkelerPlayerProfile::ParsePreferredPosition(const FString& Text, EUwhPreferredPosition& Out)
{
	return SnorkelerProfileParse<EUwhPreferredPosition>(Text,
		[](EUwhPreferredPosition Value) -> FString { return GetPreferredPositionLabel(Value); }, Out);
}
