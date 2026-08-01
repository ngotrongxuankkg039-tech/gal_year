#include "gal_year/xlsx.hpp"

#include "gal_year/text.hpp"

#include <OpenXLSX.hpp>
#include <xlsxwriter.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <iomanip>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

namespace gal_year {
namespace {

std::string trimOuterWhitespace(std::string value) {
  std::size_t first = 0;
  while (first < value.size() &&
         std::isspace(static_cast<unsigned char>(value[first]))) ++first;
  std::size_t last = value.size();
  while (last > first &&
         std::isspace(static_cast<unsigned char>(value[last - 1]))) --last;
  return value.substr(first, last - first);
}

std::filesystem::path temporaryXlsxPath() {
  static std::atomic<unsigned long long> sequence{};
  const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         ("gal-year-" + std::to_string(tick) + "-" +
          std::to_string(sequence.fetch_add(1)) + ".xlsx");
}

class TemporaryWorkbookCopy {
 public:
  explicit TemporaryWorkbookCopy(const std::filesystem::path& source)
      : path_(temporaryXlsxPath()) {
    std::filesystem::copy_file(source, path_, std::filesystem::copy_options::overwrite_existing);
  }
  ~TemporaryWorkbookCopy() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }
  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

std::string cellText(const OpenXLSX::XLCell& cell) {
  switch (cell.value().type()) {
    case OpenXLSX::XLValueType::String:
      return trimOuterWhitespace(cell.value().get<std::string>());
    case OpenXLSX::XLValueType::Integer:
      return std::to_string(cell.value().get<std::int64_t>());
    case OpenXLSX::XLValueType::Float: {
      std::ostringstream output;
      output << cell.value().get<double>();
      return output.str();
    }
    case OpenXLSX::XLValueType::Boolean:
      return cell.value().get<bool>() ? "TRUE" : "FALSE";
    default:
      return {};
  }
}

std::string cellText(OpenXLSX::XLWorksheet& sheet, std::uint32_t row, std::uint16_t column) {
  return cellText(sheet.cell(OpenXLSX::XLCellReference(row, column)));
}

std::optional<int> parseYear(const std::string& value) {
  if (value.empty()) return std::nullopt;
  try {
    const auto year = std::stoi(value);
    if (year >= 1980 && year <= 2100) return year;
  } catch (...) {
  }
  return std::nullopt;
}

std::string isoNow() {
  const auto now = std::chrono::system_clock::now();
  const auto time = std::chrono::system_clock::to_time_t(now);
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &time);
#else
  localtime_r(&time, &local);
#endif
  std::ostringstream output;
  output << std::put_time(&local, "%Y-%m-%d %H:%M:%S");
  return output.str();
}

struct Formats {
  lxw_format* title{};
  lxw_format* header{};
  lxw_format* text{};
  lxw_format* wrapped{};
  lxw_format* integer{};
  lxw_format* percent{};
  lxw_format* confirmed{};
  lxw_format* warning{};
  lxw_format* editable{};
  lxw_format* note{};
};

Formats createFormats(lxw_workbook* workbook) {
  Formats formats;
  formats.title = workbook_add_format(workbook);
  format_set_font_name(formats.title, "Microsoft YaHei");
  format_set_font_size(formats.title, 18);
  format_set_bold(formats.title);
  format_set_font_color(formats.title, 0x16324F);

  formats.header = workbook_add_format(workbook);
  format_set_font_name(formats.header, "Microsoft YaHei");
  format_set_bold(formats.header);
  format_set_font_color(formats.header, LXW_COLOR_WHITE);
  format_set_bg_color(formats.header, 0x1F4E78);
  format_set_align(formats.header, LXW_ALIGN_CENTER);
  format_set_align(formats.header, LXW_ALIGN_VERTICAL_CENTER);
  format_set_bottom(formats.header, LXW_BORDER_MEDIUM);
  format_set_bottom_color(formats.header, 0x16324F);

  formats.text = workbook_add_format(workbook);
  format_set_font_name(formats.text, "Microsoft YaHei");
  format_set_align(formats.text, LXW_ALIGN_VERTICAL_TOP);

  formats.wrapped = workbook_add_format(workbook);
  format_set_font_name(formats.wrapped, "Microsoft YaHei");
  format_set_text_wrap(formats.wrapped);
  format_set_align(formats.wrapped, LXW_ALIGN_VERTICAL_TOP);

  formats.integer = workbook_add_format(workbook);
  format_set_font_name(formats.integer, "Microsoft YaHei");
  format_set_num_format(formats.integer, "#,##0");
  format_set_align(formats.integer, LXW_ALIGN_RIGHT);

  formats.percent = workbook_add_format(workbook);
  format_set_font_name(formats.percent, "Microsoft YaHei");
  format_set_num_format(formats.percent, "0.0%");
  format_set_align(formats.percent, LXW_ALIGN_RIGHT);

  formats.confirmed = workbook_add_format(workbook);
  format_set_font_name(formats.confirmed, "Microsoft YaHei");
  format_set_bg_color(formats.confirmed, 0xE2F0D9);

  formats.warning = workbook_add_format(workbook);
  format_set_font_name(formats.warning, "Microsoft YaHei");
  format_set_bg_color(formats.warning, 0xFFF2CC);
  format_set_text_wrap(formats.warning);

  formats.editable = workbook_add_format(workbook);
  format_set_font_name(formats.editable, "Microsoft YaHei");
  format_set_bg_color(formats.editable, 0xFFF2CC);
  format_set_border(formats.editable, LXW_BORDER_THIN);
  format_set_border_color(formats.editable, 0xD6B656);

  formats.note = workbook_add_format(workbook);
  format_set_font_name(formats.note, "Microsoft YaHei");
  format_set_font_color(formats.note, 0x666666);
  format_set_text_wrap(formats.note);
  return formats;
}

void setupSheet(lxw_worksheet* sheet) {
  worksheet_gridlines(sheet, LXW_HIDE_ALL_GRIDLINES);
  worksheet_set_default_row(sheet, 19, LXW_FALSE);
}

void writeHeader(lxw_worksheet* sheet, lxw_row_t row,
                 const std::vector<std::string>& headers, lxw_format* format) {
  for (lxw_col_t column = 0; column < headers.size(); ++column) {
    worksheet_write_string(sheet, row, column, headers[column].c_str(), format);
  }
  worksheet_set_row(sheet, row, 26, format);
}

std::string candidatesText(const Resolution& resolution) {
  std::ostringstream output;
  for (std::size_t index = 0; index < resolution.candidates.size(); ++index) {
    const auto& candidate = resolution.candidates[index];
    if (index) output << "\n";
    output << candidate.candidateId << " | " << candidate.characterName << " | "
           << candidate.workTitle << " | ";
    if (candidate.earliestYear) output << *candidate.earliestYear;
    else output << "年份未知";
    output << " | " << candidate.source << " | " << std::fixed << std::setprecision(2)
           << candidate.score;
    if (candidate.evidenceGrade != EvidenceGrade::None) {
      output << " | evidence=" << toString(candidate.evidenceGrade);
    }
    if (!candidate.reason.empty()) output << " | " << candidate.reason;
    if (!candidate.evidenceUrl.empty()) output << " | " << candidate.evidenceUrl;
  }
  return output.str();
}

}  // namespace

