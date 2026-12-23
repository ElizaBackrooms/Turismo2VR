#include "turismo/car_loader.h"
#include "disc_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace turismo {

namespace {

std::string makerFromCode(std::string_view code, int8_t dealerCode) {
    if (!code.empty()) {
        switch (code.front()) {
            case 't': return "Toyota";
            case 'n': return "Nissan";
            case 'h': return "Honda";
            case 'm': return "Mitsubishi";
            case 'a': return "Mazda";
            case 's': return "Subaru";
            case 'z': return "Suzuki";
            case 'c': return "Chevrolet";
            case 'd': return "Dodge";
            case 'f': return "Ford";
            case 'v': return "TVR";
            case 'l': return "Aston Martin";
            default: break;
        }
    }
    switch (dealerCode) {
        case 0: return "Toyota";
        case 1: return "Nissan";
        case 2: return "Honda";
        case 3: return "Mazda";
        case 4: return "Mitsubishi";
        case 5: return "Subaru";
        case 6: return "Aston Martin";
        case 7: return "Chevrolet";
        case 8: return "Dodge";
        case 9: return "TVR";
        default: return "Gran Turismo";
    }
}

uint8_t mapDrivetrain(uint8_t carDbDt) {
    // car_db.h: 0=FR, 1=FF, 2=4WD, 3=MR, 4=RR
    // CarSpecInfo: 0=FR/MR, 1=FF, 2=4WD_VCD
    switch (carDbDt) {
        case 1: return 1;
        case 2: return 2;
        default: return 0;
    }
}

void buildTorqueCurve(uint16_t idleRpm,
                      uint16_t torqueRpm,
                      float peakTorqueNm,
                      uint16_t powerRpm,
                      uint16_t powerHp,
                      uint16_t maxRpm,
                      std::vector<std::pair<float, float>>& outCurve) {
    outCurve.clear();
    const float trqRpm = std::max(2500.0f, static_cast<float>(torqueRpm));
    const float pwrRpm = std::max(trqRpm + 500.0f, static_cast<float>(powerRpm));
    const float redMax = std::max(pwrRpm + 800.0f, static_cast<float>(maxRpm));
    const float pwrNm = (static_cast<float>(powerHp) * 7127.0f) / pwrRpm;
    const float peakNm = std::max(peakTorqueNm, pwrNm * 1.05f);

    const std::array<float, 7> rpms = {
        static_cast<float>(idleRpm),
        0.5f * (static_cast<float>(idleRpm) + trqRpm),
        trqRpm * 0.85f,
        trqRpm,
        0.5f * (trqRpm + pwrRpm),
        pwrRpm,
        redMax
    };
    const std::array<float, 7> vals = {
        peakNm * 0.62f,
        peakNm * 0.80f,
        peakNm * 0.94f,
        peakNm,
        0.5f * (peakNm + pwrNm),
        pwrNm,
        pwrNm * 0.82f
    };

    for (size_t i = 0; i < rpms.size(); ++i) {
        outCurve.emplace_back(rpms[i], std::max(30.0f, vals[i]));
    }
}

ColorRgba8 decodeUnlitRgb(uint32_t word, bool isTextured) {
    uint8_t r = static_cast<uint8_t>(word & 0xFFu);
    uint8_t g = static_cast<uint8_t>((word >> 8) & 0xFFu);
    uint8_t b = static_cast<uint8_t>((word >> 16) & 0xFFu);
    if (isTextured) {
        // PS1 modulated texture colors use 0x80 as neutral 1.0x and 0xFF as bright/unmodulated.
        if (!(r == 255 && g == 255 && b == 255)) {
            r = static_cast<uint8_t>(std::min<int>(255, static_cast<int>(r) * 2));
            g = static_cast<uint8_t>(std::min<int>(255, static_cast<int>(g) * 2));
            b = static_cast<uint8_t>(std::min<int>(255, static_cast<int>(b) * 2));
        }
    }
    return {r, g, b, 255};
}

Vec2 decodeCarAtlasUv(uint32_t uvWord, uint16_t subClutHi) {
    const uint32_t u = uvWord & 0xFFu;
    const uint32_t v = (uvWord >> 8) & 0xFFu;
    const uint32_t col = subClutHi & 0x03u;
    const uint32_t row = (subClutHi >> 6) & 0x03u;
    return {
        (static_cast<float>(col * 256u + u) + 0.5f) / 1024.0f,
        (static_cast<float>(row * 256u + v) + 0.5f) / 1024.0f
    };
}

// Builds a procedural GT2 wheel SubMesh matching the car's wheel radius and width:
// rounded tire shoulder, recessed alloy rim barrel, 5 distinct 3D spokes, and lug center hub.
SubMesh buildWheelSubMesh(float radius, float width, int radialSegments) {
    SubMesh mesh;
    mesh.textureIndex = -1;
    const float halfW = std::max(0.06f, width * 0.5f);
    const float treadHalfW = halfW * 0.84f;
    const float barrelInnerHalfW = halfW * 0.64f;
    const float tireR = std::max(0.20f, radius);
    const float shoulderR = tireR * 0.94f;
    const float rimR = tireR * 0.64f;
    const float barrelInnerR = rimR * 0.88f;
    const float hubR = rimR * 0.28f;

    const ColorRgba8 treadCol{26, 28, 32, 255};
    const ColorRgba8 sidewallCol{38, 40, 44, 255};
    const ColorRgba8 barrelCol{125, 130, 140, 255};
    const ColorRgba8 rimCol{202, 208, 218, 255};
    const ColorRgba8 hubCol{72, 76, 86, 255};
    const ColorRgba8 lugCol{220, 224, 232, 255};

    auto pushTri = [&](const Vec3& a, const Vec3& b, const Vec3& c,
                       const Vec3& n, ColorRgba8 col, float envW = 0.0f) {
        const uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
        mesh.vertices.push_back(Vertex{a, n, {0.0f, 0.0f}, col, envW});
        mesh.vertices.push_back(Vertex{b, n, {1.0f, 0.0f}, col, envW});
        mesh.vertices.push_back(Vertex{c, n, {0.5f, 1.0f}, col, envW});
        mesh.indices.push_back(base + 0);
        mesh.indices.push_back(base + 1);
        mesh.indices.push_back(base + 2);
    };

    auto pushQuad = [&](const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3,
                        const Vec3& n, ColorRgba8 col, float envW = 0.0f) {
        pushTri(p0, p1, p2, n, col, envW);
        pushTri(p0, p2, p3, n, col, envW);
    };

    for (int i = 0; i < radialSegments; ++i) {
        const float a0 = (static_cast<float>(i) / radialSegments) * 2.0f * kPi;
        const float a1 = (static_cast<float>(i + 1) / radialSegments) * 2.0f * kPi;
        const float c0 = std::cos(a0), s0 = std::sin(a0);
        const float c1 = std::cos(a1), s1 = std::sin(a1);
        const Vec3 radN = Vec3{0.0f, (c0 + c1) * 0.5f, (s0 + s1) * 0.5f}.normalized();

        // Main tread band
        const Vec3 tL0{-treadHalfW, c0 * tireR, s0 * tireR};
        const Vec3 tL1{-treadHalfW, c1 * tireR, s1 * tireR};
        const Vec3 tR0{ treadHalfW, c0 * tireR, s0 * tireR};
        const Vec3 tR1{ treadHalfW, c1 * tireR, s1 * tireR};
        pushQuad(tL0, tL1, tR1, tR0, radN, treadCol, 0.02f);

        // Rounded tire shoulders
        const Vec3 sL0{-halfW, c0 * shoulderR, s0 * shoulderR};
        const Vec3 sL1{-halfW, c1 * shoulderR, s1 * shoulderR};
        const Vec3 sR0{ halfW, c0 * shoulderR, s0 * shoulderR};
        const Vec3 sR1{ halfW, c1 * shoulderR, s1 * shoulderR};
        const Vec3 shLN = Vec3{-0.55f, radN.y * 0.83f, radN.z * 0.83f}.normalized();
        const Vec3 shRN = Vec3{ 0.55f, radN.y * 0.83f, radN.z * 0.83f}.normalized();
        pushQuad(sL0, sL1, tL1, tL0, shLN, treadCol, 0.03f);
        pushQuad(tR0, tR1, sR1, sR0, shRN, treadCol, 0.03f);

        // Sidewalls
        const Vec3 wL0{-halfW * 0.96f, c0 * rimR, s0 * rimR};
        const Vec3 wL1{-halfW * 0.96f, c1 * rimR, s1 * rimR};
        const Vec3 wR0{ halfW * 0.96f, c0 * rimR, s0 * rimR};
        const Vec3 wR1{ halfW * 0.96f, c1 * rimR, s1 * rimR};
        pushQuad(wL0, wL1, sL1, sL0, {-1.0f, 0.0f, 0.0f}, sidewallCol, 0.04f);
        pushQuad(sR0, sR1, wR1, wR0, { 1.0f, 0.0f, 0.0f}, sidewallCol, 0.04f);

        // Recessed alloy rim barrel lip & inner barrel
        const Vec3 bL0{-barrelInnerHalfW, c0 * barrelInnerR, s0 * barrelInnerR};
        const Vec3 bL1{-barrelInnerHalfW, c1 * barrelInnerR, s1 * barrelInnerR};
        const Vec3 bR0{ barrelInnerHalfW, c0 * barrelInnerR, s0 * barrelInnerR};
        const Vec3 bR1{ barrelInnerHalfW, c1 * barrelInnerR, s1 * barrelInnerR};
        pushQuad(bL0, bL1, wL1, wL0, {-0.5f, -radN.y * 0.86f, -radN.z * 0.86f}, rimCol, 0.30f);
        pushQuad(wR0, wR1, bR1, bR0, { 0.5f, -radN.y * 0.86f, -radN.z * 0.86f}, rimCol, 0.30f);
        pushQuad(bL1, bL0, bR0, bR1, {-radN.x, -radN.y, -radN.z}, barrelCol, 0.18f);

        // Dark recessed backing behind spokes
        pushTri({-barrelInnerHalfW * 0.85f, 0.0f, 0.0f}, bL0, bL1, {-1.0f, 0.0f, 0.0f}, hubCol, 0.08f);
        pushTri({ barrelInnerHalfW * 0.85f, 0.0f, 0.0f}, bR1, bR0, { 1.0f, 0.0f, 0.0f}, hubCol, 0.08f);

        // Lug center hub cap on both faces
        const Vec3 hL0{-halfW * 0.90f, c0 * hubR, s0 * hubR};
        const Vec3 hL1{-halfW * 0.90f, c1 * hubR, s1 * hubR};
        const Vec3 hR0{ halfW * 0.90f, c0 * hubR, s0 * hubR};
        const Vec3 hR1{ halfW * 0.90f, c1 * hubR, s1 * hubR};
        pushTri({-halfW * 0.93f, 0.0f, 0.0f}, hL0, hL1, {-1.0f, 0.0f, 0.0f}, rimCol, 0.35f);
        pushTri({ halfW * 0.93f, 0.0f, 0.0f}, hR1, hR0, { 1.0f, 0.0f, 0.0f}, rimCol, 0.35f);
    }

    // 5 distinct 3D spokes + 5 lug nuts on each face
    const float spokeHalfW = std::max(0.014f, rimR * 0.11f);
    const float lugDist = hubR * 0.62f;
    const float lugSize = std::max(0.006f, hubR * 0.16f);
    for (int k = 0; k < 5; ++k) {
        const float ang = (static_cast<float>(k) / 5.0f) * 2.0f * kPi;
        const Vec3 dir{0.0f, std::cos(ang), std::sin(ang)};
        const Vec3 tan{0.0f, -dir.z, dir.y};

        for (float sx : {-1.0f, 1.0f}) {
            const float xOut = sx * (halfW * 0.89f);
            const float xIn = sx * (barrelInnerHalfW * 0.92f);
            const Vec3 pIn0 = dir * (hubR * 0.85f) - tan * spokeHalfW;
            const Vec3 pIn1 = dir * (hubR * 0.85f) + tan * spokeHalfW;
            const Vec3 pOut0 = dir * (barrelInnerR * 1.02f) - tan * (spokeHalfW * 0.82f);
            const Vec3 pOut1 = dir * (barrelInnerR * 1.02f) + tan * (spokeHalfW * 0.82f);

            const Vec3 faceN{sx, 0.0f, 0.0f};
            if (sx > 0.0f) {
                pushQuad({xOut, pIn0.y, pIn0.z}, {xOut, pOut0.y, pOut0.z},
                         {xOut, pOut1.y, pOut1.z}, {xOut, pIn1.y, pIn1.z}, faceN, rimCol, 0.35f);
                pushQuad({xIn, pIn0.y, pIn0.z}, {xIn, pOut0.y, pOut0.z},
                         {xOut, pOut0.y, pOut0.z}, {xOut, pIn0.y, pIn0.z}, -tan, barrelCol, 0.22f);
                pushQuad({xOut, pIn1.y, pIn1.z}, {xOut, pOut1.y, pOut1.z},
                         {xIn, pOut1.y, pOut1.z}, {xIn, pIn1.y, pIn1.z}, tan, barrelCol, 0.22f);
            } else {
                pushQuad({xOut, pIn1.y, pIn1.z}, {xOut, pOut1.y, pOut1.z},
                         {xOut, pOut0.y, pOut0.z}, {xOut, pIn0.y, pIn0.z}, faceN, rimCol, 0.35f);
                pushQuad({xOut, pIn0.y, pIn0.z}, {xOut, pOut0.y, pOut0.z},
                         {xIn, pOut0.y, pOut0.z}, {xIn, pIn0.y, pIn0.z}, -tan, barrelCol, 0.22f);
                pushQuad({xIn, pIn1.y, pIn1.z}, {xIn, pOut1.y, pOut1.z},
                         {xOut, pOut1.y, pOut1.z}, {xOut, pIn1.y, pIn1.z}, tan, barrelCol, 0.22f);
            }

            // Lug nut highlight
            const Vec3 lc = dir * lugDist;
            const float lx = sx * (halfW * 0.94f);
            const Vec3 l0{lx, lc.y - lugSize, lc.z - lugSize};
            const Vec3 l1{lx, lc.y + lugSize, lc.z - lugSize};
            const Vec3 l2{lx, lc.y + lugSize, lc.z + lugSize};
            const Vec3 l3{lx, lc.y - lugSize, lc.z + lugSize};
            if (sx > 0.0f) {
                pushQuad(l0, l1, l2, l3, faceN, lugCol, 0.45f);
            } else {
                pushQuad(l3, l2, l1, l0, faceN, lugCol, 0.45f);
            }
        }
    }

    return mesh;
}

SubMesh buildShadowSubMesh(const Aabb& bodyBounds) {
    SubMesh sm;
    sm.textureIndex = -1;
    sm.semiTransparent = true;
    const float hx = bodyBounds.valid() ? std::max(0.75f, bodyBounds.size().x * 0.48f) : 0.88f;
    const float minZ = bodyBounds.valid() ? bodyBounds.min.z * 0.96f : -2.1f;
    const float maxZ = bodyBounds.valid() ? bodyBounds.max.z * 0.96f : 2.1f;
    const float y = bodyBounds.valid() ? (bodyBounds.min.y + 0.015f) : 0.015f;
    const ColorRgba8 col{12, 12, 14, 160};
    const Vec3 up{0.0f, 1.0f, 0.0f};
    sm.vertices = {
        {{-hx, y, maxZ}, up, {0.0f, 0.0f}, col, 0.0f},
        {{ hx, y, maxZ}, up, {1.0f, 0.0f}, col, 0.0f},
        {{ hx, y, minZ}, up, {1.0f, 1.0f}, col, 0.0f},
        {{-hx, y, minZ}, up, {0.0f, 1.0f}, col, 0.0f},
    };
    sm.indices = {0, 1, 2, 0, 2, 3};
    return sm;
}

void computeCockpitAndHoodBounds(const std::vector<Vec3>& lod0Verts, CarModel& car) {
    if (lod0Verts.empty()) {
        return;
    }

    Aabb body;
    for (const auto& v : lod0Verts) {
        body.expand(v);
    }
    car.bodyBounds = body;

    const float lenZ = std::max(1.5f, body.size().z);
    const float heightY = std::max(0.8f, body.size().y);
    const float halfW = std::max(0.7f, body.size().x * 0.5f);

    // Front half in OpenXR is [body.min.z, body.min.z + 0.42 * lenZ].
    const float frontZoneEndZ = body.min.z + lenZ * 0.42f;
    float hoodTopY = body.min.y + heightY * 0.60f;
    float maxHoodCandidateY = body.min.y;
    for (const auto& v : lod0Verts) {
        if (v.z <= frontZoneEndZ && v.y < body.min.y + heightY * 0.80f) {
            maxHoodCandidateY = std::max(maxHoodCandidateY, v.y);
        }
    }
    if (maxHoodCandidateY > body.min.y + heightY * 0.40f) {
        const float hoodLo = body.min.y + 0.48f;
        const float hoodHi = std::max(hoodLo, body.max.y - 0.30f);
        hoodTopY = std::clamp(maxHoodCandidateY, hoodLo, hoodHi);
    }

    // Estimate windshield base (cowl) where vertices first rise notably above hoodTopY.
    float cowlZ = body.min.z + lenZ * 0.34f;
    float earliestAboveHood = body.max.z;
    for (const auto& v : lod0Verts) {
        if (v.y > hoodTopY + 0.14f && std::abs(v.x) < halfW * 0.72f) {
            earliestAboveHood = std::min(earliestAboveHood, v.z);
        }
    }
    if (earliestAboveHood < body.min.z + lenZ * 0.60f &&
        earliestAboveHood > body.min.z + lenZ * 0.16f) {
        cowlZ = earliestAboveHood;
    }

    car.hoodBounds.min = {-halfW * 0.86f, body.min.y + 0.18f, body.min.z};
    car.hoodBounds.max = { halfW * 0.86f, hoodTopY, cowlZ};

    // Cabin spans from cowlZ back toward C-pillar (~78% of body length).
    const float cabinBackZ = std::max(cowlZ + 0.90f, body.min.z + lenZ * 0.78f);
    car.cabinBounds.min = {-halfW * 0.80f, body.min.y + 0.34f, cowlZ - 0.05f};
    car.cabinBounds.max = { halfW * 0.80f, body.max.y, cabinBackZ};

    const float eyeX = -std::clamp(halfW * 0.36f, 0.26f, 0.36f);
    const float eyeLoY = hoodTopY + 0.24f;
    const float eyeHiY = std::max(eyeLoY, body.max.y - 0.10f);
    const float eyeY = std::clamp(body.max.y - 0.16f, eyeLoY, eyeHiY);
    const float eyeLoZ = cowlZ + 0.50f;
    const float eyeHiZ = std::max(eyeLoZ, cabinBackZ - 0.20f);
    const float eyeZ = std::clamp(cowlZ + 0.62f, eyeLoZ, eyeHiZ);
    car.driverEyeLocal = {eyeX, eyeY, eyeZ};
    car.steeringWheelLocal = {eyeX, eyeY - 0.21f, eyeZ - 0.38f};
    car.mirrorLocal = {0.0f, body.max.y - 0.08f, cowlZ + 0.16f};
}

std::string decodeGt2FiveCharCode(uint32_t packed) {
    static constexpr char kAlphabet[] = "-0123456789abcdefghijklmnopqrstuvwxyz";
    std::string out(5, '-');
    for (int k = 0; k < 5; ++k) {
        const uint32_t idx = (packed >> (6 * (4 - k))) & 0x3Fu;
        out[static_cast<size_t>(k)] = (idx < 37u) ? kAlphabet[idx] : '-';
    }
    while (!out.empty() && out.back() == '-') {
        // Keep trailing '-' only if it's part of a 5-char code; carobj filenames use full 5 chars.
        break;
    }
    return out;
}

std::string makerFromGt2Code(std::string_view code) {
    if (code.empty()) return "Gran Turismo";
    switch (code.front()) {
        case 'a': return "Mazda";
        case 'b': return "BMW";
        case 'c': return "Chevrolet";
        case 'd': return "Dodge";
        case 'e': return "Alfa Romeo";
        case 'f': return "Ford";
        case 'g': return "Mercedes-Benz";
        case 'h': return "Honda";
        case 'i': return "Vector";
        case 'j': return "Jaguar";
        case 'k': return "Lancia";
        case 'l': return "Lotus";
        case 'm': return "Mitsubishi";
        case 'n': return "Nissan";
        case 'o': return "Opel";
        case 'p': return "RUF";
        case 'q': return "Peugeot";
        case 'r': return "Renault";
        case 's': return "Subaru";
        case 't': return "Toyota";
        case 'u': return "Audi";
        case 'v': return "TVR";
        case 'w': return "Volkswagen";
        case 'x': return "Aston Martin";
        case 'y': return "Plymouth";
        case 'z': return "Suzuki";
        default: return "Gran Turismo";
    }
}

std::string cleanGt2CarName(const uint8_t* bytes, size_t maxLen, std::string_view fallbackCode) {
    // .carinfoa strings have a short binary prefix before the ASCII model name.
    std::string best;
    std::string cur;
    for (size_t i = 0; i < maxLen && bytes[i] != 0; ++i) {
        const uint8_t c = bytes[i];
        if (c >= 0x20u && c <= 0x7Eu) {
            cur.push_back(static_cast<char>(c));
        } else {
            if (cur.size() > best.size()) best = cur;
            cur.clear();
        }
    }
    if (cur.size() > best.size()) best = cur;
    // Trim leading non-alphanumeric prefix artifacts if any
    while (!best.empty() && !std::isalnum(static_cast<unsigned char>(best.front())) && best.front() != '\'') {
        best.erase(best.begin());
    }
    if (best.size() >= 3) return best;
    return std::string(fallbackCode);
}

bool decodeGt2CdpAtlasTexture(std::span<const uint8_t> cdp, uint8_t colorIndex, RgbaTexture& outAtlas) {
    outAtlas = RgbaTexture{};
    constexpr size_t kPixOff = 17312u;
    constexpr size_t kPixBytes = 28672u;  // 256x224 4bpp (128 bytes/row * 224 rows)
    if (cdp.size() < kPixOff + kPixBytes) {
        return false;
    }

    const uint16_t rawColorCount = disc_internal::readU16Le(cdp.data());
    const uint16_t colorCount = std::clamp<uint16_t>(rawColorCount, 1u, 30u);
    const size_t safeColor = static_cast<size_t>(colorIndex % colorCount);
    const size_t clutBase = 32u + safeColor * 576u;
    if (clutBase + 512u > kPixOff) {
        return false;
    }

    outAtlas.width = 1024;
    outAtlas.height = 1024;
    outAtlas.rgba.resize(1024u * 1024u * 4u);

    const uint8_t* clutPtr = cdp.data() + clutBase;
    const uint8_t* pixPtr = cdp.data() + kPixOff;

    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            const uint8_t* subPal = clutPtr + (row * 64 + col * 16) * 2;
            const int baseX = col * 256;
            const int baseY = row * 256;
            for (int y = 0; y < 256; ++y) {
                const int sy = std::min(y, 223);
                const uint8_t* srcRow = pixPtr + static_cast<size_t>(sy) * 128u;
                for (int wx = 0; wx < 128; ++wx) {
                    const uint8_t b = srcRow[wx];
                    const uint16_t w0 = disc_internal::readU16Le(subPal + (b & 0x0Fu) * 2u);
                    const uint16_t w1 = disc_internal::readU16Le(subPal + ((b >> 4) & 0x0Fu) * 2u);
                    const ColorRgba8 c0 = disc_internal::ps1Bgr555ToRgba(w0);
                    const ColorRgba8 c1 = disc_internal::ps1Bgr555ToRgba(w1);
                    const size_t d0 = (static_cast<size_t>(baseY + y) * 1024u +
                                       static_cast<size_t>(baseX + wx * 2)) * 4u;
                    const size_t d1 = d0 + 4u;
                    outAtlas.rgba[d0 + 0] = c0.r;
                    outAtlas.rgba[d0 + 1] = c0.g;
                    outAtlas.rgba[d0 + 2] = c0.b;
                    outAtlas.rgba[d0 + 3] = c0.a;
                    outAtlas.rgba[d1 + 0] = c1.r;
                    outAtlas.rgba[d1 + 1] = c1.g;
                    outAtlas.rgba[d1 + 2] = c1.b;
                    outAtlas.rgba[d1 + 3] = c1.a;
                }
            }
        }
    }
    return outAtlas.valid();
}

