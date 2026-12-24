// Underwater Hockey - unit test for the coach-play condition language (Source/PoolSnorkeler/UwhPlayExpr.*).
//
// Plain C++17, no engine, no test framework: tests/cpp/run.sh compiles this together with
// UwhPlayExpr.cpp and runs it. The point of the exercise is that the parser and the evaluator can
// be iterated on in a second instead of a full Unreal build, so keep it dependency-free.
//
// The last section parses every `when` / `until` / `after` string in tests/coach_eval/scenarios.json
// (extracted into scenario_conditions.inc by run.sh), which is the real contract: whatever the
// catalogue - and therefore the converter - writes has to go through this parser.

#include "UwhPlayExpr.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using namespace UwhExpr;

// ---------------------------------------------------------------------------
// Tiny harness
// ---------------------------------------------------------------------------

static int GChecks = 0;
static int GFailures = 0;

static void Check(bool bOk, const std::string& What)
{
	++GChecks;
	if (!bOk)
	{
		++GFailures;
		std::printf("  FAIL  %s\n", What.c_str());
	}
}

static void CheckEqual(const std::string& Got, const std::string& Want, const std::string& What)
{
	++GChecks;
	if (Got != Want)
	{
		++GFailures;
		std::printf("  FAIL  %s: got \"%s\", want \"%s\"\n", What.c_str(), Got.c_str(), Want.c_str());
	}
}

static std::string Join(const std::vector<std::string>& In)
{
	std::string Out;
	for (size_t i = 0; i < In.size(); ++i)
	{
		if (i) { Out += "|"; }
		Out += In[i];
	}
	return Out;
}

// ---------------------------------------------------------------------------
// A fake ISensors: a table of canonical paths to values, plus the class rules the "is" operator
// needs. Calls record their arguments so the argument-passing contract can be asserted.
// ---------------------------------------------------------------------------

class FakeSensors : public ISensors
{
public:
	/** path -> value for zero-argument reads. */
	std::map<std::string, Value> Values;
	/** path + "(" + raw args joined by "," + ")" -> value, for calls. */
	std::map<std::string, Value> Calls;
	/** Every (path, joined args) asked for, in order. */
	std::vector<std::string> Seen;

	static std::string Key(const std::string& Path, const std::vector<Arg>& Args)
	{
		if (Args.empty()) { return Path; }
		std::string K = Path + "(";
		for (size_t i = 0; i < Args.size(); ++i)
		{
			if (i) { K += ","; }
			if (Args[i].bIsNumber)
			{
				char Buf[32];
				std::snprintf(Buf, sizeof(Buf), "%g", Args[i].Number);
				K += Buf;
			}
			else
			{
				K += Args[i].Ref;
			}
		}
		K += ")";
		return K;
	}

	virtual Value Get(const std::string& Path, const std::vector<Arg>& Args) override
	{
		const std::string K = Key(Path, Args);
		Seen.push_back(K);
		if (Args.empty())
		{
			auto It = Values.find(Path);
			if (It != Values.end()) { return It->second; }
		}
		auto It = Calls.find(K);
		if (It != Calls.end()) { return It->second; }
		return Value::MakeError("unknown sensor \"" + Path + "\"");
	}

	/** "me" / "teammate" / "opponent" / "none" over a carrier string: the runtime will answer this
	    from the roster; here a carrier of "" is nobody, "me" is me, and a position name belongs to
	    whichever side the test put it on. */
	virtual bool IsA(const Value& InValue, const std::string& Cls) override
	{
		const std::string S = (InValue.K == Value::Kind::String) ? InValue.S : std::string();
		if (Cls == "none")     { return S.empty(); }
		if (Cls == "me")       { return S == "me"; }
		if (Cls == "teammate") { return S == "RW" || S == "LW" || S == "CF"; }
		if (Cls == "opponent") { return S == "THEM"; }
		return false;
	}
};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static bool ParseOk(const std::string& Source, Expr& Out)
{
	std::string Error;
	size_t Pos = 0;
	const bool bOk = Expr::Parse(Source, Out, Error, Pos);
	if (!bOk)
	{
		std::printf("  FAIL  \"%s\" should parse but did not: %s (at %zu)\n", Source.c_str(), Error.c_str(), Pos);
		++GFailures;
	}
	++GChecks;
	return bOk;
}

