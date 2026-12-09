module;

#include <expected>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

module jv;

import :eval;

namespace jv {

namespace {
const std::string kEmptyString;
const std::optional<std::string> kNullOptStr;
const std::optional<std::filesystem::path> kNullOptPath;
const std::vector<Field> kEmptyFields;
} // namespace

std::string Diagnostic::format() const {
	std::ostringstream os;
	if (!location.document.empty()) {
		os << location.document << ":" << location.line << ":"
		   << location.column << ": ";
	}
	os << "[" << category << "] " << message;
	return os.str();
}

std::string ErrorReport::format() const {
	std::ostringstream os;
	for (std::size_t i = 0; i < diagnostics.size(); ++i) {
		if (i > 0)
			os << '\n';
		os << diagnostics[i].format();
	}
	if (truncated) {
		if (!diagnostics.empty())
			os << '\n';
		os << "Further errors suppressed.";
	}
	return os.str();
}

const std::string &Object::type() const noexcept {
	return data ? data->type : kEmptyString;
}

const std::optional<std::string> &Object::declaredName() const noexcept {
	return data ? data->declaredName : kNullOptStr;
}

const std::optional<std::filesystem::path> &Object::sourceDir() const noexcept {
	return data ? data->sourceDir : kNullOptPath;
}

const std::vector<Field> &Object::fields() const noexcept {
	return data ? data->fields : kEmptyFields;
}

const Value *Object::findField(std::string_view name) const noexcept {
	if (!data)
		return nullptr;
	for (const auto &f : data->fields) {
		if (f.name == name)
			return &f.value;
	}
	return nullptr;
}

std::string_view toString(Value::Kind kind) noexcept {
	switch (kind) {
	case Value::Kind::Int:
		return "int64";
	case Value::Kind::Float:
		return "float64";
	case Value::Kind::String:
		return "String";
	case Value::Kind::Bool:
		return "Boolean";
	case Value::Kind::List:
		return "List";
	case Value::Kind::Object:
		return "Object";
	}
	return "Unknown";
}

const Value *Document::find(std::string_view name) const noexcept {
	for (const auto &d : declarations) {
		if (d.name == name)
			return &d.value;
	}
	return nullptr;
}

std::expected<Document, ErrorReport> parseString(std::string_view source,
	std::string documentName, const EvalOptions &options) {
	return detail::evaluateStringImpl(source, std::move(documentName), options);
}

std::expected<Document, ErrorReport> parseFile(
	const std::filesystem::path &path, const EvalOptions &options) {
	return detail::evaluateFileImpl(path, options);
}

} // namespace jv
