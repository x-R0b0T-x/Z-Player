#include "CodecRuntime.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
    constexpr wchar_t kFfmpegDownloadUrl[] =
        L"https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-n8.1-latest-win64-lgpl-shared-8.1.zip";

    const wchar_t* kDllNames[] = {
        L"avutil-60.dll",
        L"swresample-6.dll",
        L"swscale-9.dll",
        L"avcodec-62.dll",
        L"avformat-62.dll"
    };

    std::wstring ResolveFfmpegDir() {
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
        std::wstring d1 = base + L"\\Z-Player";
        CreateDirectoryW(d1.c_str(), nullptr);
        std::wstring d2 = d1 + L"\\ffmpeg";
        return d2;
    }

    std::wstring ResolvePendingDir() {
        return ResolveFfmpegDir() + L"_pending";
    }

    std::wstring StampPath(const std::wstring& dir) {
        return dir + L"\\release_stamp.txt";
    }

    std::string ReadTextFileUtf8(const std::wstring& path) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return "";
        char buf[512] = {};
        DWORD got = 0;
        ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
        CloseHandle(h);
        std::string s(buf, got);
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        return s;
    }

    void WriteTextFileUtf8(const std::wstring& path, const std::string& text) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        DWORD wr = 0;
        WriteFile(h, text.data(), (DWORD)text.size(), &wr, nullptr);
        CloseHandle(h);
    }

    bool FileStartsWithMZ(const std::wstring& path) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        unsigned char magic[2] = {};
        DWORD got = 0;
        BOOL ok = ReadFile(h, magic, 2, &got, nullptr);
        CloseHandle(h);
        return ok && got == 2 && magic[0] == 'M' && magic[1] == 'Z';
    }

    bool ParseHttpDateToFileTime(const std::string& val, FILETIME& outFt) {
        size_t comma = val.find(',');
        std::string body = (comma != std::string::npos) ? val.substr(comma + 1) : val;
        while (!body.empty() && body[0] == ' ') body.erase(body.begin());
        unsigned day = 0, year = 0, hh = 0, mm = 0, ss = 0;
        char mon[8] = {};
        if (sscanf_s(body.c_str(), "%u %3s %u %u:%u:%u", &day, mon, (unsigned)sizeof(mon), &year, &hh, &mm, &ss) != 6) return false;
        static const char* kMonths[12] = { "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };
        int mIdx = 0;
        for (int i = 0; i < 12; ++i) {
            if (_stricmp(mon, kMonths[i]) == 0) { mIdx = i + 1; break; }
        }
        if (mIdx == 0) return false;
        SYSTEMTIME st = {};
        st.wYear = (WORD)year;
        st.wMonth = (WORD)mIdx;
        st.wDay = (WORD)day;
        st.wHour = (WORD)hh;
        st.wMinute = (WORD)mm;
        st.wSecond = (WORD)ss;
        return SystemTimeToFileTime(&st, &outFt) != FALSE;
    }

    std::string TrimStr(std::string s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.erase(s.begin());
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
        return s;
    }

    bool FileExistsNonEmpty(const std::wstring& path) {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
        uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        return sz > 0;
    }

    bool ParseCurlPercent(const std::string& chunk, int& outPct) {
        int best = -1;
        size_t pos = 0;
        while ((pos = chunk.find('%', pos)) != std::string::npos) {
            size_t start = pos;
            while (start > 0 && (isdigit((unsigned char)chunk[start - 1]) || chunk[start - 1] == '.')) --start;
            if (start < pos) {
                double v = std::atof(chunk.substr(start, pos - start).c_str());
                if (v >= 0.0 && v <= 100.0) {
                    int p = (int)std::lround(v);
                    if (p > best) best = p;
                }
            }
            ++pos;
        }
        if (best >= 0) {
            outPct = best;
            return true;
        }
        return false;
    }

    bool RunHiddenTool(const std::wstring& cmdLine, DWORD timeoutMs,
                       std::function<void(const std::string& chunk)> onOutput = nullptr) {
        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE hRead = nullptr, hWrite = nullptr;
        if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = hWrite;
        si.hStdError = hWrite;
        si.hStdInput = nullptr;

        std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
        buf.push_back(L'\0');

        PROCESS_INFORMATION pi = {};
        BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(hWrite);
        if (!ok) {
            CloseHandle(hRead);
            return false;
        }

        const ULONGLONG t0 = GetTickCount64();
        char chunk[2048];
        bool timedOut = false;

        while (true) {
            DWORD avail = 0;
            if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
                DWORD got = 0;
                if (ReadFile(hRead, chunk, toRead, &got, nullptr) && got > 0) {
                    if (onOutput) onOutput(std::string(chunk, got));
                }
            } else {
                DWORD w = WaitForSingleObject(pi.hProcess, 40);
                if (w == WAIT_OBJECT_0) {
                    DWORD got = 0;
                    while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                        DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
                        if (!ReadFile(hRead, chunk, toRead, &got, nullptr) || got == 0) break;
                        if (onOutput) onOutput(std::string(chunk, got));
                    }
                    break;
                }
                if (GetTickCount64() - t0 > timeoutMs) {
                    timedOut = true;
                    TerminateProcess(pi.hProcess, 1);
                    break;
                }
            }
        }

        DWORD exitCode = 1;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(hRead);
        return !timedOut && exitCode == 0;
    }

    std::wstring FindFileRecursive(const std::wstring& dir, const wchar_t* targetName) {
        std::wstring pattern = dir + L"\\*";
        WIN32_FIND_DATAW fd = {};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return L"";
        std::wstring found;
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                found = FindFileRecursive(full, targetName);
                if (!found.empty()) break;
            } else if (_wcsicmp(fd.cFileName, targetName) == 0) {
                found = full;
                break;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return found;
    }

    void DeleteDirRecursive(const std::wstring& dir) {
        std::wstring pattern = dir + L"\\*";
        WIN32_FIND_DATAW fd = {};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                std::wstring full = dir + L"\\" + fd.cFileName;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) DeleteDirRecursive(full);
                else {
                    SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(full.c_str());
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW(dir.c_str());
    }

    template <typename T>
    bool Bind(HMODULE mod, const char* name, T& outFn) {
        FARPROC fp = GetProcAddress(mod, name);
        if (!fp) return false;
        outFn = reinterpret_cast<T>(fp);
        return true;
    }

    bool ProbeRemoteFfmpegHeaders(std::string& outStamp, FILETIME& outLastMod, bool& outHasLastMod) {
        outStamp.clear();
        outLastMod = {};
        outHasLastMod = false;
        std::wstring cmd = std::wstring(L"curl.exe -4 -sI -L --connect-timeout 8 --max-time 20 \"") + kFfmpegDownloadUrl + L"\"";
        std::string raw;
        if (!RunHiddenTool(cmd, 25000, [&](const std::string& ch) { raw.append(ch); })) return false;
        if (raw.empty()) return false;

        std::string curEtag, curLastMod, curLen;
        std::string finalEtag, finalLastMod, finalLen;
        bool curOk200 = false;
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find('\n', pos);
            std::string line = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
            pos = (nl == std::string::npos) ? raw.size() : nl + 1;
            line = TrimStr(line);
            if (line.empty()) {
                if (curOk200) {
                    finalEtag = curEtag;
                    finalLastMod = curLastMod;
                    finalLen = curLen;
                }
                curEtag.clear(); curLastMod.clear(); curLen.clear(); curOk200 = false;
                continue;
            }
            if (_strnicmp(line.c_str(), "HTTP/", 5) == 0) {
                curEtag.clear(); curLastMod.clear(); curLen.clear();
                curOk200 = (line.find(" 200") != std::string::npos);
            } else if (_strnicmp(line.c_str(), "ETag:", 5) == 0) {
                curEtag = TrimStr(line.substr(5));
            } else if (_strnicmp(line.c_str(), "Last-Modified:", 14) == 0) {
                curLastMod = TrimStr(line.substr(14));
            } else if (_strnicmp(line.c_str(), "Content-Length:", 15) == 0) {
                curLen = TrimStr(line.substr(15));
            }
        }
        if (curOk200) {
            finalEtag = curEtag;
            finalLastMod = curLastMod;
            finalLen = curLen;
        }
        if (!finalLastMod.empty() && ParseHttpDateToFileTime(finalLastMod, outLastMod)) {
            outHasLastMod = true;
        }
        if (!finalEtag.empty()) {
            outStamp = finalEtag;
            return true;
        }
        if (!finalLastMod.empty() || !finalLen.empty()) {
            outStamp = finalLastMod + "|" + finalLen;
            return true;
        }
        return false;
    }
}

