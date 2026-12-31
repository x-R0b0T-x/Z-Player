#include "Subtitles.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace {
    std::wstring Trim(const std::wstring& s) {
        size_t a = 0, b = s.size();
        while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
        while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
        return s.substr(a, b - a);
    }

    std::wstring ToLower(std::wstring s) {
        for (auto& c : s) c = (wchar_t)towlower(c);
        return s;
    }

    bool ParseTimestamp(const std::wstring& ts, double& outSec) {
        std::wstring t = Trim(ts);
        // Replace comma with dot
        for (auto& c : t) if (c == L',') c = L'.';
        int h = 0, m = 0;
        double s = 0.0;
        if (swscanf_s(t.c_str(), L"%d:%d:%lf", &h, &m, &s) == 3) {
            outSec = h * 3600.0 + m * 60.0 + s;
            return true;
        }
        if (swscanf_s(t.c_str(), L"%d:%lf", &m, &s) == 2) {
            outSec = m * 60.0 + s;
            return true;
        }
        return false;
    }

    bool FileExists(const std::wstring& p) {
        DWORD attr = GetFileAttributesW(p.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    }
}

std::wstring SubtitleEngine::DecodeTextToWide(const std::string& bytes) {
    if (bytes.empty()) return L"";
    size_t off = 0;
    if (bytes.size() >= 3 &&
        (uint8_t)bytes[0] == 0xEF && (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) {
        off = 3;
    } else if (bytes.size() >= 2 && (uint8_t)bytes[0] == 0xFF && (uint8_t)bytes[1] == 0xFE) {
        size_t wc = (bytes.size() - 2) / 2;
        std::wstring w(wc, L'\0');
        memcpy(w.data(), bytes.data() + 2, wc * 2);
        return w;
    }

    const char* src = bytes.data() + off;
    int len = (int)(bytes.size() - off);
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, len, nullptr, 0);
    if (wn > 0) {
        std::wstring out(wn, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, len, out.data(), wn);
        return out;
    }
    // Fallback Windows-1252 (French accents in legacy .srt files)
    wn = MultiByteToWideChar(1252, 0, src, len, nullptr, 0);
    if (wn > 0) {
        std::wstring out(wn, L'\0');
        MultiByteToWideChar(1252, 0, src, len, out.data(), wn);
        return out;
    }
    return L"";
}

std::wstring SubtitleEngine::StripSubtitleTags(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    bool inBrace = false;
    bool inAngle = false;
    for (size_t i = 0; i < raw.size(); ++i) {
        wchar_t c = raw[i];
        if (c == L'{') { inBrace = true; continue; }
        if (c == L'}') { inBrace = false; continue; }
        if (inBrace) continue;
        if (c == L'<') { inAngle = true; continue; }
        if (c == L'>') { inAngle = false; continue; }
        if (inAngle) continue;
        if (c == L'\\' && i + 1 < raw.size()) {
            wchar_t n = raw[i + 1];
            if (n == L'N' || n == L'n') { out.push_back(L'\n'); ++i; continue; }
            if (n == L'h') { out.push_back(L' '); ++i; continue; }
        }
        if (c == L'\r') continue;
        out.push_back(c);
    }
    return Trim(out);
}

void SubtitleEngine::Clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_loadedPath.clear();
    m_extCues.clear();
    m_embCues.clear();
}

void SubtitleEngine::ClearEmbeddedCues() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_embCues.clear();
}

void SubtitleEngine::PushEmbeddedCue(double startSec, double endSec, const std::wstring& text) {
    std::wstring clean = StripSubtitleTags(text);
    if (clean.empty() || endSec <= startSec) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    // Deduplicate identical consecutive cues
    for (auto it = m_embCues.rbegin(); it != m_embCues.rend(); ++it) {
        if (std::abs(it->startSec - startSec) < 0.05 && it->text == clean) return;
        if (startSec - it->startSec > 2.0) break;
    }
    m_embCues.push_back({ startSec, endSec, std::move(clean) });
    if (m_embCues.size() > 64) {
        m_embCues.erase(m_embCues.begin(), m_embCues.begin() + 32);
    }
}

size_t SubtitleEngine::GetExternalCueCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_extCues.size();
}

