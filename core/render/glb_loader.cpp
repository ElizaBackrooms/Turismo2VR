#include "glb_loader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#ifdef __ANDROID__
#include <android/asset_manager.h>
#endif

namespace turismo::render_internal {

namespace {

#ifdef __ANDROID__
AAssetManager* g_androidAssetManager = nullptr;
#endif

uint32_t readU32Le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t readU16Le(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

float readF32Le(const uint8_t* p) {
    uint32_t u = readU32Le(p);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(float));
    return f;
}

struct JsonVal {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonVal> arrVal;
    std::vector<std::pair<std::string, JsonVal>> objVal;

    const JsonVal* get(const char* key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : objVal) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
    int asInt(int def = 0) const {
        return (type == Type::Number) ? static_cast<int>(std::llround(numVal)) : def;
    }
    float asFloat(float def = 0.0f) const {
        return (type == Type::Number) ? static_cast<float>(numVal) : def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const char* src, size_t len) : p_(src), end_(src + len) {}

    bool parse(JsonVal& out) {
        skipWs();
        return parseVal(out);
    }

private:
    const char* p_;
    const char* end_;

    static void objValPush(std::vector<std::pair<std::string, JsonVal>>& vec,
                           std::string&& k,
                           JsonVal&& v) {
        for (auto& kv : vec) {
            if (kv.first == k) {
                kv.second = std::move(v);
                return;
            }
        }
        vec.emplace_back(std::move(k), std::move(v));
    }

    void skipWs() {
        while (p_ < end_ && std::isspace(static_cast<unsigned char>(*p_))) ++p_;
    }

    bool parseVal(JsonVal& out) {
        skipWs();
        if (p_ >= end_) return false;
        char c = *p_;
        if (c == '{') return parseObj(out);
        if (c == '[') return parseArr(out);
        if (c == '"') {
            out.type = JsonVal::Type::String;
            return parseStr(out.strVal);
        }
        if (c == 't' && end_ - p_ >= 4 && std::memcmp(p_, "true", 4) == 0) {
            p_ += 4;
            out.type = JsonVal::Type::Bool;
            out.boolVal = true;
            return true;
        }
        if (c == 'f' && end_ - p_ >= 5 && std::memcmp(p_, "false", 5) == 0) {
            p_ += 5;
            out.type = JsonVal::Type::Bool;
            out.boolVal = false;
            return true;
        }
        if (c == 'n' && end_ - p_ >= 4 && std::memcmp(p_, "null", 4) == 0) {
            p_ += 4;
            out.type = JsonVal::Type::Null;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            char* next = nullptr;
            out.type = JsonVal::Type::Number;
            out.numVal = std::strtod(p_, &next);
            if (next == p_) return false;
            p_ = next;
            return true;
        }
        return false;
    }