CodecRuntime& CodecRuntime::Instance() {
    static CodecRuntime s_inst;
    return s_inst;
}

bool CodecRuntime::IsInstalled() const {
    std::wstring dir = ResolveFfmpegDir();
    for (const auto* dll : kDllNames) {
        if (!FileExistsNonEmpty(dir + L"\\" + dll)) return false;
    }
    return true;
}

void CodecRuntime::UnloadDllsLocked() {
    if (m_hFormat) { FreeLibrary(m_hFormat); m_hFormat = nullptr; }
    if (m_hCodec)  { FreeLibrary(m_hCodec);  m_hCodec = nullptr; }
    if (m_hSws)    { FreeLibrary(m_hSws);    m_hSws = nullptr; }
    if (m_hSwr)    { FreeLibrary(m_hSwr);    m_hSwr = nullptr; }
    if (m_hUtil)   { FreeLibrary(m_hUtil);   m_hUtil = nullptr; }

    avformat_network_init = nullptr;
    avformat_alloc_context = nullptr;
    avformat_open_input = nullptr;
    avformat_close_input = nullptr;
    avformat_find_stream_info = nullptr;
    av_find_best_stream = nullptr;
    av_read_frame = nullptr;
    av_seek_frame = nullptr;
    avformat_alloc_output_context2 = nullptr;
    avformat_new_stream = nullptr;
    avformat_free_context = nullptr;
    avio_open = nullptr;
    avio_closep = nullptr;
    avformat_write_header = nullptr;
    av_interleaved_write_frame = nullptr;
    av_write_trailer = nullptr;
    avcodec_find_decoder = nullptr;
    avcodec_alloc_context3 = nullptr;
    avcodec_free_context = nullptr;
    avcodec_parameters_to_context = nullptr;
    avcodec_parameters_copy = nullptr;
    avcodec_open2 = nullptr;
    avcodec_send_packet = nullptr;
    avcodec_receive_frame = nullptr;
    avcodec_flush_buffers = nullptr;
    avcodec_decode_subtitle2 = nullptr;
    avsubtitle_free = nullptr;
    av_packet_alloc = nullptr;
    av_packet_free = nullptr;
    av_packet_unref = nullptr;
    av_packet_rescale_ts = nullptr;
    avcodec_get_name = nullptr;
    av_frame_alloc = nullptr;
    av_frame_free = nullptr;
    av_frame_unref = nullptr;
    av_dict_set = nullptr;
    av_dict_get = nullptr;
    av_dict_free = nullptr;
    av_buffer_unref = nullptr;
    av_channel_layout_default = nullptr;
    av_channel_layout_copy = nullptr;
    av_channel_layout_uninit = nullptr;
    av_log_set_level = nullptr;
    av_version_info = nullptr;
    avutil_version = nullptr;
    avcodec_version = nullptr;
    avformat_version = nullptr;
    swscale_version = nullptr;
    swresample_version = nullptr;
    sws_getCachedContext = nullptr;
    sws_scale = nullptr;
    sws_freeContext = nullptr;
    swr_alloc_set_opts2 = nullptr;
    swr_init = nullptr;
    swr_convert = nullptr;
    swr_free = nullptr;

    m_loaded = false;
    m_attempted = false;
}

