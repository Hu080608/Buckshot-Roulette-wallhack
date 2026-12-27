#pragma once

#include "process_memory.hpp"
#include "sequence.hpp"

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace br {

enum class FeedStatus {
    WaitingForGame,   // no matching process yet
    Denied,           // OpenProcess was rejected (permission/integrity mismatch)
    Searching,        // attached, but no safe unique queue found yet
    Ready,            // shells are the current firing order of the active magazine
    Empty,            // host authoritative queue cleared; waiting for next load
};

struct FeedSnapshot {
    uint64_t revision = 0;
    FeedStatus status = FeedStatus::WaitingForGame;
    DWORD pid = 0;
    uint64_t array_address = 0;
    std::vector<Shell> shells;
    std::string detail; // English diagnostic; the overlay shows localized text
};

struct EngineOptions {
    DWORD forced_pid = 0;   // 0 => auto-detect "Buckshot Roulette.exe"
    int poll_interval_ms = 50;
    int scan_interval_ms = 300;
};

// Owns one background reader thread. It never writes to the game process.
// Only ReadProcessMemory / VirtualQueryEx are called on the target HANDLE.
class RadarEngine {
public:
    explicit RadarEngine(EngineOptions options);
    ~RadarEngine();
    RadarEngine(const RadarEngine&) = delete;
    RadarEngine& operator=(const RadarEngine&) = delete;

    void start();
    void stop();
    FeedSnapshot snapshot() const;
    // UI-thread safe. Wakes an idle poll immediately and forces the worker to
    // discard its cached tracking state and take a fresh memory snapshot.
    void request_refresh();

private:
    void run();
    void publish(FeedStatus status, std::vector<Shell> shells, uint64_t address,
                 const std::string& detail, bool force = false);
    bool sleep_interruptible(int milliseconds) const;

    EngineOptions options_;
    mutable std::mutex mu_;
    FeedSnapshot snapshot_;
    DWORD active_pid_ = 0; // guarded by mu_; copied into FeedSnapshot by publish()
    std::atomic<bool> running_{false};
    std::atomic<bool> refresh_requested_{false};
    std::thread worker_;
};

const char* feed_status_name(FeedStatus status);

} // namespace br
