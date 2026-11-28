#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Convert.h"
#include "MpqCore/Scene.h"
#include "MpqCore/Strings.h"

#include <array>

#include <boost/container/flat_set.hpp>

namespace mpq
{
    namespace
    {
        constexpr uint32_t kMver = FourCC("MVER");
        constexpr uint32_t kMohd = FourCC("MOHD");
        constexpr uint32_t kMotx = FourCC("MOTX");
        constexpr uint32_t kMomt = FourCC("MOMT");
        constexpr uint32_t kMogi = FourCC("MOGI");
        constexpr uint32_t kMosb = FourCC("MOSB");
        constexpr uint32_t kMopt = FourCC("MOPT");
        constexpr uint32_t kMolt = FourCC("MOLT");
        constexpr uint32_t kMods = FourCC("MODS");
        constexpr uint32_t kModn = FourCC("MODN");
        constexpr uint32_t kModd = FourCC("MODD");
        constexpr uint32_t kMogp = FourCC("MOGP");
        constexpr uint32_t kMovt = FourCC("MOVT");
        constexpr uint32_t kMovi = FourCC("MOVI");
        constexpr uint32_t kMoba = FourCC("MOBA");
        constexpr uint32_t kModr = FourCC("MODR");
        constexpr uint32_t kMolr = FourCC("MOLR");
        constexpr uint32_t kMliq = FourCC("MLIQ");
        constexpr uint32_t kMhdr = FourCC("MHDR");
        constexpr uint32_t kMtex = FourCC("MTEX");
        constexpr uint32_t kMmdx = FourCC("MMDX");
        constexpr uint32_t kMwmo = FourCC("MWMO");
        constexpr uint32_t kMwid = FourCC("MWID");
        constexpr uint32_t kMtxf = FourCC("MTXF");
        constexpr uint32_t kMddf = FourCC("MDDF");
        constexpr uint32_t kModf = FourCC("MODF");
        constexpr uint32_t kMh2o = FourCC("MH2O");
        constexpr uint32_t kMcnk = FourCC("MCNK");
        constexpr uint32_t kMphd = FourCC("MPHD");
        constexpr uint32_t kMain = FourCC("MAIN");
        constexpr uint32_t kMaof = FourCC("MAOF");