ImportedNominations importNominations(const std::filesystem::path& input,
                                      const std::optional<std::string>& requestedSheet) {
  if (!std::filesystem::exists(input)) {
    throw std::runtime_error("输入工作簿不存在: " + input.string());
  }
  OpenXLSX::XLDocument document;
  TemporaryWorkbookCopy readable(input);
  document.open(readable.path().string());
  const auto names = document.workbook().worksheetNames();
  if (names.empty()) throw std::runtime_error("工作簿不包含工作表");

  std::string sheetName;
  if (requestedSheet && !requestedSheet->empty()) {
    if (std::find(names.begin(), names.end(), *requestedSheet) == names.end()) {
      throw std::runtime_error("找不到指定工作表: " + *requestedSheet);
    }
    sheetName = *requestedSheet;
  } else {
    const auto found = std::find_if(names.begin(), names.end(), [](const std::string& name) {
      return name.find("收集结果") != std::string::npos;
    });
    sheetName = found == names.end() ? names.front() : *found;
  }

  auto sheet = document.workbook().worksheet(sheetName);
  const auto rows = sheet.rowCount();
  const auto columns = sheet.columnCount();
  std::optional<std::uint16_t> submitterColumn;
  struct NominationColumn {
    std::uint16_t column{};
    std::uint32_t slot{};
    bool primary{};
  };
  std::vector<NominationColumn> nominationColumns;

  for (std::uint16_t column = 1; column <= columns; ++column) {
    const auto header = normalizeText(cellText(sheet, 1, column));
    if (header.find("提交者") != std::string::npos) {
      submitterColumn = column;
      continue;
    }
    const bool primary = header.find("真爱角色提名") != std::string::npos;
    const bool regular = header.find("提名角色") != std::string::npos;
    if (!primary && !regular) continue;
    std::uint32_t slot = primary ? 1U : static_cast<std::uint32_t>(nominationColumns.size() + 1);
    if (!primary) {
      std::string digits;
      for (unsigned char ch : header) if (std::isdigit(ch)) digits.push_back(static_cast<char>(ch));
      if (!digits.empty()) slot = static_cast<std::uint32_t>(std::stoul(digits));
    }
    nominationColumns.push_back({column, slot, primary});
  }
  if (!submitterColumn) throw std::runtime_error("未识别到“提交者”列");
  if (nominationColumns.empty()) throw std::runtime_error("未识别到提名角色列");

  ImportedNominations imported;
  imported.fingerprint = sha256File(input);
  imported.sheetName = sheetName;
  for (std::uint32_t row = 2; row <= rows; ++row) {
    const auto submitter = cellText(sheet, row, *submitterColumn);
    bool hasNomination = false;
    for (const auto& definition : nominationColumns) {
      const auto raw = cellText(sheet, row, definition.column);
      if (raw.empty()) continue;
      hasNomination = true;
      Nomination nomination;
      nomination.workbookFingerprint = imported.fingerprint;
      nomination.sheetName = sheetName;
      nomination.row = row;
      nomination.column = definition.column;
      nomination.slot = definition.slot;
      nomination.submitter = submitter;
      nomination.rawText = raw;
      nomination.normalizedText = normalizeText(raw);
      nomination.primary = definition.primary;
      imported.nominations.push_back(std::move(nomination));
    }
    if (hasNomination) ++imported.respondentCount;
  }
  document.close();
  return imported;
}

