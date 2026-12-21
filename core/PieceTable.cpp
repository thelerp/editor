#include "PieceTable.hpp"

#include <QString>
#include <QStringDecoder>
#include <QTextBoundaryFinder>

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace lerpos::editor {

  namespace {

    constexpr std::size_t kMaxHistoryEntries = 1000;

    bool isUtf8Continuation(unsigned char b) noexcept {
      return (b & 0xC0u) == 0x80u;
    }

    bool isValidUtf8(std::string_view s) noexcept {
      const auto* p = reinterpret_cast<const unsigned char*>(s.data());
      const std::size_t n = s.size();
      std::size_t i = 0;
      while (i < n) {
        const unsigned char c = p[i];
        if (c < 0x80u) {
          ++i;
        } else if ((c & 0xE0u) == 0xC0u) {
          if (i + 1 >= n || !isUtf8Continuation(p[i + 1]) || c < 0xC2u) return false;
          i += 2;
        } else if ((c & 0xF0u) == 0xE0u) {
          if (i + 2 >= n || !isUtf8Continuation(p[i + 1]) || !isUtf8Continuation(p[i + 2])) return false;
          if (c == 0xE0u && p[i + 1] < 0xA0u) return false;
          if (c == 0xEDu && p[i + 1] >= 0xA0u) return false; // UTF-16 surrogates
          i += 3;
        } else if ((c & 0xF8u) == 0xF0u) {
          if (i + 3 >= n || !isUtf8Continuation(p[i + 1]) || !isUtf8Continuation(p[i + 2]) ||
              !isUtf8Continuation(p[i + 3])) {
            return false;
          }
          if (c == 0xF0u && p[i + 1] < 0x90u) return false;
          if (c > 0xF4u || (c == 0xF4u && p[i + 1] >= 0x90u)) return false;
          i += 4;
        } else {
          return false;
        }
      }
      return true;
    }

  } // namespace

  PieceTable::PieceTable() {
    m_lineStarts.push_back(0);
    m_lineIndexDirty = false;
  }

  void PieceTable::reset(std::string initialUtf8Lf) {
    m_original = std::move(initialUtf8Lf);
    m_add.clear();
    m_pieces.clear();
    m_totalBytes = m_original.size();
    if (m_totalBytes > 0) {
      m_pieces.push_back(Piece{Source::Original, 0, m_totalBytes});
    }
    m_cursor = 0;
    m_lineIndexDirty = true;
    m_history.clear();
    m_historyPos = 0;
    m_revision = 0;
    m_savedRevision = 0;
    m_canCoalesce = false;
  }

  void PieceTable::setTextDirty(std::string utf8Lf) {
    reset(std::move(utf8Lf));
    m_revision = 1;
    m_savedRevision = 0;
  }

  void PieceTable::ensureLineIndex() const {
    if (!m_lineIndexDirty) return;
    m_lineStarts.clear();
    m_lineStarts.push_back(0);
    std::size_t offset = 0;
    for (const auto& pc : m_pieces) {
      const std::string_view sv = bufferFor(pc.source).substr(pc.start, pc.length);
      const char* data = sv.data();
      std::size_t pos = 0;
      while (pos < sv.size()) {
        const void* found = std::memchr(data + pos, '\n', sv.size() - pos);
        if (!found) break;
        const std::size_t nl = static_cast<std::size_t>(static_cast<const char*>(found) - data);
        m_lineStarts.push_back(offset + nl + 1);
        pos = nl + 1;
      }
      offset += pc.length;
    }
    m_lineIndexDirty = false;
  }

  std::size_t PieceTable::lineCount() const {
    ensureLineIndex();
    return m_lineStarts.size();
  }

  std::size_t PieceTable::lineStartByte(std::size_t lineIndex) const {
    ensureLineIndex();
    if (m_lineStarts.empty()) return 0;
    const std::size_t clamped = std::min(lineIndex, m_lineStarts.size() - 1);
    return m_lineStarts[clamped];
  }

  std::size_t PieceTable::lineLengthBytes(std::size_t lineIndex) const {
    ensureLineIndex();
    if (lineIndex >= m_lineStarts.size()) return 0;
    const std::size_t start = m_lineStarts[lineIndex];
    if (lineIndex + 1 < m_lineStarts.size()) {
      const std::size_t nextStart = m_lineStarts[lineIndex + 1];
      // Exclude trailing '\n'
      return nextStart > start ? (nextStart - start - 1) : 0;
    }
    return m_totalBytes > start ? (m_totalBytes - start) : 0;
  }

  std::string PieceTable::line(std::size_t lineIndex) const {
    ensureLineIndex();
    const std::size_t start = lineStartByte(lineIndex);
    const std::size_t len = lineLengthBytes(lineIndex);
    return substring(start, len);
  }

  std::string PieceTable::text() const {
    std::string out;
    out.reserve(m_totalBytes);
    for (const auto& pc : m_pieces) {
      const std::string_view sv = bufferFor(pc.source).substr(pc.start, pc.length);
      out.append(sv);
    }
    return out;
  }

  std::string PieceTable::substring(std::size_t startByte, std::size_t lenBytes) const {
    if (lenBytes == 0 || startByte >= m_totalBytes) return {};
    const std::size_t clampedLen = std::min(lenBytes, m_totalBytes - startByte);
    const std::size_t endByte = startByte + clampedLen;
    std::string out;
    out.reserve(clampedLen);

    std::size_t pos = 0;
    for (const auto& pc : m_pieces) {
      const std::size_t pcEnd = pos + pc.length;
      if (pcEnd > startByte && pos < endByte) {
        const std::size_t sliceStart = (startByte > pos) ? (startByte - pos) : 0;
        const std::size_t sliceEnd = std::min(pc.length, endByte - pos);
        out.append(bufferFor(pc.source).substr(pc.start + sliceStart, sliceEnd - sliceStart));
      }
      pos = pcEnd;
      if (pos >= endByte) break;
    }
    return out;
  }

  std::pair<std::size_t, std::size_t> PieceTable::offsetToLineCol(std::size_t byteOffset) const {
    ensureLineIndex();
    const std::size_t clamped = std::min(byteOffset, m_totalBytes);
    auto it = std::upper_bound(m_lineStarts.begin(), m_lineStarts.end(), clamped);
    const std::size_t lineIdx =
        (it == m_lineStarts.begin()) ? 0 : static_cast<std::size_t>((it - m_lineStarts.begin()) - 1);
    const std::size_t col = clamped - m_lineStarts[lineIdx];
    return {lineIdx, col};
  }

  std::size_t PieceTable::lineColToOffset(std::size_t lineIndex, std::size_t byteCol) const {
    ensureLineIndex();
    if (m_lineStarts.empty()) return 0;
    const std::size_t clampedLine = std::min(lineIndex, m_lineStarts.size() - 1);
    const std::size_t start = m_lineStarts[clampedLine];
    const std::size_t maxCol = lineLengthBytes(clampedLine);
    return clampToUtf8Boundary(start + std::min(byteCol, maxCol));
  }

  std::size_t PieceTable::clampToUtf8Boundary(std::size_t byteOffset) const {
    std::size_t pos = std::min(byteOffset, m_totalBytes);
    if (pos == 0 || pos == m_totalBytes) return pos;
    // Check up to 3 bytes back for a non-continuation byte
    const std::size_t windowStart = pos > 3 ? pos - 3 : 0;
    const std::string win = substring(windowStart, pos - windowStart + 1);
    std::size_t rel = pos - windowStart;
    while (rel > 0 && isUtf8Continuation(static_cast<unsigned char>(win[rel]))) {
      --rel;
    }
    return windowStart + rel;
  }

  void PieceTable::setCursorOffset(std::size_t byteOffset) noexcept {
    m_cursor = clampToUtf8Boundary(byteOffset);
    m_canCoalesce = false;
  }

  void PieceTable::rawInsert(std::size_t byteOffset, std::string_view data) {
    if (data.empty()) return;
    const std::size_t offset = std::min(byteOffset, m_totalBytes);
    const std::size_t addStart = m_add.size();
    m_add.append(data);
    const Piece inserted{Source::Add, addStart, data.size()};

    if (m_pieces.empty()) {
      m_pieces.push_back(inserted);
      m_totalBytes += data.size();
      m_lineIndexDirty = true;
      return;
    }

    std::size_t pos = 0;
    for (std::size_t i = 0; i < m_pieces.size(); ++i) {
      const Piece pc = m_pieces[i];
      if (offset == pos) {
        m_pieces.insert(m_pieces.begin() + static_cast<std::ptrdiff_t>(i), inserted);
        m_totalBytes += data.size();
        coalesceAdjacentPieces();
        m_lineIndexDirty = true;
        return;
      }
      if (offset < pos + pc.length) {
        const std::size_t leftLen = offset - pos;
        const std::size_t rightLen = pc.length - leftLen;
        m_pieces[i].length = leftLen;
        const Piece right{pc.source, pc.start + leftLen, rightLen};
        auto it = m_pieces.begin() + static_cast<std::ptrdiff_t>(i + 1);
        m_pieces.insert(it, {inserted, right});
        m_totalBytes += data.size();
        coalesceAdjacentPieces();
        m_lineIndexDirty = true;
        return;
      }
      pos += pc.length;
    }

    m_pieces.push_back(inserted);
    m_totalBytes += data.size();
    coalesceAdjacentPieces();
    m_lineIndexDirty = true;
  }

  void PieceTable::rawErase(std::size_t byteOffset, std::size_t len) {
    if (len == 0 || byteOffset >= m_totalBytes) return;
    const std::size_t eraseStart = byteOffset;
    const std::size_t eraseEnd = std::min(m_totalBytes, byteOffset + len);
    const std::size_t actualLen = eraseEnd - eraseStart;
    if (actualLen == 0) return;

    std::vector<Piece> next;
    next.reserve(m_pieces.size() + 1);
    std::size_t pos = 0;
    for (const auto& pc : m_pieces) {
      const std::size_t pcEnd = pos + pc.length;
      if (pcEnd <= eraseStart || pos >= eraseEnd) {
        next.push_back(pc);
      } else {
        if (pos < eraseStart) {
          next.push_back(Piece{pc.source, pc.start, eraseStart - pos});
        }
        if (pcEnd > eraseEnd) {
          const std::size_t skip = eraseEnd - pos;
          next.push_back(Piece{pc.source, pc.start + skip, pcEnd - eraseEnd});
        }
      }
      pos = pcEnd;
    }
    m_pieces = std::move(next);
    m_totalBytes -= actualLen;
    coalesceAdjacentPieces();
    m_lineIndexDirty = true;
  }

  void PieceTable::coalesceAdjacentPieces() {
    if (m_pieces.size() < 2) return;
    std::size_t write = 0;
    for (std::size_t read = 1; read < m_pieces.size(); ++read) {
      Piece& prev = m_pieces[write];
      const Piece& cur = m_pieces[read];
      if (prev.source == cur.source && prev.start + prev.length == cur.start) {
        prev.length += cur.length;
      } else {
        ++write;
        if (write != read) m_pieces[write] = cur;
      }
    }
    m_pieces.resize(write + 1);
  }

  std::size_t PieceTable::applyEdit(std::size_t startByte, std::size_t removeBytes,
                                    std::string_view insertUtf8, EditKind kind,
                                    std::size_t newCursorByte) {
    const std::size_t start = std::min(startByte, m_totalBytes);
    const std::size_t remLen = std::min(removeBytes, m_totalBytes - start);
    if (remLen == 0 && insertUtf8.empty()) {
      m_cursor = clampToUtf8Boundary(newCursorByte);
      return offsetToLineCol(start).first;
    }

    EditTransaction tx;
    tx.cursorBefore = m_cursor;
    tx.cursorAfter = newCursorByte;
    tx.kind = kind;
    tx.changes.push_back(ByteChange{
        start,
        substring(start, remLen),
        std::string(insertUtf8),
    });
    return applyTransaction(std::move(tx));
  }

  std::size_t PieceTable::applyTransaction(EditTransaction tx) {
    if (tx.changes.empty()) return 0;

    std::size_t firstByte = std::numeric_limits<std::size_t>::max();
    for (const auto& ch : tx.changes) {
      firstByte = std::min(firstByte, ch.start);
    }
    const std::size_t firstLine = offsetToLineCol(firstByte).first;

    // Apply each change sequentially (caller orders descending for multi-change batches like ReplaceAll)
    for (const auto& ch : tx.changes) {
      if (!ch.removed.empty()) rawErase(ch.start, ch.removed.size());
      if (!ch.inserted.empty()) rawInsert(ch.start, ch.inserted);
    }
    m_cursor = std::min(tx.cursorAfter, m_totalBytes);

    // Discard any redo tail
    if (m_historyPos < m_history.size()) {
      m_history.erase(m_history.begin() + static_cast<std::ptrdiff_t>(m_historyPos), m_history.end());
      if (m_savedRevision > m_revision) {
        m_savedRevision = -1; // Saved point was on discarded redo branch
      }
    }

    // Coalesce contiguous single-step typing or backspacing bursts into one undo unit
    bool merged = false;
    if (m_canCoalesce && m_historyPos > 0 && m_revision != m_savedRevision &&
        tx.changes.size() == 1 && m_history[m_historyPos - 1].changes.size() == 1) {
      auto& prev = m_history[m_historyPos - 1];
      auto& pch = prev.changes[0];
      const auto& nch = tx.changes[0];
      if (prev.kind == EditKind::Typing && tx.kind == EditKind::Typing &&
          pch.removed.empty() && nch.removed.empty() &&
          nch.inserted.find('\n') == std::string::npos &&
          pch.start + pch.inserted.size() == nch.start &&
          pch.inserted.size() + nch.inserted.size() <= 128) {
        pch.inserted.append(nch.inserted);
        prev.cursorAfter = tx.cursorAfter;
        merged = true;
      } else if (prev.kind == EditKind::Deleting && tx.kind == EditKind::Deleting &&
                 pch.inserted.empty() && nch.inserted.empty() &&
                 nch.removed.find('\n') == std::string::npos &&
                 nch.start + nch.removed.size() == pch.start &&
                 pch.removed.size() + nch.removed.size() <= 128) {
        pch.removed.insert(0, nch.removed);
        pch.start = nch.start;
        prev.cursorAfter = tx.cursorAfter;
        merged = true;
      }
    }

    if (!merged) {
      m_history.push_back(std::move(tx));
      if (m_history.size() > kMaxHistoryEntries) {
        const std::size_t drop = m_history.size() - kMaxHistoryEntries;
        m_history.erase(m_history.begin(), m_history.begin() + static_cast<std::ptrdiff_t>(drop));
      }
      m_historyPos = m_history.size();
      ++m_revision;
    }

    m_canCoalesce = (m_history[m_historyPos - 1].kind == EditKind::Typing ||
                     m_history[m_historyPos - 1].kind == EditKind::Deleting);
    return firstLine;
  }

  std::size_t PieceTable::undo() {
    if (!canUndo()) return std::string::npos;
    --m_historyPos;
    --m_revision;
    m_canCoalesce = false;

    const auto& tx = m_history[m_historyPos];
    std::size_t firstByte = std::numeric_limits<std::size_t>::max();
    for (auto it = tx.changes.rbegin(); it != tx.changes.rend(); ++it) {
      firstByte = std::min(firstByte, it->start);
      if (!it->inserted.empty()) rawErase(it->start, it->inserted.size());
      if (!it->removed.empty()) rawInsert(it->start, it->removed);
    }
    m_cursor = std::min(tx.cursorBefore, m_totalBytes);
    return offsetToLineCol(std::min(firstByte, m_totalBytes)).first;
  }

  std::size_t PieceTable::redo() {
    if (!canRedo()) return std::string::npos;
    const auto& tx = m_history[m_historyPos];
    ++m_historyPos;
    ++m_revision;
    m_canCoalesce = false;

    std::size_t firstByte = std::numeric_limits<std::size_t>::max();
    for (const auto& ch : tx.changes) {
      firstByte = std::min(firstByte, ch.start);
      if (!ch.removed.empty()) rawErase(ch.start, ch.removed.size());
      if (!ch.inserted.empty()) rawInsert(ch.start, ch.inserted);
    }
    m_cursor = std::min(tx.cursorAfter, m_totalBytes);
    return offsetToLineCol(std::min(firstByte, m_totalBytes)).first;
  }

  std::size_t PieceTable::prevGrapheme(std::size_t byteOffset) const {
    const std::size_t pos = std::min(byteOffset, m_totalBytes);
    if (pos == 0) return 0;

    // Cross newline in a single step
    const auto [lineIdx, col] = offsetToLineCol(pos);
    if (col == 0) {
      return pos - 1;
    }

    const std::size_t lineStart = lineStartByte(lineIdx);
    const std::string lineStr = line(lineIdx);
    const QString qline = QString::fromUtf8(lineStr.data(), static_cast<qsizetype>(lineStr.size()));
    const QString prefix = QString::fromUtf8(lineStr.data(), static_cast<qsizetype>(std::min(col, lineStr.size())));
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, qline);
    finder.setPosition(prefix.size());
    const qsizetype prevUtf16 = finder.toPreviousBoundary();
    if (prevUtf16 <= 0) return lineStart;
    const QByteArray prevUtf8 = qline.left(prevUtf16).toUtf8();
    return lineStart + static_cast<std::size_t>(prevUtf8.size());
  }

  std::size_t PieceTable::nextGrapheme(std::size_t byteOffset) const {
    const std::size_t pos = std::min(byteOffset, m_totalBytes);
    if (pos >= m_totalBytes) return m_totalBytes;

    const auto [lineIdx, col] = offsetToLineCol(pos);
    const std::size_t lineLen = lineLengthBytes(lineIdx);
    if (col >= lineLen) {
      return std::min(pos + 1, m_totalBytes);
    }

    const std::size_t lineStart = lineStartByte(lineIdx);
    const std::string lineStr = line(lineIdx);
    const QString qline = QString::fromUtf8(lineStr.data(), static_cast<qsizetype>(lineStr.size()));
    const QString prefix = QString::fromUtf8(lineStr.data(), static_cast<qsizetype>(std::min(col, lineStr.size())));
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, qline);
    finder.setPosition(prefix.size());
    const qsizetype nextUtf16 = finder.toNextBoundary();
    if (nextUtf16 < 0 || nextUtf16 >= qline.size()) return lineStart + lineLen;
    const QByteArray nextUtf8 = qline.left(nextUtf16).toUtf8();
    return lineStart + static_cast<std::size_t>(nextUtf8.size());
  }

  std::string PieceTable::normalizeLf(std::string_view utf8) {
    if (utf8.find('\r') == std::string_view::npos) {
      return std::string(utf8);
    }
    std::string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size(); ++i) {
      if (utf8[i] == '\r') {
        if (i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
        out.push_back('\n');
      } else {
        out.push_back(utf8[i]);
      }
    }
    return out;
  }

  std::string PieceTable::decodeAndNormalizeToUtf8Lf(std::string_view rawBytes) {
    if (rawBytes.empty()) return {};

    // Check UTF-8 / UTF-16 / UTF-32 BOM via Qt6 QStringConverter::encodingForData
    const QByteArrayView view(rawBytes.data(), static_cast<qsizetype>(rawBytes.size()));
    if (const auto enc = QStringConverter::encodingForData(view)) {
      if (*enc == QStringConverter::Utf8) {
        // Strip UTF-8 BOM if present
        std::size_t off = 0;
        if (rawBytes.size() >= 3 &&
            static_cast<unsigned char>(rawBytes[0]) == 0xEF &&
            static_cast<unsigned char>(rawBytes[1]) == 0xBB &&
            static_cast<unsigned char>(rawBytes[2]) == 0xBF) {
          off = 3;
        }
        return normalizeLf(rawBytes.substr(off));
      }
      QStringDecoder decoder(*enc);
      const QString decoded = decoder(view);
      const QByteArray utf8 = decoded.toUtf8();
      return normalizeLf(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
    }

    // Fast path: valid UTF-8 without BOM
    if (isValidUtf8(rawBytes)) {
      return normalizeLf(rawBytes);
    }

    // Legacy fallback: Latin-1 -> UTF-8
    const QString latin1 = QString::fromLatin1(rawBytes.data(), static_cast<qsizetype>(rawBytes.size()));
    const QByteArray utf8 = latin1.toUtf8();
    return normalizeLf(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
  }

} // namespace lerpos::editor
