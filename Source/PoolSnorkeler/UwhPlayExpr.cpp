// Underwater Hockey - the coach-play condition language: tokenizer, recursive-descent parser and
// evaluator for the grammar in UwhPlayExpr.h. PURE STANDARD C++ (no Unreal headers or types) so
// tests/cpp/run.sh can build and run it with a plain clang++ on any machine.
//
// One addition to the grammar as first sketched: a numeric "sum" level between cmp and term, so a
// condition can say "player(LF).u < puck.u - 0.05". Several of the hand-written expectations in
// tests/coach_eval/scenarios.json need it, and a comparison against a pitch coordinate offset by a
// constant is exactly the kind of thing a coach writes. It binds tighter than any comparison and
// looser than a ref, so nothing else moves.
#include "UwhPlayExpr.h"

#include <cctype>
#include <cstdlib>
#include <utility>

namespace UwhExpr
{
	// -----------------------------------------------------------------------
	// Value
	// -----------------------------------------------------------------------

	bool Value::Truthy() const
	{
		switch (K)
		{
		case Kind::Bool:   return B;
		case Kind::Number: return N != 0.0;
		case Kind::String: return !S.empty();
		default:           return false;   // Null and Error are both "not true"
		}
	}

	bool Value::AsNumber(double& out) const
	{
		if (K == Kind::Number) { out = N; return true; }
		if (K == Kind::Bool)   { out = B ? 1.0 : 0.0; return true; }
		out = 0.0;
		return false;
	}

	// -----------------------------------------------------------------------
	// Tokens
	// -----------------------------------------------------------------------

	namespace
	{
		enum class Tok { End, Number, Name, LParen, RParen, Comma, Dot, Plus, Minus, Lt, Le, Gt, Ge, EqEq, Ne };

		struct Token
		{
			Tok T = Tok::End;
			std::string Text;     // the name, or the operator as written (for messages)
			double Num = 0.0;
			size_t Pos = 0;       // first character
			size_t EndPos = 0;    // one past the last character
		};

		bool IsNameStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
		bool IsNameChar(char c)  { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
		bool IsDigit(char c)     { return std::isdigit(static_cast<unsigned char>(c)) != 0; }

		/** Whole-string tokenizer. False with a message and offset on a character the grammar has no use for. */
		bool Tokenize(const std::string& src, std::vector<Token>& out, std::string& error, size_t& errorPos)
		{
			out.clear();
			size_t i = 0;
			const size_t n = src.size();
			while (i < n)
			{
				const char c = src[i];
				if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }

				Token t;
				t.Pos = i;
				if (IsDigit(c))
				{
					// number := [0-9]+ ("." [0-9]+)?  - a trailing "." with no digits stays with the
					// dot token, so "5.x" fails later with a clearer message than a bad number would give.
					size_t j = i;
					while (j < n && IsDigit(src[j])) { ++j; }
					if (j + 1 < n && src[j] == '.' && IsDigit(src[j + 1]))
					{
						++j;
						while (j < n && IsDigit(src[j])) { ++j; }
					}
					t.T = Tok::Number;
					t.Text = src.substr(i, j - i);
					t.Num = std::strtod(t.Text.c_str(), nullptr);
					i = j;
				}
				else if (IsNameStart(c))
				{
					size_t j = i;
					while (j < n && IsNameChar(src[j])) { ++j; }
					t.T = Tok::Name;
					t.Text = src.substr(i, j - i);
					i = j;
				}
				else
				{
					const char next = (i + 1 < n) ? src[i + 1] : '\0';
					switch (c)
					{
					case '(': t.T = Tok::LParen; t.Text = "("; ++i; break;
					case ')': t.T = Tok::RParen; t.Text = ")"; ++i; break;
					case ',': t.T = Tok::Comma;  t.Text = ","; ++i; break;
					case '.': t.T = Tok::Dot;    t.Text = "."; ++i; break;
					case '+': t.T = Tok::Plus;   t.Text = "+"; ++i; break;
					case '-': t.T = Tok::Minus;  t.Text = "-"; ++i; break;
					case '<':
						if (next == '=') { t.T = Tok::Le; t.Text = "<="; i += 2; }
						else             { t.T = Tok::Lt; t.Text = "<";  ++i; }
						break;
					case '>':
						if (next == '=') { t.T = Tok::Ge; t.Text = ">="; i += 2; }
						else             { t.T = Tok::Gt; t.Text = ">";  ++i; }
						break;
					case '=':
						if (next == '=') { t.T = Tok::EqEq; t.Text = "=="; i += 2; break; }
						error = "'=' is not an operator (use '==')";
						errorPos = i;
						return false;
					case '!':
						if (next == '=') { t.T = Tok::Ne; t.Text = "!="; i += 2; break; }
						error = "'!' is not an operator (use '!=' or 'not')";
						errorPos = i;
						return false;
					default:
						error = std::string("unexpected character '") + c + "'";
						errorPos = i;
						return false;
					}
				}
				t.EndPos = i;
				out.push_back(t);
			}
			Token end;
			end.T = Tok::End;
			end.Pos = n;
			end.EndPos = n;
			out.push_back(end);
			return true;
		}

