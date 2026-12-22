module jv;

import std;
import :lexer;
import :utf8;

namespace jv::detail {

namespace {

bool isIdentStart(unsigned char c) noexcept {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

bool isIdentCont(unsigned char c) noexcept {
	return isIdentStart(c) || (c >= '0' && c <= '9');
}

bool isDigit(unsigned char c) noexcept { return c >= '0' && c <= '9'; }

int hexDigitValue(unsigned char c) noexcept {
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'A' && c <= 'F')
		return 10 + (c - 'A');
	if (c >= 'a' && c <= 'f')
		return 10 + (c - 'a');
	return -1;
}

// Distinguishes overflow from underflow when std::from_chars reports
// result_out_of_range (standard C++ leaves the output value unmodified).
bool isFloatLiteralOverflow(std::string_view lit) noexcept {
	const std::size_t expMarker = lit.find_first_of("eE");
	const std::string_view signif =
		(expMarker == std::string_view::npos) ? lit : lit.substr(0, expMarker);

	const std::size_t dotPos = signif.find('.');
	std::size_t firstNonZero = std::string_view::npos;
	for (std::size_t i = 0; i < signif.size(); ++i) {
		if (signif[i] >= '1' && signif[i] <= '9') {
			firstNonZero = i;
			break;
		}
	}
	if (firstNonZero == std::string_view::npos)
		return false;

	const std::size_t absSigExp = (dotPos == std::string_view::npos)
		? (signif.size() - firstNonZero - 1)
		: (firstNonZero < dotPos ? (dotPos - firstNonZero - 1)
								 : (firstNonZero - dotPos));
	const bool sigNeg =
		(dotPos != std::string_view::npos && firstNonZero > dotPos);

	if (expMarker == std::string_view::npos)
		return !sigNeg;

	std::string_view expPart = lit.substr(expMarker + 1);
	bool expNeg = false;
	if (!expPart.empty() &&
		(expPart.front() == '+' || expPart.front() == '-')) {
		expNeg = (expPart.front() == '-');
		expPart.remove_prefix(1);
	}

	const std::size_t cap =
		(absSigExp <= std::numeric_limits<std::size_t>::max() - 1000)
		? (absSigExp + 1000)
		: std::numeric_limits<std::size_t>::max();
	std::size_t expMag = 0;
	for (char c : expPart) {
		const std::size_t d = static_cast<std::size_t>(c - '0');
		if (expMag >= cap || expMag > (cap - d) / 10) {
			expMag = cap;
			break;
		}
		expMag = expMag * 10 + d;
	}

	if (!sigNeg && !expNeg)
		return true;
	if (sigNeg && expNeg)
		return false;
	if (!sigNeg && expNeg)
		return absSigExp >= expMag;
	return expMag >= absSigExp;
}

class Lexer {
  public:
	Lexer(std::string_view src, std::string_view docName, const Limits &limits,
		std::vector<Diagnostic> &diags, bool &truncated,
		std::size_t startLine = 1, std::size_t startCol = 1,
		bool interpMode = false)
		: src_(src), docName_(docName), limits_(limits), diags_(diags),
		  truncated_(truncated), line_(startLine), col_(startCol),
		  interpMode_(interpMode) {}

