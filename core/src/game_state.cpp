#include "turismo/game_state.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace turismo {

namespace {

constexpr int kPageSize = 6;
constexpr int kMusicTracksPerPage = 6;
constexpr int kBuiltinDecalMaxIndex = 10;  // 0=None, 1..9=Built-in Liveries, 10=Custom #00..#99
constexpr float kBootSplashDurationSec = 2.5f;
constexpr float kCountdownDurationSec = 3.0f;
constexpr float kControlsHintDurationSec = 6.0f;

// Stores per-session baseline static suspension compression captured at physics_.reset()
// so buildRenderFrame can offset GT2 wheel arches by pure dynamic suspension travel.
std::unordered_map<const GameSession*, std::array<std::array<float, 4>, 16>> g_restWheelComp;

struct PaintPreset {
    const char* name;
    Vec3 rgb;
};

constexpr std::array<PaintPreset, 12> kPaintPresets = {{
    {"Championship Red", {0.85f, 0.12f, 0.12f}},
    {"Bayside Blue", {0.08f, 0.34f, 0.88f}},
    {"Championship White", {0.93f, 0.93f, 0.90f}},
    {"Midnight Purple", {0.26f, 0.10f, 0.42f}},
    {"Sunburst Yellow", {0.95f, 0.78f, 0.08f}},
    {"British Racing Green", {0.06f, 0.34f, 0.16f}},
    {"Gunmetal Grey", {0.30f, 0.32f, 0.35f}},
    {"Sunset Orange", {0.94f, 0.38f, 0.06f}},
    {"Obsidian Black", {0.08f, 0.08f, 0.10f}},
    {"Pearl Cyan", {0.10f, 0.76f, 0.84f}},
    {"Sonic Silver", {0.76f, 0.78f, 0.81f}},
    {"Millennium Jade", {0.46f, 0.54f, 0.46f}}
}};

constexpr std::array<PaintPreset, 8> kInteriorPresets = {{
    {"Charcoal", {0.11f, 0.12f, 0.14f}},
    {"Jet Black", {0.05f, 0.05f, 0.06f}},
    {"Saddle Tan", {0.48f, 0.28f, 0.14f}},
    {"Oxblood", {0.38f, 0.08f, 0.09f}},
    {"Racing Red", {0.85f, 0.16f, 0.16f}},
    {"Cobalt Blue", {0.10f, 0.34f, 0.82f}},
    {"Championship Gold", {0.88f, 0.68f, 0.14f}},
    {"Raw Steel", {0.82f, 0.84f, 0.88f}}
}};

int findInteriorPresetIndex(const Vec3& rgb) {
    int bestIdx = 0;
    float bestDist = 1e9f;
    for (int i = 0; i < static_cast<int>(kInteriorPresets.size()); ++i) {
        const Vec3 d = kInteriorPresets[static_cast<size_t>(i)].rgb - rgb;
        const float dist = d.lengthSq();
        if (dist < bestDist) {
            bestDist = dist;
            bestIdx = i;
        }
    }
    return bestIdx;
}

const char* interiorDashMaterialLabel(InteriorDashMaterial m) {
    switch (m) {
        case InteriorDashMaterial::Stock: return "Stock";
        case InteriorDashMaterial::Leather: return "Leather";
        case InteriorDashMaterial::Alcantara: return "Alcantara";
        case InteriorDashMaterial::CarbonFiber: return "Carbon Fiber";
        case InteriorDashMaterial::BurledWalnut: return "Burled Walnut";
        default: return "Stock";
    }
}

const char* steeringWheelStyleLabel(SteeringWheelStyle s) {
    switch (s) {
        case SteeringWheelStyle::Auto: return "Auto (By Car)";
        case SteeringWheelStyle::JdmSport: return "JDM Sport";
        case SteeringWheelStyle::EuroGt: return "Euro GT";
        case SteeringWheelStyle::MuscleClassic: return "Muscle Classic";
        case SteeringWheelStyle::RallyWrc: return "Rally WRC";
        case SteeringWheelStyle::RaceLm: return "Race LM";
        case SteeringWheelStyle::Gt2Yoke: return "GT2 Yoke";
        default: return "Auto (By Car)";
    }
}

const char* gloveStyleLabel(GloveStyle g) {
    switch (g) {
        case GloveStyle::Gt2Signature: return "GT2 Signature";
        case GloveStyle::CarbonPro: return "FIA Carbon Pro";
        case GloveStyle::HeritageTan: return "Heritage Tan";
        case GloveStyle::TokyoMidnight: return "Tokyo Midnight";
        case GloveStyle::WrcGravel: return "WRC Gravel";
        case GloveStyle::StealthCarbon: return "Stealth Carbon";
        default: return "GT2 Signature";
    }
}

const char* switchPanelStyleLabel(SwitchPanelStyle s) {
    switch (s) {
        case SwitchPanelStyle::Stock: return "Stock";
        case SwitchPanelStyle::CarbonToggle: return "Carbon Toggle";
        case SwitchPanelStyle::WrcBreaker: return "WRC Breaker";
        case SwitchPanelStyle::JdmDinDeck: return "JDM DIN Deck";
        case SwitchPanelStyle::NightMotorsport: return "Night Motorsport";
        default: return "Stock";
    }
}

const char* shifterBaseStyleLabel(ShifterBaseStyle s) {
    switch (s) {
        case ShifterBaseStyle::Auto: return "Auto (By Car)";
        case ShifterBaseStyle::SportBoot: return "Sport Leather Boot";
        case ShifterBaseStyle::ChromeGated: return "Chrome H-Gate";
        case ShifterBaseStyle::WrcSequential: return "WRC Sequential";
        case ShifterBaseStyle::ExposedBillet: return "Exposed Billet";
        default: return "Auto (By Car)";
    }
}

const char* shiftKnobStyleLabel(ShiftKnobStyle k) {
    switch (k) {
        case ShiftKnobStyle::Auto: return "Auto (By Car)";
        case ShiftKnobStyle::TitaniumSphere: return "Titanium Sphere";
        case ShiftKnobStyle::BurntTeardrop: return "Burnt Teardrop";
        case ShiftKnobStyle::ChromeGated: return "Chrome Gated";
        case ShiftKnobStyle::WrcSequential: return "WRC Sequential";
        case ShiftKnobStyle::HeritageWood: return "Heritage Wood";
        case ShiftKnobStyle::BilletPistolGrip: return "Billet Pistol Grip";
        case ShiftKnobStyle::CarbonBall: return "Carbon Ball";
        case ShiftKnobStyle::JdmKatana: return "JDM Katana";
        default: return "Auto (By Car)";
    }
}

const char* seatStyleLabel(SeatStyleOverride s) {
    switch (s) {
        case SeatStyleOverride::Auto: return "Auto (By Car)";
        case SeatStyleOverride::CarbonBucket: return "Carbon Bucket";
        case SeatStyleOverride::GtLeather: return "GT Leather";
        case SeatStyleOverride::ClassicTouring: return "Classic Touring";
        default: return "Auto (By Car)";
    }
}

const char* rollCageModeLabel(RollCageMode m) {
    switch (m) {
        case RollCageMode::Auto: return "Auto (By Car)";
        case RollCageMode::Hidden: return "Street Clean";
        case RollCageMode::FullFia: return "Full FIA";
        default: return "Auto (By Car)";
    }
}

const char* clusterThemeLabel(ClusterTheme t) {
    switch (t) {
        case ClusterTheme::Gt2Amber: return "GT2 Amber";
        case ClusterTheme::TokyoCyan: return "Tokyo Cyan";
        case ClusterTheme::MotorsportRed: return "Motorsport Red";
        case ClusterTheme::PureWhite: return "Pure White";
        case ClusterTheme::IndigloGreen: return "Indiglo Green";
        default: return "GT2 Amber";
    }
}

constexpr int kCockpitCategoryCount = 5;

const char* cockpitCategoryLabel(int cat) {
    switch (cat) {
        case 0: return "All";
        case 1: return "Wheel & Gloves";
        case 2: return "Dash & Trim";
        case 3: return "Charms & Add-Ons";
        case 4: return "Seat & Cage";
        default: return "All";
    }
}

enum class CockpitStudioItem : uint8_t {
    SteeringWheel = 0,
    RacingGloves,
    MirrorCharm,
    DashMaterial,
    DashColor,
    TrimStitch,
    ClusterBacklight,
    SwitchPanel,
    ShifterStyle,
    ShiftKnob,
    SeatStyle,
    SeatColor,
    RollCage,
    RollCageColor,
    TripleGaugePod,
    LapTimer,
    ShiftLight,
    DashTrophy
};

std::vector<CockpitStudioItem> cockpitStudioItemsForCategory(int cat) {
    switch (cat) {
        case 1:
            return {
                CockpitStudioItem::SteeringWheel,
                CockpitStudioItem::RacingGloves,
                CockpitStudioItem::ShifterStyle,
                CockpitStudioItem::ShiftKnob
            };
        case 2:
            return {
                CockpitStudioItem::DashMaterial,
                CockpitStudioItem::DashColor,
                CockpitStudioItem::TrimStitch,
                CockpitStudioItem::ClusterBacklight,
                CockpitStudioItem::SwitchPanel
            };
        case 3:
            return {
                CockpitStudioItem::MirrorCharm,
                CockpitStudioItem::TripleGaugePod,
                CockpitStudioItem::LapTimer,
                CockpitStudioItem::ShiftLight,
                CockpitStudioItem::DashTrophy
            };
        case 4:
            return {
                CockpitStudioItem::SeatStyle,
                CockpitStudioItem::SeatColor,
                CockpitStudioItem::RollCage,
                CockpitStudioItem::RollCageColor
            };
        case 0:
        default:
            return {
                CockpitStudioItem::SteeringWheel,
                CockpitStudioItem::RacingGloves,
                CockpitStudioItem::MirrorCharm,
                CockpitStudioItem::DashMaterial,
                CockpitStudioItem::DashColor,
                CockpitStudioItem::TrimStitch,
                CockpitStudioItem::ClusterBacklight,
                CockpitStudioItem::SwitchPanel,
                CockpitStudioItem::ShifterStyle,
                CockpitStudioItem::ShiftKnob,
                CockpitStudioItem::SeatStyle,
                CockpitStudioItem::SeatColor,
                CockpitStudioItem::RollCage,
                CockpitStudioItem::RollCageColor,
                CockpitStudioItem::TripleGaugePod,
                CockpitStudioItem::LapTimer,
                CockpitStudioItem::ShiftLight,
                CockpitStudioItem::DashTrophy
            };
    }
}

const char* drivetrainLabel(uint8_t dt) {
    switch (dt) {
        case 0: return "FR/MR";
        case 1: return "FF";
        case 2: return "4WD-VCD";
        case 3: return "4WD";
        case 4: return "4WD-ACT";
        default: return "STD";
    }
}

const char* steeringModeLabel(SteeringMode m) {
    switch (m) {
        case SteeringMode::DualBoth: return "Dual (Stick + 6DoF Wheel)";
        case SteeringMode::ThumbstickOnly: return "Thumbstick Only";
        case SteeringMode::VirtualWheelOnly: return "6DoF Virtual Wheel Only";
        default: return "Dual";
    }
}

const char* paintFinishLabel(PaintFinish f) {
    switch (f) {
        case PaintFinish::Stock: return "Stock";
        case PaintFinish::Gloss: return "Gloss";
        case PaintFinish::Metallic: return "Metallic";
        case PaintFinish::Matte: return "Matte";
        case PaintFinish::Pearl: return "Pearl";
        default: return "Metallic";
    }
}

const char* rimStyleLabel(RimStyle r) {
    switch (r) {
        case RimStyle::Stock: return "Stock OEM";
        case RimStyle::Te37_6Spoke: return "Rays TE37";
        case RimStyle::Star_5Spoke: return "Enkei RP01";
        case RimStyle::BbsMesh: return "BBS LM Mesh";
        case RimStyle::Watanabe_8Spoke: return "Watanabe RS-8";
        case RimStyle::AeroTurbine: return "OZ Superturismo";
        case RimStyle::Track_10Spoke: return "LM Centerlock";
        case RimStyle::SpeedlineCorse: return "Speedline Corse";
        case RimStyle::AdvanRg: return "Advan RG";
        case RimStyle::WorkEquip: return "Work Equip 03";
        default: return "Stock OEM";
    }
}

const char* rimFinishLabel(RimFinish f) {
    switch (f) {
        case RimFinish::Silver: return "Silver";
        case RimFinish::Bronze: return "Bronze";
        case RimFinish::Gold: return "Gold";
        case RimFinish::Gunmetal: return "Gunmetal";
        case RimFinish::GlossBlack: return "Gloss Black";
        case RimFinish::White: return "White";
        case RimFinish::RacingRed: return "Racing Red";
        case RimFinish::Chrome: return "Polished Chrome";
        default: return "Silver";
    }
}

const char* tireSidewallLabel(TireSidewallStyle s) {
    switch (s) {
        case TireSidewallStyle::StreetClean: return "Street Clean";
        case TireSidewallStyle::WhiteLettering: return "White Lettering";
        case TireSidewallStyle::RedTrackStripe: return "Red Track Stripe";
        case TireSidewallStyle::YellowRally: return "Yellow Rally";
        default: return "Street Clean";
    }
}

const char* caliperColorLabel(CaliperColor c) {
    switch (c) {
        case CaliperColor::BremboRed: return "Brembo Red";
        case CaliperColor::MotorsportGold: return "Motorsport Gold";
        case CaliperColor::Gt2Blue: return "GT2 Blue";
        case CaliperColor::AcidYellow: return "Acid Yellow";
        case CaliperColor::BilletSilver: return "Billet Silver";
        case CaliperColor::StealthBlack: return "Stealth Black";
        default: return "Brembo Red";
    }
}

const char* decalPlacementLabel(DecalPlacement p) {
    switch (p) {
        case DecalPlacement::Hood: return "Hood";
        case DecalPlacement::Doors: return "Doors";
        case DecalPlacement::Roof: return "Roof";
        case DecalPlacement::HoodAndDoors: return "Hood & Doors";
        default: return "Hood & Doors";
    }
}

std::string formatDecalNumber(int num) {
    const int clamped = std::clamp(num, 0, 99);
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02d", clamped);
    return buf;
}

std::string builtinDecalLabel(int idx, int customNumber) {
    switch (idx) {
        case 0: return "None";
        case 1: return "GT Racing Stripes";
        case 2: return "Classic Racing Roundel";
        case 3: return "Rising Sun";
        case 4: return "Carbon Crest";
        case 5: return "Twin Viper Stripes";
        case 6: return "JDM Touge Banner";
        case 7: return "Checkered Tear";
        case 8: return "Flame Blade";
        case 9: return "Apex Sponsor Stack";
        case 10: return "Racing Number " + formatDecalNumber(customNumber);
        default: return "Custom";
    }
}

bool isKnownTrophyCarSpec(const CarSpecInfo& spec) {
    if (spec.isTrophyProp) {
        return true;
    }
    if (spec.code == "a26ss" || spec.code == "gt--a" ||
        spec.code == "gtnkn" || spec.code == "gtprz" || spec.code == "t002n") {
        return true;
    }
    return false;
}

std::string formatTimeSec(double sec) {
    if (sec <= 0.0) {
        return "--:--.---";
    }
    const int totalMs = static_cast<int>(std::llround(sec * 1000.0));
    const int mins = totalMs / 60000;
    const int secs = (totalMs / 1000) % 60;
    const int ms = totalMs % 1000;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d.%03d", mins, secs, ms);
    return buf;
}

std::string formatSensitivity(float s) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.2f", s);
    return buf;
}

std::string lowercaseExt(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

int findPaintPresetIndex(const Vec3& rgb) {
    int bestIdx = 0;
    float bestDist = 1e9f;
    for (size_t i = 0; i < kPaintPresets.size(); ++i) {
        const float d = (kPaintPresets[i].rgb - rgb).lengthSq();
        if (d < bestDist) {
            bestDist = d;
            bestIdx = static_cast<int>(i);
        }
    }
    return bestIdx;
}

}  // namespace

bool GameSession::isInRaceOverlayScreen() const {
    if (!hasActiveRace_) {
        return false;
    }
    if (screen_ == AppScreen::PauseMenu || screen_ == AppScreen::RaceFinished) {
        return true;
    }
    if ((screen_ == AppScreen::ControlsTutorial ||
         screen_ == AppScreen::OptionsMenu ||
         screen_ == AppScreen::CustomizeCockpit) &&
        returnScreen_ == AppScreen::PauseMenu) {
        return true;
    }
    if (screen_ == AppScreen::MusicPlayer &&
        (musicReturnScreen_ == AppScreen::PauseMenu ||
         (musicReturnScreen_ == AppScreen::CustomizeCockpit && returnScreen_ == AppScreen::PauseMenu))) {
        return true;
    }
    return false;
}

void GameSession::resetMenuWindowTransform() {
    menuPanel_.windowScale = 1.0f;
    menuPanel_.windowOffsetMeters = {0.0f, 0.0f, 0.0f};
    menuPanel_.windowYawOffsetRad = 0.0f;
    menuPanel_.windowPitchOffsetRad = 0.0f;
    menuPanel_.titleBarDragging = false;
    menuPanel_.resizeDragging = false;
    showroomTurntableOffset_ = {0.0f, 0.0f, 0.0f};
    showroomTurntableHovered_ = false;
    showroomTurntableDragging_ = false;
    applyMenuWindowTransform();
}

void GameSession::refreshCustomMedia(bool includeDeviceDownloads) {
    customDecalFiles_.clear();
    std::vector<std::string> decalScanDirs;
    if (!config_.customDecalsDir.empty()) {
        decalScanDirs.push_back(config_.customDecalsDir);
    }
    for (const auto& d : config_.extraMediaScanDirs) {
        if (!d.empty()) {
            decalScanDirs.push_back(d);
        }
    }
    if (includeDeviceDownloads) {
        decalScanDirs.push_back("/sdcard/Download");
        decalScanDirs.push_back("/sdcard/Pictures");
        decalScanDirs.push_back("/sdcard/Turismo2VR/decals");
    }

    auto appendUniqueDecal = [&](const std::string& p) {
        if (std::find(customDecalFiles_.begin(), customDecalFiles_.end(), p) == customDecalFiles_.end()) {
            customDecalFiles_.push_back(p);
        }
    };

    for (const auto& dir : decalScanDirs) {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
            continue;
        }
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            const std::string ext = lowercaseExt(entry.path());
            if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga") {
                appendUniqueDecal(entry.path().string());
            }
        }
    }
    std::sort(customDecalFiles_.begin(), customDecalFiles_.end());

    // Preserve existing disc music tracks if already populated, and refresh custom music tracks.
    std::vector<MusicTrackInfo> discOnly;
    for (const auto& t : musicTracks_) {
        if (!t.isCustomFile) {
            discOnly.push_back(t);
        }
    }
    musicTracks_ = std::move(discOnly);

    std::vector<std::string> musicScanDirs;
    if (!config_.customMusicDir.empty()) {
        musicScanDirs.push_back(config_.customMusicDir);
    }
    if (includeDeviceDownloads) {
        musicScanDirs.push_back("/sdcard/Download");
        musicScanDirs.push_back("/sdcard/Music");
        musicScanDirs.push_back("/sdcard/Turismo2VR/music");
    }

    for (const auto& dir : musicScanDirs) {
        auto customTracks = AudioEngine::scanCustomMusicDir(dir);
        for (auto& ct : customTracks) {
            const bool dup = std::any_of(
                musicTracks_.begin(), musicTracks_.end(),
                [&](const MusicTrackInfo& ex) { return ex.isCustomFile && ex.filePath == ct.filePath; });
            if (!dup) {
                ct.index = static_cast<uint32_t>(musicTracks_.size());
                musicTracks_.push_back(std::move(ct));
            }
        }
    }
}

bool GameSession::saveSettings() const {
    if (config_.settingsFilePath.empty()) {
        return false;
    }
    std::error_code ec;
    const std::filesystem::path p(config_.settingsFilePath);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(config_.settingsFilePath, std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }

    const auto& cc = config_.playerCarCustom;
    out << "version=8\n";
    out << "selectedCarId=" << config_.selectedCarId << "\n";
    out << "selectedColorIndex=" << static_cast<int>(config_.selectedColorIndex) << "\n";
    out << "selectedCourseId=" << config_.selectedCourseId << "\n";
    out << "mode=" << static_cast<int>(config_.mode) << "\n";
    out << "totalLaps=" << static_cast<int>(config_.totalLaps) << "\n";
    out << "aiOpponentCount=" << static_cast<int>(config_.aiOpponentCount) << "\n";
    out << "steeringMode=" << static_cast<int>(config_.steeringMode) << "\n";
    out << "useMph=" << (config_.useMph ? 1 : 0) << "\n";
    out << "autoTransmission=" << (config_.autoTransmission ? 1 : 0) << "\n";
    out << "musicVolume=" << config_.musicVolume << "\n";
    out << "sfxVolume=" << config_.sfxVolume << "\n";
    out << "showFirstRaceHints=" << (config_.showFirstRaceHints ? 1 : 0) << "\n";
    out << "virtualWheelSensitivity=" << config_.virtualWheelSensitivity << "\n";
    out << "stabilityControlEnabled=" << (config_.stabilityControlEnabled ? 1 : 0) << "\n";
    out << "showRaceHud=" << (config_.showRaceHud ? 1 : 0) << "\n";
    out << "horizonLockEnabled=" << (config_.comfort.horizonLockEnabled ? 1 : 0) << "\n";
    out << "vignetteEnabled=" << (config_.comfort.vignetteEnabled ? 1 : 0) << "\n";
    out << "raceCamera=" << static_cast<int>(config_.raceCamera) << "\n";

    out << "useCustomPaint=" << (cc.useCustomPaint ? 1 : 0) << "\n";
    out << "paintR=" << cc.paintRgb.x << "\n";
    out << "paintG=" << cc.paintRgb.y << "\n";
    out << "paintB=" << cc.paintRgb.z << "\n";
    out << "paintFinish=" << static_cast<int>(cc.paintFinish) << "\n";
    out << "rimStyle=" << static_cast<int>(cc.rimStyle) << "\n";
    out << "rimFinish=" << static_cast<int>(cc.rimFinish) << "\n";
    out << "tireSidewallStyle=" << static_cast<int>(cc.tireSidewallStyle) << "\n";
    out << "caliperColor=" << static_cast<int>(cc.caliperColor) << "\n";
    out << "builtinDecalIndex=" << cc.builtinDecalIndex << "\n";
    out << "customDecalNumber=" << cc.customDecalNumber << "\n";
    out << "decalPlacement=" << static_cast<int>(cc.decalPlacement) << "\n";
    out << "decalScale=" << cc.decalScale << "\n";
    out << "decalPath=" << cc.decalPath << "\n";
    out << "useCustomInterior=" << (cc.useCustomInterior ? 1 : 0) << "\n";
    out << "interiorDashMaterial=" << static_cast<int>(cc.interiorDashMaterial) << "\n";
    out << "interiorDashR=" << cc.interiorDashRgb.x << "\n";
    out << "interiorDashG=" << cc.interiorDashRgb.y << "\n";
    out << "interiorDashB=" << cc.interiorDashRgb.z << "\n";
    out << "interiorAccentR=" << cc.interiorAccentRgb.x << "\n";
    out << "interiorAccentG=" << cc.interiorAccentRgb.y << "\n";
    out << "interiorAccentB=" << cc.interiorAccentRgb.z << "\n";
    out << "interiorSeatR=" << cc.interiorSeatRgb.x << "\n";
    out << "interiorSeatG=" << cc.interiorSeatRgb.y << "\n";
    out << "interiorSeatB=" << cc.interiorSeatRgb.z << "\n";
    out << "interiorCageR=" << cc.interiorCageRgb.x << "\n";
    out << "interiorCageG=" << cc.interiorCageRgb.y << "\n";
    out << "interiorCageB=" << cc.interiorCageRgb.z << "\n";
    out << "steeringWheelStyle=" << static_cast<int>(cc.steeringWheelStyle) << "\n";

    const auto& cp = config_.cockpitCustom;
    out << "gloveStyle=" << static_cast<int>(cp.gloveStyle) << "\n";
    out << "switchStyle=" << static_cast<int>(cp.switchStyle) << "\n";
    out << "shifterStyle=" << static_cast<int>(cp.shifterStyle) << "\n";
    out << "shiftKnobStyle=" << static_cast<int>(cp.shiftKnobStyle) << "\n";
    out << "seatStyle=" << static_cast<int>(cp.seatStyle) << "\n";
    out << "rollCageMode=" << static_cast<int>(cp.rollCageMode) << "\n";
    out << "clusterTheme=" << static_cast<int>(cp.clusterTheme) << "\n";
    out << "mirrorCharm=" << static_cast<int>(cp.mirrorCharm) << "\n";
    out << "accTripleGaugePod=" << (cp.accTripleGaugePod ? 1 : 0) << "\n";
    out << "accLapTimer=" << (cp.accLapTimer ? 1 : 0) << "\n";
    out << "accShiftLightBar=" << (cp.accShiftLightBar ? 1 : 0) << "\n";
    out << "accDashTrophy=" << (cp.accDashTrophy ? 1 : 0) << "\n";

    out << "selectedMusicTrackIndex=" << config_.selectedMusicTrackIndex << "\n";
    out << "selectedCustomMusicPath=" << config_.selectedCustomMusicPath << "\n";
    return out.good();
}