		bool IsKeyword(const std::string& s)
		{
			return s == "and" || s == "or" || s == "not" || s == "is";
		}
	}

	// -----------------------------------------------------------------------
	// AST
	// -----------------------------------------------------------------------

	struct Node
	{
		enum class Kind { Number, Ref, Or, And, Not, Cmp, Sum };
		enum class Op { Lt, Le, Gt, Ge, Eq, Ne, Is, IsNot, Add, Sub };

		Kind K = Kind::Number;
		double Num = 0.0;
		// Ref: canonical dotted path and the raw arguments, in order.
		std::string Path;
		std::vector<Arg> Args;
		// Or / And / Cmp / Sum: both sides; Not: L only.
		std::shared_ptr<Node> L;
		std::shared_ptr<Node> R;
		Op O = Op::Eq;
		// Cmp: the class name after "is" / "is not", or the bare dotless argument-less name on the
		// right of == / != (then R is ALSO set, for the fallback when the left side is not a String).
		std::string Literal;
		bool bBareRight = false;
	};

	// -----------------------------------------------------------------------
	// Parser
	// -----------------------------------------------------------------------

	namespace
	{
		constexpr size_t MaxSourceLength = 4096;
		constexpr int MaxNestingDepth = 64;

		class Parser
		{
		public:
			Parser(const std::string& src, const std::vector<Token>& toks) : Src(src), Toks(toks) {}

			std::string Error;
			size_t ErrorPos = 0;

			const Token& Peek(size_t ahead = 0) const
			{
				const size_t i = Index + ahead;
				return (i < Toks.size()) ? Toks[i] : Toks.back();
			}
			const Token& Take() { const Token& t = Peek(); if (Index < Toks.size() - 1) { ++Index; } return t; }
			bool AtEnd() const { return Peek().T == Tok::End; }

			std::shared_ptr<Node> Fail(const std::string& msg, size_t pos)
			{
				// Keep the first error: a failure deep in the tree is the informative one.
				if (Error.empty()) { Error = msg; ErrorPos = pos; }
				return nullptr;
			}
			std::string Describe(const Token& t) const
			{
				if (t.T == Tok::End) { return "end of expression"; }
				return "'" + t.Text + "'";
			}

			// expr := or
			std::shared_ptr<Node> ParseExpr() { return ParseOr(); }

			// or := and ("or" and)*
			std::shared_ptr<Node> ParseOr()
			{
				std::shared_ptr<Node> left = ParseAnd();
				if (!left) { return nullptr; }
				while (Peek().T == Tok::Name && Peek().Text == "or")
				{
					Take();
					std::shared_ptr<Node> right = ParseAnd();
					if (!right) { return nullptr; }
					std::shared_ptr<Node> n = std::make_shared<Node>();
					n->K = Node::Kind::Or;
					n->L = left;
					n->R = right;
					left = n;
				}
				return left;
			}

			// and := not ("and" not)*
			std::shared_ptr<Node> ParseAnd()
			{
				std::shared_ptr<Node> left = ParseNot();
				if (!left) { return nullptr; }
				while (Peek().T == Tok::Name && Peek().Text == "and")
				{
					Take();
					std::shared_ptr<Node> right = ParseNot();
					if (!right) { return nullptr; }
					std::shared_ptr<Node> n = std::make_shared<Node>();
					n->K = Node::Kind::And;
					n->L = left;
					n->R = right;
					left = n;
				}
				return left;
			}

