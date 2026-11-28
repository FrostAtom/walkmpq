#include "MpqCore/Convert.h"
#include "MpqCore/ArchiveEdit.h"
#include "MpqCore/ArchiveOperations.h"
#include "MpqCore/Blp.h"
#include "MpqCore/Dbc.h"
#include "MpqCore/DbcSchema.h"
#include "MpqCore/GameFileSystem.h"
#include "MpqCore/Image.h"
#include "MpqCore/MpqArchive.h"
#include "MpqCore/Scene.h"
#include "MpqCore/Strings.h"

#include <cmath>

namespace fs = std::filesystem;

namespace mpq
{
    namespace
    {
        constexpr std::string_view kCopyCodec = "copy";
        constexpr std::string_view kPcmCodec = "pcm";
        constexpr std::string_view kImaAdpcmCodec = "ima-adpcm";
        constexpr std::string_view kMinimapFolder = "Textures\\Minimap";
        constexpr std::string_view kMinimapNames = "md5translate.trs";
        constexpr std::string_view kMinimapFolderLine = "dir:";
        constexpr size_t kMinimapNameChars = 39;
        constexpr uint32_t kMinimapTileSide = 256;
        constexpr uint32_t kRgba = 4;

        class DiskInput final : public ConvertInput
        {
        public:
            explicit DiskInput(const fs::path& path) : m_path(path), m_name(PathToUtf8(path)) {}

            const std::string& Name() const override { return m_name; }
            std::vector<uint8_t> Bytes() const override { return ReadInputFile(m_path); }
            FileBytes Beside(const std::string& name) const override { return ReadDiskFile(PathFromUtf8(name)); }
            FileBytes InClient(const std::string&) const override { return std::nullopt; }
            const fs::path& Path() const override { return m_path; }
            ClientRelease Release() const override { return ClientRelease::Wotlk; }

        private:
            fs::path m_path;
            std::string m_name;
        };

        class ClientInput final : public ConvertInput
        {
        public:
            ClientInput(const GameFileSystem& gfs, const std::string& name) : m_gfs(gfs), m_name(name) {}

            const std::string& Name() const override { return m_name; }

            std::vector<uint8_t> Bytes() const override
            {
                FileBytes bytes = m_gfs.Read(m_name);
                if (!bytes)
                    throw ArchiveError(Failure::NotFound, m_gfs.NotFoundMessage(m_name));
                return std::move(*bytes);
            }

            FileBytes Beside(const std::string& name) const override { return m_gfs.Read(name); }
            FileBytes InClient(const std::string& name) const override { return m_gfs.Read(name); }
            ClientRelease Release() const override { return m_gfs.Release(); }

            const fs::path& Path() const override { throw std::invalid_argument(fmt::format("{} is in the client: an archive converts from a file on disk", m_name)); }

        private:
            const GameFileSystem& m_gfs;
            std::string m_name;
        };

        bool ListsExtension(std::string_view list, std::string_view extension)
        {
            std::vector<std::string> extensions;
            boost::algorithm::split(extensions, list, boost::algorithm::is_space());
            return std::any_of(extensions.begin(), extensions.end(), [&](const std::string& listed) { return EqualsI(listed, extension); });
        }

        std::span<const uint8_t> TextBytes(std::string_view text)
        {
            return std::span((const uint8_t*)text.data(), text.size());
        }

        template <class Run>
        auto WithName(std::string_view name, Run run)
        {
            try
            {
                return run();
            }
            catch (const ArchiveError& error)
            {
                throw ArchiveError(error.Reason(), fmt::format("{}: {}", name, error.what()));
            }
        }

        json WrittenEntry(const fs::path& path, uint64_t bytes)
        {
            return { { "path", PathToUtf8(path) }, { "bytes", bytes } };
        }

        json WrittenFile(const fs::path& path, std::span<const uint8_t> bytes)
        {
            if (!WriteDiskFile(path, bytes))
                throw ArchiveError(Failure::WriteFailed, fmt::format("cannot write {}", PathToUtf8(path)));
            return WrittenEntry(path, bytes.size());
        }

