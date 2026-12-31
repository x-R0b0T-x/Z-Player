#pragma once

#include <string>
#include <vector>

struct ZChapter {
    double startSec = 0.0;
    std::wstring title;
};

namespace ZChapters {
    // Pure C++ zero-dependency chapter parser supporting MP4/MOV ('chpl' atom) and MKV/WebM (EBML Chapters).
    std::vector<ZChapter> ParseFile(const std::wstring& path);
    int FindCurrentChapter(const std::vector<ZChapter>& chapters, double curSec);
    int FindPrevChapter(const std::vector<ZChapter>& chapters, double curSec);
    int FindNextChapter(const std::vector<ZChapter>& chapters, double curSec);
}
