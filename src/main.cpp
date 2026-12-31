#include <windows.h>
#include <shellapi.h>
#include <mfapi.h>
#include <mmsystem.h>
#include <cstdlib>
#include "MainWindow.h"

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    MFStartup(MF_VERSION);
    timeBeginPeriod(1);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    DiagOptions diag;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (wcscmp(argv[i], L"--diag-test") == 0 && i + 3 < argc) {
                diag.enabled = true;
                diag.durationSec = _wtof(argv[++i]);
                diag.screenshotPath = argv[++i];
                diag.reportPath = argv[++i];
            } else if (wcscmp(argv[i], L"--engine") == 0 && i + 1 < argc) {
                std::wstring e = argv[++i];
                diag.forceEngine = true;
                if (_wcsicmp(e.c_str(), L"rife") == 0) diag.forcedPref = ZInterpPref::Rife;
                else if (_wcsicmp(e.c_str(), L"memc") == 0) diag.forcedPref = ZInterpPref::Memc;
                else if (_wcsicmp(e.c_str(), L"off") == 0) diag.forcedPref = ZInterpPref::Off;
                else diag.forcedPref = ZInterpPref::Auto;
            } else if (wcscmp(argv[i], L"--diag-ui") == 0 && i + 1 < argc) {
                diag.diagUi = argv[++i];
            } else if (wcscmp(argv[i], L"--diag-lang") == 0 && i + 1 < argc) {
                diag.diagLang = argv[++i];
            } else if (wcscmp(argv[i], L"--test-controls") == 0) {
                diag.testControls = true;
            } else if (wcscmp(argv[i], L"--test-assoc") == 0) {
                diag.testAssoc = true;
            } else if (wcscmp(argv[i], L"--test-seek") == 0) {
                diag.testSeek = true;
            } else if (wcscmp(argv[i], L"--test-seek-sync") == 0) {
                diag.testSeekSync = true;
            } else if (wcscmp(argv[i], L"--test-folder-nav") == 0) {
                diag.testFolderNav = true;
            } else if (wcscmp(argv[i], L"--test-behavior") == 0) {
                diag.testBehavior = true;
            } else if (wcscmp(argv[i], L"--test-arrow-seek") == 0) {
                diag.testArrowSeek = true;
            } else if (wcscmp(argv[i], L"--test-mkv-tracks") == 0) {
                diag.testMkvTracks = true;
            } else if (wcscmp(argv[i], L"--test-compact-startup") == 0) {
                diag.testCompactStartup = true;
            } else if (wcscmp(argv[i], L"--test-ytdlp") == 0) {
                diag.testYtDlp = true;
            } else if (wcscmp(argv[i], L"--test-mod-download") == 0) {
                diag.testModDownload = true;
            } else if (wcscmp(argv[i], L"--test-auto-update") == 0) {
                diag.testAutoUpdate = true;
            } else if (argv[i][0] != L'-' && diag.openFile.empty()) {
                diag.openFile = argv[i];
            }
        }
        LocalFree(argv);
    }

    int rc = 0;
    {
        MainWindow win;
        if (win.Create(hInst, diag)) {
            rc = win.RunLoop();
        } else {
            rc = 1;
        }
    }

    timeEndPeriod(1);
    MFShutdown();
    CoUninitialize();
    return rc;
}
