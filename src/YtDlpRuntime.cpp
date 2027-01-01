#include "YtDlpRuntime.h"
#include "CodecRuntime.h"
#include <bcrypt.h>
#include <shlobj.h>
#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif
#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

namespace {
    constexpr wchar_t kYtDlpLatestPageUrl[] =
        L"https://github.com/yt-dlp/yt-dlp/releases/latest";
    constexpr wchar_t kYtDlpReleaseDownloadBase[] =
        L"https://github.com/yt-dlp/yt-dlp/releases/download/";
    constexpr uint64_t kMinYtDlpBytes = 1024ULL * 1024ULL;
    constexpr uint64_t kMaxYtDlpBytes = 100ULL * 1024ULL * 1024ULL;
    constexpr uint64_t kMaxSumsBytes  = 256ULL * 1024ULL;

    std::wstring ToLowerW(std::wstring s) {
        for (auto& c : s) c = (wchar_t)towlower(c);
        return s;
    }

    std::string ToLowerA(std::string s) {
        for (auto& c : s) c = (char)tolower((unsigned char)c);
        return s;
    }

    bool IsHex64(const std::string& s) {
        if (s.size() != 64) return false;
        for (char c : s) {
            bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!ok) return false;
        }
        return true;
    }

    bool IsValidReleaseTag(const std::wstring& tag) {
        if (tag.empty() || tag.size() > 64) return false;
        if (tag.find(L"..") != std::wstring::npos) return false;
        for (wchar_t c : tag) {
            bool ok = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
                      (c >= L'A' && c <= L'Z') || c == L'.' || c == L'-' || c == L'_';
            if (!ok) return false;
        }
        return true;
    }

    bool IsAllowedOfficialHost(const std::wstring& host) {
        std::wstring low = ToLowerW(host);
        if (low == L"github.com") return true;
        static constexpr wchar_t kGhUserSuffix[] = L".githubusercontent.com";
        const size_t sufLen = wcslen(kGhUserSuffix);
        if (low.size() > sufLen && low.compare(low.size() - sufLen, sufLen, kGhUserSuffix) == 0) {
            return true;
        }
        return false;
    }

    struct ScopedWinHttp {
        HINTERNET h = nullptr;
        ~ScopedWinHttp() { if (h) WinHttpCloseHandle(h); }
        operator HINTERNET() const { return h; }
    };

    HINTERNET OpenSecureSession() {
        HINTERNET h = WinHttpOpen(L"Z-Player/1.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!h) {
            h = WinHttpOpen(L"Z-Player/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        if (!h) return nullptr;
        WinHttpSetTimeouts(h, 15000, 15000, 30000, 60000);
        DWORD protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof(protos))) {
            protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            WinHttpSetOption(h, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof(protos));
        }
        return h;
    }

    bool CrackHttpsUrl(const std::wstring& url, std::wstring& outHost, INTERNET_PORT& outPort, std::wstring& outPath) {
        outHost.clear();
        outPath.clear();
        outPort = INTERNET_DEFAULT_HTTPS_PORT;

        URL_COMPONENTS uc = {};
        uc.dwStructSize = sizeof(uc);
        wchar_t hostBuf[256] = {};
        wchar_t pathBuf[4096] = {};
        wchar_t extraBuf[4096] = {};
        uc.lpszHostName = hostBuf;   uc.dwHostNameLength = (DWORD)std::size(hostBuf);
        uc.lpszUrlPath  = pathBuf;   uc.dwUrlPathLength  = (DWORD)std::size(pathBuf);
        uc.lpszExtraInfo = extraBuf; uc.dwExtraInfoLength = (DWORD)std::size(extraBuf);
        if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) return false;
        if (uc.nScheme != INTERNET_SCHEME_HTTPS) return false;
        outHost.assign(hostBuf, uc.dwHostNameLength);
        outPort = uc.nPort ? uc.nPort : INTERNET_DEFAULT_HTTPS_PORT;
        outPath.assign(pathBuf, uc.dwUrlPathLength);
        if (uc.dwExtraInfoLength > 0) outPath.append(extraBuf, uc.dwExtraInfoLength);
        if (outPath.empty()) outPath = L"/";
        return !outHost.empty();
    }

    bool QueryLocationHeader(HINTERNET hReq, std::wstring& outLoc) {
        outLoc.clear();
        DWORD needed = 0;
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &needed, WINHTTP_NO_HEADER_INDEX);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed < sizeof(wchar_t)) return false;
        std::wstring buf(needed / sizeof(wchar_t), L'\0');
        if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, buf.data(), &needed, WINHTTP_NO_HEADER_INDEX)) {
            return false;
        }
        while (!buf.empty() && (buf.back() == L'\0' || buf.back() == L'\r' || buf.back() == L'\n' || buf.back() == L' ')) {
            buf.pop_back();
        }
        outLoc = buf;
        return !outLoc.empty();
    }

    std::wstring ResolveRedirectUrl(const std::wstring& currentHost, const std::wstring& loc) {
        if (loc.empty()) return L"";
        if (loc.rfind(L"https://", 0) == 0) return loc;
        if (loc.rfind(L"http://", 0) == 0) return L""; // Never allow HTTPS -> HTTP downgrade
        if (loc.rfind(L"//", 0) == 0) return L"https:" + loc;
        if (loc[0] == L'/') return L"https://" + currentHost + loc;
        return L"https://" + currentHost + L"/" + loc;
    }

    bool ProbeRemoteYtDlpLatestTag(std::wstring& outTag, std::wstring& outError) {
        outTag.clear();
        outError.clear();
        ScopedWinHttp hSess{ OpenSecureSession() };
        if (!hSess) {
            outError = L"Impossible d'initialiser WinHTTP.";
            return false;
        }

        std::wstring host, path;
        INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
        if (!CrackHttpsUrl(kYtDlpLatestPageUrl, host, port, path) || !IsAllowedOfficialHost(host)) {
            outError = L"URL officielle yt-dlp invalide.";
            return false;
        }

        ScopedWinHttp hConn{ WinHttpConnect(hSess, host.c_str(), port, 0) };
        if (!hConn) {
            outError = L"Impossible de contacter github.com.";
            return false;
        }

        auto tryMethod = [&](const wchar_t* method, std::wstring& locOut) -> bool {
            ScopedWinHttp hReq{ WinHttpOpenRequest(hConn, method, path.c_str(), nullptr,
                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) };
            if (!hReq) return false;
            DWORD opt = WINHTTP_DISABLE_REDIRECTS;
            WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &opt, sizeof(opt));
            if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) return false;
            if (!WinHttpReceiveResponse(hReq, nullptr)) return false;
            DWORD status = 0, stSz = sizeof(status);
            if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSz, WINHTTP_NO_HEADER_INDEX)) return false;
            if (status >= 300 && status < 400) {
                return QueryLocationHeader(hReq, locOut);
            }
            return false;
        };

        std::wstring loc;
        if (!tryMethod(L"HEAD", loc) && !tryMethod(L"GET", loc)) {
            outError = L"Impossible de verifier la derniere version officielle de yt-dlp.";
            return false;
        }

        std::wstring fullLoc = ResolveRedirectUrl(host, loc);
        std::wstring locHost, locPath;
        INTERNET_PORT locPort = INTERNET_DEFAULT_HTTPS_PORT;
        if (fullLoc.empty() || !CrackHttpsUrl(fullLoc, locHost, locPort, locPath) || !IsAllowedOfficialHost(locHost)) {
            outError = L"Redirection GitHub non reconnue.";
            return false;
        }

        size_t tagPos = locPath.find(L"/releases/tag/");
        if (tagPos == std::wstring::npos) {
            outError = L"Tag de version yt-dlp introuvable.";
            return false;
        }
        std::wstring tag = locPath.substr(tagPos + 14);
        size_t stop = tag.find_first_of(L"/?# \t\r\n");
        if (stop != std::wstring::npos) tag.resize(stop);
        if (!IsValidReleaseTag(tag)) {
            outError = L"Format de version yt-dlp invalide.";
            return false;
        }
        outTag = tag;
        return true;
    }

    bool WinHttpFetchVerifiedHttps(const std::wstring& startUrl,
                                   uint64_t maxBytes,
                                   std::function<bool(const void* data, DWORD len, uint64_t totalSoFar, uint64_t expectedTotal)> onChunk,
                                   std::wstring& outError) {
        outError.clear();
        ScopedWinHttp hSess{ OpenSecureSession() };
        if (!hSess) {
            outError = L"Impossible d'initialiser WinHTTP.";
            return false;
        }

        std::wstring curUrl = startUrl;
        for (int hop = 0; hop < 6; ++hop) {
            std::wstring host, path;
            INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
            if (!CrackHttpsUrl(curUrl, host, port, path)) {
                outError = L"URL HTTPS invalide ou non securisee.";
                return false;
            }
            if (!IsAllowedOfficialHost(host)) {
                outError = L"Hote de telechargement non autorise.";
                return false;
            }

            ScopedWinHttp hConn{ WinHttpConnect(hSess, host.c_str(), port, 0) };
            if (!hConn) {
                outError = L"Echec de connexion au serveur officiel GitHub.";
                return false;
            }

            ScopedWinHttp hReq{ WinHttpOpenRequest(hConn, L"GET", path.c_str(), nullptr,
                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) };
            if (!hReq) {
                outError = L"Echec d'ouverture de la requete HTTPS.";
                return false;
            }

            DWORD disRedir = WINHTTP_DISABLE_REDIRECTS;
            WinHttpSetOption(hReq, WINHTTP_OPTION_DISABLE_FEATURE, &disRedir, sizeof(disRedir));

            if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !WinHttpReceiveResponse(hReq, nullptr)) {
                outError = L"Echec reseau lors du telechargement HTTPS.";
                return false;
            }

            DWORD status = 0, stSz = sizeof(status);
            if (!WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSz, WINHTTP_NO_HEADER_INDEX)) {
                outError = L"Reponse HTTP invalide.";
                return false;
            }

            if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
                std::wstring loc;
                if (!QueryLocationHeader(hReq, loc)) {
                    outError = L"En-tete de redirection manquant.";
                    return false;
                }
                std::wstring nextUrl = ResolveRedirectUrl(host, loc);
                if (nextUrl.empty()) {
                    outError = L"Redirection non HTTPS bloquee.";
                    return false;
                }
                curUrl = nextUrl;
                continue;
            }

            if (status != 200) {
                wchar_t msg[96];
                swprintf_s(msg, L"Erreur HTTP %lu lors du telechargement.", (unsigned long)status);
                outError = msg;
                return false;
            }

            uint64_t expectedLen = 0;
            wchar_t clBuf[64] = {};
            DWORD clSz = sizeof(clBuf);
            if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clBuf, &clSz, WINHTTP_NO_HEADER_INDEX)) {
                expectedLen = _wcstoui64(clBuf, nullptr, 10);
                if (expectedLen > maxBytes) {
                    outError = L"Taille du fichier distant hors limite autorisee.";
                    return false;
                }
            }

            std::vector<uint8_t> buf(65536);
            uint64_t totalRead = 0;
            while (true) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(hReq, &avail)) {
                    outError = L"Telechargement interrompu (connexion perdue).";
                    return false;
                }
                if (avail == 0) break;
                DWORD toRead = std::min<DWORD>(avail, (DWORD)buf.size());
                DWORD got = 0;
                if (!WinHttpReadData(hReq, buf.data(), toRead, &got)) {
                    outError = L"Erreur de lecture reseau pendant le telechargement.";
                    return false;
                }
                if (got == 0) break;
                totalRead += got;
                if (totalRead > maxBytes) {
                    outError = L"Telechargement depassant la taille maximale autorisee.";
                    return false;
                }
                if (!onChunk(buf.data(), got, totalRead, expectedLen)) {
                    if (outError.empty()) outError = L"Echec d'ecriture du fichier temporaire.";
                    return false;
                }
            }

            if (expectedLen > 0 && totalRead != expectedLen) {
                outError = L"Telechargement incomplet (taille recue differente de Content-Length).";
                return false;
            }
            return totalRead > 0;
        }

        outError = L"Trop de redirections HTTPS.";
        return false;
    }

    bool WinHttpDownloadMemory(const std::wstring& url, uint64_t maxBytes, std::string& outData, std::wstring& outError) {
        outData.clear();
        return WinHttpFetchVerifiedHttps(url, maxBytes, [&](const void* data, DWORD len, uint64_t, uint64_t) -> bool {
            outData.append(static_cast<const char*>(data), len);
            return true;
        }, outError);
    }

    bool WinHttpDownloadFile(const std::wstring& url, const std::wstring& outPath, uint64_t maxBytes,
                             std::function<void(int pct)> onProgress, std::wstring& outError) {
        DeleteFileW(outPath.c_str());
        HANDLE hFile = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            outError = L"Impossible de creer le fichier temporaire de telechargement.";
            return false;
        }

        int lastPct = -1;
        bool writeFailed = false;
        bool ok = WinHttpFetchVerifiedHttps(url, maxBytes, [&](const void* data, DWORD len, uint64_t totalSoFar, uint64_t expectedTotal) -> bool {
            const uint8_t* ptr = static_cast<const uint8_t*>(data);
            DWORD rem = len;
            while (rem > 0) {
                DWORD written = 0;
                if (!WriteFile(hFile, ptr, rem, &written, nullptr) || written == 0) {
                    writeFailed = true;
                    return false;
                }
                ptr += written;
                rem -= written;
            }
            if (onProgress && expectedTotal > 0) {
                int p = (int)std::clamp<uint64_t>((totalSoFar * 100ULL) / expectedTotal, 0ULL, 100ULL);
                if (p != lastPct) {
                    lastPct = p;
                    onProgress(p);
                }
            }
            return true;
        }, outError);

        if (ok && !writeFailed) {
            FlushFileBuffers(hFile);
        }
        CloseHandle(hFile);

        if (!ok || writeFailed) {
            DeleteFileW(outPath.c_str());
            return false;
        }
        return true;
    }

    bool GetFileSizeAndTime(const std::wstring& path, uint64_t& outSize, FILETIME& outMtime) {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
        outSize = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        outMtime = fad.ftLastWriteTime;
        return true;
    }

    bool FileExistsMinSize(const std::wstring& path, uint64_t minBytes) {
        uint64_t sz = 0;
        FILETIME ft = {};
        return GetFileSizeAndTime(path, sz, ft) && sz >= minBytes;
    }

    std::string WideToUtf8(const std::wstring& w) {
        if (w.empty()) return "";
        int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return "";
        std::string out(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
        return out;
    }

    std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
        if (n > 0) {
            std::wstring out(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
            return out;
        }
        return std::wstring(s.begin(), s.end());
    }

    std::wstring FindFirstMatchingFile(const std::wstring& pattern) {
        WIN32_FIND_DATAW fd = {};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return L"";
        std::wstring found;
        size_t slash = pattern.find_last_of(L"\\/");
        std::wstring dir = (slash != std::wstring::npos) ? pattern.substr(0, slash + 1) : L"";
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                found = dir + fd.cFileName;
                break;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return found;
    }

    bool ParseDownloadPercent(const std::string& line, int& outPct) {
        size_t tag = line.find("[download]");
        if (tag == std::string::npos) return false;
        size_t pctPos = line.find('%', tag);
        if (pctPos == std::string::npos || pctPos <= tag + 10) return false;
        size_t start = pctPos;
        while (start > tag && (isdigit((unsigned char)line[start - 1]) || line[start - 1] == '.')) --start;
        if (start >= pctPos) return false;
        double v = std::atof(line.substr(start, pctPos - start).c_str());
        if (v < 0.0 || v > 100.0) return false;
        outPct = (int)std::lround(v);
        return true;
    }

    std::wstring QuoteArg(const std::wstring& s) {
        return L"\"" + s + L"\"";
    }
}

