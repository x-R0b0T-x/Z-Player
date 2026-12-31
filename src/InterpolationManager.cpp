#include "InterpolationManager.h"
#include <algorithm>
#include <cmath>

InterpolationManager::InterpolationManager() {}

void InterpolationManager::InitializeHardware(
    const std::wstring& gpuName, uint64_t dedicatedVramMB, int displayHz,
    bool rifeAvailable, ZPlayerSettings& settings)
{
    m_rifeAvailable = rifeAvailable;
    m_tel.displayHz = displayHz;

    // Silent hardware profile check (re-calibrate automatically if GPU changed)
    bool sameGpu = (settings.hwCalibrated && _wcsicmp(settings.hwGpuName.c_str(), gpuName.c_str()) == 0);
    if (sameGpu) {
        m_calibrated = true;
        m_tel.calibrated = true;
        m_tel.rifeEmaMs = settings.hwRifeBenchMs;
        m_tel.memcEmaMs = settings.hwMemcBenchMs;
        m_autoCurrent = (rifeAvailable && settings.hwRecommendedEngine == 1) ? ZActiveEngine::Rife : ZActiveEngine::Memc;
    } else {
        settings.hwGpuName = gpuName;
        settings.hwVramMB = dedicatedVramMB;
        settings.hwCalibrated = false;
        m_calibrated = false;
        m_tel.calibrated = false;
        // Optimistically start with RIFE on dedicated GPUs (>= 3.5 GB VRAM) so first-play calibration tests it silently
        m_autoCurrent = (rifeAvailable && dedicatedVramMB >= 3500) ? ZActiveEngine::Rife : ZActiveEngine::Memc;
    }
    m_tel.activeEngine = m_autoCurrent;
}

void InterpolationManager::NotifySeek(double nowSec) {
    m_lastSeekSec = nowSec;
    m_overloadSinceSec = -1.0;
}

void InterpolationManager::NotifySpeed(float speed, double) {
    if (speed > 1.25f || speed < 0.5f) {
        m_overloadSinceSec = -1.0;
    }
}

void InterpolationManager::NotifyVideoChanged(int width, int height, double srcFps, double nowSec) {
    m_lastResW = width;
    m_lastResH = height;
    m_tel.srcFps = srcFps;
    m_overloadSinceSec = -1.0;
    m_lateTimestamps.clear();
    m_lastSwitchSec = nowSec;
    if (!m_calibrated && m_rifeAvailable) {
        m_calibrating = true;
        m_calibSamples = 0;
        m_calibAccumMs = 0.0;
    }
}

void InterpolationManager::ReportDroppedFrame() {
    ++m_tel.droppedFrames;
}

