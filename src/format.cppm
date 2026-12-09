module;

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

module jv:format;

import :types;

namespace jv::detail {

struct FormatSpec {
	bool zeroPad = false;
	std::optional<std::size_t> width;
	std::optional<std::size_t> precision;
	char type = 's'; // d, i, u, f, e, g, s
};

struct FormatError {
	std::string category;
	std::string message;
};

std::expected<FormatSpec, FormatError> parseFormatSpec(
	std::string_view raw, std::size_t maxStringBytes);

std::expected<std::string, FormatError> formatValueDefault(
	const Value &v, std::size_t maxStringBytes);

std::expected<std::string, FormatError> formatValueWithSpec(
	const Value &v, const FormatSpec &spec, std::size_t maxStringBytes);

} // namespace jv::detail