        json Written(const fs::path& path, std::span<const uint8_t> bytes)
        {
            return { { "written", json::array({ WrittenFile(path, bytes) }) } };
        }

        json ConvertToBlp(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            const std::string codec = options.RequireText("codec");
            const uint32_t skipped = options.Count("skip_mips").value_or(0);
            options.RequireAllRead();
            const std::string_view extension = Extension(input.Name());
            if (codec != kCopyCodec)
                return Written(output, EncodeBlpDxt(DecodeTexture(extension, input.Bytes(), skipped), ParseDxtFormat(codec)));
            if (!EqualsI(extension, "blp"))
                throw std::invalid_argument(fmt::format("{} {} takes a BLP", options.Shown("codec"), kCopyCodec));
            return Written(output, DropTopMips(input.Bytes(), skipped));
        }

        Image PictureLevel(const ConvertInput& input, OptionReader& options)
        {
            const uint32_t skipped = options.Count("skip_mips").value_or(0);
            options.RequireAllRead();
            Texture texture = DecodeTexture(Extension(input.Name()), input.Bytes(), skipped);
            return std::move(texture.levels.front());
        }

        json ConvertToPng(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            return Written(output, EncodePng(PictureLevel(input, options)));
        }

        json ConvertToTga(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            return Written(output, EncodeTga(PictureLevel(input, options)));
        }

        using SoundEncoder = std::function<std::vector<uint8_t>(const Sound& sound)>;

        SoundEncoder ChosenSoundEncoder(OptionReader& options)
        {
            const std::string codec = options.RequireText("codec");
            const std::optional<uint32_t> blockSamples = options.Count("block_samples");
            options.RequireAllRead();
            if (codec == kPcmCodec && !blockSamples)
                return EncodePcmWav;
            if (codec == kImaAdpcmCodec && blockSamples)
                return [samples = *blockSamples](const Sound& sound) { return EncodeImaAdpcmWav(sound, samples); };
            throw std::invalid_argument(fmt::format("a WAV takes {0} {1}, or {0} {2} with {3} N", options.Shown("codec"), kPcmCodec, kImaAdpcmCodec, options.Shown("block_samples")));
        }

        json ConvertWav(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            const SoundEncoder encode = ChosenSoundEncoder(options);
            return Written(output, encode(DecodeWav(input.Bytes())));
        }

        json ConvertMp3(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            const SoundEncoder encode = ChosenSoundEncoder(options);
            return Written(output, encode(DecodeMp3(input.Bytes()).sound));
        }

        json ConvertModel(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            const std::vector<uint32_t> toAnim = options.Counts("to_anim");
            const std::vector<uint32_t> fromAnim = options.Counts("from_anim");
            options.RequireAllRead();
            const std::string outputName = PathToUtf8(output);
            ModelFiles files{ input.Bytes(), {} };
            const std::vector<ModelSequence> sequences = ReadModelSequences(files.model);
            for (uint32_t i = 0; i < sequences.size(); ++i)
                if (sequences[i].InAnimFile())
                    if (FileBytes anim = input.Beside(AnimFileName(input.Name(), sequences[i])))
                        files.anims.push_back({ i, std::move(*anim) });
            const ModelFiles converted = MoveAnimations(files, toAnim, fromAnim);
            json written = json::array({ WrittenFile(output, converted.model) });
            for (const AnimFile& anim : converted.anims)
                written.push_back(WrittenFile(PathFromUtf8(AnimFileName(outputName, sequences[anim.sequence])), anim.bytes));
            return { { "written", std::move(written) } };
        }

        json ConvertHeights(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            options.RequireAllRead();
            const std::vector<float> heights = ReadTileHeights(input.Bytes());
            const auto [lowest, highest] = std::minmax_element(heights.begin(), heights.end());
            const double range = (double)*highest - *lowest;
            std::vector<uint16_t> samples(heights.size());
            for (size_t i = 0; i < heights.size(); ++i)
                samples[i] = range > 0 ? (uint16_t)std::lround((heights[i] - *lowest) / range * UINT16_MAX) : 0;
            json out = Written(output, EncodeGreyPng16(kTileHeightSide, kTileHeightSide, samples));
            out["lowest"] = *lowest;
            out["highest"] = *highest;
            return out;
        }

