// Underwater Hockey - coach-mode play data model, JSON loader, validator, pitch frame and vocabulary
// (docs/coach_mode.md "Part 1: the play format"). Plain C++ on purpose: nothing in here is
// reflected (no USTRUCT / UCLASS), so the format can change under Live Coding and the DebugGame
// sim DLL without a full rebuild. The reflected surface is UUwhPlaybookSubsystem /
// UUwhPlaybookLibrary in UwhPlaybookSubsystem.h.
//
// Ownership (M1): UwhPlaybook.cpp implements everything declared here. UwhPlaybookSubsystem.cpp
// and the AI controller consume it; SimHarness.cpp and the Python side consume BuildRunSpec.
#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "UwhTypes.h"
#include "UwhPlayExpr.h"

// ---------------------------------------------------------------------------
// Points and the pitch frame
// ---------------------------------------------------------------------------

/** How a point is written in a play (docs/coach_mode.md "The frame"). */
enum class EUwhPlayPointKind : uint8
{
	/** {"u": 0.62, "v": 0.94}: u along the attack direction (0 own goal line, 1 their goal line),
	    v across from the attacker's LEFT wall (0) to the RIGHT wall (1). */
	Pitch,
	/** "their_goal", "own_goal", "centre", "left_wall", "right_wall", "strong_wall", "weak_wall",
	    "own_corner_left", "own_corner_right", "their_corner_left", "their_corner_right", "puck",
	    "puck_rest", "carrier". */
	Landmark,
	/** {"from": "puck" | landmark | POS, "ahead": cm, "behind": cm, "side": cm}: offsets along the
	    attack direction (behind is stored as negative Ahead) and the attacker's right. */
	Relative,
	/** A key of the play's "points" table. */
	Named
};

struct FUwhPlayPoint
{
	EUwhPlayPointKind Kind = EUwhPlayPointKind::Pitch;
	double U = 0.5;
	double V = 0.5;
	/** Landmark name, "from" reference (landmark or position name), or the named-point key. */
	FString Name;
	double Ahead = 0.0;
	double Side = 0.0;
};

/**
 * The team-relative pitch frame. World = OwnGoalLine + A * u * Length + R * (v - 0.5) * Width,
 * with A the unit attack direction (+X for White, -X for Black) and R = Up x A the attacker's
 * right (+Y for White, -Y for Black; UE is left-handed). Court: X 1250..3750, Y 500..2000.
 */
struct FUwhPlayFrame
{
	EUwhTeam Team = EUwhTeam::White;
	FVector A = FVector(1, 0, 0);
	FVector R = FVector(0, 1, 0);
	/** Point on our own goal line at the pool's centre line, on the floor. */
	FVector OwnGoalLine = FVector(1250.0, 1250.0, -300.0);
	double Length = 2500.0;
	double Width = 1500.0;
	double FloorZ = -300.0;

	/** Frame for a team over the court box (min/max X = the goal lines, min/max Y = the side walls). */
	static FUwhPlayFrame For(EUwhTeam InTeam, const FBox& Court);
	/** u/v (0..1, unclamped) -> world at height Z. */
	FVector ToWorld(double U, double V, double Z) const;
	/** World -> u/v (unclamped). */
	void ToUV(const FVector& World, double& OutU, double& OutV) const;
	/** Unit vector toward the side wall the point is nearest ("strong side") and the other one. */
	FVector StrongWallDir(const FVector& World) const;
};

/** Live world facts a point resolution may need (built by the subsystem once per tick). */
struct FUwhPlayResolveContext
{
	FVector PuckLoc = FVector::ZeroVector;
	FVector PuckRest = FVector::ZeroVector;
	bool bHasPuck = false;
	/** World location of our carrier, if we have one; else the puck. */
	FVector CarrierLoc = FVector::ZeroVector;
	bool bHasCarrier = false;
	/** Our positions (position name -> world location) and theirs. */
	TMap<FString, FVector> Ours;
	TMap<FString, FVector> Theirs;
};

/** Resolve any point form to a world location on the floor plane (Z = FloorZ). Named points are
    looked up in `Named` (one level; a named point may itself be a landmark or relative point but not
    another named point). False with a message if a name is unknown or a "from" reference has nobody. */
