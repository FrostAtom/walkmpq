#include "Headers.h"

#include "Mcp.h"
#include "Encode.h"

#include <chrono>

#include <fcntl.h>
#include <io.h>
#include <iostream>

namespace mcp
{
    namespace
    {
        constexpr const char* kSupportedVersions[] = { "2025-06-18", "2025-03-26", "2024-11-05" };

        enum RpcError
        {
            ParseError = -32700,
            InvalidRequest = -32600,
            MethodNotFound = -32601,
            InvalidParams = -32602,
            InternalError = -32603,
        };

        template <class... Args>
        void Log(fmt::format_string<Args...> format, Args&&... args)
        {
            fmt::print(stderr, "{}\n", fmt::format(format, std::forward<Args>(args)...));
            std::fflush(stderr);
        }
    }

    ToolResult& ToolResult::Text(const std::string& text)
    {
        content.push_back({ { "type", "text" }, { "text", text } });
        return *this;
    }

    ToolResult& ToolResult::Json(const json& value)
    {
        return Text(mpq::DumpJson(value));
    }

    ToolResult& ToolResult::Image(const std::vector<uint8_t>& png)
    {
        content.push_back({ { "type", "image" }, { "data", enc::Base64(png.data(), png.size()) }, { "mimeType", "image/png" } });
        return *this;
    }

    bool Args::Has(const char* key) const
    {
        return m_j.is_object() && m_j.contains(key) && !m_j[key].is_null();
    }

    std::string Args::Str(const char* key, const std::string& fallback) const
    {
        if (!Has(key))
            return fallback;
        const json& v = m_j[key];
        if (v.is_string())
            return v.get<std::string>();
        if (v.is_number() || v.is_boolean())
            return v.dump();
        throw ToolError(std::string("argument '") + key + "' must be a string");
    }

    std::string Args::Require(const char* key) const
    {
        if (!Has(key))
            throw ToolError(std::string("missing required argument '") + key + "'");
        const std::string s = Str(key);
        if (s.empty())
            throw ToolError(std::string("argument '") + key + "' must not be empty");
        return s;
    }

    std::string Args::RequireText(const char* key) const
    {
        const json& v = Value(key);
        if (!v.is_string())
            throw ToolError(std::string("argument '") + key + "' must be a string");
        if (v.get_ref<const std::string&>().empty())
            throw ToolError(std::string("argument '") + key + "' must not be empty");
        return v.get<std::string>();
    }

    int64_t Args::Int(const char* key, int64_t fallback) const
    {
        if (!Has(key))
            return fallback;
        const json& v = m_j[key];
        if (v.is_number_integer())
            return v.get<int64_t>();
        if (v.is_number_float() && std::fabs(v.get<double>()) < 9e18)
            return (int64_t)v.get<double>();
        if (v.is_string())
        {
            const std::string s = v.get<std::string>();
            char* end = nullptr;
            const long long n = std::strtoll(s.c_str(), &end, 0);
            if (end && *end == 0 && !s.empty())
                return n;
        }
        throw ToolError(std::string("argument '") + key + "' must be an integer");
    }

    int64_t Args::NonNegative(const char* key, int64_t fallback) const
    {
        const int64_t value = Int(key, fallback);
        if (value < 0)
            throw ToolError(std::string("argument '") + key + "' must not be negative");
        return value;
    }

    int64_t Args::Positive(const char* key, int64_t fallback) const
    {
        const int64_t value = Int(key, fallback);
        if (value < 1)
            throw ToolError(std::string("argument '") + key + "' must be at least 1");
        return value;
    }

    uint32_t Args::WholeNumber(const char* key, uint32_t fallback) const
    {
        if (!Has(key))
            return fallback;
        const json& v = m_j[key];
        if (!v.is_number_integer())
            throw ToolError(std::string("argument '") + key + "' must be an integer");
        if (v < 0)
            throw ToolError(std::string("argument '") + key + "' must not be negative");
        if (v > UINT32_MAX)
            throw ToolError(fmt::format("argument '{}' must be at most {}", key, UINT32_MAX));
        return v.get<uint32_t>();
    }

    bool Args::Flag(const char* key) const
    {
        if (!Has(key))
            return false;
        const json& v = m_j[key];
        if (!v.is_boolean())
            throw ToolError(std::string("argument '") + key + "' must be true or false");
        return v.get<bool>();
    }

    std::vector<std::string> Args::StrList(const char* key) const
    {
        std::vector<std::string> list;
        if (!Has(key))
            return list;
        const json& v = m_j[key];
        if (!v.is_array() || !std::all_of(v.begin(), v.end(), [](const json& item) { return item.is_string(); }))
            throw ToolError(std::string("argument '") + key + "' must be an array of strings");
        for (const json& item : v)
            list.push_back(item.get<std::string>());
        return list;
    }

    const json& Args::Value(const char* key) const
    {
        if (!Has(key))
            throw ToolError(std::string("missing required argument '") + key + "'");
        return m_j[key];
    }

    std::optional<std::string> Args::KeyOutside(std::span<const std::string_view> allowed) const
    {
        for (auto it = m_j.begin(); it != m_j.end(); ++it)
            if (!it->is_null() && std::find(allowed.begin(), allowed.end(), it.key()) == allowed.end())
                return it.key();
        return std::nullopt;
    }

