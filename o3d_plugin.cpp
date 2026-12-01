#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>
#include <algorithm>
#include <map>
#include <set>
#include <cstdint>

#define _DEBUG_LOG 1

static HMODULE g_hModule = NULL;
static char g_logPath[MAX_PATH] = {0};

static const char* GetLogFilePath() {
    if (g_logPath[0] != '\0') {
        return g_logPath;
    }
    char modPath[MAX_PATH] = {0};
    if (GetModuleFileNameA(g_hModule, modPath, MAX_PATH) > 0) {
        char* pSlash = strrchr(modPath, '\\');
        if (!pSlash) pSlash = strrchr(modPath, '/');
        if (pSlash) {
            *(pSlash + 1) = '\0';
            snprintf(g_logPath, sizeof(g_logPath), "%so3d_plugin.log", modPath);
            return g_logPath;
        }
    }
    return "o3d_plugin.log";
}

// Log helper for debugging
static void PluginLog(const char* fmt, ...) {
#ifdef _DEBUG_LOG
    const char* logPath = GetLogFilePath();
    const char* openMode = "a";

    // Auto-clear log when it reaches 10 MB limit
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(logPath, GetFileExInfoStandard, &fad)) {
        LARGE_INTEGER size;
        size.LowPart = fad.nFileSizeLow;
        size.HighPart = fad.nFileSizeHigh;
        if (size.QuadPart >= 10LL * 1024 * 1024) {
            openMode = "w"; // Clear log file
        }
    }

    FILE* f = fopen(logPath, openMode);
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fflush(f);
    fclose(f);
#endif
}

// -------------------------------------------------------------
// OMSI O3D Structures and Constants
// -------------------------------------------------------------

#pragma pack(push, 1)

struct Vector2D {
    float x;
    float y;
};

struct Vector3D {
    float x;
    float y;
    float z;
};

struct Vector4D {
    float x;
    float y;
    float z;
    float w;
};

struct O3D_Vertex {
    Vector3D position;
    Vector3D normal;
    Vector2D uv;
};

struct O3D_Face {
    uint32_t a;
    uint32_t b;
    uint32_t c;
    uint16_t material_id;
};

struct O3D_Material {
    float faceColor[4];     // RGBA
    float specularColor[3]; // RGB
    float emissiveColor[3]; // RGB
    float power;
    std::string texFileName;

    O3D_Material() : power(0.0f) {
        faceColor[0] = faceColor[1] = faceColor[2] = faceColor[3] = 1.0f;
        specularColor[0] = specularColor[1] = specularColor[2] = 0.0f;
        emissiveColor[0] = emissiveColor[1] = emissiveColor[2] = 0.0f;
    }
};

struct O3D_BoneWeight {
    uint16_t index;
    float weight;
};

struct O3D_Bone {
    std::string name;
    std::vector<O3D_BoneWeight> weights;
};

struct O3D_Model {
    uint8_t version;
    uint8_t flags;
    bool has_long_tris;
    bool has_encryption;
    uint32_t product_id;
    bool is_locked;

    std::vector<O3D_Vertex> vertices;
    std::vector<O3D_Face> faces;
    std::vector<O3D_Material> materials;
    float matrix[16];
    bool has_matrix;
    std::vector<O3D_Bone> bones;

    O3D_Model() : version(7), flags(0), has_long_tris(false), has_encryption(false),
                  product_id(0xFFFFFFFF), is_locked(false), has_matrix(false) {
        memset(matrix, 0, sizeof(matrix));
        matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1.0f; // Identity
    }
};

#pragma pack(pop)

enum O3D_DATA_TYPES : uint8_t {
    O3D_SEC_VERTEX    = 0x17,
    O3D_SEC_MATERIALS = 0x26,
    O3D_SEC_TRIS      = 0x49, // 'I'
    O3D_SEC_BONES     = 0x54, // 'T'
    O3D_SEC_TRANSFORM = 0x79  // 'y'
};



// -------------------------------------------------------------
// O3D Binary File Reader
// -------------------------------------------------------------

static bool ParseO3DData(const uint8_t* data, size_t fileSize, O3D_Model& model) {
    if (fileSize < 4) return false;
    size_t pos = 0;

    uint16_t header = *(const uint16_t*)(data + pos);
    pos += 2;
    if (header != 0x1984) {
        PluginLog("ParseO3DData: Invalid magic header: 0x%04x\n", header);
        return false;
    }

    model.version = data[pos++];
    if (model.version > 7) {
        PluginLog("ParseO3DData: Unsupported version: %u\n", model.version);
        return false;
    }

    if (model.version >= 4) {
        if (pos + 5 > fileSize) return false;
        model.flags = data[pos++];
        model.has_long_tris = (model.flags & 1) != 0;
        model.has_encryption = (model.flags & 2) != 0;
        model.product_id = *(const uint32_t*)(data + pos);
        pos += 4;
        model.is_locked = (model.product_id != 0xFFFFFFFF);
    } else {
        model.flags = 0;
        model.has_long_tris = false;
        model.has_encryption = false;
        model.product_id = 0xFFFFFFFF;
        model.is_locked = false;
    }

    while (pos < fileSize) {
        uint8_t sec_type = data[pos++];

        switch (sec_type) {
            case O3D_SEC_VERTEX: {
                uint32_t vert_count = 0;
                if (model.version >= 3) {
                    if (pos + 4 > fileSize) return false;
                    vert_count = *(const uint32_t*)(data + pos);
                    pos += 4;
                } else {
                    if (pos + 2 > fileSize) return false;
                    vert_count = *(const uint16_t*)(data + pos);
                    pos += 2;
                }

                if (pos + vert_count * sizeof(O3D_Vertex) > fileSize) return false;
                model.vertices.resize(vert_count);
                memcpy(model.vertices.data(), data + pos, vert_count * sizeof(O3D_Vertex));
                pos += vert_count * sizeof(O3D_Vertex);
                break;
            }

            case O3D_SEC_TRIS: {
                uint32_t face_count = 0;
                if (model.version >= 3) {
                    if (pos + 4 > fileSize) return false;
                    face_count = *(const uint32_t*)(data + pos);
                    pos += 4;
                } else {
                    if (pos + 2 > fileSize) return false;
                    face_count = *(const uint16_t*)(data + pos);
                    pos += 2;
                }

                model.faces.resize(face_count);
                if (model.has_long_tris) {
                    if (pos + face_count * 14 > fileSize) return false;
                    for (uint32_t i = 0; i < face_count; i++) {
                        model.faces[i].a = *(const uint32_t*)(data + pos); pos += 4;
                        model.faces[i].b = *(const uint32_t*)(data + pos); pos += 4;
                        model.faces[i].c = *(const uint32_t*)(data + pos); pos += 4;
                        model.faces[i].material_id = *(const uint16_t*)(data + pos); pos += 2;
                    }
                } else {
                    if (pos + face_count * 8 > fileSize) return false;
                    for (uint32_t i = 0; i < face_count; i++) {
                        model.faces[i].a = *(const uint16_t*)(data + pos); pos += 2;
                        model.faces[i].b = *(const uint16_t*)(data + pos); pos += 2;
                        model.faces[i].c = *(const uint16_t*)(data + pos); pos += 2;
                        model.faces[i].material_id = *(const uint16_t*)(data + pos); pos += 2;
                    }
                }
                break;
            }

            case O3D_SEC_MATERIALS: {
                if (pos + 2 > fileSize) return false;
                uint16_t mat_count = *(const uint16_t*)(data + pos);
                pos += 2;
                model.materials.resize(mat_count);

                for (uint16_t i = 0; i < mat_count; i++) {
                    if (pos + 44 > fileSize) return false;
                    memcpy(model.materials[i].faceColor, data + pos, 16); pos += 16;
                    memcpy(model.materials[i].specularColor, data + pos, 12); pos += 12;
                    memcpy(model.materials[i].emissiveColor, data + pos, 12); pos += 12;
                    memcpy(&model.materials[i].power, data + pos, 4); pos += 4;

                    if (pos >= fileSize) return false;
                    uint8_t tex_len = data[pos++];
                    if (tex_len > 0) {
                        if (pos + tex_len > fileSize) return false;
                        model.materials[i].texFileName.assign((const char*)(data + pos), tex_len);
                        pos += tex_len;
                    } else {
                        model.materials[i].texFileName.clear();
                    }
                }
                break;
            }

            case O3D_SEC_TRANSFORM: {
                if (pos + 64 > fileSize) return false;
                memcpy(model.matrix, data + pos, 64);
                pos += 64;
                model.has_matrix = true;
                break;
            }

            case O3D_SEC_BONES: {
                if (pos + 2 > fileSize) return false;
                uint16_t bone_count = *(const uint16_t*)(data + pos);
                pos += 2;
                model.bones.resize(bone_count);

                for (uint16_t i = 0; i < bone_count; i++) {
                    if (pos >= fileSize) return false;
                    uint8_t name_len = data[pos++];
                    if (name_len > 0) {
                        if (pos + name_len > fileSize) return false;
                        model.bones[i].name.assign((const char*)(data + pos), name_len);
                        pos += name_len;
                    }
                    if (pos + 2 > fileSize) return false;
                    uint16_t weight_count = *(const uint16_t*)(data + pos);
                    pos += 2;
                    if (pos + weight_count * 6 > fileSize) return false;
                    model.bones[i].weights.resize(weight_count);
                    for (uint16_t w = 0; w < weight_count; w++) {
                        model.bones[i].weights[w].index = *(const uint16_t*)(data + pos); pos += 2;
                        model.bones[i].weights[w].weight = *(const float*)(data + pos); pos += 4;
                    }
                }
                break;
            }

            default:
                PluginLog("ParseO3DData: Unknown section 0x%02X at offset %u\n", sec_type, (unsigned int)(pos - 1));
                return false;
        }
    }

    if (model.is_locked) {
        PluginLog("ParseO3DData: Model is locked/encrypted\n");
    }

    return true;
}

