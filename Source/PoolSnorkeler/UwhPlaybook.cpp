// Underwater Hockey - coach-mode play data model: the pitch frame, point resolution, the verb and
// sensor vocabulary, the JSON loader, the validator, the vocabulary dump and the run-spec builder.
// See UwhPlaybook.h and docs/coach_mode.md "Part 1: the play format".
//
// Everything here is plain C++ over the engine's containers - no USTRUCTs, no reflection - so the
// play format can change under Live Coding and inside the DebugGame sim DLL without a full rebuild.
// Nothing in this file touches the world: it turns text into data and data into a run spec, which
// is what makes it testable from Python and from the headless harness alike.

#include "UwhPlaybook.h"

#include "PoolSnorkeler.h"
// The AI's own formation rows, so the validator and the run-spec builder read exactly the table the
// bots read (which positions a formation fields, and in what order it deals them) instead of a
// second copy of the same numbers drifting out of step.
#include "SnorkelerAiFormationTable.h"

#include "Policies/PrettyJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
	// UBT unity-builds the module, which merges every .cpp's anonymous namespace into one, so every
	// file-local name here carries a "UwhPlay" prefix (same rule as SnorkelerGameMode.cpp).

	// -----------------------------------------------------------------------
	// Constants
	// -----------------------------------------------------------------------

	/** The court when the caller hands us a degenerate box (docs/coach_mode.md "Conventions"). */
	const FBox UwhPlayDefaultCourt(FVector(1250.0, 500.0, -300.0), FVector(3750.0, 2000.0, -10.0));

	/** Mirrors ASnorkelerAIController::GoalKeepOut (250 cm). A copy rather than a CDO read: this file
	    is deliberately free of actor dependencies so the validator runs anywhere, and the number is
	    only used for a staging warning. */
	const double UwhPlayGoalKeepOut = 250.0;

	/** Z a placed swimmer gets: the bottom rest height (floor + the 40 cm swim capsule) or the
	    surface float height. Same two numbers docs/sim_harness.md's `place` uses. */
	const double UwhPlayBottomZ = -260.0;
	const double UwhPlaySurfaceZ = -65.0;

	/** The pool's Y extent, for the wall spread the game mode gives N bots on one wall. */
	const double UwhPlayPoolWidthY = 2500.0;

	// -----------------------------------------------------------------------
	// JSON reading helpers (all total: a missing or wrong-typed field yields the default)
	// -----------------------------------------------------------------------

	double UwhPlayNumber(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, double Default)
	{
		double V = Default;
		if (Obj.IsValid() && Obj->TryGetNumberField(Field, V)) { return V; }
		return Default;
	}

	FString UwhPlayString(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, const FString& Default)
	{
		FString V;
		if (Obj.IsValid() && Obj->TryGetStringField(Field, V)) { return V; }
		return Default;
	}

	bool UwhPlayBool(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, bool bDefault)
	{
		bool V = bDefault;
		if (Obj.IsValid() && Obj->TryGetBoolField(Field, V)) { return V; }
		return bDefault;
	}

	bool UwhPlayHasField(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field)
	{
		return Obj.IsValid() && Obj->HasField(Field);
	}

	/** The object a field holds, or null. */
	TSharedPtr<FJsonObject> UwhPlayObjectField(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Found = nullptr;
		if (Obj.IsValid() && Obj->TryGetObjectField(Field, Found) && Found && Found->IsValid())
		{
			return *Found;
		}
		return nullptr;
	}

	/** An FJsonObject key as an FString. FJsonObject's key type is UE::FSharedString in 5.8 and
	    FString in the legacy configuration; both answer operator*, so this works either way. */
	template <typename KeyType>
	FString UwhPlayKey(const KeyType& Key)
	{
		return FString(*Key);
	}

	// -----------------------------------------------------------------------
	// Expressions
	// -----------------------------------------------------------------------

	/** Parse a condition string, reporting a failure as "<where>: ... (at character n)". Returns
	    null on failure; an empty string is "always" and also returns null, so the caller must know
	    which of the two it asked for (every caller checks the text first). */
	TSharedPtr<UwhExpr::Expr> UwhPlayParseExpr(const FString& Text, const FString& Where, TArray<FString>& Errors)
	{
		TSharedPtr<UwhExpr::Expr> Parsed = MakeShared<UwhExpr::Expr>();
		const std::string Source(TCHAR_TO_UTF8(*Text));
		std::string Error;
		size_t ErrorPos = 0;
		if (!UwhExpr::Expr::Parse(Source, *Parsed, Error, ErrorPos))
		{
			Errors.Add(FString::Printf(TEXT("%s: \"%s\" - %s (at character %d)"),
				*Where, *Text, UTF8_TO_TCHAR(Error.c_str()), static_cast<int32>(ErrorPos)));
			return nullptr;
		}
		return Parsed;
	}

	// -----------------------------------------------------------------------
	// Formations
	// -----------------------------------------------------------------------

	/** The five formations, in the order the vocabulary dump lists them. The ROWS themselves (and
	    therefore the dealing order of each one) come from SnorkelerAiFormationTable.h. */
	const EUwhFormation UwhPlayFormationList[] =
	{
		EUwhFormation::F_3_3, EUwhFormation::F_2_3_1, EUwhFormation::F_3_2_1,
		EUwhFormation::F_3_1_2, EUwhFormation::F_2_2_2
	};

	/** How many positions a formation fields (six today, clamped so a malformed row cannot overrun). */
	int32 UwhPlayFormationCount(EUwhFormation Formation)
	{
		return FMath::Clamp(SnorkelerAiGetFormation(Formation).Count, 0, 6);
	}

	/** The Nth position of a formation in DEALING order - the order the AI hands positions out in as
	    it walks its name-sorted team roster, which is what BuildRunSpec's bot names are built to match. */
	EUwhPosition UwhPlayFormationPosition(EUwhFormation Formation, int32 Index)
	{
		const FSnorkelerAiFormationDef& Def = SnorkelerAiGetFormation(Formation);
		return Def.Positions[FMath::Clamp(Index, 0, 5)].Position;
	}

	bool UwhPlayFormationHas(EUwhFormation Formation, EUwhPosition Position)
	{
		return SnorkelerAiFindPosition(Formation, Position) != nullptr;
	}

	// -----------------------------------------------------------------------
	// Small enum <-> word tables
	// -----------------------------------------------------------------------

	bool UwhPlaySpeedFromName(const FString& Name, EUwhPlaySpeed& Out)
	{
		if (Name.Equals(TEXT("cruise"), ESearchCase::IgnoreCase)) { Out = EUwhPlaySpeed::Cruise; return true; }
		if (Name.Equals(TEXT("sprint"), ESearchCase::IgnoreCase)) { Out = EUwhPlaySpeed::Sprint; return true; }
		return false;
	}

	bool UwhPlayDepthFromName(const FString& Name, EUwhPlayDepth& Out)
	{
		if (Name.Equals(TEXT("auto"), ESearchCase::IgnoreCase))    { Out = EUwhPlayDepth::Auto;    return true; }
		if (Name.Equals(TEXT("bottom"), ESearchCase::IgnoreCase))  { Out = EUwhPlayDepth::Bottom;  return true; }
		if (Name.Equals(TEXT("surface"), ESearchCase::IgnoreCase)) { Out = EUwhPlayDepth::Surface; return true; }
		return false;
	}

	bool UwhPlayStyleFromName(const FString& Name, EUwhCarryStyle& Out)
	{
		if (Name.Equals(TEXT("direct"), ESearchCase::IgnoreCase)) { Out = EUwhCarryStyle::Direct; return true; }
		if (Name.Equals(TEXT("wall"), ESearchCase::IgnoreCase))   { Out = EUwhCarryStyle::Wall;   return true; }
		if (Name.Equals(TEXT("shield"), ESearchCase::IgnoreCase)) { Out = EUwhCarryStyle::Shield; return true; }
		return false;
	}

	bool UwhPlayPassKindFromName(const FString& Name, EUwhPassKind& Out)
	{
		if (Name.Equals(TEXT("auto"), ESearchCase::IgnoreCase))  { Out = EUwhPassKind::Auto;  return true; }
		if (Name.Equals(TEXT("bump"), ESearchCase::IgnoreCase))  { Out = EUwhPassKind::Bump;  return true; }
		if (Name.Equals(TEXT("flick"), ESearchCase::IgnoreCase)) { Out = EUwhPassKind::Flick; return true; }
		return false;
	}

	bool UwhPlayContainFromName(const FString& Name, EUwhContainSide& Out)
	{
		if (Name.Equals(TEXT("none"), ESearchCase::IgnoreCase)) { Out = EUwhContainSide::None; return true; }
		if (Name.Equals(TEXT("open"), ESearchCase::IgnoreCase)) { Out = EUwhContainSide::Open; return true; }
		if (Name.Equals(TEXT("wall"), ESearchCase::IgnoreCase)) { Out = EUwhContainSide::Wall; return true; }
		return false;
	}

	bool UwhPlayOpponentModeFromName(const FString& Name, EUwhOpponentMode& Out)
	{
		if (Name.Equals(TEXT("default"), ESearchCase::IgnoreCase))  { Out = EUwhOpponentMode::Default;  return true; }
		if (Name.Equals(TEXT("static"), ESearchCase::IgnoreCase))   { Out = EUwhOpponentMode::Static;   return true; }
		if (Name.Equals(TEXT("passive"), ESearchCase::IgnoreCase))  { Out = EUwhOpponentMode::Passive;  return true; }
		if (Name.Equals(TEXT("scripted"), ESearchCase::IgnoreCase)) { Out = EUwhOpponentMode::Scripted; return true; }
		return false;
	}

	const TCHAR* UwhPlayOpponentModeName(EUwhOpponentMode Mode)
	{
		switch (Mode)
		{
		case EUwhOpponentMode::Static:   return TEXT("static");
		case EUwhOpponentMode::Passive:  return TEXT("passive");
		case EUwhOpponentMode::Scripted: return TEXT("scripted");
		case EUwhOpponentMode::Default:
		default:                         return TEXT("default");
		}
	}

	bool UwhPlayBreathModeFromName(const FString& Name, EUwhBreathMode& Out)
	{
		if (Name.Equals(TEXT("real"), ESearchCase::IgnoreCase))     { Out = EUwhBreathMode::Real;     return true; }
		if (Name.Equals(TEXT("generous"), ESearchCase::IgnoreCase)) { Out = EUwhBreathMode::Generous; return true; }
		if (Name.Equals(TEXT("off"), ESearchCase::IgnoreCase))      { Out = EUwhBreathMode::Off;      return true; }
		return false;
	}

	const TCHAR* UwhPlayBreathModeName(EUwhBreathMode Mode)
	{
		switch (Mode)
		{
		case EUwhBreathMode::Real: return TEXT("real");
		case EUwhBreathMode::Off:  return TEXT("off");
		case EUwhBreathMode::Generous:
		default:                   return TEXT("generous");
		}
	}

	bool UwhPlayPositionClassFromName(const FString& Name, EUwhPositionClass& Out)
	{
		if (Name.Equals(TEXT("Forward"), ESearchCase::IgnoreCase))  { Out = EUwhPositionClass::Forward;  return true; }
		if (Name.Equals(TEXT("Wing"), ESearchCase::IgnoreCase))     { Out = EUwhPositionClass::Wing;     return true; }
		if (Name.Equals(TEXT("Centre"), ESearchCase::IgnoreCase)
			|| Name.Equals(TEXT("Center"), ESearchCase::IgnoreCase)) { Out = EUwhPositionClass::Centre;  return true; }
		if (Name.Equals(TEXT("Back"), ESearchCase::IgnoreCase))     { Out = EUwhPositionClass::Back;     return true; }
		if (Name.Equals(TEXT("FullBack"), ESearchCase::IgnoreCase)
			|| Name.Equals(TEXT("Full back"), ESearchCase::IgnoreCase)) { Out = EUwhPositionClass::FullBack; return true; }
		return false;
	}
}

// ---------------------------------------------------------------------------
// The pitch frame
// ---------------------------------------------------------------------------

FUwhPlayFrame FUwhPlayFrame::For(EUwhTeam InTeam, const FBox& Court)
{
	// A degenerate box (an uninitialised arena, a caller that has no pool yet) falls back on the
	// documented court rather than producing a frame that divides by zero.
	FBox Box = Court;
	if (!Box.IsValid || (Box.Max.X - Box.Min.X) < 1.0 || (Box.Max.Y - Box.Min.Y) < 1.0)
	{
		Box = UwhPlayDefaultCourt;
	}

	FUwhPlayFrame Frame;
	Frame.Team = InTeam;
	Frame.Length = Box.Max.X - Box.Min.X;
	Frame.Width = Box.Max.Y - Box.Min.Y;
	// The box's floor when it has one (the water box runs -300..-10); never the deck.
	Frame.FloorZ = (Box.Min.Z < 0.0) ? Box.Min.Z : -300.0;

	// A is the unit attack direction. White defends the WEST goal (court X min) and attacks EAST.
	Frame.A = (InTeam == EUwhTeam::White) ? FVector(1.0, 0.0, 0.0) : FVector(-1.0, 0.0, 0.0);
	// R = Up x A is the attacker's right: +Y for White, -Y for Black (UE is left-handed).
	Frame.R = FVector::CrossProduct(FVector::UpVector, Frame.A);

	const double CentreY = (Box.Min.Y + Box.Max.Y) * 0.5;
	Frame.OwnGoalLine = FVector((InTeam == EUwhTeam::White) ? Box.Min.X : Box.Max.X, CentreY, Frame.FloorZ);
	return Frame;
}

FVector FUwhPlayFrame::ToWorld(double U, double V, double Z) const
{
	FVector World = OwnGoalLine + A * (U * Length) + R * ((V - 0.5) * Width);
	World.Z = Z;
	return World;
}

void FUwhPlayFrame::ToUV(const FVector& World, double& OutU, double& OutV) const
{
	const FVector Delta = World - OwnGoalLine;
	OutU = (Length != 0.0) ? (FVector::DotProduct(Delta, A) / Length) : 0.0;
	OutV = (Width != 0.0) ? (FVector::DotProduct(Delta, R) / Width + 0.5) : 0.5;
}

FVector FUwhPlayFrame::StrongWallDir(const FVector& World) const
{
	double U = 0.0;
	double V = 0.5;
	ToUV(World, U, V);
	// Dead centre counts as the attacker's right, so the answer is never the zero vector.
	return (V >= 0.5) ? R : -R;
}

// ---------------------------------------------------------------------------
// Landmarks and point resolution
// ---------------------------------------------------------------------------

const TArray<FString>& UwhPlayLandmarks()
{
	static const TArray<FString> Landmarks =
	{
		TEXT("own_goal"), TEXT("their_goal"), TEXT("centre"),
		TEXT("left_wall"), TEXT("right_wall"), TEXT("strong_wall"), TEXT("weak_wall"),
		TEXT("own_corner_left"), TEXT("own_corner_right"),
		TEXT("their_corner_left"), TEXT("their_corner_right"),
		TEXT("puck"), TEXT("puck_rest"), TEXT("carrier")
	};
	return Landmarks;
}

bool UwhIsPlayLandmark(const FString& Name)
{
	for (const FString& Landmark : UwhPlayLandmarks())
	{
		if (Landmark.Equals(Name, ESearchCase::IgnoreCase)) { return true; }
	}
	return false;
}

namespace
{
	/** The puck's u, or the middle of the pitch when there is no puck - what the wall landmarks are
	    measured at ("the point on the left wall level with the puck"). */
	double UwhPlayPuckU(const FUwhPlayFrame& Frame, const FUwhPlayResolveContext& Ctx)
	{
		if (!Ctx.bHasPuck) { return 0.5; }
		double U = 0.5;
		double V = 0.5;
		Frame.ToUV(Ctx.PuckLoc, U, V);
		return U;
	}

	/** True when the puck is nearer the attacker's RIGHT wall. With no puck the right wall is taken
	    as the strong side, so "strong_wall" always resolves to something. */
	bool UwhPlayStrongIsRight(const FUwhPlayFrame& Frame, const FUwhPlayResolveContext& Ctx)
	{
		if (!Ctx.bHasPuck) { return true; }
		double U = 0.5;
		double V = 0.5;
		Frame.ToUV(Ctx.PuckLoc, U, V);
		return V >= 0.5;
	}

