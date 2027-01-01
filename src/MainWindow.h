#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include "Settings.h"
#include "Chapters.h"
#include "Favorites.h"
#include "Subtitles.h"
#include "InterpolationManager.h"
#include "GpuEngine.h"
#include "MediaEngine.h"

using Microsoft::WRL::ComPtr;

struct DiagOptions {
    bool enabled = false;
    double durationSec = 0.0;
    std::wstring screenshotPath;
    std::wstring reportPath;
    std::wstring openFile;
    bool forceEngine = false;
    ZInterpPref forcedPref = ZInterpPref::Auto;
    bool testControls = false;
    bool testAssoc = false;
    bool testSeek = false;
    bool testSeekSync = false;
    bool testFolderNav = false;
    bool testBehavior = false;
    bool testArrowSeek = false;
    bool testMkvTracks = false;
    bool testCompactStartup = false;
    bool testYtDlp = false;
    bool testModDownload = false;
    bool testAutoUpdate = false;
    std::wstring diagUi;   // "settings", "settings-fluid", "settings-sub", "settings-sub-preview", "favorites", "subtitles", "about", "open-menu", "compact", "home", "url-modal", "context-menu", "tooltip"
    std::wstring diagLang; // "en" or "fr"
};

class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    bool Create(HINSTANCE hInst, const DiagOptions& diag);
    int RunLoop();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    bool CreateBrushesAndFormats();
    void ReleaseBrushes();
    void OpenFilePath(const std::wstring& path, bool addToPlaylist = true);
    void StartOpenWebUrl(const std::wstring& url);
    void StartDownloadWebUrl(const std::wstring& url, const std::wstring& suggestedTitle);
    void StartModuleDownload(int which); // 1 = ffmpeg, 2 = yt-dlp
    void TriggerModuleUpdateCheck();
    void RestartApplication();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void MinimizeToTray();
    void RestoreFromTray();
    void ShowTrayContextMenu();
    void HandleCloseRequest();
    void ApplyEqPreset(int presetIdx);
    void SetEqBandFromY(int bandIdx, float mouseY);
    void ShowOpenFileDialog();
    void ShowOpenUrlDialog();
    void ShowOpenSubtitleDialog();
    void ShowAddRadioDialog();
    void ToggleFullscreen();
    void ToggleCompactMode(bool forModal = false);
    void FitWindowToVideo(bool preferCurrentWidth = true);
    RECT GetCurrentWorkArea() const;
    void GetMinTrackSizeDip(float& outMinW, float& outMinH) const;
    void EnsureAudioWindowSize();
    void ToggleOnTop();
    void TakeSnapshot();
    void ShowOsd(const std::wstring& text);
    void AdvancePlaylist(int delta);
    void NavigateMediaFile(int delta);
    void JumpChapter(int dir);
    void AdjustSpeed(float delta);
    void ResetFramePair();
    void UpdateFramePairAndRender(bool forceRender = false);
    void RunDiagControlSequence(double now);
    void LoadCoverArtBitmap();
    void LoadCoverArtFromMemory(const std::vector<uint8_t>& bytes);
    void PollRadioArtwork();
    void SyncAssocCheckboxes();
    bool IsFr() const { return m_settings.language == L"fr"; }
    const wchar_t* Tr(const wchar_t* en, const wchar_t* fr) const { return IsFr() ? fr : en; }
    void DrawSubtitlePreviewOverlay(ID2D1DeviceContext* dc, float w, float h);

    // Direct2D drawing helpers (Option B - Obsidian Blade)
    void DrawObsidianLogo(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, bool withShield);
    void DrawTopBar(ID2D1DeviceContext* dc, float w, float alpha);
    void DrawHomeView(ID2D1DeviceContext* dc, float w, float h);
    void DrawCompactHomeView(ID2D1DeviceContext* dc, float w, float h);
    void DrawAudioRadioView(ID2D1DeviceContext* dc, float w, float h);
    void DrawSubtitleOverlay(ID2D1DeviceContext* dc, float w, float h);
    void DrawTransportBar(ID2D1DeviceContext* dc, float w, float h, float alpha);
    void DrawFpsPopover(ID2D1DeviceContext* dc, float w, float h);
    void DrawEqPopover(ID2D1DeviceContext* dc, float w, float h);
    void DrawSubAudioPopover(ID2D1DeviceContext* dc, float w, float h);
    void DrawPlaylistDrawer(ID2D1DeviceContext* dc, float w, float h);
    void DrawFavoritesDrawer(ID2D1DeviceContext* dc, float w, float h);
    void DrawSettingsModal(ID2D1DeviceContext* dc, float w, float h);
    void DrawAboutModal(ID2D1DeviceContext* dc, float w, float h);
    void DrawRestartModal(ID2D1DeviceContext* dc, float w, float h);
    void DrawClosePromptModal(ID2D1DeviceContext* dc, float w, float h);
    void DrawUrlModal(ID2D1DeviceContext* dc, float w, float h);
    void DrawContextMenu(ID2D1DeviceContext* dc, float w, float h);
    void DrawTooltip(ID2D1DeviceContext* dc, float w, float h);
    void DrawOpenMenu(ID2D1DeviceContext* dc, float w, float h);
    void DrawCompactHoverControls(ID2D1DeviceContext* dc, float w, float h);
    void DrawOsdAndHud(ID2D1DeviceContext* dc, float w, float h);
    void FillRoundRect(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float rad, D2D1_COLOR_F col);
    void StrokeRoundRect(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float rad, D2D1_COLOR_F col, float stroke = 1.0f);
    void DrawButtonGlow(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float rad, float intensity, float alpha = 1.0f);
    void DrawCircleGlow(ID2D1DeviceContext* dc, float cx, float cy, float radius, float intensity, float alpha = 1.0f);
    float GetHoverGlow(int id) const;
    void UpdateHoverGlows(double now);
    void DrawTextStr(ID2D1DeviceContext* dc, const std::wstring& s, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, D2D1_COLOR_F col,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    enum HitId {
        HIT_NONE = 0,
        HIT_UI_CONSUME,
        HIT_TITLE_DRAG,
        HIT_WIN_MIN, HIT_WIN_MAX, HIT_WIN_CLOSE,
        HIT_OPEN_BTN, HIT_FAV_BTN, HIT_SETTINGS_BTN, HIT_FPS_PILL, HIT_ABOUT_BTN,
        HIT_ABOUT_CLOSE,
        HIT_ABOUT_TAB_INFO, HIT_ABOUT_TAB_KEYS, HIT_ABOUT_TAB_CHANGELOG, HIT_ABOUT_TAB_LIC,
        HIT_ABOUT_LINK_RIFE, HIT_ABOUT_LINK_FFMPEG, HIT_ABOUT_LINK_YTDLP,
        HIT_HOME_DROP,
        HIT_HOME_RECENT_BASE = 100,
        HIT_HOME_FAV_BASE = 120,
        HIT_BAR_SEEK = 200,
        HIT_BAR_PREV, HIT_BAR_PLAY, HIT_BAR_NEXT,
        HIT_BAR_BACK5, HIT_BAR_FWD5,
        HIT_BAR_MUTE, HIT_BAR_VOL,
        HIT_BAR_FPS, HIT_BAR_EQ, HIT_BAR_SUB, HIT_BAR_SPEED, HIT_BAR_PLAYLIST, HIT_BAR_COMPACT, HIT_BAR_FS,
        HIT_BAR_DOWNLOAD,
        HIT_COMPACT_EXIT, HIT_COMPACT_CLOSE,
        HIT_OPEN_FILE, HIT_OPEN_URL, HIT_OPEN_CLEAR_HIST, HIT_SCROLL_OPEN, HIT_SCROLL_SUBPOP,
        HIT_POP_PREF_AUTO = 300,
        HIT_POP_PREF_RIFE, HIT_POP_PREF_MEMC, HIT_POP_PREF_OFF,
        HIT_POP_TGT_60, HIT_POP_TGT_90, HIT_POP_TGT_120, HIT_POP_TGT_AUTO,
        HIT_EQ_TOGGLE = 315, HIT_EQ_RESET,
        HIT_EQ_PRESET_BASE = 320, // 320..324
        HIT_EQ_BAND_BASE = 328,   // 328..337
        HIT_SUB_TOGGLE = 340, HIT_SUB_LOAD, HIT_SUB_DM, HIT_SUB_D0, HIT_SUB_DP,
        HIT_SUB_TRACK_OFF = 350,
        HIT_SUB_TRACK_BASE = 351,
        HIT_AUD_TRACK_BASE = 370,
        HIT_PL_CLOSE = 400, HIT_PL_ADD, HIT_PL_LOOP,
        HIT_PL_ITEM_BASE = 500,
        HIT_FAV_CLOSE = 700, HIT_FAV_ADD_CUR, HIT_FAV_ADD_URL,
        HIT_FAV_ITEM_BASE = 720,
        HIT_FAV_DEL_BASE = 820,
        HIT_SET_CLOSE = 900,
        HIT_SET_DRAG, HIT_ABOUT_DRAG,
        HIT_RESTART_NOW, HIT_RESTART_LATER,
        HIT_CLOSE_TRAY, HIT_CLOSE_EXIT, HIT_CLOSE_CANCEL,
        HIT_SET_CLOSE_ACTION,
        HIT_SET_TAB_GEN, HIT_SET_TAB_FLUID, HIT_SET_TAB_SUB,
        HIT_SET_ASSOC_VID, HIT_SET_ASSOC_AUD, HIT_SET_ASSOC_ALL, HIT_SET_ASSOC_NONE, HIT_SET_ASSOC_WIN,
        HIT_SET_TOG_LOOP, HIT_SET_TOG_ONTOP, HIT_SET_TOG_STARTFS,
        HIT_SET_SCENE_LOW, HIT_SET_SCENE_MED, HIT_SET_SCENE_HIGH, HIT_SET_RECAL,
        HIT_SET_SUB_TOG, HIT_SET_SUB_SZ_S, HIT_SET_SUB_SZ_M, HIT_SET_SUB_SZ_L,
        HIT_SET_SUB_LOAD,
        HIT_SET_VID_ALL, HIT_SET_VID_NONE, HIT_SET_AUD_ALL, HIT_SET_AUD_NONE,
        HIT_SET_ASSOC_APPLY,
        HIT_SET_LANG_EN, HIT_SET_LANG_FR,
        HIT_SET_DL_FFMPEG, HIT_SET_DEL_FFMPEG, HIT_SET_DL_YTDLP, HIT_SET_DEL_YTDLP,
        HIT_URL_CLOSE, HIT_URL_PASTE, HIT_URL_CLEAR, HIT_URL_PLAY, HIT_URL_DOWNLOAD, HIT_URL_DL_YTDLP,
        HIT_CTX_OPEN_FILE, HIT_CTX_OPEN_URL, HIT_CTX_RECENTS, HIT_CTX_COMPACT, HIT_CTX_FAV, HIT_CTX_SETTINGS, HIT_CTX_ABOUT,
        HIT_SCROLL_VID, HIT_SCROLL_AUD, HIT_SCROLL_CODECS,
        HIT_SET_VID_CHK_BASE = 950,
        HIT_SET_AUD_CHK_BASE = 1000,
        HIT_OPEN_RECENT_BASE = 1100
    };
    struct HitBox { D2D1_RECT_F rect; int id; };
    std::vector<HitBox> m_hits;
    int HitTest(float x, float y) const;
    void HandleClick(int hitId, float x, float y);
    void UpdateCursorAndHover(float x, float y);
    void WriteDiagReport();

    HWND m_hwnd = nullptr;
    HINSTANCE m_hInst = nullptr;
    DiagOptions m_diag;
    ZPlayerSettings m_settings;
    std::vector<ZFavorite> m_favorites;
    SubtitleEngine m_subtitles;
    GpuEngine m_gpu;
    MediaEngine m_media;
    InterpolationManager m_interpMgr;
    std::vector<ZChapter> m_chapters;

    // Window & modal state
    bool m_fullscreen = false;
    bool m_compactMode = true;
    float m_normalW = 1120.0f;
    float m_normalH = 660.0f;
    float m_compactW = 685.0f;
    float m_compactH = 468.0f;
    WINDOWPLACEMENT m_prevPlacement = { sizeof(WINDOWPLACEMENT) };
    static constexpr UINT WM_ZP_YTDLP_RESOLVED = WM_APP + 10;
    static constexpr UINT WM_ZP_YTDLP_DL_UPDATE = WM_APP + 11;
    static constexpr UINT WM_ZP_MOD_UPDATE = WM_APP + 12;
    static constexpr UINT WM_ZP_BG_UPDATE_DONE = WM_APP + 13;
    static constexpr UINT WM_ZP_TRAY_ICON = WM_APP + 14;
    UINT m_taskbarCreatedMsg = 0;
    bool m_trayIconAdded = false;
    bool m_inTray = false;
    bool m_showClosePrompt = false;
    std::wstring m_currentWebUrl;
    std::wstring m_currentWebTitle;
    std::atomic<uint64_t> m_ytGen{ 0 };
    std::atomic<bool> m_dlActive{ false };
    std::atomic<int> m_dlProgress{ -1 };
    std::atomic<bool> m_ffModDownloading{ false };
    std::atomic<int> m_ffModProgress{ -1 };
    std::atomic<bool> m_ytModDownloading{ false };
    std::atomic<int> m_ytModProgress{ -1 };
    std::atomic<bool> m_modCheckRunning{ false };
    bool m_showRestartPrompt = false;
    std::wstring m_restartPromptMsg;
    bool m_showEqPopover = false;
    int m_eqDragBand = -1;
    D2D1_RECT_F m_eqBandTracks[10] = {};
    float m_settingsOffX = 0.0f;
    float m_settingsOffY = 0.0f;
    float m_aboutOffX = 0.0f;
    float m_aboutOffY = 0.0f;
    int m_modalDragTarget = 0; // 1 = settings, 2 = about
    POINT m_modalDragStartCur = {};
    float m_modalDragStartOffX = 0.0f;
    float m_modalDragStartOffY = 0.0f;
    RECT m_modalDragStartWin = {};
    bool m_showUrlModal = false;
    std::wstring m_urlInput;
    bool m_showContextMenu = false;
    float m_ctxX = 0.0f;
    float m_ctxY = 0.0f;
    bool m_showOpenMenu = false;
    float m_openMenuScroll = 0.0f;
    float m_openMenuMaxScroll = 0.0f;
    D2D1_RECT_F m_openMenuClip = {};
    D2D1_RECT_F m_scrollTrackOpen = {};
    D2D1_RECT_F m_openBtnRect = {};
    float m_subPopScroll = 0.0f;
    float m_subPopMaxScroll = 0.0f;
    D2D1_RECT_F m_subPopClip = {};
    D2D1_RECT_F m_scrollTrackSubPop = {};
    static constexpr UINT_PTR kModalRenderTimerId = 101;
    bool m_showPopover = false;
    bool m_showSubPopover = false;
    bool m_showPlaylist = false;
    bool m_showFavorites = false;
    bool m_showSettings = false;
    int  m_settingsTab = 0; // 0 General/Assoc, 1 Fluidity, 2 Subtitles/Audio
    std::wstring m_assocStatusMsg;
    std::vector<bool> m_assocVidChecked;
    std::vector<bool> m_assocAudChecked;
    float m_assocVidScroll = 0.0f;
    float m_assocAudScroll = 0.0f;
    float m_codecsScroll = 0.0f;
    D2D1_RECT_F m_assocVidClip = {};
    D2D1_RECT_F m_assocAudClip = {};
    D2D1_RECT_F m_codecsClip = {};
    D2D1_RECT_F m_scrollTrackVid = {};
    D2D1_RECT_F m_scrollTrackAud = {};
    D2D1_RECT_F m_scrollTrackCodecs = {};
    float m_assocVidMaxScroll = 0.0f;
    float m_assocAudMaxScroll = 0.0f;
    float m_codecsMaxScroll = 0.0f;
    int m_scrollDragTarget = 0; // 1=vid, 2=aud, 3=codecs, 4=open, 5=subpop
    double m_subPreviewUntilSec = 0.0;
    double m_lastDragSeekSec = 0.0;
    bool m_seekMoved = false;
    bool m_showAbout = false;
    int  m_aboutTab = 0; // 0 Info, 1 Shortcuts, 2 Licenses
    bool m_showHud = false;
    float m_speed = 1.0f;
    int m_subDelayMs = 0;

    // EasyMove drag-by-video state
    bool m_easyDragging = false;
    bool m_easyMoved = false;
    POINT m_easyStartCursor = {};
    RECT m_easyStartWin = {};
    double m_lastClickToggleSec = -10.0;

    // Auto-hide UI & interactions
    float m_mouseDipX = 0.0f, m_mouseDipY = 0.0f;
    double m_lastMouseMoveSec = 0.0;
    float m_uiAlpha = 1.0f;
    bool m_seeking = false;
    bool m_volDragging = false;
    bool m_hoverTimeline = false;
    float m_hoverSeekRatio = 0.0f;
    int m_hoverHit = HIT_NONE;
    std::vector<std::pair<int, float>> m_hoverGlows;
    double m_lastGlowTickSec = 0.0;
    bool m_mouseTracking = false;

    // OSD toast
    std::wstring m_osdText;
    double m_osdUntilSec = 0.0;

    // Playlist
    std::vector<std::wstring> m_playlist;
    int m_playlistIdx = -1;

    // Frame pair interpolation state
    bool m_hasFrameA = false;
    bool m_hasFrameB = false;
    int m_slotA = 0;
    int m_slotB = 1;
    double m_ptsA = 0.0;
    double m_ptsB = 0.0;
    uint64_t m_framePairSerial = 0;
    bool m_sceneCut = false;
    uint64_t m_sceneCutsCount = 0;
    bool m_pairFlowComputed = false;
    ZActiveEngine m_lastActiveEngine = ZActiveEngine::Off;

    // Timing & FPS telemetry
    LARGE_INTEGER m_qpcFreq = {};
    LARGE_INTEGER m_startQpc = {};
    double m_lastPresentSec = 0.0;
    double m_measuredOutFps = 0.0;
    double m_outFpsAccumSec = 0.0;
    int m_outFpsFrames = 0;
    uint64_t m_totalOutFrames = 0;
    uint64_t m_totalInFrames = 0;
    bool m_diagCaptured = false;

    // Control test state
    int m_ctrlTestStage = 0;
    bool m_ctrlSawSuspend = false;
    bool m_ctrlSawResume = false;
    bool m_ctrlSawChapter = false;
    double m_ctrlChapAfterSec = 0.0;
    bool m_assocSelfTestPass = false;
    int m_seekTestStage = 0;
    uint64_t m_audSamplesBeforeSeek = 0;
    uint64_t m_audSamplesAfterSeek = 0;
    int m_syncTestStage = 0;
    double m_syncMaxDriftSec = 0.0;
    int m_syncSeeksDone = 0;
    int m_syncAudioOkCount = 0;
    int m_syncDriftSamples = 0;
    int m_folderNavStage = 0;
    bool m_folderNavPass = false;
    std::wstring m_folderNavTrace;
    int m_behStage = 0;
    bool m_behBarClickNoPause = false;
    bool m_behDragNoPause = false;
    bool m_behMinSizeOk = false;
    bool m_behCompactOk = false;
    bool m_behOpenMenuOk = false;
    int m_arrowStage = 0;
    double m_arrowT0 = 0.0;
    double m_arrowT1 = 0.0;
    double m_arrowT2 = 0.0;
    double m_arrowT3 = 0.0;
    double m_arrowDrift = 0.0;
    bool m_arrowSeekPass = false;
    bool m_lrcSelfTestPass = false;
    bool m_exeIgnorePass = false;
    int m_mkvStage = 0;
    size_t m_mkvSubCount = 0;
    size_t m_mkvAudCount = 0;
    bool m_mkvAudSwitchPass = false;
    bool m_mkvSubSwitchPass = false;
    int m_mkvAudOkMask = 0;
    bool m_compactStartupPass = false;
    float m_compactStartW = 0.0f;
    float m_compactExpandedW = 0.0f;
    int m_ytStage = 0;
    bool m_ytdlpExtracted = false;
    bool m_ytdlpResolvePass = false;
    bool m_ytdlpPlayPass = false;
    bool m_ytdlpDownloadPass = false;
    bool m_modFfOk = false;
    bool m_modYtOk = false;
    int m_modStage = 0;
    bool m_autoUpdTested = false;
    std::wstring m_autoUpdSummary;
    bool m_hasCoverArt = false;
    std::atomic<uint64_t> m_artGen{ 0 };
    std::mutex m_pendingArtMutex;
    std::vector<uint8_t> m_pendingArtBytes;
    bool m_hasPendingArt = false;
    std::wstring m_lastArtQuery;
    double m_lastArtPollSec = 0.0;

    // DirectWrite text formats
    ComPtr<IDWriteTextFormat> m_fmtTitle;
    ComPtr<IDWriteTextFormat> m_fmtBody;
    ComPtr<IDWriteTextFormat> m_fmtSmall;
    ComPtr<IDWriteTextFormat> m_fmtMicro;
    ComPtr<IDWriteTextFormat> m_fmtMono;
    ComPtr<IDWriteTextFormat> m_fmtHero;
    ComPtr<IDWriteTextFormat> m_fmtSub[3]; // 20 / 26 / 32 px
    ComPtr<ID2D1SolidColorBrush> m_brush;
    ComPtr<ID2D1Bitmap> m_coverBitmap;
    float m_specPeaks[48] = {};
    double m_lastSpecUpdateSec = 0.0;
};
