#include "catch_amalgamated.hpp"
#include "nanozip/sha256.hpp"

#include <string>

TEST_CASE("Sha256 matches NIST test vectors", "[sha256]") {
    REQUIRE(nanozip::Sha256::hex(nullptr, 0) ==
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    const std::string abc = "abc";
    REQUIRE(nanozip::Sha256::hex(reinterpret_cast<const uint8_t*>(abc.data()), abc.size()) ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}
