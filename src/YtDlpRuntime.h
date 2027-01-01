#pragma once

#include <windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>

struct YtResolveResult {
    std::wstring title;
    std::wstring videoUrl;
    std::wstring audioUrl;
    double durationSec = 0.0;
    bool isLive = false;
};

// On-demand x64 runner & downloader for yt-dlp (Unlicense / public domain).
// Installs to %LOCALAPPDATA%\Z-Player\yt-dlp.exe without bloating Z-Player.exe.
class YtDlpRuntime {
public:
    static YtDlpRuntime& Instance();

    bool IsInstalled() const;
    bool EnsureReady();
    bool IsReady() const { return IsInstalled(); }
    const std::wstring& GetExePath() const { return m_exePath; }
    std::wstring GetVersion() const;

    enum class UpdateStatus { NotInstalled, UpToDate, UpdatedLive, StagedForRestart, Failed };

    bool DownloadAndInstall(std::function<void(int pct)> onProgress, std::wstring& outError, UpdateStatus* outStatus = nullptr);
    bool Uninstall(std::wstring& outError);
    bool HasUpdateAvailable() const { return m_updateAvailable.load(); }
    bool CheckUpdateAvailable(std::wstring* outRemoteTag = nullptr);
    UpdateStatus CheckAndUpdateInBackground(std::wstring& outVersion, bool forceCheck = false);

    // Exposes cryptographic verification helpers for integrity checks and self-tests.
    static bool ComputeFileSha256(const std::wstring& path, std::string& outHexLower);
    static bool ValidatePe64File(const std::wstring& path);
    static bool ParseSha256SumsForAsset(const std::string& sumsText, const std::string& assetName, std::string& outHexLower);

    static bool NeedsYtDlp(const std::wstring& url);
    static std::wstring SanitizeFilename(const std::wstring& title);

    bool ResolveUrl(const std::wstring& pageUrl, YtResolveResult& out, std::wstring& outError);
    bool RemuxVideoAudio(const std::wstring& vidFile, const std::wstring& audFile, const std::wstring& outFile, std::wstring& outError);
    bool DownloadVideo(const std::wstring& pageUrl, const std::wstring& targetPath,
                       std::function<void(int pct)> onProgress,
                       std::wstring& outFinalPath, std::wstring& outError);

private:
    YtDlpRuntime() = default;
    ~YtDlpRuntime() = default;

    void RefreshPathsLocked() const;
    void ApplyPendingSwapLocked();
    bool TryLoadCachedVersionLocked();
    void SaveCachedMetaLocked(const std::wstring& tag, const std::string& sha256) const;
    UpdateStatus PerformVerifiedInstallOrUpdate(bool requireInstalled,
                                                std::function<void(int pct)> onProgress,
                                                std::wstring& outVersion,
                                                std::wstring& outError);
    bool RunProcessCapture(const std::wstring& exePath, const std::wstring& args, std::string& outStdout, DWORD timeoutMs,
                           std::function<void(const std::string& line)> onLine = nullptr);

    mutable std::mutex m_mutex;
    std::atomic<bool> m_bgBusy{ false };
    std::atomic<bool> m_updateAvailable{ false };
    mutable bool m_pathsInit = false;
    mutable std::wstring m_baseDir;
    mutable std::wstring m_exePath;
    mutable std::wstring m_metaPath;
    mutable std::wstring m_version;
    bool m_probedVersion = false;
};
