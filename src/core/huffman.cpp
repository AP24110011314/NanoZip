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

}  // namespace nanozip
