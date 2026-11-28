#include "MpqCore/Image.h"
#include "MpqCore/Blp.h"
#include "MpqCore/Strings.h"

#define STBI_ONLY_TGA
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>
#include <spng.h>

namespace mpq
{
    namespace
    {
        constexpr int kRgbaChannels = 4;
        constexpr int kGreyAlphaChannels = 2;

        bool Fail(std::string* error, const char* msg)
        {
            if (error)
                *error = msg;
            return false;
        }

        bool LoadWithStb(const std::vector<uint8_t>& bytes, Image& out, int& channels, std::string* error)
        {
            int width = 0, height = 0;
            stbi_uc* pixels = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &width, &height, &channels, kRgbaChannels);
            if (!pixels)
                return Fail(error, stbi_failure_reason());
            out = Image();
            out.width = (uint32_t)width;
            out.height = (uint32_t)height;
            out.rgba.assign(pixels, pixels + (size_t)width * height * kRgbaChannels);
            stbi_image_free(pixels);
            return true;
        }
    }

    static bool DecodeTga(const std::vector<uint8_t>& bytes, Image& out, std::string* error)
    {
        constexpr size_t kImageTypeOffset = 2, kBitsPerPixelOffset = 16, kHeaderSize = 18;
        if (bytes.size() < kHeaderSize)
            return Fail(error, "file too small");
        int channels = 0;
        if (!LoadWithStb(bytes, out, channels, error))
            return false;

        const int type = bytes[kImageTypeOffset];
        const int kind = type >= 9 ? type - 8 : type;
        const int bits = bytes[kBitsPerPixelOffset];
        out.hasAlpha = channels == kRgbaChannels;
        out.format = fmt::format("TGA {} {}-bit{}", kind == 1 ? "palette" : kind == 3 ? "grayscale" : "truecolor", bits, type >= 9 ? " RLE" : "");
        return true;
    }

    static bool DecodePng(const std::vector<uint8_t>& bytes, Image& out, std::string* error)
    {
        int channels = 0;
        if (!LoadWithStb(bytes, out, channels, error))
            return false;
        out.hasAlpha = channels == kRgbaChannels || channels == kGreyAlphaChannels;
        out.format = fmt::format("PNG {} channel(s)", channels);
        return true;
    }

    bool DecodeImage(std::string_view extension, const std::vector<uint8_t>& bytes, Image& out, std::string* error)
    {
        if (EqualsI(extension, "blp"))
            return DecodeBlp(bytes, out, error);
        if (EqualsI(extension, "tga"))
            return DecodeTga(bytes, out, error);
        if (EqualsI(extension, "png"))
            return DecodePng(bytes, out, error);
        return Fail(error, "not an image extension");
    }

    namespace
    {
        constexpr uint8_t kRgbaBits = 8;
        constexpr uint8_t kGreyBits = 16;

        void AppendBytes(void* output, void* data, int size)
        {
            auto* bytes = (std::vector<uint8_t>*)output;
            bytes->insert(bytes->end(), (const uint8_t*)data, (const uint8_t*)data + size);
        }

        void RequirePngEncoded(int error)
        {
            if (error)
                throw std::runtime_error(fmt::format("cannot encode a PNG: {}", spng_strerror(error)));
        }

        std::vector<uint8_t> EncodeWithSpng(uint32_t width, uint32_t height, uint8_t bitDepth, uint8_t colorType, std::span<const uint8_t> pixels)
        {
            const std::unique_ptr<spng_ctx, decltype(&spng_ctx_free)> context(spng_ctx_new(SPNG_CTX_ENCODER), spng_ctx_free);
            if (!context)
                RequirePngEncoded(SPNG_EMEM);
            spng_ihdr header{ width, height, bitDepth, colorType };
            RequirePngEncoded(spng_set_option(context.get(), SPNG_ENCODE_TO_BUFFER, 1));
            RequirePngEncoded(spng_set_ihdr(context.get(), &header));
            RequirePngEncoded(spng_encode_image(context.get(), pixels.data(), pixels.size(), SPNG_FMT_PNG, SPNG_ENCODE_FINALIZE));
            size_t size = 0;
            int error = 0;
            const std::unique_ptr<void, decltype(&std::free)> png(spng_get_png_buffer(context.get(), &size, &error), std::free);
            RequirePngEncoded(error);
            const uint8_t* bytes = (const uint8_t*)png.get();
            return { bytes, bytes + size };
        }
    }

    std::vector<uint8_t> EncodeTga(const Image& image)
    {
        std::vector<uint8_t> out;
        if (image.Valid())
            stbi_write_tga_to_func(AppendBytes, &out, (int)image.width, (int)image.height, kRgbaChannels, image.rgba.data());
        return out;
    }

    std::vector<uint8_t> EncodePng(const Image& image)
    {
        if (!image.Valid())
            return {};
        return EncodeWithSpng(image.width, image.height, kRgbaBits, SPNG_COLOR_TYPE_TRUECOLOR_ALPHA, image.rgba);
    }

    std::vector<uint8_t> EncodeGreyPng16(uint32_t width, uint32_t height, std::span<const uint16_t> samples)
    {
        return EncodeWithSpng(width, height, kGreyBits, SPNG_COLOR_TYPE_GRAYSCALE, std::span((const uint8_t*)samples.data(), samples.size_bytes()));
    }

    Image Resized(const Image& image, uint32_t width, uint32_t height)
    {
        Image out;
        out.width = width;
        out.height = height;
        out.format = image.format;
        out.hasAlpha = image.hasAlpha;
        out.rgba.resize((size_t)width * height * kRgbaChannels);
        stbir_resize_uint8_srgb(image.rgba.data(), (int)image.width, (int)image.height, 0, out.rgba.data(), (int)width, (int)height, 0, STBIR_RGBA);
        return out;
    }

    Image Shrunk(const Image& image, uint32_t maxSide)
    {
        const uint32_t longest = std::max(image.width, image.height);
        if (longest <= maxSide)
            return image;
        return Resized(image, std::max<uint32_t>(1, image.width * maxSide / longest), std::max<uint32_t>(1, image.height * maxSide / longest));
    }
}
