# gal-year

`gal-year` 是一个以 C++20 为核心的萌战提名角色年份统计命令行程序。它直接读取问卷导出的 XLSX，优先使用 MySQL 中的 VNDB 与 Bangumi 游戏数据完成角色—作品消歧，并将确认结果、年度统计与人工复核表写入新的 XLSX。

## 功能

- 自动选择名称包含“收集结果”的工作表；识别“真爱角色提名”“提名角色2…7”“提交者”列。
- 保留源文件指纹、原始坐标、原文与规范化文本。
- 依次使用人工例外、全局别名、本地精确关系、可信搜索证据。
- 始终采用角色在游戏/视觉小说中的最早可信登场年份；提交文本中的作品只用于识别与消歧。
- 同一提交者重复提名同一规范角色只计一次，并保留异常记录。
- 输出 `年度统计`、`标准化明细`、`待确认`、`重复与异常`、`数据说明` 五张表。
- 复核表回读后自动保存决定并重新生成 `-final.xlsx`。

## 构建（Windows / MSVC）

要求：CMake 3.24+、Visual Studio C++ 工具链、MySQL 8、MySQL Connector/C++ 9.x。首次配置会用 CMake FetchContent 拉取 OpenXLSX、libxlsxwriter、libcurl、nlohmann/json、utf8proc 和 Catch2。

在 “x64 Native Tools Command Prompt for VS 2026” 中执行：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

也可以使用 Visual Studio 多配置生成器；此时构建与测试命令需增加 `--config Release` / `-C Release`。

如果 Connector/C++ 安装目录不同：

```powershell
cmake -S . -B build -DMYSQL_CONCPP_ROOT="D:/path/to/mysql-connector-c++"
```

## 配置与密钥

复制 `config.example.json` 为 `config.json` 可配置主机、端口、库名和匹配阈值。密码和 API Token 只从环境变量读取：

```powershell
$env:MYSQL_USER="root"
$env:MYSQL_PASSWORD="your-password"
$env:MYSQL_DATABASE="gal_character_year"
$env:TAVILY_API_KEY="optional，仅 hybrid/tavily 模式使用"
$env:SEARXNG_URL="http://127.0.0.1:8080"
```

支持的变量还有 `MYSQL_HOST`、`MYSQL_PORT`、`BANGUMI_ACCESS_TOKEN`、`GAL_YEAR_DATA_DIR`。本机 SearXNG 默认地址为 `http://127.0.0.1:8080`，也可在配置文件中设置 `matching.searxng_url`，或用 `--searxng-url` 临时覆盖。CMake 会自动写入 MySQL Connector/C++ 的认证插件目录；如果移动了 Connector 安装位置，可用 `MYSQL_PLUGIN_DIR` 指向其 `lib64/plugin` 目录。Windows Schannel 无法建立 TLS 时，GET、下载以及 VNDB/Tavily 的 JSON POST 都会自动尝试 `C:/msys64/ucrt64/bin/curl.exe`；也可用 `GAL_YEAR_CURL` 指定其他使用 OpenSSL 的 curl。JSON 请求头与正文通过自动清理的临时文件传递，不会出现在外部 curl 的命令行或日志中。程序不会把密钥写进仓库或结果工作簿。

## 使用

```powershell
# 启动只监听本机 8080 端口的免费聚合搜索
docker compose -f deploy/searxng/compose.yaml up -d

build-ninja/gal-year.exe db init
build-ninja/gal-year.exe sync bangumi

# 导出基础数据快照（分发给其他使用者，无需再次下载 Bangumi/VNDB）
build-ninja/gal-year.exe db export --output bangumi-vndb-snapshot.sql

# 接收方初始化 MySQL 后导入快照；之后直接 analyze，缺失条目才在线补充
build-ninja/gal-year.exe db init
build-ninja/gal-year.exe db import --input bangumi-vndb-snapshot.sql
build-ninja/gal-year.exe sync vndb --resume
build-ninja/gal-year.exe analyze --input "C:/path/收集结果.xlsx" --output "C:/path/分析结果.xlsx"
# 显式允许付费兜底；默认 free 模式不会调用 Tavily
build-ninja/gal-year.exe analyze --web-search hybrid --input "C:/path/收集结果.xlsx" --output "C:/path/分析结果.xlsx"
build-ninja/gal-year.exe review import --file "C:/path/人工复核后的分析结果.xlsx"
```

