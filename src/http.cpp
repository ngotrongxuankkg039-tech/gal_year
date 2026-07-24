#include "gal_year/http.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace gal_year {
namespace {

struct CurlGlobal {
  CurlGlobal() { curl_global_init(CURL_GLOBAL_DEFAULT); }
  ~CurlGlobal() { curl_global_cleanup(); }
} curlGlobal;

size_t writeString(char* data, size_t size, size_t count, void* user) {
  auto* output = static_cast<std::string*>(user);
  output->append(data, size * count);
  return size * count;
}

size_t writeFile(char* data, size_t size, size_t count, void* user) {
  return std::fwrite(data, size, count, static_cast<std::FILE*>(user));
}

size_t readHeader(char* data, size_t size, size_t count, void* user) {
  const std::string line(data, size * count);
  auto* headers = static_cast<std::map<std::string, std::string>*>(user);
  if (const auto colon = line.find(':'); colon != std::string::npos) {
    auto key = line.substr(0, colon);
    auto value = line.substr(colon + 1);
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' ')) value.pop_back();
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    (*headers)[key] = value;
  }
  return size * count;
}

curl_slist* makeHeaders(const std::vector<std::string>& input) {
  curl_slist* list = nullptr;
  for (const auto& header : input) list = curl_slist_append(list, header.c_str());
  return list;
}

void validateHeaders(const std::vector<std::string>& headers) {
  for (const auto& header : headers) {
    if (header.find_first_of("\r\n") != std::string::npos) {
      throw std::invalid_argument("HTTP 请求头不得包含换行符");
    }
  }
}

#ifdef _WIN32
std::optional<std::filesystem::path> fallbackCurlExecutable() {
  char* configured = nullptr;
  std::size_t length = 0;
  if (_dupenv_s(&configured, &length, "GAL_YEAR_CURL") == 0 && configured && *configured) {
    const std::filesystem::path path(configured);
    std::free(configured);
    if (std::filesystem::is_regular_file(path)) return path;
  } else {
    std::free(configured);
  }
  const std::filesystem::path msysCurl("C:/msys64/ucrt64/bin/curl.exe");
  if (std::filesystem::is_regular_file(msysCurl)) return msysCurl;
  return std::nullopt;
}

std::wstring utf8ToWide(const std::string& value) {
  if (value.empty()) return {};
  const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                         nullptr, 0);
  if (length <= 0) throw std::runtime_error("无法转换外部 curl 参数");
  std::wstring result(static_cast<std::size_t>(length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(),
                      length);
  return result;
}

std::wstring quoteWindowsArgument(const std::wstring& value) {
  if (value.find_first_of(L" \t\"") == std::wstring::npos) return value;
  std::wstring result{L'\"'};
  std::size_t backslashes = 0;
  for (const wchar_t ch : value) {
    if (ch == L'\\') {
      ++backslashes;
    } else if (ch == L'\"') {
      result.append(backslashes * 2 + 1, L'\\');
      result.push_back(ch);
      backslashes = 0;
    } else {
      result.append(backslashes, L'\\');
      backslashes = 0;
      result.push_back(ch);
    }
  }
  result.append(backslashes * 2, L'\\');
  result.push_back(L'\"');
  return result;
}

class TemporaryFile {
 public:
  TemporaryFile() {
    const auto directory = std::filesystem::temp_directory_path().wstring();
    wchar_t buffer[MAX_PATH]{};
    if (GetTempFileNameW(directory.c_str(), L"gyh", 0, buffer) == 0) {
      throw std::runtime_error("无法创建外部 curl 临时文件");
    }
    path_ = buffer;
  }

  ~TemporaryFile() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }

  TemporaryFile(const TemporaryFile&) = delete;
  TemporaryFile& operator=(const TemporaryFile&) = delete;

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

void writeBinaryFile(const std::filesystem::path& path, const std::string& value) {
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream) throw std::runtime_error("无法写入外部 curl 临时文件");
  stream.write(value.data(), static_cast<std::streamsize>(value.size()));
  if (!stream) throw std::runtime_error("无法写入完整的外部 curl 临时文件");
}

