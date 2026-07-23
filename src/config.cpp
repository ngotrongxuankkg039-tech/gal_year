#include "gal_year/config.hpp"

#include <cstdlib>
#include <fstream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace gal_year {
namespace {

std::string env(const char* name) {
  if (const char* value = std::getenv(name)) return value;
  return {};
}

unsigned envUnsigned(const char* name, unsigned fallback) {
  const auto value = env(name);
  if (value.empty()) return fallback;
  try {
    return static_cast<unsigned>(std::stoul(value));
  } catch (...) {
    throw std::runtime_error(std::string("环境变量不是有效整数: ") + name);
  }
}

}  // namespace

AppConfig loadConfig(const std::filesystem::path& path) {
  AppConfig config;
  if (!path.empty()) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("无法打开配置文件: " + path.string());
    const auto root = nlohmann::json::parse(stream);
    if (const auto it = root.find("database"); it != root.end()) {
      config.database.host = it->value("host", config.database.host);
      config.database.port = it->value("port", config.database.port);
      config.database.name = it->value("name", config.database.name);
    }
    if (const auto it = root.find("matching"); it != root.end()) {
      config.matching.enableOnlineFallback = it->value("enable_online_fallback", config.matching.enableOnlineFallback);
      config.matching.confirmThreshold = it->value("confirm_threshold", config.matching.confirmThreshold);
      config.matching.minimumGap = it->value("minimum_gap", config.matching.minimumGap);
      config.matching.tavilyThreshold = it->value("tavily_threshold", config.matching.tavilyThreshold);
      config.matching.webMaxResults = it->value("web_max_results", config.matching.webMaxResults);
      config.matching.webMaxQueries = it->value("web_max_queries", config.matching.webMaxQueries);
      if (it->contains("authoritative_domains")) {
        config.matching.authoritativeDomains =
            it->at("authoritative_domains").get<std::vector<std::string>>();
      }
      if (it->contains("trusted_domains")) {
        config.matching.trustedDomains = it->at("trusted_domains").get<std::vector<std::string>>();
      }
    }
    if (const auto it = root.find("bangumi"); it != root.end()) {
      config.bangumiUserAgent = it->value("user_agent", config.bangumiUserAgent);
    }
    if (root.contains("data_directory")) config.dataDirectory = root.at("data_directory").get<std::string>();
  }

  if (const auto value = env("MYSQL_HOST"); !value.empty()) config.database.host = value;
  config.database.port = envUnsigned("MYSQL_PORT", config.database.port);
  if (const auto value = env("MYSQL_DATABASE"); !value.empty()) config.database.name = value;
  config.database.user = env("MYSQL_USER");
  config.database.password = env("MYSQL_PASSWORD");
  config.database.pluginDirectory = env("MYSQL_PLUGIN_DIR");
#ifdef GAL_YEAR_DEFAULT_MYSQL_PLUGIN_DIR
  if (config.database.pluginDirectory.empty()) {
    config.database.pluginDirectory = GAL_YEAR_DEFAULT_MYSQL_PLUGIN_DIR;
  }
#endif
  config.bangumiToken = env("BANGUMI_ACCESS_TOKEN");
  config.tavilyApiKey = env("TAVILY_API_KEY");
  if (const auto value = env("GAL_YEAR_DATA_DIR"); !value.empty()) config.dataDirectory = value;
  return config;
}

}  // namespace gal_year
