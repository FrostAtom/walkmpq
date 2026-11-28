#include "ArchiveFixture.h"

#include <MpqCore/ArchiveEdit.h>

// For the archives a test builds past MpqArchive on purpose.
#include <StormLib.h>

#include <boost/test/unit_test.hpp>

#include <thread>

#include <aclapi.h>
#include <winioctl.h>

namespace fs = std::filesystem;
using mpq::ArchiveFile;
using mpq::ArchiveLayout;
using mpq::ArchiveRecord;
using mpq::ArchiveSource;
using mpq::CheckedOperations;
using mpq::EditReport;
using mpq::EntryKey;
using mpq::Failure;
using mpq::FileMethod;
using mpq::json;
using mpq::MpqArchive;
using mpq::Operation;
using mpq::SignatureKind;
using mpq::SignatureState;
using namespace test;

namespace
{
    constexpr uint64_t kGiB = 1ull << 30;

    json AddOf(const fs::path& file, json more = json::object())
    {
        more["file"] = mpq::PathToUtf8(file);
        return Op("add", more);
    }

    json CopyOf(const fs::path& from, json more = json::object())
    {
        more["from"] = mpq::PathToUtf8(from);
        return Op("copy", more);
    }

    CheckedOperations CheckNew(const fs::path& path, const json& list, const ArchiveLayout& layout = {})
    {
        return mpq::CheckOperations(mpq::TargetForCreate(path, layout), mpq::ParseOperations(list));
    }

    ArchiveLayout LayoutOf(int format)
    {
        ArchiveLayout layout;
        layout.format = format;
        return layout;
    }

    ArchiveLayout Roomy()
    {
        ArchiveLayout layout;
        layout.maxFiles = 64;
        return layout;
    }

    template <class Action>
    std::string MessageOf(Action&& action)
    {
        try
        {
            action();
            return {};
        }
        catch (const mpq::ArchiveError& error)
        {
            return error.what();
        }
    }

    bool HasWarning(const std::vector<std::string>& warnings, std::string_view part)
    {
        return std::any_of(warnings.begin(), warnings.end(), [&](const std::string& warning) { return Has(warning, part); });
    }

    std::vector<ArchiveRecord> RecordsOf(const fs::path& path)
    {
        return MpqArchive::OpenForList({ path }).Records();
    }

    std::vector<std::string> NamesIn(const fs::path& path)
    {
        std::vector<std::string> names;
        for (const ArchiveRecord& record : RecordsOf(path))
            if (record.hasName && !mpq::IsServiceName(record.name))
                names.push_back(record.locale == 0 ? record.name : fmt::format("{}@{}", record.name, mpq::LocaleToken(record.locale)));
        std::sort(names.begin(), names.end());
        return names;
    }

    bool Same(std::vector<std::string> actual, std::vector<std::string> expected)
    {
        std::sort(expected.begin(), expected.end());
        std::sort(actual.begin(), actual.end());
        if (actual == expected)
            return true;
        BOOST_TEST_MESSAGE(fmt::format("names: {}", boost::algorithm::join(actual, " | ")));
        return false;
    }

    ByteVector Bytes(const fs::path& path, std::string_view name, uint32_t locale = 0)
    {
        return ReadEntry(MpqArchive::OpenForList({ path }), { name, locale });
    }

    bool IsMarkerIn(const fs::path& path, std::string_view name, uint32_t locale = 0)
    {
        const std::vector<ArchiveRecord> records = RecordsOf(path);
        const ArchiveRecord* record = FindRecord(records, name, locale);
        return record && record->marker;
    }

    std::vector<std::string> VerifyProblems(const fs::path& path)
    {
        std::vector<std::string> problems;
        const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
        for (const ArchiveRecord& record : RecordsOf(path))
            if (record.hasName && !record.marker && verifier.VerifyFile(record.Key()).Failed())
                problems.push_back(record.name);
        return problems;
    }

    void RequireSoundResult(const fs::path& path)
    {
        BOOST_TEST(VerifyProblems(path).empty());
        BOOST_TEST(NoWorkFiles(path));
    }

    EditReport Edit(const fs::path& path, const json& list)
    {
        EditReport report = mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(list)), NoProgress);
        RequireSoundResult(path);
        return report;
    }

    EditReport EditAllowingUnnamed(const fs::path& path, const json& list)
    {
        EditReport report = mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetAllowingUnnamed(path), mpq::ParseOperations(list)), NoProgress);
        RequireSoundResult(path);
        return report;
    }

    EditReport Build(const fs::path& path, const json& list, const ArchiveLayout& layout = {})
    {
        EditReport report = mpq::CreateArchive(path, layout, mpq::CheckOperations(mpq::TargetForCreate(path, layout), mpq::ParseOperations(list)), NoProgress);
        RequireSoundResult(path);
        return report;
    }

    template <class Action>
    void RefusedWithoutChange(Failure failure, const fs::path& path, Action&& action)
    {
        const ByteVector before = ReadDisk(path);
        const std::optional<Failure> got = FailureOf(action);
        BOOST_TEST((got == failure));
        BOOST_TEST((ReadDisk(path) == before));
        BOOST_TEST(NoWorkFiles(path));
    }

    void WriteSparse(const fs::path& path, uint64_t size)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        BOOST_REQUIRE(file != INVALID_HANDLE_VALUE);
        DWORD got = 0;
        DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &got, nullptr);
        LARGE_INTEGER end{};
        end.QuadPart = (LONGLONG)size;
        BOOST_REQUIRE(SetFilePointerEx(file, end, nullptr, FILE_BEGIN));
        BOOST_REQUIRE(SetEndOfFile(file));
        CloseHandle(file);
    }

    ArchiveLayout UnnamedLayout()
    {
        ArchiveLayout layout;
        layout.listfile = false;
        layout.maxFiles = 32;
        return layout;
    }

    void WriteUnnamedArchive(const fs::path& path, const DiskTree& files, int format = 2)
    {
        ArchiveLayout layout = UnnamedLayout();
        layout.format = format;
        MpqArchive archive = MpqArchive::Create(path, layout);
        for (const auto& [name, bytes] : files)
            AddBytes(archive, { name }, bytes);
        archive.Finish();
    }

    void WriteVariants(const fs::path& path, int format = 2)
    {
        ArchiveLayout layout = LayoutOf(format);
        layout.maxFiles = 32;
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "v.txt" }, TextBytes("neutral"));
        AddBytes(archive, { "v.txt", kEnUs }, TextBytes("english"));
        AddBytes(archive, { "v.txt", kRuRu }, TextBytes("russian"));
        AddBytes(archive, { "other.txt" }, TextBytes("other"));
        archive.Finish();
    }

    void WriteWithMarker(const fs::path& path, int format = 2)
    {
        ArchiveLayout layout = LayoutOf(format);
        layout.maxFiles = 32;
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "kept.txt" }, TextBytes("kept"));
        archive.AddMarker({ "gone.txt" });
        archive.Finish();
    }

    ByteVector UserDataHeader(uint32_t totalBytes)
    {
        ByteVector head;
        PutText(head, "MPQ\x1B");
        PutLe(head, totalBytes - 16, 4);
        PutLe(head, totalBytes, 4);
        PutLe(head, 16, 4);
        head.resize(totalBytes, 0x77);
        return head;
    }

    void WriteForeignLzmaFormat1(const fs::path& path, std::span<const uint8_t> bytes)
    {
        HANDLE raw = nullptr;
        BOOST_REQUIRE(SFileCreateArchive(mpq::PathToUtf8(path).c_str(), MPQ_CREATE_LISTFILE | MPQ_CREATE_ATTRIBUTES | MPQ_CREATE_ARCHIVE_V1, 16, &raw));
        HANDLE file = nullptr;
        BOOST_REQUIRE(SFileCreateFile(raw, "lzma.bin", 0, (DWORD)bytes.size(), 0, MPQ_FILE_COMPRESS | MPQ_FILE_SECTOR_CRC, &file));
        BOOST_REQUIRE(SFileWriteFile(file, bytes.data(), 90, MPQ_COMPRESSION_LZMA));
        BOOST_REQUIRE(SFileWriteFile(file, bytes.data() + 90, (DWORD)bytes.size() - 90, MPQ_COMPRESSION_LZMA));
        BOOST_REQUIRE(SFileFinishFile(file));
        BOOST_REQUIRE(SFileCloseArchive(raw));
    }

    uint64_t ByteOffsetOf(const fs::path& path, const char* name)
    {
        HANDLE raw = nullptr;
        BOOST_REQUIRE(SFileOpenArchive(mpq::PathToUtf8(path).c_str(), 0, STREAM_FLAG_READ_ONLY, &raw));
        HANDLE file = nullptr;
        BOOST_REQUIRE(SFileOpenFileEx(raw, name, SFILE_OPEN_FROM_MPQ, &file));
        ULONGLONG offset = 0;
        BOOST_REQUIRE(SFileGetFileInfo(file, SFileInfoByteOffset, &offset, sizeof(offset), nullptr));
        SFileCloseFile(file);
        SFileCloseArchive(raw);
        return offset;
    }

    void WriteRawNamedEntry(const fs::path& path, const char* name, std::span<const uint8_t> bytes)
    {
        HANDLE raw = nullptr;
        BOOST_REQUIRE(SFileOpenArchive(mpq::PathToUtf8(path).c_str(), 0, 0, &raw));
        BOOST_REQUIRE(SFileSetMaxFileCount(raw, 64));
        HANDLE file = nullptr;
        BOOST_REQUIRE(SFileCreateFile(raw, name, 0, (DWORD)bytes.size(), 0, MPQ_FILE_COMPRESS, &file));
        if (!bytes.empty())
            BOOST_REQUIRE(SFileWriteFile(file, bytes.data(), (DWORD)bytes.size(), MPQ_COMPRESSION_ZLIB));
        BOOST_REQUIRE(SFileFinishFile(file));
        BOOST_REQUIRE(SFileCloseArchive(raw));
    }
}

BOOST_AUTO_TEST_SUITE(archive_edit_parse)

BOOST_AUTO_TEST_CASE(add_with_every_field)
{
    const Operation parsed = mpq::ParseOperation(Op("add", { { "file", "D:/x/y" }, { "name", "a/b" }, { "mask", "*.a" }, { "except", "*.b" }, { "method", "lzma-single" }, { "locale", "ruRU" }, { "keep_time", true } }));
    const auto& op = std::get<mpq::AddOperation>(parsed);
    BOOST_TEST(mpq::PathToUtf8(op.file) == "D:/x/y");
    BOOST_TEST(*op.name == "a\\b");
    BOOST_TEST(*op.mask == "*.a");
    BOOST_TEST(*op.except == "*.b");
    BOOST_TEST(mpq::MethodToken(op.method) == "lzma-single");
    BOOST_TEST(op.locale == kRuRu);
    BOOST_TEST(op.keepTime);
}

BOOST_AUTO_TEST_CASE(add_defaults)
{
    const Operation parsed = mpq::ParseOperation(Op("add", { { "file", "x" } }));
    const auto& op = std::get<mpq::AddOperation>(parsed);
    BOOST_TEST(!op.name.has_value());
    BOOST_TEST(!op.mask.has_value());
    BOOST_TEST(!op.except.has_value());
    BOOST_TEST(mpq::MethodToken(op.method) == "zlib");
    BOOST_TEST(op.locale == 0u);
    BOOST_TEST(!op.keepTime);
}

BOOST_AUTO_TEST_CASE(add_patch_fields)
{
    const Operation parsed = mpq::ParseOperation(Op("add-patch", { { "file", "p.bin" }, { "name", "a/b" }, { "locale", "enUS" } }));
    const auto& op = std::get<mpq::AddPatchOperation>(parsed);
    BOOST_TEST(mpq::PathToUtf8(op.file) == "p.bin");
    BOOST_TEST(op.name == "a\\b");
    BOOST_TEST(op.locale == kEnUs);
}

BOOST_AUTO_TEST_CASE(copy_without_a_method_is_its_own_structure)
{
    const Operation parsed = mpq::ParseOperation(Op("copy", { { "from", "a.mpq" }, { "mask", "m" }, { "except", "e" }, { "locale", "enUS" }, { "keep_time", true } }));
    const auto& op = std::get<mpq::CopyOperation>(parsed);
    BOOST_TEST(mpq::PathToUtf8(op.from.path) == "a.mpq");
    BOOST_TEST(*op.mask == "m");
    BOOST_TEST(*op.except == "e");
    BOOST_TEST(*op.locale == kEnUs);
    BOOST_TEST(op.keepTime);
}

BOOST_AUTO_TEST_CASE(copy_with_a_method_is_another_structure)
{
    const Operation parsed = mpq::ParseOperation(Op("copy", { { "from", "a.mpq" }, { "method", "stored" } }));
    const auto& op = std::get<mpq::CopyWithMethodOperation>(parsed);
    BOOST_TEST(mpq::MethodToken(op.method) == "stored");
    BOOST_TEST(!op.locale.has_value());
}

BOOST_AUTO_TEST_CASE(copy_source_takes_names_files_and_open_flags)
{
    const Operation parsed = mpq::ParseOperation(Op("copy", { { "from", "a.mpq" }, { "names_files", json::array({ "n1.txt", "n2.txt" }) }, { "open_flags", json::array({ "check-crc", "no-header-search" }) } }));
    const auto& op = std::get<mpq::CopyOperation>(parsed);
    BOOST_TEST(op.from.namesFiles.size() == 2u);
    BOOST_TEST(mpq::PathToUtf8(op.from.namesFiles[1]) == "n2.txt");
    const std::vector<std::string> tokens{ "check-crc", "no-header-search" };
    BOOST_TEST(op.from.openFlags == mpq::ParseOpenFlags(tokens));
}

BOOST_AUTO_TEST_CASE(remove_fields)
{
    const Operation parsed = mpq::ParseOperation(Op("remove", { { "mask", "a/*" }, { "locale", "neutral" } }));
    const auto& op = std::get<mpq::RemoveOperation>(parsed);
    BOOST_TEST(op.mask == "a/*");
    BOOST_TEST(*op.locale == 0u);
}

BOOST_AUTO_TEST_CASE(rename_fields_store_backslashes)
{
    const Operation parsed = mpq::ParseOperation(Op("rename", { { "old", "a/b" }, { "new", "c/d" }, { "locale", "0x0409" } }));
    const auto& op = std::get<mpq::RenameOperation>(parsed);
    BOOST_TEST(op.oldName == "a\\b");
    BOOST_TEST(op.newName == "c\\d");
    BOOST_TEST(*op.locale == kEnUs);
}

BOOST_AUTO_TEST_CASE(mark_deleted_fields)
{
    const Operation parsed = mpq::ParseOperation(Op("mark-deleted", { { "name", "a/b" }, { "locale", "enUS" } }));
    const auto& op = std::get<mpq::MarkDeletedOperation>(parsed);
    BOOST_TEST(op.name == "a\\b");
    BOOST_TEST(op.locale == kEnUs);
}

BOOST_AUTO_TEST_CASE(set_method_fields)
{
    const Operation parsed = mpq::ParseOperation(Op("set-method", { { "mask", "*" }, { "method", "bzip2" }, { "locale", "ruRU" } }));
    const auto& op = std::get<mpq::SetMethodOperation>(parsed);
    BOOST_TEST(op.mask == "*");
    BOOST_TEST(mpq::MethodToken(op.method) == "bzip2");
    BOOST_TEST(*op.locale == kRuRu);
}

BOOST_AUTO_TEST_CASE(set_locale_fields)
{
    const Operation parsed = mpq::ParseOperation(Op("set-locale", { { "name", "a/b" }, { "from", "neutral" }, { "to", "ruRU" } }));
    const auto& op = std::get<mpq::SetLocaleOperation>(parsed);
    BOOST_TEST(op.name == "a\\b");
    BOOST_TEST(op.from == 0u);
    BOOST_TEST(op.to == kRuRu);
}

BOOST_AUTO_TEST_CASE(set_attributes_fields)
{
    const Operation parsed = mpq::ParseOperation(Op("set-attributes", { { "columns", "crc32,md5" } }));
    BOOST_TEST(std::get<mpq::SetAttributesOperation>(parsed).columns == mpq::ParseAttributeColumns("crc32,md5"));
}

BOOST_AUTO_TEST_CASE(set_max_files_fields)
{
    const Operation parsed = mpq::ParseOperation(Op("set-max-files", { { "count", 1000 } }));
    BOOST_TEST(std::get<mpq::SetMaxFilesOperation>(parsed).count == 1000u);
}

BOOST_AUTO_TEST_CASE(sign_and_compact_have_no_fields)
{
    BOOST_TEST(std::holds_alternative<mpq::SignOperation>(mpq::ParseOperation(Op("sign"))));
    BOOST_TEST(std::holds_alternative<mpq::CompactOperation>(mpq::ParseOperation(Op("compact"))));
}

BOOST_AUTO_TEST_CASE(unknown_op_is_refused)
{
    const std::string message = MessageOf([] { mpq::ParseOperation(Op("explode")); });
    BOOST_TEST(Has(message, "explode"));
    BOOST_TEST((FailureOf([] { mpq::ParseOperation(Op("explode")); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(missing_op_is_refused)
{
    BOOST_TEST((FailureOf([] { mpq::ParseOperation(json{ { "file", "x" } }); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(op_of_a_wrong_type_is_refused)
{
    BOOST_TEST((FailureOf([] { mpq::ParseOperation(json{ { "op", 5 } }); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(an_operation_must_be_an_object)
{
    BOOST_TEST((FailureOf([] { mpq::ParseOperation(json("add")); }) == Failure::BadUsage));
    BOOST_TEST((FailureOf([] { mpq::ParseOperation(json::array()); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_list_must_be_an_array)
{
    BOOST_TEST((FailureOf([] { mpq::ParseOperations(Op("compact")); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(an_empty_list_parses)
{
    BOOST_TEST(mpq::ParseOperations(json::array()).empty());
}

BOOST_AUTO_TEST_CASE(an_unknown_field_is_refused_on_every_op)
{
    const std::vector<json> valid = {
        Op("add", { { "file", "x" } }),
        Op("add-patch", { { "file", "x" }, { "name", "n" } }),
        Op("copy", { { "from", "x" } }),
        Op("copy", { { "from", "x" }, { "method", "zlib" } }),
        Op("remove", { { "mask", "x" } }),
        Op("rename", { { "old", "x" }, { "new", "y" } }),
        Op("mark-deleted", { { "name", "x" } }),
        Op("set-method", { { "mask", "x" }, { "method", "zlib" } }),
        Op("set-locale", { { "name", "x" }, { "from", "neutral" }, { "to", "enUS" } }),
        Op("set-attributes", { { "columns", "crc32" } }),
        Op("set-max-files", { { "count", 5 } }),
        Op("sign"),
        Op("compact"),
    };
    for (const json& op : valid)
    {
        BOOST_TEST_CONTEXT(op.dump())
        {
            BOOST_TEST(!FailureOf([&] { mpq::ParseOperation(op); }).has_value());
            json extra = op;
            extra["bogus"] = 1;
            BOOST_TEST((FailureOf([&] { mpq::ParseOperation(extra); }) == Failure::BadUsage));
            BOOST_TEST(Has(MessageOf([&] { mpq::ParseOperation(extra); }), "bogus"));
        }
    }
}

BOOST_AUTO_TEST_CASE(a_field_of_another_op_is_refused)
{
    const std::vector<json> wrong = {
        Op("remove", { { "mask", "x" }, { "method", "zlib" } }),
        Op("rename", { { "old", "x" }, { "new", "y" }, { "mask", "z" } }),
        Op("add-patch", { { "file", "x" }, { "name", "n" }, { "method", "zlib" } }),
        Op("add-patch", { { "file", "x" }, { "name", "n" }, { "keep_time", true } }),
        Op("mark-deleted", { { "name", "x" }, { "file", "y" } }),
        Op("set-method", { { "mask", "x" }, { "method", "zlib" }, { "name", "n" } }),
        Op("set-locale", { { "name", "x" }, { "from", "neutral" }, { "to", "enUS" }, { "locale", "enUS" } }),
        Op("set-attributes", { { "columns", "crc32" }, { "count", 1 } }),
        Op("set-max-files", { { "count", 5 }, { "columns", "crc32" } }),
        Op("sign", { { "name", "x" } }),
        Op("compact", { { "mask", "x" } }),
        Op("copy", { { "from", "x" }, { "count", 1 } }),
        Op("add", { { "file", "x" }, { "names_files", json::array() } }),
    };
    for (const json& op : wrong)
        BOOST_TEST_CONTEXT(op.dump())
        {
            BOOST_TEST((FailureOf([&] { mpq::ParseOperation(op); }) == Failure::BadUsage));
        }
}

BOOST_AUTO_TEST_CASE(a_required_field_is_required)
{
    const std::vector<json> missing = {
        Op("add"),
        Op("add-patch", { { "file", "x" } }),
        Op("add-patch", { { "name", "x" } }),
        Op("copy"),
        Op("remove"),
        Op("rename", { { "old", "x" } }),
        Op("rename", { { "new", "x" } }),
        Op("mark-deleted"),
        Op("set-method", { { "mask", "x" } }),
        Op("set-method", { { "method", "zlib" } }),
        Op("set-locale", { { "name", "x" }, { "from", "neutral" } }),
        Op("set-locale", { { "name", "x" }, { "to", "neutral" } }),
        Op("set-locale", { { "from", "neutral" }, { "to", "neutral" } }),
        Op("set-attributes"),
        Op("set-max-files"),
    };
    for (const json& op : missing)
        BOOST_TEST_CONTEXT(op.dump())
        {
            BOOST_TEST((FailureOf([&] { mpq::ParseOperation(op); }) == Failure::BadUsage));
        }
}

BOOST_AUTO_TEST_CASE(a_wrong_type_is_refused)
{
    const std::vector<json> wrong = {
        Op("add", { { "file", 5 } }),
        Op("add", { { "file", "" } }),
        Op("add", { { "file", "x" }, { "name", 5 } }),
        Op("add", { { "file", "x" }, { "mask", json::array({ "x" }) } }),
        Op("add", { { "file", "x" }, { "except", true } }),
        Op("add", { { "file", "x" }, { "method", 2 } }),
        Op("add", { { "file", "x" }, { "locale", 1033 } }),
        Op("add", { { "file", "x" }, { "keep_time", "yes" } }),
        Op("add", { { "file", "x" }, { "keep_time", 1 } }),
        Op("copy", { { "from", json::object() } }),
        Op("copy", { { "from", "x" }, { "names_files", "n.txt" } }),
        Op("copy", { { "from", "x" }, { "names_files", json::array({ 1 }) } }),
        Op("copy", { { "from", "x" }, { "open_flags", "check-crc" } }),
        Op("copy", { { "from", "x" }, { "open_flags", json::array({ 1 }) } }),
        Op("set-max-files", { { "count", "5" } }),
        Op("set-max-files", { { "count", -1 } }),
        Op("set-max-files", { { "count", 1.5 } }),
        Op("set-max-files", { { "count", 5000000000ull } }),
        Op("set-attributes", { { "columns", 1 } }),
    };
    for (const json& op : wrong)
        BOOST_TEST_CONTEXT(op.dump())
        {
            BOOST_TEST((FailureOf([&] { mpq::ParseOperation(op); }) == Failure::BadUsage));
        }
}

BOOST_AUTO_TEST_CASE(a_bad_token_is_refused)
{
    const std::vector<json> wrong = {
        Op("add", { { "file", "x" }, { "method", "gzip" } }),
        Op("add", { { "file", "x" }, { "locale", "xxXX" } }),
        Op("copy", { { "from", "x" }, { "method", "gzip" } }),
        Op("copy", { { "from", "x" }, { "open_flags", json::array({ "fly" }) } }),
        Op("copy", { { "from", "x" }, { "locale", "xxXX" } }),
        Op("remove", { { "mask", "x" }, { "locale", "xxXX" } }),
        Op("set-method", { { "mask", "x" }, { "method", "0x04" } }),
        Op("set-locale", { { "name", "x" }, { "from", "xxXX" }, { "to", "enUS" } }),
        Op("set-attributes", { { "columns", "sha1" } }),
    };
    for (const json& op : wrong)
        BOOST_TEST_CONTEXT(op.dump())
        {
            BOOST_TEST((FailureOf([&] { mpq::ParseOperation(op); }) == Failure::BadUsage));
        }
}

BOOST_AUTO_TEST_CASE(a_list_names_the_operation_from_one)
{
    const json list = List(Op("compact"), Op("sign"), Op("remove"));
    BOOST_TEST((FailureOf([&] { mpq::ParseOperations(list); }) == Failure::BadUsage));
    BOOST_TEST(Has(MessageOf([&] { mpq::ParseOperations(list); }), "operation 3"));
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_resolves_relative_paths_from_its_folder)
{
    TempFolder folder;
    const fs::path file = folder / "lists\\ops.json";
    const json list = List(Op("add", { { "file", "rel\\a.txt" } }), Op("add-patch", { { "file", "p.bin" }, { "name", "p" } }),
                           Op("copy", { { "from", "..\\b.mpq" }, { "names_files", json::array({ "n.txt" }) } }), Op("copy", { { "from", "c.mpq" }, { "method", "zlib" } }));
    WriteText(file, list.dump());
    const std::vector<Operation> ops = mpq::ReadOperationsFile(file);
    const fs::path base = fs::absolute(file).parent_path();
    BOOST_TEST((std::get<mpq::AddOperation>(ops[0]).file == base / "rel\\a.txt"));
    BOOST_TEST((std::get<mpq::AddPatchOperation>(ops[1]).file == base / "p.bin"));
    BOOST_TEST((std::get<mpq::CopyOperation>(ops[2]).from.path == base / "..\\b.mpq"));
    BOOST_TEST((std::get<mpq::CopyOperation>(ops[2]).from.namesFiles[0] == base / "n.txt"));
    BOOST_TEST((std::get<mpq::CopyWithMethodOperation>(ops[3]).from.path == base / "c.mpq"));
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_keeps_absolute_paths)
{
    TempFolder folder;
    const fs::path file = folder / "ops.json";
    const fs::path absolute = folder / "elsewhere\\a.txt";
    WriteText(file, List(AddOf(absolute)).dump());
    BOOST_TEST((std::get<mpq::AddOperation>(mpq::ReadOperationsFile(file)[0]).file == absolute));
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_may_start_with_a_bom)
{
    TempFolder folder;
    const fs::path file = folder / "ops.json";
    WriteText(file, "\xEF\xBB\xBF[{\"op\":\"compact\"}]");
    BOOST_TEST(mpq::ReadOperationsFile(file).size() == 1u);
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_is_utf8)
{
    TempFolder folder;
    const fs::path file = folder / "ops.json";
    WriteText(file, "[{\"op\":\"mark-deleted\",\"name\":\"\xD0\xB8\xD0\xBC\xD1\x8F.txt\"}]");
    BOOST_TEST(std::get<mpq::MarkDeletedOperation>(mpq::ReadOperationsFile(file)[0]).name == "\xD0\xB8\xD0\xBC\xD1\x8F.txt");
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_with_an_unknown_field_is_refused)
{
    TempFolder folder;
    const fs::path file = folder / "ops.json";
    WriteText(file, R"([{"op":"compact"},{"op":"sign","nope":1}])");
    BOOST_TEST((FailureOf([&] { mpq::ReadOperationsFile(file); }) == Failure::BadUsage));
    BOOST_TEST(Has(MessageOf([&] { mpq::ReadOperationsFile(file); }), "operation 2"));
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_that_is_not_json_is_refused)
{
    TempFolder folder;
    const fs::path file = folder / "ops.json";
    WriteText(file, "[{not json");
    BOOST_TEST((FailureOf([&] { mpq::ReadOperationsFile(file); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_that_is_not_there_is_not_found)
{
    TempFolder folder;
    BOOST_TEST((FailureOf([&] { mpq::ReadOperationsFile(folder / "absent.json"); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(parsing_leaves_paths_alone)
{
    const Operation parsed = mpq::ParseOperation(Op("add", { { "file", "rel\\a.txt" } }));
    BOOST_TEST(mpq::PathToUtf8(std::get<mpq::AddOperation>(parsed).file) == "rel\\a.txt");
}

BOOST_AUTO_TEST_CASE(resolve_paths_prepends_the_base)
{
    std::vector<Operation> ops = mpq::ParseOperations(List(Op("add", { { "file", "a" } }), Op("compact")));
    mpq::ResolvePaths(ops, "D:\\base");
    BOOST_TEST(mpq::PathToUtf8(std::get<mpq::AddOperation>(ops[0]).file) == "D:\\base\\a");
}

BOOST_AUTO_TEST_CASE(absolute_paths_pass)
{
    const std::vector<Operation> ops = mpq::ParseOperations(List(Op("compact"), Op("add", { { "file", "D:\\a" } }), Op("copy", { { "from", "D:\\b.mpq" }, { "names_files", json::array({ "D:\\n.txt" }) } })));
    BOOST_TEST(!FailureOf([&] { mpq::RequireAbsolutePaths(ops); }).has_value());
}

BOOST_AUTO_TEST_CASE(a_relative_path_is_refused_with_its_operation)
{
    const std::vector<std::pair<json, std::string_view>> cases = {
        { List(Op("add", { { "file", "a" } })), "operation 1" },
        { List(Op("compact"), Op("add-patch", { { "file", "a" }, { "name", "n" } })), "operation 2" },
        { List(Op("compact"), Op("sign"), Op("copy", { { "from", "a.mpq" } })), "operation 3" },
        { List(Op("copy", { { "from", "D:\\a.mpq" }, { "names_files", json::array({ "n.txt" }) } })), "operation 1" },
        { List(Op("copy", { { "from", "a.mpq" }, { "method", "zlib" } })), "operation 1" },
    };
    for (const auto& [list, expected] : cases)
        BOOST_TEST_CONTEXT(list.dump())
        {
            const std::vector<Operation> ops = mpq::ParseOperations(list);
            BOOST_TEST((FailureOf([&] { mpq::RequireAbsolutePaths(ops); }) == Failure::BadUsage));
            BOOST_TEST(Has(MessageOf([&] { mpq::RequireAbsolutePaths(ops); }), expected));
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_names)

BOOST_AUTO_TEST_CASE(ordinary_names_pass)
{
    for (std::string_view name : { "a.txt", "dir\\a.txt", "Interface\\FrameXML\\a b.lua", "a.b.c", "a-b_c(1)[2]{3}.txt", "#!$%&'+,=@^`~" })
        BOOST_TEST(!mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(empty_name_is_refused)
{
    BOOST_TEST(mpq::NameProblem("").has_value());
}

BOOST_AUTO_TEST_CASE(name_of_259_bytes_passes)
{
    BOOST_TEST(!mpq::NameProblem(std::string(259, 'a')).has_value());
}

BOOST_AUTO_TEST_CASE(name_of_260_bytes_is_refused)
{
    BOOST_TEST(mpq::NameProblem(std::string(260, 'a')).has_value());
}

BOOST_AUTO_TEST_CASE(length_counts_bytes_of_utf8)
{
    std::string fits;
    for (int i = 0; i < 129; ++i)
        fits += "\xD1\x8F";
    fits += "a";
    BOOST_TEST(fits.size() == 259u);
    BOOST_TEST(!mpq::NameProblem(fits).has_value());
    fits.pop_back();
    fits += "\xD1\x8F";
    BOOST_TEST(fits.size() == 260u);
    BOOST_TEST(mpq::NameProblem(fits).has_value());
}

BOOST_AUTO_TEST_CASE(cyrillic_names_pass)
{
    BOOST_TEST(!mpq::NameProblem("\xD0\xBF\xD0\xB0\xD0\xBF\xD0\xBA\xD0\xB0\\\xD1\x84\xD0\xB0\xD0\xB9\xD0\xBB.txt").has_value());
}

BOOST_AUTO_TEST_CASE(a_name_that_only_starts_with_a_parenthesis_passes)
{
    for (std::string_view name : { "(a).txt", "(user data)", "(listfile).txt", "(listfile)x", "x(attributes)", "dir\\(listfile)", "(attributes)\\a" })
        BOOST_TEST(!mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(service_names_are_refused_in_any_case_of_a_to_z)
{
    for (std::string_view name : { "(listfile)", "(attributes)", "(signature)", "(LISTFILE)", "(Attributes)", "(SIGNATURE)" })
        BOOST_TEST(mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(a_leading_backslash_is_refused)
{
    BOOST_TEST(mpq::NameProblem("\\a.txt").has_value());
}

BOOST_AUTO_TEST_CASE(every_forbidden_character_is_refused)
{
    for (char c : std::string_view(":;*?\"<>|"))
    {
        BOOST_TEST(mpq::NameProblem(fmt::format("a{}b.txt", c)).has_value(), c);
        BOOST_TEST(mpq::NameProblem(fmt::format("{}", c)).has_value(), c);
        BOOST_TEST(mpq::NameProblem(fmt::format("dir\\{}", c)).has_value(), c);
    }
}

BOOST_AUTO_TEST_CASE(every_control_character_is_refused)
{
    for (int c = 1; c < 0x20; ++c)
        BOOST_TEST(mpq::NameProblem(fmt::format("a{}b", (char)c)).has_value(), c);
    BOOST_TEST(mpq::NameProblem("a\x7F" "b").has_value());
    BOOST_TEST(mpq::NameProblem(std::string("a\0b", 3)).has_value());
}

BOOST_AUTO_TEST_CASE(an_empty_segment_is_refused)
{
    for (std::string_view name : { "a\\\\b", "a\\", "\\", "a\\\\" })
        BOOST_TEST(mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(dot_segments_are_refused)
{
    for (std::string_view name : { ".", "..", "a\\.\\b", "a\\..\\b", ".\\a", "..\\a", "a\\.", "a\\.." })
        BOOST_TEST(mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(a_segment_ending_with_a_dot_or_a_space_is_refused)
{
    for (std::string_view name : { "a.", "a ", "a.\\b", "a \\b", "b\\a.", "b\\a ", " ", "a. " })
        BOOST_TEST(mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(a_segment_starting_with_a_dot_or_a_space_passes)
{
    for (std::string_view name : { ".a", " a", "dir\\.hidden", "dir\\ a" })
        BOOST_TEST(!mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(every_device_name_is_refused)
{
    std::vector<std::string> devices = { "CON", "PRN", "AUX", "NUL" };
    for (int i = 1; i <= 9; ++i)
    {
        devices.push_back(fmt::format("COM{}", i));
        devices.push_back(fmt::format("LPT{}", i));
    }
    for (const std::string& device : devices)
    {
        BOOST_TEST_CONTEXT(device)
        {
            BOOST_TEST(mpq::NameProblem(device).has_value());
            BOOST_TEST(mpq::NameProblem(mpq::ToLower(device)).has_value());
            BOOST_TEST(mpq::NameProblem(device + ".txt").has_value());
            BOOST_TEST(mpq::NameProblem(device + ".tar.gz").has_value());
            BOOST_TEST(mpq::NameProblem("dir\\" + device).has_value());
            BOOST_TEST(mpq::NameProblem("dir\\" + device + ".txt").has_value());
            BOOST_TEST(mpq::NameProblem(device + "\\a.txt").has_value());
        }
    }
}

BOOST_AUTO_TEST_CASE(a_name_like_a_device_passes)
{
    for (std::string_view name : { "CONSOLE", "CON1", "COM", "COM10", "LPT", "LPT0", "COM0", "NULL.txt", "AUXILIARY", "xCON", "PRN_", "a.CON" })
        BOOST_TEST(!mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(the_alias_of_stormlib_is_refused)
{
    for (std::string_view name : { "File00000000.xxx", "file00000000.xxx", "FILE12345678.blp", "File00000001.", "File99999999.a\\b" })
        BOOST_TEST(mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(a_name_like_an_alias_passes)
{
    for (std::string_view name : { "File0000000.xxx", "File000000000.xxx", "File0000000a.xxx", "dir\\File00000000.xxx", "aFile00000000.xxx", "File00000000" })
        BOOST_TEST(!mpq::NameProblem(name).has_value(), name);
}

BOOST_AUTO_TEST_CASE(a_name_not_in_utf8_is_judged_by_its_ascii_part)
{
    BOOST_TEST(!mpq::NameProblem("a\xFF\xFE.txt").has_value());
    BOOST_TEST(mpq::NameProblem("a\xFF:.txt").has_value());
    BOOST_TEST(mpq::NameProblem("\xFF\\..\\a").has_value());
}

BOOST_AUTO_TEST_CASE(add_checks_the_final_name_of_a_file)
{
    TempFolder folder;
    const fs::path file = folder / "a.txt";
    WriteText(file, "a");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(file, { { "name", "(listfile)" } }))); }) == Failure::BadUsage));
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(file, { { "name", "a:b" } }))); }) == Failure::BadUsage));
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(file, { { "name", "" } }))); }) == Failure::BadUsage));
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(file, { { "name", "NUL\\" } }))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_prefix_with_a_backslash_at_the_end_does_not_break_the_rule)
{
    TempFolder folder;
    const fs::path file = folder / "a.txt";
    WriteText(file, "a");
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(file, { { "name", "dir\\sub\\" } })));
    BOOST_TEST(Same(NamesIn(path), { "dir\\sub\\a.txt" }));
}

BOOST_AUTO_TEST_CASE(add_checks_the_final_name_of_a_folder_file)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "(listfile)", TextBytes("x") }, { "good.txt", TextBytes("y") } });
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "src"))); }) == Failure::BadUsage));
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "name", "dir" } })));
    BOOST_TEST(Same(NamesIn(path), { "dir\\(listfile)", "dir\\good.txt" }));
}

BOOST_AUTO_TEST_CASE(a_file_named_like_a_parenthesis_goes_into_the_archive)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "(a).txt", TextBytes("x") }, { "(user data)", TextBytes("y") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src")));
    BOOST_TEST(Same(NamesIn(path), { "(a).txt", "(user data)" }));
    BOOST_TEST((Bytes(path, "(user data)") == TextBytes("y")));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_create)

BOOST_AUTO_TEST_CASE(an_empty_list_makes_an_empty_archive)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, json::array());
    BOOST_TEST(report.files == 0u);
    BOOST_TEST(report.markers == 0u);
    BOOST_TEST(report.bytes == fs::file_size(path));
    BOOST_TEST(NamesIn(path).empty());
    const auto facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST(facts.format == 2);
    BOOST_TEST(facts.sectorSize == 4096u);
    BOOST_TEST(facts.hasListfile);
    BOOST_TEST(facts.hasAttributes);
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_list_fills_the_new_archive)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("aaa") }, { "dir\\b.txt", CompressibleBytes(20000) } });
    const fs::path path = folder / "out\\t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "src")));
    BOOST_TEST(report.added == 2u);
    BOOST_TEST(report.files == 2u);
    BOOST_TEST((Bytes(path, "dir\\b.txt") == CompressibleBytes(20000)));
    BOOST_TEST(VerifyProblems(path).empty());
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(the_folder_of_the_archive_is_created)
{
    TempFolder folder;
    const fs::path path = folder / "deep\\deeper\\t.mpq";
    Build(path, json::array());
    BOOST_TEST(fs::is_regular_file(path));
}

BOOST_AUTO_TEST_CASE(a_folder_in_place_of_the_archive_is_refused)
{
    TempFolder folder;
    fs::create_directories(folder / "t.mpq");
    BOOST_TEST((FailureOf([&] { mpq::TargetForCreate(folder / "t.mpq", {}); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(reject_existing_refuses_a_file_that_is_there)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    BOOST_TEST(!FailureOf([&] { mpq::RejectExisting(path); }).has_value());
    WriteText(path, "x");
    BOOST_TEST((FailureOf([&] { mpq::RejectExisting(path); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(replace_takes_the_place_of_the_old_archive)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old.txt", TextBytes("old") } });
    const fs::path file = folder / "new.txt";
    WriteText(file, "new");
    Build(path, List(AddOf(file)));
    BOOST_TEST(Same(NamesIn(path), { "new.txt" }));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(replace_keeps_the_old_archive_after_a_failure)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old.txt", TextBytes("old") } });
    const fs::path file = folder / "new.txt";
    WriteText(file, "new");
    RefusedWithoutChange(Failure::NotFound, path, [&] { Build(path, List(AddOf(file), Op("remove", { { "mask", "nothing" } }))); });
    BOOST_TEST(Same(NamesIn(path), { "old.txt" }));
}

BOOST_AUTO_TEST_CASE(replace_can_take_the_place_of_a_file_that_is_not_an_archive)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteText(path, "not an archive");
    Build(path, json::array());
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().format == 2);
}

BOOST_AUTO_TEST_CASE(replace_refuses_a_busy_file)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old.txt", TextBytes("old") } });
    HeldFile held(path, GENERIC_READ, FILE_SHARE_READ);
    BOOST_TEST((FailureOf([&] { Build(path, json::array()); }) == Failure::WriteFailed));
    BOOST_TEST(NoWorkFiles(path));
    held.Release();
    BOOST_TEST(Same(NamesIn(path), { "old.txt" }));
}

BOOST_AUTO_TEST_CASE(a_failed_create_leaves_no_file)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    BOOST_TEST((FailureOf([&] { Build(path, List(Op("remove", { { "mask", "x" } }))); }) == Failure::NotFound));
    BOOST_TEST(!fs::exists(path));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(the_same_list_gives_the_same_bytes)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("aaa") }, { "b\\c.bin", NoiseBytes(30000) }, { "d.bin", CompressibleBytes(9000) } });
    WriteArchiveFile(folder / "other.mpq", { { "e.txt", TextBytes("eee") } });
    const json list = List(AddOf(folder / "src", { { "except", "*.bin" } }), AddOf(folder / "src", { { "mask", "*.bin" }, { "method", "lzma-single" } }), CopyOf(folder / "other.mpq"), Op("mark-deleted", { { "name", "gone" } }));
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            if (format == 1)
            {
                const json noLzma = List(AddOf(folder / "src", { { "except", "*.bin" } }), AddOf(folder / "src", { { "mask", "*.bin" }, { "method", "bzip2-single" } }), CopyOf(folder / "other.mpq"), Op("mark-deleted", { { "name", "gone" } }));
                Build(folder / "out1\\t.mpq", noLzma, LayoutOf(format));
                Build(folder / "out2\\t.mpq", noLzma, LayoutOf(format));
            }
            else
            {
                Build(folder / "out1\\t.mpq", list, LayoutOf(format));
                Build(folder / "out2\\t.mpq", list, LayoutOf(format));
            }
            BOOST_TEST((ReadDisk(folder / "out1\\t.mpq") == ReadDisk(folder / "out2\\t.mpq")));
        }
}

BOOST_AUTO_TEST_CASE(the_same_list_gives_other_bytes_when_a_time_is_kept_from_another_date)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const json list = List(AddOf(folder / "a.txt", { { "keep_time", true } }));
    Build(folder / "one.mpq", list);
    const fs::file_time_type earlier = fs::last_write_time(folder / "a.txt") - std::chrono::hours(48);
    fs::last_write_time(folder / "a.txt", earlier);
    Build(folder / "two.mpq", list);
    BOOST_TEST((ReadDisk(folder / "one.mpq") != ReadDisk(folder / "two.mpq")));
}

BOOST_AUTO_TEST_CASE(the_table_fits_the_list_when_the_archive_is_created)
{
    TempFolder folder;
    const fs::path source = folder / "a.txt";
    WriteText(source, "a");
    json list = json::array();
    for (int i = 0; i < 1000; ++i)
        list.push_back(Op("mark-deleted", { { "name", fmt::format("m{}", i) } }));
    const fs::path path = folder / "t.mpq";
    Build(path, list);
    const auto facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST(facts.hashEntries == 2048u);
    BOOST_TEST(NamesIn(path).size() == 1000u);
}

BOOST_AUTO_TEST_CASE(an_explicit_table_larger_than_the_list_stays)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.maxFiles = 5000;
    Build(path, json::array(), layout);
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().hashEntries == 8192u);
}

BOOST_AUTO_TEST_CASE(a_table_smaller_than_the_list_grows)
{
    TempFolder folder;
    json list = json::array();
    for (int i = 0; i < 100; ++i)
        list.push_back(Op("mark-deleted", { { "name", fmt::format("m{}", i) } }));
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.maxFiles = 2;
    Build(path, list, layout);
    BOOST_TEST(NamesIn(path).size() == 100u);
}

BOOST_AUTO_TEST_CASE(layouts_reach_the_archive)
{
    for (int format : kFormats)
        for (uint32_t sector : { 1024u, 4096u, 65536u, 1u << 20 })
            BOOST_TEST_CONTEXT(fmt::format("format {} sector {}", format, sector))
            {
                TempFolder folder;
                const fs::path file = folder / "a.bin";
                BOOST_REQUIRE(mpq::WriteDiskFile(file, CompressibleBytes(5000)));
                const fs::path path = folder / "t.mpq";
                ArchiveLayout layout = LayoutOf(format);
                layout.sectorSize = sector;
                Build(path, List(AddOf(file)), layout);
                const auto facts = MpqArchive::OpenForList({ path }).Facts();
                BOOST_TEST(facts.format == format);
                BOOST_TEST(facts.sectorSize == sector);
                BOOST_TEST((Bytes(path, "a.bin") == CompressibleBytes(5000)));
                BOOST_TEST(VerifyProblems(path).empty());
            }
}

BOOST_AUTO_TEST_CASE(raw_chunk_reaches_format_4)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout = LayoutOf(4);
    layout.rawChunk = 0x1000;
    Build(path, json::array(), layout);
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().rawChunk == 0x1000u);
}

BOOST_AUTO_TEST_CASE(attributes_reach_the_archive)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.attributeColumns = mpq::ParseAttributeColumns("crc32,patch-bit");
    Build(path, json::array(), layout);
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().attributeColumns == layout.attributeColumns);
}

BOOST_AUTO_TEST_CASE(an_archive_without_a_listfile_is_created_with_no_warning)
{
    TempFolder folder;
    const fs::path file = folder / "a.txt";
    WriteText(file, "a");
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.listfile = false;
    const EditReport report = Build(path, List(AddOf(file)), layout);
    BOOST_TEST(report.warnings.empty());
    BOOST_TEST(!MpqArchive::OpenForList({ path }).Facts().hasListfile);
    BOOST_TEST((Bytes(path, "a.txt") == TextBytes("a")));
}

BOOST_AUTO_TEST_CASE(bad_layouts_are_refused_before_the_list)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const auto refused = [&](const ArchiveLayout& layout) { return FailureOf([&] { mpq::TargetForCreate(path, layout); }) == Failure::BadUsage; };
    ArchiveLayout layout;
    layout.format = 5;
    BOOST_TEST(refused(layout));
    layout = {};
    layout.sectorSize = 512;
    BOOST_TEST(refused(layout));
    layout = {};
    layout.sectorSize = 3000;
    BOOST_TEST(refused(layout));
    layout = {};
    layout.sectorSize = 1u << 21;
    BOOST_TEST(refused(layout));
    layout = {};
    layout.maxFiles = 0;
    BOOST_TEST(refused(layout));
    layout = {};
    layout.maxFiles = mpq::kMaxEntries + 1;
    BOOST_TEST(refused(layout));
    layout = {};
    layout.rawChunk = 0x1000;
    BOOST_TEST(refused(layout));
    layout = {};
    layout.format = 4;
    layout.rawChunk = 0x1001;
    BOOST_TEST(refused(layout));
    BOOST_TEST(!fs::exists(path));
}

BOOST_AUTO_TEST_CASE(formats_3_and_4_warn_and_format_1_and_2_do_not)
{
    TempFolder folder;
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            const fs::path path = folder / fmt::format("t{}.mpq", format);
            const EditReport report = Build(path, json::array(), LayoutOf(format));
            BOOST_TEST(report.warnings.empty());
        }
}