	bool tokenize(std::vector<Token> &out) {
		out.clear();
		bool hadWs = false;

		while (pos_ < src_.size()) {
			const char c = src_[pos_];

			if (c == ' ' || c == '\t') {
				hadWs = true;
				++pos_;
				++col_;
				continue;
			}

			if (c == '\n') {
				if (interpMode_) {
					addDiag("Syntax", "unexpected newline inside interpolation",
						line_, col_);
					return false;
				}
				Token tok;
				tok.kind = Token::Kind::Newline;
				tok.line = line_;
				tok.col = col_;
				tok.precededByWs = hadWs;
				out.push_back(std::move(tok));
				++pos_;
				++line_;
				col_ = 1;
				hadWs = true;
				continue;
			}

			if (c == '#' && !interpMode_) {
				while (pos_ < src_.size() && src_[pos_] != '\n') {
					advanceScalar();
				}
				hadWs = true;
				continue;
			}

			Token tok;
			tok.line = line_;
			tok.col = col_;
			tok.precededByWs = hadWs;
			hadWs = false;

			if (interpMode_ && c == '\\') {
				if (!scanInterpInnerString(tok))
					return false;
				out.push_back(std::move(tok));
				continue;
			}

			if (interpMode_ && (c == '"' || c == '`')) {
				addDiag("Syntax",
					c == '`' ? "raw string literals are not permitted inside "
							   "interpolation expressions"
							 : "string literals inside interpolation must use "
							   "\\\"...\\\"",
					line_, col_);
				return false;
			}

			if (isIdentStart(static_cast<unsigned char>(c))) {
				if (!scanIdent(tok))
					return false;
				out.push_back(std::move(tok));
				continue;
			}

			if (isDigit(static_cast<unsigned char>(c))) {
				if (!scanNumber(tok))
					return false;
				out.push_back(std::move(tok));
				continue;
			}

			if (c == '`') {
				if (!scanRawString(tok))
					return false;
				out.push_back(std::move(tok));
				continue;
			}

			if (c == '"') {
				if (!scanQuotedString(tok))
					return false;
				out.push_back(std::move(tok));
				continue;
			}

			if (!scanPunct(tok))
				return false;
			out.push_back(std::move(tok));
		}

		Token eofTok;
		eofTok.kind = Token::Kind::Eof;
		eofTok.line = line_;
		eofTok.col = col_;
		eofTok.precededByWs = hadWs;
		out.push_back(std::move(eofTok));
		return diags_.empty();
	}

  private:
	void addDiag(
		std::string category, std::string msg, std::size_t l, std::size_t c) {
		if (diags_.size() >= limits_.maxDiagnostics) {
			truncated_ = true;
			return;
		}
		diags_.push_back(Diagnostic{std::move(category), std::move(msg),
			SourceLocation{std::string(docName_), l, c}});
	}

	std::string_view advanceScalar() {
		const std::size_t start = pos_;
		const unsigned char b0 = static_cast<unsigned char>(src_[pos_]);
		std::size_t len = 1;
		if ((b0 & 0xE0u) == 0xC0u)
			len = 2;
		else if ((b0 & 0xF0u) == 0xE0u)
			len = 3;
		else if ((b0 & 0xF8u) == 0xF0u)
			len = 4;
		if (pos_ + len > src_.size())
			len = src_.size() - pos_;
		pos_ += len;
		++col_;
		return src_.substr(start, len);
	}

	bool scanIdent(Token &tok) {
		const std::size_t start = pos_;
		while (pos_ < src_.size() &&
			isIdentCont(static_cast<unsigned char>(src_[pos_]))) {
			++pos_;
			++col_;
		}
		tok.text = std::string(src_.substr(start, pos_ - start));
		if (tok.text.size() > limits_.maxIdentifierLength) {
			addDiag("Limit", "identifier exceeds maximum allowed length",
				tok.line, tok.col);
			return false;
		}
		if (tok.text == "true")
			tok.kind = Token::Kind::BoolTrue;
		else if (tok.text == "false")
			tok.kind = Token::Kind::BoolFalse;
		else
			tok.kind = Token::Kind::Ident;
		return true;
	}