ZActiveEngine InterpolationManager::SelectEngine(
    ZInterpPref pref,
    bool rifeAvailable,
    double srcFps,
    int targetFps,
    int displayHz,
    float speed,
    double nowSec,
    uint64_t vramUsedMB,
    uint64_t vramBudgetMB)
{
    m_rifeAvailable = rifeAvailable;
    m_tel.srcFps = srcFps;
    m_tel.targetFps = targetFps;
    m_tel.displayHz = displayHz;
    m_tel.vramUsedMB = vramUsedMB;
    m_tel.vramBudgetMB = vramBudgetMB;

    // Prune late frame window (2.0s rolling window)
    while (!m_lateTimestamps.empty() && (nowSec - m_lateTimestamps.front()) > 2.0) {
        m_lateTimestamps.pop_front();
    }
    m_tel.lateInWindow = (int)m_lateTimestamps.size();

    // User explicit Off
    if (pref == ZInterpPref::Off) {
        m_tel.activeEngine = ZActiveEngine::Off;
        m_tel.reason = L"Désactivée par l'utilisateur";
        return ZActiveEngine::Off;
    }

    // Suspend cleanly during fast/slow playback or rapid scrubbing so commands stay instant
    if (speed > 1.25f || speed < 0.5f) {
        m_tel.activeEngine = ZActiveEngine::SuspendedFastSeek;
        m_tel.reason = L"Pause auto (vitesse modifiée)";
        return ZActiveEngine::SuspendedFastSeek;
    }
    if ((nowSec - m_lastSeekSec) < 0.30) {
        m_tel.activeEngine = ZActiveEngine::SuspendedFastSeek;
        m_tel.reason = L"Pause auto (navigation rapide)";
        return ZActiveEngine::SuspendedFastSeek;
    }

    // Bypass automatically when source already matches/exceeds target cadence
    if (srcFps >= (double)targetFps * 0.96) {
        m_tel.activeEngine = ZActiveEngine::BypassNative;
        m_tel.reason = L"Source déjà fluide";
        return ZActiveEngine::BypassNative;
    }

    // Explicit manual override
    if (pref == ZInterpPref::Rife) {
        if (rifeAvailable) {
            m_tel.activeEngine = ZActiveEngine::Rife;
            m_tel.reason = L"Forcé : RIFE v4.6";
            return ZActiveEngine::Rife;
        }
        m_tel.activeEngine = ZActiveEngine::Memc;
        m_tel.reason = L"RIFE indisponible → MEMC";
        return ZActiveEngine::Memc;
    }
    if (pref == ZInterpPref::Memc) {
        m_tel.activeEngine = ZActiveEngine::Memc;
        m_tel.reason = L"Forcé : MEMC GPU";
        return ZActiveEngine::Memc;
    }

    // If user lowered target FPS, allow immediate re-evaluation
    if ((double)targetFps < m_lastTargetFps - 5.0) {
        m_cooldownUntilSec = -1.0;
    }
    m_lastTargetFps = (double)targetFps;

    // Automatic mode with hysteresis & VRAM safety guard
    double vramFrac = (vramBudgetMB > 0) ? ((double)vramUsedMB / (double)vramBudgetMB) : 0.0;
    if (m_autoCurrent == ZActiveEngine::Rife && (!rifeAvailable || vramFrac > 0.92)) {
        m_autoCurrent = ZActiveEngine::Memc;
        m_cooldownUntilSec = nowSec + 8.0;
        m_lastSwitchSec = nowSec;
        m_tel.reason = vramFrac > 0.92 ? L"Mémoire GPU saturée → MEMC" : L"Repli MEMC";
    }

    // Periodic re-evaluation to upgrade back up when cooldown expires and VRAM is healthy
    if (nowSec > m_cooldownUntilSec && (nowSec - m_lastSwitchSec) > 8.0 && vramFrac < 0.80) {
        double budgetMs = 1000.0 / (double)std::max(30, targetFps);
        if (m_autoCurrent == ZActiveEngine::Off) {
            m_autoCurrent = ZActiveEngine::Memc;
            m_lastSwitchSec = nowSec;
            m_tel.reason = L"Réactivation auto MEMC";
        } else if (m_autoCurrent == ZActiveEngine::Memc && rifeAvailable &&
            (!m_calibrated || m_tel.rifeEmaMs < budgetMs * 0.65)) {
            m_autoCurrent = ZActiveEngine::Rife;
            m_lastSwitchSec = nowSec;
            m_tel.reason = L"Passage auto RIFE v4.6";
        }
    }

    m_tel.activeEngine = m_autoCurrent;
    if (m_tel.reason.empty()) {
        m_tel.reason = (m_autoCurrent == ZActiveEngine::Rife) ? L"Auto : RIFE v4.6 optimal" :
            (m_autoCurrent == ZActiveEngine::Memc) ? L"Auto : MEMC GPU" : L"Auto : désactivée";
    }
    return m_autoCurrent;
}

