module;

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

module jv;

import :format;
import :lexer;
import :parser;

namespace jv::detail {

namespace {

class Parser {
  public:
	Parser(const std::vector<Token> &tokens, std::string_view docName,
		const Limits &limits, std::vector<Diagnostic> &diags, bool &truncated,
		std::size_t initialDepth = 0)
		: tokens_(tokens), docName_(docName), limits_(limits), diags_(diags),
		  truncated_(truncated), depth_(initialDepth) {}

	bool parseDoc(DocumentAst &out) {
		skipNewlines();
		if (peek().kind == Token::Kind::Eof) {
			addDiag("Syntax", "document must contain at least one declaration",
				peek());
			return false;
		}

		while (peek().kind != Token::Kind::Eof) {
			DeclAst decl;
			if (!parseDeclaration(decl)) {
				if (truncated_)
					return false;
				// Synchronize to next line for additional diagnostics.
				while (peek().kind != Token::Kind::Newline &&
					peek().kind != Token::Kind::Eof) {
					advance();
				}
				skipNewlines();
				continue;
			}
			out.declarations.push_back(std::move(decl));

			if (peek().kind == Token::Kind::Eof)
				break;
			if (peek().kind != Token::Kind::Newline) {
				addDiag("Syntax",
					"expected newline after top-level declaration", peek());
				if (truncated_)
					return false;
				while (peek().kind != Token::Kind::Newline &&
					peek().kind != Token::Kind::Eof) {
					advance();
				}
			}
			skipNewlines();
		}

		return diags_.empty();
	}

	std::unique_ptr<ExprAst> parseStandaloneSingleLineExpr() {
		auto expr = parseExpr(false);
		if (!expr)
			return nullptr;
		if (peek().kind != Token::Kind::Eof) {
			addDiag("Syntax",
				"unexpected trailing token in interpolation expression",
				peek());
			return nullptr;
		}
		return expr;
	}

  private:
	const Token &peek(std::size_t offset = 0) const noexcept {
		if (pos_ + offset >= tokens_.size())
			return tokens_.back();
		return tokens_[pos_ + offset];
	}

	const Token &advance() noexcept {
		const Token &t = peek();
		if (pos_ + 1 < tokens_.size())
			++pos_;
		return t;
	}

	void skipNewlines() noexcept {
		while (peek().kind == Token::Kind::Newline)
			advance();
	}

	SourceLocation locOf(const Token &t) const {
		return SourceLocation{std::string(docName_), t.line, t.col};
	}

	void addDiag(std::string category, std::string msg, const Token &t) {
		addDiagAt(std::move(category), std::move(msg), locOf(t));
	}

	void addDiagAt(std::string category, std::string msg, SourceLocation loc) {
		if (diags_.size() >= limits_.maxDiagnostics) {
			truncated_ = true;
			return;
		}
		diags_.push_back(
			Diagnostic{std::move(category), std::move(msg), std::move(loc)});
	}

	bool enterNesting(const Token &t) {
		++depth_;
		if (depth_ > limits_.maxNestingDepth) {
			addDiag("Limit", "maximum nesting depth exceeded", t);
			return false;
		}
		return true;
	}

	void leaveNesting() noexcept {
		if (depth_ > 0)
			--depth_;
	}

	bool parseDeclaration(DeclAst &out) {
		const Token &idTok = peek();
		if (idTok.kind == Token::Kind::BoolTrue ||
			idTok.kind == Token::Kind::BoolFalse) {
			addDiag("Syntax",
				"reserved keyword cannot be used as declaration identifier",
				idTok);
			return false;
		}
		if (idTok.kind != Token::Kind::Ident) {
			addDiag("Syntax", "expected declaration identifier", idTok);
			return false;
		}
		out.name = idTok.text;
		out.nameLoc = locOf(idTok);
		advance();

		if (peek().kind != Token::Kind::Equal) {
			addDiag(
				"Syntax", "expected '=' after declaration identifier", peek());
			return false;
		}
		advance();

		if (peek().kind == Token::Kind::Ident && peek().text == "jv" &&
			peek(1).kind == Token::Kind::LBrace) {
			return parseJvImport(out);
		}

		out.value = parseExpr(false);
		return out.value != nullptr;
	}

