module jv;

import std;
import :eval;
import :format;
import :lexer;
import :parser;
import :utf8;

namespace jv::detail {

namespace {

enum class EvalState { Unvisited, Evaluating, Done };

enum class StaticState { Unvisited, Checking, Done };

struct StaticType {
	enum class Kind {
		Unknown,
		Int,
		Float,
		Numeric,
		String,
		Bool,
		List,
		Object
	};

	Kind kind = Kind::Unknown;
	std::string objectType;
	std::shared_ptr<const std::unordered_map<std::string, StaticType>> fields;

	bool isNumber() const noexcept {
		return kind == Kind::Int || kind == Kind::Float ||
			kind == Kind::Numeric;
	}
	bool isKnownNonNumber() const noexcept {
		return kind != Kind::Unknown && !isNumber();
	}
	bool isScalarOrUnknown() const noexcept {
		return kind == Kind::Unknown || isNumber() || kind == Kind::String ||
			kind == Kind::Bool;
	}
	std::string displayName() const {
		switch (kind) {
		case Kind::Unknown:
			return "Unknown";
		case Kind::Int:
			return "int64";
		case Kind::Float:
			return "float64";
		case Kind::Numeric:
			return "Number";
		case Kind::String:
			return "String";
		case Kind::Bool:
			return "Boolean";
		case Kind::List:
			return "List";
		case Kind::Object:
			return objectType.empty() ? "Object"
									  : ("Object<" + objectType + ">");
		}
		return "Unknown";
	}
};

struct DocInstance;

struct NamespaceHandle {
	bool isHost = false;
	std::shared_ptr<DocInstance> doc;
	const HostNamespace *host = nullptr;
};

struct Binding {
	bool isNamespace = false;
	Value value;
	NamespaceHandle ns;
};

struct DeclSlot {
	EvalState state = EvalState::Unvisited;
	std::optional<Binding> result;
	StaticState staticState = StaticState::Unvisited;
	std::optional<StaticType> staticType;
};

struct DocInstance {
	std::filesystem::path canonicalPath;
	std::filesystem::path docDir;
	std::filesystem::path logicalDir;
	std::string displayName;
	DocumentAst ast;
	std::unordered_map<std::string, std::size_t> nameToIdx;
	std::vector<DeclSlot> slots;
	std::vector<Declaration> orderedDecls;
	std::vector<std::pair<std::string, std::shared_ptr<DocInstance>>>
		orderedImports;
};

struct ObjectFrame {
	struct FieldSlot {
		const FieldDeclAst *ast = nullptr;
		EvalState state = EvalState::Unvisited;
		std::optional<Value> value;
		StaticState staticState = StaticState::Unvisited;
		std::optional<StaticType> staticType;
	};
	std::unordered_map<std::string, std::size_t> fieldIdx;
	std::vector<FieldSlot> slots;
	std::string activeField;
};

bool isValidAsciiIdent(std::string_view s, std::size_t maxLen) noexcept {
	if (s.empty() || s.size() > maxLen)
		return false;
	const unsigned char c0 = static_cast<unsigned char>(s[0]);
	if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || c0 == '_'))
		return false;
	for (std::size_t i = 1; i < s.size(); ++i) {
		const unsigned char c = static_cast<unsigned char>(s[i]);
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
				(c >= '0' && c <= '9') || c == '_')) {
			return false;
		}
	}
	return true;
}

bool isValidMemberIdent(std::string_view s, std::size_t maxLen) noexcept {
	return isValidAsciiIdent(s, maxLen) && s != "true" && s != "false";
}

bool isValidObjectTypeIdent(std::string_view s, std::size_t maxLen) noexcept {
	return isValidMemberIdent(s, maxLen) && s != "jv" && s != "select";
}

std::strong_ordering compareIntFloat(std::int64_t a, double b) noexcept {
	constexpr double kMinInt64AsDouble = -9223372036854775808.0; // -2^63
	constexpr double kPow2_63 = 9223372036854775808.0;			 // +2^63
	if (b < kMinInt64AsDouble)
		return std::strong_ordering::greater;
	if (b >= kPow2_63)
		return std::strong_ordering::less;

	const double tr = std::trunc(b);
	const auto bi = static_cast<std::int64_t>(tr);
	if (a < bi)
		return std::strong_ordering::less;
	if (a > bi)
		return std::strong_ordering::greater;

	const double rem = b - tr;
	if (rem > 0.0)
		return std::strong_ordering::less;
	if (rem < 0.0)
		return std::strong_ordering::greater;
	return std::strong_ordering::equal;
}

StaticType staticTypeFromValue(const Value &v) {
	StaticType st;
	switch (v.kind()) {
	case Value::Kind::Int:
		st.kind = StaticType::Kind::Int;
		return st;
	case Value::Kind::Float:
		st.kind = StaticType::Kind::Float;
		return st;
	case Value::Kind::String:
		st.kind = StaticType::Kind::String;
		return st;
	case Value::Kind::Bool:
		st.kind = StaticType::Kind::Bool;
		return st;
	case Value::Kind::List:
		st.kind = StaticType::Kind::List;
		return st;
	case Value::Kind::Object: {
		st.kind = StaticType::Kind::Object;
		st.objectType = v.asObject().type();
		auto fmap =
			std::make_shared<std::unordered_map<std::string, StaticType>>();
		for (const auto &f : v.asObject().fields()) {
			fmap->emplace(f.name, staticTypeFromValue(f.value));
		}
		st.fields = std::move(fmap);
		return st;
	}
	}
	return st;
}

std::shared_ptr<const std::unordered_map<std::string, StaticType>>
intersectObjectFields(
	const std::shared_ptr<const std::unordered_map<std::string, StaticType>> &a,
	const std::shared_ptr<const std::unordered_map<std::string, StaticType>> &b,
	const PolicyRules &rules);

StaticType unifyObjectFieldType(
	const StaticType &a, const StaticType &b, const PolicyRules &rules) {
	if (a.kind == StaticType::Kind::Unknown ||
		b.kind == StaticType::Kind::Unknown) {
		return StaticType{StaticType::Kind::Unknown};
	}
	if (a.isNumber() && b.isNumber()) {
		if (a.kind == b.kind)
			return a;
		return StaticType{StaticType::Kind::Numeric};
	}
	if (a.kind != b.kind)
		return StaticType{StaticType::Kind::Unknown};
	if (a.kind == StaticType::Kind::Object) {
		if (a.objectType != b.objectType) {
			if (rules.requireSameObjectBranchType)
				return StaticType{StaticType::Kind::Unknown};
			StaticType out;
			out.kind = StaticType::Kind::Object;
			out.fields = intersectObjectFields(a.fields, b.fields, rules);
			return out;
		}
		StaticType out;
		out.kind = StaticType::Kind::Object;
		out.objectType = a.objectType;
		out.fields = intersectObjectFields(a.fields, b.fields, rules);
		return out;
	}
	return a;
}

std::shared_ptr<const std::unordered_map<std::string, StaticType>>
intersectObjectFields(
	const std::shared_ptr<const std::unordered_map<std::string, StaticType>> &a,
	const std::shared_ptr<const std::unordered_map<std::string, StaticType>> &b,
	const PolicyRules &rules) {
	if (!a || !b)
		return nullptr;
	auto out = std::make_shared<std::unordered_map<std::string, StaticType>>();
	for (const auto &[name, typeA] : *a) {
		auto it = b->find(name);
		if (it != b->end())
			out->emplace(name, unifyObjectFieldType(typeA, it->second, rules));
	}
	return out;
}

std::optional<StaticType> unifyBranchTypes(const StaticType &a,
	const StaticType &b, const PolicyRules &rules, bool &mixedObjectTypes) {
	mixedObjectTypes = false;
	if (a.kind == StaticType::Kind::Unknown) {
		if (b.kind == StaticType::Kind::Object)
			return StaticType{StaticType::Kind::Object, b.objectType, nullptr};
		return b;
	}
	if (b.kind == StaticType::Kind::Unknown) {
		if (a.kind == StaticType::Kind::Object)
			return StaticType{StaticType::Kind::Object, a.objectType, nullptr};
		return a;
	}
	if (a.isNumber() && b.isNumber()) {
		if (a.kind == StaticType::Kind::Int && b.kind == StaticType::Kind::Int)
			return StaticType{StaticType::Kind::Int};
		if (a.kind == StaticType::Kind::Float ||
			b.kind == StaticType::Kind::Float) {
			return StaticType{StaticType::Kind::Float};
		}
		return StaticType{StaticType::Kind::Numeric};
	}
	if (a.kind != b.kind)
		return std::nullopt;
	if (a.kind == StaticType::Kind::Object) {
		if (a.objectType != b.objectType) {
			if (rules.requireSameObjectBranchType)
				return std::nullopt;
			mixedObjectTypes = true;
			StaticType out;
			out.kind = StaticType::Kind::Object;
			out.fields = intersectObjectFields(a.fields, b.fields, rules);
			return out;
		}
		StaticType out;
		out.kind = StaticType::Kind::Object;
		out.objectType = a.objectType;
		out.fields = intersectObjectFields(a.fields, b.fields, rules);
		return out;
	}
	return a;
}

bool areComparableForEquality(
	const StaticType &a, const StaticType &b) noexcept {
	if (!a.isScalarOrUnknown() || !b.isScalarOrUnknown())
		return false;
	if (a.kind == StaticType::Kind::Unknown ||
		b.kind == StaticType::Kind::Unknown) {
		return true;
	}
	if (a.isNumber() && b.isNumber())
		return true;
	return a.kind == b.kind;
}

std::optional<std::int64_t> checkedAddInt64(
	std::int64_t a, std::int64_t b) noexcept {
	constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
	constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
	if ((b > 0 && a > kMax - b) || (b < 0 && a < kMin - b))
		return std::nullopt;
	return a + b;
}

std::optional<std::int64_t> checkedSubInt64(
	std::int64_t a, std::int64_t b) noexcept {
	constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
	constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
	if ((b < 0 && a > kMax + b) || (b > 0 && a < kMin + b))
		return std::nullopt;
	return a - b;
}

std::optional<std::int64_t> checkedMulInt64(
	std::int64_t a, std::int64_t b) noexcept {
	if (a == 0 || b == 0)
		return std::int64_t{0};
	constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
	constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
	if (a > 0) {
		if (b > 0) {
			if (a > kMax / b)
				return std::nullopt;
		} else {
			if (b < kMin / a)
				return std::nullopt;
		}
	} else {
		if (b > 0) {
			if (a < kMin / b)
				return std::nullopt;
		} else {
			if (a < kMax / b)
				return std::nullopt;
		}
	}
	return a * b;
}