        constexpr uint32_t kChunkHeaderSize = 8;
        constexpr uint32_t kWmoVersion = 17;
        constexpr uint32_t kMapVersion = 18;
        constexpr uint32_t kWmoIdOffset = 0x20;
        constexpr uint32_t kWmoFlagsOffset = 0x3C;
        constexpr uint32_t kGroupInfoSize = 0x20;
        constexpr uint32_t kGroupShowsSkybox = 0x40000;
        constexpr uint32_t kMaterialSize = 0x40;
        constexpr uint32_t kPortalSize = 0x14;
        constexpr uint32_t kLightSize = 0x30;
        constexpr uint32_t kDoodadSetSize = 0x20;
        constexpr uint32_t kDoodadSetNameSize = 20;
        constexpr uint32_t kDoodadSize = 0x28;
        constexpr uint32_t kDoodadNameMask = 0xFFFFFF;
        constexpr uint32_t kGroupHeaderSize = 0x44;
        constexpr uint32_t kGroupFlagsOffset = 0x08;
        constexpr uint32_t kGroupIdOffset = 0x38;
        constexpr uint32_t kVertexSize = 12;
        constexpr uint32_t kTriangleSize = 6;
        constexpr uint32_t kBatchSize = 0x18;
        constexpr uint32_t kReferenceSize = 2;
        constexpr uint32_t kModelPlacementSize = 0x24;
        constexpr uint32_t kWmoPlacementSize = 0x40;
        constexpr uint32_t kMapSide = 64;
        constexpr uint32_t kTileEntrySize = 8;
        constexpr uint32_t kTileHasTerrain = 0x1;
        constexpr uint32_t kNameIdSize = 4;
        constexpr uint32_t kTextureFlagsSize = 4;
        constexpr uint32_t kNoSpecularTexture = 0x1;
        constexpr std::string_view kSpecularSuffix = "_s.blp";
        constexpr std::string_view kNameSeparator("\0", 1);
        constexpr uint32_t kMonr = FourCC("MONR");
        constexpr uint32_t kMotv = FourCC("MOTV");
        constexpr uint32_t kMaterialFlagsOffset = 0x00;
        constexpr uint32_t kMaterialBlendOffset = 0x08;
        constexpr uint32_t kMaterialTextureOffset = 0x0C;
        constexpr uint32_t kMaterialTwoSided = 0x04;
        constexpr uint32_t kMaterialClampS = 0x40;
        constexpr uint32_t kMaterialClampT = 0x80;
        constexpr uint32_t kBlendOpaque = 0;
        constexpr uint32_t kBlendAlphaKey = 1;
        constexpr uint32_t kDoodadSetFirstOffset = 0x14;
        constexpr uint32_t kDoodadSetCountOffset = 0x18;
        constexpr uint32_t kDoodadPositionOffset = 0x04;
        constexpr uint32_t kDoodadRotationOffset = 0x10;
        constexpr uint32_t kDoodadScaleOffset = 0x20;
        constexpr uint32_t kBatchFirstIndexOffset = 0x0C;
        constexpr uint32_t kBatchIndexCountOffset = 0x10;
        constexpr uint32_t kBatchLowestVertexOffset = 0x12;
        constexpr uint32_t kBatchHighestVertexOffset = 0x14;
        constexpr uint32_t kBatchMaterialOffset = 0x17;
        constexpr uint32_t kNormalSize = 12;
        constexpr uint32_t kUvSize = 8;
        constexpr uint32_t kTileChunks = 16;
        constexpr uint32_t kChunkCells = 8;
        constexpr uint32_t kMcvt = FourCC("MCVT");
        constexpr uint32_t kChunkIndexXOffset = 0x04;
        constexpr uint32_t kChunkIndexYOffset = 0x08;
        constexpr uint32_t kChunkHeightsOffset = 0x14;
        constexpr uint32_t kChunkBaseHeightOffset = 0x70;
        constexpr uint32_t kOuterRow = kChunkCells + 1;
        constexpr uint32_t kChunkSteps = 2 * kChunkCells;
        static_assert(kTileHeightSide == kTileChunks * kChunkSteps + 1);

        struct Chunk
        {
            uint32_t tag;
            std::span<const uint8_t> data;
        };

        using Chunks = std::vector<Chunk>;

        std::string TagText(uint32_t tag)
        {
            const std::string text{ (char)(tag >> 24), (char)(tag >> 16), (char)(tag >> 8), (char)tag };
            const bool printable = std::all_of(text.begin(), text.end(), [](char c) { return c >= ' ' && c <= '~'; });
            return printable ? text : fmt::format("{:#010x}", tag);
        }

        Chunks ReadChunks(std::span<const uint8_t> bytes)
        {
            Chunks chunks;
            for (uint64_t at = 0; at < bytes.size();)
            {
                if (bytes.size() - at < kChunkHeaderSize)
                    RejectDecode(fmt::format("{} bytes after the last chunk", bytes.size() - at));
                const uint32_t tag = ReadValue<uint32_t>(bytes, at);
                const uint32_t size = ReadValue<uint32_t>(bytes, at + sizeof(uint32_t));
                at += kChunkHeaderSize;
                if (at + size > bytes.size())
                    RejectPastTheEnd(fmt::format("chunk {}", TagText(tag)));
                chunks.push_back({ tag, bytes.subspan(at, size) });
                at += size;
            }
            return chunks;
        }

        Chunks ReadVersioned(std::span<const uint8_t> bytes, uint32_t version)
        {
            Chunks chunks = ReadChunks(bytes);
            if (chunks.empty() || chunks.front().tag != kMver)
                RejectDecode("no MVER chunk at the start");
            RequireVersion(ReadValue<uint32_t>(chunks.front().data, 0), version);
            return chunks;
        }

        const Chunk* FindChunk(const Chunks& chunks, uint32_t tag)
        {
            const auto found = std::find_if(chunks.begin(), chunks.end(), [&](const Chunk& chunk) { return chunk.tag == tag; });
            return found == chunks.end() ? nullptr : &*found;
        }

        std::span<const uint8_t> ChunkData(const Chunks& chunks, uint32_t tag)
        {
            const Chunk* chunk = FindChunk(chunks, tag);
            return chunk ? chunk->data : std::span<const uint8_t>();
        }

