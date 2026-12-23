#include "turismo/renderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "glb_loader.h"
#include "render_internal.h"

#if !defined(TURISMO_HOST_BUILD) && defined(__ANDROID__)
#include <GLES3/gl32.h>
#include <android/log.h>
#define TURISMO_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TurismoRender", __VA_ARGS__)
#define TURISMO_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TurismoRender", __VA_ARGS__)
#else
#define TURISMO_LOGE(...) ((void)0)
#define TURISMO_LOGI(...) ((void)0)
#endif

namespace turismo {

#if defined(TURISMO_HOST_BUILD) || !defined(__ANDROID__)

struct VrRenderer::Impl {
    bool initialized = false;
    int mirrorWidth = 512;
    int mirrorHeight = 192;
    size_t uploadedCourseBlocks = 0;
    size_t uploadedCarSubmeshes = 0;
    RgbaTexture customDecalTex;
    int builtinDecalIndex = 0;
    int builtinDecalNumber = 77;
};

VrRenderer::VrRenderer() : impl_(std::make_unique<Impl>()) {}
VrRenderer::~VrRenderer() = default;
VrRenderer::VrRenderer(VrRenderer&&) noexcept = default;
VrRenderer& VrRenderer::operator=(VrRenderer&&) noexcept = default;

bool VrRenderer::initialize(int mirrorWidth, int mirrorHeight) {
    impl_->mirrorWidth = std::max(64, mirrorWidth);
    impl_->mirrorHeight = std::max(64, mirrorHeight);
    impl_->initialized = true;
    return true;
}

void VrRenderer::shutdown() {
    impl_->initialized = false;
    impl_->uploadedCourseBlocks = 0;
    impl_->uploadedCarSubmeshes = 0;
    impl_->customDecalTex = RgbaTexture{};
    impl_->builtinDecalIndex = 0;
    impl_->builtinDecalNumber = 77;
}

bool VrRenderer::setCustomDecalFile(const std::string& path) {
    RgbaTexture tex;
    if (!render_internal::loadImageFileRgba(path, tex)) {
        return false;
    }
    impl_->customDecalTex = std::move(tex);
    return true;
}

void VrRenderer::setBuiltinDecal(int index, int customNumber) {
    impl_->builtinDecalIndex = std::clamp(index, 0, 10);
    impl_->builtinDecalNumber = std::clamp(customNumber, 0, 99);
}

bool VrRenderer::uploadCourse(const CourseModel& course) {
    if (!impl_->initialized) {
        return false;
    }
    impl_->uploadedCourseBlocks = course.blocks.size();
    return true;
}

bool VrRenderer::uploadCar(const CarModel& car) {
    if (!impl_->initialized) {
        return false;
    }
    size_t count = 0;
    for (const auto& lod : car.bodyLods) {
        count += lod.submeshes.size();
    }
    count += car.wheelLods.size();
    impl_->uploadedCarSubmeshes = count;
    return true;
}

void VrRenderer::renderEye(const VrEyeView& eye, const RenderFrameInput& frame) {
    if (!impl_->initialized || eye.viewportWidth <= 0 || eye.viewportHeight <= 0) {
        return;
    }
    (void)frame;
}

#else  // Android OpenGL ES 3.2 implementation

namespace {

struct GpuMesh {
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ebo = 0;
    GLsizei indexCount = 0;
    int textureIndex = -1;
    bool semiTransparent = false;
    bool envMapped = false;

    void destroy() {
        if (ebo) glDeleteBuffers(1, &ebo);
        if (vbo) glDeleteBuffers(1, &vbo);
        if (vao) glDeleteVertexArrays(1, &vao);
        vao = vbo = ebo = 0;
        indexCount = 0;
    }
};

struct GpuCourse {
    const CourseModel* sourcePtr = nullptr;
    uint16_t courseId = 0xFFFFu;
    size_t blockCount = 0;
    size_t sectorCount = 0;
    size_t textureCount = 0;
    size_t objectCount = 0;
    float lapLengthMeters = 0.0f;
    float minY = 0.0f;
    struct Block {
        Aabb bounds;
        Vec3 center{};
        float halfDiag = 0.0f;
        bool hasOpaque = false;
        bool hasSemi = false;
        std::vector<GpuMesh> meshes;
    };
    struct CourseObject {
        GpuMesh mesh;
        Aabb bounds;
        Vec3 center{};
        float halfDiag = 0.0f;
    };
    std::vector<Block> blocks;
    std::vector<CourseObject> objects;
    std::vector<GpuMesh> skyDomeMeshes;
    std::vector<GLuint> textures;
    std::vector<GLuint> skyTextures;
    GLuint envTexture = 0;

    void destroy() {
        for (auto& b : blocks) {
            for (auto& m : b.meshes) m.destroy();
        }
        blocks.clear();
        for (auto& o : objects) o.mesh.destroy();
        objects.clear();
        for (auto& m : skyDomeMeshes) m.destroy();
        skyDomeMeshes.clear();
        if (!textures.empty()) {
            glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
            textures.clear();
        }
        if (!skyTextures.empty()) {
            glDeleteTextures(static_cast<GLsizei>(skyTextures.size()), skyTextures.data());
            skyTextures.clear();
        }
        if (envTexture) {
            glDeleteTextures(1, &envTexture);
            envTexture = 0;
        }
        sourcePtr = nullptr;
        courseId = 0xFFFFu;
        blockCount = 0;
        sectorCount = 0;
        textureCount = 0;
        objectCount = 0;
        lapLengthMeters = 0.0f;
    }
};

struct GpuCar {
    const CarModel* sourcePtr = nullptr;
    uint16_t carId = 0xFFFFu;
    uint8_t colorIndex = 0xFFu;
    size_t signatureVerts = 0;
    uint64_t lastUsedTick = 0;
    std::vector<std::vector<GpuMesh>> bodyLods;
    std::vector<GpuMesh> wheelLods;
    GpuMesh shadowMesh;
    std::vector<GLuint> textures;

    void destroy() {
        for (auto& lod : bodyLods) {
            for (auto& m : lod) m.destroy();
        }
        bodyLods.clear();
        for (auto& w : wheelLods) w.destroy();
        wheelLods.clear();
        shadowMesh.destroy();
        if (!textures.empty()) {
            glDeleteTextures(static_cast<GLsizei>(textures.size()), textures.data());
            textures.clear();
        }
        sourcePtr = nullptr;
        carId = 0xFFFFu;
        colorIndex = 0xFFu;
        signatureVerts = 0;
        lastUsedTick = 0;
    }
};

uint64_t hashMixBytes(uint64_t h, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

uint64_t hashString(uint64_t h, const std::string& s) {
    const uint64_t len = s.size();
    h = hashMixBytes(h, &len, sizeof(len));
    if (!s.empty()) {
        h = hashMixBytes(h, s.data(), s.size());
    }
    return h;
}

uint64_t computeMenuStateHash(const VrMenuPanelState& menu) {
    uint64_t h = 14695981039346656037ull;
    const uint8_t kindByte = static_cast<uint8_t>(menu.kind);
    h = hashMixBytes(h, &kindByte, sizeof(kindByte));
    h = hashString(h, menu.title);
    h = hashString(h, menu.subtitle);
    h = hashString(h, menu.statusBanner);
    const int progStep = static_cast<int>(std::lround(std::clamp(menu.loadingProgress, 0.0f, 1.0f) * 200.0f));
    h = hashMixBytes(h, &progStep, sizeof(progStep));
    h = hashString(h, menu.loadingDetail);
    const uint64_t infoCount = menu.infoLines.size();
    h = hashMixBytes(h, &infoCount, sizeof(infoCount));
    for (const auto& line : menu.infoLines) {
        h = hashString(h, line);
    }
    const bool hasSplash = (menu.splashArtwork != nullptr && menu.splashArtwork->valid());
    const int splashW = hasSplash ? menu.splashArtwork->width : 0;
    const int splashH = hasSplash ? menu.splashArtwork->height : 0;
    h = hashMixBytes(h, &hasSplash, sizeof(hasSplash));
    h = hashMixBytes(h, &splashW, sizeof(splashW));
    h = hashMixBytes(h, &splashH, sizeof(splashH));
    const bool hasBackdrop = (menu.backdropArtwork != nullptr && menu.backdropArtwork->valid());
    const int backdropW = hasBackdrop ? menu.backdropArtwork->width : 0;
    const int backdropH = hasBackdrop ? menu.backdropArtwork->height : 0;
    h = hashMixBytes(h, &hasBackdrop, sizeof(hasBackdrop));
    h = hashMixBytes(h, &backdropW, sizeof(backdropW));
    h = hashMixBytes(h, &backdropH, sizeof(backdropH));
    const bool hasTitleLogo = (menu.titleLogoArtwork != nullptr && menu.titleLogoArtwork->valid());
    const int titleLogoW = hasTitleLogo ? menu.titleLogoArtwork->width : 0;
    const int titleLogoH = hasTitleLogo ? menu.titleLogoArtwork->height : 0;
    h = hashMixBytes(h, &hasTitleLogo, sizeof(hasTitleLogo));
    h = hashMixBytes(h, &titleLogoW, sizeof(titleLogoW));
    h = hashMixBytes(h, &titleLogoH, sizeof(titleLogoH));
    const uint8_t winFlags =
        (menu.showWindowChrome ? 1u : 0u) |
        (menu.titleBarHovered ? 2u : 0u) |
        (menu.titleBarDragging ? 4u : 0u) |
        (menu.resizeHandleHovered ? 8u : 0u) |
        (menu.resizeDragging ? 16u : 0u) |
        (menu.showMiniMusicPlayer ? 32u : 0u) |
        (menu.miniMusicPaused ? 64u : 0u);
    const int rawPct = static_cast<int>(std::lround(std::clamp(menu.windowScale, kWindowScaleMin, kWindowScaleMax) * 100.0f));
    const int scalePct = (menu.resizeHandleHovered || menu.resizeDragging) ? (((rawPct + 2) / 5) * 5) : 0;
    h = hashMixBytes(h, &winFlags, sizeof(winFlags));
    h = hashMixBytes(h, &scalePct, sizeof(scalePct));
    h = hashMixBytes(h, &menu.miniMusicHoveredBtn, sizeof(menu.miniMusicHoveredBtn));
    h = hashString(h, menu.miniMusicTrackTitle);
    h = hashMixBytes(h, &menu.focusedIndex, sizeof(menu.focusedIndex));
    const uint64_t btnCount = menu.buttons.size();
    h = hashMixBytes(h, &btnCount, sizeof(btnCount));
    for (const auto& b : menu.buttons) {
        h = hashString(h, b.label);
        h = hashString(h, b.sublabel);
        const uint8_t flags = (b.selected ? 1u : 0u) | (b.hovered ? 2u : 0u) | (b.enabled ? 4u : 0u);
        h = hashMixBytes(h, &flags, sizeof(flags));
    }
    return h;
}

struct FrustumPlane {
    float nx = 0.0f;
    float ny = 0.0f;
    float nz = 0.0f;
    float d = 0.0f;
};

using Frustum6 = std::array<FrustumPlane, 6>;

Frustum6 extractFrustumPlanes(const Mat4& vp) {
    // Column-major Mat4: element (row, col) is vp.m[col * 4 + row].
    auto row = [&](int r, int c) { return vp.m[c * 4 + r]; };
    auto normPlane = [](float a, float b, float c, float d) -> FrustumPlane {
        const float len = std::sqrt(a * a + b * b + c * c);
        if (len <= 1e-6f) {
            return {0.0f, 0.0f, 0.0f, 1.0f};
        }
        const float inv = 1.0f / len;
        return {a * inv, b * inv, c * inv, d * inv};
    };

    return {
        normPlane(row(3, 0) + row(0, 0), row(3, 1) + row(0, 1), row(3, 2) + row(0, 2), row(3, 3) + row(0, 3)),  // Left
        normPlane(row(3, 0) - row(0, 0), row(3, 1) - row(0, 1), row(3, 2) - row(0, 2), row(3, 3) - row(0, 3)),  // Right
        normPlane(row(3, 0) + row(1, 0), row(3, 1) + row(1, 1), row(3, 2) + row(1, 2), row(3, 3) + row(1, 3)),  // Bottom
        normPlane(row(3, 0) - row(1, 0), row(3, 1) - row(1, 1), row(3, 2) - row(1, 2), row(3, 3) - row(1, 3)),  // Top
        normPlane(row(3, 0) + row(2, 0), row(3, 1) + row(2, 1), row(3, 2) + row(2, 2), row(3, 3) + row(2, 3)),  // Near
        normPlane(row(3, 0) - row(2, 0), row(3, 1) - row(2, 1), row(3, 2) - row(2, 2), row(3, 3) - row(2, 3)),  // Far
    };
}

bool aabbInFrustum(const Frustum6& frustum, const Aabb& box) {
    if (!box.valid()) {
        return true;
    }
    for (const auto& p : frustum) {
        const float px = (p.nx >= 0.0f) ? box.max.x : box.min.x;
        const float py = (p.ny >= 0.0f) ? box.max.y : box.min.y;
        const float pz = (p.nz >= 0.0f) ? box.max.z : box.min.z;
        if (p.nx * px + p.ny * py + p.nz * pz + p.d < 0.0f) {
            return false;
        }
    }
    return true;
}

bool sphereInFrustum(const Frustum6& frustum, const Vec3& center, float radius) {
    for (const auto& p : frustum) {
        if (p.nx * center.x + p.ny * center.y + p.nz * center.z + p.d < -radius) {
            return false;
        }
    }
    return true;
}

GLuint compileShader(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char logBuf[1024];
        glGetShaderInfoLog(sh, sizeof(logBuf), nullptr, logBuf);
        TURISMO_LOGE("Shader compile error: %s", logBuf);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

GLuint linkProgram(const char* vsSrc, const char* fsSrc) {
    GLuint vs = compileShader(GL_VERTEX_SHADER, vsSrc);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, fsSrc);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char logBuf[1024];
        glGetProgramInfoLog(prog, sizeof(logBuf), nullptr, logBuf);
        TURISMO_LOGE("Program link error: %s", logBuf);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

GpuMesh uploadSubMeshGpu(const SubMesh& sm) {
    GpuMesh gm{};
    gm.textureIndex = sm.textureIndex;
    gm.semiTransparent = sm.semiTransparent;
    gm.envMapped = sm.envMapped;
    if (sm.vertices.empty() || sm.indices.empty()) {
        return gm;
    }

    glGenVertexArrays(1, &gm.vao);
    glGenBuffers(1, &gm.vbo);
    glGenBuffers(1, &gm.ebo);

    glBindVertexArray(gm.vao);
    glBindBuffer(GL_ARRAY_BUFFER, gm.vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(sm.vertices.size() * sizeof(Vertex)),
                 sm.vertices.data(),
                 GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gm.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(sm.indices.size() * sizeof(uint32_t)),
                 sm.indices.data(),
                 GL_STATIC_DRAW);

    const GLsizei stride = static_cast<GLsizei>(sizeof(Vertex));
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Vertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Vertex, normal)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Vertex, uv)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<const void*>(offsetof(Vertex, color)));
    glEnableVertexAttribArray(4);
    glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(Vertex, envWeight)));

    glBindVertexArray(0);
    gm.indexCount = static_cast<GLsizei>(sm.indices.size());
    return gm;
}

GLuint uploadTextureGpu(const RgbaTexture& tex,
                        bool repeatWrap,
                        bool generateMips,
                        float maxAnisoSupported = 1.0f) {
    if (!tex.valid()) {
        return 0;
    }
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, repeatWrap ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, repeatWrap ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    generateMips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, tex.width, tex.height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, tex.rgba.data());
    if (generateMips) {
        glGenerateMipmap(GL_TEXTURE_2D);
        if (maxAnisoSupported >= 2.0f) {
            constexpr GLenum kAnisoParam = 0x84FEu;  // GL_TEXTURE_MAX_ANISOTROPY_EXT
            glTexParameterf(GL_TEXTURE_2D, kAnisoParam, std::min(maxAnisoSupported, 8.0f));
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    return id;
}

GLuint allocateDynamicTextureGpu(int width, int height) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, 0);
    return id;
}

void updateTextureGpu(GLuint id, const RgbaTexture& tex) {
    if (!id || !tex.valid()) {
        return;
    }
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, tex.width, tex.height,
                    GL_RGBA, GL_UNSIGNED_BYTE, tex.rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
}

SubMesh buildSkyDomeSphere(float radiusM = 1.0f, int slices = 24, int stacks = 12) {
    SubMesh sm{};
    for (int i = 0; i <= stacks; ++i) {
        const float v = static_cast<float>(i) / static_cast<float>(stacks);
        const float phi = (v - 0.5f) * kPi;
        const float y = radiusM * std::sin(phi);
        const float r = radiusM * std::cos(phi);
        for (int j = 0; j <= slices; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(slices);
            const float theta = u * 2.0f * kPi;
            const Vec3 p{r * std::cos(theta), y, r * std::sin(theta)};
            sm.vertices.push_back(Vertex{p, (-p).normalized(), {u, v}, {255, 255, 255, 255}, 0.0f});
        }
    }
    const int stride = slices + 1;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            const uint32_t i00 = static_cast<uint32_t>(i * stride + j);
            const uint32_t i10 = i00 + 1;
            const uint32_t i01 = static_cast<uint32_t>((i + 1) * stride + j);
            const uint32_t i11 = i01 + 1;
            // Inward-facing winding (viewed from inside sphere)
            sm.indices.push_back(i00);
            sm.indices.push_back(i11);
            sm.indices.push_back(i10);
            sm.indices.push_back(i00);
            sm.indices.push_back(i01);
            sm.indices.push_back(i11);
        }
    }
    return sm;
}

SubMesh buildFlareUnitQuad() {
    SubMesh sm{};
    sm.vertices = {
        {{-0.5f, -0.5f, 0.0f}, {0, 0, 1}, {0.0f, 0.0f}, {255, 255, 255, 255}, 0.0f},
        {{ 0.5f, -0.5f, 0.0f}, {0, 0, 1}, {1.0f, 0.0f}, {255, 255, 255, 255}, 0.0f},
        {{ 0.5f,  0.5f, 0.0f}, {0, 0, 1}, {1.0f, 1.0f}, {255, 255, 255, 255}, 0.0f},
        {{-0.5f,  0.5f, 0.0f}, {0, 0, 1}, {0.0f, 1.0f}, {255, 255, 255, 255}, 0.0f},
    };
    sm.indices = {0, 1, 2, 0, 2, 3};
    return sm;
}

SubMesh buildLaserBeamCylinder() {
    SubMesh sm{};
    // Unit cylinder along -Z from z=0 to z=-1, radius=0.0025m
    const int segs = 6;
    const float r = 0.0025f;
    for (int i = 0; i <= segs; ++i) {
        const float a = (static_cast<float>(i) / segs) * 2.0f * kPi;
        const float x = r * std::cos(a);
        const float y = r * std::sin(a);
        const Vec3 n{std::cos(a), std::sin(a), 0.0f};
        sm.vertices.push_back(Vertex{{x, y, 0.0f}, n, {0.0f, 0.0f}, {120, 235, 255, 220}, 0.0f});
        sm.vertices.push_back(Vertex{{x, y, -1.0f}, n, {1.0f, 1.0f}, {180, 250, 255, 160}, 0.0f});
    }
    for (int i = 0; i < segs; ++i) {
        const uint32_t b0 = static_cast<uint32_t>(i * 2);
        const uint32_t t0 = b0 + 1;
        const uint32_t b1 = b0 + 2;
        const uint32_t t1 = b0 + 3;
        sm.indices.push_back(b0);
        sm.indices.push_back(b1);
        sm.indices.push_back(t1);
        sm.indices.push_back(b0);
        sm.indices.push_back(t1);
        sm.indices.push_back(t0);
    }
    return sm;
}

const char* kWorldVs = R"(#version 320 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aColor;
layout(location = 4) in float aEnv;

uniform mat4 uMvp;
uniform mat4 uModel;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUv;
out vec4 vColor;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vNormal = mat3(uModel) * aNormal;
    vUv = aUv;
    vColor = aColor;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kWorldFs = R"(#version 320 es
precision highp float;

in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUv;
in vec4 vColor;

