#include "sequence.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>
#include <thread>

namespace br {
namespace {

inline uint32_t load_u32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline uint64_t load_u64(const uint8_t* p) {
    uint64_t v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

constexpr uint8_t kLive[] = {
    'l',0,0,0, 'i',0,0,0, 'v',0,0,0, 'e',0,0,0, 0,0,0,0
};
constexpr uint8_t kBlank[] = {
    'b',0,0,0, 'l',0,0,0, 'a',0,0,0, 'n',0,0,0, 'k',0,0,0, 0,0,0,0
};

// String layout in Godot 4.1 (observed and validated against interned game
// strings): [refcount:int32][length including NUL:int32][UTF-32 code units...].
bool classify_string_bytes(const uint8_t* utf32, size_t bytes, Shell& out) {
    if (bytes == sizeof(kLive) && std::memcmp(utf32, kLive, sizeof(kLive)) == 0) {
        out = Shell::Live;
        return true;
    }
    if (bytes == sizeof(kBlank) && std::memcmp(utf32, kBlank, sizeof(kBlank)) == 0) {
        out = Shell::Blank;
        return true;
    }
    return false;
}

void find_strings_in_region(const uint8_t* data, size_t size, uint64_t base,
                            std::unordered_map<uint64_t, Shell>& pointers) {
    // First four UTF-32 characters of each needle. Checking after memchr keeps
    // this fast over ~1.5 GB of committed game memory.
    if (size >= 28) {
        const uint8_t* limit = data + size - (sizeof(kLive) - 1);
        for (const uint8_t* cur = data; cur < limit;) {
            const void* found = std::memchr(cur, 'l', static_cast<size_t>(limit - cur));
            if (!found) break;
            const uint8_t* p = static_cast<const uint8_t*>(found);
            if (std::memcmp(p, kLive, sizeof(kLive)) == 0 && p - data >= 8) {
                const int32_t refc = static_cast<int32_t>(load_u32(p - 8));
                const int32_t length = static_cast<int32_t>(load_u32(p - 4));
                if (refc > 0 && refc < 100000000 && length == 5)
                    pointers.emplace(base + static_cast<uint64_t>(p - data), Shell::Live);
            }
            cur = p + 1;
        }
        limit = data + size - (sizeof(kBlank) - 1);
        for (const uint8_t* cur = data; cur < limit;) {
            const void* found = std::memchr(cur, 'b', static_cast<size_t>(limit - cur));
            if (!found) break;
            const uint8_t* p = static_cast<const uint8_t*>(found);
            if (std::memcmp(p, kBlank, sizeof(kBlank)) == 0 && p - data >= 8) {
                const int32_t refc = static_cast<int32_t>(load_u32(p - 8));
                const int32_t length = static_cast<int32_t>(load_u32(p - 4));
                if (refc > 0 && refc < 100000000 && length == 6)
                    pointers.emplace(base + static_cast<uint64_t>(p - data), Shell::Blank);
            }
            cur = p + 1;
        }
    }
}

inline bool sorted_sequence(const std::vector<Shell>& v) {
    // The public-loadout replica is built by appending lives, then blanks.
    bool seen_blank = false;
    for (Shell s : v) {
        if (s == Shell::Blank) seen_blank = true;
        else if (seen_blank) return false;
    }
    return true;
}

} // namespace

const char* shell_code(Shell s) { return s == Shell::Live ? "L" : "B"; }
std::string shell_word(Shell s) { return s == Shell::Live ? "live" : "blank"; }

std::string shell_pattern(const std::vector<Shell>& shells) {
    std::string out;
    out.reserve(shells.size());
    for (Shell s : shells) out += shell_code(s);
    return out;
}

std::string hex64(uint64_t v) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(v));
    return buf;
}

