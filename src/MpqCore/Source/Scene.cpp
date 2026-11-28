#include "MpqCore/Scene.h"
#include "MpqCore/Strings.h"

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#define TINYGLTF_NO_EXTERNAL_IMAGE
#include <tiny_gltf.h>

#include <cfloat>
#include <sstream>

namespace mpq
{
    namespace
    {
        constexpr size_t kBufferAlignment = 4;
        constexpr size_t kVec3 = 3;
        constexpr size_t kVec2 = 2;
        constexpr std::string_view kAlphaModes[] = { "OPAQUE", "MASK", "BLEND" };

        // glTF is y up: the client's (x, y, z) is (x, z, -y) there.
        std::array<float, 3> GltfAxes(const float* xyz)
        {
            return { xyz[0], xyz[2], -xyz[1] };
        }

        class GlbWriter
        {
        public:
            GlbWriter()
            {
                m_model.asset.version = "2.0";
                m_model.asset.generator = "WalkMPQ";
                m_model.buffers.emplace_back();
            }

            int View(std::span<const uint8_t> bytes, int target)
            {
                std::vector<unsigned char>& data = m_model.buffers.front().data;
                data.resize((data.size() + kBufferAlignment - 1) / kBufferAlignment * kBufferAlignment);
                tinygltf::BufferView view;
                view.buffer = 0;
                view.byteOffset = data.size();
                view.byteLength = bytes.size();
                view.target = target;
                data.insert(data.end(), bytes.begin(), bytes.end());
                m_model.bufferViews.push_back(std::move(view));
                return (int)m_model.bufferViews.size() - 1;
            }

            int Positions(std::span<const float> positions)
            {
                std::vector<float> converted;
                converted.reserve(positions.size());
                std::array<double, kVec3> low{ DBL_MAX, DBL_MAX, DBL_MAX }, high{ -DBL_MAX, -DBL_MAX, -DBL_MAX };
                for (size_t i = 0; i + kVec3 <= positions.size(); i += kVec3)
                {
                    const std::array<float, 3> point = GltfAxes(positions.data() + i);
                    for (size_t axis = 0; axis < kVec3; ++axis)
                    {
                        low[axis] = std::min<double>(low[axis], point[axis]);
                        high[axis] = std::max<double>(high[axis], point[axis]);
                    }
                    converted.insert(converted.end(), point.begin(), point.end());
                }
                tinygltf::Accessor& accessor = Floats(converted, TINYGLTF_TYPE_VEC3, kVec3);
                accessor.minValues.assign(low.begin(), low.end());
                accessor.maxValues.assign(high.begin(), high.end());
                return (int)m_model.accessors.size() - 1;
            }

            int Normals(std::span<const float> normals)
            {
                std::vector<float> converted;
                converted.reserve(normals.size());
                for (size_t i = 0; i + kVec3 <= normals.size(); i += kVec3)
                {
                    const std::array<float, 3> normal = GltfAxes(normals.data() + i);
                    converted.insert(converted.end(), normal.begin(), normal.end());
                }
                Floats(converted, TINYGLTF_TYPE_VEC3, kVec3);
                return (int)m_model.accessors.size() - 1;
            }

            int Uvs(std::span<const float> uvs)
            {
                Floats(uvs, TINYGLTF_TYPE_VEC2, kVec2);
                return (int)m_model.accessors.size() - 1;
            }

            int Indices(std::span<const uint32_t> indices)
            {
                tinygltf::Accessor accessor;
                accessor.bufferView = View(indices, TINYGLTF_TARGET_ELEMENT_ARRAY_BUFFER);
                accessor.componentType = TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT;
                accessor.type = TINYGLTF_TYPE_SCALAR;
                accessor.count = indices.size();
                m_model.accessors.push_back(std::move(accessor));
                return (int)m_model.accessors.size() - 1;
            }

            int Texture(const std::string& name, const std::vector<uint8_t>& png, bool repeatS, bool repeatT)
            {
                const auto image = m_images.try_emplace(name, (int)m_model.images.size());
                if (image.second)
                {
                    tinygltf::Image added;
                    added.name = name;
                    added.mimeType = "image/png";
                    added.bufferView = View(png, 0);
                    m_model.images.push_back(std::move(added));
                }
                const int sampler = Sampler(repeatS, repeatT);
                const auto texture = m_textures.try_emplace({ image.first->second, sampler }, (int)m_model.textures.size());
                if (texture.second)
                {
                    tinygltf::Texture added;
                    added.source = image.first->second;
                    added.sampler = sampler;
                    m_model.textures.push_back(std::move(added));
                }
                return texture.first->second;
            }

            tinygltf::Model& Model() { return m_model; }

        private:
            template <class Value>
            int View(std::span<const Value> values, int target)
            {
                return View(std::span((const uint8_t*)values.data(), values.size_bytes()), target);
            }

            tinygltf::Accessor& Floats(std::span<const float> values, int type, size_t components)
            {
                tinygltf::Accessor accessor;
                accessor.bufferView = View(values, TINYGLTF_TARGET_ARRAY_BUFFER);
                accessor.componentType = TINYGLTF_COMPONENT_TYPE_FLOAT;
                accessor.type = type;
                accessor.count = values.size() / components;
                return m_model.accessors.emplace_back(std::move(accessor));
            }

