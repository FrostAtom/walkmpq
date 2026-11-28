#include "Browser.h"
#include "Dialogs.h"
#include "Theme.h"

#include <MpqCore/Strings.h>

namespace fs = std::filesystem;
using mpq::ContainsI;
using mpq::HumanSize;
using mpq::WithThousands;
using theme::MutedText;
using theme::Tooltip;

namespace
{
    constexpr size_t kMaxSearchResults = 20000;
    constexpr size_t kMaxTextPreview = 4 * 1024 * 1024;
    constexpr size_t kMaxHexPreview = 1024 * 1024;
    constexpr size_t kMaxSqlHistory = 50;
    constexpr int kMaxTableColumns = 511;
    constexpr float kIcon = 16.0f;
    constexpr float kPad = 8.0f;
    constexpr ImGuiMouseButton kMouseBack = 3;
    constexpr ImGuiMouseButton kMouseForward = 4;

    const boost::unordered_flat_set<std::string_view> kTextExtensions = {
        "txt", "lua", "xml", "toc", "wtf", "html", "htm", "ini", "xsd", "css", "js",
        "sig", "lst", "csv", "md", "cfg", "url", "trs", "bat", "log",
    };
    const boost::unordered_flat_set<std::string_view> kImageExtensions = { "blp", "png", "tga" };
    const boost::unordered_flat_set<std::string_view> kModelExtensions = { "m2", "wmo", "adt", "wdt", "skin", "anim" };
    const boost::unordered_flat_set<std::string_view> kAudioExtensions = { "wav", "mp3", "ogg" };
    const boost::unordered_flat_map<std::string_view, const char*> kTypeNames = {
        { "dbc", "DBC table" }, { "db2", "DB2 table" }, { "lua", "Lua script" }, { "xml", "XML document" }, { "blp", "BLP texture" },
        { "tga", "TGA image" }, { "m2", "M2 model" },     { "wmo", "WMO object" },   { "adt", "ADT terrain" },
    };
    constexpr const char* kColTypeNames[] = { "int", "uint", "float", "string", "packed bytes", "localized string", "byte" };

    // By mpq::ClientRelease.
    constexpr const char* kLoadOrderNotes[] = {
        "Exactly how Wow.exe 3.3.5a opens the game data: a file is read from the archive with the highest priority "
        "that contains it. Wildcard patches (patch-?.MPQ, patch-<locale>-?.MPQ) are sorted by their full path, "
        "followed by patch.MPQ and patch-<locale>.MPQ, then the base archives from the client's table.",
        "Exactly how Wow-64.exe 5.4.8 opens the game data: a file is read from the archive with the highest priority "
        "that contains it, and a patch there is applied to the versions below it. Each update build puts its patch cache "
        "(Data\\Cache) above its wow-update archive, newest first: the locale updates above the locale archives, "
        "the base updates above the base archives.",
    };
    constexpr const char* kNoFieldNames = "no field names known for this table";
    static_assert(std::size(kColTypeNames) == (size_t)mpq::ColType::Byte + 1);

    HWND MainHwnd()
    {
        return (HWND)ImGui::GetMainViewport()->PlatformHandleRaw;
    }

    fs::path SettingsPath()
    {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        return fs::path(exe).replace_extension(L".cfg");
    }

    std::string Extension(std::string_view name)
    {
        return mpq::ToLower(std::string(mpq::Extension(name)));
    }

    const char* Leaf(const std::string& name)
    {
        return name.c_str() + (mpq::Leaf(name).data() - name.data());
    }

    uint32_t IconTint(std::string_view ext)
    {
        if (ext == "dbc" || ext == "db2")
            return theme::kDbcTint;
        if (kTextExtensions.contains(ext))
            return 0xDDEBF9;
        if (kImageExtensions.contains(ext))
            return 0xF5E1F0;
        if (kModelExtensions.contains(ext))
            return 0xFBE9D0;
        if (kAudioExtensions.contains(ext))
            return 0xE4DDF6;
        return 0xFFFFFF;
    }

    std::string TypeName(const std::string& ext)
    {
        if (ext.empty())
            return "File";
        if (auto it = kTypeNames.find(ext); it != kTypeNames.end())
            return it->second;
        return boost::algorithm::to_upper_copy(ext) + (kAudioExtensions.contains(ext) ? " audio" : " file");
    }

    bool VSplitterDragEnded(const char* id, float& value, float minV, float maxV)
    {
        ImGui::SameLine(0, 0);
        ImGui::InvisibleButton(id, ImVec2(6.0f, ImGui::GetContentRegionAvail().y));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (hot)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActive())
            value = std::clamp(value + ImGui::GetIO().MouseDelta.x, minV, maxV);
        if (hot)
        {
            ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
            float x = (mn.x + mx.x) * 0.5f;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x, mn.y), ImVec2(x, mx.y), theme::Rgb(theme::kAccent), 2.0f);
        }
        const bool released = ImGui::IsItemDeactivated();
        ImGui::SameLine(0, 0);
        return released;
    }

    bool HSplitterDragEnded(const char* id, float& value, float minV, float maxV)
    {
        ImGui::InvisibleButton(id, ImVec2(ImGui::GetContentRegionAvail().x, 6.0f));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (hot)
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActive())
            value = std::clamp(value - ImGui::GetIO().MouseDelta.y, minV, maxV);
        ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        float y = (mn.y + mx.y) * 0.5f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(mn.x, y), ImVec2(mx.x, y),
                                            hot ? theme::Rgb(theme::kAccent) : theme::Rgb(theme::kBorder), hot ? 2.0f : 1.0f);
        return ImGui::IsItemDeactivated();
    }

    void BeginPane(const char* id, const ImVec2& size)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Col(theme::kPaneBg));
        ImGui::BeginChild(id, size, ImGuiChildFlags_Borders);
        ImGui::PopStyleColor();
    }

    void MutedHeadersRow()
    {
        ImGui::PushStyleColor(ImGuiCol_Text, theme::Col(theme::kTextMuted));
        ImGui::TableHeadersRow();
        ImGui::PopStyleColor();
    }

    ImVec2 RowSelectable(bool selected)
    {
        ImVec2 pos = ImGui::GetCursorScreenPos();
        if (selected)
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, theme::Col(theme::kSelectionHov));
        ImGui::Selectable("##row", selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);
        if (selected)
            ImGui::PopStyleColor();
        return pos;
    }

    bool DoubleClicked()
    {
        return ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    }

    bool ClickedAny()
    {
        return ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right);
    }

    void IconLabel(void (*icon)(float), const char* text)
    {
        icon(kIcon);
        ImGui::SameLine();
        ImGui::TextUnformatted(text);
    }

    void RightAlignedMuted(const std::string& s)
    {
        float w = ImGui::CalcTextSize(s.c_str()).x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - w));
        MutedText("%s", s.c_str());
    }

    void RightAlignedStatus(const std::string& s)
    {
        float w = ImGui::CalcTextSize(s.c_str()).x;
        ImGui::SameLine(ImGui::GetWindowWidth() - w - ImGui::GetStyle().WindowPadding.x);
        MutedText("%s", s.c_str());
    }

    struct FileTable
    {
        bool open;
        explicit FileTable(const char* id, int columns, ImGuiTableFlags extra = 0)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8, 3));
            open = ImGui::BeginTable(id, columns,
                                     ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV |
                                         ImGuiTableFlags_NoBordersInBody | ImGuiTableFlags_SizingFixedFit | extra);
            if (open)
                ImGui::TableSetupScrollFreeze(0, 1);
        }
        ~FileTable()
        {
            if (open)
                ImGui::EndTable();
            ImGui::PopStyleVar();
        }
    };

    struct GridTable
    {
        bool open;
        int columns;
        GridTable(const char* id, size_t dataColumns)
        {
            columns = (int)std::min<size_t>(dataColumns, kMaxTableColumns);
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6, 2));
            ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, theme::Col(theme::kPaneBgAlt));
            ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, theme::Col(theme::kWindowBg));
            open = ImGui::BeginTable(id, columns + 1,
                                     ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY |
                                         ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_HighlightHoveredColumn);
            if (open)
            {
                ImGui::TableSetupScrollFreeze(1, 1);
                ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed);
            }
        }
        void NamedColumn(const char* name)
        {
            float w = std::max(48.0f, ImGui::CalcTextSize(name).x + ImGui::GetStyle().CellPadding.x * 2 + 4);
            ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthFixed, w);
        }
        ~GridTable()
        {
            if (open)
                ImGui::EndTable();
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar();
        }
    };

    template <class Fn>
    void Clipped(size_t count, Fn&& fn)
    {
        ImGuiListClipper clipper;
        clipper.Begin((int)count);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                fn(i);
    }
}

