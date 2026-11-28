#include "catch_amalgamated.hpp"
#include "nanozip/bitio.hpp"

#include <vector>

TEST_CASE("BitWriter packs bits MSB-first and pads final byte with zeros", "[bitio]") {
    nanozip::BitWriter writer;
    // Write 0b101 (3 bits) + 0b11001 (5 bits) -> 0b10111001 = 0xB9
    writer.write_bits(0b101, 3);
    writer.write_bits(0b11001, 5);
    // Write 0b11 (2 bits) -> padded to 0b11000000 = 0xC0
    writer.write_bits(0b11, 2);
    writer.flush();

    REQUIRE(writer.bit_count() == 10);
    REQUIRE(writer.bytes() == std::vector<uint8_t>{0xB9, 0xC0});
}

TEST_CASE("BitReader reads and peeks MSB-first across byte boundaries", "[bitio]") {
    // 10 bits: 10111001 11xxxxxx (corrupted padding bits 111111 should be masked)
    const std::vector<uint8_t> buf{0xB9, 0xFF};
    nanozip::BitReader reader(buf, 10);

    REQUIRE(reader.bits_remaining() == 10);
    REQUIRE(reader.peek_bits(3) == 0b101);
    reader.consume_bits(3);

    REQUIRE(reader.peek_bits(5) == 0b11001);
    reader.consume_bits(5);
    REQUIRE(reader.bits_remaining() == 2);

    // Next 2 valid bits are 11, remaining 6 bits in peek(8) must be zero-masked
    REQUIRE(reader.peek_bits(8) == 0b11000000);

    uint8_t b0 = 0;
    uint8_t b1 = 0;
    REQUIRE(reader.read_bit(b0));
    REQUIRE(reader.read_bit(b1));
    REQUIRE(b0 == 1);
    REQUIRE(b1 == 1);
    REQUIRE(reader.eof());
    REQUIRE_FALSE(reader.read_bit(b0));
}
