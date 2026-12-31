// Underwater Hockey - shared underwater-hockey types.
#pragma once

#include "CoreMinimal.h"
// FSnorkelerSkills::MakeRandom takes an FRandomStream&. CoreMinimal.h already pulls it in, but the
// include is spelled out so this header does not depend on that staying true.
#include "Math/RandomStream.h"
#include "UwhTypes.generated.h"

/** The two CMAS underwater-hockey teams. The player is White and defends the WEST goal. */
UENUM(BlueprintType)
enum class EUwhTeam : uint8
{
	White	UMETA(DisplayName = "White"),
	Black	UMETA(DisplayName = "Black"),
};

/** CMAS playing-area size in the 50 m pool (docs/sim_harness.md, UwhCourtGeometry.h). */
UENUM(BlueprintType)
enum class EUwhCourtSize : uint8
{
	/** 25 x 15 m (CMAS championship maximum, shipped level court). */
	Standard	UMETA(DisplayName = "Standard (25x15 m)"),
	/** 21 x 12 m (CMAS club court, same centre, 3 m goals and fixed CMAS arcs/spots). */
	Club		UMETA(DisplayName = "Club (21x12 m)"),
	Count		UMETA(Hidden),
};

FORCEINLINE const TCHAR* UwhCourtSizeToken(EUwhCourtSize Size)
{
	return (Size == EUwhCourtSize::Club) ? TEXT("club") : TEXT("standard");
}

