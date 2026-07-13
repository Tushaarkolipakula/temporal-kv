#include "lsm_engine.h"
#include <chrono>
#include <random>
#include <vector>
#include <algorithm>
#include <iostream>
#include <iomanip>
#include <fstream>
#include <cstdio>
#include <filesystem>

using namespace tkv;
namespace fs = std::filesystem;
using Clock = std::chrono::high_resolution_clock;

static double ms(Clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

static size_t peakRssKB() {
    std::ifstream in("/proc/self/status");
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("VmHWM:", 0) == 0) {
            size_t kb = 0;
            sscanf(line.c_str(), "VmHWM: %zu kB", &kb);
            return kb;
        }
    }
    return 0;
}

static double percentile(std::vector<double>& sorted_ms, double pct) {
    if (sorted_ms.empty()) return 0.0;
    size_t idx = static_cast<size_t>(pct * (sorted_ms.size() - 1));
    return sorted_ms[idx];
}

int main() {
    const std::string dir = "./bench_data";
    fs::remove_all(dir);

    const int NUM_KEYS = 50'000;
    const int VERSIONS_PER_KEY = 4;     // average versions written per key
    const int TOTAL_WRITES = NUM_KEYS * VERSIONS_PER_KEY;
    const int NUM_POINT_READS = 5000;
    const int NUM_TIME_TRAVEL_READS = 2000;

    std::mt19937 rng(42);
    std::uniform_int_distribution<int> key_dist(0, NUM_KEYS - 1);

    auto make_key = [](int i) { return "key:" + std::to_string(i); };
    auto make_value = [](int i, int v) {
        return "value_" + std::to_string(i) + "_v" + std::to_string(v) + "_payload_0123456789";
    };

    {
        EngineOptions opts;
        opts.memtable_flush_threshold_bytes = 256 * 1024; // 256KB, forces multiple flushes
        opts.l0_compaction_trigger = 4;
        LSMEngine engine(dir, opts);

        std::cout << "=== Temporal-KV Benchmark ===\n";
        std::cout << "keys=" << NUM_KEYS << " total_writes=" << TOTAL_WRITES << "\n\n";

        // ---- Write throughput ----
        std::vector<Timestamp> ts_for_key(NUM_KEYS, 0);
        auto t0 = Clock::now();
        for (int v = 0; v < VERSIONS_PER_KEY; ++v) {
            for (int i = 0; i < NUM_KEYS; ++i) {
                engine.put(make_key(i), make_value(i, v));
                ts_for_key[i] = engine.now();
            }
        }
        auto t1 = Clock::now();
        double write_ms = ms(t1 - t0);
        double write_qps = TOTAL_WRITES / (write_ms / 1000.0);

        auto stats_before_flush = engine.stats();
        engine.flush();
        auto stats_after_flush = engine.stats();

        std::cout << std::fixed << std::setprecision(2);
        std::cout << "Write throughput:   " << write_qps << " ops/sec"
                  << "  (" << write_ms << " ms total for " << TOTAL_WRITES << " writes)\n";
        std::cout << "SSTables after all flushes+compaction: "
                  << stats_after_flush.sstable_count
                  << "  (flushes=" << stats_after_flush.flush_count
                  << ", compactions=" << stats_after_flush.compaction_count << ")\n\n";

        // ---- Point read latency (latest value) ----
        std::vector<double> read_latencies;
        read_latencies.reserve(NUM_POINT_READS);
        for (int i = 0; i < NUM_POINT_READS; ++i) {
            int k = key_dist(rng);
            auto r0 = Clock::now();
            GetResult r = engine.get(make_key(k));
            auto r1 = Clock::now();
            read_latencies.push_back(ms(r1 - r0));
            if (!r.found) std::cerr << "unexpected miss for " << make_key(k) << "\n";
        }
        std::sort(read_latencies.begin(), read_latencies.end());

        std::cout << "Point read latency (latest value), n=" << NUM_POINT_READS << ":\n";
        std::cout << "  p50=" << percentile(read_latencies, 0.50) << " ms"
                  << "  p95=" << percentile(read_latencies, 0.95) << " ms"
                  << "  p99=" << percentile(read_latencies, 0.99) << " ms\n";
        std::cout << "\n";

        // ---- Time-travel read latency (as-of an earlier version) ----
        std::vector<double> tt_latencies;
        tt_latencies.reserve(NUM_TIME_TRAVEL_READS);
        std::uniform_int_distribution<int> version_dist(0, VERSIONS_PER_KEY - 2);
        for (int i = 0; i < NUM_TIME_TRAVEL_READS; ++i) {
            int k = key_dist(rng);
            // Approximate an early-version timestamp by scaling back from the
            // key's final ts; good enough to land on an older snapshot.
            int back_versions = version_dist(rng) + 1;
            Timestamp as_of = ts_for_key[k] > (Timestamp)(back_versions * NUM_KEYS)
                                  ? ts_for_key[k] - back_versions * NUM_KEYS
                                  : 1;
            auto r0 = Clock::now();
            GetResult r = engine.get(make_key(k), as_of);
            auto r1 = Clock::now();
            tt_latencies.push_back(ms(r1 - r0));
        }
        std::sort(tt_latencies.begin(), tt_latencies.end());
        std::cout << "Time-travel read latency (as-of earlier snapshot), n=" << NUM_TIME_TRAVEL_READS << ":\n";
        std::cout << "  p50=" << percentile(tt_latencies, 0.50) << " ms"
                  << "  p95=" << percentile(tt_latencies, 0.95) << " ms"
                  << "  p99=" << percentile(tt_latencies, 0.99) << " ms\n\n";

        // ---- History query ----
        auto h0 = Clock::now();
        auto hist = engine.history(make_key(key_dist(rng)));
        auto h1 = Clock::now();
        std::cout << "Full version-history query: " << hist.size() << " versions in "
                  << ms(h1 - h0) << " ms\n\n";

        // ---- Memory footprint ----
        std::cout << "Peak RSS: " << (peakRssKB() / 1024.0) << " MB\n";

        auto final_stats = engine.stats();
        std::cout << "Final state: sstables=" << final_stats.sstable_count
                  << " flushes=" << final_stats.flush_count
                  << " compactions=" << final_stats.compaction_count << "\n";
    }

    fs::remove_all(dir);
    return 0;
}
