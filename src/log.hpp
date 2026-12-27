#pragma once

#include <string>

namespace br {

bool init_log_file();                 // <exe dir>/logs/BuckshotRadar.log, UTF-8
void close_log();
std::wstring log_file_path();
void log_line(const char* level, const std::string& message);

} // namespace br

#define BR_INFO(msg)  ::br::log_line("INFO",  (msg))
#define BR_WARN(msg)  ::br::log_line("WARN",  (msg))
#define BR_ERROR(msg) ::br::log_line("ERROR", (msg))
