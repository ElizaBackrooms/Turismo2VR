#include "test_common.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <vector>

#include "turismo/car_loader.h"
#include "turismo/course_loader.h"
#include "turismo/disc_reader.h"

namespace {

using namespace turismo;
using namespace turismo::test;

void checkSubMeshValid(const SubMesh& sm, const char* label, bool requireUvNonZero = true) {
    TVR_CHECK_MSG(!sm.vertices.empty(), label);
    TVR_CHECK_MSG(!sm.indices.empty(), label);
    TVR_CHECK_MSG(sm.indices.size() % 3 == 0, label);
    bool anyNonZeroUv = false;
    for (const Vertex& v : sm.vertices) {
        TVR_CHECK(isFiniteVec3(v.pos));
        TVR_CHECK(isFiniteVec3(v.normal));
        TVR_CHECK(std::isfinite(v.uv.x) && std::isfinite(v.uv.y));
        if (std::abs(v.uv.x) > 1e-4f || std::abs(v.uv.y) > 1e-4f) {
            anyNonZeroUv = true;
        }
    }
    for (uint32_t idx : sm.indices) {
        TVR_CHECK(idx < sm.vertices.size());
    }
    if (requireUvNonZero && !sm.vertices.empty()) {
        TVR_CHECK_MSG(anyNonZeroUv, label);
    }
}

void checkTextureValid(const RgbaTexture& tex, const char* label) {
    TVR_CHECK_MSG(tex.valid(), label);
    if (!tex.valid()) return;
    bool hasVariation = false;
    const uint8_t r0 = tex.rgba[0];
    const uint8_t g0 = tex.rgba[1];
    const uint8_t b0 = tex.rgba[2];
    for (size_t i = 0; i + 3 < tex.rgba.size(); i += 4) {
        if (tex.rgba[i] != r0 || tex.rgba[i + 1] != g0 || tex.rgba[i + 2] != b0) {
            hasVariation = true;
            break;
        }
    }
    TVR_CHECK_MSG(hasVariation, label);
}

void testGtZipDecompression() {
    // Valid "@(#)GT-ZIP" stream: 4 literals "TUR!" + back-reference repeat of "TUR!" (lenByte=1 -> 4, dist=3 -> backDist=4)
    const uint32_t expectedLen = 8;
    std::vector<uint8_t> gtzip;
    const char magic[12] = {'@', '(', '#', ')', 'G', 'T', '-', 'Z', 'I', 'P', '\0', '\0'};
    gtzip.insert(gtzip.end(), magic, magic + 12);
    gtzip.push_back(static_cast<uint8_t>(expectedLen & 0xFF));
    gtzip.push_back(static_cast<uint8_t>((expectedLen >> 8) & 0xFF));
    gtzip.push_back(static_cast<uint8_t>((expectedLen >> 16) & 0xFF));
    gtzip.push_back(static_cast<uint8_t>((expectedLen >> 24) & 0xFF));
    // flags: bits 0..3 = 0 (literals), bit 4 = 1 (match) -> 0x10
    gtzip.push_back(0x10);
    gtzip.push_back('T');
    gtzip.push_back('U');
    gtzip.push_back('R');
    gtzip.push_back('!');
    gtzip.push_back(1);  // matchLen = 1 + 3 = 4
    gtzip.push_back(3);  // backDist = 3 + 1 = 4

    std::vector<uint8_t> out;
    TVR_CHECK(decompressGtZip(gtzip, out));
    TVR_CHECK(out.size() == expectedLen);
    if (out.size() == expectedLen) {
        TVR_CHECK(std::string(reinterpret_cast<const char*>(out.data()), out.size()) == "TUR!TUR!");
    }

    std::vector<uint8_t> badOut;
    std::vector<uint8_t> badInput{'B', 'A', 'D', '!', 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0};
    TVR_CHECK(!decompressGtZip(badInput, badOut));
}

void testDiscIsoExtraction(const DiscReader& disc) {
    TVR_CHECK(disc.isOpen());
    TVR_CHECK_MSG(disc.volumeId() == "GRANTURISMO2", disc.volumeId());
    TVR_CHECK(disc.region() == RegionCode::Usa);
    TVR_CHECK(disc.hasVolume());
    TVR_CHECK(disc.findFile("GT2.VOL").has_value());

    RgbaTexture splash;
    TVR_CHECK(disc.extractBootSplash(splash));
    TVR_CHECK_MSG(splash.valid() && splash.width == 640 && splash.height == 480,
                  std::to_string(splash.width) + "x" + std::to_string(splash.height));

    RgbaTexture backdrop;
    TVR_CHECK(disc.extractTitleBackdrop(backdrop));
    TVR_CHECK_MSG(backdrop.valid() && backdrop.width >= 256 && backdrop.height >= 200,
                  std::to_string(backdrop.width) + "x" + std::to_string(backdrop.height));

    // Check clean transparent title logo
    RgbaTexture titleLogo;
    TVR_CHECK(disc.extractTitleLogo(titleLogo));
    TVR_CHECK_MSG(titleLogo.valid() && titleLogo.width == 376 && titleLogo.height == 226,
                  std::to_string(titleLogo.width) + "x" + std::to_string(titleLogo.height));
    if (titleLogo.valid()) {
        const auto alphaAt = [&](int x, int y) -> uint8_t {
            return titleLogo.rgba[(static_cast<size_t>(y) * static_cast<size_t>(titleLogo.width) +
                                   static_cast<size_t>(x)) * 4 + 3];
        };
        TVR_CHECK(alphaAt(0, 0) == 0);
        TVR_CHECK(alphaAt(titleLogo.width - 1, 0) == 0);
        TVR_CHECK(alphaAt(0, titleLogo.height - 1) == 0);
        TVR_CHECK(alphaAt(titleLogo.width - 1, titleLogo.height - 1) == 0);
        size_t opaquePixels = 0;
        size_t transparentPixels = 0;
        for (size_t i = 3; i < titleLogo.rgba.size(); i += 4) {
            if (titleLogo.rgba[i] >= 200) {
                ++opaquePixels;
            } else if (titleLogo.rgba[i] == 0) {
                ++transparentPixels;
            }
        }
        TVR_CHECK(opaquePixels > 500 && transparentPixels > 500);
    }
}

void testRealCars(const DiscReader& disc) {
    CarLoader loader;
    std::vector<CarSpecInfo> specs;
    TVR_CHECK(loader.enumerateCars(disc, specs));
    TVR_CHECK_MSG(specs.size() > 1000, std::to_string(specs.size()));
    size_t realCarCount = 0;
    bool sawA222n = false;
    for (const auto& sp : specs) {
        if (!sp.isTrophyProp) ++realCarCount;
        if (sp.code == "a222n") {
            sawA222n = true;
            TVR_CHECK_MSG(!sp.name.empty() && sp.name != "a222n", sp.name);
        }
    }
    TVR_CHECK_MSG(realCarCount > 1000, "realCarCount=" + std::to_string(realCarCount));
    TVR_CHECK_MSG(sawA222n, "Missing GT2 car a222n");

    const uint16_t kTestCars[] = {0, 1, 3};
    for (uint16_t carId : kTestCars) {
        CarModel car;
        TVR_CHECK(loader.loadCar(disc, carId, 0, car, false));
        TVR_CHECK(!car.bodyLods.empty());
        TVR_CHECK(!car.wheelLods.empty());
        TVR_CHECK(!car.textures.empty());

        const MeshLod& lod0 = car.bodyLods[0];
        size_t totalVerts = 0;
        size_t totalTris = 0;
        bool anyTexturedUv = false;
        for (const SubMesh& sm : lod0.submeshes) {
            checkSubMeshValid(sm, car.spec.name.c_str(), sm.textureIndex >= 0);
            if (sm.textureIndex >= 0) {
                anyTexturedUv = true;
            }
            totalVerts += sm.vertices.size();
            totalTris += sm.indices.size() / 3;
        }
        TVR_CHECK_MSG(anyTexturedUv, car.spec.name);
        TVR_CHECK_MSG(totalVerts > 50, car.spec.name);
        TVR_CHECK_MSG(totalTris > 50, car.spec.name);

        checkSubMeshValid(car.wheelLods[0], "car_wheel_lod0", false);
        checkTextureValid(car.textures[0], car.spec.name.c_str());

        // Sane metric car bounding box in OpenXR meters
        TVR_CHECK(car.bodyBounds.valid());
        const Vec3 sz = car.bodyBounds.size();
        TVR_CHECK(sz.x > 1.2f && sz.x < 2.4f);   // width
        TVR_CHECK(sz.y > 0.7f && sz.y < 1.9f);   // height
        TVR_CHECK(sz.z > 2.8f && sz.z < 5.6f);   // length
        TVR_CHECK(car.hoodBounds.valid());
        TVR_CHECK(car.cabinBounds.valid());
        TVR_CHECK(isFiniteVec3(car.driverEyeLocal));
        TVR_CHECK(car.driverEyeLocal.y > 0.6f && car.driverEyeLocal.y < 1.6f);
        // Driver eye must be behind hood's front (-Z) edge
        TVR_CHECK(car.driverEyeLocal.z > car.hoodBounds.min.z);

        // Verify CarLoader::exportObj writes valid files
        const std::filesystem::path tmpDir = std::filesystem::temp_directory_path();
        const std::string objPath = (tmpDir / ("turismo_test_car_" + std::to_string(carId) + ".obj")).string();
        const std::string ppmPath = (tmpDir / ("turismo_test_car_" + std::to_string(carId) + ".ppm")).string();
        TVR_CHECK(CarLoader::exportObj(car, objPath, ppmPath));
        TVR_CHECK(std::filesystem::exists(objPath) && std::filesystem::file_size(objPath) > 1000);
        TVR_CHECK(std::filesystem::exists(ppmPath) && std::filesystem::file_size(ppmPath) > 1000);

        std::cout << "[INFO] Car " << carId << " '" << car.spec.name
                  << "': verts=" << totalVerts << " tris=" << totalTris
                  << " bounds=(" << sz.x << ", " << sz.y << ", " << sz.z << ") m\n";
    }
}

void testRealCourses(const DiscReader& disc) {
    CourseLoader loader;
    std::vector<CourseSummary> courses;
    TVR_CHECK(loader.enumerateCourses(disc, courses));
    TVR_CHECK_MSG(courses.size() >= 10, std::to_string(courses.size()));

    const uint16_t kTestCourses[] = {0, 1, 2, 8};
    for (uint16_t courseId : kTestCourses) {
        CourseModel course;
        TVR_CHECK(loader.loadCourse(disc, courseId, course));
        TVR_CHECK(!course.blocks.empty());
        TVR_CHECK(!course.sectors.empty());
        TVR_CHECK(!course.collisionTris.empty());
        TVR_CHECK(!course.walls.empty());
        TVR_CHECK(!course.textures.empty());
        TVR_CHECK(course.lapLengthMeters > 500.0f && course.lapLengthMeters < 20000.0f);
        TVR_CHECK(course.gridCount >= 6);

        size_t totalVerts = 0;
        size_t totalTris = 0;
        size_t upHorizTris = 0;
        size_t downHorizTris = 0;
        for (const CourseBlock& blk : course.blocks) {
            TVR_CHECK(blk.bounds.valid());
            for (const SubMesh& sm : blk.submeshes) {
                checkSubMeshValid(sm, course.summary.name.c_str(), false);
                totalVerts += sm.vertices.size();
                totalTris += sm.indices.size() / 3;
                for (size_t i = 0; i + 2 < sm.indices.size(); i += 3) {
                    const Vec3& a = sm.vertices[sm.indices[i + 0]].pos;
                    const Vec3& b = sm.vertices[sm.indices[i + 1]].pos;
                    const Vec3& c = sm.vertices[sm.indices[i + 2]].pos;
                    const Vec3 n = (b - a).cross(c - a).normalized();
                    if (n.y > 0.5f) ++upHorizTris;
                    else if (n.y < -0.5f) ++downHorizTris;
                }
            }
        }
        TVR_CHECK_MSG(upHorizTris > downHorizTris && upHorizTris > 100,
                      "course=" + std::to_string(courseId) + " up=" + std::to_string(upHorizTris) +
                          " down=" + std::to_string(downHorizTris));
        if (courseId == 0 || courseId == 2) {
            const char* qaEnv = std::getenv("TURISMO_EXPORT_QA_DIR");
            if (qaEnv && qaEnv[0] != '\0') {
                std::filesystem::create_directories(qaEnv);
                const std::string base = std::string(qaEnv) + "/course_" + std::to_string(courseId);
                TVR_CHECK(CourseLoader::exportObj(course, base + ".obj", base + ".ppm"));
            }
        }
        TVR_CHECK(totalVerts > 500);
        TVR_CHECK(totalTris > 500);
        bool anyCourseTexValid = false;
        for (const auto& ct : course.textures) {
            if (!ct.valid()) continue;
            const uint8_t r0 = ct.rgba[0], g0 = ct.rgba[1], b0 = ct.rgba[2];
            for (size_t i = 0; i + 3 < ct.rgba.size(); i += 4) {
                if (ct.rgba[i] != r0 || ct.rgba[i + 1] != g0 || ct.rgba[i + 2] != b0) {
                    anyCourseTexValid = true;
                    break;
                }
            }
            if (anyCourseTexValid) break;
        }
        TVR_CHECK_MSG(anyCourseTexValid, course.summary.name.c_str());

        // Verify closed track spline: walking nextIndex from sector 0 returns to sector 0 within reasonable step
        const CourseSector& firstSec = course.sectors.front();
        TVR_CHECK(firstSec.prevIndex < course.sectors.size());
        TVR_CHECK(firstSec.nextIndex < course.sectors.size());
        uint16_t walkIdx = firstSec.nextIndex;
        size_t loopSteps = 1;
        bool closedLoop = false;
        while (loopSteps <= course.sectors.size()) {
            if (walkIdx == firstSec.index) {
                closedLoop = true;
                break;
            }
            if (walkIdx >= course.sectors.size()) {
                break;
            }
            walkIdx = course.sectors[walkIdx].nextIndex;
            ++loopSteps;
        }
        TVR_CHECK_MSG(closedLoop && loopSteps >= 10,
                      "course=" + std::to_string(courseId) + " loopSteps=" + std::to_string(loopSteps));
        const CourseSector& prevSec = course.sectors[firstSec.prevIndex];
        const float closureDist = (prevSec.origin - firstSec.origin).length();
        TVR_CHECK_MSG(closureDist < 200.0f, std::to_string(closureDist));

        if (!course.racingLines.empty() && course.racingLines[0].size() >= 4) {
            const auto& line = course.racingLines[0];
            for (const auto& wp : line) {
                TVR_CHECK(isFiniteVec3(wp.pos));
                TVR_CHECK(isFiniteVec3(wp.tangent));
                TVR_CHECK(wp.targetSpeedMps > 5.0f && wp.targetSpeedMps < 150.0f);
            }
            const float wpClosure = (line.back().pos - line.front().pos).length();
            TVR_CHECK_MSG(wpClosure < 150.0f, std::to_string(wpClosure));
        }

        // Verify starting grid poses are finite
        for (uint8_t i = 0; i < course.gridCount; ++i) {
            TVR_CHECK(isFinitePose(course.gridPoses[i]));
        }

        // Optional skybox dome submesh validation if present
        if (!course.skybox.domeSubmeshes.empty()) {
            TVR_CHECK_MSG(course.skybox.domeSubmeshes[0].textureIndex < 0,
                          "course=" + std::to_string(courseId) + " firstTex=" +
                              std::to_string(course.skybox.domeSubmeshes[0].textureIndex));
            bool seenTextured = false;
            bool untexturedColorVaries = false;
            ColorRgba8 firstColor = course.skybox.domeSubmeshes[0].vertices.empty()
                                        ? ColorRgba8{}
                                        : course.skybox.domeSubmeshes[0].vertices[0].color;
            for (const SubMesh& sm : course.skybox.domeSubmeshes) {
                checkSubMeshValid(sm, "course_skybox_submesh", false);
                if (sm.textureIndex < 0) {
                    TVR_CHECK_MSG(!seenTextured, "untextured sky submesh appeared after textured submesh");
                    for (const Vertex& v : sm.vertices) {
                        if (v.color.r != firstColor.r || v.color.g != firstColor.g ||
                            v.color.b != firstColor.b) {
                            untexturedColorVaries = true;
                        }
                    }
                } else {
                    seenTextured = true;
                    TVR_CHECK(static_cast<size_t>(sm.textureIndex) < course.skybox.textures.size());
                    for (const Vertex& v : sm.vertices) {
                        TVR_CHECK_MSG(v.uv.x >= -0.02f && v.uv.x <= 1.02f &&
                                          v.uv.y >= -0.02f && v.uv.y <= 1.02f,
                                      "sky UV out of [0,1]: (" + std::to_string(v.uv.x) + "," +
                                          std::to_string(v.uv.y) + ")");
                    }
                }
            }
            TVR_CHECK_MSG(untexturedColorVaries, "sky dome Gouraud colors must vary");
        }

        // Verify inward-pointing wall normals (>=90% toward sector center)
        size_t inwardWalls = 0;
        for (const auto& w : course.walls) {
            if (w.sectorIndex < course.sectors.size()) {
                const Vec2 mid{0.5f * (w.a.x + w.b.x), 0.5f * (w.a.y + w.b.y)};
                const Vec2 sec{course.sectors[w.sectorIndex].center.x, course.sectors[w.sectorIndex].center.z};
                if ((sec - mid).dot(w.normal) >= 0.0f) ++inwardWalls;
            }
        }
        TVR_CHECK_MSG(course.walls.empty() || (inwardWalls * 100 >= course.walls.size() * 90),
                      "course=" + std::to_string(courseId) + " inward=" + std::to_string(inwardWalls) +
                          "/" + std::to_string(course.walls.size()));

        std::cout << "[INFO] Course " << courseId << " '" << course.summary.name
                  << "': length=" << course.lapLengthMeters << "m, sectors=" << course.sectors.size()
                  << ", renderTris=" << totalTris << ", colTris=" << course.collisionTris.size()
                  << ", walls=" << course.walls.size() << "\n";
    }
}

}  // namespace

int main() {
    testGtZipDecompression();

    const std::string discPath = findRetailDiscPath();
    TVR_REQUIRE(!discPath.empty());

    DiscReader disc;
    TVR_REQUIRE(disc.open(discPath));

    testDiscIsoExtraction(disc);
    testRealCars(disc);
    testRealCourses(disc);

    if (failureCount() != 0) {
        std::cerr << "test_disc_assets FAILED with " << failureCount() << " failures\n";
        return 1;
    }
    std::cout << "test_disc_assets PASSED\n";
    return 0;
}