/** Evaluate and expect a bool. */
static void CheckBool(FakeSensors& Sensors, const std::string& Source, bool bWant)
{
	Expr E;
	if (!ParseOk(Source, E)) { return; }
	const Value V = E.Eval(Sensors);
	++GChecks;
	if (V.IsError())
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": unexpected error \"%s\"\n", Source.c_str(), V.S.c_str());
		return;
	}
	if (V.Truthy() != bWant)
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": got %s, want %s\n", Source.c_str(), V.Truthy() ? "true" : "false", bWant ? "true" : "false");
	}
}

static void CheckNumber(FakeSensors& Sensors, const std::string& Source, double Want)
{
	Expr E;
	if (!ParseOk(Source, E)) { return; }
	const Value V = E.Eval(Sensors);
	double Got = 0.0;
	++GChecks;
	if (!V.AsNumber(Got) || std::fabs(Got - Want) > 1e-9)
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": got %g (kind %d), want %g\n", Source.c_str(), Got, static_cast<int>(V.K), Want);
	}
}

static void CheckEvalError(FakeSensors& Sensors, const std::string& Source)
{
	Expr E;
	if (!ParseOk(Source, E)) { return; }
	const Value V = E.Eval(Sensors);
	++GChecks;
	if (!V.IsError())
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": expected a runtime error, got kind %d\n", Source.c_str(), static_cast<int>(V.K));
	}
}

/** A source that must NOT parse; ErrorPos is checked when WantPos >= 0. */
static void CheckParseFails(const std::string& Source, long WantPos = -1)
{
	Expr E;
	std::string Error;
	size_t Pos = 0;
	const bool bOk = Expr::Parse(Source, E, Error, Pos);
	++GChecks;
	if (bOk)
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": expected a syntax error, but it parsed\n", Source.c_str());
		return;
	}
	if (Error.empty())
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": failed with an empty message\n", Source.c_str());
	}
	if (WantPos >= 0 && Pos != static_cast<size_t>(WantPos))
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": error at %zu, expected %ld (\"%s\")\n", Source.c_str(), Pos, WantPos, Error.c_str());
	}
	// A failed parse must leave the expression unusable rather than half-built.
	++GChecks;
	if (E.IsValid())
	{
		++GFailures;
		std::printf("  FAIL  \"%s\": failed parse left IsValid() true\n", Source.c_str());
	}
}

// ---------------------------------------------------------------------------
// The tests
// ---------------------------------------------------------------------------

static FakeSensors MakeWorld()
{
	FakeSensors S;
	// Scalars.
	S.Values["threat"] = Value::MakeNumber(180.0);
	S.Values["t_in_phase"] = Value::MakeNumber(3.5);
	S.Values["t_in_play"] = Value::MakeNumber(12.0);
	S.Values["teammates_down"] = Value::MakeNumber(4.0);
	S.Values["manual"] = Value::MakeBool(false);
	S.Values["phase"] = Value::MakeString("swing");
	S.Values["puck.u"] = Value::MakeNumber(0.62);
	S.Values["puck.v"] = Value::MakeNumber(0.9);
	S.Values["puck.loose"] = Value::MakeBool(false);
	S.Values["puck.moving"] = Value::MakeBool(true);
	S.Values["puck.carrier"] = Value::MakeString("RW");
	S.Values["me.carrying"] = Value::MakeBool(true);
	S.Values["me.down"] = Value::MakeBool(true);
	S.Values["me.breath"] = Value::MakeNumber(0.55);
	S.Values["me.speed"] = Value::MakeNumber(0.0);
	S.Values["event.goal"] = Value::MakeBool(false);
	S.Values["event.pass_sent"] = Value::MakeBool(true);
	S.Values["nothing"] = Value::Null();
	S.Values["empty_text"] = Value::MakeString("");

	// Calls, keyed by path + raw arguments exactly as the parser hands them over.
	S.Calls["me.dist_to(their_goal)"] = Value::MakeNumber(410.0);
	S.Calls["me.at(swingSpot)"] = Value::MakeBool(false);
	S.Calls["me.stalled(2)"] = Value::MakeBool(true);
	S.Calls["me.stalled(2.5)"] = Value::MakeBool(false);
	S.Calls["player.carrying(LW)"] = Value::MakeBool(false);
	S.Calls["player.dist_to(RW,their_goal)"] = Value::MakeNumber(220.0);
	S.Calls["player.u(LF)"] = Value::MakeNumber(0.4);
	S.Calls["opponent.u(RB)"] = Value::MakeNumber(0.7);
	S.Calls["opponents_within(puck,250)"] = Value::MakeNumber(2.0);
	S.Calls["teammates_within(opponent(RF),200)"] = Value::MakeNumber(3.0);
	S.Calls["lane_clear(me,their_goal)"] = Value::MakeBool(true);
	S.Calls["event.pass_received(LW)"] = Value::MakeBool(true);
	S.Calls["event.pass_received"] = Value::MakeBool(false);   // the zero-argument form
	return S;
}

