#pragma once

#include "MpqCore/ArchiveRead.h"
#include "MpqCore/CommandLine.h"
#include "MpqCore/Json.h"
#include "MpqCore/LoadOrder.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    class GameFileSystem;

    struct OptionSyntax
    {
        std::string_view name;
        std::string_view value;
        bool required;
    };

    using FileBytes = std::optional<std::vector<uint8_t>>;

    class ConvertInput
    {
    public:
        virtual ~ConvertInput() = default;
        virtual const std::string& Name() const = 0;
        virtual std::vector<uint8_t> Bytes() const = 0;
        virtual FileBytes Beside(const std::string& name) const = 0;
        virtual FileBytes InClient(const std::string& name) const = 0;
        virtual const std::filesystem::path& Path() const = 0;
        virtual ClientRelease Release() const = 0;
    };

    using ConvertRun = json (*)(const ConvertInput& input, const std::filesystem::path& output, OptionReader& options, const ReportProgress& progress);

    struct Conversion
    {
        std::string_view from;
        std::string_view to;
        std::span<const OptionSyntax> options;
        std::string_view help;
        ConvertRun run;
    };

    std::span<const Conversion> Conversions();
    json ConvertFile(const std::filesystem::path& input, const std::filesystem::path& output, OptionReader& options, const ReportProgress& progress);
    json ConvertClientFile(const GameFileSystem& gfs, const std::string& name, const std::filesystem::path& output, OptionReader& options, const ReportProgress& progress);

    std::vector<uint8_t> ReadInputFile(const std::filesystem::path& file);
    std::string ProbedExtensions();
    json ProbeFile(std::string_view name, const std::vector<uint8_t>& bytes);
    json ProbeClientFile(const GameFileSystem& gfs, std::string_view name, const std::vector<uint8_t>& bytes);

    struct ProbedFile
    {
        json facts;
        std::vector<std::string> loads;
    };

    ProbedFile ProbeModel(std::string_view name, const std::vector<uint8_t>& bytes);
    ProbedFile ProbeSkin(std::string_view name, const std::vector<uint8_t>& bytes);
    ProbedFile ProbeWmo(std::string_view name, const std::vector<uint8_t>& bytes);
    ProbedFile ProbeAdt(std::string_view name, const std::vector<uint8_t>& bytes);
    ProbedFile ProbeWdt(std::string_view name, const std::vector<uint8_t>& bytes);
    ProbedFile ProbeWdl(std::string_view name, const std::vector<uint8_t>& bytes);

    std::string ClientModelName(std::string_view name);

    struct MapTile
    {
        uint32_t x;
        uint32_t y;
    };

    constexpr uint32_t kTileHeightSide = 257;

    std::vector<MapTile> ReadTerrainTiles(std::span<const uint8_t> wdt);
    std::vector<float> ReadTileHeights(std::span<const uint8_t> adt);

    constexpr uint32_t kM2DataInModel = 0x20;
    constexpr uint32_t kM2Alias = 0x40;

    struct ModelSequence
    {
        uint16_t id;
        uint16_t variation;
        uint32_t flags;
        uint16_t aliasNext;

        bool InAnimFile() const { return !(flags & (kM2DataInModel | kM2Alias)); }
    };

    struct AnimFile
    {
        uint32_t sequence;
        std::vector<uint8_t> bytes;
    };

    struct ModelFiles
    {
        std::vector<uint8_t> model;
        std::vector<AnimFile> anims;
    };

    std::vector<ModelSequence> ReadModelSequences(std::span<const uint8_t> model);
    std::string AnimFileName(std::string_view modelPath, const ModelSequence& sequence);
    std::string SkinFileName(std::string_view modelPath, uint32_t profile);
    ModelFiles MoveAnimations(const ModelFiles& files, std::span<const uint32_t> toAnim, std::span<const uint32_t> fromAnim);

    struct Sound
    {
        uint16_t channels = 0;
        uint32_t rate = 0;
        std::vector<int16_t> samples;
        std::vector<uint8_t> otherChunks;
    };

    struct WavFormat
    {
        std::string codec;
        uint16_t channels;
        uint32_t rate;
        uint32_t frames;
        uint32_t samplesPerBlock;
    };

    struct Mp3
    {
        Sound sound;
        uint32_t bitrate;
    };

    WavFormat ReadWavFormat(std::span<const uint8_t> wav);
    Sound DecodeWav(std::span<const uint8_t> wav);
    Mp3 DecodeMp3(std::span<const uint8_t> mp3);
    std::vector<uint8_t> EncodePcmWav(const Sound& sound);
    std::vector<uint8_t> EncodeImaAdpcmWav(const Sound& sound, uint32_t samplesPerBlock);
}
