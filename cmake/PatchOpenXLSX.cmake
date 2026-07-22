set(sheet_header "${OPENXLSX_SOURCE_DIR}/OpenXLSX/headers/XLSheet.hpp")
file(READ "${sheet_header}" sheet_source)
string(REPLACE "query.template setParam(\"sheetID\", relationshipID());"
               "query.setParam(\"sheetID\", relationshipID());"
               sheet_source "${sheet_source}")
file(WRITE "${sheet_header}" "${sheet_source}")