	bool scanNumber(Token &tok) {
		const std::size_t start = pos_;
		bool isFloat = false;

		if (src_[pos_] == '0') {
			++pos_;
			++col_;
			if (pos_ < src_.size() &&
				isDigit(static_cast<unsigned char>(src_[pos_]))) {
				addDiag("Encoding / Lexical",
					"leading zeros are not permitted in numeric literals",
					tok.line, tok.col);
				return false;
			}
		} else {
			while (pos_ < src_.size() &&
				isDigit(static_cast<unsigned char>(src_[pos_]))) {
				++pos_;
				++col_;
			}
		}

		if (pos_ < src_.size() && src_[pos_] == '.') {
			isFloat = true;
			++pos_;
			++col_;
			if (pos_ >= src_.size() ||
				!isDigit(static_cast<unsigned char>(src_[pos_]))) {
				addDiag("Encoding / Lexical",
					"decimal point in float literal must be followed by digits",
					tok.line, tok.col);
				return false;
			}
			while (pos_ < src_.size() &&
				isDigit(static_cast<unsigned char>(src_[pos_]))) {
				++pos_;
				++col_;
			}
		}

		if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
			isFloat = true;
			++pos_;
			++col_;
			if (pos_ < src_.size() &&
				(src_[pos_] == '+' || src_[pos_] == '-')) {
				++pos_;
				++col_;
			}
			if (pos_ >= src_.size() ||
				!isDigit(static_cast<unsigned char>(src_[pos_]))) {
				addDiag("Encoding / Lexical",
					"exponent in float literal must have digits", tok.line,
					tok.col);
				return false;
			}
			while (pos_ < src_.size() &&
				isDigit(static_cast<unsigned char>(src_[pos_]))) {
				++pos_;
				++col_;
			}
		}

		if (pos_ < src_.size() &&
			(isIdentStart(static_cast<unsigned char>(src_[pos_])) ||
				src_[pos_] == '.')) {
			addDiag("Encoding / Lexical", "malformed numeric literal", tok.line,
				tok.col);
			return false;
		}

		const std::string_view lit = src_.substr(start, pos_ - start);
		tok.text = std::string(lit);

		if (!isFloat) {
			std::uint64_t uval = 0;
			const char *end = lit.data() + lit.size();
			auto [ptr, ec] = std::from_chars(lit.data(), end, uval);
			if (ec != std::errc{} || ptr != end ||
				uval > 9223372036854775808ULL) {
				addDiag("Encoding / Lexical", "int64 literal overflow",
					tok.line, tok.col);
				return false;
			}
			tok.kind = Token::Kind::IntLit;
			if (uval == 9223372036854775808ULL) {
				tok.isMinIntAbs = true;
				tok.intVal = 0;
			} else {
				tok.intVal = static_cast<std::int64_t>(uval);
			}
			return true;
		}

		double fval = 0.0;
		const char *end = lit.data() + lit.size();
		auto [ptr, ec] = std::from_chars(lit.data(), end, fval);
		const bool isOverflow = (ec == std::errc::result_out_of_range) &&
			isFloatLiteralOverflow(lit);
		if (ptr != end || !std::isfinite(fval) || isOverflow ||
			(ec != std::errc{} && ec != std::errc::result_out_of_range)) {
			addDiag("Encoding / Lexical",
				"float64 literal overflow or malformed", tok.line, tok.col);
			return false;
		}
		tok.kind = Token::Kind::FloatLit;
		tok.floatVal = fval;
		return true;
	}

	bool scanRawString(Token &tok) {
		++pos_; // skip opening `
		++col_;
		std::string out;
		while (pos_ < src_.size()) {
			const char c = src_[pos_];
			if (c == '`') {
				++pos_;
				++col_;
				tok.kind = Token::Kind::RawString;
				tok.text = std::move(out);
				return true;
			}
			if (c == '\n') {
				addDiag("Syntax", "unterminated raw string literal", tok.line,
					tok.col);
				return false;
			}
			out.append(advanceScalar());
		}
		addDiag("Syntax", "unterminated raw string literal", tok.line, tok.col);
		return false;
	}

