#pragma once

#include <cstdint>

#include "turismo/car_loader.h"
#include "turismo/types.h"

namespace turismo {

enum class RaceCameraView : uint8_t {
    Cockpit = 0,
    Bumper = 1,
    Chase = 2
};

enum class CockpitArchetype : uint8_t {
    Jdm90s = 0,
    JdmCompact,
    EuroGt,
    MuscleClassic,
    RallyWrc,
    RaceLm,
    ItalianMid,
    OpenRoadster
};

enum class GloveStyle : uint8_t {
    Gt2Signature = 0,
    CarbonPro,
    HeritageTan,
    TokyoMidnight,
    WrcGravel,
    StealthCarbon
};
inline constexpr uint8_t kGloveStyleCount = 6;

enum class SwitchPanelStyle : uint8_t {
    Stock = 0,
    CarbonToggle,
    WrcBreaker,
    JdmDinDeck,
    NightMotorsport
};
inline constexpr uint8_t kSwitchPanelStyleCount = 5;

enum class ShifterBaseStyle : uint8_t {
    Auto = 0,
    SportBoot,
    ChromeGated,
    WrcSequential,
    ExposedBillet
};
inline constexpr uint8_t kShifterBaseStyleCount = 5;

enum class ShiftKnobStyle : uint8_t {
    Auto = 0,
    TitaniumSphere,
    BurntTeardrop,
    ChromeGated,
    WrcSequential,
    HeritageWood,
    BilletPistolGrip,
    CarbonBall,
    JdmKatana
};
inline constexpr uint8_t kShiftKnobStyleCount = 9;

enum class SeatStyleOverride : uint8_t {
    Auto = 0,
    CarbonBucket,
    GtLeather,
    ClassicTouring
};
inline constexpr uint8_t kSeatStyleCount = 4;

enum class RollCageMode : uint8_t {
    Auto = 0,
    Hidden,
    FullFia
};
inline constexpr uint8_t kRollCageModeCount = 3;

enum class ClusterTheme : uint8_t {
    Gt2Amber = 0,
    TokyoCyan,
    MotorsportRed,
    PureWhite,
    IndigloGreen
};
inline constexpr uint8_t kClusterThemeCount = 5;

enum class MirrorCharmStyle : uint8_t {
    None = 0,
    Gt2Crest = 1,
    CrimsonTsurikawa = 2,
    GoldLaurel = 3,
    CheckeredPennant = 4,
    FuzzyDice = 5,
    MiniBbsRim = 6,
    ChromeTurbo = 7,
    MiniNosBottle = 8,
    AlpinePine = 9,
    ManekiNeko = 10,
    OmamoriCharm = 11,
    MiniHelmet = 12,
    BilletPiston = 13,
    LeMansStopwatch = 14,
    GoldTrophyCup = 15,
    MiniCarbonWheel = 16
};
inline constexpr uint8_t kMirrorCharmStyleCount = 17;

inline constexpr const char* mirrorCharmStyleName(MirrorCharmStyle style) {
    switch (style) {
        case MirrorCharmStyle::None: return "None";
        case MirrorCharmStyle::Gt2Crest: return "GT2 Crest Medallion";
        case MirrorCharmStyle::CrimsonTsurikawa: return "Crimson Tsurikawa Ring";
        case MirrorCharmStyle::GoldLaurel: return "Gold Laurel Wreath";
        case MirrorCharmStyle::CheckeredPennant: return "Checkered Flag Pennant";
        case MirrorCharmStyle::FuzzyDice: return "Fuzzy Dice";
        case MirrorCharmStyle::MiniBbsRim: return "Mini BBS Gold Rim";
        case MirrorCharmStyle::ChromeTurbo: return "Chrome Mini Turbo";
        case MirrorCharmStyle::MiniNosBottle: return "Mini NOS Bottle";
        case MirrorCharmStyle::AlpinePine: return "Alpine Pine Freshener";
        case MirrorCharmStyle::ManekiNeko: return "Maneki-Neko Lucky Cat";
        case MirrorCharmStyle::OmamoriCharm: return "JDM Omamori Charm";
        case MirrorCharmStyle::MiniHelmet: return "Mini Racing Helmet";
        case MirrorCharmStyle::BilletPiston: return "Billet Forged Piston";
        case MirrorCharmStyle::LeMansStopwatch: return "Le Mans Stopwatch";
        case MirrorCharmStyle::GoldTrophyCup: return "Gold Trophy Cup";
        case MirrorCharmStyle::MiniCarbonWheel: return "Mini Carbon Wheel";
    }
    return "None";
}

struct CockpitCustomization {
    GloveStyle gloveStyle = GloveStyle::Gt2Signature;
    SwitchPanelStyle switchStyle = SwitchPanelStyle::Stock;
    ShifterBaseStyle shifterStyle = ShifterBaseStyle::Auto;
    ShiftKnobStyle shiftKnobStyle = ShiftKnobStyle::Auto;
    SeatStyleOverride seatStyle = SeatStyleOverride::Auto;
    RollCageMode rollCageMode = RollCageMode::Auto;
    ClusterTheme clusterTheme = ClusterTheme::Gt2Amber;
    MirrorCharmStyle mirrorCharm = MirrorCharmStyle::None;
    bool accTripleGaugePod = false;
    bool accLapTimer = false;
    bool accShiftLightBar = false;
    bool accDashTrophy = false;
};

struct CockpitConfig {
    CockpitArchetype archetype = CockpitArchetype::Jdm90s;
    bool isRightHandDrive = false;
    float driverSideX = -0.33f;