			// not := "not" not | cmp
			std::shared_ptr<Node> ParseNot()
			{
				if (Peek().T == Tok::Name && Peek().Text == "not")
				{
					const Token& t = Take();
					if (Depth >= MaxNestingDepth) { return Fail("expression nested too deeply", t.Pos); }
					++Depth;
					std::shared_ptr<Node> inner = ParseNot();
					--Depth;
					if (!inner) { return nullptr; }
					std::shared_ptr<Node> n = std::make_shared<Node>();
					n->K = Node::Kind::Not;
					n->L = inner;
					return n;
				}
				return ParseCmp();
			}

			// cmp := sum (("<" | "<=" | ">" | ">=" | "==" | "!=" | "is" | "is not") sum)?
			std::shared_ptr<Node> ParseCmp()
			{
				std::shared_ptr<Node> left = ParseSum();
				if (!left) { return nullptr; }

				const Token& t = Peek();
				Node::Op op = Node::Op::Eq;
				bool bIsForm = false;
				switch (t.T)
				{
				case Tok::Lt:   op = Node::Op::Lt; break;
				case Tok::Le:   op = Node::Op::Le; break;
				case Tok::Gt:   op = Node::Op::Gt; break;
				case Tok::Ge:   op = Node::Op::Ge; break;
				case Tok::EqEq: op = Node::Op::Eq; break;
				case Tok::Ne:   op = Node::Op::Ne; break;
				case Tok::Name:
					if (t.Text != "is") { return left; }
					bIsForm = true;
					op = Node::Op::Is;
					break;
				default:
					return left;
				}
				Take();

				std::shared_ptr<Node> n = std::make_shared<Node>();
				n->K = Node::Kind::Cmp;
				n->L = left;

				if (bIsForm)
				{
					if (Peek().T == Tok::Name && Peek().Text == "not")
					{
						Take();
						op = Node::Op::IsNot;
					}
					// The right side of "is" is a bare CLASS name, never evaluated.
					const Token& cls = Peek();
					if (cls.T != Tok::Name || IsKeyword(cls.Text))
					{
						return Fail("expected a class name (me / teammate / opponent / none) after 'is', got " + Describe(cls), cls.Pos);
					}
					Take();
					n->O = op;
					n->Literal = cls.Text;
					return n;
				}

				// == / !=: a bare, dotless, argument-less name on the right is remembered as a
				// literal candidate (phase == swing); it is still parsed as a ref for the numeric case.
				const bool bBare = Peek().T == Tok::Name && !IsKeyword(Peek().Text)
					&& Peek(1).T != Tok::LParen && Peek(1).T != Tok::Dot;
				const std::string bareText = Peek().Text;
				std::shared_ptr<Node> right = ParseSum();
				if (!right) { return nullptr; }
				n->O = op;
				n->R = right;
				if ((op == Node::Op::Eq || op == Node::Op::Ne) && bBare && right->K == Node::Kind::Ref)
				{
					n->bBareRight = true;
					n->Literal = bareText;
				}
				return n;
			}

			// sum := term (("+" | "-") term)*     - numeric only; lets a play say "puck.u - 0.05".
			std::shared_ptr<Node> ParseSum()
			{
				std::shared_ptr<Node> left = ParseTerm();
				if (!left) { return nullptr; }
				while (Peek().T == Tok::Plus || Peek().T == Tok::Minus)
				{
					const bool bAdd = (Take().T == Tok::Plus);
					std::shared_ptr<Node> right = ParseTerm();
					if (!right) { return nullptr; }
					std::shared_ptr<Node> n = std::make_shared<Node>();
					n->K = Node::Kind::Sum;
					n->O = bAdd ? Node::Op::Add : Node::Op::Sub;
					n->L = left;
					n->R = right;
					left = n;
				}
				return left;
			}