bool CodecRuntime::HasPendingUpdate() const {
    std::wstring pdir = ResolvePendingDir();
    for (const auto* dll : kDllNames) {
        if (!FileExistsNonEmpty(pdir + L"\\" + dll)) return false;
    }
    return true;
}

void CodecRuntime::ApplyPendingUpdateLocked() {
    std::wstring pdir = ResolvePendingDir();
    for (const auto* dll : kDllNames) {
        std::wstring sp = pdir + L"\\" + dll;
        if (!FileExistsNonEmpty(sp) || !FileStartsWithMZ(sp)) return;
    }
    std::wstring dstDir = ResolveFfmpegDir();
    CreateDirectoryW(dstDir.c_str(), nullptr);
    bool allOk = true;
    for (const auto* dll : kDllNames) {
        std::wstring sp = pdir + L"\\" + dll;
        std::wstring dp = dstDir + L"\\" + dll;
        if (!MoveFileExW(sp.c_str(), dp.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            allOk = false;
            break;
        }
    }
    if (allOk) {
        std::wstring ps = StampPath(pdir);
        std::wstring ds = StampPath(dstDir);
        if (FileExistsNonEmpty(ps)) {
            MoveFileExW(ps.c_str(), ds.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        DeleteDirRecursive(pdir);
    }
}

bool CodecRuntime::EnsureLoaded() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_loaded) return true;
    if (m_attempted) return false;
    m_attempted = true;

    ApplyPendingUpdateLocked();

    m_codecDir = ResolveFfmpegDir();
    for (const auto* dll : kDllNames) {
        if (!FileExistsNonEmpty(m_codecDir + L"\\" + dll)) {
            return false;
        }
    }
    if (!LoadDlls()) {
        UnloadDllsLocked();
        m_attempted = true;
        return false;
    }

    if (av_log_set_level) av_log_set_level(AV_LOG_QUIET);
    if (avformat_network_init) avformat_network_init();
    m_loaded = true;
    return true;
}

bool CodecRuntime::CheckUpdateAvailable(std::wstring* outRemoteStamp) {
    if (outRemoteStamp) outRemoteStamp->clear();
    if (!IsInstalled()) {
        m_updateAvailable.store(false);
        return false;
    }
    if (HasPendingUpdate()) {
        m_updateAvailable.store(true);
        return true;
    }
    std::string remoteStamp;
    FILETIME remoteMod = {};
    bool hasRemoteMod = false;
    if (!ProbeRemoteFfmpegHeaders(remoteStamp, remoteMod, hasRemoteMod) || remoteStamp.empty()) {
        return m_updateAvailable.load();
    }
    if (outRemoteStamp) *outRemoteStamp = std::wstring(remoteStamp.begin(), remoteStamp.end());

    std::wstring dstDir = ResolveFfmpegDir();
    std::string localStamp = ReadTextFileUtf8(StampPath(dstDir));
    if (!localStamp.empty()) {
        bool upd = (localStamp != remoteStamp);
        m_updateAvailable.store(upd);
        return upd;
    }
    if (hasRemoteMod) {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        std::wstring probeDll = dstDir + L"\\avcodec-62.dll";
        if (GetFileAttributesExW(probeDll.c_str(), GetFileExInfoStandard, &fad)) {
            ULARGE_INTEGER loc = {}, rem = {};
            loc.LowPart = fad.ftLastWriteTime.dwLowDateTime;
            loc.HighPart = fad.ftLastWriteTime.dwHighDateTime;
            rem.LowPart = remoteMod.dwLowDateTime;
            rem.HighPart = remoteMod.dwHighDateTime;
            constexpr ULONGLONG kSlack = 60ULL * 10000000ULL;
            if (loc.QuadPart + kSlack >= rem.QuadPart) {
                WriteTextFileUtf8(StampPath(dstDir), remoteStamp);
                m_updateAvailable.store(false);
                return false;
            }
            m_updateAvailable.store(true);
            return true;
        }
    }
    m_updateAvailable.store(false);
    return false;
}

bool CodecRuntime::DownloadAndInstall(std::function<void(int pct)> onProgress, std::wstring& outError, UpdateStatus* outStatus) {
    outError.clear();
    if (outStatus) *outStatus = UpdateStatus::Failed;

    std::string remoteStamp;
    FILETIME remoteMod = {};
    bool hasRemoteMod = false;
    bool probedRemote = ProbeRemoteFfmpegHeaders(remoteStamp, remoteMod, hasRemoteMod) && !remoteStamp.empty();

    std::wstring dstDir = ResolveFfmpegDir();
    std::wstring pdir = ResolvePendingDir();
    if (IsInstalled() && probedRemote) {
        std::string localStamp = ReadTextFileUtf8(StampPath(dstDir));
        std::string pendingStamp = ReadTextFileUtf8(StampPath(pdir));
        bool upToDate = (!localStamp.empty() && localStamp == remoteStamp);
        if (!upToDate && localStamp.empty() && hasRemoteMod) {
            WIN32_FILE_ATTRIBUTE_DATA fad = {};
            std::wstring probeDll = dstDir + L"\\avcodec-62.dll";
            if (GetFileAttributesExW(probeDll.c_str(), GetFileExInfoStandard, &fad)) {
                ULARGE_INTEGER loc = {}, rem = {};
                loc.LowPart = fad.ftLastWriteTime.dwLowDateTime;
                loc.HighPart = fad.ftLastWriteTime.dwHighDateTime;
                rem.LowPart = remoteMod.dwLowDateTime;
                rem.HighPart = remoteMod.dwHighDateTime;
                constexpr ULONGLONG kSlack = 60ULL * 10000000ULL;
                if (loc.QuadPart + kSlack >= rem.QuadPart) {
                    WriteTextFileUtf8(StampPath(dstDir), remoteStamp);
                    upToDate = true;
                }
            }
        }
        if (upToDate) {
            m_updateAvailable.store(false);
            if (outStatus) *outStatus = UpdateStatus::UpToDate;
            if (onProgress) onProgress(100);
            return true;
        }
        if (!pendingStamp.empty() && pendingStamp == remoteStamp && HasPendingUpdate()) {
            m_updateAvailable.store(false);
            if (outStatus) *outStatus = UpdateStatus::StagedForRestart;
            if (onProgress) onProgress(100);
            return true;
        }
    }

    WCHAR tempBase[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempBase);
    std::wstring zipPath = std::wstring(tempBase) + L"zp_ff81_dl.zip";
    std::wstring extDir = std::wstring(tempBase) + L"zp_ff81_ext";
    DeleteFileW(zipPath.c_str());
    DeleteDirRecursive(extDir);
    CreateDirectoryW(extDir.c_str(), nullptr);

    if (onProgress) onProgress(1);
    std::wstring curlCmd = L"curl.exe -4 -L --fail --progress-bar -o \"" + zipPath + L"\" \"" + kFfmpegDownloadUrl + L"\"";
    int lastPct = 1;
    bool dlOk = RunHiddenTool(curlCmd, 300000, [&](const std::string& ch) {
        int p = 0;
        if (onProgress && ParseCurlPercent(ch, p)) {
            int mapped = std::clamp(p * 80 / 100, 1, 80);
            if (mapped != lastPct) {
                lastPct = mapped;
                onProgress(mapped);
            }
        }
    });
    if (!dlOk || !FileExistsNonEmpty(zipPath)) {
        DeleteFileW(zipPath.c_str());
        DeleteDirRecursive(extDir);
        outError = L"Echec du telechargement de FFmpeg x64.";
        return false;
    }

    if (onProgress) onProgress(82);
    std::wstring tarCmd = L"tar.exe -xf \"" + zipPath + L"\" -C \"" + extDir + L"\"";
    bool extOk = RunHiddenTool(tarCmd, 120000);
    if (!extOk) {
        DeleteFileW(zipPath.c_str());
        DeleteDirRecursive(extDir);
        outError = L"Echec de l'extraction de FFmpeg x64.";
        return false;
    }

    if (onProgress) onProgress(92);
    CreateDirectoryW(dstDir.c_str(), nullptr);

    // If FFmpeg DLLs are already loaded in memory, never FreeLibrary mid-session: stage safely for restart!
    bool alreadyLoaded = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        alreadyLoaded = m_loaded;
    }

    if (alreadyLoaded) {
        DeleteDirRecursive(pdir);
        CreateDirectoryW(pdir.c_str(), nullptr);
        for (size_t i = 0; i < std::size(kDllNames); ++i) {
            std::wstring srcDll = FindFileRecursive(extDir, kDllNames[i]);
            if (srcDll.empty() || !FileStartsWithMZ(srcDll)) {
                DeleteDirRecursive(pdir);
                DeleteFileW(zipPath.c_str());
                DeleteDirRecursive(extDir);
                outError = std::wstring(L"Bibliotheque manquante : ") + kDllNames[i];
                return false;
            }
            std::wstring dp = pdir + L"\\" + kDllNames[i];
            std::wstring tp = dp + L".tmp";
            if (!CopyFileW(srcDll.c_str(), tp.c_str(), FALSE) ||
                !MoveFileExW(tp.c_str(), dp.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(tp.c_str());
                DeleteDirRecursive(pdir);
                DeleteFileW(zipPath.c_str());
                DeleteDirRecursive(extDir);
                outError = std::wstring(L"Impossible de preparer : ") + kDllNames[i];
                return false;
            }
            if (onProgress) onProgress(92 + (int)((i + 1) * 6 / std::size(kDllNames)));
        }
        DeleteFileW(zipPath.c_str());
        DeleteDirRecursive(extDir);
        if (probedRemote) WriteTextFileUtf8(StampPath(pdir), remoteStamp);
        m_updateAvailable.store(false);
        if (outStatus) *outStatus = UpdateStatus::StagedForRestart;
        if (onProgress) onProgress(100);
        return true;
    }

    for (size_t i = 0; i < std::size(kDllNames); ++i) {
        std::wstring srcDll = FindFileRecursive(extDir, kDllNames[i]);
        if (srcDll.empty()) {
            DeleteFileW(zipPath.c_str());
            DeleteDirRecursive(extDir);
            outError = std::wstring(L"Bibliotheque manquante : ") + kDllNames[i];
            return false;
        }
        std::wstring dstDll = dstDir + L"\\" + kDllNames[i];
        std::wstring tmpDll = dstDll + L".tmp";
        if (!CopyFileW(srcDll.c_str(), tmpDll.c_str(), FALSE) ||
            !MoveFileExW(tmpDll.c_str(), dstDll.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmpDll.c_str());
            DeleteFileW(zipPath.c_str());
            DeleteDirRecursive(extDir);
            outError = std::wstring(L"Impossible d'installer : ") + kDllNames[i];
            return false;
        }
        if (onProgress) onProgress(92 + (int)((i + 1) * 6 / std::size(kDllNames)));
    }

    DeleteFileW(zipPath.c_str());
    DeleteDirRecursive(extDir);

    if (probedRemote) {
        WriteTextFileUtf8(StampPath(dstDir), remoteStamp);
    }
    DeleteDirRecursive(pdir);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_attempted = false;
    }
    if (!EnsureLoaded()) {
        outError = L"FFmpeg telecharge mais impossible de charger les DLL.";
        return false;
    }
    m_updateAvailable.store(false);
    if (outStatus) *outStatus = UpdateStatus::UpdatedLive;
    if (onProgress) onProgress(100);
    return true;
}

