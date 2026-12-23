#include "turismo/disc_reader.h"
#include "disc_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace turismo {

namespace {

constexpr std::array<uint8_t, 12> kMode2Sync = {
    0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00
};

std::string toUpperAscii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string normalizeIsoName(std::string_view sv) {
    while (!sv.empty() && (sv.front() == '/' || sv.front() == '\\')) {
        sv.remove_prefix(1);
    }
    const size_t semi = sv.find(';');
    if (semi != std::string_view::npos) {
        sv = sv.substr(0, semi);
    }
    return toUpperAscii(sv);
}

std::string trimRightSpaces(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\0')) {
        s.pop_back();
    }
    return s;
}

}  // namespace

struct DiscReader::Impl {
    mutable std::ifstream stream;
    mutable std::mutex ioMutex;
    std::string binPath;
    std::string volumeId;
    RegionCode region = RegionCode::Unknown;
    uint32_t totalSectors = 0;
    uint32_t sectorStride = kRawSectorBytes;
    uint32_t userOffset = kMode2UserOffset;
    std::vector<DiscFileEntry> files;
    uint32_t volumeBaseLba = 0;
    std::vector<VolumeFileEntry> volumeFiles;
    bool open = false;

    bool readSector2048Unlocked(uint32_t lba, uint8_t out2048[kUserSectorBytes]) const {
        if (!open || lba >= totalSectors) {
            return false;
        }
        const uint64_t bytePos = static_cast<uint64_t>(lba) * sectorStride + userOffset;
        stream.seekg(static_cast<std::streamoff>(bytePos), std::ios::beg);
        if (!stream) {
            stream.clear();
            return false;
        }
        stream.read(reinterpret_cast<char*>(out2048), kUserSectorBytes);
        if (stream.gcount() != static_cast<std::streamsize>(kUserSectorBytes)) {
            stream.clear();
            return false;
        }
        return true;
    }

    bool parseDirectory(uint32_t dirLba, uint32_t dirSize, const std::string& prefix) {
        if (dirSize == 0 || dirSize > 4u * 1024u * 1024u) {
            return false;
        }
        const uint32_t numSectors = (dirSize + kUserSectorBytes - 1) / kUserSectorBytes;
        std::vector<uint8_t> buf(static_cast<size_t>(numSectors) * kUserSectorBytes);
        for (uint32_t i = 0; i < numSectors; ++i) {
            if (!readSector2048Unlocked(dirLba + i, buf.data() + i * kUserSectorBytes)) {
                return false;
            }
        }

        size_t offset = 0;
        while (offset < dirSize) {
            const uint8_t recLen = buf[offset];
            if (recLen == 0) {
                const size_t nextSector = ((offset / kUserSectorBytes) + 1) * kUserSectorBytes;
                if (nextSector >= dirSize) {
                    break;
                }
                offset = nextSector;
                continue;
            }
            if (offset + recLen > buf.size() || recLen < 34) {
                break;
            }

            const uint8_t* rec = buf.data() + offset;
            const uint32_t extentLba = disc_internal::readU32Le(rec + 2);
            const uint32_t extentSize = disc_internal::readU32Le(rec + 10);
            const uint8_t flags = rec[25];
            const uint8_t nameLen = rec[32];

            if (33u + nameLen <= recLen && nameLen > 0) {
                const bool isSpecialDot =
                    (nameLen == 1 && (rec[33] == 0x00 || rec[33] == 0x01));
                if (!isSpecialDot) {
                    std::string rawName(reinterpret_cast<const char*>(rec + 33), nameLen);
                    std::string cleanName = normalizeIsoName(rawName);
                    const bool isDir = (flags & 0x02u) != 0;
                    std::string fullName = prefix.empty() ? cleanName : (prefix + "/" + cleanName);
                    files.push_back(DiscFileEntry{
                        fullName,
                        extentLba,
                        extentSize,
                        isDir
                    });
                    if (isDir && extentLba != dirLba && prefix.size() < 128) {
                        parseDirectory(extentLba, extentSize, fullName);
                    }
                }
            }
            offset += recLen;
        }
        return true;
    }
};