void exportAnalysis(const AnalysisResult& result, const std::filesystem::path& output) {
  if (output.has_parent_path()) std::filesystem::create_directories(output.parent_path());
  const auto temporaryOutput = temporaryXlsxPath();
  lxw_workbook* workbook = workbook_new(temporaryOutput.string().c_str());
  if (!workbook) throw std::runtime_error("无法创建输出工作簿: " + output.string());
  const auto formats = createFormats(workbook);

  auto* yearly = workbook_add_worksheet(workbook, "年度统计");
  auto* details = workbook_add_worksheet(workbook, "标准化明细");
  auto* review = workbook_add_worksheet(workbook, "待确认");
  auto* anomalies = workbook_add_worksheet(workbook, "重复与异常");
  auto* notes = workbook_add_worksheet(workbook, "数据说明");
  for (auto* sheet : {yearly, details, review, anomalies, notes}) setupSheet(sheet);

  worksheet_merge_range(yearly, 0, 0, 0, 4, "萌战提名角色年度统计", formats.title);
  worksheet_write_string(yearly, 2, 0, "提交者数", formats.header);
  worksheet_write_number(yearly, 2, 1, static_cast<double>(result.respondentCount), formats.integer);
  worksheet_write_string(yearly, 2, 2, "非空提名单元格", formats.header);
  worksheet_write_number(yearly, 2, 3, static_cast<double>(result.nominationCellCount), formats.integer);
  worksheet_write_string(yearly, 3, 0, "确认且去重", formats.header);
  worksheet_write_number(yearly, 3, 1, static_cast<double>(result.confirmedCount), formats.integer);
  worksheet_write_string(yearly, 3, 2, "同提交者重复", formats.header);
  worksheet_write_number(yearly, 3, 3, static_cast<double>(result.duplicateCount), formats.integer);

  writeHeader(yearly, 5, {"发行年份", "提名次数", "去重角色数", "真爱提名次数", "总体确认率"},
              formats.header);
  lxw_row_t yearRow = 6;
  for (const auto& item : result.years) {
    worksheet_write_number(yearly, yearRow, 0, item.year, formats.integer);
    worksheet_write_number(yearly, yearRow, 1, static_cast<double>(item.nominations), formats.integer);
    worksheet_write_number(yearly, yearRow, 2, static_cast<double>(item.uniqueCharacters), formats.integer);
    worksheet_write_number(yearly, yearRow, 3, static_cast<double>(item.primaryNominations), formats.integer);
    worksheet_write_number(yearly, yearRow, 4, item.confirmationRate, formats.percent);
    ++yearRow;
  }
  worksheet_write_string(yearly, yearRow, 0, "合计", formats.header);
  double totalNominations = 0;
  double totalUnique = 0;
  double totalPrimary = 0;
  for (const auto& item : result.years) {
    totalNominations += static_cast<double>(item.nominations);
    totalUnique += static_cast<double>(item.uniqueCharacters);
    totalPrimary += static_cast<double>(item.primaryNominations);
  }
  const double totalRate = result.nominationCellCount == 0
                               ? 0.0
                               : static_cast<double>(result.confirmedCount) /
                                     static_cast<double>(result.nominationCellCount);
  if (yearRow > 6) {
    const auto first = 7U;
    const auto last = static_cast<unsigned>(yearRow);
    worksheet_write_formula_num(yearly, yearRow, 1,
                                ("=SUM(B" + std::to_string(first) + ":B" + std::to_string(last) + ")").c_str(),
                                formats.integer, totalNominations);
    worksheet_write_formula_num(yearly, yearRow, 2,
                                ("=SUM(C" + std::to_string(first) + ":C" + std::to_string(last) + ")").c_str(),
                                formats.integer, totalUnique);
    worksheet_write_formula_num(yearly, yearRow, 3,
                                ("=SUM(D" + std::to_string(first) + ":D" + std::to_string(last) + ")").c_str(),
                                formats.integer, totalPrimary);
  } else {
    worksheet_write_formula_num(yearly, yearRow, 1, "=0", formats.integer, 0);
    worksheet_write_formula_num(yearly, yearRow, 2, "=0", formats.integer, 0);
    worksheet_write_formula_num(yearly, yearRow, 3, "=0", formats.integer, 0);
  }
  worksheet_write_formula_num(yearly, yearRow, 4, "=IF(D3=0,0,B4/D3)", formats.percent,
                              totalRate);
  worksheet_freeze_panes(yearly, 6, 1);
  worksheet_autofilter(yearly, 5, 0, std::max<lxw_row_t>(5, yearRow - 1), 4);
  worksheet_set_column(yearly, 0, 0, 14, nullptr);
  worksheet_set_column(yearly, 1, 4, 18, nullptr);

  const std::vector<std::string> detailHeaders{
      "工作表", "原始行", "原始列", "提交者", "提名位次", "真爱提名", "原文", "规范化文本",
      "状态", "确认角色", "作品", "最早登场年份", "来源", "匹配分数", "证据", "去重标记", "工作簿指纹",
      "确认依据", "证据等级"};
  writeHeader(details, 0, detailHeaders, formats.header);
  lxw_row_t detailRow = 1;
  for (const auto& item : result.resolutions) {
    worksheet_write_string(details, detailRow, 0, item.nomination.sheetName.c_str(), formats.text);
    worksheet_write_number(details, detailRow, 1, item.nomination.row, formats.integer);
    worksheet_write_number(details, detailRow, 2, item.nomination.column, formats.integer);
    worksheet_write_string(details, detailRow, 3, item.nomination.submitter.c_str(), formats.text);
    worksheet_write_number(details, detailRow, 4, item.nomination.slot, formats.integer);
    worksheet_write_string(details, detailRow, 5, item.nomination.primary ? "是" : "否", formats.text);
    worksheet_write_string(details, detailRow, 6, item.nomination.rawText.c_str(), formats.wrapped);
    worksheet_write_string(details, detailRow, 7, item.nomination.normalizedText.c_str(), formats.wrapped);
    worksheet_write_string(details, detailRow, 8, std::string(toString(item.status)).c_str(),
                           item.status == ResolutionStatus::Confirmed ? formats.confirmed : formats.warning);
    if (item.selected) {
      worksheet_write_string(details, detailRow, 9, item.selected->characterName.c_str(), formats.text);
      worksheet_write_string(details, detailRow, 10, item.selected->workTitle.c_str(), formats.text);
      if (item.selected->earliestYear) worksheet_write_number(details, detailRow, 11, *item.selected->earliestYear, formats.integer);
      worksheet_write_string(details, detailRow, 12, item.selected->source.c_str(), formats.text);
      worksheet_write_number(details, detailRow, 13, item.selected->score, formats.percent);
      worksheet_write_string(details, detailRow, 14, item.selected->evidenceUrl.c_str(), formats.wrapped);
      worksheet_write_string(details, detailRow, 17, item.selected->reason.c_str(), formats.wrapped);
      worksheet_write_string(details, detailRow, 18,
                             std::string(toString(item.selected->evidenceGrade)).c_str(), formats.text);
    }
    worksheet_write_string(details, detailRow, 15, item.duplicateWithinSubmitter ? "同提交者重复，不计入统计" : "", formats.warning);
    worksheet_write_string(details, detailRow, 16, result.workbookFingerprint.c_str(), formats.text);
    ++detailRow;
  }
  worksheet_freeze_panes(details, 1, 6);
  worksheet_autofilter(details, 0, 0, std::max<lxw_row_t>(0, detailRow - 1), detailHeaders.size() - 1);
  worksheet_set_column(details, 0, 5, 13, nullptr);
  worksheet_set_column(details, 6, 7, 30, nullptr);
  worksheet_set_column(details, 8, 13, 18, nullptr);
  worksheet_set_column(details, 14, 15, 38, nullptr);
  worksheet_set_column(details, 16, 16, 18, nullptr);
  worksheet_set_column(details, 17, 17, 42, nullptr);
  worksheet_set_column(details, 18, 18, 20, nullptr);

  const std::vector<std::string> reviewHeaders{
      "workbook_fingerprint", "sheet_name", "row", "column", "submitter", "raw_text", "status",
      "conflict_reason", "candidates", "decision", "selected_candidate_id", "confirmed_character",
      "confirmed_work", "confirmed_year", "evidence_url", "save_scope"};
  writeHeader(review, 0, reviewHeaders, formats.header);
  lxw_row_t reviewRow = 1;
  for (const auto& item : result.resolutions) {
    if (item.status == ResolutionStatus::Confirmed || item.status == ResolutionStatus::Ignored) continue;
    worksheet_write_string(review, reviewRow, 0, result.workbookFingerprint.c_str(), formats.text);
    worksheet_write_string(review, reviewRow, 1, result.sheetName.c_str(), formats.text);
    worksheet_write_number(review, reviewRow, 2, item.nomination.row, formats.integer);
    worksheet_write_number(review, reviewRow, 3, item.nomination.column, formats.integer);
    worksheet_write_string(review, reviewRow, 4, item.nomination.submitter.c_str(), formats.text);
    worksheet_write_string(review, reviewRow, 5, item.nomination.rawText.c_str(), formats.wrapped);
    worksheet_write_string(review, reviewRow, 6, std::string(toString(item.status)).c_str(), formats.warning);
    worksheet_write_string(review, reviewRow, 7, item.reason.c_str(), formats.wrapped);
    const auto candidateText = candidatesText(item);
    worksheet_write_string(review, reviewRow, 8, candidateText.c_str(), formats.wrapped);
    for (lxw_col_t column = 9; column <= 15; ++column) worksheet_write_blank(review, reviewRow, column, formats.editable);
    ++reviewRow;
  }
  const char* decisionValues[] = {"accept", "manual", "ignore", nullptr};
  lxw_data_validation decisionValidation{};
  decisionValidation.validate = LXW_VALIDATION_TYPE_LIST;
  decisionValidation.value_list = decisionValues;
  decisionValidation.input_title = const_cast<char*>("复核决定");
  decisionValidation.input_message = const_cast<char*>("选择 accept、manual 或 ignore");
  const char* scopeValues[] = {"global_alias", "row_only", nullptr};
  lxw_data_validation scopeValidation{};
  scopeValidation.validate = LXW_VALIDATION_TYPE_LIST;
  scopeValidation.value_list = scopeValues;
  if (reviewRow > 1) {
    worksheet_data_validation_range(review, 1, 9, reviewRow - 1, 9, &decisionValidation);
    worksheet_data_validation_range(review, 1, 15, reviewRow - 1, 15, &scopeValidation);
  }
  worksheet_freeze_panes(review, 1, 5);
  worksheet_autofilter(review, 0, 0, std::max<lxw_row_t>(0, reviewRow - 1), reviewHeaders.size() - 1);
  worksheet_set_column(review, 0, 1, 24, nullptr);
  worksheet_set_column(review, 2, 4, 12, nullptr);
  worksheet_set_column(review, 5, 8, 34, nullptr);
  worksheet_set_column(review, 9, 15, 22, nullptr);

  writeHeader(anomalies, 0,
              {"工作表", "行", "列", "提交者", "原文", "异常类型", "说明"}, formats.header);
  lxw_row_t anomalyRow = 1;
  for (const auto& item : result.resolutions) {
    std::string type;
    std::string explanation;
    if (item.duplicateWithinSubmitter) {
      type = "同提交者重复";
      explanation = "保留明细，但不重复计入年度统计";
    } else if (item.status == ResolutionStatus::Ignored) {
      type = "人工忽略";
      explanation = item.reason;
    } else if (candidateSplits(item.nomination.rawText).size() >= 8) {
      type = "疑似一格多角色";
      explanation = "候选切分数量较多，请人工检查";
    } else {
      continue;
    }
    worksheet_write_string(anomalies, anomalyRow, 0, item.nomination.sheetName.c_str(), formats.text);
    worksheet_write_number(anomalies, anomalyRow, 1, item.nomination.row, formats.integer);
    worksheet_write_number(anomalies, anomalyRow, 2, item.nomination.column, formats.integer);
    worksheet_write_string(anomalies, anomalyRow, 3, item.nomination.submitter.c_str(), formats.text);
    worksheet_write_string(anomalies, anomalyRow, 4, item.nomination.rawText.c_str(), formats.wrapped);
    worksheet_write_string(anomalies, anomalyRow, 5, type.c_str(), formats.warning);
    worksheet_write_string(anomalies, anomalyRow, 6, explanation.c_str(), formats.wrapped);
    ++anomalyRow;
  }
  worksheet_freeze_panes(anomalies, 1, 4);
  worksheet_autofilter(anomalies, 0, 0, std::max<lxw_row_t>(0, anomalyRow - 1), 6);
  worksheet_set_column(anomalies, 0, 3, 14, nullptr);
  worksheet_set_column(anomalies, 4, 6, 36, nullptr);

  worksheet_merge_range(notes, 0, 0, 0, 3, "数据说明", formats.title);
  writeHeader(notes, 2, {"项目", "内容", "规则/来源", "备注"}, formats.header);
  const std::vector<std::array<std::string, 4>> info{{
      {"生成时间", isoNow(), "本机时间", ""},
      {"工作簿指纹", result.workbookFingerprint, "SHA-256", "用于行级例外隔离"},
      {"源工作表", result.sheetName, "输入工作簿", "源文件保持只读"},
      {"统计年份", "角色最早可信游戏/视觉小说登场年份", "VNDB + Bangumi Archive(type=4)", "输入作品只用于识别和消歧"},
      {"重复规则", "同提交者同一规范角色只计一次", "系统规则", "任一重复项为真爱列时，真爱计数为 1"},
      {"纳入状态", "仅 confirmed", "系统规则", "ambiguous、unresolved、年份未知进入待确认"},
      {"网页广搜", "默认本机 SearXNG 免费聚合；Tavily 仅显式启用", "目标网页后置证据过滤", "搜索引擎不计作证据；低相关度和屏蔽来源会被拒绝"},
      {"网页自动确认", "已登记权威或动态识别官网可单源；其他可信来源需双源一致", "角色 + 作品 + 年份", "动态官网也必须完整三元组；年份冲突或字段不完整进入待确认"},
      {"内容范围", "包含 R18 游戏条目", "同步规则", "动画、书籍和音乐不参与年份统计"},
      {"复核流程", "填写待确认黄色列后执行 review import", "人工复核", "全局别名冲突时降级为行级例外"},
  }};
  lxw_row_t noteRow = 3;
  for (const auto& row : info) {
    for (lxw_col_t column = 0; column < row.size(); ++column) {
      worksheet_write_string(notes, noteRow, column, row[column].c_str(), column == 0 ? formats.header : formats.wrapped);
    }
    ++noteRow;
  }
  worksheet_set_column(notes, 0, 0, 20, nullptr);
  worksheet_set_column(notes, 1, 3, 46, nullptr);

  const auto closeResult = workbook_close(workbook);
  if (closeResult != LXW_NO_ERROR) {
    std::error_code ignored;
    std::filesystem::remove(temporaryOutput, ignored);
    throw std::runtime_error(std::string("写入 XLSX 失败: ") + lxw_strerror(closeResult));
  }
  std::filesystem::copy_file(temporaryOutput, output,
                             std::filesystem::copy_options::overwrite_existing);
  std::filesystem::remove(temporaryOutput);
}