Browser::Browser(IDirect3DDevice9* device)
    : m_device(device)
{
    LoadSettings();
}

Browser::~Browser()
{
    if (m_loadThread.joinable())
        m_loadThread.join();
    ReleaseImageTexture();
}

void Browser::LoadSettings()
{
    std::ifstream f(SettingsPath());
    std::string line;
    while (std::getline(f, line))
    {
        auto value = [&](std::string_view key) -> const char* {
            return line.rfind(key, 0) == 0 ? line.c_str() + key.size() : nullptr;
        };
        if (const char* v = value("root="))
            m_root = v;
        else if (const char* v = value("locale="))
            m_locale = v;
        else if (const char* v = value("nav="))
            m_navWidth = (float)std::atof(v);
        else if (const char* v = value("preview="))
            m_previewHeight = (float)std::atof(v);
        else if (const char* v = value("showpreview="))
            m_showPreview = *v != '0';
    }
}

void Browser::SaveSettings()
{
    std::ofstream f(SettingsPath(), std::ios::trunc);
    f << "root=" << m_root << "\n"
      << "locale=" << m_locale << "\n"
      << "nav=" << m_navWidth << "\n"
      << "preview=" << m_previewHeight << "\n"
      << "showpreview=" << (m_showPreview ? 1 : 0) << "\n";
}

void Browser::StartLoad()
{
    if (m_loading)
        return;

    fs::path root = mpq::PathFromUtf8(m_root);
    std::error_code ec;
    if (!fs::is_directory(root / "Data", ec))
    {
        m_error = "No Data folder under the selected path";
        return;
    }
    if (m_loadThread.joinable())
        m_loadThread.join();

    m_error.clear();
    m_status.clear();
    m_selected = -1;
    m_previewKind = PreviewKind::None;
    m_searchResults.clear();
    m_lastSearch.clear();
    m_search.clear();
    m_nodes.clear();
    m_rows.clear();
    m_history.clear();
    m_historyPos = -1;
    m_currentNode = 0;
    m_view = View::Files;
    m_db.reset();
    m_sqlResult = mpq::SqlResult();
    m_sqlError.clear();
    m_sqlRan = false;
    m_sqlTables.clear();
    m_sqlDescribed.clear();
    m_fs.reset();

    m_loading = true;
    m_loadDone = false;
    m_loadThread = std::thread([this, root, locale = m_locale]() {
        auto fsys = std::make_unique<mpq::GameFileSystem>();
        try
        {
            m_loadOk = fsys->Open(root, locale, &m_progress);
            if (m_loadOk)
                fsys->BuildIndex(&m_progress);
        }
        catch (const std::exception& e)
        {
            m_loadOk = false;
            m_loadError = e.what();
        }
        m_loadedFs = std::move(fsys);
        m_loadDone = true;
    });
}

void Browser::FinishLoad()
{
    if (m_loadThread.joinable())
        m_loadThread.join();
    m_fs = std::move(m_loadedFs);
    m_loading = false;
    m_loadDone = false;

    if (!m_loadOk)
    {
        m_error = m_loadError.empty() ? "No archives could be opened" : "Load failed: " + m_loadError;
        m_loadError.clear();
        m_view = View::Archives;
        return;
    }
    m_locale = m_fs->Locale();
    SaveSettings();
    BuildTree();
    m_db = std::make_unique<mpq::DbcDatabase>(*m_fs, fs::path(), mpq::SpellText::Branch::Both);
    m_sqlTables = m_db->AvailableTables();
    NavigateTo(0);
}

void Browser::BuildTree()
{
    m_nodes.clear();
    m_nodes.push_back(Node{ "" });
    boost::unordered_flat_map<std::pair<int, std::string>, int> lookup;

    const auto& files = m_fs->Files();
    for (int fi = 0; fi < (int)files.size(); ++fi)
    {
        const std::string& name = files[fi].name;
        int node = 0;
        for (size_t start = 0, sep; (sep = name.find('\\', start)) != std::string::npos; start = sep + 1)
        {
            std::string part = name.substr(start, sep - start);
            auto [it, inserted] = lookup.try_emplace({ node, mpq::ToLower(part) }, (int)m_nodes.size());
            if (inserted)
            {
                m_nodes.push_back(Node{ std::move(part), node });
                m_nodes[node].dirs.push_back(it->second);
            }
            node = it->second;
        }
        m_nodes[node].files.push_back(fi);
        for (int n = node; n >= 0; n = m_nodes[n].parent)
            ++m_nodes[n].fileCountRec;
    }

    for (auto& n : m_nodes)
        std::sort(n.dirs.begin(), n.dirs.end(),
                  [this](int a, int b) { return _stricmp(m_nodes[a].name.c_str(), m_nodes[b].name.c_str()) < 0; });
}

void Browser::ShowNode(int nodeIndex)
{
    m_currentNode = nodeIndex;
    m_view = View::Files;
    m_revealNode = nodeIndex;
    m_search.clear();
    m_lastSearch.clear();
    RebuildListing();
}

void Browser::NavigateTo(int nodeIndex)
{
    if (nodeIndex < 0 || nodeIndex >= (int)m_nodes.size())
        return;
    m_history.resize(m_historyPos + 1);
    m_history.push_back(nodeIndex);
    m_historyPos = (int)m_history.size() - 1;
    ShowNode(nodeIndex);
}

void Browser::NavigateBack()
{
    if (m_historyPos > 0)
        ShowNode(m_history[--m_historyPos]);
}

void Browser::NavigateForward()
{
    if (m_historyPos + 1 < (int)m_history.size())
        ShowNode(m_history[++m_historyPos]);
}

void Browser::NavigateUp()
{
    if (m_view != View::Files)
        NavigateTo(m_currentNode);
    else if (m_currentNode > 0)
        NavigateTo(m_nodes[m_currentNode].parent);
}

void Browser::RevealFile(int fileIndex)
{
    Select(fileIndex);
    NavigateTo(NodeForFile(fileIndex));
    m_scrollToSelected = true;
}

int Browser::NodeForFile(int fileIndex) const
{
    const std::string& name = FileName(fileIndex);
    int node = 0;
    for (size_t start = 0, sep; (sep = name.find('\\', start)) != std::string::npos; start = sep + 1)
    {
        std::string_view part(name.data() + start, sep - start);
        const auto& dirs = m_nodes[node].dirs;
        auto it = std::find_if(dirs.begin(), dirs.end(), [&](int d) { return mpq::EqualsI(m_nodes[d].name, part); });
        if (it == dirs.end())
            break;
        node = *it;
    }
    return node;
}

std::string Browser::NodePath(int nodeIndex) const
{
    std::string out;
    for (int n = nodeIndex; n > 0; n = m_nodes[n].parent)
        out = out.empty() ? m_nodes[n].name : m_nodes[n].name + '\\' + out;
    return out;
}

void Browser::RebuildListing()
{
    m_rows.clear();
    if (m_nodes.empty())
        return;
    const Node& n = m_nodes[m_currentNode];
    m_rows.reserve(n.dirs.size() + n.files.size());
    for (int d : n.dirs)
        m_rows.push_back({ true, d });
    for (int f : n.files)
        m_rows.push_back({ false, f });
    SortListing();
}

void Browser::SortListing()
{
    const auto& files = m_fs->Files();
    auto compareFiles = [&](const mpq::FileEntry& a, const mpq::FileEntry& b) {
        switch (m_sortColumn)
        {
        case 1: return (a.size > b.size) - (a.size < b.size);
        case 2: return _stricmp(Extension(a.name).c_str(), Extension(b.name).c_str());
        case 3: return m_fs->Archives()[a.archive].entry.priority - m_fs->Archives()[b.archive].entry.priority;
        case 4: return a.shadowed - b.shadowed;
        default: return 0;
        }
    };
    std::stable_sort(m_rows.begin(), m_rows.end(), [&](const Row& a, const Row& b) {
        if (a.isDir != b.isDir)
            return a.isDir;
        int r;
        if (a.isDir)
            r = _stricmp(m_nodes[a.index].name.c_str(), m_nodes[b.index].name.c_str());
        else
        {
            r = compareFiles(files[a.index], files[b.index]);
            if (r == 0)
                r = _stricmp(Leaf(files[a.index].name), Leaf(files[b.index].name));
        }
        return m_sortAscending ? r < 0 : r > 0;
    });
}

