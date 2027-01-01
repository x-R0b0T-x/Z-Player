#include "MediaEngine.h"
#include "CodecRuntime.h"
#include "Favorites.h"
#include "Subtitles.h"
#include <mferror.h>
#include <propvarutil.h>
#include <avrt.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace {
    std::string WideToUtf8(const std::wstring& w) {
        if (w.empty()) return "";
        int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return "";
        std::string out(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
        return out;
    }

    std::wstring Utf8ToWide(const char* s) {
        if (!s || !s[0]) return L"";
        int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
        if (n > 1) {
            std::wstring out(n - 1, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n - 1);
            return out;
        }
        n = MultiByteToWideChar(1252, 0, s, -1, nullptr, 0);
        if (n > 1) {
            std::wstring out(n - 1, L'\0');
            MultiByteToWideChar(1252, 0, s, -1, out.data(), n - 1);
            return out;
        }
        return L"";
    }

    std::wstring ToUpperW(std::wstring s) {
        for (auto& c : s) c = (wchar_t)towupper(c);
        return s;
    }

    bool IsTextSubtitleCodec(enum AVCodecID id) {
        return id == AV_CODEC_ID_SUBRIP ||
               id == AV_CODEC_ID_SRT ||
               id == AV_CODEC_ID_ASS ||
               id == AV_CODEC_ID_SSA ||
               id == AV_CODEC_ID_WEBVTT ||
               id == AV_CODEC_ID_MOV_TEXT ||
               id == AV_CODEC_ID_TEXT;
    }

    std::wstring ExtractAssDialogueText(const char* assLine) {
        if (!assLine || !assLine[0]) return L"";
        // FFmpeg AVSubtitle::rects[i]->ass format: "ReadOrder,Layer,Style,Name,MarginL,MarginR,MarginV,Effect,Text"
        const char* p = assLine;
        int commas = 0;
        while (*p && commas < 8) {
            if (*p == ',') ++commas;
            ++p;
        }
        return SubtitleEngine::StripSubtitleTags(Utf8ToWide(commas == 8 ? p : assLine));
    }

    double GetStreamTimeSec(const AVStream* st, int64_t ts) {
        if (!st || ts == AV_NOPTS_VALUE) return 0.0;
        return (double)ts * ((double)st->time_base.num / std::max(1.0, (double)st->time_base.den));
    }

    std::wstring ReadDictValue(const CodecRuntime& ff, AVDictionary* dict, const char* key) {
        if (!dict || !ff.av_dict_get) return L"";
        AVDictionaryEntry* e = ff.av_dict_get(dict, key, nullptr, AV_DICT_IGNORE_SUFFIX);
        if (!e || !e->value) return L"";
        return Utf8ToWide(e->value);
    }

    bool IsBlockedExecutableExt(const std::wstring& path) {
        size_t slash = path.find_last_of(L"\\/");
        size_t dot = path.find_last_of(L'.');
        if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return false;
        std::wstring ext = path.substr(dot);
        for (auto& c : ext) c = (wchar_t)towlower(c);
        static const wchar_t* kBlocked[] = {
            L".exe", L".dll", L".sys", L".msi", L".com", L".scr",
            L".ocx", L".drv", L".cpl", L".bat", L".cmd", L".lnk"
        };
        for (const wchar_t* b : kBlocked) {
            if (ext == b) return true;
        }
        return false;
    }

    std::wstring FormatIsoLang(const std::wstring& lang) {
        std::wstring l = lang;
        for (auto& c : l) c = (wchar_t)towlower(c);
        if (l == L"fre" || l == L"fra" || l == L"fr") return L"Français";
        if (l == L"eng" || l == L"en") return L"English";
        if (l == L"spa" || l == L"es") return L"Español";
        if (l == L"ger" || l == L"deu" || l == L"de") return L"Deutsch";
        if (l == L"ita" || l == L"it") return L"Italiano";
        if (l == L"jpn" || l == L"ja") return L"日本語";
        if (l == L"por" || l == L"pt") return L"Português";
        if (l == L"rus" || l == L"ru") return L"Русский";
        return lang;
    }
}

MediaEngine::MediaEngine() {
    QueryPerformanceFrequency(&m_qpcFreq);
}

MediaEngine::~MediaEngine() {
    Close();
}

int MediaEngine::FfmpegInterruptCb(void* opaque) {
    auto* self = reinterpret_cast<MediaEngine*>(opaque);
    if (!self) return 0;
    if (self->m_stopReq.load(std::memory_order_relaxed)) return 1;
    // Guard against stuck network open beyond 12s
    if (self->m_isNetworkOpen && !self->m_isOpen.load(std::memory_order_relaxed)) {
        if (GetTickCount64() - self->m_openStartTick > 12000) return 1;
    }
    return 0;
}

void MediaEngine::ShutdownWasapi() {
    if (m_audClient) m_audClient->Stop();
    m_audClock.Reset();
    m_audRender.Reset();
    m_audClient.Reset();
    m_mmDev.Reset();
    m_mmEnum.Reset();
    m_wasapiReady = false;
}

bool MediaEngine::InitWasapi() {
    ShutdownWasapi();
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&m_mmEnum));
    if (FAILED(hr)) return false;
    hr = m_mmEnum->GetDefaultAudioEndpoint(eRender, eConsole, &m_mmDev);
    if (FAILED(hr)) return false;
    hr = m_mmDev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&m_audClient);
    if (FAILED(hr)) return false;

    WAVEFORMATEX* mixFmt = nullptr;
    hr = m_audClient->GetMixFormat(&mixFmt);
    if (FAILED(hr) || !mixFmt) return false;

    m_audRate = mixFmt->nSamplesPerSec;
    m_audChannels = std::max<UINT32>(1, mixFmt->nChannels);
    m_maxAudSamples = (size_t)m_audRate * m_audChannels * 2; // 2.0 sec cap (helps smooth live radio)

    REFERENCE_TIME hnsBuf = 600000; // 60ms shared buffer for instant seek response
    hr = m_audClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hnsBuf, 0, mixFmt, nullptr);
    CoTaskMemFree(mixFmt);
    if (FAILED(hr)) return false;

    hr = m_audClient->GetBufferSize(&m_audBufFrames);
    if (FAILED(hr)) return false;
    hr = m_audClient->GetService(IID_PPV_ARGS(&m_audRender));
    if (FAILED(hr)) return false;
    m_audClient->GetService(IID_PPV_ARGS(&m_audClock));

    m_wasapiReady = true;
    return true;
}

void MediaEngine::ClearQueues() {
    {
        std::lock_guard<std::mutex> lock(m_vidMutex);
        m_vidQueue.clear();
    }
    m_vidCv.notify_all();
    {
        std::lock_guard<std::mutex> lock(m_audMutex);
        m_audPcm.clear();
        m_audGotFirstPts = false;
        m_audSpeedPhase = 0.0;
        m_audSamplesPlayed = 0;
    }
    m_audPlayedAtomic.store(0, std::memory_order_relaxed);
}

void MediaEngine::ResetClockLocked(double anchorSec) {
    m_clockAnchorSec = std::max(0.0, anchorSec);
    QueryPerformanceCounter(&m_clockStartQpc);
}

double MediaEngine::ComputeMasterClockLocked() const {
    if (!m_clockRunning || m_seekInProgress.load(std::memory_order_relaxed)) return m_clockAnchorSec;
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = (double)(now.QuadPart - m_clockStartQpc.QuadPart) / (double)m_qpcFreq.QuadPart;
    double cur = m_clockAnchorSec + dt * (double)m_speed.load(std::memory_order_relaxed);
    if (!m_isLiveStream && m_durationSec > 0.0 && cur > m_durationSec) cur = m_durationSec;
    return cur;
}

double MediaEngine::GetPlaybackTimeSec() {
    std::lock_guard<std::mutex> lock(m_clockMutex);
    return ComputeMasterClockLocked();
}

std::wstring MediaEngine::GetVideoCodecName() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_videoCodecName;
}
std::wstring MediaEngine::GetAudioCodecName() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_audioCodecName;
}
std::wstring MediaEngine::GetAudioInfoText() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_audioInfoText;
}
std::wstring MediaEngine::GetStreamTitle() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_streamTitle;
}
std::wstring MediaEngine::GetStationName() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_stationName;
}
std::wstring MediaEngine::GetIcyUrl() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_icyUrl;
}
std::vector<ZTrackInfo> MediaEngine::GetAudioTracks() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_audioTracks;
}
int MediaEngine::GetActiveAudioTrack() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_activeAudioTrackIdx;
}
std::vector<ZTrackInfo> MediaEngine::GetSubtitleTracks() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_subTracks;
}
int MediaEngine::GetActiveSubtitleTrack() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_activeSubTrackIdx;
}
std::vector<ZChapter> MediaEngine::GetEmbeddedChapters() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_embeddedChapters;
}
void MediaEngine::SetSubtitleCallback(std::function<void(double, double, const std::wstring&)> cb) {
    std::lock_guard<std::mutex> lock(m_subCbMutex);
    m_subCallback = std::move(cb);
}
void MediaEngine::GetAudioSpectrum(float outBands[48]) const {
    std::lock_guard<std::mutex> lock(m_specMutex);
    std::memcpy(outBands, m_spectrum, sizeof(float) * 48);
}
std::vector<uint8_t> MediaEngine::GetCoverArtBytes() const {
    std::lock_guard<std::mutex> lock(m_metaMutex);
    return m_coverArtBytes;
}

bool MediaEngine::SelectAudioTrack(int trackIdx) {
    if (!m_useFfmpeg || !m_isOpen.load()) return false;
    {
        std::lock_guard<std::mutex> m(m_metaMutex);
        if (trackIdx < 0 || trackIdx >= (int)m_audioTracks.size()) return false;
        m_activeAudioTrackIdx = trackIdx;
        m_pendingAudTrack = m_audioTracks[trackIdx].streamIndex;
    }
    if (!m_isLiveStream) {
        Seek(GetPlaybackTimeSec());
    } else {
        m_vidCv.notify_all();
    }
    return true;
}

bool MediaEngine::SelectSubtitleTrack(int trackIdx) {
    if (!m_useFfmpeg || !m_isOpen.load()) return false;
    {
        std::lock_guard<std::mutex> m(m_metaMutex);
        if (trackIdx < -1 || trackIdx >= (int)m_subTracks.size()) return false;
        m_activeSubTrackIdx = trackIdx;
        m_pendingSubTrack = (trackIdx == -1) ? -1 : m_subTracks[trackIdx].streamIndex;
    }
    if (trackIdx >= 0 && !m_isLiveStream) {
        Seek(std::max(0.0, GetPlaybackTimeSec() - 0.05));
    } else {
        m_vidCv.notify_all();
    }
    return true;
}

