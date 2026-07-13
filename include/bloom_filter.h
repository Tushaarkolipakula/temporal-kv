#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <cmath>
#include <functional>

namespace tkv {

// Standard Bloom filter using double hashing (Kirsch-Mitzenmacher) to
// derive k hash functions from two independent 64-bit hashes. Lets the
// engine skip an entire SSTable file (and the disk seek that would cost)
// when a key is provably absent from it.
class BloomFilter {
public:
    BloomFilter() = default;

    static BloomFilter build(const std::vector<std::string>& keys, double fp_rate = 0.01) {
        size_t n = std::max<size_t>(keys.size(), 1);
        size_t m = static_cast<size_t>(std::ceil(-(double(n) * std::log(fp_rate)) / (std::log(2) * std::log(2))));
        m = std::max<size_t>(m, 8);
        int k = static_cast<int>(std::round((double(m) / n) * std::log(2)));
        k = std::max(1, std::min(k, 16));

        BloomFilter bf;
        bf.bits_.assign(m, false);
        bf.k_ = k;
        for (const auto& key : keys) bf.add(key);
        return bf;
    }

    void add(const std::string& key) {
        auto [h1, h2] = hashes(key);
        for (int i = 0; i < k_; ++i) {
            size_t idx = (h1 + i * h2) % bits_.size();
            bits_[idx] = true;
        }
    }

    bool mightContain(const std::string& key) const {
        if (bits_.empty()) return true; // degenerate: treat as "maybe"
        auto [h1, h2] = hashes(key);
        for (int i = 0; i < k_; ++i) {
            size_t idx = (h1 + i * h2) % bits_.size();
            if (!bits_[idx]) return false;
        }
        return true;
    }

    const std::vector<bool>& bits() const { return bits_; }
    int numHashes() const { return k_; }

    static BloomFilter fromBits(std::vector<bool> bits, int k) {
        BloomFilter bf;
        bf.bits_ = std::move(bits);
        bf.k_ = k;
        return bf;
    }

private:
    std::pair<size_t, size_t> hashes(const std::string& key) const {
        std::hash<std::string> hasher;
        size_t h1 = hasher(key);
        // second, independent-ish hash via FNV-1a
        size_t h2 = 1469598103934665603ULL;
        for (unsigned char c : key) {
            h2 ^= c;
            h2 *= 1099511628211ULL;
        }
        return {h1, h2 | 1}; // ensure h2 is odd -> better spread with modulo
    }

    std::vector<bool> bits_;
    int k_ = 1;
};

} // namespace tkv
