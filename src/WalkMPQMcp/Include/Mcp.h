#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <MpqCore/Json.h>
#include <MpqCore/Strings.h>

namespace mcp
{
    using mpq::json;

    struct ToolError : std::runtime_error
    {
        using std::runtime_error::runtime_error;
    };

    struct ToolResult
    {
        json content = json::array();

        ToolResult& Text(const std::string& text);
        ToolResult& Json(const json& value);
        ToolResult& Image(const std::vector<uint8_t>& png);
    };

    struct Tool
    {
        std::string name;
        std::string description;
        json inputSchema;
        std::function<ToolResult(const json& args)> run;
    };

    class Args
    {
    public:
        explicit Args(const json& j) : m_j(j) {}

        bool Has(const char* key) const;
        std::string Str(const char* key, const std::string& fallback = {}) const;
        std::string Require(const char* key) const;
        std::string RequireText(const char* key) const;
        int64_t Int(const char* key, int64_t fallback) const;
        int64_t NonNegative(const char* key, int64_t fallback) const;
        int64_t Positive(const char* key, int64_t fallback) const;
        uint32_t WholeNumber(const char* key, uint32_t fallback) const;
        bool Flag(const char* key) const;
        std::vector<std::string> StrList(const char* key) const;
        const json& Value(const char* key) const;
        std::filesystem::path Path(const char* key) const { return mpq::PathFromUtf8(Str(key)); }
        std::optional<std::string> KeyOutside(std::span<const std::string_view> allowed) const;

    private:
        const json& m_j;
    };

    class Server
    {
    public:
        Server(std::string name, std::string version, std::string instructions);

        void Add(Tool tool);
        void SetVerbose(bool verbose) { m_verbose = verbose; }

        int Run();

        json Handle(const json& msg);

    private:
        json Dispatch(const json& id, const std::string& method, const json& params);
        json CallTool(const json& params);
        json ListTools() const;

        static json Error(const json& id, int code, const std::string& message);
        static json Result(const json& id, json result);

        std::string m_name;
        std::string m_version;
        std::string m_instructions;
        std::vector<Tool> m_tools;
        bool m_verbose = false;
    };

    json Prop(const char* type, const std::string& description);
    json EnumProp(std::vector<std::string> values, const std::string& description);
    json ArrayProp(const char* itemType, const std::string& description);
    json Schema(json properties, std::vector<std::string> required = {});
}
