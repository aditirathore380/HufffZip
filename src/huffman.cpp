#include "huffzip/huffman.hpp"

#include <algorithm>
#include <cmath>
#include <istream>
#include <sstream>

#include "huffzip/min_heap.hpp"
#include "huffzip/utils.hpp"

namespace hz {

Lengths buildCodeLengths(const Freqs& freq) {
    Lengths lengths{};

    struct Node { int left, right, symbol; };
    struct Item { std::uint64_t weight; std::uint32_t order; int node; };
    struct ItemLess {
        bool operator()(const Item& a, const Item& b) const {
            return a.weight != b.weight ? a.weight < b.weight : a.order < b.order;
        }
    };

    std::vector<Node> nodes;
    nodes.reserve(511);
    MinHeap<Item, ItemLess> heap;
    std::uint32_t order = 0;

    for (int s = 0; s < 256; ++s) {
        if (freq[s] == 0) continue;
        nodes.push_back({-1, -1, s});
        heap.push({freq[s], order++, static_cast<int>(nodes.size()) - 1});
    }

    if (heap.empty()) return lengths;
    if (heap.size() == 1) {  // a file with one distinct byte still needs a 1-bit code
        lengths[static_cast<std::size_t>(nodes[0].symbol)] = 1;
        return lengths;
    }

    while (heap.size() > 1) {  // repeatedly merge the two lightest subtrees
        Item a = heap.pop();
        Item b = heap.pop();
        nodes.push_back({a.node, b.node, -1});
        heap.push({a.weight + b.weight, order++, static_cast<int>(nodes.size()) - 1});
    }

    // Leaf depth == code length (iterative DFS, no recursion limits).
    std::vector<std::pair<int, unsigned>> stack;
    stack.push_back({heap.top().node, 0});
    while (!stack.empty()) {
        auto [n, depth] = stack.back();
        stack.pop_back();
        const Node& nd = nodes[static_cast<std::size_t>(n)];
        if (nd.symbol >= 0) {
            lengths[static_cast<std::size_t>(nd.symbol)] = static_cast<std::uint8_t>(depth);
        } else {
            stack.push_back({nd.left, depth + 1});
            stack.push_back({nd.right, depth + 1});
        }
    }
    return lengths;
}

Codes canonicalCodes(const Lengths& lengths) {
    Codes codes{};
    std::vector<int> syms;
    for (int s = 0; s < 256; ++s)
        if (lengths[static_cast<std::size_t>(s)]) syms.push_back(s);
    std::sort(syms.begin(), syms.end(), [&](int a, int b) {
        auto la = lengths[static_cast<std::size_t>(a)], lb = lengths[static_cast<std::size_t>(b)];
        return la != lb ? la < lb : a < b;
    });
    std::uint64_t code = 0;
    unsigned prev = syms.empty() ? 0 : lengths[static_cast<std::size_t>(syms[0])];
    for (int s : syms) {
        unsigned len = lengths[static_cast<std::size_t>(s)];
        code <<= (len - prev);
        prev = len;
        codes[static_cast<std::size_t>(s)] = code++;
    }
    return codes;
}

unsigned maxCodeLength(const Lengths& lengths) {
    return *std::max_element(lengths.begin(), lengths.end());
}

unsigned symbolCount(const Lengths& lengths) {
    unsigned n = 0;
    for (auto l : lengths) n += (l != 0);
    return n;
}

std::uint64_t encodedBits(const Freqs& freq, const Lengths& lengths) {
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < 256; ++i) bits += freq[i] * lengths[i];
    return bits;
}

double entropyBitsPerSymbol(const Freqs& freq) {
    std::uint64_t total = 0;
    for (auto f : freq) total += f;
    if (total == 0) return 0.0;
    double h = 0.0;
    for (auto f : freq) {
        if (!f) continue;
        double p = static_cast<double>(f) / static_cast<double>(total);
        h -= p * std::log2(p);
    }
    return h;
}

void validateLengths(const Lengths& lengths) {
    std::array<std::uint64_t, kMaxCodeLength + 1> cnt{};
    unsigned symbols = 0;
    for (auto l : lengths) {
        if (l == 0) continue;
        if (l > kMaxCodeLength) throw Error("corrupt archive: code length too large");
        ++cnt[l];
        ++symbols;
    }
    if (symbols == 0) throw Error("corrupt archive: empty Huffman table");
    // Kraft inequality: walk down the tree counting free nodes per level.
    std::int64_t avail = 1;
    for (unsigned len = 1; len <= kMaxCodeLength; ++len) {
        avail = avail * 2 - static_cast<std::int64_t>(cnt[len]);
        if (avail < 0) throw Error("corrupt archive: invalid (over-subscribed) Huffman table");
        if (avail > (1 << 20)) avail = 1 << 20;  // can never be exhausted by <=256 symbols
    }
}

