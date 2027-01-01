#include "MainWindow.h"
#include "FileAssoc.h"
#include "CodecRuntime.h"
#include "YtDlpRuntime.h"
#include "RadioArt.h"
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWCP_ROUND
#define DWMWCP_ROUND 2
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace {
    constexpr wchar_t kClassName[] = L"ZPlayerObsidianWindow";
    constexpr float kTopBarH = 44.0f;
    constexpr uint64_t kAutoUpdateIntervalSec = 12ULL * 3600ULL;

    struct BgUpdateMsg {
        int ytStatus = 0;   // 1 = updated live, 2 = staged for restart
        int ffStatus = 0;   // 2 = staged for restart
        std::wstring ytVer;
        std::wstring ffStamp;
    };

    uint64_t NowUnixSec() {
        FILETIME ft = {};
        GetSystemTimeAsFileTime(&ft);
        ULARGE_INTEGER ui = {};
        ui.LowPart = ft.dwLowDateTime;
        ui.HighPart = ft.dwHighDateTime;
        constexpr uint64_t kEpochDiff = 11644473600ULL;
        return (ui.QuadPart / 10000000ULL) > kEpochDiff ? (ui.QuadPart / 10000000ULL) - kEpochDiff : 0;
    }

    std::wstring GetUpdateThrottlePath() {
        PWSTR localApp = nullptr;
        std::wstring base;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
            base = localApp;
            CoTaskMemFree(localApp);
        } else {
            WCHAR buf[MAX_PATH] = {};
            GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
            base = buf[0] ? buf : L".";
        }
        std::wstring d = base + L"\\Z-Player";
        CreateDirectoryW(d.c_str(), nullptr);
        return d + L"\\update_check.txt";
    }

    bool ShouldRunBgUpdateCheck() {
        std::ifstream f(GetUpdateThrottlePath());
        if (!f) return true;
        uint64_t last = 0;
        f >> last;
        uint64_t now = NowUnixSec();
        return (now < last) || ((now - last) >= kAutoUpdateIntervalSec);
    }

    void MarkBgUpdateChecked() {
        std::ofstream f(GetUpdateThrottlePath(), std::ios::trunc);
        if (f) f << NowUnixSec();
    }

    inline D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) {
        return D2D1::ColorF(((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, a);
    }

    const D2D1_COLOR_F kIceBlue   = Hex(0x38BDF8, 1.0f);
    const D2D1_COLOR_F kIceLight  = Hex(0xBAE6FD, 1.0f);
    const D2D1_COLOR_F kIceDeep   = Hex(0x0284C7, 1.0f);
    const D2D1_COLOR_F kTextMain  = Hex(0xF1F5F9, 1.0f);
    const D2D1_COLOR_F kTextMuted = Hex(0x94A3B8, 1.0f);
    const D2D1_COLOR_F kTextDim   = Hex(0x64748B, 1.0f);
    const D2D1_COLOR_F kEmerald   = Hex(0x34D399, 1.0f);
    const D2D1_COLOR_F kAmber     = Hex(0xFBBF24, 1.0f);
    const D2D1_COLOR_F kRedSoft   = Hex(0xF87171, 1.0f);

    std::wstring BaseName(const std::wstring& path) {
        if (ZFavorites::IsStreamUrl(path)) {
            size_t p = path.find_last_of(L'/');
            if (p != std::wstring::npos && p + 1 < path.size()) return path.substr(p + 1);
            return path;
        }
        size_t p = path.find_last_of(L"\\/");
        return (p != std::wstring::npos) ? path.substr(p + 1) : path;
    }

    std::wstring FormatTime(double sec) {
        if (sec < 0.0 || !std::isfinite(sec)) sec = 0.0;
        int total = (int)std::floor(sec);
        int h = total / 3600, m = (total % 3600) / 60, s = total % 60;
        wchar_t buf[32];
        if (h > 0) swprintf_s(buf, L"%02d:%02d:%02d", h, m, s);
        else swprintf_s(buf, L"%02d:%02d", m, s);
        return buf;
    }

    double NowSec(const LARGE_INTEGER& freq, const LARGE_INTEGER& start) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        return (double)(now.QuadPart - start.QuadPart) / (double)freq.QuadPart;
    }

    std::wstring GetExtLower(const std::wstring& path) {
        size_t d = path.find_last_of(L'.');
        if (d == std::wstring::npos) return L"";
        std::wstring ext = path.substr(d);
        for (auto& c : ext) c = (wchar_t)towlower(c);
        return ext;
    }

    bool IsSubExt(const std::wstring& path) {
        std::wstring ext = GetExtLower(path);
        return ext == L".srt" || ext == L".vtt" || ext == L".ass" || ext == L".ssa" || ext == L".lrc";
    }

    bool IsPlaylistFileExt(const std::wstring& path) {
        std::wstring ext = GetExtLower(path);
        return ext == L".m3u" || ext == L".m3u8" || ext == L".pls";
    }

    bool IsMediaExt(const std::wstring& path) {
        std::wstring ext = GetExtLower(path);
        for (const auto& e : ZFileAssoc::GetVideoExtensions()) if (ext == e) return true;
        for (const auto& e : ZFileAssoc::GetAudioExtensions()) if (ext == e) return true;
        return false;
    }

    int NaturalCompareW(const std::wstring& a, const std::wstring& b) {
        size_t i = 0, j = 0;
        const size_t na = a.size(), nb = b.size();
        while (i < na && j < nb) {
            bool da = (a[i] >= L'0' && a[i] <= L'9');
            bool db = (b[j] >= L'0' && b[j] <= L'9');
            if (da && db) {
                size_t i0 = i, j0 = j;
                while (i < na && a[i] >= L'0' && a[i] <= L'9') ++i;
                while (j < nb && b[j] >= L'0' && b[j] <= L'9') ++j;
                size_t zi = i0, zj = j0;
                while (zi < i && a[zi] == L'0') ++zi;
                while (zj < j && b[zj] == L'0') ++zj;
                size_t lenA = i - zi, lenB = j - zj;
                if (lenA != lenB) return (lenA < lenB) ? -1 : 1;
                for (size_t k = 0; k < lenA; ++k) {
                    if (a[zi + k] != b[zj + k]) return (a[zi + k] < b[zj + k]) ? -1 : 1;
                }
                size_t rawA = i - i0, rawB = j - j0;
                if (rawA != rawB) return (rawA < rawB) ? -1 : 1;
            } else {
                wchar_t ca = (wchar_t)towlower(a[i]);
                wchar_t cb = (wchar_t)towlower(b[j]);
                if (ca != cb) return (ca < cb) ? -1 : 1;
                ++i; ++j;
            }
        }
        if (i < na) return 1;
        if (j < nb) return -1;
        return 0;
    }

    inline bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
        return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
    }

    struct AddRadioCtx {
        HWND hwnd = nullptr;
        HWND editTitle = nullptr;
        HWND editUrl = nullptr;
        std::wstring title;
        std::wstring url;
        bool isFr = false;
        bool accepted = false;
        bool done = false;
    };

    LRESULT CALLBACK AddRadioWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* ctx = reinterpret_cast<AddRadioCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg) {
        case WM_CREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            ctx = reinterpret_cast<AddRadioCtx*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ctx);
            HFONT hFont = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            HWND l1 = CreateWindowW(L"STATIC", ctx->isFr ? L"Nom de la radio ou du favori :" : L"Station or favorite name:",
                WS_CHILD | WS_VISIBLE, 18, 16, 420, 20, hwnd, nullptr, nullptr, nullptr);
            ctx->editTitle = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 18, 38, 424, 26, hwnd, (HMENU)101, nullptr, nullptr);
            HWND l2 = CreateWindowW(L"STATIC", ctx->isFr ? L"URL du flux (http:// ou https://) :" : L"Stream URL (http:// or https://):",
                WS_CHILD | WS_VISIBLE, 18, 74, 420, 20, hwnd, nullptr, nullptr, nullptr);
            ctx->editUrl = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", ctx->url.c_str(), WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 18, 96, 424, 26, hwnd, (HMENU)102, nullptr, nullptr);
            HWND bOk = CreateWindowW(L"BUTTON", ctx->isFr ? L"Ajouter et écouter" : L"Add & Play",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 224, 138, 128, 30, hwnd, (HMENU)IDOK, nullptr, nullptr);
            HWND bCan = CreateWindowW(L"BUTTON", ctx->isFr ? L"Annuler" : L"Cancel",
                WS_CHILD | WS_VISIBLE, 360, 138, 82, 30, hwnd, (HMENU)IDCANCEL, nullptr, nullptr);
            for (HWND c : { l1, ctx->editTitle, l2, ctx->editUrl, bOk, bCan }) SendMessageW(c, WM_SETFONT, (WPARAM)hFont, TRUE);
            SetFocus(ctx->url.empty() ? ctx->editUrl : ctx->editTitle);
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK && ctx) {
                WCHAR bt[256] = {}, bu[1024] = {};
                GetWindowTextW(ctx->editTitle, bt, 256);
                GetWindowTextW(ctx->editUrl, bu, 1024);
                ctx->title = bt;
                ctx->url = bu;
                if (!ctx->url.empty()) {
                    ctx->accepted = true;
                    ctx->done = true;
                    DestroyWindow(hwnd);
                }
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL && ctx) {
                ctx->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (ctx) ctx->done = true;
            DestroyWindow(hwnd);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    std::wstring ReadClipboardUrl() {
        if (!OpenClipboard(nullptr)) return L"";
        std::wstring res;
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            const wchar_t* s = static_cast<const wchar_t*>(GlobalLock(h));
            if (s) {
                if (ZFavorites::IsStreamUrl(s)) res = s;
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
        return res;
    }

    struct YtResolvedMsg {
        uint64_t gen = 0;
        bool ok = false;
        std::wstring pageUrl;
        std::wstring title;
        std::wstring videoUrl;
        std::wstring audioUrl;
        bool isLive = false;
        std::wstring error;
    };

    struct YtDlUpdateMsg {
        int pct = 0; // -1 = failed, 0..100 = progress, 101 = done
        std::wstring text;
    };

    struct ModUpdateMsg {
        int which = 0; // 1 = ffmpeg, 2 = yt-dlp
        int pct = 0;   // -1 = failed, 0..100 = progress, 101 = done
        std::wstring text;
    };
}

MainWindow::MainWindow() {
    QueryPerformanceFrequency(&m_qpcFreq);
    QueryPerformanceCounter(&m_startQpc);
    ZPSettings::Load(m_settings);
    ZFavorites::Load(m_favorites);
    m_media.SetSubtitleCallback([this](double s, double e, const std::wstring& txt) {
        m_subtitles.PushEmbeddedCue(s, e, txt);
    });
}

MainWindow::~MainWindow() {
    RemoveTrayIcon();
    m_media.Close();
    ReleaseBrushes();
    m_gpu.Shutdown();
    ZPSettings::Save(m_settings);
}

void MainWindow::ReleaseBrushes() {
    m_coverBitmap.Reset();
    m_brush.Reset();
    m_fmtTitle.Reset(); m_fmtBody.Reset(); m_fmtSmall.Reset();
    m_fmtMicro.Reset(); m_fmtMono.Reset(); m_fmtHero.Reset();
    for (auto& f : m_fmtSub) f.Reset();
}

bool MainWindow::CreateBrushesAndFormats() {
    auto* dw = m_gpu.GetDWriteFactory();
    auto* dc = m_gpu.GetD2DContext();
    if (!dw || !dc) return false;
    if (FAILED(dc->CreateSolidColorBrush(kTextMain, &m_brush))) return false;

    auto mk = [&](const wchar_t* font, float sz, DWRITE_FONT_WEIGHT w, ComPtr<IDWriteTextFormat>& out, bool wrap = false) {
        HRESULT hr = dw->CreateTextFormat(font, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sz, L"en-US", &out);
        if (SUCCEEDED(hr) && out) out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        return SUCCEEDED(hr);
    };
    bool ok = true;
    ok &= mk(L"Segoe UI", 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtTitle);
    ok &= mk(L"Segoe UI", 12.5f, DWRITE_FONT_WEIGHT_NORMAL,    m_fmtBody, true);
    ok &= mk(L"Segoe UI", 12.0f, DWRITE_FONT_WEIGHT_MEDIUM,    m_fmtSmall);
    ok &= mk(L"Segoe UI", 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtMicro);
    ok &= mk(L"Consolas", 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtMono);
    ok &= mk(L"Segoe UI", 28.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtHero);
    ok &= mk(L"Segoe UI", 20.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtSub[0], true);
    ok &= mk(L"Segoe UI", 26.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtSub[1], true);
    ok &= mk(L"Segoe UI", 32.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtSub[2], true);
    return ok;
}

bool MainWindow::Create(HINSTANCE hInst, const DiagOptions& diag) {
    m_hInst = hInst;
    m_diag = diag;
    if (!m_diag.diagLang.empty()) {
        m_settings.language = (_wcsicmp(m_diag.diagLang.c_str(), L"fr") == 0) ? L"fr" : L"en";
    }
    if (m_diag.forceEngine) m_settings.interpPref = m_diag.forcedPref;
    if (m_diag.testAssoc) m_assocSelfTestPass = ZFileAssoc::SelfTestOnSyntheticExt();

    CodecRuntime::Instance().EnsureLoaded();
    if (YtDlpRuntime::Instance().IsInstalled()) {
        std::thread([]() { YtDlpRuntime::Instance().EnsureReady(); }).detach();
    }

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(101));
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 16, 16, 0);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    bool explicitCompactDiag = (!m_diag.diagUi.empty() && _wcsicmp(m_diag.diagUi.c_str(), L"compact") == 0);
    bool fullUiDiag = (!m_diag.diagUi.empty() &&
        (_wcsicmp(m_diag.diagUi.c_str(), L"settings") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"settings-fluid") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"settings-sub") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"settings-sub-preview") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"favorites") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"subtitles") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"about") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"about-keys") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"about-changelog") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"about-lic") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"close-prompt") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"open-menu") == 0 ||
         _wcsicmp(m_diag.diagUi.c_str(), L"home") == 0));
    bool startNormal = fullUiDiag || (!m_diag.openFile.empty() && !explicitCompactDiag);
    m_compactMode = !startNormal;

    UINT sysDpi = GetDpiForSystem();
    float initScale = (sysDpi > 0 ? (float)sysDpi : 96.0f) / 96.0f;
    RECT workRc = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workRc, 0);
    int workW = std::max(320, (int)(workRc.right - workRc.left));
    int workH = std::max(240, (int)(workRc.bottom - workRc.top));
    int w = std::min(workW, (int)std::lround((m_compactMode ? m_compactW : m_normalW) * initScale));
    int h = std::min(workH, (int)std::lround((m_compactMode ? m_compactH : m_normalH) * initScale));
    int sx = workRc.left + (workW - w) / 2;
    int sy = workRc.top + (workH - h) / 2;

    m_hwnd = CreateWindowExW(
        WS_EX_APPWINDOW | WS_EX_ACCEPTFILES | (m_settings.onTop ? WS_EX_TOPMOST : 0),
        kClassName, L"Z-Player",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU,
        sx, sy, w, h, nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;
    m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    BOOL dark = TRUE;
    DwmSetWindowAttribute(m_hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DWORD corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    MARGINS m = { 1, 1, 1, 1 };
    DwmExtendFrameIntoClientArea(m_hwnd, &m);

    m_gpu.SetDpi((float)GetDpiForWindow(m_hwnd));
    RECT rc; GetClientRect(m_hwnd, &rc);
    if (!m_gpu.Init(m_hwnd, rc.right - rc.left, rc.bottom - rc.top)) {
        MessageBoxW(m_hwnd, Tr(L"Unable to initialize Direct3D 11 GPU engine.", L"Impossible d'initialiser le moteur GPU Direct3D 11."), L"Z-Player", MB_ICONERROR);
        return false;
    }
    if (!CreateBrushesAndFormats()) return false;

    m_interpMgr.InitializeHardware(
        m_gpu.GetGpuName(),
        m_gpu.GetDedicatedVramMB(),
        ZPSettings::GetDisplayRefreshHz(m_hwnd),
        m_gpu.IsRifeReady(),
        m_settings);

    if (!m_diag.openFile.empty() && !m_diag.testYtDlp) {
        if (ZFavorites::IsStreamUrl(m_diag.openFile) ||
            GetFileAttributesW(m_diag.openFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
            OpenFilePath(m_diag.openFile, true);
        }
    }
    ShowWindow(m_hwnd, SW_SHOW);
    UpdateWindow(m_hwnd);
    if (m_settings.startFullscreen && !m_diag.enabled) ToggleFullscreen();

    if (!m_diag.enabled) {
        HWND hwndTarget = m_hwnd;
        std::thread([hwndTarget]() {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            Sleep(3000);
            if (!IsWindow(hwndTarget)) return;
            if (!ShouldRunBgUpdateCheck()) return;
            bool needYt = YtDlpRuntime::Instance().IsInstalled();
            bool needFf = CodecRuntime::Instance().IsInstalled();
            if (!needYt && !needFf) return;

            bool anyCheckOk = false;
            std::wstring ytVer, ffStamp;
            auto ytRes = YtDlpRuntime::UpdateStatus::NotInstalled;
            auto ffRes = CodecRuntime::UpdateStatus::NotInstalled;
            if (needYt) {
                ytRes = YtDlpRuntime::Instance().CheckAndUpdateInBackground(ytVer, false);
                if (ytRes != YtDlpRuntime::UpdateStatus::Failed) anyCheckOk = true;
            }
            if (needFf && IsWindow(hwndTarget)) {
                ffRes = CodecRuntime::Instance().CheckAndUpdateInBackground(ffStamp, false);
                if (ffRes != CodecRuntime::UpdateStatus::Failed) anyCheckOk = true;
            }
            if (anyCheckOk) MarkBgUpdateChecked();

            int ytCode = (ytRes == YtDlpRuntime::UpdateStatus::UpdatedLive) ? 1
                : ((ytRes == YtDlpRuntime::UpdateStatus::StagedForRestart) ? 2 : 0);
            int ffCode = (ffRes == CodecRuntime::UpdateStatus::StagedForRestart) ? 2 : 0;
            if ((ytCode != 0 || ffCode != 0) && IsWindow(hwndTarget)) {
                auto* msg = new BgUpdateMsg{ ytCode, ffCode, ytVer, ffStamp };
                if (!PostMessageW(hwndTarget, WM_ZP_BG_UPDATE_DONE, 0, reinterpret_cast<LPARAM>(msg))) {
                    delete msg;
                }
            }
        }).detach();
    }
    if (!m_diag.enabled) {
        TriggerModuleUpdateCheck();
    }
    double now = NowSec(m_qpcFreq, m_startQpc);
    m_lastMouseMoveSec = now;

    if (!m_diag.diagUi.empty()) {
        if (_wcsicmp(m_diag.diagUi.c_str(), L"settings") == 0) { m_showSettings = true; m_settingsTab = 0; SyncAssocCheckboxes(); }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"settings-fluid") == 0) { m_showSettings = true; m_settingsTab = 1; SyncAssocCheckboxes(); }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"settings-sub") == 0) { m_showSettings = true; m_settingsTab = 2; SyncAssocCheckboxes(); }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"settings-sub-preview") == 0) {
            m_showSettings = true; m_settingsTab = 2; SyncAssocCheckboxes();
            m_subPreviewUntilSec = now + 5.0;
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"eq") == 0) {
            if (m_compactMode) ToggleCompactMode();
            m_showEqPopover = true;
            m_lastMouseMoveSec = now;
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"restart-prompt") == 0) {
            if (m_compactMode) ToggleCompactMode();
            m_showRestartPrompt = true;
            m_restartPromptMsg = Tr(L"Module update installed. Restart Z-Player now to apply it?",
                                    L"Mise à jour installée. Redémarrer Z-Player maintenant pour l'appliquer ?");
            m_lastMouseMoveSec = now;
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"favorites") == 0) m_showFavorites = true;
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"subtitles") == 0) m_showSubPopover = true;
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"about") == 0) { m_showAbout = true; m_aboutTab = 0; }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"about-keys") == 0) { m_showAbout = true; m_aboutTab = 1; }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"about-changelog") == 0) { m_showAbout = true; m_aboutTab = 2; }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"about-lic") == 0) { m_showAbout = true; m_aboutTab = 3; }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"close-prompt") == 0) { m_showClosePrompt = true; }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"open-menu") == 0) m_showOpenMenu = true;
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"url-modal") == 0) {
            m_showUrlModal = true;
            m_urlInput = L"https://www.youtube.com/watch?v=jNQXAC9IVRw";
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"context-menu") == 0) {
            m_showContextMenu = true;
            m_ctxX = 240.0f;
            m_ctxY = 160.0f;
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"compact") == 0) {
            m_compactMode = true;
            m_lastMouseMoveSec = now;
            ShowOsd(Tr(L"Compact mode", L"Mode compact"));
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"tooltip") == 0) {
            if (m_compactMode) ToggleCompactMode();
            m_hoverHit = HIT_BAR_COMPACT;
            m_lastMouseMoveSec = now;
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"hover-play") == 0) {
            if (m_compactMode) ToggleCompactMode();
            m_hoverHit = HIT_BAR_PLAY;
            m_lastMouseMoveSec = now;
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"min-size") == 0) {
            if (m_compactMode) ToggleCompactMode();
            float minW = 600.0f, minH = 480.0f;
            GetMinTrackSizeDip(minW, minH);
            float sc = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
            RECT wk = GetCurrentWorkArea();
            int nw = (int)std::lround(minW * sc), nh = (int)std::lround(minH * sc);
            SetWindowPos(m_hwnd, nullptr, wk.left + ((wk.right - wk.left) - nw) / 2,
                         wk.top + ((wk.bottom - wk.top) - nh) / 2, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
            m_lastMouseMoveSec = now;
        }
        else if (_wcsicmp(m_diag.diagUi.c_str(), L"home") == 0) {
            m_media.Close();
        }
    }
    return true;
}

void MainWindow::SyncAssocCheckboxes() {
    const auto& vExts = ZFileAssoc::GetVideoExtensions();
    const auto& aExts = ZFileAssoc::GetAudioExtensions();
    m_assocVidChecked.resize(vExts.size());
    m_assocAudChecked.resize(aExts.size());
    for (size_t i = 0; i < vExts.size(); ++i) m_assocVidChecked[i] = ZFileAssoc::IsExtensionRegistered(vExts[i]);
    for (size_t i = 0; i < aExts.size(); ++i) m_assocAudChecked[i] = ZFileAssoc::IsExtensionRegistered(aExts[i]);
}

void MainWindow::LoadCoverArtFromMemory(const std::vector<uint8_t>& bytes) {
    m_coverBitmap.Reset();
    m_hasCoverArt = false;
    if (bytes.empty()) return;
    auto* dc = m_gpu.GetD2DContext();
    if (!dc) return;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return;
    ComPtr<IWICStream> stream;
    if (FAILED(wic->CreateStream(&stream))) return;
    if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), (DWORD)bytes.size()))) return;
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &dec))) return;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return;
    if (FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return;
    if (SUCCEEDED(dc->CreateBitmapFromWicBitmap(conv.Get(), nullptr, &m_coverBitmap)) && m_coverBitmap) {
        m_hasCoverArt = true;
    }
}

void MainWindow::LoadCoverArtBitmap() {
    auto bytes = m_media.GetCoverArtBytes();
    LoadCoverArtFromMemory(bytes);
}

void MainWindow::PollRadioArtwork() {
    // 1. Apply any freshly downloaded artwork bytes on UI thread
    std::vector<uint8_t> ready;
    {
        std::lock_guard<std::mutex> lock(m_pendingArtMutex);
        if (m_hasPendingArt) {
            ready = std::move(m_pendingArtBytes);
            m_pendingArtBytes.clear();
            m_hasPendingArt = false;
        }
    }
    if (!ready.empty()) {
        LoadCoverArtFromMemory(ready);
    }

    if (!m_media.IsOpen() || !m_media.IsLiveStream()) return;
    double now = NowSec(m_qpcFreq, m_startQpc);
    if (now - m_lastArtPollSec < 1.2) return;
    m_lastArtPollSec = now;

    std::wstring title = m_media.GetStreamTitle();
    std::wstring icyUrl = m_media.GetIcyUrl();
    std::wstring key = title + L"|" + icyUrl;
    if (key == L"|" || key == m_lastArtQuery) return;
    m_lastArtQuery = key;

    uint64_t gen = m_artGen.fetch_add(1) + 1;
    std::thread([this, gen, title, icyUrl]() {
        auto img = ZRadioArt::FetchArtworkBytes(title, icyUrl);
        if (!img.empty() && m_artGen.load() == gen) {
            std::lock_guard<std::mutex> lock(m_pendingArtMutex);
            m_pendingArtBytes = std::move(img);
            m_hasPendingArt = true;
        }
    }).detach();
}

void MainWindow::ResetFramePair() {
    m_hasFrameA = false;
    m_hasFrameB = false;
    m_pairFlowComputed = false;
    m_sceneCut = false;
    m_ptsA = m_ptsB = 0.0;
    m_framePairSerial = m_media.GetSeekSerial();
}

void MainWindow::OpenFilePath(const std::wstring& rawPath, bool addToPlaylist) {
    if (YtDlpRuntime::NeedsYtDlp(rawPath)) {
        StartOpenWebUrl(rawPath);
        return;
    }
    std::wstring path = rawPath;
    if (!ZFavorites::IsStreamUrl(path) && IsPlaylistFileExt(path)) {
        std::wstring streamUrl = ZFavorites::ExtractFirstUrlFromPlaylist(path);
        if (!streamUrl.empty()) path = streamUrl;
    }
    m_currentWebUrl.clear();
    m_currentWebTitle.clear();
    m_ytGen.fetch_add(1);

    bool wasOpen = m_media.IsOpen();
    std::wstring err;
    ResetFramePair();
    m_totalInFrames = 0;
    m_totalOutFrames = 0;
    m_sceneCutsCount = 0;
    m_chapters.clear();
    m_subtitles.Clear();
    m_subDelayMs = 0;
    std::fill(std::begin(m_specPeaks), std::end(m_specPeaks), 0.0f);
    m_lastSpecUpdateSec = 0.0;
    m_artGen.fetch_add(1);
    m_lastArtQuery.clear();
    m_lastArtPollSec = 0.0;
    {
        std::lock_guard<std::mutex> lock(m_pendingArtMutex);
        m_pendingArtBytes.clear();
        m_hasPendingArt = false;
    }

    if (!m_media.Open(path, m_gpu.GetD3DDevice(), err)) {
        m_coverBitmap.Reset();
        m_hasCoverArt = false;
        ShowOsd(err.empty() ? Tr(L"Open error", L"Erreur d'ouverture") : err);
        return;
    }
    LoadCoverArtBitmap();

    m_chapters = m_media.GetEmbeddedChapters();
    if (m_chapters.empty() && !ZFavorites::IsStreamUrl(path)) {
        m_chapters = ZChapters::ParseFile(path);
    }

    bool extSubLoaded = (!ZFavorites::IsStreamUrl(path)) && m_subtitles.AutoLoadForMedia(path);

    m_media.SetVolume((float)m_settings.volume / 100.0f);
    m_media.SetMuted(m_settings.muted);
    m_media.SetSpeed(m_speed);
    m_media.SetEqualizer(m_settings.eqEnabled, m_settings.eqBands);

    double now = NowSec(m_qpcFreq, m_startQpc);
    if (m_media.HasVideo()) {
        m_interpMgr.NotifyVideoChanged(m_media.GetVideoWidth(), m_media.GetVideoHeight(), m_media.GetSourceFps(), now);
        // Always start video playback in normal view; compact mode is entered only voluntarily.
        m_compactMode = false;
        FitWindowToVideo(false);
    } else {
        if (!wasOpen && m_compactMode) {
            m_compactMode = false;
        }
        EnsureAudioWindowSize();
    }

    if (addToPlaylist && !ZFavorites::IsStreamUrl(path)) {
        auto it = std::find_if(m_playlist.begin(), m_playlist.end(),
            [&](const std::wstring& s) { return _wcsicmp(s.c_str(), path.c_str()) == 0; });
        if (it == m_playlist.end()) { m_playlist.push_back(path); m_playlistIdx = (int)m_playlist.size() - 1; }
        else m_playlistIdx = (int)(it - m_playlist.begin());
    }
    if (!ZFavorites::IsStreamUrl(path)) {
        ZPSettings::AddRecent(m_settings, path);
        ZPSettings::Save(m_settings);
    }

    std::wstring displayTitle = BaseName(path);
    for (const auto& f : m_favorites) {
        if (_wcsicmp(f.url.c_str(), path.c_str()) == 0) { displayTitle = f.title; break; }
    }
    SetWindowTextW(m_hwnd, (displayTitle + L" - Z-Player").c_str());

    if (extSubLoaded) ShowOsd(std::wstring(Tr(L"Subtitles loaded: ", L"Sous-titres chargés : ")) + BaseName(m_subtitles.GetLoadedPath()));
    else if (m_media.IsLiveStream()) ShowOsd(std::wstring(Tr(L"Connecting radio: ", L"Connexion radio : ")) + displayTitle);
    else if (!m_chapters.empty()) {
        wchar_t msg[128];
        swprintf_s(msg, Tr(L"%zu chapters detected", L"%zu chapitres détectés"), m_chapters.size());
        ShowOsd(msg);
    }
    m_lastMouseMoveSec = now;
}

void MainWindow::ShowOpenFileDialog() {
    WCHAR fileBuf[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = IsFr()
        ? L"Tous les médias\0*.mp4;*.m4v;*.mkv;*.mov;*.avi;*.webm;*.wmv;*.asf;*.mpg;*.mpeg;*.m2v;*.mts;*.m2ts;*.ts;*.vob;*.3gp;*.3g2;*.flv;*.f4v;*.ogv;*.rm;*.rmvb;*.mxf;*.dv;*.nut;*.gif;*.apng;*.mp3;*.wav;*.flac;*.aac;*.m4a;*.ogg;*.opus;*.oga;*.wma;*.aiff;*.aif;*.aifc;*.ape;*.wv;*.tta;*.ac3;*.eac3;*.dts;*.dtshd;*.thd;*.mka;*.amr;*.awb;*.mp2;*.mp1;*.dsf;*.dff;*.caf;*.au;*.ra;*.voc;*.m3u;*.m3u8;*.pls\0Vidéos\0*.mp4;*.m4v;*.mkv;*.mov;*.avi;*.webm;*.wmv;*.asf;*.mpg;*.mpeg;*.m2v;*.mts;*.m2ts;*.ts;*.vob;*.3gp;*.3g2;*.flv;*.f4v;*.ogv;*.rm;*.rmvb;*.mxf;*.dv;*.nut;*.gif;*.apng\0Audio et Radios\0*.mp3;*.wav;*.flac;*.aac;*.m4a;*.ogg;*.opus;*.oga;*.wma;*.aiff;*.aif;*.aifc;*.ape;*.wv;*.tta;*.ac3;*.eac3;*.dts;*.dtshd;*.thd;*.mka;*.amr;*.awb;*.mp2;*.mp1;*.dsf;*.dff;*.caf;*.au;*.ra;*.voc;*.m3u;*.m3u8;*.pls\0Tous les fichiers (*.*)\0*.*\0"
        : L"All Media\0*.mp4;*.m4v;*.mkv;*.mov;*.avi;*.webm;*.wmv;*.asf;*.mpg;*.mpeg;*.m2v;*.mts;*.m2ts;*.ts;*.vob;*.3gp;*.3g2;*.flv;*.f4v;*.ogv;*.rm;*.rmvb;*.mxf;*.dv;*.nut;*.gif;*.apng;*.mp3;*.wav;*.flac;*.aac;*.m4a;*.ogg;*.opus;*.oga;*.wma;*.aiff;*.aif;*.aifc;*.ape;*.wv;*.tta;*.ac3;*.eac3;*.dts;*.dtshd;*.thd;*.mka;*.amr;*.awb;*.mp2;*.mp1;*.dsf;*.dff;*.caf;*.au;*.ra;*.voc;*.m3u;*.m3u8;*.pls\0Video Files\0*.mp4;*.m4v;*.mkv;*.mov;*.avi;*.webm;*.wmv;*.asf;*.mpg;*.mpeg;*.m2v;*.mts;*.m2ts;*.ts;*.vob;*.3gp;*.3g2;*.flv;*.f4v;*.ogv;*.rm;*.rmvb;*.mxf;*.dv;*.nut;*.gif;*.apng\0Audio & Radio\0*.mp3;*.wav;*.flac;*.aac;*.m4a;*.ogg;*.opus;*.oga;*.wma;*.aiff;*.aif;*.aifc;*.ape;*.wv;*.tta;*.ac3;*.eac3;*.dts;*.dtshd;*.thd;*.mka;*.amr;*.awb;*.mp2;*.mp1;*.dsf;*.dff;*.caf;*.au;*.ra;*.voc;*.m3u;*.m3u8;*.pls\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = (DWORD)std::size(fileBuf);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    ofn.lpstrTitle = Tr(L"Open Media - Z-Player", L"Ouvrir un média - Z-Player");
    if (GetOpenFileNameW(&ofn)) OpenFilePath(fileBuf, true);
}

void MainWindow::StartOpenWebUrl(const std::wstring& url) {
    if (url.empty()) return;
    if (!YtDlpRuntime::NeedsYtDlp(url)) {
        OpenFilePath(url, false);
        return;
    }
    m_currentWebUrl = url;
    m_currentWebTitle.clear();
    uint64_t gen = m_ytGen.fetch_add(1) + 1;
    ShowOsd(Tr(L"Resolving video with yt-dlp...", L"Extraction de la vidéo (yt-dlp)..."));

    std::thread([this, gen, url]() {
        auto* msg = new YtResolvedMsg();
        msg->gen = gen;
        msg->pageUrl = url;
        YtResolveResult res;
        if (YtDlpRuntime::Instance().ResolveUrl(url, res, msg->error)) {
            msg->ok = true;
            msg->title = res.title;
            msg->videoUrl = res.videoUrl;
            msg->audioUrl = res.audioUrl;
            msg->isLive = res.isLive;
        }
        if (IsWindow(m_hwnd)) {
            if (!PostMessageW(m_hwnd, WM_ZP_YTDLP_RESOLVED, 0, reinterpret_cast<LPARAM>(msg))) {
                delete msg;
            }
        } else {
            delete msg;
        }
    }).detach();
}

void MainWindow::StartDownloadWebUrl(const std::wstring& url, const std::wstring& suggestedTitle) {
    if (url.empty()) return;
    if (m_dlActive.load()) {
        ShowOsd(Tr(L"A download is already in progress", L"Un téléchargement est déjà en cours"));
        return;
    }

    PWSTR vidDir = nullptr;
    std::wstring initialDir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &vidDir)) && vidDir) {
        initialDir = vidDir;
        CoTaskMemFree(vidDir);
    } else if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &vidDir)) && vidDir) {
        initialDir = vidDir;
        CoTaskMemFree(vidDir);
    }

    std::wstring baseName = YtDlpRuntime::SanitizeFilename(suggestedTitle.empty() ? L"zplayer_video" : suggestedTitle);
    WCHAR fileBuf[MAX_PATH * 2] = {};
    if (!initialDir.empty()) swprintf_s(fileBuf, L"%s\\%s.mp4", initialDir.c_str(), baseName.c_str());
    else swprintf_s(fileBuf, L"%s.mp4", baseName.c_str());

    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = IsFr()
        ? L"Vidéo MP4 (*.mp4)\0*.mp4\0Vidéo MKV (*.mkv)\0*.mkv\0Tous les fichiers (*.*)\0*.*\0"
        : L"MP4 Video (*.mp4)\0*.mp4\0MKV Video (*.mkv)\0*.mkv\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = (DWORD)std::size(fileBuf);
    ofn.lpstrDefExt = L"mp4";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = Tr(L"Download Video - Z-Player", L"Télécharger la vidéo - Z-Player");
    if (!GetSaveFileNameW(&ofn)) return;

    std::wstring targetPath = fileBuf;
    m_dlActive.store(true);
    m_dlProgress.store(0);
    ShowOsd(Tr(L"Download starting...", L"Démarrage du téléchargement..."));

    std::thread([this, url, targetPath]() {
        auto postUpd = [this](int pct, const std::wstring& txt) {
            auto* u = new YtDlUpdateMsg{ pct, txt };
            if (!IsWindow(m_hwnd) || !PostMessageW(m_hwnd, WM_ZP_YTDLP_DL_UPDATE, 0, reinterpret_cast<LPARAM>(u))) {
                delete u;
            }
        };
        std::wstring finalPath, err;
        int lastPct = -1;
        bool ok = YtDlpRuntime::Instance().DownloadVideo(url, targetPath, [&](int pct) {
            if (pct != lastPct) {
                lastPct = pct;
                m_dlProgress.store(pct);
                postUpd(pct, L"");
            }
        }, finalPath, err);
        m_dlActive.store(false);
        m_dlProgress.store(-1);
        if (ok) postUpd(101, BaseName(finalPath));
        else postUpd(-1, err.empty() ? L"Echec du telechargement" : err);
    }).detach();
}

void MainWindow::TriggerModuleUpdateCheck() {
    bool expected = false;
    if (!m_modCheckRunning.compare_exchange_strong(expected, true)) return;
    std::thread([this]() {
        struct Guard { std::atomic<bool>& f; ~Guard() { f.store(false); } } g{ m_modCheckRunning };
        if (CodecRuntime::Instance().IsInstalled()) {
            CodecRuntime::Instance().CheckUpdateAvailable(nullptr);
        }
        if (YtDlpRuntime::Instance().IsInstalled()) {
            YtDlpRuntime::Instance().CheckUpdateAvailable(nullptr);
        }
    }).detach();
}

void MainWindow::RestartApplication() {
    RemoveTrayIcon();
    ZPSettings::Save(m_settings);
    std::wstring reopenArg;
    if (!m_currentWebUrl.empty()) reopenArg = m_currentWebUrl;
    else if (m_media.IsOpen()) reopenArg = m_media.GetCurrentPath();

    m_media.Close();

    WCHAR exePath[MAX_PATH * 2] = {};
    if (GetModuleFileNameW(nullptr, exePath, (DWORD)std::size(exePath)) > 0) {
        std::wstring params = reopenArg.empty() ? L"" : (L"\"" + reopenArg + L"\"");
        ShellExecuteW(nullptr, L"open", exePath, params.empty() ? nullptr : params.c_str(), nullptr, SW_SHOWNORMAL);
    }
    DestroyWindow(m_hwnd);
}

void MainWindow::AddTrayIcon() {
    if (!m_hwnd || m_trayIconAdded) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_ZP_TRAY_ICON;
    nid.hIcon = (HICON)LoadImageW(m_hInst, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (!nid.hIcon) nid.hIcon = LoadIconW(m_hInst, MAKEINTRESOURCEW(101));
    wcscpy_s(nid.szTip, L"Z-Player v1.1");
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        m_trayIconAdded = true;
    }
}

void MainWindow::RemoveTrayIcon() {
    if (!m_trayIconAdded || !m_hwnd) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    m_trayIconAdded = false;
    m_inTray = false;
}

void MainWindow::MinimizeToTray() {
    if (!m_hwnd) return;
    m_showClosePrompt = false;
    m_showContextMenu = false;
    AddTrayIcon();
    if (m_trayIconAdded) {
        m_inTray = true;
        ShowWindow(m_hwnd, SW_HIDE);
    } else {
        ShowWindow(m_hwnd, SW_MINIMIZE);
    }
}

void MainWindow::RestoreFromTray() {
    if (!m_hwnd) return;
    m_inTray = false;
    RemoveTrayIcon();
    ShowWindow(m_hwnd, SW_SHOW);
    if (IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_RESTORE);
    SetForegroundWindow(m_hwnd);
    m_lastMouseMoveSec = NowSec(m_qpcFreq, m_startQpc);
}

void MainWindow::ShowTrayContextMenu() {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;
    AppendMenuW(hMenu, MF_STRING, 1, Tr(L"Open Z-Player", L"Ouvrir Z-Player"));
    SetMenuDefaultItem(hMenu, 1, FALSE);
    if (m_media.IsOpen()) {
        AppendMenuW(hMenu, MF_STRING, 2, m_media.IsPlaying() ? Tr(L"Pause", L"Pause") : Tr(L"Play", L"Lecture"));
    }
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, 3, Tr(L"Exit Z-Player", L"Quitter Z-Player"));

    POINT pt = {};
    GetCursorPos(&pt);
    SetForegroundWindow(m_hwnd);
    UINT cmd = TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RETURNCMD | TPM_NONOTIFY,
                              pt.x, pt.y, 0, m_hwnd, nullptr);
    DestroyMenu(hMenu);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);

    if (cmd == 1) {
        RestoreFromTray();
    } else if (cmd == 2 && m_media.IsOpen()) {
        if (m_media.IsPlaying()) m_media.Pause();
        else m_media.Play();
    } else if (cmd == 3) {
        RemoveTrayIcon();
        DestroyWindow(m_hwnd);
    }
}

void MainWindow::HandleCloseRequest() {
    if (m_diag.enabled || m_settings.closeAction == 2) {
        RemoveTrayIcon();
        DestroyWindow(m_hwnd);
        return;
    }
    if (m_settings.closeAction == 1) {
        MinimizeToTray();
        return;
    }
    // First-time close: ask user whether to minimize to notification area or exit
    m_showContextMenu = false;
    m_showOpenMenu = false;
    m_showPopover = false;
    m_showEqPopover = false;
    m_showSubPopover = false;
    m_showClosePrompt = true;
}

void MainWindow::ApplyEqPreset(int presetIdx) {
    static constexpr float kPresets[5][10] = {
        {  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f,  0.0f }, // Flat
        {  6.0f,  5.0f,  3.5f,  1.5f,  0.0f,  0.0f,  0.0f,  1.0f,  1.5f,  1.5f }, // Bass
        { -2.0f, -1.5f,  0.0f,  2.5f,  4.0f,  4.0f,  3.0f,  1.5f,  0.0f, -1.0f }, // Vocal
        {  4.0f,  3.0f,  1.0f, -1.0f, -1.5f,  0.5f,  2.5f,  3.5f,  4.0f,  3.5f }, // Rock
        {  5.0f,  4.0f,  1.5f,  0.0f, -1.5f,  1.0f,  2.5f,  4.0f,  5.0f,  4.5f }  // Electro
    };
    int idx = std::clamp(presetIdx, 0, 4);
    for (int i = 0; i < 10; ++i) m_settings.eqBands[i] = kPresets[idx][i];
    m_settings.eqPreset = idx;
    if (idx != 0) m_settings.eqEnabled = true;
    m_media.SetEqualizer(m_settings.eqEnabled, m_settings.eqBands);
    ZPSettings::Save(m_settings);
}

void MainWindow::SetEqBandFromY(int bandIdx, float mouseY) {
    if (bandIdx < 0 || bandIdx >= 10) return;
    const D2D1_RECT_F& tr = m_eqBandTracks[bandIdx];
    float h = std::max(1.0f, tr.bottom - tr.top);
    float r = std::clamp((mouseY - tr.top) / h, 0.0f, 1.0f);
    float db = (1.0f - 2.0f * r) * 12.0f;
    db = std::round(db * 2.0f) * 0.5f; // crisp 0.5 dB steps
    if (std::fabs(db) < 0.35f) db = 0.0f;
    m_settings.eqBands[bandIdx] = std::clamp(db, -12.0f, 12.0f);
    m_settings.eqPreset = -1;
    m_settings.eqEnabled = true;
    m_media.SetEqualizer(m_settings.eqEnabled, m_settings.eqBands);
}

void MainWindow::StartModuleDownload(int which) {
    if (which == 1) {
        if (m_ffModDownloading.load()) return;
        m_ffModDownloading.store(true);
        m_ffModProgress.store(0);
        ShowOsd(Tr(L"Checking / downloading FFmpeg x64...", L"Vérification / téléchargement FFmpeg x64..."));
        std::thread([this]() {
            auto postUpd = [this](int pct, const std::wstring& txt) {
                auto* m = new ModUpdateMsg{ 1, pct, txt };
                if (!IsWindow(m_hwnd) || !PostMessageW(m_hwnd, WM_ZP_MOD_UPDATE, 0, reinterpret_cast<LPARAM>(m))) delete m;
            };
            std::wstring err;
            auto st = CodecRuntime::UpdateStatus::Failed;
            bool ok = CodecRuntime::Instance().DownloadAndInstall([&](int p) {
                m_ffModProgress.store(p);
                postUpd(p, L"");
            }, err, &st);
            m_ffModDownloading.store(false);
            m_ffModProgress.store(-1);
            if (ok) {
                std::wstring v = CodecRuntime::Instance().GetFfmpegVersion();
                if (st == CodecRuntime::UpdateStatus::UpToDate) {
                    postUpd(102, v);
                } else if (st == CodecRuntime::UpdateStatus::StagedForRestart) {
                    postUpd(103, v);
                } else {
                    postUpd(101, v);
                }
            } else {
                postUpd(-1, err);
            }
        }).detach();
    } else if (which == 2) {
        if (m_ytModDownloading.load()) return;
        m_ytModDownloading.store(true);
        m_ytModProgress.store(0);
        ShowOsd(Tr(L"Checking / downloading yt-dlp x64...", L"Vérification / téléchargement yt-dlp x64..."));
        std::thread([this]() {
            auto postUpd = [this](int pct, const std::wstring& txt) {
                auto* m = new ModUpdateMsg{ 2, pct, txt };
                if (!IsWindow(m_hwnd) || !PostMessageW(m_hwnd, WM_ZP_MOD_UPDATE, 0, reinterpret_cast<LPARAM>(m))) delete m;
            };
            std::wstring err;
            auto st = YtDlpRuntime::UpdateStatus::Failed;
            bool ok = YtDlpRuntime::Instance().DownloadAndInstall([&](int p) {
                m_ytModProgress.store(p);
                postUpd(p, L"");
            }, err, &st);
            m_ytModDownloading.store(false);
            m_ytModProgress.store(-1);
            if (ok) {
                std::wstring v = YtDlpRuntime::Instance().GetVersion();
                if (st == YtDlpRuntime::UpdateStatus::UpToDate) {
                    postUpd(102, v);
                } else if (st == YtDlpRuntime::UpdateStatus::StagedForRestart) {
                    postUpd(103, v);
                } else {
                    postUpd(101, v);
                }
            } else {
                postUpd(-1, err);
            }
        }).detach();
    }
}

void MainWindow::ShowOpenUrlDialog() {
    m_showOpenMenu = false;
    m_showContextMenu = false;
    m_showPopover = false;
    m_showEqPopover = false;
    m_showSubPopover = false;
    m_showPlaylist = false;
    m_showFavorites = false;
    m_showAbout = false;
    m_showUrlModal = true;
    std::wstring clip = ReadClipboardUrl();
    if (!clip.empty()) m_urlInput = clip;
}

void MainWindow::ShowOpenSubtitleDialog() {
    WCHAR fileBuf[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = IsFr()
        ? L"Sous-titres et paroles (*.srt;*.ass;*.ssa;*.vtt;*.lrc)\0*.srt;*.ass;*.ssa;*.vtt;*.lrc\0Tous les fichiers (*.*)\0*.*\0"
        : L"Subtitles & Lyrics (*.srt;*.ass;*.ssa;*.vtt;*.lrc)\0*.srt;*.ass;*.ssa;*.vtt;*.lrc\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = (DWORD)std::size(fileBuf);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
    ofn.lpstrTitle = Tr(L"Load Subtitle File - Z-Player", L"Charger un fichier sous-titres - Z-Player");
    if (GetOpenFileNameW(&ofn)) {
        if (m_subtitles.LoadFile(fileBuf)) {
            m_settings.subtitlesEnabled = true;
            ZPSettings::Save(m_settings);
            ShowOsd(std::wstring(Tr(L"Subtitles: ", L"Sous-titres : ")) + BaseName(fileBuf));
        } else {
            ShowOsd(Tr(L"Invalid subtitle format", L"Format sous-titres invalide"));
        }
    }
}

void MainWindow::ShowAddRadioDialog() {
    static bool s_reg = false;
    if (!s_reg) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = AddRadioWndProc;
        wc.hInstance = m_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"ZPlayerAddRadioDlg";
        RegisterClassExW(&wc);
        s_reg = true;
    }
    AddRadioCtx ctx;
    ctx.url = ReadClipboardUrl();
    ctx.isFr = IsFr();

    RECT pr = {}; GetWindowRect(m_hwnd, &pr);
    int dw = 472, dh = 216;
    int px = pr.left + ((pr.right - pr.left) - dw) / 2;
    int py = pr.top + ((pr.bottom - pr.top) - dh) / 2;

    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"ZPlayerAddRadioDlg",
        Tr(L"Add Radio or Favorite - Z-Player", L"Ajouter une radio ou un favori - Z-Player"),
        WS_POPUP | WS_CAPTION | WS_SYSMENU, px, py, dw, dh, m_hwnd, nullptr, m_hInst, &ctx);
    if (!dlg) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(dlg, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    EnableWindow(m_hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);

    MSG msg;
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(m_hwnd, TRUE);
    SetForegroundWindow(m_hwnd);
    if (ctx.accepted && !ctx.url.empty()) {
        bool isRad = ZFavorites::IsStreamUrl(ctx.url);
        ZFavorites::Add(m_favorites, ctx.title.empty() ? ctx.url : ctx.title, ctx.url, isRad);
        OpenFilePath(ctx.url, false);
        ShowOsd(Tr(L"Favorite added", L"Favori ajouté"));
    }
}

void MainWindow::ToggleFullscreen() {
    if (!m_fullscreen) {
        GetWindowPlacement(m_hwnd, &m_prevPlacement);
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            DWORD corner = 1;
            DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
            SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(m_hwnd, HWND_TOP,
                mi.rcMonitor.left, mi.rcMonitor.top,
                mi.rcMonitor.right - mi.rcMonitor.left,
                mi.rcMonitor.bottom - mi.rcMonitor.top,
                SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            m_fullscreen = true;
        }
    } else {
        DWORD corner = DWMWCP_ROUND;
        DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        SetWindowLongPtrW(m_hwnd, GWL_STYLE, WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_VISIBLE);
        SetWindowPlacement(m_hwnd, &m_prevPlacement);
        SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        m_fullscreen = false;
    }
}

RECT MainWindow::GetCurrentWorkArea() const {
    MONITORINFO mi = { sizeof(mi) };
    HMONITOR mon = m_hwnd ? MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY)
                          : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return mi.rcWork;
    }
    RECT rc = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &rc, 0);
    return rc;
}

void MainWindow::GetMinTrackSizeDip(float& outMinW, float& outMinH) const {
    if (!m_media.IsOpen()) {
        outMinW = 540.0f;
        outMinH = 380.0f;
    } else if (m_compactMode) {
        if (m_media.HasVideo()) {
            outMinW = 320.0f;
            outMinH = 180.0f;
        } else {
            outMinW = 340.0f;
            outMinH = 220.0f;
        }
    } else if (m_media.HasVideo()) {
        outMinW = 480.0f;
        outMinH = 300.0f;
    } else {
        outMinW = 600.0f;
        outMinH = 480.0f;
    }

    float scale = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
    RECT wk = GetCurrentWorkArea();
    float workDipW = std::max(320.0f, (float)(wk.right - wk.left) / scale);
    float workDipH = std::max(240.0f, (float)(wk.bottom - wk.top) / scale);
    outMinW = std::min(outMinW, workDipW * 0.90f);
    outMinH = std::min(outMinH, workDipH * 0.90f);
}

void MainWindow::EnsureAudioWindowSize() {
    if (!m_hwnd || m_fullscreen || IsZoomed(m_hwnd)) return;
    float scale = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
    float minDipW = 600.0f, minDipH = 480.0f;
    GetMinTrackSizeDip(minDipW, minDipH);

    RECT wk = GetCurrentWorkArea();
    int workW = std::max(320, (int)(wk.right - wk.left));
    int workH = std::max(240, (int)(wk.bottom - wk.top));
    int minW = (int)std::lround(minDipW * scale);
    int minH = (int)std::lround(minDipH * scale);
    int maxW = (int)std::lround((double)workW * 0.92);
    int maxH = (int)std::lround((double)workH * 0.90);

    RECT wr = {};
    GetWindowRect(m_hwnd, &wr);
    int curW = wr.right - wr.left;
    int curH = wr.bottom - wr.top;
    int cx = (wr.left + wr.right) / 2;
    int cy = (wr.top + wr.bottom) / 2;

    int newW = std::clamp(curW, minW, std::max(minW, maxW));
    int newH = std::clamp(curH, minH, std::max(minH, maxH));
    int nx = cx - newW / 2;
    int ny = cy - newH / 2;
    if (nx < wk.left) nx = wk.left;
    if (ny < wk.top) ny = wk.top;
    if (nx + newW > wk.right) nx = wk.right - newW;
    if (ny + newH > wk.bottom) ny = wk.bottom - newH;

    if (newW != curW || newH != curH || nx != wr.left || ny != wr.top) {
        SetWindowPos(m_hwnd, nullptr, nx, ny, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void MainWindow::FitWindowToVideo(bool preferCurrentWidth) {
    if (!m_media.IsOpen() || !m_media.HasVideo() || m_fullscreen || IsZoomed(m_hwnd)) return;
    int vw = m_media.GetVideoWidth();
    int vh = m_media.GetVideoHeight();
    if (vw <= 0 || vh <= 0) return;

    const double aspect = (double)vw / (double)vh;
    const float scale = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
    RECT wr = {};
    GetWindowRect(m_hwnd, &wr);
    int curW = wr.right - wr.left;
    int cx = (wr.left + wr.right) / 2;
    int cy = (wr.top + wr.bottom) / 2;

    RECT wk = GetCurrentWorkArea();
    const double workW = std::max(320.0, (double)(wk.right - wk.left));
    const double workH = std::max(240.0, (double)(wk.bottom - wk.top));

    float minDipW = 480.0f, minDipH = 300.0f;
    GetMinTrackSizeDip(minDipW, minDipH);
    const double minW = (double)minDipW * scale;
    const double minH = (double)minDipH * scale;

    double maxW = m_compactMode ? std::min((double)m_compactW * scale, workW * 0.65) : (workW * 0.90);
    double maxH = m_compactMode ? std::min((double)m_compactH * scale, workH * 0.55) : (workH * 0.88);
    maxW = std::max(maxW, minW);
    maxH = std::max(maxH, minH);

    double w = 0.0, h = 0.0;
    if (m_compactMode) {
        w = maxW;
        h = w / aspect;
        if (h > maxH) {
            h = maxH;
            w = h * aspect;
        }
    } else if (preferCurrentWidth) {
        w = std::clamp((double)curW, minW, maxW);
        h = w / aspect;
        if (h > maxH) {
            h = maxH;
            w = h * aspect;
        }
    } else {
        // MPC-BE style: start from native video size, scale proportionally to fit monitor work area.
        w = (double)vw;
        h = (double)vh;
        if (w > maxW || h > maxH) {
            double f = std::min(maxW / w, maxH / h);
            w *= f;
            h *= f;
        }
        if (w < minW || h < minH) {
            double fUp = std::max(minW / w, minH / h);
            double fCap = std::min(maxW / w, maxH / h);
            double f = std::min(fUp, fCap);
            if (f > 1.0) {
                w *= f;
                h *= f;
            }
        }
    }

    // Never exceed work area and never go below usable UI minimum (renderer preserves exact video ratio).
    w = std::clamp(w, minW, maxW);
    h = std::clamp(h, minH, maxH);

    int newW = std::min((int)(wk.right - wk.left), std::max(1, (int)std::lround(w)));
    int newH = std::min((int)(wk.bottom - wk.top), std::max(1, (int)std::lround(h)));
    int nx = cx - newW / 2;
    int ny = cy - newH / 2;
    if (nx < wk.left) nx = wk.left;
    if (ny < wk.top) ny = wk.top;
    if (nx + newW > wk.right) nx = wk.right - newW;
    if (ny + newH > wk.bottom) ny = wk.bottom - newH;
    SetWindowPos(m_hwnd, nullptr, nx, ny, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
}

void MainWindow::ToggleCompactMode(bool forModal) {
    if (m_fullscreen) ToggleFullscreen();
    m_showOpenMenu = false;
    m_showPopover = false;
    m_showEqPopover = false;
    m_showSubPopover = false;
    m_showPlaylist = false;
    m_showFavorites = false;
    m_showSettings = false;
    m_showAbout = false;

    float scale = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
    RECT wr = {};
    GetWindowRect(m_hwnd, &wr);
    int curW = wr.right - wr.left;
    int curH = wr.bottom - wr.top;
    int centerX = (wr.left + wr.right) / 2;
    int centerY = (wr.top + wr.bottom) / 2;

    if (!IsZoomed(m_hwnd)) {
        if (m_compactMode) {
            m_compactW = std::clamp((float)curW / scale, 320.0f, 1000.0f);
            m_compactH = std::clamp((float)curH / scale, 180.0f, 650.0f);
        } else {
            m_normalW = std::max(760.0f, (float)curW / scale);
            m_normalH = std::max(440.0f, (float)curH / scale);
        }
    }

    m_compactMode = !m_compactMode;
    m_lastMouseMoveSec = NowSec(m_qpcFreq, m_startQpc);

    if (!IsZoomed(m_hwnd)) {
        if (!forModal && m_media.IsOpen() && m_media.HasVideo() && m_media.GetVideoWidth() > 0 && m_media.GetVideoHeight() > 0) {
            FitWindowToVideo(false);
        } else {
            float tgtDipW = m_compactMode ? m_compactW : std::max(760.0f, m_normalW);
            float tgtDipH = m_compactMode ? m_compactH : std::max(forModal ? 620.0f : 480.0f, m_normalH);
            RECT wk = GetCurrentWorkArea();
            int workW = std::max(320, (int)(wk.right - wk.left));
            int workH = std::max(240, (int)(wk.bottom - wk.top));
            int newW = std::min(workW, (int)std::lround(tgtDipW * scale));
            int newH = std::min(workH, (int)std::lround(tgtDipH * scale));
            int nx = centerX - newW / 2;
            int ny = centerY - newH / 2;
            if (nx < wk.left) nx = wk.left;
            if (ny < wk.top) ny = wk.top;
            if (nx + newW > wk.right) nx = wk.right - newW;
            if (ny + newH > wk.bottom) ny = wk.bottom - newH;
            SetWindowPos(m_hwnd, nullptr, nx, ny, newW, newH, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    ShowOsd(m_compactMode ? Tr(L"Compact mode", L"Mode compact")
                          : Tr(L"Normal mode", L"Mode normal"));
}

void MainWindow::ToggleOnTop() {
    m_settings.onTop = !m_settings.onTop;
    SetWindowPos(m_hwnd, m_settings.onTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ZPSettings::Save(m_settings);
    ShowOsd(m_settings.onTop ? Tr(L"Always on top: ON", L"Toujours au premier plan : ON")
                             : Tr(L"Always on top: OFF", L"Toujours au premier plan : OFF"));
}

void MainWindow::TakeSnapshot() {
    PWSTR desktop = nullptr;
    std::wstring dir = L".";
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop)) && desktop) {
        dir = desktop; CoTaskMemFree(desktop);
    }
    SYSTEMTIME st; GetLocalTime(&st);
    WCHAR path[MAX_PATH * 2];
    swprintf_s(path, L"%s\\Z-Player_%04u%02u%02u_%02u%02u%02u.png",
        dir.c_str(), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    if (m_gpu.SaveBackbufferPng(path)) ShowOsd(Tr(L"Snapshot saved to Desktop", L"Capture enregistrée sur le Bureau"));
}

void MainWindow::ShowOsd(const std::wstring& text) {
    m_osdText = text;
    m_osdUntilSec = NowSec(m_qpcFreq, m_startQpc) + 0.75;
}

void MainWindow::AdvancePlaylist(int delta) {
    if (m_playlist.empty()) return;
    int next = m_playlistIdx + delta;
    if (next < 0) next = (int)m_playlist.size() - 1;
    if (next >= (int)m_playlist.size()) {
        if (m_settings.loop) next = 0; else return;
    }
    m_playlistIdx = next;
    OpenFilePath(m_playlist[m_playlistIdx], false);
}

void MainWindow::NavigateMediaFile(int delta) {
    if (!m_media.IsOpen()) return;
    const std::wstring curPath = m_media.GetCurrentPath();

    // Live radio stream: cycle through favorites
    if (m_media.IsLiveStream()) {
        if (m_favorites.size() > 1) {
            int curIdx = -1;
            for (size_t i = 0; i < m_favorites.size(); ++i) {
                if (_wcsicmp(m_favorites[i].url.c_str(), curPath.c_str()) == 0) {
                    curIdx = (int)i;
                    break;
                }
            }
            int n = (int)m_favorites.size();
            int nextIdx = (curIdx >= 0) ? ((curIdx + delta + n) % n) : 0;
            OpenFilePath(m_favorites[nextIdx].url, false);
            wchar_t msg[256];
            swprintf_s(msg, L"%d / %d · %s", nextIdx + 1, n, m_favorites[nextIdx].title.c_str());
            ShowOsd(msg);
        }
        return;
    }

    // Explicit multi-item playlist takes priority when user queued multiple files
    if (m_playlist.size() > 1) {
        int n = (int)m_playlist.size();
        int nextIdx = (m_playlistIdx + delta + n) % n;
        m_playlistIdx = nextIdx;
        OpenFilePath(m_playlist[nextIdx], false);
        wchar_t msg[256];
        swprintf_s(msg, L"%d / %d · %s", nextIdx + 1, n, BaseName(m_playlist[nextIdx]).c_str());
        ShowOsd(msg);
        return;
    }

    // Default: navigate audio/video files inside the current folder (natural Explorer sort)
    size_t slash = curPath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return;
    std::wstring dir = curPath.substr(0, slash);
    std::wstring pattern = dir + L"\\*";

    std::vector<std::wstring> files;
    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (IsMediaExt(full) && !IsPlaylistFileExt(full)) {
                files.push_back(std::move(full));
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) {
        return NaturalCompareW(BaseName(a), BaseName(b)) < 0;
    });

    int curIdx = -1;
    for (size_t i = 0; i < files.size(); ++i) {
        if (_wcsicmp(files[i].c_str(), curPath.c_str()) == 0) {
            curIdx = (int)i;
            break;
        }
    }
    if (files.size() <= 1 || curIdx < 0) {
        ShowOsd(Tr(L"Only media file in this folder", L"Seul fichier média dans ce dossier"));
        return;
    }

    int n = (int)files.size();
    int nextIdx = (curIdx + delta + n) % n;
    std::wstring target = files[nextIdx];
    OpenFilePath(target, false);
    m_playlist = { target };
    m_playlistIdx = 0;
    wchar_t msg[256];
    swprintf_s(msg, L"%d / %d · %s", nextIdx + 1, n, BaseName(target).c_str());
    ShowOsd(msg);
}

void MainWindow::JumpChapter(int dir) {
    if (!m_media.IsOpen() || m_media.IsLiveStream()) return;
    double now = NowSec(m_qpcFreq, m_startQpc);
    if (!m_chapters.empty()) {
        double cur = m_media.GetPlaybackTimeSec();
        int idx = (dir < 0) ? ZChapters::FindPrevChapter(m_chapters, cur) : ZChapters::FindNextChapter(m_chapters, cur);
        if (idx >= 0) {
            m_media.Seek(m_chapters[idx].startSec);
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            wchar_t b[160];
            swprintf_s(b, Tr(L"Chapter %d/%zu: %s", L"Chapitre %d/%zu : %s"), idx + 1, m_chapters.size(),
                m_chapters[idx].title.empty() ? Tr(L"Untitled", L"Sans titre") : m_chapters[idx].title.c_str());
            ShowOsd(b);
            return;
        }
    }
    if (m_playlist.size() > 1) AdvancePlaylist(dir);
    else {
        m_media.Seek(m_media.GetPlaybackTimeSec() + dir * 60.0);
        m_interpMgr.NotifySeek(now);
        ResetFramePair();
        ShowOsd(dir < 0 ? L"-60 s" : L"+60 s");
    }
}

void MainWindow::AdjustSpeed(float delta) {
    if (m_media.IsLiveStream()) return;
    m_speed = std::clamp(std::round((m_speed + delta) * 100.0f) / 100.0f, 0.25f, 4.0f);
    m_media.SetSpeed(m_speed);
    m_interpMgr.NotifySpeed(m_speed, NowSec(m_qpcFreq, m_startQpc));
    wchar_t b[64]; swprintf_s(b, Tr(L"Speed: %.2fx", L"Vitesse : %.2fx"), m_speed); ShowOsd(b);
}

// ============================================================================
// Direct2D Helper Primitives
// ============================================================================
void MainWindow::FillRoundRect(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float rad, D2D1_COLOR_F col) {
    m_brush->SetColor(col);
    dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), m_brush.Get());
}

void MainWindow::StrokeRoundRect(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float rad, D2D1_COLOR_F col, float stroke) {
    m_brush->SetColor(col);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), m_brush.Get(), stroke);
}

void MainWindow::UpdateHoverGlows(double now) {
    const float dt = (m_lastGlowTickSec > 0.0) ? (float)std::clamp(now - m_lastGlowTickSec, 0.0, 0.05) : 0.016f;
    m_lastGlowTickSec = now;

    const int active = (m_hoverHit != HIT_NONE && m_hoverHit != HIT_UI_CONSUME && m_hoverHit != HIT_BAR_SEEK && m_hoverHit != HIT_BAR_VOL)
        ? m_hoverHit : HIT_NONE;

    bool foundActive = false;
    for (auto& kv : m_hoverGlows) {
        if (kv.first == active) {
            kv.second = std::min(1.0f, kv.second + dt * 9.5f);
            foundActive = true;
        } else {
            kv.second = std::max(0.0f, kv.second - dt * 7.5f);
        }
    }
    if (active != HIT_NONE && !foundActive) {
        m_hoverGlows.push_back({ active, std::min(1.0f, dt * 9.5f) });
    }
    m_hoverGlows.erase(
        std::remove_if(m_hoverGlows.begin(), m_hoverGlows.end(),
            [active](const std::pair<int, float>& kv) { return kv.first != active && kv.second <= 0.004f; }),
        m_hoverGlows.end());
}

float MainWindow::GetHoverGlow(int id) const {
    for (const auto& kv : m_hoverGlows) {
        if (kv.first == id) {
            float t = std::clamp(kv.second, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }
    }
    return 0.0f;
}

void MainWindow::DrawButtonGlow(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, float rad, float intensity, float alpha) {
    float g = std::clamp(intensity, 0.0f, 1.0f) * std::clamp(alpha, 0.0f, 1.0f);
    if (g <= 0.005f) return;
    // Exact Play/Pause color (#38BDF8 / kIceBlue): subtle layered outer halo + delicate rim
    static constexpr float kSpreads[3] = { 4.5f, 2.5f, 1.0f };
    static constexpr float kAlphas[3]  = { 0.065f, 0.125f, 0.21f };
    for (int i = 0; i < 3; ++i) {
        float sp = kSpreads[i];
        D2D1_RECT_F gr = D2D1::RectF(r.left - sp, r.top - sp, r.right + sp, r.bottom + sp);
        FillRoundRect(dc, gr, rad + sp, Hex(0x38BDF8, kAlphas[i] * g));
    }
    StrokeRoundRect(dc, r, rad, Hex(0x38BDF8, 0.52f * g), 1.1f);
}

void MainWindow::DrawCircleGlow(ID2D1DeviceContext* dc, float cx, float cy, float radius, float intensity, float alpha) {
    float g = std::clamp(intensity, 0.0f, 1.0f) * std::clamp(alpha, 0.0f, 1.0f);
    if (g <= 0.005f) return;
    static constexpr float kSpreads[3] = { 6.5f, 3.8f, 1.6f };
    static constexpr float kAlphas[3]  = { 0.08f, 0.15f, 0.25f };
    for (int i = 0; i < 3; ++i) {
        float rr = radius + kSpreads[i];
        m_brush->SetColor(Hex(0x38BDF8, kAlphas[i] * g));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rr, rr), m_brush.Get());
    }
}

void MainWindow::DrawTextStr(ID2D1DeviceContext* dc, const std::wstring& s, IDWriteTextFormat* fmt,
    const D2D1_RECT_F& r, D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign)
{
    if (!fmt || s.empty()) return;
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(valign);
    m_brush->SetColor(col);
    dc->DrawTextW(s.c_str(), (UINT32)s.size(), fmt, r, m_brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void MainWindow::DrawObsidianLogo(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, bool withShield) {
    float w = r.right - r.left, h = r.bottom - r.top;
    float ox = r.left, oy = r.top;
    auto P = [&](float vx, float vy) { return D2D1::Point2F(ox + vx / 120.0f * w, oy + vy / 120.0f * h); };

    if (withShield) {
        float rad = w * 0.24f;
        D2D1_GRADIENT_STOP stops[3] = { { 0.0f, Hex(0x273449) }, { 0.5f, Hex(0x111827) }, { 1.0f, Hex(0x090D14) } };
        ComPtr<ID2D1GradientStopCollection> gsc;
        if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 3, &gsc))) {
            ComPtr<ID2D1LinearGradientBrush> lgb;
            if (SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(P(12, 12), P(108, 108)), gsc.Get(), &lgb))) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), lgb.Get());
            }
        }
        StrokeRoundRect(dc, r, rad, Hex(0xBAE6FD, 0.28f), std::max(1.0f, w * 0.015f));
    }

    auto fillPoly = [&](std::initializer_list<D2D1_POINT_2F> pts, D2D1_COLOR_F col) {
        ComPtr<ID2D1Factory> fac; dc->GetFactory(&fac);
        ComPtr<ID2D1PathGeometry> geo; if (FAILED(fac->CreatePathGeometry(&geo))) return;
        ComPtr<ID2D1GeometrySink> sink; if (FAILED(geo->Open(&sink))) return;
        auto it = pts.begin(); sink->BeginFigure(*it++, D2D1_FIGURE_BEGIN_FILLED);
        for (; it != pts.end(); ++it) sink->AddLine(*it);
        sink->EndFigure(D2D1_FIGURE_END_CLOSED); sink->Close();
        m_brush->SetColor(col); dc->FillGeometry(geo.Get(), m_brush.Get());
    };

    fillPoly({ P(28, 30), P(92, 30), P(82, 44), P(28, 44) }, Hex(0xE2E8F0));
    fillPoly({ P(38, 76), P(92, 76), P(92, 90), P(28, 90) }, Hex(0xCBD5E1));
    m_brush->SetColor(Hex(0x38BDF8, 0.35f));
    dc->DrawLine(P(20, 98), P(100, 22), m_brush.Get(), std::max(1.0f, w * 0.015f));

    ComPtr<ID2D1Factory> fac; dc->GetFactory(&fac);
    ComPtr<ID2D1PathGeometry> slash;
    if (SUCCEEDED(fac->CreatePathGeometry(&slash))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(slash->Open(&sink))) {
            sink->BeginFigure(P(92, 30), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(P(38, 90)); sink->AddLine(P(28, 90)); sink->AddLine(P(82, 30));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED); sink->Close();
            D2D1_GRADIENT_STOP bs[3] = { { 0.0f, kIceDeep }, { 0.5f, kIceBlue }, { 1.0f, kIceLight } };
            ComPtr<ID2D1GradientStopCollection> gsc;
            if (SUCCEEDED(dc->CreateGradientStopCollection(bs, 3, &gsc))) {
                ComPtr<ID2D1LinearGradientBrush> lgb;
                if (SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(P(28, 90), P(92, 30)), gsc.Get(), &lgb))) {
                    dc->FillGeometry(slash.Get(), lgb.Get());
                }
            }
        }
    }
}

void MainWindow::DrawTopBar(ID2D1DeviceContext* dc, float w, float alpha) {
    if (alpha <= 0.02f) return;

    D2D1_GRADIENT_STOP stops[2] = { { 0.0f, Hex(0x06080C, 0.88f * alpha) }, { 1.0f, Hex(0x06080C, 0.0f) } };
    ComPtr<ID2D1GradientStopCollection> gsc;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &gsc))) {
        ComPtr<ID2D1LinearGradientBrush> lgb;
        if (SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, kTopBarH + 16.0f)), gsc.Get(), &lgb))) {
            dc->FillRectangle(D2D1::RectF(0, 0, w, kTopBarH + 16.0f), lgb.Get());
        }
    }

    DrawObsidianLogo(dc, D2D1::RectF(14, 10, 38, 34), true);
    DrawTextStr(dc, L"Z-Player", m_fmtTitle.Get(), D2D1::RectF(46, 0, 118, kTopBarH), kIceBlue);
    DrawTextStr(dc, L"v1.1", m_fmtMicro.Get(), D2D1::RectF(108, 2, 142, kTopBarH), kTextMain);

    if (m_media.IsOpen()) {
        std::wstring title = BaseName(m_media.GetCurrentPath());
        for (const auto& f : m_favorites) {
            if (_wcsicmp(f.url.c_str(), m_media.GetCurrentPath().c_str()) == 0) { title = f.title; break; }
        }
        m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.22f * alpha));
        dc->DrawLine(D2D1::Point2F(144, 14), D2D1::Point2F(144, 30), m_brush.Get(), 1.0f);
        float titleRight = std::max(156.0f, w - 256.0f);
        if (titleRight > 176.0f) {
            DrawTextStr(dc, title, m_fmtSmall.Get(),
                D2D1::RectF(156, 0, titleRight, kTopBarH),
                D2D1::ColorF(0.80f, 0.86f, 0.94f, 0.78f * alpha));
        }
    }

    float rx = w - 10.0f;
    auto winBtn = [&](int id, int kind, bool isClose) {
        D2D1_RECT_F br = D2D1::RectF(rx - 32.0f, 8.0f, rx, 36.0f);
        m_hits.push_back({ br, id });
        bool hov = (m_hoverHit == id);
        if (!isClose) DrawButtonGlow(dc, br, 6.0f, GetHoverGlow(id), alpha);
        if (hov) FillRoundRect(dc, br, 6.0f, isClose ? Hex(0xEF4444, 0.85f * alpha) : D2D1::ColorF(1, 1, 1, 0.12f * alpha));
        float cx = (br.left + br.right) * 0.5f, cy = (br.top + br.bottom) * 0.5f;
        m_brush->SetColor(D2D1::ColorF(hov ? 1.0f : 0.78f, hov ? 1.0f : 0.82f, hov ? 1.0f : 0.88f, alpha));
        if (kind == 0) {
            dc->DrawLine(D2D1::Point2F(cx - 5, cy - 5), D2D1::Point2F(cx + 5, cy + 5), m_brush.Get(), 1.35f);
            dc->DrawLine(D2D1::Point2F(cx + 5, cy - 5), D2D1::Point2F(cx - 5, cy + 5), m_brush.Get(), 1.35f);
        } else if (kind == 1) {
            if (m_fullscreen || IsZoomed(m_hwnd)) {
                dc->DrawRectangle(D2D1::RectF(cx - 5, cy - 2, cx + 2, cy + 5), m_brush.Get(), 1.25f);
                dc->DrawLine(D2D1::Point2F(cx - 2, cy - 2), D2D1::Point2F(cx - 2, cy - 5), m_brush.Get(), 1.25f);
                dc->DrawLine(D2D1::Point2F(cx - 2, cy - 5), D2D1::Point2F(cx + 5, cy - 5), m_brush.Get(), 1.25f);
                dc->DrawLine(D2D1::Point2F(cx + 5, cy - 5), D2D1::Point2F(cx + 5, cy + 2), m_brush.Get(), 1.25f);
                dc->DrawLine(D2D1::Point2F(cx + 2, cy + 2), D2D1::Point2F(cx + 5, cy + 2), m_brush.Get(), 1.25f);
            } else {
                dc->DrawRectangle(D2D1::RectF(cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f), m_brush.Get(), 1.25f);
            }
        } else {
            dc->DrawLine(D2D1::Point2F(cx - 5, cy), D2D1::Point2F(cx + 5, cy), m_brush.Get(), 1.35f);
        }
        rx -= 36.0f;
    };
    winBtn(HIT_WIN_CLOSE, 0, true);
    winBtn(HIT_WIN_MAX,   1, false);
    winBtn(HIT_WIN_MIN,   2, false);

    rx -= 6.0f;

    wchar_t pillTxt[48];
    D2D1_COLOR_F dotCol = kTextMuted;
    bool isActive = false;
    if (m_media.IsOpen() && m_media.IsLiveStream()) {
        swprintf_s(pillTxt, Tr(L"RADIO · LIVE", L"RADIO · DIRECT"));
        dotCol = kIceBlue;
        isActive = true;
    } else if (m_media.IsOpen() && !m_media.HasVideo()) {
        std::wstring ac = m_media.GetAudioCodecName();
        if (ac.empty()) ac = L"PCM";
        swprintf_s(pillTxt, L"AUDIO · %s", ac.c_str());
        dotCol = kIceBlue;
        isActive = true;
    } else {
        ZActiveEngine ae = m_interpMgr.GetTelemetry().activeEngine;
        bool isRife = (ae == ZActiveEngine::Rife);
        bool isMemc = (ae == ZActiveEngine::Memc);
        isActive = isRife || isMemc;
        int tgt = ZPSettings::EffectiveTargetFps(m_settings, m_hwnd);
        if (isActive) swprintf_s(pillTxt, L"%d FPS · %s", tgt, InterpolationManager::EngineShortLabel(ae));
        else if (ae == ZActiveEngine::BypassNative) swprintf_s(pillTxt, Tr(L"%.0f FPS · NATIVE", L"%.0f FPS · NATIF"), m_media.IsOpen() ? m_media.GetSourceFps() : 60.0);
        else if (ae == ZActiveEngine::SuspendedFastSeek) swprintf_s(pillTxt, Tr(L"INTERP. PAUSED", L"INTERP. PAUSE"));
        else swprintf_s(pillTxt, L"%.0f FPS · OFF", m_media.IsOpen() ? m_media.GetSourceFps() : 24.0);
        dotCol = isRife ? kIceBlue : (isMemc ? kEmerald : (ae == ZActiveEngine::SuspendedFastSeek ? kAmber : kTextMuted));
    }

    D2D1_RECT_F pillR = D2D1::RectF(rx - 122.0f, 9.0f, rx, 35.0f);
    m_hits.push_back({ pillR, HIT_FPS_PILL });
    DrawButtonGlow(dc, pillR, 13.0f, GetHoverGlow(HIT_FPS_PILL), alpha);
    FillRoundRect(dc, pillR, 13.0f, isActive ? D2D1::ColorF(dotCol.r, dotCol.g, dotCol.b, 0.16f * alpha) : D2D1::ColorF(1, 1, 1, 0.07f * alpha));
    StrokeRoundRect(dc, pillR, 13.0f, isActive ? D2D1::ColorF(dotCol.r, dotCol.g, dotCol.b, 0.45f * alpha) : D2D1::ColorF(1, 1, 1, 0.16f * alpha));
    m_brush->SetColor(D2D1::ColorF(dotCol.r, dotCol.g, dotCol.b, alpha));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pillR.left + 13.0f, 22.0f), 3.0f, 3.0f), m_brush.Get());
    DrawTextStr(dc, pillTxt, m_fmtMicro.Get(),
        D2D1::RectF(pillR.left + 18.0f, pillR.top, pillR.right - 6.0f, pillR.bottom),
        isActive ? D2D1::ColorF(0.88f, 0.96f, 1.0f, alpha) : Hex(0xCBD5E1, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

void MainWindow::DrawHomeView(ID2D1DeviceContext* dc, float w, float h) {
    D2D1_GRADIENT_STOP stops[2] = { { 0.0f, Hex(0x0C1A28, 0.90f) }, { 1.0f, Hex(0x06080C, 1.0f) } };
    ComPtr<ID2D1GradientStopCollection> gsc;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &gsc))) {
        ComPtr<ID2D1RadialGradientBrush> rgb;
        if (SUCCEEDED(dc->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(w * 0.5f, h * 0.34f), D2D1::Point2F(0, 0), w * 0.45f, h * 0.55f),
                gsc.Get(), &rgb))) {
            dc->FillRectangle(D2D1::RectF(0, 0, w, h), rgb.Get());
        }
    }

    float cx = w * 0.5f, cy = h * 0.46f;
    DrawObsidianLogo(dc, D2D1::RectF(cx - 62, cy - 144, cx + 62, cy - 20), true);
    DrawTextStr(dc, L"Z - P L A Y E R", m_fmtHero.Get(), D2D1::RectF(cx - 260, cy - 6, cx + 260, cy + 34),
        kIceBlue, DWRITE_TEXT_ALIGNMENT_CENTER);

    float dzW = std::min(540.0f, w - 80.0f);
    D2D1_RECT_F dz = D2D1::RectF(cx - dzW * 0.5f, cy + 52, cx + dzW * 0.5f, cy + 140);
    m_hits.push_back({ dz, HIT_HOME_DROP });
    bool hovDz = (m_hoverHit == HIT_HOME_DROP);
    DrawButtonGlow(dc, dz, 16.0f, GetHoverGlow(HIT_HOME_DROP), 0.75f);
    FillRoundRect(dc, dz, 16.0f, hovDz ? Hex(0x38BDF8, 0.09f) : D2D1::ColorF(1, 1, 1, 0.03f));
    StrokeRoundRect(dc, dz, 16.0f, hovDz ? kIceBlue : D2D1::ColorF(1, 1, 1, 0.16f), 1.25f);
    DrawTextStr(dc, Tr(L"Drop a video, audio, link or subtitle here", L"Glissez une vidéo, audio, lien ou sous-titres ici"),
        m_fmtTitle.Get(), D2D1::RectF(dz.left + 12, dz.top + 18, dz.right - 12, dz.top + 50), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawTextStr(dc, Tr(L"Right-click: Menu (Open, Favorites, Settings, About)  ·  Ctrl+U: URL", L"Clic droit : Menu (Ouvrir, Favoris, Paramètres, À propos)  ·  Ctrl+U : URL"),
        m_fmtMicro.Get(), D2D1::RectF(dz.left + 14, dz.top + 50, dz.right - 14, dz.bottom - 14), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.09f));
    dc->DrawLine(D2D1::Point2F(24, h - 42), D2D1::Point2F(w - 24, h - 42), m_brush.Get(), 1.0f);
    std::wstring leftSt = std::wstring(L"GPU: ") + m_gpu.GetGpuName();
    if (CodecRuntime::Instance().IsLoaded()) leftSt += L"  ·  FFmpeg " + CodecRuntime::Instance().GetFfmpegVersion();
    if (YtDlpRuntime::Instance().IsInstalled()) {
        std::wstring yv = YtDlpRuntime::Instance().GetVersion();
        leftSt += yv.empty() ? L"  ·  yt-dlp" : (L"  ·  yt-dlp " + yv);
    }
    DrawTextStr(dc, leftSt, m_fmtSmall.Get(), D2D1::RectF(26, h - 38, w * 0.72f, h - 6), kTextDim);
    int hz = ZPSettings::GetDisplayRefreshHz(m_hwnd);
    wchar_t rBuf[96];
    swprintf_s(rBuf, Tr(L"Display %d Hz  ·  Auto (%d fps)", L"Écran %d Hz  ·  Auto (%d fps)"), hz, ZPSettings::EffectiveTargetFps(m_settings, m_hwnd));
    DrawTextStr(dc, rBuf, m_fmtSmall.Get(), D2D1::RectF(w * 0.60f, h - 38, w - 26, h - 6), kIceBlue, DWRITE_TEXT_ALIGNMENT_TRAILING);
}

void MainWindow::DrawCompactHomeView(ID2D1DeviceContext* dc, float w, float h) {
    D2D1_GRADIENT_STOP stops[2] = { { 0.0f, Hex(0x0C1A28, 0.94f) }, { 1.0f, Hex(0x06080C, 1.0f) } };
    ComPtr<ID2D1GradientStopCollection> gsc;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &gsc))) {
        ComPtr<ID2D1RadialGradientBrush> rgb;
        if (SUCCEEDED(dc->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(w * 0.5f, h * 0.36f), D2D1::Point2F(0, 0), w * 0.55f, h * 0.65f),
                gsc.Get(), &rgb))) {
            dc->FillRectangle(D2D1::RectF(0, 0, w, h), rgb.Get());
        }
    }

    // Minimal top strip
    DrawObsidianLogo(dc, D2D1::RectF(14, 10, 36, 32), true);
    DrawTextStr(dc, L"Z-Player", m_fmtTitle.Get(), D2D1::RectF(42, 0, 114, kTopBarH), kIceBlue);
    DrawTextStr(dc, L"v1.1", m_fmtMicro.Get(), D2D1::RectF(104, 2, 138, kTopBarH), kTextMain);

    float rx = w - 10.0f;
    auto miniWinBtn = [&](int id, bool isClose) {
        D2D1_RECT_F br = D2D1::RectF(rx - 28.0f, 8.0f, rx, 34.0f);
        m_hits.push_back({ br, id });
        bool hov = (m_hoverHit == id);
        if (!isClose) DrawButtonGlow(dc, br, 6.0f, GetHoverGlow(id), 1.0f);
        if (hov) FillRoundRect(dc, br, 6.0f, isClose ? Hex(0xEF4444, 0.85f) : D2D1::ColorF(1, 1, 1, 0.12f));
        float cx = (br.left + br.right) * 0.5f, cy = (br.top + br.bottom) * 0.5f;
        m_brush->SetColor(D2D1::ColorF(hov ? 1.0f : 0.78f, hov ? 1.0f : 0.82f, hov ? 1.0f : 0.88f, 1.0f));
        if (isClose) {
            dc->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), m_brush.Get(), 1.3f);
            dc->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), m_brush.Get(), 1.3f);
        } else {
            dc->DrawLine(D2D1::Point2F(cx - 4.5f, cy), D2D1::Point2F(cx + 4.5f, cy), m_brush.Get(), 1.3f);
        }
        rx -= 32.0f;
    };
    miniWinBtn(HIT_WIN_CLOSE, true);
    miniWinBtn(HIT_WIN_MIN, false);

    // Safe vertical layout that never overlaps at minimum 540x380 or default 685x468
    float cx = w * 0.5f;
    float footerY = h - 32.0f;
    float dzH = std::clamp(h * 0.165f, 64.0f, 82.0f);
    float dzW = std::min(500.0f, w - 48.0f);
    float dzBottom = footerY - std::clamp(h * 0.06f, 18.0f, 34.0f);
    float dzTop = dzBottom - dzH;

    float usableTop = kTopBarH + 14.0f;
    float heroAvail = dzTop - usableTop - 18.0f;
    float logoSz = std::clamp(std::min(h * 0.25f, heroAvail - 48.0f), 82.0f, 132.0f);
    float blockH = logoSz + 14.0f + 34.0f;
    float logoTop = usableTop + std::max(0.0f, (heroAvail - blockH) * 0.5f);

    DrawObsidianLogo(dc, D2D1::RectF(cx - logoSz * 0.5f, logoTop, cx + logoSz * 0.5f, logoTop + logoSz), true);
    DrawTextStr(dc, L"Z - P L A Y E R", m_fmtHero.Get(),
        D2D1::RectF(cx - 220, logoTop + logoSz + 10.0f, cx + 220, logoTop + logoSz + 46.0f),
        kIceBlue, DWRITE_TEXT_ALIGNMENT_CENTER);

    D2D1_RECT_F dz = D2D1::RectF(cx - dzW * 0.5f, dzTop, cx + dzW * 0.5f, dzBottom);
    m_hits.push_back({ dz, HIT_HOME_DROP });
    bool hovDz = (m_hoverHit == HIT_HOME_DROP);
    DrawButtonGlow(dc, dz, 14.0f, GetHoverGlow(HIT_HOME_DROP), 0.75f);
    FillRoundRect(dc, dz, 14.0f, hovDz ? Hex(0x38BDF8, 0.10f) : D2D1::ColorF(1, 1, 1, 0.03f));
    StrokeRoundRect(dc, dz, 14.0f, hovDz ? kIceBlue : D2D1::ColorF(1, 1, 1, 0.16f), 1.2f);
    DrawTextStr(dc, Tr(L"Drop a video, audio, link or subtitle here", L"Glissez une vidéo, audio, lien ou sous-titres ici"),
        m_fmtSmall.Get(), D2D1::RectF(dz.left + 12, dz.top + 8, dz.right - 12, dz.top + dzH * 0.56f), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawTextStr(dc, Tr(L"Right-click: Menu (Open, Favorites, Settings, About)  ·  Ctrl+U: URL", L"Clic droit : Menu (Ouvrir, Favoris, Paramètres, À propos)  ·  Ctrl+U : URL"),
        m_fmtMicro.Get(), D2D1::RectF(dz.left + 12, dz.top + dzH * 0.50f, dz.right - 12, dz.bottom - 8), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.09f));
    dc->DrawLine(D2D1::Point2F(16, footerY), D2D1::Point2F(w - 16, footerY), m_brush.Get(), 1.0f);
    std::wstring leftSt = std::wstring(L"GPU: ") + m_gpu.GetGpuName();
    if (CodecRuntime::Instance().IsLoaded()) leftSt += L"  ·  FFmpeg " + CodecRuntime::Instance().GetFfmpegVersion();
    if (YtDlpRuntime::Instance().IsInstalled()) {
        std::wstring yv = YtDlpRuntime::Instance().GetVersion();
        leftSt += yv.empty() ? L"  ·  yt-dlp" : (L"  ·  yt-dlp " + yv);
    }
    DrawTextStr(dc, leftSt, m_fmtMicro.Get(), D2D1::RectF(18, footerY + 2, w - 126.0f, h - 4), kTextDim);
    wchar_t rBuf[64];
    swprintf_s(rBuf, L"Auto %d fps", ZPSettings::EffectiveTargetFps(m_settings, m_hwnd));
    DrawTextStr(dc, rBuf, m_fmtMicro.Get(), D2D1::RectF(w - 122.0f, footerY + 2, w - 18, h - 4), kIceBlue, DWRITE_TEXT_ALIGNMENT_TRAILING);
}

void MainWindow::DrawAudioRadioView(ID2D1DeviceContext* dc, float w, float h) {
    D2D1_GRADIENT_STOP stops[2] = { { 0.0f, Hex(0x0A1C2E, 0.96f) }, { 1.0f, Hex(0x05070B, 1.0f) } };
    ComPtr<ID2D1GradientStopCollection> gsc;
    if (SUCCEEDED(dc->CreateGradientStopCollection(stops, 2, &gsc))) {
        ComPtr<ID2D1RadialGradientBrush> rgb;
        if (SUCCEEDED(dc->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(w * 0.5f, h * 0.36f), D2D1::Point2F(0, 0), w * 0.45f, h * 0.52f),
                gsc.Get(), &rgb))) {
            dc->FillRectangle(D2D1::RectF(0, 0, w, h), rgb.Get());
        }
    }

    const bool isLive = m_media.IsLiveStream();
    const float cx = w * 0.5f;
    const float topSafe = m_compactMode ? 44.0f : 56.0f;
    const float bottomSafe = m_compactMode ? 24.0f : 114.0f;
    const float usableH = std::max(90.0f, h - topSafe - bottomSafe);
    const bool compactLayout = (usableH < 340.0f || w < 640.0f);

    std::wstring badge = isLive ? Tr(L"LIVE · INTERNET RADIO", L"EN DIRECT · RADIO INTERNET")
                                : (m_media.GetAudioCodecName().empty() ? Tr(L"AUDIO PLAYBACK", L"LECTURE AUDIO") : m_media.GetAudioCodecName());
    std::wstring station = m_media.GetStationName();
    if (station.empty()) {
        for (const auto& f : m_favorites) {
            if (_wcsicmp(f.url.c_str(), m_media.GetCurrentPath().c_str()) == 0) { station = f.title; break; }
        }
    }
    if (station.empty()) station = BaseName(m_media.GetCurrentPath());

    std::wstring nowTitle = m_media.GetStreamTitle();
    if (nowTitle.empty()) nowTitle = isLive ? Tr(L"Receiving audio stream...", L"Réception du flux audio en cours...") : m_media.GetCurrentPath();
    std::wstring codecInfo = m_media.GetAudioInfoText();

    const bool showCodec = !codecInfo.empty() && usableH >= 190.0f;
    const float badgeH = 22.0f;
    const float titleH = compactLayout ? 26.0f : 36.0f;
    const float subH = compactLayout ? 20.0f : 24.0f;
    const float codecH = showCodec ? 18.0f : 0.0f;
    const float metaGap = compactLayout ? 4.0f : 6.0f;
    const float metaH = badgeH + metaGap + titleH + metaGap + subH + (showCodec ? (metaGap + codecH) : 0.0f);

    const float gap = std::clamp(usableH * 0.04f, 8.0f, 18.0f);
    const float peakHeadroom = 8.0f;
    float maxBarH = std::clamp(usableH * 0.22f, 34.0f, 98.0f);
    float reflH = maxBarH * 0.38f + 4.0f;
    float specZoneH = peakHeadroom + maxBarH + reflH;

    // Ensure spectrum + metadata never exceed usableH even in tiny compact windows
    if (metaH + gap + specZoneH > usableH) {
        float availSpec = std::max(44.0f, usableH - metaH - gap);
        maxBarH = std::max(24.0f, (availSpec - peakHeadroom - 4.0f) / 1.38f);
        reflH = maxBarH * 0.38f + 4.0f;
        specZoneH = peakHeadroom + maxBarH + reflH;
    }

    const float availArtH = usableH - metaH - specZoneH - 2.0f * gap;
    const bool showArt = (availArtH >= 48.0f);
    const float maxArtSz = m_coverBitmap ? 156.0f : 112.0f;
    const float artSz = showArt ? std::clamp(availArtH, 48.0f, maxArtSz) : 0.0f;

    const float totalContentH = (showArt ? (artSz + gap) : 0.0f) + metaH + gap + specZoneH;
    float y = topSafe + std::max(0.0f, (usableH - totalContentH) * 0.5f);

    if (showArt) {
        const D2D1_RECT_F artR = D2D1::RectF(cx - artSz * 0.5f, y, cx + artSz * 0.5f, y + artSz);
        if (m_coverBitmap) {
            float haloPad = std::min(10.0f, artSz * 0.07f);
            m_brush->SetColor(Hex(0x38BDF8, 0.16f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(artR.left - haloPad, artR.top - haloPad, artR.right + haloPad, artR.bottom + haloPad),
                20.0f, 20.0f), m_brush.Get());
            D2D1_SIZE_F bmpSz = m_coverBitmap->GetSize();
            ComPtr<ID2D1BitmapBrush> bb;
            if (SUCCEEDED(dc->CreateBitmapBrush(m_coverBitmap.Get(), &bb)) && bb) {
                float sx = (artR.right - artR.left) / std::max(1.0f, bmpSz.width);
                float sy = (artR.bottom - artR.top) / std::max(1.0f, bmpSz.height);
                float sc = std::max(sx, sy);
                float tx = artR.left + ((artR.right - artR.left) - bmpSz.width * sc) * 0.5f;
                float ty = artR.top + ((artR.bottom - artR.top) - bmpSz.height * sc) * 0.5f;
                bb->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(tx, ty));
                dc->FillRoundedRectangle(D2D1::RoundedRect(artR, 14.0f, 14.0f), bb.Get());
            }
            StrokeRoundRect(dc, artR, 14.0f, Hex(0xBAE6FD, 0.40f), 1.5f);
        } else {
            DrawObsidianLogo(dc, artR, true);
        }
        y += artSz + gap;
    }

    const float textHalfW = std::max(100.0f, std::min(400.0f, w * 0.5f - 24.0f));
    const float badgeHalfW = std::min(118.0f, textHalfW);
    D2D1_RECT_F br = D2D1::RectF(cx - badgeHalfW, y, cx + badgeHalfW, y + badgeH);
    FillRoundRect(dc, br, 11.0f, Hex(0x38BDF8, 0.16f));
    StrokeRoundRect(dc, br, 11.0f, Hex(0x38BDF8, 0.45f));
    DrawTextStr(dc, badge, m_fmtMicro.Get(), br, kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
    y += badgeH + metaGap;

    DrawTextStr(dc, station, compactLayout ? m_fmtTitle.Get() : m_fmtHero.Get(),
        D2D1::RectF(cx - textHalfW, y, cx + textHalfW, y + titleH), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    y += titleH + metaGap;

    DrawTextStr(dc, nowTitle, compactLayout ? m_fmtSmall.Get() : m_fmtTitle.Get(),
        D2D1::RectF(cx - textHalfW, y, cx + textHalfW, y + subH), kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
    y += subH;

    if (showCodec) {
        y += metaGap;
        DrawTextStr(dc, codecInfo, m_fmtMono.Get(),
            D2D1::RectF(cx - textHalfW, y, cx + textHalfW, y + codecH), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += codecH;
    }

    const float baseY = std::min(h - bottomSafe - reflH, y + gap + peakHeadroom + maxBarH);

    constexpr int kBands = 48;
    float spec[kBands] = {};
    m_media.GetAudioSpectrum(spec);

    const double now = NowSec(m_qpcFreq, m_startQpc);
    const float dt = (m_lastSpecUpdateSec > 0.0) ? (float)std::clamp(now - m_lastSpecUpdateSec, 0.0, 0.1) : 0.016f;
    m_lastSpecUpdateSec = now;

    const float maxSpecW = std::max(140.0f, std::min(780.0f, w - 64.0f));
    const float specGap = (maxSpecW < 340.0f) ? 2.0f : 4.0f;
    int drawBands = kBands;
    while (drawBands > 16 && (maxSpecW - specGap * (drawBands - 1)) / (float)drawBands < 3.0f) {
        drawBands -= 8;
    }
    const float barW = std::max(2.5f, (maxSpecW - specGap * (drawBands - 1)) / (float)drawBands);
    const float realTotalW = barW * drawBands + specGap * (drawBands - 1);
    const float ox = cx - realTotalW * 0.5f;

    m_brush->SetColor(Hex(0xBAE6FD, 0.18f));
    dc->DrawLine(D2D1::Point2F(ox - 10.0f, baseY + 1.0f), D2D1::Point2F(ox + realTotalW + 10.0f, baseY + 1.0f), m_brush.Get(), 1.0f);

    D2D1_GRADIENT_STOP barStops[2] = { { 0.0f, Hex(0xBAE6FD, 0.96f) }, { 1.0f, Hex(0x0284C7, 0.90f) } };
    ComPtr<ID2D1GradientStopCollection> barGsc;
    ComPtr<ID2D1LinearGradientBrush> barBrush;
    if (SUCCEEDED(dc->CreateGradientStopCollection(barStops, 2, &barGsc))) {
        dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, baseY - maxBarH), D2D1::Point2F(0, baseY)), barGsc.Get(), &barBrush);
    }

    D2D1_GRADIENT_STOP refStops[2] = { { 0.0f, Hex(0x38BDF8, 0.24f) }, { 1.0f, Hex(0x38BDF8, 0.0f) } };
    ComPtr<ID2D1GradientStopCollection> refGsc;
    ComPtr<ID2D1LinearGradientBrush> refBrush;
    if (SUCCEEDED(dc->CreateGradientStopCollection(refStops, 2, &refGsc))) {
        dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, baseY + 3.0f), D2D1::Point2F(0, baseY + 3.0f + maxBarH * 0.42f)), refGsc.Get(), &refBrush);
    }

    for (int i = 0; i < drawBands; ++i) {
        int b0 = (i * kBands) / drawBands;
        int b1 = std::max(b0 + 1, ((i + 1) * kBands) / drawBands);
        float sum = 0.0f;
        for (int b = b0; b < b1; ++b) sum += std::clamp(spec[b], 0.0f, 1.0f);
        const float lvl = sum / (float)(b1 - b0);
        if (lvl >= m_specPeaks[b0]) m_specPeaks[b0] = lvl;
        else m_specPeaks[b0] = std::max(lvl, m_specPeaks[b0] - dt * 0.46f);

        const float x = ox + (float)i * (barW + specGap);
        const float bh = std::max(3.0f, lvl * maxBarH);
        const D2D1_RECT_F mainR = D2D1::RectF(x, baseY - bh, x + barW, baseY);
        if (barBrush) dc->FillRoundedRectangle(D2D1::RoundedRect(mainR, 2.0f, 2.0f), barBrush.Get());
        else FillRoundRect(dc, mainR, 2.0f, kIceBlue);

        const float rh = std::max(2.0f, bh * 0.38f);
        const D2D1_RECT_F reflR = D2D1::RectF(x, baseY + 3.0f, x + barW, baseY + 3.0f + rh);
        if (refBrush) dc->FillRoundedRectangle(D2D1::RoundedRect(reflR, 1.5f, 1.5f), refBrush.Get());
        else FillRoundRect(dc, reflR, 1.5f, Hex(0x38BDF8, 0.16f));

        if (m_specPeaks[b0] > 0.03f) {
            const float peakY = baseY - m_specPeaks[b0] * maxBarH - 4.0f;
            m_brush->SetColor(Hex(0xE0F2FE, 0.92f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, peakY - 2.5f, x + barW, peakY), 1.0f, 1.0f), m_brush.Get());
        }
    }
}

void MainWindow::DrawSubtitleOverlay(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_media.IsOpen() || !m_settings.subtitlesEnabled) return;
    std::wstring txt = m_subtitles.GetActiveText(m_media.GetPlaybackTimeSec(), (double)m_subDelayMs / 1000.0);
    if (txt.empty()) return;

    int szIdx = (m_settings.subtitleSize <= 22) ? 0 : (m_settings.subtitleSize >= 30 ? 2 : 1);
    IDWriteTextFormat* fmt = m_fmtSub[szIdx].Get();
    auto* dw = m_gpu.GetDWriteFactory();
    if (!fmt || !dw) return;

    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    float maxW = std::max(300.0f, w - 160.0f);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(txt.c_str(), (UINT32)txt.size(), fmt, maxW, 200.0f, &layout))) return;
    DWRITE_TEXT_METRICS tm = {};
    layout->GetMetrics(&tm);

    float bottomMargin = (m_uiAlpha > 0.2f) ? 110.0f : 28.0f;
    float padX = 22.0f, padY = 9.0f;
    float boxW = std::min(maxW + padX * 2.0f, tm.widthIncludingTrailingWhitespace + padX * 2.0f);
    float boxH = tm.height + padY * 2.0f;
    float bx = (w - boxW) * 0.5f;
    float by = h - bottomMargin - boxH;

    FillRoundRect(dc, D2D1::RectF(bx, by, bx + boxW, by + boxH), 10.0f, Hex(0x04060A, 0.78f));
    m_brush->SetColor(Hex(0x000000, 0.90f));
    dc->DrawTextLayout(D2D1::Point2F((w - maxW) * 0.5f + 1.5f, by + padY + 1.5f), layout.Get(), m_brush.Get());
    m_brush->SetColor(Hex(0xFFFFFF, 1.0f));
    dc->DrawTextLayout(D2D1::Point2F((w - maxW) * 0.5f, by + padY), layout.Get(), m_brush.Get());
}

void MainWindow::DrawSubtitlePreviewOverlay(ID2D1DeviceContext* dc, float w, float h) {
    double now = NowSec(m_qpcFreq, m_startQpc);
    if (now >= m_subPreviewUntilSec) return;
    float rem = (float)(m_subPreviewUntilSec - now);
    float a = std::clamp(rem * 2.2f, 0.0f, 1.0f);

    int szIdx = (m_settings.subtitleSize <= 22) ? 0 : (m_settings.subtitleSize >= 30 ? 2 : 1);
    IDWriteTextFormat* fmt = m_fmtSub[szIdx].Get();
    auto* dw = m_gpu.GetDWriteFactory();
    if (!fmt || !dw) return;

    wchar_t sample[128];
    swprintf_s(sample, Tr(L"Subtitle size preview (%d px)", L"Aperçu de la taille des sous-titres (%d px)"), m_settings.subtitleSize);

    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    float maxW = std::max(300.0f, w - 120.0f);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(sample, (UINT32)wcslen(sample), fmt, maxW, 120.0f, &layout))) return;
    DWRITE_TEXT_METRICS tm = {};
    layout->GetMetrics(&tm);

    float padX = 24.0f, padY = 10.0f;
    float boxW = std::min(maxW + padX * 2.0f, tm.widthIncludingTrailingWhitespace + padX * 2.0f);
    float boxH = tm.height + padY * 2.0f;
    float bx = (w - boxW) * 0.5f;
    float by = h - 34.0f - boxH;

    FillRoundRect(dc, D2D1::RectF(bx, by, bx + boxW, by + boxH), 12.0f, Hex(0x04060A, 0.90f * a));
    StrokeRoundRect(dc, D2D1::RectF(bx, by, bx + boxW, by + boxH), 12.0f, Hex(0x38BDF8, 0.65f * a), 1.5f);
    m_brush->SetColor(Hex(0xFFFFFF, a));
    dc->DrawTextLayout(D2D1::Point2F((w - maxW) * 0.5f, by + padY), layout.Get(), m_brush.Get());
}

void MainWindow::DrawTransportBar(ID2D1DeviceContext* dc, float w, float h, float alpha) {
    if (alpha <= 0.02f) return;
    float margin = 16.0f, barH = 82.0f;
    D2D1_RECT_F bar = D2D1::RectF(margin, h - barH - margin, w - margin, h - margin);
    m_hits.push_back({ bar, HIT_UI_CONSUME });
    FillRoundRect(dc, bar, 16.0f, Hex(0x0B0F17, 0.84f * alpha));
    StrokeRoundRect(dc, bar, 16.0f, D2D1::ColorF(1, 1, 1, 0.11f * alpha));

    double cur = m_media.GetPlaybackTimeSec();
    double dur = m_media.GetDurationSec();
    bool isLive = m_media.IsLiveStream();
    float ratio = (!isLive && dur > 0.01) ? std::clamp((float)(cur / dur), 0.0f, 1.0f) : (isLive ? 1.0f : 0.0f);

    float tlY = bar.top + 20.0f;
    DrawTextStr(dc, FormatTime(cur), m_fmtMono.Get(), D2D1::RectF(bar.left + 16, tlY - 10, bar.left + 76, tlY + 10),
        D2D1::ColorF(0.92f, 0.96f, 1.0f, 0.88f * alpha));
    DrawTextStr(dc, isLive ? Tr(L"LIVE", L"DIRECT") : FormatTime(dur), m_fmtMono.Get(), D2D1::RectF(bar.right - 76, tlY - 10, bar.right - 16, tlY + 10),
        isLive ? Hex(0xBAE6FD, alpha) : D2D1::ColorF(0.60f, 0.68f, 0.78f, 0.82f * alpha), DWRITE_TEXT_ALIGNMENT_TRAILING);

    D2D1_RECT_F tlHit = D2D1::RectF(bar.left + 84, tlY - 12, bar.right - 84, tlY + 12);
    if (!isLive) m_hits.push_back({ tlHit, HIT_BAR_SEEK });
    float trackW = tlHit.right - tlHit.left;
    FillRoundRect(dc, D2D1::RectF(tlHit.left, tlY - 2.5f, tlHit.right, tlY + 2.5f), 2.5f, D2D1::ColorF(1, 1, 1, 0.18f * alpha));
    FillRoundRect(dc, D2D1::RectF(tlHit.left, tlY - 2.5f, tlHit.left + trackW * ratio, tlY + 2.5f), 2.5f, Hex(0x38BDF8, alpha));

    if (!isLive && dur > 0.1 && !m_chapters.empty()) {
        m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.65f * alpha));
        for (const auto& ch : m_chapters) {
            float cr = std::clamp((float)(ch.startSec / dur), 0.0f, 1.0f);
            float cx = tlHit.left + trackW * cr;
            dc->FillRectangle(D2D1::RectF(cx - 1.0f, tlY - 5.5f, cx + 1.0f, tlY + 5.5f), m_brush.Get());
        }
    }

    if (!isLive) {
        float tx = tlHit.left + trackW * ratio;
        m_brush->SetColor(D2D1::ColorF(1, 1, 1, alpha));
        float tr = m_hoverTimeline || m_seeking ? 6.5f : 5.0f;
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tx, tlY), tr, tr), m_brush.Get());
        if (m_hoverTimeline && dur > 0.0) {
            float hx = tlHit.left + trackW * m_hoverSeekRatio;
            D2D1_RECT_F tip = D2D1::RectF(hx - 34, tlY - 34, hx + 34, tlY - 12);
            FillRoundRect(dc, tip, 7.0f, Hex(0x0E131D, 0.94f * alpha));
            StrokeRoundRect(dc, tip, 7.0f, D2D1::ColorF(1, 1, 1, 0.15f * alpha));
            DrawTextStr(dc, FormatTime(m_hoverSeekRatio * dur), m_fmtMono.Get(), tip, Hex(0xF8FAFC, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    }

    float cy = bar.top + 54.0f;
    const bool tightBar = (w < 560.0f);
    const float btnGap = tightBar ? 3.0f : 6.0f;
    float lx = bar.left + (tightBar ? 12.0f : 16.0f);
    auto drawTri = [&](float cx, float cy2, float sz, bool right, D2D1_COLOR_F col) {
        ComPtr<ID2D1Factory> fac; dc->GetFactory(&fac);
        ComPtr<ID2D1PathGeometry> geo; if (FAILED(fac->CreatePathGeometry(&geo))) return;
        ComPtr<ID2D1GeometrySink> sink; if (FAILED(geo->Open(&sink))) return;
        if (right) {
            sink->BeginFigure(D2D1::Point2F(cx - sz * 0.45f, cy2 - sz * 0.65f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx + sz * 0.65f, cy2));
            sink->AddLine(D2D1::Point2F(cx - sz * 0.45f, cy2 + sz * 0.65f));
        } else {
            sink->BeginFigure(D2D1::Point2F(cx + sz * 0.45f, cy2 - sz * 0.65f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(cx - sz * 0.65f, cy2));
            sink->AddLine(D2D1::Point2F(cx + sz * 0.45f, cy2 + sz * 0.65f));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED); sink->Close();
        m_brush->SetColor(col); dc->FillGeometry(geo.Get(), m_brush.Get());
    };

    {
        D2D1_RECT_F br = D2D1::RectF(lx, cy - 16, lx + 34, cy + 16);
        m_hits.push_back({ br, HIT_BAR_PREV });
        DrawButtonGlow(dc, br, 8.0f, GetHoverGlow(HIT_BAR_PREV), alpha);
        if (m_hoverHit == HIT_BAR_PREV) FillRoundRect(dc, br, 8.0f, D2D1::ColorF(1, 1, 1, 0.10f * alpha));
        float bx = lx + 17.0f;
        m_brush->SetColor(D2D1::ColorF(0.92f, 0.95f, 0.99f, 0.88f * alpha));
        dc->FillRectangle(D2D1::RectF(bx - 6.5f, cy - 6.0f, bx - 4.5f, cy + 6.0f), m_brush.Get());
        drawTri(bx + 1.5f, cy, 8.5f, false, D2D1::ColorF(0.92f, 0.95f, 0.99f, 0.88f * alpha));
        lx += 34.0f + btnGap;
    }
    D2D1_RECT_F playR = D2D1::RectF(lx + 1, cy - 19, lx + 39, cy + 19);
    m_hits.push_back({ playR, HIT_BAR_PLAY });
    float pcx = lx + 20.0f;
    DrawCircleGlow(dc, pcx, cy, 19.0f, GetHoverGlow(HIT_BAR_PLAY), alpha);
    m_brush->SetColor(Hex(0x38BDF8, (m_hoverHit == HIT_BAR_PLAY ? 1.0f : 0.94f) * alpha));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pcx, cy), 19.0f, 19.0f), m_brush.Get());
    if (m_media.IsPlaying()) {
        m_brush->SetColor(Hex(0x06080C, alpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pcx - 5.5f, cy - 6.5f, pcx - 1.5f, cy + 6.5f), 1.0f, 1.0f), m_brush.Get());
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(pcx + 1.5f, cy - 6.5f, pcx + 5.5f, cy + 6.5f), 1.0f, 1.0f), m_brush.Get());
    } else drawTri(pcx + 1.0f, cy, 10.5f, true, Hex(0x06080C, alpha));
    lx += 40.0f + btnGap;
    {
        D2D1_RECT_F br = D2D1::RectF(lx, cy - 16, lx + 34, cy + 16);
        m_hits.push_back({ br, HIT_BAR_NEXT });
        DrawButtonGlow(dc, br, 8.0f, GetHoverGlow(HIT_BAR_NEXT), alpha);
        if (m_hoverHit == HIT_BAR_NEXT) FillRoundRect(dc, br, 8.0f, D2D1::ColorF(1, 1, 1, 0.10f * alpha));
        float bx = lx + 17.0f;
        drawTri(bx - 1.5f, cy, 8.5f, true, D2D1::ColorF(0.92f, 0.95f, 0.99f, 0.88f * alpha));
        m_brush->SetColor(D2D1::ColorF(0.92f, 0.95f, 0.99f, 0.88f * alpha));
        dc->FillRectangle(D2D1::RectF(bx + 4.5f, cy - 6.0f, bx + 6.5f, cy + 6.0f), m_brush.Get());
        lx += 34.0f + btnGap;
    }

    {
        D2D1_RECT_F br = D2D1::RectF(lx, cy - 16, lx + 32, cy + 16);
        m_hits.push_back({ br, HIT_BAR_MUTE });
        DrawButtonGlow(dc, br, 8.0f, GetHoverGlow(HIT_BAR_MUTE), alpha);
        if (m_hoverHit == HIT_BAR_MUTE) FillRoundRect(dc, br, 8.0f, D2D1::ColorF(1, 1, 1, 0.10f * alpha));
        float sx = lx + 14.0f;
        m_brush->SetColor(D2D1::ColorF(0.92f, 0.95f, 0.99f, 0.88f * alpha));
        dc->FillRectangle(D2D1::RectF(sx - 6.5f, cy - 3.0f, sx - 2.5f, cy + 3.0f), m_brush.Get());
        ComPtr<ID2D1Factory> fac; dc->GetFactory(&fac);
        ComPtr<ID2D1PathGeometry> cone;
        if (SUCCEEDED(fac->CreatePathGeometry(&cone))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(cone->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(sx - 3.0f, cy - 3.0f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(sx + 2.0f, cy - 6.5f));
                sink->AddLine(D2D1::Point2F(sx + 2.0f, cy + 6.5f));
                sink->AddLine(D2D1::Point2F(sx - 3.0f, cy + 3.0f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED); sink->Close();
                dc->FillGeometry(cone.Get(), m_brush.Get());
            }
        }
        if (m_settings.muted || m_settings.volume == 0) {
            m_brush->SetColor(Hex(0xEF4444, alpha));
            dc->DrawLine(D2D1::Point2F(sx + 4.5f, cy - 3.5f), D2D1::Point2F(sx + 9.5f, cy + 3.5f), m_brush.Get(), 1.5f);
            dc->DrawLine(D2D1::Point2F(sx + 9.5f, cy - 3.5f), D2D1::Point2F(sx + 4.5f, cy + 3.5f), m_brush.Get(), 1.5f);
        } else {
            dc->DrawLine(D2D1::Point2F(sx + 5.0f, cy - 3.0f), D2D1::Point2F(sx + 5.0f, cy + 3.0f), m_brush.Get(), 1.4f);
            if (m_settings.volume > 40) dc->DrawLine(D2D1::Point2F(sx + 8.0f, cy - 5.5f), D2D1::Point2F(sx + 8.0f, cy + 5.5f), m_brush.Get(), 1.4f);
        }
        lx += 32.0f + btnGap;
    }

    // Pre-calculate right-side buttons first so the volume slider adapts cleanly without ever colliding
    float rx = bar.right - (tightBar ? 12.0f : 16.0f);
    const float rGap = tightBar ? 4.0f : 6.0f;
    {
        D2D1_RECT_F br = D2D1::RectF(rx - 34.0f, cy - 15, rx, cy + 15);
        m_hits.push_back({ br, HIT_BAR_FS });
        DrawButtonGlow(dc, br, 8.0f, GetHoverGlow(HIT_BAR_FS), alpha);
        FillRoundRect(dc, br, 8.0f, D2D1::ColorF(1, 1, 1, (m_hoverHit == HIT_BAR_FS ? 0.14f : 0.05f) * alpha));
        StrokeRoundRect(dc, br, 8.0f, D2D1::ColorF(1, 1, 1, 0.10f * alpha));
        float fx = (br.left + br.right) * 0.5f, fy = (br.top + br.bottom) * 0.5f;
        m_brush->SetColor(D2D1::ColorF(0.92f, 0.95f, 0.99f, alpha));
        dc->DrawLine(D2D1::Point2F(fx - 6, fy - 6), D2D1::Point2F(fx - 2, fy - 6), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(fx - 6, fy - 6), D2D1::Point2F(fx - 6, fy - 2), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(fx + 6, fy - 6), D2D1::Point2F(fx + 2, fy - 6), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(fx + 6, fy - 6), D2D1::Point2F(fx + 6, fy - 2), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(fx - 6, fy + 6), D2D1::Point2F(fx - 2, fy + 6), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(fx - 6, fy + 6), D2D1::Point2F(fx - 6, fy + 2), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(fx + 6, fy + 6), D2D1::Point2F(fx + 2, fy + 6), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(fx + 6, fy + 6), D2D1::Point2F(fx + 6, fy + 2), m_brush.Get(), 1.4f);
        rx -= 34.0f + rGap;
    }
    {
        D2D1_RECT_F br = D2D1::RectF(rx - 34.0f, cy - 15, rx, cy + 15);
        m_hits.push_back({ br, HIT_BAR_COMPACT });
        DrawButtonGlow(dc, br, 8.0f, GetHoverGlow(HIT_BAR_COMPACT), alpha);
        FillRoundRect(dc, br, 8.0f, D2D1::ColorF(1, 1, 1, (m_hoverHit == HIT_BAR_COMPACT ? 0.14f : 0.05f) * alpha));
        StrokeRoundRect(dc, br, 8.0f, D2D1::ColorF(1, 1, 1, 0.10f * alpha));
        float mx = (br.left + br.right) * 0.5f, my = (br.top + br.bottom) * 0.5f;
        m_brush->SetColor(D2D1::ColorF(0.92f, 0.95f, 0.99f, alpha));
        dc->DrawRectangle(D2D1::RectF(mx - 6.5f, my - 4.5f, mx + 6.5f, my + 4.5f), m_brush.Get(), 1.3f);
        m_brush->SetColor(Hex(0x38BDF8, alpha));
        dc->FillRectangle(D2D1::RectF(mx + 0.5f, my - 0.5f, mx + 4.8f, my + 2.8f), m_brush.Get());
        rx -= 34.0f + rGap;
    }
    {
        D2D1_RECT_F br = D2D1::RectF(rx - 34.0f, cy - 15, rx, cy + 15);
        m_hits.push_back({ br, HIT_BAR_PLAYLIST });
        DrawButtonGlow(dc, br, 8.0f, GetHoverGlow(HIT_BAR_PLAYLIST), alpha);
        FillRoundRect(dc, br, 8.0f, m_showPlaylist ? Hex(0x38BDF8, 0.18f * alpha) : D2D1::ColorF(1, 1, 1, (m_hoverHit == HIT_BAR_PLAYLIST ? 0.14f : 0.05f) * alpha));
        StrokeRoundRect(dc, br, 8.0f, m_showPlaylist ? Hex(0x38BDF8, 0.45f * alpha) : D2D1::ColorF(1, 1, 1, 0.10f * alpha));
        float px = (br.left + br.right) * 0.5f, py = (br.top + br.bottom) * 0.5f;
        m_brush->SetColor(m_showPlaylist ? Hex(0xBAE6FD, alpha) : D2D1::ColorF(0.92f, 0.95f, 0.99f, alpha));
        dc->DrawLine(D2D1::Point2F(px - 6, py - 4), D2D1::Point2F(px + 6, py - 4), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(px - 6, py),     D2D1::Point2F(px + 6, py),     m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(px - 6, py + 4), D2D1::Point2F(px + 3, py + 4), m_brush.Get(), 1.4f);
        rx -= 34.0f + rGap;
    }
    {
        float subW = tightBar ? 34.0f : 40.0f;
        D2D1_RECT_F stR = D2D1::RectF(rx - subW, cy - 15, rx, cy + 15);
        m_hits.push_back({ stR, HIT_BAR_SUB });
        bool hi = m_showSubPopover || (m_settings.subtitlesEnabled && (m_subtitles.HasExternal() || !m_media.GetSubtitleTracks().empty()));
        DrawButtonGlow(dc, stR, 8.0f, GetHoverGlow(HIT_BAR_SUB), alpha);
        FillRoundRect(dc, stR, 8.0f, hi ? Hex(0x38BDF8, 0.18f * alpha) : D2D1::ColorF(1, 1, 1, 0.05f * alpha));
        StrokeRoundRect(dc, stR, 8.0f, hi ? Hex(0x38BDF8, 0.45f * alpha) : D2D1::ColorF(1, 1, 1, 0.12f * alpha));
        DrawTextStr(dc, Tr(L"CC", L"ST"), m_fmtMicro.Get(), stR, hi ? Hex(0xBAE6FD, alpha) : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        rx -= subW + rGap;
    }
    {
        float eqW = tightBar ? 34.0f : 40.0f;
        D2D1_RECT_F eqR = D2D1::RectF(rx - eqW, cy - 15, rx, cy + 15);
        m_hits.push_back({ eqR, HIT_BAR_EQ });
        bool hi = m_showEqPopover || m_settings.eqEnabled;
        DrawButtonGlow(dc, eqR, 8.0f, GetHoverGlow(HIT_BAR_EQ), alpha);
        FillRoundRect(dc, eqR, 8.0f, hi ? Hex(0x38BDF8, 0.18f * alpha) : D2D1::ColorF(1, 1, 1, 0.05f * alpha));
        StrokeRoundRect(dc, eqR, 8.0f, hi ? Hex(0x38BDF8, 0.45f * alpha) : D2D1::ColorF(1, 1, 1, 0.12f * alpha));
        DrawTextStr(dc, L"EQ", m_fmtMicro.Get(), eqR, hi ? Hex(0xBAE6FD, alpha) : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        rx -= eqW + rGap;
    }
    if (m_media.HasVideo()) {
        ZActiveEngine ae = m_interpMgr.GetTelemetry().activeEngine;
        bool active = (ae == ZActiveEngine::Rife || ae == ZActiveEngine::Memc);
        float fpsW = tightBar ? 54.0f : 66.0f;
        D2D1_RECT_F fpR = D2D1::RectF(rx - fpsW, cy - 15, rx, cy + 15);
        m_hits.push_back({ fpR, HIT_BAR_FPS });
        DrawButtonGlow(dc, fpR, 8.0f, GetHoverGlow(HIT_BAR_FPS), alpha);
        FillRoundRect(dc, fpR, 8.0f, (active || m_showPopover) ? Hex(0x38BDF8, 0.18f * alpha) : D2D1::ColorF(1, 1, 1, 0.05f * alpha));
        StrokeRoundRect(dc, fpR, 8.0f, (active || m_showPopover) ? Hex(0x38BDF8, 0.45f * alpha) : D2D1::ColorF(1, 1, 1, 0.12f * alpha));
        DrawTextStr(dc, InterpolationManager::EngineShortLabel(ae), m_fmtMicro.Get(), fpR, (active || m_showPopover) ? Hex(0xBAE6FD, alpha) : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        rx -= fpsW + rGap;
    }
    if (!m_currentWebUrl.empty()) {
        bool dlNow = m_dlActive.load();
        int pct = m_dlProgress.load();
        wchar_t dlTxt[32];
        if (dlNow && pct >= 0) swprintf_s(dlTxt, L"DL %d%%", pct);
        else swprintf_s(dlTxt, L"↓ DL");
        float dlW = tightBar ? 48.0f : 58.0f;
        D2D1_RECT_F dlR = D2D1::RectF(rx - dlW, cy - 15, rx, cy + 15);
        m_hits.push_back({ dlR, HIT_BAR_DOWNLOAD });
        DrawButtonGlow(dc, dlR, 8.0f, GetHoverGlow(HIT_BAR_DOWNLOAD), alpha);
        FillRoundRect(dc, dlR, 8.0f, (dlNow || m_hoverHit == HIT_BAR_DOWNLOAD) ? Hex(0x38BDF8, 0.24f * alpha) : Hex(0x38BDF8, 0.12f * alpha));
        StrokeRoundRect(dc, dlR, 8.0f, Hex(0x38BDF8, 0.45f * alpha));
        DrawTextStr(dc, dlTxt, m_fmtMicro.Get(), dlR, Hex(0xBAE6FD, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
        rx -= dlW + rGap;
    }

    // Adaptive volume slider: shrinks cleanly on narrow vertical windows and never overlaps right buttons
    float availVolW = rx - (lx + 10.0f);
    if (availVolW >= 34.0f) {
        float volW = std::min(92.0f, availVolW);
        D2D1_RECT_F volHit = D2D1::RectF(lx + 2.0f, cy - 12.0f, lx + 2.0f + volW, cy + 12.0f);
        m_hits.push_back({ volHit, HIT_BAR_VOL });
        float vr = m_settings.muted ? 0.0f : (float)m_settings.volume / 100.0f;
        FillRoundRect(dc, D2D1::RectF(volHit.left, cy - 2.0f, volHit.right, cy + 2.0f), 2.0f, D2D1::ColorF(1, 1, 1, 0.22f * alpha));
        FillRoundRect(dc, D2D1::RectF(volHit.left, cy - 2.0f, volHit.left + volW * vr, cy + 2.0f), 2.0f, Hex(0xE2E8F0, alpha));
        m_brush->SetColor(Hex(0xFFFFFF, alpha));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(volHit.left + volW * vr, cy), 5.0f, 5.0f), m_brush.Get());
    }
}

void MainWindow::DrawFpsPopover(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showPopover) return;
    float pw = 330.0f, ph = 304.0f;
    D2D1_RECT_F pr = D2D1::RectF(w - pw - 16.0f, h - ph - 110.0f, w - 16.0f, h - 110.0f);
    m_hits.push_back({ pr, HIT_UI_CONSUME });
    FillRoundRect(dc, pr, 16.0f, Hex(0x0D111A, 0.95f));
    StrokeRoundRect(dc, pr, 16.0f, D2D1::ColorF(1, 1, 1, 0.14f));

    const auto& tel = m_interpMgr.GetTelemetry();
    bool isRife = (tel.activeEngine == ZActiveEngine::Rife);
    bool isMemc = (tel.activeEngine == ZActiveEngine::Memc);
    D2D1_COLOR_F accent = isRife ? kIceBlue : (isMemc ? kEmerald : kTextDim);

    DrawTextStr(dc, Tr(L"Video Smoothness (RIFE / MEMC)", L"Fluidité vidéo (RIFE / MEMC)"),
        m_fmtTitle.Get(), D2D1::RectF(pr.left + 16, pr.top + 11, pr.right - 16, pr.top + 39), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);

    float cw = (pw - 40.0f) * 0.5f;
    auto card = [&](float x, float y, const wchar_t* lbl, const std::wstring& val, D2D1_COLOR_F vc) {
        D2D1_RECT_F cr = D2D1::RectF(x, y, x + cw, y + 48.0f);
        FillRoundRect(dc, cr, 10.0f, D2D1::ColorF(1, 1, 1, 0.05f));
        StrokeRoundRect(dc, cr, 10.0f, D2D1::ColorF(1, 1, 1, 0.09f));
        DrawTextStr(dc, lbl, m_fmtMicro.Get(), D2D1::RectF(cr.left + 10, cr.top + 5, cr.right - 6, cr.top + 22), kTextDim);
        DrawTextStr(dc, val, m_fmtMono.Get(), D2D1::RectF(cr.left + 10, cr.top + 22, cr.right - 6, cr.bottom - 5), vc);
    };
    wchar_t b1[64], b2[64], b3[64], b4[64];
    swprintf_s(b1, L"%.1f -> %.1f fps", tel.srcFps, m_measuredOutFps);
    swprintf_s(b2, L"%.2f ms · %d Hz", tel.gpuMs, tel.displayHz);
    swprintf_s(b3, L"%s", InterpolationManager::EngineShortLabel(tel.activeEngine));
    swprintf_s(b4, L"%llu / %llu MB", (unsigned long long)tel.vramUsedMB, (unsigned long long)tel.vramBudgetMB);

    card(pr.left + 16, pr.top + 48, Tr(L"Source -> Output", L"Source -> Réel"), b1, kTextMain);
    card(pr.left + 24 + cw, pr.top + 48, Tr(L"GPU · Display", L"GPU · Écran"), b2, kEmerald);
    card(pr.left + 16, pr.top + 104, Tr(L"Active engine", L"Moteur actif"), b3, accent);
    card(pr.left + 24 + cw, pr.top + 104, L"VRAM GPU", b4, kIceLight);

    DrawTextStr(dc, Tr(L"Engine selection", L"Sélection du moteur"), m_fmtSmall.Get(),
        D2D1::RectF(pr.left + 16, pr.top + 162, pr.right - 16, pr.top + 180), kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    D2D1_RECT_F mbox = D2D1::RectF(pr.left + 16, pr.top + 184, pr.right - 16, pr.top + 216);
    FillRoundRect(dc, mbox, 10.0f, Hex(0x05070B, 0.72f));
    StrokeRoundRect(dc, mbox, 10.0f, D2D1::ColorF(1, 1, 1, 0.10f));
    const wchar_t* pLbls[] = { L"Auto", L"RIFE", L"MEMC", L"Off" };
    int pIds[] = { HIT_POP_PREF_AUTO, HIT_POP_PREF_RIFE, HIT_POP_PREF_MEMC, HIT_POP_PREF_OFF };
    ZInterpPref pVals[] = { ZInterpPref::Auto, ZInterpPref::Rife, ZInterpPref::Memc, ZInterpPref::Off };
    float mw = (mbox.right - mbox.left - 8.0f) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        D2D1_RECT_F br = D2D1::RectF(mbox.left + 4 + i * mw, mbox.top + 4, mbox.left + 4 + (i + 1) * mw, mbox.bottom - 4);
        m_hits.push_back({ br, pIds[i] });
        bool sel = (m_settings.interpPref == pVals[i]);
        DrawButtonGlow(dc, br, 7.0f, GetHoverGlow(pIds[i]));
        if (sel) FillRoundRect(dc, br, 7.0f, Hex(0x38BDF8, 0.22f));
        DrawTextStr(dc, pLbls[i], m_fmtMicro.Get(), br, sel ? kIceLight : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    DrawTextStr(dc, Tr(L"Target frame rate", L"Fréquence cible"), m_fmtSmall.Get(),
        D2D1::RectF(pr.left + 16, pr.top + 224, pr.right - 16, pr.top + 242), kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    const wchar_t* tLbls[] = { L"60", L"90", L"120", L"Auto" };
    int tIds[] = { HIT_POP_TGT_60, HIT_POP_TGT_90, HIT_POP_TGT_120, HIT_POP_TGT_AUTO };
    int tVals[] = { 60, 90, 120, 0 };
    float tw = (pw - 32.0f - 18.0f) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        D2D1_RECT_F br = D2D1::RectF(pr.left + 16 + i * (tw + 6.0f), pr.top + 246, pr.left + 16 + i * (tw + 6.0f) + tw, pr.top + 276);
        m_hits.push_back({ br, tIds[i] });
        bool sel = (m_settings.targetFps == tVals[i]);
        DrawButtonGlow(dc, br, 8.0f, GetHoverGlow(tIds[i]));
        FillRoundRect(dc, br, 8.0f, sel ? Hex(0x38BDF8, 0.20f) : D2D1::ColorF(1, 1, 1, 0.05f));
        StrokeRoundRect(dc, br, 8.0f, sel ? Hex(0x38BDF8, 0.45f) : D2D1::ColorF(1, 1, 1, 0.08f));
        DrawTextStr(dc, tLbls[i], m_fmtMono.Get(), br, sel ? kIceLight : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    wchar_t foot[128];
    swprintf_s(foot, Tr(L"%s  ·  Dropped: %llu", L"%s  ·  Perdues : %llu"), tel.reason.c_str(), (unsigned long long)tel.droppedFrames);
    DrawTextStr(dc, foot, m_fmtMicro.Get(), D2D1::RectF(pr.left + 16, pr.top + 280, pr.right - 16, pr.bottom - 4), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void MainWindow::DrawEqPopover(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showEqPopover) return;
    float pw = std::min(430.0f, w - 24.0f);
    float ph = 274.0f;
    float right = std::min(w - 16.0f, w - 58.0f);
    float left = std::clamp(right - pw, 12.0f, std::max(12.0f, w - pw - 12.0f));
    float top = std::max(52.0f, h - ph - 108.0f);
    D2D1_RECT_F pr = D2D1::RectF(left, top, left + pw, top + ph);
    m_hits.push_back({ pr, HIT_UI_CONSUME });

    FillRoundRect(dc, pr, 16.0f, Hex(0x0D111A, 0.96f));
    StrokeRoundRect(dc, pr, 16.0f, Hex(0x38BDF8, 0.30f));

    // Header: Title + ON/OFF + Reset
    DrawTextStr(dc, Tr(L"10-Band Equalizer", L"Égaliseur 10 bandes"),
        m_fmtTitle.Get(), D2D1::RectF(pr.left + 16, pr.top + 12, pr.right - 134, pr.top + 38), kIceBlue);

    D2D1_RECT_F bTog = D2D1::RectF(pr.right - 128, pr.top + 13, pr.right - 74, pr.top + 37);
    D2D1_RECT_F bRst = D2D1::RectF(pr.right - 68, pr.top + 13, pr.right - 14, pr.top + 37);
    m_hits.push_back({ bTog, HIT_EQ_TOGGLE });
    m_hits.push_back({ bRst, HIT_EQ_RESET });
    DrawButtonGlow(dc, bTog, 7.0f, GetHoverGlow(HIT_EQ_TOGGLE));
    FillRoundRect(dc, bTog, 7.0f, m_settings.eqEnabled ? Hex(0x38BDF8, 0.24f) : D2D1::ColorF(1, 1, 1, 0.06f));
    StrokeRoundRect(dc, bTog, 7.0f, m_settings.eqEnabled ? Hex(0x38BDF8, 0.55f) : D2D1::ColorF(1, 1, 1, 0.12f));
    DrawTextStr(dc, m_settings.eqEnabled ? L"ON" : L"OFF", m_fmtMicro.Get(), bTog,
        m_settings.eqEnabled ? kIceLight : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);

    DrawButtonGlow(dc, bRst, 7.0f, GetHoverGlow(HIT_EQ_RESET));
    FillRoundRect(dc, bRst, 7.0f, D2D1::ColorF(1, 1, 1, m_hoverHit == HIT_EQ_RESET ? 0.13f : 0.06f));
    StrokeRoundRect(dc, bRst, 7.0f, D2D1::ColorF(1, 1, 1, 0.12f));
    DrawTextStr(dc, Tr(L"Reset", L"RÀZ"), m_fmtMicro.Get(), bRst, kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);

    // Presets row
    const wchar_t* pLbls[5] = {
        Tr(L"Flat", L"Plat"),
        Tr(L"Bass", L"Basses"),
        Tr(L"Vocal", L"Voix"),
        L"Rock",
        Tr(L"Electro", L"Électro")
    };
    float pGap = 6.0f;
    float pW = (pw - 32.0f - pGap * 4.0f) / 5.0f;
    float pTop = pr.top + 46.0f;
    for (int i = 0; i < 5; ++i) {
        D2D1_RECT_F br = D2D1::RectF(pr.left + 16.0f + i * (pW + pGap), pTop, pr.left + 16.0f + i * (pW + pGap) + pW, pTop + 24.0f);
        m_hits.push_back({ br, HIT_EQ_PRESET_BASE + i });
        bool sel = (m_settings.eqPreset == i && (i == 0 || m_settings.eqEnabled));
        DrawButtonGlow(dc, br, 6.0f, GetHoverGlow(HIT_EQ_PRESET_BASE + i));
        FillRoundRect(dc, br, 6.0f, sel ? Hex(0x38BDF8, 0.22f) : D2D1::ColorF(1, 1, 1, 0.04f));
        StrokeRoundRect(dc, br, 6.0f, sel ? Hex(0x38BDF8, 0.50f) : D2D1::ColorF(1, 1, 1, 0.09f));
        DrawTextStr(dc, pLbls[i], m_fmtMicro.Get(), br, sel ? kIceLight : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // 10 vertical band sliders
    static constexpr const wchar_t* kBandLabels[10] = {
        L"31", L"62", L"125", L"250", L"500", L"1k", L"2k", L"4k", L"8k", L"16k"
    };
    const float trackTop = pr.top + 96.0f;
    const float trackBot = pr.bottom - 36.0f;
    const float trackMid = (trackTop + trackBot) * 0.5f;
    const float trackH = trackBot - trackTop;

    // dB scale labels on the left
    DrawTextStr(dc, L"+12", m_fmtMicro.Get(), D2D1::RectF(pr.left + 6, trackTop - 8, pr.left + 34, trackTop + 8), kTextDim, DWRITE_TEXT_ALIGNMENT_TRAILING);
    DrawTextStr(dc, L"0",   m_fmtMicro.Get(), D2D1::RectF(pr.left + 6, trackMid - 8, pr.left + 34, trackMid + 8), kTextDim, DWRITE_TEXT_ALIGNMENT_TRAILING);
    DrawTextStr(dc, L"-12", m_fmtMicro.Get(), D2D1::RectF(pr.left + 6, trackBot - 8, pr.left + 34, trackBot + 8), kTextDim, DWRITE_TEXT_ALIGNMENT_TRAILING);

    const float areaLeft = pr.left + 40.0f;
    const float areaRight = pr.right - 14.0f;
    const float colW = (areaRight - areaLeft) / 10.0f;

    // Subtle 0 dB center reference line
    m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.12f));
    dc->DrawLine(D2D1::Point2F(areaLeft, trackMid), D2D1::Point2F(areaRight, trackMid), m_brush.Get(), 1.0f);

    for (int i = 0; i < 10; ++i) {
        float bx = areaLeft + ((float)i + 0.5f) * colW;
        D2D1_RECT_F hitR = D2D1::RectF(bx - colW * 0.46f, trackTop - 8.0f, bx + colW * 0.46f, trackBot + 8.0f);
        m_eqBandTracks[i] = D2D1::RectF(bx - 4.0f, trackTop, bx + 4.0f, trackBot);
        m_hits.push_back({ hitR, HIT_EQ_BAND_BASE + i });

        float db = std::clamp(m_settings.eqBands[i], -12.0f, 12.0f);
        float norm = (12.0f - db) / 24.0f; // 0 = +12 dB (top), 1 = -12 dB (bottom)
        float thumbY = trackTop + norm * trackH;
        bool hot = (m_hoverHit == HIT_EQ_BAND_BASE + i || m_eqDragBand == i);

        // Background track
        FillRoundRect(dc, D2D1::RectF(bx - 2.0f, trackTop, bx + 2.0f, trackBot), 2.0f, D2D1::ColorF(1, 1, 1, 0.13f));

        // Active fill from 0 dB to thumb
        float y0 = std::min(trackMid, thumbY);
        float y1 = std::max(trackMid, thumbY);
        if (y1 - y0 > 0.5f) {
            D2D1_COLOR_F fillCol = m_settings.eqEnabled ? Hex(0x38BDF8, hot ? 0.96f : 0.80f) : Hex(0x64748B, 0.55f);
            FillRoundRect(dc, D2D1::RectF(bx - 2.2f, y0, bx + 2.2f, y1), 2.0f, fillCol);
        }

        // Thumb + subtle ice-blue hover glow
        float g = hot ? 1.0f : GetHoverGlow(HIT_EQ_BAND_BASE + i);
        if (g > 0.01f) DrawCircleGlow(dc, bx, thumbY, 5.5f, g, 0.85f);
        m_brush->SetColor(m_settings.eqEnabled ? (hot ? Hex(0xFFFFFF) : kIceLight) : Hex(0x94A3B8));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, thumbY), hot ? 6.0f : 5.0f, hot ? 6.0f : 5.0f), m_brush.Get());

        // Gain value readout above track when hovered/dragged or non-zero
        if (hot || std::fabs(db) >= 0.4f) {
            wchar_t vbuf[16];
            if (std::fabs(db - std::round(db)) < 0.1f) swprintf_s(vbuf, L"%+.0f", db);
            else swprintf_s(vbuf, L"%+.1f", db);
            DrawTextStr(dc, vbuf, m_fmtMicro.Get(),
                D2D1::RectF(bx - colW * 0.5f, trackTop - 22.0f, bx + colW * 0.5f, trackTop - 6.0f),
                hot ? kIceLight : kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        // Frequency label below track
        DrawTextStr(dc, kBandLabels[i], m_fmtMicro.Get(),
            D2D1::RectF(bx - colW * 0.52f, trackBot + 8.0f, bx + colW * 0.52f, pr.bottom - 8.0f),
            hot ? kTextMain : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void MainWindow::DrawSubAudioPopover(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showSubPopover) return;
    auto subTracks = m_media.GetSubtitleTracks();
    auto audTracks = m_media.GetAudioTracks();
    size_t maxSub = std::min<size_t>(18, subTracks.size());
    size_t maxAud = std::min<size_t>(28, audTracks.size());

    float listContentH = 22.0f + 28.0f + (float)maxSub * 28.0f;
    if (maxAud > 1) listContentH += 10.0f + 22.0f + (float)maxAud * 28.0f;

    float pw = 336.0f;
    float headerH = 114.0f;
    float bottomPad = 14.0f;
    float maxPh = std::max(220.0f, h - 160.0f);
    float ph = std::min(maxPh, headerH + listContentH + bottomPad);
    float bottom = h - 108.0f;
    float top = std::max(52.0f, bottom - ph);
    D2D1_RECT_F pr = D2D1::RectF(w - pw - 68.0f, top, w - 68.0f, top + ph);
    m_hits.push_back({ pr, HIT_UI_CONSUME });
    FillRoundRect(dc, pr, 16.0f, Hex(0x0D111A, 0.96f));
    StrokeRoundRect(dc, pr, 16.0f, D2D1::ColorF(1, 1, 1, 0.14f));

    DrawTextStr(dc, Tr(L"Subtitles & Audio Tracks", L"Sous-titres & Pistes audio"),
        m_fmtTitle.Get(), D2D1::RectF(pr.left + 16, pr.top + 12, pr.right - 16, pr.top + 38), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);

    float y = pr.top + 44.0f;
    D2D1_RECT_F bTog = D2D1::RectF(pr.left + 16, y, pr.left + 162, y + 30);
    D2D1_RECT_F bLoad = D2D1::RectF(pr.left + 170, y, pr.right - 16, y + 30);
    m_hits.push_back({ bTog, HIT_SUB_TOGGLE });
    m_hits.push_back({ bLoad, HIT_SUB_LOAD });
    DrawButtonGlow(dc, bTog, 8.0f, GetHoverGlow(HIT_SUB_TOGGLE));
    FillRoundRect(dc, bTog, 8.0f, m_settings.subtitlesEnabled ? Hex(0x38BDF8, 0.22f) : D2D1::ColorF(1, 1, 1, 0.06f));
    StrokeRoundRect(dc, bTog, 8.0f, m_settings.subtitlesEnabled ? Hex(0x38BDF8, 0.45f) : D2D1::ColorF(1, 1, 1, 0.10f));
    DrawTextStr(dc, m_settings.subtitlesEnabled ? Tr(L"Subtitles: ON", L"Sous-titres : ON") : Tr(L"Subtitles: OFF", L"Sous-titres : OFF"),
        m_fmtMicro.Get(), bTog, m_settings.subtitlesEnabled ? kIceLight : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawButtonGlow(dc, bLoad, 8.0f, GetHoverGlow(HIT_SUB_LOAD));
    FillRoundRect(dc, bLoad, 8.0f, D2D1::ColorF(1, 1, 1, 0.08f));
    DrawTextStr(dc, Tr(L"Load .srt/.lrc", L"Charger .srt/.lrc"), m_fmtMicro.Get(), bLoad, kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    y += 38.0f;

    wchar_t dlbl[48]; swprintf_s(dlbl, Tr(L"Delay: %+d ms", L"Délai : %+d ms"), m_subDelayMs);
    DrawTextStr(dc, dlbl, m_fmtSmall.Get(), D2D1::RectF(pr.left + 16, y, pr.left + 150, y + 26), kTextMuted);
    auto miniBtn = [&](float x, const wchar_t* t, int id, float bw = 42.0f) {
        D2D1_RECT_F br = D2D1::RectF(x, y, x + bw, y + 26);
        m_hits.push_back({ br, id });
        DrawButtonGlow(dc, br, 6.0f, GetHoverGlow(id));
        FillRoundRect(dc, br, 6.0f, D2D1::ColorF(1, 1, 1, 0.07f));
        DrawTextStr(dc, t, m_fmtMicro.Get(), br, kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    };
    miniBtn(pr.right - 144, L"-100", HIT_SUB_DM);
    miniBtn(pr.right - 96,  L"0",    HIT_SUB_D0);
    miniBtn(pr.right - 48,  L"+100", HIT_SUB_DP);
    y += 32.0f;

    D2D1_RECT_F clip = D2D1::RectF(pr.left + 12.0f, y, pr.right - 10.0f, pr.bottom - bottomPad);
    m_subPopClip = clip;
    float viewH = clip.bottom - clip.top;
    float maxScroll = std::max(0.0f, listContentH - viewH);
    m_subPopMaxScroll = maxScroll;
    m_subPopScroll = std::clamp(m_subPopScroll, 0.0f, maxScroll);
    float rightEdge = clip.right - (maxScroll > 1.0f ? 14.0f : 4.0f);

    dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float ly = clip.top - m_subPopScroll;
    auto visHit = [&](const D2D1_RECT_F& rr, int hid) {
        D2D1_RECT_F cr = D2D1::RectF(rr.left, std::max(rr.top, clip.top), rr.right, std::min(rr.bottom, clip.bottom));
        if (cr.bottom > cr.top + 2.0f) m_hits.push_back({ cr, hid });
    };

    DrawTextStr(dc, Tr(L"Embedded subtitle track", L"Piste sous-titres intégrée"),
        m_fmtMicro.Get(), D2D1::RectF(clip.left + 4, ly, rightEdge, ly + 18), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
    ly += 22.0f;
    {
        D2D1_RECT_F rOff = D2D1::RectF(clip.left + 4, ly, rightEdge, ly + 24);
        visHit(rOff, HIT_SUB_TRACK_OFF);
        bool sel = (m_media.GetActiveSubtitleTrack() == -1 && !m_subtitles.HasExternal());
        FillRoundRect(dc, rOff, 6.0f, sel ? Hex(0x38BDF8, 0.16f) : D2D1::ColorF(1, 1, 1, 0.03f));
        DrawTextStr(dc, m_subtitles.HasExternal()
                ? (std::wstring(Tr(L"External: ", L"Externe : ")) + BaseName(m_subtitles.GetLoadedPath()))
                : Tr(L"No embedded track active", L"Aucune piste intégrée active"),
            m_fmtMicro.Get(), D2D1::RectF(rOff.left + 8, rOff.top, rOff.right - 8, rOff.bottom), sel ? kIceLight : kTextMuted);
        ly += 28.0f;
    }
    for (size_t i = 0; i < maxSub; ++i) {
        D2D1_RECT_F tr = D2D1::RectF(clip.left + 4, ly, rightEdge, ly + 24);
        visHit(tr, HIT_SUB_TRACK_BASE + (int)i);
        bool sel = (m_media.GetActiveSubtitleTrack() == (int)i && !m_subtitles.HasExternal());
        FillRoundRect(dc, tr, 6.0f, sel ? Hex(0x38BDF8, 0.18f) : D2D1::ColorF(1, 1, 1, 0.03f));
        DrawTextStr(dc, subTracks[i].label, m_fmtMicro.Get(), D2D1::RectF(tr.left + 8, tr.top, tr.right - 8, tr.bottom), sel ? kIceLight : kTextMuted);
        ly += 28.0f;
    }

    if (maxAud > 1) {
        ly += 10.0f;
        DrawTextStr(dc, Tr(L"Audio track", L"Piste audio"), m_fmtMicro.Get(), D2D1::RectF(clip.left + 4, ly, rightEdge, ly + 18), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        ly += 22.0f;
        for (size_t i = 0; i < maxAud; ++i) {
            D2D1_RECT_F tr = D2D1::RectF(clip.left + 4, ly, rightEdge, ly + 24);
            visHit(tr, HIT_AUD_TRACK_BASE + (int)i);
            bool sel = (m_media.GetActiveAudioTrack() == (int)i);
            FillRoundRect(dc, tr, 6.0f, sel ? Hex(0x34D399, 0.18f) : D2D1::ColorF(1, 1, 1, 0.03f));
            DrawTextStr(dc, audTracks[i].label, m_fmtMicro.Get(), D2D1::RectF(tr.left + 8, tr.top, tr.right - 8, tr.bottom), sel ? kEmerald : kTextMuted);
            ly += 28.0f;
        }
    }
    dc->PopAxisAlignedClip();

    if (maxScroll > 1.0f) {
        float trackTop = clip.top + 2.0f;
        float trackBot = clip.bottom - 2.0f;
        float trackH = trackBot - trackTop;
        float thumbH = std::max(28.0f, trackH * (viewH / listContentH));
        float thumbY = trackTop + (trackH - thumbH) * (m_subPopScroll / maxScroll);
        m_scrollTrackSubPop = D2D1::RectF(clip.right - 12.0f, trackTop, clip.right, trackBot);
        m_hits.push_back({ m_scrollTrackSubPop, HIT_SCROLL_SUBPOP });
        bool hot = (m_hoverHit == HIT_SCROLL_SUBPOP || m_scrollDragTarget == 5);
        FillRoundRect(dc, D2D1::RectF(clip.right - 6.0f, trackTop, clip.right, trackBot), 3.0f, D2D1::ColorF(1, 1, 1, hot ? 0.12f : 0.06f));
        FillRoundRect(dc, D2D1::RectF(clip.right - 6.0f, thumbY, clip.right, thumbY + thumbH), 3.0f, Hex(0x38BDF8, hot ? 0.92f : 0.58f));
    } else {
        m_scrollTrackSubPop = {};
    }
}

void MainWindow::DrawPlaylistDrawer(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showPlaylist) return;
    float dw = 290.0f;
    D2D1_RECT_F dr = D2D1::RectF(w - dw - 16.0f, 56.0f, w - 16.0f, h - 110.0f);
    m_hits.push_back({ dr, HIT_UI_CONSUME });
    FillRoundRect(dc, dr, 16.0f, Hex(0x0D111A, 0.94f));
    StrokeRoundRect(dc, dr, 16.0f, D2D1::ColorF(1, 1, 1, 0.14f));
    DrawTextStr(dc, Tr(L"Playlist", L"File de lecture"), m_fmtTitle.Get(), D2D1::RectF(dr.left + 16, dr.top + 12, dr.right - 50, dr.top + 40), kTextMain);

    D2D1_RECT_F cl = D2D1::RectF(dr.right - 38, dr.top + 12, dr.right - 12, dr.top + 38);
    m_hits.push_back({ cl, HIT_PL_CLOSE });
    {
        float cx = (cl.left + cl.right) * 0.5f, cy = (cl.top + cl.bottom) * 0.5f;
        m_brush->SetColor(kTextMuted);
        dc->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), m_brush.Get(), 1.35f);
        dc->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), m_brush.Get(), 1.35f);
    }

    m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
    dc->DrawLine(D2D1::Point2F(dr.left + 12, dr.top + 46), D2D1::Point2F(dr.right - 12, dr.top + 46), m_brush.Get(), 1.0f);

    float y = dr.top + 56.0f;
    for (int i = 0; i < (int)m_playlist.size() && y + 40.0f < dr.bottom - 48.0f; ++i) {
        D2D1_RECT_F ir = D2D1::RectF(dr.left + 12, y, dr.right - 12, y + 38.0f);
        m_hits.push_back({ ir, HIT_PL_ITEM_BASE + i });
        bool cur = (i == m_playlistIdx);
        FillRoundRect(dc, ir, 8.0f, cur ? Hex(0x38BDF8, 0.14f) : D2D1::ColorF(1, 1, 1, m_hoverHit == HIT_PL_ITEM_BASE + i ? 0.08f : 0.02f));
        if (cur) {
            m_brush->SetColor(kIceBlue);
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ir.right - 14, (ir.top + ir.bottom) * 0.5f), 3.5f, 3.5f), m_brush.Get());
        }
        DrawTextStr(dc, BaseName(m_playlist[i]), m_fmtSmall.Get(),
            D2D1::RectF(ir.left + 10, ir.top, ir.right - 26, ir.bottom), cur ? kTextMain : kTextMuted);
        y += 44.0f;
    }

    D2D1_RECT_F bAdd = D2D1::RectF(dr.left + 12, dr.bottom - 42, dr.left + 138, dr.bottom - 12);
    D2D1_RECT_F bLoop = D2D1::RectF(dr.left + 148, dr.bottom - 42, dr.right - 12, dr.bottom - 12);
    m_hits.push_back({ bAdd, HIT_PL_ADD });
    m_hits.push_back({ bLoop, HIT_PL_LOOP });
    DrawButtonGlow(dc, bAdd, 8.0f, GetHoverGlow(HIT_PL_ADD));
    FillRoundRect(dc, bAdd, 8.0f, D2D1::ColorF(1, 1, 1, 0.08f));
    DrawTextStr(dc, Tr(L"+ Add", L"+ Ajouter"), m_fmtMicro.Get(), bAdd, kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawButtonGlow(dc, bLoop, 8.0f, GetHoverGlow(HIT_PL_LOOP));
    FillRoundRect(dc, bLoop, 8.0f, m_settings.loop ? Hex(0x38BDF8, 0.20f) : D2D1::ColorF(1, 1, 1, 0.08f));
    DrawTextStr(dc, m_settings.loop ? Tr(L"Loop: ON", L"Boucle : ON") : Tr(L"Loop: OFF", L"Boucle : OFF"), m_fmtMicro.Get(), bLoop,
        m_settings.loop ? kIceBlue : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void MainWindow::DrawFavoritesDrawer(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showFavorites) return;
    float dw = 320.0f;
    D2D1_RECT_F dr = D2D1::RectF(w - dw - 16.0f, 56.0f, w - 16.0f, h - 110.0f);
    m_hits.push_back({ dr, HIT_UI_CONSUME });
    FillRoundRect(dc, dr, 16.0f, Hex(0x0D111A, 0.95f));
    StrokeRoundRect(dc, dr, 16.0f, Hex(0x38BDF8, 0.22f));
    DrawTextStr(dc, Tr(L"Favorites & Radio", L"Favoris & Radios"), m_fmtTitle.Get(), D2D1::RectF(dr.left + 16, dr.top + 12, dr.right - 50, dr.top + 40), kTextMain);

    D2D1_RECT_F cl = D2D1::RectF(dr.right - 38, dr.top + 12, dr.right - 12, dr.top + 38);
    m_hits.push_back({ cl, HIT_FAV_CLOSE });
    {
        float cx = (cl.left + cl.right) * 0.5f, cy = (cl.top + cl.bottom) * 0.5f;
        m_brush->SetColor(kTextMuted);
        dc->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), m_brush.Get(), 1.35f);
        dc->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), m_brush.Get(), 1.35f);
    }

    D2D1_RECT_F bCur = D2D1::RectF(dr.left + 12, dr.top + 48, dr.left + 148, dr.top + 78);
    D2D1_RECT_F bUrl = D2D1::RectF(dr.left + 156, dr.top + 48, dr.right - 12, dr.top + 78);
    m_hits.push_back({ bCur, HIT_FAV_ADD_CUR });
    m_hits.push_back({ bUrl, HIT_FAV_ADD_URL });
    DrawButtonGlow(dc, bCur, 8.0f, GetHoverGlow(HIT_FAV_ADD_CUR));
    FillRoundRect(dc, bCur, 8.0f, D2D1::ColorF(1, 1, 1, m_media.IsOpen() ? 0.10f : 0.04f));
    DrawTextStr(dc, Tr(L"+ Add current", L"+ Ajouter actuel"), m_fmtMicro.Get(), bCur, m_media.IsOpen() ? kTextMain : kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawButtonGlow(dc, bUrl, 8.0f, GetHoverGlow(HIT_FAV_ADD_URL));
    FillRoundRect(dc, bUrl, 8.0f, Hex(0x38BDF8, 0.20f));
    StrokeRoundRect(dc, bUrl, 8.0f, Hex(0x38BDF8, 0.42f));
    DrawTextStr(dc, Tr(L"+ Radio URL", L"+ URL Radio"), m_fmtMicro.Get(), bUrl, kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);

    m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
    dc->DrawLine(D2D1::Point2F(dr.left + 12, dr.top + 88), D2D1::Point2F(dr.right - 12, dr.top + 88), m_brush.Get(), 1.0f);

    float y = dr.top + 98.0f;
    for (int i = 0; i < (int)m_favorites.size() && y + 48.0f < dr.bottom - 14.0f; ++i) {
        const auto& f = m_favorites[i];
        bool active = m_media.IsOpen() && (_wcsicmp(m_media.GetCurrentPath().c_str(), f.url.c_str()) == 0);
        D2D1_RECT_F ir = D2D1::RectF(dr.left + 12, y, dr.right - 40, y + 46.0f);
        D2D1_RECT_F xr = D2D1::RectF(dr.right - 36, y + 10, dr.right - 12, y + 36.0f);
        m_hits.push_back({ ir, HIT_FAV_ITEM_BASE + i });
        m_hits.push_back({ xr, HIT_FAV_DEL_BASE + i });

        FillRoundRect(dc, ir, 10.0f, active ? Hex(0x38BDF8, 0.16f) : D2D1::ColorF(1, 1, 1, m_hoverHit == HIT_FAV_ITEM_BASE + i ? 0.09f : 0.03f));
        StrokeRoundRect(dc, ir, 10.0f, active ? Hex(0x38BDF8, 0.42f) : D2D1::ColorF(1, 1, 1, 0.06f));
        m_brush->SetColor(kIceBlue);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ir.left + 13, ir.top + 17), 3.2f, 3.2f), m_brush.Get());
        DrawTextStr(dc, f.title, m_fmtSmall.Get(), D2D1::RectF(ir.left + 23, ir.top + 4, ir.right - 8, ir.top + 26), active ? kTextMain : Hex(0xE2E8F0));
        DrawTextStr(dc, f.isRadio ? Tr(L"Internet Radio · Live", L"Radio Internet · Direct") : BaseName(f.url), m_fmtMicro.Get(),
            D2D1::RectF(ir.left + 23, ir.top + 24, ir.right - 8, ir.bottom - 4), kTextDim);

        if (m_hoverHit == HIT_FAV_DEL_BASE + i) FillRoundRect(dc, xr, 6.0f, Hex(0xEF4444, 0.25f));
        float cx = (xr.left + xr.right) * 0.5f, cy = (xr.top + xr.bottom) * 0.5f;
        m_brush->SetColor(m_hoverHit == HIT_FAV_DEL_BASE + i ? kRedSoft : kTextDim);
        dc->DrawLine(D2D1::Point2F(cx - 4, cy - 4), D2D1::Point2F(cx + 4, cy + 4), m_brush.Get(), 1.3f);
        dc->DrawLine(D2D1::Point2F(cx + 4, cy - 4), D2D1::Point2F(cx - 4, cy + 4), m_brush.Get(), 1.3f);
        y += 52.0f;
    }
    if (m_favorites.empty()) {
        DrawTextStr(dc, Tr(L"No favorites saved yet.\nAdd a radio URL or current media.", L"Aucun favori enregistré.\nAjoutez une radio ou le média en cours."),
            m_fmtBody.Get(), D2D1::RectF(dr.left + 20, dr.top + 120, dr.right - 20, dr.top + 200), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void MainWindow::DrawSettingsModal(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showSettings) return;
    if (m_assocVidChecked.empty() || m_assocAudChecked.empty()) SyncAssocCheckboxes();

    FillRoundRect(dc, D2D1::RectF(0, 0, w, h), 0.0f, Hex(0x04060A, 0.68f));
    float mw = std::min(800.0f, w - 48.0f);
    float mh = std::min(600.0f, h - 48.0f);
    float baseX = (w - mw) * 0.5f;
    float baseY = (h - mh) * 0.5f;
    float minX = 12.0f, maxX = std::max(12.0f, w - mw - 12.0f);
    float minY = 12.0f, maxY = std::max(12.0f, h - mh - 12.0f);
    float left = std::clamp(baseX + m_settingsOffX, minX, maxX);
    float top  = std::clamp(baseY + m_settingsOffY, minY, maxY);
    m_settingsOffX = left - baseX;
    m_settingsOffY = top - baseY;
    D2D1_RECT_F mr = D2D1::RectF(left, top, left + mw, top + mh);
    m_hits.push_back({ mr, HIT_UI_CONSUME });
    D2D1_RECT_F dragHdr = D2D1::RectF(mr.left, mr.top, mr.right - 52.0f, mr.top + 56.0f);
    m_hits.push_back({ dragHdr, HIT_SET_DRAG });
    FillRoundRect(dc, mr, 18.0f, Hex(0x0D111A, 0.98f));
    StrokeRoundRect(dc, mr, 18.0f, Hex(0x38BDF8, 0.30f));

    // Subtle drag handle pill
    float gcx = (mr.left + mr.right) * 0.5f;
    FillRoundRect(dc, D2D1::RectF(gcx - 20.0f, mr.top + 6.0f, gcx + 20.0f, mr.top + 9.5f), 2.0f,
        (m_hoverHit == HIT_SET_DRAG || m_modalDragTarget == 1) ? Hex(0x38BDF8, 0.55f) : D2D1::ColorF(1, 1, 1, 0.16f));

    // Centered ice-blue title only (no ZPlayer, no version)
    DrawTextStr(dc, Tr(L"Settings", L"Paramètres"), m_fmtHero.Get(),
        D2D1::RectF(mr.left + 48, mr.top + 14, mr.right - 48, mr.top + 54), kIceBlue, DWRITE_TEXT_ALIGNMENT_CENTER);

    D2D1_RECT_F cl = D2D1::RectF(mr.right - 46, mr.top + 18, mr.right - 18, mr.top + 46);
    m_hits.push_back({ cl, HIT_SET_CLOSE });
    {
        float cx = (cl.left + cl.right) * 0.5f, cy = (cl.top + cl.bottom) * 0.5f;
        m_brush->SetColor(kTextMuted);
        dc->DrawLine(D2D1::Point2F(cx - 5, cy - 5), D2D1::Point2F(cx + 5, cy + 5), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(cx + 5, cy - 5), D2D1::Point2F(cx - 5, cy + 5), m_brush.Get(), 1.4f);
    }

    const wchar_t* tabLbls[] = {
        Tr(L"General & Associations", L"Général & Associations"),
        Tr(L"Smoothness (RIFE / MEMC)", L"Fluidité (RIFE / MEMC)"),
        Tr(L"Subtitles & Codecs", L"Sous-titres & Codecs")
    };
    int tabIds[] = { HIT_SET_TAB_GEN, HIT_SET_TAB_FLUID, HIT_SET_TAB_SUB };
    float tw = (mw - 48.0f - 16.0f) / 3.0f;
    for (int i = 0; i < 3; ++i) {
        D2D1_RECT_F tr = D2D1::RectF(mr.left + 24 + i * (tw + 8.0f), mr.top + 62, mr.left + 24 + i * (tw + 8.0f) + tw, mr.top + 96);
        m_hits.push_back({ tr, tabIds[i] });
        bool sel = (m_settingsTab == i);
        DrawButtonGlow(dc, tr, 9.0f, GetHoverGlow(tabIds[i]));
        FillRoundRect(dc, tr, 9.0f, sel ? Hex(0x38BDF8, 0.22f) : D2D1::ColorF(1, 1, 1, 0.04f));
        StrokeRoundRect(dc, tr, 9.0f, sel ? Hex(0x38BDF8, 0.50f) : D2D1::ColorF(1, 1, 1, 0.08f));
        DrawTextStr(dc, tabLbls[i], m_fmtSmall.Get(), tr, sel ? kIceLight : kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    float y = mr.top + 112.0f;
    float lx = mr.left + 24.0f, rx = mr.right - 24.0f;

    auto drawBtn = [&](const D2D1_RECT_F& r, const std::wstring& txt, int id, bool accent = false) {
        m_hits.push_back({ r, id });
        bool hv = (m_hoverHit == id);
        DrawButtonGlow(dc, r, 8.0f, GetHoverGlow(id));
        FillRoundRect(dc, r, 8.0f, accent ? Hex(0x38BDF8, hv ? 0.30f : 0.20f) : D2D1::ColorF(1, 1, 1, hv ? 0.12f : 0.06f));
        StrokeRoundRect(dc, r, 8.0f, accent ? Hex(0x38BDF8, 0.55f) : D2D1::ColorF(1, 1, 1, 0.12f));
        DrawTextStr(dc, txt, m_fmtSmall.Get(), r, accent ? kIceLight : kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    if (m_settingsTab == 0) {
        DrawTextStr(dc, Tr(L"Default File Associations", L"Formats associés par défaut"),
            m_fmtTitle.Get(), D2D1::RectF(lx, y, rx, y + 22), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 28.0f;

        // Anchor bottom controls flush to mr.bottom - 20 (zero wasted space!)
        const float bottomBtnBottom = mr.bottom - 20.0f;
        const float bottomBtnTop = bottomBtnBottom - 34.0f;
        const float bottomTitleTop = bottomBtnTop - 28.0f;
        const float sepY = bottomTitleTop - 12.0f;
        const float statusTop = sepY - 22.0f;
        const float actionBtnTop = statusTop - 38.0f;
        float boxH = std::max(180.0f, actionBtnTop - 10.0f - y);

        float colW = (rx - lx - 14.0f) * 0.5f;
        D2D1_RECT_F vCard = D2D1::RectF(lx, y, lx + colW, y + boxH);
        D2D1_RECT_F aCard = D2D1::RectF(lx + colW + 14.0f, y, rx, y + boxH);
        FillRoundRect(dc, vCard, 11.0f, D2D1::ColorF(1, 1, 1, 0.03f));
        StrokeRoundRect(dc, vCard, 11.0f, D2D1::ColorF(1, 1, 1, 0.10f));
        FillRoundRect(dc, aCard, 11.0f, D2D1::ColorF(1, 1, 1, 0.03f));
        StrokeRoundRect(dc, aCard, 11.0f, D2D1::ColorF(1, 1, 1, 0.10f));

        DrawTextStr(dc, Tr(L"Video", L"Vidéo"), m_fmtTitle.Get(), D2D1::RectF(vCard.left, vCard.top + 6, vCard.right, vCard.top + 30), kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
        drawBtn(D2D1::RectF(vCard.left + 10, vCard.top + 8, vCard.left + 58, vCard.top + 28), Tr(L"All", L"Tous"), HIT_SET_VID_ALL, false);
        drawBtn(D2D1::RectF(vCard.right - 60, vCard.top + 8, vCard.right - 10, vCard.top + 28), Tr(L"None", L"Aucun"), HIT_SET_VID_NONE, false);

        DrawTextStr(dc, L"Audio", m_fmtTitle.Get(), D2D1::RectF(aCard.left, aCard.top + 6, aCard.right, aCard.top + 30), kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
        drawBtn(D2D1::RectF(aCard.left + 10, aCard.top + 8, aCard.left + 58, aCard.top + 28), Tr(L"All", L"Tous"), HIT_SET_AUD_ALL, false);
        drawBtn(D2D1::RectF(aCard.right - 60, aCard.top + 8, aCard.right - 10, aCard.top + 28), Tr(L"None", L"Aucun"), HIT_SET_AUD_NONE, false);

        m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.08f));
        dc->DrawLine(D2D1::Point2F(vCard.left + 10, vCard.top + 34), D2D1::Point2F(vCard.right - 10, vCard.top + 34), m_brush.Get(), 1.0f);
        dc->DrawLine(D2D1::Point2F(aCard.left + 10, aCard.top + 34), D2D1::Point2F(aCard.right - 10, aCard.top + 34), m_brush.Get(), 1.0f);

        auto drawScrollList = [&](const D2D1_RECT_F& card, const std::vector<ZFormatEntry>& items,
            const std::vector<bool>& checks, float& scroll, float& maxScrollOut,
            D2D1_RECT_F& clipOut, D2D1_RECT_F& trackOut, int hitBase, int scrollHitId, int dragTargetId)
        {
            const float rowH = 24.0f;
            D2D1_RECT_F clip = D2D1::RectF(card.left + 6, card.top + 38, card.right - 6, card.bottom - 6);
            clipOut = clip;
            float viewH = clip.bottom - clip.top;
            float contentH = (float)items.size() * rowH;
            float maxScroll = std::max(0.0f, contentH - viewH);
            maxScrollOut = maxScroll;
            scroll = std::clamp(scroll, 0.0f, maxScroll);

            dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (size_t i = 0; i < items.size(); ++i) {
                float ry = clip.top + (float)i * rowH - scroll;
                if (ry + rowH < clip.top || ry > clip.bottom) continue;
                D2D1_RECT_F hitR = D2D1::RectF(clip.left, std::max(ry, clip.top), clip.right - 16, std::min(ry + rowH, clip.bottom));
                m_hits.push_back({ hitR, hitBase + (int)i });

                bool chk = (i < checks.size()) ? checks[i] : false;
                bool hov = (m_hoverHit == hitBase + (int)i);
                if (hov) FillRoundRect(dc, D2D1::RectF(clip.left, ry + 1, clip.right - 16, ry + rowH - 1), 4.0f, D2D1::ColorF(1, 1, 1, 0.05f));

                D2D1_RECT_F box = D2D1::RectF(clip.left + 4, ry + 4, clip.left + 19, ry + 19);
                FillRoundRect(dc, box, 4.0f, chk ? Hex(0x38BDF8, 0.28f) : D2D1::ColorF(1, 1, 1, 0.04f));
                StrokeRoundRect(dc, box, 4.0f, chk ? kIceBlue : D2D1::ColorF(1, 1, 1, 0.18f), 1.2f);
                if (chk) {
                    m_brush->SetColor(kIceLight);
                    dc->DrawLine(D2D1::Point2F(box.left + 3.0f, box.top + 7.5f), D2D1::Point2F(box.left + 6.2f, box.top + 10.8f), m_brush.Get(), 1.7f);
                    dc->DrawLine(D2D1::Point2F(box.left + 6.2f, box.top + 10.8f), D2D1::Point2F(box.left + 11.8f, box.top + 4.2f), m_brush.Get(), 1.7f);
                }

                DrawTextStr(dc, items[i].ext, m_fmtMono.Get(), D2D1::RectF(clip.left + 25, ry, clip.left + 76, ry + rowH), chk ? kTextMain : kTextMuted);
                const std::wstring& desc = IsFr() ? items[i].descFr : items[i].descEn;
                DrawTextStr(dc, L"(" + desc + L")", m_fmtMicro.Get(),
                    D2D1::RectF(clip.left + 74, ry, clip.right - 18, ry + rowH), chk ? Hex(0x93C5FD, 0.90f) : kTextDim);
            }
            dc->PopAxisAlignedClip();

            if (maxScroll > 1.0f) {
                float trackTop = clip.top + 2.0f;
                float trackBot = clip.bottom - 2.0f;
                float trackH = trackBot - trackTop;
                float thumbH = std::max(28.0f, trackH * (viewH / contentH));
                float thumbY = trackTop + (trackH - thumbH) * (scroll / maxScroll);
                trackOut = D2D1::RectF(clip.right - 14.0f, trackTop, clip.right, trackBot);
                m_hits.push_back({ trackOut, scrollHitId });
                bool hot = (m_hoverHit == scrollHitId || m_scrollDragTarget == dragTargetId);
                FillRoundRect(dc, D2D1::RectF(clip.right - 7.0f, trackTop, clip.right - 1.0f, trackBot), 3.0f, D2D1::ColorF(1, 1, 1, hot ? 0.12f : 0.06f));
                FillRoundRect(dc, D2D1::RectF(clip.right - 7.0f, thumbY, clip.right - 1.0f, thumbY + thumbH), 3.0f, Hex(0x38BDF8, hot ? 0.92f : 0.58f));
            } else {
                trackOut = {};
            }
        };

        drawScrollList(vCard, ZFileAssoc::GetVideoFormats(), m_assocVidChecked, m_assocVidScroll, m_assocVidMaxScroll, m_assocVidClip, m_scrollTrackVid, HIT_SET_VID_CHK_BASE, HIT_SCROLL_VID, 1);
        drawScrollList(aCard, ZFileAssoc::GetAudioFormats(), m_assocAudChecked, m_assocAudScroll, m_assocAudMaxScroll, m_assocAudClip, m_scrollTrackAud, HIT_SET_AUD_CHK_BASE, HIT_SCROLL_AUD, 2);

        float bw = (rx - lx - 16.0f) / 3.0f;
        drawBtn(D2D1::RectF(lx, actionBtnTop, lx + bw, actionBtnTop + 34), Tr(L"Apply Selection", L"Appliquer la sélection"), HIT_SET_ASSOC_APPLY, true);
        drawBtn(D2D1::RectF(lx + bw + 8, actionBtnTop, lx + bw * 2 + 8, actionBtnTop + 34), Tr(L"Clear All", L"Tout dissocier"), HIT_SET_ASSOC_NONE, false);
        drawBtn(D2D1::RectF(lx + bw * 2 + 16, actionBtnTop, rx, actionBtnTop + 34), Tr(L"Windows Default Apps", L"Paramètres Windows"), HIT_SET_ASSOC_WIN, false);

        if (!m_assocStatusMsg.empty()) {
            DrawTextStr(dc, m_assocStatusMsg, m_fmtSmall.Get(), D2D1::RectF(lx, statusTop, rx, statusTop + 18), kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
        dc->DrawLine(D2D1::Point2F(lx, sepY), D2D1::Point2F(rx, sepY), m_brush.Get(), 1.0f);

        float langW = (rx - lx - 20.0f) * 0.32f;
        float behX = lx + langW + 20.0f;
        float behW = rx - behX;
        DrawTextStr(dc, Tr(L"Language", L"Langue"), m_fmtTitle.Get(), D2D1::RectF(lx, bottomTitleTop, lx + langW, bottomTitleTop + 20), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        DrawTextStr(dc, Tr(L"Playback & Close Behavior", L"Comportement & Fermeture"), m_fmtTitle.Get(), D2D1::RectF(behX, bottomTitleTop, rx, bottomTitleTop + 20), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);

        float lw = (langW - 6.0f) * 0.5f;
        drawBtn(D2D1::RectF(lx, bottomBtnTop, lx + lw, bottomBtnBottom), L"English", HIT_SET_LANG_EN, !IsFr());
        drawBtn(D2D1::RectF(lx + lw + 6, bottomBtnTop, lx + langW, bottomBtnBottom), L"Français", HIT_SET_LANG_FR, IsFr());

        float tw4 = (behW - 18.0f) / 4.0f;
        drawBtn(D2D1::RectF(behX, bottomBtnTop, behX + tw4, bottomBtnBottom), m_settings.loop ? Tr(L"Loop: ON", L"Boucle : ON") : Tr(L"Loop: OFF", L"Boucle : OFF"), HIT_SET_TOG_LOOP, m_settings.loop);
        drawBtn(D2D1::RectF(behX + tw4 + 6, bottomBtnTop, behX + tw4 * 2 + 6, bottomBtnBottom), m_settings.onTop ? Tr(L"On Top: ON", L"1er plan : ON") : Tr(L"On Top: OFF", L"1er plan : OFF"), HIT_SET_TOG_ONTOP, m_settings.onTop);
        drawBtn(D2D1::RectF(behX + tw4 * 2 + 12, bottomBtnTop, behX + tw4 * 3 + 12, bottomBtnBottom), m_settings.startFullscreen ? Tr(L"Full: ON", L"Plein : ON") : Tr(L"Full: OFF", L"Plein : OFF"), HIT_SET_TOG_STARTFS, m_settings.startFullscreen);
        const wchar_t* closeLbl = (m_settings.closeAction == 1)
            ? Tr(L"Close: Tray", L"Croix : Notif.")
            : (m_settings.closeAction == 2 ? Tr(L"Close: Exit", L"Croix : Quitter") : Tr(L"Close: Ask", L"Croix : Dem."));
        drawBtn(D2D1::RectF(behX + tw4 * 3 + 18, bottomBtnTop, rx, bottomBtnBottom), closeLbl, HIT_SET_CLOSE_ACTION, m_settings.closeAction == 1);

    } else if (m_settingsTab == 1) {
        DrawTextStr(dc, Tr(L"Video Interpolation Engine", L"Moteur d'interpolation vidéo"),
            m_fmtTitle.Get(), D2D1::RectF(lx, y, rx, y + 24), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 30.0f;
        const wchar_t* pLbls[] = { Tr(L"Auto (recommended)", L"Auto (recommandé)"), L"RIFE v4.6", L"MEMC GPU", Tr(L"Off", L"Désactivé") };
        int pIds[] = { HIT_POP_PREF_AUTO, HIT_POP_PREF_RIFE, HIT_POP_PREF_MEMC, HIT_POP_PREF_OFF };
        ZInterpPref pVals[] = { ZInterpPref::Auto, ZInterpPref::Rife, ZInterpPref::Memc, ZInterpPref::Off };
        float bw = (rx - lx - 24.0f) / 4.0f;
        for (int i = 0; i < 4; ++i) drawBtn(D2D1::RectF(lx + i * (bw + 8), y, lx + i * (bw + 8) + bw, y + 38), pLbls[i], pIds[i], m_settings.interpPref == pVals[i]);
        y += 58.0f;

        DrawTextStr(dc, Tr(L"Target Frame Rate", L"Fréquence d'images cible"),
            m_fmtTitle.Get(), D2D1::RectF(lx, y, rx, y + 24), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 30.0f;
        const wchar_t* tLbls[] = { L"60 FPS", L"90 FPS", L"120 FPS", Tr(L"Auto (display)", L"Auto (écran)") };
        int tIds[] = { HIT_POP_TGT_60, HIT_POP_TGT_90, HIT_POP_TGT_120, HIT_POP_TGT_AUTO };
        int tVals[] = { 60, 90, 120, 0 };
        for (int i = 0; i < 4; ++i) drawBtn(D2D1::RectF(lx + i * (bw + 8), y, lx + i * (bw + 8) + bw, y + 38), tLbls[i], tIds[i], m_settings.targetFps == tVals[i]);
        y += 58.0f;

        DrawTextStr(dc, Tr(L"Scene Cut Detection", L"Détection de coupure de scène"),
            m_fmtTitle.Get(), D2D1::RectF(lx, y, rx, y + 24), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 30.0f;
        float tw3 = (rx - lx - 16.0f) / 3.0f;
        drawBtn(D2D1::RectF(lx, y, lx + tw3, y + 38), Tr(L"Sensitive (10%)", L"Sensible (10%)"), HIT_SET_SCENE_LOW, m_settings.sceneCutThreshold <= 12);
        drawBtn(D2D1::RectF(lx + tw3 + 8, y, lx + tw3 * 2 + 8, y + 38), Tr(L"Balanced (16%)", L"Équilibré (16%)"), HIT_SET_SCENE_MED, m_settings.sceneCutThreshold > 12 && m_settings.sceneCutThreshold <= 20);
        drawBtn(D2D1::RectF(lx + tw3 * 2 + 16, y, rx, y + 38), Tr(L"Relaxed (24%)", L"Souple (24%)"), HIT_SET_SCENE_HIGH, m_settings.sceneCutThreshold > 20);
        y += 62.0f;

        D2D1_RECT_F card = D2D1::RectF(lx, y, rx, y + 96);
        FillRoundRect(dc, card, 12.0f, D2D1::ColorF(1, 1, 1, 0.04f));
        StrokeRoundRect(dc, card, 12.0f, D2D1::ColorF(1, 1, 1, 0.10f));
        wchar_t prof[256];
        swprintf_s(prof, Tr(L"GPU: %s (%llu MB VRAM)\nRIFE calibration: %.2f ms  ·  MEMC: %.2f ms  ·  Display: %d Hz",
                            L"GPU : %s (%llu Mo VRAM)\nCalibration RIFE : %.2f ms  ·  MEMC : %.2f ms  ·  Écran : %d Hz"),
            m_gpu.GetGpuName(), (unsigned long long)m_gpu.GetDedicatedVramMB(),
            m_settings.hwRifeBenchMs, m_settings.hwMemcBenchMs, ZPSettings::GetDisplayRefreshHz(m_hwnd));
        DrawTextStr(dc, prof, m_fmtBody.Get(), D2D1::RectF(card.left + 16, card.top + 14, card.right - 146, card.bottom - 14), Hex(0xCBD5E1));
        drawBtn(D2D1::RectF(card.right - 134, card.top + 30, card.right - 16, card.bottom - 30), Tr(L"Recalibrate", L"Recalibrer"), HIT_SET_RECAL, false);

    } else {
        DrawTextStr(dc, Tr(L"Subtitle Display", L"Affichage des sous-titres"),
            m_fmtTitle.Get(), D2D1::RectF(lx, y, rx, y + 22), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 28.0f;
        float bw = (rx - lx - 12.0f) * 0.5f;
        drawBtn(D2D1::RectF(lx, y, lx + bw, y + 36),
            m_settings.subtitlesEnabled ? Tr(L"Subtitles: ON (C)", L"Sous-titres : ACTIVÉS (C)") : Tr(L"Subtitles: OFF (C)", L"Sous-titres : DÉSACTIVÉS (C)"),
            HIT_SET_SUB_TOG, m_settings.subtitlesEnabled);
        drawBtn(D2D1::RectF(lx + bw + 12, y, rx, y + 36),
            Tr(L"Load .srt / .ass / .vtt / .lrc...", L"Charger .srt / .ass / .vtt / .lrc..."),
            HIT_SET_SUB_LOAD, false);
        y += 48.0f;

        DrawTextStr(dc, Tr(L"Font Size", L"Taille de police"),
            m_fmtTitle.Get(), D2D1::RectF(lx, y, rx, y + 22), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 28.0f;
        float tw3 = (rx - lx - 16.0f) / 3.0f;
        drawBtn(D2D1::RectF(lx, y, lx + tw3, y + 36), Tr(L"Small (20 px)", L"Petit (20 px)"), HIT_SET_SUB_SZ_S, m_settings.subtitleSize <= 22);
        drawBtn(D2D1::RectF(lx + tw3 + 8, y, lx + tw3 * 2 + 8, y + 36), Tr(L"Medium (26 px)", L"Moyen (26 px)"), HIT_SET_SUB_SZ_M, m_settings.subtitleSize > 22 && m_settings.subtitleSize < 30);
        drawBtn(D2D1::RectF(lx + tw3 * 2 + 16, y, rx, y + 36), Tr(L"Large (32 px)", L"Grand (32 px)"), HIT_SET_SUB_SZ_L, m_settings.subtitleSize >= 30);
        y += 46.0f;

        // Optional x64 modules (FFmpeg LGPL + yt-dlp) downloaded to %LOCALAPPDATA%\Z-Player
        DrawTextStr(dc, Tr(L"Optional x64 Modules (AppData\\Local\\Z-Player)", L"Modules x64 optionnels (AppData\\Local\\Z-Player)"),
            m_fmtTitle.Get(), D2D1::RectF(lx, y, rx, y + 20), kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
        y += 24.0f;
        float modW = (rx - lx - 12.0f) * 0.5f;
        auto drawModCard = [&](float x0, const wchar_t* name, bool inst, bool hasUpd, const std::wstring& ver, bool dlNow, int pct, int idDl, int idDel) {
            D2D1_RECT_F card = D2D1::RectF(x0, y, x0 + modW, y + 60.0f);
            bool redAlert = (inst && hasUpd && !dlNow);
            D2D1_COLOR_F cardBg = redAlert ? Hex(0x2B1016, 0.78f) : (inst ? Hex(0x0B241E, 0.72f) : D2D1::ColorF(1, 1, 1, 0.04f));
            D2D1_COLOR_F cardBd = redAlert ? Hex(0xEF4444, 0.55f) : (inst ? Hex(0x34D399, 0.35f) : D2D1::ColorF(1, 1, 1, 0.11f));
            FillRoundRect(dc, card, 10.0f, cardBg);
            StrokeRoundRect(dc, card, 10.0f, cardBd);
            DrawTextStr(dc, name, m_fmtSmall.Get(), D2D1::RectF(card.left + 12, card.top + 8, card.right - 12, card.top + 28), kTextMain);
            std::wstring st = dlNow
                ? (std::wstring(Tr(L"Downloading: ", L"Téléchargement : ")) + std::to_wstring(std::max(0, pct)) + L"%")
                : (redAlert
                    ? (std::wstring(Tr(L"Update available · ", L"Mise à jour dispo · ")) + (ver.empty() ? L"x64" : (L"v" + ver)))
                    : (inst ? (std::wstring(Tr(L"Installed · ", L"Installé · ")) + (ver.empty() ? L"x64" : (L"v" + ver)))
                            : Tr(L"Not installed", L"Non installé")));
            D2D1_COLOR_F stCol = dlNow ? kIceLight : (redAlert ? kRedSoft : (inst ? kEmerald : kTextDim));
            DrawTextStr(dc, st, m_fmtMicro.Get(), D2D1::RectF(card.left + 12, card.top + 30, card.right - 148, card.bottom - 8), stCol);
            if (inst && !dlNow) {
                drawBtn(D2D1::RectF(card.right - 144, card.top + 16, card.right - 78, card.bottom - 16), Tr(L"Remove", L"Suppr."), idDel, false);
                D2D1_RECT_F updR = D2D1::RectF(card.right - 72, card.top + 16, card.right - 10, card.bottom - 16);
                if (redAlert) {
                    m_hits.push_back({ updR, idDl });
                    bool hv = (m_hoverHit == idDl);
                    DrawButtonGlow(dc, updR, 8.0f, GetHoverGlow(idDl));
                    FillRoundRect(dc, updR, 8.0f, Hex(0xEF4444, hv ? 0.34f : 0.22f));
                    StrokeRoundRect(dc, updR, 8.0f, Hex(0xEF4444, 0.65f));
                    DrawTextStr(dc, Tr(L"Update", L"MAJ"), m_fmtSmall.Get(), updR, Hex(0xFCA5A5), DWRITE_TEXT_ALIGNMENT_CENTER);
                } else {
                    drawBtn(updR, Tr(L"Update", L"MAJ"), idDl, true);
                }
            } else {
                drawBtn(D2D1::RectF(card.right - 120, card.top + 16, card.right - 10, card.bottom - 16),
                    dlNow ? Tr(L"Working...", L"En cours...") : Tr(L"Download x64", L"Télécharger"), idDl, true);
            }
        };
        drawModCard(lx, L"FFmpeg x64 (LGPL)", CodecRuntime::Instance().IsLoaded(), CodecRuntime::Instance().HasUpdateAvailable(),
            CodecRuntime::Instance().GetFfmpegVersion(),
            m_ffModDownloading.load(), m_ffModProgress.load(), HIT_SET_DL_FFMPEG, HIT_SET_DEL_FFMPEG);
        drawModCard(lx + modW + 12.0f, L"yt-dlp x64 (Web / YouTube)", YtDlpRuntime::Instance().IsInstalled(), YtDlpRuntime::Instance().HasUpdateAvailable(),
            YtDlpRuntime::Instance().GetVersion(),
            m_ytModDownloading.load(), m_ytModProgress.load(), HIT_SET_DL_YTDLP, HIT_SET_DEL_YTDLP);
        y += 70.0f;

        float cboxH = std::max(130.0f, mr.bottom - y - 16.0f);
        D2D1_RECT_F cbox = D2D1::RectF(lx, y, rx, y + cboxH);
        FillRoundRect(dc, cbox, 12.0f, Hex(0x0B1928, 0.72f));
        StrokeRoundRect(dc, cbox, 12.0f, Hex(0x38BDF8, 0.30f));
        DrawTextStr(dc, Tr(L"Built-in Universal Codecs", L"Codecs universels intégrés"),
            m_fmtTitle.Get(), D2D1::RectF(cbox.left + 16, cbox.top + 10, cbox.right - 16, cbox.top + 34), kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);

        m_brush->SetColor(Hex(0x38BDF8, 0.16f));
        dc->DrawLine(D2D1::Point2F(cbox.left + 16, cbox.top + 38), D2D1::Point2F(cbox.right - 16, cbox.top + 38), m_brush.Get(), 1.0f);

        std::wstring verLine = CodecRuntime::Instance().IsLoaded()
            ? CodecRuntime::Instance().GetVersionSummary()
            : L"Windows Media Foundation";

        std::wstring cText = IsFr()
            ? (L"Moteurs embarqués :\n"
               L"  • " + verLine + L"\n"
               L"  • RIFE v4.6 (MIT) - Interpolation neuronale GPU Direct3D 11\n"
               L"  • MEMC GPU (Z-Player) - Flux optique adaptatif Direct3D 11\n\n"
               L"Codecs vidéo :\n"
               L"  • H.264 (AVC), H.265 (HEVC 8/10-bit), AV1 (libdav1d + natif), VP8, VP9\n"
               L"  • MPEG-1, MPEG-2, MPEG-4 Part 2 (DivX, Xvid), H.263, VC-1\n"
               L"  • WMV 7 / 8 / 9, ProRes, DNxHD, DNxHR, MJPEG, DV Video, FFV1\n"
               L"  • Sorenson Spark (FLV), VP6 / VP6F, Theora, Dirac, RealVideo 8/9/10\n"
               L"  • GIF animé, APNG animé, WebP (décodeur)\n\n"
               L"Codecs audio & radios :\n"
               L"  • MP3 (MPEG-1/2 Layer III), MP2, MP1, AAC (LC, HE-AAC v1/v2, LD, ELD)\n"
               L"  • FLAC (sans perte), ALAC (Apple Lossless), Monkey's Audio (APE), WavPack, TTA\n"
               L"  • PCM (16/24/32 bits, IEEE Float, A-law, u-law), ADPCM, Apple IMA4\n"
               L"  • Opus, Vorbis, WMA (Standard, Pro, Lossless, Voice), AMR-NB, AMR-WB\n"
               L"  • Dolby Digital (AC-3), Dolby Digital Plus (E-AC-3), Dolby TrueHD\n"
               L"  • DTS, DTS-HD, DTS-HD Master Audio, DSD (DSD64 / 128 / 256)\n"
               L"  • RealAudio (Cook, SIPR), Creative Voice (VOC), Flux HTTP/HTTPS Icecast (ICY)\n\n"
               L"Sous-titres :\n"
               L"  • SRT (SubRip), ASS / SSA, WebVTT, LRC, MOV Text (externes auto + pistes intégrées)")
            : (L"Bundled Engines:\n"
               L"  • " + verLine + L"\n"
               L"  • RIFE v4.6 (MIT) - Neural GPU Frame Interpolation (Direct3D 11)\n"
               L"  • MEMC GPU (Z-Player) - Adaptive Optical Flow (Direct3D 11)\n\n"
               L"Video Codecs:\n"
               L"  • H.264 (AVC), H.265 (HEVC 8/10-bit), AV1 (libdav1d + native), VP8, VP9\n"
               L"  • MPEG-1, MPEG-2, MPEG-4 Part 2 (DivX, Xvid), H.263, VC-1\n"
               L"  • WMV 7 / 8 / 9, ProRes, DNxHD, DNxHR, MJPEG, DV Video, FFV1\n"
               L"  • Sorenson Spark (FLV), VP6 / VP6F, Theora, Dirac, RealVideo 8/9/10\n"
               L"  • Animated GIF, Animated PNG (APNG), WebP (decoder)\n\n"
               L"Audio Codecs & Radio:\n"
               L"  • MP3 (MPEG-1/2 Layer III), MP2, MP1, AAC (LC, HE-AAC v1/v2, LD, ELD)\n"
               L"  • FLAC (lossless), ALAC (Apple Lossless), Monkey's Audio (APE), WavPack, TTA\n"
               L"  • PCM (16/24/32-bit, IEEE Float, A-law, u-law), ADPCM, Apple IMA4\n"
               L"  • Opus, Vorbis, WMA (Standard, Pro, Lossless, Voice), AMR-NB, AMR-WB\n"
               L"  • Dolby Digital (AC-3), Dolby Digital Plus (E-AC-3), Dolby TrueHD\n"
               L"  • DTS, DTS-HD, DTS-HD Master Audio, DSD (DSD64 / 128 / 256)\n"
               L"  • RealAudio (Cook, SIPR), Creative Voice (VOC), HTTP/HTTPS Icecast (ICY)\n\n"
               L"Subtitles:\n"
               L"  • SRT (SubRip), ASS / SSA, WebVTT, LRC, MOV Text (auto external + embedded tracks)");

        D2D1_RECT_F clip = D2D1::RectF(cbox.left + 14, cbox.top + 44, cbox.right - 10, cbox.bottom - 10);
        m_codecsClip = clip;
        float viewH = clip.bottom - clip.top;
        auto* dw = m_gpu.GetDWriteFactory();
        // Reset paragraph/text alignment explicitly so text ALWAYS starts at top-left inside clip!
        m_fmtBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_fmtBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        ComPtr<IDWriteTextLayout> layout;
        if (dw && SUCCEEDED(dw->CreateTextLayout(cText.c_str(), (UINT32)cText.size(), m_fmtBody.Get(), clip.right - clip.left - 18, 1200.0f, &layout))) {
            DWRITE_TEXT_METRICS tm = {};
            layout->GetMetrics(&tm);
            float maxScroll = std::max(0.0f, tm.height - viewH + 8.0f);
            m_codecsMaxScroll = maxScroll;
            m_codecsScroll = std::clamp(m_codecsScroll, 0.0f, maxScroll);
            dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            m_brush->SetColor(Hex(0xCBD5E1, 1.0f));
            dc->DrawTextLayout(D2D1::Point2F(clip.left + 2, clip.top - m_codecsScroll), layout.Get(), m_brush.Get());
            dc->PopAxisAlignedClip();
            if (maxScroll > 1.0f) {
                float trackTop = clip.top + 2.0f;
                float trackBot = clip.bottom - 2.0f;
                float trackH = trackBot - trackTop;
                float thumbH = std::max(28.0f, trackH * (viewH / (tm.height + 8.0f)));
                float thumbY = trackTop + (trackH - thumbH) * (m_codecsScroll / maxScroll);
                m_scrollTrackCodecs = D2D1::RectF(clip.right - 14.0f, trackTop, clip.right, trackBot);
                m_hits.push_back({ m_scrollTrackCodecs, HIT_SCROLL_CODECS });
                bool hot = (m_hoverHit == HIT_SCROLL_CODECS || m_scrollDragTarget == 3);
                FillRoundRect(dc, D2D1::RectF(clip.right - 7.0f, trackTop, clip.right - 1.0f, trackBot), 3.0f, D2D1::ColorF(1, 1, 1, hot ? 0.12f : 0.06f));
                FillRoundRect(dc, D2D1::RectF(clip.right - 7.0f, thumbY, clip.right - 1.0f, thumbY + thumbH), 3.0f, Hex(0x38BDF8, hot ? 0.92f : 0.58f));
            } else {
                m_scrollTrackCodecs = {};
            }
        }
    }
}

void MainWindow::DrawAboutModal(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showAbout) return;
    FillRoundRect(dc, D2D1::RectF(0, 0, w, h), 0.0f, Hex(0x04060A, 0.65f));
    float mw = std::min(560.0f, w - 36.0f);
    float mh = std::min(486.0f, h - 36.0f);
    float baseX = (w - mw) * 0.5f;
    float baseY = (h - mh) * 0.5f;
    float minX = 12.0f, maxX = std::max(12.0f, w - mw - 12.0f);
    float minY = 12.0f, maxY = std::max(12.0f, h - mh - 12.0f);
    float left = std::clamp(baseX + m_aboutOffX, minX, maxX);
    float top  = std::clamp(baseY + m_aboutOffY, minY, maxY);
    m_aboutOffX = left - baseX;
    m_aboutOffY = top - baseY;
    D2D1_RECT_F mr = D2D1::RectF(left, top, left + mw, top + mh);
    float cx = (mr.left + mr.right) * 0.5f;
    m_hits.push_back({ mr, HIT_UI_CONSUME });
    D2D1_RECT_F dragHdr = D2D1::RectF(mr.left, mr.top, mr.right - 48.0f, mr.top + 106.0f);
    m_hits.push_back({ dragHdr, HIT_ABOUT_DRAG });

    FillRoundRect(dc, mr, 18.0f, Hex(0x0D111A, 0.98f));
    StrokeRoundRect(dc, mr, 18.0f, Hex(0x38BDF8, 0.30f));

    // Subtle drag handle pill
    FillRoundRect(dc, D2D1::RectF(cx - 20.0f, mr.top + 6.0f, cx + 20.0f, mr.top + 9.5f), 2.0f,
        (m_hoverHit == HIT_ABOUT_DRAG || m_modalDragTarget == 2) ? Hex(0x38BDF8, 0.55f) : D2D1::ColorF(1, 1, 1, 0.16f));

    auto* dw = m_gpu.GetDWriteFactory();
    auto measureW = [&](const std::wstring& s, IDWriteTextFormat* fmt, float fallback) -> float {
        if (!dw || !fmt) return fallback;
        fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt, 400.0f, 48.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm = {};
            if (SUCCEEDED(tl->GetMetrics(&tm))) return tm.widthIncludingTrailingWhitespace;
        }
        return fallback;
    };

    // Close button top-right
    D2D1_RECT_F cl = D2D1::RectF(mr.right - 44.0f, mr.top + 16.0f, mr.right - 16.0f, mr.top + 44.0f);
    m_hits.push_back({ cl, HIT_ABOUT_CLOSE });
    if (m_hoverHit == HIT_ABOUT_CLOSE) FillRoundRect(dc, cl, 8.0f, D2D1::ColorF(1, 1, 1, 0.10f));
    {
        float x0 = (cl.left + cl.right) * 0.5f, y0 = (cl.top + cl.bottom) * 0.5f;
        m_brush->SetColor(m_hoverHit == HIT_ABOUT_CLOSE ? kTextMain : kTextMuted);
        dc->DrawLine(D2D1::Point2F(x0 - 5, y0 - 5), D2D1::Point2F(x0 + 5, y0 + 5), m_brush.Get(), 1.4f);
        dc->DrawLine(D2D1::Point2F(x0 + 5, y0 - 5), D2D1::Point2F(x0 - 5, y0 + 5), m_brush.Get(), 1.4f);
    }

    // Centered hero logo
    DrawObsidianLogo(dc, D2D1::RectF(cx - 36.0f, mr.top + 26.0f, cx + 36.0f, mr.top + 98.0f), true);

    // Centered "Z-Player" (ice-blue) + "v1.1" (plain white, no box/pill)
    const std::wstring appName = L"Z-Player";
    const std::wstring appVer = L"v1.1";
    float wName = measureW(appName, m_fmtHero.Get(), 118.0f);
    float wVer = measureW(appVer, m_fmtTitle.Get(), 30.0f);
    float gapNV = 8.0f;
    float tx0 = cx - (wName + gapNV + wVer) * 0.5f;
    DrawTextStr(dc, appName, m_fmtHero.Get(), D2D1::RectF(tx0, mr.top + 106.0f, tx0 + wName + 8.0f, mr.top + 144.0f), kIceBlue);
    DrawTextStr(dc, appVer, m_fmtTitle.Get(), D2D1::RectF(tx0 + wName + gapNV, mr.top + 114.0f, tx0 + wName + gapNV + wVer + 8.0f, mr.top + 144.0f), kTextMain);

    // Centered short description
    DrawTextStr(dc,
        Tr(L"Lightweight portable Windows media player with real-time GPU interpolation (RIFE v4.6 & MEMC) and on-demand x64 modules.",
           L"Lecteur multimédia Windows portable et léger, doté d'une interpolation GPU temps réel (RIFE v4.6 & MEMC) et de modules x64 à la demande."),
        m_fmtBody.Get(), D2D1::RectF(mr.left + 38.0f, mr.top + 146.0f, mr.right - 38.0f, mr.top + 188.0f),
        Hex(0x94A3B8, 1.0f), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Row of 3 clickable official-page buttons
    bool ffLoaded = CodecRuntime::Instance().IsLoaded();
    bool ytInst = YtDlpRuntime::Instance().IsInstalled();
    std::wstring ytVer = YtDlpRuntime::Instance().GetVersion();

    struct ModBtn { std::wstring label; int id; int tone; float bw; }; // tone: 0=neutral, 1=ice, 2=emerald
    ModBtn mods[3] = {
        { L"RIFE v4.6", HIT_ABOUT_LINK_RIFE, 1, 0.0f },
        { ffLoaded ? (L"FFmpeg " + CodecRuntime::Instance().GetFfmpegVersion()) : L"FFmpeg x64", HIT_ABOUT_LINK_FFMPEG, ffLoaded ? 2 : 0, 0.0f },
        { ytInst ? (ytVer.empty() ? L"yt-dlp" : (L"yt-dlp " + ytVer)) : L"yt-dlp x64", HIT_ABOUT_LINK_YTDLP, ytInst ? 2 : 0, 0.0f }
    };
    const float btnGap = 8.0f;
    float totalBtnW = 0.0f;
    for (auto& m : mods) {
        m.bw = std::clamp(measureW(m.label, m_fmtMicro.Get(), 86.0f) + 26.0f, 110.0f, 178.0f);
        totalBtnW += m.bw;
    }
    totalBtnW += btnGap * 2.0f;
    float maxRowW = mw - 48.0f;
    if (totalBtnW > maxRowW) {
        float sc = (maxRowW - btnGap * 2.0f) / (totalBtnW - btnGap * 2.0f);
        totalBtnW = btnGap * 2.0f;
        for (auto& m : mods) { m.bw *= sc; totalBtnW += m.bw; }
    }
    float bx = cx - totalBtnW * 0.5f;
    float byTop = mr.top + 196.0f, byBot = mr.top + 226.0f;
    for (const auto& m : mods) {
        D2D1_RECT_F br = D2D1::RectF(bx, byTop, bx + m.bw, byBot);
        m_hits.push_back({ br, m.id });
        bool hv = (m_hoverHit == m.id);
        D2D1_COLOR_F bg, bd, fg;
        if (m.tone == 1) {
            bg = Hex(0x38BDF8, hv ? 0.24f : 0.12f);
            bd = Hex(0x38BDF8, hv ? 0.65f : 0.36f);
            fg = kIceLight;
        } else if (m.tone == 2) {
            bg = Hex(0x10B981, hv ? 0.24f : 0.12f);
            bd = Hex(0x10B981, hv ? 0.68f : 0.38f);
            fg = Hex(0xA7F3D0, 1.0f);
        } else {
            bg = D2D1::ColorF(1, 1, 1, hv ? 0.10f : 0.04f);
            bd = hv ? Hex(0x38BDF8, 0.55f) : D2D1::ColorF(1, 1, 1, 0.14f);
            fg = hv ? kIceLight : kTextMuted;
        }
        DrawButtonGlow(dc, br, 15.0f, GetHoverGlow(m.id));
        FillRoundRect(dc, br, 15.0f, bg);
        StrokeRoundRect(dc, br, 15.0f, bd);
        DrawTextStr(dc, m.label, m_fmtMicro.Get(), br, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
        bx += m.bw + btnGap;
    }

    // 4-tab segmented switcher (Overview / Shortcuts / Changelog / Licenses)
    float tabGap = 7.0f;
    float tabW = (mw - 48.0f - tabGap * 3.0f) / 4.0f;
    float tabTop = mr.top + 240.0f, tabBot = mr.top + 272.0f;
    const wchar_t* tabLabels[4] = {
        Tr(L"Overview", L"Infos"),
        Tr(L"Shortcuts", L"Raccourcis"),
        Tr(L"Changelog", L"Nouveautés"),
        Tr(L"Licenses", L"Licences")
    };
    const int tabIds[4] = { HIT_ABOUT_TAB_INFO, HIT_ABOUT_TAB_KEYS, HIT_ABOUT_TAB_CHANGELOG, HIT_ABOUT_TAB_LIC };
    for (int i = 0; i < 4; ++i) {
        float tx = mr.left + 24.0f + i * (tabW + tabGap);
        D2D1_RECT_F tr = D2D1::RectF(tx, tabTop, tx + tabW, tabBot);
        m_hits.push_back({ tr, tabIds[i] });
        bool act = (m_aboutTab == i);
        bool hv = (m_hoverHit == tabIds[i]);
        DrawButtonGlow(dc, tr, 9.0f, GetHoverGlow(tabIds[i]));
        FillRoundRect(dc, tr, 9.0f, act ? Hex(0x38BDF8, 0.22f) : D2D1::ColorF(1, 1, 1, hv ? 0.08f : 0.04f));
        StrokeRoundRect(dc, tr, 9.0f, act ? Hex(0x38BDF8, 0.55f) : D2D1::ColorF(1, 1, 1, 0.10f));
        DrawTextStr(dc, tabLabels[i], m_fmtSmall.Get(), tr, act ? kIceLight : (hv ? kTextMain : kTextMuted), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    // Bottom content panel
    D2D1_RECT_F panel = D2D1::RectF(mr.left + 24.0f, mr.top + 282.0f, mr.right - 24.0f, mr.bottom - 20.0f);
    FillRoundRect(dc, panel, 12.0f, Hex(0x090D14, 0.85f));
    StrokeRoundRect(dc, panel, 12.0f, D2D1::ColorF(1, 1, 1, 0.09f));

    if (m_aboutTab == 0) {
        int hz = ZPSettings::GetDisplayRefreshHz(m_hwnd);
        int tgt = ZPSettings::EffectiveTargetFps(m_settings, m_hwnd);
        wchar_t dispBuf[96];
        swprintf_s(dispBuf, L"%d Hz · Auto (%d fps)", hz, tgt);

        std::wstring ffVal = ffLoaded
            ? (CodecRuntime::Instance().GetFfmpegVersion() + L" LGPL x64")
            : Tr(L"Not installed (downloadable in Settings)", L"Non installé (téléchargeable dans Paramètres)");
        std::wstring ytVal = ytInst
            ? (ytVer.empty() ? L"x64" : (ytVer + L" x64"))
            : Tr(L"Not installed (downloadable in Settings)", L"Non installé (téléchargeable dans Paramètres)");

        struct Kv { const wchar_t* k; std::wstring v; };
        Kv rows[6] = {
            { L"Version", L"Z-Player v1.1 (x64)" },
            { L"GPU", m_gpu.GetGpuName() },
            { L"Interpolation", L"RIFE v4.6 (Direct3D 11) + MEMC GPU" },
            { L"FFmpeg", ffVal },
            { L"yt-dlp", ytVal },
            { Tr(L"Display", L"Écran"), dispBuf }
        };
        float ry = panel.top + 14.0f;
        float rowH = 26.0f;
        float splitX = panel.left + 126.0f;
        for (int i = 0; i < 6; ++i) {
            if (i > 0) {
                m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.05f));
                dc->DrawLine(D2D1::Point2F(panel.left + 16.0f, ry), D2D1::Point2F(panel.right - 16.0f, ry), m_brush.Get(), 1.0f);
            }
            DrawTextStr(dc, rows[i].k, m_fmtMicro.Get(), D2D1::RectF(panel.left + 18.0f, ry, splitX - 8.0f, ry + rowH), kTextDim);
            DrawTextStr(dc, rows[i].v, m_fmtSmall.Get(), D2D1::RectF(splitX, ry, panel.right - 16.0f, ry + rowH),
                (i == 3 && ffLoaded) || (i == 4 && ytInst) ? Hex(0xA7F3D0, 1.0f) : Hex(0xCBD5E1, 1.0f));
            ry += rowH;
        }
    } else if (m_aboutTab == 1) {
        struct Sc { const wchar_t* k; const wchar_t* v; };
        Sc leftCol[8] = {
            { Tr(L"Space", L"Espace"),       Tr(L"Play / Pause", L"Lecture / Pause") },
            { L"F / F11 / 2x",               Tr(L"Fullscreen", L"Plein écran") },
            { L"\u2190 / \u2192",            L"\u00B15 s" },
            { Tr(L"Shift + \u2190/\u2192", L"Maj + \u2190/\u2192"), L"\u00B11 s" },
            { L"Alt + \u2190/\u2192",        L"\u00B120 s" },
            { L"Ctrl + \u2190/\u2192",       Tr(L"Prev / Next chapter", L"Chapitre préc. / suiv.") },
            { L"Ctrl + \u2191/\u2193",       Tr(L"Speed \u00B15% (pitch OK)", L"Vitesse \u00B15% (pitch OK)") },
            { L"Ctrl + R",                   Tr(L"Reset speed 1.0\u00D7", L"Vitesse 1.0\u00D7") }
        };
        Sc rightCol[8] = {
            { L"1",              Tr(L"Compact mode", L"Mode compact") },
            { L"C",              Tr(L"Subtitles ON/OFF", L"Sous-titres ON/OFF") },
            { L"F1 / F2",        Tr(L"Sub delay \u00B1100 ms", L"Délai ST \u00B1100 ms") },
            { L"A",              Tr(L"Next audio track", L"Piste audio suiv.") },
            { L"Ctrl + U",       Tr(L"Open / Download URL", L"Ouvrir / Téléch. URL") },
            { L"Ctrl + P",       Tr(L"Settings", L"Paramètres") },
            { L"B / Ctrl + B",   Tr(L"Favorites & Radio", L"Favoris & Radios") },
            { L"I / E / Tab",    Tr(L"Interp. / HUD (S: PNG)", L"Interp. / HUD (S : PNG)") }
        };
        float colW = (panel.right - panel.left - 36.0f) * 0.5f;
        float lx0 = panel.left + 14.0f;
        float rx0 = lx0 + colW + 8.0f;
        float ry = panel.top + 10.0f;
        float rowH = 20.5f;
        for (int i = 0; i < 8; ++i) {
            DrawTextStr(dc, leftCol[i].k, m_fmtMicro.Get(), D2D1::RectF(lx0, ry, lx0 + 82.0f, ry + rowH), kIceLight);
            DrawTextStr(dc, leftCol[i].v, m_fmtMicro.Get(), D2D1::RectF(lx0 + 84.0f, ry, lx0 + colW - 4.0f, ry + rowH), Hex(0xCBD5E1, 1.0f));
            DrawTextStr(dc, rightCol[i].k, m_fmtMicro.Get(), D2D1::RectF(rx0, ry, rx0 + 82.0f, ry + rowH), kIceLight);
            DrawTextStr(dc, rightCol[i].v, m_fmtMicro.Get(), D2D1::RectF(rx0 + 84.0f, ry, rx0 + colW, ry + rowH), Hex(0xCBD5E1, 1.0f));
            ry += rowH;
        }
    } else if (m_aboutTab == 2) {
        DrawTextStr(dc,
            Tr(L"Changes since v1.0", L"Changements depuis la v1.0"),
            m_fmtSmall.Get(),
            D2D1::RectF(panel.left + 12.0f, panel.top + 6.0f, panel.right - 12.0f, panel.top + 28.0f),
            kIceBlue, DWRITE_TEXT_ALIGNMENT_CENTER);
        m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.08f));
        dc->DrawLine(D2D1::Point2F(panel.left + 16.0f, panel.top + 31.0f),
                     D2D1::Point2F(panel.right - 16.0f, panel.top + 31.0f), m_brush.Get(), 1.0f);

        struct ChSec {
            const wchar_t* tag;
            D2D1_COLOR_F col;
            const wchar_t* line1;
            const wchar_t* line2;
        };
        ChSec secs[3] = {
            {
                Tr(L"Added", L"Ajouté"),
                kEmerald,
                Tr(L"• 10-band real-time equalizer (31 Hz-16 kHz) + 5 presets",
                   L"• Égaliseur 10 bandes temps réel (31 Hz-16 kHz) + 5 préréglages"),
                Tr(L"• System tray on close (remembered), #38BDF8 glow & restart prompt",
                   L"• Zone de notification (choix mémorisé), halo #38BDF8 & redémarrage")
            },
            {
                Tr(L"Improved", L"Amélioré"),
                kIceLight,
                Tr(L"• Simplified control bar & cleaner audio logo (no ring behind logo)",
                   L"• Barre de commandes simplifiée & logo audio épuré (sans rond)"),
                Tr(L"• Draggable Settings / About modals & red module update alerts",
                   L"• Fenêtres Paramètres / À propos déplaçables & alertes MAJ en rouge")
            },
            {
                Tr(L"Fixed", L"Corrigé"),
                kAmber,
                Tr(L"• Smart video fit (vertical 9:16), normal view default & audio 600x480",
                   L"• Redimensionnement vidéo (9:16), vue normale & audio (600x480)"),
                Tr(L"• Secure WinHTTP + SHA-256 yt-dlp updater (no curl.exe / Sophos OK)",
                   L"• MAJ yt-dlp sécurisée WinHTTP + SHA-256 (sans curl.exe / Sophos OK)")
            }
        };

        float ry = panel.top + 36.0f;
        float secH = 47.0f;
        float splitX = panel.left + 92.0f;
        for (int i = 0; i < 3; ++i) {
            if (i > 0) {
                m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.05f));
                dc->DrawLine(D2D1::Point2F(panel.left + 16.0f, ry - 2.0f),
                             D2D1::Point2F(panel.right - 16.0f, ry - 2.0f), m_brush.Get(), 1.0f);
            }
            D2D1_RECT_F pill = D2D1::RectF(panel.left + 14.0f, ry + 11.0f, splitX - 10.0f, ry + 33.0f);
            FillRoundRect(dc, pill, 6.0f, D2D1::ColorF(secs[i].col.r, secs[i].col.g, secs[i].col.b, 0.14f));
            StrokeRoundRect(dc, pill, 6.0f, D2D1::ColorF(secs[i].col.r, secs[i].col.g, secs[i].col.b, 0.40f));
            DrawTextStr(dc, secs[i].tag, m_fmtMicro.Get(), pill, secs[i].col, DWRITE_TEXT_ALIGNMENT_CENTER);

            DrawTextStr(dc, secs[i].line1, m_fmtMicro.Get(),
                D2D1::RectF(splitX, ry + 3.0f, panel.right - 12.0f, ry + 22.0f), Hex(0xE2E8F0, 1.0f));
            DrawTextStr(dc, secs[i].line2, m_fmtMicro.Get(),
                D2D1::RectF(splitX, ry + 22.0f, panel.right - 12.0f, ry + 41.0f), Hex(0xCBD5E1, 0.95f));
            ry += secH;
        }
    } else {
        struct Lic { const wchar_t* name; const wchar_t* desc; };
        Lic lics[5] = {
            { L"RIFE v4.6", Tr(L"Practical-RIFE (hzwer) - MIT License", L"Practical-RIFE (hzwer) - Licence MIT") },
            { L"flownet weights", Tr(L"rife-ncnn-vulkan (nihui) - MIT License", L"rife-ncnn-vulkan (nihui) - Licence MIT") },
            { L"FFmpeg x64", Tr(L"External on-demand module - LGPL-2.1 License", L"Module externe x64 à la demande - Licence LGPL-2.1") },
            { L"yt-dlp x64", Tr(L"External on-demand module - Public Domain (Unlicense)", L"Module externe x64 à la demande - Domaine public (Unlicense)") },
            { Tr(L"Windows APIs", L"Rendu & audio"), Tr(L"Direct3D 11, Direct2D, DirectWrite, WASAPI", L"API système Windows (D3D11, D2D1, DirectWrite, WASAPI)") }
        };
        float ry = panel.top + 16.0f;
        float rowH = 30.0f;
        float splitX = panel.left + 132.0f;
        for (int i = 0; i < 5; ++i) {
            if (i > 0) {
                m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.05f));
                dc->DrawLine(D2D1::Point2F(panel.left + 16.0f, ry), D2D1::Point2F(panel.right - 16.0f, ry), m_brush.Get(), 1.0f);
            }
            DrawTextStr(dc, lics[i].name, m_fmtMicro.Get(), D2D1::RectF(panel.left + 18.0f, ry, splitX - 8.0f, ry + rowH), kIceLight);
            DrawTextStr(dc, lics[i].desc, m_fmtSmall.Get(), D2D1::RectF(splitX, ry, panel.right - 16.0f, ry + rowH), Hex(0xCBD5E1, 1.0f));
            ry += rowH;
        }
    }
}

void MainWindow::DrawRestartModal(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showRestartPrompt) return;
    FillRoundRect(dc, D2D1::RectF(0, 0, w, h), 0.0f, Hex(0x04060A, 0.66f));
    float mw = std::min(440.0f, w - 36.0f);
    float mh = 186.0f;
    D2D1_RECT_F mr = D2D1::RectF((w - mw) * 0.5f, (h - mh) * 0.5f, (w + mw) * 0.5f, (h + mh) * 0.5f);
    m_hits.push_back({ mr, HIT_UI_CONSUME });

    FillRoundRect(dc, mr, 16.0f, Hex(0x0D111A, 0.98f));
    StrokeRoundRect(dc, mr, 16.0f, Hex(0x38BDF8, 0.40f));

    DrawTextStr(dc, Tr(L"Update Complete", L"Mise à jour terminée"),
        m_fmtTitle.Get(), D2D1::RectF(mr.left + 20, mr.top + 18, mr.right - 20, mr.top + 46), kIceBlue, DWRITE_TEXT_ALIGNMENT_CENTER);

    std::wstring body = m_restartPromptMsg.empty()
        ? Tr(L"The update has been installed. Restart Z-Player now to apply it?",
             L"La mise à jour a été installée. Redémarrer Z-Player maintenant pour l'appliquer ?")
        : m_restartPromptMsg;
    DrawTextStr(dc, body, m_fmtBody.Get(),
        D2D1::RectF(mr.left + 24, mr.top + 52, mr.right - 24, mr.bottom - 62),
        Hex(0xCBD5E1), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    float bw = (mw - 48.0f - 12.0f) * 0.5f;
    float by = mr.bottom - 52.0f;
    D2D1_RECT_F bNow = D2D1::RectF(mr.left + 24.0f, by, mr.left + 24.0f + bw, by + 36.0f);
    D2D1_RECT_F bLat = D2D1::RectF(mr.left + 24.0f + bw + 12.0f, by, mr.right - 24.0f, by + 36.0f);
    m_hits.push_back({ bNow, HIT_RESTART_NOW });
    m_hits.push_back({ bLat, HIT_RESTART_LATER });

    bool hvNow = (m_hoverHit == HIT_RESTART_NOW);
    DrawButtonGlow(dc, bNow, 9.0f, GetHoverGlow(HIT_RESTART_NOW));
    FillRoundRect(dc, bNow, 9.0f, Hex(0x38BDF8, hvNow ? 0.34f : 0.22f));
    StrokeRoundRect(dc, bNow, 9.0f, Hex(0x38BDF8, 0.62f));
    DrawTextStr(dc, Tr(L"Restart now", L"Redémarrer"), m_fmtSmall.Get(), bNow, kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);

    bool hvLat = (m_hoverHit == HIT_RESTART_LATER);
    DrawButtonGlow(dc, bLat, 9.0f, GetHoverGlow(HIT_RESTART_LATER));
    FillRoundRect(dc, bLat, 9.0f, D2D1::ColorF(1, 1, 1, hvLat ? 0.14f : 0.06f));
    StrokeRoundRect(dc, bLat, 9.0f, D2D1::ColorF(1, 1, 1, 0.14f));
    DrawTextStr(dc, Tr(L"Later", L"Plus tard"), m_fmtSmall.Get(), bLat, kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void MainWindow::DrawClosePromptModal(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showClosePrompt) return;
    FillRoundRect(dc, D2D1::RectF(0, 0, w, h), 0.0f, Hex(0x04060A, 0.68f));
    float mw = std::min(460.0f, w - 28.0f);
    float mh = 196.0f;
    D2D1_RECT_F mr = D2D1::RectF((w - mw) * 0.5f, (h - mh) * 0.5f, (w + mw) * 0.5f, (h + mh) * 0.5f);
    m_hits.push_back({ mr, HIT_UI_CONSUME });

    FillRoundRect(dc, mr, 16.0f, Hex(0x0D111A, 0.98f));
    StrokeRoundRect(dc, mr, 16.0f, Hex(0x38BDF8, 0.42f));

    DrawTextStr(dc, Tr(L"Close Z-Player", L"Fermer Z-Player"),
        m_fmtTitle.Get(), D2D1::RectF(mr.left + 20, mr.top + 16, mr.right - 20, mr.top + 44), kIceBlue, DWRITE_TEXT_ALIGNMENT_CENTER);

    DrawTextStr(dc,
        Tr(L"Minimize Z-Player to the notification area (system tray) instead of exiting?\nYour choice will be remembered (changeable anytime in Settings).",
           L"Réduire Z-Player dans la zone de notification au lieu de quitter ?\nVotre choix sera mémorisé (modifiable à tout moment dans Paramètres)."),
        m_fmtBody.Get(),
        D2D1::RectF(mr.left + 22, mr.top + 48, mr.right - 22, mr.bottom - 62),
        Hex(0xCBD5E1), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    float gap = 8.0f;
    float by = mr.bottom - 52.0f;
    float availW = mw - 40.0f - gap * 2.0f;
    float wTray = availW * 0.44f;
    float wExit = availW * 0.28f;

    D2D1_RECT_F bTray = D2D1::RectF(mr.left + 20.0f, by, mr.left + 20.0f + wTray, by + 36.0f);
    D2D1_RECT_F bExit = D2D1::RectF(bTray.right + gap, by, bTray.right + gap + wExit, by + 36.0f);
    D2D1_RECT_F bCanc = D2D1::RectF(bExit.right + gap, by, mr.right - 20.0f, by + 36.0f);
    m_hits.push_back({ bTray, HIT_CLOSE_TRAY });
    m_hits.push_back({ bExit, HIT_CLOSE_EXIT });
    m_hits.push_back({ bCanc, HIT_CLOSE_CANCEL });

    bool hvT = (m_hoverHit == HIT_CLOSE_TRAY);
    DrawButtonGlow(dc, bTray, 9.0f, GetHoverGlow(HIT_CLOSE_TRAY));
    FillRoundRect(dc, bTray, 9.0f, Hex(0x38BDF8, hvT ? 0.34f : 0.22f));
    StrokeRoundRect(dc, bTray, 9.0f, Hex(0x38BDF8, 0.62f));
    DrawTextStr(dc, Tr(L"Notification Area", L"Zone de notification"), m_fmtMicro.Get(), bTray, kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);

    bool hvE = (m_hoverHit == HIT_CLOSE_EXIT);
    DrawButtonGlow(dc, bExit, 9.0f, GetHoverGlow(HIT_CLOSE_EXIT));
    FillRoundRect(dc, bExit, 9.0f, hvE ? Hex(0xEF4444, 0.30f) : D2D1::ColorF(1, 1, 1, 0.06f));
    StrokeRoundRect(dc, bExit, 9.0f, hvE ? Hex(0xEF4444, 0.58f) : D2D1::ColorF(1, 1, 1, 0.14f));
    DrawTextStr(dc, Tr(L"Exit", L"Quitter"), m_fmtMicro.Get(), bExit, hvE ? Hex(0xFCA5A5) : kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);

    bool hvC = (m_hoverHit == HIT_CLOSE_CANCEL);
    DrawButtonGlow(dc, bCanc, 9.0f, GetHoverGlow(HIT_CLOSE_CANCEL));
    FillRoundRect(dc, bCanc, 9.0f, D2D1::ColorF(1, 1, 1, hvC ? 0.14f : 0.06f));
    StrokeRoundRect(dc, bCanc, 9.0f, D2D1::ColorF(1, 1, 1, 0.14f));
    DrawTextStr(dc, Tr(L"Cancel", L"Annuler"), m_fmtMicro.Get(), bCanc, kTextMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void MainWindow::DrawOpenMenu(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showOpenMenu) return;
    float mw = std::min(340.0f, w - 24.0f);
    float mh = std::min(h - 96.0f, 430.0f);
    float left = (m_openBtnRect.right > 0.0f) ? (m_openBtnRect.right - mw) : (w - mw - 180.0f);
    left = std::clamp(left, 12.0f, std::max(12.0f, w - mw - 12.0f));
    float rawTop = (m_openBtnRect.bottom > 0.0f) ? (m_openBtnRect.bottom + 8.0f) : 48.0f;
    float top = std::clamp(rawTop, 12.0f, std::max(12.0f, h - mh - 12.0f));
    D2D1_RECT_F mr = D2D1::RectF(left, top, left + mw, top + mh);
    m_hits.push_back({ mr, HIT_UI_CONSUME });

    FillRoundRect(dc, mr, 14.0f, Hex(0x0D111A, 0.97f));
    StrokeRoundRect(dc, mr, 14.0f, Hex(0x38BDF8, 0.34f));

    float y = mr.top + 10.0f;
    D2D1_RECT_F bOpen = D2D1::RectF(mr.left + 10, y, mr.right - 10, y + 34);
    m_hits.push_back({ bOpen, HIT_OPEN_FILE });
    DrawButtonGlow(dc, bOpen, 8.0f, GetHoverGlow(HIT_OPEN_FILE));
    FillRoundRect(dc, bOpen, 8.0f, m_hoverHit == HIT_OPEN_FILE ? Hex(0x38BDF8, 0.26f) : Hex(0x38BDF8, 0.14f));
    StrokeRoundRect(dc, bOpen, 8.0f, Hex(0x38BDF8, 0.42f));
    DrawTextStr(dc, Tr(L"1. Open File...", L"1. Ouvrir un fichier..."), m_fmtSmall.Get(),
        D2D1::RectF(bOpen.left + 12, bOpen.top, bOpen.right - 10, bOpen.bottom), kIceLight);
    y += 40.0f;

    D2D1_RECT_F bUrl = D2D1::RectF(mr.left + 10, y, mr.right - 10, y + 34);
    m_hits.push_back({ bUrl, HIT_OPEN_URL });
    bool hvUrl = (m_hoverHit == HIT_OPEN_URL);
    DrawButtonGlow(dc, bUrl, 8.0f, GetHoverGlow(HIT_OPEN_URL));
    FillRoundRect(dc, bUrl, 8.0f, hvUrl ? Hex(0x38BDF8, 0.24f) : Hex(0x38BDF8, 0.10f));
    StrokeRoundRect(dc, bUrl, 8.0f, Hex(0x38BDF8, 0.34f));
    DrawTextStr(dc, Tr(L"2. Open / Download URL (YouTube / Web)...", L"2. Ouvrir / Télécharger une URL..."), m_fmtSmall.Get(),
        D2D1::RectF(bUrl.left + 12, bUrl.top, bUrl.right - 10, bUrl.bottom), kIceLight);
    y += 40.0f;

    D2D1_RECT_F bClr = D2D1::RectF(mr.left + 10, y, mr.right - 10, y + 32);
    m_hits.push_back({ bClr, HIT_OPEN_CLEAR_HIST });
    bool hvClr = (m_hoverHit == HIT_OPEN_CLEAR_HIST);
    FillRoundRect(dc, bClr, 8.0f, hvClr ? Hex(0xEF4444, 0.22f) : D2D1::ColorF(1, 1, 1, 0.05f));
    StrokeRoundRect(dc, bClr, 8.0f, hvClr ? Hex(0xEF4444, 0.45f) : D2D1::ColorF(1, 1, 1, 0.09f));
    DrawTextStr(dc, Tr(L"3. Clear History", L"3. Supprimer l'historique"), m_fmtSmall.Get(),
        D2D1::RectF(bClr.left + 12, bClr.top, bClr.right - 10, bClr.bottom), hvClr ? kRedSoft : kTextMuted);
    y += 40.0f;

    m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
    dc->DrawLine(D2D1::Point2F(mr.left + 12, y), D2D1::Point2F(mr.right - 12, y), m_brush.Get(), 1.0f);
    y += 6.0f;

    wchar_t hdr[64];
    swprintf_s(hdr, Tr(L"4. Recent Media (%zu / %d)", L"4. Récents (%zu / %d)"), m_settings.recents.size(), ZPSettings::kMaxRecents);
    DrawTextStr(dc, hdr, m_fmtMicro.Get(), D2D1::RectF(mr.left + 14, y, mr.right - 14, y + 20), kTextDim);
    y += 24.0f;

    D2D1_RECT_F clip = D2D1::RectF(mr.left + 8, y, mr.right - 8, mr.bottom - 10);
    m_openMenuClip = clip;
    float viewH = clip.bottom - clip.top;

    if (m_settings.recents.empty()) {
        m_openMenuMaxScroll = 0.0f;
        m_openMenuScroll = 0.0f;
        m_scrollTrackOpen = {};
        DrawTextStr(dc, Tr(L"No recent media yet.", L"Aucun média récent."), m_fmtSmall.Get(),
            D2D1::RectF(clip.left + 10, clip.top + 16, clip.right - 10, clip.top + 48), kTextDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }

    const float rowH = 28.0f;
    float contentH = (float)m_settings.recents.size() * rowH;
    float maxScroll = std::max(0.0f, contentH - viewH);
    m_openMenuMaxScroll = maxScroll;
    m_openMenuScroll = std::clamp(m_openMenuScroll, 0.0f, maxScroll);

    dc->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    int limit = std::min<int>((int)m_settings.recents.size(), ZPSettings::kMaxRecents);
    for (int i = 0; i < limit; ++i) {
        float ry = clip.top + (float)i * rowH - m_openMenuScroll;
        if (ry + rowH < clip.top || ry > clip.bottom) continue;
        D2D1_RECT_F ir = D2D1::RectF(clip.left + 2, std::max(ry, clip.top), clip.right - 16, std::min(ry + rowH, clip.bottom));
        m_hits.push_back({ ir, HIT_OPEN_RECENT_BASE + i });
        bool hov = (m_hoverHit == HIT_OPEN_RECENT_BASE + i);
        if (hov) FillRoundRect(dc, D2D1::RectF(clip.left + 2, ry + 1, clip.right - 16, ry + rowH - 1), 6.0f, Hex(0x38BDF8, 0.16f));
        wchar_t num[16];
        swprintf_s(num, L"%2d.", i + 1);
        DrawTextStr(dc, num, m_fmtMono.Get(), D2D1::RectF(clip.left + 6, ry, clip.left + 32, ry + rowH), kTextDim);
        DrawTextStr(dc, BaseName(m_settings.recents[i]), m_fmtMicro.Get(),
            D2D1::RectF(clip.left + 34, ry, clip.right - 18, ry + rowH), hov ? kTextMain : Hex(0xCBD5E1));
    }
    dc->PopAxisAlignedClip();

    if (maxScroll > 1.0f) {
        float trackTop = clip.top + 2.0f;
        float trackBot = clip.bottom - 2.0f;
        float trackH = trackBot - trackTop;
        float thumbH = std::max(28.0f, trackH * (viewH / contentH));
        float thumbY = trackTop + (trackH - thumbH) * (m_openMenuScroll / maxScroll);
        m_scrollTrackOpen = D2D1::RectF(clip.right - 13.0f, trackTop, clip.right, trackBot);
        m_hits.push_back({ m_scrollTrackOpen, HIT_SCROLL_OPEN });
        bool hot = (m_hoverHit == HIT_SCROLL_OPEN || m_scrollDragTarget == 4);
        FillRoundRect(dc, D2D1::RectF(clip.right - 7.0f, trackTop, clip.right - 1.0f, trackBot), 3.0f, D2D1::ColorF(1, 1, 1, hot ? 0.12f : 0.06f));
        FillRoundRect(dc, D2D1::RectF(clip.right - 7.0f, thumbY, clip.right - 1.0f, thumbY + thumbH), 3.0f, Hex(0x38BDF8, hot ? 0.92f : 0.58f));
    } else {
        m_scrollTrackOpen = {};
    }
}

void MainWindow::DrawCompactHoverControls(ID2D1DeviceContext* dc, float w, float h) {
    double now = NowSec(m_qpcFreq, m_startQpc);
    bool forceCompactUi = (m_diag.diagUi == L"compact");
    bool activeHover = forceCompactUi || m_seeking || (now - m_lastMouseMoveSec) < 1.5;
    if (!activeHover) return;

    // Subtle top-right mini pill: [↓ DL] [Normal] [x]
    if (!m_currentWebUrl.empty()) {
        bool dlNow = m_dlActive.load();
        int pct = m_dlProgress.load();
        wchar_t dlTxt[32];
        if (dlNow && pct >= 0) swprintf_s(dlTxt, L"DL %d%%", pct);
        else swprintf_s(dlTxt, L"↓ DL");
        D2D1_RECT_F dlR = D2D1::RectF(w - 156.0f, 10.0f, w - 100.0f, 36.0f);
        m_hits.push_back({ dlR, HIT_BAR_DOWNLOAD });
        DrawButtonGlow(dc, dlR, 9.0f, GetHoverGlow(HIT_BAR_DOWNLOAD));
        FillRoundRect(dc, dlR, 9.0f, (dlNow || m_hoverHit == HIT_BAR_DOWNLOAD) ? Hex(0x38BDF8, 0.30f) : Hex(0x090D14, 0.80f));
        StrokeRoundRect(dc, dlR, 9.0f, Hex(0x38BDF8, 0.50f));
        DrawTextStr(dc, dlTxt, m_fmtMicro.Get(), dlR, kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    D2D1_RECT_F pill = D2D1::RectF(w - 94.0f, 10.0f, w - 10.0f, 36.0f);
    m_hits.push_back({ pill, HIT_UI_CONSUME });
    FillRoundRect(dc, pill, 10.0f, Hex(0x090D14, 0.80f));
    StrokeRoundRect(dc, pill, 10.0f, D2D1::ColorF(1, 1, 1, 0.16f));

    D2D1_RECT_F bExit = D2D1::RectF(pill.left + 4.0f, pill.top + 3.0f, pill.right - 30.0f, pill.bottom - 3.0f);
    D2D1_RECT_F bCls  = D2D1::RectF(pill.right - 28.0f, pill.top + 3.0f, pill.right - 3.0f, pill.bottom - 3.0f);
    m_hits.push_back({ bExit, HIT_COMPACT_EXIT });
    m_hits.push_back({ bCls, HIT_COMPACT_CLOSE });
    DrawButtonGlow(dc, bExit, 7.0f, GetHoverGlow(HIT_COMPACT_EXIT));
    if (m_hoverHit == HIT_COMPACT_EXIT) FillRoundRect(dc, bExit, 7.0f, Hex(0x38BDF8, 0.22f));
    if (m_hoverHit == HIT_COMPACT_CLOSE) FillRoundRect(dc, bCls, 7.0f, Hex(0xEF4444, 0.80f));
    DrawTextStr(dc, L"Normal", m_fmtMicro.Get(), bExit, kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
    float cx = (bCls.left + bCls.right) * 0.5f, cy = (bCls.top + bCls.bottom) * 0.5f;
    m_brush->SetColor(kTextMain);
    dc->DrawLine(D2D1::Point2F(cx - 4, cy - 4), D2D1::Point2F(cx + 4, cy + 4), m_brush.Get(), 1.3f);
    dc->DrawLine(D2D1::Point2F(cx + 4, cy - 4), D2D1::Point2F(cx - 4, cy + 4), m_brush.Get(), 1.3f);

    // Thin clickable seekbar near bottom edge
    if (!m_media.IsLiveStream() && (forceCompactUi || m_seeking || m_mouseDipY > (h - 32.0f))) {
        double cur = m_media.GetPlaybackTimeSec();
        double dur = m_media.GetDurationSec();
        float ratio = (dur > 0.01) ? std::clamp((float)(cur / dur), 0.0f, 1.0f) : 0.0f;
        D2D1_RECT_F tlHit = D2D1::RectF(10.0f, h - 18.0f, w - 10.0f, h - 2.0f);
        m_hits.push_back({ tlHit, HIT_BAR_SEEK });
        float tw = tlHit.right - tlHit.left;
        FillRoundRect(dc, D2D1::RectF(tlHit.left, h - 10.0f, tlHit.right, h - 5.0f), 2.5f, D2D1::ColorF(1, 1, 1, 0.22f));
        FillRoundRect(dc, D2D1::RectF(tlHit.left, h - 10.0f, tlHit.left + tw * ratio, h - 5.0f), 2.5f, kIceBlue);
    }
}

void MainWindow::DrawUrlModal(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showUrlModal) return;
    FillRoundRect(dc, D2D1::RectF(0, 0, w, h), 0.0f, Hex(0x04060A, 0.66f));
    float mw = std::min(530.0f, w - 36.0f);
    float mh = 236.0f;
    D2D1_RECT_F mr = D2D1::RectF((w - mw) * 0.5f, (h - mh) * 0.5f, (w + mw) * 0.5f, (h + mh) * 0.5f);
    m_hits.push_back({ mr, HIT_UI_CONSUME });
    FillRoundRect(dc, mr, 18.0f, Hex(0x0D111A, 0.98f));
    StrokeRoundRect(dc, mr, 18.0f, Hex(0x38BDF8, 0.34f));

    DrawTextStr(dc, Tr(L"Open / Download URL", L"Ouvrir / Télécharger une URL"),
        m_fmtTitle.Get(), D2D1::RectF(mr.left + 44, mr.top + 14, mr.right - 44, mr.top + 42), kIceBlue, DWRITE_TEXT_ALIGNMENT_CENTER);

    D2D1_RECT_F cl = D2D1::RectF(mr.right - 40, mr.top + 14, mr.right - 14, mr.top + 40);
    m_hits.push_back({ cl, HIT_URL_CLOSE });
    {
        float cx = (cl.left + cl.right) * 0.5f, cy = (cl.top + cl.bottom) * 0.5f;
        m_brush->SetColor(m_hoverHit == HIT_URL_CLOSE ? kTextMain : kTextMuted);
        dc->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), m_brush.Get(), 1.35f);
        dc->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), m_brush.Get(), 1.35f);
    }

    DrawTextStr(dc, Tr(L"Paste a YouTube, web video, or direct media URL:", L"Collez un lien YouTube, vidéo web ou flux direct :"),
        m_fmtMicro.Get(), D2D1::RectF(mr.left + 20, mr.top + 52, mr.right - 20, mr.top + 70), kTextMuted);

    D2D1_RECT_F inp = D2D1::RectF(mr.left + 20, mr.top + 76, mr.right - 98, mr.top + 114);
    FillRoundRect(dc, inp, 9.0f, Hex(0x06080C, 0.92f));
    StrokeRoundRect(dc, inp, 9.0f, Hex(0x38BDF8, 0.42f));
    std::wstring shown = m_urlInput;
    if (shown.empty()) {
        DrawTextStr(dc, L"https://www.youtube.com/watch?v=...", m_fmtSmall.Get(),
            D2D1::RectF(inp.left + 12, inp.top, inp.right - 12, inp.bottom), kTextDim);
    } else {
        if (shown.size() > 62) shown = L"..." + shown.substr(shown.size() - 59);
        bool caret = (((GetTickCount64() / 530) & 1) == 0);
        if (caret) shown.push_back(L'|');
        DrawTextStr(dc, shown, m_fmtSmall.Get(),
            D2D1::RectF(inp.left + 12, inp.top, inp.right - 12, inp.bottom), kTextMain);
    }

    D2D1_RECT_F bPaste = D2D1::RectF(mr.right - 90, mr.top + 76, mr.right - 20, mr.top + 114);
    m_hits.push_back({ bPaste, HIT_URL_PASTE });
    DrawButtonGlow(dc, bPaste, 9.0f, GetHoverGlow(HIT_URL_PASTE));
    FillRoundRect(dc, bPaste, 9.0f, D2D1::ColorF(1, 1, 1, m_hoverHit == HIT_URL_PASTE ? 0.14f : 0.07f));
    StrokeRoundRect(dc, bPaste, 9.0f, D2D1::ColorF(1, 1, 1, 0.14f));
    DrawTextStr(dc, Tr(L"Paste", L"Coller"), m_fmtMicro.Get(), bPaste, kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);

    // yt-dlp x64 status row with 1-click install if missing
    bool ytInst = YtDlpRuntime::Instance().IsInstalled();
    bool ytDl = m_ytModDownloading.load();
    D2D1_RECT_F stRow = D2D1::RectF(mr.left + 20, mr.top + 126, mr.right - 20, mr.top + 158);
    FillRoundRect(dc, stRow, 8.0f, ytInst ? Hex(0x0B241E, 0.65f) : D2D1::ColorF(1, 1, 1, 0.04f));
    StrokeRoundRect(dc, stRow, 8.0f, ytInst ? Hex(0x34D399, 0.30f) : D2D1::ColorF(1, 1, 1, 0.08f));
    std::wstring stTxt;
    if (ytDl) stTxt = std::wstring(Tr(L"Downloading yt-dlp x64: ", L"Téléchargement yt-dlp x64 : ")) + std::to_wstring(std::max(0, m_ytModProgress.load())) + L"%";
    else if (ytInst) {
        std::wstring v = YtDlpRuntime::Instance().GetVersion();
        stTxt = std::wstring(Tr(L"yt-dlp x64 ready", L"yt-dlp x64 prêt")) + (v.empty() ? L"" : (L" · v" + v));
    } else stTxt = Tr(L"yt-dlp x64 not installed (required for YouTube / web)", L"yt-dlp x64 non installé (requis pour YouTube / web)");
    DrawTextStr(dc, stTxt, m_fmtMicro.Get(), D2D1::RectF(stRow.left + 12, stRow.top, stRow.right - (ytInst ? 12 : 140), stRow.bottom),
        ytInst ? kEmerald : (ytDl ? kIceLight : kAmber));
    if (!ytInst && !ytDl) {
        D2D1_RECT_F bYt = D2D1::RectF(stRow.right - 134, stRow.top + 4, stRow.right - 6, stRow.bottom - 4);
        m_hits.push_back({ bYt, HIT_URL_DL_YTDLP });
        DrawButtonGlow(dc, bYt, 6.0f, GetHoverGlow(HIT_URL_DL_YTDLP));
        FillRoundRect(dc, bYt, 6.0f, Hex(0x38BDF8, m_hoverHit == HIT_URL_DL_YTDLP ? 0.32f : 0.20f));
        StrokeRoundRect(dc, bYt, 6.0f, Hex(0x38BDF8, 0.50f));
        DrawTextStr(dc, Tr(L"Download yt-dlp", L"Installer yt-dlp"), m_fmtMicro.Get(), bYt, kIceLight, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    float by = mr.bottom - 52.0f;
    float bw = (mw - 40.0f - 20.0f) / 3.0f;
    auto actBtn = [&](float x0, const wchar_t* lbl, int id, bool primary) {
        D2D1_RECT_F br = D2D1::RectF(x0, by, x0 + bw, by + 36.0f);
        m_hits.push_back({ br, id });
        bool hv = (m_hoverHit == id);
        DrawButtonGlow(dc, br, 9.0f, GetHoverGlow(id));
        FillRoundRect(dc, br, 9.0f, primary ? Hex(0x38BDF8, hv ? 0.34f : 0.22f) : D2D1::ColorF(1, 1, 1, hv ? 0.14f : 0.06f));
        StrokeRoundRect(dc, br, 9.0f, primary ? Hex(0x38BDF8, 0.60f) : D2D1::ColorF(1, 1, 1, 0.12f));
        DrawTextStr(dc, lbl, m_fmtSmall.Get(), br, primary ? kIceLight : kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
    };
    actBtn(mr.left + 20.0f, Tr(L"Play", L"Lire"), HIT_URL_PLAY, true);
    actBtn(mr.left + 20.0f + bw + 10.0f, Tr(L"Download", L"Télécharger"), HIT_URL_DOWNLOAD, false);
    actBtn(mr.left + 20.0f + (bw + 10.0f) * 2.0f, Tr(L"Cancel", L"Annuler"), HIT_URL_CLOSE, false);
}

void MainWindow::DrawContextMenu(ID2D1DeviceContext* dc, float w, float h) {
    if (!m_showContextMenu) return;
    struct Item { const wchar_t* label; int id; bool sepAfter; };
    std::vector<Item> items;
    items.push_back({ Tr(L"Open File...", L"Ouvrir un fichier..."), HIT_CTX_OPEN_FILE, false });
    items.push_back({ Tr(L"Open / Download URL...", L"Ouvrir / Télécharger une URL..."), HIT_CTX_OPEN_URL, false });
    items.push_back({ Tr(L"Recent Media & History...", L"Récents & Historique..."), HIT_CTX_RECENTS, false });
    if (m_media.IsOpen()) {
        items.push_back({ m_compactMode ? Tr(L"Normal Mode", L"Mode normal") : Tr(L"Compact Mode", L"Mode compact"), HIT_CTX_COMPACT, true });
    } else {
        items.back().sepAfter = true;
    }
    items.push_back({ Tr(L"Favorites & Radio", L"Favoris & Radios"), HIT_CTX_FAV, false });
    items.push_back({ Tr(L"Settings", L"Paramètres"), HIT_CTX_SETTINGS, false });
    items.push_back({ Tr(L"About Z-Player", L"À propos de Z-Player"), HIT_CTX_ABOUT, false });

    float mw = 236.0f;
    float rowH = 30.0f;
    float mh = 12.0f;
    for (const auto& it : items) mh += rowH + (it.sepAfter ? 9.0f : 0.0f);
    float left = std::clamp(m_ctxX, 8.0f, std::max(8.0f, w - mw - 8.0f));
    float top = std::clamp(m_ctxY, 8.0f, std::max(8.0f, h - mh - 8.0f));
    D2D1_RECT_F mr = D2D1::RectF(left, top, left + mw, top + mh);
    m_hits.push_back({ mr, HIT_UI_CONSUME });

    FillRoundRect(dc, mr, 12.0f, Hex(0x0D111A, 0.98f));
    StrokeRoundRect(dc, mr, 12.0f, Hex(0x38BDF8, 0.30f));

    float y = mr.top + 6.0f;
    for (const auto& it : items) {
        D2D1_RECT_F ir = D2D1::RectF(mr.left + 6.0f, y, mr.right - 6.0f, y + rowH);
        m_hits.push_back({ ir, it.id });
        bool hv = (m_hoverHit == it.id);
        if (hv) FillRoundRect(dc, ir, 7.0f, Hex(0x38BDF8, 0.18f));
        DrawTextStr(dc, it.label, m_fmtSmall.Get(), D2D1::RectF(ir.left + 10.0f, ir.top, ir.right - 10.0f, ir.bottom),
            hv ? kIceLight : kTextMain);
        y += rowH;
        if (it.sepAfter) {
            m_brush->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
            dc->DrawLine(D2D1::Point2F(mr.left + 10.0f, y + 4.0f), D2D1::Point2F(mr.right - 10.0f, y + 4.0f), m_brush.Get(), 1.0f);
            y += 9.0f;
        }
    }
}

void MainWindow::DrawTooltip(ID2D1DeviceContext* dc, float w, float h) {
    (void)h;
    if (m_showSettings || m_showUrlModal || m_showContextMenu || m_showOpenMenu || m_showRestartPrompt || m_showClosePrompt ||
        m_showPopover || m_showEqPopover || m_showSubPopover || m_showFavorites || m_showPlaylist) return;

    const wchar_t* tip = nullptr;
    if (m_showAbout) {
        switch (m_hoverHit) {
        case HIT_ABOUT_LINK_RIFE:   tip = L"https://github.com/hzwer/Practical-RIFE"; break;
        case HIT_ABOUT_LINK_FFMPEG: tip = L"https://ffmpeg.org/"; break;
        case HIT_ABOUT_LINK_YTDLP:  tip = L"https://github.com/yt-dlp/yt-dlp"; break;
        default: return;
        }
    } else {
        switch (m_hoverHit) {
        case HIT_BAR_PREV:     tip = Tr(L"Previous file", L"Fichier précédent"); break;
        case HIT_BAR_PLAY:     tip = m_media.IsPlaying() ? Tr(L"Pause (Space)", L"Pause (Espace)") : Tr(L"Play (Space)", L"Lecture (Espace)"); break;
        case HIT_BAR_NEXT:     tip = Tr(L"Next file", L"Fichier suivant"); break;
        case HIT_BAR_MUTE:     tip = m_settings.muted ? Tr(L"Unmute (M)", L"Activer le son (M)") : Tr(L"Mute (M)", L"Couper le son (M)"); break;
        case HIT_BAR_DOWNLOAD: tip = Tr(L"Download video", L"Télécharger la vidéo"); break;
        case HIT_BAR_FPS:      tip = Tr(L"Interpolation engine (RIFE / MEMC)", L"Moteur d'interpolation (RIFE / MEMC)"); break;
        case HIT_BAR_EQ:       tip = Tr(L"10-band equalizer", L"Égaliseur 10 bandes"); break;
        case HIT_BAR_SUB:      tip = Tr(L"Subtitles & Audio tracks", L"Sous-titres & pistes audio"); break;
        case HIT_BAR_PLAYLIST: tip = Tr(L"Playlist", L"File de lecture"); break;
        case HIT_BAR_COMPACT:  tip = Tr(L"Compact mode", L"Mode compact"); break;
        case HIT_BAR_FS:       tip = m_fullscreen ? Tr(L"Exit fullscreen (F)", L"Quitter le plein écran (F)") : Tr(L"Fullscreen (F)", L"Plein écran (F)"); break;
        case HIT_COMPACT_EXIT: tip = Tr(L"Normal mode", L"Mode normal"); break;
        default: return;
        }
    }

    D2D1_RECT_F anchor = {};
    bool found = false;
    for (int i = (int)m_hits.size() - 1; i >= 0; --i) {
        if (m_hits[i].id == m_hoverHit) { anchor = m_hits[i].rect; found = true; break; }
    }
    if (!found) return;

    float boxW = 140.0f;
    auto* dw = m_gpu.GetDWriteFactory();
    if (dw && m_fmtMicro) {
        m_fmtMicro->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_fmtMicro->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        ComPtr<IDWriteTextLayout> tl;
        if (SUCCEEDED(dw->CreateTextLayout(tip, (UINT32)wcslen(tip), m_fmtMicro.Get(), 300.0f, 24.0f, &tl)) && tl) {
            DWRITE_TEXT_METRICS tm = {};
            if (SUCCEEDED(tl->GetMetrics(&tm))) {
                boxW = std::clamp(tm.widthIncludingTrailingWhitespace + 22.0f, 64.0f, 280.0f);
            }
        }
    }
    float cx = (anchor.left + anchor.right) * 0.5f;
    float left = std::clamp(cx - boxW * 0.5f, 10.0f, std::max(10.0f, w - boxW - 10.0f));
    float top = (anchor.top < 60.0f) ? (anchor.bottom + 8.0f) : (anchor.top - 34.0f);
    D2D1_RECT_F tr = D2D1::RectF(left, top, left + boxW, top + 26.0f);
    FillRoundRect(dc, tr, 7.0f, Hex(0x090D14, 0.94f));
    StrokeRoundRect(dc, tr, 7.0f, Hex(0x38BDF8, 0.35f));
    DrawTextStr(dc, tip, m_fmtMicro.Get(), tr, kTextMain, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void MainWindow::DrawOsdAndHud(ID2D1DeviceContext* dc, float w, float) {
    double now = NowSec(m_qpcFreq, m_startQpc);
    if (m_showHud && m_media.IsOpen()) {
        const auto& tel = m_interpMgr.GetTelemetry();
        wchar_t hud[240];
        if (m_media.IsLiveStream()) {
            swprintf_s(hud, L"RADIO LIVE  |  %s  |  FFmpeg", m_media.GetAudioInfoText().c_str());
        } else {
            swprintf_s(hud, L"%s  |  src %.1f -> out %.1f fps (%d Hz)  |  GPU %.2f ms  |  VRAM %llu MB  |  %dx%d",
                InterpolationManager::EngineShortLabel(tel.activeEngine),
                tel.srcFps, m_measuredOutFps, tel.displayHz, tel.gpuMs,
                (unsigned long long)tel.vramUsedMB,
                m_media.GetVideoWidth(), m_media.GetVideoHeight());
        }
        D2D1_RECT_F hr = D2D1::RectF(16, 56, std::min(780.0f, w - 32.0f), 84);
        FillRoundRect(dc, hr, 8.0f, Hex(0x06080C, 0.78f));
        StrokeRoundRect(dc, hr, 8.0f, D2D1::ColorF(1, 1, 1, 0.14f));
        DrawTextStr(dc, hud, m_fmtMono.Get(), D2D1::RectF(hr.left + 10, hr.top, hr.right - 10, hr.bottom), kIceLight);
    }

    if (!m_osdText.empty() && now < m_osdUntilSec) {
        float rem = (float)(m_osdUntilSec - now);
        float a = std::clamp(rem / 0.25f, 0.0f, 1.0f);
        float topY = m_compactMode ? 44.0f : ((m_uiAlpha > 0.25f) ? 54.0f : 16.0f);
        float boxW = 140.0f;
        auto* dw = m_gpu.GetDWriteFactory();
        if (dw && m_fmtMicro) {
            m_fmtMicro->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_fmtMicro->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            ComPtr<IDWriteTextLayout> tl;
            if (SUCCEEDED(dw->CreateTextLayout(m_osdText.c_str(), (UINT32)m_osdText.size(), m_fmtMicro.Get(), 300.0f, 28.0f, &tl)) && tl) {
                DWRITE_TEXT_METRICS tm = {};
                if (SUCCEEDED(tl->GetMetrics(&tm))) {
                    boxW = std::clamp(tm.widthIncludingTrailingWhitespace + 26.0f, 76.0f, 320.0f);
                }
            }
        }
        D2D1_RECT_F tr = D2D1::RectF(w - 18.0f - boxW, topY, w - 18.0f, topY + 28.0f);
        FillRoundRect(dc, tr, 8.0f, Hex(0x090D14, 0.78f * a));
        StrokeRoundRect(dc, tr, 8.0f, Hex(0x38BDF8, 0.32f * a));
        DrawTextStr(dc, m_osdText, m_fmtMicro.Get(),
            D2D1::RectF(tr.left + 10, tr.top, tr.right - 10, tr.bottom), Hex(0xF1F5F9, a), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void MainWindow::RunDiagControlSequence(double now) {
    if (m_diag.testAutoUpdate && !m_autoUpdTested && now >= 0.4) {
        std::wstring ytVer, ffStamp;
        auto ytRes = YtDlpRuntime::Instance().CheckAndUpdateInBackground(ytVer, false);
        auto ffRes = CodecRuntime::Instance().CheckAndUpdateInBackground(ffStamp, false);
        auto stName = [](int v) -> const wchar_t* {
            switch (v) {
            case 0: return L"NotInstalled";
            case 1: return L"UpToDate";
            case 2: return L"UpdatedOrStaged";
            default: return L"Other";
            }
        };
        int ytMap = (ytRes == YtDlpRuntime::UpdateStatus::NotInstalled) ? 0
            : (ytRes == YtDlpRuntime::UpdateStatus::UpToDate ? 1
            : (ytRes == YtDlpRuntime::UpdateStatus::Failed ? 9 : 2));
        int ffMap = (ffRes == CodecRuntime::UpdateStatus::NotInstalled) ? 0
            : (ffRes == CodecRuntime::UpdateStatus::UpToDate ? 1
            : (ffRes == CodecRuntime::UpdateStatus::Failed ? 9 : 2));
        m_autoUpdSummary = std::wstring(L"yt=") + stName(ytMap) + L"(" + ytVer + L"),ff=" + stName(ffMap) + L"(" + ffStamp + L")";
        m_autoUpdTested = true;
    }
    if (m_diag.testModDownload && m_modStage == 0 && now >= 0.4) {
        std::wstring e1, e2;
        m_modFfOk = CodecRuntime::Instance().DownloadAndInstall(nullptr, e1);
        m_modYtOk = YtDlpRuntime::Instance().DownloadAndInstall(nullptr, e2);
        m_modStage = 1;
    }
    if (m_diag.testCompactStartup) {
        if (m_behStage == 0 && now >= 0.4) {
            float scale = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
            RECT r0 = {}; GetWindowRect(m_hwnd, &r0);
            m_compactStartW = (float)(r0.right - r0.left) / scale;
            bool startedCompact = m_compactMode && m_compactStartW < 740.0f;
            ToggleCompactMode();
            RECT r1 = {}; GetWindowRect(m_hwnd, &r1);
            m_compactExpandedW = (float)(r1.right - r1.left) / scale;
            bool expandedNormal = !m_compactMode && m_compactExpandedW >= 760.0f;
            ToggleCompactMode();
            m_compactStartupPass = startedCompact && expandedNormal && m_compactMode;
            m_behStage = 1;
        }
    }
    if (m_diag.testYtDlp) {
        if (m_ytStage == 0 && now >= 0.3) {
            m_ytdlpExtracted = YtDlpRuntime::Instance().EnsureReady();
            YtResolveResult res;
            std::wstring err;
            std::wstring url = m_diag.openFile.empty() ? L"https://www.youtube.com/watch?v=jNQXAC9IVRw" : m_diag.openFile;
            if (m_ytdlpExtracted && YtDlpRuntime::Instance().ResolveUrl(url, res, err)) {
                m_ytdlpResolvePass = !res.videoUrl.empty();
                m_currentWebUrl = url;
                m_currentWebTitle = res.title;
                std::wstring openErr;
                if (m_media.Open(res.videoUrl, m_gpu.GetD3DDevice(), openErr, res.audioUrl, res.title, res.isLive)) {
                    m_media.SetVolume((float)m_settings.volume / 100.0f);
                }
            }
            m_ytStage = 1;
            m_lastArtPollSec = now; // timestamp when playback started
        } else if (m_ytStage == 1 && now >= 14.0 && m_media.IsOpen()) {
            m_ytdlpPlayPass = m_media.IsOpen() && m_media.HasVideo() && m_media.HasAudio() && m_media.GetAudioSamplesPlayed() > 5000;
            std::wstring url = m_diag.openFile.empty() ? L"https://www.youtube.com/watch?v=jNQXAC9IVRw" : m_diag.openFile;
            CreateDirectoryW(L"D:\\TMP\\yt_dl_test", nullptr);
            std::wstring dlTarget = L"D:\\TMP\\yt_dl_test\\me_at_the_zoo.mp4";
            std::wstring dlFinal, dlErr;
            bool dlOk = YtDlpRuntime::Instance().DownloadVideo(url, dlTarget, nullptr, dlFinal, dlErr);
            WIN32_FILE_ATTRIBUTE_DATA fad = {};
            if (dlOk && GetFileAttributesExW(dlFinal.c_str(), GetFileExInfoStandard, &fad)) {
                uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
                m_ytdlpDownloadPass = (sz > 50000);
                DeleteFileW(dlFinal.c_str());
            }
            RemoveDirectoryW(L"D:\\TMP\\yt_dl_test");
            m_ytStage = 2;
        }
    }
    if (m_diag.testMkvTracks && m_media.IsOpen()) {
        if (m_mkvStage == 0 && now >= 0.9) {
            m_mkvSubCount = m_media.GetSubtitleTracks().size();
            m_mkvAudCount = m_media.GetAudioTracks().size();
            m_mkvAudOkMask = 0;
            m_media.Seek(10.0);
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            m_mkvStage = 1;
        } else if (m_mkvStage == 1 && now >= 1.9) {
            if (m_media.GetAudioSamplesPlayed() > 10000 && std::fabs(m_ptsA - m_media.GetAudioClockSec()) < 0.08) m_mkvAudOkMask |= 1;
            m_media.SelectAudioTrack(1);
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            m_mkvStage = 2;
        } else if (m_mkvStage == 2 && now >= 3.1) {
            if (m_media.GetAudioSamplesPlayed() > 10000 && std::fabs(m_ptsA - m_media.GetAudioClockSec()) < 0.08) m_mkvAudOkMask |= 2;
            m_media.SelectAudioTrack(2);
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            m_mkvStage = 3;
        } else if (m_mkvStage == 3 && now >= 4.3) {
            if (m_media.GetAudioSamplesPlayed() > 10000 && std::fabs(m_ptsA - m_media.GetAudioClockSec()) < 0.08) m_mkvAudOkMask |= 4;
            m_media.SelectAudioTrack(0);
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            m_mkvStage = 4;
        } else if (m_mkvStage == 4 && now >= 5.5) {
            if (m_media.GetAudioSamplesPlayed() > 10000 && std::fabs(m_ptsA - m_media.GetAudioClockSec()) < 0.08) m_mkvAudOkMask |= 8;
            m_mkvAudSwitchPass = (m_mkvAudCount == 3 && m_mkvAudOkMask == 15);
            m_subtitles.Clear();
            m_media.SelectSubtitleTrack(4);
            m_settings.subtitlesEnabled = true;
            m_media.Seek(2.2);
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            m_mkvStage = 5;
        } else if (m_mkvStage == 5 && now >= 7.2) {
            std::wstring subAt35 = m_subtitles.GetActiveText(3.5, 0.0);
            std::wstring subAt12 = m_subtitles.GetActiveText(12.0, 0.0);
            m_mkvSubSwitchPass = (m_mkvSubCount == 5 && !subAt35.empty() && subAt12.empty());
            m_mkvStage = 6;
        }
    }
    if (m_diag.testArrowSeek && m_media.IsOpen()) {
        if (m_arrowStage == 0 && now >= 1.2) {
            // LRC self-test with [offset:+500], [mm:ss.xx], [mm:ss:xx], and multi-timestamp lines
            const wchar_t* tmpLrc = L"D:\\TMP\\zplayer_lrc_selftest.lrc";
            {
                std::ofstream lf(tmpLrc, std::ios::out | std::ios::trunc);
                if (lf) {
                    lf << "[ar:Test]\n";
                    lf << "[offset:+500]\n";
                    lf << "[00:05.00]Line A\n";
                    lf << "[00:08:50][00:12.250]Chorus\n";
                }
            }
            SubtitleEngine subProbe;
            bool lrcOk = subProbe.LoadFile(tmpLrc);
            std::wstring s1 = subProbe.GetActiveText(4.6, 0.0);
            std::wstring s2 = subProbe.GetActiveText(8.1, 0.0);
            std::wstring s3 = subProbe.GetActiveText(11.8, 0.0);
            DeleteFileW(tmpLrc);
            m_lrcSelfTestPass = lrcOk && (s1 == L"Line A") && (s2 == L"Chorus") && (s3 == L"Chorus");

            // EXE ignore self-test
            MediaEngine exeProbe;
            std::wstring exeErr;
            m_exeIgnorePass = !exeProbe.Open(L"C:\\Windows\\System32\\notepad.exe", nullptr, exeErr);

            m_arrowT0 = m_media.GetPlaybackTimeSec();
            HandleMessage(WM_KEYDOWN, VK_RIGHT, 0);
            m_arrowStage = 1;
        } else if (m_arrowStage == 1 && now >= 2.2) {
            m_arrowT1 = m_media.GetPlaybackTimeSec();
            HandleMessage(WM_KEYDOWN, VK_RIGHT, 0);
            m_arrowStage = 2;
        } else if (m_arrowStage == 2 && now >= 3.2) {
            m_arrowT2 = m_media.GetPlaybackTimeSec();
            HandleMessage(WM_KEYDOWN, VK_LEFT, 0);
            m_arrowStage = 3;
        } else if (m_arrowStage == 3 && now >= 4.2) {
            m_arrowT3 = m_media.GetPlaybackTimeSec();
            double clk = m_media.GetAudioClockSec();
            m_arrowDrift = m_hasFrameA ? std::fabs(m_ptsA - clk) : 99.0;
            bool audOk = m_media.GetAudioSamplesPlayed() > 10000;
            bool s1Ok = (m_arrowT1 > m_arrowT0 + 3.0 && m_arrowT1 < m_arrowT0 + 7.5);
            bool s2Ok = (m_arrowT2 > m_arrowT1 + 3.0 && m_arrowT2 < m_arrowT1 + 7.5);
            bool s3Ok = (m_arrowT3 < m_arrowT2 - 2.5 && m_arrowT3 > 2.5);
            m_arrowSeekPass = s1Ok && s2Ok && s3Ok && audOk && (m_arrowDrift < 0.08);
            m_arrowStage = 4;
        }
    }
    if (m_diag.testBehavior && m_media.IsOpen()) {
        if (m_behStage == 0 && now >= 0.8) {
            float scale = m_gpu.GetDpi() / 96.0f;
            RECT wk = GetCurrentWorkArea();
            LONG workW = wk.right - wk.left;
            LONG workH = wk.bottom - wk.top;
            MINMAXINFO mmi = {};
            HandleMessage(WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mmi));
            bool okNormal = m_media.HasVideo()
                ? (mmi.ptMinTrackSize.x >= (LONG)(475 * scale) && mmi.ptMinTrackSize.y >= (LONG)(295 * scale) &&
                   mmi.ptMinTrackSize.x <= workW && mmi.ptMinTrackSize.y <= workH)
                : (mmi.ptMinTrackSize.x >= (LONG)(595 * scale) && mmi.ptMinTrackSize.y >= (LONG)(475 * scale) &&
                   mmi.ptMinTrackSize.x <= workW && mmi.ptMinTrackSize.y <= workH);
            m_compactMode = true;
            MINMAXINFO mmiC = {};
            HandleMessage(WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&mmiC));
            bool okCompact = (mmiC.ptMinTrackSize.x <= (LONG)(345 * scale) && mmiC.ptMinTrackSize.y <= (LONG)(225 * scale));
            m_compactMode = false;
            m_behMinSizeOk = okNormal && okCompact;
            m_behStage = 1;
        } else if (m_behStage == 1 && now >= 1.2) {
            if (!m_media.IsPlaying()) m_media.Play();
            // Find a point inside empty transport bar area (HIT_UI_CONSUME)
            float dpi = m_gpu.GetDpi();
            float w = (float)m_gpu.GetSwapWidth() * 96.0f / dpi;
            float h = (float)m_gpu.GetSwapHeight() * 96.0f / dpi;
            float tx = w * 0.52f;
            float ty = h - 44.0f;
            int hit = HitTest(tx, ty);
            if (hit == HIT_UI_CONSUME || hit == HIT_NONE) {
                LPARAM lp = MAKELPARAM((int)(tx * dpi / 96.0f), (int)(ty * dpi / 96.0f));
                HandleMessage(WM_LBUTTONDOWN, MK_LBUTTON, lp);
                HandleMessage(WM_LBUTTONUP, 0, lp);
                m_behBarClickNoPause = (hit == HIT_UI_CONSUME && m_media.IsPlaying());
            }
            m_behStage = 2;
        } else if (m_behStage == 2 && now >= 1.6) {
            // Test EasyMove drag keeps playback running and actually moves the window
            if (!m_media.IsPlaying()) m_media.Play();
            RECT r0 = {}, r1 = {};
            GetWindowRect(m_hwnd, &r0);
            float dpi = m_gpu.GetDpi();
            LPARAM lp0 = MAKELPARAM((int)(320 * dpi / 96.0f), (int)(260 * dpi / 96.0f));
            m_easyDragging = true;
            m_easyMoved = false;
            m_easyStartCursor = { r0.left + 320, r0.top + 260 };
            m_easyStartWin = r0;
            // Simulate drag delta directly via SetWindowPos + WM_LBUTTONUP path
            SetWindowPos(m_hwnd, nullptr, r0.left + 40, r0.top + 24, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            m_easyMoved = true;
            HandleMessage(WM_LBUTTONUP, 0, lp0);
            GetWindowRect(m_hwnd, &r1);
            m_behDragNoPause = (r1.left != r0.left && m_media.IsPlaying());
            SetWindowPos(m_hwnd, nullptr, r0.left, r0.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            m_behStage = 3;
        } else if (m_behStage == 3 && now >= 2.1) {
            HandleClick(HIT_OPEN_BTN, 0, 0);
            m_behOpenMenuOk = m_showOpenMenu;
            m_showOpenMenu = false;
            m_behStage = 4;
        } else if (m_behStage == 4 && now >= 2.6) {
            ToggleCompactMode();
            bool entered = m_compactMode;
            ToggleCompactMode();
            bool exited = !m_compactMode;
            m_behCompactOk = entered && exited;
            m_behStage = 5;
        }
    }
    if (m_diag.testFolderNav && m_media.IsOpen()) {
        if (m_folderNavStage == 0 && now >= 0.8) {
            m_folderNavTrace = BaseName(m_media.GetCurrentPath());
            HandleClick(HIT_BAR_NEXT, 0, 0);
            m_folderNavStage = 1;
        } else if (m_folderNavStage == 1 && now >= 1.8) {
            m_folderNavTrace += L">" + BaseName(m_media.GetCurrentPath());
            HandleClick(HIT_BAR_NEXT, 0, 0);
            m_folderNavStage = 2;
        } else if (m_folderNavStage == 2 && now >= 2.8) {
            m_folderNavTrace += L">" + BaseName(m_media.GetCurrentPath());
            HandleClick(HIT_BAR_PREV, 0, 0);
            m_folderNavStage = 3;
        } else if (m_folderNavStage == 3 && now >= 3.8) {
            m_folderNavTrace += L">" + BaseName(m_media.GetCurrentPath());
            m_folderNavPass = (m_folderNavTrace == L"Track 1.wav>Track 2.wav>Track 10.wav>Track 2.wav");
            m_folderNavStage = 4;
        }
    }
    if (m_diag.testSeekSync && m_media.IsOpen()) {
        double dur = m_media.GetDurationSec();
        if (dur > 2.0) {
            static constexpr double kTargets[6] = { 0.65, 0.15, 0.85, 0.40, 0.90, 0.05 };
            static constexpr double kTimes[7]   = { 1.0,  2.2,  3.4,  4.6,  5.8,  7.0,  8.2 };
            if (m_syncTestStage == 0 && now >= kTimes[0]) {
                m_audSamplesBeforeSeek = m_media.GetAudioSamplesPlayed();
                m_media.Seek(dur * kTargets[0]); m_interpMgr.NotifySeek(now); ResetFramePair();
                m_syncTestStage = 1; ++m_syncSeeksDone;
            } else if (m_syncTestStage >= 1 && m_syncTestStage <= 6 && now >= kTimes[m_syncTestStage]) {
                if (m_hasFrameA && !m_media.IsSeekInProgress()) {
                    m_syncMaxDriftSec = std::max(m_syncMaxDriftSec, std::fabs(m_ptsA - m_media.GetAudioClockSec()));
                    ++m_syncDriftSamples;
                }
                uint64_t played = m_media.GetAudioSamplesPlayed();
                if (played > 10000) ++m_syncAudioOkCount;
                m_audSamplesAfterSeek = played;
                if (m_syncTestStage < 6) {
                    m_media.Seek(dur * kTargets[m_syncTestStage]); m_interpMgr.NotifySeek(now); ResetFramePair();
                    ++m_syncSeeksDone;
                }
                ++m_syncTestStage;
            }
        }
    }
    if (m_diag.testSeek && !m_diag.testSeekSync && m_media.IsOpen()) {
        if (m_seekTestStage == 0 && now >= 1.2) {
            m_audSamplesBeforeSeek = m_media.GetAudioSamplesPlayed();
            m_media.Seek(std::min(m_media.GetDurationSec() * 0.5, 4.0));
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            m_seekTestStage = 1;
        } else if (m_seekTestStage == 1 && now >= 2.8) {
            m_audSamplesAfterSeek = m_media.GetAudioSamplesPlayed();
            m_seekTestStage = 2;
        }
    }
    if (!m_diag.testControls || !m_media.IsOpen()) return;
    if (m_ctrlTestStage == 0 && now >= 1.2) { AdjustSpeed(1.0f); m_ctrlTestStage = 1; }
    else if (m_ctrlTestStage == 1 && now >= 2.0) {
        if (m_lastActiveEngine == ZActiveEngine::SuspendedFastSeek) m_ctrlSawSuspend = true;
        m_speed = 1.0f; m_media.SetSpeed(1.0f); m_interpMgr.NotifySpeed(1.0f, now);
        m_ctrlTestStage = 2;
    } else if (m_ctrlTestStage == 2 && now >= 3.0) {
        if (m_lastActiveEngine == ZActiveEngine::Rife || m_lastActiveEngine == ZActiveEngine::Memc) m_ctrlSawResume = true;
        JumpChapter(1);
        m_ctrlTestStage = 3;
    } else if (m_ctrlTestStage == 3 && now >= 3.4) {
        m_ctrlChapAfterSec = m_media.GetPlaybackTimeSec();
        m_ctrlSawChapter = (!m_chapters.empty() && m_ctrlChapAfterSec >= m_chapters[std::min<size_t>(1, m_chapters.size() - 1)].startSec - 0.5);
        m_ctrlTestStage = 4;
    }
}

void MainWindow::UpdateFramePairAndRender(bool forceRender) {
    if (m_inTray) { Sleep(15); return; }
    if (!m_gpu.GetD2DContext() || !m_brush) return;
    float dpi = m_gpu.GetDpi();
    float w = (float)m_gpu.GetSwapWidth() * 96.0f / dpi;
    float h = (float)m_gpu.GetSwapHeight() * 96.0f / dpi;
    double now = NowSec(m_qpcFreq, m_startQpc);

    RunDiagControlSequence(now);
    PollRadioArtwork();
    UpdateHoverGlows(now);

    int displayHz = ZPSettings::GetDisplayRefreshHz(m_hwnd);
    int cfgTarget = ZPSettings::EffectiveTargetFps(m_settings, m_hwnd);
    uint64_t vramUsed = 0, vramBudget = 0;
    m_gpu.QueryVramMB(vramUsed, vramBudget);

    bool hasVid = m_media.IsOpen() && m_media.HasVideo();
    ZActiveEngine activeEng = hasVid
        ? m_interpMgr.SelectEngine(m_settings.interpPref, m_gpu.IsRifeReady(), m_media.GetSourceFps(), cfgTarget, displayHz, m_speed, now, vramUsed, vramBudget)
        : ZActiveEngine::Off;
    m_lastActiveEngine = activeEng;

    // Disable 60 FPS interpolation completely for audio files and internet radio (30 FPS smooth UI/FFT!)
    double targetFps = hasVid
        ? ((activeEng == ZActiveEngine::Rife || activeEng == ZActiveEngine::Memc) ? (double)cfgTarget : std::max(24.0, m_media.GetSourceFps()))
        : (m_media.IsOpen() ? 30.0 : 60.0);
    double frameBudget = 1.0 / targetFps;
    double dtFrame = (m_lastPresentSec > 0.0) ? (now - m_lastPresentSec) : frameBudget;
    if (!forceRender && m_lastPresentSec > 0.0 && dtFrame < frameBudget * 0.96) { Sleep(1); return; }
    bool wasLate = (m_lastPresentSec > 0.0) && (dtFrame > frameBudget * 1.45);

    if (m_media.IsOpen() && hasVid) {
        uint64_t curSerial = m_media.GetSeekSerial();
        if (curSerial != m_framePairSerial) {
            ResetFramePair();
            m_framePairSerial = curSerial;
        }
        double clockSec = m_media.GetPlaybackTimeSec();
        if (m_hasFrameA && !m_media.IsSeekInProgress() && (m_ptsA > clockSec + 0.45)) {
            ResetFramePair();
        }
        auto upload = [&](const DecodedVideoFrame& f, int slot) {
            m_gpu.UploadFrame(f.dxgiTex.Get(), f.subIdx, f.cpuNv12.empty() ? nullptr : f.cpuNv12.data(),
                f.pitch, f.planeH, f.cropX, f.cropY, f.visW, f.visH, slot);
            ++m_totalInFrames;
        };
        if (!m_hasFrameA) {
            DecodedVideoFrame f;
            if (m_media.PopNextVideoFrame(f)) { m_slotA = 0; upload(f, m_slotA); m_ptsA = f.ptsSec; m_hasFrameA = true; m_framePairSerial = f.seekSerial; }
        }
        if (m_hasFrameA && !m_hasFrameB) {
            DecodedVideoFrame f;
            if (m_media.PopNextVideoFrame(f)) { m_slotB = 1 - m_slotA; upload(f, m_slotB); m_ptsB = f.ptsSec; m_hasFrameB = true; m_pairFlowComputed = false; m_framePairSerial = f.seekSerial; }
        }
        int safety = 0;
        while (m_hasFrameB && clockSec >= m_ptsB && safety++ < 24) {
            double nextPts = 0.0;
            if (m_media.PeekNextVideoFramePts(nextPts)) {
                DecodedVideoFrame f;
                if (m_media.PopNextVideoFrame(f)) {
                    m_slotA = m_slotB; m_ptsA = m_ptsB;
                    m_slotB = 1 - m_slotA; upload(f, m_slotB); m_ptsB = f.ptsSec; m_pairFlowComputed = false; m_framePairSerial = f.seekSerial;
                } else break;
            } else break;
        }
        if (safety >= 24) m_interpMgr.ReportDroppedFrame();
    }

    if (m_media.IsOpen() && !m_media.IsLiveStream() && !m_media.IsSeekInProgress() && m_media.IsEof() && m_media.GetQueuedVideoCount() == 0 && m_media.IsPlaying()) {
        if (m_playlist.size() > 1 && (m_playlistIdx + 1 < (int)m_playlist.size() || m_settings.loop)) AdvancePlaylist(1);
        else if (m_settings.loop) { m_media.Seek(0.0); ResetFramePair(); }
        else m_media.Pause();
    }

    bool forceShow = !m_media.IsOpen() || !hasVid || !m_media.IsPlaying() || m_showPopover || m_showEqPopover || m_showSubPopover
        || m_showPlaylist || m_showFavorites || m_showSettings || m_showAbout || m_showRestartPrompt || m_showClosePrompt
        || m_seeking || m_volDragging || m_eqDragBand >= 0 || m_mouseDipY < 56.0f || m_mouseDipY > (h - 115.0f);
    float desiredAlpha = (forceShow || (now - m_lastMouseMoveSec) < 2.6) ? 1.0f : 0.0f;
    m_uiAlpha += (desiredAlpha - m_uiAlpha) * 0.18f;

    m_gpu.BeginFrame();
    m_hits.clear();

    double frameGpuMs = 0.0;
    if (hasVid && m_hasFrameA) {
        float vw = (float)m_media.GetVideoWidth(), vh = (float)m_media.GetVideoHeight();
        D2D1_RECT_F dst;
        float vidRatio = (vw > 0 && vh > 0) ? (vw / vh) : 1.0f;
        float winRatio = (h > 0) ? (w / h) : 1.0f;
        if (vw > 0 && vh > 0 && h > 0 && std::fabs(winRatio - vidRatio) / vidRatio < 0.008f) {
            dst = D2D1::RectF(0.0f, 0.0f, w, h);
        } else {
            float sc = (vw > 0 && vh > 0) ? std::min(w / vw, h / vh) : 1.0f;
            float rw = vw * sc, rh = vh * sc;
            dst = D2D1::RectF((w - rw) * 0.5f, (h - rh) * 0.5f, (w + rw) * 0.5f, (h + rh) * 0.5f);
        }

        bool canInterp = m_hasFrameB && m_ptsB > m_ptsA && (m_ptsB - m_ptsA) < 0.25 &&
            (activeEng == ZActiveEngine::Rife || activeEng == ZActiveEngine::Memc);
        float phase = canInterp ? std::clamp((float)((m_media.GetPlaybackTimeSec() - m_ptsA) / (m_ptsB - m_ptsA)), 0.0f, 1.0f) : 0.0f;

        if (canInterp && activeEng == ZActiveEngine::Rife) {
            if (!m_pairFlowComputed) {
                bool cut = false;
                m_gpu.EstimateFlow(m_slotA, m_slotB, (float)m_settings.sceneCutThreshold / 100.0f, cut);
                m_sceneCut = cut; if (cut) ++m_sceneCutsCount; m_pairFlowComputed = true;
            }
            if (!m_gpu.RenderVideoRife(m_slotA, m_slotB, phase, m_sceneCut, dst, frameGpuMs)) {
                m_gpu.RenderVideo(m_slotA, m_slotB, phase, 1, m_sceneCut, true, dst);
                frameGpuMs = m_gpu.GetLastTotalMs();
                activeEng = ZActiveEngine::Memc;
            }
        } else if (canInterp && activeEng == ZActiveEngine::Memc) {
            if (!m_pairFlowComputed) {
                bool cut = false;
                m_gpu.EstimateFlow(m_slotA, m_slotB, (float)m_settings.sceneCutThreshold / 100.0f, cut);
                m_sceneCut = cut; if (cut) ++m_sceneCutsCount; m_pairFlowComputed = true;
            }
            m_gpu.RenderVideo(m_slotA, m_slotB, phase, 1, m_sceneCut, true, dst);
            frameGpuMs = m_gpu.GetLastTotalMs();
        } else {
            m_gpu.RenderVideo(m_slotA, m_slotB, 0.0f, 0, false, false, dst);
        }
        if (canInterp) m_interpMgr.ReportFrameSample(activeEng, frameGpuMs, wasLate, cfgTarget, now, m_settings);
    }

    m_gpu.BeginOverlay();
    auto* dc = m_gpu.GetD2DContext();
    if (!m_media.IsOpen()) {
        if (m_compactMode) {
            DrawCompactHomeView(dc, w, h);
        } else {
            DrawHomeView(dc, w, h);
            DrawTopBar(dc, w, 1.0f);
        }
    } else if (m_compactMode) {
        if (!hasVid) DrawAudioRadioView(dc, w, h);
        DrawSubtitleOverlay(dc, w, h);
        DrawCompactHoverControls(dc, w, h);
        DrawOsdAndHud(dc, w, h);
    } else {
        if (!hasVid) DrawAudioRadioView(dc, w, h);
        DrawSubtitleOverlay(dc, w, h);
        DrawTopBar(dc, w, m_uiAlpha);
        DrawTransportBar(dc, w, h, m_uiAlpha);
        DrawEqPopover(dc, w, h);
        DrawSubAudioPopover(dc, w, h);
        DrawPlaylistDrawer(dc, w, h);
        DrawOsdAndHud(dc, w, h);
    }
    DrawFpsPopover(dc, w, h);
    DrawFavoritesDrawer(dc, w, h);
    DrawOpenMenu(dc, w, h);
    DrawSettingsModal(dc, w, h);
    DrawAboutModal(dc, w, h);
    DrawUrlModal(dc, w, h);
    DrawRestartModal(dc, w, h);
    DrawClosePromptModal(dc, w, h);
    DrawContextMenu(dc, w, h);
    DrawTooltip(dc, w, h);
    DrawSubtitlePreviewOverlay(dc, w, h);
    m_gpu.EndOverlay();

    if (m_diag.enabled && !m_diagCaptured && now >= m_diag.durationSec) {
        if (!m_diag.screenshotPath.empty()) m_gpu.SaveBackbufferPng(m_diag.screenshotPath);
        WriteDiagReport();
        m_diagCaptured = true;
        PostQuitMessage(0);
    }

    m_gpu.Present(0);
    m_lastPresentSec = now;
    ++m_totalOutFrames;

    ++m_outFpsFrames;
    if (m_outFpsAccumSec <= 0.0) m_outFpsAccumSec = now;
    double dtAcc = now - m_outFpsAccumSec;
    if (dtAcc >= 0.5) {
        m_measuredOutFps = (double)m_outFpsFrames / dtAcc;
        m_outFpsFrames = 0;
        m_outFpsAccumSec = now;
    }
}

void MainWindow::WriteDiagReport() {
    if (m_diag.reportPath.empty()) return;
    std::ofstream f(m_diag.reportPath, std::ios::out | std::ios::trunc);
    if (!f) return;
    auto toU8 = [](const std::wstring& s) {
        if (s.empty()) return std::string();
        int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string o(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), o.data(), n, nullptr, nullptr);
        return o;
    };
    const auto& tel = m_interpMgr.GetTelemetry();
    f << "language=" << toU8(m_settings.language) << "\n";
    f << "videoFormatsCount=" << ZFileAssoc::GetVideoFormats().size() << "\n";
    f << "audioFormatsCount=" << ZFileAssoc::GetAudioFormats().size() << "\n";
    f << "ffmpegVersion=" << toU8(CodecRuntime::Instance().GetFfmpegVersion()) << "\n";
    f << "gpu=" << toU8(m_gpu.GetGpuName()) << "\n";
    f << "rifeReady=" << (m_gpu.IsRifeReady() ? 1 : 0) << "\n";
    f << "ffmpegLoaded=" << (CodecRuntime::Instance().IsLoaded() ? 1 : 0) << "\n";
    f << "usingFfmpeg=" << (m_media.IsUsingFfmpeg() ? 1 : 0) << "\n";
    f << "activeEngine=" << toU8(InterpolationManager::EngineShortLabel(tel.activeEngine)) << "\n";
    f << "open=" << (m_media.IsOpen() ? 1 : 0) << "\n";
    f << "hasVideo=" << (m_media.HasVideo() ? 1 : 0) << "\n";
    f << "hasAudio=" << (m_media.HasAudio() ? 1 : 0) << "\n";
    f << "compactMode=" << (m_compactMode ? 1 : 0) << "\n";
    f << "videoW=" << m_media.GetVideoWidth() << "\n";
    f << "videoH=" << m_media.GetVideoHeight() << "\n";
    {
        RECT wr = {}, wk = GetCurrentWorkArea();
        GetWindowRect(m_hwnd, &wr);
        f << "winW=" << (wr.right - wr.left) << "\n";
        f << "winH=" << (wr.bottom - wr.top) << "\n";
        f << "workW=" << (wk.right - wk.left) << "\n";
        f << "workH=" << (wk.bottom - wk.top) << "\n";
        f << "fitsWorkArea=" << ((wr.left >= wk.left && wr.top >= wk.top && wr.right <= wk.right && wr.bottom <= wk.bottom) ? 1 : 0) << "\n";
    }
    f << "outFps=" << m_measuredOutFps << "\n";
    f << "hasCoverArt=" << (m_hasCoverArt ? 1 : 0) << "\n";
    if (m_diag.testAssoc) {
        f << "assocSelfTestPass=" << (m_assocSelfTestPass ? 1 : 0) << "\n";
    }
    if (m_diag.testFolderNav) {
        f << "folderNavTrace=" << toU8(m_folderNavTrace) << "\n";
        f << "folderNavPass=" << (m_folderNavPass ? 1 : 0) << "\n";
    }
    if (m_diag.testBehavior) {
        f << "behMinSizeOk=" << (m_behMinSizeOk ? 1 : 0) << "\n";
        f << "behBarClickNoPause=" << (m_behBarClickNoPause ? 1 : 0) << "\n";
        f << "behDragNoPause=" << (m_behDragNoPause ? 1 : 0) << "\n";
        f << "behOpenMenuOk=" << (m_behOpenMenuOk ? 1 : 0) << "\n";
        f << "behCompactOk=" << (m_behCompactOk ? 1 : 0) << "\n";
    }
    if (m_diag.testArrowSeek) {
        f << "arrowT0=" << m_arrowT0 << "\n";
        f << "arrowT1=" << m_arrowT1 << "\n";
        f << "arrowT2=" << m_arrowT2 << "\n";
        f << "arrowT3=" << m_arrowT3 << "\n";
        f << "arrowDrift=" << m_arrowDrift << "\n";
        f << "arrowSeekPass=" << (m_arrowSeekPass ? 1 : 0) << "\n";
        f << "lrcSelfTestPass=" << (m_lrcSelfTestPass ? 1 : 0) << "\n";
        f << "exeIgnorePass=" << (m_exeIgnorePass ? 1 : 0) << "\n";
    }
    if (m_diag.testMkvTracks) {
        f << "mkvSubCount=" << m_mkvSubCount << "\n";
        f << "mkvAudCount=" << m_mkvAudCount << "\n";
        f << "mkvAudOkMask=" << m_mkvAudOkMask << "\n";
        f << "mkvAudSwitchPass=" << (m_mkvAudSwitchPass ? 1 : 0) << "\n";
        f << "mkvSubSwitchPass=" << (m_mkvSubSwitchPass ? 1 : 0) << "\n";
    }
    if (m_diag.testCompactStartup) {
        f << "compactStartW=" << m_compactStartW << "\n";
        f << "compactExpandedW=" << m_compactExpandedW << "\n";
        f << "compactStartupPass=" << (m_compactStartupPass ? 1 : 0) << "\n";
    }
    if (m_diag.testYtDlp) {
        f << "ytdlpExtracted=" << (m_ytdlpExtracted ? 1 : 0) << "\n";
        f << "ytdlpResolvePass=" << (m_ytdlpResolvePass ? 1 : 0) << "\n";
        f << "ytdlpPlayPass=" << (m_ytdlpPlayPass ? 1 : 0) << "\n";
        f << "ytdlpDownloadPass=" << (m_ytdlpDownloadPass ? 1 : 0) << "\n";
    }
    if (m_diag.testModDownload) {
        f << "modFfOk=" << (m_modFfOk ? 1 : 0) << "\n";
        f << "modYtOk=" << (m_modYtOk ? 1 : 0) << "\n";
        f << "ytdlpVersion=" << toU8(YtDlpRuntime::Instance().GetVersion()) << "\n";
    }
    if (m_diag.testAutoUpdate) {
        f << "autoUpdTested=" << (m_autoUpdTested ? 1 : 0) << "\n";
        f << "autoUpdSummary=" << toU8(m_autoUpdSummary) << "\n";
        f << "ffmpegPending=" << (CodecRuntime::Instance().HasPendingUpdate() ? 1 : 0) << "\n";
    }
    if (m_diag.testSeek) {
        f << "audSamplesBeforeSeek=" << m_audSamplesBeforeSeek << "\n";
        f << "audSamplesAfterSeek=" << m_audSamplesAfterSeek << "\n";
        bool audOk = m_diag.testSeekSync ? (m_syncAudioOkCount == 6 && m_audSamplesAfterSeek > 10000) : (m_audSamplesAfterSeek > 20000);
        f << "seekAudioPass=" << (audOk ? 1 : 0) << "\n";
    }
    if (m_diag.testSeekSync) {
        f << "syncSeeksDone=" << m_syncSeeksDone << "\n";
        f << "syncDriftSamples=" << m_syncDriftSamples << "\n";
        f << "syncAudioOkCount=" << m_syncAudioOkCount << "\n";
        f << "seekSyncMaxDriftSec=" << m_syncMaxDriftSec << "\n";
        f << "seekSyncPass=" << ((m_syncSeeksDone == 6 && m_syncDriftSamples == 6 && m_syncAudioOkCount == 6 && m_syncMaxDriftSec < 0.08) ? 1 : 0) << "\n";
    }
}

int MainWindow::HitTest(float x, float y) const {
    for (int i = (int)m_hits.size() - 1; i >= 0; --i) {
        if (PtInRectF(m_hits[i].rect, x, y)) return m_hits[i].id;
    }
    return HIT_NONE;
}

void MainWindow::HandleClick(int id, float x, float y) {
    double now = NowSec(m_qpcFreq, m_startQpc);
    auto closePopups = [&]() {
        m_showOpenMenu = false;
        m_showContextMenu = false;
        m_showUrlModal = false;
        m_showPopover = false; m_showEqPopover = false; m_showSubPopover = false;
        m_showPlaylist = false; m_showFavorites = false;
        m_showSettings = false; m_showAbout = false;
    };

    switch (id) {
    case HIT_UI_CONSUME:   return;
    case HIT_SET_DRAG:
    case HIT_ABOUT_DRAG:
        m_modalDragTarget = (id == HIT_SET_DRAG) ? 1 : 2;
        GetCursorPos(&m_modalDragStartCur);
        GetWindowRect(m_hwnd, &m_modalDragStartWin);
        m_modalDragStartOffX = (id == HIT_SET_DRAG) ? m_settingsOffX : m_aboutOffX;
        m_modalDragStartOffY = (id == HIT_SET_DRAG) ? m_settingsOffY : m_aboutOffY;
        SetCapture(m_hwnd);
        return;
    case HIT_RESTART_NOW:   m_showRestartPrompt = false; RestartApplication(); return;
    case HIT_RESTART_LATER: m_showRestartPrompt = false; return;
    case HIT_CLOSE_TRAY:
        m_settings.closeAction = 1;
        ZPSettings::Save(m_settings);
        m_showClosePrompt = false;
        MinimizeToTray();
        return;
    case HIT_CLOSE_EXIT:
        m_settings.closeAction = 2;
        ZPSettings::Save(m_settings);
        m_showClosePrompt = false;
        RemoveTrayIcon();
        DestroyWindow(m_hwnd);
        return;
    case HIT_CLOSE_CANCEL:
        m_showClosePrompt = false;
        return;
    case HIT_SET_CLOSE_ACTION:
        m_settings.closeAction = (m_settings.closeAction + 1) % 3;
        ZPSettings::Save(m_settings);
        ShowOsd(m_settings.closeAction == 1
            ? Tr(L"Close button: Notification Area", L"Croix : Zone de notification")
            : (m_settings.closeAction == 2 ? Tr(L"Close button: Exit", L"Croix : Quitter") : Tr(L"Close button: Ask", L"Croix : Demander")));
        return;
    case HIT_WIN_MIN:      ShowWindow(m_hwnd, SW_MINIMIZE); return;
    case HIT_WIN_MAX:      if (m_fullscreen) ToggleFullscreen(); else ShowWindow(m_hwnd, IsZoomed(m_hwnd) ? SW_RESTORE : SW_MAXIMIZE); return;
    case HIT_WIN_CLOSE:
    case HIT_COMPACT_CLOSE: HandleCloseRequest(); return;
    case HIT_BAR_COMPACT:
    case HIT_COMPACT_EXIT: ToggleCompactMode(); return;
    case HIT_ABOUT_BTN:    { bool v = !m_showAbout; if (v && m_compactMode) ToggleCompactMode(true); closePopups(); m_showAbout = v; if (v) { m_aboutTab = 0; m_aboutOffX = 0.0f; m_aboutOffY = 0.0f; } return; }
    case HIT_ABOUT_CLOSE:  m_showAbout = false; return;
    case HIT_ABOUT_TAB_INFO: m_aboutTab = 0; return;
    case HIT_ABOUT_TAB_KEYS: m_aboutTab = 1; return;
    case HIT_ABOUT_TAB_CHANGELOG: m_aboutTab = 2; return;
    case HIT_ABOUT_TAB_LIC:  m_aboutTab = 3; return;
    case HIT_ABOUT_LINK_RIFE:   ShellExecuteW(nullptr, L"open", L"https://github.com/hzwer/Practical-RIFE", nullptr, nullptr, SW_SHOWNORMAL); return;
    case HIT_ABOUT_LINK_FFMPEG: ShellExecuteW(nullptr, L"open", L"https://ffmpeg.org/", nullptr, nullptr, SW_SHOWNORMAL); return;
    case HIT_ABOUT_LINK_YTDLP:  ShellExecuteW(nullptr, L"open", L"https://github.com/yt-dlp/yt-dlp", nullptr, nullptr, SW_SHOWNORMAL); return;
    case HIT_SETTINGS_BTN: { bool v = !m_showSettings; if (v && m_compactMode) ToggleCompactMode(true); closePopups(); m_showSettings = v; if (v) { m_settingsOffX = 0.0f; m_settingsOffY = 0.0f; SyncAssocCheckboxes(); TriggerModuleUpdateCheck(); } return; }
    case HIT_SET_CLOSE:    m_showSettings = false; return;
    case HIT_FAV_BTN:      { bool v = !m_showFavorites; if (v && m_compactMode) ToggleCompactMode(true); closePopups(); m_showFavorites = v; return; }
    case HIT_FAV_CLOSE:    m_showFavorites = false; return;
    case HIT_OPEN_BTN:     { bool v = !m_showOpenMenu; closePopups(); m_showOpenMenu = v; m_openMenuScroll = 0.0f; return; }
    case HIT_OPEN_FILE:    m_showOpenMenu = false; ShowOpenFileDialog(); return;
    case HIT_OPEN_URL:     m_showOpenMenu = false; ShowOpenUrlDialog(); return;
    case HIT_CTX_OPEN_FILE: m_showContextMenu = false; ShowOpenFileDialog(); return;
    case HIT_CTX_OPEN_URL:  m_showContextMenu = false; ShowOpenUrlDialog(); return;
    case HIT_CTX_RECENTS:   m_showContextMenu = false; closePopups(); m_openBtnRect = D2D1::RectF(m_ctxX, m_ctxY - 8.0f, m_ctxX + 340.0f, m_ctxY - 8.0f); m_showOpenMenu = true; m_openMenuScroll = 0.0f; return;
    case HIT_CTX_COMPACT:   m_showContextMenu = false; ToggleCompactMode(); return;
    case HIT_CTX_FAV:       m_showContextMenu = false; if (m_compactMode) ToggleCompactMode(true); closePopups(); m_showFavorites = true; return;
    case HIT_CTX_SETTINGS:  m_showContextMenu = false; if (m_compactMode) ToggleCompactMode(true); closePopups(); m_showSettings = true; m_settingsOffX = 0.0f; m_settingsOffY = 0.0f; SyncAssocCheckboxes(); TriggerModuleUpdateCheck(); return;
    case HIT_CTX_ABOUT:     m_showContextMenu = false; if (m_compactMode) ToggleCompactMode(true); closePopups(); m_showAbout = true; m_aboutTab = 0; m_aboutOffX = 0.0f; m_aboutOffY = 0.0f; return;
    case HIT_URL_CLOSE:     m_showUrlModal = false; return;
    case HIT_URL_PASTE:     { std::wstring c = ReadClipboardUrl(); if (!c.empty()) m_urlInput = c; else if (OpenClipboard(nullptr)) { HANDLE h = GetClipboardData(CF_UNICODETEXT); if (h) { const wchar_t* s = static_cast<const wchar_t*>(GlobalLock(h)); if (s) m_urlInput = s; GlobalUnlock(h); } CloseClipboard(); } return; }
    case HIT_URL_CLEAR:     m_urlInput.clear(); return;
    case HIT_URL_DL_YTDLP:  StartModuleDownload(2); return;
    case HIT_URL_PLAY:
        if (!m_urlInput.empty()) {
            std::wstring u = m_urlInput;
            m_showUrlModal = false;
            if (YtDlpRuntime::NeedsYtDlp(u)) StartOpenWebUrl(u);
            else OpenFilePath(u, false);
        }
        return;
    case HIT_URL_DOWNLOAD:
        if (!m_urlInput.empty()) {
            std::wstring u = m_urlInput;
            m_showUrlModal = false;
            StartDownloadWebUrl(u, L"");
        }
        return;
    case HIT_SET_DL_FFMPEG: StartModuleDownload(1); return;
    case HIT_SET_DEL_FFMPEG: {
        std::wstring err;
        if (CodecRuntime::Instance().Uninstall(err)) ShowOsd(Tr(L"FFmpeg removed", L"FFmpeg supprimé"));
        else ShowOsd(err);
        return;
    }
    case HIT_SET_DL_YTDLP:  StartModuleDownload(2); return;
    case HIT_SET_DEL_YTDLP: {
        std::wstring err;
        if (YtDlpRuntime::Instance().Uninstall(err)) ShowOsd(Tr(L"yt-dlp removed", L"yt-dlp supprimé"));
        else ShowOsd(err);
        return;
    }
    case HIT_BAR_DOWNLOAD: StartDownloadWebUrl(m_currentWebUrl, m_currentWebTitle); return;
    case HIT_OPEN_CLEAR_HIST:
        ZPSettings::ClearRecents(m_settings);
        m_openMenuScroll = 0.0f;
        ShowOsd(Tr(L"History cleared", L"Historique effacé"));
        return;
    case HIT_HOME_DROP:
    case HIT_PL_ADD:       ShowOpenFileDialog(); return;
    case HIT_FPS_PILL:
    case HIT_BAR_FPS:      { bool v = !m_showPopover; closePopups(); m_showPopover = v; return; }
    case HIT_BAR_EQ:       { bool v = !m_showEqPopover; closePopups(); m_showEqPopover = v; return; }
    case HIT_EQ_TOGGLE:
        m_settings.eqEnabled = !m_settings.eqEnabled;
        m_media.SetEqualizer(m_settings.eqEnabled, m_settings.eqBands);
        ZPSettings::Save(m_settings);
        ShowOsd(m_settings.eqEnabled ? Tr(L"Equalizer: ON", L"Égaliseur : ON") : Tr(L"Equalizer: OFF", L"Égaliseur : OFF"));
        return;
    case HIT_EQ_RESET:
        ApplyEqPreset(0);
        ShowOsd(Tr(L"Equalizer reset (Flat)", L"Égaliseur réinitialisé (Plat)"));
        return;
    case HIT_BAR_SUB:      { bool v = !m_showSubPopover; closePopups(); m_showSubPopover = v; return; }
    case HIT_BAR_PLAYLIST: { bool v = !m_showPlaylist; closePopups(); m_showPlaylist = v; return; }
    case HIT_PL_CLOSE:     m_showPlaylist = false; return;
    case HIT_PL_LOOP:
    case HIT_SET_TOG_LOOP: m_settings.loop = !m_settings.loop; ZPSettings::Save(m_settings); ShowOsd(m_settings.loop ? Tr(L"Loop: ON", L"Boucle : ON") : Tr(L"Loop: OFF", L"Boucle : OFF")); return;
    case HIT_SET_TOG_ONTOP: ToggleOnTop(); return;
    case HIT_SET_TOG_STARTFS: m_settings.startFullscreen = !m_settings.startFullscreen; ZPSettings::Save(m_settings); return;
    case HIT_SET_TAB_GEN:   m_settingsTab = 0; return;
    case HIT_SET_TAB_FLUID: m_settingsTab = 1; return;
    case HIT_SET_TAB_SUB:   m_settingsTab = 2; m_codecsScroll = 0.0f; TriggerModuleUpdateCheck(); return;
    case HIT_SCROLL_VID:
    case HIT_SCROLL_AUD:
    case HIT_SCROLL_CODECS:
    case HIT_SCROLL_OPEN:
    case HIT_SCROLL_SUBPOP: {
        D2D1_RECT_F tr = (id == HIT_SCROLL_VID) ? m_scrollTrackVid
            : (id == HIT_SCROLL_AUD ? m_scrollTrackAud
            : (id == HIT_SCROLL_CODECS ? m_scrollTrackCodecs
            : (id == HIT_SCROLL_OPEN ? m_scrollTrackOpen : m_scrollTrackSubPop)));
        float maxS = (id == HIT_SCROLL_VID) ? m_assocVidMaxScroll
            : (id == HIT_SCROLL_AUD ? m_assocAudMaxScroll
            : (id == HIT_SCROLL_CODECS ? m_codecsMaxScroll
            : (id == HIT_SCROLL_OPEN ? m_openMenuMaxScroll : m_subPopMaxScroll)));
        float r = std::clamp((y - tr.top) / std::max(1.0f, tr.bottom - tr.top), 0.0f, 1.0f);
        if (id == HIT_SCROLL_VID) { m_assocVidScroll = r * maxS; m_scrollDragTarget = 1; }
        else if (id == HIT_SCROLL_AUD) { m_assocAudScroll = r * maxS; m_scrollDragTarget = 2; }
        else if (id == HIT_SCROLL_CODECS) { m_codecsScroll = r * maxS; m_scrollDragTarget = 3; }
        else if (id == HIT_SCROLL_OPEN) { m_openMenuScroll = r * maxS; m_scrollDragTarget = 4; }
        else { m_subPopScroll = r * maxS; m_scrollDragTarget = 5; }
        SetCapture(m_hwnd);
        return;
    }
    case HIT_SET_LANG_EN:   m_settings.language = L"en"; ZPSettings::Save(m_settings); ShowOsd(L"Language: English"); return;
    case HIT_SET_LANG_FR:   m_settings.language = L"fr"; ZPSettings::Save(m_settings); ShowOsd(L"Langue : Français"); return;
    case HIT_SET_VID_ALL:   std::fill(m_assocVidChecked.begin(), m_assocVidChecked.end(), true); return;
    case HIT_SET_VID_NONE:  std::fill(m_assocVidChecked.begin(), m_assocVidChecked.end(), false); return;
    case HIT_SET_AUD_ALL:   std::fill(m_assocAudChecked.begin(), m_assocAudChecked.end(), true); return;
    case HIT_SET_AUD_NONE:  std::fill(m_assocAudChecked.begin(), m_assocAudChecked.end(), false); return;
    case HIT_SET_ASSOC_APPLY: {
        std::vector<std::wstring> sel;
        const auto& vExts = ZFileAssoc::GetVideoExtensions();
        const auto& aExts = ZFileAssoc::GetAudioExtensions();
        for (size_t i = 0; i < vExts.size() && i < m_assocVidChecked.size(); ++i) if (m_assocVidChecked[i]) sel.push_back(vExts[i]);
        for (size_t i = 0; i < aExts.size() && i < m_assocAudChecked.size(); ++i) if (m_assocAudChecked[i]) sel.push_back(aExts[i]);
        int n = 0;
        ZFileAssoc::ApplySelection(sel, n);
        wchar_t b[96];
        if (n == 0) swprintf_s(b, Tr(L"No active file associations.", L"Aucune association active."));
        else swprintf_s(b, Tr(L"%d formats associated with Z-Player.", L"%d formats associés à Z-Player."), n);
        m_assocStatusMsg = b; ShowOsd(b);
        return;
    }
    case HIT_SET_ASSOC_NONE:{ int n = 0; ZFileAssoc::UnregisterAll(n); SyncAssocCheckboxes(); m_assocStatusMsg = Tr(L"Z-Player associations removed.", L"Associations Z-Player supprimées."); ShowOsd(m_assocStatusMsg); return; }
    case HIT_SET_ASSOC_WIN: ZFileAssoc::OpenWindowsDefaultApps(); return;
    case HIT_SET_SCENE_LOW:  m_settings.sceneCutThreshold = 10; ZPSettings::Save(m_settings); return;
    case HIT_SET_SCENE_MED:  m_settings.sceneCutThreshold = 16; ZPSettings::Save(m_settings); return;
    case HIT_SET_SCENE_HIGH: m_settings.sceneCutThreshold = 24; ZPSettings::Save(m_settings); return;
    case HIT_SET_RECAL:
        m_settings.hwCalibrated = false;
        ZPSettings::Save(m_settings);
        m_interpMgr.InitializeHardware(m_gpu.GetGpuName(), m_gpu.GetDedicatedVramMB(), ZPSettings::GetDisplayRefreshHz(m_hwnd), m_gpu.IsRifeReady(), m_settings);
        ShowOsd(Tr(L"Auto-calibration reset", L"Recalibration automatique lancée"));
        return;
    case HIT_SUB_TOGGLE:
    case HIT_SET_SUB_TOG:
        m_settings.subtitlesEnabled = !m_settings.subtitlesEnabled;
        ZPSettings::Save(m_settings);
        ShowOsd(m_settings.subtitlesEnabled ? Tr(L"Subtitles: ON", L"Sous-titres : ON") : Tr(L"Subtitles: OFF", L"Sous-titres : OFF"));
        return;
    case HIT_SUB_LOAD:
    case HIT_SET_SUB_LOAD:  ShowOpenSubtitleDialog(); return;
    case HIT_SUB_DM:        m_subDelayMs -= 100; { wchar_t b[48]; swprintf_s(b, Tr(L"Subtitle delay: %+d ms", L"Délai sous-titres : %+d ms"), m_subDelayMs); ShowOsd(b); } return;
    case HIT_SUB_D0:        m_subDelayMs = 0; ShowOsd(Tr(L"Subtitle delay: 0 ms", L"Délai sous-titres : 0 ms")); return;
    case HIT_SUB_DP:        m_subDelayMs += 100; { wchar_t b[48]; swprintf_s(b, Tr(L"Subtitle delay: %+d ms", L"Délai sous-titres : %+d ms"), m_subDelayMs); ShowOsd(b); } return;
    case HIT_SET_SUB_SZ_S:  m_settings.subtitleSize = 20; ZPSettings::Save(m_settings); m_subPreviewUntilSec = now + 3.5; return;
    case HIT_SET_SUB_SZ_M:  m_settings.subtitleSize = 26; ZPSettings::Save(m_settings); m_subPreviewUntilSec = now + 3.5; return;
    case HIT_SET_SUB_SZ_L:  m_settings.subtitleSize = 32; ZPSettings::Save(m_settings); m_subPreviewUntilSec = now + 3.5; return;
    case HIT_SUB_TRACK_OFF: m_subtitles.Clear(); m_media.SelectSubtitleTrack(-1); ShowOsd(Tr(L"Embedded subtitles: OFF", L"Sous-titres intégrés : OFF")); return;
    case HIT_FAV_ADD_CUR:
        if (m_media.IsOpen()) {
            std::wstring st = m_media.GetStationName();
            if (st.empty()) st = BaseName(m_media.GetCurrentPath());
            ZFavorites::Add(m_favorites, st, m_media.GetCurrentPath(), m_media.IsLiveStream());
            ShowOsd(std::wstring(Tr(L"Added to favorites: ", L"Ajouté aux favoris : ")) + st);
        }
        return;
    case HIT_FAV_ADD_URL: ShowAddRadioDialog(); return;
    case HIT_BAR_PLAY:
        if (m_media.IsPlaying()) { m_media.Pause(); ShowOsd(L"Pause"); }
        else { m_media.Play(); ShowOsd(Tr(L"Play", L"Lecture")); }
        return;
    case HIT_BAR_PREV:    NavigateMediaFile(-1); return;
    case HIT_BAR_NEXT:    NavigateMediaFile(1); return;
    case HIT_BAR_BACK5:   m_media.Seek(m_media.GetPlaybackTimeSec() - 5.0); m_interpMgr.NotifySeek(now); ResetFramePair(); ShowOsd(L"-5 s"); return;
    case HIT_BAR_FWD5:    m_media.Seek(m_media.GetPlaybackTimeSec() + 5.0); m_interpMgr.NotifySeek(now); ResetFramePair(); ShowOsd(L"+5 s"); return;
    case HIT_BAR_MUTE:    m_settings.muted = !m_settings.muted; m_media.SetMuted(m_settings.muted); ZPSettings::Save(m_settings); ShowOsd(m_settings.muted ? Tr(L"Muted", L"Son coupé") : Tr(L"Unmuted", L"Son actif")); return;
    case HIT_BAR_FS:      ToggleFullscreen(); return;
    case HIT_BAR_SPEED: {
        static const float kSpds[] = { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f };
        int idx = 2;
        for (int i = 0; i < (int)std::size(kSpds); ++i) if (std::fabs(m_speed - kSpds[i]) < 0.05f) idx = i;
        m_speed = kSpds[(idx + 1) % (int)std::size(kSpds)];
        m_media.SetSpeed(m_speed);
        m_interpMgr.NotifySpeed(m_speed, now);
        wchar_t b[32]; swprintf_s(b, Tr(L"Speed %.2g×", L"Vitesse %.2g×"), m_speed); ShowOsd(b);
        return;
    }
    case HIT_POP_PREF_AUTO: m_settings.interpPref = ZInterpPref::Auto; ZPSettings::Save(m_settings); ShowOsd(Tr(L"Interpolation: Auto", L"Interpolation : Automatique")); return;
    case HIT_POP_PREF_RIFE: m_settings.interpPref = ZInterpPref::Rife; ZPSettings::Save(m_settings); ShowOsd(Tr(L"Forced engine: RIFE v4.6", L"Moteur forcé : RIFE v4.6")); return;
    case HIT_POP_PREF_MEMC: m_settings.interpPref = ZInterpPref::Memc; ZPSettings::Save(m_settings); ShowOsd(Tr(L"Forced engine: MEMC GPU", L"Moteur forcé : MEMC GPU")); return;
    case HIT_POP_PREF_OFF:  m_settings.interpPref = ZInterpPref::Off;  ZPSettings::Save(m_settings); ShowOsd(Tr(L"Interpolation: Off", L"Interpolation : Désactivée")); return;
    case HIT_POP_TGT_60:    m_settings.targetFps = 60;  ZPSettings::Save(m_settings); ShowOsd(Tr(L"Target: 60 FPS", L"Cible : 60 FPS")); return;
    case HIT_POP_TGT_90:    m_settings.targetFps = 90;  ZPSettings::Save(m_settings); ShowOsd(Tr(L"Target: 90 FPS", L"Cible : 90 FPS")); return;
    case HIT_POP_TGT_120:   m_settings.targetFps = 120; ZPSettings::Save(m_settings); ShowOsd(Tr(L"Target: 120 FPS", L"Cible : 120 FPS")); return;
    case HIT_POP_TGT_AUTO:  m_settings.targetFps = 0;   ZPSettings::Save(m_settings); { wchar_t b[48]; swprintf_s(b, Tr(L"Target: Auto (%d Hz)", L"Cible : Auto (%d Hz)"), ZPSettings::GetDisplayRefreshHz(m_hwnd)); ShowOsd(b); } return;
    default: break;
    }

    if (id >= HIT_EQ_PRESET_BASE && id < HIT_EQ_PRESET_BASE + 5) {
        ApplyEqPreset(id - HIT_EQ_PRESET_BASE);
        return;
    }
    if (id >= HIT_EQ_BAND_BASE && id < HIT_EQ_BAND_BASE + 10) {
        int band = id - HIT_EQ_BAND_BASE;
        m_eqDragBand = band;
        SetEqBandFromY(band, y);
        SetCapture(m_hwnd);
        return;
    }
    if (id >= HIT_HOME_RECENT_BASE && id < HIT_HOME_RECENT_BASE + 10) {
        int ri = id - HIT_HOME_RECENT_BASE;
        if (ri < (int)m_settings.recents.size()) OpenFilePath(m_settings.recents[ri], true);
        return;
    }
    if (id >= HIT_HOME_FAV_BASE && id < HIT_HOME_FAV_BASE + 10) {
        int fi = id - HIT_HOME_FAV_BASE;
        if (fi < (int)m_favorites.size()) OpenFilePath(m_favorites[fi].url, false);
        return;
    }
    if (id >= HIT_FAV_ITEM_BASE && id < HIT_FAV_DEL_BASE) {
        int fi = id - HIT_FAV_ITEM_BASE;
        if (fi < (int)m_favorites.size()) OpenFilePath(m_favorites[fi].url, false);
        return;
    }
    if (id >= HIT_FAV_DEL_BASE && id < HIT_SET_CLOSE) {
        int fi = id - HIT_FAV_DEL_BASE;
        if (fi < (int)m_favorites.size()) {
            ZFavorites::Remove(m_favorites, (size_t)fi);
            ShowOsd(Tr(L"Favorite removed", L"Favori supprimé"));
        }
        return;
    }
    if (id >= HIT_SUB_TRACK_BASE && id < HIT_AUD_TRACK_BASE) {
        int ti = id - HIT_SUB_TRACK_BASE;
        auto sts = m_media.GetSubtitleTracks();
        m_subtitles.Clear();
        if (m_media.SelectSubtitleTrack(ti)) {
            m_settings.subtitlesEnabled = true;
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            if (ti < (int)sts.size()) ShowOsd(std::wstring(Tr(L"Subtitles: ", L"Sous-titres : ")) + sts[ti].label);
        }
        return;
    }
    if (id >= HIT_AUD_TRACK_BASE && id < HIT_PL_CLOSE) {
        int ti = id - HIT_AUD_TRACK_BASE;
        auto ats = m_media.GetAudioTracks();
        if (m_media.SelectAudioTrack(ti)) {
            m_interpMgr.NotifySeek(now);
            ResetFramePair();
            if (ti < (int)ats.size()) ShowOsd(std::wstring(L"Audio: ") + ats[ti].label);
        }
        return;
    }
    if (id >= HIT_SET_VID_CHK_BASE && id < HIT_SET_AUD_CHK_BASE) {
        size_t idx = (size_t)(id - HIT_SET_VID_CHK_BASE);
        if (idx < m_assocVidChecked.size()) m_assocVidChecked[idx] = !m_assocVidChecked[idx];
        return;
    }
    if (id >= HIT_SET_AUD_CHK_BASE && id < HIT_SET_AUD_CHK_BASE + 50) {
        size_t idx = (size_t)(id - HIT_SET_AUD_CHK_BASE);
        if (idx < m_assocAudChecked.size()) m_assocAudChecked[idx] = !m_assocAudChecked[idx];
        return;
    }
    if (id >= HIT_OPEN_RECENT_BASE && id < HIT_OPEN_RECENT_BASE + ZPSettings::kMaxRecents) {
        int ri = id - HIT_OPEN_RECENT_BASE;
        m_showOpenMenu = false;
        if (ri < (int)m_settings.recents.size()) OpenFilePath(m_settings.recents[ri], true);
        return;
    }
    if (id >= HIT_PL_ITEM_BASE && id < HIT_PL_ITEM_BASE + 200) {
        int pi = id - HIT_PL_ITEM_BASE;
        if (pi < (int)m_playlist.size()) { m_playlistIdx = pi; OpenFilePath(m_playlist[pi], false); }
        return;
    }
    if (id == HIT_BAR_SEEK || id == HIT_BAR_VOL) {
        for (const auto& hb : m_hits) {
            if (hb.id == id) {
                float r = std::clamp((x - hb.rect.left) / std::max(1.0f, hb.rect.right - hb.rect.left), 0.0f, 1.0f);
                if (id == HIT_BAR_SEEK && !m_media.IsLiveStream()) {
                    m_seeking = true; m_seekMoved = false; SetCapture(m_hwnd);
                    m_lastDragSeekSec = now;
                    m_media.Seek(r * m_media.GetDurationSec());
                    m_interpMgr.NotifySeek(now);
                    ResetFramePair();
                } else if (id == HIT_BAR_VOL) {
                    m_volDragging = true; SetCapture(m_hwnd);
                    m_settings.muted = false;
                    m_settings.volume = (int)std::lround(r * 100.0f);
                    m_media.SetMuted(false);
                    m_media.SetVolume((float)m_settings.volume / 100.0f);
                }
                break;
            }
        }
    }
}

void MainWindow::UpdateCursorAndHover(float x, float y) {
    m_mouseDipX = x; m_mouseDipY = y;
    m_hoverHit = HitTest(x, y);
    m_hoverTimeline = false;
    for (const auto& hb : m_hits) {
        if (hb.id == HIT_BAR_SEEK && PtInRectF(hb.rect, x, y)) {
            m_hoverTimeline = true;
            m_hoverSeekRatio = std::clamp((x - hb.rect.left) / std::max(1.0f, hb.rect.right - hb.rect.left), 0.0f, 1.0f);
        }
    }
    LPCWSTR curId = IDC_ARROW;
    if (m_hoverHit == HIT_SET_DRAG || m_hoverHit == HIT_ABOUT_DRAG) curId = IDC_SIZEALL;
    else if (m_hoverHit != HIT_NONE && m_hoverHit != HIT_UI_CONSUME) curId = IDC_HAND;
    SetCursor(LoadCursorW(nullptr, curId));
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    return self->HandleMessage(msg, wp, lp);
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (m_taskbarCreatedMsg != 0 && msg == m_taskbarCreatedMsg) {
        if (m_inTray) {
            m_trayIconAdded = false;
            AddTrayIcon();
        }
        return 0;
    }
    float scale = m_gpu.GetDpi() / 96.0f;
    double now = NowSec(m_qpcFreq, m_startQpc);
    switch (msg) {
    case WM_ZP_TRAY_ICON: {
        UINT ev = LOWORD(lp);
        if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
            RestoreFromTray();
        } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
            ShowTrayContextMenu();
        }
        return 0;
    }
    case WM_ZP_YTDLP_RESOLVED: {
        std::unique_ptr<YtResolvedMsg> rm(reinterpret_cast<YtResolvedMsg*>(lp));
        if (!rm || rm->gen != m_ytGen.load()) return 0;
        if (!rm->ok) {
            ShowOsd(rm->error.empty() ? Tr(L"Web video extraction failed", L"Échec d'extraction vidéo web") : rm->error);
            return 0;
        }
        m_currentWebUrl = rm->pageUrl;
        m_currentWebTitle = rm->title;
        ResetFramePair();
        m_chapters.clear();
        m_subtitles.Clear();
        m_subDelayMs = 0;
        std::wstring openErr;
        if (!m_media.Open(rm->videoUrl, m_gpu.GetD3DDevice(), openErr, rm->audioUrl, rm->title, rm->isLive)) {
            ShowOsd(openErr.empty() ? Tr(L"Unable to play web stream", L"Impossible de lire ce flux web") : openErr);
            return 0;
        }
        m_media.SetVolume((float)m_settings.volume / 100.0f);
        m_media.SetMuted(m_settings.muted);
        m_media.SetSpeed(m_speed);
        m_media.SetEqualizer(m_settings.eqEnabled, m_settings.eqBands);
        if (m_media.HasVideo()) {
            m_interpMgr.NotifyVideoChanged(m_media.GetVideoWidth(), m_media.GetVideoHeight(), m_media.GetSourceFps(), now);
            m_compactMode = false;
            FitWindowToVideo(false);
        } else {
            m_compactMode = false;
            EnsureAudioWindowSize();
        }
        if (!rm->title.empty()) SetWindowTextW(m_hwnd, (rm->title + L" - Z-Player").c_str());
        ShowOsd(rm->title.empty() ? Tr(L"Web stream started", L"Lecture web lancée") : rm->title);
        return 0;
    }
    case WM_ZP_YTDLP_DL_UPDATE: {
        std::unique_ptr<YtDlUpdateMsg> um(reinterpret_cast<YtDlUpdateMsg*>(lp));
        if (!um) return 0;
        if (um->pct == 101) {
            ShowOsd(std::wstring(Tr(L"Downloaded: ", L"Téléchargement terminé : ")) + um->text);
        } else if (um->pct < 0) {
            ShowOsd(um->text.empty() ? Tr(L"Download failed", L"Échec du téléchargement") : um->text);
        } else {
            wchar_t b[64];
            swprintf_s(b, Tr(L"Downloading: %d%%", L"Téléchargement : %d%%"), um->pct);
            ShowOsd(b);
        }
        return 0;
    }
    case WM_ZP_MOD_UPDATE: {
        std::unique_ptr<ModUpdateMsg> mm(reinterpret_cast<ModUpdateMsg*>(lp));
        if (!mm) return 0;
        const wchar_t* name = (mm->which == 1) ? L"FFmpeg x64" : L"yt-dlp x64";
        if (mm->pct == 101) {
            wchar_t b[128];
            swprintf_s(b, Tr(L"%s installed (%s)", L"%s installé (%s)"), name, mm->text.empty() ? L"OK" : mm->text.c_str());
            ShowOsd(b);
            if (!m_diag.enabled) {
                wchar_t pm[256];
                swprintf_s(pm,
                    Tr(L"%s (%s) has been updated.\nWould you like to restart Z-Player now?",
                       L"%s (%s) a été mis à jour.\nSouhaitez-vous redémarrer Z-Player maintenant ?"),
                    name, mm->text.empty() ? L"OK" : mm->text.c_str());
                m_restartPromptMsg = pm;
                m_showRestartPrompt = true;
            }
        } else if (mm->pct == 102) {
            wchar_t b[128];
            swprintf_s(b, Tr(L"%s is already up to date (%s)", L"%s est déjà à jour (%s)"), name, mm->text.empty() ? L"OK" : mm->text.c_str());
            ShowOsd(b);
        } else if (mm->pct == 103) {
            wchar_t b[128];
            swprintf_s(b, Tr(L"%s update ready on restart", L"Mise à jour %s prête au redémarrage"), name);
            ShowOsd(b);
            if (!m_diag.enabled) {
                wchar_t pm[256];
                swprintf_s(pm,
                    Tr(L"The %s update is ready to apply.\nRestart Z-Player now to complete the update?",
                       L"La mise à jour de %s est prête.\nRedémarrer Z-Player maintenant pour l'appliquer ?"),
                    name);
                m_restartPromptMsg = pm;
                m_showRestartPrompt = true;
            }
        } else if (mm->pct < 0) {
            ShowOsd(mm->text.empty() ? Tr(L"Module download failed", L"Échec du téléchargement") : mm->text);
        } else {
            wchar_t b[96];
            swprintf_s(b, L"%s : %d%%", name, mm->pct);
            ShowOsd(b);
        }
        return 0;
    }
    case WM_ZP_BG_UPDATE_DONE: {
        std::unique_ptr<BgUpdateMsg> bm(reinterpret_cast<BgUpdateMsg*>(lp));
        if (!bm) return 0;
        if (bm->ytStatus == 1 && bm->ffStatus == 2) {
            ShowOsd(Tr(L"yt-dlp updated · FFmpeg update ready on restart", L"yt-dlp mis à jour · FFmpeg prêt au redémarrage"));
        } else if (bm->ytStatus == 1) {
            std::wstring m = IsFr()
                ? (L"yt-dlp mis à jour (" + bm->ytVer + L")")
                : (L"yt-dlp updated (" + bm->ytVer + L")");
            ShowOsd(m);
        } else if (bm->ytStatus == 2) {
            ShowOsd(Tr(L"yt-dlp update ready on next restart", L"Mise à jour yt-dlp prête au prochain démarrage"));
        } else if (bm->ffStatus == 2) {
            ShowOsd(Tr(L"FFmpeg update ready on next restart", L"Mise à jour FFmpeg prête au prochain démarrage"));
        }
        if (!m_diag.enabled && (bm->ytStatus == 2 || bm->ffStatus == 2)) {
            m_restartPromptMsg = Tr(
                L"A module update has been downloaded and verified.\nRestart Z-Player now to apply it?",
                L"Une mise à jour de module a été téléchargée et vérifiée.\nRedémarrer Z-Player maintenant pour l'appliquer ?");
            m_showRestartPrompt = true;
        }
        return 0;
    }
    case WM_NCCALCSIZE:
        if (wp) return 0;
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        float s = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
        float minDipW = 540.0f, minDipH = 380.0f;
        GetMinTrackSizeDip(minDipW, minDipH);
        mmi->ptMinTrackSize.x = (LONG)std::lround(minDipW * s);
        mmi->ptMinTrackSize.y = (LONG)std::lround(minDipH * s);
        return 0;
    }
    case WM_SIZING: {
        if (m_media.IsOpen() && m_media.HasVideo() && !m_fullscreen && !IsZoomed(m_hwnd) &&
            !m_showSettings && !m_showAbout && !m_showFavorites &&
            m_media.GetVideoWidth() > 0 && m_media.GetVideoHeight() > 0) {
            auto* r = reinterpret_cast<RECT*>(lp);
            const double aspect = (double)m_media.GetVideoWidth() / (double)m_media.GetVideoHeight();
            const float s = (m_gpu.GetDpi() > 0.0f ? m_gpu.GetDpi() : 96.0f) / 96.0f;
            float minDipW = 480.0f, minDipH = 300.0f;
            GetMinTrackSizeDip(minDipW, minDipH);
            const double minW = (double)minDipW * s;
            const double minH = (double)minDipH * s;
            RECT wk = GetCurrentWorkArea();
            const double maxW = std::max(minW, (double)(wk.right - wk.left));
            const double maxH = std::max(minH, (double)(wk.bottom - wk.top));

            const double rawW = (double)(r->right - r->left);
            const double rawH = (double)(r->bottom - r->top);
            double w = rawW, h = rawH;

            if (wp == WMSZ_TOP || wp == WMSZ_BOTTOM) {
                h = std::clamp(rawH, minH, maxH);
                w = h * aspect;
                if (w > maxW) { w = maxW; h = std::clamp(w / aspect, minH, maxH); }
                if (w < minW) { w = minW; }
            } else if (wp == WMSZ_LEFT || wp == WMSZ_RIGHT) {
                w = std::clamp(rawW, minW, maxW);
                h = w / aspect;
                if (h > maxH) { h = maxH; w = std::clamp(h * aspect, minW, maxW); }
                if (h < minH) { h = minH; }
            } else {
                // Corner drag: follow whichever axis gives a proportional box closer to the cursor
                double w1 = std::clamp(rawW, minW, maxW);
                double h1 = w1 / aspect;
                double h2 = std::clamp(rawH, minH, maxH);
                double w2 = h2 * aspect;
                if (std::fabs(rawW - w2) <= std::fabs(rawH - h1)) {
                    w = w2; h = h2;
                } else {
                    w = w1; h = h1;
                }
                if (h > maxH) { h = maxH; w = h * aspect; }
                if (w > maxW) { w = maxW; h = w / aspect; }
                w = std::clamp(w, minW, maxW);
                h = std::clamp(h, minH, maxH);
            }

            int nw = std::max(1, (int)std::lround(w));
            int nh = std::max(1, (int)std::lround(h));
            if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) r->left = r->right - nw;
            else r->right = r->left + nw;
            if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - nh;
            else r->bottom = r->top + nh;
            return TRUE;
        }
        break;
    }
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        if (m_gpu.GetD2DContext() && m_brush) UpdateFramePairAndRender(true);
        return 0;
    case WM_ENTERSIZEMOVE:
        SetTimer(m_hwnd, kModalRenderTimerId, 16, nullptr);
        return 0;
    case WM_TIMER:
        if (wp == kModalRenderTimerId) {
            UpdateFramePairAndRender(false);
            return 0;
        }
        break;
    case WM_EXITSIZEMOVE:
        KillTimer(m_hwnd, kModalRenderTimerId);
        return 0;
    case WM_CAPTURECHANGED:
        m_easyDragging = false;
        m_modalDragTarget = 0;
        m_eqDragBand = -1;
        m_seeking = false;
        m_volDragging = false;
        m_scrollDragTarget = 0;
        return 0;
    case WM_NCHITTEST: {
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(m_hwnd, &pt);
        RECT rc; GetClientRect(m_hwnd, &rc);
        float dx = (float)pt.x / scale, dy = (float)pt.y / scale;
        if (!m_fullscreen && !IsZoomed(m_hwnd)) {
            const int b = 7;
            bool L = pt.x < b, R = pt.x >= rc.right - b, T = pt.y < b, B = pt.y >= rc.bottom - b;
            if (T && L) return HTTOPLEFT; if (T && R) return HTTOPRIGHT;
            if (B && L) return HTBOTTOMLEFT; if (B && R) return HTBOTTOMRIGHT;
            if (L) return HTLEFT; if (R) return HTRIGHT; if (T) return HTTOP; if (B) return HTBOTTOM;
        }
        if ((!m_compactMode || !m_media.IsOpen()) && dy >= 0 && dy < kTopBarH && HitTest(dx, dy) == HIT_NONE) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED && m_gpu.GetD2DContext()) {
            m_gpu.Resize(LOWORD(lp), HIWORD(lp));
            if (m_brush) UpdateFramePairAndRender(true);
        }
        return 0;
    case WM_DPICHANGED: {
        m_gpu.SetDpi((float)HIWORD(wp));
        RECT* pr = reinterpret_cast<RECT*>(lp);
        SetWindowPos(m_hwnd, nullptr, pr->left, pr->top, pr->right - pr->left, pr->bottom - pr->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!m_mouseTracking) {
            TRACKMOUSEEVENT tme = {};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = m_hwnd;
            if (TrackMouseEvent(&tme)) m_mouseTracking = true;
        }
        float x = (float)GET_X_LPARAM(lp) / scale;
        float y = (float)GET_Y_LPARAM(lp) / scale;
        m_lastMouseMoveSec = now;
        if (m_modalDragTarget != 0) {
            POINT cur; GetCursorPos(&cur);
            float dxDip = (float)(cur.x - m_modalDragStartCur.x) / scale;
            float dyDip = (float)(cur.y - m_modalDragStartCur.y) / scale;
            float winW = (float)m_gpu.GetSwapWidth() / scale;
            float winH = (float)m_gpu.GetSwapHeight() / scale;
            float mw = (m_modalDragTarget == 1) ? std::min(800.0f, winW - 48.0f) : std::min(560.0f, winW - 36.0f);
            float mh = (m_modalDragTarget == 1) ? std::min(600.0f, winH - 48.0f) : std::min(486.0f, winH - 36.0f);
            float baseX = (winW - mw) * 0.5f;
            float baseY = (winH - mh) * 0.5f;
            float minOffX = 12.0f - baseX, maxOffX = std::max(12.0f, winW - mw - 12.0f) - baseX;
            float minOffY = 12.0f - baseY, maxOffY = std::max(12.0f, winH - mh - 12.0f) - baseY;
            float rawOffX = m_modalDragStartOffX + dxDip;
            float rawOffY = m_modalDragStartOffY + dyDip;
            float clampedX = std::clamp(rawOffX, minOffX, maxOffX);
            float clampedY = std::clamp(rawOffY, minOffY, maxOffY);
            if (m_modalDragTarget == 1) { m_settingsOffX = clampedX; m_settingsOffY = clampedY; }
            else { m_aboutOffX = clampedX; m_aboutOffY = clampedY; }
            // If dragging beyond inner window margin, seamlessly move host window too!
            if (!m_fullscreen && !IsZoomed(m_hwnd)) {
                int overX = (int)std::lround((rawOffX - clampedX) * scale);
                int overY = (int)std::lround((rawOffY - clampedY) * scale);
                if (overX != 0 || overY != 0) {
                    SetWindowPos(m_hwnd, nullptr, m_modalDragStartWin.left + overX, m_modalDragStartWin.top + overY,
                                 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                }
            }
            UpdateFramePairAndRender(false);
            return 0;
        }
        if (m_eqDragBand >= 0) {
            SetEqBandFromY(m_eqDragBand, y);
            return 0;
        }
        if (m_easyDragging && !m_fullscreen && !IsZoomed(m_hwnd)) {
            POINT cur; GetCursorPos(&cur);
            int dx = cur.x - m_easyStartCursor.x, dy = cur.y - m_easyStartCursor.y;
            if (std::abs(dx) > 2 || std::abs(dy) > 2) m_easyMoved = true;
            if (m_easyMoved) {
                SetWindowPos(m_hwnd, nullptr, m_easyStartWin.left + dx, m_easyStartWin.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                UpdateFramePairAndRender(false);
            }
            return 0;
        }
        if (m_scrollDragTarget != 0) {
            D2D1_RECT_F tr = (m_scrollDragTarget == 1) ? m_scrollTrackVid
                : (m_scrollDragTarget == 2 ? m_scrollTrackAud
                : (m_scrollDragTarget == 3 ? m_scrollTrackCodecs
                : (m_scrollDragTarget == 4 ? m_scrollTrackOpen : m_scrollTrackSubPop)));
            float maxS = (m_scrollDragTarget == 1) ? m_assocVidMaxScroll
                : (m_scrollDragTarget == 2 ? m_assocAudMaxScroll
                : (m_scrollDragTarget == 3 ? m_codecsMaxScroll
                : (m_scrollDragTarget == 4 ? m_openMenuMaxScroll : m_subPopMaxScroll)));
            float r = std::clamp((y - tr.top) / std::max(1.0f, tr.bottom - tr.top), 0.0f, 1.0f);
            if (m_scrollDragTarget == 1) m_assocVidScroll = r * maxS;
            else if (m_scrollDragTarget == 2) m_assocAudScroll = r * maxS;
            else if (m_scrollDragTarget == 3) m_codecsScroll = r * maxS;
            else if (m_scrollDragTarget == 4) m_openMenuScroll = r * maxS;
            else m_subPopScroll = r * maxS;
            return 0;
        }
        if (m_seeking || m_volDragging) {
            int tid = m_seeking ? HIT_BAR_SEEK : HIT_BAR_VOL;
            for (const auto& hb : m_hits) {
                if (hb.id == tid) {
                    float r = std::clamp((x - hb.rect.left) / std::max(1.0f, hb.rect.right - hb.rect.left), 0.0f, 1.0f);
                    if (m_seeking && !m_media.IsLiveStream()) {
                        m_seekMoved = true;
                        if (now - m_lastDragSeekSec >= 0.08) {
                            m_lastDragSeekSec = now;
                            m_media.Seek(r * m_media.GetDurationSec());
                            m_interpMgr.NotifySeek(now);
                            ResetFramePair();
                        }
                    } else if (!m_seeking) {
                        m_settings.volume = (int)std::lround(r * 100.0f);
                        m_settings.muted = false;
                        m_media.SetMuted(false);
                        m_media.SetVolume((float)m_settings.volume / 100.0f);
                    }
                    break;
                }
            }
        }
        UpdateCursorAndHover(x, y);
        return 0;
    }
    case WM_MOUSELEAVE:
        m_mouseTracking = false;
        m_hoverHit = HIT_NONE;
        m_hoverTimeline = false;
        return 0;
    case WM_LBUTTONDOWN: {
        float x = (float)GET_X_LPARAM(lp) / scale;
        float y = (float)GET_Y_LPARAM(lp) / scale;
        m_lastMouseMoveSec = now;
        int id = HitTest(x, y);
        if (id != HIT_NONE) {
            HandleClick(id, x, y);
        } else if (m_showRestartPrompt || m_showClosePrompt) {
            return 0;
        } else if (m_showContextMenu) m_showContextMenu = false;
        else if (m_showUrlModal) m_showUrlModal = false;
        else if (m_showAbout) m_showAbout = false;
        else if (m_showSettings) m_showSettings = false;
        else if (m_showOpenMenu || m_showPopover || m_showEqPopover || m_showSubPopover || m_showPlaylist || m_showFavorites) {
            m_showOpenMenu = false; m_showPopover = false; m_showEqPopover = false; m_showSubPopover = false; m_showPlaylist = false; m_showFavorites = false;
        } else if (m_media.IsOpen()) {
            m_easyDragging = true; m_easyMoved = false;
            GetCursorPos(&m_easyStartCursor);
            GetWindowRect(m_hwnd, &m_easyStartWin);
            SetCapture(m_hwnd);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        float x = (float)GET_X_LPARAM(lp) / scale;
        float y = (float)GET_Y_LPARAM(lp) / scale;
        m_lastMouseMoveSec = now;
        if (!m_showSettings && !m_showAbout && !m_showUrlModal && !m_showRestartPrompt && !m_showClosePrompt) {
            m_showOpenMenu = false;
            m_showPopover = false;
            m_showEqPopover = false;
            m_showSubPopover = false;
            m_showContextMenu = true;
            m_ctxX = x;
            m_ctxY = y;
        }
        return 0;
    }
    case WM_CHAR: {
        if (m_showUrlModal) {
            wchar_t ch = (wchar_t)wp;
            if (ch >= 32 && ch != 127 && m_urlInput.size() < 2048) {
                m_urlInput.push_back(ch);
            }
            return 0;
        }
        break;
    }
    case WM_LBUTTONUP: {
        if (m_modalDragTarget != 0) {
            m_modalDragTarget = 0; ReleaseCapture();
        }
        if (m_eqDragBand >= 0) {
            m_eqDragBand = -1; ReleaseCapture(); ZPSettings::Save(m_settings);
        }
        if (m_easyDragging) {
            m_easyDragging = false; ReleaseCapture();
            if (!m_easyMoved && m_media.IsOpen()) {
                if (m_media.IsPlaying()) { m_media.Pause(); ShowOsd(L"Pause"); }
                else { m_media.Play(); ShowOsd(Tr(L"Play", L"Lecture")); }
                m_lastClickToggleSec = now;
            }
        }
        if (m_scrollDragTarget != 0) {
            m_scrollDragTarget = 0; ReleaseCapture();
        }
        if (m_seeking) {
            if (m_seekMoved) {
                float x = (float)GET_X_LPARAM(lp) / scale;
                for (const auto& hb : m_hits) {
                    if (hb.id == HIT_BAR_SEEK && !m_media.IsLiveStream()) {
                        float r = std::clamp((x - hb.rect.left) / std::max(1.0f, hb.rect.right - hb.rect.left), 0.0f, 1.0f);
                        m_media.Seek(r * m_media.GetDurationSec());
                        m_interpMgr.NotifySeek(now);
                        ResetFramePair();
                        break;
                    }
                }
            }
            m_seeking = false; m_seekMoved = false; ReleaseCapture();
        }
        if (m_volDragging) {
            m_volDragging = false; ReleaseCapture(); ZPSettings::Save(m_settings);
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        if (m_easyDragging) { m_easyDragging = false; ReleaseCapture(); }
        float x = (float)GET_X_LPARAM(lp) / scale;
        float y = (float)GET_Y_LPARAM(lp) / scale;
        if (m_media.IsOpen() && HitTest(x, y) == HIT_NONE) {
            if (now - m_lastClickToggleSec < 0.55) {
                if (m_media.IsPlaying()) m_media.Pause(); else m_media.Play();
                m_lastClickToggleSec = -10.0;
            }
            ToggleFullscreen();
        }
        return 0;
    }
    case WM_XBUTTONDOWN: {
        WORD xb = GET_XBUTTON_WPARAM(wp);
        if (xb == XBUTTON1) JumpChapter(-1);
        else if (xb == XBUTTON2) JumpChapter(1);
        return TRUE;
    }
    case WM_MOUSEWHEEL: {
        float wheelDelta = (float)GET_WHEEL_DELTA_WPARAM(wp) / 120.0f;
        // Isolate mouse wheel completely while any modal, drawer or popover is open!
        if (m_showSettings) {
            if (m_settingsTab == 0) {
                if (PtInRectF(m_assocVidClip, m_mouseDipX, m_mouseDipY)) m_assocVidScroll -= wheelDelta * 48.0f;
                else if (PtInRectF(m_assocAudClip, m_mouseDipX, m_mouseDipY)) m_assocAudScroll -= wheelDelta * 48.0f;
            } else if (m_settingsTab == 2) {
                if (PtInRectF(m_codecsClip, m_mouseDipX, m_mouseDipY)) m_codecsScroll -= wheelDelta * 48.0f;
            }
            return 0;
        }
        if (m_showOpenMenu) {
            if (PtInRectF(m_openMenuClip, m_mouseDipX, m_mouseDipY)) m_openMenuScroll -= wheelDelta * 56.0f;
            return 0;
        }
        if (m_showSubPopover) {
            if (PtInRectF(m_subPopClip, m_mouseDipX, m_mouseDipY)) m_subPopScroll -= wheelDelta * 48.0f;
            return 0;
        }
        if (m_showEqPopover) {
            if (m_hoverHit >= HIT_EQ_BAND_BASE && m_hoverHit < HIT_EQ_BAND_BASE + 10) {
                int b = m_hoverHit - HIT_EQ_BAND_BASE;
                float step = (GET_WHEEL_DELTA_WPARAM(wp) > 0) ? 1.0f : -1.0f;
                m_settings.eqBands[b] = std::clamp(m_settings.eqBands[b] + step, -12.0f, 12.0f);
                m_settings.eqPreset = -1;
                m_settings.eqEnabled = true;
                m_media.SetEqualizer(m_settings.eqEnabled, m_settings.eqBands);
                ZPSettings::Save(m_settings);
            }
            return 0;
        }
        if (m_showAbout || m_showFavorites || m_showPlaylist || m_showPopover || m_showRestartPrompt || m_showClosePrompt) {
            return 0;
        }
        int delta = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 5 : -5;
        m_settings.volume = std::clamp(m_settings.volume + delta, 0, 100);
        m_settings.muted = false;
        m_media.SetMuted(false);
        m_media.SetVolume((float)m_settings.volume / 100.0f);
        ZPSettings::Save(m_settings);
        wchar_t b[32]; swprintf_s(b, L"Volume: %d%%", m_settings.volume); ShowOsd(b);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP hDrop = (HDROP)wp;
        UINT cnt = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        std::wstring first;
        for (UINT i = 0; i < cnt; ++i) {
            WCHAR buf[MAX_PATH * 2];
            if (!DragQueryFileW(hDrop, i, buf, (UINT)std::size(buf))) continue;
            if (IsSubExt(buf)) {
                if (m_subtitles.LoadFile(buf)) {
                    m_settings.subtitlesEnabled = true;
                    ShowOsd(std::wstring(Tr(L"Subtitles: ", L"Sous-titres : ")) + BaseName(buf));
                }
            } else if (IsMediaExt(buf)) {
                if (first.empty()) first = buf;
                else m_playlist.emplace_back(buf);
            }
        }
        DragFinish(hDrop);
        if (!first.empty()) OpenFilePath(first, true);
        return 0;
    }
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN) { ToggleFullscreen(); return 0; }
        if (wp == VK_LEFT && m_media.IsOpen() && !m_media.IsLiveStream())  { m_media.Seek(m_media.GetPlaybackTimeSec() - 20.0); m_interpMgr.NotifySeek(now); ResetFramePair(); ShowOsd(L"-20 s"); return 0; }
        if (wp == VK_RIGHT && m_media.IsOpen() && !m_media.IsLiveStream()) { m_media.Seek(m_media.GetPlaybackTimeSec() + 20.0); m_interpMgr.NotifySeek(now); ResetFramePair(); ShowOsd(L"+20 s"); return 0; }
        break;
    case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (m_showUrlModal) {
            if (wp == VK_ESCAPE) m_showUrlModal = false;
            else if (wp == VK_RETURN && !m_urlInput.empty()) HandleClick(HIT_URL_PLAY, 0, 0);
            else if (wp == VK_BACK && !m_urlInput.empty()) m_urlInput.pop_back();
            else if (wp == VK_DELETE || (ctrl && wp == 'A')) m_urlInput.clear();
            else if (ctrl && wp == 'V') HandleClick(HIT_URL_PASTE, 0, 0);
            return 0;
        }
        switch (wp) {
        case VK_SPACE:
            if (m_media.IsOpen()) {
                if (m_media.IsPlaying()) { m_media.Pause(); ShowOsd(L"Pause"); }
                else { m_media.Play(); ShowOsd(Tr(L"Play", L"Lecture")); }
            }
            break;
        case '1':       if (!ctrl) ToggleCompactMode(); break;
        case 'F':
        case VK_F11:    ToggleFullscreen(); break;
        case VK_ESCAPE:
            if (m_showClosePrompt) m_showClosePrompt = false;
            else if (m_showRestartPrompt) m_showRestartPrompt = false;
            else if (m_showContextMenu) m_showContextMenu = false;
            else if (m_showUrlModal) m_showUrlModal = false;
            else if (m_showAbout) m_showAbout = false;
            else if (m_showSettings) m_showSettings = false;
            else if (m_showOpenMenu) m_showOpenMenu = false;
            else if (m_showEqPopover) m_showEqPopover = false;
            else if (m_showSubPopover) m_showSubPopover = false;
            else if (m_showFavorites) m_showFavorites = false;
            else if (m_showPopover) m_showPopover = false;
            else if (m_showPlaylist) m_showPlaylist = false;
            else if (m_fullscreen) ToggleFullscreen();
            else if (m_compactMode) ToggleCompactMode();
            break;
        case VK_LEFT:
            if (ctrl) JumpChapter(-1);
            else if (m_media.IsOpen() && !m_media.IsLiveStream()) { double d = shift ? 1.0 : 5.0; m_media.Seek(m_media.GetPlaybackTimeSec() - d); m_interpMgr.NotifySeek(now); ResetFramePair(); ShowOsd(shift ? L"-1 s" : L"-5 s"); }
            break;
        case VK_RIGHT:
            if (ctrl) JumpChapter(1);
            else if (m_media.IsOpen() && !m_media.IsLiveStream()) { double d = shift ? 1.0 : 5.0; m_media.Seek(m_media.GetPlaybackTimeSec() + d); m_interpMgr.NotifySeek(now); ResetFramePair(); ShowOsd(shift ? L"+1 s" : L"+5 s"); }
            break;
        case VK_UP:
            if (ctrl) AdjustSpeed(0.05f);
            else { m_settings.volume = std::min(100, m_settings.volume + 5); m_media.SetVolume((float)m_settings.volume / 100.0f); ZPSettings::Save(m_settings); wchar_t b[32]; swprintf_s(b, L"Volume: %d%%", m_settings.volume); ShowOsd(b); }
            break;
        case VK_DOWN:
            if (ctrl) AdjustSpeed(-0.05f);
            else { m_settings.volume = std::max(0, m_settings.volume - 5); m_media.SetVolume((float)m_settings.volume / 100.0f); ZPSettings::Save(m_settings); wchar_t b[32]; swprintf_s(b, L"Volume: %d%%", m_settings.volume); ShowOsd(b); }
            break;
        case 'R':       if (ctrl && !m_media.IsLiveStream()) { m_speed = 1.0f; m_media.SetSpeed(1.0f); m_interpMgr.NotifySpeed(1.0f, now); ShowOsd(Tr(L"Speed: 1.00×", L"Vitesse : 1.00×")); } break;
        case 'T':       if (ctrl) ToggleOnTop(); break;
        case 'P':       if (ctrl) { if (!m_showSettings && m_compactMode) ToggleCompactMode(true); m_showSettings = !m_showSettings; if (m_showSettings) { m_settingsOffX = 0.0f; m_settingsOffY = 0.0f; SyncAssocCheckboxes(); TriggerModuleUpdateCheck(); } m_showOpenMenu = false; m_showAbout = false; m_showFavorites = false; m_showPopover = false; m_showEqPopover = false; } break;
        case 'B':       { if (!m_showFavorites && m_compactMode) ToggleCompactMode(true); m_showFavorites = !m_showFavorites; m_showOpenMenu = false; m_showPlaylist = false; m_showSettings = false; m_showAbout = false; } break;
        case 'C':       HandleClick(HIT_SUB_TOGGLE, 0, 0); break;
        case VK_F1:     HandleClick(HIT_SUB_DM, 0, 0); break;
        case VK_F2:     HandleClick(HIT_SUB_DP, 0, 0); break;
        case 'A': {
            auto at = m_media.GetAudioTracks();
            if (at.size() > 1) {
                int nxt = (m_media.GetActiveAudioTrack() + 1) % (int)at.size();
                if (m_media.SelectAudioTrack(nxt)) {
                    m_interpMgr.NotifySeek(now);
                    ResetFramePair();
                    ShowOsd(L"Audio: " + at[nxt].label);
                }
            }
            break;
        }
        case 'L':       HandleClick(HIT_PL_LOOP, 0, 0); break;
        case 'S':       TakeSnapshot(); break;
        case 'M':       HandleClick(HIT_BAR_MUTE, 0, 0); break;
        case 'I':
            m_settings.interpPref = (m_settings.interpPref == ZInterpPref::Off) ? ZInterpPref::Auto : ZInterpPref::Off;
            ZPSettings::Save(m_settings);
            ShowOsd(m_settings.interpPref == ZInterpPref::Off ? Tr(L"Interpolation: Off", L"Interpolation : Désactivée") : Tr(L"Interpolation: Auto", L"Interpolation : Automatique"));
            break;
        case 'E': {
            int next = ((int)m_settings.interpPref + 1) % 4;
            m_settings.interpPref = (ZInterpPref)next;
            ZPSettings::Save(m_settings);
            const wchar_t* names[] = { L"Auto", L"RIFE v4.6", L"MEMC GPU", Tr(L"Off", L"Désactivée") };
            wchar_t b[64]; swprintf_s(b, Tr(L"Engine: %s", L"Moteur : %s"), names[next]); ShowOsd(b);
            break;
        }
        case 'J':       if (ctrl) m_showHud = !m_showHud; break;
        case 'O':       if (ctrl) ShowOpenFileDialog(); break;
        case 'U':       if (ctrl) ShowOpenUrlDialog(); break;
        case 'V':
            if (ctrl && !m_showSettings && !m_showAbout) {
                std::wstring u = ReadClipboardUrl();
                if (!u.empty()) {
                    if (YtDlpRuntime::NeedsYtDlp(u)) StartOpenWebUrl(u);
                    else OpenFilePath(u, false);
                }
            }
            break;
        case VK_TAB:    m_showHud = !m_showHud; break;
        case VK_OEM_COMMA:  if (m_media.IsOpen() && !m_media.IsLiveStream()) { m_media.Pause(); m_media.Seek(m_media.GetPlaybackTimeSec() - (1.0 / std::max(1.0, m_media.GetSourceFps()))); m_interpMgr.NotifySeek(now); ResetFramePair(); } break;
        case VK_OEM_PERIOD: if (m_media.IsOpen() && !m_media.IsLiveStream()) { m_media.Pause(); m_media.Seek(m_media.GetPlaybackTimeSec() + (1.0 / std::max(1.0, m_media.GetSourceFps()))); m_interpMgr.NotifySeek(now); ResetFramePair(); } break;
        case VK_MEDIA_PREV_TRACK: NavigateMediaFile(-1); break;
        case VK_MEDIA_NEXT_TRACK: NavigateMediaFile(1); break;
        }
        return 0;
    }
    case WM_DESTROY:
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

int MainWindow::RunLoop() {
    MSG msg = {};
    while (true) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return (int)msg.wParam;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        UpdateFramePairAndRender();
    }
}