bool isWithinSandbox(const std::filesystem::path &target,
	const std::filesystem::path &sandboxRoot) {
	std::error_code ec;
	std::filesystem::path canonRoot =
		std::filesystem::weakly_canonical(sandboxRoot, ec);
	if (ec)
		return false;
	std::filesystem::path canonTarget =
		std::filesystem::weakly_canonical(target, ec);
	if (ec)
		return false;

	auto rootIt = canonRoot.begin();
	auto targetIt = canonTarget.begin();
	for (; rootIt != canonRoot.end(); ++rootIt, ++targetIt) {
		if (targetIt == canonTarget.end() || *rootIt != *targetIt)
			return false;
	}
	return true;
}

struct SeenLiterals {
	std::unordered_set<std::int64_t> ints;
	std::unordered_set<double> nonIntFloats;
	std::unordered_set<std::string> strings;
	bool seenTrue = false;
	bool seenFalse = false;

	bool insert(const Value &v) {
		if (v.isInt())
			return ints.insert(v.asInt()).second;
		if (v.isFloat()) {
			constexpr double kMinInt64AsDouble = -9223372036854775808.0;
			constexpr double kPow2_63 = 9223372036854775808.0;
			const double d = (v.asFloat() == 0.0) ? 0.0 : v.asFloat();
			if (std::isfinite(d) && std::trunc(d) == d &&
				d >= kMinInt64AsDouble && d < kPow2_63) {
				return ints.insert(static_cast<std::int64_t>(d)).second;
			}
			return nonIntFloats.insert(d).second;
		}
		if (v.isString())
			return strings.insert(v.asString()).second;
		if (v.isBool()) {
			if (v.asBool()) {
				if (seenTrue)
					return false;
				seenTrue = true;
				return true;
			}
			if (seenFalse)
				return false;
			seenFalse = true;
			return true;
		}
		return true;
	}
};

std::optional<Value> extractLiteralScalar(const ExprAst &expr) {
	return std::visit(
		[](const auto &node) -> std::optional<Value> {
			using T = std::decay_t<decltype(node)>;
			if constexpr (std::is_same_v<T, IntExprAst>) {
				return Value::makeInt(node.value);
			} else if constexpr (std::is_same_v<T, FloatExprAst>) {
				return Value::makeFloat(node.value);
			} else if constexpr (std::is_same_v<T, BoolExprAst>) {
				return Value::makeBool(node.value);
			} else if constexpr (std::is_same_v<T, StrLitExprAst>) {
				return Value::makeString(node.text);
			} else if constexpr (std::is_same_v<T, InterpStrExprAst>) {
				std::string text;
				for (const auto &piece : node.pieces) {
					if (piece.isInterp)
						return std::nullopt;
					text.append(piece.literal);
				}
				return Value::makeString(std::move(text));
			} else if constexpr (std::is_same_v<T, UnaryExprAst>) {
				auto inner = extractLiteralScalar(*node.rhs);
				if (!inner.has_value() || !inner->isNumber())
					return std::nullopt;
				if (node.op == '+')
					return inner;
				if (inner->isInt()) {
					auto neg = checkedSubInt64(0, inner->asInt());
					if (!neg.has_value())
						return std::nullopt;
					return Value::makeInt(*neg);
				}
				return Value::makeFloat(-inner->asFloat());
			} else {
				return std::nullopt;
			}
		},
		expr.data);
}

class Evaluator {
  public:
	Evaluator(const EvalOptions &options, std::vector<Diagnostic> &diags,
		bool &truncated, std::vector<Diagnostic> &warnings,
		bool &warningsTruncated)
		: options_(options), rules_(resolvePolicy(options.policy)),
		  diags_(diags), truncated_(truncated), warnings_(warnings),
		  warningsTruncated_(warningsTruncated) {}

	std::shared_ptr<DocInstance> loadAndEvalFile(
		const std::filesystem::path &path,
		const std::filesystem::path &logicalDir,
		const SourceLocation &importLoc, bool isRoot) {
		std::error_code ec;
		std::filesystem::path absPath = path.is_absolute()
			? path
			: (std::filesystem::current_path(ec) / path);
		std::filesystem::path canonPath =
			std::filesystem::weakly_canonical(absPath, ec);
		if (ec)
			canonPath = absPath.lexically_normal();

		if (!isRoot && options_.sandboxRoot.has_value() &&
			!isWithinSandbox(canonPath, *options_.sandboxRoot)) {
			addDiag("Composition (jv)",
				"import path escapes configured sandbox root: " +
					path.generic_string(),
				importLoc);
			return nullptr;
		}

		for (const auto &active : activeImports_) {
			if (active == canonPath) {
				addDiag("Composition (jv)",
					"circular document import detected: " +
						path.generic_string(),
					importLoc);
				return nullptr;
			}
		}

		if (auto cacheIt = importCache_.find(canonPath.generic_string());
			cacheIt != importCache_.end()) {
			return cacheIt->second;
		}

		if (activeImports_.size() >= options_.limits.maxImportDepth) {
			addDiag(
				"Limit", "maximum import nesting depth exceeded", importLoc);
			return nullptr;
		}

		std::ifstream in(canonPath, std::ios::binary);
		if (!in) {
			addDiag("Composition (jv)",
				"cannot open JV document '" + path.generic_string() + "'",
				importLoc);
			return nullptr;
		}
		std::ostringstream ss;
		ss << in.rdbuf();
		std::string raw = ss.str();

		std::filesystem::path dir = canonPath.parent_path();
		auto doc = parseAndInitDoc(
			raw, path.generic_string(), canonPath, dir, logicalDir);
		if (!doc)
			return nullptr;

		activeImports_.push_back(canonPath);
		const bool evalOk = evalAllInDoc(*doc);
		activeImports_.pop_back();

		if (!evalOk)
			return nullptr;

		importCache_.emplace(canonPath.generic_string(), doc);
		return doc;
	}

	std::shared_ptr<DocInstance> evalRootString(
		std::string_view raw, const std::string &docName) {
		if (!validateObjectSchemas())
			return nullptr;
		std::error_code ec;
		std::filesystem::path cwd = std::filesystem::current_path(ec);
		auto doc = parseAndInitDoc(raw, docName, std::filesystem::path{}, cwd,
			std::filesystem::path{});
		if (!doc)
			return nullptr;
		if (!evalAllInDoc(*doc))
			return nullptr;
		return doc;
	}

	bool validateObjectSchemas() {
		const SourceLocation hostLoc{"<host>", 1, 1};
		for (const auto &[key, schema] : options_.objectSchemas) {
			if (!isValidObjectTypeIdent(
					key, options_.limits.maxIdentifierLength)) {
				addDiag("Schema",
					"invalid object schema type identifier '" + key + "'",
					hostLoc);
				return false;
			}
			if (!schema.type.empty() && schema.type != key) {
				addDiag("Schema",
					"object schema type '" + schema.type +
						"' does not match registered key '" + key + "'",
					hostLoc);
				return false;
			}
			for (const auto &field : schema.fields) {
				if (!isValidMemberIdent(
						field.name, options_.limits.maxIdentifierLength)) {
					addDiag("Schema",
						"invalid field identifier '" + field.name +
							"' in object schema '" + key + "'",
						hostLoc);
					return false;
				}
			}
		}
		return true;
	}

  private:
	void addDiag(std::string category, std::string msg, SourceLocation loc) {
		if (diags_.size() >= options_.limits.maxDiagnostics) {
			truncated_ = true;
			return;
		}
		diags_.push_back(
			Diagnostic{std::move(category), std::move(msg), std::move(loc)});
	}

	void addWarning(std::string category, std::string msg, SourceLocation loc) {
		if (warnings_.size() >= options_.limits.maxDiagnostics) {
			warningsTruncated_ = true;
			return;
		}
		warnings_.push_back(Diagnostic{std::move(category), std::move(msg),
			std::move(loc), DiagnosticSeverity::Warning});
	}

	std::optional<double> convertIntToFloat(
		std::int64_t n, const SourceLocation &loc) {
		constexpr std::int64_t kExactIntLimit = 1LL << 53;
		const double d = static_cast<double>(n);
		if ((n < -kExactIntLimit || n > kExactIntLimit) &&
			compareIntFloat(n, d) != std::strong_ordering::equal) {
			if (rules_.rejectIntToFloatPrecisionLoss) {
				addDiag("Evaluation / Arithmetic",
					"int64 to float64 conversion loses precision", loc);
				return std::nullopt;
			}
			addWarning("Evaluation / Arithmetic",
				"int64 to float64 conversion loses precision (IEEE 754 "
				"rounding applied)",
				loc);
		}
		return d;
	}

	bool atDiagCap() const noexcept { return truncated_; }

	bool reserveStringMemory(std::size_t bytes, const SourceLocation &loc) {
		const std::size_t budget = options_.limits.maxStringMemoryBytes;
		if (bytes > budget || allocatedStringBytes_ > budget - bytes) {
			addDiag("Limit", "string memory budget exceeded", loc);
			return false;
		}
		allocatedStringBytes_ += bytes;
		return true;
	}

	std::shared_ptr<DocInstance> parseAndInitDoc(std::string_view raw,
		const std::string &displayName, const std::filesystem::path &canonPath,
		const std::filesystem::path &docDir,
		const std::filesystem::path &logicalDir) {
		NormalizedSource norm;
		if (!preprocessUtf8(raw, displayName, norm, diags_,
				options_.limits.maxDiagnostics, truncated_)) {
			return nullptr;
		}

		std::vector<Token> tokens;
		if (!lexDocument(norm.text, displayName, options_.limits, tokens,
				diags_, truncated_)) {
			return nullptr;
		}

		auto doc = std::make_shared<DocInstance>();
		doc->canonicalPath = canonPath;
		doc->docDir = docDir;
		doc->logicalDir = logicalDir;
		doc->displayName = displayName;

		if (!parseDocument(tokens, displayName, options_.limits,
				options_.policy, doc->ast, diags_, truncated_, warnings_,
				warningsTruncated_)) {
			return nullptr;
		}

		doc->slots.resize(doc->ast.declarations.size());
		bool ok = true;
		for (std::size_t i = 0; i < doc->ast.declarations.size(); ++i) {
			const auto &d = doc->ast.declarations[i];
			if (!doc->nameToIdx.emplace(d.name, i).second) {
				addDiag("Declaration / Scope",
					"duplicate top-level declaration '" + d.name + "'",
					d.nameLoc);
				ok = false;
				if (atDiagCap())
					return nullptr;
			}
		}
		if (!ok)
			return nullptr;
		return doc;
	}