        using MinimapNames = boost::unordered_flat_map<std::string, std::string>;

        // Wow.exe reads md5translate.trs by lines: "dir:" lines are skipped, a tab ends the tile's name and starts its file's name
        // (at most 39 characters), a later line wins, and a line whose single CR or LF is the last character of the file is not read.
        MinimapNames ReadMinimapNames(const std::vector<uint8_t>& bytes)
        {
            std::string_view text((const char*)bytes.data(), bytes.size());
            text = text.substr(0, text.find('\0'));
            MinimapNames names;
            for (size_t start = 0;;)
            {
                const size_t end = text.find_first_of("\r\n", start);
                if (end == std::string_view::npos || end + 1 >= text.size())
                    return names;
                const std::string_view line = text.substr(start, end - start);
                start = end + 1;
                const size_t tab = line.find('\t');
                if (line.starts_with(kMinimapFolderLine) || tab == std::string_view::npos)
                    continue;
                names[GameFileSystem::NormalizeName(std::string(line.substr(0, tab)))] = std::string(line.substr(tab + 1, kMinimapNameChars));
            }
        }

        void Paste(Image& canvas, const Image& tile, uint32_t left, uint32_t top)
        {
            for (uint32_t row = 0; row < tile.height; ++row)
                std::copy_n(tile.rgba.begin() + (size_t)row * tile.width * kRgba, (size_t)tile.width * kRgba, canvas.rgba.begin() + ((size_t)(top + row) * canvas.width + left) * kRgba);
        }

        Image DecodedTexture(const std::string& name, const std::vector<uint8_t>& bytes)
        {
            Image image;
            std::string error;
            if (!DecodeImage(Extension(name), bytes, image, &error))
                throw ArchiveError(Failure::DecodeFailed, fmt::format("{}: {}", name, error));
            return image;
        }

        json ConvertMinimap(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress& progress)
        {
            const uint32_t side = options.Count("tile_size").value_or(kMinimapTileSide);
            options.RequireAllRead();
            if (side == 0 || side > kMinimapTileSide)
                throw std::invalid_argument(fmt::format("{} takes 1 to {}", options.Shown("tile_size"), kMinimapTileSide));
            const std::vector<MapTile> tiles = ReadTerrainTiles(input.Bytes());
            if (tiles.empty())
                RejectDecode("no terrain tiles: the map is one WMO");
            const std::string namesFile = fmt::format("{}\\{}", kMinimapFolder, kMinimapNames);
            const FileBytes namesBytes = input.InClient(namesFile);
            if (!namesBytes)
                throw ArchiveError(Failure::NotFound, fmt::format("no {}: a minimap converts from a client or archive", namesFile));
            const MinimapNames names = ReadMinimapNames(*namesBytes);

            const auto [left, right] = std::minmax_element(tiles.begin(), tiles.end(), [](const MapTile& a, const MapTile& b) { return a.x < b.x; });
            const auto [top, bottom] = std::minmax_element(tiles.begin(), tiles.end(), [](const MapTile& a, const MapTile& b) { return a.y < b.y; });
            Image canvas;
            canvas.width = (right->x - left->x + 1) * side;
            canvas.height = (bottom->y - top->y + 1) * side;
            canvas.rgba.resize((size_t)canvas.width * canvas.height * kRgba);
            const std::string map(Leaf(StripExtension(input.Name())));
            json missing = json::array();
            for (size_t i = 0; i < tiles.size(); ++i)
            {
                progress("minimap", i, tiles.size());
                const MapTile& tile = tiles[i];
                const std::string key = fmt::format("{}\\map{}_{:02}.blp", map, tile.x, tile.y);
                const auto file = names.find(GameFileSystem::NormalizeName(key));
                if (file == names.end())
                {
                    missing.push_back(key);
                    continue;
                }
                const std::string texture = fmt::format("{}\\{}", kMinimapFolder, file->second);
                const FileBytes bytes = input.InClient(texture);
                if (!bytes)
                {
                    missing.push_back(texture);
                    continue;
                }
                Image image = DecodedTexture(texture, *bytes);
                if (image.width != side || image.height != side)
                    image = Resized(image, side, side);
                Paste(canvas, image, (tile.x - left->x) * side, (tile.y - top->y) * side);
            }
            json out = Written(output, EncodePng(canvas));
            out["tiles"] = tiles.size();
            out["missing"] = std::move(missing);
            return out;
        }

