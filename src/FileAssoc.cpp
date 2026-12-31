#include "FileAssoc.h"
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>

namespace {
    constexpr wchar_t kLegacyProgId[] = L"ZPlayer.Media";
    constexpr wchar_t kAppKey[] = L"Software\\Classes\\Applications\\Z-Player.exe";
    constexpr wchar_t kCapKey[] = L"Software\\ZPlayer\\Capabilities";
    constexpr wchar_t kCapAssocKey[] = L"Software\\ZPlayer\\Capabilities\\FileAssociations";
    constexpr wchar_t kRegAppsKey[] = L"Software\\RegisteredApplications";

    const std::vector<ZFormatEntry>& VideoFormatsImpl() {
        static const std::vector<ZFormatEntry> kList = {
            { L".mp4",  L"H.264 / AVC, H.265 / HEVC, AV1, MPEG-4, VP9",         L"H.264 / AVC, H.265 / HEVC, AV1, MPEG-4, VP9",         1001 },
            { L".m4v",  L"H.264, H.265, MPEG-4 Part 2",                         L"H.264, H.265, MPEG-4 Part 2",                         1002 },
            { L".mkv",  L"H.264, H.265, AV1, VP8, VP9, MPEG-2/4, ProRes",       L"H.264, H.265, AV1, VP8, VP9, MPEG-2/4, ProRes",       1003 },
            { L".mov",  L"H.264, H.265, ProRes, DNxHD, DNxHR, MJPEG",           L"H.264, H.265, ProRes, DNxHD, DNxHR, MJPEG",           1004 },
            { L".avi",  L"DivX, Xvid, H.264, H.265, MPEG-4, MJPEG, DV",         L"DivX, Xvid, H.264, H.265, MPEG-4, MJPEG, DV",         1005 },
            { L".webm", L"VP8, VP9, AV1",                                       L"VP8, VP9, AV1",                                       1006 },
            { L".wmv",  L"WMV 7, WMV 8, WMV 9, VC-1",                           L"WMV 7, WMV 8, WMV 9, VC-1",                           1007 },
            { L".asf",  L"WMV, MPEG-4, VC-1",                                   L"WMV, MPEG-4, VC-1",                                   1008 },
            { L".mpg",  L"MPEG-1, MPEG-2",                                      L"MPEG-1, MPEG-2",                                      1009 },
            { L".mpeg", L"MPEG-1, MPEG-2",                                      L"MPEG-1, MPEG-2",                                      1010 },
            { L".m2v",  L"MPEG-2 Video",                                        L"Vidéo MPEG-2",                                        1011 },
            { L".mts",  L"H.264, MPEG-2 (AVCHD)",                               L"H.264, MPEG-2 (AVCHD)",                               1012 },
            { L".m2ts", L"H.264, H.265, MPEG-2 (Blu-ray)",                      L"H.264, H.265, MPEG-2 (Blu-ray)",                      1013 },
            { L".ts",   L"H.264, H.265, MPEG-2, AV1",                           L"H.264, H.265, MPEG-2, AV1",                           1014 },
            { L".vob",  L"MPEG-2, MPEG-1 (DVD)",                                L"MPEG-2, MPEG-1 (DVD)",                                1015 },
            { L".3gp",  L"H.263, H.264, MPEG-4 Part 2",                         L"H.263, H.264, MPEG-4 Part 2",                         1016 },
            { L".3g2",  L"H.263, H.264, MPEG-4 Part 2",                         L"H.263, H.264, MPEG-4 Part 2",                         1017 },
            { L".flv",  L"Sorenson Spark, VP6, H.264",                          L"Sorenson Spark, VP6, H.264",                          1018 },
            { L".f4v",  L"H.264",                                               L"H.264",                                               1019 },
            { L".ogv",  L"Theora, Dirac",                                       L"Theora, Dirac",                                       1020 },
            { L".rm",   L"RealVideo 8, 9, 10",                                  L"RealVideo 8, 9, 10",                                  1021 },
            { L".rmvb", L"RealVideo 8, 9, 10",                                  L"RealVideo 8, 9, 10",                                  1022 },
            { L".mxf",  L"MPEG-2, H.264, ProRes, DNxHD, DNxHR",                 L"MPEG-2, H.264, ProRes, DNxHD, DNxHR",                 1023 },
            { L".dv",   L"DV Video",                                            L"Vidéo DV",                                            1024 },
            { L".nut",  L"MPEG-4, H.264, FFV1",                                 L"MPEG-4, H.264, FFV1",                                 1025 },
            { L".gif",  L"Animated GIF",                                        L"GIF animé",                                           1026 },
            { L".apng", L"Animated PNG",                                        L"PNG animé",                                           1027 }
        };
        return kList;
    }