	bool UwhPlayResolveLandmark(const FString& Name, const FUwhPlayFrame& Frame,
		const FUwhPlayResolveContext& Ctx, FVector& OutWorld, FString* OutError)
	{
		const double FloorZ = Frame.FloorZ;

		if (Name.Equals(TEXT("own_goal"), ESearchCase::IgnoreCase))   { OutWorld = Frame.ToWorld(0.0, 0.5, FloorZ); return true; }
		if (Name.Equals(TEXT("their_goal"), ESearchCase::IgnoreCase)) { OutWorld = Frame.ToWorld(1.0, 0.5, FloorZ); return true; }
		if (Name.Equals(TEXT("centre"), ESearchCase::IgnoreCase))     { OutWorld = Frame.ToWorld(0.5, 0.5, FloorZ); return true; }

		if (Name.Equals(TEXT("own_corner_left"), ESearchCase::IgnoreCase))    { OutWorld = Frame.ToWorld(0.0, 0.0, FloorZ); return true; }
		if (Name.Equals(TEXT("own_corner_right"), ESearchCase::IgnoreCase))   { OutWorld = Frame.ToWorld(0.0, 1.0, FloorZ); return true; }
		if (Name.Equals(TEXT("their_corner_left"), ESearchCase::IgnoreCase))  { OutWorld = Frame.ToWorld(1.0, 0.0, FloorZ); return true; }
		if (Name.Equals(TEXT("their_corner_right"), ESearchCase::IgnoreCase)) { OutWorld = Frame.ToWorld(1.0, 1.0, FloorZ); return true; }

		// The wall landmarks are the point on that wall level with the puck, which is what a coach
		// means by "take it to the wall" - not the middle of the wall.
		const double U = UwhPlayPuckU(Frame, Ctx);
		if (Name.Equals(TEXT("left_wall"), ESearchCase::IgnoreCase))  { OutWorld = Frame.ToWorld(U, 0.0, FloorZ); return true; }
		if (Name.Equals(TEXT("right_wall"), ESearchCase::IgnoreCase)) { OutWorld = Frame.ToWorld(U, 1.0, FloorZ); return true; }
		if (Name.Equals(TEXT("strong_wall"), ESearchCase::IgnoreCase))
		{
			OutWorld = Frame.ToWorld(U, UwhPlayStrongIsRight(Frame, Ctx) ? 1.0 : 0.0, FloorZ);
			return true;
		}
		if (Name.Equals(TEXT("weak_wall"), ESearchCase::IgnoreCase))
		{
			OutWorld = Frame.ToWorld(U, UwhPlayStrongIsRight(Frame, Ctx) ? 0.0 : 1.0, FloorZ);
			return true;
		}

		if (Name.Equals(TEXT("puck"), ESearchCase::IgnoreCase))
		{
			if (!Ctx.bHasPuck)
			{
				if (OutError) { *OutError = TEXT("\"puck\" was asked for but there is no puck"); }
				return false;
			}
			OutWorld = FVector(Ctx.PuckLoc.X, Ctx.PuckLoc.Y, FloorZ);
			return true;
		}
		if (Name.Equals(TEXT("puck_rest"), ESearchCase::IgnoreCase))
		{
			if (!Ctx.bHasPuck)
			{
				if (OutError) { *OutError = TEXT("\"puck_rest\" was asked for but there is no puck"); }
				return false;
			}
			OutWorld = FVector(Ctx.PuckRest.X, Ctx.PuckRest.Y, FloorZ);
			return true;
		}
		if (Name.Equals(TEXT("carrier"), ESearchCase::IgnoreCase))
		{
			// "carrier" falls back to the puck: a play that says "support behind the carrier" still
			// means something useful in the tick after the puck comes loose.
			if (Ctx.bHasCarrier) { OutWorld = FVector(Ctx.CarrierLoc.X, Ctx.CarrierLoc.Y, FloorZ); return true; }
			if (Ctx.bHasPuck)    { OutWorld = FVector(Ctx.PuckLoc.X, Ctx.PuckLoc.Y, FloorZ); return true; }
			if (OutError) { *OutError = TEXT("\"carrier\" was asked for but nobody has the puck and there is no puck"); }
			return false;
		}

		if (OutError) { *OutError = FString::Printf(TEXT("\"%s\" is not a landmark"), *Name); }
		return false;
	}

	/** A relative point's "from": a landmark, a key of the play's "points" table (one level: a named
	    pitch point or landmark, never another relative point), or one of our / their positions. */
	bool UwhPlayResolveFrom(const FString& Name, const FUwhPlayFrame& Frame,
		const FUwhPlayResolveContext& Ctx, const TMap<FString, FUwhPlayPoint>& Named,
		FVector& OutWorld, FString* OutError)
	{
		if (UwhIsPlayLandmark(Name))
		{
			return UwhPlayResolveLandmark(Name, Frame, Ctx, OutWorld, OutError);
		}
		if (const FUwhPlayPoint* NamedPoint = Named.Find(Name))
		{
			if (NamedPoint->Kind == EUwhPlayPointKind::Pitch)
			{
				OutWorld = Frame.ToWorld(NamedPoint->U, NamedPoint->V, Frame.FloorZ);
				return true;
			}
			if (NamedPoint->Kind == EUwhPlayPointKind::Landmark)
			{
				return UwhPlayResolveLandmark(NamedPoint->Name, Frame, Ctx, OutWorld, OutError);
			}
			if (OutError) { *OutError = FString::Printf(TEXT("\"from\": \"%s\" names a relative point; only a pitch point or a landmark can anchor another"), *Name); }
			return false;
		}
		// Ours first, so a play that names a position means its own side unless only the other one
		// fields it (the symmetric positions have the same names).
		if (const FVector* Ours = Ctx.Ours.Find(Name))   { OutWorld = FVector(Ours->X, Ours->Y, Frame.FloorZ); return true; }
		if (const FVector* Theirs = Ctx.Theirs.Find(Name)) { OutWorld = FVector(Theirs->X, Theirs->Y, Frame.FloorZ); return true; }

		if (OutError)
		{
			EUwhPosition Unused = EUwhPosition::LF;
			*OutError = UwhPositionFromName(Name, Unused)
				? FString::Printf(TEXT("\"from\": \"%s\" - nobody is playing %s"), *Name, *Name)
				: FString::Printf(TEXT("\"from\": \"%s\" is neither a landmark nor a position"), *Name);
		}
		return false;
	}
}

bool UwhResolvePlayPoint(const FUwhPlayPoint& Point, const FUwhPlayFrame& Frame,
	const FUwhPlayResolveContext& Ctx, const TMap<FString, FUwhPlayPoint>& Named,
	FVector& OutWorld, FString* OutError)
{
	switch (Point.Kind)
	{
	case EUwhPlayPointKind::Pitch:
		OutWorld = Frame.ToWorld(Point.U, Point.V, Frame.FloorZ);
		return true;

	case EUwhPlayPointKind::Landmark:
		return UwhPlayResolveLandmark(Point.Name, Frame, Ctx, OutWorld, OutError);

	case EUwhPlayPointKind::Relative:
	{
		FVector Base = FVector::ZeroVector;
		if (!UwhPlayResolveFrom(Point.Name, Frame, Ctx, Named, Base, OutError)) { return false; }
		OutWorld = Base + Frame.A * Point.Ahead + Frame.R * Point.Side;
		OutWorld.Z = Frame.FloorZ;
		return true;
	}

	case EUwhPlayPointKind::Named:
	{
		const FUwhPlayPoint* Found = Named.Find(Point.Name);
		if (!Found)
		{
			// Not one of the play's own points: a bare name is also allowed to be a landmark or a
			// POSITION ("face": "RF"), which is what the Python validator accepts and what a coach
			// writes. Resolving it here keeps the two validators from disagreeing - a mismatch used to
			// abort the whole batch at run time.
			return UwhPlayResolveFrom(Point.Name, Frame, Ctx, Named, OutWorld, OutError);
		}
		// One level only: a named point may be pitch / landmark / relative, never another name.
		// Without this a pair of points naming each other would recurse forever.
		if (Found->Kind == EUwhPlayPointKind::Named)
		{
			if (OutError)
			{
				*OutError = FString::Printf(TEXT("named point \"%s\" refers to another named point (\"%s\"); only one level is allowed"),
					*Point.Name, *Found->Name);
			}
			return false;
		}
		return UwhResolvePlayPoint(*Found, Frame, Ctx, Named, OutWorld, OutError);
	}
	}

	if (OutError) { *OutError = TEXT("internal: unknown point kind"); }
	return false;
}

// ---------------------------------------------------------------------------
// Positions
// ---------------------------------------------------------------------------

const TArray<FString>& UwhPlayPositionNames()
{
	// Enum order (EUwhPosition in UwhTypes.h), so the index is the enum value.
	static const TArray<FString> Names =
	{
		TEXT("LF"), TEXT("CF"), TEXT("RF"), TEXT("LW"), TEXT("C"),
		TEXT("RW"), TEXT("LB"), TEXT("CB"), TEXT("RB"), TEXT("FB")
	};
	return Names;
}

