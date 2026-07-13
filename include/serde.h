#pragma once
#include "common.h"
#include <iostream>
#include <cstdint>

namespace tkv {

inline void writeEntryBin(std::ostream& out, const Entry& e) {
    uint32_t klen = static_cast<uint32_t>(e.key.size());
    uint32_t vlen = static_cast<uint32_t>(e.value.size());
    uint8_t del = e.deleted ? 1 : 0;
    out.write(reinterpret_cast<const char*>(&klen), sizeof(klen));
    out.write(e.key.data(), klen);
    out.write(reinterpret_cast<const char*>(&e.ts), sizeof(e.ts));
    out.write(reinterpret_cast<const char*>(&del), sizeof(del));
    out.write(reinterpret_cast<const char*>(&vlen), sizeof(vlen));
    if (vlen) out.write(e.value.data(), vlen);
}

// Returns false on clean EOF (no more entries to read).
inline bool readEntryBin(std::istream& in, Entry& out) {
    uint32_t klen;
    if (!in.read(reinterpret_cast<char*>(&klen), sizeof(klen))) return false;
    std::string key(klen, '\0');
    in.read(&key[0], klen);
    Timestamp ts;
    in.read(reinterpret_cast<char*>(&ts), sizeof(ts));
    uint8_t del;
    in.read(reinterpret_cast<char*>(&del), sizeof(del));
    uint32_t vlen;
    in.read(reinterpret_cast<char*>(&vlen), sizeof(vlen));
    std::string value(vlen, '\0');
    if (vlen) in.read(&value[0], vlen);
    out = Entry(key, ts, value, del != 0);
    return true;
}

} // namespace tkv