        json WrittenScene(const ConvertInput& input, const Scene& scene, const fs::path& output, json missing)
        {
            TexturePngs pngs;
            for (const SceneMaterial& material : scene.materials)
            {
                if (material.texture.empty() || pngs.contains(material.texture) || std::find(missing.begin(), missing.end(), material.texture) != missing.end())
                    continue;
                if (const FileBytes bytes = input.InClient(material.texture))
                    pngs.emplace(material.texture, EncodePng(DecodedTexture(material.texture, *bytes)));
                else
                    missing.push_back(material.texture);
            }
            json out = Written(output, EncodeGlb(scene, pngs));
            out["meshes"] = scene.meshes.size();
            out["textures"] = pngs.size();
            out["missing"] = std::move(missing);
            return out;
        }

        json ConvertModelScene(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            options.RequireAllRead();
            const std::string skinName = SkinFileName(input.Name(), 0);
            const FileBytes skin = input.Beside(skinName);
            if (!skin)
                throw ArchiveError(Failure::NotFound, fmt::format("no {}: a model is drawn by its skin", skinName));
            Scene scene;
            const std::vector<ModelMesh> meshes = AddModelMeshes(scene, input.Bytes(), *skin);
            scene.roots.push_back(AddModelNode(scene, std::string(Leaf(StripExtension(input.Name()))), meshes));
            return WrittenScene(input, scene, output, json::array());
        }

        using PlacedModels = boost::unordered_flat_map<std::string, std::vector<ModelMesh>>;

        const std::vector<ModelMesh>* PlacedModel(const ConvertInput& input, Scene& scene, PlacedModels& models, const std::string& name, json& missing)
        {
            if (const auto found = models.find(name); found != models.end())
                return &found->second;
            if (std::find(missing.begin(), missing.end(), name) != missing.end())
                return nullptr;
            const FileBytes model = input.InClient(name);
            const std::string skinName = SkinFileName(name, 0);
            const FileBytes skin = model ? input.InClient(skinName) : std::nullopt;
            if (!model || !skin)
            {
                missing.push_back(model ? skinName : name);
                return nullptr;
            }
            return &models.emplace(name, WithName(name, [&] { return AddModelMeshes(scene, *model, *skin); })).first->second;
        }

        json ConvertWmoScene(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress& progress)
        {
            options.RequireAllRead();
            const WmoRoot root = ReadWmoRoot(input.Bytes());
            Scene scene;
            scene.materials = root.materials;
            SceneNode wmo{ std::string(Leaf(StripExtension(input.Name()))) };
            json missing = json::array();
            for (uint32_t i = 0; i < root.groups; ++i)
            {
                progress("groups", i, root.groups);
                const std::string name = fmt::format("{}_{:03}.wmo", StripExtension(input.Name()), i);
                const FileBytes group = input.Beside(name);
                if (!group)
                {
                    missing.push_back(name);
                    continue;
                }
                const uint32_t mesh = WithName(name, [&] { return AddWmoGroupMesh(scene, *group, 0, (uint32_t)root.materials.size()); });
                wmo.children.push_back((uint32_t)scene.nodes.size());
                scene.nodes.push_back({ fmt::format("group {}", i), mesh });
            }
            PlacedModels models;
            for (const WmoDoodad& doodad : root.doodads)
            {
                const std::string name = ClientModelName(doodad.model);
                const std::vector<ModelMesh>* meshes = PlacedModel(input, scene, models, name, missing);
                if (!meshes)
                    continue;
                const uint32_t node = AddModelNode(scene, std::string(Leaf(StripExtension(name))), *meshes);
                scene.nodes[node].translation = doodad.position;
                scene.nodes[node].rotation = doodad.rotation;
                scene.nodes[node].scale = doodad.scale;
                wmo.children.push_back(node);
            }
            scene.nodes.push_back(std::move(wmo));
            scene.roots.push_back((uint32_t)scene.nodes.size() - 1);
            return WrittenScene(input, scene, output, std::move(missing));
        }

