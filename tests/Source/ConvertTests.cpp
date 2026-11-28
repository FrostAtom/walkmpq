#include "ArchiveFixture.h"

#include <MpqCore/ArchiveFormat.h>
#include <MpqCore/Blp.h>
#include <MpqCore/Convert.h>
#include <MpqCore/DbcSchema.h>
#include <MpqCore/Image.h>

#include <boost/algorithm/string.hpp>
#include <boost/test/unit_test.hpp>
#include <boost/unordered/unordered_flat_map.hpp>
#include <fmt/format.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <functional>
#include <numbers>

namespace
{
    constexpr uint32_t kBlpHeaderSize = 148 + 1024;
    constexpr uint32_t kRed = 0x00FF0000, kBlue = 0x000000FF;

    template <class T>
    void Put(std::vector<uint8_t>& bytes, size_t position, T value)
    {
        if (bytes.size() < position + sizeof(T))
            bytes.resize(position + sizeof(T));
        std::memcpy(bytes.data() + position, &value, sizeof(T));
    }

    template <class T>
    T Get(std::span<const uint8_t> bytes, size_t position)
    {
        T value;
        std::memcpy(&value, bytes.data() + position, sizeof(T));
        return value;
    }

    template <class Error = mpq::ArchiveError>
    std::string ErrorOf(const std::function<void()>& run)
    {
        try
        {
            run();
        }
        catch (const Error& error)
        {
            return error.what();
        }
        return {};
    }

    // A palette BLP2 of a red and blue checker with every mip level down to 1x1; alpha(i) gives the alpha of pixel i of a level.
    std::vector<uint8_t> PaletteBlp(uint32_t side, uint8_t alphaDepth, uint8_t mipFlags, const std::function<uint8_t(size_t)>& alpha)
    {
        std::vector<uint8_t> out(kBlpHeaderSize, 0);
        std::memcpy(out.data(), "BLP2", 4);
        Put<uint32_t>(out, 4, 1);
        out[8] = 1;
        out[9] = alphaDepth;
        out[10] = 8;
        out[11] = mipFlags;
        Put(out, 12, side);
        Put(out, 16, side);
        Put(out, 148, kRed);
        Put(out, 152, kBlue);
        const uint32_t levels = mipFlags & 0x0F ? (uint32_t)std::bit_width(side) : 1;
        for (uint32_t level = 0; level < levels; ++level)
        {
            const uint32_t s = std::max<uint32_t>(1, side >> level);
            const size_t n = (size_t)s * s;
            std::vector<uint8_t> data(n);
            for (size_t i = 0; i < n; ++i)
                data[i] = (uint8_t)((i % s + i / s) & 1);
            std::vector<uint8_t> plane(alphaDepth == 0 ? 0 : (n * alphaDepth + 7) / 8);
            for (size_t i = 0; i < n && alphaDepth != 0; ++i)
            {
                if (alphaDepth == 8)
                    plane[i] = alpha(i);
                else if (alphaDepth == 1 && alpha(i) >= 128)
                    plane[i / 8] |= (uint8_t)(1 << (i % 8));
            }
            data.insert(data.end(), plane.begin(), plane.end());
            Put(out, 20 + level * 4, (uint32_t)out.size());
            Put(out, 84 + level * 4, (uint32_t)data.size());
            out.insert(out.end(), data.begin(), data.end());
        }
        return out;
    }

    uint8_t Opaque(size_t)
    {
        return 255;
    }

    uint8_t EveryThirdClear(size_t i)
    {
        return i % 3 == 0 ? 0 : 255;
    }

    uint8_t Gradual(size_t i)
    {
        return (uint8_t)(i * 4);
    }

    std::vector<uint8_t> Png(uint32_t width, uint32_t height)
    {
        mpq::Image image;
        image.width = width;
        image.height = height;
        for (uint32_t i = 0; i < width * height; ++i)
            image.rgba.insert(image.rgba.end(), { 10, 200, 30, (uint8_t)i });
        return mpq::EncodePng(image);
    }

    std::vector<uint8_t> Dxt(const std::vector<uint8_t>& blp, mpq::DxtFormat format)
    {
        return mpq::EncodeBlpDxt(mpq::DecodeTexture("blp", blp, 0), format);
    }
}

BOOST_AUTO_TEST_SUITE(blp_encoding)

BOOST_AUTO_TEST_CASE(a_palette_texture_becomes_dxt1_with_its_mip_levels_and_flags)
{
    const std::vector<uint8_t> dxt = Dxt(PaletteBlp(16, 0, 0x11, Opaque), mpq::DxtFormat::Dxt1);
    BOOST_TEST((int)dxt[8] == 2);
    BOOST_TEST((int)dxt[11] == 0x11);
    BOOST_TEST(dxt.size() == kBlpHeaderSize + 8u * (16 + 4 + 1 + 1 + 1));

    const std::vector<mpq::Image> levels = mpq::DecodeBlpLevels(dxt);
    BOOST_REQUIRE(levels.size() == 5u);
    BOOST_TEST((int)levels[0].rgba[0] == 255);
    BOOST_TEST((int)levels[0].rgba[2] == 0);
    BOOST_TEST((int)levels[0].rgba[4] == 0);
    BOOST_TEST((int)levels[0].rgba[6] == 255);
    BOOST_TEST((int)levels[0].rgba[7] == 255);

    BOOST_TEST((int)Dxt(PaletteBlp(8, 0, 0x10, Opaque), mpq::DxtFormat::Dxt1)[11] == 0x10);
}