void Browser::RunSearch()
{
    m_searchResults.clear();
    m_searchTruncated = false;
    if (!m_fs)
        return;

    std::vector<std::string> terms;
    boost::algorithm::split(terms, m_lastSearch, boost::algorithm::is_space(), boost::algorithm::token_compress_on);
    std::erase(terms, std::string());
    if (terms.empty())
        return;

    std::string scope = NodePath(m_currentNode);
    if (!scope.empty())
        scope += '\\';

    const auto& files = m_fs->Files();
    for (int i = 0; i < (int)files.size(); ++i)
    {
        const std::string& n = files[i].name;
        if (!mpq::StartsWithI(n, scope))
            continue;
        if (!std::all_of(terms.begin(), terms.end(), [&](const std::string& t) { return ContainsI(n, t); }))
            continue;
        if (m_searchResults.size() >= kMaxSearchResults)
        {
            m_searchTruncated = true;
            break;
        }
        m_searchResults.push_back(i);
    }
}

void Browser::Select(int fileIndex)
{
    if (!m_fs || fileIndex < 0 || fileIndex >= (int)m_fs->Files().size() || m_selected == fileIndex)
        return;
    m_error.clear();
    m_selected = fileIndex;
    const auto& entry = m_fs->Files()[fileIndex];
    m_selectedArchives = m_fs->FindAllArchives(entry.name);
    LoadPreview(m_selectedArchives.empty() ? entry.archive : m_selectedArchives.front());
}

void Browser::ResetDbcRows()
{
    m_dbcRows.resize(m_dbc.RecordCount());
    std::iota(m_dbcRows.begin(), m_dbcRows.end(), 0u);
}

void Browser::LoadPreview(int archiveIndex)
{
    m_previewArchive = archiveIndex;
    m_previewKind = PreviewKind::None;
    m_previewError.clear();
    m_text.clear();
    m_dbcRows.clear();
    m_lastDbcFilter.clear();
    m_dbcFilter.clear();
    m_data.clear();
    m_dataOk = false;
    ReleaseImageTexture();
    m_image = mpq::Image();
    m_zoom = 0.0f;

    if (m_selected < 0)
        return;
    const std::string& name = FileName(m_selected);

    auto data = m_fs->ReadFrom(archiveIndex, name);
    if (!data)
    {
        m_previewError = "Failed to read the file from " + ArchiveName(archiveIndex);
        return;
    }
    m_data = std::move(*data);
    m_dataOk = true;

    const std::string ext = Extension(name);
    std::string err;
    if (ext == "dbc" || ext == "db2")
    {
        if (m_dbc.Load(m_data, &err))
        {
            m_previewKind = PreviewKind::Dbc;
            m_dbcLayout = mpq::ResolveLayout(m_dbc, mpq::FindSchema(m_fs->Release(), name));
            ResetDbcRows();
            return;
        }
        m_previewError = "DBC: " + err;
    }
    else if (ext == "blp" || ext == "tga")
    {
        if (mpq::DecodeImage(ext, m_data, m_image, &err))
        {
            UploadImageTexture();
            m_previewKind = PreviewKind::Image;
            return;
        }
        m_previewError = "Image: " + err;
    }
    else if (kTextExtensions.contains(ext))
    {
        m_text.assign((const char*)m_data.data(), std::min(m_data.size(), kMaxTextPreview));
        for (char& c : m_text)
            if (const unsigned char u = (unsigned char)c; u == 0xC0 || u == 0xC1 || u >= 0xF5)
                c = '?';
        m_previewKind = PreviewKind::Text;
        return;
    }
    m_previewKind = PreviewKind::Hex;
}

bool Browser::ExtractToFolder(const fs::path& outDir, const std::string& name)
{
    auto data = m_fs->Read(name);
    return data && mpq::WriteDiskFile(outDir / mpq::PathFromUtf8(name), *data);
}

void Browser::ExtractSelected()
{
    if (m_selected < 0 || !m_dataOk)
        return;
    std::wstring fileName = mpq::PathFromUtf8(FileName(m_selected)).filename().wstring();
    auto target = dialogs::SaveFile(MainHwnd(), L"Extract file", fileName);
    if (!target)
        return;
    m_error.clear();
    m_status.clear();
    if (mpq::WriteDiskFile(*target, m_data))
        m_status = "Extracted to " + mpq::PathToUtf8(*target);
    else
        m_error = "Cannot write " + mpq::PathToUtf8(*target);
}

void Browser::ExtractFolder(int nodeIndex)
{
    auto target = dialogs::PickFolder(MainHwnd(), L"Extract folder to...");
    if (!target)
        return;

    size_t count = 0, failed = 0;
    std::vector<int> stack{ nodeIndex };
    while (!stack.empty())
    {
        int n = stack.back();
        stack.pop_back();
        for (int fi : m_nodes[n].files)
            ++(ExtractToFolder(*target, FileName(fi)) ? count : failed);
        stack.insert(stack.end(), m_nodes[n].dirs.begin(), m_nodes[n].dirs.end());
    }
    m_error.clear();
    m_status = "Extracted " + WithThousands(count) + " files to " + mpq::PathToUtf8(*target);
    if (failed)
        m_error = WithThousands(failed) + " files could not be extracted to " + mpq::PathToUtf8(*target);
}

void Browser::CopyToClipboard(const std::string& text)
{
    ImGui::SetClipboardText(text.c_str());
    m_status = "Copied to clipboard";
}

