#include "gal_year/http.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <thread>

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
      throw std::runtime_error("HTTP 请求失败: " + url + " status=" + std::to_string(response.status) +
                               " curl=" + curl_easy_strerror(code));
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
    throw std::runtime_error("下载失败: " + url);
  }
  std::filesystem::rename(temporary, destination);
}

}  // namespace gal_year