bool MediaEngine::Open(const std::wstring& path, ID3D11Device* d3dDevice, std::wstring& outError,
                       const std::wstring& auxAudioUrl, const std::wstring& displayTitle, bool forceLive) {
    Close();
    outError.clear();
    m_path = path;
    m_useFfmpeg = false;
    m_isNetworkUrl = ZFavorites::IsStreamUrl(path);
    m_isLiveStream = forceLive || (m_isNetworkUrl && auxAudioUrl.empty());
    if (!m_isNetworkUrl && IsBlockedExecutableExt(path)) {
        outError = L"Fichier exécutable ou système ignoré (non média).";
        return false;
    }
    m_hasVideo = false;
    m_hasAudio = false;
    m_hwDecode = false;
    m_durationSec = 0.0;
    m_srcFps = 24.0;
    m_visW = 0; m_visH = 0;
    m_cropX = 0; m_cropY = 0;
    m_videoEof.store(false);
    m_audioEof.store(false);
    m_stopReq.store(false);
    m_pendingAudTrack = -2;
    m_pendingSubTrack = -2;

    {
        std::lock_guard<std::mutex> lock(m_metaMutex);
        m_videoCodecName.clear();
        m_audioCodecName.clear();
        m_audioInfoText.clear();
        m_streamTitle.clear();
        m_stationName.clear();
        m_icyUrl.clear();
        m_audioTracks.clear();
        m_subTracks.clear();
        m_embeddedChapters.clear();
        m_coverArtBytes.clear();
        m_activeAudioTrackIdx = -1;
        m_activeSubTrackIdx = -1;
    }
    m_startTimeSec = 0.0;
    m_audStartTimeSec = 0.0;
    m_audFlushStretchReq.store(false);
    m_seekInProgress.store(false, std::memory_order_release);
    m_seekSerial.store(0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> sl(m_seekMutex);
        m_seekPending = false;
        m_seekTargetSec = 0.0;
        m_seekPendingSerial = 0;
    }
    {
        std::lock_guard<std::mutex> al(m_audMutex);
        m_audPcmSerial = 0;
    }
    m_audPlayedAtomic.store(0, std::memory_order_relaxed);
    m_audClockSecAtomic.store(0.0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> clockLock(m_clockMutex);
        m_audClockValid = false;
        m_audClockBasePts = 0.0;
        m_audClockFramesSinceBase = 0;
    }
    {
        std::lock_guard<std::mutex> lock(m_specMutex);
        std::memset(m_spectrum, 0, sizeof(m_spectrum));
        std::memset(m_fftRing, 0, sizeof(m_fftRing));
        m_fftWritePos = 0;
    }

    // Primary universal engine: optional x64 LGPL FFmpeg 8.1 in %LOCALAPPDATA%\Z-Player\ffmpeg
    if (CodecRuntime::Instance().EnsureLoaded()) {
        if (OpenWithFfmpeg(path, d3dDevice, outError, auxAudioUrl, displayTitle, forceLive)) {
            return true;
        }
        if (m_isNetworkUrl) return false;
    }

    // Seamless fallback to Windows Media Foundation
    bool mfOk = OpenWithMf(path, d3dDevice, outError);
    if (!mfOk && !CodecRuntime::Instance().IsLoaded()) {
        outError = L"FFmpeg x64 requis pour ce format (Paramètres > Modules)";
    }
    return mfOk;
}

void MediaEngine::CloseFfmpeg() {
    auto& ff = CodecRuntime::Instance();
    std::lock_guard<std::mutex> lock(m_ffMutex);
    if (m_swsCtx && ff.sws_freeContext) { ff.sws_freeContext(m_swsCtx); m_swsCtx = nullptr; }
    if (m_swrCtx && ff.swr_free) { ff.swr_free(&m_swrCtx); m_swrCtx = nullptr; }
    if (m_vidDec && ff.avcodec_free_context) { ff.avcodec_free_context(&m_vidDec); m_vidDec = nullptr; }
    if (m_audDec && ff.avcodec_free_context) { ff.avcodec_free_context(&m_audDec); m_audDec = nullptr; }
    if (m_subDec && ff.avcodec_free_context) { ff.avcodec_free_context(&m_subDec); m_subDec = nullptr; }
    if (m_hwDevCtx && ff.av_buffer_unref) { ff.av_buffer_unref(&m_hwDevCtx); m_hwDevCtx = nullptr; }
    if (m_audFmtCtx && ff.avformat_close_input) { ff.avformat_close_input(&m_audFmtCtx); m_audFmtCtx = nullptr; }
    if (m_fmtCtx && ff.avformat_close_input) { ff.avformat_close_input(&m_fmtCtx); m_fmtCtx = nullptr; }
    m_ffVidStream = -1;
    m_ffAudStream = -1;
    m_ffSubStream = -1;
    m_swsSrcW = m_swsSrcH = 0;
    m_swsSrcFmt = -1;
}

bool MediaEngine::ReopenFfmpegAudioStreamLocked(int streamIndex) {
    auto& ff = CodecRuntime::Instance();
    AVFormatContext* afmt = m_audFmtCtx ? m_audFmtCtx : m_fmtCtx;
    if (!afmt || streamIndex < 0 || streamIndex >= (int)afmt->nb_streams) return false;
    if (m_swrCtx) { ff.swr_free(&m_swrCtx); m_swrCtx = nullptr; }
    if (m_audDec) { ff.avcodec_free_context(&m_audDec); m_audDec = nullptr; }

    AVStream* st = afmt->streams[streamIndex];
    const AVCodec* dec = ff.avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) return false;
    AVCodecContext* ctx = ff.avcodec_alloc_context3(dec);
    if (!ctx) return false;
    if (ff.avcodec_parameters_to_context(ctx, st->codecpar) < 0 || ff.avcodec_open2(ctx, dec, nullptr) < 0) {
        ff.avcodec_free_context(&ctx);
        return false;
    }

    AVChannelLayout outLayout = {};
    ff.av_channel_layout_default(&outLayout, (int)m_audChannels);
    AVChannelLayout inLayout = {};
    if (ctx->ch_layout.nb_channels > 0) {
        ff.av_channel_layout_copy(&inLayout, &ctx->ch_layout);
    } else {
        ff.av_channel_layout_default(&inLayout, std::max(1, st->codecpar->ch_layout.nb_channels));
    }

    SwrContext* swr = nullptr;
    int sr = (ctx->sample_rate > 0) ? ctx->sample_rate : (int)m_audRate;
    enum AVSampleFormat inFmt = (ctx->sample_fmt != AV_SAMPLE_FMT_NONE) ? ctx->sample_fmt : AV_SAMPLE_FMT_FLTP;
    int rc = ff.swr_alloc_set_opts2(
        &swr, &outLayout, AV_SAMPLE_FMT_FLT, (int)m_audRate,
        &inLayout, inFmt, sr, 0, nullptr);
    ff.av_channel_layout_uninit(&outLayout);
    ff.av_channel_layout_uninit(&inLayout);
    if (rc < 0 || !swr || ff.swr_init(swr) < 0) {
        if (swr) ff.swr_free(&swr);
        ff.avcodec_free_context(&ctx);
        return false;
    }

    m_audDec = ctx;
    m_swrCtx = swr;
    m_ffAudStream = streamIndex;
    {
        std::lock_guard<std::mutex> mlock(m_metaMutex);
        m_audioCodecName = ToUpperW(Utf8ToWide(ff.avcodec_get_name(st->codecpar->codec_id)));
        wchar_t ibuf[128];
        int kbps = (int)(st->codecpar->bit_rate / 1000);
        if (kbps > 0) swprintf_s(ibuf, L"%s · %d kbps · %d Hz", m_audioCodecName.c_str(), kbps, sr);
        else swprintf_s(ibuf, L"%s · %d Hz", m_audioCodecName.c_str(), sr);
        m_audioInfoText = ibuf;
    }
    return true;
}

bool MediaEngine::ReopenFfmpegSubStreamLocked(int streamIndex) {
    auto& ff = CodecRuntime::Instance();
    if (m_subDec) { ff.avcodec_free_context(&m_subDec); m_subDec = nullptr; }
    m_ffSubStream = -1;
    if (streamIndex < 0 || !m_fmtCtx || streamIndex >= (int)m_fmtCtx->nb_streams) return true;

    AVStream* st = m_fmtCtx->streams[streamIndex];
    if (!IsTextSubtitleCodec(st->codecpar->codec_id)) return false;
    const AVCodec* dec = ff.avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) return false;
    AVCodecContext* ctx = ff.avcodec_alloc_context3(dec);
    if (!ctx) return false;
    if (ff.avcodec_parameters_to_context(ctx, st->codecpar) < 0 || ff.avcodec_open2(ctx, dec, nullptr) < 0) {
        ff.avcodec_free_context(&ctx);
        return false;
    }
    m_subDec = ctx;
    m_ffSubStream = streamIndex;
    return true;
}

void MediaEngine::UpdateFfmpegMetadataLocked() {
    auto& ff = CodecRuntime::Instance();
    if (!m_fmtCtx) return;
    std::wstring icyName = ReadDictValue(ff, m_fmtCtx->metadata, "icy-name");
    std::wstring icyUrl = ReadDictValue(ff, m_fmtCtx->metadata, "icy-url");
    std::wstring title = ReadDictValue(ff, m_fmtCtx->metadata, "StreamTitle");
    if (title.empty()) title = ReadDictValue(ff, m_fmtCtx->metadata, "title");
    std::wstring artist = ReadDictValue(ff, m_fmtCtx->metadata, "artist");
    std::wstring album = ReadDictValue(ff, m_fmtCtx->metadata, "album");

    if (m_ffAudStream >= 0 && m_ffAudStream < (int)m_fmtCtx->nb_streams) {
        AVDictionary* sm = m_fmtCtx->streams[m_ffAudStream]->metadata;
        if (icyName.empty()) icyName = ReadDictValue(ff, sm, "icy-name");
        if (icyUrl.empty()) icyUrl = ReadDictValue(ff, sm, "icy-url");
        std::wstring stTitle = ReadDictValue(ff, sm, "StreamTitle");
        if (!stTitle.empty()) title = stTitle;
        if (title.empty()) title = ReadDictValue(ff, sm, "title");
        if (artist.empty()) artist = ReadDictValue(ff, sm, "artist");
        if (album.empty()) album = ReadDictValue(ff, sm, "album");
    }

    std::lock_guard<std::mutex> mlock(m_metaMutex);
    if (!icyName.empty()) m_stationName = icyName;
    else if (!artist.empty() && m_stationName.empty()) m_stationName = artist + (album.empty() ? L"" : (L" - " + album));
    if (!icyUrl.empty()) m_icyUrl = icyUrl;
    if (!title.empty()) m_streamTitle = title;
}