	bool parseJvImport(DeclAst &out) {
		const Token &jvTok = advance();	 // 'jv'
		const Token &lbrace = advance(); // '{'
		if (!enterNesting(lbrace))
			return false;

		skipNewlines();
		if (peek().kind == Token::Kind::RBrace) {
			addDiag("Composition (jv)",
				"'jv' block must contain exactly one field ('source' or "
				"'host')",
				jvTok);
			leaveNesting();
			return false;
		}

		const Token &fieldTok = peek();
		if (fieldTok.kind == Token::Kind::BoolTrue ||
			fieldTok.kind == Token::Kind::BoolFalse) {
			addDiag("Syntax",
				"reserved keyword cannot be used as field identifier",
				fieldTok);
			leaveNesting();
			return false;
		}
		if (fieldTok.kind != Token::Kind::Ident) {
			addDiag("Composition (jv)",
				"expected 'source' or 'host' field inside 'jv' block",
				fieldTok);
			leaveNesting();
			return false;
		}
		if (fieldTok.text != "source" && fieldTok.text != "host") {
			addDiag("Composition (jv)",
				"invalid field '" + fieldTok.text +
					"' in 'jv' block (expected 'source' or 'host')",
				fieldTok);
			leaveNesting();
			return false;
		}
		out.isJvImport = true;
		out.isJvSource = (fieldTok.text == "source");
		advance();

		if (peek().kind != Token::Kind::Equal) {
			addDiag("Syntax", "expected '=' after 'jv' field name", peek());
			leaveNesting();
			return false;
		}
		advance();

		out.value = parseExpr(false);
		if (!out.value) {
			leaveNesting();
			return false;
		}

		if (peek().kind != Token::Kind::Newline &&
			peek().kind != Token::Kind::RBrace) {
			addDiag("Composition (jv)",
				"'jv' block must contain exactly one field", peek());
			leaveNesting();
			return false;
		}
		skipNewlines();

		if (peek().kind != Token::Kind::RBrace) {
			addDiag("Composition (jv)",
				"'jv' block must contain exactly one field (unexpected extra "
				"field)",
				peek());
			leaveNesting();
			return false;
		}
		advance();
		leaveNesting();
		return true;
	}

	std::unique_ptr<ExprAst> parseExpr(bool multiline) {
		return parseAdditive(multiline);
	}

	void skipExprWs(bool multiline) noexcept {
		if (multiline)
			skipNewlines();
	}

	std::unique_ptr<ExprAst> parseAdditive(bool multiline) {
		auto lhs = parseMult(multiline);
		if (!lhs)
			return nullptr;

		for (;;) {
			std::size_t probe = 0;
			if (multiline) {
				while (peek(probe).kind == Token::Kind::Newline)
					++probe;
			}
			const Token::Kind k = peek(probe).kind;
			if (k != Token::Kind::Plus && k != Token::Kind::Minus)
				break;
			skipExprWs(multiline);
			const Token &opTok = advance();
			skipExprWs(multiline);
			auto rhs = parseMult(multiline);
			if (!rhs)
				return nullptr;

			auto node = std::make_unique<ExprAst>();
			node->loc = locOf(opTok);
			node->data = BinaryExprAst{
				k == Token::Kind::Plus ? BinaryOp::Add : BinaryOp::Sub,
				std::move(lhs), std::move(rhs)};
			lhs = std::move(node);
		}
		return lhs;
	}

	std::unique_ptr<ExprAst> parseMult(bool multiline) {
		auto lhs = parseUnary(multiline, 0);
		if (!lhs)
			return nullptr;

		for (;;) {
			std::size_t probe = 0;
			if (multiline) {
				while (peek(probe).kind == Token::Kind::Newline)
					++probe;
			}
			const Token::Kind k = peek(probe).kind;
			if (k != Token::Kind::Star && k != Token::Kind::Slash &&
				k != Token::Kind::FloorDiv && k != Token::Kind::Percent) {
				break;
			}
			skipExprWs(multiline);
			const Token &opTok = advance();
			skipExprWs(multiline);
			auto rhs = parseUnary(multiline, 0);
			if (!rhs)
				return nullptr;

			BinaryOp op = BinaryOp::Mul;
			if (k == Token::Kind::Slash)
				op = BinaryOp::TrueDiv;
			else if (k == Token::Kind::FloorDiv)
				op = BinaryOp::FloorDiv;
			else if (k == Token::Kind::Percent)
				op = BinaryOp::Mod;

			auto node = std::make_unique<ExprAst>();
			node->loc = locOf(opTok);
			node->data = BinaryExprAst{op, std::move(lhs), std::move(rhs)};
			lhs = std::move(node);
		}
		return lhs;
	}