bool GameSession::loadSettings() {
    if (config_.settingsFilePath.empty()) {
        return false;
    }
    std::ifstream in(config_.settingsFilePath);
    if (!in.is_open()) {
        return false;
    }

    auto parseInt = [](const std::string& s, int fallback) -> int {
        try {
            return std::stoi(s);
        } catch (...) {
            return fallback;
        }
    };
    auto parseFloat = [](const std::string& s, float fallback) -> float {
        try {
            return std::stof(s);
        } catch (...) {
            return fallback;
        }
    };

    auto& cc = config_.playerCarCustom;
    auto& cp = config_.cockpitCustom;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);

        if (key == "selectedCarId") config_.selectedCarId = static_cast<uint16_t>(std::max(0, parseInt(val, config_.selectedCarId)));
        else if (key == "selectedColorIndex") config_.selectedColorIndex = static_cast<uint8_t>(std::clamp(parseInt(val, 0), 0, 31));
        else if (key == "selectedCourseId") config_.selectedCourseId = static_cast<uint16_t>(std::max(0, parseInt(val, 0)));
        else if (key == "mode") {
            const int m = parseInt(val, 0);
            config_.mode = (m >= 0 && m <= 3) ? static_cast<GameMode>(m) : GameMode::ArcadeRace;
        }
        else if (key == "totalLaps") config_.totalLaps = static_cast<uint8_t>(std::clamp(parseInt(val, 3), 1, 20));
        else if (key == "aiOpponentCount") config_.aiOpponentCount = static_cast<uint8_t>(std::clamp(parseInt(val, 5), 0, 5));
        else if (key == "steeringMode") config_.steeringMode = static_cast<SteeringMode>(std::clamp(parseInt(val, 0), 0, 2));
        else if (key == "useMph") config_.useMph = (parseInt(val, 1) != 0);
        else if (key == "autoTransmission") config_.autoTransmission = (parseInt(val, 1) != 0);
        else if (key == "musicVolume") config_.musicVolume = std::clamp(parseFloat(val, 0.7f), 0.0f, 1.0f);
        else if (key == "sfxVolume") config_.sfxVolume = std::clamp(parseFloat(val, 0.9f), 0.0f, 1.0f);
        else if (key == "showFirstRaceHints") config_.showFirstRaceHints = (parseInt(val, 1) != 0);
        else if (key == "virtualWheelSensitivity") config_.virtualWheelSensitivity = std::clamp(parseFloat(val, 0.55f), 0.25f, 1.25f);
        else if (key == "stabilityControlEnabled") config_.stabilityControlEnabled = (parseInt(val, 1) != 0);
        else if (key == "showRaceHud") config_.showRaceHud = (parseInt(val, 1) != 0);
        else if (key == "horizonLockEnabled") config_.comfort.horizonLockEnabled = (parseInt(val, 1) != 0);
        else if (key == "vignetteEnabled") config_.comfort.vignetteEnabled = (parseInt(val, 1) != 0);
        else if (key == "raceCamera") {
            const int v = parseInt(val, 0);
            if (v == 1) config_.raceCamera = RaceCameraView::Bumper;
            else if (v == 2) config_.raceCamera = RaceCameraView::Chase;
            else config_.raceCamera = RaceCameraView::Cockpit;
        }
        else if (key == "useCustomPaint") cc.useCustomPaint = (parseInt(val, 0) != 0);
        else if (key == "paintR") cc.paintRgb.x = std::clamp(parseFloat(val, cc.paintRgb.x), 0.0f, 1.0f);
        else if (key == "paintG") cc.paintRgb.y = std::clamp(parseFloat(val, cc.paintRgb.y), 0.0f, 1.0f);
        else if (key == "paintB") cc.paintRgb.z = std::clamp(parseFloat(val, cc.paintRgb.z), 0.0f, 1.0f);
        else if (key == "paintFinish") cc.paintFinish = static_cast<PaintFinish>(std::clamp(parseInt(val, 2), 0, 4));
        else if (key == "rimStyle") cc.rimStyle = static_cast<RimStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kRimStyleCount) - 1));
        else if (key == "rimFinish") cc.rimFinish = static_cast<RimFinish>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kRimFinishCount) - 1));
        else if (key == "tireSidewallStyle") cc.tireSidewallStyle = static_cast<TireSidewallStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kTireSidewallStyleCount) - 1));
        else if (key == "caliperColor") cc.caliperColor = static_cast<CaliperColor>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kCaliperColorCount) - 1));
        else if (key == "builtinDecalIndex") cc.builtinDecalIndex = std::clamp(parseInt(val, 0), 0, kBuiltinDecalMaxIndex);
        else if (key == "customDecalNumber") cc.customDecalNumber = std::clamp(parseInt(val, 77), 0, 99);
        else if (key == "decalPlacement") cc.decalPlacement = static_cast<DecalPlacement>(std::clamp(parseInt(val, 3), 0, 3));
        else if (key == "decalScale") cc.decalScale = std::clamp(parseFloat(val, 1.0f), 0.5f, 1.8f);
        else if (key == "decalPath") cc.decalPath = val;
        else if (key == "useCustomInterior") cc.useCustomInterior = (parseInt(val, 0) != 0);
        else if (key == "interiorDashMaterial") cc.interiorDashMaterial = static_cast<InteriorDashMaterial>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kInteriorDashMaterialCount) - 1));
        else if (key == "interiorDashR") cc.interiorDashRgb.x = std::clamp(parseFloat(val, cc.interiorDashRgb.x), 0.0f, 1.0f);
        else if (key == "interiorDashG") cc.interiorDashRgb.y = std::clamp(parseFloat(val, cc.interiorDashRgb.y), 0.0f, 1.0f);
        else if (key == "interiorDashB") cc.interiorDashRgb.z = std::clamp(parseFloat(val, cc.interiorDashRgb.z), 0.0f, 1.0f);
        else if (key == "interiorAccentR") cc.interiorAccentRgb.x = std::clamp(parseFloat(val, cc.interiorAccentRgb.x), 0.0f, 1.0f);
        else if (key == "interiorAccentG") cc.interiorAccentRgb.y = std::clamp(parseFloat(val, cc.interiorAccentRgb.y), 0.0f, 1.0f);
        else if (key == "interiorAccentB") cc.interiorAccentRgb.z = std::clamp(parseFloat(val, cc.interiorAccentRgb.z), 0.0f, 1.0f);
        else if (key == "interiorSeatR") cc.interiorSeatRgb.x = std::clamp(parseFloat(val, cc.interiorSeatRgb.x), 0.0f, 1.0f);
        else if (key == "interiorSeatG") cc.interiorSeatRgb.y = std::clamp(parseFloat(val, cc.interiorSeatRgb.y), 0.0f, 1.0f);
        else if (key == "interiorSeatB") cc.interiorSeatRgb.z = std::clamp(parseFloat(val, cc.interiorSeatRgb.z), 0.0f, 1.0f);
        else if (key == "interiorCageR") cc.interiorCageRgb.x = std::clamp(parseFloat(val, cc.interiorCageRgb.x), 0.0f, 1.0f);
        else if (key == "interiorCageG") cc.interiorCageRgb.y = std::clamp(parseFloat(val, cc.interiorCageRgb.y), 0.0f, 1.0f);
        else if (key == "interiorCageB") cc.interiorCageRgb.z = std::clamp(parseFloat(val, cc.interiorCageRgb.z), 0.0f, 1.0f);
        else if (key == "steeringWheelStyle") cc.steeringWheelStyle = static_cast<SteeringWheelStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kSteeringWheelStyleCount) - 1));
        else if (key == "gloveStyle") cp.gloveStyle = static_cast<GloveStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kGloveStyleCount) - 1));
        else if (key == "switchStyle") cp.switchStyle = static_cast<SwitchPanelStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kSwitchPanelStyleCount) - 1));
        else if (key == "shifterStyle") cp.shifterStyle = static_cast<ShifterBaseStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kShifterBaseStyleCount) - 1));
        else if (key == "shiftKnobStyle") cp.shiftKnobStyle = static_cast<ShiftKnobStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kShiftKnobStyleCount) - 1));
        else if (key == "seatStyle") cp.seatStyle = static_cast<SeatStyleOverride>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kSeatStyleCount) - 1));
        else if (key == "rollCageMode") cp.rollCageMode = static_cast<RollCageMode>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kRollCageModeCount) - 1));
        else if (key == "clusterTheme") cp.clusterTheme = static_cast<ClusterTheme>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kClusterThemeCount) - 1));
        else if (key == "mirrorCharm") cp.mirrorCharm = static_cast<MirrorCharmStyle>(std::clamp(parseInt(val, 0), 0, static_cast<int>(kMirrorCharmStyleCount) - 1));
        else if (key == "accTripleGaugePod") cp.accTripleGaugePod = (parseInt(val, 0) != 0);
        else if (key == "accLapTimer") cp.accLapTimer = (parseInt(val, 0) != 0);
        else if (key == "accShiftLightBar") cp.accShiftLightBar = (parseInt(val, 0) != 0);
        else if (key == "accDashTrophy") cp.accDashTrophy = (parseInt(val, 0) != 0);
        else if (key == "selectedMusicTrackIndex") config_.selectedMusicTrackIndex = static_cast<uint32_t>(std::max(0, parseInt(val, 0)));
        else if (key == "selectedCustomMusicPath") config_.selectedCustomMusicPath = val;
    }

    vrInput_.setSteeringMode(config_.steeringMode);
    vrInput_.setVirtualWheelSensitivity(config_.virtualWheelSensitivity);
    return true;
}

void GameSession::onExternalDecalImported(const std::string& path) {
    if (path.empty()) {
        return;
    }
    refreshCustomMedia(false);
    if (std::find(customDecalFiles_.begin(), customDecalFiles_.end(), path) == customDecalFiles_.end()) {
        customDecalFiles_.push_back(path);
        std::sort(customDecalFiles_.begin(), customDecalFiles_.end());
    }
    config_.playerCarCustom.decalPath = path;
    config_.playerCarCustom.builtinDecalIndex = 0;
    saveSettings();
    if (screen_ == AppScreen::CustomizeCar) {
        const int prevFocus = menuPanel_.focusedIndex;
        rebuildMenuPanel();
        if (!menuPanel_.buttons.empty()) {
            menuPanel_.focusedIndex = std::clamp(prevFocus, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
        }
        menuPanel_.statusBanner = "Applied custom logo: " +
            std::filesystem::path(path).filename().string();
    }
}

void GameSession::onExternalMusicImported(const std::string& path) {
    if (path.empty()) {
        return;
    }
    refreshCustomMedia(false);
    const bool found = std::any_of(
        musicTracks_.begin(), musicTracks_.end(),
        [&](const MusicTrackInfo& t) { return t.isCustomFile && t.filePath == path; });
    if (!found) {
        MusicTrackInfo info{};
        info.index = static_cast<uint32_t>(musicTracks_.size());
        info.title = std::filesystem::path(path).stem().string();
        info.isCustomFile = true;
        info.filePath = path;
        musicTracks_.push_back(std::move(info));
    }
    config_.selectedCustomMusicPath = path;
    musicPauseRequested_ = false;
    musicPauseToggleDirty_ = true;
    musicSelectionDirty_ = true;
    saveSettings();
    if (screen_ == AppScreen::MusicPlayer) {
        const int prevFocus = menuPanel_.focusedIndex;
        rebuildMenuPanel();
        if (!menuPanel_.buttons.empty()) {
            menuPanel_.focusedIndex = std::clamp(prevFocus, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
        }
        menuPanel_.statusBanner = "Imported & playing: " +
            std::filesystem::path(path).filename().string();
    } else if (menuPanel_.visible) {
        menuPanel_.miniMusicTrackTitle = std::filesystem::path(path).stem().string();
        menuPanel_.miniMusicPaused = false;
    }
}

Pose GameSession::computeBaseMenuPose() const {
    if (screen_ == AppScreen::CustomizeCockpit) {
        const Quat tiltQ = Quat::fromAxisAngle({1.0f, 0.0f, 0.0f}, -0.08f);
        return lastCameraAnchor_ * Pose{tiltQ, {-0.02f, 0.08f, -0.86f}};
    }
    if (isInRaceOverlayScreen()) {
        return lastCameraAnchor_ * Pose{Quat::identity(), {0.0f, 0.04f, -1.05f}};
    }
    if (screen_ == AppScreen::Showroom ||
        screen_ == AppScreen::CarSelect ||
        screen_ == AppScreen::CustomizeCar ||
        screen_ == AppScreen::MainMenu ||
        screen_ == AppScreen::Loading) {
        return Pose{Quat::identity(), {0.0f, 1.90f, -1.28f}};
    }
    if (screen_ == AppScreen::TitleScreen) {
        return Pose{Quat::identity(), {0.0f, 1.62f, -1.28f}};
    }
    return Pose{Quat::identity(), {0.0f, 1.32f, -1.22f}};
}

void GameSession::applyMenuWindowTransform() {
    float baseW = 2.15f;
    float baseH = 1.32f;
    float baseR = 1.95f;
    if (screen_ == AppScreen::CustomizeCockpit) {
        baseW = 0.96f;
        baseH = 0.58f;
        baseR = 1.45f;
    } else if (isInRaceOverlayScreen()) {
        baseW = 1.65f;
        baseH = 1.04f;
        baseR = 1.55f;
    } else if (screen_ == AppScreen::Showroom ||
               screen_ == AppScreen::CarSelect ||
               screen_ == AppScreen::CustomizeCar ||
               screen_ == AppScreen::MainMenu ||
               screen_ == AppScreen::Loading) {
        baseW = 2.05f;
        baseH = 1.22f;
        baseR = 1.90f;
    } else if (screen_ == AppScreen::TitleScreen) {
        baseW = 2.00f;
        baseH = 1.18f;
        baseR = 1.90f;
    }

    menuPanel_.windowScale = std::clamp(menuPanel_.windowScale, kWindowScaleMin, kWindowScaleMax);
    menuPanel_.panelWidthMeters = baseW * menuPanel_.windowScale;
    menuPanel_.panelHeightMeters = baseH * menuPanel_.windowScale;
    menuPanel_.panelRadiusMeters = baseR * menuPanel_.windowScale;

    const Pose base = computeBaseMenuPose();
    const Quat yawQ = Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, menuPanel_.windowYawOffsetRad);
    const Quat pitchQ = Quat::fromAxisAngle({1.0f, 0.0f, 0.0f}, menuPanel_.windowPitchOffsetRad);
    const Quat winRot = (yawQ * pitchQ).normalized();

    menuPanel_.panelPose = Pose{
        (base.orientation * winRot).normalized(),
        base.position + base.orientation.rotate(menuPanel_.windowOffsetMeters)
    };
}

size_t GameSession::drivableCarCount() const {
    size_t count = 0;
    for (const auto& c : availableCars_) {
        if (!isKnownTrophyCarSpec(c)) {
            ++count;
        }
    }
    return count;
}

bool GameSession::isDrivableCarId(uint16_t carId) const {
    if (availableCars_.empty()) {
        return carId != 0;
    }
    for (const auto& c : availableCars_) {
        if (c.id == carId) {
            return !isKnownTrophyCarSpec(c);
        }
    }
    return false;
}

uint16_t GameSession::pickDefaultDrivableCarId() const {
    // Prefer iconic GT2 sports cars (RX-7 / Supra / GT-R), starting with ID 0 (a-a7r).
    constexpr uint16_t preferredId = 0;
    for (const auto& c : availableCars_) {
        if (isKnownTrophyCarSpec(c)) {
            continue;
        }
        if (c.id == preferredId ||
            c.name.find("RX-7") != std::string::npos ||
            c.name.find("RX7") != std::string::npos ||
            c.name.find("SUPRA") != std::string::npos ||
            c.name.find("GT-R") != std::string::npos) {
            return c.id;
        }
    }
    for (const auto& c : availableCars_) {
        if (!isKnownTrophyCarSpec(c)) {
            return c.id;
        }
    }
    return availableCars_.empty() ? 1 : availableCars_.front().id;
}

void GameSession::sanitizeSelectedCarId() {
    if (availableCars_.empty()) {
        return;
    }
    if (!isDrivableCarId(config_.selectedCarId)) {
        config_.selectedCarId = pickDefaultDrivableCarId();
        config_.selectedColorIndex = 0;
    }
}

bool GameSession::initialize(const GameConfig& config) {
    config_ = config;
    loadSettings();
    vrInput_.setSteeringMode(config_.steeringMode);
    vrInput_.setVirtualWheelSensitivity(config_.virtualWheelSensitivity);
    physicsAccumulatorSec_ = 0.0f;
    interpolationAlpha_ = 1.0f;
    bootSplashTimerSec_ = 0.0f;
    bootPreloadStage_ = 0;
    countdownSec_ = 0.0f;
    controlsHintTimerSec_ = 0.0f;
    showroomYawRad_ = 0.35f;
    titleSculptureLoaded_ = false;
    loadedShowroomCarId_ = 0xFFFF;
    loadedShowroomColor_ = 0xFF;
    menuScrollOffset_ = 0;
    musicLibraryPage_ = 0;
    lastRebuiltScreen_ = AppScreen::DiscLocator;
    forceHoverRefresh_ = false;
    menuMusicStarted_ = false;
    raceAudioLoaded_ = false;
    hasActiveRace_ = false;
    prevTriggerPressed_ = false;
    prevTriggerValue_ = 0.0f;
    prevStickClick_ = false;
    prevLeftStickClick_ = false;
    prevRightStickClick_ = false;
    prevPauseToggleBtn_ = false;
    prevStickLeft_ = false;
    prevStickRight_ = false;
    musicSelectionDirty_ = false;
    musicPauseRequested_ = false;
    musicPauseToggleDirty_ = false;
    prevFwdSpeedMps_ = 0.0f;
    prevLatSpeedMps_ = 0.0f;
    chaseYawValid_ = false;
    lastCameraAnchor_ = Pose{Quat::identity(), {0.0f, 1.25f, 0.0f}};
    lastHeadPose_ = Pose{};
    demoAutopilotActive_ = false;
    demoCompleted_ = false;
    demoTimeSec_ = 0.0f;
    demoLastStepId_ = -1;
    demoHeadPose_ = Pose{};
    demoChapterName_.clear();

    menuPanel_.windowMovable = true;
    menuPanel_.showWindowChrome = true;
    resetMenuWindowTransform();
    refreshCustomMedia(false);

    if (!tryLoadDisc()) {
        screen_ = AppScreen::DiscLocator;
        rebuildMenuPanel();
        return true;
    }

    screen_ = AppScreen::BootSplash;
    bootSplashTimerSec_ = kBootSplashDurationSec;
    if (config_.demoAutopilotEnabled) {
        setDemoAutopilot(true);
    }
    rebuildMenuPanel();
    return true;
}

void GameSession::shutdown() {
    g_restWheelComp.erase(this);
    disc_.close();
    availableCars_.clear();
    availableCourses_.clear();
    musicTracks_.clear();
    customDecalFiles_.clear();
    aiCarModels_.clear();
    raceCarSpecs_.clear();
    bootSplash_ = RgbaTexture{};
    titleBackdrop_ = RgbaTexture{};
    titleLogo_ = RgbaTexture{};
    titleSculptureLoaded_ = false;
    loadedShowroomCarId_ = 0xFFFF;
    loadedShowroomColor_ = 0xFF;
    menuMusicStarted_ = false;
    raceAudioLoaded_ = false;
    hasActiveRace_ = false;
    screen_ = AppScreen::DiscLocator;
}

bool GameSession::tryLoadDisc(const std::string& explicitPath) {
    std::string candidate = explicitPath;
    if (candidate.empty()) {
        candidate = locateDiscImage(config_.extraDiscPaths);
    }

    if (candidate.empty()) {
        discStatusMessage_ =
            "GT2 disc image not found. Copy retail gt2_sim.bin to:\n"
            "  /sdcard/Android/data/com.turismo2vr.app/files/gt2_sim.bin\n"
            "  or /sdcard/Turismo2VR/gt2_sim.bin";
        return false;
    }

    if (!disc_.open(candidate)) {
        discStatusMessage_ = "Failed to open ISO9660 MODE2/2352 disc: " + candidate;
        return false;
    }

    availableCars_.clear();
    availableCourses_.clear();
    carLoader_.enumerateCars(disc_, availableCars_);
    courseLoader_.enumerateCourses(disc_, availableCourses_);

    if (availableCars_.empty() || availableCourses_.empty()) {
        discStatusMessage_ = "Opened disc (" + disc_.volumeId() +
                             "), but GT2.VOL returned 0 cars or courses.";
        return false;
    }

    sanitizeSelectedCarId();
    if (config_.selectedCourseId >= availableCourses_.size()) {
        config_.selectedCourseId = availableCourses_.front().id;
    }

    disc_.extractBootSplash(bootSplash_);
    disc_.extractTitleBackdrop(titleBackdrop_);
    disc_.extractTitleLogo(titleLogo_);
    titleSculptureLoaded_ = false;
    loadedShowroomCarId_ = 0xFFFF;
    loadedShowroomColor_ = 0xFF;
    refreshCustomMedia(false);

    const size_t drivableCount = drivableCarCount();

    discStatusMessage_ = "Disc ready: " + disc_.volumeId() + " (" +
                         std::to_string(drivableCount) + " drivable cars / " +
                         std::to_string(availableCars_.size()) + " models, " +
                         std::to_string(availableCourses_.size()) + " courses)";
    if (screen_ == AppScreen::DiscLocator) {
        screen_ = AppScreen::BootSplash;
        bootSplashTimerSec_ = kBootSplashDurationSec;
        rebuildMenuPanel();
    }
    return true;
}

bool GameSession::beginRaceLoad() {
    if (!disc_.isOpen()) {
        screen_ = AppScreen::DiscLocator;
        rebuildMenuPanel();
        return false;
    }

    raceCarSpecs_.clear();
    aiCarModels_.clear();
    loadStage_ = 0;
    loadAiIndex_ = 0;
    returnScreen_ = AppScreen::MainMenu;
    screen_ = AppScreen::Loading;
    ensureShowroomCarLoaded();
    rebuildMenuPanel();
    return true;
}

bool GameSession::startRace() {
    if (!disc_.isOpen()) {
        screen_ = AppScreen::DiscLocator;
        rebuildMenuPanel();
        return false;
    }

    screen_ = AppScreen::Loading;

    if (!courseLoader_.loadCourse(disc_, config_.selectedCourseId, activeCourse_)) {
        discStatusMessage_ = "Failed to load course ID " + std::to_string(config_.selectedCourseId);
        screen_ = AppScreen::MainMenu;
        rebuildMenuPanel();
        return false;
    }

    if (!carLoader_.loadCar(disc_, config_.selectedCarId, config_.selectedColorIndex, playerCarModel_)) {
        discStatusMessage_ = "Failed to load car ID " + std::to_string(config_.selectedCarId);
        screen_ = AppScreen::MainMenu;
        rebuildMenuPanel();
        return false;
    }

    raceCarSpecs_.clear();
    aiCarModels_.clear();

    if (config_.mode != GameMode::TimeTrial && !availableCars_.empty()) {
        const uint8_t aiCount = std::min<uint8_t>(config_.aiOpponentCount, 5);
        size_t scanned = 0;
        size_t cursor = (config_.selectedCarId + 1) % availableCars_.size();
        while (aiCarModels_.size() < aiCount && scanned < availableCars_.size()) {
            const auto& cand = availableCars_[cursor];
            cursor = (cursor + 1) % availableCars_.size();
            ++scanned;
            if (isKnownTrophyCarSpec(cand) || cand.id == config_.selectedCarId) {
                continue;
            }
            CarModel aiModel;
            const uint8_t colorIdx = static_cast<uint8_t>(
                aiCarModels_.size() % std::max<uint8_t>(1, cand.numColors));
            if (carLoader_.loadCar(disc_, cand.id, colorIdx, aiModel)) {
                raceCarSpecs_.push_back(aiModel.spec);
                aiCarModels_.push_back(std::move(aiModel));
            }
        }
    }

    finalizeRaceSetup(false);
    return true;
}

void GameSession::finalizeRaceSetup(bool enterCountdown) {
    cockpitCfg_ = buildCockpitConfig(playerCarModel_);
    vrInput_.configureWheel(cockpitCfg_.steeringWheelHubLocal,
                            cockpitCfg_.steeringWheelRadius,
                            cockpitCfg_.steeringWheelTiltRad);
    const bool seqShifter =
        (config_.cockpitCustom.shifterStyle == ShifterBaseStyle::WrcSequential) ||
        (config_.cockpitCustom.shifterStyle == ShifterBaseStyle::Auto && cockpitCfg_.hasSequentialShifter);
    vrInput_.configureShifter(cockpitCfg_.shifterLocal, seqShifter);
    vrInput_.setManualTransmission(!config_.autoTransmission);
    vrInput_.setVirtualWheelSensitivity(config_.virtualWheelSensitivity);

    const uint8_t playerSlot = static_cast<uint8_t>(raceCarSpecs_.size());
    raceCarSpecs_.push_back(playerCarModel_.spec);

    physics_.reset(activeCourse_, raceCarSpecs_, playerSlot);

    auto& restMap = g_restWheelComp[this];
    const uint32_t nCars = std::min<uint32_t>(physics_.carCount(), 16u);
    for (uint32_t i = 0; i < nCars; ++i) {
        const auto& st = physics_.car(i);
        for (uint32_t w = 0; w < 4; ++w) {
            restMap[i][w] = st.wheels[w].compressionMeters;
        }
    }

    if (playerSlot < physics_.carCount()) {
        const Pose& p0 = physics_.car(playerSlot).bodyPose;
        const Vec3 fwd0 = p0.orientation.rotate({0.0f, 0.0f, -1.0f});
        chaseYawRad_ = std::atan2(-fwd0.x, -fwd0.z);
        chaseYawValid_ = true;
        cockpitCfg_.driverEyeLocal = (config_.raceCamera == RaceCameraView::Chase)
                                         ? cockpitCfg_.chaseEyeLocal
                                         : ((config_.raceCamera == RaceCameraView::Bumper)
                                                ? cockpitCfg_.bumperEyeLocal
                                                : cockpitCfg_.cockpitEyeLocal);
        lastCameraAnchor_ = computeRaceCameraAnchor(p0, false);
    }

    physicsAccumulatorSec_ = 0.0f;
    interpolationAlpha_ = 1.0f;
    prevPlayerGear_ = 1;
    prevFwdSpeedMps_ = 0.0f;
    prevLatSpeedMps_ = 0.0f;
    chaseYawValid_ = false;
    raceAudioLoaded_ = false;
    hasActiveRace_ = true;
    needsAutoRecenter_ = true;
    returnScreen_ = AppScreen::MainMenu;

    cockpitTelemetry_ = CockpitTelemetry{};
    cockpitTelemetry_.redlineRpm = static_cast<float>(playerCarModel_.spec.redlineRpm);
    cockpitTelemetry_.maxRpm = static_cast<float>(playerCarModel_.spec.maxRpm);
    cockpitTelemetry_.totalLaps = (config_.mode == GameMode::TimeTrial) ? 0 : config_.totalLaps;
    cockpitTelemetry_.totalCars = static_cast<int32_t>(physics_.carCount());
    cockpitTelemetry_.useMph = config_.useMph;

    if (enterCountdown) {
        countdownSec_ = kCountdownDurationSec;
        controlsHintTimerSec_ = 0.0f;
        screen_ = AppScreen::RaceCountdown;
        menuPanel_.visible = false;
    } else {
        countdownSec_ = 0.0f;
        controlsHintTimerSec_ = config_.showFirstRaceHints ? kControlsHintDurationSec : 0.0f;
        screen_ = AppScreen::Racing;
        menuPanel_.visible = false;
    }
}

void GameSession::advanceRaceLoadStep() {
    if (loadStage_ == 0) {
        sanitizeSelectedCarId();
        menuPanel_.loadingProgress = 0.10f;
        menuPanel_.loadingDetail = "Loading Course Geometry...";
        loadStage_ = 1;
        return;
    }

    if (loadStage_ == 1) {
        if (!courseLoader_.loadCourse(disc_, config_.selectedCourseId, activeCourse_)) {
            discStatusMessage_ = "Failed to load course ID " + std::to_string(config_.selectedCourseId);
            screen_ = AppScreen::MainMenu;
            rebuildMenuPanel();
            return;
        }
        menuPanel_.loadingProgress = 0.35f;
        menuPanel_.loadingDetail = "Loading Player Vehicle...";
        loadStage_ = 2;
        return;
    }

    if (loadStage_ == 2) {
        if (!carLoader_.loadCar(disc_, config_.selectedCarId, config_.selectedColorIndex, playerCarModel_)) {
            discStatusMessage_ = "Failed to load car ID " + std::to_string(config_.selectedCarId);
            screen_ = AppScreen::MainMenu;
            rebuildMenuPanel();
            return;
        }
        loadAiIndex_ = 0;
        if (config_.mode != GameMode::TimeTrial && config_.aiOpponentCount > 0 && !availableCars_.empty()) {
            menuPanel_.loadingProgress = 0.60f;
            menuPanel_.loadingDetail = "Loading AI Opponents...";
            loadStage_ = 3;
        } else {
            menuPanel_.loadingProgress = 0.90f;
            menuPanel_.loadingDetail = "Initializing Physics & Starting Grid...";
            loadStage_ = 4;
        }
        return;
    }

    if (loadStage_ == 3) {
        const uint8_t aiCount = std::min<uint8_t>(config_.aiOpponentCount, 5);
        if (loadAiIndex_ < aiCount) {
            // Find the next drivable non-trophy car for this AI slot
            size_t pickedIdx = availableCars_.size();
            size_t drivableSeen = 0;
            for (size_t step = 0; step < availableCars_.size(); ++step) {
                const size_t idx = (config_.selectedCarId + 1 + step) % availableCars_.size();
                const auto& cand = availableCars_[idx];
                if (isKnownTrophyCarSpec(cand) || cand.id == config_.selectedCarId) {
                    continue;
                }
                if (drivableSeen == loadAiIndex_) {
                    pickedIdx = idx;
                    break;
                }
                ++drivableSeen;
            }
            if (pickedIdx < availableCars_.size()) {
                const auto& cand = availableCars_[pickedIdx];
                CarModel aiModel;
                if (carLoader_.loadCar(disc_, cand.id,
                                       static_cast<uint8_t>(loadAiIndex_ % std::max<uint8_t>(1, cand.numColors)),
                                       aiModel)) {
                    raceCarSpecs_.push_back(aiModel.spec);
                    aiCarModels_.push_back(std::move(aiModel));
                }
            }
            ++loadAiIndex_;
            const float frac = static_cast<float>(loadAiIndex_) / static_cast<float>(aiCount);
            menuPanel_.loadingProgress = 0.60f + 0.28f * frac;
            menuPanel_.loadingDetail = "Loading AI Opponent " + std::to_string(loadAiIndex_) +
                                       " / " + std::to_string(aiCount) + "...";
            if (loadAiIndex_ >= aiCount) {
                loadStage_ = 4;
            }
            return;
        }
        loadStage_ = 4;
        return;
    }

    menuPanel_.loadingProgress = 1.0f;
    menuPanel_.loadingDetail = "Starting Grid Ready!";
    finalizeRaceSetup(true);
}

void GameSession::ensureTitleSculptureLoaded() {
    if (!disc_.isOpen() || titleSculptureLoaded_) {
        return;
    }
    const uint16_t titleCarId = pickDefaultDrivableCarId();
    CarModel loaded;
    if (carLoader_.loadCar(disc_, titleCarId, 0, loaded)) {
        titleSculptureModel_ = std::move(loaded);
        titleSculptureLoaded_ = true;
    }
}

void GameSession::ensureShowroomCarLoaded() {
    if (!disc_.isOpen() || availableCars_.empty()) {
        return;
    }
    sanitizeSelectedCarId();
    if (loadedShowroomCarId_ == config_.selectedCarId &&
        loadedShowroomColor_ == config_.selectedColorIndex) {
        return;
    }
    CarModel loaded;
    if (carLoader_.loadCar(disc_, config_.selectedCarId, config_.selectedColorIndex, loaded)) {
        showroomCarModel_ = std::move(loaded);
        loadedShowroomCarId_ = config_.selectedCarId;
        loadedShowroomColor_ = config_.selectedColorIndex;
    }
}

void GameSession::ensurePreviewCockpitCarLoaded() {
    if (!disc_.isOpen() || availableCars_.empty()) {
        return;
    }
    sanitizeSelectedCarId();
    if (!playerCarModel_.bodyLods.empty() &&
        loadedCockpitPreviewCarId_ == config_.selectedCarId &&
        loadedCockpitPreviewColor_ == config_.selectedColorIndex) {
        return;
    }
    if (loadedShowroomCarId_ == config_.selectedCarId &&
        loadedShowroomColor_ == config_.selectedColorIndex &&
        !showroomCarModel_.bodyLods.empty()) {
        playerCarModel_ = showroomCarModel_;
        loadedCockpitPreviewCarId_ = config_.selectedCarId;
        loadedCockpitPreviewColor_ = config_.selectedColorIndex;
        cockpitCfg_ = buildCockpitConfig(playerCarModel_);
        return;
    }
    CarModel loaded;
    if (carLoader_.loadCar(disc_, config_.selectedCarId, config_.selectedColorIndex, loaded)) {
        playerCarModel_ = std::move(loaded);
        loadedCockpitPreviewCarId_ = config_.selectedCarId;
        loadedCockpitPreviewColor_ = config_.selectedColorIndex;
        cockpitCfg_ = buildCockpitConfig(playerCarModel_);
    }
}

void GameSession::updateCharmPendulum(float dt, float latAccelMps2, float lonAccelMps2) {
    if (dt <= 1e-5f) {
        return;
    }
    constexpr float kStiffness = 28.0f;
    constexpr float kDamping = 4.2f;
    const float targetRoll = std::clamp(-latAccelMps2 / 9.81f * 0.42f, -0.45f, 0.45f);
    const float targetPitch = std::clamp(-lonAccelMps2 / 9.81f * 0.30f, -0.30f, 0.30f);

    float remain = dt;
    while (remain > 0.0f) {
        const float h = std::min(remain, 0.01f);
        const float rollAcc = kStiffness * (targetRoll - cockpitTelemetry_.charmSwingRollRad) - kDamping * charmRollVelRad_;
        const float pitchAcc = kStiffness * (targetPitch - cockpitTelemetry_.charmSwingPitchRad) - kDamping * charmPitchVelRad_;
        charmRollVelRad_ += rollAcc * h;
        charmPitchVelRad_ += pitchAcc * h;
        cockpitTelemetry_.charmSwingRollRad = std::clamp(
            cockpitTelemetry_.charmSwingRollRad + charmRollVelRad_ * h, -0.52f, 0.52f);
        cockpitTelemetry_.charmSwingPitchRad = std::clamp(
            cockpitTelemetry_.charmSwingPitchRad + charmPitchVelRad_ * h, -0.34f, 0.34f);
        remain -= h;
    }
}

void GameSession::triggerCharmImpulse(float rollVelRad, float pitchVelRad) {
    charmRollVelRad_ += rollVelRad;
    charmPitchVelRad_ += pitchVelRad;
}

Pose GameSession::computeRaceCameraAnchor(const Pose& carBodyPose, bool applyGForce) const {
    if (config_.raceCamera == RaceCameraView::Chase) {
        float yaw = chaseYawRad_;
        if (!chaseYawValid_) {
            const Vec3 fwd = carBodyPose.orientation.rotate({0.0f, 0.0f, -1.0f});
            yaw = std::atan2(-fwd.x, -fwd.z);
        }
        const Pose levelCarPose{Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, yaw), carBodyPose.position};
        return VrRenderer::computeComfortCameraAnchor(
            levelCarPose, cockpitCfg_.chaseEyeLocal, config_.comfort, vrInput_.seatCalibration());
    }
    const Vec3 baseEye = (config_.raceCamera == RaceCameraView::Bumper)
                             ? cockpitCfg_.bumperEyeLocal
                             : cockpitCfg_.cockpitEyeLocal;
    const Vec3 eyeLocal = baseEye + (applyGForce ? gForceEyeOffset_ : Vec3{});
    return VrRenderer::computeComfortCameraAnchor(
        carBodyPose, eyeLocal, config_.comfort, vrInput_.seatCalibration());
}

