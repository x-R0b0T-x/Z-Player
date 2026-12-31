#include "AudioTimeStretch.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
    constexpr double kPi = 3.14159265358979323846;
}

void AudioTimeStretch::Configure(int sampleRate, int channels) {
    m_sampleRate = std::max(8000, sampleRate);
    m_channels = std::max(1, channels);
    m_winLen = (m_sampleRate / 25) & ~1; // ~40 ms, even
    if (m_winLen < 256) m_winLen = 256;
    m_hopSynth = m_winLen / 2;
    m_searchRad = std::max(64, m_sampleRate / 100); // ~10 ms

    m_window.resize((size_t)m_winLen);
    for (int i = 0; i < m_winLen; ++i) {
        // Periodic Hann window gives exact unity sum at 50% overlap.
        m_window[(size_t)i] = (float)(0.5 * (1.0 - std::cos(2.0 * kPi * (double)i / (double)m_winLen)));
    }
    Reset();
}

void AudioTimeStretch::Reset() {
    m_prevTail.assign((size_t)m_hopSynth * m_channels, 0.0f);
    m_olaBuf.assign((size_t)m_winLen * m_channels, 0.0f);
    m_readyOut.clear();
    m_readyReadPos = 0;
    m_anaFrac = 0.0;
    m_hasPrev = false;
    m_bypassActive = true;
}

void AudioTimeStretch::PushInput(const float*, size_t) {
    // Kept for API symmetry; Process reads directly from the shared input deque.
}

void AudioTimeStretch::EmitNextGrain(std::deque<float>& inQ, float speed) {
    const size_t ch = (size_t)m_channels;
    const size_t availFrames = inQ.size() / ch;
    const size_t minNeeded = (size_t)(m_winLen + m_searchRad * 2 + m_hopSynth + 4);
    if (availFrames < minNeeded) return;

    int bestDelta = 0;
    if (m_hasPrev) {
        // Center search around m_searchRad so negative deltas stay >= 0 inside inQ.
        double bestScore = -1e30;
        const int baseOff = m_searchRad;
        for (int delta = -m_searchRad; delta <= m_searchRad; ++delta) {
            const int startF = baseOff + delta;
            if (startF < 0 || (size_t)(startF + m_hopSynth) > availFrames) continue;

            // Normalized cross-correlation on mono downmix (stride 2 for speed).
            double dot = 0.0;
            double eA = 0.0;
            double eB = 0.0;
            for (int i = 0; i < m_hopSynth; i += 2) {
                float a = 0.0f;
                float b = 0.0f;
                const size_t pa = (size_t)i * ch;
                const size_t pb = (size_t)(startF + i) * ch;
                for (size_t c = 0; c < ch; ++c) {
                    a += m_prevTail[pa + c];
                    b += inQ[pb + c];
                }
                dot += (double)a * (double)b;
                eA += (double)a * (double)a;
                eB += (double)b * (double)b;
            }
            const double denom = std::sqrt(eA * eB) + 1e-9;
            const double score = dot / denom;
            if (score > bestScore) {
                bestScore = score;
                bestDelta = delta;
            }
        }
    }

    const int chosenStart = m_hasPrev ? (m_searchRad + bestDelta) : 0;
    // Overlap-add first half with previous tail into ready output buffer.
    const size_t outStart = m_readyOut.size();
    m_readyOut.resize(outStart + (size_t)m_hopSynth * ch);
    for (int i = 0; i < m_hopSynth; ++i) {
        const float wIn = m_window[(size_t)i];
        const size_t srcBase = (size_t)(chosenStart + i) * ch;
        const size_t olaBase = (size_t)i * ch;
        const size_t dstBase = outStart + olaBase;
        for (size_t c = 0; c < ch; ++c) {
            const float s = inQ[srcBase + c] * wIn;
            m_readyOut[dstBase + c] = m_hasPrev ? (m_olaBuf[olaBase + c] + s) : inQ[srcBase + c];
        }
    }

    // Store second half windowed into m_olaBuf, and its unwindowed continuation into m_prevTail.
    for (int i = 0; i < m_hopSynth; ++i) {
        const float wOut = m_window[(size_t)(m_hopSynth + i)];
        const size_t srcBase = (size_t)(chosenStart + m_hopSynth + i) * ch;
        const size_t olaBase = (size_t)i * ch;
        for (size_t c = 0; c < ch; ++c) {
            const float raw = inQ[srcBase + c];
            m_olaBuf[olaBase + c] = raw * wOut;
            m_prevTail[olaBase + c] = raw;
        }
    }
    m_hasPrev = true;

    // Advance input deque by nominal analysis hop Ha = round(Hs * speed).
    const double hopExact = (double)m_hopSynth * (double)std::clamp(speed, 0.25f, 4.0f) + m_anaFrac;
    size_t hopConsume = (size_t)std::floor(hopExact);
    m_anaFrac = hopExact - (double)hopConsume;

    // Keep safety margin so next search stays valid around chosenStart.
    const size_t maxConsume = (availFrames > (size_t)m_searchRad + 1) ? (availFrames - (size_t)m_searchRad - 1) : 0;
    hopConsume = std::min(hopConsume, maxConsume);
    if (hopConsume > 0) {
        inQ.erase(inQ.begin(), inQ.begin() + (ptrdiff_t)(hopConsume * ch));
    }
}

size_t AudioTimeStretch::Process(std::deque<float>& inputQueue, float speed, float* outSamples, size_t maxFrames) {
    if (!outSamples || maxFrames == 0) return 0;
    const size_t ch = (size_t)m_channels;

    // Bypass cleanly at 1.0x speed (zero latency, bit-exact passthrough).
    if (std::fabs(speed - 1.0f) < 0.005f) {
        if (!m_bypassActive) {
            Reset();
            m_bypassActive = true;
        }
        const size_t needed = maxFrames * ch;
        const size_t have = std::min(needed, inputQueue.size());
        for (size_t i = 0; i < have; ++i) outSamples[i] = inputQueue[i];
        if (have > 0) inputQueue.erase(inputQueue.begin(), inputQueue.begin() + (ptrdiff_t)have);
        return have / ch;
    }

    if (m_bypassActive) {
        Reset();
        m_bypassActive = false;
    }

    const size_t targetReady = maxFrames * ch;
    const size_t minNeeded = (size_t)(m_winLen + m_searchRad * 2 + m_hopSynth + 4);
    int safety = 0;
    while ((m_readyOut.size() - m_readyReadPos) < targetReady && safety++ < 16) {
        if (inputQueue.size() / ch < minNeeded) break;
        EmitNextGrain(inputQueue, speed);
    }

    const size_t availReady = m_readyOut.size() - m_readyReadPos;
    const size_t copyCount = std::min(targetReady, availReady);
    if (copyCount > 0) {
        std::memcpy(outSamples, m_readyOut.data() + m_readyReadPos, copyCount * sizeof(float));
        m_readyReadPos += copyCount;
    }
    if (m_readyReadPos >= m_readyOut.size()) {
        m_readyOut.clear();
        m_readyReadPos = 0;
    } else if (m_readyReadPos > (size_t)m_winLen * ch * 2) {
        m_readyOut.erase(m_readyOut.begin(), m_readyOut.begin() + (ptrdiff_t)m_readyReadPos);
        m_readyReadPos = 0;
    }
    return copyCount / ch;
}