        std::span<const uint8_t> RequireChunk(const Chunks& chunks, uint32_t tag)
        {
            const Chunk* chunk = FindChunk(chunks, tag);
            if (!chunk)
                RejectDecode(fmt::format("no {} chunk", TagText(tag)));
            return chunk->data;
        }

        uint32_t RecordCount(const Chunks& chunks, uint32_t tag, uint32_t recordSize)
        {
            return (uint32_t)(ChunkData(chunks, tag).size() / recordSize);
        }

        std::string_view TableText(std::span<const uint8_t> table)
        {
            return { (const char*)table.data(), table.size() };
        }

        std::vector<std::string> Names(std::span<const uint8_t> table)
        {
            std::vector<std::string> names;
            ForEachPart(TableText(table), kNameSeparator, [&](std::string_view name) { names.emplace_back(name); });
            return names;
        }

        std::string NameAt(std::span<const uint8_t> table, uint32_t offset)
        {
            if (offset >= table.size())
                RejectDecode(fmt::format("name offset {:#x} is past a name table of {} bytes", offset, table.size()));
            const std::string_view text = TableText(table).substr(offset);
            return std::string(text.substr(0, text.find('\0')));
        }

        json OptionalName(std::span<const uint8_t> table)
        {
            const std::string name = table.empty() ? std::string() : NameAt(table, 0);
            return name.empty() ? json(nullptr) : json(name);
        }

        using NameOffsets = boost::container::flat_set<uint32_t>;

        std::vector<std::string> NamesAt(std::span<const uint8_t> table, const NameOffsets& offsets)
        {
            std::vector<std::string> names;
            for (const uint32_t offset : offsets)
                names.push_back(NameAt(table, offset));
            return names;
        }

        std::vector<std::string> PlacedDoodads(const Chunks& chunks)
        {
            const std::span<const uint8_t> placements = ChunkData(chunks, kModd);
            NameOffsets offsets;
            for (uint64_t at = 0; at + kDoodadSize <= placements.size(); at += kDoodadSize)
                offsets.insert(ReadValue<uint32_t>(placements, at) & kDoodadNameMask);
            return NamesAt(ChunkData(chunks, kModn), offsets);
        }

        std::vector<std::string> PlacedWmos(const Chunks& chunks)
        {
            const std::span<const uint8_t> ids = ChunkData(chunks, kMwid);
            const std::span<const uint8_t> placements = ChunkData(chunks, kModf);
            NameOffsets offsets;
            for (uint64_t at = 0; at + kWmoPlacementSize <= placements.size(); at += kWmoPlacementSize)
            {
                const uint32_t id = ReadValue<uint32_t>(placements, at);
                if ((uint64_t)id * kNameIdSize + kNameIdSize > ids.size())
                    RejectDecode(fmt::format("MODF names id {}, MWID has {}", id, ids.size() / kNameIdSize));
                offsets.insert(ReadValue<uint32_t>(ids, (uint64_t)id * kNameIdSize));
            }
            return NamesAt(ChunkData(chunks, kMwmo), offsets);
        }

        bool ShowsSkybox(std::span<const uint8_t> groups)
        {
            for (uint64_t at = 0; at + kGroupInfoSize <= groups.size(); at += kGroupInfoSize)
                if (ReadValue<uint32_t>(groups, at) & kGroupShowsSkybox)
                    return true;
            return false;
        }

        void AddTerrainTextures(std::vector<std::string>& loads, const std::vector<std::string>& textures, std::span<const uint8_t> flags)
        {
            if (!flags.empty() && flags.size() < textures.size() * kTextureFlagsSize)
                RejectDecode(fmt::format("MTXF has flags for {} of {} textures", flags.size() / kTextureFlagsSize, textures.size()));
            for (size_t i = 0; i < textures.size(); ++i)
            {
                loads.push_back(textures[i]);
                // With specular lighting on, the client loads <name>_s.blp in place of a texture whose MTXF flags lack bit 0x1.
                if (flags.empty() || !(ReadValue<uint32_t>(flags, i * kTextureFlagsSize) & kNoSpecularTexture))
                    loads.push_back(fmt::format("{}{}", StripExtension(textures[i]), kSpecularSuffix));
            }
        }

        void AddModels(std::vector<std::string>& loads, const std::vector<std::string>& models)
        {
            for (const std::string& model : models)
                loads.push_back(ClientModelName(model));
        }