    const std::vector<ZFormatEntry>& AudioFormatsImpl() {
        static const std::vector<ZFormatEntry> kList = {
            { L".mp3",   L"MPEG-1 / MPEG-2 Layer III",                          L"MPEG-1 / MPEG-2 Layer III",                          1101 },
            { L".wav",   L"PCM 16/24/32-bit, IEEE Float",                       L"PCM 16/24/32 bits, IEEE Float",                       1102 },
            { L".flac",  L"FLAC Lossless",                                      L"FLAC sans perte",                                     1103 },
            { L".aac",   L"AAC-LC, HE-AAC v1/v2, AAC-LD, AAC-ELD",              L"AAC-LC, HE-AAC v1/v2, AAC-LD, AAC-ELD",              1104 },
            { L".m4a",   L"AAC, ALAC",                                          L"AAC, ALAC",                                          1105 },
            { L".ogg",   L"Vorbis, Opus, FLAC",                                 L"Vorbis, Opus, FLAC",                                 1106 },
            { L".opus",  L"Opus",                                               L"Opus",                                               1107 },
            { L".oga",   L"Vorbis, FLAC, Opus",                                 L"Vorbis, FLAC, Opus",                                 1108 },
            { L".wma",   L"WMA, WMA Pro, Lossless, Voice",                      L"WMA, WMA Pro, sans perte, Voice",                      1109 },
            { L".aiff",  L"PCM, AIFF-C",                                        L"PCM, AIFF-C",                                        1110 },
            { L".aif",   L"PCM",                                                L"PCM",                                                1111 },
            { L".aifc",  L"PCM, Float, A-law, u-law",                           L"PCM, Float, A-law, u-law",                           1112 },
            { L".ape",   L"Monkey's Audio",                                     L"Monkey's Audio",                                     1113 },
            { L".wv",    L"WavPack Lossless, Lossy, Hybrid",                    L"WavPack sans perte, hybride",                        1114 },
            { L".tta",   L"True Audio",                                         L"True Audio",                                         1115 },
            { L".ac3",   L"Dolby Digital (AC-3)",                               L"Dolby Digital (AC-3)",                               1116 },
            { L".eac3",  L"Dolby Digital Plus (E-AC-3)",                        L"Dolby Digital Plus (E-AC-3)",                        1117 },
            { L".dts",   L"DTS Digital Surround",                               L"DTS Digital Surround",                               1118 },
            { L".dtshd", L"DTS-HD, DTS-HD Master Audio",                        L"DTS-HD, DTS-HD Master Audio",                        1119 },
            { L".thd",   L"Dolby TrueHD",                                       L"Dolby TrueHD",                                       1120 },
            { L".mka",   L"AAC, FLAC, Opus, Vorbis, MP3, PCM, DTS",             L"AAC, FLAC, Opus, Vorbis, MP3, PCM, DTS",             1121 },
            { L".amr",   L"AMR-NB, AMR-WB",                                     L"AMR-NB, AMR-WB",                                     1122 },
            { L".awb",   L"AMR-WB",                                             L"AMR-WB",                                             1123 },
            { L".mp2",   L"MPEG-1 Audio Layer II",                              L"MPEG-1 Audio Layer II",                              1124 },
            { L".mp1",   L"MPEG-1 Audio Layer I",                               L"MPEG-1 Audio Layer I",                               1125 },
            { L".dsf",   L"DSD64, DSD128, DSD256",                              L"DSD64, DSD128, DSD256",                              1126 },
            { L".dff",   L"DSDIFF DSD64, DSD128, DSD256",                       L"DSDIFF DSD64, DSD128, DSD256",                       1127 },
            { L".caf",   L"PCM, AAC, ALAC, Apple IMA4",                         L"PCM, AAC, ALAC, Apple IMA4",                         1128 },
            { L".au",    L"PCM, u-law, A-law",                                  L"PCM, u-law, A-law",                                  1129 },
            { L".ra",    L"RealAudio Cook, SIPR",                               L"RealAudio Cook, SIPR",                               1130 },
            { L".voc",   L"Creative Voice, PCM, ADPCM",                         L"Creative Voice, PCM, ADPCM",                         1131 },
            { L".m3u",   L"Radio / Media Playlist",                             L"Liste de lecture / Radio",                           1132 },
            { L".m3u8",  L"HLS / Radio Playlist",                               L"Flux HLS / Radio",                                   1133 },
            { L".pls",   L"SHOUTcast / Icecast Playlist",                       L"Flux Radio SHOUTcast / Icecast",                     1134 }
        };
        return kList;
    }

