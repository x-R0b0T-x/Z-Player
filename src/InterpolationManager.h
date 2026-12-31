#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <deque>
#include "Settings.h"

enum class ZActiveEngine : int {
    Off = 0,
    Rife = 1,
    Memc = 2,
    BypassNative = 3,
    SuspendedFastSeek = 4,
};

struct ZTelemetry {
    ZActiveEngine activeEngine = ZActiveEngine::Off;
    double srcFps = 24.0;
    double realOutFps = 0.0;
    int displayHz = 60;
    int targetFps = 60;
    double gpuMs = 0.0;
    double rifeEmaMs = 0.0;
    double memcEmaMs = 0.0;
    uint64_t vramUsedMB = 0;
    uint64_t vramBudgetMB = 0;
    uint64_t droppedFrames = 0;
    int lateInWindow = 0;
    bool calibrated = false;
    std::wstring reason;
};

// Intelligent adaptive RIFE / MEMC / Off manager decoupled cleanly from playback core.
class InterpolationManager {
public:
    InterpolationManager();

    // Silent hardware detection at startup
    void InitializeHardware(const std::wstring& gpuName, uint64_t dedicatedVramMB, int displayHz, bool rifeAvailable, ZPlayerSettings& settings);

    // Notify manager of playback events (commands always take priority!)
    void NotifySeek(double nowSec);
    void NotifySpeed(float speed, double nowSec);
    void NotifyVideoChanged(int width, int height, double srcFps, double nowSec);

    // Choose the active engine for the current frame with hysteresis & stability cooldowns.
    ZActiveEngine SelectEngine(
        ZInterpPref pref,
        bool rifeAvailable,
        double srcFps,
        int targetFps,
        int displayHz,
        float speed,
        double nowSec,
        uint64_t vramUsedMB,
        uint64_t vramBudgetMB);

    // Feed real measured GPU frame time and late-frame status after each rendered frame.
    void ReportFrameSample(
        ZActiveEngine engineUsed,
        double gpuMs,
        bool wasLate,
        int targetFps,
        double nowSec,
        ZPlayerSettings& settings);

    void ReportDroppedFrame();

    const ZTelemetry& GetTelemetry() const { return m_tel; }
    static const wchar_t* EngineShortLabel(ZActiveEngine e);
    static const wchar_t* EngineFullLabel(ZActiveEngine e);

private:
    bool m_rifeAvailable = false;
    bool m_calibrating = false;
    int m_calibSamples = 0;
    double m_calibAccumMs = 0.0;
    bool m_calibrated = false;

    ZActiveEngine m_autoCurrent = ZActiveEngine::Memc;
    double m_lastSeekSec = -10.0;
    double m_overloadSinceSec = -1.0;
    double m_cooldownUntilSec = -1.0;
    double m_lastSwitchSec = -10.0;
    std::deque<double> m_lateTimestamps;
    int m_lastResW = 0, m_lastResH = 0;
    double m_lastTargetFps = 60.0;

    ZTelemetry m_tel;
};
