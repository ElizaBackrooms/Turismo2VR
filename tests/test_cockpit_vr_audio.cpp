#include "test_common.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "../core/render/glb_loader.h"
#include "../core/render/render_internal.h"
#include "turismo/audio.h"
#include "turismo/car_loader.h"
#include "turismo/cockpit.h"
#include "turismo/disc_reader.h"
#include "turismo/renderer.h"
#include "turismo/vr_input.h"

namespace {

using namespace turismo;
using namespace turismo::test;

void checkMeshValid(const SubMesh& sm, const char* name, bool strictUnitNormalAndUv = false) {
    TVR_CHECK_MSG(!sm.vertices.empty(), name);
    TVR_CHECK_MSG(!sm.indices.empty(), name);
    TVR_CHECK_MSG(sm.indices.size() % 3 == 0, name);
    for (const Vertex& v : sm.vertices) {
        TVR_CHECK(isFiniteVec3(v.pos));
        TVR_CHECK(isFiniteVec3(v.normal));
        TVR_CHECK(std::isfinite(v.uv.x) && std::isfinite(v.uv.y));
        if (strictUnitNormalAndUv) {
            const float nLen = v.normal.length();
            TVR_CHECK_MSG(nLen > 0.90f && nLen < 1.10f, name);
            TVR_CHECK_MSG(v.uv.x >= -1e-3f && v.uv.x <= 1.001f, name);
            TVR_CHECK_MSG(v.uv.y >= -1e-3f && v.uv.y <= 1.001f, name);
        }
    }
    for (uint32_t idx : sm.indices) {
        TVR_CHECK(idx < sm.vertices.size());
    }
}

bool rayTriangleIntersect(const Vec3& orig,
                          const Vec3& dir,
                          const Vec3& v0,
                          const Vec3& v1,
                          const Vec3& v2,
                          float& outT) {
    const Vec3 e1 = v1 - v0;
    const Vec3 e2 = v2 - v0;
    const Vec3 pvec = dir.cross(e2);
    const float det = e1.dot(pvec);
    if (std::abs(det) < 1e-7f) {
        return false;
    }
    const float invDet = 1.0f / det;
    const Vec3 tvec = orig - v0;
    const float u = tvec.dot(pvec) * invDet;
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    const Vec3 qvec = tvec.cross(e1);
    const float v = dir.dot(qvec) * invDet;
    if (v < 0.0f || u + v > 1.0f) {
        return false;
    }
    const float t = e2.dot(qvec) * invDet;
    if (t > 1e-3f) {
        outT = t;
        return true;
    }
    return false;
}

bool rayHitsSubMeshForward(const SubMesh& sm, const Vec3& orig, const Vec3& dir, float maxDist) {
    for (size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
        const Vec3& v0 = sm.vertices[sm.indices[i + 0]].pos;
        const Vec3& v1 = sm.vertices[sm.indices[i + 1]].pos;
        const Vec3& v2 = sm.vertices[sm.indices[i + 2]].pos;
        float t = 0.0f;
        if (rayTriangleIntersect(orig, dir, v0, v1, v2, t) && t < maxDist) {
            return true;
        }
    }
    return false;
}

void writePpm(const std::string& path, const RgbaTexture& tex) {
    std::ofstream out(path, std::ios::binary);
    TVR_REQUIRE(out.is_open());
    out << "P6\n" << tex.width << " " << tex.height << "\n255\n";
    for (size_t i = 0; i + 3 < tex.rgba.size(); i += 4) {
        out.put(static_cast<char>(tex.rgba[i + 0]));
        out.put(static_cast<char>(tex.rgba[i + 1]));
        out.put(static_cast<char>(tex.rgba[i + 2]));
    }
}

void writeSubMeshObj(const std::string& path, const SubMesh& sm) {
    std::ofstream out(path);
    TVR_REQUIRE(out.is_open());
    for (const Vertex& v : sm.vertices) {
        out << "v " << v.pos.x << " " << v.pos.y << " " << v.pos.z << "\n";
        out << "vt " << v.uv.x << " " << (1.0f - v.uv.y) << "\n";
        out << "vn " << v.normal.x << " " << v.normal.y << " " << v.normal.z << "\n";
        out << "vc " << static_cast<int>(v.color.r) << " "
            << static_cast<int>(v.color.g) << " "
            << static_cast<int>(v.color.b) << " "
            << static_cast<int>(v.color.a) << " " << v.envWeight << "\n";
    }
    for (size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
        const uint32_t a = sm.indices[i + 0] + 1;
        const uint32_t b = sm.indices[i + 1] + 1;
        const uint32_t c = sm.indices[i + 2] + 1;
        out << "f " << a << "/" << a << "/" << a << " "
            << b << "/" << b << "/" << b << " "
            << c << "/" << c << "/" << c << "\n";
    }
}

void writeClippedCarHoodObj(const std::string& path, const CarModel& car, float cutZ) {
    std::ofstream out(path);
    TVR_REQUIRE(out.is_open());
    if (car.bodyLods.empty()) {
        return;
    }
    uint32_t base = 1;
    for (const SubMesh& sm : car.bodyLods[0].submeshes) {
        if (sm.textureIndex < 0) {
            continue;
        }
        std::vector<uint32_t> remap(sm.vertices.size(), 0);
        uint32_t localCount = 0;
        for (size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
            const uint32_t i0 = sm.indices[i + 0];
            const uint32_t i1 = sm.indices[i + 1];
            const uint32_t i2 = sm.indices[i + 2];
            const Vertex& v0 = sm.vertices[i0];
            const Vertex& v1 = sm.vertices[i1];
            const Vertex& v2 = sm.vertices[i2];
            if (v0.pos.z > cutZ && v1.pos.z > cutZ && v2.pos.z > cutZ) {
                continue;
            }
            for (uint32_t idx : {i0, i1, i2}) {
                if (remap[idx] == 0) {
                    const Vertex& v = sm.vertices[idx];
                    out << "v " << v.pos.x << " " << v.pos.y << " " << v.pos.z << "\n";
                    out << "vt " << v.uv.x << " " << (1.0f - v.uv.y) << "\n";
                    out << "vn " << v.normal.x << " " << v.normal.y << " " << v.normal.z << "\n";
                    remap[idx] = base + localCount++;
                }
            }
            out << "f " << remap[i0] << "/" << remap[i0] << "/" << remap[i0] << " "
                << remap[i1] << "/" << remap[i1] << "/" << remap[i1] << " "
                << remap[i2] << "/" << remap[i2] << "/" << remap[i2] << "\n";
        }
        base += localCount;
    }
}

void verifyGt2CamerasForCar(const DiscReader& disc, uint16_t carId) {
    CarLoader carLoader;
    // Verify forward windshield raycast visibility across all 8 cockpit archetypes (both LHD and RHD)
    {
        CarModel baseCar;
        TVR_REQUIRE(carLoader.loadCar(disc, 1, 0, baseCar, false));
        const CockpitConfig baseCfg = buildCockpitConfig(baseCar);
        for (int archIdx = 0; archIdx < 8; ++archIdx) {
            const CockpitArchetype arch = static_cast<CockpitArchetype>(archIdx);
            for (bool rhd : {false, true}) {
                CockpitConfig archCfg = baseCfg;
                archCfg.archetype = arch;
                archCfg.isRightHandDrive = rhd;
                const float sideSign = rhd ? 1.0f : -1.0f;
                const float sideMag = std::max(0.28f, std::abs(baseCfg.driverSideX));
                archCfg.driverSideX = sideSign * sideMag;
                archCfg.cockpitEyeLocal.x = archCfg.driverSideX;
                archCfg.driverEyeLocal.x = archCfg.driverSideX;
                archCfg.steeringWheelHubLocal.x = archCfg.driverSideX;
                archCfg.dashClusterLocal.x = archCfg.driverSideX;
                archCfg.driverSeatLocal.x = archCfg.driverSideX;
                archCfg.passengerSeatLocal.x = -archCfg.driverSideX;
                archCfg.pedalPivotLocal.x = archCfg.driverSideX;
                archCfg.isOpenRoadster = (arch == CockpitArchetype::OpenRoadster);
                archCfg.hasRollCage = (arch == CockpitArchetype::RallyWrc || arch == CockpitArchetype::RaceLm);

                const CockpitMeshBundle bundle = buildVehicleCockpitMeshes(baseCar, archCfg);
                checkMeshValid(bundle.shell, "arch_cockpit_shell");
                const std::string tag = "arch=" + std::to_string(archIdx) + (rhd ? " RHD" : " LHD");
                TVR_CHECK_MSG(!rayHitsSubMeshForward(bundle.shell, archCfg.cockpitEyeLocal, {0.0f, 0.0f, -1.0f}, 4.0f),
                              "Windshield raycast blocked for " + tag);
            }
        }
    }

    // Verify buildDigitalClusterTexture across all 5 ClusterTheme modes and MenuPanelKind::CustomizeCockpit
    for (uint8_t themeIdx = 0; themeIdx < kClusterThemeCount; ++themeIdx) {
        CockpitTelemetry tel{};
        tel.rpm = 6200.0f;
        tel.redlineRpm = 7500.0f;
        tel.maxRpm = 9000.0f;
        tel.speedMph = 112.0f;
        tel.speedKmh = 180.0f;
        tel.gear = 4;
        tel.clusterTheme = static_cast<ClusterTheme>(themeIdx);
        const RgbaTexture clTex = render_internal::buildDigitalClusterTexture(tel);
        TVR_CHECK_MSG(clTex.valid() && clTex.width == 512 && clTex.height == 256,
                      "clusterTheme=" + std::to_string(themeIdx));
    }
    {
        VrMenuPanelState studioPanel{};
        studioPanel.visible = true;
        studioPanel.kind = MenuPanelKind::CustomizeCockpit;
        studioPanel.title = "GT2 COCKPIT STUDIO";
        studioPanel.subtitle = "1999 Cabin & Driver Fitting";
        studioPanel.infoLines = {"Wheel: GT2 Yoke | Gloves: Carbon Pro", "Cluster: Tokyo Cyan | Charm: Fuzzy Dice"};
        studioPanel.buttons = {
            {"Category: All", "Filter categories", true, true, true},
            {"Steering Wheel: GT2 Yoke", "Cycle wheel", false, false, true},
            {"Back", "Return", false, false, true}
        };
        const RgbaTexture studioTex = render_internal::buildMenuPanelTexture(studioPanel);
        TVR_CHECK(studioTex.valid() && studioTex.width == 1536 && studioTex.height == 1024);
    }

    CarModel car;
    TVR_REQUIRE(carLoader.loadCar(disc, carId, 0, car, false));

    const CockpitConfig cfg = buildCockpitConfig(car);
    TVR_CHECK(isFiniteVec3(cfg.bumperEyeLocal));
    TVR_CHECK(isFiniteVec3(cfg.chaseEyeLocal));
    TVR_CHECK(std::abs(cfg.bumperEyeLocal.x) < 1e-4f);
    TVR_CHECK(cfg.bumperEyeLocal.y >= 0.65f && cfg.bumperEyeLocal.y <= 1.05f);
    TVR_CHECK(cfg.bumperEyeLocal.z <= car.bodyBounds.min.z + 0.05f);
    TVR_CHECK(std::abs(cfg.chaseEyeLocal.x) < 1e-4f);
    TVR_CHECK(cfg.chaseEyeLocal.y >= 1.75f && cfg.chaseEyeLocal.y <= 2.35f);
    TVR_CHECK(cfg.chaseEyeLocal.z >= car.bodyBounds.max.z + 2.5f);

    std::cout << "[INFO] GT2 Cameras Car " << carId << " ('" << car.spec.name
              << "'): bumper=(" << cfg.bumperEyeLocal.x << "," << cfg.bumperEyeLocal.y << "," << cfg.bumperEyeLocal.z
              << ") chase=(" << cfg.chaseEyeLocal.x << "," << cfg.chaseEyeLocal.y << "," << cfg.chaseEyeLocal.z << ")\n";
}

void testCockpitAndRendererMath(const DiscReader& disc, const std::string& exportDir) {
    // Verify procedural 2048x2048 PBR atlas and 1024x512 gauge texture
    const RgbaTexture atlas = render_internal::buildCockpitMaterialAtlasTexture();
    TVR_CHECK(atlas.valid() && atlas.width == 2048 && atlas.height == 2048);
    const RgbaTexture gauge = render_internal::buildGaugeClusterFaceTexture(7000.0f, 8500.0f, true);
    TVR_CHECK(gauge.valid() && gauge.width == 1024 && gauge.height == 512);

    // Verify all 8 cockpit_*.glb, 6 wheel_*.glb, 3 seat_*.glb, 4 glove_*.glb, and 3 shifter_*.glb assets
    const char* kGlbAssets[] = {
        "cockpit/cockpit_jdm_90s.glb",
        "cockpit/cockpit_jdm_compact.glb",
        "cockpit/cockpit_euro_gt.glb",
        "cockpit/cockpit_muscle_classic.glb",
        "cockpit/cockpit_rally_wrc.glb",
        "cockpit/cockpit_race_lm.glb",
        "cockpit/cockpit_italian_mid.glb",
        "cockpit/cockpit_open_roadster.glb",
        "cockpit/wheel_jdm_sport.glb",
        "cockpit/wheel_euro_gt.glb",
        "cockpit/wheel_muscle_classic.glb",
        "cockpit/wheel_rally_wrc.glb",
        "cockpit/wheel_race_lm.glb",
        "cockpit/wheel_gt2_yoke.glb",
        "cockpit/glove_left_grip.glb",
        "cockpit/glove_right_grip.glb",
        "cockpit/glove_left_open.glb",
        "cockpit/glove_right_open.glb",
        "cockpit/seat_bucket.glb",
        "cockpit/seat_gt_leather.glb",
        "cockpit/seat_classic_touring.glb",
        "cockpit/shifter_sport.glb",
        "cockpit/shifter_rally_seq.glb",
        "cockpit/shifter_gated.glb"
    };
    for (const char* glbRel : kGlbAssets) {
        SubMesh sm;
        TVR_CHECK_MSG(render_internal::loadGlbAsset(glbRel, sm), glbRel);
        checkMeshValid(sm, glbRel, true);
        if (std::string(glbRel).find("glove_") != std::string::npos) {
            float minU = 2.0f, maxU = -1.0f, minV = 2.0f, maxV = -1.0f;
            for (const Vertex& v : sm.vertices) {
                TVR_CHECK_MSG(v.uv.x >= 0.0f && v.uv.x <= 1.0f, glbRel);
                TVR_CHECK_MSG(v.uv.y >= 0.0f && v.uv.y <= 1.0f, glbRel);
                minU = std::min(minU, v.uv.x);
                maxU = std::max(maxU, v.uv.x);
                minV = std::min(minV, v.uv.y);
                maxV = std::max(maxV, v.uv.y);
            }
            TVR_CHECK_MSG(maxU > minU + 0.05f && maxV > minV + 0.05f, glbRel);
        }
    }

    // Verify named-mesh wheel pack (gt2_wheels.glb: 12 parts)
    {
        std::unordered_map<std::string, SubMesh> wheelParts;
        TVR_REQUIRE(render_internal::loadGlbNamedMeshesAsset("cockpit/gt2_wheels.glb", wheelParts));
        const char* kWheelPartNames[] = {
            "tire_sport", "brake_assembly",
            "rim_stock_oem", "rim_rays_te37", "rim_enkei_rp01", "rim_bbs_lm",
            "rim_watanabe_rs8", "rim_oz_superturismo", "rim_speedline_corse",
            "rim_advan_rg", "rim_work_equip", "rim_lm_centerlock"
        };
        for (const char* partName : kWheelPartNames) {
            const auto it = wheelParts.find(partName);
            TVR_CHECK_MSG(it != wheelParts.end(), std::string("Missing wheel part: ") + partName);
            if (it != wheelParts.end()) {
                checkMeshValid(it->second, partName, true);
                Aabb box;
                for (const Vertex& v : it->second.vertices) {
                    box.expand(v.pos);
                }
                const float maxExtent = std::max({std::abs(box.min.x), std::abs(box.max.x),
                                                  std::abs(box.min.y), std::abs(box.max.y),
                                                  std::abs(box.min.z), std::abs(box.max.z)});
                TVR_CHECK_MSG(maxExtent > 0.1f && maxExtent <= 1.25f,
                              std::string(partName) + " extent=" + std::to_string(maxExtent));
            }
        }
    }

    // Verify named-mesh cockpit parts pack (gt2_cockpit_parts.glb: 16 charms + 4 switches + 5 knobs + 4 add-ons + roll_cage_fia)
    {
        std::unordered_map<std::string, SubMesh> cockpitParts;
        TVR_REQUIRE(render_internal::loadGlbNamedMeshesAsset("cockpit/gt2_cockpit_parts.glb", cockpitParts));
        const char* kCockpitPartNames[] = {
            "charm_01", "charm_02", "charm_03", "charm_04",
            "charm_05", "charm_06", "charm_07", "charm_08",
            "charm_09", "charm_10", "charm_11", "charm_12",
            "charm_13", "charm_14", "charm_15", "charm_16",
            "switch_carbon_toggle", "switch_wrc_breaker", "switch_jdm_din_deck", "switch_night_motorsport",
            "knob_titanium_sphere", "knob_burnt_teardrop", "knob_chrome_gated", "knob_wrc_sequential", "knob_heritage_wood",
            "addon_triple_gauge_pod", "addon_lap_timer", "addon_shift_light_bar", "addon_dash_trophy",
            "roll_cage_fia"
        };
        for (const char* partName : kCockpitPartNames) {
            const auto it = cockpitParts.find(partName);
            TVR_CHECK_MSG(it != cockpitParts.end(), std::string("Missing cockpit part: ") + partName);
            if (it != cockpitParts.end()) {
                checkMeshValid(it->second, partName, false);
            }
        }
    }

    verifyGt2CamerasForCar(disc, 0);
    verifyGt2CamerasForCar(disc, 3);

    CarLoader carLoader;
    for (uint16_t cid : {uint16_t(0), uint16_t(3)}) {
        CarModel c;
        TVR_REQUIRE(carLoader.loadCar(disc, cid, 0, c, false));
        const CockpitConfig ccfg = buildCockpitConfig(c);
        const CockpitMeshBundle cb = buildVehicleCockpitMeshes(c, ccfg);
        checkMeshValid(cb.shell, "cockpit_shell");
        checkMeshValid(cb.mirrorScreen, "cockpit_mirror");
        checkMeshValid(cb.clusterScreen, "cockpit_cluster");
        checkMeshValid(cb.throttlePedal, "cockpit_throttle");
        checkMeshValid(cb.brakePedal, "cockpit_brake");
        TVR_CHECK_MSG(!rayHitsSubMeshForward(cb.shell, ccfg.cockpitEyeLocal, {0.0f, 0.0f, -1.0f}, 4.0f),
                      "Forward windshield sightline must be unobstructed");
    }

    // Verify forward windshield raycast visibility across all 8 cockpit archetypes (both LHD and RHD)
    {
        CarModel baseCar;
        TVR_REQUIRE(carLoader.loadCar(disc, 1, 0, baseCar, false));
        const CockpitConfig baseCfg = buildCockpitConfig(baseCar);
        for (int archIdx = 0; archIdx < 8; ++archIdx) {
            const CockpitArchetype arch = static_cast<CockpitArchetype>(archIdx);
            for (bool rhd : {false, true}) {
                CockpitConfig archCfg = baseCfg;
                archCfg.archetype = arch;
                archCfg.isRightHandDrive = rhd;
                const float sideSign = rhd ? 1.0f : -1.0f;
                const float sideMag = std::max(0.28f, std::abs(baseCfg.driverSideX));
                archCfg.driverSideX = sideSign * sideMag;
                archCfg.cockpitEyeLocal.x = archCfg.driverSideX;
                archCfg.driverEyeLocal.x = archCfg.driverSideX;
                archCfg.steeringWheelHubLocal.x = archCfg.driverSideX;
                archCfg.dashClusterLocal.x = archCfg.driverSideX;
                archCfg.driverSeatLocal.x = archCfg.driverSideX;
                archCfg.passengerSeatLocal.x = -archCfg.driverSideX;
                archCfg.pedalPivotLocal.x = archCfg.driverSideX;
                archCfg.isOpenRoadster = (arch == CockpitArchetype::OpenRoadster);
                archCfg.hasRollCage = (arch == CockpitArchetype::RallyWrc || arch == CockpitArchetype::RaceLm);

                const CockpitMeshBundle bundle = buildVehicleCockpitMeshes(baseCar, archCfg);
                checkMeshValid(bundle.shell, "arch_cockpit_shell");
                const std::string tag = "arch=" + std::to_string(archIdx) + (rhd ? " RHD" : " LHD");
                TVR_CHECK_MSG(!rayHitsSubMeshForward(bundle.shell, archCfg.cockpitEyeLocal, {0.0f, 0.0f, -1.0f}, 4.0f),
                              "Windshield raycast blocked for " + tag);
            }
        }
    }

    // Verify buildDigitalClusterTexture across all 5 ClusterTheme modes and MenuPanelKind::CustomizeCockpit
    for (uint8_t themeIdx = 0; themeIdx < kClusterThemeCount; ++themeIdx) {
        CockpitTelemetry tel{};
        tel.rpm = 6200.0f;
        tel.redlineRpm = 7500.0f;
        tel.maxRpm = 9000.0f;
        tel.speedMph = 112.0f;
        tel.speedKmh = 180.0f;
        tel.gear = 4;
        tel.clusterTheme = static_cast<ClusterTheme>(themeIdx);
        const RgbaTexture clTex = render_internal::buildDigitalClusterTexture(tel);
        TVR_CHECK_MSG(clTex.valid() && clTex.width == 512 && clTex.height == 256,
                      "clusterTheme=" + std::to_string(themeIdx));
    }
    {
        VrMenuPanelState studioPanel{};
        studioPanel.visible = true;
        studioPanel.kind = MenuPanelKind::CustomizeCockpit;
        studioPanel.title = "GT2 COCKPIT STUDIO";
        studioPanel.subtitle = "1999 Cabin & Driver Fitting";
        studioPanel.infoLines = {"Wheel: GT2 Yoke | Gloves: Carbon Pro", "Cluster: Tokyo Cyan | Charm: Fuzzy Dice"};
        studioPanel.buttons = {
            {"Category: All", "Filter categories", true, true, true},
            {"Steering Wheel: GT2 Yoke", "Cycle wheel", false, false, true},
            {"Back", "Return", false, false, true}
        };
        const RgbaTexture studioTex = render_internal::buildMenuPanelTexture(studioPanel);
        TVR_CHECK(studioTex.valid() && studioTex.width == 1536 && studioTex.height == 1024);
    }

    CarModel car;
    TVR_REQUIRE(carLoader.loadCar(disc, 0, 0, car, false));
    const CockpitConfig cfg = buildCockpitConfig(car);

    if (!exportDir.empty()) {
        std::filesystem::create_directories(exportDir);
        CockpitTelemetry sampleTel{};
        sampleTel.rpm = 6400.0f;
        sampleTel.redlineRpm = 7500.0f;
        sampleTel.maxRpm = 9000.0f;
        sampleTel.speedMph = 118.0f;
        sampleTel.speedKmh = 190.0f;
        sampleTel.gear = 4;
        sampleTel.throttle = 0.85f;
        sampleTel.brake = 0.0f;
        const RgbaTexture clTex = render_internal::buildDigitalClusterTexture(sampleTel);
        TVR_CHECK(clTex.valid() && clTex.width == 512 && clTex.height == 256);
        writePpm(exportDir + "/cockpit_cluster.ppm", clTex);

        const CockpitMeshBundle bundle0 = buildVehicleCockpitMeshes(car, cfg);
        writeClippedCarHoodObj(exportDir + "/cockpit_car0_hood.obj", car, cfg.hoodBounds.max.z + 0.02f);
        writeSubMeshObj(exportDir + "/cockpit_car0_shell.obj", bundle0.shell);
        std::cout << "[QA_COCKPIT] eye=(" << cfg.cockpitEyeLocal.x << "," << cfg.cockpitEyeLocal.y << ","
                  << cfg.cockpitEyeLocal.z << ") wheel=(" << cfg.steeringWheelHubLocal.x << ","
                  << cfg.steeringWheelHubLocal.y << "," << cfg.steeringWheelHubLocal.z << ") tilt="
                  << cfg.steeringWheelTiltRad << " arch=" << static_cast<int>(cfg.archetype)
                  << " seatL=(" << cfg.driverSeatLocal.x << "," << cfg.driverSeatLocal.y << ","
                  << cfg.driverSeatLocal.z << ") shifter=(" << cfg.shifterLocal.x << ","
                  << cfg.shifterLocal.y << "," << cfg.shifterLocal.z << ")\n";
    }

    // Comfort camera anchor: seat offset + horizon lock dampening
    Pose pitchedBody;
    pitchedBody.position = {10.0f, 2.0f, -20.0f};
    pitchedBody.orientation = Quat::fromAxisAngle({1.0f, 0.0f, 0.0f}, 0.35f);

    SeatCalibration seat;
    seat.seatOffsetMeters = {0.0f, 0.05f, -0.04f};

    ComfortSettings noLock{false, 0.0f, true, 0.65f};
    ComfortSettings fullLock{true, 1.0f, true, 0.65f};
    const Pose camNoLock = VrRenderer::computeComfortCameraAnchor(
        pitchedBody, cfg.driverEyeLocal, noLock, seat);
    const Pose camFullLock = VrRenderer::computeComfortCameraAnchor(
        pitchedBody, cfg.driverEyeLocal, fullLock, seat);
    TVR_CHECK(isFinitePose(camNoLock));
    TVR_CHECK(isFinitePose(camFullLock));
    const Vec3 upLocked = camFullLock.orientation.rotate({0.0f, 1.0f, 0.0f});
    const Vec3 upUnlocked = camNoLock.orientation.rotate({0.0f, 1.0f, 0.0f});
    TVR_CHECK(upLocked.y > upUnlocked.y + 0.04f);

    // Vignette increases with speed and impact
    const float vigSlow = VrRenderer::computeComfortVignette(5.0f, 0.0f, fullLock);
    const float vigFast = VrRenderer::computeComfortVignette(65.0f, 0.0f, fullLock);
    const float vigHit = VrRenderer::computeComfortVignette(20.0f, 0.9f, fullLock);
    TVR_CHECK(vigSlow >= 0.0f && vigFast > vigSlow && vigHit > vigSlow);
    TVR_CHECK(vigFast <= fullLock.vignetteMaxIntensity + 1e-4f);

    // Curved VR menu panel ray intersection
    Pose panelPose;
    panelPose.position = {0.0f, 1.2f, 0.0f};
    panelPose.orientation = Quat::identity();
    Vec2 hitUv{};
    const bool hitCenter = VrRenderer::intersectRayCurvedPanel(
        {0.0f, 1.2f, 0.0f}, {0.0f, 0.0f, -1.0f}, panelPose, 2.2f, 1.8f, 1.0f, hitUv);
    TVR_CHECK(hitCenter);
    TVR_CHECK(std::abs(hitUv.x - 0.5f) < 0.05f);
    TVR_CHECK(std::abs(hitUv.y - 0.5f) < 0.05f);

    const bool hitBackwards = VrRenderer::intersectRayCurvedPanel(
        {0.0f, 1.2f, 0.0f}, {0.0f, 0.0f, 1.0f}, panelPose, 2.2f, 1.8f, 1.0f, hitUv);
    TVR_CHECK(!hitBackwards);
    TVR_CHECK(kWindowScaleMax >= 2.2f);

    // Verify GT2-native procedural 3D custom rims across all 10 RimStyle x 8 RimFinish x 4 TireSidewallStyle
    for (uint8_t s = 0; s < kRimStyleCount; ++s) {
        for (uint8_t f = 0; f < kRimFinishCount; ++f) {
            for (uint8_t tw = 0; tw < kTireSidewallStyleCount; ++tw) {
                const SubMesh rm = render_internal::buildCustomRimWheelMesh(
                    static_cast<RimStyle>(s),
                    static_cast<RimFinish>(f),
                    0.32f,
                    0.24f,
                    static_cast<TireSidewallStyle>(tw));
                TVR_CHECK(!rm.vertices.empty() && !rm.indices.empty());
                TVR_CHECK(rm.indices.size() % 3 == 0);
            }
        }
    }
    // Verify procedural brake assembly across all 6 CaliperColor values
    for (uint8_t c = 0; c < kCaliperColorCount; ++c) {
        const SubMesh bm = render_internal::buildBrakeAssemblyMesh(
            0.32f, 0.24f, static_cast<CaliperColor>(c));
        checkMeshValid(bm, "brake_assembly_procedural", false);
    }
    const SubMesh sw = render_internal::buildGt2SteeringWheelMesh(0.165f);
    const SubMesh swHl = render_internal::buildGt2WheelHighlightRingMesh(0.165f);
    TVR_CHECK(sw.vertices.size() > 100 && sw.indices.size() > 100);
    TVR_CHECK(!swHl.vertices.empty() && !swHl.indices.empty());
    const SubMesh hall = render_internal::buildShowroomStudioFloorMesh();
    const SubMesh ttRing = render_internal::buildShowroomTurntableHighlightMesh();
    TVR_CHECK(hall.vertices.size() > 200 && !hall.indices.empty());
    TVR_CHECK(!ttRing.vertices.empty() && !ttRing.indices.empty());
    Aabb hallBox;
    for (const auto& v : hall.vertices) hallBox.expand(v.pos);
    TVR_CHECK(hallBox.size().y >= 4.0f && hallBox.size().x >= 10.0f && hallBox.size().z >= 9.0f);
    const char* qaEnv = std::getenv("TURISMO_EXPORT_QA_DIR");
    if (qaEnv && qaEnv[0] != '\0') {
        std::filesystem::create_directories(qaEnv);
        writeSubMeshObj(std::string(qaEnv) + "/custom_rim_te37.obj",
                        render_internal::buildCustomRimWheelMesh(RimStyle::Te37_6Spoke, RimFinish::Gold, 0.32f, 0.24f));
        writeSubMeshObj(std::string(qaEnv) + "/gt2_steering_wheel.obj", sw);
        writeSubMeshObj(std::string(qaEnv) + "/gt2_showroom_hall.obj", hall);
    }
}

void testVirtualSteeringWheelAndInput() {
    const Vec3 hub{-0.33f, 0.88f, -0.25f};
    const float aTop = VrInputProcessor::computeWheelPlaneAngle(hub, {hub.x, hub.y + 0.16f, hub.z});
    const float aRight = VrInputProcessor::computeWheelPlaneAngle(hub, {hub.x + 0.16f, hub.y, hub.z});
    const float aLeft = VrInputProcessor::computeWheelPlaneAngle(hub, {hub.x - 0.16f, hub.y, hub.z});
    TVR_CHECK(std::abs(aTop) < 1e-4f);
    TVR_CHECK(std::abs(aRight - (kPi * 0.5f)) < 1e-3f);
    TVR_CHECK(std::abs(aLeft + (kPi * 0.5f)) < 1e-3f);

    VrInputProcessor proc;
    proc.configureWheel(hub, 0.165f);
    proc.setSteeringMode(SteeringMode::VirtualWheelOnly);

    const Pose identityPose{};
    VrRawInput raw;
    raw.headPose = Pose{Quat::identity(), {0.0f, 0.0f, 0.0f}};
    raw.rightHand.active = true;
    raw.rightHand.grip = 1.0f;
    // Place right hand at top of wheel (12 o'clock) in car-local space
    raw.rightHand.gripPose.position = {hub.x, hub.y + 0.165f, hub.z};
    (void)proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    TVR_CHECK(proc.virtualWheel().rightGrabbed);

    // #103: Small hand wobble (~3 deg) is damped by center deadzone + expo
    const float wobbleRad = 0.05f;
    raw.rightHand.gripPose.position = {
        hub.x + 0.165f * std::sin(wobbleRad),
        hub.y + 0.165f * std::cos(wobbleRad),
        hub.z
    };
    CarControlInput wobbleOut = proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    TVR_CHECK_MSG(std::abs(wobbleOut.steer) < 0.03f, std::to_string(wobbleOut.steer));

    // #103: Dulled sensitivity (0.55) vs 1.0 across smooth 135 deg turn
    auto measureTurn = [&](float sens) -> float {
        VrInputProcessor wp;
        wp.configureWheel(hub, 0.165f);
        wp.setSteeringMode(SteeringMode::VirtualWheelOnly);
        wp.setVirtualWheelSensitivity(sens);
        VrRawInput r{};
        r.headPose = identityPose;
        r.rightHand.active = true;
        r.rightHand.grip = 1.0f;
        r.rightHand.gripPose.position = {hub.x, hub.y + 0.165f, hub.z};
        (void)wp.updateDrivingInput(r, identityPose, identityPose, kPhysicsDt);
        CarControlInput out{};
        const int steps = 20;
        const float targetRad = 2.356f;  // 135 deg
        for (int s = 1; s <= steps; ++s) {
            const float ang = targetRad * (static_cast<float>(s) / steps);
            r.rightHand.gripPose.position = {
                hub.x + 0.165f * std::sin(ang),
                hub.y + 0.165f * std::cos(ang),
                hub.z
            };
            out = wp.updateDrivingInput(r, identityPose, identityPose, kPhysicsDt);
        }
        return out.steer;
    };
    const float steerCalm = measureTurn(0.55f);
    const float steerFull = measureTurn(1.00f);
    TVR_CHECK_MSG(steerCalm > 0.05f && steerCalm < steerFull,
                  "calm=" + std::to_string(steerCalm) + " full=" + std::to_string(steerFull));

    // Continue sweep on proc for two-hand grab test
    CarControlInput rightTurn{};
    for (int s = 1; s <= 20; ++s) {
        const float ang = (2.2f * s) / 20.0f;
        raw.rightHand.gripPose.position = {
            hub.x + 0.165f * std::sin(ang),
            hub.y + 0.165f * std::cos(ang),
            hub.z
        };
        rightTurn = proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    }
    TVR_CHECK(proc.virtualWheel().wheelAngleRad > 0.5f);
    TVR_CHECK(rightTurn.steer > 0.05f && rightTurn.steer <= 1.0f);

    raw.leftHand.active = true;
    raw.leftHand.grip = 1.0f;
    raw.leftHand.gripPose.position = {hub.x - 0.165f, hub.y, hub.z};
    (void)proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    TVR_CHECK(proc.virtualWheel().leftGrabbed && proc.virtualWheel().rightGrabbed);

    raw.leftHand.grip = 0.0f;
    raw.rightHand.grip = 0.0f;
    proc.setSteeringMode(SteeringMode::ThumbstickOnly);
    raw.leftHand.active = true;
    raw.leftHand.thumbstick = {-0.8f, 0.0f};
    raw.rightHand.trigger = 0.85f;
    raw.leftHand.trigger = 0.0f;
    const CarControlInput stickInput = proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    TVR_CHECK(stickInput.steer < -0.5f);
    TVR_CHECK(stickInput.throttle > 0.8f);
    TVR_CHECK(stickInput.brake == 0.0f);

    // #48: Thumbstick steering animates wheel_.wheelAngleRad toward steer * 1.65f
    proc.setSteeringMode(SteeringMode::DualBoth);
    raw.leftHand.thumbstick = {-1.0f, 0.0f};
    raw.rightHand.thumbstick = {0.0f, 0.0f};
    for (int i = 0; i < 30; ++i) {
        (void)proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    }
    TVR_CHECK(proc.virtualWheel().wheelAngleRad < -1.0f);

    // #48: Tightened grab check - holding grip near lap does not grab wheel
    raw.leftHand.grip = 1.0f;
    raw.leftHand.gripPose.position = {hub.x, hub.y - 0.35f, hub.z + 0.25f};
    raw.rightHand.grip = 1.0f;
    raw.rightHand.gripPose.position = {hub.x + 0.30f, hub.y - 0.35f, hub.z + 0.25f};
    (void)proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    TVR_CHECK(!proc.virtualWheel().leftGrabbed && !proc.virtualWheel().rightGrabbed);

    // #48: Right thumbstick X fallback when left thumbstick X is neutral
    raw.leftHand.grip = 0.0f;
    raw.rightHand.grip = 0.0f;
    raw.leftHand.thumbstick = {0.0f, 0.0f};
    raw.rightHand.thumbstick = {0.85f, 0.0f};
    const CarControlInput rightStickInput = proc.updateDrivingInput(raw, identityPose, identityPose, kPhysicsDt);
    TVR_CHECK(rightStickInput.steer > 0.5f);

    proc.recenter(Pose{Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, 0.5f), {0.1f, 0.2f, 0.3f}});
    TVR_CHECK(std::abs(proc.seatCalibration().yawOffsetRad) > 0.4f);
    proc.adjustSeat(5.0f, 5.0f);
    TVR_CHECK(proc.seatCalibration().seatOffsetMeters.z <= 0.40f);
    TVR_CHECK(proc.seatCalibration().seatOffsetMeters.y <= 0.30f);
    proc.resetSeat();
    TVR_CHECK(proc.seatCalibration().seatOffsetMeters.length() < 1e-5f);