			// term := number | ref | "(" expr ")" | "-" term
			std::shared_ptr<Node> ParseTerm()
			{
				const Token& t = Peek();
				if (t.T == Tok::Minus)
				{
					// Unary minus, so a play can write "side < -200" as well as "0 - 200". Folded into
					// a Sum node with a zero left side rather than a node kind of its own.
					Take();
					if (Depth >= MaxNestingDepth) { return Fail("expression nested too deeply", t.Pos); }
					++Depth;
					std::shared_ptr<Node> inner = ParseTerm();
					--Depth;
					if (!inner) { return nullptr; }
					std::shared_ptr<Node> zero = std::make_shared<Node>();
					zero->K = Node::Kind::Number;
					zero->Num = 0.0;
					std::shared_ptr<Node> n = std::make_shared<Node>();
					n->K = Node::Kind::Sum;
					n->O = Node::Op::Sub;
					n->L = zero;
					n->R = inner;
					return n;
				}
				if (t.T == Tok::Number)
				{
					Take();
					std::shared_ptr<Node> n = std::make_shared<Node>();
					n->K = Node::Kind::Number;
					n->Num = t.Num;
					return n;
				}
				if (t.T == Tok::LParen)
				{
					Take();
					if (Depth >= MaxNestingDepth) { return Fail("expression nested too deeply", t.Pos); }
					++Depth;
					std::shared_ptr<Node> inner = ParseExpr();
					--Depth;
					if (!inner) { return nullptr; }
					if (Peek().T != Tok::RParen)
					{
						return Fail("expected ')' to close '(' but got " + Describe(Peek()), Peek().Pos);
					}
					Take();
					return inner;
				}
				if (t.T == Tok::Name)
				{
					if (IsKeyword(t.Text))
					{
						return Fail("unexpected keyword '" + t.Text + "'", t.Pos);
					}
					return ParseRef();
				}
				return Fail("expected a number, a name or '(' but got " + Describe(t), t.Pos);
			}

			// ref := name ("(" args? ")")? ("." name ("(" args? ")")?)*
			std::shared_ptr<Node> ParseRef()
			{
				const Token& first = Peek();
				if (first.T != Tok::Name || IsKeyword(first.Text))
				{
					return Fail("expected a name but got " + Describe(first), first.Pos);
				}
				Take();
				std::shared_ptr<Node> n = std::make_shared<Node>();
				n->K = Node::Kind::Ref;
				n->Path = first.Text;
				if (Peek().T == Tok::LParen && !ParseArgs(n->Args)) { return nullptr; }

				while (Peek().T == Tok::Dot)
				{
					Take();
					const Token& name = Peek();
					if (name.T != Tok::Name || IsKeyword(name.Text))
					{
						return Fail("expected a name after '.' but got " + Describe(name), name.Pos);
					}
					Take();
					n->Path += ".";
					n->Path += name.Text;
					if (Peek().T == Tok::LParen && !ParseArgs(n->Args)) { return nullptr; }
				}
				return n;
			}

			// "(" (arg ("," arg)*)? ")"   with   arg := number | ref-text
			bool ParseArgs(std::vector<Arg>& out)
			{
				const Token& lp = Take();   // the '('
				if (Depth >= MaxNestingDepth)
				{
					Fail("expression nested too deeply", lp.Pos);
					return false;
				}
				++Depth;
				if (Peek().T == Tok::RParen) { Take(); --Depth; return true; }
				for (;;)
				{
					const Token& t = Peek();
					Arg a;
					if (t.T == Tok::Number)
					{
						Take();
						a.bIsNumber = true;
						a.Number = t.Num;
					}
					else if (t.T == Tok::Name && !IsKeyword(t.Text))
					{
						// A ref inside an argument list is NOT evaluated: it is checked for shape and
						// handed on as the raw text between its first and last token.
						const size_t start = t.Pos;
						if (!ParseRef()) { --Depth; return false; }
						const size_t end = Toks[Index - 1].EndPos;
						a.Ref = Src.substr(start, end - start);
					}
					else
					{
						Fail("expected an argument (number or name) but got " + Describe(t), t.Pos);
						--Depth;
						return false;
					}
					out.push_back(a);

					if (Peek().T == Tok::Comma) { Take(); continue; }
					if (Peek().T == Tok::RParen) { Take(); --Depth; return true; }
					Fail("expected ',' or ')' in an argument list but got " + Describe(Peek()), Peek().Pos);
					--Depth;
					return false;
				}
			}

		private:
			const std::string& Src;
			const std::vector<Token>& Toks;
			size_t Index = 0;
			int Depth = 0;
		};
	}