bool UwhResolvePlayPoint(const FUwhPlayPoint& Point, const FUwhPlayFrame& Frame,
	const FUwhPlayResolveContext& Ctx, const TMap<FString, FUwhPlayPoint>& Named,
	FVector& OutWorld, FString* OutError = nullptr);

/** Is `Name` one of the landmark words? */
bool UwhIsPlayLandmark(const FString& Name);

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

/** The verbs (docs/coach_mode.md "Verbs"). Adding one means adding to UwhPlayVerbs() too. */
enum class EUwhPlayVerb : uint8
{
	Default,     // fall through to the normal tree this tick
	GoTo,        // Target, Speed, Depth
	Hold,        // Target, Face
	ChasePuck,
	Press,       // Contain
	Steal,       // Contain
	CarryTo,     // Target, Style
	PassTo,      // Receiver, Kind, Lead, bRequireClearLane
	Shoot,
	Dump,        // Target or bDumpAwayFromThreat
	Surface,
	Dive,
	StayDown,
	Screen,      // ScreenOpponent, ScreenFrom
	Face,        // Face
	Wait
};

enum class EUwhPlaySpeed : uint8 { Cruise, Sprint };
enum class EUwhPlayDepth : uint8 { Auto, Bottom, Surface };
enum class EUwhCarryStyle : uint8 { Direct, Wall, Shield };
enum class EUwhPassKind : uint8 { Auto, Bump, Flick };
enum class EUwhContainSide : uint8 { None, Open, Wall };

struct FUwhPlayAction
{
	EUwhPlayVerb Verb = EUwhPlayVerb::Default;
	bool bHasTarget = false;
	FUwhPlayPoint Target;
	bool bHasFace = false;
	FUwhPlayPoint Face;
	EUwhPlaySpeed Speed = EUwhPlaySpeed::Cruise;
	EUwhPlayDepth Depth = EUwhPlayDepth::Auto;
	EUwhCarryStyle Style = EUwhCarryStyle::Direct;
	EUwhPassKind Kind = EUwhPassKind::Auto;
	EUwhContainSide Contain = EUwhContainSide::None;
	/** Seconds of receiver velocity to lead a pass by; < 0 = the controller's PassLeadSeconds. */
	float Lead = -1.f;
	bool bRequireClearLane = false;
	/** pass_to: the receiving position name. */
	FString Receiver;
	/** screen: "nearest" or one of THEIR position names. */
	FString ScreenOpponent;
	FUwhPlayPoint ScreenFrom;
	/** dump: away from the nearest threat instead of toward Target. */
	bool bDumpAwayFromThreat = false;
};

// ---------------------------------------------------------------------------
// Rules, phases, expectations, setup, formation override, the play
// ---------------------------------------------------------------------------

struct FUwhPlayRule
{
	/** "<phase>/<POS>#<n>" by default; a rule may name itself with "id". */
	FString Id;
	/** Empty = always. Shared so the rule struct stays copyable. */
	TSharedPtr<UwhExpr::Expr> When;
	/** Either an action or a nested rule list (the sub-tree form). */
	bool bNested = false;
	FUwhPlayAction Action;
	TArray<FUwhPlayRule> Nested;
};

struct FUwhPlayTransition
{
	FString To;
	/** "manual" is stored as bManual with When null. */
	bool bManual = false;
	TSharedPtr<UwhExpr::Expr> When;
};

struct FUwhPlayPhase
{
	FString Id;
	FString Caption;
	/** Position name (LF..FB) or "*" -> ordered rule list. */
	TMap<FString, TArray<FUwhPlayRule>> Rules;
	TArray<FUwhPlayTransition> Next;
	bool bTerminal = false;
	bool bPauseOnEnter = false;
};

struct FUwhPlayExpect
{
	FString Id;
	FString Text;
	/** "by": seconds of play time by which When must have been true. < 0 when bNever. */
	float By = -1.f;
	/** "never": When must not become true while Until is false (Until null = for the whole play). */
	bool bNever = false;
	TSharedPtr<UwhExpr::Expr> When;
	TSharedPtr<UwhExpr::Expr> Until;
	/** Optional gate: the check only arms once After has been true (used by corridor-style checks). */
	TSharedPtr<UwhExpr::Expr> After;
};

