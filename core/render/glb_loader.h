#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>

#include "turismo/car_loader.h"

namespace turismo::render_internal {

void setGlbAssetManager(void* androidAssetManager);

bool loadGlbFromMemory(std::span<const uint8_t> data, SubMesh& outMesh);

bool loadGlbAsset(const std::string& relativeAssetPath, SubMesh& outMesh);

bool loadGlbNamedMeshesFromMemory(std::span<const uint8_t> data,
                                  std::unordered_map<std::string, SubMesh>& outMeshes);

bool loadGlbNamedMeshesAsset(const std::string& relativeAssetPath,
                             std::unordered_map<std::string, SubMesh>& outMeshes);

}  // namespace turismo::render_internal