DiscReader::DiscReader() : impl_(std::make_unique<Impl>()) {}
DiscReader::~DiscReader() = default;
DiscReader::DiscReader(DiscReader&&) noexcept = default;
DiscReader& DiscReader::operator=(DiscReader&&) noexcept = default;

bool DiscReader::open(const std::string& binPath) {
    close();

    std::ifstream f(binPath, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        return false;
    }
    const std::streamoff fileSizeOff = f.tellg();
    if (fileSizeOff <= 0) {
        return false;
    }
    const uint64_t fileSize = static_cast<uint64_t>(fileSizeOff);

    // Detect raw MODE2/2352 vs plain 2048-byte ISO sector layout.
    uint32_t stride = kRawSectorBytes;
    uint32_t userOff = kMode2UserOffset;
    if (fileSize >= 17ull * kRawSectorBytes) {
        std::array<uint8_t, 24> syncBuf{};
        f.seekg(0, std::ios::beg);
        f.read(reinterpret_cast<char*>(syncBuf.data()), syncBuf.size());
        if (std::memcmp(syncBuf.data(), kMode2Sync.data(), kMode2Sync.size()) == 0) {
            stride = kRawSectorBytes;
            userOff = kMode2UserOffset;
        } else if (fileSize % kUserSectorBytes == 0 && fileSize % kRawSectorBytes != 0) {
            stride = kUserSectorBytes;
            userOff = 0;
        }
    }

    impl_->stream = std::move(f);
    impl_->binPath = binPath;
    impl_->sectorStride = stride;
    impl_->userOffset = userOff;
    impl_->totalSectors = static_cast<uint32_t>(fileSize / stride);
    impl_->open = true;

    // Walk ISO 9660 volume descriptors starting at sector 16 (matching src/GTMENU/cd_dir_read.c).
    uint8_t sec[kUserSectorBytes]{};
    bool foundPvd = false;
    uint32_t rootLba = 0;
    uint32_t rootSize = 0;

    for (uint32_t lba = 16; lba < 64 && lba < impl_->totalSectors; ++lba) {
        if (!impl_->readSector2048Unlocked(lba, sec)) {
            close();
            return false;
        }
        if (std::memcmp(sec + 1, "CD001", 5) != 0) {
            break;
        }
        const uint8_t volType = sec[0];
        if (volType == 255) {
            break;  // Volume Descriptor Set Terminator
        }
        if (volType == 1) {
            // Primary Volume Descriptor
            impl_->volumeId = trimRightSpaces(
                std::string(reinterpret_cast<const char*>(sec + 40), 32));
            rootLba = disc_internal::readU32Le(sec + 156 + 2);
            rootSize = disc_internal::readU32Le(sec + 156 + 10);
            foundPvd = true;
            break;
        }
    }

    if (!foundPvd || rootLba == 0 || rootSize == 0) {
        close();
        return false;
    }

    if (!impl_->parseDirectory(rootLba, rootSize, "")) {
        close();
        return false;
    }

    if (findFile("SCUS_944.88").has_value() || findFile("SCUS_944.55").has_value() ||
        findFile("SCUS_941.94").has_value()) {
        impl_->region = RegionCode::Usa;
    } else if (findFile("SCPS_101.16").has_value() || findFile("SCPS_101.17").has_value() ||
               findFile("SCPS_100.45").has_value()) {
        impl_->region = RegionCode::Japan;
    } else if (findFile("SCES_023.80").has_value() || findFile("SCES_123.80").has_value() ||
               findFile("SCES_009.84").has_value()) {
        impl_->region = RegionCode::Europe;
    } else {
        impl_->region = RegionCode::Unknown;
    }

    // Index GT2.VOL (GTFS) if present on disc.
    if (const auto volEntry = findFile("GT2.VOL"); volEntry.has_value() && volEntry->size >= 64) {
        impl_->volumeBaseLba = volEntry->lba;
        std::vector<uint8_t> hdr;
        if (readBytesAtLba(volEntry->lba, 0, 16, hdr) &&
            std::memcmp(hdr.data(), "GTFS\0\0\0\0", 8) == 0) {
            const uint16_t offsetCount = disc_internal::readU16Le(hdr.data() + 8);
            const uint16_t entryCount = disc_internal::readU16Le(hdr.data() + 10);
            std::vector<uint8_t> offBytes;
            if (offsetCount >= 2 &&
                readBytesAtLba(volEntry->lba, 16, static_cast<uint32_t>(offsetCount) * 4u, offBytes)) {
                std::vector<uint32_t> offsets(offsetCount);
                for (uint16_t i = 0; i < offsetCount; ++i) {
                    offsets[i] = disc_internal::readU32Le(offBytes.data() + static_cast<size_t>(i) * 4u);
                }
                const uint32_t dirOff = offsets[1] & ~2047u;
                std::vector<uint8_t> dirBytes;
                if (entryCount > 0 &&
                    readBytesAtLba(volEntry->lba, dirOff, static_cast<uint32_t>(entryCount) * 32u, dirBytes)) {
                    struct BootEntryRaw {
                        uint32_t offset;
                        uint16_t index;
                        uint8_t flags;
                        std::string name;
                    };
                    std::vector<BootEntryRaw> raw(entryCount);
                    for (uint16_t i = 0; i < entryCount; ++i) {
                        const uint8_t* p = dirBytes.data() + static_cast<size_t>(i) * 32u;
                        raw[i].offset = disc_internal::readU32Le(p + 0);
                        raw[i].index = disc_internal::readU16Le(p + 4);
                        raw[i].flags = p[6];
                        const char* np = reinterpret_cast<const char*>(p + 7);
                        size_t nlen = 0;
                        while (nlen < 25 && np[nlen] != '\0') ++nlen;
                        raw[i].name.assign(np, nlen);
                    }
                    auto walk = [&](auto& self, size_t startIdx, const std::string& prefix) -> size_t {
                        size_t i = startIdx;
                        while (i < raw.size()) {
                            const auto& e = raw[i];
                            if (e.name.empty() && e.index == 0 && e.offset == 0) {
                                ++i;
                                continue;
                            }
                            if (e.name == "..") {
                                return i + 1;
                            }
                            const std::string path = prefix.empty() ? e.name : (prefix + "/" + e.name);
                            if (e.flags & 1u) {
                                if (e.index + 1u < raw.size()) {
                                    self(self, static_cast<size_t>(e.index) + 1u, path);
                                }
                                ++i;
                            } else {
                                if (static_cast<size_t>(e.index) + 1u < offsets.size()) {
                                    const uint32_t bOff = offsets[e.index] & ~2047u;
                                    const uint32_t nOff = offsets[e.index + 1] & ~2047u;
                                    const uint32_t bSize = (nOff >= bOff) ? (nOff - bOff) : 0u;
                                    impl_->volumeFiles.push_back(VolumeFileEntry{path, bOff, bSize});
                                }
                                ++i;
                            }
                        }
                        return i;
                    };
                    walk(walk, 0, "");
                }
            }
        }
    }

    return true;
}

