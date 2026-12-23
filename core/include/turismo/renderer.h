#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "turismo/car_loader.h"
#include "turismo/cockpit.h"
#include "turismo/course_loader.h"
#include "turismo/disc_reader.h"
#include "turismo/types.h"
#include "turismo/vr_input.h"

namespace turismo {

struct VrEyeView {
    Mat4 viewMatrix = Mat4::identity();
    Mat4 projMatrix = Mat4::identity();
    Pose eyePoseWorld;
    int viewportX = 0;
    int viewportY = 0;
    int viewportWidth = 0;
    int viewportHeight = 0;
    uint32_t framebufferId = 0;
};

struct ComfortSettings {
    bool horizonLockEnabled = true;
    float horizonLockStrength = 0.75f;  // 0 = chassis-locked, 1 = level horizon
    bool vignetteEnabled = true;
    float vignetteMaxIntensity = 0.65f;
};

enum class MenuPanelKind : uint8_t {
    Standard = 0,
    BootSplash,
    Title,
    ControlsTutorial,
    Loading,
    Showroom,
    Results,
    Customize,
    Music,
    CustomizeCockpit
};

inline constexpr float kWindowScaleMin = 0.60f;
inline constexpr float kWindowScaleMax = 2.40f;
inline constexpr float kWindowTitleBarMaxV = 0.09f;  // top-down v in [0.00, 0.09]
inline constexpr float kWindowResizeMinU = 0.90f;    // u in [0.90, 1.00]
inline constexpr float kWindowResizeMinV = 0.90f;    // top-down v in [0.90, 1.00]

inline constexpr bool isWindowTitleBarUv(const Vec2& hitUv) {
    const float vTopDown = 1.0f - hitUv.y;
    return hitUv.x >= 0.0f && hitUv.x <= 1.0f &&
           vTopDown >= 0.0f && vTopDown <= kWindowTitleBarMaxV;
}

inline constexpr bool isWindowResizeHandleUv(const Vec2& hitUv) {
    const float vTopDown = 1.0f - hitUv.y;
    return hitUv.x >= kWindowResizeMinU && hitUv.x <= 1.0f &&
           vTopDown >= kWindowResizeMinV && vTopDown <= 1.0f;
}

// Top-right Mini Music Player widget UV bounds:
// hitUv matches intersectRayCurvedPanel (hitUv.x in [0,1] left->right, hitUv.y in [0,1] bottom->top,
// vTopDown = 1.0f - hitUv.y in [0,1] top->bottom, identical to isWindowTitleBarUv).
inline constexpr float kMiniMusicMinU = 0.580f;
inline constexpr float kMiniMusicMaxU = 0.985f;
inline constexpr float kMiniMusicMinV = 0.095f;     // vTopDown top edge (just below 0.09 title bar)
inline constexpr float kMiniMusicMaxV = 0.220f;     // vTopDown bottom edge
inline constexpr float kMiniMusicBtnMinV = 0.148f;  // vTopDown top edge of the 4-button strip
inline constexpr float kMiniMusicBtnMaxV = 0.218f;  // vTopDown bottom edge of the 4-button strip

struct MiniMusicBtnRect {
    float minU;
    float maxU;
    float minVTopDown;
    float maxVTopDown;
};

// Button IDs: 1 = Prev (|<<), 2 = Play/Pause, 3 = Next (>>|), 4 = Open Full Library ([LIB])
inline constexpr MiniMusicBtnRect getMiniMusicButtonRect(uint8_t btnId) {
    switch (btnId) {
        case 1: return {0.588f, 0.681f, kMiniMusicBtnMinV, kMiniMusicBtnMaxV};
        case 2: return {0.686f, 0.780f, kMiniMusicBtnMinV, kMiniMusicBtnMaxV};
        case 3: return {0.785f, 0.878f, kMiniMusicBtnMinV, kMiniMusicBtnMaxV};
        case 4: return {0.883f, 0.977f, kMiniMusicBtnMinV, kMiniMusicBtnMaxV};
        default: return {0.0f, 0.0f, 0.0f, 0.0f};
    }
}

inline constexpr bool isInsideMiniMusicWidgetUv(const Vec2& hitUv) {
    const float vTopDown = 1.0f - hitUv.y;
    return hitUv.x >= kMiniMusicMinU && hitUv.x <= kMiniMusicMaxU &&
           vTopDown >= kMiniMusicMinV && vTopDown <= kMiniMusicMaxV;
}

// Hit-tests the 4 buttons of the top-right Mini Music Player widget using panel hitUv
// (where vTopDown = 1.0f - hitUv.y). Returns 0=none, 1=Prev, 2=PlayPause, 3=Next, 4=OpenLib.
inline constexpr uint8_t hitTestMiniMusicWidgetUv(const Vec2& hitUv) {
    if (!isInsideMiniMusicWidgetUv(hitUv)) {
        return 0;
    }
    const float vTopDown = 1.0f - hitUv.y;
    for (uint8_t b = 1; b <= 4; ++b) {
        const MiniMusicBtnRect r = getMiniMusicButtonRect(b);
        if (hitUv.x >= r.minU && hitUv.x <= r.maxU &&
            vTopDown >= r.minVTopDown && vTopDown <= r.maxVTopDown) {
            return b;
        }
    }
    return 0;
}

enum class PaintFinish : uint8_t {
    Stock = 0,
    Gloss,
    Metallic,
    Matte,
    Pearl
};

enum class RimStyle : uint8_t {
    Stock = 0,
    Te37_6Spoke,
    Star_5Spoke,
    BbsMesh,
    Watanabe_8Spoke,
    AeroTurbine,
    Track_10Spoke,
    SpeedlineCorse,
    AdvanRg,
    WorkEquip
};
inline constexpr uint8_t kRimStyleCount = 10;

enum class RimFinish : uint8_t {
    Silver = 0,
    Bronze,
    Gold,
    Gunmetal,
    GlossBlack,
    White,
    RacingRed,
    Chrome
};
inline constexpr uint8_t kRimFinishCount = 8;

enum class TireSidewallStyle : uint8_t {
    StreetClean = 0,
    WhiteLettering,
    RedTrackStripe,
    YellowRally
};
inline constexpr uint8_t kTireSidewallStyleCount = 4;

enum class CaliperColor : uint8_t {
    BremboRed = 0,
    MotorsportGold,
    Gt2Blue,
    AcidYellow,
    BilletSilver,
    StealthBlack
};
inline constexpr uint8_t kCaliperColorCount = 6;

enum class DecalPlacement : uint8_t {
    Hood = 0,
    Doors,
    Roof,
    HoodAndDoors
};

enum class InteriorDashMaterial : uint8_t {
    Stock = 0,
    Leather,
    Alcantara,
    CarbonFiber,
    BurledWalnut
};
inline constexpr uint8_t kInteriorDashMaterialCount = 5;

enum class SteeringWheelStyle : uint8_t {
    Auto = 0,
    JdmSport,
    EuroGt,
    MuscleClassic,
    RallyWrc,
    RaceLm,
    Gt2Yoke
};
inline constexpr uint8_t kSteeringWheelStyleCount = 7;

struct CarCustomization {
    bool useCustomPaint = false;
    Vec3 paintRgb{0.85f, 0.12f, 0.12f};
    PaintFinish paintFinish = PaintFinish::Metallic;
    RimStyle rimStyle = RimStyle::Stock;
    RimFinish rimFinish = RimFinish::Silver;
    TireSidewallStyle tireSidewallStyle = TireSidewallStyle::StreetClean;
    CaliperColor caliperColor = CaliperColor::BremboRed;
    std::string decalPath;
    int builtinDecalIndex = 0;  // 0=None, 1..9=Built-in Racing Liveries, 10=Custom Racing Number (#00..#99)
    int customDecalNumber = 77; // 0..99 rendered on roundel when builtinDecalIndex == 10
    DecalPlacement decalPlacement = DecalPlacement::HoodAndDoors;
    float decalScale = 1.0f;