        const DbcSchema& SchemaOf(ClientRelease release, std::string_view name)
        {
            const DbcSchema* schema = FindSchema(release, name);
            if (!schema)
                throw ArchiveError(Failure::NotFound, fmt::format("no {} table is named like {}", ToString(release), Leaf(name)));
            return *schema;
        }

        json ConvertDbcToCsv(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            options.RequireAllRead();
            return Written(output, TextBytes(DbcToCsv(input.Bytes(), SchemaOf(input.Release(), input.Name()))));
        }

        json ConvertCsvToDbc(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress&)
        {
            options.RequireAllRead();
            const std::vector<uint8_t> csv = input.Bytes();
            return Written(output, CsvToDbc(std::string_view((const char*)csv.data(), csv.size()), SchemaOf(input.Release(), PathToUtf8(output))));
        }

        json ConvertArchive(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress& progress)
        {
            const ArchiveLayout layout = ReadArchiveLayout(options);
            json copy{ { "op", "copy" }, { "from", PathToUtf8(input.Path()) } };
            if (std::optional<std::string> method = options.Text("method"))
                copy["method"] = std::move(*method);
            options.RequireAllRead();
            const std::vector<Operation> operations{ ParseOperation(copy) };
            const EditReport report = CreateArchive(output, layout, CheckOperations(TargetForCreate(output, layout), operations), progress);
            std::error_code ec;
            json out{ { "written", json::array({ WrittenEntry(output, fs::file_size(output, ec)) }) } };
            out.update(EditReportJson(report));
            return out;
        }

        constexpr OptionSyntax kBlpOptions[] = { { "codec", "dxt1|dxt1a|dxt3|dxt5|copy", true }, { "skip_mips", "N", false } };
        constexpr OptionSyntax kPictureOptions[] = { { "skip_mips", "N", false } };
        constexpr OptionSyntax kSoundOptions[] = { { "codec", "pcm|ima-adpcm", true }, { "block_samples", "N", false } };
        constexpr OptionSyntax kModelOptions[] = { { "to_anim", "INDICES", false }, { "from_anim", "INDICES", false } };
        constexpr OptionSyntax kMinimapOptions[] = { { "tile_size", "N", false } };
        constexpr OptionSyntax kArchiveOptions[] = {
            { "format", "1|2|3|4", false }, { "sector", "N", false },          { "max_files", "N", false }, { "raw_chunk", "N", false },
            { "attributes", "COLUMNS", false }, { "no_listfile", "", false }, { "method", "METHOD", false },
        };