void Browser::Draw()
{
    if (m_loadDone)
        FinishLoad();

    ImGuiIO& io = ImGui::GetIO();
    if (!io.WantTextInput && Ready())
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace))
            NavigateUp();
        if ((io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) || ImGui::IsMouseClicked(kMouseBack))
            NavigateBack();
        if ((io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) || ImGui::IsMouseClicked(kMouseForward))
            NavigateForward();
    }

    DrawCommandBar();
    ImGui::Spacing();
    DrawAddressBar();
    ImGui::Spacing();

    const float statusH = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("body", ImVec2(0, -statusH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    {
        const float maxNav = std::max(160.0f, ImGui::GetContentRegionAvail().x - 360.0f);
        m_navWidth = std::clamp(m_navWidth, 160.0f, maxNav);

        ImGui::BeginChild("nav", ImVec2(m_navWidth, 0), ImGuiChildFlags_None);
        DrawNavPane();
        ImGui::EndChild();

        if (VSplitterDragEnded("navsplit", m_navWidth, 160.0f, maxNav))
            SaveSettings();

        BeginPane("content", ImVec2(0, 0));
        DrawContent();
        ImGui::EndChild();
    }
    ImGui::EndChild();

    DrawStatusBar();
}

void Browser::DrawCommandBar()
{
    ImGui::AlignTextToFramePadding();
    MutedText("Game folder");
    ImGui::SameLine();

    const float right = 70.0f + 90.0f + 100.0f + 130.0f + ImGui::GetStyle().ItemSpacing.x * 6;
    ImGui::SetNextItemWidth(-right);
    const bool enter = ImGui::InputTextWithHint("##root", "C:\\Games\\World of Warcraft", &m_root, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Browse...", ImVec2(90, 0)))
        if (auto p = dialogs::PickFolder(MainHwnd(), L"Select the World of Warcraft folder"))
            m_root = mpq::PathToUtf8(*p);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    ImGui::InputTextWithHint("##locale", "auto", &m_locale);
    Tooltip("Locale (enUS, ruRU, ...). Leave empty to detect it from Data\\<locale>\\locale-<locale>.MPQ");
    ImGui::SameLine();
    ImGui::BeginDisabled(m_loading);
    if (theme::AccentButton("Load", ImVec2(100, 0)) || (enter && !m_loading))
        StartLoad();
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (m_showPreview)
        ImGui::PushStyleColor(ImGuiCol_Button, theme::Col(theme::kSelection));
    const bool toggled = ImGui::Button("Preview pane", ImVec2(130, 0));
    if (m_showPreview)
        ImGui::PopStyleColor();
    if (toggled)
    {
        m_showPreview = !m_showPreview;
        SaveSettings();
    }
}

void Browser::DrawAddressBar()
{
    const bool ready = Ready();

    if (theme::ToolButton("<", ready && m_historyPos > 0))
        NavigateBack();
    Tooltip("Back (Alt+Left)");
    ImGui::SameLine(0, 2);
    if (theme::ToolButton(">", ready && m_historyPos + 1 < (int)m_history.size()))
        NavigateForward();
    Tooltip("Forward (Alt+Right)");
    ImGui::SameLine(0, 2);
    if (theme::ToolButton("^", ready && (m_currentNode > 0 || m_view != View::Files)))
        NavigateUp();
    Tooltip("Up (Backspace)");
    ImGui::SameLine();

    const float searchW = 280.0f;
    const ImVec2 size(ImGui::GetContentRegionAvail().x - searchW - ImGui::GetStyle().ItemSpacing.x, ImGui::GetFrameHeight());
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    ImGui::GetWindowDrawList()->AddRectFilled(pos, end, theme::Rgb(theme::kPaneBg), ImGui::GetStyle().FrameRounding);
    ImGui::GetWindowDrawList()->AddRect(pos, end, theme::Rgb(theme::kBorder), ImGui::GetStyle().FrameRounding);

    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, ImGui::GetStyle().FramePadding.y));
    ImGui::BeginChild("crumbs", size, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::SetCursorPosX(4);
    ImGui::AlignTextToFramePadding();
    if (!ready)
        MutedText(m_fs ? "Load order" : "No game loaded");
    else if (m_view == View::Archives)
        IconLabel(theme::ArchiveIcon, "Load order");
    else if (m_view == View::Sql)
        IconLabel([](float s) { theme::FileIcon(s, theme::kDbcTint); }, "SQL over DBC tables");
    else
        DrawBreadcrumbs();
    ImGui::EndChild();
    ImGui::PopStyleVar();

    ImGui::SameLine();
    ImGui::SetNextItemWidth(searchW);
    ImGui::BeginDisabled(!ready);
    const std::string hint = ready && m_currentNode > 0 ? "Search " + m_nodes[m_currentNode].name : "Search";
    ImGui::InputTextWithHint("##search", hint.c_str(), &m_search);
    ImGui::EndDisabled();
    if (ready && m_lastSearch != m_search)
    {
        m_lastSearch = m_search;
        RunSearch();
        m_view = m_lastSearch.empty() ? View::Files : View::Search;
    }
}

void Browser::DrawBreadcrumbs()
{
    std::vector<int> chain;
    for (int n = m_currentNode; n >= 0; n = m_nodes[n].parent)
        chain.push_back(n);
    if (m_view == View::Search)
    {
        MutedText("Search results in");
        ImGui::SameLine();
    }
    for (auto it = chain.rbegin(); it != chain.rend(); ++it)
    {
        ImGui::PushID(*it);
        if (theme::ToolButton(*it == 0 ? Leaf(m_root) : m_nodes[*it].name.c_str()))
            NavigateTo(*it);
        ImGui::PopID();
        if (std::next(it) != chain.rend())
        {
            ImGui::SameLine(0, 0);
            ImGui::AlignTextToFramePadding();
            MutedText(">");
            ImGui::SameLine(0, 0);
        }
    }
}

void Browser::DrawNavPane()
{
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4, 3));
    ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, 14.0f);

    if (!Ready())
    {
        ImGui::Spacing();
        MutedText("Pick the game folder and press Load");
    }
    else
    {
        ImGuiTreeNodeFlags rootFlags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_OpenOnArrow |
                                       ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_FramePadding;
        if (m_view == View::Files && m_currentNode == 0)
            rootFlags |= ImGuiTreeNodeFlags_Selected;
        if (m_revealNode >= 0)
            ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        const bool open = ImGui::TreeNodeEx("##root", rootFlags, "");
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            NavigateTo(0);
        ImGui::SameLine(0, 4);
        IconLabel(theme::ArchiveIcon, Leaf(m_root));
        if (open)
        {
            for (int d : m_nodes[0].dirs)
                DrawNavTree(d);
            ImGui::TreePop();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        auto leaf = [this](const char* id, View view, void (*icon)(float), const char* label) {
            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_Leaf |
                                       ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_FramePadding;
            if (m_view == view)
                flags |= ImGuiTreeNodeFlags_Selected;
            ImGui::TreeNodeEx(id, flags, "");
            if (ImGui::IsItemClicked())
                m_view = view;
            ImGui::SameLine(0, 4);
            IconLabel(icon, label);
        };
        leaf("##archives", View::Archives, theme::ArchiveIcon, "Load order");
        leaf("##sql", View::Sql, [](float s) { theme::FileIcon(s, theme::kDbcTint); }, "SQL (DBC tables)");
    }

    m_revealNode = -1;
    ImGui::PopStyleVar(3);
}

void Browser::DrawNavTree(int nodeIndex)
{
    Node& node = m_nodes[nodeIndex];

    bool onRevealPath = false;
    for (int n = m_revealNode; n >= 0 && !onRevealPath; n = m_nodes[n].parent)
        onRevealPath = n == nodeIndex;
    if (onRevealPath && m_revealNode != nodeIndex)
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_FramePadding;
    if (node.dirs.empty())
        flags |= ImGuiTreeNodeFlags_Leaf;
    if (m_view == View::Files && m_currentNode == nodeIndex)
        flags |= ImGuiTreeNodeFlags_Selected;

    const bool open = ImGui::TreeNodeEx((void*)(intptr_t)nodeIndex, flags, "");
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
        NavigateTo(nodeIndex);
    if (m_revealNode == nodeIndex && m_view == View::Files)
        ImGui::SetScrollHereY();
    if (ImGui::BeginPopupContextItem())
    {
        MutedText("%s files", WithThousands(node.fileCountRec).c_str());
        ImGui::Separator();
        int navigateTo = -1;
        DrawDirContextMenu(nodeIndex, navigateTo);
        ImGui::EndPopup();
        if (navigateTo >= 0)
            NavigateTo(navigateTo);
    }
    ImGui::SameLine(0, 4);
    IconLabel(theme::FolderIcon, node.name.c_str());

    if (open)
    {
        for (int d : node.dirs)
            DrawNavTree(d);
        ImGui::TreePop();
    }
}

