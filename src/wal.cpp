#include "wal.h"
#include "serde.h"
#include <stdexcept>

namespace tkv {

WriteAheadLog::WriteAheadLog(const std::string& path) : path_(path) {
    out_.open(path_, std::ios::binary | std::ios::app);
    if (!out_) throw std::runtime_error("failed to open WAL file: " + path_);
}

WriteAheadLog::~WriteAheadLog() {
    if (out_.is_open()) out_.close();
}

void WriteAheadLog::append(const Entry& e) {
    writeEntryBin(out_, e);
    out_.flush();
}

void WriteAheadLog::flushToDisk() {
    out_.flush();
}

void WriteAheadLog::replay(const std::function<void(const Entry&)>& callback) {
    std::ifstream in(path_, std::ios::binary);
    if (!in) return;
    Entry e;
    while (readEntryBin(in, e)) {
        callback(e);
    }
}

void WriteAheadLog::truncate() {
    out_.close();
    out_.open(path_, std::ios::binary | std::ios::trunc);
}

} // namespace tkv