bool YtDlpRuntime::ComputeFileSha256(const std::wstring& path, std::string& outHexLower) {
    outHexLower.clear();
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    std::vector<uint8_t> hashObj;
    uint8_t digest[32] = {};
    bool ok = false;

    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        DWORD objLen = 0, resLen = 0;
        if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &resLen, 0) == 0 && objLen > 0) {
            hashObj.resize(objLen);
            if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), objLen, nullptr, 0, 0) == 0) {
                std::vector<uint8_t> buf(65536);
                bool readOk = true;
                while (true) {
                    DWORD got = 0;
                    if (!ReadFile(hFile, buf.data(), (DWORD)buf.size(), &got, nullptr)) {
                        readOk = false;
                        break;
                    }
                    if (got == 0) break;
                    if (BCryptHashData(hHash, buf.data(), got, 0) != 0) {
                        readOk = false;
                        break;
                    }
                }
                if (readOk && BCryptFinishHash(hHash, digest, sizeof(digest), 0) == 0) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    outHexLower.reserve(64);
                    for (uint8_t b : digest) {
                        outHexLower.push_back(kHex[(b >> 4) & 0x0F]);
                        outHexLower.push_back(kHex[b & 0x0F]);
                    }
                    ok = true;
                }
                BCryptDestroyHash(hHash);
            }
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    CloseHandle(hFile);
    return ok;
}

