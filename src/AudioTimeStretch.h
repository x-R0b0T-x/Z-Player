#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

// Pitch-preserving WSOLA (Waveform Similarity Overlap-Add) time-stretcher
// for interleaved float32 PCM audio.
class AudioTimeStretch {
public:
    void Configure(int sampleRate, int channels);
    void Reset();

    // Feeds interleaved float32 samples from the decoder queue.
    void PushInput(const float* samples, size_t frames);
    // Pulls up to maxFrames of pitch-preserved output samples at the given speed.
    // Returns number of output frames written (may be less if input is short).
    size_t Process(std::deque<float>& inputQueue, float speed, float* outSamples, size_t maxFrames);

private:
    void EmitNextGrain(std::deque<float>& inputQueue, float speed);

    int m_sampleRate = 48000;
    int m_channels = 2;
    int m_winLen = 1920;   // ~40 ms Hann window (even)
    int m_hopSynth = 960;  // 50% overlap (exact unity sum for Hann window)
    int m_searchRad = 480; // ~10 ms similarity search radius

    std::vector<float> m_window;     // Hann window weights [m_winLen]
    std::vector<float> m_prevTail;   // Expected natural continuation [m_hopSynth * m_channels]
    std::vector<float> m_olaBuf;     // Overlap-add accumulator [m_winLen * m_channels]
    std::vector<float> m_readyOut;   // Ready output FIFO (interleaved)
    size_t m_readyReadPos = 0;
    double m_anaFrac = 0.0;          // Fractional analysis position carry
    bool m_hasPrev = false;
    bool m_bypassActive = true;
};
