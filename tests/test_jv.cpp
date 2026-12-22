#include <unistd.h>

import std;
import jv;

namespace {

int g_failures = 0;

void fail(const std::string &msg, int line) {
	std::cerr << "FAIL (line " << line << "): " << msg << "\n";
	++g_failures;
}

#define CHECK(cond)                                                            \
	do {                                                                       \
		if (!(cond)) {                                                         \
			fail("Check failed: " #cond, __LINE__);                            \
		}                                                                      \
	} while (0)

struct ScopedTempDir {
	std::filesystem::path path;

	explicit ScopedTempDir(const std::string &tag) {
		static int counter = 0;
		path = std::filesystem::temp_directory_path() /
			("jv_test_" + tag + "_" + std::to_string(getpid()) + "_" +
				std::to_string(counter++));
		std::filesystem::remove_all(path);
		std::filesystem::create_directories(path);
	}

	~ScopedTempDir() {
		std::error_code ec;
		std::filesystem::remove_all(path, ec);
	}

	ScopedTempDir(const ScopedTempDir &) = delete;
	ScopedTempDir &operator=(const ScopedTempDir &) = delete;
};

void writeTextFile(const std::filesystem::path &p, std::string_view content) {
	std::filesystem::create_directories(p.parent_path());
	std::ofstream out(p, std::ios::binary);
	out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

jv::Document parseOk(std::string_view src, const jv::EvalOptions &opts = {}) {
	auto res = jv::parseString(src, "<test>", opts);
	if (!res) {
		fail("Expected success but got error:\n" + res.error().format(),
			__LINE__);
		return {};
	}
	return *res;
}

void expectErr(std::string_view src, std::string_view expectedCategory,
	std::string_view expectedSubstr, int line, const jv::EvalOptions &opts = {},
	std::size_t expectedDiagLine = 0) {
	auto res = jv::parseString(src, "<test>", opts);
	if (res.has_value()) {
		fail("Expected error containing '" + std::string(expectedSubstr) +
				"' for input:\n" + std::string(src),
			line);
		return;
	}
	const std::string formatted = res.error().format();
	if (!expectedCategory.empty() && !res.error().diagnostics.empty() &&
		res.error().diagnostics.front().category != expectedCategory) {
		fail("Expected category '" + std::string(expectedCategory) +
				"' but got '" + res.error().diagnostics.front().category +
				"' (" + formatted + ")",
			line);
		return;
	}
	if (expectedDiagLine != 0 && !res.error().diagnostics.empty() &&
		res.error().diagnostics.front().location.line != expectedDiagLine) {
		fail("Expected diagnostic at line " + std::to_string(expectedDiagLine) +
				" but got line " +
				std::to_string(res.error().diagnostics.front().location.line) +
				" (" + formatted + ")",
			line);
		return;
	}
	if (!expectedSubstr.empty() &&
		formatted.find(expectedSubstr) == std::string::npos) {
		fail("Expected substring '" + std::string(expectedSubstr) + "' in:\n" +
				formatted,
			line);
	}
}

#define EXPECT_ERR(src, cat, substr) expectErr(src, cat, substr, __LINE__)
#define EXPECT_ERR_AT(src, cat, substr, diagLine)                              \
	expectErr(src, cat, substr, __LINE__, {}, diagLine)

void expectStrictErr(std::string_view src, std::string_view expectedCategory,
	std::string_view expectedSubstr, int line,
	std::size_t expectedDiagLine = 0) {
	jv::EvalOptions opts;
	opts.policy = jv::PolicyMode::Strict;
	expectErr(
		src, expectedCategory, expectedSubstr, line, opts, expectedDiagLine);
}

#define EXPECT_STRICT_ERR(src, cat, substr)                                    \
	expectStrictErr(src, cat, substr, __LINE__)
#define EXPECT_STRICT_ERR_AT(src, cat, substr, diagLine)                       \
	expectStrictErr(src, cat, substr, __LINE__, diagLine)

void testUtf8BomLineEndingsAndControls() {
	// Leading BOM stripped cleanly
	{
		std::string src = "\xEF\xBB\xBF"
						  "x = 42\r\n"
						  "y = \"hi\tthere\"\r\n";
		auto doc = parseOk(src);
		CHECK(doc.find("x")->asInt() == 42);
		CHECK(doc.find("y")->asString() == "hi\tthere");
	}

	// Non-leading BOM outside string rejected
	EXPECT_ERR("x = 1\n\xEF\xBB\xBFy = 2\n", "Encoding / Lexical", "");

	// Bare CR rejected
	EXPECT_ERR("x = 1\ry = 2\n", "Encoding / Lexical", "carriage return");

	// Invalid UTF-8 rejected
	EXPECT_ERR("x = \"\xFF\"\n", "Encoding / Lexical", "UTF-8");
	// UTF-16 surrogate in raw UTF-8 (U+D800 = ED A0 80)
	EXPECT_ERR("x = \"\xED\xA0\x80\"\n", "Encoding / Lexical", "UTF-8");
	// Overlong encoding (0xC0 0xAF)
	EXPECT_ERR("x = \"\xC0\xAF\"\n", "Encoding / Lexical", "UTF-8");

	// Unescaped NUL / control char inside string or comment rejected
	{
		using namespace std::string_literals;
		std::string nulInComment = "x = 1 # bad\0comment\n"s;
		EXPECT_ERR(nulInComment, "Encoding / Lexical", "control character");

		std::string belInStr = "x = \"bad\x07\"\n"s;
		EXPECT_ERR(belInStr, "Encoding / Lexical", "control character");
	}
}

void testLexicalAndSyntaxRules() {
	// Newline & multiline rules
	EXPECT_ERR("a = 1 b = 2\n", "Syntax", "newline");
	EXPECT_ERR("sum = 1\n  + 2\n", "Syntax", "");
	{
		auto doc = parseOk("a = 1\nb = 2\nsum = (1\n # comment\n + 2)\n"
						   "arr = [\n 10,\n 20,\n]\n");
		CHECK(doc.find("sum")->asInt() == 3);
		CHECK(doc.find("arr")->asList().size() == 2);
	}

	// Reserved keywords vs contextual 'jv'
	EXPECT_ERR("true = 1\n", "Syntax", "reserved keyword");
	EXPECT_ERR("false = 1\n", "Syntax", "reserved keyword");
	EXPECT_ERR("t = cfg { true = 1 }\n", "Syntax", "reserved keyword");
	EXPECT_ERR("t = true { a = 1 }\n", "Syntax", "expected");
	EXPECT_ERR("t = (jv { host = \"a\" })\n", "Syntax", "jv");
	EXPECT_ERR("t = [jv { host = \"a\" }]\n", "Syntax", "jv");
	EXPECT_ERR("t = obj { x = jv { host = \"a\" } }\n", "Syntax", "jv");
	{
		auto doc = parseOk("jv = 5\nobj = obj { jv = jv + 1 }\n");
		CHECK(doc.find("jv")->asInt() == 5);
		CHECK(doc.find("obj")->asObject().findField("jv")->asInt() == 6);
	}

	// Numbers & INT64_MIN edge case
	EXPECT_ERR("x = 007\n", "Encoding / Lexical", "leading zero");
	EXPECT_ERR("x = 01.5\n", "Encoding / Lexical", "leading zero");
	EXPECT_ERR("x = .5\n", "Syntax", "");
	EXPECT_ERR("x = 5.\n", "Encoding / Lexical", "decimal point");
	EXPECT_ERR("x = 1_000\n", "Encoding / Lexical", "malformed");
	EXPECT_ERR("x = 0x1F\n", "Encoding / Lexical", "malformed");
	EXPECT_ERR("x = 1e400\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR("x = 1e500\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR("x = 1.8e308\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR(
		"x = 1e99999999999999999999\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR("x = 0.0001e400\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR("x = 9223372036854775808\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR(
		"x = -(9223372036854775808)\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR("x = --9223372036854775808\n", "Encoding / Lexical", "overflow");
	EXPECT_ERR("x = +-9223372036854775808\n", "Encoding / Lexical", "overflow");
	{
		auto doc = parseOk("a = -9223372036854775808\n"
						   "b = - 9223372036854775808\n"
						   "c = 0\n"
						   "d = 1.5e-10\n"
						   "e = 2e4\n"
						   "u1 = 1e-400\n"
						   "u2 = 1e-99999999999999999999\n"
						   "u3 = 0.0e500\n"
						   "u4 = 0e99999999999999999999\n"
						   "sub = 5e-324\n");
		CHECK(
			doc.find("a")->asInt() == std::numeric_limits<std::int64_t>::min());
		CHECK(
			doc.find("b")->asInt() == std::numeric_limits<std::int64_t>::min());
		CHECK(doc.find("c")->asInt() == 0);
		CHECK(doc.find("e")->asFloat() == 20000.0);
		CHECK(doc.find("u1")->isFloat() && doc.find("u1")->asFloat() == 0.0);
		CHECK(doc.find("u2")->isFloat() && doc.find("u2")->asFloat() == 0.0);
		CHECK(doc.find("u3")->isFloat() && doc.find("u3")->asFloat() == 0.0);
		CHECK(doc.find("u4")->isFloat() && doc.find("u4")->asFloat() == 0.0);
		CHECK(doc.find("sub")->isFloat() && doc.find("sub")->asFloat() > 0.0);
	}

	// Strings, escapes, embedded NUL, raw strings
	{
		auto doc =
			parseOk("s = \"a\\nb\\tc\\rd\\\"\\\\\\u0041\\U0001F600\\0end\"\n"
					"r = `\\d{2,4}`\n");
		const std::string &s = doc.find("s")->asString();
		CHECK(s.find('\0') != std::string::npos);
		CHECK(s.starts_with("a\nb\tc\rd\"\\A\xF0\x9F\x98\x80"));
		CHECK(s.ends_with("end"));
		CHECK(doc.find("r")->asString() == "\\d{2,4}");
	}
	EXPECT_ERR("s = \"\\uD800\"\n", "Encoding / Lexical", "unicode scalar");
	EXPECT_ERR("s = \"\\U00110000\"\n", "Encoding / Lexical", "unicode scalar");
	EXPECT_ERR("s = \"\\q\"\n", "Encoding / Lexical", "escape");
	EXPECT_ERR("s = \"multi\nline\"\n", "Syntax", "unterminated");
	EXPECT_ERR("r = `multi\nline`\n", "Syntax", "unterminated");

	// Empty document, objects, postfix whitespace
	EXPECT_ERR("   # only comment\n\n", "Syntax", "at least one declaration");
	EXPECT_ERR("a = 1\na = 2\n", "Declaration / Scope", "duplicate");
	EXPECT_ERR("o = t {}\n", "Syntax", "empty");
	EXPECT_ERR("o = t { a = 1 b = 2 }\n", "Syntax", "newline");
	EXPECT_ERR(
		"o = t {\n a = 1\n a = 2\n}\n", "Declaration / Scope", "duplicate");
	EXPECT_ERR("o = t { x = 1 }\nv = o .x\n", "Syntax", "before '.'");
	EXPECT_ERR("o = t { x = 1 }\nv = o. x\n", "Syntax", "after '.'");
	EXPECT_ERR("l = [1, 2]\nv = l [0]\n", "Syntax", "before '['");
	EXPECT_ERR("v = [1, 2][0]\n", "Syntax", "identifier-rooted");
	EXPECT_ERR("o = t { x = 1 }\nv = (o).x\n", "Syntax", "identifier-rooted");
	EXPECT_ERR("v = t { x = 1 }.x\n", "Syntax", "identifier-rooted");
	{
		auto doc = parseOk("l = [10, 20]\nv = l[ 1 ]\no = t { a = 1 }\n");
		CHECK(doc.find("v")->asInt() == 20);
		CHECK(doc.find("o")->asObject().declaredName() == "o");
	}
}

void testScopingAndCycles() {
	// Forward references, object scope fallback, nested isolation
	{
		auto doc = parseOk(R"(
worker_count = parallel_jobs * 2
parallel_jobs = 8
optimization = 2
version = 1
parent_only = 99

app = executable {
  name = "compiler"
  version = 2
  optimization = optimization
  tag = "{name}-v{version}"
  inner = cfg {
    version = version
    sibling_val = x + 10
    x = 5
  }
}
)");
		CHECK(doc.find("worker_count")->asInt() == 16);
		const auto &appObj = doc.find("app")->asObject();
		CHECK(appObj.findField("optimization")->asInt() == 2);
		CHECK(appObj.findField("tag")->asString() == "compiler-v2");
		const auto &innerObj = appObj.findField("inner")->asObject();
		// Nested object does NOT inherit enclosing
		// parent_only=app.name/version=2; falls back to top-level version=1.
		CHECK(innerObj.findField("version")->asInt() == 1);
		CHECK(innerObj.findField("sibling_val")->asInt() == 15);
	}

	// Self-reference in object without top-level fallback fails
	EXPECT_ERR("o = t { missing_self = missing_self }\n", "Declaration / Scope",
		"undefined identifier");

	// Sibling field order-independence vs sibling cycle
	{
		auto doc = parseOk("o = t {\n a = b + 1\n b = 4\n}\n");
		CHECK(doc.find("o")->asObject().findField("a")->asInt() == 5);
	}
	EXPECT_ERR(
		"o = t {\n a = b\n b = a\n}\n", "Declaration / Scope", "circular");

	// Top-level declaration cycles & declaration-granularity cycles
	EXPECT_ERR("x = x + 1\n", "Declaration / Scope", "circular");
	EXPECT_ERR("a = b\nb = a\n", "Declaration / Scope", "circular");
	EXPECT_ERR("x = obj.a\nobj = t {\n a = 1\n b = x\n}\n",
		"Declaration / Scope", "circular");
	EXPECT_ERR("obj = t {\n inner = u { a = obj.x }\n x = 1\n}\n",
		"Declaration / Scope", "circular");
}

void testArithmeticAndIndexing() {
	{
		auto doc = parseOk(R"(
a = 5--3
b = -+-2
c = 2 + 3 * 4
d = 1 + 2.5
e = 5 / 2
f = 4 / 2
g = 5 // 2
h = -7 // 2
i = -7.0 // 2.0
j = -7 % 3
k = 7 % -3
l = -7.5 % 3.0
s = "hello" + " world"
)");
		CHECK(doc.find("a")->asInt() == 8);
		CHECK(doc.find("b")->asInt() == 2);
		CHECK(doc.find("c")->asInt() == 14);
		CHECK(doc.find("d")->isFloat() && doc.find("d")->asFloat() == 3.5);
		CHECK(doc.find("e")->isFloat() && doc.find("e")->asFloat() == 2.5);
		CHECK(doc.find("f")->isFloat() && doc.find("f")->asFloat() == 2.0);
		CHECK(doc.find("g")->isInt() && doc.find("g")->asInt() == 2);
		CHECK(doc.find("h")->isInt() && doc.find("h")->asInt() == -4);
		CHECK(doc.find("i")->isFloat() && doc.find("i")->asFloat() == -4.0);
		CHECK(doc.find("j")->isInt() && doc.find("j")->asInt() == 2);
		CHECK(doc.find("k")->isInt() && doc.find("k")->asInt() == -2);
		CHECK(doc.find("l")->isFloat() && doc.find("l")->asFloat() == 1.5);
		CHECK(doc.find("s")->asString() == "hello world");
	}

	EXPECT_ERR("x = 1 / 0\n", "Evaluation / Arithmetic", "zero");
	EXPECT_ERR("x = 1 // 0.0\n", "Evaluation / Arithmetic", "zero");
	EXPECT_ERR("x = 1 % 0\n", "Evaluation / Arithmetic", "zero");
	EXPECT_ERR(
		"x = 9223372036854775807 + 1\n", "Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = m + -1\n",
		"Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = m - 1\n",
		"Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = 0 - m\n",
		"Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = 9223372036854775807 - -1\n",
		"Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = -m\n", "Evaluation / Arithmetic",
		"overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = m * -1\n",
		"Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = -1 * m\n",
		"Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = m * 2\n",
		"Evaluation / Arithmetic", "overflow");
	EXPECT_ERR(
		"x = 3037000500 * 3037000500\n", "Evaluation / Arithmetic", "overflow");
	EXPECT_ERR("x = -3037000500 * -3037000500\n", "Evaluation / Arithmetic",
		"overflow");
	EXPECT_ERR("x = -3037000500 * 3037000500\n", "Evaluation / Arithmetic",
		"overflow");
	EXPECT_ERR("m = -9223372036854775808\nx = m // -1\n",
		"Evaluation / Arithmetic", "overflow");
	{
		auto doc = parseOk("minv = -9223372036854775808\n"
						   "maxv = 9223372036854775807\n"
						   "sum_bound = minv + maxv\n"
						   "sub_bound = -1 - minv\n"
						   "mul_pos = 3037000499 * 3037000500\n"
						   "mul_neg = -3037000499 * -3037000499\n"
						   "mul_min1 = minv * 1\n"
						   "mul_min0 = minv * 0\n");
		CHECK(doc.getInt("sum_bound") == -1);
		CHECK(doc.getInt("sub_bound") ==
			std::numeric_limits<std::int64_t>::max());
		CHECK(doc.getInt("mul_pos") == 9223372033963249500LL);
		CHECK(doc.getInt("mul_neg") == 9223372030926249001LL);
		CHECK(
			doc.getInt("mul_min1") == std::numeric_limits<std::int64_t>::min());
		CHECK(doc.getInt("mul_min0") == 0);
	}
	EXPECT_ERR("x = \"a\" + 1\n", "Type", "");
	EXPECT_ERR("x = [1] + [2]\n", "Type", "");
	EXPECT_ERR("l = [1, 2]\nx = l[1.0]\n", "Type", "int64");
	EXPECT_ERR("l = [1, 2]\nx = l[-1]\n", "Evaluation / Arithmetic", "bounds");
	EXPECT_ERR("l = []\nx = l[0]\n", "Evaluation / Arithmetic", "bounds");
	EXPECT_ERR("x = 1e308 * 10.0\n", "Evaluation / Arithmetic", "non-finite");
}

void testInterpolationAndFormatting() {
	{
		auto doc = parseOk(R"(
dir = "build"
name = "app"
full = "{dir + \"/\" + name}"
esc_inner = "{\"a\nb\\c\"}"
wrap = "{{{name}}}"
lit = "\u007Bname\u007D"
neg_zero = "{-0.0}"
f_one = "{1.0}"
f_hund = "{100.0}"
f_small = "{0.0001}"
f_sci_lo = "{0.00001}"
f_sci_hi = "{10000000000000000.0}"
pad_neg = "{-5:04d}"
pad_u = "{42:05u}"
fmt_f = "{1.25:.1f}"
fmt_e = "{1234.0:.2e}"
fmt_g1 = "{100.0:.3g}"
fmt_g2 = "{0.0001:g}"
fmt_g3 = "{0.00001:g}"
fmt_g4 = "{9.999:.3g}"
fmt_g0 = "{0.0:g}"
fmt_s = "{\"hé\":4s}"
)");
		if (doc.declarations.empty())
			return;
		CHECK(doc.find("full")->asString() == "build/app");
		CHECK(doc.find("esc_inner")->asString() == "a\nb\\c");
		CHECK(doc.find("wrap")->asString() == "{app}");
		CHECK(doc.find("lit")->asString() == "{name}");
		CHECK(doc.find("neg_zero")->asString() == "0.0");
		CHECK(doc.find("f_one")->asString() == "1.0");
		CHECK(doc.find("f_hund")->asString() == "100.0");
		CHECK(doc.find("f_small")->asString() == "0.0001");
		CHECK(doc.find("f_sci_lo")->asString() == "1e-05");
		CHECK(doc.find("f_sci_hi")->asString() == "1e+16");
		CHECK(doc.find("pad_neg")->asString() == "-005");
		CHECK(doc.find("pad_u")->asString() == "00042");
		CHECK(doc.find("fmt_f")->asString() == "1.2"); // round-half-to-even!
		CHECK(doc.find("fmt_e")->asString() == "1.23e+03");
		CHECK(doc.find("fmt_g1")->asString() == "100");
		CHECK(doc.find("fmt_g2")->asString() == "0.0001");
		CHECK(doc.find("fmt_g3")->asString() == "1e-05");
		CHECK(doc.find("fmt_g4")->asString() == "10");
		CHECK(doc.find("fmt_g0")->asString() == "0");
		CHECK(doc.find("fmt_s")->asString() == "hé  ");
	}

	EXPECT_ERR("x = \"}\"\n", "Syntax", "unmatched '}'");
	EXPECT_ERR("x = \"{\"\n", "Syntax", "unclosed '{'");
	EXPECT_ERR("x = \"{}\"\n", "Syntax", "empty expression");
	EXPECT_ERR("x = \"{`raw`}\"\n", "Syntax", "raw string");
	EXPECT_ERR("x = \"{1:}\"\n", "Formatting", "");
	EXPECT_ERR("x = \"{1: 4d}\"\n", "Formatting", "");
	EXPECT_ERR("x = \"{1.5:d}\"\n", "Formatting", "");
	EXPECT_ERR("x = \"{-1:u}\"\n", "Formatting", "");
	EXPECT_ERR("x = \"{\\\"a\\\":04s}\"\n", "Formatting", "");
	EXPECT_ERR("x = \"{1:.2d}\"\n", "Formatting", "");
	EXPECT_ERR("l = [1]\nx = \"{l}\"\n", "Formatting", "");
}

void testSection12MultiDocumentAndComposition() {
	ScopedTempDir tmp("sec12");

	writeTextFile(tmp.path / "project.jv", R"(
# Project metadata
project_name    = "ExampleService"
project_version = 1.2

# Host-registered read-only namespace (provided by the consuming app)
env = jv {
  host = "deploy"
}

# Document imports
net = jv {
  source = "config/network.jv"
}

profile_cfg = jv {
  source = "config/{env.profile}.jv"
}

# Forward reference (uses base_workers declared below)
max_workers  = base_workers * 2
base_workers = 4
timeout_ms   = 5000

# Empty list and formatted string interpolation
extra_headers = []
build_label   = "{project_name}-v{project_version:.1f}-w{max_workers:03d}"

# Application-defined object
service = http_server {
  name       = project_name
  label      = build_label
  bind_addr  = "{net.host}:{net.port}"
  tls        = profile_cfg.enable_tls
  headers    = extra_headers
  timeout_ms = timeout_ms
  workers    = max_workers
}
)");

	writeTextFile(tmp.path / "config/network.jv", R"(
defaults = jv {
  source = "defaults.jv"
}

host = defaults.bind_host
port = 8443
svc = library {
  sources = ["net.cpp"]
}
)");

	writeTextFile(tmp.path / "config/defaults.jv", "bind_host = \"0.0.0.0\"\n");
	writeTextFile(tmp.path / "config/prod.jv", "enable_tls = true\n");

	jv::EvalOptions opts;
	opts.sandboxRoot = tmp.path;
	jv::HostNamespace deployNs;
	deployNs.set("profile", jv::Value::makeString("prod"));
	opts.hostNamespaces.emplace("deploy", std::move(deployNs));

	auto docRes = jv::parseFile(tmp.path / "project.jv", opts);
	if (!docRes) {
		fail(
			"Section 12 example failed:\n" + docRes.error().format(), __LINE__);
		return;
	}
	const auto &doc = *docRes;
	CHECK(doc.find("build_label")->asString() == "ExampleService-v1.2-w008");
	const auto &svc = doc.find("service")->asObject();
	CHECK(svc.type() == "http_server");
	CHECK(svc.declaredName() == "service");
	CHECK(svc.findField("bind_addr")->asString() == "0.0.0.0:8443");
	CHECK(svc.findField("tls")->asBool() == true);
	CHECK(svc.findField("timeout_ms")->asInt() == 5000);
	CHECK(svc.findField("workers")->asInt() == 8);

	// Check imported object metadata & sourceDir
	auto docNet =
		jv::parseString("net = jv {\n source = \"config/network.jv\"\n}\n"
						"ref = net.svc\n",
			"inline.jv", opts);
	// inline.jv runs in CWD unless we write a root file in tmp.path:
	writeTextFile(tmp.path / "consumer.jv",
		"net = jv {\n source = \"config/network.jv\"\n}\n"
		"ref1 = net.svc\n"
		"ref2 = net.svc\n");
	auto consRes = jv::parseFile(tmp.path / "consumer.jv", opts);
	CHECK(consRes.has_value());
	const auto &ref1 = consRes->find("ref1")->asObject();
	const auto &ref2 = consRes->find("ref2")->asObject();
	CHECK(ref1.id() == ref2.id());
	CHECK(ref1.declaredName() == "svc");
	CHECK(ref1.sourceDir().has_value());
	CHECK(ref1.sourceDir()->filename() == "config");
	(void)docNet;
}

void testJvCompositionErrorsLimitsAndDiagnostics() {
	ScopedTempDir tmp("errors");

	// jv block rules
	EXPECT_ERR("a = jv {}\n", "Composition (jv)", "one field");
	EXPECT_ERR("a = jv {\n source = \"x\"\n host = \"y\"\n}\n",
		"Composition (jv)", "one field");
	EXPECT_ERR(
		"a = jv {\n other = \"x\"\n}\n", "Composition (jv)", "invalid field");
	EXPECT_ERR("a = jv {\n source = \"\"\n}\n", "Composition (jv)", "empty");
	EXPECT_ERR("a = jv {\n source = 123\n}\n", "Type", "String");
	EXPECT_ERR("a = jv {\n source = \"{a.x}.jv\"\n}\n", "Declaration / Scope",
		"circular");
	EXPECT_ERR("a = jv {\n host = \"missing\"\n}\n", "Composition (jv)",
		"unregistered");

	// Host namespace reserved keyword & object field validation
	{
		for (const char *badIdent : {"true", "false"}) {
			jv::EvalOptions opts;
			opts.hostNamespaces["env"].set(badIdent, jv::Value::makeInt(1));
			expectErr("ns = jv { host = \"env\" }\nx = 1\n", "Composition (jv)",
				"invalid member identifier", __LINE__, opts);
		}
		for (const char *badType : {"jv", "true", "false"}) {
			auto objData = std::make_shared<jv::ObjectData>();
			objData->type = badType;
			objData->fields.push_back(jv::Field{"ok", jv::Value::makeInt(1)});
			jv::EvalOptions opts;
			opts.hostNamespaces["env"].set(
				"obj", jv::Value::makeObject(jv::Object{objData}));
			expectErr("ns = jv { host = \"env\" }\nx = 1\n", "Composition (jv)",
				"invalid object", __LINE__, opts);
		}
		for (const char *badField : {"true", "false"}) {
			auto objData = std::make_shared<jv::ObjectData>();
			objData->type = "cfg";
			objData->fields.push_back(
				jv::Field{badField, jv::Value::makeInt(1)});
			jv::EvalOptions opts;
			opts.hostNamespaces["env"].set(
				"obj", jv::Value::makeObject(jv::Object{objData}));
			expectErr("ns = jv { host = \"env\" }\nx = 1\n", "Composition (jv)",
				"invalid field identifier", __LINE__, opts);
		}
		{
			auto objData = std::make_shared<jv::ObjectData>();
			objData->type = "cfg";
			objData->fields.push_back(jv::Field{"jv", jv::Value::makeInt(42)});
			jv::EvalOptions opts;
			opts.hostNamespaces["env"]
				.set("jv", jv::Value::makeInt(7))
				.set("obj", jv::Value::makeObject(jv::Object{objData}));
			auto doc = parseOk(
				"ns = jv { host = \"env\" }\na = ns.jv\nb = ns.obj.jv\n", opts);
			CHECK(doc.getInt("a") == 7);
			CHECK(doc.getInt("b") == 42);
		}
	}

	// Non-copyable namespace rules
	{
		jv::EvalOptions opts;
		jv::HostNamespace h;
		h.set("x", jv::Value::makeInt(1));
		opts.hostNamespaces.emplace("env", std::move(h));

		expectErr("ns = jv { host = \"env\" }\ncopy = ns\n", "Composition (jv)",
			"first-class", __LINE__, opts);
		expectErr("ns = jv { host = \"env\" }\nl = [ns]\n", "Composition (jv)",
			"first-class", __LINE__, opts);
		expectErr("ns = jv { host = \"env\" }\no = t { n = ns }\n",
			"Composition (jv)", "first-class", __LINE__, opts);
		expectErr("ns = jv { host = \"env\" }\ns = \"{ns}\"\n",
			"Composition (jv)", "first-class", __LINE__, opts);
		expectErr("ns = jv { host = \"env\" }\nv = ns[0]\n", "Type",
			"namespace", __LINE__, opts);
	}

	// Circular import & sandbox traversal
	writeTextFile(
		tmp.path / "a.jv", "b = jv {\n source = \"b.jv\"\n}\nx = b.y\n");
	writeTextFile(
		tmp.path / "b.jv", "a = jv {\n source = \"a.jv\"\n}\ny = 1\n");
	{
		auto res = jv::parseFile(tmp.path / "a.jv");
		CHECK(!res.has_value());
		CHECK(res.error().format().find("circular document import") !=
			std::string::npos);
	}

	writeTextFile(tmp.path / "sub/esc.jv",
		"bad = jv {\n source = \"../../etc/passwd\"\n}\n");
	{
		jv::EvalOptions opts;
		opts.sandboxRoot = tmp.path / "sub";
		auto res = jv::parseFile(tmp.path / "sub/esc.jv", opts);
		CHECK(!res.has_value());
		CHECK(res.error().format().find("sandbox") != std::string::npos);
	}

	// Eager evaluation of unreferenced declarations
	EXPECT_ERR("ok = 1\nunused = 1 / 0\n", "Evaluation / Arithmetic", "zero");

	// Diagnostic cap (default 5 + "Further errors suppressed." only when
	// exceeded)
	{
		auto exact5 =
			jv::parseString("a = u1\nb = u2\nc = u3\nd = u4\ne = u5\n");
		CHECK(!exact5.has_value());
		CHECK(exact5.error().diagnostics.size() == 5);
		CHECK(!exact5.error().truncated);
		CHECK(exact5.error().format().find("Further errors suppressed.") ==
			std::string::npos);

		auto res =
			jv::parseString("a = u1\nb = u2\nc = u3\nd = u4\ne = u5\nf = u6\n");
		CHECK(!res.has_value());
		CHECK(res.error().diagnostics.size() == 5);
		CHECK(res.error().truncated);
		CHECK(res.error().format().find("Further errors suppressed.") !=
			std::string::npos);
	}

	// String budget / Billion laughs & padding DoS
	EXPECT_ERR("s = \"{1:999999999d}\"\n", "Limit", "budget");
	EXPECT_ERR("s = \"{1:10000000d}{1:10000000d}\"\n", "Limit", "budget");
	{
		jv::EvalOptions opts;
		opts.limits.maxStringMemoryBytes = 100;
		expectErr(
			"s = \"{1:80d}{1:80d}\"\n", "Limit", "budget", __LINE__, opts);
		expectErr(
			"s = \"aaaaaaaaaa{1:95d}\"\n", "Limit", "budget", __LINE__, opts);
		auto doc = parseOk("s = \"{1:40d}{1:40d}\"\n", opts);
		CHECK(doc.getString("s")->size() == 80);
	}
	{
		jv::EvalOptions opts;
		opts.limits.maxStringMemoryBytes = 1024;
		expectErr("a = \"0123456789abcdef0123456789abcdef\"\n"
				  "b = a + a\nc = b + b\nd = c + c\ne = d + d\nf = e + e\ng = "
				  "f + f\n",
			"Limit", "budget", __LINE__, opts);
	}
	{
		jv::EvalOptions opts;
		opts.limits.maxNestingDepth = 3;
		expectErr("x = ((((1))))\n", "Limit", "nesting depth", __LINE__, opts);
	}
}

void testObjectRegistrationAndSchemaDiagnostics() {
	// Default unregistered parser remains permissive per JV v1.2.0.
	{
		auto doc = parseOk("w = widget {\n a = 1\n}\n");
		CHECK(doc.objects("widget").size() == 1);
	}

	jv::Parser parser;
	parser.registerObject("executable")
		.require("sources", jv::Value::Kind::List)
		.optional("name", jv::Value::Kind::String)
		.optional("flags", jv::Value::Kind::List)
		.optional("defines", jv::Value::Kind::Object);
	parser.registerObject(jv::ObjectSchema{.type = "library"}
			.require("sources", jv::Value::Kind::List)
			.optional("linkage", jv::Value::Kind::String)
			.optional("deps", jv::Value::Kind::List));
	parser.registerObject("defs").allowUnknown(true);

	// Valid document with registered schemas passes.
	{
		auto res = parser.parseString("base = library {\n"
									  "  sources = [\"base.cpp\"]\n"
									  "  linkage = \"static\"\n"
									  "}\n"
									  "app = executable {\n"
									  "  sources = [\"main.cpp\"]\n"
									  "  defines = defs {\n"
									  "    NDEBUG = true\n"
									  "    VER = 2\n"
									  "  }\n"
									  "}\n",
			"build.jv");
		CHECK(res.has_value());
		if (res) {
			CHECK(res->objects("executable").size() == 1);
			CHECK(res->objects("library").size() == 1);
		}
	}

	auto expectParserErr = [&](const jv::Parser &p, std::string_view src,
							   std::string_view substr, std::size_t line,
							   int testLine) {
		auto res = p.parseString(src, "schema.jv");
		if (res.has_value()) {
			fail("Expected schema error containing '" + std::string(substr) +
					"'",
				testLine);
			return;
		}
		CHECK(!res.error().diagnostics.empty());
		if (!res.error().diagnostics.empty()) {
			const auto &diag = res.error().diagnostics.front();
			CHECK(diag.category == "Schema");
			if (line != 0)
				CHECK(diag.location.line == line);
		}
		CHECK(res.error().format().find(substr) != std::string::npos);
	};

	// Auto policy rejects unknown object types once schemas are registered.
	expectParserErr(parser, "a = executble {\n  sources = [\"a.cpp\"]\n}\n",
		"unknown object type 'executble'", 1, __LINE__);

	// Missing required field, unknown field, and field kind mismatch.
	expectParserErr(parser, "a = executable {\n  flags = [\"-O2\"]\n}\n",
		"missing required field 'sources'", 1, __LINE__);
	expectParserErr(parser,
		"a = executable {\n  sources = [\"a.cpp\"]\n  bogus = 1\n}\n",
		"unknown field 'bogus'", 3, __LINE__);
	expectParserErr(parser, "a = executable {\n  sources = \"main.cpp\"\n}\n",
		"expected List, got String", 2, __LINE__);

	// Nested objects in lists are validated too.
	expectParserErr(parser,
		"items = [\n  executable {\n    flags = []\n  }\n]\n",
		"missing required field 'sources'", 2, __LINE__);

	// UnknownObjectPolicy::Allow keeps unregistered types valid while enforcing
	// registered ones.
	{
		jv::Parser permissive = parser;
		permissive.unknownObjectPolicy(jv::UnknownObjectPolicy::Allow);
		auto ok = permissive.parseString("c = custom {\n  x = 1\n}\n");
		CHECK(ok.has_value());
		expectParserErr(permissive, "a = executable {\n  flags = []\n}\n",
			"missing required field 'sources'", 1, __LINE__);
	}

	// UnknownObjectPolicy::Reject rejects all objects when no schemas exist.
	{
		jv::Parser rejectAll;
		rejectAll.unknownObjectPolicy(jv::UnknownObjectPolicy::Reject);
		expectParserErr(rejectAll, "x = thing {\n  a = 1\n}\n",
			"unknown object type 'thing'", 1, __LINE__);
	}

	// Imported documents inherit schema enforcement with accurate source paths.
	{
		ScopedTempDir tmp("schema_import");
		writeTextFile(tmp.path / "sub.jv",
			"bad = library {\n  linkage = \"static\"\n}\n");
		writeTextFile(tmp.path / "root.jv",
			"sub = jv {\n  source = \"sub.jv\"\n}\n"
			"x = 1\n");
		auto res = parser.parseFile(tmp.path / "root.jv");
		CHECK(!res.has_value());
		if (!res) {
			CHECK(res.error().format().find(
					  "missing required field 'sources'") != std::string::npos);
			CHECK(res.error().diagnostics.front().location.document.find(
					  "sub.jv") != std::string::npos);
		}
	}

	// Invalid host schema definitions fail cleanly.
	{
		jv::Parser badSchema;
		badSchema.registerObject("jv");
		expectParserErr(
			badSchema, "x = 1\n", "invalid object schema", 1, __LINE__);
	}
	{
		jv::Parser badField;
		badField.registerObject("widget").require("bad field");
		expectParserErr(
			badField, "x = 1\n", "invalid field identifier", 1, __LINE__);
	}
}

void testQueryApisAndTypedGetters() {
	ScopedTempDir tmp("query_api");
	writeTextFile(tmp.path / "shared.jv",
		"shared_lib = library {\n  sources = [\"shared.c\"]\n}\n");
	writeTextFile(tmp.path / "a.jv",
		"s = jv {\n  source = \"shared.jv\"\n}\n"
		"sub_exe = executable {\n  sources = [\"sub.cpp\"]\n}\n"
		"lib_a = s.shared_lib\n");
	writeTextFile(tmp.path / "b.jv",
		"s = jv {\n  source = \"shared.jv\"\n}\n"
		"lib_b = s.shared_lib\n");
	writeTextFile(tmp.path / "main.jv",
		"env = jv {\n  host = \"cfg\"\n}\n"
		"a = jv {\n  source = \"a.jv\"\n}\n"
		"b = jv {\n  source = \"b.jv\"\n}\n"
		"count = 7\n"
		"ratio = 2.5\n"
		"flag = true\n"
		"title = \"demo\"\n"
		"tags = [\"alpha\", \"beta\"]\n"
		"mixed = [\"alpha\", 1]\n"
		"core = library {\n  sources = [\"core.c\"]\n}\n"
		"app = executable {\n"
		"  sources = [\"main.cpp\"]\n"
		"  port = 8080\n"
		"  scale = 1.5\n"
		"  enabled = true\n"
		"  mode = env.mode\n"
		"  meta = defs {\n    V = 3\n  }\n"
		"}\n"
		"app_alias = app\n"
		"helpers = [\n"
		"  executable {\n    sources = [\"helper.cpp\"]\n  }\n"
		"]\n");

	jv::Parser parser;
	parser.sandboxRoot(tmp.path).addHostNamespace("cfg").set(
		"mode", jv::Value::makeString("fast"));

	auto docRes = parser.parseFile(tmp.path / "main.jv");
	CHECK(docRes.has_value());
	if (!docRes)
		return;
	const auto &doc = *docRes;

	// Typed Document getters + non-throwing fallbacks.
	CHECK(doc.contains("title"));
	CHECK(!doc.contains("missing"));
	CHECK(doc.getInt("count") == 7);
	CHECK(!doc.getInt("title").has_value());
	CHECK(doc.intOr("title", 99) == 99);
	CHECK(doc.getFloat("ratio") == 2.5);
	CHECK(doc.getNumber("count") == 7.0);
	CHECK(doc.getNumber("ratio") == 2.5);
	CHECK(doc.getBool("flag") == true);
	CHECK(doc.boolOr("count", false) == false);
	CHECK(doc.getString("title") == "demo");
	CHECK(doc.stringOr("count", "fallback") == "fallback");
	CHECK(doc.getList("tags") != nullptr);
	CHECK(doc.getStringList("tags") ==
		(std::vector<std::string>{"alpha", "beta"}));
	CHECK(!doc.getStringList("mixed").has_value());
	CHECK(!doc.getStringList("title").has_value());

	// Object lookup and typed field getters.
	const jv::Object *app = doc.findObject("app", "executable");
	CHECK(app != nullptr);
	CHECK(doc.findObject("app", "library") == nullptr);
	CHECK(doc.findObject("title") == nullptr);
	if (app) {
		CHECK(app->is("executable"));
		CHECK(app->contains("port"));
		CHECK(!app->contains("missing"));
		CHECK(app->getInt("port") == 8080);
		CHECK(app->getNumber("port") == 8080.0);
		CHECK(app->getFloat("scale") == 1.5);
		CHECK(app->getBool("enabled") == true);
		CHECK(app->getString("mode") == "fast");
		CHECK(app->stringOr("port", "nope") == "nope");
		CHECK(app->getStringList("sources") ==
			(std::vector<std::string>{"main.cpp"}));
		CHECK(app->getObject("meta", "defs") != nullptr);
		CHECK(app->getObject("meta", "other") == nullptr);
	}

	// Value try* / *Or directly.
	const jv::Value *countVal = doc.find("count");
	CHECK(countVal != nullptr);
	if (countVal) {
		CHECK(countVal->tryInt() == 7);
		CHECK(!countVal->tryString().has_value());
		CHECK(countVal->tryList() == nullptr);
		CHECK(countVal->tryObject() == nullptr);
		CHECK(countVal->stringOr("x") == "x");
	}

	// Imported document inspection.
	const jv::Document *aDoc = doc.imported("a");
	CHECK(aDoc != nullptr);
	CHECK(doc.imported("env") == nullptr); // host namespaces are not file docs
	if (aDoc)
		CHECK(aDoc->objects("executable").size() == 1);

	// Object filtering across scopes with Object::id() deduplication.
	CHECK(doc.objects().size() == 2); // core, app (app_alias deduplicated)
	CHECK(doc.objects("executable").size() == 1);
	CHECK(
		doc.objects("executable", jv::ObjectScope::TopLevelAndImports).size() ==
		2); // app, sub_exe
	CHECK(doc.objects("executable", jv::ObjectScope::Recursive).size() ==
		2); // app, helper
	CHECK(doc.objects("executable", jv::ObjectScope::All).size() ==
		3); // app, helper, sub_exe
	CHECK(doc.objects("library", jv::ObjectScope::All).size() ==
		2); // core, shared_lib (diamond import deduplicated)
	CHECK(doc.objects("defs", jv::ObjectScope::Recursive).size() == 1);
	CHECK(doc.objects(jv::ObjectScope::All).size() ==
		6); // core, app, meta, helper, shared_lib, sub_exe
}

void testSelectHappyPaths() {
	// Switch & conditional forms, multi-value patterns (including multiline),
	// nested select, object sibling scope, top-level Object declaredName.
	{
		auto doc = parseOk(R"(
env = "staging"
cpu = 6
default_host = "0.0.0.0"

port = select(
  env
) {
  when "prod",
       "staging" => 443
  when "dev" => 8080
  else => 3000
}

workers = select {
  when cpu > 8 => 16
  when cpu > 2 => select(env) {
    when "prod" => cpu * 4
    else => cpu * 2
  }
  else => 2
}

flag_num = select(cpu > 4) {
  when true => 1
  else => 0
}

num_match = select(2) {
  when 2.0 => "exact"
  else => "miss"
}

server = http_server {
  env = "dev"
  host = default_host
  port = select(env) {
    when "dev" => 8081
    else => 443
  }
  label = select {
    when port == 8081 => "{host}:dev"
    else => "{host}:prod" }
}

svc = select {
  when env == "staging" => http_server {
    port = 8443
  }
  else => http_server {
    port = 80
  }
}
)");
		CHECK(doc.getInt("port") == 443);
		CHECK(doc.getInt("workers") == 12);
		CHECK(doc.getInt("flag_num") == 1);
		CHECK(doc.getString("num_match") == "exact");

		const auto *srv = doc.findObject("server", "http_server");
		CHECK(srv != nullptr);
		if (srv) {
			CHECK(srv->getInt("port") == 8081);
			CHECK(srv->getString("label") == "0.0.0.0:dev");
		}
		const auto *svc = doc.findObject("svc", "http_server");
		CHECK(svc != nullptr);
		if (svc) {
			CHECK(svc->declaredName() == "svc");
			CHECK(svc->getInt("port") == 8443);
		}
	}

	// select inside jv { source = ... } short-circuits the unused path.
	{
		ScopedTempDir tmp("select_import");
		writeTextFile(tmp.path / "prod.jv", "port = 443\n");
		writeTextFile(tmp.path / "main.jv",
			"mode = \"prod\"\n"
			"cfg = jv {\n"
			"  source = select(mode) {\n"
			"    when \"prod\" => \"prod.jv\"\n"
			"    else => \"does_not_exist.jv\"\n"
			"  }\n"
			"}\n"
			"p = cfg.port\n");
		jv::Parser p;
		p.sandboxRoot(tmp.path);
		auto res = p.parseFile(tmp.path / "main.jv");
		CHECK(res.has_value());
		if (res)
			CHECK(res->getInt("p") == 443);
	}
}

void testSelectNumericUnification() {
	auto doc = parseOk(R"(
a = select {
  when true => 2
  else => 3.5
}
b = select {
  when false => 3.5
  else => 2
}
c = select {
  when true => select {
    when true => 2
    else => 3
  }
  else => 1.5
}
d = select {
  when true => select {
    when true => 2
    else => 3.5
  }
  else => 1
}
e = select {
  when false => select {
    when true => 2
    else => 3.5
  }
  else => 1
}
obj = select {
  when true => cfg {
    port = 80
  }
  else => cfg {
    port = 80.0
  }
}
obj_port = obj.port
)");
	CHECK(doc.find("a")->isFloat() && doc.find("a")->asFloat() == 2.0);
	CHECK(doc.find("b")->isFloat() && doc.find("b")->asFloat() == 2.0);
	CHECK(doc.find("c")->isFloat() && doc.find("c")->asFloat() == 2.0);
	CHECK(doc.find("d")->isFloat() && doc.find("d")->asFloat() == 2.0);
	CHECK(doc.find("e")->isFloat() && doc.find("e")->asFloat() == 1.0);
	CHECK(doc.find("obj_port")->isInt() && doc.find("obj_port")->asInt() == 80);

	// Unknown branch types are rejected statically in Strict and deferred to
	// runtime in Permissive (default).
	{
		const char *unknownMixedSrc =
			"items = [2]\nf = select {\n  when true => items[0]\n  else => "
			"3.5\n}\n";
		EXPECT_STRICT_ERR(unknownMixedSrc, "Type", "Unknown");

		auto permDoc = parseOk(unknownMixedSrc);
		CHECK(permDoc.find("f")->isFloat() &&
			permDoc.find("f")->asFloat() == 2.0);
		CHECK(permDoc.warnings.size() == 1);
		CHECK(permDoc.warnings.front().severity ==
			jv::DiagnosticSeverity::Warning);
		CHECK(permDoc.warnings.front().category == "Type");
	}
	{
		const char *unknownMismatchSrc =
			"items = [2.5]\nx = select {\n  when true => items[0]\n  else "
			"=> 2\n}\n";
		EXPECT_STRICT_ERR(unknownMismatchSrc, "Type", "Unknown");

		auto res = jv::parseString(unknownMismatchSrc, "<test>");
		CHECK(!res.has_value());
		if (!res) {
			CHECK(res.error().diagnostics.size() == 1);
			CHECK(res.error().diagnostics.front().category == "Type");
			CHECK(res.error().format().find("expected int64") !=
				std::string::npos);
			CHECK(res.error().warnings.size() == 1);
			CHECK(res.error().warnings.front().category == "Type");
		}
	}
}

void testComparisonsAndLogicalOperators() {
	auto doc = parseOk(R"(
big_eq = 9007199254740993 == 9007199254740992.0
big_gt = 9007199254740993 > 9007199254740992.0
neg_zero_eq = -0.0 == 0
neg_zero_ne = -0.0 != 0
neg_zero_lt = -0.0 < 0
max_lt = 9223372036854775807 < 9223372036854775808.0
min_eq = -9223372036854775808 == -9223372036854775808.0
min_gt = -9223372036854775808 > -1e20
frac_pos = 0 > -0.5
frac_neg = -1 < -0.5
subnormal = 0 > -5e-324
str_eq = "abc" == "abc"
str_ne = "abc" != "def"
bool_eq = true == true
bool_ne = true != false
prec1 = !false && true
prec2 = !true || false
prec3 = !!true
prec4 = 1 + 2 == 3 && 4 * 2 > 7 || false
prec5 = true || false && false
ml = (
  1 <= 2 &&
  2 < 3 ||
  false
)
interp_cmp = "{1 + 1 == 2 && !false}"
)");
	CHECK(doc.getBool("big_eq") == false);
	CHECK(doc.getBool("big_gt") == true);
	CHECK(doc.getBool("neg_zero_eq") == true);
	CHECK(doc.getBool("neg_zero_ne") == false);
	CHECK(doc.getBool("neg_zero_lt") == false);
	CHECK(doc.getBool("max_lt") == true);
	CHECK(doc.getBool("min_eq") == true);
	CHECK(doc.getBool("min_gt") == true);
	CHECK(doc.getBool("frac_pos") == true);
	CHECK(doc.getBool("frac_neg") == true);
	CHECK(doc.getBool("subnormal") == true);
	CHECK(doc.getBool("str_eq") == true);
	CHECK(doc.getBool("str_ne") == true);
	CHECK(doc.getBool("bool_eq") == true);
	CHECK(doc.getBool("bool_ne") == true);
	CHECK(doc.getBool("prec1") == true);
	CHECK(doc.getBool("prec2") == false);
	CHECK(doc.getBool("prec3") == true);
	CHECK(doc.getBool("prec4") == true);
	CHECK(doc.getBool("prec5") == true);
	CHECK(doc.getBool("ml") == true);
	CHECK(doc.getString("interp_cmp") == "true");

	// Strict type enforcement on ordering, equality, and logical operators.
	EXPECT_ERR_AT("x = \"a\" < \"b\"\n", "Type", "Number", 1);
	EXPECT_ERR_AT("x = true < false\n", "Type", "Number", 1);
	EXPECT_ERR_AT("x = 1 == \"1\"\n", "Type", "compare", 1);
	EXPECT_ERR_AT("x = 1 != true\n", "Type", "compare", 1);
	EXPECT_ERR_AT("x = \"true\" == true\n", "Type", "compare", 1);
	EXPECT_ERR_AT("x = [1] == [1]\n", "Type", "equality", 1);
	EXPECT_ERR_AT("a = t { x = 1 }\nb = t { x = 1 }\nc = a == b\n", "Type",
		"equality", 3);
	EXPECT_ERR_AT("x = !1\n", "Type", "Boolean", 1);
	EXPECT_ERR_AT("x = 1 && true\n", "Type", "Boolean", 1);
	EXPECT_ERR_AT("x = false || 0\n", "Type", "Boolean", 1);
	EXPECT_ERR("x = a & b\n", "Encoding / Lexical", "'&&'");
	EXPECT_ERR("x = a | b\n", "Encoding / Lexical", "'||'");
	EXPECT_ERR("x = !-9223372036854775808\n", "Encoding / Lexical", "overflow");
}

void testSelectShortCircuitAndStaticErrors() {
	// Short-circuit guards pass without triggering runtime errors.
	{
		auto doc = parseOk(R"(
w = 0
t = 10
ratio = select {
  when w > 0 => t / w
  else => 0
}
has = false
items = []
first_ok = select {
  when has => items[0] == "ok"
  else => false
}
n = -1
fmt_u = select {
  when n >= 0 => "{n:u}"
  else => "neg"
}
sc_and = false && (1 / 0 == 0)
sc_or = true || (1 / 0 == 0)
obj_guard = select {
  when false => cfg {
    bad = 1 // 0
  }
  else => cfg {
    bad = 1
  }
}
base_cfg = defs {
  host = "localhost"
}
opt_host = select {
  when true => base_cfg.host
  else => "127.0.0.1"
}
)");
		CHECK(doc.find("ratio")->isFloat() &&
			doc.find("ratio")->asFloat() == 0.0);
		CHECK(doc.getBool("first_ok") == false);
		CHECK(doc.getString("fmt_u") == "neg");
		CHECK(doc.getBool("sc_and") == false);
		CHECK(doc.getBool("sc_or") == true);
		CHECK(doc.find("obj_guard")->asObject().getInt("bad") == 1);
		CHECK(doc.getString("opt_host") == "localhost");
	}

	// Untaken Unknown branches (list index and missing object field) fail in
	// Strict and warn + short-circuit in Permissive (default).
	{
		const char *untakenUnknownSrc =
			"has = false\n"
			"items = []\n"
			"first = select {\n  when has => items[0]\n  else => \"none\"\n}\n"
			"base_cfg = defs {\n  host = \"localhost\"\n}\n"
			"opt_port = select {\n  when false => base_cfg.port\n  else => "
			"8080\n}\n";
		EXPECT_STRICT_ERR_AT(untakenUnknownSrc, "Type", "Unknown", 4);

		auto doc = parseOk(untakenUnknownSrc);
		CHECK(doc.getString("first") == "none");
		CHECK(doc.getInt("opt_port") == 8080);
		CHECK(doc.warnings.size() == 2);
		CHECK(doc.warnings[0].category == "Type");
		CHECK(doc.warnings[1].category == "Type");
	}

	// Static errors caught even inside untaken branches / right-hand operands.
	EXPECT_ERR_AT("x = select {\n  when true => 1\n  else => missing_var\n}\n",
		"Declaration / Scope", "undefined identifier 'missing_var'", 3);
	EXPECT_ERR_AT("x = select {\n  when true => 1\n  else => x\n}\n",
		"Declaration / Scope", "circular dependency", 1);
	EXPECT_ERR_AT("a = select {\n  when false => b\n  else => 1\n}\n"
				  "b = select {\n  when false => a\n  else => 2\n}\n",
		"Declaration / Scope", "circular dependency", 1);
	EXPECT_ERR_AT("x = select {\n  when false => o.a\n  else => 1\n}\n"
				  "o = t {\n  a = x\n}\n",
		"Declaration / Scope", "circular dependency", 1);
	EXPECT_ERR_AT("x = select {\n  when false => ns.v\n  else => \"a\"\n}\n"
				  "ns = jv {\n  source = \"{x}.jv\"\n}\n",
		"Declaration / Scope", "circular dependency", 1);
	EXPECT_ERR_AT("x = select {\n  when true => \"8080\"\n  else => 443\n}\n",
		"Type", "mismatch", 3);
	EXPECT_STRICT_ERR_AT(
		"x = select {\n  when true => s3 { a = 1 }\n  else => fs { a "
		"= 1 }\n}\n",
		"Type", "Object<s3> vs Object<fs>", 3);
	EXPECT_ERR_AT(
		"x = select {\n  when false => \"{1.5:d}\"\n  else => \"ok\"\n}\n",
		"Formatting", "requires int64", 2);
	EXPECT_ERR_AT(
		"l = [1]\nx = select {\n  when false => \"{l}\"\n  else => \"ok\"\n}\n",
		"Formatting", "List", 3);
	EXPECT_ERR_AT("x = select(1) {\n  when 1 => \"a\"\n  when \"2\" => \"b\"\n"
				  "  else => \"c\"\n}\n",
		"Type", "does not match target type", 3);
	EXPECT_ERR_AT(
		"x = select {\n  when true => 1\n  when 42 => 2\n  else => 3\n}\n",
		"Type", "Boolean", 3);
	EXPECT_ERR_AT("x = false && (1 + \"x\" == 2)\n", "Type", "operator", 1);
	EXPECT_ERR_AT("x = select([1]) {\n  when 1 => 1\n  else => 2\n}\n", "Type",
		"target", 1);
	EXPECT_ERR_AT("x = select(1) {\n  when [1] => 1\n  else => 2\n}\n", "Type",
		"pattern", 2);

	{
		jv::EvalOptions opts;
		opts.hostNamespaces["env"].set("a", jv::Value::makeInt(1));
		expectErr("ns = jv { host = \"env\" }\n"
				  "x = select {\n  when true => 1\n  else => ns\n}\n",
			"Composition (jv)", "first-class", __LINE__, opts, 4);
		expectErr("ns = jv { host = \"env\" }\n"
				  "x = select {\n  when false => ns.missing\n  else => 1\n}\n",
			"Composition (jv)", "undefined member", __LINE__, opts, 3);
	}
}

void testSelectSyntaxKeywordsSchemasAndLimits() {
	// Contextual keywords 'select', 'when', and 'else' remain valid
	// identifiers in variable, field, and (for when/else) object-type
	// positions.
	{
		auto doc = parseOk(R"(
select = 10
when = true
else = 20

r1 = select(select) {
  when 10 => else
  else => select
}

r2 = select {
  when when => else
  else => 0
}

o1 = when {
  select = 1
  when = 2
  else = 3
}

o2 = else {
  a = 4
}

s = "{select}"
)");
		CHECK(doc.getInt("r1") == 20);
		CHECK(doc.getInt("r2") == 20);
		CHECK(doc.getObject("o1", "when")->getInt("select") == 1);
		CHECK(doc.getObject("o1", "when")->getInt("when") == 2);
		CHECK(doc.getObject("o1", "when")->getInt("else") == 3);
		CHECK(doc.getObject("o2", "else")->getInt("a") == 4);
		CHECK(doc.getString("s") == "10");
	}

	// Syntax errors
	EXPECT_ERR("o = select { a = 1 }\n", "Syntax", "'when'");
	EXPECT_STRICT_ERR("x = select {\n  when true => 1\n}\n", "Syntax", "else");
	EXPECT_ERR("x = select {\n  else => 1\n}\n", "Syntax", "when");
	EXPECT_ERR("x = select {}\n", "Syntax", "when");
	EXPECT_ERR(
		"x = select {\n  when true => 1\n  else => 2\n  when false => 3\n}\n",
		"Syntax", "final arm");
	EXPECT_ERR("x = select {\n  when true => 1\n  else => 2\n  else => 3\n}\n",
		"Syntax", "final arm");
	EXPECT_ERR(
		"x = select { when true => 1 else => 2 }\n", "Syntax", "newline");
	EXPECT_ERR("x = select {\n  when true, false => 1\n  else => 2\n}\n",
		"Syntax", "switch-form");
	EXPECT_ERR("x = select(1) {\n  when 1, => 2\n  else => 3\n}\n", "Syntax",
		"expression");
	EXPECT_ERR("x = select {\n  when true =>\n  1\n  else => 2\n}\n", "Syntax",
		"expression");
	EXPECT_ERR("x = select {\n  when true\n  => 1\n  else => 2\n}\n", "Syntax",
		"'=>'");
	EXPECT_ERR("x = select {\n  when(true) => 1\n  else => 2\n}\n", "Syntax",
		"whitespace");
	EXPECT_ERR_AT("x = 0\ny = 0 <= x < 10\n", "Syntax", "chained", 2);
	EXPECT_ERR_AT("x = 1 == 1 == true\n", "Syntax", "chained", 1);
	EXPECT_ERR("x = (1 < 2\n < 3)\n", "Syntax", "chained");
	EXPECT_ERR(
		"o = t { a = 1 }\nx = select {\n  when true => o\n  else => o\n}.a\n",
		"Syntax", "identifier-rooted");
	EXPECT_ERR("x = select {\n  when true => [1]\n  else => [2]\n}[0]\n",
		"Syntax", "identifier-rooted");
	EXPECT_ERR("x = \"{select { when true => 1 else => 2 }}\"\n", "Syntax",
		"interpolation");
	EXPECT_ERR(
		"x = \"{select {\n  when true => 1\n  else => 2\n}}\"\n", "Syntax", "");

	// Schema & host object type rejection for 'select' (in both Strict and
	// Permissive modes)
	for (auto mode : {jv::PolicyMode::Strict, jv::PolicyMode::Permissive}) {
		jv::Parser p;
		p.withPolicy(mode).registerObject("select");
		expectErr("x = 1\n", "Schema", "invalid object schema", __LINE__,
			p.options());
	}
	{
		auto objData = std::make_shared<jv::ObjectData>();
		objData->type = "select";
		objData->fields.push_back(jv::Field{"a", jv::Value::makeInt(1)});
		jv::EvalOptions opts;
		opts.hostNamespaces["env"].set(
			"obj", jv::Value::makeObject(jv::Object{objData}));
		expectErr("ns = jv { host = \"env\" }\nx = 1\n", "Composition (jv)",
			"invalid object", __LINE__, opts);
	}

	// Limits: maxSelectArms and maxNestingDepth on select targets
	{
		jv::EvalOptions opts;
		opts.limits.maxSelectArms = 2;
		auto ok = parseOk("a = 0\n"
						  "x = select {\n"
						  "  when a == 1 => 1\n"
						  "  when a == 2 => 2\n"
						  "  else => 3\n"
						  "}\n",
			opts);
		CHECK(ok.getInt("x") == 3);
		expectErr("a = 0\n"
				  "x = select {\n"
				  "  when a == 1 => 1\n"
				  "  when a == 2 => 2\n"
				  "  when a == 3 => 3\n"
				  "  else => 4\n"
				  "}\n",
			"Limit", "maximum arm count", __LINE__, opts);
	}
	{
		jv::EvalOptions opts;
		opts.limits.maxNestingDepth = 2;
		expectErr("x = select(select(select(1) {\n"
				  "  when 1 => 1\n  else => 0\n"
				  "}) {\n  when 1 => 1\n  else => 0\n"
				  "}) {\n  when 1 => 1\n  else => 0\n}\n",
			"Limit", "nesting depth", __LINE__, opts);
	}
}

void testPolicyStrictVsPermissiveAndWarnings() {
	// Default policy is Permissive; fluent builder switches to Strict.
	{
		jv::EvalOptions defaultOpts;
		CHECK(defaultOpts.policy == jv::PolicyMode::Permissive);
		jv::Parser parser;
		CHECK(parser.options().policy == jv::PolicyMode::Permissive);
		parser.withPolicy(jv::PolicyMode::Strict);
		CHECK(parser.options().policy == jv::PolicyMode::Strict);
	}

	jv::Parser strictParser;
	strictParser.withPolicy(jv::PolicyMode::Strict);
	jv::Parser permParser; // default Permissive

	// 1. Missing 'else' in select
	{
		const char *switchNoElse =
			"env = \"prod\"\nport = select(env) {\n  when \"prod\" => 443\n}\n";
		EXPECT_STRICT_ERR_AT(switchNoElse, "Syntax", "else", 4);

		auto ok = permParser.parseString(switchNoElse, "<test>");
		CHECK(ok.has_value());
		if (ok) {
			CHECK(ok->getInt("port") == 443);
			CHECK(ok->warnings.size() == 1);
			CHECK(ok->warnings[0].severity == jv::DiagnosticSeverity::Warning);
			CHECK(ok->warnings[0].category == "Syntax");
			CHECK(ok->warnings[0].location.line == 2);
			CHECK(ok->warnings[0].format().find("warning: [Syntax]") !=
				std::string::npos);
		}

		const char *unmatchedNoElse =
			"env = \"dev\"\nport = select(env) {\n  when \"prod\" => 443\n}\n";
		auto failRes = permParser.parseString(unmatchedNoElse, "<test>");
		CHECK(!failRes.has_value());
		if (!failRes) {
			CHECK(failRes.error().diagnostics.size() == 1);
			CHECK(failRes.error().diagnostics[0].severity ==
				jv::DiagnosticSeverity::Error);
			CHECK(failRes.error().diagnostics[0].category ==
				"Evaluation / Arithmetic");
			CHECK(
				failRes.error().format().find("warning:") == std::string::npos);
			CHECK(failRes.error().warnings.size() == 1);
			CHECK(failRes.error().warnings[0].category == "Syntax");
		}

		// Untaken inner select missing 'else' only warns in Permissive.
		const char *untakenNoElse = "x = select {\n"
									"  when true => 1\n"
									"  else => select {\n"
									"    when false => 2\n"
									"  }\n"
									"}\n";
		auto untakenOk = permParser.parseString(untakenNoElse, "<test>");
		CHECK(untakenOk.has_value());
		if (untakenOk) {
			CHECK(untakenOk->getInt("x") == 1);
			CHECK(untakenOk->warnings.size() == 1);
			CHECK(untakenOk->warnings[0].category == "Syntax");
		}

		// Still invalid in Permissive: empty select, else-only, unclosed '{'.
		expectErr("x = select {}\n", "Syntax", "when", __LINE__,
			permParser.options());
		expectErr("x = select {\n  else => 1\n}\n", "Syntax", "when", __LINE__,
			permParser.options());
		expectErr("x = select {\n  when true => 1\n", "Syntax", "unclosed",
			__LINE__, permParser.options());
	}

	// 2. Unknown and unresolved Numeric branch types
	{
		const char *ambiguousNumeric =
			"has = false\nitems = [1.5]\n"
			"v = select {\n  when has => items[0] + 1\n  else => 0\n}\n";
		EXPECT_STRICT_ERR_AT(ambiguousNumeric, "Type", "Numeric", 5);

		auto permRes = permParser.parseString(ambiguousNumeric, "<test>");
		CHECK(permRes.has_value());
		if (permRes) {
			CHECK(permRes->getInt("v") == 0);
			CHECK(permRes->warnings.size() == 1);
			CHECK(permRes->warnings[0].category == "Type");
		}

		// Numeric + Float resolves unambiguously to float64 even in Strict.
		auto strictNumericFloat = strictParser.parseString(
			"has = true\nitems = [2]\n"
			"v = select {\n  when has => items[0] + 1\n  else => 1.5\n}\n",
			"<test>");
		CHECK(strictNumericFloat.has_value());
		if (strictNumericFloat) {
			CHECK(strictNumericFloat->find("v")->isFloat());
			CHECK(strictNumericFloat->find("v")->asFloat() == 3.0);
		}

		// All-Unknown select succeeds in Permissive via finalizeSelectValue.
		auto allUnknown = permParser.parseString(
			"a = true\nitems = [42, \"fallback\"]\n"
			"v = select {\n  when a => items[0]\n  else => items[1]\n}\n",
			"<test>");
		CHECK(allUnknown.has_value());
		if (allUnknown) {
			CHECK(allUnknown->getInt("v") == 42);
			CHECK(allUnknown->warnings.size() == 2);
		}
		EXPECT_STRICT_ERR(
			"a = true\nitems = [42, \"fallback\"]\n"
			"v = select {\n  when a => items[0]\n  else => items[1]\n}\n",
			"Type", "Unknown");
	}

	// 3. Duplicate literal 'when' arms (switch + conditional)
	{
		const char *dupCases[] = {
			"x = select(\"a\") {\n  when \"a\" => 1\n  when \"a\" => 2\n  "
			"else => 3\n}\n",
			"x = select(\"a\") {\n  when \"a\", \"a\" => 1\n  else => 2\n}\n",
			"x = select(\"a\") {\n  when \"a\" => 1\n  when `a` => 2\n  else "
			"=> 3\n}\n",
			"x = select(1) {\n  when 1 => \"int\"\n  when 1.0 => \"flt\"\n  "
			"else => \"o\"\n}\n",
			"x = select(0) {\n  when 0 => \"z\"\n  when -0.0 => \"nz\"\n  "
			"else => \"o\"\n}\n",
			"x = select(1) {\n  when --1 => \"a\"\n  when (1) => \"b\"\n  "
			"else => \"c\"\n}\n",
			"x = select {\n  when true => 1\n  when true => 2\n  else => "
			"3\n}\n",
			"x = select {\n  when false => 1\n  when false => 2\n  else => "
			"3\n}\n",
		};
		for (const char *src : dupCases) {
			EXPECT_STRICT_ERR(src, "Syntax", "duplicate literal");
			auto ok = permParser.parseString(src, "<test>");
			CHECK(ok.has_value());
			if (ok) {
				CHECK(ok->warnings.size() == 1);
				CHECK(ok->warnings[0].category == "Syntax");
			}
		}

		// First match wins in Permissive.
		auto firstWins = permParser.parseString(
			"x = select(1.0) {\n  when 1 => \"first\"\n  when 1.0 => "
			"\"second\"\n  else => \"else\"\n}\n",
			"<test>");
		CHECK(firstWins.has_value());
		if (firstWins)
			CHECK(firstWins->getString("x") == "first");

		// Distinct large ints/floats are NOT false duplicates (bounds check).
		auto distinctBig = parseOk("x = select(9007199254740993) {\n"
								   "  when 9007199254740992.0 => \"p53\"\n"
								   "  when 9007199254740993 => \"exact\"\n"
								   "  when 9223372036854775807 => \"imax\"\n"
								   "  when 9223372036854775808.0 => \"p63\"\n"
								   "  else => \"miss\"\n"
								   "}\n",
			strictParser.options());
		CHECK(distinctBig.getString("x") == "exact");
		CHECK(distinctBig.warnings.empty());
	}

	// 4. Mixed Object<T> branches + Layer 3 ObjectSchema validation
	{
		const char *mixedObjSrc = "cloud = true\n"
								  "store = select {\n"
								  "  when cloud => s3_store {\n"
								  "    bucket = \"b\"\n"
								  "    timeout = 30\n"
								  "    rate = 2\n"
								  "  }\n"
								  "  else => file_store {\n"
								  "    path = \"/tmp\"\n"
								  "    timeout = \"30s\"\n"
								  "    rate = 2.5\n"
								  "  }\n"
								  "}\n"
								  "t_ok = store.timeout + 1\n"
								  "r_num = store.rate + 1\n";
		EXPECT_STRICT_ERR(
			mixedObjSrc, "Type", "Object<s3_store> vs Object<file_store>");

		auto permRes = permParser.parseString(mixedObjSrc, "<test>");
		CHECK(permRes.has_value());
		if (permRes) {
			CHECK(permRes->findObject("store", "s3_store") != nullptr);
			CHECK(permRes->getInt("t_ok") == 31);
			CHECK(permRes->getInt("r_num") == 3);
			CHECK(permRes->warnings.size() == 1);
			CHECK(permRes->warnings[0].category == "Type");
		}

		// When file_store wins, store.timeout ("30s") + 1 fails at runtime.
		auto permFailField =
			permParser.parseString("cloud = false\n"
								   "store = select {\n"
								   "  when cloud => s3_store {\n"
								   "    bucket = \"b\"\n"
								   "    timeout = 30\n"
								   "    rate = 2\n"
								   "  }\n"
								   "  else => file_store {\n"
								   "    path = \"/tmp\"\n"
								   "    timeout = \"30s\"\n"
								   "    rate = 2.5\n"
								   "  }\n"
								   "}\n"
								   "t_bad = store.timeout + 1\n",
				"<test>");
		CHECK(!permFailField.has_value());
		if (!permFailField) {
			CHECK(permFailField.error().diagnostics.front().category == "Type");
			CHECK(permFailField.error().warnings.size() == 1);
		}

		// Layer 3 ObjectSchema validates only the winning object in Permissive.
		jv::Parser schemaPerm;
		schemaPerm.withPolicy(jv::PolicyMode::Permissive)
			.registerObject("s3_store")
			.require("bucket", jv::Value::Kind::String);

		const char *winningValid =
			"cloud = true\n"
			"store = select {\n"
			"  when cloud => s3_store {\n    bucket = \"b\"\n  }\n"
			"  else => unregistered_store {\n    path = \"/tmp\"\n  }\n"
			"}\n";
		auto winOk = schemaPerm.parseString(winningValid, "<test>");
		CHECK(winOk.has_value());
		if (winOk) {
			CHECK(winOk->findObject("store", "s3_store") != nullptr);
			CHECK(winOk->warnings.size() == 1);
		}

		const char *winningInvalid =
			"cloud = true\n"
			"store = select {\n"
			"  when cloud => s3_store {\n    bucket = 123\n  }\n"
			"  else => unregistered_store {\n    path = \"/tmp\"\n  }\n"
			"}\n";
		auto winFail = schemaPerm.parseString(winningInvalid, "<test>");
		CHECK(!winFail.has_value());
		if (!winFail) {
			CHECK(winFail.error().diagnostics.front().category == "Schema");
			CHECK(winFail.error().warnings.size() == 1);
			CHECK(winFail.error().warnings[0].category == "Type");
		}

		// Object vs non-Object remains Type Error in Permissive.
		expectErr("x = select {\n  when true => s3_store { a = 1 }\n  else => "
				  "\"str\"\n}\n",
			"Type", "mismatch", __LINE__, permParser.options());
	}

	// 5. int64 -> float64 precision loss
	{
		const char *lossCases[] = {
			"x = 9007199254740993 / 1\n",
			"x = 9007199254740993 + 0.0\n",
			"x = 9223372036854775807 * 1.0\n",
			"x = 9007199254740993 // 2.0\n",
			"x = 9007199254740993 % 2.0\n",
			"x = select {\n  when true => 9007199254740993\n  else => 1.5\n}\n",
		};
		for (const char *src : lossCases) {
			EXPECT_STRICT_ERR(
				src, "Evaluation / Arithmetic", "loses precision");
			auto ok = permParser.parseString(src, "<test>");
			CHECK(ok.has_value());
			if (ok) {
				CHECK(ok->find("x")->isFloat());
				CHECK(ok->warnings.size() == 1);
				CHECK(ok->warnings[0].category == "Evaluation / Arithmetic");
			}
		}

		// Zero-divisor checks take precedence over precision loss.
		EXPECT_STRICT_ERR("x = 9007199254740993 / 0\n",
			"Evaluation / Arithmetic", "division by zero");
		EXPECT_STRICT_ERR("x = 9007199254740993 // 0.0\n",
			"Evaluation / Arithmetic", "floor division by zero");
		EXPECT_STRICT_ERR("x = 9007199254740993 % 0.0\n",
			"Evaluation / Arithmetic", "modulo by zero");

		// Exact integers (including exact powers/multiples outside +-2^53),
		// format specifiers, and untaken branches do not trigger precision
		// loss.
		auto exactDoc = parseOk(
			"a = 9007199254740992 / 2.0\n"
			"b = 9007199254740994 / 2.0\n"
			"c = -9223372036854775808 / 2.0\n"
			"d = select {\n  when false => 9007199254740993\n  else => 1.5\n}\n"
			"s = \"{9007199254740993:.0f}\"\n",
			strictParser.options());
		CHECK(exactDoc.find("a")->asFloat() == 4503599627370496.0);
		CHECK(exactDoc.find("b")->asFloat() == 4503599627370497.0);
		CHECK(exactDoc.find("c")->asFloat() == -4611686018427387904.0);
		CHECK(exactDoc.find("d")->asFloat() == 1.5);
		CHECK(exactDoc.warnings.empty());
	}

	// 6. Core invariants never relaxed in Permissive mode
	{
		expectErr("x = select {\n  when true => 1\n  else => missing_var\n}\n",
			"Declaration / Scope", "undefined", __LINE__, permParser.options());
		expectErr("x = select {\n  when false => x\n  else => 1\n}\n",
			"Declaration / Scope", "circular", __LINE__, permParser.options());
		expectErr("x = select {\n  when false => \"{1.5:d}\"\n  else => "
				  "\"ok\"\n}\n",
			"Formatting", "requires int64", __LINE__, permParser.options());
		expectErr("x = 1 == \"1\"\n", "Type", "compare", __LINE__,
			permParser.options());
		{
			jv::Parser hostPerm;
			hostPerm.withPolicy(jv::PolicyMode::Permissive)
				.addHostNamespace("env")
				.set("a", jv::Value::makeInt(1));
			expectErr("ns = jv { host = \"env\" }\n"
					  "x = select {\n  when true => 1\n  else => ns\n}\n",
				"Composition (jv)", "first-class", __LINE__,
				hostPerm.options());
		}
		auto exactPerm =
			parseOk("eq = 9007199254740993 == 9007199254740992.0\n",
				permParser.options());
		CHECK(exactPerm.getBool("eq") == false);
	}

	// 7. Independent diagnostic capping & imported document warning propagation
	{
		auto sixWarnings =
			permParser.parseString("w1 = select {\n  when true => 1\n}\n"
								   "w2 = select {\n  when true => 1\n}\n"
								   "w3 = select {\n  when true => 1\n}\n"
								   "w4 = select {\n  when true => 1\n}\n"
								   "w5 = select {\n  when true => 1\n}\n"
								   "w6 = select {\n  when true => 1\n}\n",
				"<test>");
		CHECK(sixWarnings.has_value());
		if (sixWarnings) {
			CHECK(sixWarnings->warnings.size() == 5);
			CHECK(sixWarnings->warningsTruncated);
		}

		// 5 warnings + 1 error with maxDiagnostics=5 must NOT suppress the
		// fatal error or stop evaluation.
		auto fiveWarnOneErr =
			permParser.parseString("w1 = select {\n  when true => 1\n}\n"
								   "w2 = select {\n  when true => 1\n}\n"
								   "w3 = select {\n  when true => 1\n}\n"
								   "w4 = select {\n  when true => 1\n}\n"
								   "w5 = select {\n  when true => 1\n}\n"
								   "bad = 1 / 0\n",
				"<test>");
		CHECK(!fiveWarnOneErr.has_value());
		if (!fiveWarnOneErr) {
			CHECK(fiveWarnOneErr.error().diagnostics.size() == 1);
			CHECK(!fiveWarnOneErr.error().truncated);
			CHECK(fiveWarnOneErr.error().diagnostics[0].category ==
				"Evaluation / Arithmetic");
			CHECK(fiveWarnOneErr.error().warnings.size() == 5);
			CHECK(!fiveWarnOneErr.error().warningsTruncated);
		}

		// Diamond import propagates sub.jv warning once with sub.jv location.
		ScopedTempDir tmp("policy_import");
		writeTextFile(
			tmp.path / "sub.jv", "val = select {\n  when true => 7\n}\n");
		writeTextFile(tmp.path / "main.jv",
			"a = jv {\n  source = \"sub.jv\"\n}\n"
			"b = jv {\n  source = \"sub.jv\"\n}\n"
			"res = a.val + b.val\n");
		jv::Parser impPerm;
		impPerm.withPolicy(jv::PolicyMode::Permissive).sandboxRoot(tmp.path);
		auto impDoc = impPerm.parseFile(tmp.path / "main.jv");
		CHECK(impDoc.has_value());
		if (impDoc) {
			CHECK(impDoc->getInt("res") == 14);
			CHECK(impDoc->warnings.size() == 1);
			CHECK(impDoc->warnings[0].location.document.find("sub.jv") !=
				std::string::npos);
		}
	}
}

} // namespace

int main() {
	testUtf8BomLineEndingsAndControls();
	testLexicalAndSyntaxRules();
	testScopingAndCycles();
	testArithmeticAndIndexing();
	testInterpolationAndFormatting();
	testSection12MultiDocumentAndComposition();
	testJvCompositionErrorsLimitsAndDiagnostics();
	testObjectRegistrationAndSchemaDiagnostics();
	testQueryApisAndTypedGetters();
	testSelectHappyPaths();
	testSelectNumericUnification();
	testComparisonsAndLogicalOperators();
	testSelectShortCircuitAndStaticErrors();
	testSelectSyntaxKeywordsSchemasAndLimits();
	testPolicyStrictVsPermissiveAndWarnings();

	if (g_failures != 0) {
		std::cerr << g_failures << " test(s) failed.\n";
		return 1;
	}
	std::cout << "All JustVariables tests passed.\n";
	return 0;
}
