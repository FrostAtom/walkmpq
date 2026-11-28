#include "ArchiveFixture.h"
#include "TestClient.h"

#include <MpqCore/Dbc.h>
#include <MpqCore/DbcSchema.h>
#include <MpqCore/Image.h>
#include <MpqCore/WdbCache.h>
#include <MpqCore/Strings.h>

#include <boost/test/unit_test.hpp>

#include <random>

namespace fs = std::filesystem;
using namespace test;

namespace
{
    constexpr uint32_t kBlpHeaderSize = 148 + 1024;

    std::vector<uint8_t> Blp(uint8_t compression, uint8_t alphaDepth, uint8_t alphaType, uint32_t side, const std::vector<uint32_t>& palette, const std::vector<uint8_t>& pixels)
    {
        std::vector<uint8_t> out(kBlpHeaderSize, 0);
        std::memcpy(out.data(), "BLP2", 4);
        const uint32_t type = 1;
        std::memcpy(&out[4], &type, 4);
        out[8] = compression;
        out[9] = alphaDepth;
        out[10] = alphaType;
        std::memcpy(&out[12], &side, 4);
        std::memcpy(&out[16], &side, 4);
        const uint32_t size = (uint32_t)pixels.size();
        std::memcpy(&out[20], &kBlpHeaderSize, 4);
        std::memcpy(&out[84], &size, 4);
        if (!palette.empty())
            std::memcpy(&out[148], palette.data(), palette.size() * 4);
        out.insert(out.end(), pixels.begin(), pixels.end());
        return out;
    }

    mpq::Image Decoded(const std::vector<uint8_t>& bytes)
    {
        mpq::Image image;
        std::string error;
        const bool ok = mpq::DecodeImage("blp", bytes, image, &error);
        BOOST_REQUIRE_MESSAGE(ok, error);
        BOOST_TEST(image.Valid());
        return image;
    }

    void ExerciseDbc(std::vector<uint8_t> bytes, const mpq::DbcSchema* schema)
    {
        mpq::DbcFile file;
        if (!file.Load(std::move(bytes)))
            return;
        const mpq::DbcLayout layout = mpq::ResolveLayout(file, schema);
        const auto columns = mpq::FlattenLayout(file, layout);
        for (uint32_t r = 0; r < std::min<uint32_t>(file.RecordCount(), 64); ++r)
        {
            for (const auto& c : columns)
                mpq::FormatFlatCell(file, c, r);
            for (size_t c = 0; c < layout.columns.size(); ++c)
                mpq::FormatLayoutCell(file, layout, r, c);
        }
        file.ColumnTypes();
    }

    template <class Exercise>
    void Corrupted(const std::vector<uint8_t>& original, Exercise exercise)
    {
        std::mt19937 random(12345);
        for (size_t size = 0; size < original.size(); size += 1 + original.size() / 64)
            exercise(std::vector<uint8_t>(original.begin(), original.begin() + size));
        for (int round = 0; round < 300; ++round)
        {
            std::vector<uint8_t> bytes = original;
            for (int flip = 0; flip < 1 + round % 8; ++flip)
                bytes[random() % bytes.size()] = (uint8_t)random();
            exercise(std::move(bytes));
        }
    }
}

BOOST_AUTO_TEST_SUITE(blp_formats)