void DiscReader::close() {
    if (impl_->stream.is_open()) {
        impl_->stream.close();
    }
    impl_->binPath.clear();
    impl_->volumeId.clear();
    impl_->region = RegionCode::Unknown;
    impl_->totalSectors = 0;
    impl_->files.clear();
    impl_->volumeBaseLba = 0;
    impl_->volumeFiles.clear();
    impl_->open = false;
}

bool DiscReader::isOpen() const { return impl_->open; }
const std::string& DiscReader::path() const { return impl_->binPath; }
const std::string& DiscReader::volumeId() const { return impl_->volumeId; }
RegionCode DiscReader::region() const { return impl_->region; }
const std::vector<DiscFileEntry>& DiscReader::files() const { return impl_->files; }

std::optional<DiscFileEntry> DiscReader::findFile(std::string_view name) const {
    const std::string target = normalizeIsoName(name);
    for (const auto& entry : impl_->files) {
        if (entry.name == target) {
            return entry;
        }
    }
    // Also allow matching basename if a subdirectory prefix was omitted or included.
    const size_t slash = target.rfind('/');
    const std::string base = (slash != std::string::npos) ? target.substr(slash + 1) : target;
    for (const auto& entry : impl_->files) {
        const size_t eslash = entry.name.rfind('/');
        const std::string ebase =
            (eslash != std::string::npos) ? entry.name.substr(eslash + 1) : entry.name;
        if (ebase == base) {
            return entry;
        }
    }
    return std::nullopt;
}

