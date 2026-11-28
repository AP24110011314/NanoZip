#include "nanozip/huffman.hpp"

#include <algorithm>
#include <queue>
#include <utility>
#include <vector>

namespace nanozip {

namespace {

struct NodePtrGreater {
    bool operator()(const HuffmanNode* a, const HuffmanNode* b) const noexcept {
        if (a->weight != b->weight) {
            return a->weight > b->weight;
        }
        if (a->min_symbol != b->min_symbol) {
            return a->min_symbol > b->min_symbol;
        }
        return a->order > b->order;
    }
};

void assign_depths(const HuffmanNode* node, uint8_t depth, CodeLengths& lengths, uint8_t& max_len) {
    if (node == nullptr) {
        return;
    }
    if (node->is_leaf()) {
        const uint8_t len = (depth == 0) ? 1 : depth;
        lengths[static_cast<std::size_t>(node->symbol)] = len;
        max_len = std::max(max_len, len);
        return;
    }
    assign_depths(node->left.get(), static_cast<uint8_t>(depth + 1), lengths, max_len);
    assign_depths(node->right.get(), static_cast<uint8_t>(depth + 1), lengths, max_len);
}

}  // namespace

HuffmanTreeResult HuffmanBuilder::build(const Frequencies& freq) {
    HuffmanTreeResult result;
    result.unique_symbols = freq.unique_symbols;

    if (freq.total_bytes == 0 || freq.unique_symbols == 0) {
        return result;
    }

    // Own nodes in a temporary vector of unique_ptr, push raw pointers into min-heap.
    // At the end, the single remaining root owns the entire tree.
    std::vector<std::unique_ptr<HuffmanNode>> pool;
    pool.reserve(512);

    std::priority_queue<HuffmanNode*, std::vector<HuffmanNode*>, NodePtrGreater> pq;
    uint32_t next_order = 0;

    for (uint16_t sym = 0; sym < 256; ++sym) {
        const uint64_t w = freq.counts[sym];
        if (w == 0) {
            continue;
        }
        auto node = std::make_unique<HuffmanNode>();
        node->weight = w;
        node->symbol = static_cast<int16_t>(sym);
        node->min_symbol = sym;
        node->order = next_order++;
        pq.push(node.get());
        pool.push_back(std::move(node));
    }

    if (pq.size() == 1) {
        HuffmanNode* only = pq.top();
        for (auto& ptr : pool) {
            if (ptr.get() == only) {
                result.root = std::move(ptr);
                break;
            }
        }
        result.lengths[static_cast<std::size_t>(result.root->symbol)] = 1;
        result.max_length = 1;
        return result;
    }

    auto take_from_pool = [&pool](HuffmanNode* raw) -> std::unique_ptr<HuffmanNode> {
        for (auto& ptr : pool) {
            if (ptr.get() == raw) {
                return std::move(ptr);
            }
        }
        return nullptr;
    };

    while (pq.size() > 1) {
        HuffmanNode* left_raw = pq.top();
        pq.pop();
        HuffmanNode* right_raw = pq.top();
        pq.pop();

        auto parent = std::make_unique<HuffmanNode>();
        parent->weight = left_raw->weight + right_raw->weight;
        parent->symbol = -1;
        parent->min_symbol = std::min(left_raw->min_symbol, right_raw->min_symbol);
        parent->order = next_order++;

        MergeStep step;
        step.left_weight = left_raw->weight;
        step.left_symbol = left_raw->symbol;
        step.left_id = left_raw->order;
        step.right_weight = right_raw->weight;
        step.right_symbol = right_raw->symbol;
        step.right_id = right_raw->order;
        step.merged_weight = parent->weight;
        step.merged_id = parent->order;
        result.steps.push_back(step);

        parent->left = take_from_pool(left_raw);
        parent->right = take_from_pool(right_raw);

        pq.push(parent.get());
        pool.push_back(std::move(parent));
    }

    result.root = take_from_pool(pq.top());
    assign_depths(result.root.get(), 0, result.lengths, result.max_length);
    return result;
}

CodeLengths HuffmanBuilder::build_length_limited(const Frequencies& freq, uint8_t max_bits) {
    CodeLengths lengths{};
    if (freq.total_bytes == 0 || freq.unique_symbols == 0) {
        return lengths;
    }

    // Fast path: if unconstrained Huffman already fits within max_bits, reuse it.
    const HuffmanTreeResult unconstrained = build(freq);
    if (unconstrained.max_length <= max_bits) {
        return unconstrained.lengths;
    }

    // Package-Merge algorithm (Larmore & Hirschberg) for optimal length-limited codes.
    struct LeafItem {
        uint64_t weight;
        uint8_t symbol;
    };
    std::vector<LeafItem> leaves;
    leaves.reserve(freq.unique_symbols);
    for (uint16_t s = 0; s < 256; ++s) {
        if (freq.counts[s] > 0) {
            leaves.push_back(LeafItem{freq.counts[s], static_cast<uint8_t>(s)});
        }
    }
    std::sort(leaves.begin(), leaves.end(), [](const LeafItem& a, const LeafItem& b) {
        if (a.weight != b.weight) {
            return a.weight < b.weight;
        }
        return a.symbol < b.symbol;
    });

    if (leaves.size() == 1) {
        lengths[leaves[0].symbol] = 1;
        return lengths;
    }

    struct PkgNode {
        uint64_t weight = 0;
        int16_t symbol = -1;
        int32_t left = -1;
        int32_t right = -1;
    };

    std::vector<PkgNode> pool;
    pool.reserve(static_cast<std::size_t>(max_bits) * leaves.size() * 2 + leaves.size());
    std::vector<int32_t> current;

    for (uint8_t level = 0; level < max_bits; ++level) {
        std::vector<int32_t> packages;
        packages.reserve(current.size() / 2);
        for (std::size_t i = 0; i + 1 < current.size(); i += 2) {
            const int32_t l_idx = current[i];
            const int32_t r_idx = current[i + 1];
            const uint64_t w_sum = pool[static_cast<std::size_t>(l_idx)].weight +
                                   pool[static_cast<std::size_t>(r_idx)].weight;
            const int32_t idx = static_cast<int32_t>(pool.size());
            pool.push_back(PkgNode{w_sum, -1, l_idx, r_idx});
            packages.push_back(idx);
        }

        // Merge sorted leaves and sorted packages.
        std::vector<int32_t> next;
        next.reserve(leaves.size() + packages.size());
        std::size_t li = 0;
        std::size_t pi = 0;
        while (li < leaves.size() || pi < packages.size()) {
            const bool take_leaf =
                (pi == packages.size()) ||
                (li < leaves.size() &&
                 leaves[li].weight <= pool[static_cast<std::size_t>(packages[pi])].weight);
            if (take_leaf) {
                const int32_t idx = static_cast<int32_t>(pool.size());
                pool.push_back(
                    PkgNode{leaves[li].weight, static_cast<int16_t>(leaves[li].symbol), -1, -1});
                next.push_back(idx);
                ++li;
            } else {
                next.push_back(packages[pi]);
                ++pi;
            }
        }
        current = std::move(next);
    }

    const std::size_t take_count = 2 * leaves.size() - 2;
    std::vector<int32_t> stack;
    stack.reserve(take_count * 4);
    for (std::size_t i = 0; i < take_count && i < current.size(); ++i) {
        stack.push_back(current[i]);
    }
    while (!stack.empty()) {
        const int32_t idx = stack.back();
        stack.pop_back();
        const PkgNode& node = pool[static_cast<std::size_t>(idx)];
        if (node.symbol >= 0) {
            ++lengths[static_cast<std::size_t>(node.symbol)];
        } else {
            if (node.left >= 0) {
                stack.push_back(node.left);
            }
            if (node.right >= 0) {
                stack.push_back(node.right);
            }
        }
    }

    return lengths;
}

}  // namespace nanozip
