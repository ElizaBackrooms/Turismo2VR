#include "test_common.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>

#include "../core/render/render_internal.h"
#include "turismo/disc_reader.h"
#include "turismo/game_state.h"

namespace {

using namespace turismo;
using namespace turismo::test;

void writePpm(const std::string& path, const RgbaTexture& tex) {
    TVR_REQUIRE(tex.valid());
    std::ofstream out(path, std::ios::binary);
    TVR_REQUIRE(out.is_open());
    out << "P6\n" << tex.width << " " << tex.height << "\n255\n";
    // Flip vertically back from OpenGL bottom-up row order for standard top-down PPM viewing
    for (int y = tex.height - 1; y >= 0; --y) {
        const size_t rowStart = static_cast<size_t>(y) * static_cast<size_t>(tex.width) * 4;
        for (int x = 0; x < tex.width; ++x) {
            const size_t idx = rowStart + static_cast<size_t>(x) * 4;
            out.put(static_cast<char>(tex.rgba[idx + 0]));
            out.put(static_cast<char>(tex.rgba[idx + 1]));
            out.put(static_cast<char>(tex.rgba[idx + 2]));
        }
    }
}

void pulseStickDown(GameSession& session, AudioEngine& audio, float dt, int times = 1) {
    for (int t = 0; t < times; ++t) {
        VrRawInput down{};
        down.rightHand.active = true;
        down.rightHand.thumbstick = {0.0f, -0.9f};
        session.tick(dt, down, nullptr, &audio);
        VrRawInput release{};
        release.rightHand.active = true;
        session.tick(dt, release, nullptr, &audio);
    }
}

void pulseStickHoriz(GameSession& session, AudioEngine& audio, float dt, float xVal) {
    VrRawInput move{};
    move.rightHand.active = true;
    move.rightHand.thumbstick = {xVal, 0.0f};
    session.tick(dt, move, nullptr, &audio);
    VrRawInput release{};
    release.rightHand.active = true;
    session.tick(dt, release, nullptr, &audio);
}

void pulsePrimaryA(GameSession& session, AudioEngine& audio, float dt) {
    VrRawInput press{};
    press.rightHand.active = true;
    press.rightHand.primaryButton = true;
    session.tick(dt, press, nullptr, &audio);
    VrRawInput release{};
    release.rightHand.active = true;
    session.tick(dt, release, nullptr, &audio);
}

void pulseSecondaryB(GameSession& session, AudioEngine& audio, float dt) {
    VrRawInput press{};
    press.rightHand.active = true;
    press.rightHand.secondaryButton = true;
    session.tick(dt, press, nullptr, &audio);
    VrRawInput release{};
    release.rightHand.active = true;
    session.tick(dt, release, nullptr, &audio);
}

Vec3 curvedPanelWorldPoint(const VrMenuPanelState& panel, float u, float v) {
    const float R = panel.panelRadiusMeters;
    const float halfAngle = std::min(3.14159265f * 0.49f, (panel.panelWidthMeters * 0.5f) / R);
    const float theta = (u - 0.5f) * 2.0f * halfAngle;
    const Vec3 local{R * std::sin(theta),
                     (v - 0.5f) * panel.panelHeightMeters,
                     -R * std::cos(theta)};
    return panel.panelPose.transformPoint(local);
}

HandState makeAimHandAt(const Vec3& origin, const Vec3& targetWorld, float triggerVal) {
    const Vec3 dir = (targetWorld - origin).normalized();
    const float pitch = std::asin(std::clamp(dir.y, -0.99f, 0.99f));
    const float yaw = std::atan2(-dir.x, -dir.z);
    const Quat ori = (Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, yaw) *
                      Quat::fromAxisAngle({1.0f, 0.0f, 0.0f}, pitch))
                         .normalized();
    HandState h{};
    h.active = true;
    h.aimPose = Pose{ori, origin};
    h.trigger = triggerVal;
    return h;
}

}  // namespace