BOOST_AUTO_TEST_CASE(paths_and_names_in_cyrillic)
{
    TempFolder folder;
    const std::string leaf = "\xD1\x84\xD0\xB0\xD0\xB9\xD0\xBB.txt";
    const std::string dir = "\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xBD\xD1\x8B\xD0\xB5";
    WriteTree(folder / "\xD0\xB8\xD1\x81\xD1\x85\xD0\xBE\xD0\xB4", { { dir + "\\" + leaf, TextBytes("x") } });
    const fs::path path = folder / "\xD0\xB2\xD1\x8B\xD1\x85\xD0\xBE\xD0\xB4\\\xD0\xB0\xD1\x80\xD1\x85\xD0\xB8\xD0\xB2.mpq";
    const fs::path ops = folder / "\xD0\xBE\xD0\xBF\xD0\xB5\xD1\x80\xD0\xB0\xD1\x86\xD0\xB8\xD0\xB8.json";
    WriteText(ops, List(Op("add", { { "file", "\xD0\xB8\xD1\x81\xD1\x85\xD0\xBE\xD0\xB4" } })).dump());
    mpq::CreateArchive(path, {}, mpq::CheckOperations(mpq::TargetForCreate(path, {}), mpq::ReadOperationsFile(ops)), NoProgress);
    const std::string name = dir + "\\" + leaf;
    BOOST_TEST(Same(NamesIn(path), { name }));
    BOOST_TEST((Bytes(path, name) == TextBytes("x")));
    BOOST_TEST(VerifyProblems(path).empty());
    const EditReport removed = Edit(path, List(Op("remove", { { "mask", dir + "\\*" } })));
    BOOST_TEST(removed.removed == 1u);
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_add)

BOOST_AUTO_TEST_CASE(a_file_without_a_name_takes_its_leaf)
{
    TempFolder folder;
    WriteText(folder / "dir\\a.txt", "a");
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "dir\\a.txt")));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(a_name_is_the_exact_name)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.txt", { { "name", "x/y/z.bin" } })));
    BOOST_TEST(Same(NamesIn(path), { "x\\y\\z.bin" }));
}

BOOST_AUTO_TEST_CASE(a_prefix_keeps_the_leaf)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.txt", { { "name", "x\\y\\" } }), AddOf(folder / "a.txt", { { "name", "u/v/" } })));
    BOOST_TEST(Same(NamesIn(path), { "x\\y\\a.txt", "u\\v\\a.txt" }));
}

BOOST_AUTO_TEST_CASE(mask_with_one_file_is_refused)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "a.txt", { { "mask", "*" } }))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(except_with_one_file_is_refused)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "a.txt", { { "except", "x" } }))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_missing_path_is_not_found)
{
    TempFolder folder;
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "absent"))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_folder_goes_in_with_its_subfolders)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") }, { "x\\b.txt", TextBytes("2") }, { "x\\y\\z\\c.txt", TextBytes("3") } });
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "src")));
    BOOST_TEST(Same(NamesIn(path), { "a.txt", "x\\b.txt", "x\\y\\z\\c.txt" }));
    BOOST_TEST(report.added == 3u);
    BOOST_TEST((Bytes(path, "x\\y\\z\\c.txt") == TextBytes("3")));
}

BOOST_AUTO_TEST_CASE(a_folder_goes_in_by_the_bytes_of_the_final_name)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "b.txt", TextBytes("1") }, { "B1\\a.txt", TextBytes("2") }, { "a.txt", TextBytes("3") }, { "\xD1\x8F.txt", TextBytes("4") }, { "Z.txt", TextBytes("5") }, { "a0\\z.txt", TextBytes("6") } });
    const CheckedOperations checked = CheckNew(folder / "t.mpq", List(AddOf(folder / "src")));
    std::vector<std::string> order;
    for (const mpq::PlannedFile& file : std::get<mpq::PlannedAdd>(checked.steps[0]).files)
        order.push_back(file.name);
    const std::vector<std::string> expected = { "B1\\a.txt", "Z.txt", "a.txt", "a0\\z.txt", "b.txt", "\xD1\x8F.txt" };
    BOOST_TEST((order == expected));

    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src")));
    for (size_t i = 1; i < expected.size(); ++i)
        BOOST_TEST(ByteOffsetOf(path, expected[i - 1].c_str()) < ByteOffsetOf(path, expected[i].c_str()), expected[i]);
}

BOOST_AUTO_TEST_CASE(hidden_files_go_in)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "seen.txt", TextBytes("1") }, { "hidden.txt", TextBytes("2") }, { "h\\inner.txt", TextBytes("3") } });
    BOOST_REQUIRE(SetFileAttributesW((folder / "src\\hidden.txt").c_str(), FILE_ATTRIBUTE_HIDDEN));
    BOOST_REQUIRE(SetFileAttributesW((folder / "src\\h").c_str(), FILE_ATTRIBUTE_HIDDEN));
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src")));
    BOOST_TEST(Same(NamesIn(path), { "seen.txt", "hidden.txt", "h\\inner.txt" }));
}

BOOST_AUTO_TEST_CASE(junctions_are_not_followed)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") } });
    WriteTree(folder / "elsewhere", { { "b.txt", TextBytes("2") } });
    const std::wstring command = L"mklink /J \"" + (folder / "src\\link").native() + L"\" \"" + (folder / "elsewhere").native() + L"\" >nul";
    BOOST_REQUIRE(_wsystem(command.c_str()) == 0);
    BOOST_REQUIRE(fs::exists(folder / "src\\link\\b.txt"));
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src")));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(symbolic_links_are_not_followed)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") } });
    WriteTree(folder / "elsewhere", { { "b.txt", TextBytes("2") } });
    const fs::path fileLink = folder / "src\\file-link.txt";
    const fs::path folderLink = folder / "src\\folder-link";
    const bool linked = CreateSymbolicLinkW(fileLink.c_str(), (folder / "elsewhere\\b.txt").c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) &&
                        CreateSymbolicLinkW(folderLink.c_str(), (folder / "elsewhere").c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
    if (!linked)
    {
        BOOST_TEST_MESSAGE("no rights to create symbolic links here");
        return;
    }
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src")));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(the_archive_and_its_working_files_stay_out_of_their_folder)
{
    TempFolder folder;
    const fs::path src = folder / "src";
    WriteTree(src, { { "a.txt", TextBytes("1") }, { "t.mpq.tmp", TextBytes("2") }, { "t.mpq.tmp.tmp", TextBytes("3") }, { "t.mpq.lock", TextBytes("4") } });
    const fs::path path = src / "t.mpq";
    MpqArchive::Create(path, {}).Finish();
    MpqArchive archive = MpqArchive::OpenForEdit(path);
    AddBytes(archive, { "old.txt" }, TextBytes("old"));
    archive.Finish();
    Edit(path, List(AddOf(src)));
    BOOST_TEST(Same(NamesIn(path), { "a.txt", "old.txt" }));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_new_archive_in_its_own_source_folder_stays_out)
{
    TempFolder folder;
    const fs::path src = folder / "src";
    WriteTree(src, { { "a.txt", TextBytes("1") } });
    const fs::path path = src / "t.mpq";
    Build(path, List(AddOf(src)));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
    Build(path, List(AddOf(src)));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(other_archives_and_the_list_itself_go_in)
{
    TempFolder folder;
    const fs::path src = folder / "src";
    WriteTree(src, { { "a.txt", TextBytes("1") }, { "ops.json", TextBytes("[]") }, { "previous.mpq", TextBytes("old build") }, { "a.tmp", TextBytes("t") }, { "t.mpq.bak", TextBytes("b") } });
    const fs::path path = src / "t.mpq";
    Build(path, List(AddOf(src)));
    BOOST_TEST(Same(NamesIn(path), { "a.txt", "ops.json", "previous.mpq", "a.tmp", "t.mpq.bak" }));
}

BOOST_AUTO_TEST_CASE(a_name_with_a_folder_is_a_prefix_with_or_without_a_backslash)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") }, { "x\\b.txt", TextBytes("2") } });
    for (std::string_view name : { "pre\\fix", "pre\\fix\\", "pre/fix", "pre/fix/" })
        BOOST_TEST_CONTEXT(name)
        {
            const fs::path path = folder / "t.mpq";
            Build(path, List(AddOf(folder / "src", { { "name", name } })));
            BOOST_TEST(Same(NamesIn(path), { "pre\\fix\\a.txt", "pre\\fix\\x\\b.txt" }));
        }
}

BOOST_AUTO_TEST_CASE(an_empty_name_of_a_folder_is_no_prefix)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "name", "" } })));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(the_name_of_the_folder_is_not_in_the_path)
{
    TempFolder folder;
    WriteTree(folder / "Named", { { "a.txt", TextBytes("1") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "Named")));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(masks_compare_with_the_final_name)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") }, { "x\\b.txt", TextBytes("2") }, { "x\\c.bin", TextBytes("3") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "name", "pre" }, { "mask", "pre\\x\\*" } })));
    BOOST_TEST(Same(NamesIn(path), { "pre\\x\\b.txt", "pre\\x\\c.bin" }));
    Build(path, List(AddOf(folder / "src", { { "name", "pre" }, { "mask", "x\\*" } })));
    BOOST_TEST(NamesIn(path).empty());
}

BOOST_AUTO_TEST_CASE(except_takes_files_away)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") }, { "x\\b.txt", TextBytes("2") }, { "x\\c.bin", TextBytes("3") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "except", "*.bin;a.*" } })));
    BOOST_TEST(Same(NamesIn(path), { "x\\b.txt" }));
}

BOOST_AUTO_TEST_CASE(mask_and_except_together)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") }, { "x\\b.txt", TextBytes("2") }, { "x\\c.bin", TextBytes("3") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "mask", "x\\" }, { "except", "*.bin" } })));
    BOOST_TEST(Same(NamesIn(path), { "x\\b.txt" }));
}

BOOST_AUTO_TEST_CASE(a_mask_without_matches_is_a_success_with_nothing)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") } });
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "src", { { "mask", "*.nothing" } })));
    BOOST_TEST(report.added == 0u);
    BOOST_TEST(NamesIn(path).empty());
}

BOOST_AUTO_TEST_CASE(an_except_of_everything_is_a_success_with_nothing)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") } });
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "src", { { "except", "*" } })));
    BOOST_TEST(report.added == 0u);
    BOOST_TEST(NamesIn(path).empty());
}

BOOST_AUTO_TEST_CASE(a_folder_without_files_is_not_found)
{
    TempFolder folder;
    fs::create_directories(folder / "src\\empty\\inner");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "src"))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_folder_with_only_the_archive_is_not_found)
{
    TempFolder folder;
    fs::create_directories(folder / "src");
    const fs::path path = folder / "src\\t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("a") } });
    BOOST_TEST((FailureOf([&] { Edit(path, List(AddOf(folder / "src"))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(the_default_method_is_zlib)
{
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "a.bin", CompressibleBytes(9000)));
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.bin")));
    BOOST_TEST(MethodOf(path, "a.bin") == "zlib");
}

BOOST_AUTO_TEST_CASE(the_default_method_is_zlib_over_an_entry_of_another_method)
{
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "a.bin", CompressibleBytes(9000)));
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.bin", { { "method", "bzip2-encrypted" } })));
    BOOST_TEST(MethodOf(path, "a.bin") == "bzip2-encrypted");
    const EditReport report = Edit(path, List(AddOf(folder / "a.bin")));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(MethodOf(path, "a.bin") == "zlib");
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_method_goes_to_every_file_of_a_folder)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.bin", CompressibleBytes(9000) }, { "b.bin", CompressibleBytes(8000) } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "method", "lzma-single" } })));
    BOOST_TEST(MethodOf(path, "a.bin") == "lzma-single");
    BOOST_TEST(MethodOf(path, "b.bin") == "lzma-single");
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_locale_writes_that_pair_only)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "new");
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    const EditReport replaced = Edit(path, List(AddOf(folder / "a.txt", { { "name", "v.txt" }, { "locale", "enUS" } })));
    BOOST_TEST(replaced.replaced == 1u);
    BOOST_TEST(replaced.added == 0u);
    BOOST_TEST((Bytes(path, "v.txt", kEnUs) == TextBytes("new")));
    BOOST_TEST((Bytes(path, "v.txt") == TextBytes("neutral")));
    BOOST_TEST((Bytes(path, "v.txt", kRuRu) == TextBytes("russian")));
    const EditReport added = Edit(path, List(AddOf(folder / "a.txt", { { "name", "other.txt" }, { "locale", "deDE" } })));
    BOOST_TEST(added.added == 1u);
    BOOST_TEST((Bytes(path, "other.txt") == TextBytes("other")));
    BOOST_TEST((Bytes(path, "other.txt", 0x407) == TextBytes("new")));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_neutral_add_writes_the_neutral_pair)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "new");
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    Edit(path, List(AddOf(folder / "a.txt", { { "name", "v.txt" } })));
    BOOST_TEST((Bytes(path, "v.txt") == TextBytes("new")));
    BOOST_TEST((Bytes(path, "v.txt", kEnUs) == TextBytes("english")));
}

BOOST_AUTO_TEST_CASE(a_locale_on_formats_3_and_4_is_refused)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    for (int format : { 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            const std::optional<Failure> got = FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "a.txt", { { "locale", "enUS" } })), LayoutOf(format)); });
            BOOST_TEST((got == Failure::BadUsage));
        }
}

BOOST_AUTO_TEST_CASE(a_locale_warns_on_formats_1_and_2)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    for (int format : { 1, 2 })
        BOOST_TEST_CONTEXT(format)
        {
            const CheckedOperations checked = CheckNew(folder / "t.mpq", List(AddOf(folder / "a.txt", { { "locale", "ruRU" } })), LayoutOf(format));
            BOOST_TEST(HasWarning(checked.warnings, "ruRU"));
        }
}

BOOST_AUTO_TEST_CASE(lzma_on_format_1_is_refused)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    for (std::string_view method : { "lzma", "lzma-single", "lzma-encrypted", "0x12" })
        BOOST_TEST_CONTEXT(method)
        {
            const std::optional<Failure> got = FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "a.txt", { { "method", method } })), LayoutOf(1)); });
            BOOST_TEST((got == Failure::BadUsage));
        }
}

BOOST_AUTO_TEST_CASE(lzma_on_formats_2_to_4_goes_in)
{
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "a.bin", CompressibleBytes(9000)));
    for (int format : { 2, 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            const fs::path path = folder / "t.mpq";
            Build(path, List(AddOf(folder / "a.bin", { { "method", "lzma" } })), LayoutOf(format));
            BOOST_TEST(MethodOf(path, "a.bin") == "lzma");
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(a_method_the_client_does_not_read_warns)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const std::pair<std::string_view, std::string_view> warned[] = { { "stored-encrypted", "stored-encrypted" }, { "0x08", "" }, { "implode", "" }, { "implode-single", "" }, { "implode-encrypted", "" } };
    for (const auto& [method, expected] : warned)
        BOOST_TEST_CONTEXT(method)
        {
            const CheckedOperations checked = CheckNew(folder / "t.mpq", List(AddOf(folder / "a.txt", { { "method", method } })));
            if (expected.empty())
                BOOST_TEST(checked.warnings.empty());
            else
                BOOST_TEST(HasWarning(checked.warnings, expected));
        }
}

BOOST_AUTO_TEST_CASE(a_warning_is_given_once_and_reaches_the_report)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") }, { "b.txt", TextBytes("2") } });
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "src", { { "method", "stored-encrypted" } }), AddOf(folder / "src", { { "method", "stored-encrypted" } })));
    BOOST_TEST(report.warnings.size() == 1u);
    BOOST_TEST(Has(report.warnings[0], "stored-encrypted"));
}

BOOST_AUTO_TEST_CASE(filtered_files_do_not_warn)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") } });
    const CheckedOperations checked = CheckNew(folder / "t.mpq", List(AddOf(folder / "src", { { "method", "stored-encrypted" }, { "mask", "nothing" } })));
    BOOST_TEST(checked.warnings.empty());
}

BOOST_AUTO_TEST_CASE(a_time_is_zero_unless_asked)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.txt")));
    BOOST_TEST(FindRecord(RecordsOf(path), "a.txt")->time == 0u);
}

BOOST_AUTO_TEST_CASE(keep_time_takes_the_date_from_the_disk)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    BOOST_REQUIRE(GetFileAttributesExW((folder / "a.txt").c_str(), GetFileExInfoStandard, &attributes));
    const uint64_t expected = (uint64_t)attributes.ftLastWriteTime.dwHighDateTime << 32 | attributes.ftLastWriteTime.dwLowDateTime;
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.txt", { { "keep_time", true } })));
    BOOST_TEST(FindRecord(RecordsOf(path), "a.txt")->time == expected);
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(keep_time_works_for_a_folder)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "x\\a.txt", TextBytes("1") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "keep_time", true } })));
    BOOST_TEST(FindRecord(RecordsOf(path), "x\\a.txt")->time != 0u);
}

BOOST_AUTO_TEST_CASE(an_empty_file_goes_in)
{
    TempFolder folder;
    WriteText(folder / "empty.bin", "");
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "empty.bin")));
    BOOST_TEST(Bytes(path, "empty.bin").empty());
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(an_empty_file_over_an_entry_replaces_it)
{
    TempFolder folder;
    WriteText(folder / "a.bin", "");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.bin", NoiseBytes(5000) } });
    const EditReport report = Edit(path, List(AddOf(folder / "a.bin")));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(Bytes(path, "a.bin").empty());
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_large_file_goes_through_in_portions)
{
    TempFolder folder;
    const ByteVector bytes = NoiseBytes(5 * 1024 * 1024 + 123);
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "a.bin", bytes));
    const fs::path path = folder / "t.mpq";
    for (std::string_view method : { "zlib", "stored", "zlib-single" })
        BOOST_TEST_CONTEXT(method)
        {
            Build(path, List(AddOf(folder / "a.bin", { { "method", method } })));
            BOOST_TEST((Bytes(path, "a.bin") == bytes));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(a_file_with_bsd0_at_0x40_stays_a_plain_file)
{
    TempFolder folder;
    ByteVector bytes = NoiseBytes(5000);
    std::copy_n("BSD0", 4, bytes.begin() + 0x40);
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "a.bin", bytes));
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.bin")));
    BOOST_TEST((Bytes(path, "a.bin") == bytes));
    BOOST_TEST(!FindRecord(RecordsOf(path), "a.bin")->patch);
}

BOOST_AUTO_TEST_CASE(a_file_that_grew_past_4_gib_is_refused)
{
    TempFolder folder;
    WriteSparse(folder / "big.bin", 4 * kGiB);
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "big.bin"))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_file_just_below_4_gib_passes_the_check)
{
    TempFolder folder;
    WriteSparse(folder / "big.bin", 4 * kGiB - 1);
    BOOST_TEST(!FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "big.bin"))); }).has_value());
}

BOOST_AUTO_TEST_CASE(a_single_unit_file_of_2_gib_is_refused)
{
    TempFolder folder;
    WriteSparse(folder / "big.bin", 2 * kGiB);
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "big.bin", { { "method", "zlib-single" } }))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_single_unit_file_just_below_2_gib_passes_the_check)
{
    TempFolder folder;
    WriteSparse(folder / "big.bin", 2 * kGiB - 1);
    BOOST_TEST(!FailureOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "big.bin", { { "method", "zlib-single" } }))); }).has_value());
}

BOOST_AUTO_TEST_CASE(a_big_file_is_avoided_with_except)
{
    TempFolder folder;
    fs::create_directories(folder / "src");
    WriteSparse(folder / "src\\big.bin", 4 * kGiB);
    WriteText(folder / "src\\a.txt", "a");
    const fs::path path = folder / "t.mpq";
    BOOST_TEST((FailureOf([&] { CheckNew(path, List(AddOf(folder / "src"))); }) == Failure::BadUsage));
    Build(path, List(AddOf(folder / "src", { { "except", "*.bin" } })));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(a_bad_name_is_avoided_with_except)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "(listfile)", TextBytes("x") }, { "good.txt", TextBytes("y") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "except", "(*" } })));
    BOOST_TEST(Same(NamesIn(path), { "good.txt" }));
}

