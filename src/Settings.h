#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

enum class ZInterpPref : int {
    Auto = 0, // Intelligent adaptive RIFE -> MEMC -> Off
    Rife = 1, // Force RIFE v4.6 neural optical flow
    Memc = 2, // Force MEMC D3D11 optical flow
    Off  = 3, // Disabled (native cadence)
};

struct ZPlayerSettings {
    ZInterpPref interpPref = ZInterpPref::Auto;
    int targetFps = 60;          // 60, 90, 120, or 0 = Auto (display Hz)
    int sceneCutThreshold = 16;  // 5..40 (% MAD)
    int volume = 75;             // 0..100 (matches user preference)
    bool muted = false;
    bool loop = true;            // matches user preference (Loop=1)
    bool onTop = false;
    bool startFullscreen = false;
    int closeAction = 0;         // 0 = ask on first close, 1 = minimize to tray, 2 = exit
    bool subtitlesEnabled = true;
    int subtitleSize = 26;       // 20 (small), 26 (medium), 32 (large)
    std::wstring language = L"en"; // "en" (default) or "fr"
    bool eqEnabled = false;
    float eqBands[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }; // -12..+12 dB (31..16k Hz)
    int eqPreset = 0;            // 0=Flat, 1=Bass, 2=Vocal, 3=Rock, 4=Electro, -1=Custom
    std::vector<std::wstring> recents;

    // Portable silent calibration hardware profile
    std::wstring hwGpuName;
    uint64_t hwVramMB = 0;
    bool hwCalibrated = false;
    double hwRifeBenchMs = 0.0;
    double hwMemcBenchMs = 0.0;
    int hwRecommendedEngine = 1; // 1 = RIFE, 2 = MEMC
};

namespace ZPSettings {
    static constexpr int kMaxRecents = 20;
    std::wstring GetExeDir();
    std::wstring GetSettingsPath();
    void Load(ZPlayerSettings& s);
    void Save(const ZPlayerSettings& s);
    void AddRecent(ZPlayerSettings& s, const std::wstring& path);
    void ClearRecents(ZPlayerSettings& s);
    int  GetDisplayRefreshHz(HWND hwnd = nullptr);
    int  EffectiveTargetFps(const ZPlayerSettings& s, HWND hwnd = nullptr);
}