uniform sampler2D uTex;
uniform int uHasTex;
uniform int uSemiTransparent;
uniform vec3 uSunDir;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform vec3 uCamPos;

out vec4 fragColor;

void main() {
    vec4 texCol = (uHasTex == 1) ? texture(uTex, vUv) : vec4(1.0);
    if (uHasTex == 1 && uSemiTransparent == 0 && texCol.a < 0.15) {
        discard;
    }
    vec3 N = gl_FrontFacing ? normalize(vNormal) : -normalize(vNormal);
    float ndl = max(dot(N, uSunDir), 0.0);
    vec3 hemi = mix(uGroundColor * 0.85, uSkyColor * 0.95, 0.5 + 0.5 * N.y);
    vec3 lighting = hemi * 0.62 + vec3(1.0, 0.97, 0.92) * (0.60 * ndl);
    vec3 baseCol = texCol.rgb * clamp(vColor.rgb * 1.15, 0.0, 1.0) * lighting;

    float dist = length(uCamPos - vWorldPos);
    float fog = clamp((dist - 480.0) / 1450.0, 0.0, 0.88);
    vec3 horizon = mix(uSkyColor, vec3(0.84, 0.90, 0.97), 0.65);
    vec3 finalRgb = mix(baseCol, horizon, fog);
    fragColor = vec4(finalRgb, texCol.a * vColor.a);
}
)";

const char* kCarVs = R"(#version 320 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aColor;
layout(location = 4) in float aEnv;

uniform mat4 uMvp;
uniform mat4 uModel;

out vec3 vWorldPos;
out vec3 vLocalPos;
out vec3 vLocalNormal;
out vec3 vNormal;
out vec2 vUv;
out vec4 vColor;
out float vEnvWeight;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vLocalPos = aPos;
    vLocalNormal = aNormal;
    vNormal = mat3(uModel) * aNormal;
    vUv = aUv;
    vColor = aColor;
    vEnvWeight = aEnv;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kCarFs = R"(#version 320 es
precision highp float;

in vec3 vWorldPos;
in vec3 vLocalPos;
in vec3 vLocalNormal;
in vec3 vNormal;
in vec2 vUv;
in vec4 vColor;
in float vEnvWeight;

uniform sampler2D uTex;
uniform sampler2D uEnvTex;
uniform sampler2D uDecalTex;
uniform int uHasTex;
uniform float uReflectionIntensity;
uniform int uIsPlayerCockpit;
uniform float uCabinCutZ;
uniform float uHoodTopY;
uniform vec3 uCamPos;
uniform vec3 uSunDir;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform int uUseCustomPaint;
uniform vec3 uCustomPaintRgb;
uniform int uPaintFinish;
uniform int uHasDecal;
uniform int uDecalPlacement;
uniform float uDecalScale;
uniform vec3 uBodyMin;
uniform vec3 uBodyMax;
uniform int uIsCockpitInterior;
uniform int uUseInteriorCustom;
uniform int uIntDashMat;
uniform vec3 uIntDashRgb;
uniform vec3 uIntAccentRgb;
uniform vec3 uIntSeatRgb;
uniform vec3 uIntCageRgb;
uniform int uWheelZoneMode;
uniform vec3 uRimRgb;
uniform vec3 uCaliperRgb;
uniform vec3 uTireAccentRgb;
uniform float uRimMetallic;
uniform int uGloveStyle;
uniform float uShiftLightFrac;

out vec4 fragColor;

float hash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

void main() {
    if (uIsPlayerCockpit == 1 && vLocalPos.z > uCabinCutZ && vLocalPos.y > (uHoodTopY - 0.05)) {
        discard;
    }

    vec4 texCol = (uHasTex == 1) ? texture(uTex, vUv) : vec4(1.0);
    if (uHasTex == 1 && texCol.a < 0.10) {
        discard;
    }

    vec3 N = normalize(vNormal);
    vec3 LN = normalize(vLocalNormal);
    vec3 V = normalize(uCamPos - vWorldPos);
    vec3 R = reflect(-V, N);

    vec3 rawAlbedo = texCol.rgb * clamp(vColor.rgb * 1.15, 0.0, 1.0);
    float ndv = max(dot(N, V), 0.0);
    float paintMask = step(0.5, vEnvWeight);
    float lum = dot(rawAlbedo, vec3(0.299, 0.587, 0.114));

    vec3 albedo = rawAlbedo;
    float specPow = 36.0;
    float specBoost = 1.0;
    float reflBoost = 1.0;
    float metallicTint = 0.0;
    vec3 emissiveAdd = vec3(0.0);

    if (uWheelZoneMode == 1) {
        // tire_sport: uv.x = 0.1 rubber, 0.3 sidewall stripe
        float shade = mix(0.75, 1.12, clamp(lum * 1.25, 0.0, 1.0));
        if (vUv.x < 0.22) {
            float tread = hash31(floor(vLocalPos * 240.0));
            albedo = vec3(0.10, 0.105, 0.115) * shade * mix(0.92, 1.06, tread);
            specPow = 12.0;
            specBoost = 0.18;
            reflBoost = 0.10;
        } else {
            albedo = uTireAccentRgb * shade;
            specPow = 16.0;
            specBoost = 0.28;
            reflBoost = 0.15;
        }
    } else if (uWheelZoneMode == 2) {
        // rim_*: uv.x = 0.5 spoke finish, 0.7 chrome lip, 0.9 dark barrel
        float shade = mix(0.76, 1.14, clamp(lum * 1.25, 0.0, 1.0));
        if (vUv.x < 0.60) {
            albedo = uRimRgb * shade;
            specPow = mix(42.0, 96.0, uRimMetallic);
            specBoost = mix(0.85, 1.85, uRimMetallic);
            reflBoost = mix(0.55, 1.65, uRimMetallic);
            metallicTint = uRimMetallic;
        } else if (vUv.x < 0.80) {
            albedo = vec3(0.92, 0.94, 0.97) * shade;
            specPow = 96.0;
            specBoost = 1.85;
            reflBoost = 1.65;
            metallicTint = 0.95;
        } else {
            albedo = vec3(0.14, 0.15, 0.18) * shade;
            specPow = 24.0;
            specBoost = 0.45;
            reflBoost = 0.25;
            metallicTint = 0.20;
        }
    } else if (uWheelZoneMode == 3) {
        // brake_assembly: uv.x = 0.3 caliper body, 0.7 steel rotor
        float shade = mix(0.76, 1.14, clamp(lum * 1.25, 0.0, 1.0));
        if (vUv.x < 0.50) {
            albedo = uCaliperRgb * shade;
            specPow = 54.0;
            specBoost = 1.25;
            reflBoost = 0.75;
            metallicTint = 0.35;
        } else {
            float ring = 0.92 + 0.08 * sin(length(vLocalPos.yz) * 180.0);
            albedo = vec3(0.58, 0.60, 0.64) * shade * ring;
            specPow = 68.0;
            specBoost = 1.40;
            reflBoost = 1.05;
            metallicTint = 0.80;
        }
    } else if (uIsCockpitInterior == 2) {
        // Driver gloves: uv.x = 0.1 main leather, 0.3 fingers, 0.5 suede palm, 0.7 accent stripe, 0.9 cuff/armor
        float zone = vUv.x;
        float shade = mix(0.72, 1.12, clamp(lum * 1.25, 0.0, 1.0));
        vec3 cMain = vec3(0.78, 0.12, 0.12);
        vec3 cFingers = vec3(0.14, 0.15, 0.17);
        vec3 cPalm = vec3(0.18, 0.18, 0.20);
        vec3 cAccent = vec3(0.14, 0.42, 0.88);
        vec3 cCuff = vec3(0.12, 0.13, 0.15);
        if (uGloveStyle == 1) {
            cMain = vec3(0.12, 0.13, 0.15); cFingers = vec3(0.18, 0.19, 0.22);
            cPalm = vec3(0.22, 0.22, 0.24); cAccent = vec3(0.78, 0.82, 0.88); cCuff = vec3(0.10, 0.11, 0.13);
        } else if (uGloveStyle == 2) {
            cMain = vec3(0.68, 0.42, 0.20); cFingers = vec3(0.54, 0.32, 0.15);
            cPalm = vec3(0.74, 0.56, 0.34); cAccent = vec3(0.14, 0.36, 0.18); cCuff = vec3(0.46, 0.26, 0.12);
        } else if (uGloveStyle == 3) {
            cMain = vec3(0.10, 0.14, 0.28); cFingers = vec3(0.14, 0.18, 0.32);
            cPalm = vec3(0.16, 0.18, 0.22); cAccent = vec3(0.15, 0.82, 0.96); cCuff = vec3(0.10, 0.12, 0.18);
        } else if (uGloveStyle == 4) {
            cMain = vec3(0.12, 0.30, 0.72); cFingers = vec3(0.10, 0.20, 0.48);
            cPalm = vec3(0.26, 0.28, 0.32); cAccent = vec3(0.95, 0.78, 0.12); cCuff = vec3(0.84, 0.88, 0.94);
        } else if (uGloveStyle == 5) {
            cMain = vec3(0.09, 0.09, 0.10); cFingers = vec3(0.12, 0.12, 0.14);
            cPalm = vec3(0.14, 0.14, 0.16); cAccent = vec3(0.34, 0.36, 0.40); cCuff = vec3(0.08, 0.08, 0.09);
        }
        if (zone < 0.2) {
            albedo = cMain * shade;
            specPow = 28.0; specBoost = 0.55; reflBoost = 0.32;
        } else if (zone < 0.4) {
            albedo = cFingers * shade;
            specPow = 24.0; specBoost = 0.45; reflBoost = 0.28;
        } else if (zone < 0.6) {
            albedo = cPalm * shade;
            specPow = 12.0; specBoost = 0.20; reflBoost = 0.12;
        } else if (zone < 0.8) {
            albedo = cAccent * shade;
            specPow = 34.0; specBoost = 0.65; reflBoost = 0.40;
        } else {
            albedo = cCuff * shade;
            specPow = 48.0; specBoost = 0.90; reflBoost = 0.55;
        }
    } else if (uIsCockpitInterior == 1) {
        float zone = vUv.x;
        float shade = mix(0.65, 1.15, clamp(lum * 1.35, 0.0, 1.0));
        if (uUseInteriorCustom == 1) {
            if (zone < 0.2) {
                albedo = uIntDashRgb * shade;
            } else if (zone < 0.4) {
                albedo = uIntAccentRgb * shade;
            } else if (zone < 0.6) {
                albedo = uIntSeatRgb * shade;
            } else if (zone < 0.8) {
                albedo = clamp(uIntAccentRgb * 1.15, 0.0, 1.0) * shade;
            } else {
                albedo = uIntCageRgb * shade;
            }
        }

        // Shift-light bar LEDs (uv.x = 0.7)
        if (uShiftLightFrac >= 0.0 && zone >= 0.60 && zone < 0.80) {
            vec3 ledCol = vec3(0.08, 0.10, 0.12);
            if (uShiftLightFrac >= 0.92) {
                ledCol = vec3(1.0, 0.14, 0.12);
                emissiveAdd = ledCol * 0.95;
            } else if (uShiftLightFrac >= 0.78) {
                ledCol = vec3(0.98, 0.72, 0.10);
                emissiveAdd = ledCol * 0.85;
            } else if (uShiftLightFrac >= 0.55) {
                ledCol = vec3(0.16, 0.95, 0.32);
                emissiveAdd = ledCol * 0.80;
            }
            albedo = ledCol;
        } else if (zone < 0.2) {
            if (uIntDashMat == 4) {
                // Burled Walnut Wood + glossy clearcoat
                float swirl = sin(vLocalPos.x * 46.0 + sin(vLocalPos.z * 28.0) * 3.2 + sin(vLocalPos.y * 18.0) * 1.8);
                float grain = 0.5 + 0.5 * swirl;
                vec3 woodCol = mix(vec3(0.20, 0.09, 0.03), vec3(0.48, 0.23, 0.08), grain);
                albedo = woodCol * shade;
                specPow = 78.0;
                specBoost = 1.45;
                reflBoost = 0.85;
            } else if (uIntDashMat == 3) {
                // 2x2 Twill Carbon Fiber weave
                vec2 wp = (vLocalPos.xz + vLocalPos.xy) * 140.0;
                float twill = sin(wp.x + wp.y) * cos(wp.x - wp.y);
                float weave = smoothstep(-0.35, 0.45, twill);
                albedo *= mix(0.76, 1.18, weave);
                specPow = mix(28.0, 68.0, weave);
                specBoost = mix(0.55, 1.35, weave);
            } else if (uIntDashMat == 2) {
                // Alcantara micro-suede grain + grazing sheen
                float grain = hash31(floor(vLocalPos * 520.0));
                albedo *= mix(0.90, 1.08, grain);
                albedo += vec3(0.03) * pow(1.0 - ndv, 2.5);
                specPow = 12.0;
                specBoost = 0.22;
                reflBoost = 0.15;
            } else {
                // Fine satin leather pebble grain
                float pebble = hash31(floor(vLocalPos * 360.0));
                albedo *= mix(0.93, 1.06, pebble);
                specPow = 24.0;
                specBoost = 0.45;
                reflBoost = 0.35;
            }
        } else if (zone >= 0.4 && zone < 0.6) {
            // Seat & door fabric micro-suede
            float grain = hash31(floor(vLocalPos * 460.0));
            albedo *= mix(0.91, 1.07, grain);
            specPow = 14.0;
            specBoost = 0.25;
            reflBoost = 0.18;
        } else if (zone >= 0.8) {
            // Brushed metal & tubular roll cage specularity
            specPow = 56.0;
            specBoost = 1.45;
            reflBoost = 1.15;
            metallicTint = 0.60;
        } else {
            specPow = 32.0;
            specBoost = 0.70;
            reflBoost = 0.50;
        }
    } else if (uUseCustomPaint == 1) {
        float bodyWeight = paintMask * smoothstep(0.03, 0.14, lum);
        float shade = mix(0.62, 1.18, clamp(lum * 1.35, 0.0, 1.0));
        vec3 paintCol = uCustomPaintRgb * shade;
        if (uPaintFinish == 4) {
            // Pearl finish: iridescent two-tone grazing shift
            vec3 pearlShift = clamp(vec3(uCustomPaintRgb.b * 0.65 + 0.35, uCustomPaintRgb.r * 0.45 + 0.35, uCustomPaintRgb.g * 0.65 + 0.35), 0.0, 1.0);
            paintCol = mix(paintCol, pearlShift * shade, pow(1.0 - ndv, 2.0) * 0.52);
        }
        albedo = mix(rawAlbedo, paintCol, bodyWeight);
    } else if (uPaintFinish == 4 && paintMask > 0.5) {
        vec3 pearlShift = clamp(vec3(rawAlbedo.b * 0.65 + 0.35, rawAlbedo.r * 0.45 + 0.35, rawAlbedo.g * 0.65 + 0.35), 0.0, 1.0);
        albedo = mix(albedo, pearlShift, pow(1.0 - ndv, 2.2) * 0.40);
    }

    if (uPaintFinish == 1) {
        specPow = 72.0; specBoost = 1.35; reflBoost = 1.25;
    } else if (uPaintFinish == 2) {
        specPow = 42.0; specBoost = 1.45; reflBoost = 1.15; metallicTint = 0.45;
    } else if (uPaintFinish == 3) {
        specPow = 10.0; specBoost = 0.22; reflBoost = 0.18;
    } else if (uPaintFinish == 4) {
        specPow = 64.0; specBoost = 1.40; reflBoost = 1.32; metallicTint = 0.20;
    }

    // Projected car decal (Hood, Doors, Roof, HoodAndDoors)
    if (uHasDecal == 1 && paintMask > 0.5 && texCol.a > 0.90) {
        float sc = max(uDecalScale, 0.25);
        vec3 bSize = max(uBodyMax - uBodyMin, vec3(1.0));
        vec3 bMid = 0.5 * (uBodyMin + uBodyMax);
        vec2 dUv = vec2(-1.0);
        bool onHood = (uDecalPlacement == 0 || uDecalPlacement == 3);
        bool onDoors = (uDecalPlacement == 1 || uDecalPlacement == 3);
        bool onRoof = (uDecalPlacement == 2);

        if (onHood && LN.y > 0.38 && vLocalPos.z < uCabinCutZ) {
            float hoodMidZ = 0.5 * (uBodyMin.z + uCabinCutZ);
            dUv.x = 0.5 + (vLocalPos.x - bMid.x) / (0.95 * sc);
            dUv.y = 0.5 - (vLocalPos.z - hoodMidZ) / (0.95 * sc);
        } else if (onDoors && abs(LN.x) > 0.42 && vLocalPos.y > (uBodyMin.y + 0.16) &&
                   vLocalPos.y < (uHoodTopY + 0.14) && abs(vLocalPos.z - bMid.z) < (bSize.z * 0.26)) {
            float sgnX = (LN.x >= 0.0) ? 1.0 : -1.0;
            dUv.x = 0.5 + sgnX * (vLocalPos.z - bMid.z) / (0.88 * sc);
            dUv.y = 0.5 + (vLocalPos.y - (uBodyMin.y + 0.46)) / (0.56 * sc);
        } else if (onRoof && LN.y > 0.56 && vLocalPos.y > (uHoodTopY + 0.16)) {
            float roofMidZ = bMid.z + 0.15;
            dUv.x = 0.5 + (vLocalPos.x - bMid.x) / (0.85 * sc);
            dUv.y = 0.5 - (vLocalPos.z - roofMidZ) / (0.85 * sc);
        }

        if (dUv.x >= 0.02 && dUv.x <= 0.98 && dUv.y >= 0.02 && dUv.y <= 0.98) {
            vec4 dSample = texture(uDecalTex, dUv);
            albedo = mix(albedo, dSample.rgb, dSample.a);
        }
    }

    float ndl = max(dot(N, uSunDir), 0.0);
    vec3 hemi = mix(uGroundColor * 0.80, uSkyColor * 0.95, 0.5 + 0.5 * N.y);
    vec3 baseCol = albedo * (hemi * 0.58 + vec3(1.0, 0.97, 0.92) * (0.65 * ndl));

    float uEnv = 0.5 + atan(R.x, -R.z) / 6.2831853;
    float vEnv = 0.5 + asin(clamp(R.y, -1.0, 1.0)) / 3.14159265;
    vec3 envSample = texture(uEnvTex, vec2(uEnv, vEnv)).rgb;

    float fresnel = mix(0.22, 0.82, pow(1.0 - ndv, 3.0));
    float reflAmt = clamp(max(vEnvWeight, 0.32) * uReflectionIntensity * fresnel * reflBoost, 0.0, 0.86);
    float spec = pow(max(dot(R, uSunDir), 0.0), specPow) * 0.45 * max(vEnvWeight, 0.25) * specBoost;
    vec3 specCol = mix(vec3(1.0, 0.96, 0.90), albedo, metallicTint * 0.65);

    vec3 finalRgb = mix(baseCol, envSample * mix(vec3(1.0), albedo, metallicTint * 0.5), reflAmt) + specCol * spec + emissiveAdd;
    fragColor = vec4(finalRgb, texCol.a * vColor.a);
}
)";

const char* kSkyVs = R"(#version 320 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aColor;
layout(location = 4) in float aEnv;

uniform mat4 uMvp;
out vec3 vDir;
out vec2 vUv;
out vec4 vColor;

void main() {
    vDir = aPos;
    vUv = aUv;
    vColor = aColor;
    vec4 pos = uMvp * vec4(aPos, 1.0);
    gl_Position = vec4(pos.xy, pos.w * 0.999995, pos.w);
}
)";

const char* kSkyFs = R"(#version 320 es
precision highp float;

in vec3 vDir;
in vec2 vUv;
in vec4 vColor;

uniform sampler2D uTex;
uniform int uHasTex;
uniform int uUseVertexSky;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform vec3 uSunDir;

out vec4 fragColor;