static bool ReadO3DFile(const wchar_t* filePath, O3D_Model& model) {
    FILE* f = _wfopen(filePath, L"rb");
    if (!f) {
        PluginLog("ReadO3DFile: Cannot open file: %ls\n", filePath);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (size <= 0) {
        fclose(f);
        return false;
    }

    std::vector<uint8_t> buffer(size);
    size_t readBytes = fread(buffer.data(), 1, size, f);
    fclose(f);

    if (readBytes != (size_t)size) return false;
    return ParseO3DData(buffer.data(), buffer.size(), model);
}

// -------------------------------------------------------------
// O3D Binary File Writer / Serializer
// -------------------------------------------------------------

static bool SerializeO3D(const O3D_Model& model, std::vector<uint8_t>& buf) {
    buf.clear();

    // Magic Header: 0x1984
    uint16_t magic = 0x1984;
    buf.insert(buf.end(), (const uint8_t*)&magic, (const uint8_t*)&magic + 2);

    bool long_tris = false;
    for (const auto& face : model.faces) {
        if (face.a > 0xFFFF || face.b > 0xFFFF || face.c > 0xFFFF) {
            long_tris = true;
            break;
        }
    }
    if (model.vertices.size() > 0xFFFF || model.faces.size() > 0xFFFF) {
        long_tris = true;
    }

    // Version: 1 by default (or 7 if mesh requires 32-bit indices)
    uint8_t ver = model.version;
    if (long_tris && ver < 4) {
        ver = 7;
    }
    buf.push_back(ver);

    if (ver >= 4) {
        // Flags byte: Bit 0 = Long Tris, Bit 1 = Encrypted
        uint8_t flags = 0;
        if (long_tris) flags |= 1;
        buf.push_back(flags);

        // Product ID: 0xFFFFFFFF for clean OMSI 2 files
        uint32_t pid = 0xFFFFFFFF;
        buf.insert(buf.end(), (const uint8_t*)&pid, (const uint8_t*)&pid + 4);
    }

    // Section 0x17: Vertices
    uint8_t sec_vert = O3D_SEC_VERTEX;
    buf.push_back(sec_vert);
    uint32_t num_verts = (uint32_t)model.vertices.size();
    if (ver >= 3) {
        buf.insert(buf.end(), (const uint8_t*)&num_verts, (const uint8_t*)&num_verts + 4);
    } else {
        uint16_t num_verts16 = (uint16_t)num_verts;
        buf.insert(buf.end(), (const uint8_t*)&num_verts16, (const uint8_t*)&num_verts16 + 2);
    }

    if (num_verts > 0) {
        const uint8_t* pVData = (const uint8_t*)model.vertices.data();
        buf.insert(buf.end(), pVData, pVData + num_verts * sizeof(O3D_Vertex));
    }

    // Section 0x49: Triangles
    uint8_t sec_tris = O3D_SEC_TRIS;
    buf.push_back(sec_tris);
    uint32_t num_tris = (uint32_t)model.faces.size();
    if (ver >= 3) {
        buf.insert(buf.end(), (const uint8_t*)&num_tris, (const uint8_t*)&num_tris + 4);
    } else {
        uint16_t num_tris16 = (uint16_t)num_tris;
        buf.insert(buf.end(), (const uint8_t*)&num_tris16, (const uint8_t*)&num_tris16 + 2);
    }

    if (ver >= 4 && long_tris) {
        for (const auto& face : model.faces) {
            buf.insert(buf.end(), (const uint8_t*)&face.a, (const uint8_t*)&face.a + 4);
            buf.insert(buf.end(), (const uint8_t*)&face.b, (const uint8_t*)&face.b + 4);
            buf.insert(buf.end(), (const uint8_t*)&face.c, (const uint8_t*)&face.c + 4);
            buf.insert(buf.end(), (const uint8_t*)&face.material_id, (const uint8_t*)&face.material_id + 2);
        }
    } else {
        for (const auto& face : model.faces) {
            uint16_t a = (uint16_t)face.a;
            uint16_t b = (uint16_t)face.b;
            uint16_t c = (uint16_t)face.c;
            uint16_t mid = face.material_id;
            buf.insert(buf.end(), (const uint8_t*)&a, (const uint8_t*)&a + 2);
            buf.insert(buf.end(), (const uint8_t*)&b, (const uint8_t*)&b + 2);
            buf.insert(buf.end(), (const uint8_t*)&c, (const uint8_t*)&c + 2);
            buf.insert(buf.end(), (const uint8_t*)&mid, (const uint8_t*)&mid + 2);
        }
    }

    // Section 0x26: Materials
    uint8_t sec_mat = O3D_SEC_MATERIALS;
    buf.push_back(sec_mat);
    uint16_t num_mats = (uint16_t)model.materials.size();
    buf.insert(buf.end(), (const uint8_t*)&num_mats, (const uint8_t*)&num_mats + 2);

    for (const auto& mat : model.materials) {
        buf.insert(buf.end(), (const uint8_t*)mat.faceColor, (const uint8_t*)mat.faceColor + 16);
        buf.insert(buf.end(), (const uint8_t*)mat.specularColor, (const uint8_t*)mat.specularColor + 12);
        buf.insert(buf.end(), (const uint8_t*)mat.emissiveColor, (const uint8_t*)mat.emissiveColor + 12);
        buf.insert(buf.end(), (const uint8_t*)&mat.power, (const uint8_t*)&mat.power + 4);
        uint8_t tlen = (uint8_t)mat.texFileName.length();
        buf.push_back(tlen);
        if (tlen > 0) {
            buf.insert(buf.end(), mat.texFileName.c_str(), mat.texFileName.c_str() + tlen);
        }
    }

    // Section 0x79: Transform Matrix
    uint8_t sec_matrix = O3D_SEC_TRANSFORM;
    buf.push_back(sec_matrix);
    buf.insert(buf.end(), (const uint8_t*)model.matrix, (const uint8_t*)model.matrix + 64);

    // Section 0x54: Bones (if present)
    if (!model.bones.empty()) {
        uint8_t sec_bones = O3D_SEC_BONES;
        buf.push_back(sec_bones);
        uint16_t num_bones = (uint16_t)model.bones.size();
        buf.insert(buf.end(), (const uint8_t*)&num_bones, (const uint8_t*)&num_bones + 2);
        for (const auto& bone : model.bones) {
            uint8_t blen = (uint8_t)bone.name.length();
            buf.push_back(blen);
            if (blen > 0) buf.insert(buf.end(), bone.name.c_str(), bone.name.c_str() + blen);
            uint16_t wcnt = (uint16_t)bone.weights.size();
            buf.insert(buf.end(), (const uint8_t*)&wcnt, (const uint8_t*)&wcnt + 2);
            for (const auto& w : bone.weights) {
                buf.insert(buf.end(), (const uint8_t*)&w.index, (const uint8_t*)&w.index + 2);
                buf.insert(buf.end(), (const uint8_t*)&w.weight, (const uint8_t*)&w.weight + 4);
            }
        }
    }

    return true;
}

static bool WriteO3DFile(const wchar_t* filePath, const O3D_Model& model) {
    std::vector<uint8_t> buf;
    if (!SerializeO3D(model, buf)) return false;
    FILE* f = _wfopen(filePath, L"wb");
    if (!f) {
        PluginLog("WriteO3DFile: Cannot open destination file: %ls\n", filePath);
        return false;
    }
    fwrite(buf.data(), 1, buf.size(), f);
    fclose(f);
    return true;
}

// -------------------------------------------------------------
// DirectX .X (ASCII) File Reader for OMSI 2 Config Importer
// -------------------------------------------------------------

struct X_NamedMesh {
    std::string name;
    O3D_Model model;
};

struct XTokenizer {
    const char* ptr;
    const char* end;

    XTokenizer(const char* buf, size_t len) : ptr(buf), end(buf + len) {}

    void SkipWhitespaceAndComments() {
        while (ptr < end) {
            char c = *ptr;
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ptr++;
                continue;
            }
            if (c == '#' || (c == '/' && ptr + 1 < end && ptr[1] == '/')) {
                ptr += 2;
                while (ptr < end && *ptr != '\n') ptr++;
                continue;
            }
            if (c == '/' && ptr + 1 < end && ptr[1] == '*') {
                ptr += 2;
                while (ptr + 1 < end && !(ptr[0] == '*' && ptr[1] == '/')) ptr++;
                if (ptr + 1 < end) ptr += 2;
                continue;
            }
            break;
        }
    }

    bool NextValue(std::string& outTok) {
        while (true) {
            SkipWhitespaceAndComments();
            if (ptr >= end) return false;

            char c = *ptr;
            if (c == ';' || c == ',') {
                ptr++;
                continue;
            }
            if (c == '{' || c == '}') {
                outTok.assign(1, c);
                ptr++;
                return true;
            }
            if (c == '"') {
                ptr++;
                const char* start = ptr;
                while (ptr < end && *ptr != '"') ptr++;
                outTok.assign(start, ptr - start);
                if (ptr < end) ptr++;
                return true;
            }

            const char* start = ptr;
            while (ptr < end) {
                char ch = *ptr;
                if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
                    ch == ';' || ch == ',' || ch == '{' || ch == '}' || ch == '"') {
                    break;
                }
                ptr++;
            }
            outTok.assign(start, ptr - start);
            return true;
        }
    }

    float GetFloat() {
        std::string tok;
        if (!NextValue(tok)) return 0.0f;
        return (float)atof(tok.c_str());
    }

    int GetInt() {
        std::string tok;
        if (!NextValue(tok)) return 0;
        return atoi(tok.c_str());
    }

    void SkipBlock() {
        int depth = 1;
        std::string tok;
        while (depth > 0 && NextValue(tok)) {
            if (tok == "{") depth++;
            else if (tok == "}") depth--;
        }
    }
};

static inline void X_MultiplyMatrix4x4(const float* a, const float* b, float* out) {
    float temp[16];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            float s = 0.0f;
            for (int k = 0; k < 4; k++) {
                s += a[r * 4 + k] * b[k * 4 + c];
            }
            temp[r * 4 + c] = s;
        }
    }
    memcpy(out, temp, sizeof(temp));
}

static inline void X_TransformVec3(const float* m, float x, float y, float z, float& ox, float& oy, float& oz) {
    ox = x * m[0] + y * m[4] + z * m[8]  + m[12];
    oy = x * m[1] + y * m[5] + z * m[9]  + m[13];
    oz = x * m[2] + y * m[6] + z * m[10] + m[14];
}

static inline void X_TransformNormal(const float* m, float nx, float ny, float nz, float& onx, float& ony, float& onz) {
    onx = nx * m[0] + ny * m[4] + nz * m[8];
    ony = nx * m[1] + ny * m[5] + nz * m[9];
    onz = nx * m[2] + ny * m[6] + nz * m[10];
    float len = sqrtf(onx * onx + ony * ony + onz * onz);
    if (len > 1e-6f) {
        onx /= len;
        ony /= len;
        onz /= len;
    }
}

static O3D_Material X_ParseMaterial(XTokenizer& tok, const std::string& name) {
    O3D_Material mat;
    mat.faceColor[0] = tok.GetFloat();
    mat.faceColor[1] = tok.GetFloat();
    mat.faceColor[2] = tok.GetFloat();
    mat.faceColor[3] = tok.GetFloat();
    mat.power = tok.GetFloat();
    mat.specularColor[0] = tok.GetFloat();
    mat.specularColor[1] = tok.GetFloat();
    mat.specularColor[2] = tok.GetFloat();
    mat.emissiveColor[0] = tok.GetFloat();
    mat.emissiveColor[1] = tok.GetFloat();
    mat.emissiveColor[2] = tok.GetFloat();

    std::string subTok;
    while (tok.NextValue(subTok)) {
        if (subTok == "}") break;
        if (subTok == "TextureFilename") {
            std::string ob; tok.NextValue(ob);
            tok.NextValue(mat.texFileName);
            while (tok.NextValue(subTok) && subTok != "}");
        } else if (subTok == "{") {
            tok.SkipBlock();
        }
    }
    return mat;
}

static void X_ParseMesh(XTokenizer& tok, const std::string& meshName, const float* transformMatrix,
                        const std::map<std::string, O3D_Material>& globalMaterials,
                        std::vector<X_NamedMesh>& outMeshes) {
    int numVerts = tok.GetInt();
    std::vector<Vector3D> rawPositions(numVerts);
    for (int v = 0; v < numVerts; v++) {
        rawPositions[v].x = tok.GetFloat();
        rawPositions[v].y = tok.GetFloat();
        rawPositions[v].z = tok.GetFloat();
    }

    int numFaces = tok.GetInt();
    struct RawFace {
        std::vector<uint32_t> idx;
    };
    std::vector<RawFace> rawFaces(numFaces);
    for (int f = 0; f < numFaces; f++) {
        int nv = tok.GetInt();
        rawFaces[f].idx.resize(nv);
        for (int k = 0; k < nv; k++) {
            rawFaces[f].idx[k] = (uint32_t)tok.GetInt();
        }
    }

    std::vector<Vector3D> rawNormals;
    std::vector<Vector2D> rawUVs;
    std::vector<O3D_Material> materials;
    std::vector<uint16_t> faceMatIndices;

    std::string subTok;
    while (tok.NextValue(subTok)) {
        if (subTok == "}") break; // end of Mesh
        if (subTok == "MeshNormals") {
            std::string ob; tok.NextValue(ob);
            int nNorms = tok.GetInt();
            rawNormals.resize(nNorms);
            for (int i = 0; i < nNorms; i++) {
                rawNormals[i].x = tok.GetFloat();
                rawNormals[i].y = tok.GetFloat();
                rawNormals[i].z = tok.GetFloat();
            }
            int nFaceNorms = tok.GetInt();
            for (int i = 0; i < nFaceNorms; i++) {
                int nv = tok.GetInt();
                for (int k = 0; k < nv; k++) {
                    tok.GetInt();
                }
            }
            std::string t;
            while (tok.NextValue(t) && t != "}");
        }
        else if (subTok == "MeshTextureCoords") {
            std::string ob; tok.NextValue(ob);
            int nUVs = tok.GetInt();
            rawUVs.resize(nUVs);
            for (int i = 0; i < nUVs; i++) {
                rawUVs[i].x = tok.GetFloat();
                rawUVs[i].y = tok.GetFloat();
            }
            std::string t;
            while (tok.NextValue(t) && t != "}");
        }
        else if (subTok == "MeshMaterialList") {
            std::string ob; tok.NextValue(ob);
            int nMats = tok.GetInt();
            int nFaceMat = tok.GetInt();
            faceMatIndices.resize(nFaceMat);
            for (int i = 0; i < nFaceMat; i++) {
                faceMatIndices[i] = (uint16_t)tok.GetInt();
            }
            std::string mTok;
            while (tok.NextValue(mTok)) {
                if (mTok == "}") break;
                if (mTok == "Material") {
                    std::string mName;
                    tok.NextValue(mName);
                    if (mName != "{") {
                        std::string mb; tok.NextValue(mb);
                    }
                    materials.push_back(X_ParseMaterial(tok, mName));
                } else if (mTok == "{") {
                    std::string refName;
                    tok.NextValue(refName);
                    if (refName != "}") {
                        auto it = globalMaterials.find(refName);
                        if (it != globalMaterials.end()) {
                            materials.push_back(it->second);
                        }
                        std::string closeB;
                        while (tok.NextValue(closeB) && closeB != "}");
                    }
                }
            }
        }
        else if (subTok == "{") {
            tok.SkipBlock();
        }
        else {
            std::string peek;
            if (tok.NextValue(peek)) {
                if (peek == "{") tok.SkipBlock();
            }
        }
    }

    X_NamedMesh xmesh;
    xmesh.name = meshName;
    O3D_Model& model = xmesh.model;

    bool hasTransform = false;
    if (transformMatrix) {
        for (int r = 0; r < 4; r++) {
            for (int c = 0; c < 4; c++) {
                float exp = (r == c) ? 1.0f : 0.0f;
                if (fabs(transformMatrix[r * 4 + c] - exp) > 1e-4f) {
                    hasTransform = true;
                    break;
                }
            }
            if (hasTransform) break;
        }
    }

    model.vertices.resize(numVerts);
    for (int i = 0; i < numVerts; i++) {
        float x = rawPositions[i].x;
        float y = rawPositions[i].y;
        float z = rawPositions[i].z;

        float nx = (i < (int)rawNormals.size()) ? rawNormals[i].x : 0.0f;
        float ny = (i < (int)rawNormals.size()) ? rawNormals[i].y : 1.0f;
        float nz = (i < (int)rawNormals.size()) ? rawNormals[i].z : 0.0f;

        if (hasTransform) {
            float tx, ty, tz;
            X_TransformVec3(transformMatrix, x, y, z, tx, ty, tz);
            x = tx; y = ty; z = tz;

            float tnx, tny, tnz;
            X_TransformNormal(transformMatrix, nx, ny, nz, tnx, tny, tnz);
            nx = tnx; ny = tny; nz = tnz;
        }

        model.vertices[i].position.x = x;
        model.vertices[i].position.y = y;
        model.vertices[i].position.z = z;

        model.vertices[i].normal.x = nx;
        model.vertices[i].normal.y = ny;
        model.vertices[i].normal.z = nz;

        if (i < (int)rawUVs.size()) {
            model.vertices[i].uv = rawUVs[i];
        } else {
            model.vertices[i].uv.x = 0.0f;
            model.vertices[i].uv.y = 0.0f;
        }
    }

    for (size_t f = 0; f < rawFaces.size(); f++) {
        const auto& poly = rawFaces[f].idx;
        if (poly.size() < 3) continue;

        uint16_t matId = (f < faceMatIndices.size()) ? faceMatIndices[f] : 0;
        if (materials.empty()) matId = 0;
        else if (matId >= materials.size()) matId = 0;

        for (size_t k = 2; k < poly.size(); k++) {
            O3D_Face tri;
            tri.a = poly[0];
            tri.b = poly[k - 1];
            tri.c = poly[k];
            tri.material_id = matId;
            model.faces.push_back(tri);
        }
    }

    model.materials = materials;
    model.has_matrix = false;
    memset(model.matrix, 0, sizeof(model.matrix));
    model.matrix[0] = model.matrix[5] = model.matrix[10] = model.matrix[15] = 1.0f;

    outMeshes.push_back(xmesh);
}