bool YtDlpRuntime::ValidatePe64File(const std::wstring& path) {
    uint64_t sz = 0;
    FILETIME ft = {};
    if (!GetFileSizeAndTime(path, sz, ft)) return false;
    if (sz < kMinYtDlpBytes || sz > kMaxYtDlpBytes) return false;

    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    IMAGE_DOS_HEADER dos = {};
    DWORD got = 0;
    bool ok = false;
    if (ReadFile(hFile, &dos, sizeof(dos), &got, nullptr) && got == sizeof(dos) &&
        dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew > 0 &&
        (uint64_t)dos.e_lfanew + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) <= sz) {
        LARGE_INTEGER pos = {};
        pos.QuadPart = dos.e_lfanew;
        if (SetFilePointerEx(hFile, pos, nullptr, FILE_BEGIN)) {
            DWORD peSig = 0;
            IMAGE_FILE_HEADER fh = {};
            if (ReadFile(hFile, &peSig, sizeof(peSig), &got, nullptr) && got == sizeof(peSig) &&
                peSig == IMAGE_NT_SIGNATURE &&
                ReadFile(hFile, &fh, sizeof(fh), &got, nullptr) && got == sizeof(fh) &&
                fh.Machine == IMAGE_FILE_MACHINE_AMD64) {
                ok = true;
            }
        }
    }
    CloseHandle(hFile);
    return ok;
}

bool YtDlpRuntime::ParseSha256SumsForAsset(const std::string& sumsText, const std::string& assetName, std::string& outHexLower) {
    outHexLower.clear();
    std::istringstream iss(sumsText);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t i = 0;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (line.size() - i < 66) continue;
        std::string hash = line.substr(i, 64);
        if (!IsHex64(hash)) continue;
        size_t j = i + 64;
        if (j >= line.size() || (line[j] != ' ' && line[j] != '\t')) continue;
        while (j < line.size() && (line[j] == ' ' || line[j] == '\t')) ++j;
        if (j < line.size() && line[j] == '*') ++j;
        std::string name = line.substr(j);
        if (name == assetName) {
            outHexLower = ToLowerA(hash);
            return true;
        }
    }
    return false;
}

YtDlpRuntime& YtDlpRuntime::Instance() {
    static YtDlpRuntime s_inst;
    return s_inst;
}

void YtDlpRuntime::RefreshPathsLocked() const {
    if (m_pathsInit) return;
    PWSTR localApp = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
        base = localApp;
        CoTaskMemFree(localApp);
    } else {
        WCHAR buf[MAX_PATH] = {};
        GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
        base = buf[0] ? buf : L".";
    }
    m_baseDir = base + L"\\Z-Player";
    CreateDirectoryW(m_baseDir.c_str(), nullptr);
    m_exePath = m_baseDir + L"\\yt-dlp.exe";
    m_metaPath = m_baseDir + L"\\yt-dlp.meta";
    m_pathsInit = true;
}