bool SubtitleEngine::LoadFile(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    std::streamsize sz = f.tellg();
    if (sz <= 0 || sz > 16 * 1024 * 1024) return false;
    f.seekg(0, std::ios::beg);
    std::string bytes((size_t)sz, '\0');
    if (!f.read(bytes.data(), sz)) return false;

    std::wstring text = DecodeTextToWide(bytes);
    if (text.empty()) return false;

    std::wstring lower = ToLower(path);
    bool isAss = (lower.size() >= 4 && (lower.substr(lower.size() - 4) == L".ass" || lower.substr(lower.size() - 4) == L".ssa"));
    bool isLrc = (lower.size() >= 4 && lower.substr(lower.size() - 4) == L".lrc");

    std::vector<SubtitleCue> parsed;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_extCues.clear();
        bool ok = isAss ? ParseAss(text) : (isLrc ? ParseLrc(text) : ParseSrtOrVtt(text));
        if (ok && !m_extCues.empty()) {
            std::sort(m_extCues.begin(), m_extCues.end(),
                [](const SubtitleCue& a, const SubtitleCue& b) { return a.startSec < b.startSec; });
            m_loadedPath = path;
            return true;
        }
        m_loadedPath.clear();
        return false;
    }
}

bool SubtitleEngine::ParseSrtOrVtt(const std::wstring& content) {
    std::wistringstream iss(content);
    std::wstring line;
    SubtitleCue cur;
    bool inCue = false;
    std::wstring body;

    auto flush = [&]() {
        if (inCue) {
            std::wstring cleaned = StripSubtitleTags(body);
            if (!cleaned.empty() && cur.endSec > cur.startSec) {
                cur.text = std::move(cleaned);
                m_extCues.push_back(std::move(cur));
            }
        }
        inCue = false;
        body.clear();
        cur = {};
    };

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t arrow = line.find(L"-->");
        if (arrow != std::wstring::npos) {
            flush();
            std::wstring left = Trim(line.substr(0, arrow));
            std::wstring right = Trim(line.substr(arrow + 3));
            // Remove VTT cue settings after timestamp
            size_t sp = right.find(L' ');
            if (sp != std::wstring::npos) right = right.substr(0, sp);
            double s = 0.0, e = 0.0;
            if (ParseTimestamp(left, s) && ParseTimestamp(right, e)) {
                cur.startSec = s;
                cur.endSec = e;
                inCue = true;
            }
            continue;
        }
        if (inCue) {
            if (Trim(line).empty()) {
                flush();
            } else {
                if (!body.empty()) body.push_back(L'\n');
                body += line;
            }
        }
    }
    flush();
    return !m_extCues.empty();
}

bool SubtitleEngine::ParseAss(const std::wstring& content) {
    std::wistringstream iss(content);
    std::wstring line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.rfind(L"Dialogue:", 0) != 0) continue;
        // Format: Dialogue: Layer,Start,End,Style,Name,MarginL,MarginR,MarginV,Effect,Text
        std::vector<size_t> commas;
        size_t pos = 9;
        for (int i = 0; i < 9; ++i) {
            size_t c = line.find(L',', pos);
            if (c == std::wstring::npos) break;
            commas.push_back(c);
            pos = c + 1;
        }
        if (commas.size() < 9) continue;
        std::wstring startS = line.substr(commas[0] + 1, commas[1] - commas[0] - 1);
        std::wstring endS   = line.substr(commas[1] + 1, commas[2] - commas[1] - 1);
        std::wstring txt    = StripSubtitleTags(line.substr(commas[8] + 1));
        double s = 0.0, e = 0.0;
        if (!txt.empty() && ParseTimestamp(startS, s) && ParseTimestamp(endS, e) && e > s) {
            m_extCues.push_back({ s, e, std::move(txt) });
        }
    }
    return !m_extCues.empty();
}

