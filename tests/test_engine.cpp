// Lightweight assertion-based test suite (no external test framework
// dependency). Run via `ctest` or directly as `./tkv_tests`.
#include "lsm_engine.h"
#include <iostream>
#include <cassert>
#include <filesystem>

using namespace tkv;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL: " << #cond << " at " << __FILE__ << ":" << __LINE__ << "\n"; \
        ++failures; \
    } \
} while (0)

static void test_basic_put_get() {
    std::string dir = "./test_data_basic";
    fs::remove_all(dir);
    {
        LSMEngine e(dir);
        e.put("a", "1");
        e.put("b", "2");
        auto r = e.get("a");
        CHECK(r.found && !r.deleted && r.value == "1");
        r = e.get("missing");
        CHECK(!r.found);
    }
    fs::remove_all(dir);
}

static void test_mvcc_time_travel() {
    std::string dir = "./test_data_mvcc";
    fs::remove_all(dir);
    {
        LSMEngine e(dir);
        e.put("x", "v1");
        Timestamp ts1 = e.now();
        e.put("x", "v2");
        Timestamp ts2 = e.now();
        e.put("x", "v3");
        Timestamp ts3 = e.now();

        CHECK(e.get("x", ts1).value == "v1");
        CHECK(e.get("x", ts2).value == "v2");
        CHECK(e.get("x", ts3).value == "v3");
        CHECK(e.get("x").value == "v3"); // default = latest

        auto hist = e.history("x");
        CHECK(hist.size() == 3);
        CHECK(hist[0].value == "v3"); // newest first
        CHECK(hist[2].value == "v1");
    }
    fs::remove_all(dir);
}

static void test_delete_tombstone() {
    std::string dir = "./test_data_delete";
    fs::remove_all(dir);
    {
        LSMEngine e(dir);
        e.put("k", "v");
        Timestamp before_delete = e.now();
        e.remove("k");
        auto r = e.get("k");
        CHECK(r.found && r.deleted);
        auto old = e.get("k", before_delete);
        CHECK(old.found && !old.deleted && old.value == "v");
    }
    fs::remove_all(dir);
}

static void test_flush_and_read_from_sstable() {
    std::string dir = "./test_data_flush";
    fs::remove_all(dir);
    {
        LSMEngine e(dir);
        for (int i = 0; i < 100; ++i) e.put("key" + std::to_string(i), "val" + std::to_string(i));
        e.flush();
        auto stats = e.stats();
        CHECK(stats.memtable_entries == 0);
        CHECK(stats.sstable_count == 1);
        for (int i = 0; i < 100; ++i) {
            auto r = e.get("key" + std::to_string(i));
            CHECK(r.found && r.value == "val" + std::to_string(i));
        }
    }
    fs::remove_all(dir);
}

static void test_compaction_preserves_data() {
    std::string dir = "./test_data_compaction";
    fs::remove_all(dir);
    {
        EngineOptions opts;
        opts.l0_compaction_trigger = 3;
        LSMEngine e(dir, opts);
        for (int batch = 0; batch < 3; ++batch) {
            for (int i = 0; i < 20; ++i) {
                e.put("bk" + std::to_string(i), "b" + std::to_string(batch));
            }
            e.flush();
        }
        auto stats = e.stats();
        CHECK(stats.compaction_count >= 1);
        for (int i = 0; i < 20; ++i) {
            auto r = e.get("bk" + std::to_string(i));
            CHECK(r.found && r.value == "b2"); // latest batch wins
        }
    }
    fs::remove_all(dir);
}

static void test_wal_recovery() {
    std::string dir = "./test_data_recovery";
    fs::remove_all(dir);
    {
        LSMEngine e(dir);
        e.put("r1", "hello");
        e.put("r2", "world");
        // no flush -- data only lives in memtable + WAL
    } // engine destroyed, simulating a crash/restart
    {
        LSMEngine e2(dir); // should replay WAL
        auto r1 = e2.get("r1");
        auto r2 = e2.get("r2");
        CHECK(r1.found && r1.value == "hello");
        CHECK(r2.found && r2.value == "world");
    }
    fs::remove_all(dir);
}

int main() {
    test_basic_put_get();
    test_mvcc_time_travel();
    test_delete_tombstone();
    test_flush_and_read_from_sstable();
    test_compaction_preserves_data();
    test_wal_recovery();

    if (failures == 0) {
        std::cout << "All tests passed.\n";
        return 0;
    }
    std::cout << failures << " test(s) failed.\n";
    return 1;
}
