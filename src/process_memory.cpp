#include "process_memory.hpp"

#include <tlhelp32.h>

#include <cstring>

namespace br {

std::string wide_to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring executable_path() {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return buf;
}

std::wstring executable_dir() {
    const std::wstring p = executable_path();
    const size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

bool enable_debug_privilege(DWORD& last_error) {
    last_error = ERROR_SUCCESS;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        last_error = GetLastError();
        return false;
    }
    LUID luid{};
    if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
        last_error = GetLastError();
        CloseHandle(token);
        return false;
    }
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Luid = luid;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    SetLastError(ERROR_SUCCESS);
    const BOOL ok = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    last_error = GetLastError();
    CloseHandle(token);
    return ok && last_error == ERROR_SUCCESS;
}

namespace {

BOOL CALLBACK find_game_window(HWND window, LPARAM result) {
    wchar_t title[128]{};
    if (GetWindowTextW(window, title, static_cast<int>(sizeof(title) / sizeof(title[0]))) <= 0 ||
        wcscmp(title, L"Buckshot Roulette") != 0) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return TRUE;
    // A window title alone is only a hint: confirm the executable when the
    // process can be queried. Keeping the hint if that query is denied makes
    // discovery work in restricted launchers too; ProcessMemory::open still
    // has to be granted read access afterwards.
    const std::wstring path = process_image_path(pid);
    if (!path.empty()) {
        const size_t slash = path.find_last_of(L"\\/");
        const std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
        if (_wcsicmp(name.c_str(), L"Buckshot Roulette.exe") != 0) return TRUE;
    }
    *reinterpret_cast<DWORD*>(result) = pid;
    return FALSE;
}

}

DWORD find_game_process() {
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD found = 0;
    if (Process32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"Buckshot Roulette.exe") == 0) {
                found = entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    if (found == 0) {
        // Some launchers/jobs expose a filtered process list to child
        // processes. The game window is still on the desktop, so resolve its
        // owning PID there instead of permanently waiting for a Toolhelp hit.
        EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&found));
    }
    return found;
}

std::wstring process_image_path(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    const BOOL ok = QueryFullProcessImageNameW(h, 0, path.data(), &size);
    CloseHandle(h);
    if (!ok) return {};
    path.resize(size);
    return path;
}

ProcessMemory::~ProcessMemory() {
    close();
}

void ProcessMemory::close() {
    if (handle_) {
        CloseHandle(handle_);
        handle_ = nullptr;
    }
    pid_ = 0;
    image_path_.clear();
}

bool ProcessMemory::open(DWORD pid, DWORD& last_error) {
    close();
    last_error = ERROR_SUCCESS;
    if (pid == 0) {
        last_error = ERROR_INVALID_PARAMETER;
        return false;
    }
    const DWORD access = PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION |
                         PROCESS_VM_READ | SYNCHRONIZE;
    HANDLE h = OpenProcess(access, FALSE, pid);
    if (!h) {
        last_error = GetLastError();
        return false;
    }
    handle_ = h;
    pid_ = pid;
    image_path_ = process_image_path(pid);
    return true;
}

bool ProcessMemory::alive() const {
    if (!handle_) return false;
    return WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT;
}

std::vector<ReadableRegion> ProcessMemory::readable_regions() const {
    std::vector<ReadableRegion> out;
    if (!handle_) return out;
    constexpr uint64_t kUserTop = 0x7FFFFFFFFFFFull;
    MEMORY_BASIC_INFORMATION mbi{};
    uint64_t address = 0;
    while (address < kUserTop) {
        const SIZE_T q = VirtualQueryEx(handle_, reinterpret_cast<const void*>(address), &mbi, sizeof(mbi));
        if (q == 0) break;
        const uint64_t base = reinterpret_cast<uint64_t>(mbi.BaseAddress);
        const uint64_t next = base + mbi.RegionSize;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE) {
            const DWORD protect = mbi.Protect & 0xFF;
            const bool readable = protect == PAGE_READONLY || protect == PAGE_READWRITE ||
                                  protect == PAGE_WRITECOPY || protect == PAGE_EXECUTE_READ ||
                                  protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY;
            const bool blocked = (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0;
            // The managed game heap is MEM_PRIVATE. Skipping images/maps cuts
            // out shared libraries and the PE image; all bullet Variants and
            // their UTF-32 String objects live in the private regions.
            if (readable && !blocked && mbi.RegionSize >= kVariantStride)
                out.push_back({base, static_cast<size_t>(mbi.RegionSize)});
        }
        if (next <= address) break;
        address = next;
    }
    return out;
}

bool ProcessMemory::read_memory(uint64_t address, void* out, size_t bytes) const {
    if (!handle_ || bytes == 0) return false;
    SIZE_T got = 0;
    return ReadProcessMemory(handle_, reinterpret_cast<const void*>(address), out, bytes, &got) != FALSE && got == bytes;
}

} // namespace br