            int Sampler(bool repeatS, bool repeatT)
            {
                const auto found = m_samplers.try_emplace({ repeatS, repeatT }, (int)m_model.samplers.size());
                if (found.second)
                {
                    tinygltf::Sampler sampler;
                    sampler.wrapS = repeatS ? TINYGLTF_TEXTURE_WRAP_REPEAT : TINYGLTF_TEXTURE_WRAP_CLAMP_TO_EDGE;
                    sampler.wrapT = repeatT ? TINYGLTF_TEXTURE_WRAP_REPEAT : TINYGLTF_TEXTURE_WRAP_CLAMP_TO_EDGE;
                    m_model.samplers.push_back(std::move(sampler));
                }
                return found.first->second;
            }

            tinygltf::Model m_model;
            boost::unordered_flat_map<std::string, int> m_images;
            boost::unordered_flat_map<std::pair<bool, bool>, int> m_samplers;
            boost::unordered_flat_map<std::pair<int, int>, int> m_textures;
        };

        tinygltf::Material GltfMaterial(GlbWriter& writer, const SceneMaterial& material, const TexturePngs& pngs)
        {
            tinygltf::Material out;
            out.name = std::string(Leaf(material.texture));
            out.pbrMetallicRoughness.metallicFactor = 0;
            out.pbrMetallicRoughness.roughnessFactor = 1;
            out.alphaMode = std::string(kAlphaModes[(size_t)material.alpha]);
            out.doubleSided = material.twoSided;
            if (const auto png = pngs.find(material.texture); png != pngs.end())
                out.pbrMetallicRoughness.baseColorTexture.index = writer.Texture(material.texture, png->second, material.repeatS, material.repeatT);
            return out;
        }

        tinygltf::Primitive GltfPrimitive(GlbWriter& writer, const ScenePrimitive& primitive)
        {
            const size_t vertices = primitive.positions.size() / kVec3;
            tinygltf::Primitive out;
            out.mode = TINYGLTF_MODE_TRIANGLES;
            out.material = (int)primitive.material;
            out.attributes["POSITION"] = writer.Positions(primitive.positions);
            if (primitive.normals.size() == vertices * kVec3)
                out.attributes["NORMAL"] = writer.Normals(primitive.normals);
            if (primitive.uvs.size() == vertices * kVec2)
                out.attributes["TEXCOORD_0"] = writer.Uvs(primitive.uvs);
            out.indices = writer.Indices(primitive.indices);
            return out;
        }

        tinygltf::Node GltfNode(const SceneNode& node, const std::vector<int>& meshes)
        {
            tinygltf::Node out;
            out.name = node.name;
            if (node.mesh && meshes[*node.mesh] >= 0)
                out.mesh = meshes[*node.mesh];
            if (node.translation != std::array<float, 3>{})
            {
                const std::array<float, 3> translation = GltfAxes(node.translation.data());
                out.translation.assign(translation.begin(), translation.end());
            }
            if (node.rotation != std::array<float, 4>{ 0, 0, 0, 1 })
            {
                const std::array<float, 3> axis = GltfAxes(node.rotation.data());
                out.rotation = { axis[0], axis[1], axis[2], node.rotation[3] };
            }
            if (node.scale != 1)
                out.scale = { node.scale, node.scale, node.scale };
            out.children.assign(node.children.begin(), node.children.end());
            return out;
        }
    }

    uint32_t AddModelNode(Scene& scene, std::string name, std::span<const ModelMesh> meshes)
    {
        SceneNode model{ std::move(name) };
        for (const ModelMesh& mesh : meshes)
        {
            model.children.push_back((uint32_t)scene.nodes.size());
            scene.nodes.push_back({ fmt::format("geoset {}", mesh.geoset), mesh.mesh });
        }
        scene.nodes.push_back(std::move(model));
        return (uint32_t)scene.nodes.size() - 1;
    }

    std::vector<uint8_t> EncodeGlb(const Scene& scene, const TexturePngs& pngs)
    {
        GlbWriter writer;
        tinygltf::Model& model = writer.Model();
        for (const SceneMaterial& material : scene.materials)
            model.materials.push_back(GltfMaterial(writer, material, pngs));
        std::vector<int> meshes;
        for (const std::vector<ScenePrimitive>& primitives : scene.meshes)
        {
            if (primitives.empty())
            {
                meshes.push_back(-1);
                continue;
            }
            tinygltf::Mesh mesh;
            for (const ScenePrimitive& primitive : primitives)
                mesh.primitives.push_back(GltfPrimitive(writer, primitive));
            meshes.push_back((int)model.meshes.size());
            model.meshes.push_back(std::move(mesh));
        }
        for (const SceneNode& node : scene.nodes)
            model.nodes.push_back(GltfNode(node, meshes));
        tinygltf::Scene& root = model.scenes.emplace_back();
        root.nodes.assign(scene.roots.begin(), scene.roots.end());
        model.defaultScene = 0;

        std::ostringstream stream;
        tinygltf::TinyGLTF gltf;
        if (!gltf.WriteGltfSceneToStream(&model, stream, false, true))
            throw std::runtime_error("cannot write the glTF scene");
        const std::string glb = std::move(stream).str();
        return { glb.begin(), glb.end() };
    }
}