    const std::vector<std::wstring>& VideoExtsImpl() {
        static std::vector<std::wstring> kExts;
        if (kExts.empty()) {
            for (const auto& f : VideoFormatsImpl()) kExts.push_back(f.ext);
        }
        return kExts;
    }

    const std::vector<std::wstring>& AudioExtsImpl() {
        static std::vector<std::wstring> kExts;
        if (kExts.empty()) {
            for (const auto& f : AudioFormatsImpl()) kExts.push_back(f.ext);
        }
        return kExts;
    }

    std::wstring StripDotLower(const std::wstring& ext) {
        std::wstring s = ext;
        if (!s.empty() && s[0] == L'.') s.erase(0, 1);
        for (auto& c : s) c = (wchar_t)towlower(c);
        return s;
    }

    std::wstring ToUpperW(const std::wstring& s) {
        std::wstring out = s;
        for (auto& c : out) c = (wchar_t)towupper(c);
        return out;
    }

    std::wstring MakeProgIdForExt(const std::wstring& ext) {
        return L"ZPlayer." + StripDotLower(ext);
    }

    std::wstring MakeFriendlyTypeName(const ZFormatEntry& entry, bool isVideo) {
        std::wstring clean = StripDotLower(entry.ext);
        std::wstring upper = ToUpperW(clean);
        if (clean == L"m3u" || clean == L"m3u8" || clean == L"pls") {
            return L"Z-Player " + upper + L" Playlist";
        }
        return L"Z-Player " + upper + (isVideo ? L" Video" : L" Audio");
    }

    std::wstring GetExePath() {
        WCHAR buf[MAX_PATH * 2] = {};
        DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
        return std::wstring(buf, n);
    }