    json Prop(const char* type, const std::string& description)
    {
        return { { "type", type }, { "description", description } };
    }

    json EnumProp(std::vector<std::string> values, const std::string& description)
    {
        return { { "type", "string" }, { "enum", std::move(values) }, { "description", description } };
    }

    json ArrayProp(const char* itemType, const std::string& description)
    {
        return { { "type", "array" }, { "items", { { "type", itemType } } }, { "description", description } };
    }

    json Schema(json properties, std::vector<std::string> required)
    {
        json s = { { "type", "object" }, { "properties", std::move(properties) } };
        if (!required.empty())
            s["required"] = required;
        return s;
    }

    Server::Server(std::string name, std::string version, std::string instructions)
        : m_name(std::move(name)), m_version(std::move(version)), m_instructions(std::move(instructions))
    {
    }

    void Server::Add(Tool tool)
    {
        m_tools.push_back(std::move(tool));
    }

    json Server::Error(const json& id, int code, const std::string& message)
    {
        return { { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } };
    }

    json Server::Result(const json& id, json result)
    {
        return { { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move(result) } };
    }

    json Server::ListTools() const
    {
        json tools = json::array();
        for (const auto& t : m_tools)
            tools.push_back({ { "name", t.name }, { "description", t.description }, { "inputSchema", t.inputSchema } });
        return { { "tools", tools } };
    }

    json Server::CallTool(const json& params)
    {
        const std::string name = params.value("name", "");
        auto it = std::find_if(m_tools.begin(), m_tools.end(), [&](const Tool& t) { return t.name == name; });
        if (it == m_tools.end())
            throw std::invalid_argument("unknown tool: " + name);
        json args = params.contains("arguments") && params["arguments"].is_object() ? params["arguments"] : json::object();
        const auto start = std::chrono::steady_clock::now();
        try
        {
            ToolResult r = it->run(args);
            if (m_verbose)
                Log("[{}] ok in {:.3f} s", name, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
            return { { "content", std::move(r.content) }, { "isError", false } };
        }
        catch (const ToolError& e)
        {
            if (m_verbose)
                Log("[{}] error: {}", name, e.what());
            return { { "content", json::array({ { { "type", "text" }, { "text", e.what() } } }) }, { "isError", true } };
        }
        catch (const std::exception& e)
        {
            Log("[{}] exception: {}", name, e.what());
            return { { "content", json::array({ { { "type", "text" }, { "text", std::string("internal error: ") + e.what() } } }) }, { "isError", true } };
        }
    }

    json Server::Dispatch(const json& id, const std::string& method, const json& params)
    {
        if (method == "initialize")
        {
            std::string version = params.value("protocolVersion", "");
            if (std::find(std::begin(kSupportedVersions), std::end(kSupportedVersions), version) == std::end(kSupportedVersions))
                version = kSupportedVersions[0];
            return Result(id, {
                { "protocolVersion", version },
                { "capabilities", { { "tools", { { "listChanged", false } } } } },
                { "serverInfo", { { "name", m_name }, { "version", m_version } } },
                { "instructions", m_instructions },
            });
        }
        if (method == "ping")
            return Result(id, json::object());
        if (method == "tools/list")
            return Result(id, ListTools());
        if (method == "tools/call")
        {
            try
            {
                return Result(id, CallTool(params));
            }
            catch (const std::invalid_argument& e)
            {
                return Error(id, InvalidParams, e.what());
            }
        }
        return Error(id, MethodNotFound, "method not found: " + method);
    }

    json Server::Handle(const json& msg)
    {
        if (!msg.is_object() || !msg.contains("method") || !msg["method"].is_string())
            return Error(msg.is_object() && msg.contains("id") ? msg["id"] : json(nullptr), InvalidRequest, "invalid request");
        const std::string method = msg["method"].get<std::string>();
        const json params = msg.contains("params") ? msg["params"] : json::object();
        const bool notification = !msg.contains("id") || msg["id"].is_null();
        if (m_verbose)
            Log("<- {}{}", method, notification ? " (notification)" : "");
        if (notification)
            return nullptr;
        try
        {
            return Dispatch(msg["id"], method, params);
        }
        catch (const std::exception& e)
        {
            Log("{}: {}", method, e.what());
            return Error(msg["id"], InvalidParams, e.what());
        }
    }

    int Server::Run()
    {
        // stdout carries only protocol messages; keep it binary so no "\r\n" translation happens
        _setmode(_fileno(stdout), _O_BINARY);
        _setmode(_fileno(stdin), _O_BINARY);

        std::string line;
        while (std::getline(std::cin, line))
        {
            boost::algorithm::trim(line);
            if (line.empty())
                continue;
            json msg = json::parse(line, nullptr, false);
            json reply;
            if (msg.is_discarded())
                reply = Error(nullptr, ParseError, "parse error");
            else if (msg.is_array())
            {
                reply = json::array();
                for (const auto& m : msg)
                    if (json r = Handle(m); !r.is_null())
                        reply.push_back(std::move(r));
                if (reply.empty())
                    continue;
            }
            else
                reply = Handle(msg);
            if (reply.is_null())
                continue;
            const std::string text = mpq::DumpJson(reply);
            std::fwrite(text.data(), 1, text.size(), stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
        }
        return 0;
    }
}