FORCEINLINE bool UwhCourtSizeFromString(const FString& In, EUwhCourtSize& Out)
{
	const FString S = In.TrimStartAndEnd();
	if (S.IsEmpty() || S.Equals(TEXT("standard"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("std"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("25x15"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("25x15m"), ESearchCase::IgnoreCase))
	{
		Out = EUwhCourtSize::Standard;
		return true;
	}
	if (S.Equals(TEXT("club"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("21x12"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("21x12m"), ESearchCase::IgnoreCase))
	{
		Out = EUwhCourtSize::Club;
		return true;
	}
	return false;
}

/** Pool basin size (docs/venues.md, UwhCourtGeometry.h). 25 m pool plays Club (21 x 12 m) court only. */
UENUM(BlueprintType)
enum class EUwhPoolSize : uint8
{
	/** 50 x 25 m Olympic FR pool (10 lanes x 2.5 m). Supports Standard and Club courts. */
	Pool50m		UMETA(DisplayName = "50 m"),
	/** 25 x 16 m club pool (6 lanes x 2.5 m + 0.5 m edges). Club (21 x 12 m) court only. */
	Pool25m		UMETA(DisplayName = "25 m"),
	Count		UMETA(Hidden),
};

FORCEINLINE const TCHAR* UwhPoolSizeToken(EUwhPoolSize PoolSize)
{
	return (PoolSize == EUwhPoolSize::Pool25m) ? TEXT("25m") : TEXT("50m");
}

FORCEINLINE bool UwhPoolSizeFromString(const FString& In, EUwhPoolSize& Out)
{
	const FString S = In.TrimStartAndEnd();
	if (S.IsEmpty() || S.Equals(TEXT("50m"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("50"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("olympic"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("long"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("50x25"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("50x25m"), ESearchCase::IgnoreCase))
	{
		Out = EUwhPoolSize::Pool50m;
		return true;
	}
	if (S.Equals(TEXT("25m"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("25"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("club"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("short"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("25x16"), ESearchCase::IgnoreCase)
		|| S.Equals(TEXT("25x16m"), ESearchCase::IgnoreCase))
	{
		Out = EUwhPoolSize::Pool25m;
		return true;
	}
	return false;
}

FORCEINLINE EUwhCourtSize UwhEffectiveCourtSize(EUwhPoolSize PoolSize, EUwhCourtSize Requested)
{
	return (PoolSize == EUwhPoolSize::Pool25m) ? EUwhCourtSize::Club : Requested;
}

/** Where a swimmer stands in the substitution system (docs/substitutions.md). Only Active swimmers are
    in the match: on a roster, able to touch the puck, sent back to a wall at a restart. */
UENUM(BlueprintType)
enum class EUwhSubStatus : uint8
{
	/** In the game. */
	Active		UMETA(DisplayName = "Active"),
	/** On the bench, in the team's substitution box. */
	Bench		UMETA(DisplayName = "Bench"),
	/** Called off: swimming to the substitution box, already out of the game. */
	ToBench		UMETA(DisplayName = "To bench"),
};

/** The human's side of a substitution, for the HUD and the touch STICK button. */
UENUM(BlueprintType)
enum class EUwhBenchState : uint8
{
	/** In the game (or no substitutes in this setup). */
	None		UMETA(DisplayName = "None"),
	/** Subbed off and held in the box; STICK calls the sub back. */
	SubbedOff	UMETA(DisplayName = "Subbed off"),
	/** Called: the stand-in is swimming to the box; still held. */
	SubCalled	UMETA(DisplayName = "Sub called"),
	/** The stand-in has reached the box: swim out to rejoin. */
	FreeToRejoin UMETA(DisplayName = "Free to rejoin"),
};

/**
 * One playing position. Real underwater-hockey formations are named offensive-leaning players
 * first, then defensive: "3-3" is Left Forward / Centre Forward / Right Forward | Left Back /
 * Centre Back / Right Back. Alternatives use Wings (LW / RW), a Centre (C) playing as a mid, and a
 * Full Back (FB) sweeping in front of the goal.
 *
 * NOTE on L / R: every slot in the AI's table is expressed in the PLAY frame, i.e. relative to the
 * "strong side" (the side wall the puck is nearest). In that frame the R* positions are the
 * strong-side (wall-side) players and the L* positions are the weak-side (open-water) players, so
 * the table mirrors automatically when play switches walls - exactly as the wiki describes 3-3
 * ("with play on the right ... play on the left mirrors").
 */
UENUM(BlueprintType)
enum class EUwhPosition : uint8
{
	LF	UMETA(DisplayName = "Left forward"),
	CF	UMETA(DisplayName = "Centre forward"),
	RF	UMETA(DisplayName = "Right forward"),
	LW	UMETA(DisplayName = "Left wing"),
	C	UMETA(DisplayName = "Centre"),
	RW	UMETA(DisplayName = "Right wing"),
	LB	UMETA(DisplayName = "Left back"),
	CB	UMETA(DisplayName = "Centre back"),
	RB	UMETA(DisplayName = "Right back"),
	FB	UMETA(DisplayName = "Full back"),
};

/** How a position behaves, on top of where its slot sits. Forwards work ahead of the puck; wings
    are mids (the strong-side wing drives the puck from behind it, the weak-side wing waits off the
    wall as the swing receiver); the centre distributes from behind the puck in the middle; backs
    cover the ground to our own goal; the full back is the deepest man and the stopper. */
UENUM(BlueprintType)
enum class EUwhPositionClass : uint8
{
	Forward		UMETA(DisplayName = "Forward"),
	Wing		UMETA(DisplayName = "Wing"),
	Centre		UMETA(DisplayName = "Centre"),
	Back		UMETA(DisplayName = "Back"),
	FullBack	UMETA(DisplayName = "Full back"),
};

/**
 * The player's preferred line on the team (docs/player_profile.md). Coarse on purpose: the five
 * formations field different sets of EUwhPosition values (3-3 has no wings, 2-2-2 has no centre, and
 * the L / R letters are the play-frame weak / strong side rather than a fixed side of the pool), so a
 * specific position cannot mean the same thing in all of them. Each preference maps into every
 * formation through an ordered fallback list (ASnorkelerAIController::ResolvePreferredPosition).
 * Display names are the menu tile labels.
 */
UENUM(BlueprintType)
enum class EUwhPreferredPosition : uint8
{
	/** No preference: the formation's first slot (LF), as before the option existed. */
	Any		UMETA(DisplayName = "ANY"),
	/** CF, else LF / RF. */
	Forward	UMETA(DisplayName = "FORWARD"),
	/** LW / RW, else the weak-side forward (LF), which plays the same swing-receiver role. */
	Wing	UMETA(DisplayName = "WING"),
	/** C, else CB / FB, else the strong-side wing (RW). */
	Centre	UMETA(DisplayName = "CENTRE"),
	/** CB, else FB, else RB / LB. */
	Back	UMETA(DisplayName = "BACK"),
	Count	UMETA(Hidden),
};

/** Which generated body a swimmer wears (SnorkelerBodyMesh.*). Presentation only: the joint tree, every
    length gameplay reads and the kit are identical, so both play exactly the same. */
UENUM(BlueprintType)
enum class ESnorkelerBodyType : uint8
{
	Male	UMETA(DisplayName = "MALE"),
	Female	UMETA(DisplayName = "FEMALE"),
	Count	UMETA(Hidden),
};

/** Which hand holds the pusher. Left mirrors the stick, the glove, the stick-arm pose and reach, the
    glove plant and the referee signals across the body's midline. */
UENUM(BlueprintType)
enum class ESnorkelerHandedness : uint8
{
	Right	UMETA(DisplayName = "RIGHT-HANDED"),
	Left	UMETA(DisplayName = "LEFT-HANDED"),
	Count	UMETA(Hidden),
};

FORCEINLINE const TCHAR* UwhPreferredPositionName(EUwhPreferredPosition Preference)
{
	switch (Preference)
	{
	case EUwhPreferredPosition::Forward: return TEXT("Forward");
	case EUwhPreferredPosition::Wing:    return TEXT("Wing");
	case EUwhPreferredPosition::Centre:  return TEXT("Centre");
	case EUwhPreferredPosition::Back:    return TEXT("Back");
	case EUwhPreferredPosition::Any:
	default:                             return TEXT("Any");
	}
}

/** The formations the AI knows. Named offensive line first, as the sport does. */
UENUM(BlueprintType)
enum class EUwhFormation : uint8
{
	F_3_3	UMETA(DisplayName = "3-3"),
	F_2_3_1	UMETA(DisplayName = "2-3-1"),
	F_3_2_1	UMETA(DisplayName = "3-2-1"),
	F_3_1_2	UMETA(DisplayName = "3-1-2"),
	F_2_2_2	UMETA(DisplayName = "2-2-2"),
};

FORCEINLINE const TCHAR* UwhFormationName(EUwhFormation Formation)
{
	switch (Formation)
	{
	case EUwhFormation::F_2_3_1: return TEXT("2-3-1");
	case EUwhFormation::F_3_2_1: return TEXT("3-2-1");
	case EUwhFormation::F_3_1_2: return TEXT("3-1-2");
	case EUwhFormation::F_2_2_2: return TEXT("2-2-2");
	case EUwhFormation::F_3_3:
	default:                     return TEXT("3-3");
	}
}

FORCEINLINE const TCHAR* UwhPositionName(EUwhPosition Position)
{
	switch (Position)
	{
	case EUwhPosition::CF: return TEXT("CF");
	case EUwhPosition::RF: return TEXT("RF");
	case EUwhPosition::LW: return TEXT("LW");
	case EUwhPosition::C:  return TEXT("C");
	case EUwhPosition::RW: return TEXT("RW");
	case EUwhPosition::LB: return TEXT("LB");
	case EUwhPosition::CB: return TEXT("CB");
	case EUwhPosition::RB: return TEXT("RB");
	case EUwhPosition::FB: return TEXT("FB");
	case EUwhPosition::LF:
	default:               return TEXT("LF");
	}
}

FORCEINLINE const TCHAR* UwhPositionClassName(EUwhPositionClass InClass)
{
	switch (InClass)
	{
	case EUwhPositionClass::Wing:     return TEXT("Wing");
	case EUwhPositionClass::Centre:   return TEXT("Centre");
	case EUwhPositionClass::Back:     return TEXT("Back");
	case EUwhPositionClass::FullBack: return TEXT("FullBack");
	case EUwhPositionClass::Forward:
	default:                          return TEXT("Forward");
	}
}

/** "3-3" / "231" / "2-3-1" / "F_3_2_1" -> the enum. False (and Out untouched) if it is not one. */
FORCEINLINE bool UwhFormationFromString(const FString& In, EUwhFormation& Out)
{
	FString S = In.TrimStartAndEnd();
	if (S.StartsWith(TEXT("F_"), ESearchCase::IgnoreCase)) { S = S.RightChop(2); }
	S.ReplaceInline(TEXT("_"), TEXT("-"));
	S.ReplaceInline(TEXT(" "), TEXT(""));
	// Accept the dashless spelling too ("231"), because a console user will type it.
	FString Bare = S;
	Bare.ReplaceInline(TEXT("-"), TEXT(""));

	if (S == TEXT("3-3")   || Bare == TEXT("33"))  { Out = EUwhFormation::F_3_3;   return true; }
	if (S == TEXT("2-3-1") || Bare == TEXT("231")) { Out = EUwhFormation::F_2_3_1; return true; }
	if (S == TEXT("3-2-1") || Bare == TEXT("321")) { Out = EUwhFormation::F_3_2_1; return true; }
	if (S == TEXT("3-1-2") || Bare == TEXT("312")) { Out = EUwhFormation::F_3_1_2; return true; }
	if (S == TEXT("2-2-2") || Bare == TEXT("222")) { Out = EUwhFormation::F_2_2_2; return true; }
	return false;
}

/**
 * Where the match is between one buzzer and the next (docs/referees.md "Match phases"). Play is only
 * live in Playing; the three dead-ball phases run from a goal to the restart buzzer.
 */
UENUM(BlueprintType)
enum class EUwhMatchPhase : uint8
{
	/** Normal play; referees hold the triangle. Leaves on ScoreGoal. */
	Playing		UMETA(DisplayName = "Playing"),
	/** The goal referee surfaces and gives STOP then GOAL; every player heads for its wall. */
	GoalSignal	UMETA(DisplayName = "Goal signal"),
	/** The goal referee carries the puck back to the centre spot; everybody else takes its spot. */
	PuckReturn	UMETA(DisplayName = "Puck return"),
	/** Puck placed, referees and players in position, READY signal up; the buzzer follows. */
	Ready		UMETA(DisplayName = "Ready"),
};

FORCEINLINE const TCHAR* UwhMatchPhaseName(EUwhMatchPhase Phase)
{
	switch (Phase)
	{
	case EUwhMatchPhase::GoalSignal: return TEXT("GoalSignal");
	case EUwhMatchPhase::PuckReturn: return TEXT("PuckReturn");
	case EUwhMatchPhase::Ready:      return TEXT("Ready");
	case EUwhMatchPhase::Playing:
	default:                         return TEXT("Playing");
	}
}

/**
 * How the chief (deck) referee makes the start / stop signal heard underwater (docs/signals.md).
 * Chosen in the settings menu and persisted per user (USnorkelerSettings::SignalMode).
 */
UENUM(BlueprintType)
enum class EUwhSignalMode : uint8
{
	/** An electronic buzzer: an underwater speaker on the wall, keyed from the referees' table. */
	Buzzer	UMETA(DisplayName = "Electronic buzzer"),
	/** The deck referee, seated by the table, strikes a 5 ft steel pipe standing half submerged
	    against the wall with a 12 in pipe. */
	Pipe	UMETA(DisplayName = "Pipe strike"),
};

/** What a signal means: play starts (the restart after READY) or play stops (a goal). */
UENUM(BlueprintType)
enum class EUwhSignalKind : uint8
{
	Start	UMETA(DisplayName = "Start play"),
	Stop	UMETA(DisplayName = "Stop play"),
};

FORCEINLINE const TCHAR* UwhSignalModeName(EUwhSignalMode Mode)
{
	return (Mode == EUwhSignalMode::Pipe) ? TEXT("Pipe strike") : TEXT("Electronic buzzer");
}

/** "buzzer" / "b" / "electronic" / "pipe" / "p" / "0" / "1" -> the enum. False (Out untouched) otherwise. */
FORCEINLINE bool UwhSignalModeFromString(const FString& In, EUwhSignalMode& Out)
{
	const FString S = In.TrimStartAndEnd();
	if (S.StartsWith(TEXT("b"), ESearchCase::IgnoreCase) || S.StartsWith(TEXT("e"), ESearchCase::IgnoreCase) || S == TEXT("0"))
	{
		Out = EUwhSignalMode::Buzzer;
		return true;
	}
	if (S.StartsWith(TEXT("p"), ESearchCase::IgnoreCase) || S == TEXT("1"))
	{
		Out = EUwhSignalMode::Pipe;
		return true;
	}
	return false;
}

/** How a carried puck left a stick. A Drop is involuntary (the carrier left the bottom, surfaced
    or was reset); only a Bump or a Flick is a pass or a shot, which is what the coach-mode runtime
    counts as pass_sent (docs/coach_mode.md). */
UENUM(BlueprintType)
enum class EUwhPuckRelease : uint8
{
	Drop	UMETA(DisplayName = "Drop"),
	Bump	UMETA(DisplayName = "Bump"),
	Flick	UMETA(DisplayName = "Flick"),
};

/** The team that scores when the puck lands in a goal defended by DefendingTeam. */
FORCEINLINE EUwhTeam UwhOtherTeam(EUwhTeam Team)
{
	return (Team == EUwhTeam::White) ? EUwhTeam::Black : EUwhTeam::White;
}

FORCEINLINE const TCHAR* UwhTeamName(EUwhTeam Team)
{
	return (Team == EUwhTeam::White) ? TEXT("WHITE") : TEXT("BLACK");
}

/**
 * Per-player ability profile. Every swimmer (human or bot) carries one; ASnorkelerCharacter::ApplySkills()
 * pushes it into the movement component, the breath component and the puck bump / flick distances.
 * Bots also read ReactionMin/Max for their random reaction delay. Defaults reproduce the pre-skills
 * tuning exactly, so a default-constructed profile changes nothing.
 */
USTRUCT(BlueprintType)
struct FSnorkelerSkills
{
	GENERATED_BODY()

	/** Display name for logs / HUD. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") FString Name = TEXT("Player");
	/** Underwater cruise speed, cm/s (movement MaxUnderwaterSwimSpeed; the surface speed is 1.2x this). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") float SwimSpeed = 105.f;   // 150 -30% after device playtesting
	/** Sprint multiplier on the swim speed (movement SprintMultiplier). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") float SprintMultiplier = 1.6f;
	/** How far a full-power flick carries, cm (overrides the puck's FlickDistance; the held power scales
	    it, and the arc height comes from the puck's FlickPeakHeight). 152.5 = 122 + 25%. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") float FlickDistance = 152.5f;
	/** How far a bump (click) slides the puck, cm (puck BumpDistance). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") float BumpDistance = 122.f;
	/** Pick-up reach from the body, cm (ArmReach; BladeReach = 0.3 x this). StealRadius is a rule, not a skill. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") float Reach = 150.f;
	/** Resting breath-hold, seconds (breath BaseHoldSeconds). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") float LungCapacitySeconds = 39.f;   // 25 s, +20%, +30%
	/** Seconds at the surface to refill empty lungs (breath RecoverSeconds). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills") float AirRecoverySeconds = 5.2f;   // 4 s +30%
	/** Bots only: random reaction delay, seconds, sampled per event (puck loose, carrier change, kickoff). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills|Bot") float ReactionMin = 0.15f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skills|Bot") float ReactionMax = 0.7f;

	/** A plausible, distinct profile drawn from sensible ranges (implemented in SnorkelerCharacter.cpp). */
	static FSnorkelerSkills MakeRandom(FRandomStream& Rng, const FString& InName);
};