enum class EUwhOpponentMode : uint8 { Default, Static, Passive, Scripted };
enum class EUwhBreathMode : uint8 { Real, Generous, Off };

struct FUwhPlayerSetup
{
	bool bHasAt = false;
	FUwhPlayPoint At;
	bool bDown = true;
	/** 0..1, or < 0 for full. */
	float Breath = -1.f;
	/** For an opponent under "scripted": the coach's sentence for that player (converted separately). */
	FString Script;
};

struct FUwhPlaySetup
{
	/** Plain restart from the walls (the game mode's ResetMatch + buzzer); overrides the rest. */
	bool bKickoff = false;
	bool bHasPuck = false;
	FUwhPlayPoint Puck;
	/** Our position that starts with the puck ("" = nobody). */
	FString Carrier;
	/** Per-position placement; "*" is the default for the unnamed. */
	TMap<FString, FUwhPlayerSetup> Players;
	bool bHasDefault = false;
	FUwhPlayerSetup Default;
	/** Our roster (position names) when short-handed; empty = the formation's six. */
	TArray<FString> Roster;

	EUwhOpponentMode Opponents = EUwhOpponentMode::Default;
	TMap<FString, FUwhPlayerSetup> OpponentPlayers;
	FString OpponentCarrier;
	/** Their roster size; < 0 = six. */
	int32 OpponentCount = -1;
	/** Staging hook: "", "mirror_surface", "advantage_line", "advantage_taker". */
	FString OpponentStart;
	/** setup.opponent_skills: position (or "*") -> FSnorkelerSkills field -> value, applied on top of
	    the demo profile ("their striker is faster": {"CF": {"SwimSpeed": 190}}). */
	TMap<FString, TMap<FString, double>> OpponentSkills;

	EUwhBreathMode Breath = EUwhBreathMode::Generous;
	int32 Referees = 0;
	int32 Seed = 7;
	/** Play length when no terminal phase ends it (s). */
	float Seconds = 40.f;
};

struct FUwhSlotXY
{
	float Ahead = 0.f;
	float Side = 0.f;
};

/** One position's override of the built-in FSnorkelerAiPositionDef row (play-frame centimetres:
    Side + = the STRONG side, as in the built-in tables). Anything not set keeps the built-in value. */
struct FUwhPositionOverride
{
	bool bHasLoose = false, bHasTeamCarries = false, bHasOpponentCarries = false;
	FUwhSlotXY Loose, TeamCarries, OpponentCarries;
	TOptional<bool> bCycles;
	TOptional<bool> bDeepSwingStarter;
	TOptional<bool> bSwingReceiver;
	/** For a "custom" base: the behaviour class of this position (Forward / Wing / Centre / Back / FullBack). */
	TOptional<EUwhPositionClass> Class;
};

struct FUwhFormationOverride
{
	/** The built-in table the override sits on. bCustom = no base: Positions must list all six. */
	EUwhFormation Base = EUwhFormation::F_3_3;
	bool bCustom = false;
	/** Dealing order for a custom base (formation order, offensive first). Empty = key order. */
	TArray<EUwhPosition> Order;
	TMap<EUwhPosition, FUwhPositionOverride> Positions;
};

struct FUwhPlay
{
	FString Name;
	int32 Version = 1;
	FString Description;
	FString Notes;
	/** "any", "White" or "Black". */
	FString TeamSpec = TEXT("any");
	bool bHasFormation = false;
	EUwhFormation Formation = EUwhFormation::F_3_3;
	bool bHasFormationOverride = false;
	FUwhFormationOverride FormationOverride;
	TMap<FString, FUwhPlayPoint> Points;
	FUwhPlaySetup Setup;
	TArray<FUwhPlayPhase> Phases;
	TArray<FUwhPlayExpect> Expect;
	/** The text it was loaded from, for the run file's echo. */
	FString SourceJson;