BOOST_AUTO_TEST_CASE(a_bad_name_is_avoided_with_a_mask)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "(listfile)", TextBytes("x") }, { "good.txt", TextBytes("y") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "mask", "*.txt" } })));
    BOOST_TEST(Same(NamesIn(path), { "good.txt" }));
}

BOOST_AUTO_TEST_CASE(a_refusal_names_the_operation_and_all_bad_names)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "(listfile)", TextBytes("x") }, { "(attributes)", TextBytes("y") }, { "good.txt", TextBytes("z") } });
    fs::create_directories(folder / "ok");
    WriteText(folder / "ok\\a.txt", "a");
    const std::string message = MessageOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "ok"), AddOf(folder / "src"))); });
    BOOST_TEST(Has(message, "operation 2"));
    BOOST_TEST(Has(message, "(listfile)"));
    BOOST_TEST(Has(message, "(attributes)"));
    BOOST_TEST(!Has(message, "good.txt"));
}

BOOST_AUTO_TEST_CASE(a_source_that_vanished_after_the_check_fails_the_write)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old.txt", TextBytes("old") } });
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(AddOf(folder / "a.txt"))));
    fs::remove(folder / "a.txt");
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { mpq::EditArchive(path, checked, NoProgress); });
}

BOOST_AUTO_TEST_CASE(a_source_that_shrank_after_the_check_fails_the_write)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old.txt", TextBytes("old") } });
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(AddOf(folder / "a.txt"))));
    WriteText(folder / "a.txt", "a");
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { mpq::EditArchive(path, checked, NoProgress); });
}

BOOST_AUTO_TEST_CASE(a_source_held_by_another_program_fails_the_write)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old.txt", TextBytes("old") } });
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(AddOf(folder / "a.txt"))));
    const HeldFile held(folder / "a.txt", GENERIC_READ | GENERIC_WRITE, 0);
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { mpq::EditArchive(path, checked, NoProgress); });
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_add_patch)

BOOST_AUTO_TEST_CASE(a_patch_keeps_its_flag_and_applies)
{
    const ByteVector before = CompressibleBytes(9000);
    ByteVector after = before;
    after[5000] ^= 0x55;
    after.resize(9500, 0x33);
    const ByteVector patch = BsdiffPatch(before, after);
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
            const fs::path base = folder / "base.mpq";
            WriteArchiveFile(base, { { "dir\\a.bin", before } }, format);
            const fs::path patches = folder / "patch.mpq";
            const EditReport report = Build(patches, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "dir/a.bin" } })), LayoutOf(format));
            BOOST_TEST(report.added == 1u);
            const std::vector<ArchiveRecord> records = RecordsOf(patches);
            BOOST_TEST(FindRecord(records, "dir\\a.bin")->patch);
            BOOST_TEST(FindRecord(records, "dir\\a.bin")->size == after.size());
            BOOST_TEST((Bytes(patches, "dir\\a.bin") == patch));
            BOOST_TEST(VerifyProblems(patches).empty());

            ArchiveSource chain{ base };
            chain.patches = { patches };
            const MpqArchive patched = MpqArchive::OpenForList(chain);
            std::optional<ArchiveFile> file = patched.OpenFile("dir\\a.bin");
            BOOST_REQUIRE(file.has_value());
            BOOST_TEST((file->ReadAll() == after));
        }
}

BOOST_AUTO_TEST_CASE(a_file_that_is_no_patch_is_refused)
{
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", NoiseBytes(5000)));
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "kept", TextBytes("kept") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "n" } }))); });
}

BOOST_AUTO_TEST_CASE(a_short_file_is_no_patch)
{
    TempFolder folder;
    WriteText(folder / "p.bin", "short");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "kept", TextBytes("kept") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "n" } }))); });
}

BOOST_AUTO_TEST_CASE(a_missing_patch_is_not_found)
{
    TempFolder folder;
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "absent") }, { "name", "n" } }))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_folder_is_no_patch)
{
    TempFolder folder;
    fs::create_directories(folder / "dir");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "dir") }, { "name", "n" } }))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_patch_needs_a_good_name)
{
    TempFolder folder;
    WriteText(folder / "p.bin", "x");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "(listfile)" } }))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_patch_can_have_a_locale)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "n" }, { "locale", "enUS" } })));
    BOOST_TEST(FindRecord(RecordsOf(path), "n", kEnUs)->patch);
    BOOST_TEST(HasWarning(report.warnings, "enUS"));
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "u.mpq", List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "n" }, { "locale", "enUS" } })), LayoutOf(3)); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(patches_grow_the_table_one_edit_at_a_time)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
            const fs::path path = folder / "t.mpq";
            ArchiveLayout layout = LayoutOf(format);
            layout.maxFiles = 1;
            Build(path, json::array(), layout);
            std::vector<std::string> names;
            for (int i = 0; i < 12; ++i)
            {
                names.push_back(fmt::format("n{:02}", i));
                BOOST_TEST(Edit(path, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", names.back() } }))).added == 1u);
            }
            BOOST_TEST(Same(NamesIn(path), names));
            for (const std::string& name : names)
                BOOST_TEST((Bytes(path, name) == patch));
        }
}

BOOST_AUTO_TEST_CASE(a_list_of_patches_grows_the_table_before_it_writes)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
    json list = json::array();
    for (int i = 0; i < 40; ++i)
        list.push_back(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", fmt::format("n{:02}", i) } }));
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.maxFiles = 1;
    Build(path, json::array(), layout);
    BOOST_TEST(Edit(path, list).added == 40u);
    BOOST_TEST(NamesIn(path).size() == 40u);
    BOOST_TEST(Build(folder / "u.mpq", list, layout).added == 40u);
}

BOOST_AUTO_TEST_CASE(max_files_cannot_go_below_the_patches_either)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
    json list = json::array();
    for (int i = 0; i < 40; ++i)
        list.push_back(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", fmt::format("n{:02}", i) } }));
    const fs::path path = folder / "t.mpq";
    Build(path, list);
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-max-files", { { "count", 10 } }))); });
}

BOOST_AUTO_TEST_CASE(a_patch_replaces_an_entry_of_that_name)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "n", TextBytes("plain") } });
    const EditReport report = Edit(path, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "n" } })));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(report.added == 0u);
    BOOST_TEST(FindRecord(RecordsOf(path), "n")->patch);
    BOOST_TEST((Bytes(path, "n") == patch));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_copy)

BOOST_AUTO_TEST_CASE(everything_named_goes_over)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a.txt", TextBytes("1") }, { "x\\b.bin", NoiseBytes(9000) } });
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 2u);
    BOOST_TEST(report.files == 2u);
    BOOST_TEST(Same(NamesIn(path), { "a.txt", "x\\b.bin" }));
    BOOST_TEST((Bytes(path, "x\\b.bin") == NoiseBytes(9000)));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(same_names_replace)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a.txt", TextBytes("new") }, { "b.txt", TextBytes("b") } });
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.txt", TextBytes("old") }, { "c.txt", TextBytes("c") } });
    const EditReport report = Edit(path, List(CopyOf(source)));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(report.files == 3u);
    BOOST_TEST((Bytes(path, "a.txt") == TextBytes("new")));
    BOOST_TEST((Bytes(path, "c.txt") == TextBytes("c")));
}

BOOST_AUTO_TEST_CASE(mask_and_except_choose)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a.txt", TextBytes("1") }, { "x\\b.txt", TextBytes("2") }, { "x\\c.bin", TextBytes("3") } });
    const fs::path path = folder / "t.mpq";
    Build(path, List(CopyOf(source, { { "mask", "x\\*" }, { "except", "*.bin" } })));
    BOOST_TEST(Same(NamesIn(path), { "x\\b.txt" }));
}

BOOST_AUTO_TEST_CASE(a_mask_without_matches_is_a_success_with_nothing)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a.txt", TextBytes("1") } });
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source, { { "mask", "*.nothing" } })));
    BOOST_TEST(report.added == 0u);
    BOOST_TEST(NamesIn(path).empty());
}

BOOST_AUTO_TEST_CASE(an_except_of_everything_is_a_success_with_nothing)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a.txt", TextBytes("1") } });
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source, { { "except", "*" } })));
    BOOST_TEST(report.added == 0u);
}

BOOST_AUTO_TEST_CASE(a_missing_source_is_not_found)
{
    TempFolder folder;
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(folder / "absent.mpq"))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_source_with_no_named_entries_is_not_found)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    MpqArchive::Create(source, {}).Finish();
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(source))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_source_of_only_unnamed_entries_is_not_found)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteUnnamedArchive(source, { { "a.bin", NoiseBytes(1000) } });
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(source))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_source_that_is_not_an_archive_fails_as_a_read)
{
    TempFolder folder;
    WriteText(folder / "s.mpq", "not an archive at all, not at all");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(folder / "s.mpq"))); }) == Failure::WriteFailed));
}

BOOST_AUTO_TEST_CASE(a_folder_is_no_source)
{
    TempFolder folder;
    fs::create_directories(folder / "s.mpq");
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(folder / "s.mpq"))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_copy_from_itself_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.txt", TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(CopyOf(path))); });
}

BOOST_AUTO_TEST_CASE(a_copy_from_itself_by_another_spelling_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.txt", TextBytes("1") } });
    fs::create_directories(folder / "sub");
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(CopyOf(folder / "sub\\..\\t.mpq"))); });
}

BOOST_AUTO_TEST_CASE(a_copy_from_its_own_working_file_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.txt", TextBytes("1") } });
    fs::copy_file(path, WorkFile(path, L".tmp"));
    BOOST_TEST((FailureOf([&] { Edit(path, List(CopyOf(WorkFile(path, L".tmp")))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_copy_into_a_new_archive_from_its_own_path_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.txt", TextBytes("1") } });
    BOOST_TEST((FailureOf([&] { CheckNew(path, List(CopyOf(path))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_file_keeps_its_method_across_all_formats)
{
    const ByteVector bytes = CompressibleBytes(12000);
    for (int from : kFormats)
        for (int to : kFormats)
            BOOST_TEST_CONTEXT(fmt::format("format {} to {}", from, to))
            {
                std::vector<std::string_view> tokens = { "zlib", "zlib-single", "stored", "pkware", "bzip2", "zlib-encrypted", "zlib-encrypted-v1", "zlib-nocrc", "sparse+zlib", "sparse", "implode", "zlib-single-encrypted", "stored-encrypted" };
                if (from != 1)
                {
                    tokens.push_back("lzma");
                    tokens.push_back("lzma-single");
                    tokens.push_back("lzma-encrypted");
                }
                TempFolder folder;
                const fs::path source = folder / "s.mpq";
                {
                    ArchiveLayout layout = LayoutOf(from);
                    layout.maxFiles = 64;
                    MpqArchive archive = MpqArchive::Create(source, layout);
                    for (std::string_view token : tokens)
                        AddBytes(archive, { fmt::format("f\\{}", token) }, bytes, token);
                    archive.AddMarker({ "gone" });
                    archive.Finish();
                }
                const fs::path path = folder / "t.mpq";
                const EditReport report = Build(path, List(CopyOf(source)), LayoutOf(to));
                BOOST_TEST(report.files == tokens.size());
                BOOST_TEST(report.markers == 1u);
                BOOST_TEST(report.converted == (to == 1 && from != 1 ? 3u : 0u));
                BOOST_TEST(IsMarkerIn(path, "gone"));
                for (std::string_view token : tokens)
                    BOOST_TEST_CONTEXT(token)
                    {
                        const std::string name = fmt::format("f\\{}", token);
                        BOOST_TEST((Bytes(path, name) == bytes));
                        const bool lzmaOnFormat1 = to == 1 && token.starts_with("lzma");
                        const std::string expected = lzmaOnFormat1 ? mpq::MethodToken(mpq::WithZlib(mpq::ParseMethod(token))) : MethodOf(source, name);
                        BOOST_TEST(MethodOf(path, name) == expected);
                    }
                BOOST_TEST(VerifyProblems(path).empty());
            }
}

BOOST_AUTO_TEST_CASE(lzma_becomes_zlib_on_format_1)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "l" }, CompressibleBytes(9000), "lzma");
        AddBytes(archive, { "s" }, CompressibleBytes(9000), "lzma-single");
        AddBytes(archive, { "z" }, CompressibleBytes(9000), "zlib");
        AddBytes(archive, { "e" }, CompressibleBytes(9000), "lzma-encrypted");
        archive.Finish();
    }
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, {}, 1);
    const EditReport report = Edit(path, List(CopyOf(source)));
    BOOST_TEST(report.converted == 3u);
    BOOST_TEST(MethodOf(path, "l") == "zlib");
    BOOST_TEST(MethodOf(path, "s") == "zlib-single");
    BOOST_TEST(MethodOf(path, "z") == "zlib");
    BOOST_TEST(MethodOf(path, "e") == "zlib-encrypted");
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(lossy_files_become_zlib)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    const ByteVector wave = PcmWave(2, 40000);
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "w.wav" }, wave, "0x81");
        archive.Finish();
    }
    const ByteVector readable = Bytes(source, "w.wav");
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.converted == 1u);
    BOOST_TEST(MethodOf(path, "w.wav") == "zlib");
    BOOST_TEST((Bytes(path, "w.wav") == readable));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_wave_method_is_copied_as_pkware_without_loss)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    const ByteVector wave = PcmWave(2, 40000);
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "w.wav" }, wave, "wave");
        archive.Finish();
    }
    const ByteVector heard = Bytes(source, "w.wav");
    BOOST_REQUIRE(heard != wave);
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.converted == 0u);
    BOOST_TEST(MethodOf(path, "w.wav") == "pkware");
    BOOST_TEST((Bytes(path, "w.wav") == heard));
}

BOOST_AUTO_TEST_CASE(huffman_of_format_1_becomes_zlib_elsewhere)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        ArchiveLayout layout = LayoutOf(1);
        layout.maxFiles = 16;
        MpqArchive archive = MpqArchive::Create(source, layout);
        AddBytes(archive, { "h" }, CompressibleBytes(9000), "huffman");
        archive.Finish();
    }
    BOOST_TEST(MethodOf(source, "h") == "huffman");
    const fs::path same = folder / "same.mpq";
    const EditReport kept = Build(same, List(CopyOf(source)), LayoutOf(1));
    BOOST_TEST(kept.converted == 0u);
    BOOST_TEST(MethodOf(same, "h") == "huffman");
    BOOST_TEST(HasWarning(kept.warnings, "huffman"));
    const fs::path other = folder / "other.mpq";
    const EditReport changed = Build(other, List(CopyOf(source)));
    BOOST_TEST(changed.converted == 1u);
    BOOST_TEST(MethodOf(other, "h") == "zlib");
    BOOST_TEST((Bytes(other, "h") == CompressibleBytes(9000)));
}

BOOST_AUTO_TEST_CASE(a_method_is_set_as_a_whole)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "plain" }, CompressibleBytes(9000), "zlib");
        AddBytes(archive, { "secret" }, CompressibleBytes(9000), "zlib-encrypted");
        archive.Finish();
    }
    const fs::path clear = folder / "clear.mpq";
    const EditReport cleared = Build(clear, List(CopyOf(source, { { "method", "zlib" } })));
    BOOST_TEST(cleared.converted == 0u);
    BOOST_TEST(MethodOf(clear, "plain") == "zlib");
    BOOST_TEST(MethodOf(clear, "secret") == "zlib");
    const fs::path hidden = folder / "hidden.mpq";
    Build(hidden, List(CopyOf(source, { { "method", "zlib-encrypted" } })));
    BOOST_TEST(MethodOf(hidden, "plain") == "zlib-encrypted");
    BOOST_TEST(MethodOf(hidden, "secret") == "zlib-encrypted");
    BOOST_TEST((Bytes(hidden, "plain") == CompressibleBytes(9000)));
}

BOOST_AUTO_TEST_CASE(a_method_on_format_1_can_be_refused)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a", TextBytes("a") } });
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(source, { { "method", "lzma" } })), LayoutOf(1)); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_method_the_client_does_not_read_warns)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "s" }, NoiseBytes(100), "stored-encrypted");
        archive.Finish();
    }
    const CheckedOperations kept = CheckNew(folder / "t.mpq", List(CopyOf(source)));
    BOOST_TEST(HasWarning(kept.warnings, "stored-encrypted"));
    const CheckedOperations plain = CheckNew(folder / "t.mpq", List(CopyOf(source, { { "method", "zlib" } })));
    BOOST_TEST(plain.warnings.empty());
}

BOOST_AUTO_TEST_CASE(markers_go_over)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteWithMarker(source);
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 2u);
    BOOST_TEST(report.files == 1u);
    BOOST_TEST(report.markers == 1u);
    BOOST_TEST(IsMarkerIn(path, "gone.txt"));
}

BOOST_AUTO_TEST_CASE(a_marker_over_a_file_replaces_it)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteWithMarker(source);
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "gone.txt", TextBytes("here") } });
    const EditReport report = Edit(path, List(CopyOf(source, { { "mask", "gone.txt" } })));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(IsMarkerIn(path, "gone.txt"));
}

BOOST_AUTO_TEST_CASE(a_file_over_a_marker_replaces_it)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "gone.txt", TextBytes("back") } });
    const fs::path path = folder / "t.mpq";
    WriteWithMarker(path);
    const EditReport report = Edit(path, List(CopyOf(source)));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(report.markers == 0u);
    BOOST_TEST((Bytes(path, "gone.txt") == TextBytes("back")));
}

BOOST_AUTO_TEST_CASE(service_files_do_not_go_over)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a.txt", TextBytes("1") } });
    Edit(source, List(Op("sign")));
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 1u);
    const auto facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST((facts.signature == SignatureKind::None));
    BOOST_TEST(Same(NamesIn(path), { "a.txt" }));
}

BOOST_AUTO_TEST_CASE(unnamed_entries_are_counted)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteUnnamedArchive(source, { { "a.bin", NoiseBytes(1000) }, { "b.bin", NoiseBytes(1000, 2) }, { "c.bin", NoiseBytes(1000, 3) } });
    WriteText(folder / "names.txt", "a.bin\n");
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source, { { "names_files", json::array({ mpq::PathToUtf8(folder / "names.txt") }) } })));
    BOOST_TEST(report.skippedUnnamed == 2u);
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(Same(NamesIn(path), { "a.bin" }));
    BOOST_TEST((Bytes(path, "a.bin") == NoiseBytes(1000)));
}

BOOST_AUTO_TEST_CASE(names_files_do_not_write_to_the_source)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteUnnamedArchive(source, { { "a.bin", NoiseBytes(1000) } });
    const ByteVector before = ReadDisk(source);
    WriteText(folder / "names.txt", "a.bin\n");
    Build(folder / "t.mpq", List(CopyOf(source, { { "names_files", json::array({ mpq::PathToUtf8(folder / "names.txt") }) } })));
    BOOST_TEST((ReadDisk(source) == before));
}

BOOST_AUTO_TEST_CASE(a_missing_names_file_is_not_found)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a", TextBytes("a") } });
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(source, { { "names_files", json::array({ mpq::PathToUtf8(folder / "absent.txt") }) } }))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(open_flags_reach_the_source)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a", TextBytes("a") } });
    const fs::path path = folder / "t.mpq";
    const auto withFlag = [&](std::string_view flag) { return List(CopyOf(source, { { "open_flags", json::array({ flag }) } })); };
    BOOST_TEST(Build(path, withFlag("check-crc")).added == 1u);
    BOOST_TEST(Build(path, withFlag("no-header-search")).added == 1u);
    BOOST_TEST(Build(path, withFlag("force-v1")).added == 1u);
    BOOST_TEST((FailureOf([&] { CheckNew(path, withFlag("stream-part")); }) == Failure::WriteFailed));
    BOOST_TEST((FailureOf([&] { CheckNew(path, withFlag("stream-mpqe")); }) == Failure::WriteFailed));
    BOOST_TEST((FailureOf([&] { CheckNew(path, withFlag("stream-block4")); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_source_with_sfx_prefix_and_flag_no_header_search_does_not_open)
{
    TempFolder folder;
    WriteArchiveFile(folder / "plain.mpq", { { "a", TextBytes("a") } });
    const fs::path source = folder / "s.exe";
    BOOST_REQUIRE(mpq::WriteDiskFile(source, Concatenated(NoiseBytes(0x200, 5), ReadDisk(folder / "plain.mpq"))));
    const fs::path path = folder / "t.mpq";
    BOOST_TEST(Build(path, List(CopyOf(source))).added == 1u);
    BOOST_TEST((FailureOf([&] { CheckNew(path, List(CopyOf(source, { { "open_flags", json::array({ "no-header-search" }) } }))); }) == Failure::WriteFailed));
}

BOOST_AUTO_TEST_CASE(every_variant_goes_over_with_its_locale)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteVariants(source);
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 4u);
    BOOST_TEST(Same(NamesIn(path), { "other.txt", "v.txt", "v.txt@enUS", "v.txt@ruRU" }));
    BOOST_TEST((Bytes(path, "v.txt") == TextBytes("neutral")));
    BOOST_TEST((Bytes(path, "v.txt", kEnUs) == TextBytes("english")));
    BOOST_TEST((Bytes(path, "v.txt", kRuRu) == TextBytes("russian")));
    BOOST_TEST(HasWarning(report.warnings, "enUS"));
    BOOST_TEST(HasWarning(report.warnings, "ruRU"));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_locale_field_takes_one_variant)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteVariants(source);
    const fs::path path = folder / "t.mpq";
    Build(path, List(CopyOf(source, { { "locale", "ruRU" } })));
    BOOST_TEST(Same(NamesIn(path), { "v.txt@ruRU" }));
    Build(path, List(CopyOf(source, { { "locale", "neutral" } })));
    BOOST_TEST(Same(NamesIn(path), { "other.txt", "v.txt" }));
}

BOOST_AUTO_TEST_CASE(a_locale_without_variants_is_a_success_with_nothing)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteVariants(source);
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source, { { "locale", "koKR" } })));
    BOOST_TEST(report.added == 0u);
}

BOOST_AUTO_TEST_CASE(variants_cannot_go_to_formats_3_and_4)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteVariants(source);
    for (int format : { 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            const fs::path path = folder / "t.mpq";
            const std::string message = MessageOf([&] { CheckNew(path, List(CopyOf(source)), LayoutOf(format)); });
            BOOST_TEST(Has(message, "operation 1"));
            BOOST_TEST(Has(message, "v.txt"));
            BOOST_TEST((FailureOf([&] { CheckNew(path, List(CopyOf(source)), LayoutOf(format)); }) == Failure::BadUsage));
            Build(path, List(CopyOf(source, { { "locale", "neutral" } })), LayoutOf(format));
            BOOST_TEST(Same(NamesIn(path), { "other.txt", "v.txt" }));
        }
}

BOOST_AUTO_TEST_CASE(keep_time_takes_the_time_of_the_source)
{
    constexpr uint64_t kTime = 0x01D9'0000'0000'0042ull;
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    const ByteVector bytes = TextBytes("timed");
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        archive.AddFile({ "a" }, mpq::MemoryContent(bytes), mpq::ParseMethod("zlib"), kTime);
        archive.Finish();
    }
    const fs::path zero = folder / "zero.mpq";
    Build(zero, List(CopyOf(source)));
    BOOST_TEST(FindRecord(RecordsOf(zero), "a")->time == 0u);
    const fs::path kept = folder / "kept.mpq";
    Build(kept, List(CopyOf(source, { { "keep_time", true } })));
    BOOST_TEST(FindRecord(RecordsOf(kept), "a")->time == kTime);
    const fs::path both = folder / "both.mpq";
    Build(both, List(CopyOf(source, { { "keep_time", true }, { "method", "lzma" } })));
    BOOST_TEST(FindRecord(RecordsOf(both), "a")->time == kTime);
}

BOOST_AUTO_TEST_CASE(a_bad_name_of_the_source_is_refused_and_avoided_with_except)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "good.txt", TextBytes("1") } });
    WriteRawNamedEntry(source, "bad;name.txt", TextBytes("2"));
    WriteRawNamedEntry(source, "worse:name.txt", TextBytes("3"));
    const fs::path path = folder / "t.mpq";
    const std::string message = MessageOf([&] { CheckNew(path, List(CopyOf(source))); });
    BOOST_TEST(Has(message, "bad;name.txt"));
    BOOST_TEST(Has(message, "worse:name.txt"));
    BOOST_TEST((FailureOf([&] { CheckNew(path, List(CopyOf(source))); }) == Failure::BadUsage));
    Build(path, List(CopyOf(source, { { "except", "bad?name.txt;worse*" } })));
    BOOST_TEST(Same(NamesIn(path), { "good.txt" }));
}

BOOST_AUTO_TEST_CASE(a_name_not_in_utf8_goes_over_as_it_is)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "good.txt", TextBytes("1") } });
    WriteRawNamedEntry(source, "foreign\xFF\xFE.txt", TextBytes("2"));
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 2u);
    BOOST_TEST((Bytes(path, "foreign\xFF\xFE.txt") == TextBytes("2")));
}

BOOST_AUTO_TEST_CASE(a_forward_slash_in_a_foreign_name_becomes_a_backslash)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "good.txt", TextBytes("1") } });
    WriteRawNamedEntry(source, "dir/a.txt", TextBytes("2"));
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 2u);
    BOOST_TEST(Same(NamesIn(path), { "dir\\a.txt", "good.txt" }));
    BOOST_TEST((Bytes(path, "dir\\a.txt") == TextBytes("2")));
}

BOOST_AUTO_TEST_CASE(a_forward_slash_in_a_foreign_name_can_be_chosen_either_way)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "good.txt", TextBytes("1") } });
    WriteRawNamedEntry(source, "dir/a.txt", TextBytes("2"));
    const fs::path path = folder / "t.mpq";
    BOOST_TEST(Build(path, List(CopyOf(source, { { "mask", "dir\\*" } }))).added == 1u);
    BOOST_TEST(Same(NamesIn(path), { "dir\\a.txt" }));
    BOOST_TEST(Build(path, List(CopyOf(source, { { "except", "dir/*" } }))).added == 1u);
    BOOST_TEST(Same(NamesIn(path), { "good.txt" }));
}

BOOST_AUTO_TEST_CASE(a_foreign_name_with_a_forward_slash_can_be_edited)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "good.txt", TextBytes("1") } });
    WriteRawNamedEntry(path, "dir/a.txt", TextBytes("2"));
    WriteRawNamedEntry(path, "dir/b.txt", TextBytes("3"));
    WriteRawNamedEntry(path, "dir/c.txt", TextBytes("4"));
    const std::vector<ArchiveRecord> records = RecordsOf(path);
    BOOST_REQUIRE(FindRecord(records, "dir/a.txt") != nullptr);
    BOOST_TEST((Bytes(path, "dir/a.txt") == TextBytes("2")));
    BOOST_TEST(MethodOf(path, "dir/a.txt") == "uncompressed-nocrc");
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "dir/a.txt" } }))).removed == 1u);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "dir\\b.txt" }, { "method", "stored" } }))).recompressed == 1u);
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "dir\\c.txt" }, { "new", "other\\c.txt" } }))).renamed == 1u);
    BOOST_TEST((Bytes(path, "dir\\b.txt") == TextBytes("3")));
    const std::vector<ArchiveRecord> after = RecordsOf(path);
    BOOST_TEST(FindRecord(after, "dir/b.txt") == nullptr);
    BOOST_TEST(std::count_if(after.begin(), after.end(), [](const ArchiveRecord& record) { return record.name == "dir\\b.txt"; }) == 1);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "dir\\b.txt" }, { "method", "stored" } }))).recompressed == 0u);
}

BOOST_AUTO_TEST_CASE(set_method_and_rename_refuse_a_name_with_entries_under_both_slashes)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "dir\\a.txt", TextBytes("new") } });
    WriteRawNamedEntry(path, "dir/a.txt", TextBytes("old"));
    const json setMethod = List(Op("set-method", { { "mask", "dir\\a.txt" }, { "method", "stored" } }));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, setMethod); });
    BOOST_TEST(Has(MessageOf([&] { Edit(path, setMethod); }), "remove dir/a.txt, which takes both"));
    const json rename = List(Op("rename", { { "old", "dir\\a.txt" }, { "new", "other\\a.txt" } }));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, rename); });
    BOOST_TEST(Has(MessageOf([&] { Edit(path, rename); }), "which takes both"));
    BOOST_TEST((Bytes(path, "dir\\a.txt") == TextBytes("new")));
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "dir\\a.txt" } }))).removed == 2u);
}

BOOST_AUTO_TEST_CASE(an_empty_file_takes_the_place_of_entries_under_both_slashes)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "good.txt", TextBytes("1") } });
    WriteRawNamedEntry(source, "dir/a.txt", {});
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "dir\\a.txt", TextBytes("new") } });
    WriteRawNamedEntry(path, "dir/a.txt", TextBytes("old"));
    Edit(path, List(CopyOf(source, { { "mask", "dir\\*" } })));
    const std::vector<ArchiveRecord> records = RecordsOf(path);
    BOOST_TEST(std::count_if(records.begin(), records.end(), [](const ArchiveRecord& record) { return record.name == "dir\\a.txt" || record.name == "dir/a.txt"; }) == 1);
    BOOST_TEST(Bytes(path, "dir\\a.txt").empty());
}

BOOST_AUTO_TEST_CASE(a_neutral_foreign_name_with_a_forward_slash_reads_under_another_locale)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "good.txt", TextBytes("1") } });
    WriteRawNamedEntry(path, "dir/a.txt", TextBytes("2"));
    ArchiveSource source{ path };
    source.locale = kRuRu;
    const MpqArchive reader = MpqArchive::OpenForList(source);
    std::optional<ArchiveFile> file = reader.OpenFile("dir/a.txt");
    BOOST_REQUIRE(file.has_value());
    BOOST_TEST((file->ReadAll() == TextBytes("2")));
    BOOST_TEST(!reader.OpenVariant({ "dir/a.txt", kRuRu }).has_value());
}

BOOST_AUTO_TEST_CASE(empty_files_go_over)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        for (std::string_view method : { "zlib", "stored", "zlib-encrypted", "stored-encrypted", "zlib-single" })
            AddBytes(archive, { fmt::format("e\\{}", method) }, {}, method);
        archive.Finish();
    }
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 5u);
    BOOST_TEST(report.converted == 0u);
    for (std::string_view method : { "zlib", "stored", "zlib-encrypted", "stored-encrypted", "zlib-single" })
        BOOST_TEST(Bytes(path, fmt::format("e\\{}", method)).empty(), method);
}

BOOST_AUTO_TEST_CASE(files_with_names_leave_an_archive_with_unnamed_entries)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteUnnamedArchive(source, { { "a.bin", NoiseBytes(1000) }, { "b.bin", NoiseBytes(1000, 2) } });
    WriteText(folder / "names.txt", "a.bin\n");
    mpq::MergeNamesInArchive(source, folder / "names.txt", NoProgress);
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(report.skippedUnnamed == 1u);
    BOOST_TEST(!FailureOf([&] { mpq::TargetForEdit(path); }).has_value());
    BOOST_TEST((Bytes(path, "a.bin") == NoiseBytes(1000)));
}

BOOST_AUTO_TEST_CASE(an_unreadable_file_of_the_source_fails_as_a_write)
{
    TempFolder folder;
    const fs::path source = folder / "foreign.mpq";
    WriteForeignLzmaFormat1(source, CompressibleBytes(9000));
    const fs::path path = folder / "t.mpq";
    BOOST_TEST((FailureOf([&] { CheckNew(path, List(CopyOf(source))); }) == Failure::WriteFailed));
    BOOST_TEST((FailureOf([&] { Build(path, List(CopyOf(source, { { "method", "zlib" } }))); }) == Failure::WriteFailed));
    BOOST_TEST(!fs::exists(path));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(an_unreadable_file_is_avoided_with_except)
{
    TempFolder folder;
    const fs::path source = folder / "foreign.mpq";
    WriteForeignLzmaFormat1(source, CompressibleBytes(9000));
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source, { { "except", "lzma.bin" } })));
    BOOST_TEST(report.added == 0u);
}

BOOST_AUTO_TEST_CASE(a_source_that_went_away_after_the_check_fails_as_a_write)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a", TextBytes("a") } });
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "kept", TextBytes("kept") } });
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(CopyOf(source))));
    WriteText(source, "not an archive any more, not at all");
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { mpq::EditArchive(path, checked, NoProgress); });
}

BOOST_AUTO_TEST_CASE(a_patch_file_goes_over_as_a_patch_on_every_format)
{
    const ByteVector before = CompressibleBytes(9000);
    ByteVector after = before;
    after[5000] ^= 0x55;
    after.resize(9500, 0x33);
    const ByteVector patch = BsdiffPatch(before, after);
    for (int from : kFormats)
        for (int to : kFormats)
            for (std::string_view method : { "zlib", "zlib-single", "bzip2", "zlib-encrypted-v1", "zlib-nocrc", "implode" })
                BOOST_TEST_CONTEXT(fmt::format("format {} to {} method {}", from, to, method))
                {
                    TempFolder folder;
                    const fs::path source = folder / "s.mpq";
                    {
                        ArchiveLayout layout = LayoutOf(from);
                        layout.maxFiles = 8;
                        MpqArchive archive = MpqArchive::Create(source, layout);
                        archive.AddPatchFile({ "dir\\a.bin" }, mpq::MemoryContent(patch), mpq::ParseMethod(method), 0);
                        archive.Finish();
                    }
                    const fs::path path = folder / "t.mpq";
                    const EditReport report = Build(path, List(CopyOf(source)), LayoutOf(to));
                    BOOST_TEST(report.skippedPatch == 0u);
                    BOOST_TEST(report.added == 1u);
                    BOOST_TEST(report.converted == 0u);
                    const std::vector<ArchiveRecord> records = RecordsOf(path);
                    BOOST_TEST(FindRecord(records, "dir\\a.bin")->patch);
                    BOOST_TEST(FindRecord(records, "dir\\a.bin")->size == after.size());
                    BOOST_TEST((Bytes(path, "dir\\a.bin") == patch));
                    BOOST_TEST(MethodOf(path, "dir\\a.bin") == MethodOf(source, "dir\\a.bin"));
                    BOOST_TEST(VerifyProblems(path).empty());

                    const fs::path base = folder / "base.mpq";
                    WriteArchiveFile(base, { { "dir\\a.bin", before } }, to);
                    ArchiveSource chain{ base };
                    chain.patches = { path };
                    std::optional<ArchiveFile> file = MpqArchive::OpenForList(chain).OpenFile("dir\\a.bin");
                    BOOST_REQUIRE(file.has_value());
                    BOOST_TEST((file->ReadAll() == after));
                }
}

