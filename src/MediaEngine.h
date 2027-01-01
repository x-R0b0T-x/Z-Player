#pragma once

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "Chapters.h"
#include "AudioTimeStretch.h"

struct AVFormatContext;
struct AVCodecContext;
struct SwsContext;
struct SwrContext;
struct AVBufferRef;

using Microsoft::WRL::ComPtr;

struct DecodedVideoFrame {
    double ptsSec = 0.0;
    double durSec = 0.041667;
    uint64_t seekSerial = 0;
    int cropX = 0;
    int cropY = 0;
    int visW = 0;
    int visH = 0;
    int pitch = 0;
    int planeH = 0;
    ComPtr<ID3D11Texture2D> dxgiTex;
    UINT subIdx = 0;
    std::vector<uint8_t> cpuNv12;
    ComPtr<IMFSample> sampleKeepAlive;
};

struct ZTrackInfo {
    int streamIndex = -1;
    std::wstring label;
    std::wstring lang;
    std::wstring codec;
};

class MediaEngine {
public:
    MediaEngine();
    ~MediaEngine();

    bool Open(const std::wstring& path, ID3D11Device* d3dDevice, std::wstring& outError,
              const std::wstring& auxAudioUrl = L"", const std::wstring& displayTitle = L"",
              bool forceLive = false);
    void Close();

    bool IsOpen() const { return m_isOpen.load(); }
    bool IsPlaying() const { return m_playing.load(); }
    bool IsEof() const { return m_videoEof.load() && m_audioEof.load(); }
    bool HasVideo() const { return m_hasVideo; }
    bool HasAudio() const { return m_hasAudio; }
    bool IsLiveStream() const { return m_isLiveStream; }
    bool IsNetworkUrl() const { return m_isNetworkUrl; }
    bool IsUsingFfmpeg() const { return m_useFfmpeg; }

    void Play();
    void Pause();
    void Seek(double sec);

    void SetVolume(float vol01);
    void SetMuted(bool muted);
    void SetSpeed(float speed);
    void SetEqualizer(bool enabled, const float bandsDb[10]);

    double GetPlaybackTimeSec();
    double GetDurationSec() const { return m_durationSec; }
    double GetSourceFps() const { return m_srcFps; }
    int GetVideoWidth() const { return m_visW; }
    int GetVideoHeight() const { return m_visH; }
    const std::wstring& GetCurrentPath() const { return m_path; }
    bool IsHardwareDecode() const { return m_hwDecode; }

    std::wstring GetVideoCodecName() const;
    std::wstring GetAudioCodecName() const;
    std::wstring GetAudioInfoText() const;
    std::wstring GetStreamTitle() const;
    std::wstring GetStationName() const;
    std::wstring GetIcyUrl() const;

    std::vector<ZTrackInfo> GetAudioTracks() const;
    int GetActiveAudioTrack() const;
    bool SelectAudioTrack(int trackIdx);

    std::vector<ZTrackInfo> GetSubtitleTracks() const;
    int GetActiveSubtitleTrack() const;
    bool SelectSubtitleTrack(int trackIdx); // -1 disables embedded subtitles

    std::vector<ZChapter> GetEmbeddedChapters() const;

    void SetSubtitleCallback(std::function<void(double startSec, double endSec, const std::wstring& text)> cb);
    void GetAudioSpectrum(float outBands[48]) const;
    std::vector<uint8_t> GetCoverArtBytes() const;
    uint64_t GetAudioSamplesPlayed() const { return m_audPlayedAtomic.load(std::memory_order_relaxed); }
    double GetAudioClockSec() const { return m_audClockSecAtomic.load(std::memory_order_relaxed); }
    bool IsSeekInProgress() const { return m_seekInProgress.load(std::memory_order_acquire); }
    uint64_t GetSeekSerial() const { return m_seekSerial.load(std::memory_order_acquire); }

    bool PopNextVideoFrame(DecodedVideoFrame& outFrame);
    bool PeekNextVideoFramePts(double& outPts);
    size_t GetQueuedVideoCount();

private:
    bool OpenWithFfmpeg(const std::wstring& path, ID3D11Device* d3dDevice, std::wstring& outError,
                        const std::wstring& auxAudioUrl, const std::wstring& displayTitle, bool forceLive);
    bool OpenWithMf(const std::wstring& path, ID3D11Device* d3dDevice, std::wstring& outError);
    void CloseFfmpeg();
    void FfmpegReaderLoop();
    void UpdateFfmpegMetadataLocked();
    bool ReopenFfmpegAudioStreamLocked(int streamIndex);
    bool ReopenFfmpegSubStreamLocked(int streamIndex);
    static int FfmpegInterruptCb(void* opaque);

    bool InitWasapi();
    void ShutdownWasapi();
    void MfReaderLoop();
    void AudioLoop();
    void UpdateSpectrum(const float* samples, UINT32 frames, UINT32 channels);
    void ClearQueues();
    void ResetClockLocked(double anchorSec);
    double ComputeMasterClockLocked() const;

    std::atomic<bool> m_isOpen{ false };
    std::atomic<bool> m_playing{ false };
    std::atomic<bool> m_stopReq{ false };
    std::atomic<bool> m_videoEof{ false };
    std::atomic<bool> m_audioEof{ false };