bool YtDlpRuntime::TryLoadCachedVersionLocked() {
    uint64_t sz = 0;
    FILETIME ft = {};
    if (!GetFileSizeAndTime(m_exePath, sz, ft) || sz < kMinYtDlpBytes) return false;
    std::ifstream f(m_metaPath);
    if (!f) return false;
    std::string line;
    if (!std::getline(f, line)) return false;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    std::vector<std::string> parts;
    std::istringstream iss(line);
    std::string part;
    while (std::getline(iss, part, '|')) parts.push_back(part);
    if (parts.size() < 4) return false;
    uint64_t cachedSz = std::strtoull(parts[1].c_str(), nullptr, 10);
    DWORD cachedLo = (DWORD)std::strtoul(parts[2].c_str(), nullptr, 10);
    DWORD cachedHi = (DWORD)std::strtoul(parts[3].c_str(), nullptr, 10);
    std::wstring tag = Utf8ToWide(parts[0]);
    if (cachedSz == sz && cachedLo == ft.dwLowDateTime && cachedHi == ft.dwHighDateTime && IsValidReleaseTag(tag)) {
        m_version = tag;
        m_probedVersion = true;
        return true;
    }
    return false;
}

void YtDlpRuntime::SaveCachedMetaLocked(const std::wstring& tag, const std::string& sha256) const {
    uint64_t sz = 0;
    FILETIME ft = {};
    if (!GetFileSizeAndTime(m_exePath, sz, ft)) return;
    std::ofstream f(m_metaPath, std::ios::trunc);
    if (f) {
        f << WideToUtf8(tag) << "|" << sz << "|" << ft.dwLowDateTime << "|" << ft.dwHighDateTime << "|" << sha256 << "\n";
    }
}

bool YtDlpRuntime::IsInstalled() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    RefreshPathsLocked();
    return FileExistsMinSize(m_exePath, kMinYtDlpBytes);
}

std::wstring YtDlpRuntime::GetVersion() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    RefreshPathsLocked();
    if (!FileExistsMinSize(m_exePath, kMinYtDlpBytes)) return L"";
    return m_version;
}

void YtDlpRuntime::ApplyPendingSwapLocked() {
    std::wstring pendingExe = m_exePath + L".new";
    std::wstring pendingMeta = m_exePath + L".new.meta";
    if (GetFileAttributesW(pendingExe.c_str()) == INVALID_FILE_ATTRIBUTES) return;

    bool valid = ValidatePe64File(pendingExe);
    std::wstring pendingTag;
    std::string expectedSha;
    {
        std::ifstream mf(pendingMeta);
        std::string line;
        if (mf && std::getline(mf, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            size_t sep = line.find('|');
            if (sep != std::string::npos) {
                pendingTag = Utf8ToWide(line.substr(0, sep));
                expectedSha = ToLowerA(line.substr(sep + 1));
            }
        }
    }
    if (valid && IsHex64(expectedSha)) {
        std::string actualSha;
        if (!ComputeFileSha256(pendingExe, actualSha) || actualSha != expectedSha) {
            valid = false;
        }
    } else if (!expectedSha.empty()) {
        valid = false;
    }

    if (!valid) {
        DeleteFileW(pendingExe.c_str());
        DeleteFileW(pendingMeta.c_str());
        return;
    }

    std::wstring backupExe = m_exePath + L".bak";
    bool swapped = false;
    if (GetFileAttributesW(m_exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        swapped = (ReplaceFileW(m_exePath.c_str(), pendingExe.c_str(), backupExe.c_str(),
                                REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr) != FALSE);
        if (swapped) DeleteFileW(backupExe.c_str());
    } else {
        swapped = (MoveFileExW(pendingExe.c_str(), m_exePath.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE);
    }

    if (swapped) {
        DeleteFileW(pendingMeta.c_str());
        if (IsValidReleaseTag(pendingTag)) {
            m_version = pendingTag;
            m_probedVersion = true;
            SaveCachedMetaLocked(pendingTag, expectedSha);
        } else {
            m_probedVersion = false;
            m_version.clear();
        }
    }
}

bool YtDlpRuntime::EnsureReady() {
    std::wstring exe;
    bool needProbe = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        ApplyPendingSwapLocked();
        if (!FileExistsMinSize(m_exePath, kMinYtDlpBytes)) {
            m_version.clear();
            m_probedVersion = false;
            return false;
        }
        exe = m_exePath;
        if (!m_probedVersion || m_version.empty()) {
            if (!TryLoadCachedVersionLocked()) {
                needProbe = true;
            }
        }
    }
    if (needProbe) {
        std::string verOut;
        if (RunProcessCapture(exe, L"--version", verOut, 15000)) {
            while (!verOut.empty() && (verOut.back() == '\r' || verOut.back() == '\n' || verOut.back() == ' ')) verOut.pop_back();
            std::wstring ver = Utf8ToWide(verOut);
            std::string sha;
            ComputeFileSha256(exe, sha);
            std::lock_guard<std::mutex> lock(m_mutex);
            m_version = ver;
            m_probedVersion = true;
            if (IsValidReleaseTag(ver)) SaveCachedMetaLocked(ver, sha);
        }
    }
    return true;
}

bool YtDlpRuntime::CheckUpdateAvailable(std::wstring* outRemoteTag) {
    if (outRemoteTag) outRemoteTag->clear();
    std::wstring dstExe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        dstExe = m_exePath;
    }
    if (!FileExistsMinSize(dstExe, kMinYtDlpBytes)) {
        m_updateAvailable.store(false);
        return false;
    }
    if (FileExistsMinSize(dstExe + L".new", kMinYtDlpBytes)) {
        m_updateAvailable.store(true);
        return true;
    }

    std::wstring remoteTag, err;
    if (!ProbeRemoteYtDlpLatestTag(remoteTag, err) || remoteTag.empty()) {
        return m_updateAvailable.load();
    }
    if (outRemoteTag) *outRemoteTag = remoteTag;

    std::wstring sumsUrl = std::wstring(kYtDlpReleaseDownloadBase) + remoteTag + L"/SHA2-256SUMS";
    std::string sumsText;
    if (!WinHttpDownloadMemory(sumsUrl, kMaxSumsBytes, sumsText, err)) {
        return m_updateAvailable.load();
    }
    std::string expectedSha;
    if (!ParseSha256SumsForAsset(sumsText, "yt-dlp.exe", expectedSha)) {
        return m_updateAvailable.load();
    }
    std::string curSha;
    if (ComputeFileSha256(dstExe, curSha)) {
        bool upd = (curSha != expectedSha);
        m_updateAvailable.store(upd);
        if (!upd) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_version = remoteTag;
            m_probedVersion = true;
            SaveCachedMetaLocked(remoteTag, expectedSha);
        }
        return upd;
    }
    return m_updateAvailable.load();
}