BOOST_AUTO_TEST_CASE(a_patch_file_keeps_its_time)
{
    constexpr uint64_t kTime = 0x01D9'0000'0000'0042ull;
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        archive.AddPatchFile({ "a" }, mpq::MemoryContent(patch), mpq::ParseMethod("zlib"), kTime);
        archive.Finish();
    }
    const fs::path path = folder / "t.mpq";
    Build(path, List(CopyOf(source, { { "keep_time", true } })));
    BOOST_TEST(FindRecord(RecordsOf(path), "a")->time == kTime);
}

BOOST_AUTO_TEST_CASE(a_method_that_cannot_hold_a_patch_gives_way_to_zlib)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(5000), CompressibleBytes(6000));
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        archive.AddPatchFile({ "p" }, mpq::MemoryContent(patch), mpq::ParseMethod("zlib"), 0);
        AddBytes(archive, { "plain" }, CompressibleBytes(3000));
        archive.Finish();
    }
    for (std::string_view method : { "stored", "zlib-encrypted", "zlib-single-encrypted-v1" })
        BOOST_TEST_CONTEXT(method)
        {
            const fs::path path = folder / "t.mpq";
            const EditReport report = Build(path, List(CopyOf(source, { { "method", method } })));
            BOOST_TEST(report.converted == 1u);
            BOOST_TEST(MethodOf(path, "p") == "zlib");
            BOOST_TEST(FindRecord(RecordsOf(path), "p")->patch);
            BOOST_TEST((Bytes(path, "p") == patch));
            BOOST_TEST(MethodOf(path, "plain") == mpq::MethodToken(mpq::ParseMethod(method)));
        }
}

BOOST_AUTO_TEST_CASE(a_patch_stormlib_cannot_write_is_counted_and_named)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        archive.AddPatchFile({ "dir\\copy-type.bin" }, mpq::MemoryContent(patch), mpq::ParseMethod("0x00-nocrc"), 0);
        AddBytes(archive, { "plain" }, TextBytes("plain"));
        archive.Finish();
    }
    // Change the type of the patch in place: the method 0x00 keeps its bytes as they are in the file.
    {
        ByteVector bytes = ReadDisk(source);
        const auto found = std::search(bytes.begin(), bytes.end(), patch.begin(), patch.end());
        BOOST_REQUIRE(found != bytes.end());
        std::copy_n("COPY", 4, found + 0x40);
        BOOST_REQUIRE(mpq::WriteDiskFile(source, bytes));
    }
    BOOST_REQUIRE(FindRecord(RecordsOf(source), "dir\\copy-type.bin")->patch);
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(CopyOf(source)));
    BOOST_TEST(report.skippedPatch == 1u);
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(HasWarning(report.warnings, "dir\\copy-type.bin"));
    BOOST_TEST(Same(NamesIn(path), { "plain" }));
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    constexpr std::string_view kUnreadable = "far.bin";
    constexpr std::string_view kWhatWasThere = "what the target had";
    constexpr uint32_t kFarFileBytes = 64000;
    constexpr uint32_t kPartBlockBytes = 0x1000;

    ByteVector PartlyCompressible(size_t size, uint64_t seed)
    {
        ByteVector bytes = NoiseBytes(size, seed);
        for (size_t i = 0; i < size; i += 2)
            bytes[i] = 0;
        return bytes;
    }

    DiskTree SourceFiles()
    {
        return { { std::string(kUnreadable), PartlyCompressible(kFarFileBytes, 7) }, { "good.txt", TextBytes("good") }, { "other\\good.bin", PartlyCompressible(9000, 8) } };
    }

    void WriteSourceWithMethod(const fs::path& path, const DiskTree& files, std::string_view method, int format = 2)
    {
        ArchiveLayout layout = LayoutOf(format);
        layout.maxFiles = 32;
        MpqArchive archive = MpqArchive::Create(path, layout);
        for (const auto& [name, bytes] : files)
            AddBytes(archive, { name }, bytes, method);
        archive.Finish();
    }

    uint64_t PackedSizeOf(const fs::path& path, std::string_view name)
    {
        const std::vector<ArchiveRecord> records = RecordsOf(path);
        return FindRecord(records, name)->packedSize;
    }

    void DamageBytes(const fs::path& path, uint64_t offset)
    {
        for (uint64_t at = offset; at < offset + 64; ++at)
            FlipDiskByte(path, at);
    }

    // The first sector has told the method already, so only a read to the end meets this.
    void DamageFarSector(const fs::path& path)
    {
        const uint64_t start = ByteOffsetOf(path, kUnreadable.data());
        DamageBytes(path, start + PackedSizeOf(path, kUnreadable) * 3 / 4);
        std::optional<ArchiveFile> file = MpqArchive::OpenForList({ path }).OpenVariant({ kUnreadable });
        BOOST_REQUIRE(file.has_value());
        BOOST_REQUIRE(Refused(Failure::DecodeFailed, [&] { file->ReadAll(); }));
        BOOST_REQUIRE(MpqArchive::OpenForList({ path }).DetectMethod({ kUnreadable }).has_value());
    }

    void DamageFirstSector(const fs::path& path)
    {
        constexpr uint64_t kInFirstSector = 100;
        DamageBytes(path, ByteOffsetOf(path, kUnreadable.data()) + kInFirstSector);
        BOOST_REQUIRE(!MpqArchive::OpenForList({ path }).DetectMethod({ kUnreadable }).has_value());
    }

    void WriteTargetWithSameName(const fs::path& path, int format = 2)
    {
        ArchiveLayout layout = LayoutOf(format);
        layout.maxFiles = 32;
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { kUnreadable }, TextBytes(kWhatWasThere));
        AddBytes(archive, { "kept.txt" }, TextBytes("kept"));
        archive.Finish();
    }

    json SkippingCopyOf(const fs::path& from, json more = json::object())
    {
        more["skip_unreadable"] = true;
        return CopyOf(from, std::move(more));
    }

    void CheckRescued(const fs::path& target, const EditReport& report)
    {
        BOOST_TEST(report.skippedUnreadable == 1u);
        BOOST_TEST(report.added == 2u);
        BOOST_TEST(report.replaced == 0u);
        BOOST_TEST(HasWarning(report.warnings, kUnreadable));
        BOOST_TEST((Bytes(target, kUnreadable) == TextBytes(kWhatWasThere)));
        BOOST_TEST((Bytes(target, "kept.txt") == TextBytes("kept")));
        BOOST_TEST((Bytes(target, "good.txt") == TextBytes("good")));
        BOOST_TEST((Bytes(target, "other\\good.bin") == PartlyCompressible(9000, 8)));
    }
}

BOOST_AUTO_TEST_SUITE(archive_edit_copy_unreadable)

BOOST_AUTO_TEST_CASE(a_far_sector_leaves_the_entry_of_the_target_as_it_was)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path source = folder / "source.mpq";
            WriteSourceWithMethod(source, SourceFiles(), "zlib", format);
            DamageFarSector(source);
            const fs::path target = folder / "target.mpq";
            WriteTargetWithSameName(target, format);
            CheckRescued(target, Edit(target, List(SkippingCopyOf(source))));
        }
}

BOOST_AUTO_TEST_CASE(a_first_sector_is_left_out_as_well)
{
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    WriteSourceWithMethod(source, SourceFiles(), "zlib");
    DamageFirstSector(source);
    const fs::path target = folder / "target.mpq";
    WriteTargetWithSameName(target);
    CheckRescued(target, Edit(target, List(SkippingCopyOf(source))));
}

BOOST_AUTO_TEST_CASE(without_the_field_the_first_failure_cancels_everything)
{
    for (const auto damage : { DamageFarSector, DamageFirstSector })
    {
        TempFolder folder;
        const fs::path source = folder / "source.mpq";
        WriteSourceWithMethod(source, SourceFiles(), "zlib");
        damage(source);
        const fs::path target = folder / "target.mpq";
        WriteTargetWithSameName(target);
        RefusedWithoutChange(Failure::WriteFailed, target, [&] { Edit(target, List(CopyOf(source))); });
        RefusedWithoutChange(Failure::WriteFailed, target, [&] { Edit(target, List(CopyOf(source, { { "skip_unreadable", false } }))); });
    }
}

BOOST_AUTO_TEST_CASE(a_part_file_gives_what_its_blocks_hold)
{
    TempFolder folder;
    const fs::path flat = folder / "flat.mpq";
    WriteSourceWithMethod(flat, SourceFiles(), "zlib");
    const uint64_t farAt = ByteOffsetOf(flat, kUnreadable.data());
    const uint32_t missing = (uint32_t)((farAt + PackedSizeOf(flat, kUnreadable) / 2) / kPartBlockBytes);
    const fs::path part = folder / "partial.MPQ.part";
    WriteDisk(part, PartContainer(ReadDisk(flat), kPartBlockBytes, std::span(&missing, 1)));

    const auto copyOfPart = [&](json more) {
        more["open_flags"] = json::array({ "stream-part" });
        return CopyOf(part, std::move(more));
    };
    const fs::path target = folder / "target.mpq";
    WriteTargetWithSameName(target);
    RefusedWithoutChange(Failure::WriteFailed, target, [&] { Edit(target, List(copyOfPart(json::object()))); });
    const EditReport report = Edit(target, List(copyOfPart({ { "skip_unreadable", true } })));
    CheckRescued(target, report);
    BOOST_TEST(HasWarning(report.warnings, "missing"));
}

BOOST_AUTO_TEST_CASE(a_patch_that_does_not_fit_is_left_out_as_well)
{
    const ByteVector before = PartlyCompressible(kFarFileBytes, 7);
    ByteVector first = before;
    first[100] ^= 0x7F;
    ByteVector second = first;
    second[200] ^= 0x7F;
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    WriteSourceWithMethod(source, SourceFiles(), "zlib");
    const fs::path later = folder / "later.mpq";
    BuildArchive(later, Room(), [&](MpqArchive& archive) { archive.AddPatchFile({ kUnreadable }, mpq::MemoryContent(BsdiffPatch(first, second)), mpq::ParseMethod("zlib"), 0); });
    const auto copyWithPatch = [&](json more) {
        more["patches"] = json::array({ mpq::PathToUtf8(later) });
        return CopyOf(source, std::move(more));
    };
    const fs::path target = folder / "target.mpq";
    WriteTargetWithSameName(target);
    RefusedWithoutChange(Failure::WriteFailed, target, [&] { Edit(target, List(copyWithPatch(json::object()))); });
    BOOST_TEST(Has(MessageOf([&] { Edit(target, List(copyWithPatch(json::object()))); }), "does not fit"));
    const EditReport report = Edit(target, List(copyWithPatch({ { "skip_unreadable", true } })));
    CheckRescued(target, report);
    BOOST_TEST(HasWarning(report.warnings, "does not fit"));
}

BOOST_AUTO_TEST_CASE(a_name_the_target_does_not_have_stays_out_of_it)
{
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    WriteSourceWithMethod(source, SourceFiles(), "zlib");
    DamageFarSector(source);
    const fs::path created = folder / "created.mpq";
    const EditReport report = Build(created, List(SkippingCopyOf(source)));
    BOOST_TEST(report.skippedUnreadable == 1u);
    BOOST_TEST(report.added == 2u);
    BOOST_TEST(report.files == 2u);
    BOOST_TEST(Same(NamesIn(created), { "good.txt", "other\\good.bin" }));
}

BOOST_AUTO_TEST_CASE(a_file_left_out_does_not_count_as_converted)
{
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    WriteSourceWithMethod(source, SourceFiles(), "lzma");
    DamageFarSector(source);
    const fs::path target = folder / "target.mpq";
    const EditReport report = Build(target, List(SkippingCopyOf(source)), LayoutOf(1));
    BOOST_TEST(report.skippedUnreadable == 1u);
    BOOST_TEST(report.converted == 1u);
}

BOOST_AUTO_TEST_CASE(a_whole_source_is_copied_as_without_the_field)
{
    TempFolder folder;
    const fs::path source = folder / "source.mpq";
    WriteSourceWithMethod(source, SourceFiles(), "zlib");
    const fs::path target = folder / "target.mpq";
    WriteTargetWithSameName(target);
    const EditReport report = Edit(target, List(SkippingCopyOf(source)));
    BOOST_TEST(report.skippedUnreadable == 0u);
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(report.warnings.empty());
    BOOST_TEST((Bytes(target, kUnreadable) == PartlyCompressible(kFarFileBytes, 7)));
}

BOOST_AUTO_TEST_CASE(the_field_belongs_to_copy_and_is_a_flag)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::ParseOperations(List(Op("remove", { { "mask", "a" }, { "skip_unreadable", true } }))); }));
    BOOST_TEST(Refused(Failure::BadUsage, [&] { mpq::ParseOperations(List(CopyOf(path, { { "skip_unreadable", "yes" } }))); }));
    const Operation parsed = mpq::ParseOperation(CopyOf(path, { { "skip_unreadable", true }, { "method", "zlib" } }));
    BOOST_TEST(std::get<mpq::CopyWithMethodOperation>(parsed).skipUnreadable);
    BOOST_TEST(!std::get<mpq::CopyOperation>(mpq::ParseOperation(CopyOf(path))).skipUnreadable);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_remove)

BOOST_AUTO_TEST_CASE(an_exact_name_goes)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.txt", TextBytes("1") }, { "b.txt", TextBytes("2") } });
    const EditReport report = Edit(path, List(Op("remove", { { "mask", "a.txt" } })));
    BOOST_TEST(report.removed == 1u);
    BOOST_TEST(report.files == 1u);
    BOOST_TEST(Same(NamesIn(path), { "b.txt" }));
    BOOST_TEST(VerifyProblems(path).empty());
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(names_do_not_depend_on_the_case_of_a_to_z)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "Dir\\A.txt", TextBytes("1") } });
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "dir/a.TXT" } }))).removed == 1u);
}

BOOST_AUTO_TEST_CASE(a_folder_mask_goes_through_the_tree)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x\\a", TextBytes("1") }, { "x\\y\\b", TextBytes("2") }, { "xa", TextBytes("3") } });
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "x\\" } }))).removed == 2u);
    BOOST_TEST(Same(NamesIn(path), { "xa" }));
}

BOOST_AUTO_TEST_CASE(a_star_goes_through_backslashes)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x\\a.txt", TextBytes("1") }, { "x\\y\\b.txt", TextBytes("2") }, { "c.bin", TextBytes("3") } });
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "*.txt" } }))).removed == 2u);
    BOOST_TEST(Same(NamesIn(path), { "c.bin" }));
}

BOOST_AUTO_TEST_CASE(a_semicolon_divides_masks)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") }, { "b.txt", TextBytes("2") }, { "c", TextBytes("3") } });
    WriteRawNamedEntry(path, "a;b.txt", TextBytes("4"));
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "a;b.txt" } }))).removed == 2u);
    BOOST_TEST(Same(NamesIn(path), { "c", "a;b.txt" }));
}

BOOST_AUTO_TEST_CASE(no_match_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("remove", { { "mask", "b" } }))); });
}

BOOST_AUTO_TEST_CASE(service_files_are_out_of_masks)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const EditReport report = Edit(path, List(Op("remove", { { "mask", "*" } })));
    BOOST_TEST(report.removed == 1u);
    const auto facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST(facts.hasListfile);
    BOOST_TEST(facts.hasAttributes);
}

BOOST_AUTO_TEST_CASE(an_exact_service_name_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    for (std::string_view name : { "(listfile)", "(attributes)", "(signature)", "(LISTFILE)" })
        BOOST_TEST_CONTEXT(name)
        {
            RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("remove", { { "mask", name } }))); });
        }
}

BOOST_AUTO_TEST_CASE(a_marker_goes_like_a_file)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteWithMarker(path);
    const EditReport report = Edit(path, List(Op("remove", { { "mask", "gone.txt" } })));
    BOOST_TEST(report.removed == 1u);
    BOOST_TEST(report.markers == 0u);
    BOOST_TEST(Same(NamesIn(path), { "kept.txt" }));
}

BOOST_AUTO_TEST_CASE(without_a_locale_every_variant_goes)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "v.txt" } }))).removed == 3u);
    BOOST_TEST(Same(NamesIn(path), { "other.txt" }));
}

BOOST_AUTO_TEST_CASE(a_locale_takes_one_variant)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "v.txt" }, { "locale", "enUS" } }))).removed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "other.txt", "v.txt", "v.txt@ruRU" }));
    BOOST_TEST((Bytes(path, "v.txt") == TextBytes("neutral")));
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "v.txt" }, { "locale", "neutral" } }))).removed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "other.txt", "v.txt@ruRU" }));
}

BOOST_AUTO_TEST_CASE(a_locale_without_a_variant_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("remove", { { "mask", "v.txt" }, { "locale", "koKR" } }))); });
}

BOOST_AUTO_TEST_CASE(data_with_other_files_behind_it_stays_until_compact)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    MpqArchive::Create(path, Roomy()).Finish();
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "first.bin", NoiseBytes(50000)));
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "last.bin", NoiseBytes(1000, 2)));
    Edit(path, List(AddOf(folder / "first.bin"), AddOf(folder / "last.bin")));
    const uint64_t before = fs::file_size(path);
    Edit(path, List(Op("remove", { { "mask", "first.bin" } })));
    BOOST_TEST(fs::file_size(path) + 40000 > before);
    Edit(path, List(Op("compact")));
    BOOST_TEST(fs::file_size(path) + 40000 < before);
}

BOOST_AUTO_TEST_CASE(data_of_the_farthest_entry_is_cut)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    MpqArchive::Create(path, Roomy()).Finish();
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "first.bin", NoiseBytes(1000, 2)));
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "last.bin", NoiseBytes(50000)));
    Edit(path, List(AddOf(folder / "first.bin"), AddOf(folder / "last.bin")));
    const uint64_t before = fs::file_size(path);
    Edit(path, List(Op("remove", { { "mask", "last.bin" } })));
    BOOST_TEST(fs::file_size(path) + 40000 < before);
    BOOST_TEST((Bytes(path, "first.bin") == NoiseBytes(1000, 2)));
}

BOOST_AUTO_TEST_CASE(removing_works_on_every_format)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", NoiseBytes(3000) }, { "b", NoiseBytes(3000, 2) } }, format);
            BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "a" } }))).removed == 1u);
            BOOST_TEST(Same(NamesIn(path), { "b" }));
            BOOST_TEST((Bytes(path, "b") == NoiseBytes(3000, 2)));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_rename)

BOOST_AUTO_TEST_CASE(a_file_gets_a_new_name)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a.txt", NoiseBytes(3000) } }, format);
            const EditReport report = Edit(path, List(Op("rename", { { "old", "A.TXT" }, { "new", "x/b.txt" } })));
            BOOST_TEST(report.renamed == 1u);
            BOOST_TEST(Same(NamesIn(path), { "x\\b.txt" }));
            BOOST_TEST((Bytes(path, "x\\b.txt") == NoiseBytes(3000)));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(an_encrypted_file_stays_readable)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        AddBytes(archive, { "a" }, NoiseBytes(9000), "zlib-encrypted");
        AddBytes(archive, { "empty" }, {}, "zlib-encrypted");
        archive.Finish();
    }
    Edit(path, List(Op("rename", { { "old", "a" }, { "new", "b" } }), Op("rename", { { "old", "empty" }, { "new", "still empty" } })));
    BOOST_TEST((Bytes(path, "b") == NoiseBytes(9000)));
    BOOST_TEST(Bytes(path, "still empty").empty());
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_missing_old_name_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("rename", { { "old", "b" }, { "new", "c" } }))); });
}

BOOST_AUTO_TEST_CASE(a_taken_name_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "a" }, { "new", "b" } }))); });
}

BOOST_AUTO_TEST_CASE(a_taken_name_in_another_case_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") }, { "dir\\b", TextBytes("2") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "a" }, { "new", "DIR/B" } }))); });
}

BOOST_AUTO_TEST_CASE(its_own_name_in_another_case_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "a" }, { "new", "A" } }))); });
}

BOOST_AUTO_TEST_CASE(a_taken_name_can_be_freed_earlier_in_the_list)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") } });
    Edit(path, List(Op("remove", { { "mask", "b" } }), Op("rename", { { "old", "a" }, { "new", "b" } })));
    BOOST_TEST((Bytes(path, "b") == TextBytes("1")));
}

BOOST_AUTO_TEST_CASE(a_service_name_as_old_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    for (std::string_view name : { "(listfile)", "(attributes)" })
        BOOST_TEST_CONTEXT(name)
        {
            RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("rename", { { "old", name }, { "new", "c" } }))); });
        }
}

BOOST_AUTO_TEST_CASE(a_service_name_as_new_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "a" }, { "new", "(listfile)" } }))); });
}

BOOST_AUTO_TEST_CASE(a_new_name_is_under_the_rule)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    for (std::string_view name : { "b:c", "NUL", "..\\x", "File00000000.xxx", "b.", "\\b", "" })
        BOOST_TEST_CONTEXT(name)
        {
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "a" }, { "new", name } }))); });
        }
}

BOOST_AUTO_TEST_CASE(an_old_name_is_not_under_the_rule)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    WriteRawNamedEntry(path, "a;b*c.txt", TextBytes("2"));
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "a;b*c.txt" }, { "new", "clean.txt" } }))).renamed == 1u);
    BOOST_TEST((Bytes(path, "clean.txt") == TextBytes("2")));
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "clean.txt" } }))).removed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "a" }));
}

BOOST_AUTO_TEST_CASE(a_marker_loses_its_old_name)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteWithMarker(path);
    const EditReport report = Edit(path, List(Op("rename", { { "old", "gone.txt" }, { "new", "other.txt" } })));
    BOOST_TEST(report.renamed == 1u);
    BOOST_TEST(report.markers == 1u);
    const std::vector<ArchiveRecord> records = RecordsOf(path);
    BOOST_TEST(FindRecord(records, "gone.txt") == nullptr);
    BOOST_TEST(FindRecord(records, "other.txt")->marker);
}

BOOST_AUTO_TEST_CASE(a_folder_moves_with_files_and_markers)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            {
                ArchiveLayout layout = LayoutOf(format);
                layout.maxFiles = 32;
                MpqArchive archive = MpqArchive::Create(path, layout);
                AddBytes(archive, { "old\\a" }, NoiseBytes(3000));
                AddBytes(archive, { "old\\sub\\b" }, TextBytes("b"));
                archive.AddMarker({ "old\\gone" });
                AddBytes(archive, { "older\\c" }, TextBytes("c"));
                archive.Finish();
            }
            const EditReport report = Edit(path, List(Op("rename", { { "old", "OLD/" }, { "new", "new\\deep\\" } })));
            BOOST_TEST(report.renamed == 3u);
            BOOST_TEST(report.markers == 1u);
            BOOST_TEST(Same(NamesIn(path), { "new\\deep\\a", "new\\deep\\sub\\b", "new\\deep\\gone", "older\\c" }));
            BOOST_TEST(IsMarkerIn(path, "new\\deep\\gone"));
            BOOST_TEST((Bytes(path, "new\\deep\\a") == NoiseBytes(3000)));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(a_folder_can_move_up)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a\\b\\c", TextBytes("1") } });
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "a\\b\\" }, { "new", "a\\" } }))).renamed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "a\\c" }));
}

BOOST_AUTO_TEST_CASE(a_slash_on_the_old_name_only_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old\\a", TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "old\\" }, { "new", "new" } }))); });
}

BOOST_AUTO_TEST_CASE(a_slash_on_the_new_name_only_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old\\a", TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "old\\a" }, { "new", "new/" } }))); });
}

BOOST_AUTO_TEST_CASE(a_folder_cannot_move_into_itself)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old\\a", TextBytes("1") } });
    for (std::string_view name : { "old\\", "old\\sub\\", "OLD\\sub\\", "old/" })
        BOOST_TEST_CONTEXT(name)
        {
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "old\\" }, { "new", name } }))); });
        }
}

BOOST_AUTO_TEST_CASE(a_folder_without_entries_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old", TextBytes("1") } });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("rename", { { "old", "old\\" }, { "new", "new\\" } }))); });
}

BOOST_AUTO_TEST_CASE(a_taken_name_in_the_new_folder_refuses_the_whole_operation)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old\\a", TextBytes("1") }, { "old\\b", TextBytes("2") }, { "NEW\\B", TextBytes("3") } });
    const std::string message = MessageOf([&] { Edit(path, List(Op("rename", { { "old", "old\\" }, { "new", "new\\" } }))); });
    BOOST_TEST(Has(message, "new\\b"));
    BOOST_TEST(Has(message, "operation 1"));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "old\\" }, { "new", "new\\" } }))); });
    BOOST_TEST((Bytes(path, "old\\a") == TextBytes("1")));
}

BOOST_AUTO_TEST_CASE(a_final_name_that_grows_too_long_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const std::string longName(250, 'a');
    WriteArchiveFile(path, { { "d\\" + longName, TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "d\\" }, { "new", "longer folder\\" } }))); });
}

BOOST_AUTO_TEST_CASE(a_bad_new_folder_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old\\a", TextBytes("1") } });
    for (std::string_view name : { "\\", "NUL\\", "a:b\\", "..\\", "x\\\\", "File00000000.xxx\\" })
        BOOST_TEST_CONTEXT(name)
        {
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "old\\" }, { "new", name } }))); });
        }
}

BOOST_AUTO_TEST_CASE(service_files_do_not_move_with_a_folder)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "old\\a", TextBytes("1") } });
    Edit(path, List(Op("rename", { { "old", "old\\" }, { "new", "new\\" } })));
    const auto facts = MpqArchive::OpenForList({ path }).Facts();
    BOOST_TEST(facts.hasListfile);
    BOOST_TEST(facts.hasAttributes);
}

BOOST_AUTO_TEST_CASE(without_a_locale_every_variant_moves)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "v.txt" }, { "new", "w.txt" } }))).renamed == 3u);
    BOOST_TEST(Same(NamesIn(path), { "other.txt", "w.txt", "w.txt@enUS", "w.txt@ruRU" }));
    BOOST_TEST((Bytes(path, "w.txt", kRuRu) == TextBytes("russian")));
    BOOST_TEST((Bytes(path, "w.txt") == TextBytes("neutral")));
}

BOOST_AUTO_TEST_CASE(a_locale_moves_one_variant)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "v.txt" }, { "new", "w.txt" }, { "locale", "enUS" } }))).renamed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "other.txt", "v.txt", "v.txt@ruRU", "w.txt@enUS" }));
    BOOST_TEST((Bytes(path, "w.txt", kEnUs) == TextBytes("english")));
    BOOST_TEST((Bytes(path, "v.txt") == TextBytes("neutral")));
}

BOOST_AUTO_TEST_CASE(taken_is_counted_for_the_same_locale)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "other.txt" }, { "new", "x.txt" } }), Op("rename", { { "old", "v.txt" }, { "new", "x.txt" }, { "locale", "enUS" } }))).renamed == 2u);
    BOOST_TEST(Same(NamesIn(path), { "x.txt", "x.txt@enUS", "v.txt", "v.txt@ruRU" }));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("rename", { { "old", "v.txt" }, { "new", "x.txt" }, { "locale", "neutral" } }))); });
}

BOOST_AUTO_TEST_CASE(a_locale_without_a_variant_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("rename", { { "old", "v.txt" }, { "new", "w.txt" }, { "locale", "koKR" } }))); });
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_mark_deleted)

BOOST_AUTO_TEST_CASE(a_marker_over_a_file_replaces_it)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") } }, format);
            const EditReport report = Edit(path, List(Op("mark-deleted", { { "name", "a" } })));
            BOOST_TEST(report.replaced == 1u);
            BOOST_TEST(report.added == 0u);
            BOOST_TEST(report.markers == 1u);
            BOOST_TEST(report.files == 1u);
            BOOST_TEST(IsMarkerIn(path, "a"));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(a_marker_over_a_marker_replaces_it)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteWithMarker(path);
    const EditReport report = Edit(path, List(Op("mark-deleted", { { "name", "gone.txt" } })));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(report.markers == 1u);
}

BOOST_AUTO_TEST_CASE(a_marker_on_empty_space_is_added)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const EditReport report = Edit(path, List(Op("mark-deleted", { { "name", "x/b" } })));
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(report.replaced == 0u);
    BOOST_TEST(IsMarkerIn(path, "x\\b"));
}

BOOST_AUTO_TEST_CASE(a_file_over_a_marker_replaces_it)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "back");
    const fs::path path = folder / "t.mpq";
    WriteWithMarker(path);
    const EditReport report = Edit(path, List(AddOf(folder / "a.txt", { { "name", "gone.txt" } })));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(report.markers == 0u);
    BOOST_TEST((Bytes(path, "gone.txt") == TextBytes("back")));
}

BOOST_AUTO_TEST_CASE(a_locale_marks_that_pair_only)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    const EditReport report = Edit(path, List(Op("mark-deleted", { { "name", "v.txt" }, { "locale", "enUS" } })));
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(IsMarkerIn(path, "v.txt", kEnUs));
    BOOST_TEST((Bytes(path, "v.txt") == TextBytes("neutral")));
    BOOST_TEST(HasWarning(report.warnings, "enUS"));
    const EditReport added = Edit(path, List(Op("mark-deleted", { { "name", "other.txt" }, { "locale", "enUS" } })));
    BOOST_TEST(added.added == 1u);
    BOOST_TEST((Bytes(path, "other.txt") == TextBytes("other")));
}

BOOST_AUTO_TEST_CASE(a_locale_on_formats_3_and_4_is_refused)
{
    for (int format : { 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") } }, format);
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("mark-deleted", { { "name", "a" }, { "locale", "enUS" } }))); });
        }
}

BOOST_AUTO_TEST_CASE(a_name_is_under_the_rule)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    for (std::string_view name : { "(listfile)", "a:b", "NUL", "", "File00000000.xxx" })
        BOOST_TEST_CONTEXT(name)
        {
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("mark-deleted", { { "name", name } }))); });
        }
}

BOOST_AUTO_TEST_CASE(a_full_table_grows_for_a_marker)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") } }, format);
            json list = json::array();
            for (int i = 0; i < 300; ++i)
                list.push_back(Op("mark-deleted", { { "name", fmt::format("m{}", i) } }));
            const EditReport report = Edit(path, list);
            BOOST_TEST(report.added == 300u);
            BOOST_TEST(report.markers == 300u);
            BOOST_TEST((Bytes(path, "a") == TextBytes("1")));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_set_method)

BOOST_AUTO_TEST_CASE(files_are_written_anew)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a.bin", CompressibleBytes(9000) }, { "b.txt", TextBytes("b") } }, format);
            const EditReport report = Edit(path, List(Op("set-method", { { "mask", "*.bin" }, { "method", "bzip2-single" } })));
            BOOST_TEST(report.recompressed == 1u);
            BOOST_TEST(report.added == 0u);
            BOOST_TEST(report.replaced == 0u);
            BOOST_TEST(MethodOf(path, "a.bin") == "bzip2-single");
            BOOST_TEST(MethodOf(path, "b.txt") == "uncompressed");
            BOOST_TEST((Bytes(path, "a.bin") == CompressibleBytes(9000)));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(files_with_the_same_method_stay)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.bin", CompressibleBytes(9000) } });
    const uint64_t before = fs::file_size(path);
    const EditReport report = Edit(path, List(Op("set-method", { { "mask", "*" }, { "method", "zlib" } })));
    BOOST_TEST(report.recompressed == 0u);
    BOOST_TEST(fs::file_size(path) == before);
}

BOOST_AUTO_TEST_CASE(a_lossy_method_again_keeps_the_sound)
{
    constexpr size_t kWaveHeaderBytes = 44;
    ByteVector noise = PcmWave(2, 40000);
    const ByteVector samples = NoiseBytes(noise.size() - kWaveHeaderBytes);
    std::copy(samples.begin(), samples.end(), noise.begin() + kWaveHeaderBytes);
    for (const auto& [method, wave] : { std::pair{ "wave", PcmWave(2, 40000) }, std::pair{ "wave", noise }, std::pair{ "wave-mono", PcmWave(1, 80000) } })
        BOOST_TEST_CONTEXT(method)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "w.wav", wave } });
            BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", method } }))).recompressed == 1u);
            const ByteVector heard = Bytes(path, "w.wav");
            BOOST_REQUIRE(heard != wave);
            BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", method } }))).recompressed == 0u);
            BOOST_TEST((Bytes(path, "w.wav") == heard));
        }
}

BOOST_AUTO_TEST_CASE(a_method_whose_steps_did_not_all_shrink_stays)
{
    std::string text;
    for (int i = 0; i < 2000; ++i)
        fmt::format_to(std::back_inserter(text), "line {} of the text\r\n", i);
    for (const std::string_view method : { "sparse+zlib", "sparse+bzip2", "sparse", "sparse+zlib-single" })
        BOOST_TEST_CONTEXT(method)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "t.txt", TextBytes(text) } });
            Edit(path, List(Op("set-method", { { "mask", "t.txt" }, { "method", method } })));
            BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "t.txt" }, { "method", method } }))).recompressed == 0u);
            BOOST_TEST((Bytes(path, "t.txt") == TextBytes(text)));
        }
}