void GameSession::setDemoAutopilot(bool enabled) {
    demoAutopilotActive_ = enabled;
    demoCompleted_ = false;
    demoTimeSec_ = 0.0f;
    demoLastStepId_ = -1;
    demoHeadPose_ = Pose{};
    demoChapterName_ = enabled ? "01_Title_Windows" : std::string();
    physics_.setPlayerAutopilot(enabled);
    if (enabled && disc_.isOpen()) {
        screen_ = AppScreen::TitleScreen;
        ensureTitleSculptureLoaded();
        sanitizeSelectedCarId();
        ensureShowroomCarLoaded();
        resetMenuWindowTransform();
        rebuildMenuPanel();
    }
}

void GameSession::advanceDemoAutopilot(float dtSec, AudioEngine* /*audio*/) {
    if (!demoAutopilotActive_ || !disc_.isOpen()) {
        return;
    }

    auto setDemoHeadAngles = [&](float yawRad, float pitchRad) {
        const Quat qY = Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, yawRad);
        const Quat qP = Quat::fromAxisAngle({1.0f, 0.0f, 0.0f}, pitchRad);
        demoHeadPose_ = Pose{(qY * qP).normalized(), {0.0f, 0.0f, 0.0f}};
    };

    auto nextDrivableCar = [&]() {
        if (availableCars_.empty()) return;
        size_t curIdx = 0;
        for (size_t i = 0; i < availableCars_.size(); ++i) {
            if (availableCars_[i].id == config_.selectedCarId) {
                curIdx = i;
                break;
            }
        }
        for (size_t step = 1; step <= availableCars_.size(); ++step) {
            const size_t candIdx = (curIdx + step) % availableCars_.size();
            if (!isKnownTrophyCarSpec(availableCars_[candIdx])) {
                config_.selectedCarId = availableCars_[candIdx].id;
                config_.selectedColorIndex = 0;
                ensureShowroomCarLoaded();
                break;
            }
        }
    };

    auto demoStep = [&](int stepId, float triggerSec) -> bool {
        if (demoLastStepId_ < stepId && demoTimeSec_ >= triggerSec) {
            demoLastStepId_ = stepId;
            return true;
        }
        return false;
    };

    // Act 1 (0..9s): Clean GT sculpture Title Screen + Movable / Resizable VR window demo
    if (demoStep(0, 0.0f)) {
        demoChapterName_ = "01_Title_Windows";
        screen_ = AppScreen::TitleScreen;
        ensureTitleSculptureLoaded();
        resetMenuWindowTransform();
        rebuildMenuPanel();
    }
    if (demoStep(1, 3.6f)) {
        menuPanel_.titleBarDragging = true;
        menuPanel_.focusedIndex = 1;
    }
    if (demoStep(2, 5.8f)) {
        menuPanel_.titleBarDragging = false;
        menuPanel_.resizeDragging = true;
    }
    if (demoStep(3, 8.0f)) {
        resetMenuWindowTransform();
        menuPanel_.focusedIndex = 1;
    }

    // Act 2 (9..19s): Garage Showroom car underneath menu
    if (demoStep(4, 9.0f)) {
        demoChapterName_ = "02_Showroom";
        screen_ = AppScreen::Showroom;
        showroomSpinEnabled_ = true;
        resetMenuWindowTransform();
        config_.selectedCarId = pickDefaultDrivableCarId();
        config_.selectedColorIndex = 0;
        ensureShowroomCarLoaded();
        rebuildMenuPanel();
    }
    if (demoStep(5, 11.5f)) { nextDrivableCar(); rebuildMenuPanel(); }
    if (demoStep(6, 14.0f)) { nextDrivableCar(); rebuildMenuPanel(); }
    if (demoStep(7, 16.5f)) { nextDrivableCar(); rebuildMenuPanel(); }

    // Act 3 (19..34s): Car Customization (Paint, 6 3D Wheel Rims & 7 Finishes, Custom Decals & #77)
    if (demoStep(8, 19.0f)) {
        demoChapterName_ = "03_CustomizeCar";
        config_.selectedCarId = pickDefaultDrivableCarId();
        config_.selectedColorIndex = 0;
        ensureShowroomCarLoaded();
        returnScreen_ = AppScreen::Showroom;
        screen_ = AppScreen::CustomizeCar;
        auto& cc = config_.playerCarCustom;
        cc.useCustomPaint = true;
        cc.paintRgb = kPaintPresets[1].rgb;  // Bayside Blue
        cc.paintFinish = PaintFinish::Metallic;
        cc.rimStyle = RimStyle::Te37_6Spoke;
        cc.rimFinish = RimFinish::Bronze;
        cc.decalPath.clear();
        cc.builtinDecalIndex = 1;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 1;
    }
    if (demoStep(9, 20.6f)) {
        config_.playerCarCustom.paintRgb = kPaintPresets[0].rgb;  // Championship Red
        config_.playerCarCustom.paintFinish = PaintFinish::Gloss;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 2;
    }
    if (demoStep(10, 22.2f)) {
        config_.playerCarCustom.paintRgb = kPaintPresets[8].rgb;  // Obsidian Black
        config_.playerCarCustom.paintFinish = PaintFinish::Matte;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 2;
    }
    if (demoStep(11, 23.8f)) {
        config_.playerCarCustom.paintRgb = kPaintPresets[9].rgb;  // Pearl Cyan
        config_.playerCarCustom.paintFinish = PaintFinish::Pearl;
        config_.playerCarCustom.rimStyle = RimStyle::Star_5Spoke;
        config_.playerCarCustom.rimFinish = RimFinish::Gold;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 3;
    }
    if (demoStep(12, 25.0f)) {
        config_.playerCarCustom.rimStyle = RimStyle::BbsMesh;
        config_.playerCarCustom.rimFinish = RimFinish::Silver;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 3;
    }
    if (demoStep(13, 26.2f)) {
        config_.playerCarCustom.rimStyle = RimStyle::Watanabe_8Spoke;
        config_.playerCarCustom.rimFinish = RimFinish::Gunmetal;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 3;
    }
    if (demoStep(14, 27.4f)) {
        config_.playerCarCustom.rimStyle = RimStyle::AeroTurbine;
        config_.playerCarCustom.rimFinish = RimFinish::White;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 3;
    }
    if (demoStep(15, 28.6f)) {
        config_.playerCarCustom.rimStyle = RimStyle::Track_10Spoke;
        config_.playerCarCustom.rimFinish = RimFinish::RacingRed;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 4;
    }
    if (demoStep(16, 29.8f)) {
        config_.playerCarCustom.paintRgb = kPaintPresets[1].rgb;  // Bayside Blue
        config_.playerCarCustom.paintFinish = PaintFinish::Metallic;
        config_.playerCarCustom.rimStyle = RimStyle::Te37_6Spoke;
        config_.playerCarCustom.rimFinish = RimFinish::Gold;
        config_.playerCarCustom.builtinDecalIndex = 3;  // Rising Sun
        config_.playerCarCustom.decalPlacement = DecalPlacement::HoodAndDoors;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 5;
    }
    if (demoStep(17, 31.8f)) {
        config_.playerCarCustom.builtinDecalIndex = kBuiltinDecalMaxIndex;
        config_.playerCarCustom.customDecalNumber = 77;
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 6;
    }

    // Act 4 (34..40s): Music Library & Mini Music Deck
    if (demoStep(36, 34.0f)) {
        demoChapterName_ = "04_MusicLibrary";
        musicReturnScreen_ = AppScreen::CustomizeCar;
        screen_ = AppScreen::MusicPlayer;
        musicLibraryPage_ = 0;
        resetMenuWindowTransform();
        rebuildMenuPanel();
        menuPanel_.miniMusicHoveredBtn = 3;
        menuPanel_.focusedIndex = 6;
    }
    if (demoStep(37, 36.5f)) {
        musicLibraryPage_ = 1;
        selectAdjacentMusicTrack(+1);
        rebuildMenuPanel();
        menuPanel_.miniMusicHoveredBtn = 4;
        menuPanel_.focusedIndex = 6;
    }
    if (demoStep(38, 38.3f)) {
        selectAdjacentMusicTrack(+1);
        rebuildMenuPanel();
        menuPanel_.focusedIndex = 7;
    }

    // Act 5 (40..70s): GT2 cockpit/bumper-cam 90 Hz Race on Autopilot (pipelined Loading -> RaceCountdown)
    if (demoStep(39, 40.0f)) {
        demoChapterName_ = "05_LiveRaceAutopilot";
        config_.selectedCourseId = 0;
        config_.mode = GameMode::ArcadeRace;
        config_.aiOpponentCount = 5;
        config_.showRaceHud = true;
        physics_.setPlayerAutopilot(true);
        beginRaceLoad();
    }

    // Act 6 (70..81s): Pause Menu + Controls Schematic + Final High-Speed Sprint
    if (demoStep(40, 70.0f)) {
        demoChapterName_ = "06_Pause_Guide_Finale";
        screen_ = AppScreen::PauseMenu;
        rebuildMenuPanel();
        menuPanel_.miniMusicHoveredBtn = 3;
        menuPanel_.focusedIndex = 3;
    }
    if (demoStep(41, 73.0f)) {
        returnScreen_ = AppScreen::PauseMenu;
        screen_ = AppScreen::ControlsTutorial;
        rebuildMenuPanel();
    }
    if (demoStep(42, 76.0f)) {
        screen_ = AppScreen::Racing;
        menuPanel_.visible = false;
    }
    if (demoStep(43, 81.0f)) {
        demoCompleted_ = true;
    }

    // Smooth cinema camera look trajectory for non-racing showcase acts
    if (demoTimeSec_ < 9.0f) {
        // Act 1: look smoothly at GT sculpture + animate window drag & resize
        setDemoHeadAngles(0.06f * std::sin(demoTimeSec_ * 0.7f), -0.08f);
        if (demoTimeSec_ >= 3.6f && demoTimeSec_ < 5.8f) {
            const float u = (demoTimeSec_ - 3.6f) / 2.2f;
            menuPanel_.windowOffsetMeters.x = 0.28f * std::sin(u * 2.0f * kPi);
            menuPanel_.windowOffsetMeters.y = 0.08f * std::sin(u * kPi);
            menuPanel_.windowYawOffsetRad = -menuPanel_.windowOffsetMeters.x * 0.25f;
            applyMenuWindowTransform();
        } else if (demoTimeSec_ >= 5.8f && demoTimeSec_ < 8.0f) {
            const float u = (demoTimeSec_ - 5.8f) / 2.2f;
            menuPanel_.windowScale = 1.0f + 0.22f * std::sin(u * 2.0f * kPi);
            applyMenuWindowTransform();
        }
    } else if (demoTimeSec_ < 19.0f) {
        // Act 2: frame Showroom car directly underneath menu
        setDemoHeadAngles(0.08f * std::sin((demoTimeSec_ - 9.0f) * 0.6f), -0.14f);
    } else if (demoTimeSec_ < 34.0f) {
        // Act 3: look down slightly at car rims & decals
        setDemoHeadAngles(0.10f * std::sin((demoTimeSec_ - 19.0f) * 0.5f), -0.18f);
    } else if (demoTimeSec_ < 40.0f) {
        // Act 5: Music Library
        setDemoHeadAngles(0.0f, 0.0f);
    } else if (screen_ == AppScreen::PauseMenu || screen_ == AppScreen::ControlsTutorial) {
        setDemoHeadAngles(0.0f, -0.02f);
    }
    (void)dtSec;
}

void GameSession::returnToMenu() {
    menuMusicStarted_ = false;
    hasActiveRace_ = false;
    returnScreen_ = AppScreen::MainMenu;
    screen_ = disc_.isOpen() ? AppScreen::TitleScreen : AppScreen::DiscLocator;
    if (screen_ == AppScreen::TitleScreen) {
        ensureTitleSculptureLoaded();
        ensureShowroomCarLoaded();
    }
    rebuildMenuPanel();
}

void GameSession::selectAdjacentMusicTrack(int delta) {
    if (musicTracks_.empty()) {
        return;
    }
    int curPos = 0;
    for (size_t i = 0; i < musicTracks_.size(); ++i) {
        if (!config_.selectedCustomMusicPath.empty()) {
            if (musicTracks_[i].isCustomFile &&
                musicTracks_[i].filePath == config_.selectedCustomMusicPath) {
                curPos = static_cast<int>(i);
                break;
            }
        } else if (!musicTracks_[i].isCustomFile &&
                   musicTracks_[i].index == config_.selectedMusicTrackIndex) {
            curPos = static_cast<int>(i);
            break;
        }
    }
    const int n = static_cast<int>(musicTracks_.size());
    const int nextPos = ((curPos + delta) % n + n) % n;
    const auto& tr = musicTracks_[static_cast<size_t>(nextPos)];
    if (tr.isCustomFile) {
        config_.selectedCustomMusicPath = tr.filePath;
    } else {
        config_.selectedCustomMusicPath.clear();
        config_.selectedMusicTrackIndex = tr.index;
    }
    musicLibraryPage_ = nextPos / kMusicTracksPerPage;
    musicPauseRequested_ = false;
    musicPauseToggleDirty_ = true;
    musicSelectionDirty_ = true;
    menuPanel_.miniMusicTrackTitle = tr.title;
    menuPanel_.miniMusicPaused = false;
}