static bool ReadXFile(const wchar_t* filePath, std::vector<X_NamedMesh>& outMeshes) {
    outMeshes.clear();
    FILE* f = _wfopen(filePath, L"rb");
    if (!f) {
        PluginLog("ReadXFile: Failed to open '%ls'\n", filePath);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 16) {
        fclose(f);
        return false;
    }

    std::vector<char> buf(fsize + 1);
    fread(buf.data(), 1, fsize, f);
    buf[fsize] = '\0';
    fclose(f);

    if (strncmp(buf.data(), "xof ", 4) != 0) {
        PluginLog("ReadXFile: Invalid .x header in '%ls'\n", filePath);
        return false;
    }

    if (fsize < 16 || buf[8] != 't' || buf[9] != 'x' || buf[10] != 't') {
        PluginLog("ReadXFile: Binary .x files are not supported: '%ls'\n", filePath);
        return false;
    }

    XTokenizer tok(buf.data(), fsize);
    std::string headerTok;
    tok.NextValue(headerTok);

    std::vector<std::vector<float>> matrixStack;
    std::vector<float> ident(16, 0.0f);
    ident[0] = ident[5] = ident[10] = ident[15] = 1.0f;
    matrixStack.push_back(ident);

    std::map<std::string, O3D_Material> globalMaterials;

    std::string token;
    while (tok.NextValue(token)) {
        if (token == "template") {
            std::string tname;
            tok.NextValue(tname);
            if (tname != "{") {
                std::string ob; tok.NextValue(ob);
            }
            tok.SkipBlock();
        }
        else if (token == "Frame") {
            std::string fname;
            tok.NextValue(fname);
            if (fname != "{") {
                std::string ob; tok.NextValue(ob);
            }
            matrixStack.push_back(matrixStack.back());
        }
        else if (token == "FrameTransformMatrix") {
            std::string ob; tok.NextValue(ob);
            float localMat[16];
            for (int i = 0; i < 16; i++) {
                localMat[i] = tok.GetFloat();
            }
            std::string t;
            while (tok.NextValue(t) && t != "}");

            if (matrixStack.size() >= 2) {
                float combined[16];
                X_MultiplyMatrix4x4(localMat, matrixStack[matrixStack.size() - 2].data(), combined);
                memcpy(matrixStack.back().data(), combined, 16 * sizeof(float));
            } else {
                memcpy(matrixStack.back().data(), localMat, 16 * sizeof(float));
            }
        }
        else if (token == "Mesh") {
            std::string mname;
            tok.NextValue(mname);
            if (mname != "{") {
                std::string ob; tok.NextValue(ob);
            } else {
                mname = "Mesh";
            }
            X_ParseMesh(tok, mname, matrixStack.back().data(), globalMaterials, outMeshes);
        }
        else if (token == "Material") {
            std::string mname;
            tok.NextValue(mname);
            if (mname != "{") {
                std::string ob; tok.NextValue(ob);
            } else {
                mname = "Material";
            }
            O3D_Material mat = X_ParseMaterial(tok, mname);
            globalMaterials[mname] = mat;
        }
        else if (token == "}") {
            if (matrixStack.size() > 1) {
                matrixStack.pop_back();
            }
        }
        else if (token == "{") {
            tok.SkipBlock();
        }
        else {
            std::string peek;
            if (tok.NextValue(peek)) {
                if (peek == "{") tok.SkipBlock();
            }
        }
    }

    PluginLog("ReadXFile: Successfully parsed %ls: %u meshes found\n", filePath, (unsigned int)outMeshes.size());
    return !outMeshes.empty();
}


// -------------------------------------------------------------
// Deep Exploration 5.7 SDK Virtual Tables & Structures
// -------------------------------------------------------------

#pragma pack(push, 1)

struct DE_POINT2D {
    float u;
    float v;
};

struct DE_POINT3D {
    float x;
    float y;
    float z;
};

struct DE_MATRIX3D {
    double m[4][4];
};

#pragma pack(pop)

// Forward declarations of host types
typedef void* P_e3_HOST;
typedef void* P_e3_STREAM;
typedef void* P_e3_SCENE;
typedef void* P_e3_NODE;
typedef void* P_e3_MESH;
typedef void* P_e3_MATERIAL;

// Unique GUID for O3D format in Deep Exploration
static const GUID O3D_TYPE_GUID = { 0x19840e3d, 0x4f4d, 0x5349, { 0x32, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01 } };
static const GUID O3D_CFG_TYPE_GUID = { 0x19840e3d, 0x4f4d, 0x5349, { 0x32, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02 } };

// Format Registration structure expected by Deep Exploration (size 0x52 = 82 bytes)
#pragma pack(push, 1)
struct DE_FILETYPE_REG {
    DWORD size;           // 0x00: 0x52 (82 bytes)
    DWORD flags;          // 0x04: 0x22c01 (No options flag)
    const wchar_t* ext;   // 0x08: L"o3d"
    const wchar_t* desc;  // 0x0c: L"OMSI 2 3D Model"
    void* formatInfo[4];  // 0x10..0x1c: 4 pointers from getFormatInfo (or NULL)
    HINSTANCE hInstance;  // 0x20: cookie / hInstance (g_hModule) -> CRITICAL! Checked at 0x1000160d!
    const char* optName;  // 0x24: NULL (strdup'd at 0x100015c8)
    void* callback;       // 0x28: O3D_Callback function pointer
    GUID  guid1;          // 0x2c..0x3b: 16 bytes
    GUID  guid2;          // 0x3c..0x4b: 16 bytes
    BYTE  reserved[6];    // 0x4c..0x51: 6 bytes -> sizeof(DE_FILETYPE_REG) = 0x52 (82 bytes)
};
#pragma pack(pop)

// -------------------------------------------------------------
// 3D Matrix and Vector Mathematics
// -------------------------------------------------------------

static inline void Matrix4x4_Identity(DE_MATRIX3D* out) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            out->m[r][c] = (r == c) ? 1.0 : 0.0;
        }
    }
}

static inline bool Matrix4x4_IsIdentity(const DE_MATRIX3D* m) {
    if (!m) return true;
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            double expVal = (r == c) ? 1.0 : 0.0;
            if (fabs(m->m[r][c] - expVal) > 1e-4) return false;
        }
    }
    return true;
}

// Convert Section 0x79 OMSI matrix to Deep Exploration basis: M_DE = S * M_OMSI * S
static inline void OmsiMatrixToDEMatrix(const float* omsiMat, DE_MATRIX3D* deMat) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            int srcR = (r == 1) ? 2 : ((r == 2) ? 1 : r);
            int srcC = (c == 1) ? 2 : ((c == 2) ? 1 : c);
            deMat->m[r][c] = (double)omsiMat[srcR * 4 + srcC];
        }
    }
}

// Convert Deep Exploration matrix to OMSI Section 0x79: M_OMSI = S * M_DE * S
static inline void DEMatrixToOmsiMatrix(const DE_MATRIX3D* deMat, float* omsiMat) {
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            int srcR = (r == 1) ? 2 : ((r == 2) ? 1 : r);
            int srcC = (c == 1) ? 2 : ((c == 2) ? 1 : c);
            omsiMat[r * 4 + c] = (float)deMat->m[srcR][srcC];
        }
    }
}

// Invert 4x4 affine row-vector matrix:
// [ R   0 ]
// [ T   1 ]
// Inverse:
// [ R^-1      0 ]
// [ -T*R^-1   1 ]
static bool Matrix4x4_InvertAffine(const DE_MATRIX3D* in, DE_MATRIX3D* out) {
    double R[3][3];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            R[i][j] = in->m[i][j];
        }
    }

    double det = R[0][0] * (R[1][1] * R[2][2] - R[1][2] * R[2][1])
               - R[0][1] * (R[1][0] * R[2][2] - R[1][2] * R[2][0])
               + R[0][2] * (R[1][0] * R[2][1] - R[1][1] * R[2][0]);

    if (fabs(det) < 1e-9) {
        Matrix4x4_Identity(out);
        return false;
    }

    double invdet = 1.0 / det;
    double invR[3][3];
    invR[0][0] =  (R[1][1] * R[2][2] - R[1][2] * R[2][1]) * invdet;
    invR[0][1] = -(R[0][1] * R[2][2] - R[0][2] * R[2][1]) * invdet;
    invR[0][2] =  (R[0][1] * R[1][2] - R[0][2] * R[1][1]) * invdet;

    invR[1][0] = -(R[1][0] * R[2][2] - R[1][2] * R[2][0]) * invdet;
    invR[1][1] =  (R[0][0] * R[2][2] - R[0][2] * R[2][0]) * invdet;
    invR[1][2] = -(R[0][0] * R[1][2] - R[0][2] * R[1][0]) * invdet;

    invR[2][0] =  (R[1][0] * R[2][1] - R[1][1] * R[2][0]) * invdet;
    invR[2][1] = -(R[0][0] * R[2][1] - R[0][1] * R[2][0]) * invdet;
    invR[2][2] =  (R[0][0] * R[1][1] - R[0][1] * R[1][0]) * invdet;

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            out->m[i][j] = invR[i][j];
        }
        out->m[i][3] = 0.0;
    }

    double Tx = in->m[3][0];
    double Ty = in->m[3][1];
    double Tz = in->m[3][2];

    out->m[3][0] = -(Tx * invR[0][0] + Ty * invR[1][0] + Tz * invR[2][0]);
    out->m[3][1] = -(Tx * invR[0][1] + Ty * invR[1][1] + Tz * invR[2][1]);
    out->m[3][2] = -(Tx * invR[0][2] + Ty * invR[1][2] + Tz * invR[2][2]);
    out->m[3][3] = 1.0;

    return true;
}

static inline void Matrix4x4_TransformPoint(const DE_MATRIX3D* m, double inX, double inY, double inZ, double& outX, double& outY, double& outZ) {
    outX = inX * m->m[0][0] + inY * m->m[1][0] + inZ * m->m[2][0] + m->m[3][0];
    outY = inX * m->m[0][1] + inY * m->m[1][1] + inZ * m->m[2][1] + m->m[3][1];
    outZ = inX * m->m[0][2] + inY * m->m[1][2] + inZ * m->m[2][2] + m->m[3][2];
}

static inline void Matrix4x4_TransformNormal(const DE_MATRIX3D* m, double inX, double inY, double inZ, double& outX, double& outY, double& outZ) {
    double tx = inX * m->m[0][0] + inY * m->m[1][0] + inZ * m->m[2][0];
    double ty = inX * m->m[0][1] + inY * m->m[1][1] + inZ * m->m[2][1];
    double tz = inX * m->m[0][2] + inY * m->m[1][2] + inZ * m->m[2][2];
    double len = sqrt(tx * tx + ty * ty + tz * tz);
    if (len > 1e-6) {
        outX = tx / len;
        outY = ty / len;
        outZ = tz / len;
    } else {
        outX = inX; outY = inY; outZ = inZ;
    }
}

// -------------------------------------------------------------
// Deep Exploration VTable Helpers
// -------------------------------------------------------------

static inline bool Stream_GetFileNameW(P_e3_STREAM stream, wchar_t* outBuf, int maxLen) {
    if (!stream) return false;
    void** vt = *(void***)stream;
    typedef bool (__stdcall *Func)(void*, wchar_t*, int, unsigned int);
    Func f = (Func)vt[37]; // vt[37] writes UTF-16 wchar_t
    return f(stream, outBuf, maxLen, 1);
}

static inline bool Stream_ReadData(P_e3_STREAM stream, void* buf, int bytes) {
    if (!stream) return false;
    void** vt = *(void***)stream;
    typedef bool (__stdcall *Func)(void*, void*, int, int);
    Func f = (Func)vt[50];
    return f(stream, buf, 1, bytes);
}

static inline unsigned int Stream_Write(P_e3_STREAM stream, const void* buf, unsigned int bytes) {
    if (!stream) return 0;
    void** vt = *(void***)stream;
    typedef unsigned int (__stdcall *Func)(void*, const void*, unsigned int);
    Func f = (Func)vt[19]; // vt[19] = 0x10017cb3: Write(void* stream, const void* buf, unsigned int size)
    return f(stream, buf, bytes);
}

static inline int Stream_GetSize(P_e3_STREAM stream) {
    if (!stream) return 0;
    void** vt = *(void***)stream;
    typedef int (__stdcall *Func)(void*);
    Func f = (Func)vt[16];
    return f(stream);
}

static inline bool Stream_Reset(P_e3_STREAM stream) {
    if (!stream) return false;
    void** vt = *(void***)stream;
    typedef bool (__stdcall *Func)(void*);
    Func f = (Func)vt[24];
    return f(stream);
}

static inline bool Stream_IsEOF(P_e3_STREAM stream) {
    if (!stream) return true;
    void** vt = *(void***)stream;
    typedef bool (__stdcall *Func)(void*);
    Func f = (Func)vt[25];
    return f(stream);
}

static inline void Node_SetNameA(P_e3_NODE node, const char* name) {
    if (!node) return;
    void** vt = *(void***)node;
    typedef bool (__stdcall *Func)(void*, const char*);
    Func f = (Func)vt[21];
    f(node, name);
}

static inline P_e3_NODE Scene_CreateMeshChild(P_e3_SCENE scene, const char* name) {
    if (!scene) return NULL;
    void** vt = *(void***)scene;
    typedef P_e3_NODE (__stdcall *Func)(void*, unsigned int, const char*, const char*);
    Func f = (Func)vt[46];
    P_e3_NODE node = f(scene, 0, NULL, "e3mesh");
    if (node && name) {
        Node_SetNameA(node, name);
    }
    return node;
}

static inline P_e3_MATERIAL Scene_CreateMaterial(P_e3_SCENE scene) {
    if (!scene) return NULL;
    void** vt = *(void***)scene;
    typedef P_e3_MATERIAL (__stdcall *Func)(void*, unsigned int);
    Func f = (Func)vt[81];
    return f(scene, 0);
}

// In e3_NODE vtable:
// vt[38] = 0x10093b7e: ?SetMatrix@e3_NODE@@UAG_NPBUMATRIX3D@@_N@Z
static inline bool Node_SetMatrix(P_e3_NODE node, const DE_MATRIX3D* mat, bool isPivot = false) {
    if (!node) return false;
    void** vt = *(void***)node;
    typedef bool (__stdcall *Func)(void*, const void*, bool);
    Func f = (Func)vt[38];
    return f(node, mat, isPivot);
}

// In e3_NODE vtable:
// vt[39] = 0x1009412c: ?GetMatrix@e3_NODE@@UAG_NPAUMATRIX3D@@_N@Z
static inline bool Node_GetMatrix(P_e3_NODE node, DE_MATRIX3D* mat, bool isPivot = false) {
    if (!node) return false;
    void** vt = *(void***)node;
    typedef bool (__stdcall *Func)(void*, void*, bool);
    Func f = (Func)vt[39];
    return f(node, mat, isPivot);
}

// In e3_NODE vtable:
// vt[40] = 0x100940ab: ?GetWorldMatrix@e3_NODE@@UAG_NPAUMATRIX3D@@I@Z
static inline bool Node_GetWorldMatrix(P_e3_NODE node, DE_MATRIX3D* mat) {
    if (!node) return false;
    void** vt = *(void***)node;
    typedef bool (__stdcall *Func)(void*, void*, unsigned int);
    Func f = (Func)vt[40];
    return f(node, mat, 1);
}

static inline P_e3_MESH Node_GetMesh(P_e3_NODE node) {
    if (!node || IsBadReadPtr(node, 0x70)) return NULL;
    return *(P_e3_MESH*)((char*)node + 0x60);
}

