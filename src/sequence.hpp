#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace br {

// Values are the strings actually stored by the Steam v2.2.0.6 build's
// Array[String]. Keep the enum fixed: it is also used by unit tests.
enum class Shell : uint8_t { Live = 1, Blank = 2 };

constexpr size_t kMaxPlausibleQueue = 32;
constexpr size_t kVariantStride = 24;
// In v2.2.0.6 the generated sorted array has three live replicas: the local
// `sequence`, the public `sequence_visible`, and the copy in `dict_send`.
// The mutable `sequence_in_shotgun` makes a fourth run only when its shuffled
// order happens to equal the sorted order. After the last shot it is cleared,
// leaving exactly these three; that is how "empty" differs from "loaded sorted".
constexpr size_t kPublicReplicaCount = 3;

struct ReadableRegion {
    uint64_t base = 0;
    size_t size = 0;
};

// Small abstraction so the locator can be tested without a game process.
class MemorySource {
public:
    virtual ~MemorySource() = default;
    virtual std::vector<ReadableRegion> readable_regions() const = 0;
    // Returns false if the whole range could not be copied. No partial reads.
    virtual bool read_memory(uint64_t address, void* out, size_t bytes) const = 0;
};

struct ArrayRun {
    uint64_t address = 0;              // address of element 0, not an object pointer
    std::vector<Shell> shells;         // current firing order, front is next
    // Godot 4.1 CowData puts [refcount:int32][logical length:int32] directly
    // before element 0. The multiplayer replicas do not need these fields,
    // but single-player needs them to reject released backing stores and
    // stale trailing elements left behind by Array.remove_at(0).
    uint32_t backing_refcount = 0;
    uint32_t backing_size = 0;
    bool backed = false;
    // Godot 4.1 ArrayPrivate owning this backing store. `array_refcount` is
    // the strong-reference count of the Array object itself (not CowData's
    // copy-on-write count). In single-player the queue is shared by both
    // ShellSpawner.sequenceArray and the live `seq` alias, so its count is
    // at least two. The pre-shuffle blueprint has only one owner. This is
    // the identity evidence; allocation order/address is never identity.
    uint64_t array_private_address = 0;
    uint32_t array_refcount = 0;
    bool array_owner_found = false;
};

struct ScanStats {
    size_t regions = 0;
    size_t bytes_read = 0;
    size_t regions_failed = 0;
    size_t string_pointers = 0;
    size_t tag4_candidates = 0;
    size_t valid_variants = 0;
    size_t array_owners = 0;           // backed runs annotated with ArrayPrivate evidence
    double seconds = 0.0;
};

struct FullScan {
    std::vector<ArrayRun> runs;        // maximal contiguous variant runs, including singletons
    ScanStats stats;
};

// Scans every readable region once. A bullet Variant is 24 bytes: low 32 bits
// are GDScript Variant::STRING (4), pointer at +8, UTF-32LE string object.
// Only runs made exclusively of validated "live"/"blank" variants are returned.
FullScan scan_for_array_runs(const MemorySource& source);

// True only for arrays whose CowData header is sane AND whose logical length
// is covered by the contiguous validated elements. Values left past the
// logical end of a shrunk Vector are not part of the returned `shells`.
std::vector<ArrayRun> backed_array_runs(const FullScan& scan);

// Cheap header-aware re-read used by the single-player tracker. Unlike
// decode_run_at this validates the CowData header as well as the elements.
// `header_ok=false` means the backing store was released or reallocated.
struct BackedDecodedRun {
    bool header_ok = false;
    std::vector<Shell> shells;
};
BackedDecodedRun decode_backed_array_at(const MemorySource& source, uint64_t address,
                                        size_t max_elements = kMaxPlausibleQueue);

// Read-only classifier for the standalone campaign. ShellSpawner creates
// tempSequence (pre-shuffle blueprint) and sequenceArray (final queue). Both
// have a CowData-backed String vector and can have equal values and similar
// addresses, so neither length nor address decides their role. The final
// queue is additionally referenced by ShellSpawner `seq`; its ArrayPrivate
// strong count is >= 2, while the temporary blueprint's count is 1.
// Returns nullptr until exactly one backed run has that ownership evidence.
const ArrayRun* choose_single_player_queue(const std::vector<ArrayRun>& backed);

struct DecodedRun {
    bool address_ok = false;           // false: first Variant could not be read
    std::vector<Shell> shells;         // empty + address_ok: queue is empty / invalidated
};

// Cheap live re-read of a known array. Stops on the first invalid Variant, so a
// shortened Array (remove_at) immediately exposes only the remaining shells.
DecodedRun decode_run_at(const MemorySource& source, uint64_t address, size_t max_elements = kMaxPlausibleQueue);

struct SelectedQueue {
    enum class Kind { None, Unique, Ambiguous, Empty };
    Kind kind = Kind::None;
    std::vector<ArrayRun> candidates;  // Unique: one candidate. Ambiguous: equal-valued replicas.
    size_t nominal_length = 0;         // full-magazine count inferred from immutable replicas
    std::string explanation;           // ASCII, goes to the diagnostic log
};

// The hidden `sequence_in_shotgun` is the only array that (a) can differ from
// the sorted `sequence` replicas or (b) gets shorter after a shot. If shuffle
// happened to leave a sorted array, all equal candidates are returned as
// Ambiguous; the monitor then watches every replica until one starts changing.
//
// `expected_after_shot` is an optional hint used only after the previously
// tracked vector was relocated and its old address returned empty. It is the
// old order with exactly one (the fired) front element removed. Godot's debug
// PrintInventory action leaves unrelated two-element String arrays around;
// the hint distinguishes a freshly relocated two-shell queue from that
// residue. Without a hint an ambiguous short state is never guessed.
SelectedQueue select_queue_candidates(const FullScan& scan,
                                      const std::vector<Shell>& expected_after_shot = {},
                                      const std::unordered_map<uint64_t, Shell>* previous_singletons = nullptr);

const char* shell_code(Shell s);       // "L" / "B"
std::string shell_word(Shell s);       // "live" / "blank"
std::string shell_pattern(const std::vector<Shell>& shells);
std::string hex64(uint64_t v);

} // namespace br
