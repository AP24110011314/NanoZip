#pragma once

#include "nanozip/errors.hpp"

namespace nanozip {

inline constexpr const char* kVersion = "1.0.0";
inline constexpr int kDefaultPort = 8080;

[[nodiscard]] const char* version() noexcept;

}  // namespace nanozip
