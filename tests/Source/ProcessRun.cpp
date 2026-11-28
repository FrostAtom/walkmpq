#include "ProcessRun.h"

#include <MpqCore/Strings.h>

#include <span>
#include <stdexcept>

#include <stdlib.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <psapi.h>

namespace fs = std::filesystem;

namespace test
{
    namespace
    {
        void WriteInput(const fs::path& in, std::string_view input)
        {
            if (!mpq::WriteDiskFile(in, std::span((const uint8_t*)input.data(), input.size())))
                throw std::runtime_error("cannot write the input of a process");
        }

        class InheritedFile
        {
        public:
            InheritedFile(const fs::path& path, DWORD access, DWORD disposition)
            {
                SECURITY_ATTRIBUTES inherited{ sizeof(inherited), nullptr, TRUE };
                m_handle = CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherited, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (m_handle == INVALID_HANDLE_VALUE)
                    throw std::runtime_error("cannot open a file for a process: " + mpq::PathToUtf8(path));
            }
            ~InheritedFile() { CloseHandle(m_handle); }
            InheritedFile(const InheritedFile&) = delete;
            InheritedFile& operator=(const InheritedFile&) = delete;

            HANDLE Handle() const { return m_handle; }

        private:
            HANDLE m_handle;
        };
    }

    std::string TextOf(const fs::path& file)
    {
        const auto bytes = mpq::ReadDiskFile(file);
        return bytes ? std::string(bytes->begin(), bytes->end()) : std::string();
    }

    std::string Quoted(const fs::path& path)
    {
        return fmt::format("\"{}\"", mpq::PathToUtf8(path));
    }

    std::string RequestLine(int id, std::string_view method, const mpq::json& params)
    {
        return mpq::DumpJson({ { "jsonrpc", "2.0" }, { "id", id }, { "method", method }, { "params", params } }) + "\n";
    }

    std::string ToolLine(int id, std::string_view tool, const mpq::json& args)
    {
        return RequestLine(id, "tools/call", { { "name", tool }, { "arguments", args } });
    }

    Ran RunCommand(const fs::path& captureFolder, std::string_view command, std::string_view input)
    {
        const fs::path in = captureFolder / "in.txt", out = captureFolder / "out.txt", err = captureFolder / "err.txt";
        WriteInput(in, input);
        Ran ran;
        ran.arguments = command;
        ran.exitCode = _wsystem(mpq::PathFromUtf8(fmt::format("\"{} < {} > {} 2> {}\"", command, Quoted(in), Quoted(out), Quoted(err))).c_str());
        ran.out = TextOf(out);
        ran.err = TextOf(err);
        return ran;
    }

    ChildProcess::ChildProcess(const fs::path& captureFolder, const std::string& commandLine, std::string_view input) : m_captureFolder(captureFolder)
    {
        const fs::path in = captureFolder / "in.txt";
        WriteInput(in, input);
        const InheritedFile standardIn(in, GENERIC_READ, OPEN_EXISTING);
        const InheritedFile standardOut(captureFolder / "out.txt", GENERIC_WRITE, CREATE_ALWAYS);
        const InheritedFile standardErr(captureFolder / "err.txt", GENERIC_WRITE, CREATE_ALWAYS);

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = standardIn.Handle();
        startup.hStdOutput = standardOut.Handle();
        startup.hStdError = standardErr.Handle();
        std::wstring writableLine = mpq::PathFromUtf8(commandLine).native();
        PROCESS_INFORMATION started{};
        if (!CreateProcessW(nullptr, writableLine.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &started))
            throw std::runtime_error(fmt::format("cannot start {}: error {}", commandLine, GetLastError()));
        CloseHandle(started.hThread);
        m_process = started.hProcess;
    }

    ChildProcess::~ChildProcess()
    {
        Kill();
        CloseHandle(m_process);
    }

    std::string ChildProcess::Out() const
    {
        return TextOf(m_captureFolder / "out.txt");
    }

    std::string ChildProcess::Err() const
    {
        return TextOf(m_captureFolder / "err.txt");
    }

    bool ChildProcess::Alive() const
    {
        return WaitForSingleObject(m_process, 0) == WAIT_TIMEOUT;
    }

    int ChildProcess::Wait() const
    {
        WaitForSingleObject(m_process, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(m_process, &code);
        return (int)code;
    }

    void ChildProcess::Kill() const
    {
        constexpr UINT kKilled = 0xDEAD;
        if (Alive())
            TerminateProcess(m_process, kKilled);
        WaitForSingleObject(m_process, INFINITE);
    }

    uint64_t ChildProcess::PeakCommitBytes() const
    {
        PROCESS_MEMORY_COUNTERS counters{};
        if (!GetProcessMemoryInfo(m_process, &counters, sizeof(counters)))
            throw std::runtime_error("cannot read the memory counters of a process");
        return counters.PeakPagefileUsage;
    }
}
