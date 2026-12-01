#include "stdafx.h"
#include "../public/AssimpLoader.h"

#define ASSIMP_LOADER 1
#define GLTF_LOADER 1

#if ASSIMP_LOADER == 1
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#endif

#include "iosfwd"
#include "../public/LoadedModel.h"
#include "Runtime/Core/public/DX12BufferResource.h"

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_EXTERNAL_IMAGE
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "Programs/public/Log.h"
#include "src/ThirdParty/GLTF/tiny_gltf.h"
#include <algorithm>
#include <cmath>

namespace ElysiaModel
{
    using namespace ElysiaHelper;
    struct SkeletonInfo
    {
        eastl::vector<int> jointMap; // maps from node index to actual joint index
        eastl::vector<bool> isJoint;
    };

    struct PerNodeData
    {
        eastl::string name;
        eastl::vector<bool> isJoint;           // one per skeleton
        eastl::vector<Matrix> invBindMatrices; // one per skeleton
        eastl::vector<LoadedAnimationClip::JointAnimationClip> animClips;
    };

    struct ImportContext
    {
        eastl::vector<PerNodeData> perNodeData;
        eastl::vector<eastl::vector<int>> jointMap; // one per skeleton
    };

    struct GltfAccessorView
    {
        const uint8_t* dataPtr = nullptr;
        size_t stride = 0;
        size_t count = 0;

        bool IsValid() const
        {
            return dataPtr != nullptr;
        }

        template <typename T>
        T Get(size_t index) const
        {
            // 使用 Stride 跳转到正确位置
            return *reinterpret_cast<const T*>(dataPtr + (index * stride));
        }
    };

    static float byteToFloat(int8_t b)
    {
        return fmaxf(b / 127.0f, -1.0f);
    };

    static float ubyteToFloat(uint8_t b)
    {
        return b / 255.0f;
    };

    static float shortToFloat(int16_t b)
    {
        return fmaxf(b / 32767.0f, -1.0f);
    };

    static float ushortToFloat(uint16_t b)
    {
        return b / 65535.0f;
    };

    static float intToFloat(int32_t b)
    {
        return fmaxf(b / (float)INT32_MAX, -1.0f);
    };

    static float uintToFloat(uint32_t b)
    {
        return b / (float)UINT32_MAX;
    };

    template <typename T>
    static const T* getBufferDataPtr(const tinygltf::Accessor& accessor,
                                     const tinygltf::BufferView& bufferView,
                                     const tinygltf::Buffer& buffer,
                                     size_t componentCount,
                                     size_t elementIndex,
                                     size_t componentIndex)
    {
        const size_t compSizeInBytes = tinygltf::GetComponentSizeInBytes(accessor.componentType);
        // 关键修复
        const size_t stride = (bufferView.byteStride == 0) ? (componentCount * compSizeInBytes) : bufferView.byteStride;

        // 严格遵循 glTF 物理偏移公式 
        size_t offset = bufferView.byteOffset + accessor.byteOffset +
                        (elementIndex * stride) + (componentIndex * compSizeInBytes);

        return reinterpret_cast<const T*>(&buffer.data[offset]);
    }

