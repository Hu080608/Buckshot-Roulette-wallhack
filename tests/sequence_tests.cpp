#include "sequence.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

class FakeMemory final : public br::MemorySource {
public:
    static constexpr uint64_t kBase = 0x100000000ull;
    explicit FakeMemory(size_t size) : image_(size, 0) {}
    std::vector<br::ReadableRegion> readable_regions() const override { return {{kBase, image_.size()}}; }
    bool read_memory(uint64_t address, void* out, size_t bytes) const override {
        if (address < kBase || bytes > image_.size()) return false;
        const size_t offset = static_cast<size_t>(address - kBase);
        if (offset + bytes > image_.size()) return false;
        std::memcpy(out, image_.data() + offset, bytes);
        return true;
    }
    uint8_t* at(size_t off) { return image_.data() + off; }
    const uint8_t* at(size_t off) const { return image_.data() + off; }
    size_t size() const { return image_.size(); }
private:
    std::vector<uint8_t> image_;
};

void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
void put64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); }

int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

size_t make_string(FakeMemory& m, size_t off, bool live) {
    const char* word = live ? "live" : "blank";
    const size_t chars = std::strlen(word) + 1;
    const size_t bytes = chars * 4;
    if (off < 8 || off + bytes > m.size()) throw std::runtime_error("bad fake layout");
    put32(m.at(off - 8), 100);
    put32(m.at(off - 4), static_cast<uint32_t>(chars));
    uint8_t* p = m.at(off);
    for (size_t i = 0; i < std::strlen(word); ++i) put32(p + i * 4, static_cast<unsigned char>(word[i]));
    put32(p + std::strlen(word) * 4, 0);
    return off;
}

// Writes a contiguous Vector<Variant> representation of Array[String].
size_t make_array(FakeMemory& m, size_t off, const std::string& pattern, size_t live_ptr, size_t blank_ptr) {
    for (size_t i = 0; i < pattern.size(); ++i) {
        uint8_t* v = m.at(off + i * br::kVariantStride);
        put32(v, 4);                  // Variant::STRING
        put32(v + 4, (i % 2) ? 0u : 0x10000u); // upper tag padding may be arbitrary
        put64(v + 8, FakeMemory::kBase + (pattern[i] == 'L' ? live_ptr : blank_ptr));
        put64(v + 16, 0xDEADBEEF00000000ull ^ i); // trailing 8 bytes are not a pointer we follow
    }
    return off;
}

void clear_array(FakeMemory& m, size_t off, size_t from_index, size_t count) {
    std::memset(m.at(off + from_index * br::kVariantStride), 0, count * br::kVariantStride);
}

// Godot 4.1 ArrayPrivate layout relevant to queue identity:
//   +0 strong refcount; +8 unrelated padding; +16 CowData elements;
//   +24 read_only pointer; +32 Variant typed type (4 = String).
void attach_array(FakeMemory& m, size_t wrapper_off, size_t elements_off, uint32_t refs) {
    std::memset(m.at(wrapper_off), 0, 40);
    put32(m.at(wrapper_off), refs);
    put64(m.at(wrapper_off + 8), 0xA5A5A5A5DEADBEEFull); // must not be interpreted
    put64(m.at(wrapper_off + 16), FakeMemory::kBase + elements_off);
    put64(m.at(wrapper_off + 24), 0); // read_only == nullptr
    put32(m.at(wrapper_off + 32), 4); // Variant::STRING
}

FakeMemory make_scene(std::string& live_out, std::string& blank_out) {
    FakeMemory m(0x40000);
    const size_t live = make_string(m, 0x100, true);
    const size_t blank = make_string(m, 0x200, false);
    live_out = std::to_string(live);
    blank_out = std::to_string(blank);
    (void)live_out; (void)blank_out;
    // unrelated isolated valid Variants are deliberately present
    put32(m.at(0x3000), 4); put64(m.at(0x3000) + 8, FakeMemory::kBase + live);
    put32(m.at(0x4000), 4); put64(m.at(0x4000) + 8, FakeMemory::kBase + blank);
    return m;
}