DWORD runCurlProcess(const std::filesystem::path& executable,
                     const std::vector<std::wstring>& arguments) {
  std::wstring commandLine;
  for (const auto& argument : arguments) {
    if (!commandLine.empty()) commandLine.push_back(L' ');
    commandLine += quoteWindowsArgument(argument);
  }
  std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
  mutableCommand.push_back(L'\0');
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  const auto application = executable.wstring();
  if (!CreateProcessW(application.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
    return (std::numeric_limits<DWORD>::max)();
  }
  WaitForSingleObject(process.hProcess, INFINITE);
  DWORD exitCode = 1;
  GetExitCodeProcess(process.hProcess, &exitCode);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return exitCode;
}

bool runFallbackCurl(const std::string& url, const std::filesystem::path& destination,
                     const std::string& userAgent, bool boundedRequest,
                     const std::vector<std::string>& headers = {},
                     long timeoutSeconds = 90, long connectTimeoutSeconds = 20,
                     int retries = 2) {
  const auto executable = fallbackCurlExecutable();
  if (!executable) return false;
  TemporaryFile headerFile;
  std::string headerText;
  for (const auto& header : headers) {
    headerText += header;
    headerText.push_back('\n');
  }
  writeBinaryFile(headerFile.path(), headerText);
  std::vector<std::wstring> arguments{
      executable->wstring(), L"--fail", L"--location", L"--show-error", L"--connect-timeout",
      std::to_wstring(connectTimeoutSeconds), L"--speed-time", L"120", L"--speed-limit", L"1024",
      L"--user-agent", utf8ToWide(userAgent), L"--header", L"@" + headerFile.path().wstring(),
      L"--output", destination.wstring()};
  if (retries > 0) {
    arguments.emplace_back(L"--retry");
    arguments.push_back(std::to_wstring(retries));
  }
  if (boundedRequest) {
    arguments.emplace_back(L"--silent");
    arguments.emplace_back(L"--max-time");
    arguments.push_back(std::to_wstring(timeoutSeconds));
  } else {
    arguments.emplace_back(L"--progress-bar");
  }
  arguments.push_back(utf8ToWide(url));

  return runCurlProcess(*executable, arguments) == 0;
}

std::optional<std::string> runFallbackGet(const std::string& url,
                                          const std::vector<std::string>& headers,
                                          const std::string& userAgent, int retries,
                                          long timeoutSeconds,
                                          long connectTimeoutSeconds) {
  TemporaryFile responseFile;
  if (!runFallbackCurl(url, responseFile.path(), userAgent, true, headers,
                       timeoutSeconds, connectTimeoutSeconds, retries)) {
    return std::nullopt;
  }
  std::ifstream stream(responseFile.path(), std::ios::binary);
  if (!stream) throw std::runtime_error("无法读取外部 curl GET 响应");
  return std::string(std::istreambuf_iterator<char>(stream),
                     std::istreambuf_iterator<char>());
}

struct FallbackJsonResult {
  bool attempted{};
  DWORD exitCode{};
  long status{};
  std::string body;
};

long readHttpStatus(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  long status = 0;
  std::string line;
  while (std::getline(stream, line)) {
    if (!line.starts_with("HTTP/")) continue;
    const auto firstSpace = line.find(' ');
    if (firstSpace == std::string::npos) continue;
    try {
      status = std::stol(line.substr(firstSpace + 1, 3));
    } catch (...) {
      // Ignore malformed proxy/intermediate status lines and keep the last valid status.
    }
  }
  return status;
}

FallbackJsonResult runFallbackJsonPost(const std::string& url, const std::string& body,
                                       const std::vector<std::string>& headers,
                                       const std::string& userAgent, int retries,
                                       long timeoutSeconds,
                                       long connectTimeoutSeconds) {
  const auto executable = fallbackCurlExecutable();
  if (!executable) return {};

  TemporaryFile requestFile;
  TemporaryFile headerFile;
  TemporaryFile responseFile;
  TemporaryFile responseHeaderFile;
  writeBinaryFile(requestFile.path(), body);
  std::string headerText;
  for (const auto& header : headers) {
    headerText += header;
    headerText.push_back('\n');
  }
  writeBinaryFile(headerFile.path(), headerText);

  std::vector<std::wstring> arguments{
      executable->wstring(), L"--fail-with-body", L"--location", L"--show-error", L"--silent",
      L"--connect-timeout", std::to_wstring(connectTimeoutSeconds), L"--max-time",
      std::to_wstring(timeoutSeconds), L"--user-agent",
      utf8ToWide(userAgent), L"--request", L"POST", L"--header",
      L"@" + headerFile.path().wstring(), L"--data-binary",
      L"@" + requestFile.path().wstring(), L"--output", responseFile.path().wstring(),
      L"--dump-header", responseHeaderFile.path().wstring()};
  if (retries > 0) {
    arguments.emplace_back(L"--retry");
    arguments.push_back(std::to_wstring(retries));
    arguments.emplace_back(L"--retry-all-errors");
  }
  arguments.push_back(utf8ToWide(url));

  FallbackJsonResult result;
  result.attempted = true;
  result.exitCode = runCurlProcess(*executable, arguments);
  result.status = readHttpStatus(responseHeaderFile.path());
  if (result.exitCode == 0 && result.status >= 200 && result.status < 300) {
    std::ifstream stream(responseFile.path(), std::ios::binary);
    if (!stream) throw std::runtime_error("无法读取外部 curl 响应");
    result.body.assign(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
  }
  return result;
}
#endif

}  // namespace

HttpClient::HttpClient(std::string userAgent) : userAgent_(std::move(userAgent)) {}

HttpResponse HttpClient::get(const std::string& url, const std::vector<std::string>& headers,
                             int retries, long timeoutSeconds,
                             long connectTimeoutSeconds) const {
  return request("GET", url, {}, headers, retries, timeoutSeconds,
                 connectTimeoutSeconds);
}

HttpResponse HttpClient::postJson(const std::string& url, const std::string& body,
                                  const std::vector<std::string>& headers, int retries,
                                  long timeoutSeconds, long connectTimeoutSeconds) const {
  auto merged = headers;
  merged.emplace_back("Content-Type: application/json");
  return request("POST", url, body, merged, retries, timeoutSeconds,
                 connectTimeoutSeconds);
}

HttpResponse HttpClient::request(const std::string& method, const std::string& url,
                                 const std::string& body, const std::vector<std::string>& headers,
                                 int retries, long timeoutSeconds,
                                 long connectTimeoutSeconds) const {
  validateHeaders(headers);
  timeoutSeconds = (std::max)(1L, timeoutSeconds);
  connectTimeoutSeconds = std::clamp(connectTimeoutSeconds, 1L, timeoutSeconds);
#ifdef _WIN32
  bool externalAttempted = false;
  DWORD externalExitCode = 0;
  long externalStatus = 0;
  if (method == "GET" && preferExternalHttps_ && url.starts_with("https://")) {
    externalAttempted = true;
    if (const auto response = runFallbackGet(url, headers, userAgent_, retries,
                                             timeoutSeconds, connectTimeoutSeconds)) {
      return {200, *response, {}};
    }
    throw std::runtime_error("OpenSSL curl HTTPS GET failed: " + url);
  }
  if (method == "POST" && preferExternalHttps_ && url.starts_with("https://")) {
    const auto fallback = runFallbackJsonPost(url, body, headers, userAgent_, retries,
                                              timeoutSeconds, connectTimeoutSeconds);
    externalAttempted = fallback.attempted;
    externalExitCode = fallback.exitCode;
    externalStatus = fallback.status;
    if (fallback.attempted && fallback.exitCode == 0 && fallback.status >= 200 &&
        fallback.status < 300) {
      return {fallback.status, fallback.body, {}};
    }
    throw std::runtime_error("OpenSSL curl HTTPS POST failed: " + url +
                             " status=" + std::to_string(fallback.status) +
                             " exit=" + std::to_string(fallback.exitCode));
  }
#endif
  for (int attempt = 0; attempt <= retries; ++attempt) {
    CURL* curl = curl_easy_init();
    if (!curl) throw std::runtime_error("无法初始化 libcurl");
    HttpResponse response;
    curl_slist* headerList = makeHeaders(headers);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent_.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, connectTimeoutSeconds);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSeconds);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, readHeader);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &response.headers);
    if (headerList) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList);
    if (method == "POST") {
      curl_easy_setopt(curl, CURLOPT_POST, 1L);
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
      curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    }
    const auto code = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
    if (headerList) curl_slist_free_all(headerList);
    curl_easy_cleanup(curl);
    if (code == CURLE_OK && response.status >= 200 && response.status < 300) return response;
