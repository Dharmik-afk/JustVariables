module;

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

module jv;

import :utf8;

namespace jv::detail {

namespace {

void pushDiag(std::vector<Diagnostic> &diags, std::size_t maxDiags,
	bool &truncated, std::string_view docName, std::size_t line,
	std::size_t col, std::string msg) {
	if (diags.size() >= maxDiags) {
		truncated = true;
		return;
	}
	diags.push_back(Diagnostic{"Encoding / Lexical", std::move(msg),
		SourceLocation{std::string(docName), line, col}});
}

bool isCont(unsigned char b) noexcept { return (b & 0xC0) == 0x80; }

bool decodeNextScalar(
	std::string_view raw, std::size_t &i, std::uint32_t &scalarOut) noexcept {
	const unsigned char b0 = static_cast<unsigned char>(raw[i]);
	if (b0 < 0x80) {
		scalarOut = b0;
		++i;
		return true;
	}
	if (b0 >= 0xC2 && b0 <= 0xDF) {
		if (i + 1 >= raw.size())
			return false;
		const unsigned char b1 = static_cast<unsigned char>(raw[i + 1]);
		if (!isCont(b1))
			return false;
		scalarOut = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
		i += 2;
		return true;
	}
	if (b0 >= 0xE0 && b0 <= 0xEF) {
		if (i + 2 >= raw.size())
			return false;
		const unsigned char b1 = static_cast<unsigned char>(raw[i + 1]);
		const unsigned char b2 = static_cast<unsigned char>(raw[i + 2]);
		if (!isCont(b1) || !isCont(b2))
			return false;
		if (b0 == 0xE0 && b1 < 0xA0)
			return false; // overlong
		if (b0 == 0xED && b1 > 0x9F)
			return false; // UTF-16 surrogate
		scalarOut = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
		i += 3;
		return true;
	}
	if (b0 >= 0xF0 && b0 <= 0xF4) {
		if (i + 3 >= raw.size())
			return false;
		const unsigned char b1 = static_cast<unsigned char>(raw[i + 1]);
		const unsigned char b2 = static_cast<unsigned char>(raw[i + 2]);
		const unsigned char b3 = static_cast<unsigned char>(raw[i + 3]);
		if (!isCont(b1) || !isCont(b2) || !isCont(b3))
			return false;
		if (b0 == 0xF0 && b1 < 0x90)
			return false; // overlong
		if (b0 == 0xF4 && b1 > 0x8F)
			return false; // > U+10FFFF
		scalarOut = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) |
			((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
		i += 4;
		return true;
	}
	return false;
}

} // namespace

bool preprocessUtf8(std::string_view raw, std::string_view docName,
	NormalizedSource &out, std::vector<Diagnostic> &diags, std::size_t maxDiags,
	bool &truncated) {
	out.text.clear();
	out.text.reserve(raw.size());
	out.lineStarts = {0};

	std::size_t i = 0;
	if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
		static_cast<unsigned char>(raw[1]) == 0xBB &&
		static_cast<unsigned char>(raw[2]) == 0xBF) {
		i = 3;
	}

	std::size_t line = 1;
	std::size_t col = 1;
	bool ok = true;

	while (i < raw.size()) {
		const std::size_t startIdx = i;
		std::uint32_t scalar = 0;
		if (!decodeNextScalar(raw, i, scalar)) {
			pushDiag(diags, maxDiags, truncated, docName, line, col,
				"invalid UTF-8 byte sequence");
			ok = false;
			++i;
			++col;
			if (truncated)
				return false;
			continue;
		}

		if (scalar == '\r') {
			if (i < raw.size() && raw[i] == '\n') {
				++i;
				out.text.push_back('\n');
				++line;
				col = 1;
				out.lineStarts.push_back(out.text.size());
			} else {
				pushDiag(diags, maxDiags, truncated, docName, line, col,
					"bare carriage return (CR) without LF");
				ok = false;
				if (truncated)
					return false;
				++col;
			}
			continue;
		}

		if (scalar == '\n') {
			out.text.push_back('\n');
			++line;
			col = 1;
			out.lineStarts.push_back(out.text.size());
			continue;
		}

		if ((scalar <= 0x08u) || (scalar >= 0x0Bu && scalar <= 0x1Fu) ||
			scalar == 0x7Fu) {
			pushDiag(diags, maxDiags, truncated, docName, line, col,
				"forbidden unescaped control character");
			ok = false;
			if (truncated)
				return false;
			++col;
			continue;
		}

		out.text.append(raw.substr(startIdx, i - startIdx));
		++col;
	}

	return ok;
}

bool isValidUtf8String(std::string_view s) noexcept {
	std::size_t i = 0;
	while (i < s.size()) {
		std::uint32_t scalar = 0;
		if (!decodeNextScalar(s, i, scalar))
			return false;
	}
	return true;
}

void appendUtf8Scalar(std::uint32_t cp, std::string &out) {
	if (cp <= 0x7Fu) {
		out.push_back(static_cast<char>(cp));
	} else if (cp <= 0x7FFu) {
		out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
		out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
	} else if (cp <= 0xFFFFu) {
		out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
		out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
		out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
	} else {
		out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
		out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
		out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
		out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
	}
}

std::size_t countUtf8Scalars(std::string_view s) noexcept {
	std::size_t count = 0;
	for (unsigned char c : s) {
		if ((c & 0xC0u) != 0x80u)
			++count;
	}
	return count;
}

} // namespace jv::detail