	bool decodeEscape(
		std::string &out, std::size_t escLine, std::size_t escCol) {
		// Current pos_ is right after '\'
		if (pos_ >= src_.size() || src_[pos_] == '\n') {
			addDiag("Syntax", "unterminated escape sequence", escLine, escCol);
			return false;
		}
		const char esc = src_[pos_++];
		++col_;
		switch (esc) {
		case 'n':
			out.push_back('\n');
			return true;
		case 't':
			out.push_back('\t');
			return true;
		case 'r':
			out.push_back('\r');
			return true;
		case '0':
			out.push_back('\0');
			return true;
		case '"':
			out.push_back('"');
			return true;
		case '\\':
			out.push_back('\\');
			return true;
		case 'u':
		case 'U': {
			const std::size_t digits = (esc == 'u') ? 4 : 8;
			if (pos_ + digits > src_.size()) {
				addDiag("Encoding / Lexical", "incomplete unicode escape",
					escLine, escCol);
				return false;
			}
			std::uint32_t cp = 0;
			for (std::size_t k = 0; k < digits; ++k) {
				const int dv =
					hexDigitValue(static_cast<unsigned char>(src_[pos_]));
				if (dv < 0) {
					addDiag("Encoding / Lexical",
						"invalid hex digit in unicode escape", escLine, escCol);
					return false;
				}
				cp = (cp << 4) | static_cast<std::uint32_t>(dv);
				++pos_;
				++col_;
			}
			if ((cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
				addDiag("Encoding / Lexical",
					"invalid unicode scalar value in escape sequence", escLine,
					escCol);
				return false;
			}
			appendUtf8Scalar(cp, out);
			return true;
		}
		default:
			addDiag("Encoding / Lexical",
				std::string("unrecognized escape sequence '\\") + esc + "'",
				escLine, escCol);
			return false;
		}
	}

	bool scanInterpInnerString(Token &tok) {
		const std::size_t startLine = line_;
		const std::size_t startCol = col_;
		// Expect opening \"
		if (pos_ + 1 >= src_.size() || src_[pos_ + 1] != '"') {
			addDiag("Encoding / Lexical",
				"unexpected '\\' in interpolation expression", startLine,
				startCol);
			return false;
		}
		pos_ += 2;
		col_ += 2;

		std::string out;
		while (pos_ < src_.size()) {
			const char c = src_[pos_];
			if (c == '\\') {
				const std::size_t escLine = line_;
				const std::size_t escCol = col_;
				++pos_;
				++col_;
				if (pos_ < src_.size() && src_[pos_] == '"') {
					++pos_;
					++col_;
					tok.kind = Token::Kind::PlainString;
					tok.text = std::move(out);
					return true;
				}
				if (!decodeEscape(out, escLine, escCol))
					return false;
				continue;
			}
			if (c == '"' || c == '\n') {
				addDiag("Syntax",
					"unterminated inner string literal in interpolation",
					startLine, startCol);
				return false;
			}
			out.append(advanceScalar());
		}

		addDiag("Syntax", "unterminated inner string literal in interpolation",
			startLine, startCol);
		return false;
	}

	bool scanQuotedString(Token &tok) {
		++pos_; // skip opening "
		++col_;

		std::vector<StringSegment> segments;
		std::string litBuf;

		auto flushLiteral = [&]() {
			if (!litBuf.empty()) {
				StringSegment seg;
				seg.isInterp = false;
				seg.literalText = std::move(litBuf);
				segments.push_back(std::move(seg));
				litBuf.clear();
			}
		};

		while (pos_ < src_.size()) {
			const char c = src_[pos_];
			if (c == '"') {
				++pos_;
				++col_;
				flushLiteral();
				tok.kind = Token::Kind::QuotedString;
				tok.segments = std::move(segments);
				return true;
			}
			if (c == '\n') {
				addDiag("Syntax", "unterminated quoted string literal",
					tok.line, tok.col);
				return false;
			}
			if (c == '\\') {
				const std::size_t escLine = line_;
				const std::size_t escCol = col_;
				++pos_;
				++col_;
				if (!decodeEscape(litBuf, escLine, escCol))
					return false;
				continue;
			}
			if (c == '}') {
				if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '}') {
					litBuf.push_back('}');
					pos_ += 2;
					col_ += 2;
					continue;
				}
				addDiag("Syntax", "unmatched '}' in quoted string literal",
					line_, col_);
				return false;
			}
			if (c == '{') {
				if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '{') {
					litBuf.push_back('{');
					pos_ += 2;
					col_ += 2;
					continue;
				}
				flushLiteral();
				StringSegment interpSeg;
				if (!scanInterpolationItem(interpSeg))
					return false;
				segments.push_back(std::move(interpSeg));
				continue;
			}
			litBuf.append(advanceScalar());
		}

