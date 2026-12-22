export module jv:types;

import std;

export namespace jv {

struct SourceLocation {
	std::string document;
	std::size_t line = 1;
	std::size_t column = 1;
};

enum class DiagnosticSeverity {
	Error,
	Warning,
	Info,
};

struct Diagnostic {
	std::string category;
	std::string message;
	SourceLocation location;
	DiagnosticSeverity severity = DiagnosticSeverity::Error;

	std::string format() const;
};

struct ErrorReport {
	std::vector<Diagnostic> diagnostics;
	bool truncated = false;
	std::vector<Diagnostic> warnings;
	bool warningsTruncated = false;

	std::string format() const;
	std::string_view primaryMessage() const noexcept {
		if (diagnostics.empty())
			return "";
		return diagnostics.front().message;
	}
};

struct Field;
struct ObjectData;
struct Value;
using List = std::vector<Value>;

struct Object {
	std::shared_ptr<const ObjectData> data;

	std::uint64_t id() const noexcept;
	const std::string &type() const noexcept;
	const std::optional<std::string> &declaredName() const noexcept;
	const std::optional<std::filesystem::path> &sourceDir() const noexcept;
	const std::vector<Field> &fields() const noexcept;
	const Value *findField(std::string_view name) const noexcept;

	bool is(std::string_view typeName) const noexcept;
	bool contains(std::string_view name) const noexcept;

	std::optional<std::int64_t> getInt(std::string_view name) const noexcept;
	std::optional<double> getFloat(std::string_view name) const noexcept;
	std::optional<double> getNumber(std::string_view name) const noexcept;
	std::optional<bool> getBool(std::string_view name) const noexcept;
	std::optional<std::string_view> getString(
		std::string_view name) const noexcept;
	const List *getList(std::string_view name) const noexcept;
	const Object *getObject(std::string_view name) const noexcept;
	const Object *getObject(
		std::string_view name, std::string_view expectedType) const noexcept;
	std::optional<std::vector<std::string>> getStringList(
		std::string_view name) const;

	std::int64_t intOr(
		std::string_view name, std::int64_t fallback = 0) const noexcept;
	double floatOr(std::string_view name, double fallback = 0.0) const noexcept;
	double numberOr(
		std::string_view name, double fallback = 0.0) const noexcept;
	bool boolOr(std::string_view name, bool fallback = false) const noexcept;
	std::string_view stringOr(
		std::string_view name, std::string_view fallback = {}) const noexcept;
};

struct Value {
	enum class Kind { Int, Float, String, Bool, List, Object };

	using Storage =
		std::variant<std::int64_t, double, std::string, bool, List, jv::Object>;

	Storage data;

	Kind kind() const noexcept { return static_cast<Kind>(data.index()); }

	bool isInt() const noexcept { return kind() == Kind::Int; }
	bool isFloat() const noexcept { return kind() == Kind::Float; }
	bool isNumber() const noexcept { return isInt() || isFloat(); }
	bool isString() const noexcept { return kind() == Kind::String; }
	bool isBool() const noexcept { return kind() == Kind::Bool; }
	bool isList() const noexcept { return kind() == Kind::List; }
	bool isObject() const noexcept { return kind() == Kind::Object; }

	std::int64_t asInt() const { return std::get<std::int64_t>(data); }
	double asFloat() const { return std::get<double>(data); }
	double asNumberAsFloat() const {
		return isInt() ? static_cast<double>(asInt()) : asFloat();
	}
	const std::string &asString() const { return std::get<std::string>(data); }
	std::u8string asU8String() const {
		const auto &s = asString();
		return std::u8string(
			reinterpret_cast<const char8_t *>(s.data()), s.size());
	}
	bool asBool() const { return std::get<bool>(data); }
	const List &asList() const { return std::get<List>(data); }
	List &asList() { return std::get<List>(data); }
	const jv::Object &asObject() const { return std::get<jv::Object>(data); }

	std::optional<std::int64_t> tryInt() const noexcept;
	std::optional<double> tryFloat() const noexcept;
	std::optional<double> tryNumber() const noexcept;
	std::optional<bool> tryBool() const noexcept;
	std::optional<std::string_view> tryString() const noexcept;
	const List *tryList() const noexcept;
	const jv::Object *tryObject() const noexcept;
	std::optional<std::vector<std::string>> tryStringList() const;

	std::int64_t intOr(std::int64_t fallback = 0) const noexcept;
	double floatOr(double fallback = 0.0) const noexcept;
	double numberOr(double fallback = 0.0) const noexcept;
	bool boolOr(bool fallback = false) const noexcept;
	std::string_view stringOr(std::string_view fallback = {}) const noexcept;

