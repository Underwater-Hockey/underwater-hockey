// Underwater Hockey - the coach-play condition language (docs/coach_mode.md "Conditions").
//
// PURE STANDARD C++ ON PURPOSE. This header and UwhPlayExpr.cpp must not include any Unreal
// header or use any Unreal type (no FString, TArray, UE_LOG, check()...), so the tokenizer,
// parser and evaluator can be compiled and unit-tested with a plain clang++ on any machine
// (tests/cpp/test_expr.cpp) without an engine. The Unreal-facing wrapper lives in UwhPlaybook.h.
//
// Grammar (EBNF-ish, first-match, left-associative):
//   expr   := or
//   or     := and ("or" and)*
//   and    := not ("and" not)*
//   not    := "not" not | cmp
//   cmp    := sum (("<" | "<=" | ">" | ">=" | "==" | "!=" | "is" | "is not") sum)?
//   sum    := term (("+" | "-") term)*                                 numeric only; the eval set
//                                                                       writes "puck.u - 0.05"
//   term   := number | ref | "(" expr ")" | "-" term
//   ref    := name ("(" args? ")")? ("." name ("(" args? ")")?)*      e.g. player(RW).dist_to(their_goal)
//   args   := arg ("," arg)*
//   arg    := number | ref-text                                        a ref inside an arg list is NOT
//                                                                       evaluated: it is passed to the
//                                                                       sensors as raw text ("RW",
//                                                                       "their_goal", "opponent(RF)")
//   name   := [A-Za-z_][A-Za-z_0-9]*
//   number := [0-9]+ ("." [0-9]+)?
//
// A ref evaluates through ISensors::Get with its canonical PATH (the dotted names with the call
// parentheses removed, e.g. "player.dist_to") and the raw arguments in order (["RW", "their_goal"]).
// Bare names with no dots are refs too ("threat", "phase", "manual", "teammates_down").
//
// Semantics:
//   * "is" / "is not": the right side is a bare CLASS name (me, teammate, opponent, none), never
//     evaluated; the evaluator calls ISensors::IsA(leftValue, className).
//   * "==" / "!=": if the LEFT side evaluates to a String and the RIGHT side is a bare, dotless,
//     argument-less name, the right side is taken LITERALLY (phase == swing, puck.carrier == RW).
//     Otherwise both sides are evaluated and compared (numbers numerically, strings by text,
//     bools as 0 / 1).
//   * "<" ... ">=": numeric; a Bool is 0 / 1; comparing a String or Null is a runtime error.
//   * "and" / "or" / "not": truthiness - Bool as is, Number != 0, String non-empty, Null false.
//   * Runtime errors (unknown sensor, wrong argument count, bad type) surface as Value::Kind::Error
//     from Eval with the message in Value::S; they never throw.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace UwhExpr
{
	struct Value
	{
		enum class Kind { Null, Bool, Number, String, Error };
		Kind K = Kind::Null;
		bool B = false;
		double N = 0.0;
		std::string S;

		static Value Null() { return Value(); }
		static Value MakeBool(bool b) { Value v; v.K = Kind::Bool; v.B = b; return v; }
		static Value MakeNumber(double n) { Value v; v.K = Kind::Number; v.N = n; return v; }
		static Value MakeString(const std::string& s) { Value v; v.K = Kind::String; v.S = s; return v; }
		static Value MakeError(const std::string& msg) { Value v; v.K = Kind::Error; v.S = msg; return v; }

		bool IsError() const { return K == Kind::Error; }
		/** Bool as is, Number != 0, String non-empty, Null / Error false. */
		bool Truthy() const;
		/** Number as is, Bool 0 / 1; false (and 0) for anything else. */
		bool AsNumber(double& out) const;
	};

	/** One argument of a ref call: a number literal, or the raw text of a reference. */
	struct Arg
	{
		bool bIsNumber = false;
		double Number = 0.0;
		std::string Ref;     // raw text as written, e.g. "RW", "their_goal", "opponent(RF)"
	};

	/**
	 * What the play runtime plugs in: it answers sensor reads for one point of view (a bot, or the
	 * team for phase transitions / expectations) against the current tick's context.
	 */
	class ISensors
	{
	public:
		virtual ~ISensors() {}
		/** Evaluate a sensor. `path` is the canonical dotted path ("me.dist_to", "event.pass_received",
		    "threat"); `args` the raw arguments in order. Return Value::MakeError for unknown paths. */
		virtual Value Get(const std::string& path, const std::vector<Arg>& args) = 0;
		/** "x is <cls>": does `value` belong to class `cls` (me / teammate / opponent / none / ...)? */
		virtual bool IsA(const Value& value, const std::string& cls) = 0;
	};

	struct Node;   // opaque AST node (defined in the .cpp)

	/** A parsed condition. Copyable; the tree is shared and immutable after Parse. */
	class Expr
	{
	public:
		/** Parse `source`. On failure returns false with a message and the 0-based character offset. */
		static bool Parse(const std::string& source, Expr& out, std::string& error, size_t& errorPos);

		bool IsValid() const { return Root != nullptr; }
		const std::string& Source() const { return Src; }

		/** Evaluate. Never throws; an error is returned as Value::Kind::Error. */
		Value Eval(ISensors& sensors) const;

		/** Every sensor path the expression reads (deduplicated, in first-use order), for the
		    validator to check against the vocabulary. Class names after "is" and literal right
		    sides of "==" are NOT included; raw call arguments are not included either. */
		std::vector<std::string> Paths() const;
		/** Every sensor read as (path, argument count), in evaluation order and NOT deduplicated, so
		    the validator can check arity as well as the name. Same exclusions as Paths(). */
		std::vector<std::pair<std::string, size_t>> Refs() const;
		/** Every raw reference argument (deduplicated), e.g. "RW", "their_goal", "opponent(RF)", so
		    the validator can check positions and landmarks. */
		std::vector<std::string> RefArgs() const;
		/** Every bare literal used on the right of == / != or after "is" (deduplicated). */
		std::vector<std::string> Literals() const;

	private:
		std::shared_ptr<Node> Root;
		std::string Src;
	};

	/** Split "player(RW).dist_to(their_goal)" -> path "player.dist_to", args ["RW","their_goal"].
	    Used by sensor adapters to interpret a raw reference argument such as "opponent(RF)". Returns
	    false if the text is not a well-formed ref. */
	bool ParseRef(const std::string& text, std::string& outPath, std::vector<Arg>& outArgs);
}