默认 `web_search_mode=free`，会先使用本机 SearXNG 聚合多个公开搜索引擎，再按需使用
VNDB、Bangumi、Wikidata/Wikipedia 与萌娘百科的公开接口，不需要 API Key，也不会调用
Tavily。同一次分析会缓存重复查询，SearXNG 不可用时只警告一次并继续其他免费来源。
`--web-search hybrid` 会在免费来源仍未解决时
最多调用一次 Tavily；`--web-search tavily` 直接使用 Tavily。即使设置了 `TAVILY_API_KEY`，
free 模式也不会产生 Tavily 请求。验收导入或无网络环境可在 `analyze` 后加 `--offline`，
此时未命中本地库的条目直接进入 `待确认`，不会发起任何网络请求。

分析阶段的免费请求默认 12 秒超时且不重试，避免单个网站长时间阻塞；可通过
`matching.free_request_timeout_seconds` 调整。超时只影响当前来源，条目仍会进入后续
来源或待确认，不影响基础库同步和文件下载。

可用下面的命令检查本机搜索是否正常；返回 JSON 且 `results` 非空即表示服务可用：

```powershell
Invoke-RestMethod "http://127.0.0.1:8080/search?q=Fate%20Saber&format=json&language=all&safesearch=0"
```

`sync vndb --max-pages N` 可用于测试分页与断点；它不会激活不完整 generation，之后使用 `--resume` 继续。`sync bangumi --max-lines N` 仅用于受限验证，也不会切换活动 generation。

### 人工复核

在 `待确认` 表黄色列填写：

- `decision`: `accept`、`manual` 或 `ignore`
- `selected_candidate_id`
- `confirmed_character`、`confirmed_work`、`confirmed_year`
- `evidence_url`
- `save_scope`: `global_alias` 或 `row_only`

执行 `review import` 后，程序保存审核日志与别名/行级例外，并从工作簿内嵌的原始明细重新匹配，默认生成 `<原文件名>-final.xlsx`。全局别名发生目标冲突时不会覆盖旧映射，而会自动降级为当前工作簿的行级例外。

## 数据源规则

- Bangumi Archive 仅导入 `type=4` 游戏；包含 NSFW/R18 条目。
- VNDB 使用 Kana API 同步 VN、角色、别名、关系及特定 release 日期。
- VNDB 关系带特定 release 时优先用该 release 年份，否则回退到 VN 初始发行年份。
- 免费模式先通过本机 SearXNG 做一次全网召回，再按需查询无需密钥的结构化/公开接口；
  搜索引擎仅提供目标网页，不作为证据来源。Tavily 仅在显式选择 hybrid 或 tavily 模式时启用。
  已登记的权威域名单页可确认；动态识别的官网也可单页确认（仅网页补库时必须明确角色、作品与年份）；已登记可信社区仍需第二个独立可信家族佐证。
  营销、返利、广告、社交和未识别社区只保留审计记录，不形成候选；不再使用普通全网网页凑数确认。
  同一来源家族、子域名和重复 URL 不重复计数。基础库候选确认后仍采用 VNDB/Bangumi 的最早登场年份；
  仅网页补充的候选必须同时确认角色、作品和一致的原始发行年份。年份冲突或字段不完整的结果只进入人工复核。

Bangumi Archive 每周更新，完整压缩包较大；同步时会校验 `latest.json` 提供的 SHA-256。全量同步写入新 generation，只有完整成功才切换活动版本。
