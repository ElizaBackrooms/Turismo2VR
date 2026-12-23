#include "turismo/cockpit.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <mutex>
#include <string>

#include "glb_loader.h"

namespace turismo {

namespace {

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool containsAny(const std::string& haystack, std::initializer_list<const char*> needles) {
    for (const char* n : needles) {
        if (haystack.find(n) != std::string::npos) {
            return true;
        }
    }
    return false;
}

struct InteriorPalette {
    ColorRgba8 dashTop;
    ColorRgba8 dashLower;
    ColorRgba8 doorCard;
    ColorRgba8 pillarHeadliner;
    ColorRgba8 consoleTrim;
    ColorRgba8 floorCarpet;
    ColorRgba8 accent;
    ColorRgba8 metal;
    ColorRgba8 cage;
    float metalEnv = 0.35f;
};

InteriorPalette paletteForArchetype(CockpitArchetype arch, const Vec3& accentRgb) {
    auto toU8 = [](float x) -> uint8_t {
        return static_cast<uint8_t>(std::clamp(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f), 0L, 255L));
    };
    ColorRgba8 carAcc{toU8(accentRgb.x), toU8(accentRgb.y), toU8(accentRgb.z), 255};

    switch (arch) {
        case CockpitArchetype::EuroGt:
            return {
                {46, 38, 34, 255},
                {88, 62, 44, 255},
                {78, 56, 40, 255},
                {58, 54, 50, 255},
                {165, 170, 178, 255},
                {30, 28, 28, 255},
                carAcc,
                {192, 198, 206, 255},
                {160, 165, 172, 255},
                0.45f
            };
        case CockpitArchetype::MuscleClassic:
            return {
                {24, 24, 28, 255},
                {36, 36, 42, 255},
                {32, 32, 38, 255},
                {34, 34, 38, 255},
                {44, 46, 52, 255},
                {22, 22, 25, 255},
                carAcc,
                {218, 222, 228, 255},
                {185, 188, 194, 255},
                0.55f
            };
        case CockpitArchetype::RallyWrc:
            return {
                {24, 25, 29, 255},
                {30, 32, 36, 255},
                {28, 30, 34, 255},
                {34, 36, 42, 255},
                {42, 44, 50, 255},
                {20, 21, 24, 255},
                {240, 196, 28, 255},
                {178, 184, 194, 255},
                {230, 232, 238, 255},
                0.30f
            };
        case CockpitArchetype::RaceLm:
            return {
                {22, 24, 28, 255},
                {28, 31, 36, 255},
                {24, 27, 32, 255},
                {26, 28, 34, 255},
                {34, 37, 44, 255},
                {18, 20, 24, 255},
                carAcc,
                {184, 190, 200, 255},
                {210, 46, 44, 255},
                0.38f
            };
        case CockpitArchetype::ItalianMid:
            return {
                {28, 26, 26, 255},
                {72, 42, 30, 255},
                {64, 38, 28, 255},
                {42, 38, 36, 255},
                {178, 182, 190, 255},
                {22, 20, 20, 255},
                carAcc,
                {210, 214, 222, 255},
                {180, 184, 192, 255},
                0.48f
            };
        case CockpitArchetype::OpenRoadster:
            return {
                {32, 34, 38, 255},
                {46, 44, 42, 255},
                {40, 38, 36, 255},
                {36, 36, 40, 255},
                {160, 166, 174, 255},
                {24, 24, 26, 255},
                carAcc,
                {198, 202, 210, 255},
                {204, 208, 216, 255},
                0.40f
            };
        case CockpitArchetype::JdmCompact:
            return {
                {40, 42, 48, 255},
                {52, 54, 62, 255},
                {44, 46, 54, 255},
                {56, 58, 64, 255},
                {58, 60, 68, 255},
                {28, 30, 34, 255},
                {224, 52, 54, 255},
                {168, 174, 184, 255},
                {185, 190, 198, 255},
                0.28f
            };
        case CockpitArchetype::Jdm90s:
        default:
            return {
                {30, 32, 38, 255},
                {38, 40, 48, 255},
                {34, 36, 44, 255},
                {42, 44, 50, 255},
                {46, 48, 56, 255},
                {22, 24, 28, 255},
                {224, 42, 46, 255},
                {175, 182, 192, 255},
                {195, 200, 208, 255},
                0.35f
            };
    }
}

void addQuad(SubMesh& sm,
             const Vec3& p0,
             const Vec3& p1,
             const Vec3& p2,
             const Vec3& p3,
             ColorRgba8 col,
             float envW = 0.08f,
             Vec2 uv0 = {0, 0},
             Vec2 uv1 = {1, 0},
             Vec2 uv2 = {1, 1},
             Vec2 uv3 = {0, 1}) {
    Vec3 n = (p1 - p0).cross(p2 - p0).normalized();
    if (n.lengthSq() < 1e-6f) n = {0.0f, 1.0f, 0.0f};
    const uint32_t b = static_cast<uint32_t>(sm.vertices.size());
    sm.vertices.push_back(Vertex{p0, n, uv0, col, envW});
    sm.vertices.push_back(Vertex{p1, n, uv1, col, envW});
    sm.vertices.push_back(Vertex{p2, n, uv2, col, envW});
    sm.vertices.push_back(Vertex{p3, n, uv3, col, envW});
    sm.indices.push_back(b + 0); sm.indices.push_back(b + 1); sm.indices.push_back(b + 2);
    sm.indices.push_back(b + 0); sm.indices.push_back(b + 2); sm.indices.push_back(b + 3);
}

// Solid box from 8 corners: bottom [b0..b3] CCW when viewed from above, top [t0..t3] matching above them.
void addHexahedron(SubMesh& sm,
                   const Vec3& b0, const Vec3& b1, const Vec3& b2, const Vec3& b3,
                   const Vec3& t0, const Vec3& t1, const Vec3& t2, const Vec3& t3,
                   ColorRgba8 col,
                   float envW = 0.08f) {
    // Top (+Y)
    addQuad(sm, t0, t1, t2, t3, col, envW);
    // Bottom (-Y)
    addQuad(sm, b3, b2, b1, b0, col, envW);
    // Front (0->1)
    addQuad(sm, b0, b1, t1, t0, col, envW);
    // Right (1->2)
    addQuad(sm, b1, b2, t2, t1, col, envW);
    // Back (2->3)
    addQuad(sm, b2, b3, t3, t2, col, envW);
    // Left (3->0)
    addQuad(sm, b3, b0, t0, t3, col, envW);
}

void addAxisBox(SubMesh& sm, const Vec3& minP, const Vec3& maxP, ColorRgba8 col, float envW = 0.08f) {
    const Vec3 b0{minP.x, minP.y, maxP.z};
    const Vec3 b1{maxP.x, minP.y, maxP.z};
    const Vec3 b2{maxP.x, minP.y, minP.z};
    const Vec3 b3{minP.x, minP.y, minP.z};
    const Vec3 t0{minP.x, maxP.y, maxP.z};
    const Vec3 t1{maxP.x, maxP.y, maxP.z};
    const Vec3 t2{maxP.x, maxP.y, minP.z};
    const Vec3 t3{minP.x, maxP.y, minP.z};
    addHexahedron(sm, b0, b1, b2, b3, t0, t1, t2, t3, col, envW);
}

void addTube(SubMesh& sm, const Vec3& p0, const Vec3& p1, float r0, float r1, int segs, ColorRgba8 col, float envW = 0.16f) {
    const Vec3 d = p1 - p0;
    if (d.lengthSq() < 1e-7f) return;
    const Vec3 zAx = d.normalized();
    const Vec3 up = (std::abs(zAx.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 xAx = up.cross(zAx).normalized();
    const Vec3 yAx = zAx.cross(xAx).normalized();

    const uint32_t base = static_cast<uint32_t>(sm.vertices.size());
    for (int i = 0; i <= segs; ++i) {
        const float a = (2.0f * kPi * static_cast<float>(i)) / static_cast<float>(segs);
        const Vec3 dir = xAx * std::cos(a) + yAx * std::sin(a);
        sm.vertices.push_back(Vertex{p0 + dir * r0, dir, {0, 0}, col, envW});
        sm.vertices.push_back(Vertex{p1 + dir * r1, dir, {1, 0}, col, envW});
    }
    for (int i = 0; i < segs; ++i) {
        const uint32_t i0 = base + static_cast<uint32_t>(i * 2);
        const uint32_t i1 = i0 + 1;
        const uint32_t i2 = i0 + 2;
        const uint32_t i3 = i0 + 3;
        sm.indices.push_back(i0); sm.indices.push_back(i2); sm.indices.push_back(i1);
        sm.indices.push_back(i1); sm.indices.push_back(i2); sm.indices.push_back(i3);
    }
}

constexpr float kGlbNormHalfW = 0.75f;
constexpr float kGlbNormFloorY = 0.24f;
constexpr float kGlbNormRoofY = 1.24f;
constexpr float kGlbNormCowlZ = -0.50f;
constexpr float kGlbNormRearZ = 0.95f;

struct GlbNormMapping {
    float floorY = kGlbNormFloorY;
    float cowlZ = kGlbNormCowlZ;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
    float scaleZ = 1.0f;
    float signX = 1.0f;

    Vec3 mapPoint(const Vec3& p) const {
        return {
            p.x * scaleX * signX,
            floorY + (p.y - kGlbNormFloorY) * scaleY,
            cowlZ + (p.z - kGlbNormCowlZ) * scaleZ
        };
    }

    Vec3 mapNormal(const Vec3& n) const {
        Vec3 out{
            (n.x * signX) / scaleX,
            n.y / scaleY,
            n.z / scaleZ
        };
        return (out.lengthSq() > 1e-8f) ? out.normalized() : Vec3{0.0f, 1.0f, 0.0f};
    }
};

GlbNormMapping makeGlbNormMapping(const Aabb& bodyBounds,
                                 const Aabb& cabinBounds,
                                 float cowlZ,
                                 float eyeY,
                                 float eyeZ,
                                 bool isRightHandDrive) {
    const float cabHalfW = std::clamp(cabinBounds.size().x * 0.5f, 0.64f, 0.86f);
    const float floorY = std::max(bodyBounds.min.y + 0.13f, 0.23f);
    const float roofY = std::max(bodyBounds.max.y - 0.02f, eyeY + 0.18f);
    const float rearZ = std::max(eyeZ + 0.45f, cabinBounds.max.z);

    GlbNormMapping m{};
    m.floorY = floorY;
    m.cowlZ = cowlZ;
    m.scaleX = cabHalfW / kGlbNormHalfW;
    m.scaleY = std::max(0.55f, (roofY - floorY) / (kGlbNormRoofY - kGlbNormFloorY));
    m.scaleZ = std::max(0.65f, (rearZ - cowlZ) / (kGlbNormRearZ - kGlbNormCowlZ));
    m.signX = isRightHandDrive ? -1.0f : 1.0f;
    return m;
}

Vec3 mapGlbNormPoint(const GlbNormMapping& m, const Vec3& normPt) {
    return m.mapPoint(normPt);
}

const SubMesh* getCachedArchetypeCockpitGlb(CockpitArchetype archetype) {
    static std::mutex s_mtx;
    static std::array<bool, 8> s_attempted{};
    static std::array<bool, 8> s_loaded{};
    static std::array<SubMesh, 8> s_meshes{};

    const size_t idx = std::min<size_t>(static_cast<size_t>(archetype), s_meshes.size() - 1);
    std::lock_guard<std::mutex> lock(s_mtx);
    if (!s_attempted[idx]) {
        s_attempted[idx] = true;
        SubMesh loaded;
        if (render_internal::loadGlbAsset(cockpitGlbAssetPath(archetype), loaded) &&
            !loaded.vertices.empty() && !loaded.indices.empty()) {
            s_meshes[idx] = std::move(loaded);
            s_loaded[idx] = true;
        }
    }
    return s_loaded[idx] ? &s_meshes[idx] : nullptr;
}

}  // namespace

CockpitArchetype classifyCarCockpitArchetype(const CarSpecInfo& spec) {
    const std::string nameL = toLowerCopy(spec.name);
    const std::string makerL = toLowerCopy(spec.maker);

    if (containsAny(nameL, {"rally", "wrc", "escudo", "pikes", "dirt", "stratos", "delta", "205 turbo", "rs200", "quattro"})) {
        return CockpitArchetype::RallyWrc;
    }
    if (containsAny(nameL, {" lm", "[r]", "race", "gt500", "gt300", "gt1", "castrol", "pennzoil", "calsonic",
                            "unisia", "stp", "mobil", "raybrig", "takata", "zexel", "kure", "bp ", "cerumo",
                            "denso", "esso", "arta", "taisan", "vector", "speed 12", "venturi", "espace f1",
                            "gt-one", "r390", "787b", "falken", "mine's", "mines", "mugen", "nismo", "trd",
                            "spoon", "cusco"}) ||
        spec.downforceFront >= 0.35f || spec.powerHp >= 520) {
        return CockpitArchetype::RaceLm;
    }
    if (containsAny(nameL, {"roadster", "spider", "spyder", "cabrio", "convertible", "barchetta", "miata",
                            "mx-5", "eunos", "s2000", "beat", "cappuccino", "elise", "mgf", "z3", "slk",
                            "boxster", "cobra", "rt/10", "griffith", "chimaera"})) {
        return CockpitArchetype::OpenRoadster;
    }
    if (containsAny(makerL, {"alfa", "fiat", "lancia", "ferrari", "lamborghini", "maserati", "pagani", "de tomaso"}) ||
        containsAny(nameL, {"nsx", "esprit", "xj220", "gt40", "mclaren", "pantera", "diablo", "countach", "f40", "f50"})) {
        return CockpitArchetype::ItalianMid;
    }
    if (containsAny(makerL, {"ford", "chevrolet", "dodge", "plymouth", "shelby", "mercury", "pontiac", "oldsmobile", "buick", "amc"}) ||
        containsAny(nameL, {"'6", "'7", "corvette", "camaro", "mustang", "charger", "challenger", "cuda", "chevelle", "viper"})) {
        return CockpitArchetype::MuscleClassic;
    }
    if (containsAny(makerL, {"bmw", "mercedes", "audi", "opel", "volkswagen", "ruf", "porsche",
                             "peugeot", "renault", "citroen", "tvr", "lotus", "aston", "jaguar", "mg", "mini",
                             "vauxhall", "lister", "triumph", "volvo", "saab"})) {
        return CockpitArchetype::EuroGt;
    }
    if (containsAny(nameL, {"vitz", "yaris", "march", "micra", "civic", "cr-x", "crx", "del sol", "city",
                            "fit", "jazz", "starlet", "levin", "trueno", "ae86", "ae111", "demio", "familia",
                            "mirage", "colt", "alto", "works", "mira", "move", "vivio", "wagon r", "az-1",
                            "cube", "swift", "cultus", "primera", "sunny", "pulsar"}) ||
        (spec.powerHp > 0 && spec.powerHp <= 175 && spec.massKg > 0 && spec.massKg <= 1120)) {
        return CockpitArchetype::JdmCompact;
    }
    return CockpitArchetype::Jdm90s;
}

const char* cockpitGlbAssetPath(CockpitArchetype archetype) {
    switch (archetype) {
        case CockpitArchetype::JdmCompact:    return "cockpit/cockpit_jdm_compact.glb";
        case CockpitArchetype::EuroGt:        return "cockpit/cockpit_euro_gt.glb";
        case CockpitArchetype::MuscleClassic: return "cockpit/cockpit_muscle_classic.glb";
        case CockpitArchetype::RallyWrc:      return "cockpit/cockpit_rally_wrc.glb";
        case CockpitArchetype::RaceLm:        return "cockpit/cockpit_race_lm.glb";
        case CockpitArchetype::ItalianMid:    return "cockpit/cockpit_italian_mid.glb";
        case CockpitArchetype::OpenRoadster:  return "cockpit/cockpit_open_roadster.glb";
        case CockpitArchetype::Jdm90s:
        default:                              return "cockpit/cockpit_jdm_90s.glb";
    }
}

int cockpitWheelArchetypeIndex(CockpitArchetype archetype) {
    switch (archetype) {
        case CockpitArchetype::EuroGt:
        case CockpitArchetype::ItalianMid:    return 1;  // wheel_euro_gt.glb
        case CockpitArchetype::MuscleClassic: return 2;  // wheel_muscle_classic.glb
        case CockpitArchetype::RallyWrc:      return 3;  // wheel_rally_wrc.glb
        case CockpitArchetype::RaceLm:        return 4;  // wheel_race_lm.glb
        case CockpitArchetype::Jdm90s:
        case CockpitArchetype::JdmCompact:
        case CockpitArchetype::OpenRoadster:
        default:                              return 0;  // wheel_jdm_sport.glb
    }
}

bool isCarRightHandDrive(const CarSpecInfo& spec) {
    const std::string makerL = toLowerCopy(spec.maker);
    if (containsAny(makerL, {"acura", "lexus", "infiniti"})) {
        return false;
    }
    return containsAny(makerL, {"mazda", "nissan", "toyota", "honda", "subaru", "mitsubishi", "suzuki", "daihatsu",
                                "tommykaira", "mine's", "mines", "spoon", "mugen", "nismo", "trd",
                                "tvr", "lotus", "aston", "jaguar", "mg", "mini", "vauxhall",
                                "lister", "triumph", "mclaren"});
}

CockpitConfig buildCockpitConfig(const CarModel& car) {
    CockpitConfig cfg{};
    cfg.archetype = classifyCarCockpitArchetype(car.spec);
    cfg.isRightHandDrive = isCarRightHandDrive(car.spec);
    cfg.hasRollCage = (cfg.archetype == CockpitArchetype::RallyWrc || cfg.archetype == CockpitArchetype::RaceLm);
    cfg.hasSequentialShifter = cfg.hasRollCage;
    cfg.hasGatedShifter = (cfg.archetype == CockpitArchetype::ItalianMid);
    cfg.useGtLeatherSeat = (cfg.archetype == CockpitArchetype::EuroGt ||
                            cfg.archetype == CockpitArchetype::MuscleClassic ||
                            cfg.archetype == CockpitArchetype::OpenRoadster);
    cfg.isOpenRoadster = (cfg.archetype == CockpitArchetype::OpenRoadster);

    const Aabb b = car.bodyBounds.valid()
                       ? car.bodyBounds
                       : Aabb{{-0.90f, 0.12f, -2.15f}, {0.90f, 1.22f, 2.15f}};
    const Vec3 sz = b.size();
    const float halfW = std::max(0.70f, sz.x * 0.5f);

    Aabb hood = car.hoodBounds;
    if (!hood.valid()) {
        hood.min = {-halfW * 0.86f, b.min.y + 0.18f, b.min.z};
        hood.max = {halfW * 0.86f, b.min.y + sz.y * 0.60f, b.min.z + sz.z * 0.34f};
    }
    Aabb cabin = car.cabinBounds;
    if (!cabin.valid()) {
        cabin.min = {-halfW * 0.80f, b.min.y + 0.34f, hood.max.z - 0.05f};
        cabin.max = {halfW * 0.80f, b.max.y, std::max(hood.max.z + 0.90f, b.min.z + sz.z * 0.78f)};
    }
    cfg.hoodBounds = hood;
    cfg.cabinBounds = cabin;

    const float hoodTopY = hood.max.y;
    const float cowlZ = hood.max.z;

    cfg.driverSideX = (cfg.isRightHandDrive ? 1.0f : -1.0f) * std::clamp(halfW * 0.38f, 0.25f, 0.36f);

    const float eyeLoY = hoodTopY + 0.20f;
    const float eyeHiY = std::max(eyeLoY, b.max.y - 0.11f);
    const float eyeY = std::clamp(b.max.y - 0.18f, eyeLoY, eyeHiY);
    const float eyeLoZ = cowlZ + 0.48f;
    const float eyeHiZ = std::max(eyeLoZ, cabin.max.z - 0.18f);
    const float eyeZ = std::clamp(cowlZ + 0.58f, eyeLoZ, eyeHiZ);
    cfg.cockpitEyeLocal = {cfg.driverSideX, eyeY, eyeZ};

    cfg.bumperEyeLocal = {0.0f, std::clamp(b.min.y + sz.y * 0.58f, 0.72f, 0.98f), b.min.z - 0.05f};
    cfg.chaseEyeLocal = {0.0f, std::clamp(b.max.y + 0.75f, 1.80f, 2.25f), b.max.z + 3.40f};
    cfg.driverEyeLocal = cfg.cockpitEyeLocal;

    const GlbNormMapping glbMap = makeGlbNormMapping(b, cabin, cowlZ, eyeY, eyeZ, cfg.isRightHandDrive);

    cfg.steeringWheelHubLocal = mapGlbNormPoint(glbMap, {-0.33f, 0.84f, -0.20f});
    cfg.steeringWheelRadius = 0.165f;
    cfg.steeringWheelTiltRad = (cfg.archetype == CockpitArchetype::MuscleClassic) ? 0.38f : 0.34f;

    cfg.dashClusterLocal = mapGlbNormPoint(glbMap, {-0.33f, 0.89f, -0.42f}) + Vec3{0.0f, 0.0f, 0.006f};
    cfg.dashClusterSizeMeters = {0.27f, 0.12f};
    cfg.dashClusterPitchRad = 0.22f;

    const Vec3 mirrorNorm = cfg.isOpenRoadster
        ? Vec3{0.0f, 1.08f, -0.35f}
        : Vec3{0.0f, 1.205f, -0.355f};
    cfg.mirrorLocal = mapGlbNormPoint(glbMap, mirrorNorm);
    cfg.mirrorScreenCenterLocal = cfg.mirrorLocal;
    cfg.mirrorCharmAnchorLocal = mapGlbNormPoint(glbMap, mirrorNorm + Vec3{0.0f, -0.055f, 0.0f});
    cfg.mirrorSizeMeters = {0.22f, 0.065f};

    const float floorY = std::max(b.min.y + 0.13f, 0.23f);
    cfg.shifterLocal = mapGlbNormPoint(glbMap, {0.0f, 0.56f, -0.14f});
    cfg.switchPanelLocal = mapGlbNormPoint(glbMap, {0.0f, 0.72f, -0.35f});
    cfg.dashPodLocal = mapGlbNormPoint(glbMap, {-0.11f, 0.96f, -0.42f});
    cfg.lapTimerLocal = mapGlbNormPoint(glbMap, {-0.04f, 0.94f, -0.39f});
    cfg.shiftLightLocal = mapGlbNormPoint(glbMap, {-0.33f, 0.975f, -0.39f});
    cfg.dashTrophyLocal = mapGlbNormPoint(glbMap, {0.24f, 0.93f, -0.39f});

    const float seatY = std::max(floorY + 0.01f, eyeY - 0.68f);
    cfg.driverSeatLocal = {cfg.driverSideX, seatY, eyeZ + 0.10f};
    cfg.passengerSeatLocal = {-cfg.driverSideX, seatY, eyeZ + 0.10f};
    cfg.pedalPivotLocal = {cfg.driverSideX, floorY + 0.21f, cowlZ - 0.12f};

    if (!car.spec.paintColors.empty()) {
        const auto& pc = car.spec.paintColors[car.colorIndex % car.spec.paintColors.size()];
        cfg.primaryAccentRgb = {pc.r / 255.0f, pc.g / 255.0f, pc.b / 255.0f};
    }

    return cfg;
}

CockpitMeshBundle buildVehicleCockpitMeshes(const CarModel& car, const CockpitConfig& cfg) {
    CockpitMeshBundle bundle{};
    bundle.shell.textureIndex = -1;
    bundle.glassTrim.textureIndex = -1;
    bundle.mirrorScreen.textureIndex = -1;
    bundle.clusterScreen.textureIndex = -1;
    bundle.throttlePedal.textureIndex = -1;
    bundle.brakePedal.textureIndex = -1;

    const InteriorPalette pal = paletteForArchetype(cfg.archetype, cfg.primaryAccentRgb);
    const Aabb b = car.bodyBounds.valid()
                       ? car.bodyBounds
                       : Aabb{{-0.90f, 0.12f, -2.15f}, {0.90f, 1.22f, 2.15f}};
    const Aabb cab = cfg.cabinBounds.valid()
                         ? cfg.cabinBounds
                         : Aabb{{-0.74f, 0.32f, -0.55f}, {0.74f, 1.24f, 1.15f}};
    const float cabHalfW = std::clamp(cab.size().x * 0.5f, 0.64f, 0.86f);
    const float outerHalfW = std::max(cabHalfW + 0.04f, b.size().x * 0.48f);
    const float floorY = std::max(b.min.y + 0.13f, 0.23f);
    const float sillY = std::max(cfg.hoodBounds.max.y - 0.04f, floorY + 0.34f);
    const float roofY = std::max(b.max.y - 0.02f, cfg.cockpitEyeLocal.y + 0.18f);
    const float cowlZ = cfg.hoodBounds.max.z;
    const float dashBackZ = cfg.dashClusterLocal.z + 0.04f;
    const float dashFrontZ = cowlZ - 0.16f;
    const float rearZ = std::max(cfg.cockpitEyeLocal.z + 0.45f, cab.max.z);
    const float roofFrontZ = cowlZ + 0.14f;
    const float roofBackZ = rearZ - 0.12f;

    SubMesh& s = bundle.shell;
    const float cx = cfg.dashClusterLocal.x;
    const float cy = cfg.dashClusterLocal.y;
    const float cz = cfg.dashClusterLocal.z;

    // Try loading sculpted Blender .glb cockpit interior normalized in:
    //   X in [-0.75, +0.75], Y in [0.24, 1.24], Z in [-0.50, +0.95] (LHD driver at -X)
    // Non-uniformly scale to this car's exact cabin/body bounds, and X-mirror + flip winding for RHD.
    const float clusterX = cx;
    const float clusterY = cy;
    const float clusterZ = cz;
    if (const SubMesh* cachedGlb = getCachedArchetypeCockpitGlb(cfg.archetype)) {
        SubMesh glbShell = *cachedGlb;
        const GlbNormMapping glbMap = makeGlbNormMapping(
            b, cab, cowlZ, cfg.cockpitEyeLocal.y, cfg.cockpitEyeLocal.z, cfg.isRightHandDrive);

        for (Vertex& v : glbShell.vertices) {
            v.pos = glbMap.mapPoint(v.pos);
            v.normal = glbMap.mapNormal(v.normal);
        }
        if (cfg.isRightHandDrive) {
            for (size_t i = 0; i + 2 < glbShell.indices.size(); i += 3) {
                std::swap(glbShell.indices[i + 1], glbShell.indices[i + 2]);
            }
        }
        s = std::move(glbShell);
        s.textureIndex = -1;

        // Always ground the cabin with a solid floor pan, footwell firewall, center tunnel, and lower door sills
        addAxisBox(s, {-cabHalfW, floorY - 0.05f, dashFrontZ}, {cabHalfW, floorY + 0.005f, rearZ}, pal.floorCarpet, 0.04f);
        addAxisBox(s, {-cabHalfW, floorY, dashFrontZ - 0.04f}, {cabHalfW, sillY, dashFrontZ + 0.02f}, pal.dashLower, 0.04f);
        addAxisBox(s, {-0.125f, floorY, dashFrontZ}, {0.125f, floorY + 0.19f, rearZ}, pal.consoleTrim, 0.08f);
        addAxisBox(s, {-cabHalfW - 0.02f, floorY, dashFrontZ}, {-cabHalfW + 0.05f, floorY + 0.22f, rearZ}, pal.doorCard, 0.05f);
        addAxisBox(s, {cabHalfW - 0.05f, floorY, dashFrontZ}, {cabHalfW + 0.02f, floorY + 0.22f, rearZ}, pal.doorCard, 0.05f);
    } else {
        // Fallback procedural shell if sculpted GLB is not present yet.
        // 1. Floor pan + front firewall bulkhead + rear cabin bulkhead (seals cabin completely)
        addAxisBox(s, {-cabHalfW, floorY - 0.05f, dashFrontZ}, {cabHalfW, floorY, rearZ}, pal.floorCarpet, 0.04f);
        addAxisBox(s, {-cabHalfW, floorY, dashFrontZ - 0.04f}, {cabHalfW, sillY + 0.04f, dashFrontZ + 0.02f}, pal.dashLower, 0.04f);
        addAxisBox(s, {-cabHalfW, floorY, rearZ - 0.05f}, {cabHalfW, sillY + 0.18f, rearZ + 0.02f}, pal.pillarHeadliner, 0.04f);

        // 2. Sculpted Full-Width Dashboard & Deep Cowl
        const float dashTopY = cfg.dashClusterLocal.y + 0.06f;
        const float dashBotY = cfg.dashClusterLocal.y - 0.15f;
        addAxisBox(s, {-cabHalfW, dashBotY, dashFrontZ}, {cabHalfW, dashTopY, dashBackZ}, pal.dashTop, 0.06f);
        // Lower knee bolster
        addAxisBox(s, {-cabHalfW, dashBotY - 0.10f, dashFrontZ}, {cabHalfW, dashBotY, dashBackZ - 0.04f}, pal.dashLower, 0.05f);
        // Trim accent strip across passenger & center dash
        addAxisBox(s, {-cabHalfW + 0.03f, dashBotY + 0.04f, dashBackZ - 0.01f},
                   {cabHalfW - 0.03f, dashBotY + 0.065f, dashBackZ + 0.008f}, pal.accent, 0.25f);

        // Driver-side gauge binnacle hood / visor framing clusterScreen
        const float hw = cfg.dashClusterSizeMeters.x * 0.54f;
        const float hh = cfg.dashClusterSizeMeters.y * 0.58f;
        addAxisBox(s, {cx - hw, cy + hh, cz - 0.10f}, {cx + hw, cy + hh + 0.035f, cz + 0.08f}, pal.dashTop, 0.06f);
        addAxisBox(s, {cx - hw - 0.025f, cy - hh, cz - 0.08f}, {cx - hw, cy + hh + 0.03f, cz + 0.06f}, pal.dashTop, 0.06f);
        addAxisBox(s, {cx + hw, cy - hh, cz - 0.08f}, {cx + hw + 0.025f, cy + hh + 0.03f, cz + 0.06f}, pal.dashTop, 0.06f);
        addAxisBox(s, {cx - hw, cy - hh, cz - 0.03f}, {cx + hw, cy + hh, cz - 0.005f}, {16, 18, 22, 255}, 0.04f);

        // 3. Steering Column Shroud & Control Stalks
        const Vec3 colStart{cfg.steeringWheelHubLocal.x, cfg.steeringWheelHubLocal.y - 0.04f, dashBackZ - 0.04f};
        const Vec3 colEnd{cfg.steeringWheelHubLocal.x, cfg.steeringWheelHubLocal.y, cfg.steeringWheelHubLocal.z - 0.03f};
        addTube(s, colStart, colEnd, 0.044f, 0.036f, 12, pal.dashLower, 0.10f);
        const Vec3 stalkBase{cfg.steeringWheelHubLocal.x, cfg.steeringWheelHubLocal.y - 0.005f, cfg.steeringWheelHubLocal.z - 0.055f};
        addTube(s, stalkBase + Vec3{-0.03f, 0.0f, 0.0f}, stalkBase + Vec3{-0.115f, 0.022f, 0.015f}, 0.007f, 0.006f, 8, pal.dashTop, 0.12f);
        addTube(s, stalkBase + Vec3{0.03f, 0.0f, 0.0f}, stalkBase + Vec3{0.115f, 0.022f, 0.015f}, 0.007f, 0.006f, 8, pal.dashTop, 0.12f);

        // 4. Center Transmission Tunnel & Console
        const float tunW = 0.125f;
        const float tunTopY = floorY + 0.21f;
        addAxisBox(s, {-tunW, floorY, dashFrontZ}, {tunW, tunTopY, rearZ}, pal.consoleTrim, 0.08f);
        addHexahedron(s,
                      {-0.12f, tunTopY, dashBackZ + 0.08f}, {0.12f, tunTopY, dashBackZ + 0.08f},
                      {0.12f, tunTopY, dashFrontZ + 0.05f}, {-0.12f, tunTopY, dashFrontZ + 0.05f},
                      {-0.12f, dashTopY - 0.02f, dashBackZ + 0.01f}, {0.12f, dashTopY - 0.02f, dashBackZ + 0.01f},
                      {0.12f, dashTopY - 0.02f, dashFrontZ + 0.02f}, {-0.12f, dashTopY - 0.02f, dashFrontZ + 0.02f},
                      pal.dashLower, 0.08f);

        // 5. Left & Right Door Cards + Armrests + Upper Body-Color Sill + Wing Mirrors
        for (float sx : {-1.0f, 1.0f}) {
            const float xIn = sx * (cabHalfW - 0.04f);
            const float xOut = sx * (outerHalfW);
            const float minX = std::min(xIn, xOut);
            const float maxX = std::max(xIn, xOut);
            addAxisBox(s, {minX, floorY, dashFrontZ}, {maxX, sillY, rearZ}, pal.doorCard, 0.06f);
            addAxisBox(s, {minX, sillY, dashFrontZ}, {maxX, sillY + 0.035f, rearZ}, pal.accent, 0.22f);
            const float armIn = sx * (cabHalfW - 0.095f);
            addAxisBox(s, {std::min(armIn, xIn), floorY + 0.24f, dashBackZ + 0.08f},
                       {std::max(armIn, xIn), floorY + 0.31f, rearZ - 0.25f}, pal.dashTop, 0.06f);

            const float mirX = sx * (outerHalfW + 0.10f);
            const float mirY = sillY + 0.07f;
            const float mirZ = cowlZ + 0.04f;
            addTube(s, {sx * outerHalfW, sillY + 0.03f, mirZ}, {mirX, mirY, mirZ}, 0.018f, 0.016f, 8, pal.dashTop, 0.15f);
            addAxisBox(s, {mirX - 0.07f, mirY - 0.04f, mirZ - 0.04f}, {mirX + 0.07f, mirY + 0.04f, mirZ + 0.04f}, pal.accent, 0.25f);
        }

        // 6. Sloped A-Pillars, B-Pillars, C-Pillars, Windshield Header & Roof Headliner
        for (float sx : {-1.0f, 1.0f}) {
            const Vec3 aBot{sx * (cabHalfW - 0.015f), sillY + 0.02f, cowlZ - 0.04f};
            const Vec3 aTop{sx * (cabHalfW - 0.075f), roofY - 0.02f, roofFrontZ};
            addTube(s, aBot, aTop, 0.032f, 0.028f, 8, pal.pillarHeadliner, 0.06f);

            if (!cfg.isOpenRoadster) {
                const Vec3 bBot{sx * (cabHalfW - 0.015f), sillY + 0.02f, cfg.cockpitEyeLocal.z + 0.14f};
                const Vec3 bTop{sx * (cabHalfW - 0.075f), roofY - 0.02f, cfg.cockpitEyeLocal.z + 0.18f};
                addTube(s, bBot, bTop, 0.034f, 0.030f, 8, pal.pillarHeadliner, 0.06f);

                const Vec3 cBot{sx * (cabHalfW - 0.015f), sillY + 0.02f, rearZ};
                const Vec3 cTop{sx * (cabHalfW - 0.095f), roofY - 0.02f, roofBackZ};
                addTube(s, cBot, cTop, 0.038f, 0.032f, 8, pal.pillarHeadliner, 0.06f);
            }
        }
        if (!cfg.isOpenRoadster) {
            addAxisBox(s, {-cabHalfW + 0.06f, roofY - 0.035f, roofFrontZ}, {cabHalfW - 0.06f, roofY + 0.01f, roofBackZ},
                       pal.pillarHeadliner, 0.05f);
            for (float sx : {-1.0f, 1.0f}) {
                addAxisBox(s, {sx * 0.28f - 0.14f, roofY - 0.075f, roofFrontZ + 0.03f},
                           {sx * 0.28f + 0.14f, roofY - 0.035f, roofFrontZ + 0.13f}, pal.dashLower, 0.05f);
            }
        }
        addAxisBox(s, {-cabHalfW + 0.06f, roofY - 0.055f, roofFrontZ - 0.04f}, {cabHalfW - 0.06f, roofY, roofFrontZ + 0.04f},
                   pal.dashTop, 0.06f);

        // 7. Full Tubular Roll Cage for Rally WRC & Race LM
        if (cfg.hasRollCage) {
            const float rCage = 0.021f;
            for (float sx : {-1.0f, 1.0f}) {
                const float cxSide = sx * (cabHalfW - 0.095f);
                addTube(s, {cxSide, floorY, cowlZ + 0.02f}, {cxSide, sillY + 0.04f, cowlZ + 0.04f}, rCage, rCage, 8, pal.cage, 0.25f);
                addTube(s, {cxSide, sillY + 0.04f, cowlZ + 0.04f}, {cxSide, roofY - 0.06f, roofFrontZ + 0.06f}, rCage, rCage, 8, pal.cage, 0.25f);
                addTube(s, {cxSide, roofY - 0.06f, roofFrontZ + 0.06f}, {cxSide, roofY - 0.06f, rearZ - 0.06f}, rCage, rCage, 8, pal.cage, 0.25f);
                addTube(s, {cxSide, floorY, rearZ - 0.06f}, {cxSide, roofY - 0.06f, rearZ - 0.06f}, rCage, rCage, 8, pal.cage, 0.25f);
                addTube(s, {cxSide, floorY + 0.14f, rearZ - 0.06f}, {cxSide, sillY - 0.04f, cowlZ + 0.04f}, rCage, rCage, 8, pal.cage, 0.25f);
            }
            const float cL = -(cabHalfW - 0.095f);
            const float cR = +(cabHalfW - 0.095f);
            addTube(s, {cL, roofY - 0.06f, roofFrontZ + 0.06f}, {cR, roofY - 0.06f, roofFrontZ + 0.06f}, rCage, rCage, 8, pal.cage, 0.25f);
            addTube(s, {cL, roofY - 0.06f, rearZ - 0.06f}, {cR, roofY - 0.06f, rearZ - 0.06f}, rCage, rCage, 8, pal.cage, 0.25f);
            addTube(s, {cL, roofY - 0.06f, rearZ - 0.06f}, {cR, floorY + 0.06f, rearZ - 0.06f}, rCage * 0.9f, rCage * 0.9f, 8, pal.cage, 0.25f);
        }

        // 8a. Rearview Mirror Housing
        const Vec3 mPos = cfg.mirrorLocal;
        const float mhw = cfg.mirrorSizeMeters.x * 0.5f;
        const float mhh = cfg.mirrorSizeMeters.y * 0.5f;
        addTube(s, {mPos.x, roofY - 0.03f, mPos.z - 0.02f}, {mPos.x, mPos.y + mhh, mPos.z}, 0.010f, 0.009f, 8, pal.dashTop, 0.12f);
        addAxisBox(s, {mPos.x - mhw - 0.012f, mPos.y - mhh - 0.010f, mPos.z - 0.022f},
                   {mPos.x + mhw + 0.012f, mPos.y + mhh + 0.010f, mPos.z + 0.002f}, pal.dashTop, 0.10f);
    }

    // 8b. Live Rearview Mirror Screen Quad (mirrorScreenCenterLocal)
    const Vec3 mPos = cfg.mirrorScreenCenterLocal;
    const float mhw = cfg.mirrorSizeMeters.x * 0.5f;
    const float mhh = cfg.mirrorSizeMeters.y * 0.5f;
    // Live mirror screen faces driver (+Z) with horizontally flipped UVs
    addQuad(bundle.mirrorScreen,
            {mPos.x - mhw, mPos.y - mhh, mPos.z + 0.004f},
            {mPos.x + mhw, mPos.y - mhh, mPos.z + 0.004f},
            {mPos.x + mhw, mPos.y + mhh, mPos.z + 0.004f},
            {mPos.x - mhw, mPos.y + mhh, mPos.z + 0.004f},
            {255, 255, 255, 255}, 0.0f,
            {1.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f});

    // 9. Recessed Instrument Cluster Screen Quad (clusterScreen) tilted toward driver
    const float chw = cfg.dashClusterSizeMeters.x * 0.5f;
    const float chh = cfg.dashClusterSizeMeters.y * 0.5f;
    const float cp = std::cos(cfg.dashClusterPitchRad);
    const float sp = std::sin(cfg.dashClusterPitchRad);
    auto clusterPt = [&](float lx, float ly) -> Vec3 {
        return {clusterX + lx, clusterY + ly * cp, clusterZ - ly * sp};
    };
    addQuad(bundle.clusterScreen,
            clusterPt(-chw, -chh), clusterPt(chw, -chh), clusterPt(chw, chh), clusterPt(-chw, chh),
            {255, 255, 255, 255}, 0.0f,
            {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f});

    // 10. Animated Footwell Pedals (local to pivot at (0,0,0), hanging down -Y and forward -Z)
    addTube(bundle.throttlePedal, {0, 0, 0}, {0, -0.13f, -0.04f}, 0.006f, 0.006f, 6, pal.metal, pal.metalEnv);
    addAxisBox(bundle.throttlePedal, {-0.024f, -0.175f, -0.055f}, {0.024f, -0.095f, -0.035f}, pal.metal, pal.metalEnv);

    addTube(bundle.brakePedal, {0, 0, 0}, {0, -0.12f, -0.04f}, 0.007f, 0.007f, 6, pal.metal, pal.metalEnv);
    addAxisBox(bundle.brakePedal, {-0.038f, -0.155f, -0.055f}, {0.038f, -0.095f, -0.032f}, {38, 40, 44, 255}, 0.12f);

    return bundle;
}

}  // namespace turismo