// Safe check: verify that an object pointer is an e3_mesh by checking vt[5] -> GetInterfaceName
static inline bool IsMeshObject(void* obj) {
    if (!obj || IsBadReadPtr(obj, sizeof(void*))) return false;
    void** vt = *(void***)obj;
    if (!vt || IsBadReadPtr(vt, 10 * sizeof(void*))) return false;
    void* pFunc = vt[5]; // ?GetInterfaceName@TOBJ3D@@UAGPBDXZ
    if (!pFunc || IsBadCodePtr((FARPROC)pFunc)) return false;

    typedef const char* (__stdcall *GetNameFunc)(void*);
    GetNameFunc getName = (GetNameFunc)pFunc;
    const char* name = getName(obj);
    if (!name || IsBadReadPtr(name, 7)) return false;
    return (strcmp(name, "e3_mesh") == 0);
}

static inline void Mesh_SetMaterial(P_e3_MESH mesh, P_e3_MATERIAL mat) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*, void*);
    Func f = (Func)vt[60];
    f(mesh, mat);
}

static inline void Mesh_SetFaceSize(P_e3_MESH mesh, unsigned int faceIdx, unsigned short vertCount) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef void* (__stdcall *Func)(void*, unsigned int, unsigned short);
    Func f = (Func)vt[64];
    f(mesh, faceIdx, vertCount);
}

static inline void Mesh_CreatePoints(P_e3_MESH mesh, unsigned int count) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*, unsigned int, bool);
    Func f = (Func)vt[69];
    f(mesh, count, true);
}

static inline void Mesh_CreateTPoints(P_e3_MESH mesh, unsigned int count) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*, unsigned int, bool);
    Func f = (Func)vt[70];
    f(mesh, count, true);
}

static inline void Mesh_CreateNPoints(P_e3_MESH mesh, unsigned int count) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*, unsigned int, bool);
    Func f = (Func)vt[71];
    f(mesh, count, true);
}

static inline void Mesh_CreateFaces(P_e3_MESH mesh, unsigned int count) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*, unsigned int, int, bool);
    Func f = (Func)vt[73];
    f(mesh, count, -1, true);
}

static inline void Mesh_CreateTFaces(P_e3_MESH mesh) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*, bool, bool);
    Func f = (Func)vt[74];
    f(mesh, true, true);
}

static inline void Mesh_CreateNFaces(P_e3_MESH mesh) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*, bool, bool);
    Func f = (Func)vt[75];
    f(mesh, true, true);
}

static inline void Mesh_CreateDefTFaces(P_e3_MESH mesh) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*);
    Func f = (Func)vt[77];
    f(mesh);
}

static inline void Mesh_CreateFaceMaterials(P_e3_MESH mesh) {
    if (!mesh) return;
    void** vt = *(void***)mesh;
    typedef unsigned int (__stdcall *Func)(void*);
    Func f = (Func)vt[78];
    f(mesh);
}

static inline void Material_SetNameA(P_e3_MATERIAL mat, const char* name) {
    if (!mat) return;
    void** vt = *(void***)mat;
    typedef bool (__stdcall *Func)(void*, const char*);
    Func f = (Func)vt[21];
    f(mat, name);
}

static inline void Material_SetParam(P_e3_MATERIAL mat, int paramId, unsigned int value, unsigned int type) {
    if (!mat) return;
    void** vt = *(void***)mat;
    typedef unsigned int (__stdcall *Func)(void*, int, unsigned int, unsigned int);
    Func f = (Func)vt[9];
    f(mat, paramId, value, type);
}

static inline unsigned int Material_GetParam(P_e3_MATERIAL mat, int paramId, unsigned int value, unsigned int type) {
    if (!mat) return 0;
    void** vt = *(void***)mat;
    typedef unsigned int (__stdcall *Func)(void*, int, unsigned int, unsigned int);
    Func f = (Func)vt[10];
    return f(mat, paramId, value, type);
}

// -------------------------------------------------------------
// Plugin Import Implementation
// -------------------------------------------------------------

// Map to preserve original transformation matrices (animation pivots)
static std::map<void*, std::vector<float>> s_originalMatrix;
// Map to preserve original texture file names for materials (to prevent loss of Cyrillic/encoding on export)
static std::map<void*, std::string> s_originalTexName;
// Map to preserve original specular power (DE clamps power < 2.0 to 2.0 on GL prepare)
static std::map<void*, float> s_originalPower;
static std::vector<float> s_lastImportedMatrix;
static bool s_hasLastImportedMatrix = false;

struct SceneMaterialCache {
    std::map<std::string, P_e3_MATERIAL> materials;
    std::map<std::string, int> nameCounts;
    bool deduplicateAcrossMeshes = true;
};