	bool Expr::Parse(const std::string& source, Expr& out, std::string& error, size_t& errorPos)
	{
		out.Root.reset();
		out.Src = source;
		error.clear();
		errorPos = 0;

		if (source.size() > MaxSourceLength)
		{
			error = "expression too long";
			errorPos = MaxSourceLength;
			return false;
		}

		// Checked before tokenizing: "" and "   " are a common authoring slip ("when": "") and
		// deserve their own message rather than "expected a number ... but got end of expression".
		if (source.find_first_not_of(" \t\r\n") == std::string::npos)
		{
			error = "empty expression";
			errorPos = 0;
			return false;
		}

		std::vector<Token> toks;
		if (!Tokenize(source, toks, error, errorPos)) { return false; }

		Parser p(source, toks);
		std::shared_ptr<Node> root = p.ParseExpr();
		if (!root)
		{
			error = p.Error.empty() ? "syntax error" : p.Error;
			errorPos = p.ErrorPos;
			return false;
		}
		if (!p.AtEnd())
		{
			const Token& t = p.Peek();
			error = (t.T == Tok::RParen) ? "unbalanced ')'" : ("unexpected " + p.Describe(t) + " after the expression");
			errorPos = t.Pos;
			return false;
		}
		out.Root = root;
		return true;
	}

	bool ParseRef(const std::string& text, std::string& outPath, std::vector<Arg>& outArgs)
	{
		outPath.clear();
		outArgs.clear();
		if (text.size() > MaxSourceLength) { return false; }
		std::vector<Token> toks;
		std::string error;
		size_t errorPos = 0;
		if (!Tokenize(text, toks, error, errorPos)) { return false; }
		Parser p(text, toks);
		std::shared_ptr<Node> n = p.ParseRef();
		if (!n || !p.AtEnd()) { return false; }
		outPath = n->Path;
		outArgs = n->Args;
		return true;
	}

	// -----------------------------------------------------------------------
	// Evaluation
	// -----------------------------------------------------------------------

	namespace
	{
		const char* KindName(Value::Kind k)
		{
			switch (k)
			{
			case Value::Kind::Bool:   return "bool";
			case Value::Kind::Number: return "number";
			case Value::Kind::String: return "string";
			case Value::Kind::Error:  return "error";
			default:                  return "null";
			}
		}

		/** == / != with both sides evaluated: numbers and bools numerically, strings by text, null
		    equals null; anything else is simply unequal (a bool against a string is not an error). */
		bool ValuesEqual(const Value& a, const Value& b)
		{
			double x = 0.0;
			double y = 0.0;
			if (a.AsNumber(x) && b.AsNumber(y)) { return x == y; }
			if (a.K == Value::Kind::String && b.K == Value::Kind::String) { return a.S == b.S; }
			if (a.K == Value::Kind::Null && b.K == Value::Kind::Null) { return true; }
			return false;
		}