void main() {
    if (uHasTex == 1) {
        vec4 tCol = texture(uTex, vUv) * vColor;
        if (tCol.a < 0.03) {
            discard;
        }
        fragColor = tCol;
        return;
    }
    if (uUseVertexSky == 1) {
        fragColor = vec4(vColor.rgb, 1.0);
        return;
    }
    vec3 d = normalize(vDir);
    float h = d.y;
    vec3 col;
    if (h >= 0.0) {
        float t = pow(1.0 - clamp(h, 0.0, 1.0), 2.5);
        vec3 horizon = mix(uSkyColor, vec3(0.84, 0.90, 0.97), 0.65);
        col = mix(uSkyColor, horizon, t);
    } else {
        float t = clamp(-h * 4.5, 0.0, 1.0);
        vec3 horizon = mix(uGroundColor, vec3(0.72, 0.76, 0.80), 0.45);
        col = mix(horizon, uGroundColor, t);
    }
    float sun = pow(max(dot(d, uSunDir), 0.0), 96.0);
    col += vec3(1.0, 0.94, 0.82) * sun;
    fragColor = vec4(col, 1.0);
}
)";

const char* kUiVs = R"(#version 320 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aColor;
layout(location = 4) in float aEnv;

uniform mat4 uMvp;
out vec2 vUv;
out vec4 vColor;

void main() {
    vUv = aUv;
    vColor = aColor;
    gl_Position = uMvp * vec4(aPos, 1.0);
}
)";

const char* kUiFs = R"(#version 320 es
precision highp float;

in vec2 vUv;
in vec4 vColor;

uniform sampler2D uTex;
uniform int uHasTex;
uniform vec4 uTint;
uniform vec2 uReticleUv;
uniform int uShowReticle;
uniform int uFlipV;

out vec4 fragColor;

void main() {
    vec2 texUv = vec2(vUv.x, (uFlipV == 1) ? (1.0 - vUv.y) : vUv.y);
    vec4 texCol = (uHasTex == 1) ? texture(uTex, texUv) : vec4(1.0);
    vec4 c = texCol * vColor * uTint;
    if (uShowReticle == 1) {
        vec2 d = (vUv - uReticleUv) * vec2(1.5, 1.0);
        float dist = length(d);
        float innerDot = 1.0 - smoothstep(0.008, 0.013, dist);
        float outerRing = smoothstep(0.011, 0.014, dist) * (1.0 - smoothstep(0.017, 0.021, dist));
        c = mix(c, vec4(0.32, 0.92, 1.0, 0.96), innerDot);
        c = mix(c, vec4(1.0, 1.0, 1.0, 1.0), outerRing);
    }
    if (c.a < 0.02) {
        discard;
    }
    fragColor = c;
}
)";

const char* kVignetteVs = R"(#version 320 es
out vec2 vNdc;
void main() {
    vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0,
                    (gl_VertexID == 2) ? 3.0 : -1.0);
    vNdc = pos;
    gl_Position = vec4(pos, 0.0, 1.0);
}
)";

const char* kVignetteFs = R"(#version 320 es
precision highp float;

in vec2 vNdc;
uniform float uIntensity;
out vec4 fragColor;

void main() {
    float r = length(vNdc);
    float innerR = mix(0.92, 0.38, clamp(uIntensity, 0.0, 1.0));
    float alpha = smoothstep(innerR, 1.32, r) * clamp(uIntensity, 0.0, 0.92);
    fragColor = vec4(0.0, 0.0, 0.0, alpha);
}
)";

Mat4 stripTranslation(const Mat4& view) {
    Mat4 out = view;
    out.m[12] = 0.0f;
    out.m[13] = 0.0f;
    out.m[14] = 0.0f;
    return out;
}

Vec3 extractCameraWorldPos(const Mat4& view, const Pose& eyePose) {
    if (eyePose.position.lengthSq() > 1e-8f || std::abs(eyePose.orientation.w - 1.0f) > 1e-6f) {
        return eyePose.position;
    }
    // Invert rigid view matrix translation: -R^T * t
    return {
        -(view.m[0] * view.m[12] + view.m[1] * view.m[13] + view.m[2] * view.m[14]),
        -(view.m[4] * view.m[12] + view.m[5] * view.m[13] + view.m[6] * view.m[14]),
        -(view.m[8] * view.m[12] + view.m[9] * view.m[13] + view.m[10] * view.m[14])
    };
}

const char* rimStyleGlbKey(RimStyle style) {
    switch (style) {
        case RimStyle::Te37_6Spoke:     return "rim_rays_te37";
        case RimStyle::Star_5Spoke:     return "rim_enkei_rp01";
        case RimStyle::BbsMesh:         return "rim_bbs_lm";
        case RimStyle::Watanabe_8Spoke: return "rim_watanabe_rs8";
        case RimStyle::AeroTurbine:     return "rim_lm_centerlock";
        case RimStyle::Track_10Spoke:   return "rim_oz_superturismo";
        case RimStyle::SpeedlineCorse:  return "rim_speedline_corse";
        case RimStyle::AdvanRg:         return "rim_advan_rg";
        case RimStyle::WorkEquip:       return "rim_work_equip";
        case RimStyle::Stock:
        default:                        return "rim_stock_oem";
    }
}

void rimFinishRgbAndMetallic(RimFinish finish, Vec3& outRgb, float& outMetallic) {
    switch (finish) {
        case RimFinish::Bronze:     outRgb = {0.65f, 0.49f, 0.31f}; outMetallic = 0.50f; break;
        case RimFinish::Gold:       outRgb = {0.85f, 0.68f, 0.24f}; outMetallic = 0.60f; break;
        case RimFinish::Gunmetal:   outRgb = {0.33f, 0.35f, 0.39f}; outMetallic = 0.50f; break;
        case RimFinish::GlossBlack: outRgb = {0.12f, 0.13f, 0.14f}; outMetallic = 0.20f; break;
        case RimFinish::White:      outRgb = {0.93f, 0.94f, 0.96f}; outMetallic = 0.10f; break;
        case RimFinish::RacingRed:  outRgb = {0.83f, 0.15f, 0.15f}; outMetallic = 0.25f; break;
        case RimFinish::Chrome:     outRgb = {0.95f, 0.96f, 0.98f}; outMetallic = 0.95f; break;
        case RimFinish::Silver:
        default:                    outRgb = {0.82f, 0.84f, 0.87f}; outMetallic = 0.55f; break;
    }
}

Vec3 caliperColorRgb(CaliperColor color) {
    switch (color) {
        case CaliperColor::MotorsportGold: return {0.85f, 0.68f, 0.20f};
        case CaliperColor::Gt2Blue:        return {0.14f, 0.42f, 0.88f};
        case CaliperColor::AcidYellow:     return {0.86f, 0.90f, 0.16f};
        case CaliperColor::BilletSilver:   return {0.78f, 0.80f, 0.84f};
        case CaliperColor::StealthBlack:   return {0.12f, 0.13f, 0.15f};
        case CaliperColor::BremboRed:
        default:                           return {0.84f, 0.14f, 0.14f};
    }
}

Vec3 tireSidewallRgb(TireSidewallStyle style) {
    switch (style) {
        case TireSidewallStyle::WhiteLettering: return {0.92f, 0.93f, 0.95f};
        case TireSidewallStyle::RedTrackStripe: return {0.88f, 0.16f, 0.16f};
        case TireSidewallStyle::YellowRally:    return {0.95f, 0.80f, 0.14f};
        case TireSidewallStyle::StreetClean:
        default:                                return {0.12f, 0.13f, 0.14f};
    }
}

const char* switchPanelGlbKey(SwitchPanelStyle style) {
    switch (style) {
        case SwitchPanelStyle::CarbonToggle:    return "switch_carbon_toggle";
        case SwitchPanelStyle::WrcBreaker:      return "switch_wrc_breaker";
        case SwitchPanelStyle::JdmDinDeck:      return "switch_jdm_din_deck";
        case SwitchPanelStyle::NightMotorsport: return "switch_night_motorsport";
        case SwitchPanelStyle::Stock:
        default:                                return nullptr;
    }
}

const char* shiftKnobGlbKey(ShiftKnobStyle style) {
    switch (style) {
        case ShiftKnobStyle::TitaniumSphere: return "knob_titanium_sphere";
        case ShiftKnobStyle::BurntTeardrop:  return "knob_burnt_teardrop";
        case ShiftKnobStyle::ChromeGated:    return "knob_chrome_gated";
        case ShiftKnobStyle::WrcSequential:  return "knob_wrc_sequential";
        case ShiftKnobStyle::HeritageWood:   return "knob_heritage_wood";
        case ShiftKnobStyle::Auto:
        default:                             return nullptr;
    }
}

}  // namespace

struct WorldProgram {
    GLuint id = 0;
    GLint uMvp = -1, uModel = -1, uTex = -1, uHasTex = -1, uSemiTransparent = -1;
    GLint uSunDir = -1, uSkyColor = -1, uGroundColor = -1, uCamPos = -1;
    void resolve(GLuint prog) {
        id = prog;
        if (!id) return;
        uMvp = glGetUniformLocation(id, "uMvp");
        uModel = glGetUniformLocation(id, "uModel");
        uTex = glGetUniformLocation(id, "uTex");
        uHasTex = glGetUniformLocation(id, "uHasTex");
        uSemiTransparent = glGetUniformLocation(id, "uSemiTransparent");
        uSunDir = glGetUniformLocation(id, "uSunDir");
        uSkyColor = glGetUniformLocation(id, "uSkyColor");
        uGroundColor = glGetUniformLocation(id, "uGroundColor");
        uCamPos = glGetUniformLocation(id, "uCamPos");
    }
};

struct CarProgram {
    GLuint id = 0;
    GLint uMvp = -1, uModel = -1, uTex = -1, uEnvTex = -1, uDecalTex = -1, uHasTex = -1;
    GLint uReflectionIntensity = -1, uIsPlayerCockpit = -1, uCabinCutZ = -1, uHoodTopY = -1;
    GLint uCamPos = -1, uSunDir = -1, uSkyColor = -1, uGroundColor = -1;
    GLint uUseCustomPaint = -1, uCustomPaintRgb = -1, uPaintFinish = -1;
    GLint uHasDecal = -1, uDecalPlacement = -1, uDecalScale = -1, uBodyMin = -1, uBodyMax = -1;
    GLint uIsCockpitInterior = -1, uUseInteriorCustom = -1, uIntDashMat = -1;
    GLint uIntDashRgb = -1, uIntAccentRgb = -1, uIntSeatRgb = -1, uIntCageRgb = -1;
    GLint uWheelZoneMode = -1, uRimRgb = -1, uCaliperRgb = -1, uTireAccentRgb = -1, uRimMetallic = -1;
    GLint uGloveStyle = -1, uShiftLightFrac = -1;
    void resolve(GLuint prog) {
        id = prog;
        if (!id) return;
        uMvp = glGetUniformLocation(id, "uMvp");
        uModel = glGetUniformLocation(id, "uModel");
        uTex = glGetUniformLocation(id, "uTex");
        uEnvTex = glGetUniformLocation(id, "uEnvTex");
        uDecalTex = glGetUniformLocation(id, "uDecalTex");
        uHasTex = glGetUniformLocation(id, "uHasTex");
        uReflectionIntensity = glGetUniformLocation(id, "uReflectionIntensity");
        uIsPlayerCockpit = glGetUniformLocation(id, "uIsPlayerCockpit");
        uCabinCutZ = glGetUniformLocation(id, "uCabinCutZ");
        uHoodTopY = glGetUniformLocation(id, "uHoodTopY");
        uCamPos = glGetUniformLocation(id, "uCamPos");
        uSunDir = glGetUniformLocation(id, "uSunDir");
        uSkyColor = glGetUniformLocation(id, "uSkyColor");
        uGroundColor = glGetUniformLocation(id, "uGroundColor");
        uUseCustomPaint = glGetUniformLocation(id, "uUseCustomPaint");
        uCustomPaintRgb = glGetUniformLocation(id, "uCustomPaintRgb");
        uPaintFinish = glGetUniformLocation(id, "uPaintFinish");
        uHasDecal = glGetUniformLocation(id, "uHasDecal");
        uDecalPlacement = glGetUniformLocation(id, "uDecalPlacement");
        uDecalScale = glGetUniformLocation(id, "uDecalScale");
        uBodyMin = glGetUniformLocation(id, "uBodyMin");
        uBodyMax = glGetUniformLocation(id, "uBodyMax");
        uIsCockpitInterior = glGetUniformLocation(id, "uIsCockpitInterior");
        uUseInteriorCustom = glGetUniformLocation(id, "uUseInteriorCustom");
        uIntDashMat = glGetUniformLocation(id, "uIntDashMat");
        uIntDashRgb = glGetUniformLocation(id, "uIntDashRgb");
        uIntAccentRgb = glGetUniformLocation(id, "uIntAccentRgb");
        uIntSeatRgb = glGetUniformLocation(id, "uIntSeatRgb");
        uIntCageRgb = glGetUniformLocation(id, "uIntCageRgb");
        uWheelZoneMode = glGetUniformLocation(id, "uWheelZoneMode");
        uRimRgb = glGetUniformLocation(id, "uRimRgb");
        uCaliperRgb = glGetUniformLocation(id, "uCaliperRgb");
        uTireAccentRgb = glGetUniformLocation(id, "uTireAccentRgb");
        uRimMetallic = glGetUniformLocation(id, "uRimMetallic");
        uGloveStyle = glGetUniformLocation(id, "uGloveStyle");
        uShiftLightFrac = glGetUniformLocation(id, "uShiftLightFrac");
    }
};

struct SkyProgram {
    GLuint id = 0;
    GLint uMvp = -1, uTex = -1, uHasTex = -1, uUseVertexSky = -1, uSkyColor = -1, uGroundColor = -1, uSunDir = -1;
    void resolve(GLuint prog) {
        id = prog;
        if (!id) return;
        uMvp = glGetUniformLocation(id, "uMvp");
        uTex = glGetUniformLocation(id, "uTex");
        uHasTex = glGetUniformLocation(id, "uHasTex");
        uUseVertexSky = glGetUniformLocation(id, "uUseVertexSky");
        uSkyColor = glGetUniformLocation(id, "uSkyColor");
        uGroundColor = glGetUniformLocation(id, "uGroundColor");
        uSunDir = glGetUniformLocation(id, "uSunDir");
    }
};

struct UiProgram {
    GLuint id = 0;
    GLint uMvp = -1, uTex = -1, uHasTex = -1, uTint = -1, uReticleUv = -1, uShowReticle = -1, uFlipV = -1;
    void resolve(GLuint prog) {
        id = prog;
        if (!id) return;
        uMvp = glGetUniformLocation(id, "uMvp");
        uTex = glGetUniformLocation(id, "uTex");
        uHasTex = glGetUniformLocation(id, "uHasTex");
        uTint = glGetUniformLocation(id, "uTint");
        uReticleUv = glGetUniformLocation(id, "uReticleUv");
        uShowReticle = glGetUniformLocation(id, "uShowReticle");
        uFlipV = glGetUniformLocation(id, "uFlipV");
    }
};

struct VignetteProgram {
    GLuint id = 0;
    GLint uIntensity = -1;
    void resolve(GLuint prog) {
        id = prog;
        if (!id) return;
        uIntensity = glGetUniformLocation(id, "uIntensity");
    }
};

struct VrRenderer::Impl {
    static constexpr size_t kCarCacheCap = 16;

    struct CourseDrawItem {
        GLuint texId = 0;
        GLuint vao = 0;
        GLsizei indexCount = 0;
    };
    struct PendingShadowDraw {
        const GpuMesh* mesh = nullptr;
        Mat4 model;
    };

    bool initialized = false;
    int mirrorWidth = 512;
    int mirrorHeight = 192;
    float maxAnisoSupported = 1.0f;

    WorldProgram worldProg;
    CarProgram carProg;
    SkyProgram skyProg;
    UiProgram uiProg;
    VignetteProgram vignetteProg;

    GLuint emptyVao = 0;
    GpuMesh skySphere;
    GpuMesh flareQuad;
    GpuMesh laserBeam;
    GLuint defaultEnvTex = 0;

    GpuCourse course;
    std::array<GpuCar, kCarCacheCap> carCache{};
    uint64_t carCacheTick = 0;
    std::unordered_map<uint16_t, GpuMesh> customRimMeshes;
    std::unordered_map<uint8_t, GpuMesh> customBrakeMeshes;

    // Pre-resolved GLB wheel & cockpit meshes (0 string-map lookups per eye)
    GpuMesh tireSportMesh;
    GpuMesh brakeAssemblyMesh;
    std::array<GpuMesh, 10> rimGlbMeshes;
    GpuMesh rollCageFiaMesh;
    std::array<GpuMesh, 5> switchPanelMeshes;
    std::array<GpuMesh, 9> shiftKnobMeshes;
    std::array<GpuMesh, 16> charmMeshes;
    GpuMesh addonTriplePodMesh;
    GpuMesh addonLapTimerMesh;
    GpuMesh addonShiftLightMesh;
    GpuMesh addonDashTrophyMesh;

    GpuMesh gt2SteeringWheel;
    GpuMesh gt2WheelHighlight;
    std::array<GpuMesh, 6> archetypeWheels;
    GpuMesh gloveLeftGrip;
    GpuMesh gloveRightGrip;
    GpuMesh gloveLeftOpen;
    GpuMesh gloveRightOpen;
    GpuMesh seatBucketMesh;
    GpuMesh seatGtLeatherMesh;
    GpuMesh seatClassicTouringMesh;
    GpuMesh shifterSportMesh;
    GpuMesh shifterGatedMesh;
    GpuMesh shifterRallySeqMesh;
    GpuMesh shifterExposedBilletMesh;

    struct GpuCockpit {
        GpuMesh shell;
        GpuMesh mirrorScreen;
        GpuMesh clusterScreen;
        GpuMesh throttlePedal;
        GpuMesh brakePedal;
        void destroy() {
            shell.destroy();
            mirrorScreen.destroy();
            clusterScreen.destroy();
            throttlePedal.destroy();
            brakePedal.destroy();
        }
    };
    std::unordered_map<uint32_t, GpuCockpit> cockpits;
    GLuint mirrorFbo = 0;
    GLuint mirrorColorTex = 0;
    GLuint mirrorDepthRb = 0;
    static constexpr int kMirrorFboW = 384;
    static constexpr int kMirrorFboH = 128;
    uint64_t mirrorFrameCounter = 0;
    GLuint clusterTex = 0;
    std::chrono::steady_clock::time_point lastClusterUpload{};
    std::vector<size_t> visibleBlocks;
    std::vector<CourseDrawItem> opaqueCourseDraws;
    std::vector<CourseDrawItem> semiCourseDraws;
    std::vector<PendingShadowDraw> pendingShadows;

    // Car decals cache
    RgbaTexture pendingCustomDecal;
    std::string loadedCustomDecalPath;
    GLuint customDecalTex = 0;
    int builtinDecalIndex = 0;
    int builtinDecalNumber = 77;
    int uploadedBuiltinDecalIdx = 0;
    int uploadedBuiltinDecalNum = -1;
    GLuint builtinDecalTex = 0;

    // 3D Garage Showroom & VR Race HUD caches
    GpuMesh horizonGround;
    GpuMesh showroomFloor;
    GpuMesh showroomTurntable;
    GpuMesh showroomTurntableRing;
    GLuint showroomEnvTex = 0;
    GLuint countdownTex = 0;
    int cachedCountdownStage = -999;
    GLuint controlsHintTex = 0;
    bool sawCountdown = false;
    std::chrono::steady_clock::time_point goBannerEnd{};
    render_internal::MinimapBakeData minimapBase{};
    GLuint timingHudTex = 0;
    GLuint minimapHudTex = 0;
    GLuint dashHudTex = 0;
    uint32_t hudPodRoundRobin = 0;
    std::chrono::steady_clock::time_point lastRaceHudUpload{};

    // Persistent CPU staging canvases (0 per-frame heap reallocations or vertical flips)
    RgbaTexture menuStagingTex;
    RgbaTexture clusterStagingTex;
    RgbaTexture timingHudStagingTex;
    RgbaTexture minimapHudStagingTex;
    RgbaTexture dashHudStagingTex;

    // Curved VR Menu UI GPU cache
    GpuMesh menuPanelMesh;
    float menuRadius = -1.0f;
    float menuWidth = -1.0f;
    float menuHeight = -1.0f;
    GLuint menuTextures[2] = {0, 0};
    int activeMenuTex = 0;
    uint64_t menuStateHash = 0;
    bool menuTextureValid = false;