std::vector<ReviewDecision> importReviewWorkbook(const std::filesystem::path& input) {
  OpenXLSX::XLDocument document;
  TemporaryWorkbookCopy readable(input);
  document.open(readable.path().string());
  auto sheet = document.workbook().worksheet("待确认");
  std::map<std::string, std::uint16_t> columns;
  for (std::uint16_t column = 1; column <= sheet.columnCount(); ++column) {
    columns[normalizeText(cellText(sheet, 1, column))] = column;
  }
  const std::vector<std::string> required{"workbook_fingerprint", "sheet_name", "row", "column",
                                          "raw_text", "decision", "save_scope"};
  for (const auto& name : required) {
    if (!columns.contains(name)) throw std::runtime_error("复核表缺少列: " + name);
  }
  auto value = [&](std::uint32_t row, const std::string& name) -> std::string {
    const auto found = columns.find(name);
    return found == columns.end() ? std::string{} : cellText(sheet, row, found->second);
  };

  std::vector<ReviewDecision> decisions;
  for (std::uint32_t row = 2; row <= sheet.rowCount(); ++row) {
    const auto decisionValue = normalizeText(value(row, "decision"));
    if (decisionValue.empty()) continue;
    if (decisionValue != "accept" && decisionValue != "manual" && decisionValue != "ignore") {
      throw std::runtime_error("复核表第 " + std::to_string(row) + " 行 decision 无效");
    }
    ReviewDecision decision;
    decision.workbookFingerprint = value(row, "workbook_fingerprint");
    decision.sheetName = value(row, "sheet_name");
    decision.row = static_cast<std::uint32_t>(std::stoul(value(row, "row")));
    decision.column = static_cast<std::uint32_t>(std::stoul(value(row, "column")));
    decision.rawText = value(row, "raw_text");
    decision.decision = decisionValue;
    decision.candidateId = value(row, "selected_candidate_id");
    decision.characterName = value(row, "confirmed_character");
    decision.workTitle = value(row, "confirmed_work");
    decision.year = parseYear(value(row, "confirmed_year"));
    decision.evidenceUrl = value(row, "evidence_url");
    decision.saveScope = normalizeText(value(row, "save_scope"));
    if (decision.saveScope.empty()) decision.saveScope = "row_only";
    if (decision.saveScope != "row_only" && decision.saveScope != "global_alias") {
      throw std::runtime_error("复核表第 " + std::to_string(row) + " 行 save_scope 无效");
    }
    if (decision.decision == "accept" && !decision.candidateId.empty() &&
        (decision.characterName.empty() || decision.workTitle.empty() || !decision.year)) {
      std::istringstream candidateRows(value(row, "candidates"));
      std::string candidateRow;
      while (std::getline(candidateRows, candidateRow)) {
        std::vector<std::string> fields;
        std::size_t start = 0;
        while (true) {
          const auto separator = candidateRow.find(" | ", start);
          fields.push_back(candidateRow.substr(start, separator == std::string::npos
                                                          ? std::string::npos
                                                          : separator - start));
          if (separator == std::string::npos) break;
          start = separator + 3;
        }
        if (fields.size() >= 4 && fields[0] == decision.candidateId) {
          decision.characterName = fields[1];
          decision.workTitle = fields[2];
          decision.year = parseYear(fields[3]);
          break;
        }
      }
    }
    if (decision.decision != "ignore" &&
        (decision.characterName.empty() || decision.workTitle.empty() || !decision.year)) {
      throw std::runtime_error("复核表第 " + std::to_string(row) +
                               " 行缺少角色名、作品名或发行年份");
    }
    decisions.push_back(std::move(decision));
  }
  document.close();
  return decisions;
}

