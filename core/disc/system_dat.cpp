#include "disc_internal.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <mutex>

namespace turismo::disc_internal {

namespace {

std::mutex g_musicCacheMutex;
std::string g_cachedMusicVolId;
uint32_t g_cachedMusicLba = 0;
uint32_t g_cachedMusicSize = 0;
std::vector<MusicTrackInfo> g_cachedMusicTracks;

}  // namespace

bool enumerateMusicTracks(const DiscReader& disc, std::vector<MusicTrackInfo>& outTracks) {
    outTracks.clear();
    if (!disc.isOpen()) {
        return false;
    }
    const auto musicFile = disc.findFile("MUSIC.DAT");
    if (!musicFile.has_value() || musicFile->size < kUserSectorBytes) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(g_musicCacheMutex);
        if (g_cachedMusicVolId == disc.volumeId() &&
            g_cachedMusicLba == musicFile->lba &&
            g_cachedMusicSize == musicFile->size &&
            !g_cachedMusicTracks.empty()) {
            outTracks = g_cachedMusicTracks;
            return true;
        }
    }

    const uint32_t totalSectors = musicFile->size / kUserSectorBytes;
    struct ChanSpan {
        bool seen = false;
        uint32_t firstSec = 0;
        uint32_t lastSec = 0;
        uint32_t audioCount = 0;
    };
    std::array<ChanSpan, 32> spans{};

    // GT2 MUSIC.DAT interleaves CD-XA Mode 2 Form 2 audio channels (typically 22 tracks).
    // Sample every 16th sector in blocks of 4 consecutive sectors to discover every channel
    // and its exact span quickly without reading all ~85 MB.
    uint8_t raw[kRawSectorBytes]{};
    const uint32_t step = (totalSectors > 4096) ? 16u : 1u;
    for (uint32_t base = 0; base < totalSectors; base += step) {
        const uint32_t burstEnd = std::min(totalSectors, base + std::min<uint32_t>(step, 4u));
        for (uint32_t s = base; s < burstEnd; ++s) {
            if (!disc.readRawSector2352(musicFile->lba + s, raw)) {
                continue;
            }
            const uint8_t ch = raw[17];
            const uint8_t submode = raw[18];
            const bool isAudio = (submode & 0x04u) != 0u;
            if (!isAudio || ch >= spans.size()) {
                continue;
            }
            auto& sp = spans[ch];
            if (!sp.seen) {
                sp.seen = true;
                sp.firstSec = s;
            }
            sp.lastSec = s;
            ++sp.audioCount;
        }
    }

    uint32_t idx = 0;
    for (uint32_t ch = 0; ch < spans.size(); ++ch) {
        const auto& sp = spans[ch];
        if (!sp.seen || sp.audioCount == 0) {
            continue;
        }
        uint32_t exactFirst = sp.firstSec;
        const uint32_t backLimit = (sp.firstSec > step) ? (sp.firstSec - step) : 0u;
        for (uint32_t s = sp.firstSec; s > backLimit; --s) {
            const uint32_t cand = s - 1;
            if (!disc.readRawSector2352(musicFile->lba + cand, raw)) {
                break;
            }
            if ((raw[18] & 0x04u) != 0u && raw[17] == ch) {
                exactFirst = cand;
            }
        }

        MusicTrackInfo t{};
        t.index = idx++;
        t.startSector = exactFirst;
        const uint32_t spanEnd = std::min(totalSectors, sp.lastSec + step);
        t.sectorCount = (spanEnd > exactFirst) ? (spanEnd - exactFirst) : 1u;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "XA Ch %02u", static_cast<unsigned>(ch));
        t.title = buf;
        outTracks.push_back(std::move(t));
    }

    if (outTracks.empty()) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(g_musicCacheMutex);
        g_cachedMusicVolId = disc.volumeId();
        g_cachedMusicLba = musicFile->lba;
        g_cachedMusicSize = musicFile->size;
        g_cachedMusicTracks = outTracks;
    }
    return true;
}

bool readMusicTrackRawSectors(const DiscReader& disc,
                              uint32_t trackIndex,
                              uint32_t maxSectors,
                              std::vector<uint8_t>& outRawSectors) {
    outRawSectors.clear();
    const auto musicFile = disc.findFile("MUSIC.DAT");
    if (!musicFile.has_value()) {
        return false;
    }
    std::vector<MusicTrackInfo> tracks;
    if (!enumerateMusicTracks(disc, tracks) || trackIndex >= tracks.size()) {
        return false;
    }
    const auto& trk = tracks[trackIndex];
    const uint32_t count = std::min(trk.sectorCount, maxSectors);
    outRawSectors.resize(static_cast<size_t>(count) * kRawSectorBytes);
    for (uint32_t i = 0; i < count; ++i) {
        if (!disc.readRawSector2352(musicFile->lba + trk.startSector + i,
                                    outRawSectors.data() + static_cast<size_t>(i) * kRawSectorBytes)) {
            outRawSectors.clear();
            return false;
        }
    }
    return true;
}

}  // namespace turismo::disc_internal
