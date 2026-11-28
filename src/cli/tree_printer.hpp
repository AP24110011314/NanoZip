#pragma once

#include "nanozip/analyzer.hpp"
#include "nanozip/canonical.hpp"
#include "nanozip/huffman.hpp"

#include <ostream>
#include <string>

namespace nanozip::cli {

enum class CodesFormat {
    Table,
    Json,
    Csv
};

[[nodiscard]] std::string format_byte_label(uint8_t byte);
[[nodiscard]] std::string format_code_bits(uint64_t code, uint8_t length);

void print_codes(std::ostream& out, const Frequencies& freq, const CodeLengths& lengths,
                 const CodeTable& codes, CodesFormat format);

void print_ascii_tree(std::ostream& out, const HuffmanTreeResult& tree, const Frequencies& freq);

}  // namespace nanozip::cli