bool MediaEngine::OpenWithFfmpeg(const std::wstring& path, ID3D11Device* d3dDevice, std::wstring& outError,
                                 const std::wstring& auxAudioUrl, const std::wstring& displayTitle, bool forceLive) {
    (void)d3dDevice;
    auto& ff = CodecRuntime::Instance();
    if (!ff.IsLoaded()) return false;

    std::string urlUtf8 = WideToUtf8(path);
    AVFormatContext* fmt = ff.avformat_alloc_context();
    if (!fmt) {
        outError = L"Mémoire insuffisante pour initialiser le décodeur.";
        return false;
    }

    m_isNetworkOpen = m_isNetworkUrl;
    m_openStartTick = GetTickCount64();
    fmt->interrupt_callback.callback = FfmpegInterruptCb;
    fmt->interrupt_callback.opaque = this;

    int rc = -1;
    for (int attempt = 0; attempt < (m_isNetworkUrl ? 2 : 1); ++attempt) {
        if (m_stopReq.load()) break;
        if (attempt > 0) {
            if (!fmt) fmt = ff.avformat_alloc_context();
            if (!fmt) break;
            m_openStartTick = GetTickCount64();
            fmt->interrupt_callback.callback = FfmpegInterruptCb;
            fmt->interrupt_callback.opaque = this;
            Sleep(250);
        }
        AVDictionary* opts = nullptr;
        if (m_isNetworkUrl) {
            ff.av_dict_set(&opts, "icy", "1", 0);
            ff.av_dict_set(&opts, "reconnect", "1", 0);
            ff.av_dict_set(&opts, "reconnect_streamed", "1", 0);
            ff.av_dict_set(&opts, "reconnect_delay_max", "3", 0);
            ff.av_dict_set(&opts, "rw_timeout", "10000000", 0);
            ff.av_dict_set(&opts, "timeout", "10000000", 0);
            ff.av_dict_set(&opts, "user_agent", "Z-Player/1.1", 0);
        }
        rc = ff.avformat_open_input(&fmt, urlUtf8.c_str(), nullptr, &opts);
        ff.av_dict_free(&opts);
        if (rc >= 0 && fmt) break;
    }
    if (rc < 0 || !fmt) {
        outError = m_isNetworkUrl
            ? L"Impossible de se connecter à cette vidéo ou flux réseau."
            : L"Impossible d'ouvrir ce fichier média.";
        return false;
    }

    if (m_isNetworkUrl && auxAudioUrl.empty()) {
        fmt->probesize = 524288;
        fmt->max_analyze_duration = 2000000;
    }
    if (ff.avformat_find_stream_info(fmt, nullptr) < 0) {
        ff.avformat_close_input(&fmt);
        outError = L"Impossible d'analyser les pistes du média.";
        return false;
    }

    m_fmtCtx = fmt;
    m_useFfmpeg = true;
    m_startTimeSec = (fmt->start_time != AV_NOPTS_VALUE && !forceLive)
        ? ((double)fmt->start_time / (double)AV_TIME_BASE)
        : 0.0;

    if (fmt->duration > 0 && fmt->duration != AV_NOPTS_VALUE && !forceLive) {
        m_durationSec = (double)fmt->duration / (double)AV_TIME_BASE;
    } else {
        m_durationSec = 0.0;
    }

    // Enumerate audio & subtitle streams + find best video stream
    int bestVid = ff.av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    // Ignore attached album cover art (AV_DISPOSITION_ATTACHED_PIC) as video stream!
    if (bestVid >= 0 && (fmt->streams[bestVid]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
        bestVid = -1;
    }
    m_isLiveStream = forceLive || (m_isNetworkUrl && (bestVid < 0 || m_durationSec <= 0.0));
    if (m_isLiveStream) {
        m_startTimeSec = 0.0;
        m_durationSec = 0.0;
    }

    // Optional separate audio stream (e.g. YouTube 1080p video + AAC m4a audio)
    int bestAud = -1;
    if (!auxAudioUrl.empty()) {
        std::string audU8 = WideToUtf8(auxAudioUrl);
        AVFormatContext* afmt = ff.avformat_alloc_context();
        if (afmt) {
            m_openStartTick = GetTickCount64();
            afmt->interrupt_callback.callback = FfmpegInterruptCb;
            afmt->interrupt_callback.opaque = this;
            AVDictionary* aopts = nullptr;
            ff.av_dict_set(&aopts, "reconnect", "1", 0);
            ff.av_dict_set(&aopts, "reconnect_streamed", "1", 0);
            ff.av_dict_set(&aopts, "reconnect_delay_max", "3", 0);
            ff.av_dict_set(&aopts, "rw_timeout", "10000000", 0);
            ff.av_dict_set(&aopts, "timeout", "10000000", 0);
            ff.av_dict_set(&aopts, "user_agent", "Z-Player/1.1", 0);
            if (ff.avformat_open_input(&afmt, audU8.c_str(), nullptr, &aopts) >= 0 && afmt) {
                ff.av_dict_free(&aopts);
                if (ff.avformat_find_stream_info(afmt, nullptr) >= 0) {
                    int ab = ff.av_find_best_stream(afmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
                    if (ab >= 0) {
                        m_audFmtCtx = afmt;
                        bestAud = ab;
                        m_audStartTimeSec = (afmt->start_time != AV_NOPTS_VALUE && !forceLive)
                            ? ((double)afmt->start_time / (double)AV_TIME_BASE)
                            : 0.0;
                    } else {
                        ff.avformat_close_input(&afmt);
                    }
                } else {
                    ff.avformat_close_input(&afmt);
                }
            } else {
                ff.av_dict_free(&aopts);
            }
        }
    } else {
        bestAud = ff.av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    }
    m_isNetworkOpen = false;
    int bestSub = ff.av_find_best_stream(fmt, AVMEDIA_TYPE_SUBTITLE, -1, -1, nullptr, 0);

    {
        std::lock_guard<std::mutex> mlock(m_metaMutex);
        m_audioTracks.clear();
        m_subTracks.clear();
        AVFormatContext* afmt = m_audFmtCtx ? m_audFmtCtx : fmt;
        for (unsigned int i = 0; i < afmt->nb_streams; ++i) {
            AVStream* st = afmt->streams[i];
            if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) continue;
            std::wstring lang = FormatIsoLang(ReadDictValue(ff, st->metadata, "language"));
            std::wstring title = ReadDictValue(ff, st->metadata, "title");
            std::wstring codec = ToUpperW(Utf8ToWide(ff.avcodec_get_name(st->codecpar->codec_id)));
            wchar_t lbl[160];
            if (!title.empty()) swprintf_s(lbl, L"%s (%s)", title.c_str(), codec.c_str());
            else if (!lang.empty()) swprintf_s(lbl, L"Audio %zu · %s (%s)", m_audioTracks.size() + 1, lang.c_str(), codec.c_str());
            else swprintf_s(lbl, L"Audio %zu (%s)", m_audioTracks.size() + 1, codec.c_str());
            if ((int)i == bestAud) m_activeAudioTrackIdx = (int)m_audioTracks.size();
            m_audioTracks.push_back({ (int)i, lbl, lang, codec });
        }
        for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
            AVStream* st = fmt->streams[i];
            if (st->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE || !IsTextSubtitleCodec(st->codecpar->codec_id)) continue;
            std::wstring rawLang = ReadDictValue(ff, st->metadata, "language");
            std::wstring lang = FormatIsoLang(rawLang);
            std::wstring title = ReadDictValue(ff, st->metadata, "title");
            std::wstring codec = ToUpperW(Utf8ToWide(ff.avcodec_get_name(st->codecpar->codec_id)));
            wchar_t lbl[160];
            if (!title.empty()) {
                bool hasLang = !lang.empty() &&
                    (title.find(lang.substr(0, std::min<size_t>(3, lang.size()))) != std::wstring::npos ||
                     (rawLang.size() >= 2 && title.find(rawLang.substr(0, 2)) != std::wstring::npos));
                if (!lang.empty() && !hasLang) swprintf_s(lbl, L"%s · %s (%s)", lang.c_str(), title.c_str(), codec.c_str());
                else swprintf_s(lbl, L"%s (%s)", title.c_str(), codec.c_str());
            }
            else if (!lang.empty()) swprintf_s(lbl, L"Sous-titres %zu · %s (%s)", m_subTracks.size() + 1, lang.c_str(), codec.c_str());
            else swprintf_s(lbl, L"Sous-titres %zu (%s)", m_subTracks.size() + 1, codec.c_str());
            if ((int)i == bestSub) m_activeSubTrackIdx = (int)m_subTracks.size();
            m_subTracks.push_back({ (int)i, lbl, lang, codec });
        }
        if (!displayTitle.empty()) m_streamTitle = displayTitle;

        // Extract embedded album/audio cover art (AV_DISPOSITION_ATTACHED_PIC)
        m_coverArtBytes.clear();
        for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
            AVStream* st = fmt->streams[i];
            if ((st->disposition & AV_DISPOSITION_ATTACHED_PIC) && st->attached_pic.data && st->attached_pic.size > 0 && st->attached_pic.size < 10 * 1024 * 1024) {
                m_coverArtBytes.assign(st->attached_pic.data, st->attached_pic.data + st->attached_pic.size);
                break;
            }
        }
        // Fallback: check local folder for common cover art filenames on audio files
        if (m_coverArtBytes.empty() && !m_isLiveStream && bestVid < 0) {
            size_t slash = path.find_last_of(L"\\/");
            if (slash != std::wstring::npos) {
                std::wstring dir = path.substr(0, slash + 1);
                static const wchar_t* kNames[] = { L"cover.jpg", L"cover.png", L"folder.jpg", L"folder.png", L"front.jpg", L"album.jpg" };
                for (const auto* n : kNames) {
                    std::wstring cand = dir + n;
                    std::ifstream cf(cand, std::ios::binary | std::ios::ate);
                    if (!cf) continue;
                    std::streamsize sz = cf.tellg();
                    if (sz > 64 && sz < 10 * 1024 * 1024) {
                        cf.seekg(0, std::ios::beg);
                        m_coverArtBytes.resize((size_t)sz);
                        if (cf.read(reinterpret_cast<char*>(m_coverArtBytes.data()), sz)) break;
                        m_coverArtBytes.clear();
                    }
                }
            }
        }

        // Native FFmpeg chapters
        m_embeddedChapters.clear();
        for (unsigned int i = 0; i < fmt->nb_chapters; ++i) {
            AVChapter* ch = fmt->chapters[i];
            if (!ch) continue;
            double start = (double)ch->start * ((double)ch->time_base.num / std::max(1.0, (double)ch->time_base.den));
            std::wstring ct = ReadDictValue(ff, ch->metadata, "title");
            if (ct.empty()) {
                wchar_t buf[32]; swprintf_s(buf, L"Chapitre %u", i + 1); ct = buf;
            }
            m_embeddedChapters.push_back({ std::max(0.0, start), ct });
        }
        std::sort(m_embeddedChapters.begin(), m_embeddedChapters.end(),
            [](const ZChapter& a, const ZChapter& b) { return a.startSec < b.startSec; });
    }

    // Open video decoder if present
    if (bestVid >= 0) {
        AVStream* vst = fmt->streams[bestVid];
        const AVCodec* vdec = ff.avcodec_find_decoder(vst->codecpar->codec_id);
        if (vdec) {
            AVCodecContext* vctx = ff.avcodec_alloc_context3(vdec);
            if (vctx && ff.avcodec_parameters_to_context(vctx, vst->codecpar) >= 0) {
                vctx->thread_count = 0; // auto multi-thread decode
                if (ff.avcodec_open2(vctx, vdec, nullptr) >= 0) {
                    m_vidDec = vctx;
                    m_ffVidStream = bestVid;
                    m_hasVideo = true;
                    m_hwDecode = false; // fast multi-threaded FFmpeg decode -> NV12 (guaranteed 8/10-bit HEVC/AV1/VP9 compatibility!)
                    m_codedW = vctx->width;
                    m_codedH = vctx->height;
                    m_visW = vctx->width & ~1;
                    m_visH = vctx->height & ~1;
                    AVRational fr = vst->avg_frame_rate.num > 0 ? vst->avg_frame_rate : vst->r_frame_rate;
                    if (fr.num > 0 && fr.den > 0) {
                        double f = (double)fr.num / (double)fr.den;
                        if (f >= 5.0 && f <= 240.0) m_srcFps = f;
                    }
                    std::lock_guard<std::mutex> mlock(m_metaMutex);
                    m_videoCodecName = ToUpperW(Utf8ToWide(ff.avcodec_get_name(vst->codecpar->codec_id)));
                } else {
                    ff.avcodec_free_context(&vctx);
                }
            }
        }
    }

    // Open audio decoder + WASAPI if present
    if (bestAud >= 0 && InitWasapi()) {
        std::lock_guard<std::mutex> flock(m_ffMutex);
        if (ReopenFfmpegAudioStreamLocked(bestAud)) {
            m_hasAudio = true;
        } else {
            ShutdownWasapi();
            m_audioEof.store(true);
        }
    } else {
        m_audioEof.store(true);
    }

    if (!m_hasVideo && !m_hasAudio) {
        CloseFfmpeg();
        outError = L"Aucun flux audio ou vidéo compatible trouvé.";
        return false;
    }
    if (!m_hasVideo) {
        m_videoEof.store(true);
    }

    // Open best text subtitle stream automatically if present
    if (bestSub >= 0 && IsTextSubtitleCodec(fmt->streams[bestSub]->codecpar->codec_id)) {
        std::lock_guard<std::mutex> flock(m_ffMutex);
        ReopenFfmpegSubStreamLocked(bestSub);
    }

    UpdateFfmpegMetadataLocked();
    m_lastMetaPollSec = 0.0;

    {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        m_clockRunning = true;
        ResetClockLocked(0.0);
    }

    m_isOpen.store(true);
    m_playing.store(true);

    m_readerThread = std::thread(&MediaEngine::FfmpegReaderLoop, this);
    if (m_hasAudio && m_wasapiReady) {
        m_audioThread = std::thread(&MediaEngine::AudioLoop, this);
    }
    return true;
}