bool UwhPositionFromName(const FString& Name, EUwhPosition& Out)
{
	const TArray<FString>& Names = UwhPlayPositionNames();
	const FString Trimmed = Name.TrimStartAndEnd();
	for (int32 Index = 0; Index < Names.Num(); ++Index)
	{
		if (Names[Index].Equals(Trimmed, ESearchCase::IgnoreCase))
		{
			Out = static_cast<EUwhPosition>(Index);
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// Vocabulary: verbs
// ---------------------------------------------------------------------------

const TArray<FUwhVerbDef>& UwhPlayVerbs()
{
	// Order matters twice: the dump lists them in it, and an action object naming two verbs takes
	// the first one found here (see UwhPlayParseAction).
	static const TArray<FUwhVerbDef> Verbs =
	{
		{ EUwhPlayVerb::Default,   TEXT("default"),    TEXT(""),
			TEXT("Hand this tick back to the normal bot tree, as if no play were loaded.") },
		{ EUwhPlayVerb::GoTo,      TEXT("go_to"),      TEXT("point, speed(cruise|sprint), depth(auto|bottom|surface)"),
			TEXT("Swim to a point, with the depth intent forced instead of the tree's own rule.") },
		{ EUwhPlayVerb::Hold,      TEXT("hold"),       TEXT("point, face(point)"),
			TEXT("Take a station and keep it, looking at the face point.") },
		{ EUwhPlayVerb::ChasePuck, TEXT("chase_puck"), TEXT(""),
			TEXT("Swim at the puck's predicted resting place; the pawn's own pick-up does the rest.") },
		{ EUwhPlayVerb::Press,     TEXT("press"),      TEXT("contain(none|open|wall)"),
			TEXT("Close on the carrier without committing to the steal; contain picks the side to cut off.") },
		{ EUwhPlayVerb::Steal,     TEXT("steal"),      TEXT("contain(none|open|wall)"),
			TEXT("Press and take the puck once the blade is inside StealRadius.") },
		{ EUwhPlayVerb::CarryTo,   TEXT("carry_to"),   TEXT("point, style(direct|wall|shield)"),
			TEXT("Carry the puck toward a point: straight, hugging the wall, or shielding from the nearest threat.") },
		{ EUwhPlayVerb::PassTo,    TEXT("pass_to"),    TEXT("position, kind(auto|bump|flick), lead(s), require_clear_lane(bool)"),
			TEXT("Aim at a named teammate and release; the receiver treats it as an incoming pass.") },
		{ EUwhPlayVerb::Shoot,     TEXT("shoot"),      TEXT(""),
			TEXT("Release at the goal mouth inside ShootDistance; outside it the rule is a no-op and the next rule applies.") },
		{ EUwhPlayVerb::Dump,      TEXT("dump"),       TEXT("point | \"away_from_threat\""),
			TEXT("Get rid of the puck: toward a point, or simply away from the nearest opponent.") },
		{ EUwhPlayVerb::Surface,   TEXT("surface"),    TEXT(""),
			TEXT("Hold ascend: go up and breathe.") },
		{ EUwhPlayVerb::Dive,      TEXT("dive"),       TEXT(""),
			TEXT("Hold descend: duck-dive to the bottom.") },
		{ EUwhPlayVerb::StayDown,  TEXT("stay_down"),  TEXT(""),
			TEXT("Stay on the bottom; do not surface until the breath rule forces it.") },
		{ EUwhPlayVerb::Screen,    TEXT("screen"),     TEXT("opponent(\"nearest\"|their position), from(point)"),
			TEXT("Sit on the line between an opponent and a point, 120 cm off them, facing them.") },
		{ EUwhPlayVerb::Face,      TEXT("face"),       TEXT("point"),
			TEXT("Turn to look at a point; movement is untouched.") },
		{ EUwhPlayVerb::Wait,      TEXT("wait"),       TEXT(""),
			TEXT("Hold station exactly where I am.") },
	};
	return Verbs;
}

const TCHAR* UwhPlayVerbName(EUwhPlayVerb Verb)
{
	for (const FUwhVerbDef& Def : UwhPlayVerbs())
	{
		if (Def.Verb == Verb) { return Def.Name; }
	}
	return TEXT("default");
}

namespace
{
	bool UwhPlayVerbFromName(const FString& Name, EUwhPlayVerb& Out)
	{
		for (const FUwhVerbDef& Def : UwhPlayVerbs())
		{
			if (Name.Equals(Def.Name, ESearchCase::IgnoreCase)) { Out = Def.Verb; return true; }
		}
		return false;
	}
}

// ---------------------------------------------------------------------------
// Vocabulary: sensors
// ---------------------------------------------------------------------------

const TArray<FUwhSensorDef>& UwhPlaySensors()
{
	// docs/coach_mode.md "Conditions" plus the "Vocabulary additions from the eval set" table.
	// The player(POS).* and opponent(POS).* families are NOT listed: they are every me.* sensor with
	// one extra leading position argument, generated by UwhPlayFindSensor and by DumpVocabulary, so
	// the two families can never drift apart from me.*.
	static const TArray<FUwhSensorDef> Sensors =
	{
		// ---- the clock and the phase ------------------------------------------------
		{ TEXT("phase"),        EUwhSensorType::String, 0, EUwhSensorScope::Any,
			TEXT("The id of the phase the play is in.") },
		{ TEXT("t_in_phase"),   EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("Seconds since this phase started.") },
		{ TEXT("t_in_play"),    EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("Seconds since the play started.") },
		{ TEXT("manual"),       EUwhSensorType::Bool,   0, EUwhSensorScope::Any,
			TEXT("True for the one tick after Coach.Next.") },

		// ---- me (a bot's own point of view; mirrored as player(POS).* / opponent(POS).*) ----
		{ TEXT("me.carrying"),  EUwhSensorType::Bool,   0, EUwhSensorScope::BotOnly,
			TEXT("I have the puck on my stick.") },
		{ TEXT("me.down"),      EUwhSensorType::Bool,   0, EUwhSensorScope::BotOnly,
			TEXT("I am underwater.") },
		{ TEXT("me.surfaced"),  EUwhSensorType::Bool,   0, EUwhSensorScope::BotOnly,
			TEXT("I am at the surface breathing.") },
		{ TEXT("me.breath"),    EUwhSensorType::Number, 0, EUwhSensorScope::BotOnly,
			TEXT("Breath left, 0..1.") },
		{ TEXT("me.speed"),     EUwhSensorType::Number, 0, EUwhSensorScope::BotOnly,
			TEXT("Speed, cm/s.") },
		{ TEXT("me.u"),         EUwhSensorType::Number, 0, EUwhSensorScope::BotOnly,
			TEXT("My pitch u: 0 our goal line, 1 theirs.") },
		{ TEXT("me.v"),         EUwhSensorType::Number, 0, EUwhSensorScope::BotOnly,
			TEXT("My pitch v: 0 the attacker's left wall, 1 the right wall.") },
		{ TEXT("me.at"),        EUwhSensorType::Bool,   1, EUwhSensorScope::BotOnly,
			TEXT("me.at(P): I am inside SlotHoldDistance of P.") },
		{ TEXT("me.dist_to"),   EUwhSensorType::Number, 1, EUwhSensorScope::BotOnly,
			TEXT("me.dist_to(P): distance to P in cm.") },
		{ TEXT("me.stalled"),   EUwhSensorType::Bool,   1, EUwhSensorScope::BotOnly,
			TEXT("me.stalled(s): under StuckSpeed x 3 for s seconds.") },

		// ---- the puck ----------------------------------------------------------------
		{ TEXT("puck.loose"),   EUwhSensorType::Bool,   0, EUwhSensorScope::Any,
			TEXT("Nobody is carrying it.") },
		{ TEXT("puck.moving"),  EUwhSensorType::Bool,   0, EUwhSensorScope::Any,
			TEXT("Sliding or flying.") },
		{ TEXT("puck.carrier"), EUwhSensorType::String, 0, EUwhSensorScope::Any,
			TEXT("Who has it: compare with is me / teammate / opponent / none, or == a position name.") },
		{ TEXT("puck.u"),       EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("The puck's pitch u.") },
		{ TEXT("puck.v"),       EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("The puck's pitch v.") },
		{ TEXT("puck.at"),      EUwhSensorType::Bool,   1, EUwhSensorScope::Any,
			TEXT("puck.at(P): the puck is inside SlotHoldDistance of P.") },
		{ TEXT("puck.dist_to"), EUwhSensorType::Number, 1, EUwhSensorScope::Any,
			TEXT("puck.dist_to(P): distance from the puck to P in cm.") },
		{ TEXT("puck.u_delta_abs"), EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("How far the puck moved along u since the last pass was sent (absolute).") },
		{ TEXT("puck.v_delta_abs"), EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("How far the puck moved across v since the last pass was sent; v > u means a lateral pass.") },

		// ---- the other swimmers --------------------------------------------------------
		{ TEXT("threat"),            EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("Distance from the puck to the nearest opposing blade, cm.") },
		{ TEXT("opponents_within"),  EUwhSensorType::Number, 2, EUwhSensorScope::Any,
			TEXT("opponents_within(P, cm): how many of theirs are inside that radius of P.") },
		{ TEXT("teammates_within"),  EUwhSensorType::Number, 2, EUwhSensorScope::Any,
			TEXT("teammates_within(P, cm): how many of ours are inside that radius of P.") },
		{ TEXT("backs_within"),      EUwhSensorType::Number, 2, EUwhSensorScope::Any,
			TEXT("backs_within(P, cm): how many of our backs (Back / FullBack classes) are inside that radius.") },
		{ TEXT("teammates_down"),    EUwhSensorType::Number, 0, EUwhSensorScope::Any,
			TEXT("How many of ours are underwater.") },
		{ TEXT("lane_clear"),        EUwhSensorType::Bool,   2, EUwhSensorScope::Any,
			TEXT("lane_clear(A, B): no opposing blade is predicted across the A-to-B lane.") },
		{ TEXT("any_teammate_between"), EUwhSensorType::Bool, 2, EUwhSensorScope::Any,
			TEXT("any_teammate_between(A, B): somebody of ours is goal-side of the A-to-B line.") },

		// ---- edge-triggered events (true for the one tick they happen, per phase) --------
		{ TEXT("event.goal"),          EUwhSensorType::Bool, 0,  EUwhSensorScope::Any, TEXT("We scored.") },
		{ TEXT("event.goal_against"),  EUwhSensorType::Bool, 0,  EUwhSensorScope::Any, TEXT("They scored.") },
		{ TEXT("event.pass_sent"),     EUwhSensorType::Bool, 0,  EUwhSensorScope::Any, TEXT("One of ours released the puck as a pass.") },
		{ TEXT("event.pass_received"), EUwhSensorType::Bool, -1, EUwhSensorScope::Any,
			TEXT("A pass of ours was collected. event.pass_received(POS) narrows it to one receiver.") },
		{ TEXT("event.steal"),         EUwhSensorType::Bool, 0,  EUwhSensorScope::Any, TEXT("We took the puck off them.") },
		{ TEXT("event.turnover"),      EUwhSensorType::Bool, 0,  EUwhSensorScope::Any, TEXT("They took it off us.") },
		{ TEXT("event.puck_loose"),    EUwhSensorType::Bool, 0,  EUwhSensorScope::Any, TEXT("The puck came free.") },

		// ---- run aggregates: only meaningful over a whole run, so expect-only ------------
		{ TEXT("pass_count"),          EUwhSensorType::Number, 0, EUwhSensorScope::ExpectOnly,
			TEXT("Completed passes of ours so far in the run.") },
		{ TEXT("possession_fraction"), EUwhSensorType::Number, 0, EUwhSensorScope::ExpectOnly,
			TEXT("Share of live play one of ours has carried the puck, 0..1.") },
		{ TEXT("puck.middle_fraction"), EUwhSensorType::Number, 0, EUwhSensorScope::ExpectOnly,
			TEXT("Share of live play the puck spent in the middle third across (v 0.35..0.65).") },
		{ TEXT("teammates_count"),     EUwhSensorType::Number, 0, EUwhSensorScope::ExpectOnly,
			TEXT("How many of ours are on the roster (a short side).") },
		{ TEXT("formation_override.positions"), EUwhSensorType::Number, 0, EUwhSensorScope::ExpectOnly,
			TEXT("How many positions the play's formation override names; for the Tier 1 shape scenarios.") },
	};
	return Sensors;
}

namespace
{
	/**
	 * Look a canonical path up in the vocabulary. "player.<x>" and "opponent.<x>" are answered by
	 * the matching "me.<x>" row with one extra leading position argument, and lose me.*'s BotOnly
	 * scope because asking about a NAMED player needs no point of view.
	 */
	const FUwhSensorDef* UwhPlayFindSensor(const FString& Path, int32& OutExtraArgs, bool& bOutFromMe)
	{
		OutExtraArgs = 0;
		bOutFromMe = false;

		FString Lookup = Path;
		if (Path.StartsWith(TEXT("player."), ESearchCase::CaseSensitive))
		{
			Lookup = FString(TEXT("me.")) + Path.RightChop(7);
			OutExtraArgs = 1;
			bOutFromMe = true;
		}
		else if (Path.StartsWith(TEXT("opponent."), ESearchCase::CaseSensitive))
		{
			Lookup = FString(TEXT("me.")) + Path.RightChop(9);
			OutExtraArgs = 1;
			bOutFromMe = true;
		}

		for (const FUwhSensorDef& Def : UwhPlaySensors())
		{
			if (Lookup.Equals(Def.Path, ESearchCase::CaseSensitive))
			{
				// A generated form only exists where the base is a me.* sensor.
				if (bOutFromMe && !Lookup.StartsWith(TEXT("me."), ESearchCase::CaseSensitive)) { return nullptr; }
				return &Def;
			}
		}
		return nullptr;
	}
}

// ---------------------------------------------------------------------------
// FUwhPlay
// ---------------------------------------------------------------------------

int32 FUwhPlay::FindPhase(const FString& Id) const
{
	for (int32 Index = 0; Index < Phases.Num(); ++Index)
	{
		if (Phases[Index].Id.Equals(Id, ESearchCase::IgnoreCase)) { return Index; }
	}
	// "end" with no phase of that name is the universal "the play is over" target, not a mistake;
	// the caller reads INDEX_NONE as "finished" (see the header).
	return INDEX_NONE;
}

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------

namespace
{
	/** A point in any of the four written forms (docs/coach_mode.md "The frame"). */
	bool UwhPlayParsePoint(const TSharedPtr<FJsonValue>& Value, const FString& Where,
		FUwhPlayPoint& Out, TArray<FString>& Errors)
	{
		if (!Value.IsValid())
		{
			Errors.Add(FString::Printf(TEXT("%s: missing point"), *Where));
			return false;
		}

		FString AsText;
		if (Value->TryGetString(AsText))
		{
			AsText = AsText.TrimStartAndEnd();
			if (UwhIsPlayLandmark(AsText))
			{
				Out.Kind = EUwhPlayPointKind::Landmark;
				Out.Name = AsText;
			}
			else
			{
				// Anything else is a key of the play's "points" table; Validate checks it exists.
				Out.Kind = EUwhPlayPointKind::Named;
				Out.Name = AsText;
			}
			return true;
		}

		const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
		if (!Value->TryGetObject(ObjPtr) || !ObjPtr || !ObjPtr->IsValid())
		{
			Errors.Add(FString::Printf(TEXT("%s: a point must be a landmark / named string or an object"), *Where));
			return false;
		}
		const TSharedPtr<FJsonObject> Obj = *ObjPtr;

		// "from" first: a relative point may also carry u/v-looking keys by accident, and the
		// offsets are what the author meant.
		if (UwhPlayHasField(Obj, TEXT("from")))
		{
			Out.Kind = EUwhPlayPointKind::Relative;
			Out.Name = UwhPlayString(Obj, TEXT("from"), FString()).TrimStartAndEnd();
			if (Out.Name.IsEmpty())
			{
				Errors.Add(FString::Printf(TEXT("%s: \"from\" must name a landmark or a position"), *Where));
				return false;
			}
			// "behind" is stored as a negative "ahead", so the runtime only ever reads one number.
			Out.Ahead = UwhPlayNumber(Obj, TEXT("ahead"), 0.0) - UwhPlayNumber(Obj, TEXT("behind"), 0.0);
			Out.Side = UwhPlayNumber(Obj, TEXT("side"), 0.0);
			return true;
		}

		if (UwhPlayHasField(Obj, TEXT("u")) || UwhPlayHasField(Obj, TEXT("v")))
		{
			Out.Kind = EUwhPlayPointKind::Pitch;
			Out.U = UwhPlayNumber(Obj, TEXT("u"), 0.5);
			Out.V = UwhPlayNumber(Obj, TEXT("v"), 0.5);
			return true;
		}

		Errors.Add(FString::Printf(TEXT("%s: a point object needs \"u\"/\"v\" or \"from\""), *Where));
		return false;
	}

	/** The modifier keys an action may carry, read from wherever they were written. */
	void UwhPlayReadActionModifiers(const TSharedPtr<FJsonObject>& Obj, const FString& Where,
		FUwhPlayAction& Out, TArray<FString>& Errors)
	{
		if (!Obj.IsValid()) { return; }

		FString Word;
		if (Obj->TryGetStringField(TEXT("speed"), Word) && !UwhPlaySpeedFromName(Word, Out.Speed))
		{
			Errors.Add(FString::Printf(TEXT("%s: speed \"%s\" is not cruise / sprint"), *Where, *Word));
		}
		if (Obj->TryGetStringField(TEXT("depth"), Word) && !UwhPlayDepthFromName(Word, Out.Depth))
		{
			Errors.Add(FString::Printf(TEXT("%s: depth \"%s\" is not auto / bottom / surface"), *Where, *Word));
		}
		if (Obj->TryGetStringField(TEXT("style"), Word) && !UwhPlayStyleFromName(Word, Out.Style))
		{
			Errors.Add(FString::Printf(TEXT("%s: style \"%s\" is not direct / wall / shield"), *Where, *Word));
		}
		if (Obj->TryGetStringField(TEXT("kind"), Word) && !UwhPlayPassKindFromName(Word, Out.Kind))
		{
			Errors.Add(FString::Printf(TEXT("%s: kind \"%s\" is not auto / bump / flick"), *Where, *Word));
		}
		if (Obj->TryGetStringField(TEXT("contain"), Word) && !UwhPlayContainFromName(Word, Out.Contain))
		{
			Errors.Add(FString::Printf(TEXT("%s: contain \"%s\" is not none / open / wall"), *Where, *Word));
		}
		if (UwhPlayHasField(Obj, TEXT("lead")))
		{
			Out.Lead = static_cast<float>(UwhPlayNumber(Obj, TEXT("lead"), -1.0));
		}
		if (UwhPlayHasField(Obj, TEXT("require_clear_lane")))
		{
			Out.bRequireClearLane = UwhPlayBool(Obj, TEXT("require_clear_lane"), false);
		}
		// "face" is a modifier here (hold / go_to look at a point); it is only the VERB when it is
		// the sole verb-shaped key, which UwhPlayParseAction decides before calling this.
		if (UwhPlayHasField(Obj, TEXT("face")) && Out.Verb != EUwhPlayVerb::Face)
		{
			if (UwhPlayParsePoint(Obj->TryGetField(TEXT("face")), Where + TEXT(" face"), Out.Face, Errors))
			{
				Out.bHasFace = true;
			}
		}
	}

	bool UwhPlayParseAction(const TSharedPtr<FJsonValue>& Value, const FString& Where,
		FUwhPlayAction& Out, TArray<FString>& Errors)
	{
		if (!Value.IsValid())
		{
			Errors.Add(FString::Printf(TEXT("%s: missing \"do\""), *Where));
			return false;
		}

		// ---- the bare-string form: "default", "shoot", "wait", ... ----------------------
		FString AsText;
		if (Value->TryGetString(AsText))
		{
			AsText = AsText.TrimStartAndEnd();
			EUwhPlayVerb Verb = EUwhPlayVerb::Default;
			if (!UwhPlayVerbFromName(AsText, Verb))
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" is not a verb"), *Where, *AsText));
				return false;
			}
			Out.Verb = Verb;
			return true;
		}

		const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
		if (!Value->TryGetObject(ObjPtr) || !ObjPtr || !ObjPtr->IsValid())
		{
			Errors.Add(FString::Printf(TEXT("%s: \"do\" must be a verb name or an object"), *Where));
			return false;
		}
		const TSharedPtr<FJsonObject> Obj = *ObjPtr;

		// ---- which key names the verb --------------------------------------------------
		// "face" is skipped on the first sweep because it doubles as hold / go_to's modifier; it
		// only names the verb when nothing else in the object does.
		EUwhPlayVerb Verb = EUwhPlayVerb::Default;
		FString VerbKey;
		bool bFound = false;
		for (const FUwhVerbDef& Def : UwhPlayVerbs())
		{
			if (Def.Verb == EUwhPlayVerb::Face) { continue; }
			if (Obj->HasField(Def.Name)) { Verb = Def.Verb; VerbKey = Def.Name; bFound = true; break; }
		}
		if (!bFound && Obj->HasField(TEXT("face")))
		{
			Verb = EUwhPlayVerb::Face;
			VerbKey = TEXT("face");
			bFound = true;
		}
		if (!bFound)
		{
			// The long form, for a converter that would rather be explicit: {"verb": "go_to", ...}.
			const FString Named = UwhPlayString(Obj, TEXT("verb"), FString()).TrimStartAndEnd();
			if (Named.IsEmpty() || !UwhPlayVerbFromName(Named, Verb))
			{
				Errors.Add(FString::Printf(TEXT("%s: no verb in this action (expected one of the vocabulary's keys, or \"verb\")"), *Where));
				return false;
			}
			VerbKey = TEXT("verb");
		}
		Out.Verb = Verb;

		const TSharedPtr<FJsonValue> Param = Obj->TryGetField(VerbKey);
		const FString VerbWhere = FString::Printf(TEXT("%s %s"), *Where, UwhPlayVerbName(Verb));

		// ---- the verb's own parameter ---------------------------------------------------
		switch (Verb)
		{
		case EUwhPlayVerb::GoTo:
		case EUwhPlayVerb::Hold:
		case EUwhPlayVerb::CarryTo:
			if (!UwhPlayParsePoint(Param, VerbWhere, Out.Target, Errors)) { return false; }
			Out.bHasTarget = true;
			break;

		case EUwhPlayVerb::Face:
			if (!UwhPlayParsePoint(Param, VerbWhere, Out.Face, Errors)) { return false; }
			Out.bHasFace = true;
			break;

		case EUwhPlayVerb::PassTo:
		{
			FString Receiver;
			if (!Param.IsValid() || !Param->TryGetString(Receiver) || Receiver.TrimStartAndEnd().IsEmpty())
			{
				Errors.Add(FString::Printf(TEXT("%s: pass_to needs the receiving position's name"), *Where));
				return false;
			}
			Out.Receiver = Receiver.TrimStartAndEnd();
			break;
		}

		case EUwhPlayVerb::Dump:
		{
			FString DumpText;
			if (Param.IsValid() && Param->TryGetString(DumpText) && DumpText.TrimStartAndEnd()
				.Equals(TEXT("away_from_threat"), ESearchCase::IgnoreCase))
			{
				Out.bDumpAwayFromThreat = true;
			}
			else
			{
				if (!UwhPlayParsePoint(Param, VerbWhere, Out.Target, Errors)) { return false; }
				Out.bHasTarget = true;
			}
			break;
		}

		case EUwhPlayVerb::Screen:
		{
			// {"screen": {"opponent": "nearest" | POS, "from": P}}, or the short {"screen": POS}.
			FString ScreenText;
			const TSharedPtr<FJsonObject>* ScreenObjPtr = nullptr;
			if (Param.IsValid() && Param->TryGetObject(ScreenObjPtr) && ScreenObjPtr && ScreenObjPtr->IsValid())
			{
				const TSharedPtr<FJsonObject> ScreenObj = *ScreenObjPtr;
				Out.ScreenOpponent = UwhPlayString(ScreenObj, TEXT("opponent"), TEXT("nearest")).TrimStartAndEnd();
				if (UwhPlayHasField(ScreenObj, TEXT("from")))
				{
					if (!UwhPlayParsePoint(ScreenObj->TryGetField(TEXT("from")), VerbWhere + TEXT(" from"), Out.ScreenFrom, Errors))
					{
						return false;
					}
				}
				else
				{
					// No "from": screen them off our own goal, which is what a back means by it.
					Out.ScreenFrom.Kind = EUwhPlayPointKind::Landmark;
					Out.ScreenFrom.Name = TEXT("own_goal");
				}
			}
			else if (Param.IsValid() && Param->TryGetString(ScreenText))
			{
				Out.ScreenOpponent = ScreenText.TrimStartAndEnd();
				Out.ScreenFrom.Kind = EUwhPlayPointKind::Landmark;
				Out.ScreenFrom.Name = TEXT("own_goal");
			}
			else
			{
				Errors.Add(FString::Printf(TEXT("%s: screen needs {\"opponent\": ..., \"from\": ...} or an opponent's position"), *Where));
				return false;
			}
			break;
		}

		default:
			// The parameterless verbs. Their key's value is free: true, null, or a modifier bag
			// ({"press": {"contain": "open"}}), which is read below along with the outer object.
			break;
		}

		// ---- modifiers: the outer object always, plus the verb's own bag when it has one ----
		UwhPlayReadActionModifiers(Obj, Where, Out, Errors);
		if (!Out.bHasTarget && Verb != EUwhPlayVerb::Screen)
		{
			const TSharedPtr<FJsonObject>* InnerPtr = nullptr;
			if (Param.IsValid() && Param->TryGetObject(InnerPtr) && InnerPtr && InnerPtr->IsValid())
			{
				UwhPlayReadActionModifiers(*InnerPtr, Where, Out, Errors);
			}
		}
		return true;
	}

	bool UwhPlayParseRule(const TSharedPtr<FJsonObject>& Obj, const FString& DefaultId, const FString& Where,
		FUwhPlayRule& Out, TArray<FString>& Errors)
	{
		if (!Obj.IsValid())
		{
			Errors.Add(FString::Printf(TEXT("%s: a rule must be an object"), *Where));
			return false;
		}

		Out.Id = UwhPlayString(Obj, TEXT("id"), DefaultId);

		// No "when" (or an empty one) means "always", which is how the last rule of a list reads.
		const FString WhenText = UwhPlayString(Obj, TEXT("when"), FString()).TrimStartAndEnd();
		if (!WhenText.IsEmpty())
		{
			Out.When = UwhPlayParseExpr(WhenText, Where + TEXT(" when"), Errors);
			if (!Out.When.IsValid()) { return false; }
		}

		// The sub-tree form: "rules" instead of "do".
		const TArray<TSharedPtr<FJsonValue>>* NestedArray = nullptr;
		if (Obj->TryGetArrayField(TEXT("rules"), NestedArray) && NestedArray)
		{
			Out.bNested = true;
			bool bOk = true;
			for (int32 Index = 0; Index < NestedArray->Num(); ++Index)
			{
				const TSharedPtr<FJsonObject>* ChildPtr = nullptr;
				if (!(*NestedArray)[Index].IsValid() || !(*NestedArray)[Index]->TryGetObject(ChildPtr) || !ChildPtr)
				{
					Errors.Add(FString::Printf(TEXT("%s: rules[%d] is not an object"), *Where, Index));
					bOk = false;
					continue;
				}
				FUwhPlayRule Child;
				const FString ChildId = FString::Printf(TEXT("%s.%d"), *Out.Id, Index + 1);
				const FString ChildWhere = FString::Printf(TEXT("%s / rule %s"), *Where, *ChildId);
				if (UwhPlayParseRule(*ChildPtr, ChildId, ChildWhere, Child, Errors))
				{
					Out.Nested.Add(Child);
				}
				else
				{
					bOk = false;
				}
			}
			return bOk;
		}

		if (!UwhPlayHasField(Obj, TEXT("do")))
		{
			Errors.Add(FString::Printf(TEXT("%s: a rule needs either \"do\" or a nested \"rules\" list"), *Where));
			return false;
		}
		return UwhPlayParseAction(Obj->TryGetField(TEXT("do")), Where, Out.Action, Errors);
	}

	/** One player's (or opponent's) setup entry. The catalogue writes the point inline as u/v; the
	    documented form is "at": <point>. Both are accepted. */
	bool UwhPlayParsePlayerSetup(const TSharedPtr<FJsonObject>& Obj, const FString& Where,
		FUwhPlayerSetup& Out, TArray<FString>& Errors)
	{
		if (!Obj.IsValid())
		{
			Errors.Add(FString::Printf(TEXT("%s: a player setup must be an object"), *Where));
			return false;
		}

		if (UwhPlayHasField(Obj, TEXT("at")))
		{
			if (!UwhPlayParsePoint(Obj->TryGetField(TEXT("at")), Where + TEXT(" at"), Out.At, Errors)) { return false; }
			Out.bHasAt = true;
		}
		else if (UwhPlayHasField(Obj, TEXT("u")) || UwhPlayHasField(Obj, TEXT("v")))
		{
			Out.At.Kind = EUwhPlayPointKind::Pitch;
			Out.At.U = UwhPlayNumber(Obj, TEXT("u"), 0.5);
			Out.At.V = UwhPlayNumber(Obj, TEXT("v"), 0.5);
			Out.bHasAt = true;
		}

		Out.bDown = UwhPlayBool(Obj, TEXT("down"), true);
		Out.Breath = UwhPlayHasField(Obj, TEXT("breath")) ? static_cast<float>(UwhPlayNumber(Obj, TEXT("breath"), 1.0)) : -1.f;
		Out.Script = UwhPlayString(Obj, TEXT("script"), FString());
		return true;
	}

	bool UwhPlayParseSetup(const TSharedPtr<FJsonObject>& Obj, FUwhPlaySetup& Out, TArray<FString>& Errors)
	{
		if (!Obj.IsValid()) { return true; }   // no "setup" at all is legal: a play that only scripts rules

		bool bOk = true;
		Out.bKickoff = UwhPlayBool(Obj, TEXT("kickoff"), false);

		if (UwhPlayHasField(Obj, TEXT("puck")))
		{
			if (UwhPlayParsePoint(Obj->TryGetField(TEXT("puck")), TEXT("setup.puck"), Out.Puck, Errors))
			{
				Out.bHasPuck = true;
			}
			else
			{
				bOk = false;
			}
		}
		Out.Carrier = UwhPlayString(Obj, TEXT("carrier"), FString()).TrimStartAndEnd();
		Out.OpponentCarrier = UwhPlayString(Obj, TEXT("opponent_carrier"), FString()).TrimStartAndEnd();

		// "players": per position, with "*" as the default for everybody not named.
		if (const TSharedPtr<FJsonObject> Players = UwhPlayObjectField(Obj, TEXT("players")))
		{
			for (const auto& Pair : Players->Values)
			{
				const FString Key = UwhPlayKey(Pair.Key);
				const TSharedPtr<FJsonObject>* EntryPtr = nullptr;
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetObject(EntryPtr) || !EntryPtr)
				{
					Errors.Add(FString::Printf(TEXT("setup.players.%s is not an object"), *Key));
					bOk = false;
					continue;
				}
				FUwhPlayerSetup Entry;
				if (!UwhPlayParsePlayerSetup(*EntryPtr, FString::Printf(TEXT("setup.players.%s"), *Key), Entry, Errors))
				{
					bOk = false;
					continue;
				}
				if (Key == TEXT("*")) { Out.Default = Entry; Out.bHasDefault = true; }
				else                  { Out.Players.Add(Key, Entry); }
			}
		}

		// "opponent_players": the same shape, in OUR frame like every other point. "*" stays in the map (there is no
		// separate default field for theirs) and BuildRunSpec looks it up by that key.
		if (const TSharedPtr<FJsonObject> Theirs = UwhPlayObjectField(Obj, TEXT("opponent_players")))
		{
			for (const auto& Pair : Theirs->Values)
			{
				const FString Key = UwhPlayKey(Pair.Key);
				const TSharedPtr<FJsonObject>* EntryPtr = nullptr;
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetObject(EntryPtr) || !EntryPtr)
				{
					Errors.Add(FString::Printf(TEXT("setup.opponent_players.%s is not an object"), *Key));
					bOk = false;
					continue;
				}
				FUwhPlayerSetup Entry;
				if (UwhPlayParsePlayerSetup(*EntryPtr, FString::Printf(TEXT("setup.opponent_players.%s"), *Key), Entry, Errors))
				{
					Out.OpponentPlayers.Add(Key, Entry);
				}
				else
				{
					bOk = false;
				}
			}
		}

		// "roster": our positions when we are short-handed.
		const TArray<TSharedPtr<FJsonValue>>* RosterArray = nullptr;
		if (Obj->TryGetArrayField(TEXT("roster"), RosterArray) && RosterArray)
		{
			for (const TSharedPtr<FJsonValue>& Entry : *RosterArray)
			{
				FString Name;
				if (Entry.IsValid() && Entry->TryGetString(Name)) { Out.Roster.Add(Name.TrimStartAndEnd()); }
			}
		}

		FString Word = UwhPlayString(Obj, TEXT("opponents"), FString());
		if (!Word.IsEmpty() && !UwhPlayOpponentModeFromName(Word, Out.Opponents))
		{
			Errors.Add(FString::Printf(TEXT("setup.opponents \"%s\" is not default / static / passive / scripted"), *Word));
			bOk = false;
		}
		Word = UwhPlayString(Obj, TEXT("breath"), FString());
		if (!Word.IsEmpty() && !UwhPlayBreathModeFromName(Word, Out.Breath))
		{
			Errors.Add(FString::Printf(TEXT("setup.breath \"%s\" is not real / generous / off"), *Word));
			bOk = false;
		}

		Out.OpponentCount = UwhPlayHasField(Obj, TEXT("opponent_count"))
			? static_cast<int32>(UwhPlayNumber(Obj, TEXT("opponent_count"), 6.0)) : -1;
		Out.OpponentStart = UwhPlayString(Obj, TEXT("opponent_start"), FString()).TrimStartAndEnd();
		Out.OpponentSkills.Reset();
		const TSharedPtr<FJsonObject>* SkillsObj = nullptr;
		if (Obj->TryGetObjectField(TEXT("opponent_skills"), SkillsObj) && SkillsObj && SkillsObj->IsValid())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>> PosPair : (*SkillsObj)->Values)
			{
				const TSharedPtr<FJsonObject>* Fields = nullptr;
				if (!PosPair.Value.IsValid() || !PosPair.Value->TryGetObject(Fields) || !Fields || !Fields->IsValid())
				{
					Errors.Add(FString::Printf(TEXT("setup.opponent_skills.%s must be an object of skill values"), *PosPair.Key));
					bOk = false;
					continue;
				}
				TMap<FString, double>& Values = Out.OpponentSkills.Add(PosPair.Key);
				for (const TPair<FString, TSharedPtr<FJsonValue>> Field : (*Fields)->Values)
				{
					double Number = 0.0;
					if (Field.Value.IsValid() && Field.Value->TryGetNumber(Number)) { Values.Add(Field.Key, Number); }
					else
					{
						Errors.Add(FString::Printf(TEXT("setup.opponent_skills.%s.%s must be a number"), *PosPair.Key, *Field.Key));
						bOk = false;
					}
				}
			}
		}
		Out.Referees = FMath::Clamp(static_cast<int32>(UwhPlayNumber(Obj, TEXT("referees"), 0.0)), 0, 3);
		Out.Seed = static_cast<int32>(UwhPlayNumber(Obj, TEXT("seed"), 7.0));
		Out.Seconds = static_cast<float>(UwhPlayNumber(Obj, TEXT("seconds"), 40.0));
		return bOk;
	}

	bool UwhPlayParseSlotXY(const TSharedPtr<FJsonValue>& Value, const FString& Where,
		FUwhSlotXY& Out, TArray<FString>& Errors)
	{
		// [ahead, side] is what docs/ai_tactics.md's tables look like; {"ahead": .., "side": ..} is
		// accepted too because it is easier to read in a hand-written override.
		const TArray<TSharedPtr<FJsonValue>>* Pair = nullptr;
		if (Value.IsValid() && Value->TryGetArray(Pair) && Pair && Pair->Num() >= 2
			&& (*Pair)[0].IsValid() && (*Pair)[1].IsValid())
		{
			double Ahead = 0.0;
			double Side = 0.0;
			if ((*Pair)[0]->TryGetNumber(Ahead) && (*Pair)[1]->TryGetNumber(Side))
			{
				Out.Ahead = static_cast<float>(Ahead);
				Out.Side = static_cast<float>(Side);
				return true;
			}
		}
		const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
		if (Value.IsValid() && Value->TryGetObject(ObjPtr) && ObjPtr && ObjPtr->IsValid())
		{
			Out.Ahead = static_cast<float>(UwhPlayNumber(*ObjPtr, TEXT("ahead"), 0.0));
			Out.Side = static_cast<float>(UwhPlayNumber(*ObjPtr, TEXT("side"), 0.0));
			return true;
		}
		Errors.Add(FString::Printf(TEXT("%s: a slot must be [ahead, side] or {\"ahead\": .., \"side\": ..}"), *Where));
		return false;
	}

	bool UwhPlayParseFormationOverride(const TSharedPtr<FJsonObject>& Obj, FUwhFormationOverride& Out, TArray<FString>& Errors)
	{
		if (!Obj.IsValid()) { return true; }

		bool bOk = true;
		const FString Base = UwhPlayString(Obj, TEXT("base"), TEXT("3-3")).TrimStartAndEnd();
		if (Base.Equals(TEXT("custom"), ESearchCase::IgnoreCase))
		{
			Out.bCustom = true;
		}
		else if (!UwhFormationFromString(Base, Out.Base))
		{
			Errors.Add(FString::Printf(TEXT("formation_override.base \"%s\" is not a formation (or \"custom\")"), *Base));
			bOk = false;
		}

		const TArray<TSharedPtr<FJsonValue>>* OrderArray = nullptr;
		if (Obj->TryGetArrayField(TEXT("order"), OrderArray) && OrderArray)
		{
			for (const TSharedPtr<FJsonValue>& Entry : *OrderArray)
			{
				FString Name;
				EUwhPosition Position = EUwhPosition::LF;
				if (Entry.IsValid() && Entry->TryGetString(Name) && UwhPositionFromName(Name, Position))
				{
					Out.Order.Add(Position);
				}
				else
				{
					Errors.Add(FString::Printf(TEXT("formation_override.order: \"%s\" is not a position"), *Name));
					bOk = false;
				}
			}
		}

		if (const TSharedPtr<FJsonObject> Positions = UwhPlayObjectField(Obj, TEXT("positions")))
		{
			for (const auto& Pair : Positions->Values)
			{
				const FString Key = UwhPlayKey(Pair.Key);
				EUwhPosition Position = EUwhPosition::LF;
				if (!UwhPositionFromName(Key, Position))
				{
					Errors.Add(FString::Printf(TEXT("formation_override.positions.%s is not a position"), *Key));
					bOk = false;
					continue;
				}
				const TSharedPtr<FJsonObject>* RowPtr = nullptr;
				if (!Pair.Value.IsValid() || !Pair.Value->TryGetObject(RowPtr) || !RowPtr)
				{
					Errors.Add(FString::Printf(TEXT("formation_override.positions.%s is not an object"), *Key));
					bOk = false;
					continue;
				}
				const TSharedPtr<FJsonObject> Row = *RowPtr;
				const FString Where = FString::Printf(TEXT("formation_override.positions.%s"), *Key);

				FUwhPositionOverride Override;
				if (UwhPlayHasField(Row, TEXT("loose")))
				{
					Override.bHasLoose = UwhPlayParseSlotXY(Row->TryGetField(TEXT("loose")), Where + TEXT(".loose"), Override.Loose, Errors);
					bOk = Override.bHasLoose && bOk;
				}
				if (UwhPlayHasField(Row, TEXT("team")))
				{
					Override.bHasTeamCarries = UwhPlayParseSlotXY(Row->TryGetField(TEXT("team")), Where + TEXT(".team"), Override.TeamCarries, Errors);
					bOk = Override.bHasTeamCarries && bOk;
				}
				if (UwhPlayHasField(Row, TEXT("opp")))
				{
					Override.bHasOpponentCarries = UwhPlayParseSlotXY(Row->TryGetField(TEXT("opp")), Where + TEXT(".opp"), Override.OpponentCarries, Errors);
					bOk = Override.bHasOpponentCarries && bOk;
				}
				if (UwhPlayHasField(Row, TEXT("cycles")))         { Override.bCycles = UwhPlayBool(Row, TEXT("cycles"), false); }
				if (UwhPlayHasField(Row, TEXT("deep_swing")))      { Override.bDeepSwingStarter = UwhPlayBool(Row, TEXT("deep_swing"), false); }
				if (UwhPlayHasField(Row, TEXT("swing_receiver")))  { Override.bSwingReceiver = UwhPlayBool(Row, TEXT("swing_receiver"), false); }
				if (UwhPlayHasField(Row, TEXT("class")))
				{
					EUwhPositionClass PositionClass = EUwhPositionClass::Forward;
					const FString ClassName = UwhPlayString(Row, TEXT("class"), FString());
					if (UwhPlayPositionClassFromName(ClassName, PositionClass))
					{
						Override.Class = PositionClass;
					}
					else
					{
						Errors.Add(FString::Printf(TEXT("%s.class \"%s\" is not Forward / Wing / Centre / Back / FullBack"), *Where, *ClassName));
						bOk = false;
					}
				}
				Out.Positions.Add(Position, Override);
			}
		}
		return bOk;
	}
}