static void TestParseShapes()
{
	std::printf("parse shapes\n");
	Expr E;

	// Bare dotless name, dotted chain, calls with 0 / 1 / 2 arguments, and arguments in the middle
	// of a chain (player(RW).dist_to(their_goal) -> "player.dist_to" with both arguments in order).
	if (ParseOk("threat", E))                          { CheckEqual(Join(E.Paths()), "threat", "bare name path"); }
	if (ParseOk("puck.carrier", E))                    { CheckEqual(Join(E.Paths()), "puck.carrier", "dotted path"); }
	if (ParseOk("event.pass_received()", E))           { CheckEqual(Join(E.Paths()), "event.pass_received", "empty argument list"); }
	if (ParseOk("event.pass_received(LW)", E))
	{
		CheckEqual(Join(E.Paths()), "event.pass_received", "one-argument path");
		CheckEqual(Join(E.RefArgs()), "LW", "one-argument args");
	}
	if (ParseOk("player(RW).dist_to(their_goal) < 200", E))
	{
		CheckEqual(Join(E.Paths()), "player.dist_to", "chain with an argument in the middle");
		CheckEqual(Join(E.RefArgs()), "RW|their_goal", "chain arguments in order");
	}
	if (ParseOk("opponents_within(puck, 250) >= 2", E))
	{
		CheckEqual(Join(E.Paths()), "opponents_within", "two-argument call path");
		// The numeric argument is not a raw reference, so RefArgs only reports "puck".
		CheckEqual(Join(E.RefArgs()), "puck", "numeric arguments are not ref args");
	}
	// A ref inside an argument list is kept as raw text, parentheses and all.
	if (ParseOk("teammates_within(opponent(RF), 200) >= 2", E))
	{
		CheckEqual(Join(E.Paths()), "teammates_within", "nested ref does not add a path");
		CheckEqual(Join(E.RefArgs()), "opponent(RF)", "nested ref kept raw");
	}
	// Decimals.
	if (ParseOk("me.breath < 0.25", E)) { CheckEqual(Join(E.Paths()), "me.breath", "decimal comparison"); }
	if (ParseOk("me.stalled(2.5)", E))  { CheckEqual(Join(E.RefArgs()), "", "a numeric argument leaves RefArgs empty"); }

	// Literals: the bare right side of == / != and the class after is / is not.
	if (ParseOk("phase == swing", E))
	{
		CheckEqual(Join(E.Paths()), "phase", "the literal right side is not a sensor read");
		CheckEqual(Join(E.Literals()), "swing", "== literal");
	}
	if (ParseOk("puck.carrier is not none", E)) { CheckEqual(Join(E.Literals()), "none", "is-not class"); }
	if (ParseOk("puck.carrier is opponent", E)) { CheckEqual(Join(E.Literals()), "opponent", "is class"); }

	// Paths deduplicate in first-use order; Refs() does not, and carries the arity.
	if (ParseOk("puck.u > 0.5 and puck.v > 0.5 and puck.u < 0.9", E))
	{
		CheckEqual(Join(E.Paths()), "puck.u|puck.v", "paths deduplicate in first-use order");
		std::string Arities;
		for (const std::pair<std::string, size_t>& R : E.Refs())
		{
			Arities += R.first + "/" + std::to_string(R.second) + " ";
		}
		CheckEqual(Arities, "puck.u/0 puck.v/0 puck.u/0 ", "Refs reports every read with its arity");
	}
	if (ParseOk("player(RW).dist_to(their_goal) < 200", E))
	{
		Check(E.Refs().size() == 1 && E.Refs()[0].second == 2, "Refs arity counts every argument");
	}
	if (ParseOk("phase == swing", E)) { Check(E.Source() == "phase == swing", "Source() echoes the text"); }
}

