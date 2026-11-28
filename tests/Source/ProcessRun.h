#pragma once

#include <MpqCore/Json.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace test
{
    struct Ran
    {
        int exitCode = -1;
        std::string arguments;
        std::string out;
        std::string err;
    };

    std::string TextOf(const std::filesystem::path& file);
    std::string Quoted(const std::filesystem::path& path);
    std::string RequestLine(int id, std::string_view method, const mpq::json& params);
    std::string ToolLine(int id, std::string_view tool, const mpq::json& args);

    Ran RunCommand(const std::filesystem::path& captureFolder, std::string_view command, std::string_view input = {});

    class ChildProcess
    {
    public:
        ChildProcess(const std::filesystem::path& captureFolder, const std::string& commandLine, std::string_view input = {});
        ~ChildProcess();
        ChildProcess(const ChildProcess&) = delete;
        ChildProcess& operator=(const ChildProcess&) = delete;

        std::string Out() const;
        std::string Err() const;
        bool Alive() const;
        int Wait() const;
        void Kill() const;
        uint64_t PeakCommitBytes() const;

    private:
        std::filesystem::path m_captureFolder;
        void* m_process = nullptr;
    };
}
