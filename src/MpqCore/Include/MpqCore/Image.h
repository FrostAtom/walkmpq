#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    // RGBA8, top-left origin
    struct Image
    {
        uint32_t width = 0;
        uint32_t height = 0;
        std::vector<uint8_t> rgba;
        std::string format;
        uint32_t mipLevels = 1;
        bool hasAlpha = false;

        bool Valid() const { return width && height && rgba.size() == (size_t)width * height * 4; }
    };

    bool DecodeImage(std::string_view extension, const std::vector<uint8_t>& bytes, Image& out, std::string* error = nullptr);
    std::vector<uint8_t> EncodeTga(const Image& image);
    std::vector<uint8_t> EncodePng(const Image& image);
    std::vector<uint8_t> EncodeGreyPng16(uint32_t width, uint32_t height, std::span<const uint16_t> samples);
    Image Resized(const Image& image, uint32_t width, uint32_t height);
    Image Shrunk(const Image& image, uint32_t maxSide);
}
