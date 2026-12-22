// Minimal JSON DOM parser for yt-dlp output (BananaTube MIT).
#pragma once
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

struct JsonValue
{
	enum Type { Null, Bool, Number, String, Array, Object } type = Null;
	bool b = false;
	double num = 0;
	std::string str;
	std::vector<JsonValue> arr;
	std::vector<std::pair<std::string, JsonValue>> obj;

	const JsonValue* get(const char* key) const
	{
		if (type != Object || !key) return nullptr;
		for (const auto& kv : obj)
			if (kv.first == key) return &kv.second;
		return nullptr;
	}
	const std::string* getStr(const char* key) const
	{
		const JsonValue* v = get(key);
		return v && v->type == String ? &v->str : nullptr;
	}
	double getNum(const char* key, double def = 0) const
	{
		const JsonValue* v = get(key);
		return v && v->type == Number ? v->num : def;
	}
	bool getBool(const char* key, bool def = false) const
	{
		const JsonValue* v = get(key);
		return v && v->type == Bool ? v->b : def;
	}
};

class JsonParser
{
public:
	explicit JsonParser(const std::string& s) : src(s) {}

	bool parse(JsonValue& out, std::string& err)
	{
		errOut = &err;
		skipWs();
		if (!parseValue(out, 0)) return false;
		skipWs();
		if (pos != src.size()) return fail("trailing data after JSON");
		return true;
	}

private:
	const std::string& src;
	size_t pos = 0;
	std::string* errOut = nullptr;

	bool fail(const char* msg)
	{
		if (errOut && errOut->empty())
			*errOut = std::string(msg) + " at byte " + std::to_string(pos);
		return false;
	}
	void skipWs()
	{
		while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n')) pos++;
	}
	static void appendUtf8(std::string& out, uint32_t cp)
	{
		if (cp <= 0x7F) out += (char)cp;
		else if (cp <= 0x7FF)
		{
			out += (char)(0xC0 | (cp >> 6));
			out += (char)(0x80 | (cp & 0x3F));
		}
		else if (cp <= 0xFFFF)
		{
			out += (char)(0xE0 | (cp >> 12));
			out += (char)(0x80 | ((cp >> 6) & 0x3F));
			out += (char)(0x80 | (cp & 0x3F));
		}
		else
		{
			out += (char)(0xF0 | (cp >> 18));
			out += (char)(0x80 | ((cp >> 12) & 0x3F));
			out += (char)(0x80 | ((cp >> 6) & 0x3F));
			out += (char)(0x80 | (cp & 0x3F));
		}
	}
	bool parseString(std::string& out)
	{
		if (pos >= src.size() || src[pos] != '"') return fail("expected string");
		pos++;
		out.clear();
		while (pos < src.size())
		{
			unsigned char c = (unsigned char)src[pos++];
			if (c == '"') return true;
			if (c < 0x20) return fail("control char in string");
			if (c != '\\') { out += (char)c; continue; }
			if (pos >= src.size()) return fail("bad escape");
			char e = src[pos++];
			switch (e)
			{
			case '"': out += '"'; break;
			case '\\': out += '\\'; break;
			case '/': out += '/'; break;
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case 'n': out += '\n'; break;
			case 'r': out += '\r'; break;
			case 't': out += '\t'; break;
			case 'u':
			{
				if (pos + 4 > src.size()) return fail("short \\u escape");
				auto hex = [&](size_t i) -> int {
					char c2 = src[i];
					if (c2 >= '0' && c2 <= '9') return c2 - '0';
					if (c2 >= 'a' && c2 <= 'f') return 10 + c2 - 'a';
					if (c2 >= 'A' && c2 <= 'F') return 10 + c2 - 'A';
					return -1;
				};
				uint32_t cp = 0;
				for (size_t i = 0; i < 4; i++)
				{
					int h = hex(pos + i);
					if (h < 0) return fail("bad \\u hex");
					cp = (cp << 4) | (uint32_t)h;
				}
				pos += 4;
				if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= src.size() && src[pos] == '\\' && src[pos + 1] == 'u')
				{
					uint32_t lo = 0;
					bool ok = true;
					for (size_t i = 0; i < 4; i++)
					{
						int h = hex(pos + 2 + i);
						if (h < 0) { ok = false; break; }
						lo = (lo << 4) | (uint32_t)h;
					}
					if (ok && lo >= 0xDC00 && lo <= 0xDFFF)
					{
						cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
						pos += 6;
					}
				}
				appendUtf8(out, cp);
				break;
			}
			default: return fail("unknown escape");
			}
		}
		return fail("unterminated string");
	}
	bool parseNumber(JsonValue& out)
	{
		size_t start = pos;
		if (pos < src.size() && src[pos] == '-') pos++;
		if (pos >= src.size()) return fail("bad number");
		if (src[pos] == '0') pos++;
		else if (src[pos] >= '1' && src[pos] <= '9') { while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') pos++; }
		else return fail("bad number");
		if (pos < src.size() && src[pos] == '.') { pos++; if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return fail("bad fraction"); while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') pos++; }
		if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E'))
		{
			pos++;
			if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) pos++;
			if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return fail("bad exponent");
			while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') pos++;
		}
		out.type = JsonValue::Number;
		out.num = strtod(src.substr(start, pos - start).c_str(), nullptr);
		return true;
	}
	bool parseValue(JsonValue& out, int depth)
	{
		if (depth > 64) return fail("JSON too deep");
		skipWs();
		if (pos >= src.size()) return fail("unexpected end");
		char c = src[pos];
		if (c == '{')
		{
			pos++;
			out.type = JsonValue::Object;
			skipWs();
			if (pos < src.size() && src[pos] == '}') { pos++; return true; }
			for (;;)
			{
				skipWs();
				std::string key;
				if (!parseString(key)) return false;
				skipWs();
				if (pos >= src.size() || src[pos] != ':') return fail("expected ':'");
				pos++;
				JsonValue val;
				if (!parseValue(val, depth + 1)) return false;
				out.obj.emplace_back(std::move(key), std::move(val));
				skipWs();
				if (pos >= src.size()) return fail("unterminated object");
				if (src[pos] == ',') { pos++; continue; }
				if (src[pos] == '}') { pos++; return true; }
				return fail("expected ',' or '}'");
			}
		}
		if (c == '[')
		{
			pos++;
			out.type = JsonValue::Array;
			skipWs();
			if (pos < src.size() && src[pos] == ']') { pos++; return true; }
			for (;;)
			{
				JsonValue val;
				if (!parseValue(val, depth + 1)) return false;
				out.arr.push_back(std::move(val));
				skipWs();
				if (pos >= src.size()) return fail("unterminated array");
				if (src[pos] == ',') { pos++; continue; }
				if (src[pos] == ']') { pos++; return true; }
				return fail("expected ',' or ']'");
			}
		}
		if (c == '"')
		{
			out.type = JsonValue::String;
			return parseString(out.str);
		}
		if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
		if (src.compare(pos, 4, "true") == 0) { pos += 4; out.type = JsonValue::Bool; out.b = true; return true; }
		if (src.compare(pos, 5, "false") == 0) { pos += 5; out.type = JsonValue::Bool; out.b = false; return true; }
		if (src.compare(pos, 4, "null") == 0) { pos += 4; out.type = JsonValue::Null; return true; }
		return fail("unexpected token");
	}
};

static inline bool btParseJson(const std::string& s, JsonValue& out, std::string& err)
{
	err.clear();
	JsonParser p(s);
	return p.parse(out, err);
}