    bool parseStr(std::string& out) {
        if (p_ >= end_ || *p_ != '"') return false;
        ++p_;
        out.clear();
        while (p_ < end_) {
            char c = *p_++;
            if (c == '"') return true;
            if (c == '\\' && p_ < end_) {
                char e = *p_++;
                switch (e) {
                    case '"': case '\\': case '/': out.push_back(e); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                        if (end_ - p_ >= 4) {
                            p_ += 4;
                            out.push_back('?');
                        }
                        break;
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseArr(JsonVal& out) {
        ++p_;  // '['
        out.type = JsonVal::Type::Array;
        out.arrVal.clear();
        skipWs();
        if (p_ < end_ && *p_ == ']') {
            ++p_;
            return true;
        }
        while (p_ < end_) {
            JsonVal item;
            if (!parseVal(item)) return false;
            out.arrVal.push_back(std::move(item));
            skipWs();
            if (p_ < end_ && *p_ == ',') {
                ++p_;
                continue;
            }
            if (p_ < end_ && *p_ == ']') {
                ++p_;
                return true;
            }
            return false;
        }
        return false;
    }

    bool parseObj(JsonVal& out) {
        ++p_;  // '{'
        out.type = JsonVal::Type::Object;
        out.objVal.clear();
        skipWs();
        if (p_ < end_ && *p_ == '}') {
            ++p_;
            return true;
        }
        while (p_ < end_) {
            skipWs();
            std::string key;
            if (!parseStr(key)) return false;
            skipWs();
            if (p_ >= end_ || *p_ != ':') return false;
            ++p_;
            JsonVal val;
            if (!parseVal(val)) return false;
            objValPush(out.objVal, std::move(key), std::move(val));
            skipWs();
            if (p_ < end_ && *p_ == ',') {
                ++p_;
                continue;
            }
            if (p_ < end_ && *p_ == '}') {
                ++p_;
                return true;
            }
            return false;
        }
        return false;
    }
};

struct AccessorView {
    const uint8_t* ptr = nullptr;
    size_t count = 0;
    size_t stride = 0;
    int componentType = 0;  // 5120..5126
    int numComponents = 1;
    bool normalized = false;
    size_t availBytes = 0;
};

int numComponentsFromType(const std::string& t) {
    if (t == "SCALAR") return 1;
    if (t == "VEC2") return 2;
    if (t == "VEC3") return 3;
    if (t == "VEC4") return 4;
    if (t == "MAT4") return 16;
    return 1;
}

size_t componentSize(int ct) {
    switch (ct) {
        case 5120: case 5121: return 1;
        case 5122: case 5123: return 2;
        case 5125: case 5126: return 4;
        default: return 4;
    }
}

bool resolveAccessor(const JsonVal& root,
                     int accIdx,
                     const uint8_t* binPtr,
                     size_t binLen,
                     AccessorView& out) {
    const JsonVal* accs = root.get("accessors");
    const JsonVal* bvs = root.get("bufferViews");
    if (!accs || !bvs || accIdx < 0 || static_cast<size_t>(accIdx) >= accs->arrVal.size()) {
        return false;
    }
    const JsonVal& acc = accs->arrVal[static_cast<size_t>(accIdx)];
    const JsonVal* bvIdxV = acc.get("bufferView");
    if (!bvIdxV) return false;
    int bvIdx = bvIdxV->asInt(-1);
    if (bvIdx < 0 || static_cast<size_t>(bvIdx) >= bvs->arrVal.size()) return false;
    const JsonVal& bv = bvs->arrVal[static_cast<size_t>(bvIdx)];

    size_t bvOff = static_cast<size_t>(std::max(0, bv.get("byteOffset") ? bv.get("byteOffset")->asInt(0) : 0));
    size_t bvLen = static_cast<size_t>(std::max(0, bv.get("byteLength") ? bv.get("byteLength")->asInt(0) : 0));
    size_t accOff = static_cast<size_t>(std::max(0, acc.get("byteOffset") ? acc.get("byteOffset")->asInt(0) : 0));
    if (bvOff + accOff > binLen || bvOff + bvLen > binLen) return false;

    out.componentType = acc.get("componentType") ? acc.get("componentType")->asInt(5126) : 5126;
    out.count = static_cast<size_t>(std::max(0, acc.get("count") ? acc.get("count")->asInt(0) : 0));
    out.numComponents = acc.get("type") ? numComponentsFromType(acc.get("type")->strVal) : 1;
    out.normalized = acc.get("normalized") ? acc.get("normalized")->boolVal : false;
    size_t elemSz = componentSize(out.componentType) * static_cast<size_t>(out.numComponents);
    size_t bvStride = bv.get("byteStride") ? static_cast<size_t>(std::max(0, bv.get("byteStride")->asInt(0))) : 0;
    out.stride = (bvStride >= elemSz) ? bvStride : elemSz;
    out.ptr = binPtr + bvOff + accOff;
    out.availBytes = binLen - (bvOff + accOff);
    return out.count > 0 && (out.count - 1) * out.stride + elemSz <= out.availBytes;
}

float readComponentFloat(const uint8_t* p, int ct, bool normalized) {
    switch (ct) {
        case 5126: return readF32Le(p);
        case 5121: return normalized ? (static_cast<float>(p[0]) / 255.0f) : static_cast<float>(p[0]);
        case 5123: return normalized ? (static_cast<float>(readU16Le(p)) / 65535.0f) : static_cast<float>(readU16Le(p));
        default: return 0.0f;
    }
}

uint32_t readIndexU32(const AccessorView& v, size_t idx) {
    const uint8_t* p = v.ptr + idx * v.stride;
    switch (v.componentType) {
        case 5121: return p[0];
        case 5123: return readU16Le(p);
        case 5125: return readU32Le(p);
        default: return 0;
    }
}

Mat4 makeNodeLocalMatrix(const JsonVal& node) {
    if (const JsonVal* matV = node.get("matrix"); matV && matV->arrVal.size() == 16) {
        Mat4 m{};
        for (int i = 0; i < 16; ++i) m.m[static_cast<size_t>(i)] = matV->arrVal[static_cast<size_t>(i)].asFloat(0.0f);
        return m;
    }
    Vec3 t{0, 0, 0};
    if (const JsonVal* tv = node.get("translation"); tv && tv->arrVal.size() == 3) {
        t = {tv->arrVal[0].asFloat(0.0f), tv->arrVal[1].asFloat(0.0f), tv->arrVal[2].asFloat(0.0f)};
    }
    Quat r{};
    if (const JsonVal* rv = node.get("rotation"); rv && rv->arrVal.size() == 4) {
        r = Quat{rv->arrVal[0].asFloat(0.0f), rv->arrVal[1].asFloat(0.0f),
                 rv->arrVal[2].asFloat(0.0f), rv->arrVal[3].asFloat(1.0f)}.normalized();
    }
    Vec3 s{1, 1, 1};
    if (const JsonVal* sv = node.get("scale"); sv && sv->arrVal.size() == 3) {
        s = {sv->arrVal[0].asFloat(1.0f), sv->arrVal[1].asFloat(1.0f), sv->arrVal[2].asFloat(1.0f)};
    }
    Mat4 trs = Mat4::fromPose({r, t});
    trs.m[0] *= s.x; trs.m[1] *= s.x; trs.m[2] *= s.x;
    trs.m[4] *= s.y; trs.m[5] *= s.y; trs.m[6] *= s.y;
    trs.m[8] *= s.z; trs.m[9] *= s.z; trs.m[10] *= s.z;
    return trs;
}

Vec3 transformPoint(const Mat4& m, const Vec3& p) {
    return {
        m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
        m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
        m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]
    };
}

Vec3 transformDir(const Mat4& m, const Vec3& v) {
    Vec3 r{
        m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z,
        m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z,
        m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z
    };
    return (r.lengthSq() > 1e-8f) ? r.normalized() : Vec3{0.0f, 1.0f, 0.0f};
}

void appendMesh(const JsonVal& root,
                int meshIdx,
                const Mat4& worldMat,
                const uint8_t* binPtr,
                size_t binLen,
                SubMesh& outMesh) {
    const JsonVal* meshes = root.get("meshes");
    const JsonVal* materials = root.get("materials");
    if (!meshes || meshIdx < 0 || static_cast<size_t>(meshIdx) >= meshes->arrVal.size()) return;
    const JsonVal* prims = meshes->arrVal[static_cast<size_t>(meshIdx)].get("primitives");
    if (!prims) return;

    for (const JsonVal& prim : prims->arrVal) {
        if (const JsonVal* modeV = prim.get("mode"); modeV && modeV->asInt(4) != 4) continue;
        const JsonVal* attrs = prim.get("attributes");
        if (!attrs) continue;
        const JsonVal* posAccV = attrs->get("POSITION");
        if (!posAccV) continue;

        AccessorView posView{};
        if (!resolveAccessor(root, posAccV->asInt(-1), binPtr, binLen, posView) || posView.numComponents < 3) {
            continue;
        }
        AccessorView normView{};
        bool hasNorm = false;
        if (const JsonVal* nv = attrs->get("NORMAL")) {
            hasNorm = resolveAccessor(root, nv->asInt(-1), binPtr, binLen, normView) && normView.numComponents >= 3;
        }
        AccessorView uvView{};
        bool hasUv = false;
        if (const JsonVal* uvv = attrs->get("TEXCOORD_0")) {
            hasUv = resolveAccessor(root, uvv->asInt(-1), binPtr, binLen, uvView) && uvView.numComponents >= 2;
        }
        AccessorView colView{};
        bool hasCol = false;
        if (const JsonVal* cv = attrs->get("COLOR_0")) {
            hasCol = resolveAccessor(root, cv->asInt(-1), binPtr, binLen, colView) && colView.numComponents >= 3;
        }

        std::array<float, 4> baseCol{1.0f, 1.0f, 1.0f, 1.0f};
        if (const JsonVal* matV = prim.get("material"); matV && materials) {
            int mi = matV->asInt(-1);
            if (mi >= 0 && static_cast<size_t>(mi) < materials->arrVal.size()) {
                if (const JsonVal* pbr = materials->arrVal[static_cast<size_t>(mi)].get("pbrMetallicRoughness")) {
                    if (const JsonVal* bcf = pbr->get("baseColorFactor"); bcf && bcf->arrVal.size() >= 3) {
                        baseCol[0] = bcf->arrVal[0].asFloat(1.0f);
                        baseCol[1] = bcf->arrVal[1].asFloat(1.0f);
                        baseCol[2] = bcf->arrVal[2].asFloat(1.0f);
                        baseCol[3] = (bcf->arrVal.size() >= 4) ? bcf->arrVal[3].asFloat(1.0f) : 1.0f;
                    }
                }
            }
        }

        const uint32_t vBase = static_cast<uint32_t>(outMesh.vertices.size());
        outMesh.vertices.reserve(vBase + posView.count);
        for (size_t i = 0; i < posView.count; ++i) {
            const uint8_t* pp = posView.ptr + i * posView.stride;
            Vec3 p = transformPoint(worldMat, {readF32Le(pp + 0), readF32Le(pp + 4), readF32Le(pp + 8)});
            Vec3 n{0.0f, 1.0f, 0.0f};
            if (hasNorm && i < normView.count) {
                const uint8_t* np = normView.ptr + i * normView.stride;
                n = transformDir(worldMat, {readF32Le(np + 0), readF32Le(np + 4), readF32Le(np + 8)});
            }
            Vec2 uv{0.0f, 0.0f};
            if (hasUv && i < uvView.count) {
                const uint8_t* up = uvView.ptr + i * uvView.stride;
                uv = {readF32Le(up + 0), readF32Le(up + 4)};
            }
            std::array<float, 4> cf = baseCol;
            if (hasCol && i < colView.count) {
                const uint8_t* cp = colView.ptr + i * colView.stride;
                const size_t cs = componentSize(colView.componentType);
                const bool norm = colView.normalized || (colView.componentType != 5126);
                cf[0] *= readComponentFloat(cp + 0 * cs, colView.componentType, norm);
                cf[1] *= readComponentFloat(cp + 1 * cs, colView.componentType, norm);
                cf[2] *= readComponentFloat(cp + 2 * cs, colView.componentType, norm);
                if (colView.numComponents >= 4) {
                    cf[3] *= readComponentFloat(cp + 3 * cs, colView.componentType, norm);
                }
            }
            auto toU8 = [](float x) -> uint8_t {
                return static_cast<uint8_t>(std::clamp(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f), 0L, 255L));
            };
            ColorRgba8 rgba{toU8(cf[0]), toU8(cf[1]), toU8(cf[2]), toU8(cf[3])};
            const float lum = 0.299f * cf[0] + 0.587f * cf[1] + 0.114f * cf[2];
            const float envW = (lum > 0.55f) ? 0.35f : 0.08f;
            outMesh.vertices.push_back(Vertex{p, n, uv, rgba, envW});
        }

        if (const JsonVal* idxV = prim.get("indices")) {
            AccessorView idxView{};
            if (resolveAccessor(root, idxV->asInt(-1), binPtr, binLen, idxView)) {
                outMesh.indices.reserve(outMesh.indices.size() + idxView.count);
                for (size_t i = 0; i + 2 < idxView.count; i += 3) {
                    uint32_t i0 = readIndexU32(idxView, i + 0);
                    uint32_t i1 = readIndexU32(idxView, i + 1);
                    uint32_t i2 = readIndexU32(idxView, i + 2);
                    if (i0 < posView.count && i1 < posView.count && i2 < posView.count) {
                        outMesh.indices.push_back(vBase + i0);
                        outMesh.indices.push_back(vBase + i1);
                        outMesh.indices.push_back(vBase + i2);
                    }
                }
            }
        } else {
            for (size_t i = 0; i + 2 < posView.count; i += 3) {
                outMesh.indices.push_back(vBase + static_cast<uint32_t>(i + 0));
                outMesh.indices.push_back(vBase + static_cast<uint32_t>(i + 1));
                outMesh.indices.push_back(vBase + static_cast<uint32_t>(i + 2));
            }
        }
    }
}

void traverseNode(const JsonVal& root,
                  int nodeIdx,
                  const Mat4& parentMat,
                  const uint8_t* binPtr,
                  size_t binLen,
                  SubMesh& outMesh) {
    const JsonVal* nodes = root.get("nodes");
    if (!nodes || nodeIdx < 0 || static_cast<size_t>(nodeIdx) >= nodes->arrVal.size()) return;
    const JsonVal& node = nodes->arrVal[static_cast<size_t>(nodeIdx)];
    const Mat4 worldMat = parentMat * makeNodeLocalMatrix(node);
    if (const JsonVal* meshV = node.get("mesh")) {
        appendMesh(root, meshV->asInt(-1), worldMat, binPtr, binLen, outMesh);
    }
    if (const JsonVal* kids = node.get("children")) {
        for (const JsonVal& k : kids->arrVal) {
            traverseNode(root, k.asInt(-1), worldMat, binPtr, binLen, outMesh);
        }
    }
}

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

void traverseNamedNodes(const JsonVal& root,
                        int nodeIdx,
                        const Mat4& parentMat,
                        const uint8_t* binPtr,
                        size_t binLen,
                        std::unordered_map<std::string, SubMesh>& outMeshes) {
    const JsonVal* nodes = root.get("nodes");
    if (!nodes || nodeIdx < 0 || static_cast<size_t>(nodeIdx) >= nodes->arrVal.size()) return;
    const JsonVal& node = nodes->arrVal[static_cast<size_t>(nodeIdx)];
    const Mat4 worldMat = parentMat * makeNodeLocalMatrix(node);
    if (const JsonVal* meshV = node.get("mesh")) {
        if (const JsonVal* nameV = node.get("name");
            nameV && nameV->type == JsonVal::Type::String && !nameV->strVal.empty()) {
            const std::string key = toLowerAscii(nameV->strVal);
            SubMesh& sm = outMeshes[key];
            sm.textureIndex = -1;
            appendMesh(root, meshV->asInt(-1), worldMat, binPtr, binLen, sm);
            if (sm.vertices.empty() || sm.indices.empty()) {
                outMeshes.erase(key);
            }
        }
    }
    if (const JsonVal* kids = node.get("children")) {
        for (const JsonVal& k : kids->arrVal) {
            traverseNamedNodes(root, k.asInt(-1), worldMat, binPtr, binLen, outMeshes);
        }
    }
}

bool parseGlbHeaderAndJson(std::span<const uint8_t> data,
                           const uint8_t*& outBinPtr,
                           size_t& outBinLen,
                           JsonVal& outRoot) {
    outBinPtr = nullptr;
    outBinLen = 0;
    if (data.size() < 12u) return false;
    if (readU32Le(data.data() + 0) != 0x46546C67u) return false;  // "glTF"
    if (readU32Le(data.data() + 4) != 2u) return false;

    const uint8_t* jsonPtr = nullptr;
    size_t jsonLen = 0;

    size_t off = 12u;
    while (off + 8u <= data.size()) {
        const uint32_t chunkLen = readU32Le(data.data() + off);
        const uint32_t chunkType = readU32Le(data.data() + off + 4u);
        off += 8u;
        if (off + chunkLen > data.size()) break;
        if (chunkType == 0x4E4F534Au && !jsonPtr) {
            jsonPtr = data.data() + off;
            jsonLen = chunkLen;
        } else if (chunkType == 0x004E4942u && !outBinPtr) {
            outBinPtr = data.data() + off;
            outBinLen = chunkLen;
        }
        off += chunkLen;
    }
    if (!jsonPtr || !outBinPtr || jsonLen == 0 || outBinLen == 0) return false;

    JsonParser parser(reinterpret_cast<const char*>(jsonPtr), jsonLen);
    return parser.parse(outRoot);
}

bool readGlbAssetBytes(const std::string& relativeAssetPath, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    std::string rel = relativeAssetPath;
    if (rel.rfind("assets/", 0) == 0) {
        rel = rel.substr(7);
    }

#ifdef __ANDROID__
    if (g_androidAssetManager != nullptr) {
        AAsset* asset = AAssetManager_open(g_androidAssetManager, rel.c_str(), AASSET_MODE_BUFFER);
        if (asset != nullptr) {
            const off_t sz = AAsset_getLength(asset);
            outBytes.resize(static_cast<size_t>(std::max<off_t>(0, sz)));
            if (sz > 0) {
                AAsset_read(asset, outBytes.data(), outBytes.size());
            }
            AAsset_close(asset);
            if (!outBytes.empty()) {
                return true;
            }
        }
    }
#endif

    const std::array<std::string, 4> candidates = {
        "app/src/main/assets/" + rel,
        "../app/src/main/assets/" + rel,
        "../../app/src/main/assets/" + rel,
        "c:/Users/flowp/gt2/Turismo2VR/app/src/main/assets/" + rel
    };
    for (const auto& p : candidates) {
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) continue;
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if (!f.is_open()) continue;
        const std::streamsize sz = f.tellg();
        if (sz <= 0) continue;
        f.seekg(0, std::ios::beg);
        outBytes.resize(static_cast<size_t>(sz));
        if (f.read(reinterpret_cast<char*>(outBytes.data()), sz)) {
            return true;
        }
        outBytes.clear();
    }
    return false;
}

}  // namespace

void setGlbAssetManager(void* androidAssetManager) {
#ifdef __ANDROID__
    g_androidAssetManager = static_cast<AAssetManager*>(androidAssetManager);
#else
    (void)androidAssetManager;
#endif
}

bool loadGlbFromMemory(std::span<const uint8_t> data, SubMesh& outMesh) {
    outMesh = SubMesh{};
    outMesh.textureIndex = -1;

    const uint8_t* binPtr = nullptr;
    size_t binLen = 0;
    JsonVal root;
    if (!parseGlbHeaderAndJson(data, binPtr, binLen, root)) return false;

    const JsonVal* scenes = root.get("scenes");
    const JsonVal* sceneV = root.get("scene");
    int activeScene = sceneV ? sceneV->asInt(0) : 0;
    if (scenes && activeScene >= 0 && static_cast<size_t>(activeScene) < scenes->arrVal.size()) {
        if (const JsonVal* rootNodes = scenes->arrVal[static_cast<size_t>(activeScene)].get("nodes")) {
            for (const JsonVal& rn : rootNodes->arrVal) {
                traverseNode(root, rn.asInt(-1), Mat4::identity(), binPtr, binLen, outMesh);
            }
        }
    } else if (const JsonVal* meshes = root.get("meshes")) {
        for (size_t mi = 0; mi < meshes->arrVal.size(); ++mi) {
            appendMesh(root, static_cast<int>(mi), Mat4::identity(), binPtr, binLen, outMesh);
        }
    }

    return !outMesh.vertices.empty() && !outMesh.indices.empty();
}

bool loadGlbAsset(const std::string& relativeAssetPath, SubMesh& outMesh) {
    std::vector<uint8_t> buf;
    if (!readGlbAssetBytes(relativeAssetPath, buf)) return false;
    return loadGlbFromMemory(buf, outMesh);
}

bool loadGlbNamedMeshesFromMemory(std::span<const uint8_t> data,
                                  std::unordered_map<std::string, SubMesh>& outMeshes) {
    outMeshes.clear();

    const uint8_t* binPtr = nullptr;
    size_t binLen = 0;
    JsonVal root;
    if (!parseGlbHeaderAndJson(data, binPtr, binLen, root)) return false;

    const JsonVal* scenes = root.get("scenes");
    const JsonVal* sceneV = root.get("scene");
    int activeScene = sceneV ? sceneV->asInt(0) : 0;
    if (scenes && activeScene >= 0 && static_cast<size_t>(activeScene) < scenes->arrVal.size()) {
        if (const JsonVal* rootNodes = scenes->arrVal[static_cast<size_t>(activeScene)].get("nodes")) {
            for (const JsonVal& rn : rootNodes->arrVal) {
                traverseNamedNodes(root, rn.asInt(-1), Mat4::identity(), binPtr, binLen, outMeshes);
            }
        }
    } else if (const JsonVal* nodes = root.get("nodes")) {
        for (size_t ni = 0; ni < nodes->arrVal.size(); ++ni) {
            const JsonVal& node = nodes->arrVal[ni];
            if (const JsonVal* meshV = node.get("mesh")) {
                if (const JsonVal* nameV = node.get("name");
                    nameV && nameV->type == JsonVal::Type::String && !nameV->strVal.empty()) {
                    const std::string key = toLowerAscii(nameV->strVal);
                    SubMesh& sm = outMeshes[key];
                    sm.textureIndex = -1;
                    appendMesh(root, meshV->asInt(-1), makeNodeLocalMatrix(node), binPtr, binLen, sm);
                    if (sm.vertices.empty() || sm.indices.empty()) {
                        outMeshes.erase(key);
                    }
                }
            }
        }
    }

    return !outMeshes.empty();
}

bool loadGlbNamedMeshesAsset(const std::string& relativeAssetPath,
                             std::unordered_map<std::string, SubMesh>& outMeshes) {
    std::vector<uint8_t> buf;
    if (!readGlbAssetBytes(relativeAssetPath, buf)) {
        outMeshes.clear();
        return false;
    }
    return loadGlbNamedMeshesFromMemory(buf, outMeshes);
}

}  // namespace turismo::render_internal