        constexpr Conversion kConversions[] = {
            { "blp png tga", "blp", kBlpOptions,
              "BLP2 DXT; dxt1a is DXT1 with 1-bit alpha, dxt1 drops alpha; a BLP keeps its mip levels, a PNG or TGA gets every level down to 1x1, less the top N skipped; copy takes a BLP and only drops levels",
              ConvertToBlp },
            { "blp png tga", "png", kPictureOptions, "the top level, or the level after N skipped", ConvertToPng },
            { "blp png tga", "tga", kPictureOptions, "the top level, or the level after N skipped", ConvertToTga },
            { "wav", "wav", kSoundOptions,
              "8 or 16-bit PCM or IMA ADPCM into 16-bit PCM, or into IMA ADPCM with N samples per block: 8k+1 up to 2041 that divides the number of frames, so the length stays",
              ConvertWav },
            { "mp3", "wav", kSoundOptions, "decoded into 16-bit PCM, or into IMA ADPCM as a WAV is", ConvertMp3 },
            { "m2", "m2", kModelOptions,
              "an M2 v264 with the keys of the sequences at INDICES moved into .anim files (to anim) or back into the model (from anim); the .anim files sit next to the model, named as the client looks for them",
              ConvertModel },
            { "m2", "glb", {},
              "the model in its rest pose through its 00.skin, a node per geoset, the textures the model names by file as PNG",
              ConvertModelScene },
            { "wmo", "glb", {},
              "the root with its groups, their textures as PNG, and the models of doodad set 0 placed in it",
              ConvertWmoScene },
            { "adt", "png", {}, "the heights of the tile as a 257x257 16-bit grey picture from the lowest to the highest, both in the report", ConvertHeights },
            { "wdt", "png", kMinimapOptions, "the minimap of the map from Textures\\Minimap, N pixels a tile (default 256)", ConvertMinimap },
            { "dbc", "csv", {}, "every field of a record, a localized string as 16 columns and its flags; the table comes from the file name", ConvertDbcToCsv },
            { "csv", "dbc", {}, "the CSV that dbc to csv writes, back into a DBC; the table comes from the name of the DBC", ConvertCsvToDbc },
            { "mpq", "mpq", kArchiveOptions, "every file into a new archive of that layout, compressed again with METHOD or with the method each file has", ConvertArchive },
        };

        ProbedFile ProbeTexture(std::string_view name, const std::vector<uint8_t>& bytes)
        {
            Image image;
            std::string error;
            if (!DecodeImage(Extension(name), bytes, image, &error))
                throw ArchiveError(Failure::DecodeFailed, error);
            return { json{ { "format", image.format }, { "width", image.width }, { "height", image.height }, { "mip_levels", image.mipLevels }, { "alpha", image.hasAlpha } } };
        }

        ProbedFile ProbeSound(std::string_view, const std::vector<uint8_t>& bytes)
        {
            const WavFormat format = ReadWavFormat(bytes);
            ProbedFile probed{ json{ { "format", "WAVE" }, { "codec", format.codec }, { "channels", format.channels }, { "rate", format.rate }, { "frames", format.frames } } };
            if (format.samplesPerBlock)
                probed.facts["samples_per_block"] = format.samplesPerBlock;
            return probed;
        }

        ProbedFile ProbeMp3(std::string_view, const std::vector<uint8_t>& bytes)
        {
            const Mp3 mp3 = DecodeMp3(bytes);
            return { json{ { "format", "MP3" },
                           { "channels", mp3.sound.channels },
                           { "rate", mp3.sound.rate },
                           { "frames", mp3.sound.samples.size() / mp3.sound.channels },
                           { "bitrate", mp3.bitrate } } };
        }

        ProbedFile ProbeTable(std::string_view, const std::vector<uint8_t>& bytes)
        {
            const std::optional<DbcHeader> header = ParseDbcHeader(bytes);
            if (!header)
                throw ArchiveError(Failure::DecodeFailed, "not a WDBC or WDB2 file");
            return { json{
                { "format", header->magic == kWdbcMagic ? "WDBC" : "WDB2" },
                { "records", header->recordCount },
                { "record_size", header->recordSize },
                { "fields", header->fieldCount },
                { "string_size", header->stringSize },
            } };
        }

        // Models and maps are read in their 3.3.5a versions only: M2 v264, and WMO / ADT / WDT before the changes of 4.x and 5.x.
        constexpr std::string_view kWotlkOnlyFormats = "m2 skin anim wmo adt wdt wdl";

        void RequireFormatOfRelease(ClientRelease release, std::string_view name)
        {
            if (release != ClientRelease::Wotlk && ListsExtension(kWotlkOnlyFormats, Extension(name)))
                throw ArchiveError(Failure::DecodeFailed, fmt::format("{}: models and maps are read from a 3.3.5a client only, this client is {}", name, ToString(release)));
        }

