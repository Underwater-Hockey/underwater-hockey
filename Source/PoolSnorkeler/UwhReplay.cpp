// Underwater Hockey - engine-free replay data model, JSON parser/serializer, validator and
// interpolator. See UwhReplay.h and docs/replays.md.
#include "UwhReplay.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <sstream>

namespace UwhReplay
{
	namespace
	{
		// ---- Minimal, strict, non-throwing JSON DOM for engine-free C++17 -----------------------
		struct JVal
		{
			enum class Type { Null, Bool, Number, String, Array, Object };
			Type type = Type::Null;
			bool b = false;
			double num = 0.0;
			std::string str;
			std::vector<JVal> arr;
			std::vector<std::pair<std::string, JVal>> obj;

			const JVal* Find(const char* key) const
			{
				if (type != Type::Object) { return nullptr; }
				for (const auto& kv : obj)
				{
					if (kv.first == key) { return &kv.second; }
				}
				return nullptr;
			}
		};

		class JsonParser
		{
		public:
			explicit JsonParser(const std::string& src) : s(src), pos(0) {}

			bool Parse(JVal& out, std::string& err)
			{
				SkipWs();
				if (!ParseValue(out, 0, err)) { return false; }
				SkipWs();
				if (pos != s.size())
				{
					err = "trailing characters after JSON root";
					return false;
				}
				return true;
			}

		private:
			const std::string& s;
			size_t pos;

			void SkipWs()
			{
				while (pos < s.size())
				{
					const unsigned char c = static_cast<unsigned char>(s[pos]);
					if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { ++pos; }
					else { break; }
				}
			}