bool MediaEngine::OpenWithMf(const std::wstring& path, ID3D11Device* d3dDevice, std::wstring& outError) {
    m_useFfmpeg = false;
    auto tryCreateReader = [&](bool useHw) -> HRESULT {
        m_reader.Reset();
        m_dxgiMgr.Reset();
        ComPtr<IMFAttributes> attrs;
        HRESULT hr = MFCreateAttributes(&attrs, 4);
        if (FAILED(hr)) return hr;
        attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        if (useHw && d3dDevice) {
            hr = MFCreateDXGIDeviceManager(&m_resetToken, &m_dxgiMgr);
            if (SUCCEEDED(hr)) {
                hr = m_dxgiMgr->ResetDevice(d3dDevice, m_resetToken);
                if (SUCCEEDED(hr)) {
                    attrs->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, m_dxgiMgr.Get());
                    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
                }
            }
        }
        hr = MFCreateSourceReaderFromURL(path.c_str(), attrs.Get(), &m_reader);
        return hr;
    };

    HRESULT hr = tryCreateReader(d3dDevice != nullptr);
    bool triedHw = (d3dDevice != nullptr);
    if (FAILED(hr) && triedHw) {
        hr = tryCreateReader(false);
        triedHw = false;
    }
    if (FAILED(hr) || !m_reader) {
        outError = L"Impossible d'ouvrir ce format vidéo (codec ou fichier non pris en charge).";
        return false;
    }

    ComPtr<IMFMediaType> vidReq;
    MFCreateMediaType(&vidReq);
    vidReq->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    vidReq->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    hr = m_reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, vidReq.Get());
    if (FAILED(hr) && triedHw) {
        hr = tryCreateReader(false);
        triedHw = false;
        if (SUCCEEDED(hr)) {
            hr = m_reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, vidReq.Get());
        }
    }

    if (SUCCEEDED(hr)) {
        m_hasVideo = true;
        m_hwDecode = triedHw;
        ComPtr<IMFMediaType> vidCur;
        if (SUCCEEDED(m_reader->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &vidCur))) {
            UINT32 w = 0, h = 0;
            if (SUCCEEDED(MFGetAttributeSize(vidCur.Get(), MF_MT_FRAME_SIZE, &w, &h))) {
                m_codedW = (int)w; m_codedH = (int)h;
                m_visW = (int)w; m_visH = (int)h;
            }
            MFVideoArea area = {};
            if (SUCCEEDED(vidCur->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*)&area, sizeof(area), nullptr))) {
                if (area.Area.cx > 0 && area.Area.cy > 0) {
                    m_cropX = (int)area.OffsetX.value; m_cropY = (int)area.OffsetY.value;
                    m_visW = (int)area.Area.cx; m_visH = (int)area.Area.cy;
                }
            }
            m_visW &= ~1; m_visH &= ~1;
            UINT32 num = 0, den = 0;
            if (SUCCEEDED(MFGetAttributeRatio(vidCur.Get(), MF_MT_FRAME_RATE, &num, &den)) && den > 0 && num > 0) {
                double f = (double)num / (double)den;
                if (f >= 5.0 && f <= 240.0) m_srcFps = f;
            }
            UINT32 st = 0;
            m_stride = SUCCEEDED(vidCur->GetUINT32(MF_MT_DEFAULT_STRIDE, &st)) ? std::abs((int)(INT32)st) : m_codedW;
        }
        std::lock_guard<std::mutex> mlock(m_metaMutex);
        m_videoCodecName = L"MF";
    } else {
        m_videoEof.store(true);
    }

    PROPVARIANT var; PropVariantInit(&var);
    if (SUCCEEDED(m_reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var))) {
        if (var.vt == VT_UI8) m_durationSec = (double)var.uhVal.QuadPart / 10000000.0;
        else if (var.vt == VT_I8) m_durationSec = (double)var.hVal.QuadPart / 10000000.0;
    }
    PropVariantClear(&var);

    if (InitWasapi()) {
        ComPtr<IMFMediaType> audReq;
        MFCreateMediaType(&audReq);
        audReq->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        audReq->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        audReq->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, m_audRate);
        audReq->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, m_audChannels);
        audReq->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 32);
        audReq->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, m_audChannels * 4);
        audReq->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, m_audRate * m_audChannels * 4);
        if (SUCCEEDED(m_reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, audReq.Get()))) {
            m_hasAudio = true;
            m_reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
        } else {
            m_reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, FALSE);
            m_audioEof.store(true);
            ShutdownWasapi();
        }
    } else {
        m_audioEof.store(true);
    }

    if (!m_hasVideo && !m_hasAudio) {
        outError = L"Aucun flux compatible trouvé dans ce fichier.";
        m_reader.Reset();
        return false;
    }
    if (m_hasVideo) m_reader->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE);

    {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        m_clockRunning = true;
        ResetClockLocked(0.0);
    }

    m_isOpen.store(true);
    m_playing.store(true);
    m_readerThread = std::thread(&MediaEngine::MfReaderLoop, this);
    if (m_hasAudio && m_wasapiReady) {
        m_audioThread = std::thread(&MediaEngine::AudioLoop, this);
    }
    return true;
}

void MediaEngine::Close() {
    m_stopReq.store(true);
    m_playing.store(false);
    m_vidCv.notify_all();

    if (m_readerThread.joinable()) m_readerThread.join();
    if (m_audioThread.joinable()) m_audioThread.join();

    ShutdownWasapi();
    ClearQueues();
    CloseFfmpeg();

    {
        std::lock_guard<std::mutex> lock(m_readerMutex);
        m_reader.Reset();
        m_dxgiMgr.Reset();
    }
    {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        m_clockRunning = false;
        m_clockAnchorSec = 0.0;
    }
    m_isOpen.store(false);
    m_hasVideo = false;
    m_hasAudio = false;
    m_hwDecode = false;
    m_useFfmpeg = false;
    m_isLiveStream = false;
    m_isNetworkUrl = false;
    m_isNetworkOpen = false;
}

void MediaEngine::Play() {
    if (!m_isOpen.load() || m_playing.load()) return;
    {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        double cur = m_clockAnchorSec;
        m_clockRunning = true;
        ResetClockLocked(cur);
    }
    m_playing.store(true);
    m_vidCv.notify_all();
}