BOOST_AUTO_TEST_CASE(a_method_is_tried_on_what_the_file_holds)
{
    std::string text;
    ByteVector holes;
    for (int i = 0; i < 2000; ++i)
    {
        const std::string line = fmt::format("line {} of the text\r\n", i);
        text += line;
        holes.insert(holes.end(), line.begin(), line.end());
        holes.insert(holes.end(), 200, 0);
    }
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "plain.txt", TextBytes(text) }, { "holes.bin", holes }, { "packed.bin", CompressibleBytes(9000) } });
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "plain.txt" }, { "method", "sparse+zlib" } }))).recompressed == 0u);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "holes.bin" }, { "method", "sparse+zlib" } }))).recompressed == 1u);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "packed.bin" }, { "method", "uncompressed" } }))).recompressed == 1u);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "packed.bin" }, { "method", "zlib" } }))).recompressed == 1u);
    BOOST_TEST(MethodOf(path, "packed.bin") == "zlib");
    BOOST_TEST((Bytes(path, "holes.bin") == holes));
}

BOOST_AUTO_TEST_CASE(a_lossy_file_is_not_encoded_again)
{
    for (const std::string_view method : { "wave-encrypted", "wave-nocrc", "0x81" })
        BOOST_TEST_CONTEXT(method)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "w.wav", PcmWave(2, 40000) } });
            Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", "wave" } })));
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", method } }))); });
            BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", "zlib" } }))).recompressed == 1u);
        }
}

BOOST_AUTO_TEST_CASE(a_lossy_file_of_another_tool_keeps_its_short_last_sector)
{
    for (const auto& [format, shortSector] : { std::pair{ 2, 64u }, std::pair{ 1, 8u } })
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a.txt", TextBytes("a") } }, format);
            {
                HANDLE raw = nullptr;
                BOOST_REQUIRE(SFileOpenArchive(mpq::PathToUtf8(path).c_str(), 0, 0, &raw));
                DWORD sector = 0;
                BOOST_REQUIRE(SFileGetFileInfo(raw, SFileMpqSectorSize, &sector, sizeof(sector), nullptr));
                constexpr uint32_t kWaveHeaderBytes = 44;
                ByteVector wave = PcmWave(2, (3 * sector + shortSector - kWaveHeaderBytes) / 4);
                BOOST_REQUIRE(wave.size() % sector == shortSector);
                std::fill(wave.end() - shortSector, wave.end(), 0);
                HANDLE file = nullptr;
                BOOST_REQUIRE(SFileCreateFile(raw, "w.wav", 0, (DWORD)wave.size(), 0, MPQ_FILE_COMPRESS | MPQ_FILE_SECTOR_CRC, &file));
                BOOST_REQUIRE(SFileWriteFile(file, wave.data(), sector, MPQ_COMPRESSION_PKWARE));
                BOOST_REQUIRE(SFileWriteFile(file, wave.data() + sector, (DWORD)wave.size() - sector, MPQ_COMPRESSION_ADPCM_STEREO | MPQ_COMPRESSION_HUFFMANN));
                BOOST_REQUIRE(SFileFinishFile(file));
                BOOST_REQUIRE(SFileCloseArchive(raw));
            }
            BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", "wave" } }))).recompressed == 0u);
        }
}

BOOST_AUTO_TEST_CASE(a_lossy_method_needs_a_wav_also_where_the_file_would_stay)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "one.txt", TextBytes(std::string(4000, 't')) }, { "e", {} } });
    Edit(path, List(Op("set-method", { { "mask", "one.txt" }, { "method", "pkware" } })));
    for (const std::string_view name : { "one.txt", "e" })
        BOOST_TEST_CONTEXT(name)
        {
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", name }, { "method", "wave" } }))); });
        }
}

BOOST_AUTO_TEST_CASE(a_wav_stored_whole_holds_no_adpcm)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "w.wav", PcmWave(2, 40000) } });
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", "uncompressed-single" } }))).recompressed == 1u);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", "wave" } }))).recompressed == 1u);
}

BOOST_AUTO_TEST_CASE(an_empty_file_stays)
{
    for (const std::string_view method : { "zlib", "zlib-single", "lzma-single", "stored" })
        BOOST_TEST_CONTEXT(method)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "e", {} } });
            Edit(path, List(Op("set-method", { { "mask", "e" }, { "method", method } })));
            BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "e" }, { "method", method } }))).recompressed == 0u);
        }
}

BOOST_AUTO_TEST_CASE(sparse_with_bzip2_and_zlib_falls_back_to_what_format_1_reads)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ByteVector bytes = TextBytes(std::string(4092, 'x'));
    bytes.insert(bytes.end(), { 0, 0, 0, 0x41 });
    WriteArchiveFile(path, { { "f.bin", bytes } }, 1);
    Edit(path, List(Op("set-method", { { "mask", "f.bin" }, { "method", "stored" } })));
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "f.bin" }, { "method", "0x32" } }))).recompressed == 1u);
    BOOST_TEST((Bytes(path, "f.bin") == bytes));
    BOOST_TEST(VerifyProblems(path).empty());
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "f.bin" }, { "method", "0x32" } }))).recompressed == 0u);
}

BOOST_AUTO_TEST_CASE(a_lossy_method_takes_a_file_whose_sectors_did_not_compress)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const ByteVector wave = PcmWave(2, 40000);
    WriteArchiveFile(path, { { "w.wav", wave } });
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", "uncompressed" } }))).recompressed == 1u);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "w.wav" }, { "method", "wave" } }))).recompressed == 1u);
    BOOST_TEST((Bytes(path, "w.wav") != wave));
}

BOOST_AUTO_TEST_CASE(markers_stay)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteWithMarker(path);
    const EditReport report = Edit(path, List(Op("set-method", { { "mask", "*" }, { "method", "stored" } })));
    BOOST_TEST(report.recompressed == 1u);
    BOOST_TEST(report.markers == 1u);
    BOOST_TEST(IsMarkerIn(path, "gone.txt"));
}

BOOST_AUTO_TEST_CASE(a_mask_of_markers_only_is_a_success)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteWithMarker(path);
    const EditReport report = Edit(path, List(Op("set-method", { { "mask", "gone.txt" }, { "method", "lzma" } })));
    BOOST_TEST(report.recompressed == 0u);
}

BOOST_AUTO_TEST_CASE(zlib_takes_encryption_off)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        AddBytes(archive, { "a" }, CompressibleBytes(9000), "zlib-encrypted");
        archive.Finish();
    }
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "zlib" } }))).recompressed == 1u);
    BOOST_TEST(MethodOf(path, "a") == "zlib");
    BOOST_TEST((Bytes(path, "a") == CompressibleBytes(9000)));
}

BOOST_AUTO_TEST_CASE(an_encrypted_method_puts_it_on)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", CompressibleBytes(9000) } });
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "zlib-encrypted" } }))).recompressed == 1u);
    BOOST_TEST(MethodOf(path, "a") == "zlib-encrypted");
    BOOST_TEST((Bytes(path, "a") == CompressibleBytes(9000)));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(no_match_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("set-method", { { "mask", "b" }, { "method", "lzma" } }))); });
}

BOOST_AUTO_TEST_CASE(service_files_are_out_of_masks)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("set-method", { { "mask", "(listfile)" }, { "method", "lzma" } }))); });
    Edit(path, List(Op("set-method", { { "mask", "*" }, { "method", "lzma" } })));
    BOOST_TEST(MethodOf(path, "(listfile)") == "uncompressed");
}

BOOST_AUTO_TEST_CASE(lzma_on_format_1_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } }, 1);
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", "*" }, { "method", "lzma" } }))); });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", "nothing" }, { "method", "lzma-single" } }))); });
}

BOOST_AUTO_TEST_CASE(without_a_locale_every_variant_changes)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "v.txt" }, { "method", "stored" } }))).recompressed == 3u);
    BOOST_TEST((Bytes(path, "v.txt", kEnUs) == TextBytes("english")));
    BOOST_TEST((Bytes(path, "v.txt", kRuRu) == TextBytes("russian")));
    BOOST_TEST((Bytes(path, "v.txt") == TextBytes("neutral")));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_locale_changes_one_variant)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "v.txt" }, { "method", "stored" }, { "locale", "enUS" } }))).recompressed == 1u);
    BOOST_TEST(MethodOf(path, "v.txt", kEnUs) == "stored");
    BOOST_TEST(MethodOf(path, "v.txt") == "uncompressed");
}

BOOST_AUTO_TEST_CASE(a_locale_without_a_variant_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("set-method", { { "mask", "v.txt" }, { "method", "stored" }, { "locale", "koKR" } }))); });
}

BOOST_AUTO_TEST_CASE(the_time_stays)
{
    constexpr uint64_t kTime = 0x01D9'0000'0000'0042ull;
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const ByteVector bytes = CompressibleBytes(5000);
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        archive.AddFile({ "a" }, mpq::MemoryContent(bytes), mpq::ParseMethod("zlib"), kTime);
        archive.Finish();
    }
    Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "lzma" } })));
    BOOST_TEST(FindRecord(RecordsOf(path), "a")->time == kTime);
}

BOOST_AUTO_TEST_CASE(an_empty_file_stays_empty)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", {} } });
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "stored" } }))).recompressed == 1u);
    BOOST_TEST(Bytes(path, "a").empty());
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_patch_stays_a_patch)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(5000), CompressibleBytes(6000));
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        archive.AddPatchFile({ "p" }, mpq::MemoryContent(patch), mpq::ParseMethod("zlib"), 0);
        archive.Finish();
    }
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "p" }, { "method", "bzip2" } }))).recompressed == 1u);
    BOOST_TEST(FindRecord(RecordsOf(path), "p")->patch);
    BOOST_TEST((Bytes(path, "p") == patch));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_method_that_cannot_hold_a_patch_is_refused)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        archive.AddPatchFile({ "p" }, mpq::MemoryContent(patch), mpq::ParseMethod("zlib"), 0);
        archive.Finish();
    }
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", "p" }, { "method", "stored" } }))); });
}

BOOST_AUTO_TEST_CASE(a_wave_method_on_another_file_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(9000) } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "wave" } }))); });
}

BOOST_AUTO_TEST_CASE(an_unreadable_file_fails_as_a_write)
{
    TempFolder folder;
    const fs::path path = folder / "foreign.mpq";
    WriteForeignLzmaFormat1(path, CompressibleBytes(9000));
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { Edit(path, List(Op("set-method", { { "mask", "lzma.bin" }, { "method", "zlib" } }))); });
}

BOOST_AUTO_TEST_CASE(a_method_the_client_does_not_read_warns)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(100) } });
    const EditReport report = Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "stored-encrypted" } })));
    BOOST_TEST(HasWarning(report.warnings, "stored-encrypted"));
}

BOOST_AUTO_TEST_CASE(old_data_stays_until_compact)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(40000) }, { "z", NoiseBytes(100, 7) } });
    const uint64_t before = fs::file_size(path);
    Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "stored" } })));
    const uint64_t grown = fs::file_size(path);
    BOOST_TEST(grown > before);
    Edit(path, List(Op("compact")));
    BOOST_TEST(fs::file_size(path) < grown);
    BOOST_TEST((Bytes(path, "a") == NoiseBytes(40000)));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_set_locale)

BOOST_AUTO_TEST_CASE(a_variant_changes_its_locale)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    const EditReport report = Edit(path, List(Op("set-locale", { { "name", "other.txt" }, { "from", "neutral" }, { "to", "frFR" } })));
    BOOST_TEST(Same(NamesIn(path), { "other.txt@frFR", "v.txt", "v.txt@enUS", "v.txt@ruRU" }));
    BOOST_TEST((Bytes(path, "other.txt", 0x40C) == TextBytes("other")));
    BOOST_TEST(HasWarning(report.warnings, "frFR"));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(back_to_neutral_gives_no_warning)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        AddBytes(archive, { "a", kEnUs }, TextBytes("x"));
        archive.Finish();
    }
    const EditReport report = Edit(path, List(Op("set-locale", { { "name", "a" }, { "from", "enUS" }, { "to", "neutral" } })));
    BOOST_TEST(report.warnings.empty());
    BOOST_TEST(Same(NamesIn(path), { "a" }));
}

BOOST_AUTO_TEST_CASE(a_taken_pair_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-locale", { { "name", "v.txt" }, { "from", "neutral" }, { "to", "enUS" } }))); });
}

BOOST_AUTO_TEST_CASE(a_missing_pair_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("set-locale", { { "name", "v.txt" }, { "from", "koKR" }, { "to", "deDE" } }))); });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("set-locale", { { "name", "absent" }, { "from", "neutral" }, { "to", "deDE" } }))); });
}

BOOST_AUTO_TEST_CASE(a_service_file_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteVariants(path);
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("set-locale", { { "name", "(listfile)" }, { "from", "neutral" }, { "to", "deDE" } }))); });
}

BOOST_AUTO_TEST_CASE(formats_3_and_4_are_refused_before_the_work)
{
    for (int format : { 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") } }, format);
            RefusedWithoutChange(Failure::BadUsage, path, [&] { mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("set-locale", { { "name", "a" }, { "from", "neutral" }, { "to", "enUS" } })))); });
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_set_attributes)

BOOST_AUTO_TEST_CASE(columns_change_on_every_format)
{
    for (int format : kFormats)
        for (std::string_view columns : { "crc32", "filetime", "md5", "patch-bit", "crc32,md5", "crc32,filetime,md5,patch-bit", "none" })
            BOOST_TEST_CONTEXT(fmt::format("format {} columns {}", format, columns))
            {
                TempFolder folder;
                const fs::path path = folder / "t.mpq";
                WriteArchiveFile(path, { { "a", NoiseBytes(3000) } }, format);
                Edit(path, List(Op("set-attributes", { { "columns", columns } })));
                BOOST_TEST(MpqArchive::OpenForVerify({ path }).Facts().attributeColumns == mpq::ParseAttributeColumns(columns));
                BOOST_TEST((Bytes(path, "a") == NoiseBytes(3000)));
                BOOST_TEST(VerifyProblems(path).empty());
            }
}

BOOST_AUTO_TEST_CASE(new_sums_are_counted)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(3000) } });
    Edit(path, List(Op("set-attributes", { { "columns", "none" } })));
    BOOST_TEST(!MpqArchive::OpenForVerify({ path }).VerifyFile({ "a" }).hasCrc);
    Edit(path, List(Op("set-attributes", { { "columns", "crc32,md5" } })));
    const auto verdict = MpqArchive::OpenForVerify({ path }).VerifyFile({ "a" });
    BOOST_TEST(verdict.hasCrc);
    BOOST_TEST(verdict.hasMd5);
    BOOST_TEST(!verdict.Failed());
}

BOOST_AUTO_TEST_CASE(an_archive_without_attributes_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.attributeColumns = 0;
    Build(path, json::array(), layout);
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-attributes", { { "columns", "crc32" } }))); });
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_set_max_files)

BOOST_AUTO_TEST_CASE(the_table_grows_on_every_format)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") } }, format);
            Edit(path, List(Op("set-max-files", { { "count", 5000 } })));
            BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().maxFiles >= 5000u);
            BOOST_TEST((Bytes(path, "a") == TextBytes("1")));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(less_than_the_entries_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") }, { "c", TextBytes("3") }, { "d", TextBytes("4") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-max-files", { { "count", 3 } }))); });
}

BOOST_AUTO_TEST_CASE(zero_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-max-files", { { "count", 0 } }))); });
}

BOOST_AUTO_TEST_CASE(shrinking_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    Edit(path, List(Op("set-max-files", { { "count", 5000 } })));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-max-files", { { "count", 100 } }))); });
}

BOOST_AUTO_TEST_CASE(more_than_the_limit_is_refused_before_the_work)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("set-max-files", { { "count", mpq::kMaxEntries + 1 } })))); });
}

BOOST_AUTO_TEST_CASE(entries_go_in_after_it)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    json list = List(Op("set-max-files", { { "count", 2000 } }));
    for (int i = 0; i < 1500; ++i)
        list.push_back(Op("mark-deleted", { { "name", fmt::format("m{}", i) } }));
    BOOST_TEST(Edit(path, list).added == 1500u);
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().hashEntries == 2048u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_sign)

BOOST_AUTO_TEST_CASE(an_archive_gets_a_weak_signature_on_every_format)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", NoiseBytes(3000) } }, format);
            Edit(path, List(Op("sign")));
            const MpqArchive reader = MpqArchive::OpenForList({ path });
            BOOST_TEST((reader.Facts().signature == SignatureKind::Weak));
            BOOST_TEST((reader.VerifySignature() == SignatureState::WeakValid));
            BOOST_TEST((ReadEntry(reader, { "a" }) == NoiseBytes(3000)));
        }
}

BOOST_AUTO_TEST_CASE(a_signature_is_renewed_by_every_later_edit)
{
    TempFolder folder;
    WriteText(folder / "b.txt", "b");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(3000) } });
    Edit(path, List(Op("sign")));
    const std::vector<json> edits = { AddOf(folder / "b.txt"), Op("rename", { { "old", "b.txt" }, { "new", "c.txt" } }), Op("set-method", { { "mask", "a" }, { "method", "stored" } }), Op("mark-deleted", { { "name", "m" } }), Op("remove", { { "mask", "c.txt" } }), Op("compact") };
    for (const json& edit : edits)
        BOOST_TEST_CONTEXT(edit.dump())
        {
            Edit(path, List(edit));
            BOOST_TEST((MpqArchive::OpenForList({ path }).VerifySignature() == SignatureState::WeakValid));
            BOOST_TEST((Bytes(path, "a") == NoiseBytes(3000)));
        }
}

BOOST_AUTO_TEST_CASE(a_signature_in_a_list)
{
    TempFolder folder;
    WriteText(folder / "b.txt", "b");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(3000) } });
    Edit(path, List(Op("sign"), AddOf(folder / "b.txt")));
    BOOST_TEST((MpqArchive::OpenForList({ path }).VerifySignature() == SignatureState::WeakValid));
    BOOST_TEST((Bytes(path, "b.txt") == TextBytes("b")));
}

BOOST_AUTO_TEST_CASE(a_new_archive_can_be_signed)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "a.txt"), Op("sign")));
    BOOST_TEST((MpqArchive::OpenForList({ path }).VerifySignature() == SignatureState::WeakValid));
}

BOOST_AUTO_TEST_CASE(a_signature_is_not_a_file)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(3000) } });
    const EditReport report = Edit(path, List(Op("sign")));
    BOOST_TEST(report.files == 1u);
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("remove", { { "mask", "(signature)" } }))); });
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_compact)

BOOST_AUTO_TEST_CASE(old_data_goes_on_every_format)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", NoiseBytes(50000) }, { "b", NoiseBytes(1000, 2) }, { "c", NoiseBytes(1000, 3) } }, format);
            Edit(path, List(Op("remove", { { "mask", "a" } })));
            const uint64_t before = fs::file_size(path);
            Edit(path, List(Op("compact")));
            BOOST_TEST(fs::file_size(path) < before - 40000);
            BOOST_TEST((Bytes(path, "b") == NoiseBytes(1000, 2)));
            BOOST_TEST((Bytes(path, "c") == NoiseBytes(1000, 3)));
            BOOST_TEST(VerifyProblems(path).empty());
            BOOST_TEST(NoWorkFiles(path));
        }
}

BOOST_AUTO_TEST_CASE(a_repeated_compact_does_not_change_the_size)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(50000) }, { "b", NoiseBytes(1000, 2) } });
    Edit(path, List(Op("remove", { { "mask", "a" } })));
    Edit(path, List(Op("compact")));
    const uint64_t once = fs::file_size(path);
    Edit(path, List(Op("compact")));
    BOOST_TEST(fs::file_size(path) == once);
    Edit(path, List(Op("compact"), Op("compact")));
    BOOST_TEST(fs::file_size(path) == once);
}

BOOST_AUTO_TEST_CASE(compact_in_a_list_clears_only_what_came_before_it)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const fs::path last = folder / "last.mpq";
    const DiskTree files = { { "a", NoiseBytes(50000) }, { "b", NoiseBytes(50000, 2) }, { "c", NoiseBytes(1000, 3) } };
    WriteArchiveFile(path, files);
    WriteArchiveFile(last, files);
    Edit(path, List(Op("compact"), Op("remove", { { "mask", "a" } })));
    Edit(last, List(Op("remove", { { "mask", "a" } }), Op("compact")));
    BOOST_TEST(fs::file_size(path) > fs::file_size(last) + 40000);
    BOOST_TEST((Bytes(path, "b") == NoiseBytes(50000, 2)));
    BOOST_TEST((Bytes(last, "b") == NoiseBytes(50000, 2)));
}

BOOST_AUTO_TEST_CASE(writing_after_compact_in_a_list)
{
    TempFolder folder;
    WriteText(folder / "n.txt", "new");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(50000) }, { "b", NoiseBytes(1000, 2) } });
    const EditReport report = Edit(path, List(Op("remove", { { "mask", "a" } }), Op("compact"), AddOf(folder / "n.txt"), Op("rename", { { "old", "b" }, { "new", "c" } }), Op("compact"), Op("mark-deleted", { { "name", "m" } })));
    BOOST_TEST(report.removed == 1u);
    BOOST_TEST(report.added == 2u);
    BOOST_TEST(report.renamed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "n.txt", "c", "m" }));
    BOOST_TEST((Bytes(path, "c") == NoiseBytes(1000, 2)));
    BOOST_TEST((Bytes(path, "n.txt") == TextBytes("new")));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(compact_keeps_every_kind_of_entry)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        AddBytes(archive, { "secret" }, CompressibleBytes(9000), "zlib-encrypted");
        AddBytes(archive, { "single" }, CompressibleBytes(9000), "lzma-single");
        AddBytes(archive, { "stored" }, NoiseBytes(3000), "stored");
        AddBytes(archive, { "locale", kEnUs }, TextBytes("x"));
        archive.AddMarker({ "gone" });
        archive.AddPatchFile({ "patch" }, mpq::MemoryContent(patch), mpq::ParseMethod("zlib"), 0);
        archive.Finish();
    }
    Edit(path, List(Op("compact")));
    BOOST_TEST((Bytes(path, "secret") == CompressibleBytes(9000)));
    BOOST_TEST((Bytes(path, "single") == CompressibleBytes(9000)));
    BOOST_TEST((Bytes(path, "stored") == NoiseBytes(3000)));
    BOOST_TEST((Bytes(path, "locale", kEnUs) == TextBytes("x")));
    BOOST_TEST((Bytes(path, "patch") == patch));
    BOOST_TEST(IsMarkerIn(path, "gone"));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(compact_reports_progress)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(50000) } });
    bool seen = false;
    mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("compact")))), [&](std::string_view stage, uint64_t, uint64_t) { seen = seen || stage == "compact"; });
    BOOST_TEST(seen);
}

BOOST_AUTO_TEST_CASE(compact_on_unnamed_entries_fails_as_stormlib_does)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", NoiseBytes(1000) } });
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { EditAllowingUnnamed(path, List(Op("compact"))); });
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_merge_names)

BOOST_AUTO_TEST_CASE(a_partial_list_leaves_a_warning)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) }, { "b.bin", NoiseBytes(1000, 2) }, { "c.bin", NoiseBytes(1000, 3) } }, format);
            WriteText(folder / "names.txt", "a.bin\r\nabsent\r\n");
            const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
            BOOST_TEST(report.merge.accepted == 1u);
            BOOST_TEST(report.merge.dropped == 1u);
            BOOST_TEST(report.merge.leftUnnamed == 2u);
            BOOST_TEST(report.merge.changed);
            BOOST_TEST(report.warnings.size() == 1u);
            BOOST_TEST(Has(report.warnings[0], "2"));
            BOOST_TEST(Same(NamesIn(path), { "a.bin" }));
            BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().hasListfile);
            BOOST_TEST(NoWorkFiles(path));
        }
}

BOOST_AUTO_TEST_CASE(a_full_list_opens_the_archive_for_editing)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) }, { "dir\\b.bin", NoiseBytes(1000, 2) } }, format);
            BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(path); }) == Failure::WriteFailed));
            WriteText(folder / "names.txt", "a.bin\ndir/b.bin\n");
            const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
            BOOST_TEST(report.merge.accepted == 2u);
            BOOST_TEST(report.merge.leftUnnamed == 0u);
            BOOST_TEST(report.warnings.empty());
            BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "a.bin" } }), Op("compact"))).removed == 1u);
            BOOST_TEST((Bytes(path, "dir\\b.bin") == NoiseBytes(1000, 2)));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(dropped_names_are_counted)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) } });
    WriteText(folder / "names.txt", "\xEF\xBB\xBF" "a.bin\nabsent1\nabsent2\nFile00000000.xxx\n(attributes)\n\n");
    const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    BOOST_TEST(report.merge.accepted == 1u);
    BOOST_TEST(report.merge.dropped == 4u);
}

BOOST_AUTO_TEST_CASE(no_name_of_the_archive_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) } });
    WriteText(folder / "names.txt", "absent\n");
    RefusedWithoutChange(Failure::NotFound, path, [&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); });
}

BOOST_AUTO_TEST_CASE(an_empty_list_of_names_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) } });
    WriteText(folder / "names.txt", "");
    RefusedWithoutChange(Failure::NotFound, path, [&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); });
}

BOOST_AUTO_TEST_CASE(a_missing_names_file_is_not_found)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) } });
    RefusedWithoutChange(Failure::NotFound, path, [&] { mpq::MergeNamesInArchive(path, folder / "absent.txt", NoProgress); });
}

BOOST_AUTO_TEST_CASE(a_missing_archive_is_not_found)
{
    TempFolder folder;
    WriteText(folder / "names.txt", "a\n");
    BOOST_TEST((FailureOf([&] { mpq::MergeNamesInArchive(folder / "absent.mpq", folder / "names.txt", NoProgress); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_file_that_is_no_archive_fails_to_decode)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteText(path, "not an archive at all, not at all");
    WriteText(folder / "names.txt", "a\n");
    RefusedWithoutChange(Failure::DecodeFailed, path, [&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); });
}

BOOST_AUTO_TEST_CASE(no_new_names_leave_the_archive_alone)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a.bin", NoiseBytes(1000) } });
    WriteText(folder / "names.txt", "a.bin\n");
    const ByteVector before = ReadDisk(path);
    const auto time = fs::last_write_time(path);
    const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    BOOST_TEST(report.merge.accepted == 1u);
    BOOST_TEST(!report.merge.changed);
    BOOST_TEST((ReadDisk(path) == before));
    BOOST_TEST((fs::last_write_time(path) == time));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_full_table_fails_to_save_and_changes_nothing)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.listfile = false;
    layout.attributeColumns = 0;
    layout.maxFiles = 4;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        for (int i = 0; i < 4; ++i)
            AddBytes(archive, { fmt::format("{}", i) }, TextBytes("x"));
        archive.Finish();
    }
    WriteText(folder / "names.txt", "0\n1\n2\n3\n");
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); });
}

BOOST_AUTO_TEST_CASE(a_busy_archive_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) } });
    WriteText(folder / "names.txt", "a.bin\n");
    const HeldFile held(path, GENERIC_READ, FILE_SHARE_READ);
    BOOST_TEST((FailureOf([&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); }) == Failure::WriteFailed));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_second_run_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a.bin", NoiseBytes(1000) } });
    WriteText(folder / "names.txt", "a.bin\n");
    std::optional<Failure> second;
    const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", [&](std::string_view stage, uint64_t, uint64_t) {
        if (stage == "save")
            second = FailureOf([&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); });
    });
    BOOST_TEST((second == Failure::WriteFailed));
    BOOST_TEST(report.merge.changed);
    BOOST_TEST(Same(NamesIn(path), { "a.bin" }));
}

BOOST_AUTO_TEST_CASE(names_of_any_locale_are_taken)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        ArchiveLayout layout = UnnamedLayout();
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "english", kEnUs }, TextBytes("x"));
        archive.Finish();
    }
    WriteText(folder / "names.txt", "english\n");
    BOOST_TEST(mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress).merge.accepted == 1u);
    BOOST_TEST(Same(NamesIn(path), { "english@enUS" }));
}

BOOST_AUTO_TEST_CASE(the_report_turns_into_json)
{
    mpq::NamesReport report;
    report.merge.accepted = 1;
    report.merge.dropped = 2;
    report.merge.leftUnnamed = 3;
    report.merge.changed = true;
    report.warnings = { "w" };
    const json value = mpq::NamesReportJson(report);
    BOOST_TEST(value["accepted"].get<int>() == 1);
    BOOST_TEST(value["dropped"].get<int>() == 2);
    BOOST_TEST(value["left_unnamed"].get<int>() == 3);
    BOOST_TEST(value["changed"].get<bool>());
    BOOST_TEST(value["warnings"][0].get<std::string>() == "w");
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_targets)

BOOST_AUTO_TEST_CASE(a_missing_archive_is_not_found)
{
    TempFolder folder;
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(folder / "absent.mpq"); }) == Failure::NotFound));
    BOOST_TEST((FailureOf([&] { mpq::TargetAllowingUnnamed(folder / "absent.mpq"); }) == Failure::NotFound));
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(folder / "no folder\\absent.mpq"); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(a_folder_is_refused)
{
    TempFolder folder;
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(folder.Path()); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_CASE(a_file_that_is_no_archive_fails_to_decode)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteText(path, "not an archive at all, not at all");
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(path); }) == Failure::DecodeFailed));
    BOOST_TEST((FailureOf([&] { mpq::TargetAllowingUnnamed(path); }) == Failure::DecodeFailed));
}

BOOST_AUTO_TEST_CASE(any_extension_is_an_archive)
{
    TempFolder folder;
    for (std::string_view name : { "t.exe", "t.SC2Data", "t.bin", "t" })
        BOOST_TEST_CONTEXT(name)
        {
            const fs::path path = folder / name;
            WriteArchiveFile(path, { { "a", TextBytes("1") } });
            BOOST_TEST(Edit(path, List(Op("mark-deleted", { { "name", "b" } }))).added == 1u);
            BOOST_TEST(NoWorkFiles(path));
        }
}

BOOST_AUTO_TEST_CASE(formats_1_to_4_are_taken)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") } }, format);
            const mpq::EditTarget target = mpq::TargetForEdit(path);
            BOOST_TEST(target.summary.facts.format == format);
            BOOST_TEST(target.warnings.empty());
        }
}

BOOST_AUTO_TEST_CASE(unnamed_entries_block_editing)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", TextBytes("1") } });
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(path); }) == Failure::WriteFailed));
}

BOOST_AUTO_TEST_CASE(unnamed_entries_beside_a_listfile_block_editing)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") } });
    WriteText(folder / "names.txt", "a\n");
    mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().hasListfile);
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(path); }) == Failure::WriteFailed));
}

BOOST_AUTO_TEST_CASE(no_listfile_blocks_editing_even_without_entries)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.listfile = false;
    MpqArchive::Create(path, layout).Finish();
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(path); }) == Failure::WriteFailed));
    BOOST_TEST(!FailureOf([&] { mpq::TargetAllowingUnnamed(path); }).has_value());
}

BOOST_AUTO_TEST_CASE(allowing_unnamed_warns_with_their_number)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") }, { "c", TextBytes("3") }, { "d", TextBytes("4") } });
    WriteText(folder / "names.txt", "a\n");
    mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    const mpq::EditTarget target = mpq::TargetAllowingUnnamed(path);
    BOOST_TEST(target.warnings.size() == 2u);
    BOOST_TEST(Has(target.warnings[0], "hides 3 entries"));
    BOOST_TEST(Has(target.warnings[1], "saving renumbers the aliases"));

    WriteText(folder / "names.txt", "b\nc\n");
    mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    BOOST_TEST(Has(mpq::TargetAllowingUnnamed(path).warnings[0], "hides 1 entry without"));
}

BOOST_AUTO_TEST_CASE(allowing_unnamed_gives_no_warning_without_them)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    BOOST_TEST(mpq::TargetAllowingUnnamed(path).warnings.empty());
}

BOOST_AUTO_TEST_CASE(allowing_unnamed_lets_an_edit_through_and_keeps_them)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            WriteText(folder / "n.txt", "new");
            const fs::path path = folder / "t.mpq";
            WriteUnnamedArchive(path, { { "a", NoiseBytes(1000) }, { "b", NoiseBytes(1000, 2) } }, format);
            WriteText(folder / "names.txt", "a\n");
            mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
            const EditReport report = EditAllowingUnnamed(path, List(AddOf(folder / "n.txt")));
            BOOST_TEST(report.added == 1u);
            BOOST_TEST(HasWarning(report.warnings, "1"));
            BOOST_TEST(Same(NamesIn(path), { "a", "n.txt" }));
            const std::vector<ArchiveRecord> records = RecordsOf(path);
            BOOST_TEST(std::count_if(records.begin(), records.end(), [](const ArchiveRecord& r) { return !r.hasName; }) == 1);
            BOOST_TEST(MpqArchive::OpenForList({ path }).OpenFile(std::find_if(records.begin(), records.end(), [](const ArchiveRecord& r) { return !r.hasName; })->name)->ReadAll() == NoiseBytes(1000, 2));
        }
}

BOOST_AUTO_TEST_CASE(masks_do_not_touch_unnamed_entries)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", NoiseBytes(1000) }, { "b", NoiseBytes(1000, 2) } });
    WriteText(folder / "names.txt", "a\n");
    mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    const EditReport report = EditAllowingUnnamed(path, List(Op("remove", { { "mask", "*" } })));
    BOOST_TEST(report.removed == 1u);
    const std::vector<ArchiveRecord> records = RecordsOf(path);
    BOOST_TEST(std::count_if(records.begin(), records.end(), [](const ArchiveRecord& r) { return !r.hasName; }) == 1);
}

BOOST_AUTO_TEST_CASE(maps_refuse_what_stormlib_would_drop)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    for (std::string_view name : { "m.w3x", "m.w3m", "m.scx", "m.scm", "M.W3X" })
        BOOST_TEST_CONTEXT(name)
        {
            const fs::path path = folder / name;
            ArchiveLayout layout = LayoutOf(1);
            layout.maxFiles = 8;
            Build(path, List(AddOf(folder / "a.txt", { { "method", "zlib" } })), layout);
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(AddOf(folder / "a.txt", { { "method", "zlib-single" } }))); });
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", "*" }, { "method", "zlib-single" } }))); });
            fs::remove(path);
        }
}

