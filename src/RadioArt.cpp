#include "RadioArt.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cstdio>
#include <string>

namespace {
    std::string WideToUtf8(const std::wstring& w) {
        if (w.empty()) return "";
        int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return "";
        std::string s(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
        return s;
    }

    std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
        if (n <= 0) return L"";
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
        return w;
    }

    std::wstring UrlEncode(const std::wstring& input) {
        std::string u8 = WideToUtf8(input);
        std::wstring out;
        out.reserve(u8.size() * 2);
        for (unsigned char c : u8) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
                out.push_back((wchar_t)c);
            } else if (c == ' ') {
                out.push_back(L'+');
            } else {
                wchar_t b[8];
                swprintf_s(b, L"%%%02X", (unsigned)c);
                out += b;
            }
        }
        return out;
    }

    std::vector<uint8_t> HttpGet(const std::wstring& url, size_t maxBytes = 4 * 1024 * 1024) {
        std::vector<uint8_t> result;
        if (url.empty()) return result;

        URL_COMPONENTS uc = {};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256] = {};
        wchar_t path[2048] = {};
        uc.lpszHostName = host; uc.dwHostNameLength = (DWORD)std::size(host);
        uc.lpszUrlPath = path;  uc.dwUrlPathLength = (DWORD)std::size(path);
        if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) return result;

        HINTERNET hSess = WinHttpOpen(L"ZPlayer/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSess) return result;
        WinHttpSetTimeouts(hSess, 3500, 3500, 4000, 4000);

        HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
        if (!hConn) { WinHttpCloseHandle(hSess); return result; }

        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess); return result; }

        BOOL ok = WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)
               && WinHttpReceiveResponse(hReq, nullptr);
        if (ok) {
            DWORD status = 0, stSz = sizeof(status);
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSz, WINHTTP_NO_HEADER_INDEX);
            if (status >= 200 && status < 300) {
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                    size_t chunk = std::min<size_t>(avail, maxBytes - result.size());
                    if (chunk == 0) break;
                    size_t old = result.size();
                    result.resize(old + chunk);
                    DWORD read = 0;
                    if (!WinHttpReadData(hReq, result.data() + old, (DWORD)chunk, &read) || read == 0) {
                        result.resize(old);
                        break;
                    }
                    result.resize(old + read);
                    if (result.size() >= maxBytes) break;
                }
            }
        }
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSess);
        return result;
    }

    bool LooksLikeImage(const std::vector<uint8_t>& b) {
        if (b.size() < 16) return false;
        // JPEG, PNG, GIF, BMP, ICO
        if (b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return true;
        if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return true;
        if (b[0] == 'G' && b[1] == 'I' && b[2] == 'F') return true;
        if (b[0] == 'B' && b[1] == 'M') return true;
        if (b[0] == 0x00 && b[1] == 0x00 && b[2] == 0x01 && b[3] == 0x00) return true;
        return false;
    }

    std::string ExtractJsonField(const std::string& json, const std::string& key) {
        std::string needle = "\"" + key + "\":\"";
        size_t pos = json.find(needle);
        if (pos == std::string::npos) return "";
        pos += needle.size();
        size_t end = json.find('"', pos);
        if (end == std::string::npos) return "";
        return json.substr(pos, end - pos);
    }

    std::string ExtractAttr(const std::string& html, const std::string& marker, const std::string& attr) {
        size_t m = html.find(marker);
        if (m == std::string::npos) return "";
        size_t tagStart = html.rfind('<', m);
        size_t tagEnd = html.find('>', m);
        if (tagStart == std::string::npos || tagEnd == std::string::npos) return "";
        std::string tag = html.substr(tagStart, tagEnd - tagStart + 1);
        std::string key = attr + "=\"";
        size_t p = tag.find(key);
        if (p == std::string::npos) {
            key = attr + "='";
            p = tag.find(key);
            if (p == std::string::npos) return "";
            p += key.size();
            size_t e = tag.find('\'', p);
            return (e != std::string::npos) ? tag.substr(p, e - p) : "";
        }
        p += key.size();
        size_t e = tag.find('"', p);
        return (e != std::string::npos) ? tag.substr(p, e - p) : "";
    }

    std::wstring ResolveRelativeUrl(const std::wstring& baseUrl, const std::wstring& rel) {
        if (rel.empty()) return L"";
        if (rel.rfind(L"http://", 0) == 0 || rel.rfind(L"https://", 0) == 0) return rel;
        if (rel.rfind(L"//", 0) == 0) return L"https:" + rel;
        URL_COMPONENTS uc = {};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256] = {};
        uc.lpszHostName = host; uc.dwHostNameLength = (DWORD)std::size(host);
        if (!WinHttpCrackUrl(baseUrl.c_str(), (DWORD)baseUrl.size(), 0, &uc)) return L"";
        std::wstring origin = (uc.nScheme == INTERNET_SCHEME_HTTPS ? L"https://" : L"http://") + std::wstring(host);
        if (rel[0] == L'/') return origin + rel;
        return origin + L"/" + rel;
    }

    std::wstring CleanTrackQuery(std::wstring t) {
        // Trim leading/trailing dashes & spaces, skip generic station IDs
        while (!t.empty() && (t.front() == L' ' || t.front() == L'-')) t.erase(t.begin());
        while (!t.empty() && (t.back() == L' ' || t.back() == L'-')) t.pop_back();
        if (t.size() < 5) return L"";
        return t;
    }
}

namespace ZRadioArt {

std::vector<uint8_t> FetchArtworkBytes(const std::wstring& streamTitle, const std::wstring& icyUrl) {
    // 1. Try iTunes Search API for song artwork (returns crisp 600x600 JPEG)
    std::wstring query = CleanTrackQuery(streamTitle);
    if (!query.empty()) {
        std::wstring apiUrl = L"https://itunes.apple.com/search?term=" + UrlEncode(query) + L"&media=music&limit=1";
        auto jsonBytes = HttpGet(apiUrl, 256 * 1024);
        if (!jsonBytes.empty()) {
            std::string json(jsonBytes.begin(), jsonBytes.end());
            std::string artUrl = ExtractJsonField(json, "artworkUrl100");
            if (!artUrl.empty()) {
                size_t szPos = artUrl.find("100x100");
                if (szPos != std::string::npos) artUrl.replace(szPos, 7, "600x600");
                auto img = HttpGet(Utf8ToWide(artUrl), 2 * 1024 * 1024);
                if (LooksLikeImage(img)) return img;
            }
        }
    }

    // 2. Fallback: fetch station website og:image or favicon/icon
    if (!icyUrl.empty() && (icyUrl.rfind(L"http://", 0) == 0 || icyUrl.rfind(L"https://", 0) == 0)) {
        auto htmlBytes = HttpGet(icyUrl, 256 * 1024);
        if (!htmlBytes.empty()) {
            std::string html(htmlBytes.begin(), htmlBytes.end());
            std::string found = ExtractAttr(html, "og:image", "content");
            if (found.empty()) found = ExtractAttr(html, "twitter:image", "content");
            if (found.empty()) found = ExtractAttr(html, "apple-touch-icon", "href");
            if (found.empty()) found = ExtractAttr(html, "rel=\"icon\"", "href");
            if (found.empty()) found = ExtractAttr(html, "rel=\"shortcut icon\"", "href");
            if (!found.empty()) {
                std::wstring imgUrl = ResolveRelativeUrl(icyUrl, Utf8ToWide(found));
                auto img = HttpGet(imgUrl, 2 * 1024 * 1024);
                if (LooksLikeImage(img)) return img;
            }
        }
    }
    return {};
}

} // namespace ZRadioArt
