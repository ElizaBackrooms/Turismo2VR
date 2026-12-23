#include "render_internal.h"

#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include <fstream>
#include <vector>

#include "stb_image.h"

namespace turismo::render_internal {

bool loadImageFileRgba(const std::string& path, RgbaTexture& outTex) {
    outTex = RgbaTexture{};
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        return false;
    }
    const std::streamsize sz = f.tellg();
    if (sz <= 0 || sz > 32 * 1024 * 1024) {
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return false;
    }
    int w = 0, h = 0, comp = 0;
    unsigned char* pixels = stbi_load_from_memory(
        bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }
    outTex.width = w;
    outTex.height = h;
    outTex.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    std::memcpy(outTex.rgba.data(), pixels, outTex.rgba.size());
    stbi_image_free(pixels);
    return true;
}

}  // namespace turismo::render_internal
