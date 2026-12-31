#pragma once

#include <string>
#include <vector>

struct ZFavorite {
    std::wstring title;
    std::wstring url;
    bool isRadio = false;
};

namespace ZFavorites {
    void Load(std::vector<ZFavorite>& out);
    void Save(const std::vector<ZFavorite>& list);
    void Add(std::vector<ZFavorite>& list, const std::wstring& title, const std::wstring& url, bool isRadio);
    void Remove(std::vector<ZFavorite>& list, size_t index);
    bool IsStreamUrl(const std::wstring& pathOrUrl);
    // Parses simple .m3u/.m3u8/.pls files and returns the first stream URL found.
    std::wstring ExtractFirstUrlFromPlaylist(const std::wstring& filePath);
}