bool isGt2NonCarProp(std::string_view code, std::string_view name) {
    if (name == "Delete" || code == "a26ss" || code == "t002n") {
        return true;
    }
    if (code.rfind("gt", 0) == 0) {
        return true;
    }
    return false;
}

bool enumerateGt2Cars(const DiscReader& disc, std::vector<CarSpecInfo>& outCars) {
    outCars.clear();
    std::vector<uint8_t> info;
    if (!disc.readVolumeFile(".carinfoa", info) &&
        !disc.readVolumeFile(".carinfoe", info) &&
        !disc.readVolumeFile(".carinfoj", info)) {
        return false;
    }
    if (info.size() < 8u || std::memcmp(info.data(), "CAR\0", 4) != 0) {
        return false;
    }
    const uint32_t count = disc_internal::readU32Le(info.data() + 4u);
    uint16_t nextId = 0;
    for (uint32_t i = 0; i < count && 8u + static_cast<size_t>(i) * 8u + 8u <= info.size(); ++i) {
        const uint8_t* ep = info.data() + 8u + static_cast<size_t>(i) * 8u;
        const uint32_t packed = disc_internal::readU32Le(ep + 0);
        const uint16_t strOff = disc_internal::readU16Le(ep + 4);
        const uint16_t flags = disc_internal::readU16Le(ep + 6);
        const std::string code = decodeGt2FiveCharCode(packed);
        if (!disc.hasVolumeFile("carobj/" + code + ".cdo.gz")) {
            continue;
        }
        CarSpecInfo spec;
        spec.id = nextId++;
        spec.code = code;
        spec.maker = makerFromGt2Code(code);

        const uint8_t colorCount = static_cast<uint8_t>(std::clamp<uint32_t>(((flags >> 2) & 0x1Fu) + 1u, 1u, 30u));
        spec.numColors = colorCount;
        spec.paintColors.clear();
        if (strOff < info.size()) {
            const size_t nextOff = (i + 1u < count && 8u + static_cast<size_t>(i + 1u) * 8u + 8u <= info.size())
                ? std::min<size_t>(info.size(), disc_internal::readU16Le(ep + 8 + 4))
                : info.size();
            for (uint8_t c = 0; c < colorCount; ++c) {
                const size_t swOff = static_cast<size_t>(strOff) + static_cast<size_t>(c) * 2u;
                if (swOff + 2u <= nextOff) {
                    ColorRgba8 col = disc_internal::ps1Bgr555ToRgba(
                        disc_internal::readU16Le(info.data() + swOff));
                    col.a = 255;
                    spec.paintColors.push_back(col);
                }
            }
            const size_t nameLenOff = static_cast<size_t>(strOff) + static_cast<size_t>(colorCount) * 3u;
            if (nameLenOff + 1u < nextOff) {
                const uint8_t rawLen = info[nameLenOff];
                const size_t avail = nextOff - (nameLenOff + 1u);
                const size_t take = std::min<size_t>(rawLen, avail);
                std::string parsedName;
                parsedName.reserve(take);
                for (size_t k = 0; k < take; ++k) {
                    const uint8_t ch = info[nameLenOff + 1u + k];
                    if (ch == 0u) break;
                    if (ch == 0x7Fu) continue;  // GT2 [R] racing badge control byte
                    if (ch >= 0x20u && ch <= 0x7Eu) {
                        parsedName.push_back(static_cast<char>(ch));
                    }
                }
                if (!parsedName.empty()) {
                    spec.name = std::move(parsedName);
                }
            }
            if (spec.name.empty()) {
                spec.name = cleanGt2CarName(info.data() + strOff, nextOff - strOff, code);
            }
        } else {
            spec.name = code;
        }
        if (spec.paintColors.empty()) {
            spec.paintColors = {
                {210, 32, 32, 255}, {24, 72, 195, 255}, {235, 235, 240, 255},
                {32, 34, 40, 255}, {225, 185, 30, 255}, {32, 130, 68, 255}
            };
        }

        // Derive accurate GT2 manufacturer from parsed car name (falling back to code prefix).
        if (!spec.name.empty() && spec.name != code) {
            static const char* kMultiWordMakers[] = {
                "Alfa Romeo", "Aston Martin", "Land Rover", "Mercedes-Benz", "Tommy kaira"
            };
            bool matched = false;
            for (const char* mw : kMultiWordMakers) {
                const size_t len = std::strlen(mw);
                if (spec.name.size() >= len && spec.name.compare(0, len, mw) == 0) {
                    spec.maker = mw;
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                const size_t sp = spec.name.find(' ');
                std::string first = (sp != std::string::npos) ? spec.name.substr(0, sp) : spec.name;
                if (first == "Mazdaspeed" || first == "Eunos") first = "Mazda";
                else if (first == "Mercedes") first = "Mercedes-Benz";
                else if (first == "Spoon" || first == "Mugen") first = "Honda";
                else if (first == "Nismo") first = "Nissan";
                else if (first == "TRD" || first == "Tom's") first = "Toyota";
                else if (!first.empty() && !std::isalpha(static_cast<unsigned char>(first[0]))) first = "Other";
                if (!first.empty()) spec.maker = std::move(first);
            }
        }

        spec.isTrophyProp = isGt2NonCarProp(code, spec.name);
        const bool isRacing = (!code.empty() && (code.back() == 'r' || code.back() == 's'));
        spec.massKg = isRacing ? 1050 : 1240;
        spec.powerHp = isRacing ? 480 : 280;
        spec.torqueNm = isRacing ? 510 : 340;
        spec.idleRpm = 950;
        spec.redlineRpm = isRacing ? 8200 : 7500;
        spec.maxRpm = isRacing ? 9000 : 8200;
        spec.gearCount = isRacing ? 6 : 5;
        spec.turboBoostBar = isRacing ? 1.35f : 0.85f;
        spec.drivetrain = (code.front() == 's' || code.front() == 'm') ? 2 : 0;
        spec.frontTorqueSplit = (spec.drivetrain == 2) ? 0.35f : 0.0f;
        buildTorqueCurve(spec.idleRpm, 5200, static_cast<float>(spec.torqueNm),
                         6800, spec.powerHp, spec.maxRpm, spec.torqueCurve);
        outCars.push_back(std::move(spec));
    }
    return !outCars.empty();
}

}  // namespace