YtDlpRuntime::UpdateStatus YtDlpRuntime::PerformVerifiedInstallOrUpdate(
    bool requireInstalled,
    std::function<void(int pct)> onProgress,
    std::wstring& outVersion,
    std::wstring& outError)
{
    outVersion.clear();
    outError.clear();

    std::wstring dstExe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        ApplyPendingSwapLocked();
        CreateDirectoryW(m_baseDir.c_str(), nullptr);
        dstExe = m_exePath;
        if (requireInstalled && !FileExistsMinSize(dstExe, kMinYtDlpBytes)) {
            return UpdateStatus::NotInstalled;
        }
    }

    if (onProgress) onProgress(2);

    // 1. Resolve exact latest official release tag via HTTPS WinHTTP (no curl.exe).
    std::wstring remoteTag;
    if (!ProbeRemoteYtDlpLatestTag(remoteTag, outError)) {
        return UpdateStatus::Failed;
    }
    outVersion = remoteTag;
    if (onProgress) onProgress(5);

    // 2. Fetch official SHA2-256SUMS pinned to this exact release tag.
    std::wstring sumsUrl = std::wstring(kYtDlpReleaseDownloadBase) + remoteTag + L"/SHA2-256SUMS";
    std::string sumsText;
    if (!WinHttpDownloadMemory(sumsUrl, kMaxSumsBytes, sumsText, outError)) {
        if (outError.empty()) outError = L"Impossible de telecharger les sommes SHA-256 officielles de yt-dlp.";
        return UpdateStatus::Failed;
    }
    std::string expectedSha;
    if (!ParseSha256SumsForAsset(sumsText, "yt-dlp.exe", expectedSha)) {
        outError = L"Empreinte SHA-256 officielle de yt-dlp.exe introuvable dans SHA2-256SUMS.";
        return UpdateStatus::Failed;
    }
    if (onProgress) onProgress(8);

    // 3. If existing yt-dlp.exe already matches the official SHA-256 for this release, skip rewrite.
    if (FileExistsMinSize(dstExe, kMinYtDlpBytes)) {
        std::string curSha;
        if (ComputeFileSha256(dstExe, curSha) && curSha == expectedSha) {
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_version = remoteTag;
                m_probedVersion = true;
                SaveCachedMetaLocked(remoteTag, expectedSha);
            }
            m_updateAvailable.store(false);
            if (onProgress) onProgress(100);
            return UpdateStatus::UpToDate;
        }
    }

    // 4. Download pinned yt-dlp.exe into an isolated temporary .part file in %TEMP%.
    WCHAR tempDir[MAX_PATH] = {};
    DWORD tdLen = GetTempPathW((DWORD)std::size(tempDir), tempDir);
    std::wstring tmpBase = (tdLen > 0 && tdLen < MAX_PATH) ? std::wstring(tempDir) : (m_baseDir + L"\\");
    wchar_t partName[128];
    swprintf_s(partName, L"zplayer_ytdlp_%lu_%llu.part", (unsigned long)GetCurrentProcessId(), (unsigned long long)GetTickCount64());
    std::wstring partPath = tmpBase + partName;

    std::wstring binUrl = std::wstring(kYtDlpReleaseDownloadBase) + remoteTag + L"/yt-dlp.exe";
    bool dlOk = WinHttpDownloadFile(binUrl, partPath, kMaxYtDlpBytes, [&](int p) {
        if (onProgress) onProgress(std::clamp(8 + (p * 82) / 100, 8, 90));
    }, outError);
    if (!dlOk) {
        DeleteFileW(partPath.c_str());
        if (outError.empty()) outError = L"Echec du telechargement HTTPS de yt-dlp x64.";
        return UpdateStatus::Failed;
    }

    // 5. Verify PE64 format and cryptographic SHA-256 digest BEFORE touching destination.
    if (onProgress) onProgress(92);
    if (!ValidatePe64File(partPath)) {
        DeleteFileW(partPath.c_str());
        outError = L"Le fichier yt-dlp telecharge n'est pas un executable Windows x64 valide.";
        return UpdateStatus::Failed;
    }
    std::string actualSha;
    if (!ComputeFileSha256(partPath, actualSha) || actualSha != expectedSha) {
        DeleteFileW(partPath.c_str());
        outError = L"Echec de verification SHA-256 : fichier yt-dlp rejete par securite.";
        return UpdateStatus::Failed;
    }
    if (onProgress) onProgress(96);

    // 6. Stage verified binary on destination volume, then atomically replace with backup/rollback.
    wchar_t stagedName[128];
    swprintf_s(stagedName, L"yt-dlp.staged.%lu.tmp", (unsigned long)GetCurrentProcessId());
    std::wstring stagedPath;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        stagedPath = m_baseDir + L"\\" + stagedName;
    }
    DeleteFileW(stagedPath.c_str());

    if (!MoveFileExW(partPath.c_str(), stagedPath.c_str(), MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(partPath.c_str());
        DeleteFileW(stagedPath.c_str());
        outError = L"Impossible de preparer le remplacement securise de yt-dlp.exe.";
        return UpdateStatus::Failed;
    }

    bool replaced = false;
    bool hadExisting = (GetFileAttributesW(dstExe.c_str()) != INVALID_FILE_ATTRIBUTES);
    if (hadExisting) {
        std::wstring backupPath = dstExe + L".bak";
        DeleteFileW(backupPath.c_str());
        if (ReplaceFileW(dstExe.c_str(), stagedPath.c_str(), backupPath.c_str(),
                         REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) {
            DeleteFileW(backupPath.c_str());
            replaced = true;
        }
    } else {
        if (MoveFileExW(stagedPath.c_str(), dstExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            replaced = true;
        }
    }

    if (replaced) {
        // Record verified version directly without spawning yt-dlp.exe right after download.
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_version = remoteTag;
            m_probedVersion = true;
            SaveCachedMetaLocked(remoteTag, expectedSha);
        }
        m_updateAvailable.store(false);
        if (onProgress) onProgress(100);
        return UpdateStatus::UpdatedLive;
    }

    // Destination executable is likely locked by an active stream: stage safely for next startup.
    std::wstring pendingExe = dstExe + L".new";
    std::wstring pendingMeta = dstExe + L".new.meta";
    if (MoveFileExW(stagedPath.c_str(), pendingExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::ofstream mf(pendingMeta, std::ios::trunc);
        if (mf) mf << WideToUtf8(remoteTag) << "|" << expectedSha << "\n";
        m_updateAvailable.store(false);
        if (onProgress) onProgress(100);
        return UpdateStatus::StagedForRestart;
    }

    DeleteFileW(stagedPath.c_str());
    outError = L"Impossible de remplacer yt-dlp.exe (fichier verrouille ou acces refuse).";
    return UpdateStatus::Failed;
}

bool YtDlpRuntime::DownloadAndInstall(std::function<void(int pct)> onProgress, std::wstring& outError, UpdateStatus* outStatus) {
    outError.clear();
    if (outStatus) *outStatus = UpdateStatus::Failed;
    bool expected = false;
    if (!m_bgBusy.compare_exchange_strong(expected, true)) {
        outError = L"Une mise a jour de yt-dlp est deja en cours.";
        return false;
    }
    struct BusyGuard {
        std::atomic<bool>& flag;
        ~BusyGuard() { flag.store(false); }
    } guard{ m_bgBusy };

    std::wstring ver;
    UpdateStatus st = PerformVerifiedInstallOrUpdate(false, onProgress, ver, outError);
    if (outStatus) *outStatus = st;
    return (st == UpdateStatus::UpdatedLive || st == UpdateStatus::UpToDate || st == UpdateStatus::StagedForRestart);
}

bool YtDlpRuntime::Uninstall(std::wstring& outError) {
    outError.clear();
    std::wstring exe, meta;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        exe = m_exePath;
        meta = m_metaPath;
        m_version.clear();
        m_probedVersion = false;
    }
    DeleteFileW((exe + L".new").c_str());
    DeleteFileW((exe + L".new.meta").c_str());
    DeleteFileW((exe + L".new.tmp").c_str());
    DeleteFileW((exe + L".bak").c_str());
    DeleteFileW(meta.c_str());
    if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) {
        SetFileAttributesW(exe.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(exe.c_str())) {
            outError = L"Impossible de supprimer yt-dlp.exe.";
            return false;
        }
    }
    return true;
}