BOOST_AUTO_TEST_CASE(each_format_writes_its_alpha_depth_and_type)
{
    const std::vector<uint8_t> source = PaletteBlp(8, 8, 1, Gradual);
    const struct
    {
        mpq::DxtFormat format;
        int alphaDepth;
        int alphaType;
    } formats[] = { { mpq::DxtFormat::Dxt1, 0, 0 }, { mpq::DxtFormat::Dxt1Alpha, 1, 0 }, { mpq::DxtFormat::Dxt3, 8, 1 }, { mpq::DxtFormat::Dxt5, 8, 7 } };
    for (const auto& expected : formats)
    {
        const std::vector<uint8_t> blp = Dxt(source, expected.format);
        BOOST_TEST((int)blp[9] == expected.alphaDepth);
        BOOST_TEST((int)blp[10] == expected.alphaType);
    }

    BOOST_TEST((int)mpq::ParseDxtFormat("dxt1a") == (int)mpq::DxtFormat::Dxt1Alpha);
    BOOST_CHECK_THROW(mpq::ParseDxtFormat("dxt2"), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(dxt1_drops_alpha_dxt1a_keeps_one_bit_and_dxt5_keeps_gradual_alpha)
{
    const std::vector<uint8_t> binary = PaletteBlp(8, 1, 1, EveryThirdClear);
    const mpq::Image opaque = mpq::DecodeBlpLevels(Dxt(binary, mpq::DxtFormat::Dxt1)).front();
    const mpq::Image cutout = mpq::DecodeBlpLevels(Dxt(binary, mpq::DxtFormat::Dxt1Alpha)).front();
    const mpq::Image smooth = mpq::DecodeBlpLevels(Dxt(PaletteBlp(8, 8, 1, Gradual), mpq::DxtFormat::Dxt5)).front();
    for (size_t i = 0; i < 64; ++i)
    {
        BOOST_TEST((int)opaque.rgba[i * 4 + 3] == 255);
        BOOST_TEST((int)cutout.rgba[i * 4 + 3] == (int)EveryThirdClear(i));
        BOOST_TEST(std::abs((int)smooth.rgba[i * 4 + 3] - (int)Gradual(i)) <= 10);
    }
}

BOOST_AUTO_TEST_CASE(png_gets_a_full_mip_chain_and_skipped_levels_scale_it_down)
{
    const std::vector<uint8_t> blp = mpq::EncodeBlpDxt(mpq::DecodeTexture("png", Png(32, 8), 0), mpq::DxtFormat::Dxt5);
    BOOST_TEST(Get<uint32_t>(blp, 12) == 32u);
    BOOST_TEST(Get<uint32_t>(blp, 16) == 8u);
    BOOST_TEST((int)blp[11] == 1);
    const std::vector<mpq::Image> levels = mpq::DecodeBlpLevels(blp);
    BOOST_TEST(levels.size() == 6u);
    BOOST_TEST(levels.back().width == 1u);
    BOOST_TEST(levels.back().height == 1u);

    const mpq::Texture skipped = mpq::DecodeTexture("png", Png(32, 8), 2);
    BOOST_TEST(skipped.levels.size() == 4u);
    BOOST_TEST(skipped.levels.front().width == 8u);
    BOOST_TEST(skipped.levels.front().height == 2u);
    BOOST_TEST(mpq::DecodeTexture("blp", PaletteBlp(16, 0, 1, Opaque), 4).levels.front().width == 1u);
    BOOST_CHECK_THROW(mpq::DecodeTexture("blp", PaletteBlp(16, 0, 1, Opaque), 5), mpq::ArchiveError);
}

BOOST_AUTO_TEST_CASE(sides_that_are_not_multiples_of_4_are_refused)
{
    BOOST_TEST(ErrorOf([] { mpq::EncodeBlpDxt(mpq::DecodeTexture("png", Png(6, 8), 0), mpq::DxtFormat::Dxt1); }) == "DXT needs sides that are multiples of 4, not 6x8");
    BOOST_CHECK_THROW(Dxt(PaletteBlp(2, 0, 1, Opaque), mpq::DxtFormat::Dxt1), mpq::ArchiveError);
    BOOST_CHECK_NO_THROW(mpq::EncodeBlpDxt(mpq::DecodeTexture("png", Png(12, 4), 0), mpq::DxtFormat::Dxt1));
}

BOOST_AUTO_TEST_CASE(dropping_levels_keeps_the_rest_as_they_are)
{
    const std::vector<uint8_t> dxt = Dxt(PaletteBlp(64, 0, 0x11, Opaque), mpq::DxtFormat::Dxt1);
    const std::vector<uint8_t> trimmed = mpq::DropTopMips(dxt, 2);
    BOOST_TEST(Get<uint32_t>(trimmed, 12) == 16u);
    BOOST_TEST((int)trimmed[11] == 0x11);
    BOOST_TEST(mpq::DecodeBlpLevels(trimmed).size() == 5u);
    BOOST_TEST(mpq::DecodeBlpLevels(trimmed)[0].rgba == mpq::DecodeBlpLevels(dxt)[2].rgba, boost::test_tools::per_element());

    BOOST_TEST((int)mpq::DropTopMips(dxt, 6)[11] == 0x10);
    BOOST_CHECK_THROW(mpq::DropTopMips(dxt, 7), mpq::ArchiveError);
    BOOST_CHECK_THROW(mpq::DropTopMips(PaletteBlp(64, 0, 0x10, Opaque), 1), mpq::ArchiveError);
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    constexpr uint32_t kSequencesField = 0x1C;

    class ModelBuilder
    {
    public:
        ModelBuilder()
        {
            m_bytes.assign(0x130, 0);
            Put<uint32_t>(m_bytes, 0, 0x3032444D);
            Put<uint32_t>(m_bytes, 4, 264);

            std::vector<uint8_t> sequences(3 * 0x40, 0);
            const uint16_t ids[] = { 0, 4, 5 };
            for (uint16_t i = 0; i < 3; ++i)
            {
                Put<uint16_t>(sequences, i * 0x40, ids[i]);
                Put<uint32_t>(sequences, i * 0x40 + 0x0C, 0x20);
                Put<uint16_t>(sequences, i * 0x40 + 0x3E, i);
            }
            SetArray(kSequencesField, 3, Append(sequences));

            m_bone.assign(0x58, 0);
            Put<int16_t>(m_bone, 0x10 + 2, -1);
            Put<int16_t>(m_bone, 0x24 + 2, -1);
        }

        ModelBuilder& Skins(uint32_t count)
        {
            Put(m_bytes, 0x44, count);
            return *this;
        }

        ModelBuilder& Texture(uint32_t type, const std::string& file)
        {
            m_textures.emplace_back(type, file);
            return *this;
        }

        ModelBuilder& ParticleModel(const std::string& file)
        {
            m_particleModels.push_back(file);
            return *this;
        }

        // Three vertices at (0, 0, 0), (1, 0, 0) and (0, 2, 3); one alpha-keyed two-sided material; texture combo 0 is the first texture.
        ModelBuilder& Triangle()
        {
            const float points[3][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 2, 3 } };
            m_vertices.assign(3 * 0x30, 0);
            for (size_t i = 0; i < 3; ++i)
            {
                for (size_t axis = 0; axis < 3; ++axis)
                    Put(m_vertices, i * 0x30 + axis * 4, points[i][axis]);
                Put(m_vertices, i * 0x30 + 0x14 + 8, 1.0f);
                Put(m_vertices, i * 0x30 + 0x20, (float)i / 2);
            }
            m_materials.assign(4, 0);
            Put<uint16_t>(m_materials, 0, 0x4);
            Put<uint16_t>(m_materials, 2, 1);
            m_textureLookup.assign(2, 0);
            return *this;
        }

        std::vector<uint8_t> Bytes(const std::vector<std::vector<uint32_t>>& stamps, uint32_t globalScaleSequences)
        {
            Put<int16_t>(m_bone, 0x38 + 2, globalScaleSequences ? 0 : -1);
            std::vector<uint8_t> outerStamps, outerValues;
            for (const std::vector<uint32_t>& keys : stamps)
            {
                std::vector<uint8_t> times, values;
                for (uint32_t key : keys)
                {
                    Put(times, times.size(), key);
                    for (int axis = 0; axis < 3; ++axis)
                        Put(values, values.size(), (float)key + axis);
                }
                const uint32_t timesAt = keys.empty() ? 0 : Append(times), valuesAt = keys.empty() ? 0 : Append(values);
                Put(outerStamps, outerStamps.size(), (uint32_t)keys.size());
                Put(outerStamps, outerStamps.size(), timesAt);
                Put(outerValues, outerValues.size(), (uint32_t)keys.size());
                Put(outerValues, outerValues.size(), valuesAt);
            }
            SetArray(m_bone, 0x10 + 4, (uint32_t)stamps.size(), Append(outerStamps));
            SetArray(m_bone, 0x10 + 12, (uint32_t)stamps.size(), Append(outerValues));
            if (globalScaleSequences)
            {
                std::vector<uint8_t> outer;
                for (uint32_t i = 0; i < globalScaleSequences; ++i)
                {
                    Put(outer, outer.size(), (uint32_t)1);
                    Put(outer, outer.size(), Append(std::vector<uint8_t>(4, 7)));
                }
                SetArray(m_bone, 0x38 + 4, globalScaleSequences, Append(outer));
            }
            SetArray(0x2C, 1, Append(m_bone));

            if (!m_textures.empty())
            {
                std::vector<uint8_t> textures(m_textures.size() * 0x10, 0);
                for (size_t i = 0; i < m_textures.size(); ++i)
                {
                    Put(textures, i * 0x10, m_textures[i].first);
                    SetArray(textures, (uint32_t)(i * 0x10 + 0x08), (uint32_t)m_textures[i].second.size() + 1, Append(test::NameTable({ m_textures[i].second })));
                }
                SetArray(0x50, (uint32_t)m_textures.size(), Append(textures));
            }
            if (!m_particleModels.empty())
            {
                std::vector<uint8_t> particles(m_particleModels.size() * 0x1DC, 0);
                for (size_t i = 0; i < m_particleModels.size(); ++i)
                    SetArray(particles, (uint32_t)(i * 0x1DC + 0x18), (uint32_t)m_particleModels[i].size() + 1, Append(test::NameTable({ m_particleModels[i] })));
                SetArray(0x128, (uint32_t)m_particleModels.size(), Append(particles));
            }
            if (!m_vertices.empty())
            {
                SetArray(0x3C, (uint32_t)m_vertices.size() / 0x30, Append(m_vertices));
                SetArray(0x70, (uint32_t)m_materials.size() / 4, Append(m_materials));
                SetArray(0x80, (uint32_t)m_textureLookup.size() / 2, Append(m_textureLookup));
            }
            return m_bytes;
        }

    private:
        uint32_t Append(const std::vector<uint8_t>& data)
        {
            while (m_bytes.size() % 16)
                m_bytes.push_back(0);
            const uint32_t at = (uint32_t)m_bytes.size();
            m_bytes.insert(m_bytes.end(), data.begin(), data.end());
            return at;
        }

        void SetArray(uint32_t field, uint32_t count, uint32_t offset) { SetArray(m_bytes, field, count, offset); }

        static void SetArray(std::vector<uint8_t>& where, uint32_t field, uint32_t count, uint32_t offset)
        {
            Put(where, field, count);
            Put(where, field + 4, offset);
        }

        std::vector<uint8_t> m_bytes;
        std::vector<uint8_t> m_bone;
        std::vector<std::pair<uint32_t, std::string>> m_textures;
        std::vector<std::string> m_particleModels;
        std::vector<uint8_t> m_vertices;
        std::vector<uint8_t> m_materials;
        std::vector<uint8_t> m_textureLookup;
    };

    struct InnerArray
    {
        uint32_t count;
        uint32_t offset;
    };

    InnerArray TranslationStamps(std::span<const uint8_t> m2, uint32_t sequence)
    {
        const uint32_t bone = Get<uint32_t>(m2, 0x2C + 4);
        const uint32_t outer = Get<uint32_t>(m2, bone + 0x10 + 4 + 4);
        return { Get<uint32_t>(m2, outer + sequence * 8), Get<uint32_t>(m2, outer + sequence * 8 + 4) };
    }

    float TranslationValue(std::span<const uint8_t> m2, std::span<const uint8_t> keys, uint32_t sequence, uint32_t key, uint32_t axis)
    {
        const uint32_t bone = Get<uint32_t>(m2, 0x2C + 4);
        const uint32_t outer = Get<uint32_t>(m2, bone + 0x10 + 12 + 4);
        return Get<float>(keys, Get<uint32_t>(m2, outer + sequence * 8 + 4) + key * 12 + axis * 4);
    }

    size_t SequenceField(std::span<const uint8_t> m2, uint32_t sequence, uint32_t field)
    {
        return Get<uint32_t>(m2, kSequencesField + 4) + sequence * 0x40 + field;
    }

    uint32_t SequenceFlags(std::span<const uint8_t> m2, uint32_t sequence)
    {
        return Get<uint32_t>(m2, SequenceField(m2, sequence, 0x0C));
    }

    mpq::ModelFiles Move(const mpq::ModelFiles& files, std::vector<uint32_t> toAnim, std::vector<uint32_t> fromAnim)
    {
        return mpq::MoveAnimations(files, toAnim, fromAnim);
    }

    std::string MoveError(const mpq::ModelFiles& files, std::vector<uint32_t> toAnim, std::vector<uint32_t> fromAnim)
    {
        return ErrorOf([&] { Move(files, toAnim, fromAnim); });
    }

    const std::vector<std::vector<uint32_t>> kKeys = { { 0, 100 }, { 0, 33, 66 }, {} };
}

BOOST_AUTO_TEST_SUITE(m2_animations)

BOOST_AUTO_TEST_CASE(the_sequences_are_listed_as_the_model_stores_them)
{
    const std::vector<mpq::ModelSequence> sequences = mpq::ReadModelSequences(ModelBuilder().Bytes(kKeys, 0));
    BOOST_REQUIRE(sequences.size() == 3u);
    BOOST_TEST(sequences[1].id == 4u);
    BOOST_TEST(sequences[1].variation == 0u);
    BOOST_TEST(sequences[1].flags == 0x20u);
    BOOST_TEST(!sequences[1].InAnimFile());
    BOOST_TEST(sequences[2].aliasNext == 2u);
    BOOST_TEST(mpq::AnimFileName("Creature\\Test\\Test.m2", sequences[1]) == "Creature\\Test\\Test0004-00.anim");
}

BOOST_AUTO_TEST_CASE(a_listed_sequence_moves_into_its_anim_file)
{
    const std::vector<uint8_t> original = ModelBuilder().Bytes(kKeys, 0);
    const mpq::ModelFiles split = Move({ original, {} }, { 1 }, {});
    BOOST_REQUIRE(split.anims.size() == 1u);
    const std::vector<uint8_t>& model = split.model;
    const std::vector<uint8_t>& anim = split.anims[0].bytes;
    BOOST_TEST(split.anims[0].sequence == 1u);
    BOOST_TEST(model.size() < original.size());
    BOOST_TEST(model.size() % 16 == 0u);
    BOOST_TEST(anim.size() % 16 == 0u);

    BOOST_TEST(SequenceFlags(model, 0) == 0x20u);
    BOOST_TEST(SequenceFlags(model, 1) == 0u);
    BOOST_TEST(SequenceFlags(model, 2) == 0x20u);

    const InnerArray kept = TranslationStamps(model, 0);
    BOOST_TEST(kept.count == 2u);
    BOOST_TEST(Get<uint32_t>(model, kept.offset + 4) == 100u);

    const InnerArray moved = TranslationStamps(model, 1);
    BOOST_TEST(moved.count == 3u);
    BOOST_TEST(Get<uint32_t>(anim, moved.offset + 8) == 66u);
    BOOST_TEST(TranslationValue(model, anim, 1, 2, 1) == 67.0f);
}

BOOST_AUTO_TEST_CASE(an_anim_file_moves_back_into_the_model)
{
    const mpq::ModelFiles split = Move({ ModelBuilder().Bytes(kKeys, 0), {} }, { 1 }, {});
    const mpq::ModelFiles back = Move(split, {}, { 1 });
    BOOST_TEST(back.anims.empty());
    BOOST_TEST(SequenceFlags(back.model, 1) == 0x20u);
    BOOST_TEST(back.model.size() % 16 == 0u);
    const InnerArray stamps = TranslationStamps(back.model, 1);
    BOOST_TEST(stamps.count == 3u);
    BOOST_TEST(Get<uint32_t>(back.model, stamps.offset + 8) == 66u);
    BOOST_TEST(TranslationValue(back.model, back.model, 1, 2, 1) == 67.0f);
    BOOST_TEST(Get<uint32_t>(back.model, TranslationStamps(back.model, 0).offset + 4) == 100u);
}

BOOST_AUTO_TEST_CASE(anim_files_left_alone_stay_with_the_model)
{
    const mpq::ModelFiles split = Move({ ModelBuilder().Bytes(kKeys, 0), {} }, { 1 }, {});
    const mpq::ModelFiles both = Move(split, { 0 }, {});
    BOOST_REQUIRE(both.anims.size() == 2u);
    BOOST_TEST(both.anims[0].sequence == 0u);
    BOOST_TEST(both.anims[1].sequence == 1u);
    BOOST_TEST(both.anims[1].bytes == split.anims[0].bytes, boost::test_tools::per_element());
    BOOST_TEST(SequenceFlags(both.model, 0) == 0u);
    BOOST_TEST(TranslationValue(both.model, both.anims[1].bytes, 1, 2, 1) == 67.0f);
}

BOOST_AUTO_TEST_CASE(sequences_that_cannot_move_are_refused)
{
    const mpq::ModelFiles model{ ModelBuilder().Bytes(kKeys, 0), {} };
    BOOST_TEST(MoveError(model, { 2 }, {}) == "sequence 2 has no keys in the model");
    BOOST_TEST(MoveError(model, { 3 }, {}) == "the model has 3 sequences, so there is no sequence 3");
    BOOST_TEST(MoveError(model, { 1, 1 }, {}) == "sequence 1 is listed twice");
    BOOST_TEST(MoveError({ ModelBuilder().Bytes(kKeys, 2), {} }, { 1 }, {}).starts_with("sequence 1 stays in the model"));
    BOOST_TEST(MoveError(model, {}, { 1 }) == "sequence 1 is not in an .anim file");

    const mpq::ModelFiles split = Move(model, { 1 }, {});
    BOOST_TEST(MoveError(split, { 1 }, {}) == "sequence 1 is already in an .anim file");
    BOOST_TEST(MoveError(split, { 1 }, { 1 }) == "sequence 1 is listed to move both ways");
    BOOST_TEST(MoveError({ split.model, {} }, {}, { 1 }) == "there is no .anim file of sequence 1");
    BOOST_TEST(MoveError({ split.model, { { 1, {} } } }, {}, { 1 }) == "the .anim file of sequence 1 is cut short");

    mpq::ModelFiles alias = model;
    Put<uint32_t>(alias.model, SequenceField(alias.model, 1, 0x0C), 0x60);
    BOOST_TEST(MoveError(alias, { 1 }, {}) == "sequence 1 is part of an alias ring");

    mpq::ModelFiles twins{ ModelBuilder().Bytes({ { 0, 100 }, { 0, 33, 66 }, { 0, 50 } }, 0), {} };
    Put<uint16_t>(twins.model, SequenceField(twins.model, 2, 0), 4);
    BOOST_TEST(MoveError(twins, { 1, 2 }, {}) == "sequences 1 and 2 would both use 0004-00.anim");
}

BOOST_AUTO_TEST_CASE(other_versions_and_broken_models)
{
    mpq::ModelFiles model{ ModelBuilder().Bytes({ { 0 }, { 0 } }, 0), {} };
    Put<uint32_t>(model.model, 4, 263);
    BOOST_TEST(MoveError(model, { 1 }, {}) == "version 263, the client loads only 264");
    BOOST_CHECK_THROW(mpq::ReadModelSequences(model.model), mpq::ArchiveError);
    Put<uint32_t>(model.model, 4, 264);
    Put<uint32_t>(model.model, 0x2C + 4, 0x7FFFFFF0);
    BOOST_CHECK_THROW(Move(model, { 1 }, {}), mpq::ArchiveError);
    BOOST_CHECK_THROW(Move({ std::vector<uint8_t>(16, 0), {} }, { 1 }, {}), mpq::ArchiveError);
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    std::vector<uint8_t> Wav(uint16_t channels, uint16_t bits, std::span<const uint8_t> data)
    {
        std::vector<uint8_t> out{ 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' };
        Put<uint32_t>(out, out.size(), 16);
        Put<uint16_t>(out, out.size(), 1);
        Put<uint16_t>(out, out.size(), channels);
        Put<uint32_t>(out, out.size(), 22050);
        Put<uint32_t>(out, out.size(), 22050u * channels * bits / 8);
        Put<uint16_t>(out, out.size(), (uint16_t)(channels * bits / 8));
        Put<uint16_t>(out, out.size(), bits);
        out.insert(out.end(), { 'd', 'a', 't', 'a' });
        Put<uint32_t>(out, out.size(), (uint32_t)data.size());
        out.insert(out.end(), data.begin(), data.end());
        Put<uint32_t>(out, 4, (uint32_t)out.size() - 8);
        return out;
    }

    std::vector<uint8_t> Wav16(uint16_t channels, const std::vector<int16_t>& samples)
    {
        return Wav(channels, 16, std::span((const uint8_t*)samples.data(), samples.size() * sizeof(int16_t)));
    }

    std::vector<int16_t> Tone(uint32_t frames, uint16_t channels)
    {
        std::vector<int16_t> samples;
        for (uint32_t i = 0; i < frames; ++i)
            for (uint16_t c = 0; c < channels; ++c)
                samples.push_back((int16_t)(12000 * std::sin(2 * std::numbers::pi * (440.0 + 110 * c) * i / 22050)));
        return samples;
    }

    // Reference IMA ADPCM decoder (Microsoft WAVE layout) to check the codec against.
    std::vector<int16_t> DecodeIma(std::span<const uint8_t> data, uint16_t channels, uint32_t samplesPerBlock, uint32_t blockAlign)
    {
        static const int steps[89] = { 7,    8,    9,    10,   11,   12,   13,   14,   16,   17,   19,   21,   23,   25,    28,    31,    34,    37,
                                       41,   45,   50,   55,   60,   66,   73,   80,   88,   97,   107,  118,  130,  143,   157,   173,   190,   209,
                                       230,  253,  279,  307,  337,  371,  408,  449,  494,  544,  598,  658,  724,  796,   876,   963,   1060,  1166,
                                       1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428,  4871,  5358,  5894,  6484,
                                       7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
        static const int indexStep[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
        std::vector<int16_t> out;
        for (size_t block = 0; block + blockAlign <= data.size(); block += blockAlign)
        {
            std::vector<int> predicted(channels), index(channels);
            std::vector<std::vector<int16_t>> decoded(channels);
            for (uint16_t c = 0; c < channels; ++c)
            {
                predicted[c] = Get<int16_t>(data, block + c * 4);
                index[c] = data[block + c * 4 + 2];
                decoded[c].push_back((int16_t)predicted[c]);
            }
            for (size_t at = block + 4 * channels; at < block + blockAlign; at += 4 * channels)
                for (uint16_t c = 0; c < channels; ++c)
                    for (int b = 0; b < 4; ++b)
                        for (int half = 0; half < 2; ++half)
                        {
                            const int code = (data[at + c * 4 + b] >> (half * 4)) & 0xF;
                            const int step = steps[index[c]];
                            int change = step >> 3;
                            if (code & 4) change += step;
                            if (code & 2) change += step >> 1;
                            if (code & 1) change += step >> 2;
                            predicted[c] = std::clamp(code & 8 ? predicted[c] - change : predicted[c] + change, -32768, 32767);
                            index[c] = std::clamp(index[c] + indexStep[code & 7], 0, 88);
                            decoded[c].push_back((int16_t)predicted[c]);
                        }
            for (uint32_t i = 0; i < samplesPerBlock; ++i)
                for (uint16_t c = 0; c < channels; ++c)
                    out.push_back(decoded[c][i]);
        }
        return out;
    }

    void CheckAdpcm(uint32_t frames, uint16_t channels, uint32_t samplesPerBlock)
    {
        const std::vector<int16_t> pcm = Tone(frames, channels);
        const std::vector<uint8_t> wav = mpq::EncodeImaAdpcmWav(mpq::DecodeWav(Wav16(channels, pcm)), samplesPerBlock);
        BOOST_TEST(Get<uint16_t>(wav, 20) == 0x11u);
        BOOST_TEST(Get<uint16_t>(wav, 22) == channels);
        const uint32_t blockAlign = Get<uint16_t>(wav, 32);
        BOOST_TEST(Get<uint16_t>(wav, 34) == 4u);
        BOOST_TEST(Get<uint16_t>(wav, 38) == samplesPerBlock);
        BOOST_TEST(blockAlign == (4 + (samplesPerBlock - 1) / 2) * channels);
        BOOST_REQUIRE(std::memcmp(wav.data() + 40, "fact", 4) == 0);
        BOOST_TEST(Get<uint32_t>(wav, 48) == frames);
        BOOST_REQUIRE(std::memcmp(wav.data() + 52, "data", 4) == 0);
        const uint32_t dataSize = Get<uint32_t>(wav, 56);
        BOOST_TEST(dataSize == frames / samplesPerBlock * blockAlign);
        BOOST_TEST(Get<uint32_t>(wav, 4) == wav.size() - 8);

        const std::vector<int16_t> reference = DecodeIma(std::span(wav).subspan(60, dataSize), channels, samplesPerBlock, blockAlign);
        BOOST_REQUIRE(reference.size() == pcm.size());
        for (size_t first = 0; first < pcm.size(); first += (size_t)samplesPerBlock * channels)
            for (uint16_t c = 0; c < channels; ++c)
                BOOST_TEST(reference[first + c] == pcm[first + c]);
        const size_t settled = (size_t)samplesPerBlock * channels;
        double error = 0;
        for (size_t i = settled; i < pcm.size(); ++i)
            error += std::pow(reference[i] - pcm[i], 2);
        BOOST_TEST(std::sqrt(error / (pcm.size() - settled)) < 200.0);

        const mpq::Sound decoded = mpq::DecodeWav(wav);
        BOOST_TEST(decoded.channels == channels);
        BOOST_TEST(decoded.rate == 22050u);
        BOOST_TEST(decoded.samples == reference, boost::test_tools::per_element());
        const mpq::WavFormat format = mpq::ReadWavFormat(wav);
        BOOST_TEST(format.codec == "ima-adpcm");
        BOOST_TEST(format.frames == frames);
        BOOST_TEST(format.samplesPerBlock == samplesPerBlock);
    }
}

BOOST_AUTO_TEST_SUITE(wav_conversion)

BOOST_AUTO_TEST_CASE(pcm_becomes_ima_adpcm_of_the_same_length_and_back)
{
    CheckAdpcm(2041 * 2, 1, 2041);
    CheckAdpcm(17 * 10, 2, 17);
    CheckAdpcm(1017 * 3, 2, 1017);
}

BOOST_AUTO_TEST_CASE(pcm_is_written_as_16_bit)
{
    const std::vector<uint8_t> wav = Wav16(2, Tone(100, 2));
    BOOST_TEST(mpq::EncodePcmWav(mpq::DecodeWav(wav)) == wav, boost::test_tools::per_element());

    const uint8_t eightBit[] = { 0, 128, 255 };
    const mpq::Sound widened = mpq::DecodeWav(Wav(1, 8, eightBit));
    BOOST_TEST(widened.samples == std::vector<int16_t>({ -32768, 0, 32512 }), boost::test_tools::per_element());
    BOOST_TEST(mpq::ReadWavFormat(Wav(1, 8, eightBit)).codec == "pcm 8-bit");
}

BOOST_AUTO_TEST_CASE(what_does_not_encode_is_refused)
{
    BOOST_TEST(ErrorOf([] { mpq::EncodeImaAdpcmWav(mpq::DecodeWav(Wav16(1, Tone(4099, 1))), 2041); }) ==
               "4099 frames do not split into blocks of 2041 samples, and the client drops a partial last block; block sizes that fit: none");
    BOOST_TEST(ErrorOf([] { mpq::EncodeImaAdpcmWav(mpq::DecodeWav(Wav16(1, Tone(153, 1))), 2041); }).ends_with("block sizes that fit: 9 17 153"));
    BOOST_TEST(ErrorOf([] { mpq::EncodeImaAdpcmWav(mpq::DecodeWav(Wav16(3, Tone(9, 3))), 9); }) == "IMA ADPCM in the client is mono or stereo");
    BOOST_TEST(ErrorOf([] { mpq::DecodeWav(Wav(1, 24, std::vector<uint8_t>(9))); }) == "WAVE format tag 0x1 with 24 bits is neither 8 or 16-bit PCM nor IMA ADPCM");
    BOOST_CHECK_THROW(mpq::DecodeWav(std::vector<uint8_t>(64, 1)), mpq::ArchiveError);
    for (const uint32_t samplesPerBlock : { 1u, 10u, 2049u })
        BOOST_CHECK_THROW(mpq::EncodeImaAdpcmWav(mpq::DecodeWav(Wav16(1, Tone(90, 1))), samplesPerBlock), std::invalid_argument);
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    uint32_t FieldBytes(mpq::ColType type)
    {
        return type == mpq::ColType::LocString ? 17 * 4 : mpq::ColumnWidth(type);
    }

    // A DBC of two records for a schema: every cell a different value, strings with the characters CSV quotes, one string twice.
    std::vector<uint8_t> SampleDbc(const mpq::DbcSchema& schema)
    {
        const mpq::DbcLayout layout = mpq::SchemaLayout(schema);
        const uint32_t cellSize = mpq::SchemaCellSize(schema);
        uint32_t recordSize = 0, fieldCount = 0;
        for (const mpq::LayoutColumn& column : layout.columns)
        {
            recordSize = std::max(recordSize, column.fileColumn * cellSize + FieldBytes(column.type));
            fieldCount += column.type == mpq::ColType::LocString ? 17 : 1;
        }

        std::vector<uint8_t> records(2 * (size_t)recordSize);
        std::string strings(1, '\0');
        boost::unordered_flat_map<std::string, uint32_t> offsets;
        const auto addString = [&](const std::string& text) {
            if (text.empty())
                return 0u;
            const auto [found, added] = offsets.try_emplace(text, (uint32_t)strings.size());
            if (added)
                strings.append(text.c_str(), text.size() + 1);
            return found->second;
        };
        for (uint32_t row = 0; row < 2; ++row)
            for (size_t c = 0; c < layout.columns.size(); ++c)
            {
                const mpq::LayoutColumn& column = layout.columns[c];
                const size_t at = row * (size_t)recordSize + column.fileColumn * cellSize;
                const uint32_t seed = row * 1000 + (uint32_t)c;
                switch (column.type)
                {
                case mpq::ColType::String: Put(records, at, addString(c % 3 == 0 ? "shared; \"text\"" : fmt::format("row {}\r\nfield {}", row, c))); break;
                case mpq::ColType::LocString:
                    for (uint32_t slot = 0; slot < 16; ++slot)
                        Put(records, at + slot * 4, addString(slot % 5 == 0 ? fmt::format("{}:{}:{}", row, c, slot) : std::string()));
                    Put(records, at + 64, 0xFF00FF00u + seed);
                    break;
                case mpq::ColType::Float: Put(records, at, seed * 0.1f - 7.25f); break;
                case mpq::ColType::Byte: records[at] = (uint8_t)(seed * 37); break;
                case mpq::ColType::UInt: Put(records, at, 0xFFFFFF00u + seed); break;
                default: Put(records, at, (int32_t)seed * -3 + 1); break;
                }
            }

        std::vector<uint8_t> out;
        Put(out, 0, mpq::DbcHeader{ mpq::kWdbcMagic, 2, fieldCount, recordSize, (uint32_t)strings.size() });
        out.insert(out.end(), records.begin(), records.end());
        out.insert(out.end(), strings.begin(), strings.end());
        return out;
    }

    std::string DbcError(std::string_view csv, const mpq::DbcSchema& schema)
    {
        return ErrorOf([&] { mpq::CsvToDbc(csv, schema); });
    }
}

BOOST_AUTO_TEST_SUITE(dbc_conversion)

BOOST_AUTO_TEST_CASE(every_table_goes_to_csv_and_back_unchanged)
{
    for (const mpq::DbcSchema* schema : mpq::AllSchemas(mpq::ClientRelease::Wotlk))
        BOOST_TEST_CONTEXT(schema->table)
        {
            const std::vector<uint8_t> dbc = SampleDbc(*schema);
            const std::vector<uint8_t> back = mpq::CsvToDbc(mpq::DbcToCsv(dbc, *schema), *schema);
            BOOST_TEST(back == dbc, boost::test_tools::per_element());
        }
}

BOOST_AUTO_TEST_CASE(a_csv_that_does_not_fit_the_table_is_refused)
{
    const mpq::DbcSchema& schema = *mpq::AllSchemas(mpq::ClientRelease::Wotlk).front();
    const std::string csv = mpq::DbcToCsv(SampleDbc(schema), schema);
    const std::string header = csv.substr(0, csv.find('\n') + 1);

    BOOST_TEST(DbcError("nonsense\n", schema).starts_with("column 1 of the header is 'nonsense'"));
    BOOST_TEST(DbcError(header + "1\n", schema).starts_with("row 1 has 1 cells"));
    BOOST_TEST(DbcError(header + "\"open", schema) == "a quoted cell of the CSV does not end");
    BOOST_TEST(DbcError("", schema) == "the CSV has no header");

    std::vector<uint8_t> wider = SampleDbc(schema);
    Put<uint32_t>(wider, 12, Get<uint32_t>(wider, 12) + 4);
    BOOST_TEST(ErrorOf([&] { mpq::DbcToCsv(wider, schema); }).starts_with(schema.structName + " has records of"));
}

BOOST_AUTO_TEST_CASE(cells_parse_by_the_type_of_their_field)
{
    const auto numbersOnly = [](const mpq::DbcSchema* candidate) {
        const auto text = [](const mpq::SchemaColumn& column) { return column.type == mpq::ColType::String || column.type == mpq::ColType::LocString; };
        return mpq::SchemaCellSize(*candidate) == 4 && candidate->columns.front().type == mpq::ColType::Int &&
               std::none_of(candidate->columns.begin(), candidate->columns.end(), text);
    };
    const auto found = std::find_if(mpq::AllSchemas(mpq::ClientRelease::Wotlk).begin(), mpq::AllSchemas(mpq::ClientRelease::Wotlk).end(), numbersOnly);
    BOOST_REQUIRE(found != mpq::AllSchemas(mpq::ClientRelease::Wotlk).end());
    const mpq::DbcSchema* schema = *found;
    std::string csv = mpq::DbcToCsv(SampleDbc(*schema), *schema);
    const size_t firstCell = csv.find('\n') + 1;
    csv.insert(firstCell, "x");
    BOOST_TEST(DbcError(csv, *schema).find("does not fit the column") != std::string::npos);
    csv.erase(firstCell, 1);
    const std::string crlf = boost::algorithm::replace_all_copy(csv, "\n", "\r\n");
    BOOST_TEST(mpq::CsvToDbc("\xEF\xBB\xBF" + crlf, *schema) == mpq::CsvToDbc(csv, *schema), boost::test_tools::per_element());
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    using test::Chunked;
    using test::NameTable;
    using test::Words;

    constexpr uint32_t kShowsSkybox = 0x40000;

    std::vector<uint8_t> Zeros(size_t size)
    {
        return std::vector<uint8_t>(size, 0);
    }

    std::vector<uint8_t> WmoRoot(uint32_t secondGroupFlags, const std::vector<uint8_t>& skybox)
    {
        std::vector<uint8_t> header = Zeros(0x40);
        Put<uint32_t>(header, 0x20, 61);
        Put<uint16_t>(header, 0x3C, 9);
        std::vector<uint8_t> groups = Zeros(2 * 0x20);
        Put<uint32_t>(groups, 0x20, secondGroupFlags);
        std::vector<uint8_t> sets = Zeros(0x40);
        std::memcpy(sets.data(), "Set_Default", 11);
        std::memcpy(sets.data() + 0x20, "Set_Party", 9);
        const std::vector<std::string> models = { "Props\\Lamp.mdx", "Props\\Chair.mdl", "Props\\Unplaced.mdx" };
        const uint32_t chair = (uint32_t)models[0].size() + 1;
        std::vector<uint8_t> doodads = Zeros(5 * 0x28);
        Put<uint32_t>(doodads, 1 * 0x28, chair | 0x1000000);
        Put<uint32_t>(doodads, 3 * 0x28, chair);
        return Chunked({ { "MVER", Words({ 17 }) },
                         { "MOHD", header },
                         { "MOTX", NameTable({ "Hall\\A.blp", "", "Hall\\B.blp" }) },
                         { "MOMT", Zeros(3 * 0x40) },
                         { "MOGI", groups },
                         { "MOSB", skybox },
                         { "MOLT", Zeros(0x30) },
                         { "MODS", sets },
                         { "MODN", NameTable(models) },
                         { "MODD", doodads } });
    }

    std::vector<uint8_t> Wdt(const std::vector<std::string>& wmo)
    {
        std::vector<uint8_t> tiles = Zeros(64 * 64 * 8);
        Put<uint32_t>(tiles, (48 * 64 + 32) * 8, 1);
        Put<uint32_t>(tiles, (48 * 64 + 33) * 8, 1);
        std::vector<uint8_t> header = Zeros(32);
        Put<uint32_t>(header, 0, 6);
        return Chunked({ { "MVER", Words({ 18 }) }, { "MPHD", header }, { "MAIN", tiles }, { "MWMO", NameTable(wmo) } });
    }

    std::vector<uint8_t> Wdl()
    {
        std::vector<uint8_t> offsets = Zeros(64 * 64 * 4);
        Put<uint32_t>(offsets, 5 * 4, 100);
        const std::vector<std::string> wmos = { "World\\wmo\\Keep.wmo", "World\\wmo\\Tower.wmo" };
        std::vector<uint8_t> placement = Zeros(0x40);
        Put<uint32_t>(placement, 0, 1);
        return Chunked({ { "MVER", Words({ 18 }) },
                         { "MWMO", NameTable(wmos) },
                         { "MWID", Words({ 0, (uint32_t)wmos[0].size() + 1 }) },
                         { "MODF", placement },
                         { "MAOF", offsets } });
    }

    mpq::json ProbeInView(const mpq::ArchiveSource& source, const std::string& name, const std::vector<uint8_t>& bytes)
    {
        mpq::GameFileSystem view;
        view.OpenArchive(source);
        return mpq::ProbeClientFile(view, name, bytes);
    }

    mpq::json ProbeInArchive(const test::DiskTree& files, const std::string& name)
    {
        test::TempFolder folder;
        const std::filesystem::path path = folder / "probe.mpq";
        test::WriteArchiveFile(path, files);
        return ProbeInView({ path }, name, files.at(name));
    }
}

BOOST_AUTO_TEST_SUITE(file_probe)

BOOST_AUTO_TEST_CASE(a_texture_tells_its_format_size_levels_and_alpha)
{
    const mpq::json png = mpq::ProbeFile("a.png", Png(32, 8));
    BOOST_TEST(png["format"].get<std::string>() == "PNG 4 channel(s)");
    BOOST_TEST(png["width"].get<uint32_t>() == 32u);
    BOOST_TEST(png["height"].get<uint32_t>() == 8u);
    BOOST_TEST(png["mip_levels"].get<uint32_t>() == 1u);
    BOOST_TEST(png["alpha"].get<bool>());

    const mpq::json blp = mpq::ProbeFile("Textures\\a.BLP", Dxt(PaletteBlp(16, 0, 0x11, Opaque), mpq::DxtFormat::Dxt1));
    BOOST_TEST(blp["format"].get<std::string>() == "BLP2 DXT1");
    BOOST_TEST(blp["width"].get<uint32_t>() == 16u);
    BOOST_TEST(blp["height"].get<uint32_t>() == 16u);
    BOOST_TEST(blp["mip_levels"].get<uint32_t>() == 5u);
    BOOST_TEST(!blp["alpha"].get<bool>());

    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("bad.blp", std::vector<uint8_t>(8, 1)); }).starts_with("bad.blp: "));
}

BOOST_AUTO_TEST_CASE(a_wav_tells_its_codec_and_only_ima_adpcm_its_block)
{
    const mpq::json pcm = mpq::ProbeFile("a.wav", Wav16(2, Tone(100, 2)));
    BOOST_TEST(pcm["format"].get<std::string>() == "WAVE");
    BOOST_TEST(pcm["codec"].get<std::string>() == "pcm 16-bit");
    BOOST_TEST(pcm["channels"].get<uint32_t>() == 2u);
    BOOST_TEST(pcm["rate"].get<uint32_t>() == 22050u);
    BOOST_TEST(pcm["frames"].get<uint32_t>() == 100u);
    BOOST_TEST(!pcm.contains("samples_per_block"));

    const mpq::json adpcm = mpq::ProbeFile("b.wav", mpq::EncodeImaAdpcmWav(mpq::DecodeWav(Wav16(1, Tone(34, 1))), 17));
    BOOST_TEST(adpcm["codec"].get<std::string>() == "ima-adpcm");
    BOOST_TEST(adpcm["frames"].get<uint32_t>() == 34u);
    BOOST_TEST(adpcm["samples_per_block"].get<uint32_t>() == 17u);
}

BOOST_AUTO_TEST_CASE(an_m2_lists_its_sequences_and_where_their_keys_are)
{
    mpq::ModelFiles split = Move({ ModelBuilder().Bytes(kKeys, 0), {} }, { 1 }, {});
    Put<uint32_t>(split.model, SequenceField(split.model, 2, 0x0C), 0x60);
    const mpq::json probed = mpq::ProbeFile("Creature\\Test\\Test.m2", split.model);
    BOOST_TEST(probed["format"].get<std::string>() == "M2 v264");
    const mpq::json& sequences = probed["sequences"];
    BOOST_REQUIRE(sequences.size() == 3u);
    BOOST_TEST(sequences[0]["keys"].get<std::string>() == "model");
    BOOST_TEST(sequences[1]["index"].get<uint32_t>() == 1u);
    BOOST_TEST(sequences[1]["id"].get<uint32_t>() == 4u);
    BOOST_TEST(sequences[1]["variation"].get<uint32_t>() == 0u);
    BOOST_TEST(sequences[1]["flags"].get<uint32_t>() == 0u);
    BOOST_TEST(sequences[1]["keys"].get<std::string>() == "Test0004-00.anim");
    BOOST_TEST(sequences[2]["keys"].get<std::string>() == "alias");
    BOOST_TEST(sequences[2]["alias_next"].get<uint32_t>() == 2u);
}

BOOST_AUTO_TEST_CASE(an_m2_names_its_skins_textures_and_particle_models)
{
    const std::vector<uint8_t> model = ModelBuilder()
                                           .Skins(2)
                                           .Texture(0, "Creature\\Test\\Skin.blp")
                                           .Texture(11, "")
                                           .Texture(0, "Creature\\Test\\Gone.blp")
                                           .Texture(0, "creature/test/GONE.BLP")
                                           .ParticleModel("Spells\\Spark.mdx")
                                           .ParticleModel("Spells\\Spark.mdx")
                                           .Bytes(kKeys, 0);
    const mpq::json probed = mpq::ProbeFile("Creature\\Test\\Test.m2", model);
    BOOST_TEST(!probed.contains("name"));
    BOOST_TEST(probed["model_name"].get<std::string>().empty());
    BOOST_TEST(probed["skins"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["bones"].get<uint32_t>() == 1u);
    BOOST_TEST(probed["particle_emitters"].get<uint32_t>() == 2u);
    const mpq::json& textures = probed["textures"];
    BOOST_REQUIRE(textures.size() == 4u);
    BOOST_TEST(textures[0]["type"].get<uint32_t>() == 0u);
    BOOST_TEST(textures[0]["file"].get<std::string>() == "Creature\\Test\\Skin.blp");
    BOOST_TEST(textures[1]["type"].get<uint32_t>() == 11u);
    BOOST_TEST(textures[1]["file"].get<std::string>().empty());
    BOOST_TEST(probed["particle_models"] == mpq::json::array({ "Spells\\Spark.mdx" }));
    BOOST_TEST(!probed.contains("missing"));

    const mpq::json inArchive = ProbeInArchive({ { "Creature\\Test\\Test.m2", model }, { "Creature\\Test\\Test00.skin", Zeros(4) }, { "Creature\\Test\\Skin.blp", Zeros(4) } },
                                               "Creature\\Test\\Test.m2");
    BOOST_TEST(inArchive["missing"] == mpq::json::array({ "Creature\\Test\\Test01.skin", "Creature\\Test\\Gone.blp", "Spells\\Spark.m2" }));

    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.m2", ModelBuilder().Skins(5).Bytes(kKeys, 0)); }) == "a.m2: 5 skin profiles, the client chooses among at most 4");
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.m2", Zeros(0x138)); }) == "a.m2: not an M2 model");
}

BOOST_AUTO_TEST_CASE(an_m2_in_an_archive_misses_the_anim_file_of_a_sequence_kept_outside)
{
    const mpq::ModelFiles split = Move({ ModelBuilder().Bytes(kKeys, 0), {} }, { 1 }, {});
    const mpq::json lacking = ProbeInArchive({ { "Creature\\Test\\Test.m2", split.model } }, "Creature\\Test\\Test.m2");
    BOOST_TEST(lacking["missing"] == mpq::json::array({ "Creature\\Test\\Test0004-00.anim" }));
    const mpq::json whole = ProbeInArchive({ { "Creature\\Test\\Test.m2", split.model }, { "Creature\\Test\\Test0004-00.anim", split.anims.front().bytes } }, "Creature\\Test\\Test.m2");
    BOOST_TEST(whole["missing"].empty());
}

BOOST_AUTO_TEST_CASE(a_skin_tells_its_geometry)
{
    std::vector<uint8_t> skin = Zeros(0x130);
    std::memcpy(skin.data(), "SKIN", 4);
    const auto array = [&](size_t field, uint32_t count) {
        Put(skin, field, count);
        Put<uint32_t>(skin, field + 4, 0x30);
    };
    array(0x04, 4);
    array(0x0C, 6);
    array(0x1C, 1);
    array(0x24, 2);
    Put<uint32_t>(skin, 0x2C, 21);
    const mpq::json probed = mpq::ProbeFile("Creature\\Test\\Test00.skin", skin);
    BOOST_TEST(probed["format"].get<std::string>() == "SKIN");
    BOOST_TEST(probed["vertices"].get<uint32_t>() == 4u);
    BOOST_TEST(probed["triangles"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["submeshes"].get<uint32_t>() == 1u);
    BOOST_TEST(probed["batches"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["max_bones"].get<uint32_t>() == 21u);

    array(0x24, 100);
    BOOST_TEST(ErrorOf([&] { mpq::ProbeFile("a.skin", skin); }) == "a.skin: the array at 0x24 points past the end of the file");
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.skin", Zeros(0x30)); }) == "a.skin: not an M2 skin");
}

BOOST_AUTO_TEST_CASE(a_wmo_root_names_its_textures_placed_doodad_models_and_skybox)
{
    const std::vector<uint8_t> sky = NameTable({ "Sky\\Dome.mdx" });
    const mpq::json probed = mpq::ProbeFile("World\\wmo\\Hall.wmo", WmoRoot(0, sky));
    BOOST_TEST(probed["format"].get<std::string>() == "WMO v17");
    BOOST_TEST(probed["wmo_id"].get<uint32_t>() == 61u);
    BOOST_TEST(probed["flags"].get<uint32_t>() == 9u);
    BOOST_TEST(probed["groups"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["materials"].get<uint32_t>() == 3u);
    BOOST_TEST(probed["portals"].get<uint32_t>() == 0u);
    BOOST_TEST(probed["lights"].get<uint32_t>() == 1u);
    BOOST_TEST(probed["doodads"].get<uint32_t>() == 5u);
    BOOST_TEST(probed["doodad_sets"] == mpq::json::array({ "Set_Default", "Set_Party" }));
    BOOST_TEST(probed["skybox"].get<std::string>() == "Sky\\Dome.mdx");
    BOOST_TEST(probed["textures"] == mpq::json::array({ "Hall\\A.blp", "Hall\\B.blp" }));
    BOOST_TEST(probed["doodad_models"] == mpq::json::array({ "Props\\Lamp.mdx", "Props\\Chair.mdl" }));

    const auto missingWith = [](const std::vector<uint8_t>& root) {
        return ProbeInArchive({ { "World\\wmo\\Hall.wmo", root }, { "World\\wmo\\Hall_000.wmo", Zeros(4) }, { "Hall\\A.blp", Zeros(4) }, { "Props\\Lamp.m2", Zeros(4) } },
                              "World\\wmo\\Hall.wmo")["missing"];
    };
    BOOST_TEST(missingWith(WmoRoot(0, sky)) == mpq::json::array({ "World\\wmo\\Hall_001.wmo", "Hall\\B.blp", "Props\\Chair.m2" }));
    BOOST_TEST(missingWith(WmoRoot(kShowsSkybox, sky)) == mpq::json::array({ "World\\wmo\\Hall_001.wmo", "Hall\\B.blp", "Props\\Chair.m2", "Sky\\Dome.m2" }));
    BOOST_TEST(mpq::ProbeFile("World\\wmo\\Hall.wmo", WmoRoot(kShowsSkybox, NameTable({ "", "Sky\\Dome.mdx" })))["skybox"].is_null());
}

BOOST_AUTO_TEST_CASE(a_wmo_root_without_optional_chunks_names_nothing)
{
    const std::vector<uint8_t> bare = Chunked({ { "MVER", Words({ 17 }) }, { "MOHD", Zeros(0x40) } });
    const mpq::json probed = mpq::ProbeFile("a.wmo", bare);
    BOOST_TEST(probed["groups"].get<uint32_t>() == 0u);
    BOOST_TEST(probed["doodad_sets"].empty());
    BOOST_TEST(probed["skybox"].is_null());
    BOOST_TEST(probed["textures"].empty());
    BOOST_TEST(probed["doodad_models"].empty());
    BOOST_TEST(!ProbeInArchive({ { "a.wmo", bare } }, "a.wmo").contains("missing"));

    std::vector<uint8_t> farDoodad = Zeros(0x28);
    Put<uint32_t>(farDoodad, 0, 0x99);
    BOOST_TEST(ErrorOf([&] { mpq::ProbeFile("a.wmo", Chunked({ { "MVER", Words({ 17 }) }, { "MOHD", Zeros(0x40) }, { "MODN", NameTable({ "A.mdx" }) }, { "MODD", farDoodad } })); }) ==
               "a.wmo: name offset 0x99 is past a name table of 6 bytes");
}

BOOST_AUTO_TEST_CASE(a_wmo_group_tells_its_geometry)
{
    std::vector<uint8_t> group = Zeros(0x44);
    Put<uint32_t>(group, 0x08, 0x2841);
    Put<uint32_t>(group, 0x38, 1234);
    const std::vector<uint8_t> parts = Chunked({ { "MOVT", Zeros(4 * 12) }, { "MOVI", Zeros(2 * 6) }, { "MOBA", Zeros(0x18) }, { "MODR", Zeros(3 * 2) }, { "MLIQ", Zeros(0x1E) } });
    group.insert(group.end(), parts.begin(), parts.end());
    const std::vector<uint8_t> file = Chunked({ { "MVER", Words({ 17 }) }, { "MOGP", group } });
    const mpq::json probed = mpq::ProbeFile("World\\wmo\\Hall_000.wmo", file);
    BOOST_TEST(probed["format"].get<std::string>() == "WMO v17 group");
    BOOST_TEST(probed["flags"].get<uint32_t>() == 0x2841u);
    BOOST_TEST(probed["group_id"].get<uint32_t>() == 1234u);
    BOOST_TEST(probed["vertices"].get<uint32_t>() == 4u);
    BOOST_TEST(probed["triangles"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["batches"].get<uint32_t>() == 1u);
    BOOST_TEST(probed["doodad_refs"].get<uint32_t>() == 3u);
    BOOST_TEST(probed["light_refs"].get<uint32_t>() == 0u);
    BOOST_TEST(probed["liquid"].get<bool>());
    BOOST_TEST(!ProbeInArchive({ { "World\\wmo\\Hall_000.wmo", file } }, "World\\wmo\\Hall_000.wmo").contains("missing"));

    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.wmo", Chunked({ { "MVER", Words({ 17 }) }, { "MOGP", Zeros(8) } })); }) == "a.wmo: the MOGP header is cut short");
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.wmo", Chunked({ { "MVER", Words({ 16 }) }, { "MOHD", Zeros(0x40) } })); }) == "a.wmo: version 16, the client loads only 17");
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.wmo", Chunked({ { "MVER", Words({ 17 }) } })); }) == "a.wmo: no MOHD chunk");
}

BOOST_AUTO_TEST_CASE(an_adt_names_its_textures_models_and_wmos)
{
    std::vector<uint8_t> header = Zeros(64);
    Put<uint32_t>(header, 0, 1);
    const auto adtWith = [&](const test::ChunkList& textureFlags) {
        test::ChunkList chunks = { { "MVER", Words({ 18 }) },
                                   { "MHDR", header },
                                   { "MTEX", NameTable({ "Tileset\\A.blp", "Tileset\\B.blp" }) },
                                   { "MMDX", NameTable({ "World\\Tree.mdx" }) },
                                   { "MWMO", NameTable({ "World\\wmo\\Keep.wmo" }) },
                                   { "MDDF", Zeros(2 * 0x24) },
                                   { "MODF", Zeros(0x40) },
                                   { "MH2O", Zeros(4) } };
        chunks.insert(chunks.end(), textureFlags.begin(), textureFlags.end());
        chunks.insert(chunks.end(), { { "MCNK", Zeros(8) }, { "MCNK", Zeros(8) } });
        return Chunked(chunks);
    };
    const std::vector<uint8_t> adt = adtWith({ { "MTXF", Words({ 1, 0 }) } });
    const mpq::json probed = mpq::ProbeFile("World\\Maps\\Test\\Test_32_48.adt", adt);
    BOOST_TEST(probed["format"].get<std::string>() == "ADT v18");
    BOOST_TEST(probed["flags"].get<uint32_t>() == 1u);
    BOOST_TEST(probed["chunks"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["water"].get<bool>());
    BOOST_TEST(probed["textures"] == mpq::json::array({ "Tileset\\A.blp", "Tileset\\B.blp" }));
    BOOST_TEST(probed["models"] == mpq::json::array({ "World\\Tree.mdx" }));
    BOOST_TEST(probed["model_placements"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["wmos"] == mpq::json::array({ "World\\wmo\\Keep.wmo" }));
    BOOST_TEST(probed["wmo_placements"].get<uint32_t>() == 1u);

    const mpq::json inArchive = ProbeInArchive({ { "World\\Maps\\Test\\Test_32_48.adt", adt }, { "Tileset\\B.blp", Zeros(4) } }, "World\\Maps\\Test\\Test_32_48.adt");
    BOOST_TEST(inArchive["missing"] == mpq::json::array({ "Tileset\\A.blp", "Tileset\\B_s.blp", "World\\Tree.m2", "World\\wmo\\Keep.wmo" }));
    const std::vector<uint8_t> noFlags = adtWith({});
    BOOST_TEST(ProbeInArchive({ { "a.adt", noFlags } }, "a.adt")["missing"] ==
               mpq::json::array({ "Tileset\\A.blp", "Tileset\\A_s.blp", "Tileset\\B.blp", "Tileset\\B_s.blp", "World\\Tree.m2", "World\\wmo\\Keep.wmo" }));

    BOOST_TEST(ErrorOf([&] { mpq::ProbeFile("a.adt", adtWith({ { "MTXF", Words({ 1 }) } })); }) == "a.adt: MTXF has flags for 1 of 2 textures");
    std::vector<uint8_t> cut = adt;
    cut.pop_back();
    BOOST_TEST(ErrorOf([&] { mpq::ProbeFile("a.adt", cut); }) == "a.adt: chunk MCNK points past the end of the file");
    std::vector<uint8_t> longer = adt;
    longer.insert(longer.end(), 3, 0);
    BOOST_TEST(ErrorOf([&] { mpq::ProbeFile("a.adt", longer); }) == "a.adt: 3 bytes after the last chunk");
    std::vector<uint8_t> unreadable = Chunked({ { "MVER", Words({ 18 }) } });
    const std::vector<uint8_t> oddChunk = Words({ 0x01020304, 0xFF });
    unreadable.insert(unreadable.end(), oddChunk.begin(), oddChunk.end());
    BOOST_TEST(ErrorOf([&] { mpq::ProbeFile("a.adt", unreadable); }) == "a.adt: chunk 0x01020304 points past the end of the file");
}

BOOST_AUTO_TEST_CASE(a_wdt_counts_its_tiles_and_names_their_adts_by_column_then_row)
{
    const mpq::json probed = mpq::ProbeFile("World\\Maps\\Test\\Test.wdt", Wdt({}));
    BOOST_TEST(probed["format"].get<std::string>() == "WDT v18");
    BOOST_TEST(probed["flags"].get<uint32_t>() == 6u);
    BOOST_TEST(probed["tiles"].get<uint32_t>() == 2u);
    BOOST_TEST(probed["wmo"].is_null());

    const mpq::json inArchive = ProbeInArchive({ { "World\\Maps\\Test\\Test.wdt", Wdt({}) }, { "World\\Maps\\Test\\Test_32_48.adt", Zeros(4) } }, "World\\Maps\\Test\\Test.wdt");
    BOOST_TEST(inArchive["missing"] == mpq::json::array({ "World\\Maps\\Test\\Test_33_48.adt" }));

    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.wdt", Chunked({ { "MPHD", Zeros(32) } })); }) == "a.wdt: no MVER chunk at the start");
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.wdt", Chunked({ { "MVER", Words({ 18 }) }, { "MPHD", Zeros(32) } })); }) == "a.wdt: no MAIN chunk");
}

BOOST_AUTO_TEST_CASE(a_wdt_of_one_wmo_names_it)
{
    const std::vector<uint8_t> wdt = Wdt({ "World\\wmo\\Dungeon\\Hall.wmo" });
    BOOST_TEST(mpq::ProbeFile("World\\Maps\\Test\\Test.wdt", wdt)["wmo"].get<std::string>() == "World\\wmo\\Dungeon\\Hall.wmo");
    const mpq::json inArchive =
        ProbeInArchive({ { "World\\Maps\\Test\\Test.wdt", wdt }, { "World\\Maps\\Test\\Test_32_48.adt", Zeros(4) }, { "World\\Maps\\Test\\Test_33_48.adt", Zeros(4) } },
                       "World\\Maps\\Test\\Test.wdt");
    BOOST_TEST(inArchive["missing"] == mpq::json::array({ "World\\wmo\\Dungeon\\Hall.wmo" }));
}

BOOST_AUTO_TEST_CASE(a_wdl_counts_its_tiles_and_names_the_wmos_it_places)
{
    const mpq::json probed = mpq::ProbeFile("World\\Maps\\Test\\Test.wdl", Wdl());
    BOOST_TEST(probed["format"].get<std::string>() == "WDL v18");
    BOOST_TEST(probed["tiles"].get<uint32_t>() == 1u);
    BOOST_TEST(probed["wmos"] == mpq::json::array({ "World\\wmo\\Tower.wmo" }));

    std::vector<uint8_t> farPlacement = Zeros(0x40);
    Put<uint32_t>(farPlacement, 0, 5);
    BOOST_TEST(ErrorOf([&] {
                   mpq::ProbeFile("a.wdl", Chunked({ { "MVER", Words({ 18 }) }, { "MWMO", NameTable({ "A.wmo" }) }, { "MWID", Words({ 0 }) }, { "MODF", farPlacement }, { "MAOF", Zeros(64 * 64 * 4) } }));
               }) == "a.wdl: MODF names id 5, MWID has 1");
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.wdl", Chunked({ { "MVER", Words({ 18 }) } })); }) == "a.wdl: no MAOF chunk");
}

BOOST_AUTO_TEST_CASE(a_patch_supplies_what_its_base_misses)
{
    test::TempFolder folder;
    const std::filesystem::path base = folder / "base.mpq", patch = folder / "patch.mpq";
    test::WriteArchiveFile(base, { { "World\\Maps\\Test\\Test.wdl", Wdl() } });
    test::WriteArchiveFile(patch, { { "world/wmo/TOWER.WMO", Zeros(4) } });
    BOOST_TEST(ProbeInView({ base }, "World\\Maps\\Test\\Test.wdl", Wdl())["missing"] == mpq::json::array({ "World\\wmo\\Tower.wmo" }));
    mpq::ArchiveSource patched{ base };
    patched.patches = { patch };
    BOOST_TEST(ProbeInView(patched, "World\\Maps\\Test\\Test.wdl", Wdl())["missing"] == mpq::json::array());
}

BOOST_AUTO_TEST_CASE(a_file_that_names_no_other_has_no_missing)
{
    BOOST_TEST(!ProbeInArchive({ { "a.png", Png(4, 4) } }, "a.png").contains("missing"));
    BOOST_TEST(!ProbeInArchive({ { "a.wav", Wav16(1, Tone(10, 1)) } }, "a.wav").contains("missing"));
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.wav", Zeros(8)); }).starts_with("a.wav: "));
}

BOOST_AUTO_TEST_CASE(a_dbc_tells_its_header_and_its_struct)
{
    const mpq::DbcSchema& schema = *mpq::AllSchemas(mpq::ClientRelease::Wotlk).front();
    const std::vector<uint8_t> dbc = SampleDbc(schema);
    const mpq::json known = mpq::ProbeFile(fmt::format("DBFilesClient\\{}.dbc", schema.table), dbc);
    BOOST_TEST(known["format"].get<std::string>() == "WDBC");
    BOOST_TEST(known["records"].get<uint32_t>() == 2u);
    BOOST_TEST(known["fields"].get<uint32_t>() == Get<uint32_t>(dbc, 8));
    BOOST_TEST(known["record_size"].get<uint32_t>() == Get<uint32_t>(dbc, 12));
    BOOST_TEST(known["string_size"].get<uint32_t>() == Get<uint32_t>(dbc, 16));
    BOOST_TEST(known["struct"].get<std::string>() == schema.structName);

    BOOST_TEST(mpq::ProbeFile("NoSuchTable.dbc", dbc)["struct"].is_null());
    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("a.dbc", std::vector<uint8_t>(8, 0)); }) == "a.dbc: not a WDBC or WDB2 file");
}

BOOST_AUTO_TEST_CASE(another_extension_is_refused)
{
    BOOST_TEST(ErrorOf<std::invalid_argument>([] { mpq::ProbeFile("a.txt", std::vector<uint8_t>(8, 0)); }) == "probe reads blp png tga wav mp3 m2 skin wmo adt wdt wdl dbc db2, not a.txt");
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    mpq::json Convert(const std::filesystem::path& input, const std::filesystem::path& output, std::vector<std::string> options)
    {
        mpq::CommandLineOptions reader("convert", options);
        return mpq::ConvertFile(input, output, reader, test::NoProgress);
    }
}

BOOST_AUTO_TEST_SUITE(file_conversion)

BOOST_AUTO_TEST_CASE(the_output_is_written_and_listed)
{
    test::TempFolder folder;
    const std::filesystem::path png = folder / "a.png", blp = folder / "a.blp";
    test::WriteDisk(png, Png(16, 16));
    const mpq::json report = Convert(png, blp, { "--codec", "dxt5" });
    BOOST_REQUIRE(report["written"].size() == 1u);
    BOOST_TEST(report["written"][0]["path"].get<std::string>() == mpq::PathToUtf8(blp));
    BOOST_TEST(report["written"][0]["bytes"].get<uint64_t>() == std::filesystem::file_size(blp));
    BOOST_TEST(mpq::ProbeFile("a.blp", test::ReadDisk(blp))["format"].get<std::string>() == "BLP2 DXT5");
}

BOOST_AUTO_TEST_CASE(an_existing_output_is_replaced_only_when_told)
{
    test::TempFolder folder;
    const std::filesystem::path png = folder / "a.png", blp = folder / "a.blp";
    test::WriteDisk(png, Png(16, 16));
    test::WriteText(blp, "old");
    BOOST_TEST(ErrorOf([&] { Convert(png, blp, { "--codec", "dxt1" }); }) == fmt::format("{} already exists", mpq::PathToUtf8(blp)));
    BOOST_TEST(test::ReadDisk(blp) == test::TextBytes("old"), boost::test_tools::per_element());
    Convert(png, blp, { "--codec", "dxt1", "--replace" });
    BOOST_TEST(mpq::ProbeFile("a.blp", test::ReadDisk(blp))["format"].get<std::string>() == "BLP2 DXT1");
}

BOOST_AUTO_TEST_CASE(options_and_extensions_that_do_not_fit_are_refused)
{
    test::TempFolder folder;
    const std::filesystem::path png = folder / "a.png", blp = folder / "a.blp";
    test::WriteDisk(png, Png(16, 16));
    BOOST_TEST(ErrorOf<std::invalid_argument>([&] { Convert(png, blp, { "--codec", "dxt5", "--x" }); }) == "convert: unexpected option --x");
    BOOST_TEST(ErrorOf<std::invalid_argument>([&] { Convert(png, blp, {}); }) == "--codec is missing");
    BOOST_TEST(ErrorOf<std::invalid_argument>([&] { Convert(png, folder / "a.x", {}); }) == "no conversion from .png to .x");
    BOOST_TEST(!std::filesystem::exists(blp));
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    float Slope(uint32_t row, uint32_t column)
    {
        return (float)row + 2.0f * column;
    }

    // A tile whose height at row R and column C of the 257 by 257 grid is R + 2C.
    std::vector<uint8_t> SlopedAdt(uint32_t chunks)
    {
        test::ChunkList list{ { "MVER", Words({ 18 }) }, { "MHDR", Zeros(64) } };
        for (uint32_t i = 0; i < chunks; ++i)
        {
            const uint32_t x = i % 16, y = i / 16;
            std::vector<uint8_t> body = Zeros(0x80);
            Put<uint32_t>(body, 0x04, x);
            Put<uint32_t>(body, 0x08, y);
            Put<uint32_t>(body, 0x14, 0x88);
            const float base = Slope(y * 16, x * 16);
            Put<float>(body, 0x70, base);
            std::vector<uint8_t> heights;
            for (uint32_t row = 0; row <= 16; ++row)
                for (uint32_t k = 0; k < (row % 2 ? 8u : 9u); ++k)
                    Put<float>(heights, heights.size(), Slope(y * 16 + row, x * 16 + (row % 2 ? 2 * k + 1 : 2 * k)) - base);
            const std::vector<uint8_t> mcvt = Chunked({ { "MCVT", heights } });
            body.insert(body.end(), mcvt.begin(), mcvt.end());
            list.push_back({ "MCNK", body });
        }
        return Chunked(list);
    }

    struct PngHeader
    {
        uint32_t width;
        uint32_t height;
        uint8_t depth;
        uint8_t color;
    };

    PngHeader ReadPngHeader(std::span<const uint8_t> png)
    {
        const auto big = [&](size_t at) { return (uint32_t)png[at] << 24 | (uint32_t)png[at + 1] << 16 | (uint32_t)png[at + 2] << 8 | png[at + 3]; };
        return { big(16), big(20), png[24], png[25] };
    }

    // One skin profile: a submesh of geoset `geoset` over the three vertices, drawn by a base batch and by a second layer.
    std::vector<uint8_t> TriangleSkin(uint16_t geoset)
    {
        std::vector<uint8_t> skin(0x30, 0);
        Put<uint32_t>(skin, 0, 0x4E494B53);
        const auto array = [&](uint32_t field, uint32_t count, const std::vector<uint8_t>& data) {
            Put<uint32_t>(skin, field, count);
            Put<uint32_t>(skin, field + 4, (uint32_t)skin.size());
            skin.insert(skin.end(), data.begin(), data.end());
        };
        std::vector<uint8_t> indices;
        for (uint16_t i : { 0, 1, 2 })
            Put<uint16_t>(indices, indices.size(), i);
        array(0x04, 3, indices);
        array(0x0C, 3, indices);
        std::vector<uint8_t> submesh = Zeros(0x30);
        Put<uint16_t>(submesh, 0, geoset);
        Put<uint16_t>(submesh, 6, 3);
        Put<uint16_t>(submesh, 0x0A, 3);
        array(0x1C, 1, submesh);
        std::vector<uint8_t> batches = Zeros(2 * 0x18);
        Put<uint16_t>(batches, 0x18 + 0x0C, 1);
        array(0x24, 2, batches);
        return skin;
    }

    // A WMO root of two groups, one material on Hall\A.blp, and a doodad set 0 that places Props\Chair.mdx at (1, 2, 3) twice its size.
    std::vector<uint8_t> HallRoot()
    {
        std::vector<uint8_t> material = Zeros(0x40);
        Put<uint32_t>(material, 0, 0x04 | 0x40);
        Put<uint32_t>(material, 8, 1);
        std::vector<uint8_t> sets = Zeros(0x20);
        Put<uint32_t>(sets, 0x18, 1);
        std::vector<uint8_t> doodad = Zeros(0x28);
        for (size_t axis = 0; axis < 3; ++axis)
            Put<float>(doodad, 4 + axis * 4, (float)axis + 1);
        Put<float>(doodad, 0x1C, 1.0f);
        Put<float>(doodad, 0x20, 2.0f);
        return Chunked({ { "MVER", Words({ 17 }) },
                         { "MOHD", Zeros(0x40) },
                         { "MOTX", NameTable({ "Hall\\A.blp" }) },
                         { "MOMT", material },
                         { "MOGI", Zeros(2 * 0x20) },
                         { "MODS", sets },
                         { "MODN", NameTable({ "Props\\Chair.mdx" }) },
                         { "MODD", doodad } });
    }

    std::vector<uint8_t> HallGroup()
    {
        std::vector<uint8_t> indices, positions, normals, uvs;
        for (uint16_t i : { 0, 1, 2 })
            Put<uint16_t>(indices, indices.size(), i);
        for (float value : { 0.0f, 0.0f, 0.0f, 4.0f, 0.0f, 0.0f, 0.0f, 4.0f, 0.0f })
            Put<float>(positions, positions.size(), value);
        for (int i = 0; i < 3; ++i)
            for (float value : { 0.0f, 0.0f, 1.0f })
                Put<float>(normals, normals.size(), value);
        for (float value : { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f })
            Put<float>(uvs, uvs.size(), value);
        std::vector<uint8_t> batch = Zeros(0x18);
        Put<uint16_t>(batch, 0x10, 3);
        Put<uint16_t>(batch, 0x14, 2);
        std::vector<uint8_t> group = Zeros(0x44);
        const std::vector<uint8_t> parts = Chunked({ { "MOPY", Zeros(2) }, { "MOVI", indices }, { "MOVT", positions }, { "MONR", normals }, { "MOTV", uvs }, { "MOBA", batch } });
        group.insert(group.end(), parts.begin(), parts.end());
        return Chunked({ { "MVER", Words({ 17 }) }, { "MOGP", group } });
    }

    mpq::json ConvertInArchive(const test::DiskTree& files, const std::string& name, const std::filesystem::path& output, std::vector<std::string> options)
    {
        test::TempFolder folder;
        const std::filesystem::path path = folder / "export.mpq";
        test::WriteArchiveFile(path, files);
        mpq::GameFileSystem view;
        view.OpenArchive({ path });
        mpq::CommandLineOptions reader("convert", options);
        return mpq::ConvertClientFile(view, name, output, reader, test::NoProgress);
    }

    mpq::json GlbJson(std::span<const uint8_t> glb)
    {
        const uint32_t length = Get<uint32_t>(glb, 12);
        return mpq::json::parse(std::string((const char*)glb.data() + 20, length));
    }

    std::vector<std::string> Strings(const mpq::json& list)
    {
        std::vector<std::string> out;
        for (const mpq::json& item : list)
            out.push_back(item.get<std::string>());
        return out;
    }

    // Silent MPEG-1 layer III frames, mono at 44100 Hz and 128 kbit/s: 417 bytes each with no side information.
    std::vector<uint8_t> SilentMp3(uint32_t frames)
    {
        std::vector<uint8_t> out;
        for (uint32_t i = 0; i < frames; ++i)
        {
            std::vector<uint8_t> frame(417, 0);
            frame[0] = 0xFF;
            frame[1] = 0xFB;
            frame[2] = 0x90;
            frame[3] = 0xC0;
            out.insert(out.end(), frame.begin(), frame.end());
        }
        return out;
    }
}

BOOST_AUTO_TEST_SUITE(client_exports)

BOOST_AUTO_TEST_CASE(tile_heights_take_the_points_between_outer_heights_from_their_edge)
{
    const std::vector<float> heights = mpq::ReadTileHeights(SlopedAdt(256));
    BOOST_REQUIRE(heights.size() == 257u * 257u);
    size_t wrong = 0;
    for (uint32_t row = 0; row < 257; ++row)
        for (uint32_t column = 0; column < 257; ++column)
            wrong += heights[row * 257 + column] != Slope(row, column);
    BOOST_TEST(wrong == 0u);

    BOOST_TEST(ErrorOf([] { mpq::ReadTileHeights(SlopedAdt(255)); }) == "255 of the 256 MCNK chunks of a tile");
    std::vector<uint8_t> moved = SlopedAdt(256);
    Put<uint32_t>(moved, 8 + 4 + 8 + 64 + 8 + 0x14, 0x84);
    BOOST_TEST(ErrorOf([&] { mpq::ReadTileHeights(moved); }) == "MCNK 0, 0 has no MCVT at 0x84");
}

BOOST_AUTO_TEST_CASE(a_tile_becomes_a_16_bit_grey_picture_with_its_range_in_the_report)
{
    test::TempFolder folder;
    const std::filesystem::path adt = folder / "Map_32_48.adt", png = folder / "heights.png";
    test::WriteDisk(adt, SlopedAdt(256));
    const mpq::json report = Convert(adt, png, {});
    BOOST_TEST(report["lowest"].get<double>() == 0.0);
    BOOST_TEST(report["highest"].get<double>() == 768.0);
    const PngHeader header = ReadPngHeader(test::ReadDisk(png));
    BOOST_TEST(header.width == 257u);
    BOOST_TEST(header.height == 257u);
    BOOST_TEST(header.depth == 16);
    BOOST_TEST(header.color == 0);
}

BOOST_AUTO_TEST_CASE(a_map_minimap_names_its_tiles_as_the_client_reads_md5translate)
{
    test::TempFolder folder;
    const std::vector<uint8_t> tile = PaletteBlp(8, 0, 0, Opaque);
    test::DiskTree files{ { "World\\Maps\\Test\\Test.wdt", Wdt({}) },
                          { "Textures\\Minimap\\abc.blp", tile },
                          { "Textures\\Minimap\\md5translate.trs", test::TextBytes("dir: Test\tdef.blp\r\ntest\\MAP32_48.blp\tabc.blp\r\nTest\\map33_48.blp\tdef.blp") } };
    const std::filesystem::path png = folder / "map.png";
    mpq::json report = ConvertInArchive(files, "World\\Maps\\Test\\Test.wdt", png, { "--tile-size", "4" });
    BOOST_TEST(report["tiles"].get<int>() == 2);
    BOOST_TEST(Strings(report["missing"]) == std::vector<std::string>{ "Test\\map33_48.blp" }, boost::test_tools::per_element());
    PngHeader header = ReadPngHeader(test::ReadDisk(png));
    BOOST_TEST(header.width == 8u);
    BOOST_TEST(header.height == 4u);

    files["Textures\\Minimap\\md5translate.trs"] = test::TextBytes("Test\\map32_48.blp\tabc.blp\r\nTest\\map33_48.blp\tdef.blp\r\n");
    report = ConvertInArchive(files, "World\\Maps\\Test\\Test.wdt", png, { "--replace" });
    BOOST_TEST(Strings(report["missing"]) == std::vector<std::string>{ "Textures\\Minimap\\def.blp" }, boost::test_tools::per_element());
    header = ReadPngHeader(test::ReadDisk(png));
    BOOST_TEST(header.width == 512u);
    BOOST_TEST(header.height == 256u);

    BOOST_TEST(ErrorOf<std::invalid_argument>([&] { ConvertInArchive(files, "World\\Maps\\Test\\Test.wdt", folder / "zero.png", { "--tile-size", "0" }); }) == "--tile-size takes 1 to 256");
    const std::filesystem::path wdt = folder / "Test.wdt";
    test::WriteDisk(wdt, Wdt({}));
    BOOST_TEST(ErrorOf([&] { Convert(wdt, folder / "disk.png", {}); }) == "no Textures\\Minimap\\md5translate.trs: a minimap converts from a client or archive");
}

BOOST_AUTO_TEST_CASE(a_model_becomes_a_scene_of_its_geosets_with_the_textures_it_names)
{
    test::TempFolder folder;
    const std::vector<uint8_t> model = ModelBuilder().Texture(0, "Creature\\Test\\Skin.blp").Triangle().Bytes({}, 0);
    const test::DiskTree files{ { "Creature\\Test\\Test.m2", model }, { "Creature\\Test\\Test00.skin", TriangleSkin(5) }, { "Creature\\Test\\Skin.blp", PaletteBlp(4, 0, 0, Opaque) } };
    const std::filesystem::path glb = folder / "test.glb";
    const mpq::json report = ConvertInArchive(files, "Creature\\Test\\Test.m2", glb, {});
    BOOST_TEST(report["meshes"].get<int>() == 1);
    BOOST_TEST(report["textures"].get<int>() == 1);
    BOOST_TEST(report["missing"].empty());

    const mpq::json gltf = GlbJson(test::ReadDisk(glb));
    BOOST_REQUIRE(gltf["meshes"].size() == 1u);
    BOOST_TEST(gltf["meshes"][0]["primitives"].size() == 1u);
    BOOST_TEST(gltf["materials"][0]["alphaMode"].get<std::string>() == "MASK");
    BOOST_TEST(gltf["materials"][0]["doubleSided"].get<bool>());
    BOOST_TEST(gltf["images"][0]["mimeType"].get<std::string>() == "image/png");
    const mpq::json& root = gltf["nodes"][gltf["scenes"][0]["nodes"][0].get<int>()];
    BOOST_TEST(root["name"].get<std::string>() == "Test");
    BOOST_TEST(gltf["nodes"][root["children"][0].get<int>()]["name"].get<std::string>() == "geoset 5");
    const mpq::json& positions = gltf["accessors"][gltf["meshes"][0]["primitives"][0]["attributes"]["POSITION"].get<int>()];
    BOOST_TEST(positions["count"].get<int>() == 3);
    BOOST_TEST(positions["min"] == mpq::json::array({ 0.0, 0.0, -2.0 }));
    BOOST_TEST(positions["max"] == mpq::json::array({ 1.0, 3.0, 0.0 }));

    test::WriteDisk(folder / "Test.m2", model);
    test::WriteDisk(folder / "Test00.skin", TriangleSkin(5));
    const mpq::json onDisk = Convert(folder / "Test.m2", folder / "disk.glb", {});
    BOOST_TEST(Strings(onDisk["missing"]) == std::vector<std::string>{ "Creature\\Test\\Skin.blp" }, boost::test_tools::per_element());
    std::filesystem::remove(folder / "Test00.skin");
    BOOST_TEST(ErrorOf([&] { Convert(folder / "Test.m2", folder / "none.glb", {}); }) == fmt::format("no {}: a model is drawn by its skin", mpq::PathToUtf8(folder / "Test00.skin")));
}

BOOST_AUTO_TEST_CASE(a_wmo_becomes_a_scene_of_its_groups_and_the_doodads_of_set_0)
{
    test::TempFolder folder;
    const test::DiskTree files{ { "World\\wmo\\Test\\Hall.wmo", HallRoot() },
                                { "World\\wmo\\Test\\Hall_000.wmo", HallGroup() },
                                { "Props\\Chair.m2", ModelBuilder().Texture(0, "Hall\\A.blp").Triangle().Bytes({}, 0) },
                                { "Props\\Chair00.skin", TriangleSkin(0) },
                                { "Hall\\A.blp", PaletteBlp(4, 0, 0, Opaque) } };
    const std::filesystem::path glb = folder / "hall.glb";
    const mpq::json report = ConvertInArchive(files, "World\\wmo\\Test\\Hall.wmo", glb, {});
    BOOST_TEST(report["meshes"].get<int>() == 2);
    BOOST_TEST(report["textures"].get<int>() == 1);
    BOOST_TEST(Strings(report["missing"]) == std::vector<std::string>{ "World\\wmo\\Test\\Hall_001.wmo" }, boost::test_tools::per_element());

    const mpq::json gltf = GlbJson(test::ReadDisk(glb));
    const mpq::json& root = gltf["nodes"][gltf["scenes"][0]["nodes"][0].get<int>()];
    BOOST_TEST(root["name"].get<std::string>() == "Hall");
    BOOST_REQUIRE(root["children"].size() == 2u);
    BOOST_TEST(gltf["nodes"][root["children"][0].get<int>()]["name"].get<std::string>() == "group 0");
    const mpq::json& chair = gltf["nodes"][root["children"][1].get<int>()];
    BOOST_TEST(chair["name"].get<std::string>() == "Chair");
    BOOST_TEST(chair["translation"] == mpq::json::array({ 1.0, 3.0, -2.0 }));
    BOOST_TEST(chair["scale"] == mpq::json::array({ 2.0, 2.0, 2.0 }));
    const mpq::json& hallMaterial = gltf["materials"][0];
    BOOST_TEST(hallMaterial["alphaMode"].get<std::string>() == "MASK");
    BOOST_TEST(hallMaterial["doubleSided"].get<bool>());
    const int sampler = gltf["textures"][hallMaterial["pbrMetallicRoughness"]["baseColorTexture"]["index"].get<int>()]["sampler"].get<int>();
    BOOST_TEST(gltf["samplers"][sampler]["wrapS"].get<int>() == 33071);
    BOOST_TEST(gltf["samplers"][sampler]["wrapT"].get<int>() == 10497);

    BOOST_TEST(ErrorOf([&] { ConvertInArchive(files, "World\\wmo\\Test\\Hall_000.wmo", folder / "group.glb", {}); }) == "a WMO group, not its root");
}

BOOST_AUTO_TEST_CASE(an_mp3_has_facts_and_decodes_into_a_wav)
{
    const std::vector<uint8_t> mp3 = SilentMp3(12);
    const mpq::json facts = mpq::ProbeFile("a.mp3", mp3);
    BOOST_TEST(facts["format"].get<std::string>() == "MP3");
    BOOST_TEST(facts["channels"].get<int>() == 1);
    BOOST_TEST(facts["rate"].get<int>() == 44100);
    BOOST_TEST(facts["bitrate"].get<int>() == 128);
    const uint32_t frames = facts["frames"].get<uint32_t>();
    BOOST_TEST(frames % 1152 == 0u);
    BOOST_TEST(frames >= 1152u * 10);

    test::TempFolder folder;
    test::WriteDisk(folder / "a.mp3", mp3);
    Convert(folder / "a.mp3", folder / "a.wav", { "--codec", "pcm" });
    const mpq::json wav = mpq::ProbeFile("a.wav", test::ReadDisk(folder / "a.wav"));
    BOOST_TEST(wav["frames"].get<uint32_t>() == frames);
    BOOST_TEST(wav["channels"].get<int>() == 1);

    BOOST_TEST(ErrorOf([] { mpq::ProbeFile("b.mp3", std::vector<uint8_t>(2000, 0)); }) == "b.mp3: no MPEG audio frame");
}

BOOST_AUTO_TEST_SUITE_END()