    bool useCustomInterior = false;
    InteriorDashMaterial interiorDashMaterial = InteriorDashMaterial::Stock;
    Vec3 interiorDashRgb{0.11f, 0.12f, 0.14f};
    Vec3 interiorAccentRgb{0.85f, 0.16f, 0.16f};
    Vec3 interiorSeatRgb{0.14f, 0.14f, 0.16f};
    Vec3 interiorCageRgb{0.82f, 0.84f, 0.88f};
    SteeringWheelStyle steeringWheelStyle = SteeringWheelStyle::Auto;
};

struct VrMenuButton {
    std::string label;
    std::string sublabel;
    bool selected = false;
    bool hovered = false;
    bool enabled = true;
};

struct VrMenuPanelState {
    bool visible = false;
    MenuPanelKind kind = MenuPanelKind::Standard;
    std::string title;
    std::string subtitle;
    std::string statusBanner;
    std::vector<VrMenuButton> buttons;
    int focusedIndex = 0;
    float loadingProgress = 0.0f;
    std::string loadingDetail;
    std::vector<std::string> infoLines;
    const RgbaTexture* splashArtwork = nullptr;
    const RgbaTexture* backdropArtwork = nullptr;
    const RgbaTexture* titleLogoArtwork = nullptr;
    Pose panelPose;
    float panelRadiusMeters = 2.2f;
    float panelWidthMeters = 1.8f;
    float panelHeightMeters = 1.0f;
    bool hasPointerRay = false;
    Vec3 rayOrigin;
    Vec3 rayDir{0.0f, 0.0f, -1.0f};
    Vec2 hitPanelUv{0.5f, 0.5f};
    bool hitPanel = false;
    bool windowMovable = true;
    bool titleBarHovered = false;
    bool titleBarDragging = false;
    bool resizeHandleHovered = false;
    bool resizeDragging = false;
    float windowScale = 1.0f;  // [kWindowScaleMin, kWindowScaleMax]
    Vec3 windowOffsetMeters{0.0f, 0.0f, 0.0f};
    float windowYawOffsetRad = 0.0f;
    float windowPitchOffsetRad = 0.0f;
    bool showWindowChrome = true;
    bool showMiniMusicPlayer = true;
    std::string miniMusicTrackTitle;
    bool miniMusicPaused = false;
    uint8_t miniMusicHoveredBtn = 0;  // 0=none, 1=Prev(|<<), 2=PlayPause, 3=Next(>>|), 4=OpenLib([LIB])
};

struct CarRenderInstance {
    const CarModel* model = nullptr;
    Pose bodyPose;
    std::array<Pose, 4> wheelPoses;
    bool renderWheels = true;
    float reflectionIntensity = 0.7f;
    CarCustomization customization{};
};

struct MinimapCarDot {
    Vec2 posXZ;
    float yawRad = 0.0f;
    bool isPlayer = false;
    uint8_t slotIndex = 0;
};

struct RenderFrameInput {
    const CourseModel* course = nullptr;
    std::vector<CarRenderInstance> cars;
    const CockpitConfig* cockpitCfg = nullptr;
    const CockpitTelemetry* cockpitTelemetry = nullptr;
    const VrMenuPanelState* menuPanel = nullptr;
    ComfortSettings comfort;
    float vignetteIntensity = 0.0f;
    Pose playerCarBodyPose;
    bool showShowroomTurntable = false;
    float showroomTurntableYawRad = 0.0f;
    Vec3 showroomTurntablePos{0.0f, 0.0f, -2.65f};
    bool showroomTurntableHovered = false;
    bool showroomTurntableDragging = false;
    float countdownSec = 0.0f;
    bool showControlsHintOverlay = false;
    float controlsHintAlpha = 0.0f;
    std::vector<MinimapCarDot> minimapCars;
    bool showRaceHud = false;
    bool showSteeringWheel = false;
    bool showCockpitInterior = false;
    bool showDriverHands = false;
    VirtualWheelState wheelState{};
    VirtualShifterState shifterState{};
    CarCustomization playerCarCustom{};
    CockpitCustomization cockpitCustom{};
    bool isCockpitStudioPreview = false;
};

class VrRenderer {
public:
    VrRenderer();
    ~VrRenderer();
    VrRenderer(VrRenderer&&) noexcept;
    VrRenderer& operator=(VrRenderer&&) noexcept;
    VrRenderer(const VrRenderer&) = delete;
    VrRenderer& operator=(const VrRenderer&) = delete;

    bool initialize(int mirrorWidth = 512, int mirrorHeight = 192);
    void shutdown();

    bool uploadCourse(const CourseModel& course);
    bool uploadCar(const CarModel& car);
    bool setCustomDecalFile(const std::string& path);
    void setBuiltinDecal(int index, int customNumber = 77);

    // Renders one stereo eye (course, sky, cars, GT2 HUD, VR UI, vignette).
    void renderEye(const VrEyeView& eye, const RenderFrameInput& frame);

    // Pure math helpers testable on host without GLES3.
    static Pose computeComfortCameraAnchor(const Pose& carBodyPose,
                                           const Vec3& driverEyeLocal,
                                           const ComfortSettings& comfort,
                                           const SeatCalibration& seat);

    static float computeComfortVignette(float speedMps,
                                        float impactImpulse,
                                        const ComfortSettings& comfort);

    static bool intersectRayCurvedPanel(const Vec3& rayOrigin,
                                        const Vec3& rayDir,
                                        const Pose& panelPose,
                                        float panelRadiusM,
                                        float panelWidthM,
                                        float panelHeightM,
                                        Vec2& outUv);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace turismo
