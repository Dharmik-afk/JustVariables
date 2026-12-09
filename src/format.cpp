module;

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

module jv;

import :format;
import :utf8;

namespace jv::detail {

namespace {

std::string renderScientificMantissaToFixed(bool negative,
	std::string_view digits, int exp, int fracDigits, bool stripTrailingZeros) {
	// digits represents d[0].d[1]... with base-10 exponent exp (value = +/-
	// d0.d1... * 10^exp)
	std::string out;
	if (negative)
		out.push_back('-');

	const int intDigitsCount = exp + 1;
	if (intDigitsCount <= 0) {
		out.push_back('0');
		if (fracDigits > 0) {
			out.push_back('.');
			const int leadingZeros = -intDigitsCount;
			const int zerosToEmit = std::min(leadingZeros, fracDigits);
			out.append(static_cast<std::size_t>(zerosToEmit), '0');
			int remaining = fracDigits - zerosToEmit;
			const int take =
				std::min(remaining, static_cast<int>(digits.size()));
			out.append(digits.substr(0, static_cast<std::size_t>(take)));
			if (remaining > take)
				out.append(static_cast<std::size_t>(remaining - take), '0');
		}
	} else {
		if (intDigitsCount <= static_cast<int>(digits.size())) {
			out.append(
				digits.substr(0, static_cast<std::size_t>(intDigitsCount)));
			if (fracDigits > 0) {
				out.push_back('.');
				std::string_view rest =
					digits.substr(static_cast<std::size_t>(intDigitsCount));
				const int take =
					std::min(fracDigits, static_cast<int>(rest.size()));
				out.append(rest.substr(0, static_cast<std::size_t>(take)));
				if (fracDigits > take) {
					out.append(
						static_cast<std::size_t>(fracDigits - take), '0');
				}
			}
		} else {
			out.append(digits);
			out.append(static_cast<std::size_t>(
						   intDigitsCount - static_cast<int>(digits.size())),
				'0');
			if (fracDigits > 0) {
				out.push_back('.');
				out.append(static_cast<std::size_t>(fracDigits), '0');
			}
		}
	}

	if (stripTrailingZeros) {
		auto dotPos = out.find('.');
		if (dotPos != std::string::npos) {
			while (!out.empty() && out.back() == '0')
				out.pop_back();
			if (!out.empty() && out.back() == '.')
				out.pop_back();
		}
	}
	return out;
}

bool parseSciParts(
	std::string_view sci, bool &negOut, std::string &digitsOut, int &expOut) {
	negOut = false;
	digitsOut.clear();
	expOut = 0;

	std::size_t i = 0;
	if (i < sci.size() && sci[i] == '-') {
		negOut = true;
		++i;
	}
	auto ePos = sci.find('e', i);
	if (ePos == std::string_view::npos)
		return false;
	for (std::size_t k = i; k < ePos; ++k) {
		if (sci[k] != '.')
			digitsOut.push_back(sci[k]);
	}
	const char *expBegin = sci.data() + ePos + 1;
	const char *expEnd = sci.data() + sci.size();
	if (expBegin < expEnd && *expBegin == '+')
		++expBegin;
	auto [ptr, ec] = std::from_chars(expBegin, expEnd, expOut);
	return ec == std::errc{} && ptr == expEnd;
}

std::string formatScientificCanonical(
	bool neg, std::string_view digits, int exp, bool stripTrailingZeros) {
	std::string out;
	if (neg)
		out.push_back('-');
	out.push_back(digits.empty() ? '0' : digits[0]);
	if (digits.size() > 1) {
		out.push_back('.');
		out.append(digits.substr(1));
		if (stripTrailingZeros) {
			while (!out.empty() && out.back() == '0')
				out.pop_back();
			if (!out.empty() && out.back() == '.')
				out.pop_back();
		}
	}
	out.push_back('e');
	out.push_back(exp < 0 ? '-' : '+');
	const int absExp = exp < 0 ? -exp : exp;
	if (absExp < 10)
		out.push_back('0');
	out += std::to_string(absExp);
	return out;
}

std::expected<std::string, FormatError> applyWidthPadding(
	std::string body, const FormatSpec &spec, std::size_t maxStringBytes) {
	if (!spec.width.has_value()) {
		if (body.size() > maxStringBytes) {
			return std::unexpected(
				FormatError{"Limit", "formatted string exceeds memory budget"});
		}
		return body;
	}

	const std::size_t currentScalars =
		(spec.type == 's') ? countUtf8Scalars(body) : body.size();
	if (currentScalars >= *spec.width) {
		if (body.size() > maxStringBytes) {
			return std::unexpected(
				FormatError{"Limit", "formatted string exceeds memory budget"});
		}
		return body;
	}

	const std::size_t padCount = *spec.width - currentScalars;
	if (padCount > maxStringBytes || body.size() > maxStringBytes - padCount) {
		return std::unexpected(
			FormatError{"Limit", "format width padding exceeds memory budget"});
	}

	std::string out;
	out.reserve(body.size() + padCount);
	if (spec.type == 's') {
		out.append(body);
		out.append(padCount, ' ');
	} else if (spec.zeroPad) {
		if (!body.empty() && body[0] == '-') {
			out.push_back('-');
			out.append(padCount, '0');
			out.append(body.substr(1));
		} else {
			out.append(padCount, '0');
			out.append(body);
		}
	} else {
		out.append(padCount, ' ');
		out.append(body);
	}
	return out;
}

} // namespace

std::expected<FormatSpec, FormatError> parseFormatSpec(
	std::string_view raw, std::size_t maxStringBytes) {
	if (raw.empty()) {
		return std::unexpected(
			FormatError{"Formatting", "empty format specifier"});
	}
	for (unsigned char c : raw) {
		if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
			return std::unexpected(FormatError{
				"Formatting", "whitespace is not allowed in format specifier"});
		}
	}

