#include <windows.h>
#include "Chapters.h"
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <cstring>

namespace {
    uint32_t ReadBE32(const uint8_t* p) {
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    }
    uint64_t ReadBE64(const uint8_t* p) {
        return ((uint64_t)ReadBE32(p) << 32) | ReadBE32(p + 4);
    }
    std::wstring Utf8ToWide(const char* s, size_t len) {
        if (!s || len == 0) return L"";
        int need = MultiByteToWideChar(CP_UTF8, 0, s, (int)len, nullptr, 0);
        if (need <= 0) return L"";
        std::wstring out((size_t)need, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s, (int)len, out.data(), need);
        return out;
    }

    // Walk MP4 container atoms to find moov -> udta -> chpl (Nero chapter list)
    void ScanMp4Chpl(std::ifstream& f, uint64_t start, uint64_t end, std::vector<ZChapter>& out) {
        uint64_t pos = start;
        uint8_t hdr[16];
        while (pos + 8 <= end && out.empty()) {
            f.seekg((std::streamoff)pos);
            if (!f.read((char*)hdr, 8)) break;
            uint64_t sz = ReadBE32(hdr);
            uint64_t hdrSz = 8;
            char type[5] = { (char)hdr[4], (char)hdr[5], (char)hdr[6], (char)hdr[7], 0 };
            if (sz == 1) {
                if (pos + 16 > end || !f.read((char*)hdr + 8, 8)) break;
                sz = ReadBE64(hdr + 8);
                hdrSz = 16;
            } else if (sz == 0) {
                sz = end - pos;
            }
            if (sz < hdrSz || pos + sz > end) break;

            if (strcmp(type, "moov") == 0 || strcmp(type, "udta") == 0) {
                ScanMp4Chpl(f, pos + hdrSz, pos + sz, out);
            } else if (strcmp(type, "chpl") == 0) {
                uint64_t payloadSz = sz - hdrSz;
                if (payloadSz > 9 && payloadSz < 1024 * 1024) {
                    std::vector<uint8_t> buf((size_t)payloadSz);
                    f.seekg((std::streamoff)(pos + hdrSz));
                    if (f.read((char*)buf.data(), (std::streamsize)payloadSz)) {
                        // Nero chpl: version(1), flags(3), reserved(4), count(1) [sometimes version=1 has extra 4 bytes]
                        size_t off = (buf[0] == 1) ? 8 : 4;
                        if (off < buf.size()) {
                            uint8_t count = buf[off++];
                            for (uint8_t i = 0; i < count && off + 9 <= buf.size(); ++i) {
                                uint64_t ts100ns = ReadBE64(buf.data() + off);
                                off += 8;
                                uint8_t tlen = buf[off++];
                                if (off + tlen > buf.size()) break;
                                ZChapter ch;
                                ch.startSec = (double)ts100ns / 10000000.0;
                                ch.title = Utf8ToWide((const char*)buf.data() + off, tlen);
                                off += tlen;
                                out.push_back(std::move(ch));
                            }
                        }
                    }
                }
                return;
            }
            pos += sz;
        }
    }

    // Minimal EBML VINT reader for MKV/WebM Chapters
    bool ReadVint(const uint8_t* p, size_t maxLen, bool keepMarker, uint64_t& val, size_t& len) {
        if (maxLen == 0 || p[0] == 0) return false;
        uint8_t first = p[0];
        size_t l = 1;
        uint8_t mask = 0x80;
        while (l <= 8 && !(first & mask)) { ++l; mask >>= 1; }
        if (l > 8 || l > maxLen) return false;
        uint64_t v = keepMarker ? first : (first & (mask - 1));
        for (size_t i = 1; i < l; ++i) v = (v << 8) | p[i];
        val = v; len = l;
        return true;
    }

    void ParseMkvChapterAtom(const uint8_t* buf, size_t sz, std::vector<ZChapter>& out) {
        size_t pos = 0;
        ZChapter ch;
        bool hasTime = false;
        while (pos < sz) {
            uint64_t id = 0, elen = 0;
            size_t il = 0, ll = 0;
            if (!ReadVint(buf + pos, sz - pos, true, id, il)) break;
            pos += il;
            if (!ReadVint(buf + pos, sz - pos, false, elen, ll)) break;
            pos += ll;
            if (pos + elen > sz) break;
            if (id == 0x91 && elen <= 8) { // ChapterTimeStart (ns)
                uint64_t ns = 0;
                for (size_t i = 0; i < elen; ++i) ns = (ns << 8) | buf[pos + i];
                ch.startSec = (double)ns / 1e9;
                hasTime = true;
            } else if (id == 0x80) { // ChapterDisplay
                size_t dp = pos, de = pos + (size_t)elen;
                while (dp < de) {
                    uint64_t did = 0, dlen = 0; size_t dil = 0, dll = 0;
                    if (!ReadVint(buf + dp, de - dp, true, did, dil)) break;
                    dp += dil;
                    if (!ReadVint(buf + dp, de - dp, false, dlen, dll)) break;
                    dp += dll;
                    if (dp + dlen > de) break;
                    if (did == 0x85) { // ChapString
                        ch.title = Utf8ToWide((const char*)buf + dp, (size_t)dlen);
                    }
                    dp += (size_t)dlen;
                }
            }
            pos += (size_t)elen;
        }
        if (hasTime) out.push_back(std::move(ch));
    }