YtDlpRuntime::UpdateStatus YtDlpRuntime::CheckAndUpdateInBackground(std::wstring& outVersion, bool forceCheck) {
    (void)forceCheck;
    outVersion.clear();
    if (!IsInstalled()) return UpdateStatus::NotInstalled;
    bool expected = false;
    if (!m_bgBusy.compare_exchange_strong(expected, true)) return UpdateStatus::UpToDate;

    struct BusyGuard {
        std::atomic<bool>& flag;
        ~BusyGuard() { flag.store(false); }
    } guard{ m_bgBusy };

    std::wstring err;
    return PerformVerifiedInstallOrUpdate(true, nullptr, outVersion, err);
}

bool YtDlpRuntime::NeedsYtDlp(const std::wstring& url) {
    std::wstring low = ToLowerW(url);
    if (low.rfind(L"http://", 0) != 0 && low.rfind(L"https://", 0) != 0) return false;

    size_t hostStart = low.find(L"://");
    if (hostStart == std::wstring::npos) return false;
    hostStart += 3;
    size_t hostEnd = low.find_first_of(L"/?#", hostStart);
    std::wstring host = (hostEnd != std::wstring::npos)
        ? low.substr(hostStart, hostEnd - hostStart)
        : low.substr(hostStart);
    std::wstring pathPart = (hostEnd != std::wstring::npos) ? low.substr(hostEnd) : L"";

    size_t qPos = pathPart.find_first_of(L"?#");
    std::wstring purePath = (qPos != std::wstring::npos) ? pathPart.substr(0, qPos) : pathPart;
    static const wchar_t* kDirectExts[] = {
        L".mp4", L".mkv", L".webm", L".mov", L".avi", L".ts", L".flv",
        L".mp3", L".aac", L".flac", L".ogg", L".opus", L".wav", L".m4a",
        L".m3u", L".m3u8", L".pls"
    };
    for (const wchar_t* ext : kDirectExts) {
        size_t el = wcslen(ext);
        if (purePath.size() >= el && purePath.compare(purePath.size() - el, el, ext) == 0) {
            return false;
        }
    }

    static const wchar_t* kDomains[] = {
        L"youtube.com", L"youtu.be", L"twitch.tv", L"vimeo.com",
        L"dailymotion.com", L"dai.ly", L"tiktok.com", L"x.com", L"twitter.com",
        L"instagram.com", L"facebook.com", L"fb.watch", L"reddit.com",
        L"arte.tv", L"france.tv", L"rumble.com", L"odysee.com",
        L"kick.com", L"bilibili.com", L"soundcloud.com", L"bandcamp.com",
        L"peertube"
    };
    for (const wchar_t* dom : kDomains) {
        size_t p = host.find(dom);
        if (p != std::wstring::npos) {
            if (p == 0 || host[p - 1] == L'.') return true;
        }
    }
    return false;
}

std::wstring YtDlpRuntime::SanitizeFilename(const std::wstring& title) {
    std::wstring out;
    out.reserve(title.size());
    for (wchar_t c : title) {
        if (c < 32 || c == L'<' || c == L'>' || c == L':' || c == L'"' ||
            c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c == L'*') {
            out.push_back(L'_');
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    if (out.size() > 120) out.resize(120);
    if (out.empty()) out = L"zplayer_video";
    return out;
}

bool YtDlpRuntime::RunProcessCapture(const std::wstring& exePath, const std::wstring& args, std::string& outStdout, DWORD timeoutMs,
                                     std::function<void(const std::string& line)> onLine) {
    outStdout.clear();
    if (!FileExistsMinSize(exePath, 1024 * 1024)) return false;

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = nullptr;

    std::wstring cmdLine = QuoteArg(exePath) + L" " + args;
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    BOOL created = CreateProcessW(
        exePath.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);

    if (!created) {
        CloseHandle(hRead);
        return false;
    }

    const ULONGLONG startTick = GetTickCount64();
    std::string lineBuf;
    char chunk[4096];
    bool timedOut = false;

    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
            DWORD got = 0;
            if (ReadFile(hRead, chunk, toRead, &got, nullptr) && got > 0) {
                outStdout.append(chunk, got);
                if (onLine) {
                    lineBuf.append(chunk, got);
                    size_t nl = 0;
                    while ((nl = lineBuf.find_first_of("\r\n")) != std::string::npos) {
                        std::string ln = lineBuf.substr(0, nl);
                        lineBuf.erase(0, nl + 1);
                        if (!ln.empty()) onLine(ln);
                    }
                }
            }
        } else {
            DWORD waitRes = WaitForSingleObject(pi.hProcess, 40);
            if (waitRes == WAIT_OBJECT_0) {
                DWORD got = 0;
                while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
                    if (!ReadFile(hRead, chunk, toRead, &got, nullptr) || got == 0) break;
                    outStdout.append(chunk, got);
                    if (onLine) {
                        lineBuf.append(chunk, got);
                        size_t nl = 0;
                        while ((nl = lineBuf.find_first_of("\r\n")) != std::string::npos) {
                            std::string ln = lineBuf.substr(0, nl);
                            lineBuf.erase(0, nl + 1);
                            if (!ln.empty()) onLine(ln);
                        }
                    }
                }
                if (onLine && !lineBuf.empty()) onLine(lineBuf);
                break;
            }
            if (GetTickCount64() - startTick > timeoutMs) {
                timedOut = true;
                TerminateProcess(pi.hProcess, 1);
                break;
            }
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(hRead);
    return !timedOut && exitCode == 0;
}

bool YtDlpRuntime::ResolveUrl(const std::wstring& pageUrl, YtResolveResult& out, std::wstring& outError) {
    out = {};
    outError.clear();
    if (!EnsureReady()) {
        outError = L"yt-dlp x64 non installé (téléchargeable dans URL ou Paramètres).";
        return false;
    }

    std::wstring exe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        exe = m_exePath;
    }

    std::wstring args =
        L"--force-ipv4 --no-warnings --no-playlist --encoding utf-8 "
        L"-f \"bestvideo[height<=1080][ext=mp4][protocol=https]+bestaudio[ext=m4a][protocol=https]/"
        L"bestvideo[height<=1080][protocol=https]+bestaudio[protocol=https]/"
        L"best[ext=mp4][protocol^=http]/best[protocol^=http]/best\" "
        L"--print \"%(title)s\" --print \"%(duration)s\" --print \"%(is_live)s\" -g " +
        QuoteArg(pageUrl);

    std::string stdoutUtf8;
    bool ok = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0) Sleep(350);
        ok = RunProcessCapture(exe, args, stdoutUtf8, 30000);
        if (ok) break;
    }
    if (!ok) {
        outError = L"Impossible d'extraire cette vidéo web avec yt-dlp.";
        return false;
    }

    std::vector<std::wstring> lines;
    std::istringstream iss(stdoutUtf8);
    std::string ln;
    while (std::getline(iss, ln)) {
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ')) ln.pop_back();
        if (!ln.empty()) lines.push_back(Utf8ToWide(ln));
    }

    if (lines.size() < 4) {
        outError = L"Réponse inattendue de yt-dlp (aucun flux trouvé).";
        return false;
    }

    size_t urlIdx = lines.size();
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].rfind(L"http://", 0) == 0 || lines[i].rfind(L"https://", 0) == 0) {
            urlIdx = i;
            break;
        }
    }
    if (urlIdx >= lines.size()) {
        outError = L"Aucun lien de flux média retourné par yt-dlp.";
        return false;
    }

    if (urlIdx >= 3) {
        out.title = lines[urlIdx - 3];
        double dur = _wtof(lines[urlIdx - 2].c_str());
        if (std::isfinite(dur) && dur > 0.0) out.durationSec = dur;
        std::wstring liveStr = ToLowerW(lines[urlIdx - 1]);
        out.isLive = (liveStr == L"true" || liveStr == L"1");
    } else if (urlIdx >= 1) {
        out.title = lines[0];
    }

    out.videoUrl = lines[urlIdx];
    if (urlIdx + 1 < lines.size() &&
        (lines[urlIdx + 1].rfind(L"http://", 0) == 0 || lines[urlIdx + 1].rfind(L"https://", 0) == 0)) {
        out.audioUrl = lines[urlIdx + 1];
    }
    return true;
}