    bool SetRegStr(HKEY root, const wchar_t* subKey, const wchar_t* valueName, const std::wstring& val) {
        HKEY hk = nullptr;
        if (RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS) {
            return false;
        }
        LONG rc = RegSetValueExW(hk, valueName, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(val.c_str()),
            (DWORD)((val.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(hk);
        return rc == ERROR_SUCCESS;
    }

    bool GetRegStr(HKEY root, const wchar_t* subKey, const wchar_t* valueName, std::wstring& outVal) {
        outVal.clear();
        HKEY hk = nullptr;
        if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &hk) != ERROR_SUCCESS) return false;
        WCHAR buf[512] = {};
        DWORD sz = sizeof(buf);
        DWORD type = 0;
        LONG rc = RegQueryValueExW(hk, valueName, nullptr, &type, reinterpret_cast<BYTE*>(buf), &sz);
        RegCloseKey(hk);
        if (rc == ERROR_SUCCESS && type == REG_SZ) {
            outVal = buf;
            return true;
        }
        return false;
    }

    bool EnsureAppRegistration() {
        std::wstring exe = GetExePath();
        std::wstring icon = L"\"" + exe + L"\",0";
        std::wstring cmd = L"\"" + exe + L"\" \"%1\"";

        bool ok = true;
        ok &= SetRegStr(HKEY_CURRENT_USER, kAppKey, L"FriendlyAppName", L"Z-Player");
        ok &= SetRegStr(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\Z-Player.exe\\DefaultIcon", nullptr, icon);
        ok &= SetRegStr(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\Z-Player.exe\\shell\\open\\command", nullptr, cmd);

        ok &= SetRegStr(HKEY_CURRENT_USER, kCapKey, L"ApplicationName", L"Z-Player");
        ok &= SetRegStr(HKEY_CURRENT_USER, kCapKey, L"ApplicationDescription", L"Z-Player Media Player");
        ok &= SetRegStr(HKEY_CURRENT_USER, kRegAppsKey, L"ZPlayer", kCapKey);
        return ok;
    }

    bool RegisterEntry(const ZFormatEntry& entry, bool isVideo) {
        std::wstring exe = GetExePath();
        std::wstring progId = MakeProgIdForExt(entry.ext);
        std::wstring progKey = L"Software\\Classes\\" + progId;
        std::wstring icon = L"\"" + exe + L"\",-" + std::to_wstring(entry.iconResId);
        std::wstring cmd = L"\"" + exe + L"\" \"%1\"";

        bool ok = true;
        ok &= SetRegStr(HKEY_CURRENT_USER, progKey.c_str(), nullptr, MakeFriendlyTypeName(entry, isVideo));
        ok &= SetRegStr(HKEY_CURRENT_USER, (progKey + L"\\DefaultIcon").c_str(), nullptr, icon);
        ok &= SetRegStr(HKEY_CURRENT_USER, (progKey + L"\\shell\\open\\command").c_str(), nullptr, cmd);

        std::wstring extKey = L"Software\\Classes\\" + entry.ext;
        std::wstring owp = extKey + L"\\OpenWithProgids";
        ok &= SetRegStr(HKEY_CURRENT_USER, extKey.c_str(), nullptr, progId);
        ok &= SetRegStr(HKEY_CURRENT_USER, owp.c_str(), progId.c_str(), L"");

        // Remove legacy shared ProgID value if present
        HKEY hkOwp = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, owp.c_str(), 0, KEY_WRITE, &hkOwp) == ERROR_SUCCESS) {
            RegDeleteValueW(hkOwp, kLegacyProgId);
            RegCloseKey(hkOwp);
        }

        std::wstring supp = std::wstring(kAppKey) + L"\\SupportedTypes";
        SetRegStr(HKEY_CURRENT_USER, supp.c_str(), entry.ext.c_str(), L"");
        SetRegStr(HKEY_CURRENT_USER, kCapAssocKey, entry.ext.c_str(), progId);
        return ok;
    }

    bool UnregisterExt(const wchar_t* ext) {
        std::wstring progId = MakeProgIdForExt(ext);
        std::wstring extKey = std::wstring(L"Software\\Classes\\") + ext;
        std::wstring cur;
        bool touched = false;
        if (GetRegStr(HKEY_CURRENT_USER, extKey.c_str(), nullptr, cur) &&
            (cur == progId || cur == kLegacyProgId)) {
            HKEY hk = nullptr;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, extKey.c_str(), 0, KEY_WRITE, &hk) == ERROR_SUCCESS) {
                RegDeleteValueW(hk, nullptr);
                RegCloseKey(hk);
                touched = true;
            }
        }
        std::wstring owp = extKey + L"\\OpenWithProgids";
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, owp.c_str(), 0, KEY_WRITE, &hk) == ERROR_SUCCESS) {
            if (RegDeleteValueW(hk, progId.c_str()) == ERROR_SUCCESS) touched = true;
            if (RegDeleteValueW(hk, kLegacyProgId) == ERROR_SUCCESS) touched = true;
            RegCloseKey(hk);
        }
        std::wstring supp = std::wstring(kAppKey) + L"\\SupportedTypes";
        if (RegOpenKeyExW(HKEY_CURRENT_USER, supp.c_str(), 0, KEY_WRITE, &hk) == ERROR_SUCCESS) {
            RegDeleteValueW(hk, ext);
            RegCloseKey(hk);
        }
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kCapAssocKey, 0, KEY_WRITE, &hk) == ERROR_SUCCESS) {
            RegDeleteValueW(hk, ext);
            RegCloseKey(hk);
        }
        std::wstring progKey = L"Software\\Classes\\" + progId;
        RegDeleteTreeW(HKEY_CURRENT_USER, progKey.c_str());
        return touched;
    }

    bool ContainsExt(const std::vector<std::wstring>& list, const std::wstring& ext) {
        for (const auto& item : list) {
            if (_wcsicmp(item.c_str(), ext.c_str()) == 0) return true;
        }
        return false;
    }
}