void Browser::DrawContent()
{
    if (m_fs && !m_fs->IsOpen())
        return DrawArchivesView();
    if (!Ready())
    {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        ImGui::SetCursorPos(ImVec2(avail.x * 0.5f - 120, avail.y * 0.5f - 10));
        MutedText(m_loading ? "Loading archives..." : "Select the game folder and press Load");
        return;
    }
    if (m_view == View::Archives)
        return DrawArchivesView();
    if (m_view == View::Sql)
        return DrawSqlView();

    float listH = 0;
    if (m_showPreview)
    {
        const float avail = ImGui::GetContentRegionAvail().y;
        m_previewHeight = std::clamp(m_previewHeight, 120.0f, std::max(120.0f, avail - 120.0f));
        listH = avail - m_previewHeight - 6.0f;
    }

    ImGui::BeginChild("list", ImVec2(0, listH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    if (m_view == View::Search)
        DrawSearchList();
    else
        DrawFileList();
    ImGui::EndChild();

    if (!m_showPreview)
        return;
    if (HSplitterDragEnded("previewsplit", m_previewHeight, 120.0f, 100000.0f))
        SaveSettings();
    ImGui::BeginChild("preview", ImVec2(0, 0), ImGuiChildFlags_None);
    DrawPreviewPane();
    ImGui::EndChild();
}

void Browser::DrawDirContextMenu(int nodeIndex, int& navigateTo)
{
    if (ImGui::MenuItem("Open"))
        navigateTo = nodeIndex;
    if (ImGui::MenuItem("Extract folder..."))
        ExtractFolder(nodeIndex);
    if (ImGui::MenuItem("Copy path"))
        CopyToClipboard(NodePath(nodeIndex));
}

void Browser::DrawFileContextMenu(int fileIndex)
{
    if (!ImGui::BeginPopupContextItem("filectx"))
        return;
    Select(fileIndex);
    const std::string& name = FileName(fileIndex);
    if (ImGui::MenuItem("Extract..."))
        ExtractSelected();
    if (ImGui::MenuItem("Copy path"))
        CopyToClipboard(name);
    if (ImGui::MenuItem("Copy name"))
        CopyToClipboard(Leaf(name));
    if (m_view == View::Search && ImGui::MenuItem("Open file location"))
        RevealFile(fileIndex);
    ImGui::EndPopup();
}

void Browser::DrawFileList()
{
    int navigateTo = -1;
    {
        FileTable table("files", 5, ImGuiTableFlags_Sortable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable);
        if (table.open)
        {
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_NoHide, 0, 0);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 90, 1);
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 110, 2);
            ImGui::TableSetupColumn("Source archive", ImGuiTableColumnFlags_WidthFixed, 220, 3);
            ImGui::TableSetupColumn("Versions", ImGuiTableColumnFlags_WidthFixed, 70, 4);
            MutedHeadersRow();

            if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsDirty && specs->SpecsCount > 0)
            {
                m_sortColumn = (int)specs->Specs[0].ColumnUserID;
                m_sortAscending = specs->Specs[0].SortDirection != ImGuiSortDirection_Descending;
                SortListing();
                specs->SpecsDirty = false;
            }

            const auto& files = m_fs->Files();
            ImGuiListClipper clipper;
            clipper.Begin((int)m_rows.size());
            if (m_scrollToSelected && m_selected >= 0)
            {
                auto it = std::find_if(m_rows.begin(), m_rows.end(), [&](const Row& r) { return !r.isDir && r.index == m_selected; });
                if (it != m_rows.end())
                    clipper.IncludeItemByIndex((int)(it - m_rows.begin()));
            }
            while (clipper.Step())
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                {
                    const Row& row = m_rows[i];
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::PushID(i);

                    const bool selected = !row.isDir && m_selected == row.index;
                    const ImVec2 pos = RowSelectable(selected);
                    if (row.isDir)
                    {
                        if (DoubleClicked())
                            navigateTo = row.index;
                        if (ImGui::BeginPopupContextItem("dirctx"))
                        {
                            DrawDirContextMenu(row.index, navigateTo);
                            ImGui::EndPopup();
                        }
                    }
                    else
                    {
                        if (ClickedAny())
                            Select(row.index);
                        if (selected && m_scrollToSelected)
                        {
                            ImGui::SetScrollHereY();
                            m_scrollToSelected = false;
                        }
                        DrawFileContextMenu(row.index);
                    }

                    ImGui::SetCursorScreenPos(pos);
                    if (row.isDir)
                    {
                        IconLabel(theme::FolderIcon, m_nodes[row.index].name.c_str());
                        ImGui::TableNextColumn();
                        ImGui::TableNextColumn();
                        MutedText("File folder");
                    }
                    else
                    {
                        const auto& f = files[row.index];
                        const std::string ext = Extension(f.name);
                        theme::FileIcon(kIcon, IconTint(ext));
                        ImGui::SameLine();
                        ImGui::TextUnformatted(Leaf(f.name));
                        ImGui::TableNextColumn();
                        RightAlignedMuted(HumanSize(f.size));
                        ImGui::TableNextColumn();
                        MutedText("%s", TypeName(ext).c_str());
                        ImGui::TableNextColumn();
                        MutedText("%s", ArchiveName(f.archive).c_str());
                        ImGui::TableNextColumn();
                        if (f.shadowed > 0)
                            ImGui::Text("%d", f.shadowed + 1);
                        else
                            MutedText("1");
                    }
                    ImGui::PopID();
                }
        }
    }
    if (navigateTo >= 0)
        NavigateTo(navigateTo);
    if (m_rows.empty())
        MutedText("This folder is empty");
}

void Browser::DrawSearchList()
{
    if (m_searchResults.empty())
    {
        ImGui::Spacing();
        ImGui::Indent();
        MutedText("No items match your search.");
        ImGui::Unindent();
        return;
    }

    int navigateTo = -1;
    {
        FileTable table("search", 4);
        if (table.open)
        {
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 260);
            ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 90);
            ImGui::TableSetupColumn("Source archive", ImGuiTableColumnFlags_WidthFixed, 220);
            MutedHeadersRow();

            const auto& files = m_fs->Files();
            Clipped(m_searchResults.size(), [&](int i) {
                const int fi = m_searchResults[i];
                const auto& f = files[fi];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(fi);
                const ImVec2 pos = RowSelectable(m_selected == fi);
                if (ClickedAny())
                    Select(fi);
                if (DoubleClicked())
                    navigateTo = fi;
                DrawFileContextMenu(fi);

                ImGui::SetCursorScreenPos(pos);
                theme::FileIcon(kIcon, IconTint(Extension(f.name)));
                ImGui::SameLine();
                ImGui::TextUnformatted(Leaf(f.name));
                ImGui::TableNextColumn();
                const size_t leafLen = mpq::Leaf(f.name).size();
                MutedText("%.*s", (int)(f.name.size() - leafLen - (leafLen < f.name.size() ? 1 : 0)), f.name.c_str());
                ImGui::TableNextColumn();
                MutedText("%s", HumanSize(f.size).c_str());
                ImGui::TableNextColumn();
                MutedText("%s", ArchiveName(f.archive).c_str());
                ImGui::PopID();
            });
        }
    }
    if (navigateTo >= 0)
        RevealFile(navigateTo);
}

