#pragma once

#include <MpqCore/Dbc.h>
#include <MpqCore/DbcDatabase.h>
#include <MpqCore/DbcSchema.h>
#include <MpqCore/GameFileSystem.h>
#include <MpqCore/Image.h>

class Browser
{
public:
    explicit Browser(IDirect3DDevice9* device);
    ~Browser();

    void Draw();

private:
    enum class View { Files, Search, Archives, Sql };
    enum class PreviewKind { None, Text, Hex, Dbc, Image };
    enum class AlphaMode { Blend, Opaque, AlphaOnly };

    struct Node
    {
        std::string name;
        int parent = -1;
        std::vector<int> dirs;
        std::vector<int> files;
        uint32_t fileCountRec = 0;
    };

    struct Row
    {
        bool isDir;
        int index;
    };

    void StartLoad();
    void FinishLoad();
    void BuildTree();
    void LoadSettings();
    void SaveSettings();

    void ShowNode(int nodeIndex);
    void NavigateTo(int nodeIndex);
    void NavigateBack();
    void NavigateForward();
    void NavigateUp();
    void RevealFile(int fileIndex);
    int  NodeForFile(int fileIndex) const;
    std::string NodePath(int nodeIndex) const;
    void RebuildListing();
    void SortListing();
    void RunSearch();

    void Select(int fileIndex);
    void LoadPreview(int archiveIndex);
    void ResetDbcRows();
    void ExtractSelected();
    bool ExtractToFolder(const std::filesystem::path& outDir, const std::string& name);
    void ExtractFolder(int nodeIndex);
    void CopyToClipboard(const std::string& text);

    void DrawCommandBar();
    void DrawAddressBar();
    void DrawBreadcrumbs();
    void DrawNavPane();
    void DrawNavTree(int nodeIndex);
    void DrawContent();
    void DrawFileList();
    void DrawSearchList();
    void DrawArchivesView();
    void DrawSqlView();
    void DrawSqlTables();
    void DrawSqlResults();
    void RunSql();
    void OpenSqlFor(const std::string& table);
    void DrawPreviewPane();
    void DrawPreviewHeader();
    void DrawTextPreview();
    void DrawHexPreview();
    void DrawDbcPreview();
    void DrawDbcTable(bool structView);
    void FilterDbcRows(bool structView);
    void DrawImagePreview();
    void DrawImageCanvas();
    AlphaMode ShownAlphaMode() const;
    void UploadImageTexture();
    void ReleaseImageTexture();
    void DrawStatusBar();
    void DrawFileContextMenu(int fileIndex);
    void DrawDirContextMenu(int nodeIndex, int& navigateTo);

    const std::string& FileName(int fileIndex) const { return m_fs->Files()[fileIndex].name; }
    const std::string& ArchiveName(int archiveIndex) const { return m_fs->Archives()[archiveIndex].entry.relative; }
    bool Ready() const { return m_fs && m_fs->IsOpen(); }

    std::unique_ptr<mpq::GameFileSystem> m_fs;
    std::vector<Node> m_nodes;

    std::string m_root;
    std::string m_locale;
    std::string m_status;
    std::string m_error;

    std::thread m_loadThread;
    std::atomic<bool> m_loading{ false };
    std::atomic<bool> m_loadDone{ false };
    bool m_loadOk = false;
    std::string m_loadError;
    std::unique_ptr<mpq::GameFileSystem> m_loadedFs;
    mpq::ProgressInfo m_progress;

    View m_view = View::Files;
    int m_currentNode = 0;
    std::vector<int> m_history;
    int m_historyPos = -1;
    int m_revealNode = -1;

    std::vector<Row> m_rows;
    int m_sortColumn = 0;
    bool m_sortAscending = true;

    std::string m_search;
    std::string m_lastSearch;
    std::vector<int> m_searchResults;
    bool m_searchTruncated = false;

    int m_selected = -1;
    mpq::ArchiveIndices m_selectedArchives;
    int m_previewArchive = -1;
    std::vector<uint8_t> m_data;
    bool m_dataOk = false;
    std::string m_previewError;
    PreviewKind m_previewKind = PreviewKind::None;
    std::string m_text;

    IDirect3DDevice9* m_device = nullptr;
    mpq::Image m_image;
    IDirect3DTexture9* m_imageTex = nullptr;
    float m_zoom = 0.0f;
    AlphaMode m_alphaMode = AlphaMode::Blend;

    mpq::DbcFile m_dbc;
    mpq::DbcLayout m_dbcLayout;
    bool m_dbcStructView = true;
    std::string m_dbcFilter;
    std::string m_lastDbcFilter;
    std::vector<uint32_t> m_dbcRows;

    std::unique_ptr<mpq::DbcDatabase> m_db;
    std::string m_sqlText = "SELECT id, name, nameSubtext FROM Spell WHERE name LIKE 'Fire%' LIMIT 100";
    mpq::SqlResult m_sqlResult;
    std::string m_sqlError;
    bool m_sqlRan = false;
    std::deque<std::string> m_sqlHistory;
    std::vector<std::string> m_sqlTables;
    std::string m_sqlTableFilter;
    std::string m_sqlDescribed;
    mpq::DbTableInfo m_sqlDescribedInfo;
    float m_sqlEditorHeight = 110.0f;

    bool m_showPreview = true;
    float m_navWidth = 260.0f;
    float m_previewHeight = 320.0f;
    bool m_scrollToSelected = false;
};