#ifdef _WIN32
    if (method == "POST" && response.status == 0 && !externalAttempted) {
      std::cerr << "内置 TLS 连接失败，正在尝试 OpenSSL curl 后备...\n";
      const auto fallback = runFallbackJsonPost(url, body, headers, userAgent_, retries,
                                                timeoutSeconds, connectTimeoutSeconds);
      externalAttempted = fallback.attempted;
      externalExitCode = fallback.exitCode;
      externalStatus = fallback.status;
      if (fallback.attempted && fallback.exitCode == 0 && fallback.status >= 200 &&
          fallback.status < 300) {
        preferExternalHttps_ = true;
        std::cerr << "OpenSSL curl 后备连接成功，后续 JSON POST 将直接使用该后端\n";
        return {fallback.status, fallback.body, {}};
      }
    }
#endif
    if (attempt == retries || (response.status > 0 && response.status != 429 && response.status < 500)) {
#ifdef _WIN32
      if (method == "GET") {
        std::cerr << "内置 TLS 连接失败，正在尝试 OpenSSL curl 后备...\n";
        if (const auto fallback = runFallbackGet(url, headers, userAgent_, retries,
                                                 timeoutSeconds, connectTimeoutSeconds)) {
          response.body = *fallback;
          response.status = 200;
        preferExternalHttps_ = true;
          std::cerr << "OpenSSL curl 后备连接成功，后续 HTTPS 请求将直接使用该后端\n";
          return response;
        }
      }
#endif
      std::string fallbackDetail;
#ifdef _WIN32
      if (externalAttempted) {
        fallbackDetail = " external_curl_exit=" + std::to_string(externalExitCode) +
                         " external_http_status=" + std::to_string(externalStatus);
      }
#endif
      throw std::runtime_error("HTTP 请求失败: " + url + " status=" + std::to_string(response.status) +
                               " curl=" + curl_easy_strerror(code) + fallbackDetail +
                               "；可设置 GAL_YEAR_CURL 指向使用 OpenSSL 的 curl.exe");
    }
    int delay = 1 << attempt;
    if (const auto it = response.headers.find("retry-after"); it != response.headers.end()) {
      try {
        const auto retryAfter = std::stoi(it->second);
        if (retryAfter > delay) delay = retryAfter;
      } catch (...) {}
    }
    std::this_thread::sleep_for(std::chrono::seconds(delay));
  }
  throw std::runtime_error("HTTP 请求失败");
}

