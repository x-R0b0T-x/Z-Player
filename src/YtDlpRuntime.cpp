#include "YtDlpRuntime.h"
#include "CodecRuntime.h"
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

namespace {
    constexpr wchar_t kYtDlpDownloadUrl[] =
        L"https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe";
    constexpr wchar_t kYtDlpLatestPageUrl[] =
        L"https://github.com/yt-dlp/yt-dlp/releases/latest";

    bool FileStartsWithMZ(const std::wstring& path) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        unsigned char magic[2] = {};
        DWORD got = 0;
        BOOL ok = ReadFile(h, magic, 2, &got, nullptr);
        CloseHandle(h);
        return ok && got == 2 && magic[0] == 'M' && magic[1] == 'Z';
    }

    bool ProbeRemoteYtDlpLatestTag(std::wstring& outTag) {
        outTag.clear();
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

        std::wstring cmdLine = std::wstring(L"curl.exe -4 -sI --connect-timeout 8 --max-time 15 \"") + kYtDlpLatestPageUrl + L"\"";
        std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
        cmdBuf.push_back(L'\0');

        PROCESS_INFORMATION pi = {};
        BOOL created = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(hWrite);
        if (!created) { CloseHandle(hRead); return false; }

        const ULONGLONG t0 = GetTickCount64();
        std::string raw;
        char chunk[2048];
        bool timedOut = false;
        while (true) {
            DWORD avail = 0;
            if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD got = 0;
                if (ReadFile(hRead, chunk, std::min<DWORD>(avail, (DWORD)sizeof(chunk)), &got, nullptr) && got > 0) {
                    raw.append(chunk, got);
                }
            } else {
                DWORD w = WaitForSingleObject(pi.hProcess, 40);
                if (w == WAIT_OBJECT_0) {
                    DWORD got = 0;
                    while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                        if (!ReadFile(hRead, chunk, std::min<DWORD>(avail, (DWORD)sizeof(chunk)), &got, nullptr) || got == 0) break;
                        raw.append(chunk, got);
                    }
                    break;
                }
                if (GetTickCount64() - t0 > 20000) { timedOut = true; TerminateProcess(pi.hProcess, 1); break; }
            }
        }
        DWORD ec = 1;
        GetExitCodeProcess(pi.hProcess, &ec);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(hRead);
        if (timedOut || ec != 0 || raw.empty()) return false;

        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find('\n', pos);
            std::string line = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);
            pos = (nl == std::string::npos) ? raw.size() : nl + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
            if (_strnicmp(line.c_str(), "Location:", 9) == 0) {
                size_t tagPos = line.find("/tag/");
                if (tagPos != std::string::npos) {
                    std::string tag = line.substr(tagPos + 5);
                    size_t stop = tag.find_first_of(" \t\r\n/?#");
                    if (stop != std::string::npos) tag = tag.substr(0, stop);
                    if (!tag.empty()) {
                        outTag = std::wstring(tag.begin(), tag.end());
                        return true;
                    }
                }
            }
        }
        return false;
    }

    bool FileExistsMinSize(const std::wstring& path, uint64_t minBytes) {
        WIN32_FILE_ATTRIBUTE_DATA fad = {};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
        if (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
        uint64_t sz = ((uint64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
        return sz >= minBytes;
    }

    std::string WideToUtf8(const std::wstring& w) {
        if (w.empty()) return "";
        int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return "";
        std::string out(n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
        return out;
    }

    std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
        if (n > 0) {
            std::wstring out(n, L'\0');
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
            return out;
        }
        return std::wstring(s.begin(), s.end());
    }

    std::wstring ToLowerW(std::wstring s) {
        for (auto& c : s) c = (wchar_t)towlower(c);
        return s;
    }

    std::wstring FindFirstMatchingFile(const std::wstring& pattern) {
        WIN32_FIND_DATAW fd = {};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return L"";
        std::wstring found;
        size_t slash = pattern.find_last_of(L"\\/");
        std::wstring dir = (slash != std::wstring::npos) ? pattern.substr(0, slash + 1) : L"";
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                found = dir + fd.cFileName;
                break;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
        return found;
    }

    bool ParseDownloadPercent(const std::string& line, int& outPct) {
        size_t tag = line.find("[download]");
        if (tag == std::string::npos) return false;
        size_t pctPos = line.find('%', tag);
        if (pctPos == std::string::npos || pctPos <= tag + 10) return false;
        size_t start = pctPos;
        while (start > tag && (isdigit((unsigned char)line[start - 1]) || line[start - 1] == '.')) --start;
        if (start >= pctPos) return false;
        double v = std::atof(line.substr(start, pctPos - start).c_str());
        if (v < 0.0 || v > 100.0) return false;
        outPct = (int)std::lround(v);
        return true;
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

    std::wstring QuoteArg(const std::wstring& s) {
        return L"\"" + s + L"\"";
    }
}

YtDlpRuntime& YtDlpRuntime::Instance() {
    static YtDlpRuntime s_inst;
    return s_inst;
}

void YtDlpRuntime::RefreshPathsLocked() const {
    if (m_pathsInit) return;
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
    m_baseDir = base + L"\\Z-Player";
    CreateDirectoryW(m_baseDir.c_str(), nullptr);
    m_exePath = m_baseDir + L"\\yt-dlp.exe";
    m_pathsInit = true;
}

bool YtDlpRuntime::IsInstalled() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    RefreshPathsLocked();
    return FileExistsMinSize(m_exePath, 1024 * 1024);
}

std::wstring YtDlpRuntime::GetVersion() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    RefreshPathsLocked();
    if (!FileExistsMinSize(m_exePath, 1024 * 1024)) return L"";
    return m_version;
}

void YtDlpRuntime::ApplyPendingSwapLocked() {
    std::wstring pendingExe = m_exePath + L".new";
    if (FileExistsMinSize(pendingExe, 1024 * 1024) && FileStartsWithMZ(pendingExe)) {
        if (MoveFileExW(pendingExe.c_str(), m_exePath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            m_probedVersion = false;
            m_version.clear();
        }
    }
}

bool YtDlpRuntime::EnsureReady() {
    std::wstring exe;
    bool needProbe = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        ApplyPendingSwapLocked();
        if (!FileExistsMinSize(m_exePath, 1024 * 1024)) {
            m_version.clear();
            m_probedVersion = false;
            return false;
        }
        exe = m_exePath;
        needProbe = !m_probedVersion || m_version.empty();
    }
    if (needProbe) {
        std::string verOut;
        if (RunProcessCapture(exe, L"--version", verOut, 15000)) {
            while (!verOut.empty() && (verOut.back() == '\r' || verOut.back() == '\n' || verOut.back() == ' ')) verOut.pop_back();
            std::lock_guard<std::mutex> lock(m_mutex);
            m_version = Utf8ToWide(verOut);
            m_probedVersion = true;
        }
    }
    return true;
}

bool YtDlpRuntime::RunCurlDownload(const std::wstring& url, const std::wstring& outPath, DWORD timeoutMs,
                                   std::function<void(int pct)> onProgress) {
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

    std::wstring cmdLine = L"curl.exe -4 -L --fail --progress-bar -o " + QuoteArg(outPath) + L" " + QuoteArg(url);
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    BOOL created = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (!created) {
        CloseHandle(hRead);
        return false;
    }

    const ULONGLONG t0 = GetTickCount64();
    char chunk[2048];
    bool timedOut = false;
    int lastPct = -1;

    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
            DWORD got = 0;
            if (ReadFile(hRead, chunk, toRead, &got, nullptr) && got > 0 && onProgress) {
                int p = 0;
                if (ParseCurlPercent(std::string(chunk, got), p) && p != lastPct) {
                    lastPct = p;
                    onProgress(p);
                }
            }
        } else {
            DWORD w = WaitForSingleObject(pi.hProcess, 40);
            if (w == WAIT_OBJECT_0) {
                DWORD got = 0;
                while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
                    if (!ReadFile(hRead, chunk, toRead, &got, nullptr) || got == 0) break;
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

bool YtDlpRuntime::DownloadAndInstall(std::function<void(int pct)> onProgress, std::wstring& outError) {
    outError.clear();
    std::wstring dstExe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        CreateDirectoryW(m_baseDir.c_str(), nullptr);
        dstExe = m_exePath;
    }
    std::wstring tmpExe = dstExe + L".tmp";
    DeleteFileW(tmpExe.c_str());

    if (onProgress) onProgress(1);
    bool ok = RunCurlDownload(kYtDlpDownloadUrl, tmpExe, 180000, [&](int p) {
        if (onProgress) onProgress(std::clamp(p * 95 / 100, 1, 95));
    });
    if (!ok || !FileExistsMinSize(tmpExe, 1024 * 1024)) {
        DeleteFileW(tmpExe.c_str());
        outError = L"Échec du téléchargement de yt-dlp x64.";
        return false;
    }
    if (!MoveFileExW(tmpExe.c_str(), dstExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpExe.c_str());
        outError = L"Impossible d'installer yt-dlp.exe dans AppData.";
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_probedVersion = false;
        m_version.clear();
    }
    EnsureReady();
    if (onProgress) onProgress(100);
    return true;
}

bool YtDlpRuntime::Uninstall(std::wstring& outError) {
    outError.clear();
    std::wstring exe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        exe = m_exePath;
        m_version.clear();
        m_probedVersion = false;
    }
    DeleteFileW((exe + L".new").c_str());
    DeleteFileW((exe + L".new.tmp").c_str());
    if (GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES) {
        SetFileAttributesW(exe.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(exe.c_str())) {
            outError = L"Impossible de supprimer yt-dlp.exe.";
            return false;
        }
    }
    return true;
}

YtDlpRuntime::UpdateStatus YtDlpRuntime::CheckAndUpdateInBackground(std::wstring& outVersion, bool forceCheck) {
    outVersion.clear();
    if (!IsInstalled()) return UpdateStatus::NotInstalled;
    bool expected = false;
    if (!m_bgBusy.compare_exchange_strong(expected, true)) return UpdateStatus::UpToDate;

    struct BusyGuard {
        std::atomic<bool>& flag;
        ~BusyGuard() { flag.store(false); }
    } guard{ m_bgBusy };

    EnsureReady();
    std::wstring localVer = GetVersion();
    std::wstring remoteTag;
    if (!ProbeRemoteYtDlpLatestTag(remoteTag) || remoteTag.empty()) {
        return UpdateStatus::Failed;
    }
    outVersion = remoteTag;
    if (!forceCheck && !localVer.empty() && _wcsicmp(localVer.c_str(), remoteTag.c_str()) == 0) {
        return UpdateStatus::UpToDate;
    }

    std::wstring dstExe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RefreshPathsLocked();
        dstExe = m_exePath;
    }
    std::wstring pendingExe = dstExe + L".new";
    std::wstring tmpExe = dstExe + L".new.tmp";
    DeleteFileW(tmpExe.c_str());

    if (!RunCurlDownload(kYtDlpDownloadUrl, tmpExe, 180000, nullptr) ||
        !FileExistsMinSize(tmpExe, 1024 * 1024) || !FileStartsWithMZ(tmpExe)) {
        DeleteFileW(tmpExe.c_str());
        return UpdateStatus::Failed;
    }
    if (MoveFileExW(tmpExe.c_str(), dstExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_probedVersion = false;
            m_version.clear();
        }
        EnsureReady();
        std::wstring nv = GetVersion();
        if (!nv.empty()) outVersion = nv;
        return UpdateStatus::UpdatedLive;
    }
    if (MoveFileExW(tmpExe.c_str(), pendingExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return UpdateStatus::StagedForRestart;
    }
    DeleteFileW(tmpExe.c_str());
    return UpdateStatus::Failed;
}

bool YtDlpRuntime::NeedsYtDlp(const std::wstring& url) {
    std::wstring low = ToLowerW(url);
    if (low.rfind(L"http://", 0) != 0 && low.rfind(L"https://", 0) != 0) return false;

    size_t hostStart = low.find(L"://");
    if (hostStart == std::wstring::npos) return false;
    hostStart += 3;
    size_t hostEnd = low.find_first_of(L"/?#", hostStart);
    std::wstring host = (hostEnd != std::wstring::npos)
        ? low.substr(hostStart, hostEnd - hostStart)
        : low.substr(hostStart);
    std::wstring pathPart = (hostEnd != std::wstring::npos) ? low.substr(hostEnd) : L"";

    size_t qPos = pathPart.find_first_of(L"?#");
    std::wstring purePath = (qPos != std::wstring::npos) ? pathPart.substr(0, qPos) : pathPart;
    static const wchar_t* kDirectExts[] = {
        L".mp4", L".mkv", L".webm", L".mov", L".avi", L".ts", L".flv",
        L".mp3", L".aac", L".flac", L".ogg", L".opus", L".wav", L".m4a",
        L".m3u", L".m3u8", L".pls"
    };
    for (const wchar_t* ext : kDirectExts) {
        size_t el = wcslen(ext);
        if (purePath.size() >= el && purePath.compare(purePath.size() - el, el, ext) == 0) {
            return false;
        }
    }

    static const wchar_t* kDomains[] = {
        L"youtube.com", L"youtu.be", L"twitch.tv", L"vimeo.com",
        L"dailymotion.com", L"dai.ly", L"tiktok.com", L"x.com", L"twitter.com",
        L"instagram.com", L"facebook.com", L"fb.watch", L"reddit.com",
        L"arte.tv", L"france.tv", L"rumble.com", L"odysee.com",
        L"kick.com", L"bilibili.com", L"soundcloud.com", L"bandcamp.com",
        L"peertube"
    };
    for (const wchar_t* dom : kDomains) {
        size_t p = host.find(dom);
        if (p != std::wstring::npos) {
            if (p == 0 || host[p - 1] == L'.') return true;
        }
    }
    return false;
}

std::wstring YtDlpRuntime::SanitizeFilename(const std::wstring& title) {
    std::wstring out;
    out.reserve(title.size());
    for (wchar_t c : title) {
        if (c < 32 || c == L'<' || c == L'>' || c == L':' || c == L'"' ||
            c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c == L'*') {
            out.push_back(L'_');
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    if (out.size() > 120) out.resize(120);
    if (out.empty()) out = L"zplayer_video";
    return out;
}

bool YtDlpRuntime::RunProcessCapture(const std::wstring& exePath, const std::wstring& args, std::string& outStdout, DWORD timeoutMs,
                                     std::function<void(const std::string& line)> onLine) {
    outStdout.clear();
    if (!FileExistsMinSize(exePath, 1024 * 1024)) return false;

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

    std::wstring cmdLine = QuoteArg(exePath) + L" " + args;
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    BOOL created = CreateProcessW(
        exePath.c_str(), cmdBuf.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);

    if (!created) {
        CloseHandle(hRead);
        return false;
    }

    const ULONGLONG startTick = GetTickCount64();
    std::string lineBuf;
    char chunk[4096];
    bool timedOut = false;

    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
            DWORD got = 0;
            if (ReadFile(hRead, chunk, toRead, &got, nullptr) && got > 0) {
                outStdout.append(chunk, got);
                if (onLine) {
                    lineBuf.append(chunk, got);
                    size_t nl = 0;
                    while ((nl = lineBuf.find_first_of("\r\n")) != std::string::npos) {
                        std::string ln = lineBuf.substr(0, nl);
                        lineBuf.erase(0, nl + 1);
                        if (!ln.empty()) onLine(ln);
                    }
                }
            }
        } else {
            DWORD waitRes = WaitForSingleObject(pi.hProcess, 40);
            if (waitRes == WAIT_OBJECT_0) {
                DWORD got = 0;
                while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                    DWORD toRead = std::min<DWORD>(avail, (DWORD)sizeof(chunk));
                    if (!ReadFile(hRead, chunk, toRead, &got, nullptr) || got == 0) break;
                    outStdout.append(chunk, got);
                    if (onLine) {
                        lineBuf.append(chunk, got);
                        size_t nl = 0;
                        while ((nl = lineBuf.find_first_of("\r\n")) != std::string::npos) {
                            std::string ln = lineBuf.substr(0, nl);
                            lineBuf.erase(0, nl + 1);
                            if (!ln.empty()) onLine(ln);
                        }
                    }
                }
                if (onLine && !lineBuf.empty()) onLine(lineBuf);
                break;
            }
            if (GetTickCount64() - startTick > timeoutMs) {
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

bool YtDlpRuntime::ResolveUrl(const std::wstring& pageUrl, YtResolveResult& out, std::wstring& outError) {
    out = {};
    outError.clear();
    if (!EnsureReady()) {
        outError = L"yt-dlp x64 non installé (téléchargeable dans URL ou Paramètres).";
        return false;
    }

    std::wstring exe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        exe = m_exePath;
    }

    std::wstring args =
        L"--force-ipv4 --no-warnings --no-playlist --encoding utf-8 "
        L"-f \"bestvideo[height<=1080][ext=mp4][protocol=https]+bestaudio[ext=m4a][protocol=https]/"
        L"bestvideo[height<=1080][protocol=https]+bestaudio[protocol=https]/"
        L"best[ext=mp4][protocol^=http]/best[protocol^=http]/best\" "
        L"--print \"%(title)s\" --print \"%(duration)s\" --print \"%(is_live)s\" -g " +
        QuoteArg(pageUrl);

    std::string stdoutUtf8;
    bool ok = false;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0) Sleep(350);
        ok = RunProcessCapture(exe, args, stdoutUtf8, 30000);
        if (ok) break;
    }
    if (!ok) {
        outError = L"Impossible d'extraire cette vidéo web avec yt-dlp.";
        return false;
    }

    std::vector<std::wstring> lines;
    std::istringstream iss(stdoutUtf8);
    std::string ln;
    while (std::getline(iss, ln)) {
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ')) ln.pop_back();
        if (!ln.empty()) lines.push_back(Utf8ToWide(ln));
    }

    if (lines.size() < 4) {
        outError = L"Réponse inattendue de yt-dlp (aucun flux trouvé).";
        return false;
    }

    size_t urlIdx = lines.size();
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].rfind(L"http://", 0) == 0 || lines[i].rfind(L"https://", 0) == 0) {
            urlIdx = i;
            break;
        }
    }
    if (urlIdx >= lines.size()) {
        outError = L"Aucun lien de flux média retourné par yt-dlp.";
        return false;
    }

    if (urlIdx >= 3) {
        out.title = lines[urlIdx - 3];
        double dur = _wtof(lines[urlIdx - 2].c_str());
        if (std::isfinite(dur) && dur > 0.0) out.durationSec = dur;
        std::wstring liveStr = ToLowerW(lines[urlIdx - 1]);
        out.isLive = (liveStr == L"true" || liveStr == L"1");
    } else if (urlIdx >= 1) {
        out.title = lines[0];
    }

    out.videoUrl = lines[urlIdx];
    if (urlIdx + 1 < lines.size() &&
        (lines[urlIdx + 1].rfind(L"http://", 0) == 0 || lines[urlIdx + 1].rfind(L"https://", 0) == 0)) {
        out.audioUrl = lines[urlIdx + 1];
    }
    return true;
}