void run_tests() {
    // --- full natural magazine: three sorted public replicas + one shuffled hidden queue
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        make_array(m, 0x1000, "LLLBBB", live, blank);
        make_array(m, 0x1100, "LLLBBB", live, blank);
        make_array(m, 0x1200, "LLLBBB", live, blank);
        make_array(m, 0x1300, "BBLLBL", live, blank);
        const br::FullScan s = br::scan_for_array_runs(m);
        CHECK(s.stats.valid_variants == 2 + 4 * 6);
        CHECK(s.runs.size() == 6); // 4 arrays + 2 singletons
        const br::SelectedQueue q = br::select_queue_candidates(s);
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q.nominal_length == 6);
        CHECK(q.candidates.size() == 1);
        CHECK(br::shell_pattern(q.candidates[0].shells) == "BBLLBL");
        CHECK(q.candidates[0].address == FakeMemory::kBase + 0x1300);
        const br::DecodedRun d = br::decode_run_at(m, q.candidates[0].address);
        CHECK(d.address_ok && br::shell_pattern(d.shells) == "BBLLBL");

        // real remove_at(0): move values, destroy final Variant => next read has 5 shells
        std::memmove(m.at(0x1300), m.at(0x1318), 5 * 24);
        clear_array(m, 0x1300, 5, 1);
        const br::DecodedRun shorter = br::decode_run_at(m, FakeMemory::kBase + 0x1300);
        CHECK(shorter.address_ok && br::shell_pattern(shorter.shells) == "BLLBL");
        const br::SelectedQueue q2 = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q2.kind == br::SelectedQueue::Kind::Unique);
        CHECK(br::shell_pattern(q2.candidates[0].shells) == "BLLBL");

        // Inverter [0] B->L: still one unique non-baseline run at the same address.
        put64(m.at(0x1308), FakeMemory::kBase + live);
        CHECK(br::shell_pattern(br::decode_run_at(m, q.candidates[0].address).shells) == "LLLBL");
    }

    // --- empty magazine: exactly the three public replicas survive
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        make_array(m, 0x1000, "LLLBBB", live, blank);
        make_array(m, 0x1100, "LLLBBB", live, blank);
        make_array(m, 0x1200, "LLLBBB", live, blank);
        const br::FullScan s = br::scan_for_array_runs(m);
        const br::SelectedQueue q = br::select_queue_candidates(s);
        CHECK(q.kind == br::SelectedQueue::Kind::Empty);
        CHECK(q.candidates.empty());
        const br::DecodedRun d = br::decode_run_at(m, FakeMemory::kBase + 0x1290);
        CHECK(d.address_ok && d.shells.empty());
    }

    // --- degenerate sorted shuffle: four equal replicas are ambiguous, never labelled empty
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        make_array(m, 0x1000, "LLLBBB", live, blank);
        make_array(m, 0x1100, "LLLBBB", live, blank);
        make_array(m, 0x1200, "LLLBBB", live, blank);
        make_array(m, 0x1300, "LLLBBB", live, blank);
        const br::SelectedQueue q = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q.kind == br::SelectedQueue::Kind::Ambiguous);
        CHECK(q.candidates.size() == 4);
        // The real one is shot and shortened. Only that address stops decoding equal.
        std::memmove(m.at(0x1300), m.at(0x1318), 5 * 24); clear_array(m, 0x1300, 5, 1);
        int changed = 0; std::vector<br::Shell> actual;
        for (const auto& c : q.candidates) {
            const br::DecodedRun d = br::decode_run_at(m, c.address);
            if (d.shells != c.shells) { ++changed; actual = d.shells; }
        }
        CHECK(changed == 1); CHECK(br::shell_pattern(actual) == "LLBBB");
    }

    // --- all one type at full load is also four equal candidates, never three-plus-guess
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        for (size_t i = 0; i < 4; ++i) make_array(m, 0x1000 + i * 0x100, "LLLL", live, blank);
        const br::SelectedQueue q = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q.kind == br::SelectedQueue::Kind::Ambiguous); CHECK(q.candidates.size() == 4);
    }

    // --- reallocation: old address zeroed, new address holds marked blanks
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        for (size_t i = 0; i < 3; ++i) make_array(m, 0x1000 + i * 0x100, "LLLBBB", live, blank);
        make_array(m, 0x1400, "BBBBBBBB", live, blank);
        const br::SelectedQueue q = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q.candidates[0].address == FakeMemory::kBase + 0x1400);
        CHECK(br::shell_pattern(q.candidates[0].shells) == "BBBBBBBB");
        // old candidate address is zeroed exactly like replace-and-reallocate
        clear_array(m, 0x1400, 0, 8);
        make_array(m, 0x1A80, "LBBLBB", live, blank);
        const br::SelectedQueue q2 = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q2.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q2.candidates[0].address == FakeMemory::kBase + 0x1A80);
        CHECK(br::shell_pattern(q2.candidates[0].shells) == "LBBLBB");
    }

    // --- bogus pointers/tags are not parsed as bullets
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        // tag=STRING but pointer is not a valid String header; such tag4 noise is ignored.
        for (size_t i = 0; i < 5; ++i) { put32(m.at(0x5000 + i * 24), 4); put64(m.at(0x5000 + i * 24) + 8, 0x12345678ull); }
        const br::FullScan s = br::scan_for_array_runs(m);
        CHECK(s.stats.valid_variants == 2);
        CHECK(br::select_queue_candidates(s).kind == br::SelectedQueue::Kind::None);
    }

    // --- regression: short, more-numerous lookalike arrays elsewhere in the
    // heap neither hide the full-size hidden queue nor make an empty queue look loaded.
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        make_array(m, 0x1000, "LLLBBB", live, blank);
        make_array(m, 0x1100, "LLLBBB", live, blank);
        make_array(m, 0x1200, "LLLBBB", live, blank);
        make_array(m, 0x1300, "BBLLBL", live, blank);
        // eight LB arrays far away from the replica cluster, exactly like PrintInventory residue
        for (size_t i = 0; i < 8; ++i) make_array(m, 0x20000 + i * 0x100, "LB", live, blank);
        br::SelectedQueue q = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q.candidates.size() == 1);
        CHECK(q.candidates[0].address == FakeMemory::kBase + 0x1300);
        CHECK(br::shell_pattern(q.candidates[0].shells) == "BBLLBL");

        // The real hidden vector shrinks. A fresh scan must still identify it
        // by its allocation neighbourhood rather than one of the LB arrays.
        std::memmove(m.at(0x1300), m.at(0x1318), 5 * 24);
        clear_array(m, 0x1300, 5, 1);
        q = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q.candidates.size() == 1);
        CHECK(br::shell_pattern(q.candidates[0].shells) == "BLLBL");
        CHECK(q.candidates[0].address == FakeMemory::kBase + 0x1300);

        // Empty: public replicas plus short lookalikes only => never stale data.
        clear_array(m, 0x1300, 0, 6);
        q = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q.kind == br::SelectedQueue::Kind::Empty);
        CHECK(q.candidates.empty());
    }

    // --- relocation 3 -> 2 with lookalike two-shell residue, as seen live:
    // three sorted replicas, eight unrelated LB arrays, and the actual queue
    // moves far away and loses its front. Only the expected remainder may win.
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        for (size_t i = 0; i < 3; ++i) make_array(m, 0x1000 + i * 0x100, "LLLBBB", live, blank);
        for (size_t i = 0; i < 8; ++i) make_array(m, 0x20000 + i * 0x100, "LB", live, blank);
        make_array(m, 0x1300, "LBB", live, blank);
        br::SelectedQueue q = br::select_queue_candidates(br::scan_for_array_runs(m));
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        clear_array(m, 0x1300, 0, 3);
        make_array(m, 0x1F000, "BB", live, blank);
        br::FullScan s = br::scan_for_array_runs(m);
        std::vector<br::Shell> expected{br::Shell::Blank, br::Shell::Blank};
        q = br::select_queue_candidates(s, expected);
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q.candidates.size() == 1 && q.candidates[0].address == FakeMemory::kBase + 0x1F000);
        CHECK(br::shell_pattern(q.candidates[0].shells) == "BB");
        // Without the hint the short state is never guessed.
        CHECK(br::select_queue_candidates(s).kind != br::SelectedQueue::Kind::Unique);
        // A wrong hint must not turn a lookalike into the queue.
        std::vector<br::Shell> wrong{br::Shell::Live, br::Shell::Blank};
        CHECK(br::select_queue_candidates(s, wrong).kind != br::SelectedQueue::Kind::Unique);
    }

    // --- relocation 2 -> 1, observed in the live host match. The final
    // shell's detached one-element vector is a scalar-looking run among many
    // old singleton lookalikes. Only the address that is new since the
    // previous full scan may be selected.
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        for (size_t i = 0; i < 3; ++i) make_array(m, 0x1000 + i * 0x100, "LLLBBB", live, blank);
        // Existing scalar lookalikes at 0x3000 (L) and 0x4000 (B) are noise.
        make_array(m, 0x20000, "BB", live, blank); // unrelated two-letter residue
        make_array(m, 0x1F000, "BL", live, blank); // actual queue before its blank is fired
        br::FullScan before = br::scan_for_array_runs(m);
        std::unordered_map<uint64_t, br::Shell> previous;
        for (const auto& r : before.runs) if (r.shells.size() == 1) previous.emplace(r.address, r.shells[0]);
        // Fire blank at front: old backing store detached, one live moves to a new allocation.
        clear_array(m, 0x1F000, 0, 2);
        make_array(m, 0x2A000, "L", live, blank);
        br::FullScan after = br::scan_for_array_runs(m);
        std::vector<br::Shell> expected{br::Shell::Live};
        br::SelectedQueue q = br::select_queue_candidates(after, expected, &previous);
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q.candidates.size() == 1 && q.candidates[0].address == FakeMemory::kBase + 0x2A000);
        CHECK(br::shell_pattern(q.candidates[0].shells) == "L");
        // Without the prior-snapshot evidence, equal-valued singleton noise is not guessed.
        CHECK(br::select_queue_candidates(after, expected).kind != br::SelectedQueue::Kind::Unique);

        // Two newly appeared live scalars: watch both, never pick by guess.
        make_array(m, 0x2B000, "L", live, blank);
        previous.clear();
        // Pretend only the old scalar at 0x3000 was known before the shot.
        previous.emplace(FakeMemory::kBase + 0x3000, br::Shell::Live);
        q = br::select_queue_candidates(br::scan_for_array_runs(m), expected, &previous);
        CHECK(q.kind == br::SelectedQueue::Kind::Ambiguous);
        CHECK(q.candidates.size() == 2);

        // Once the real last shell is fired its new vector is zeroed; public replicas alone.
        clear_array(m, 0x2A000, 0, 1);
        clear_array(m, 0x2B000, 0, 1);
        CHECK(br::select_queue_candidates(br::scan_for_array_runs(m)).kind == br::SelectedQueue::Kind::Empty);
    }

    // --- final-shell fallback: if the allocator reused an old scalar address,
    // watch every equal candidate; the real one becomes empty on the last shot.
    {
        std::string a, b;
        FakeMemory m = make_scene(a, b);
        const size_t live = std::stoull(a), blank = std::stoull(b);
        for (size_t i = 0; i < 3; ++i) make_array(m, 0x1000 + i * 0x100, "LLLBBB", live, blank);
        make_array(m, 0x1F000, "B", live, blank);
        std::unordered_map<uint64_t, br::Shell> prior;
        prior.emplace(FakeMemory::kBase + 0x4000, br::Shell::Blank);
        prior.emplace(FakeMemory::kBase + 0x1F000, br::Shell::Blank);
        std::vector<br::Shell> expected{br::Shell::Blank};
        br::SelectedQueue q = br::select_queue_candidates(br::scan_for_array_runs(m), expected, &prior);
        CHECK(q.kind == br::SelectedQueue::Kind::Ambiguous);
        CHECK(q.candidates.size() == 2);
        // Fire last shell: only true backing vector is emptied. Others stay B.
        clear_array(m, 0x1F000, 0, 1);
        for (const auto& c : q.candidates) {
            const br::DecodedRun d = br::decode_run_at(m, c.address);
            CHECK(d.address_ok);
            if (c.address == FakeMemory::kBase + 0x1F000) CHECK(d.shells.empty());
            else CHECK(d.shells.size() == 1 && d.shells[0] == br::Shell::Blank);
        }
    }

    // --- parallel reader: a >4 MiB region is split into chunks. Strings and
    // Variants straddling those boundaries must be found exactly once, and
    // the merged result must remain a single logical magazine.
    {
        FakeMemory m(0x1200000);
        const size_t live = make_string(m, 0x100, true);
        const size_t blank = make_string(m, 0x7FFFFC, false); // crosses a 4 MiB read boundary
        for (size_t i = 0; i < 3; ++i) make_array(m, 0x1000 + i * 0x100, "LLLBBBB", live, blank);
        const size_t hidden = 0x3FFFF8; // first element is within 64 bytes of the boundary; the rest follow it
        make_array(m, hidden, "LBLLBBL", live, blank);
        const br::FullScan scan = br::scan_for_array_runs(m);
        CHECK(scan.stats.regions > 4);
        CHECK(scan.stats.regions_failed == 0);
        const br::SelectedQueue q = br::select_queue_candidates(scan);
        CHECK(q.kind == br::SelectedQueue::Kind::Unique);
        CHECK(q.candidates.size() == 1);
        if (q.candidates.size() == 1) {
            CHECK(q.candidates[0].address == FakeMemory::kBase + hidden);
            CHECK(br::shell_pattern(q.candidates[0].shells) == "LBLLBBL");
        }
    }

    // --- v1.1.2 single-player identity: CowData proves liveness/length;
    // ArrayPrivate strong count proves WHICH object is the consumed queue.
    {
        FakeMemory m(0x40000);
        const size_t live = make_string(m, 0x100, true);
        const size_t blank = make_string(m, 0x200, false);
        auto backed_array = [&](size_t off, const std::string& pattern) {
            make_array(m, off, pattern, live, blank);
            put32(m.at(off - 8), 1); // CowData refcount
            put32(m.at(off - 4), static_cast<uint32_t>(pattern.size()));
        };
        // A lookalike with rc=0 must never enter the live-backed set.
        make_array(m, 0x3000, "LB", live, blank);
        put32(m.at(0x3000 - 8), 0);
        put32(m.at(0x3000 - 4), 2);

        // Deliberately the opposite of the old address guess: final queue is
        // at the LOWER address. Its owner is also shared by `seq` (refs=2).
        backed_array(0x5000, "BLB"); // sequenceArray + seq alias: real queue
        backed_array(0x6000, "LBB"); // tempSequence pre-shuffle blueprint
        attach_array(m, 0xA000, 0x5000, 2);
        attach_array(m, 0xA100, 0x6000, 1);
        // Stale bytes pointing at the same backing store must not beat the
        // real owner's stronger live count.
        attach_array(m, 0xA200, 0x5000, 1);

        const br::FullScan scan = br::scan_for_array_runs(m);
        CHECK(scan.stats.array_owners == 2);
        const std::vector<br::ArrayRun> backed = br::backed_array_runs(scan);
        CHECK(backed.size() == 2);
        const br::ArrayRun* chosen = br::choose_single_player_queue(backed);
        CHECK(chosen != nullptr);
        if (chosen) {
            CHECK(chosen->address == FakeMemory::kBase + 0x5000);
            CHECK(br::shell_pattern(chosen->shells) == "BLB");
            CHECK(chosen->backed && chosen->backing_refcount == 1 && chosen->backing_size == 3);
            CHECK(chosen->array_owner_found && chosen->array_refcount == 2);
            CHECK(chosen->array_private_address == FakeMemory::kBase + 0xA000);
        }

        // First shot is blank. The 2-shell backing store relocates BELOW the
        // 3-shell blueprint. The ArrayPrivate survives and repoints +16.
        clear_array(m, 0x5000, 0, 3);
        put32(m.at(0x5000 - 8), 0);
        put32(m.at(0x5000 - 4), 0);
        backed_array(0x4800, "LB");
        put64(m.at(0xA000 + 16), FakeMemory::kBase + 0x4800);
        const br::FullScan after = br::scan_for_array_runs(m);
        const std::vector<br::ArrayRun> two = br::backed_array_runs(after);
        CHECK(two.size() == 2);
        chosen = br::choose_single_player_queue(two);
        CHECK(chosen && br::shell_pattern(chosen->shells) == "LB" && chosen->address == FakeMemory::kBase + 0x4800);
        CHECK(chosen && chosen->array_refcount == 2 && chosen->array_private_address == FakeMemory::kBase + 0xA000);

        // Equal patterns are safe when ownership is known. This is the case
        // the old higher-address guess and even a pattern-difference test
        // cannot solve reliably. The shared object still wins by refs=2.
        FakeMemory eq(0x40000);
        const size_t elive = make_string(eq, 0x100, true);
        const size_t eblank = make_string(eq, 0x200, false);
        auto backed_eq = [&](size_t off, const std::string& pattern) {
            make_array(eq, off, pattern, elive, eblank);
            put32(eq.at(off - 8), 1);
            put32(eq.at(off - 4), static_cast<uint32_t>(pattern.size()));
        };
        backed_eq(0x5000, "LLBB"); // actual at lower address
        backed_eq(0x6000, "LLBB"); // blueprint at higher address
        attach_array(eq, 0xA000, 0x5000, 2);
        attach_array(eq, 0xA100, 0x6000, 1);
        const br::FullScan eq_scan = br::scan_for_array_runs(eq);
        const std::vector<br::ArrayRun> eq_backed = br::backed_array_runs(eq_scan);
        chosen = br::choose_single_player_queue(eq_backed);
        CHECK(chosen && chosen->address == FakeMemory::kBase + 0x5000);

        // Missing, invalid, or ambiguous owner evidence must never be turned
        // into a guess. The panel keeps waiting instead of showing blueprint.
        FakeMemory no_owner(0x40000);
        const size_t nlive = make_string(no_owner, 0x100, true);
        const size_t nblank = make_string(no_owner, 0x200, false);
        auto backed_no = [&](size_t off, const std::string& pattern) {
            make_array(no_owner, off, pattern, nlive, nblank);
            put32(no_owner.at(off - 8), 1);
            put32(no_owner.at(off - 4), static_cast<uint32_t>(pattern.size()));
        };
        backed_no(0x5000, "BLB");
        backed_no(0x6000, "LBB");
        const br::FullScan none_scan = br::scan_for_array_runs(no_owner);
        CHECK(br::choose_single_player_queue(br::backed_array_runs(none_scan)) == nullptr);
        attach_array(no_owner, 0xA000, 0x5000, 2);
        put32(no_owner.at(0xA000 + 32), 28); // wrong Variant type: reject wrapper
        const br::FullScan bad_typed = br::scan_for_array_runs(no_owner);
        CHECK(bad_typed.stats.array_owners == 0);
        CHECK(br::choose_single_player_queue(br::backed_array_runs(bad_typed)) == nullptr);
        put32(no_owner.at(0xA000 + 32), 4);
        attach_array(no_owner, 0xA100, 0x6000, 2); // two candidates: ambiguity
        const br::FullScan ambiguous = br::scan_for_array_runs(no_owner);
        CHECK(ambiguous.stats.array_owners == 2);
        CHECK(br::choose_single_player_queue(br::backed_array_runs(ambiguous)) == nullptr);

        // Resize can leave a valid trailing Variant; logical size must win.
        backed_array(0x8000, "LLB");
        put32(m.at(0x8000 - 4), 2); // logical len=2, stale tail B remains encoded
        const br::BackedDecodedRun d = br::decode_backed_array_at(m, FakeMemory::kBase + 0x8000);
        CHECK(d.header_ok && br::shell_pattern(d.shells) == "LL");
        // Released header (rc=0,size=0) is not mistaken for a remaining shell.
        clear_array(m, 0x8000, 0, 3);
        put32(m.at(0x8000 - 8), 0);
        put32(m.at(0x8000 - 4), 0);
        CHECK(!br::decode_backed_array_at(m, FakeMemory::kBase + 0x8000).header_ok);
    }
}

} // namespace

int main() {
    try { run_tests(); } catch (const std::exception& e) { std::printf("unexpected exception: %s\n", e.what()); return 2; }
    if (failures) { std::printf("%d test assertion(s) failed\n", failures); return 1; }
    std::printf("sequence_tests: all checks passed\n");
    return 0;
}
