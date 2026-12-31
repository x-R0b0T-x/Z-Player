#pragma once

#include <string>
#include <vector>

struct ZFormatEntry {
    std::wstring ext;
    std::wstring descEn;
    std::wstring descFr;
    int iconResId = 101;
};

namespace ZFileAssoc {
    const std::vector<ZFormatEntry>& GetVideoFormats();
    const std::vector<ZFormatEntry>& GetAudioFormats();

    const std::vector<std::wstring>& GetVideoExtensions();
    const std::vector<std::wstring>& GetAudioExtensions();

    bool IsExtensionRegistered(const std::wstring& ext);
    bool ApplySelection(const std::vector<std::wstring>& selectedExts, int& outRegisteredCount);

    bool RegisterVideo(int& outCount);
    bool RegisterAudio(int& outCount);
    bool RegisterAll(int& outCount);
    bool UnregisterAll(int& outCount);

    bool IsVideoRegistered();
    bool IsAudioRegistered();

    void OpenWindowsDefaultApps();

    // Non-destructive self-test on synthetic ".zptest" extension only.
    bool SelfTestOnSyntheticExt();
}