	std::unique_ptr<ExprAst> parseUnary(
		bool multiline, std::size_t unaryDepth) {
		const Token &t = peek();
		if (t.kind == Token::Kind::Plus || t.kind == Token::Kind::Minus) {
			const char op = (t.kind == Token::Kind::Plus) ? '+' : '-';
			const SourceLocation opLoc = locOf(t);
			advance();
			skipExprWs(multiline);

			// Section 5.1: Single direct unary '-' on 9223372036854775808
			// produces INT64_MIN.
			if (unaryDepth == 0 && op == '-' &&
				peek().kind == Token::Kind::IntLit && peek().isMinIntAbs) {
				const Token &numTok = advance();
				if (!checkNoDisallowedPostfix())
					return nullptr;
				auto node = std::make_unique<ExprAst>();
				node->loc = locOf(numTok);
				node->data =
					IntExprAst{std::numeric_limits<std::int64_t>::min()};
				return node;
			}

			auto rhs = parseUnary(multiline, unaryDepth + 1);
			if (!rhs)
				return nullptr;
			auto node = std::make_unique<ExprAst>();
			node->loc = opLoc;
			node->data = UnaryExprAst{op, std::move(rhs)};
			return node;
		}
		return parsePrimary(multiline);
	}

	bool checkNoDisallowedPostfix() {
		if (peek().kind == Token::Kind::Dot ||
			peek().kind == Token::Kind::LBracket) {
			addDiag("Syntax",
				"postfix '.' and '[]' may only be applied to "
				"identifier-rooted references",
				peek());
			return false;
		}
		return true;
	}

	std::unique_ptr<ExprAst> parsePrimary(bool multiline) {
		const Token &t = peek();
		switch (t.kind) {
		case Token::Kind::IntLit: {
			if (t.isMinIntAbs) {
				addDiag("Encoding / Lexical", "int64 literal overflow", t);
				return nullptr;
			}
			auto node = std::make_unique<ExprAst>();
			node->loc = locOf(t);
			node->data = IntExprAst{t.intVal};
			advance();
			if (!checkNoDisallowedPostfix())
				return nullptr;
			return node;
		}
		case Token::Kind::FloatLit: {
			auto node = std::make_unique<ExprAst>();
			node->loc = locOf(t);
			node->data = FloatExprAst{t.floatVal};
			advance();
			if (!checkNoDisallowedPostfix())
				return nullptr;
			return node;
		}
		case Token::Kind::BoolTrue:
		case Token::Kind::BoolFalse: {
			auto node = std::make_unique<ExprAst>();
			node->loc = locOf(t);
			node->data = BoolExprAst{t.kind == Token::Kind::BoolTrue};
			advance();
			if (!checkNoDisallowedPostfix())
				return nullptr;
			return node;
		}
		case Token::Kind::RawString:
		case Token::Kind::PlainString: {
			auto node = std::make_unique<ExprAst>();
			node->loc = locOf(t);
			node->data = StrLitExprAst{t.text};
			advance();
			if (!checkNoDisallowedPostfix())
				return nullptr;
			return node;
		}
		case Token::Kind::QuotedString:
			return parseQuotedString();
		case Token::Kind::LParen: {
			const Token &lp = advance();
			if (!enterNesting(lp))
				return nullptr;
			skipNewlines();
			auto inner = parseExpr(true);
			if (!inner) {
				leaveNesting();
				return nullptr;
			}
			skipNewlines();
			if (peek().kind != Token::Kind::RParen) {
				addDiag("Syntax", "expected closing ')'", peek());
				leaveNesting();
				return nullptr;
			}
			advance();
			leaveNesting();
			if (!checkNoDisallowedPostfix())
				return nullptr;
			return inner;
		}
		case Token::Kind::LBracket:
			return parseList();
		case Token::Kind::Ident: {
			if (peek(1).kind == Token::Kind::LBrace)
				return parseObject();
			return parseReference();
		}
		default:
			addDiag("Syntax", "expected expression", t);
			return nullptr;
		}
		(void)multiline;
	}