			bool ParseValue(JVal& out, int depth, std::string& err)
			{
				if (depth > kMaxJsonDepth)
				{
					err = "JSON nesting too deep";
					return false;
				}
				SkipWs();
				if (pos >= s.size())
				{
					err = "unexpected end of JSON";
					return false;
				}
				const char c = s[pos];
				if (c == '{') { return ParseObject(out, depth + 1, err); }
				if (c == '[') { return ParseArray(out, depth + 1, err); }
				if (c == '"')
				{
					out.type = JVal::Type::String;
					return ParseString(out.str, err);
				}
				if (c == 't')
				{
					if (s.compare(pos, 4, "true") == 0)
					{
						pos += 4;
						out.type = JVal::Type::Bool;
						out.b = true;
						return true;
					}
					err = "invalid token";
					return false;
				}
				if (c == 'f')
				{
					if (s.compare(pos, 5, "false") == 0)
					{
						pos += 5;
						out.type = JVal::Type::Bool;
						out.b = false;
						return true;
					}
					err = "invalid token";
					return false;
				}
				if (c == 'n')
				{
					if (s.compare(pos, 4, "null") == 0)
					{
						pos += 4;
						out.type = JVal::Type::Null;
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

			bool ParseString(std::string& out, std::string& err)
			{
				if (pos >= s.size() || s[pos] != '"')
				{
					err = "expected '\"'";
					return false;
				}
				++pos;
				out.clear();
				while (pos < s.size())
				{
					const unsigned char uc = static_cast<unsigned char>(s[pos++]);
					if (uc == '"') { return true; }
					if (uc < 0x20u)
					{
						err = "unescaped control character in JSON string";
						return false;
					}
					if (uc != '\\')
					{
						out.push_back(static_cast<char>(uc));
						continue;
					}
					if (pos >= s.size())
					{
						err = "unterminated escape in JSON string";
						return false;
					}
					const char esc = s[pos++];
					switch (esc)
					{
					case '"': out.push_back('"'); break;
					case '\\': out.push_back('\\'); break;
					case '/': out.push_back('/'); break;
					case 'b': out.push_back('\b'); break;
					case 'f': out.push_back('\f'); break;
					case 'n': out.push_back('\n'); break;
					case 'r': out.push_back('\r'); break;
					case 't': out.push_back('\t'); break;
					case 'u':
					{
						if (pos + 4 > s.size())
						{
							err = "short \\u escape in JSON string";
							return false;
						}
						unsigned int cp = 0;
						for (int k = 0; k < 4; ++k)
						{
							const char h = s[pos++];
							unsigned int v = 0;
							if (h >= '0' && h <= '9') { v = static_cast<unsigned int>(h - '0'); }
							else if (h >= 'a' && h <= 'f') { v = static_cast<unsigned int>(10 + (h - 'a')); }
							else if (h >= 'A' && h <= 'F') { v = static_cast<unsigned int>(10 + (h - 'A')); }
							else
							{
								err = "invalid hex digit in \\u escape";
								return false;
							}
							cp = (cp << 4) | v;
						}
						if (cp < 0x80u)
						{
							out.push_back(static_cast<char>(cp));
						}
						else if (cp < 0x800u)
						{
							out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
							out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
						}
						else
						{
							out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
							out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
							out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
						}
						break;
					}
					default:
						err = "invalid escape in JSON string";
						return false;
					}
				}
				err = "unterminated JSON string";
				return false;
			}

			bool ParseNumber(JVal& out, std::string& err)
			{
				const size_t start = pos;
				if (s[pos] == '-') { ++pos; }
				if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos])))
				{
					err = "malformed JSON number";
					return false;
				}
				if (s[pos] == '0')
				{
					++pos;
				}
				else
				{
					while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) { ++pos; }
				}
				if (pos < s.size() && s[pos] == '.')
				{
					++pos;
					if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos])))
					{
						err = "malformed JSON fraction";
						return false;
					}
					while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) { ++pos; }
				}
				if (pos < s.size() && (s[pos] == 'e' || s[pos] == 'E'))
				{
					++pos;
					if (pos < s.size() && (s[pos] == '+' || s[pos] == '-')) { ++pos; }
					if (pos >= s.size() || !std::isdigit(static_cast<unsigned char>(s[pos])))
					{
						err = "malformed JSON exponent";
						return false;
					}
					while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) { ++pos; }
				}
				const std::string token = s.substr(start, pos - start);
				char* endp = nullptr;
				const double val = std::strtod(token.c_str(), &endp);
				if (!endp || *endp != '\0' || !std::isfinite(val))
				{
					err = "non-finite JSON number";
					return false;
				}
				out.type = JVal::Type::Number;
				out.num = val;
				return true;
			}

			bool ParseArray(JVal& out, int depth, std::string& err)
			{
				++pos; // '['
				out.type = JVal::Type::Array;
				SkipWs();
				if (pos < s.size() && s[pos] == ']')
				{
					++pos;
					return true;
				}
				while (pos < s.size())
				{
					JVal elem;
					if (!ParseValue(elem, depth, err)) { return false; }
					out.arr.push_back(std::move(elem));
					SkipWs();
					if (pos >= s.size())
					{
						err = "unterminated JSON array";
						return false;
					}
					if (s[pos] == ']') { ++pos; return true; }
					if (s[pos] != ',')
					{
						err = "expected ',' or ']' in JSON array";
						return false;
					}
					++pos;
				}
				err = "unterminated JSON array";
				return false;
			}

			bool ParseObject(JVal& out, int depth, std::string& err)
			{
				++pos; // '{'
				out.type = JVal::Type::Object;
				SkipWs();
				if (pos < s.size() && s[pos] == '}')
				{
					++pos;
					return true;
				}
				while (pos < s.size())
				{
					SkipWs();
					std::string key;
					if (!ParseString(key, err)) { return false; }
					SkipWs();
					if (pos >= s.size() || s[pos] != ':')
					{
						err = "expected ':' after JSON key";
						return false;
					}
					++pos;
					JVal val;
					if (!ParseValue(val, depth, err)) { return false; }
					out.obj.emplace_back(std::move(key), std::move(val));
					SkipWs();
					if (pos >= s.size())
					{
						err = "unterminated JSON object";
						return false;
					}
					if (s[pos] == '}') { ++pos; return true; }
					if (s[pos] != ',')
					{
						err = "expected ',' or '}' in JSON object";
						return false;
					}
					++pos;
				}
				err = "unterminated JSON object";
				return false;
			}
		};

		bool ReadNum(const JVal* v, double& out)
		{
			if (!v || v->type != JVal::Type::Number || !std::isfinite(v->num)) { return false; }
			out = v->num;
			return true;
		}

		bool ReadInt(const JVal* v, int32_t& out)
		{
			double d = 0.0;
			if (!ReadNum(v, d)) { return false; }
			if (d < -2147483648.0 || d > 2147483647.0) { return false; }
			out = static_cast<int32_t>(std::llround(d));
			return true;
		}

		bool ReadStr(const JVal* v, std::string& out)
		{
			if (!v || v->type != JVal::Type::String) { return false; }
			out = v->str;
			return true;
		}

		bool ReadBool(const JVal* v, bool& out)
		{
			if (!v) { return false; }
			if (v->type == JVal::Type::Bool) { out = v->b; return true; }
			if (v->type == JVal::Type::Number && std::isfinite(v->num)) { out = (v->num != 0.0); return true; }
			return false;
		}

		double Vec3DistSq(const Vec3& a, const Vec3& b)
		{
			const double dx = b.x - a.x;
			const double dy = b.y - a.y;
			const double dz = b.z - a.z;
			return dx * dx + dy * dy + dz * dz;
		}

		double TeamDefaultYaw(const std::string& team)
		{
			if (team == "BLACK" || team == "Black" || team == "black") { return 180.0; }
			return 0.0;
		}

		int32_t InferLegacySignal(const std::string& team, const std::string& phase)
		{
			if (team != "REF") { return 0; }
			if (phase == "Ready") { return 1; }
			if (phase == "GoalSignal") { return 3; }
			return 0;
		}

		void AppendJsonEscaped(std::string& out, const std::string& s)
		{
			out.push_back('"');
			for (unsigned char c : s)
			{
				switch (c)
				{
				case '"': out += "\\\""; break;
				case '\\': out += "\\\\"; break;
				case '\b': out += "\\b"; break;
				case '\f': out += "\\f"; break;
				case '\n': out += "\\n"; break;
				case '\r': out += "\\r"; break;
				case '\t': out += "\\t"; break;
				default:
					if (c < 0x20u)
					{
						char buf[8];
						std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
						out += buf;
					}
					else
					{
						out.push_back(static_cast<char>(c));
					}
					break;
				}
			}
			out.push_back('"');
		}

		void AppendFixed(std::string& out, double val, int decimals)
		{
			if (!std::isfinite(val)) { val = 0.0; }
			char buf[64];
			std::snprintf(buf, sizeof(buf), "%.*f", decimals, val);
			std::string tmp(buf);
			if (decimals > 0)
			{
				while (!tmp.empty() && tmp.back() == '0') { tmp.pop_back(); }
				if (!tmp.empty() && tmp.back() == '.') { tmp.pop_back(); }
			}
			if (tmp == "-0") { tmp = "0"; }
			out += tmp;
		}
	} // namespace

	// ---- Angles ---------------------------------------------------------------------------------
	double NormalizeAngleDeg(double deg)
	{
		if (!std::isfinite(deg)) { return 0.0; }
		double a = std::fmod(deg, 360.0);
		if (a > 180.0) { a -= 360.0; }
		if (a <= -180.0) { a += 360.0; }
		return a;
	}

	double ShortestAngleDeltaDeg(double from_deg, double to_deg)
	{
		return NormalizeAngleDeg(to_deg - from_deg);
	}

	double LerpAngleDeg(double from_deg, double to_deg, double alpha)
	{
		const double clamped = std::clamp(alpha, 0.0, 1.0);
		return NormalizeAngleDeg(from_deg + ShortestAngleDeltaDeg(from_deg, to_deg) * clamped);
	}

	// ---- Filename safety & retention ------------------------------------------------------------
	bool IsSafeReplayFilename(const std::string& filename)
	{
		if (filename.empty() || filename.size() > 128) { return false; }
		if (filename[0] == '.') { return false; }
		if (filename.size() < 6 || filename.compare(filename.size() - 5, 5, ".json") != 0)
		{
			return false;
		}
		if (filename.find("..") != std::string::npos) { return false; }
		for (unsigned char c : filename)
		{
			if (c < 0x20u || c == 0x7Fu) { return false; }
			if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?'
				|| c == '"' || c == '<' || c == '>' || c == '|')
			{
				return false;
			}
		}
		return true;
	}

	bool IsOwnedReplayFilename(const std::string& filename)
	{
		if (!IsSafeReplayFilename(filename)) { return false; }
		const std::string prefix(kOwnedFilePrefix);
		return filename.size() > prefix.size() + 5
			&& filename.compare(0, prefix.size(), prefix) == 0;
	}

	std::vector<std::string> PlanRetentionPrune(const std::vector<ReplayFileEntry>& entries, size_t max_keep)
	{
		std::vector<ReplayFileEntry> owned;
		for (const auto& e : entries)
		{
			if (IsOwnedReplayFilename(e.filename))
			{
				owned.push_back(e);
			}
		}
		if (owned.size() <= max_keep) { return {}; }

		std::sort(owned.begin(), owned.end(), [](const ReplayFileEntry& a, const ReplayFileEntry& b)
		{
			if (a.mtime_epoch != b.mtime_epoch) { return a.mtime_epoch > b.mtime_epoch; }
			return a.filename > b.filename;
		});

		std::vector<std::string> to_remove;
		for (size_t i = max_keep; i < owned.size(); ++i)
		{
			to_remove.push_back(owned[i].filename);
		}
		return to_remove;
	}

	// ---- Legacy description ---------------------------------------------------------------------
	std::string DescribeMissingFields(uint32_t missing_bits)
	{
		if (missing_bits == Missing_None) { return {}; }
		std::vector<const char*> parts;
		if (missing_bits & Missing_Yaw) { parts.push_back("body yaw"); }
		if (missing_bits & Missing_Tilt) { parts.push_back("body tilt"); }
		if (missing_bits & Missing_PuckRot) { parts.push_back("puck rotation"); }
		if (missing_bits & Missing_Signal) { parts.push_back("referee signals"); }
		if (missing_bits & Missing_Anim) { parts.push_back("stick/flick animation"); }
		if (missing_bits & Missing_Venue) { parts.push_back("venue"); }
		if (parts.empty()) { return {}; }
		std::string out = "Legacy run file (inferred: ";
		for (size_t i = 0; i < parts.size(); ++i)
		{
			if (i > 0) { out += ", "; }
			out += parts[i];
		}
		out += ")";
		return out;
	}

	// ---- Parse & Validate -----------------------------------------------------------------------
	bool ReadColor3(const JVal* v, Color3& out)
	{
		if (!v || v->type != JVal::Type::Array || v->arr.size() < 3) { return false; }
		return ReadNum(&v->arr[0], out.r) && ReadNum(&v->arr[1], out.g) && ReadNum(&v->arr[2], out.b);
	}

	void AppendColor3(std::string& out, const char* key, const Color3& c)
	{
		out += ",\"";
		out += key;
		out += "\":[";
		AppendFixed(out, c.r, 3);
		out.push_back(',');
		AppendFixed(out, c.g, 3);
		out.push_back(',');
		AppendFixed(out, c.b, 3);
		out.push_back(']');
	}

	int32_t PhaseToCode(const std::string& phase)
	{
		if (phase == "Playing" || phase.empty()) { return 0; }
		if (phase == "GoalSignal") { return 1; }
		if (phase == "PuckReturn") { return 2; }
		if (phase == "Ready") { return 3; }
		return -1;
	}

	std::string CodeToPhase(int32_t code)
	{
		switch (code)
		{
		case 0: return "Playing";
		case 1: return "GoalSignal";
		case 2: return "PuckReturn";
		case 3: return "Ready";
		default: return "Playing";
		}
	}

	bool ParseReplayHeaderPrefix(const std::string& prefix_text, ReplayHeader& out_header, std::string& out_error)
	{
		out_header = ReplayHeader{};
		out_error.clear();
		if (prefix_text.empty())
		{
			out_error = "empty replay file";
			return false;
		}

		size_t pos = 0;
		auto skip_ws = [&]() {
			while (pos < prefix_text.size() && (prefix_text[pos] == ' ' || prefix_text[pos] == '\t' || prefix_text[pos] == '\r' || prefix_text[pos] == '\n'))
			{
				++pos;
			}
		};
		skip_ws();
		if (pos >= prefix_text.size() || prefix_text[pos] != '{')
		{
			out_error = "replay root must be a JSON object";
			return false;
		}
		++pos;

		bool saw_version = false;
		bool saw_header_field = false;
		for (;;)
		{
			skip_ws();
			if (pos >= prefix_text.size() || prefix_text[pos] == '}') { break; }
			if (prefix_text[pos] == ',') { ++pos; skip_ws(); }
			if (pos >= prefix_text.size() || prefix_text[pos] != '"')
			{
				out_error = "malformed header key";
				return false;
			}

			++pos;
			std::string key;
			bool key_closed = false;
			while (pos < prefix_text.size())
			{
				const char c = prefix_text[pos++];
				if (c == '\\' && pos < prefix_text.size()) { key.push_back(prefix_text[pos++]); continue; }
				if (c == '"') { key_closed = true; break; }
				key.push_back(c);
			}
			if (!key_closed) { break; }

			skip_ws();
			if (pos >= prefix_text.size() || prefix_text[pos] != ':')
			{
				out_error = "expected ':' after header key";
				return false;
			}
			++pos;
			skip_ws();
			if (pos >= prefix_text.size()) { break; }

			if (key == "roster" || key == "events" || key == "rows" || key == "r")
			{
				break;
			}

			const size_t val_start = pos;
			int depth = 0;
			bool in_str = false;
			bool val_complete = false;
			while (pos < prefix_text.size())
			{
				const char c = prefix_text[pos];
				if (in_str)
				{
					if (c == '\\' && pos + 1 < prefix_text.size()) { pos += 2; continue; }
					if (c == '"') { in_str = false; }
					++pos;
					continue;
				}
				if (c == '"') { in_str = true; ++pos; continue; }
				if (c == '{' || c == '[') { ++depth; ++pos; continue; }
				if (c == '}' || c == ']')
				{
					if (depth == 0) { val_complete = true; break; }
					--depth;
					++pos;
					if (depth == 0) { val_complete = true; break; }
					continue;
				}
				if (c == ',' && depth == 0) { val_complete = true; break; }
				++pos;
			}
			if (!val_complete) { break; }

			const std::string val_slice = prefix_text.substr(val_start, pos - val_start);
			JVal v;
			std::string verr;
			JsonParser vp(val_slice);
			if (!vp.Parse(v, verr))
			{
				out_error = verr;
				return false;
			}

			if (key == "format_version")
			{
				int32_t fv = 0;
				if (!ReadInt(&v, fv) || fv < 1 || fv > kFormatVersion)
				{
					out_error = "unsupported replay format_version";
					return false;
				}
				out_header.format_version = fv;
				saw_version = true;
			}
			else if (key == "name") { ReadStr(&v, out_header.name); saw_header_field = true; }
			else if (key == "date") { ReadStr(&v, out_header.date); saw_header_field = true; }
			else if (key == "mode") { ReadStr(&v, out_header.mode); saw_header_field = true; }
			else if (key == "setup") { ReadStr(&v, out_header.setup); saw_header_field = true; }
			else if (key == "venue") { ReadStr(&v, out_header.venue); }
			else if (key == "court") { ReadStr(&v, out_header.court); }
			else if (key == "pool") { ReadStr(&v, out_header.pool); }
			else if (key == "teams" && v.type == JVal::Type::Object)
			{
				ReadStr(v.Find("white"), out_header.team_white);
				ReadStr(v.Find("black"), out_header.team_black);
			}
			else if (key == "score" && v.type == JVal::Type::Array && v.arr.size() >= 2)
			{
				ReadInt(&v.arr[0], out_header.score_white);
				ReadInt(&v.arr[1], out_header.score_black);
				saw_header_field = true;
			}
			else if (key == "duration") { ReadNum(&v, out_header.duration); saw_header_field = true; }
			else if (key == "sample_hz") { double hz = 0.0; if (ReadNum(&v, hz) && hz > 0.0) { out_header.sample_hz = hz; } }
			else if (key == "truncated") { ReadBool(&v, out_header.truncated); }
			else if (key == "dropped_rows") { ReadInt(&v, out_header.dropped_rows); }
		}

		if (!saw_version || !saw_header_field)
		{
			out_error = "missing leading replay header";
			return false;
		}
		if (out_header.venue.empty()) { out_header.venue = "outdoor"; }
		if (out_header.court.empty()) { out_header.court = "standard"; }
		if (out_header.pool.empty()) { out_header.pool = "50m"; }
		if (out_header.mode.empty()) { out_header.mode = "live"; }
		return true;
	}

	bool ParseReplayJson(const std::string& json_text, ReplayData& out, std::string& out_error)
	{
		out = ReplayData{};
		out_error.clear();

		if (json_text.empty())
		{
			out_error = "empty replay file";
			return false;
		}
		if (json_text.size() > kMaxJsonBytes)
		{
			out_error = "replay file exceeds maximum size";
			return false;
		}

		JVal root;
		JsonParser parser(json_text);
		if (!parser.Parse(root, out_error))
		{
			return false;
		}
		if (root.type != JVal::Type::Object)
		{
			out_error = "replay root must be a JSON object";
			return false;
		}

		int32_t ver = 0;
		if (const JVal* fv = root.Find("format_version"))
		{
			if (!ReadInt(fv, ver) || ver < 0)
			{
				out_error = "invalid format_version";
				return false;
			}
			if (ver > kFormatVersion)
			{
				out_error = "unsupported replay format_version " + std::to_string(ver);
				return false;
			}
		}
		else
		{
			out.missing_fields |= Missing_FormatVersion;
		}
		out.header.format_version = ver;

		const JVal* compact_rows_val = root.Find("r");
		const JVal* rows_val = root.Find("rows");
		const bool b_compact = (compact_rows_val && compact_rows_val->type == JVal::Type::Array);
		if (!b_compact && (!rows_val || rows_val->type != JVal::Type::Array))
		{
			out_error = "missing or invalid 'rows' array (not a replay file)";
			return false;
		}
		if (b_compact ? compact_rows_val->arr.empty() : rows_val->arr.empty())
		{
			out_error = "replay contains no rows";
			return false;
		}

		ReadStr(root.Find("name"), out.header.name);
		ReadStr(root.Find("date"), out.header.date);
		ReadStr(root.Find("mode"), out.header.mode);
		ReadStr(root.Find("setup"), out.header.setup);
		if (!ReadStr(root.Find("venue"), out.header.venue) || out.header.venue.empty())
		{
			out.header.venue = "outdoor";
			out.missing_fields |= Missing_Venue;
		}
		if (!ReadStr(root.Find("court"), out.header.court) || out.header.court.empty())
		{
			out.header.court = "standard";
		}
		if (!ReadStr(root.Find("pool"), out.header.pool) || out.header.pool.empty())
		{
			out.header.pool = "50m";
		}
		if (const JVal* teams = root.Find("teams"))
		{
			if (teams->type == JVal::Type::Object)
			{
				ReadStr(teams->Find("white"), out.header.team_white);
				ReadStr(teams->Find("black"), out.header.team_black);
			}
		}
		if (const JVal* shz = root.Find("sample_hz"))
		{
			double v = 0.0;
			if (ReadNum(shz, v) && v > 0.0) { out.header.sample_hz = v; }
		}
		if (out.header.mode.empty())
		{
			out.header.mode = (root.Find("spec") != nullptr) ? "sim" : "live";
		}
		ReadBool(root.Find("truncated"), out.header.truncated);
		ReadInt(root.Find("dropped_rows"), out.header.dropped_rows);

		if (const JVal* roster_val = root.Find("roster"))
		{
			if (roster_val->type == JVal::Type::Array)
			{
				for (const JVal& rv : roster_val->arr)
				{
					if (rv.type != JVal::Type::Object) { continue; }
					RosterEntry re;
					if (!ReadStr(rv.Find("n"), re.name) || re.name.empty()) { continue; }
					ReadStr(rv.Find("team"), re.team);
					ReadStr(rv.Find("body"), re.body);
					ReadStr(rv.Find("hand"), re.hand);
					ReadStr(rv.Find("pos"), re.pos);
					ReadBool(rv.Find("ai"), re.ai);
					if (const JVal* cap = rv.Find("cap"))
					{
						if (cap->type == JVal::Type::Array && cap->arr.size() >= 3)
						{
							double r = 0.0, g = 0.0, b = 0.0;
							if (ReadNum(&cap->arr[0], r) && ReadNum(&cap->arr[1], g) && ReadNum(&cap->arr[2], b))
							{
								re.has_cap = true;
								re.cap_r = r;
								re.cap_g = g;
								re.cap_b = b;
							}
						}
					}
					if (ReadBool(rv.Find("suit_torso"), re.suit_covers_torso)) { re.has_suit_covers_torso = true; }
					if (ReadInt(rv.Find("build"), re.build)) { re.has_build = true; }
					if (ReadInt(rv.Find("face"), re.face)) { re.has_face = true; }
					if (ReadNum(rv.Find("stubble"), re.stubble)) { re.has_stubble = true; }
					ReadNum(rv.Find("scale"), re.scale);
					if (re.scale <= 0.01) { re.scale = 1.0; }
					ReadInt(rv.Find("cap_num"), re.cap_number);
					re.has_skin = ReadColor3(rv.Find("skin"), re.skin);
					re.has_hair = ReadColor3(rv.Find("hair"), re.hair);
					re.has_eye = ReadColor3(rv.Find("eye"), re.eye);
					re.has_suit = ReadColor3(rv.Find("suit"), re.suit);
					re.has_glove = ReadColor3(rv.Find("glove"), re.glove);
					re.has_fin = ReadColor3(rv.Find("fin"), re.fin);
					out.roster.push_back(std::move(re));
				}
			}
		}
		else
		{
			out.missing_fields |= Missing_Roster;
		}

		if (const JVal* ev_val = root.Find("events"))
		{
			if (ev_val->type == JVal::Type::Array)
			{
				for (const JVal& ev : ev_val->arr)
				{
					if (ev.type != JVal::Type::Object) { continue; }
					ReplayEvent e;
					if (!ReadNum(ev.Find("t"), e.t)) { continue; }
					if (!ReadStr(ev.Find("kind"), e.kind) || e.kind.empty()) { continue; }
					ReadStr(ev.Find("team"), e.team);
					ReadStr(ev.Find("detail"), e.detail);
					out.events.push_back(std::move(e));
				}
			}
		}

		bool any_yaw = false;
		bool any_tilt = false;
		bool any_puck_rot = false;
		bool any_signal_field = false;
		bool any_anim_field = false;
		bool any_pawns = false;

		if (b_compact)
		{
			out.rows.reserve(compact_rows_val->arr.size());
			for (size_t i = 0; i < compact_rows_val->arr.size(); ++i)
			{
				const JVal& rv = compact_rows_val->arr[i];
				if (rv.type != JVal::Type::Array || rv.arr.size() < 15)
				{
					out_error = "compact row " + std::to_string(i) + " is malformed";
					return false;
				}
				ReplayRow row;
				if (!ReadNum(&rv.arr[0], row.t))
				{
					out_error = "compact row " + std::to_string(i) + " missing numeric t";
					return false;
				}
				row.has_clock = ReadNum(&rv.arr[1], row.clock);
				if (!row.has_clock) { row.clock = row.t; }
				if (!ReadNum(&rv.arr[2], row.puck.x) || !ReadNum(&rv.arr[3], row.puck.y) || !ReadNum(&rv.arr[4], row.puck.z))
				{
					out_error = "compact row " + std::to_string(i) + " missing puck coordinates";
					return false;
				}
				if (ReadNum(&rv.arr[5], row.puck_rot.pitch) && ReadNum(&rv.arr[6], row.puck_rot.yaw) && ReadNum(&rv.arr[7], row.puck_rot.roll))
				{
					row.has_puck_rot = true;
					any_puck_rot = true;
				}
				int32_t carrier_idx = -1;
				if (ReadInt(&rv.arr[8], carrier_idx) && carrier_idx >= 0 && static_cast<size_t>(carrier_idx) < out.roster.size())
				{
					row.carrier = out.roster[static_cast<size_t>(carrier_idx)].name;
				}
				else
				{
					ReadStr(&rv.arr[8], row.carrier);
				}
				ReadInt(&rv.arr[9], row.motion);
				ReadInt(&rv.arr[10], row.score_white);
				ReadInt(&rv.arr[11], row.score_black);
				int32_t phase_code = 0;
				if (ReadInt(&rv.arr[12], phase_code)) { row.phase = CodeToPhase(phase_code); }
				else if (!ReadStr(&rv.arr[12], row.phase) || row.phase.empty()) { row.phase = "Playing"; }
				ReadBool(&rv.arr[13], row.discontinuity);

				const JVal& pawns_arr = rv.arr[14];
				if (pawns_arr.type != JVal::Type::Array)
				{
					out_error = "compact row " + std::to_string(i) + " missing pawns array";
					return false;
				}
				row.pawns.reserve(pawns_arr.arr.size());
				for (size_t pi = 0; pi < pawns_arr.arr.size(); ++pi)
				{
					const JVal& pv = pawns_arr.arr[pi];
					if (pv.type != JVal::Type::Array || pv.arr.size() < 10)
					{
						out_error = "compact row " + std::to_string(i) + " pawn " + std::to_string(pi) + " malformed";
						return false;
					}
					int32_t ridx = -1;
					if (!ReadInt(&pv.arr[0], ridx) || ridx < 0 || static_cast<size_t>(ridx) >= out.roster.size())
					{
						out_error = "compact row " + std::to_string(i) + " pawn " + std::to_string(pi) + " invalid roster index";
						return false;
					}
					const RosterEntry& re = out.roster[static_cast<size_t>(ridx)];
					PawnSample ps;
					ps.name = re.name;
					ps.team = re.team;
					ps.pos = re.pos;
					ps.ai = re.ai;
					if (!ReadNum(&pv.arr[1], ps.loc.x) || !ReadNum(&pv.arr[2], ps.loc.y) || !ReadNum(&pv.arr[3], ps.loc.z))
					{
						out_error = "compact row " + std::to_string(i) + " pawn missing coordinates";
						return false;
					}
					any_pawns = true;
					if (ReadNum(&pv.arr[4], ps.yaw)) { ps.has_yaw = true; any_yaw = true; }
					if (ReadNum(&pv.arr[5], ps.tilt)) { ps.has_tilt = true; any_tilt = true; }
					ReadInt(&pv.arr[6], ps.swim);
					double breath_pct = 100.0;
					if (ReadNum(&pv.arr[7], breath_pct)) { ps.breath = std::clamp(breath_pct * 0.01, 0.0, 1.0); }
					ReadNum(&pv.arr[8], ps.speed);
					ReadBool(&pv.arr[9], ps.carry);
					int32_t tmp = 0;
					if (pv.arr.size() > 10 && ReadInt(&pv.arr[10], tmp) && tmp >= 0) { ps.dive_flags = static_cast<uint32_t>(tmp); }
					if (pv.arr.size() > 11 && ReadInt(&pv.arr[11], tmp) && tmp >= 0) { ps.anim_flags = static_cast<uint32_t>(tmp); any_anim_field = true; }
					if (pv.arr.size() > 12)
					{
						double rpct = 0.0;
						if (ReadNum(&pv.arr[12], rpct)) { ps.reach = std::clamp(rpct * 0.01, 0.0, 1.0); }
					}
					ps.has_signal = true;
					any_signal_field = true;
					if (pv.arr.size() > 13 && ReadInt(&pv.arr[13], tmp)) { ps.signal = tmp; }
					if (pv.arr.size() > 14 && ReadInt(&pv.arr[14], tmp))
					{
						const int32_t deg = ((tmp % 360) + 360) % 360;
						ps.has_kick_phase = true;
						ps.kick_phase = static_cast<double>(deg) * (3.14159265358979323846 / 180.0);
					}
					if (pv.arr.size() > 15 && ReadInt(&pv.arr[15], tmp))
					{
						ps.has_body_roll = true;
						ps.body_roll = static_cast<double>(std::clamp(tmp, -90, 90));
					}
					row.pawns.push_back(std::move(ps));
				}

				if (rv.arr.size() > 15 && rv.arr[15].type == JVal::Type::Array)
				{
					const JVal& ps_arr = rv.arr[15];
					row.puck_sub.reserve(ps_arr.arr.size());
					for (const JVal& sv : ps_arr.arr)
					{
						if (sv.type != JVal::Type::Array || sv.arr.size() < 4) { continue; }
						PuckSubSample ss;
						if (!ReadNum(&sv.arr[0], ss.t) || !ReadNum(&sv.arr[1], ss.loc.x) || !ReadNum(&sv.arr[2], ss.loc.y) || !ReadNum(&sv.arr[3], ss.loc.z))
						{
							continue;
						}
						if (sv.arr.size() >= 7 && ReadNum(&sv.arr[4], ss.rot.pitch) && ReadNum(&sv.arr[5], ss.rot.yaw) && ReadNum(&sv.arr[6], ss.rot.roll))
						{
							ss.has_rot = true;
						}
						if (sv.arr.size() >= 8) { ReadInt(&sv.arr[7], ss.motion); }
						row.puck_sub.push_back(ss);
					}
				}

				out.rows.push_back(std::move(row));
			}
		}
		else
		{
		out.rows.reserve(rows_val->arr.size());
		for (size_t i = 0; i < rows_val->arr.size(); ++i)
		{
			const JVal& rv = rows_val->arr[i];
			if (rv.type != JVal::Type::Object)
			{
				out_error = "row " + std::to_string(i) + " is not an object";
				return false;
			}
			ReplayRow row;
			if (!ReadNum(rv.Find("t"), row.t))
			{
				out_error = "row " + std::to_string(i) + " missing numeric 't'";
				return false;
			}
			if (ReadNum(rv.Find("clock"), row.clock))
			{
				row.has_clock = true;
			}
			else
			{
				row.clock = row.t;
			}
			ReadStr(rv.Find("phase"), row.phase);
			if (row.phase.empty()) { row.phase = "Playing"; }
			ReadStr(rv.Find("carrier"), row.carrier);
			ReadInt(rv.Find("motion"), row.motion);
			ReadBool(rv.Find("discontinuity"), row.discontinuity);

			const JVal* puck_val = rv.Find("puck");
			if (!puck_val || puck_val->type != JVal::Type::Array || puck_val->arr.size() < 3
				|| !ReadNum(&puck_val->arr[0], row.puck.x)
				|| !ReadNum(&puck_val->arr[1], row.puck.y)
				|| !ReadNum(&puck_val->arr[2], row.puck.z))
			{
				out_error = "row " + std::to_string(i) + " missing valid 'puck' [x,y,z]";
				return false;
			}

			if (const JVal* prot = rv.Find("puck_rot"))
			{
				if (prot->type == JVal::Type::Array && prot->arr.size() >= 3
					&& ReadNum(&prot->arr[0], row.puck_rot.pitch)
					&& ReadNum(&prot->arr[1], row.puck_rot.yaw)
					&& ReadNum(&prot->arr[2], row.puck_rot.roll))
				{
					row.has_puck_rot = true;
					any_puck_rot = true;
				}
			}

			if (const JVal* sc = rv.Find("score"))
			{
				if (sc->type == JVal::Type::Array && sc->arr.size() >= 2)
				{
					ReadInt(&sc->arr[0], row.score_white);
					ReadInt(&sc->arr[1], row.score_black);
				}
			}

			if (const JVal* pp = rv.Find("play_phase"))
			{
				if (pp->type == JVal::Type::Object)
				{
					ReadStr(pp->Find("white"), row.play_phase_white);
					ReadStr(pp->Find("black"), row.play_phase_black);
				}
			}

			const JVal* pawns_val = rv.Find("pawns");
			if (!pawns_val || pawns_val->type != JVal::Type::Array)
			{
				out_error = "row " + std::to_string(i) + " missing 'pawns' array";
				return false;
			}
			row.pawns.reserve(pawns_val->arr.size());
			for (size_t pi = 0; pi < pawns_val->arr.size(); ++pi)
			{
				const JVal& pv = pawns_val->arr[pi];
				if (pv.type != JVal::Type::Object)
				{
					out_error = "row " + std::to_string(i) + " pawn " + std::to_string(pi) + " is not an object";
					return false;
				}
				PawnSample ps;
				if (!ReadStr(pv.Find("n"), ps.name) || ps.name.empty())
				{
					out_error = "row " + std::to_string(i) + " pawn " + std::to_string(pi) + " missing 'n'";
					return false;
				}
				if (!ReadNum(pv.Find("x"), ps.loc.x)
					|| !ReadNum(pv.Find("y"), ps.loc.y)
					|| !ReadNum(pv.Find("z"), ps.loc.z))
				{
					out_error = "row " + std::to_string(i) + " pawn '" + ps.name + "' missing coordinates";
					return false;
				}
				any_pawns = true;
				ReadStr(pv.Find("team"), ps.team);
				ReadBool(pv.Find("ai"), ps.ai);
				ReadInt(pv.Find("swim"), ps.swim);
				ReadNum(pv.Find("breath"), ps.breath);
				ReadNum(pv.Find("speed"), ps.speed);
				ReadBool(pv.Find("carry"), ps.carry);
				ReadStr(pv.Find("state"), ps.state);
				ReadStr(pv.Find("detail"), ps.detail);
				ReadStr(pv.Find("pos"), ps.pos);
				ReadStr(pv.Find("rule"), ps.rule);
				ReadNum(pv.Find("blade"), ps.blade);

				if (ReadNum(pv.Find("yaw"), ps.yaw))
				{
					ps.has_yaw = true;
					any_yaw = true;
				}
				if (ReadNum(pv.Find("tilt"), ps.tilt))
				{
					ps.has_tilt = true;
					any_tilt = true;
				}
				int32_t tmp_int = 0;
				if (ReadInt(pv.Find("dive"), tmp_int) && tmp_int >= 0)
				{
					ps.dive_flags = static_cast<uint32_t>(tmp_int);
				}
				if (ReadInt(pv.Find("anim"), tmp_int) && tmp_int >= 0)
				{
					ps.anim_flags = static_cast<uint32_t>(tmp_int);
					any_anim_field = true;
				}
				ReadNum(pv.Find("reach"), ps.reach);
				if (ReadInt(pv.Find("sig"), tmp_int))
				{
					ps.has_signal = true;
					ps.signal = tmp_int;
					any_signal_field = true;
				}
				row.pawns.push_back(std::move(ps));
			}

			out.rows.push_back(std::move(row));
		}
		}

		if (ver == 0)
		{
			if (any_pawns && !any_yaw) { out.missing_fields |= Missing_Yaw; }
			if (any_pawns && !any_tilt) { out.missing_fields |= Missing_Tilt; }
			if (!any_puck_rot) { out.missing_fields |= Missing_PuckRot; }
			if (!any_signal_field) { out.missing_fields |= Missing_Signal; }
			if (!any_anim_field) { out.missing_fields |= Missing_Anim; }
		}

		if (!ReadNum(root.Find("duration"), out.header.duration) || out.header.duration <= 0.0)
		{
			out.header.duration = std::max(0.0, out.rows.back().t - out.rows.front().t);
		}
		if (const JVal* sc = root.Find("score"))
		{
			if (sc->type == JVal::Type::Array && sc->arr.size() >= 2)
			{
				ReadInt(&sc->arr[0], out.header.score_white);
				ReadInt(&sc->arr[1], out.header.score_black);
			}
		}
		else
		{
			out.header.score_white = out.rows.back().score_white;
			out.header.score_black = out.rows.back().score_black;
		}

		if (out.events.empty())
		{
			DeriveEventsFromRows(out.rows, out.events);
		}

		return ValidateReplay(out, out_error);
	}

	bool ValidateReplay(const ReplayData& data, std::string& out_error)
	{
		out_error.clear();
		if (data.header.format_version < 0 || data.header.format_version > kFormatVersion)
		{
			out_error = "unsupported replay format_version";
			return false;
		}
		if (data.rows.empty())
		{
			out_error = "replay has no rows";
			return false;
		}
		double prev_t = -std::numeric_limits<double>::infinity();
		for (size_t i = 0; i < data.rows.size(); ++i)
		{
			const ReplayRow& r = data.rows[i];
			if (!std::isfinite(r.t) || r.t < 0.0)
			{
				out_error = "row " + std::to_string(i) + " has invalid timestamp";
				return false;
			}
			if (r.t + 1e-6 < prev_t)
			{
				out_error = "row " + std::to_string(i) + " timestamp goes backwards";
				return false;
			}
			prev_t = r.t;
			if (!std::isfinite(r.puck.x) || !std::isfinite(r.puck.y) || !std::isfinite(r.puck.z))
			{
				out_error = "row " + std::to_string(i) + " has non-finite puck position";
				return false;
			}
		}
		return true;
	}

	std::string SerializeReplayJson(const ReplayData& data)
	{
		std::vector<RosterEntry> effective_roster = data.roster;
		auto find_or_add_roster = [&](const std::string& name, const std::string& team, const std::string& pos, bool ai) -> int32_t
		{
			for (size_t i = 0; i < effective_roster.size(); ++i)
			{
				if (effective_roster[i].name == name) { return static_cast<int32_t>(i); }
			}
			RosterEntry re;
			re.name = name;
			re.team = team;
			re.pos = pos;
			re.ai = ai;
			effective_roster.push_back(std::move(re));
			return static_cast<int32_t>(effective_roster.size() - 1);
		};
		for (const ReplayRow& r : data.rows)
		{
			for (const PawnSample& p : r.pawns)
			{
				(void)find_or_add_roster(p.name, p.team, p.pos, p.ai);
			}
		}

		std::string out;
		out.reserve(data.rows.size() * 760 + 4096);
		out += "{\"format_version\":";
		out += std::to_string(kFormatVersion);
		out += ",\"name\":";
		AppendJsonEscaped(out, data.header.name);
		out += ",\"date\":";
		AppendJsonEscaped(out, data.header.date);
		out += ",\"mode\":";
		AppendJsonEscaped(out, data.header.mode.empty() ? std::string("live") : data.header.mode);
		out += ",\"setup\":";
		AppendJsonEscaped(out, data.header.setup);
		out += ",\"venue\":";
		AppendJsonEscaped(out, data.header.venue.empty() ? std::string("outdoor") : data.header.venue);
		out += ",\"court\":";
		AppendJsonEscaped(out, data.header.court.empty() ? std::string("standard") : data.header.court);
		out += ",\"pool\":";
		AppendJsonEscaped(out, data.header.pool.empty() ? std::string("50m") : data.header.pool);
		out += ",\"teams\":{\"white\":";
		AppendJsonEscaped(out, data.header.team_white);
		out += ",\"black\":";
		AppendJsonEscaped(out, data.header.team_black);
		out += "},\"score\":[";
		out += std::to_string(data.header.score_white);
		out.push_back(',');
		out += std::to_string(data.header.score_black);
		out += "],\"duration\":";
		AppendFixed(out, data.header.duration, 2);
		out += ",\"sample_hz\":";
		AppendFixed(out, data.header.sample_hz > 0.0 ? data.header.sample_hz : kDefaultSampleHz, 1);
		if (data.header.truncated || data.header.dropped_rows > 0)
		{
			out += ",\"truncated\":true,\"dropped_rows\":";
			out += std::to_string(data.header.dropped_rows);
		}

		out += ",\"roster\":[";
		for (size_t i = 0; i < effective_roster.size(); ++i)
		{
			if (i > 0) { out.push_back(','); }
			const RosterEntry& re = effective_roster[i];
			out += "{\"n\":";
			AppendJsonEscaped(out, re.name);
			out += ",\"team\":";
			AppendJsonEscaped(out, re.team);
			out += ",\"ai\":";
			out += re.ai ? "true" : "false";
			if (!re.body.empty()) { out += ",\"body\":"; AppendJsonEscaped(out, re.body); }
			if (!re.hand.empty()) { out += ",\"hand\":"; AppendJsonEscaped(out, re.hand); }
			if (!re.pos.empty()) { out += ",\"pos\":"; AppendJsonEscaped(out, re.pos); }
			if (re.has_suit_covers_torso) { out += ",\"suit_torso\":"; out += re.suit_covers_torso ? "true" : "false"; }
			if (re.has_build) { out += ",\"build\":"; out += std::to_string(re.build); }
			if (re.has_face) { out += ",\"face\":"; out += std::to_string(re.face); }
			if (re.has_stubble) { out += ",\"stubble\":"; AppendFixed(out, re.stubble, 3); }
			if (std::fabs(re.scale - 1.0) > 0.001) { out += ",\"scale\":"; AppendFixed(out, re.scale, 3); }
			if (re.cap_number >= 0) { out += ",\"cap_num\":"; out += std::to_string(re.cap_number); }
			if (re.has_cap) { AppendColor3(out, "cap", Color3{re.cap_r, re.cap_g, re.cap_b}); }
			if (re.has_skin) { AppendColor3(out, "skin", re.skin); }
			if (re.has_hair) { AppendColor3(out, "hair", re.hair); }
			if (re.has_eye) { AppendColor3(out, "eye", re.eye); }
			if (re.has_suit) { AppendColor3(out, "suit", re.suit); }
			if (re.has_glove) { AppendColor3(out, "glove", re.glove); }
			if (re.has_fin) { AppendColor3(out, "fin", re.fin); }
			out.push_back('}');
		}
		out.push_back(']');

		if (!data.events.empty())
		{
			out += ",\"events\":[";
			for (size_t i = 0; i < data.events.size(); ++i)
			{
				if (i > 0) { out.push_back(','); }
				const ReplayEvent& e = data.events[i];
				out += "{\"t\":";
				AppendFixed(out, e.t, 2);
				out += ",\"kind\":";
				AppendJsonEscaped(out, e.kind);
				out += ",\"team\":";
				AppendJsonEscaped(out, e.team);
				if (!e.detail.empty()) { out += ",\"detail\":"; AppendJsonEscaped(out, e.detail); }
				out.push_back('}');
			}
			out.push_back(']');
		}

		out += ",\"r\":[";
		for (size_t i = 0; i < data.rows.size(); ++i)
		{
			if (i > 0) { out.push_back(','); }
			const ReplayRow& r = data.rows[i];
			out.push_back('[');
			AppendFixed(out, r.t, 2);
			out.push_back(',');
			AppendFixed(out, r.has_clock ? r.clock : r.t, 1);
			out.push_back(',');
			AppendFixed(out, r.puck.x, 1);
			out.push_back(',');
			AppendFixed(out, r.puck.y, 1);
			out.push_back(',');
			AppendFixed(out, r.puck.z, 1);
			out.push_back(',');
			AppendFixed(out, r.has_puck_rot ? r.puck_rot.pitch : 0.0, 1);
			out.push_back(',');
			AppendFixed(out, r.has_puck_rot ? r.puck_rot.yaw : 0.0, 1);
			out.push_back(',');
			AppendFixed(out, r.has_puck_rot ? r.puck_rot.roll : 0.0, 1);
			out.push_back(',');
			int32_t carrier_idx = -1;
			if (!r.carrier.empty())
			{
				for (size_t ri = 0; ri < effective_roster.size(); ++ri)
				{
					if (effective_roster[ri].name == r.carrier) { carrier_idx = static_cast<int32_t>(ri); break; }
				}
			}
			out += std::to_string(carrier_idx);
			out.push_back(',');
			out += std::to_string(r.motion);
			out.push_back(',');
			out += std::to_string(r.score_white);
			out.push_back(',');
			out += std::to_string(r.score_black);
			out.push_back(',');
			const int32_t pcode = PhaseToCode(r.phase);
			if (pcode >= 0) { out += std::to_string(pcode); }
			else { AppendJsonEscaped(out, r.phase); }
			out.push_back(',');
			out.push_back(r.discontinuity ? '1' : '0');
			out += ",[";
			for (size_t pi = 0; pi < r.pawns.size(); ++pi)
			{
				if (pi > 0) { out.push_back(','); }
				const PawnSample& p = r.pawns[pi];
				const int32_t ri = find_or_add_roster(p.name, p.team, p.pos, p.ai);
				out.push_back('[');
				out += std::to_string(ri);
				out.push_back(',');
				AppendFixed(out, p.loc.x, 1);
				out.push_back(',');
				AppendFixed(out, p.loc.y, 1);
				out.push_back(',');
				AppendFixed(out, p.loc.z, 1);
				out.push_back(',');
				AppendFixed(out, p.yaw, 1);
				out.push_back(',');
				AppendFixed(out, p.tilt, 1);
				out.push_back(',');
				out += std::to_string(p.swim);
				out.push_back(',');
				out += std::to_string(static_cast<int32_t>(std::llround(std::clamp(p.breath, 0.0, 1.0) * 100.0)));
				out.push_back(',');
				out += std::to_string(static_cast<int32_t>(std::llround(std::max(0.0, p.speed))));
				out.push_back(',');
				out.push_back(p.carry ? '1' : '0');
				const int32_t reach_pct = static_cast<int32_t>(std::llround(std::clamp(p.reach, 0.0, 1.0) * 100.0));
				const int32_t sig = p.has_signal ? p.signal : 0;
				const int32_t kp_deg = p.has_kick_phase
					? (((static_cast<int32_t>(std::llround(p.kick_phase * (180.0 / 3.14159265358979323846))) % 360) + 360) % 360)
					: -1;
				const int32_t roll_deg = p.has_body_roll ? static_cast<int32_t>(std::clamp(std::llround(p.body_roll), -90ll, 90ll)) : 0;
				const bool write_roll = p.has_body_roll && roll_deg != 0;
				if (p.dive_flags != 0u || p.anim_flags != 0u || reach_pct != 0 || sig != 0 || kp_deg >= 0 || write_roll)
				{
					out.push_back(',');
					out += std::to_string(p.dive_flags);
					if (p.anim_flags != 0u || reach_pct != 0 || sig != 0 || kp_deg >= 0 || write_roll)
					{
						out.push_back(',');
						out += std::to_string(p.anim_flags);
						if (reach_pct != 0 || sig != 0 || kp_deg >= 0 || write_roll)
						{
							out.push_back(',');
							out += std::to_string(reach_pct);
							if (sig != 0 || kp_deg >= 0 || write_roll)
							{
								out.push_back(',');
								out += std::to_string(sig);
								if (kp_deg >= 0 || write_roll)
								{
									out.push_back(',');
									out += std::to_string(kp_deg >= 0 ? kp_deg : 0);
									if (write_roll)
									{
										out.push_back(',');
										out += std::to_string(roll_deg);
									}
								}
							}
						}
					}
				}
				out.push_back(']');
			}
			out.push_back(']');
			if (!r.puck_sub.empty())
			{
				out += ",[";
				for (size_t si = 0; si < r.puck_sub.size(); ++si)
				{
					if (si > 0) { out.push_back(','); }
					const PuckSubSample& ss = r.puck_sub[si];
					out.push_back('[');
					AppendFixed(out, ss.t, 2);
					out.push_back(',');
					AppendFixed(out, ss.loc.x, 1);
					out.push_back(',');
					AppendFixed(out, ss.loc.y, 1);
					out.push_back(',');
					AppendFixed(out, ss.loc.z, 1);
					out.push_back(',');
					AppendFixed(out, ss.has_rot ? ss.rot.pitch : 0.0, 1);
					out.push_back(',');
					AppendFixed(out, ss.has_rot ? ss.rot.yaw : 0.0, 1);
					out.push_back(',');
					AppendFixed(out, ss.has_rot ? ss.rot.roll : 0.0, 1);
					out.push_back(',');
					out += std::to_string(ss.motion);
					out.push_back(']');
				}
				out.push_back(']');
			}
			out.push_back(']');
		}
		out += "]}";
		return out;
	}

	// ---- Events ---------------------------------------------------------------------------------
	void DeriveEventsFromRows(const std::vector<ReplayRow>& rows, std::vector<ReplayEvent>& out_events)
	{
		out_events.clear();
		if (rows.empty()) { return; }

		int32_t prev_w = rows.front().score_white;
		int32_t prev_b = rows.front().score_black;
		std::string prev_phase = rows.front().phase;
		bool prev_stop_sig = false;

		for (size_t i = 0; i < rows.size(); ++i)
		{
			const ReplayRow& r = rows[i];
			if (i > 0)
			{
				if (r.score_white > prev_w)
				{
					ReplayEvent e;
					e.t = r.t;
					e.kind = "goal";
					e.team = "WHITE";
					e.detail = std::to_string(r.score_white) + "-" + std::to_string(r.score_black);
					out_events.push_back(std::move(e));
				}
				if (r.score_black > prev_b)
				{
					ReplayEvent e;
					e.t = r.t;
					e.kind = "goal";
					e.team = "BLACK";
					e.detail = std::to_string(r.score_white) + "-" + std::to_string(r.score_black);
					out_events.push_back(std::move(e));
				}
			}

			bool has_stop_sig = false;
			if (r.phase != "GoalSignal" && r.phase != "PuckReturn")
			{
				for (const PawnSample& p : r.pawns)
				{
					if (p.team == "REF" && p.signal == 2)
					{
						has_stop_sig = true;
						break;
					}
				}
			}
			const bool entered_foul_phase = (r.phase.find("Foul") != std::string::npos && prev_phase != r.phase);
			if (entered_foul_phase || (has_stop_sig && !prev_stop_sig))
			{
				ReplayEvent e;
				e.t = r.t;
				e.kind = "foul";
				e.detail = entered_foul_phase ? r.phase : "Stop";
				out_events.push_back(std::move(e));
			}

			prev_w = r.score_white;
			prev_b = r.score_black;
			prev_phase = r.phase;
			prev_stop_sig = has_stop_sig;
		}
	}

	bool FindNextEvent(const ReplayData& data, double current_time, int direction, ReplayEvent& out_event)
	{
		if (data.events.empty()) { return false; }
		constexpr double eps = 0.05;
		if (direction >= 0)
		{
			for (const ReplayEvent& e : data.events)
			{
				if (e.t > current_time + eps)
				{
					out_event = e;
					return true;
				}
			}
			out_event = data.events.front();
			return true;
		}
		else
		{
			for (size_t i = data.events.size(); i > 0; --i)
			{
				if (data.events[i - 1].t < current_time - eps)
				{
					out_event = data.events[i - 1];
					return true;
				}
			}
			out_event = data.events.back();
			return true;
		}
	}

	// ---- Interpolation --------------------------------------------------------------------------
	bool SampleReplayAt(const ReplayData& data, double time_sec, SampledFrame& out)
	{
		out = SampledFrame{};
		if (data.rows.empty()) { return false; }

		const double t0 = data.rows.front().t;
		const double t1 = data.rows.back().t;
		const double clamped_t = std::clamp(time_sec, t0, t1);

		size_t hi = static_cast<size_t>(
			std::lower_bound(data.rows.begin(), data.rows.end(), clamped_t,
				[](const ReplayRow& r, double val) { return r.t < val; }) - data.rows.begin());

		if (hi == 0 || data.rows.size() == 1)
		{
			hi = 0;
		}
		else if (hi >= data.rows.size())
		{
			hi = data.rows.size() - 1;
		}

		const size_t lo = (hi > 0 && data.rows[hi].t > clamped_t) ? (hi - 1) : hi;
		const ReplayRow& A = data.rows[lo];
		const ReplayRow& B = data.rows[hi];

		const double dt = B.t - A.t;
		const double alpha = (dt > 1e-6) ? std::clamp((clamped_t - A.t) / dt, 0.0, 1.0) : 0.0;

		const double puck_jump_sq = Vec3DistSq(A.puck, B.puck);
		const bool row_discontinuity =
			(lo == hi)
			|| B.discontinuity
			|| dt > kMaxInterpStepSeconds
			|| (A.phase != B.phase && B.phase == "Ready" && puck_jump_sq > kTeleportThresholdCm * kTeleportThresholdCm);

		const ReplayRow& Pick = (row_discontinuity && alpha >= 0.5) ? B : A;

		out.t = clamped_t;
		out.row_index = (alpha >= 0.5) ? hi : lo;
		out.snapped = row_discontinuity;
		out.phase = Pick.phase;
		out.carrier = Pick.carrier;
		out.motion = Pick.motion;
		out.score_white = Pick.score_white;
		out.score_black = Pick.score_black;

		const bool puck_teleport = row_discontinuity || (puck_jump_sq > kTeleportThresholdCm * kTeleportThresholdCm);
		if (puck_teleport)
		{
			const ReplayRow& PP = (alpha >= 0.5) ? B : A;
			out.puck = PP.puck;
			out.puck_velocity = Vec3{0.0, 0.0, 0.0};
			out.has_puck_rot = PP.has_puck_rot;
			out.puck_rot = PP.puck_rot;
			out.clock = PP.clock;
		}
		else
		{
			out.clock = A.clock + (B.clock - A.clock) * alpha;
			PuckSubSample p0{A.t, A.puck, A.has_puck_rot, A.puck_rot, A.motion};
			PuckSubSample p1{B.t, B.puck, B.has_puck_rot, B.puck_rot, B.motion};
			if (!A.puck_sub.empty())
			{
				for (const PuckSubSample& ss : A.puck_sub)
				{
					if (ss.t <= clamped_t && ss.t >= p0.t)
					{
						p0 = ss;
					}
					else if (ss.t > clamped_t && ss.t < p1.t)
					{
						p1 = ss;
						break;
					}
				}
			}
			const double sub_dt = p1.t - p0.t;
			const double sub_alpha = (sub_dt > 1e-6) ? std::clamp((clamped_t - p0.t) / sub_dt, 0.0, 1.0) : 0.0;
			const bool sub_jump = Vec3DistSq(p0.loc, p1.loc) > kTeleportThresholdCm * kTeleportThresholdCm;
			if (sub_jump)
			{
				const PuckSubSample& pp = (sub_alpha >= 0.5) ? p1 : p0;
				out.puck = pp.loc;
				out.puck_velocity = Vec3{0.0, 0.0, 0.0};
				out.has_puck_rot = pp.has_rot;
				out.puck_rot = pp.rot;
				out.motion = pp.motion;
			}
			else
			{
				out.puck.x = p0.loc.x + (p1.loc.x - p0.loc.x) * sub_alpha;
				out.puck.y = p0.loc.y + (p1.loc.y - p0.loc.y) * sub_alpha;
				out.puck.z = p0.loc.z + (p1.loc.z - p0.loc.z) * sub_alpha;
				if (sub_dt > 1e-6)
				{
					out.puck_velocity.x = (p1.loc.x - p0.loc.x) / sub_dt;
					out.puck_velocity.y = (p1.loc.y - p0.loc.y) / sub_dt;
					out.puck_velocity.z = (p1.loc.z - p0.loc.z) / sub_dt;
				}
				out.motion = (sub_alpha >= 0.5) ? p1.motion : p0.motion;
				if (p0.has_rot && p1.has_rot)
				{
					out.has_puck_rot = true;
					out.puck_rot.pitch = LerpAngleDeg(p0.rot.pitch, p1.rot.pitch, sub_alpha);
					out.puck_rot.yaw = LerpAngleDeg(p0.rot.yaw, p1.rot.yaw, sub_alpha);
					out.puck_rot.roll = LerpAngleDeg(p0.rot.roll, p1.rot.roll, sub_alpha);
				}
				else if (p0.has_rot)
				{
					out.has_puck_rot = true;
					out.puck_rot = p0.rot;
				}
			}
		}

		out.pawns.reserve(Pick.pawns.size());
		for (const PawnSample& pa : A.pawns)
		{
			const PawnSample* pb = nullptr;
			if (lo != hi)
			{
				for (const PawnSample& cand : B.pawns)
				{
					if (cand.name == pa.name)
					{
						pb = &cand;
						break;
					}
				}
			}

			SampledPawn sp;
			const bool pawn_teleport =
				!pb
				|| row_discontinuity
				|| (Vec3DistSq(pa.loc, pb->loc) > kTeleportThresholdCm * kTeleportThresholdCm);

			if (pawn_teleport)
			{
				const PawnSample& src = (pb && alpha >= 0.5) ? *pb : pa;
				sp.name = src.name;
				sp.team = src.team;
				sp.pos = src.pos;
				sp.state = src.state;
				sp.detail = src.detail;
				sp.rule = src.rule;
				sp.ai = src.ai;
				sp.loc = src.loc;
				sp.velocity = Vec3{0.0, 0.0, 0.0};
				sp.swim = src.swim;
				sp.breath = src.breath;
				sp.speed = src.speed;
				sp.carry = src.carry;
				sp.yaw = src.has_yaw ? NormalizeAngleDeg(src.yaw) : TeamDefaultYaw(src.team);
				sp.has_tilt = src.has_tilt;
				sp.tilt = src.tilt;
				sp.dive_flags = src.dive_flags;
				sp.anim_flags = src.anim_flags;
				sp.reach = src.reach;
				sp.signal = src.has_signal ? src.signal : InferLegacySignal(src.team, Pick.phase);
				sp.has_kick_phase = src.has_kick_phase;
				sp.kick_phase = src.kick_phase;
				sp.has_body_roll = src.has_body_roll;
				sp.body_roll = src.body_roll;
				sp.snapped = true;
			}
			else
			{
				const PawnSample& disc = (alpha >= 0.5) ? *pb : pa;
				sp.name = pa.name;
				sp.team = pa.team;
				sp.pos = disc.pos;
				sp.state = disc.state;
				sp.detail = disc.detail;
				sp.rule = disc.rule;
				sp.ai = pa.ai;
				sp.loc.x = pa.loc.x + (pb->loc.x - pa.loc.x) * alpha;
				sp.loc.y = pa.loc.y + (pb->loc.y - pa.loc.y) * alpha;
				sp.loc.z = pa.loc.z + (pb->loc.z - pa.loc.z) * alpha;
				sp.velocity.x = (pb->loc.x - pa.loc.x) / dt;
				sp.velocity.y = (pb->loc.y - pa.loc.y) / dt;
				sp.velocity.z = (pb->loc.z - pa.loc.z) / dt;
				sp.swim = disc.swim;
				sp.breath = pa.breath + (pb->breath - pa.breath) * alpha;
				sp.speed = pa.speed + (pb->speed - pa.speed) * alpha;
				sp.carry = disc.carry;

				if (pa.has_yaw && pb->has_yaw)
				{
					sp.yaw = LerpAngleDeg(pa.yaw, pb->yaw, alpha);
				}
				else if (pa.has_yaw)
				{
					sp.yaw = NormalizeAngleDeg(pa.yaw);
				}
				else
				{
					const double hspeed_sq = sp.velocity.x * sp.velocity.x + sp.velocity.y * sp.velocity.y;
					sp.yaw = (hspeed_sq > 25.0)
						? NormalizeAngleDeg(std::atan2(sp.velocity.y, sp.velocity.x) * (180.0 / 3.14159265358979323846))
						: TeamDefaultYaw(pa.team);
				}

				if (pa.has_tilt && pb->has_tilt)
				{
					sp.has_tilt = true;
					sp.tilt = pa.tilt + (pb->tilt - pa.tilt) * alpha;
				}
				else if (pa.has_tilt)
				{
					sp.has_tilt = true;
					sp.tilt = pa.tilt;
				}

				sp.dive_flags = disc.dive_flags;
				sp.anim_flags = pa.anim_flags | pb->anim_flags;
				sp.reach = pa.reach + (pb->reach - pa.reach) * alpha;
				sp.signal = disc.has_signal ? disc.signal : InferLegacySignal(disc.team, Pick.phase);
				if (pa.has_kick_phase && pb->has_kick_phase)
				{
					constexpr double kTwoPi = 6.28318530717958647692;
					double delta = std::fmod(pb->kick_phase - pa.kick_phase, kTwoPi);
					if (delta < 0.0) { delta += kTwoPi; }
					sp.has_kick_phase = true;
					sp.kick_phase = std::fmod(pa.kick_phase + delta * alpha, kTwoPi);
				}
				else if (pa.has_kick_phase)
				{
					sp.has_kick_phase = true;
					sp.kick_phase = pa.kick_phase;
				}
				if (pa.has_body_roll && pb->has_body_roll)
				{
					sp.has_body_roll = true;
					sp.body_roll = pa.body_roll + (pb->body_roll - pa.body_roll) * alpha;
				}
				else if (pa.has_body_roll || pb->has_body_roll)
				{
					sp.has_body_roll = true;
					sp.body_roll = (pa.has_body_roll ? pa.body_roll : 0.0) * (1.0 - alpha) + (pb->has_body_roll ? pb->body_roll : 0.0) * alpha;
				}
				sp.snapped = false;
			}
			out.pawns.push_back(std::move(sp));
		}

		if (row_discontinuity && alpha >= 0.5 && lo != hi)
		{
			for (const PawnSample& pb : B.pawns)
			{
				bool found = false;
				for (const SampledPawn& existing : out.pawns)
				{
					if (existing.name == pb.name) { found = true; break; }
				}
				if (!found)
				{
					SampledPawn sp;
					sp.name = pb.name;
					sp.team = pb.team;
					sp.pos = pb.pos;
					sp.state = pb.state;
					sp.detail = pb.detail;
					sp.rule = pb.rule;
					sp.ai = pb.ai;
					sp.loc = pb.loc;
					sp.swim = pb.swim;
					sp.breath = pb.breath;
					sp.speed = pb.speed;
					sp.carry = pb.carry;
					sp.yaw = pb.has_yaw ? NormalizeAngleDeg(pb.yaw) : TeamDefaultYaw(pb.team);
					sp.has_tilt = pb.has_tilt;
					sp.tilt = pb.tilt;
					sp.dive_flags = pb.dive_flags;
					sp.anim_flags = pb.anim_flags;
					sp.reach = pb.reach;
					sp.signal = pb.has_signal ? pb.signal : InferLegacySignal(pb.team, B.phase);
					sp.snapped = true;
					out.pawns.push_back(std::move(sp));
				}
			}
		}

		return true;
	}
}