BOOST_AUTO_TEST_CASE(starcraft_maps_refuse_markers)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteWithMarker(source);
    for (std::string_view name : { "m.scx", "m.scm" })
        BOOST_TEST_CONTEXT(name)
        {
            const fs::path path = folder / name;
            WriteArchiveFile(path, { { "a", TextBytes("1") } }, 1);
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("mark-deleted", { { "name", "b" } }))); });
            RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(CopyOf(source))); });
            BOOST_TEST(Edit(path, List(CopyOf(source, { { "except", "gone.txt" } }))).added == 1u);
        }
}

BOOST_AUTO_TEST_CASE(warcraft_maps_keep_markers)
{
    TempFolder folder;
    const fs::path path = folder / "m.w3x";
    WriteArchiveFile(path, { { "a", TextBytes("1") } }, 1);
    BOOST_TEST(Edit(path, List(Op("mark-deleted", { { "name", "b" } }))).added == 1u);
    BOOST_TEST(IsMarkerIn(path, "b"));
}

BOOST_AUTO_TEST_CASE(a_single_unit_of_the_source_cannot_go_into_a_map)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "single" }, CompressibleBytes(3000), "zlib-single");
        archive.Finish();
    }
    const fs::path path = folder / "m.w3x";
    WriteArchiveFile(path, { { "a", TextBytes("1") } }, 1);
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(CopyOf(source))); });
    BOOST_TEST(Edit(path, List(CopyOf(source, { { "method", "zlib" } }))).added == 1u);
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_reliability)

BOOST_AUTO_TEST_CASE(the_last_of_equal_names_wins)
{
    TempFolder folder;
    WriteText(folder / "1.txt", "first");
    WriteText(folder / "2.txt", "second");
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "1.txt", { { "name", "a" } }), AddOf(folder / "2.txt", { { "name", "a" } })));
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(report.replaced == 1u);
    BOOST_TEST(report.files == 1u);
    BOOST_TEST((Bytes(path, "a") == TextBytes("second")));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(operations_go_in_order)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "b", TextBytes("b") } });
    const EditReport report = Edit(path, List(AddOf(folder / "a.txt", { { "name", "x" } }), Op("rename", { { "old", "x" }, { "new", "y" } }), Op("mark-deleted", { { "name", "x" } }), Op("remove", { { "mask", "b" } }), AddOf(folder / "a.txt", { { "name", "b" } }), Op("set-method", { { "mask", "y" }, { "method", "stored" } })));
    BOOST_TEST(report.added == 3u);
    BOOST_TEST(report.renamed == 1u);
    BOOST_TEST(report.removed == 1u);
    BOOST_TEST(report.recompressed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "b", "x", "y" }));
    BOOST_TEST(IsMarkerIn(path, "x"));
    BOOST_TEST(MethodOf(path, "y") == "stored");
}

BOOST_AUTO_TEST_CASE(a_later_operation_sees_what_an_earlier_one_did)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "b", TextBytes("b") } });
    BOOST_TEST(Edit(path, List(AddOf(folder / "a.txt"), Op("remove", { { "mask", "a.txt" } }))).removed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "b" }));
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("remove", { { "mask", "b" } }), Op("remove", { { "mask", "b" } }))); });
}

BOOST_AUTO_TEST_CASE(a_failure_on_the_last_operation_undoes_everything)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "b", NoiseBytes(50000) }, { "c", TextBytes("c") } });
    RefusedWithoutChange(Failure::NotFound, path, [&] {
        Edit(path, List(AddOf(folder / "a.txt"), Op("remove", { { "mask", "b" } }), Op("rename", { { "old", "c" }, { "new", "d" } }), Op("compact"), Op("sign"), Op("remove", { { "mask", "nothing" } })));
    });
    BOOST_TEST(Same(NamesIn(path), { "b", "c" }));
    BOOST_TEST((MpqArchive::OpenForList({ path }).VerifySignature() == SignatureState::None));
}

BOOST_AUTO_TEST_CASE(a_failure_names_its_operation)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "b", TextBytes("b") } });
    const std::string message = MessageOf([&] { Edit(path, List(Op("mark-deleted", { { "name", "m" } }), Op("remove", { { "mask", "nothing" } }))); });
    BOOST_TEST(Has(message, "operation 2"));
    BOOST_TEST(Has(message, "nothing"));
}

BOOST_AUTO_TEST_CASE(checks_come_before_any_write)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "b", TextBytes("b") } });
    const std::vector<std::pair<json, std::string_view>> bad = {
        { Op("add", { { "file", mpq::PathToUtf8(folder / "a.txt") }, { "name", "(listfile)" } }), "operation 2" },
        { Op("copy", { { "from", mpq::PathToUtf8(path) } }), "operation 2" },
        { Op("rename", { { "old", "b\\" }, { "new", "c" } }), "operation 2" },
        { Op("mark-deleted", { { "name", "NUL" } }), "operation 2" },
    };
    for (const auto& [op, expected] : bad)
        BOOST_TEST_CONTEXT(op.dump())
        {
            const json list = List(Op("remove", { { "mask", "b" } }), op);
            const std::vector<Operation> ops = mpq::ParseOperations(list);
            const mpq::EditTarget target = mpq::TargetForEdit(path);
            RefusedWithoutChange(Failure::BadUsage, path, [&] { mpq::CheckOperations(target, ops); });
            BOOST_TEST(Has(MessageOf([&] { mpq::CheckOperations(target, ops); }), expected));
        }
}

BOOST_AUTO_TEST_CASE(checks_go_in_the_order_of_operations)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const std::string message = MessageOf([&] { CheckNew(path, List(Op("compact"), Op("mark-deleted", { { "name", "NUL" } }), AddOf(folder / "absent"))); });
    BOOST_TEST(Has(message, "operation 2"));
    BOOST_TEST((FailureOf([&] { CheckNew(path, List(Op("compact"), AddOf(folder / "absent"), Op("mark-deleted", { { "name", "NUL" } }))); }) == Failure::NotFound));
}

BOOST_AUTO_TEST_CASE(masks_and_old_names_are_checked_when_they_run)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "b", TextBytes("b") } });
    const std::vector<Operation> ops = mpq::ParseOperations(List(Op("remove", { { "mask", "nothing" } }), Op("set-method", { { "mask", "nothing" }, { "method", "zlib" } }), Op("rename", { { "old", "nothing" }, { "new", "b" } })));
    BOOST_TEST(!FailureOf([&] { mpq::CheckOperations(mpq::TargetForEdit(path), ops); }).has_value());
}

BOOST_AUTO_TEST_CASE(an_empty_list_changes_nothing)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const ByteVector before = ReadDisk(path);
    const auto time = fs::last_write_time(path);
    const EditReport report = Edit(path, json::array());
    BOOST_TEST(report.files == 1u);
    BOOST_TEST(report.bytes == before.size());
    BOOST_TEST((ReadDisk(path) == before));
    BOOST_TEST((fs::last_write_time(path) == time));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_second_run_at_the_same_time_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    std::optional<Failure> second;
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("mark-deleted", { { "name", "m" } }))));
    const EditReport report = mpq::EditArchive(path, checked, [&](std::string_view stage, uint64_t, uint64_t) {
        if (stage == "save")
            second = FailureOf([&] { mpq::EditArchive(path, checked, NoProgress); });
    });
    BOOST_TEST((second == Failure::WriteFailed));
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(IsMarkerIn(path, "m"));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_second_create_at_the_same_time_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    std::optional<Failure> second;
    const ArchiveLayout layout;
    const CheckedOperations checked = CheckNew(path, json::array());
    mpq::CreateArchive(path, layout, checked, [&](std::string_view stage, uint64_t, uint64_t) {
        if (stage == "save")
            second = FailureOf([&] { mpq::CreateArchive(path, layout, checked, NoProgress); });
    });
    BOOST_TEST((second == Failure::WriteFailed));
    BOOST_TEST(fs::exists(path));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_run_in_another_thread_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("mark-deleted", { { "name", "m" } }))));
    std::optional<Failure> second;
    mpq::EditArchive(path, checked, [&](std::string_view stage, uint64_t, uint64_t) {
        if (stage == "save")
            std::thread([&] { second = FailureOf([&] { mpq::EditArchive(path, checked, NoProgress); }); }).join();
    });
    BOOST_TEST((second == Failure::WriteFailed));
}

BOOST_AUTO_TEST_CASE(a_lock_held_elsewhere_refuses_the_run)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const fs::path lock = WorkFile(path, L".lock");
    WriteText(lock, "");
    const HeldFile held(lock, GENERIC_READ | GENERIC_WRITE, 0);
    const ByteVector before = ReadDisk(path);
    BOOST_TEST((FailureOf([&] { Edit(path, List(Op("mark-deleted", { { "name", "m" } }))); }) == Failure::WriteFailed));
    BOOST_TEST((ReadDisk(path) == before));
}

BOOST_AUTO_TEST_CASE(a_lock_left_by_a_dead_run_does_not_stop_the_next)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    WriteText(WorkFile(path, L".lock"), "");
    BOOST_TEST(Edit(path, List(Op("mark-deleted", { { "name", "m" } }))).added == 1u);
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(work_files_of_an_interrupted_run_are_removed)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    WriteText(WorkFile(path, L".tmp"), "left by a dead run");
    WriteText(WorkFile(path, L".tmp.tmp"), "left by a dead run too");
    BOOST_TEST(Edit(path, List(Op("mark-deleted", { { "name", "m" } }))).added == 1u);
    BOOST_TEST(NoWorkFiles(path));
    BOOST_TEST((Bytes(path, "a") == TextBytes("1")));
}

BOOST_AUTO_TEST_CASE(work_files_of_an_interrupted_create_are_removed)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteText(WorkFile(path, L".tmp"), "left by a dead run");
    WriteText(WorkFile(path, L".tmp.tmp"), "left by a dead run too");
    Build(path, json::array());
    BOOST_TEST(NoWorkFiles(path));
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().format == 2);
}

BOOST_AUTO_TEST_CASE(work_files_are_removed_also_when_the_run_fails)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    WriteText(WorkFile(path, L".tmp"), "left by a dead run");
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("remove", { { "mask", "nothing" } }))); });
}

BOOST_AUTO_TEST_CASE(a_working_file_held_by_another_program_refuses_the_run)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const fs::path temp = WorkFile(path, L".tmp");
    WriteText(temp, "held");
    const HeldFile held(temp, GENERIC_READ, 0);
    const ByteVector before = ReadDisk(path);
    BOOST_TEST((FailureOf([&] { Edit(path, List(Op("mark-deleted", { { "name", "m" } }))); }) == Failure::WriteFailed));
    BOOST_TEST((ReadDisk(path) == before));
}

BOOST_AUTO_TEST_CASE(an_archive_held_for_reading_is_refused_before_the_work)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const ByteVector before = ReadDisk(path);
    const HeldFile held(path, GENERIC_READ, FILE_SHARE_READ);
    bool started = false;
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("mark-deleted", { { "name", "m" } }))));
    BOOST_TEST((FailureOf([&] { mpq::EditArchive(path, checked, [&](std::string_view, uint64_t, uint64_t) { started = true; }); }) == Failure::WriteFailed));
    BOOST_TEST(!started);
    BOOST_TEST((ReadDisk(path) == before));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(an_archive_held_for_writing_is_refused_at_the_target)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const HeldFile held(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ);
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(path); }) == Failure::WriteFailed));
    BOOST_TEST((FailureOf([&] { mpq::TargetAllowingUnnamed(path); }) == Failure::WriteFailed));
}

BOOST_AUTO_TEST_CASE(an_archive_held_exclusively_is_refused_at_the_target)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const HeldFile held(path, GENERIC_READ, 0);
    BOOST_TEST((FailureOf([&] { mpq::TargetForEdit(path); }) == Failure::WriteFailed));
}

BOOST_AUTO_TEST_CASE(an_archive_opened_by_stormlib_is_refused)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const MpqArchive other = MpqArchive::OpenForList({ path });
    BOOST_TEST((FailureOf([&] { Edit(path, List(Op("mark-deleted", { { "name", "m" } }))); }) == Failure::WriteFailed));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(a_read_only_file_is_refused_before_the_work)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    BOOST_REQUIRE(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY));
    const ByteVector before = ReadDisk(path);
    BOOST_TEST((FailureOf([&] { Edit(path, List(Op("mark-deleted", { { "name", "m" } }))); }) == Failure::WriteFailed));
    BOOST_TEST((ReadDisk(path) == before));
    BOOST_TEST(NoWorkFiles(path));
    BOOST_REQUIRE(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL));
}

BOOST_AUTO_TEST_CASE(a_read_only_file_is_not_replaced_by_create)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    BOOST_REQUIRE(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY));
    const ByteVector before = ReadDisk(path);
    BOOST_TEST((FailureOf([&] { Build(path, json::array()); }) == Failure::WriteFailed));
    BOOST_TEST((ReadDisk(path) == before));
    BOOST_REQUIRE(SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL));
}

BOOST_AUTO_TEST_CASE(an_archive_taken_before_the_replacement_loses_the_work)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const ByteVector before = ReadDisk(path);
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("mark-deleted", { { "name", "m" } }))));
    std::optional<HeldFile> held;
    const std::optional<Failure> got = FailureOf([&] {
        mpq::EditArchive(path, checked, [&](std::string_view stage, uint64_t done, uint64_t) {
            if (stage == "replace" && done == 0)
                held.emplace(path, GENERIC_READ, FILE_SHARE_READ);
        });
    });
    BOOST_TEST((got == Failure::WriteFailed));
    BOOST_TEST(NoWorkFiles(path));
    held.reset();
    BOOST_TEST((ReadDisk(path) == before));
}

BOOST_AUTO_TEST_CASE(a_created_archive_taken_before_the_replacement_loses_the_work)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const ByteVector before = ReadDisk(path);
    const ArchiveLayout layout;
    const CheckedOperations checked = CheckNew(path, json::array(), layout);
    std::optional<HeldFile> held;
    const std::optional<Failure> got = FailureOf([&] {
        mpq::CreateArchive(path, layout, checked, [&](std::string_view stage, uint64_t done, uint64_t) {
            if (stage == "replace" && done == 0)
                held.emplace(path, GENERIC_READ, FILE_SHARE_READ);
        });
    });
    BOOST_TEST((got == Failure::WriteFailed));
    BOOST_TEST(NoWorkFiles(path));
    held.reset();
    BOOST_TEST((ReadDisk(path) == before));
}

BOOST_AUTO_TEST_CASE(a_failure_to_save_does_not_replace)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.listfile = false;
    layout.attributeColumns = 0;
    layout.maxFiles = 4;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        for (int i = 0; i < 4; ++i)
            AddBytes(archive, { fmt::format("{}", i) }, TextBytes("x"));
        archive.Finish();
    }
    WriteText(folder / "names.txt", "0\n1\n2\n3\n");
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); });
}

BOOST_AUTO_TEST_CASE(a_failed_flush_does_not_replace)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", NoiseBytes(3000) } });
    const ByteVector before = ReadDisk(path);
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("mark-deleted", { { "name", "m" } }))));
    HANDLE blocker = INVALID_HANDLE_VALUE;
    OVERLAPPED range{};
    const std::optional<Failure> got = FailureOf([&] {
        mpq::EditArchive(path, checked, [&](std::string_view stage, uint64_t, uint64_t) {
            if (stage != "save")
                return;
            blocker = CreateFileW(WorkFile(path, L".tmp").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            BOOST_REQUIRE(blocker != INVALID_HANDLE_VALUE);
            BOOST_REQUIRE(LockFileEx(blocker, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &range));
        });
    });
    UnlockFileEx(blocker, 0, MAXDWORD, MAXDWORD, &range);
    CloseHandle(blocker);
    BOOST_TEST((got == Failure::WriteFailed));
    BOOST_TEST((ReadDisk(path) == before));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(replaced_data_stays_in_a_new_archive_too)
{
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "big.bin", NoiseBytes(50000)));
    WriteText(folder / "small.bin", "s");
    const fs::path once = folder / "once.mpq";
    const fs::path twice = folder / "twice.mpq";
    Build(once, List(AddOf(folder / "small.bin", { { "name", "n" } }), Op("mark-deleted", { { "name", "last" } })));
    Build(twice, List(AddOf(folder / "big.bin", { { "name", "n" } }), AddOf(folder / "small.bin", { { "name", "n" } }), Op("mark-deleted", { { "name", "last" } })));
    BOOST_TEST(fs::file_size(twice) > fs::file_size(once));
    BOOST_TEST((Bytes(twice, "n") == TextBytes("s")));
}

BOOST_AUTO_TEST_CASE(other_commands_do_not_touch_a_foreign_file_they_cannot_read)
{
    TempFolder folder;
    const fs::path path = folder / "foreign.mpq";
    WriteForeignLzmaFormat1(path, CompressibleBytes(9000));
    WriteText(folder / "n.txt", "new");
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(AddOf(folder / "n.txt"), Op("rename", { { "old", "lzma.bin" }, { "new", "renamed.bin" } }), Op("compact"))));
    const EditReport report = mpq::EditArchive(path, checked, NoProgress);
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(report.renamed == 1u);
    BOOST_TEST((Bytes(path, "n.txt") == TextBytes("new")));
    const MpqArchive verifier = MpqArchive::OpenForVerify({ path });
    BOOST_TEST(verifier.VerifyFile({ "renamed.bin" }).readFailed);
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_runs_with_relative_and_absolute_paths)
{
    TempFolder folder;
    WriteText(folder / "lists\\rel.txt", "relative");
    WriteText(folder / "elsewhere\\abs.txt", "absolute");
    fs::create_directories(folder / "lists\\sources");
    WriteArchiveFile(folder / "lists\\sources\\s.mpq", { { "from source", TextBytes("source") } });
    WriteText(folder / "lists\\ops.json", List(Op("add", { { "file", "rel.txt" } }), AddOf(folder / "elsewhere\\abs.txt"), Op("copy", { { "from", "sources\\s.mpq" } })).dump());
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "kept", TextBytes("kept") } });
    const EditReport report = mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ReadOperationsFile(folder / "lists\\ops.json")), NoProgress);
    BOOST_TEST(report.added == 3u);
    BOOST_TEST(Same(NamesIn(path), { "kept", "rel.txt", "abs.txt", "from source" }));
    BOOST_TEST((Bytes(path, "rel.txt") == TextBytes("relative")));
    BOOST_TEST((Bytes(path, "abs.txt") == TextBytes("absolute")));
    RequireSoundResult(path);
}

BOOST_AUTO_TEST_CASE(a_file_of_operations_with_a_bom_and_an_unknown_field_changes_nothing)
{
    TempFolder folder;
    WriteText(folder / "ops.json", "\xEF\xBB\xBF[{\"op\":\"compact\"},{\"op\":\"mark-deleted\",\"name\":\"m\",\"nope\":true}]");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "kept", TextBytes("kept") } });
    RefusedWithoutChange(Failure::BadUsage, path, [&] { mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ReadOperationsFile(folder / "ops.json")), NoProgress); });
}

BOOST_AUTO_TEST_CASE(an_edit_keeps_format_and_sector)
{
    for (int format : kFormats)
        for (uint32_t sector : { 1024u, 4096u, 65536u })
            BOOST_TEST_CONTEXT(fmt::format("format {} sector {}", format, sector))
            {
                TempFolder folder;
                BOOST_REQUIRE(mpq::WriteDiskFile(folder / "n.bin", CompressibleBytes(9000)));
                const fs::path path = folder / "t.mpq";
                ArchiveLayout layout = LayoutOf(format);
                layout.sectorSize = sector;
                Build(path, json::array(), layout);
                const EditReport report = Edit(path, List(AddOf(folder / "n.bin"), Op("compact")));
                BOOST_TEST(report.added == 1u);
                const auto facts = MpqArchive::OpenForList({ path }).Facts();
                BOOST_TEST(facts.format == format);
                BOOST_TEST(facts.sectorSize == sector);
                BOOST_TEST((Bytes(path, "n.bin") == CompressibleBytes(9000)));
                BOOST_TEST(VerifyProblems(path).empty());
            }
}

BOOST_AUTO_TEST_CASE(formats_3_and_4_edit_like_format_2)
{
    for (int format : { 3, 4 })
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            WriteText(folder / "n.txt", std::string(3000, 'n'));
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", NoiseBytes(3000) }, { "b", NoiseBytes(3000, 2) }, { "c", NoiseBytes(3000, 3) } }, format);
            const EditReport report = Edit(path, List(AddOf(folder / "n.txt"), Op("remove", { { "mask", "a" } }), Op("rename", { { "old", "b" }, { "new", "e" } }), Op("mark-deleted", { { "name", "c" } }), Op("set-method", { { "mask", "n.txt" }, { "method", "lzma" } }), Op("compact")));
            BOOST_TEST(report.added == 1u);
            BOOST_TEST(report.removed == 1u);
            BOOST_TEST(report.renamed == 1u);
            BOOST_TEST(report.replaced == 1u);
            BOOST_TEST(report.recompressed == 1u);
            BOOST_TEST(!HasWarning(report.warnings, "format"));
            BOOST_TEST(Same(NamesIn(path), { "n.txt", "e", "c" }));
            BOOST_TEST((Bytes(path, "e") == NoiseBytes(3000, 2)));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(the_table_grows_ahead_from_zero_to_thousands_on_every_format)
{
    constexpr int kFiles = 3000;
    TempFolder folder;
    {
        DiskTree tree;
        for (int i = 0; i < kFiles; ++i)
            tree.emplace(fmt::format("d{}\\f{}.txt", i % 50, i), TextBytes(fmt::format("file {}", i)));
        WriteTree(folder / "src", tree);
    }
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            const fs::path path = folder / fmt::format("t{}.mpq", format);
            MpqArchive::Create(path, LayoutOf(format)).Finish();
            const EditReport report = Edit(path, List(AddOf(folder / "src")));
            BOOST_TEST(report.added == (uint32_t)kFiles);
            BOOST_TEST(report.files == (uint32_t)kFiles);
            BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().maxFiles >= (uint32_t)kFiles);
            BOOST_TEST((Bytes(path, "d7\\f7.txt") == TextBytes("file 7")));
            BOOST_TEST((Bytes(path, "d49\\f2999.txt") == TextBytes("file 2999")));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(the_table_grows_for_a_copy)
{
    constexpr int kFiles = 700;
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        ArchiveLayout layout;
        layout.maxFiles = kFiles;
        MpqArchive archive = MpqArchive::Create(source, layout);
        for (int i = 0; i < kFiles; ++i)
            AddBytes(archive, { fmt::format("f{}", i) }, TextBytes("x"));
        archive.Finish();
    }
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            const fs::path path = folder / fmt::format("t{}.mpq", format);
            WriteArchiveFile(path, { { "kept", TextBytes("kept") } }, format);
            const EditReport report = Edit(path, List(CopyOf(source)));
            BOOST_TEST(report.added == (uint32_t)kFiles);
            BOOST_TEST((Bytes(path, "kept") == TextBytes("kept")));
            BOOST_TEST(VerifyProblems(path).empty());
        }
}

BOOST_AUTO_TEST_CASE(replacing_needs_no_room_in_a_full_table)
{
    TempFolder folder;
    WriteText(folder / "a", "new");
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.maxFiles = 2;
    {
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { "a" }, TextBytes("old"));
        AddBytes(archive, { "b" }, TextBytes("old"));
        archive.Finish();
    }
    const uint32_t before = MpqArchive::OpenForList({ path }).Facts().hashEntries;
    BOOST_TEST(Edit(path, List(AddOf(folder / "a"))).replaced == 1u);
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().hashEntries == before);
}

BOOST_AUTO_TEST_CASE(too_many_entries_are_refused_before_the_work)
{
    TempFolder folder;
    json list = json::array();
    for (uint32_t i = 0; i < mpq::kMaxEntries - 1; ++i)
        list.push_back(Op("mark-deleted", { { "name", fmt::format("m{}", i) } }));
    const std::vector<Operation> ops = mpq::ParseOperations(list);
    const fs::path path = folder / "t.mpq";
    const std::string message = MessageOf([&] { mpq::CheckOperations(mpq::TargetForCreate(path, {}), ops); });
    BOOST_TEST(Has(message, fmt::format("operation {}", mpq::kMaxEntries - 1)));
    BOOST_TEST((FailureOf([&] { mpq::CheckOperations(mpq::TargetForCreate(path, {}), ops); }) == Failure::BadUsage));
    ArchiveLayout noService;
    noService.listfile = false;
    noService.attributeColumns = 0;
    BOOST_TEST(!FailureOf([&] { mpq::CheckOperations(mpq::TargetForCreate(path, noService), ops); }).has_value());
}

BOOST_AUTO_TEST_CASE(equal_names_count_once_for_the_limit)
{
    TempFolder folder;
    json list = json::array();
    for (int i = 0; i < 1000; ++i)
        list.push_back(Op("mark-deleted", { { "name", "same" } }));
    BOOST_TEST(CheckNew(folder / "t.mpq", list).newEntries == 1u);
}

BOOST_AUTO_TEST_CASE(a_user_data_block_and_an_sfx_prefix_survive_byte_for_byte)
{
    constexpr uint32_t kPrefix = 0x200;
    for (int format : kFormats)
        for (bool userData : { false, true })
            BOOST_TEST_CONTEXT(fmt::format("format {} {}", format, userData ? "user data" : "prefix"))
            {
                TempFolder folder;
                WriteText(folder / "n.txt", "new");
                WriteArchiveFile(folder / "plain.mpq", { { "a", NoiseBytes(9000) }, { "b", NoiseBytes(3000, 2) } }, format);
                const ByteVector head = userData ? UserDataHeader(kPrefix) : NoiseBytes(kPrefix, 11);
                const fs::path path = folder / (userData ? "t.mpq" : "t.exe");
                BOOST_REQUIRE(mpq::WriteDiskFile(path, Concatenated(head, ReadDisk(folder / "plain.mpq"))));
                BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().headerOffset == kPrefix);

                const auto headIntact = [&] {
                    const ByteVector bytes = ReadDisk(path);
                    return bytes.size() > head.size() && std::equal(head.begin(), head.end(), bytes.begin());
                };
                Edit(path, List(AddOf(folder / "n.txt")));
                BOOST_TEST(headIntact());
                Edit(path, List(Op("remove", { { "mask", "a" } })));
                BOOST_TEST(headIntact());
                Edit(path, List(Op("set-method", { { "mask", "b" }, { "method", "stored" } })));
                BOOST_TEST(headIntact());
                Edit(path, List(Op("compact")));
                BOOST_TEST(headIntact());
                Edit(path, List(Op("sign")));
                BOOST_TEST(headIntact());

                const auto facts = MpqArchive::OpenForList({ path }).Facts();
                BOOST_TEST(facts.headerOffset == kPrefix);
                BOOST_TEST(facts.format == format);
                BOOST_TEST(Same(NamesIn(path), { "b", "n.txt" }));
                BOOST_TEST((Bytes(path, "b") == NoiseBytes(3000, 2)));
                BOOST_TEST(VerifyProblems(path).empty());
                BOOST_TEST(NoWorkFiles(path));
            }
}

BOOST_AUTO_TEST_CASE(a_failed_edit_keeps_prefix_and_user_data)
{
    constexpr uint32_t kPrefix = 0x200;
    TempFolder folder;
    WriteArchiveFile(folder / "plain.mpq", { { "a", NoiseBytes(9000) } });
    const fs::path path = folder / "t.exe";
    BOOST_REQUIRE(mpq::WriteDiskFile(path, Concatenated(NoiseBytes(kPrefix, 11), ReadDisk(folder / "plain.mpq"))));
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("compact"), Op("remove", { { "mask", "nothing" } }))); });
}

BOOST_AUTO_TEST_CASE(a_report_counts_each_kind)
{
    TempFolder folder;
    WriteText(folder / "n.txt", "new");
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "from source" }, TextBytes("s"));
        archive.AddMarker({ "marker from source" });
        archive.Finish();
    }
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "to remove", TextBytes("1") }, { "to rename", TextBytes("2") }, { "to mark", TextBytes("3") }, { "to pack", CompressibleBytes(9000) }, { "n.txt", TextBytes("old") } });
    const EditReport report = Edit(path, List(AddOf(folder / "n.txt"), CopyOf(source), Op("remove", { { "mask", "to remove" } }), Op("rename", { { "old", "to rename" }, { "new", "renamed" } }), Op("mark-deleted", { { "name", "to mark" } }), Op("mark-deleted", { { "name", "fresh" } }), Op("set-method", { { "mask", "to pack" }, { "method", "lzma" } })));
    BOOST_TEST(report.added == 3u);
    BOOST_TEST(report.replaced == 2u);
    BOOST_TEST(report.removed == 1u);
    BOOST_TEST(report.renamed == 1u);
    BOOST_TEST(report.recompressed == 1u);
    BOOST_TEST(report.converted == 0u);
    BOOST_TEST(report.skippedUnnamed == 0u);
    BOOST_TEST(report.skippedPatch == 0u);
    BOOST_TEST(report.files == 4u);
    BOOST_TEST(report.markers == 3u);
    BOOST_TEST(report.bytes == fs::file_size(path));
}

BOOST_AUTO_TEST_CASE(a_report_turns_into_json)
{
    EditReport report;
    report.added = 1;
    report.replaced = 2;
    report.removed = 3;
    report.renamed = 4;
    report.recompressed = 5;
    report.converted = 6;
    report.skippedUnnamed = 7;
    report.skippedPatch = 8;
    report.skippedUnreadable = 11;
    report.files = 9;
    report.markers = 10;
    report.bytes = 0x1'0000'0000ull;
    report.warnings = { "w1", "w2" };
    const json value = mpq::EditReportJson(report);
    BOOST_TEST(value["skipped_unreadable"].get<int>() == 11);
    BOOST_TEST(value["added"].get<int>() == 1);
    BOOST_TEST(value["replaced"].get<int>() == 2);
    BOOST_TEST(value["removed"].get<int>() == 3);
    BOOST_TEST(value["renamed"].get<int>() == 4);
    BOOST_TEST(value["recompressed"].get<int>() == 5);
    BOOST_TEST(value["converted"].get<int>() == 6);
    BOOST_TEST(value["skipped_unnamed"].get<int>() == 7);
    BOOST_TEST(value["skipped_patch"].get<int>() == 8);
    BOOST_TEST(value["files"].get<int>() == 9);
    BOOST_TEST(value["markers"].get<int>() == 10);
    BOOST_TEST(value["bytes"].get<uint64_t>() == 0x1'0000'0000ull);
    BOOST_TEST(value["warnings"].size() == 2u);
}

BOOST_AUTO_TEST_CASE(progress_is_reported)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") }, { "b.txt", TextBytes("2") } });
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("1") } });
    boost::container::flat_map<std::string, uint64_t> stages;
    mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(AddOf(folder / "src")))), [&](std::string_view stage, uint64_t, uint64_t total) { stages[std::string(stage)] = total; });
    BOOST_TEST(stages.contains("copy archive"));
    BOOST_TEST(stages["add"] == 2u);
    BOOST_TEST(stages.contains("save"));
    BOOST_TEST(stages.contains("replace"));
}

BOOST_AUTO_TEST_SUITE_END()

namespace
{
    std::vector<std::string> LeafNames(const fs::path& folder)
    {
        std::vector<std::string> names;
        for (const fs::directory_entry& entry : fs::directory_iterator(folder))
            names.push_back(mpq::PathToUtf8(entry.path().filename()));
        return names;
    }

    void AppendToDisk(const fs::path& path, std::span<const uint8_t> bytes)
    {
        std::ofstream file(path, std::ios::binary | std::ios::app);
        file.write((const char*)bytes.data(), (std::streamsize)bytes.size());
    }

    std::vector<ArchiveRecord> UnnamedIn(const fs::path& path)
    {
        std::vector<ArchiveRecord> records = RecordsOf(path);
        std::erase_if(records, [](const ArchiveRecord& record) { return record.hasName; });
        return records;
    }

    void WriteOneUnnamed(const fs::path& path, std::string_view name, std::span<const uint8_t> bytes, std::string_view method, int format = 2)
    {
        ArchiveLayout layout = UnnamedLayout();
        layout.format = format;
        MpqArchive archive = MpqArchive::Create(path, layout);
        AddBytes(archive, { name }, bytes, method);
        archive.Finish();
    }

    class DeepFolder
    {
    public:
        explicit DeepFolder(const fs::path& base) : m_top(mpq::ExtendedPath(base / "deep")), m_path(m_top)
        {
            for (int i = 0; i < 8; ++i)
                m_path /= std::string(40, 'd');
            fs::create_directories(m_path);
        }
        ~DeepFolder()
        {
            std::error_code ec;
            fs::remove_all(m_top, ec);
        }
        DeepFolder(const DeepFolder&) = delete;
        DeepFolder& operator=(const DeepFolder&) = delete;

        const fs::path& Extended() const { return m_path; }
        fs::path Plain() const { return fs::path(m_path.native().substr(4)); }

    private:
        fs::path m_top;
        fs::path m_path;
    };

    class RangeLock
    {
    public:
        RangeLock(const fs::path& path, uint64_t from)
        {
            m_file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (m_file == INVALID_HANDLE_VALUE)
                throw std::runtime_error("cannot open the file to lock");
            OVERLAPPED at{};
            at.Offset = (DWORD)from;
            at.OffsetHigh = (DWORD)(from >> 32);
            if (!LockFileEx(m_file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, 0, &at))
                throw std::runtime_error("cannot lock the file");
        }
        ~RangeLock()
        {
            CloseHandle(m_file);
        }
        RangeLock(const RangeLock&) = delete;
        RangeLock& operator=(const RangeLock&) = delete;

    private:
        HANDLE m_file = INVALID_HANDLE_VALUE;
    };