void GameSession::tick(float frameDtSec,
                       const VrRawInput& vrInput,
                       HapticPulse* outHaptics,
                       AudioEngine* audio) {
    const float clampedDt = std::clamp(frameDtSec, 0.0f, 0.1f);
    vrInput_.tickTimers(clampedDt);
    lastHeadPose_ = vrInput.headPose;
    if (demoAutopilotActive_ && disc_.isOpen()) {
        demoTimeSec_ += clampedDt;
        advanceDemoAutopilot(clampedDt, audio);
    }

    const bool menuBtnEdge =
        (vrInput.leftHand.menuButton || vrInput.rightHand.menuButton) && !prevMenuBtn_;
    prevMenuBtn_ = vrInput.leftHand.menuButton || vrInput.rightHand.menuButton;

    // In-race Pause toggle: Left Menu OR Right Menu OR Left Y (secondaryButton)
    const bool pauseToggleNow =
        vrInput.leftHand.menuButton || vrInput.rightHand.menuButton || vrInput.leftHand.secondaryButton;
    const bool pauseToggleEdge = pauseToggleNow && !prevPauseToggleBtn_;
    prevPauseToggleBtn_ = pauseToggleNow;

    const bool leftStickClickNow = vrInput.leftHand.active && vrInput.leftHand.thumbstickClick;
    const bool rightStickClickNow = vrInput.rightHand.active && vrInput.rightHand.thumbstickClick;
    const bool leftStickClickEdge = leftStickClickNow && !prevLeftStickClick_;
    const bool rightStickClickEdge = rightStickClickNow && !prevRightStickClick_;
    prevLeftStickClick_ = leftStickClickNow;
    prevRightStickClick_ = rightStickClickNow;
    prevStickClick_ = leftStickClickNow || rightStickClickNow;

    if (rightStickClickEdge) {
        if (screen_ == AppScreen::Racing || screen_ == AppScreen::RaceCountdown) {
            if (config_.raceCamera == RaceCameraView::Cockpit) {
                config_.raceCamera = RaceCameraView::Bumper;
            } else if (config_.raceCamera == RaceCameraView::Bumper) {
                config_.raceCamera = RaceCameraView::Chase;
            } else {
                config_.raceCamera = RaceCameraView::Cockpit;
            }
            cockpitCfg_.driverEyeLocal = (config_.raceCamera == RaceCameraView::Chase)
                                             ? cockpitCfg_.chaseEyeLocal
                                             : ((config_.raceCamera == RaceCameraView::Bumper)
                                                    ? cockpitCfg_.bumperEyeLocal
                                                    : cockpitCfg_.cockpitEyeLocal);
            saveSettings();
        } else {
            vrInput_.tryManualRecenter(vrInput.headPose);
        }
    } else if (leftStickClickEdge) {
        vrInput_.cancelPendingLeftPrimaryRecenter();
        vrInput_.tryManualRecenter(vrInput.headPose);
    }

    if (audio != nullptr) {
        audio->setMasterVolume(config_.sfxVolume, config_.musicVolume);
        if (disc_.isOpen()) {
            const bool hasDiscTracks = std::any_of(
                musicTracks_.begin(), musicTracks_.end(),
                [](const MusicTrackInfo& t) { return !t.isCustomFile; });
            if (!hasDiscTracks) {
                auto discTracks = audio->listDiscMusicTracks(disc_);
                if (!discTracks.empty()) {
                    musicTracks_.insert(musicTracks_.begin(), discTracks.begin(), discTracks.end());
                    refreshCustomMedia(false);
                    if (screen_ == AppScreen::MusicPlayer) {
                        rebuildMenuPanel();
                    }
                }
            }
        }
        if (musicAutoAdvance_ && !musicPauseRequested_ &&
            (menuMusicStarted_ || raceAudioLoaded_) && !musicTracks_.empty() &&
            audio->hasMusicTrackFinished()) {
            selectAdjacentMusicTrack(+1);
        }
        if (musicSelectionDirty_) {
            const bool loopTrack = !musicAutoAdvance_;
            if (!config_.selectedCustomMusicPath.empty()) {
                audio->startCustomMusicFile(config_.selectedCustomMusicPath, loopTrack);
            } else if (disc_.isOpen()) {
                audio->startMusicTrack(disc_, config_.selectedMusicTrackIndex, loopTrack);
            }
            musicSelectionDirty_ = false;
        }
        if (musicPauseToggleDirty_) {
            audio->setMusicPaused(musicPauseRequested_);
            musicPauseToggleDirty_ = false;
        }
        menuPanel_.miniMusicPaused = musicPauseRequested_ || audio->isMusicPaused();
        if (menuPanel_.miniMusicTrackTitle.empty() && !musicTracks_.empty()) {
            for (const auto& t : musicTracks_) {
                if (!config_.selectedCustomMusicPath.empty()) {
                    if (t.isCustomFile && t.filePath == config_.selectedCustomMusicPath) {
                        menuPanel_.miniMusicTrackTitle = t.title;
                        break;
                    }
                } else if (!t.isCustomFile && t.index == config_.selectedMusicTrackIndex) {
                    menuPanel_.miniMusicTrackTitle = t.title;
                    break;
                }
            }
        }
    }

    lastMenuDtSec_ = clampedDt;
    if (screen_ == AppScreen::BootSplash) {
        if (audio != nullptr && !menuMusicStarted_ && disc_.isOpen()) {
            const bool loopTrack = !musicAutoAdvance_;
            if (!config_.selectedCustomMusicPath.empty()) {
                audio->startCustomMusicFile(config_.selectedCustomMusicPath, loopTrack);
            } else {
                audio->startMusicTrack(disc_, config_.selectedMusicTrackIndex, loopTrack);
            }
            menuMusicStarted_ = true;
        }
        bootSplashTimerSec_ -= clampedDt;
        if (bootSplashTimerSec_ <= kBootSplashDurationSec - 0.08f) {
            if (bootPreloadStage_ == 0) {
                ensureTitleSculptureLoaded();
                bootPreloadStage_ = 1;
            } else if (bootPreloadStage_ == 1) {
                ensureShowroomCarLoaded();
                bootPreloadStage_ = 2;
            }
        }

        const HandState& ptrHand = vrInput.rightHand.active ? vrInput.rightHand : vrInput.leftHand;
        const bool trigNow = ptrHand.trigger > 0.65f;
        const bool trigEdge = trigNow && !prevTriggerPressed_;
        prevTriggerPressed_ = trigNow;

        const bool primaryNow = vrInput.rightHand.primaryButton || vrInput.leftHand.primaryButton;
        const bool primaryEdge = primaryNow && !prevPrimaryBtn_;
        prevPrimaryBtn_ = primaryNow;

        if (bootSplashTimerSec_ <= 0.0f || trigEdge || primaryEdge || menuBtnEdge) {
            screen_ = AppScreen::TitleScreen;
            ensureTitleSculptureLoaded();
            ensureShowroomCarLoaded();
            rebuildMenuPanel();
        }
        return;
    }

    if (screen_ == AppScreen::Loading) {
        if (showroomSpinEnabled_ && !showroomTurntableDragging_) {
            showroomYawRad_ += clampedDt * 0.42f;
            if (showroomYawRad_ > 2.0f * kPi) {
                showroomYawRad_ -= 2.0f * kPi;
            }
        }
        ensureShowroomCarLoaded();
        if (!demoAutopilotActive_) {
            const HandState& ptrHand = vrInput.rightHand.active ? vrInput.rightHand : vrInput.leftHand;
            const bool trigNow = ptrHand.trigger > 0.65f;
            const bool trigEdge = trigNow && !prevTriggerPressed_;
            prevTriggerPressed_ = trigNow;
            menuPanel_.hasPointerRay = ptrHand.active;
            if (ptrHand.active) {
                menuPanel_.rayOrigin = ptrHand.aimPose.position;
                menuPanel_.rayDir = ptrHand.aimPose.transformDirection({0.0f, 0.0f, -1.0f}).normalized();
                menuPanel_.hitPanel = VrRenderer::intersectRayCurvedPanel(
                    menuPanel_.rayOrigin, menuPanel_.rayDir, menuPanel_.panelPose,
                    menuPanel_.panelRadiusMeters, menuPanel_.panelWidthMeters, menuPanel_.panelHeightMeters,
                    menuPanel_.hitPanelUv);
                updateWindowDragAndResize(ptrHand, trigNow, trigEdge);
            } else {
                menuPanel_.hitPanel = false;
                updateWindowDragAndResize(ptrHand, false, false);
            }
            updateTurntableInteraction(vrInput, ptrHand, trigNow, trigEdge, clampedDt);
        }
        advanceRaceLoadStep();
        return;
    }

    if (screen_ == AppScreen::TitleScreen ||
        screen_ == AppScreen::MainMenu ||
        screen_ == AppScreen::Showroom ||
        screen_ == AppScreen::CarSelect ||
        screen_ == AppScreen::CustomizeCar) {
        if (audio != nullptr && !menuMusicStarted_ && !hasActiveRace_ && disc_.isOpen()) {
            const bool loopTrack = !musicAutoAdvance_;
            if (!config_.selectedCustomMusicPath.empty()) {
                audio->startCustomMusicFile(config_.selectedCustomMusicPath, loopTrack);
            } else {
                audio->startMusicTrack(disc_, config_.selectedMusicTrackIndex, loopTrack);
            }
            menuMusicStarted_ = true;
        }
        if (showroomSpinEnabled_ && !showroomTurntableDragging_) {
            showroomYawRad_ += clampedDt * 0.42f;
            if (showroomYawRad_ > 2.0f * kPi) {
                showroomYawRad_ -= 2.0f * kPi;
            }
        }
        if (screen_ == AppScreen::TitleScreen) {
            ensureTitleSculptureLoaded();
        } else {
            ensureShowroomCarLoaded();
        }
        if (!demoAutopilotActive_) {
            handleMenuInput(vrInput);
        }
        return;
    }

    if (screen_ == AppScreen::CustomizeCockpit && !hasActiveRace_) {
        if (audio != nullptr && !menuMusicStarted_ && disc_.isOpen()) {
            const bool loopTrack = !musicAutoAdvance_;
            if (!config_.selectedCustomMusicPath.empty()) {
                audio->startCustomMusicFile(config_.selectedCustomMusicPath, loopTrack);
            } else {
                audio->startMusicTrack(disc_, config_.selectedMusicTrackIndex, loopTrack);
            }
            menuMusicStarted_ = true;
        }
        ensurePreviewCockpitCarLoaded();
        studioPreviewTimeSec_ += clampedDt;
        updateCharmPendulum(clampedDt, 0.0f, 0.0f);

        if (!playerCarModel_.bodyLods.empty()) {
            const float lowestWheelOffset = std::min(
                playerCarModel_.wheelOffsets[0].y - playerCarModel_.wheelRadii[0],
                playerCarModel_.wheelOffsets[2].y - playerCarModel_.wheelRadii[2]);
            const float rideY = std::max(0.02f, -lowestWheelOffset + 0.02f);
            const Pose carPose{Quat::identity(), {0.0f, rideY, 0.0f}};
            lastCameraAnchor_ = carPose * Pose{Quat::identity(), cockpitCfg_.cockpitEyeLocal};
        }

        cockpitTelemetry_.rpm = 950.0f + 180.0f * std::sin(studioPreviewTimeSec_ * 2.1f);
        cockpitTelemetry_.redlineRpm = static_cast<float>(
            playerCarModel_.spec.redlineRpm > 0 ? playerCarModel_.spec.redlineRpm : 7000);
        cockpitTelemetry_.maxRpm = std::max(cockpitTelemetry_.redlineRpm + 1500.0f, 8500.0f);
        cockpitTelemetry_.gear = 1;
        cockpitTelemetry_.speedKmh = 0.0f;
        cockpitTelemetry_.speedMph = 0.0f;
        cockpitTelemetry_.steeringWheelAngleRad = 0.14f * std::sin(studioPreviewTimeSec_ * 0.9f);
        cockpitTelemetry_.clusterTheme = config_.cockpitCustom.clusterTheme;
        cockpitTelemetry_.useMph = config_.useMph;

        applyMenuWindowTransform();
        if (!demoAutopilotActive_) {
            handleMenuInput(vrInput);
        }
        return;
    }

    if (screen_ == AppScreen::RaceCountdown || screen_ == AppScreen::Racing) {
        const bool isCountdown = (screen_ == AppScreen::RaceCountdown);

        if (needsAutoRecenter_) {
            vrInput_.recenter(vrInput.headPose);
            needsAutoRecenter_ = false;
        }

        const uint32_t carCount = physics_.carCount();
        uint32_t playerIdx = 0;
        for (uint32_t i = 0; i < carCount; ++i) {
            if (physics_.car(i).isPlayer) {
                playerIdx = i;
                break;
            }
        }

        const Pose& bodyPose = physics_.car(playerIdx).bodyPose;
        const Vec3 fwdNow = bodyPose.orientation.rotate({0.0f, 0.0f, -1.0f});
        const float rawYaw = std::atan2(-fwdNow.x, -fwdNow.z);
        if (!chaseYawValid_) {
            chaseYawRad_ = rawYaw;
            chaseYawValid_ = true;
        } else {
            float dYaw = rawYaw - chaseYawRad_;
            while (dYaw > kPi) dYaw -= 2.0f * kPi;
            while (dYaw < -kPi) dYaw += 2.0f * kPi;
            const float yawAlpha = 1.0f - std::exp(-6.5f * clampedDt);
            chaseYawRad_ += dYaw * yawAlpha;
        }
        cockpitCfg_.driverEyeLocal = (config_.raceCamera == RaceCameraView::Chase)
                                         ? cockpitCfg_.chaseEyeLocal
                                         : ((config_.raceCamera == RaceCameraView::Bumper)
                                                ? cockpitCfg_.bumperEyeLocal
                                                : cockpitCfg_.cockpitEyeLocal);
        const Pose cameraAnchor = computeRaceCameraAnchor(bodyPose, false);
        lastCameraAnchor_ = cameraAnchor;

        if (!isCountdown && pauseToggleEdge) {
            if (audio != nullptr) {
                audio->updateRivalEngines({});
            }
            vrInput_.cancelPendingLeftPrimaryRecenter();
            prevSecondaryBtn_ = vrInput.rightHand.secondaryButton || vrInput.leftHand.secondaryButton;
            screen_ = AppScreen::PauseMenu;
            rebuildMenuPanel();
            return;
        }

        if (vrInput.leftHand.primaryButton) {
            const float dy = vrInput.leftHand.thumbstick.y;
            const float dz = vrInput.rightHand.thumbstick.y;
            if (std::abs(dy) > 0.15f || std::abs(dz) > 0.15f) {
                vrInput_.cancelPendingLeftPrimaryRecenter();
                vrInput_.adjustSeat(-dz * 0.15f * clampedDt, dy * 0.15f * clampedDt);
            }
        }

        const bool seqShifter =
            (config_.cockpitCustom.shifterStyle == ShifterBaseStyle::WrcSequential) ||
            (config_.cockpitCustom.shifterStyle == ShifterBaseStyle::Auto && cockpitCfg_.hasSequentialShifter);
        vrInput_.configureShifter(cockpitCfg_.shifterLocal, seqShifter);
        vrInput_.setManualTransmission(!config_.autoTransmission);
        vrInput_.setCurrentGear(prevPlayerGear_);
        vrInput_.setVirtualWheelSensitivity(config_.virtualWheelSensitivity);
        CarControlInput ctrl = vrInput_.updateDrivingInput(
            vrInput, bodyPose, cameraAnchor, clampedDt);
        ctrl.autoTransmission = config_.autoTransmission;
        ctrl.stabilityControlEnabled = config_.stabilityControlEnabled;
        ctrl.gridHold = isCountdown;
        lastThrottle_ = ctrl.throttle;
        lastBrake_ = ctrl.brake;

        physicsAccumulatorSec_ += clampedDt;
        bool gearShifted = false;
        while (physicsAccumulatorSec_ >= kPhysicsDt) {
            physics_.step(kPhysicsDt, ctrl);
            physicsAccumulatorSec_ -= kPhysicsDt;
            const int8_t curGear = physics_.car(playerIdx).gear;
            if (curGear != prevPlayerGear_) {
                gearShifted = true;
                prevPlayerGear_ = curGear;
            }
        }
        interpolationAlpha_ = std::clamp(physicsAccumulatorSec_ / kPhysicsDt, 0.0f, 1.0f);

        const CarPhysicsState& pState = physics_.car(playerIdx);
        float fwdAccel = 0.0f;
        float latAccel = 0.0f;
        if (!isCountdown && clampedDt > 1e-4f) {
            fwdAccel = std::clamp((pState.forwardSpeedMps - prevFwdSpeedMps_) / clampedDt, -16.0f, 14.0f);
            const Vec3 curFwd = pState.bodyPose.orientation.rotate({0.0f, 0.0f, -1.0f});
            const Vec3 prevFwd = pState.prevBodyPose.orientation.rotate({0.0f, 0.0f, -1.0f});
            const float yawDelta = std::atan2(prevFwd.x * curFwd.z - prevFwd.z * curFwd.x,
                                              prevFwd.x * curFwd.x + prevFwd.z * curFwd.z);
            const float yawRate = yawDelta / kPhysicsDt;
            latAccel = std::clamp((pState.lateralSpeedMps - prevLatSpeedMps_) / clampedDt +
                                      yawRate * pState.forwardSpeedMps,
                                  -18.0f, 18.0f);
            prevFwdSpeedMps_ = pState.forwardSpeedMps;
            prevLatSpeedMps_ = pState.lateralSpeedMps;
            const float lockAmt = config_.comfort.horizonLockEnabled ? config_.comfort.horizonLockStrength : 0.0f;
            const float comfortScale = std::clamp(1.0f - 0.5f * lockAmt, 0.35f, 1.0f);
            const Vec3 targetG{
                std::clamp(-pState.lateralSpeedMps * 0.0022f, -0.012f, 0.012f) * comfortScale,
                0.0f,
                std::clamp(fwdAccel * 0.0011f, -0.016f, 0.012f) * comfortScale
            };
            const float gAlpha = 1.0f - std::exp(-8.5f * clampedDt);
            gForceEyeOffset_ = gForceEyeOffset_ + (targetG - gForceEyeOffset_) * gAlpha;
        } else {
            prevFwdSpeedMps_ = pState.forwardSpeedMps;
            prevLatSpeedMps_ = pState.lateralSpeedMps;
            gForceEyeOffset_ = {};
        }

        updateCockpitTelemetry(pState);
        updateCharmPendulum(clampedDt, latAccel, fwdAccel);
        if (demoAutopilotActive_) {
            cockpitTelemetry_.steeringWheelAngleRad = std::clamp(-pState.steerAngleRad * 3.8f, -1.75f, 1.75f);
            const bool accelerating = !isCountdown && (fwdAccel >= -0.35f);
            cockpitTelemetry_.throttle = isCountdown ? 0.55f : (accelerating ? 1.0f : 0.0f);
            cockpitTelemetry_.brake = isCountdown
                                          ? 1.0f
                                          : ((!accelerating && fwdAccel < -1.2f)
                                                 ? std::clamp(-fwdAccel / 12.0f, 0.2f, 1.0f)
                                                 : 0.0f);
            ctrl.throttle = cockpitTelemetry_.throttle;
            const float targetYaw = std::clamp(pState.steerAngleRad * 0.65f, -0.22f, 0.22f);
            const Quat qY = Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, targetYaw);
            const Quat qP = Quat::fromAxisAngle({1.0f, 0.0f, 0.0f}, -0.04f);
            demoHeadPose_ = Pose{(qY * qP).normalized(), {0.0f, 0.0f, 0.0f}};
        }
        lastCameraAnchor_ = computeRaceCameraAnchor(pState.bodyPose, true);

        if (outHaptics != nullptr) {
            *outHaptics = vrInput_.computeDrivingHaptics(pState, gearShifted);
        }

        if (audio != nullptr) {
            if (!raceAudioLoaded_) {
                audio->loadSoundDat(disc_);
                audio->loadEngineBanks(disc_,
                                       playerCarModel_.spec.engineBank0,
                                       playerCarModel_.spec.engineBank1);
                const bool loopTrack = !musicAutoAdvance_;
                if (!config_.selectedCustomMusicPath.empty()) {
                    audio->startCustomMusicFile(config_.selectedCustomMusicPath, loopTrack);
                } else {
                    const uint32_t trackIdx = (config_.selectedMusicTrackIndex != 0)
                                                  ? config_.selectedMusicTrackIndex
                                                  : (config_.selectedCourseId % 6);
                    audio->startMusicTrack(disc_, trackIdx, loopTrack);
                }
                raceAudioLoaded_ = true;
            }
            EngineSoundParams ep{};
            ep.rpm = pState.engineRpm;
            ep.throttle = ctrl.throttle;
            ep.turboSpool = std::max(pState.turboSpool[0], pState.turboSpool[1]);
            ep.blowoff = pState.blowoffTriggered;
            ep.gearShifted = gearShifted;
            ep.impactGain = pState.impactImpulse;
            ep.speedMps = std::abs(pState.forwardSpeedMps);
            float maxSkid = 0.0f;
            for (const auto& w : pState.wheels) {
                maxSkid = std::max(maxSkid, w.skidVolume);
            }
            ep.tireScreech = maxSkid;
            audio->updateEngine(ep);

            std::vector<RivalEngineAudioState> rivalAudio;
            if (carCount > 1) {
                rivalAudio.reserve(std::min<size_t>(5, carCount - 1));
                for (uint32_t ci = 0; ci < carCount && rivalAudio.size() < 5; ++ci) {
                    if (ci == playerIdx) {
                        continue;
                    }
                    const CarPhysicsState& rc = physics_.car(ci);
                    const RivalEngineAudioState spatialState = AudioEngine::computeSpatialCarAudio(
                        lastCameraAnchor_, pState.velocityWorld, rc.bodyPose.position, rc.velocityWorld, rc.engineRpm);
                    if (spatialState.active) {
                        rivalAudio.push_back(spatialState);
                    }
                }
            }
            audio->updateRivalEngines(rivalAudio);
        }

        if (isCountdown) {
            countdownSec_ -= clampedDt;
            if (countdownSec_ <= 0.0f) {
                countdownSec_ = 0.0f;
                controlsHintTimerSec_ = config_.showFirstRaceHints ? kControlsHintDurationSec : 0.0f;
                screen_ = AppScreen::Racing;
            }
            return;
        }

        if (controlsHintTimerSec_ > 0.0f) {
            controlsHintTimerSec_ = std::max(0.0f, controlsHintTimerSec_ - clampedDt);
        }

        if (config_.mode != GameMode::TimeTrial &&
            (pState.finished || pState.currentLap > static_cast<int32_t>(config_.totalLaps))) {
            const int32_t rk = pState.rank;
            const uint32_t prize = (rk == 1) ? 5000u : (rk == 2 ? 2500u : (rk == 3 ? 1200u : 500u));
            config_.credits += prize;
            screen_ = AppScreen::RaceFinished;
            rebuildMenuPanel();
        }
        return;
    }

    if (isInRaceOverlayScreen()) {
        const uint32_t carCount = physics_.carCount();
        for (uint32_t i = 0; i < carCount; ++i) {
            if (physics_.car(i).isPlayer) {
                lastCameraAnchor_ = computeRaceCameraAnchor(
                    physics_.interpolatedBodyPose(i, interpolationAlpha_), false);
                break;
            }
        }
        if (screen_ == AppScreen::CustomizeCockpit) {
            studioPreviewTimeSec_ += clampedDt;
            updateCharmPendulum(clampedDt, 0.0f, 0.0f);
            cockpitTelemetry_.clusterTheme = config_.cockpitCustom.clusterTheme;
        }
        applyMenuWindowTransform();

        if (screen_ == AppScreen::PauseMenu && pauseToggleEdge) {
            prevSecondaryBtn_ = vrInput.rightHand.secondaryButton || vrInput.leftHand.secondaryButton;
            screen_ = AppScreen::Racing;
            menuPanel_.visible = false;
            return;
        }
    }

    if (!demoAutopilotActive_) {
        handleMenuInput(vrInput);
    }
}

void GameSession::buildRenderFrame(RenderFrameInput& outFrame, Pose& outCameraAnchor) const {
    outFrame.cars.clear();
    outFrame.minimapCars.clear();
    outFrame.showRaceHud = false;
    outFrame.showSteeringWheel = false;
    outFrame.showCockpitInterior = false;
    outFrame.showDriverHands = false;
    outFrame.wheelState = vrInput_.virtualWheel();
    outFrame.shifterState = vrInput_.virtualShifter();
    outFrame.comfort = config_.comfort;
    outFrame.playerCarCustom = config_.playerCarCustom;
    outFrame.cockpitCustom = config_.cockpitCustom;
    outFrame.isCockpitStudioPreview = false;
    outFrame.showShowroomTurntable = false;
    outFrame.showroomTurntableYawRad = showroomYawRad_;
    outFrame.showroomTurntablePos = Vec3{0.0f, 0.0f, -2.65f} + showroomTurntableOffset_;
    outFrame.showroomTurntableHovered = showroomTurntableHovered_;
    outFrame.showroomTurntableDragging = showroomTurntableDragging_;
    outFrame.countdownSec = 0.0f;
    outFrame.showControlsHintOverlay = false;
    outFrame.controlsHintAlpha = 0.0f;

    if (screen_ == AppScreen::RaceCountdown ||
        screen_ == AppScreen::Racing ||
        isInRaceOverlayScreen()) {
        outFrame.course = &activeCourse_;
        outFrame.cockpitCfg = &cockpitCfg_;
        outFrame.cockpitTelemetry = &cockpitTelemetry_;
        outFrame.showRaceHud = config_.showRaceHud &&
            (screen_ == AppScreen::RaceCountdown || screen_ == AppScreen::Racing);
        outFrame.showCockpitInterior =
            (config_.raceCamera == RaceCameraView::Cockpit) &&
            (screen_ == AppScreen::RaceCountdown ||
             screen_ == AppScreen::Racing ||
             screen_ == AppScreen::CustomizeCockpit);
        outFrame.showSteeringWheel = outFrame.showCockpitInterior;
        outFrame.showDriverHands = outFrame.showCockpitInterior;
        outFrame.isCockpitStudioPreview = (screen_ == AppScreen::CustomizeCockpit);

        const auto restIt = g_restWheelComp.find(this);
        const uint32_t totalCars = physics_.carCount();
        uint32_t playerIdx = 0;
        outFrame.minimapCars.reserve(totalCars);
        for (uint32_t i = 0; i < totalCars; ++i) {
            const CarPhysicsState& st = physics_.car(i);
            CarRenderInstance inst{};
            inst.bodyPose = physics_.interpolatedBodyPose(i, interpolationAlpha_);

            const Vec3 fwd = inst.bodyPose.orientation.rotate({0.0f, 0.0f, -1.0f});
            const float carYaw = std::atan2(-fwd.x, -fwd.z);
            outFrame.minimapCars.push_back(MinimapCarDot{
                {inst.bodyPose.position.x, inst.bodyPose.position.z},
                carYaw,
                st.isPlayer,
                st.slotIndex
            });

            if (st.isPlayer) {
                playerIdx = i;
                inst.model = &playerCarModel_;
                inst.customization = config_.playerCarCustom;
                outFrame.playerCarBodyPose = inst.bodyPose;
                if (config_.raceCamera == RaceCameraView::Bumper) {
                    continue;  // Bumper cam: unobstructed front view, no player car body clipping camera
                }
            } else if (!aiCarModels_.empty()) {
                inst.model = &aiCarModels_[i % aiCarModels_.size()];
            }

            for (uint32_t w = 0; w < 4; ++w) {
                const Pose interpWheel = physics_.interpolatedWheelPose(i, w, interpolationAlpha_);
                if (inst.model != nullptr) {
                    float baseComp = st.wheels[w].compressionMeters;
                    if (restIt != g_restWheelComp.end() && i < restIt->second.size()) {
                        baseComp = restIt->second[i][w];
                    }
                    const float suspDelta = std::clamp(
                        st.wheels[w].compressionMeters - baseComp, -0.07f, 0.07f);
                    inst.wheelPoses[w].position = inst.bodyPose.transformPoint(
                        inst.model->wheelOffsets[w] + Vec3{0.0f, -suspDelta, 0.0f});
                    inst.wheelPoses[w].orientation = interpWheel.orientation;
                } else {
                    inst.wheelPoses[w] = interpWheel;
                }
            }
            outFrame.cars.push_back(inst);
        }

        const CarPhysicsState& pState = physics_.car(playerIdx);
        outFrame.vignetteIntensity = VrRenderer::computeComfortVignette(
            std::abs(pState.forwardSpeedMps), pState.impactImpulse, config_.comfort);

        outCameraAnchor = computeRaceCameraAnchor(outFrame.playerCarBodyPose, false);

        if (screen_ == AppScreen::RaceCountdown) {
            outFrame.countdownSec = countdownSec_;
        }
        if (screen_ == AppScreen::Racing && controlsHintTimerSec_ > 0.0f) {
            outFrame.showControlsHintOverlay = true;
            outFrame.controlsHintAlpha = std::clamp(controlsHintTimerSec_ / 1.5f, 0.0f, 1.0f);
        }

        outFrame.menuPanel = isInRaceOverlayScreen() ? &menuPanel_ : nullptr;
        return;
    }

    outFrame.course = nullptr;
    outFrame.cockpitCfg = nullptr;
    outFrame.cockpitTelemetry = nullptr;
    outFrame.vignetteIntensity = 0.0f;
    outFrame.menuPanel = &menuPanel_;
    outCameraAnchor = Pose{Quat::identity(), {0.0f, 1.25f, 0.0f}};

    if (screen_ == AppScreen::TitleScreen && titleSculptureLoaded_) {
        outFrame.showShowroomTurntable = true;
        outFrame.showroomTurntableYawRad = showroomYawRad_;
        const Vec3 ttBasePos = Vec3{0.0f, 0.0f, -2.65f} + showroomTurntableOffset_;
        outFrame.showroomTurntablePos = ttBasePos;

        const Quat yawQ = Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, showroomYawRad_);
        const bool isRealCar = !isKnownTrophyCarSpec(titleSculptureModel_.spec);
        float rideY = std::clamp(-titleSculptureModel_.bodyBounds.min.y + 0.06f, 0.12f, 0.45f);
        if (isRealCar) {
            const float lowestWheelOffset = std::min(
                titleSculptureModel_.wheelOffsets[0].y - titleSculptureModel_.wheelRadii[0],
                titleSculptureModel_.wheelOffsets[2].y - titleSculptureModel_.wheelRadii[2]);
            rideY = std::max(0.02f, -lowestWheelOffset + 0.02f);
        }
        const Pose sculpturePose{yawQ, {ttBasePos.x, ttBasePos.y + rideY, ttBasePos.z}};

        CarRenderInstance titleInst{};
        titleInst.model = &titleSculptureModel_;
        titleInst.bodyPose = sculpturePose;
        if (isRealCar) {
            for (size_t w = 0; w < 4; ++w) {
                titleInst.wheelPoses[w] = Pose{yawQ, sculpturePose.transformPoint(titleSculptureModel_.wheelOffsets[w])};
            }
        }
        titleInst.renderWheels = isRealCar;
        titleInst.reflectionIntensity = 0.95f;
        titleInst.customization = CarCustomization{};
        outFrame.cars.push_back(titleInst);
    } else if ((screen_ == AppScreen::MainMenu ||
                screen_ == AppScreen::Loading ||
                screen_ == AppScreen::Showroom ||
                screen_ == AppScreen::CarSelect ||
                screen_ == AppScreen::CustomizeCar) &&
               loadedShowroomCarId_ != 0xFFFF) {
        outFrame.showShowroomTurntable = true;
        outFrame.showroomTurntableYawRad = showroomYawRad_;
        const Vec3 ttBasePos = Vec3{0.0f, 0.0f, -2.65f} + showroomTurntableOffset_;
        outFrame.showroomTurntablePos = ttBasePos;

        const Quat yawQ = Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, showroomYawRad_);
        const float lowestWheelOffset = std::min(
            showroomCarModel_.wheelOffsets[0].y - showroomCarModel_.wheelRadii[0],
            showroomCarModel_.wheelOffsets[2].y - showroomCarModel_.wheelRadii[2]);
        const float rideY = std::max(0.02f, -lowestWheelOffset + 0.02f);
        const Pose carPose{yawQ, {ttBasePos.x, ttBasePos.y + rideY, ttBasePos.z}};

        CarRenderInstance showroomInst{};
        showroomInst.model = &showroomCarModel_;
        showroomInst.bodyPose = carPose;
        for (size_t w = 0; w < 4; ++w) {
            showroomInst.wheelPoses[w] = Pose{yawQ, carPose.transformPoint(showroomCarModel_.wheelOffsets[w])};
        }
        showroomInst.renderWheels = !isKnownTrophyCarSpec(showroomCarModel_.spec);
        showroomInst.reflectionIntensity = 0.9f;
        showroomInst.customization = config_.playerCarCustom;
        outFrame.cars.push_back(showroomInst);
    } else if (screen_ == AppScreen::CustomizeCockpit && !playerCarModel_.bodyLods.empty()) {
        outFrame.isCockpitStudioPreview = true;
        outFrame.showCockpitInterior = true;
        outFrame.showSteeringWheel = true;
        outFrame.showDriverHands = true;
        outFrame.cockpitCfg = &cockpitCfg_;
        outFrame.cockpitTelemetry = &cockpitTelemetry_;

        const float lowestWheelOffset = std::min(
            playerCarModel_.wheelOffsets[0].y - playerCarModel_.wheelRadii[0],
            playerCarModel_.wheelOffsets[2].y - playerCarModel_.wheelRadii[2]);
        const float rideY = std::max(0.02f, -lowestWheelOffset + 0.02f);
        const Pose carPose{Quat::identity(), {0.0f, rideY, 0.0f}};
        outFrame.playerCarBodyPose = carPose;

        CarRenderInstance studioInst{};
        studioInst.model = &playerCarModel_;
        studioInst.bodyPose = carPose;
        for (size_t w = 0; w < 4; ++w) {
            studioInst.wheelPoses[w] = Pose{Quat::identity(), carPose.transformPoint(playerCarModel_.wheelOffsets[w])};
        }
        studioInst.renderWheels = !isKnownTrophyCarSpec(playerCarModel_.spec);
        studioInst.reflectionIntensity = 0.85f;
        studioInst.customization = config_.playerCarCustom;
        outFrame.cars.push_back(studioInst);

        outCameraAnchor = carPose * Pose{Quat::identity(), cockpitCfg_.cockpitEyeLocal};
    }
}

