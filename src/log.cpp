#include "log.hpp"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace {
std::mutex g_mu;
std::ofstream g_file;
std::wstring g_path;
}

namespace br {

std::wstring log_file_path() {
    return g_path;
}

bool init_log_file() {
    std::lock_guard<std::mutex> lock(g_mu);
    wchar_t exe[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    std::filesystem::path dir = std::filesystem::path(exe).parent_path() / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    g_path = (dir / L"BuckshotRadar.log").wstring();
    // Keep one previous run. This is deliberately tiny: a single-player match
    // should not produce a multi-hundred-megabyte log.
    std::error_code ec2;
    const auto file = dir / L"BuckshotRadar.log";
    if (std::filesystem::exists(file, ec2) && std::filesystem::file_size(file, ec2) > 4u * 1024u * 1024u) {
        std::filesystem::remove(dir / L"BuckshotRadar.prev.log", ec2);
        std::filesystem::rename(file, dir / L"BuckshotRadar.prev.log", ec2);
    }
    g_file.open(std::filesystem::path(g_path), std::ios::out | std::ios::app | std::ios::binary);
    return g_file.good();
}

void close_log() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_file.is_open()) {
        g_file.flush();
        g_file.close();
    }
}

void log_line(const char* level, const std::string& message) {
    std::lock_guard<std::mutex> lock(g_mu);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char ts[64]{};
    std::snprintf(ts, sizeof(ts), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    if (g_file.is_open()) {
        g_file << ts << " [" << level << "] " << message << "\n";
        g_file.flush(); // A crash must not hide the last meaningful line.
    }
}

} // namespace br