CodecRuntime::UpdateStatus CodecRuntime::CheckAndUpdateInBackground(std::wstring& outStamp, bool forceCheck) {
    outStamp.clear();
    if (!IsInstalled()) return UpdateStatus::NotInstalled;
    bool expected = false;
    if (!m_bgBusy.compare_exchange_strong(expected, true)) return UpdateStatus::UpToDate;

    struct BusyGuard {
        std::atomic<bool>& flag;
        ~BusyGuard() { flag.store(false); }
    } guard{ m_bgBusy };

    std::string remoteStamp;
    FILETIME remoteMod = {};
    bool hasRemoteMod = false;
    if (!ProbeRemoteFfmpegHeaders(remoteStamp, remoteMod, hasRemoteMod) || remoteStamp.empty()) {
        return UpdateStatus::Failed;
    }
    outStamp = std::wstring(remoteStamp.begin(), remoteStamp.end());

    std::wstring dstDir = ResolveFfmpegDir();
    std::wstring pdir = ResolvePendingDir();
    std::string localStamp = ReadTextFileUtf8(StampPath(dstDir));
    std::string pendingStamp = ReadTextFileUtf8(StampPath(pdir));

    if (!forceCheck) {
        if (!localStamp.empty() && localStamp == remoteStamp) return UpdateStatus::UpToDate;
        if (!pendingStamp.empty() && pendingStamp == remoteStamp && HasPendingUpdate()) return UpdateStatus::UpToDate;
        if (localStamp.empty() && hasRemoteMod) {
            WIN32_FILE_ATTRIBUTE_DATA fad = {};
            std::wstring probeDll = dstDir + L"\\avcodec-62.dll";
            if (GetFileAttributesExW(probeDll.c_str(), GetFileExInfoStandard, &fad)) {
                ULARGE_INTEGER loc = {}, rem = {};
                loc.LowPart = fad.ftLastWriteTime.dwLowDateTime;
                loc.HighPart = fad.ftLastWriteTime.dwHighDateTime;
                rem.LowPart = remoteMod.dwLowDateTime;
                rem.HighPart = remoteMod.dwHighDateTime;
                constexpr ULONGLONG kSlack = 60ULL * 10000000ULL;
                if (loc.QuadPart + kSlack >= rem.QuadPart) {
                    WriteTextFileUtf8(StampPath(dstDir), remoteStamp);
                    return UpdateStatus::UpToDate;
                }
            }
        }
    }

    WCHAR tempBase[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempBase);
    std::wstring zipPath = std::wstring(tempBase) + L"zp_ff81_bg.zip";
    std::wstring extDir = std::wstring(tempBase) + L"zp_ff81_bg_ext";
    DeleteFileW(zipPath.c_str());
    DeleteDirRecursive(extDir);
    CreateDirectoryW(extDir.c_str(), nullptr);

    std::wstring curlCmd = std::wstring(L"curl.exe -4 -s -L --fail --connect-timeout 10 --max-time 300 -o \"") + zipPath + L"\" \"" + kFfmpegDownloadUrl + L"\"";
    if (!RunHiddenTool(curlCmd, 310000) || !FileExistsNonEmpty(zipPath)) {
        DeleteFileW(zipPath.c_str());
        DeleteDirRecursive(extDir);
        return UpdateStatus::Failed;
    }

    std::wstring tarCmd = L"tar.exe -xf \"" + zipPath + L"\" -C \"" + extDir + L"\"";
    if (!RunHiddenTool(tarCmd, 120000)) {
        DeleteFileW(zipPath.c_str());
        DeleteDirRecursive(extDir);
        return UpdateStatus::Failed;
    }

    DeleteDirRecursive(pdir);
    CreateDirectoryW(pdir.c_str(), nullptr);
    bool stagedOk = true;
    for (const auto* dll : kDllNames) {
        std::wstring srcDll = FindFileRecursive(extDir, dll);
        if (srcDll.empty() || !FileStartsWithMZ(srcDll)) { stagedOk = false; break; }
        std::wstring dp = pdir + L"\\" + dll;
        std::wstring tp = dp + L".tmp";
        if (!CopyFileW(srcDll.c_str(), tp.c_str(), FALSE) ||
            !MoveFileExW(tp.c_str(), dp.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tp.c_str());
            stagedOk = false;
            break;
        }
    }
    DeleteFileW(zipPath.c_str());
    DeleteDirRecursive(extDir);
    if (!stagedOk) {
        DeleteDirRecursive(pdir);
        return UpdateStatus::Failed;
    }
    WriteTextFileUtf8(StampPath(pdir), remoteStamp);
    m_updateAvailable.store(true);
    return UpdateStatus::StagedForRestart;
}