void GameSession::updateCockpitTelemetry(const CarPhysicsState& playerState) {
    cockpitTelemetry_.speedKmh = playerState.speedometerKmh;
    cockpitTelemetry_.speedMph = playerState.speedometerMph;
    cockpitTelemetry_.rpm = playerState.engineRpm;
    cockpitTelemetry_.gear = playerState.gear;
    const VirtualWheelState& ws = vrInput_.virtualWheel();
    cockpitTelemetry_.steeringWheelAngleRad = ws.wheelAngleRad;
    cockpitTelemetry_.wheelGrabbed = ws.leftGrabbed || ws.rightGrabbed;
    cockpitTelemetry_.wheelHighlighted = ws.leftNearRim || ws.rightNearRim;
    cockpitTelemetry_.lapTimeSec = playerState.currentLapTimeSec;
    cockpitTelemetry_.bestLapTimeSec = playerState.bestLapTimeSec;
    cockpitTelemetry_.currentLap = playerState.currentLap;
    cockpitTelemetry_.rank = playerState.rank;
    cockpitTelemetry_.useMph = config_.useMph;
    cockpitTelemetry_.throttle = lastThrottle_;
    cockpitTelemetry_.brake = lastBrake_;
    cockpitTelemetry_.clutch = vrInput_.virtualShifter().clutchAmount;
    cockpitTelemetry_.manualTransmission = !config_.autoTransmission;
    cockpitTelemetry_.turboBoostBar = playerState.turboBoostBar;
    cockpitTelemetry_.isNightCourse = activeCourse_.summary.isNight;
    cockpitTelemetry_.isRallyCourse = activeCourse_.summary.isRallyDirt;
    cockpitTelemetry_.clusterTheme = config_.cockpitCustom.clusterTheme;
}

void GameSession::updateWindowDragAndResize(const HandState& ptrHand, bool trigDown, bool trigEdge) {
    if (!menuPanel_.windowMovable) {
        menuPanel_.titleBarHovered = false;
        menuPanel_.resizeHandleHovered = false;
        menuPanel_.titleBarDragging = false;
        menuPanel_.resizeDragging = false;
        return;
    }

    if (!trigDown) {
        menuPanel_.titleBarDragging = false;
        menuPanel_.resizeDragging = false;
    }

    if (!menuPanel_.titleBarDragging && !menuPanel_.resizeDragging) {
        menuPanel_.titleBarHovered =
            menuPanel_.hitPanel && isWindowTitleBarUv(menuPanel_.hitPanelUv);
        menuPanel_.resizeHandleHovered =
            menuPanel_.hitPanel && !menuPanel_.titleBarHovered &&
            isWindowResizeHandleUv(menuPanel_.hitPanelUv);

        if (trigEdge && menuPanel_.titleBarHovered) {
            menuPanel_.titleBarDragging = true;
            dragStartAimPose_ = ptrHand.aimPose;
            dragStartOffset_ = menuPanel_.windowOffsetMeters;
            dragStartYaw_ = menuPanel_.windowYawOffsetRad;
            dragStartPitch_ = menuPanel_.windowPitchOffsetRad;
        } else if (trigEdge && menuPanel_.resizeHandleHovered) {
            menuPanel_.resizeDragging = true;
            dragStartAimPose_ = ptrHand.aimPose;
            resizeStartUv_ = menuPanel_.hitPanelUv;
            resizeStartScale_ = menuPanel_.windowScale;
        }
    }

    if (menuPanel_.titleBarDragging && trigDown) {
        const Pose baseInv = computeBaseMenuPose().inverse();
        const Vec3 startPosL = baseInv.transformPoint(dragStartAimPose_.position);
        const Vec3 startDirL = baseInv.transformDirection(
            dragStartAimPose_.transformDirection({0.0f, 0.0f, -1.0f})).normalized();
        const Vec3 curPosL = baseInv.transformPoint(ptrHand.aimPose.position);
        const Vec3 curDirL = baseInv.transformDirection(
            ptrHand.aimPose.transformDirection({0.0f, 0.0f, -1.0f})).normalized();

        const float planeZ = dragStartOffset_.z;
        const float startT = std::clamp((planeZ - startPosL.z) /
            std::min(-0.15f, startDirL.z), 0.3f, 5.0f);
        const float curT = std::clamp((planeZ - curPosL.z) /
            std::min(-0.15f, curDirL.z), 0.3f, 5.0f);
        const Vec3 startHit = startPosL + startDirL * startT;
        const Vec3 curHit = curPosL + curDirL * curT;

        menuPanel_.windowOffsetMeters.x = std::clamp(
            dragStartOffset_.x + (curHit.x - startHit.x), -1.60f, 1.60f);
        menuPanel_.windowOffsetMeters.y = std::clamp(
            dragStartOffset_.y + (curHit.y - startHit.y), -0.80f, 1.10f);
        // Thumbstick Y while dragging pushes/pulls depth
        if (std::abs(ptrHand.thumbstick.y) > 0.25f) {
            menuPanel_.windowOffsetMeters.z = std::clamp(
                menuPanel_.windowOffsetMeters.z - ptrHand.thumbstick.y * 0.02f, -1.20f, 0.60f);
        }
        menuPanel_.windowYawOffsetRad = std::clamp(
            dragStartYaw_ - (curHit.x - startHit.x) * 0.28f, -1.10f, 1.10f);
        menuPanel_.windowPitchOffsetRad = std::clamp(
            dragStartPitch_ + (curHit.y - startHit.y) * 0.18f, -0.55f, 0.55f);
        applyMenuWindowTransform();
    } else if (menuPanel_.resizeDragging && trigDown) {
        // Project onto the panel plane in local space so outward drags stay tracked past UV [0, 1].
        const Pose panelInv = menuPanel_.panelPose.inverse();
        const Vec3 startPosL = panelInv.transformPoint(dragStartAimPose_.position);
        const Vec3 startDirL = panelInv.transformDirection(
            dragStartAimPose_.transformDirection({0.0f, 0.0f, -1.0f})).normalized();
        const Vec3 curPosL = panelInv.transformPoint(ptrHand.aimPose.position);
        const Vec3 curDirL = panelInv.transformDirection(
            ptrHand.aimPose.transformDirection({0.0f, 0.0f, -1.0f})).normalized();

        if (startDirL.z < -0.05f && curDirL.z < -0.05f) {
            const float startT = std::clamp(-startPosL.z / startDirL.z, 0.2f, 6.0f);
            const float curT = std::clamp(-curPosL.z / curDirL.z, 0.2f, 6.0f);
            const Vec3 startHit = startPosL + startDirL * startT;
            const Vec3 curHit = curPosL + curDirL * curT;

            const float scaleRatio = resizeStartScale_ / std::max(0.1f, menuPanel_.windowScale);
            const float startW = std::max(0.25f, menuPanel_.panelWidthMeters * scaleRatio);
            const float startH = std::max(0.25f, menuPanel_.panelHeightMeters * scaleRatio);
            const float du = (curHit.x - startHit.x) / startW;
            const float dvDown = (startHit.y - curHit.y) / startH;
            const float deltaScale = (du + dvDown) * 0.90f;
            menuPanel_.windowScale = std::clamp(
                resizeStartScale_ + deltaScale, kWindowScaleMin, kWindowScaleMax);
            applyMenuWindowTransform();
        }
    }
}

void GameSession::updateTurntableInteraction(const VrRawInput& vrInput,
                                             const HandState& ptrHand,
                                             bool trigDown,
                                             bool trigEdge,
                                             float dtSec) {
    const bool hasTurntable =
        (screen_ == AppScreen::TitleScreen && titleSculptureLoaded_) ||
        ((screen_ == AppScreen::MainMenu ||
          screen_ == AppScreen::Loading ||
          screen_ == AppScreen::Showroom ||
          screen_ == AppScreen::CarSelect ||
          screen_ == AppScreen::CustomizeCar) &&
         loadedShowroomCarId_ != 0xFFFF);
    if (!hasTurntable || menuPanel_.titleBarDragging || menuPanel_.resizeDragging) {
        showroomTurntableHovered_ = false;
        showroomTurntableDragging_ = false;
        return;
    }

    const Vec3 ttBasePos = Vec3{0.0f, 0.0f, -2.65f} + showroomTurntableOffset_;
    const Vec3 ttCenter{ttBasePos.x, ttBasePos.y + 0.68f, ttBasePos.z};
    const float kHitRadius = 2.25f;

    bool rayHitTt = false;
    if (ptrHand.active && !menuPanel_.hitPanel) {
        const Vec3 ro = ptrHand.aimPose.position;
        const Vec3 rd = ptrHand.aimPose.transformDirection({0.0f, 0.0f, -1.0f}).normalized();
        const Vec3 oc = ro - ttCenter;
        const float b = oc.dot(rd);
        const float c = oc.dot(oc) - kHitRadius * kHitRadius;
        const float disc = b * b - c;
        if (disc >= 0.0f) {
            const float t = -b - std::sqrt(disc);
            if (t > 0.15f || (b < 0.0f && c <= 0.0f)) {
                rayHitTt = true;
            }
        }
    }
    showroomTurntableHovered_ = rayHitTt;

    const bool gripDown = (ptrHand.active && ptrHand.grip > 0.65f) ||
                          (vrInput.leftHand.active && vrInput.leftHand.grip > 0.65f) ||
                          (vrInput.rightHand.active && vrInput.rightHand.grip > 0.65f);
    const bool holdDown = trigDown || gripDown;

    if (!showroomTurntableDragging_) {
        if (rayHitTt && (trigEdge || (ptrHand.active && ptrHand.grip > 0.65f))) {
            showroomTurntableDragging_ = true;
            ttDragStartAimPose_ = ptrHand.aimPose;
            ttDragStartOffset_ = showroomTurntableOffset_;
        }
    } else if (!holdDown || !ptrHand.active) {
        showroomTurntableDragging_ = false;
    } else {
        const Vec3 startPos = ttDragStartAimPose_.position;
        const Vec3 startDir = ttDragStartAimPose_.transformDirection({0.0f, 0.0f, -1.0f}).normalized();
        const Vec3 curPos = ptrHand.aimPose.position;
        const Vec3 curDir = ptrHand.aimPose.transformDirection({0.0f, 0.0f, -1.0f}).normalized();
        const float targetZ = -2.65f + ttDragStartOffset_.z;
        const float startT = std::clamp((targetZ - startPos.z) / std::min(-0.15f, startDir.z), 0.3f, 7.0f);
        const float curT = std::clamp((targetZ - curPos.z) / std::min(-0.15f, curDir.z), 0.3f, 7.0f);
        const Vec3 startHit = startPos + startDir * startT;
        const Vec3 curHit = curPos + curDir * curT;
        showroomTurntableOffset_.x = std::clamp(ttDragStartOffset_.x + (curHit.x - startHit.x), -2.40f, 2.40f);
        showroomTurntableOffset_.y = std::clamp(ttDragStartOffset_.y + (curHit.y - startHit.y), -0.25f, 1.15f);
    }

    // Grip + Thumbstick (or dragging + Thumbstick) spins the car manually and pushes/pulls depth
    if (showroomTurntableDragging_ || gripDown) {
        const float lx = vrInput.leftHand.active ? vrInput.leftHand.thumbstick.x : 0.0f;
        const float rx = vrInput.rightHand.active ? vrInput.rightHand.thumbstick.x : 0.0f;
        const float sx = (std::abs(lx) > std::abs(rx)) ? lx : rx;
        if (std::abs(sx) > 0.15f) {
            showroomYawRad_ += sx * 2.4f * std::max(dtSec, kPhysicsDt);
        }
        const float ly = vrInput.leftHand.active ? vrInput.leftHand.thumbstick.y : 0.0f;
        const float ry = vrInput.rightHand.active ? vrInput.rightHand.thumbstick.y : 0.0f;
        const float sy = (std::abs(ly) > std::abs(ry)) ? ly : ry;
        if (std::abs(sy) > 0.20f) {
            showroomTurntableOffset_.z = std::clamp(
                showroomTurntableOffset_.z - sy * 1.8f * std::max(dtSec, kPhysicsDt), -1.80f, 1.40f);
        }
    }
}

