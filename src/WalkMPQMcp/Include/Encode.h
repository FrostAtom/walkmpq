#pragma once

#include <cstdint>
#include <string>

namespace enc
{
    std::string Base64(const void* data, size_t size);

    std::string HexDump(const uint8_t* data, size_t size, size_t base);

    bool LooksLikeText(const uint8_t* data, size_t size);
}