    std::atomic<float> m_volume{ 0.8f };
    std::atomic<bool>  m_muted{ false };
    std::atomic<float> m_speed{ 1.0f };
    std::atomic<bool>  m_eqEnabled{ false };
    std::atomic<uint32_t> m_eqVersion{ 0 };
    std::mutex m_eqMutex;
    float m_eqGainsDb[10] = {};

    std::wstring m_path;
    bool m_useFfmpeg = false;
    bool m_isLiveStream = false;
    bool m_isNetworkUrl = false;
    bool m_hasVideo = false;
    bool m_hasAudio = false;
    bool m_hwDecode = false;
    double m_durationSec = 0.0;
    double m_srcFps = 24.0;
    int m_visW = 0, m_visH = 0;
    int m_cropX = 0, m_cropY = 0;
    int m_codedW = 0, m_codedH = 0;
    int m_stride = 0;

    // Metadata & tracks
    mutable std::mutex m_metaMutex;
    std::wstring m_videoCodecName;
    std::wstring m_audioCodecName;
    std::wstring m_audioInfoText;
    std::wstring m_streamTitle;
    std::wstring m_stationName;
    std::wstring m_icyUrl;
    std::vector<ZTrackInfo> m_audioTracks;
    std::vector<ZTrackInfo> m_subTracks;
    int m_activeAudioTrackIdx = -1;
    int m_activeSubTrackIdx = -1;
    std::vector<ZChapter> m_embeddedChapters;
    std::vector<uint8_t> m_coverArtBytes;

    std::mutex m_subCbMutex;
    std::function<void(double, double, const std::wstring&)> m_subCallback;

    // FFmpeg state
    std::mutex m_ffMutex;
    AVFormatContext* m_fmtCtx = nullptr;
    AVFormatContext* m_audFmtCtx = nullptr;
    AVCodecContext*  m_vidDec = nullptr;
    AVCodecContext*  m_audDec = nullptr;
    AVCodecContext*  m_subDec = nullptr;
    AVBufferRef*     m_hwDevCtx = nullptr;
    SwsContext*      m_swsCtx = nullptr;
    SwrContext*      m_swrCtx = nullptr;
    int m_ffVidStream = -1;
    int m_ffAudStream = -1;
    int m_ffSubStream = -1;
    int m_swsSrcW = 0, m_swsSrcH = 0, m_swsSrcFmt = -1;
    double m_startTimeSec = 0.0;
    double m_audStartTimeSec = 0.0;
    double m_lastMetaPollSec = 0.0;
    int m_pendingAudTrack = -2; // -2 none
    int m_pendingSubTrack = -2; // -2 none, -1 off
    bool m_isNetworkOpen = false;
    ULONGLONG m_openStartTick = 0;

    // Media Foundation fallback state
    ComPtr<IMFDXGIDeviceManager> m_dxgiMgr;
    UINT m_resetToken = 0;
    ComPtr<IMFSourceReader> m_reader;
    std::mutex m_readerMutex;

    // Queues
    std::mutex m_vidMutex;
    std::condition_variable m_vidCv;
    std::deque<DecodedVideoFrame> m_vidQueue;
    static constexpr size_t kMaxVideoQueue = 5;

    std::mutex m_audMutex;
    std::deque<float> m_audPcm;
    UINT32 m_audRate = 48000;
    UINT32 m_audChannels = 2;
    size_t m_maxAudSamples = 48000 * 2;
    double m_audSpeedPhase = 0.0;
    double m_audFirstPtsSec = 0.0;
    bool m_audGotFirstPts = false;
    uint64_t m_audSamplesPlayed = 0;
    std::atomic<uint64_t> m_audPlayedAtomic{ 0 };
    std::atomic<double> m_audClockSecAtomic{ 0.0 };
    std::atomic<bool> m_audFlushStretchReq{ false };
    std::atomic<bool> m_seekInProgress{ false };
    std::atomic<uint64_t> m_seekSerial{ 0 };
    uint64_t m_audPcmSerial = 0;
    double m_audClockBasePts = 0.0;
    uint64_t m_audClockFramesSinceBase = 0;
    bool m_audClockValid = false;
    AudioTimeStretch m_timeStretch;

    // 48-band real FFT audio spectrum analyzer for Radio & Audio Obsidian Blade view
    mutable std::mutex m_specMutex;
    float m_spectrum[48] = {};
    float m_fftRing[1024] = {};
    int m_fftWritePos = 0;

    // WASAPI
    ComPtr<IMMDeviceEnumerator> m_mmEnum;
    ComPtr<IMMDevice> m_mmDev;
    ComPtr<IAudioClient> m_audClient;
    ComPtr<IAudioRenderClient> m_audRender;
    ComPtr<IAudioClock> m_audClock;
    UINT32 m_audBufFrames = 0;
    bool m_wasapiReady = false;

    // Master clock
    std::mutex m_clockMutex;
    LARGE_INTEGER m_qpcFreq = {};
    LARGE_INTEGER m_clockStartQpc = {};
    double m_clockAnchorSec = 0.0;
    bool m_clockRunning = false;

    // Threads
    std::thread m_readerThread;
    std::thread m_audioThread;

    // Pending seek
    std::mutex m_seekMutex;
    bool m_seekPending = false;
    double m_seekTargetSec = 0.0;
    uint64_t m_seekPendingSerial = 0;
};
