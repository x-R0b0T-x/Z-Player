#pragma once

#include <mutex>
#include <string>
#include <vector>

struct SubtitleCue {
    double startSec = 0.0;
    double endSec = 0.0;
    std::wstring text;
};

class SubtitleEngine {
public:
    bool LoadFile(const std::wstring& path);
    bool AutoLoadForMedia(const std::wstring& mediaPath);

    void Clear();
    void ClearEmbeddedCues();
    void PushEmbeddedCue(double startSec, double endSec, const std::wstring& text);

    std::wstring GetActiveText(double playbackSec, double delaySec) const;
    bool HasExternal() const { return !m_loadedPath.empty(); }
    const std::wstring& GetLoadedPath() const { return m_loadedPath; }
    size_t GetExternalCueCount() const;

    static std::wstring StripSubtitleTags(const std::wstring& raw);
    static std::wstring DecodeTextToWide(const std::string& bytes);

private:
    bool ParseSrtOrVtt(const std::wstring& content);
    bool ParseAss(const std::wstring& content);
    bool ParseLrc(const std::wstring& content);

    mutable std::mutex m_mutex;
    std::wstring m_loadedPath;
    std::vector<SubtitleCue> m_extCues;
    std::vector<SubtitleCue> m_embCues;
};