    const GpuCockpit& ensureCockpitUploaded(const CarModel* car, const CockpitConfig& cfg, RollCageMode cageMode) {
        const uint32_t carKey = (car != nullptr) ? static_cast<uint32_t>(car->carId) : 0xFFFFu;
        const uint32_t key = (carKey << 2) | (static_cast<uint32_t>(cageMode) & 0x3u);
        auto it = cockpits.find(key);
        if (it != cockpits.end()) {
            return it->second;
        }
        CarModel fallbackCar{};
        const CarModel& srcCar = (car != nullptr) ? *car : fallbackCar;
        CockpitConfig effCfg = cfg;
        if (cageMode == RollCageMode::Hidden) {
            effCfg.hasRollCage = false;
        } else if (cageMode == RollCageMode::FullFia) {
            effCfg.hasRollCage = true;
        }
        CockpitMeshBundle bundle = buildVehicleCockpitMeshes(srcCar, effCfg);
        GpuCockpit gc{};
        gc.shell = uploadSubMeshGpu(bundle.shell);
        gc.mirrorScreen = uploadSubMeshGpu(bundle.mirrorScreen);
        gc.clusterScreen = uploadSubMeshGpu(bundle.clusterScreen);
        gc.throttlePedal = uploadSubMeshGpu(bundle.throttlePedal);
        gc.brakePedal = uploadSubMeshGpu(bundle.brakePedal);
        return cockpits.emplace(key, std::move(gc)).first->second;
    }

    static size_t computeCarVertSignature(const CarModel& c) {
        for (const auto& lod : c.bodyLods) {
            for (const auto& sm : lod.submeshes) {
                if (!sm.vertices.empty()) {
                    return sm.vertices.size();
                }
            }
        }
        return 0;
    }

    bool matchesUploadedCourse(const CourseModel& c) const {
        return course.courseId != 0xFFFFu &&
               course.courseId == c.summary.id &&
               course.blockCount == c.blocks.size() &&
               course.sectorCount == c.sectors.size() &&
               course.textureCount == c.textures.size() &&
               course.objectCount == c.objects.size() &&
               std::abs(course.lapLengthMeters - c.lapLengthMeters) < 0.1f;
    }

    void ensureCourseUploaded(const CourseModel& c) {
        if (matchesUploadedCourse(c)) {
            course.sourcePtr = &c;
            return;
        }
        uploadCourse(c);
    }

    bool uploadCourse(const CourseModel& c) {
        if (matchesUploadedCourse(c)) {
            course.sourcePtr = &c;
            return true;
        }
        course.destroy();
        course.sourcePtr = &c;
        course.courseId = c.summary.id;
        course.blockCount = c.blocks.size();
        course.sectorCount = c.sectors.size();
        course.textureCount = c.textures.size();
        course.objectCount = c.objects.size();
        course.lapLengthMeters = c.lapLengthMeters;
        minimapBase = render_internal::bakeCourseMinimapBase(c);
        lastRaceHudUpload = {};

        course.textures.reserve(c.textures.size());
        for (const auto& tex : c.textures) {
            // Packed PS1 VRAM course pages: clamp to edge and disable mipmaps to prevent atlas bleed across seams.
            course.textures.push_back(uploadTextureGpu(tex, false, false, maxAnisoSupported));
        }

        course.minY = 0.0f;
        bool hasMinY = false;
        course.blocks.reserve(c.blocks.size());
        for (const auto& blk : c.blocks) {
            GpuCourse::Block gb{};
            gb.bounds = blk.bounds;
            if (blk.bounds.valid()) {
                gb.center = blk.bounds.center();
                gb.halfDiag = blk.bounds.size().length() * 0.5f;
                if (!hasMinY || blk.bounds.min.y < course.minY) {
                    course.minY = blk.bounds.min.y;
                    hasMinY = true;
                }
            }
            gb.meshes.reserve(blk.submeshes.size());
            for (const auto& sm : blk.submeshes) {
                GpuMesh gm = uploadSubMeshGpu(sm);
                if (gm.vao && gm.indexCount > 0) {
                    if (gm.semiTransparent) gb.hasSemi = true;
                    else gb.hasOpaque = true;
                }
                gb.meshes.push_back(std::move(gm));
            }
            course.blocks.push_back(std::move(gb));
        }

        course.objects.reserve(c.objects.size());
        for (const auto& obj : c.objects) {
            GpuCourse::CourseObject co{};
            co.mesh = uploadSubMeshGpu(obj);
            for (const auto& v : obj.vertices) {
                co.bounds.expand(v.pos);
            }
            if (co.bounds.valid()) {
                co.center = co.bounds.center();
                co.halfDiag = co.bounds.size().length() * 0.5f;
            }
            course.objects.push_back(std::move(co));
        }

        course.skyTextures.reserve(c.skybox.textures.size());
        for (const auto& tex : c.skybox.textures) {
            course.skyTextures.push_back(uploadTextureGpu(tex, true, false, maxAnisoSupported));
        }
        course.skyDomeMeshes.reserve(c.skybox.domeSubmeshes.size());
        for (const auto& sm : c.skybox.domeSubmeshes) {
            course.skyDomeMeshes.push_back(uploadSubMeshGpu(sm));
        }

        const auto envTex = render_internal::buildEnvironmentMapTexture(
            c.skybox.skyColor, c.skybox.groundColor);
        course.envTexture = uploadTextureGpu(envTex, true, false, maxAnisoSupported);
        return true;
    }

    int findCachedCarSlot(uint16_t carId, uint8_t colorIndex, size_t sig) const {
        for (size_t i = 0; i < carCache.size(); ++i) {
            const GpuCar& gc = carCache[i];
            if (gc.carId != 0xFFFFu &&
                gc.carId == carId &&
                gc.colorIndex == colorIndex &&
                gc.signatureVerts == sig) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    size_t uploadCarIntoCache(const CarModel& c) {
        const size_t sig = computeCarVertSignature(c);
        const int existing = findCachedCarSlot(c.carId, c.colorIndex, sig);
        if (existing >= 0) {
            carCache[static_cast<size_t>(existing)].sourcePtr = &c;
            carCache[static_cast<size_t>(existing)].lastUsedTick = ++carCacheTick;
            return static_cast<size_t>(existing);
        }

        // Prefer matching (carId, colorIndex) slot, then empty slot, then LRU slot
        size_t targetSlot = 0;
        bool foundSlot = false;
        for (size_t i = 0; i < carCache.size(); ++i) {
            if (carCache[i].carId == c.carId && carCache[i].colorIndex == c.colorIndex) {
                targetSlot = i;
                foundSlot = true;
                break;
            }
        }
        if (!foundSlot) {
            for (size_t i = 0; i < carCache.size(); ++i) {
                if (carCache[i].carId == 0xFFFFu) {
                    targetSlot = i;
                    foundSlot = true;
                    break;
                }
            }
        }
        if (!foundSlot) {
            uint64_t oldest = carCache[0].lastUsedTick;
            for (size_t i = 1; i < carCache.size(); ++i) {
                if (carCache[i].lastUsedTick < oldest) {
                    oldest = carCache[i].lastUsedTick;
                    targetSlot = i;
                }
            }
        }

        GpuCar& gc = carCache[targetSlot];
        gc.destroy();
        gc.sourcePtr = &c;
        gc.carId = c.carId;
        gc.colorIndex = c.colorIndex;
        gc.signatureVerts = sig;
        gc.lastUsedTick = ++carCacheTick;

        gc.textures.reserve(c.textures.size());
        for (const auto& tex : c.textures) {
            gc.textures.push_back(uploadTextureGpu(tex, true, true, maxAnisoSupported));
        }

        gc.bodyLods.resize(c.bodyLods.size());
        for (size_t i = 0; i < c.bodyLods.size(); ++i) {
            gc.bodyLods[i].reserve(c.bodyLods[i].submeshes.size());
            for (const auto& sm : c.bodyLods[i].submeshes) {
                gc.bodyLods[i].push_back(uploadSubMeshGpu(sm));
            }
        }

        gc.wheelLods.reserve(c.wheelLods.size());
        for (const auto& w : c.wheelLods) {
            gc.wheelLods.push_back(uploadSubMeshGpu(w));
        }
        gc.shadowMesh = uploadSubMeshGpu(c.shadowMesh);
        return targetSlot;
    }

    const GpuCar& ensureCarUploaded(const CarModel& c) {
        const size_t slot = uploadCarIntoCache(c);
        return carCache[slot];
    }

    bool uploadCar(const CarModel& c) {
        (void)uploadCarIntoCache(c);
        return true;
    }

    void renderWorldScene(const Mat4& proj,
                          const Mat4& view,
                          const Vec3& camPos,
                          const RenderFrameInput& frame,
                          bool isMirrorPass,
                          bool isLeftEye) {
        const Vec3 sunDir = Vec3{0.45f, 0.72f, -0.52f}.normalized();
        Vec3 skyCol{0.27f, 0.47f, 0.82f};
        Vec3 groundCol{0.16f, 0.18f, 0.16f};

        const bool isGarageCab = (frame.course == nullptr && frame.cockpitCfg != nullptr);
        const bool isStudioBay = (frame.course == nullptr);

        if (isStudioBay) {
            skyCol = {0.10f, 0.16f, 0.30f};
            groundCol = {0.04f, 0.06f, 0.10f};
        } else if (frame.course != nullptr) {
            ensureCourseUploaded(*frame.course);
            skyCol = {
                frame.course->skybox.skyColor.r / 255.0f,
                frame.course->skybox.skyColor.g / 255.0f,
                frame.course->skybox.skyColor.b / 255.0f
            };
            groundCol = {
                frame.course->skybox.groundColor.r / 255.0f,
                frame.course->skybox.groundColor.g / 255.0f,
                frame.course->skybox.groundColor.b / 255.0f
            };
        }

        // 1. Skybox backdrop & dome (infinite distance, depth-write disabled)
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glUseProgram(skyProg.id);
        const Mat4 skyMvp = proj * stripTranslation(view);
        glUniformMatrix4fv(skyProg.uMvp, 1, GL_FALSE, skyMvp.m.data());
        glUniform3f(skyProg.uSkyColor, skyCol.x, skyCol.y, skyCol.z);
        glUniform3f(skyProg.uGroundColor, groundCol.x, groundCol.y, groundCol.z);
        glUniform3f(skyProg.uSunDir, sunDir.x, sunDir.y, sunDir.z);
        glUniform1i(skyProg.uHasTex, 0);
        glUniform1i(skyProg.uUseVertexSky, 0);
        if (skySphere.vao && skySphere.indexCount > 0) {
            glBindVertexArray(skySphere.vao);
            glDrawElements(GL_TRIANGLES, skySphere.indexCount, GL_UNSIGNED_INT, nullptr);
        }
        if (frame.course != nullptr) {
            // Pass A: untextured Gouraud sky dome first (never clobbers clouds)
            for (const auto& sm : course.skyDomeMeshes) {
                if (!sm.vao || sm.indexCount == 0 || sm.textureIndex >= 0) continue;
                glUniform1i(skyProg.uHasTex, 0);
                glUniform1i(skyProg.uUseVertexSky, 1);
                glBindVertexArray(sm.vao);
                glDrawElements(GL_TRIANGLES, sm.indexCount, GL_UNSIGNED_INT, nullptr);
            }
            // Pass B: textured cloud & horizon strips with alpha blending + transparent discard
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            for (const auto& sm : course.skyDomeMeshes) {
                if (!sm.vao || sm.indexCount == 0 || sm.textureIndex < 0) continue;
                const bool hasTex = (static_cast<size_t>(sm.textureIndex) < course.skyTextures.size() &&
                                     course.skyTextures[sm.textureIndex] != 0);
                if (!hasTex) continue;
                glUniform1i(skyProg.uHasTex, 1);
                glUniform1i(skyProg.uUseVertexSky, 0);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, course.skyTextures[sm.textureIndex]);
                glUniform1i(skyProg.uTex, 0);
                glBindVertexArray(sm.vao);
                glDrawElements(GL_TRIANGLES, sm.indexCount, GL_UNSIGNED_INT, nullptr);
            }
            glDisable(GL_BLEND);
        }
        glDepthMask(GL_TRUE);
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CCW);

        // 2. Course blocks & trackside objects (frustum + distance culled, state-sorted & batched)
        const Mat4 vp = proj * view;
        const Frustum6 frustum = extractFrustumPlanes(vp);
        if (frame.course != nullptr) {
            if (!horizonGround.vao) {
                horizonGround = uploadSubMeshGpu(render_internal::buildHorizonGroundMesh());
            }
            const float maxCourseDist = isMirrorPass ? 260.0f : 1200.0f;
            const float maxCourseDistSq = maxCourseDist * maxCourseDist;
            opaqueCourseDraws.clear();
            semiCourseDraws.clear();

            auto queueMesh = [&](const GpuMesh& m) {
                if (!m.vao || m.indexCount == 0) return;
                GLuint texId = 0;
                if (m.textureIndex >= 0 &&
                    static_cast<size_t>(m.textureIndex) < course.textures.size()) {
                    texId = course.textures[static_cast<size_t>(m.textureIndex)];
                }
                if (m.semiTransparent) {
                    semiCourseDraws.push_back({texId, m.vao, m.indexCount});
                } else {
                    opaqueCourseDraws.push_back({texId, m.vao, m.indexCount});
                }
            };

            for (size_t i = 0; i < course.blocks.size(); ++i) {
                const auto& blk = course.blocks[i];
                if (blk.bounds.valid()) {
                    const float distSq = (blk.center - camPos).lengthSq();
                    const float maxR = maxCourseDist + blk.halfDiag;
                    if (distSq > maxR * maxR || !aabbInFrustum(frustum, blk.bounds)) {
                        continue;
                    }
                }
                for (const auto& m : blk.meshes) {
                    queueMesh(m);
                }
            }
            for (const auto& obj : course.objects) {
                if (obj.bounds.valid()) {
                    const float distSq = (obj.center - camPos).lengthSq();
                    const float maxR = maxCourseDist + obj.halfDiag;
                    if (distSq > maxR * maxR || !aabbInFrustum(frustum, obj.bounds)) {
                        continue;
                    }
                }
                queueMesh(obj.mesh);
            }

            auto sortDrawItems = [](std::vector<CourseDrawItem>& items) {
                std::sort(items.begin(), items.end(), [](const CourseDrawItem& a, const CourseDrawItem& b) {
                    if (a.texId != b.texId) return a.texId < b.texId;
                    return a.vao < b.vao;
                });
            };
            sortDrawItems(opaqueCourseDraws);
            sortDrawItems(semiCourseDraws);

            glDisable(GL_CULL_FACE);
            glUseProgram(worldProg.id);
            const Mat4 ident = Mat4::identity();
            glUniformMatrix4fv(worldProg.uMvp, 1, GL_FALSE, vp.m.data());
            glUniformMatrix4fv(worldProg.uModel, 1, GL_FALSE, ident.m.data());
            glUniform3f(worldProg.uSunDir, sunDir.x, sunDir.y, sunDir.z);
            glUniform3f(worldProg.uSkyColor, skyCol.x, skyCol.y, skyCol.z);
            glUniform3f(worldProg.uGroundColor, groundCol.x, groundCol.y, groundCol.z);
            glUniform3f(worldProg.uCamPos, camPos.x, camPos.y, camPos.z);
            glUniform1i(worldProg.uTex, 0);

            // Distant horizon terrain floor centered below camera XZ so terrain never drops into void
            if (!isMirrorPass && horizonGround.vao && horizonGround.indexCount > 0) {
                const Mat4 hModel = render_internal::makeTranslateMatrix({camPos.x, course.minY - 12.0f, camPos.z});
                const Mat4 hMvp = vp * hModel;
                glUniformMatrix4fv(worldProg.uMvp, 1, GL_FALSE, hMvp.m.data());
                glUniformMatrix4fv(worldProg.uModel, 1, GL_FALSE, hModel.m.data());
                glUniform1i(worldProg.uHasTex, 0);
                glUniform1i(worldProg.uSemiTransparent, 0);
                glBindVertexArray(horizonGround.vao);
                glDrawElements(GL_TRIANGLES, horizonGround.indexCount, GL_UNSIGNED_INT, nullptr);
                glUniformMatrix4fv(worldProg.uMvp, 1, GL_FALSE, vp.m.data());
                glUniformMatrix4fv(worldProg.uModel, 1, GL_FALSE, ident.m.data());
            }

            auto drawBatchedList = [&](const std::vector<CourseDrawItem>& items, int semiFlag) {
                if (items.empty()) return;
                glUniform1i(worldProg.uSemiTransparent, semiFlag);
                int lastHasTex = -1;
                GLuint lastTex = 0;
                GLuint lastVao = 0;
                glActiveTexture(GL_TEXTURE0);
                for (const auto& item : items) {
                    const int hasTex = (item.texId != 0) ? 1 : 0;
                    if (hasTex != lastHasTex) {
                        glUniform1i(worldProg.uHasTex, hasTex);
                        lastHasTex = hasTex;
                    }
                    if (hasTex && item.texId != lastTex) {
                        glBindTexture(GL_TEXTURE_2D, item.texId);
                        lastTex = item.texId;
                    }
                    if (item.vao != lastVao) {
                        glBindVertexArray(item.vao);
                        lastVao = item.vao;
                    }
                    glDrawElements(GL_TRIANGLES, item.indexCount, GL_UNSIGNED_INT, nullptr);
                }
            };

            drawBatchedList(opaqueCourseDraws, 0);

            if (!semiCourseDraws.empty()) {
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glDepthMask(GL_FALSE);
                glEnable(GL_POLYGON_OFFSET_FILL);
                glPolygonOffset(-1.0f, -1.0f);
                drawBatchedList(semiCourseDraws, 1);
                glDisable(GL_POLYGON_OFFSET_FILL);
                glDepthMask(GL_TRUE);
                glDisable(GL_BLEND);
            }
            glEnable(GL_CULL_FACE);

            // Additive light flares (main eye pass)
            if (!isMirrorPass && !frame.course->flares.empty() && flareQuad.vao) {
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                glDepthMask(GL_FALSE);
                glUseProgram(uiProg.id);
                glUniform1i(uiProg.uHasTex, 0);
                glUniform1i(uiProg.uShowReticle, 0);
                glUniform1i(uiProg.uFlipV, 0);
                glBindVertexArray(flareQuad.vao);

                // Extract camera right/up vectors from view matrix rows
                const Vec3 camRight{view.m[0], view.m[4], view.m[8]};
                const Vec3 camUp{view.m[1], view.m[5], view.m[9]};

                for (const auto& fl : frame.course->flares) {
                    const Vec3 toCam = (camPos - fl.pos);
                    const float d2 = toCam.lengthSq();
                    if (d2 > 350.0f * 350.0f || d2 < 1.0f) continue;
                    if (!sphereInFrustum(frustum, fl.pos, 3.0f)) continue;
                    const Vec3 toCamDir = toCam / std::sqrt(d2);
                    const float facing = toCamDir.dot(fl.dir.normalized());
                    if (facing <= 0.1f) continue;

                    const float s = std::clamp(fl.radiusMeters, 0.35f, 3.0f);
                    Mat4 bill = Mat4::identity();
                    bill.m[0] = camRight.x * s; bill.m[1] = camRight.y * s; bill.m[2] = camRight.z * s;
                    bill.m[4] = camUp.x * s;    bill.m[5] = camUp.y * s;    bill.m[6] = camUp.z * s;
                    bill.m[8] = toCamDir.x;     bill.m[9] = toCamDir.y;     bill.m[10] = toCamDir.z;
                    bill.m[12] = fl.pos.x;      bill.m[13] = fl.pos.y;      bill.m[14] = fl.pos.z;

                    const Mat4 mvp = vp * bill;
                    glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, mvp.m.data());
                    glUniform4f(uiProg.uTint,
                                fl.color.r / 255.0f, fl.color.g / 255.0f, fl.color.b / 255.0f,
                                0.45f * facing);
                    glDrawElements(GL_TRIANGLES, flareQuad.indexCount, GL_UNSIGNED_INT, nullptr);
                }
                glDepthMask(GL_TRUE);
                glDisable(GL_BLEND);
            }
        }

        // 3. Showroom Studio Floor & Turntable (Title / Showroom / CarSelect / Live In-Cab Garage)
        const GLuint envTex = isStudioBay
                                  ? ((showroomEnvTex != 0) ? showroomEnvTex : defaultEnvTex)
                                  : ((course.envTexture != 0) ? course.envTexture : defaultEnvTex);

