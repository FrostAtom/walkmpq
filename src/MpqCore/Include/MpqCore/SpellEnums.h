#pragma once

#include "MpqCore/LoadOrder.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace mpq
{
    struct EnumEntry
    {
        int32_t value;      // enum value, or bit index for flag sets
        const char* name;
    };

    struct EnumSet
    {
        const char* name;
        bool flags;
        std::span<const EnumEntry> entries;
    };

    // Client-side constants (effects, aura types, targets, attribute bits, ...) of 3.3.5a and 5.4.8; a set keeps its name where
    // both releases have the concept.
    std::span<const EnumSet> AllEnumSets(ClientRelease release);
    const EnumSet* FindEnumSet(ClientRelease release, std::string_view name);

    std::string EnumNameOr(const EnumSet& set, int32_t value);             // falls back to the number
    std::string FlagNames(const EnumSet& set, uint32_t value);             // "A|B|0x40000000"
}