    CarPhysicsState carState;
    carState.rumbleIntensity = 0.5f;
    carState.impactImpulse = 0.8f;
    const HapticPulse h = proc.computeDrivingHaptics(carState, true);
    TVR_CHECK(h.leftAmplitude > 0.1f && h.rightAmplitude > 0.1f);

    // Verify directional left-kerb vibration asymmetry and linearized trigger pedal travel
    CarPhysicsState kerbState{};
    kerbState.forwardSpeedMps = 26.0f;
    kerbState.wheels[0].grounded = true;
    kerbState.wheels[0].surface = SurfaceType::Curb;
    kerbState.wheels[1].grounded = true;
    kerbState.wheels[1].surface = SurfaceType::Asphalt;
    const HapticPulse kh = proc.computeDrivingHaptics(kerbState, false);
    TVR_CHECK(kh.leftAmplitude > 0.45f && kh.leftAmplitude > kh.rightAmplitude + 0.25f);

    VrRawInput trigRaw{};
    trigRaw.rightHand.active = true;
    trigRaw.rightHand.trigger = 0.50f;
    trigRaw.leftHand.active = true;
    trigRaw.leftHand.trigger = 0.99f;
    const CarControlInput trigCtrl = proc.updateDrivingInput(trigRaw, Pose{}, Pose{}, 1.0f / 90.0f);
    TVR_CHECK(trigCtrl.throttle > 0.48f && trigCtrl.throttle < 0.52f);
    TVR_CHECK(trigCtrl.brake >= 0.999f);



