#include "nanozip/errors.hpp"

namespace nanozip {

std::string error_name(ErrorCode code) {
    switch (code) {
        case ErrorCode::Ok:
            return "OK";
        case ErrorCode::FileNotFound:
            return "FILE_NOT_FOUND";
        case ErrorCode::EmptyInput:
            return "EMPTY_INPUT";
        case ErrorCode::ReadError:
            return "READ_ERROR";
        case ErrorCode::WriteError:
            return "WRITE_ERROR";
        case ErrorCode::BadMagic:
            return "BAD_MAGIC";
        case ErrorCode::UnsupportedVersion:
            return "UNSUPPORTED_VERSION";
        case ErrorCode::HeaderCorrupt:
            return "HEADER_CORRUPT";
        case ErrorCode::DataCorrupt:
            return "DATA_CORRUPT";
        case ErrorCode::Truncated:
            return "TRUNCATED";
        case ErrorCode::SizeLimit:
            return "SIZE_LIMIT";
        case ErrorCode::UnsupportedType:
            return "UNSUPPORTED_TYPE";
        case ErrorCode::BadPassword:
            return "BAD_PASSWORD";
        case ErrorCode::PortReserved:
            return "PORT_RESERVED";
        case ErrorCode::UploadTooLarge:
            return "UPLOAD_TOO_LARGE";
        case ErrorCode::Cancelled:
            return "CANCELLED";
    }
    return "UNKNOWN";
}

}  // namespace nanozip
