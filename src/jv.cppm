module;

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

export module jv;

export import :types;

export namespace jv {

std::expected<Document, ErrorReport> parseString(std::string_view source,
	std::string documentName = "<memory>", const EvalOptions &options = {});

std::expected<Document, ErrorReport> parseFile(
	const std::filesystem::path &path, const EvalOptions &options = {});

} // namespace jv