void InterpolationManager::ReportFrameSample(
    ZActiveEngine engineUsed,
    double gpuMs,
    bool wasLate,
    int targetFps,
    double nowSec,
    ZPlayerSettings& settings)
{
    m_tel.gpuMs = gpuMs;
    if (wasLate) {
        m_lateTimestamps.push_back(nowSec);
    }

    if (engineUsed == ZActiveEngine::Rife && gpuMs > 0.01) {
        m_tel.rifeEmaMs = (m_tel.rifeEmaMs <= 0.01) ? gpuMs : (m_tel.rifeEmaMs * 0.85 + gpuMs * 0.15);
    } else if (engineUsed == ZActiveEngine::Memc && gpuMs > 0.01) {
        m_tel.memcEmaMs = (m_tel.memcEmaMs <= 0.01) ? gpuMs : (m_tel.memcEmaMs * 0.85 + gpuMs * 0.15);
    }

    double budgetMs = 1000.0 / (double)std::max(30, targetFps);

    // Silent first-playback calibration (first 12 real frames)
    if (m_calibrating && engineUsed == ZActiveEngine::Rife && gpuMs > 0.01) {
        m_calibAccumMs += gpuMs;
        if (++m_calibSamples >= 12) {
            double avg = m_calibAccumMs / (double)m_calibSamples;
            m_calibrating = false;
            m_calibrated = true;
            m_tel.calibrated = true;
            m_tel.rifeEmaMs = avg;
            settings.hwCalibrated = true;
            settings.hwRifeBenchMs = avg;
            settings.hwRecommendedEngine = (avg < budgetMs * 0.82) ? 1 : 2;
            if (settings.hwRecommendedEngine == 2) {
                m_autoCurrent = ZActiveEngine::Memc;
                m_cooldownUntilSec = nowSec + 12.0;
                m_tel.reason = L"Calibration → MEMC GPU";
            } else {
                m_tel.reason = L"Calibration → RIFE v4.6";
            }
            ZPSettings::Save(settings);
        }
    }

    // Hysteresis overload detection (must persist 2.0s before downgrading)
    bool overloaded = false;
    if (engineUsed == ZActiveEngine::Rife) {
        overloaded = (m_tel.rifeEmaMs > budgetMs * 0.82) || (m_lateTimestamps.size() >= 6);
    } else if (engineUsed == ZActiveEngine::Memc) {
        overloaded = (m_tel.memcEmaMs > budgetMs * 0.90) || (m_lateTimestamps.size() >= 8);
    }

    if (overloaded) {
        if (m_overloadSinceSec < 0.0) m_overloadSinceSec = nowSec;
        else if ((nowSec - m_overloadSinceSec) >= 2.0 && (nowSec - m_lastSwitchSec) > 3.0) {
            if (m_autoCurrent == ZActiveEngine::Rife) {
                m_autoCurrent = ZActiveEngine::Memc;
                m_cooldownUntilSec = nowSec + 10.0;
                m_lastSwitchSec = nowSec;
                m_tel.reason = L"Charge élevée → MEMC GPU";
            } else if (m_autoCurrent == ZActiveEngine::Memc) {
                m_autoCurrent = ZActiveEngine::Off;
                m_cooldownUntilSec = nowSec + 10.0;
                m_lastSwitchSec = nowSec;
                m_tel.reason = L"Charge critique → Lecture native";
            }
            m_overloadSinceSec = -1.0;
            m_lateTimestamps.clear();
        }
    } else {
        m_overloadSinceSec = -1.0;
    }
}

const wchar_t* InterpolationManager::EngineShortLabel(ZActiveEngine e) {
    switch (e) {
    case ZActiveEngine::Rife:              return L"RIFE";
    case ZActiveEngine::Memc:              return L"MEMC";
    case ZActiveEngine::BypassNative:      return L"NATIF";
    case ZActiveEngine::SuspendedFastSeek: return L"PAUSE";
    default:                               return L"OFF";
    }
}

const wchar_t* InterpolationManager::EngineFullLabel(ZActiveEngine e) {
    switch (e) {
    case ZActiveEngine::Rife:              return L"RIFE v4.6 (Neuronal)";
    case ZActiveEngine::Memc:              return L"MEMC GPU (Flux optique)";
    case ZActiveEngine::BypassNative:      return L"Source native (Bypass)";
    case ZActiveEngine::SuspendedFastSeek: return L"Suspendu (navigation)";
    default:                               return L"Désactivée";
    }
}