void MediaEngine::Pause() {
    if (!m_isOpen.load() || !m_playing.load()) return;
    {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        m_clockAnchorSec = ComputeMasterClockLocked();
        m_clockRunning = false;
    }
    m_playing.store(false);
}

void MediaEngine::Seek(double sec) {
    if (!m_isOpen.load() || m_isLiveStream) return;
    sec = std::clamp(sec, 0.0, m_durationSec > 0.0 ? m_durationSec : sec);
    uint64_t newSerial = 0;
    {
        std::lock_guard<std::mutex> lock(m_seekMutex);
        newSerial = m_seekSerial.fetch_add(1, std::memory_order_acq_rel) + 1;
        m_seekInProgress.store(true, std::memory_order_release);
        m_seekTargetSec = sec;
        m_seekPending = true;
        m_seekPendingSerial = newSerial;
    }
    ClearQueues();
    {
        std::lock_guard<std::mutex> lock(m_audMutex);
        m_audPcm.clear();
        m_audPcmSerial = newSerial;
    }
    m_audFlushStretchReq.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(m_clockMutex);
        if (m_seekSerial.load(std::memory_order_acquire) == newSerial) {
            m_audClockValid = false;
            m_audClockBasePts = sec;
            m_audClockFramesSinceBase = 0;
            ResetClockLocked(sec);
        }
    }
    if (m_seekSerial.load(std::memory_order_acquire) == newSerial) {
        m_audClockSecAtomic.store(sec, std::memory_order_relaxed);
    }
    m_videoEof.store(!m_hasVideo);
    m_audioEof.store(!m_hasAudio);
    m_vidCv.notify_all();
}

void MediaEngine::SetVolume(float vol01) { m_volume.store(std::clamp(vol01, 0.0f, 1.0f)); }
void MediaEngine::SetMuted(bool muted) { m_muted.store(muted); }

void MediaEngine::SetSpeed(float speed) {
    speed = std::clamp(speed, 0.25f, 4.0f);
    std::lock_guard<std::mutex> lock(m_clockMutex);
    double cur = ComputeMasterClockLocked();
    m_speed.store(speed);
    ResetClockLocked(cur);
}

void MediaEngine::SetEqualizer(bool enabled, const float bandsDb[10]) {
    {
        std::lock_guard<std::mutex> lock(m_eqMutex);
        if (bandsDb) {
            for (int i = 0; i < 10; ++i) {
                m_eqGainsDb[i] = std::clamp(bandsDb[i], -12.0f, 12.0f);
            }
        }
    }
    m_eqEnabled.store(enabled, std::memory_order_release);
    m_eqVersion.fetch_add(1, std::memory_order_release);
}

bool MediaEngine::PopNextVideoFrame(DecodedVideoFrame& outFrame) {
    uint64_t curSerial = m_seekSerial.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(m_vidMutex);
    while (!m_vidQueue.empty() && m_vidQueue.front().seekSerial != curSerial) {
        m_vidQueue.pop_front();
    }
    if (m_vidQueue.empty()) return false;
    outFrame = std::move(m_vidQueue.front());
    m_vidQueue.pop_front();
    m_vidCv.notify_one();
    return true;
}

bool MediaEngine::PeekNextVideoFramePts(double& outPts) {
    uint64_t curSerial = m_seekSerial.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lock(m_vidMutex);
    while (!m_vidQueue.empty() && m_vidQueue.front().seekSerial != curSerial) {
        m_vidQueue.pop_front();
    }
    if (m_vidQueue.empty()) return false;
    outPts = m_vidQueue.front().ptsSec;
    return true;
}

size_t MediaEngine::GetQueuedVideoCount() {
    std::lock_guard<std::mutex> lock(m_vidMutex);
    return m_vidQueue.size();
}