        // The struct of a table is that of the client the file comes from; a file on disk reads with the 3.3.5a rules.
        json WithTableStruct(json facts, ClientRelease release, std::string_view name)
        {
            if (!IsTableFileName(name))
                return facts;
            const DbcSchema* schema = FindSchema(release, name);
            facts["struct"] = schema ? json(schema->structName) : json(nullptr);
            return facts;
        }

        struct Probe
        {
            std::string_view extensions;
            ProbedFile (*run)(std::string_view name, const std::vector<uint8_t>& bytes);
        };

        constexpr Probe kProbes[] = {
            { "blp png tga", ProbeTexture }, { "wav", ProbeSound }, { "mp3", ProbeMp3 }, { "m2", ProbeModel }, { "skin", ProbeSkin }, { "wmo", ProbeWmo },
            { "adt", ProbeAdt },             { "wdt", ProbeWdt },   { "wdl", ProbeWdl }, { "dbc db2", ProbeTable },
        };

        ProbedFile Probed(std::string_view name, const std::vector<uint8_t>& bytes)
        {
            const auto probe = std::find_if(std::begin(kProbes), std::end(kProbes), [&](const Probe& row) { return ListsExtension(row.extensions, Extension(name)); });
            if (probe == std::end(kProbes))
                throw std::invalid_argument(fmt::format("probe reads {}, not {}", ProbedExtensions(), name));
            return WithName(name, [&] { return probe->run(name, bytes); });
        }

        json Converted(const ConvertInput& input, const fs::path& output, OptionReader& options, const ReportProgress& progress)
        {
            const std::string outputName = PathToUtf8(output);
            const std::string_view from = Extension(input.Name()), to = Extension(outputName);
            const auto conversion = std::find_if(std::begin(kConversions), std::end(kConversions), [&](const Conversion& row) { return ListsExtension(row.from, from) && EqualsI(row.to, to); });
            if (conversion == std::end(kConversions))
                throw std::invalid_argument(fmt::format("no conversion from .{} to .{}", from, to));
            if (!options.Flag("replace"))
                RejectExisting(output);
            return conversion->run(input, output, options, progress);
        }
    }

    std::span<const Conversion> Conversions()
    {
        return kConversions;
    }

    json ConvertFile(const fs::path& input, const fs::path& output, OptionReader& options, const ReportProgress& progress)
    {
        return Converted(DiskInput(input), output, options, progress);
    }

    json ConvertClientFile(const GameFileSystem& gfs, const std::string& name, const fs::path& output, OptionReader& options, const ReportProgress& progress)
    {
        RequireFormatOfRelease(gfs.Release(), name);
        return Converted(ClientInput(gfs, name), output, options, progress);
    }

    std::vector<uint8_t> ReadInputFile(const fs::path& file)
    {
        std::optional<std::vector<uint8_t>> bytes = ReadDiskFile(file);
        if (!bytes)
            throw ArchiveError(Failure::NotFound, fmt::format("cannot open {}", PathToUtf8(file)));
        return std::move(*bytes);
    }

    std::string ProbedExtensions()
    {
        std::string listed;
        for (const Probe& probe : kProbes)
            listed += fmt::format("{}{}", listed.empty() ? "" : " ", probe.extensions);
        return listed;
    }

    json ProbeFile(std::string_view name, const std::vector<uint8_t>& bytes)
    {
        return WithTableStruct(Probed(name, bytes).facts, ClientRelease::Wotlk, name);
    }

    json ProbeClientFile(const GameFileSystem& gfs, std::string_view name, const std::vector<uint8_t>& bytes)
    {
        RequireFormatOfRelease(gfs.Release(), name);
        ProbedFile probed = Probed(name, bytes);
        probed.facts = WithTableStruct(std::move(probed.facts), gfs.Release(), name);
        if (probed.loads.empty())
            return std::move(probed.facts);
        boost::unordered_flat_set<std::string> checked;
        json missing = json::array();
        for (const std::string& file : probed.loads)
            if (checked.insert(GameFileSystem::NormalizeName(file)).second && !gfs.Exists(file))
                missing.push_back(file);
        probed.facts["missing"] = std::move(missing);
        return std::move(probed.facts);
    }
}
