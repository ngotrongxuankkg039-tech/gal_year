#pragma once

#include "gal_year/config.hpp"
#include "gal_year/database.hpp"

#include <filesystem>
#include <optional>

namespace gal_year {

class SyncService {
 public:
  SyncService(Database& database, const AppConfig& config);
  void syncVndb(bool resume, std::optional<int> maxPages = std::nullopt);
  void syncBangumi(const std::optional<std::filesystem::path>& archive,
                   std::optional<int> maxLines = std::nullopt);

 private:
  Database& database_;
  const AppConfig& config_;
};

}  // namespace gal_year