static void TestOperatorsAndPrecedence()
{
	std::printf("operators and precedence\n");
	FakeSensors S = MakeWorld();

	// Comparisons.
	CheckBool(S, "threat < 200", true);
	CheckBool(S, "threat <= 180", true);
	CheckBool(S, "threat > 200", false);
	CheckBool(S, "threat >= 180", true);
	CheckBool(S, "teammates_down == 4", true);
	CheckBool(S, "teammates_down != 4", false);
	CheckBool(S, "opponents_within(puck, 250) >= 2", true);

	// Truthiness: bool as is, number != 0, string non-empty, null false.
	CheckBool(S, "me.carrying", true);
	CheckBool(S, "puck.loose", false);
	CheckBool(S, "threat", true);
	CheckBool(S, "me.speed", false);
	CheckBool(S, "phase", true);
	CheckBool(S, "empty_text", false);
	CheckBool(S, "nothing", false);

	// not / and / or, and their binding: not > and > or.
	CheckBool(S, "not puck.loose", true);
	CheckBool(S, "not me.carrying", false);
	CheckBool(S, "me.carrying and puck.moving", true);
	CheckBool(S, "me.carrying and puck.loose", false);
	CheckBool(S, "me.carrying or puck.loose", true);
	CheckBool(S, "puck.loose or event.goal", false);
	// "not A and B" is "(not A) and B": with A true that is false, where "not (A and B)" would be true.
	CheckBool(S, "not me.carrying and puck.moving", false);
	CheckBool(S, "not (me.carrying and puck.moving)", false);
	CheckBool(S, "not (me.carrying and puck.loose)", true);
	// "A or B and C" is "A or (B and C)".
	CheckBool(S, "puck.loose or me.carrying and puck.moving", true);
	CheckBool(S, "puck.loose or me.carrying and event.goal", false);
	// A comparison binds tighter than and / or: this is "(u > 0.5) and (v > 0.5)", not "u > (0.5 and v) > 0.5".
	CheckBool(S, "puck.u > 0.5 and puck.v > 0.5", true);
	CheckBool(S, "puck.u > 0.7 and puck.v > 0.5", false);
	// Parentheses override it.
	CheckBool(S, "(puck.loose or me.carrying) and puck.moving", true);
	CheckBool(S, "((threat < 200))", true);

	// is / is not, with the class names the runtime knows.
	CheckBool(S, "puck.carrier is teammate", true);
	CheckBool(S, "puck.carrier is opponent", false);
	CheckBool(S, "puck.carrier is not opponent", true);
	CheckBool(S, "puck.carrier is not none", true);
	// == with a bare name on the right of a String is a literal, not a sensor read.
	CheckBool(S, "phase == swing", true);
	CheckBool(S, "phase == drive", false);
	CheckBool(S, "phase != drive", true);
	CheckBool(S, "puck.carrier == RW", true);
	CheckBool(S, "puck.carrier == LW", false);
	// ... but when the left side is a number both sides are evaluated, so a bare name there is a
	// sensor read after all ("teammates_down == teammates_down").
	CheckBool(S, "teammates_down == teammates_down", true);

	// Numbers with decimals, and the numeric sum level.
	CheckNumber(S, "0.25", 0.25);
	CheckNumber(S, "puck.u", 0.62);
	CheckBool(S, "me.breath < 0.6", true);
	CheckBool(S, "player(LF).u < puck.u - 0.05", true);      // 0.4 < 0.57
	CheckBool(S, "player(LF).u > puck.u - 0.05", false);
	CheckBool(S, "opponent(RB).u > puck.u + 0.05", true);    // 0.7 > 0.67
	CheckBool(S, "threat < 0 - 100", false);
	CheckBool(S, "threat > -100", true);                     // unary minus

	// Refs on both sides of a comparison.
	CheckBool(S, "player(LF).u < opponent(RB).u", true);
	// Nested refs are handed to the sensor as raw text.
	CheckBool(S, "teammates_within(opponent(RF), 200) >= 2", true);
	// Calls with 0 / 1 arguments of the same path are different reads.
	CheckBool(S, "event.pass_received(LW)", true);
	CheckBool(S, "event.pass_received()", false);
	// Whitespace is irrelevant.
	CheckBool(S, "   threat   <   200   ", true);
	CheckBool(S, "player( RW ) . dist_to( their_goal ) < 300", true);
}

