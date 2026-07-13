#pragma once
#include "common.h"
#include <string>
#include <fstream>
#include <functional>

namespace tkv {

// Append-only log written before every memtable mutation. On restart the
// engine replays this file to reconstruct the memtable exactly as it was
// before a crash -- the durability half of the classic WAL+memtable pair.
class WriteAheadLog {
public:
    explicit WriteAheadLog(const std::string& path);
    ~WriteAheadLog();

    void append(const Entry& e);
    void replay(const std::function<void(const Entry&)>& callback);
    void truncate(); // called after a successful flush to SSTable
    void flushToDisk();

private:
    std::string path_;
    std::ofstream out_;
};

} // namespace tkv
