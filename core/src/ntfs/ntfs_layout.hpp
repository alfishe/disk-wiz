// ntfs_layout.hpp — NTFS on-disk structure offsets and constants (TDD 01 §3.4-3.6).
// Every offset here is one the verified poc/win-fs-bench parser uses; they are fixed by NTFS.
#pragma once

#include <cstdint>

namespace wtng::ntfs {

inline constexpr std::uint32_t kFileSignature = 0x454C4946;   // "FILE", little-endian
inline constexpr std::uint32_t kAttrEnd       = 0xFFFFFFFF;   // attribute-list terminator
inline constexpr std::uint32_t kRootRecord    = 5;            // NTFS root directory record

// FILE record header field offsets.
namespace rec {
    inline constexpr std::size_t kSignature        = 0x00;   // u32
    inline constexpr std::size_t kUsaOffset        = 0x04;   // u16
    inline constexpr std::size_t kUsaCount         = 0x06;   // u16
    inline constexpr std::size_t kSequenceNumber   = 0x10;   // u16
    inline constexpr std::size_t kHardLinkCount    = 0x12;   // u16
    inline constexpr std::size_t kFirstAttrOffset  = 0x14;   // u16
    inline constexpr std::size_t kFlags            = 0x16;   // u16
    inline constexpr std::size_t kBaseRecordRef    = 0x20;   // u64
}
inline constexpr std::uint16_t kFlagInUse     = 0x0001;
inline constexpr std::uint16_t kFlagDirectory = 0x0002;

// Attribute record header field offsets.
namespace attr {
    inline constexpr std::size_t kType            = 0x00;   // u32
    inline constexpr std::size_t kLength          = 0x04;   // u32
    inline constexpr std::size_t kNonResident     = 0x08;   // u8
    inline constexpr std::size_t kNameLength       = 0x09;  // u8
    inline constexpr std::size_t kNameOffset      = 0x0A;   // u16
    inline constexpr std::size_t kFlags           = 0x0C;   // u16
    // resident form:
    inline constexpr std::size_t kValueLength     = 0x10;   // u32
    inline constexpr std::size_t kValueOffset     = 0x14;   // u16
    // non-resident form:
    inline constexpr std::size_t kStartingVcn     = 0x10;   // u64 (LowestVcn of this extent)
    inline constexpr std::size_t kMappingPairsOff = 0x20;   // u16
    inline constexpr std::size_t kAllocatedSize   = 0x28;   // u64
    inline constexpr std::size_t kRealSize        = 0x30;   // u64
    inline constexpr std::size_t kTotalAllocated  = 0x40;   // u64, only if compressed or sparse
}
inline constexpr std::uint32_t kAttrStandardInformation = 0x10;
inline constexpr std::uint32_t kAttrAttributeList       = 0x20;
inline constexpr std::uint32_t kAttrFileName            = 0x30;
inline constexpr std::uint32_t kAttrData                = 0x80;
inline constexpr std::uint32_t kAttrReparsePoint        = 0xC0;

// Of an attribute. A stream that is either takes less than its kAllocatedSize, which counts the holes.
inline constexpr std::uint16_t kAttrCompressedMask      = 0x00FF;
inline constexpr std::uint16_t kAttrSparse              = 0x8000;

// Files packed by WOF (compact.exe /exe, CompactOS, some installers) keep their bytes in this stream; the main one is
// a hole of the full size.
inline constexpr char16_t kWofStream[]                  = u"WofCompressedData";

// Reparse tags that stand for another path. Other tags (cloud files, compression) do not.
inline constexpr std::uint32_t kReparseTagMountPoint    = 0xA0000003;   // junction, volume mount
inline constexpr std::uint32_t kReparseTagSymlink       = 0xA000000C;

// $STANDARD_INFORMATION value offsets.
namespace stdinfo {
    inline constexpr std::size_t kCreationTime = 0x00;   // FILETIME (u64)
    inline constexpr std::size_t kModifiedTime = 0x08;   // FILETIME (u64)
}

// $FILE_NAME value offsets.
namespace fname {
    inline constexpr std::size_t kParentRef     = 0x00;   // u64 (low 48 bits = record number)
    inline constexpr std::size_t kNameLength    = 0x40;   // u8 (UTF-16 code units)
    inline constexpr std::size_t kNamespace     = 0x41;   // u8
    inline constexpr std::size_t kName          = 0x42;   // UTF-16LE
}
// $FILE_NAME namespaces.
inline constexpr std::uint8_t kNamespacePosix     = 0;
inline constexpr std::uint8_t kNamespaceWin32     = 1;
inline constexpr std::uint8_t kNamespaceDos       = 2;
inline constexpr std::uint8_t kNamespaceWin32Dos  = 3;

inline constexpr std::uint64_t kRecordNumberMask = 0x0000FFFFFFFFFFFFull;   // low 48 bits of an FRN

// $ATTRIBUTE_LIST entry field offsets and sizes (TDD 01 §3.9).
namespace attrlist {
    inline constexpr std::size_t kEntrySize     = 0x00;   // u16 (minimum 0x18 for V1, 0x20 for V2/128-bit)
    inline constexpr std::size_t kNameLength     = 0x02;   // u8
    inline constexpr std::size_t kNameOffset     = 0x04;   // u16, offset to name within this entry
    inline constexpr std::size_t kType           = 0x08;   // u32
    inline constexpr std::size_t kLowestVcn      = 0x10;   // u64
    inline constexpr std::size_t kRecordRef      = 0x18;   // u64 (low 48 bits = record, high 16 = seq)
    inline constexpr std::uint16_t kMinEntrySize = 0x20;   // NTFS >= 3.1 entry size (no 128-bit FRN)
}

} // namespace wtng::ntfs