static inline uint32_t FloatToBits(float f) {
    if (f == 0.0f) f = 0.0f; // normalize -0.0f to +0.0f
    uint32_t u = 0;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static std::string BuildMaterialCacheKey(const O3D_Material& mat, const char* fallbackName) {
    char buf[256];
    snprintf(buf, sizeof(buf),
             "|%08x,%08x,%08x,%08x|%08x,%08x,%08x|%08x,%08x,%08x|%08x",
             FloatToBits(mat.faceColor[0]), FloatToBits(mat.faceColor[1]),
             FloatToBits(mat.faceColor[2]), FloatToBits(mat.faceColor[3]),
             FloatToBits(mat.specularColor[0]), FloatToBits(mat.specularColor[1]), FloatToBits(mat.specularColor[2]),
             FloatToBits(mat.emissiveColor[0]), FloatToBits(mat.emissiveColor[1]), FloatToBits(mat.emissiveColor[2]),
             FloatToBits(mat.power));
    if (!mat.texFileName.empty()) {
        return mat.texFileName + buf;
    }
    return std::string("__notex__") + (fallbackName ? fallbackName : "") + buf;
}

static std::vector<std::wstring> GetCandidateWideStrings(const std::string& str) {
    std::vector<std::wstring> candidates;
    if (str.empty()) return candidates;

    std::string cleanStr = str;
    while (!cleanStr.empty() && ((unsigned char)cleanStr.back() == '\0' || cleanStr.back() == ' ' || 
           cleanStr.back() == '\r' || cleanStr.back() == '\n' || cleanStr.back() == '\t' ||
           cleanStr.back() == '"' || cleanStr.back() == (char)39)) {
        cleanStr.pop_back();
    }
    size_t start = 0;
    while (start < cleanStr.size() && (cleanStr[start] == ' ' || cleanStr[start] == '\t' || 
           cleanStr[start] == '"' || cleanStr[start] == (char)39)) {
        start++;
    }
    if (start > 0) cleanStr.erase(0, start);
    if (cleanStr.empty()) return candidates;

    auto tryAddCodePage = [&](UINT cp, DWORD flags) {
        int wlen = MultiByteToWideChar(cp, flags, cleanStr.c_str(), (int)cleanStr.length(), NULL, 0);
        if (wlen > 0) {
            std::vector<wchar_t> wbuf(wlen + 1, 0);
            if (MultiByteToWideChar(cp, flags, cleanStr.c_str(), (int)cleanStr.length(), wbuf.data(), wlen) > 0) {
                std::wstring ws(wbuf.data());
                for (auto& ch : ws) {
                    if (ch == L'/') ch = L'\\';
                }
                if (std::find(candidates.begin(), candidates.end(), ws) == candidates.end()) {
                    candidates.push_back(ws);
                }
            }
        }
    };

    // 1. Try system ANSI codepage
    tryAddCodePage(CP_ACP, 0);

    // 2. Try Windows-1251 (Cyrillic: Ukrainian, Bulgarian, etc.)
    tryAddCodePage(1251, 0);

    // 3. Try Windows-1252 (Western European: German, French, Spanish)
    tryAddCodePage(1252, 0);

    // 4. Try Windows-1250 (Central European: Polish, Czech, Slovak, Hungarian)
    tryAddCodePage(1250, 0);

    // 5. Try UTF-8 (Universal: Chinese, Japanese, Arabic, Umlauts, Cyrillic, etc.)
    tryAddCodePage(CP_UTF8, MB_ERR_INVALID_CHARS);

    // 6. Try CP936 (Simplified Chinese GBK)
    tryAddCodePage(936, 0);

    // 7. Try CP932 (Japanese Shift-JIS)
    tryAddCodePage(932, 0);

    // 8. Try Windows-1256 (Arabic)
    tryAddCodePage(1256, 0);

    // 9. Try CP866 (OEM Cyrillic)
    tryAddCodePage(866, 0);

    return candidates;
}

static bool ImportMeshToScene(P_e3_SCENE scene, const O3D_Model& model, const char* nodeName,
                             const wchar_t* modelDir, const wchar_t* baseDir, bool preservePivot,
                             SceneMaterialCache& matCache) {
    // Create child node with mesh in scene
    P_e3_NODE node = Scene_CreateMeshChild(scene, nodeName);
    if (!node) {
        PluginLog("ImportMeshToScene: Scene_CreateMeshChild failed for '%s'\n", nodeName);
        return false;
    }

    P_e3_MESH mesh = Node_GetMesh(node);
    if (!mesh) {
        PluginLog("ImportMeshToScene: Node_GetMesh failed for '%s'\n", nodeName);
        return false;
    }

    // 1. Create and configure materials in scene
    std::vector<P_e3_MATERIAL> deMaterials;

    if (model.materials.empty()) {
        P_e3_MATERIAL mat = NULL;
        if (matCache.deduplicateAcrossMeshes) {
            auto it = matCache.materials.find("__default__");
            if (it != matCache.materials.end()) {
                mat = it->second;
            }
        }
        if (!mat) {
            mat = Scene_CreateMaterial(scene);
            if (mat) {
                int count = ++matCache.nameCounts["defaultmaterial"];
                char defName[64];
                if (count > 1) {
                    snprintf(defName, sizeof(defName), "DefaultMaterial_%d", count - 1);
                } else {
                    strcpy(defName, "DefaultMaterial");
                }
                Material_SetNameA(mat, defName);
                float defDiff[3] = { 0.8f, 0.8f, 0.8f };
                Material_SetParam(mat, 0xc9, (unsigned int)defDiff, 1);
                if (matCache.deduplicateAcrossMeshes) {
                    matCache.materials["__default__"] = mat;
                }
            }
        }
        if (mat) deMaterials.push_back(mat);
    } else {
        std::vector<std::pair<std::string, P_e3_MATERIAL>> pendingCacheEntries;
        for (size_t m = 0; m < model.materials.size(); m++) {
            const auto& o3dMat = model.materials[m];
            char mName[MAX_PATH];
            std::vector<std::wstring> cands = GetCandidateWideStrings(o3dMat.texFileName);
            if (!cands.empty()) {
                const wchar_t* pSlashW = wcsrchr(cands[0].c_str(), L'\\');
                if (!pSlashW) pSlashW = wcsrchr(cands[0].c_str(), L'/');
                const wchar_t* baseW = pSlashW ? (pSlashW + 1) : cands[0].c_str();
                WideCharToMultiByte(CP_ACP, 0, baseW, -1, mName, sizeof(mName), NULL, NULL);
                mName[sizeof(mName) - 1] = '\0';
            } else if (!o3dMat.texFileName.empty()) {
                const char* pSlashM = strrchr(o3dMat.texFileName.c_str(), '\\');
                if (!pSlashM) pSlashM = strrchr(o3dMat.texFileName.c_str(), '/');
                const char* base = pSlashM ? (pSlashM + 1) : o3dMat.texFileName.c_str();
                strncpy(mName, base, sizeof(mName) - 1);
                mName[sizeof(mName) - 1] = '\0';
            } else {
                snprintf(mName, sizeof(mName), "Material_%u", (unsigned int)m);
            }

            // Key cache by texture filename AND all O3D material parameters (Diffuse, Specular, Emissive, Power)
            // so materials with the same texture but different properties are NEVER merged.
            std::string cacheKey = BuildMaterialCacheKey(o3dMat, mName);
            if (matCache.deduplicateAcrossMeshes) {
                auto it = matCache.materials.find(cacheKey);
                if (it != matCache.materials.end() && it->second) {
                    deMaterials.push_back(it->second);
                    continue;
                }
            }

            P_e3_MATERIAL mat = Scene_CreateMaterial(scene);
            if (mat) {
                if (!o3dMat.texFileName.empty()) {
                    s_originalTexName[mat] = o3dMat.texFileName;
                }
                s_originalPower[mat] = o3dMat.power;

                // Ensure unique Deep Exploration material name (prevents name collision in DE UI and external exporters)
                std::string lowerName = mName;
                for (size_t k = 0; k < lowerName.size(); k++) {
                    if (lowerName[k] >= 'A' && lowerName[k] <= 'Z') {
                        lowerName[k] = (char)(lowerName[k] + ('a' - 'A'));
                    }
                }
                int nameCount = ++matCache.nameCounts[lowerName];
                char uniqueName[MAX_PATH];
                if (nameCount > 1) {
                    snprintf(uniqueName, sizeof(uniqueName), "%s_%d", mName, nameCount - 1);
                } else {
                    strncpy(uniqueName, mName, sizeof(uniqueName) - 1);
                    uniqueName[sizeof(uniqueName) - 1] = '\0';
                }
                Material_SetNameA(mat, uniqueName);

                // Diffuse Color (0xc9, type 1: 3 floats)
                Material_SetParam(mat, 0xc9, (unsigned int)o3dMat.faceColor, 1);

                // Opacity / Alpha (0xd2, type 3: 1 float)
                float alpha = o3dMat.faceColor[3];
                Material_SetParam(mat, 0xd2, (unsigned int)&alpha, 3);

                // Specular Color (0xca, type 1: 3 floats)
                Material_SetParam(mat, 0xca, (unsigned int)o3dMat.specularColor, 1);

                // Emissive Color (0xd7, type 1: 3 floats)
                Material_SetParam(mat, 0xd7, (unsigned int)o3dMat.emissiveColor, 1);

                // Specular Power (0xe0: Power, type 3: 1 float)
                Material_SetParam(mat, 0xe0, (unsigned int)&o3dMat.power, 3);

                // Texture map (0x4008: string, 0x4001: flags)
                if (!o3dMat.texFileName.empty()) {
                    std::string finalTexPath = o3dMat.texFileName;
                    bool found = false;

                    const wchar_t* dirsToCheck[] = { modelDir, baseDir };

                    auto tryFindTexture = [&](const std::wstring& wsCandidate, std::string& outFinalPath) -> bool {
                        if (wsCandidate.empty()) return false;

                        const wchar_t* pWsSlash = wcsrchr(wsCandidate.c_str(), L'\\');
                        const wchar_t* wsBase = pWsSlash ? (pWsSlash + 1) : wsCandidate.c_str();

                        for (const wchar_t* d : dirsToCheck) {
                            if (!d || d[0] == L'\0') continue;

                            const wchar_t* subDirsCandidate[] = {
                                L"%ls\\%ls",
                                L"%ls\\Texture\\%ls",
                                L"%ls\\texture\\%ls",
                                L"%ls\\..\\Texture\\%ls",
                                L"%ls\\..\\texture\\%ls",
                                L"%ls\\..\\..\\Texture\\%ls",
                                L"%ls\\..\\..\\texture\\%ls",
                                L"%ls\\..\\..\\..\\Texture\\%ls",
                                L"%ls\\..\\..\\..\\texture\\%ls"
                            };

                            for (const auto* fmt : subDirsCandidate) {
                                wchar_t candidate[MAX_PATH];
                                swprintf(candidate, MAX_PATH, fmt, d, wsCandidate.c_str());
                                if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
                                    wchar_t fullCandidate[MAX_PATH] = {0};
                                    if (GetFullPathNameW(candidate, MAX_PATH, fullCandidate, NULL) == 0) {
                                        wcscpy(fullCandidate, candidate);
                                    }
                                    BOOL usedDefault = FALSE;
                                    char cBuf[MAX_PATH] = {0};
                                    WideCharToMultiByte(CP_ACP, 0, fullCandidate, -1, cBuf, MAX_PATH, "?", &usedDefault);
                                    if (!usedDefault) {
                                        outFinalPath = cBuf;
                                    } else {
                                        wchar_t shortCandidate[MAX_PATH] = {0};
                                        if (GetShortPathNameW(fullCandidate, shortCandidate, MAX_PATH) > 0) {
                                            WideCharToMultiByte(CP_ACP, 0, shortCandidate, -1, cBuf, MAX_PATH, NULL, NULL);
                                            outFinalPath = cBuf;
                                        } else {
                                            outFinalPath = cBuf;
                                        }
                                    }
                                    return true;
                                }
                            }

                            if (wsBase != wsCandidate.c_str()) {
                                const wchar_t* subDirsBase[] = {
                                    L"%ls\\Texture\\%ls",
                                    L"%ls\\texture\\%ls",
                                    L"%ls\\..\\Texture\\%ls",
                                    L"%ls\\..\\texture\\%ls",
                                    L"%ls\\..\\..\\Texture\\%ls",
                                    L"%ls\\..\\..\\texture\\%ls",
                                    L"%ls\\..\\..\\..\\Texture\\%ls",
                                    L"%ls\\..\\..\\..\\texture\\%ls"
                                };
                                for (const auto* fmt : subDirsBase) {
                                    wchar_t candidate[MAX_PATH];
                                    swprintf(candidate, MAX_PATH, fmt, d, wsBase);
                                    if (GetFileAttributesW(candidate) != INVALID_FILE_ATTRIBUTES) {
                                        wchar_t fullCandidate[MAX_PATH] = {0};
                                        if (GetFullPathNameW(candidate, MAX_PATH, fullCandidate, NULL) == 0) {
                                            wcscpy(fullCandidate, candidate);
                                        }
                                        BOOL usedDefault = FALSE;
                                        char cBuf[MAX_PATH] = {0};
                                        WideCharToMultiByte(CP_ACP, 0, fullCandidate, -1, cBuf, MAX_PATH, "?", &usedDefault);
                                        if (!usedDefault) {
                                            outFinalPath = cBuf;
                                        } else {
                                            wchar_t shortCandidate[MAX_PATH] = {0};
                                            if (GetShortPathNameW(fullCandidate, shortCandidate, MAX_PATH) > 0) {
                                                WideCharToMultiByte(CP_ACP, 0, shortCandidate, -1, cBuf, MAX_PATH, NULL, NULL);
                                                outFinalPath = cBuf;
                                            } else {
                                                outFinalPath = cBuf;
                                            }
                                        }
                                        return true;
                                    }
                                }
                            }
                        }
                        return false;
                    };

                    // 1. Pass 1: Try exact filename and extension
                    for (const auto& wsCandidate : cands) {
                        if (tryFindTexture(wsCandidate, finalTexPath)) {
                            found = true;
                            break;
                        }
                    }

                    // 2. Pass 2: Fallback to common OMSI texture extensions if exact file not found
                    if (!found) {
                        static const wchar_t* fallbackExts[] = {
                            L".dds", L".tga", L".bmp", L".png", L".jpg", L".jpeg"
                        };

                        for (const auto& wsCandidate : cands) {
                            if (wsCandidate.empty()) continue;

                            const wchar_t* pDot = wcsrchr(wsCandidate.c_str(), L'.');
                            const wchar_t* pSlash = wcsrchr(wsCandidate.c_str(), L'\\');
                            if (pDot && pSlash && pDot < pSlash) pDot = NULL;

                            std::wstring stem = pDot ? wsCandidate.substr(0, pDot - wsCandidate.c_str()) : wsCandidate;
                            const wchar_t* origExt = pDot ? pDot : L"";

                            for (const wchar_t* ext : fallbackExts) {
                                if (origExt[0] != L'\0' && _wcsicmp(origExt, ext) == 0) {
                                    continue;
                                }

                                std::wstring altCandidate = stem + ext;
                                if (tryFindTexture(altCandidate, finalTexPath)) {
                                    found = true;
                                    PluginLog("ImportMeshToScene: Exact texture '%ls' not found, using fallback '%ls' (path: '%s')\n",
                                              wsCandidate.c_str(), altCandidate.c_str(), finalTexPath.c_str());
                                    break;
                                }
                            }
                            if (found) break;
                        }
                    }

                    if (!found && !cands.empty()) {
                        char cBuf[MAX_PATH] = {0};
                        BOOL usedDefault = FALSE;
                        WideCharToMultiByte(CP_ACP, 0, cands[0].c_str(), -1, cBuf, MAX_PATH, "?", &usedDefault);
                        if (!usedDefault) {
                            finalTexPath = cBuf;
                        }
                    }

                    PluginLog("ImportMeshToScene: Material '%s' (tex='%s') -> finalTex='%s' (found=%d)\n",
                              uniqueName, o3dMat.texFileName.c_str(), finalTexPath.c_str(), found ? 1 : 0);

                    Material_SetParam(mat, 0x4008, (unsigned int)finalTexPath.c_str(), 0xc);
                    unsigned int flags = Material_GetParam(mat, 0x4001, 0, 1);
                    Material_SetParam(mat, 0x4001, flags | 8, 1); // Enable texture mapping
                }

                pendingCacheEntries.push_back(std::make_pair(cacheKey, mat));
                deMaterials.push_back(mat);
            }
        }
        if (matCache.deduplicateAcrossMeshes) {
            for (const auto& entry : pendingCacheEntries) {
                if (matCache.materials.find(entry.first) == matCache.materials.end()) {
                    matCache.materials[entry.first] = entry.second;
                }
            }
        }
    }

    uint32_t numVerts = (uint32_t)model.vertices.size();
    uint32_t numFaces = (uint32_t)model.faces.size();

    // Allocate geometry buffers
    Mesh_CreatePoints(mesh, numVerts);
    Mesh_CreateTPoints(mesh, numVerts);
    Mesh_CreateNPoints(mesh, numVerts);
    Mesh_CreateFaces(mesh, numFaces);
    Mesh_CreateFaceMaterials(mesh);

    DE_POINT3D* pPoints = *(DE_POINT3D**)((char*)mesh + 0x54);
    DE_POINT2D* pUVs    = *(DE_POINT2D**)((char*)mesh + 0x60);
    DE_POINT3D* pNorms  = *(DE_POINT3D**)((char*)mesh + 0x68);

    // Pivot handling:
    // Section 0x79 in OMSI stores the pivot origin (e.g. wheel axle center, door hinge).
    // The vertex positions in OMSI are in vehicle world coordinates.
    // In Deep Exploration:
    // We set the node's transform matrix to dePivotMat.
    // To keep vertices in their exact vehicle world position when rendered (V_world = V_local * dePivotMat),
    // the local mesh vertices must be relative to the pivot: V_local = V_world * invPivotMat.
    DE_MATRIX3D dePivotMat;
    Matrix4x4_Identity(&dePivotMat);
    bool hasPivot = false;

    if (model.has_matrix && preservePivot) {
        OmsiMatrixToDEMatrix(model.matrix, &dePivotMat);
        hasPivot = !Matrix4x4_IsIdentity(&dePivotMat);
    }

    DE_MATRIX3D invPivotMat;
    Matrix4x4_Identity(&invPivotMat);
    if (hasPivot) {
        Matrix4x4_InvertAffine(&dePivotMat, &invPivotMat);
        PluginLog("DoImport: Non-identity pivot detected: translation=(%.4f, %.4f, %.4f)\n",
                  dePivotMat.m[3][0], dePivotMat.m[3][1], dePivotMat.m[3][2]);
    }

    for (uint32_t i = 0; i < numVerts; i++) {
        // Coordinate transformation:
        // OMSI (Left-Handed: X=Right, Y=Up, Z=Forward) ->
        // Deep Exploration (Right-Handed: X=Right, Y=Forward, Z=Up)
        double wx = model.vertices[i].position.x;
        double wy = model.vertices[i].position.z; // Forward -> Y
        double wz = model.vertices[i].position.y; // Up -> Z

        double wnx = model.vertices[i].normal.x;
        double wny = model.vertices[i].normal.z;
        double wnz = model.vertices[i].normal.y;

        if (hasPivot) {
            // Transform from world to local coordinates relative to pivot
            double lx, ly, lz;
            Matrix4x4_TransformPoint(&invPivotMat, wx, wy, wz, lx, ly, lz);
            wx = lx; wy = ly; wz = lz;

            double lnx, lny, lnz;
            Matrix4x4_TransformNormal(&invPivotMat, wnx, wny, wnz, lnx, lny, lnz);
            wnx = lnx; wny = lny; wnz = lnz;
        }

        if (pPoints) {
            pPoints[i].x = (float)wx;
            pPoints[i].y = (float)wy;
            pPoints[i].z = (float)wz;
        }
        if (pNorms) {
            pNorms[i].x = (float)wnx;
            pNorms[i].y = (float)wny;
            pNorms[i].z = (float)wnz;
        }
        if (pUVs) {
            // Vertical unwrap mirroring fix (DirectX V=0 top vs Deep Exploration V=0 bottom):
            pUVs[i].u = model.vertices[i].uv.x;
            pUVs[i].v = 1.0f - model.vertices[i].uv.y;
        }
    }

    // Set up face vertices and material assignments
    // Note: swap b <-> c because coordinate system reflection det = -1 reverses winding
    int** pFaces             = *(int***)((char*)mesh + 0x90);
    P_e3_MATERIAL* pFaceMats = *(P_e3_MATERIAL**)((char*)mesh + 0x8c);
    for (uint32_t i = 0; i < numFaces; i++) {
        Mesh_SetFaceSize(mesh, i, 3);
        if (pFaces && pFaces[i]) {
            pFaces[i][0] = (int)model.faces[i].a;
            pFaces[i][1] = (int)model.faces[i].c;
            pFaces[i][2] = (int)model.faces[i].b;
        }
        if (pFaceMats) {
            uint16_t mId = model.faces[i].material_id;
            if (mId < deMaterials.size()) {
                pFaceMats[i] = deMaterials[mId];
            } else if (!deMaterials.empty()) {
                pFaceMats[i] = deMaterials[0];
            } else {
                pFaceMats[i] = NULL;
            }
        }
    }

    // Link UVs and normals to faces
    Mesh_CreateTFaces(mesh);
    Mesh_CreateNFaces(mesh);
    Mesh_CreateDefTFaces(mesh);

    int** pTFaces = *(int***)((char*)mesh + 0x94);
    int** pNFaces = *(int***)((char*)mesh + 0x98);
    for (uint32_t i = 0; i < numFaces; i++) {
        if (pTFaces && pTFaces[i]) {
            pTFaces[i][0] = (int)model.faces[i].a;
            pTFaces[i][1] = (int)model.faces[i].c;
            pTFaces[i][2] = (int)model.faces[i].b;
        }
        if (pNFaces && pNFaces[i]) {
            pNFaces[i][0] = (int)model.faces[i].a;
            pNFaces[i][1] = (int)model.faces[i].c;
            pNFaces[i][2] = (int)model.faces[i].b;
        }
    }

    // Assign default fallback material to mesh without deleting pFaceMats
    if (!deMaterials.empty()) {
        *(P_e3_MATERIAL*)((char*)mesh + 0x50) = deMaterials[0];
    }

    // Apply the node matrix (vt[38])
    if (hasPivot) {
        Node_SetMatrix(node, &dePivotMat, false);
    } else {
        DE_MATRIX3D ident;
        Matrix4x4_Identity(&ident);
        Node_SetMatrix(node, &ident, false);
    }

    // Back up original matrix
    if (model.has_matrix && preservePivot) {
        std::vector<float> matVec(model.matrix, model.matrix + 16);
        s_originalMatrix[node] = matVec;
        s_originalMatrix[mesh] = matVec;
        s_lastImportedMatrix = matVec;
        s_hasLastImportedMatrix = true;
    }

    PluginLog("ImportMeshToScene: Successfully imported %u vertices, %u faces, %u materials (hasPivot=%d)\n",
              numVerts, numFaces, (unsigned int)model.materials.size(), (int)hasPivot);
    return true;
}

