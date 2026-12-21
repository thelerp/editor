#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lerpos::editor {

  enum class EditKind : std::uint8_t {
    Typing,
    Deleting,
    Other,
  };

  struct ByteChange {
    std::size_t start = 0; // UTF-8 byte offset in document before change
    std::string removed;
    std::string inserted;
  };

  struct EditTransaction {
    std::vector<ByteChange> changes;
    std::size_t cursorBefore = 0;
    std::size_t cursorAfter = 0;
    EditKind kind = EditKind::Other;
  };

  // Pure C++23 Piece Table with cached line-start byte index and transactional undo/redo.
  // Original file bytes remain immutable; all insertions append to m_add.
  class PieceTable {
  public:
    PieceTable();

    void reset(std::string initialUtf8Lf);
    void setTextDirty(std::string utf8Lf);

    [[nodiscard]] std::size_t byteLength() const noexcept { return m_totalBytes; }
    [[nodiscard]] std::size_t lineCount() const;
    [[nodiscard]] std::string line(std::size_t lineIndex) const;
    [[nodiscard]] std::string text() const;
    [[nodiscard]] std::string substring(std::size_t startByte, std::size_t lenBytes) const;

    [[nodiscard]] std::size_t lineStartByte(std::size_t lineIndex) const;
    [[nodiscard]] std::size_t lineLengthBytes(std::size_t lineIndex) const;
    [[nodiscard]] std::pair<std::size_t, std::size_t> offsetToLineCol(std::size_t byteOffset) const;
    [[nodiscard]] std::size_t lineColToOffset(std::size_t lineIndex, std::size_t byteCol) const;

    [[nodiscard]] std::size_t cursorOffset() const noexcept { return m_cursor; }
    void setCursorOffset(std::size_t byteOffset) noexcept;

    // Applies an edit transaction, records undo history (coalescing consecutive Typing/Deleting),
    // and returns the first affected 0-based line index for incremental syntax invalidation.
    std::size_t applyEdit(std::size_t startByte, std::size_t removeBytes,
                          std::string_view insertUtf8, EditKind kind,
                          std::size_t newCursorByte);
    std::size_t applyTransaction(EditTransaction tx);

    [[nodiscard]] bool dirty() const noexcept { return m_revision != m_savedRevision; }
    void markSaved() noexcept { m_savedRevision = m_revision; }

    [[nodiscard]] bool canUndo() const noexcept { return m_historyPos > 0; }
    [[nodiscard]] bool canRedo() const noexcept { return m_historyPos < m_history.size(); }

    // Returns first affected line index if undo/redo occurred, else npos.
    std::size_t undo();
    std::size_t redo();

    // Grapheme-aware UTF-8 byte stepping using Qt's Unicode UAX #29 boundary finder.
    [[nodiscard]] std::size_t prevGrapheme(std::size_t byteOffset) const;
    [[nodiscard]] std::size_t nextGrapheme(std::size_t byteOffset) const;

    // Converts raw file bytes (UTF-8, UTF-8 BOM, UTF-16 LE/BE, UTF-32, or Latin-1/CP1252)
    // to normalized LF UTF-8.
    static std::string decodeAndNormalizeToUtf8Lf(std::string_view rawBytes);
    static std::string normalizeLf(std::string_view utf8);

  private:
    enum class Source : std::uint8_t { Original, Add };
    struct Piece {
      Source source = Source::Original;
      std::size_t start = 0;
      std::size_t length = 0;
    };

    [[nodiscard]] std::string_view bufferFor(Source s) const noexcept {
      return s == Source::Original ? std::string_view(m_original) : std::string_view(m_add);
    }

    void rawInsert(std::size_t byteOffset, std::string_view data);
    void rawErase(std::size_t byteOffset, std::size_t len);
    void coalesceAdjacentPieces();
    void ensureLineIndex() const;
    [[nodiscard]] std::size_t clampToUtf8Boundary(std::size_t byteOffset) const;

    std::string m_original;
    std::string m_add;
    std::vector<Piece> m_pieces;
    std::size_t m_totalBytes = 0;
    std::size_t m_cursor = 0;

    mutable bool m_lineIndexDirty = true;
    mutable std::vector<std::size_t> m_lineStarts; // m_lineStarts[i] = byte offset of line i

    std::vector<EditTransaction> m_history;
    std::size_t m_historyPos = 0;
    std::int64_t m_revision = 0;
    std::int64_t m_savedRevision = 0;
    bool m_canCoalesce = false;
  };

} // namespace lerpos::editor
