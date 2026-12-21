#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lerpos::editor {

  enum class TokenKind : unsigned char {
    Plain,
    Keyword,
    Type,
    String,
    Comment,
    Number,
    Preprocessor,
    Function,
  };

  struct SyntaxSpan {
    std::size_t start = 0; // UTF-8 byte offset within line
    std::size_t length = 0;
    TokenKind kind = TokenKind::Plain;
  };

  struct FindMatch {
    std::size_t line = 0;
    std::size_t col = 0;
    std::size_t length = 0;
  };

  struct DocumentStats {
    std::size_t lines = 1;
    std::size_t words = 0;
    std::size_t chars = 0;
    std::size_t bytes = 0;
  };

  class Document {
  public:
    Document();
    ~Document();
    Document(Document&& other) noexcept;
    Document& operator=(Document&& other) noexcept;
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    std::expected<void, std::string> loadFromFile(const std::filesystem::path& path);
    std::expected<void, std::string> saveToFile(const std::filesystem::path& path);
    std::expected<void, std::string> save();

    void setText(std::string_view text);
    std::string text() const;

    const std::filesystem::path& filePath() const noexcept { return m_path; }
    const void* id() const noexcept { return m_impl.get(); }
    std::string title() const;
    const std::string& language() const noexcept;
    void setLanguage(std::string lang);
    bool dirty() const noexcept;

    std::size_t lineCount() const noexcept;
    std::string line(std::size_t index) const;

    std::size_t cursorLine() const noexcept;
    std::size_t cursorCol() const noexcept;
    void setCursor(std::size_t line, std::size_t col);

    // Editing operations (backed by C++23 PieceTable + transactional undo/redo history)
    void insertText(std::string_view text);
    void insertNewline();
    void backspace();
    void deleteForward();
    void deleteRange(std::size_t startLine, std::size_t startCol,
                     std::size_t endLine, std::size_t endCol);
    void replaceRange(std::size_t startLine, std::size_t startCol,
                      std::size_t endLine, std::size_t endCol,
                      std::string_view replacement);
    void moveLeft();
    void moveRight();
    void moveUp();
    void moveDown();
    void moveHome();
    void moveEnd();

    bool canUndo() const noexcept;
    bool canRedo() const noexcept;
    bool undo();
    bool redo();

    // Find & Replace (with single-undo atomic Replace All)
    std::vector<FindMatch> findAll(std::string_view query, bool caseSensitive = false) const;
    int replaceAll(std::string_view query, std::string_view replacement, bool caseSensitive = false);

    DocumentStats stats() const;

    // Incremental multi-line syntax highlighting via KF6::SyntaxHighlighting (468 languages)
    std::vector<SyntaxSpan> highlightLine(std::size_t lineIndex) const;

    static std::string detectLanguage(const std::filesystem::path& path);
    static std::vector<std::string> availableLanguages();
    static std::vector<SyntaxSpan> tokenizeLine(std::string_view line, std::string_view language);

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::filesystem::path m_path;
  };

  class EditorSession {
  public:
    EditorSession();

    std::size_t newTab();
    std::expected<std::size_t, std::string> openFile(const std::filesystem::path& path);
    void closeTab(std::size_t index);
    void selectTab(std::size_t index);

    std::size_t tabCount() const noexcept { return m_docs.size(); }
    std::size_t activeIndex() const noexcept { return m_active; }
    Document& activeDoc() { return m_docs.at(m_active); }
    const Document& activeDoc() const { return m_docs.at(m_active); }
    Document& docAt(std::size_t index) { return m_docs.at(index); }
    const Document& docAt(std::size_t index) const { return m_docs.at(index); }

  private:
    std::vector<Document> m_docs;
    std::size_t m_active = 0;
  };

} // namespace lerpos::editor