bool YtDlpRuntime::RemuxVideoAudio(const std::wstring& vidFile, const std::wstring& audFile,
                                   const std::wstring& outFile, std::wstring& outError) {
    outError.clear();
    auto& ff = CodecRuntime::Instance();
    if (!ff.EnsureLoaded()) {
        outError = L"FFmpeg x64 requis pour assembler vidéo et audio.";
        return false;
    }
    if (!ff.avformat_alloc_output_context2 || !ff.avformat_new_stream || !ff.avformat_free_context ||
        !ff.avcodec_parameters_copy || !ff.avio_open || !ff.avio_closep ||
        !ff.avformat_write_header || !ff.av_interleaved_write_frame || !ff.av_write_trailer ||
        !ff.av_packet_rescale_ts) {
        outError = L"Fonctions de remuxage MP4/MKV indisponibles.";
        return false;
    }

    std::string vidU8 = WideToUtf8(vidFile);
    std::string audU8 = WideToUtf8(audFile);
    std::string outU8 = WideToUtf8(outFile);

    AVFormatContext* inVid = nullptr;
    AVFormatContext* inAud = nullptr;
    AVFormatContext* outCtx = nullptr;
    AVPacket* pkt = nullptr;

    auto cleanup = [&]() {
        if (pkt) ff.av_packet_free(&pkt);
        if (outCtx) {
            if (!(outCtx->oformat->flags & AVFMT_NOFILE) && outCtx->pb) {
                ff.avio_closep(&outCtx->pb);
            }
            ff.avformat_free_context(outCtx);
        }
        if (inVid) ff.avformat_close_input(&inVid);
        if (inAud) ff.avformat_close_input(&inAud);
    };

    if (ff.avformat_open_input(&inVid, vidU8.c_str(), nullptr, nullptr) < 0 ||
        ff.avformat_find_stream_info(inVid, nullptr) < 0) {
        cleanup();
        outError = L"Impossible d'ouvrir la piste vidéo temporaire.";
        return false;
    }
    if (ff.avformat_open_input(&inAud, audU8.c_str(), nullptr, nullptr) < 0 ||
        ff.avformat_find_stream_info(inAud, nullptr) < 0) {
        cleanup();
        outError = L"Impossible d'ouvrir la piste audio temporaire.";
        return false;
    }

    int vIdx = ff.av_find_best_stream(inVid, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    int aIdx = ff.av_find_best_stream(inAud, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (vIdx < 0 || aIdx < 0) {
        cleanup();
        outError = L"Pistes vidéo/audio introuvables pour le remuxage.";
        return false;
    }

    if (ff.avformat_alloc_output_context2(&outCtx, nullptr, nullptr, outU8.c_str()) < 0 || !outCtx) {
        cleanup();
        outError = L"Impossible de créer le conteneur de sortie.";
        return false;
    }

    AVStream* outV = ff.avformat_new_stream(outCtx, nullptr);
    AVStream* outA = ff.avformat_new_stream(outCtx, nullptr);
    if (!outV || !outA) {
        cleanup();
        outError = L"Impossible d'ajouter les pistes de sortie.";
        return false;
    }
    if (ff.avcodec_parameters_copy(outV->codecpar, inVid->streams[vIdx]->codecpar) < 0 ||
        ff.avcodec_parameters_copy(outA->codecpar, inAud->streams[aIdx]->codecpar) < 0) {
        cleanup();
        outError = L"Impossible de copier les paramètres codec.";
        return false;
    }
    outV->codecpar->codec_tag = 0;
    outA->codecpar->codec_tag = 0;
    outV->time_base = inVid->streams[vIdx]->time_base;
    outA->time_base = inAud->streams[aIdx]->time_base;

    if (!(outCtx->oformat->flags & AVFMT_NOFILE)) {
        if (ff.avio_open(&outCtx->pb, outU8.c_str(), AVIO_FLAG_WRITE) < 0) {
            cleanup();
            outError = L"Impossible d'ouvrir le fichier de destination en écriture.";
            return false;
        }
    }

    if (ff.avformat_write_header(outCtx, nullptr) < 0) {
        cleanup();
        outError = L"Échec d'écriture de l'en-tête.";
        return false;
    }

    pkt = ff.av_packet_alloc();
    if (!pkt) {
        cleanup();
        outError = L"Mémoire insuffisante pour le remuxage.";
        return false;
    }

    bool vDone = false, aDone = false;
    int64_t lastV = 0, lastA = 0;
    auto copyOne = [&](AVFormatContext* src, int srcStreamIdx, AVStream* dstStream, int64_t& lastPts, bool& doneFlag) {
        while (ff.av_read_frame(src, pkt) >= 0) {
            if (pkt->stream_index != srcStreamIdx) {
                ff.av_packet_unref(pkt);
                continue;
            }
            pkt->stream_index = dstStream->index;
            AVRational inTb = src->streams[srcStreamIdx]->time_base;
            ff.av_packet_rescale_ts(pkt, inTb, dstStream->time_base);
            pkt->pos = -1;
            int64_t refTs = (pkt->dts != AV_NOPTS_VALUE) ? pkt->dts : pkt->pts;
            if (refTs != AV_NOPTS_VALUE) lastPts = refTs;
            ff.av_interleaved_write_frame(outCtx, pkt);
            ff.av_packet_unref(pkt);
            return;
        }
        doneFlag = true;
    };

    while (!vDone || !aDone) {
        if (vDone) copyOne(inAud, aIdx, outA, lastA, aDone);
        else if (aDone) copyOne(inVid, vIdx, outV, lastV, vDone);
        else {
            double vSec = (double)lastV * outV->time_base.num / std::max(1.0, (double)outV->time_base.den);
            double aSec = (double)lastA * outA->time_base.num / std::max(1.0, (double)outA->time_base.den);
            if (vSec <= aSec) copyOne(inVid, vIdx, outV, lastV, vDone);
            else copyOne(inAud, aIdx, outA, lastA, aDone);
        }
    }

    ff.av_write_trailer(outCtx);
    cleanup();
    return true;
}

bool YtDlpRuntime::DownloadVideo(const std::wstring& pageUrl, const std::wstring& targetPath,
                                 std::function<void(int pct)> onProgress,
                                 std::wstring& outFinalPath, std::wstring& outError) {
    outFinalPath.clear();
    outError.clear();
    if (!EnsureReady()) {
        outError = L"yt-dlp x64 non installé.";
        return false;
    }

    std::wstring exe;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        exe = m_exePath;
    }

    YtResolveResult info;
    if (!ResolveUrl(pageUrl, info, outError)) return false;

    // If single stream OR FFmpeg x64 isn't installed yet, download best combined MP4 directly
    if (info.audioUrl.empty() || !CodecRuntime::Instance().IsLoaded()) {
        if (onProgress) onProgress(1);
        std::wstring args =
            L"--force-ipv4 --no-warnings --no-playlist --newline "
            L"-f \"best[ext=mp4][protocol^=http]/best[protocol^=http]/best\" "
            L"-o " + QuoteArg(targetPath) + L" " + QuoteArg(pageUrl);
        std::string out;
        bool ok = RunProcessCapture(exe, args, out, 1800000, [&](const std::string& ln) {
            int p = 0;
            if (onProgress && ParseDownloadPercent(ln, p)) onProgress(std::clamp(p, 1, 99));
        });
        if (!ok || !FileExistsMinSize(targetPath, 1024)) {
            outError = L"Échec du téléchargement vidéo.";
            return false;
        }
        if (onProgress) onProgress(100);
        outFinalPath = targetPath;
        return true;
    }

    WCHAR tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    DWORD pid = GetCurrentProcessId();
    ULONGLONG stamp = GetTickCount64();
    wchar_t baseV[MAX_PATH], baseA[MAX_PATH];
    swprintf_s(baseV, L"%szdl_%lu_%llu_v", tempDir, pid, stamp);
    swprintf_s(baseA, L"%szdl_%lu_%llu_a", tempDir, pid, stamp);

    auto cleanupTemps = [&]() {
        std::wstring fv = FindFirstMatchingFile(std::wstring(baseV) + L".*");
        if (!fv.empty()) DeleteFileW(fv.c_str());
        std::wstring fa = FindFirstMatchingFile(std::wstring(baseA) + L".*");
        if (!fa.empty()) DeleteFileW(fa.c_str());
    };

    if (onProgress) onProgress(2);
    std::wstring argsV =
        L"--force-ipv4 --no-warnings --no-playlist --newline "
        L"-f \"bestvideo[height<=1080][ext=mp4][protocol=https]/bestvideo[height<=1080][protocol=https]\" "
        L"-o " + QuoteArg(std::wstring(baseV) + L".%(ext)s") + L" " + QuoteArg(pageUrl);
    std::string outV;
    if (!RunProcessCapture(exe, argsV, outV, 1800000, [&](const std::string& ln) {
        int p = 0;
        if (onProgress && ParseDownloadPercent(ln, p)) onProgress(std::clamp(p * 65 / 100, 2, 65));
    })) {
        cleanupTemps();
        outError = L"Échec du téléchargement de la piste vidéo.";
        return false;
    }

    std::wstring vidFile = FindFirstMatchingFile(std::wstring(baseV) + L".*");
    if (vidFile.empty() || !FileExistsMinSize(vidFile, 1024)) {
        cleanupTemps();
        outError = L"Fichier vidéo temporaire introuvable.";
        return false;
    }

    if (onProgress) onProgress(66);
    std::wstring argsA =
        L"--force-ipv4 --no-warnings --no-playlist --newline "
        L"-f \"bestaudio[ext=m4a][protocol=https]/bestaudio[protocol=https]\" "
        L"-o " + QuoteArg(std::wstring(baseA) + L".%(ext)s") + L" " + QuoteArg(pageUrl);
    std::string outA;
    if (!RunProcessCapture(exe, argsA, outA, 900000, [&](const std::string& ln) {
        int p = 0;
        if (onProgress && ParseDownloadPercent(ln, p)) onProgress(std::clamp(65 + p * 27 / 100, 66, 92));
    })) {
        cleanupTemps();
        outError = L"Échec du téléchargement de la piste audio.";
        return false;
    }

    std::wstring audFile = FindFirstMatchingFile(std::wstring(baseA) + L".*");
    if (audFile.empty() || !FileExistsMinSize(audFile, 1024)) {
        cleanupTemps();
        outError = L"Fichier audio temporaire introuvable.";
        return false;
    }

    if (onProgress) onProgress(94);
    std::wstring finalPath = targetPath;
    if (!RemuxVideoAudio(vidFile, audFile, finalPath, outError)) {
        DeleteFileW(finalPath.c_str());
        size_t dot = finalPath.find_last_of(L'.');
        std::wstring mkvPath = (dot != std::wstring::npos ? finalPath.substr(0, dot) : finalPath) + L".mkv";
        std::wstring err2;
        if (!RemuxVideoAudio(vidFile, audFile, mkvPath, err2)) {
            DeleteFileW(mkvPath.c_str());
            cleanupTemps();
            return false;
        }
        finalPath = mkvPath;
    }

    cleanupTemps();
    if (onProgress) onProgress(100);
    outFinalPath = finalPath;
    return true;
}
