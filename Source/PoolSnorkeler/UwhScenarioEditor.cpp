// Underwater Hockey - engine-free scenario editor implementation.
// Compiles cleanly under C++17 with no Unreal headers.
#include "UwhScenarioEditor.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>
#include <sstream>

namespace UwhScenario
{
	namespace
	{
		std::string ToLowerAscii(const std::string& s)
		{
			std::string out = s;
			for (char& c : out)
			{
				if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c - 'A' + 'a'); }
			}
			return out;
		}

		std::string ToUpperAscii(const std::string& s)
		{
			std::string out = s;
			for (char& c : out)
			{
				if (c >= 'a' && c <= 'z') { c = static_cast<char>(c - 'a' + 'A'); }
			}
			return out;
		}

		std::string TrimAscii(const std::string& s)
		{
			size_t a = 0;
			while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) { ++a; }
			size_t b = s.size();
			while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) { --b; }
			return s.substr(a, b - a);
		}

		double ClampVal(double v, double lo, double hi)
		{
			return v < lo ? lo : (v > hi ? hi : v);
		}

		double Round4(double v)
		{
			return std::round(v * 10000.0) / 10000.0;
		}

		std::string FormatNumber(double v, bool is_int, int64_t i64)
		{
			if (is_int)
			{
				return std::to_string(i64);
			}
			if (!std::isfinite(v))
			{
				return "0";
			}
			double rounded = std::round(v);
			if (std::fabs(v - rounded) < 1e-9 && std::fabs(rounded) < 1e15)
			{
				char buf[64];
				std::snprintf(buf, sizeof(buf), "%.0f", rounded == 0.0 ? 0.0 : rounded);
				return buf;
			}
			char buf[64];
			std::snprintf(buf, sizeof(buf), "%.6f", v);
			std::string s(buf);
			while (s.size() > 1 && s.back() == '0') { s.pop_back(); }
			if (!s.empty() && s.back() == '.') { s.pop_back(); }
			if (s == "-0") { s = "0"; }
			return s;
		}

		void AppendEscapedString(const std::string& s, std::string& out)
		{
			out.push_back('"');
			for (unsigned char ch : s)
			{
				switch (ch)
				{
				case '"':  out += "\\\""; break;
				case '\\': out += "\\\\"; break;
				case '\b': out += "\\b"; break;
				case '\f': out += "\\f"; break;
				case '\n': out += "\\n"; break;
				case '\r': out += "\\r"; break;
				case '\t': out += "\\t"; break;
				default:
					if (ch < 0x20)
					{
						char esc[8];
						std::snprintf(esc, sizeof(esc), "\\u%04x", static_cast<unsigned>(ch));
						out += esc;
					}
					else
					{
						out.push_back(static_cast<char>(ch));
					}
					break;
				}
			}
			out.push_back('"');
		}

		void SerializeImpl(const JsonValue& v, bool pretty, int indent, std::string& out)
		{
			switch (v.type)
			{
			case JsonType::Null:
				out += "null";
				return;
			case JsonType::Bool:
				out += v.b ? "true" : "false";
				return;
			case JsonType::Number:
				out += FormatNumber(v.num, v.is_int, v.i64);
				return;
			case JsonType::String:
				AppendEscapedString(v.str, out);
				return;
			case JsonType::Array:
			{
				if (v.arr.empty())
				{
					out += "[]";
					return;
				}
				out.push_back('[');
				for (size_t i = 0; i < v.arr.size(); ++i)
				{
					if (i > 0) { out.push_back(','); }
					if (pretty)
					{
						out.push_back('\n');
						out.append(static_cast<size_t>((indent + 1) * 2), ' ');
					}
					SerializeImpl(v.arr[i], pretty, indent + 1, out);
				}
				if (pretty)
				{
					out.push_back('\n');
					out.append(static_cast<size_t>(indent * 2), ' ');
				}
				out.push_back(']');
				return;
			}
			case JsonType::Object:
			{
				if (v.obj.empty())
				{
					out += "{}";
					return;
				}
				out.push_back('{');
				for (size_t i = 0; i < v.obj.size(); ++i)
				{
					if (i > 0) { out.push_back(','); }
					if (pretty)
					{
						out.push_back('\n');
						out.append(static_cast<size_t>((indent + 1) * 2), ' ');
					}
					AppendEscapedString(v.obj[i].first, out);
					out += pretty ? ": " : ":";
					SerializeImpl(v.obj[i].second, pretty, indent + 1, out);
				}
				if (pretty)
				{
					out.push_back('\n');
					out.append(static_cast<size_t>(indent * 2), ' ');
				}
				out.push_back('}');
				return;
			}
			}
		}

		// Recursive-descent JSON parser with depth limit and full UTF-8/escape support.
		class JsonParser
		{
		public:
			JsonParser(const std::string& src, int max_depth)
				: s_(src), max_depth_(max_depth)
			{
			}

			bool Parse(JsonValue& out, std::string& err)
			{
				// Skip optional UTF-8 BOM.
				if (s_.size() >= 3 &&
					static_cast<unsigned char>(s_[0]) == 0xEF &&
					static_cast<unsigned char>(s_[1]) == 0xBB &&
					static_cast<unsigned char>(s_[2]) == 0xBF)
				{
					pos_ = 3;
				}
				SkipWs();
				if (!ParseValue(out, 0, err)) { return false; }
				SkipWs();
				if (pos_ != s_.size())
				{
					err = "trailing characters after JSON value";
					return false;
				}
				return true;
			}

		private:
			void SkipWs()
			{
				while (pos_ < s_.size())
				{
					char c = s_[pos_];
					if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { ++pos_; }
					else { break; }
				}
			}

			bool ParseValue(JsonValue& out, int depth, std::string& err)
			{
				if (depth > max_depth_)
				{
					err = "JSON nesting exceeds maximum depth";
					return false;
				}
				SkipWs();
				if (pos_ >= s_.size())
				{
					err = "unexpected end of JSON";
					return false;
				}
				char c = s_[pos_];
				if (c == '{') { return ParseObject(out, depth + 1, err); }
				if (c == '[') { return ParseArray(out, depth + 1, err); }
				if (c == '"')
				{
					std::string str;
					if (!ParseString(str, err)) { return false; }
					out = JsonValue::MakeString(std::move(str));
					return true;
				}
				if (c == 't')
				{
					if (s_.compare(pos_, 4, "true") == 0)
					{
						pos_ += 4;
						out = JsonValue::MakeBool(true);
						return true;
					}
					err = "invalid token";
					return false;
				}
				if (c == 'f')
				{
					if (s_.compare(pos_, 5, "false") == 0)
					{
						pos_ += 5;
						out = JsonValue::MakeBool(false);
						return true;
					}
					err = "invalid token";
					return false;
				}
				if (c == 'n')
				{
					if (s_.compare(pos_, 4, "null") == 0)
					{
						pos_ += 4;
						out = JsonValue::MakeNull();
						return true;
					}
					err = "invalid token";
					return false;
				}
				if (c == '-' || (c >= '0' && c <= '9'))
				{
					return ParseNumber(out, err);
				}
				err = "unexpected character in JSON";
				return false;
			}

			bool ParseObject(JsonValue& out, int depth, std::string& err)
			{
				++pos_; // '{'
				out = JsonValue::MakeObject();
				SkipWs();
				if (pos_ < s_.size() && s_[pos_] == '}')
				{
					++pos_;
					return true;
				}
				while (pos_ < s_.size())
				{
					SkipWs();
					if (pos_ >= s_.size() || s_[pos_] != '"')
					{
						err = "expected string key in object";
						return false;
					}
					std::string key;
					if (!ParseString(key, err)) { return false; }
					SkipWs();
					if (pos_ >= s_.size() || s_[pos_] != ':')
					{
						err = "expected ':' after object key";
						return false;
					}
					++pos_;
					JsonValue val;
					if (!ParseValue(val, depth, err)) { return false; }
					out.Set(key, std::move(val));
					SkipWs();
					if (pos_ >= s_.size())
					{
						err = "unterminated JSON object";
						return false;
					}
					if (s_[pos_] == '}')
					{
						++pos_;
						return true;
					}
					if (s_[pos_] == ',')
					{
						++pos_;
						continue;
					}
					err = "expected ',' or '}' in object";
					return false;
				}
				err = "unterminated JSON object";
				return false;
			}

			bool ParseArray(JsonValue& out, int depth, std::string& err)
			{
				++pos_; // '['
				out = JsonValue::MakeArray();
				SkipWs();
				if (pos_ < s_.size() && s_[pos_] == ']')
				{
					++pos_;
					return true;
				}
				while (pos_ < s_.size())
				{
					JsonValue elem;
					if (!ParseValue(elem, depth, err)) { return false; }
					out.arr.push_back(std::move(elem));
					SkipWs();
					if (pos_ >= s_.size())
					{
						err = "unterminated JSON array";
						return false;
					}
					if (s_[pos_] == ']')
					{
						++pos_;
						return true;
					}
					if (s_[pos_] == ',')
					{
						++pos_;
						continue;
					}
					err = "expected ',' or ']' in array";
					return false;
				}
				err = "unterminated JSON array";
				return false;
			}

			static void AppendUtf8(uint32_t cp, std::string& out)
			{
				if (cp <= 0x7Fu)
				{
					out.push_back(static_cast<char>(cp));
				}
				else if (cp <= 0x7FFu)
				{
					out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
					out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				}
				else if (cp <= 0xFFFFu)
				{
					out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
					out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
					out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				}
				else if (cp <= 0x10FFFFu)
				{
					out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
					out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
					out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
					out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
				}
			}

			bool ParseHex4(uint32_t& out)
			{
				if (pos_ + 4 > s_.size()) { return false; }
				uint32_t val = 0;
				for (int i = 0; i < 4; ++i)
				{
					char c = s_[pos_++];
					val <<= 4;
					if (c >= '0' && c <= '9') { val |= static_cast<uint32_t>(c - '0'); }
					else if (c >= 'a' && c <= 'f') { val |= static_cast<uint32_t>(10 + (c - 'a')); }
					else if (c >= 'A' && c <= 'F') { val |= static_cast<uint32_t>(10 + (c - 'A')); }
					else { return false; }
				}
				out = val;
				return true;
			}

			bool ParseString(std::string& out, std::string& err)
			{
				++pos_; // '"'
				out.clear();
				while (pos_ < s_.size())
				{
					unsigned char ch = static_cast<unsigned char>(s_[pos_++]);
					if (ch == '"') { return true; }
					if (ch < 0x20)
					{
						err = "unescaped control character in string";
						return false;
					}
					if (ch != '\\')
					{
						out.push_back(static_cast<char>(ch));
						continue;
					}
					if (pos_ >= s_.size())
					{
						err = "unterminated escape in string";
						return false;
					}
					char esc = s_[pos_++];
					switch (esc)
					{
					case '"':  out.push_back('"'); break;
					case '\\': out.push_back('\\'); break;
					case '/':  out.push_back('/'); break;
					case 'b':  out.push_back('\b'); break;
					case 'f':  out.push_back('\f'); break;
					case 'n':  out.push_back('\n'); break;
					case 'r':  out.push_back('\r'); break;
					case 't':  out.push_back('\t'); break;
					case 'u':
					{
						uint32_t cp = 0;
						if (!ParseHex4(cp))
						{
							err = "invalid \\u escape";
							return false;
						}
						if (cp >= 0xD800u && cp <= 0xDBFFu && pos_ + 2 <= s_.size() && s_[pos_] == '\\' && s_[pos_ + 1] == 'u')
						{
							pos_ += 2;
							uint32_t low = 0;
							if (!ParseHex4(low) || low < 0xDC00u || low > 0xDFFFu)
							{
								err = "invalid surrogate pair";
								return false;
							}
							cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
						}
						AppendUtf8(cp, out);
						break;
					}
					default:
						err = "invalid escape character";
						return false;
					}
				}
				err = "unterminated string";
				return false;
			}

			bool ParseNumber(JsonValue& out, std::string& err)
			{
				const size_t start = pos_;
				bool has_dot_or_exp = false;
				if (s_[pos_] == '-') { ++pos_; }
				if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_])))
				{
					err = "invalid number";
					return false;
				}
				if (s_[pos_] == '0')
				{
					++pos_;
				}
				else
				{
					while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) { ++pos_; }
				}
				if (pos_ < s_.size() && s_[pos_] == '.')
				{
					has_dot_or_exp = true;
					++pos_;
					if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_])))
					{
						err = "invalid fractional number";
						return false;
					}
					while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) { ++pos_; }
				}
				if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E'))
				{
					has_dot_or_exp = true;
					++pos_;
					if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) { ++pos_; }
					if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_])))
					{
						err = "invalid exponent in number";
						return false;
					}
					while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) { ++pos_; }
				}
				const std::string tok = s_.substr(start, pos_ - start);
				if (!has_dot_or_exp)
				{
					char* endp = nullptr;
					long long iv = std::strtoll(tok.c_str(), &endp, 10);
					if (endp == tok.c_str() + tok.size())
					{
						out = JsonValue::MakeInt(static_cast<int64_t>(iv));
						return true;
					}
				}
				char* endp = nullptr;
				double dv = std::strtod(tok.c_str(), &endp);
				if (endp != tok.c_str() + tok.size() || !std::isfinite(dv))
				{
					err = "number out of range";
					return false;
				}
				out = JsonValue::MakeNumber(dv);
				return true;
			}

			const std::string& s_;
			size_t pos_ = 0;
			int max_depth_ = kMaxJsonDepth;
		};

		JsonValue MakePitchPointJson(double u, double v)
		{
			JsonValue obj = JsonValue::MakeObject();
			obj.Set("u", JsonValue::MakeNumber(Round4(u)));
			obj.Set("v", JsonValue::MakeNumber(Round4(v)));
			return obj;
		}

		JsonValue BuildJobRulesJson(const Swimmer& sw)
		{
			JsonValue arr = JsonValue::MakeArray();
			switch (sw.job)
			{
			case SwimmerJob::Normal:
			case SwimmerJob::Preserved:
			{
				JsonValue r = JsonValue::MakeObject();
				r.Set("do", JsonValue::MakeString("default"));
				arr.arr.push_back(std::move(r));
				break;
			}
			case SwimmerJob::Hold:
			{
				JsonValue act = JsonValue::MakeObject();
				act.Set("hold", MakePitchPointJson(sw.u, sw.v));
				act.Set("face", JsonValue::MakeString("puck"));
				JsonValue r = JsonValue::MakeObject();
				r.Set("do", std::move(act));
				arr.arr.push_back(std::move(r));
				break;
			}
			case SwimmerJob::GoTo:
			{
				JsonValue act = JsonValue::MakeObject();
				act.Set("go_to", MakePitchPointJson(sw.target_u, sw.target_v));
				act.Set("depth", JsonValue::MakeString("bottom"));
				JsonValue r = JsonValue::MakeObject();
				r.Set("do", std::move(act));
				arr.arr.push_back(std::move(r));
				break;
			}
			case SwimmerJob::ChasePuck:
			{
				JsonValue r = JsonValue::MakeObject();
				r.Set("do", JsonValue::MakeString("chase_puck"));
				arr.arr.push_back(std::move(r));
				break;
			}
			case SwimmerJob::CarryToGoal:
			{
				JsonValue act = JsonValue::MakeObject();
				act.Set("carry_to", JsonValue::MakeString("their_goal"));
				act.Set("style", JsonValue::MakeString("direct"));
				JsonValue r1 = JsonValue::MakeObject();
				r1.Set("when", JsonValue::MakeString("me.carrying"));
				r1.Set("do", std::move(act));
				arr.arr.push_back(std::move(r1));

				JsonValue r2 = JsonValue::MakeObject();
				r2.Set("do", JsonValue::MakeString("chase_puck"));
				arr.arr.push_back(std::move(r2));
				break;
			}
			case SwimmerJob::PassTo:
			{
				if (!sw.pass_target.empty())
				{
					JsonValue act = JsonValue::MakeObject();
					act.Set("pass_to", JsonValue::MakeString(sw.pass_target));
					act.Set("kind", JsonValue::MakeString("auto"));
					JsonValue r1 = JsonValue::MakeObject();
					r1.Set("when", JsonValue::MakeString("me.carrying"));
					r1.Set("do", std::move(act));
					arr.arr.push_back(std::move(r1));
				}
				JsonValue r2 = JsonValue::MakeObject();
				r2.Set("do", JsonValue::MakeString("default"));
				arr.arr.push_back(std::move(r2));
				break;
			}
			}
			return arr;
		}
	} // namespace

	// ---- JsonValue ----------------------------------------------------------

	JsonValue JsonValue::MakeNull() { return JsonValue(); }

	JsonValue JsonValue::MakeBool(bool v)
	{
		JsonValue j;
		j.type = JsonType::Bool;
		j.b = v;
		return j;
	}

	JsonValue JsonValue::MakeInt(int64_t v)
	{
		JsonValue j;
		j.type = JsonType::Number;
		j.is_int = true;
		j.i64 = v;
		j.num = static_cast<double>(v);
		return j;
	}

	JsonValue JsonValue::MakeNumber(double v)
	{
		JsonValue j;
		j.type = JsonType::Number;
		j.is_int = false;
		j.num = std::isfinite(v) ? v : 0.0;
		return j;
	}

	JsonValue JsonValue::MakeString(std::string v)
	{
		JsonValue j;
		j.type = JsonType::String;
		j.str = std::move(v);
		return j;
	}

	JsonValue JsonValue::MakeArray()
	{
		JsonValue j;
		j.type = JsonType::Array;
		return j;
	}

	JsonValue JsonValue::MakeObject()
	{
		JsonValue j;
		j.type = JsonType::Object;
		return j;
	}

	const JsonValue* JsonValue::Find(const std::string& key) const
	{
		if (type != JsonType::Object) { return nullptr; }
		for (const auto& kv : obj)
		{
			if (kv.first == key) { return &kv.second; }
		}
		return nullptr;
	}

	JsonValue* JsonValue::Find(const std::string& key)
	{
		if (type != JsonType::Object) { return nullptr; }
		for (auto& kv : obj)
		{
			if (kv.first == key) { return &kv.second; }
		}
		return nullptr;
	}

	JsonValue& JsonValue::Set(const std::string& key, JsonValue val)
	{
		if (type != JsonType::Object)
		{
			type = JsonType::Object;
			obj.clear();
		}
		for (auto& kv : obj)
		{
			if (kv.first == key)
			{
				kv.second = std::move(val);
				return kv.second;
			}
		}
		obj.emplace_back(key, std::move(val));
		return obj.back().second;
	}

	bool JsonValue::Erase(const std::string& key)
	{
		if (type != JsonType::Object) { return false; }
		for (auto it = obj.begin(); it != obj.end(); ++it)
		{
			if (it->first == key)
			{
				obj.erase(it);
				return true;
			}
		}
		return false;
	}

	bool JsonValue::Equals(const JsonValue& other, double eps) const
	{
		if (type != other.type) { return false; }
		switch (type)
		{
		case JsonType::Null:   return true;
		case JsonType::Bool:   return b == other.b;
		case JsonType::Number: return std::fabs(num - other.num) <= eps;
		case JsonType::String: return str == other.str;
		case JsonType::Array:
			if (arr.size() != other.arr.size()) { return false; }
			for (size_t i = 0; i < arr.size(); ++i)
			{
				if (!arr[i].Equals(other.arr[i], eps)) { return false; }
			}
			return true;
		case JsonType::Object:
			if (obj.size() != other.obj.size()) { return false; }
			for (const auto& kv : obj)
			{
				const JsonValue* ov = other.Find(kv.first);
				if (!ov || !kv.second.Equals(*ov, eps)) { return false; }
			}
			return true;
		}
		return false;
	}

	bool ParseJson(const std::string& text, JsonValue& out, std::string& out_error,
		size_t max_bytes, int max_depth)
	{
		out_error.clear();
		if (text.empty())
		{
			out_error = "empty JSON";
			return false;
		}
		if (text.size() > max_bytes)
		{
			out_error = "play file exceeds size limit";
			return false;
		}
		JsonParser parser(text, max_depth);
		return parser.Parse(out, out_error);
	}

	std::string SerializeJson(const JsonValue& val, bool pretty)
	{
		std::string out;
		out.reserve(1024);
		SerializeImpl(val, pretty, 0, out);
		if (pretty) { out.push_back('\n'); }
		return out;
	}

	// ---- Pitch frame & formations -------------------------------------------

	void UVToWorld(double u, double v, bool attacking_black, double& out_x, double& out_y,
		const UwhCourt::CourtGeometry& court)
	{
		const double len = court.court.LengthX();
		const double wid = court.court.WidthY();
		if (!attacking_black)
		{
			out_x = court.court.min.x + u * len;
			out_y = court.court.min.y + v * wid;
		}
		else
		{
			out_x = court.court.max.x - u * len;
			out_y = court.court.max.y - v * wid;
		}
	}

	void WorldToUV(double x, double y, bool attacking_black, double& out_u, double& out_v,
		const UwhCourt::CourtGeometry& court)
	{
		const double len = court.court.LengthX();
		const double wid = court.court.WidthY();
		if (!attacking_black)
		{
			out_u = (x - court.court.min.x) / len;
			out_v = (y - court.court.min.y) / wid;
		}
		else
		{
			out_u = (court.court.max.x - x) / len;
			out_v = (court.court.max.y - y) / wid;
		}
	}

	void ClampSwimmerUV(double& u, double& v)
	{
		if (!std::isfinite(u)) { u = 0.5; }
		if (!std::isfinite(v)) { v = 0.5; }
		u = ClampVal(u, kSwimmerMarginU, 1.0 - kSwimmerMarginU);
		v = ClampVal(v, kSwimmerMarginV, 1.0 - kSwimmerMarginV);
	}

	void ClampPuckUV(double& u, double& v)
	{
		if (!std::isfinite(u)) { u = 0.5; }
		if (!std::isfinite(v)) { v = 0.5; }
		u = ClampVal(u, kPuckMarginU, 1.0 - kPuckMarginU);
		v = ClampVal(v, kPuckMarginV, 1.0 - kPuckMarginV);
	}

	const std::vector<std::string>& KnownFormations()
	{
		static const std::vector<std::string> kForms = { "3-3", "2-3-1", "3-2-1", "3-1-2", "2-2-2" };
		return kForms;
	}

	const std::vector<std::string>& FormationPositions(const std::string& formation)
	{
		static const std::vector<std::string> k33 = { "LF", "CF", "RF", "LB", "CB", "RB" };
		static const std::vector<std::string> k231 = { "LF", "RF", "LW", "C", "RW", "FB" };
		static const std::vector<std::string> k321 = { "LF", "CF", "RF", "LW", "RW", "FB" };
		static const std::vector<std::string> k312 = { "LF", "CF", "RF", "C", "LB", "RB" };
		static const std::vector<std::string> k222 = { "LF", "RF", "LW", "RW", "LB", "RB" };

		if (formation == "2-3-1") { return k231; }
		if (formation == "3-2-1") { return k321; }
		if (formation == "3-1-2") { return k312; }
		if (formation == "2-2-2") { return k222; }
		return k33;
	}

	bool IsKnownFormation(const std::string& formation)
	{
		for (const std::string& f : KnownFormations())
		{
			if (f == formation) { return true; }
		}
		return false;
	}

	bool IsKnownPosition(const std::string& pos)
	{
		static const std::vector<std::string> kAll = { "LF", "CF", "RF", "LW", "C", "RW", "LB", "CB", "RB", "FB" };
		for (const std::string& p : kAll)
		{
			if (p == pos) { return true; }
		}
		return false;
	}

	bool IsKnownOpponentsMode(const std::string& mode)
	{
		return mode == "default" || mode == "passive" || mode == "static" || mode == "scripted";
	}

	bool IsKnownBreathMode(const std::string& mode)
	{
		return mode == "real" || mode == "generous" || mode == "off";
	}

	// ---- Filename & path safety ---------------------------------------------

	bool IsReservedWindowsName(const std::string& stem)
	{
		std::string s = TrimAscii(stem);
		// Strip trailing dots/spaces and anything after first dot (Windows checks stem before first '.').
		size_t dot = s.find('.');
		if (dot != std::string::npos) { s = s.substr(0, dot); }
		while (!s.empty() && (s.back() == '.' || s.back() == ' ')) { s.pop_back(); }
		std::string u = ToUpperAscii(s);
		if (u == "CON" || u == "PRN" || u == "AUX" || u == "NUL") { return true; }
		if (u.size() == 4 && (u.compare(0, 3, "COM") == 0 || u.compare(0, 3, "LPT") == 0) &&
			u[3] >= '1' && u[3] <= '9')
		{
			return true;
		}
		return false;
	}

	bool IsSafePlayFilename(const std::string& filename)
	{
		if (filename.size() < 6 || filename.size() > kMaxBaseFilenameLen + 5) { return false; }
		if (filename.compare(filename.size() - 5, 5, ".json") != 0) { return false; }
		const std::string stem = filename.substr(0, filename.size() - 5);
		if (stem.empty() || stem.size() > kMaxBaseFilenameLen) { return false; }
		if (stem.front() == '.' || stem.back() == '.' || stem.front() == ' ' || stem.back() == ' ') { return false; }
		if (filename.find("..") != std::string::npos) { return false; }
		for (unsigned char ch : filename)
		{
			if (ch < 0x20 || ch == 0x7F) { return false; }
			if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' ||
				ch == '"' || ch == '<' || ch == '>' || ch == '|')
			{
				return false;
			}
		}
		if (IsReservedWindowsName(stem)) { return false; }
		return true;
	}

	std::string SanitizePlayFilename(const std::string& display_name)
	{
		std::string slug;
		bool prev_dash = false;
		for (unsigned char ch : display_name)
		{
			if (std::isalnum(ch))
			{
				slug.push_back(static_cast<char>(std::tolower(ch)));
				prev_dash = false;
			}
			else if (ch == '-' || ch == '_' || ch == ' ')
			{
				if (!slug.empty() && !prev_dash)
				{
					slug.push_back('-');
					prev_dash = true;
				}
			}
			if (slug.size() >= kMaxBaseFilenameLen) { break; }
		}
		while (!slug.empty() && (slug.back() == '-' || slug.back() == '_' || slug.back() == '.'))
		{
			slug.pop_back();
		}
		if (slug.empty() || IsReservedWindowsName(slug))
		{
			slug = slug.empty() ? "custom-play" : ("play-" + slug);
		}
		if (slug.size() > kMaxBaseFilenameLen)
		{
			slug.resize(kMaxBaseFilenameLen);
		}
		return slug + ".json";
	}

	std::string MakeDisplayTitle(const std::string& name_or_stem)
	{
		std::string out = name_or_stem;
		if (out.size() > 5 && out.compare(out.size() - 5, 5, ".json") == 0)
		{
			out.resize(out.size() - 5);
		}
		for (char& c : out)
		{
			if (c == '-' || c == '_') { c = ' '; }
		}
		return ToUpperAscii(TrimAscii(out));
	}

	const char* JobName(SwimmerJob job)
	{
		switch (job)
		{
		case SwimmerJob::Normal:      return "normal";
		case SwimmerJob::Hold:        return "hold";
		case SwimmerJob::GoTo:        return "go_to";
		case SwimmerJob::ChasePuck:   return "chase_puck";
		case SwimmerJob::CarryToGoal: return "carry_to_goal";
		case SwimmerJob::PassTo:      return "pass_to";
		case SwimmerJob::Preserved:   return "custom";
		}
		return "normal";
	}

	// ---- Editor -------------------------------------------------------------

	Editor::Editor()
	{
		NewBlank(false, "3-3");
	}

	void Editor::NewBlank(bool attacking_black, const std::string& formation)
	{
		state_ = State();
		state_.name = "custom-play";
		state_.description = "Custom coach scenario";
		state_.attacking_black = attacking_black;
		state_.team_spec = attacking_black ? "Black" : "White";
		state_.formation = IsKnownFormation(formation) ? formation : "3-3";
		state_.opponents = "default";
		state_.breath = "generous";
		state_.referees = 0;
		state_.seconds = 30;
		state_.seed = 7;
		state_.kickoff = false;
		state_.puck_u = 0.5;
		state_.puck_v = 0.5;
		state_.puck_edited = true;
		state_.carrier_id = -1;
		state_.swimmers.clear();
		state_.next_swimmer_id = 1;
		state_.selected_id = -1;
		state_.dirty_meta = true;
		state_.dirty_setup = true;
		state_.dirty_phases = true;

		base_json_ = JsonValue::MakeNull();
		has_base_ = false;
		is_shipped_ = false;
		source_filename_.clear();
		loaded_phase_count_ = 0;
		undo_stack_.clear();
		drag_active_ = false;
		drag_changed_ = false;
		revision_ = 0;
		clean_revision_ = 0;
	}

	bool Editor::ResolvePointFromBase(const JsonValue& pt, const JsonValue* points_obj,
		double puck_u, double puck_v, double& out_u, double& out_v) const
	{
		if (pt.IsObject())
		{
			const JsonValue* ju = pt.Find("u");
			const JsonValue* jv = pt.Find("v");
			if (ju && ju->IsNumber() && jv && jv->IsNumber())
			{
				out_u = ju->num;
				out_v = jv->num;
				return true;
			}
			const JsonValue* jfrom = pt.Find("from");
			if (jfrom && jfrom->IsString())
			{
				double bu = 0.5, bv = 0.5;
				const std::string& from = jfrom->str;
				if (from == "puck" || from == "puck_rest" || from == "carrier")
				{
					bu = puck_u;
					bv = puck_v;
				}
				else if (from == "centre") { bu = 0.5; bv = 0.5; }
				else if (from == "own_goal") { bu = 0.0; bv = 0.5; }
				else if (from == "their_goal") { bu = 1.0; bv = 0.5; }
				else if (points_obj)
				{
					const JsonValue* named = points_obj->Find(from);
					if (named && named->IsObject())
					{
						const JsonValue* nu = named->Find("u");
						const JsonValue* nv = named->Find("v");
						if (nu && nu->IsNumber() && nv && nv->IsNumber())
						{
							bu = nu->num;
							bv = nv->num;
						}
					}
				}
				double ahead = 0.0;
				double side = 0.0;
				if (const JsonValue* ja = pt.Find("ahead")) { if (ja->IsNumber()) { ahead += ja->num; } }
				if (const JsonValue* jb = pt.Find("behind")) { if (jb->IsNumber()) { ahead -= jb->num; } }
				if (const JsonValue* js = pt.Find("side")) { if (js->IsNumber()) { side = js->num; } }
				out_u = bu + ahead / court_.court.LengthX();
				out_v = bv + side / court_.court.WidthY();
				return true;
			}
			return false;
		}
		if (pt.IsString())
		{
			const std::string& s = pt.str;
			if (s == "centre") { out_u = 0.5; out_v = 0.5; return true; }
			if (s == "own_goal") { out_u = 0.0; out_v = 0.5; return true; }
			if (s == "their_goal") { out_u = 1.0; out_v = 0.5; return true; }
			if (s == "own_corner_left") { out_u = 0.05; out_v = 0.06; return true; }
			if (s == "own_corner_right") { out_u = 0.05; out_v = 0.94; return true; }
			if (s == "their_corner_left") { out_u = 0.95; out_v = 0.06; return true; }
			if (s == "their_corner_right") { out_u = 0.95; out_v = 0.94; return true; }
			if (s == "puck" || s == "puck_rest" || s == "carrier") { out_u = puck_u; out_v = puck_v; return true; }
			if (points_obj)
			{
				const JsonValue* named = points_obj->Find(s);
				if (named)
				{
					return ResolvePointFromBase(*named, nullptr, puck_u, puck_v, out_u, out_v);
				}
			}
		}
		return false;
	}

	bool Editor::LoadFromJson(const std::string& json_text, std::string& out_error,
		bool is_shipped, const std::string& filename)
	{
		out_error.clear();
		JsonValue root;
		if (!ParseJson(json_text, root, out_error))
		{
			return false;
		}
		if (!root.IsObject())
		{
			out_error = "play root must be a JSON object";
			return false;
		}
		const JsonValue* jname = root.Find("name");
		if (!jname || !jname->IsString() || TrimAscii(jname->str).empty())
		{
			out_error = "play missing required string 'name'";
			return false;
		}

		State st;
		st.name = jname->str;
		if (const JsonValue* jdesc = root.Find("description"); jdesc && jdesc->IsString())
		{
			st.description = jdesc->str;
		}
		if (const JsonValue* jteam = root.Find("team"); jteam && jteam->IsString())
		{
			st.team_spec = jteam->str;
			st.attacking_black = (ToLowerAscii(jteam->str) == "black");
		}
		else
		{
			st.team_spec = "any";
			st.attacking_black = false;
		}
		if (const JsonValue* jform = root.Find("formation"); jform && jform->IsString() && IsKnownFormation(jform->str))
		{
			st.formation = jform->str;
		}
		else
		{
			st.formation = "3-3";
		}

		const JsonValue* points_obj = root.Find("points");
		if (points_obj && !points_obj->IsObject()) { points_obj = nullptr; }

		const JsonValue* setup = root.Find("setup");
		if (setup && setup->IsObject())
		{
			if (const JsonValue* jk = setup->Find("kickoff"); jk && jk->IsBool()) { st.kickoff = jk->b; }
			if (const JsonValue* jopp = setup->Find("opponents"); jopp && jopp->IsString() && IsKnownOpponentsMode(jopp->str))
			{
				st.opponents = jopp->str;
			}
			if (const JsonValue* jbr = setup->Find("breath"); jbr && jbr->IsString() && IsKnownBreathMode(jbr->str))
			{
				st.breath = jbr->str;
			}
			if (const JsonValue* jref = setup->Find("referees"); jref && jref->IsNumber())
			{
				st.referees = static_cast<int>(ClampVal(std::round(jref->num), kMinReferees, kMaxReferees));
			}
			if (const JsonValue* jsec = setup->Find("seconds"); jsec && jsec->IsNumber())
			{
				st.seconds = static_cast<int>(ClampVal(std::round(jsec->num), kMinSeconds, kMaxSeconds));
			}
			if (const JsonValue* jseed = setup->Find("seed"); jseed && jseed->IsNumber())
			{
				st.seed = static_cast<int>(std::round(jseed->num));
			}
			if (const JsonValue* jpuck = setup->Find("puck"))
			{
				double pu = 0.5, pv = 0.5;
				if (ResolvePointFromBase(*jpuck, points_obj, 0.5, 0.5, pu, pv))
				{
					ClampPuckUV(pu, pv);
					st.puck_u = pu;
					st.puck_v = pv;
				}
			}

			const std::vector<std::string>& form_positions = FormationPositions(st.formation);

			// Determine our roster.
			std::vector<std::string> our_positions;
			if (const JsonValue* jroster = setup->Find("roster"); jroster && jroster->IsArray())
			{
				for (const JsonValue& elem : jroster->arr)
				{
					if (elem.IsString() && IsKnownPosition(elem.str))
					{
						our_positions.push_back(elem.str);
					}
				}
			}
			const JsonValue* jplayers = setup->Find("players");
			if (jplayers && !jplayers->IsObject()) { jplayers = nullptr; }

			if (our_positions.empty())
			{
				our_positions = form_positions;
			}
			if (our_positions.size() > static_cast<size_t>(kMaxTeamSwimmers))
			{
				our_positions.resize(static_cast<size_t>(kMaxTeamSwimmers));
			}

			bool default_down = true;
			double default_breath = -1.0;
			if (jplayers)
			{
				if (const JsonValue* jstar = jplayers->Find("*"); jstar && jstar->IsObject())
				{
					if (const JsonValue* jd = jstar->Find("down"); jd && jd->IsBool()) { default_down = jd->b; }
					if (const JsonValue* jb = jstar->Find("breath"); jb && jb->IsNumber()) { default_breath = jb->num; }
				}
			}

			std::string carrier_pos;
			if (const JsonValue* jc = setup->Find("carrier"); jc && jc->IsString()) { carrier_pos = jc->str; }
			std::string opp_carrier_pos;
			if (const JsonValue* joc = setup->Find("opponent_carrier"); joc && joc->IsString()) { opp_carrier_pos = joc->str; }

			for (size_t i = 0; i < our_positions.size(); ++i)
			{
				Swimmer sw;
				sw.id = st.next_swimmer_id++;
				sw.is_opponent = false;
				sw.pos = our_positions[i];
				sw.original_pos = sw.pos;
				sw.down = default_down;
				sw.breath = default_breath;
				// Wall default spread if not explicitly placed.
				sw.u = 0.08;
				sw.v = 0.15 + (our_positions.size() > 1 ? (0.70 * static_cast<double>(i) / static_cast<double>(our_positions.size() - 1)) : 0.35);
				sw.pos_edited = false;

				if (jplayers)
				{
					if (const JsonValue* jp = jplayers->Find(sw.pos); jp && jp->IsObject())
					{
						if (const JsonValue* jd = jp->Find("down"); jd && jd->IsBool()) { sw.down = jd->b; }
						if (const JsonValue* jb = jp->Find("breath"); jb && jb->IsNumber()) { sw.breath = jb->num; }
						double su = sw.u, sv = sw.v;
						bool resolved = false;
						if (const JsonValue* jat = jp->Find("at"))
						{
							resolved = ResolvePointFromBase(*jat, points_obj, st.puck_u, st.puck_v, su, sv);
						}
						else if (const JsonValue* ju = jp->Find("u"); ju && ju->IsNumber())
						{
							if (const JsonValue* jv = jp->Find("v"); jv && jv->IsNumber())
							{
								su = ju->num;
								sv = jv->num;
								resolved = true;
							}
						}
						if (resolved)
						{
							ClampSwimmerUV(su, sv);
							sw.u = su;
							sw.v = sv;
						}
					}
				}
				if (!carrier_pos.empty() && sw.pos == carrier_pos)
				{
					st.carrier_id = sw.id;
				}
				st.swimmers.push_back(std::move(sw));
			}

			// Opponent roster.
			const JsonValue* jopp_players = setup->Find("opponent_players");
			if (jopp_players && !jopp_players->IsObject()) { jopp_players = nullptr; }

			int opp_count = 6;
			if (const JsonValue* joc = setup->Find("opponent_count"); joc && joc->IsNumber())
			{
				opp_count = static_cast<int>(ClampVal(std::round(joc->num), 0, kMaxTeamSwimmers));
			}

			std::vector<std::string> opp_positions;
			if (jopp_players)
			{
				for (const auto& kv : jopp_players->obj)
				{
					if (kv.first != "*" && IsKnownPosition(kv.first))
					{
						opp_positions.push_back(kv.first);
					}
				}
			}
			const std::vector<std::string>& opp_form = FormationPositions("3-3");
			for (const std::string& p : opp_form)
			{
				if (static_cast<int>(opp_positions.size()) >= opp_count) { break; }
				if (std::find(opp_positions.begin(), opp_positions.end(), p) == opp_positions.end())
				{
					opp_positions.push_back(p);
				}
			}
			if (static_cast<int>(opp_positions.size()) > opp_count && opp_count > 0)
			{
				opp_positions.resize(static_cast<size_t>(opp_count));
			}

			for (size_t i = 0; i < opp_positions.size(); ++i)
			{
				Swimmer sw;
				sw.id = st.next_swimmer_id++;
				sw.is_opponent = true;
				sw.pos = opp_positions[i];
				sw.original_pos = sw.pos;
				sw.down = false;
				sw.u = 0.92;
				sw.v = 0.15 + (opp_positions.size() > 1 ? (0.70 * static_cast<double>(i) / static_cast<double>(opp_positions.size() - 1)) : 0.35);
				sw.pos_edited = false;

				if (jopp_players)
				{
					const JsonValue* jp = jopp_players->Find(sw.pos);
					if (!jp) { jp = jopp_players->Find("*"); }
					if (jp && jp->IsObject())
					{
						if (const JsonValue* jd = jp->Find("down"); jd && jd->IsBool()) { sw.down = jd->b; }
						if (const JsonValue* jb = jp->Find("breath"); jb && jb->IsNumber()) { sw.breath = jb->num; }
						double su = sw.u, sv = sw.v;
						bool resolved = false;
						if (const JsonValue* jat = jp->Find("at"))
						{
							resolved = ResolvePointFromBase(*jat, points_obj, st.puck_u, st.puck_v, su, sv);
						}
						else if (const JsonValue* ju = jp->Find("u"); ju && ju->IsNumber())
						{
							if (const JsonValue* jv = jp->Find("v"); jv && jv->IsNumber())
							{
								su = ju->num;
								sv = jv->num;
								resolved = true;
							}
						}
						if (resolved)
						{
							ClampSwimmerUV(su, sv);
							sw.u = su;
							sw.v = sv;
						}
					}
				}
				if (!opp_carrier_pos.empty() && sw.pos == opp_carrier_pos)
				{
					st.carrier_id = sw.id;
				}
				st.swimmers.push_back(std::move(sw));
			}
		}

		// Inspect phase 0 rules for our swimmers to populate UI job indicator without losing custom rules.
		int phase_count = 0;
		const JsonValue* jphases = root.Find("phases");
		if (jphases && jphases->IsArray())
		{
			phase_count = static_cast<int>(jphases->arr.size());
			if (!jphases->arr.empty() && jphases->arr[0].IsObject())
			{
				const JsonValue* jrules = jphases->arr[0].Find("rules");
				if (jrules && jrules->IsObject())
				{
					for (Swimmer& sw : st.swimmers)
					{
						if (sw.is_opponent) { continue; }
						const JsonValue* pr = jrules->Find(sw.pos);
						if (!pr || !pr->IsArray() || pr->arr.empty())
						{
							sw.job = SwimmerJob::Normal;
							continue;
						}
						sw.job = SwimmerJob::Preserved;
						if (pr->arr.size() == 1 && pr->arr[0].IsObject() && !pr->arr[0].Find("when"))
						{
							const JsonValue* jdo = pr->arr[0].Find("do");
							if (jdo && jdo->IsString())
							{
								if (jdo->str == "default") { sw.job = SwimmerJob::Normal; }
								else if (jdo->str == "chase_puck") { sw.job = SwimmerJob::ChasePuck; }
								else if (jdo->str == "wait") { sw.job = SwimmerJob::Hold; }
							}
							else if (jdo && jdo->IsObject())
							{
								if (jdo->Find("hold"))
								{
									sw.job = SwimmerJob::Hold;
								}
								else if (const JsonValue* jgo = jdo->Find("go_to"))
								{
									double tu = sw.target_u, tv = sw.target_v;
									if (ResolvePointFromBase(*jgo, points_obj, st.puck_u, st.puck_v, tu, tv))
									{
										ClampSwimmerUV(tu, tv);
										sw.target_u = tu;
										sw.target_v = tv;
									}
									sw.job = SwimmerJob::GoTo;
								}
							}
						}
						else if (pr->arr.size() == 2 && pr->arr[0].IsObject())
						{
							const JsonValue* jdo0 = pr->arr[0].Find("do");
							if (jdo0 && jdo0->IsObject())
							{
								if (const JsonValue* jcarry = jdo0->Find("carry_to"); jcarry && jcarry->IsString() && jcarry->str == "their_goal")
								{
									sw.job = SwimmerJob::CarryToGoal;
								}
								else if (const JsonValue* jpass = jdo0->Find("pass_to"); jpass && jpass->IsString())
								{
									sw.job = SwimmerJob::PassTo;
									sw.pass_target = jpass->str;
								}
							}
						}
					}
				}
			}
		}

		state_ = std::move(st);
		base_json_ = std::move(root);
		has_base_ = true;
		is_shipped_ = is_shipped;
		source_filename_ = filename;
		loaded_phase_count_ = phase_count;
		undo_stack_.clear();
		drag_active_ = false;
		drag_changed_ = false;
		revision_ = 0;
		clean_revision_ = 0;
		return true;
	}

	bool Editor::ValidateForSave(std::vector<std::string>& out_errors) const
	{
		out_errors.clear();
		if (TrimAscii(state_.name).empty())
		{
			out_errors.push_back("play name cannot be empty");
		}
		if (!IsKnownFormation(state_.formation))
		{
			out_errors.push_back("unknown formation: " + state_.formation);
		}
		if (!IsKnownOpponentsMode(state_.opponents))
		{
			out_errors.push_back("unknown opponents mode: " + state_.opponents);
		}
		if (!IsKnownBreathMode(state_.breath))
		{
			out_errors.push_back("unknown breath mode: " + state_.breath);
		}
		if (state_.referees < kMinReferees || state_.referees > kMaxReferees)
		{
			out_errors.push_back("referees must be 0..3");
		}
		if (state_.seconds < kMinSeconds || state_.seconds > kMaxSeconds)
		{
			out_errors.push_back("seconds must be 10..120");
		}

		const bool untouched_base = has_base_ && !state_.dirty_meta && !state_.dirty_setup && !state_.dirty_phases;
		if (!untouched_base)
		{
			const int ours = CountTeam(false);
			const int opps = CountTeam(true);
			if (ours < kMinTeamSwimmers || ours > kMaxTeamSwimmers)
			{
				out_errors.push_back("attacking side must have 1..6 swimmers");
			}
			if (opps < kMinTeamSwimmers || opps > kMaxTeamSwimmers)
			{
				out_errors.push_back("defending side must have 1..6 swimmers");
			}
		}

		const std::vector<std::string>& valid_our = FormationPositions(state_.formation);
		std::set<std::string> seen_our;
		std::set<std::string> seen_opp;
		for (const Swimmer& sw : state_.swimmers)
		{
			if (!sw.is_opponent)
			{
				if (std::find(valid_our.begin(), valid_our.end(), sw.pos) == valid_our.end())
				{
					out_errors.push_back("position " + sw.pos + " is not in formation " + state_.formation);
				}
				if (!seen_our.insert(sw.pos).second)
				{
					out_errors.push_back("duplicate attacking position: " + sw.pos);
				}
			}
			else
			{
				if (!IsKnownPosition(sw.pos))
				{
					out_errors.push_back("unknown opponent position: " + sw.pos);
				}
				if (!seen_opp.insert(sw.pos).second)
				{
					out_errors.push_back("duplicate opponent position: " + sw.pos);
				}
			}
		}
		return out_errors.empty();
	}

	bool Editor::SaveToJson(std::string& out_json, std::string& out_error) const
	{
		out_error.clear();
		std::vector<std::string> errs;
		if (!ValidateForSave(errs))
		{
			out_error = errs.front();
			return false;
		}

		// Lossless fast-path: untouched loaded play emits base_json_ verbatim.
		if (has_base_ && !state_.dirty_meta && !state_.dirty_setup && !state_.dirty_phases)
		{
			out_json = SerializeJson(base_json_, true);
			return true;
		}

		JsonValue root = has_base_ ? base_json_ : JsonValue::MakeObject();

		if (!has_base_ || state_.dirty_meta)
		{
			root.Set("name", JsonValue::MakeString(state_.name));
			if (!root.Find("version")) { root.Set("version", JsonValue::MakeInt(1)); }
			const std::string desc = state_.description.empty()
				? ("Custom scenario: " + state_.name)
				: state_.description;
			root.Set("description", JsonValue::MakeString(desc));
			if (!has_base_ || state_.team_changed)
			{
				root.Set("team", JsonValue::MakeString(state_.attacking_black ? "Black" : "White"));
			}
			else if (!root.Find("team"))
			{
				root.Set("team", JsonValue::MakeString(state_.team_spec));
			}
			root.Set("formation", JsonValue::MakeString(state_.formation));
		}

		if (!has_base_ || state_.dirty_setup)
		{
			JsonValue setup = JsonValue::MakeObject();
			if (const JsonValue* old_setup = root.Find("setup"); old_setup && old_setup->IsObject())
			{
				setup = *old_setup;
			}
			if (!state_.kickoff)
			{
				setup.Erase("kickoff");
			}

			if (!has_base_ || state_.puck_edited || !setup.Find("puck"))
			{
				setup.Set("puck", MakePitchPointJson(state_.puck_u, state_.puck_v));
			}

			setup.Erase("carrier");
			setup.Erase("opponent_carrier");
			if (const Swimmer* carrier = FindSwimmer(state_.carrier_id))
			{
				if (!carrier->is_opponent)
				{
					setup.Set("carrier", JsonValue::MakeString(carrier->pos));
				}
				else
				{
					setup.Set("opponent_carrier", JsonValue::MakeString(carrier->pos));
				}
			}

			const JsonValue* old_players = setup.Find("players");
			JsonValue players_obj = JsonValue::MakeObject();
			JsonValue roster_arr = JsonValue::MakeArray();
			int our_count = 0;
			for (const Swimmer& sw : state_.swimmers)
			{
				if (sw.is_opponent) { continue; }
				++our_count;
				roster_arr.arr.push_back(JsonValue::MakeString(sw.pos));

				JsonValue ps = JsonValue::MakeObject();
				const JsonValue* old_entry = (old_players && old_players->IsObject() && !sw.original_pos.empty())
					? old_players->Find(sw.original_pos)
					: nullptr;
				if (old_entry && old_entry->IsObject() && !sw.pos_edited)
				{
					ps = *old_entry;
				}
				else
				{
					ps.Set("at", MakePitchPointJson(sw.u, sw.v));
				}
				ps.Set("down", JsonValue::MakeBool(sw.down));
				if (sw.breath >= 0.0 && sw.breath <= 1.0)
				{
					ps.Set("breath", JsonValue::MakeNumber(Round4(sw.breath)));
				}
				players_obj.Set(sw.pos, std::move(ps));
			}
			if (old_players && old_players->IsObject())
			{
				if (const JsonValue* jstar = old_players->Find("*"))
				{
					players_obj.Set("*", *jstar);
				}
			}
			setup.Set("players", std::move(players_obj));

			if (our_count < kMaxTeamSwimmers)
			{
				setup.Set("roster", std::move(roster_arr));
			}
			else
			{
				setup.Erase("roster");
			}

			const JsonValue* old_opp = setup.Find("opponent_players");
			JsonValue opp_obj = JsonValue::MakeObject();
			int opp_count = 0;
			for (const Swimmer& sw : state_.swimmers)
			{
				if (!sw.is_opponent) { continue; }
				++opp_count;
				JsonValue ps = JsonValue::MakeObject();
				const JsonValue* old_entry = (old_opp && old_opp->IsObject() && !sw.original_pos.empty())
					? old_opp->Find(sw.original_pos)
					: nullptr;
				if (old_entry && old_entry->IsObject() && !sw.pos_edited)
				{
					ps = *old_entry;
				}
				else
				{
					ps.Set("at", MakePitchPointJson(sw.u, sw.v));
				}
				ps.Set("down", JsonValue::MakeBool(sw.down));
				if (sw.breath >= 0.0 && sw.breath <= 1.0)
				{
					ps.Set("breath", JsonValue::MakeNumber(Round4(sw.breath)));
				}
				opp_obj.Set(sw.pos, std::move(ps));
			}
			setup.Set("opponent_players", std::move(opp_obj));
			setup.Set("opponent_count", JsonValue::MakeInt(opp_count));

			setup.Set("opponents", JsonValue::MakeString(state_.opponents));
			setup.Set("breath", JsonValue::MakeString(state_.breath));
			setup.Set("referees", JsonValue::MakeInt(state_.referees));
			setup.Set("seed", JsonValue::MakeInt(state_.seed));
			setup.Set("seconds", JsonValue::MakeInt(state_.seconds));

			root.Set("setup", std::move(setup));
		}

		if (!has_base_ || state_.dirty_phases)
		{
			bool any_non_normal_job = false;
			bool any_job_edited = false;
			for (const Swimmer& sw : state_.swimmers)
			{
				if (sw.is_opponent) { continue; }
				if (sw.job != SwimmerJob::Normal) { any_non_normal_job = true; }
				if (sw.job_edited) { any_job_edited = true; }
			}

			JsonValue* existing_phases = root.Find("phases");
			if (existing_phases && existing_phases->IsArray() && !existing_phases->arr.empty())
			{
				if (any_job_edited && existing_phases->arr[0].IsObject())
				{
					JsonValue& p0 = existing_phases->arr[0];
					JsonValue rules = JsonValue::MakeObject();
					if (const JsonValue* old_rules = p0.Find("rules"); old_rules && old_rules->IsObject())
					{
						rules = *old_rules;
					}
					for (const Swimmer& sw : state_.swimmers)
					{
						if (sw.is_opponent || !sw.job_edited) { continue; }
						if (sw.job == SwimmerJob::Normal)
						{
							rules.Erase(sw.pos);
						}
						else
						{
							rules.Set(sw.pos, BuildJobRulesJson(sw));
						}
					}
					p0.Set("rules", std::move(rules));
				}
			}
			else if (any_non_normal_job)
			{
				JsonValue phases = JsonValue::MakeArray();

				JsonValue p0 = JsonValue::MakeObject();
				p0.Set("id", JsonValue::MakeString("play"));
				p0.Set("caption", JsonValue::MakeString(state_.description.empty() ? state_.name : state_.description));
				JsonValue rules = JsonValue::MakeObject();
				for (const Swimmer& sw : state_.swimmers)
				{
					if (sw.is_opponent || sw.job == SwimmerJob::Normal) { continue; }
					rules.Set(sw.pos, BuildJobRulesJson(sw));
				}
				JsonValue star = JsonValue::MakeArray();
				{
					JsonValue def = JsonValue::MakeObject();
					def.Set("do", JsonValue::MakeString("default"));
					star.arr.push_back(std::move(def));
				}
				rules.Set("*", std::move(star));
				p0.Set("rules", std::move(rules));

				JsonValue next_arr = JsonValue::MakeArray();
				{
					JsonValue tr = JsonValue::MakeObject();
					tr.Set("to", JsonValue::MakeString("end"));
					tr.Set("when", JsonValue::MakeString("event.goal"));
					next_arr.arr.push_back(std::move(tr));
				}
				p0.Set("next", std::move(next_arr));
				phases.arr.push_back(std::move(p0));

				JsonValue p1 = JsonValue::MakeObject();
				p1.Set("id", JsonValue::MakeString("end"));
				p1.Set("caption", JsonValue::MakeString("Goal"));
				p1.Set("terminal", JsonValue::MakeBool(true));
				phases.arr.push_back(std::move(p1));

				root.Set("phases", std::move(phases));
			}
			else if (!root.Find("phases"))
			{
				root.Set("phases", JsonValue::MakeArray());
			}
		}

		out_json = SerializeJson(root, true);
		return true;
	}

	void Editor::PushUndo()
	{
		PushUndoSnapshot(state_);
	}

	void Editor::PushUndoSnapshot(const State& snap)
	{
		undo_stack_.push_back(snap);
		if (undo_stack_.size() > kMaxUndoDepth)
		{
			undo_stack_.erase(undo_stack_.begin());
		}
		++revision_;
	}

	bool Editor::Undo()
	{
		if (undo_stack_.empty()) { return false; }
		state_ = std::move(undo_stack_.back());
		undo_stack_.pop_back();
		++revision_;
		drag_active_ = false;
		drag_changed_ = false;
		return true;
	}

	void Editor::MarkSaved(const std::string& filename)
	{
		source_filename_ = filename;
		is_shipped_ = false;
		clean_revision_ = revision_;
	}

	const Swimmer* Editor::FindSwimmer(int id) const
	{
		for (const Swimmer& sw : state_.swimmers)
		{
			if (sw.id == id) { return &sw; }
		}
		return nullptr;
	}

	Swimmer* Editor::FindSwimmer(int id)
	{
		for (Swimmer& sw : state_.swimmers)
		{
			if (sw.id == id) { return &sw; }
		}
		return nullptr;
	}

	int Editor::CountTeam(bool is_opponent) const
	{
		int n = 0;
		for (const Swimmer& sw : state_.swimmers)
		{
			if (sw.is_opponent == is_opponent) { ++n; }
		}
		return n;
	}

	std::string Editor::PickNextFreePosition(bool is_opponent) const
	{
		const std::vector<std::string>& list = FormationPositions(is_opponent ? "3-3" : state_.formation);
		for (const std::string& p : list)
		{
			bool used = false;
			for (const Swimmer& sw : state_.swimmers)
			{
				if (sw.is_opponent == is_opponent && sw.pos == p)
				{
					used = true;
					break;
				}
			}
			if (!used) { return p; }
		}
		return list.front();
	}

	std::string Editor::PickDefaultPassTarget(int swimmer_id) const
	{
		for (const Swimmer& sw : state_.swimmers)
		{
			if (!sw.is_opponent && sw.id != swimmer_id)
			{
				return sw.pos;
			}
		}
		return std::string();
	}

	void Editor::EnsureValidPassTargets()
	{
		for (Swimmer& sw : state_.swimmers)
		{
			if (sw.is_opponent || sw.job != SwimmerJob::PassTo) { continue; }
			bool ok = false;
			for (const Swimmer& other : state_.swimmers)
			{
				if (!other.is_opponent && other.id != sw.id && other.pos == sw.pass_target)
				{
					ok = true;
					break;
				}
			}
			if (!ok)
			{
				sw.pass_target = PickDefaultPassTarget(sw.id);
				if (sw.pass_target.empty())
				{
					sw.job = SwimmerJob::Normal;
				}
			}
		}
	}

	void Editor::ResolveSeparation(int moved_id)
	{
		Swimmer* moved = FindSwimmer(moved_id);
		if (!moved) { return; }
		ClampSwimmerUV(moved->u, moved->v);

		for (int iter = 0; iter < 12; ++iter)
		{
			bool any_overlap = false;
			double mx = 0.0, my = 0.0;
			UVToWorld(moved->u, moved->v, state_.attacking_black, mx, my, court_);

			for (const Swimmer& other : state_.swimmers)
			{
				if (other.id == moved_id) { continue; }
				double ox = 0.0, oy = 0.0;
				UVToWorld(other.u, other.v, state_.attacking_black, ox, oy, court_);
				double dx = mx - ox;
				double dy = my - oy;
				double dist = std::hypot(dx, dy);
				if (dist < kMinSwimmerSeparationCm)
				{
					any_overlap = true;
					if (dist < 1e-3)
					{
						dx = (moved->is_opponent ? 1.0 : -1.0);
						dy = 0.35;
						dist = std::hypot(dx, dy);
					}
					const double push = (kMinSwimmerSeparationCm - dist) + 1.0;
					mx += (dx / dist) * push;
					my += (dy / dist) * push;
					WorldToUV(mx, my, state_.attacking_black, moved->u, moved->v, court_);
					ClampSwimmerUV(moved->u, moved->v);
					UVToWorld(moved->u, moved->v, state_.attacking_black, mx, my, court_);
				}
			}
			if (!any_overlap) { break; }
		}
	}

	int Editor::AddSwimmer(bool is_opponent, double u, double v)
	{
		if (CountTeam(is_opponent) >= kMaxTeamSwimmers) { return -1; }
		PushUndo();

		Swimmer sw;
		sw.id = state_.next_swimmer_id++;
		sw.is_opponent = is_opponent;
		sw.pos = PickNextFreePosition(is_opponent);
		sw.u = u;
		sw.v = v;
		ClampSwimmerUV(sw.u, sw.v);
		sw.down = true;
		sw.pos_edited = true;
		state_.swimmers.push_back(sw);
		state_.selected_id = sw.id;
		state_.kickoff = false;
		state_.dirty_setup = true;
		ResolveSeparation(sw.id);
		return sw.id;
	}

	bool Editor::RemoveSwimmer(int id)
	{
		const Swimmer* target = FindSwimmer(id);
		if (!target) { return false; }
		if (CountTeam(target->is_opponent) <= kMinTeamSwimmers) { return false; }

		PushUndo();
		for (auto it = state_.swimmers.begin(); it != state_.swimmers.end(); ++it)
		{
			if (it->id == id)
			{
				state_.swimmers.erase(it);
				break;
			}
		}
		if (state_.carrier_id == id) { state_.carrier_id = -1; }
		if (state_.selected_id == id) { state_.selected_id = -1; }
		state_.dirty_setup = true;
		EnsureValidPassTargets();
		return true;
	}

	bool Editor::MoveSwimmer(int id, double u, double v)
	{
		if (!FindSwimmer(id)) { return false; }
		PushUndo();
		return MoveSwimmerPreview(id, u, v);
	}

	bool Editor::MovePuck(double u, double v)
	{
		PushUndo();
		return MovePuckPreview(u, v);
	}

	void Editor::BeginDrag()
	{
		drag_start_state_ = state_;
		drag_active_ = true;
		drag_changed_ = false;
	}

	bool Editor::MoveSwimmerPreview(int id, double u, double v)
	{
		Swimmer* sw = FindSwimmer(id);
		if (!sw) { return false; }
		ClampSwimmerUV(u, v);
		sw->u = u;
		sw->v = v;
		sw->pos_edited = true;
		state_.kickoff = false;
		state_.dirty_setup = true;
		ResolveSeparation(id);
		if (state_.carrier_id == id)
		{
			double pu = sw->u + (sw->is_opponent ? -0.02 : 0.02);
			double pv = sw->v;
			ClampPuckUV(pu, pv);
			state_.puck_u = pu;
			state_.puck_v = pv;
			state_.puck_edited = true;
		}
		if (drag_active_) { drag_changed_ = true; }
		return true;
	}

	bool Editor::MovePuckPreview(double u, double v)
	{
		ClampPuckUV(u, v);
		state_.puck_u = u;
		state_.puck_v = v;
		state_.puck_edited = true;
		state_.carrier_id = -1;
		state_.kickoff = false;
		state_.dirty_setup = true;
		if (drag_active_) { drag_changed_ = true; }
		return true;
	}

	void Editor::EndDrag(bool commit)
	{
		if (!drag_active_) { return; }
		drag_active_ = false;
		if (!commit)
		{
			state_ = std::move(drag_start_state_);
			drag_changed_ = false;
			return;
		}
		if (drag_changed_)
		{
			PushUndoSnapshot(drag_start_state_);
		}
		drag_changed_ = false;
	}

	bool Editor::SetSwimmerPosition(int id, const std::string& pos)
	{
		Swimmer* sw = FindSwimmer(id);
		if (!sw) { return false; }
		const std::vector<std::string>& valid = FormationPositions(sw->is_opponent ? "3-3" : state_.formation);
		if (std::find(valid.begin(), valid.end(), pos) == valid.end()) { return false; }
		if (sw->pos == pos) { return true; }

		PushUndo();
		const std::string old_pos = sw->pos;
		for (Swimmer& other : state_.swimmers)
		{
			if (other.id != id && other.is_opponent == sw->is_opponent && other.pos == pos)
			{
				other.pos = old_pos;
				break;
			}
		}
		sw->pos = pos;
		state_.dirty_setup = true;
		EnsureValidPassTargets();
		return true;
	}

	bool Editor::CycleSwimmerPosition(int id, int delta)
	{
		const Swimmer* sw = FindSwimmer(id);
		if (!sw) { return false; }
		const std::vector<std::string>& valid = FormationPositions(sw->is_opponent ? "3-3" : state_.formation);
		if (valid.empty()) { return false; }
		size_t idx = 0;
		for (size_t i = 0; i < valid.size(); ++i)
		{
			if (valid[i] == sw->pos) { idx = i; break; }
		}
		const int n = static_cast<int>(valid.size());
		const int next = ((static_cast<int>(idx) + delta) % n + n) % n;
		return SetSwimmerPosition(id, valid[static_cast<size_t>(next)]);
	}

	bool Editor::SetSwimmerDown(int id, bool down)
	{
		Swimmer* sw = FindSwimmer(id);
		if (!sw || sw->down == down) { return sw != nullptr; }
		PushUndo();
		sw->down = down;
		if (!down && state_.carrier_id == id)
		{
			state_.carrier_id = -1;
		}
		state_.kickoff = false;
		state_.dirty_setup = true;
		return true;
	}

	bool Editor::SetCarrier(int id)
	{
		if (id >= 0 && !FindSwimmer(id)) { return false; }
		if (state_.carrier_id == id) { return true; }
		PushUndo();
		state_.carrier_id = id;
		if (Swimmer* sw = FindSwimmer(id))
		{
			sw->down = true;
			double pu = sw->u + (sw->is_opponent ? -0.02 : 0.02);
			double pv = sw->v;
			ClampPuckUV(pu, pv);
			state_.puck_u = pu;
			state_.puck_v = pv;
			state_.puck_edited = true;
		}
		state_.kickoff = false;
		state_.dirty_setup = true;
		return true;
	}

	bool Editor::SetSwimmerJob(int id, SwimmerJob job)
	{
		Swimmer* sw = FindSwimmer(id);
		if (!sw || sw->is_opponent) { return false; }
		if (job == SwimmerJob::PassTo && CountTeam(false) < 2) { return false; }
		PushUndo();
		sw->job = job;
		sw->job_edited = true;
		if (job == SwimmerJob::PassTo && sw->pass_target.empty())
		{
			sw->pass_target = PickDefaultPassTarget(id);
		}
		state_.dirty_phases = true;
		return true;
	}

	bool Editor::SetSwimmerJobTarget(int id, double u, double v)
	{
		Swimmer* sw = FindSwimmer(id);
		if (!sw || sw->is_opponent) { return false; }
		PushUndo();
		ClampSwimmerUV(u, v);
		sw->target_u = u;
		sw->target_v = v;
		sw->job = SwimmerJob::GoTo;
		sw->job_edited = true;
		state_.dirty_phases = true;
		return true;
	}

	bool Editor::SetSwimmerPassTarget(int id, const std::string& teammate_pos)
	{
		Swimmer* sw = FindSwimmer(id);
		if (!sw || sw->is_opponent) { return false; }
		bool found = false;
		for (const Swimmer& other : state_.swimmers)
		{
			if (!other.is_opponent && other.id != id && other.pos == teammate_pos)
			{
				found = true;
				break;
			}
		}
		if (!found) { return false; }
		PushUndo();
		sw->pass_target = teammate_pos;
		sw->job = SwimmerJob::PassTo;
		sw->job_edited = true;
		state_.dirty_phases = true;
		return true;
	}

	bool Editor::CycleSwimmerPassTarget(int id, int delta)
	{
		const Swimmer* sw = FindSwimmer(id);
		if (!sw || sw->is_opponent) { return false; }
		std::vector<std::string> mates;
		for (const Swimmer& other : state_.swimmers)
		{
			if (!other.is_opponent && other.id != id) { mates.push_back(other.pos); }
		}
		if (mates.empty()) { return false; }
		int idx = 0;
		for (size_t i = 0; i < mates.size(); ++i)
		{
			if (mates[i] == sw->pass_target) { idx = static_cast<int>(i); break; }
		}
		const int n = static_cast<int>(mates.size());
		const int next = ((idx + delta) % n + n) % n;
		return SetSwimmerPassTarget(id, mates[static_cast<size_t>(next)]);
	}

	void Editor::SetAttackingTeam(bool attacking_black)
	{
		if (state_.attacking_black == attacking_black) { return; }
		PushUndo();
		state_.attacking_black = attacking_black;
		state_.team_spec = attacking_black ? "Black" : "White";
		state_.team_changed = true;
		state_.dirty_meta = true;
	}

	bool Editor::SetFormation(const std::string& formation)
	{
		if (!IsKnownFormation(formation)) { return false; }
		if (state_.formation == formation) { return true; }
		PushUndo();
		state_.formation = formation;
		state_.dirty_meta = true;
		state_.dirty_setup = true;

		const std::vector<std::string>& valid = FormationPositions(formation);
		std::set<std::string> used;
		for (Swimmer& sw : state_.swimmers)
		{
			if (sw.is_opponent) { continue; }
			if (std::find(valid.begin(), valid.end(), sw.pos) != valid.end() && used.find(sw.pos) == used.end())
			{
				used.insert(sw.pos);
			}
			else
			{
				sw.pos.clear();
			}
		}
		for (Swimmer& sw : state_.swimmers)
		{
			if (sw.is_opponent || !sw.pos.empty()) { continue; }
			for (const std::string& p : valid)
			{
				if (used.find(p) == used.end())
				{
					sw.pos = p;
					used.insert(p);
					break;
				}
			}
		}
		EnsureValidPassTargets();
		return true;
	}

	bool Editor::SetOpponentsMode(const std::string& mode)
	{
		if (!IsKnownOpponentsMode(mode)) { return false; }
		if (state_.opponents == mode) { return true; }
		PushUndo();
		state_.opponents = mode;
		state_.dirty_setup = true;
		return true;
	}

	bool Editor::SetBreathMode(const std::string& mode)
	{
		if (!IsKnownBreathMode(mode)) { return false; }
		if (state_.breath == mode) { return true; }
		PushUndo();
		state_.breath = mode;
		state_.dirty_setup = true;
		return true;
	}

	void Editor::SetReferees(int count)
	{
		const int clamped = static_cast<int>(ClampVal(count, kMinReferees, kMaxReferees));
		if (state_.referees == clamped) { return; }
		PushUndo();
		state_.referees = clamped;
		state_.dirty_setup = true;
	}

	void Editor::SetSeconds(int seconds)
	{
		const int clamped = static_cast<int>(ClampVal(seconds, kMinSeconds, kMaxSeconds));
		if (state_.seconds == clamped) { return; }
		PushUndo();
		state_.seconds = clamped;
		state_.dirty_setup = true;
	}

	void Editor::SetName(const std::string& name)
	{
		std::string trimmed = TrimAscii(name);
		if (trimmed.size() > kMaxPlayNameLen) { trimmed.resize(kMaxPlayNameLen); }
		if (trimmed.empty() || state_.name == trimmed) { return; }
		PushUndo();
		state_.name = trimmed;
		state_.dirty_meta = true;
	}

	void Editor::SetDescription(const std::string& desc)
	{
		if (state_.description == desc) { return; }
		PushUndo();
		state_.description = desc;
		state_.dirty_meta = true;
	}
}
