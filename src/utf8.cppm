module;

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

module jv:utf8;

import :types;

namespace jv::detail {

struct NormalizedSource {
	std::string text;
	// Byte offsets (in `text`) of line starts for fast 1-based line/col lookup.
	std::vector<std::size_t> lineStarts;
};

bool preprocessUtf8(std::string_view raw, std::string_view docName,
	NormalizedSource &out, std::vector<Diagnostic> &diags, std::size_t maxDiags,
	bool &truncated);

bool isValidUtf8String(std::string_view s) noexcept;

void appendUtf8Scalar(std::uint32_t scalar, std::string &out);

std::size_t countUtf8Scalars(std::string_view s) noexcept;

} // namespace jv::detail
