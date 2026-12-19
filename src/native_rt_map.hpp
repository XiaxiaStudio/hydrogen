#pragma once

#include <cstdint>

#include "arm64.hpp"

// ---------------------------------------------------------------------------
// Hydrogen native backend: Map<K, V> runtime (AArch64 machine code).
//
// Emits the h_rt_map_* labels listed below. Call after emitNativeRuntime(a),
// which provides h_rt_alloc / h_rt_realloc / h_rt_arr_new / h_rt_arr_push /
// h_rt_write / h_rt_panic / h_rt_exit / ... (labels resolve globally, so call
// order does not matter as long as both runtime modules are emitted).
//
// Object layout
// -------------
// Map header (32 bytes, allocated with h_rt_alloc, never moves):
//   [ 0] u64 len       number of live entries (0..cap)
//   [ 8] u64 cap       entry capacity (0, 4, 8, 16, 32, ...)
//   [16] u64 entries   pointer to entry array (0 while cap == 0)
//   [24] u64 reserved  always 0
//
// Entry array: `cap` entries of 16 bytes each (stride 16):
//   [ 0] u64 key       raw 8-byte H slot
//   [ 8] u64 value     raw 8-byte H slot
// The entry array is grown with h_rt_realloc (old buffer is not freed; the
// capacity never shrinks). The header never moves, so callers keep using the
// same map pointer across inserts/removes that trigger growth.
//
// H values are uniform 8-byte slots: Int/Bool raw values, Float IEEE-754 bit
// pattern, String/Array/Struct/Enum/Map/Closure heap pointers. The Map runtime
// treats key and value slots as opaque 64-bit words and never interprets them.
//
// ABI and callbacks
// -----------------
// Same as the rest of the native backend: arguments in x0..x7, results in x0
// (second result in x1), `bl` to call, `ret` to return. Every h_rt_map_*
// function preserves x19-x30 and SP; x0-x18 may be clobbered.
//
// Callbacks are raw code addresses invoked with `blr`:
//   eq_fn(x0 = stored_key, x1 = query_key) -> x0 != 0 if equal, else 0
//   clone_fn(x0 = slot)                    -> x0 cloned slot
// Callbacks must preserve x19-x30 and SP. For convenience eq_fn == 0 means
// "compare the two 64-bit key slots with a raw integer equality compare" (use
// it for Int/Bool keys; String keys pass e.g. h_rt_str_eq, which already has
// the right signature). clone_fn == 0 means identity: the slot is copied
// unchanged (shallow copy).
//
// Public labels (all emitted by emitNativeMapRuntime)
// ---------------------------------------------------
//   h_rt_map_new(x0 = cap_hint) -> x0 = map
//       Creates an empty map. cap_hint > 0 preallocates that many entry slots;
//       cap_hint <= 0 leaves entries = 0 and allocates on first insert.
//       Absurdly large hints are clamped to 2^36 entries (allocation then
//       panics "out of memory" rather than overflowing the byte count).
//   h_rt_map_len(x0 = map) -> x0 = len
//   h_rt_map_clear(x0 = map) -> (void)
//       Sets len = 0; keeps cap and the entry buffer for reuse.
//   h_rt_map_get(x0 = map, x1 = key, x2 = eq_fn) -> x0 = value, x1 = found(0/1)
//       Not found: x0 = 0, x1 = 0.
//   h_rt_map_contains(x0 = map, x1 = key, x2 = eq_fn) -> x0 = 0/1
//   h_rt_map_set(x0 = map, x1 = key, x2 = value, x3 = eq_fn)
//       -> x0 = old_value, x1 = replaced(0/1)
//       If an equal key exists, only its value slot is replaced (the stored
//       key slot is kept; like C++ unordered_map::insert_or_assign) and the
//       previous value plus replaced = 1 are returned. Otherwise a new entry
//       is appended (growing the entry array if full: 0 -> 4 -> 8 -> 16 ...)
//       and old_value = 0, replaced = 0 are returned. Values are stored as-is
//       (no clone_fn on set).
//   h_rt_map_remove(x0 = map, x1 = key, x2 = eq_fn) -> x0 = old_value, x1 = found(0/1)
//       Removes the matching entry by moving the last entry into the hole
//       (entry order is not preserved). Not found: x0 = 0, x1 = 0.
//   h_rt_map_keys(x0 = map, x1 = clone_key_fn_or_0) -> x0 = Array
//       Returns a new Array (h_rt_arr layout: [0]=len, [8]=cap, [16..]=8-byte
//       slots) holding the keys in current storage order. Each key is passed
//       through clone_key_fn when non-zero. The array is preallocated to len.
//   h_rt_map_values(x0 = map, x1 = clone_val_fn_or_0) -> x0 = Array
//       Same for values.
//   h_rt_map_clone(x0 = map, x1 = eq_fn, x2 = clone_key_fn, x3 = clone_val_fn)
//       -> x0 = new map
//       Deep copy: allocates a new map with capacity len and appends every
//       entry with key/value passed through the clone callbacks (0 = identity,
//       i.e. shallow copy). The new map's entry array is independent of the
//       source; cloned keys/values are independent when clone callbacks
//       allocate fresh objects. Since a map's keys are unique under eq_fn,
//       entries are appended directly rather than re-hashed/re-compared, so
//       eq_fn is accepted for ABI symmetry and is currently unused. Map
//       order is preserved.
//
// Implementation notes / limitations
// ----------------------------------
// * Linear scan (O(n) per get/contains/set/remove) using eq_fn: no hashing,
//   no hash callback, and keys need not be hashable. Correctness first.
// * Lookup calls eq_fn(stored_key, query_key) from index 0 upward and stops at
//   the first equal entry; not-found scans all len entries.
// * Memory is never freed (bump allocator). clear/remove only adjust len.
//   Old entry buffers left behind by growth are likewise unreachable but not
//   freed.
// * Capacity growth doubles (0 -> 4 -> 8 -> 16 -> ...); no overflow guard is
//   needed for realistic sizes because allocation panics with "out of memory"
//   first.
// * eq_fn/clone_fn are raw code addresses; a closure object pointer is not
//   interpreted or unwrapped.
// * Traversal state lives in callee-saved registers, so callbacks may freely
//   call back into the Map runtime (e.g. on another map). Callbacks must not
//   mutate the map currently being traversed by keys/values/clone.
// ---------------------------------------------------------------------------
void emitNativeMapRuntime(a64::Asm& a);

