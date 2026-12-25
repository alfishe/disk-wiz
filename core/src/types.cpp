#include "wtng/types.hpp"

namespace wtng {

const char* to_string(ScanError e) {
    switch (e) {
        case ScanError::Ok:               return "ok";
        case ScanError::AccessDenied:     return "access denied";
        case ScanError::NotSupported:     return "not supported";
        case ScanError::Cancelled:        return "cancelled";
        case ScanError::Io:               return "I/O error";
        case ScanError::TooManyAnomalies: return "too many corrupt records";
        case ScanError::NoCache:          return "no cache";
        case ScanError::Unsupported:      return "unsupported";
    }
    return "unknown";
}

} // namespace wtng