    void ParseMkvChaptersElem(const uint8_t* buf, size_t sz, std::vector<ZChapter>& out) {
        size_t pos = 0;
        while (pos < sz) {
            uint64_t id = 0, elen = 0; size_t il = 0, ll = 0;
            if (!ReadVint(buf + pos, sz - pos, true, id, il)) break;
            pos += il;
            if (!ReadVint(buf + pos, sz - pos, false, elen, ll)) break;
            pos += ll;
            if (pos + elen > sz) break;
            if (id == 0x45B9) ParseMkvChaptersElem(buf + pos, (size_t)elen, out); // EditionEntry
            else if (id == 0xB6) ParseMkvChapterAtom(buf + pos, (size_t)elen, out); // ChapterAtom
            pos += (size_t)elen;
        }
    }

    void ScanMkvChapters(std::ifstream& f, uint64_t fileSize, std::vector<ZChapter>& out) {
        // Scan first 4 MB (plus last 2 MB) for MKV Chapters element ID 0x10 0x43 0xA7 0x70
        static const uint8_t kChapId[4] = { 0x10, 0x43, 0xA7, 0x70 };
        auto scanRange = [&](uint64_t offset, uint64_t len) {
            if (!out.empty() || offset >= fileSize) return;
            len = std::min(len, fileSize - offset);
            std::vector<uint8_t> buf((size_t)len);
            f.seekg((std::streamoff)offset);
            if (!f.read((char*)buf.data(), (std::streamsize)len)) return;
            for (size_t i = 0; i + 12 < buf.size(); ++i) {
                if (std::memcmp(buf.data() + i, kChapId, 4) == 0) {
                    uint64_t elen = 0; size_t ll = 0;
                    if (ReadVint(buf.data() + i + 4, buf.size() - (i + 4), false, elen, ll)) {
                        if (elen > 4 && elen < 512 * 1024 && i + 4 + ll + elen <= buf.size()) {
                            ParseMkvChaptersElem(buf.data() + i + 4 + ll, (size_t)elen, out);
                            if (!out.empty()) return;
                        }
                    }
                }
            }
        };
        scanRange(0, 4 * 1024 * 1024);
        if (fileSize > 4 * 1024 * 1024) scanRange(fileSize - 2 * 1024 * 1024, 2 * 1024 * 1024);
    }
}

namespace ZChapters {

std::vector<ZChapter> ParseFile(const std::wstring& path) {
    std::vector<ZChapter> out;
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return out;
    uint64_t fileSize = (uint64_t)f.tellg();
    if (fileSize < 32) return out;

    size_t d = path.find_last_of(L'.');
    std::wstring ext = (d != std::wstring::npos) ? path.substr(d) : L"";
    for (auto& c : ext) c = (wchar_t)towlower(c);

    if (ext == L".mp4" || ext == L".m4v" || ext == L".mov") {
        ScanMp4Chpl(f, 0, fileSize, out);
    } else if (ext == L".mkv" || ext == L".webm") {
        ScanMkvChapters(f, fileSize, out);
    }

    std::sort(out.begin(), out.end(), [](const ZChapter& a, const ZChapter& b) {
        return a.startSec < b.startSec;
    });
    return out;
}

int FindCurrentChapter(const std::vector<ZChapter>& chapters, double curSec) {
    if (chapters.empty()) return -1;
    int idx = 0;
    for (int i = 0; i < (int)chapters.size(); ++i) {
        if (chapters[i].startSec <= curSec + 0.15) idx = i;
        else break;
    }
    return idx;
}

int FindPrevChapter(const std::vector<ZChapter>& chapters, double curSec) {
    if (chapters.empty()) return -1;
    int cur = FindCurrentChapter(chapters, curSec);
    if (curSec - chapters[cur].startSec > 3.0) return cur;
    return std::max(0, cur - 1);
}

int FindNextChapter(const std::vector<ZChapter>& chapters, double curSec) {
    if (chapters.empty()) return -1;
    int cur = FindCurrentChapter(chapters, curSec);
    if (cur + 1 < (int)chapters.size()) return cur + 1;
    return -1;
}

} // namespace ZChapters
