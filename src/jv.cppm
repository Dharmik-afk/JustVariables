module;

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

export module jv;

export import :types;

export namespace jv {

class Parser {
  public:
	Parser() = default;
	explicit Parser(EvalOptions options) : options_(std::move(options)) {}

	ObjectSchema &registerObject(std::string type);
	Parser &registerObject(ObjectSchema schema);
	Parser &unknownObjectPolicy(UnknownObjectPolicy policy) noexcept;

	HostNamespace &addHostNamespace(std::string name);
	Parser &addHostNamespace(std::string name, HostNamespace ns);
	Parser &sandboxRoot(std::filesystem::path root);
	Parser &clearSandboxRoot() noexcept;
	Parser &allowFilesystemImports(bool allow = true) noexcept;
	Parser &limits(Limits limits) noexcept;

	const EvalOptions &options() const noexcept { return options_; }
	EvalOptions &options() noexcept { return options_; }

	std::expected<Document, ErrorReport> parseString(
		std::string_view source, std::string documentName = "<memory>") const;

	std::expected<Document, ErrorReport> parseFile(
		const std::filesystem::path &path) const;

  private:
	EvalOptions options_;
};

std::expected<Document, ErrorReport> parseString(std::string_view source,
	std::string documentName = "<memory>", const EvalOptions &options = {});

std::expected<Document, ErrorReport> parseFile(
	const std::filesystem::path &path, const EvalOptions &options = {});

} // namespace jv
