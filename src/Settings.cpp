#include "Settings.h"
#include <shlobj.h>
#include <algorithm>
#include <cstdio>

namespace {
    std::wstring g_cachedIniPath;
    bool g_resolved = false;

    bool IsDirWritable(const std::wstring& dir) {
        std::wstring probe = dir + L"\\.zp_write_test";
        HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        CloseHandle(h);
        return true;
    }
}

namespace ZPSettings {

std::wstring GetExeDir() {
    WCHAR buf[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    std::wstring path(buf, n);
    size_t p = path.find_last_of(L"\\/");
    return (p != std::wstring::npos) ? path.substr(0, p) : L".";
}

std::wstring GetSettingsPath() {
    if (g_resolved) return g_cachedIniPath;
    g_resolved = true;

    // Portable first: Z-Player.ini right next to Z-Player.exe!
    std::wstring exeDir = GetExeDir();
    if (IsDirWritable(exeDir)) {
        g_cachedIniPath = exeDir + L"\\Z-Player.ini";
        return g_cachedIniPath;
    }

    // Fallback only if exe folder is write-protected (e.g., Program Files)
    PWSTR localApp = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
        dir = localApp;
        CoTaskMemFree(localApp);
    } else {
        WCHAR buf[MAX_PATH] = {};
        GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
        dir = buf[0] ? buf : L".";
    }
    dir += L"\\Z-Player";
    CreateDirectoryW(dir.c_str(), nullptr);
    g_cachedIniPath = dir + L"\\Z-Player.ini";
    return g_cachedIniPath;
}

void Load(ZPlayerSettings& s) {
    std::wstring p = GetSettingsPath();
    int pref = (int)GetPrivateProfileIntW(L"ZPlayer", L"InterpPref", 0, p.c_str());
    s.interpPref = (ZInterpPref)std::clamp(pref, 0, 3);

    s.targetFps = (int)GetPrivateProfileIntW(L"ZPlayer", L"TargetFps", 60, p.c_str());
    if (s.targetFps != 0 && s.targetFps != 60 && s.targetFps != 90 && s.targetFps != 120) {
        s.targetFps = 60;
    }
    s.sceneCutThreshold = std::clamp((int)GetPrivateProfileIntW(L"ZPlayer", L"SceneCut", 16, p.c_str()), 5, 40);
    s.volume = std::clamp((int)GetPrivateProfileIntW(L"ZPlayer", L"Volume", 75, p.c_str()), 0, 100);
    s.muted = GetPrivateProfileIntW(L"ZPlayer", L"Muted", 0, p.c_str()) != 0;
    s.loop = GetPrivateProfileIntW(L"ZPlayer", L"Loop", 1, p.c_str()) != 0;
    s.onTop = GetPrivateProfileIntW(L"ZPlayer", L"OnTop", 0, p.c_str()) != 0;
    s.startFullscreen = GetPrivateProfileIntW(L"ZPlayer", L"StartFullscreen", 0, p.c_str()) != 0;
    s.closeAction = std::clamp((int)GetPrivateProfileIntW(L"ZPlayer", L"CloseAction", 0, p.c_str()), 0, 2);
    s.subtitlesEnabled = GetPrivateProfileIntW(L"ZPlayer", L"SubtitlesEnabled", 1, p.c_str()) != 0;
    s.subtitleSize = std::clamp((int)GetPrivateProfileIntW(L"ZPlayer", L"SubtitleSize", 26, p.c_str()), 18, 42);
    WCHAR langBuf[16] = {};
    if (GetPrivateProfileStringW(L"ZPlayer", L"Language", L"en", langBuf, (DWORD)std::size(langBuf), p.c_str()) > 0) {
        s.language = (_wcsicmp(langBuf, L"fr") == 0) ? L"fr" : L"en";
    } else {
        s.language = L"en";
    }
    s.eqEnabled = GetPrivateProfileIntW(L"ZPlayer", L"EqEnabled", 0, p.c_str()) != 0;
    s.eqPreset = std::clamp((int)GetPrivateProfileIntW(L"ZPlayer", L"EqPreset", 0, p.c_str()), -1, 4);
    for (int i = 0; i < 10; ++i) {
        WCHAR k[24], vBuf[32] = {};
        swprintf_s(k, L"EqBand%d", i);
        if (GetPrivateProfileStringW(L"ZPlayer", k, L"0.0", vBuf, (DWORD)std::size(vBuf), p.c_str()) > 0) {
            s.eqBands[i] = std::clamp((float)_wtof(vBuf), -12.0f, 12.0f);
        } else {
            s.eqBands[i] = 0.0f;
        }
    }

    s.recents.clear();
    WCHAR buf[MAX_PATH * 2];
    for (int i = 0; i < kMaxRecents; ++i) {
        WCHAR key[32];
        swprintf_s(key, L"Recent%d", i);
        DWORD n = GetPrivateProfileStringW(L"ZPlayer", key, L"", buf, (DWORD)std::size(buf), p.c_str());
        if (n > 0 && GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES) {
            s.recents.emplace_back(buf);
        }
    }

    // Hardware profile
    if (GetPrivateProfileStringW(L"HardwareProfile", L"GpuName", L"", buf, (DWORD)std::size(buf), p.c_str()) > 0) {
        s.hwGpuName = buf;
    }
    s.hwVramMB = (uint64_t)GetPrivateProfileIntW(L"HardwareProfile", L"VramMB", 0, p.c_str());
    s.hwCalibrated = GetPrivateProfileIntW(L"HardwareProfile", L"Calibrated", 0, p.c_str()) != 0;
    if (GetPrivateProfileStringW(L"HardwareProfile", L"RifeBenchMs", L"0", buf, (DWORD)std::size(buf), p.c_str()) > 0) {
        s.hwRifeBenchMs = _wtof(buf);
    }
    if (GetPrivateProfileStringW(L"HardwareProfile", L"MemcBenchMs", L"0", buf, (DWORD)std::size(buf), p.c_str()) > 0) {
        s.hwMemcBenchMs = _wtof(buf);
    }
    s.hwRecommendedEngine = std::clamp((int)GetPrivateProfileIntW(L"HardwareProfile", L"RecommendedEngine", 1, p.c_str()), 1, 2);
}

void Save(const ZPlayerSettings& s) {
    std::wstring p = GetSettingsPath();
    auto writeStr = [&](const wchar_t* sec, const wchar_t* k, const wchar_t* v) {
        WritePrivateProfileStringW(sec, k, v, p.c_str());
    };
    auto writeInt = [&](const wchar_t* sec, const wchar_t* k, int v) {
        WCHAR b[32]; swprintf_s(b, L"%d", v); writeStr(sec, k, b);
    };
    auto writeFlt = [&](const wchar_t* sec, const wchar_t* k, double v) {
        WCHAR b[32]; swprintf_s(b, L"%.2f", v); writeStr(sec, k, b);
    };

    writeInt(L"ZPlayer", L"InterpPref", (int)s.interpPref);
    writeInt(L"ZPlayer", L"TargetFps", s.targetFps);
    writeInt(L"ZPlayer", L"SceneCut", s.sceneCutThreshold);
    writeInt(L"ZPlayer", L"Volume", s.volume);
    writeInt(L"ZPlayer", L"Muted", s.muted ? 1 : 0);
    writeInt(L"ZPlayer", L"Loop", s.loop ? 1 : 0);
    writeInt(L"ZPlayer", L"OnTop", s.onTop ? 1 : 0);
    writeInt(L"ZPlayer", L"StartFullscreen", s.startFullscreen ? 1 : 0);
    writeInt(L"ZPlayer", L"CloseAction", s.closeAction);
    writeInt(L"ZPlayer", L"SubtitlesEnabled", s.subtitlesEnabled ? 1 : 0);
    writeInt(L"ZPlayer", L"SubtitleSize", s.subtitleSize);
    writeStr(L"ZPlayer", L"Language", s.language.c_str());
    writeInt(L"ZPlayer", L"EqEnabled", s.eqEnabled ? 1 : 0);
    writeInt(L"ZPlayer", L"EqPreset", s.eqPreset);
    for (int i = 0; i < 10; ++i) {
        WCHAR k[24];
        swprintf_s(k, L"EqBand%d", i);
        writeFlt(L"ZPlayer", k, (double)s.eqBands[i]);
    }

    for (int i = 0; i < kMaxRecents; ++i) {
        WCHAR key[32]; swprintf_s(key, L"Recent%d", i);
        writeStr(L"ZPlayer", key, (i < (int)s.recents.size()) ? s.recents[i].c_str() : L"");
    }

    if (!s.hwGpuName.empty()) {
        writeStr(L"HardwareProfile", L"GpuName", s.hwGpuName.c_str());
        writeInt(L"HardwareProfile", L"VramMB", (int)s.hwVramMB);
        writeInt(L"HardwareProfile", L"Calibrated", s.hwCalibrated ? 1 : 0);
        writeFlt(L"HardwareProfile", L"RifeBenchMs", s.hwRifeBenchMs);
        writeFlt(L"HardwareProfile", L"MemcBenchMs", s.hwMemcBenchMs);
        writeInt(L"HardwareProfile", L"RecommendedEngine", s.hwRecommendedEngine);
    }
}

void AddRecent(ZPlayerSettings& s, const std::wstring& path) {
    if (path.empty()) return;
    s.recents.erase(std::remove_if(s.recents.begin(), s.recents.end(),
        [&](const std::wstring& r) { return _wcsicmp(r.c_str(), path.c_str()) == 0; }),
        s.recents.end());
    s.recents.insert(s.recents.begin(), path);
    if ((int)s.recents.size() > kMaxRecents) s.recents.resize((size_t)kMaxRecents);
}

void ClearRecents(ZPlayerSettings& s) {
    s.recents.clear();
    Save(s);
}

int GetDisplayRefreshHz(HWND hwnd) {
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    HMONITOR hMon = hwnd
        ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    if (hMon && GetMonitorInfoW(hMon, &mi)) {
        DEVMODEW dm = {};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) {
            if (dm.dmDisplayFrequency >= 24 && dm.dmDisplayFrequency <= 500) {
                return (int)dm.dmDisplayFrequency;
            }
        }
    }
    return 60;
}

int EffectiveTargetFps(const ZPlayerSettings& s, HWND hwnd) {
    if (s.targetFps == 0) {
        return std::clamp(GetDisplayRefreshHz(hwnd), 30, 240);
    }
    return std::clamp(s.targetFps, 30, 240);
}

} // namespace ZPSettings
