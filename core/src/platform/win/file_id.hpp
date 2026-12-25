// platform/win/file_id.hpp — the descriptor OpenFileById takes for a USN journal file reference.
#pragma once

#include "ntfs/usn.hpp"

#include <windows.h>

#include <cstring>

namespace wtng::win {

// NTFS references fit 64 bits; ReFS ones are 128 and need the extended form.
inline FILE_ID_DESCRIPTOR file_id_of(const ntfs::FileRef& ref) {
    FILE_ID_DESCRIPTOR id{};
    id.dwSize = sizeof id;
    if (ref.high == 0) {
        id.Type = FileIdType;
        id.FileId.QuadPart = static_cast<LONGLONG>(ref.low);
    } else {
        id.Type = ExtendedFileIdType;
        std::memcpy(id.ExtendedFileId.Identifier, &ref.low, 8);
        std::memcpy(id.ExtendedFileId.Identifier + 8, &ref.high, 8);
    }
    return id;
}

} // namespace wtng::win