	FormatSpec spec;
	std::size_t pos = 0;

	if (pos < raw.size() && raw[pos] == '0') {
		spec.zeroPad = true;
		++pos;
	}

	if (pos < raw.size() && raw[pos] >= '0' && raw[pos] <= '9') {
		const std::size_t wStart = pos;
		while (pos < raw.size() && raw[pos] >= '0' && raw[pos] <= '9')
			++pos;
		std::size_t w = 0;
		const char *end = raw.data() + pos;
		auto [ptr, ec] = std::from_chars(raw.data() + wStart, end, w);
		if (ec != std::errc{} || ptr != end || w > maxStringBytes) {
			const bool isMemLimit = (ec == std::errc::result_out_of_range) ||
				(ec == std::errc{} && w > maxStringBytes);
			return std::unexpected(
				FormatError{isMemLimit ? "Limit" : "Formatting",
					isMemLimit ? "format width exceeds string memory budget"
							   : "invalid format width"});
		}
		spec.width = w;
	}

	if (pos < raw.size() && raw[pos] == '.') {
		++pos;
		if (pos >= raw.size() || raw[pos] < '0' || raw[pos] > '9') {
			return std::unexpected(FormatError{
				"Formatting", "missing precision digits in format specifier"});
		}
		const std::size_t pStart = pos;
		while (pos < raw.size() && raw[pos] >= '0' && raw[pos] <= '9')
			++pos;
		std::size_t p = 0;
		const char *end = raw.data() + pos;
		auto [ptr, ec] = std::from_chars(raw.data() + pStart, end, p);
		if (ec != std::errc{} || ptr != end || p > 1000000) {
			return std::unexpected(
				FormatError{"Formatting", "format precision is out of range"});
		}
		spec.precision = p;
	}

	if (pos + 1 != raw.size()) {
		return std::unexpected(
			FormatError{"Formatting", "invalid format specifier"});
	}

	const char t = raw[pos];
	if (t != 'd' && t != 'i' && t != 'u' && t != 'f' && t != 'e' && t != 'g' &&
		t != 's') {
		return std::unexpected(FormatError{
			"Formatting", std::string("unknown format type '") + t + "'"});
	}
	spec.type = t;

	if (spec.type == 's') {
		if (spec.zeroPad) {
			return std::unexpected(FormatError{
				"Formatting", "zero padding is not permitted with 's'"});
		}
		if (spec.precision.has_value()) {
			return std::unexpected(FormatError{
				"Formatting", "precision is not permitted with 's'"});
		}
	} else if (spec.type == 'd' || spec.type == 'i' || spec.type == 'u') {
		if (spec.precision.has_value()) {
			return std::unexpected(FormatError{
				"Formatting", "precision is only permitted with f, e, or g"});
		}
	}

	return spec;
}

std::expected<std::string, FormatError> formatValueDefault(
	const Value &v, std::size_t maxStringBytes) {
	std::string out;
	switch (v.kind()) {
	case Value::Kind::Int:
		out = std::to_string(v.asInt());
		break;
	case Value::Kind::Float:
		out = formatFloatDefault(v.asFloat());
		break;
	case Value::Kind::Bool:
		out = v.asBool() ? "true" : "false";
		break;
	case Value::Kind::String:
		out = v.asString();
		break;
	case Value::Kind::List:
	case Value::Kind::Object:
		return std::unexpected(FormatError{"Formatting",
			std::string("cannot interpolate ") +
				std::string(toString(v.kind())) + " value"});
	}

	if (out.size() > maxStringBytes) {
		return std::unexpected(
			FormatError{"Limit", "interpolated string exceeds memory budget"});
	}
	return out;
}

