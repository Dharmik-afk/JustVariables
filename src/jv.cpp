module jv;

import std;
import :eval;

namespace jv {

namespace {
const std::string kEmptyString;
const std::optional<std::string> kNullOptStr;
const std::optional<std::filesystem::path> kNullOptPath;
const std::vector<Field> kEmptyFields;

void upsertFieldSpec(std::vector<FieldSpec> &fields, std::string name,
	bool required, std::optional<Value::Kind> kind) {
	for (auto &f : fields) {
		if (f.name == name) {
			f.required = required;
			f.kind = kind;
			return;
		}
	}
	fields.push_back(FieldSpec{std::move(name), required, kind});
}

struct ObjectCollector {
	std::optional<std::string_view> filterType;
	std::unordered_set<std::uint64_t> seenIds;
	std::unordered_set<const ObjectData *> seenPtrs;
	std::unordered_set<const Document *> seenDocs;
	std::vector<Object> out;

	bool markSeen(const Object &obj) {
		if (obj.id() != 0)
			return seenIds.insert(obj.id()).second;
		if (obj.data)
			return seenPtrs.insert(obj.data.get()).second;
		return true;
	}

	void visitValue(const Value &v, bool recursive) {
		if (const Object *obj = v.tryObject()) {
			if (!markSeen(*obj))
				return;
			if (!filterType.has_value() || obj->is(*filterType))
				out.push_back(*obj);
			if (recursive) {
				for (const auto &f : obj->fields())
					visitValue(f.value, true);
			}
			return;
		}
		if (recursive) {
			if (const List *lst = v.tryList()) {
				for (const auto &elem : *lst)
					visitValue(elem, true);
			}
		}
	}

