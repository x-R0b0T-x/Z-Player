#pragma once

#include <windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/mathematics.h>
#include <libavutil/mem.h>
#include <libavutil/samplefmt.h>
#include <libavutil/log.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}

// Dynamic loader and on-demand x64 downloader for FFmpeg 8.1 LGPL shared libraries.
// Stores the 5 x64 DLLs in %LOCALAPPDATA%\Z-Player\ffmpeg\ without bloating Z-Player.exe.
class CodecRuntime {
public:
    static CodecRuntime& Instance();

    enum class UpdateStatus { NotInstalled, UpToDate, UpdatedLive, StagedForRestart, Failed };

    bool IsInstalled() const;
    bool EnsureLoaded();
    bool IsLoaded() const { return m_loaded; }
    bool DownloadAndInstall(std::function<void(int pct)> onProgress, std::wstring& outError, UpdateStatus* outStatus = nullptr);
    bool Uninstall(std::wstring& outError);
    bool HasPendingUpdate() const;
    bool HasUpdateAvailable() const { return m_updateAvailable.load(); }
    bool CheckUpdateAvailable(std::wstring* outRemoteStamp = nullptr);
    UpdateStatus CheckAndUpdateInBackground(std::wstring& outStamp, bool forceCheck = false);
    const std::wstring& GetCodecDir() const { return m_codecDir; }
    std::wstring GetVersionSummary() const;
    std::wstring GetFfmpegVersion() const;
    std::wstring GetAvCodecVersion() const;
    std::wstring GetAvFormatVersion() const;
    std::wstring GetAvUtilVersion() const;
    std::wstring GetSwScaleVersion() const;
    std::wstring GetSwResampleVersion() const;

    // avformat
    int              (*avformat_network_init)(void) = nullptr;
    AVFormatContext* (*avformat_alloc_context)(void) = nullptr;
    int              (*avformat_open_input)(AVFormatContext**, const char*, const AVInputFormat*, AVDictionary**) = nullptr;
    void             (*avformat_close_input)(AVFormatContext**) = nullptr;
    int              (*avformat_find_stream_info)(AVFormatContext*, AVDictionary**) = nullptr;
    int              (*av_find_best_stream)(AVFormatContext*, enum AVMediaType, int, int, const AVCodec**, int) = nullptr;
    int              (*av_read_frame)(AVFormatContext*, AVPacket*) = nullptr;
    int              (*av_seek_frame)(AVFormatContext*, int, int64_t, int) = nullptr;
    int              (*avformat_alloc_output_context2)(AVFormatContext**, const AVOutputFormat*, const char*, const char*) = nullptr;
    AVStream*        (*avformat_new_stream)(AVFormatContext*, const AVCodec*) = nullptr;
    void             (*avformat_free_context)(AVFormatContext*) = nullptr;
    int              (*avio_open)(AVIOContext**, const char*, int) = nullptr;
    int              (*avio_closep)(AVIOContext**) = nullptr;
    int              (*avformat_write_header)(AVFormatContext*, AVDictionary**) = nullptr;
    int              (*av_interleaved_write_frame)(AVFormatContext*, AVPacket*) = nullptr;
    int              (*av_write_trailer)(AVFormatContext*) = nullptr;