static unsigned int DoImportConfig(P_e3_SCENE scene, const wchar_t* cfgPath, bool preservePivot) {
    PluginLog("DoImportConfig: Parsing OMSI model config '%ls'\n", cfgPath);

    s_originalMatrix.clear();
    s_originalTexName.clear();
    s_originalPower.clear();

    FILE* f = _wfopen(cfgPath, L"r");
    if (!f) {
        PluginLog("DoImportConfig: Failed to open '%ls'\n", cfgPath);
        return 0;
    }

    wchar_t baseDir[MAX_PATH] = {0};
    wcscpy(baseDir, cfgPath);
    wchar_t* pSep = wcsrchr(baseDir, L'\\');
    if (!pSep) pSep = wcsrchr(baseDir, L'/');
    if (pSep) *pSep = L'\0';

    SceneMaterialCache matCache;
    matCache.deduplicateAcrossMeshes = true;
    std::map<std::string, int> nameCounts;
    int importedCount = 0;
    int totalMeshesFound = 0;

    char line[1024];
    bool firstLine = true;

    while (fgets(line, sizeof(line), f)) {
        char* start = line;
        if (firstLine) {
            firstLine = false;
            // Skip UTF-8 BOM if present
            if ((unsigned char)start[0] == 0xEF && (unsigned char)start[1] == 0xBB && (unsigned char)start[2] == 0xBF) {
                start += 3;
            }
        }

        // Trim leading whitespace
        while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') start++;
        // Trim trailing whitespace
        char* end = start + strlen(start);
        while (end > start && (*(end - 1) == ' ' || *(end - 1) == '\t' || *(end - 1) == '\r' || *(end - 1) == '\n')) {
            end--;
            *end = '\0';
        }

        if (_stricmp(start, "[mesh]") == 0) {
            totalMeshesFound++;

            // Read the next non-empty, non-comment line containing the relative path to .o3d
            char meshRelPath[MAX_PATH] = {0};
            while (fgets(line, sizeof(line), f)) {
                char* mstart = line;
                while (*mstart == ' ' || *mstart == '\t' || *mstart == '\r' || *mstart == '\n') mstart++;
                char* mend = mstart + strlen(mstart);
                while (mend > mstart && (*(mend - 1) == ' ' || *(mend - 1) == '\t' || *(mend - 1) == '\r' || *(mend - 1) == '\n')) {
                    mend--;
                    *mend = '\0';
                }
                if (mstart[0] == '\0' || mstart[0] == '\'' || (mstart[0] == '/' && mstart[1] == '/'))
                    continue;

                // Handle inline comments
                char* pInline = strstr(mstart, "//");
                if (pInline) {
                    *pInline = '\0';
                    while (pInline > mstart && (*(pInline - 1) == ' ' || *(pInline - 1) == '\t')) {
                        pInline--;
                        *pInline = '\0';
                    }
                }

                strncpy(meshRelPath, mstart, MAX_PATH - 1);
                break;
            }

            if (meshRelPath[0] == '\0' || meshRelPath[0] == '[') {
                continue;
            }

            wchar_t relPathW[MAX_PATH];
            MultiByteToWideChar(CP_ACP, 0, meshRelPath, -1, relPathW, MAX_PATH);
            for (int i = 0; relPathW[i]; i++) {
                if (relPathW[i] == L'/') relPathW[i] = L'\\';
            }

            wchar_t fullMeshPath[MAX_PATH];
            swprintf(fullMeshPath, MAX_PATH, L"%ls\\%ls", baseDir, relPathW);
            if (GetFileAttributesW(fullMeshPath) == INVALID_FILE_ATTRIBUTES) {
                UINT fallbacks[] = { 1251, 1252, 1250, CP_UTF8 };
                for (UINT cp : fallbacks) {
                    wchar_t altRel[MAX_PATH];
                    if (MultiByteToWideChar(cp, 0, meshRelPath, -1, altRel, MAX_PATH)) {
                        for (int i = 0; altRel[i]; i++) {
                            if (altRel[i] == L'/') altRel[i] = L'\\';
                        }
                        wchar_t altFull[MAX_PATH];
                        swprintf(altFull, MAX_PATH, L"%ls\\%ls", baseDir, altRel);
                        if (GetFileAttributesW(altFull) != INVALID_FILE_ATTRIBUTES) {
                            wcscpy(fullMeshPath, altFull);
                            wcscpy(relPathW, altRel);
                            break;
                        }
                    }
                }
            }

            wchar_t meshDir[MAX_PATH];
            wcscpy(meshDir, fullMeshPath);
            wchar_t* pM = wcsrchr(meshDir, L'\\');
            if (!pM) pM = wcsrchr(meshDir, L'/');
            if (pM) *pM = L'\0';

            char rawName[MAX_PATH];
            const char* pSlash = strrchr(meshRelPath, '\\');
            if (!pSlash) pSlash = strrchr(meshRelPath, '/');
            const char* baseName = pSlash ? (pSlash + 1) : meshRelPath;
            strncpy(rawName, baseName, sizeof(rawName) - 1);
            rawName[sizeof(rawName) - 1] = '\0';
            char* pDot = strrchr(rawName, '.');
            if (pDot) *pDot = '\0';

            const wchar_t* pMeshExt = wcsrchr(fullMeshPath, L'.');
            bool isX = (pMeshExt && _wcsicmp(pMeshExt, L".x") == 0);

            if (isX) {
                std::vector<X_NamedMesh> xMeshes;
                if (ReadXFile(fullMeshPath, xMeshes)) {
                    for (size_t mIdx = 0; mIdx < xMeshes.size(); mIdx++) {
                        char baseNodeName[MAX_PATH];
                        if (xMeshes.size() == 1) {
                            strncpy(baseNodeName, rawName, sizeof(baseNodeName) - 1);
                        } else {
                            if (!xMeshes[mIdx].name.empty()) {
                                snprintf(baseNodeName, sizeof(baseNodeName), "%s_%s", rawName, xMeshes[mIdx].name.c_str());
                            } else {
                                snprintf(baseNodeName, sizeof(baseNodeName), "%s_%u", rawName, (unsigned int)mIdx);
                            }
                        }
                        baseNodeName[sizeof(baseNodeName) - 1] = '\0';

                        char nodeName[MAX_PATH];
                        int count = ++nameCounts[baseNodeName];
                        if (count > 1) {
                            snprintf(nodeName, sizeof(nodeName), "%s_%d", baseNodeName, count - 1);
                        } else {
                            strncpy(nodeName, baseNodeName, sizeof(nodeName) - 1);
                            nodeName[sizeof(nodeName) - 1] = '\0';
                        }

                        if (ImportMeshToScene(scene, xMeshes[mIdx].model, nodeName, meshDir, baseDir, preservePivot, matCache)) {
                            importedCount++;
                        }
                    }
                } else {
                    PluginLog("DoImportConfig: Warning: Could not read .x mesh file '%ls'\n", fullMeshPath);
                }
            } else {
                O3D_Model model;
                if (ReadO3DFile(fullMeshPath, model)) {
                    char nodeName[MAX_PATH];
                    int count = ++nameCounts[rawName];
                    if (count > 1) {
                        snprintf(nodeName, sizeof(nodeName), "%s_%d", rawName, count - 1);
                    } else {
                        strncpy(nodeName, rawName, sizeof(nodeName) - 1);
                        nodeName[sizeof(nodeName) - 1] = '\0';
                    }

                    if (ImportMeshToScene(scene, model, nodeName, meshDir, baseDir, preservePivot, matCache)) {
                        importedCount++;
                    }
                } else {
                    PluginLog("DoImportConfig: Warning: Could not read mesh file '%ls'\n", fullMeshPath);
                }
            }
        }
    }

    fclose(f);
    PluginLog("DoImportConfig: Done! Found %d mesh tags, successfully imported %d meshes, unique materials: %u\n",
              totalMeshesFound, importedCount, (unsigned int)matCache.materials.size());

    return (importedCount > 0) ? 1 : 0;
}

static unsigned int DoImport(P_e3_STREAM stream, P_e3_SCENE scene, void* options = NULL) {
    wchar_t filePath[MAX_PATH] = {0};
    bool resW = Stream_GetFileNameW(stream, filePath, MAX_PATH);
    PluginLog("Stream_GetFileNameW returned %d: '%ls', options: %p\n", (int)resW, filePath, options);

    if (filePath[0] == L'\0') {
        PluginLog("DoImport: Empty filePath, cannot proceed\n");
        return 0;
    }

    s_originalMatrix.clear();
    s_originalTexName.clear();
    s_originalPower.clear();

    bool preservePivot = true;
    if (options && !IsBadReadPtr(options, sizeof(void*))) {
        void** opt_vt = *(void***)options;
        if (opt_vt && !IsBadReadPtr(opt_vt, 15 * sizeof(void*))) {
            typedef int (__stdcall *GetOptionIntFunc)(void* options, const GUID* guid, const char* name, int defVal);
            GetOptionIntFunc getOptionInt = (GetOptionIntFunc)opt_vt[14];
            if (getOptionInt && !IsBadCodePtr((FARPROC)getOptionInt)) {
                int val = getOptionInt(options, &O3D_TYPE_GUID, "i_pivot", 1);
                preservePivot = (val != 0);
                PluginLog("DoImport: Option 'i_pivot' = %d (preservePivot = %s)\n", val, preservePivot ? "true" : "false");
            }
        }
    }

    // Check if the opened file is an OMSI model config (.cfg)
    const wchar_t* pExt = wcsrchr(filePath, L'.');
    if (pExt && _wcsicmp(pExt, L".cfg") == 0) {
        return DoImportConfig(scene, filePath, preservePivot);
    }

    if (pExt && _wcsicmp(pExt, L".x") == 0) {
        std::vector<X_NamedMesh> xMeshes;
        if (!ReadXFile(filePath, xMeshes)) {
            PluginLog("DoImport: ReadXFile failed for '%ls'\n", filePath);
            return 0;
        }

        wchar_t modelDir[MAX_PATH] = {0};
        wcscpy(modelDir, filePath);
        wchar_t* pSep = wcsrchr(modelDir, L'\\');
        if (!pSep) pSep = wcsrchr(modelDir, L'/');
        if (pSep) *pSep = L'\0';

        char rawName[MAX_PATH] = {0};
        const wchar_t* pNameW = pSep ? (pSep + 1) : filePath;
        WideCharToMultiByte(CP_ACP, 0, pNameW, -1, rawName, MAX_PATH, NULL, NULL);
        char* pDot = strrchr(rawName, '.');
        if (pDot) *pDot = '\0';

        SceneMaterialCache matCache;
        matCache.deduplicateAcrossMeshes = true;
        std::map<std::string, int> nameCounts;
        int importedCount = 0;

        for (size_t mIdx = 0; mIdx < xMeshes.size(); mIdx++) {
            char baseNodeName[MAX_PATH];
            if (xMeshes.size() == 1) {
                strncpy(baseNodeName, rawName, sizeof(baseNodeName) - 1);
            } else {
                if (!xMeshes[mIdx].name.empty()) {
                    snprintf(baseNodeName, sizeof(baseNodeName), "%s_%s", rawName, xMeshes[mIdx].name.c_str());
                } else {
                    snprintf(baseNodeName, sizeof(baseNodeName), "%s_%u", rawName, (unsigned int)mIdx);
                }
            }
            baseNodeName[sizeof(baseNodeName) - 1] = '\0';

            char nodeName[MAX_PATH];
            int count = ++nameCounts[baseNodeName];
            if (count > 1) {
                snprintf(nodeName, sizeof(nodeName), "%s_%d", baseNodeName, count - 1);
            } else {
                strncpy(nodeName, baseNodeName, sizeof(nodeName) - 1);
                nodeName[sizeof(nodeName) - 1] = '\0';
            }

            if (ImportMeshToScene(scene, xMeshes[mIdx].model, nodeName, modelDir, NULL, preservePivot, matCache)) {
                importedCount++;
            }
        }
        return (importedCount > 0) ? 1 : 0;
    }

    // Single .o3d file import
    O3D_Model model;
    if (!ReadO3DFile(filePath, model)) {
        PluginLog("DoImport: ReadO3DFile failed for '%ls'\n", filePath);
        return 0;
    }

    wchar_t modelDir[MAX_PATH] = {0};
    wcscpy(modelDir, filePath);
    wchar_t* pSep = wcsrchr(modelDir, L'\\');
    if (!pSep) pSep = wcsrchr(modelDir, L'/');
    if (pSep) *pSep = L'\0';

    char nodeName[MAX_PATH] = "O3D_Mesh";
    const wchar_t* pSlash = wcsrchr(filePath, L'\\');
    if (!pSlash) pSlash = wcsrchr(filePath, L'/');
    if (pSlash) {
        wchar_t wBase[MAX_PATH];
        wcscpy(wBase, pSlash + 1);
        wchar_t* pDot = wcsrchr(wBase, L'.');
        if (pDot) *pDot = L'\0';
        WideCharToMultiByte(CP_ACP, 0, wBase, -1, nodeName, MAX_PATH, NULL, NULL);
    }

    SceneMaterialCache matCache;
    matCache.deduplicateAcrossMeshes = false; // Always preserve exact per-material slots for single O3D import
    if (!ImportMeshToScene(scene, model, nodeName, modelDir, NULL, preservePivot, matCache)) {
        PluginLog("DoImport: ImportMeshToScene failed\n");
        return 0;
    }

    PluginLog("DoImport: Successfully imported single model '%ls'\n", filePath);
    return 1;
}

// -------------------------------------------------------------
// Plugin Export Implementation
// -------------------------------------------------------------

struct TextureTransform {
    float m00, m01, m02;
    float m10, m11, m12;
    bool hasTransform;

    TextureTransform() : m00(1.0f), m01(0.0f), m02(0.0f),
                         m10(0.0f), m11(1.0f), m12(0.0f),
                         hasTransform(false) {}
};

struct ExportContext {
    O3D_Model* model;
    P_e3_SCENE scene;
    std::map<P_e3_MATERIAL, uint16_t> matMap;
    std::map<P_e3_MATERIAL, TextureTransform> matTransforms;
};

static void GetMaterialTextureTransform(P_e3_MATERIAL mat, TextureTransform& tt) {
    tt = TextureTransform();
    if (!mat) return;

    // 1. Direct channel inspection from GCore.dll MATERIAL3D layout
    void* chan = NULL;
    if (!IsBadReadPtr(mat, 0x60)) {
        void** pChannels = *(void***)((char*)mat + 0x58);
        if (pChannels && !IsBadReadPtr(pChannels, sizeof(void*))) {
            chan = pChannels[0]; // channel 0 = diffuse map
        }
    }

    if (chan && !IsBadReadPtr(chan, 0x50)) {
        float m00 = *(float*)((char*)chan + 0x26);
        float m10 = *(float*)((char*)chan + 0x2a);
        float m01 = *(float*)((char*)chan + 0x32);
        float m11 = *(float*)((char*)chan + 0x36);
        float m02 = *(float*)((char*)chan + 0x3e);
        float m12 = *(float*)((char*)chan + 0x42);

        if (fabs(m00) > 1e-6f || fabs(m11) > 1e-6f) {
            if (fabs(m00 - 1.0f) > 1e-5f || fabs(m11 - 1.0f) > 1e-5f ||
                fabs(m01) > 1e-5f || fabs(m10) > 1e-5f ||
                fabs(m02) > 1e-5f || fabs(m12) > 1e-5f) {
                tt.m00 = m00;
                tt.m01 = m01;
                tt.m02 = m02;
                tt.m10 = m10;
                tt.m11 = m11;
                tt.m12 = m12;
                tt.hasTransform = true;
                return;
            }
        }
    }

    // 2. Safe fallback via Material_GetParam (vt[10])
    float sU = 1.0f, sV = 1.0f, oU = 0.0f, oV = 0.0f, ang = 0.0f;
    Material_GetParam(mat, 0x4002, (unsigned int)&sU, 3);
    Material_GetParam(mat, 0x4003, (unsigned int)&sV, 3);
    Material_GetParam(mat, 0x4004, (unsigned int)&oU, 3);
    Material_GetParam(mat, 0x4005, (unsigned int)&oV, 3);
    Material_GetParam(mat, 0x4006, (unsigned int)&ang, 3);
    unsigned int flags = Material_GetParam(mat, 0x4001, 0, 1);

    if (fabs(sU - 1.0f) > 1e-5f || fabs(sV - 1.0f) > 1e-5f ||
        fabs(oU) > 1e-5f || fabs(oV) > 1e-5f || fabs(ang) > 1e-5f) {
        tt.hasTransform = true;
        float cosA = cosf(ang);
        float sinA = sinf(ang);
        if (flags & 4) { // rotate around center (0.5, 0.5)
            tt.m00 = sU * cosA;
            tt.m01 = -sU * sinA;
            tt.m10 = sV * sinA;
            tt.m11 = sV * cosA;
            float u0 = oU - 0.5f;
            float v0 = oV - 0.5f;
            tt.m02 = sU * (u0 * cosA - v0 * sinA) + 0.5f;
            tt.m12 = sV * (u0 * sinA + v0 * cosA) + 0.5f;
        } else { // rotate around origin (0.0, 0.0)
            tt.m00 = sU * cosA;
            tt.m01 = -sU * sinA;
            tt.m10 = sV * sinA;
            tt.m11 = sV * cosA;
            tt.m02 = sU * (oU * cosA - oV * sinA);
            tt.m12 = sV * (oU * sinA + oV * cosA);
        }
    }
}