    // Verify v7 builtin decals (1..10 including dynamic #00..#99 racing number) and floating window / mini music UV helpers
    for (int d = 1; d <= 10; ++d) {
        const RgbaTexture decal = render_internal::buildBuiltinDecalTexture(d, 42);
        TVR_CHECK_MSG(decal.valid() && decal.width >= 64 && decal.height >= 64,
                      "builtinDecal=" + std::to_string(d));
        size_t opaque = 0;
        for (size_t i = 3; i < decal.rgba.size(); i += 4) {
            if (decal.rgba[i] >= 128) ++opaque;
        }
        TVR_CHECK(opaque > 100);
    }
    const RgbaTexture decalNum42 = render_internal::buildBuiltinDecalTexture(10, 42);
    const RgbaTexture decalNum77 = render_internal::buildBuiltinDecalTexture(10, 77);
    TVR_CHECK(decalNum42.valid() && decalNum77.valid() && decalNum42.rgba != decalNum77.rgba);

    TVR_CHECK(kWindowScaleMin == 0.60f && kWindowScaleMax >= 2.20f);
    TVR_CHECK(isWindowTitleBarUv({0.50f, 0.95f}) && !isWindowResizeHandleUv({0.50f, 0.95f}));
    TVR_CHECK(isWindowResizeHandleUv({0.95f, 0.05f}) && !isWindowTitleBarUv({0.95f, 0.05f}));
    TVR_CHECK(!isWindowTitleBarUv({0.50f, 0.50f}) && !isWindowResizeHandleUv({0.50f, 0.50f}));

