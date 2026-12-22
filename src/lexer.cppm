module jv:lexer;

import std;
import :types;

namespace jv::detail {

struct Token;

struct StringSegment {
	bool isInterp = false;
	std::string literalText;
	std::vector<Token> interpTokens;
	std::optional<std::string> formatSpec;
	std::size_t exprLine = 1;
	std::size_t exprCol = 1;
	std::size_t specLine = 1;
	std::size_t specCol = 1;
};

struct Token {
	enum class Kind {
		Eof,
		Newline,
		Ident,
		BoolTrue,
		BoolFalse,
		IntLit,
		FloatLit,
		RawString,
		QuotedString,
		PlainString, // decoded inner string literal inside interpolation
		Equal,
		EqualEqual,
		BangEqual,
		Less,
		LessEqual,
		Greater,
		GreaterEqual,
		AmpAmp,
		PipePipe,
		Bang,
		FatArrow,
		Plus,
		Minus,
		Star,
		Slash,
		FloorDiv,
		Percent,
		LParen,
		RParen,
		LBracket,
		RBracket,
		LBrace,
		RBrace,
		Comma,
		Dot
	};

	Kind kind = Kind::Eof;
	std::string text;
	std::int64_t intVal = 0;
	bool isMinIntAbs = false;
	double floatVal = 0.0;
	std::vector<StringSegment> segments;
	std::size_t line = 1;
	std::size_t col = 1;
	bool precededByWs = false;
};

bool lexDocument(std::string_view source, std::string_view docName,
	const Limits &limits, std::vector<Token> &tokensOut,
	std::vector<Diagnostic> &diags, bool &truncated);

} // namespace jv::detail