		addDiag(
			"Syntax", "unterminated quoted string literal", tok.line, tok.col);
		return false;
	}

	bool scanInterpolationItem(StringSegment &seg) {
		const std::size_t openLine = line_;
		const std::size_t openCol = col_;
		++pos_; // skip '{'
		++col_;

		const std::size_t exprRawStart = pos_;
		const std::size_t exprStartLine = line_;
		const std::size_t exprStartCol = col_;

		std::size_t parenDepth = 0;
		std::size_t bracketDepth = 0;
		std::size_t braceDepth = 0;
		bool inInnerStr = false;
		std::optional<std::size_t> colonPos;
		std::size_t colonLine = 1;
		std::size_t colonCol = 1;

		while (pos_ < src_.size()) {
			const char c = src_[pos_];
			if (c == '\n') {
				addDiag("Syntax", "unclosed '{' in string interpolation",
					openLine, openCol);
				return false;
			}

			if (inInnerStr) {
				if (c == '\\') {
					if (pos_ + 1 >= src_.size() || src_[pos_ + 1] == '\n') {
						addDiag("Syntax",
							"unterminated inner string literal in "
							"interpolation",
							openLine, openCol);
						return false;
					}
					if (src_[pos_ + 1] == '"') {
						inInnerStr = false;
					}
					pos_ += 2;
					col_ += 2;
					continue;
				}
				if (c == '"') {
					addDiag("Syntax",
						"unterminated inner string literal in interpolation",
						openLine, openCol);
					return false;
				}
				advanceScalar();
				continue;
			}

			if (c == '\\') {
				if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '"') {
					inInnerStr = true;
					pos_ += 2;
					col_ += 2;
					continue;
				}
				addDiag("Encoding / Lexical",
					"unexpected '\\' inside string interpolation", line_, col_);
				return false;
			}

			if (c == '"') {
				addDiag("Syntax", "unclosed '{' in string interpolation",
					openLine, openCol);
				return false;
			}

			if (c == '(') {
				++parenDepth;
			} else if (c == ')') {
				if (parenDepth > 0)
					--parenDepth;
			} else if (c == '[') {
				++bracketDepth;
			} else if (c == ']') {
				if (bracketDepth > 0)
					--bracketDepth;
			} else if (c == '{') {
				++braceDepth;
			} else if (c == '}') {
				if (braceDepth == 0 && parenDepth == 0 && bracketDepth == 0) {
					const std::size_t itemEnd = pos_;
					++pos_; // consume '}'
					++col_;

					const std::size_t exprEnd =
						colonPos.has_value() ? *colonPos : itemEnd;
					std::string_view exprRaw =
						src_.substr(exprRawStart, exprEnd - exprRawStart);

					// Check non-empty expression
					std::size_t trimStart = 0;
					while (trimStart < exprRaw.size() &&
						(exprRaw[trimStart] == ' ' ||
							exprRaw[trimStart] == '\t')) {
						++trimStart;
					}
					if (trimStart == exprRaw.size()) {
						addDiag("Syntax",
							"empty expression in string interpolation",
							openLine, openCol);
						return false;
					}

					Lexer subLexer(exprRaw, docName_, limits_, diags_,
						truncated_, exprStartLine, exprStartCol, true);
					std::vector<Token> subTokens;
					if (!subLexer.tokenize(subTokens))
						return false;

					seg.isInterp = true;
					seg.interpTokens = std::move(subTokens);
					seg.exprLine = exprStartLine;
					seg.exprCol = exprStartCol;

					if (colonPos.has_value()) {
						std::string_view spec = src_.substr(
							*colonPos + 1, itemEnd - (*colonPos + 1));
						seg.formatSpec = std::string(spec);
						seg.specLine = colonLine;
						seg.specCol = colonCol;
					}
					return true;
				}
				if (braceDepth > 0)
					--braceDepth;
			} else if (c == ':' && !colonPos.has_value() && parenDepth == 0 &&
				bracketDepth == 0 && braceDepth == 0) {
				colonPos = pos_;
				colonLine = line_;
				colonCol = col_;
			}

			advanceScalar();
		}