	static Value makeInt(std::int64_t v) { return Value{v}; }
	static Value makeFloat(double v) { return Value{v}; }
	static Value makeString(std::string v) { return Value{std::move(v)}; }
	static Value makeString(std::u8string_view v) {
		return Value{
			std::string(reinterpret_cast<const char *>(v.data()), v.size())};
	}
	static Value makeBool(bool v) { return Value{v}; }
	static Value makeList(List v) { return Value{std::move(v)}; }
	static Value makeObject(jv::Object v) { return Value{std::move(v)}; }
};

struct Field {
	std::string name;
	Value value;
};

struct ObjectData {
	std::uint64_t id = 0;
	std::string type;
	std::optional<std::string> declaredName;
	std::optional<std::filesystem::path> sourceDir;
	std::vector<Field> fields;
};

inline std::uint64_t Object::id() const noexcept { return data ? data->id : 0; }

std::string_view toString(Value::Kind kind) noexcept;

// Formats a finite IEEE 754 binary64 value using JV v1.3.0 Section 9.2 rules.
std::string formatFloatDefault(double value);

struct HostNamespace {
	std::unordered_map<std::string, Value> members;

	HostNamespace &set(std::string name, Value value) {
		members.insert_or_assign(std::move(name), std::move(value));
		return *this;
	}
};

struct FieldSpec {
	std::string name;
	bool required = false;
	std::optional<Value::Kind> kind;
};

struct ObjectSchema {
	std::string type;
	std::vector<FieldSpec> fields;
	bool allowUnknownFields = false;

	ObjectSchema &require(
		std::string name, std::optional<Value::Kind> kind = std::nullopt);
	ObjectSchema &optional(
		std::string name, std::optional<Value::Kind> kind = std::nullopt);
	ObjectSchema &allowUnknown(bool allow = true) noexcept;
	const FieldSpec *findField(std::string_view name) const noexcept;
};

enum class PolicyMode {
	Strict,
	Permissive,
};

enum class UnknownObjectPolicy {
	Auto,	// Allow unregistered types when objectSchemas is empty; reject
			// otherwise
	Reject, // Reject any unregistered object type
	Allow	// Allow unregistered object types while validating registered ones
};

struct Limits {
	std::size_t maxIdentifierLength = 256;
	std::size_t maxNestingDepth = 64;
	std::size_t maxDependencyDepth = 1000;
	std::size_t maxImportDepth = 64;
	std::size_t maxListElements = 65536;
	std::size_t maxObjectFields = 4096;
	std::size_t maxStringMemoryBytes = 16 * 1024 * 1024;
	std::size_t maxDiagnostics = 5;
	std::size_t maxSelectArms = 4096;
};

struct EvalOptions {
	Limits limits;
	std::optional<std::filesystem::path> sandboxRoot;
	bool allowFilesystemImports = true;
	std::unordered_map<std::string, HostNamespace> hostNamespaces;
	std::unordered_map<std::string, ObjectSchema> objectSchemas;
	UnknownObjectPolicy unknownObjectPolicy = UnknownObjectPolicy::Auto;
	PolicyMode policy = PolicyMode::Permissive;
};

struct Declaration {
	std::string name;
	Value value;
};

enum class ObjectScope { TopLevel, TopLevelAndImports, Recursive, All };

struct Document;

struct ImportedDocument {
	std::string alias;
	std::shared_ptr<const Document> document;
};

struct Document {
	std::filesystem::path path;
	std::vector<Declaration> declarations;
	std::vector<ImportedDocument> imports;
	std::vector<Diagnostic> warnings;
	bool warningsTruncated = false;

	const Value *find(std::string_view name) const noexcept;
	const Document *imported(std::string_view alias) const noexcept;
	bool contains(std::string_view name) const noexcept;

	std::vector<Object> objects(
		ObjectScope scope = ObjectScope::TopLevel) const;
	std::vector<Object> objects(std::string_view typeName,
		ObjectScope scope = ObjectScope::TopLevel) const;

	const Object *findObject(std::string_view name) const noexcept;
	const Object *findObject(
		std::string_view name, std::string_view expectedType) const noexcept;

	std::optional<std::int64_t> getInt(std::string_view name) const noexcept;
	std::optional<double> getFloat(std::string_view name) const noexcept;
	std::optional<double> getNumber(std::string_view name) const noexcept;
	std::optional<bool> getBool(std::string_view name) const noexcept;
	std::optional<std::string_view> getString(
		std::string_view name) const noexcept;
	const List *getList(std::string_view name) const noexcept;
	const Object *getObject(std::string_view name) const noexcept;
	const Object *getObject(
		std::string_view name, std::string_view expectedType) const noexcept;
	std::optional<std::vector<std::string>> getStringList(
		std::string_view name) const;

	std::int64_t intOr(
		std::string_view name, std::int64_t fallback = 0) const noexcept;
	double floatOr(std::string_view name, double fallback = 0.0) const noexcept;
	double numberOr(
		std::string_view name, double fallback = 0.0) const noexcept;
	bool boolOr(std::string_view name, bool fallback = false) const noexcept;
	std::string_view stringOr(
		std::string_view name, std::string_view fallback = {}) const noexcept;
};

} // namespace jv
