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

bool runFallbackCurl(const std::string& url, const std::filesystem::path& destination,
                     const std::string& userAgent, bool boundedRequest) {
  const auto executable = fallbackCurlExecutable();
  if (!executable) return false;
  std::vector<std::wstring> arguments{
      executable->wstring(), L"--fail", L"--location", L"--show-error", L"--connect-timeout",
      L"20", L"--retry", L"2", L"--speed-time", L"120", L"--speed-limit", L"1024",
      L"--user-agent", utf8ToWide(userAgent), L"--output", destination.wstring()};
  if (boundedRequest) {
    arguments.emplace_back(L"--silent");
    arguments.emplace_back(L"--max-time");
    arguments.emplace_back(L"90");
  } else {
    arguments.emplace_back(L"--progress-bar");
  }
  arguments.push_back(utf8ToWide(url));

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
  const auto application = executable->wstring();
  if (!CreateProcessW(application.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
    return false;
  }
  WaitForSingleObject(process.hProcess, INFINITE);
  DWORD exitCode = 1;
  GetExitCodeProcess(process.hProcess, &exitCode);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return exitCode == 0;
}
#endif

}  // namespace

HttpClient::HttpClient(std::string userAgent) : userAgent_(std::move(userAgent)) {}

HttpResponse HttpClient::get(const std::string& url, const std::vector<std::string>& headers,
                             int retries) const {
  return request("GET", url, {}, headers, retries);
}

HttpResponse HttpClient::postJson(const std::string& url, const std::string& body,
                                  const std::vector<std::string>& headers, int retries) const {
  auto merged = headers;
  merged.emplace_back("Content-Type: application/json");
  return request("POST", url, body, merged, retries);
}

HttpResponse HttpClient::request(const std::string& method, const std::string& url,
                                 const std::string& body, const std::vector<std::string>& headers,
                                 int retries) const {
  for (int attempt = 0; attempt <= retries; ++attempt) {
    CURL* curl = curl_easy_init();
    if (!curl) throw std::runtime_error("无法初始化 libcurl");
    HttpResponse response;
    curl_slist* headerList = makeHeaders(headers);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent_.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 90L);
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
    if (attempt == retries || (response.status > 0 && response.status != 429 && response.status < 500)) {
#ifdef _WIN32
      if (method == "GET" && headers.empty()) {
        const auto temporary = std::filesystem::temp_directory_path() /
                               ("gal-year-http-" + std::to_string(GetCurrentProcessId()) + ".tmp");
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        std::cerr << "内置 TLS 连接失败，正在尝试 OpenSSL curl 后备...\n";
        if (runFallbackCurl(url, temporary, userAgent_, true)) {
          std::ifstream stream(temporary, std::ios::binary);
          response.body.assign(std::istreambuf_iterator<char>(stream),
                               std::istreambuf_iterator<char>());
          std::filesystem::remove(temporary, ignored);
          response.status = 200;
          return response;
        }
        std::filesystem::remove(temporary, ignored);
      }
#endif
      throw std::runtime_error("HTTP 请求失败: " + url + " status=" + std::to_string(response.status) +
                               " curl=" + curl_easy_strerror(code) +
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
    if (runFallbackCurl(url, temporary, userAgent_, false)) {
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