    // avcodec
    const AVCodec*   (*avcodec_find_decoder)(enum AVCodecID) = nullptr;
    AVCodecContext*  (*avcodec_alloc_context3)(const AVCodec*) = nullptr;
    void             (*avcodec_free_context)(AVCodecContext**) = nullptr;
    int              (*avcodec_parameters_to_context)(AVCodecContext*, const AVCodecParameters*) = nullptr;
    int              (*avcodec_parameters_copy)(AVCodecParameters*, const AVCodecParameters*) = nullptr;
    int              (*avcodec_open2)(AVCodecContext*, const AVCodec*, AVDictionary**) = nullptr;
    int              (*avcodec_send_packet)(AVCodecContext*, const AVPacket*) = nullptr;
    int              (*avcodec_receive_frame)(AVCodecContext*, AVFrame*) = nullptr;
    void             (*avcodec_flush_buffers)(AVCodecContext*) = nullptr;
    int              (*avcodec_decode_subtitle2)(AVCodecContext*, AVSubtitle*, int*, const AVPacket*) = nullptr;
    void             (*avsubtitle_free)(AVSubtitle*) = nullptr;
    AVPacket*        (*av_packet_alloc)(void) = nullptr;
    void             (*av_packet_free)(AVPacket**) = nullptr;
    void             (*av_packet_unref)(AVPacket*) = nullptr;
    void             (*av_packet_rescale_ts)(AVPacket*, AVRational, AVRational) = nullptr;
    const char*      (*avcodec_get_name)(enum AVCodecID) = nullptr;

    // avutil
    AVFrame*         (*av_frame_alloc)(void) = nullptr;
    void             (*av_frame_free)(AVFrame**) = nullptr;
    void             (*av_frame_unref)(AVFrame*) = nullptr;
    int              (*av_dict_set)(AVDictionary**, const char*, const char*, int) = nullptr;
    AVDictionaryEntry* (*av_dict_get)(const AVDictionary*, const char*, const AVDictionaryEntry*, int) = nullptr;
    void             (*av_dict_free)(AVDictionary**) = nullptr;
    void             (*av_buffer_unref)(AVBufferRef**) = nullptr;
    void             (*av_channel_layout_default)(AVChannelLayout*, int) = nullptr;
    int              (*av_channel_layout_copy)(AVChannelLayout*, const AVChannelLayout*) = nullptr;
    void             (*av_channel_layout_uninit)(AVChannelLayout*) = nullptr;
    void             (*av_log_set_level)(int) = nullptr;
    const char*      (*av_version_info)(void) = nullptr;
    unsigned         (*avutil_version)(void) = nullptr;
    unsigned         (*avcodec_version)(void) = nullptr;
    unsigned         (*avformat_version)(void) = nullptr;
    unsigned         (*swscale_version)(void) = nullptr;
    unsigned         (*swresample_version)(void) = nullptr;

    // swscale
    struct SwsContext* (*sws_getCachedContext)(struct SwsContext*, int, int, enum AVPixelFormat,
        int, int, enum AVPixelFormat, int, SwsFilter*, SwsFilter*, const double*) = nullptr;
    int              (*sws_scale)(struct SwsContext*, const uint8_t* const[], const int[], int, int,
        uint8_t* const[], const int[]) = nullptr;
    void             (*sws_freeContext)(struct SwsContext*) = nullptr;

    // swresample
    int              (*swr_alloc_set_opts2)(struct SwrContext**, const AVChannelLayout*, enum AVSampleFormat, int,
        const AVChannelLayout*, enum AVSampleFormat, int, int, void*) = nullptr;
    int              (*swr_init)(struct SwrContext*) = nullptr;
    int              (*swr_convert)(struct SwrContext*, uint8_t**, int, const uint8_t**, int) = nullptr;
    void             (*swr_free)(struct SwrContext**) = nullptr;

private:
    CodecRuntime() = default;
    ~CodecRuntime() = default;

    bool LoadDlls();
    void UnloadDllsLocked();
    void ApplyPendingUpdateLocked();

    std::mutex m_mutex;
    std::atomic<bool> m_bgBusy{ false };
    std::atomic<bool> m_updateAvailable{ false };
    bool m_attempted = false;
    bool m_loaded = false;
    std::wstring m_codecDir;
    HMODULE m_hUtil = nullptr;
    HMODULE m_hSwr = nullptr;
    HMODULE m_hSws = nullptr;
    HMODULE m_hCodec = nullptr;
    HMODULE m_hFormat = nullptr;
};