void MediaEngine::FfmpegReaderLoop() {
    auto& ff = CodecRuntime::Instance();
    AVPacket* pkt = ff.av_packet_alloc();
    AVFrame* frame = ff.av_frame_alloc();
    std::vector<float> swrOut;
    bool eofReached = false;
    bool vidReadyForSeek = true;
    bool audReadyForSeek = true;
    double vidPrerollTarget = -1.0;
    int vidPrerollDiscarded = 0;
    double audPrerollTarget = -1.0;
    int audPrerollDiscarded = 0;
    double audAnchorPts = 0.0;
    bool needAudBaseAnchor = m_hasAudio;
    uint64_t activeSerial = m_seekSerial.load(std::memory_order_acquire);

    auto pushVideoFrame = [&](AVFrame* vf, AVStream* vst, uint64_t serial) {
        if (!vf || vf->width <= 0 || vf->height <= 0) return;
        if (m_seekSerial.load(std::memory_order_acquire) != serial) return;
        int w = vf->width & ~1;
        int h = vf->height & ~1;
        if (w <= 0 || h <= 0) return;

        DecodedVideoFrame out;
        int64_t bestTs = (vf->best_effort_timestamp != AV_NOPTS_VALUE) ? vf->best_effort_timestamp : vf->pts;
        out.ptsSec = std::max(0.0, GetStreamTimeSec(vst, bestTs) - m_startTimeSec);
        out.durSec = (m_srcFps > 1.0) ? (1.0 / m_srcFps) : (1.0 / 24.0);
        out.seekSerial = serial;
        out.cropX = 0; out.cropY = 0;
        out.visW = w; out.visH = h;
        out.pitch = w; out.planeH = h;
        out.cpuNv12.resize((size_t)w * h * 3 / 2);

        if (vf->format == AV_PIX_FMT_NV12) {
            uint8_t* dstY = out.cpuNv12.data();
            uint8_t* dstUV = dstY + (size_t)w * h;
            for (int y = 0; y < h; ++y) std::memcpy(dstY + y * w, vf->data[0] + y * vf->linesize[0], (size_t)w);
            for (int y = 0; y < h / 2; ++y) std::memcpy(dstUV + y * w, vf->data[1] + y * vf->linesize[1], (size_t)w);
        } else {
            m_swsCtx = ff.sws_getCachedContext(
                m_swsCtx, vf->width, vf->height, (enum AVPixelFormat)vf->format,
                w, h, AV_PIX_FMT_NV12, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!m_swsCtx) return;
            uint8_t* dstData[4] = { out.cpuNv12.data(), out.cpuNv12.data() + (size_t)w * h, nullptr, nullptr };
            int dstLines[4] = { w, w, 0, 0 };
            ff.sws_scale(m_swsCtx, vf->data, vf->linesize, 0, vf->height, dstData, dstLines);
        }

        std::lock_guard<std::mutex> lock(m_vidMutex);
        if (m_seekSerial.load(std::memory_order_acquire) != serial) return;
        m_vidQueue.push_back(std::move(out));
        m_vidCv.notify_all();
    };

    auto pushAudioFrame = [&](AVFrame* af, uint64_t serial) -> bool {
        if (!af || !m_swrCtx || af->nb_samples <= 0) return false;
        if (m_seekSerial.load(std::memory_order_acquire) != serial) return false;
        int outCap = af->nb_samples + 256;
        if (m_audRate > 0 && af->sample_rate > 0) {
            outCap = (int)((int64_t)af->nb_samples * m_audRate / af->sample_rate) + 256;
        }
        swrOut.resize((size_t)outCap * m_audChannels);
        uint8_t* outPtrs[1] = { reinterpret_cast<uint8_t*>(swrOut.data()) };
        int conv = ff.swr_convert(m_swrCtx, outPtrs, outCap, const_cast<const uint8_t**>(af->data), af->nb_samples);
        if (conv > 0) {
            size_t cnt = (size_t)conv * m_audChannels;
            std::lock_guard<std::mutex> lock(m_audMutex);
            if (m_seekSerial.load(std::memory_order_acquire) != serial) return false;
            if (m_audPcmSerial != serial) {
                m_audPcm.clear();
                m_audPcmSerial = serial;
            }
            for (size_t i = 0; i < cnt; ++i) m_audPcm.push_back(swrOut[i]);
            return true;
        }
        return false;
    };

    while (!m_stopReq.load()) {
        // Handle pending track switches
        int reqAud = -2, reqSub = -2;
        {
            std::lock_guard<std::mutex> mlock(m_metaMutex);
            reqAud = m_pendingAudTrack; m_pendingAudTrack = -2;
            reqSub = m_pendingSubTrack; m_pendingSubTrack = -2;
        }
        if (reqAud >= 0) {
            std::lock_guard<std::mutex> flock(m_ffMutex);
            ReopenFfmpegAudioStreamLocked(reqAud);
            std::lock_guard<std::mutex> alock(m_audMutex);
            m_audPcm.clear();
        }
        if (reqSub != -2) {
            std::lock_guard<std::mutex> flock(m_ffMutex);
            ReopenFfmpegSubStreamLocked(reqSub);
        }

        // Handle pending seek
        bool doSeek = false;
        double targetSec = 0.0;
        uint64_t reqSerial = 0;
        {
            std::lock_guard<std::mutex> lock(m_seekMutex);
            if (m_seekPending) {
                doSeek = true;
                targetSec = m_seekTargetSec;
                reqSerial = m_seekPendingSerial;
                m_seekPending = false;
            }
        }
        if (doSeek) {
            activeSerial = reqSerial;
            std::lock_guard<std::mutex> flock(m_ffMutex);
            if (m_fmtCtx) {
                int64_t baseStart = (m_fmtCtx->start_time != AV_NOPTS_VALUE) ? m_fmtCtx->start_time : 0;
                int64_t ts = baseStart + (int64_t)(targetSec * (double)AV_TIME_BASE);
                ff.av_seek_frame(m_fmtCtx, -1, ts, AVSEEK_FLAG_BACKWARD);
                if (m_vidDec) ff.avcodec_flush_buffers(m_vidDec);
                if (!m_audFmtCtx && m_audDec) ff.avcodec_flush_buffers(m_audDec);
                if (m_subDec) ff.avcodec_flush_buffers(m_subDec);
            }
            if (m_audFmtCtx) {
                int64_t aBase = (m_audFmtCtx->start_time != AV_NOPTS_VALUE) ? m_audFmtCtx->start_time : 0;
                int64_t ats = aBase + (int64_t)(targetSec * (double)AV_TIME_BASE);
                ff.av_seek_frame(m_audFmtCtx, -1, ats, AVSEEK_FLAG_BACKWARD);
                if (m_audDec) ff.avcodec_flush_buffers(m_audDec);
            }
            if (m_swrCtx) {
                uint8_t drainBuf[2048 * 4];
                uint8_t* outPtr[1] = { drainBuf };
                int drainCap = 2048 / std::max<int>(1, (int)m_audChannels);
                for (int d = 0; d < 16; ++d) {
                    int drained = ff.swr_convert(m_swrCtx, outPtr, drainCap, nullptr, 0);
                    if (drained <= 0) break;
                }
            }
            if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) {
                continue;
            }
            ClearQueues();
            {
                std::lock_guard<std::mutex> alock(m_audMutex);
                if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                    m_audPcm.clear();
                    m_audPcmSerial = activeSerial;
                }
            }
            eofReached = false;
            vidReadyForSeek = !m_hasVideo;
            audReadyForSeek = !m_hasAudio;
            vidPrerollTarget = m_hasVideo ? targetSec : -1.0;
            audPrerollTarget = m_hasAudio ? targetSec : -1.0;
            vidPrerollDiscarded = 0;
            audPrerollDiscarded = 0;
            audAnchorPts = targetSec;
            needAudBaseAnchor = m_hasAudio;
            m_videoEof.store(!m_hasVideo);
            m_audioEof.store(!m_hasAudio);
            if (m_hasAudio) {
                m_audFlushStretchReq.store(true, std::memory_order_release);
            }
        }
        if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) {
            continue;
        }

        // Poll ICY live metadata every ~1.2s
        if (m_isLiveStream) {
            double curT = GetPlaybackTimeSec();
            if (curT - m_lastMetaPollSec >= 1.2) {
                m_lastMetaPollSec = curT;
                std::lock_guard<std::mutex> flock(m_ffMutex);
                UpdateFfmpegMetadataLocked();
            }
        }

        // Throttle when queues are full
        bool vidFull = true, audFull = true, audLow = false;
        {
            std::lock_guard<std::mutex> lock(m_vidMutex);
            vidFull = !m_hasVideo || (m_vidQueue.size() >= kMaxVideoQueue);
        }
        {
            std::lock_guard<std::mutex> lock(m_audMutex);
            size_t cap = (size_t)m_audRate * m_audChannels * (m_isLiveStream ? 12 : 6) / 10;
            audFull = !m_hasAudio || (m_audPcm.size() >= cap);
            audLow = m_hasAudio && (m_audPcm.size() < (size_t)m_audRate * m_audChannels / 4);
        }
        if ((vidFull && audFull) || eofReached) {
            std::unique_lock<std::mutex> ul(m_vidMutex);
            m_vidCv.wait_for(ul, std::chrono::milliseconds(8));
            continue;
        }

        int rd = 0;
        bool fromAudCtx = false;
        {
            std::lock_guard<std::mutex> flock(m_ffMutex);
            if (!m_fmtCtx) break;
            if (m_audFmtCtx) {
                bool vEof = m_videoEof.load();
                bool aEof = m_audioEof.load();
                if (!aEof && !audFull && (vEof || vidFull || audLow || !audReadyForSeek)) {
                    fromAudCtx = true;
                    rd = ff.av_read_frame(m_audFmtCtx, pkt);
                } else if (!vEof && !vidFull) {
                    fromAudCtx = false;
                    rd = ff.av_read_frame(m_fmtCtx, pkt);
                } else if (!aEof && !audFull) {
                    fromAudCtx = true;
                    rd = ff.av_read_frame(m_audFmtCtx, pkt);
                } else {
                    rd = AVERROR_EOF;
                }
            } else {
                rd = ff.av_read_frame(m_fmtCtx, pkt);
            }
        }
        if (rd < 0) {
            if (m_isLiveStream) {
                Sleep(40);
                continue;
            }
            if (m_audFmtCtx) {
                if (fromAudCtx) {
                    m_audioEof.store(true);
                    audReadyForSeek = true;
                } else {
                    m_videoEof.store(true);
                    vidReadyForSeek = true;
                }
                if (m_videoEof.load() && m_audioEof.load()) {
                    eofReached = true;
                    if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                        m_seekInProgress.store(false, std::memory_order_release);
                    }
                }
                continue;
            }
            if (!vidReadyForSeek) {
                std::lock_guard<std::mutex> flock(m_ffMutex);
                if (m_fmtCtx && m_ffVidStream >= 0 && m_vidDec && m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                    AVStream* vst = m_fmtCtx->streams[m_ffVidStream];
                    if (ff.avcodec_send_packet(m_vidDec, nullptr) >= 0) {
                        bool pushedLast = false;
                        while (ff.avcodec_receive_frame(m_vidDec, frame) >= 0) {
                            if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) {
                                ff.av_frame_unref(frame);
                                break;
                            }
                            if (!pushedLast) {
                                int64_t bestTs = (frame->best_effort_timestamp != AV_NOPTS_VALUE) ? frame->best_effort_timestamp : frame->pts;
                                double vPts = std::max(0.0, GetStreamTimeSec(vst, bestTs) - m_startTimeSec);
                                pushVideoFrame(frame, vst, activeSerial);
                                std::lock_guard<std::mutex> cl(m_clockMutex);
                                if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                                    ResetClockLocked(m_hasAudio ? audAnchorPts : vPts);
                                }
                                pushedLast = true;
                            }
                            ff.av_frame_unref(frame);
                        }
                    }
                }
            }
            vidReadyForSeek = true;
            audReadyForSeek = true;
            eofReached = true;
            m_videoEof.store(true);
            m_audioEof.store(true);
            if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                m_seekInProgress.store(false, std::memory_order_release);
            }
            continue;
        }

        if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) {
            ff.av_packet_unref(pkt);
            continue;
        }

        {
            std::lock_guard<std::mutex> flock(m_ffMutex);
            AVFormatContext* curAudCtx = m_audFmtCtx ? m_audFmtCtx : m_fmtCtx;
            double curAudStart = m_audFmtCtx ? m_audStartTimeSec : m_startTimeSec;
            if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) {
                // Newer seek arrived; discard this packet immediately.
            } else if (!fromAudCtx && m_fmtCtx && pkt->stream_index == m_ffVidStream && m_vidDec) {
                if (ff.avcodec_send_packet(m_vidDec, pkt) >= 0) {
                    AVStream* vst = m_fmtCtx->streams[m_ffVidStream];
                    while (ff.avcodec_receive_frame(m_vidDec, frame) >= 0) {
                        if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) {
                            ff.av_frame_unref(frame);
                            break;
                        }
                        int64_t bestTs = (frame->best_effort_timestamp != AV_NOPTS_VALUE) ? frame->best_effort_timestamp : frame->pts;
                        double vPts = std::max(0.0, GetStreamTimeSec(vst, bestTs) - m_startTimeSec);
                        if (!vidReadyForSeek) {
                            if (vPts < vidPrerollTarget - 0.04 && vidPrerollDiscarded < 600) {
                                ++vidPrerollDiscarded;
                                ff.av_frame_unref(frame);
                                continue;
                            }
                            vidReadyForSeek = true;
                            if (!audReadyForSeek && m_hasAudio) {
                                audPrerollTarget = vPts;
                            }
                            pushVideoFrame(frame, vst, activeSerial);
                            if (audReadyForSeek) {
                                std::lock_guard<std::mutex> cl(m_clockMutex);
                                if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                                    ResetClockLocked(m_hasAudio ? audAnchorPts : vPts);
                                    m_seekInProgress.store(false, std::memory_order_release);
                                }
                            }
                        } else {
                            pushVideoFrame(frame, vst, activeSerial);
                        }
                        ff.av_frame_unref(frame);
                    }
                }
            } else if (((!m_audFmtCtx && !fromAudCtx) || (m_audFmtCtx && fromAudCtx)) &&
                       curAudCtx && pkt->stream_index == m_ffAudStream && m_audDec) {
                AVStream* ast = curAudCtx->streams[m_ffAudStream];
                bool skipAudPkt = false;
                if (!audReadyForSeek && pkt->pts != AV_NOPTS_VALUE) {
                    double pktPts = std::max(0.0, GetStreamTimeSec(ast, pkt->pts) - curAudStart);
                    if (pktPts < audPrerollTarget - 0.30) {
                        skipAudPkt = true;
                    }
                }
                if (!skipAudPkt && ff.avcodec_send_packet(m_audDec, pkt) >= 0) {
                    while (ff.avcodec_receive_frame(m_audDec, frame) >= 0) {
                        if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) {
                            ff.av_frame_unref(frame);
                            break;
                        }
                        int64_t fts = (frame->best_effort_timestamp != AV_NOPTS_VALUE) ? frame->best_effort_timestamp : frame->pts;
                        double frameStart = std::max(0.0, GetStreamTimeSec(ast, fts) - curAudStart);
                        double frameEnd = frameStart + (double)frame->nb_samples / std::max(8000.0, (double)frame->sample_rate);
                        if (!audReadyForSeek) {
                            if (frameEnd < audPrerollTarget - 0.02 && audPrerollDiscarded < 2000) {
                                ++audPrerollDiscarded;
                                ff.av_frame_unref(frame);
                                continue;
                            }
                            bool pushed = pushAudioFrame(frame, activeSerial);
                            if (pushed) {
                                audReadyForSeek = true;
                                audAnchorPts = frameStart;
                                if (needAudBaseAnchor && !m_isLiveStream) {
                                    std::lock_guard<std::mutex> cl(m_clockMutex);
                                    if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                                        m_audClockBasePts = frameStart;
                                        m_audClockFramesSinceBase = 0;
                                        m_audClockValid = true;
                                        m_audClockSecAtomic.store(frameStart, std::memory_order_relaxed);
                                        needAudBaseAnchor = false;
                                        if (vidReadyForSeek) {
                                            ResetClockLocked(frameStart);
                                            m_seekInProgress.store(false, std::memory_order_release);
                                        }
                                    }
                                }
                            }
                        } else {
                            bool pushed = pushAudioFrame(frame, activeSerial);
                            if (pushed && needAudBaseAnchor && !m_isLiveStream) {
                                std::lock_guard<std::mutex> cl(m_clockMutex);
                                if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                                    m_audClockBasePts = frameStart;
                                    m_audClockFramesSinceBase = 0;
                                    m_audClockValid = true;
                                    ResetClockLocked(frameStart);
                                    m_audClockSecAtomic.store(frameStart, std::memory_order_relaxed);
                                    needAudBaseAnchor = false;
                                }
                            }
                        }
                        ff.av_frame_unref(frame);
                    }
                }
            } else if (!fromAudCtx && m_fmtCtx && pkt->stream_index == m_ffSubStream && m_subDec) {
                AVSubtitle sub = {};
                int gotSub = 0;
                if (ff.avcodec_decode_subtitle2(m_subDec, &sub, &gotSub, pkt) >= 0 && gotSub) {
                    AVStream* sst = m_fmtCtx->streams[m_ffSubStream];
                    double basePts = std::max(0.0, GetStreamTimeSec(sst, pkt->pts != AV_NOPTS_VALUE ? pkt->pts : pkt->dts) - m_startTimeSec);
                    double startS = basePts + (double)sub.start_display_time / 1000.0;
                    double endS = 0.0;
                    if (sub.end_display_time != UINT32_MAX && sub.end_display_time > sub.start_display_time &&
                        (sub.end_display_time - sub.start_display_time) <= 60000) {
                        endS = basePts + (double)sub.end_display_time / 1000.0;
                    } else {
                        endS = startS + (pkt->duration > 0 ? GetStreamTimeSec(sst, pkt->duration) : 3.0);
                    }
                    for (unsigned int i = 0; i < sub.num_rects; ++i) {
                        AVSubtitleRect* r = sub.rects[i];
                        if (!r) continue;
                        std::wstring txt;
                        if (r->type == SUBTITLE_ASS && r->ass) txt = ExtractAssDialogueText(r->ass);
                        else if (r->type == SUBTITLE_TEXT && r->text) txt = SubtitleEngine::StripSubtitleTags(Utf8ToWide(r->text));
                        if (!txt.empty()) {
                            std::lock_guard<std::mutex> cbl(m_subCbMutex);
                            if (m_subCallback) m_subCallback(startS, endS, txt);
                        }
                    }
                    ff.avsubtitle_free(&sub);
                }
            }
        }
        ff.av_packet_unref(pkt);
    }

    if (frame) ff.av_frame_free(&frame);
    if (pkt) ff.av_packet_free(&pkt);
}

