#include "radar_engine.hpp"

#include "log.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace br {
namespace {

std::string error_text(DWORD code) {
    if (code == 0) return "OK";
    wchar_t* wide = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                       FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<wchar_t*>(&wide), 0, nullptr);
    std::string out;
    if (n && wide) {
        out = wide_to_utf8(std::wstring(wide, n));
        while (!out.empty() && (out.back() == '\r' || out.back() == '\n' || out.back() == ' ')) out.pop_back();
        LocalFree(wide);
    }
    char codebuf[32]{};
    std::snprintf(codebuf, sizeof(codebuf), " (Win32=%lu)", static_cast<unsigned long>(code));
    return out + codebuf;
}

struct CandidateWatch {
    uint64_t address = 0;
    std::vector<Shell> signature;
};

struct BaselineWatch {
    uint64_t address = 0;
    std::vector<Shell> signature;
};

struct Tracking {
    bool active = false;
    bool ambiguous = false;
    bool single_player = false;
    uint64_t address = 0;
    std::vector<CandidateWatch> watches;
};

} // namespace

const char* feed_status_name(FeedStatus status) {
    switch (status) {
        case FeedStatus::WaitingForGame: return "waiting-for-game";
        case FeedStatus::Denied: return "access-denied";
        case FeedStatus::Searching: return "searching";
        case FeedStatus::Ready: return "ready";
        case FeedStatus::Empty: return "empty";
    }
    return "unknown";
}

RadarEngine::RadarEngine(EngineOptions options) : options_(options) {}

RadarEngine::~RadarEngine() {
    stop();
}

void RadarEngine::start() {
    if (running_.exchange(true)) return;
    worker_ = std::thread(&RadarEngine::run, this);
}

void RadarEngine::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) worker_.join();
}

FeedSnapshot RadarEngine::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    return snapshot_;
}

void RadarEngine::request_refresh() {
    refresh_requested_.store(true, std::memory_order_release);
}

bool RadarEngine::sleep_interruptible(int milliseconds) const {
    int left = milliseconds;
    // Five-millisecond slices plus the refresh flag make the manual button and
    // Q wake the worker promptly, without shortening the normal poll interval.
    while (left > 0 && running_.load() && !refresh_requested_.load(std::memory_order_acquire)) {
        const int part = std::min(left, 5);
        std::this_thread::sleep_for(std::chrono::milliseconds(part));
        left -= part;
    }
    return running_.load();
}

void RadarEngine::publish(FeedStatus status, std::vector<Shell> shells, uint64_t address,
                          const std::string& detail, bool force) {
    std::lock_guard<std::mutex> lock(mu_);
    const bool changed = force || snapshot_.status != status || snapshot_.pid != active_pid_ ||
                         snapshot_.array_address != address || snapshot_.shells != shells || snapshot_.detail != detail;
    if (!changed) return;
    snapshot_.revision++;
    snapshot_.status = status;
    snapshot_.pid = active_pid_;
    snapshot_.array_address = address;
    snapshot_.shells = std::move(shells);
    snapshot_.detail = detail;
}

