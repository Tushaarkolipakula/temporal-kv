#include "lsm_engine.h"
#include <iostream>
#include <sstream>
#include <string>

using namespace tkv;

static void printResult(const GetResult& r) {
    if (!r.found) { std::cout << "(not found)\n"; return; }
    if (r.deleted) { std::cout << "(tombstone @ ts=" << r.ts << ")\n"; return; }
    std::cout << r.value << "  (ts=" << r.ts << ")\n";
}

int main(int argc, char** argv) {
    std::string dir = argc > 1 ? argv[1] : "./tkv_data";
    LSMEngine engine(dir);

    std::cout << "temporal-kv> data dir: " << dir << "\n";
    std::cout << "commands: PUT k v | GET k [ts] | DEL k | HISTORY k | FLUSH | COMPACT | STATS | EXIT\n";

    std::string line;
    while (std::cout << "tkv> " && std::getline(std::cin, line)) {
        std::istringstream iss(line);
        std::string cmd;
        iss >> cmd;
        for (auto& c : cmd) c = toupper(c);

        if (cmd == "PUT") {
            std::string k, v;
            iss >> k;
            std::getline(iss, v);
            if (!v.empty() && v[0] == ' ') v.erase(0, 1);
            engine.put(k, v);
            std::cout << "OK (ts=" << engine.now() << ")\n";
        } else if (cmd == "GET") {
            std::string k; uint64_t ts = TS_MAX;
            iss >> k;
            if (iss >> ts) {}
            printResult(engine.get(k, ts));
        } else if (cmd == "DEL") {
            std::string k;
            iss >> k;
            engine.remove(k);
            std::cout << "OK (ts=" << engine.now() << ")\n";
        } else if (cmd == "HISTORY") {
            std::string k;
            iss >> k;
            for (auto& e : engine.history(k)) {
                std::cout << "  ts=" << e.ts << "  "
                          << (e.deleted ? "<deleted>" : e.value) << "\n";
            }
        } else if (cmd == "FLUSH") {
            engine.flush();
            std::cout << "OK\n";
        } else if (cmd == "COMPACT") {
            engine.compact();
            std::cout << "OK\n";
        } else if (cmd == "STATS") {
            auto s = engine.stats();
            std::cout << "memtable_entries=" << s.memtable_entries
                      << " sstables=" << s.sstable_count
                      << " flushes=" << s.flush_count
                      << " compactions=" << s.compaction_count
                      << " logical_clock=" << engine.now() << "\n";
        } else if (cmd == "EXIT" || cmd == "QUIT") {
            break;
        } else if (!cmd.empty()) {
            std::cout << "unknown command: " << cmd << "\n";
        }
    }
    return 0;
}
