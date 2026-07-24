#include "gal_year/config.hpp"
#include "gal_year/database.hpp"
#include "gal_year/matcher.hpp"
#include "gal_year/sync.hpp"
#include "gal_year/xlsx.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

std::optional<std::string> option(const std::vector<std::string>& args, const std::string& name) {
  for (std::size_t index = 0; index + 1 < args.size(); ++index) {
    if (args[index] == name) return args[index + 1];
  }
  return std::nullopt;
}

bool flag(const std::vector<std::string>& args, const std::string& name) {
  return std::find(args.begin(), args.end(), name) != args.end();
}

std::optional<int> integerOption(const std::vector<std::string>& args, const std::string& name) {
  const auto value = option(args, name);
  return value ? std::optional<int>(std::stoi(*value)) : std::nullopt;
}

void usage() {
  std::cout
      << "gal-year " GAL_YEAR_VERSION "\n\n"
      << "命令:\n"
      << "  gal-year db init [--config config.json]\n"
      << "  gal-year db export --output snapshot.sql [--config config.json]\n"
      << "  gal-year db import --input snapshot.sql [--config config.json]\n"
      << "  gal-year sync vndb [--resume] [--max-pages N]\n"
      << "  gal-year sync bangumi [--archive path] [--max-lines N]\n"
      << "  gal-year sync all [--resume]\n"
      << "  gal-year analyze --input file.xlsx [--sheet 名称] --output result.xlsx "
         "[--web-search free|hybrid|tavily] [--searxng-url URL] [--offline]\n"
      << "  gal-year review import --file reviewed.xlsx [--output final.xlsx]\n";
}

std::unique_ptr<gal_year::Database> connectedDatabase(const gal_year::AppConfig& config,
                                                      bool required) {
  if (!config.databaseConfigured()) {
    if (required) throw std::runtime_error("未配置 MYSQL_USER；该命令需要 MySQL");
    return {};
  }
  auto database = std::make_unique<gal_year::Database>(config.database);
  try {
    std::cout << "正在连接 MySQL " << config.database.host << ':' << config.database.port << "...\n";
    database->connect();
    std::cout << "MySQL 连接成功\n";
  } catch (const std::exception& error) {
    if (required) throw;
    std::cerr << "警告：MySQL 不可用，将跳过本地数据库匹配: " << error.what() << "\n";
    return {};
  }
  return database;
}

