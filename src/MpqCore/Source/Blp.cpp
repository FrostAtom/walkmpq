#include "MpqCore/Blp.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Strings.h"

#include <bit>

#include <squish.h>
#include <stb_image_resize2.h>

namespace mpq
{
    namespace
    {
        enum class BlpEncoding : uint8_t
        {
            Palette = 1,
            Dxt = 2,
            Bgra = 3,
        };

        constexpr char kMagic[4] = { 'B', 'L', 'P', '2' };
        constexpr uint32_t kDirectType = 1;
        constexpr uint32_t kMaxLevels = 16;
        constexpr uint32_t kMaxSide = 8192;
        constexpr uint32_t kDxtBlockSide = 4;
        constexpr uint8_t kHasMips = 1;
        constexpr uint8_t kMipLevelsMask = 0x0F;
        constexpr uint8_t kOpaque = 255;

#pragma pack(push, 1)
        struct BlpHeader
        {
            char magic[4];
            uint32_t type;
            BlpEncoding encoding;
            uint8_t alphaDepth;
            uint8_t alphaType;
            uint8_t hasMips;
            uint32_t width;
            uint32_t height;
            uint32_t mipOffsets[kMaxLevels];
            uint32_t mipSizes[kMaxLevels];
            uint32_t palette[256];
        };
#pragma pack(pop)

        struct DxtLayout
        {
            std::string_view token;
            DxtFormat format;
            int squishFlags;
            uint8_t alphaDepth;
            uint8_t alphaType;
        };

        constexpr DxtLayout kDxtLayouts[] = {
            { "dxt1", DxtFormat::Dxt1, squish::kDxt1, 0, 0 },
            { "dxt1a", DxtFormat::Dxt1Alpha, squish::kDxt1, 1, 0 },
            { "dxt3", DxtFormat::Dxt3, squish::kDxt3, 8, 1 },
            { "dxt5", DxtFormat::Dxt5, squish::kDxt5, 8, 7 },
        };

        BlpHeader ReadHeader(std::span<const uint8_t> bytes)
        {
            if (bytes.size() < sizeof(BlpHeader))
                RejectDecode("file too small");
            BlpHeader h;
            std::memcpy(&h, bytes.data(), sizeof(h));
            if (std::memcmp(h.magic, kMagic, sizeof(kMagic)) != 0)
                RejectDecode(std::memcmp(h.magic, "BLP1", 4) == 0 ? "BLP1 (JPEG) textures are not supported" : "not a BLP2 file");
            if (h.width == 0 || h.height == 0 || h.width > kMaxSide || h.height > kMaxSide)
                RejectDecode("bad dimensions");
            return h;
        }

        uint32_t ChainLength(uint32_t width, uint32_t height)
        {
            return (uint32_t)std::bit_width(std::max(width, height));
        }

        uint32_t LevelSide(uint32_t side, uint32_t level)
        {
            return std::max<uint32_t>(1, side >> level);
        }

        uint32_t CountLevels(const BlpHeader& h)
        {
            const uint32_t listed = h.hasMips & kMipLevelsMask ? std::min(kMaxLevels, ChainLength(h.width, h.height)) : 1;
            uint32_t levels = 0;
            while (levels < listed && h.mipOffsets[levels] != 0 && h.mipSizes[levels] != 0)
                ++levels;
            return levels;
        }

        int DxtFlags(const BlpHeader& h)
        {
            const auto layout = std::find_if(std::begin(kDxtLayouts), std::end(kDxtLayouts), [&](const DxtLayout& row) { return row.alphaType == h.alphaType; });
            if (layout == std::end(kDxtLayouts))
                RejectDecode(fmt::format("DXT with alpha type {} does not load in the client", h.alphaType));
            return layout->squishFlags;
        }

        int DxtNumber(int flags)
        {
            return flags == squish::kDxt1 ? 1 : flags == squish::kDxt3 ? 3 : 5;
        }

        uint8_t PaletteAlpha(const uint8_t* alpha, size_t alphaBytes, size_t i, uint8_t depth)
        {
            switch (depth)
            {
            case 1: return i / 8 < alphaBytes ? ((alpha[i / 8] >> (i % 8)) & 1 ? kOpaque : 0) : kOpaque;
            case 4: return i / 2 < alphaBytes ? (uint8_t)(((alpha[i / 2] >> ((i & 1) * 4)) & 0xF) * 17) : kOpaque;
            case 8: return i < alphaBytes ? alpha[i] : kOpaque;
            default: return kOpaque;
            }
        }