        if (isStudioBay && !isMirrorPass) {
            if (!showroomFloor.vao) {
                showroomFloor = uploadSubMeshGpu(render_internal::buildShowroomStudioFloorMesh());
            }
            if (frame.showShowroomTurntable && !showroomTurntable.vao) {
                showroomTurntable = uploadSubMeshGpu(render_internal::buildShowroomTurntableMesh());
            }
            if (frame.showShowroomTurntable && !showroomTurntableRing.vao) {
                showroomTurntableRing = uploadSubMeshGpu(render_internal::buildShowroomTurntableHighlightMesh());
            }

            auto drawShowroomMesh = [&](const GpuMesh& m, const Mat4& modelMat, float reflIntensity) {
                if (!m.vao || m.indexCount == 0) return;
                const Mat4 mvp = vp * modelMat;
                glUseProgram(carProg.id);
                glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, mvp.m.data());
                glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, modelMat.m.data());
                glUniform3f(carProg.uCamPos, camPos.x, camPos.y, camPos.z);
                glUniform3f(carProg.uSunDir, sunDir.x, sunDir.y, sunDir.z);
                glUniform3f(carProg.uSkyColor, skyCol.x, skyCol.y, skyCol.z);
                glUniform3f(carProg.uGroundColor, groundCol.x, groundCol.y, groundCol.z);
                glUniform1f(carProg.uReflectionIntensity, reflIntensity);
                glUniform1i(carProg.uIsPlayerCockpit, 0);
                glUniform1i(carProg.uUseCustomPaint, 0);
                glUniform1i(carProg.uHasDecal, 0);
                glUniform1i(carProg.uHasTex, 0);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, envTex);
                glUniform1i(carProg.uEnvTex, 1);
                glBindVertexArray(m.vao);
                glDrawElements(GL_TRIANGLES, m.indexCount, GL_UNSIGNED_INT, nullptr);
            };

            const Mat4 floorMat = isGarageCab
                                      ? render_internal::makeTranslateMatrix(
                                            {frame.playerCarBodyPose.position.x, 0.0f, frame.playerCarBodyPose.position.z})
                                      : Mat4::identity();
            drawShowroomMesh(showroomFloor, floorMat, 0.14f);
            if (frame.showShowroomTurntable) {
                const Mat4 turntableMat =
                    render_internal::makeTranslateMatrix(frame.showroomTurntablePos) *
                    render_internal::makeRotateAxisAngleMatrix({0.0f, 1.0f, 0.0f}, frame.showroomTurntableYawRad);
                drawShowroomMesh(showroomTurntable, turntableMat, 0.16f);

                if ((frame.showroomTurntableHovered || frame.showroomTurntableDragging) &&
                    showroomTurntableRing.vao && showroomTurntableRing.indexCount > 0) {
                    const Mat4 ringMvp = vp * turntableMat;
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                    glDepthMask(GL_FALSE);
                    glDisable(GL_CULL_FACE);
                    glUseProgram(uiProg.id);
                    glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, ringMvp.m.data());
                    glUniform1i(uiProg.uHasTex, 0);
                    glUniform1i(uiProg.uShowReticle, 0);
                    glUniform1i(uiProg.uFlipV, 0);
                    if (frame.showroomTurntableDragging) {
                        glUniform4f(uiProg.uTint, 1.0f, 0.80f, 0.22f, 0.80f);
                    } else {
                        glUniform4f(uiProg.uTint, 0.30f, 0.92f, 1.0f, 0.60f);
                    }
                    glBindVertexArray(showroomTurntableRing.vao);
                    glDrawElements(GL_TRIANGLES, showroomTurntableRing.indexCount, GL_UNSIGNED_INT, nullptr);
                    glEnable(GL_CULL_FACE);
                    glDepthMask(GL_TRUE);
                    glDisable(GL_BLEND);
                }
            }
        }

        // 4. Cars (body + 4 spinning/steered wheels + batched under-car shadows)
        bool carPassBound = false;
        auto bindCarPassConstants = [&]() {
            glUseProgram(carProg.id);
            if (carPassBound) return;
            carPassBound = true;
            glUniform3f(carProg.uCamPos, camPos.x, camPos.y, camPos.z);
            glUniform3f(carProg.uSunDir, sunDir.x, sunDir.y, sunDir.z);
            glUniform3f(carProg.uSkyColor, skyCol.x, skyCol.y, skyCol.z);
            glUniform3f(carProg.uGroundColor, groundCol.x, groundCol.y, groundCol.z);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, envTex);
            glUniform1i(carProg.uEnvTex, 1);
            glUniform1i(carProg.uTex, 0);
        };

        pendingShadows.clear();
        const CarModel* playerModelPtr = nullptr;

        for (const auto& inst : frame.cars) {
            if (inst.model == nullptr) continue;

            const bool isPlayerCarInstance =
                (inst.bodyPose.position - frame.playerCarBodyPose.position).lengthSq() < 0.01f;
            if (isPlayerCarInstance) {
                playerModelPtr = inst.model;
            }
            if (isMirrorPass && frame.showCockpitInterior && isPlayerCarInstance) {
                continue;  // Rearview mirror is inside the player cabin; skip player shell so rear view is clear
            }

            const float dist = (inst.bodyPose.position - camPos).length();
            if (isMirrorPass && dist > 220.0f) {
                continue;
            }
            if (!isPlayerCarInstance && !sphereInFrustum(frustum, inst.bodyPose.position + Vec3{0.0f, 0.7f, 0.0f}, 3.2f)) {
                continue;
            }

            const GpuCar& gc = ensureCarUploaded(*inst.model);
            const Mat4 bodyModel = Mat4::fromPose(inst.bodyPose);
            const Mat4 bodyMvp = vp * bodyModel;

            // Select LOD based on distance
            size_t lodIdx = 0;
            if (isMirrorPass && gc.bodyLods.size() > 1) {
                lodIdx = std::min<size_t>(2, gc.bodyLods.size() - 1);
            } else {
                for (size_t l = 1; l < inst.model->bodyLods.size() && l < gc.bodyLods.size(); ++l) {
                    if (dist >= inst.model->bodyLods[l].switchDistanceMeters &&
                        inst.model->bodyLods[l].switchDistanceMeters > 0.0f) {
                        lodIdx = l;
                    }
                }
            }

            bindCarPassConstants();
            glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, bodyMvp.m.data());
            glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, bodyModel.m.data());
            glUniform1f(carProg.uReflectionIntensity, inst.reflectionIntensity);
            glUniform1i(carProg.uIsPlayerCockpit,
                        (!isMirrorPass && frame.showCockpitInterior && isPlayerCarInstance) ? 1 : 0);

            float cutZ = -0.50f;
            float hoodTopY = 0.85f;
            if (frame.cockpitCfg != nullptr) {
                cutZ = frame.cockpitCfg->hoodBounds.max.z + 0.02f;
                hoodTopY = frame.cockpitCfg->hoodBounds.max.y;
            } else if (inst.model->hoodBounds.valid()) {
                cutZ = inst.model->hoodBounds.max.z + 0.02f;
                hoodTopY = inst.model->hoodBounds.max.y;
            }
            glUniform1f(carProg.uCabinCutZ, cutZ);
            glUniform1f(carProg.uHoodTopY, hoodTopY);
            const CarCustomization& carCust = inst.customization;

            glUniform1i(carProg.uUseCustomPaint, carCust.useCustomPaint ? 1 : 0);
            glUniform3f(carProg.uCustomPaintRgb, carCust.paintRgb.x, carCust.paintRgb.y, carCust.paintRgb.z);
            glUniform1i(carProg.uPaintFinish, static_cast<int>(carCust.paintFinish));

            GLuint activeDecalTex = 0;
            if (!isMirrorPass && (frame.showShowroomTurntable || !carCust.decalPath.empty() || carCust.builtinDecalIndex > 0)) {
                if (!carCust.decalPath.empty()) {
                    if (carCust.decalPath != loadedCustomDecalPath) {
                        RgbaTexture loaded;
                        if (render_internal::loadImageFileRgba(carCust.decalPath, loaded)) {
                            if (customDecalTex) glDeleteTextures(1, &customDecalTex);
                            customDecalTex = uploadTextureGpu(loaded, false, false, maxAnisoSupported);
                            loadedCustomDecalPath = carCust.decalPath;
                        }
                    }
                    activeDecalTex = customDecalTex;
                } else if (carCust.builtinDecalIndex > 0 || builtinDecalIndex > 0) {
                    const int useIdx = std::clamp(
                        (carCust.builtinDecalIndex > 0) ? carCust.builtinDecalIndex : builtinDecalIndex, 1, 10);
                    const int useNum = std::clamp(
                        (carCust.builtinDecalIndex > 0) ? carCust.customDecalNumber : builtinDecalNumber, 0, 99);
                    if (useIdx != uploadedBuiltinDecalIdx ||
                        (useIdx == 10 && useNum != uploadedBuiltinDecalNum) ||
                        builtinDecalTex == 0) {
                        if (builtinDecalTex) glDeleteTextures(1, &builtinDecalTex);
                        builtinDecalTex = uploadTextureGpu(
                            render_internal::buildBuiltinDecalTexture(useIdx, useNum), false, false, maxAnisoSupported);
                        uploadedBuiltinDecalIdx = useIdx;
                        uploadedBuiltinDecalNum = useNum;
                    }
                    activeDecalTex = builtinDecalTex;
                }
            }
            glUniform1i(carProg.uHasDecal, activeDecalTex != 0 ? 1 : 0);
            glUniform1i(carProg.uDecalPlacement, static_cast<int>(carCust.decalPlacement));
            glUniform1f(carProg.uDecalScale, carCust.decalScale);
            glUniform1i(carProg.uIsCockpitInterior, 0);
            glUniform1i(carProg.uUseInteriorCustom, 0);
            glUniform1i(carProg.uWheelZoneMode, 0);
            glUniform1i(carProg.uGloveStyle, 0);
            glUniform1f(carProg.uShiftLightFrac, -1.0f);
            const Vec3 bMin = inst.model->bodyBounds.valid() ? inst.model->bodyBounds.min : Vec3{-0.9f, 0.0f, -2.1f};
            const Vec3 bMax = inst.model->bodyBounds.valid() ? inst.model->bodyBounds.max : Vec3{0.9f, 1.3f, 2.1f};
            glUniform3f(carProg.uBodyMin, bMin.x, bMin.y, bMin.z);
            glUniform3f(carProg.uBodyMax, bMax.x, bMax.y, bMax.z);
            if (activeDecalTex != 0) {
                glActiveTexture(GL_TEXTURE2);
                glBindTexture(GL_TEXTURE_2D, activeDecalTex);
                glUniform1i(carProg.uDecalTex, 2);
            }

            if (lodIdx < gc.bodyLods.size()) {
                int lastHasTex = -1;
                GLuint lastTex = 0;
                glActiveTexture(GL_TEXTURE0);
                for (const auto& sm : gc.bodyLods[lodIdx]) {
                    if (!sm.vao || sm.indexCount == 0) continue;
                    const GLuint texId = (sm.textureIndex >= 0 &&
                                          static_cast<size_t>(sm.textureIndex) < gc.textures.size())
                                             ? gc.textures[static_cast<size_t>(sm.textureIndex)]
                                             : 0;
                    const int hasTex = (texId != 0) ? 1 : 0;
                    if (hasTex != lastHasTex) {
                        glUniform1i(carProg.uHasTex, hasTex);
                        lastHasTex = hasTex;
                    }
                    if (hasTex && texId != lastTex) {
                        glBindTexture(GL_TEXTURE_2D, texId);
                        lastTex = texId;
                    }
                    glBindVertexArray(sm.vao);
                    glDrawElements(GL_TRIANGLES, sm.indexCount, GL_UNSIGNED_INT, nullptr);
                }
            }

            // 4 Wheels (pre-resolved GLB parts with procedural/stock fallback + batched tires/rims/brakes)
            if (inst.renderWheels && !gc.wheelLods.empty() && !(isPlayerCarInstance && isMirrorPass)) {
                Vec3 rimRgb{0.82f, 0.84f, 0.87f};
                float rimMetallic = 0.55f;
                rimFinishRgbAndMetallic(carCust.rimFinish, rimRgb, rimMetallic);
                const Vec3 calRgb = caliperColorRgb(carCust.caliperColor);
                const Vec3 tireAccentRgb = tireSidewallRgb(carCust.tireSidewallStyle);

                glUniform1i(carProg.uIsPlayerCockpit, 0);
                glUniform1i(carProg.uUseCustomPaint, 0);
                glUniform1i(carProg.uPaintFinish, 1);
                glUniform1i(carProg.uHasDecal, 0);
                glUniform1i(carProg.uHasTex, 0);
                glUniform3f(carProg.uRimRgb, rimRgb.x, rimRgb.y, rimRgb.z);
                glUniform3f(carProg.uCaliperRgb, calRgb.x, calRgb.y, calRgb.z);
                glUniform3f(carProg.uTireAccentRgb, tireAccentRgb.x, tireAccentRgb.y, tireAccentRgb.z);
                glUniform1f(carProg.uRimMetallic, rimMetallic);

                const size_t rimStyleIdx = std::min<size_t>(static_cast<size_t>(carCust.rimStyle), rimGlbMeshes.size() - 1);
                const GpuMesh& rimGlbMesh = rimGlbMeshes[rimStyleIdx];
                const bool hasGlbWheel = (tireSportMesh.vao && tireSportMesh.indexCount > 0 &&
                                          rimGlbMesh.vao && rimGlbMesh.indexCount > 0);
                const bool hasGlbBrake = (brakeAssemblyMesh.vao && brakeAssemblyMesh.indexCount > 0);
                const Mat4 leftFlipY = render_internal::makeRotateAxisAngleMatrix({0.0f, 1.0f, 0.0f}, kPi);

                if (hasGlbWheel) {
                    std::array<Mat4, 4> wheelModels;
                    std::array<Mat4, 4> wheelMvps;
                    for (int w = 0; w < 4; ++w) {
                        const bool isLeft = (w == 0 || w == 2);
                        const float r = std::clamp(inst.model->wheelRadii[static_cast<size_t>(w)], 0.22f, 0.45f);
                        const float wWidth = std::clamp(inst.model->wheelWidths[static_cast<size_t>(w)], 0.14f, 0.38f);
                        Mat4 sc = Mat4::identity();
                        sc.m[0] = wWidth;
                        sc.m[5] = r;
                        sc.m[10] = r;
                        const Mat4 sideRot = isLeft ? leftFlipY : Mat4::identity();
                        wheelModels[w] = Mat4::fromPose(inst.wheelPoses[w]) * sideRot * sc;
                        wheelMvps[w] = vp * wheelModels[w];
                    }

                    // Batch all 4 tires (1 VAO bind)
                    glUniform1i(carProg.uWheelZoneMode, 1);
                    glUniform1f(carProg.uReflectionIntensity, inst.reflectionIntensity * 0.25f);
                    glBindVertexArray(tireSportMesh.vao);
                    for (int w = 0; w < 4; ++w) {
                        glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, wheelMvps[w].m.data());
                        glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, wheelModels[w].m.data());
                        glDrawElements(GL_TRIANGLES, tireSportMesh.indexCount, GL_UNSIGNED_INT, nullptr);
                    }

                    // Batch all 4 rims (1 VAO bind)
                    glUniform1i(carProg.uWheelZoneMode, 2);
                    glUniform1f(carProg.uReflectionIntensity, inst.reflectionIntensity * 0.90f);
                    glBindVertexArray(rimGlbMesh.vao);
                    for (int w = 0; w < 4; ++w) {
                        glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, wheelMvps[w].m.data());
                        glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, wheelModels[w].m.data());
                        glDrawElements(GL_TRIANGLES, rimGlbMesh.indexCount, GL_UNSIGNED_INT, nullptr);
                    }
                } else if (carCust.rimStyle != RimStyle::Stock ||
                           carCust.rimFinish != RimFinish::Silver ||
                           carCust.tireSidewallStyle != TireSidewallStyle::StreetClean) {
                    const uint16_t rimKey = static_cast<uint16_t>(
                        ((static_cast<uint16_t>(carCust.rimStyle) & 0xFu) << 12) |
                        ((static_cast<uint16_t>(carCust.rimFinish) & 0xFu) << 4) |
                        (static_cast<uint16_t>(carCust.tireSidewallStyle) & 0xFu));
                    auto itRim = customRimMeshes.find(rimKey);
                    if (itRim == customRimMeshes.end()) {
                        itRim = customRimMeshes.emplace(
                            rimKey,
                            uploadSubMeshGpu(render_internal::buildCustomRimWheelMesh(
                                carCust.rimStyle, carCust.rimFinish, 0.32f, 0.24f, carCust.tireSidewallStyle))).first;
                    }
                    const GpuMesh& rm = itRim->second;
                    if (rm.vao && rm.indexCount > 0) {
                        glUniform1i(carProg.uWheelZoneMode, 0);
                        glUniform1f(carProg.uReflectionIntensity, inst.reflectionIntensity * 0.85f);
                        glBindVertexArray(rm.vao);
                        for (int w = 0; w < 4; ++w) {
                            const float r = std::clamp(inst.model->wheelRadii[static_cast<size_t>(w)], 0.22f, 0.45f);
                            const float wWidth = std::clamp(inst.model->wheelWidths[static_cast<size_t>(w)], 0.14f, 0.38f);
                            Mat4 sc = Mat4::identity();
                            sc.m[0] = wWidth / 0.24f;
                            sc.m[5] = r / 0.32f;
                            sc.m[10] = r / 0.32f;
                            const Mat4 wModel = Mat4::fromPose(inst.wheelPoses[w]) * sc;
                            const Mat4 wMvp = vp * wModel;
                            glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, wMvp.m.data());
                            glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, wModel.m.data());
                            glDrawElements(GL_TRIANGLES, rm.indexCount, GL_UNSIGNED_INT, nullptr);
                        }
                    }
                } else {
                    const size_t wLod = std::min<size_t>(
                        (dist > 45.0f && gc.wheelLods.size() > 1) ? 1 : 0, gc.wheelLods.size() - 1);
                    const GpuMesh& wm = gc.wheelLods[wLod];
                    if (wm.vao && wm.indexCount > 0) {
                        glUniform1i(carProg.uWheelZoneMode, 0);
                        glUniform1f(carProg.uReflectionIntensity, inst.reflectionIntensity * 0.35f);
                        const bool hasTex = (wm.textureIndex >= 0 &&
                                             static_cast<size_t>(wm.textureIndex) < gc.textures.size() &&
                                             gc.textures[wm.textureIndex] != 0);
                        glUniform1i(carProg.uHasTex, hasTex ? 1 : 0);
                        if (hasTex) {
                            glActiveTexture(GL_TEXTURE0);
                            glBindTexture(GL_TEXTURE_2D, gc.textures[wm.textureIndex]);
                        }
                        glBindVertexArray(wm.vao);
                        for (int w = 0; w < 4; ++w) {
                            const Mat4 wModel = Mat4::fromPose(inst.wheelPoses[w]);
                            const Mat4 wMvp = vp * wModel;
                            glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, wMvp.m.data());
                            glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, wModel.m.data());
                            glDrawElements(GL_TRIANGLES, wm.indexCount, GL_UNSIGNED_INT, nullptr);
                        }
                    }
                }

                // Separate Non-Spinning Brake Assembly (only needed at close range <= 60m)
                if (!isMirrorPass && dist <= 60.0f) {
                    const GpuMesh* brakeMeshPtr = nullptr;
                    bool brakeIsGlb = false;
                    if (hasGlbBrake) {
                        brakeMeshPtr = &brakeAssemblyMesh;
                        brakeIsGlb = true;
                    } else {
                        const uint8_t calKey = static_cast<uint8_t>(carCust.caliperColor);
                        auto itBr = customBrakeMeshes.find(calKey);
                        if (itBr == customBrakeMeshes.end()) {
                            itBr = customBrakeMeshes.emplace(
                                calKey,
                                uploadSubMeshGpu(render_internal::buildBrakeAssemblyMesh(
                                    0.32f, 0.24f, carCust.caliperColor))).first;
                        }
                        if (itBr->second.vao && itBr->second.indexCount > 0) {
                            brakeMeshPtr = &itBr->second;
                        }
                    }
                    if (brakeMeshPtr != nullptr) {
                        glUniform1i(carProg.uHasTex, 0);
                        glUniform1i(carProg.uWheelZoneMode, brakeIsGlb ? 3 : 0);
                        glUniform1f(carProg.uReflectionIntensity, inst.reflectionIntensity * 0.70f);
                        glBindVertexArray(brakeMeshPtr->vao);
                        const Quat bodyInv = inst.bodyPose.orientation.normalized().conjugate();
                        for (int w = 0; w < 4; ++w) {
                            const bool isLeft = (w == 0 || w == 2);
                            float steerYaw = 0.0f;
                            if (w < 2) {
                                const Vec3 localRight = bodyInv.rotate(inst.wheelPoses[w].orientation.rotate({1.0f, 0.0f, 0.0f}));
                                steerYaw = std::atan2(-localRight.z, localRight.x);
                            }
                            const Pose brakePose{
                                inst.bodyPose.orientation * Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, steerYaw),
                                inst.wheelPoses[w].position
                            };
                            const float r = std::clamp(inst.model->wheelRadii[static_cast<size_t>(w)], 0.22f, 0.45f);
                            const float wWidth = std::clamp(inst.model->wheelWidths[static_cast<size_t>(w)], 0.14f, 0.38f);
                            Mat4 sc = Mat4::identity();
                            if (brakeIsGlb) {
                                sc.m[0] = wWidth;
                                sc.m[5] = r;
                                sc.m[10] = r;
                            } else {
                                sc.m[0] = wWidth / 0.24f;
                                sc.m[5] = r / 0.32f;
                                sc.m[10] = r / 0.32f;
                            }
                            const Mat4 sideRot = isLeft ? leftFlipY : Mat4::identity();
                            const Mat4 bModel = Mat4::fromPose(brakePose) * sideRot * sc;
                            const Mat4 bMvp = vp * bModel;
                            glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, bMvp.m.data());
                            glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, bModel.m.data());
                            glDrawElements(GL_TRIANGLES, brakeMeshPtr->indexCount, GL_UNSIGNED_INT, nullptr);
                        }
                    }
                }
                glUniform1i(carProg.uWheelZoneMode, 0);
            }

            if (!isMirrorPass && gc.shadowMesh.vao && gc.shadowMesh.indexCount > 0) {
                const float meshShadowY = inst.model->bodyBounds.valid()
                                              ? (inst.model->bodyBounds.min.y + 0.015f)
                                              : 0.015f;
                const float deltaY = 0.008f - meshShadowY;
                pendingShadows.push_back({&gc.shadowMesh, bodyModel * render_internal::makeTranslateMatrix({0.0f, deltaY, 0.0f})});
            }
        }

        // Batched under-car shadows (single blend/program toggle for all cars)
        if (!pendingShadows.empty()) {
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
            glUseProgram(uiProg.id);
            glUniform1i(uiProg.uHasTex, 0);
            glUniform1i(uiProg.uShowReticle, 0);
            glUniform1i(uiProg.uFlipV, 0);
            glUniform4f(uiProg.uTint, 0.04f, 0.04f, 0.05f, 0.55f);
            GLuint lastShadowVao = 0;
            for (const auto& sh : pendingShadows) {
                const Mat4 shadowMvp = vp * sh.model;
                glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, shadowMvp.m.data());
                if (sh.mesh->vao != lastShadowVao) {
                    glBindVertexArray(sh.mesh->vao);
                    lastShadowVao = sh.mesh->vao;
                }
                glDrawElements(GL_TRIANGLES, sh.mesh->indexCount, GL_UNSIGNED_INT, nullptr);
            }
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }

        // 5. Full Fitted Per-Vehicle GT2 Cockpit, Live Gauges, Mirror, Steering Wheel & 6DoF Gloved Hands
        const Mat4 playerCarMat = Mat4::fromPose(frame.playerCarBodyPose);
        const CarCustomization& intCust = frame.playerCarCustom;
        const CockpitCustomization& cpCust = frame.cockpitCustom;
        bool cockpitPassUniformsReady = false;
        auto drawCarProgMesh = [&](const GpuMesh& mesh,
                                   const Mat4& modelMat,
                                   float refl,
                                   int interiorMode = 0,
                                   float shiftLightFrac = -1.0f) {
            if (!mesh.vao || mesh.indexCount == 0) return;
            const Mat4 mvp = vp * modelMat;
            bindCarPassConstants();
            if (!cockpitPassUniformsReady) {
                cockpitPassUniformsReady = true;
                glUniform1i(carProg.uIsPlayerCockpit, 0);
                glUniform1i(carProg.uUseCustomPaint, 0);
                glUniform1i(carProg.uPaintFinish, 1);
                glUniform1i(carProg.uHasDecal, 0);
                glUniform1i(carProg.uHasTex, 0);
                glUniform1i(carProg.uWheelZoneMode, 0);
                glUniform1i(carProg.uIntDashMat, static_cast<int>(intCust.interiorDashMaterial));
                glUniform3f(carProg.uIntDashRgb, intCust.interiorDashRgb.x, intCust.interiorDashRgb.y, intCust.interiorDashRgb.z);
                glUniform3f(carProg.uIntAccentRgb, intCust.interiorAccentRgb.x, intCust.interiorAccentRgb.y, intCust.interiorAccentRgb.z);
                glUniform3f(carProg.uIntSeatRgb, intCust.interiorSeatRgb.x, intCust.interiorSeatRgb.y, intCust.interiorSeatRgb.z);
                glUniform3f(carProg.uIntCageRgb, intCust.interiorCageRgb.x, intCust.interiorCageRgb.y, intCust.interiorCageRgb.z);
                glUniform1i(carProg.uGloveStyle, static_cast<int>(cpCust.gloveStyle));
            }
            glUniformMatrix4fv(carProg.uMvp, 1, GL_FALSE, mvp.m.data());
            glUniformMatrix4fv(carProg.uModel, 1, GL_FALSE, modelMat.m.data());
            glUniform1f(carProg.uReflectionIntensity, refl);
            glUniform1i(carProg.uIsCockpitInterior, interiorMode);
            glUniform1i(carProg.uUseInteriorCustom, (interiorMode == 1 && intCust.useCustomInterior) ? 1 : 0);
            glUniform1f(carProg.uShiftLightFrac, shiftLightFrac);
            glBindVertexArray(mesh.vao);
            glDrawElements(GL_TRIANGLES, mesh.indexCount, GL_UNSIGNED_INT, nullptr);
        };
        auto drawCockpitMesh = [&](const GpuMesh& mesh, const Mat4& modelMat, float refl, float shiftLightFrac = -1.0f) {
            if (!mesh.vao || mesh.indexCount == 0) return false;
            drawCarProgMesh(mesh, modelMat, refl, 1, shiftLightFrac);
            return true;
        };

        if (!isMirrorPass && frame.showCockpitInterior &&
            frame.cockpitCfg != nullptr && frame.cockpitTelemetry != nullptr) {
            const GpuCockpit& gcp = ensureCockpitUploaded(playerModelPtr, *frame.cockpitCfg, cpCust.rollCageMode);

            // Cockpit interior shell (dashboard, pillars, roof, door cards, console, roll cage)
            drawCarProgMesh(gcp.shell, playerCarMat, 0.25f, 1);

            // Optional FIA Roll Cage GLB overlay when FullFia is forced on a street car
            if (cpCust.rollCageMode == RollCageMode::FullFia && !frame.cockpitCfg->hasRollCage) {
                const Aabb& cb = frame.cockpitCfg->cabinBounds;
                const float cabHalfW = cb.valid() ? 0.5f * (cb.max.x - cb.min.x) : 0.68f;
                const float cabH = cb.valid() ? std::max(0.6f, cb.max.y - cb.min.y) : 1.0f;
                const float cabLen = cb.valid() ? std::max(0.8f, cb.max.z - cb.min.z) : 1.45f;
                Mat4 cageScale = Mat4::identity();
                cageScale.m[0] = cabHalfW / 0.75f;
                cageScale.m[5] = cabH / 1.0f;
                cageScale.m[10] = cabLen / 1.45f;
                drawCockpitMesh(rollCageFiaMesh, playerCarMat * cageScale, 0.55f);
            }

            // Bucket, GT Leather, or Classic Touring seats
            const GpuMesh* seatMesh = &seatBucketMesh;
            switch (cpCust.seatStyle) {
                case SeatStyleOverride::CarbonBucket:
                    seatMesh = &seatBucketMesh;
                    break;
                case SeatStyleOverride::GtLeather:
                    seatMesh = (seatGtLeatherMesh.vao && seatGtLeatherMesh.indexCount > 0) ? &seatGtLeatherMesh : &seatBucketMesh;
                    break;
                case SeatStyleOverride::ClassicTouring:
                    seatMesh = (seatClassicTouringMesh.vao && seatClassicTouringMesh.indexCount > 0)
                                   ? &seatClassicTouringMesh
                                   : ((seatGtLeatherMesh.vao && seatGtLeatherMesh.indexCount > 0) ? &seatGtLeatherMesh : &seatBucketMesh);
                    break;
                case SeatStyleOverride::Auto:
                default:
                    seatMesh = (frame.cockpitCfg->useGtLeatherSeat && seatGtLeatherMesh.vao && seatGtLeatherMesh.indexCount > 0)
                                   ? &seatGtLeatherMesh
                                   : &seatBucketMesh;
                    break;
            }
            if (seatMesh->vao && seatMesh->indexCount > 0) {
                drawCarProgMesh(*seatMesh,
                                playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->driverSeatLocal),
                                0.14f, 1);
                drawCarProgMesh(*seatMesh,
                                playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->passengerSeatLocal),
                                0.14f, 1);
            }

            // Custom Switch Panel
            const size_t swIdx = static_cast<size_t>(cpCust.switchStyle);
            if (swIdx > 0 && swIdx < switchPanelMeshes.size()) {
                drawCockpitMesh(switchPanelMeshes[swIdx],
                                playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->switchPanelLocal),
                                0.35f);
            }

            // Shifter (custom base & knob override + live lever articulation)
            const Mat4 shifterBaseMat = playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->shifterLocal);
            const Mat4 shifterLeverMat =
                shifterBaseMat *
                render_internal::makeRotateAxisAngleMatrix({1.0f, 0.0f, 0.0f}, frame.shifterState.leverPitchRad) *
                render_internal::makeRotateAxisAngleMatrix({0.0f, 0.0f, 1.0f}, frame.shifterState.leverRollRad);
            const float shRefl = (frame.shifterState.nearKnob || frame.shifterState.grabbed) ? 0.65f : 0.38f;
            const size_t knobIdx = static_cast<size_t>(cpCust.shiftKnobStyle);
            const bool drewCustomKnob = (knobIdx > 0 && knobIdx < shiftKnobMeshes.size() &&
                                         drawCockpitMesh(shiftKnobMeshes[knobIdx], shifterLeverMat, shRefl));
            if (!drewCustomKnob || cpCust.shifterStyle != ShifterBaseStyle::Auto) {
                const GpuMesh* baseMesh = nullptr;
                switch (cpCust.shifterStyle) {
                    case ShifterBaseStyle::SportBoot:
                        baseMesh = &shifterSportMesh;
                        break;
                    case ShifterBaseStyle::ChromeGated:
                        baseMesh = &shifterGatedMesh;
                        break;
                    case ShifterBaseStyle::WrcSequential:
                        baseMesh = &shifterRallySeqMesh;
                        break;
                    case ShifterBaseStyle::ExposedBillet:
                        baseMesh = &shifterExposedBilletMesh;
                        break;
                    case ShifterBaseStyle::Auto:
                    default:
                        baseMesh = (frame.cockpitCfg->hasSequentialShifter && shifterRallySeqMesh.vao)
                                       ? &shifterRallySeqMesh
                                       : ((frame.cockpitCfg->hasGatedShifter && shifterGatedMesh.vao)
                                              ? &shifterGatedMesh
                                              : &shifterSportMesh);
                        break;
                }
                if (baseMesh != nullptr && baseMesh->vao && baseMesh->indexCount > 0) {
                    drawCarProgMesh(*baseMesh, drewCustomKnob ? shifterBaseMat : shifterLeverMat, shRefl, 1);
                }
            }

            // Swinging Rearview Mirror Charm (pendulum physics)
            if (cpCust.mirrorCharm != MirrorCharmStyle::None) {
                const size_t charmIdx = static_cast<size_t>(
                    std::clamp(static_cast<int>(cpCust.mirrorCharm) - 1, 0, 15));
                const Mat4 charmMat =
                    playerCarMat *
                    render_internal::makeTranslateMatrix(frame.cockpitCfg->mirrorCharmAnchorLocal) *
                    render_internal::makeRotateAxisAngleMatrix({1.0f, 0.0f, 0.0f}, frame.cockpitTelemetry->charmSwingPitchRad) *
                    render_internal::makeRotateAxisAngleMatrix({0.0f, 0.0f, 1.0f}, frame.cockpitTelemetry->charmSwingRollRad);
                drawCockpitMesh(charmMeshes[charmIdx], charmMat, 0.45f);
            }

            // Dash Add-Ons (Triple Gauge Pod, Lap Timer, Shift-Light Bar, Dash Trophy)
            if (cpCust.accTripleGaugePod) {
                drawCockpitMesh(addonTriplePodMesh,
                                playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->dashPodLocal),
                                0.35f);
            }
            if (cpCust.accLapTimer) {
                drawCockpitMesh(addonLapTimerMesh,
                                playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->lapTimerLocal),
                                0.35f);
            }
            if (cpCust.accShiftLightBar || (frame.cockpitTelemetry && frame.cockpitTelemetry->manualTransmission)) {
                const float redline = std::max(1000.0f, frame.cockpitTelemetry->redlineRpm);
                const float slFrac = std::clamp(frame.cockpitTelemetry->rpm / redline, 0.0f, 1.15f);
                drawCockpitMesh(addonShiftLightMesh,
                                playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->shiftLightLocal),
                                0.35f,
                                slFrac);
            }
            if (cpCust.accDashTrophy) {
                drawCockpitMesh(addonDashTrophyMesh,
                                playerCarMat * render_internal::makeTranslateMatrix(frame.cockpitCfg->dashTrophyLocal),
                                0.75f);
            }

            // Animated throttle & brake pedals
            const Vec3 pedBase = frame.cockpitCfg->pedalPivotLocal;
            drawCarProgMesh(gcp.throttlePedal,
                            playerCarMat *
                                render_internal::makeTranslateMatrix(pedBase + Vec3{0.06f, 0.0f, 0.0f}) *
                                render_internal::makeRotateAxisAngleMatrix(
                                    {1.0f, 0.0f, 0.0f}, -std::clamp(frame.cockpitTelemetry->throttle, 0.0f, 1.0f) * 0.35f),
                            0.35f, 1);
            drawCarProgMesh(gcp.brakePedal,
                            playerCarMat *
                                render_internal::makeTranslateMatrix(pedBase + Vec3{-0.03f, 0.0f, 0.0f}) *
                                render_internal::makeRotateAxisAngleMatrix(
                                    {1.0f, 0.0f, 0.0f}, -std::clamp(frame.cockpitTelemetry->brake, 0.0f, 1.0f) * 0.28f),
                            0.25f, 1);

            // Live recessed instrument cluster (~20 Hz upload, Left Eye only, flipVertical=false + uFlipV=1)
            if (isLeftEye) {
                const auto nowCl = std::chrono::steady_clock::now();
                if (clusterTex == 0 ||
                    std::chrono::duration_cast<std::chrono::milliseconds>(nowCl - lastClusterUpload).count() >= 50) {
                    render_internal::buildDigitalClusterTextureInto(*frame.cockpitTelemetry, clusterStagingTex, false);
                    if (clusterTex == 0) {
                        clusterTex = uploadTextureGpu(clusterStagingTex, false, false, maxAnisoSupported);
                    } else {
                        updateTextureGpu(clusterTex, clusterStagingTex);
                    }
                    lastClusterUpload = nowCl;
                }
            }
            auto drawScreenQuad = [&](const GpuMesh& quad, GLuint texId, int flipV) {
                if (!quad.vao || quad.indexCount == 0 || texId == 0) return;
                const Mat4 mvp = vp * playerCarMat;
                glUseProgram(uiProg.id);
                glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, mvp.m.data());
                glUniform1i(uiProg.uHasTex, 1);
                glUniform1i(uiProg.uShowReticle, 0);
                glUniform1i(uiProg.uFlipV, flipV);
                glUniform4f(uiProg.uTint, 1.0f, 1.0f, 1.0f, 1.0f);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, texId);
                glUniform1i(uiProg.uTex, 0);
                glBindVertexArray(quad.vao);
                glDrawElements(GL_TRIANGLES, quad.indexCount, GL_UNSIGNED_INT, nullptr);
            };
            drawScreenQuad(gcp.clusterScreen, clusterTex, 1);
            drawScreenQuad(gcp.mirrorScreen, mirrorColorTex, 0);
        }

        if (!isMirrorPass && frame.showSteeringWheel &&
            frame.cockpitCfg != nullptr && frame.cockpitTelemetry != nullptr) {
            const Mat4 wheelModel =
                playerCarMat *
                render_internal::makeTranslateMatrix(frame.cockpitCfg->steeringWheelHubLocal) *
                render_internal::makeRotateAxisAngleMatrix({1.0f, 0.0f, 0.0f}, frame.cockpitCfg->steeringWheelTiltRad) *
                render_internal::makeRotateAxisAngleMatrix({0.0f, 0.0f, 1.0f}, -frame.cockpitTelemetry->steeringWheelAngleRad);
            const int wheelChoice = (intCust.steeringWheelStyle != SteeringWheelStyle::Auto)
                                        ? (static_cast<int>(intCust.steeringWheelStyle) - 1)
                                        : cockpitWheelArchetypeIndex(frame.cockpitCfg->archetype);
            const size_t archIdx = static_cast<size_t>(
                std::clamp(wheelChoice, 0, static_cast<int>(archetypeWheels.size()) - 1));
            const GpuMesh& wheelMesh = (archetypeWheels[archIdx].vao && archetypeWheels[archIdx].indexCount > 0)
                                           ? archetypeWheels[archIdx]
                                           : gt2SteeringWheel;
            drawCarProgMesh(wheelMesh, wheelModel, 0.45f, 1);

            if ((frame.cockpitTelemetry->wheelHighlighted || frame.cockpitTelemetry->wheelGrabbed) &&
                gt2WheelHighlight.vao && gt2WheelHighlight.indexCount > 0) {
                const Mat4 wheelMvp = vp * wheelModel;
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glDepthMask(GL_FALSE);
                glDisable(GL_CULL_FACE);
                glUseProgram(uiProg.id);
                glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, wheelMvp.m.data());
                glUniform1i(uiProg.uHasTex, 0);
                glUniform1i(uiProg.uShowReticle, 0);
                glUniform1i(uiProg.uFlipV, 0);
                if (frame.cockpitTelemetry->wheelGrabbed) {
                    glUniform4f(uiProg.uTint, 1.0f, 0.80f, 0.22f, 0.72f);
                } else {
                    glUniform4f(uiProg.uTint, 0.30f, 0.92f, 1.0f, 0.48f);
                }
                glBindVertexArray(gt2WheelHighlight.vao);
                glDrawElements(GL_TRIANGLES, gt2WheelHighlight.indexCount, GL_UNSIGNED_INT, nullptr);
                glEnable(GL_CULL_FACE);
                glDepthMask(GL_TRUE);
                glDisable(GL_BLEND);
            }

            // 6DoF Gloved Hands (snapped on wheel rim when grabbing or thumbstick driving; 6DoF open hand when reaching)
            if (frame.showDriverHands) {
                const float R = frame.cockpitCfg->steeringWheelRadius;
                const VirtualWheelState& ws = frame.wheelState;
                auto renderHand = [&](bool isLeft, bool grabbed, bool handActive,
                                      const Vec3& handPosLocal, const Pose& handPoseLocal, float grabRelAngle) {
                    const GpuMesh& gripM = isLeft ? gloveLeftGrip : gloveRightGrip;
                    const GpuMesh& openM = isLeft ? gloveLeftOpen : gloveRightOpen;
                    const float distToHub = (handPosLocal - frame.cockpitCfg->steeringWheelHubLocal).length();
                    if (grabbed) {
                        const float rimAng = isLeft ? -(grabRelAngle + kPi * 0.5f) : -(grabRelAngle - kPi * 0.5f);
                        const Mat4 handM =
                            wheelModel *
                            render_internal::makeRotateAxisAngleMatrix({0.0f, 0.0f, 1.0f}, rimAng) *
                            render_internal::makeTranslateMatrix({isLeft ? -R : R, 0.0f, 0.0f});
                        drawCarProgMesh(gripM, handM, 0.16f, 2);
                    } else if (handActive && distToHub < 0.48f && openM.vao && openM.indexCount > 0) {
                        const Mat4 handM =
                            playerCarMat *
                            Mat4::fromPose(handPoseLocal) *
                            render_internal::makeTranslateMatrix({isLeft ? 0.02f : -0.02f, 0.0f, 0.03f});
                        drawCarProgMesh(openM, handM, 0.16f, 2);
                    } else {
                        // Resting naturally at 9 o'clock / 3 o'clock on the steering wheel rim
                        const Mat4 handM =
                            wheelModel *
                            render_internal::makeTranslateMatrix({isLeft ? -R : R, 0.0f, 0.0f});
                        drawCarProgMesh(gripM, handM, 0.16f, 2);
                    }
                };
                renderHand(true, ws.leftGrabbed, ws.leftHandActive, ws.leftHandCarLocal, ws.leftHandPoseCarLocal, ws.leftGrabRelAngle);
                renderHand(false, ws.rightGrabbed, ws.rightHandActive, ws.rightHandCarLocal, ws.rightHandPoseCarLocal, ws.rightGrabRelAngle);
            }
        }
    }

    void renderMenuUi(const Mat4& proj, const Mat4& view, const VrMenuPanelState& menu, bool highlightCarRay, bool isLeftEye) {
        if (!menu.visible) {
            return;
        }
        if (!menuPanelMesh.vao ||
            std::abs(menuRadius - menu.panelRadiusMeters) > 1e-3f ||
            std::abs(menuWidth - menu.panelWidthMeters) > 1e-3f ||
            std::abs(menuHeight - menu.panelHeightMeters) > 1e-3f) {
            menuPanelMesh.destroy();
            menuPanelMesh = uploadSubMeshGpu(render_internal::buildCurvedPanelMesh(
                menu.panelRadiusMeters, menu.panelWidthMeters, menu.panelHeightMeters));
            menuRadius = menu.panelRadiusMeters;
            menuWidth = menu.panelWidthMeters;
            menuHeight = menu.panelHeightMeters;
        }

        // Only rebuild & upload menu texture on Left Eye when content/focus changes (0 vertical flips, persistent staging)
        if (isLeftEye || !menuTextureValid || menuTextures[activeMenuTex] == 0) {
            const uint64_t newHash = computeMenuStateHash(menu);
            if (!menuTextureValid || menuTextures[activeMenuTex] == 0 || newHash != menuStateHash) {
                render_internal::buildMenuPanelTextureInto(menu, menuStagingTex, false);
                if (menuTextures[activeMenuTex] != 0) {
                    activeMenuTex ^= 1;
                }
                if (menuTextures[activeMenuTex] == 0) {
                    menuTextures[activeMenuTex] = uploadTextureGpu(menuStagingTex, false, true, maxAnisoSupported);
                } else {
                    updateTextureGpu(menuTextures[activeMenuTex], menuStagingTex);
                    glBindTexture(GL_TEXTURE_2D, menuTextures[activeMenuTex]);
                    glGenerateMipmap(GL_TEXTURE_2D);
                    glBindTexture(GL_TEXTURE_2D, 0);
                }
                menuStateHash = newHash;
                menuTextureValid = (menuTextures[activeMenuTex] != 0);
            }
        }

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_CULL_FACE);

        const Mat4 vp = proj * view;
        const Mat4 panelModel = Mat4::fromPose(menu.panelPose);
        const Mat4 panelMvp = vp * panelModel;

        glUseProgram(uiProg.id);
        glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, panelMvp.m.data());
        glUniform1i(uiProg.uHasTex, 1);
        glUniform1i(uiProg.uFlipV, 1);
        glUniform4f(uiProg.uTint, 1.0f, 1.0f, 1.0f, 1.0f);
        glUniform2f(uiProg.uReticleUv, menu.hitPanelUv.x, menu.hitPanelUv.y);
        glUniform1i(uiProg.uShowReticle, (menu.hasPointerRay && menu.hitPanel) ? 1 : 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, menuTextures[activeMenuTex]);
        glUniform1i(uiProg.uTex, 0);
        if (menuPanelMesh.vao && menuPanelMesh.indexCount > 0) {
            glBindVertexArray(menuPanelMesh.vao);
            glDrawElements(GL_TRIANGLES, menuPanelMesh.indexCount, GL_UNSIGNED_INT, nullptr);
        }

        // Controller laser pointer ray
        if (menu.hasPointerRay && laserBeam.vao && laserBeam.indexCount > 0) {
            const Vec3 fwd = menu.rayDir.normalized();
            Vec3 up{0.0f, 1.0f, 0.0f};
            if (std::abs(fwd.dot(up)) > 0.95f) {
                up = {1.0f, 0.0f, 0.0f};
            }
            const Vec3 right = fwd.cross(up).normalized();
            const Vec3 trueUp = right.cross(fwd).normalized();
            const float rayLen = menu.hitPanel
                                     ? std::max(0.5f, (menu.panelPose.position - menu.rayOrigin).length() + menu.panelRadiusMeters)
                                     : 2.5f;

            Mat4 rayModel = Mat4::identity();
            rayModel.m[0] = right.x;  rayModel.m[1] = right.y;  rayModel.m[2] = right.z;
            rayModel.m[4] = trueUp.x; rayModel.m[5] = trueUp.y; rayModel.m[6] = trueUp.z;
            rayModel.m[8] = -fwd.x * rayLen; rayModel.m[9] = -fwd.y * rayLen; rayModel.m[10] = -fwd.z * rayLen;
            rayModel.m[12] = menu.rayOrigin.x;
            rayModel.m[13] = menu.rayOrigin.y;
            rayModel.m[14] = menu.rayOrigin.z;

            const Mat4 rayMvp = vp * rayModel;
            glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, rayMvp.m.data());
            glUniform1i(uiProg.uHasTex, 0);
            glUniform1i(uiProg.uShowReticle, 0);
            glUniform1i(uiProg.uFlipV, 0);
            if (menu.hitPanel) {
                glUniform4f(uiProg.uTint, 0.30f, 0.92f, 1.0f, 0.90f);
            } else if (highlightCarRay) {
                glUniform4f(uiProg.uTint, 1.0f, 0.80f, 0.22f, 0.92f);
            } else {
                glUniform4f(uiProg.uTint, 0.65f, 0.78f, 0.95f, 0.55f);
            }
            glBindVertexArray(laserBeam.vao);
            glDrawElements(GL_TRIANGLES, laserBeam.indexCount, GL_UNSIGNED_INT, nullptr);
        }

        glEnable(GL_CULL_FACE);
        glDisable(GL_BLEND);
    }

    void renderHudOverlays(const Mat4& proj, const Mat4& view, const RenderFrameInput& frame, bool isLeftEye) {
        if (!flareQuad.vao || flareQuad.indexCount == 0 || frame.cockpitCfg == nullptr) {
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        int countdownStage = -1;
        if (frame.countdownSec > 0.0f) {
            countdownStage = std::clamp(static_cast<int>(std::ceil(frame.countdownSec)), 1, 3);
            sawCountdown = true;
            goBannerEnd = now + std::chrono::milliseconds(900);
        } else if (sawCountdown) {
            if (now < goBannerEnd) {
                countdownStage = 0;  // "GO!"
            } else {
                sawCountdown = false;
            }
        }

        const bool drawHint = frame.showControlsHintOverlay && (frame.controlsHintAlpha > 0.01f);
        const bool drawRacePods =
            frame.showRaceHud && (frame.cockpitTelemetry != nullptr) && (frame.menuPanel == nullptr);
        if (countdownStage < 0 && !drawHint && !drawRacePods) {
            return;
        }

        const Mat4 vp = proj * view;
        const Mat4 carModel = Mat4::fromPose(frame.playerCarBodyPose);
        const float eyeX = frame.cockpitCfg->driverEyeLocal.x;
        const float eyeY = frame.cockpitCfg->driverEyeLocal.y;
        const float eyeZ = frame.cockpitCfg->driverEyeLocal.z;

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glUseProgram(uiProg.id);
        glUniform1i(uiProg.uHasTex, 1);
        glUniform1i(uiProg.uShowReticle, 0);
        glUniform1i(uiProg.uTex, 0);
        glBindVertexArray(flareQuad.vao);

        auto drawHudPanel = [&](GLuint texId, const Vec3& localPos, float yawRad, float pitchRad, float w, float h,
                                float alpha, int flipV) {
            if (!texId) return;
            Mat4 scale = Mat4::identity();
            scale.m[0] = w;
            scale.m[5] = h;
            const Mat4 local = render_internal::makeTranslateMatrix(localPos) *
                               render_internal::makeRotateAxisAngleMatrix({0.0f, 1.0f, 0.0f}, yawRad) *
                               render_internal::makeRotateAxisAngleMatrix({1.0f, 0.0f, 0.0f}, pitchRad) *
                               scale;
            const Mat4 mvp = vp * (carModel * local);
            glUniformMatrix4fv(uiProg.uMvp, 1, GL_FALSE, mvp.m.data());
            glUniform1i(uiProg.uFlipV, flipV);
            glUniform4f(uiProg.uTint, 1.0f, 1.0f, 1.0f, std::clamp(alpha, 0.0f, 1.0f));
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, texId);
            glDrawElements(GL_TRIANGLES, flareQuad.indexCount, GL_UNSIGNED_INT, nullptr);
        };

        if (drawRacePods) {
            const bool needFirstUpload = (timingHudTex == 0 || minimapHudTex == 0 ||
                                          (!frame.showCockpitInterior && dashHudTex == 0) ||
                                          lastRaceHudUpload.time_since_epoch().count() == 0);
            if (isLeftEye || needFirstUpload) {
                if (needFirstUpload) {
                    render_internal::buildRaceTimingHudTextureInto(*frame.cockpitTelemetry, timingHudStagingTex, false);
                    if (timingHudTex == 0) timingHudTex = uploadTextureGpu(timingHudStagingTex, false, false, maxAnisoSupported);
                    else updateTextureGpu(timingHudTex, timingHudStagingTex);

                    render_internal::compositeTrackMinimapTextureInto(minimapBase, frame.minimapCars, minimapHudStagingTex, false);
                    if (minimapHudTex == 0) minimapHudTex = uploadTextureGpu(minimapHudStagingTex, false, false, maxAnisoSupported);
                    else updateTextureGpu(minimapHudTex, minimapHudStagingTex);

                    if (!frame.showCockpitInterior) {
                        render_internal::buildDashTelemetryHudTextureInto(*frame.cockpitTelemetry, dashHudStagingTex, false);
                        if (dashHudTex == 0) dashHudTex = uploadTextureGpu(dashHudStagingTex, false, false, maxAnisoSupported);
                        else updateTextureGpu(dashHudTex, dashHudStagingTex);
                    }
                    lastRaceHudUpload = now;
                } else {
                    const auto elapsedMs =
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - lastRaceHudUpload).count();
                    if (elapsedMs >= 33) {
                        // Stagger at most 1 HUD pod texture rebuild+upload per stereo frame
                        const uint32_t podCount = frame.showCockpitInterior ? 2u : 3u;
                        const uint32_t pod = hudPodRoundRobin % podCount;
                        hudPodRoundRobin = (hudPodRoundRobin + 1u) % podCount;
                        if (pod == 0u) {
                            render_internal::buildRaceTimingHudTextureInto(*frame.cockpitTelemetry, timingHudStagingTex, false);
                            updateTextureGpu(timingHudTex, timingHudStagingTex);
                        } else if (pod == 1u) {
                            render_internal::compositeTrackMinimapTextureInto(minimapBase, frame.minimapCars, minimapHudStagingTex, false);
                            updateTextureGpu(minimapHudTex, minimapHudStagingTex);
                        } else {
                            render_internal::buildDashTelemetryHudTextureInto(*frame.cockpitTelemetry, dashHudStagingTex, false);
                            updateTextureGpu(dashHudTex, dashHudStagingTex);
                        }
                        lastRaceHudUpload = now;
                    }
                }
            }

            // 1. Top-left windshield Timing / Position / Lap Pod
            drawHudPanel(timingHudTex, {eyeX - 0.34f, eyeY + 0.17f, eyeZ - 1.16f}, 0.20f, -0.06f, 0.40f, 0.125f, 0.94f, 1);
            // 2. Lower-right dash/windshield Course Minimap Pod
            drawHudPanel(minimapHudTex, {eyeX + 0.43f, eyeY - 0.11f, eyeZ - 1.10f}, -0.24f, 0.06f, 0.24f, 0.24f, 0.92f, 1);
            // 3. Dash-top digital Speed / Gear / RPM / GAS+BRK strip (only outside Cockpit view, where real gauges live)
            if (!frame.showCockpitInterior) {
                drawHudPanel(dashHudTex, {eyeX, eyeY - 0.19f, eyeZ - 1.06f}, 0.0f, 0.12f, 0.36f, 0.090f, 0.94f, 1);
            }
        }

        if (countdownStage >= 0) {
            if (countdownStage != cachedCountdownStage || countdownTex == 0) {
                const auto hudTex = render_internal::buildCountdownHudTexture(countdownStage);
                if (countdownTex == 0) {
                    countdownTex = uploadTextureGpu(hudTex, false, false, maxAnisoSupported);
                } else {
                    updateTextureGpu(countdownTex, hudTex);
                }
                cachedCountdownStage = countdownStage;
            }
            drawHudPanel(countdownTex, {eyeX, eyeY + 0.14f, eyeZ - 2.55f}, 0.0f, 0.0f, 1.06f, 0.40f, 1.0f, 0);
        }

        if (drawHint) {
            if (controlsHintTex == 0) {
                controlsHintTex = uploadTextureGpu(render_internal::buildControlsHintHudTexture(), false, false, maxAnisoSupported);
            }
            drawHudPanel(controlsHintTex, {eyeX, eyeY - 0.16f, eyeZ - 1.75f}, 0.0f, 0.0f, 1.18f, 0.105f,
                         frame.controlsHintAlpha, 0);
        }

        glEnable(GL_CULL_FACE);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
    }

    void renderComfortVignette(float intensity) {
        if (intensity <= 0.002f || !vignetteProg.id || !emptyVao) {
            return;
        }
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        glUseProgram(vignetteProg.id);
        glUniform1f(vignetteProg.uIntensity, intensity);
        glBindVertexArray(emptyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);

        glDisable(GL_BLEND);
        glEnable(GL_CULL_FACE);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
    }
};