FullScan scan_for_array_runs(const MemorySource& source) {
    using Clock = std::chrono::steady_clock;
    const auto started = Clock::now();
    FullScan result;
    struct RawTag {
        uint64_t address;
        uint64_t payload;
    };
    const std::vector<ReadableRegion> regions = source.readable_regions();
    // Process memory is read in parallel, in small independent chunks. A
    // whole-region partition is badly imbalanced on Godot's large heaps (one
    // region can dominate the scan); fixed chunks keep every worker busy.
    // Overlap covers a String or Variant that straddles a chunk boundary;
    // only records whose address lies in this chunk's owned prefix are kept,
    // so the merge is exactly the same set as the former sequential scan.
    constexpr size_t kChunkBytes = 4u * 1024u * 1024u;
    constexpr size_t kOverlapBytes = 64u;
    struct Chunk {
        uint64_t base;
        size_t owned;
        size_t read_size;
    };
    std::vector<Chunk> chunks;
    for (const ReadableRegion& region : regions) {
        if (region.size < kVariantStride || region.size > (1ull << 32)) continue;
        for (size_t offset = 0; offset < region.size;) {
            const size_t owned = std::min(kChunkBytes, region.size - offset);
            const size_t remaining = region.size - offset;
            chunks.push_back({region.base + offset, owned, std::min(owned + kOverlapBytes, remaining)});
            offset += owned;
        }
    }
    struct WorkerOut {
        std::unordered_map<uint64_t, Shell> strings;
        std::vector<RawTag> tags;
        size_t regions = 0;
        size_t bytes_read = 0;
        size_t regions_failed = 0;
    };
    const size_t hardware = std::max(1u, std::thread::hardware_concurrency());
    const size_t workers = std::max<size_t>(1, std::min<size_t>(chunks.size(), std::min<size_t>(hardware, 8)));
    std::vector<WorkerOut> output(workers);
    std::atomic<size_t> next_chunk{0};
    auto worker = [&](size_t id) {
        WorkerOut& out = output[id];
        std::vector<uint8_t> buffer;
        try {
            buffer.reserve(kChunkBytes + kOverlapBytes);
            for (;;) {
                const size_t index = next_chunk.fetch_add(1, std::memory_order_relaxed);
                if (index >= chunks.size()) break;
                const Chunk& chunk = chunks[index];
                try {
                    buffer.resize(chunk.read_size);
                } catch (...) {
                    ++out.regions_failed;
                    continue;
                }
                if (!source.read_memory(chunk.base, buffer.data(), buffer.size())) {
                    ++out.regions_failed;
                    continue;
                }
                ++out.regions;
                out.bytes_read += buffer.size();
                find_strings_in_region(buffer.data(), buffer.size(), chunk.base, out.strings);
                const uint8_t* const b = buffer.data();
                for (size_t off = 0; off < chunk.owned && off + kVariantStride <= buffer.size(); off += 8) {
                    if (static_cast<uint32_t>(load_u64(b + off)) == 4u)
                        out.tags.push_back({chunk.base + off, load_u64(b + off + 8)});
                }
            }
        } catch (...) {
            // Allocation failure in one worker must not terminate the process.
            ++out.regions_failed;
        }
    };
    std::vector<std::thread> threads;
    for (size_t i = 1; i < workers; ++i) {
        try {
            threads.emplace_back(worker, i);
        } catch (...) {
            break; // fewer workers is still correct; this worker just runs inline below
        }
    }
    worker(0);
    for (std::thread& t : threads) t.join();

    std::unordered_map<uint64_t, Shell> strings;
    std::vector<RawTag> tags;
    for (WorkerOut& out : output) {
        result.stats.regions += out.regions;
        result.stats.bytes_read += out.bytes_read;
        result.stats.regions_failed += out.regions_failed;
        for (const auto& entry : out.strings) strings.emplace(entry.first, entry.second);
        tags.insert(tags.end(), out.tags.begin(), out.tags.end());
    }

    result.stats.string_pointers = strings.size();
    result.stats.tag4_candidates = tags.size();
    struct Match { uint64_t address; Shell shell; };
    std::vector<Match> matches;
    matches.reserve(256);
    for (const RawTag& tag : tags) {
        const auto it = strings.find(tag.payload);
        if (it != strings.end()) {
            matches.push_back({tag.address, it->second});
            ++result.stats.valid_variants;
        }
    }
    std::sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) { return a.address < b.address; });
    matches.erase(std::unique(matches.begin(), matches.end(),
                              [](const Match& a, const Match& b) { return a.address == b.address; }),
                  matches.end());

    for (size_t i = 0; i < matches.size();) {
        ArrayRun run;
        run.address = matches[i].address;
        run.shells.push_back(matches[i].shell);
        size_t j = i + 1;
        while (j < matches.size() && matches[j].address == matches[j - 1].address + kVariantStride) {
            run.shells.push_back(matches[j].shell);
            ++j;
        }
        if (run.shells.size() <= kMaxPlausibleQueue) {
            uint8_t header[8]{};
            if (run.address >= 8 && source.read_memory(run.address - 8, header, sizeof(header))) {
                const uint32_t refcount = load_u32(header);
                const uint32_t logical = load_u32(header + 4);
                // A live Array[String] has a positive CowData refcount and no
                // more logical elements than the contiguous validated run.
                // A stale freed buffer commonly has rc=0 or an unrelated
                // logical length (the nine false LB/BL runs in live dumps).
                if (refcount > 0 && refcount < 100000000u && logical >= 1 &&
                    logical <= kMaxPlausibleQueue && logical <= run.shells.size()) {
                    run.backing_refcount = refcount;
                    run.backing_size = logical;
                    run.backed = true;
                    if (logical < run.shells.size()) run.shells.resize(logical);
                }
            }
            result.runs.push_back(std::move(run));
        }
        i = j;
    }

    // The raw variants prove an Array[String] exists. They do not prove which
    // of two equal-size arrays is the object being consumed by the game.
    // Resolve that separately by finding the owning Godot 4.1 ArrayPrivate:
    //   +0  SafeRefCount refcount (strong Array references; NOT CowData rc)
    //   +8  allocation/hash padding (not interpreted)
    //   +16 CowData element pointer -> a backed run's `address`
    //   +24 Variant *read_only (null for a normal read-write Array)
    //   +32 typed.type (value 4 == Variant::STRING)
    // A second scan only checks qwords pointing at a verified live backing
    // store. It is read-only, chunked and parallel for the same reason as the
    // first pass; no allocation address is ever treated as an identity.
    std::unordered_map<uint64_t, size_t> targets;
    for (size_t i = 0; i < result.runs.size(); ++i) {
        const ArrayRun& run = result.runs[i];
        if (run.backed && run.backing_size == run.shells.size())
            targets.emplace(run.address, i);
    }
    if (!targets.empty()) {
        uint64_t min_target = UINT64_MAX;
        uint64_t max_target = 0;
        for (const auto& target : targets) {
            min_target = std::min(min_target, target.first);
            max_target = std::max(max_target, target.first);
        }
        struct OwnerHit {
            uint64_t array_private;
            uint64_t elements;
            uint32_t refcount;
        };
        std::vector<std::vector<OwnerHit>> hits(workers);
        std::atomic<size_t> next_owner_chunk{0};
        auto owner_worker = [&](size_t id) {
            std::vector<uint8_t> buffer;
            try {
                buffer.reserve(kChunkBytes + kOverlapBytes);
                for (;;) {
                    const size_t index = next_owner_chunk.fetch_add(1, std::memory_order_relaxed);
                    if (index >= chunks.size()) break;
                    const Chunk& chunk = chunks[index];
                    try {
                        buffer.resize(chunk.owned);
                    } catch (...) {
                        continue;
                    }
                    if (!source.read_memory(chunk.base, buffer.data(), buffer.size())) continue;
                    for (size_t off = 0; off + sizeof(uint64_t) <= buffer.size(); off += 8) {
                        const uint64_t elements = load_u64(buffer.data() + off);
                        // Almost every qword in process memory is not even in
                        // the narrow heap span of the candidate vectors. This
                        // range reject avoids ~190M hash lookups per pass.
                        if (elements < min_target || elements > max_target) continue;
                        if (targets.find(elements) == targets.end()) continue;
                        const uint64_t hit = chunk.base + static_cast<uint64_t>(off);
                        if (hit < 16) continue;
                        uint8_t owner[40]{};
                        if (!source.read_memory(hit - 16, owner, sizeof(owner))) continue;
                        const uint32_t refs = load_u32(owner);
                        const uint64_t read_only = load_u64(owner + 24);
                        const uint32_t typed_kind = load_u32(owner + 32);
                        if (refs == 0 || refs >= 100000000u) continue;
                        if (load_u64(owner + 16) != elements || read_only != 0 || typed_kind != 4u) continue;
                        hits[id].push_back({hit - 16, elements, refs});
                    }
                }
            } catch (...) {
                // Failure to gather optional ownership evidence must never
                // abort a read-only scan or damage the game process.
            }
        };
        std::vector<std::thread> owner_threads;
        for (size_t i = 1; i < workers; ++i) {
            try {
                owner_threads.emplace_back(owner_worker, i);
            } catch (...) {
                break;
            }
        }
        owner_worker(0);
        for (std::thread& t : owner_threads) t.join();
        for (const auto& per_worker : hits) {
            for (const OwnerHit& hit : per_worker) {
                const auto target = targets.find(hit.elements);
                if (target == targets.end()) continue;
                ArrayRun& run = result.runs[target->second];
                // Prefer the strongest live owner if stale allocator bytes
                // happen to contain an older valid-looking wrapper.
                if (!run.array_owner_found || hit.refcount > run.array_refcount) {
                    run.array_private_address = hit.array_private;
                    run.array_refcount = hit.refcount;
                    run.array_owner_found = true;
                }
            }
        }
        for (const ArrayRun& run : result.runs)
            if (run.array_owner_found) ++result.stats.array_owners;
    }
    result.stats.seconds = std::chrono::duration<double>(Clock::now() - started).count();
    return result;
}