		Value EvalNode(const Node& n, ISensors& sensors)
		{
			switch (n.K)
			{
			case Node::Kind::Number:
				return Value::MakeNumber(n.Num);

			case Node::Kind::Ref:
				return sensors.Get(n.Path, n.Args);

			case Node::Kind::Or:
			{
				// Short-circuit on truth; an error on the side that is reached is an error.
				const Value l = EvalNode(*n.L, sensors);
				if (l.IsError()) { return l; }
				if (l.Truthy()) { return Value::MakeBool(true); }
				const Value r = EvalNode(*n.R, sensors);
				if (r.IsError()) { return r; }
				return Value::MakeBool(r.Truthy());
			}

			case Node::Kind::And:
			{
				const Value l = EvalNode(*n.L, sensors);
				if (l.IsError()) { return l; }
				if (!l.Truthy()) { return Value::MakeBool(false); }
				const Value r = EvalNode(*n.R, sensors);
				if (r.IsError()) { return r; }
				return Value::MakeBool(r.Truthy());
			}

			case Node::Kind::Not:
			{
				const Value v = EvalNode(*n.L, sensors);
				if (v.IsError()) { return v; }
				return Value::MakeBool(!v.Truthy());
			}

			case Node::Kind::Sum:
			{
				const Value l = EvalNode(*n.L, sensors);
				if (l.IsError()) { return l; }
				const Value r = EvalNode(*n.R, sensors);
				if (r.IsError()) { return r; }
				double x = 0.0;
				double y = 0.0;
				if (!l.AsNumber(x) || !r.AsNumber(y))
				{
					return Value::MakeError(std::string("cannot ") + (n.O == Node::Op::Add ? "add" : "subtract")
						+ " a " + KindName(l.K) + " and a " + KindName(r.K));
				}
				return Value::MakeNumber(n.O == Node::Op::Add ? x + y : x - y);
			}

			case Node::Kind::Cmp:
			{
				const Value l = EvalNode(*n.L, sensors);
				if (l.IsError()) { return l; }

				if (n.O == Node::Op::Is || n.O == Node::Op::IsNot)
				{
					const bool bIs = sensors.IsA(l, n.Literal);
					return Value::MakeBool(n.O == Node::Op::Is ? bIs : !bIs);
				}

				if (n.O == Node::Op::Eq || n.O == Node::Op::Ne)
				{
					bool bEqual = false;
					if (n.bBareRight && l.K == Value::Kind::String)
					{
						// phase == swing, puck.carrier == RW: the right side is taken literally.
						bEqual = (l.S == n.Literal);
					}
					else
					{
						const Value r = EvalNode(*n.R, sensors);
						if (r.IsError()) { return r; }
						bEqual = ValuesEqual(l, r);
					}
					return Value::MakeBool(n.O == Node::Op::Eq ? bEqual : !bEqual);
				}

				// < <= > >=: numeric only.
				const Value r = EvalNode(*n.R, sensors);
				if (r.IsError()) { return r; }
				double x = 0.0;
				double y = 0.0;
				if (!l.AsNumber(x))
				{
					return Value::MakeError(std::string("cannot compare a ") + KindName(l.K) + " numerically");
				}
				if (!r.AsNumber(y))
				{
					return Value::MakeError(std::string("cannot compare against a ") + KindName(r.K) + " numerically");
				}
				switch (n.O)
				{
				case Node::Op::Lt: return Value::MakeBool(x <  y);
				case Node::Op::Le: return Value::MakeBool(x <= y);
				case Node::Op::Gt: return Value::MakeBool(x >  y);
				default:           return Value::MakeBool(x >= y);
				}
			}
			}
			return Value::MakeError("internal: unknown node kind");
		}
	}

	Value Expr::Eval(ISensors& sensors) const
	{
		if (!Root) { return Value::MakeError("expression not parsed"); }
		return EvalNode(*Root, sensors);
	}

	// -----------------------------------------------------------------------
	// Introspection for the validator
	// -----------------------------------------------------------------------

	namespace
	{
		void AddUnique(std::vector<std::string>& out, const std::string& s)
		{
			for (const std::string& e : out) { if (e == s) { return; } }
			out.push_back(s);
		}

		template <typename F>
		void Walk(const Node& n, F& visit)
		{
			visit(n);
			if (n.L) { Walk(*n.L, visit); }
			// A bare literal right side of == / != is a word, not a sensor read: skip its Ref node.
			if (n.R && !(n.K == Node::Kind::Cmp && n.bBareRight)) { Walk(*n.R, visit); }
		}
	}

	std::vector<std::string> Expr::Paths() const
	{
		std::vector<std::string> out;
		if (!Root) { return out; }
		auto visit = [&out](const Node& n) { if (n.K == Node::Kind::Ref) { AddUnique(out, n.Path); } };
		Walk(*Root, visit);
		return out;
	}

	std::vector<std::pair<std::string, size_t>> Expr::Refs() const
	{
		std::vector<std::pair<std::string, size_t>> out;
		if (!Root) { return out; }
		auto visit = [&out](const Node& n) { if (n.K == Node::Kind::Ref) { out.emplace_back(n.Path, n.Args.size()); } };
		Walk(*Root, visit);
		return out;
	}

	std::vector<std::string> Expr::RefArgs() const
	{
		std::vector<std::string> out;
		if (!Root) { return out; }
		auto visit = [&out](const Node& n)
		{
			if (n.K != Node::Kind::Ref) { return; }
			for (const Arg& a : n.Args) { if (!a.bIsNumber) { AddUnique(out, a.Ref); } }
		};
		Walk(*Root, visit);
		return out;
	}

	std::vector<std::string> Expr::Literals() const
	{
		std::vector<std::string> out;
		if (!Root) { return out; }
		auto visit = [&out](const Node& n)
		{
			if (n.K == Node::Kind::Cmp && !n.Literal.empty()) { AddUnique(out, n.Literal); }
		};
		Walk(*Root, visit);
		return out;
	}
}