VrRenderer::VrRenderer() : impl_(std::make_unique<Impl>()) {}
VrRenderer::~VrRenderer() {
    shutdown();
}
VrRenderer::VrRenderer(VrRenderer&&) noexcept = default;
VrRenderer& VrRenderer::operator=(VrRenderer&&) noexcept = default;

bool VrRenderer::initialize(int mirrorWidth, int mirrorHeight) {
    shutdown();
    impl_->mirrorWidth = std::max(64, mirrorWidth);
    impl_->mirrorHeight = std::max(64, mirrorHeight);

    impl_->worldProg.resolve(linkProgram(kWorldVs, kWorldFs));
    impl_->carProg.resolve(linkProgram(kCarVs, kCarFs));
    impl_->skyProg.resolve(linkProgram(kSkyVs, kSkyFs));
    impl_->uiProg.resolve(linkProgram(kUiVs, kUiFs));
    impl_->vignetteProg.resolve(linkProgram(kVignetteVs, kVignetteFs));

    if (!impl_->worldProg.id || !impl_->carProg.id ||
        !impl_->skyProg.id || !impl_->uiProg.id || !impl_->vignetteProg.id) {
        shutdown();
        return false;
    }

    const char* exts = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    impl_->maxAnisoSupported = 1.0f;
    if (exts != nullptr && std::strstr(exts, "GL_EXT_texture_filter_anisotropic") != nullptr) {
        constexpr GLenum kMaxAnisoParam = 0x84FFu;  // GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
        GLfloat maxAniso = 1.0f;
        glGetFloatv(kMaxAnisoParam, &maxAniso);
        impl_->maxAnisoSupported = std::max(1.0f, maxAniso);
    }

    glGenVertexArrays(1, &impl_->emptyVao);
    impl_->skySphere = uploadSubMeshGpu(buildSkyDomeSphere());
    impl_->flareQuad = uploadSubMeshGpu(buildFlareUnitQuad());
    impl_->laserBeam = uploadSubMeshGpu(buildLaserBeamCylinder());
    impl_->gt2SteeringWheel = uploadSubMeshGpu(render_internal::buildGt2SteeringWheelMesh(0.165f));
    impl_->gt2WheelHighlight = uploadSubMeshGpu(render_internal::buildGt2WheelHighlightRingMesh(0.165f));
    impl_->horizonGround = uploadSubMeshGpu(render_internal::buildHorizonGroundMesh());
    impl_->showroomFloor = uploadSubMeshGpu(render_internal::buildShowroomStudioFloorMesh());
    impl_->showroomTurntable = uploadSubMeshGpu(render_internal::buildShowroomTurntableMesh());
    impl_->showroomTurntableRing = uploadSubMeshGpu(render_internal::buildShowroomTurntableHighlightMesh());
    impl_->controlsHintTex = uploadTextureGpu(
        render_internal::buildControlsHintHudTexture(), false, false, impl_->maxAnisoSupported);

    // Pre-allocate dynamic HUD and double-buffered menu textures to avoid first-frame allocation stalls
    impl_->clusterTex = allocateDynamicTextureGpu(512, 256);
    impl_->timingHudTex = allocateDynamicTextureGpu(512, 160);
    impl_->minimapHudTex = allocateDynamicTextureGpu(256, 256);
    impl_->dashHudTex = allocateDynamicTextureGpu(512, 128);
    impl_->menuTextures[0] = allocateDynamicTextureGpu(1536, 1024);
    impl_->menuTextures[1] = allocateDynamicTextureGpu(1536, 1024);
    for (int i = 0; i < 2; ++i) {
        if (impl_->menuTextures[i] != 0) {
            glBindTexture(GL_TEXTURE_2D, impl_->menuTextures[i]);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            if (impl_->maxAnisoSupported >= 2.0f) {
                constexpr GLenum kAnisoParam = 0x84FEu;
                glTexParameterf(GL_TEXTURE_2D, kAnisoParam,
                                std::min(4.0f, impl_->maxAnisoSupported));
            }
            glGenerateMipmap(GL_TEXTURE_2D);
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);

    auto loadCockpitGlb = [&](const char* relPath, GpuMesh& dst) {
        SubMesh sm{};
        if (render_internal::loadGlbAsset(relPath, sm)) {
            dst = uploadSubMeshGpu(sm);
        } else {
            TURISMO_LOGE("Failed to load cockpit GLB: %s", relPath);
        }
    };
    loadCockpitGlb("cockpit/wheel_jdm_sport.glb", impl_->archetypeWheels[0]);
    loadCockpitGlb("cockpit/wheel_euro_gt.glb", impl_->archetypeWheels[1]);
    loadCockpitGlb("cockpit/wheel_muscle_classic.glb", impl_->archetypeWheels[2]);
    loadCockpitGlb("cockpit/wheel_rally_wrc.glb", impl_->archetypeWheels[3]);
    loadCockpitGlb("cockpit/wheel_race_lm.glb", impl_->archetypeWheels[4]);
    loadCockpitGlb("cockpit/wheel_gt2_yoke.glb", impl_->archetypeWheels[5]);
    loadCockpitGlb("cockpit/glove_left_grip.glb", impl_->gloveLeftGrip);
    loadCockpitGlb("cockpit/glove_right_grip.glb", impl_->gloveRightGrip);
    loadCockpitGlb("cockpit/glove_left_open.glb", impl_->gloveLeftOpen);
    loadCockpitGlb("cockpit/glove_right_open.glb", impl_->gloveRightOpen);
    loadCockpitGlb("cockpit/seat_bucket.glb", impl_->seatBucketMesh);
    loadCockpitGlb("cockpit/seat_gt_leather.glb", impl_->seatGtLeatherMesh);
    loadCockpitGlb("cockpit/seat_classic_touring.glb", impl_->seatClassicTouringMesh);
    loadCockpitGlb("cockpit/shifter_sport.glb", impl_->shifterSportMesh);
    loadCockpitGlb("cockpit/shifter_gated.glb", impl_->shifterGatedMesh);
    loadCockpitGlb("cockpit/shifter_rally_seq.glb", impl_->shifterRallySeqMesh);

    {
        std::unordered_map<std::string, SubMesh> wheelPartsRaw;
        if (render_internal::loadGlbNamedMeshesAsset("cockpit/gt2_wheels.glb", wheelPartsRaw)) {
            auto movePart = [&](const char* key, GpuMesh& dst) {
                auto it = wheelPartsRaw.find(key);
                if (it != wheelPartsRaw.end()) {
                    dst = uploadSubMeshGpu(it->second);
                }
            };
            movePart("tire_sport", impl_->tireSportMesh);
            movePart("brake_assembly", impl_->brakeAssemblyMesh);
            for (size_t i = 0; i < impl_->rimGlbMeshes.size(); ++i) {
                movePart(rimStyleGlbKey(static_cast<RimStyle>(i)), impl_->rimGlbMeshes[i]);
            }
            TURISMO_LOGI("Loaded %zu named meshes from cockpit/gt2_wheels.glb", wheelPartsRaw.size());
        } else {
            TURISMO_LOGE("Failed to load named GLB: cockpit/gt2_wheels.glb");
        }
    }
    {
        std::unordered_map<std::string, SubMesh> cockpitPartsRaw;
        if (render_internal::loadGlbNamedMeshesAsset("cockpit/gt2_cockpit_parts.glb", cockpitPartsRaw)) {
            auto movePart = [&](const char* key, GpuMesh& dst) {
                if (key == nullptr) return;
                auto it = cockpitPartsRaw.find(key);
                if (it != cockpitPartsRaw.end()) {
                    dst = uploadSubMeshGpu(it->second);
                }
            };
            movePart("roll_cage_fia", impl_->rollCageFiaMesh);
            for (size_t i = 1; i < impl_->switchPanelMeshes.size(); ++i) {
                movePart(switchPanelGlbKey(static_cast<SwitchPanelStyle>(i)), impl_->switchPanelMeshes[i]);
            }
            for (size_t i = 1; i < 6 && i < impl_->shiftKnobMeshes.size(); ++i) {
                movePart(shiftKnobGlbKey(static_cast<ShiftKnobStyle>(i)), impl_->shiftKnobMeshes[i]);
            }
            for (size_t i = 0; i < impl_->charmMeshes.size(); ++i) {
                char charmKey[24];
                std::snprintf(charmKey, sizeof(charmKey), "charm_%02zu", i + 1);
                movePart(charmKey, impl_->charmMeshes[i]);
            }
            movePart("addon_triple_gauge_pod", impl_->addonTriplePodMesh);
            movePart("addon_lap_timer", impl_->addonLapTimerMesh);
            movePart("addon_shift_light_bar", impl_->addonShiftLightMesh);
            movePart("addon_dash_trophy", impl_->addonDashTrophyMesh);
            TURISMO_LOGI("Loaded %zu named meshes from cockpit/gt2_cockpit_parts.glb", cockpitPartsRaw.size());
        } else {
            TURISMO_LOGE("Failed to load named GLB: cockpit/gt2_cockpit_parts.glb");
        }
    }

    // Procedural custom shifter base (Exposed Billet) & extra custom knobs (BilletPistolGrip, CarbonBall, JdmKatana)
    {
        auto addBox = [](SubMesh& sm, const Vec3& mn, const Vec3& mx, ColorRgba8 col, float env) {
            const Vec3 p[8] = {
                {mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, {mn.x, mx.y, mn.z},
                {mn.x, mn.y, mx.z}, {mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}
            };
            const int faces[6][4] = {
                {0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}
            };
            const Vec3 norms[6] = {
                {0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}
            };
            for (int f = 0; f < 6; ++f) {
                const uint32_t base = static_cast<uint32_t>(sm.vertices.size());
                for (int k = 0; k < 4; ++k) {
                    Vertex v{};
                    v.pos = p[faces[f][k]];
                    v.normal = norms[f];
                    v.color = col;
                    v.envWeight = env;
                    sm.vertices.push_back(v);
                }
                sm.indices.push_back(base + 0);
                sm.indices.push_back(base + 1);
                sm.indices.push_back(base + 2);
                sm.indices.push_back(base + 0);
                sm.indices.push_back(base + 2);
                sm.indices.push_back(base + 3);
            }
        };

        SubMesh billetBase{};
        addBox(billetBase, {-0.055f, 0.0f, -0.065f}, {0.055f, 0.018f, 0.065f}, {168, 174, 184, 255}, 0.65f);
        addBox(billetBase, {-0.036f, 0.018f, -0.042f}, {0.036f, 0.042f, 0.042f}, {44, 48, 56, 255}, 0.35f);
        addBox(billetBase, {-0.008f, 0.040f, -0.008f}, {0.008f, 0.140f, 0.008f}, {204, 210, 220, 255}, 0.72f);
        addBox(billetBase, {-0.019f, 0.135f, -0.019f}, {0.019f, 0.175f, 0.019f}, {224, 52, 46, 255}, 0.45f);
        impl_->shifterExposedBilletMesh = uploadSubMeshGpu(billetBase);

        // 6: BilletPistolGrip
        SubMesh pistol{};
        addBox(pistol, {-0.007f, 0.020f, -0.007f}, {0.007f, 0.115f, 0.007f}, {188, 194, 204, 255}, 0.68f);
        addBox(pistol, {-0.016f, 0.115f, -0.024f}, {0.016f, 0.185f, 0.026f}, {214, 220, 230, 255}, 0.72f);
        addBox(pistol, {-0.017f, 0.130f, -0.016f}, {0.017f, 0.172f, 0.016f}, {32, 36, 42, 255}, 0.20f);
        impl_->shiftKnobMeshes[static_cast<size_t>(ShiftKnobStyle::BilletPistolGrip)] = uploadSubMeshGpu(pistol);

        // 7: CarbonBall
        SubMesh carbon{};
        addBox(carbon, {-0.007f, 0.020f, -0.007f}, {0.007f, 0.125f, 0.007f}, {178, 184, 194, 255}, 0.65f);
        addBox(carbon, {-0.024f, 0.122f, -0.024f}, {0.024f, 0.170f, 0.024f}, {28, 30, 36, 255}, 0.42f);
        addBox(carbon, {-0.016f, 0.168f, -0.016f}, {0.016f, 0.174f, 0.016f}, {228, 44, 44, 255}, 0.35f);
        impl_->shiftKnobMeshes[static_cast<size_t>(ShiftKnobStyle::CarbonBall)] = uploadSubMeshGpu(carbon);

        // 8: JdmKatana
        SubMesh katana{};
        addBox(katana, {-0.007f, 0.020f, -0.007f}, {0.007f, 0.085f, 0.007f}, {180, 186, 196, 255}, 0.60f);
        addBox(katana, {-0.028f, 0.085f, -0.028f}, {0.028f, 0.094f, 0.028f}, {214, 174, 58, 255}, 0.68f);
        addBox(katana, {-0.015f, 0.094f, -0.015f}, {0.015f, 0.235f, 0.015f}, {24, 26, 32, 255}, 0.25f);
        addBox(katana, {-0.016f, 0.125f, -0.016f}, {0.016f, 0.205f, 0.016f}, {198, 34, 38, 255}, 0.22f);
        impl_->shiftKnobMeshes[static_cast<size_t>(ShiftKnobStyle::JdmKatana)] = uploadSubMeshGpu(katana);
    }

    glGenFramebuffers(1, &impl_->mirrorFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, impl_->mirrorFbo);
    glGenTextures(1, &impl_->mirrorColorTex);
    glBindTexture(GL_TEXTURE_2D, impl_->mirrorColorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, Impl::kMirrorFboW, Impl::kMirrorFboH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, impl_->mirrorColorTex, 0);
    glGenRenderbuffers(1, &impl_->mirrorDepthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, impl_->mirrorDepthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, Impl::kMirrorFboW, Impl::kMirrorFboH);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, impl_->mirrorDepthRb);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        TURISMO_LOGE("Mirror FBO incomplete!");
    }
    glClearColor(0.18f, 0.28f, 0.42f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    const auto defEnv = render_internal::buildEnvironmentMapTexture({70, 120, 210, 255}, {40, 45, 40, 255});
    impl_->defaultEnvTex = uploadTextureGpu(defEnv, true, false, impl_->maxAnisoSupported);
    impl_->showroomEnvTex = uploadTextureGpu(
        render_internal::buildShowroomEnvironmentMapTexture(), true, false, impl_->maxAnisoSupported);

    if (impl_->pendingCustomDecal.valid()) {
        if (impl_->customDecalTex) glDeleteTextures(1, &impl_->customDecalTex);
        impl_->customDecalTex = uploadTextureGpu(impl_->pendingCustomDecal, false, false, impl_->maxAnisoSupported);
    }


    impl_->initialized = true;
    TURISMO_LOGI("VrRenderer GLES 3.2 initialized (mirror %dx%d)",
                 impl_->mirrorWidth, impl_->mirrorHeight);
    return true;
}

void VrRenderer::shutdown() {
    if (!impl_) return;

    impl_->course.destroy();
    for (auto& gc : impl_->carCache) {
        gc.destroy();
    }
    impl_->carCacheTick = 0;
    for (auto& kv : impl_->customRimMeshes) {
        kv.second.destroy();
    }
    impl_->customRimMeshes.clear();
    for (auto& kv : impl_->customBrakeMeshes) {
        kv.second.destroy();
    }
    impl_->customBrakeMeshes.clear();
    impl_->tireSportMesh.destroy();
    impl_->brakeAssemblyMesh.destroy();
    for (auto& m : impl_->rimGlbMeshes) m.destroy();
    impl_->rollCageFiaMesh.destroy();
    for (auto& m : impl_->switchPanelMeshes) m.destroy();
    for (auto& m : impl_->shiftKnobMeshes) m.destroy();
    for (auto& m : impl_->charmMeshes) m.destroy();
    impl_->addonTriplePodMesh.destroy();
    impl_->addonLapTimerMesh.destroy();
    impl_->addonShiftLightMesh.destroy();
    impl_->addonDashTrophyMesh.destroy();
    impl_->gt2SteeringWheel.destroy();
    impl_->gt2WheelHighlight.destroy();
    for (auto& wm : impl_->archetypeWheels) wm.destroy();
    impl_->gloveLeftGrip.destroy();
    impl_->gloveRightGrip.destroy();
    impl_->gloveLeftOpen.destroy();
    impl_->gloveRightOpen.destroy();
    impl_->seatBucketMesh.destroy();
    impl_->seatGtLeatherMesh.destroy();
    impl_->seatClassicTouringMesh.destroy();
    impl_->shifterSportMesh.destroy();
    impl_->shifterGatedMesh.destroy();
    impl_->shifterRallySeqMesh.destroy();
    impl_->shifterExposedBilletMesh.destroy();
    for (auto& kv : impl_->cockpits) kv.second.destroy();
    impl_->cockpits.clear();
    if (impl_->mirrorFbo) { glDeleteFramebuffers(1, &impl_->mirrorFbo); impl_->mirrorFbo = 0; }
    if (impl_->mirrorColorTex) { glDeleteTextures(1, &impl_->mirrorColorTex); impl_->mirrorColorTex = 0; }
    if (impl_->mirrorDepthRb) { glDeleteRenderbuffers(1, &impl_->mirrorDepthRb); impl_->mirrorDepthRb = 0; }
    if (impl_->clusterTex) { glDeleteTextures(1, &impl_->clusterTex); impl_->clusterTex = 0; }
    impl_->horizonGround.destroy();
    impl_->showroomFloor.destroy();
    impl_->showroomTurntable.destroy();
    impl_->showroomTurntableRing.destroy();
    if (impl_->customDecalTex) {
        glDeleteTextures(1, &impl_->customDecalTex);
        impl_->customDecalTex = 0;
    }
    if (impl_->builtinDecalTex) {
        glDeleteTextures(1, &impl_->builtinDecalTex);
        impl_->builtinDecalTex = 0;
    }
    impl_->uploadedBuiltinDecalIdx = 0;
    impl_->uploadedBuiltinDecalNum = -1;
    impl_->loadedCustomDecalPath.clear();

    impl_->skySphere.destroy();
    impl_->flareQuad.destroy();
    impl_->laserBeam.destroy();
    impl_->menuPanelMesh.destroy();

    for (int i = 0; i < 2; ++i) {
        if (impl_->menuTextures[i]) {
            glDeleteTextures(1, &impl_->menuTextures[i]);
            impl_->menuTextures[i] = 0;
        }
    }
    impl_->activeMenuTex = 0;
    impl_->menuTextureValid = false;
    impl_->menuStateHash = 0;
    if (impl_->countdownTex) {
        glDeleteTextures(1, &impl_->countdownTex);
        impl_->countdownTex = 0;
    }
    impl_->cachedCountdownStage = -999;
    if (impl_->controlsHintTex) {
        glDeleteTextures(1, &impl_->controlsHintTex);
        impl_->controlsHintTex = 0;
    }
    if (impl_->timingHudTex) {
        glDeleteTextures(1, &impl_->timingHudTex);
        impl_->timingHudTex = 0;
    }
    if (impl_->minimapHudTex) {
        glDeleteTextures(1, &impl_->minimapHudTex);
        impl_->minimapHudTex = 0;
    }
    if (impl_->dashHudTex) {
        glDeleteTextures(1, &impl_->dashHudTex);
        impl_->dashHudTex = 0;
    }
    impl_->lastRaceHudUpload = {};
    impl_->minimapBase = {};
    impl_->sawCountdown = false;
    if (impl_->showroomEnvTex) {
        glDeleteTextures(1, &impl_->showroomEnvTex);
        impl_->showroomEnvTex = 0;
    }
    if (impl_->defaultEnvTex) {
        glDeleteTextures(1, &impl_->defaultEnvTex);
        impl_->defaultEnvTex = 0;
    }
    if (impl_->emptyVao) {
        glDeleteVertexArrays(1, &impl_->emptyVao);
        impl_->emptyVao = 0;
    }

    auto delProg = [](GLuint& p) {
        if (p) {
            glDeleteProgram(p);
            p = 0;
        }
    };
    delProg(impl_->worldProg.id);
    delProg(impl_->carProg.id);
    delProg(impl_->skyProg.id);
    delProg(impl_->uiProg.id);
    delProg(impl_->vignetteProg.id);

    impl_->initialized = false;
}

bool VrRenderer::uploadCourse(const CourseModel& course) {
    if (!impl_->initialized) return false;
    return impl_->uploadCourse(course);
}

bool VrRenderer::uploadCar(const CarModel& car) {
    if (!impl_->initialized) return false;
    return impl_->uploadCar(car);
}

bool VrRenderer::setCustomDecalFile(const std::string& path) {
    RgbaTexture loaded;
    if (!render_internal::loadImageFileRgba(path, loaded)) {
        TURISMO_LOGE("setCustomDecalFile: failed to load '%s'", path.c_str());
        return false;
    }
    impl_->pendingCustomDecal = std::move(loaded);
    impl_->loadedCustomDecalPath = path;
    if (impl_->initialized) {
        if (impl_->customDecalTex) {
            glDeleteTextures(1, &impl_->customDecalTex);
            impl_->customDecalTex = 0;
        }
        impl_->customDecalTex = uploadTextureGpu(impl_->pendingCustomDecal, false, false, impl_->maxAnisoSupported);
    }
    return true;
}

void VrRenderer::setBuiltinDecal(int index, int customNumber) {
    impl_->builtinDecalIndex = std::clamp(index, 0, 10);
    impl_->builtinDecalNumber = std::clamp(customNumber, 0, 99);
    if (impl_->initialized) {
        if (impl_->builtinDecalTex) {
            glDeleteTextures(1, &impl_->builtinDecalTex);
            impl_->builtinDecalTex = 0;
        }
        if (impl_->builtinDecalIndex > 0) {
            impl_->builtinDecalTex = uploadTextureGpu(
                render_internal::buildBuiltinDecalTexture(impl_->builtinDecalIndex, impl_->builtinDecalNumber),
                false, false, impl_->maxAnisoSupported);
        }
        impl_->uploadedBuiltinDecalIdx = impl_->builtinDecalIndex;
        impl_->uploadedBuiltinDecalNum = impl_->builtinDecalNumber;
    }
}


void VrRenderer::renderEye(const VrEyeView& eye, const RenderFrameInput& frame) {
    if (!impl_->initialized || eye.viewportWidth <= 0 || eye.viewportHeight <= 0) {
        return;
    }

    const bool isLeftEye = (std::abs(eye.projMatrix.m[8]) > 1e-4f)
                               ? (eye.projMatrix.m[8] < 0.0f)
                               : ((impl_->mirrorFrameCounter++ & 1u) == 0u);

    if (isLeftEye && frame.showCockpitInterior && frame.cockpitCfg != nullptr &&
        frame.course != nullptr && impl_->mirrorFbo != 0) {
        const Pose mirrorWorldPose =
            frame.playerCarBodyPose * Pose{Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, kPi), frame.cockpitCfg->mirrorLocal};
        const Mat4 mirrorView = Mat4::fromPose(mirrorWorldPose.inverse());
        const float fovY = 50.0f * (kPi / 180.0f);
        const float aspect = static_cast<float>(Impl::kMirrorFboW) / static_cast<float>(Impl::kMirrorFboH);
        const float nearZ = 0.30f;
        const float farZ = 280.0f;
        const float f = 1.0f / std::tan(fovY * 0.5f);
        Mat4 mirrorProj{};
        mirrorProj.m[0] = f / aspect;
        mirrorProj.m[5] = f;
        mirrorProj.m[10] = (farZ + nearZ) / (nearZ - farZ);
        mirrorProj.m[11] = -1.0f;
        mirrorProj.m[14] = (2.0f * farZ * nearZ) / (nearZ - farZ);

        glBindFramebuffer(GL_FRAMEBUFFER, impl_->mirrorFbo);
        glViewport(0, 0, Impl::kMirrorFboW, Impl::kMirrorFboH);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glClearColor(0.18f, 0.28f, 0.42f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        impl_->renderWorldScene(mirrorProj, mirrorView, mirrorWorldPose.position, frame, true, true);
        const GLenum depthAtt = GL_DEPTH_ATTACHMENT;
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &depthAtt);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, eye.framebufferId);
    glViewport(eye.viewportX, eye.viewportY, eye.viewportWidth, eye.viewportHeight);
    glEnable(GL_SCISSOR_TEST);
    glScissor(eye.viewportX, eye.viewportY, eye.viewportWidth, eye.viewportHeight);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glClearColor(0.06f, 0.09f, 0.14f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);

    const Vec3 camPos = extractCameraWorldPos(eye.viewMatrix, eye.eyePoseWorld);
    impl_->renderWorldScene(eye.projMatrix, eye.viewMatrix, camPos, frame, false, isLeftEye);

    if (frame.menuPanel != nullptr && frame.menuPanel->visible) {
        if (frame.showCockpitInterior || frame.course != nullptr || frame.cockpitCfg != nullptr) {
            // Clear depth so in-race / inside-cockpit menus never clip behind steering wheel, dash, or track geometry.
            glClear(GL_DEPTH_BUFFER_BIT);
        }
        impl_->renderMenuUi(eye.projMatrix, eye.viewMatrix, *frame.menuPanel,
                            frame.showroomTurntableHovered || frame.showroomTurntableDragging, isLeftEye);
    }

    impl_->renderHudOverlays(eye.projMatrix, eye.viewMatrix, frame, isLeftEye);

    if (frame.vignetteIntensity > 0.002f) {
        impl_->renderComfortVignette(frame.vignetteIntensity);
    }
}

#endif  // TURISMO_HOST_BUILD || !__ANDROID__

}  // namespace turismo