bool DiscReader::readSector2048(uint32_t lba, uint8_t out2048[kUserSectorBytes]) const {
    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    return impl_->readSector2048Unlocked(lba, out2048);
}

bool DiscReader::readRawSector2352(uint32_t lba, uint8_t out2352[kRawSectorBytes]) const {
    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    if (!impl_->open || lba >= impl_->totalSectors || impl_->sectorStride != kRawSectorBytes) {
        return false;
    }
    const uint64_t bytePos = static_cast<uint64_t>(lba) * kRawSectorBytes;
    impl_->stream.seekg(static_cast<std::streamoff>(bytePos), std::ios::beg);
    if (!impl_->stream) {
        impl_->stream.clear();
        return false;
    }
    impl_->stream.read(reinterpret_cast<char*>(out2352), kRawSectorBytes);
    if (impl_->stream.gcount() != static_cast<std::streamsize>(kRawSectorBytes)) {
        impl_->stream.clear();
        return false;
    }
    return true;
}

bool DiscReader::readBytesAtLba(uint32_t baseLba,
                                uint64_t byteOffset,
                                uint32_t byteSize,
                                std::vector<uint8_t>& outData) const {
    outData.clear();
    if (!impl_->open) {
        return false;
    }
    if (byteSize == 0) {
        return true;
    }

    const uint32_t startLba = baseLba + static_cast<uint32_t>(byteOffset / kUserSectorBytes);
    const uint32_t inSectorOffset = static_cast<uint32_t>(byteOffset % kUserSectorBytes);
    const uint32_t sectorsNeeded =
        (inSectorOffset + byteSize + kUserSectorBytes - 1) / kUserSectorBytes;

    outData.resize(byteSize);
    std::array<uint8_t, kUserSectorBytes> sectorBuf{};
    uint32_t written = 0;

    std::lock_guard<std::mutex> lock(impl_->ioMutex);
    for (uint32_t i = 0; i < sectorsNeeded; ++i) {
        if (!impl_->readSector2048Unlocked(startLba + i, sectorBuf.data())) {
            outData.clear();
            return false;
        }
        const uint32_t srcStart = (i == 0) ? inSectorOffset : 0;
        const uint32_t avail = kUserSectorBytes - srcStart;
        const uint32_t toCopy = std::min(avail, byteSize - written);
        std::memcpy(outData.data() + written, sectorBuf.data() + srcStart, toCopy);
        written += toCopy;
    }
    return true;
}

bool DiscReader::readFile(std::string_view name, std::vector<uint8_t>& outData) const {
    const auto entry = findFile(name);
    if (!entry.has_value() || entry->isDirectory) {
        return false;
    }
    return readBytesAtLba(entry->lba, 0, entry->size, outData);
}