bool FUwhPlayLoader::Load(const FString& Json, FUwhPlay& Out, TArray<FString>& OutErrors)
{
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutErrors.Add(FString::Printf(TEXT("the play is not valid JSON: %s"), *Reader->GetErrorMessage()));
		return false;
	}
	// Kept verbatim so the run file and the "plays" field of a run spec echo exactly what was loaded.
	Out.SourceJson = Json;
	return LoadFromObject(Root.ToSharedRef(), Out, OutErrors);
}

bool FUwhPlayLoader::LoadFromObject(const TSharedRef<FJsonObject>& Obj, FUwhPlay& Out, TArray<FString>& OutErrors)
{
	const TSharedPtr<FJsonObject> Root = Obj;
	const int32 ErrorsBefore = OutErrors.Num();

	Out.Name = UwhPlayString(Root, TEXT("name"), TEXT("play"));
	Out.Version = static_cast<int32>(UwhPlayNumber(Root, TEXT("version"), 1.0));
	Out.Description = UwhPlayString(Root, TEXT("description"), FString());
	Out.Notes = UwhPlayString(Root, TEXT("notes"), FString());

	Out.TeamSpec = UwhPlayString(Root, TEXT("team"), TEXT("any")).TrimStartAndEnd();
	if (!Out.TeamSpec.Equals(TEXT("any"), ESearchCase::IgnoreCase)
		&& !Out.TeamSpec.Equals(TEXT("White"), ESearchCase::IgnoreCase)
		&& !Out.TeamSpec.Equals(TEXT("Black"), ESearchCase::IgnoreCase))
	{
		OutErrors.Add(FString::Printf(TEXT("\"team\": \"%s\" is not any / White / Black"), *Out.TeamSpec));
	}

	const FString FormationName = UwhPlayString(Root, TEXT("formation"), FString()).TrimStartAndEnd();
	if (!FormationName.IsEmpty())
	{
		if (UwhFormationFromString(FormationName, Out.Formation))
		{
			Out.bHasFormation = true;
		}
		else
		{
			OutErrors.Add(FString::Printf(TEXT("\"formation\": \"%s\" is not one of 3-3 / 2-3-1 / 3-2-1 / 3-1-2 / 2-2-2"), *FormationName));
		}
	}

	if (const TSharedPtr<FJsonObject> OverrideObj = UwhPlayObjectField(Root, TEXT("formation_override")))
	{
		Out.bHasFormationOverride = true;
		UwhPlayParseFormationOverride(OverrideObj, Out.FormationOverride, OutErrors);
		// A non-custom override sits on the play's formation unless it named its own base.
		if (!Out.FormationOverride.bCustom && !UwhPlayHasField(OverrideObj, TEXT("base")) && Out.bHasFormation)
		{
			Out.FormationOverride.Base = Out.Formation;
		}
	}

	// ---- named points ------------------------------------------------------------
	if (const TSharedPtr<FJsonObject> Points = UwhPlayObjectField(Root, TEXT("points")))
	{
		for (const auto& Pair : Points->Values)
		{
			const FString Key = UwhPlayKey(Pair.Key);
			FUwhPlayPoint Point;
			if (UwhPlayParsePoint(Pair.Value, FString::Printf(TEXT("points.%s"), *Key), Point, OutErrors))
			{
				Out.Points.Add(Key, Point);
			}
		}
	}

	// ---- setup -------------------------------------------------------------------
	UwhPlayParseSetup(UwhPlayObjectField(Root, TEXT("setup")), Out.Setup, OutErrors);

	// ---- phases ------------------------------------------------------------------
	const TArray<TSharedPtr<FJsonValue>>* PhaseArray = nullptr;
	if (Root->TryGetArrayField(TEXT("phases"), PhaseArray) && PhaseArray)
	{
		for (int32 PhaseIndex = 0; PhaseIndex < PhaseArray->Num(); ++PhaseIndex)
		{
			const TSharedPtr<FJsonObject>* PhaseObjPtr = nullptr;
			if (!(*PhaseArray)[PhaseIndex].IsValid() || !(*PhaseArray)[PhaseIndex]->TryGetObject(PhaseObjPtr) || !PhaseObjPtr)
			{
				OutErrors.Add(FString::Printf(TEXT("phases[%d] is not an object"), PhaseIndex));
				continue;
			}
			const TSharedPtr<FJsonObject> PhaseObj = *PhaseObjPtr;

			FUwhPlayPhase Phase;
			Phase.Id = UwhPlayString(PhaseObj, TEXT("id"), FString::Printf(TEXT("phase%d"), PhaseIndex));
			Phase.Caption = UwhPlayString(PhaseObj, TEXT("caption"), FString());
			Phase.bTerminal = UwhPlayBool(PhaseObj, TEXT("terminal"), false);
			Phase.bPauseOnEnter = UwhPlayBool(PhaseObj, TEXT("pause_on_enter"), false);

			if (const TSharedPtr<FJsonObject> RulesObj = UwhPlayObjectField(PhaseObj, TEXT("rules")))
			{
				for (const auto& Pair : RulesObj->Values)
				{
					const FString PositionKey = UwhPlayKey(Pair.Key);
					const TArray<TSharedPtr<FJsonValue>>* RuleArray = nullptr;
					if (!Pair.Value.IsValid() || !Pair.Value->TryGetArray(RuleArray) || !RuleArray)
					{
						OutErrors.Add(FString::Printf(TEXT("phase %s / %s: rules must be a list"), *Phase.Id, *PositionKey));
						continue;
					}
					TArray<FUwhPlayRule> Rules;
					for (int32 RuleIndex = 0; RuleIndex < RuleArray->Num(); ++RuleIndex)
					{
						const TSharedPtr<FJsonObject>* RuleObjPtr = nullptr;
						if (!(*RuleArray)[RuleIndex].IsValid() || !(*RuleArray)[RuleIndex]->TryGetObject(RuleObjPtr) || !RuleObjPtr)
						{
							OutErrors.Add(FString::Printf(TEXT("phase %s / %s / rule %d is not an object"),
								*Phase.Id, *PositionKey, RuleIndex + 1));
							continue;
						}
						// The default id is the one every log line, sample row and HUD label uses.
						const FString DefaultId = FString::Printf(TEXT("%s/%s#%d"), *Phase.Id, *PositionKey, RuleIndex + 1);
						const FString Where = FString::Printf(TEXT("phase %s / %s / rule %d"), *Phase.Id, *PositionKey, RuleIndex + 1);
						FUwhPlayRule Rule;
						if (UwhPlayParseRule(*RuleObjPtr, DefaultId, Where, Rule, OutErrors))
						{
							Rules.Add(Rule);
						}
					}
					Phase.Rules.Add(PositionKey, Rules);
				}
			}

			const TArray<TSharedPtr<FJsonValue>>* NextArray = nullptr;
			if (PhaseObj->TryGetArrayField(TEXT("next"), NextArray) && NextArray)
			{
				for (int32 NextIndex = 0; NextIndex < NextArray->Num(); ++NextIndex)
				{
					const TSharedPtr<FJsonObject>* NextObjPtr = nullptr;
					if (!(*NextArray)[NextIndex].IsValid() || !(*NextArray)[NextIndex]->TryGetObject(NextObjPtr) || !NextObjPtr)
					{
						OutErrors.Add(FString::Printf(TEXT("phase %s / next[%d] is not an object"), *Phase.Id, NextIndex));
						continue;
					}
					const TSharedPtr<FJsonObject> NextObj = *NextObjPtr;
					FUwhPlayTransition Transition;
					Transition.To = UwhPlayString(NextObj, TEXT("to"), FString()).TrimStartAndEnd();
					const FString WhenText = UwhPlayString(NextObj, TEXT("when"), FString()).TrimStartAndEnd();
					const FString Where = FString::Printf(TEXT("phase %s / next[%d]"), *Phase.Id, NextIndex);
					if (Transition.To.IsEmpty())
					{
						OutErrors.Add(FString::Printf(TEXT("%s: \"to\" is missing"), *Where));
						continue;
					}
					if (WhenText.Equals(TEXT("manual"), ESearchCase::IgnoreCase))
					{
						// "manual" is the coach stepping through with Coach.Next, not a sensor read.
						Transition.bManual = true;
					}
					else if (!WhenText.IsEmpty())
					{
						Transition.When = UwhPlayParseExpr(WhenText, Where + TEXT(" when"), OutErrors);
						if (!Transition.When.IsValid()) { continue; }
					}
					else
					{
						OutErrors.Add(FString::Printf(TEXT("%s: \"when\" is missing (use \"manual\" for a coach-driven step)"), *Where));
						continue;
					}
					Phase.Next.Add(Transition);
				}
			}
			Out.Phases.Add(Phase);
		}
	}

	// ---- expectations -------------------------------------------------------------
	const TArray<TSharedPtr<FJsonValue>>* ExpectArray = nullptr;
	if (Root->TryGetArrayField(TEXT("expect"), ExpectArray) && ExpectArray)
	{
		for (int32 Index = 0; Index < ExpectArray->Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>* ExpectObjPtr = nullptr;
			if (!(*ExpectArray)[Index].IsValid() || !(*ExpectArray)[Index]->TryGetObject(ExpectObjPtr) || !ExpectObjPtr)
			{
				OutErrors.Add(FString::Printf(TEXT("expect[%d] is not an object"), Index));
				continue;
			}
			const TSharedPtr<FJsonObject> ExpectObj = *ExpectObjPtr;

			FUwhPlayExpect Expect;
			Expect.Id = UwhPlayString(ExpectObj, TEXT("id"), FString::Printf(TEXT("expect%d"), Index + 1));
			Expect.Text = UwhPlayString(ExpectObj, TEXT("text"), FString());
			Expect.bNever = UwhPlayBool(ExpectObj, TEXT("never"), false);
			Expect.By = UwhPlayHasField(ExpectObj, TEXT("by"))
				? static_cast<float>(UwhPlayNumber(ExpectObj, TEXT("by"), -1.0)) : -1.f;

			const FString Where = FString::Printf(TEXT("expect %s"), *Expect.Id);
			const FString WhenText = UwhPlayString(ExpectObj, TEXT("when"), FString()).TrimStartAndEnd();
			if (WhenText.IsEmpty())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: \"when\" is missing"), *Where));
				continue;
			}
			Expect.When = UwhPlayParseExpr(WhenText, Where + TEXT(" when"), OutErrors);
			if (!Expect.When.IsValid()) { continue; }

			const FString UntilText = UwhPlayString(ExpectObj, TEXT("until"), FString()).TrimStartAndEnd();
			if (!UntilText.IsEmpty())
			{
				Expect.Until = UwhPlayParseExpr(UntilText, Where + TEXT(" until"), OutErrors);
				if (!Expect.Until.IsValid()) { continue; }
			}
			const FString AfterText = UwhPlayString(ExpectObj, TEXT("after"), FString()).TrimStartAndEnd();
			if (!AfterText.IsEmpty())
			{
				Expect.After = UwhPlayParseExpr(AfterText, Where + TEXT(" after"), OutErrors);
				if (!Expect.After.IsValid()) { continue; }
			}
			Out.Expect.Add(Expect);
		}
	}

	// A play that could not be read is not worth validating; the parse errors are the report.
	if (OutErrors.Num() > ErrorsBefore) { return false; }
	return Validate(Out, OutErrors);
}

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