gal_year::AnalysisResult analyzeImported(gal_year::ImportedNominations imported,
                                         gal_year::Database* database,
                                         const gal_year::AppConfig& config) {
  gal_year::Matcher matcher(database, config);
  std::vector<gal_year::Resolution> resolutions;
  resolutions.reserve(imported.nominations.size());
  for (std::size_t index = 0; index < imported.nominations.size(); ++index) {
    resolutions.push_back(matcher.resolve(imported.nominations[index]));
    if ((index + 1) % 25 == 0 || index + 1 == imported.nominations.size()) {
      std::cout << "已解析 " << index + 1 << "/" << imported.nominations.size() << "\r" << std::flush;
    }
  }
  std::cout << "\n";
  return gal_year::finalizeAnalysis(std::move(resolutions), std::move(imported.fingerprint),
                                    std::move(imported.sheetName), imported.respondentCount,
                                    imported.nominations.size());
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
#endif
  try {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty() || flag(args, "--help") || flag(args, "-h")) {
      usage();
      return args.empty() ? 1 : 0;
    }
    const auto configPath = option(args, "--config");
    auto config = gal_year::loadConfig(configPath ? std::filesystem::path(*configPath)
                                                   : std::filesystem::path{});
    if (const auto mode = option(args, "--web-search")) {
      config.matching.webSearchMode = gal_year::parseWebSearchMode(*mode);
    }
    if (const auto url = option(args, "--searxng-url")) {
      config.matching.searxngUrl = *url;
    }
    if (flag(args, "--offline")) config.matching.enableOnlineFallback = false;

    if (args.size() >= 2 && args[0] == "db" && args[1] == "init") {
      if (!config.databaseConfigured()) throw std::runtime_error("请设置 MYSQL_USER 和 MYSQL_PASSWORD");
      gal_year::Database database(config.database);
      database.initialize(GAL_YEAR_MIGRATIONS_DIR);
      std::cout << "数据库 " << config.database.name << " 初始化完成\n";
      return 0;
    }

    if (args.size() >= 2 && args[0] == "db" &&
        (args[1] == "export" || args[1] == "import")) {
      if (!config.databaseConfigured()) throw std::runtime_error("请设置 MYSQL_USER 和 MYSQL_PASSWORD");
      const auto path = args[1] == "export" ? option(args, "--output") : option(args, "--input");
      if (!path) throw std::runtime_error("db " + args[1] + " 需要指定文件路径");
      gal_year::Database database(config.database);
      database.connect();
      if (args[1] == "export") {
        database.exportSnapshot(*path);
        std::cout << "数据库快照已导出: " << *path << "\n";
      } else {
        database.importSnapshot(*path);
        std::cout << "数据库快照已导入: " << *path << "\n";
      }
      return 0;
    }

    if (args.size() >= 2 && args[0] == "sync") {
      auto database = connectedDatabase(config, true);
      gal_year::SyncService sync(*database, config);
      if (args[1] == "vndb") {
        std::cout << "开始同步 VNDB\n";
        sync.syncVndb(flag(args, "--resume"), integerOption(args, "--max-pages"));
      } else if (args[1] == "bangumi") {
        const auto archiveValue = option(args, "--archive");
        const auto archive = archiveValue ? std::optional<std::filesystem::path>(*archiveValue)
                                          : std::nullopt;
        std::cout << "开始同步 Bangumi Archive\n";
        sync.syncBangumi(archive, integerOption(args, "--max-lines"));
      } else if (args[1] == "all") {
        sync.syncVndb(flag(args, "--resume"));
        sync.syncBangumi(std::nullopt);
      } else {
        throw std::runtime_error("未知同步源: " + args[1]);
      }
      return 0;
    }

    if (args[0] == "analyze") {
      const auto input = option(args, "--input");
      if (!input) throw std::runtime_error("analyze 需要 --input");
      auto output = option(args, "--output");
      if (!output) {
        const std::filesystem::path inputPath(*input);
        output = (inputPath.parent_path() / (inputPath.stem().string() + "-分析结果.xlsx")).string();
      }
      auto database = connectedDatabase(config, false);
      const auto sheet = option(args, "--sheet");
      auto imported = gal_year::importNominations(*input, sheet);
      std::cout << "识别到 " << imported.respondentCount << " 位提交者、"
                << imported.nominations.size() << " 个非空提名\n";
      auto result = analyzeImported(std::move(imported), database.get(), config);
      if (database) database->saveImport(result);
      gal_year::exportAnalysis(result, *output);
      std::cout << "输出完成: " << *output << "\n";
      return 0;
    }

    if (args.size() >= 2 && args[0] == "review" && args[1] == "import") {
      const auto file = option(args, "--file");
      if (!file) throw std::runtime_error("review import 需要 --file");
      auto database = connectedDatabase(config, true);
      const auto decisions = gal_year::importReviewWorkbook(*file);
      for (const auto& decision : decisions) database->saveReviewDecision(decision);
      std::cout << "已导入 " << decisions.size() << " 条人工决定\n";
      auto imported = gal_year::importEmbeddedNominations(*file);
      auto result = analyzeImported(std::move(imported), database.get(), config);
      database->saveImport(result);
      auto output = option(args, "--output");
      if (!output) {
        const std::filesystem::path inputPath(*file);
        output = (inputPath.parent_path() / (inputPath.stem().string() + "-final.xlsx")).string();
      }
      gal_year::exportAnalysis(result, *output);
      std::cout << "复核后统计已重新生成: " << *output << "\n";
      return 0;
    }

    usage();
    throw std::runtime_error("无法识别命令");
  } catch (const std::exception& error) {
    std::cerr << "错误: " << error.what() << "\n";
    return 2;
  }
}
