#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ZRadioArt {
    // Fetches track artwork (iTunes Search API) or falls back to station website og:image/icon.
    // Returns JPEG/PNG bytes or empty vector on failure. Safe to call from a background thread.
    std::vector<uint8_t> FetchArtworkBytes(const std::wstring& streamTitle, const std::wstring& icyUrl);
}