        Image DecodeLevel(const BlpHeader& h, std::span<const uint8_t> bytes, uint32_t level)
        {
            const uint32_t offset = h.mipOffsets[level], size = h.mipSizes[level];
            if (offset == 0 || size == 0 || (uint64_t)offset + size > bytes.size())
                RejectDecode(fmt::format("mip {} out of range", level));
            const uint8_t* src = bytes.data() + offset;

            Image out;
            out.width = LevelSide(h.width, level);
            out.height = LevelSide(h.height, level);
            out.hasAlpha = h.alphaDepth > 0;
            const size_t n = (size_t)out.width * out.height;
            switch (h.encoding)
            {
            case BlpEncoding::Palette:
                if (size < n)
                    RejectDecode("palette data truncated");
                out.rgba.resize(n * 4);
                for (size_t i = 0; i < n; ++i)
                {
                    const uint32_t c = h.palette[src[i]];
                    uint8_t* d = &out.rgba[i * 4];
                    d[0] = (c >> 16) & 0xFF;
                    d[1] = (c >> 8) & 0xFF;
                    d[2] = c & 0xFF;
                    d[3] = PaletteAlpha(src + n, size - n, i, h.alphaDepth);
                }
                out.format = fmt::format("BLP2 palette, {}-bit alpha", h.alphaDepth);
                break;
            case BlpEncoding::Dxt:
            {
                const int flags = DxtFlags(h);
                if (size < (size_t)squish::GetStorageRequirements((int)out.width, (int)out.height, flags))
                    RejectDecode("DXT data truncated");
                out.rgba.resize(n * 4);
                squish::DecompressImage(out.rgba.data(), (int)out.width, (int)out.height, src, flags);
                out.format = fmt::format("BLP2 DXT{}", DxtNumber(flags));
                break;
            }
            case BlpEncoding::Bgra:
                if (size < n * 4)
                    RejectDecode("BGRA data truncated");
                out.rgba.resize(n * 4);
                for (size_t i = 0; i < n; ++i)
                {
                    const uint8_t* s = src + i * 4;
                    uint8_t* d = &out.rgba[i * 4];
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                    d[3] = h.alphaDepth != 0 ? s[3] : kOpaque;
                }
                out.format = "BLP2 uncompressed BGRA";
                break;
            default:
                RejectDecode("unknown compression");
            }
            return out;
        }

        std::vector<Image> MipChain(Image top)
        {
            const uint32_t levels = ChainLength(top.width, top.height);
            std::vector<Image> chain;
            chain.reserve(levels);
            chain.push_back(std::move(top));
            const Image& source = chain.front();
            for (uint32_t level = 1; level < levels; ++level)
            {
                Image next;
                next.width = LevelSide(source.width, level);
                next.height = LevelSide(source.height, level);
                next.hasAlpha = source.hasAlpha;
                next.rgba.resize((size_t)next.width * next.height * 4);
                stbir_resize_uint8_srgb(source.rgba.data(), (int)source.width, (int)source.height, 0, next.rgba.data(), (int)next.width, (int)next.height, 0, STBIR_RGBA);
                chain.push_back(std::move(next));
            }
            return chain;
        }

        Image DecodedOrThrow(std::string_view extension, const std::vector<uint8_t>& bytes)
        {
            Image image;
            std::string error;
            if (!DecodeImage(extension, bytes, image, &error))
                RejectDecode(error);
            return image;
        }

        void MakeOpaque(Image& image)
        {
            for (size_t i = 3; i < image.rgba.size(); i += 4)
                image.rgba[i] = kOpaque;
        }

        void RequireLevelsLeft(uint32_t dropped, size_t levels)
        {
            if (dropped >= levels)
                RejectDecode(fmt::format("cannot drop {} of {} mip levels", dropped, levels));
        }
    }

    DxtFormat ParseDxtFormat(std::string_view token)
    {
        const auto layout = std::find_if(std::begin(kDxtLayouts), std::end(kDxtLayouts), [&](const DxtLayout& row) { return row.token == token; });
        if (layout != std::end(kDxtLayouts))
            return layout->format;
        std::string tokens;
        for (const DxtLayout& row : kDxtLayouts)
            tokens += (tokens.empty() ? "" : " ") + std::string(row.token);
        throw std::invalid_argument(fmt::format("unknown DXT format {}, one of: {}", token, tokens));
    }

    bool DecodeBlp(std::span<const uint8_t> bytes, Image& out, std::string* error)
    {
        try
        {
            const BlpHeader h = ReadHeader(bytes);
            out = DecodeLevel(h, bytes, 0);
            out.mipLevels = std::max<uint32_t>(1, CountLevels(h));
            return out.Valid();
        }
        catch (const ArchiveError& e)
        {
            if (error)
                *error = e.what();
            return false;
        }
    }