bool DiscReader::openArchive(std::string_view fileName,
                             GtArcHeader& outHeader,
                             uint32_t& outBaseLba) const {
    outHeader = GtArcHeader{};
    outBaseLba = 0;
    const auto entry = findFile(fileName);
    if (!entry.has_value() || entry->isDirectory) {
        return false;
    }
    outBaseLba = entry->lba;

    std::vector<uint8_t> firstSector;
    if (!readBytesAtLba(outBaseLba, 0, kUserSectorBytes, firstSector)) {
        return false;
    }
    if (std::memcmp(firstSector.data(), "@(#)GT-ARC\0\0", 12) != 0) {
        return false;
    }

    outHeader.flags = disc_internal::readU16Le(firstSector.data() + 12);
    outHeader.count = disc_internal::readU16Le(firstSector.data() + 14);
    const uint32_t headerBytes = static_cast<uint32_t>(outHeader.count) * 12u + 16u;

    std::vector<uint8_t> fullHeader;
    if (headerBytes <= kUserSectorBytes) {
        fullHeader = std::move(firstSector);
    } else if (!readBytesAtLba(outBaseLba, 0, headerBytes, fullHeader)) {
        return false;
    }

    outHeader.entries.resize(outHeader.count);
    for (uint16_t i = 0; i < outHeader.count; ++i) {
        const uint8_t* p = fullHeader.data() + 16u + static_cast<size_t>(i) * 12u;
        outHeader.entries[i].offset = disc_internal::readU32Le(p + 0);
        outHeader.entries[i].compSize = disc_internal::readU32Le(p + 4);
        outHeader.entries[i].size = disc_internal::readU32Le(p + 8);
    }
    return true;
}

bool DiscReader::readArchiveEntry(uint32_t baseLba,
                                  const GtArcHeader& header,
                                  uint32_t index,
                                  std::vector<uint8_t>& outData) const {
    outData.clear();
    if (index >= header.entries.size()) {
        return false;
    }
    const GtArcEntry& e = header.entries[index];
    if (e.size == 0) {
        return true;
    }

    if (!header.isCompressed()) {
        const uint32_t entryLba = baseLba + (e.offset / kUserSectorBytes);
        return readBytesAtLba(entryLba, e.offset % kUserSectorBytes, e.size, outData);
    }

    std::vector<uint8_t> compressed;
    const uint32_t readLen = (e.compSize > 0) ? e.compSize : e.size;
    if (!readBytesAtLba(baseLba, e.offset, readLen, compressed)) {
        return false;
    }
    return decompressLz77Stream(compressed, e.size, outData);
}

bool DiscReader::hasVolume() const {
    return impl_->open && impl_->volumeBaseLba != 0 && !impl_->volumeFiles.empty();
}

uint32_t DiscReader::volumeBaseLba() const {
    return impl_->volumeBaseLba;
}

bool DiscReader::hasVolumeFile(std::string_view volPath) const {
    while (!volPath.empty() && volPath.front() == '/') volPath.remove_prefix(1);
    for (const auto& f : impl_->volumeFiles) {
        if (f.path == volPath) return true;
    }
    return false;
}

std::vector<std::string> DiscReader::listVolumeDir(std::string_view dirPrefix) const {
    while (!dirPrefix.empty() && dirPrefix.front() == '/') dirPrefix.remove_prefix(1);
    while (!dirPrefix.empty() && dirPrefix.back() == '/') dirPrefix.remove_suffix(1);
    std::string pfx = dirPrefix.empty() ? std::string() : (std::string(dirPrefix) + "/");
    std::vector<std::string> out;
    for (const auto& f : impl_->volumeFiles) {
        if (pfx.empty() || f.path.rfind(pfx, 0) == 0) {
            out.push_back(f.path);
        }
    }
    return out;
}

bool DiscReader::readVolumeFile(std::string_view volPath, std::vector<uint8_t>& outData) const {
    outData.clear();
    if (!hasVolume()) return false;
    while (!volPath.empty() && volPath.front() == '/') volPath.remove_prefix(1);
    for (const auto& f : impl_->volumeFiles) {
        if (f.path == volPath) {
            return readBytesAtLba(impl_->volumeBaseLba, f.byteOffset, f.byteSize, outData);
        }
    }
    return false;
}

bool DiscReader::readVolumeFileGz(std::string_view volPath, std::vector<uint8_t>& outData) const {
    std::vector<uint8_t> raw;
    if (!readVolumeFile(volPath, raw)) {
        return false;
    }
    if (raw.size() >= 3 && raw[0] == 0x1Fu && raw[1] == 0x8Bu && raw[2] == 0x08u) {
        return decompressGzip(raw, outData);
    }
    if (raw.size() >= 16 && std::memcmp(raw.data(), "@(#)GT-ZIP", 10) == 0) {
        return decompressGtZip(raw, outData);
    }
    outData = std::move(raw);
    return true;
}