namespace
{
	enum class EUwhPlayExprContext : uint8 { Rule, Transition, Expect };

	/** Every point a play writes, for the "named point exists" and "landmark is known" checks. */
	void UwhPlayCheckPoint(const FUwhPlayPoint& Point, const FUwhPlay& Play, const FString& Where,
		TArray<FString>& Errors, TSet<FString>* UsedNames)
	{
		switch (Point.Kind)
		{
		case EUwhPlayPointKind::Pitch:
			// Outside 0..1 is legal (a metre behind the goal line is a real staging spot), but a
			// wild number is a typo worth naming.
			if (Point.U < -0.5 || Point.U > 1.5 || Point.V < -0.5 || Point.V > 1.5)
			{
				Errors.Add(FString::Printf(TEXT("%s: u/v (%.2f, %.2f) are far outside the pitch; u and v run 0..1"),
					*Where, Point.U, Point.V));
			}
			break;

		case EUwhPlayPointKind::Landmark:
			if (!UwhIsPlayLandmark(Point.Name))
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" is not a landmark"), *Where, *Point.Name));
			}
			break;

		case EUwhPlayPointKind::Relative:
		{
			EUwhPosition Unused = EUwhPosition::LF;
			if (!UwhIsPlayLandmark(Point.Name) && !UwhPositionFromName(Point.Name, Unused)
				&& !Play.Points.Contains(Point.Name))
			{
				Errors.Add(FString::Printf(TEXT("%s: \"from\": \"%s\" is neither a landmark, a position nor a named point"),
					*Where, *Point.Name));
			}
			else if (Play.Points.Contains(Point.Name) && UsedNames)
			{
				UsedNames->Add(Point.Name);
			}
			break;
		}

		case EUwhPlayPointKind::Named:
		{
			EUwhPosition AsPosition = EUwhPosition::LF;
			if (!Play.Points.Contains(Point.Name) && !UwhPositionFromName(Point.Name, AsPosition))
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" is not a named point of this play, a landmark or a position (points: %d)"),
					*Where, *Point.Name, Play.Points.Num()));
			}
			else if (Play.Points.Contains(Point.Name) && UsedNames)
			{
				UsedNames->Add(Point.Name);
			}
			break;
		}
		}
	}

	/** A raw reference argument: a position, a landmark, a named point, or player(POS)/opponent(POS). */
	void UwhPlayCheckRefArg(const FString& Raw, const FUwhPlay& Play, const FString& Where, TArray<FString>& Errors)
	{
		EUwhPosition Position = EUwhPosition::LF;
		if (UwhPositionFromName(Raw, Position) || UwhIsPlayLandmark(Raw) || Play.Points.Contains(Raw))
		{
			return;
		}
		// "me" is a point, not a sensor: lane_clear(me, their_goal) asks about the lane from where the
		// asking bot is. The sensor adapter resolves it; it is not a landmark, because a landmark has
		// to resolve without a point of view (UwhResolvePlayPoint has no bot).
		if (Raw.Equals(TEXT("me"), ESearchCase::CaseSensitive)) { return; }

		// "opponent(RF)" / "player(LW)" as an argument: a point standing for that swimmer.
		std::string Path;
		std::vector<UwhExpr::Arg> Args;
		if (UwhExpr::ParseRef(TCHAR_TO_UTF8(*Raw), Path, Args))
		{
			const FString PathText = UTF8_TO_TCHAR(Path.c_str());
			if ((PathText == TEXT("player") || PathText == TEXT("opponent")) && Args.size() == 1 && !Args[0].bIsNumber)
			{
				const FString ArgText = UTF8_TO_TCHAR(Args[0].Ref.c_str());
				if (UwhPositionFromName(ArgText, Position)) { return; }
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" - \"%s\" is not a position"), *Where, *Raw, *ArgText));
				return;
			}
			// A bare sensor read used as a point ("puck" is a landmark and already returned above).
			int32 Extra = 0;
			bool bFromMe = false;
			if (UwhPlayFindSensor(PathText, Extra, bFromMe)) { return; }
		}

		Errors.Add(FString::Printf(TEXT("%s: \"%s\" is not a position, a landmark, a named point or player(POS) / opponent(POS)"),
			*Where, *Raw));
	}

	/** Sensor names, arities and scopes of one condition. */
	void UwhPlayCheckExpr(const TSharedPtr<UwhExpr::Expr>& Expr, EUwhPlayExprContext Context,
		const FUwhPlay& Play, const FString& Where, TArray<FString>& Errors)
	{
		if (!Expr.IsValid() || !Expr->IsValid()) { return; }

		for (const std::pair<std::string, size_t>& Ref : Expr->Refs())
		{
			const FString Path = UTF8_TO_TCHAR(Ref.first.c_str());
			const int32 ArgCount = static_cast<int32>(Ref.second);

			int32 Extra = 0;
			bool bFromMe = false;
			const FUwhSensorDef* Def = UwhPlayFindSensor(Path, Extra, bFromMe);
			if (!Def)
			{
				Errors.Add(FString::Printf(TEXT("%s: unknown sensor \"%s\""), *Where, *Path));
				continue;
			}

			// Arity: Args is the count AFTER the leading position argument of the player / opponent
			// forms, and -1 means "0 or 1" (event.pass_received).
			const int32 Wanted = Def->Args;
			const int32 Given = ArgCount - Extra;
			const bool bArityOk = (Wanted < 0) ? (Given == 0 || Given == 1) : (Given == Wanted);
			if (Given < 0 || !bArityOk)
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" takes %s argument(s), got %d"),
					*Where, *Path,
					(Wanted < 0) ? TEXT("0 or 1") : *FString::FromInt(Wanted + Extra),
					ArgCount));
				continue;
			}

			// Scope. A me.* read needs a bot, so it is meaningless in a phase transition or an
			// expectation; a run aggregate is only defined over a whole run.
			const EUwhSensorScope Scope = bFromMe ? EUwhSensorScope::Any : Def->Scope;
			if (Scope == EUwhSensorScope::BotOnly && Context != EUwhPlayExprContext::Rule)
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" is a bot's own point of view and cannot be used in %s; name the position instead (player(POS).%s)"),
					*Where, *Path,
					(Context == EUwhPlayExprContext::Transition) ? TEXT("a phase transition") : TEXT("an expectation"),
					*Path.RightChop(3)));
			}
			else if (Scope == EUwhSensorScope::ExpectOnly && Context != EUwhPlayExprContext::Expect)
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" is a run aggregate and is only valid in \"expect\""), *Where, *Path));
			}
		}

		for (const std::string& Raw : Expr->RefArgs())
		{
			UwhPlayCheckRefArg(UTF8_TO_TCHAR(Raw.c_str()), Play, Where, Errors);
		}
	}

	/** One rule (and its sub-tree). */
	void UwhPlayCheckRule(const FUwhPlayRule& Rule, const FUwhPlay& Play, const FString& Where,
		TArray<FString>& Errors, TSet<FString>& UsedNames)
	{
		UwhPlayCheckExpr(Rule.When, EUwhPlayExprContext::Rule, Play, Where + TEXT(" when"), Errors);

		if (Rule.bNested)
		{
			if (Rule.Nested.Num() == 0)
			{
				Errors.Add(FString::Printf(TEXT("%s: an empty nested rule list can never act"), *Where));
			}
			for (const FUwhPlayRule& Child : Rule.Nested)
			{
				UwhPlayCheckRule(Child, Play, FString::Printf(TEXT("%s / %s"), *Where, *Child.Id), Errors, UsedNames);
			}
			return;
		}

		const FUwhPlayAction& Action = Rule.Action;
		const FString VerbWhere = FString::Printf(TEXT("%s (%s)"), *Where, UwhPlayVerbName(Action.Verb));

		// Every verb has the parameters it needs.
		switch (Action.Verb)
		{
		case EUwhPlayVerb::GoTo:
		case EUwhPlayVerb::Hold:
		case EUwhPlayVerb::CarryTo:
			if (!Action.bHasTarget) { Errors.Add(FString::Printf(TEXT("%s: needs a point"), *VerbWhere)); }
			break;
		case EUwhPlayVerb::PassTo:
		{
			EUwhPosition Receiver = EUwhPosition::LF;
			if (Action.Receiver.IsEmpty())
			{
				Errors.Add(FString::Printf(TEXT("%s: needs a receiving position"), *VerbWhere));
			}
			else if (!UwhPositionFromName(Action.Receiver, Receiver))
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" is not a position"), *VerbWhere, *Action.Receiver));
			}
			else if (Play.bHasFormation && !UwhPlayFormationHas(Play.Formation, Receiver) && !Play.bHasFormationOverride)
			{
				Errors.Add(FString::Printf(TEXT("%s: %s does not play in the %s"),
					*VerbWhere, *Action.Receiver, UwhFormationName(Play.Formation)));
			}
			break;
		}
		case EUwhPlayVerb::Dump:
			if (!Action.bHasTarget && !Action.bDumpAwayFromThreat)
			{
				Errors.Add(FString::Printf(TEXT("%s: needs a point or \"away_from_threat\""), *VerbWhere));
			}
			break;
		case EUwhPlayVerb::Screen:
		{
			EUwhPosition Opponent = EUwhPosition::LF;
			if (Action.ScreenOpponent.IsEmpty())
			{
				Errors.Add(FString::Printf(TEXT("%s: needs \"opponent\": \"nearest\" or one of their positions"), *VerbWhere));
			}
			else if (!Action.ScreenOpponent.Equals(TEXT("nearest"), ESearchCase::IgnoreCase)
				&& !UwhPositionFromName(Action.ScreenOpponent, Opponent))
			{
				Errors.Add(FString::Printf(TEXT("%s: \"%s\" is neither \"nearest\" nor a position"), *VerbWhere, *Action.ScreenOpponent));
			}
			UwhPlayCheckPoint(Action.ScreenFrom, Play, VerbWhere + TEXT(" from"), Errors, &UsedNames);
			break;
		}
		case EUwhPlayVerb::Face:
			if (!Action.bHasFace) { Errors.Add(FString::Printf(TEXT("%s: needs a point"), *VerbWhere)); }
			break;
		default:
			break;
		}

		if (Action.bHasTarget) { UwhPlayCheckPoint(Action.Target, Play, VerbWhere + TEXT(" target"), Errors, &UsedNames); }
		if (Action.bHasFace)   { UwhPlayCheckPoint(Action.Face, Play, VerbWhere + TEXT(" face"), Errors, &UsedNames); }
	}
}