BOOST_AUTO_TEST_CASE(palette_with_each_alpha_depth)
{
    const std::vector<uint32_t> palette{ 0x00112233, 0x00445566 };
    mpq::Image image = Decoded(Blp(1, 8, 0, 2, palette, { 1, 0, 0, 1, 200, 100, 50, 25 }));
    BOOST_TEST((int)image.rgba[0] == 0x44);
    BOOST_TEST((int)image.rgba[2] == 0x66);
    BOOST_TEST((int)image.rgba[3] == 200);
    BOOST_TEST((int)image.rgba[7] == 100);
    BOOST_TEST(image.format == "BLP2 palette, 8-bit alpha");

    image = Decoded(Blp(1, 1, 0, 2, palette, { 0, 0, 0, 0, 0b0101 }));
    BOOST_TEST((int)image.rgba[3] == 255);
    BOOST_TEST((int)image.rgba[7] == 0);

    image = Decoded(Blp(1, 4, 0, 2, palette, { 0, 0, 0, 0, 0x2F, 0x00 }));
    BOOST_TEST((int)image.rgba[3] == 255);
    BOOST_TEST((int)image.rgba[7] == 34);

    image = Decoded(Blp(1, 0, 0, 2, palette, { 0, 0, 0, 0 }));
    BOOST_TEST((int)image.rgba[3] == 255);
    BOOST_TEST(!image.hasAlpha);
}

BOOST_AUTO_TEST_CASE(dxt_blocks)
{
    const std::vector<uint8_t> redBlock{ 0x00, 0xF8, 0x1F, 0x00, 0, 0, 0, 0 };

    mpq::Image image = Decoded(Blp(2, 0, 0, 4, {}, redBlock));
    BOOST_TEST(image.format == "BLP2 DXT1");
    BOOST_TEST((int)image.rgba[0] == 255);
    BOOST_TEST((int)image.rgba[2] == 0);
    BOOST_TEST((int)image.rgba[3] == 255);

    std::vector<uint8_t> dxt3(8, 0xFF);
    dxt3.insert(dxt3.end(), redBlock.begin(), redBlock.end());
    image = Decoded(Blp(2, 8, 1, 4, {}, dxt3));
    BOOST_TEST(image.format == "BLP2 DXT3");
    BOOST_TEST((int)image.rgba[3] == 255);

    std::vector<uint8_t> dxt5{ 200, 100, 0, 0, 0, 0, 0, 0 };
    dxt5.insert(dxt5.end(), redBlock.begin(), redBlock.end());
    image = Decoded(Blp(2, 8, 7, 4, {}, dxt5));
    BOOST_TEST(image.format == "BLP2 DXT5");
    BOOST_TEST((int)image.rgba[3] == 200);
    BOOST_TEST((int)image.rgba[0] == 255);
}