        json DoodadSets(std::span<const uint8_t> sets)
        {
            json names = json::array();
            for (uint64_t at = 0; at + kDoodadSetSize <= sets.size(); at += kDoodadSetSize)
            {
                const std::string_view name((const char*)sets.data() + at, kDoodadSetNameSize);
                names.push_back(std::string(name.substr(0, name.find('\0'))));
            }
            return names;
        }

        ProbedFile ProbeWmoRoot(std::string_view name, const Chunks& chunks)
        {
            const std::span<const uint8_t> header = RequireChunk(chunks, kMohd);
            const uint32_t groups = RecordCount(chunks, kMogi, kGroupInfoSize);
            const std::vector<std::string> textures = Names(ChunkData(chunks, kMotx));
            const std::vector<std::string> models = PlacedDoodads(chunks);
            const json skybox = OptionalName(ChunkData(chunks, kMosb));

            ProbedFile probed{ json{
                { "format", "WMO v17" },
                { "wmo_id", ReadValue<uint32_t>(header, kWmoIdOffset) },
                { "flags", ReadValue<uint16_t>(header, kWmoFlagsOffset) },
                { "groups", groups },
                { "materials", RecordCount(chunks, kMomt, kMaterialSize) },
                { "portals", RecordCount(chunks, kMopt, kPortalSize) },
                { "lights", RecordCount(chunks, kMolt, kLightSize) },
                { "doodads", RecordCount(chunks, kModd, kDoodadSize) },
                { "doodad_sets", DoodadSets(ChunkData(chunks, kMods)) },
                { "skybox", skybox },
                { "textures", textures },
                { "doodad_models", models },
            } };
            for (uint32_t i = 0; i < groups; ++i)
                probed.loads.push_back(fmt::format("{}_{:03}.wmo", StripExtension(name), i));
            probed.loads.insert(probed.loads.end(), textures.begin(), textures.end());
            AddModels(probed.loads, models);
            if (skybox.is_string() && ShowsSkybox(ChunkData(chunks, kMogi)))
                probed.loads.push_back(ClientModelName(skybox.get<std::string>()));
            return probed;
        }

        ProbedFile ProbeWmoGroup(std::span<const uint8_t> group)
        {
            if (group.size() < kGroupHeaderSize)
                RejectDecode("the MOGP header is cut short");
            const Chunks parts = ReadChunks(group.subspan(kGroupHeaderSize));
            return { json{
                { "format", "WMO v17 group" },
                { "flags", ReadValue<uint32_t>(group, kGroupFlagsOffset) },
                { "group_id", ReadValue<uint32_t>(group, kGroupIdOffset) },
                { "vertices", RecordCount(parts, kMovt, kVertexSize) },
                { "triangles", RecordCount(parts, kMovi, kTriangleSize) },
                { "batches", RecordCount(parts, kMoba, kBatchSize) },
                { "doodad_refs", RecordCount(parts, kModr, kReferenceSize) },
                { "light_refs", RecordCount(parts, kMolr, kReferenceSize) },
                { "liquid", FindChunk(parts, kMliq) != nullptr },
            } };
        }

        std::vector<MapTile> TerrainTiles(const Chunks& chunks)
        {
            const std::span<const uint8_t> entries = RequireChunk(chunks, kMain);
            std::vector<MapTile> tiles;
            for (uint32_t i = 0; i < kMapSide * kMapSide; ++i)
                if (ReadValue<uint32_t>(entries, (uint64_t)i * kTileEntrySize) & kTileHasTerrain)
                    tiles.push_back({ i % kMapSide, i / kMapSide });
            return tiles;
        }

        std::array<float, 3> ReadPoint(std::span<const uint8_t> bytes, uint64_t at)
        {
            return { ReadValue<float>(bytes, at), ReadValue<float>(bytes, at + sizeof(float)), ReadValue<float>(bytes, at + 2 * sizeof(float)) };
        }