	std::unique_ptr<ExprAst> parseQuotedString() {
		const Token &tok = advance();
		auto node = std::make_unique<ExprAst>();
		node->loc = locOf(tok);

		InterpStrExprAst interpAst;
		for (const auto &seg : tok.segments) {
			AstStringPiece piece;
			piece.isInterp = seg.isInterp;
			if (!seg.isInterp) {
				piece.literal = seg.literalText;
				interpAst.pieces.push_back(std::move(piece));
				continue;
			}

			piece.loc = SourceLocation{
				std::string(docName_), seg.exprLine, seg.exprCol};
			if (depth_ + 1 > limits_.maxNestingDepth) {
				addDiagAt("Limit", "maximum nesting depth exceeded", piece.loc);
				return nullptr;
			}

			Parser subParser(seg.interpTokens, docName_, limits_, diags_,
				truncated_, depth_ + 1);
			piece.expr = subParser.parseStandaloneSingleLineExpr();
			if (!piece.expr)
				return nullptr;

			if (seg.formatSpec.has_value()) {
				auto parsedSpec = parseFormatSpec(
					*seg.formatSpec, limits_.maxStringMemoryBytes);
				if (!parsedSpec) {
					addDiagAt(parsedSpec.error().category,
						parsedSpec.error().message,
						SourceLocation{
							std::string(docName_), seg.specLine, seg.specCol});
					return nullptr;
				}
				piece.spec = *parsedSpec;
			}
			interpAst.pieces.push_back(std::move(piece));
		}

		node->data = std::move(interpAst);
		if (!checkNoDisallowedPostfix())
			return nullptr;
		return node;
	}

	std::unique_ptr<ExprAst> parseList() {
		const Token &lb = advance();
		if (!enterNesting(lb))
			return nullptr;

		ListExprAst listAst;
		skipNewlines();
		while (peek().kind != Token::Kind::RBracket &&
			peek().kind != Token::Kind::Eof) {
			if (listAst.elements.size() >= limits_.maxListElements) {
				addDiag("Limit", "list exceeds maximum element count", peek());
				leaveNesting();
				return nullptr;
			}
			auto elem = parseExpr(true);
			if (!elem) {
				leaveNesting();
				return nullptr;
			}
			listAst.elements.push_back(std::move(elem));
			skipNewlines();
			if (peek().kind == Token::Kind::Comma) {
				advance();
				skipNewlines();
			} else if (peek().kind != Token::Kind::RBracket) {
				addDiag(
					"Syntax", "expected ',' or ']' in list literal", peek());
				leaveNesting();
				return nullptr;
			}
		}

		if (peek().kind != Token::Kind::RBracket) {
			addDiag("Syntax", "unclosed '[' in list literal", lb);
			leaveNesting();
			return nullptr;
		}
		advance();
		leaveNesting();

		if (!checkNoDisallowedPostfix())
			return nullptr;

		auto node = std::make_unique<ExprAst>();
		node->loc = locOf(lb);
		node->data = std::move(listAst);
		return node;
	}

