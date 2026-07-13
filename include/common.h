#pragma once
#include <string>
#include <cstdint>
#include <optional>

namespace tkv {

using Timestamp = uint64_t;
constexpr Timestamp TS_MAX = UINT64_MAX;

// A single versioned record. Every write (put or delete) creates a new
// Entry rather than mutating an old one -- this is what makes the store
// "temporal": old versions are never overwritten, only superseded.
struct Entry {
    std::string key;
    Timestamp   ts;
    std::string value;   // ignored if deleted == true
    bool        deleted; // tombstone marker

    Entry() = default;
    Entry(std::string k, Timestamp t, std::string v, bool d)
        : key(std::move(k)), ts(t), value(std::move(v)), deleted(d) {}
};

// Ordering used everywhere in the engine: keys ascending, and within the
// same key, timestamps descending. This means the *newest* version of a
// key is always encountered first when scanning forward, so an as-of
// query can stop at the first version whose ts <= as_of.
struct EntryOrder {
    bool operator()(const Entry& a, const Entry& b) const {
        if (a.key != b.key) return a.key < b.key;
        return a.ts > b.ts;
    }
};

struct GetResult {
    bool found = false;
    bool deleted = false;
    std::string value;
    Timestamp ts = 0;
};

} // namespace tkv
