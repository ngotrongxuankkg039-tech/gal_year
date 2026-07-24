#pragma once

#include <map>
#include <string>
#include <vector>

namespace gal_year {

struct HttpResponse {
  long status{};
  std::string body;
  std::map<std::string, std::string> headers;
};

class HttpClient {
 public:
  explicit HttpClient(std::string userAgent);
  HttpResponse get(const std::string& url,
                   const std::vector<std::string>& headers = {}, int retries = 4,
                   long timeoutSeconds = 90, long connectTimeoutSeconds = 20) const;
  HttpResponse postJson(const std::string& url, const std::string& body,
                        const std::vector<std::string>& headers = {}, int retries = 4,
                        long timeoutSeconds = 90, long connectTimeoutSeconds = 20) const;
  void download(const std::string& url, const std::string& destination,
                const std::vector<std::string>& headers = {}) const;

 private:
  std::string userAgent_;
#ifdef _WIN32
  mutable bool preferExternalHttps_{};
#endif
  HttpResponse request(const std::string& method, const std::string& url,
                       const std::string& body, const std::vector<std::string>& headers,
                       int retries, long timeoutSeconds, long connectTimeoutSeconds) const;
};

}  // namespace gal_year
