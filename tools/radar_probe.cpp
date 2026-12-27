// Console diagnostic companion. It uses the exact production reader/engine,
// but prints snapshots instead of drawing the overlay. Useful for automated
// validation and for porting the scanner to a new game build.
#include "log.hpp"
#include "radar_engine.hpp"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace {
std::string pattern(const std::vector<br::Shell>& shells) {
    return br::shell_pattern(shells);
}
}

int main(int argc, char** argv) {
    br::EngineOptions options;
    double seconds = 0.0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--pid" && i + 1 < argc) options.forced_pid = static_cast<DWORD>(std::strtoul(argv[++i], nullptr, 0));
        else if (arg == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
        else {
            std::printf("usage: radar_probe [--pid PID] [--seconds N]\n");
            return 2;
        }
    }
    br::init_log_file();
    br::RadarEngine engine(options);
    engine.start();
    const auto started = std::chrono::steady_clock::now();
    uint64_t seen = 0;
    for (;;) {
        const br::FeedSnapshot s = engine.snapshot();
        if (s.revision != seen) {
            seen = s.revision;
            std::printf("rev=%llu status=%s pid=%lu addr=0x%llX pattern=%s detail=%s\n",
                        static_cast<unsigned long long>(s.revision), br::feed_status_name(s.status),
                        static_cast<unsigned long>(s.pid), static_cast<unsigned long long>(s.array_address),
                        pattern(s.shells).c_str(), s.detail.c_str());
            std::fflush(stdout);
        }
        if (seconds > 0.0) {
            const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            if (elapsed >= seconds) break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    engine.stop();
    br::close_log();
    return 0;
}