DecodedRun decode_run_at(const MemorySource& source, uint64_t address, size_t max_elements) {
    DecodedRun out;
    if (max_elements > kMaxPlausibleQueue) max_elements = kMaxPlausibleQueue;
    uint8_t variant[kVariantStride]{};
    for (size_t i = 0; i < max_elements; ++i) {
        if (!source.read_memory(address + i * kVariantStride, variant, sizeof(variant))) break;
        if (i == 0) out.address_ok = true;
        if (static_cast<uint32_t>(load_u64(variant)) != 4u) break;
        const uint64_t string_addr = load_u64(variant + 8);
        if (string_addr < 0x10000) break;
        uint8_t header[8]{};
        if (!source.read_memory(string_addr - 8, header, sizeof(header))) break;
        const int32_t refc = static_cast<int32_t>(load_u32(header));
        const int32_t length = static_cast<int32_t>(load_u32(header + 4));
        if (refc <= 0 || refc >= 100000000 || (length != 5 && length != 6)) break;
        uint8_t text[24]{};
        if (!source.read_memory(string_addr, text, static_cast<size_t>(length) * 4)) break;
        Shell kind{};
        if (!classify_string_bytes(text, static_cast<size_t>(length) * 4, kind)) break;
        out.shells.push_back(kind);
    }
    return out;
}