void HttpClient::download(const std::string& url, const std::string& destination,
                          const std::vector<std::string>& headers) const {
  const auto temporary = destination + ".part";
  std::FILE* file = nullptr;
#ifdef _WIN32
  fopen_s(&file, temporary.c_str(), "wb");
#else
  file = std::fopen(temporary.c_str(), "wb");
#endif
  if (!file) throw std::runtime_error("无法创建下载文件: " + temporary);
  CURL* curl = curl_easy_init();
  curl_slist* headerList = makeHeaders(headers);
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent_.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 30L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeFile);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, file);
  if (headerList) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headerList);
  const auto code = curl_easy_perform(curl);
  long status = 0;
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
  if (headerList) curl_slist_free_all(headerList);
  curl_easy_cleanup(curl);
  std::fclose(file);
  if (code != CURLE_OK || status < 200 || status >= 300) {
    std::filesystem::remove(temporary);
#ifdef _WIN32
    std::cerr << "内置 TLS 下载失败，正在尝试 OpenSSL curl 后备...\n";
    if (runFallbackCurl(url, temporary, userAgent_, false, headers)) {
      std::filesystem::rename(temporary, destination);
      return;
    }
#endif
    throw std::runtime_error("下载失败: " + url +
                             "；可设置 GAL_YEAR_CURL 指向使用 OpenSSL 的 curl.exe");
  }
  std::filesystem::rename(temporary, destination);
}

}  // namespace gal_year