void GameSession::handleMenuInput(const VrRawInput& vrInput) {
    const HandState& ptrHand = vrInput.rightHand.active ? vrInput.rightHand : vrInput.leftHand;
    const bool prevHit = menuPanel_.hitPanel;
    const Vec2 prevHitUv = menuPanel_.hitPanelUv;

    const float triggerVal = ptrHand.active ? ptrHand.trigger : 0.0f;
    const bool trigNow = triggerVal > 0.65f;
    const bool trigEdge = trigNow && !prevTriggerPressed_;
    prevTriggerPressed_ = trigNow;
    prevTriggerValue_ = triggerVal;
    const bool freezeHoverForSqueeze = prevHit && triggerVal > 0.25f;

    menuPanel_.hasPointerRay = ptrHand.active;
    bool hitMiniMusicArea = false;
    if (ptrHand.active) {
        menuPanel_.rayOrigin = ptrHand.aimPose.position;
        menuPanel_.rayDir = ptrHand.aimPose.transformDirection({0.0f, 0.0f, -1.0f}).normalized();
        menuPanel_.hitPanel = VrRenderer::intersectRayCurvedPanel(
            menuPanel_.rayOrigin,
            menuPanel_.rayDir,
            menuPanel_.panelPose,
            menuPanel_.panelRadiusMeters,
            menuPanel_.panelWidthMeters,
            menuPanel_.panelHeightMeters,
            menuPanel_.hitPanelUv);

        updateWindowDragAndResize(ptrHand, trigNow, trigEdge);
        updateTurntableInteraction(vrInput, ptrHand, trigNow, trigEdge, kPhysicsDt);

        if (menuPanel_.hitPanel && menuPanel_.showMiniMusicPlayer &&
            !menuPanel_.titleBarDragging && !menuPanel_.resizeDragging &&
            !menuPanel_.titleBarHovered && !menuPanel_.resizeHandleHovered) {
            hitMiniMusicArea = isInsideMiniMusicWidgetUv(menuPanel_.hitPanelUv);
            if (!freezeHoverForSqueeze) {
                menuPanel_.miniMusicHoveredBtn = hitTestMiniMusicWidgetUv(menuPanel_.hitPanelUv);
            }
            if (trigEdge && menuPanel_.miniMusicHoveredBtn != 0) {
                const uint8_t btn = menuPanel_.miniMusicHoveredBtn;
                if (btn == 1) {
                    selectAdjacentMusicTrack(-1);
                    saveSettings();
                    if (screen_ == AppScreen::MusicPlayer) {
                        const int f = menuPanel_.focusedIndex;
                        rebuildMenuPanel();
                        if (!menuPanel_.buttons.empty()) {
                            menuPanel_.focusedIndex = std::clamp(f, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
                        }
                    }
                    return;
                }
                if (btn == 2) {
                    musicPauseRequested_ = !musicPauseRequested_;
                    musicPauseToggleDirty_ = true;
                    menuPanel_.miniMusicPaused = musicPauseRequested_;
                    if (screen_ == AppScreen::MusicPlayer) {
                        const int f = menuPanel_.focusedIndex;
                        rebuildMenuPanel();
                        if (!menuPanel_.buttons.empty()) {
                            menuPanel_.focusedIndex = std::clamp(f, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
                        }
                    }
                    return;
                }
                if (btn == 3) {
                    selectAdjacentMusicTrack(+1);
                    saveSettings();
                    if (screen_ == AppScreen::MusicPlayer) {
                        const int f = menuPanel_.focusedIndex;
                        rebuildMenuPanel();
                        if (!menuPanel_.buttons.empty()) {
                            menuPanel_.focusedIndex = std::clamp(f, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
                        }
                    }
                    return;
                }
                if (btn == 4) {
                    if (screen_ != AppScreen::MusicPlayer) {
                        musicReturnScreen_ = screen_;
                        screen_ = AppScreen::MusicPlayer;
                        rebuildMenuPanel();
                    }
                    return;
                }
            }
        } else {
            menuPanel_.miniMusicHoveredBtn = 0;
        }

        if (menuPanel_.hitPanel && !menuPanel_.buttons.empty() &&
            !hitMiniMusicArea &&
            !freezeHoverForSqueeze &&
            !menuPanel_.titleBarDragging && !menuPanel_.resizeDragging &&
            !menuPanel_.titleBarHovered && !menuPanel_.resizeHandleHovered) {
            const float du = menuPanel_.hitPanelUv.x - prevHitUv.x;
            const float dv = menuPanel_.hitPanelUv.y - prevHitUv.y;
            const bool moved = !prevHit || forceHoverRefresh_ || (du * du + dv * dv) > (0.004f * 0.004f);
            forceHoverRefresh_ = false;
            if (moved) {
                const float yFromTop = 1.0f - menuPanel_.hitPanelUv.y;
                if (menuPanel_.kind == MenuPanelKind::Title) {
                    constexpr float vTop = 0.535f;
                    constexpr float vBottom = 0.828f;
                    const float t = (yFromTop - vTop) / (vBottom - vTop);
                    if (t >= 0.0f && t <= 1.0f) {
                        const int row = std::clamp(static_cast<int>(t * 3.0f), 0, 2);
                        const int col = (menuPanel_.hitPanelUv.x >= 0.50f) ? 1 : 0;
                        const int hovered = std::clamp(
                            col * 3 + row, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
                        menuPanel_.focusedIndex = hovered;
                    }
                } else {
                    constexpr float vTop = 0.24f;
                    constexpr float vBottom = 0.965f;
                    const float t = (yFromTop - vTop) / (vBottom - vTop);
                    if (t >= 0.0f && t <= 1.0f) {
                        const int hovered = std::clamp(
                            static_cast<int>(t * static_cast<float>(menuPanel_.buttons.size())),
                            0,
                            static_cast<int>(menuPanel_.buttons.size()) - 1);
                        menuPanel_.focusedIndex = hovered;
                    }
                }
            }
        }
    } else {
        menuPanel_.hitPanel = false;
        forceHoverRefresh_ = false;
        menuPanel_.miniMusicHoveredBtn = 0;
        updateWindowDragAndResize(ptrHand, false, false);
        updateTurntableInteraction(vrInput, ptrHand, false, false, kPhysicsDt);
    }

    const float ly = vrInput.leftHand.active ? vrInput.leftHand.thumbstick.y : 0.0f;
    const float ry = vrInput.rightHand.active ? vrInput.rightHand.thumbstick.y : 0.0f;
    const float stickY = (std::abs(ly) > std::abs(ry)) ? ly : ry;
    const bool prevUp = prevStickUp_;
    const bool prevDown = prevStickDown_;
    const bool upEdge = (stickY > 0.6f) && !prevUp;
    const bool downEdge = (stickY < -0.6f) && !prevDown;
    prevStickUp_ = (stickY > 0.6f);
    prevStickDown_ = (stickY < -0.6f);

    const float lx = vrInput.leftHand.active ? vrInput.leftHand.thumbstick.x : 0.0f;
    const float rx = vrInput.rightHand.active ? vrInput.rightHand.thumbstick.x : 0.0f;
    const float stickX = (std::abs(lx) > std::abs(rx)) ? lx : rx;
    const bool leftEdge = (stickX < -0.6f) && !prevStickLeft_;
    const bool rightEdge = (stickX > 0.6f) && !prevStickRight_;
    prevStickLeft_ = (stickX < -0.6f);
    prevStickRight_ = (stickX > 0.6f);

    const bool gripHeld = (vrInput.leftHand.active && vrInput.leftHand.grip > 0.65f) ||
                          (vrInput.rightHand.active && vrInput.rightHand.grip > 0.65f);

    if (screen_ == AppScreen::CarSelect &&
        !menuPanel_.buttons.empty() &&
        !menuPanel_.titleBarDragging && !menuPanel_.resizeDragging &&
        !showroomTurntableDragging_ && !gripHeld) {
        constexpr int kCarListVisibleRows = 9;
        const int shown = std::max(0, static_cast<int>(menuPanel_.buttons.size()) - 2);
        const float absY = std::abs(stickY);
        if (absY > 0.30f) {
            const bool wasActive = (carListScrollAccum_ != 0.0f) || prevUp || prevDown;
            int delta = 0;
            if (!wasActive) {
                delta = (stickY > 0.0f) ? -1 : +1;
                carListScrollAccum_ = (stickY > 0.0f) ? -0.001f : 0.001f;
            } else {
                const float norm = std::clamp((absY - 0.30f) / 0.70f, 0.0f, 1.0f);
                const float speed = 4.0f + 16.0f * std::pow(norm, 1.5f);
                carListScrollAccum_ += (stickY > 0.0f ? -1.0f : 1.0f) * speed * std::max(lastMenuDtSec_, kPhysicsDt);
                delta = static_cast<int>(std::trunc(carListScrollAccum_));
                if (delta != 0) {
                    carListScrollAccum_ -= static_cast<float>(delta);
                }
            }
            if (delta != 0) {
                const int prevFocus = menuPanel_.focusedIndex;
                menuScrollOffset_ = std::max(0, menuScrollOffset_ + delta);
                rebuildMenuPanel();
                const int newShown = std::max(0, static_cast<int>(menuPanel_.buttons.size()) - 2);
                if (newShown > 0) {
                    menuPanel_.focusedIndex = std::clamp(prevFocus, 1, newShown);
                }
            }
        } else {
            carListScrollAccum_ = 0.0f;
        }
        if (leftEdge || rightEdge) {
            stepMenuItemHorizontal(menuPanel_.focusedIndex, leftEdge ? -1 : +1);
            return;
        }
        (void)shown;
        (void)kCarListVisibleRows;
    } else if (!menuPanel_.buttons.empty() && !menuPanel_.titleBarDragging && !menuPanel_.resizeDragging) {
        if (upEdge) {
            menuPanel_.focusedIndex =
                (menuPanel_.focusedIndex + static_cast<int>(menuPanel_.buttons.size()) - 1) %
                static_cast<int>(menuPanel_.buttons.size());
        } else if (downEdge) {
            menuPanel_.focusedIndex =
                (menuPanel_.focusedIndex + 1) % static_cast<int>(menuPanel_.buttons.size());
        } else if (leftEdge || rightEdge) {
            stepMenuItemHorizontal(menuPanel_.focusedIndex, leftEdge ? -1 : +1);
            return;
        }
    }

    for (size_t i = 0; i < menuPanel_.buttons.size(); ++i) {
        menuPanel_.buttons[i].hovered = (static_cast<int>(i) == menuPanel_.focusedIndex);
    }

    const bool primaryNow = vrInput.rightHand.primaryButton || vrInput.leftHand.primaryButton;
    const bool primaryEdge = primaryNow && !prevPrimaryBtn_;
    prevPrimaryBtn_ = primaryNow;

    const bool secondaryNow = vrInput.rightHand.secondaryButton || vrInput.leftHand.secondaryButton;
    const bool secondaryEdge = secondaryNow && !prevSecondaryBtn_;
    prevSecondaryBtn_ = secondaryNow;

    if (secondaryEdge) {
        if (screen_ == AppScreen::CourseSelect) {
            screen_ = AppScreen::MainMenu;
            rebuildMenuPanel();
            return;
        }
        if (screen_ == AppScreen::CarSelect) {
            screen_ = (returnScreen_ == AppScreen::Showroom) ? AppScreen::Showroom : AppScreen::MainMenu;
            if (screen_ == AppScreen::Showroom) {
                ensureShowroomCarLoaded();
            }
            rebuildMenuPanel();
            return;
        }
        if (screen_ == AppScreen::Showroom || screen_ == AppScreen::MainMenu) {
            screen_ = AppScreen::TitleScreen;
            ensureTitleSculptureLoaded();
            rebuildMenuPanel();
            return;
        }
        if (screen_ == AppScreen::MusicPlayer) {
            screen_ = musicReturnScreen_;
            if (screen_ == AppScreen::TitleScreen) {
                ensureTitleSculptureLoaded();
            }
            rebuildMenuPanel();
            return;
        }
        if (screen_ == AppScreen::ControlsTutorial ||
            screen_ == AppScreen::OptionsMenu ||
            screen_ == AppScreen::CustomizeCar ||
            screen_ == AppScreen::CustomizeCockpit) {
            screen_ = returnScreen_;
            if (screen_ == AppScreen::TitleScreen) {
                ensureTitleSculptureLoaded();
            }
            rebuildMenuPanel();
            return;
        }
        if (screen_ == AppScreen::PauseMenu) {
            screen_ = AppScreen::Racing;
            menuPanel_.visible = false;
            return;
        }
    }

    const bool triggerClicksButton =
        trigEdge && menuPanel_.hitPanel && !hitMiniMusicArea &&
        !menuPanel_.titleBarHovered && !menuPanel_.resizeHandleHovered &&
        !menuPanel_.titleBarDragging && !menuPanel_.resizeDragging;
    if (triggerClicksButton || primaryEdge) {
        activateMenuItem(menuPanel_.focusedIndex);
    }
}

void GameSession::stepMenuItemHorizontal(int index, int dir) {
    if (dir == 0 || index < 0 || index >= static_cast<int>(menuPanel_.buttons.size())) {
        return;
    }

    auto wrapMod = [](int value, int count) -> int {
        return ((value % count) + count) % count;
    };

    auto rebuildKeepingFocus = [&]() {
        rebuildMenuPanel();
        if (!menuPanel_.buttons.empty()) {
            menuPanel_.focusedIndex = std::clamp(
                index, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
            for (size_t i = 0; i < menuPanel_.buttons.size(); ++i) {
                menuPanel_.buttons[i].hovered = (static_cast<int>(i) == menuPanel_.focusedIndex);
            }
        }
    };

    switch (screen_) {
        case AppScreen::CustomizeCockpit: {
            auto& cc = config_.playerCarCustom;
            auto& cp = config_.cockpitCustom;
            const auto items = cockpitStudioItemsForCategory(cockpitMenuCategory_);
            if (index == 0) {
                cockpitMenuCategory_ = wrapMod(cockpitMenuCategory_ + dir, kCockpitCategoryCount);
                rebuildKeepingFocus();
                break;
            }
            const int itemIdx = index - 1;
            if (itemIdx >= 0 && itemIdx < static_cast<int>(items.size())) {
                switch (items[static_cast<size_t>(itemIdx)]) {
                    case CockpitStudioItem::SteeringWheel:
                        cc.useCustomInterior = true;
                        cc.steeringWheelStyle = static_cast<SteeringWheelStyle>(
                            wrapMod(static_cast<int>(cc.steeringWheelStyle) + dir,
                                    static_cast<int>(kSteeringWheelStyleCount)));
                        break;
                    case CockpitStudioItem::RacingGloves:
                        cp.gloveStyle = static_cast<GloveStyle>(
                            wrapMod(static_cast<int>(cp.gloveStyle) + dir,
                                    static_cast<int>(kGloveStyleCount)));
                        break;
                    case CockpitStudioItem::MirrorCharm:
                        cp.mirrorCharm = static_cast<MirrorCharmStyle>(
                            wrapMod(static_cast<int>(cp.mirrorCharm) + dir,
                                    static_cast<int>(kMirrorCharmStyleCount)));
                        triggerCharmImpulse(dir > 0 ? 2.8f : -2.8f, 0.95f);
                        break;
                    case CockpitStudioItem::DashMaterial:
                        cc.useCustomInterior = true;
                        cc.interiorDashMaterial = static_cast<InteriorDashMaterial>(
                            wrapMod(static_cast<int>(cc.interiorDashMaterial) + dir,
                                    static_cast<int>(kInteriorDashMaterialCount)));
                        break;
                    case CockpitStudioItem::DashColor: {
                        const int nextIdx = wrapMod(findInteriorPresetIndex(cc.interiorDashRgb) + dir,
                                                    static_cast<int>(kInteriorPresets.size()));
                        cc.useCustomInterior = true;
                        cc.interiorDashRgb = kInteriorPresets[static_cast<size_t>(nextIdx)].rgb;
                        break;
                    }
                    case CockpitStudioItem::TrimStitch: {
                        const int nextIdx = wrapMod(findInteriorPresetIndex(cc.interiorAccentRgb) + dir,
                                                    static_cast<int>(kInteriorPresets.size()));
                        cc.useCustomInterior = true;
                        cc.interiorAccentRgb = kInteriorPresets[static_cast<size_t>(nextIdx)].rgb;
                        break;
                    }
                    case CockpitStudioItem::ClusterBacklight:
                        cp.clusterTheme = static_cast<ClusterTheme>(
                            wrapMod(static_cast<int>(cp.clusterTheme) + dir,
                                    static_cast<int>(kClusterThemeCount)));
                        cockpitTelemetry_.clusterTheme = cp.clusterTheme;
                        break;
                    case CockpitStudioItem::SwitchPanel:
                        cp.switchStyle = static_cast<SwitchPanelStyle>(
                            wrapMod(static_cast<int>(cp.switchStyle) + dir,
                                    static_cast<int>(kSwitchPanelStyleCount)));
                        break;
                    case CockpitStudioItem::ShifterStyle:
                        cp.shifterStyle = static_cast<ShifterBaseStyle>(
                            wrapMod(static_cast<int>(cp.shifterStyle) + dir,
                                    static_cast<int>(kShifterBaseStyleCount)));
                        break;
                    case CockpitStudioItem::ShiftKnob:
                        cp.shiftKnobStyle = static_cast<ShiftKnobStyle>(
                            wrapMod(static_cast<int>(cp.shiftKnobStyle) + dir,
                                    static_cast<int>(kShiftKnobStyleCount)));
                        break;
                    case CockpitStudioItem::SeatStyle:
                        cp.seatStyle = static_cast<SeatStyleOverride>(
                            wrapMod(static_cast<int>(cp.seatStyle) + dir,
                                    static_cast<int>(kSeatStyleCount)));
                        break;
                    case CockpitStudioItem::SeatColor: {
                        const int nextIdx = wrapMod(findInteriorPresetIndex(cc.interiorSeatRgb) + dir,
                                                    static_cast<int>(kInteriorPresets.size()));
                        cc.useCustomInterior = true;
                        cc.interiorSeatRgb = kInteriorPresets[static_cast<size_t>(nextIdx)].rgb;
                        break;
                    }
                    case CockpitStudioItem::RollCage:
                        cp.rollCageMode = static_cast<RollCageMode>(
                            wrapMod(static_cast<int>(cp.rollCageMode) + dir,
                                    static_cast<int>(kRollCageModeCount)));
                        break;
                    case CockpitStudioItem::RollCageColor: {
                        const int nextIdx = wrapMod(findInteriorPresetIndex(cc.interiorCageRgb) + dir,
                                                    static_cast<int>(kInteriorPresets.size()));
                        cc.useCustomInterior = true;
                        cc.interiorCageRgb = kInteriorPresets[static_cast<size_t>(nextIdx)].rgb;
                        break;
                    }
                    case CockpitStudioItem::TripleGaugePod:
                        cp.accTripleGaugePod = !cp.accTripleGaugePod;
                        break;
                    case CockpitStudioItem::LapTimer:
                        cp.accLapTimer = !cp.accLapTimer;
                        break;
                    case CockpitStudioItem::ShiftLight:
                        cp.accShiftLightBar = !cp.accShiftLightBar;
                        break;
                    case CockpitStudioItem::DashTrophy:
                        cp.accDashTrophy = !cp.accDashTrophy;
                        break;
                }
                saveSettings();
                rebuildKeepingFocus();
            }
            break;
        }
        case AppScreen::CustomizeCar: {
            auto& cc = config_.playerCarCustom;
            switch (index) {
                case 0:
                    cc.useCustomPaint = !cc.useCustomPaint;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 1: {
                    const int nextIdx = wrapMod(findPaintPresetIndex(cc.paintRgb) + dir,
                                                static_cast<int>(kPaintPresets.size()));
                    cc.useCustomPaint = true;
                    cc.paintRgb = kPaintPresets[static_cast<size_t>(nextIdx)].rgb;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                case 2:
                    cc.paintFinish = static_cast<PaintFinish>(
                        wrapMod(static_cast<int>(cc.paintFinish) + dir, 5));
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 3:
                    cc.rimStyle = static_cast<RimStyle>(
                        wrapMod(static_cast<int>(cc.rimStyle) + dir,
                                static_cast<int>(kRimStyleCount)));
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 4:
                    cc.rimFinish = static_cast<RimFinish>(
                        wrapMod(static_cast<int>(cc.rimFinish) + dir,
                                static_cast<int>(kRimFinishCount)));
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 5:
                    cc.tireSidewallStyle = static_cast<TireSidewallStyle>(
                        wrapMod(static_cast<int>(cc.tireSidewallStyle) + dir,
                                static_cast<int>(kTireSidewallStyleCount)));
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 6:
                    cc.caliperColor = static_cast<CaliperColor>(
                        wrapMod(static_cast<int>(cc.caliperColor) + dir,
                                static_cast<int>(kCaliperColorCount)));
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 7: {
                    const int builtinSlots = kBuiltinDecalMaxIndex + 1;
                    const int numCustom = static_cast<int>(customDecalFiles_.size());
                    int slot = 0;
                    if (!cc.decalPath.empty()) {
                        auto it = std::find(customDecalFiles_.begin(), customDecalFiles_.end(), cc.decalPath);
                        slot = (it != customDecalFiles_.end())
                                   ? (builtinSlots + static_cast<int>(std::distance(customDecalFiles_.begin(), it)))
                                   : 0;
                    } else {
                        slot = std::clamp(cc.builtinDecalIndex, 0, kBuiltinDecalMaxIndex);
                    }
                    const int totalSlots = builtinSlots + numCustom;
                    const int nextSlot = wrapMod(slot + dir, totalSlots);
                    if (nextSlot < builtinSlots) {
                        cc.decalPath.clear();
                        cc.builtinDecalIndex = nextSlot;
                    } else {
                        cc.builtinDecalIndex = 0;
                        cc.decalPath = customDecalFiles_[static_cast<size_t>(nextSlot - builtinSlots)];
                    }
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                case 8:
                    cc.customDecalNumber = wrapMod(cc.customDecalNumber + dir, 100);
                    cc.decalPath.clear();
                    cc.builtinDecalIndex = kBuiltinDecalMaxIndex;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 11:
                    cc.decalPlacement = static_cast<DecalPlacement>(
                        wrapMod(static_cast<int>(cc.decalPlacement) + dir, 4));
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 12: {
                    constexpr std::array<float, 3> kScales = {0.70f, 1.00f, 1.30f};
                    int cur = (cc.decalScale < 0.85f) ? 0 : ((cc.decalScale < 1.15f) ? 1 : 2);
                    cc.decalScale = kScales[static_cast<size_t>(wrapMod(cur + dir, 3))];
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                default:
                    break;
            }
            break;
        }
        case AppScreen::MainMenu: {
            switch (index) {
                case 1:
                    config_.mode = static_cast<GameMode>((static_cast<int>(config_.mode) + 1) % 4);
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 7: {
                    constexpr std::array<uint8_t, 3> kLaps = {2, 3, 5};
                    int cur = (config_.totalLaps == 2) ? 0 : ((config_.totalLaps == 3) ? 1 : 2);
                    config_.totalLaps = kLaps[static_cast<size_t>(wrapMod(cur + dir, 3))];
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                case 8:
                    config_.aiOpponentCount = static_cast<uint8_t>(
                        wrapMod(static_cast<int>(config_.aiOpponentCount) + dir, 6));
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 9:
                    config_.autoTransmission = !config_.autoTransmission;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 12: {
                    constexpr std::array<float, 8> kScales = {0.80f, 1.00f, 1.20f, 1.40f, 1.60f, 1.80f, 2.00f, 2.20f};
                    int bestIdx = 1;
                    float bestDiff = 999.0f;
                    for (int si = 0; si < static_cast<int>(kScales.size()); ++si) {
                        const float d = std::abs(menuPanel_.windowScale - kScales[static_cast<size_t>(si)]);
                        if (d < bestDiff) {
                            bestDiff = d;
                            bestIdx = si;
                        }
                    }
                    menuPanel_.windowScale = kScales[static_cast<size_t>(wrapMod(bestIdx + dir, static_cast<int>(kScales.size())))];
                    applyMenuWindowTransform();
                    rebuildKeepingFocus();
                    break;
                }
                default:
                    break;
            }
            break;
        }
        case AppScreen::OptionsMenu: {
            switch (index) {
                case 0:
                    config_.autoTransmission = !config_.autoTransmission;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 1:
                    config_.steeringMode = static_cast<SteeringMode>(
                        wrapMod(static_cast<int>(config_.steeringMode) + dir, 3));
                    vrInput_.setSteeringMode(config_.steeringMode);
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 2:
                    config_.stabilityControlEnabled = !config_.stabilityControlEnabled;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 3: {
                    constexpr std::array<float, 4> kSens = {0.35f, 0.55f, 0.75f, 1.00f};
                    int cur = 1;
                    if (config_.virtualWheelSensitivity < 0.45f) cur = 0;
                    else if (config_.virtualWheelSensitivity < 0.65f) cur = 1;
                    else if (config_.virtualWheelSensitivity < 0.90f) cur = 2;
                    else cur = 3;
                    config_.virtualWheelSensitivity = kSens[static_cast<size_t>(wrapMod(cur + dir, 4))];
                    vrInput_.setVirtualWheelSensitivity(config_.virtualWheelSensitivity);
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                case 4:
                    config_.comfort.horizonLockEnabled = !config_.comfort.horizonLockEnabled;
                    config_.comfort.vignetteEnabled = config_.comfort.horizonLockEnabled;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 5:
                    config_.useMph = !config_.useMph;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 6: {
                    int pct = static_cast<int>(std::llround(config_.musicVolume * 10.0f));
                    pct = std::clamp(pct + dir, 0, 10);
                    config_.musicVolume = static_cast<float>(pct) * 0.1f;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                case 7: {
                    int pct = static_cast<int>(std::llround(config_.sfxVolume * 10.0f));
                    pct = std::clamp(pct + dir, 0, 10);
                    config_.sfxVolume = static_cast<float>(pct) * 0.1f;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                case 8:
                    config_.showFirstRaceHints = !config_.showFirstRaceHints;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 10:
                    config_.showRaceHud = !config_.showRaceHud;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 11:
                    if (config_.raceCamera == RaceCameraView::Cockpit) {
                        config_.raceCamera = RaceCameraView::Bumper;
                    } else if (config_.raceCamera == RaceCameraView::Bumper) {
                        config_.raceCamera = RaceCameraView::Chase;
                    } else {
                        config_.raceCamera = RaceCameraView::Cockpit;
                    }
                    cockpitCfg_.driverEyeLocal = (config_.raceCamera == RaceCameraView::Chase)
                                                     ? cockpitCfg_.chaseEyeLocal
                                                     : ((config_.raceCamera == RaceCameraView::Bumper)
                                                            ? cockpitCfg_.bumperEyeLocal
                                                            : cockpitCfg_.cockpitEyeLocal);
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 12: {
                    constexpr std::array<float, 8> kScales = {0.80f, 1.00f, 1.20f, 1.40f, 1.60f, 1.80f, 2.00f, 2.20f};
                    int bestIdx = 1;
                    float bestDiff = 999.0f;
                    for (int si = 0; si < static_cast<int>(kScales.size()); ++si) {
                        const float d = std::abs(menuPanel_.windowScale - kScales[static_cast<size_t>(si)]);
                        if (d < bestDiff) {
                            bestDiff = d;
                            bestIdx = si;
                        }
                    }
                    menuPanel_.windowScale = kScales[static_cast<size_t>(wrapMod(bestIdx + dir, static_cast<int>(kScales.size())))];
                    applyMenuWindowTransform();
                    rebuildKeepingFocus();
                    break;
                }
                default:
                    break;
            }
            break;
        }
        case AppScreen::CarSelect: {
            constexpr int kCarListVisibleRows = 9;
            std::vector<std::string> makers = {"ALL"};
            for (const auto& c : availableCars_) {
                if (isKnownTrophyCarSpec(c)) continue;
                const std::string mk = c.maker.empty() ? std::string("Other") : c.maker;
                if (std::find(makers.begin() + 1, makers.end(), mk) == makers.end()) {
                    makers.push_back(mk);
                }
            }
            if (makers.size() > 2) {
                std::sort(makers.begin() + 1, makers.end());
            }
            carMakerFilterIndex_ = std::clamp(carMakerFilterIndex_, 0, static_cast<int>(makers.size()) - 1);
            if (index == 0) {
                carMakerFilterIndex_ = wrapMod(carMakerFilterIndex_ + dir, static_cast<int>(makers.size()));
                menuScrollOffset_ = 0;
                carListScrollAccum_ = 0.0f;
                carListPreviewedId_ = 0xFFFFu;
                rebuildKeepingFocus();
            } else {
                int total = 0;
                for (const auto& c : availableCars_) {
                    if (isKnownTrophyCarSpec(c)) continue;
                    const std::string mk = c.maker.empty() ? std::string("Other") : c.maker;
                    if (carMakerFilterIndex_ == 0 || mk == makers[static_cast<size_t>(carMakerFilterIndex_)]) {
                        ++total;
                    }
                }
                const int maxOffset = std::max(0, total - kCarListVisibleRows);
                menuScrollOffset_ = std::clamp(menuScrollOffset_ + dir * kCarListVisibleRows, 0, maxOffset);
                rebuildKeepingFocus();
            }
            break;
        }
        case AppScreen::Showroom: {
            if (index == 0 || index == 1) {
                activateMenuItem(dir > 0 ? 0 : 1);
            } else if (index == 2 && !availableCars_.empty()) {
                for (const auto& c : availableCars_) {
                    if (c.id == config_.selectedCarId) {
                        const int colors = std::max<int>(1, c.numColors);
                        config_.selectedColorIndex = static_cast<uint8_t>(
                            wrapMod(static_cast<int>(config_.selectedColorIndex) + dir, colors));
                        ensureShowroomCarLoaded();
                        saveSettings();
                        rebuildKeepingFocus();
                        break;
                    }
                }
            }
            break;
        }
        case AppScreen::MusicPlayer: {
            if (index == 3) {
                int pct = static_cast<int>(std::llround(config_.musicVolume * 10.0f));
                pct = std::clamp(pct + dir, 0, 10);
                config_.musicVolume = static_cast<float>(pct) * 0.1f;
                saveSettings();
                rebuildKeepingFocus();
            } else if (index == 1 || index == 2) {
                selectAdjacentMusicTrack(dir);
                saveSettings();
                rebuildKeepingFocus();
            } else if (!musicTracks_.empty()) {
                const int totalPages = std::max(
                    1, (static_cast<int>(musicTracks_.size()) + kMusicTracksPerPage - 1) / kMusicTracksPerPage);
                musicLibraryPage_ = wrapMod(musicLibraryPage_ + dir, totalPages);
                rebuildKeepingFocus();
            }
            break;
        }
        default:
            break;
    }
}

void GameSession::activateMenuItem(int index) {
    if (index < 0 || index >= static_cast<int>(menuPanel_.buttons.size())) {
        return;
    }

    auto rebuildKeepingFocus = [&]() {
        rebuildMenuPanel();
        if (!menuPanel_.buttons.empty()) {
            menuPanel_.focusedIndex = std::clamp(
                index, 0, static_cast<int>(menuPanel_.buttons.size()) - 1);
            for (size_t i = 0; i < menuPanel_.buttons.size(); ++i) {
                menuPanel_.buttons[i].hovered = (static_cast<int>(i) == menuPanel_.focusedIndex);
            }
        }
    };

    switch (screen_) {
        case AppScreen::DiscLocator: {
            tryLoadDisc();
            rebuildMenuPanel();
            break;
        }
        case AppScreen::TitleScreen: {
            switch (index) {
                case 0:
                    screen_ = AppScreen::MainMenu;
                    ensureShowroomCarLoaded();
                    rebuildMenuPanel();
                    break;
                case 1:
                    screen_ = AppScreen::Showroom;
                    ensureShowroomCarLoaded();
                    rebuildMenuPanel();
                    break;
                case 2:
                    returnScreen_ = AppScreen::TitleScreen;
                    screen_ = AppScreen::CustomizeCar;
                    ensureShowroomCarLoaded();
                    rebuildMenuPanel();
                    break;
                case 3:
                    musicReturnScreen_ = AppScreen::TitleScreen;
                    screen_ = AppScreen::MusicPlayer;
                    rebuildMenuPanel();
                    break;
                case 4:
                    returnScreen_ = AppScreen::TitleScreen;
                    screen_ = AppScreen::ControlsTutorial;
                    rebuildMenuPanel();
                    break;
                case 5:
                    returnScreen_ = AppScreen::TitleScreen;
                    screen_ = AppScreen::OptionsMenu;
                    rebuildMenuPanel();
                    break;
                default:
                    break;
            }
            break;
        }
        case AppScreen::MainMenu: {
            switch (index) {
                case 0:
                    beginRaceLoad();
                    break;
                case 1:
                    config_.mode = static_cast<GameMode>((static_cast<int>(config_.mode) + 1) % 4);
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 2:
                    returnScreen_ = AppScreen::MainMenu;
                    menuScrollOffset_ = 0;
                    carListScrollAccum_ = 0.0f;
                    carListPreviewedId_ = 0xFFFFu;
                    screen_ = AppScreen::CarSelect;
                    ensureShowroomCarLoaded();
                    rebuildMenuPanel();
                    break;
                case 3:
                    menuScrollOffset_ = 0;
                    screen_ = AppScreen::CourseSelect;
                    rebuildMenuPanel();
                    break;
                case 4:
                    returnScreen_ = AppScreen::MainMenu;
                    screen_ = AppScreen::CustomizeCar;
                    ensureShowroomCarLoaded();
                    rebuildMenuPanel();
                    break;
                case 5:
                    returnScreen_ = AppScreen::MainMenu;
                    screen_ = AppScreen::CustomizeCockpit;
                    ensurePreviewCockpitCarLoaded();
                    triggerCharmImpulse(1.8f, 0.5f);
                    rebuildMenuPanel();
                    break;
                case 6:
                    musicReturnScreen_ = AppScreen::MainMenu;
                    screen_ = AppScreen::MusicPlayer;
                    rebuildMenuPanel();
                    break;
                case 7:
                    if (config_.totalLaps == 2) {
                        config_.totalLaps = 3;
                    } else if (config_.totalLaps == 3) {
                        config_.totalLaps = 5;
                    } else {
                        config_.totalLaps = 2;
                    }
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 8:
                    config_.aiOpponentCount = static_cast<uint8_t>((config_.aiOpponentCount + 1) % 6);
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 9:
                    config_.autoTransmission = !config_.autoTransmission;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 10:
                    returnScreen_ = AppScreen::MainMenu;
                    screen_ = AppScreen::ControlsTutorial;
                    rebuildMenuPanel();
                    break;
                case 11:
                    screen_ = AppScreen::TitleScreen;
                    ensureTitleSculptureLoaded();
                    rebuildMenuPanel();
                    break;
                default:
                    break;
            }
            break;
        }
        case AppScreen::Showroom: {
            std::vector<size_t> drivableIndices;
            drivableIndices.reserve(availableCars_.size());
            int curPos = 0;
            for (size_t i = 0; i < availableCars_.size(); ++i) {
                if (!isKnownTrophyCarSpec(availableCars_[i])) {
                    if (availableCars_[i].id == config_.selectedCarId) {
                        curPos = static_cast<int>(drivableIndices.size());
                    }
                    drivableIndices.push_back(i);
                }
            }
            if (drivableIndices.empty()) {
                screen_ = AppScreen::TitleScreen;
                ensureTitleSculptureLoaded();
                rebuildMenuPanel();
                break;
            }
            switch (index) {
                case 0:
                    curPos = (curPos + 1) % static_cast<int>(drivableIndices.size());
                    config_.selectedCarId = availableCars_[drivableIndices[static_cast<size_t>(curPos)]].id;
                    config_.selectedColorIndex = 0;
                    ensureShowroomCarLoaded();
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 1:
                    curPos = (curPos + static_cast<int>(drivableIndices.size()) - 1) %
                             static_cast<int>(drivableIndices.size());
                    config_.selectedCarId = availableCars_[drivableIndices[static_cast<size_t>(curPos)]].id;
                    config_.selectedColorIndex = 0;
                    ensureShowroomCarLoaded();
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 2: {
                    const auto& carSpec = availableCars_[drivableIndices[static_cast<size_t>(curPos)]];
                    const uint8_t colors = std::max<uint8_t>(1, carSpec.numColors);
                    config_.selectedColorIndex = static_cast<uint8_t>((config_.selectedColorIndex + 1) % colors);
                    ensureShowroomCarLoaded();
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                }
                case 3:
                    returnScreen_ = AppScreen::Showroom;
                    menuScrollOffset_ = 0;
                    carListScrollAccum_ = 0.0f;
                    carListPreviewedId_ = 0xFFFFu;
                    screen_ = AppScreen::CarSelect;
                    ensureShowroomCarLoaded();
                    rebuildMenuPanel();
                    break;
                case 4:
                    returnScreen_ = AppScreen::Showroom;
                    screen_ = AppScreen::CustomizeCar;
                    rebuildMenuPanel();
                    break;
                case 5:
                    returnScreen_ = AppScreen::Showroom;
                    screen_ = AppScreen::CustomizeCockpit;
                    ensurePreviewCockpitCarLoaded();
                    triggerCharmImpulse(1.8f, 0.5f);
                    rebuildMenuPanel();
                    break;
                case 6:
                    showroomSpinEnabled_ = !showroomSpinEnabled_;
                    rebuildKeepingFocus();
                    break;
                case 7:
                    beginRaceLoad();
                    break;
                case 8:
                    screen_ = AppScreen::TitleScreen;
                    ensureTitleSculptureLoaded();
                    rebuildMenuPanel();
                    break;
                default:
                    break;
            }
            break;
        }
        case AppScreen::CustomizeCockpit: {
            const auto items = cockpitStudioItemsForCategory(cockpitMenuCategory_);
            const int itemCount = static_cast<int>(items.size());
            const int footerStart = 1 + itemCount;
            if (index == 0 || (index >= 1 && index < footerStart)) {
                stepMenuItemHorizontal(index, +1);
            } else {
                int f = index - footerStart;
                if (!hasActiveRace_) {
                    if (f == 0) {
                        screen_ = AppScreen::CustomizeCar;
                        ensureShowroomCarLoaded();
                        rebuildMenuPanel();
                        break;
                    }
                    --f;
                }
                if (f == 0) {
                    config_.cockpitCustom = CockpitCustomization{};
                    auto& cc = config_.playerCarCustom;
                    cc.useCustomInterior = false;
                    cc.interiorDashMaterial = InteriorDashMaterial::Stock;
                    cc.interiorDashRgb = {0.11f, 0.12f, 0.14f};
                    cc.interiorAccentRgb = {0.85f, 0.16f, 0.16f};
                    cc.interiorSeatRgb = {0.14f, 0.14f, 0.16f};
                    cc.interiorCageRgb = {0.82f, 0.84f, 0.88f};
                    cc.steeringWheelStyle = SteeringWheelStyle::Auto;
                    cockpitTelemetry_.clusterTheme = config_.cockpitCustom.clusterTheme;
                    saveSettings();
                    rebuildKeepingFocus();
                } else if (f == 1) {
                    screen_ = returnScreen_;
                    if (screen_ == AppScreen::TitleScreen) {
                        ensureTitleSculptureLoaded();
                    }
                    rebuildMenuPanel();
                }
            }
            break;
        }
        case AppScreen::CustomizeCar: {
            auto& cc = config_.playerCarCustom;
            switch (index) {
                case 0:
                    cc.useCustomPaint = !cc.useCustomPaint;
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 1:
                case 2:
                case 3:
                case 4:
                case 5:
                case 6:
                case 7:
                case 8:
                    stepMenuItemHorizontal(index, +1);
                    break;
                case 9:
                    if (onRequestPickDecalImage) {
                        menuPanel_.statusBanner = "Opening Quest Files image picker...";
                        onRequestPickDecalImage();
                    } else {
                        menuPanel_.statusBanner =
                            "Copy PNG/JPG to custom_decals/ or /sdcard/Download, then tap Scan!";
                    }
                    break;
                case 10:
                    refreshCustomMedia(true);
                    rebuildKeepingFocus();
                    menuPanel_.statusBanner = "Scanned Quest Downloads & Pictures: " +
                                              std::to_string(customDecalFiles_.size()) + " logos found";
                    break;
                case 11:
                case 12:
                    stepMenuItemHorizontal(index, +1);
                    break;
                case 13:
                    screen_ = AppScreen::CustomizeCockpit;
                    ensurePreviewCockpitCarLoaded();
                    triggerCharmImpulse(1.8f, 0.5f);
                    rebuildMenuPanel();
                    break;
                case 14:
                    cc = CarCustomization{};
                    saveSettings();
                    rebuildKeepingFocus();
                    break;
                case 15:
                    screen_ = returnScreen_;
                    if (screen_ == AppScreen::TitleScreen) {
                        ensureTitleSculptureLoaded();
                    }
                    rebuildMenuPanel();
                    break;
                default:
                    break;
            }
            break;
        }
        case AppScreen::MusicPlayer: {
            auto selectTrackPos = [&](int pos) {
                if (musicTracks_.empty()) {
                    return;
                }
                const int n = static_cast<int>(musicTracks_.size());
                const int wrapped = ((pos % n) + n) % n;
                const auto& tr = musicTracks_[static_cast<size_t>(wrapped)];
                if (tr.isCustomFile) {
                    config_.selectedCustomMusicPath = tr.filePath;
                } else {
                    config_.selectedCustomMusicPath.clear();
                    config_.selectedMusicTrackIndex = tr.index;
                }
                musicLibraryPage_ = wrapped / kMusicTracksPerPage;
                musicPauseRequested_ = false;
                musicPauseToggleDirty_ = true;
                musicSelectionDirty_ = true;
                saveSettings();
            };

            const int totalTracks = static_cast<int>(musicTracks_.size());
            const int totalPages = std::max(1, (totalTracks + kMusicTracksPerPage - 1) / kMusicTracksPerPage);
            musicLibraryPage_ = std::clamp(musicLibraryPage_, 0, totalPages - 1);
            const int pageStart = musicLibraryPage_ * kMusicTracksPerPage;
            const int shown = std::min(kMusicTracksPerPage, std::max(0, totalTracks - pageStart));
            const int pageBtnIdx = 6 + shown;
            const int backBtnIdx = pageBtnIdx + 1;

            if (index == 0) {
                musicPauseRequested_ = !musicPauseRequested_;
                musicPauseToggleDirty_ = true;
                rebuildKeepingFocus();
            } else if (index == 1) {
                selectAdjacentMusicTrack(+1);
                saveSettings();
                rebuildKeepingFocus();
            } else if (index == 2) {
                selectAdjacentMusicTrack(-1);
                saveSettings();
                rebuildKeepingFocus();
            } else if (index == 3) {
                int pct = static_cast<int>(std::llround(config_.musicVolume * 10.0f));
                pct = (pct + 1) % 11;
                config_.musicVolume = static_cast<float>(pct) * 0.1f;
                saveSettings();
                rebuildKeepingFocus();
            } else if (index == 4) {
                if (onRequestPickMusicFile) {
                    menuPanel_.statusBanner = "Opening Quest Files audio picker...";
                    onRequestPickMusicFile();
                } else {
                    menuPanel_.statusBanner =
                        "Copy MP3/WAV to custom_music/ or /sdcard/Music, then tap Scan!";
                }
            } else if (index == 5) {
                refreshCustomMedia(true);
                rebuildKeepingFocus();
                menuPanel_.statusBanner = "Scanned Quest Music & Downloads (" +
                                          std::to_string(musicTracks_.size()) + " tracks total)";
            } else if (index >= 6 && index < 6 + shown) {
                selectTrackPos(pageStart + (index - 6));
                rebuildKeepingFocus();
            } else if (index == pageBtnIdx) {
                musicLibraryPage_ = (musicLibraryPage_ + 1) % totalPages;
                rebuildMenuPanel();
                const int newPageStart = musicLibraryPage_ * kMusicTracksPerPage;
                const int newShown = std::min(kMusicTracksPerPage, std::max(0, totalTracks - newPageStart));
                const int newPageBtnIdx = std::min(6 + newShown, static_cast<int>(menuPanel_.buttons.size()) - 1);
                menuPanel_.focusedIndex = newPageBtnIdx;
                for (size_t i = 0; i < menuPanel_.buttons.size(); ++i) {
                    menuPanel_.buttons[i].hovered = (static_cast<int>(i) == menuPanel_.focusedIndex);
                }
            } else if (index == backBtnIdx) {
                screen_ = musicReturnScreen_;
                if (screen_ == AppScreen::TitleScreen) {
                    ensureTitleSculptureLoaded();
                }
                rebuildMenuPanel();
            }
            break;
        }
        case AppScreen::ControlsTutorial: {
            screen_ = returnScreen_;
            if (screen_ == AppScreen::TitleScreen) {
                ensureTitleSculptureLoaded();
            }
            rebuildMenuPanel();
            break;
        }
        case AppScreen::OptionsMenu: {
            if ((index >= 0 && index <= 8) || index == 10 || index == 11 || index == 12) {
                stepMenuItemHorizontal(index, +1);
            } else if (index == 9) {
                vrInput_.resetSeat();
                rebuildKeepingFocus();
            } else if (index == 13) {
                resetMenuWindowTransform();
                rebuildKeepingFocus();
            } else if (index == 14) {
                screen_ = returnScreen_;
                if (screen_ == AppScreen::TitleScreen) {
                    ensureTitleSculptureLoaded();
                }
                rebuildMenuPanel();
            }
            break;
        }
        case AppScreen::CarSelect: {
            constexpr int kCarListVisibleRows = 9;
            std::vector<std::string> makers = {"ALL"};
            for (const auto& c : availableCars_) {
                if (isKnownTrophyCarSpec(c)) continue;
                const std::string mk = c.maker.empty() ? std::string("Other") : c.maker;
                if (std::find(makers.begin() + 1, makers.end(), mk) == makers.end()) {
                    makers.push_back(mk);
                }
            }
            if (makers.size() > 2) {
                std::sort(makers.begin() + 1, makers.end());
            }
            carMakerFilterIndex_ = std::clamp(carMakerFilterIndex_, 0, static_cast<int>(makers.size()) - 1);

            std::vector<size_t> filteredIndices;
            filteredIndices.reserve(availableCars_.size());
            for (size_t i = 0; i < availableCars_.size(); ++i) {
                if (isKnownTrophyCarSpec(availableCars_[i])) continue;
                const std::string mk = availableCars_[i].maker.empty() ? std::string("Other") : availableCars_[i].maker;
                if (carMakerFilterIndex_ == 0 || mk == makers[static_cast<size_t>(carMakerFilterIndex_)]) {
                    filteredIndices.push_back(i);
                }
            }
            const int total = static_cast<int>(filteredIndices.size());
            const int maxOffset = std::max(0, total - kCarListVisibleRows);
            menuScrollOffset_ = std::clamp(menuScrollOffset_, 0, maxOffset);
            const int shown = std::min(kCarListVisibleRows, std::max(0, total - menuScrollOffset_));

            if (index == 0) {
                stepMenuItemHorizontal(0, +1);
            } else if (index >= 1 && index <= shown) {
                const auto& picked = availableCars_[filteredIndices[static_cast<size_t>(menuScrollOffset_ + index - 1)]];
                if (carListPreviewedId_ != picked.id) {
                    carListPreviewedId_ = picked.id;
                    config_.selectedCarId = picked.id;
                    config_.selectedColorIndex = 0;
                    ensureShowroomCarLoaded();
                    saveSettings();
                    rebuildKeepingFocus();
                    const std::string carName = picked.name.empty() ? picked.code : picked.name;
                    menuPanel_.statusBanner = "Previewing " + carName + " below — click again to confirm or press B/Done!";
                } else {
                    carListPreviewedId_ = 0xFFFFu;
                    screen_ = (returnScreen_ == AppScreen::Showroom) ? AppScreen::Showroom : AppScreen::MainMenu;
                    if (screen_ == AppScreen::Showroom) {
                        ensureShowroomCarLoaded();
                    }
                    rebuildMenuPanel();
                }
            } else {
                carListPreviewedId_ = 0xFFFFu;
                screen_ = (returnScreen_ == AppScreen::Showroom) ? AppScreen::Showroom : AppScreen::MainMenu;
                if (screen_ == AppScreen::Showroom) {
                    ensureShowroomCarLoaded();
                }
                rebuildMenuPanel();
            }
            break;
        }
        case AppScreen::CourseSelect: {
            const int total = static_cast<int>(availableCourses_.size());
            const int shown = std::min(kPageSize, std::max(0, total - menuScrollOffset_));
            if (index < shown) {
                config_.selectedCourseId = availableCourses_[menuScrollOffset_ + index].id;
                saveSettings();
                screen_ = AppScreen::MainMenu;
                rebuildMenuPanel();
            } else if (index == shown) {
                menuScrollOffset_ = (menuScrollOffset_ + kPageSize < total)
                                        ? (menuScrollOffset_ + kPageSize)
                                        : 0;
                rebuildMenuPanel();
            } else {
                screen_ = AppScreen::MainMenu;
                rebuildMenuPanel();
            }
            break;
        }
        case AppScreen::PauseMenu: {
            switch (index) {
                case 0:
                    screen_ = AppScreen::Racing;
                    menuPanel_.visible = false;
                    break;
                case 1:
                    returnScreen_ = AppScreen::PauseMenu;
                    screen_ = AppScreen::CustomizeCar;
                    ensureShowroomCarLoaded();
                    rebuildMenuPanel();
                    break;
                case 2:
                    returnScreen_ = AppScreen::PauseMenu;
                    screen_ = AppScreen::CustomizeCockpit;
                    triggerCharmImpulse(1.8f, 0.5f);
                    rebuildMenuPanel();
                    break;
                case 3:
                    returnScreen_ = AppScreen::PauseMenu;
                    screen_ = AppScreen::ControlsTutorial;
                    rebuildMenuPanel();
                    break;
                case 4:
                    returnScreen_ = AppScreen::PauseMenu;
                    screen_ = AppScreen::OptionsMenu;
                    rebuildMenuPanel();
                    break;
                case 5:
                    musicReturnScreen_ = AppScreen::PauseMenu;
                    screen_ = AppScreen::MusicPlayer;
                    rebuildMenuPanel();
                    break;
                case 6:
                    vrInput_.tryManualRecenter(lastHeadPose_);
                    rebuildKeepingFocus();
                    break;
                case 7:
                    beginRaceLoad();
                    break;
                case 8:
                    returnToMenu();
                    break;
                default:
                    break;
            }
            break;
        }
        case AppScreen::RaceFinished: {
            if (index == 0) {
                beginRaceLoad();
            } else {
                returnToMenu();
            }
            break;
        }
        default:
            break;
    }
}

void GameSession::rebuildMenuPanel() {
    menuPanel_.visible = true;
    menuPanel_.kind = MenuPanelKind::Standard;
    menuPanel_.windowMovable = true;
    menuPanel_.showWindowChrome = true;
    menuPanel_.titleBarHovered = false;
    menuPanel_.resizeHandleHovered = false;
    menuPanel_.miniMusicHoveredBtn = 0;
    menuPanel_.buttons.clear();
    menuPanel_.infoLines.clear();
    menuPanel_.loadingProgress = 0.0f;
    menuPanel_.loadingDetail.clear();
    menuPanel_.splashArtwork = nullptr;
    menuPanel_.backdropArtwork = titleBackdrop_.valid() ? &titleBackdrop_ : nullptr;
    menuPanel_.titleLogoArtwork = nullptr;
    menuPanel_.focusedIndex = 0;
    if (screen_ != lastRebuiltScreen_) {
        menuPanel_.hitPanel = false;
        forceHoverRefresh_ = true;
        lastRebuiltScreen_ = screen_;
    }

    // Populate compact top-right Mini Music Player deck state for all interactive VR menus
    menuPanel_.showMiniMusicPlayer =
        (screen_ != AppScreen::DiscLocator &&
         screen_ != AppScreen::BootSplash &&
         screen_ != AppScreen::Loading);
    menuPanel_.miniMusicPaused = musicPauseRequested_;
    {
        std::string curTrackTitle = "GT2 Track #" + std::to_string(config_.selectedMusicTrackIndex + 1);
        for (const auto& t : musicTracks_) {
            if (!config_.selectedCustomMusicPath.empty()) {
                if (t.isCustomFile && t.filePath == config_.selectedCustomMusicPath) {
                    curTrackTitle = t.title;
                    break;
                }
            } else if (!t.isCustomFile && t.index == config_.selectedMusicTrackIndex) {
                curTrackTitle = t.title;
                break;
            }
        }
        menuPanel_.miniMusicTrackTitle = curTrackTitle;
    }

    auto findCarSpec = [&](uint16_t id) -> const CarSpecInfo* {
        for (const auto& c : availableCars_) {
            if (c.id == id) {
                return &c;
            }
        }
        return nullptr;
    };
    auto findCourseSummary = [&](uint16_t id) -> const CourseSummary* {
        for (const auto& tr : availableCourses_) {
            if (tr.id == id) {
                return &tr;
            }
        }
        return nullptr;
    };

    switch (screen_) {
        case AppScreen::DiscLocator:
            menuPanel_.title = "Turismo2VR — Gran Turismo 2 (1999) Native Quest 3";
            menuPanel_.subtitle = "Retail PS1 Disc Required";
            menuPanel_.statusBanner = discStatusMessage_;
            menuPanel_.buttons.push_back({"Retry Disc Scan", "Scan Quest 3 storage for gt2_sim.bin", true, true, true});
            break;

        case AppScreen::BootSplash:
            menuPanel_.kind = MenuPanelKind::BootSplash;
            menuPanel_.title = "GRAN TURISMO";
            menuPanel_.subtitle = "THE REAL DRIVING SIMULATOR — VR EDITION";
            menuPanel_.statusBanner = discStatusMessage_;
            menuPanel_.splashArtwork = bootSplash_.valid() ? &bootSplash_ : nullptr;
            menuPanel_.infoLines.push_back("Authentic 1999 GT2 PS1 Assets & 60Hz Fixed-Point Physics");
            menuPanel_.infoLines.push_back("Press Trigger or A to continue...");
            break;

        case AppScreen::TitleScreen: {
            menuPanel_.kind = MenuPanelKind::Title;
            menuPanel_.titleLogoArtwork = titleLogo_.valid() ? &titleLogo_ : nullptr;
            menuPanel_.splashArtwork = bootSplash_.valid() ? &bootSplash_ : nullptr;
            menuPanel_.title = "GRAN TURISMO 2 VR";
            menuPanel_.subtitle = discStatusMessage_;
            menuPanel_.statusBanner = "Credits: " + std::to_string(config_.credits) + " Cr";
            menuPanel_.buttons.push_back({"GRAN TURISMO MODE", "Simulation, Arcade, Rally & Time Trial", true, true, true});
            menuPanel_.buttons.push_back({"GARAGE & SHOWROOM", std::to_string(drivableCarCount()) + " GT2 Cars & Factory Paints", false, false, true});
            menuPanel_.buttons.push_back({"CUSTOMIZE CAR", "Paint, Custom Logos & #00-#99", false, false, true});
            menuPanel_.buttons.push_back({"GT2 MUSIC DECK", "22 GT2 XA Tracks + MP3/WAV", false, false, true});
            menuPanel_.buttons.push_back({"DRIVING GUIDE", "Controls & Braking Tips", false, false, true});
            menuPanel_.buttons.push_back({"OPTION", "Camera, AT/MT, Assists & Audio", false, false, true});
            break;
        }

        case AppScreen::MainMenu: {
            const CarSpecInfo* car = findCarSpec(config_.selectedCarId);
            const CourseSummary* tr = findCourseSummary(config_.selectedCourseId);
            const std::string carName = car ? (car->name.empty() ? car->code : car->name)
                                            : ("Car #" + std::to_string(config_.selectedCarId));
            const uint8_t numColors = car ? std::max<uint8_t>(1, car->numColors) : 1;
            const std::string courseName = tr ? tr->name : ("Course #" + std::to_string(config_.selectedCourseId));

            const char* modeLabel = "Arcade Race";
            if (config_.mode == GameMode::TimeTrial) modeLabel = "Time Trial (Solo)";
            else if (config_.mode == GameMode::SimulationMode) modeLabel = "GT Simulation Mode";
            else if (config_.mode == GameMode::RallyMode) modeLabel = "GT2 Rally Mode";
            menuPanel_.titleLogoArtwork = titleLogo_.valid() ? &titleLogo_ : nullptr;
            menuPanel_.title = "GRAN TURISMO 2 — RACE SETUP";
            menuPanel_.subtitle = discStatusMessage_;
            menuPanel_.statusBanner = "Credits: " + std::to_string(config_.credits) + " Cr  |  Stick Left/Right steps values";

            menuPanel_.buttons.push_back({"START RACE", "Enter GT2 grid — Bumper / Chase cam", true, true, true});
            menuPanel_.buttons.push_back({
                std::string("Mode: ") + modeLabel,
                "Cycle Arcade / Simulation / Rally / Time Trial", false, false, true});
            menuPanel_.buttons.push_back({
                "Car: " + carName + " (Color " + std::to_string(config_.selectedColorIndex + 1) +
                    "/" + std::to_string(numColors) + ")",
                "Browse GT2.VOL " + std::to_string(drivableCarCount()) + "-car roster", false, false, true});
            menuPanel_.buttons.push_back({"Course: " + courseName, "Browse 41 GT2 circuits & rally stages", false, false, true});
            menuPanel_.buttons.push_back({"Customize Car", "Paint, wheels, brakes & liveries", false, false, true});
            menuPanel_.buttons.push_back({"Cockpit Studio", "1999 GT2 cabin, wheel, gloves & charms", false, false, true});
            menuPanel_.buttons.push_back({"Music Player", "Browse GT2 soundtrack + custom MP3/WAV", false, false, true});
            menuPanel_.buttons.push_back({
                "Laps: " + std::to_string(config_.totalLaps),
                "Left/Right: 2 / 3 / 5 laps", false, false, true});
            menuPanel_.buttons.push_back({
                "AI Opponents: " + std::to_string(config_.aiOpponentCount),
                "Left/Right: 0 to 5 rival cars", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Transmission: ") + (config_.autoTransmission ? "Automatic (AT)" : "Manual (MT)"),
                "Toggle AT / MT shifting", false, false, true});
            menuPanel_.buttons.push_back({"Controls Guide", "View Touch bindings & tips", false, false, true});
            menuPanel_.buttons.push_back({"Back to Title", "Return to Title Screen", false, false, true});
            break;
        }

        case AppScreen::CarSelect: {
            constexpr int kCarListVisibleRows = 9;
            std::vector<std::string> makers = {"ALL"};
            for (const auto& c : availableCars_) {
                if (isKnownTrophyCarSpec(c)) continue;
                const std::string mk = c.maker.empty() ? std::string("Other") : c.maker;
                if (std::find(makers.begin() + 1, makers.end(), mk) == makers.end()) {
                    makers.push_back(mk);
                }
            }
            if (makers.size() > 2) {
                std::sort(makers.begin() + 1, makers.end());
            }
            carMakerFilterIndex_ = std::clamp(carMakerFilterIndex_, 0, static_cast<int>(makers.size()) - 1);

            std::vector<size_t> filteredIndices;
            filteredIndices.reserve(availableCars_.size());
            for (size_t i = 0; i < availableCars_.size(); ++i) {
                if (isKnownTrophyCarSpec(availableCars_[i])) continue;
                const std::string mk = availableCars_[i].maker.empty() ? std::string("Other") : availableCars_[i].maker;
                if (carMakerFilterIndex_ == 0 || mk == makers[static_cast<size_t>(carMakerFilterIndex_)]) {
                    filteredIndices.push_back(i);
                }
            }

            const int total = static_cast<int>(filteredIndices.size());
            const int maxOffset = std::max(0, total - kCarListVisibleRows);
            menuScrollOffset_ = std::clamp(menuScrollOffset_, 0, maxOffset);
            const int shown = std::min(kCarListVisibleRows, std::max(0, total - menuScrollOffset_));
            const int firstNum = (total > 0) ? (menuScrollOffset_ + 1) : 0;
            const int lastNum = menuScrollOffset_ + shown;

            menuPanel_.title = "DEALERSHIP / CAR LIST (GT2.VOL)";
            menuPanel_.subtitle = "Maker: " + makers[static_cast<size_t>(carMakerFilterIndex_)] +
                                  "  (" + std::to_string(total) + " drivable cars)";
            menuPanel_.statusBanner = "Showing " + std::to_string(firstNum) + "-" + std::to_string(lastNum) +
                                      " of " + std::to_string(total) + " | Stick: Scroll | Click: Preview / Confirm";

            if (const CarSpecInfo* curCar = findCarSpec(config_.selectedCarId)) {
                menuPanel_.infoLines.push_back(
                    (carListPreviewedId_ == config_.selectedCarId ? "Previewing: " : "Selected: ") +
                    (curCar->name.empty() ? curCar->code : curCar->name));
                menuPanel_.infoLines.push_back("Maker: " + (curCar->maker.empty() ? std::string("GT2") : curCar->maker) +
                                               "  |  " + drivetrainLabel(curCar->drivetrain));
                menuPanel_.infoLines.push_back("Power: " + std::to_string(curCar->powerHp) + " HP  |  " +
                                               std::to_string(curCar->massKg) + " kg");
                menuPanel_.infoLines.push_back("Analog Up/Down: Smooth Scroll | Left/Right: Jump");
                menuPanel_.infoLines.push_back("1st Click: Preview Car | 2nd Click or B: Keep & Exit");
            }

            menuPanel_.buttons.push_back({
                "Maker Filter: " + makers[static_cast<size_t>(carMakerFilterIndex_)] +
                    " (" + std::to_string(total) + ")",
                "Stick Left/Right or Click: filter by manufacturer", false, false, true});

            for (int i = 0; i < shown; ++i) {
                const auto& c = availableCars_[filteredIndices[static_cast<size_t>(menuScrollOffset_ + i)]];
                const bool isPrev = (c.id == carListPreviewedId_);
                const bool isCur = (c.id == config_.selectedCarId);
                std::string label = c.name.empty() ? c.code : c.name;
                std::string sub = (isPrev ? "[PREVIEWING - CLICK TO CONFIRM] " : (isCur ? "[CURRENT] " : "")) +
                                  (c.maker.empty() ? std::string("GT2") : c.maker) + " | " +
                                  std::string(drivetrainLabel(c.drivetrain)) + " | " +
                                  std::to_string(c.powerHp) + " HP";
                menuPanel_.buttons.push_back({label, sub, isPrev || isCur, i == 0, true});
            }
            menuPanel_.buttons.push_back({
                "Done / Use Selected Car",
                (returnScreen_ == AppScreen::Showroom) ? "Return to Garage Showroom" : "Return to Race Setup",
                false, false, true});
            break;
        }

        case AppScreen::CourseSelect: {
            menuPanel_.title = "Select Course (GT2.VOL)";
            menuPanel_.subtitle = "Total courses: " + std::to_string(availableCourses_.size());
            menuPanel_.statusBanner = "Showing from #" + std::to_string(menuScrollOffset_ + 1);
            const int total = static_cast<int>(availableCourses_.size());
            for (int i = 0; i < kPageSize && (menuScrollOffset_ + i) < total; ++i) {
                const auto& tr = availableCourses_[menuScrollOffset_ + i];
                const bool sel = (tr.id == config_.selectedCourseId);
                std::string sub = "[" + tr.category + (tr.isNight ? "/Night" : "") + "] " +
                                  std::to_string(static_cast<int>(std::llround(tr.lengthMeters))) +
                                  " m | Grid: " + std::to_string(tr.gridSlots);
                menuPanel_.buttons.push_back({tr.name, sub, sel, i == 0, true});
            }
            menuPanel_.buttons.push_back({"Next Page", "Browse more courses", false, false, true});
            menuPanel_.buttons.push_back({"Back", "Return to Arcade Setup", false, false, true});
            break;
        }

        case AppScreen::Showroom: {
            const CarSpecInfo* car = findCarSpec(config_.selectedCarId);
            const std::string carName = car ? (car->name.empty() ? car->code : car->name)
                                            : ("Car #" + std::to_string(config_.selectedCarId));
            const uint8_t numColors = car ? std::max<uint8_t>(1, car->numColors) : 1;

            menuPanel_.kind = MenuPanelKind::Showroom;
            menuPanel_.title = "GARAGE SHOWROOM";
            menuPanel_.subtitle = carName;
            menuPanel_.statusBanner = "Stick Left/Right cycles cars | Paint " +
                                      std::to_string(config_.selectedColorIndex + 1) + "/" +
                                      std::to_string(numColors);
            if (car) {
                menuPanel_.infoLines.push_back("Maker: " + (car->maker.empty() ? std::string("GT2") : car->maker) +
                                               "  |  Drivetrain: " + drivetrainLabel(car->drivetrain));
                menuPanel_.infoLines.push_back("Power: " + std::to_string(car->powerHp) + " HP  |  Torque: " +
                                               std::to_string(car->torqueNm) + " Nm  |  Weight: " +
                                               std::to_string(car->massKg) + " kg");
                menuPanel_.infoLines.push_back("Gears: " + std::to_string(car->gearCount) +
                                               "-Speed  |  Redline: " + std::to_string(car->redlineRpm) + " RPM");
            }
            menuPanel_.buttons.push_back({"Next Car", "Cycle forward in GT2.VOL", true, true, true});
            menuPanel_.buttons.push_back({"Previous Car", "Cycle backward in GT2.VOL", false, false, true});
            menuPanel_.buttons.push_back({
                "Paint Color (" + std::to_string(config_.selectedColorIndex + 1) + "/" +
                    std::to_string(numColors) + ")",
                "Cycle real GT2 livery palette", false, false, true});
            menuPanel_.buttons.push_back({"Browse Car List", "Search all 1,080+ GT2 cars by Maker & Page", false, false, true});
            menuPanel_.buttons.push_back({"Customize Car", "Custom paint, wheels & your own logos", false, false, true});
            menuPanel_.buttons.push_back({"Cockpit Studio", "1999 GT2 cabin, wheel, gloves & charms", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Turntable Spin: ") + (showroomSpinEnabled_ ? "ON" : "OFF"),
                "Pause or resume car rotation", false, false, true});
            menuPanel_.buttons.push_back({"Race This Car!", "Launch Arcade Setup race immediately", false, false, true});
            menuPanel_.buttons.push_back({"Back to Title", "Return to Title Screen", false, false, true});
            break;
        }

        case AppScreen::CustomizeCockpit: {
            const auto& cc = config_.playerCarCustom;
            const auto& cp = config_.cockpitCustom;
            const CarSpecInfo* car = findCarSpec(config_.selectedCarId);
            const std::string carName = car ? (car->name.empty() ? car->code : car->name)
                                            : ("Car #" + std::to_string(config_.selectedCarId));

            menuPanel_.kind = MenuPanelKind::CustomizeCockpit;
            menuPanel_.backdropArtwork = nullptr;
            menuPanel_.title = "GT2 COCKPIT STUDIO";
            menuPanel_.subtitle = carName + "  |  1999 Cabin & Driver Fitting";
            menuPanel_.statusBanner = "Stick L/R or Trigger steps | Drag top bar to reposition";

            menuPanel_.infoLines.push_back(
                std::string("Wheel: ") + steeringWheelStyleLabel(cc.steeringWheelStyle) +
                "  |  Gloves: " + gloveStyleLabel(cp.gloveStyle));
            menuPanel_.infoLines.push_back(
                std::string("Cluster: ") + clusterThemeLabel(cp.clusterTheme) +
                "  |  Charm: " + mirrorCharmStyleName(cp.mirrorCharm));

            menuPanel_.buttons.push_back({
                std::string("Category: ") + cockpitCategoryLabel(cockpitMenuCategory_),
                "Left/Right or Trigger: filter All / Wheel & Gloves / Dash / Charms / Seat",
                true, true, true});

            const auto items = cockpitStudioItemsForCategory(cockpitMenuCategory_);
            for (const CockpitStudioItem item : items) {
                switch (item) {
                    case CockpitStudioItem::SteeringWheel:
                        menuPanel_.buttons.push_back({
                            std::string("Steering Wheel: ") + steeringWheelStyleLabel(cc.steeringWheelStyle),
                            "Auto / JDM Sport / Euro GT / Muscle / Rally / Race LM / GT2 Yoke",
                            false, false, true});
                        break;
                    case CockpitStudioItem::RacingGloves:
                        menuPanel_.buttons.push_back({
                            std::string("Racing Gloves: ") + gloveStyleLabel(cp.gloveStyle),
                            "GT2 Signature / FIA Carbon Pro / Heritage Tan / Tokyo / WRC / Stealth",
                            false, false, true});
                        break;
                    case CockpitStudioItem::MirrorCharm:
                        menuPanel_.buttons.push_back({
                            "Mirror Charm (" + std::to_string(static_cast<int>(cp.mirrorCharm) + 1) + "/" +
                                std::to_string(static_cast<int>(kMirrorCharmStyleCount)) + "): " +
                                mirrorCharmStyleName(cp.mirrorCharm),
                            "16 GT2 charms with live pendulum physics",
                            false, false, true});
                        break;
                    case CockpitStudioItem::DashMaterial:
                        menuPanel_.buttons.push_back({
                            std::string("Dash Material: ") + interiorDashMaterialLabel(cc.interiorDashMaterial),
                            "Stock / Leather / Alcantara / Carbon Fiber / Burled Walnut",
                            false, false, true});
                        break;
                    case CockpitStudioItem::DashColor:
                        menuPanel_.buttons.push_back({
                            std::string("Dash Color: ") + kInteriorPresets[static_cast<size_t>(findInteriorPresetIndex(cc.interiorDashRgb))].name,
                            "Cycle 8 dashboard primary colors",
                            false, false, true});
                        break;
                    case CockpitStudioItem::TrimStitch:
                        menuPanel_.buttons.push_back({
                            std::string("Trim & Stitch: ") + kInteriorPresets[static_cast<size_t>(findInteriorPresetIndex(cc.interiorAccentRgb))].name,
                            "Cycle 8 interior accent & stitching colors",
                            false, false, true});
                        break;
                    case CockpitStudioItem::ClusterBacklight:
                        menuPanel_.buttons.push_back({
                            std::string("Cluster Backlight: ") + clusterThemeLabel(cp.clusterTheme),
                            "GT2 Amber / Tokyo Cyan / Motorsport Red / Pure White / Indiglo Green",
                            false, false, true});
                        break;
                    case CockpitStudioItem::SwitchPanel:
                        menuPanel_.buttons.push_back({
                            std::string("Switch Panel: ") + switchPanelStyleLabel(cp.switchStyle),
                            "Stock / Carbon Toggle / WRC Breaker / JDM DIN Deck / Night Motorsport",
                            false, false, true});
                        break;
                    case CockpitStudioItem::ShifterStyle:
                        menuPanel_.buttons.push_back({
                            std::string("Shifter Base: ") + shifterBaseStyleLabel(cp.shifterStyle),
                            "Auto / Sport Boot / Chrome H-Gate / WRC Sequential / Exposed Billet",
                            false, false, true});
                        break;
                    case CockpitStudioItem::ShiftKnob:
                        menuPanel_.buttons.push_back({
                            std::string("Shift Knob: ") + shiftKnobStyleLabel(cp.shiftKnobStyle),
                            "Auto / Titanium / Burnt / Chrome / WRC / Wood / Pistol / Carbon / Katana",
                            false, false, true});
                        break;
                    case CockpitStudioItem::SeatStyle:
                        menuPanel_.buttons.push_back({
                            std::string("Seat Style: ") + seatStyleLabel(cp.seatStyle),
                            "Auto / Carbon Bucket / GT Leather / Classic Touring",
                            false, false, true});
                        break;
                    case CockpitStudioItem::SeatColor:
                        menuPanel_.buttons.push_back({
                            std::string("Seat Color: ") + kInteriorPresets[static_cast<size_t>(findInteriorPresetIndex(cc.interiorSeatRgb))].name,
                            "Cycle 8 seat & door fabric colors",
                            false, false, true});
                        break;
                    case CockpitStudioItem::RollCage:
                        menuPanel_.buttons.push_back({
                            std::string("Roll Cage: ") + rollCageModeLabel(cp.rollCageMode),
                            "Auto / Street Clean / Full FIA",
                            false, false, true});
                        break;
                    case CockpitStudioItem::RollCageColor:
                        menuPanel_.buttons.push_back({
                            std::string("Roll Cage Color: ") + kInteriorPresets[static_cast<size_t>(findInteriorPresetIndex(cc.interiorCageRgb))].name,
                            "Cycle 8 roll cage tube finishes",
                            false, false, true});
                        break;
                    case CockpitStudioItem::TripleGaugePod:
                        menuPanel_.buttons.push_back({
                            std::string("Triple Gauge Pod: ") + (cp.accTripleGaugePod ? "ON" : "OFF"),
                            "Auxiliary boost, oil temp & pressure pod",
                            false, false, true});
                        break;
                    case CockpitStudioItem::LapTimer:
                        menuPanel_.buttons.push_back({
                            std::string("GT2 Lap Timer: ") + (cp.accLapTimer ? "ON" : "OFF"),
                            "Dash-mounted digital sector timer",
                            false, false, true});
                        break;
                    case CockpitStudioItem::ShiftLight:
                        menuPanel_.buttons.push_back({
                            std::string("Redline Shift-Light: ") + (cp.accShiftLightBar ? "ON" : "OFF"),
                            "Sequential LED shift indicator bar",
                            false, false, true});
                        break;
                    case CockpitStudioItem::DashTrophy:
                        menuPanel_.buttons.push_back({
                            std::string("Dash Mini Trophy: ") + (cp.accDashTrophy ? "ON" : "OFF"),
                            "1999 GT2 Championship miniature cup",
                            false, false, true});
                        break;
                }
            }

            if (!hasActiveRace_) {
                menuPanel_.buttons.push_back({
                    "Exterior & Wheel Shop",
                    "Jump to Paint, Wheels, Brakes & Liveries",
                    false, false, true});
            }
            menuPanel_.buttons.push_back({
                "Reset Cockpit to Stock",
                "Restore factory 1999 cabin configuration",
                false, false, true});
            menuPanel_.buttons.push_back({
                "Back",
                "Return to previous menu",
                false, false, true});
            break;
        }

        case AppScreen::CustomizeCar: {
            const auto& cc = config_.playerCarCustom;
            const int presetIdx = findPaintPresetIndex(cc.paintRgb);
            std::string decalLabel = builtinDecalLabel(cc.builtinDecalIndex, cc.customDecalNumber);
            if (!cc.decalPath.empty()) {
                decalLabel = std::filesystem::path(cc.decalPath).filename().string();
            }

            menuPanel_.kind = MenuPanelKind::Customize;
            menuPanel_.title = "GT2 AUTO & WHEEL SHOP";
            menuPanel_.subtitle = "Live Exterior Preview on Turntable Below";
            menuPanel_.statusBanner = "Stick Left/Right steps values | " +
                                      std::to_string(customDecalFiles_.size()) + " custom logos found";
            menuPanel_.infoLines.push_back(
                std::string("Paint: ") + (cc.useCustomPaint ? kPaintPresets[static_cast<size_t>(presetIdx)].name : "Stock GT2") +
                " (" + paintFinishLabel(cc.paintFinish) + ")");
            menuPanel_.infoLines.push_back(
                std::string("Wheels: ") + rimStyleLabel(cc.rimStyle) + " (" + rimFinishLabel(cc.rimFinish) + ") | " +
                tireSidewallLabel(cc.tireSidewallStyle));
            menuPanel_.infoLines.push_back(
                std::string("Calipers: ") + caliperColorLabel(cc.caliperColor) +
                " | Decal: " + decalLabel);

            menuPanel_.buttons.push_back({
                std::string("Paint Mode: ") + (cc.useCustomPaint ? "Custom Paint" : "Stock GT2"),
                "Toggle custom color override", true, true, true});
            menuPanel_.buttons.push_back({
                std::string("Paint Color: ") + kPaintPresets[static_cast<size_t>(presetIdx)].name,
                "Left/Right: cycle 12 iconic GT2 paint presets", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Paint Finish: ") + paintFinishLabel(cc.paintFinish),
                "Stock / Gloss / Metallic / Matte / Pearl", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Wheel Rims: ") + rimStyleLabel(cc.rimStyle),
                "Left/Right: cycle 10 GT2 wheel designs", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Rim Finish: ") + rimFinishLabel(cc.rimFinish),
                "Silver / Bronze / Gold / Gunmetal / Black / White / Red / Chrome", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Tire Sidewall: ") + tireSidewallLabel(cc.tireSidewallStyle),
                "Street Clean / White Lettering / Red Track Stripe / Yellow Rally", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Brake Calipers: ") + caliperColorLabel(cc.caliperColor),
                "Brembo Red / Motorsport Gold / GT2 Blue / Acid Yellow / Billet / Stealth", false, false, true});
            menuPanel_.buttons.push_back({
                "Decal / Livery: " + decalLabel,
                "Left/Right: 10 built-in liveries + imported logos", false, false, true});
            menuPanel_.buttons.push_back({
                "Racing Number: " + formatDecalNumber(cc.customDecalNumber),
                "Left/Right: pick #00..#99 custom racing roundel", false, false, true});
            menuPanel_.buttons.push_back({
                "Upload / Pick Own Logo Image...",
                "Open Quest Files picker (PNG / JPG / WEBP)", false, false, true});
            menuPanel_.buttons.push_back({
                "Scan Quest Downloads (" + std::to_string(customDecalFiles_.size()) + ")",
                "Scan custom_decals/, Downloads & Pictures", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Decal Placement: ") + decalPlacementLabel(cc.decalPlacement),
                "Hood / Doors / Roof / Hood & Doors", false, false, true});
            menuPanel_.buttons.push_back({
                "Decal Scale: " + formatSensitivity(cc.decalScale) + "x",
                "Left/Right: 0.70x / 1.00x / 1.30x", false, false, true});
            menuPanel_.buttons.push_back({
                "Open Cockpit Studio ->",
                "Customize steering wheel, gloves, dash, gauges & charms", false, false, true});
            menuPanel_.buttons.push_back({"Reset to Stock", "Clear custom paint, wheels, brakes & decals", false, false, true});
            menuPanel_.buttons.push_back({"Back", "Return to previous menu", false, false, true});
            break;
        }

        case AppScreen::MusicPlayer: {
            const int totalTracks = static_cast<int>(musicTracks_.size());
            const int totalPages = std::max(1, (totalTracks + kMusicTracksPerPage - 1) / kMusicTracksPerPage);
            musicLibraryPage_ = std::clamp(musicLibraryPage_, 0, totalPages - 1);
            const int pageStart = musicLibraryPage_ * kMusicTracksPerPage;
            const int shown = std::min(kMusicTracksPerPage, std::max(0, totalTracks - pageStart));

            menuPanel_.kind = MenuPanelKind::Music;
            menuPanel_.title = "MUSIC PLAYER";
            menuPanel_.subtitle = "Now: " + menuPanel_.miniMusicTrackTitle +
                                  (musicPauseRequested_ ? " [PAUSED]" : " [PLAYING]");
            menuPanel_.statusBanner = "Auto-Next ON | Page " + std::to_string(musicLibraryPage_ + 1) +
                                      "/" + std::to_string(totalPages) + " (Stick Left/Right turns pages)";
            menuPanel_.infoLines.push_back("Total Tracks: " + std::to_string(musicTracks_.size()) +
                                           "  |  Volume: " +
                                           std::to_string(static_cast<int>(std::llround(config_.musicVolume * 100.0f))) + "%");

            menuPanel_.buttons.push_back({
                musicPauseRequested_ ? "Resume Music" : "Pause Music",
                "Play / Pause active track", true, true, true});
            menuPanel_.buttons.push_back({"Next Track", "Skip forward in playlist", false, false, true});
            menuPanel_.buttons.push_back({"Previous Track", "Skip backward in playlist", false, false, true});
            menuPanel_.buttons.push_back({
                "Music Volume: " + std::to_string(static_cast<int>(std::llround(config_.musicVolume * 100.0f))) + "%",
                "Left/Right: step volume 0..100%", false, false, true});
            menuPanel_.buttons.push_back({
                "Import MP3/WAV from Quest Files...",
                "Open Quest Files picker to add your own songs", false, false, true});
            menuPanel_.buttons.push_back({
                "Scan Quest Music & Downloads",
                "Scan custom_music/, Downloads & Music", false, false, true});

            for (int i = 0; i < shown; ++i) {
                const auto& t = musicTracks_[static_cast<size_t>(pageStart + i)];
                const bool sel = t.isCustomFile
                                     ? (t.filePath == config_.selectedCustomMusicPath)
                                     : (config_.selectedCustomMusicPath.empty() &&
                                        t.index == config_.selectedMusicTrackIndex);
                menuPanel_.buttons.push_back({
                    std::to_string(pageStart + i + 1) + ". " + t.title,
                    t.isCustomFile ? "Custom MP3/WAV" : "GT2 SOUNDTRACK",
                    sel, false, true});
            }
            menuPanel_.buttons.push_back({
                "Next Page (" + std::to_string(musicLibraryPage_ + 1) + "/" + std::to_string(totalPages) + ")",
                "Browse all " + std::to_string(totalTracks) + " tracks", false, false, true});
            menuPanel_.buttons.push_back({"Back", "Return to previous menu", false, false, true});
            break;
        }

        case AppScreen::ControlsTutorial: {
            menuPanel_.kind = MenuPanelKind::ControlsTutorial;
            menuPanel_.title = "QUEST 3 CONTROLS & DRIVING GUIDE";
            menuPanel_.subtitle = "Touch Controllers + 6DoF Virtual Steering";
            menuPanel_.statusBanner = "Master GT2 weight transfer & smooth braking";
            menuPanel_.infoLines.push_back("R2 (Right Trigger): Throttle   |   L2 (Left Trigger): Brake / Hold for Reverse");
            menuPanel_.infoLines.push_back("Left or Right Stick X: Steer   |   Grip near Wheel Rim: 6DoF Virtual Wheel");
            menuPanel_.infoLines.push_back("A / X: Shift Up (MT)           |   B / Y: Shift Down (MT)");
            menuPanel_.infoLines.push_back("Stick Click: Recenter VR View  |   Hold X + Sticks: Adjust Seat Height / Fore-Aft");
            menuPanel_.infoLines.push_back("Y / Menu: Pause / Customize    |   Drag Top Bar to Move; Corner to Resize");
            menuPanel_.buttons.push_back({"Back", "Return to previous menu", true, true, true});
            break;
        }

        case AppScreen::OptionsMenu: {
            menuPanel_.title = "OPTIONS & VR COMFORT";
            menuPanel_.subtitle = "Driving Assists, Controls & Audio";
            menuPanel_.statusBanner = "Stick Left/Right adjusts values — auto-saved";
            menuPanel_.buttons.push_back({
                std::string("Transmission: ") + (config_.autoTransmission ? "Automatic (AT)" : "Manual (MT)"),
                "Toggle AT / MT shifting", true, true, true});
            menuPanel_.buttons.push_back({
                std::string("Steering: ") + steeringModeLabel(config_.steeringMode),
                "Cycle Thumbstick / 6DoF Virtual Wheel", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Stability Assist (ASM): ") + (config_.stabilityControlEnabled ? "ON" : "OFF"),
                "Smooth cornering & oversteer damping", false, false, true});
            menuPanel_.buttons.push_back({
                "6DoF Wheel Sensitivity: " + formatSensitivity(config_.virtualWheelSensitivity),
                "Left/Right: 0.35 / 0.55 / 0.75 / 1.00", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("VR Comfort: ") + (config_.comfort.horizonLockEnabled ? "Horizon Lock + Vignette ON" : "Raw Chassis View"),
                "Toggle comfort stabilization", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Units: ") + (config_.useMph ? "MPH" : "KM/H"),
                "Toggle speedometer display", false, false, true});
            menuPanel_.buttons.push_back({
                "Music Volume: " + std::to_string(static_cast<int>(std::llround(config_.musicVolume * 100.0f))) + "%",
                "Left/Right: step music volume", false, false, true});
            menuPanel_.buttons.push_back({
                "SFX Volume: " + std::to_string(static_cast<int>(std::llround(config_.sfxVolume * 100.0f))) + "%",
                "Left/Right: step engine & tire audio volume", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("First-Race Hints: ") + (config_.showFirstRaceHints ? "ON" : "OFF"),
                "Show 6s controls strip at race start", false, false, true});
            menuPanel_.buttons.push_back({"Reset Seat Offset", "Center seat height & distance", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Race HUD (Map & Telemetry): ") + (config_.showRaceHud ? "ON" : "OFF"),
                "Toggle track map, lap timer & RPM strip", false, false, true});
            menuPanel_.buttons.push_back({
                std::string("Race Camera: ") +
                    (config_.raceCamera == RaceCameraView::Chase
                         ? "Chase Cam"
                         : (config_.raceCamera == RaceCameraView::Bumper ? "Bumper Cam" : "Cockpit Cam")),
                "R-Stick Click in race cycles Cockpit / Bumper / Chase", false, false, true});
            menuPanel_.buttons.push_back({
                "Menu Size: " + std::to_string(static_cast<int>(std::llround(menuPanel_.windowScale * 100.0f))) + "%",
                "Left/Right: scale floating UI (80% - 220%)", false, false, true});
            menuPanel_.buttons.push_back({"Reset Menu Window", "Restore default floating window position & scale", false, false, true});
            menuPanel_.buttons.push_back({"Back", "Return to previous menu", false, false, true});
            break;
        }

        case AppScreen::Loading: {
            const CourseSummary* tr = findCourseSummary(config_.selectedCourseId);
            const CarSpecInfo* car = findCarSpec(config_.selectedCarId);
            menuPanel_.kind = MenuPanelKind::Loading;
            menuPanel_.title = "LOADING RACE";
            menuPanel_.subtitle = (tr ? tr->name : "Course") + std::string("  —  ") +
                                  (car ? (car->name.empty() ? car->code : car->name) : "Car");
            menuPanel_.statusBanner = "R2: Gas  |  L2: Brake  |  Stick / Grip Wheel: Steer  |  Y / Menu: Pause";
            menuPanel_.loadingProgress = 0.05f;
            menuPanel_.loadingDetail = "Preparing race assets...";
            break;
        }

        case AppScreen::PauseMenu: {
            menuPanel_.backdropArtwork = nullptr;
            const SeatCalibration& seat = vrInput_.seatCalibration();
            char seatBuf[64];
            std::snprintf(seatBuf, sizeof(seatBuf), "Seat Offset: Y=%.2fm  Z=%.2fm",
                          seat.seatOffsetMeters.y, seat.seatOffsetMeters.z);
            menuPanel_.title = "PAUSED";
            menuPanel_.subtitle = seatBuf;
            menuPanel_.statusBanner = "R2 Gas | L2 Brake | Stick/Wheel Steer | B/Y Resume";
            menuPanel_.buttons.push_back({"Resume Race", "Return to track", true, true, true});
            menuPanel_.buttons.push_back({"Customize Car", "Paint, wheels, brakes & liveries", false, false, true});
            menuPanel_.buttons.push_back({"Cockpit Studio", "Live mid-race cabin, wheel & charm tuning", false, false, true});
            menuPanel_.buttons.push_back({"Controls & Newbie Guide", "Touch bindings & cornering tips", false, false, true});
            menuPanel_.buttons.push_back({"Settings & Assists", "AT/MT, ASM, 6DoF wheel sensitivity & comfort", false, false, true});
            menuPanel_.buttons.push_back({"Music Player", "GT2 soundtrack + custom MP3/WAV", false, false, true});
            menuPanel_.buttons.push_back({"Recenter VR View", "Center camera to current head pose", false, false, true});
            menuPanel_.buttons.push_back({"Restart Race", "Reload grid & reset lap timer", false, false, true});
            menuPanel_.buttons.push_back({"Exit to Main Menu", "Return to Title Screen", false, false, true});
            break;
        }

        case AppScreen::RaceFinished: {
            menuPanel_.kind = MenuPanelKind::Results;
            menuPanel_.title = (cockpitTelemetry_.rank == 1) ? "VICTORY — P1 FINISH!" : "RACE FINISHED!";
            menuPanel_.subtitle = "Position: P" + std::to_string(cockpitTelemetry_.rank) +
                                  " / " + std::to_string(cockpitTelemetry_.totalCars);
            menuPanel_.statusBanner = "Best Lap: " + formatTimeSec(cockpitTelemetry_.bestLapTimeSec);

            std::vector<const CarPhysicsState*> sorted;
            for (uint32_t i = 0; i < physics_.carCount(); ++i) {
                sorted.push_back(&physics_.car(i));
            }
            std::sort(sorted.begin(), sorted.end(), [](const CarPhysicsState* a, const CarPhysicsState* b) {
                return a->rank < b->rank;
            });
            for (const CarPhysicsState* st : sorted) {
                std::string who = st->isPlayer ? "YOU" : ("AI #" + std::to_string(st->slotIndex + 1));
                if (st->slotIndex < raceCarSpecs_.size() && !raceCarSpecs_[st->slotIndex].name.empty()) {
                    who += " (" + raceCarSpecs_[st->slotIndex].name + ")";
                }
                menuPanel_.infoLines.push_back("P" + std::to_string(st->rank) + "  " + who +
                                               "  —  Lap " + std::to_string(st->currentLap) +
                                               "  [" + formatTimeSec(st->bestLapTimeSec) + "]");
            }

            menuPanel_.buttons.push_back({"Race Again", "Restart event", true, true, true});
            menuPanel_.buttons.push_back({"Main Menu", "Change car or course", false, false, true});
            break;
        }

        default:
            menuPanel_.visible = false;
            break;
    }

    applyMenuWindowTransform();
}

}  // namespace turismo