        SceneMaterial WmoMaterial(std::span<const uint8_t> materials, uint64_t at, std::span<const uint8_t> textures)
        {
            const uint32_t flags = ReadValue<uint32_t>(materials, at + kMaterialFlagsOffset);
            const uint32_t blend = ReadValue<uint32_t>(materials, at + kMaterialBlendOffset);
            return { NameAt(textures, ReadValue<uint32_t>(materials, at + kMaterialTextureOffset)), !(flags & kMaterialClampS), !(flags & kMaterialClampT),
                     blend == kBlendOpaque ? AlphaMode::Opaque : blend == kBlendAlphaKey ? AlphaMode::Mask : AlphaMode::Blend, (flags & kMaterialTwoSided) != 0 };
        }

        std::vector<WmoDoodad> DefaultDoodads(const Chunks& chunks)
        {
            const std::span<const uint8_t> sets = ChunkData(chunks, kMods);
            if (sets.size() < kDoodadSetSize)
                return {};
            const std::span<const uint8_t> placements = ChunkData(chunks, kModd);
            const std::span<const uint8_t> names = ChunkData(chunks, kModn);
            const uint32_t first = ReadValue<uint32_t>(sets, kDoodadSetFirstOffset);
            const uint32_t count = ReadValue<uint32_t>(sets, kDoodadSetCountOffset);
            if (((uint64_t)first + count) * kDoodadSize > placements.size())
                RejectDecode(fmt::format("doodad set 0 places doodads {} to {}, MODD has {}", first, (uint64_t)first + count, placements.size() / kDoodadSize));
            std::vector<WmoDoodad> doodads;
            for (uint32_t i = first; i < first + count; ++i)
            {
                const uint64_t at = (uint64_t)i * kDoodadSize;
                const std::array<float, 3> axis = ReadPoint(placements, at + kDoodadRotationOffset);
                doodads.push_back({ NameAt(names, ReadValue<uint32_t>(placements, at) & kDoodadNameMask), ReadPoint(placements, at + kDoodadPositionOffset),
                                    { axis[0], axis[1], axis[2], ReadValue<float>(placements, at + kDoodadRotationOffset + 3 * sizeof(float)) },
                                    ReadValue<float>(placements, at + kDoodadScaleOffset) });
            }
            return doodads;
        }

        ScenePrimitive WmoBatch(const Chunks& parts, uint64_t batch, uint32_t firstMaterial, uint32_t materials)
        {
            const std::span<const uint8_t> batches = ChunkData(parts, kMoba);
            const std::span<const uint8_t> positions = ChunkData(parts, kMovt);
            const std::span<const uint8_t> normals = ChunkData(parts, kMonr);
            const std::span<const uint8_t> uvs = ChunkData(parts, kMotv);
            const std::span<const uint8_t> indices = ChunkData(parts, kMovi);
            const uint64_t vertices = positions.size() / kVertexSize;
            const uint64_t at = batch * kBatchSize;
            const uint32_t firstIndex = ReadValue<uint32_t>(batches, at + kBatchFirstIndexOffset);
            const uint32_t indexCount = ReadValue<uint16_t>(batches, at + kBatchIndexCountOffset);
            const uint32_t lowest = ReadValue<uint16_t>(batches, at + kBatchLowestVertexOffset);
            const uint32_t highest = ReadValue<uint16_t>(batches, at + kBatchHighestVertexOffset);
            const uint32_t material = ReadValue<uint8_t>(batches, at + kBatchMaterialOffset);
            if (((uint64_t)firstIndex + indexCount) * sizeof(uint16_t) > indices.size() || highest >= vertices || lowest > highest)
                RejectDecode(fmt::format("batch {} reaches past the {} vertices or {} indices of the group", batch, vertices, indices.size() / sizeof(uint16_t)));
            if (material >= materials)
                RejectDecode(fmt::format("batch {} names material {} of {}", batch, material, materials));

            ScenePrimitive primitive{ {}, {}, {}, {}, firstMaterial + material };
            const bool withNormals = normals.size() / kNormalSize == vertices, withUvs = uvs.size() / kUvSize == vertices;
            for (uint32_t v = lowest; v <= highest; ++v)
            {
                const std::array<float, 3> position = ReadPoint(positions, (uint64_t)v * kVertexSize);
                primitive.positions.insert(primitive.positions.end(), position.begin(), position.end());
                if (withNormals)
                {
                    const std::array<float, 3> normal = ReadPoint(normals, (uint64_t)v * kNormalSize);
                    primitive.normals.insert(primitive.normals.end(), normal.begin(), normal.end());
                }
                if (withUvs)
                {
                    primitive.uvs.push_back(ReadValue<float>(uvs, (uint64_t)v * kUvSize));
                    primitive.uvs.push_back(ReadValue<float>(uvs, (uint64_t)v * kUvSize + sizeof(float)));
                }
            }
            for (uint32_t i = firstIndex; i < firstIndex + indexCount; ++i)
            {
                const uint32_t vertex = ReadValue<uint16_t>(indices, (uint64_t)i * sizeof(uint16_t));
                if (vertex < lowest || vertex > highest)
                    RejectDecode(fmt::format("batch {} has a triangle on vertex {} outside {} to {}", batch, vertex, lowest, highest));
                primitive.indices.push_back(vertex - lowest);
            }
            return primitive;
        }
    }

