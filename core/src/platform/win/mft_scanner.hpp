// The raw-$MFT scanner with a chosen reader configuration, for the tests.
#pragma once

#include "ntfs/mft_reader_types.hpp"
#include "wtng/scanner.hpp"

#include <memory>
#include <string>

namespace wtng {

// `volume` is a drive such as L"C:". Needs elevation.
std::unique_ptr<Scanner> make_mft_scanner(std::wstring volume, detail::MftReaderConfig config);

} // namespace wtng