	bool evalAllInDoc(DocInstance &doc) {
		bool ok = true;
		doc.orderedDecls.clear();
		doc.orderedImports.clear();
		for (std::size_t i = 0; i < doc.ast.declarations.size(); ++i) {
			auto b = evalDecl(doc, i);
			if (!b.has_value()) {
				ok = false;
				if (atDiagCap())
					return false;
				continue;
			}
			if (!b->isNamespace) {
				doc.orderedDecls.push_back(
					Declaration{doc.ast.declarations[i].name, b->value});
			} else if (!b->ns.isHost && b->ns.doc != nullptr) {
				doc.orderedImports.emplace_back(
					doc.ast.declarations[i].name, b->ns.doc);
			}
		}
		return ok && diags_.empty();
	}

	std::optional<Binding> evalDecl(DocInstance &doc, std::size_t idx) {
		DeclSlot &slot = doc.slots[idx];
		const DeclAst &decl = doc.ast.declarations[idx];

		if (slot.state == EvalState::Done)
			return slot.result;

		if (slot.state == EvalState::Evaluating) {
			addDiag("Declaration / Scope",
				"circular dependency involving '" + decl.name + "'",
				decl.nameLoc);
			return std::nullopt;
		}

		if (activeStaticDecls_.size() + activeDecls_.size() >=
			options_.limits.maxDependencyDepth) {
			addDiag("Limit", "reference dependency chain length exceeds limit",
				decl.nameLoc);
			return std::nullopt;
		}

		if (!staticCheckDecl(doc, idx).has_value()) {
			slot.state = EvalState::Done;
			slot.result = std::nullopt;
			return std::nullopt;
		}

		slot.state = EvalState::Evaluating;
		activeDecls_.push_back(decl.name);

		std::optional<Binding> out;
		if (decl.isJvImport) {
			auto ns = evalJvImport(doc, decl);
			if (ns.has_value()) {
				Binding b;
				b.isNamespace = true;
				b.ns = std::move(*ns);
				out = std::move(b);
			}
		} else {
			auto val = evalExpr(doc, nullptr, *decl.value,
				std::optional<std::string>(decl.name));
			if (val.has_value()) {
				Binding b;
				b.isNamespace = false;
				b.value = std::move(*val);
				out = std::move(b);
			}
		}

		activeDecls_.pop_back();
		if (out.has_value()) {
			slot.state = EvalState::Done;
			slot.result = out;
			return out;
		}
		// Keep state Evaluating or mark Done(nullopt) to avoid cascading
		// re-evaluation errors during the eager sweep.
		slot.state = EvalState::Done;
		slot.result = std::nullopt;
		return std::nullopt;
	}

	std::optional<StaticType> staticCheckDecl(
		DocInstance &doc, std::size_t idx) {
		DeclSlot &slot = doc.slots[idx];
		const DeclAst &decl = doc.ast.declarations[idx];

		if (slot.staticState == StaticState::Done)
			return slot.staticType;

		if (slot.staticState == StaticState::Checking) {
			addDiag("Declaration / Scope",
				"circular dependency involving '" + decl.name + "'",
				decl.nameLoc);
			return std::nullopt;
		}

		if (activeStaticDecls_.size() + activeDecls_.size() >=
			options_.limits.maxDependencyDepth) {
			addDiag("Limit", "reference dependency chain length exceeds limit",
				decl.nameLoc);
			return std::nullopt;
		}

		slot.staticState = StaticState::Checking;
		activeStaticDecls_.push_back(decl.name);

		std::optional<StaticType> out =
			staticCheckExpr(doc, nullptr, *decl.value);
		if (out.has_value() && decl.isJvImport &&
			out->kind != StaticType::Kind::String &&
			out->kind != StaticType::Kind::Unknown) {
			addDiag("Type",
				std::string("jv '") + (decl.isJvSource ? "source" : "host") +
					"' expression must evaluate to String, got " +
					out->displayName(),
				decl.value->loc);
			out.reset();
		}

		activeStaticDecls_.pop_back();
		slot.staticState = StaticState::Done;
		slot.staticType = out;
		return out;
	}

	std::optional<StaticType> staticCheckObjectField(
		DocInstance &doc, ObjectFrame &frame, std::size_t idx) {
		auto &slot = frame.slots[idx];
		if (slot.staticState == StaticState::Done)
			return slot.staticType;
		if (slot.staticState == StaticState::Checking) {
			addDiag("Declaration / Scope",
				"circular dependency involving object field '" +
					slot.ast->name + "'",
				slot.ast->nameLoc);
			return std::nullopt;
		}
		if (activeStaticDecls_.size() + activeDecls_.size() >=
			options_.limits.maxDependencyDepth) {
			addDiag("Limit", "reference dependency chain length exceeds limit",
				slot.ast->nameLoc);
			return std::nullopt;
		}

		slot.staticState = StaticState::Checking;
		std::string prevField = std::move(frame.activeField);
		frame.activeField = slot.ast->name;
		activeStaticDecls_.push_back(slot.ast->name);

		auto t = staticCheckExpr(doc, &frame, *slot.ast->value);

		activeStaticDecls_.pop_back();
		frame.activeField = std::move(prevField);
		slot.staticState = StaticState::Done;
		slot.staticType = t;
		return t;
	}

