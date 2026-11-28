#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <boost/unordered/unordered_flat_map.hpp>

namespace mpq
{
    enum class AlphaMode : uint8_t
    {
        Opaque,
        Mask,
        Blend,
    };

    struct SceneMaterial
    {
        std::string texture;
        bool repeatS;
        bool repeatT;
        AlphaMode alpha;
        bool twoSided;
    };

    struct ScenePrimitive
    {
        std::vector<float> positions;
        std::vector<float> normals;
        std::vector<float> uvs;
        std::vector<uint32_t> indices;
        uint32_t material;
    };

    struct SceneNode
    {
        std::string name;
        std::optional<uint32_t> mesh;
        std::array<float, 3> translation{};
        std::array<float, 4> rotation{ 0, 0, 0, 1 };
        float scale = 1;
        std::vector<uint32_t> children;
    };

    // Positions, normals and rotations are in the client's axes, z up.
    struct Scene
    {
        std::vector<SceneMaterial> materials;
        std::vector<std::vector<ScenePrimitive>> meshes;
        std::vector<SceneNode> nodes;
        std::vector<uint32_t> roots;
    };

    struct ModelMesh
    {
        uint32_t mesh;
        uint16_t geoset;
    };

    struct WmoDoodad
    {
        std::string model;
        std::array<float, 3> position;
        std::array<float, 4> rotation;
        float scale;
    };

    struct WmoRoot
    {
        std::vector<SceneMaterial> materials;
        uint32_t groups;
        std::vector<WmoDoodad> doodads;
    };

    std::vector<ModelMesh> AddModelMeshes(Scene& scene, std::span<const uint8_t> model, std::span<const uint8_t> skin);
    uint32_t AddModelNode(Scene& scene, std::string name, std::span<const ModelMesh> meshes);
    WmoRoot ReadWmoRoot(std::span<const uint8_t> root);
    uint32_t AddWmoGroupMesh(Scene& scene, std::span<const uint8_t> group, uint32_t firstMaterial, uint32_t materials);

    using TexturePngs = boost::unordered_flat_map<std::string, std::vector<uint8_t>>;

    std::vector<uint8_t> EncodeGlb(const Scene& scene, const TexturePngs& pngs);
}
