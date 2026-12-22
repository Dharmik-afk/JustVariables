import std;
import jv;

int main(int argc, char **argv) {
	const std::filesystem::path exampleRoot = (argc > 1)
		? std::filesystem::path(argv[1])
		: std::filesystem::path("examples/04_multi_doc");

	jv::Parser parser;
	parser.sandboxRoot(exampleRoot);
	parser.addHostNamespace("deploy").set(
		"profile", jv::Value::makeString("prod"));
	parser.registerObject("http_server")
		.require("name", jv::Value::Kind::String)
		.require("label", jv::Value::Kind::String)
		.require("bind_addr", jv::Value::Kind::String)
		.require("tls", jv::Value::Kind::Bool)
		.require("workers", jv::Value::Kind::Int)
		.require("log_level", jv::Value::Kind::String);

	auto docRes = parser.parseFile(exampleRoot / "project.jv");
	if (!docRes) {
		std::cerr << docRes.error().format() << '\n';
		return 1;
	}

	const auto *service = docRes->findObject("service", "http_server");
	if (!service) {
		std::cerr << "Missing 'service' object\n";
		return 1;
	}

	std::cout << "label: " << service->stringOr("label") << '\n';
	std::cout << "bind: " << service->stringOr("bind_addr") << '\n';
	std::cout << "tls: " << (service->boolOr("tls") ? "true" : "false") << '\n';
	std::cout << "workers: " << service->intOr("workers") << '\n';
	std::cout << "log_level: " << service->stringOr("log_level") << '\n';
	return 0;
}