bool SubtitleEngine::ParseLrc(const std::wstring& content) {
    struct RawLrcEntry {
        double timeSec = 0.0;
        std::wstring text;
    };

    auto parseLrcTime = [](const std::wstring& tag, double& outSec) -> bool {
        // Supports [mm:ss], [mm:ss.x], [mm:ss.xx], [mm:ss.xxx], [mm:ss:xx], [mm:ss:xxx]
        size_t c1 = tag.find(L':');
        if (c1 == std::wstring::npos || c1 == 0) return false;
        for (size_t i = 0; i < c1; ++i) {
            if (tag[i] < L'0' || tag[i] > L'9') return false;
        }
        int mins = _wtoi(tag.substr(0, c1).c_str());
        size_t pos = c1 + 1;
        size_t sStart = pos;
        while (pos < tag.size() && tag[pos] >= L'0' && tag[pos] <= L'9') ++pos;
        if (pos == sStart) return false;
        int secs = _wtoi(tag.substr(sStart, pos - sStart).c_str());
        double frac = 0.0;
        if (pos < tag.size()) {
            if (tag[pos] != L'.' && tag[pos] != L':') return false;
            ++pos;
            size_t fStart = pos;
            while (pos < tag.size() && tag[pos] >= L'0' && tag[pos] <= L'9') ++pos;
            if (pos != tag.size() || pos == fStart) return false;
            double val = (double)_wtoi(tag.substr(fStart).c_str());
            double denom = 1.0;
            for (size_t k = 0; k < (pos - fStart); ++k) denom *= 10.0;
            frac = val / denom;
        }
        outSec = (double)mins * 60.0 + (double)secs + frac;
        return true;
    };

    double offsetMs = 0.0;
    std::vector<RawLrcEntry> entries;
    std::wistringstream iss(content);
    std::wstring line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t pos = 0;
        while (pos < line.size() && (line[pos] == L' ' || line[pos] == L'\t')) ++pos;

        std::vector<double> lineTimes;
        while (pos < line.size() && line[pos] == L'[') {
            size_t close = line.find(L']', pos + 1);
            if (close == std::wstring::npos) break;
            std::wstring inside = Trim(line.substr(pos + 1, close - pos - 1));
            std::wstring insideLower = ToLower(inside);
            if (insideLower.rfind(L"offset:", 0) == 0) {
                std::wstring valStr = Trim(inside.substr(7));
                if (!valStr.empty()) {
                    wchar_t* endPtr = nullptr;
                    long long ms = wcstoll(valStr.c_str(), &endPtr, 10);
                    if (endPtr != valStr.c_str()) offsetMs = (double)ms;
                }
                pos = close + 1;
                while (pos < line.size() && (line[pos] == L' ' || line[pos] == L'\t')) ++pos;
                continue;
            }
            double t = 0.0;
            if (parseLrcTime(inside, t)) {
                lineTimes.push_back(t);
                pos = close + 1;
            } else {
                // Skip non-timestamp metadata tags such as [ar:...], [ti:...], [al:...], [by:...]
                lineTimes.clear();
                break;
            }
        }
        if (lineTimes.empty()) continue;

        std::wstring cleanText = StripSubtitleTags(line.substr(pos));
        for (double t : lineTimes) {
            entries.push_back({ t, cleanText });
        }
    }

    if (entries.empty()) return false;

    const double offsetSec = offsetMs / 1000.0;
    for (auto& e : entries) {
        // Positive LRC offset displays lyrics earlier
        e.timeSec = std::max(0.0, e.timeSec - offsetSec);
    }
    std::stable_sort(entries.begin(), entries.end(),
        [](const RawLrcEntry& a, const RawLrcEntry& b) { return a.timeSec < b.timeSec; });

    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].text.empty()) continue;
        double startS = entries[i].timeSec;
        double endS = (i + 1 < entries.size())
            ? std::min(startS + 12.0, entries[i + 1].timeSec)
            : (startS + 6.0);
        if (endS <= startS) endS = startS + 0.5;
        m_extCues.push_back({ startS, endS, std::move(entries[i].text) });
    }
    return !m_extCues.empty();
}

bool SubtitleEngine::AutoLoadForMedia(const std::wstring& mediaPath) {
    if (mediaPath.empty()) return false;
    // Skip URLs
    if (mediaPath.find(L"://") != std::wstring::npos) return false;
    size_t slash = mediaPath.find_last_of(L"\\/");
    size_t dot = mediaPath.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return false;

    std::wstring dir = (slash != std::wstring::npos) ? mediaPath.substr(0, slash) : L".";
    std::wstring stem = (slash != std::wstring::npos) ? mediaPath.substr(slash + 1, dot - slash - 1) : mediaPath.substr(0, dot);

    static const wchar_t* kSuffixes[] = {
        L".fr.srt", L".fre.srt", L".fra.srt", L".srt",
        L".fr.ass", L".ass", L".fr.vtt", L".vtt", L".en.srt", L".ssa", L".lrc"
    };
    const std::wstring dirs[] = { dir, dir + L"\\Subtitles", dir + L"\\Subs" };
    for (const auto& d : dirs) {
        for (const auto* suf : kSuffixes) {
            std::wstring cand = d + L"\\" + stem + suf;
            if (FileExists(cand) && LoadFile(cand)) return true;
        }
    }
    return false;
}

std::wstring SubtitleEngine::GetActiveText(double playbackSec, double delaySec) const {
    double t = playbackSec - delaySec;
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto& vec = !m_extCues.empty() ? m_extCues : m_embCues;
    if (vec.empty()) return L"";

    std::wstring combined;
    for (const auto& cue : vec) {
        if (cue.startSec <= t && t <= cue.endSec) {
            if (!combined.empty()) combined.push_back(L'\n');
            combined += cue.text;
        }
        if (!m_extCues.empty() && cue.startSec > t + 1.0) break;
    }
    return combined;
}