    ProbedFile ProbeWmo(std::string_view name, const std::vector<uint8_t>& bytes)
    {
        const Chunks chunks = ReadVersioned(bytes, kWmoVersion);
        if (const Chunk* group = FindChunk(chunks, kMogp))
            return ProbeWmoGroup(group->data);
        return ProbeWmoRoot(name, chunks);
    }

    ProbedFile ProbeAdt(std::string_view, const std::vector<uint8_t>& bytes)
    {
        const Chunks chunks = ReadVersioned(bytes, kMapVersion);
        const std::vector<std::string> textures = Names(ChunkData(chunks, kMtex));
        const std::vector<std::string> models = Names(ChunkData(chunks, kMmdx));
        const std::vector<std::string> wmos = Names(ChunkData(chunks, kMwmo));
        ProbedFile probed{ json{
            { "format", "ADT v18" },
            { "flags", ReadValue<uint32_t>(RequireChunk(chunks, kMhdr), 0) },
            { "chunks", std::count_if(chunks.begin(), chunks.end(), [](const Chunk& chunk) { return chunk.tag == kMcnk; }) },
            { "water", FindChunk(chunks, kMh2o) != nullptr },
            { "textures", textures },
            { "models", models },
            { "model_placements", RecordCount(chunks, kMddf, kModelPlacementSize) },
            { "wmos", wmos },
            { "wmo_placements", RecordCount(chunks, kModf, kWmoPlacementSize) },
        } };
        AddTerrainTextures(probed.loads, textures, ChunkData(chunks, kMtxf));
        AddModels(probed.loads, models);
        probed.loads.insert(probed.loads.end(), wmos.begin(), wmos.end());
        return probed;
    }

    ProbedFile ProbeWdt(std::string_view name, const std::vector<uint8_t>& bytes)
    {
        const Chunks chunks = ReadVersioned(bytes, kMapVersion);
        const json wmo = OptionalName(ChunkData(chunks, kMwmo));
        ProbedFile probed;
        for (const MapTile& tile : TerrainTiles(chunks))
            probed.loads.push_back(fmt::format("{}_{}_{}.adt", StripExtension(name), tile.x, tile.y));
        probed.facts = {
            { "format", "WDT v18" },
            { "flags", ReadValue<uint32_t>(RequireChunk(chunks, kMphd), 0) },
            { "tiles", probed.loads.size() },
            { "wmo", wmo },
        };
        if (wmo.is_string())
            probed.loads.push_back(wmo.get<std::string>());
        return probed;
    }

    ProbedFile ProbeWdl(std::string_view, const std::vector<uint8_t>& bytes)
    {
        const Chunks chunks = ReadVersioned(bytes, kMapVersion);
        const std::span<const uint8_t> offsets = RequireChunk(chunks, kMaof);
        uint32_t tiles = 0;
        for (uint32_t i = 0; i < kMapSide * kMapSide; ++i)
            tiles += ReadValue<uint32_t>(offsets, (uint64_t)i * sizeof(uint32_t)) != 0;
        const std::vector<std::string> wmos = PlacedWmos(chunks);
        return { json{ { "format", "WDL v18" }, { "tiles", tiles }, { "wmos", wmos } }, wmos };
    }

    std::vector<MapTile> ReadTerrainTiles(std::span<const uint8_t> wdt)
    {
        return TerrainTiles(ReadVersioned(wdt, kMapVersion));
    }