static void TestErrors()
{
	std::printf("errors\n");
	FakeSensors S = MakeWorld();

	// Runtime errors come back as Value::Kind::Error and never throw.
	CheckEvalError(S, "me.breth");                      // unknown sensor
	CheckEvalError(S, "me.breth < 0.5");
	CheckEvalError(S, "me.dist_to(nowhere) < 100");     // known path, unknown argument set
	CheckEvalError(S, "phase < 2");                     // a string compared numerically
	CheckEvalError(S, "nothing > 1");                   // null compared numerically
	CheckEvalError(S, "threat > phase");
	CheckEvalError(S, "phase - 1 > 0");
	// An error on a branch that short-circuiting never reaches is not an error.
	CheckBool(S, "me.carrying or me.breth", true);
	CheckBool(S, "puck.loose and me.breth", false);
	// ... but one on a branch that is reached propagates.
	CheckEvalError(S, "puck.loose or me.breth");
	CheckEvalError(S, "me.carrying and me.breth");
	// An unparsed expression evaluates to an error rather than crashing.
	{
		Expr Unparsed;
		const Value V = Unparsed.Eval(S);
		Check(V.IsError(), "an unparsed Expr evaluates to an error");
		Check(!Unparsed.IsValid(), "a default Expr is not valid");
	}

	// Syntax errors: message plus a sensible offset.
	CheckParseFails("", 0);
	CheckParseFails("   ", 0);
	CheckParseFails("threat <", 8);                 // nothing after the operator
	CheckParseFails("threat < and", 9);
	CheckParseFails("and threat", 0);               // a keyword where a term belongs
	CheckParseFails("(threat < 200", 13);           // unbalanced '('
	CheckParseFails("threat < 200)", 12);           // unbalanced ')'
	CheckParseFails("threat < 200 300", 13);        // trailing garbage
	CheckParseFails("threat < 200 puck.u", 13);
	CheckParseFails("opponents_within(puck 250)", 22);   // missing comma
	CheckParseFails("opponents_within(puck,", 22);
	CheckParseFails("puck.", 5);                    // dangling dot
	CheckParseFails("puck.carrier is", 15);         // no class name
	CheckParseFails("puck.carrier is not", 19);
	CheckParseFails("puck.carrier is and", 16);
	CheckParseFails("threat = 200", 7);             // '=' is not an operator
	CheckParseFails("!threat", 0);                  // '!' is not an operator
	CheckParseFails("threat # 2", 7);               // a character the grammar has no use for
	CheckParseFails("not", 3);
	CheckParseFails("()", 1);

	// Nesting depth and source length limits return clean parse errors.
	{
		// Exact depth boundaries (64 succeeds, 65 fails at the 65th nesting token).
		std::string OkNot;
		for (int i = 0; i < 64; ++i) { OkNot += "not "; }
		OkNot += "me.carrying";
		CheckBool(S, OkNot.c_str(), true);

		std::string DeepNot;
		for (int i = 0; i < 65; ++i) { DeepNot += "not "; }
		DeepNot += "puck.loose";
		CheckParseFails(DeepNot, 64 * 4);

		std::string OkParen(64, '(');
		OkParen += "me.carrying";
		OkParen.append(64, ')');
		CheckBool(S, OkParen.c_str(), true);

		std::string DeepParen(65, '(');
		DeepParen += "puck.loose";
		DeepParen.append(65, ')');
		CheckParseFails(DeepParen, 64);

		std::string OkMinus(64, '-');
		OkMinus += "1 == 1";
		CheckBool(S, OkMinus.c_str(), true);

		std::string DeepMinus(65, '-');
		DeepMinus += "1";
		CheckParseFails(DeepMinus, 64);

		std::string OkCall;
		for (int i = 0; i < 64; ++i) { OkCall += "f("; }
		OkCall += "1";
		OkCall.append(64, ')');
		Expr ParsedOkCall;
		std::string OkCallErr;
		size_t OkCallPos = 0;
		Check(Expr::Parse(OkCall, ParsedOkCall, OkCallErr, OkCallPos), "64-deep call parses");

		std::string DeepCall;
		for (int i = 0; i < 65; ++i) { DeepCall += "f("; }
		DeepCall += "1";
		DeepCall.append(65, ')');
		CheckParseFails(DeepCall, 64 * 2 + 1);

		// Source length boundaries (4096 bytes succeeds, 4097 bytes fails at 4096).
		std::string OkLen(4096 - 11, ' ');
		OkLen += "me.carrying";
		CheckBool(S, OkLen.c_str(), true);

		std::string TooLong(4097 - 10, ' ');
		TooLong += "puck.loose";
		CheckParseFails(TooLong, 4096);

		std::string HugeNot;
		HugeNot.reserve(400010);
		for (int i = 0; i < 100000; ++i) { HugeNot += "not "; }
		HugeNot += "puck.loose";
		CheckParseFails(HugeNot, 4096);
	}
}

