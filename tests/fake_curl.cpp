#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

std::string readFile(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> arguments;
  for (int index = 0; index < argc; ++index) arguments.emplace_back(argv[index]);

  std::filesystem::path headerPath;
  std::filesystem::path bodyPath;
  std::filesystem::path outputPath;
  std::filesystem::path responseHeaderPath;
  for (std::size_t index = 1; index + 1 < arguments.size(); ++index) {
    if (arguments[index] == "--header" && arguments[index + 1].starts_with('@')) {
      headerPath = arguments[index + 1].substr(1);
    } else if (arguments[index] == "--data-binary" && arguments[index + 1].starts_with('@')) {
      bodyPath = arguments[index + 1].substr(1);
    } else if (arguments[index] == "--output") {
      outputPath = arguments[index + 1];
    } else if (arguments[index] == "--dump-header") {
      responseHeaderPath = arguments[index + 1];
    }
  }
  if (headerPath.empty() || bodyPath.empty() || outputPath.empty() ||
      responseHeaderPath.empty()) return 2;

  const auto headers = readFile(headerPath);
  const auto body = readFile(bodyPath);
  if (headers.find("Authorization: Bearer test-secret") == std::string::npos ||
      headers.find("Content-Type: application/json") == std::string::npos ||
      body != R"({"query":"private-body"})") {
    return 3;
  }

  std::ofstream response(outputPath, std::ios::binary | std::ios::trunc);
  response << R"({"fake":true})";
  response.close();
  if (!response) return 4;
  std::ofstream responseHeaders(responseHeaderPath, std::ios::binary | std::ios::trunc);
  responseHeaders << "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n\r\n";
  responseHeaders.close();
  if (!responseHeaders) return 5;

  if (const char* recordPath = std::getenv("GAL_YEAR_FAKE_CURL_RECORD")) {
    std::ofstream record(recordPath, std::ios::binary | std::ios::trunc);
    record << "header_path=" << headerPath.string() << '\n';
    record << "body_path=" << bodyPath.string() << '\n';
    record << "output_path=" << outputPath.string() << '\n';
    record << "response_header_path=" << responseHeaderPath.string() << '\n';
    for (const auto& argument : arguments) record << "arg=" << argument << '\n';
  }
  return 0;
}