	std::optional<StaticType> staticCheckExpr(
		DocInstance &doc, ObjectFrame *objFrame, const ExprAst &expr) {
		return std::visit(
			[&](const auto &node) -> std::optional<StaticType> {
				using T = std::decay_t<decltype(node)>;
				if constexpr (std::is_same_v<T, IntExprAst>) {
					return StaticType{StaticType::Kind::Int};
				} else if constexpr (std::is_same_v<T, FloatExprAst>) {
					return StaticType{StaticType::Kind::Float};
				} else if constexpr (std::is_same_v<T, BoolExprAst>) {
					return StaticType{StaticType::Kind::Bool};
				} else if constexpr (std::is_same_v<T, StrLitExprAst>) {
					return StaticType{StaticType::Kind::String};
				} else if constexpr (std::is_same_v<T, InterpStrExprAst>) {
					return staticCheckInterpString(doc, objFrame, node);
				} else if constexpr (std::is_same_v<T, VarRefExprAst>) {
					return staticCheckVarRef(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, ListExprAst>) {
					for (const auto &elem : node.elements) {
						if (!staticCheckExpr(doc, objFrame, *elem).has_value())
							return std::nullopt;
					}
					return StaticType{StaticType::Kind::List};
				} else if constexpr (std::is_same_v<T, ObjectExprAst>) {
					return staticCheckObjectExpr(doc, node);
				} else if constexpr (std::is_same_v<T, UnaryExprAst>) {
					auto t = staticCheckExpr(doc, objFrame, *node.rhs);
					if (!t.has_value())
						return std::nullopt;
					if (t->isKnownNonNumber()) {
						addDiag("Type",
							std::string("unary '") + node.op +
								"' requires Number, got " + t->displayName(),
							expr.loc);
						return std::nullopt;
					}
					if (t->kind == StaticType::Kind::Unknown)
						return StaticType{StaticType::Kind::Numeric};
					return t;
				} else if constexpr (std::is_same_v<T, UnaryNotExprAst>) {
					auto t = staticCheckExpr(doc, objFrame, *node.rhs);
					if (!t.has_value())
						return std::nullopt;
					if (t->kind != StaticType::Kind::Bool &&
						t->kind != StaticType::Kind::Unknown) {
						addDiag("Type",
							"unary '!' requires Boolean, got " +
								t->displayName(),
							expr.loc);
						return std::nullopt;
					}
					return StaticType{StaticType::Kind::Bool};
				} else if constexpr (std::is_same_v<T, BinaryExprAst>) {
					return staticCheckBinary(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, BinaryCmpExprAst>) {
					return staticCheckBinaryCmp(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, BinaryLogicExprAst>) {
					return staticCheckBinaryLogic(
						doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, SelectExprAst>) {
					return staticCheckSelect(doc, objFrame, node);
				}
			},
			expr.data);
	}

	std::optional<StaticType> staticCheckInterpString(
		DocInstance &doc, ObjectFrame *objFrame, const InterpStrExprAst &node) {
		for (const auto &piece : node.pieces) {
			if (!piece.isInterp)
				continue;
			auto t = staticCheckExpr(doc, objFrame, *piece.expr);
			if (!t.has_value())
				return std::nullopt;
			if (!piece.spec.has_value()) {
				if (t->kind == StaticType::Kind::List ||
					t->kind == StaticType::Kind::Object) {
					addDiag("Formatting",
						"cannot interpolate " + t->displayName() + " value",
						piece.loc);
					return std::nullopt;
				}
				continue;
			}
			const char fmt = piece.spec->type;
			if (fmt == 'd' || fmt == 'i' || fmt == 'u') {
				if (t->kind != StaticType::Kind::Int &&
					t->kind != StaticType::Kind::Numeric &&
					t->kind != StaticType::Kind::Unknown) {
					addDiag("Formatting",
						std::string("format specifier '") + fmt +
							"' requires int64, got " + t->displayName(),
						piece.loc);
					return std::nullopt;
				}
			} else if (fmt == 'f' || fmt == 'e' || fmt == 'g') {
				if (t->isKnownNonNumber()) {
					addDiag("Formatting",
						"numeric float specifier requires Number, got " +
							t->displayName(),
						piece.loc);
					return std::nullopt;
				}
			} else if (fmt == 's') {
				if (t->kind != StaticType::Kind::String &&
					t->kind != StaticType::Kind::Unknown) {
					addDiag("Formatting",
						"format specifier 's' requires String, got " +
							t->displayName(),
						piece.loc);
					return std::nullopt;
				}
			}
		}
		return StaticType{StaticType::Kind::String};
	}

	std::optional<StaticType> staticCheckObjectExpr(
		DocInstance &doc, const ObjectExprAst &objAst) {
		ObjectFrame frame;
		frame.slots.resize(objAst.fields.size());
		for (std::size_t i = 0; i < objAst.fields.size(); ++i) {
			frame.fieldIdx.emplace(objAst.fields[i].name, i);
			frame.slots[i].ast = &objAst.fields[i];
		}

		auto fmap =
			std::make_shared<std::unordered_map<std::string, StaticType>>();
		for (std::size_t i = 0; i < frame.slots.size(); ++i) {
			auto t = staticCheckObjectField(doc, frame, i);
			if (!t.has_value())
				return std::nullopt;
			fmap->emplace(objAst.fields[i].name, std::move(*t));
		}

		StaticType out;
		out.kind = StaticType::Kind::Object;
		out.objectType = objAst.typeName;
		out.fields = std::move(fmap);
		return out;
	}

	std::optional<StaticType> staticCheckVarRef(DocInstance &doc,
		ObjectFrame *objFrame, const VarRefExprAst &ref,
		const SourceLocation &loc) {
		bool isNamespace = false;
		NamespaceHandle ns;
		std::optional<StaticType> currentType;

		if (objFrame != nullptr && ref.root != objFrame->activeField) {
			auto fIt = objFrame->fieldIdx.find(ref.root);
			if (fIt != objFrame->fieldIdx.end()) {
				currentType =
					staticCheckObjectField(doc, *objFrame, fIt->second);
				if (!currentType.has_value())
					return std::nullopt;
			}
		}

		if (!currentType.has_value()) {
			auto topIt = doc.nameToIdx.find(ref.root);
			if (topIt == doc.nameToIdx.end()) {
				addDiag("Declaration / Scope",
					"undefined identifier '" + ref.root + "'", loc);
				return std::nullopt;
			}
			const std::size_t declIdx = topIt->second;
			const DeclAst &targetDecl = doc.ast.declarations[declIdx];
			auto declType = staticCheckDecl(doc, declIdx);
			if (!declType.has_value())
				return std::nullopt;
			if (targetDecl.isJvImport) {
				auto binding = evalDecl(doc, declIdx);
				if (!binding.has_value())
					return std::nullopt;
				isNamespace = binding->isNamespace;
				ns = binding->ns;
			} else {
				currentType = std::move(*declType);
			}
		}

		for (const auto &step : ref.steps) {
			if (isNamespace) {
				if (!step.isField) {
					addDiag("Type",
						"cannot apply list index '[]' to jv namespace",
						step.loc);
					return std::nullopt;
				}
				if (ns.isHost) {
					auto mIt = ns.host->members.find(step.fieldName);
					if (mIt == ns.host->members.end()) {
						addDiag("Composition (jv)",
							"undefined member '" + step.fieldName +
								"' in host namespace",
							step.loc);
						return std::nullopt;
					}
					isNamespace = false;
					currentType = staticTypeFromValue(mIt->second);
				} else {
					auto dIt = ns.doc->nameToIdx.find(step.fieldName);
					if (dIt == ns.doc->nameToIdx.end()) {
						addDiag("Declaration / Scope",
							"undefined member '" + step.fieldName +
								"' in imported document '" +
								ns.doc->displayName + "'",
							step.loc);
						return std::nullopt;
					}
					const auto &impBinding = ns.doc->slots[dIt->second].result;
					if (!impBinding.has_value()) {
						addDiag("Declaration / Scope",
							"cannot access failed declaration '" +
								step.fieldName + "'",
							step.loc);
						return std::nullopt;
					}
					if (impBinding->isNamespace) {
						ns = impBinding->ns;
					} else {
						isNamespace = false;
						currentType = staticTypeFromValue(impBinding->value);
					}
				}
				continue;
			}

			if (step.isField) {
				if (currentType->kind != StaticType::Kind::Object &&
					currentType->kind != StaticType::Kind::Unknown) {
					addDiag("Type",
						"cannot access field '" + step.fieldName + "' on " +
							currentType->displayName(),
						step.loc);
					return std::nullopt;
				}
				if (currentType->kind == StaticType::Kind::Object &&
					currentType->fields != nullptr) {
					auto fIt = currentType->fields->find(step.fieldName);
					if (fIt != currentType->fields->end()) {
						currentType = fIt->second;
					} else {
						currentType = StaticType{StaticType::Kind::Unknown};
					}
				} else {
					currentType = StaticType{StaticType::Kind::Unknown};
				}
			} else {
				if (currentType->kind != StaticType::Kind::List &&
					currentType->kind != StaticType::Kind::Unknown) {
					addDiag("Type",
						"cannot index " + currentType->displayName() + " value",
						step.loc);
					return std::nullopt;
				}
				auto idxType = staticCheckExpr(doc, objFrame, *step.indexExpr);
				if (!idxType.has_value())
					return std::nullopt;
				if (idxType->kind != StaticType::Kind::Int &&
					idxType->kind != StaticType::Kind::Numeric &&
					idxType->kind != StaticType::Kind::Unknown) {
					addDiag("Type",
						"list index must be int64, got " +
							idxType->displayName(),
						step.indexExpr->loc);
					return std::nullopt;
				}
				currentType = StaticType{StaticType::Kind::Unknown};
			}
		}

		if (isNamespace) {
			addDiag("Composition (jv)",
				"jv namespace '" + ref.root +
					"' cannot be used as a first-class value",
				loc);
			return std::nullopt;
		}
		return currentType;
	}

	std::optional<StaticType> staticCheckBinary(DocInstance &doc,
		ObjectFrame *objFrame, const BinaryExprAst &node,
		const SourceLocation &loc) {
		auto lhs = staticCheckExpr(doc, objFrame, *node.lhs);
		if (!lhs.has_value())
			return std::nullopt;
		auto rhs = staticCheckExpr(doc, objFrame, *node.rhs);
		if (!rhs.has_value())
			return std::nullopt;

		if (node.op == BinaryOp::Add) {
			if ((lhs->kind == StaticType::Kind::String &&
					(rhs->kind == StaticType::Kind::String ||
						rhs->kind == StaticType::Kind::Unknown)) ||
				(rhs->kind == StaticType::Kind::String &&
					lhs->kind == StaticType::Kind::Unknown)) {
				return StaticType{StaticType::Kind::String};
			}
		}

		if (lhs->isKnownNonNumber() || rhs->isKnownNonNumber()) {
			addDiag("Type",
				"invalid operand types (" + lhs->displayName() + " and " +
					rhs->displayName() + ") for operator",
				loc);
			return std::nullopt;
		}

		if (node.op == BinaryOp::TrueDiv)
			return StaticType{StaticType::Kind::Float};

		if (node.op == BinaryOp::Add &&
			lhs->kind == StaticType::Kind::Unknown &&
			rhs->kind == StaticType::Kind::Unknown) {
			return StaticType{StaticType::Kind::Unknown};
		}

		if (lhs->kind == StaticType::Kind::Float ||
			rhs->kind == StaticType::Kind::Float) {
			return StaticType{StaticType::Kind::Float};
		}
		if (lhs->kind == StaticType::Kind::Int &&
			rhs->kind == StaticType::Kind::Int) {
			return StaticType{StaticType::Kind::Int};
		}
		return StaticType{StaticType::Kind::Numeric};
	}

	std::optional<StaticType> staticCheckBinaryCmp(DocInstance &doc,
		ObjectFrame *objFrame, const BinaryCmpExprAst &node,
		const SourceLocation &loc) {
		auto lhs = staticCheckExpr(doc, objFrame, *node.lhs);
		if (!lhs.has_value())
			return std::nullopt;
		auto rhs = staticCheckExpr(doc, objFrame, *node.rhs);
		if (!rhs.has_value())
			return std::nullopt;

		if (node.op == CmpOp::Eq || node.op == CmpOp::Ne) {
			if (!lhs->isScalarOrUnknown() || !rhs->isScalarOrUnknown()) {
				addDiag("Type",
					"equality comparison requires Number, String, or Boolean, "
					"got " +
						lhs->displayName() + " and " + rhs->displayName(),
					loc);
				return std::nullopt;
			}
			if (!areComparableForEquality(*lhs, *rhs)) {
				addDiag("Type",
					"cannot compare " + lhs->displayName() + " and " +
						rhs->displayName(),
					loc);
				return std::nullopt;
			}
			return StaticType{StaticType::Kind::Bool};
		}

		if (lhs->isKnownNonNumber() || rhs->isKnownNonNumber()) {
			addDiag("Type",
				"ordering comparison requires Number operands, got " +
					lhs->displayName() + " and " + rhs->displayName(),
				loc);
			return std::nullopt;
		}
		return StaticType{StaticType::Kind::Bool};
	}

	std::optional<StaticType> staticCheckBinaryLogic(DocInstance &doc,
		ObjectFrame *objFrame, const BinaryLogicExprAst &node,
		const SourceLocation &loc) {
		auto lhs = staticCheckExpr(doc, objFrame, *node.lhs);
		if (!lhs.has_value())
			return std::nullopt;
		if (lhs->kind != StaticType::Kind::Bool &&
			lhs->kind != StaticType::Kind::Unknown) {
			addDiag("Type",
				"logical operator requires Boolean operands, got " +
					lhs->displayName(),
				loc);
			return std::nullopt;
		}
		auto rhs = staticCheckExpr(doc, objFrame, *node.rhs);
		if (!rhs.has_value())
			return std::nullopt;
		if (rhs->kind != StaticType::Kind::Bool &&
			rhs->kind != StaticType::Kind::Unknown) {
			addDiag("Type",
				"logical operator requires Boolean operands, got " +
					rhs->displayName(),
				loc);
			return std::nullopt;
		}
		return StaticType{StaticType::Kind::Bool};
	}

	std::optional<StaticType> staticCheckSelect(
		DocInstance &doc, ObjectFrame *objFrame, const SelectExprAst &node) {
		if (auto it = selectTypes_.find(&node); it != selectTypes_.end())
			return it->second;

		std::optional<StaticType> targetType;
		if (node.target != nullptr) {
			targetType = staticCheckExpr(doc, objFrame, *node.target);
			if (!targetType.has_value())
				return std::nullopt;
			if (!targetType->isScalarOrUnknown()) {
				addDiag("Type",
					"'select' target must be Number, String, or Boolean, got " +
						targetType->displayName(),
					node.target->loc);
				return std::nullopt;
			}
		}

		SeenLiterals seenLiterals;
		std::unordered_set<std::string> seenObjectTypes;
		std::optional<StaticType> unified;

		auto checkDuplicateLiteral = [&](const ExprAst &expr) -> bool {
			auto lit = extractLiteralScalar(expr);
			if (!lit.has_value() || seenLiterals.insert(*lit))
				return true;
			if (rules_.rejectDuplicateLiteralArms) {
				addDiag("Syntax",
					"duplicate literal 'when' arm in select expression",
					expr.loc);
				return false;
			}
			addWarning("Syntax",
				"duplicate literal 'when' arm in select expression (first "
				"match "
				"wins)",
				expr.loc);
			return true;
		};

		auto mergeSelectBranch = [&](StaticType branchType,
									 const SourceLocation &loc) -> bool {
			if (branchType.kind == StaticType::Kind::Unknown) {
				if (rules_.rejectUnknownBranchType) {
					addDiag("Type",
						"select branch type cannot be statically determined "
						"(got Unknown)",
						loc);
					return false;
				}
				addWarning("Type",
					"select branch has Unknown static type; type check "
					"deferred to runtime",
					loc);
			}
			if (!unified.has_value()) {
				if (branchType.kind == StaticType::Kind::Object &&
					!branchType.objectType.empty()) {
					seenObjectTypes.insert(branchType.objectType);
				}
				unified = std::move(branchType);
				return true;
			}
			bool mixedObj = false;
			auto merged =
				unifyBranchTypes(*unified, branchType, rules_, mixedObj);
			if (!merged.has_value()) {
				addDiag("Type",
					"select branch type mismatch (" + unified->displayName() +
						" vs " + branchType.displayName() + ")",
					loc);
				return false;
			}
			if (mixedObj) {
				if (branchType.objectType.empty() ||
					seenObjectTypes.insert(branchType.objectType).second) {
					addWarning("Type",
						"select branches mix distinct object types (" +
							unified->displayName() + " vs " +
							branchType.displayName() + ")",
						loc);
				}
			} else if (branchType.kind == StaticType::Kind::Object &&
				!branchType.objectType.empty()) {
				seenObjectTypes.insert(branchType.objectType);
			}
			unified = std::move(*merged);
			return true;
		};

		for (const auto &arm : node.arms) {
			if (targetType.has_value()) {
				for (const auto &pat : arm.patterns) {
					auto patType = staticCheckExpr(doc, objFrame, *pat);
					if (!patType.has_value())
						return std::nullopt;
					if (!patType->isScalarOrUnknown()) {
						addDiag("Type",
							"'when' pattern must be Number, String, or "
							"Boolean, got " +
								patType->displayName(),
							pat->loc);
						return std::nullopt;
					}
					if (!areComparableForEquality(*targetType, *patType)) {
						addDiag("Type",
							"switch pattern type " + patType->displayName() +
								" does not match target type " +
								targetType->displayName(),
							pat->loc);
						return std::nullopt;
					}
					if (!checkDuplicateLiteral(*pat))
						return std::nullopt;
				}
			} else {
				const auto &condExpr = *arm.patterns.front();
				auto condType = staticCheckExpr(doc, objFrame, condExpr);
				if (!condType.has_value())
					return std::nullopt;
				if (condType->kind != StaticType::Kind::Bool &&
					condType->kind != StaticType::Kind::Unknown) {
					addDiag("Type",
						"'when' condition must evaluate to Boolean, got " +
							condType->displayName(),
						condExpr.loc);
					return std::nullopt;
				}
				if (!checkDuplicateLiteral(condExpr))
					return std::nullopt;
			}

			auto armType = staticCheckExpr(doc, objFrame, *arm.result);
			if (!armType.has_value())
				return std::nullopt;
			if (!mergeSelectBranch(std::move(*armType), arm.result->loc))
				return std::nullopt;
		}

		if (node.elseResult != nullptr) {
			auto elseType = staticCheckExpr(doc, objFrame, *node.elseResult);
			if (!elseType.has_value())
				return std::nullopt;
			if (!mergeSelectBranch(
					std::move(*elseType), node.elseResult->loc)) {
				return std::nullopt;
			}
		}

		if (!unified.has_value())
			return std::nullopt;

		if (unified->kind == StaticType::Kind::Numeric) {
			const SourceLocation &diagLoc = (node.elseResult != nullptr)
				? node.elseResult->loc
				: node.arms.back().result->loc;
			if (rules_.rejectUnknownBranchType) {
				addDiag("Type",
					"select branches resolve to ambiguous Numeric type "
					"(subtype cannot be statically determined)",
					diagLoc);
				return std::nullopt;
			}
			addWarning("Type",
				"select branches resolve to ambiguous Numeric type; runtime "
				"subtype check deferred",
				diagLoc);
		}

		selectTypes_.insert_or_assign(&node, *unified);
		return *unified;
	}

	std::optional<NamespaceHandle> evalJvImport(
		DocInstance &doc, const DeclAst &decl) {
		auto argVal = evalExpr(doc, nullptr, *decl.value, std::nullopt);
		if (!argVal.has_value())
			return std::nullopt;

		if (!argVal->isString()) {
			addDiag("Type",
				std::string("jv '") + (decl.isJvSource ? "source" : "host") +
					"' expression must evaluate to String, got " +
					std::string(toString(argVal->kind())),
				decl.value->loc);
			return std::nullopt;
		}

		const std::string &target = argVal->asString();
		if (target.empty()) {
			addDiag("Composition (jv)",
				std::string("jv '") + (decl.isJvSource ? "source" : "host") +
					"' string cannot be empty",
				decl.value->loc);
			return std::nullopt;
		}

		if (decl.isJvSource) {
			if (!options_.allowFilesystemImports) {
				addDiag("Composition (jv)",
					"filesystem imports via jv { source = ... } are disabled",
					decl.value->loc);
				return std::nullopt;
			}
			if (target.find('\0') != std::string::npos) {
				addDiag("Composition (jv)",
					"import path cannot contain NUL byte", decl.value->loc);
				return std::nullopt;
			}
			std::filesystem::path rel(target);
			std::filesystem::path resolved =
				rel.is_absolute() ? rel : (doc.docDir / rel);
			std::filesystem::path nextLogical = rel.is_absolute()
				? rel.parent_path()
				: (doc.logicalDir / rel.parent_path()).lexically_normal();
			if (nextLogical == ".")
				nextLogical.clear();
			auto imported =
				loadAndEvalFile(resolved, nextLogical, decl.value->loc, false);
			if (!imported)
				return std::nullopt;
			NamespaceHandle h;
			h.isHost = false;
			h.doc = std::move(imported);
			return h;
		}

		auto hostIt = options_.hostNamespaces.find(target);
		if (hostIt == options_.hostNamespaces.end()) {
			addDiag("Composition (jv)",
				"unregistered host namespace '" + target + "'",
				decl.value->loc);
			return std::nullopt;
		}
		if (!validateHostNamespace(hostIt->second, target, decl.value->loc))
			return std::nullopt;

		NamespaceHandle h;
		h.isHost = true;
		h.host = &hostIt->second;
		return h;
	}

	bool validateHostValue(
		const Value &v, const SourceLocation &loc, std::size_t depth) {
		if (depth > options_.limits.maxNestingDepth) {
			addDiag("Limit", "host namespace value exceeds nesting depth", loc);
			return false;
		}
		switch (v.kind()) {
		case Value::Kind::Int:
		case Value::Kind::Bool:
			return true;
		case Value::Kind::Float:
			if (!std::isfinite(v.asFloat())) {
				addDiag("Composition (jv)",
					"host namespace contains non-finite float64", loc);
				return false;
			}
			return true;
		case Value::Kind::String:
			if (!isValidUtf8String(v.asString())) {
				addDiag("Composition (jv)",
					"host namespace contains invalid UTF-8 string", loc);
				return false;
			}
			return true;
		case Value::Kind::List:
			if (v.asList().size() > options_.limits.maxListElements) {
				addDiag(
					"Limit", "host namespace list exceeds element limit", loc);
				return false;
			}
			for (const auto &elem : v.asList()) {
				if (!validateHostValue(elem, loc, depth + 1))
					return false;
			}
			return true;
		case Value::Kind::Object: {
			const auto &obj = v.asObject();
			if (obj.fields().empty() ||
				!isValidObjectTypeIdent(
					obj.type(), options_.limits.maxIdentifierLength)) {
				addDiag("Composition (jv)",
					"host namespace contains empty or invalid object", loc);
				return false;
			}
			if (obj.fields().size() > options_.limits.maxObjectFields) {
				addDiag(
					"Limit", "host namespace object exceeds field limit", loc);
				return false;
			}
			for (const auto &f : obj.fields()) {
				if (!isValidMemberIdent(
						f.name, options_.limits.maxIdentifierLength)) {
					addDiag("Composition (jv)",
						"host namespace object has invalid field identifier '" +
							f.name + "'",
						loc);
					return false;
				}
				if (!validateHostValue(f.value, loc, depth + 1))
					return false;
			}
			return true;
		}
		}
		return true;
	}

	bool validateHostNamespace(const HostNamespace &ns,
		const std::string &nsName, const SourceLocation &loc) {
		for (const auto &[k, v] : ns.members) {
			if (!isValidMemberIdent(k, options_.limits.maxIdentifierLength)) {
				addDiag("Composition (jv)",
					"host namespace '" + nsName +
						"' has invalid member identifier '" + k + "'",
					loc);
				return false;
			}
			if (!validateHostValue(v, loc, 0))
				return false;
		}
		return true;
	}

	std::optional<Value> evalExpr(DocInstance &doc, ObjectFrame *objFrame,
		const ExprAst &expr, std::optional<std::string> directDeclName) {
		return std::visit(
			[&](const auto &node) -> std::optional<Value> {
				using T = std::decay_t<decltype(node)>;
				if constexpr (std::is_same_v<T, IntExprAst>) {
					return Value::makeInt(node.value);
				} else if constexpr (std::is_same_v<T, FloatExprAst>) {
					return Value::makeFloat(node.value);
				} else if constexpr (std::is_same_v<T, BoolExprAst>) {
					return Value::makeBool(node.value);
				} else if constexpr (std::is_same_v<T, StrLitExprAst>) {
					if (!reserveStringMemory(node.text.size(), expr.loc))
						return std::nullopt;
					return Value::makeString(node.text);
				} else if constexpr (std::is_same_v<T, InterpStrExprAst>) {
					return evalInterpString(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, VarRefExprAst>) {
					return evalVarRef(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, ListExprAst>) {
					List out;
					out.reserve(node.elements.size());
					for (const auto &elem : node.elements) {
						auto v = evalExpr(doc, objFrame, *elem, std::nullopt);
						if (!v.has_value())
							return std::nullopt;
						out.push_back(std::move(*v));
					}
					return Value::makeList(std::move(out));
				} else if constexpr (std::is_same_v<T, ObjectExprAst>) {
					return evalObjectExpr(doc, node, std::move(directDeclName));
				} else if constexpr (std::is_same_v<T, UnaryExprAst>) {
					return evalUnary(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, UnaryNotExprAst>) {
					return evalUnaryNot(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, BinaryExprAst>) {
					return evalBinary(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, BinaryCmpExprAst>) {
					return evalBinaryCmp(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, BinaryLogicExprAst>) {
					return evalBinaryLogic(doc, objFrame, node, expr.loc);
				} else if constexpr (std::is_same_v<T, SelectExprAst>) {
					return evalSelect(doc, objFrame, node,
						std::move(directDeclName), expr.loc);
				}
			},
			expr.data);
	}

	std::optional<Value> evalInterpString(DocInstance &doc,
		ObjectFrame *objFrame, const InterpStrExprAst &node,
		const SourceLocation &loc) {
		std::string out;
		const std::size_t budget = options_.limits.maxStringMemoryBytes;

		for (const auto &piece : node.pieces) {
			if (!piece.isInterp) {
				if (!reserveStringMemory(piece.literal.size(), loc))
					return std::nullopt;
				out.append(piece.literal);
				continue;
			}

			auto val = evalExpr(doc, objFrame, *piece.expr, std::nullopt);
			if (!val.has_value())
				return std::nullopt;

			const std::size_t remBudget = (allocatedStringBytes_ < budget)
				? (budget - allocatedStringBytes_)
				: 0;
			auto fmtRes = piece.spec.has_value()
				? formatValueWithSpec(*val, *piece.spec, remBudget)
				: formatValueDefault(*val, remBudget);
			if (!fmtRes) {
				addDiag(
					fmtRes.error().category, fmtRes.error().message, piece.loc);
				return std::nullopt;
			}
			if (!reserveStringMemory(fmtRes->size(), piece.loc))
				return std::nullopt;
			out.append(*fmtRes);
		}
		return Value::makeString(std::move(out));
	}

	std::optional<Value> evalObjectExpr(DocInstance &doc,
		const ObjectExprAst &objAst,
		std::optional<std::string> directDeclName) {
		const bool rejectUnknown =
			(options_.unknownObjectPolicy == UnknownObjectPolicy::Reject) ||
			(options_.unknownObjectPolicy == UnknownObjectPolicy::Auto &&
				!options_.objectSchemas.empty());
		auto schemaIt = options_.objectSchemas.find(objAst.typeName);
		if (schemaIt == options_.objectSchemas.end() && rejectUnknown) {
			addDiag("Schema", "unknown object type '" + objAst.typeName + "'",
				objAst.typeLoc);
			return std::nullopt;
		}

		ObjectFrame frame;
		frame.slots.resize(objAst.fields.size());
		for (std::size_t i = 0; i < objAst.fields.size(); ++i) {
			frame.fieldIdx.emplace(objAst.fields[i].name, i);
			frame.slots[i].ast = &objAst.fields[i];
		}

		auto data = std::make_shared<ObjectData>();
		data->id = nextObjectId_++;
		data->type = objAst.typeName;
		data->declaredName = directDeclName;
		if (!doc.logicalDir.empty())
			data->sourceDir = doc.logicalDir;
		data->fields.reserve(objAst.fields.size());

		for (std::size_t i = 0; i < frame.slots.size(); ++i) {
			auto v = evalObjectField(doc, frame, i);
			if (!v.has_value())
				return std::nullopt;
			data->fields.push_back(Field{objAst.fields[i].name, std::move(*v)});
		}

		if (schemaIt != options_.objectSchemas.end()) {
			const ObjectSchema &schema = schemaIt->second;
			const std::string objDesc = directDeclName.has_value()
				? (objAst.typeName + " '" + *directDeclName + "'")
				: ("'" + objAst.typeName + "'");
			bool schemaOk = true;

			for (std::size_t i = 0; i < objAst.fields.size(); ++i) {
				const auto &fAst = objAst.fields[i];
				const Value &fVal = data->fields[i].value;
				const FieldSpec *spec = schema.findField(fAst.name);
				if (spec == nullptr) {
					if (!schema.allowUnknownFields) {
						addDiag("Schema",
							"unknown field '" + fAst.name + "' in " + objDesc,
							fAst.nameLoc);
						schemaOk = false;
						if (atDiagCap())
							return std::nullopt;
					}
					continue;
				}
				if (spec->kind.has_value() && fVal.kind() != *spec->kind) {
					addDiag("Schema",
						"field '" + fAst.name + "' in " + objDesc +
							" expected " + std::string(toString(*spec->kind)) +
							", got " + std::string(toString(fVal.kind())),
						fAst.value->loc);
					schemaOk = false;
					if (atDiagCap())
						return std::nullopt;
				}
			}

			for (const auto &spec : schema.fields) {
				if (spec.required && !frame.fieldIdx.contains(spec.name)) {
					addDiag("Schema",
						"missing required field '" + spec.name + "' in " +
							objDesc,
						objAst.typeLoc);
					schemaOk = false;
					if (atDiagCap())
						return std::nullopt;
				}
			}

			if (!schemaOk)
				return std::nullopt;
		}

		return Value::makeObject(Object{std::move(data)});
	}

	std::optional<Value> evalObjectField(
		DocInstance &doc, ObjectFrame &frame, std::size_t idx) {
		auto &slot = frame.slots[idx];
		if (slot.state == EvalState::Done)
			return slot.value;
		if (slot.state == EvalState::Evaluating) {
			addDiag("Declaration / Scope",
				"circular dependency involving object field '" +
					slot.ast->name + "'",
				slot.ast->nameLoc);
			return std::nullopt;
		}
		if (activeStaticDecls_.size() + activeDecls_.size() >=
			options_.limits.maxDependencyDepth) {
			addDiag("Limit", "reference dependency chain length exceeds limit",
				slot.ast->nameLoc);
			return std::nullopt;
		}

		slot.state = EvalState::Evaluating;
		std::string prevField = std::move(frame.activeField);
		frame.activeField = slot.ast->name;
		activeDecls_.push_back(slot.ast->name);

		auto v = evalExpr(doc, &frame, *slot.ast->value, std::nullopt);

		activeDecls_.pop_back();
		frame.activeField = std::move(prevField);

		if (v.has_value()) {
			slot.state = EvalState::Done;
			slot.value = v;
			return v;
		}
		slot.state = EvalState::Done;
		slot.value = std::nullopt;
		return std::nullopt;
	}

	std::optional<Value> evalVarRef(DocInstance &doc, ObjectFrame *objFrame,
		const VarRefExprAst &ref, const SourceLocation &loc) {
		std::optional<Binding> current;

		if (objFrame != nullptr && ref.root != objFrame->activeField) {
			auto fIt = objFrame->fieldIdx.find(ref.root);
			if (fIt != objFrame->fieldIdx.end()) {
				auto v = evalObjectField(doc, *objFrame, fIt->second);
				if (!v.has_value())
					return std::nullopt;
				Binding b;
				b.isNamespace = false;
				b.value = std::move(*v);
				current = std::move(b);
			}
		}

		if (!current.has_value()) {
			auto topIt = doc.nameToIdx.find(ref.root);
			if (topIt == doc.nameToIdx.end()) {
				addDiag("Declaration / Scope",
					"undefined identifier '" + ref.root + "'", loc);
				return std::nullopt;
			}
			current = evalDecl(doc, topIt->second);
			if (!current.has_value())
				return std::nullopt;
		}

		for (const auto &step : ref.steps) {
			if (current->isNamespace) {
				if (!step.isField) {
					addDiag("Type",
						"cannot apply list index '[]' to jv namespace",
						step.loc);
					return std::nullopt;
				}
				const NamespaceHandle &ns = current->ns;
				if (ns.isHost) {
					auto mIt = ns.host->members.find(step.fieldName);
					if (mIt == ns.host->members.end()) {
						addDiag("Composition (jv)",
							"undefined member '" + step.fieldName +
								"' in host namespace",
							step.loc);
						return std::nullopt;
					}
					Binding b;
					b.isNamespace = false;
					b.value = mIt->second;
					current = std::move(b);
				} else {
					auto dIt = ns.doc->nameToIdx.find(step.fieldName);
					if (dIt == ns.doc->nameToIdx.end()) {
						addDiag("Declaration / Scope",
							"undefined member '" + step.fieldName +
								"' in imported document '" +
								ns.doc->displayName + "'",
							step.loc);
						return std::nullopt;
					}
					current = ns.doc->slots[dIt->second].result;
					if (!current.has_value()) {
						addDiag("Declaration / Scope",
							"cannot access failed declaration '" +
								step.fieldName + "'",
							step.loc);
						return std::nullopt;
					}
				}
				continue;
			}

			if (step.isField) {
				if (!current->value.isObject()) {
					addDiag("Type",
						"cannot access field '" + step.fieldName + "' on " +
							std::string(toString(current->value.kind())),
						step.loc);
					return std::nullopt;
				}
				const Value *fv =
					current->value.asObject().findField(step.fieldName);
				if (fv == nullptr) {
					addDiag("Evaluation / Arithmetic",
						"undeclared field '" + step.fieldName + "' on object",
						step.loc);
					return std::nullopt;
				}
				current->value = *fv;
			} else {
				if (!current->value.isList()) {
					addDiag("Type",
						"cannot index " +
							std::string(toString(current->value.kind())) +
							" value",
						step.loc);
					return std::nullopt;
				}
				auto idxVal =
					evalExpr(doc, objFrame, *step.indexExpr, std::nullopt);
				if (!idxVal.has_value())
					return std::nullopt;
				if (!idxVal->isInt()) {
					addDiag("Type",
						"list index must be int64, got " +
							std::string(toString(idxVal->kind())),
						step.indexExpr->loc);
					return std::nullopt;
				}
				const std::int64_t idx = idxVal->asInt();
				const auto &list = current->value.asList();
				if (idx < 0 || static_cast<std::size_t>(idx) >= list.size()) {
					addDiag("Evaluation / Arithmetic",
						"list index " + std::to_string(idx) +
							" out of bounds (length " +
							std::to_string(list.size()) + ")",
						step.loc);
					return std::nullopt;
				}
				current->value = list[static_cast<std::size_t>(idx)];
			}
		}

		if (current->isNamespace) {
			addDiag("Composition (jv)",
				"jv namespace '" + ref.root +
					"' cannot be used as a first-class value",
				loc);
			return std::nullopt;
		}
		return current->value;
	}

	std::optional<Value> evalUnary(DocInstance &doc, ObjectFrame *objFrame,
		const UnaryExprAst &node, const SourceLocation &loc) {
		auto v = evalExpr(doc, objFrame, *node.rhs, std::nullopt);
		if (!v.has_value())
			return std::nullopt;
		if (!v->isNumber()) {
			addDiag("Type",
				std::string("unary '") + node.op + "' requires Number, got " +
					std::string(toString(v->kind())),
				loc);
			return std::nullopt;
		}
		if (node.op == '+')
			return v;
		if (v->isInt()) {
			auto out = checkedSubInt64(0, v->asInt());
			if (!out.has_value()) {
				addDiag("Evaluation / Arithmetic",
					"int64 overflow in unary negation", loc);
				return std::nullopt;
			}
			return Value::makeInt(*out);
		}
		return Value::makeFloat(-v->asFloat());
	}

	std::optional<Value> evalUnaryNot(DocInstance &doc, ObjectFrame *objFrame,
		const UnaryNotExprAst &node, const SourceLocation &loc) {
		auto v = evalExpr(doc, objFrame, *node.rhs, std::nullopt);
		if (!v.has_value())
			return std::nullopt;
		if (!v->isBool()) {
			addDiag("Type",
				"unary '!' requires Boolean, got " +
					std::string(toString(v->kind())),
				loc);
			return std::nullopt;
		}
		return Value::makeBool(!v->asBool());
	}

	std::optional<bool> evalScalarEqual(
		const Value &lhs, const Value &rhs, const SourceLocation &loc) {
		if (lhs.isInt() && rhs.isInt())
			return lhs.asInt() == rhs.asInt();
		if (lhs.isFloat() && rhs.isFloat())
			return lhs.asFloat() == rhs.asFloat();
		if (lhs.isInt() && rhs.isFloat()) {
			return compareIntFloat(lhs.asInt(), rhs.asFloat()) ==
				std::strong_ordering::equal;
		}
		if (lhs.isFloat() && rhs.isInt()) {
			return compareIntFloat(rhs.asInt(), lhs.asFloat()) ==
				std::strong_ordering::equal;
		}
		if (lhs.isString() && rhs.isString())
			return lhs.asString() == rhs.asString();
		if (lhs.isBool() && rhs.isBool())
			return lhs.asBool() == rhs.asBool();
		addDiag("Type",
			"cannot compare " + std::string(toString(lhs.kind())) + " and " +
				std::string(toString(rhs.kind())),
			loc);
		return std::nullopt;
	}

	std::optional<std::strong_ordering> evalNumericOrder(
		const Value &lhs, const Value &rhs, const SourceLocation &loc) {
		if (!lhs.isNumber() || !rhs.isNumber()) {
			addDiag("Type",
				"ordering comparison requires Number operands, got " +
					std::string(toString(lhs.kind())) + " and " +
					std::string(toString(rhs.kind())),
				loc);
			return std::nullopt;
		}
		if (lhs.isInt() && rhs.isInt())
			return lhs.asInt() <=> rhs.asInt();
		if (lhs.isFloat() && rhs.isFloat()) {
			const double a = lhs.asFloat();
			const double b = rhs.asFloat();
			if (a < b)
				return std::strong_ordering::less;
			if (a > b)
				return std::strong_ordering::greater;
			return std::strong_ordering::equal;
		}
		if (lhs.isInt() && rhs.isFloat())
			return compareIntFloat(lhs.asInt(), rhs.asFloat());
		const auto rev = compareIntFloat(rhs.asInt(), lhs.asFloat());
		if (rev == std::strong_ordering::less)
			return std::strong_ordering::greater;
		if (rev == std::strong_ordering::greater)
			return std::strong_ordering::less;
		return std::strong_ordering::equal;
	}

	std::optional<Value> evalBinaryCmp(DocInstance &doc, ObjectFrame *objFrame,
		const BinaryCmpExprAst &node, const SourceLocation &loc) {
		auto lhs = evalExpr(doc, objFrame, *node.lhs, std::nullopt);
		if (!lhs.has_value())
			return std::nullopt;
		auto rhs = evalExpr(doc, objFrame, *node.rhs, std::nullopt);
		if (!rhs.has_value())
			return std::nullopt;

		if (node.op == CmpOp::Eq || node.op == CmpOp::Ne) {
			auto eq = evalScalarEqual(*lhs, *rhs, loc);
			if (!eq.has_value())
				return std::nullopt;
			return Value::makeBool(node.op == CmpOp::Eq ? *eq : !*eq);
		}

		auto ord = evalNumericOrder(*lhs, *rhs, loc);
		if (!ord.has_value())
			return std::nullopt;
		switch (node.op) {
		case CmpOp::Lt:
			return Value::makeBool(*ord == std::strong_ordering::less);
		case CmpOp::Le:
			return Value::makeBool(*ord != std::strong_ordering::greater);
		case CmpOp::Gt:
			return Value::makeBool(*ord == std::strong_ordering::greater);
		case CmpOp::Ge:
			return Value::makeBool(*ord != std::strong_ordering::less);
		case CmpOp::Eq:
		case CmpOp::Ne:
			break;
		}
		return std::nullopt;
	}

	std::optional<Value> evalBinaryLogic(DocInstance &doc,
		ObjectFrame *objFrame, const BinaryLogicExprAst &node,
		const SourceLocation &loc) {
		auto lhs = evalExpr(doc, objFrame, *node.lhs, std::nullopt);
		if (!lhs.has_value())
			return std::nullopt;
		if (!lhs->isBool()) {
			addDiag("Type",
				"logical operator requires Boolean operands, got " +
					std::string(toString(lhs->kind())),
				loc);
			return std::nullopt;
		}
		if (node.op == LogicOp::And && !lhs->asBool())
			return Value::makeBool(false);
		if (node.op == LogicOp::Or && lhs->asBool())
			return Value::makeBool(true);

		auto rhs = evalExpr(doc, objFrame, *node.rhs, std::nullopt);
		if (!rhs.has_value())
			return std::nullopt;
		if (!rhs->isBool()) {
			addDiag("Type",
				"logical operator requires Boolean operands, got " +
					std::string(toString(rhs->kind())),
				loc);
			return std::nullopt;
		}
		return Value::makeBool(rhs->asBool());
	}

	std::optional<Value> finalizeSelectValue(
		Value val, const StaticType &expected, const SourceLocation &loc) {
		switch (expected.kind) {
		case StaticType::Kind::Unknown:
			return val;
		case StaticType::Kind::Int:
			if (!val.isInt()) {
				addDiag("Type",
					"select branch evaluated to " +
						std::string(toString(val.kind())) + ", expected int64",
					loc);
				return std::nullopt;
			}
			return val;
		case StaticType::Kind::Float:
			if (val.isInt()) {
				auto d = convertIntToFloat(val.asInt(), loc);
				if (!d.has_value())
					return std::nullopt;
				return Value::makeFloat(*d);
			}
			if (!val.isFloat()) {
				addDiag("Type",
					"select branch evaluated to " +
						std::string(toString(val.kind())) +
						", expected float64",
					loc);
				return std::nullopt;
			}
			return val;
		case StaticType::Kind::Numeric:
			if (!val.isNumber()) {
				addDiag("Type",
					"select branch evaluated to " +
						std::string(toString(val.kind())) + ", expected Number",
					loc);
				return std::nullopt;
			}
			return val;
		case StaticType::Kind::String:
			if (!val.isString()) {
				addDiag("Type",
					"select branch evaluated to " +
						std::string(toString(val.kind())) + ", expected String",
					loc);
				return std::nullopt;
			}
			return val;
		case StaticType::Kind::Bool:
			if (!val.isBool()) {
				addDiag("Type",
					"select branch evaluated to " +
						std::string(toString(val.kind())) +
						", expected Boolean",
					loc);
				return std::nullopt;
			}
			return val;
		case StaticType::Kind::List:
			if (!val.isList()) {
				addDiag("Type",
					"select branch evaluated to " +
						std::string(toString(val.kind())) + ", expected List",
					loc);
				return std::nullopt;
			}
			return val;
		case StaticType::Kind::Object:
			if (!val.isObject() ||
				(!expected.objectType.empty() &&
					val.asObject().type() != expected.objectType)) {
				const std::string actual = val.isObject()
					? ("Object<" + val.asObject().type() + ">")
					: std::string(toString(val.kind()));
				const std::string expectedDesc = expected.objectType.empty()
					? "Object"
					: ("Object<" + expected.objectType + ">");
				addDiag("Type",
					"select branch evaluated to " + actual + ", expected " +
						expectedDesc,
					loc);
				return std::nullopt;
			}
			return val;
		}
		return val;
	}

	std::optional<Value> evalSelect(DocInstance &doc, ObjectFrame *objFrame,
		const SelectExprAst &node, std::optional<std::string> directDeclName,
		const SourceLocation &loc) {
		StaticType expected;
		if (auto it = selectTypes_.find(&node); it != selectTypes_.end())
			expected = it->second;

		if (node.target != nullptr) {
			auto targetVal =
				evalExpr(doc, objFrame, *node.target, std::nullopt);
			if (!targetVal.has_value())
				return std::nullopt;
			if (!targetVal->isNumber() && !targetVal->isString() &&
				!targetVal->isBool()) {
				addDiag("Type",
					"'select' target must be Number, String, or Boolean, got " +
						std::string(toString(targetVal->kind())),
					node.target->loc);
				return std::nullopt;
			}

			for (const auto &arm : node.arms) {
				for (const auto &pat : arm.patterns) {
					auto patVal = evalExpr(doc, objFrame, *pat, std::nullopt);
					if (!patVal.has_value())
						return std::nullopt;
					auto eq = evalScalarEqual(*targetVal, *patVal, pat->loc);
					if (!eq.has_value())
						return std::nullopt;
					if (*eq) {
						auto res = evalExpr(doc, objFrame, *arm.result,
							std::move(directDeclName));
						if (!res.has_value())
							return std::nullopt;
						return finalizeSelectValue(
							std::move(*res), expected, arm.result->loc);
					}
				}
			}

			if (node.elseResult == nullptr) {
				addDiag("Evaluation / Arithmetic",
					"select expression matched no 'when' arm and has no 'else' "
					"arm",
					loc);
				return std::nullopt;
			}

			auto elseVal = evalExpr(
				doc, objFrame, *node.elseResult, std::move(directDeclName));
			if (!elseVal.has_value())
				return std::nullopt;
			return finalizeSelectValue(
				std::move(*elseVal), expected, node.elseResult->loc);
		}

		for (const auto &arm : node.arms) {
			const auto &condExpr = *arm.patterns.front();
			auto condVal = evalExpr(doc, objFrame, condExpr, std::nullopt);
			if (!condVal.has_value())
				return std::nullopt;
			if (!condVal->isBool()) {
				addDiag("Type",
					"'when' condition must evaluate to Boolean, got " +
						std::string(toString(condVal->kind())),
					condExpr.loc);
				return std::nullopt;
			}
			if (condVal->asBool()) {
				auto res = evalExpr(
					doc, objFrame, *arm.result, std::move(directDeclName));
				if (!res.has_value())
					return std::nullopt;
				return finalizeSelectValue(
					std::move(*res), expected, arm.result->loc);
			}
		}

		if (node.elseResult == nullptr) {
			addDiag("Evaluation / Arithmetic",
				"select expression matched no 'when' arm and has no 'else' arm",
				loc);
			return std::nullopt;
		}

		auto elseVal = evalExpr(
			doc, objFrame, *node.elseResult, std::move(directDeclName));
		if (!elseVal.has_value())
			return std::nullopt;
		return finalizeSelectValue(
			std::move(*elseVal), expected, node.elseResult->loc);
	}

	std::optional<Value> evalBinary(DocInstance &doc, ObjectFrame *objFrame,
		const BinaryExprAst &node, const SourceLocation &loc) {
		auto lhs = evalExpr(doc, objFrame, *node.lhs, std::nullopt);
		if (!lhs.has_value())
			return std::nullopt;
		auto rhs = evalExpr(doc, objFrame, *node.rhs, std::nullopt);
		if (!rhs.has_value())
			return std::nullopt;

		if (node.op == BinaryOp::Add && lhs->isString() && rhs->isString()) {
			const std::string &a = lhs->asString();
			const std::string &b = rhs->asString();
			if (!reserveStringMemory(a.size() + b.size(), loc))
				return std::nullopt;
			std::string out;
			out.reserve(a.size() + b.size());
			out.append(a);
			out.append(b);
			return Value::makeString(std::move(out));
		}

		if (!lhs->isNumber() || !rhs->isNumber()) {
			addDiag("Type",
				"invalid operand types (" + std::string(toString(lhs->kind())) +
					" and " + std::string(toString(rhs->kind())) +
					") for operator",
				loc);
			return std::nullopt;
		}

		const bool bothInt = lhs->isInt() && rhs->isInt();

		if (node.op == BinaryOp::TrueDiv) {
			if ((rhs->isInt() && rhs->asInt() == 0) ||
				(rhs->isFloat() && rhs->asFloat() == 0.0)) {
				addDiag("Evaluation / Arithmetic", "division by zero", loc);
				return std::nullopt;
			}
			auto aOpt = lhs->isInt()
				? convertIntToFloat(lhs->asInt(), node.lhs->loc)
				: std::optional<double>(lhs->asFloat());
			if (!aOpt.has_value())
				return std::nullopt;
			auto bOpt = rhs->isInt()
				? convertIntToFloat(rhs->asInt(), node.rhs->loc)
				: std::optional<double>(rhs->asFloat());
			if (!bOpt.has_value())
				return std::nullopt;
			const double res = *aOpt / *bOpt;
			if (!std::isfinite(res)) {
				addDiag("Evaluation / Arithmetic", "non-finite float64 result",
					loc);
				return std::nullopt;
			}
			return Value::makeFloat(res);
		}

		if (bothInt) {
			const std::int64_t a = lhs->asInt();
			const std::int64_t b = rhs->asInt();
			std::int64_t out = 0;

			switch (node.op) {
			case BinaryOp::Add: {
				auto res = checkedAddInt64(a, b);
				if (!res.has_value()) {
					addDiag("Evaluation / Arithmetic",
						"int64 addition overflow", loc);
					return std::nullopt;
				}
				return Value::makeInt(*res);
			}
			case BinaryOp::Sub: {
				auto res = checkedSubInt64(a, b);
				if (!res.has_value()) {
					addDiag("Evaluation / Arithmetic",
						"int64 subtraction overflow", loc);
					return std::nullopt;
				}
				return Value::makeInt(*res);
			}
			case BinaryOp::Mul: {
				auto res = checkedMulInt64(a, b);
				if (!res.has_value()) {
					addDiag("Evaluation / Arithmetic",
						"int64 multiplication overflow", loc);
					return std::nullopt;
				}
				return Value::makeInt(*res);
			}
			case BinaryOp::FloorDiv:
				if (b == 0) {
					addDiag("Evaluation / Arithmetic", "floor division by zero",
						loc);
					return std::nullopt;
				}
				if (a == std::numeric_limits<std::int64_t>::min() && b == -1) {
					addDiag("Evaluation / Arithmetic",
						"int64 floor division overflow", loc);
					return std::nullopt;
				}
				out = a / b;
				if (const std::int64_t r = a % b;
					r != 0 && ((r < 0) != (b < 0))) {
					--out;
				}
				return Value::makeInt(out);
			case BinaryOp::Mod:
				if (b == 0) {
					addDiag("Evaluation / Arithmetic", "modulo by zero", loc);
					return std::nullopt;
				}
				if (a == std::numeric_limits<std::int64_t>::min() && b == -1)
					return Value::makeInt(0);
				out = a % b;
				if (out != 0 && ((out < 0) != (b < 0)))
					out += b;
				return Value::makeInt(out);
			case BinaryOp::TrueDiv:
				break;
			}
		}

		if (node.op == BinaryOp::FloorDiv || node.op == BinaryOp::Mod) {
			if ((rhs->isInt() && rhs->asInt() == 0) ||
				(rhs->isFloat() && rhs->asFloat() == 0.0)) {
				addDiag("Evaluation / Arithmetic",
					node.op == BinaryOp::FloorDiv ? "floor division by zero"
												  : "modulo by zero",
					loc);
				return std::nullopt;
			}
		}

		auto aOpt = lhs->isInt()
			? convertIntToFloat(lhs->asInt(), node.lhs->loc)
			: std::optional<double>(lhs->asFloat());
		if (!aOpt.has_value())
			return std::nullopt;
		auto bOpt = rhs->isInt()
			? convertIntToFloat(rhs->asInt(), node.rhs->loc)
			: std::optional<double>(rhs->asFloat());
		if (!bOpt.has_value())
			return std::nullopt;

		const double a = *aOpt;
		const double b = *bOpt;
		double res = 0.0;
		switch (node.op) {
		case BinaryOp::Add:
			res = a + b;
			break;
		case BinaryOp::Sub:
			res = a - b;
			break;
		case BinaryOp::Mul:
			res = a * b;
			break;
		case BinaryOp::FloorDiv:
			res = std::floor(a / b);
			break;
		case BinaryOp::Mod:
			res = a - std::floor(a / b) * b;
			break;
		case BinaryOp::TrueDiv:
			break;
		}
		if (!std::isfinite(res)) {
			addDiag(
				"Evaluation / Arithmetic", "non-finite float64 result", loc);
			return std::nullopt;
		}
		return Value::makeFloat(res);
	}

	const EvalOptions &options_;
	const PolicyRules rules_;
	std::vector<Diagnostic> &diags_;
	bool &truncated_;
	std::vector<Diagnostic> &warnings_;
	bool &warningsTruncated_;
	std::uint64_t nextObjectId_ = 1;
	std::size_t allocatedStringBytes_ = 0;
	std::vector<std::string> activeDecls_;
	std::vector<std::string> activeStaticDecls_;
	std::vector<std::filesystem::path> activeImports_;
	std::unordered_map<std::string, std::shared_ptr<DocInstance>> importCache_;
	std::unordered_map<const SelectExprAst *, StaticType> selectTypes_;
};

std::shared_ptr<const Document> exportDocTree(const DocInstance &src,
	std::unordered_map<const DocInstance *, std::shared_ptr<const Document>>
		&cache) {
	if (auto it = cache.find(&src); it != cache.end())
		return it->second;

	auto out = std::make_shared<Document>();
	out->path = src.canonicalPath.empty()
		? std::filesystem::path(src.displayName)
		: src.canonicalPath;
	out->declarations = src.orderedDecls;
	out->imports.reserve(src.orderedImports.size());
	for (const auto &[alias, child] : src.orderedImports) {
		out->imports.push_back(
			ImportedDocument{alias, exportDocTree(*child, cache)});
	}
	cache.emplace(&src, out);
	return out;
}

Document buildRootDocument(DocInstance &src, std::filesystem::path rootPath) {
	Document out;
	out.path = std::move(rootPath);
	out.declarations = std::move(src.orderedDecls);

	std::unordered_map<const DocInstance *, std::shared_ptr<const Document>>
		cache;
	out.imports.reserve(src.orderedImports.size());
	for (const auto &[alias, child] : src.orderedImports) {
		out.imports.push_back(
			ImportedDocument{alias, exportDocTree(*child, cache)});
	}
	return out;
}

} // namespace

std::expected<Document, ErrorReport> evaluateStringImpl(std::string_view source,
	std::string documentName, const EvalOptions &options) {
	std::vector<Diagnostic> diags;
	bool truncated = false;
	std::vector<Diagnostic> warnings;
	bool warningsTruncated = false;
	Evaluator eval(options, diags, truncated, warnings, warningsTruncated);
	auto doc = eval.evalRootString(source, documentName);
	if (!doc || !diags.empty()) {
		return std::unexpected(ErrorReport{std::move(diags), truncated,
			std::move(warnings), warningsTruncated});
	}

	Document out = buildRootDocument(*doc, std::filesystem::path(documentName));
	out.warnings = std::move(warnings);
	out.warningsTruncated = warningsTruncated;
	return out;
}

std::expected<Document, ErrorReport> evaluateFileImpl(
	const std::filesystem::path &path, const EvalOptions &options) {
	std::vector<Diagnostic> diags;
	bool truncated = false;
	std::vector<Diagnostic> warnings;
	bool warningsTruncated = false;
	Evaluator eval(options, diags, truncated, warnings, warningsTruncated);
	if (!eval.validateObjectSchemas()) {
		return std::unexpected(ErrorReport{std::move(diags), truncated,
			std::move(warnings), warningsTruncated});
	}
	SourceLocation rootLoc{"<host>", 1, 1};
	std::filesystem::path rootLogical = path.parent_path().lexically_normal();
	if (rootLogical == ".")
		rootLogical.clear();
	auto doc = eval.loadAndEvalFile(path, rootLogical, rootLoc, true);
	if (!doc || !diags.empty()) {
		return std::unexpected(ErrorReport{std::move(diags), truncated,
			std::move(warnings), warningsTruncated});
	}

	Document out = buildRootDocument(*doc, path);
	out.warnings = std::move(warnings);
	out.warningsTruncated = warningsTruncated;
	return out;
}

} // namespace jv::detail
