// Shared keyword normalization and matching rules for locally blocked topics.
// A topic is a word or phrase matched against tokenized video/channel metadata:
// case-insensitive, punctuation/whitespace tolerant, and prefix-friendly for
// longer words (e.g. "cook" matches "cooking", "movie" matches "movies").
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace blockedtopics
{
inline bool isWordByte(unsigned char c)
{
	return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80;
}

inline std::vector<std::string> tokens(const std::string& text)
{
	std::vector<std::string> out;
	std::string cur;
	for (unsigned char c : text)
	{
		if (isWordByte(c))
		{
			if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
			cur += (char)c;
		}
		else if (!cur.empty())
		{
			out.push_back(std::move(cur));
			cur.clear();
		}
	}
	if (!cur.empty()) out.push_back(std::move(cur));
	return out;
}

inline std::string normalizeKeyword(const std::string& raw)
{
	std::string out;
	out.reserve(raw.size());
	bool lastSpace = false;
	for (unsigned char c : raw)
	{
		if (c < 32 || c == 127) c = ' ';
		if (c == ' ')
		{
			if (!out.empty() && !lastSpace) out += ' ';
			lastSpace = true;
		}
		else
		{
			out += (char)c;
			lastSpace = false;
		}
	}
	while (!out.empty() && out.back() == ' ') out.pop_back();
	if (out.size() > 80)
	{
		out.resize(80);
		while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back();
	}
	if (tokens(out).empty()) return "";
	return out;
}

inline std::string keywordKey(const std::string& raw)
{
	auto t = tokens(raw);
	std::string out;
	for (const auto& w : t)
	{
		if (!out.empty()) out += ' ';
		out += w;
	}
	return out;
}

inline bool tokenPairMatches(const std::string& candidate, const std::string& keyword, bool last)
{
	if (candidate == keyword) return true;
	if (!last) return false;
	size_t shorter = std::min(candidate.size(), keyword.size());
	if (shorter < 4) return false;
	if (candidate.size() >= keyword.size() && candidate.compare(0, keyword.size(), keyword) == 0) return true;
	if (keyword.size() >= candidate.size() && keyword.compare(0, candidate.size(), candidate) == 0) return true;
	return false;
}

inline bool matchesTokens(const std::vector<std::string>& text, const std::vector<std::string>& keyword)
{
	if (keyword.empty() || text.size() < keyword.size()) return false;
	for (size_t i = 0; i + keyword.size() <= text.size(); i++)
	{
		bool ok = true;
		for (size_t j = 0; j < keyword.size(); j++)
		{
			if (!tokenPairMatches(text[i + j], keyword[j], j + 1 == keyword.size()))
			{
				ok = false;
				break;
			}
		}
		if (ok) return true;
	}
	return false;
}

inline bool matchesText(const std::string& text, const std::string& keyword)
{
	if (keyword.empty()) return false;
	return matchesTokens(tokens(text), tokens(keyword));
}

inline bool matchesAnyText(const std::string& text, const std::vector<std::vector<std::string>>& compiled)
{
	if (compiled.empty()) return false;
	auto textTokens = tokens(text);
	for (const auto& kw : compiled)
		if (matchesTokens(textTokens, kw)) return true;
	return false;
}
} // namespace blockedtopics
