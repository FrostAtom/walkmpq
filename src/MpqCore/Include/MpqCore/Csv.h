#pragma once

#include <string>
#include <string_view>

namespace mpq
{
    class CsvWriter
    {
    public:
        explicit CsvWriter(char separator = ';') : m_sep(separator) {}

        void Cell(std::string_view text)
        {
            if (m_column++)
                m_out += m_sep;
            if (text.find_first_of(std::string_view(&m_sep, 1)) == std::string_view::npos &&
                text.find_first_of("\"\r\n") == std::string_view::npos)
            {
                m_out += text;
                return;
            }
            m_out += '"';
            for (char c : text)
            {
                if (c == '"')
                    m_out += '"';
                m_out += c;
            }
            m_out += '"';
        }

        void EndRow()
        {
            m_out += '\n';
            m_column = 0;
        }

        std::string Take() { return std::move(m_out); }
        const std::string& Text() const { return m_out; }

    private:
        char m_sep;
        size_t m_column = 0;
        std::string m_out;
    };
}
