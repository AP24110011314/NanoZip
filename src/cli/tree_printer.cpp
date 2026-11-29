#include "cli/tree_printer.hpp"

#include "json.hpp"

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <vector>

namespace nanozip::cli {

namespace {

void print_tree_node(std::ostream& out, const HuffmanNode* node, const std::string& prefix,
                     bool is_last, const std::string& edge_label) {
    if (node == nullptr) {
        return;
    }

    out << prefix << (is_last ? "└── " : "├── ");
    if (!edge_label.empty()) {
        out << '[' << edge_label << "] ";
    }

    if (node->is_leaf()) {
        const auto b = static_cast<uint8_t>(node->symbol);
        out << format_byte_label(b) << " (w=" << node->weight << ")\n";
        return;
    }

    out << "* (w=" << node->weight << ")\n";
    const std::string child_prefix = prefix + (is_last ? "    " : "│   ");
    if (node->left && node->right) {
        print_tree_node(out, node->left.get(), child_prefix, false, "0");
        print_tree_node(out, node->right.get(), child_prefix, true, "1");
    } else if (node->left) {
        print_tree_node(out, node->left.get(), child_prefix, true, "0");
    } else if (node->right) {
        print_tree_node(out, node->right.get(), child_prefix, true, "1");
    }
}

}  // namespace

std::string format_byte_label(uint8_t byte) {
    if (byte == '\n') {
        return "0x0A (LF)";
    }
    if (byte == '\r') {
        return "0x0D (CR)";
    }
    if (byte == '\t') {
        return "0x09 (TAB)";
    }
    if (byte == ' ') {
        return "0x20 (SPACE)";
    }
    if (byte >= 0x21 && byte <= 0x7E) {
        return std::string(1, static_cast<char>(byte));
    }
    std::ostringstream oss;
    oss << "0x" << std::uppercase << std::hex << std::setw(2) << std::setfill('0')
        << static_cast<int>(byte);
    return oss.str();
}

std::string format_code_bits(uint64_t code, uint8_t length) {
    if (length == 0) {
        return "";
    }
    std::string bits;
    bits.reserve(length);
    for (int i = static_cast<int>(length) - 1; i >= 0; --i) {
        bits.push_back(((code >> i) & 1ULL) != 0ULL ? '1' : '0');
    }
    return bits;
}

void print_codes(std::ostream& out, const Frequencies& freq, const CodeLengths& lengths,
                 const CodeTable& codes, CodesFormat format) {
    struct Row {
        uint8_t byte;
        std::string label;
        uint64_t count;
        uint8_t length;
        std::string code;
        uint64_t bits;
    };

    std::vector<Row> rows;
    rows.reserve(freq.unique_symbols);
    uint64_t total_bits = 0;

    for (uint16_t s = 0; s < 256; ++s) {
        if (freq.counts[s] == 0) {
            continue;
        }
        const uint8_t len = lengths[s];
        const uint64_t bits = freq.counts[s] * static_cast<uint64_t>(len);
        total_bits += bits;
        rows.push_back(Row{
            static_cast<uint8_t>(s),
            format_byte_label(static_cast<uint8_t>(s)),
            freq.counts[s],
            len,
            format_code_bits(codes[s].code, len),
            bits,
        });
    }

    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.length != b.length) {
            return a.length < b.length;
        }
        return a.byte < b.byte;
    });

    if (format == CodesFormat::Json) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& r : rows) {
            arr.push_back({{"byte", r.byte},
                           {"char", r.label},
                           {"count", r.count},
                           {"length", r.length},
                           {"code", r.code},
                           {"bits", r.bits}});
        }
        nlohmann::json root = {{"size", freq.total_bytes},
                               {"unique", freq.unique_symbols},
                               {"entropy", freq.entropy},
                               {"totalBits", total_bits},
                               {"codes", arr}};
        out << root.dump(2) << '\n';
        return;
    }

    if (format == CodesFormat::Csv) {
        out << "byte,char,count,length,code,bits\n";
        for (const auto& r : rows) {
            std::string escaped = r.label;
            if (escaped.find(',') != std::string::npos || escaped.find('"') != std::string::npos) {
                std::string q = "\"";
                for (char c : escaped) {
                    if (c == '"') {
                        q += "\"\"";
                    } else {
                        q.push_back(c);
                    }
                }
                q.push_back('"');
                escaped = std::move(q);
            }
            out << static_cast<int>(r.byte) << ',' << escaped << ',' << r.count << ','
                << static_cast<int>(r.length) << ',' << r.code << ',' << r.bits << '\n';
        }
        return;
    }

    // Table format
    out << "Byte  Symbol        Count       Len  Code             Bits\n";
    out << "----  ------------  ----------  ---  ---------------  ----------\n";
    for (const auto& r : rows) {
        out << std::setw(4) << static_cast<int>(r.byte) << "  " << std::left << std::setw(12)
            << r.label << "  " << std::right << std::setw(10) << r.count << "  " << std::setw(3)
            << static_cast<int>(r.length) << "  " << std::left << std::setw(15) << r.code << "  "
            << std::right << std::setw(10) << r.bits << '\n';
    }
    out << "\nTotal bytes: " << freq.total_bytes << " (" << (freq.total_bytes * 8) << " bits)"
        << " -> Encoded: " << total_bits << " bits (" << ((total_bits + 7) / 8) << " bytes)"
        << " | Entropy: " << std::fixed << std::setprecision(3) << freq.entropy << " bits/byte\n";
}

void print_ascii_tree(std::ostream& out, const HuffmanTreeResult& tree, const Frequencies& freq) {
    if (!tree.root) {
        out << "(empty input: no Huffman tree)\n";
        return;
    }

    out << "Huffman Tree (symbols=" << freq.unique_symbols << ", total=" << freq.total_bytes
        << " bytes, maxLen=" << static_cast<int>(tree.max_length) << ")\n";
    if (tree.root->is_leaf()) {
        out << "└── [0] " << format_byte_label(static_cast<uint8_t>(tree.root->symbol))
            << " (w=" << tree.root->weight << ")\n";
        return;
    }

    out << "* (w=" << tree.root->weight << ")\n";
    if (tree.root->left && tree.root->right) {
        print_tree_node(out, tree.root->left.get(), "", false, "0");
        print_tree_node(out, tree.root->right.get(), "", true, "1");
    } else if (tree.root->left) {
        print_tree_node(out, tree.root->left.get(), "", true, "0");
    } else if (tree.root->right) {
        print_tree_node(out, tree.root->right.get(), "", true, "1");
    }
}

}  // namespace nanozip::cli