bool DiscReader::extractBootSplash(RgbaTexture& outSplash) const {
    outSplash = RgbaTexture{};
    if (!isOpen()) {
        return false;
    }
    if (hasVolume()) {
        static constexpr const char* kSplashCandidates[] = {
            "arcade/title_gtmode_us.tim.gz",
            "arcade/title_gtmode.tim.gz",
            "arcade/title_arcade_us.tim.gz",
            "arcade/title_arcade.tim.gz",
            "arcade/title_gtmode_jp.tim.gz",
            "arcade/title_arcade_jp.tim.gz"
        };
        for (const char* path : kSplashCandidates) {
            std::vector<uint8_t> timBytes;
            if (!readVolumeFileGz(path, timBytes)) {
                continue;
            }
            RgbaTexture raw;
            if (!decodeTimToRgba(timBytes, raw, 0) || !raw.valid()) {
                continue;
            }
            // Resample 352x480 PS1 interlaced title screen to 640x480 4:3 display aspect
            const int dstW = 640;
            const int dstH = 480;
            outSplash.width = dstW;
            outSplash.height = dstH;
            outSplash.rgba.resize(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4u);
            for (int y = 0; y < dstH; ++y) {
                const int sy = std::min(raw.height - 1, (y * raw.height) / dstH);
                const uint8_t* srcRow = raw.rgba.data() + static_cast<size_t>(sy) * static_cast<size_t>(raw.width) * 4u;
                uint8_t* dstRow = outSplash.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(dstW) * 4u;
                for (int x = 0; x < dstW; ++x) {
                    const float fx = ((static_cast<float>(x) + 0.5f) / static_cast<float>(dstW)) *
                                     static_cast<float>(raw.width) - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(fx), 0, raw.width - 1);
                    const int x1 = std::clamp(x0 + 1, 0, raw.width - 1);
                    const float t = std::clamp(fx - static_cast<float>(x0), 0.0f, 1.0f);
                    for (int c = 0; c < 3; ++c) {
                        const float v = static_cast<float>(srcRow[x0 * 4 + c]) * (1.0f - t) +
                                        static_cast<float>(srcRow[x1 * 4 + c]) * t;
                        dstRow[x * 4 + c] = static_cast<uint8_t>(std::clamp(v + 0.5f, 0.0f, 255.0f));
                    }
                    dstRow[x * 4 + 3] = 255;
                }
            }
            return outSplash.valid();
        }
        return false;
    }

    return false;
}

bool DiscReader::extractTitleBackdrop(RgbaTexture& outBackdrop) const {
    if (!isOpen()) {
        return false;
    }
    if (hasVolume()) {
        std::vector<uint8_t> topMenuRaw;
        if (readVolumeFile("arcade/arc_topmenu_usa", topMenuRaw) ||
            readVolumeFile("arcade/arc_topmenu", topMenuRaw)) {
            std::vector<RgbaTexture> strips;
            size_t pos = 0;
            while (pos + 18u < topMenuRaw.size() && strips.size() < 4u) {
                if (topMenuRaw[pos] == 0x1Fu && topMenuRaw[pos + 1] == 0x8Bu && topMenuRaw[pos + 2] == 0x08u) {
                    std::vector<uint8_t> dec;
                    if (decompressGzip(std::span<const uint8_t>(topMenuRaw).subspan(pos), dec)) {
                        RgbaTexture strip;
                        if (decodeTimToRgba(dec, strip, 0) && strip.width == 512 && strip.height == 120) {
                            strips.push_back(std::move(strip));
                        }
                    }
                    pos += 3u;
                } else {
                    ++pos;
                }
            }
            if (strips.size() == 4u) {
                outBackdrop.width = 512;
                outBackdrop.height = 480;
                outBackdrop.rgba.resize(512u * 480u * 4u);
                for (size_t s = 0; s < 4u; ++s) {
                    const size_t stripBytes = 512u * 120u * 4u;
                    std::memcpy(outBackdrop.rgba.data() + s * stripBytes, strips[s].rgba.data(), stripBytes);
                }
                for (size_t i = 3; i < outBackdrop.rgba.size(); i += 4) {
                    outBackdrop.rgba[i] = 255;
                }
                return outBackdrop.valid();
            }
        }
        return extractBootSplash(outBackdrop);
    }
    return false;
}