	std::unique_ptr<ExprAst> parseObject() {
		const Token &typeTok = advance();
		if (typeTok.text == "jv") {
			addDiag("Syntax",
				"'jv' block is only allowed as the direct right-hand side of "
				"a top-level declaration",
				typeTok);
			return nullptr;
		}

		const Token &lb = advance(); // '{'
		if (!enterNesting(lb))
			return nullptr;

		ObjectExprAst objAst;
		objAst.typeName = typeTok.text;
		objAst.typeLoc = locOf(typeTok);

		skipNewlines();
		if (peek().kind == Token::Kind::RBrace) {
			addDiag("Syntax", "object literal cannot be empty", lb);
			leaveNesting();
			return nullptr;
		}

		std::unordered_set<std::string> seenFields;
		for (;;) {
			if (objAst.fields.size() >= limits_.maxObjectFields) {
				addDiag("Limit", "object exceeds maximum field count", peek());
				leaveNesting();
				return nullptr;
			}

			const Token &fieldTok = peek();
			if (fieldTok.kind == Token::Kind::BoolTrue ||
				fieldTok.kind == Token::Kind::BoolFalse) {
				addDiag("Syntax",
					"reserved keyword cannot be used as object field "
					"identifier",
					fieldTok);
				leaveNesting();
				return nullptr;
			}
			if (fieldTok.kind != Token::Kind::Ident) {
				addDiag(
					"Syntax", "expected field identifier in object", fieldTok);
				leaveNesting();
				return nullptr;
			}

			if (!seenFields.insert(fieldTok.text).second) {
				addDiag("Declaration / Scope",
					"duplicate field '" + fieldTok.text + "' in object",
					fieldTok);
				leaveNesting();
				return nullptr;
			}

			FieldDeclAst f;
			f.name = fieldTok.text;
			f.nameLoc = locOf(fieldTok);
			advance();

			if (peek().kind != Token::Kind::Equal) {
				addDiag(
					"Syntax", "expected '=' after object field name", peek());
				leaveNesting();
				return nullptr;
			}
			advance();

			f.value = parseExpr(false);
			if (!f.value) {
				leaveNesting();
				return nullptr;
			}
			objAst.fields.push_back(std::move(f));

			if (peek().kind == Token::Kind::RBrace)
				break;
			if (peek().kind != Token::Kind::Newline) {
				addDiag("Syntax",
					"expected newline between object field declarations",
					peek());
				leaveNesting();
				return nullptr;
			}
			skipNewlines();
			if (peek().kind == Token::Kind::RBrace)
				break;
		}

		if (peek().kind != Token::Kind::RBrace) {
			addDiag("Syntax", "unclosed '{' in object literal", lb);
			leaveNesting();
			return nullptr;
		}
		advance();
		leaveNesting();

		if (!checkNoDisallowedPostfix())
			return nullptr;

		auto node = std::make_unique<ExprAst>();
		node->loc = locOf(typeTok);
		node->data = std::move(objAst);
		return node;
	}

	std::unique_ptr<ExprAst> parseReference() {
		const Token &rootTok = advance();
		VarRefExprAst ref;
		ref.root = rootTok.text;

		while (peek().kind == Token::Kind::Dot ||
			peek().kind == Token::Kind::LBracket) {
			const Token &opTok = peek();
			if (opTok.precededByWs) {
				addDiag("Syntax",
					opTok.kind == Token::Kind::Dot
						? "whitespace is not allowed before '.'"
						: "whitespace is not allowed before '['",
					opTok);
				return nullptr;
			}

			if (opTok.kind == Token::Kind::Dot) {
				advance();
				const Token &memTok = peek();
				if (memTok.kind == Token::Kind::BoolTrue ||
					memTok.kind == Token::Kind::BoolFalse) {
					addDiag("Syntax",
						"reserved keyword cannot be used as member name",
						memTok);
					return nullptr;
				}
				if (memTok.kind != Token::Kind::Ident) {
					addDiag("Syntax", "expected member identifier after '.'",
						memTok);
					return nullptr;
				}
				if (memTok.precededByWs) {
					addDiag("Syntax", "whitespace is not allowed after '.'",
						memTok);
					return nullptr;
				}
				PostfixStepAst step;
				step.isField = true;
				step.fieldName = memTok.text;
				step.loc = locOf(memTok);
				ref.steps.push_back(std::move(step));
				advance();
			} else {
				const Token &lb = advance();
				if (!enterNesting(lb))
					return nullptr;
				skipNewlines();
				auto idxExpr = parseExpr(true);
				if (!idxExpr) {
					leaveNesting();
					return nullptr;
				}
				skipNewlines();
				if (peek().kind != Token::Kind::RBracket) {
					addDiag("Syntax", "expected closing ']' in index access",
						peek());
					leaveNesting();
					return nullptr;
				}
				advance();
				leaveNesting();

				PostfixStepAst step;
				step.isField = false;
				step.indexExpr = std::move(idxExpr);
				step.loc = locOf(lb);
				ref.steps.push_back(std::move(step));
			}
		}

		auto node = std::make_unique<ExprAst>();
		node->loc = locOf(rootTok);
		node->data = std::move(ref);
		return node;
	}

	const std::vector<Token> &tokens_;
	std::string_view docName_;
	const Limits &limits_;
	std::vector<Diagnostic> &diags_;
	bool &truncated_;
	std::size_t pos_ = 0;
	std::size_t depth_ = 0;
};

} // namespace

bool parseDocument(const std::vector<Token> &tokens, std::string_view docName,
	const Limits &limits, DocumentAst &out, std::vector<Diagnostic> &diags,
	bool &truncated) {
	Parser parser(tokens, docName, limits, diags, truncated, 0);
	return parser.parseDoc(out);
}

} // namespace jv::detail