static inline void ApplyTextureTransform(const TextureTransform& tt, float inU, float inV, float& outU, float& outV) {
    if (!tt.hasTransform) {
        outU = inU;
        outV = inV;
        return;
    }
    outU = inU * tt.m00 + inV * tt.m01 + tt.m02;
    outV = inU * tt.m10 + inV * tt.m11 + tt.m12;
}

static void ReadMaterialProperties(P_e3_MATERIAL mat, O3D_Material& outMat) {
    if (!mat || IsBadReadPtr(mat, sizeof(void*))) return;
    void** vt = *(void***)mat;
    if (!vt || IsBadReadPtr(vt, 12 * sizeof(void*))) return;

    float diff[3] = {0.8f, 0.8f, 0.8f};
    if (Material_GetParam(mat, 0xc9, (unsigned int)diff, 1)) {
        outMat.faceColor[0] = diff[0];
        outMat.faceColor[1] = diff[1];
        outMat.faceColor[2] = diff[2];
    }
    float alpha = 1.0f;
    if (Material_GetParam(mat, 0xd2, (unsigned int)&alpha, 3)) {
        outMat.faceColor[3] = alpha;
    }
    float spec[3] = {0};
    if (Material_GetParam(mat, 0xca, (unsigned int)spec, 1)) {
        outMat.specularColor[0] = spec[0];
        outMat.specularColor[1] = spec[1];
        outMat.specularColor[2] = spec[2];
    }
    float emis[3] = {0};
    if (Material_GetParam(mat, 0xd7, (unsigned int)emis, 1)) {
        outMat.emissiveColor[0] = emis[0];
        outMat.emissiveColor[1] = emis[1];
        outMat.emissiveColor[2] = emis[2];
    }
    float pwr = 0.0f;
    bool gotPwr = (Material_GetParam(mat, 0xe0, (unsigned int)&pwr, 3) != 0);
    float gloss = 0.0f;
    bool gotGloss = (Material_GetParam(mat, 0xdd, (unsigned int)&gloss, 3) != 0);

    auto itPwr = s_originalPower.find(mat);
    if (gotPwr && pwr > 0.0f) {
        if (itPwr != s_originalPower.end() && itPwr->second < 2.0f && fabsf(pwr - 2.0f) < 1e-4f) {
            outMat.power = itPwr->second;
        } else {
            outMat.power = pwr;
        }
    } else if (gotGloss && fabsf(gloss) > 1e-6f) {
        float computed = 2.0f * powf(2.0f, 10.0f * gloss);
        if (itPwr != s_originalPower.end() && fabsf(computed - itPwr->second) < 1e-3f) {
            outMat.power = itPwr->second;
        } else {
            outMat.power = computed;
        }
    } else if (itPwr != s_originalPower.end()) {
        outMat.power = itPwr->second;
    } else if (gotPwr && pwr >= 0.0f) {
        outMat.power = pwr;
    }
    char texBuf[MAX_PATH] = {0};
    if (Material_GetParam(mat, 0x4008, (unsigned int)texBuf, 0xc) && texBuf[0]) {
        const char* pSlash = strrchr(texBuf, '\\');
        if (!pSlash) pSlash = strrchr(texBuf, '/');
        const char* baseTex = pSlash ? (pSlash + 1) : texBuf;

        auto it = s_originalTexName.find(mat);
        if (it != s_originalTexName.end() && !it->second.empty()) {
            const char* pOrigSlash = strrchr(it->second.c_str(), '\\');
            if (!pOrigSlash) pOrigSlash = strrchr(it->second.c_str(), '/');
            const char* origBase = pOrigSlash ? (pOrigSlash + 1) : it->second.c_str();

            if (_stricmp(baseTex, origBase) == 0) {
                outMat.texFileName = it->second;
            } else {
                // Check if baseTex has same stem as origBase (fallback extension like .png -> .dds)
                const char* pBaseDot = strrchr(baseTex, '.');
                const char* pOrigDot = strrchr(origBase, '.');
                std::string baseStem = pBaseDot ? std::string(baseTex, pBaseDot - baseTex) : baseTex;
                std::string origStem = pOrigDot ? std::string(origBase, pOrigDot - origBase) : origBase;

                if (_stricmp(baseStem.c_str(), origStem.c_str()) == 0) {
                    // Same stem with fallback extension: preserve original path and stem encoding, update extension
                    const char* pOrigPathDot = strrchr(it->second.c_str(), '.');
                    std::string origPathStem = pOrigPathDot ? std::string(it->second.c_str(), pOrigPathDot - it->second.c_str()) : it->second;
                    outMat.texFileName = pBaseDot ? (origPathStem + pBaseDot) : origPathStem;
                } else {
                    wchar_t wOrig[MAX_PATH] = {0};
                    MultiByteToWideChar(CP_ACP, 0, origBase, -1, wOrig, MAX_PATH);
                    wchar_t wShort[MAX_PATH] = {0};
                    if (GetShortPathNameW(wOrig, wShort, MAX_PATH) > 0) {
                        char cShort[MAX_PATH] = {0};
                        WideCharToMultiByte(CP_ACP, 0, wShort, -1, cShort, MAX_PATH, NULL, NULL);
                        const char* pShortBase = strrchr(cShort, '\\');
                        pShortBase = pShortBase ? (pShortBase + 1) : cShort;

                        const char* pShortDot = strrchr(pShortBase, '.');
                        std::string shortStem = pShortDot ? std::string(pShortBase, pShortDot - pShortBase) : pShortBase;

                        if (_stricmp(baseTex, pShortBase) == 0) {
                            outMat.texFileName = it->second;
                        } else if (_stricmp(baseStem.c_str(), shortStem.c_str()) == 0) {
                            const char* pOrigPathDot = strrchr(it->second.c_str(), '.');
                            std::string origPathStem = pOrigPathDot ? std::string(it->second.c_str(), pOrigPathDot - it->second.c_str()) : it->second;
                            outMat.texFileName = pBaseDot ? (origPathStem + pBaseDot) : origPathStem;
                        } else {
                            outMat.texFileName = baseTex;
                        }
                    } else {
                        outMat.texFileName = baseTex;
                    }
                }
            }
        } else {
            outMat.texFileName = baseTex;
        }
    }
}

struct VertexKey {
    int pos_idx;
    int norm_idx;
    int uv_idx;
    P_e3_MATERIAL mat;

    bool operator<(const VertexKey& o) const {
        if (pos_idx != o.pos_idx) return pos_idx < o.pos_idx;
        if (uv_idx != o.uv_idx) return uv_idx < o.uv_idx;
        if (norm_idx != o.norm_idx) return norm_idx < o.norm_idx;
        return mat < o.mat;
    }
};

static void ExportMeshNode(P_e3_NODE node, ExportContext* ctx) {
    if (!node || !ctx || !ctx->model) return;
    if (IsBadReadPtr(node, 0x70)) return;

    void* obj = *(void**)((char*)node + 0x60);
    if (!obj || !IsMeshObject(obj)) {
        // Skip cameras, lights, dummy objects, etc.
        return;
    }

    P_e3_MESH mesh = (P_e3_MESH)obj;
    if (IsBadReadPtr(mesh, 0xb0)) return;

    int numFaces   = *(int*)((char*)mesh + 0xa4);
    int numPoints  = *(int*)((char*)mesh + 0x58);
    int numTPoints = *(int*)((char*)mesh + 0x64);
    int numNPoints = *(int*)((char*)mesh + 0x6c);

    DE_POINT3D* pPoints = *(DE_POINT3D**)((char*)mesh + 0x54);
    DE_POINT2D* pUVs    = *(DE_POINT2D**)((char*)mesh + 0x60);
    DE_POINT3D* pNorms  = *(DE_POINT3D**)((char*)mesh + 0x68);
    int** pFaces        = *(int***)((char*)mesh + 0x90);
    int** pTFaces       = *(int***)((char*)mesh + 0x94);
    int** pNFaces       = *(int***)((char*)mesh + 0x98);
    P_e3_MATERIAL* pFaceMats = *(P_e3_MATERIAL**)((char*)mesh + 0x8c);
    P_e3_MATERIAL defaultMat = *(P_e3_MATERIAL*)((char*)mesh + 0x50);

    if (numFaces <= 0 || numPoints <= 0 || !pPoints || !pFaces) return;
    if (IsBadReadPtr(pPoints, sizeof(DE_POINT3D) * numPoints)) return;
    if (IsBadReadPtr(pFaces, sizeof(int*) * numFaces)) return;

    if (pUVs && (numTPoints <= 0 || IsBadReadPtr(pUVs, sizeof(DE_POINT2D)))) {
        pUVs = NULL;
        numTPoints = 0;
    }
    if (pNorms && (numNPoints <= 0 || IsBadReadPtr(pNorms, sizeof(DE_POINT3D)))) {
        pNorms = NULL;
        numNPoints = 0;
    }
    if (pTFaces && IsBadReadPtr(pTFaces, sizeof(int*) * numFaces)) {
        pTFaces = NULL;
    }
    if (pNFaces && IsBadReadPtr(pNFaces, sizeof(int*) * numFaces)) {
        pNFaces = NULL;
    }
    if (pFaceMats && IsBadReadPtr(pFaceMats, sizeof(P_e3_MATERIAL) * numFaces)) {
        pFaceMats = NULL;
    }

    // Retrieve transform matrix from node
    DE_MATRIX3D nodeTM;
    Matrix4x4_Identity(&nodeTM);
    bool hasTM = Node_GetMatrix(node, &nodeTM, true);
    bool isIdentity = Matrix4x4_IsIdentity(&nodeTM);

    if (!isIdentity) {
        DEMatrixToOmsiMatrix(&nodeTM, ctx->model->matrix);
        ctx->model->has_matrix = true;
        PluginLog("ExportMeshNode: Read non-identity matrix: translation=(%.4f, %.4f, %.4f)\n",
                  nodeTM.m[3][0], nodeTM.m[3][1], nodeTM.m[3][2]);
    } else if (!ctx->model->has_matrix) {
        // Fallback: preserve original imported matrix if node was unchanged
        auto it = s_originalMatrix.find(node);
        if (it == s_originalMatrix.end()) it = s_originalMatrix.find(mesh);
        if (it != s_originalMatrix.end() && it->second.size() == 16) {
            memcpy(ctx->model->matrix, it->second.data(), 16 * sizeof(float));
            ctx->model->has_matrix = true;
        } else if (s_hasLastImportedMatrix && s_lastImportedMatrix.size() == 16) {
            memcpy(ctx->model->matrix, s_lastImportedMatrix.data(), 16 * sizeof(float));
            ctx->model->has_matrix = true;
        }
    }

    // Deduplicate vertices by unique (pos_idx, norm_idx, uv_idx, mat) tuple
    std::map<VertexKey, uint32_t> vertMap;

    auto getOrCreateVertex = [&](int pos_idx, int norm_idx, int uv_idx, P_e3_MATERIAL mat) -> uint32_t {
        VertexKey key;
        key.pos_idx = pos_idx;
        key.norm_idx = norm_idx;
        key.uv_idx = uv_idx;
        key.mat = mat;

        auto it = vertMap.find(key);
        if (it != vertMap.end()) {
            return it->second;
        }

        O3D_Vertex v;

        // Position
        double px = pPoints[pos_idx].x;
        double py = pPoints[pos_idx].y;
        double pz = pPoints[pos_idx].z;

        // Normal
        double nx = 0.0, ny = 0.0, nz = 1.0;
        if (pNorms && norm_idx >= 0 && norm_idx < numNPoints) {
            nx = pNorms[norm_idx].x;
            ny = pNorms[norm_idx].y;
            nz = pNorms[norm_idx].z;
        }

        // Apply node transformation to world space
        if (!isIdentity) {
            double tx, ty, tz;
            Matrix4x4_TransformPoint(&nodeTM, px, py, pz, tx, ty, tz);
            px = tx; py = ty; pz = tz;

            double tnx, tny, tnz;
            Matrix4x4_TransformNormal(&nodeTM, nx, ny, nz, tnx, tny, tnz);
            nx = tnx; ny = tny; nz = tnz;
        }

        // Deep Exploration (X=Right, Y=Forward, Z=Up) -> OMSI (X=Right, Y=Up, Z=Forward)
        v.position.x = (float)px;
        v.position.y = (float)pz;
        v.position.z = (float)py;

        v.normal.x = (float)nx;
        v.normal.y = (float)nz;
        v.normal.z = (float)ny;

        // UV
        if (pUVs && uv_idx >= 0 && uv_idx < numTPoints) {
            DE_POINT2D inUV = pUVs[uv_idx];
            DE_POINT2D outUV = inUV;

            if (mat) {
                auto itTT = ctx->matTransforms.find(mat);
                if (itTT != ctx->matTransforms.end() && itTT->second.hasTransform) {
                    ApplyTextureTransform(itTT->second, inUV.u, inUV.v, outUV.u, outUV.v);
                }
            }

            v.uv.x = outUV.u;
            v.uv.y = 1.0f - outUV.v; // Invert V back for DirectX / OMSI
        } else {
            v.uv.x = 0.0f;
            v.uv.y = 0.0f;
        }

        uint32_t newIdx = (uint32_t)ctx->model->vertices.size();
        ctx->model->vertices.push_back(v);
        vertMap[key] = newIdx;
        return newIdx;
    };

    // Export faces
    for (int f = 0; f < numFaces; f++) {
        if (!pFaces[f] || IsBadReadPtr(pFaces[f], 3 * sizeof(int))) continue;
        int fa = pFaces[f][0];
        int fb = pFaces[f][1];
        int fc = pFaces[f][2];
        if (fa < 0 || fa >= numPoints || fb < 0 || fb >= numPoints || fc < 0 || fc >= numPoints) continue;

        int* pTFace = (pTFaces && !IsBadReadPtr(pTFaces + f, sizeof(int*)) && pTFaces[f] && !IsBadReadPtr(pTFaces[f], 3 * sizeof(int))) ? pTFaces[f] : NULL;
        int* pNFace = (pNFaces && !IsBadReadPtr(pNFaces + f, sizeof(int*)) && pNFaces[f] && !IsBadReadPtr(pNFaces[f], 3 * sizeof(int))) ? pNFaces[f] : NULL;

        int uv0 = pTFace ? pTFace[0] : (pUVs && fa < numTPoints ? fa : -1);
        int uv1 = pTFace ? pTFace[1] : (pUVs && fb < numTPoints ? fb : -1);
        int uv2 = pTFace ? pTFace[2] : (pUVs && fc < numTPoints ? fc : -1);

        int n0 = pNFace ? pNFace[0] : (pNorms && fa < numNPoints ? fa : -1);
        int n1 = pNFace ? pNFace[1] : (pNorms && fb < numNPoints ? fb : -1);
        int n2 = pNFace ? pNFace[2] : (pNorms && fc < numNPoints ? fc : -1);

        P_e3_MATERIAL fMat = (pFaceMats && !IsBadReadPtr(pFaceMats + f, sizeof(P_e3_MATERIAL))) ? pFaceMats[f] : NULL;
        if (!fMat) fMat = defaultMat;

        uint16_t matId = 0;
        auto it = ctx->matMap.find(fMat);
        if (it != ctx->matMap.end()) {
            matId = it->second;
        } else {
            matId = (uint16_t)ctx->model->materials.size();
            O3D_Material outMat;
            outMat.faceColor[0] = 0.8f; outMat.faceColor[1] = 0.8f; outMat.faceColor[2] = 0.8f; outMat.faceColor[3] = 1.0f;
            outMat.specularColor[0] = 0.0f; outMat.specularColor[1] = 0.0f; outMat.specularColor[2] = 0.0f;
            outMat.emissiveColor[0] = 0.0f; outMat.emissiveColor[1] = 0.0f; outMat.emissiveColor[2] = 0.0f;
            outMat.power = 1.0f;
            if (fMat) {
                ReadMaterialProperties(fMat, outMat);
                TextureTransform tt;
                GetMaterialTextureTransform(fMat, tt);
                ctx->matTransforms[fMat] = tt;
                if (tt.hasTransform) {
                    PluginLog("ExportMeshNode: Material %p has UV transform: m00=%.4f, m01=%.4f, m02=%.4f, m10=%.4f, m11=%.4f, m12=%.4f\n",
                              fMat, tt.m00, tt.m01, tt.m02, tt.m10, tt.m11, tt.m12);
                }
            }
            ctx->model->materials.push_back(outMat);
            ctx->matMap[fMat] = matId;
        }

        // Face winding: swap 1 <-> 2 for OMSI coordinate reflection
        // In DE: corner 0 = a, corner 1 = c, corner 2 = b
        // In OMSI: face.a = corner 0, face.b = corner 2, face.c = corner 1
        uint32_t idx_a = getOrCreateVertex(fa, n0, uv0, fMat);
        uint32_t idx_b = getOrCreateVertex(fc, n2, uv2, fMat);
        uint32_t idx_c = getOrCreateVertex(fb, n1, uv1, fMat);

        O3D_Face face;
        face.a = idx_a;
        face.b = idx_b;
        face.c = idx_c;
        face.material_id = matId;
        ctx->model->faces.push_back(face);
    }
    PluginLog("ExportMeshNode: Exported mesh with %u unified vertices and %u faces\n",
              (unsigned int)vertMap.size(), numFaces);
}

