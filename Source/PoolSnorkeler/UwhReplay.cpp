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

		const JVal* rows_val = root.Find("rows");
		if (!rows_val || rows_val->type != JVal::Type::Array)
		{
			out_error = "missing or invalid 'rows' array (not a replay file)";
			return false;
		}
		if (rows_val->arr.empty())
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
		std::string out;
		out.reserve(data.rows.size() * 512 + 2048);
		out += "{\"format_version\":";
		out += std::to_string(data.header.format_version > 0 ? data.header.format_version : kFormatVersion);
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
		out += ",\"teams\":{\"white\":";
		AppendJsonEscaped(out, data.header.team_white);
		out += ",\"black\":";
		AppendJsonEscaped(out, data.header.team_black);
		out += "},\"score\":[";
		out += std::to_string(data.header.score_white);
		out += ',';
		out += std::to_string(data.header.score_black);
		out += "],\"duration\":";
		AppendFixed(out, data.header.duration, 3);
		out += ",\"sample_hz\":";
		AppendFixed(out, data.header.sample_hz > 0.0 ? data.header.sample_hz : kDefaultSampleHz, 2);

		if (!data.roster.empty())
		{
			out += ",\"roster\":[";
			for (size_t i = 0; i < data.roster.size(); ++i)
			{
				if (i > 0) { out.push_back(','); }
				const RosterEntry& re = data.roster[i];
				out += "{\"n\":";
				AppendJsonEscaped(out, re.name);
				out += ",\"team\":";
				AppendJsonEscaped(out, re.team);
				out += ",\"ai\":";
				out += re.ai ? "true" : "false";
				if (!re.body.empty())
				{
					out += ",\"body\":";
					AppendJsonEscaped(out, re.body);
				}
				if (!re.hand.empty())
				{
					out += ",\"hand\":";
					AppendJsonEscaped(out, re.hand);
				}
				if (!re.pos.empty())
				{
					out += ",\"pos\":";
					AppendJsonEscaped(out, re.pos);
				}
				if (re.has_cap)
				{
					out += ",\"cap\":[";
					AppendFixed(out, re.cap_r, 3);
					out.push_back(',');
					AppendFixed(out, re.cap_g, 3);
					out.push_back(',');
					AppendFixed(out, re.cap_b, 3);
					out.push_back(']');
				}
				out.push_back('}');
			}
			out.push_back(']');
		}

		if (!data.events.empty())
		{
			out += ",\"events\":[";
			for (size_t i = 0; i < data.events.size(); ++i)
			{
				if (i > 0) { out.push_back(','); }
				const ReplayEvent& e = data.events[i];
				out += "{\"t\":";
				AppendFixed(out, e.t, 3);
				out += ",\"kind\":";
				AppendJsonEscaped(out, e.kind);
				out += ",\"team\":";
				AppendJsonEscaped(out, e.team);
				if (!e.detail.empty())
				{
					out += ",\"detail\":";
					AppendJsonEscaped(out, e.detail);
				}
				out.push_back('}');
			}
			out.push_back(']');
		}

		out += ",\"rows\":[";
		for (size_t i = 0; i < data.rows.size(); ++i)
		{
			if (i > 0) { out.push_back(','); }
			const ReplayRow& r = data.rows[i];
			out += "{\"t\":";
			AppendFixed(out, r.t, 3);
			if (r.has_clock)
			{
				out += ",\"clock\":";
				AppendFixed(out, r.clock, 2);
			}
			out += ",\"puck\":[";
			AppendFixed(out, r.puck.x, 1);
			out.push_back(',');
			AppendFixed(out, r.puck.y, 1);
			out.push_back(',');
			AppendFixed(out, r.puck.z, 1);
			out.push_back(']');
			if (r.has_puck_rot)
			{
				out += ",\"puck_rot\":[";
				AppendFixed(out, r.puck_rot.pitch, 1);
				out.push_back(',');
				AppendFixed(out, r.puck_rot.yaw, 1);
				out.push_back(',');
				AppendFixed(out, r.puck_rot.roll, 1);
				out.push_back(']');
			}
			out += ",\"carrier\":";
			AppendJsonEscaped(out, r.carrier);
			out += ",\"motion\":";
			out += std::to_string(r.motion);
			out += ",\"score\":[";
			out += std::to_string(r.score_white);
			out.push_back(',');
			out += std::to_string(r.score_black);
			out += "],\"phase\":";
			AppendJsonEscaped(out, r.phase);
			if (r.discontinuity)
			{
				out += ",\"discontinuity\":1";
			}
			if (!r.play_phase_white.empty() || !r.play_phase_black.empty())
			{
				out += ",\"play_phase\":{\"white\":";
				AppendJsonEscaped(out, r.play_phase_white);
				out += ",\"black\":";
				AppendJsonEscaped(out, r.play_phase_black);
				out.push_back('}');
			}
			out += ",\"pawns\":[";
			for (size_t pi = 0; pi < r.pawns.size(); ++pi)
			{
				if (pi > 0) { out.push_back(','); }
				const PawnSample& p = r.pawns[pi];
				out += "{\"n\":";
				AppendJsonEscaped(out, p.name);
				out += ",\"team\":";
				AppendJsonEscaped(out, p.team);
				out += ",\"ai\":";
				out += p.ai ? "true" : "false";
				out += ",\"x\":";
				AppendFixed(out, p.loc.x, 1);
				out += ",\"y\":";
				AppendFixed(out, p.loc.y, 1);
				out += ",\"z\":";
				AppendFixed(out, p.loc.z, 1);
				out += ",\"swim\":";
				out += std::to_string(p.swim);
				out += ",\"breath\":";
				AppendFixed(out, p.breath, 3);
				out += ",\"speed\":";
				out += std::to_string(static_cast<int32_t>(std::llround(p.speed)));
				out += ",\"carry\":";
				out += p.carry ? "1" : "0";
				out += ",\"state\":";
				AppendJsonEscaped(out, p.state);
				out += ",\"detail\":";
				AppendJsonEscaped(out, p.detail);
				out += ",\"pos\":";
				AppendJsonEscaped(out, p.pos);
				if (!p.rule.empty())
				{
					out += ",\"rule\":";
					AppendJsonEscaped(out, p.rule);
				}
				out += ",\"blade\":";
				AppendFixed(out, p.blade, 1);
				if (p.has_yaw)
				{
					out += ",\"yaw\":";
					AppendFixed(out, p.yaw, 1);
				}
				if (p.has_tilt)
				{
					out += ",\"tilt\":";
					AppendFixed(out, p.tilt, 1);
				}
				if (p.dive_flags != 0u)
				{
					out += ",\"dive\":";
					out += std::to_string(p.dive_flags);
				}
				if (p.anim_flags != 0u)
				{
					out += ",\"anim\":";
					out += std::to_string(p.anim_flags);
				}
				if (p.reach > 0.001)
				{
					out += ",\"reach\":";
					AppendFixed(out, p.reach, 2);
				}
				if (p.has_signal && p.signal != 0)
				{
					out += ",\"sig\":";
					out += std::to_string(p.signal);
				}
				out.push_back('}');
			}
			out += "]}";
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
			out.puck.x = A.puck.x + (B.puck.x - A.puck.x) * alpha;
			out.puck.y = A.puck.y + (B.puck.y - A.puck.y) * alpha;
			out.puck.z = A.puck.z + (B.puck.z - A.puck.z) * alpha;
			out.puck_velocity.x = (B.puck.x - A.puck.x) / dt;
			out.puck_velocity.y = (B.puck.y - A.puck.y) / dt;
			out.puck_velocity.z = (B.puck.z - A.puck.z) / dt;
			out.clock = A.clock + (B.clock - A.clock) * alpha;

			if (A.has_puck_rot && B.has_puck_rot)
			{
				out.has_puck_rot = true;
				out.puck_rot.pitch = LerpAngleDeg(A.puck_rot.pitch, B.puck_rot.pitch, alpha);
				out.puck_rot.yaw = LerpAngleDeg(A.puck_rot.yaw, B.puck_rot.yaw, alpha);
				out.puck_rot.roll = LerpAngleDeg(A.puck_rot.roll, B.puck_rot.roll, alpha);
			}
			else if (A.has_puck_rot)
			{
				out.has_puck_rot = true;
				out.puck_rot = A.puck_rot;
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