bool DiscReader::extractTitleLogo(RgbaTexture& outLogo) const {
    if (!isOpen()) {
        return false;
    }
    if (hasVolume()) {
        RgbaTexture fullTop;
        if (!extractTitleBackdrop(fullTop) || fullTop.width < 512 || fullTop.height < 260) {
            return false;
        }
        // Crop the official GT2 emblem + "GRAN TURISMO" wordmark from arc_topmenu_usa (x=76..452, y=38..264)
        constexpr int kCropX = 76;
        constexpr int kCropY = 38;
        constexpr int kCropW = 376;
        constexpr int kCropH = 226;
        outLogo.width = kCropW;
        outLogo.height = kCropH;
        outLogo.rgba.assign(static_cast<size_t>(kCropW) * static_cast<size_t>(kCropH) * 4u, 0);
        for (int y = 0; y < kCropH; ++y) {
            const uint8_t* srcRow = fullTop.rgba.data() +
                static_cast<size_t>(kCropY + y) * static_cast<size_t>(fullTop.width) * 4u +
                static_cast<size_t>(kCropX) * 4u;
            uint8_t* dstRow = outLogo.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(kCropW) * 4u;
            for (int x = 0; x < kCropW; ++x) {
                const uint8_t r = srcRow[x * 4 + 0];
                const uint8_t g = srcRow[x * 4 + 1];
                const uint8_t b = srcRow[x * 4 + 2];
                const int maxC = std::max({static_cast<int>(r), static_cast<int>(g), static_cast<int>(b)});
                // Key out dark background streaks while preserving the blue G, red T, silver 2, and white text
                uint8_t a = 255;
                if (maxC < 28) {
                    a = 0;
                } else if (maxC < 64) {
                    a = static_cast<uint8_t>(((maxC - 28) * 255) / 36);
                }
                dstRow[x * 4 + 0] = r;
                dstRow[x * 4 + 1] = g;
                dstRow[x * 4 + 2] = b;
                dstRow[x * 4 + 3] = a;
            }
        }
        return outLogo.valid();
    }
    return false;
}

std::string locateDiscImage(const std::vector<std::string>& extraSearchPaths) {
    std::vector<std::string> candidates;
    candidates.reserve(extraSearchPaths.size() + 8);
    for (const auto& p : extraSearchPaths) {
        if (!p.empty()) {
            candidates.push_back(p);
        }
    }
    candidates.emplace_back("/sdcard/Android/data/com.turismo2vr.app/files/gt2_sim.bin");
    candidates.emplace_back("/sdcard/Android/data/com.turismo2vr.app/files/gt2.bin");
    candidates.emplace_back("/sdcard/Android/data/com.turismo2vr.app/files/gt2_arcade.bin");
    candidates.emplace_back("/sdcard/Turismo2VR/gt2_sim.bin");
    candidates.emplace_back("/sdcard/Turismo2VR/gt2.bin");
    candidates.emplace_back(
        "C:\\Users\\flowp\\gt2\\disc_sim\\Gran Turismo 2 (Simulation Mode) (v1.1).bin");
    candidates.emplace_back(
        "/mnt/c/Users/flowp/gt2/disc_sim/Gran Turismo 2 (Simulation Mode) (v1.1).bin");
    candidates.emplace_back(
        "C:\\Users\\flowp\\gt2\\disc_arcade\\Gran Turismo 2 (USA) (Arcade Mode)\\Gran Turismo 2 (USA) (Arcade Mode).bin");

    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

}  // namespace turismo