	/** Index of the phase with this id, or INDEX_NONE. "end" is accepted as a synonym for the first
	    terminal phase named "end" if present, else means "finished". */
	int32 FindPhase(const FString& Id) const;
	bool IsFormationOnly() const { return Phases.Num() == 0; }
};

// ---------------------------------------------------------------------------
// Vocabulary (single source of truth for the validator, the dump and the sensor adapter)
// ---------------------------------------------------------------------------

struct FUwhVerbDef
{
	EUwhPlayVerb Verb;
	const TCHAR* Name;
	/** Comma-separated parameter names, for the dump. */
	const TCHAR* Params;
	const TCHAR* Note;
};

enum class EUwhSensorType : uint8 { Bool, Number, String };
/** Where a sensor may be used. Per-tick sensors work everywhere; "me.*" needs a bot, so it is
    rejected in phase transitions and expectations; aggregates are run-level and only valid in
    expectations. */
enum class EUwhSensorScope : uint8 { Any, BotOnly, ExpectOnly };

struct FUwhSensorDef
{
	/** Canonical path as UwhExpr reports it ("me.dist_to", "event.pass_received", "threat"). The
	    "player.<x>" and "opponent.<x>" paths mirror every "me.<x>" sensor with a position argument
	    first; they are generated, not listed. */
	const TCHAR* Path;
	EUwhSensorType Type;
	/** Number of raw arguments (after the position argument for player/opponent forms); -1 = 0 or 1. */
	int32 Args;
	EUwhSensorScope Scope;
	const TCHAR* Note;
};

const TArray<FUwhVerbDef>& UwhPlayVerbs();
const TArray<FUwhSensorDef>& UwhPlaySensors();
const TArray<FString>& UwhPlayLandmarks();
/** The ten position names in enum order. */
const TArray<FString>& UwhPlayPositionNames();
bool UwhPositionFromName(const FString& Name, EUwhPosition& Out);
const TCHAR* UwhPlayVerbName(EUwhPlayVerb Verb);

// ---------------------------------------------------------------------------
// Loader / validator / run-spec builder
// ---------------------------------------------------------------------------

class FUwhPlayLoader
{
public:
	/** Parse and validate. False with every error found (not just the first). */
	static bool Load(const FString& Json, FUwhPlay& Out, TArray<FString>& OutErrors);
	static bool LoadFromObject(const TSharedRef<FJsonObject>& Obj, FUwhPlay& Out, TArray<FString>& OutErrors);

	/** Structural checks on a parsed play: phase ids unique, every "next.to" exists (or is "end"),
	    every non-terminal phase has a next, rules only name positions of the play's formation (or
	    any position for "custom" / no formation), every verb has the parameters it needs, every
	    condition parses and reads only vocabulary sensors with the right arity and scope ("me" is
	    not allowed in next / expect), every point form is well-formed and named points exist,
	    positions are never placed inside GoalKeepOut, expect entries have exactly one of by / never,
	    and a "custom" formation override lists six positions. Warnings (unused points, a phase
	    nobody can reach) go to OutWarnings when given. */
	static bool Validate(const FUwhPlay& Play, TArray<FString>& OutErrors, TArray<FString>* OutWarnings = nullptr);

	/** The vocabulary as JSON: {"verbs":[{name,params,note}], "sensors":[{path,type,args,scope,note}],
	    "landmarks":[...], "positions":[...], "point_forms":[...], "frame": {...}}. The converter's
	    prompt is built from this. */
	static FString DumpVocabulary();

	/** Translate a play's "setup" into a docs/sim_harness.md run spec for the headless harness / PIE:
	    "name", "seed", "seconds", "formations" (ours from the play, theirs 3-3 unless the other play
	    says otherwise), "referees", "bots" (ours then theirs, wall Y spread as the game mode does;
	    rosters honoured), "place" (u/v -> world through the frame, "down", "breath"), "puck",
	    "carrier" (bot index), "human": "spectator", and "plays": {"<Team>": <the play's own JSON>}.
	    With bKickoff it emits the line-up only. OpponentPlay may be null. */
	static TSharedPtr<FJsonObject> BuildRunSpec(const FUwhPlay& Play, EUwhTeam OurTeam, const FBox& Court,
		const FUwhPlay* OpponentPlay, const FString& RunName);
};