bool FUwhPlayLoader::Validate(const FUwhPlay& Play, TArray<FString>& OutErrors, TArray<FString>* OutWarnings)
{
	const int32 ErrorsBefore = OutErrors.Num();
	TSet<FString> UsedPointNames;

	// ---- the play's positions ------------------------------------------------------
	// Without a formation (or with a custom override) any of the ten names is fair game.
	const bool bAnyPosition = !Play.bHasFormation || (Play.bHasFormationOverride && Play.FormationOverride.bCustom);
	auto PositionIsInPlay = [&Play, bAnyPosition](const FString& Name, EUwhPosition& Out) -> bool
	{
		if (!UwhPositionFromName(Name, Out)) { return false; }
		if (bAnyPosition) { return true; }
		if (Play.bHasFormationOverride && Play.FormationOverride.Positions.Contains(Out)) { return true; }
		return UwhPlayFormationHas(Play.Formation, Out);
	};

	// ---- named points --------------------------------------------------------------
	for (const TPair<FString, FUwhPlayPoint>& Pair : Play.Points)
	{
		UwhPlayCheckPoint(Pair.Value, Play, FString::Printf(TEXT("points.%s"), *Pair.Key), OutErrors, nullptr);
		if (Pair.Value.Kind == EUwhPlayPointKind::Named)
		{
			OutErrors.Add(FString::Printf(TEXT("points.%s refers to another named point (\"%s\"); only one level is allowed"),
				*Pair.Key, *Pair.Value.Name));
		}
	}

	// ---- phases --------------------------------------------------------------------
	TSet<FString> PhaseIds;
	for (const FUwhPlayPhase& Phase : Play.Phases)
	{
		if (Phase.Id.IsEmpty())
		{
			OutErrors.Add(TEXT("a phase has no id"));
		}
		else if (PhaseIds.Contains(Phase.Id))
		{
			OutErrors.Add(FString::Printf(TEXT("phase id \"%s\" appears twice"), *Phase.Id));
		}
		PhaseIds.Add(Phase.Id);
	}

	for (const FUwhPlayPhase& Phase : Play.Phases)
	{
		for (const TPair<FString, TArray<FUwhPlayRule>>& Pair : Phase.Rules)
		{
			EUwhPosition Position = EUwhPosition::LF;
			if (Pair.Key != TEXT("*") && !PositionIsInPlay(Pair.Key, Position))
			{
				EUwhPosition Known = EUwhPosition::LF;
				OutErrors.Add(UwhPositionFromName(Pair.Key, Known)
					? FString::Printf(TEXT("phase %s: %s does not play in the %s"), *Phase.Id, *Pair.Key, UwhFormationName(Play.Formation))
					: FString::Printf(TEXT("phase %s: \"%s\" is not a position (or \"*\")"), *Phase.Id, *Pair.Key));
			}
			if (Pair.Value.Num() == 0)
			{
				OutErrors.Add(FString::Printf(TEXT("phase %s / %s: the rule list is empty"), *Phase.Id, *Pair.Key));
			}
			for (const FUwhPlayRule& Rule : Pair.Value)
			{
				UwhPlayCheckRule(Rule, Play, FString::Printf(TEXT("phase %s / %s / rule %s"), *Phase.Id, *Pair.Key, *Rule.Id),
					OutErrors, UsedPointNames);
			}
			// A list whose last rule is conditional can fall off the end; that is legal (the bot
			// runs its normal tree) but almost always a mistake worth flagging.
			if (OutWarnings && Pair.Value.Num() > 0 && Pair.Value.Last().When.IsValid())
			{
				OutWarnings->Add(FString::Printf(TEXT("phase %s / %s: every rule is conditional, so some ticks fall through to the normal tree; add a final {\"do\": \"default\"} if that is what you mean"),
					*Phase.Id, *Pair.Key));
			}
		}

		for (int32 Index = 0; Index < Phase.Next.Num(); ++Index)
		{
			const FUwhPlayTransition& Transition = Phase.Next[Index];
			const FString Where = FString::Printf(TEXT("phase %s / next[%d]"), *Phase.Id, Index);
			if (!Transition.To.Equals(TEXT("end"), ESearchCase::IgnoreCase) && !PhaseIds.Contains(Transition.To))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: \"to\": \"%s\" is not a phase of this play"), *Where, *Transition.To));
			}
			UwhPlayCheckExpr(Transition.When, EUwhPlayExprContext::Transition, Play, Where + TEXT(" when"), OutErrors);
		}

		if (!Phase.bTerminal && Phase.Next.Num() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("phase %s has no \"next\" and is not terminal, so the play would stop there"), *Phase.Id));
		}
		if (Phase.bTerminal && Phase.Next.Num() > 0 && OutWarnings)
		{
			OutWarnings->Add(FString::Printf(TEXT("phase %s is terminal, so its \"next\" list is never evaluated"), *Phase.Id));
		}
	}

	// Unreachable phases: phase 0 is the start, everything else needs somebody to point at it.
	if (OutWarnings && Play.Phases.Num() > 1)
	{
		TSet<FString> Reachable;
		Reachable.Add(Play.Phases[0].Id);
		for (const FUwhPlayPhase& Phase : Play.Phases)
		{
			for (const FUwhPlayTransition& Transition : Phase.Next) { Reachable.Add(Transition.To); }
		}
		for (const FUwhPlayPhase& Phase : Play.Phases)
		{
			if (!Reachable.Contains(Phase.Id))
			{
				OutWarnings->Add(FString::Printf(TEXT("phase %s is not the first phase and no transition names it"), *Phase.Id));
			}
		}
	}

	// ---- expectations ---------------------------------------------------------------
	TSet<FString> ExpectIds;
	for (const FUwhPlayExpect& Expect : Play.Expect)
	{
		const FString Where = FString::Printf(TEXT("expect %s"), *Expect.Id);
		if (ExpectIds.Contains(Expect.Id))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: the id appears twice"), *Where));
		}
		ExpectIds.Add(Expect.Id);

		// Exactly one of by / never: "true by 8 s" and "never true" are different checks and an
		// entry that claims both cannot be scored.
		const bool bHasBy = Expect.By >= 0.f;
		if (bHasBy == Expect.bNever)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs exactly one of \"by\": <seconds> or \"never\": true"), *Where));
		}
		if (!Expect.bNever && Expect.Until.IsValid())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: \"until\" only applies to a \"never\" check"), *Where));
		}
		UwhPlayCheckExpr(Expect.When, EUwhPlayExprContext::Expect, Play, Where + TEXT(" when"), OutErrors);
		UwhPlayCheckExpr(Expect.Until, EUwhPlayExprContext::Expect, Play, Where + TEXT(" until"), OutErrors);
		UwhPlayCheckExpr(Expect.After, EUwhPlayExprContext::Expect, Play, Where + TEXT(" after"), OutErrors);
	}
	if (OutWarnings && Play.Expect.Num() < 3 && !Play.IsFormationOnly())
	{
		OutWarnings->Add(FString::Printf(TEXT("only %d expectation(s): a play the simulator can score needs at least three"), Play.Expect.Num()));
	}

	// ---- setup -----------------------------------------------------------------------
	{
		const FUwhPlaySetup& Setup = Play.Setup;
		const FUwhPlayFrame Frame = FUwhPlayFrame::For(EUwhTeam::White, UwhPlayDefaultCourt);

		if (Setup.bHasPuck) { UwhPlayCheckPoint(Setup.Puck, Play, TEXT("setup.puck"), OutErrors, &UsedPointNames); }

		EUwhPosition Position = EUwhPosition::LF;
		if (!Setup.Carrier.IsEmpty() && !PositionIsInPlay(Setup.Carrier, Position))
		{
			OutErrors.Add(FString::Printf(TEXT("setup.carrier \"%s\" is not a position of this play"), *Setup.Carrier));
		}
		if (!Setup.OpponentCarrier.IsEmpty() && !UwhPositionFromName(Setup.OpponentCarrier, Position))
		{
			OutErrors.Add(FString::Printf(TEXT("setup.opponent_carrier \"%s\" is not a position"), *Setup.OpponentCarrier));
		}
		if (!Setup.Carrier.IsEmpty() && !Setup.OpponentCarrier.IsEmpty())
		{
			OutErrors.Add(TEXT("setup names both a carrier and an opponent_carrier; only one side can start with the puck"));
		}
		for (const FString& Name : Setup.Roster)
		{
			if (!PositionIsInPlay(Name, Position))
			{
				OutErrors.Add(FString::Printf(TEXT("setup.roster: \"%s\" is not a position of this play"), *Name));
			}
		}
		if (Setup.OpponentCount > 6 || (Setup.OpponentCount == 0 && !Setup.OpponentPlayers.IsEmpty()))
		{
			OutErrors.Add(FString::Printf(TEXT("setup.opponent_count %d: 0..6"), Setup.OpponentCount));
		}
		if (!Setup.OpponentStart.IsEmpty()
			&& !Setup.OpponentStart.Equals(TEXT("mirror_surface"), ESearchCase::IgnoreCase)
			&& !Setup.OpponentStart.Equals(TEXT("advantage_line"), ESearchCase::IgnoreCase)
			&& !Setup.OpponentStart.Equals(TEXT("advantage_taker"), ESearchCase::IgnoreCase))
		{
			OutErrors.Add(FString::Printf(TEXT("setup.opponent_start \"%s\" is not mirror_surface / advantage_line / advantage_taker"),
				*Setup.OpponentStart));
		}
		if (Setup.Seconds <= 0.f)
		{
			OutErrors.Add(FString::Printf(TEXT("setup.seconds %.1f: a play needs a positive length"), Setup.Seconds));
		}

		// Placements: the point has to be well formed, inside the court, and clear of the goals.
		auto CheckPlacement = [&](const FString& Where, const FUwhPlayerSetup& Entry)
		{
			if (!Entry.bHasAt) { return; }
			UwhPlayCheckPoint(Entry.At, Play, Where, OutErrors, &UsedPointNames);
			if (Entry.Breath > 1.f || (Entry.Breath < 0.f && Entry.Breath > -0.5f))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: breath %.2f is outside 0..1"), *Where, Entry.Breath));
			}
			if (Entry.At.Kind != EUwhPlayPointKind::Pitch) { return; }

			// Outside the court box is an error; inside the goal keep-out is a warning, because the
			// documented goal-defence scenarios legitimately stage a defender right on the mouth.
			if (Entry.At.U < -0.02 || Entry.At.U > 1.02 || Entry.At.V < -0.02 || Entry.At.V > 1.02)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: u/v (%.2f, %.2f) is outside the court"), *Where, Entry.At.U, Entry.At.V));
				return;
			}
			if (!OutWarnings) { return; }
			const FVector At = Frame.ToWorld(Entry.At.U, Entry.At.V, Frame.FloorZ);
			const FVector OwnGoal = Frame.ToWorld(0.0, 0.5, Frame.FloorZ);
			const FVector TheirGoal = Frame.ToWorld(1.0, 0.5, Frame.FloorZ);
			const double Nearest = FMath::Min(FVector::Dist2D(At, OwnGoal), FVector::Dist2D(At, TheirGoal));
			if (Nearest < UwhPlayGoalKeepOut)
			{
				OutWarnings->Add(FString::Printf(TEXT("%s: %.0f cm from a goal mouth, inside the AI's %.0f cm keep-out; the bot will be pushed out of it"),
					*Where, Nearest, UwhPlayGoalKeepOut));
			}
		};

		for (const TPair<FString, FUwhPlayerSetup>& Pair : Setup.Players)
		{
			if (!PositionIsInPlay(Pair.Key, Position))
			{
				OutErrors.Add(FString::Printf(TEXT("setup.players.%s is not a position of this play"), *Pair.Key));
			}
			CheckPlacement(FString::Printf(TEXT("setup.players.%s"), *Pair.Key), Pair.Value);
		}
		if (Setup.bHasDefault) { CheckPlacement(TEXT("setup.players.*"), Setup.Default); }
		for (const TPair<FString, FUwhPlayerSetup>& Pair : Setup.OpponentPlayers)
		{
			if (Pair.Key != TEXT("*") && !UwhPositionFromName(Pair.Key, Position))
			{
				OutErrors.Add(FString::Printf(TEXT("setup.opponent_players.%s is not a position (or \"*\")"), *Pair.Key));
			}
			CheckPlacement(FString::Printf(TEXT("setup.opponent_players.%s"), *Pair.Key), Pair.Value);
			if (OutWarnings && !Pair.Value.Script.IsEmpty() && Setup.Opponents != EUwhOpponentMode::Scripted)
			{
				OutWarnings->Add(FString::Printf(TEXT("setup.opponent_players.%s has a \"script\" but setup.opponents is \"%s\"; the sentence is ignored"),
					*Pair.Key, UwhPlayOpponentModeName(Setup.Opponents)));
			}
		}

		// A carrier left at the surface drops the puck on its first tick (docs/sim_harness.md).
		if (OutWarnings && !Setup.Carrier.IsEmpty())
		{
			const FUwhPlayerSetup* Entry = Setup.Players.Find(Setup.Carrier);
			if (!Entry && Setup.bHasDefault) { Entry = &Setup.Default; }
			if (Entry && !Entry->bDown)
			{
				OutWarnings->Add(FString::Printf(TEXT("setup.carrier %s is placed at the surface and will drop the puck immediately; place it \"down\""),
					*Setup.Carrier));
			}
		}
	}

	// ---- the formation override -------------------------------------------------------
	if (Play.bHasFormationOverride)
	{
		const FUwhFormationOverride& Override = Play.FormationOverride;
		if (Override.bCustom && Override.Positions.Num() != 6)
		{
			OutErrors.Add(FString::Printf(TEXT("formation_override: a \"custom\" base must list all six positions, got %d"),
				Override.Positions.Num()));
		}
		if (Override.bCustom)
		{
			for (const TPair<EUwhPosition, FUwhPositionOverride>& Pair : Override.Positions)
			{
				if (!Pair.Value.bHasLoose || !Pair.Value.bHasTeamCarries || !Pair.Value.bHasOpponentCarries)
				{
					OutErrors.Add(FString::Printf(TEXT("formation_override.positions.%s: a \"custom\" base needs all three of loose / team / opp"),
						UwhPositionName(Pair.Key)));
				}
			}
			if (!Override.Order.IsEmpty() && Override.Order.Num() != Override.Positions.Num())
			{
				OutErrors.Add(FString::Printf(TEXT("formation_override.order lists %d positions but \"positions\" has %d"),
					Override.Order.Num(), Override.Positions.Num()));
			}
		}
		else
		{
			for (const TPair<EUwhPosition, FUwhPositionOverride>& Pair : Override.Positions)
			{
				if (!UwhPlayFormationHas(Override.Base, Pair.Key))
				{
					OutErrors.Add(FString::Printf(TEXT("formation_override.positions.%s: the %s does not field that position"),
						UwhPositionName(Pair.Key), UwhFormationName(Override.Base)));
				}
			}
		}
	}

	// ---- warnings: points nobody uses ---------------------------------------------------
	if (OutWarnings)
	{
		for (const TPair<FString, FUwhPlayPoint>& Pair : Play.Points)
		{
			if (!UsedPointNames.Contains(Pair.Key))
			{
				OutWarnings->Add(FString::Printf(TEXT("points.%s is never used"), *Pair.Key));
			}
		}
	}

	return OutErrors.Num() == ErrorsBefore;
}

