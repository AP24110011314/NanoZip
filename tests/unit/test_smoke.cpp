#include "catch_amalgamated.hpp"
#include "nanozip/errors.hpp"
#include "nanozip/nanozip.hpp"

TEST_CASE("NanoZip setup smoke test", "[setup]") {
    REQUIRE(std::string(nanozip::version()) == "1.0.0");
    REQUIRE(nanozip::kDefaultPort == 8080);
    REQUIRE(nanozip::error_name(nanozip::ErrorCode::Ok) == "OK");
    REQUIRE(nanozip::error_name(nanozip::ErrorCode::PortReserved) == "PORT_RESERVED");
    REQUIRE(nanozip::error_name(nanozip::ErrorCode::BadMagic) == "BAD_MAGIC");

    auto ok_res = nanozip::Result<int>::success(42);
    REQUIRE(ok_res.ok());
    REQUIRE(ok_res.value() == 42);

    auto err_res = nanozip::Result<int>::failure(nanozip::ErrorCode::BadMagic, "Not a .nzip file");
    REQUIRE_FALSE(err_res.ok());
    REQUIRE(err_res.error().code == nanozip::ErrorCode::BadMagic);
    REQUIRE(err_res.error().message == "Not a .nzip file");
}