    Vec3 cockpitEyeLocal{-0.33f, 1.06f, 0.16f};
    Vec3 bumperEyeLocal{0.0f, 0.85f, -2.05f};
    Vec3 chaseEyeLocal{0.0f, 1.90f, 5.50f};
    Vec3 driverEyeLocal{-0.33f, 1.06f, 0.16f};

    Vec3 steeringWheelHubLocal{-0.33f, 0.83f, -0.20f};
    float steeringWheelRadius = 0.165f;
    float steeringWheelTiltRad = 0.34f;

    Vec3 dashClusterLocal{-0.33f, 0.90f, -0.42f};
    Vec2 dashClusterSizeMeters{0.28f, 0.125f};
    float dashClusterPitchRad = 0.22f;

    Vec3 mirrorLocal{0.0f, 1.24f, -0.35f};
    Vec2 mirrorSizeMeters{0.22f, 0.065f};
    Vec3 mirrorScreenCenterLocal{0.0f, 1.24f, -0.35f};
    Vec3 mirrorCharmAnchorLocal{0.0f, 1.15f, -0.35f};

    Vec3 shifterLocal{0.0f, 0.56f, -0.22f};
    Vec3 switchPanelLocal{0.0f, 0.72f, -0.36f};
    Vec3 dashPodLocal{-0.18f, 0.94f, -0.46f};
    Vec3 lapTimerLocal{0.0f, 0.92f, -0.44f};
    Vec3 shiftLightLocal{-0.33f, 0.97f, -0.43f};
    Vec3 dashTrophyLocal{0.18f, 0.92f, -0.44f};
    Vec3 driverSeatLocal{-0.33f, 0.36f, 0.28f};
    Vec3 passengerSeatLocal{0.33f, 0.36f, 0.28f};
    Vec3 pedalPivotLocal{-0.33f, 0.44f, -0.74f};

    Vec3 primaryAccentRgb{0.85f, 0.15f, 0.15f};
    bool hasRollCage = false;
    bool hasSequentialShifter = false;
    bool hasGatedShifter = false;
    bool useGtLeatherSeat = false;
    bool isOpenRoadster = false;

    Aabb hoodBounds;
    Aabb cabinBounds;
};

struct CockpitTelemetry {
    float speedKmh = 0.0f;
    float speedMph = 0.0f;
    float rpm = 900.0f;
    float redlineRpm = 7000.0f;
    float maxRpm = 8500.0f;
    int8_t gear = 1;  // 0 = R, 1..6 = 1..6
    float steeringWheelAngleRad = 0.0f;
    bool wheelHighlighted = false;
    bool wheelGrabbed = false;
    double lapTimeSec = 0.0;
    double bestLapTimeSec = 0.0;
    int32_t currentLap = 1;
    int32_t totalLaps = 3;
    int32_t rank = 1;
    int32_t totalCars = 6;
    bool useMph = true;
    float throttle = 0.0f;
    float brake = 0.0f;
    float clutch = 0.0f;
    bool manualTransmission = false;
    float turboBoostBar = 0.0f;
    bool isNightCourse = false;
    bool isRallyCourse = false;
    float charmSwingRollRad = 0.0f;
    float charmSwingPitchRad = 0.0f;
    ClusterTheme clusterTheme = ClusterTheme::Gt2Amber;
};

struct CockpitMeshBundle {
    SubMesh shell;
    SubMesh glassTrim;
    SubMesh mirrorScreen;
    SubMesh clusterScreen;
    SubMesh throttlePedal;
    SubMesh brakePedal;
};

CockpitArchetype classifyCarCockpitArchetype(const CarSpecInfo& spec);
bool isCarRightHandDrive(const CarSpecInfo& spec);
const char* cockpitGlbAssetPath(CockpitArchetype archetype);
int cockpitWheelArchetypeIndex(CockpitArchetype archetype);

// Derives per-vehicle GT2 cockpit, bumper & chase camera anchors from the car's real bounds.
CockpitConfig buildCockpitConfig(const CarModel& car);

// Builds fitted 3D interior cockpit geometry (dashboard, pillars, roof, doors, pedals, roll cage).
CockpitMeshBundle buildVehicleCockpitMeshes(const CarModel& car, const CockpitConfig& cfg);

}  // namespace turismo