std::vector<ArrayRun> backed_array_runs(const FullScan& scan) {
    std::vector<ArrayRun> out;
    for (const ArrayRun& run : scan.runs)
        if (run.backed && run.backing_size == run.shells.size()) out.push_back(run);
    return out;
}

BackedDecodedRun decode_backed_array_at(const MemorySource& source, uint64_t address, size_t max_elements) {
    BackedDecodedRun out;
    if (address < 8 || max_elements > kMaxPlausibleQueue) return out;
    uint8_t header[8]{};
    if (!source.read_memory(address - 8, header, sizeof(header))) return out;
    const uint32_t refcount = load_u32(header);
    const uint32_t logical = load_u32(header + 4);
    if (refcount == 0 || refcount >= 100000000u || logical > std::min(max_elements, kMaxPlausibleQueue)) return out;
    if (logical == 0) {
        out.header_ok = true;
        return out;
    }
    DecodedRun decoded = decode_run_at(source, address, logical);
    if (!decoded.address_ok || decoded.shells.size() != logical) return out;
    out.header_ok = true;
    out.shells = std::move(decoded.shells);
    return out;
}

const ArrayRun* choose_single_player_queue(const std::vector<ArrayRun>& backed) {
    // Identity comes from object ownership, never from length or address.
    // After the final shuffle ShellSpawner retains both the public
    // `sequenceArray` member and its `seq = sequenceArray` alias. That gives
    // the mutable queue an ArrayPrivate strong count of at least two. The
    // temporary blueprint is not aliased (count one). Waiting for exactly
    // one such object also keeps the panel hidden during the loading
    // animation, before the final shuffle and alias assignment.
    const ArrayRun* chosen = nullptr;
    for (const ArrayRun& run : backed) {
        if (!run.backed || !run.array_owner_found || run.array_refcount < 2) continue;
        if (chosen != nullptr) return nullptr; // ambiguous: never guess
        chosen = &run;
    }
    return chosen;
}