static void TestParseRef()
{
	std::printf("ParseRef\n");
	std::string Path;
	std::vector<Arg> Args;

	Check(ParseRef("RW", Path, Args) && Path == "RW" && Args.empty(), "ParseRef: bare name");
	Check(ParseRef("their_goal", Path, Args) && Path == "their_goal" && Args.empty(), "ParseRef: landmark");
	Check(ParseRef("opponent(RF)", Path, Args) && Path == "opponent" && Args.size() == 1
		&& !Args[0].bIsNumber && Args[0].Ref == "RF", "ParseRef: one-argument call");
	Check(ParseRef("player(RW).dist_to(their_goal)", Path, Args) && Path == "player.dist_to"
		&& Args.size() == 2 && Args[0].Ref == "RW" && Args[1].Ref == "their_goal", "ParseRef: chain");
	Check(ParseRef("backs_within(puck, 150)", Path, Args) && Path == "backs_within" && Args.size() == 2
		&& Args[1].bIsNumber && Args[1].Number == 150.0, "ParseRef: numeric argument");
	Check(ParseRef("puck.rest", Path, Args) && Path == "puck.rest", "ParseRef: dotted");

	// Not refs.
	Check(!ParseRef("", Path, Args), "ParseRef: empty");
	Check(!ParseRef("1.5", Path, Args), "ParseRef: a number is not a ref");
	Check(!ParseRef("puck.u > 2", Path, Args), "ParseRef: trailing garbage");
	Check(!ParseRef("opponent(", Path, Args), "ParseRef: unbalanced");
	Check(!ParseRef("and", Path, Args), "ParseRef: a keyword is not a ref");
	Check(!ParseRef("puck.", Path, Args), "ParseRef: dangling dot");
	Check(ParseRef(std::string(4096, 'a'), Path, Args), "ParseRef: 4096-byte ref accepted");
	Check(!ParseRef(std::string(4097, 'a'), Path, Args), "ParseRef: 4097-byte ref rejected");
}

// ---------------------------------------------------------------------------
// The catalogue: every condition tests/coach_eval/scenarios.json actually writes.
// ---------------------------------------------------------------------------

struct ScenarioCond
{
	const char* Id;
	const char* Field;
	const char* Text;
};

static const ScenarioCond GScenarioConds[] =
{
#include "scenario_conditions.inc"
};

static void TestScenarioCatalogue()
{
	const size_t Count = sizeof(GScenarioConds) / sizeof(GScenarioConds[0]);
	std::printf("coach_eval catalogue (%zu conditions)\n", Count);
	Check(Count >= 100, "the catalogue extraction found the conditions");

	// Collect the vocabulary the catalogue needs, as a cross-check on UwhPlaySensors(): every path
	// printed here has to exist in the C++ table or the validator will reject a documented play.
	std::vector<std::string> Paths;
	std::vector<std::string> RefArguments;
	for (size_t i = 0; i < Count; ++i)
	{
		const ScenarioCond& C = GScenarioConds[i];
		Expr E;
		std::string Error;
		size_t Pos = 0;
		++GChecks;
		if (!Expr::Parse(C.Text, E, Error, Pos))
		{
			++GFailures;
			std::printf("  FAIL  %s.%s: \"%s\" -> %s (at %zu)\n", C.Id, C.Field, C.Text, Error.c_str(), Pos);
			continue;
		}
		for (const std::string& P : E.Paths())
		{
			bool bSeen = false;
			for (const std::string& Q : Paths) { if (Q == P) { bSeen = true; break; } }
			if (!bSeen) { Paths.push_back(P); }
		}
		for (const std::string& A : E.RefArgs())
		{
			bool bSeen = false;
			for (const std::string& Q : RefArguments) { if (Q == A) { bSeen = true; break; } }
			if (!bSeen) { RefArguments.push_back(A); }
		}
	}

	std::printf("  sensor paths used (%zu):\n", Paths.size());
	for (const std::string& P : Paths) { std::printf("    %s\n", P.c_str()); }
	std::printf("  reference arguments used (%zu):\n", RefArguments.size());
	for (const std::string& A : RefArguments) { std::printf("    %s\n", A.c_str()); }
}

int main()
{
	TestParseShapes();
	TestOperatorsAndPrecedence();
	TestErrors();
	TestParseRef();
	TestScenarioCatalogue();

	std::printf("\n%d checks, %d failures\n", GChecks, GFailures);
	return GFailures == 0 ? 0 : 1;
}