    for (uint8_t b = 1; b <= 4; ++b) {
        const MiniMusicBtnRect r = getMiniMusicButtonRect(b);
        const Vec2 centerUv{(r.minU + r.maxU) * 0.5f, 1.0f - (r.minVTopDown + r.maxVTopDown) * 0.5f};
        TVR_CHECK(isInsideMiniMusicWidgetUv(centerUv));
        TVR_CHECK_MSG(hitTestMiniMusicWidgetUv(centerUv) == b, "btn=" + std::to_string(b));
    }
    TVR_CHECK(!isInsideMiniMusicWidgetUv({0.20f, 0.50f}));
    TVR_CHECK(hitTestMiniMusicWidgetUv({0.20f, 0.50f}) == 0);
}

void testSpuAdpcmAndAudio(const DiscReader& disc) {
    std::array<uint8_t, 32> spuBytes{};
    spuBytes[0] = 0x08;
    spuBytes[1] = 0x04;
    for (int i = 2; i < 16; ++i) {
        spuBytes[i] = static_cast<uint8_t>((i & 1) ? 0x3A : 0x52);
    }
    spuBytes[16] = 0x17;
    spuBytes[17] = 0x03;
    for (int i = 18; i < 32; ++i) {
        spuBytes[i] = 0x2F;
    }

    SpuAdpcmSample sample;
    TVR_CHECK(decodeSpuAdpcm(spuBytes, sample));
    TVR_CHECK_MSG(sample.pcm.size() == 56, std::to_string(sample.pcm.size()));
    TVR_CHECK(sample.loops);
    TVR_CHECK(sample.loopStartSample == 0);
    bool nonZeroPcm = false;
    for (int16_t s : sample.pcm) {
        if (s != 0) {
            nonZeroPcm = true;
            break;
        }
    }
    TVR_CHECK(nonZeroPcm);

    const auto musicFile = disc.findFile("MUSIC.DAT");
    TVR_REQUIRE(musicFile.has_value());
    bool decodedRealXa = false;
    std::vector<int16_t> xaPcm;
    const uint32_t maxProbeSectors = std::min<uint32_t>(musicFile->size / kUserSectorBytes, 400);
    for (uint32_t off = 0; off < maxProbeSectors; ++off) {
        uint8_t raw[kRawSectorBytes]{};
        if (!disc.readRawSector2352(musicFile->lba + off, raw)) {
            continue;
        }
        if (decodeCdXaAdpcmSector(raw, xaPcm) && !xaPcm.empty()) {
            decodedRealXa = true;
            break;
        }
    }
    TVR_CHECK(decodedRealXa);
    TVR_CHECK_MSG(xaPcm.size() >= 2016 * 2, std::to_string(xaPcm.size()));

    AudioEngine engine;
    TVR_CHECK(engine.initialize(48000));
    TVR_CHECK(engine.loadSoundDat(disc));
    TVR_CHECK(engine.loadEngineBanks(disc, 0, 1));
    TVR_CHECK(engine.startMusicTrack(disc, 0, true));

    EngineSoundParams ep;
    ep.rpm = 5400.0f;
    ep.throttle = 0.85f;
    ep.turboSpool = 0.6f;
    ep.gearShifted = true;
    ep.speedMps = 45.0f;
    engine.updateEngine(ep);

    std::vector<float> mix(1024 * 2, 0.0f);
    engine.renderMix(mix.data(), 1024);
    double energy = 0.0;
    for (float f : mix) {
        TVR_CHECK(std::isfinite(f));
        TVR_CHECK(f >= -1.5f && f <= 1.5f);
        energy += static_cast<double>(f) * static_cast<double>(f);
    }
    TVR_CHECK(energy > 1e-4);

    // Spatialized GT2 rival car audio, near-field pan softening & 3D Doppler
    const Pose listener{Quat::identity(), {0.0f, 1.0f, 0.0f}};
    const Vec3 listenerVel{0.0f, 0.0f, -20.0f};
    const RivalEngineAudioState rightFar = AudioEngine::computeSpatialCarAudio(
        listener, listenerVel, {15.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -20.0f}, 5500.0f);
    const RivalEngineAudioState rightNear = AudioEngine::computeSpatialCarAudio(
        listener, listenerVel, {1.5f, 1.0f, 0.0f}, {0.0f, 0.0f, -20.0f}, 5500.0f);
    const RivalEngineAudioState leftFar = AudioEngine::computeSpatialCarAudio(
        listener, listenerVel, {-15.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -20.0f}, 5500.0f);
    TVR_CHECK(rightFar.active && rightNear.active && leftFar.active);
    TVR_CHECK(rightFar.gainR > rightFar.gainL);
    TVR_CHECK(leftFar.gainL > leftFar.gainR);
    const float panRatioFar =
        std::abs(rightFar.gainR - rightFar.gainL) / std::max(1e-5f, rightFar.gainR + rightFar.gainL);
    const float panRatioNear =
        std::abs(rightNear.gainR - rightNear.gainL) / std::max(1e-5f, rightNear.gainR + rightNear.gainL);
    TVR_CHECK_MSG(panRatioNear < panRatioFar,
                  "panRatioNear=" + std::to_string(panRatioNear) + " panRatioFar=" + std::to_string(panRatioFar));

    // Low-speed & high-speed Doppler
    const RivalEngineAudioState lowSpeedApproach = AudioEngine::computeSpatialCarAudio(
        listener, Vec3{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, -20.0f}, {0.0f, 0.0f, 3.0f}, 4500.0f);
    const RivalEngineAudioState receding = AudioEngine::computeSpatialCarAudio(
        listener, Vec3{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, -20.0f}, {0.0f, 0.0f, -35.0f}, 6500.0f);
    TVR_CHECK_MSG(lowSpeedApproach.dopplerPitch > 1.005f,
                  "lowSpeedApproach.dopplerPitch=" + std::to_string(lowSpeedApproach.dopplerPitch));
    TVR_CHECK_MSG(receding.dopplerPitch < 0.95f,
                  "receding.dopplerPitch=" + std::to_string(receding.dopplerPitch));

    // Verify active right-side rival renders cleanly into stereo mix when player & music are silent
    engine.stopMusic();
    EngineSoundParams silentPlayer{};
    silentPlayer.rpm = 0.0f;
    engine.updateEngine(silentPlayer);
    const std::array<RivalEngineAudioState, 1> singleRight = {rightFar};
    engine.updateRivalEngines(singleRight);
    std::vector<float> rivalMix(2048 * 2, 0.0f);
    engine.renderMix(rivalMix.data(), 2048);
    double energyL = 0.0;
    double energyR = 0.0;
    for (size_t i = 0; i < 2048; ++i) {
        const float l = rivalMix[i * 2 + 0];
        const float r = rivalMix[i * 2 + 1];
        TVR_CHECK(std::isfinite(l) && std::isfinite(r));
        energyL += static_cast<double>(l) * static_cast<double>(l);
        energyR += static_cast<double>(r) * static_cast<double>(r);
    }
    TVR_CHECK_MSG(energyR > 1e-4 && energyR > energyL * 1.2,
                  "energyL=" + std::to_string(energyL) + " energyR=" + std::to_string(energyR));

    // Verify GT2 MUSIC.DAT XA tracks (22 channels), pause/resume, and custom WAV discovery + playback
    const std::vector<MusicTrackInfo> discTracks = engine.listDiscMusicTracks(disc);
    TVR_CHECK_MSG(discTracks.size() >= 20, "discTracks=" + std::to_string(discTracks.size()));
    for (const auto& t : discTracks) {
        TVR_CHECK(!t.isCustomFile && !t.title.empty() && t.sectorCount > 0);
    }

    // Create a minimal temporary 44.1kHz stereo 16-bit PCM WAV file to test scanCustomMusicDir + startCustomMusicFile
    const std::filesystem::path tmpMusicDir =
        std::filesystem::temp_directory_path() / "turismo_v6_music_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpMusicDir, ec);
    std::filesystem::create_directories(tmpMusicDir, ec);
    const std::filesystem::path wavPath = tmpMusicDir / "test_synth.wav";
    {
        const uint32_t sampleRate = 44100;
        const uint16_t channels = 2;
        const uint16_t bitsPerSample = 16;
        const uint32_t frames = 8820;  // 0.2s
        const uint32_t dataBytes = frames * channels * (bitsPerSample / 8);
        const uint32_t riffSize = 36 + dataBytes;
        std::ofstream wf(wavPath, std::ios::binary);
        TVR_REQUIRE(wf.is_open());
        auto writeU32 = [&](uint32_t v) {
            const char b[4] = {
                static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
                static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)};
            wf.write(b, 4);
        };
        auto writeU16 = [&](uint16_t v) {
            const char b[2] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF)};
            wf.write(b, 2);
        };
        wf.write("RIFF", 4);
        writeU32(riffSize);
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
        for (uint32_t f = 0; f < frames; ++f) {
            const float s = std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(f) /
                                     static_cast<float>(sampleRate));
            const int16_t pcm = static_cast<int16_t>(s * 18000.0f);
            writeU16(static_cast<uint16_t>(pcm));
            writeU16(static_cast<uint16_t>(pcm));
        }
    }

    const std::vector<MusicTrackInfo> customTracks =
        AudioEngine::scanCustomMusicDir(tmpMusicDir.string());
    TVR_CHECK_MSG(customTracks.size() == 1, "customTracks=" + std::to_string(customTracks.size()));
    if (!customTracks.empty()) {
        TVR_CHECK(customTracks[0].isCustomFile);
        engine.updateRivalEngines({});
        engine.setMasterVolume(0.0f, 1.0f);
        TVR_CHECK(engine.startCustomMusicFile(customTracks[0].filePath, true));
        TVR_CHECK(!engine.isMusicPaused());

        std::vector<float> customMix(1024 * 2, 0.0f);
        engine.renderMix(customMix.data(), 1024);
        double customEnergy = 0.0;
        for (float f : customMix) {
            TVR_CHECK(std::isfinite(f));
            customEnergy += static_cast<double>(f) * static_cast<double>(f);
        }
        TVR_CHECK_MSG(customEnergy > 1e-3, "customEnergy=" + std::to_string(customEnergy));

        engine.setMusicPaused(true);
        TVR_CHECK(engine.isMusicPaused());
        std::fill(customMix.begin(), customMix.end(), 0.0f);
        engine.renderMix(customMix.data(), 1024);
        double pausedEnergy = 0.0;
        for (float f : customMix) {
            pausedEnergy += static_cast<double>(f) * static_cast<double>(f);
        }
        TVR_CHECK_MSG(pausedEnergy < 1e-6, "pausedEnergy=" + std::to_string(pausedEnergy));

        engine.setMusicPaused(false);
        TVR_CHECK(!engine.isMusicPaused());
        engine.renderMix(customMix.data(), 1024);
        double resumedEnergy = 0.0;
        for (float f : customMix) {
            resumedEnergy += static_cast<double>(f) * static_cast<double>(f);
        }
        TVR_CHECK(resumedEnergy > 1e-3);
        engine.stopMusic();

        // v7: Verify AudioEngine::hasMusicTrackFinished() on non-looping custom WAV
        TVR_CHECK(engine.startCustomMusicFile(customTracks[0].filePath, false));
        TVR_CHECK(!engine.hasMusicTrackFinished());
        for (int blk = 0; blk < 30 && !engine.hasMusicTrackFinished(); ++blk) {
            engine.renderMix(customMix.data(), 1024);
        }
        TVR_CHECK(engine.hasMusicTrackFinished());
        engine.stopMusic();
        TVR_CHECK(!engine.hasMusicTrackFinished());
    }
    std::filesystem::remove_all(tmpMusicDir, ec);

    engine.shutdown();

    std::cout << "[INFO] Audio: SPU ADPCM 56 samples OK, CD-XA sector " << xaPcm.size()
              << " stereo samples OK, AudioEngine mix energy=" << energy << "\n";
}

