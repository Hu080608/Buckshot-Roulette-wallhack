#pragma once

#include "sequence.hpp"

#include <windows.h>
#include <string>
#include <vector>

namespace br {

std::string wide_to_utf8(const std::wstring& text);
std::wstring executable_dir();
std::wstring executable_path();

// Administrator context is mandatory for supported use. SE_DEBUG_NAME is tried
// first, best-effort, to inspect processes owned by other elevated accounts;
// its result (including ERROR_NOT_ALL_ASSIGNED=1300) is logged.
bool enable_debug_privilege(DWORD& last_error);

// Finds the Steam build by executable name, never by a hardcoded PID.
DWORD find_game_process();
std::wstring process_image_path(DWORD pid);

class ProcessMemory final : public MemorySource {
public:
    ProcessMemory() = default;
    ~ProcessMemory() override;
    ProcessMemory(const ProcessMemory&) = delete;
    ProcessMemory& operator=(const ProcessMemory&) = delete;

    bool open(DWORD pid, DWORD& last_error);
    void close();
    bool is_open() const { return handle_ != nullptr; }
    bool alive() const;
    DWORD pid() const { return pid_; }
    const std::wstring& image_path() const { return image_path_; }

    std::vector<ReadableRegion> readable_regions() const override;
    bool read_memory(uint64_t address, void* out, size_t bytes) const override;

private:
    HANDLE handle_ = nullptr;
    DWORD pid_ = 0;
    std::wstring image_path_;
};

} // namespace br