// ---------------------------------------------------------------------------
// Vocabulary dump
// ---------------------------------------------------------------------------

namespace
{
	const TCHAR* UwhPlaySensorTypeName(EUwhSensorType Type)
	{
		switch (Type)
		{
		case EUwhSensorType::Number: return TEXT("number");
		case EUwhSensorType::String: return TEXT("string");
		case EUwhSensorType::Bool:
		default:                     return TEXT("bool");
		}
	}

	const TCHAR* UwhPlaySensorScopeName(EUwhSensorScope Scope)
	{
		switch (Scope)
		{
		case EUwhSensorScope::BotOnly:    return TEXT("bot");
		case EUwhSensorScope::ExpectOnly: return TEXT("expect");
		case EUwhSensorScope::Any:
		default:                          return TEXT("any");
		}
	}

	using FUwhPlayWriter = TJsonWriter<TCHAR>;
	using FUwhPlayWriterFactory = TJsonWriterFactory<TCHAR>;

	void UwhPlayWriteSensor(const TSharedRef<FUwhPlayWriter>& Writer, const FString& Path,
		const FUwhSensorDef& Def, int32 ExtraArgs, EUwhSensorScope Scope, const FString& Note)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("path"), Path);
		Writer->WriteValue(TEXT("type"), FString(UwhPlaySensorTypeName(Def.Type)));
		// -1 stays -1 ("0 or 1"); everything else gains the leading position argument of the
		// player / opponent forms so the printed number is what the author actually writes.
		Writer->WriteValue(TEXT("args"), (Def.Args < 0) ? -1 : (Def.Args + ExtraArgs));
		Writer->WriteValue(TEXT("scope"), FString(UwhPlaySensorScopeName(Scope)));
		Writer->WriteValue(TEXT("note"), Note);
		Writer->WriteObjectEnd();
	}
}

FString FUwhPlayLoader::DumpVocabulary()
{
	FString Out;
	const TSharedRef<FUwhPlayWriter> Writer = FUwhPlayWriterFactory::Create(&Out);
	Writer->WriteObjectStart();

	// ---- verbs ----------------------------------------------------------------------
	Writer->WriteArrayStart(TEXT("verbs"));
	for (const FUwhVerbDef& Def : UwhPlayVerbs())
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), FString(Def.Name));
		Writer->WriteValue(TEXT("params"), FString(Def.Params));
		Writer->WriteValue(TEXT("note"), FString(Def.Note));
		Writer->WriteObjectEnd();
	}
	Writer->WriteArrayEnd();

	// ---- sensors, with the generated player / opponent families spelled out ----------
	Writer->WriteArrayStart(TEXT("sensors"));
	for (const FUwhSensorDef& Def : UwhPlaySensors())
	{
		const FString Path = Def.Path;
		UwhPlayWriteSensor(Writer, Path, Def, 0, Def.Scope, FString(Def.Note));

		// Every me.* sensor exists twice more, with a position as the first argument. They are
		// generated here rather than listed in the table so the three can never disagree - which is
		// the whole point of the converter reading this file instead of the prose.
		if (Path.StartsWith(TEXT("me."), ESearchCase::CaseSensitive))
		{
			const FString Tail = Path.RightChop(3);
			UwhPlayWriteSensor(Writer, FString::Printf(TEXT("player.%s"), *Tail), Def, 1, EUwhSensorScope::Any,
				FString::Printf(TEXT("player(POS).%s: the same as me.%s for one of OUR positions."), *Tail, *Tail));
			UwhPlayWriteSensor(Writer, FString::Printf(TEXT("opponent.%s"), *Tail), Def, 1, EUwhSensorScope::Any,
				FString::Printf(TEXT("opponent(POS).%s: the same as me.%s for one of THEIR positions."), *Tail, *Tail));
		}
	}
	Writer->WriteArrayEnd();

	// ---- landmarks, positions, formations --------------------------------------------
	Writer->WriteArrayStart(TEXT("landmarks"));
	for (const FString& Landmark : UwhPlayLandmarks()) { Writer->WriteValue(Landmark); }
	Writer->WriteArrayEnd();

	Writer->WriteArrayStart(TEXT("positions"));
	for (const FString& Position : UwhPlayPositionNames()) { Writer->WriteValue(Position); }
	Writer->WriteArrayEnd();

	Writer->WriteArrayStart(TEXT("formations"));
	for (const EUwhFormation Formation : UwhPlayFormationList)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), FString(UwhFormationName(Formation)));
		// The dealing order, straight off the AI's table: the converter needs it to know which six
		// position names a formation actually fields.
		Writer->WriteArrayStart(TEXT("order"));
		const int32 Fielded = UwhPlayFormationCount(Formation);
		for (int32 Index = 0; Index < Fielded; ++Index)
		{
			Writer->WriteValue(FString(UwhPositionName(UwhPlayFormationPosition(Formation, Index))));
		}
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}
	Writer->WriteArrayEnd();

	// ---- the four ways of writing a point ---------------------------------------------
	Writer->WriteArrayStart(TEXT("point_forms"));
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("form"), FString(TEXT("pitch")));
		Writer->WriteValue(TEXT("example"), FString(TEXT("{\"u\": 0.62, \"v\": 0.94}")));
		Writer->WriteValue(TEXT("note"), FString(TEXT("u 0 = our goal line, 1 = the goal we attack; v 0 = the attacker's LEFT wall, 1 = the RIGHT wall.")));
		Writer->WriteObjectEnd();

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("form"), FString(TEXT("landmark")));
		Writer->WriteValue(TEXT("example"), FString(TEXT("\"their_goal\"")));
		Writer->WriteValue(TEXT("note"), FString(TEXT("One of the landmark words. The wall landmarks are taken level with the puck.")));
		Writer->WriteObjectEnd();

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("form"), FString(TEXT("relative")));
		Writer->WriteValue(TEXT("example"), FString(TEXT("{\"from\": \"puck\", \"ahead\": 250, \"side\": -300}")));
		Writer->WriteValue(TEXT("note"), FString(TEXT("Centimetres along the attack direction (ahead / behind) and the attacker's right (side, + = right). \"from\" is a landmark or a position.")));
		Writer->WriteObjectEnd();

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("form"), FString(TEXT("named")));
		Writer->WriteValue(TEXT("example"), FString(TEXT("\"wallLane\"")));
		Writer->WriteValue(TEXT("note"), FString(TEXT("A key of the play's \"points\" table; one level of indirection only.")));
		Writer->WriteObjectEnd();
	}
	Writer->WriteArrayEnd();

	// ---- the frame itself ---------------------------------------------------------------
	{
		const FUwhPlayFrame White = FUwhPlayFrame::For(EUwhTeam::White, UwhPlayDefaultCourt);
		Writer->WriteObjectStart(TEXT("frame"));
		Writer->WriteValue(TEXT("note"), FString(TEXT("World = OwnGoalLine + A * u * length + R * (v - 0.5) * width, with A the unit attack direction and R = Up x A the attacker's right.")));
		Writer->WriteValue(TEXT("length_cm"), White.Length);
		Writer->WriteValue(TEXT("width_cm"), White.Width);
		Writer->WriteValue(TEXT("floor_z"), White.FloorZ);
		Writer->WriteObjectStart(TEXT("court"));
		Writer->WriteValue(TEXT("x_min"), UwhPlayDefaultCourt.Min.X);
		Writer->WriteValue(TEXT("x_max"), UwhPlayDefaultCourt.Max.X);
		Writer->WriteValue(TEXT("y_min"), UwhPlayDefaultCourt.Min.Y);
		Writer->WriteValue(TEXT("y_max"), UwhPlayDefaultCourt.Max.Y);
		Writer->WriteObjectEnd();
		Writer->WriteValue(TEXT("white"), FString(TEXT("defends X 1250 (u 0), attacks X 3750 (u 1); A = +X, R = +Y")));
		Writer->WriteValue(TEXT("black"), FString(TEXT("defends X 3750 (u 0), attacks X 1250 (u 1); A = -X, R = -Y")));
		Writer->WriteObjectEnd();
	}

	// ---- the setup vocabulary -------------------------------------------------------------
	{
		Writer->WriteObjectStart(TEXT("setup"));
		Writer->WriteValue(TEXT("opponents"), FString(TEXT("default | static | passive | scripted")));
		Writer->WriteValue(TEXT("breath"), FString(TEXT("real | generous | off")));
		Writer->WriteValue(TEXT("opponent_start"), FString(TEXT("mirror_surface | advantage_line | advantage_taker")));
		Writer->WriteValue(TEXT("keys"), FString(TEXT("kickoff, puck, carrier, players, roster, opponents, opponent_players, opponent_carrier, opponent_count, opponent_skills, opponent_start, breath, referees, seed, seconds")));
		Writer->WriteValue(TEXT("player_keys"), FString(TEXT("at (or u/v inline), down, breath, script")));
		Writer->WriteObjectEnd();
	}

	Writer->WriteObjectEnd();
	Writer->Close();
	return Out;
}

// ---------------------------------------------------------------------------
// Run spec
// ---------------------------------------------------------------------------

namespace
{
	/** "White" / "Black" as a run spec spells them. NOT UwhTeamName(), which shouts ("WHITE") for the
	    HUD; docs/sim_harness.md's "formations" / "bots[].team" / "plays" keys use the title case. */
	const TCHAR* UwhTeamWordForSpec(EUwhTeam Team)
	{
		return (Team == EUwhTeam::White) ? TEXT("White") : TEXT("Black");
	}

	/** The wall Y the game mode gives bot `Index` of `Count` on one wall (ASnorkelerGameMode::BotWallY).
	    One bot on a side keeps the shipped single-bot spot exactly. Kept for reference; a play's
	    line-up uses UwhPlayKickoffWallY below. */
	double UwhPlayWallY(int32 Index, int32 Count)
	{
		if (Count <= 1) { return UwhPlayPoolWidthY * 0.5 + 125.0; }
		return UwhPlayPoolWidthY * (static_cast<double>(Index) + 1.0) / (static_cast<double>(Count) + 1.0);
	}

	/**
	 * Where a position lines up on its own wall for a kick-off, as a v across the pool (0 = the
	 * attacker's left wall, 1 = right). The striker (CF, or C when there is no CF) is on the centre
	 * line, the forwards either side of him and the backs outside them, which is how the SECONN guide
	 * and the wiki's strike diagrams draw it. The game mode's own spread (an even (i+1)/(N+1) ladder)
	 * put the CF five metres off the centre line in the first headless run, so the other side's
	 * nearest bot won every strike.
	 */
	double UwhPlayKickoffV(EUwhPosition Position)
	{
		switch (Position)
		{
		case EUwhPosition::CF: return 0.5;
		case EUwhPosition::C:  return 0.433;
		case EUwhPosition::FB: return 0.367;
		case EUwhPosition::CB: return 0.567;
		case EUwhPosition::LF: return 0.3;
		case EUwhPosition::RF: return 0.7;
		case EUwhPosition::LW: return 0.2;
		case EUwhPosition::RW: return 0.8;
		case EUwhPosition::LB: return 0.1;
		case EUwhPosition::RB: return 0.9;
		default:               return 0.5;
		}
	}

	/** Wall Y for a position, through that TEAM's frame so left / right stay the attacker's. */
	double UwhPlayKickoffWallY(EUwhPosition Position, const FUwhPlayFrame& Frame)
	{
		return Frame.ToWorld(0.0, UwhPlayKickoffV(Position), Frame.FloorZ).Y;
	}

	/**
	 * The coach-mode skill profile every bot in a play gets. The match defaults keep the flick at
	 * 122 cm (4 ft), which is honest for a game but too short for the passes coaches actually draw
	 * (the CNN glossary puts a strong flick at ~12 ft): the first headless wall swing died 1.2 m
	 * out of a 4.6 m pass. Coach mode teaches, so it uses a 3 m flick and a 1.5 m bump, and no
	 * reaction delay so the picture is deterministic. The swim speed is pinned too, at the 150 cm/s
	 * cruise (x1.6 sprint) the plays, their deadlines and tests/coach_eval were written for: the match
	 * default was cut to 105 after device playtesting, which silently pushed every coach timing
	 * out of reach (a kick-off striker needed 5.3 s to the spot against a 4-5 s expectation, and
	 * the wall swing's finisher ran out of phase time short of the goal). Coach timing must not
	 * follow match tuning. Everything else stays the FSnorkelerSkills default, equal for both sides.
	 */
	void UwhPlayApplyDemoSkills(const TSharedPtr<FJsonObject>& Skills)
	{
		Skills->SetNumberField(TEXT("SwimSpeed"), 150.0);
		Skills->SetNumberField(TEXT("SprintMultiplier"), 1.6);
		Skills->SetNumberField(TEXT("FlickDistance"), 300.0);
		Skills->SetNumberField(TEXT("BumpDistance"), 150.0);
		// Not 0: FSnorkelerSkills treats a zero (or inverted) reaction range as "unset" and the AI
		// falls back to its 0.15..0.7 s default. 10 ms is one frame.
		Skills->SetNumberField(TEXT("ReactionMin"), 0.01);
		Skills->SetNumberField(TEXT("ReactionMax"), 0.01);
	}