// Safe recursive scene traversal
static void TraverseNode(P_e3_NODE node, ExportContext* ctx) {
    if (!node || IsBadReadPtr(node, 0x70)) return;

    ExportMeshNode(node, ctx);

    // Traverse children
    P_e3_NODE child = *(P_e3_NODE*)((char*)node + 0x4c);
    int safetyCount = 0;
    while (child && safetyCount++ < 10000) {
        if (IsBadReadPtr(child, 0x50)) break;
        TraverseNode(child, ctx);
        child = *(P_e3_NODE*)((char*)child + 0x44); // next sibling
    }
}

static void TraverseScene(P_e3_SCENE scene, ExportContext* ctx) {
    if (!scene || IsBadReadPtr(scene, 0x60)) return;
    P_e3_NODE child = *(P_e3_NODE*)((char*)scene + 0x4c);
    int safetyCount = 0;
    while (child && safetyCount++ < 10000) {
        if (IsBadReadPtr(child, 0x50)) break;
        TraverseNode(child, ctx);
        child = *(P_e3_NODE*)((char*)child + 0x44); // next sibling
    }
}

static unsigned int DoExport(P_e3_STREAM stream, P_e3_SCENE scene) {
    wchar_t filePath[MAX_PATH] = {0};
    Stream_GetFileNameW(stream, filePath, MAX_PATH);
    PluginLog("DoExport: Exporting, detected path: '%ls'\n", filePath);

    O3D_Model model;
    model.version = 1; // Export as OMSI Version 1 with short indices
    model.flags = 0;
    model.has_long_tris = false;
    model.has_encryption = false;
    model.product_id = 0xFFFFFFFF;

    ExportContext ctx;
    ctx.model = &model;
    ctx.scene = scene;

    // Traverse all nodes in scene safely without SEH crash
    TraverseScene(scene, &ctx);

    if (model.vertices.empty()) {
        PluginLog("DoExport: No geometry found in scene\n");
        return 0;
    }

    // Ensure Section 0x79 pivot matrix is preserved
    if (!model.has_matrix) {
        if (s_hasLastImportedMatrix && s_lastImportedMatrix.size() == 16) {
            memcpy(model.matrix, s_lastImportedMatrix.data(), 16 * sizeof(float));
            model.has_matrix = true;
        } else {
            memset(model.matrix, 0, sizeof(model.matrix));
            model.matrix[0] = model.matrix[5] = model.matrix[10] = model.matrix[15] = 1.0f;
            model.has_matrix = true;
        }
    }

    // Ensure all referenced materials exist
    int maxMatId = 0;
    for (const auto& face : model.faces) {
        if (face.material_id > maxMatId) maxMatId = face.material_id;
    }

    if (model.materials.empty()) {
        model.materials.resize(maxMatId + 1);
        for (int m = 0; m <= maxMatId; m++) {
            model.materials[m].faceColor[0] = 0.8f;
            model.materials[m].faceColor[1] = 0.8f;
            model.materials[m].faceColor[2] = 0.8f;
            model.materials[m].faceColor[3] = 1.0f;
            model.materials[m].specularColor[0] = 0.0f;
            model.materials[m].specularColor[1] = 0.0f;
            model.materials[m].specularColor[2] = 0.0f;
            model.materials[m].emissiveColor[0] = 0.0f;
            model.materials[m].emissiveColor[1] = 0.0f;
            model.materials[m].emissiveColor[2] = 0.0f;
            model.materials[m].power = 1.0f;
        }
    } else if ((int)model.materials.size() <= maxMatId) {
        size_t oldSize = model.materials.size();
        model.materials.resize(maxMatId + 1);
        for (size_t m = oldSize; m <= (size_t)maxMatId; m++) {
            model.materials[m] = model.materials[0];
        }
    }

    std::vector<uint8_t> outBytes;
    if (!SerializeO3D(model, outBytes)) {
        PluginLog("DoExport: SerializeO3D failed\n");
        return 0;
    }

    unsigned int written = Stream_Write(stream, outBytes.data(), (unsigned int)outBytes.size());
    PluginLog("DoExport: Stream_Write wrote %u of %u bytes\n", written, (unsigned int)outBytes.size());

    if (written != outBytes.size() && filePath[0] != L'\0') {
        FILE* f = _wfopen(filePath, L"wb");
        if (f) {
            fwrite(outBytes.data(), 1, outBytes.size(), f);
            fclose(f);
            PluginLog("DoExport: Fallback _wfopen wrote %u bytes\n", (unsigned int)outBytes.size());
        }
    }

    PluginLog("DoExport: Successfully exported %u vertices, %u faces (%u bytes)\n",
              (unsigned int)model.vertices.size(), (unsigned int)model.faces.size(), (unsigned int)outBytes.size());
    return 1;
}

// -------------------------------------------------------------
// Format Callback function (called by Deep Exploration for actions)
// -------------------------------------------------------------

static unsigned int __stdcall O3D_Callback(unsigned int action, void* stream, void* scene, void* options) {
    PluginLog("O3D_Callback: action=%u, stream=%p, scene=%p, options=%p\n", action, stream, scene, options);
    switch (action) {
        case 1: // Import / Open
            return DoImport((P_e3_STREAM)stream, (P_e3_SCENE)scene, options);

        case 2: // Export / Save
            return DoExport((P_e3_STREAM)stream, (P_e3_SCENE)scene);

        case 14: // Custom format UI XML string
            return 0;

        default:
            break;
    }
    return 0;
}

// -------------------------------------------------------------
// Plugin Entry Point Export: E3DLLFunc
// -------------------------------------------------------------

extern "C" __declspec(dllexport) unsigned int __stdcall E3DLLFunc(unsigned int msg, void* arg2, void* arg3) {
    PluginLog("E3DLLFunc: msg=0x%x (%u), arg2=%p, arg3=%p\n", msg, msg, arg2, arg3);

    switch (msg) {
        case 0x1010: // Query Plugin Capabilities
            return 0x95; // Standard 3D File Format Plugin

        case 0x1020: // Query Version String
            if (arg2) {
                wcscpy((wchar_t*)arg2, L"1.0.0 OMSI 2 O3D Importer/Exporter");
                return 1;
            }
            break;

        case 0x1021: // Query Description String
            if (arg2) {
                wcscpy((wchar_t*)arg2, L"OMSI 2 3D Model");
                return 1;
            }
            break;

        case 0x1001: { // Register Format
            P_e3_HOST host = (P_e3_HOST)arg2;
            void* cookie = arg3;
            if (!host) return 0;

            // Remove any stale ghost registry key left behind from previous misaligned debug builds
            RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\Right Hemisphere\\Deep Exploration57\\Plugins\\{53494F4D-0032-0000-0000-00013D0E8419}");

            void** host_vt = *(void***)host;

            // Remove any ghost or duplicate o3d entries from host->typesArray (e.g. from a stale disk cache)
            void* typesArray = *(void**)((char*)host + 0x20);
            if (typesArray) {
                int count = *(int*)((char*)typesArray + 0x1c);
                void** items = *(void***)((char*)typesArray + 0x18);
                void** arr_vt = *(void***)typesArray;
                typedef BOOL (__stdcall *RemoveAtFunc)(void*, int);
                RemoveAtFunc removeAt = (RemoveAtFunc)arr_vt[10]; // offset 0x28

                for (int i = count - 1; i >= 0; --i) {
                    char* item = (char*)items[i];
                    if (!item) continue;
                    const wchar_t* ext = *(const wchar_t**)(item + 8);
                    if (ext && (_wcsicmp(ext, L"o3d") == 0 || _wcsicmp(ext, L"cfg") == 0)) {
                        PluginLog("E3DLLFunc: Removing existing/ghost %ls entry at index %d\n", ext, i);
                        removeAt(typesArray, i);
                    }
                }
            }

            typedef void* (__stdcall *Func2)(void*, void*);
            Func2 getCookie2 = (Func2)host_vt[2];
            void* cookie2 = getCookie2(host, cookie);

            DE_FILETYPE_REG reg;
            memset(&reg, 0, sizeof(reg));
            reg.size = sizeof(DE_FILETYPE_REG); // 0x52 (82 bytes)
            reg.flags = 0x22c01; // Can import (0x1), Can export (0x20000), 3D format (0x800), Mesh (0x400), Materials (0x2000)
            reg.ext = L"o3d";
            reg.desc = L"OMSI 2 3D Model";
            reg.formatInfo[0] = NULL;
            reg.formatInfo[1] = NULL;
            reg.formatInfo[2] = NULL;
            reg.formatInfo[3] = NULL;
            reg.hInstance = (HINSTANCE)cookie ? (HINSTANCE)cookie : (HINSTANCE)g_hModule;
            reg.optName = NULL;
            reg.callback = (void*)O3D_Callback;
            reg.guid1 = O3D_TYPE_GUID;
            reg.guid2 = O3D_TYPE_GUID;

            typedef unsigned int (__stdcall *RegisterFunc)(void*, void*);
            RegisterFunc registerType = (RegisterFunc)host_vt[10];
            unsigned int res = registerType(host, &reg);
            PluginLog("E3DLLFunc: Registered O3D format with code %u (hInstance=%p)\n", res, reg.hInstance);

            DE_FILETYPE_REG regCfg;
            memset(&regCfg, 0, sizeof(regCfg));
            regCfg.size = sizeof(DE_FILETYPE_REG); // 0x52 (82 bytes)
            regCfg.flags = 0x2801; // Can import (0x1), 3D format (0x800), Mesh (0x400), Materials (0x2000)
            regCfg.ext = L"cfg";
            regCfg.desc = L"OMSI 2 Model Config";
            regCfg.formatInfo[0] = NULL;
            regCfg.formatInfo[1] = NULL;
            regCfg.formatInfo[2] = NULL;
            regCfg.formatInfo[3] = NULL;
            regCfg.hInstance = (HINSTANCE)cookie ? (HINSTANCE)cookie : (HINSTANCE)g_hModule;
            regCfg.optName = NULL;
            regCfg.callback = (void*)O3D_Callback;
            regCfg.guid1 = O3D_CFG_TYPE_GUID;
            regCfg.guid2 = O3D_CFG_TYPE_GUID;
            unsigned int resCfg = registerType(host, &regCfg);
            PluginLog("E3DLLFunc: Registered CFG format with code %u (hInstance=%p)\n", resCfg, regCfg.hInstance);
            return 5;
        }

        default:
            break;
    }

    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        g_hModule = (HMODULE)hinstDLL;
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
