#include "Favorites.h"
#include "Settings.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace {
    std::wstring TrimW(const std::wstring& s) {
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
        while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
        return s.substr(a, b - a);
    }

    std::wstring LowerW(std::wstring s) {
        for (auto& c : s) c = (wchar_t)towlower(c);
        return s;
    }

    void SeedDefaultRadios(std::vector<ZFavorite>& out) {
        out.clear();
        out.push_back({ L"Eurodance 90",            L"https://stream-eurodance90.fr/radio/8000/128.mp3", true });
        out.push_back({ L"Starsystem FM - Gérard",  L"https://radiosurle.net:8765/radiogerard",          true });
        out.push_back({ L"Starsystem FM - MaX",     L"http://radiosurle.net:8765/starsystemfm",          true });
        out.push_back({ L"Technolovers Gabber",     L"https://stream.technolovers.fm/gabber",            true });
    }
}

namespace ZFavorites {

bool IsStreamUrl(const std::wstring& pathOrUrl) {
    std::wstring l = LowerW(pathOrUrl);
    return l.rfind(L"http://", 0) == 0 ||
           l.rfind(L"https://", 0) == 0 ||
           l.rfind(L"rtsp://", 0) == 0 ||
           l.rfind(L"rtmp://", 0) == 0 ||
           l.rfind(L"mms://", 0) == 0 ||
           l.rfind(L"icyx://", 0) == 0;
}

void Load(std::vector<ZFavorite>& out) {
    out.clear();
    std::wstring p = ZPSettings::GetSettingsPath();
    int init = (int)GetPrivateProfileIntW(L"Favorites", L"Initialized", 0, p.c_str());
    if (init == 0) {
        SeedDefaultRadios(out);
        Save(out);
        return;
    }
    int count = std::clamp((int)GetPrivateProfileIntW(L"Favorites", L"Count", 0, p.c_str()), 0, 200);
    WCHAR titleBuf[256], urlBuf[1024];
    for (int i = 0; i < count; ++i) {
        WCHAR kT[32], kU[32], kR[32];
        swprintf_s(kT, L"Title%d", i);
        swprintf_s(kU, L"Url%d", i);
        swprintf_s(kR, L"IsRadio%d", i);
        DWORD nu = GetPrivateProfileStringW(L"Favorites", kU, L"", urlBuf, (DWORD)std::size(urlBuf), p.c_str());
        if (nu == 0) continue;
        DWORD nt = GetPrivateProfileStringW(L"Favorites", kT, L"", titleBuf, (DWORD)std::size(titleBuf), p.c_str());
        bool isRad = GetPrivateProfileIntW(L"Favorites", kR, IsStreamUrl(urlBuf) ? 1 : 0, p.c_str()) != 0;
        std::wstring title = (nt > 0) ? titleBuf : urlBuf;
        out.push_back({ title, urlBuf, isRad });
    }
}

void Save(const std::vector<ZFavorite>& list) {
    std::wstring p = ZPSettings::GetSettingsPath();
    // Clear old section cleanly before rewriting
    WritePrivateProfileSectionW(L"Favorites", nullptr, p.c_str());
    WritePrivateProfileStringW(L"Favorites", L"Initialized", L"1", p.c_str());
    WCHAR cntBuf[32];
    swprintf_s(cntBuf, L"%zu", list.size());
    WritePrivateProfileStringW(L"Favorites", L"Count", cntBuf, p.c_str());
    for (size_t i = 0; i < list.size(); ++i) {
        WCHAR kT[32], kU[32], kR[32];
        swprintf_s(kT, L"Title%zu", i);
        swprintf_s(kU, L"Url%zu", i);
        swprintf_s(kR, L"IsRadio%zu", i);
        WritePrivateProfileStringW(L"Favorites", kT, list[i].title.c_str(), p.c_str());
        WritePrivateProfileStringW(L"Favorites", kU, list[i].url.c_str(), p.c_str());
        WritePrivateProfileStringW(L"Favorites", kR, list[i].isRadio ? L"1" : L"0", p.c_str());
    }
}

void Add(std::vector<ZFavorite>& list, const std::wstring& title, const std::wstring& url, bool isRadio) {
    std::wstring u = TrimW(url);
    if (u.empty()) return;
    std::wstring t = TrimW(title);
    if (t.empty()) t = u;
    for (auto& f : list) {
        if (_wcsicmp(f.url.c_str(), u.c_str()) == 0) {
            f.title = t;
            f.isRadio = isRadio;
            Save(list);
            return;
        }
    }
    list.push_back({ t, u, isRadio });
    Save(list);
}

void Remove(std::vector<ZFavorite>& list, size_t index) {
    if (index >= list.size()) return;
    list.erase(list.begin() + (ptrdiff_t)index);
    Save(list);
}

std::wstring ExtractFirstUrlFromPlaylist(const std::wstring& filePath) {
    std::ifstream f(filePath, std::ios::binary);
    if (!f) return L"";
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        // Handle PLS File1=...
        if (line.rfind("File", 0) == 0) {
            size_t eq = line.find('=');
            if (eq != std::string::npos) line = line.substr(eq + 1);
        }
        int wn = MultiByteToWideChar(CP_UTF8, 0, line.c_str(), (int)line.size(), nullptr, 0);
        if (wn <= 0) continue;
        std::wstring wl(wn, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, line.c_str(), (int)line.size(), wl.data(), wn);
        wl = TrimW(wl);
        if (IsStreamUrl(wl)) return wl;
    }
    return L"";
}

} // namespace ZFavorites