    static bool getFloatBufferData(const tinygltf::Model& gltfModel,
                                   int accessorIdx,
                                   size_t elementIndex,
                                   size_t resultSize,
                                   float* result)
    {
        const tinygltf::Accessor& accessor = gltfModel.accessors[accessorIdx];
        const tinygltf::BufferView& bufferView = gltfModel.bufferViews[accessor.bufferView];
        const tinygltf::Buffer& buffer = gltfModel.buffers[bufferView.buffer];

        size_t componentCount = 1;
        switch (accessor.type)
        {
        case TINYGLTF_TYPE_VEC2:
            componentCount = 2;
            break;
        case TINYGLTF_TYPE_VEC3:
            componentCount = 3;
            break;
        case TINYGLTF_TYPE_VEC4:
            componentCount = 4;
            break;
        case TINYGLTF_TYPE_MAT2:
            componentCount = 4;
            break;
        case TINYGLTF_TYPE_MAT3:
            componentCount = 9;
            break;
        case TINYGLTF_TYPE_MAT4:
            componentCount = 16;
            break;
        case TINYGLTF_TYPE_SCALAR:
            componentCount = 1;
            break;
        default:
            assert(false);
            break;
        }

        if (elementIndex >= accessor.count || resultSize > componentCount)
        {
            return false;
        }

        for (size_t i = 0; i < eastl::min(resultSize, componentCount); ++i)
        {
            switch (accessor.componentType)
            {
            case TINYGLTF_COMPONENT_TYPE_BYTE:
            {
                result[i] = byteToFloat(
                    *getBufferDataPtr<int8_t>(accessor, bufferView, buffer, componentCount, elementIndex, i));
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
            {
                result[i] = ubyteToFloat(
                    *getBufferDataPtr<uint8_t>(accessor, bufferView, buffer, componentCount, elementIndex, i));
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_SHORT:
            {
                result[i] = shortToFloat(
                    *getBufferDataPtr<int16_t>(accessor, bufferView, buffer, componentCount, elementIndex, i));
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
            {
                result[i] = ushortToFloat(
                    *getBufferDataPtr<uint16_t>(accessor, bufferView, buffer, componentCount, elementIndex, i));
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_INT:
            {
                result[i] = intToFloat(
                    *getBufferDataPtr<int32_t>(accessor, bufferView, buffer, componentCount, elementIndex, i));
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
            {
                result[i] = uintToFloat(
                    *getBufferDataPtr<int32_t>(accessor, bufferView, buffer, componentCount, elementIndex, i));
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_FLOAT:
            {
                result[i] = *getBufferDataPtr<float>(accessor, bufferView, buffer, componentCount, elementIndex, i);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_DOUBLE:
            {
                result[i] = (float)*getBufferDataPtr<double>(accessor,
                                                             bufferView,
                                                             buffer,
                                                             componentCount,
                                                             elementIndex,
                                                             i);
                break;
            }
            default:
                assert(false);
                break;
            }
        }
        return true;
    }

    static bool getIntBufferData(const tinygltf::Model& gltfModel,
                                 int accessorIdx,
                                 size_t elementIndex,
                                 size_t resultSize,
                                 int64_t* result)
    {
        const tinygltf::Accessor& accessor = gltfModel.accessors[accessorIdx];
        const tinygltf::BufferView& bufferView = gltfModel.bufferViews[accessor.bufferView];
        const tinygltf::Buffer& buffer = gltfModel.buffers[bufferView.buffer];

        size_t componentCount = 1;
        switch (accessor.type)
        {
        case TINYGLTF_TYPE_VEC2:
            componentCount = 2;
            break;
        case TINYGLTF_TYPE_VEC3:
            componentCount = 3;
            break;
        case TINYGLTF_TYPE_VEC4:
            componentCount = 4;
            break;
        case TINYGLTF_TYPE_MAT2:
            componentCount = 4;
            break;
        case TINYGLTF_TYPE_MAT3:
            componentCount = 9;
            break;
        case TINYGLTF_TYPE_MAT4:
            componentCount = 16;
            break;
        case TINYGLTF_TYPE_SCALAR:
            componentCount = 1;
            break;
        default:
            assert(false);
            break;
        }

        if (elementIndex >= accessor.count || resultSize > componentCount)
        {
            return false;
        }

        for (size_t i = 0; i < eastl::min(resultSize, componentCount); ++i)
        {
            switch (accessor.componentType)
            {
            case TINYGLTF_COMPONENT_TYPE_BYTE:
            {
                result[i] = *getBufferDataPtr<int8_t>(accessor, bufferView, buffer, componentCount, elementIndex, i);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
            {
                result[i] = *getBufferDataPtr<uint8_t>(accessor, bufferView, buffer, componentCount, elementIndex, i);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_SHORT:
            {
                result[i] = *getBufferDataPtr<int16_t>(accessor, bufferView, buffer, componentCount, elementIndex, i);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
            {
                result[i] = *getBufferDataPtr<uint16_t>(accessor, bufferView, buffer, componentCount, elementIndex, i);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_INT:
            {
                result[i] = *getBufferDataPtr<int32_t>(accessor, bufferView, buffer, componentCount, elementIndex, i);
                break;
            }
            case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
            {
                result[i] = *getBufferDataPtr<int32_t>(accessor, bufferView, buffer, componentCount, elementIndex, i);
                break;
            }
            default:
                assert(false);
                break;
            }
        }
        return true;
    }

    static bool isJoint(const tinygltf::Model& gltfModel, int node)
    {
        if (!gltfModel.skins.empty())
        {
            for (auto joint : gltfModel.skins[0].joints)
            {
                if (joint == node)
                {
                    return true;
                }
            }
        }
        return false;
    }

    static Matrix getLocalNodeTransform(const tinygltf::Model& gltfModel, int nodeIdx)
    {
        Matrix localTransform = Matrix::Identity;
        if (!isJoint(gltfModel, (int)nodeIdx))
        {
            const auto& node = gltfModel.nodes[nodeIdx];
            if (!node.matrix.empty())
            {
                localTransform = Matrix(
                    (float)node.matrix[0],
                    (float)node.matrix[1],
                    (float)node.matrix[2],
                    (float)node.matrix[3],
                    (float)node.matrix[4],
                    (float)node.matrix[5],
                    (float)node.matrix[6],
                    (float)node.matrix[7],
                    (float)node.matrix[8],
                    (float)node.matrix[9],
                    (float)node.matrix[10],
                    (float)node.matrix[11],
                    (float)node.matrix[12],
                    (float)node.matrix[13],
                    (float)node.matrix[14],
                    (float)node.matrix[15]
                    );
                // glTF stores column-major matrices for column vectors (p' = M * p),
                // whose memory layout is already row-vector DirectXMath layout (p' = p * M^T).
            }
            else if (!node.scale.empty() || !node.rotation.empty() || !node.translation.empty())
            {
                // 处理 Scale
                Vector3 scale = node.scale.empty()
                                    ? Vector3(1.0f, 1.0f, 1.0f)
                                    : Vector3((float)node.scale[0], (float)node.scale[1], (float)node.scale[2]);

                // 处理 Rotation (glTF 为 x, y, z, w)
                Quaternion rot = node.rotation.empty()
                                     ? Quaternion::Identity
                                     : Quaternion((float)node.rotation[0],
                                                  (float)node.rotation[1],
                                                  (float)node.rotation[2],
                                                  (float)node.rotation[3]);

                // 处理 Translation
                Vector3 trans = node.translation.empty()
                                    ? Vector3(0.0f, 0.0f, 0.0f)
                                    : Vector3((float)node.translation[0],
                                              (float)node.translation[1],
                                              (float)node.translation[2]);

                // SimpleMath 的组合逻辑：Scale -> Rotate -> Translate
                // 注意顺序：矩阵乘法从左到右执行
                localTransform = Matrix::CreateScale(scale) * Matrix::CreateFromQuaternion(rot) *
                                 Matrix::CreateTranslation(trans);
            }
        }

        return localTransform;
    }

    template <typename T>
    const T* GetAccessorDataPtr(const tinygltf::Model& model, int accessorIdx, size_t& outStride)
    {
        if (accessorIdx < 0)
            return nullptr;
        const auto& acc = model.accessors[accessorIdx];
        const auto& view = model.bufferViews[acc.bufferView];
        outStride = acc.ByteStride(view); // 关键：自动计算正确的步长
        return reinterpret_cast<const T*>(&(model.buffers[view.buffer].data[view.byteOffset + acc.byteOffset]));
    }

    static Matrix GetLocalNodeTransform(const tinygltf::Node& node)
    {
        if (!node.matrix.empty())
        {
            return Matrix((float*)node.matrix.data());
        }

        Vector3 scale = node.scale.size() == 3
                            ? Vector3((float)node.scale[0], (float)node.scale[1], (float)node.scale[2])
                            : Vector3::One;

        Quaternion rot = node.rotation.size() == 4
                             ? Quaternion((float)node.rotation[0],
                                          (float)node.rotation[1],
                                          (float)node.rotation[2],
                                          (float)node.rotation[3])
                             : Quaternion::Identity;

        Vector3 trans = node.translation.size() == 3
                            ? Vector3((float)node.translation[0],
                                      (float)node.translation[1],
                                      (float)node.translation[2])
                            : Vector3::Zero;

        return Matrix::CreateScale(scale) * Matrix::CreateFromQuaternion(rot) * Matrix::CreateTranslation(trans);
    }

    inline D3D12_TEXTURE_ADDRESS_MODE GetDxAddressMode(int gltfWrap)
    {
        switch (gltfWrap)
        {
        case 10497:
            return D3D12_TEXTURE_ADDRESS_MODE_WRAP; // REPEAT
        case 33648:
            return D3D12_TEXTURE_ADDRESS_MODE_MIRROR; // MIRRORED_REPEAT
        case 33071:
            return D3D12_TEXTURE_ADDRESS_MODE_CLAMP; // CLAMP_TO_EDGE
        default:
            return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        }
    }

    GltfAccessorView GetAccessorView(const tinygltf::Model& model, int accessorIdx)
    {
        if (accessorIdx < 0)
            return {};
        const auto& acc = model.accessors[accessorIdx];
        const auto& view = model.bufferViews[acc.bufferView];
        GltfAccessorView res;
        res.count = acc.count;
        // 如果 glTF 未指定 stride，则默认为紧凑排列
        res.stride = view.byteStride == 0
                         ? tinygltf::GetComponentSizeInBytes(acc.componentType) * tinygltf::GetNumComponentsInType(
                               acc.type)
                         : view.byteStride;
        res.dataPtr = model.buffers[view.buffer].data.data() + acc.byteOffset + view.byteOffset;
        return res;
    }

    float NormalizeComponent(const unsigned char* ptr, int componentType)
    {
        switch (componentType)
        {
        case TINYGLTF_COMPONENT_TYPE_FLOAT:
            return *(const float*)ptr;
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: // 5123
            return *(const uint16_t*)ptr / 65535.0f;
        case TINYGLTF_COMPONENT_TYPE_SHORT: // 5122 <--- 重点检查这里！
            // AMD 做法：fmaxf(val / 32767.0f, -1.0f)
            return fmaxf(*(const int16_t*)ptr / 32767.0f, -1.0f);
        case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE: // 5121
            return *(const uint8_t*)ptr / 255.0f;
        case TINYGLTF_COMPONENT_TYPE_BYTE: // 5120
            return fmaxf(*(const int8_t*)ptr / 127.0f, -1.0f);
        default:
            return 0.0f;
        }
    }

    void CalculateModelTransformFromBounds(LoadedModel& model)
    {
        if (model.meshes.empty())
            return;

        // 计算所有网格的总体包围盒（局部空间）
        Vector3 overallMin(FLT_MAX);
        Vector3 overallMax(-FLT_MAX);

        for (const auto& mesh : model.meshes)
        {
            overallMin = Vector3::Min(overallMin, mesh.aabbMin); // 需要存储局部AABB
            overallMax = Vector3::Max(overallMax, mesh.aabbMax);
        }

        // 存储包围盒信息
        model.aabbMin = overallMin;
        model.aabbMax = overallMax;
    }

    bool CreateGpuResources(LoadedModel& model)
    {
        const UINT32 totalV = static_cast<UINT32>(model.vertices.size());
        const UINT32 totalI = static_cast<UINT32>(model.indices.size());

        auto vb = ElysiaRenderer::BufferManager::GetInstance().CreateVertexBuffer(model);
        auto ib = ElysiaRenderer::BufferManager::GetInstance().CreateIndexBuffer({
            .name = StringToWstring(model.name + " Index Buffer"),
            .stride = 0,
            .size = model.indices.size() * sizeof(UINT32),
            .viewFlags = ElysiaCore::GPUResourceFlags::SRV | ElysiaCore::GPUResourceFlags::UAV,
            .accessFlags = ElysiaCore::BufferAccessFlags::GPUOnly,
            .isRawAccess = true,
            .InitData = model.indices.data()
        });

        for (auto& mesh : model.meshes)
        {
            mesh.InitCommon(vb->GetGPUAddress() + (uint64)mesh.vtxOffset * sizeof(MeshVertex),
                            ib->GetGPUAddress() + (uint64)mesh.idxOffset * sizeof(UINT32),
                            mesh.vtxOffset,
                            mesh.idxOffset);
        }

        model.vertexBufferView = D3D12_VERTEX_BUFFER_VIEW{
            vb->GetGPUAddress(), (UINT)totalV * (UINT)sizeof(MeshVertex), (UINT)sizeof(MeshVertex)};
        model.indexBufferView = D3D12_INDEX_BUFFER_VIEW{
            ib->GetGPUAddress(), (UINT)totalI * (UINT)sizeof(UINT32), DXGI_FORMAT_R32_UINT};
        model.vertexBuffer = std::move(vb);
        model.indexBuffer = std::move(ib);
        return true;
    }

#if ASSIMP_LOADER == 1


    void LoadMaterials(const aiScene* pScene, LoadedModel& model)
    {
        model.materials.reserve(pScene->mNumMaterials);
        for (size_t materialIndex = 0; materialIndex < pScene->mNumMaterials;
             materialIndex ++)
        {
            const auto aiMaterial = pScene->mMaterials[materialIndex];
            LoadedMaterial material{};
            material.name = aiMaterial->GetName().C_Str();

            aiColor4D diffuse(1.0f, 1.0f, 1.0f, 1.f);
            aiColor4D emission(0.0f, 0.0f, 0.0f, 0.f);
            float opacity = 1.0f;
            float metallic = 0.0f;
            float roughness = 0.0f;
            float shininess = 0.0f;

            auto loadTexturePath = [&](aiTextureType type, std::wstring& outPath)
            {
                aiString path;
                if (aiReturn_SUCCESS == aiMaterial->GetTexture(type, 0, &path))
                {
                    outPath = StringToWstring(path.C_Str());
                }
            };

            // Base Color
            if (AI_SUCCESS == aiMaterial->Get(AI_MATKEY_BASE_COLOR, diffuse))
            {
                material.albedoFactor = Vector3(diffuse.r, diffuse.g, diffuse.b);
            }
            else if (AI_SUCCESS == aiMaterial->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse))
            {
                material.albedoFactor = Vector3(diffuse.r, diffuse.g, diffuse.b);
            }
#ifdef _DEBUG
            assert(_CrtCheckMemory());
#endif

            // Metalness Roughness
            if (AI_SUCCESS == aiMaterial->Get(AI_MATKEY_METALLIC_FACTOR, metallic))
            {
                material.metallicFactor = metallic;
            }
            if (AI_SUCCESS == aiMaterial->Get(AI_MATKEY_ROUGHNESS_FACTOR, roughness))
            {
                material.roughnessFactor = roughness;
            }
#ifdef _DEBUG
            assert(_CrtCheckMemory());
#endif

            // Emissive
            if (AI_SUCCESS == aiMaterial->Get(AI_MATKEY_COLOR_EMISSIVE, emission))
            {
                material.emissiveFactor = Vector3{emission.r, emission.g,
                                                  emission.b};
            }
#ifdef _DEBUG
            assert(_CrtCheckMemory());
#endif

            // opacity
            if (AI_SUCCESS == aiMaterial->Get(AI_MATKEY_OPACITY, opacity))
            {
                material.opacity = opacity;
            }
#ifdef _DEBUG
            assert(_CrtCheckMemory());
#endif

            //specular
            if (AI_SUCCESS == aiMaterial->Get(AI_MATKEY_SPECULAR_FACTOR, shininess))
            {
                material.specularFactor = shininess;
            }
#ifdef _DEBUG
            assert(_CrtCheckMemory());
#endif

            if (aiMaterial->GetTextureCount(aiTextureType_DIFFUSE) > 0)
            {
                loadTexturePath(aiTextureType_DIFFUSE,
                                material.textureNames[static_cast<UINT64>(
                                    MaterialTextureType::Albedo)]);
            }
            else
            {
                loadTexturePath(aiTextureType_BASE_COLOR,
                                material.textureNames[static_cast<UINT64>(
                                    MaterialTextureType::Albedo)]);
            }
            if (aiMaterial->GetTextureCount(aiTextureType_NORMALS) > 0)
            {
                loadTexturePath(aiTextureType_NORMALS,
                                material.textureNames[static_cast<UINT64>(
                                    MaterialTextureType::Normal)]);
            }
            else
            {
                loadTexturePath(aiTextureType_HEIGHT,
                                material.textureNames[static_cast<UINT64>(
                                    MaterialTextureType::Normal)]);
            }

            loadTexturePath(aiTextureType_EMISSIVE,
                            material.textureNames[static_cast<UINT64>(
                                MaterialTextureType::Emissive)]);
            loadTexturePath(aiTextureType_METALNESS,
                            material.textureNames[static_cast<UINT64>(
                                MaterialTextureType::Metallic)]);
            loadTexturePath(aiTextureType_DIFFUSE_ROUGHNESS,
                            material.textureNames[static_cast<UINT64>(
                                MaterialTextureType::Roughness)]);
            loadTexturePath(aiTextureType_AMBIENT_OCCLUSION,
                            material.textureNames[static_cast<UINT64>(
                                MaterialTextureType::Occlusion)]);
            loadTexturePath(aiTextureType_SPECULAR,
                            material.textureNames[static_cast<UINT64>(
                                MaterialTextureType::Specular)]);
            loadTexturePath(aiTextureType_HEIGHT,
                            material.textureNames[static_cast<UINT64>(
                                MaterialTextureType::Height)]);
#ifdef _DEBUG
            assert(_CrtCheckMemory());
#endif

            model.materials.emplace_back(material);
#ifdef _DEBUG
            assert(_CrtCheckMemory());
#endif
        }
    }

    void LoadMaterialResource(eastl::vector<LoadedMaterial>& materials,
                              std::wstring fileDirectory,
                              GrowableList<MaterialTexture*>& materialTextures)
    {
        const UINT64 numMaterials = materials.size();

        for (UINT64 matIdx = 0; matIdx < numMaterials; matIdx ++)
        {
            auto& material = materials[matIdx];

            for (UINT64 texType = 0; texType < static_cast<UINT64>(MaterialTextureType::Count);
                 texType ++)
            {
                material.textures[texType] = ElysiaRenderer::TextureManager::Handle::Invalid();

                std::wstring path = fileDirectory;

                if (material.textureNames[texType].length() <= 0 || FileExists(
                        path + material.textureNames[texType]) == false)
                {
                    bool hasTex = false;
                    switch (static_cast<MaterialTextureType>(texType))
                    {
                    case MaterialTextureType::Normal:
                    {
                        if (FileExists(
                            path + RemoveLastUnderscoreAndAfter(
                                material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                            L"_Normal" + L".png"))
                        {
                            path += RemoveLastUnderscoreAndAfter(
                                    material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                                L"_Normal" + L".png";
                            hasTex = true;
                        }
                        else if (FileExists(
                            path + RemoveLastUnderscoreAndAfter(
                                material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                            L"_normal" + L".png"))
                        {
                            path += RemoveLastUnderscoreAndAfter(
                                    material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                                L"_normal" + L".png";
                            hasTex = true;
                        }
                        break;
                    }
                    case MaterialTextureType::Metallic:
                    {
                        if (FileExists(
                            path + RemoveLastUnderscoreAndAfter(
                                material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                            L"_Metallic" + L".png"))
                        {
                            path += RemoveLastUnderscoreAndAfter(
                                    material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                                L"_Metallic" + L".png";
                            hasTex = true;
                        }
                        else if (FileExists(
                            path + RemoveLastUnderscoreAndAfter(
                                material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                            L"_metallic" + L".png"))
                        {
                            path += RemoveLastUnderscoreAndAfter(
                                    material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                                L"_metallic" + L".png";
                            hasTex = true;
                        }
                        break;
                    }
                    case MaterialTextureType::Roughness:
                    {
                        if (FileExists(
                            path + RemoveLastUnderscoreAndAfter(
                                material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                            L"_Roughness" + L".png"))
                        {
                            path += RemoveLastUnderscoreAndAfter(
                                    material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                                L"_Roughness" + L".png";
                            hasTex = true;
                        }
                        else if (FileExists(
                            path + RemoveLastUnderscoreAndAfter(
                                material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                            L"_roughness" + L".png"))
                        {
                            path += RemoveLastUnderscoreAndAfter(
                                    material.textureNames[UINT64(MaterialTextureType::Albedo)]) +
                                L"_roughness" + L".png";
                            hasTex = true;
                        }
                        break;
                    }
                    case MaterialTextureType::Occlusion:
                    {
                        if (FileExists(
                            path + RemoveLastUnderscoreAndAfter(material.textureNames[texType]) +
                            L"_AO" + L".png"))
                        {
                            path += RemoveLastUnderscoreAndAfter(material.textureNames[texType]) +
                                L"_AO" + L".png";
                            hasTex = true;
                        }
                        break;
                    }

                    default:
                    {
                        break;
                    }
                    }
                    if (!hasTex)
                    {
                        if (texType == static_cast<UINT64>(MaterialTextureType::Albedo) || texType
                            == static_cast<UINT64>(MaterialTextureType::Roughness)
                            || texType == static_cast<UINT64>(MaterialTextureType::Occlusion))
                        {
                            path += ElysiaRenderer::DefaultWhiteTexturePath;
                        }
                        else if (texType == static_cast<UINT64>(MaterialTextureType::Height) ||
                                 texType == static_cast<UINT64>(MaterialTextureType::Emissive)
                                 || texType == static_cast<UINT64>(MaterialTextureType::Metallic) ||
                                 texType == static_cast<UINT64>(MaterialTextureType::Specular))
                        {
                            path += ElysiaRenderer::DefaultBlackTexturePath;
                        }
                        else if (texType == static_cast<UINT64>(MaterialTextureType::Normal))
                        {
                            path += ElysiaRenderer::DefaultNormalTexturePath;
                        }
                    }
                }
                else
                {
                    path += material.textureNames[texType].c_str();
                }

                const UINT64 numLoaded = materialTextures.Count();
                for (UINT64 i = 0; i < numLoaded; i ++)
                {
                    if (materialTextures[i]->name == path)
                    {
                        material.textures[texType] = materialTextures[i]->texture;
                        material.textureIndices[texType] = static_cast<UINT32>(i);
                        break;
                    }
                }

                if (!material.textures[texType].IsValid())
                {
                    auto newMatTexture = new MaterialTexture();
                    newMatTexture->name = path;
                    bool useSRGB = texType == static_cast<UINT64>(
                                       MaterialTextureType::Albedo);
                    newMatTexture->texture =
                        ElysiaRenderer::TextureManager::GetInstance().
                        LoadDynamicTexture((path), useSRGB);

                    UINT64 idx = materialTextures.Add(newMatTexture);

                    material.textures[texType] = newMatTexture->texture;
                    material.textureIndices[texType] = static_cast<UINT32>(idx);

                    ElysiaHelper::Log("Success Load Texture: ", WstringToString(newMatTexture->name));
                }
            }
        }
    }

    void LoadMeshData(const std::wstring& filePath,
                      const aiScene* pScene,
                      float sceneScale,
                      LoadedModel& model)
    {
        const UINT64 numMeshes = pScene->mNumMeshes;
        UINT64 numVertices = 0;
        UINT64 numIndices = 0;
        for (UINT64 meshIdx = 0; meshIdx < numMeshes; meshIdx ++)
        {
            const aiMesh& pMesh = *pScene->mMeshes[meshIdx];

            numVertices += pMesh.mNumVertices;
            numIndices += pMesh.mNumFaces * 3;
        }

        model.vertices.resize(numVertices);
        model.indices.resize(numIndices);
        model.meshes.resize(numMeshes);

        uint64 vtxOffset = 0;
        uint64 idxOffset = 0;
        model.aabbMin = Vector3(FLT_MAX);
        model.aabbMax = Vector3(-FLT_MAX);
        for (UINT64 meshIdx = 0; meshIdx < numMeshes; meshIdx ++)
        {
            const aiMesh* pMesh = pScene->mMeshes[meshIdx];

            model.meshes[meshIdx].InitFromAssimpMesh(
                *pScene->mMeshes[meshIdx],
                sceneScale,
                &model.vertices[vtxOffset],
                &model.indices[idxOffset]);
            model.meshes[meshIdx].name = pMesh->mName.C_Str();

            model.aabbMin = Vector3::Min(model.aabbMin,
                                         model.meshes[meshIdx].aabbMin);

            model.aabbMax = Vector3::Max(model.aabbMax,
                                         model.meshes[meshIdx].aabbMax);

            vtxOffset += model.meshes[meshIdx].numVertices;
            idxOffset += model.meshes[meshIdx].numIndices;
        }

        CreateGpuResources(model);
    };

    void LoadedModel::Mesh::InitFromAssimpMesh(const aiMesh& assimpMesh,
                                               float sceneScale,
                                               MeshVertex* dstVertices,
                                               UINT32* dstIndices)
    {
        numVertices = assimpMesh.mNumVertices;
        numIndices = assimpMesh.mNumFaces * 3;

        auto ConvertVec = [](aiVector3D& aiVec3)
        {
            return Vector3(aiVec3.x, aiVec3.y, aiVec3.z);
        };

        aabbMin = Vector3(FLT_MAX);
        aabbMax = Vector3(-FLT_MAX);
        for (UINT32 vertexIdx = 0; vertexIdx < numVertices; vertexIdx ++)
        {
            if (assimpMesh.HasPositions())
            {
                Vector3 position = ConvertVec(assimpMesh.mVertices[vertexIdx]) * sceneScale;

                aabbMin = Vector3::Min(aabbMin, position);
                aabbMax = Vector3::Max(aabbMax, position);

                dstVertices[vertexIdx].Position = position;
            }
            if (assimpMesh.HasNormals())
            {
                dstVertices[vertexIdx].Normal = ConvertVec(
                    assimpMesh.mNormals[vertexIdx]);
            }
            if (assimpMesh.HasTextureCoords(0))
            {
                dstVertices[vertexIdx].UV = ConvertVec(
                    assimpMesh.mTextureCoords[0][vertexIdx]).xy();
            }
            if (assimpMesh.HasTangentsAndBitangents())
            {
                dstVertices[vertexIdx].Tangent = Vector4(assimpMesh.mTangents[vertexIdx].x,
                                                         assimpMesh.mTangents[vertexIdx].y,
                                                         assimpMesh.mTangents[vertexIdx].z,
                                                         1.f);
            }
        }

        const UINT32 numTriangles = assimpMesh.mNumFaces;
        for (UINT32 triIdx = 0; triIdx < numTriangles; ++triIdx)
        {
            dstIndices[triIdx * 3 + 0] = static_cast<UINT32>(assimpMesh.mFaces[
                triIdx].mIndices[0]);
            dstIndices[triIdx * 3 + 1] = static_cast<UINT32>(assimpMesh.mFaces[
                triIdx].mIndices[1]);
            dstIndices[triIdx * 3 + 2] = static_cast<UINT32>(assimpMesh.mFaces[
                triIdx].mIndices[2]);
        }

        materialIndex = assimpMesh.mMaterialIndex;
        logicalCenter = (aabbMax + aabbMin) * 0.5f;
    }

    void LoadedModel::Mesh::InitCommon(uint64 vbAddress,
                                       uint64 ibAddress,
                                       uint64 vtxOffset_,
                                       uint64 idxOffset_)
    {
        vtxOffset = static_cast<UINT>(vtxOffset_);
        idxOffset = static_cast<UINT>(idxOffset_);

        vbView.BufferLocation = vbAddress;
        vbView.SizeInBytes = sizeof(MeshVertex) * numVertices;
        vbView.StrideInBytes = sizeof(MeshVertex);

        ibView.BufferLocation = ibAddress;
        ibView.SizeInBytes = 4 * numIndices;
        ibView.Format = DXGI_FORMAT_R32_UINT;
    }


    bool LoadModel(const std::wstring& filePath,
                   bool bInvertTexcoordY,
                   bool bImportMeshes,
                   bool bImportSkeletons,
                   bool bImportAnimations,
                   float scale,
                   LoadedModel& model)
    {
        if (!FileExists(filePath))
        {
            ShowErrorMessage(
                MakeString(L"Model file with path '%ls' does not exist", filePath));
            return false;
        }
        WriteLog("Loading scene '%ls' with Assimp...", filePath);
        std::string fileNameAnsi = WstringToString(filePath);

        Assimp::Importer importer;
        auto fileDirectory = GetDirectoryFromFilePath(filePath);

        unsigned int flags = aiProcess_CalcTangentSpace | aiProcess_Triangulate |
                             aiProcess_MakeLeftHanded | aiProcess_JoinIdenticalVertices |
                             aiProcess_RemoveRedundantMaterials |
                             aiProcess_PreTransformVertices | aiProcess_OptimizeMeshes;
        if (bInvertTexcoordY)
        {
            flags |= aiProcess_FlipUVs;
        }
        const aiScene* pScene = importer.ReadFile(fileNameAnsi, flags);
        model.name = WstringToString(
            GetFileName(RemoveExt(WstringToString(filePath).c_str()).c_str()));
        if (pScene == nullptr || pScene->mFlags & AI_SCENE_FLAGS_INCOMPLETE || !
            pScene->mRootNode)
        {
            ShowErrorMessage(L"Failed to load scene " + std::wstring(filePath) +
                             L": " + StringToWstring(importer.GetErrorString()));
            return false;
        }
        if (pScene->mNumMeshes <= 0)
        {
            ShowErrorMessage(
                L"Scene " + std::wstring(filePath) + L" has no meshes");
            return false;
        }
        if (pScene->mNumMaterials <= 0)
        {
            ShowErrorMessage(
                L"Scene " + std::wstring(filePath) + L" has no materials");
            return false;
        }

        if (bImportMeshes)
        {
            LoadMaterials(pScene, model);

            LoadMaterialResource(model.materials,
                                 fileDirectory,
                                 model.materialTextures);

            LoadMeshData(filePath, pScene, scale, model);

            CalculateModelTransformFromBounds(model);
        }

        std::cout << "Finished loading scene '%ls'" + WstringToString(filePath) <<
            std::endl;

        return true;
    }
#endif

#if GLTF_LOADER == 1
    void LoadGLTFMaterialResource(eastl::vector<LoadedMaterial>& materials,
                                  std::wstring fileDirectory,
                                  GrowableList<MaterialTexture*>& materialTextures)
    {
        (void)fileDirectory;
        WCHAR assetsPath[512];
        GetAssetsPath(assetsPath, _countof(assetsPath));

        auto getDefaultTexturePath = [&](MaterialTextureType type) -> std::wstring
        {
            std::wstring defaultPath = assetsPath;
            switch (type)
            {
            case MaterialTextureType::Albedo:
            case MaterialTextureType::Emissive:
            case MaterialTextureType::Roughness:
            case MaterialTextureType::Metallic:
            case MaterialTextureType::Occlusion:
                defaultPath += ElysiaRenderer::DefaultWhiteTexturePath;
                break;
            case MaterialTextureType::Normal:
                defaultPath += ElysiaRenderer::DefaultNormalTexturePath;
                break;
            default:
                defaultPath += ElysiaRenderer::DefaultBlackTexturePath;
                break;
            }
            return defaultPath;
        };

        const UINT64 numMaterials = materials.size();

        for (UINT64 matIdx = 0; matIdx < numMaterials; matIdx ++)
        {
            auto& material = materials[matIdx];

            for (UINT64 texType = 0; texType < static_cast<UINT64>(MaterialTextureType::Count);
                 texType ++)
            {
                const auto eTexType = static_cast<MaterialTextureType>(texType);
                material.textures[texType] = ElysiaRenderer::TextureManager::Handle::Invalid();

                std::wstring fullPath;
                if (material.textureNames[texType].empty())
                {
                    fullPath = getDefaultTexturePath(eTexType);
                }
                else
                {
                    std::filesystem::path origPath(material.textureNames[texType]);
                    std::filesystem::path ddsPath = origPath;
                    ddsPath.replace_extension(L".dds");

                    if (std::filesystem::exists(ddsPath))
                    {
                        fullPath = ddsPath.wstring();
                    }
                    else if (std::filesystem::exists(origPath))
                    {
                        fullPath = origPath.wstring();
                    }
                    else
                    {
                        ElysiaHelper::Log::Warn("GLTFLoader: Texture not found \"%s\", using default fallback.",
                                                WstringToString(origPath.wstring()).c_str());
                        fullPath = getDefaultTexturePath(eTexType);
                    }
                }

                // 2. Deduplicate already loaded textures (e.g. shared ORM / default textures).
                bool alreadyLoaded = false;
                const UINT64 numLoaded = materialTextures.Count();
                for (UINT64 i = 0; i < numLoaded; i ++)
                {
                    if (materialTextures[i]->name == fullPath)
                    {
                        material.textures[texType] = materialTextures[i]->texture;
                        material.textureIndices[texType] = static_cast<UINT32>(i);
                        alreadyLoaded = true;
                        break;
                    }
                }

                // 3. Load texture with safe fallback so material.textures[texType] is never invalid.
                if (!alreadyLoaded)
                {
                    bool useSRGB = (texType == static_cast<UINT64>(MaterialTextureType::Albedo) ||
                                    texType == static_cast<UINT64>(MaterialTextureType::Emissive));

                    auto loadedHandle = ElysiaRenderer::TextureManager::GetInstance().LoadDynamicTexture(
                        fullPath,
                        useSRGB);
                    if (!loadedHandle.IsValid())
                    {
                        ElysiaHelper::Log::Warn("GLTFLoader: Failed to load texture \"%s\", falling back to default.",
                                                WstringToString(fullPath).c_str());
                        fullPath = getDefaultTexturePath(eTexType);
                        loadedHandle = ElysiaRenderer::TextureManager::GetInstance().LoadDynamicTexture(
                            fullPath,
                            useSRGB);
                    }

                    auto newMatTexture = new MaterialTexture();
                    newMatTexture->name = fullPath;
                    newMatTexture->texture = loadedHandle;

                    UINT64 idx = materialTextures.Add(newMatTexture);
                    material.textures[texType] = newMatTexture->texture;
                    material.textureIndices[texType] = static_cast<UINT32>(idx);
                }
            }
        }
    }
    void GenerateTangents(LoadedModel& model,
                          uint32_t vtxOffset,
                          uint32_t vertexCount,
                          uint32_t idxOffset,
                          uint32_t indexCount)
    {
        if (vertexCount == 0 || indexCount < 3)
            return;

        std::vector<Vector3> tangentAccum(vertexCount, Vector3::Zero);
        std::vector<Vector3> bitangentAccum(vertexCount, Vector3::Zero);
        for (uint32_t index = 0; index + 2 < indexCount; index += 3)
        {
            const uint32_t i0 = model.indices[idxOffset + index];
            const uint32_t i1 = model.indices[idxOffset + index + 1];
            const uint32_t i2 = model.indices[idxOffset + index + 2];
            if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount)
                continue;

            const MeshVertex& v0 = model.vertices[vtxOffset + i0];
            const MeshVertex& v1 = model.vertices[vtxOffset + i1];
            const MeshVertex& v2 = model.vertices[vtxOffset + i2];
            const Vector3 edge1 = v1.Position - v0.Position;
            const Vector3 edge2 = v2.Position - v0.Position;
            const Vector2 uv1 = v1.UV - v0.UV;
            const Vector2 uv2 = v2.UV - v0.UV;
            const float determinant = uv1.x * uv2.y - uv2.x * uv1.y;
            if (fabsf(determinant) < 1.0e-8f)
                continue;

            const float inverseDeterminant = 1.0f / determinant;
            const Vector3 tangentDir = (edge1 * uv2.y - edge2 * uv1.y) * inverseDeterminant;
            const Vector3 bitangentDir = (edge2 * uv1.x - edge1 * uv2.x) * inverseDeterminant;
            tangentAccum[i0] += tangentDir;
            tangentAccum[i1] += tangentDir;
            tangentAccum[i2] += tangentDir;
            bitangentAccum[i0] += bitangentDir;
            bitangentAccum[i1] += bitangentDir;
            bitangentAccum[i2] += bitangentDir;
        }

        for (uint32_t vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex)
        {
            MeshVertex& vertex = model.vertices[vtxOffset + vertexIndex];
            Vector3 normal = vertex.Normal;
            if (normal.LengthSquared() < 1.0e-8f)
                normal = Vector3::UnitY;
            else
                normal.Normalize();

            Vector3 tangent = tangentAccum[vertexIndex] - normal * normal.Dot(tangentAccum[vertexIndex]);
            if (tangent.LengthSquared() < 1.0e-8f)
            {
                const Vector3 axis = fabsf(normal.y) < 0.9f ? Vector3::UnitY : Vector3::UnitX;
                tangent = axis.Cross(normal);
            }
            tangent.Normalize();
            const float handedness = normal.Cross(tangent).Dot(bitangentAccum[vertexIndex]) < 0.0f
                                          ? -1.0f
                                          : 1.0f;
            vertex.Tangent = Vector4(tangent.x, tangent.y, tangent.z, handedness);
        }
    }

    void FillNodeData(
        const tinygltf::Model& gltfModel,
        int nodeIdx,
        const Matrix& parentTransform,
        float sceneScale,
        bool bInvertY,
        uint32_t& vtxOffset,
        uint32_t& idxOffset,
        LoadedModel& model)
    {
        const auto& node = gltfModel.nodes[nodeIdx];

        Matrix localTransform = getLocalNodeTransform(gltfModel, nodeIdx);
        // SimpleMath uses row-vector multiplication (v' = v * M), so local applies before parent.
        Matrix globalTransform = localTransform * parentTransform;
        // Normal transform = inverse-transpose of globalTransform (SimpleMath returns by value).
        Matrix normalTransform = globalTransform.Invert().Transpose();

        if (node.mesh >= 0)
        {
            const auto& gltfMesh = gltfModel.meshes[node.mesh];

            int primIndex = 0;
            for (const auto& primitive : gltfMesh.primitives)
            {
                if (primitive.mode != TINYGLTF_MODE_TRIANGLES)
                {
                    ElysiaHelper::Log::Warn("GLTFLoader: glTF primitive has unsupported primitive mode (%i)! Skipping.",
                                            primitive.mode);
                    continue;
                }

                const bool indexed = primitive.indices != -1;
                uint32_t vertexCount = gltfModel.accessors[primitive.attributes.at("POSITION")].count;
                const size_t triangleCount = vertexCount / 3;

                int positionsAccessor = -1;
                int normalsAccessor = -1;
                int texCoordsAccessor = -1;
                int tangentAccessor = -1;
                int colorsAccessor = -1;
                int weightsAccessor = -1;
                int jointsAccessor = -1;
                auto attributeIt = primitive.attributes.find("POSITION");
                if (attributeIt == primitive.attributes.end())
                {
                    ElysiaHelper::Log::Warn("GLTFLoader: glTF primitive does not have position attribute! Skipping.");
                    continue;
                }
                positionsAccessor = attributeIt->second;

                attributeIt = primitive.attributes.find("NORMAL");
                if (attributeIt == primitive.attributes.end())
                {
                    ElysiaHelper::Log::Warn("GLTFLoader: glTF primitive does not have normal attribute! Skipping.");
                    continue;
                }
                normalsAccessor = attributeIt->second;

                attributeIt = primitive.attributes.find("TEXCOORD_0");
                if (attributeIt != primitive.attributes.end())
                {
                    texCoordsAccessor = attributeIt->second;
                }

                attributeIt = primitive.attributes.find("TANGENT");
                if (attributeIt == primitive.attributes.end())
                {
                    ElysiaHelper::Log::Warn(
                        "GLTFLoader: glTF primitive does not have tangent attribute. Tangents will be generated.");
                }
                else
                {
                    tangentAccessor = attributeIt->second;
                }

                attributeIt = primitive.attributes.find("COLOR_0");
                if (attributeIt != primitive.attributes.end())
                {
                    colorsAccessor = attributeIt->second;
                }
                int colorNumComponents = 0;
                if (colorsAccessor != -1)
                {
                    const auto& accessor = gltfModel.accessors[colorsAccessor];
                    colorNumComponents = (accessor.type == TINYGLTF_TYPE_VEC3) ? 3 : 4;
                }

                LoadedModel::Mesh newMesh;

                std::string baseName = node.name.empty() ? (gltfMesh.name.empty() ? "Mesh" : gltfMesh.name) : node.name;
                newMesh.name = baseName + "_" + std::to_string(model.meshes.size());
                newMesh.materialIndex = primitive.material >= 0 ? primitive.material : 0;

                Vector3 sumColor = Vector3::Zero;
                for (size_t v = 0; v < vertexCount; ++v)
                {
                    bool res = true;
                    MeshVertex& vtx = model.vertices[vtxOffset + v];

                    // position
                    Vector3 position = Vector3::Zero;
                    res = getFloatBufferData(gltfModel, positionsAccessor, v, 3, &position.x);
                    assert(res);
                    position = Vector3::Transform(position, globalTransform);
                    position *= sceneScale;

                    // normal
                    Vector3 normal = Vector3(0.0f, 1.0f, 0.0f);
                    if (normalsAccessor != -1)
                    {
                        res = getFloatBufferData(gltfModel, normalsAccessor, v, 3, &normal.x);
                        assert(res);
                        normal = Vector3::TransformNormal(normal, normalTransform);
                        normal.Normalize();
                    }

                    // texcoord
                    Vector2 uv = Vector2();
                    if (texCoordsAccessor != -1)
                    {
                        res = getFloatBufferData(gltfModel, texCoordsAccessor, v, 2, &uv.x);
                        assert(res);

                        if (bInvertY)
                        {
                            // uv.y = 1.0f - uv.y;
                        }
                    }

                    Vector4 tangent = Vector4(0.0f, 0.0f, 1.0f, 0.f);
                    if (tangentAccessor != -1)
                    {
                        res = getFloatBufferData(gltfModel, tangentAccessor, v, 4, &tangent.x);
                        assert(res);
                        auto temp = Vector3::TransformNormal(Vector3(tangent.x, tangent.y, tangent.z), normalTransform);
                        temp.Normalize();
                        tangent = Vector4(temp.x, temp.y, temp.z, tangent.w);
                    }

                    Vector4 color = Color::White;
                    if (colorsAccessor != -1)
                    {
                        float c[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                        res = getFloatBufferData(gltfModel, colorsAccessor, v, colorNumComponents, c);
                        assert(res);

                        color.x = c[0];
                        color.y = c[1];
                        color.z = c[2];
                        sumColor += Vector3(color.x, color.y, color.z);
                        if (colorNumComponents == 4)
                        {
                            color.w = c[3];
                        }
                    }
                    vtx.Color = color;

                    // 更新 AABB
                    newMesh.aabbMin = Vector3::Min(newMesh.aabbMin, position);
                    newMesh.aabbMax = Vector3::Max(newMesh.aabbMax, position);

                    vtx.Position = position;
                    vtx.Normal = normal;
                    vtx.UV = uv;
                    vtx.Tangent = tangent;
                }
                // sumColor /= vertexCount;
                newMesh.avgColor = sumColor;

                if (indexed)
                {
                    auto idxAcc = gltfModel.accessors[primitive.indices];
                    auto idxView = GetAccessorView(gltfModel, primitive.indices);
                    uint32_t iCount = gltfModel.accessors[primitive.indices].count;
                    if (iCount % 3 != 0)
                    {
                        ElysiaHelper::Log::Warn(
                            "GLTFLoader: glTF primitive has a index count that is not divisible by 3 (%i)! Skipping.",
                            iCount);
                        continue;
                    }
                    auto GetIndexValue = [](const tinygltf::Accessor& idxAcc,
                                            const GltfAccessorView& idxView,
                                            int index)
                    {
                        uint32_t localIdx = 0;
                        if (idxAcc.componentType == 5123)                   // unsigned short
                            localIdx = ((uint16_t*)idxView.dataPtr)[index]; // 这里不需要 Stride，因为索引是紧凑的
                        else if (idxAcc.componentType == 5125)              // unsigned int
                            localIdx = ((uint32_t*)idxView.dataPtr)[index];
                        else if (idxAcc.componentType == 5121) // unsigned byte
                            localIdx = ((uint8_t*)idxView.dataPtr)[index];

                        return localIdx;
                    };

                    for (size_t i = 0; i < iCount; i ++)
                    {
                        // ElysiaHelper::Log::Info("Index type:%i", idxAcc.componentType);
                        uint32_t i0 = GetIndexValue(idxAcc, idxView, i);

                        model.indices[idxOffset + i] = i0;
                    }

                    newMesh.numIndices = iCount;
                    newMesh.idxOffset = idxOffset;
                    idxOffset += iCount;
                }

                if (tangentAccessor < 0 && newMesh.numIndices >= 3)
                    GenerateTangents(model, vtxOffset, vertexCount, newMesh.idxOffset, newMesh.numIndices);

                newMesh.numVertices = vertexCount;
                newMesh.vtxOffset = vtxOffset;
                vtxOffset += vertexCount;

                model.meshes.push_back(newMesh);
                primIndex ++;
            }
        }

        for (int child : node.children)
            FillNodeData(gltfModel, child, globalTransform, sceneScale, bInvertY, vtxOffset, idxOffset, model);
    }

    void BindMaterialTextures(LoadedModel& model)
    {
        LoadGLTFMaterialResource(model.materials, L"", model.materialTextures);
    }

    bool ParseGLTFToCPU(const std::wstring& filePath,
                        bool bInvertTexcoordY,
                        bool bImportMeshes,
                        bool bImportSkeletons,
                        bool bImportAnimations,
                        float scale,
                        LoadedModel& model)
    {
        (void)bImportMeshes;
        (void)bImportSkeletons;
        (void)bImportAnimations;

        tinygltf::Model gltfModel;
        tinygltf::TinyGLTF loader;
        std::string err, warn;

        std::string fileName = WstringToString(filePath);
        ElysiaHelper::Log::Info("GLTFLoader: Loading \"%s\".", fileName.c_str());
        if (!loader.LoadASCIIFromFile(&gltfModel, &err, &warn, fileName))
        {
            if (!warn.empty())
            {
                ElysiaHelper::Log::Warn("GLTFLoader: Warning while loading file \"%s\": %s",
                                        fileName.c_str(),
                                        warn.c_str());
            }
            ElysiaHelper::Log::Error("GLTFLoader: Failed to load file \"%s\".", fileName.c_str());
            if (!err.empty())
            {
                ElysiaHelper::Log::Error("GLTFLoader: %s", err.c_str());
            }
            return false;
        }
        if (!warn.empty())
        {
            ElysiaHelper::Log::Warn("GLTFLoader: Warning while loading file \"%s\": %s",
                                    fileName.c_str(),
                                    warn.c_str());
        }
        if (!err.empty())
        {
            ElysiaHelper::Log::Error("GLTFLoader: %s", err.c_str());
        }

        auto fileDir = GetDirectoryFromFilePath(filePath);
        model.scale = scale;
        if (model.name.empty())
        {
            model.name = WstringToString(GetFileNameWithoutExtension(filePath.c_str()));
        }

        if (!gltfModel.meshes.empty())
        {
            int matIndex = 0;
            for (const auto& gMat : gltfModel.materials)
            {
                LoadedMaterial elysiaMat;
                if (gltfModel.materials.empty())
                {
                    elysiaMat.name = "default_material";
                    elysiaMat.alpha = LoadedMaterial::Alpha::Opaque;
                    elysiaMat.albedoFactor = Vector3::One;
                    elysiaMat.metallicFactor = 0.f;
                    elysiaMat.roughnessFactor = 1.f;
                    elysiaMat.emissiveFactor = Vector3::Zero;
                    elysiaMat.opacity = 1.f;
                    elysiaMat.textureNames[(int)MaterialTextureType::Albedo] = ElysiaRenderer::DefaultWhiteTexturePath;
                    elysiaMat.textureNames[(int)MaterialTextureType::Normal] = ElysiaRenderer::DefaultNormalTexturePath;
                    elysiaMat.textureNames[(int)MaterialTextureType::Metallic] =
                        ElysiaRenderer::DefaultBlackTexturePath;
                    elysiaMat.textureNames[(int)MaterialTextureType::Roughness] =
                        ElysiaRenderer::DefaultWhiteTexturePath;
                    elysiaMat.textureNames[(int)MaterialTextureType::Occlusion] =
                        ElysiaRenderer::DefaultWhiteTexturePath;
                    elysiaMat.textureNames[(int)MaterialTextureType::Emissive] =
                        ElysiaRenderer::DefaultWhiteTexturePath;
                    elysiaMat.textureNames[(int)MaterialTextureType::Height] = ElysiaRenderer::DefaultBlackTexturePath;
                    elysiaMat.textureNames[(int)MaterialTextureType::Specular] =
                        ElysiaRenderer::DefaultBlackTexturePath;

                    ElysiaHelper::Log::Warn("GLTFLoader: No materials found in file \"%s\". Using default material.",
                                            fileName.c_str());
                }

                elysiaMat.name = gMat.name.empty() ? "Material_" + std::to_string(matIndex) : gMat.name;
                elysiaMat.alpha = gMat.alphaMode == "OPAQUE"
                                      ? LoadedMaterial::Alpha::Opaque
                                      : gMat.alphaMode == "MASK"
                                      ? LoadedMaterial::Alpha::Masked
                                      : LoadedMaterial::Alpha::Blend;

                auto pbr = gMat.pbrMetallicRoughness;
                elysiaMat.albedoFactor = Vector3((float)pbr.baseColorFactor[0],
                                                 (float)pbr.baseColorFactor[1],
                                                 (float)pbr.baseColorFactor[2]);
                elysiaMat.normalFactor = static_cast<float>(gMat.normalTexture.scale);
                elysiaMat.metallicFactor = (float)pbr.metallicFactor;
                elysiaMat.roughnessFactor = (float)pbr.roughnessFactor;
                elysiaMat.emissiveFactor = Vector3((float)gMat.emissiveFactor[0],
                                                   (float)gMat.emissiveFactor[1],
                                                   (float)gMat.emissiveFactor[2]);
                elysiaMat.opacity = (float)pbr.baseColorFactor[3];
                elysiaMat.alphaCutoff = (elysiaMat.alpha == LoadedMaterial::Alpha::Masked)
                                            ? static_cast<float>(gMat.alphaCutoff)
                                            : 0.0f;
                elysiaMat.specularFactor = 0.5f;
                elysiaMat.shadingModelID = 1;

                // Resolve texture URI with MSFT_texture_dds preference when present.
                auto getTexturePath = [&](const tinygltf::Model& gltf, int textureIndex) -> std::wstring
                {
                    if (textureIndex < 0 || textureIndex >= static_cast<int>(gltf.textures.size()))
                        return L"";

                    const auto& tex = gltf.textures[textureIndex];
                    int imageIndex = tex.source;
                    auto ddsExt = tex.extensions.find("MSFT_texture_dds");
                    if (ddsExt != tex.extensions.end() && ddsExt->second.IsObject() &&
                        ddsExt->second.Has("source"))
                    {
                        const int ddsSource = ddsExt->second.Get("source").GetNumberAsInt();
                        if (ddsSource >= 0 && ddsSource < static_cast<int>(gltf.images.size()))
                            imageIndex = ddsSource;
                    }
                    if (imageIndex < 0 || imageIndex >= static_cast<int>(gltf.images.size()))
                        return L"";

                    return (std::filesystem::path(fileDir) / StringToWstring(gltf.images[imageIndex].uri))
                        .lexically_normal()
                        .wstring();
                };

                elysiaMat.textureNames[(int)MaterialTextureType::Albedo] = getTexturePath(
                    gltfModel,
                    pbr.baseColorTexture.index);
                elysiaMat.textureNames[(int)MaterialTextureType::Normal] = getTexturePath(
                    gltfModel,
                    gMat.normalTexture.index);
                elysiaMat.textureNames[(int)MaterialTextureType::Emissive] = getTexturePath(
                    gltfModel,
                    gMat.emissiveTexture.index);
                elysiaMat.textureNames[(int)MaterialTextureType::Roughness] = getTexturePath(
                    gltfModel,
                    pbr.metallicRoughnessTexture.index);
                elysiaMat.textureNames[(int)MaterialTextureType::Metallic] = getTexturePath(
                    gltfModel,
                    pbr.metallicRoughnessTexture.index);
                elysiaMat.textureNames[(int)MaterialTextureType::Occlusion] = getTexturePath(
                    gltfModel,
                    gMat.occlusionTexture.index);
                elysiaMat.textureNames[(int)MaterialTextureType::Specular] = L"";
                elysiaMat.textureNames[(int)MaterialTextureType::Height] = L"";

                // Support KHR_materials_pbrSpecularGlossiness (used by Amazon Lumberyard Bistro).
                auto sgExt = gMat.extensions.find("KHR_materials_pbrSpecularGlossiness");
                if (sgExt != gMat.extensions.end() && sgExt->second.IsObject())
                {
                    const auto& sg = sgExt->second;
                    if (sg.Has("diffuseFactor") && sg.Get("diffuseFactor").IsArray())
                    {
                        const auto& df = sg.Get("diffuseFactor");
                        if (df.ArrayLen() >= 3)
                        {
                            elysiaMat.albedoFactor = Vector3(
                                static_cast<float>(df.Get(0).GetNumberAsDouble()),
                                static_cast<float>(df.Get(1).GetNumberAsDouble()),
                                static_cast<float>(df.Get(2).GetNumberAsDouble()));
                        }
                        if (df.ArrayLen() >= 4)
                        {
                            elysiaMat.opacity = static_cast<float>(df.Get(3).GetNumberAsDouble());
                        }
                    }

                    Vector3 specFactor(1.0f, 1.0f, 1.0f);
                    if (sg.Has("specularFactor") && sg.Get("specularFactor").IsArray())
                    {
                        const auto& sf = sg.Get("specularFactor");
                        if (sf.ArrayLen() >= 3)
                        {
                            specFactor = Vector3(
                                static_cast<float>(sf.Get(0).GetNumberAsDouble()),
                                static_cast<float>(sf.Get(1).GetNumberAsDouble()),
                                static_cast<float>(sf.Get(2).GetNumberAsDouble()));
                        }
                    }

                    float glossinessFactor = 1.0f;
                    if (sg.Has("glossinessFactor"))
                    {
                        glossinessFactor = static_cast<float>(sg.Get("glossinessFactor").GetNumberAsDouble());
                    }

                    int diffuseTexIndex = -1;
                    if (sg.Has("diffuseTexture") && sg.Get("diffuseTexture").IsObject() &&
                        sg.Get("diffuseTexture").Has("index"))
                    {
                        diffuseTexIndex = sg.Get("diffuseTexture").Get("index").GetNumberAsInt();
                    }

                    int specGlossTexIndex = -1;
                    if (sg.Has("specularGlossinessTexture") && sg.Get("specularGlossinessTexture").IsObject() &&
                        sg.Get("specularGlossinessTexture").Has("index"))
                    {
                        specGlossTexIndex = sg.Get("specularGlossinessTexture").Get("index").GetNumberAsInt();
                    }

                    elysiaMat.textureNames[(int)MaterialTextureType::Albedo] = getTexturePath(
                        gltfModel,
                        diffuseTexIndex);
                    elysiaMat.textureNames[(int)MaterialTextureType::Specular] = getTexturePath(
                        gltfModel,
                        specGlossTexIndex);
                    elysiaMat.textureNames[(int)MaterialTextureType::Roughness] = L"";
                    elysiaMat.textureNames[(int)MaterialTextureType::Metallic] = L"";

                    const float maxSpec = std::max(specFactor.x, std::max(specFactor.y, specFactor.z));
                    if (specGlossTexIndex >= 0)
                    {
                        // Per-pixel SpecGloss->MetalRough conversion runs in GBuffer.hlsl.
                        elysiaMat.specularFactor = maxSpec;
                        elysiaMat.roughnessFactor = std::clamp(glossinessFactor, 0.0f, 1.0f);
                        elysiaMat.metallicFactor = 0.0f;
                    }
                    else
                    {
                        constexpr float kDielectricSpec = 0.04f;
                        const float oneMinusSpec = 1.0f - maxSpec;
                        const float perceivedDiff = std::sqrt(
                            0.299f * elysiaMat.albedoFactor.x * elysiaMat.albedoFactor.x +
                            0.587f * elysiaMat.albedoFactor.y * elysiaMat.albedoFactor.y +
                            0.114f * elysiaMat.albedoFactor.z * elysiaMat.albedoFactor.z);
                        const float perceivedSpec = std::sqrt(
                            0.299f * specFactor.x * specFactor.x +
                            0.587f * specFactor.y * specFactor.y +
                            0.114f * specFactor.z * specFactor.z);
                        float metallic = 0.0f;
                        if (perceivedSpec >= kDielectricSpec)
                        {
                            const float a = kDielectricSpec;
                            const float b = perceivedDiff * oneMinusSpec / (1.0f - a) + perceivedSpec - 2.0f * a;
                            const float c = a - perceivedSpec;
                            const float D = std::max(b * b - 4.0f * a * c, 0.0f);
                            metallic = std::clamp((-b + std::sqrt(D)) / (2.0f * a), 0.0f, 1.0f);
                        }
                        const Vector3 baseFromDiff = elysiaMat.albedoFactor *
                            (oneMinusSpec / (1.0f - kDielectricSpec)) / std::max(1.0f - metallic, 1e-4f);
                        const Vector3 baseFromSpec = (specFactor - Vector3(kDielectricSpec * (1.0f - metallic))) /
                            std::max(metallic, 1e-4f);
                        const float blend = metallic * metallic;
                        elysiaMat.albedoFactor = Vector3(
                            std::clamp(baseFromDiff.x * (1.0f - blend) + baseFromSpec.x * blend, 0.0f, 1.0f),
                            std::clamp(baseFromDiff.y * (1.0f - blend) + baseFromSpec.y * blend, 0.0f, 1.0f),
                            std::clamp(baseFromDiff.z * (1.0f - blend) + baseFromSpec.z * blend, 0.0f, 1.0f));
                        elysiaMat.metallicFactor = metallic;
                        elysiaMat.roughnessFactor = std::clamp(1.0f - glossinessFactor, 0.04f, 1.0f);
                        elysiaMat.specularFactor = 0.5f;
                    }
                }

                model.materials.push_back(elysiaMat);
                matIndex ++;
            }
        }

        uint32_t totalV = 0, totalI = 0;
        std::function<void(int)> preCount = [&](int n)
        {
            const auto& node = gltfModel.nodes[n];
            if (node.mesh >= 0)
            {
                for (const auto& p : gltfModel.meshes[node.mesh].primitives)
                {
                    totalV += (uint32_t)gltfModel.accessors[p.attributes.at("POSITION")].count;
                    if (p.indices >= 0)
                    {
                        totalI += (uint32_t)gltfModel.accessors[p.indices].count;
                    }
                }
            }
            for (int c : node.children)
                preCount(c);
        };
        const auto& scene = gltfModel.scenes[gltfModel.defaultScene >= 0 ? gltfModel.defaultScene : 0];
        for (int r : scene.nodes)
            preCount(r);

        model.vertices.resize(totalV);
        model.indices.resize(totalI);
        model.meshes.clear();

        uint32_t currentV = 0, currentI = 0;
        for (int r : scene.nodes)
            FillNodeData(gltfModel, r, Matrix::Identity, scale, bInvertTexcoordY, currentV, currentI, model);

        CalculateModelTransformFromBounds(model);
        return true;
    }

    bool LoadGLTFModel(const std::wstring& filePath,
                       bool bInvertTexcoordY,
                       bool bImportMeshes,
                       bool bImportSkeletons,
                       bool bImportAnimations,
                       float scale,
                       LoadedModel& model)
    {
        if (!ParseGLTFToCPU(filePath,
                            bInvertTexcoordY,
                            bImportMeshes,
                            bImportSkeletons,
                            bImportAnimations,
                            scale,
                            model))
        {
            return false;
        }

        BindMaterialTextures(model);
        return CreateGpuResources(model);
    }
#endif
}