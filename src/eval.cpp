module;

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

module jv;

import :eval;
import :format;
import :lexer;
import :parser;
import :utf8;

namespace jv::detail {

namespace {

enum class EvalState { Unvisited, Evaluating, Done };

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
	return isValidMemberIdent(s, maxLen) && s != "jv";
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

class Evaluator {
  public:
	Evaluator(const EvalOptions &options, std::vector<Diagnostic> &diags,
		bool &truncated)
		: options_(options), diags_(diags), truncated_(truncated) {}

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

		if (!parseDocument(tokens, displayName, options_.limits, doc->ast,
				diags_, truncated_)) {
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

		if (activeDecls_.size() >= options_.limits.maxDependencyDepth) {
			addDiag("Limit", "reference dependency chain length exceeds limit",
				decl.nameLoc);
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
				} else if constexpr (std::is_same_v<T, BinaryExprAst>) {
					return evalBinary(doc, objFrame, node, expr.loc);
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
		if (activeDecls_.size() >= options_.limits.maxDependencyDepth) {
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
			const double a = lhs->asNumberAsFloat();
			const double b = rhs->asNumberAsFloat();
			if (b == 0.0) {
				addDiag("Evaluation / Arithmetic", "division by zero", loc);
				return std::nullopt;
			}
			const double res = a / b;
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

		const double a = lhs->asNumberAsFloat();
		const double b = rhs->asNumberAsFloat();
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
			if (b == 0.0) {
				addDiag(
					"Evaluation / Arithmetic", "floor division by zero", loc);
				return std::nullopt;
			}
			res = std::floor(a / b);
			break;
		case BinaryOp::Mod:
			if (b == 0.0) {
				addDiag("Evaluation / Arithmetic", "modulo by zero", loc);
				return std::nullopt;
			}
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
	std::vector<Diagnostic> &diags_;
	bool &truncated_;
	std::uint64_t nextObjectId_ = 1;
	std::size_t allocatedStringBytes_ = 0;
	std::vector<std::string> activeDecls_;
	std::vector<std::filesystem::path> activeImports_;
	std::unordered_map<std::string, std::shared_ptr<DocInstance>> importCache_;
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
	Evaluator eval(options, diags, truncated);
	auto doc = eval.evalRootString(source, documentName);
	if (!doc || !diags.empty())
		return std::unexpected(ErrorReport{std::move(diags), truncated});

	return buildRootDocument(*doc, std::filesystem::path(documentName));
}

std::expected<Document, ErrorReport> evaluateFileImpl(
	const std::filesystem::path &path, const EvalOptions &options) {
	std::vector<Diagnostic> diags;
	bool truncated = false;
	Evaluator eval(options, diags, truncated);
	if (!eval.validateObjectSchemas())
		return std::unexpected(ErrorReport{std::move(diags), truncated});
	SourceLocation rootLoc{"<host>", 1, 1};
	std::filesystem::path rootLogical = path.parent_path().lexically_normal();
	if (rootLogical == ".")
		rootLogical.clear();
	auto doc = eval.loadAndEvalFile(path, rootLogical, rootLoc, true);
	if (!doc || !diags.empty())
		return std::unexpected(ErrorReport{std::move(diags), truncated});

	return buildRootDocument(*doc, path);
}

} // namespace jv::detail