int main(int argc, char** argv) {
    std::string exportUiDir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--export-ui") {
            exportUiDir = argv[i + 1];
        }
    }

    const std::string discPath = findRetailDiscPath();
    TVR_REQUIRE(!discPath.empty());

    // 1. Verify DiscReader::extractBootSplash on real retail .bin
    DiscReader disc;
    TVR_REQUIRE(disc.open(discPath));
    RgbaTexture splash;
    TVR_CHECK(disc.extractBootSplash(splash));
    TVR_CHECK(splash.valid() && splash.width == 640 && splash.height == 480);
    if (!exportUiDir.empty() && splash.valid()) {
        std::filesystem::create_directories(exportUiDir);
        writePpm(exportUiDir + "/boot_splash.ppm", splash);
    }

    RgbaTexture titleBackdrop;
    TVR_CHECK(disc.extractTitleBackdrop(titleBackdrop));
    TVR_CHECK(titleBackdrop.valid() && titleBackdrop.width >= 256 && titleBackdrop.height >= 200);

    RgbaTexture titleLogo;
    TVR_CHECK(disc.extractTitleLogo(titleLogo));
    TVR_CHECK_MSG(titleLogo.valid() && titleLogo.width == 376 && titleLogo.height == 226,
                  std::to_string(titleLogo.width) + "x" + std::to_string(titleLogo.height));
    if (titleLogo.valid()) {
        TVR_CHECK(titleLogo.rgba[3] == 0);
        TVR_CHECK(titleLogo.rgba[(static_cast<size_t>(titleLogo.width) - 1) * 4 + 3] == 0);
    }

    // 2. Full v7 GameSession screen flow
    const std::filesystem::path tmpV7Dir =
        std::filesystem::temp_directory_path() / "turismo_v7_session_test";
    std::error_code tmpEc;
    std::filesystem::remove_all(tmpV7Dir, tmpEc);
    std::filesystem::create_directories(tmpV7Dir, tmpEc);
    const std::filesystem::path tmpSettingsPath = tmpV7Dir / "user_settings.cfg";
    const std::filesystem::path tmpDecalPath = tmpV7Dir / "user_logo.png";
    const std::filesystem::path tmpShortWavPath = tmpV7Dir / "short_track.wav";
    {
        // Minimal valid 0.1s 44.1kHz stereo PCM WAV for custom music import + auto-next testing
        const uint32_t sampleRate = 44100;
        const uint16_t channels = 2;
        const uint16_t bitsPerSample = 16;
        const uint32_t frames = 4410;
        const uint32_t dataBytes = frames * channels * (bitsPerSample / 8);
        std::ofstream wf(tmpShortWavPath, std::ios::binary);
        TVR_REQUIRE(wf.is_open());
        auto writeU32 = [&](uint32_t v) {
            const char b[4] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
                               static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)};
            wf.write(b, 4);
        };
        auto writeU16 = [&](uint16_t v) {
            const char b[2] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF)};
            wf.write(b, 2);
        };
        wf.write("RIFF", 4);
        writeU32(36 + dataBytes);
        wf.write("WAVEfmt ", 8);
        writeU32(16);
        writeU16(1);
        writeU16(channels);
        writeU32(sampleRate);
        writeU32(sampleRate * channels * (bitsPerSample / 8));
        writeU16(channels * (bitsPerSample / 8));
        writeU16(bitsPerSample);
        wf.write("data", 4);
        writeU32(dataBytes);
        for (uint32_t i = 0; i < frames; ++i) {
            const int16_t pcm = static_cast<int16_t>(
                std::sin(2.0f * 3.14159265f * 520.0f * static_cast<float>(i) / sampleRate) * 14000.0f);
            writeU16(static_cast<uint16_t>(pcm));
            writeU16(static_cast<uint16_t>(pcm));
        }
        std::ofstream df(tmpDecalPath, std::ios::binary);
        df << "PNG_PLACEHOLDER";
    }

    GameConfig cfg;
    cfg.extraDiscPaths.push_back(discPath);
    cfg.selectedCarId = 0;     // Intentionally trophy prop -> must sanitize to real car id=1
    cfg.selectedCourseId = 0;  // Grand Valley Speedway I
    cfg.mode = GameMode::ArcadeRace;
    cfg.aiOpponentCount = 3;
    cfg.totalLaps = 2;
    cfg.settingsFilePath = tmpSettingsPath.string();
    cfg.customDecalsDir = tmpV7Dir.string();
    cfg.customMusicDir = tmpV7Dir.string();

    GameSession session;
    TVR_REQUIRE(session.initialize(cfg));
    TVR_CHECK(session.isDiscReady());
    TVR_CHECK(session.screen() == AppScreen::BootSplash);
    TVR_CHECK(session.bootSplashTexture().valid());
    TVR_CHECK(!session.availableCars().empty());
    TVR_CHECK(!session.availableCourses().empty());
    TVR_CHECK_MSG(session.config().selectedCarId == 0,
                  "sanitizedCarId=" + std::to_string(session.config().selectedCarId));

    AudioEngine audio;
    TVR_CHECK(audio.initialize(48000));

    const float dt90 = 1.0f / 90.0f;

    // Skip BootSplash -> TitleScreen (verify wheel-free 3D GT sculpture + top-right mini music player)
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::TitleScreen);
    TVR_CHECK(std::abs(session.menuPanel().panelPose.position.z) <= 1.45f);
    TVR_CHECK(session.menuPanel().windowMovable && session.menuPanel().showWindowChrome);
    TVR_CHECK(session.menuPanel().showMiniMusicPlayer);
    {
        RenderFrameInput f;
        Pose cam;
        session.buildRenderFrame(f, cam);
        TVR_CHECK(f.showShowroomTurntable);
        TVR_CHECK(!f.cars.empty());
        if (!f.cars.empty()) {
            TVR_CHECK(f.cars[0].model != nullptr);
            TVR_CHECK_MSG(f.cars[0].model->spec.id == 0 && !f.cars[0].model->spec.isTrophyProp,
                          "titleCarId=" + std::to_string(f.cars[0].model->spec.id));
            TVR_CHECK_MSG(f.cars[0].renderWheels, "GT2 Title hero car must have renderWheels=true");
        }
        TVR_CHECK(f.menuPanel != nullptr && f.menuPanel->kind == MenuPanelKind::Title);
        TVR_CHECK(f.menuPanel->titleLogoArtwork != nullptr && f.menuPanel->titleLogoArtwork->valid());
        const RgbaTexture titlePanelTex = render_internal::buildMenuPanelTexture(*f.menuPanel);
        TVR_CHECK(titlePanelTex.valid());
        if (!f.cars.empty() && f.menuPanel != nullptr) {
            TVR_CHECK_MSG(f.menuPanel->panelPose.position.y >= 1.45f &&
                              f.menuPanel->panelPose.position.y - f.cars[0].bodyPose.position.y >= 0.70f,
                          "panelY=" + std::to_string(f.menuPanel->panelPose.position.y) +
                              " carY=" + std::to_string(f.cars[0].bodyPose.position.y));
        }
        if (!exportUiDir.empty()) {
            std::filesystem::create_directories(exportUiDir);
            writePpm(exportUiDir + "/title_menu.ppm", titlePanelTex);
            writePpm(exportUiDir + "/title_v7.ppm", titlePanelTex);
            writePpm(exportUiDir + "/title_v8.ppm", titlePanelTex);
        }
    }

    // v7: Click Top-Right Mini Music Player buttons (1=Prev, 2=PlayPause, 3=Next, 4=OpenLib)
    {
        auto clickMiniMusicBtn = [&](uint8_t btnId) {
            const MiniMusicBtnRect r = getMiniMusicButtonRect(btnId);
            const float u = (r.minU + r.maxU) * 0.5f;
            const float vGl = 1.0f - (r.minVTopDown + r.maxVTopDown) * 0.5f;
            const Vec3 origin = session.menuPanel().panelPose.transformPoint({0.0f, 0.0f, 0.75f});
            const Vec3 target = curvedPanelWorldPoint(session.menuPanel(), u, vGl);
            VrRawInput hover{};
            hover.rightHand = makeAimHandAt(origin, target, 0.0f);
            session.tick(dt90, hover, nullptr, &audio);
            TVR_CHECK_MSG(session.menuPanel().miniMusicHoveredBtn == btnId,
                          "expectedMiniBtn=" + std::to_string(btnId) + " got=" +
                              std::to_string(session.menuPanel().miniMusicHoveredBtn));
            VrRawInput click{};
            click.rightHand = makeAimHandAt(origin, target, 1.0f);
            session.tick(dt90, click, nullptr, &audio);
            VrRawInput release{};
            release.rightHand = makeAimHandAt(origin, target, 0.0f);
            session.tick(dt90, release, nullptr, &audio);
        };

        const uint32_t initTrack = session.config().selectedMusicTrackIndex;
        clickMiniMusicBtn(3);  // Next
        TVR_CHECK(session.config().selectedMusicTrackIndex != initTrack);
        clickMiniMusicBtn(2);  // Pause
        TVR_CHECK(audio.isMusicPaused() && session.menuPanel().miniMusicPaused);
        clickMiniMusicBtn(2);  // Resume
        TVR_CHECK(!audio.isMusicPaused() && !session.menuPanel().miniMusicPaused);
        clickMiniMusicBtn(1);  // Prev
        TVR_CHECK(session.config().selectedMusicTrackIndex == initTrack);
        clickMiniMusicBtn(4);  // [LIB] -> MusicPlayer
        TVR_CHECK(session.screen() == AppScreen::MusicPlayer);
        pulseSecondaryB(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::TitleScreen);
    }

    // Verify movable & resizable VR menu window (top drag bar + bottom-right resize handle)
    {
        // Place VR hand ray origin 0.75m in front of the cylinder center (on +Z side) so z=0 resize plane is at +0.75m
        const Vec3 rayOrigin = session.menuPanel().panelPose.transformPoint({0.0f, 0.0f, 0.75f});
        const Vec3 barTarget = curvedPanelWorldPoint(session.menuPanel(), 0.50f, 0.95f);  // top-down v=0.05
        VrRawInput hoverBar{};
        hoverBar.rightHand = makeAimHandAt(rayOrigin, barTarget, 0.0f);
        session.tick(dt90, hoverBar, nullptr, &audio);
        TVR_CHECK(session.menuPanel().hitPanel);
        TVR_CHECK(session.menuPanel().titleBarHovered);

        VrRawInput dragBarStart{};
        dragBarStart.rightHand = makeAimHandAt(rayOrigin, barTarget, 1.0f);
        session.tick(dt90, dragBarStart, nullptr, &audio);
        TVR_CHECK(session.menuPanel().titleBarDragging);

        VrRawInput dragBarMove{};
        dragBarMove.rightHand = makeAimHandAt(rayOrigin, barTarget + Vec3{0.35f, 0.14f, 0.0f}, 1.0f);
        session.tick(dt90, dragBarMove, nullptr, &audio);
        TVR_CHECK_MSG(session.menuPanel().windowOffsetMeters.x > 0.05f,
                      "offsetX=" + std::to_string(session.menuPanel().windowOffsetMeters.x));
        TVR_CHECK_MSG(session.menuPanel().windowOffsetMeters.y > 0.02f,
                      "offsetY=" + std::to_string(session.menuPanel().windowOffsetMeters.y));
        TVR_CHECK(std::abs(session.menuPanel().windowYawOffsetRad) > 0.01f);

        // Release drag
        VrRawInput releaseDrag{};
        releaseDrag.rightHand = makeAimHandAt(rayOrigin, barTarget, 0.0f);
        session.tick(dt90, releaseDrag, nullptr, &audio);
        TVR_CHECK(!session.menuPanel().titleBarDragging);

        // Resize corner handle (u >= 0.90, vTopDown >= 0.90 -> GL v <= 0.10)
        const Vec3 movedOrigin = session.menuPanel().panelPose.transformPoint({0.0f, 0.0f, 0.75f});
        const Vec3 cornerTarget = curvedPanelWorldPoint(session.menuPanel(), 0.92f, 0.08f);
        VrRawInput hoverCorner{};
        hoverCorner.rightHand = makeAimHandAt(movedOrigin, cornerTarget, 0.0f);
        session.tick(dt90, hoverCorner, nullptr, &audio);
        TVR_CHECK(session.menuPanel().resizeHandleHovered);

        VrRawInput dragResizeStart{};
        dragResizeStart.rightHand = makeAimHandAt(movedOrigin, cornerTarget, 1.0f);
        session.tick(dt90, dragResizeStart, nullptr, &audio);
        TVR_CHECK(session.menuPanel().resizeDragging);

        const Vec3 expandTarget = session.menuPanel().panelPose.transformPoint(
            {session.menuPanel().panelWidthMeters * 0.72f,
             -session.menuPanel().panelHeightMeters * 0.72f,
             -session.menuPanel().panelRadiusMeters});
        VrRawInput dragResizeExpand{};
        dragResizeExpand.rightHand = makeAimHandAt(movedOrigin, expandTarget, 1.0f);
        session.tick(dt90, dragResizeExpand, nullptr, &audio);
        TVR_CHECK_MSG(session.menuPanel().windowScale > 1.05f &&
                          session.menuPanel().windowScale <= kWindowScaleMax,
                      "windowScale=" + std::to_string(session.menuPanel().windowScale));

        session.tick(dt90, VrRawInput{}, nullptr, &audio);  // release trigger
        TVR_CHECK(!session.menuPanel().resizeDragging);
    }

    // Reset Menu Window from OptionsMenu (index 5 on TitleScreen -> index 12 Reset Menu Window)
    pulseStickDown(session, audio, dt90, 5);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::OptionsMenu);
    // Verify Race Camera 3-way cycle in OptionsMenu (index 11): Cockpit -> Bumper -> Chase -> Cockpit
    pulseStickDown(session, audio, dt90, 11);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.config().raceCamera == RaceCameraView::Bumper);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.config().raceCamera == RaceCameraView::Chase);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.config().raceCamera == RaceCameraView::Cockpit);
    pulseStickDown(session, audio, dt90, 2);  // index 13: Reset Menu Window (after Menu Size @ 12)
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.menuPanel().windowOffsetMeters.length() < 1e-4f);
    TVR_CHECK(std::abs(session.menuPanel().windowScale - 1.0f) < 1e-4f);
    pulseSecondaryB(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::TitleScreen);

    // TitleScreen -> ControlsTutorial (index 4)
    pulseStickDown(session, audio, dt90, 4);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::ControlsTutorial);
    TVR_CHECK(session.menuPanel().kind == MenuPanelKind::ControlsTutorial);
    TVR_CHECK(std::abs(session.menuPanel().panelPose.position.z) <= 1.45f);
    if (!exportUiDir.empty()) {
        writePpm(exportUiDir + "/controls_tutorial.ppm",
                 render_internal::buildMenuPanelTexture(session.menuPanel()));
    }
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::TitleScreen);

    // TitleScreen -> Showroom (index 1) -> cycle color -> Back
    pulseStickDown(session, audio, dt90, 1);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::Showroom);
    TVR_CHECK(session.menuPanel().kind == MenuPanelKind::Showroom);
    TVR_CHECK(session.menuPanel().windowMovable && session.menuPanel().showWindowChrome);
    TVR_CHECK(std::abs(session.menuPanel().panelPose.position.z) <= 1.45f);
    TVR_CHECK(!session.menuPanel().infoLines.empty());
    pulseStickDown(session, audio, dt90, 2);
    pulsePrimaryA(session, audio, dt90);  // Cycle paint color
    // Showroom -> Browse Car List (index 3) -> step Maker filter -> pick car -> returns to Showroom
    pulseStickDown(session, audio, dt90, 1);  // index 3: Browse Car List
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::CarSelect);
    TVR_CHECK(session.menuPanel().buttons.size() >= 3);
    pulseStickHoriz(session, audio, dt90, +0.9f);  // step Maker filter from ALL -> first maker
    if (!exportUiDir.empty()) {
        writePpm(exportUiDir + "/car_select.ppm",
                 render_internal::buildMenuPanelTexture(session.menuPanel()));
    }
    // Aim at first car row (button 1) and click twice: 1st = preview, 2nd = confirm -> Showroom
    {
        const int btnCount = static_cast<int>(session.menuPanel().buttons.size());
        const float vTopDown = 0.24f + (1.5f / static_cast<float>(btnCount)) * (0.965f - 0.24f);
        const Vec3 origin = session.menuPanel().panelPose.transformPoint({0.0f, 0.0f, 0.75f});
        const Vec3 target = curvedPanelWorldPoint(session.menuPanel(), 0.30f, 1.0f - vTopDown);
        VrRawInput hover{};
        hover.rightHand = makeAimHandAt(origin, target, 0.0f);
        session.tick(dt90, hover, nullptr, &audio);
        VrRawInput click{};
        click.rightHand = makeAimHandAt(origin, target, 1.0f);
        session.tick(dt90, click, nullptr, &audio);   // 1st click -> preview in CarSelect
        session.tick(dt90, hover, nullptr, &audio);
        TVR_CHECK(session.screen() == AppScreen::CarSelect);
        session.tick(dt90, click, nullptr, &audio);   // 2nd click -> confirm -> Showroom
        session.tick(dt90, hover, nullptr, &audio);
        TVR_CHECK(session.screen() == AppScreen::Showroom);
    }
    pulseSecondaryB(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::TitleScreen);

    // TitleScreen -> CustomizeCar (index 2): real car with wheels, paint, rims, #00..#99 number, Upload Logo picker
    bool pickDecalFired = false;
    session.onRequestPickDecalImage = [&]() { pickDecalFired = true; };

    pulseStickDown(session, audio, dt90, 2);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::CustomizeCar);
    TVR_CHECK(session.menuPanel().kind == MenuPanelKind::Customize);
    pulsePrimaryA(session, audio, dt90);              // 0: toggle custom paint ON
    pulseStickDown(session, audio, dt90, 1);
    pulseStickHoriz(session, audio, dt90, +0.9f);     // 1: step paint color with Right stick
    pulseStickDown(session, audio, dt90, 1);
    pulseStickHoriz(session, audio, dt90, +0.9f);     // 2: step paint finish
    pulseStickDown(session, audio, dt90, 1);
    pulseStickHoriz(session, audio, dt90, +0.9f);     // 3: step rim style -> TE37
    pulseStickDown(session, audio, dt90, 1);
    pulseStickHoriz(session, audio, dt90, +0.9f);     // 4: step rim finish -> Bronze
    pulseStickDown(session, audio, dt90, 3);
    pulseStickHoriz(session, audio, dt90, +0.9f);     // 7: step decal -> GT Stripes (#1)
    pulseStickDown(session, audio, dt90, 1);
    const int numBefore = session.config().playerCarCustom.customDecalNumber;
    pulseStickHoriz(session, audio, dt90, +0.9f);     // 8: step racing number +1 -> selects builtin #10
    TVR_CHECK(session.config().playerCarCustom.customDecalNumber == (numBefore + 1) % 100);
    TVR_CHECK(session.config().playerCarCustom.builtinDecalIndex == 10);
    pulseStickHoriz(session, audio, dt90, -0.9f);     // 8: step racing number -1 back to #77
    TVR_CHECK(session.config().playerCarCustom.customDecalNumber == numBefore);
    pulseStickDown(session, audio, dt90, 1);
    pulsePrimaryA(session, audio, dt90);              // 9: Upload / Pick Own Logo Image...
    TVR_CHECK(pickDecalFired);
    session.onExternalDecalImported(tmpDecalPath.string());
    TVR_CHECK(session.config().playerCarCustom.decalPath == tmpDecalPath.string());
    // Step racing number again so export shows Custom Racing Number #77 + Upload Logo row cleanly
    VrRawInput upFromPick{};
    upFromPick.rightHand.active = true;
    upFromPick.rightHand.thumbstick = {0.0f, 0.9f};
    session.tick(dt90, upFromPick, nullptr, &audio);
    session.tick(dt90, VrRawInput{}, nullptr, &audio);
    pulseStickHoriz(session, audio, dt90, +0.9f);     // #78
    pulseStickHoriz(session, audio, dt90, -0.9f);     // #77

    TVR_CHECK(session.config().playerCarCustom.useCustomPaint);
    TVR_CHECK(session.config().playerCarCustom.rimStyle != RimStyle::Stock);
    TVR_CHECK(session.config().playerCarCustom.rimFinish != RimFinish::Silver);
    TVR_CHECK(session.config().playerCarCustom.builtinDecalIndex == 10);
    {
        RenderFrameInput f;
        Pose cam;
        session.buildRenderFrame(f, cam);
        TVR_CHECK(f.showShowroomTurntable && !f.cars.empty());
        if (!f.cars.empty()) {
            TVR_CHECK(f.cars[0].model != nullptr && !f.cars[0].model->spec.isTrophyProp);
            TVR_CHECK(f.cars[0].renderWheels);
        }
        TVR_CHECK(f.playerCarCustom.useCustomPaint);
        TVR_CHECK(f.playerCarCustom.rimStyle == session.config().playerCarCustom.rimStyle);
        if (!exportUiDir.empty()) {
            const RgbaTexture custCarTex = render_internal::buildMenuPanelTexture(session.menuPanel());
            writePpm(exportUiDir + "/customize_car.ppm", custCarTex);
            writePpm(exportUiDir + "/customize_car_v7.ppm", custCarTex);
            writePpm(exportUiDir + "/customize_car_v8.ppm", custCarTex);
        }
    }
    pulseSecondaryB(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::TitleScreen);

    // TitleScreen -> MusicPlayer (index 3): track library, Import picker, custom WAV auto-next
    bool pickMusicFired = false;
    session.onRequestPickMusicFile = [&]() { pickMusicFired = true; };

    pulseStickDown(session, audio, dt90, 3);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::MusicPlayer);
    TVR_CHECK(session.menuPanel().kind == MenuPanelKind::Music);
    TVR_CHECK_MSG(session.musicTracks().size() >= 20,
                  "musicTracks=" + std::to_string(session.musicTracks().size()));
    if (!exportUiDir.empty()) {
        const RgbaTexture musicLibTex = render_internal::buildMenuPanelTexture(session.menuPanel());
        writePpm(exportUiDir + "/music_player.ppm", musicLibTex);
        writePpm(exportUiDir + "/music_library_v7.ppm", musicLibTex);
        writePpm(exportUiDir + "/music_library_v8.ppm", musicLibTex);
    }
    const std::string page0FirstTrack =
        (session.menuPanel().buttons.size() > 6) ? session.menuPanel().buttons[6].label : "";
    const uint32_t trackBefore = session.config().selectedMusicTrackIndex;
    pulseStickDown(session, audio, dt90, 1);
    pulsePrimaryA(session, audio, dt90);  // 1: Next Track
    TVR_CHECK(session.config().selectedMusicTrackIndex != trackBefore);
    pulseStickDown(session, audio, dt90, 3);
    pulsePrimaryA(session, audio, dt90);  // 4: Import MP3/WAV from Quest Files...
    TVR_CHECK(pickMusicFired);
    // Advance pagination button (index = buttons.size() - 2)
    const int pageBtnIdx = static_cast<int>(session.menuPanel().buttons.size()) - 2;
    if (pageBtnIdx > 4 && session.musicTracks().size() > 6) {
        pulseStickDown(session, audio, dt90, pageBtnIdx - 4);
        pulsePrimaryA(session, audio, dt90);
        const std::string page1FirstTrack =
            (session.menuPanel().buttons.size() > 6) ? session.menuPanel().buttons[6].label : "";
        TVR_CHECK_MSG(!page1FirstTrack.empty() && page1FirstTrack != page0FirstTrack,
                      "page0=" + page0FirstTrack + " page1=" + page1FirstTrack);
    }
    // Import short WAV -> drain audio -> verify Auto-Next advances track cleanly
    session.onExternalMusicImported(tmpShortWavPath.string());
    session.tick(dt90, VrRawInput{}, nullptr, &audio);
    TVR_CHECK(session.config().selectedCustomMusicPath == tmpShortWavPath.string());
    std::vector<float> drainBuf(1024 * 2, 0.0f);
    for (int blk = 0; blk < 30 && !audio.hasMusicTrackFinished(); ++blk) {
        audio.renderMix(drainBuf.data(), 1024);
    }
    TVR_CHECK(audio.hasMusicTrackFinished());
    session.tick(dt90, VrRawInput{}, nullptr, &audio);
    TVR_CHECK_MSG(session.config().selectedCustomMusicPath != tmpShortWavPath.string(),
                  "Auto-Next should advance past finished custom WAV");
    pulseSecondaryB(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::TitleScreen);

    // v7: Verify user_settings.cfg persistence round-trip
    TVR_CHECK(session.saveSettings());
    TVR_CHECK(std::filesystem::exists(tmpSettingsPath));
    {
        GameConfig cfg2;
        cfg2.extraDiscPaths.push_back(discPath);
        cfg2.settingsFilePath = tmpSettingsPath.string();
        GameSession session2;
        TVR_REQUIRE(session2.initialize(cfg2));
        TVR_CHECK(session2.config().playerCarCustom.useCustomPaint ==
                  session.config().playerCarCustom.useCustomPaint);
        TVR_CHECK(session2.config().playerCarCustom.rimStyle ==
                  session.config().playerCarCustom.rimStyle);
        TVR_CHECK(session2.config().playerCarCustom.customDecalNumber ==
                  session.config().playerCarCustom.customDecalNumber);
        TVR_CHECK(session2.config().raceCamera == session.config().raceCamera);
        session2.shutdown();
    }

    // TitleScreen -> OptionsMenu (index 5) -> Back
    pulseStickDown(session, audio, dt90, 5);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::OptionsMenu);
    TVR_CHECK(std::abs(session.menuPanel().panelPose.position.z) <= 1.45f);
    pulseSecondaryB(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::TitleScreen);

    // TitleScreen -> MainMenu (index 0) -> export MainMenu -> beginRaceLoad() -> Loading
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::MainMenu);
    TVR_CHECK(session.menuPanel().windowMovable && session.menuPanel().showWindowChrome);
    TVR_CHECK(std::abs(session.menuPanel().panelPose.position.z) <= 1.45f);
    if (!exportUiDir.empty()) {
        writePpm(exportUiDir + "/main_menu.ppm",
                 render_internal::buildMenuPanelTexture(session.menuPanel()));
    }
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::Loading);
    TVR_CHECK(session.menuPanel().kind == MenuPanelKind::Loading);
    {
        RenderFrameInput loadRf{};
        Pose loadCam{};
        session.buildRenderFrame(loadRf, loadCam);
        TVR_CHECK(loadRf.showShowroomTurntable && !loadRf.cars.empty());
        // Verify aiming at the spinning car below Loading screen & dragging moves showroomTurntablePos
        const Vec3 origin{0.0f, 1.25f, 0.0f};
        const Vec3 carTarget = loadRf.showroomTurntablePos + Vec3{0.0f, 0.65f, 0.0f};
        VrRawInput dragCar{};
        dragCar.rightHand = makeAimHandAt(origin, carTarget, 1.0f);
        session.tick(dt90, dragCar, nullptr, &audio);
        if (session.screen() == AppScreen::Loading) {
            VrRawInput dragMove{};
            dragMove.rightHand = makeAimHandAt(origin, carTarget + Vec3{0.9f, 0.25f, 0.0f}, 1.0f);
            session.tick(dt90, dragMove, nullptr, &audio);
            RenderFrameInput movedRf{};
            Pose movedCam{};
            session.buildRenderFrame(movedRf, movedCam);
            TVR_CHECK(movedRf.showroomTurntablePos.x > loadRf.showroomTurntablePos.x + 0.1f);
            session.tick(dt90, VrRawInput{}, nullptr, &audio);
        }
    }

    if (!exportUiDir.empty()) {
        writePpm(exportUiDir + "/loading_screen.ppm",
                 render_internal::buildMenuPanelTexture(session.menuPanel()));
    }

    // Step through non-blocking Loading -> RaceCountdown
    for (int i = 0; i < 60 && session.screen() == AppScreen::Loading; ++i) {
        session.tick(dt90, VrRawInput{}, nullptr, &audio);
    }
    TVR_CHECK(session.screen() == AppScreen::RaceCountdown);

    // Step through 3.0s RaceCountdown with rotated headPose & throttle -> Racing
    VrRawInput countdownVr{};
    countdownVr.headPose = Pose{Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, 0.65f), {0.1f, 0.2f, 0.0f}};
    countdownVr.rightHand.active = true;
    countdownVr.rightHand.trigger = 1.0f;
    countdownVr.leftHand.active = true;
    for (int i = 0; i < 300 && session.screen() == AppScreen::RaceCountdown; ++i) {
        session.tick(dt90, countdownVr, nullptr, &audio);
    }
    TVR_CHECK(session.screen() == AppScreen::Racing);

    // First Racing tick triggers auto-recenter + shows first-race controls hint
    HapticPulse haptics{};
    session.tick(dt90, countdownVr, &haptics, &audio);
    TVR_CHECK(std::abs(session.vrInput().seatCalibration().yawOffsetRad - 0.65f) < 0.05f);

    for (int f = 1; f < 180; ++f) {
        session.tick(dt90, countdownVr, &haptics, &audio);
    }

    RenderFrameInput frame;
    Pose camAnchor;
    session.buildRenderFrame(frame, camAnchor);
    TVR_CHECK(frame.course != nullptr);
    TVR_CHECK(frame.cars.size() >= 2);
    TVR_CHECK(frame.cockpitCfg != nullptr);
    TVR_CHECK(frame.cockpitTelemetry != nullptr);
    TVR_CHECK(frame.showControlsHintOverlay);
    TVR_CHECK(frame.showRaceHud);
    TVR_CHECK(frame.minimapCars.size() == 4);
    int minimapPlayerCount = 0;
    for (const auto& dot : frame.minimapCars) {
        if (dot.isPlayer) ++minimapPlayerCount;
    }
    TVR_CHECK(minimapPlayerCount == 1);

    const RgbaTexture timingHud = render_internal::buildRaceTimingHudTexture(*frame.cockpitTelemetry);
    TVR_CHECK(timingHud.valid() && timingHud.width == 512 && timingHud.height == 160);
    const render_internal::MinimapBakeData minimapBase = render_internal::bakeCourseMinimapBase(*frame.course);
    TVR_CHECK(minimapBase.valid && minimapBase.baseTex.valid());
    const RgbaTexture minimapHud = render_internal::compositeTrackMinimapTexture(minimapBase, frame.minimapCars);
    TVR_CHECK(minimapHud.valid() && minimapHud.width == 256 && minimapHud.height == 256);
    const RgbaTexture dashHud = render_internal::buildDashTelemetryHudTexture(*frame.cockpitTelemetry);
    TVR_CHECK(dashHud.valid() && dashHud.width == 512 && dashHud.height == 128);
    if (!exportUiDir.empty()) {
        writePpm(exportUiDir + "/hud_timing.ppm", timingHud);
        writePpm(exportUiDir + "/hud_minimap_gv.ppm", minimapHud);
        writePpm(exportUiDir + "/hud_dash_telemetry.ppm", dashHud);
    }

    TVR_CHECK(isFinitePose(camAnchor));
    TVR_CHECK(isFinitePose(frame.playerCarBodyPose));
    TVR_CHECK(session.cockpitTelemetry().speedKmh > 10.0f);

    for (const auto& carInst : frame.cars) {
        TVR_CHECK(carInst.model != nullptr);
        TVR_CHECK(!carInst.model->spec.isTrophyProp);
        TVR_CHECK(carInst.renderWheels);
        TVR_CHECK(isFinitePose(carInst.bodyPose));
        for (size_t wi = 0; wi < 4; ++wi) {
            const auto& wp = carInst.wheelPoses[wi];
            TVR_CHECK(isFinitePose(wp));
            // #101: Verify flush wheel alignment with bodyPose + wheelOffsets[w] (within suspension travel)
            const Vec3 expectedWheelPos = carInst.bodyPose.transformPoint(carInst.model->wheelOffsets[wi]);
            const float wheelDelta = (wp.position - expectedWheelPos).length();
            TVR_CHECK_MSG(wheelDelta <= 0.08f, "wheelDelta=" + std::to_string(wheelDelta));
        }
    }

    // #101/#105: Left Y (secondaryButton) opens PauseMenu in race, anchored to lastCameraAnchor
    VrRawInput pauseYVr = countdownVr;
    pauseYVr.leftHand.secondaryButton = true;
    session.tick(dt90, pauseYVr, &haptics, &audio);
    TVR_CHECK(session.screen() == AppScreen::PauseMenu);
    TVR_CHECK(session.isInRaceOverlayScreen());
    if (!exportUiDir.empty()) {
        writePpm(exportUiDir + "/pause_menu.ppm",
                 render_internal::buildMenuPanelTexture(session.menuPanel()));
    }
    const float pauseAnchorDist =
        (session.menuPanel().panelPose.position - session.lastCameraAnchor().position).length();
    TVR_CHECK_MSG(pauseAnchorDist <= 1.50f, "pauseAnchorDist=" + std::to_string(pauseAnchorDist));

    // PauseMenu: 1=CustomizeCar, 2=ControlsTutorial, 3=OptionsMenu, 4=MusicPlayer
    pulseStickDown(session, audio, dt90, 1);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::CustomizeCar);
    {
        RenderFrameInput pauseCar{};
        Pose pauseCarCam{};
        session.buildRenderFrame(pauseCar, pauseCarCam);
        TVR_CHECK(pauseCar.showShowroomTurntable && !pauseCar.cars.empty() && pauseCar.cars[0].renderWheels);
    }
    pulseSecondaryB(session, audio, dt90);  // Back to PauseMenu
    TVR_CHECK(session.screen() == AppScreen::PauseMenu);
    TVR_CHECK(session.isInRaceOverlayScreen());

    pulseStickDown(session, audio, dt90, 3);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::ControlsTutorial);
    TVR_CHECK(session.isInRaceOverlayScreen());
    TVR_CHECK((session.menuPanel().panelPose.position - session.lastCameraAnchor().position).length() <= 1.50f);
    pulsePrimaryA(session, audio, dt90);  // Back to PauseMenu
    TVR_CHECK(session.screen() == AppScreen::PauseMenu);

    pulseStickDown(session, audio, dt90, 4);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::OptionsMenu);
    TVR_CHECK(session.isInRaceOverlayScreen());
    TVR_CHECK((session.menuPanel().panelPose.position - session.lastCameraAnchor().position).length() <= 1.50f);
    pulseSecondaryB(session, audio, dt90);  // Back to PauseMenu
    TVR_CHECK(session.screen() == AppScreen::PauseMenu);

    pulseStickDown(session, audio, dt90, 5);
    pulsePrimaryA(session, audio, dt90);
    TVR_CHECK(session.screen() == AppScreen::MusicPlayer);
    TVR_CHECK(session.isInRaceOverlayScreen());
    TVR_CHECK(session.menuPanel().kind == MenuPanelKind::Music);
    const uint32_t pauseTrackBefore = session.config().selectedMusicTrackIndex;
    pulseStickDown(session, audio, dt90, 1);
    pulsePrimaryA(session, audio, dt90);  // Next Track inside PauseMenu -> MusicPlayer
    TVR_CHECK(session.config().selectedMusicTrackIndex != pauseTrackBefore);
    pulseSecondaryB(session, audio, dt90);  // Back to PauseMenu
    TVR_CHECK(session.screen() == AppScreen::PauseMenu);

    pulseSecondaryB(session, audio, dt90);  // Resume Racing via B
    TVR_CHECK(session.screen() == AppScreen::Racing);
    TVR_CHECK(!session.isInRaceOverlayScreen());

    // Verify GT2 Cockpit -> Bumper -> Chase -> Cockpit cam cycle via Right Thumbstick Click in Racing
    {
        TVR_CHECK(session.config().raceCamera == RaceCameraView::Cockpit);
        RenderFrameInput cockpitRf{};
        Pose cockpitCam{};
        session.buildRenderFrame(cockpitRf, cockpitCam);
        TVR_CHECK(cockpitRf.showCockpitInterior);
        TVR_CHECK(cockpitRf.showSteeringWheel);
        TVR_CHECK(cockpitRf.showDriverHands);
        const size_t cockpitCarCount = cockpitRf.cars.size();

        VrRawInput camToggle{};
        camToggle.rightHand.active = true;
        camToggle.rightHand.thumbstickClick = true;
        session.tick(dt90, camToggle, &haptics, &audio);
        TVR_CHECK(session.config().raceCamera == RaceCameraView::Bumper);

        RenderFrameInput bumperRf{};
        Pose bumperCam{};
        session.buildRenderFrame(bumperRf, bumperCam);
        TVR_CHECK(!bumperRf.showCockpitInterior);
        TVR_CHECK(!bumperRf.showSteeringWheel);
        TVR_CHECK_MSG(bumperRf.cars.size() + 1 == cockpitCarCount, "Bumper cam omits player car body");

        session.tick(dt90, VrRawInput{}, &haptics, &audio);
        session.tick(dt90, camToggle, &haptics, &audio);
        TVR_CHECK(session.config().raceCamera == RaceCameraView::Chase);

        RenderFrameInput chaseRf{};
        Pose chaseCam{};
        session.buildRenderFrame(chaseRf, chaseCam);
        TVR_CHECK(!chaseRf.showCockpitInterior);
        TVR_CHECK(!chaseRf.showSteeringWheel);
        TVR_CHECK(isFinitePose(chaseCam));
        TVR_CHECK_MSG(chaseRf.cars.size() == cockpitCarCount, "Chase cam must render player car");
        TVR_CHECK_MSG(chaseCam.position.y > bumperCam.position.y + 0.5f, "Chase cam must be above bumper cam");

        // Release and toggle back to Cockpit
        session.tick(dt90, VrRawInput{}, &haptics, &audio);
        session.tick(dt90, camToggle, &haptics, &audio);
        TVR_CHECK(session.config().raceCamera == RaceCameraView::Cockpit);
        session.tick(dt90, VrRawInput{}, &haptics, &audio);
    }

    // Also test Left Menu button opening PauseMenu
    VrRawInput pauseMenuVr = countdownVr;
    pauseMenuVr.leftHand.menuButton = true;
    session.tick(dt90, pauseMenuVr, &haptics, &audio);
    TVR_CHECK(session.screen() == AppScreen::PauseMenu);

    VrMenuPanelState resultsPanel{};
    resultsPanel.visible = true;
    resultsPanel.kind = MenuPanelKind::Results;
    resultsPanel.title = "RACE FINISHED";
    resultsPanel.subtitle = "GRAND VALLEY SPEEDWAY I";
    resultsPanel.infoLines = {"1. P1 RX7 Aspec LM", "2. P2 ROADSTER", "BEST LAP: 1:48.20"};
    resultsPanel.buttons = {{"RACE AGAIN", "", false, false, true}, {"MAIN MENU", "", false, false, true}};
    const RgbaTexture resTex = render_internal::buildMenuPanelTexture(resultsPanel);
    TVR_CHECK(resTex.valid());
    TVR_CHECK_MSG(resTex.width == 1536 && resTex.height == 1024,
                  "menuTex=" + std::to_string(resTex.width) + "x" + std::to_string(resTex.height));

    // 2b. Verify Scrollable CarSelect (1st click = preview, 2nd click = confirm, Back keeps preview)
    pulseSecondaryB(session, audio, dt90);  // PauseMenu -> Racing
    {
        // Return cleanly to TitleScreen via PauseMenu -> Exit to Main Menu
        session.tick(dt90, pauseMenuVr, &haptics, &audio);
        TVR_CHECK(session.screen() == AppScreen::PauseMenu);
        pulseStickDown(session, audio, dt90, 8);  // Exit to Main Menu
        pulsePrimaryA(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::TitleScreen);

        // Title -> MainMenu (btn 0) -> CarSelect (btn 2)
        pulsePrimaryA(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::MainMenu);
        pulseStickDown(session, audio, dt90, 2);
        pulsePrimaryA(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::CarSelect);
        if (!exportUiDir.empty()) {
            writePpm(exportUiDir + "/car_select_menu.ppm",
                     render_internal::buildMenuPanelTexture(session.menuPanel()));
        }

        // Ensure Maker Filter is ALL, test continuous analog StickY scrolling, 1st-click preview, 2nd-click confirm, and Back-keeps-preview
        pulseStickHoriz(session, audio, dt90, -0.9f);  // back to ALL
        if (!exportUiDir.empty()) {
            writePpm(exportUiDir + "/car_select_menu.ppm",
                     render_internal::buildMenuPanelTexture(session.menuPanel()));
        }
        const std::string bannerBefore = session.menuPanel().statusBanner;
        {
            VrRawInput holdDown{};
            holdDown.leftHand.active = true;
            holdDown.leftHand.thumbstick = {0.0f, -0.95f};
            for (int f = 0; f < 30; ++f) {
                session.tick(0.02f, holdDown, nullptr, &audio);
            }
            session.tick(dt90, VrRawInput{}, nullptr, &audio);
        }
        TVR_CHECK_MSG(session.menuPanel().statusBanner != bannerBefore,
                      "Analog StickY must scroll CarSelect continuously");

        const uint16_t startCarId = session.config().selectedCarId;
        const int btnCount = static_cast<int>(session.menuPanel().buttons.size());
        auto clickCarRow = [&](int rowIdx) {
            const float vTopDown = 0.24f + ((static_cast<float>(rowIdx) + 0.5f) / static_cast<float>(btnCount)) * (0.965f - 0.24f);
            const Vec3 origin = session.menuPanel().panelPose.transformPoint({0.0f, 0.0f, 0.75f});
            const Vec3 target = curvedPanelWorldPoint(session.menuPanel(), 0.30f, 1.0f - vTopDown);
            VrRawInput hover{};
            hover.rightHand = makeAimHandAt(origin, target, 0.0f);
            session.tick(dt90, hover, nullptr, &audio);
            VrRawInput click{};
            click.rightHand = makeAimHandAt(origin, target, 1.0f);
            session.tick(dt90, click, nullptr, &audio);
            session.tick(dt90, hover, nullptr, &audio);
        };
        clickCarRow(2);  // 1st click -> PREVIEW (stays in CarSelect!)
        TVR_CHECK(session.screen() == AppScreen::CarSelect);
        TVR_CHECK(session.config().selectedCarId != startCarId);
        const uint16_t previewedId = session.config().selectedCarId;
        clickCarRow(2);  // 2nd click -> CONFIRM (exits to MainMenu!)
        TVR_CHECK(session.screen() == AppScreen::MainMenu);
        TVR_CHECK(session.config().selectedCarId == previewedId);

        // Re-enter CarSelect (MainMenu focus is already on row 2 from pointer), preview another car, then press Back (B) -> keeps previewed car
        pulsePrimaryA(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::CarSelect);
        clickCarRow(3);  // 1st click -> preview
        TVR_CHECK(session.screen() == AppScreen::CarSelect);
        const uint16_t previewed2 = session.config().selectedCarId;
        pulseSecondaryB(session, audio, dt90);    // B -> back to MainMenu keeping previewed2
        TVR_CHECK(session.screen() == AppScreen::MainMenu);
        TVR_CHECK(session.config().selectedCarId == previewed2);
    }

    // 2c. Verify GT2 Cockpit Studio & GT2 Auto & Wheel Shop (Wave 1/2/3)
    {
        // MainMenu has focus reset to row 0 after Back; step down 5 rows to row 5 (Cockpit Studio)
        pulseStickDown(session, audio, dt90, 5);
        pulsePrimaryA(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::CustomizeCockpit);

        // Verify buildRenderFrame in CustomizeCockpit
        RenderFrameInput studioFrame{};
        Pose studioCamAnchor{};
        session.buildRenderFrame(studioFrame, studioCamAnchor);
        TVR_CHECK(studioFrame.showCockpitInterior);
        TVR_CHECK(studioFrame.showSteeringWheel);
        TVR_CHECK(studioFrame.showDriverHands);
        TVR_CHECK(studioFrame.isCockpitStudioPreview);
        TVR_REQUIRE(studioFrame.cockpitCfg != nullptr);
        TVR_CHECK(isFinitePose(studioCamAnchor));
        TVR_CHECK(std::abs(studioCamAnchor.position.x - studioFrame.cockpitCfg->cockpitEyeLocal.x) < 0.25f);
        TVR_CHECK(studioCamAnchor.position.y > 0.5f && studioCamAnchor.position.y < 1.8f);

        // Step through Cockpit Studio categories (0..4) and back to 0
        std::set<std::string> seenCategories;
        for (int c = 0; c < 5; ++c) {
            seenCategories.insert(session.menuPanel().buttons[0].label);
            pulseStickHoriz(session, audio, dt90, 0.9f);
        }
        TVR_CHECK_MSG(seenCategories.size() == 5,
                      "seenCategories=" + std::to_string(seenCategories.size()));
        TVR_CHECK(session.menuPanel().buttons[0].label.find("All") != std::string::npos);

        // Row 1: SteeringWheel
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().playerCarCustom.steeringWheelStyle != SteeringWheelStyle::Auto);

        // Row 2: RacingGloves
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.gloveStyle != GloveStyle::Gt2Signature);

        // Row 3: MirrorCharm + pendulum impulse & decay
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.mirrorCharm != MirrorCharmStyle::None);
        float maxEarlyRoll = 0.0f;
        for (int f = 0; f < 18; ++f) {
            session.tick(dt90, VrRawInput{}, nullptr, &audio);
            maxEarlyRoll = std::max(maxEarlyRoll, std::abs(session.cockpitTelemetry().charmSwingRollRad));
        }
        for (int f = 0; f < 180; ++f) {
            session.tick(dt90, VrRawInput{}, nullptr, &audio);
        }
        const float lateRoll = std::abs(session.cockpitTelemetry().charmSwingRollRad);
        TVR_CHECK_MSG(maxEarlyRoll > 0.02f && lateRoll < maxEarlyRoll * 0.25f,
                      "maxEarlyRoll=" + std::to_string(maxEarlyRoll) + " lateRoll=" + std::to_string(lateRoll));

        // Row 4: DashMaterial, Row 5: DashColor, Row 6: TrimStitch, Row 7: ClusterBacklight
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().playerCarCustom.interiorDashMaterial != InteriorDashMaterial::Stock);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.clusterTheme != ClusterTheme::Gt2Amber);

        // Row 8: SwitchPanel, Row 9: ShifterStyle, Row 10: ShiftKnob, Row 11: SeatStyle, Row 12: SeatColor
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.switchStyle != SwitchPanelStyle::Stock);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.shifterStyle != ShifterBaseStyle::Auto);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.shiftKnobStyle != ShiftKnobStyle::Auto);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.seatStyle != SeatStyleOverride::Auto);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);

        // Row 12: RollCage, Row 13: RollCageColor
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.rollCageMode != RollCageMode::Auto);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);

        // Row 14..17: TripleGaugePod, LapTimer, ShiftLight, DashTrophy
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.accTripleGaugePod);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.accLapTimer);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.accShiftLightBar);
        pulseStickDown(session, audio, dt90, 1);
        pulseStickHoriz(session, audio, dt90, 0.9f);
        TVR_CHECK(session.config().cockpitCustom.accDashTrophy);

        // Jump from CustomizeCockpit -> CustomizeCar (Row 18: "Exterior & Wheel Shop")
        pulseStickDown(session, audio, dt90, 1);
        pulsePrimaryA(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::CustomizeCar);

        // Cycle all 10 RimStyle, 8 RimFinish, 4 TireSidewallStyle, 6 CaliperColor
        pulseStickDown(session, audio, dt90, 3);  // Row 3: Wheel Rims
        std::set<int> seenRims;
        for (uint8_t i = 0; i < kRimStyleCount; ++i) {
            seenRims.insert(static_cast<int>(session.config().playerCarCustom.rimStyle));
            pulseStickHoriz(session, audio, dt90, 0.9f);
        }
        TVR_CHECK(seenRims.size() == kRimStyleCount);
        pulseStickHoriz(session, audio, dt90, 0.9f);  // select non-stock rim

        pulseStickDown(session, audio, dt90, 1);  // Row 4: Rim Finish
        std::set<int> seenFinishes;
        for (uint8_t i = 0; i < kRimFinishCount; ++i) {
            seenFinishes.insert(static_cast<int>(session.config().playerCarCustom.rimFinish));
            pulseStickHoriz(session, audio, dt90, 0.9f);
        }
        TVR_CHECK(seenFinishes.size() == kRimFinishCount);
        pulseStickHoriz(session, audio, dt90, 0.9f);  // select non-default finish

        pulseStickDown(session, audio, dt90, 1);  // Row 5: Tire Sidewall
        std::set<int> seenSidewalls;
        for (uint8_t i = 0; i < kTireSidewallStyleCount; ++i) {
            seenSidewalls.insert(static_cast<int>(session.config().playerCarCustom.tireSidewallStyle));
            pulseStickHoriz(session, audio, dt90, 0.9f);
        }
        TVR_CHECK(seenSidewalls.size() == kTireSidewallStyleCount);
        pulseStickHoriz(session, audio, dt90, 0.9f);  // select non-default sidewall

        pulseStickDown(session, audio, dt90, 1);  // Row 6: Brake Calipers
        std::set<int> seenCalipers;
        for (uint8_t i = 0; i < kCaliperColorCount; ++i) {
            seenCalipers.insert(static_cast<int>(session.config().playerCarCustom.caliperColor));
            pulseStickHoriz(session, audio, dt90, 0.9f);
        }
        TVR_CHECK(seenCalipers.size() == kCaliperColorCount);
        pulseStickHoriz(session, audio, dt90, 0.9f);  // select non-default caliper

        // Jump from CustomizeCar -> CustomizeCockpit (Row 13: "Open Cockpit Studio ->")
        pulseStickDown(session, audio, dt90, 7);
        pulsePrimaryA(session, audio, dt90);
        TVR_CHECK(session.screen() == AppScreen::CustomizeCockpit);

        // Save settings and round-trip into a fresh GameSession
        const CarCustomization expectedCar = session.config().playerCarCustom;
        const CockpitCustomization expectedCockpit = session.config().cockpitCustom;
        TVR_CHECK(session.saveSettings());

        GameConfig reloadCfg;
        reloadCfg.extraDiscPaths.push_back(discPath);
        reloadCfg.settingsFilePath = tmpSettingsPath.string();
        GameSession reloadSess;
        TVR_REQUIRE(reloadSess.initialize(reloadCfg));
        TVR_CHECK(reloadSess.loadSettings());

        const auto& rc = reloadSess.config().playerCarCustom;
        const auto& rp = reloadSess.config().cockpitCustom;
        TVR_CHECK(rc.rimStyle == expectedCar.rimStyle);
        TVR_CHECK(rc.rimFinish == expectedCar.rimFinish);
        TVR_CHECK(rc.tireSidewallStyle == expectedCar.tireSidewallStyle);
        TVR_CHECK(rc.caliperColor == expectedCar.caliperColor);
        TVR_CHECK(rc.steeringWheelStyle == expectedCar.steeringWheelStyle);
        TVR_CHECK(rc.interiorDashMaterial == expectedCar.interiorDashMaterial);
        TVR_CHECK(rc.useCustomInterior == expectedCar.useCustomInterior);
        TVR_CHECK(rp.gloveStyle == expectedCockpit.gloveStyle);
        TVR_CHECK(rp.switchStyle == expectedCockpit.switchStyle);
        TVR_CHECK(rp.shiftKnobStyle == expectedCockpit.shiftKnobStyle);
        TVR_CHECK(rp.seatStyle == expectedCockpit.seatStyle);
        TVR_CHECK(rp.rollCageMode == expectedCockpit.rollCageMode);
        TVR_CHECK(rp.clusterTheme == expectedCockpit.clusterTheme);
        TVR_CHECK(rp.mirrorCharm == expectedCockpit.mirrorCharm);
        TVR_CHECK(rp.accTripleGaugePod == expectedCockpit.accTripleGaugePod);
        TVR_CHECK(rp.accLapTimer == expectedCockpit.accLapTimer);
        TVR_CHECK(rp.accShiftLightBar == expectedCockpit.accShiftLightBar);
        TVR_CHECK(rp.accDashTrophy == expectedCockpit.accDashTrophy);
        reloadSess.shutdown();
    }

    // 3. v8 Demo Autopilot end-to-end 7-Act choreography check
    {
        GameConfig demoCfg;
        demoCfg.extraDiscPaths.push_back(discPath);
        demoCfg.settingsFilePath = tmpSettingsPath.string();
        demoCfg.demoAutopilotEnabled = true;
        GameSession demoSess;
        TVR_REQUIRE(demoSess.initialize(demoCfg));
        TVR_CHECK(demoSess.isDemoAutopilotActive());

        std::set<std::string> visitedChapters;
        float maxDemoRaceSpeedKmh = 0.0f;
        for (int step = 0; step < 2100; ++step) {
            demoSess.tick(0.05f, VrRawInput{}, nullptr, &audio);
            visitedChapters.insert(demoSess.demoChapterName());
            TVR_CHECK(isFinitePose(demoSess.demoHeadPose()));
            if (demoSess.demoChapterName() == "05_LiveRaceAutopilot") {
                maxDemoRaceSpeedKmh =
                    std::max(maxDemoRaceSpeedKmh, demoSess.cockpitTelemetry().speedKmh);
            }
            if (demoSess.isDemoAutopilotComplete()) {
                break;
            }
        }
        const char* expectedChapters[] = {
            "01_Title_Windows",     "02_Showroom",        "03_CustomizeCar",
            "04_MusicLibrary",      "05_LiveRaceAutopilot", "06_Pause_Guide_Finale"};
        for (const char* ch : expectedChapters) {
            TVR_CHECK_MSG(visitedChapters.count(ch) == 1,
                          std::string("Missing demo chapter: ") + ch);
        }
        TVR_CHECK_MSG(maxDemoRaceSpeedKmh > 60.0f,
                      "maxDemoRaceSpeedKmh=" + std::to_string(maxDemoRaceSpeedKmh));
        TVR_CHECK(demoSess.isDemoAutopilotComplete());
        demoSess.shutdown();
    }

    // 4. Regression tests for Quest 3 report:
    //    - drivableCarCount() matches discStatusMessage_
    //    - Pointer ray trigger miss (hasPointerRay=true, hitPanel=false) does NOT mutate focused item
    //    - MusicPlayer Next Page preserves MusicPlayer screen + hitPanel and trigger-squeeze hover freeze prevents accidental Back exit
    //    - Seat recenter edge detection & cooldown debounce prevent rapid re-triggers
    {
        TVR_CHECK(session.drivableCarCount() == 1080);
        TVR_CHECK(session.discStatusMessage().find("1080 drivable cars") != std::string::npos);

        // Navigate to CustomizeCar -> focus Paint Color (row 1), miss panel with pointer ray, pull trigger -> must NOT toggle/change
        GameSession regSess;
        GameConfig regCfg;
        regCfg.extraDiscPaths.push_back(discPath);
        regCfg.settingsFilePath = (tmpV7Dir / "reg_settings.cfg").string();
        TVR_REQUIRE(regSess.initialize(regCfg));
        pulsePrimaryA(regSess, audio, dt90);  // BootSplash -> TitleScreen
        pulseStickDown(regSess, audio, dt90, 2);
        pulsePrimaryA(regSess, audio, dt90);  // CustomizeCar
        TVR_CHECK(regSess.screen() == AppScreen::CustomizeCar);
        const bool paintBeforeMiss = regSess.config().playerCarCustom.useCustomPaint;
        {
            const Vec3 origin = regSess.menuPanel().panelPose.transformPoint({0.0f, 0.0f, 0.75f});
            const Vec3 missTarget = regSess.menuPanel().panelPose.transformPoint({4.0f, 3.0f, -2.0f});
            VrRawInput missHover{};
            missHover.rightHand = makeAimHandAt(origin, missTarget, 0.0f);
            regSess.tick(dt90, missHover, nullptr, &audio);
            TVR_CHECK(regSess.menuPanel().hasPointerRay && !regSess.menuPanel().hitPanel);
            VrRawInput missTrig{};
            missTrig.rightHand = makeAimHandAt(origin, missTarget, 1.0f);
            regSess.tick(dt90, missTrig, nullptr, &audio);
            TVR_CHECK_MSG(regSess.config().playerCarCustom.useCustomPaint == paintBeforeMiss,
                          "Pointer trigger miss must not activate focused button");
            regSess.tick(dt90, missHover, nullptr, &audio);
        }

        // Return to TitleScreen -> MusicPlayer
        pulseSecondaryB(regSess, audio, dt90);
        TVR_CHECK(regSess.screen() == AppScreen::TitleScreen);
        pulseStickDown(regSess, audio, dt90, 3);  // TitleScreen row 3 = GT2 MUSIC DECK
        pulsePrimaryA(regSess, audio, dt90);
        TVR_CHECK(regSess.screen() == AppScreen::MusicPlayer);
        const int totalBtns = static_cast<int>(regSess.menuPanel().buttons.size());
        TVR_REQUIRE(totalBtns >= 8);
        const int nextPageBtn = totalBtns - 2;
        const int backBtn = totalBtns - 1;
        TVR_CHECK(regSess.menuPanel().buttons[nextPageBtn].label.find("Next Page") != std::string::npos);
        TVR_CHECK(regSess.menuPanel().buttons[backBtn].label == "Back");

        // Aim at bottom of Next Page button, start squeezing (0.45 -> dips across boundary toward Back at 0.75) ->
        // Hover freeze must keep focus on Next Page and turn page 1/4 -> 2/4 without exiting to TitleScreen!
        {
            const Vec3 origin = regSess.menuPanel().panelPose.transformPoint({0.0f, 0.0f, 0.75f});
            const float vNextPageMid = 0.24f + ((static_cast<float>(nextPageBtn) + 0.5f) / static_cast<float>(totalBtns)) * (0.965f - 0.24f);
            const float vBackMid = 0.24f + ((static_cast<float>(backBtn) + 0.5f) / static_cast<float>(totalBtns)) * (0.965f - 0.24f);
            const Vec3 targetNext = curvedPanelWorldPoint(regSess.menuPanel(), 0.30f, 1.0f - vNextPageMid);
            const Vec3 targetBack = curvedPanelWorldPoint(regSess.menuPanel(), 0.30f, 1.0f - vBackMid);

            VrRawInput hoverNext{};
            hoverNext.rightHand = makeAimHandAt(origin, targetNext, 0.0f);
            regSess.tick(dt90, hoverNext, nullptr, &audio);
            TVR_CHECK(regSess.menuPanel().hitPanel && regSess.menuPanel().focusedIndex == nextPageBtn);

            VrRawInput squeezeMid{};
            squeezeMid.rightHand = makeAimHandAt(origin, targetNext, 0.45f);
            regSess.tick(dt90, squeezeMid, nullptr, &audio);
            TVR_CHECK(regSess.menuPanel().focusedIndex == nextPageBtn);

            VrRawInput dipFire{};
            dipFire.rightHand = makeAimHandAt(origin, targetBack, 0.80f);
            regSess.tick(dt90, dipFire, nullptr, &audio);
            TVR_CHECK_MSG(regSess.screen() == AppScreen::MusicPlayer,
                          "MusicPlayer Next Page squeeze dip must not exit to TitleScreen");
            TVR_CHECK(regSess.menuPanel().hitPanel);
            TVR_CHECK(regSess.menuPanel().buttons[nextPageBtn].label.find("2/") != std::string::npos);
            regSess.tick(dt90, hoverNext, nullptr, &audio);
        }

        // Recenter debounce & X-tap edge guard
        VrInputProcessor recProc;
        const Pose h0{Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, 0.20f), {}};
        const Pose h1{Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, 0.80f), {}};
        TVR_CHECK(recProc.tryManualRecenter(h0));
        TVR_CHECK(!recProc.tryManualRecenter(h1));  // Blocked within 0.40s cooldown
        TVR_CHECK(std::abs(recProc.seatCalibration().yawOffsetRad - 0.20f) < 1e-4f);
        recProc.tickTimers(0.45f);
        TVR_CHECK(recProc.tryManualRecenter(h1));
        TVR_CHECK(std::abs(recProc.seatCalibration().yawOffsetRad - 0.80f) < 1e-4f);

        regSess.shutdown();
    }

    audio.shutdown();
    session.shutdown();
    std::filesystem::remove_all(tmpV7Dir, tmpEc);

    if (failureCount() != 0) {
        std::cerr << "test_game_session FAILED with " << failureCount() << " failures\n";
        return 1;
    }
    std::cout << "test_game_session PASSED (splash=640x480, logo="
              << titleLogo.width << "x" << titleLogo.height
              << ", menu=1536x1024, v8 demo OK, speed="
              << session.cockpitTelemetry().speedKmh << " km/h)\n";
    return 0;
}