	/**
	 * The roster of one side in FORMATION ORDER, which is the order the AI deals positions in off a
	 * name-sorted team roster. `Wanted` (a short side) and `Named` (positions the play places) are
	 * both honoured: named positions come first so a short side keeps the people the play talks
	 * about, then the formation order fills the rest.
	 */
	TArray<EUwhPosition> UwhPlayBuildRoster(EUwhFormation Formation, const TArray<FString>& Wanted,
		const TArray<FString>& Named, int32 Count)
	{
		const int32 Fielded = UwhPlayFormationCount(Formation);
		TArray<EUwhPosition> Roster;

		if (Wanted.Num() > 0)
		{
			// An explicit roster: keep only what it names, but in formation order.
			for (int32 Index = 0; Index < Fielded; ++Index)
			{
				const EUwhPosition Slot = UwhPlayFormationPosition(Formation, Index);
				for (const FString& Name : Wanted)
				{
					EUwhPosition Position = EUwhPosition::LF;
					if (UwhPositionFromName(Name, Position) && Position == Slot) { Roster.AddUnique(Position); }
				}
			}
			// Anything the roster names that this formation does not field still gets a bot.
			for (const FString& Name : Wanted)
			{
				EUwhPosition Position = EUwhPosition::LF;
				if (UwhPositionFromName(Name, Position)) { Roster.AddUnique(Position); }
			}
		}
		else
		{
			const int32 Take = (Count >= 0) ? FMath::Clamp(Count, 0, Fielded) : Fielded;
			if (Take < Fielded)
			{
				// A short side that named positions keeps those first (formation order within them).
				for (int32 Index = 0; Index < Fielded && Roster.Num() < Take; ++Index)
				{
					const EUwhPosition Slot = UwhPlayFormationPosition(Formation, Index);
					for (const FString& Name : Named)
					{
						EUwhPosition Position = EUwhPosition::LF;
						if (UwhPositionFromName(Name, Position) && Position == Slot) { Roster.AddUnique(Position); }
					}
				}
			}
			for (int32 Index = 0; Index < Fielded && Roster.Num() < Take; ++Index)
			{
				Roster.AddUnique(UwhPlayFormationPosition(Formation, Index));
			}
		}

		if (Count >= 0 && Roster.Num() > Count) { Roster.SetNum(FMath::Max(0, Count)); }
		return Roster;
	}

	/** The skill name that makes the AI deal `Index` the position we want: the roster is sorted by
	    name, so a letter prefix in formation order is all it takes ("A-LF", "B-CF", ...). */
	FString UwhPlayBotName(TCHAR FirstLetter, int32 Index, EUwhPosition Position)
	{
		const TCHAR Letter = static_cast<TCHAR>(FirstLetter + FMath::Clamp(Index, 0, 11));
		return FString::Printf(TEXT("%c-%s"), Letter, UwhPositionName(Position));
	}

	TSharedPtr<FJsonObject> UwhPlayParseObject(const FString& Json)
	{
		if (Json.IsEmpty()) { return nullptr; }
		TSharedPtr<FJsonObject> Object;
		const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(Json);
		if (FJsonSerializer::Deserialize(Reader, Object) && Object.IsValid()) { return Object; }
		return nullptr;
	}

	/** One entry of the run spec's "place" list. */
	TSharedPtr<FJsonObject> UwhPlayMakePlaceEntry(int32 BotIndex, const FUwhPlayerSetup& Entry,
		const FVector* World, double Yaw)
	{
		TSharedPtr<FJsonObject> Place = MakeShared<FJsonObject>();
		Place->SetNumberField(TEXT("bot"), BotIndex);
		if (World)
		{
			Place->SetNumberField(TEXT("x"), World->X);
			Place->SetNumberField(TEXT("y"), World->Y);
			// The harness would pick these two itself from "down"; they are written out so the spec
			// reads the same whether it was built here or by hand.
			Place->SetNumberField(TEXT("z"), Entry.bDown ? UwhPlayBottomZ : UwhPlaySurfaceZ);
			Place->SetNumberField(TEXT("yaw"), Yaw);
		}
		Place->SetBoolField(TEXT("down"), Entry.bDown);
		if (Entry.Breath >= 0.f) { Place->SetNumberField(TEXT("breath"), static_cast<double>(Entry.Breath)); }
		return Place;
	}
}

TSharedPtr<FJsonObject> FUwhPlayLoader::BuildRunSpec(const FUwhPlay& Play, EUwhTeam OurTeam, const FBox& Court,
	const FUwhPlay* OpponentPlay, const FString& RunName)
{
	const EUwhTeam TheirTeam = UwhOtherTeam(OurTeam);
	// Every point in a play - our players AND theirs - is written in OUR frame (docs/coach_mode.md
	// "The frame"): the coach draws one whiteboard, so "their last back at u 0.78" is deep in the
	// end we attack. Only the yaw of an opposing bot uses their attack direction.
	const FUwhPlayFrame OurFrame = FUwhPlayFrame::For(OurTeam, Court);
	// Their frame is used for ONE thing: which end of their wall each of their positions lines up
	// on at a kick-off (their left forward on their left).
	const FUwhPlayFrame TheirWallFrame = FUwhPlayFrame::For(TheirTeam, Court);
	const FUwhPlaySetup& Setup = Play.Setup;

	const EUwhFormation OurFormation = Play.bHasFormation ? Play.Formation : EUwhFormation::F_3_3;
	const EUwhFormation TheirFormation = (OpponentPlay && OpponentPlay->bHasFormation)
		? OpponentPlay->Formation : EUwhFormation::F_3_3;

	// ---- rosters ---------------------------------------------------------------------
	TArray<FString> OurNamed;
	Setup.Players.GetKeys(OurNamed);
	const TArray<EUwhPosition> OurRoster = UwhPlayBuildRoster(OurFormation, Setup.Roster, OurNamed, -1);

	TArray<FString> TheirNamed;
	Setup.OpponentPlayers.GetKeys(TheirNamed);
	TheirNamed.Remove(TEXT("*"));
	TArray<FString> TheirWanted;
	if (OpponentPlay) { TheirWanted = OpponentPlay->Setup.Roster; }
	const TArray<EUwhPosition> TheirRoster = UwhPlayBuildRoster(TheirFormation, TheirWanted, TheirNamed, Setup.OpponentCount);

	// ---- the spec ---------------------------------------------------------------------
	TSharedPtr<FJsonObject> Spec = MakeShared<FJsonObject>();
	Spec->SetStringField(TEXT("name"), RunName.IsEmpty() ? Play.Name : RunName);
	Spec->SetStringField(TEXT("court"), (Court.GetSize().X <= 2300.0) ? TEXT("club") : TEXT("standard"));
	Spec->SetNumberField(TEXT("seed"), Setup.Seed);
	Spec->SetNumberField(TEXT("seconds"), static_cast<double>(Setup.Seconds));
	Spec->SetNumberField(TEXT("referees"), Setup.Referees);
	// The human is always parked: a play is bots only until the M2 "coach as a player" work.
	Spec->SetStringField(TEXT("human"), TEXT("spectator"));

	{
		TSharedPtr<FJsonObject> Formations = MakeShared<FJsonObject>();
		Formations->SetStringField(UwhTeamWordForSpec(OurTeam), UwhFormationName(OurFormation));
		Formations->SetStringField(UwhTeamWordForSpec(TheirTeam), UwhFormationName(TheirFormation));
		Spec->SetObjectField(TEXT("formations"), Formations);
	}

	// Bots: ours first (so bot index 0..n-1 is our roster order), then theirs.
	{
		TArray<TSharedPtr<FJsonValue>> Bots;
		for (int32 Index = 0; Index < OurRoster.Num(); ++Index)
		{
			TSharedPtr<FJsonObject> Bot = MakeShared<FJsonObject>();
			Bot->SetStringField(TEXT("team"), UwhTeamWordForSpec(OurTeam));
			Bot->SetNumberField(TEXT("y"), UwhPlayKickoffWallY(OurRoster[Index], OurFrame));
			// The AI deals positions by roster INDEX, which only matches this list when the roster is a
			// prefix of the formation order; naming the position lets SetupScenario pin it instead.
			Bot->SetStringField(TEXT("position"), UwhPositionName(OurRoster[Index]));
			TSharedPtr<FJsonObject> Skills = MakeShared<FJsonObject>();
			Skills->SetStringField(TEXT("Name"), UwhPlayBotName(TEXT('A'), Index, OurRoster[Index]));
			UwhPlayApplyDemoSkills(Skills);
			Bot->SetObjectField(TEXT("skills"), Skills);
			Bots.Add(MakeShared<FJsonValueObject>(Bot));
		}
		for (int32 Index = 0; Index < TheirRoster.Num(); ++Index)
		{
			TSharedPtr<FJsonObject> Bot = MakeShared<FJsonObject>();
			Bot->SetStringField(TEXT("team"), UwhTeamWordForSpec(TheirTeam));
			Bot->SetNumberField(TEXT("y"), UwhPlayKickoffWallY(TheirRoster[Index], TheirWallFrame));
			Bot->SetStringField(TEXT("position"), UwhPositionName(TheirRoster[Index]));
			TSharedPtr<FJsonObject> Skills = MakeShared<FJsonObject>();
			Skills->SetStringField(TEXT("Name"), UwhPlayBotName(TEXT('N'), Index, TheirRoster[Index]));
			UwhPlayApplyDemoSkills(Skills);
			// setup.opponent_skills: "*" first, then this position's own values on top.
			for (const FString& Key : { FString(TEXT("*")), FString(UwhPositionName(TheirRoster[Index])) })
			{
				if (const TMap<FString, double>* Values = Setup.OpponentSkills.Find(Key))
				{
					for (const TPair<FString, double>& Field : *Values) { Skills->SetNumberField(Field.Key, Field.Value); }
				}
			}
			Bot->SetObjectField(TEXT("skills"), Skills);
			Bots.Add(MakeShared<FJsonValueObject>(Bot));
		}
		Spec->SetArrayField(TEXT("bots"), Bots);
	}

	// Modes the harness and the subsystem read back off the spec.
	Spec->SetStringField(TEXT("breath"), UwhPlayBreathModeName(Setup.Breath));
	Spec->SetStringField(TEXT("opponents"), UwhPlayOpponentModeName(Setup.Opponents));
	if (!Setup.OpponentStart.IsEmpty()) { Spec->SetStringField(TEXT("opponent_start"), Setup.OpponentStart); }

	// The plays themselves, so SetupScenario can hand them to the subsystem after the bots exist.
	{
		TSharedPtr<FJsonObject> Plays = MakeShared<FJsonObject>();
		bool bAny = false;
		if (const TSharedPtr<FJsonObject> Ours = UwhPlayParseObject(Play.SourceJson))
		{
			Plays->SetObjectField(UwhTeamWordForSpec(OurTeam), Ours);
			bAny = true;
		}
		else if (!Play.SourceJson.IsEmpty())
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Playbook] BuildRunSpec: play '%s' has unparseable SourceJson; \"plays\" left out"), *Play.Name);
		}
		if (OpponentPlay)
		{
			if (const TSharedPtr<FJsonObject> Theirs = UwhPlayParseObject(OpponentPlay->SourceJson))
			{
				Plays->SetObjectField(UwhTeamWordForSpec(TheirTeam), Theirs);
				bAny = true;
			}
		}
		if (bAny) { Spec->SetObjectField(TEXT("plays"), Plays); }
	}

	// A kick-off restages itself from the walls: the line-up above is the whole spec.
	if (Setup.bKickoff) { return Spec; }

	// ---- resolve the starting picture ----------------------------------------------------
	// Order matters: the puck first (a relative player point may hang off it), then every absolute
	// player point, then the relative ones, which can now find whoever they refer to.
	FUwhPlayResolveContext Ctx;
	if (Setup.bHasPuck)
	{
		FVector PuckWorld = FVector::ZeroVector;
		FString Error;
		if (UwhResolvePlayPoint(Setup.Puck, OurFrame, Ctx, Play.Points, PuckWorld, &Error))
		{
			Ctx.PuckLoc = PuckWorld;
			Ctx.PuckRest = PuckWorld;
			Ctx.bHasPuck = true;
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Playbook] BuildRunSpec: setup.puck - %s"), *Error);
		}
	}

	struct FUwhPlayPlacement
	{
		int32 BotIndex = 0;
		FString PositionName;
		const FUwhPlayerSetup* Entry = nullptr;
		bool bOurs = true;
		bool bResolved = false;
		FVector World = FVector::ZeroVector;
	};
	TArray<FUwhPlayPlacement> Placements;

	for (int32 Index = 0; Index < OurRoster.Num(); ++Index)
	{
		const FString PositionName = UwhPositionName(OurRoster[Index]);
		const FUwhPlayerSetup* Entry = Setup.Players.Find(PositionName);
		if (!Entry && Setup.bHasDefault) { Entry = &Setup.Default; }
		if (!Entry) { continue; }
		FUwhPlayPlacement Placement;
		Placement.BotIndex = Index;
		Placement.PositionName = PositionName;
		Placement.Entry = Entry;
		Placement.bOurs = true;
		Placements.Add(Placement);
	}
	for (int32 Index = 0; Index < TheirRoster.Num(); ++Index)
	{
		const FString PositionName = UwhPositionName(TheirRoster[Index]);
		const FUwhPlayerSetup* Entry = Setup.OpponentPlayers.Find(PositionName);
		if (!Entry) { Entry = Setup.OpponentPlayers.Find(TEXT("*")); }
		if (!Entry) { continue; }
		FUwhPlayPlacement Placement;
		Placement.BotIndex = OurRoster.Num() + Index;
		Placement.PositionName = PositionName;
		Placement.Entry = Entry;
		Placement.bOurs = false;
		Placements.Add(Placement);
	}

	// Pass 1: everything that does not depend on another swimmer.
	for (FUwhPlayPlacement& Placement : Placements)
	{
		if (!Placement.Entry->bHasAt || Placement.Entry->At.Kind == EUwhPlayPointKind::Relative) { continue; }
		const FUwhPlayFrame& Frame = OurFrame;   // one whiteboard: theirs are drawn in OUR frame too
		FString Error;
		if (UwhResolvePlayPoint(Placement.Entry->At, Frame, Ctx, Play.Points, Placement.World, &Error))
		{
			Placement.bResolved = true;
			// Opponents go into Theirs, so a relative point of ours can say {"from": "RB"} and mean
			// the man it is marking when only they field one.
			if (Placement.bOurs) { Ctx.Ours.Add(Placement.PositionName, Placement.World); }
			else                 { Ctx.Theirs.Add(Placement.PositionName, Placement.World); }
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Playbook] BuildRunSpec: %s - %s"), *Placement.PositionName, *Error);
		}
	}
	// Pass 2: the relative ones.
	for (FUwhPlayPlacement& Placement : Placements)
	{
		if (!Placement.Entry->bHasAt || Placement.Entry->At.Kind != EUwhPlayPointKind::Relative) { continue; }
		const FUwhPlayFrame& Frame = OurFrame;   // one whiteboard: theirs are drawn in OUR frame too
		FString Error;
		if (UwhResolvePlayPoint(Placement.Entry->At, Frame, Ctx, Play.Points, Placement.World, &Error))
		{
			Placement.bResolved = true;
			if (Placement.bOurs) { Ctx.Ours.Add(Placement.PositionName, Placement.World); }
			else                 { Ctx.Theirs.Add(Placement.PositionName, Placement.World); }
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Playbook] BuildRunSpec: %s - %s"), *Placement.PositionName, *Error);
		}
	}

	// ---- place, puck, carrier --------------------------------------------------------------
	{
		// Yaw is the attack direction: White attacks +X (yaw 0), Black -X (yaw 180).
		const double OurYaw = (OurTeam == EUwhTeam::White) ? 0.0 : 180.0;
		const double TheirYaw = (OurTeam == EUwhTeam::White) ? 180.0 : 0.0;

		TArray<TSharedPtr<FJsonValue>> Place;
		for (const FUwhPlayPlacement& Placement : Placements)
		{
			const TSharedPtr<FJsonObject> Entry = UwhPlayMakePlaceEntry(Placement.BotIndex, *Placement.Entry,
				Placement.bResolved ? &Placement.World : nullptr, Placement.bOurs ? OurYaw : TheirYaw);
			Place.Add(MakeShared<FJsonValueObject>(Entry));
		}
		if (Place.Num() > 0) { Spec->SetArrayField(TEXT("place"), Place); }
	}

	if (Ctx.bHasPuck)
	{
		TArray<TSharedPtr<FJsonValue>> PuckXY;
		PuckXY.Add(MakeShared<FJsonValueNumber>(Ctx.PuckLoc.X));
		PuckXY.Add(MakeShared<FJsonValueNumber>(Ctx.PuckLoc.Y));
		Spec->SetArrayField(TEXT("puck"), PuckXY);
	}

	// The carrier is a bot index into "bots". Ours wins if a play somehow names both; Validate
	// already rejects that, so this is only belt and braces.
	int32 CarrierBot = INDEX_NONE;
	if (!Setup.Carrier.IsEmpty())
	{
		EUwhPosition Position = EUwhPosition::LF;
		if (UwhPositionFromName(Setup.Carrier, Position))
		{
			const int32 Found = OurRoster.IndexOfByKey(Position);
			if (Found != INDEX_NONE) { CarrierBot = Found; }
		}
	}
	if (CarrierBot == INDEX_NONE && !Setup.OpponentCarrier.IsEmpty())
	{
		EUwhPosition Position = EUwhPosition::LF;
		if (UwhPositionFromName(Setup.OpponentCarrier, Position))
		{
			const int32 Found = TheirRoster.IndexOfByKey(Position);
			if (Found != INDEX_NONE) { CarrierBot = OurRoster.Num() + Found; }
		}
	}
	if (CarrierBot != INDEX_NONE) { Spec->SetNumberField(TEXT("carrier"), CarrierBot); }

	return Spec;
}
