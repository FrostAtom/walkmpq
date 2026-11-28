#pragma once

#include "MpqCore/Image.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    enum class DxtFormat : uint8_t
    {
        Dxt1,
        Dxt1Alpha,
        Dxt3,
        Dxt5,
    };

    struct Texture
    {
        std::vector<Image> levels;
        uint8_t flags = 0;
    };

    DxtFormat ParseDxtFormat(std::string_view token);
    bool DecodeBlp(std::span<const uint8_t> bytes, Image& out, std::string* error);
    std::vector<Image> DecodeBlpLevels(std::span<const uint8_t> bytes);
    Texture DecodeTexture(std::string_view extension, const std::vector<uint8_t>& bytes, uint32_t firstLevel);
    std::vector<uint8_t> EncodeBlpDxt(const Texture& texture, DxtFormat format);
    std::vector<uint8_t> DropTopMips(std::span<const uint8_t> bytes, uint32_t count);
}