ImportedNominations importEmbeddedNominations(const std::filesystem::path& reviewWorkbook) {
  OpenXLSX::XLDocument document;
  TemporaryWorkbookCopy readable(reviewWorkbook);
  document.open(readable.path().string());
  auto sheet = document.workbook().worksheet("标准化明细");
  std::map<std::string, std::uint16_t> columns;
  for (std::uint16_t column = 1; column <= sheet.columnCount(); ++column) {
    columns[normalizeText(cellText(sheet, 1, column))] = column;
  }
  const std::vector<std::string> required{"工作表", "原始行", "原始列", "提交者", "提名位次",
                                          "真爱提名", "原文", "规范化文本", "工作簿指纹"};
  for (const auto& name : required) {
    if (!columns.contains(normalizeText(name))) {
      throw std::runtime_error("标准化明细缺少用于重算的列: " + name);
    }
  }
  auto value = [&](std::uint32_t row, const std::string& name) {
    return cellText(sheet, row, columns.at(normalizeText(name)));
  };
  ImportedNominations imported;
  std::set<std::string> submitters;
  for (std::uint32_t row = 2; row <= sheet.rowCount(); ++row) {
    const auto raw = value(row, "原文");
    if (raw.empty()) continue;
    Nomination nomination;
    nomination.workbookFingerprint = value(row, "工作簿指纹");
    nomination.sheetName = value(row, "工作表");
    nomination.row = static_cast<std::uint32_t>(std::stoul(value(row, "原始行")));
    nomination.column = static_cast<std::uint32_t>(std::stoul(value(row, "原始列")));
    nomination.submitter = value(row, "提交者");
    nomination.slot = static_cast<std::uint32_t>(std::stoul(value(row, "提名位次")));
    nomination.primary = value(row, "真爱提名") == "是";
    nomination.rawText = raw;
    nomination.normalizedText = value(row, "规范化文本");
    if (nomination.normalizedText.empty()) nomination.normalizedText = normalizeText(raw);
    if (imported.fingerprint.empty()) imported.fingerprint = nomination.workbookFingerprint;
    if (imported.sheetName.empty()) imported.sheetName = nomination.sheetName;
    submitters.insert(nomination.submitter);
    imported.nominations.push_back(std::move(nomination));
  }
  imported.respondentCount = submitters.size();
  document.close();
  return imported;
}

}  // namespace gal_year