void RadarEngine::run() {
    ProcessMemory process;
    Tracking tracking;
    std::vector<Shell> last_pattern;
    // Set only when a still non-empty queue vanished from its old address,
    // which means Godot relocated it. The next full scan uses this remainder.
    std::vector<Shell> expected_hint;
    // All validated one-Variant runs seen by the most recent full scan. Kept
    // across tracking reset so a relocated final shell can be told apart from
    // scalar lookalikes by "new address (or changed value) since last scan".
    std::unordered_map<uint64_t, Shell> last_singleton_snapshot;
    // While an empty magazine is waiting for the next LoadShotgun, do not
    // rescan 1.5 GB every few seconds. Poll the stable public replicas by
    // address (three 50-150 byte reads) and rescan as soon as that landmark
    // changes: a new load replaces its sorted arrays.
    bool idle_watching = false;
    std::vector<BaselineWatch> idle_baseline;
    // Process-local worker state lives on this stack; publish() only copies
    // plain values into the shared snapshot.
    int last_log_kind = -1;
    std::chrono::steady_clock::time_point last_log_time = std::chrono::steady_clock::now();
    // Single-player campaign. It has a different lifetime than the host's
    // multiplayer dictionary: ShellSpawner keeps two CowData-backed arrays
    // and remove_at(0) relocates the consumed one. These variables belong
    // only to this reader thread.
    bool sp_mode = false;
    bool sp_pending = false;
    uint64_t sp_pending_address = 0;
    std::vector<Shell> sp_pending_signature;
    std::chrono::steady_clock::time_point sp_pending_since{};
    uint64_t sp_temp_address = 0;
    std::vector<Shell> sp_temp_signature;

    auto throttled = [&](int kind, const std::string& msg) {
        const auto now = std::chrono::steady_clock::now();
        if (kind != last_log_kind || now - last_log_time > std::chrono::seconds(5)) {
            BR_WARN(msg);
            last_log_kind = kind;
            last_log_time = now;
        }
    };
    try {
        while (running_.load()) {
            if (refresh_requested_.exchange(false, std::memory_order_acq_rel)) {
                // Deliberately forget the current candidate. Re-reading it
                // would only repeat what the user already sees; the button
                // means "look at process memory again from scratch".
                tracking = {};
                last_pattern.clear();
                expected_hint.clear();
                last_singleton_snapshot.clear();
                idle_watching = false;
                idle_baseline.clear();
                sp_pending = false;
                publish(FeedStatus::Searching, {}, 0, "manual refresh requested; scanning now");
                BR_INFO("Manual refresh accepted; starting a fresh full scan now.");
            }
            if (!process.is_open()) {
                tracking = {};
                last_pattern.clear();
                last_singleton_snapshot.clear();
                idle_watching = false;
                idle_baseline.clear();
                sp_mode = false;
                sp_pending = false;
                const DWORD pid = options_.forced_pid ? options_.forced_pid : find_game_process();
                if (pid == 0) {
                    publish(FeedStatus::WaitingForGame, {}, 0, "Buckshot Roulette.exe not running");
                    throttled(1, "Waiting for 'Buckshot Roulette.exe' (Steam build). Start the game; attach is automatic.");
                    sleep_interruptible(400);
                    continue;
                }
                DWORD err = 0;
                DWORD priv_err = 0;
                enable_debug_privilege(priv_err);
                if (!process.open(pid, err)) {
                    active_pid_ = pid;
                    if (err == ERROR_ACCESS_DENIED) {
                        publish(FeedStatus::Denied, {}, 0, "OpenProcess denied, Win32=" + std::to_string(err));
                        throttled(2, "OpenProcess(PID " + std::to_string(pid) + ") denied: " + error_text(err) +
                                         ". Administrator privileges are required. Close this instance, right-click BuckshotRadar.exe and choose 'Run as administrator'.");
                    } else {
                        publish(FeedStatus::WaitingForGame, {}, 0, "OpenProcess failed, Win32=" + std::to_string(err));
                        throttled(3, "OpenProcess(PID " + std::to_string(pid) + ") failed: " + error_text(err));
                    }
                    sleep_interruptible(700);
                    continue;
                }
                const std::string exe_utf8 = wide_to_utf8(process.image_path());
                std::string line = "Attached read-only to PID " + std::to_string(pid) + " | image=" +
                                   (exe_utf8.empty() ? "<unknown>" : exe_utf8);
                if (priv_err == ERROR_NOT_ALL_ASSIGNED) line += " | SeDebugPrivilege not assigned; Administrator context is still required by policy";
                else if (priv_err != 0) line += " | SeDebugPrivilege failed Win32=" + std::to_string(priv_err);
                else line += " | SeDebugPrivilege enabled";
                BR_INFO(line);
                last_log_kind = -1;
                last_log_time = std::chrono::steady_clock::now();
            }

            if (!process.alive()) {
                BR_WARN("Game process " + std::to_string(process.pid()) + " exited; clearing stale overlay data and waiting for relaunch.");
                active_pid_ = 0;
                process.close();
                tracking = {};
                last_pattern.clear();
                last_singleton_snapshot.clear();
                idle_watching = false;
                idle_baseline.clear();
                sp_mode = false;
                sp_pending = false;
                publish(FeedStatus::WaitingForGame, {}, 0, "game process exited", true);
                continue;
            }

            if (idle_watching) {
                bool changed = false;
                for (const BaselineWatch& watch : idle_baseline) {
                    bool same = false;
                    if (sp_mode) {
                        const BackedDecodedRun d = decode_backed_array_at(process, watch.address, kMaxPlausibleQueue);
                        same = d.header_ok && d.shells == watch.signature;
                    } else {
                        const DecodedRun d = decode_run_at(process, watch.address, kMaxPlausibleQueue);
                        same = d.address_ok && d.shells == watch.signature;
                    }
                    if (!same) {
                        changed = true;
                        break;
                    }
                }
                if (!changed) {
                    if (!sleep_interruptible(options_.poll_interval_ms)) break;
                    continue;
                }
                idle_watching = false;
                idle_baseline.clear();
                BR_INFO(sp_mode ? "Single-player ShellSpawner array changed; rescanning for newly loaded shells."
                                : "Public replica landmark changed; rescanning for a newly loaded magazine.");
            }

            if (!tracking.active) {
                const FullScan scan = scan_for_array_runs(process);
                if (!running_.load()) break;
                if (refresh_requested_.exchange(false, std::memory_order_acq_rel)) {
                    // The scan may have observed pages from before the click.
                    // Never publish a potentially older snapshot after an
                    // explicit refresh: immediately take a new one instead.
                    tracking = {};
                    last_pattern.clear();
                    expected_hint.clear();
                    last_singleton_snapshot.clear();
                    publish(FeedStatus::Searching, {}, 0, "manual refresh requested; scanning now");
                    BR_INFO("Manual refresh arrived during a scan; discarding it and restarting a fresh scan.");
                    continue;
                }
                std::unordered_map<uint64_t, Shell> singleton_snapshot;
                for (const ArrayRun& run : scan.runs)
                    if (run.shells.size() == 1) singleton_snapshot.emplace(run.address, run.shells[0]);

                // ---- Single-player campaign ---------------------------------
                // The campaign's ShellSpawner owns tempSequence (loadout) and
                // sequenceArray (consumed queue). Only live CowData-backed
                // String arrays survive the header check. Noise two-element
                // arrays have rc=0 / a mismatched length and never enter here.
                const std::vector<ArrayRun> backed = backed_array_runs(scan);
                if (backed.empty()) {
                    // Startup/menu/loading: without at least one live
                    // CowData-backed Array[String] the raw two-string runs
                    // are just UI residue. Never mistake those for a sorted
                    // multiplayer baseline (this caused a false BL at boot).
                    active_pid_ = process.pid();
                    sp_pending = false;
                    publish(FeedStatus::Searching, {}, 0,
                            "waiting for a live CowData-backed Array[String] in game memory");
                    if (!sleep_interruptible(options_.scan_interval_ms)) break;
                    continue;
                }
                if (sp_mode || backed.size() <= 2) {
                    if (backed.size() <= 2) sp_mode = true;
                    else sp_mode = false;
                    if (sp_mode) {
                        active_pid_ = process.pid();
                        if (backed.size() == 1) {
                            // One array is the untouched blueprint. It may be
                            // an in-progress first load, the gap after the last
                            // shot, or the pause between two rounds. Do not
                            // turn its loadout order into a false bullet list.
                            sp_pending = false;
                            publish(FeedStatus::Searching, {}, 0,
                                    "single-player loadout seen; waiting for the consumed queue to be finalized");
                            BR_INFO("Single-player blueprint at " + hex64(backed[0].address) + " len=" +
                                    std::to_string(backed[0].shells.size()) + " " + shell_pattern(backed[0].shells) +
                                    "; consumed queue not present yet.");
                        } else {
                            const ArrayRun* chosen = choose_single_player_queue(backed);
                            if (!chosen) {
                                // v1.1.2: never fall back to guessing by
                                // length or allocation address. Until the
                                // final queue is uniquely identified by its
                                // ArrayPrivate strong count (>=2), show no
                                // ammunition and keep watching new scans.
                                sp_pending = false;
                                publish(FeedStatus::Searching, {}, 0,
                                        "single-player queue ownership not finalized; refusing to guess");
                                std::ostringstream candidates;
                                for (const ArrayRun& run : backed) {
                                    candidates << " " << hex64(run.address) << " " << shell_pattern(run.shells)
                                               << " cow_rc=" << run.backing_refcount
                                               << (run.array_owner_found
                                                       ? " array_refs=" + std::to_string(run.array_refcount) +
                                                             "@" + hex64(run.array_private_address)
                                                       : " array_owner=unknown");
                                }
                                BR_INFO("Single-player scanning; no unique aliased queue yet:" + candidates.str());
                            } else {
                                const ArrayRun& other = (&backed[0] == chosen) ? backed[1] : backed[0];
                                const bool same_pattern = chosen->shells == other.shells;
                                const auto now = std::chrono::steady_clock::now();
                                if (!sp_pending || sp_pending_address != chosen->address ||
                                    sp_pending_signature != chosen->shells) {
                                    sp_pending = true;
                                    sp_pending_address = chosen->address;
                                    sp_pending_signature = chosen->shells;
                                    sp_pending_since = now;
                                }
                                // Before its two final in-place shuffles the
                                // queue is just an identical copy of the
                                // blueprint. That equality is ambiguous: wait
                                // long enough to cover the load animation and
                                // dialogue. Once patterns differ, the final
                                // shuffle happened; a short confirmation is
                                // enough. This prevents publishing pre-shuffle
                                // order during the intro.
                                const int confirmation_ms = same_pattern ? 6000 : 450;
                                const int elapsed = static_cast<int>(
                                    std::chrono::duration_cast<std::chrono::milliseconds>(now - sp_pending_since).count());
                                if (elapsed < confirmation_ms) {
                                    publish(FeedStatus::Searching, {}, 0,
                                            "single-player queue found; waiting for loading animation and final shuffle");
                                } else {
                                    tracking = {};
                                    tracking.active = true;
                                    tracking.single_player = true;
                                    tracking.address = chosen->address;
                                    sp_temp_address = other.address;
                                    sp_temp_signature = other.shells;
                                    last_pattern = chosen->shells;
                                    sp_pending = false;
                                    idle_watching = false;
                                    idle_baseline.clear();
                                    BR_INFO("Single-player ShellSpawner.sequenceArray tracking " + hex64(tracking.address) +
                                            " cow_rc=" + std::to_string(chosen->backing_refcount) +
                                            " array_refs=" + std::to_string(chosen->array_refcount) +
                                            " array_private=" + hex64(chosen->array_private_address) + " size=" +
                                            std::to_string(chosen->shells.size()) + " pattern=" +
                                            shell_pattern(last_pattern) + " | blueprint " + hex64(other.address) +
                                            " pattern=" + shell_pattern(other.shells) +
                                            " array_refs=" +
                                            (other.array_owner_found ? std::to_string(other.array_refcount) : "unknown") +
                                            " scan_s=" + std::to_string(scan.stats.seconds));
                                    publish(FeedStatus::Ready, last_pattern, tracking.address,
                                            "single-player ShellSpawner.sequenceArray; " + shell_pattern(last_pattern));
                                }
                            }
                        }
                        if (sp_mode) {
                            if (!sleep_interruptible(options_.scan_interval_ms)) break;
                            continue;
                        }
                    }
                }

                const SelectedQueue sel = select_queue_candidates(
                    scan, expected_hint, expected_hint.size() == 1 ? &last_singleton_snapshot : nullptr);
                last_singleton_snapshot = std::move(singleton_snapshot);

                std::ostringstream summary;
                summary << "Full scan: " << scan.stats.regions << " regions, " << scan.stats.bytes_read
                        << " bytes, " << scan.stats.regions_failed << " skipped, " << scan.stats.valid_variants
                        << " valid Variants in " << scan.stats.seconds << " s; " << scan.runs.size() << " runs:";
                for (const ArrayRun& run : scan.runs) {
                    if (run.shells.size() >= 2)
                        summary << " [" << hex64(run.address) << " len=" << run.shells.size() << " "
                                << shell_pattern(run.shells) << "]";
                }
                BR_INFO(summary.str());
                BR_INFO(std::string("Selection: ") + (sel.kind == SelectedQueue::Kind::Unique ? "UNIQUE" :
                                                      sel.kind == SelectedQueue::Kind::Ambiguous ? "AMBIGUOUS" :
                                                      sel.kind == SelectedQueue::Kind::Empty ? "EMPTY" : "NONE") +
                        "; nominal=" + std::to_string(sel.nominal_length) + "; " + sel.explanation);

                if (sel.kind == SelectedQueue::Kind::Unique) {
                    expected_hint.clear();
                    tracking = {};
                    tracking.active = true;
                    tracking.address = sel.candidates[0].address;
                    last_pattern = sel.candidates[0].shells;
                    active_pid_ = process.pid();
                    BR_INFO("Tracking mutable Array[String] data at " + hex64(tracking.address) + " pattern=" +
                            shell_pattern(last_pattern) + " nominal=" + std::to_string(sel.nominal_length));
                    publish(FeedStatus::Ready, last_pattern, tracking.address,
                            "host authoritative sequence_in_shotgun; " + shell_pattern(last_pattern));
                } else if (sel.kind == SelectedQueue::Kind::Ambiguous) {
                    expected_hint.clear();
                    tracking = {};
                    tracking.active = true;
                    tracking.ambiguous = true;
                    tracking.watches.clear();
                    for (const ArrayRun& run : sel.candidates)
                        tracking.watches.push_back({run.address, run.shells});
                    last_pattern = sel.candidates[0].shells;
                    active_pid_ = process.pid();
                    std::ostringstream addresses;
                    for (const auto& watch : tracking.watches) addresses << " " << hex64(watch.address);
                    BR_INFO("Ambiguous candidates (" + sel.explanation + "); watching every candidate until one changes:" + addresses.str());
                    publish(FeedStatus::Ready, last_pattern, 0,
                            "equal sorted replicas; monitoring until first change");
                } else if (sel.kind == SelectedQueue::Kind::Empty) {
                    expected_hint.clear();
                    active_pid_ = process.pid();
                    publish(FeedStatus::Empty, {}, 0, "magazine empty; waiting for the host to load the next batch");
                    for (const ArrayRun& run : scan.runs)
                        if (sel.nominal_length != 0 && run.shells.size() == sel.nominal_length)
                            idle_baseline.push_back({run.address, run.shells});
                    idle_watching = !idle_baseline.empty();
                    if (idle_watching)
                        BR_INFO("Idle baseline watch: polling " + std::to_string(idle_baseline.size()) +
                                " public replica(s) by address; a change triggers the next full scan.");
                } else {
                    // Keep a relocation hint for one more scan in case the new
                    // backing vector was still being published during capture.
                    active_pid_ = process.pid();
                    publish(FeedStatus::Searching, {}, 0, "no unique host queue yet: " + sel.explanation);
                }
                if (!sleep_interruptible(options_.scan_interval_ms)) break;
                continue;
            }

            if (tracking.single_player) {
                const BackedDecodedRun dec = decode_backed_array_at(process, tracking.address, kMaxPlausibleQueue);
                const bool finally_empty = dec.header_ok && dec.shells.empty();
                if (!dec.header_ok && last_pattern.size() > 1) {
                    // remove_at(0) can detach/reallocate CowData without
                    // leaving a header at the old address. Shells remain, so
                    // this is NOT an empty magazine; never leave stale order.
                    BR_INFO("Single-player backing vector relocated after consuming " + shell_word(last_pattern.front()) +
                            "; old address " + hex64(tracking.address) + " no longer has a live CowData header. Rescanning.");
                    tracking = {};
                    last_pattern.clear();
                    sp_pending = false;
                    publish(FeedStatus::Searching, {}, 0, "single-player queue relocated; rescanning");
                    continue;
                }
                if (finally_empty || !dec.header_ok) {
                    // The final remove_at(0) releases the CowData buffer. The
                    // old blueprint stays alive, but its order is only the
                    // loadout, never the remaining firing order.
                    BR_INFO("Single-player queue consumed/released at " + hex64(tracking.address) +
                            " (last order=" + shell_pattern(last_pattern) + "); clearing display and watching blueprint.");
                    tracking = {};
                    last_pattern.clear();
                    sp_pending = false;
                    publish(FeedStatus::Empty, {}, 0, "single-player magazine empty; waiting for the next shell load");
                    idle_baseline.clear();
                    if (sp_temp_address != 0) {
                        const BackedDecodedRun blueprint = decode_backed_array_at(process, sp_temp_address, kMaxPlausibleQueue);
                        if (blueprint.header_ok && !blueprint.shells.empty())
                            idle_baseline.push_back({sp_temp_address, blueprint.shells});
                    }
                    if (!idle_baseline.empty()) {
                        idle_watching = true;
                        BR_INFO("Single-player idle watch: polling ShellSpawner blueprint by address; a new load replaces it.");
                        if (!sleep_interruptible(options_.poll_interval_ms)) break;
                        continue;
                    }
                    // No blueprint landmark: immediately take fresh snapshots.
                    continue;
                }
                if (dec.shells != last_pattern) {
                    BR_INFO("Single-player sequence changed at " + hex64(tracking.address) + ": " +
                            shell_pattern(last_pattern) + " -> " + shell_pattern(dec.shells) + "; next=" +
                            (dec.shells.empty() ? std::string("none") : shell_word(dec.shells.front())));
                    last_pattern = dec.shells;
                    publish(FeedStatus::Ready, dec.shells, tracking.address,
                            "single-player ShellSpawner.sequenceArray; " + shell_pattern(dec.shells));
                }
                if (!sleep_interruptible(options_.poll_interval_ms)) break;
                continue;
            }

            if (tracking.ambiguous) {
                int changed = -1;
                int emptied = -1;
                bool lost = false;
                std::vector<Shell> changed_shells;
                for (size_t i = 0; i < tracking.watches.size(); ++i) {
                    const CandidateWatch& watch = tracking.watches[i];
                    const DecodedRun d = decode_run_at(process, watch.address, kMaxPlausibleQueue);
                    if (!d.address_ok) {
                        lost = true;
                        break;
                    }
                    if (d.shells != watch.signature) {
                        if (d.shells.empty()) {
                            emptied = static_cast<int>(i);
                            break;
                        }
                        if (changed != -1) {
                            lost = true; // unexpected: fall back to a clean full scan
                            break;
                        }
                        changed = static_cast<int>(i);
                        changed_shells = d.shells;
                    }
                }
                if (lost) {
                    BR_WARN("Ambiguous candidates changed unexpectedly or became unreadable; rescanning.");
                    tracking = {};
                    publish(FeedStatus::Searching, {}, 0, "resynchronizing after ambiguous candidates changed");
                    continue;
                }
                if (emptied >= 0) {
                    const size_t was = tracking.watches[emptied].signature.size();
                    if (was > 1) {
                        expected_hint = tracking.watches[emptied].signature;
                        expected_hint.erase(expected_hint.begin());
                        BR_INFO("Ambiguous queue relocated (old address empty with " + std::to_string(was) +
                                " shells); rescanning for expected remainder " + shell_pattern(expected_hint) + ".");
                        tracking = {};
                        last_pattern.clear();
                        publish(FeedStatus::Searching, {}, 0, "queue relocated; rescanning");
                        continue;
                    }
                    BR_INFO("Tracked queue is now empty after firing all rounds; clearing display data.");
                    tracking = {};
                    last_pattern.clear();
                    publish(FeedStatus::Empty, {}, 0, "magazine empty; waiting for next load");
                    continue;
                }
                if (changed >= 0) {
                    tracking.ambiguous = false;
                    tracking.address = tracking.watches[changed].address;
                    BR_INFO("Disambiguated mutable hidden queue at " + hex64(tracking.address) + " after order changed: " +
                            shell_pattern(tracking.watches[changed].signature) + " -> " + shell_pattern(changed_shells));
                    tracking.watches.clear();
                    last_pattern = changed_shells;
                    publish(FeedStatus::Ready, changed_shells, tracking.address,
                            "host authoritative sequence_in_shotgun; " + shell_pattern(changed_shells));
                }
                if (!sleep_interruptible(options_.poll_interval_ms)) break;
                continue;
            }

            const DecodedRun current = decode_run_at(process, tracking.address, kMaxPlausibleQueue);
            if (!current.address_ok) {
                if (!process.alive()) continue; // top of loop logs exit and clears overlay
                if (last_pattern.size() > 1) expected_hint = last_pattern, expected_hint.erase(expected_hint.begin());
                BR_WARN("Cannot read tracked memory at " + hex64(tracking.address) + "; invalidating it and rescanning (no stale data).");
                tracking = {};
                last_pattern.clear();
                publish(FeedStatus::Searching, {}, 0, "tracked address unreadable; rescanning");
                continue;
            }
            if (current.shells.empty()) {
                if (last_pattern.size() > 1) {
                    // The game is still mid-magazine: reallocation (copy-on-
                    // write detach), NOT an empty gun. Do not clear or leave a
                    // stale order on screen; identify the new backing vector.
                    expected_hint = last_pattern;
                    expected_hint.erase(expected_hint.begin());
                    BR_INFO("Tracked vector at " + hex64(tracking.address) + " was relocated after firing " +
                            shell_code(last_pattern.front()) + "; expected remainder=" + shell_pattern(expected_hint) +
                            ". Rescanning now.");
                    tracking = {};
                    last_pattern.clear();
                    publish(FeedStatus::Searching, {}, 0, "queue relocated; rescanning");
                    continue;
                }
                BR_INFO("Magazine emptied at " + hex64(tracking.address) + " (last order=" + shell_pattern(last_pattern) +
                        "); overlay data cleared; waiting for reload detection.");
                tracking = {};
                last_pattern.clear();
                publish(FeedStatus::Empty, {}, 0, "magazine empty; waiting for next load");
                continue;
            }
            if (current.shells != last_pattern) {
                BR_INFO("Sequence changed at " + hex64(tracking.address) + ": " + shell_pattern(last_pattern) + " -> " +
                        shell_pattern(current.shells)+ "; next=" + shell_word(current.shells.front()));
                last_pattern = current.shells;
                publish(FeedStatus::Ready, current.shells, tracking.address,
                        "host authoritative sequence_in_shotgun; " + shell_pattern(current.shells));
            }
            if (!sleep_interruptible(options_.poll_interval_ms)) break;
        }
    } catch (const std::exception& e) {
        BR_ERROR(std::string("Reader worker stopped after exception: ") + e.what());
        publish(FeedStatus::Searching, {}, 0, "reader exception; see log");
    } catch (...) {
        BR_ERROR("Reader worker stopped after unknown exception.");
        publish(FeedStatus::Searching, {}, 0, "reader exception; see log");
    }
    process.close();
    BR_INFO("Reader worker stopped.");
}

} // namespace br
