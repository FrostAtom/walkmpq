#include "Headers.h"

#include "Session.h"
#include "Mcp.h"

namespace fs = std::filesystem;

namespace
{
    constexpr std::chrono::seconds kQueryTimeout{ 30 };

    std::string CaseFoldedCanonical(const fs::path& path)
    {
        std::error_code ec;
        return una::cases::to_casefold_utf8(mpq::PathToUtf8(fs::weakly_canonical(path, ec)));
    }

    bool IsInsideFolder(const fs::path& path, const fs::path& folder)
    {
        return CaseFoldedCanonical(path).starts_with(CaseFoldedCanonical(folder) + '\\');
    }
}

void Session::Open(const fs::path& rootArg, const std::string& localeArg)
{
    fs::path root = rootArg.empty() ? m_root : rootArg;
    if (root.empty())
        throw mcp::ToolError("no game root given: pass 'root' or start the server with a <game-root> argument");
    std::error_code ec;
    if (!fs::is_directory(root / "Data", ec))
        throw mcp::ToolError("no Data\\ folder under " + mpq::PathToUtf8(root));

    auto gfs = std::make_unique<mpq::GameFileSystem>();
    bool opened = false;
    try
    {
        opened = gfs->Open(root, localeArg.empty() ? m_client.locale : localeArg);
    }
    catch (const std::invalid_argument& e)
    {
        throw mcp::ToolError(e.what());
    }
    if (!opened)
    {
        std::string detail;
        for (const auto& a : gfs->Archives())
            if (a.entry.exists && !a.handle)
                detail += "\n  " + a.entry.relative + ": " + a.error;
        throw mcp::ToolError("no archives could be opened under " + mpq::PathToUtf8(root) + detail);
    }
    m_db.reset();
    m_fs = std::move(gfs);
    m_root = root;
    m_locale = m_fs->Locale();
}

void Session::ReleaseArchive(const fs::path& archive)
{
    if (!m_fs || !IsInsideFolder(archive, m_root / "Data"))
        return;
    m_db.reset();
    m_fs.reset();
}

const mpq::GameFileSystem& Session::Fs()
{
    if (!m_fs)
        Open({}, m_locale);
    return *m_fs;
}

mpq::DbcDatabase& Session::Db()
{
    const mpq::GameFileSystem& gfs = Fs();
    if (!m_db)
    {
        m_db = std::make_unique<mpq::DbcDatabase>(gfs, m_client.wdbFolder, m_client.branch);
        m_db->SetQueryTimeout(kQueryTimeout);
    }
    return *m_db;
}