void MediaEngine::MfReaderLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    uint64_t activeSerial = m_seekSerial.load(std::memory_order_acquire);

    while (!m_stopReq.load()) {
        bool doSeek = false;
        double targetSec = 0.0;
        uint64_t reqSerial = 0;
        {
            std::lock_guard<std::mutex> lock(m_seekMutex);
            if (m_seekPending) {
                doSeek = true;
                targetSec = m_seekTargetSec;
                reqSerial = m_seekPendingSerial;
                m_seekPending = false;
            }
        }
        if (doSeek) {
            activeSerial = reqSerial;
            std::lock_guard<std::mutex> rlock(m_readerMutex);
            if (m_reader) {
                PROPVARIANT pos; PropVariantInit(&pos); pos.vt = VT_I8;
                pos.hVal.QuadPart = (LONGLONG)(targetSec * 10000000.0);
                m_reader->SetCurrentPosition(GUID_NULL, pos);
                PropVariantClear(&pos);
            }
            if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) continue;
            ClearQueues();
            {
                std::lock_guard<std::mutex> alock(m_audMutex);
                if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                    m_audPcm.clear();
                    m_audPcmSerial = activeSerial;
                }
            }
            m_videoEof.store(!m_hasVideo);
            m_audioEof.store(!m_hasAudio);
            if (m_hasAudio) m_audFlushStretchReq.store(true, std::memory_order_release);
            m_seekInProgress.store(false, std::memory_order_release);
        }
        if (m_seekSerial.load(std::memory_order_acquire) != activeSerial) continue;

        bool needVid = false, needAud = false;
        { std::lock_guard<std::mutex> lock(m_vidMutex); needVid = m_hasVideo && !m_videoEof.load() && (m_vidQueue.size() < kMaxVideoQueue); }
        { std::lock_guard<std::mutex> lock(m_audMutex); needAud = m_hasAudio && !m_audioEof.load() && (m_audPcm.size() < m_maxAudSamples / 2); }
        if (!needVid && !needAud) {
            std::unique_lock<std::mutex> ul(m_vidMutex);
            m_vidCv.wait_for(ul, std::chrono::milliseconds(8));
            continue;
        }

        DWORD streamIdx = needVid ? (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM : (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
        if (needAud) {
            std::lock_guard<std::mutex> lock(m_audMutex);
            if (m_audPcm.size() < (size_t)m_audRate * m_audChannels / 5) streamIdx = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
        }

        DWORD actualIdx = 0, flags = 0; LONGLONG ts = 0;
        ComPtr<IMFSample> sample; HRESULT hr = E_FAIL;
        {
            std::lock_guard<std::mutex> rlock(m_readerMutex);
            if (!m_reader) break;
            hr = m_reader->ReadSample(streamIdx, 0, &actualIdx, &flags, &ts, &sample);
        }
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
            if (streamIdx == (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM) m_videoEof.store(true);
            else m_audioEof.store(true);
            continue;
        }
        if (!sample) continue;

        if (streamIdx == (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM) {
            DecodedVideoFrame vf;
            vf.ptsSec = (double)ts / 10000000.0;
            vf.seekSerial = activeSerial;
            LONGLONG dur = 0;
            vf.durSec = (SUCCEEDED(sample->GetSampleDuration(&dur)) && dur > 0) ? (double)dur / 10000000.0 : (1.0 / std::max(1.0, m_srcFps));
            vf.cropX = m_cropX; vf.cropY = m_cropY; vf.visW = m_visW; vf.visH = m_visH;

            ComPtr<IMFMediaBuffer> buf;
            if (SUCCEEDED(sample->GetBufferByIndex(0, &buf)) && buf) {
                ComPtr<IMFDXGIBuffer> dxgiBuf;
                if (SUCCEEDED(buf.As(&dxgiBuf)) && dxgiBuf) {
                    ComPtr<ID3D11Texture2D> tex; UINT sub = 0;
                    if (SUCCEEDED(dxgiBuf->GetResource(IID_PPV_ARGS(&tex))) && SUCCEEDED(dxgiBuf->GetSubresourceIndex(&sub))) {
                        vf.dxgiTex = tex; vf.subIdx = sub; vf.sampleKeepAlive = sample;
                    }
                }
                if (!vf.dxgiTex) {
                    ComPtr<IMF2DBuffer> buf2d;
                    if (SUCCEEDED(buf.As(&buf2d)) && buf2d) {
                        BYTE* scan0 = nullptr; LONG pitch = 0;
                        if (SUCCEEDED(buf2d->Lock2D(&scan0, &pitch)) && scan0) {
                            int ap = std::abs((int)pitch);
                            size_t sz = (size_t)ap * m_codedH * 3 / 2;
                            vf.cpuNv12.resize(sz);
                            if (pitch >= 0) std::memcpy(vf.cpuNv12.data(), scan0, sz);
                            vf.pitch = ap; vf.planeH = m_codedH;
                            buf2d->Unlock2D();
                        }
                    } else {
                        BYTE* data = nullptr; DWORD maxL = 0, curL = 0;
                        if (SUCCEEDED(buf->Lock(&data, &maxL, &curL)) && data && curL > 0) {
                            vf.pitch = (m_stride > 0) ? m_stride : m_codedW;
                            vf.planeH = m_codedH;
                            vf.cpuNv12.assign(data, data + curL);
                            buf->Unlock();
                        }
                    }
                }
            }
            if (vf.dxgiTex || !vf.cpuNv12.empty()) {
                std::lock_guard<std::mutex> lock(m_vidMutex);
                if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                    m_vidQueue.push_back(std::move(vf));
                    m_vidCv.notify_all();
                }
            }
        } else {
            ComPtr<IMFMediaBuffer> buf;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                BYTE* data = nullptr; DWORD maxL = 0, curL = 0;
                if (SUCCEEDED(buf->Lock(&data, &maxL, &curL)) && data && curL >= sizeof(float)) {
                    size_t count = curL / sizeof(float);
                    const float* fptr = reinterpret_cast<const float*>(data);
                    std::lock_guard<std::mutex> lock(m_audMutex);
                    if (m_seekSerial.load(std::memory_order_acquire) == activeSerial) {
                        if (m_audPcmSerial != activeSerial) {
                            m_audPcm.clear();
                            m_audPcmSerial = activeSerial;
                        }
                        for (size_t i = 0; i < count; ++i) m_audPcm.push_back(fptr[i]);
                    }
                    buf->Unlock();
                }
            }
        }
    }
    CoUninitialize();
}

