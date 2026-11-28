#pragma once

#include <MpqCore/CommandLine.h>
#include <MpqCore/DbcDatabase.h>
#include <MpqCore/GameFileSystem.h>

#include <filesystem>
#include <memory>
#include <string>

namespace mcp
{
    class Server;
}

class Session
{
public:
    Session(std::filesystem::path root, mpq::ClientOptions client) : m_root(std::move(root)), m_client(std::move(client)) {}

    void Open(const std::filesystem::path& root, const std::string& locale);
    void ReleaseArchive(const std::filesystem::path& archive);

    const mpq::GameFileSystem& Fs();
    mpq::DbcDatabase& Db();

private:
    std::filesystem::path m_root;
    mpq::ClientOptions m_client;
    std::string m_locale;
    std::unique_ptr<mpq::GameFileSystem> m_fs;
    std::unique_ptr<mpq::DbcDatabase> m_db;
};

void RegisterTools(mcp::Server& server, Session& session);