		addDiag("Syntax", "unclosed '{' in string interpolation", openLine,
			openCol);
		return false;
	}

	bool scanPunct(Token &tok) {
		const char c = src_[pos_];
		switch (c) {
		case '=':
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '=') {
				tok.kind = Token::Kind::EqualEqual;
				tok.text = "==";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '>') {
				tok.kind = Token::Kind::FatArrow;
				tok.text = "=>";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			tok.kind = Token::Kind::Equal;
			break;
		case '!':
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '=') {
				tok.kind = Token::Kind::BangEqual;
				tok.text = "!=";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			tok.kind = Token::Kind::Bang;
			break;
		case '<':
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '=') {
				tok.kind = Token::Kind::LessEqual;
				tok.text = "<=";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			tok.kind = Token::Kind::Less;
			break;
		case '>':
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '=') {
				tok.kind = Token::Kind::GreaterEqual;
				tok.text = ">=";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			tok.kind = Token::Kind::Greater;
			break;
		case '&':
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '&') {
				tok.kind = Token::Kind::AmpAmp;
				tok.text = "&&";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			addDiag("Encoding / Lexical", "unexpected '&' (expected '&&')",
				tok.line, tok.col);
			return false;
		case '|':
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '|') {
				tok.kind = Token::Kind::PipePipe;
				tok.text = "||";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			addDiag("Encoding / Lexical", "unexpected '|' (expected '||')",
				tok.line, tok.col);
			return false;
		case '+':
			tok.kind = Token::Kind::Plus;
			break;
		case '-':
			tok.kind = Token::Kind::Minus;
			break;
		case '*':
			tok.kind = Token::Kind::Star;
			break;
		case '/':
			if (pos_ + 1 < src_.size() && src_[pos_ + 1] == '/') {
				tok.kind = Token::Kind::FloorDiv;
				tok.text = "//";
				pos_ += 2;
				col_ += 2;
				return true;
			}
			tok.kind = Token::Kind::Slash;
			break;
		case '%':
			tok.kind = Token::Kind::Percent;
			break;
		case '(':
			tok.kind = Token::Kind::LParen;
			break;
		case ')':
			tok.kind = Token::Kind::RParen;
			break;
		case '[':
			tok.kind = Token::Kind::LBracket;
			break;
		case ']':
			tok.kind = Token::Kind::RBracket;
			break;
		case '{':
			tok.kind = Token::Kind::LBrace;
			break;
		case '}':
			tok.kind = Token::Kind::RBrace;
			break;
		case ',':
			tok.kind = Token::Kind::Comma;
			break;
		case '.':
			tok.kind = Token::Kind::Dot;
			break;
		default:
			addDiag("Encoding / Lexical",
				std::string("unexpected character '") +
					std::string(advanceScalar()) + "'",
				tok.line, tok.col);
			return false;
		}
		tok.text = std::string(1, c);
		++pos_;
		++col_;
		return true;
	}

	std::string_view src_;
	std::string_view docName_;
	const Limits &limits_;
	std::vector<Diagnostic> &diags_;
	bool &truncated_;
	std::size_t pos_ = 0;
	std::size_t line_ = 1;
	std::size_t col_ = 1;
	bool interpMode_ = false;
};

} // namespace

bool lexDocument(std::string_view source, std::string_view docName,
	const Limits &limits, std::vector<Token> &tokensOut,
	std::vector<Diagnostic> &diags, bool &truncated) {
	Lexer lexer(source, docName, limits, diags, truncated, 1, 1, false);
	return lexer.tokenize(tokensOut);
}

} // namespace jv::detail