namespace {
    // In-place radix-2 Cooley-Tukey FFT for N = 1024 real audio spectrum analysis.
    void RunFft1024(float re[1024], float im[1024]) {
        constexpr int N = 1024;
        constexpr double kPi = 3.14159265358979323846;
        // Bit-reversal permutation
        for (int i = 1, j = 0; i < N; ++i) {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        // Butterfly stages
        for (int len = 2; len <= N; len <<= 1) {
            double ang = -2.0 * kPi / (double)len;
            float wLenR = (float)std::cos(ang);
            float wLenI = (float)std::sin(ang);
            int half = len >> 1;
            for (int i = 0; i < N; i += len) {
                float wr = 1.0f, wi = 0.0f;
                for (int k = 0; k < half; ++k) {
                    int u = i + k;
                    int v = u + half;
                    float tr = re[v] * wr - im[v] * wi;
                    float ti = re[v] * wi + im[v] * wr;
                    re[v] = re[u] - tr;
                    im[v] = im[u] - ti;
                    re[u] += tr;
                    im[u] += ti;
                    float nwr = wr * wLenR - wi * wLenI;
                    wi = wr * wLenI + wi * wLenR;
                    wr = nwr;
                }
            }
        }
    }
}

void MediaEngine::UpdateSpectrum(const float* samples, UINT32 frames, UINT32 channels) {
    if (!samples || frames == 0 || channels == 0) return;

    constexpr int N = 1024;
    constexpr int kBands = 48;
    constexpr float kPiF = 3.14159265f;

    // Append mono downmix into the circular 1024-sample FFT buffer
    for (UINT32 i = 0; i < frames; ++i) {
        float mono = samples[i * channels];
        if (channels > 1) mono = 0.5f * (mono + samples[i * channels + 1]);
        m_fftRing[m_fftWritePos] = mono;
        m_fftWritePos = (m_fftWritePos + 1) & (N - 1);
    }

    // Apply Hann window and run real-time 1024-point FFT
    float re[N];
    float im[N];
    float gain = m_muted.load(std::memory_order_relaxed) ? 0.0f : (0.35f + 0.65f * m_volume.load(std::memory_order_relaxed));
    for (int i = 0; i < N; ++i) {
        int idx = (m_fftWritePos + i) & (N - 1);
        float w = 0.5f * (1.0f - std::cos(2.0f * kPiF * (float)i / (float)(N - 1)));
        re[i] = m_fftRing[idx] * w * gain;
        im[i] = 0.0f;
    }
    RunFft1024(re, im);

    float mag[N / 2];
    const float invNorm = 2.0f / (float)N;
    for (int k = 0; k < N / 2; ++k) {
        mag[k] = std::sqrt(re[k] * re[k] + im[k] * im[k]) * invNorm;
    }

    // Group 512 FFT bins into 48 log-spaced perceptual bands (45 Hz .. 18 kHz)
    const float sr = (float)std::max<UINT32>(8000, m_audRate);
    const float binHz = sr / (float)N;
    const float minF = 45.0f;
    const float maxF = std::min(18000.0f, sr * 0.48f);
    const float logRatio = std::log(maxF / minF);

    float raw[kBands] = {};
    for (int b = 0; b < kBands; ++b) {
        float f0 = minF * std::exp(logRatio * (float)b / (float)kBands);
        float f1 = minF * std::exp(logRatio * (float)(b + 1) / (float)kBands);
        int k0 = std::clamp((int)std::floor(f0 / binHz), 1, N / 2 - 1);
        int k1 = std::clamp((int)std::ceil(f1 / binHz), k0, N / 2 - 1);
        float peak = 0.0f;
        float sumSq = 0.0f;
        int cnt = 0;
        for (int k = k0; k <= k1; ++k) {
            float m = mag[k];
            if (m > peak) peak = m;
            sumSq += m * m;
            ++cnt;
        }
        float rms = (cnt > 0) ? std::sqrt(sumSq / (float)cnt) : 0.0f;
        float val = 0.65f * peak + 0.35f * rms;
        float db = 20.0f * std::log10(val + 1e-6f);
        // Subtle treble tilt compensation for balanced music visualization
        db += 5.5f * ((float)b / (float)(kBands - 1));
        raw[b] = std::clamp((db + 64.0f) / 56.0f, 0.0f, 1.0f);
    }

    std::lock_guard<std::mutex> lock(m_specMutex);
    for (int b = 0; b < kBands; ++b) {
        float prev = m_spectrum[b];
        m_spectrum[b] = (raw[b] > prev) ? (prev * 0.28f + raw[b] * 0.72f) : (prev * 0.82f + raw[b] * 0.18f);
    }
}

void MediaEngine::AudioLoop() {
    DWORD taskIdx = 0;
    HANDLE hTask = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIdx);
    bool started = false;
    m_timeStretch.Configure((int)m_audRate, (int)m_audChannels);
    std::vector<float> stretched;

    // 10-band ISO peaking biquad equalizer (Direct Form II Transposed, click-free live updates)
    struct EqBiquad {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
        bool active = false;
        float z1[8] = {};
        float z2[8] = {};
    };
    static constexpr float kEqFreqs[10] = {
        31.25f, 62.5f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f
    };
    EqBiquad eqFilters[10];
    uint32_t lastEqVer = 0xFFFFFFFFu;
    UINT32 lastEqRate = 0;
    auto resetEqState = [&]() {
        for (auto& f : eqFilters) {
            std::fill(std::begin(f.z1), std::end(f.z1), 0.0f);
            std::fill(std::begin(f.z2), std::end(f.z2), 0.0f);
        }
    };
    auto updateEqCoeffs = [&](UINT32 sr) {
        float gains[10] = {};
        {
            std::lock_guard<std::mutex> lock(m_eqMutex);
            for (int i = 0; i < 10; ++i) gains[i] = m_eqGainsDb[i];
        }
        const double fs = (double)std::max<UINT32>(8000, sr);
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kQ = 1.41421356237;
        for (int b = 0; b < 10; ++b) {
            double db = (double)gains[b];
            if (std::fabs(db) < 0.05) {
                eqFilters[b].b0 = 1.0f; eqFilters[b].b1 = 0.0f; eqFilters[b].b2 = 0.0f;
                eqFilters[b].a1 = 0.0f; eqFilters[b].a2 = 0.0f;
                eqFilters[b].active = false;
                continue;
            }
            double fc = std::min((double)kEqFreqs[b], fs * 0.44);
            double A = std::pow(10.0, db / 40.0);
            double w0 = 2.0 * kPi * fc / fs;
            double cw = std::cos(w0);
            double sw = std::sin(w0);
            double alpha = sw / (2.0 * kQ);
            double a0 = 1.0 + alpha / A;
            eqFilters[b].b0 = (float)((1.0 + alpha * A) / a0);
            eqFilters[b].b1 = (float)((-2.0 * cw) / a0);
            eqFilters[b].b2 = (float)((1.0 - alpha * A) / a0);
            eqFilters[b].a1 = (float)((-2.0 * cw) / a0);
            eqFilters[b].a2 = (float)((1.0 - alpha / A) / a0);
            eqFilters[b].active = true;
        }
    };

    while (!m_stopReq.load()) {
        // Never Stop()/Reset() WASAPI on seek; just flush the WSOLA stretcher so audio keeps flowing continuously!
        if (m_audFlushStretchReq.exchange(false)) {
            m_timeStretch.Reset();
            resetEqState();
        }
        if (!m_playing.load()) {
            if (started) { m_audClient->Stop(); started = false; }
            if (!m_hasVideo) {
                std::lock_guard<std::mutex> lock(m_specMutex);
                for (float& v : m_spectrum) v *= 0.85f;
            }
            Sleep(10);
            continue;
        }
        if (!started) {
            if (SUCCEEDED(m_audClient->Start())) {
                started = true;
            } else {
                Sleep(10);
                continue;
            }
        }

        UINT32 padding = 0;
        HRESULT hrPad = m_audClient->GetCurrentPadding(&padding);
        if (FAILED(hrPad)) {
            if (hrPad == AUDCLNT_E_DEVICE_INVALIDATED) {
                started = false;
                if (InitWasapi()) {
                    m_timeStretch.Configure((int)m_audRate, (int)m_audChannels);
                }
            }
            Sleep(5);
            continue;
        }
        UINT32 availFrames = (m_audBufFrames > padding) ? (m_audBufFrames - padding) : 0;
        if (availFrames == 0) { Sleep(4); continue; }

        BYTE* outData = nullptr;
        HRESULT hrBuf = m_audRender->GetBuffer(availFrames, &outData);
        if (FAILED(hrBuf) || !outData) {
            if (hrBuf == AUDCLNT_E_DEVICE_INVALIDATED) {
                started = false;
                if (InitWasapi()) m_timeStretch.Configure((int)m_audRate, (int)m_audChannels);
            }
            Sleep(4);
            continue;
        }

        float* outF = reinterpret_cast<float*>(outData);
        float vol = m_muted.load() ? 0.0f : m_volume.load();
        float spd = m_speed.load();
        UINT32 ch = m_audChannels;
        size_t needed = (size_t)availFrames * ch;
        if (stretched.size() < needed) stretched.resize(needed);

        size_t gotFrames = 0;
        uint64_t curSerial = m_seekSerial.load(std::memory_order_acquire);
        uint64_t consumedSerial = curSerial;
        bool seekActive = m_seekInProgress.load(std::memory_order_acquire);
        {
            std::lock_guard<std::mutex> lock(m_audMutex);
            uint64_t latestSerial = m_seekSerial.load(std::memory_order_acquire);
            if (m_audPcmSerial != latestSerial) {
                m_audPcm.clear();
                m_audPcmSerial = latestSerial;
                m_timeStretch.Reset();
            }
            consumedSerial = latestSerial;
            if (!seekActive && !m_seekInProgress.load(std::memory_order_acquire)) {
                gotFrames = m_timeStretch.Process(m_audPcm, spd, stretched.data(), availFrames);
                if (gotFrames > 0) {
                    m_audSamplesPlayed += gotFrames;
                    m_audPlayedAtomic.fetch_add(gotFrames, std::memory_order_relaxed);
                }
            }
        }
        if (gotFrames > 0 && !m_isLiveStream && !m_seekInProgress.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> cl(m_clockMutex);
            if (m_audClockValid && consumedSerial == m_seekSerial.load(std::memory_order_acquire)) {
                m_audClockFramesSinceBase += (uint64_t)std::llround((double)gotFrames * (double)spd);
                double playedMediaSec = m_audClockBasePts + ((double)m_audClockFramesSinceBase - (double)padding * (double)spd) / (double)std::max<UINT32>(8000, m_audRate);
                if (playedMediaSec < 0.0) playedMediaSec = 0.0;
                m_audClockSecAtomic.store(playedMediaSec, std::memory_order_relaxed);
                if (std::fabs(ComputeMasterClockLocked() - playedMediaSec) > 0.025) {
                    ResetClockLocked(playedMediaSec);
                }
            }
        }
        size_t gotSamples = gotFrames * ch;
        if (gotFrames > 0 && m_eqEnabled.load(std::memory_order_acquire)) {
            uint32_t curEqVer = m_eqVersion.load(std::memory_order_acquire);
            if (curEqVer != lastEqVer || m_audRate != lastEqRate) {
                updateEqCoeffs(m_audRate);
                lastEqVer = curEqVer;
                lastEqRate = m_audRate;
            }
            UINT32 procCh = std::min<UINT32>(ch, 8);
            for (int b = 0; b < 10; ++b) {
                auto& f = eqFilters[b];
                if (!f.active) continue;
                const float b0 = f.b0, b1 = f.b1, b2 = f.b2, a1 = f.a1, a2 = f.a2;
                for (size_t fr = 0; fr < gotFrames; ++fr) {
                    float* framePtr = stretched.data() + fr * ch;
                    for (UINT32 c = 0; c < procCh; ++c) {
                        float x = framePtr[c];
                        float y = b0 * x + f.z1[c];
                        f.z1[c] = b1 * x - a1 * y + f.z2[c];
                        f.z2[c] = b2 * x - a2 * y;
                        framePtr[c] = y;
                    }
                }
            }
        }
        for (size_t i = 0; i < gotSamples; ++i) {
            outF[i] = std::clamp(stretched[i] * vol, -1.0f, 1.0f);
        }
        for (size_t i = gotSamples; i < needed; ++i) outF[i] = 0.0f;

        if (!m_hasVideo && gotFrames > 0) {
            UpdateSpectrum(stretched.data(), (UINT32)gotFrames, ch);
        }
        m_audRender->ReleaseBuffer(availFrames, 0);
        Sleep(5);
    }

    if (started) m_audClient->Stop();
    if (hTask) AvRevertMmThreadCharacteristics(hTask);
}
