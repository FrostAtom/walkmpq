#include "Headers.h"

#include "Encode.h"

#include <iterator>

#include <boost/beast/core/detail/base64.hpp>

namespace enc
{
    std::string Base64(const void* data, size_t size)
    {
        namespace base64 = boost::beast::detail::base64;
        std::string out(base64::encoded_size(size), '\0');
        out.resize(base64::encode(out.data(), data, size));
        return out;
    }

    std::string HexDump(const uint8_t* data, size_t size, size_t base)
    {
        constexpr size_t width = 16;
        std::string out;
        auto sink = std::back_inserter(out);
        for (size_t off = 0; off < size; off += width)
        {
            fmt::format_to(sink, "{:08X}  ", base + off);
            const size_t n = std::min(width, size - off);
            for (size_t i = 0; i < width; ++i)
            {
                if (i < n)
                    fmt::format_to(sink, "{:02X} ", data[off + i]);
                else
                    out += "   ";
                if (i == 7)
                    out += ' ';
            }
            out += " |";
            for (size_t i = 0; i < n; ++i)
            {
                const uint8_t c = data[off + i];
                out += c >= 0x20 && c < 0x7F ? (char)c : '.';
            }
            out += "|\n";
        }
        return out;
    }

    bool LooksLikeText(const uint8_t* data, size_t size)
    {
        if (size == 0)
            return true;
        size_t printable = 0;
        for (size_t i = 0; i < size; ++i)
        {
            const uint8_t c = data[i];
            if (c == 0)
                return false;
            if (c >= 0x20 || c == '\n' || c == '\r' || c == '\t')
                ++printable;
        }
        return printable * 100 >= size * 95;
    }
}