std::expected<std::string, FormatError> formatValueWithSpec(
	const Value &v, const FormatSpec &spec, std::size_t maxStringBytes) {
	std::string body;

	switch (spec.type) {
	case 'd':
	case 'i': {
		if (!v.isInt()) {
			return std::unexpected(FormatError{
				"Formatting", "format specifier 'd'/'i' requires int64"});
		}
		body = std::to_string(v.asInt());
		break;
	}
	case 'u': {
		if (!v.isInt() || v.asInt() < 0) {
			return std::unexpected(FormatError{"Formatting",
				"format specifier 'u' requires non-negative int64"});
		}
		body = std::to_string(static_cast<std::uint64_t>(v.asInt()));
		break;
	}
	case 's': {
		if (!v.isString()) {
			return std::unexpected(FormatError{
				"Formatting", "format specifier 's' requires String"});
		}
		body = v.asString();
		break;
	}
	case 'f':
	case 'e':
	case 'g': {
		if (!v.isNumber()) {
			return std::unexpected(FormatError{
				"Formatting", "numeric float specifier requires Number"});
		}
		double d = v.asNumberAsFloat();
		if (d == 0.0)
			d = 0.0; // normalize -0.0 to +0.0

		const int prec = static_cast<int>(spec.precision.value_or(6));
		char buf[1024];

		if (spec.type == 'f') {
			if (prec > 500) {
				// Fallback dynamic buffer for very large precisions
				std::string tmp(static_cast<std::size_t>(prec) + 512, '\0');
				auto [ptr, ec] = std::to_chars(tmp.data(),
					tmp.data() + tmp.size(), d, std::chars_format::fixed, prec);
				if (ec != std::errc{}) {
					return std::unexpected(
						FormatError{"Limit", "formatted float exceeds buffer"});
				}
				body.assign(tmp.data(), ptr);
			} else {
				auto [ptr, ec] = std::to_chars(
					buf, buf + sizeof(buf), d, std::chars_format::fixed, prec);
				if (ec != std::errc{}) {
					return std::unexpected(
						FormatError{"Limit", "formatted float exceeds buffer"});
				}
				body.assign(buf, ptr);
			}
		} else if (spec.type == 'e') {
			std::string tmp(static_cast<std::size_t>(prec) + 64, '\0');
			auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(),
				d, std::chars_format::scientific, prec);
			if (ec != std::errc{}) {
				return std::unexpected(
					FormatError{"Limit", "formatted float exceeds buffer"});
			}
			body.assign(tmp.data(), ptr);
		} else {
			// Section 9.3 'g': precision 0 is treated as 1.
			const int sigDigits = std::max(1, prec);
			std::string tmp(static_cast<std::size_t>(sigDigits) + 64, '\0');
			auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(),
				d, std::chars_format::scientific, sigDigits - 1);
			if (ec != std::errc{}) {
				return std::unexpected(
					FormatError{"Limit", "formatted float exceeds buffer"});
			}
			bool neg = false;
			std::string digits;
			int exp = 0;
			if (!parseSciParts(
					std::string_view(tmp.data(), ptr), neg, digits, exp)) {
				return std::unexpected(
					FormatError{"Formatting", "failed to format float"});
			}
			if (exp >= -4 && exp < sigDigits) {
				body = renderScientificMantissaToFixed(
					neg, digits, exp, sigDigits - 1 - exp, true);
			} else {
				body = formatScientificCanonical(neg, digits, exp, true);
			}
		}
		break;
	}
	}

	return applyWidthPadding(std::move(body), spec, maxStringBytes);
}

} // namespace jv::detail

namespace jv {

std::string formatFloatDefault(double value) {
	if (value == 0.0)
		return "0.0";

	char buf[64];
	auto [ptr, ec] = std::to_chars(
		buf, buf + sizeof(buf), value, std::chars_format::scientific);
	if (ec != std::errc{})
		return "0.0";

	bool neg = false;
	std::string digits;
	int exp = 0;
	if (!detail::parseSciParts(std::string_view(buf, ptr), neg, digits, exp))
		return std::string(buf, ptr);

	if (exp >= -4 && exp <= 15) {
		const int fracDigits =
			std::max(0, static_cast<int>(digits.size()) - 1 - exp);
		std::string out = detail::renderScientificMantissaToFixed(
			neg, digits, exp, fracDigits, false);
		if (out.find('.') == std::string::npos)
			out += ".0";
		return out;
	}

	return detail::formatScientificCanonical(neg, digits, exp, false);
}

} // namespace jv