BOOST_AUTO_TEST_CASE(rejects_blp1_and_absurd_sizes)
{
    std::string error;
    mpq::Image image;
    std::vector<uint8_t> blp1 = Blp(3, 8, 0, 2, {}, std::vector<uint8_t>(16));
    std::memcpy(blp1.data(), "BLP1", 4);
    BOOST_TEST(!mpq::DecodeImage("blp", blp1, image, &error));
    BOOST_TEST(error.find("BLP1") == 0u);
    BOOST_TEST(!mpq::DecodeImage("blp", Blp(3, 8, 0, 100000, {}, std::vector<uint8_t>(16)), image, &error));
    BOOST_TEST(error == "bad dimensions");
    BOOST_TEST(!mpq::DecodeImage("blp", Blp(3, 8, 0, 8, {}, std::vector<uint8_t>(16)), image, &error));
    BOOST_TEST(error == "BGRA data truncated");
    BOOST_TEST(!mpq::DecodeImage("blp", Blp(9, 8, 0, 2, {}, std::vector<uint8_t>(16)), image, &error));
    BOOST_TEST(error == "unknown compression");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(corrupted_input)

BOOST_AUTO_TEST_CASE(images_never_crash_the_decoder)
{
    const auto decode = [](const char* extension) {
        return [extension](std::vector<uint8_t> bytes) {
            mpq::Image image;
            if (mpq::DecodeImage(extension, bytes, image))
                BOOST_TEST(image.Valid());
        };
    };
    Corrupted(Blp(3, 8, 0, 2, {}, std::vector<uint8_t>(16, 7)), decode("blp"));
    Corrupted(Blp(1, 8, 0, 2, { 1, 2, 3 }, std::vector<uint8_t>(8, 1)), decode("blp"));
    Corrupted(Blp(2, 8, 7, 4, {}, std::vector<uint8_t>(16, 3)), decode("blp"));

    mpq::Image small;
    small.width = small.height = 4;
    small.rgba.assign(64, 90);
    Corrupted(mpq::EncodeTga(small), decode("tga"));
}

BOOST_AUTO_TEST_CASE(dbc_files_never_crash_the_reader)
{
    const auto exercise = [](const char* table) {
        return [schema = mpq::FindSchema(mpq::ClientRelease::Wotlk, table)](std::vector<uint8_t> bytes) { ExerciseDbc(std::move(bytes), schema); };
    };
    Corrupted(DbcBuilder("TalentTab").Row().Set("id", 1).SetText("name", "Fire").SetText("backgroundFile", "x").Row().Set("id", 2).Bytes(), exercise("TalentTab"));
    Corrupted(DbcBuilder("SpellItemEnchantmentCondition").Row().Set("id", 9).Set("ltOperand_0", 5).Bytes(), exercise("SpellItemEnchantmentCondition"));
    Corrupted(DbcBuilder("CharBaseInfo").Row().Set("raceId", 1).Bytes(), exercise("CharBaseInfo"));
    ExerciseDbc(DbcBuilder("TalentTab").Row().Set("id", 1).Bytes(), nullptr);
}

BOOST_AUTO_TEST_CASE(item_caches_never_crash_the_reader)
{
    const mpq::WdbCache& cache = *mpq::FindWdbCache(mpq::ClientRelease::Wotlk, "ItemCache");
    Corrupted(mpq::ReadDiskFile(TestClient::Get().Root() / "Cache" / "WDB" / "enUS" / "itemcache.wdb").value(), [&](std::vector<uint8_t> bytes) {
        try
        {
            for (const mpq::CacheRow& row : mpq::ReadWdbCache(cache, bytes).tables.front())
                BOOST_TEST(row.size() == mpq::CacheTables(cache).front().columns.size());
        }
        catch (const mpq::ArchiveError&)
        {
        }
    });
}

BOOST_AUTO_TEST_CASE(quest_caches_of_548_never_crash_the_reader)
{
    const mpq::WdbCache& cache = *mpq::FindWdbCache(mpq::ClientRelease::Mop, "QuestCache");
    // One quest of zeros with an objective of one visual effect and a description, and a logTitle of two bytes.
    std::vector<uint8_t> body(91 * 4, 0);
    for (const uint32_t value : { 1u, 7u })
        PutLe(body, value, 4);
    body.insert(body.end(), { 0, 1 });
    for (const uint32_t value : { 9u, 2u, 0u, 1u, 3045u })
        PutLe(body, value, 4);
    body.push_back(2);
    PutText(body, "okab");
    body.insert(body.end() - 2, { 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
    std::vector<uint8_t> file = Words({ cache.magic, mpq::kMopBuild, 0x656E5553u, cache.recordSize, cache.version, 5u, 27670u, (uint32_t)body.size() });
    file.insert(file.end(), body.begin(), body.end());
    PutLe(file, 0, 8);
    BOOST_REQUIRE(mpq::ReadWdbCache(cache, file).tables[1].size() == 1u);
    Corrupted(file, [&](std::vector<uint8_t> bytes) {
        try
        {
            const mpq::CacheRows read = mpq::ReadWdbCache(cache, bytes);
            const std::vector<mpq::CacheTable> tables = mpq::CacheTables(cache);
            for (size_t t = 0; t < tables.size(); ++t)
                for (const mpq::CacheRow& row : read.tables[t])
                    BOOST_TEST(row.size() == tables[t].columns.size());
        }
        catch (const mpq::ArchiveError&)
        {
        }
    });
}

BOOST_AUTO_TEST_SUITE_END()