std::vector<std::uint8_t> serializeLengths(const Lengths& lengths) {
    std::vector<std::uint8_t> out;
    std::size_t i = 0;
    while (i < 256) {
        if (lengths[i] != 0) {
            out.push_back(lengths[i++]);
        } else {
            std::size_t run = 0;
            while (i + run < 256 && lengths[i + run] == 0 && run < 255) ++run;
            out.push_back(0);
            out.push_back(static_cast<std::uint8_t>(run));
            i += run;
        }
    }
    return out;
}

Lengths deserializeLengths(std::istream& in) {
    Lengths lengths{};
    std::size_t i = 0;
    while (i < 256) {
        int b = in.get();
        if (b == std::istream::traits_type::eof()) throw Error("unexpected end of archive in Huffman table");
        if (b == 0) {
            int run = in.get();
            if (run == std::istream::traits_type::eof()) throw Error("unexpected end of archive in Huffman table");
            if (run == 0 || i + static_cast<std::size_t>(run) > 256) throw Error("corrupt archive: bad Huffman table run");
            i += static_cast<std::size_t>(run);
        } else {
            lengths[i++] = static_cast<std::uint8_t>(b);
        }
    }
    return lengths;
}

std::string toDot(const Lengths& lengths, const Freqs& freq) {
    struct N { int child[2] = {-1, -1}; int symbol = -1; std::uint64_t weight = 0; };
    std::vector<N> t(1);
    Codes codes = canonicalCodes(lengths);
    for (std::size_t s = 0; s < 256; ++s) {
        if (!lengths[s]) continue;
        int node = 0;
        for (int b = lengths[s] - 1; b >= 0; --b) {
            int bit = static_cast<int>((codes[s] >> b) & 1u);
            if (t[static_cast<std::size_t>(node)].child[bit] < 0) {
                int fresh = static_cast<int>(t.size());
                t.emplace_back();
                t[static_cast<std::size_t>(node)].child[bit] = fresh;
            }
            node = t[static_cast<std::size_t>(node)].child[bit];
        }
        t[static_cast<std::size_t>(node)].symbol = static_cast<int>(s);
        t[static_cast<std::size_t>(node)].weight = freq[s];
    }
    // Children always have larger indices than parents, so a reverse sweep sums weights.
    for (std::size_t i = t.size(); i-- > 0;)
        for (int c : t[i].child)
            if (c >= 0) t[i].weight += t[static_cast<std::size_t>(c)].weight;

    std::ostringstream os;
    os << "digraph HuffmanTree {\n  node [fontname=\"Consolas\"];\n";
    for (std::size_t i = 0; i < t.size(); ++i) {
        if (t[i].symbol >= 0)
            os << "  n" << i << " [shape=box, style=filled, fillcolor=\"#d5f5e3\", label=\""
               << symbolName(t[i].symbol) << "\\n" << t[i].weight << "\"];\n";
        else
            os << "  n" << i << " [shape=circle, label=\"" << t[i].weight << "\"];\n";
    }
    for (std::size_t i = 0; i < t.size(); ++i)
        for (int b = 0; b < 2; ++b)
            if (t[i].child[b] >= 0)
                os << "  n" << i << " -> n" << t[i].child[b] << " [label=\"" << b << "\"];\n";
    os << "}\n";
    return os.str();
}

Decoder::Decoder(const Lengths& lengths) {
    validateLengths(lengths);
    maxLen_ = maxCodeLength(lengths);
    for (auto l : lengths)
        if (l) ++count_[l];

    std::vector<int> syms;
    for (int s = 0; s < 256; ++s)
        if (lengths[static_cast<std::size_t>(s)]) syms.push_back(s);
    std::sort(syms.begin(), syms.end(), [&](int a, int b) {
        auto la = lengths[static_cast<std::size_t>(a)], lb = lengths[static_cast<std::size_t>(b)];
        return la != lb ? la < lb : a < b;
    });
    symbols_.reserve(syms.size());
    for (int s : syms) symbols_.push_back(static_cast<std::uint8_t>(s));

    std::uint64_t code = 0;
    std::uint32_t idx = 0;
    for (unsigned len = 1; len <= maxLen_; ++len) {
        code = (code + count_[len - 1]) << 1;  // count_[0] is always 0
        first_[len] = code;
        index_[len] = idx;
        idx += count_[len];
    }
}

}  // namespace hz