bool CarLoader::enumerateCars(const DiscReader& disc, std::vector<CarSpecInfo>& outCars) const {
    outCars.clear();
    if (!disc.isOpen()) {
        return false;
    }
    if (disc.hasVolume()) {
        return enumerateGt2Cars(disc, outCars);
    }

    return false;
}

bool CarLoader::loadCarTexture(const DiscReader& disc,
                               uint16_t carId,
                               uint8_t colorIndex,
                               RgbaTexture& outTex,
                               bool racingMod) const {
    outTex = RgbaTexture{};
    if (!disc.isOpen()) {
        return false;
    }
    if (disc.hasVolume()) {
        std::vector<CarSpecInfo> cars;
        if (!enumerateGt2Cars(disc, cars) || carId >= cars.size()) return false;
        std::vector<uint8_t> cdp;
        if (!disc.readVolumeFileGz("carobj/" + cars[carId].code + ".cdp.gz", cdp)) return false;
        return decodeGt2CdpAtlasTexture(cdp, colorIndex, outTex);
    }

    return false;
}

bool CarLoader::loadCar(const DiscReader& disc,
                        uint16_t carId,
                        uint8_t colorIndex,
                        CarModel& outCar,
                        bool racingMod) const {
    outCar = CarModel{};
    if (!disc.isOpen()) {
        return false;
    }
    if (disc.hasVolume()) {
        std::vector<CarSpecInfo> cars;
        if (!enumerateGt2Cars(disc, cars) || carId >= cars.size()) return false;
        outCar.carId = carId;
        outCar.colorIndex = colorIndex;
        outCar.spec = cars[carId];
        const std::string& code = outCar.spec.code;

        std::vector<uint8_t> cdo, cdp;
        if (!disc.readVolumeFileGz("carobj/" + code + ".cdo.gz", cdo) || cdo.size() < 2240u) {
            return false;
        }
        if (disc.readVolumeFileGz("carobj/" + code + ".cdp.gz", cdp)) {
            if (cdp.size() >= 2u) {
                const uint16_t cdpColors = disc_internal::readU16Le(cdp.data());
                if (cdpColors >= 1u && cdpColors <= 30u) {
                    outCar.spec.numColors = static_cast<uint8_t>(cdpColors);
                }
            }
            RgbaTexture tex;
            if (decodeGt2CdpAtlasTexture(cdp, colorIndex, tex)) {
                outCar.textures.push_back(std::move(tex));
            }
        }

        // Read wheel dimensions (cdo + 24..31) and 4 wheel offsets (cdo + 32..63) in Q12 meters
        const float rawFrontR = static_cast<float>(disc_internal::readU16Le(cdo.data() + 24u)) / kQ12Scale;
        const float rawFrontW = static_cast<float>(disc_internal::readU16Le(cdo.data() + 26u)) / kQ12Scale;
        const float rawRearR  = static_cast<float>(disc_internal::readU16Le(cdo.data() + 28u)) / kQ12Scale;
        const float rawRearW  = static_cast<float>(disc_internal::readU16Le(cdo.data() + 30u)) / kQ12Scale;
        const float frontR = (rawFrontR > 0.10f) ? std::clamp(rawFrontR, 0.20f, 0.55f) : 0.31f;
        const float frontW = (rawFrontW > 0.08f) ? std::clamp(rawFrontW, 0.12f, 0.45f) : 0.22f;
        const float rearR  = (rawRearR  > 0.10f) ? std::clamp(rawRearR,  0.20f, 0.55f) : frontR;
        const float rearW  = (rawRearW  > 0.08f) ? std::clamp(rawRearW,  0.12f, 0.45f) : frontW;
        outCar.wheelRadii = {frontR, frontR, rearR, rearR};
        outCar.wheelWidths = {frontW, frontW, rearW, rearW};
        outCar.spec.wheelRadiusF = frontR;
        outCar.spec.wheelRadiusR = rearR;

        std::array<Vec3, 4> rawWheels{};
        for (int w = 0; w < 4; ++w) {
            const size_t wOff = 32u + static_cast<size_t>(w) * 8u;
            const float wy = static_cast<float>(disc_internal::readS16Le(cdo.data() + wOff + 2u)) / kQ12Scale;
            const float wz = static_cast<float>(disc_internal::readS16Le(cdo.data() + wOff + 4u)) / kQ12Scale;
            const float wx = static_cast<float>(disc_internal::readS16Le(cdo.data() + wOff + 6u)) / kQ12Scale;
            rawWheels[static_cast<size_t>(w)] = {wx, wy, wz};
        }
        const float deltaY = outCar.spec.isTrophyProp
            ? 0.0f
            : std::clamp(frontR - rawWheels[0].y, -0.20f, 0.45f);
        for (int w = 0; w < 4; ++w) {
            outCar.wheelOffsets[static_cast<size_t>(w)] = {
                rawWheels[static_cast<size_t>(w)].x,
                rawWheels[static_cast<size_t>(w)].y + deltaY,
                rawWheels[static_cast<size_t>(w)].z
            };
        }

        // Parse LOD table sequentially (resident_car_settings.c: relocate_car_model_and_set_texture_page)
        const uint32_t lodCountRaw = disc_internal::readU32Le(cdo.data() + 2152u);
        const uint32_t lodCount = std::clamp<uint32_t>(lodCountRaw, 1u, 4u);
        size_t cursor = 2156u + static_cast<size_t>(lodCount) * 8u;

        static constexpr std::array<size_t, 8> kPrimSizes = {16, 16, 24, 28, 28, 28, 36, 40};
        static constexpr std::array<float, 4> kLodDist = {0.0f, 28.0f, 65.0f, 110.0f};

        std::vector<Vec3> lod0Verts;
        for (uint32_t lodIdx = 0; lodIdx < lodCount; ++lodIdx) {
            if (cursor + 80u > cdo.size()) {
                break;
            }
            const uint8_t* mh = cdo.data() + cursor;
            const uint16_t nVerts = disc_internal::readU16Le(mh + 0u);
            const uint16_t nNorms = disc_internal::readU16Le(mh + 2u);
            std::array<uint16_t, 8> counts{};
            for (int g = 0; g < 8; ++g) {
                counts[static_cast<size_t>(g)] = disc_internal::readU16Le(mh + 4u + static_cast<size_t>(g) * 2u);
            }
            const uint16_t precision = disc_internal::readU16Le(mh + 76u);
            const float vScale = std::ldexp(1.0f, static_cast<int>(precision) - 28);

            size_t pCur = cursor + 80u;
            const size_t vOff = pCur;
            pCur += static_cast<size_t>(nVerts) * 8u;
            const size_t nOff = pCur;
            pCur += static_cast<size_t>(nNorms) * 4u;
            std::array<size_t, 8> primOffs{};
            for (int g = 0; g < 8; ++g) {
                primOffs[static_cast<size_t>(g)] = pCur;
                pCur += static_cast<size_t>(counts[static_cast<size_t>(g)]) * kPrimSizes[static_cast<size_t>(g)];
            }
            cursor = pCur;
            if (pCur > cdo.size()) {
                break;
            }

            std::vector<Vec3> verts(nVerts);
            Aabb lodBounds;
            for (uint16_t i = 0; i < nVerts; ++i) {
                const uint8_t* vp = cdo.data() + vOff + static_cast<size_t>(i) * 8u;
                verts[i] = {
                    static_cast<float>(disc_internal::readS16Le(vp + 0)) * vScale,
                    static_cast<float>(disc_internal::readS16Le(vp + 2)) * vScale + deltaY,
                    static_cast<float>(disc_internal::readS16Le(vp + 4)) * vScale
                };
                lodBounds.expand(verts[i]);
            }
            if (lodIdx == 0) {
                outCar.bodyBounds = lodBounds;
                lod0Verts = verts;
            }

            std::vector<Vec3> norms(nNorms, {0.0f, 1.0f, 0.0f});
            for (uint16_t i = 0; i < nNorms; ++i) {
                const uint32_t nw = disc_internal::readU32Le(cdo.data() + nOff + static_cast<size_t>(i) * 4u);
                const float nx = static_cast<float>(static_cast<int32_t>(nw << 20) >> 22);
                const float ny = static_cast<float>(static_cast<int32_t>(nw << 10) >> 22);
                const float nz = static_cast<float>(static_cast<int32_t>(nw) >> 22);
                Vec3 n{nx, ny, nz};
                norms[i] = (n.lengthSq() > 1e-4f) ? n.normalized() : Vec3{0.0f, 1.0f, 0.0f};
            }

            SubMesh untexSm;
            untexSm.textureIndex = -1;
            SubMesh texSm;
            texSm.textureIndex = outCar.textures.empty() ? -1 : 0;

            auto decodeGt2TexColor = [](uint32_t colWord) -> ColorRgba8 {
                if (((colWord >> 24) & 1u) != 0u) {
                    return {255, 255, 255, 255};
                }
                return decodeUnlitRgb(colWord, true);
            };
            auto decodeGt2AtlasUv = [](uint8_t u, uint8_t v, uint16_t clut) -> Vec2 {
                const uint32_t col = clut & 0x03u;
                const uint32_t row = (clut >> 6) & 0x03u;
                const uint8_t clampedV = std::min<uint8_t>(v, 223u);
                return {
                    (static_cast<float>(col * 256u + u) + 0.5f) / 1024.0f,
                    (static_cast<float>(row * 256u + clampedV) + 0.5f) / 1024.0f
                };
            };
            auto resolveN = [&](uint32_t nIdx, const Vec3& faceN) -> Vec3 {
                if (nIdx < norms.size() && norms[nIdx].dot(faceN) > 0.05f) {
                    return norms[nIdx];
                }
                return faceN;
            };

            auto pushTri = [&](SubMesh& sm,
                               uint32_t i0, uint32_t i1, uint32_t i2,
                               uint32_t n0i, uint32_t n1i, uint32_t n2i,
                               Vec2 uv0, Vec2 uv1, Vec2 uv2,
                               ColorRgba8 c0, ColorRgba8 c1, ColorRgba8 c2,
                               float envW) {
                if (i0 >= nVerts || i1 >= nVerts || i2 >= nVerts) return;
                const Vec3& p0 = verts[i0];
                const Vec3& p1 = verts[i1];
                const Vec3& p2 = verts[i2];
                Vec3 faceN = (p1 - p0).cross(p2 - p0).normalized();
                if (faceN.lengthSq() < 1e-6f) faceN = {0.0f, 1.0f, 0.0f};
                const uint32_t b = static_cast<uint32_t>(sm.vertices.size());
                sm.vertices.push_back(Vertex{p0, resolveN(n0i, faceN), uv0, c0, envW});
                sm.vertices.push_back(Vertex{p1, resolveN(n1i, faceN), uv1, c1, envW});
                sm.vertices.push_back(Vertex{p2, resolveN(n2i, faceN), uv2, c2, envW});
                sm.indices.push_back(b + 0);
                sm.indices.push_back(b + 1);
                sm.indices.push_back(b + 2);
            };

            auto pushQuad = [&](SubMesh& sm,
                                uint32_t i0, uint32_t i1, uint32_t i2, uint32_t i3,
                                uint32_t n0i, uint32_t n1i, uint32_t n2i, uint32_t n3i,
                                Vec2 uv0, Vec2 uv1, Vec2 uv2, Vec2 uv3,
                                ColorRgba8 c0, ColorRgba8 c1, ColorRgba8 c2, ColorRgba8 c3,
                                float envW) {
                // GT2 quad indices (i0, i1, i2, i3) are perimeter order -> (i0, i1, i3) + (i1, i2, i3)
                pushTri(sm, i0, i1, i3, n0i, n1i, n3i, uv0, uv1, uv3, c0, c1, c3, envW);
                pushTri(sm, i1, i2, i3, n1i, n2i, n3i, uv1, uv2, uv3, c1, c2, c3, envW);
            };

            // Group 0: F3 (untextured flat tri, 16 B)
            for (uint16_t i = 0; i < counts[0]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[0] + static_cast<size_t>(i) * 16u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const ColorRgba8 c = decodeUnlitRgb(disc_internal::readU32Le(p + 12), false);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushTri(untexSm,
                        w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu,
                        (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu,
                        {0, 0}, {0, 0}, {0, 0}, c, c, c, envW);
            }

            // Group 1: F4 (untextured flat quad, 16 B)
            for (uint16_t i = 0; i < counts[1]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[1] + static_cast<size_t>(i) * 16u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const ColorRgba8 c = decodeUnlitRgb(disc_internal::readU32Le(p + 12), false);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushQuad(untexSm,
                         w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu, (w0 >> 24) & 0xFFu,
                         (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu, (w2 >> 19) & 0x1FFu,
                         {0, 0}, {0, 0}, {0, 0}, {0, 0}, c, c, c, c, envW);
            }

            // Group 2: G3 (untextured Gouraud tri, 24 B)
            for (uint16_t i = 0; i < counts[2]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[2] + static_cast<size_t>(i) * 24u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushTri(untexSm,
                        w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu,
                        (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu,
                        {0, 0}, {0, 0}, {0, 0},
                        decodeUnlitRgb(disc_internal::readU32Le(p + 12), false),
                        decodeUnlitRgb(disc_internal::readU32Le(p + 16), false),
                        decodeUnlitRgb(disc_internal::readU32Le(p + 20), false),
                        envW);
            }

            // Group 3: G4 (untextured Gouraud quad, 28 B)
            for (uint16_t i = 0; i < counts[3]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[3] + static_cast<size_t>(i) * 28u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushQuad(untexSm,
                         w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu, (w0 >> 24) & 0xFFu,
                         (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu, (w2 >> 19) & 0x1FFu,
                         {0, 0}, {0, 0}, {0, 0}, {0, 0},
                         decodeUnlitRgb(disc_internal::readU32Le(p + 12), false),
                         decodeUnlitRgb(disc_internal::readU32Le(p + 16), false),
                         decodeUnlitRgb(disc_internal::readU32Le(p + 20), false),
                         decodeUnlitRgb(disc_internal::readU32Le(p + 24), false),
                         envW);
            }

            // Group 4: FT3 (textured flat tri, 28 B)
            for (uint16_t i = 0; i < counts[4]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[4] + static_cast<size_t>(i) * 28u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const ColorRgba8 c = decodeGt2TexColor(disc_internal::readU32Le(p + 12));
                const uint16_t clut = disc_internal::readU16Le(p + 18);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushTri(texSm,
                        w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu,
                        (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu,
                        decodeGt2AtlasUv(p[16], p[17], clut),
                        decodeGt2AtlasUv(p[20], p[21], clut),
                        decodeGt2AtlasUv(p[24], p[25], clut),
                        c, c, c, envW);
            }

            // Group 5: FT4 (textured flat quad, 28 B)
            for (uint16_t i = 0; i < counts[5]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[5] + static_cast<size_t>(i) * 28u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const ColorRgba8 c = decodeGt2TexColor(disc_internal::readU32Le(p + 12));
                const uint16_t clut = disc_internal::readU16Le(p + 18);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushQuad(texSm,
                         w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu, (w0 >> 24) & 0xFFu,
                         (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu, (w2 >> 19) & 0x1FFu,
                         decodeGt2AtlasUv(p[16], p[17], clut),
                         decodeGt2AtlasUv(p[20], p[21], clut),
                         decodeGt2AtlasUv(p[24], p[25], clut),
                         decodeGt2AtlasUv(p[26], p[27], clut),
                         c, c, c, c, envW);
            }

            // Group 6: GT3 (textured Gouraud tri, 36 B)
            for (uint16_t i = 0; i < counts[6]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[6] + static_cast<size_t>(i) * 36u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const uint16_t clut = disc_internal::readU16Le(p + 26);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushTri(texSm,
                        w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu,
                        (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu,
                        decodeGt2AtlasUv(p[24], p[25], clut),
                        decodeGt2AtlasUv(p[28], p[29], clut),
                        decodeGt2AtlasUv(p[32], p[33], clut),
                        decodeGt2TexColor(disc_internal::readU32Le(p + 12)),
                        decodeGt2TexColor(disc_internal::readU32Le(p + 16)),
                        decodeGt2TexColor(disc_internal::readU32Le(p + 20)),
                        envW);
            }

            // Group 7: GT4 (textured Gouraud quad, 40 B)
            for (uint16_t i = 0; i < counts[7]; ++i) {
                const uint8_t* p = cdo.data() + primOffs[7] + static_cast<size_t>(i) * 40u;
                const uint32_t w0 = disc_internal::readU32Le(p + 0);
                const uint32_t w1 = disc_internal::readU32Le(p + 4);
                const uint32_t w2 = disc_internal::readU32Le(p + 8);
                const uint16_t clut = disc_internal::readU16Le(p + 30);
                const float envW = (w1 & 0x80000000u) ? 1.0f : 0.0f;
                pushQuad(texSm,
                         w0 & 0xFFu, (w0 >> 8) & 0xFFu, (w0 >> 16) & 0xFFu, (w0 >> 24) & 0xFFu,
                         (w1 >> 5) & 0x1FFu, (w2 >> 1) & 0x1FFu, (w2 >> 10) & 0x1FFu, (w2 >> 19) & 0x1FFu,
                         decodeGt2AtlasUv(p[28], p[29], clut),
                         decodeGt2AtlasUv(p[32], p[33], clut),
                         decodeGt2AtlasUv(p[36], p[37], clut),
                         decodeGt2AtlasUv(p[38], p[39], clut),
                         decodeGt2TexColor(disc_internal::readU32Le(p + 12)),
                         decodeGt2TexColor(disc_internal::readU32Le(p + 16)),
                         decodeGt2TexColor(disc_internal::readU32Le(p + 20)),
                         decodeGt2TexColor(disc_internal::readU32Le(p + 24)),
                         envW);
            }

            MeshLod lod;
            lod.switchDistanceMeters = kLodDist[std::min<size_t>(lodIdx, kLodDist.size() - 1)];
            lod.bounds = lodBounds;
            if (!texSm.indices.empty()) {
                lod.submeshes.push_back(std::move(texSm));
            }
            if (!untexSm.indices.empty()) {
                lod.submeshes.push_back(std::move(untexSm));
            }
            if (!lod.submeshes.empty()) {
                outCar.bodyLods.push_back(std::move(lod));
            }
        }

        if (!outCar.spec.isTrophyProp) {
            outCar.wheelLods.push_back(buildWheelSubMesh(frontR, frontW, 20));
            outCar.wheelLods.push_back(buildWheelSubMesh(frontR, frontW, 12));
        }
        computeCockpitAndHoodBounds(lod0Verts, outCar);
        if (!outCar.spec.isTrophyProp && outCar.bodyBounds.valid()) {
            const float bodyHalfW = outCar.bodyBounds.size().x * 0.5f;
            const float minOuterX = std::max(0.25f, bodyHalfW - 0.055f);
            const float maxOuterX = bodyHalfW + 0.015f;
            for (int w = 0; w < 4; ++w) {
                const float wheelHalfW = std::max(0.06f, outCar.wheelWidths[static_cast<size_t>(w)] * 0.5f);
                const float signX = (outCar.wheelOffsets[static_cast<size_t>(w)].x >= 0.0f) ? 1.0f : -1.0f;
                const float outerX = std::abs(outCar.wheelOffsets[static_cast<size_t>(w)].x) + wheelHalfW;
                const float clampedOuterX = std::clamp(outerX, minOuterX, maxOuterX);
                outCar.wheelOffsets[static_cast<size_t>(w)].x = signX * std::max(0.15f, clampedOuterX - wheelHalfW);
            }
        }
        outCar.shadowMesh = buildShadowSubMesh(outCar.bodyBounds);
        return !outCar.bodyLods.empty() && !outCar.bodyLods[0].submeshes.empty();
    }
    return false;
}

bool CarLoader::exportObj(const CarModel& car,
                          const std::string& objPath,
                          const std::string& ppmTexPath) {
    if (car.bodyLods.empty() || objPath.empty()) {
        return false;
    }

    std::ofstream obj(objPath);
    if (!obj.is_open()) {
        return false;
    }

    bool wroteTex = false;
    std::string mtlName;
    if (!ppmTexPath.empty() && !car.textures.empty() && car.textures[0].valid()) {
        if (disc_internal::writeRgbaAsPpm(car.textures[0], ppmTexPath)) {
            wroteTex = true;
            const std::filesystem::path objFs(objPath);
            const std::filesystem::path ppmFs(ppmTexPath);
            const std::filesystem::path mtlFs = std::filesystem::path(objPath).replace_extension(".mtl");
            mtlName = mtlFs.filename().string();

            std::ofstream mtl(mtlFs);
            if (mtl.is_open()) {
                mtl << "newmtl car_mat\n"
                    << "Ka 0.2 0.2 0.2\n"
                    << "Kd 1.0 1.0 1.0\n"
                    << "Ks 0.4 0.4 0.4\n"
                    << "Ns 64.0\n"
                    << "map_Kd " << ppmFs.filename().string() << "\n";
            }
            obj << "mtllib " << mtlName << "\n";
        }
    }

    obj << "# Turismo2VR GT2/CAR export: id=" << car.carId << " (" << car.spec.name << ")\n";
    uint32_t vOffset = 1;

    auto writeSubMesh = [&](const std::string& groupName, const SubMesh& sm, const Vec3& offset) {
        if (sm.vertices.empty() || sm.indices.empty()) {
            return;
        }
        obj << "g " << groupName << "\n";
        if (wroteTex && sm.textureIndex >= 0) {
            obj << "usemtl car_mat\n";
        }
        for (const auto& v : sm.vertices) {
            obj << "v " << (v.pos.x + offset.x) << " " << (v.pos.y + offset.y) << " " << (v.pos.z + offset.z) << "\n";
            obj << "vt " << v.uv.x << " " << (1.0f - v.uv.y) << "\n";
            obj << "vn " << v.normal.x << " " << v.normal.y << " " << v.normal.z << "\n";
        }
        for (size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
            const uint32_t a = vOffset + sm.indices[i + 0];
            const uint32_t b = vOffset + sm.indices[i + 1];
            const uint32_t c = vOffset + sm.indices[i + 2];
            obj << "f " << a << "/" << a << "/" << a << " "
                << b << "/" << b << "/" << b << " "
                << c << "/" << c << "/" << c << "\n";
        }
        vOffset += static_cast<uint32_t>(sm.vertices.size());
    };

    for (size_t s = 0; s < car.bodyLods[0].submeshes.size(); ++s) {
        writeSubMesh("body_" + std::to_string(s), car.bodyLods[0].submeshes[s], {});
    }
    if (!car.wheelLods.empty()) {
        for (int w = 0; w < 4; ++w) {
            writeSubMesh("wheel_" + std::to_string(w),
                         car.wheelLods[0],
                         car.wheelOffsets[static_cast<size_t>(w)]);
        }
    }

    return obj.good();
}

}  // namespace turismo