namespace ZFileAssoc {

const std::vector<ZFormatEntry>& GetVideoFormats() { return VideoFormatsImpl(); }
const std::vector<ZFormatEntry>& GetAudioFormats() { return AudioFormatsImpl(); }
const std::vector<std::wstring>& GetVideoExtensions() { return VideoExtsImpl(); }
const std::vector<std::wstring>& GetAudioExtensions() { return AudioExtsImpl(); }

bool IsExtensionRegistered(const std::wstring& ext) {
    std::wstring key = L"Software\\Classes\\" + ext;
    std::wstring cur;
    std::wstring progId = MakeProgIdForExt(ext);
    return GetRegStr(HKEY_CURRENT_USER, key.c_str(), nullptr, cur) &&
           (cur == progId || cur == kLegacyProgId);
}

bool ApplySelection(const std::vector<std::wstring>& selectedExts, int& outRegisteredCount) {
    outRegisteredCount = 0;
    if (selectedExts.empty()) {
        int dummy = 0;
        return UnregisterAll(dummy);
    }
    if (!EnsureAppRegistration()) return false;

    for (const auto& entry : VideoFormatsImpl()) {
        if (ContainsExt(selectedExts, entry.ext)) {
            if (RegisterEntry(entry, true)) ++outRegisteredCount;
        } else {
            UnregisterExt(entry.ext.c_str());
        }
    }
    for (const auto& entry : AudioFormatsImpl()) {
        if (ContainsExt(selectedExts, entry.ext)) {
            if (RegisterEntry(entry, false)) ++outRegisteredCount;
        } else {
            UnregisterExt(entry.ext.c_str());
        }
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\ZPlayer.Media");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool RegisterVideo(int& outCount) {
    outCount = 0;
    if (!EnsureAppRegistration()) return false;
    for (const auto& entry : VideoFormatsImpl()) if (RegisterEntry(entry, true)) ++outCount;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return outCount > 0;
}

bool RegisterAudio(int& outCount) {
    outCount = 0;
    if (!EnsureAppRegistration()) return false;
    for (const auto& entry : AudioFormatsImpl()) if (RegisterEntry(entry, false)) ++outCount;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return outCount > 0;
}

bool RegisterAll(int& outCount) {
    int nv = 0, na = 0;
    bool okV = RegisterVideo(nv);
    bool okA = RegisterAudio(na);
    outCount = nv + na;
    return okV || okA;
}

bool UnregisterAll(int& outCount) {
    outCount = 0;
    for (const auto& ext : VideoExtsImpl()) if (UnregisterExt(ext.c_str())) ++outCount;
    for (const auto& ext : AudioExtsImpl()) if (UnregisterExt(ext.c_str())) ++outCount;
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\ZPlayer.Media");
    RegDeleteTreeW(HKEY_CURRENT_USER, kAppKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ZPlayer");
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegAppsKey, 0, KEY_WRITE, &hk) == ERROR_SUCCESS) {
        RegDeleteValueW(hk, L"ZPlayer");
        RegCloseKey(hk);
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool IsVideoRegistered() {
    for (const auto& ext : VideoExtsImpl()) if (IsExtensionRegistered(ext)) return true;
    return false;
}

bool IsAudioRegistered() {
    for (const auto& ext : AudioExtsImpl()) if (IsExtensionRegistered(ext)) return true;
    return false;
}

void OpenWindowsDefaultApps() {
    ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
}

bool SelfTestOnSyntheticExt() {
    const ZFormatEntry testEntry = { L".zptest", L"Test", L"Test", 1001 };
    std::wstring existingAppName;
    bool hadApp = GetRegStr(HKEY_CURRENT_USER, kAppKey, L"FriendlyAppName", existingAppName);
    std::wstring existingCap;
    bool hadCap = GetRegStr(HKEY_CURRENT_USER, kCapKey, L"ApplicationName", existingCap);

    bool okReg = EnsureAppRegistration() && RegisterEntry(testEntry, true) && IsExtensionRegistered(testEntry.ext);

    std::wstring exe = GetExePath();
    HICON hLargeMp4 = nullptr, hSmallMp4 = nullptr;
    HICON hLargeFlac = nullptr, hSmallFlac = nullptr;
    UINT gotMp4 = ExtractIconExW(exe.c_str(), -1001, &hLargeMp4, &hSmallMp4, 1);
    UINT gotFlac = ExtractIconExW(exe.c_str(), -1103, &hLargeFlac, &hSmallFlac, 1);
    bool okIcons = (gotMp4 >= 1 && (hLargeMp4 != nullptr || hSmallMp4 != nullptr)) &&
                   (gotFlac >= 1 && (hLargeFlac != nullptr || hSmallFlac != nullptr));
    if (hLargeMp4) DestroyIcon(hLargeMp4);
    if (hSmallMp4) DestroyIcon(hSmallMp4);
    if (hLargeFlac) DestroyIcon(hLargeFlac);
    if (hSmallFlac) DestroyIcon(hSmallFlac);

    UnregisterExt(testEntry.ext.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\.zptest");
    if (!hadApp) {
        RegDeleteTreeW(HKEY_CURRENT_USER, kAppKey);
    }
    if (!hadCap) {
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\ZPlayer");
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegAppsKey, 0, KEY_WRITE, &hk) == ERROR_SUCCESS) {
            RegDeleteValueW(hk, L"ZPlayer");
            RegCloseKey(hk);
        }
    }
    return okReg && okIcons && !IsExtensionRegistered(testEntry.ext);
}

} // namespace ZFileAssoc