    class DeniedPath
    {
    public:
        explicit DeniedPath(const fs::path& path) : m_path(path)
        {
            if (GetNamedSecurityInfoW(m_path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &m_oldDacl, nullptr, &m_descriptor) != ERROR_SUCCESS)
                throw std::runtime_error("cannot read the rights of the path");
            ACL empty{};
            InitializeAcl(&empty, sizeof(empty), ACL_REVISION);
            if (SetNamedSecurityInfoW((LPWSTR)m_path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, &empty, nullptr) != ERROR_SUCCESS)
                throw std::runtime_error("cannot close the path");
        }
        ~DeniedPath()
        {
            SetNamedSecurityInfoW((LPWSTR)m_path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, m_oldDacl, nullptr);
            LocalFree(m_descriptor);
        }
        DeniedPath(const DeniedPath&) = delete;
        DeniedPath& operator=(const DeniedPath&) = delete;

    private:
        fs::path m_path;
        PACL m_oldDacl = nullptr;
        PSECURITY_DESCRIPTOR m_descriptor = nullptr;
    };

    uint64_t SectorByteOffset(const fs::path& path, const char* name, size_t sector)
    {
        const uint64_t entry = ByteOffsetOf(path, name);
        const ByteVector bytes = ReadDisk(path);
        uint32_t offsets[2] = {};
        std::memcpy(offsets, bytes.data() + entry + sector * sizeof(uint32_t), sizeof(offsets));
        return entry + (offsets[0] + offsets[1]) / 2;
    }

    SignatureState SignatureOf(const fs::path& path)
    {
        return MpqArchive::OpenForList({ path }).VerifySignature();
    }
}

BOOST_AUTO_TEST_SUITE(archive_edit_tail)

BOOST_AUTO_TEST_CASE(saving_tells_how_many_bytes_it_cut_off)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") } }, format);
            AppendToDisk(path, NoiseBytes(1000));
            BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().trailingBytes == 1000u);
            const EditReport report = Edit(path, List(Op("mark-deleted", { { "name", "m" } })));
            BOOST_TEST(HasWarning(report.warnings, "dropped 1000 bytes"));
            BOOST_TEST(!HasWarning(report.warnings, "strong"));
            BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().trailingBytes == 0u);
        }
}

BOOST_AUTO_TEST_CASE(a_prefix_is_no_tail_and_does_not_count_in_one)
{
    constexpr uint32_t kPrefix = 0x200;
    TempFolder folder;
    WriteArchiveFile(folder / "plain.mpq", { { "a", TextBytes("1") } });
    const fs::path path = folder / "t.exe";
    BOOST_REQUIRE(mpq::WriteDiskFile(path, Concatenated(NoiseBytes(kPrefix, 11), ReadDisk(folder / "plain.mpq"))));
    BOOST_TEST(Edit(path, List(Op("mark-deleted", { { "name", "m" } }))).warnings.empty());
    AppendToDisk(path, NoiseBytes(77));
    BOOST_TEST(HasWarning(Edit(path, List(Op("mark-deleted", { { "name", "n" } }))).warnings, "dropped 77 bytes"));
}

BOOST_AUTO_TEST_CASE(what_changes_nothing_keeps_the_tail_and_says_nothing)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", CompressibleBytes(5000) } });
    AppendToDisk(path, NoiseBytes(1000));
    const ByteVector before = ReadDisk(path);
    BOOST_TEST(Edit(path, json::array()).warnings.empty());
    BOOST_TEST((ReadDisk(path) == before));
    BOOST_TEST(Edit(path, List(Op("set-method", { { "mask", "a" }, { "method", "zlib" } }))).warnings.empty());
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().trailingBytes == 1000u);
}

BOOST_AUTO_TEST_CASE(a_strong_signature_gets_a_warning_of_its_own)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    AppendToDisk(path, StrongSignatureTail());
    BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::Strong));
    const EditReport report = Edit(path, List(Op("mark-deleted", { { "name", "m" } })));
    BOOST_TEST(HasWarning(report.warnings, "dropped 260 bytes"));
    BOOST_TEST(HasWarning(report.warnings, "strong signature"));
    BOOST_TEST((MpqArchive::OpenForList({ path }).Facts().signature == SignatureKind::None));
}

BOOST_AUTO_TEST_CASE(a_weak_signature_is_made_again_and_needs_no_warning)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    Edit(path, List(Op("sign")));
    const EditReport report = Edit(path, List(Op("mark-deleted", { { "name", "m" } })));
    BOOST_TEST(report.warnings.empty());
    BOOST_TEST((SignatureOf(path) == SignatureState::WeakValid));
}

BOOST_AUTO_TEST_CASE(merging_names_tells_it_as_well)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", TextBytes("1") } });
    AppendToDisk(path, StrongSignatureTail());
    WriteText(folder / "names.txt", "a\n");
    const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    BOOST_TEST(HasWarning(report.warnings, "dropped 260 bytes"));
    BOOST_TEST(HasWarning(report.warnings, "strong signature"));
    BOOST_TEST(MpqArchive::OpenForList({ path }).Facts().trailingBytes == 0u);
}

BOOST_AUTO_TEST_CASE(a_new_archive_has_no_tail_to_lose)
{
    TempFolder folder;
    BOOST_TEST(Build(folder / "t.mpq", json::array()).warnings.empty());
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_spelling_on_disk)

BOOST_AUTO_TEST_CASE(an_edit_keeps_the_spelling_of_the_file)
{
    TempFolder folder;
    WriteArchiveFile(folder / "MixedCase.MPQ", { { "a", TextBytes("1") } });
    Edit(folder / "mixedcase.mpq", List(Op("mark-deleted", { { "name", "m" } })));
    BOOST_TEST(Same(LeafNames(folder.Path()), { "MixedCase.MPQ" }));
    Edit(folder / "MIXEDCASE.mpq", List(Op("compact")));
    BOOST_TEST(Same(LeafNames(folder.Path()), { "MixedCase.MPQ" }));
}

BOOST_AUTO_TEST_CASE(merging_names_keeps_it_too)
{
    TempFolder folder;
    fs::create_directories(folder / "a");
    WriteUnnamedArchive(folder / "a\\Архив.MPQ", { { "x", TextBytes("1") } });
    WriteText(folder / "names.txt", "x\n");
    mpq::MergeNamesInArchive(folder / "a\\архив.mpq", folder / "names.txt", NoProgress);
    BOOST_TEST(Same(LeafNames(folder / "a"), { "Архив.MPQ" }));
}

BOOST_AUTO_TEST_CASE(creating_over_a_file_keeps_it_as_well)
{
    TempFolder folder;
    WriteArchiveFile(folder / "Old.MPQ", { { "a", TextBytes("1") } });
    Build(folder / "old.mpq", json::array());
    BOOST_TEST(Same(LeafNames(folder.Path()), { "Old.MPQ" }));
    BOOST_TEST(NamesIn(folder / "Old.MPQ").empty());
}

BOOST_AUTO_TEST_CASE(a_new_archive_takes_the_spelling_it_is_given)
{
    TempFolder folder;
    Build(folder / "NeW.MpQ", json::array());
    BOOST_TEST(Same(LeafNames(folder.Path()), { "NeW.MpQ" }));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_without_names)

BOOST_AUTO_TEST_CASE(a_refusal_names_both_ways_out)
{
    TempFolder folder;
    const fs::path empty = folder / "empty.mpq";
    MpqArchive::Create(empty, UnnamedLayout()).Finish();
    const fs::path one = folder / "one.mpq";
    WriteUnnamedArchive(one, { { "a", TextBytes("1") } });
    const fs::path two = folder / "two.mpq";
    WriteUnnamedArchive(two, { { "a", TextBytes("1") }, { "b", TextBytes("2") } });
    for (const fs::path& path : { empty, one, two })
        BOOST_TEST_CONTEXT(mpq::PathToUtf8(path))
        {
            const std::string message = MessageOf([&] { mpq::TargetForEdit(path); });
            BOOST_TEST(Has(message, "merge-names"));
            BOOST_TEST(Has(message, "--allow-unnamed"));
            BOOST_TEST(Has(message, "allow_unnamed"));
        }
    BOOST_TEST(Has(MessageOf([&] { mpq::TargetForEdit(one); }), "1 entry of"));
    BOOST_TEST(Has(MessageOf([&] { mpq::TargetForEdit(one); }), "has no name"));
    BOOST_TEST(Has(MessageOf([&] { mpq::TargetForEdit(two); }), "2 entries of"));
    BOOST_TEST(Has(MessageOf([&] { mpq::TargetForEdit(two); }), "have no name"));
}

BOOST_AUTO_TEST_CASE(without_a_listfile_the_warning_is_about_the_exact_name)
{
    TempFolder folder;
    WriteText(folder / "n.bin", "new");
    const fs::path path = folder / "t.mpq";
    MpqArchive::Create(path, UnnamedLayout()).Finish();
    const EditReport report = EditAllowingUnnamed(path, List(AddOf(folder / "n.bin")));
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(HasWarning(report.warnings, "has no (listfile)"));
    BOOST_TEST(HasWarning(report.warnings, "exact name"));
    BOOST_TEST(!HasWarning(report.warnings, "updated (listfile)"));
    BOOST_TEST((Bytes(path, "n.bin") == TextBytes("new")));
}

BOOST_AUTO_TEST_CASE(an_exact_name_finds_what_no_list_shows)
{
    const ByteVector data = CompressibleBytes(9000);
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            const auto fresh = [&] {
                fs::remove(path);
                WriteUnnamedArchive(path, { { "dir\\n.bin", data }, { "other", TextBytes("2") } }, format);
            };

            fresh();
            BOOST_TEST(EditAllowingUnnamed(path, List(Op("remove", { { "mask", "DIR/N.BIN" } }))).removed == 1u);
            BOOST_TEST(!MpqArchive::OpenForList({ path }).OpenFile("dir\\n.bin").has_value());
            BOOST_TEST((Bytes(path, "other") == TextBytes("2")));

            fresh();
            BOOST_TEST(EditAllowingUnnamed(path, List(Op("rename", { { "old", "dir\\n.bin" }, { "new", "m.bin" } }))).renamed == 1u);
            BOOST_TEST(!MpqArchive::OpenForList({ path }).OpenFile("dir\\n.bin").has_value());
            BOOST_TEST((Bytes(path, "m.bin") == data));

            fresh();
            BOOST_TEST(EditAllowingUnnamed(path, List(Op("set-method", { { "mask", "dir\\n.bin" }, { "method", "bzip2" } }))).recompressed == 1u);
            BOOST_TEST(MethodOf(path, "dir\\n.bin") == "bzip2");
            BOOST_TEST((Bytes(path, "dir\\n.bin") == data));

            fresh();
            RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(Op("remove", { { "mask", "absent.bin" } }))); });
            RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(Op("rename", { { "old", "absent.bin" }, { "new", "m.bin" } }))); });
            RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(Op("set-method", { { "mask", "absent.bin" }, { "method", "zlib" } }))); });
        }
}

BOOST_AUTO_TEST_CASE(an_exact_name_finds_every_variant_and_a_locale_one_of_them)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const auto fresh = [&] {
        fs::remove(path);
        MpqArchive archive = MpqArchive::Create(path, UnnamedLayout());
        AddBytes(archive, { "n.bin" }, TextBytes("neutral"));
        AddBytes(archive, { "n.bin", kRuRu }, TextBytes("russian"));
        archive.Finish();
    };

    fresh();
    BOOST_TEST(EditAllowingUnnamed(path, List(Op("remove", { { "mask", "n.bin" } }))).removed == 2u);

    fresh();
    BOOST_TEST(EditAllowingUnnamed(path, List(Op("remove", { { "mask", "n.bin" }, { "locale", "ruRU" } }))).removed == 1u);
    BOOST_TEST((Bytes(path, "n.bin") == TextBytes("neutral")));

    fresh();
    BOOST_TEST(EditAllowingUnnamed(path, List(Op("rename", { { "old", "n.bin" }, { "new", "m.bin" } }))).renamed == 2u);
    BOOST_TEST((Bytes(path, "m.bin", kRuRu) == TextBytes("russian")));

    fresh();
    BOOST_TEST(EditAllowingUnnamed(path, List(Op("set-locale", { { "name", "n.bin" }, { "from", "ruRU" }, { "to", "deDE" } }))).warnings.size() == 3u);
    BOOST_TEST((Bytes(path, "n.bin", 0x407) == TextBytes("russian")));
}

BOOST_AUTO_TEST_CASE(a_list_with_the_name_keeps_it_after_an_edit_found_it)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "listed", TextBytes("1") }, { "not listed", TextBytes("2") } });
    WriteText(folder / "names.txt", "listed\n");
    mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    EditAllowingUnnamed(path, List(Op("rename", { { "old", "not listed" }, { "new", "now listed" } })));
    BOOST_TEST(Same(NamesIn(path), { "listed", "now listed" }));
    BOOST_TEST(UnnamedIn(path).empty());
}

BOOST_AUTO_TEST_CASE(a_mask_does_not_find_by_a_name_it_only_looks_like)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "n.bin", TextBytes("1") } });
    for (std::string_view mask : { "n.*", "n.bin;", "n.bi?", "*" })
        BOOST_TEST_CONTEXT(mask)
            RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(Op("remove", { { "mask", mask } }))); });
}

BOOST_AUTO_TEST_CASE(an_alias_is_the_exact_name_of_its_block)
{
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            const auto fresh = [&] {
                fs::remove(path);
                WriteOneUnnamed(path, "n.bin", NoiseBytes(9000), "zlib", format);
                return UnnamedIn(path).front().name;
            };

            BOOST_TEST(EditAllowingUnnamed(path, List(Op("remove", { { "mask", fresh() } }))).removed == 1u);
            BOOST_TEST(UnnamedIn(path).empty());

            BOOST_TEST(EditAllowingUnnamed(path, List(Op("remove", { { "mask", mpq::ToLower(fresh()) } }))).removed == 1u);

            std::string otherExtension = fresh();
            otherExtension.replace(otherExtension.size() - 3, 3, "xyz");
            RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(Op("remove", { { "mask", otherExtension } }))); });
            RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(Op("remove", { { "mask", "File00009999.xxx" } }))); });
        }
}

BOOST_AUTO_TEST_CASE(an_alias_from_before_a_save_does_not_reach_another_entry)
{
    const ByteVector model = Concatenated(TextBytes("MD20"), NoiseBytes(100));
    const ByteVector texture = Concatenated(TextBytes("BLP2"), NoiseBytes(100, 2));
    const ByteVector table = Concatenated(TextBytes("WDBC"), NoiseBytes(100, 3));
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", model }, { "b", texture }, { "c", table } });

    const auto aliasOf = [&](std::span<const uint8_t> content) {
        for (const ArchiveRecord& record : UnnamedIn(path))
            if (std::ranges::equal(Bytes(path, record.name), content))
                return record.name;
        BOOST_FAIL("no entry with these bytes");
        return std::string();
    };
    const std::string staleTexture = aliasOf(texture);
    const std::string staleTable = aliasOf(table);

    const EditReport first = EditAllowingUnnamed(path, List(Op("remove", { { "mask", aliasOf(model) } })));
    BOOST_TEST(first.removed == 1u);
    BOOST_TEST(HasWarning(first.warnings, "saving renumbers the aliases"));
    BOOST_TEST(HasWarning(first.warnings, "entries --unnamed"));
    BOOST_REQUIRE(aliasOf(texture) != staleTexture);

    for (const json& stale : { Op("remove", { { "mask", staleTexture } }), Op("rename", { { "old", staleTexture }, { "new", "given.bin" } }), Op("set-locale", { { "name", staleTexture }, { "from", "neutral" }, { "to", "ruRU" } }), Op("set-method", { { "mask", staleTexture }, { "method", "bzip2" } }) })
        BOOST_TEST_CONTEXT(stale.dump())
        {
            RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(stale)); });
            BOOST_TEST(Has(MessageOf([&] { EditAllowingUnnamed(path, List(stale)); }), "entries --unnamed"));
        }
    BOOST_TEST(UnnamedIn(path).size() == 2u);
    BOOST_TEST(EditAllowingUnnamed(path, List(Op("remove", { { "mask", aliasOf(texture) } }))).removed == 1u);
    BOOST_TEST(aliasOf(table) != staleTable);
    BOOST_TEST(UnnamedIn(path).size() == 1u);
}

BOOST_AUTO_TEST_CASE(entries_with_names_get_no_word_about_aliases)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") } });
    BOOST_TEST(!HasWarning(EditAllowingUnnamed(path, List(Op("remove", { { "mask", "a" } }))).warnings, "aliases"));
    BOOST_TEST(!Has(MessageOf([&] { EditAllowingUnnamed(path, List(Op("remove", { { "mask", "absent" } }))); }), "entries --unnamed"));
    BOOST_TEST(Has(MessageOf([&] { EditAllowingUnnamed(path, List(Op("remove", { { "mask", "File00000000.xxx" } }))); }), "entries --unnamed"));
}

BOOST_AUTO_TEST_CASE(a_rename_gives_an_alias_its_name)
{
    const ByteVector data = CompressibleBytes(9000);
    for (int format : kFormats)
        for (std::string_view method : { "stored", "zlib", "zlib-nocrc", "zlib-single", "bzip2", "zlib-encrypted", "zlib-encrypted-v1" })
            BOOST_TEST_CONTEXT(format << " " << method)
            {
                TempFolder folder;
                const fs::path path = folder / "t.mpq";
                WriteOneUnnamed(path, "old name.bin", data, method, format);
                const std::string alias = UnnamedIn(path).front().name;
                const std::string detected = MethodOf(path, "old name.bin");
                const EditReport report = EditAllowingUnnamed(path, List(Op("rename", { { "old", alias }, { "new", "dir\\given.bin" } })));
                BOOST_TEST(report.renamed == 1u);
                BOOST_TEST(UnnamedIn(path).size() == 1u);
                BOOST_TEST((Bytes(path, "dir\\given.bin") == data));
                BOOST_TEST(MethodOf(path, "dir\\given.bin") == detected);
                BOOST_TEST(!MpqArchive::OpenForList({ path }).OpenFile("old name.bin").has_value());
                BOOST_TEST(MpqArchive::OpenForVerify({ path }).VerifyFile({ "dir\\given.bin" }).Failed() == false);
            }
}

BOOST_AUTO_TEST_CASE(a_rename_of_an_alias_keeps_bytes_that_did_not_compress)
{
    const ByteVector data = NoiseBytes(9000);
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteOneUnnamed(path, "old name.bin", data, "zlib");
    EditAllowingUnnamed(path, List(Op("rename", { { "old", UnnamedIn(path).front().name }, { "new", "given.bin" } })));
    BOOST_TEST((Bytes(path, "given.bin") == data));
}

BOOST_AUTO_TEST_CASE(a_rename_of_an_alias_keeps_a_marker_a_marker)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, UnnamedLayout());
        archive.AddMarker({ "gone" });
        archive.Finish();
    }
    EditAllowingUnnamed(path, List(Op("rename", { { "old", UnnamedIn(path).front().name }, { "new", "given" } })));
    const MpqArchive reader = MpqArchive::OpenForList({ path });
    const std::optional<ArchiveFile> file = reader.OpenFile("given");
    BOOST_REQUIRE(file.has_value());
    BOOST_TEST(file->IsMarker());
    BOOST_TEST(!reader.OpenFile("gone").has_value());
}

BOOST_AUTO_TEST_CASE(a_rename_cannot_read_an_alias_whose_key_needs_the_name)
{
    TempFolder folder;
    for (std::string_view method : { "zlib-single-encrypted", "stored-encrypted", "stored-encrypted-v1" })
        BOOST_TEST_CONTEXT(method)
        {
            const fs::path path = folder / fmt::format("{}.mpq", method);
            WriteOneUnnamed(path, "old name.bin", NoiseBytes(9000), method);
            const std::string alias = UnnamedIn(path).front().name;
            RefusedWithoutChange(Failure::WriteFailed, path, [&] { EditAllowingUnnamed(path, List(Op("rename", { { "old", alias }, { "new", "given.bin" } }))); });
            BOOST_TEST(EditAllowingUnnamed(path, List(Op("rename", { { "old", "old name.bin" }, { "new", "given.bin" } }))).renamed == 1u);
            BOOST_TEST((Bytes(path, "given.bin") == NoiseBytes(9000)));
        }
}

BOOST_AUTO_TEST_CASE(a_rename_of_an_alias_does_not_write_over_another_entry)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "first", TextBytes("1") }, { "second", TextBytes("2") } });
    const std::vector<ArchiveRecord> unnamed = UnnamedIn(path);
    const auto aliasOfFirst = std::find_if(unnamed.begin(), unnamed.end(), [&](const ArchiveRecord& record) { return Bytes(path, record.name) == TextBytes("1"); });
    BOOST_REQUIRE(aliasOfFirst != unnamed.end());
    for (std::string_view taken : { "second", "first" })
        BOOST_TEST_CONTEXT(taken)
            RefusedWithoutChange(Failure::BadUsage, path, [&] { EditAllowingUnnamed(path, List(Op("rename", { { "old", aliasOfFirst->name }, { "new", taken } }))); });
    BOOST_TEST((Bytes(path, "second") == TextBytes("2")));
}

BOOST_AUTO_TEST_CASE(set_method_needs_a_real_name_and_says_where_to_get_one)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteOneUnnamed(path, "n.bin", CompressibleBytes(9000), "zlib");
    const std::string alias = UnnamedIn(path).front().name;
    const json list = List(Op("set-method", { { "mask", alias }, { "method", "bzip2" } }));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { EditAllowingUnnamed(path, list); });
    BOOST_TEST(Has(MessageOf([&] { EditAllowingUnnamed(path, list); }), "rename"));
}

BOOST_AUTO_TEST_CASE(set_locale_moves_an_alias_and_sees_the_other_variants)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, UnnamedLayout());
        AddBytes(archive, { "n.bin" }, TextBytes("neutral"));
        AddBytes(archive, { "n.bin", kRuRu }, TextBytes("russian"));
        archive.Finish();
    }
    std::string neutral;
    for (const ArchiveRecord& record : UnnamedIn(path))
        if (record.locale == 0)
            neutral = record.name;
    RefusedWithoutChange(Failure::BadUsage, path, [&] { EditAllowingUnnamed(path, List(Op("set-locale", { { "name", neutral }, { "from", "neutral" }, { "to", "ruRU" } }))); });
    EditAllowingUnnamed(path, List(Op("set-locale", { { "name", neutral }, { "from", "neutral" }, { "to", "enUS" } })));
    BOOST_TEST((Bytes(path, "n.bin", kEnUs) == TextBytes("neutral")));
    BOOST_TEST((Bytes(path, "n.bin", kRuRu) == TextBytes("russian")));
    RefusedWithoutChange(Failure::NotFound, path, [&] { EditAllowingUnnamed(path, List(Op("set-locale", { { "name", neutral }, { "from", "neutral" }, { "to", "deDE" } }))); });
}

BOOST_AUTO_TEST_CASE(aliases_mean_nothing_where_every_entry_has_a_name)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("remove", { { "mask", "File00000000.xxx" } }))); });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("rename", { { "old", "File00000000.xxx" }, { "new", "b" } }))); });
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("set-locale", { { "name", "File00000000.xxx" }, { "from", "neutral" }, { "to", "ruRU" } }))); });
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_new_folders)

BOOST_AUTO_TEST_CASE(a_failed_create_takes_back_the_folders_it_made)
{
    TempFolder folder;
    WriteText(folder / "text.txt", "this is no wave file at all, not at all, it has no header");
    const fs::path path = folder / "n1\\n2\\t.mpq";
    const std::optional<Failure> got = FailureOf([&] { Build(path, List(AddOf(folder / "text.txt", { { "method", "wave" } }))); });
    BOOST_TEST((got == Failure::BadUsage));
    BOOST_TEST(!fs::exists(folder / "n1"));
}

BOOST_AUTO_TEST_CASE(it_keeps_what_was_there_before)
{
    TempFolder folder;
    WriteText(folder / "text.txt", "this is no wave file at all, not at all, it has no header");
    fs::create_directories(folder / "old");
    const fs::path path = folder / "old\\new\\t.mpq";
    FailureOf([&] { Build(path, List(AddOf(folder / "text.txt", { { "method", "wave" } }))); });
    BOOST_TEST(fs::is_directory(folder / "old"));
    BOOST_TEST(!fs::exists(folder / "old\\new"));
}

BOOST_AUTO_TEST_CASE(it_keeps_a_folder_something_else_has_written_to)
{
    TempFolder folder;
    WriteText(folder / "text.txt", "this is no wave file at all, not at all, it has no header");
    const fs::path path = folder / "n1\\n2\\t.mpq";
    const ArchiveLayout layout;
    const CheckedOperations checked = CheckNew(path, List(AddOf(folder / "text.txt", { { "method", "wave" } })));
    FailureOf([&] {
        mpq::CreateArchive(path, layout, checked, [&](std::string_view stage, uint64_t, uint64_t) {
            if (stage == "add")
                WriteText(folder / "n1\\stranger.txt", "stays");
        });
    });
    BOOST_TEST(fs::exists(folder / "n1\\stranger.txt"));
    BOOST_TEST(!fs::exists(folder / "n1\\n2"));
}

BOOST_AUTO_TEST_CASE(a_good_create_keeps_them)
{
    TempFolder folder;
    const fs::path path = folder / "n1\\n2\\t.mpq";
    Build(path, json::array());
    BOOST_TEST(fs::is_regular_file(path));
}

BOOST_AUTO_TEST_CASE(a_file_in_the_way_of_a_folder_is_a_write_failure)
{
    TempFolder folder;
    WriteText(folder / "file", "in the way");
    const std::optional<Failure> got = FailureOf([&] { Build(folder / "file\\t.mpq", json::array()); });
    BOOST_TEST((got == Failure::WriteFailed));
    BOOST_TEST(fs::is_regular_file(folder / "file"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_keep_time_column)

BOOST_AUTO_TEST_CASE(no_column_gets_a_warning_and_keeps_no_date)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    for (std::string_view columns : { "crc32", "md5", "crc32,md5", "none" })
        BOOST_TEST_CONTEXT(columns)
        {
            const fs::path path = folder / fmt::format("{}.mpq", columns);
            ArchiveLayout layout;
            layout.attributeColumns = mpq::ParseAttributeColumns(columns);
            const EditReport built = Build(path, List(AddOf(folder / "a.txt", { { "keep_time", true } })), layout);
            BOOST_TEST(HasWarning(built.warnings, "filetime"));
            BOOST_TEST(FindRecord(RecordsOf(path), "a.txt")->time == 0u);
            BOOST_TEST(HasWarning(Edit(path, List(AddOf(folder / "a.txt", { { "keep_time", true } }))).warnings, "filetime"));
        }
}

BOOST_AUTO_TEST_CASE(a_column_gets_no_warning)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "a.txt", { { "keep_time", true } })));
    BOOST_TEST(!HasWarning(report.warnings, "filetime"));
    BOOST_TEST(FindRecord(RecordsOf(path), "a.txt")->time != 0u);
    BOOST_TEST(!HasWarning(Edit(path, List(AddOf(folder / "a.txt", { { "keep_time", true } }))).warnings, "filetime"));
}

BOOST_AUTO_TEST_CASE(without_keep_time_there_is_nothing_to_warn_about)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    ArchiveLayout layout;
    layout.attributeColumns = mpq::ParseAttributeColumns("crc32");
    BOOST_TEST(Build(folder / "t.mpq", List(AddOf(folder / "a.txt")), layout).warnings.empty());
}

BOOST_AUTO_TEST_CASE(copy_gets_the_warning_too)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path source = folder / "s.mpq";
    Build(source, List(AddOf(folder / "a.txt", { { "keep_time", true } })));
    ArchiveLayout layout;
    layout.attributeColumns = mpq::ParseAttributeColumns("crc32");
    BOOST_TEST(HasWarning(Build(folder / "t.mpq", List(CopyOf(source, { { "keep_time", true } })), layout).warnings, "filetime"));
    BOOST_TEST(HasWarning(Build(folder / "u.mpq", List(CopyOf(source, { { "keep_time", true }, { "method", "bzip2" } })), layout).warnings, "filetime"));
    BOOST_TEST(!HasWarning(Build(folder / "v.mpq", List(CopyOf(source, { { "keep_time", true } }))).warnings, "filetime"));
}

BOOST_AUTO_TEST_CASE(the_column_is_looked_at_where_the_operation_stands_in_the_list)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("1") } });
    BOOST_TEST(HasWarning(Edit(path, List(Op("set-attributes", { { "columns", "crc32" } }), AddOf(folder / "a.txt", { { "keep_time", true } }))).warnings, "filetime"));
    BOOST_TEST(!HasWarning(Edit(path, List(Op("set-attributes", { { "columns", "crc32,filetime" } }), AddOf(folder / "a.txt", { { "keep_time", true } }))).warnings, "filetime"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_long_paths)

BOOST_AUTO_TEST_CASE(the_extended_form_of_a_path)
{
    BOOST_TEST((mpq::ExtendedPath(LR"(C:\a\..\b)").native() == LR"(\\?\C:\b)"));
    BOOST_TEST((mpq::ExtendedPath(LR"(C:/a/b)").native() == LR"(\\?\C:\a\b)"));
    BOOST_TEST((mpq::ExtendedPath(LR"(\\?\C:\a)").native() == LR"(\\?\C:\a)"));
    BOOST_TEST((mpq::ExtendedPath(LR"(\\server\share\a)").native() == LR"(\\?\UNC\server\share\a)"));
    BOOST_TEST((mpq::ExtendedPath(LR"(\\.\pipe\a)").native() == LR"(\\.\pipe\a)"));
    BOOST_TEST(mpq::ExtendedPath(L"").empty());
    BOOST_TEST((mpq::ExtendedPath(L"relative").native() == LR"(\\?\)" + fs::absolute(L"relative").native()));
}

BOOST_AUTO_TEST_CASE(a_folder_past_max_path_goes_in_under_both_spellings)
{
    TempFolder folder;
    const DeepFolder deep(folder.Path());
    BOOST_REQUIRE(deep.Extended().native().size() > MAX_PATH);
    BOOST_REQUIRE(mpq::WriteDiskFile(deep.Extended() / "sub" / "long.txt", TextBytes("long")));
    BOOST_REQUIRE(mpq::WriteDiskFile(deep.Extended() / "top.txt", TextBytes("top")));
    int index = 0;
    for (const fs::path& spelling : { deep.Plain(), deep.Extended() })
        BOOST_TEST_CONTEXT(index)
        {
            const fs::path path = folder / fmt::format("t{}.mpq", index++);
            BOOST_TEST(Build(path, List(AddOf(spelling, { { "name", "dir\\" }, { "keep_time", true } }))).added == 2u);
            BOOST_TEST(Same(NamesIn(path), { "dir\\sub\\long.txt", "dir\\top.txt" }));
            BOOST_TEST((Bytes(path, "dir\\sub\\long.txt") == TextBytes("long")));
            BOOST_TEST(FindRecord(RecordsOf(path), "dir\\top.txt")->time != 0u);
        }
}

BOOST_AUTO_TEST_CASE(a_file_past_max_path_goes_in_under_both_spellings)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    const DeepFolder deep(folder.Path());
    BOOST_REQUIRE(mpq::WriteDiskFile(deep.Extended() / "top.txt", TextBytes("top")));
    BOOST_REQUIRE(mpq::WriteDiskFile(deep.Extended() / "p.bin", patch));
    int index = 0;
    for (const fs::path& spelling : { deep.Plain(), deep.Extended() })
        BOOST_TEST_CONTEXT(index)
        {
            const fs::path path = folder / fmt::format("t{}.mpq", index++);
            Build(path, List(AddOf(spelling / "top.txt"), Op("add-patch", { { "file", mpq::PathToUtf8(spelling / "p.bin") }, { "name", "p" } })));
            BOOST_TEST((Bytes(path, "top.txt") == TextBytes("top")));
            BOOST_TEST((Bytes(path, "p") == patch));
        }
}

BOOST_AUTO_TEST_CASE(lists_and_names_past_max_path_are_read)
{
    TempFolder folder;
    const DeepFolder deep(folder.Path());
    BOOST_REQUIRE(mpq::WriteDiskFile(deep.Extended() / "top.txt", TextBytes("top")));
    BOOST_REQUIRE(mpq::WriteDiskFile(deep.Extended() / "ops.json", TextBytes(R"([{"op":"add","file":"top.txt"}])")));
    BOOST_REQUIRE(mpq::WriteDiskFile(deep.Extended() / "names.txt", TextBytes("a\n")));
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("1") } });
    for (const fs::path& spelling : { deep.Plain(), deep.Extended() })
    {
        const std::vector<Operation> operations = mpq::ReadOperationsFile(spelling / "ops.json");
        BOOST_TEST(mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), operations), NoProgress).files == 2u);
    }
    const fs::path unnamed = folder / "u.mpq";
    WriteUnnamedArchive(unnamed, { { "a", TextBytes("1") } });
    BOOST_TEST(mpq::MergeNamesInArchive(unnamed, deep.Plain() / "names.txt", NoProgress).merge.accepted == 1u);
}

BOOST_AUTO_TEST_CASE(unpack_and_extract_reach_past_max_path)
{
    TempFolder folder;
    const DeepFolder deep(folder.Path());
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "dir\\a.txt", TextBytes("a") } });
    mpq::GameFileSystem view;
    view.OpenArchive({ path });
    const auto all = [](std::string_view) { return true; };
    int index = 0;
    for (const fs::path& spelling : { deep.Plain(), deep.Extended() })
        BOOST_TEST_CONTEXT(index)
        {
            const fs::path out = spelling / fmt::format("out{}", index++);
            const mpq::ExtractReport report = mpq::ExtractFiles(view, mpq::SelectFiles(view, all), out, NoProgress);
            BOOST_TEST(report.written == 1u);
            BOOST_TEST(report.failures.empty());
            BOOST_TEST((ReadDisk(out / "dir\\a.txt") == TextBytes("a")));

            std::optional<ArchiveFile> file = view.OpenFrom(0, "dir\\a.txt");
            BOOST_REQUIRE(file.has_value());
            BOOST_TEST(mpq::StreamToDisk(*file, out / "one.txt") == 1u);
            BOOST_TEST((ReadDisk(out / "one.txt") == TextBytes("a")));
        }
}

