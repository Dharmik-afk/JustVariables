module jv:parser;

import std;
import :format;
import :lexer;
import :types;

namespace jv::detail {

struct ExprAst;

struct IntExprAst {
	std::int64_t value = 0;
};

struct FloatExprAst {
	double value = 0.0;
};

struct BoolExprAst {
	bool value = false;
};

struct StrLitExprAst {
	std::string text;
};

struct AstStringPiece {
	bool isInterp = false;
	std::string literal;
	std::unique_ptr<ExprAst> expr;
	std::optional<FormatSpec> spec;
	SourceLocation loc;
};

struct InterpStrExprAst {
	std::vector<AstStringPiece> pieces;
};

struct PostfixStepAst {
	bool isField = true;
	std::string fieldName;
	std::unique_ptr<ExprAst> indexExpr;
	SourceLocation loc;
};

struct VarRefExprAst {
	std::string root;
	std::vector<PostfixStepAst> steps;
};

struct ListExprAst {
	std::vector<std::unique_ptr<ExprAst>> elements;
};

struct FieldDeclAst {
	std::string name;
	SourceLocation nameLoc;
	std::unique_ptr<ExprAst> value;
};

struct ObjectExprAst {
	std::string typeName;
	SourceLocation typeLoc;
	std::vector<FieldDeclAst> fields;
};

struct UnaryExprAst {
	char op = '+';
	std::unique_ptr<ExprAst> rhs;
};

enum class BinaryOp { Add, Sub, Mul, TrueDiv, FloorDiv, Mod };

enum class CmpOp { Eq, Ne, Lt, Le, Gt, Ge };

enum class LogicOp { And, Or };

struct BinaryExprAst {
	BinaryOp op = BinaryOp::Add;
	std::unique_ptr<ExprAst> lhs;
	std::unique_ptr<ExprAst> rhs;
};

struct UnaryNotExprAst {
	std::unique_ptr<ExprAst> rhs;
};

struct BinaryCmpExprAst {
	CmpOp op = CmpOp::Eq;
	std::unique_ptr<ExprAst> lhs;
	std::unique_ptr<ExprAst> rhs;
};

struct BinaryLogicExprAst {
	LogicOp op = LogicOp::And;
	std::unique_ptr<ExprAst> lhs;
	std::unique_ptr<ExprAst> rhs;
};

struct SelectArmAst {
	std::vector<std::unique_ptr<ExprAst>> patterns;
	SourceLocation whenLoc;
	std::unique_ptr<ExprAst> result;
};

struct SelectExprAst {
	std::unique_ptr<ExprAst> target;
	std::vector<SelectArmAst> arms;
	std::unique_ptr<ExprAst> elseResult;
	SourceLocation elseLoc;
};

struct ExprAst {
	SourceLocation loc;
	std::variant<IntExprAst, FloatExprAst, BoolExprAst, StrLitExprAst,
		InterpStrExprAst, VarRefExprAst, ListExprAst, ObjectExprAst,
		UnaryExprAst, UnaryNotExprAst, BinaryExprAst, BinaryCmpExprAst,
		BinaryLogicExprAst, SelectExprAst>
		data;
};

struct DeclAst {
	std::string name;
	SourceLocation nameLoc;
	bool isJvImport = false;
	bool isJvSource = false;
	std::unique_ptr<ExprAst> value;
};

struct DocumentAst {
	std::vector<DeclAst> declarations;
};

struct PolicyRules {
	bool requireSelectElse = true;
	bool rejectUnknownBranchType = true;
	bool rejectDuplicateLiteralArms = true;
	bool requireSameObjectBranchType = true;
	bool rejectIntToFloatPrecisionLoss = true;
};

constexpr PolicyRules resolvePolicy(PolicyMode mode) noexcept {
	if (mode == PolicyMode::Permissive) {
		return PolicyRules{
			.requireSelectElse = false,
			.rejectUnknownBranchType = false,
			.rejectDuplicateLiteralArms = false,
			.requireSameObjectBranchType = false,
			.rejectIntToFloatPrecisionLoss = false,
		};
	}
	return PolicyRules{};
}

bool parseDocument(const std::vector<Token> &tokens, std::string_view docName,
	const Limits &limits, PolicyMode policy, DocumentAst &out,
	std::vector<Diagnostic> &diags, bool &truncated,
	std::vector<Diagnostic> &warnings, bool &warningsTruncated);

} // namespace jv::detail