    std::vector<float> ReadTileHeights(std::span<const uint8_t> adt)
    {
        const Chunks chunks = ReadVersioned(adt, kMapVersion);
        std::vector<float> heights((size_t)kTileHeightSide * kTileHeightSide);
        std::vector<bool> seen(kTileChunks * kTileChunks);
        for (const Chunk& chunk : chunks)
        {
            if (chunk.tag != kMcnk)
                continue;
            const uint32_t x = ReadValue<uint32_t>(chunk.data, kChunkIndexXOffset), y = ReadValue<uint32_t>(chunk.data, kChunkIndexYOffset);
            if (x >= kTileChunks || y >= kTileChunks || seen[y * kTileChunks + x])
                RejectDecode(fmt::format("MCNK {}, {} is outside the {} by {} chunks of a tile or comes twice", x, y, kTileChunks, kTileChunks));
            seen[y * kTileChunks + x] = true;
            const uint32_t at = ReadValue<uint32_t>(chunk.data, kChunkHeightsOffset);
            if (at < kChunkHeaderSize || ReadValue<uint32_t>(chunk.data, at - kChunkHeaderSize) != kMcvt)
                RejectDecode(fmt::format("MCNK {}, {} has no MCVT at {:#x}", x, y, at));
            const float base = ReadValue<float>(chunk.data, kChunkBaseHeightOffset);
            const auto cell = [&](uint32_t row, uint32_t column) -> float& { return heights[(size_t)(y * kChunkSteps + row) * kTileHeightSide + x * kChunkSteps + column]; };
            uint32_t next = 0;
            for (uint32_t row = 0; row <= kChunkSteps; ++row)
            {
                const bool outer = row % 2 == 0;
                for (uint32_t i = 0; i < (outer ? kOuterRow : kChunkCells); ++i)
                    cell(row, outer ? 2 * i : 2 * i + 1) = base + ReadValue<float>(chunk.data, at + (uint64_t)next++ * sizeof(float));
            }
            // The client draws a cell as four triangles around its inner height, so a point between two outer heights lies on a triangle's edge.
            for (uint32_t row = 0; row <= kChunkSteps; row += 2)
                for (uint32_t column = 1; column < kChunkSteps; column += 2)
                    cell(row, column) = (cell(row, column - 1) + cell(row, column + 1)) / 2;
            for (uint32_t row = 1; row < kChunkSteps; row += 2)
                for (uint32_t column = 0; column <= kChunkSteps; column += 2)
                    cell(row, column) = (cell(row - 1, column) + cell(row + 1, column)) / 2;
        }
        if (std::find(seen.begin(), seen.end(), false) != seen.end())
            RejectDecode(fmt::format("{} of the {} MCNK chunks of a tile", std::count(seen.begin(), seen.end(), true), seen.size()));
        return heights;
    }

    WmoRoot ReadWmoRoot(std::span<const uint8_t> root)
    {
        const Chunks chunks = ReadVersioned(root, kWmoVersion);
        if (FindChunk(chunks, kMogp))
            RejectDecode("a WMO group, not its root");
        RequireChunk(chunks, kMohd);
        const std::span<const uint8_t> materials = ChunkData(chunks, kMomt);
        const std::span<const uint8_t> textures = ChunkData(chunks, kMotx);
        WmoRoot out{ {}, RecordCount(chunks, kMogi, kGroupInfoSize), DefaultDoodads(chunks) };
        for (uint64_t at = 0; at + kMaterialSize <= materials.size(); at += kMaterialSize)
            out.materials.push_back(WmoMaterial(materials, at, textures));
        return out;
    }

    uint32_t AddWmoGroupMesh(Scene& scene, std::span<const uint8_t> group, uint32_t firstMaterial, uint32_t materials)
    {
        const Chunks chunks = ReadVersioned(group, kWmoVersion);
        const std::span<const uint8_t> header = RequireChunk(chunks, kMogp);
        if (header.size() < kGroupHeaderSize)
            RejectDecode("the MOGP header is cut short");
        const Chunks parts = ReadChunks(header.subspan(kGroupHeaderSize));
        std::vector<ScenePrimitive> primitives;
        for (uint64_t batch = 0; batch < RecordCount(parts, kMoba, kBatchSize); ++batch)
            primitives.push_back(WmoBatch(parts, batch, firstMaterial, materials));
        scene.meshes.push_back(std::move(primitives));
        return (uint32_t)scene.meshes.size() - 1;
    }
}
