module;

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

module jv:eval;

import :types;

namespace jv::detail {

std::expected<Document, ErrorReport> evaluateStringImpl(std::string_view source,
	std::string documentName, const EvalOptions &options);

std::expected<Document, ErrorReport> evaluateFileImpl(
	const std::filesystem::path &path, const EvalOptions &options);

} // namespace jv::detail