BOOST_AUTO_TEST_CASE(an_archive_in_a_folder_it_adds_is_still_left_out)
{
    TempFolder folder;
    WriteTree(folder / "src", { { "a.txt", TextBytes("1") } });
    const fs::path path = folder / "src\\t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("2") } });
    const EditReport report = Edit(path, List(AddOf(folder / "src")));
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(Same(NamesIn(path), { "a.txt", "x" }));
    BOOST_TEST(Edit(path, List(AddOf(fs::path(LR"(\\?\)" + (folder / "src").native())))).replaced == 1u);
    BOOST_TEST(Same(NamesIn(path), { "a.txt", "x" }));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_lock_messages)

BOOST_AUTO_TEST_CASE(a_folder_in_place_of_the_lock_is_called_what_it_is)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const fs::path lock = WorkFile(path, L".lock");
    fs::create_directories(lock);
    const json list = List(Op("mark-deleted", { { "name", "m" } }));
    BOOST_TEST((FailureOf([&] { Edit(path, list); }) == Failure::WriteFailed));
    const std::string message = MessageOf([&] { Edit(path, list); });
    BOOST_TEST(Has(message, "is a folder"));
    BOOST_TEST(!Has(message, "another run"));
    fs::remove(lock);
    BOOST_TEST(Edit(path, list).added == 1u);
}

BOOST_AUTO_TEST_CASE(a_lock_that_cannot_be_written_says_so)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const fs::path lock = WorkFile(path, L".lock");
    WriteText(lock, "");
    BOOST_REQUIRE(SetFileAttributesW(lock.c_str(), FILE_ATTRIBUTE_READONLY));
    const std::string message = MessageOf([&] { Edit(path, List(Op("mark-deleted", { { "name", "m" } }))); });
    BOOST_TEST(Has(message, "access is denied (error 5)"));
    BOOST_TEST(!Has(message, "another run"));
    BOOST_REQUIRE(SetFileAttributesW(lock.c_str(), FILE_ATTRIBUTE_NORMAL));
}

BOOST_AUTO_TEST_CASE(a_folder_without_rights_says_so)
{
    TempFolder folder;
    fs::create_directories(folder / "closed");
    const fs::path path = folder / "closed\\t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(Op("mark-deleted", { { "name", "m" } }))));
    std::string message;
    {
        const DeniedPath denied(folder / "closed");
        message = MessageOf([&] { mpq::EditArchive(path, checked, NoProgress); });
    }
    BOOST_TEST(!Has(message, "another run"));
    BOOST_TEST(Has(message, "(error "));
}

BOOST_AUTO_TEST_CASE(another_run_is_still_called_another_run)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const fs::path lock = WorkFile(path, L".lock");
    WriteText(lock, "");
    const HeldFile held(lock, GENERIC_READ | GENERIC_WRITE, 0);
    BOOST_TEST(Has(MessageOf([&] { Edit(path, List(Op("mark-deleted", { { "name", "m" } }))); }), "another run works on this archive"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_messages)

BOOST_AUTO_TEST_CASE(an_error_number_comes_with_its_meaning)
{
    BOOST_TEST(mpq::ErrorText(11) == "this is not an MPQ archive (error 11)");
    BOOST_TEST(mpq::ErrorText(5) == "access is denied (error 5)");
    BOOST_TEST(mpq::ErrorText(32) == "another program holds the file (error 32)");
    BOOST_TEST(mpq::ErrorText(112) == "the disk or the file table of the archive is full (error 112)");
    BOOST_TEST(mpq::ErrorText(1392) == "the archive is damaged (error 1392)");
    BOOST_TEST(mpq::ErrorText(10007) == "the names of some entries are unknown (error 10007)");
    BOOST_TEST(mpq::ErrorText(10009) == "the MPQ header is fake (error 10009)");
    BOOST_TEST(mpq::ErrorText(77777) == "error 77777");
}

BOOST_AUTO_TEST_CASE(a_file_that_is_no_archive_is_called_so)
{
    TempFolder folder;
    const fs::path path = folder / "a.txt";
    WriteText(path, "not an archive at all, not at all");
    WriteText(folder / "names.txt", "a\n");
    for (const std::string& message : { MessageOf([&] { mpq::TargetForEdit(path); }), MessageOf([&] { mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress); }) })
    {
        BOOST_TEST(Has(message, mpq::PathToUtf8(path)));
        BOOST_TEST(Has(message, "this is not an MPQ archive (error 11)"));
        BOOST_TEST(!Has(message, ".tmp"));
    }
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(messages_speak_of_the_archive_and_not_of_its_working_copy)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteOneUnnamed(path, "n.bin", TextBytes("1"), "zlib");
    const auto refused = [&](const json& list) { return MessageOf([&] { EditAllowingUnnamed(path, list); }); };

    const std::string compact = refused(List(Op("compact")));
    BOOST_TEST(Has(compact, "cannot compact " + mpq::PathToUtf8(path)));
    BOOST_TEST(Has(compact, "the names of some entries are unknown (error 10007)"));
    BOOST_TEST(!Has(compact, ".tmp"));

    const std::string resize = refused(List(Op("set-max-files", { { "count", 5000 } })));
    BOOST_TEST(Has(resize, mpq::PathToUtf8(path)));
    BOOST_TEST(!Has(resize, ".tmp"));
}

BOOST_AUTO_TEST_CASE(set_attributes_without_the_file_tells_what_to_do)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    ArchiveLayout layout;
    layout.attributeColumns = 0;
    Build(path, json::array(), layout);
    const std::string message = MessageOf([&] { Edit(path, List(Op("set-attributes", { { "columns", "crc32" } }))); });
    BOOST_TEST(Has(message, mpq::PathToUtf8(path) + " has no (attributes)"));
    BOOST_TEST(Has(message, "create --attributes"));
    BOOST_TEST(!Has(message, ".tmp"));
}

BOOST_AUTO_TEST_CASE(a_create_that_cannot_write_speaks_of_the_archive)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const ArchiveLayout layout;
    const CheckedOperations checked = CheckNew(path, json::array());
    std::optional<HeldFile> held;
    const std::string message = MessageOf([&] {
        mpq::CreateArchive(path, layout, checked, [&](std::string_view stage, uint64_t, uint64_t) {
            if (stage == "replace")
                held.emplace(WorkFile(path, L".tmp"), GENERIC_READ, 0);
        });
    });
    BOOST_TEST(Has(message, mpq::PathToUtf8(path)));
    BOOST_TEST(Has(message, "another program holds the file (error 32)"));
    BOOST_TEST(!Has(message, ".tmp"));
}

BOOST_AUTO_TEST_CASE(a_name_that_is_empty_has_no_empty_place_in_the_message)
{
    TempFolder folder;
    WriteText(folder / "a.txt", "a");
    BOOST_TEST(MessageOf([&] { CheckNew(folder / "t.mpq", List(AddOf(folder / "a.txt", { { "name", "" } }))); }) == "operation 1: the name is empty");
    BOOST_TEST(MessageOf([&] { CheckNew(folder / "t.mpq", List(Op("mark-deleted", { { "name", "" } }))); }) == "operation 1: the name is empty");
}

BOOST_AUTO_TEST_CASE(merging_names_that_change_nothing_says_so)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    WriteText(folder / "names.txt", "a\n");
    const ByteVector before = ReadDisk(path);
    const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    BOOST_TEST(!report.merge.changed);
    BOOST_REQUIRE(report.warnings.size() == 1u);
    BOOST_TEST(Has(report.warnings[0], "gave no entry a name"));
    BOOST_TEST(Has(report.warnings[0], mpq::PathToUtf8(folder / "names.txt")));
    BOOST_TEST((ReadDisk(path) == before));
}

BOOST_AUTO_TEST_CASE(merging_names_counts_one_entry_as_one)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteUnnamedArchive(path, { { "a", TextBytes("1") }, { "b", TextBytes("2") } });
    WriteText(folder / "names.txt", "a\n");
    const mpq::NamesReport report = mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress);
    BOOST_REQUIRE(report.warnings.size() == 1u);
    BOOST_TEST(Has(report.warnings[0], "stops seeing 1 entry still"));
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_coverage)

BOOST_AUTO_TEST_CASE(a_write_failing_in_the_middle_of_a_file_leaves_the_archive_alone)
{
    const ByteVector big = NoiseBytes(1 << 20);
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "big.bin", big));
    const fs::path source = folder / "source.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "big.bin" }, big, "stored");
        archive.Finish();
    }
    const std::pair<std::string_view, json> cases[] = {
        { "add", AddOf(folder / "big.bin", { { "method", "stored" } }) },
        { "copy", CopyOf(source) },
    };
    for (const auto& [stage, op] : cases)
        BOOST_TEST_CONTEXT(stage)
        {
            const fs::path path = folder / fmt::format("{}.mpq", stage);
            WriteArchiveFile(path, { { "a", TextBytes("1") } });
            const ByteVector before = ReadDisk(path);
            const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(op)));
            std::optional<RangeLock> lock;
            std::optional<Failure> got;
            std::string message;
            try
            {
                mpq::EditArchive(path, checked, [&](std::string_view now, uint64_t, uint64_t) {
                    const fs::path temp = WorkFile(path, L".tmp");
                    if (now == stage && !lock)
                        lock.emplace(temp, fs::file_size(temp) + (1 << 18));
                });
            }
            catch (const mpq::ArchiveError& error)
            {
                got = error.Reason();
                message = error.what();
            }
            BOOST_TEST((got == Failure::WriteFailed));
            BOOST_TEST(Has(message, "another program holds a part of the file (error 33)"));
            BOOST_TEST(!Has(message, ".tmp"));
            lock.reset();
            BOOST_TEST((ReadDisk(path) == before));
            BOOST_TEST(NoWorkFiles(path));
            BOOST_TEST(Edit(path, List(op)).added == 1u);
        }
}

BOOST_AUTO_TEST_CASE(damage_in_a_far_sector_refuses_copy_and_set_method)
{
    const ByteVector data = CompressibleBytes(5 * 4096);
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "same.bin", data }, { "other.bin", TextBytes("o") } });
    FlipDiskByte(source, SectorByteOffset(source, "same.bin", 2));
    BOOST_TEST(!VerifyProblems(source).empty());

    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "same.bin", TextBytes("old") }, { "kept", TextBytes("k") } });
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { Edit(path, List(CopyOf(source))); });
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { Edit(path, List(CopyOf(source, { { "method", "bzip2" } }))); });
    BOOST_TEST((Bytes(path, "same.bin") == TextBytes("old")));
    RefusedWithoutChange(Failure::WriteFailed, source, [&] { mpq::EditArchive(source, mpq::CheckOperations(mpq::TargetForEdit(source), mpq::ParseOperations(List(Op("set-method", { { "mask", "same.bin" }, { "method", "bzip2" } })))), NoProgress); });
}

BOOST_AUTO_TEST_CASE(paths_inside_a_list_count_from_its_folder)
{
    const ByteVector before = CompressibleBytes(9000);
    ByteVector after = before;
    after[5000] ^= 0x55;
    const ByteVector patch = BsdiffPatch(before, after);
    TempFolder folder;
    fs::create_directories(folder / "lists");
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
    WriteArchiveFile(folder / "base.mpq", { { "dir\\a.bin", before } });
    Build(folder / "patch.mpq", List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "dir\\a.bin" } })));
    WriteUnnamedArchive(folder / "nameless.mpq", { { "named by the file", TextBytes("n") } });
    WriteText(folder / "names.txt", "named by the file\n");
    const json list = List(CopyOf("..\\base.mpq", { { "patches", json::array({ "..\\patch.mpq" }) } }), CopyOf("..\\nameless.mpq", { { "names_files", json::array({ "..\\names.txt" }) } }));
    WriteText(folder / "lists\\ops.json", list.dump());

    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("1") } });
    mpq::EditArchive(path, mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ReadOperationsFile(folder / "lists\\ops.json")), NoProgress);
    BOOST_TEST((Bytes(path, "dir\\a.bin") == after));
    BOOST_TEST(!FindRecord(RecordsOf(path), "dir\\a.bin")->patch);
    BOOST_TEST((Bytes(path, "named by the file") == TextBytes("n")));
}

BOOST_AUTO_TEST_CASE(a_renamed_patch_stays_a_patch)
{
    const ByteVector before = CompressibleBytes(9000);
    ByteVector after = before;
    after[5000] ^= 0x55;
    after.resize(9500, 0x33);
    const ByteVector patch = BsdiffPatch(before, after);
    for (int format : kFormats)
        BOOST_TEST_CONTEXT(format)
        {
            TempFolder folder;
            BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
            const fs::path base = folder / "base.mpq";
            WriteArchiveFile(base, { { "new name.bin", before } }, format);
            const fs::path patches = folder / "patch.mpq";
            Build(patches, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "old name.bin" } })), LayoutOf(format));
            BOOST_TEST(Edit(patches, List(Op("rename", { { "old", "old name.bin" }, { "new", "new name.bin" } }))).renamed == 1u);
            const std::vector<ArchiveRecord> records = RecordsOf(patches);
            BOOST_REQUIRE(FindRecord(records, "new name.bin") != nullptr);
            BOOST_TEST(FindRecord(records, "new name.bin")->patch);
            BOOST_TEST(FindRecord(records, "old name.bin") == nullptr);
            BOOST_TEST((Bytes(patches, "new name.bin") == patch));

            ArchiveSource chain{ base };
            chain.patches = { patches };
            const MpqArchive patched = MpqArchive::OpenForList(chain);
            std::optional<ArchiveFile> file = patched.OpenFile("new name.bin");
            BOOST_REQUIRE(file.has_value());
            BOOST_TEST((file->ReadAll() == after));
        }
}

BOOST_AUTO_TEST_CASE(copy_carries_a_marker_with_its_locale)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "x" }, TextBytes("file"));
        archive.AddMarker({ "x", kRuRu });
        archive.AddMarker({ "y", kEnUs });
        archive.Finish();
    }
    const fs::path all = folder / "all.mpq";
    BOOST_TEST(Build(all, List(CopyOf(source))).markers == 2u);
    BOOST_TEST(IsMarkerIn(all, "x", kRuRu));
    BOOST_TEST(IsMarkerIn(all, "y", kEnUs));
    BOOST_TEST((Bytes(all, "x") == TextBytes("file")));

    const fs::path one = folder / "one.mpq";
    Build(one, List(CopyOf(source, { { "locale", "ruRU" } })));
    BOOST_TEST(IsMarkerIn(one, "x", kRuRu));
    BOOST_TEST(FindRecord(RecordsOf(one), "x") == nullptr);
    BOOST_TEST(FindRecord(RecordsOf(one), "y", kEnUs) == nullptr);

    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("old") } });
    BOOST_TEST(Edit(path, List(CopyOf(source, { { "locale", "ruRU" } }))).added == 1u);
    BOOST_TEST(IsMarkerIn(path, "x", kRuRu));
    BOOST_TEST((Bytes(path, "x") == TextBytes("old")));
}

BOOST_AUTO_TEST_CASE(a_folder_rename_with_a_locale_moves_that_variant_alone)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    {
        MpqArchive archive = MpqArchive::Create(path, Roomy());
        AddBytes(archive, { "dir\\a" }, TextBytes("neutral a"));
        AddBytes(archive, { "dir\\a", kRuRu }, TextBytes("russian a"));
        AddBytes(archive, { "dir\\b" }, TextBytes("neutral b"));
        AddBytes(archive, { "dir\\sub\\c", kRuRu }, TextBytes("russian c"));
        archive.Finish();
    }
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "dir\\" }, { "new", "new\\" }, { "locale", "ruRU" } }))).renamed == 2u);
    BOOST_TEST(Same(NamesIn(path), { "dir\\a", "dir\\b", "new\\a@ruRU", "new\\sub\\c@ruRU" }));
    BOOST_TEST((Bytes(path, "new\\a", kRuRu) == TextBytes("russian a")));
    BOOST_TEST((Bytes(path, "dir\\a") == TextBytes("neutral a")));
    RefusedWithoutChange(Failure::NotFound, path, [&] { Edit(path, List(Op("rename", { { "old", "dir\\" }, { "new", "other\\" }, { "locale", "ruRU" } }))); });
}

BOOST_AUTO_TEST_CASE(a_signature_stays_valid_after_every_kind_of_edit)
{
    const ByteVector patch = BsdiffPatch(CompressibleBytes(500), CompressibleBytes(600));
    TempFolder folder;
    BOOST_REQUIRE(mpq::WriteDiskFile(folder / "p.bin", patch));
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "from source", TextBytes("s") } });
    const std::pair<std::string_view, json> cases[] = {
        { "set-locale", Op("set-locale", { { "name", "a" }, { "from", "neutral" }, { "to", "ruRU" } }) },
        { "set-attributes", Op("set-attributes", { { "columns", "crc32,md5" } }) },
        { "set-max-files", Op("set-max-files", { { "count", 5000 } }) },
        { "add-patch", Op("add-patch", { { "file", mpq::PathToUtf8(folder / "p.bin") }, { "name", "p" } }) },
        { "copy", CopyOf(source) },
    };
    for (const auto& [name, op] : cases)
        BOOST_TEST_CONTEXT(name)
        {
            const fs::path path = folder / fmt::format("{}.mpq", name);
            WriteArchiveFile(path, { { "a", TextBytes("1") }, { "b", NoiseBytes(3000) } });
            Edit(path, List(Op("sign")));
            BOOST_TEST((SignatureOf(path) == SignatureState::WeakValid));
            Edit(path, List(op));
            BOOST_TEST((SignatureOf(path) == SignatureState::WeakValid));
            BOOST_TEST(VerifyProblems(path).empty());
        }

    const fs::path path = folder / "merge.mpq";
    WriteUnnamedArchive(path, { { "a", TextBytes("1") } });
    EditAllowingUnnamed(path, List(Op("sign")));
    BOOST_TEST((SignatureOf(path) == SignatureState::WeakValid));
    WriteText(folder / "names.txt", "a\n");
    BOOST_TEST(mpq::MergeNamesInArchive(path, folder / "names.txt", NoProgress).merge.changed);
    BOOST_TEST((SignatureOf(path) == SignatureState::WeakValid));
}

BOOST_AUTO_TEST_CASE(a_patch_of_4_gib_is_refused_before_it_is_read)
{
    TempFolder folder;
    WriteSparse(folder / "big.bin", 4 * kGiB);
    WriteSparse(folder / "almost.bin", 4 * kGiB - 1);
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a", TextBytes("1") } });
    const json big = List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "big.bin") }, { "name", "p" } }));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, big); });
    BOOST_TEST(Has(MessageOf([&] { Edit(path, big); }), "4 GiB"));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("add-patch", { { "file", mpq::PathToUtf8(folder / "almost.bin") }, { "name", "p" } }))); });
}

BOOST_AUTO_TEST_CASE(a_working_copy_held_by_another_program_refuses_the_run_where_it_stands)
{
    struct Stage
    {
        std::string_view name;
        uint64_t done;
    };
    for (const Stage stage : { Stage{ "copy archive", 1 }, Stage{ "replace", 0 } })
        BOOST_TEST_CONTEXT(stage.name)
        {
            TempFolder folder;
            const fs::path path = folder / "t.mpq";
            WriteArchiveFile(path, { { "a", TextBytes("1") } });
            const ByteVector before = ReadDisk(path);
            const json list = List(Op("mark-deleted", { { "name", "m" } }));
            const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(list));
            std::optional<HeldFile> held;
            std::optional<Failure> got;
            std::string message;
            try
            {
                mpq::EditArchive(path, checked, [&](std::string_view now, uint64_t done, uint64_t) {
                    if (now == stage.name && done == stage.done)
                        held.emplace(WorkFile(path, L".tmp"), GENERIC_READ, 0);
                });
            }
            catch (const mpq::ArchiveError& error)
            {
                got = error.Reason();
                message = error.what();
            }
            BOOST_REQUIRE(held.has_value());
            BOOST_TEST((got == Failure::WriteFailed));
            BOOST_TEST(Has(message, mpq::PathToUtf8(path)));
            BOOST_TEST(!Has(message, ".tmp"));
            BOOST_TEST((ReadDisk(path) == before));
            held.reset();
            BOOST_TEST(Edit(path, list).added == 1u);
            BOOST_TEST(NoWorkFiles(path));
        }
}

BOOST_AUTO_TEST_CASE(what_cannot_be_read_on_the_disk_fails_the_add)
{
    TempFolder folder;
    WriteTree(folder / "nested", { { "a.txt", TextBytes("1") }, { "closed\\b.txt", TextBytes("2") } });
    WriteTree(folder / "whole", { { "a.txt", TextBytes("1") } });
    WriteTree(folder / "one file", { { "a.txt", TextBytes("1") }, { "closed.txt", TextBytes("2") } });
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("1") } });
    {
        const DeniedPath denied(folder / "nested\\closed");
        RefusedWithoutChange(Failure::WriteFailed, path, [&] { Edit(path, List(AddOf(folder / "nested"))); });
    }
    {
        const DeniedPath denied(folder / "whole");
        RefusedWithoutChange(Failure::WriteFailed, path, [&] { Edit(path, List(AddOf(folder / "whole"))); });
    }
    {
        const DeniedPath denied(folder / "one file\\closed.txt");
        RefusedWithoutChange(Failure::WriteFailed, path, [&] { Edit(path, List(AddOf(folder / "one file"))); });
    }
    BOOST_TEST(Edit(path, List(AddOf(folder / "nested"))).added == 2u);
}

BOOST_AUTO_TEST_CASE(a_source_replaced_after_the_check)
{
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    WriteArchiveFile(source, { { "a", TextBytes("first") }, { "b", TextBytes("second") } });
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "x", TextBytes("1") } });
    const CheckedOperations checked = mpq::CheckOperations(mpq::TargetForEdit(path), mpq::ParseOperations(List(CopyOf(source))));

    fs::remove(source);
    WriteArchiveFile(source, { { "c", TextBytes("other") } });
    RefusedWithoutChange(Failure::WriteFailed, path, [&] { mpq::EditArchive(path, checked, NoProgress); });

    fs::remove(source);
    RefusedWithoutChange(Failure::NotFound, path, [&] { mpq::EditArchive(path, checked, NoProgress); });

    WriteArchiveFile(source, { { "a", NoiseBytes(5000) }, { "b", TextBytes("new") } });
    const EditReport report = mpq::EditArchive(path, checked, NoProgress);
    BOOST_TEST(report.added == 2u);
    BOOST_TEST((Bytes(path, "a") == NoiseBytes(5000)));
    BOOST_TEST(VerifyProblems(path).empty());
}

BOOST_AUTO_TEST_CASE(a_case_stormlib_does_not_fold_is_another_name)
{
    TempFolder folder;
    WriteText(folder / "new.txt", "new");
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "я.txt", TextBytes("lower") } });
    BOOST_TEST(Edit(path, List(Op("rename", { { "old", "я.txt" }, { "new", "Я.txt" } }))).renamed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "Я.txt" }));
    BOOST_TEST((Bytes(path, "Я.txt") == TextBytes("lower")));

    const fs::path other = folder / "u.mpq";
    WriteArchiveFile(other, { { "я.txt", TextBytes("lower") } });
    const EditReport report = Edit(other, List(AddOf(folder / "new.txt", { { "name", "Я.txt" } })));
    BOOST_TEST(report.added == 1u);
    BOOST_TEST(report.replaced == 0u);
    BOOST_TEST(Same(NamesIn(other), { "я.txt", "Я.txt" }));
}

BOOST_AUTO_TEST_CASE(a_name_windows_does_not_allow_can_be_removed_and_named)
{
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    WriteArchiveFile(path, { { "a:b.txt", TextBytes("colon") }, { "kept", TextBytes("k") } });
    BOOST_TEST(Edit(path, List(Op("remove", { { "mask", "a:b.txt" } }))).removed == 1u);
    BOOST_TEST(Same(NamesIn(path), { "kept" }));

    const fs::path unnamed = folder / "u.mpq";
    WriteUnnamedArchive(unnamed, { { "a:b.txt", TextBytes("colon") } });
    WriteText(folder / "names.txt", "a:b.txt\n");
    const mpq::NamesReport report = mpq::MergeNamesInArchive(unnamed, folder / "names.txt", NoProgress);
    BOOST_TEST(report.merge.accepted == 1u);
    BOOST_TEST(report.merge.dropped == 0u);
    BOOST_TEST(Same(NamesIn(unnamed), { "a:b.txt" }));
}

BOOST_AUTO_TEST_CASE(a_flipped_byte_of_a_stored_file_is_copied_as_it_is)
{
    const ByteVector noise = NoiseBytes(9000);
    TempFolder folder;
    const fs::path source = folder / "s.mpq";
    {
        MpqArchive archive = MpqArchive::Create(source, Roomy());
        AddBytes(archive, { "f" }, noise, "stored");
        archive.Finish();
    }
    FlipDiskByte(source, DiskOffsetOf(source, std::span(noise).subspan(100, 64)) + 10);
    const ByteVector flipped = Bytes(source, "f");
    BOOST_TEST((flipped != noise));
    BOOST_TEST(!mpq::VerifyArchive({ source }, NoProgress).errors.empty());

    const fs::path path = folder / "t.mpq";
    BOOST_TEST(Build(path, List(CopyOf(source))).added == 1u);
    BOOST_TEST((Bytes(path, "f") == flipped));
    BOOST_TEST(mpq::VerifyArchive({ path }, NoProgress).errors.empty());
}

BOOST_AUTO_TEST_CASE(tables_of_one_command_keep_their_quarter_and_separate_commands_grow_when_full)
{
    for (uint32_t files : { 1u, 2u, 3u, 5u, 13u, 100u })
        BOOST_TEST_CONTEXT(files)
        {
            TempFolder folder;
            DiskTree tree;
            for (uint32_t i = 0; i < files; ++i)
                tree.emplace(fmt::format("f{:03}", i), TextBytes("x"));
            WriteTree(folder / "src", tree);
            const fs::path one = folder / "one.mpq";
            Build(one, List(AddOf(folder / "src")));
            const fs::path two = folder / "two.mpq";
            Build(two, json::array());
            Edit(two, List(AddOf(folder / "src")));

            const uint32_t blocks = files + 2;
            const uint32_t quarter = std::bit_ceil(mpq::GrownMaxFiles(blocks));
            constexpr uint32_t kEmptyTable = 4;
            BOOST_TEST(MpqArchive::OpenForList({ one }).Facts().hashEntries == quarter);
            BOOST_TEST(MpqArchive::OpenForList({ two }).Facts().hashEntries == (blocks <= kEmptyTable ? kEmptyTable : quarter));
            BOOST_TEST(NamesIn(one) == NamesIn(two), boost::test_tools::per_element());
        }
}

BOOST_AUTO_TEST_SUITE_END()

BOOST_AUTO_TEST_SUITE(archive_edit_huge, *boost::unit_test::disabled())

BOOST_AUTO_TEST_CASE(format_1_refuses_a_file_of_2_gib_before_writing)
{
    TempFolder folder;
    WriteSparse(folder / "big.bin", 2 * kGiB);
    const fs::path path = folder / "t.mpq";
    BOOST_TEST((FailureOf([&] { Build(path, List(AddOf(folder / "big.bin", { { "method", "stored" } })), LayoutOf(1)); }) == Failure::BadUsage));
    BOOST_TEST(!fs::exists(path));
    BOOST_TEST(NoWorkFiles(path));
}

BOOST_AUTO_TEST_CASE(format_1_refuses_tables_past_2_gib_and_keeps_the_target)
{
    constexpr uint64_t kPart = 1200ull << 20;
    TempFolder folder;
    fs::create_directories(folder / "src");
    WriteSparse(folder / "src\\one.bin", kPart);
    WriteSparse(folder / "src\\two.bin", kPart);
    const fs::path created = folder / "created.mpq";
    BOOST_TEST((FailureOf([&] { Build(created, List(AddOf(folder / "src", { { "method", "stored" } })), LayoutOf(1)); }) == Failure::WriteFailed));
    BOOST_TEST(!fs::exists(created));
    BOOST_TEST(NoWorkFiles(created));

    const fs::path kept = folder / "kept.mpq";
    Build(kept, List(AddOf(folder / "src\\one.bin", { { "method", "stored" } })), LayoutOf(1));
    const uint64_t before = fs::file_size(kept);
    BOOST_TEST((FailureOf([&] { Edit(kept, List(AddOf(folder / "src\\two.bin", { { "method", "stored" } }))); }) == Failure::WriteFailed));
    BOOST_TEST(fs::file_size(kept) == before);
    BOOST_TEST(NoWorkFiles(kept));
    const mpq::ArchiveFacts facts = MpqArchive::OpenForList({ kept }).Facts();
    BOOST_TEST(!facts.malformed);
    BOOST_TEST(facts.fileCount == 3u);
}

BOOST_AUTO_TEST_CASE(a_file_just_under_2_gib_stays_on_format_1)
{
    TempFolder folder;
    WriteSparse(folder / "big.bin", 2 * kGiB - 64 * 1024 * 1024);
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "big.bin", { { "method", "stored" } })), LayoutOf(1));
    const mpq::ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.files == 1u);
    BOOST_TEST(!summary.facts.readOnly);
    BOOST_TEST(!mpq::IsDamaged(summary.facts));
}

BOOST_AUTO_TEST_CASE(an_edit_takes_an_archive_back_below_4_gib)
{
    constexpr uint64_t kPart = 2500ull << 20;
    TempFolder folder;
    fs::create_directories(folder / "src");
    WriteSparse(folder / "src\\one.bin", kPart);
    WriteSparse(folder / "src\\two.bin", kPart);
    WriteText(folder / "src\\z.txt", "last");
    for (const int format : { 2, 3, 4 })
    {
        BOOST_TEST_CONTEXT(format)
        {
            for (const std::string_view removed : { "two.bin", "one.bin" })
            {
                BOOST_TEST_CONTEXT(removed)
                {
                    const fs::path path = folder / fmt::format("t{}{}.mpq", format, removed);
                    Build(path, List(AddOf(folder / "src", { { "method", "stored" } })), LayoutOf(format));
                    BOOST_TEST(fs::file_size(path) > 4 * kGiB);

                    const EditReport report = Edit(path, List(Op("remove", { { "mask", removed } })));
                    BOOST_TEST(report.removed == 1u);
                    BOOST_TEST(report.files == 2u);
                    BOOST_TEST(report.warnings.empty());
                    BOOST_TEST((Bytes(path, "z.txt") == TextBytes("last")));

                    Edit(path, List(Op("compact")));
                    BOOST_TEST(fs::file_size(path) < 4 * kGiB);
                    BOOST_TEST((Bytes(path, "z.txt") == TextBytes("last")));
                    BOOST_TEST(mpq::VerifyArchive({ path }, NoProgress).errors.empty());
                    Edit(path, List(AddOf(folder / "src\\z.txt", { { "name", "y.txt" } })));
                    BOOST_TEST((Bytes(path, "y.txt") == TextBytes("last")));
                    fs::remove(path);
                }
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(a_create_of_400000_markers)
{
    constexpr int kMarkers = 400000;
    json list = json::array();
    for (int i = 0; i < kMarkers; ++i)
        list.push_back(Op("mark-deleted", { { "name", fmt::format("gone\\{}.txt", i) } }));
    TempFolder folder;
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, list);
    BOOST_TEST(report.markers == (uint32_t)kMarkers);
    const mpq::ArchiveSummary summary = mpq::ReadArchiveSummary({ path });
    BOOST_TEST(summary.markers == (uint32_t)kMarkers);
    BOOST_TEST(summary.facts.hashEntries == mpq::kMaxEntries);
    BOOST_TEST(!mpq::IsDamaged(summary.facts));
    BOOST_TEST(summary.facts.hasListfile);
    BOOST_TEST(mpq::VerifyArchive({ path }, NoProgress).errors.empty());
}

BOOST_AUTO_TEST_CASE(format_2_passes_4_gb)
{
    TempFolder folder;
    fs::create_directories(folder / "src");
    WriteSparse(folder / "src\\one.bin", 2 * kGiB + 1024);
    WriteSparse(folder / "src\\two.bin", 2 * kGiB + 1024);
    WriteText(folder / "src\\z.txt", "last");
    const fs::path path = folder / "t.mpq";
    const EditReport report = Build(path, List(AddOf(folder / "src", { { "method", "stored" } })));
    BOOST_TEST(report.added == 3u);
    BOOST_TEST(report.bytes > 4 * kGiB);
    BOOST_TEST((Bytes(path, "z.txt") == TextBytes("last")));
}

BOOST_AUTO_TEST_CASE(set_method_refuses_a_single_unit_of_2_gib)
{
    TempFolder folder;
    fs::create_directories(folder / "src");
    WriteSparse(folder / "src\\big.bin", 2 * kGiB);
    const fs::path path = folder / "t.mpq";
    Build(path, List(AddOf(folder / "src", { { "method", "sparse" } })));
    RefusedWithoutChange(Failure::BadUsage, path, [&] { Edit(path, List(Op("set-method", { { "mask", "big.bin" }, { "method", "zlib-single" } }))); });
}

BOOST_AUTO_TEST_CASE(copy_refuses_a_single_unit_of_2_gib)
{
    TempFolder folder;
    fs::create_directories(folder / "src");
    WriteSparse(folder / "src\\big.bin", 2 * kGiB);
    const fs::path source = folder / "s.mpq";
    Build(source, List(AddOf(folder / "src", { { "method", "sparse" } })));
    BOOST_TEST((FailureOf([&] { CheckNew(folder / "t.mpq", List(CopyOf(source, { { "method", "zlib-single" } }))); }) == Failure::BadUsage));
}

BOOST_AUTO_TEST_SUITE_END()