bool YtDlpRuntime::RemuxVideoAudio(const std::wstring& vidFile, const std::wstring& audFile,
                                   const std::wstring& outFile, std::wstring& outError) {
    outError.clear();
    auto& ff = CodecRuntime::Instance();
    if (!ff.EnsureLoaded()) {
        outError = L"FFmpeg x64 requis pour assembler vidéo et audio.";
        return false;
    }
    if (!ff.avformat_alloc_output_context2 || !ff.avformat_new_stream || !ff.avformat_free_context ||
        !ff.avcodec_parameters_copy || !ff.avio_open || !ff.avio_closep ||
        !ff.avformat_write_header || !ff.av_interleaved_write_frame || !ff.av_write_trailer ||
        !ff.av_packet_rescale_ts) {
        outError = L"Fonctions de remuxage MP4/MKV indisponibles.";
        return false;
    }

    std::string vidU8 = WideToUtf8(vidFile);
    std::string audU8 = WideToUtf8(audFile);
    std::string outU8 = WideToUtf8(outFile);

    AVFormatContext* inVid = nullptr;
    AVFormatContext* inAud = nullptr;
    AVFormatContext* outCtx = nullptr;
    AVPacket* pkt = nullptr;

    auto cleanup = [&]() {
        if (pkt) ff.av_packet_free(&pkt);
        if (outCtx) {
            if (!(outCtx->oformat->flags & AVFMT_NOFILE) && outCtx->pb) {
                ff.avio_closep(&outCtx->pb);
            }
            ff.avformat_free_context(outCtx);
        }
        if (inVid) ff.avformat_close_input(&inVid);
        if (inAud) ff.avformat_close_input(&inAud);
    };

    if (ff.avformat_open_input(&inVid, vidU8.c_str(), nullptr, nullptr) < 0 ||
        ff.avformat_find_stream_info(inVid, nullptr) < 0) {
        cleanup();
        outError = L"Impossible d'ouvrir la piste vidéo temporaire.";
        return false;
    }
    if (ff.avformat_open_input(&inAud, audU8.c_str(), nullptr, nullptr) < 0 ||
        ff.avformat_find_stream_info(inAud, nullptr) < 0) {
        cleanup();
        outError = L"Impossible d'ouvrir la piste audio temporaire.";
        return false;
    }

    int vIdx = ff.av_find_best_stream(inVid, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    int aIdx = ff.av_find_best_stream(inAud, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (vIdx < 0 || aIdx < 0) {
        cleanup();
        outError = L"Pistes vidéo/audio introuvables pour le remuxage.";
        return false;
    }

    if (ff.avformat_alloc_output_context2(&outCtx, nullptr, nullptr, outU8.c_str()) < 0 || !outCtx) {
        cleanup();
        outError = L"Impossible de créer le conteneur de sortie.";
        return false;
    }

    AVStream* outV = ff.avformat_new_stream(outCtx, nullptr);
    AVStream* outA = ff.avformat_new_stream(outCtx, nullptr);
    if (!outV || !outA) {
        cleanup();
        outError = L"Impossible d'ajouter les pistes de sortie.";
        return false;
    }
    if (ff.avcodec_parameters_copy(outV->codecpar, inVid->streams[vIdx]->codecpar) < 0 ||
        ff.avcodec_parameters_copy(outA->codecpar, inAud->streams[aIdx]->codecpar) < 0) {
        cleanup();
        outError = L"Impossible de copier les paramètres codec.";
        return false;
    }
    outV->codecpar->codec_tag = 0;
    outA->codecpar->codec_tag = 0;
    outV->time_base = inVid->streams[vIdx]->time_base;
    outA->time_base = inAud->streams[aIdx]->time_base;

    if (!(outCtx->oformat->flags & AVFMT_NOFILE)) {
        if (ff.avio_open(&outCtx->pb, outU8.c_str(), AVIO_FLAG_WRITE) < 0) {
            cleanup();
            outError = L"Impossible d'ouvrir le fichier de destination en écriture.";
            return false;
        }
    }

    if (ff.avformat_write_header(outCtx, nullptr) < 0) {
        cleanup();
        outError = L"Échec d'écriture de l'en-tête.";
        return false;
    }

    pkt = ff.av_packet_alloc();
    if (!pkt) {
        cleanup();
        outError = L"Mémoire insuffisante pour le remuxage.";
        return false;
    }

    bool vDone = false, aDone = false;
    int64_t lastV = 0, lastA = 0;
    auto copyOne = [&](AVFormatContext* src, int srcStreamIdx, AVStream* dstStream, int64_t& lastPts, bool& doneFlag) {
        while (ff.av_read_frame(src, pkt) >= 0) {
            if (pkt->stream_index != srcStreamIdx) {
                ff.av_packet_unref(pkt);
                continue;
            }
            pkt->stream_index = dstStream->index;
            AVRational inTb = src->streams[srcStreamIdx]->time_base;
            ff.av_packet_rescale_ts(pkt, inTb, dstStream->time_base);
            pkt->pos = -1;
            int64_t refTs = (pkt->dts != AV_NOPTS_VALUE) ? pkt->dts : pkt->pts;
            if (refTs != AV_NOPTS_VALUE) lastPts = refTs;
            ff.av_interleaved_write_frame(outCtx, pkt);
            ff.av_packet_unref(pkt);
            return;
        }
        doneFlag = true;
    };

    while (!vDone || !aDone) {
        if (vDone) copyOne(inAud, aIdx, outA, lastA, aDone);
        else if (aDone) copyOne(inVid, vIdx, outV, lastV, vDone);
        else {
            double vSec = (double)lastV * outV->time_base.num / std::max(1.0, (double)outV->time_base.den);
            double aSec = (double)lastA * outA->time_base.num / std::max(1.0, (double)outA->time_base.den);
            if (vSec <= aSec) copyOne(inVid, vIdx, outV, lastV, vDone);
            else copyOne(inAud, aIdx, outA, lastA, aDone);
        }
    }

    ff.av_write_trailer(outCtx);
    cleanup();
    return true;
}

bool YtDlpRuntime::DownloadVideo(const std::wstring& pageUrl, const std::wstring& targetPath,
                                 std::function<void(int pct)> onProgress,
                                 std::wstring& outFinalPath, std::wstring& outError) {
    outFinalPath.clear();
    outError.clear();
    if (!EnsureReady()) {
        outError = L"yt-dlp x64 non installé.";
        return false;
    }

    std::wstring exe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        exe = m_exePath;
    }

    YtResolveResult info;
    if (!ResolveUrl(pageUrl, info, outError)) return false;

    // If single stream OR FFmpeg x64 isn't installed yet, download best combined MP4 directly
    if (info.audioUrl.empty() || !CodecRuntime::Instance().IsLoaded()) {
        if (onProgress) onProgress(1);
        std::wstring args =
            L"--force-ipv4 --no-warnings --no-playlist --newline "
            L"-f \"best[ext=mp4][protocol^=http]/best[protocol^=http]/best\" "
            L"-o " + QuoteArg(targetPath) + L" " + QuoteArg(pageUrl);
        std::string out;
        bool ok = RunProcessCapture(exe, args, out, 1800000, [&](const std::string& ln) {
            int p = 0;
            if (onProgress && ParseDownloadPercent(ln, p)) onProgress(std::clamp(p, 1, 99));
        });
        if (!ok || !FileExistsMinSize(targetPath, 1024)) {
            outError = L"Échec du téléchargement vidéo.";
            return false;
        }
        if (onProgress) onProgress(100);
        outFinalPath = targetPath;
        return true;
    }

    WCHAR tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    DWORD pid = GetCurrentProcessId();
    ULONGLONG stamp = GetTickCount64();
    wchar_t baseV[MAX_PATH], baseA[MAX_PATH];
    swprintf_s(baseV, L"%szdl_%lu_%llu_v", tempDir, pid, stamp);
    swprintf_s(baseA, L"%szdl_%lu_%llu_a", tempDir, pid, stamp);

    auto cleanupTemps = [&]() {
        std::wstring fv = FindFirstMatchingFile(std::wstring(baseV) + L".*");
        if (!fv.empty()) DeleteFileW(fv.c_str());
        std::wstring fa = FindFirstMatchingFile(std::wstring(baseA) + L".*");
        if (!fa.empty()) DeleteFileW(fa.c_str());
    };

    if (onProgress) onProgress(2);
    std::wstring argsV =
        L"--force-ipv4 --no-warnings --no-playlist --newline "
        L"-f \"bestvideo[height<=1080][ext=mp4][protocol=https]/bestvideo[height<=1080][protocol=https]\" "
        L"-o " + QuoteArg(std::wstring(baseV) + L".%(ext)s") + L" " + QuoteArg(pageUrl);
    std::string outV;
    if (!RunProcessCapture(exe, argsV, outV, 1800000, [&](const std::string& ln) {
        int p = 0;
        if (onProgress && ParseDownloadPercent(ln, p)) onProgress(std::clamp(p * 65 / 100, 2, 65));
    })) {
        cleanupTemps();
        outError = L"Échec du téléchargement de la piste vidéo.";
        return false;
    }

    std::wstring vidFile = FindFirstMatchingFile(std::wstring(baseV) + L".*");
    if (vidFile.empty() || !FileExistsMinSize(vidFile, 1024)) {
        cleanupTemps();
        outError = L"Fichier vidéo temporaire introuvable.";
        return false;
    }

    if (onProgress) onProgress(66);
    std::wstring argsA =
        L"--force-ipv4 --no-warnings --no-playlist --newline "
        L"-f \"bestaudio[ext=m4a][protocol=https]/bestaudio[protocol=https]\" "
        L"-o " + QuoteArg(std::wstring(baseA) + L".%(ext)s") + L" " + QuoteArg(pageUrl);
    std::string outA;
    if (!RunProcessCapture(exe, argsA, outA, 900000, [&](const std::string& ln) {
        int p = 0;
        if (onProgress && ParseDownloadPercent(ln, p)) onProgress(std::clamp(65 + p * 27 / 100, 66, 92));
    })) {
        cleanupTemps();
        outError = L"Échec du téléchargement de la piste audio.";
        return false;
    }

    std::wstring audFile = FindFirstMatchingFile(std::wstring(baseA) + L".*");
    if (audFile.empty() || !FileExistsMinSize(audFile, 1024)) {
        cleanupTemps();
        outError = L"Fichier audio temporaire introuvable.";
        return false;
    }

    if (onProgress) onProgress(94);
    std::wstring finalPath = targetPath;
    if (!RemuxVideoAudio(vidFile, audFile, finalPath, outError)) {
        DeleteFileW(finalPath.c_str());
        size_t dot = finalPath.find_last_of(L'.');
        std::wstring mkvPath = (dot != std::wstring::npos ? finalPath.substr(0, dot) : finalPath) + L".mkv";
        std::wstring err2;
        if (!RemuxVideoAudio(vidFile, audFile, mkvPath, err2)) {
            DeleteFileW(mkvPath.c_str());
            cleanupTemps();
            return false;
        }
        finalPath = mkvPath;
    }

    cleanupTemps();
    if (onProgress) onProgress(100);
    outFinalPath = finalPath;
    return true;
}