bool CodecRuntime::Uninstall(std::wstring& outError) {
    outError.clear();
    std::wstring dir = ResolveFfmpegDir();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        UnloadDllsLocked();
        m_attempted = true;
    }
    bool allRemoved = true;
    for (const auto* dll : kDllNames) {
        std::wstring p = dir + L"\\" + dll;
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(p.c_str())) allRemoved = false;
        }
    }
    std::wstring sp = StampPath(dir);
    if (GetFileAttributesW(sp.c_str()) != INVALID_FILE_ATTRIBUTES) {
        SetFileAttributesW(sp.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(sp.c_str());
    }
    DeleteDirRecursive(ResolvePendingDir());
    RemoveDirectoryW(dir.c_str());
    if (!allRemoved) {
        outError = L"Fermez le média en cours pour supprimer toutes les DLL FFmpeg.";
        return false;
    }
    return true;
}

bool CodecRuntime::LoadDlls() {
    auto loadOne = [&](const wchar_t* name) -> HMODULE {
        std::wstring full = m_codecDir + L"\\" + name;
        return LoadLibraryExW(full.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    };

    m_hUtil   = loadOne(L"avutil-60.dll");
    m_hSwr    = loadOne(L"swresample-6.dll");
    m_hSws    = loadOne(L"swscale-9.dll");
    m_hCodec  = loadOne(L"avcodec-62.dll");
    m_hFormat = loadOne(L"avformat-62.dll");
    if (!m_hUtil || !m_hSwr || !m_hSws || !m_hCodec || !m_hFormat) return false;

    bool ok = true;
    // avformat
    ok &= Bind(m_hFormat, "avformat_network_init", avformat_network_init);
    ok &= Bind(m_hFormat, "avformat_alloc_context", avformat_alloc_context);
    ok &= Bind(m_hFormat, "avformat_open_input", avformat_open_input);
    ok &= Bind(m_hFormat, "avformat_close_input", avformat_close_input);
    ok &= Bind(m_hFormat, "avformat_find_stream_info", avformat_find_stream_info);
    ok &= Bind(m_hFormat, "av_find_best_stream", av_find_best_stream);
    ok &= Bind(m_hFormat, "av_read_frame", av_read_frame);
    ok &= Bind(m_hFormat, "av_seek_frame", av_seek_frame);
    Bind(m_hFormat, "avformat_alloc_output_context2", avformat_alloc_output_context2);
    Bind(m_hFormat, "avformat_new_stream", avformat_new_stream);
    Bind(m_hFormat, "avformat_free_context", avformat_free_context);
    Bind(m_hFormat, "avio_open", avio_open);
    Bind(m_hFormat, "avio_closep", avio_closep);
    Bind(m_hFormat, "avformat_write_header", avformat_write_header);
    Bind(m_hFormat, "av_interleaved_write_frame", av_interleaved_write_frame);
    Bind(m_hFormat, "av_write_trailer", av_write_trailer);

    // avcodec
    ok &= Bind(m_hCodec, "avcodec_find_decoder", avcodec_find_decoder);
    ok &= Bind(m_hCodec, "avcodec_alloc_context3", avcodec_alloc_context3);
    ok &= Bind(m_hCodec, "avcodec_free_context", avcodec_free_context);
    ok &= Bind(m_hCodec, "avcodec_parameters_to_context", avcodec_parameters_to_context);
    Bind(m_hCodec, "avcodec_parameters_copy", avcodec_parameters_copy);
    ok &= Bind(m_hCodec, "avcodec_open2", avcodec_open2);
    ok &= Bind(m_hCodec, "avcodec_send_packet", avcodec_send_packet);
    ok &= Bind(m_hCodec, "avcodec_receive_frame", avcodec_receive_frame);
    ok &= Bind(m_hCodec, "avcodec_flush_buffers", avcodec_flush_buffers);
    ok &= Bind(m_hCodec, "avcodec_decode_subtitle2", avcodec_decode_subtitle2);
    ok &= Bind(m_hCodec, "avsubtitle_free", avsubtitle_free);
    ok &= Bind(m_hCodec, "av_packet_alloc", av_packet_alloc);
    ok &= Bind(m_hCodec, "av_packet_free", av_packet_free);
    ok &= Bind(m_hCodec, "av_packet_unref", av_packet_unref);
    Bind(m_hCodec, "av_packet_rescale_ts", av_packet_rescale_ts);
    ok &= Bind(m_hCodec, "avcodec_get_name", avcodec_get_name);

    // avutil
    ok &= Bind(m_hUtil, "av_frame_alloc", av_frame_alloc);
    ok &= Bind(m_hUtil, "av_frame_free", av_frame_free);
    ok &= Bind(m_hUtil, "av_frame_unref", av_frame_unref);
    ok &= Bind(m_hUtil, "av_dict_set", av_dict_set);
    ok &= Bind(m_hUtil, "av_dict_get", av_dict_get);
    ok &= Bind(m_hUtil, "av_dict_free", av_dict_free);
    ok &= Bind(m_hUtil, "av_buffer_unref", av_buffer_unref);
    ok &= Bind(m_hUtil, "av_channel_layout_default", av_channel_layout_default);
    ok &= Bind(m_hUtil, "av_channel_layout_copy", av_channel_layout_copy);
    ok &= Bind(m_hUtil, "av_channel_layout_uninit", av_channel_layout_uninit);
    ok &= Bind(m_hUtil, "av_log_set_level", av_log_set_level);
    Bind(m_hUtil, "av_version_info", av_version_info);
    Bind(m_hUtil, "avutil_version", avutil_version);
    Bind(m_hCodec, "avcodec_version", avcodec_version);
    Bind(m_hFormat, "avformat_version", avformat_version);
    Bind(m_hSws, "swscale_version", swscale_version);
    Bind(m_hSwr, "swresample_version", swresample_version);

    // swscale
    ok &= Bind(m_hSws, "sws_getCachedContext", sws_getCachedContext);
    ok &= Bind(m_hSws, "sws_scale", sws_scale);
    ok &= Bind(m_hSws, "sws_freeContext", sws_freeContext);

    // swresample
    ok &= Bind(m_hSwr, "swr_alloc_set_opts2", swr_alloc_set_opts2);
    ok &= Bind(m_hSwr, "swr_init", swr_init);
    ok &= Bind(m_hSwr, "swr_convert", swr_convert);
    ok &= Bind(m_hSwr, "swr_free", swr_free);

    return ok;
}

namespace {
    std::wstring FormatVerU32(unsigned v) {
        if (v == 0) return L"?";
        wchar_t b[32];
        swprintf_s(b, L"%u.%u.%u", (v >> 16) & 0xFFu, (v >> 8) & 0xFFu, v & 0xFFu);
        return b;
    }
}

std::wstring CodecRuntime::GetFfmpegVersion() const {
    if (!av_version_info) return L"";
    const char* s = av_version_info();
    if (!s || !s[0]) return L"8.1";
    std::string a(s);
    size_t dash = a.find('-');
    if (dash != std::string::npos) a = a.substr(0, dash);
    if (!a.empty() && a[0] == 'n') a = a.substr(1);
    return std::wstring(a.begin(), a.end());
}

std::wstring CodecRuntime::GetAvCodecVersion() const    { return FormatVerU32(avcodec_version ? avcodec_version() : 0); }
std::wstring CodecRuntime::GetAvFormatVersion() const   { return FormatVerU32(avformat_version ? avformat_version() : 0); }
std::wstring CodecRuntime::GetAvUtilVersion() const     { return FormatVerU32(avutil_version ? avutil_version() : 0); }
std::wstring CodecRuntime::GetSwScaleVersion() const    { return FormatVerU32(swscale_version ? swscale_version() : 0); }
std::wstring CodecRuntime::GetSwResampleVersion() const { return FormatVerU32(swresample_version ? swresample_version() : 0); }

std::wstring CodecRuntime::GetVersionSummary() const {
    if (!m_loaded) return L"Windows Media Foundation";
    return L"FFmpeg " + GetFfmpegVersion() + L" x64 (LGPL-2.1) - libavcodec " + GetAvCodecVersion()
        + L", libavformat " + GetAvFormatVersion() + L", libavutil " + GetAvUtilVersion()
        + L", libswscale " + GetSwScaleVersion() + L", libswresample " + GetSwResampleVersion();
}