void Browser::DrawArchivesView()
{
    ImGui::Spacing();
    ImGui::Indent(kPad);
    ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.25f);
    ImGui::TextUnformatted("Archive load order");
    ImGui::PopFont();
    ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x - kPad);
    MutedText(kLoadOrderNotes[(size_t)m_fs->Release()]);
    ImGui::PopTextWrapPos();
    ImGui::Unindent(kPad);
    ImGui::Spacing();

    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8, 4));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, theme::Col(theme::kPaneBgAlt));
    if (ImGui::BeginTable("archives", 5,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoBordersInBody |
                              ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Priority", ImGuiTableColumnFlags_WidthFixed, 70);
        ImGui::TableSetupColumn("Archive", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, 90);
        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 80);
        ImGui::TableSetupColumn("Files", ImGuiTableColumnFlags_WidthFixed, 80);
        MutedHeadersRow();

        for (const auto& a : m_fs->Archives())
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%d", a.entry.priority);
            ImGui::TableNextColumn();
            theme::ArchiveIcon(kIcon);
            ImGui::SameLine();
            if (a.entry.exists)
                ImGui::TextUnformatted(a.entry.relative.c_str());
            else
                MutedText("%s", a.entry.relative.c_str());
            if (!a.error.empty())
                Tooltip(a.error.c_str());
            ImGui::TableNextColumn();
            MutedText("%s", mpq::ToString(a.entry.kind));
            ImGui::TableNextColumn();
            if (!a.entry.exists)
                MutedText("Not present");
            else if (a.handle)
                ImGui::TextColored(theme::Col(theme::kSuccess), "Opened");
            else
                ImGui::TextColored(theme::Col(theme::kError), "Failed");
            ImGui::TableNextColumn();
            if (a.handle)
                MutedText("%s", WithThousands(a.fileCount).c_str());
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void Browser::DrawPreviewHeader()
{
    const std::string& name = FileName(m_selected);

    theme::FileIcon(18, IconTint(Extension(name)));
    ImGui::SameLine();
    ImGui::PushFont(nullptr, ImGui::GetFontSize() * 1.15f);
    ImGui::TextUnformatted(Leaf(name));
    ImGui::PopFont();
    ImGui::SameLine();
    MutedText("%s", name.c_str());

    ImGui::AlignTextToFramePadding();
    MutedText("Version");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(300.0f);
    if (ImGui::BeginCombo("##version", m_previewArchive >= 0 ? ArchiveName(m_previewArchive).c_str() : "?"))
    {
        for (size_t i = 0; i < m_selectedArchives.size(); ++i)
        {
            const int ai = m_selectedArchives[i];
            const std::string label = ArchiveName(ai) + "   (priority " + fmt::to_string(m_fs->Archives()[ai].entry.priority) + ")" +
                                      (i == 0 ? "  - used by the client" : "");
            if (ImGui::Selectable(label.c_str(), ai == m_previewArchive))
                LoadPreview(ai);
        }
        ImGui::EndCombo();
    }
    if (m_selectedArchives.size() > 1)
    {
        Tooltip("This path exists in several archives. The client reads the highest priority one; "
                "pick another to inspect an older version.");
        ImGui::SameLine();
        MutedText("%zu versions", m_selectedArchives.size());
    }
    ImGui::SameLine();
    MutedText("|");
    ImGui::SameLine();
    MutedText("%s", HumanSize(m_data.size()).c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_dataOk);
    if (ImGui::Button("Extract..."))
        ExtractSelected();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Copy path"))
        CopyToClipboard(name);

    if (!m_previewError.empty())
        ImGui::TextColored(theme::Col(theme::kWarning), "%s", m_previewError.c_str());
}

void Browser::DrawPreviewPane()
{
    ImGui::Spacing();
    ImGui::Indent(kPad);
    if (!m_fs || m_selected < 0)
    {
        MutedText("Select a file to preview it here");
        ImGui::Unindent(kPad);
        return;
    }
    DrawPreviewHeader();
    ImGui::Spacing();
    ImGui::Unindent(kPad);

    switch (m_previewKind)
    {
    case PreviewKind::Text:  DrawTextPreview(); break;
    case PreviewKind::Hex:   DrawHexPreview(); break;
    case PreviewKind::Dbc:   DrawDbcPreview(); break;
    case PreviewKind::Image: DrawImagePreview(); break;
    default: break;
    }
}

void Browser::ReleaseImageTexture()
{
    if (m_imageTex)
    {
        m_imageTex->Release();
        m_imageTex = nullptr;
    }
}

void Browser::UploadImageTexture()
{
    ReleaseImageTexture();
    if (!m_device || !m_image.Valid())
        return;
    if (FAILED(m_device->CreateTexture(m_image.width, m_image.height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_imageTex, nullptr)))
    {
        m_imageTex = nullptr;
        m_previewError = "Could not create a texture for the preview";
        return;
    }
    D3DLOCKED_RECT lr;
    if (FAILED(m_imageTex->LockRect(0, &lr, nullptr, 0)))
        return;
    const AlphaMode shownMode = ShownAlphaMode();
    for (uint32_t y = 0; y < m_image.height; ++y)
    {
        uint32_t* row = (uint32_t*)((uint8_t*)lr.pBits + y * lr.Pitch);
        const uint8_t* src = &m_image.rgba[(size_t)y * m_image.width * 4];
        for (uint32_t x = 0; x < m_image.width; ++x, src += 4)
        {
            uint32_t r = src[0], g = src[1], b = src[2], a = src[3];
            if (shownMode == AlphaMode::AlphaOnly)
                r = g = b = a;
            if (shownMode != AlphaMode::Blend)
                a = 255;
            row[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    m_imageTex->UnlockRect(0);
}

Browser::AlphaMode Browser::ShownAlphaMode() const
{
    return m_image.hasAlpha ? m_alphaMode : AlphaMode::Blend;
}

void Browser::DrawImagePreview()
{
    ImGui::Indent(kPad);
    ImGui::AlignTextToFramePadding();
    MutedText("%u x %u   %s   %u mip level%s", m_image.width, m_image.height, m_image.format.c_str(),
              m_image.mipLevels, m_image.mipLevels == 1 ? "" : "s");
    ImGui::SameLine();
    MutedText("|");
    ImGui::SameLine();

    const float current = m_zoom == 0.0f ? 1.0f : m_zoom;
    if (ImGui::Button("Fit"))
        m_zoom = 0.0f;
    ImGui::SameLine(0, 2);
    if (ImGui::Button("100%"))
        m_zoom = 1.0f;
    ImGui::SameLine(0, 2);
    if (ImGui::Button("-"))
        m_zoom = std::max(0.05f, current / 1.25f);
    ImGui::SameLine(0, 2);
    if (ImGui::Button("+"))
        m_zoom = std::min(32.0f, current * 1.25f);
    Tooltip("Ctrl + mouse wheel zooms too");

    ImGui::SameLine();
    ImGui::SetNextItemWidth(170.0f);
    const char* modes[] = { "RGB + alpha", "RGB only", "Alpha channel" };
    int mode = (int)ShownAlphaMode();
    ImGui::BeginDisabled(!m_image.hasAlpha);
    if (ImGui::Combo("##alphamode", &mode, modes, 3) && mode != (int)m_alphaMode)
    {
        m_alphaMode = (AlphaMode)mode;
        UploadImageTexture();
    }
    ImGui::EndDisabled();
    ImGui::Unindent(kPad);

    if (!m_imageTex)
        return;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Col(0xF7F7F7));
    ImGui::BeginChild("imgview", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    DrawImageCanvas();
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void Browser::DrawImageCanvas()
{
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    float zoom = m_zoom;
    if (zoom <= 0.0f)
    {
        const float fitW = (avail.x - 16) / (float)m_image.width;
        const float fitH = (avail.y - 16) / (float)m_image.height;
        zoom = std::clamp(std::min(fitW, fitH), 0.01f, 8.0f);
    }
    const ImVec2 size((float)m_image.width * zoom, (float)m_image.height * zoom);

    ImVec2 cursor = ImGui::GetCursorPos();
    cursor.x += std::max(0.0f, (avail.x - size.x) * 0.5f);
    cursor.y += std::max(0.0f, (avail.y - size.y) * 0.5f);
    ImGui::SetCursorPos(cursor);

    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, theme::Rgb(theme::kPaneBg));
    if (ShownAlphaMode() == AlphaMode::Blend)
    {
        // The DX9 backend clamps texture addressing.
        const float cell = 12.0f;
        const ImVec2 clipMin = ImGui::GetWindowPos();
        const ImVec2 clipMax(clipMin.x + ImGui::GetWindowSize().x, clipMin.y + ImGui::GetWindowSize().y);
        const float y0 = std::max(p0.y, clipMin.y), y1 = std::min(p1.y, clipMax.y);
        const float x0 = std::max(p0.x, clipMin.x), x1 = std::min(p1.x, clipMax.x);
        const int startRow = (int)((y0 - p0.y) / cell), startCol = (int)((x0 - p0.x) / cell);
        for (int r = startRow; p0.y + r * cell < y1; ++r)
            for (int c = startCol; p0.x + c * cell < x1; ++c)
            {
                if ((r + c) & 1)
                    continue;
                const ImVec2 a(std::max(p0.x + c * cell, p0.x), std::max(p0.y + r * cell, p0.y));
                const ImVec2 b(std::min(a.x + cell, p1.x), std::min(a.y + cell, p1.y));
                dl->AddRectFilled(a, b, theme::Rgb(0xE0E0E0));
            }
    }
    ImGui::Image((ImTextureID)(intptr_t)m_imageTex, size);
    dl->AddRect(p0, p1, theme::Rgb(theme::kBorder));

    const ImGuiIO& io = ImGui::GetIO();
    if (!ImGui::IsWindowHovered())
        return;
    if (io.KeyCtrl && io.MouseWheel != 0.0f)
        m_zoom = std::clamp(zoom * (io.MouseWheel > 0 ? 1.25f : 1.0f / 1.25f), 0.05f, 32.0f);
    if (ImGui::IsItemHovered())
    {
        const int px = (int)((io.MousePos.x - p0.x) / zoom);
        const int py = (int)((io.MousePos.y - p0.y) / zoom);
        if (px >= 0 && py >= 0 && px < (int)m_image.width && py < (int)m_image.height)
        {
            const uint8_t* c = &m_image.rgba[((size_t)py * m_image.width + px) * 4];
            ImGui::SetTooltip("(%d, %d)  R %u  G %u  B %u  A %u", px, py, c[0], c[1], c[2], c[3]);
        }
    }
}

void Browser::DrawTextPreview()
{
    if (m_text.size() < m_data.size())
    {
        ImGui::Indent(kPad);
        MutedText("Showing the first %s of %s", HumanSize(m_text.size()).c_str(), HumanSize(m_data.size()).c_str());
        ImGui::Unindent(kPad);
    }
    ImGui::PushStyleColor(ImGuiCol_FrameBg, theme::Col(theme::kPaneBgAlt));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushFont(theme::g_monoFont, 0.0f);
    ImGui::InputTextMultiline("##text", m_text.data(), m_text.size() + 1, ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void Browser::DrawHexPreview()
{
    const size_t shown = std::min(m_data.size(), kMaxHexPreview);
    ImGui::Indent(kPad);
    if (shown < m_data.size())
        MutedText("Showing the first %s of %s", HumanSize(shown).c_str(), HumanSize(m_data.size()).c_str());
    else
        MutedText("Binary file");
    ImGui::Unindent(kPad);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Col(theme::kPaneBgAlt));
    ImGui::BeginChild("hex", ImVec2(0, 0), ImGuiChildFlags_None);
    ImGui::Indent(kPad);
    ImGui::PushFont(theme::g_monoFont, 0.0f);
    Clipped((shown + 15) / 16, [&](int r) {
        const size_t off = (size_t)r * 16;
        char line[128];
        int n = (int)(fmt::format_to(line, "{:08X}   ", off) - line);
        for (int c = 0; c < 16; ++c)
        {
            if (off + c < shown)
                n = (int)(fmt::format_to(line + n, "{:02X} ", m_data[off + c]) - line);
            else
                n = (int)(fmt::format_to(line + n, "   ") - line);
            if (c == 7)
                line[n++] = ' ';
        }
        line[n++] = ' ';
        line[n++] = ' ';
        for (int c = 0; c < 16 && off + c < shown; ++c)
        {
            const uint8_t b = m_data[off + c];
            line[n++] = (b >= 0x20 && b < 0x7F) ? (char)b : '.';
        }
        line[n] = 0;
        ImGui::TextUnformatted(line);
    });
    ImGui::PopFont();
    ImGui::Unindent(kPad);
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void Browser::FilterDbcRows(bool structView)
{
    using mpq::ColType;
    m_lastDbcFilter = m_dbcFilter;
    if (m_lastDbcFilter.empty())
        return ResetDbcRows();

    m_dbcRows.clear();
    char* end = nullptr;
    const long long asInt = std::strtoll(m_lastDbcFilter.c_str(), &end, 10);
    const bool isInt = *end == 0;
    const size_t colCount = structView ? m_dbcLayout.columns.size() : m_dbc.FieldCount();

    for (uint32_t r = 0; r < m_dbc.RecordCount(); ++r)
    {
        bool hit = false;
        for (size_t c = 0; c < colCount && !hit; ++c)
        {
            if (structView)
            {
                const auto& lc = m_dbcLayout.columns[c];
                const ColType t = lc.type;
                if (t == ColType::String || t == ColType::LocString)
                    hit = ContainsI(mpq::FormatLayoutCell(m_dbc, m_dbcLayout, r, c), m_lastDbcFilter);
                else if (isInt && t == ColType::Int)
                    hit = m_dbc.GetInt(r, lc.fileColumn) == asInt;
                else if (isInt && (t == ColType::UInt || t == ColType::Byte))
                    hit = m_dbc.GetUInt(r, lc.fileColumn, mpq::ColumnWidth(t)) == asInt;
            }
            else
            {
                const auto t = m_dbc.ColumnTypes()[c];
                if (t == mpq::DbcColumnType::String)
                    hit = ContainsI(m_dbc.GetString(r, (uint32_t)c), m_lastDbcFilter);
                else if (isInt && t == mpq::DbcColumnType::Int)
                    hit = m_dbc.GetInt(r, (uint32_t)c) == asInt || m_dbc.GetUInt(r, (uint32_t)c) == asInt;
            }
        }
        if (hit)
            m_dbcRows.push_back(r);
    }
}

void Browser::DrawDbcPreview()
{
    const bool haveSchema = m_dbcLayout.schema != nullptr;

    ImGui::Indent(kPad);
    ImGui::AlignTextToFramePadding();
    MutedText("%s records, %u fields, %u bytes per record, %s string block",
              WithThousands(m_dbc.RecordCount()).c_str(), m_dbc.FieldCount(), m_dbc.RecordSize(),
              HumanSize(m_dbc.StringBlockSize()).c_str());
    ImGui::SameLine();
    MutedText("|");
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (!haveSchema)
        MutedText(kNoFieldNames);
    else
    {
        const char* structName = m_dbcLayout.schema->structName.c_str();
        if (m_dbcLayout.matched)
            ImGui::TextColored(theme::Col(theme::kSuccess), "%s", structName);
        else
            ImGui::TextColored(theme::Col(theme::kWarning), "%s (partial)", structName);
        std::string tip = std::string("Field names from struct ") + structName;
        if (!m_dbcLayout.note.empty())
            tip += "\n" + m_dbcLayout.note;
        Tooltip(tip.c_str());
        ImGui::SameLine();
        if (ImGui::Checkbox("Field names", &m_dbcStructView))
            m_lastDbcFilter.clear();
    }
    const bool structView = haveSchema && m_dbcStructView;

    ImGui::SameLine();
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputTextWithHint("##dbcfilter", "Filter rows", &m_dbcFilter);
    Tooltip("Matches string cells containing the text, or int cells equal to the number.\n"
            "Green = string, blue = float, purple = packed bytes, plain = int.");
    if (m_lastDbcFilter != m_dbcFilter)
        FilterDbcRows(structView);

    ImGui::SameLine();
    MutedText("%s rows", WithThousands(m_dbcRows.size()).c_str());
    ImGui::SameLine();
    const bool copyCsv = ImGui::Button("Copy as CSV");
    if (structView)
        Tooltip("Column names as in SQL (effectMiscValueB_1), packed bytes split into columns");
    if (copyCsv)
        CopyToClipboard(structView ? mpq::FlatTableCsv(m_dbc, m_dbcLayout) : m_dbc.ToCsv());
    ImGui::SameLine();
    if (ImGui::Button("Query in SQL"))
        OpenSqlFor(std::string(mpq::StripExtension(mpq::Leaf(FileName(m_selected)))));
    ImGui::Unindent(kPad);

    DrawDbcTable(structView);
}

void Browser::DrawDbcTable(bool structView)
{
    using mpq::ColType;
    const size_t colCount = structView ? m_dbcLayout.columns.size() : m_dbc.FieldCount();
    auto cellType = [&](int c) -> ColType {
        if (structView)
            return m_dbcLayout.columns[c].type;
        switch (m_dbc.ColumnTypes()[c])
        {
        case mpq::DbcColumnType::String: return ColType::String;
        case mpq::DbcColumnType::Float:  return ColType::Float;
        default:                         return ColType::Int;
        }
    };
    auto cellColor = [](ColType t) -> std::optional<uint32_t> {
        switch (t)
        {
        case ColType::String:
        case ColType::LocString: return theme::kSuccess;
        case ColType::Float:     return theme::kAccent;
        case ColType::Packed:    return theme::kPacked;
        default:                 return std::nullopt;
        }
    };

    GridTable table("dbc", colCount);
    if (!table.open)
        return;
    for (int c = 0; c < table.columns; ++c)
    {
        if (structView)
            table.NamedColumn(m_dbcLayout.columns[c].name.c_str());
        else
            ImGui::TableSetupColumn(fmt::to_string(c).c_str(), ImGuiTableColumnFlags_WidthFixed);
    }

    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    ImGui::PushStyleColor(ImGuiCol_Text, theme::Col(theme::kTextMuted));
    for (int c = 0; c <= table.columns; ++c)
    {
        if (!ImGui::TableSetColumnIndex(c))
            continue;
        ImGui::PushID(c);
        ImGui::TableHeader(ImGui::TableGetColumnName(c));
        if (c > 0 && ImGui::IsItemHovered())
        {
            const char* typeName = kColTypeNames[(int)cellType(c - 1)];
            if (!structView)
                ImGui::SetTooltip("file column %d\n%s (guessed)", c - 1, typeName);
            else if (const auto& lc = m_dbcLayout.columns[c - 1]; lc.span > 1)
                ImGui::SetTooltip("%s\n%s\nfile columns %u..%u", lc.name.c_str(), typeName, lc.fileColumn, lc.fileColumn + lc.span - 1);
            else
                ImGui::SetTooltip("%s\n%s\nfile column %u", lc.name.c_str(), typeName, lc.fileColumn);
        }
        ImGui::PopID();
    }
    ImGui::PopStyleColor();

    std::vector<std::optional<uint32_t>> colors(table.columns);
    for (int c = 0; c < table.columns; ++c)
        colors[c] = cellColor(cellType(c));

    Clipped(m_dbcRows.size(), [&](int i) {
        const uint32_t r = m_dbcRows[i];
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        MutedText("%u", r);
        for (int c = 0; c < table.columns; ++c)
        {
            if (!ImGui::TableNextColumn())
                continue;
            const std::string cell = structView ? mpq::FormatLayoutCell(m_dbc, m_dbcLayout, r, c) : m_dbc.FormatCell(r, c);
            if (colors[c])
                ImGui::TextColored(theme::Col(*colors[c]), "%s", cell.c_str());
            else
                ImGui::TextUnformatted(cell.c_str());
            if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                CopyToClipboard(cell);
        }
    });
}

void Browser::OpenSqlFor(const std::string& table)
{
    m_sqlText = "SELECT * FROM " + table + " LIMIT 200";
    m_view = View::Sql;
    RunSql();
}

void Browser::RunSql()
{
    if (!m_db)
        return;
    m_sqlError.clear();
    m_sqlRan = true;
    if (!m_db->Query(m_sqlText, m_sqlResult, m_sqlError))
    {
        m_sqlResult = mpq::SqlResult();
        return;
    }
    if (m_sqlHistory.empty() || m_sqlHistory.back() != m_sqlText)
    {
        m_sqlHistory.push_back(m_sqlText);
        if (m_sqlHistory.size() > kMaxSqlHistory)
            m_sqlHistory.pop_front();
    }
    m_status = fmt::format("{} rows in {:.3f} s", WithThousands(m_sqlResult.rows.size()), m_sqlResult.seconds);
}

void Browser::DrawSqlView()
{
    ImGui::BeginChild("sqltables", ImVec2(230.0f, 0), ImGuiChildFlags_None);
    DrawSqlTables();
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("sqlmain", ImVec2(0, 0), ImGuiChildFlags_None);
    ImGui::Spacing();
    ImGui::PushFont(theme::g_monoFont, 0.0f);
    ImGui::InputTextMultiline("##sql", &m_sqlText, ImVec2(-1, m_sqlEditorHeight), ImGuiInputTextFlags_AllowTabInput);
    const bool editorActive = ImGui::IsItemActive();
    ImGui::PopFont();
    if (editorActive && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter))
        RunSql();

    if (theme::AccentButton("Run  (Ctrl+Enter)", ImVec2(150, 0)))
        RunSql();
    ImGui::SameLine();
    if (!m_sqlHistory.empty())
    {
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::BeginCombo("##history", "History", ImGuiComboFlags_NoArrowButton))
        {
            for (auto it = m_sqlHistory.rbegin(); it != m_sqlHistory.rend(); ++it)
            {
                std::string label = it->substr(0, 80);
                std::replace(label.begin(), label.end(), '\n', ' ');
                if (ImGui::Selectable(label.c_str()))
                    m_sqlText = *it;
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
    }
    const bool haveResult = m_sqlRan && !m_sqlResult.columns.empty();
    if (haveResult && ImGui::Button("Copy as CSV"))
        CopyToClipboard(mpq::ToCsv(m_sqlResult));
    ImGui::SameLine();
    MutedText("Tables = DBC names, columns = client field names (reagent[0] -> reagent_0). Standard SQLite.");

    if (!m_sqlError.empty())
        ImGui::TextColored(theme::Col(theme::kError), "%s", m_sqlError.c_str());
    else if (m_sqlRan)
    {
        std::string info = fmt::format("{}{} in {:.3f} s", WithThousands(m_sqlResult.rows.size()), m_sqlResult.truncated ? "+ rows (truncated)" : " rows", m_sqlResult.seconds);
        if (!m_sqlResult.loadedTables.empty())
            info += "  |  imported: " + boost::algorithm::join(m_sqlResult.loadedTables, ", ");
        MutedText("%s", info.c_str());
    }
    if (haveResult)
        DrawSqlResults();
    ImGui::EndChild();
}

void Browser::DrawSqlTables()
{
    ImGui::Spacing();
    ImGui::Indent(kPad);
    MutedText("Tables");
    ImGui::SetNextItemWidth(230.0f - 2 * kPad);
    ImGui::InputTextWithHint("##tblfilter", "Filter", &m_sqlTableFilter);
    ImGui::Unindent(kPad);

    const float listH = m_sqlDescribed.empty() ? 0.0f : ImGui::GetContentRegionAvail().y * 0.55f;
    ImGui::BeginChild("tbllist", ImVec2(0, listH), ImGuiChildFlags_None);
    ImGui::Indent(kPad);
    for (const auto& t : m_sqlTables)
    {
        if (!ContainsI(t, m_sqlTableFilter))
            continue;
        ImGui::PushID(t.c_str());
        if (ImGui::Selectable("##t", m_sqlDescribed == t, ImGuiSelectableFlags_AllowDoubleClick))
        {
            std::string err;
            if (m_db->Describe(t, m_sqlDescribedInfo, err))
                m_sqlDescribed = t;
            else
                m_sqlError = err;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                OpenSqlFor(t);
        }
        ImGui::SameLine(kPad);
        if (m_db->IsLoaded(t))
            ImGui::TextUnformatted(t.c_str());
        else
            MutedText("%s", t.c_str());
        ImGui::PopID();
    }
    ImGui::Unindent(kPad);
    ImGui::EndChild();

    if (m_sqlDescribed.empty())
        return;
    ImGui::Separator();
    ImGui::Indent(kPad);
    ImGui::TextUnformatted(m_sqlDescribed.c_str());
    ImGui::SameLine();
    MutedText("%s rows", WithThousands(m_sqlDescribedInfo.rows).c_str());
    if (!m_sqlDescribedInfo.structName.empty())
        MutedText("%s", m_sqlDescribedInfo.structName.c_str());
    ImGui::Unindent(kPad);
    ImGui::BeginChild("tblcols", ImVec2(0, 0), ImGuiChildFlags_None);
    ImGui::Indent(kPad);
    for (const auto& c : m_sqlDescribedInfo.columns)
    {
        if (ImGui::Selectable(c.c_str()))
        {
            if (!m_sqlText.empty() && m_sqlText.back() != ' ' && m_sqlText.back() != '\n')
                m_sqlText += ' ';
            m_sqlText += c;
        }
        Tooltip("Click to append to the query");
    }
    ImGui::Unindent(kPad);
    ImGui::EndChild();
}

void Browser::DrawSqlResults()
{
    GridTable table("sqlres", m_sqlResult.columns.size());
    if (!table.open)
        return;
    for (int c = 0; c < table.columns; ++c)
        table.NamedColumn(m_sqlResult.columns[c].c_str());
    MutedHeadersRow();

    Clipped(m_sqlResult.rows.size(), [&](int i) {
        const auto& row = m_sqlResult.rows[i];
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        MutedText("%d", i);
        for (int c = 0; c < table.columns; ++c)
        {
            if (!ImGui::TableNextColumn())
                continue;
            ImGui::TextUnformatted(row[c].c_str());
            if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                CopyToClipboard(row[c]);
        }
    });
}

void Browser::DrawStatusBar()
{
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();

    if (m_loading)
    {
        const int cur = m_progress.current, tot = m_progress.total;
        MutedText("%s", m_progress.stage.load());
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, theme::Col(theme::kAccent));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, theme::Col(0xE0E0E0));
        ImGui::ProgressBar(tot > 0 ? (float)cur / (float)tot : 0.0f, ImVec2(220, ImGui::GetFrameHeight() * 0.5f), "");
        ImGui::PopStyleColor(2);
        ImGui::SameLine();
        MutedText("%d / %d", cur, tot);
        return;
    }
    if (!m_error.empty())
    {
        ImGui::TextColored(theme::Col(theme::kError), "%s", m_error.c_str());
        return;
    }
    if (!Ready())
    {
        MutedText("Ready");
        return;
    }

    std::string left;
    switch (m_view)
    {
    case View::Search:   left = WithThousands(m_searchResults.size()) + (m_searchTruncated ? "+ items" : " items"); break;
    case View::Archives: left = WithThousands(m_fs->Archives().size()) + " archives"; break;
    case View::Sql:
        left = m_sqlRan ? WithThousands(m_sqlResult.rows.size()) + (m_sqlResult.truncated ? "+ rows" : " rows")
                        : fmt::to_string(m_db ? m_db->LoadedTables().size() : 0) + " tables loaded";
        break;
    default:             left = WithThousands(m_rows.size()) + " items"; break;
    }
    MutedText("%s", left.c_str());

    if (m_selected >= 0 && (m_view == View::Files || m_view == View::Search))
    {
        ImGui::SameLine();
        MutedText("|");
        ImGui::SameLine();
        MutedText("1 item selected  %s", HumanSize(m_fs->Files()[m_selected].size).c_str());
    }

    RightAlignedStatus(m_status.empty() ? WithThousands(m_fs->Files().size()) + " files  |  " + m_fs->Locale() : m_status);
}