	void visitDoc(const Document &doc, bool includeImports, bool recursive) {
		if (!seenDocs.insert(&doc).second)
			return;
		for (const auto &d : doc.declarations)
			visitValue(d.value, recursive);
		if (includeImports) {
			for (const auto &imp : doc.imports) {
				if (imp.document)
					visitDoc(*imp.document, true, recursive);
			}
		}
	}
};

} // namespace

std::string Diagnostic::format() const {
	std::ostringstream os;
	if (!location.document.empty()) {
		os << location.document << ":" << location.line << ":"
		   << location.column << ": ";
	}
	if (severity == DiagnosticSeverity::Warning)
		os << "warning: ";
	else if (severity == DiagnosticSeverity::Info)
		os << "info: ";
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

bool Object::is(std::string_view typeName) const noexcept {
	return type() == typeName;
}

bool Object::contains(std::string_view name) const noexcept {
	return findField(name) != nullptr;
}

std::optional<std::int64_t> Object::getInt(
	std::string_view name) const noexcept {
	if (const Value *v = findField(name))
		return v->tryInt();
	return std::nullopt;
}

std::optional<double> Object::getFloat(std::string_view name) const noexcept {
	if (const Value *v = findField(name))
		return v->tryFloat();
	return std::nullopt;
}

std::optional<double> Object::getNumber(std::string_view name) const noexcept {
	if (const Value *v = findField(name))
		return v->tryNumber();
	return std::nullopt;
}

std::optional<bool> Object::getBool(std::string_view name) const noexcept {
	if (const Value *v = findField(name))
		return v->tryBool();
	return std::nullopt;
}

std::optional<std::string_view> Object::getString(
	std::string_view name) const noexcept {
	if (const Value *v = findField(name))
		return v->tryString();
	return std::nullopt;
}

const List *Object::getList(std::string_view name) const noexcept {
	if (const Value *v = findField(name))
		return v->tryList();
	return nullptr;
}

const Object *Object::getObject(std::string_view name) const noexcept {
	if (const Value *v = findField(name))
		return v->tryObject();
	return nullptr;
}

const Object *Object::getObject(
	std::string_view name, std::string_view expectedType) const noexcept {
	if (const Object *obj = getObject(name); obj && obj->is(expectedType))
		return obj;
	return nullptr;
}

std::optional<std::vector<std::string>> Object::getStringList(
	std::string_view name) const {
	if (const Value *v = findField(name))
		return v->tryStringList();
	return std::nullopt;
}

std::int64_t Object::intOr(
	std::string_view name, std::int64_t fallback) const noexcept {
	return getInt(name).value_or(fallback);
}

double Object::floatOr(std::string_view name, double fallback) const noexcept {
	return getFloat(name).value_or(fallback);
}

double Object::numberOr(std::string_view name, double fallback) const noexcept {
	return getNumber(name).value_or(fallback);
}

bool Object::boolOr(std::string_view name, bool fallback) const noexcept {
	return getBool(name).value_or(fallback);
}

std::string_view Object::stringOr(
	std::string_view name, std::string_view fallback) const noexcept {
	return getString(name).value_or(fallback);
}

std::optional<std::int64_t> Value::tryInt() const noexcept {
	if (isInt())
		return asInt();
	return std::nullopt;
}

std::optional<double> Value::tryFloat() const noexcept {
	if (isFloat())
		return asFloat();
	return std::nullopt;
}

std::optional<double> Value::tryNumber() const noexcept {
	if (isNumber())
		return asNumberAsFloat();
	return std::nullopt;
}

std::optional<bool> Value::tryBool() const noexcept {
	if (isBool())
		return asBool();
	return std::nullopt;
}

std::optional<std::string_view> Value::tryString() const noexcept {
	if (isString())
		return std::string_view(asString());
	return std::nullopt;
}

const List *Value::tryList() const noexcept {
	return isList() ? &asList() : nullptr;
}

const Object *Value::tryObject() const noexcept {
	return isObject() ? &asObject() : nullptr;
}

std::optional<std::vector<std::string>> Value::tryStringList() const {
	const List *lst = tryList();
	if (!lst)
		return std::nullopt;
	std::vector<std::string> out;
	out.reserve(lst->size());
	for (const auto &elem : *lst) {
		auto s = elem.tryString();
		if (!s)
			return std::nullopt;
		out.emplace_back(*s);
	}
	return out;
}

std::int64_t Value::intOr(std::int64_t fallback) const noexcept {
	return tryInt().value_or(fallback);
}

double Value::floatOr(double fallback) const noexcept {
	return tryFloat().value_or(fallback);
}

double Value::numberOr(double fallback) const noexcept {
	return tryNumber().value_or(fallback);
}

bool Value::boolOr(bool fallback) const noexcept {
	return tryBool().value_or(fallback);
}

std::string_view Value::stringOr(std::string_view fallback) const noexcept {
	return tryString().value_or(fallback);
}

ObjectSchema &ObjectSchema::require(
	std::string name, std::optional<Value::Kind> kind) {
	upsertFieldSpec(fields, std::move(name), true, kind);
	return *this;
}

ObjectSchema &ObjectSchema::optional(
	std::string name, std::optional<Value::Kind> kind) {
	upsertFieldSpec(fields, std::move(name), false, kind);
	return *this;
}

ObjectSchema &ObjectSchema::allowUnknown(bool allow) noexcept {
	allowUnknownFields = allow;
	return *this;
}

const FieldSpec *ObjectSchema::findField(std::string_view name) const noexcept {
	for (const auto &f : fields) {
		if (f.name == name)
			return &f;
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

const Document *Document::imported(std::string_view alias) const noexcept {
	for (const auto &imp : imports) {
		if (imp.alias == alias)
			return imp.document.get();
	}
	return nullptr;
}

bool Document::contains(std::string_view name) const noexcept {
	return find(name) != nullptr;
}

std::vector<Object> Document::objects(ObjectScope scope) const {
	ObjectCollector collector;
	const bool includeImports =
		(scope == ObjectScope::TopLevelAndImports || scope == ObjectScope::All);
	const bool recursive =
		(scope == ObjectScope::Recursive || scope == ObjectScope::All);
	collector.visitDoc(*this, includeImports, recursive);
	return std::move(collector.out);
}

std::vector<Object> Document::objects(
	std::string_view typeName, ObjectScope scope) const {
	ObjectCollector collector;
	collector.filterType = typeName;
	const bool includeImports =
		(scope == ObjectScope::TopLevelAndImports || scope == ObjectScope::All);
	const bool recursive =
		(scope == ObjectScope::Recursive || scope == ObjectScope::All);
	collector.visitDoc(*this, includeImports, recursive);
	return std::move(collector.out);
}

const Object *Document::findObject(std::string_view name) const noexcept {
	return getObject(name);
}

const Object *Document::findObject(
	std::string_view name, std::string_view expectedType) const noexcept {
	return getObject(name, expectedType);
}

std::optional<std::int64_t> Document::getInt(
	std::string_view name) const noexcept {
	if (const Value *v = find(name))
		return v->tryInt();
	return std::nullopt;
}

std::optional<double> Document::getFloat(std::string_view name) const noexcept {
	if (const Value *v = find(name))
		return v->tryFloat();
	return std::nullopt;
}

std::optional<double> Document::getNumber(
	std::string_view name) const noexcept {
	if (const Value *v = find(name))
		return v->tryNumber();
	return std::nullopt;
}

std::optional<bool> Document::getBool(std::string_view name) const noexcept {
	if (const Value *v = find(name))
		return v->tryBool();
	return std::nullopt;
}

std::optional<std::string_view> Document::getString(
	std::string_view name) const noexcept {
	if (const Value *v = find(name))
		return v->tryString();
	return std::nullopt;
}

const List *Document::getList(std::string_view name) const noexcept {
	if (const Value *v = find(name))
		return v->tryList();
	return nullptr;
}

const Object *Document::getObject(std::string_view name) const noexcept {
	if (const Value *v = find(name))
		return v->tryObject();
	return nullptr;
}

const Object *Document::getObject(
	std::string_view name, std::string_view expectedType) const noexcept {
	if (const Object *obj = getObject(name); obj && obj->is(expectedType))
		return obj;
	return nullptr;
}

std::optional<std::vector<std::string>> Document::getStringList(
	std::string_view name) const {
	if (const Value *v = find(name))
		return v->tryStringList();
	return std::nullopt;
}

std::int64_t Document::intOr(
	std::string_view name, std::int64_t fallback) const noexcept {
	return getInt(name).value_or(fallback);
}

double Document::floatOr(
	std::string_view name, double fallback) const noexcept {
	return getFloat(name).value_or(fallback);
}

double Document::numberOr(
	std::string_view name, double fallback) const noexcept {
	return getNumber(name).value_or(fallback);
}

bool Document::boolOr(std::string_view name, bool fallback) const noexcept {
	return getBool(name).value_or(fallback);
}

std::string_view Document::stringOr(
	std::string_view name, std::string_view fallback) const noexcept {
	return getString(name).value_or(fallback);
}

ObjectSchema &Parser::registerObject(std::string type) {
	auto &schema = options_.objectSchemas[type];
	schema.type = std::move(type);
	return schema;
}

Parser &Parser::registerObject(ObjectSchema schema) {
	std::string key = schema.type;
	options_.objectSchemas.insert_or_assign(std::move(key), std::move(schema));
	return *this;
}

Parser &Parser::unknownObjectPolicy(UnknownObjectPolicy policy) noexcept {
	options_.unknownObjectPolicy = policy;
	return *this;
}

HostNamespace &Parser::addHostNamespace(std::string name) {
	return options_.hostNamespaces[std::move(name)];
}

Parser &Parser::addHostNamespace(std::string name, HostNamespace ns) {
	options_.hostNamespaces.insert_or_assign(std::move(name), std::move(ns));
	return *this;
}

Parser &Parser::sandboxRoot(std::filesystem::path root) {
	options_.sandboxRoot = std::move(root);
	return *this;
}

Parser &Parser::clearSandboxRoot() noexcept {
	options_.sandboxRoot.reset();
	return *this;
}

Parser &Parser::allowFilesystemImports(bool allow) noexcept {
	options_.allowFilesystemImports = allow;
	return *this;
}

Parser &Parser::limits(Limits limits) noexcept {
	options_.limits = limits;
	return *this;
}

Parser &Parser::withPolicy(PolicyMode policy) noexcept {
	options_.policy = policy;
	return *this;
}

std::expected<Document, ErrorReport> Parser::parseString(
	std::string_view source, std::string documentName) const {
	return detail::evaluateStringImpl(
		source, std::move(documentName), options_);
}

std::expected<Document, ErrorReport> Parser::parseFile(
	const std::filesystem::path &path) const {
	return detail::evaluateFileImpl(path, options_);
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