void testVirtualShifterAndClutch() {
    VrInputProcessor proc;
    proc.setManualTransmission(true);
    const Vec3 shifterBase{0.0f, 0.56f, -0.14f};
    proc.configureShifter(shifterBase, false);
    proc.setCurrentGear(1);

    const Pose carPose{};
    const Pose camAnchor{Quat::identity(), {0.0f, 1.0f, 0.0f}};
    proc.recenter({Quat::identity(), {0.0f, 0.0f, 0.0f}});

    auto makeHand = [&](const Vec3& carLocalPos, float grip, float trig) -> HandState {
        HandState h{};
        h.active = true;
        h.grip = grip;
        h.trigger = trig;
        h.gripPose = Pose{Quat::identity(), carLocalPos - camAnchor.position};
        h.aimPose = h.gripPose;
        return h;
    };

    // 1. Grab shifter with right hand (no clutch) and move into 2nd gear gate -> grinds, no directTargetGear
    VrRawInput raw{};
    raw.headPose = {Quat::identity(), {0.0f, 0.0f, 0.0f}};
    raw.leftHand = makeHand({-0.33f, 0.84f, -0.20f}, 0.0f, 0.0f);
    raw.rightHand = makeHand(shifterBase + Vec3{-0.05f, 0.14f, 0.06f}, 0.90f, 0.0f);
    CarControlInput outNoClutch = proc.updateDrivingInput(raw, carPose, camAnchor, kPhysicsDt);
    TVR_CHECK(proc.virtualShifter().grabbed);
    TVR_CHECK(!proc.virtualShifter().grabbedByLeft);
    TVR_CHECK(outNoClutch.directTargetGear == -1);
    TVR_CHECK(proc.virtualShifter().grindHapticTimer > 0.0f);

    // 2. Pull opposite hand's trigger (Left Trigger = 0.85) as clutch while moving into 2nd gate -> shifts to 2
    raw.leftHand.trigger = 0.85f;
    CarControlInput outWithTrigClutch = proc.updateDrivingInput(raw, carPose, camAnchor, kPhysicsDt);
    TVR_CHECK(outWithTrigClutch.clutch >= 0.80f);
    TVR_CHECK(outWithTrigClutch.directTargetGear == 2);

    // 3. Sequential mode: pull back (+Z) fires shiftUp
    proc.configureShifter(shifterBase, true);
    raw.rightHand = makeHand(shifterBase + Vec3{0.0f, 0.14f, 0.08f}, 0.90f, 0.0f);
    CarControlInput outSeq = proc.updateDrivingInput(raw, carPose, camAnchor, kPhysicsDt);
    TVR_CHECK(outSeq.shiftUp);
}

}  // namespace

int main(int argc, char** argv) {
    std::string exportDir;
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string(argv[i]) == "--export-cockpit") {
            exportDir = argv[i + 1];
        }
    }

    const std::string discPath = findRetailDiscPath();
    TVR_REQUIRE(!discPath.empty());
    DiscReader disc;
    TVR_REQUIRE(disc.open(discPath));

    testCockpitAndRendererMath(disc, exportDir);
    testVirtualSteeringWheelAndInput();
    testVirtualShifterAndClutch();
    testSpuAdpcmAndAudio(disc);

    if (failureCount() != 0) {
        std::cerr << "test_cockpit_vr_audio FAILED with " << failureCount() << " failures\n";
        return 1;
    }
    std::cout << "test_cockpit_vr_audio PASSED\n";
    return 0;
}