    std::vector<Image> DecodeBlpLevels(std::span<const uint8_t> bytes)
    {
        const BlpHeader h = ReadHeader(bytes);
        const uint32_t levels = CountLevels(h);
        if (levels == 0)
            RejectDecode("mip 0 out of range");
        std::vector<Image> out;
        out.reserve(levels);
        for (uint32_t level = 0; level < levels; ++level)
            out.push_back(DecodeLevel(h, bytes, level));
        return out;
    }

    Texture DecodeTexture(std::string_view extension, const std::vector<uint8_t>& bytes, uint32_t firstLevel)
    {
        Texture texture;
        if (EqualsI(extension, "blp"))
        {
            texture.levels = DecodeBlpLevels(bytes);
            texture.flags = ReadHeader(bytes).hasMips & (uint8_t)~kMipLevelsMask;
        }
        else
            texture.levels = MipChain(DecodedOrThrow(extension, bytes));
        RequireLevelsLeft(firstLevel, texture.levels.size());
        texture.levels.erase(texture.levels.begin(), texture.levels.begin() + firstLevel);
        return texture;
    }

    std::vector<uint8_t> EncodeBlpDxt(const Texture& texture, DxtFormat format)
    {
        const DxtLayout& layout = *std::find_if(std::begin(kDxtLayouts), std::end(kDxtLayouts), [&](const DxtLayout& row) { return row.format == format; });
        const uint32_t width = texture.levels.front().width, height = texture.levels.front().height;
        if (width % kDxtBlockSide != 0 || height % kDxtBlockSide != 0)
            RejectDecode(fmt::format("DXT needs sides that are multiples of {}, not {}x{}", kDxtBlockSide, width, height));
        if (texture.levels.size() > kMaxLevels)
            RejectDecode(fmt::format("a BLP holds up to {} mip levels, not {}", kMaxLevels, texture.levels.size()));
        BlpHeader h{};
        std::memcpy(h.magic, kMagic, sizeof(kMagic));
        h.type = kDirectType;
        h.encoding = BlpEncoding::Dxt;
        h.alphaDepth = layout.alphaDepth;
        h.alphaType = layout.alphaType;
        h.hasMips = (uint8_t)(texture.flags | (texture.levels.size() > 1 ? kHasMips : 0));
        h.width = width;
        h.height = height;

        std::vector<uint8_t> out(sizeof(BlpHeader));
        for (uint32_t i = 0; i < texture.levels.size(); ++i)
        {
            Image level = texture.levels[i];
            if (layout.alphaDepth == 0)
                MakeOpaque(level);
            const size_t size = (size_t)squish::GetStorageRequirements((int)level.width, (int)level.height, layout.squishFlags);
            h.mipOffsets[i] = (uint32_t)out.size();
            h.mipSizes[i] = (uint32_t)size;
            out.resize(out.size() + size);
            squish::CompressImage(level.rgba.data(), (int)level.width, (int)level.height, out.data() + h.mipOffsets[i], layout.squishFlags);
        }
        std::memcpy(out.data(), &h, sizeof(h));
        return out;
    }

    std::vector<uint8_t> DropTopMips(std::span<const uint8_t> bytes, uint32_t count)
    {
        const BlpHeader source = ReadHeader(bytes);
        const uint32_t levels = CountLevels(source);
        RequireLevelsLeft(count, levels);

        BlpHeader h = source;
        std::fill(std::begin(h.mipOffsets), std::end(h.mipOffsets), 0u);
        std::fill(std::begin(h.mipSizes), std::end(h.mipSizes), 0u);
        h.width = LevelSide(source.width, count);
        h.height = LevelSide(source.height, count);
        if (levels - count == 1)
            h.hasMips &= (uint8_t)~kMipLevelsMask;

        std::vector<uint8_t> out(sizeof(BlpHeader));
        for (uint32_t level = count; level < levels; ++level)
        {
            const uint32_t offset = source.mipOffsets[level], size = source.mipSizes[level];
            if ((uint64_t)offset + size > bytes.size())
                RejectDecode(fmt::format("mip {} out of range", level));
            h.mipOffsets[level - count] = (uint32_t)out.size();
            h.mipSizes[level - count] = size;
            out.insert(out.end(), bytes.begin() + offset, bytes.begin() + offset + size);
        }
        std::memcpy(out.data(), &h, sizeof(h));
        return out;
    }
}
