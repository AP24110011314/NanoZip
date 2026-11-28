#pragma once

#include <string>
#include <utility>

namespace nanozip {

enum class ErrorCode : int {
    Ok = 0,
    FileNotFound = 1001,
    EmptyInput = 1002,
    ReadError = 1003,
    WriteError = 1004,
    BadMagic = 2001,
    UnsupportedVersion = 2002,
    HeaderCorrupt = 2003,
    DataCorrupt = 2004,
    Truncated = 2005,
    SizeLimit = 2006,
    UnsupportedType = 3001,
    BadPassword = 3002,
    PortReserved = 4001,
    UploadTooLarge = 4002,
    Cancelled = 4003
};

struct Error {
    ErrorCode code = ErrorCode::Ok;
    std::string message;
    std::string hint;

    [[nodiscard]] bool ok() const noexcept { return code == ErrorCode::Ok; }
    explicit operator bool() const noexcept { return !ok(); }
};

[[nodiscard]] std::string error_name(ErrorCode code);

template <typename T>
class Result {
public:
    static Result success(T value) { return Result(std::move(value)); }
    static Result failure(Error err) { return Result(std::move(err), FailureTag{}); }
    static Result failure(ErrorCode code, std::string message, std::string hint = "") {
        return Result(Error{code, std::move(message), std::move(hint)}, FailureTag{});
    }

    [[nodiscard]] bool ok() const noexcept { return error_.ok(); }
    explicit operator bool() const noexcept { return ok(); }

    [[nodiscard]] const T& value() const& { return value_; }
    [[nodiscard]] T& value() & { return value_; }
    [[nodiscard]] T&& value() && { return std::move(value_); }
    [[nodiscard]] const Error& error() const noexcept { return error_; }

private:
    struct FailureTag {};

    explicit Result(T value) : value_(std::move(value)) {}
    Result(Error err, FailureTag) : error_(std::move(err)) {}

    T value_{};
    Error error_{};
};

template <>
class Result<void> {
public:
    static Result success() { return Result(); }
    static Result failure(Error err) { return Result(std::move(err)); }
    static Result failure(ErrorCode code, std::string message, std::string hint = "") {
        return Result(Error{code, std::move(message), std::move(hint)});
    }

    [[nodiscard]] bool ok() const noexcept { return error_.ok(); }
    explicit operator bool() const noexcept { return ok(); }
    [[nodiscard]] const Error& error() const noexcept { return error_; }

private:
    Result() = default;
    explicit Result(Error err) : error_(std::move(err)) {}

    Error error_{};
};

}  // namespace nanozip