// ---------------------------------------------------------------------------
// Hydrogen native backend: Set<T> runtime (AArch64 machine code).
//
// Emits the h_rt_set_* labels. Call after emitNativeMapRuntime(a) (set
// helpers use h_rt_map__eq for equality callbacks and h_rt_arr_new /
// h_rt_arr_push for values(); the shared h_rt_alloc / h_rt_realloc /
// h_rt_panic helpers come from emitNativeRuntime).
//
// Object layout
// -------------
// Set header (32 bytes, bump allocated, never moves):
//   [ 0] u64 len       number of live elements (0..cap)
//   [ 8] u64 cap       element capacity (0, 4, 8, 16, ...)
//   [16] u64 entries   pointer to element array (0 while cap == 0)
//   [24] u64 reserved  always 0
//
// Entries: `cap` entries of 8 bytes each (one raw H value slot).
//
// Semantics: a linear-scan ordered set. Elements are unique under the
// equality callback eq_fn (x0 = stored, x1 = query -> 0/1); Float equality is
// the native fcmp EQ (so +0.0 == -0.0 and NaN is unequal to itself, exactly
// like Map keys). Insertion order is preserved: insert appends a new element
// at the end, remove closes the hole by shifting later elements left, and
// values()/iter() yield elements in that order. Bias toward correctness:
// O(n) lookup, no hashing.
//
// Public labels (all emitted by emitNativeSetRuntime)
// ---------------------------------------------------
//   h_rt_set_new(x0 = cap_hint) -> x0 = set
//       Empty set; cap_hint > 0 preallocates entry slots (negative = 0,
//       absurd hints clamped to 2^36 entries like Map).
//   h_rt_set_len(x0 = set) -> x0 = len
//   h_rt_set_clear(x0 = set) -> (void)
//       len = 0; keeps cap and the entry buffer.
//   h_rt_set_contains(x0 = set, x1 = value, x2 = eq_fn) -> x0 = 0/1
//   h_rt_set_insert(x0 = set, x1 = value, x2 = eq_fn) -> x0 = inserted(0/1)
//       If an equal element exists nothing changes and 0 is returned;
//       otherwise the slot is appended and 1 is returned. Values are stored
//       as-is (no clone callback: the caller passes an owned/cloned value).
//   h_rt_set_remove(x0 = set, x1 = value, x2 = eq_fn) -> x0 = removed(0/1)
//       Removes the matching entry and shifts later entries left (order is
//       preserved). Not found: 0. Duplicate-free invariant: at most one match.
//   h_rt_set_values(x0 = set, x1 = clone_fn_or_0) -> x0 = Array
//       New ordinary 8-byte-slot Array holding the elements in insertion
//       order, each passed through clone_fn when non-zero. (Bool sets are
//       converted to the bit-packed representation by codegen, like
//       Map.keys() for Map<Bool, _>.)
//   h_rt_set_clone(x0 = set, x1 = clone_fn_or_0) -> x0 = new set
//       Deep copy preserving insertion order. The new set's entry buffer is
//       independent; elements are cloned when clone_fn is non-zero. Since the
//       source has unique elements, entries are appended directly without
//       equality checks.
//
// Limitations: memory is never freed (bump allocator); linear scan (no
// hashing); the eq/clone callbacks are raw code addresses that must preserve
// x19-x30 and SP; callbacks must not mutate the set being traversed.
// ---------------------------------------------------------------------------
void emitNativeSetRuntime(a64::Asm& a);
