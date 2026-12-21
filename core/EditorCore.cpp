#include "EditorCore.h"
#include "PieceTable.hpp"
#include "SyntaxEngine.hpp"

#include <QFile>
#include <QSaveFile>
#include <QString>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lerpos::editor {

  namespace {

    std::filesystem::path normalizedPath(const std::filesystem::path& p) {
      std::error_code ec;
      auto canon = std::filesystem::weakly_canonical(p, ec);
      return ec ? p : canon;
    }

    std::string asciiLower(std::string_view s) {
      std::string out(s);
      for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
      return out;
    }

    bool isUtf8Continuation(unsigned char b) noexcept {
      return (b & 0xC0u) == 0x80u;
    }

    bool isAsciiSpace(unsigned char c) noexcept {
      return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
    }

  } // namespace

  struct Document::Impl {
    PieceTable buffer;
    SyntaxEngine syntax;
  };

  Document::Document() : m_impl(std::make_unique<Impl>()) {}
  Document::~Document() = default;
  Document::Document(Document&& other) noexcept = default;
  Document& Document::operator=(Document&& other) noexcept = default;

  std::expected<void, std::string> Document::loadFromFile(const std::filesystem::path& path) {
    QFile f(QString::fromStdString(path.string()));
    if (!f.open(QIODevice::ReadOnly)) {
      return std::unexpected("Could not open " + path.string() + ": " +
                             f.errorString().toStdString());
    }
    const QByteArray raw = f.readAll();
    const std::string normalized = PieceTable::decodeAndNormalizeToUtf8Lf(
        std::string_view(raw.constData(), static_cast<std::size_t>(raw.size())));
    m_impl->buffer.reset(normalized);
    m_path = path;
    m_impl->syntax.setLanguage(detectLanguage(path));
    return {};
  }

  std::expected<void, std::string> Document::saveToFile(const std::filesystem::path& path) {
    const std::string data = m_impl->buffer.text();
    QSaveFile sf(QString::fromStdString(path.string()));
    if (!sf.open(QIODevice::WriteOnly)) {
      return std::unexpected("Could not write " + path.string() + ": " +
                             sf.errorString().toStdString());
    }
    if (!data.empty()) {
      const qint64 written = sf.write(data.data(), static_cast<qint64>(data.size()));
      if (written != static_cast<qint64>(data.size())) {
        sf.cancelWriting();
        return std::unexpected("Write error for " + path.string() + ": " +
                               sf.errorString().toStdString());
      }
    }
    if (!sf.commit()) {
      return std::unexpected("Atomic save commit failed for " + path.string() + ": " +
                             sf.errorString().toStdString());
    }
    m_impl->buffer.markSaved();
    m_path = path;
    setLanguage(detectLanguage(path));
    return {};
  }

  std::expected<void, std::string> Document::save() {
    if (m_path.empty()) {
      return std::unexpected("Document has no file path");
    }
    return saveToFile(m_path);
  }

  void Document::setText(std::string_view text) {
    m_impl->buffer.setTextDirty(PieceTable::normalizeLf(text));
    m_impl->syntax.invalidateAll();
  }

  std::string Document::text() const {
    return m_impl->buffer.text();
  }

  std::string Document::title() const {
    if (m_path.empty()) {
      return "Untitled";
    }
    return m_path.filename().string();
  }

  const std::string& Document::language() const noexcept {
    return m_impl->syntax.language();
  }

  void Document::setLanguage(std::string lang) {
    m_impl->syntax.setLanguage(lang.empty() ? "Plain Text" : lang);
  }

  bool Document::dirty() const noexcept {
    return m_impl->buffer.dirty();
  }

  std::size_t Document::lineCount() const noexcept {
    return m_impl->buffer.lineCount();
  }

  std::string Document::line(std::size_t index) const {
    if (index >= m_impl->buffer.lineCount()) {
      throw std::out_of_range("Document::line index out of range");
    }
    return m_impl->buffer.line(index);
  }

  std::size_t Document::cursorLine() const noexcept {
    return m_impl->buffer.offsetToLineCol(m_impl->buffer.cursorOffset()).first;
  }

  std::size_t Document::cursorCol() const noexcept {
    return m_impl->buffer.offsetToLineCol(m_impl->buffer.cursorOffset()).second;
  }

  void Document::setCursor(std::size_t line, std::size_t col) {
    const std::size_t off = m_impl->buffer.lineColToOffset(line, col);
    m_impl->buffer.setCursorOffset(off);
  }

  void Document::insertText(std::string_view text) {
    if (text.empty()) return;
    const std::string norm = PieceTable::normalizeLf(text);
    const std::size_t cur = m_impl->buffer.cursorOffset();
    const bool singleLineShort = (norm.find('\n') == std::string::npos && norm.size() <= 4);
    const EditKind kind = singleLineShort ? EditKind::Typing : EditKind::Other;
    const std::size_t affectedLine =
        m_impl->buffer.applyEdit(cur, 0, norm, kind, cur + norm.size());
    m_impl->syntax.invalidateFrom(affectedLine);
  }

  void Document::insertNewline() {
    const std::size_t cur = m_impl->buffer.cursorOffset();
    const auto [ln, col] = m_impl->buffer.offsetToLineCol(cur);
    const std::string lineStr = m_impl->buffer.line(ln);
    std::string inserted;
    inserted.push_back('\n');
    const std::size_t limit = std::min(col, lineStr.size());
    for (std::size_t i = 0; i < limit; ++i) {
      if (lineStr[i] == ' ' || lineStr[i] == '\t') inserted.push_back(lineStr[i]);
      else break;
    }
    const std::size_t affectedLine =
        m_impl->buffer.applyEdit(cur, 0, inserted, EditKind::Other, cur + inserted.size());
    m_impl->syntax.invalidateFrom(affectedLine);
  }

  void Document::backspace() {
    const std::size_t cur = m_impl->buffer.cursorOffset();
    if (cur == 0) return;
    const std::size_t prev = m_impl->buffer.prevGrapheme(cur);
    if (prev >= cur) return;
    const std::size_t affectedLine =
        m_impl->buffer.applyEdit(prev, cur - prev, {}, EditKind::Deleting, prev);
    m_impl->syntax.invalidateFrom(affectedLine);
  }

  void Document::deleteForward() {
    const std::size_t cur = m_impl->buffer.cursorOffset();
    if (cur >= m_impl->buffer.byteLength()) return;
    const std::size_t next = m_impl->buffer.nextGrapheme(cur);
    if (next <= cur) return;
    const std::size_t affectedLine =
        m_impl->buffer.applyEdit(cur, next - cur, {}, EditKind::Deleting, cur);
    m_impl->syntax.invalidateFrom(affectedLine);
  }

  void Document::deleteRange(std::size_t startLine, std::size_t startCol,
                             std::size_t endLine, std::size_t endCol) {
    std::size_t from = m_impl->buffer.lineColToOffset(startLine, startCol);
    std::size_t to = m_impl->buffer.lineColToOffset(endLine, endCol);
    if (to < from) std::swap(from, to);
    if (from == to) return;
    const std::size_t affectedLine =
        m_impl->buffer.applyEdit(from, to - from, {}, EditKind::Other, from);
    m_impl->syntax.invalidateFrom(affectedLine);
  }

  void Document::replaceRange(std::size_t startLine, std::size_t startCol,
                              std::size_t endLine, std::size_t endCol,
                              std::string_view replacement) {
    std::size_t from = m_impl->buffer.lineColToOffset(startLine, startCol);
    std::size_t to = m_impl->buffer.lineColToOffset(endLine, endCol);
    if (to < from) std::swap(from, to);
    const std::string norm = PieceTable::normalizeLf(replacement);
    if (from == to && norm.empty()) return;
    const std::size_t affectedLine =
        m_impl->buffer.applyEdit(from, to - from, norm, EditKind::Other, from + norm.size());
    m_impl->syntax.invalidateFrom(affectedLine);
  }

  void Document::moveLeft() {
    m_impl->buffer.setCursorOffset(m_impl->buffer.prevGrapheme(m_impl->buffer.cursorOffset()));
  }

  void Document::moveRight() {
    m_impl->buffer.setCursorOffset(m_impl->buffer.nextGrapheme(m_impl->buffer.cursorOffset()));
  }

  void Document::moveUp() {
    const auto [ln, col] = m_impl->buffer.offsetToLineCol(m_impl->buffer.cursorOffset());
    if (ln > 0) {
      setCursor(ln - 1, col);
    }
  }

  void Document::moveDown() {
    const auto [ln, col] = m_impl->buffer.offsetToLineCol(m_impl->buffer.cursorOffset());
    if (ln + 1 < m_impl->buffer.lineCount()) {
      setCursor(ln + 1, col);
    }
  }

  void Document::moveHome() {
    const auto [ln, col] = m_impl->buffer.offsetToLineCol(m_impl->buffer.cursorOffset());
    (void)col;
    m_impl->buffer.setCursorOffset(m_impl->buffer.lineStartByte(ln));
  }

  void Document::moveEnd() {
    const auto [ln, col] = m_impl->buffer.offsetToLineCol(m_impl->buffer.cursorOffset());
    (void)col;
    m_impl->buffer.setCursorOffset(m_impl->buffer.lineStartByte(ln) +
                                   m_impl->buffer.lineLengthBytes(ln));
  }

  bool Document::canUndo() const noexcept { return m_impl->buffer.canUndo(); }
  bool Document::canRedo() const noexcept { return m_impl->buffer.canRedo(); }

  bool Document::undo() {
    const std::size_t line = m_impl->buffer.undo();
    if (line == std::string::npos) return false;
    m_impl->syntax.invalidateFrom(line);
    return true;
  }

  bool Document::redo() {
    const std::size_t line = m_impl->buffer.redo();
    if (line == std::string::npos) return false;
    m_impl->syntax.invalidateFrom(line);
    return true;
  }

  std::vector<FindMatch> Document::findAll(std::string_view query, bool caseSensitive) const {
    std::vector<FindMatch> out;
    if (query.empty()) return out;

    const std::size_t totalLines = m_impl->buffer.lineCount();
    const std::string needle = caseSensitive ? std::string(query) : asciiLower(query);

    for (std::size_t ln = 0; ln < totalLines; ++ln) {
      const std::string raw = m_impl->buffer.line(ln);
      if (raw.size() < needle.size()) continue;
      const std::string hay = caseSensitive ? raw : asciiLower(raw);
      std::size_t pos = 0;
      while ((pos = hay.find(needle, pos)) != std::string::npos) {
        out.push_back(FindMatch{ln, pos, needle.size()});
        pos += needle.size();
      }
    }
    return out;
  }

  int Document::replaceAll(std::string_view query, std::string_view replacement,
                           bool caseSensitive) {
    if (query.empty()) return 0;
    const auto matches = findAll(query, caseSensitive);
    if (matches.empty()) return 0;

    const std::string normRep = PieceTable::normalizeLf(replacement);
    EditTransaction tx;
    tx.cursorBefore = m_impl->buffer.cursorOffset();
    tx.kind = EditKind::Other;
    tx.changes.reserve(matches.size());

    // Build descending byte-offset changes so earlier offsets remain valid during application
    for (auto it = matches.rbegin(); it != matches.rend(); ++it) {
      const std::size_t off = m_impl->buffer.lineStartByte(it->line) + it->col;
      tx.changes.push_back(ByteChange{
          off,
          m_impl->buffer.substring(off, it->length),
          normRep,
      });
    }
    tx.cursorAfter = tx.changes.back().start + normRep.size();
    const std::size_t affectedLine = m_impl->buffer.applyTransaction(std::move(tx));
    m_impl->syntax.invalidateFrom(affectedLine);
    return static_cast<int>(matches.size());
  }

  DocumentStats Document::stats() const {
    DocumentStats st;
    const std::string full = m_impl->buffer.text();
    st.lines = m_impl->buffer.lineCount();
    st.bytes = full.size();
    bool inWord = false;
    for (unsigned char c : full) {
      if (!isUtf8Continuation(c)) {
        ++st.chars;
      }
      if (isAsciiSpace(c)) {
        inWord = false;
      } else if (!inWord) {
        inWord = true;
        ++st.words;
      }
    }
    return st;
  }

  std::vector<SyntaxSpan> Document::highlightLine(std::size_t lineIndex) const {
    if (!m_impl) return {};
    return m_impl->syntax.highlightLine(
        lineIndex, m_impl->buffer.lineCount(),
        [this](std::size_t idx) { return m_impl->buffer.line(idx); });
  }

  std::string Document::detectLanguage(const std::filesystem::path& path) {
    return SyntaxEngine::detectLanguage(path);
  }

  std::vector<std::string> Document::availableLanguages() {
    return SyntaxEngine::availableLanguages();
  }

  std::vector<SyntaxSpan> Document::tokenizeLine(std::string_view line,
                                                 std::string_view language) {
    return SyntaxEngine::tokenizeSingleLine(line, language);
  }

  // --- EditorSession ---

  EditorSession::EditorSession() {
    m_docs.emplace_back();
    m_active = 0;
  }

  std::size_t EditorSession::newTab() {
    m_docs.emplace_back();
    m_active = m_docs.size() - 1;
    return m_active;
  }

  std::expected<std::size_t, std::string> EditorSession::openFile(
      const std::filesystem::path& path) {
    auto target = normalizedPath(path);
    for (std::size_t i = 0; i < m_docs.size(); ++i) {
      if (!m_docs[i].filePath().empty() && normalizedPath(m_docs[i].filePath()) == target) {
        m_active = i;
        return i;
      }
    }

    auto& active = m_docs.at(m_active);
    if (active.filePath().empty() && !active.dirty() && active.lineCount() == 1 &&
        active.line(0).empty()) {
      auto res = active.loadFromFile(path);
      if (!res) return std::unexpected(res.error());
      return m_active;
    }

    Document doc;
    auto res = doc.loadFromFile(path);
    if (!res) return std::unexpected(res.error());
    m_docs.push_back(std::move(doc));
    m_active = m_docs.size() - 1;
    return m_active;
  }

  void EditorSession::closeTab(std::size_t index) {
    if (index >= m_docs.size()) return;
    if (m_docs.size() == 1) {
      m_docs[0] = Document{};
      m_active = 0;
      return;
    }
    m_docs.erase(m_docs.begin() + static_cast<std::ptrdiff_t>(index));
    if (m_active >= m_docs.size()) {
      m_active = m_docs.size() - 1;
    } else if (index < m_active) {
      --m_active;
    }
  }

  void EditorSession::selectTab(std::size_t index) {
    if (index < m_docs.size()) {
      m_active = index;
    }
  }

} // namespace lerpos::editor