SelectedQueue select_queue_candidates(const FullScan& scan,
                                      const std::vector<Shell>& expected_after_shot,
                                      const std::unordered_map<uint64_t, Shell>* previous_singletons) {
    SelectedQueue out;
    // Group by exact value. Only runs of length >=2 are useful as a stable
    // replica: isolated live/blank Variants occur elsewhere in Godot's heap.
    std::map<std::vector<Shell>, std::vector<const ArrayRun*>> groups;
    for (const ArrayRun& run : scan.runs)
        if (run.shells.size() >= 2) groups[run.shells].push_back(&run);

    const std::vector<const ArrayRun*>* baseline = nullptr;
    size_t best_len = 0;
    for (auto& kv : groups) {
        const std::vector<const ArrayRun*>& copies = kv.second;
        if (!sorted_sequence(kv.first) || kv.first.size() < best_len) continue;
        // Pick the densest same-value group in this allocation neighbourhood.
        // Unrelated lookalike arrays can repeat the same two-letter pattern at
        // addresses spread across the heap; they do not form a public set.
        size_t most_neighbours = 0;
        for (const ArrayRun* candidate : copies) {
            size_t neighbours = 0;
            for (const ArrayRun* other : copies) {
                const uint64_t lo = std::min(candidate->address, other->address);
                const uint64_t hi = std::max(candidate->address, other->address);
                if (hi - lo <= 0x10000ULL) ++neighbours;
            }
            if (neighbours > most_neighbours) most_neighbours = neighbours;
        }
        if (most_neighbours >= 2 && (kv.first.size() > best_len || !baseline)) {
            best_len = kv.first.size();
            baseline = &copies;
        }
    }

    if (baseline) {
        out.nominal_length = best_len;
        const std::vector<Shell>& base_pattern = (*baseline)[0]->shells;
        std::vector<ArrayRun> equal_to_baseline;
        std::vector<ArrayRun> all_nonbase;
        for (const ArrayRun& run : scan.runs) {
            if (run.shells.size() < 2) continue;
            if (run.shells == base_pattern) equal_to_baseline.push_back(run);
            else all_nonbase.push_back(run);
        }
        // A full load always has a non-baseline vector of nominal length when
        // shuffled. After some shots the real remainder has length >= 3.
        // Ignore two-element debug/temp residue when the nominal load is
        // longer; it can be more numerous than the real queue.
        std::vector<ArrayRun> nonbase;
        for (const ArrayRun& run : all_nonbase) {
            if (run.shells.size() == best_len || run.shells.size() >= 3) nonbase.push_back(run);
        }
        // Godot 4.1 may move the backing Vector<Variant> when remove_at(0)
        // detaches a shared array. In a live capture the old address was zeroed
        // and the three-shell remainder appeared about 2 MB away, so address
        // proximity is deliberately NOT used to reject a candidate. The three
        // sorted replicas remain the stable landmark; the live queue is the
        // non-baseline run. That is unique for every remainder of length >= 3.
        if (nonbase.size() == 1) {
            out.kind = SelectedQueue::Kind::Unique;
            out.candidates = {nonbase[0]};
            out.explanation = "unique non-baseline array, while sorted public replicas stay unchanged";
            return out;
        }
        // The final shell is the hardest case. When Godot detaches its
        // one-element Array, its new backing vector is a single validated
        // String Variant, indistinguishable by value from incidental scalar
        // strings in the heap. A previous full scan is our snapshot before
        // the shot. Prefer addresses that were not singleton runs then (or
        // changed their value): the freshly allocated one-element queue is
        // normally the only new run matching the expected last shell.
        if (expected_after_shot.size() == 1) {
            std::vector<ArrayRun> matching;
            for (const ArrayRun& run : scan.runs)
                if (run.shells == expected_after_shot) matching.push_back(run);
            if (previous_singletons) {
                std::vector<ArrayRun> fresh;
                for (const ArrayRun& run : matching) {
                    const auto it = previous_singletons->find(run.address);
                    if (it == previous_singletons->end() || it->second != expected_after_shot.front())
                        fresh.push_back(run);
                }
                if (fresh.size() == 1) {
                    out.kind = SelectedQueue::Kind::Unique;
                    out.candidates = fresh;
                    out.explanation = "last shell " + shell_pattern(expected_after_shot) +
                                      " at a newly appeared singleton backing vector; matched expected remainder";
                    return out;
                }
                if (fresh.size() > 1) {
                    out.kind = SelectedQueue::Kind::Ambiguous;
                    out.candidates = fresh;
                    out.explanation = "last-shell candidates newly appeared since previous snapshot: " +
                                      std::to_string(fresh.size()) + "; watching until the shot empties one";
                    return out;
                }
                // No new address. The allocator may have reused an address
                // already holding the same scalar; watch all matching scalar
                // runs instead of guessing. Firing the last shot empties the
                // real one, which is an unambiguous change.
                if (matching.size() == 1) {
                    out.kind = SelectedQueue::Kind::Unique;
                    out.candidates = matching;
                    out.explanation = "last shell matched the only singleton run";
                    return out;
                }
                if (!matching.empty()) {
                    out.kind = SelectedQueue::Kind::Ambiguous;
                    out.candidates = matching;
                    out.explanation = "last-shell address reused an old scalar; watching all " +
                                      std::to_string(matching.size()) + " matching singleton runs";
                    return out;
                }
                out.kind = SelectedQueue::Kind::None;
                out.explanation = "no singleton run matched the expected last shell; will rescan";
                return out;
            }
        }
        // Three shells -> two after a relocation is the difficult boundary:
        // short debug/temp strings arrays look identical to a two-shell queue.
        // Only the expected remainder (old order without its fired front) is
        // eligible. More than one match uses the same watch-all state as a
        // shuffle that happens to be sorted.
        if (!expected_after_shot.empty()) {
            std::vector<ArrayRun> expected;
            for (const ArrayRun& run : all_nonbase)
                if (run.shells == expected_after_shot) expected.push_back(run);
            if (expected.size() == 1) {
                out.kind = SelectedQueue::Kind::Unique;
                out.candidates = expected;
                out.explanation = "relocated queue matched the expected remainder " + shell_pattern(expected_after_shot);
                return out;
            }
            if (!expected.empty()) {
                out.kind = SelectedQueue::Kind::Ambiguous;
                out.candidates = expected;
                out.explanation = "relocated queue is one of " + std::to_string(expected.size()) +
                                  " runs matching the expected remainder " + shell_pattern(expected_after_shot);
                return out;
            }
        }
        if (!nonbase.empty()) {
            out.kind = SelectedQueue::Kind::None;
            out.explanation = "ambiguous full-scan state: " + std::to_string(nonbase.size()) +
                              " non-baseline runs";
            return out;
        }
        // No differently-valued run. A fourth equal run can only be the hidden
        // queue after a shuffle that happened to stay sorted (or an all-one-
        // type magazine). Three replicas alone mean the hidden vector is clear.
        if (equal_to_baseline.size() > kPublicReplicaCount) {
            out.kind = SelectedQueue::Kind::Ambiguous;
            out.candidates = equal_to_baseline;
            out.explanation = "hidden queue equals public loadout; watching " +
                              std::to_string(equal_to_baseline.size()) + " equal candidates";
            return out;
        }
        out.kind = SelectedQueue::Kind::Empty;
        out.explanation = "only public replicas remain; magazine is empty or not loaded yet";
        return out;
    }

    // No baseline group: most likely between rounds or during startup/loading.
    // Only trust a lone multi-variant run; never guess from isolated variants.
    std::vector<ArrayRun> multi;
    for (const ArrayRun& run : scan.runs) if (run.shells.size() >= 2) multi.push_back(run);
    if (multi.size() == 1) {
        out.kind = SelectedQueue::Kind::Unique;
        out.candidates = multi;
        out.nominal_length = multi[0].shells.size();
        out.explanation = "lone typed-array run (no public replicas visible yet)";
    } else {
        out.kind = SelectedQueue::Kind::None;
        out.explanation = "no active queue detected; waiting for a completed reload";
    }
    return out;
}

} // namespace br
