#include "CodeCanvas.hpp"

#include <QClipboard>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QImage>
#include <QList>
#include <QMouseEvent>
#include <QPainter>
#include <QSGImageNode>
#include <QSGSimpleRectNode>
#include <QSGTexture>
#include <QTextCharFormat>
#include <QTextLayout>
#include <QTextOption>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lerpos::editor::ui {

using namespace lerp::kit;

namespace {

QColor tokenColor(lerpos::editor::TokenKind kind, bool dark) {
  switch (kind) {
  case lerpos::editor::TokenKind::Keyword:      return QColor(dark ? "#FF6B5B" : "#C82818");
  case lerpos::editor::TokenKind::Type:         return QColor(dark ? "#7DD3FC" : "#0369A1");
  case lerpos::editor::TokenKind::String:       return QColor(dark ? "#86EFAC" : "#15803D");
  case lerpos::editor::TokenKind::Comment:      return QColor(dark ? "#6E6E6E" : "#8C8C8C");
  case lerpos::editor::TokenKind::Number:       return QColor(dark ? "#FDBA74" : "#B45309");
  case lerpos::editor::TokenKind::Preprocessor: return QColor(dark ? "#C4B5FD" : "#6D28D9");
  case lerpos::editor::TokenKind::Function:     return QColor(dark ? "#FDE68A" : "#854D0E");
  case lerpos::editor::TokenKind::Plain:
  default:
    return resolveColor(ColorRole::Text);
  }
}

qreal snapPhys(qreal logical, qreal dpr) noexcept {
  const qreal safeDpr = dpr > 0.0 ? dpr : 1.0;
  return std::round(logical * safeDpr) / safeDpr;
}

bool isUtf8Cont(unsigned char b) noexcept {
  return (b & 0xC0u) == 0x80u;
}

std::size_t utf8AlignToBoundary(const std::string& s, std::size_t pos) noexcept {
  std::size_t i = std::min(pos, s.size());
  while (i > 0 && isUtf8Cont(static_cast<unsigned char>(s[i]))) --i;
  return i;
}

std::size_t utf8PrevCodepoint(const std::string& s, std::size_t pos) noexcept {
  std::size_t i = std::min(pos, s.size());
  if (i == 0) return 0;
  --i;
  while (i > 0 && isUtf8Cont(static_cast<unsigned char>(s[i]))) --i;
  return i;
}

std::size_t utf8NextCodepoint(const std::string& s, std::size_t pos) noexcept {
  std::size_t i = std::min(pos, s.size());
  if (i >= s.size()) return s.size();
  ++i;
  while (i < s.size() && isUtf8Cont(static_cast<unsigned char>(s[i]))) ++i;
  return i;
}

char32_t utf8DecodeAt(const std::string& s, std::size_t pos) noexcept {
  if (pos >= s.size()) return 0;
  const unsigned char b0 = static_cast<unsigned char>(s[pos]);
  if (b0 < 0x80u) return b0;
  if ((b0 & 0xE0u) == 0xC0u && pos + 1 < s.size()) {
    return ((static_cast<char32_t>(b0 & 0x1Fu) << 6) |
            static_cast<char32_t>(static_cast<unsigned char>(s[pos + 1]) & 0x3Fu));
  }
  if ((b0 & 0xF0u) == 0xE0u && pos + 2 < s.size()) {
    return ((static_cast<char32_t>(b0 & 0x0Fu) << 12) |
            (static_cast<char32_t>(static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 6) |
            static_cast<char32_t>(static_cast<unsigned char>(s[pos + 2]) & 0x3Fu));
  }
  if ((b0 & 0xF8u) == 0xF0u && pos + 3 < s.size()) {
    return ((static_cast<char32_t>(b0 & 0x07u) << 18) |
            (static_cast<char32_t>(static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 12) |
            (static_cast<char32_t>(static_cast<unsigned char>(s[pos + 2]) & 0x3Fu) << 6) |
            static_cast<char32_t>(static_cast<unsigned char>(s[pos + 3]) & 0x3Fu));
  }
  return b0;
}

bool isWordCodepoint(char32_t cp) noexcept {
  return cp == U'_' || QChar::isLetterOrNumber(cp);
}

int utf8ByteToUtf16(const std::string& utf8, std::size_t byteCol) {
  const std::size_t clamped = std::min(byteCol, utf8.size());
  return static_cast<int>(QString::fromUtf8(utf8.data(), static_cast<qsizetype>(clamped)).size());
}

void buildSingleLineLayout(QTextLayout& layout, const QFont& font) {
  QTextOption opt;
  opt.setWrapMode(QTextOption::NoWrap);
  opt.setTabStopDistance(QFontMetricsF(font).horizontalAdvance(QLatin1Char(' ')) * 4.0);
  layout.setTextOption(opt);
  layout.setFont(font);
  layout.beginLayout();
  QTextLine tl = layout.createLine();
  if (tl.isValid()) {
    tl.setPosition(QPointF(0.0, 0.0));
  }
  layout.endLayout();
}

} // namespace

std::size_t utf8CodepointColumn(const std::string& s, std::size_t byteCol) noexcept {
  const std::size_t limit = std::min(byteCol, s.size());
  std::size_t cols = 0;
  for (std::size_t i = 0; i < limit; ++i) {
    if (!isUtf8Cont(static_cast<unsigned char>(s[i]))) ++cols;
  }
  return cols;
}

// CaretItem

CaretItem::CaretItem(QQuickItem* parent)
    : QQuickItem(parent) {
  setFlag(ItemHasContents, true);
  setZ(5);
}

void CaretItem::setColor(const QColor& c) {
  if (m_color == c) return;
  m_color = c;
  update();
}

QSGNode* CaretItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
  if (width() <= 0.0 || height() <= 0.0 || m_color.alpha() == 0) {
    delete oldNode;
    return nullptr;
  }
  auto* node = static_cast<QSGSimpleRectNode*>(oldNode);
  if (!node) node = new QSGSimpleRectNode();
  node->setRect(QRectF(0.0, 0.0, width(), height()));
  node->setColor(m_color);
  return node;
}

// CodeCanvas

CodeCanvas::CodeCanvas(QQuickItem* parent)
    : QQuickItem(parent) {
  setFlag(ItemHasContents, true);
  setClip(true);
  setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
  setFocus(true);
  setCursor(Qt::IBeamCursor);

  m_caretItem = new CaretItem(this);
  m_caretItem->setColor(resolveColor(ColorRole::Accent));

  m_blinkTimer = new QTimer(this);
  m_blinkTimer->setInterval(530);
  connect(m_blinkTimer, &QTimer::timeout, this, [this]() {
    m_caretOn = !m_caretOn;
    syncCaretItem();
  });

  connect(&Theme::instance(), &Theme::changed, this, [this]() {
    m_caretItem->setColor(resolveColor(ColorRole::Accent));
    markDirty();
  });
}

void CodeCanvas::setDocument(lerpos::editor::Document* doc) {
  m_doc = doc;
  clearSelection();
  m_scrollY = 0.0;
  m_scrollX = 0.0;
  ensureCursorVisible();
  if (m_onCursorChanged) m_onCursorChanged();
  markDirty();
}

void CodeCanvas::setShowLineNumbers(bool show) {
  if (m_showLineNumbers == show) return;
  m_showLineNumbers = show;
  markDirty();
}

void CodeCanvas::setSyntaxHighlight(bool on) {
  if (m_syntaxHighlight == on) return;
  m_syntaxHighlight = on;
  markDirty();
}

void CodeCanvas::setFontSizePx(int px) {
  const int clamped = std::clamp(px, 10, 28);
  if (m_fontPx == clamped) return;
  m_fontPx = clamped;
  ensureCursorVisible();
  markDirty();
}

void CodeCanvas::setFindMatches(std::vector<lerpos::editor::FindMatch> matches, int activeMatch) {
  m_matches = std::move(matches);
  m_activeMatch = activeMatch;
  if (m_activeMatch >= 0 && m_activeMatch < static_cast<int>(m_matches.size()) && m_doc) {
    const auto& m = m_matches[static_cast<std::size_t>(m_activeMatch)];
    m_doc->setCursor(m.line, m.col + m.length);
    m_selAnchor = Pos{m.line, m.col};
    m_hasSelection = true;
    ensureCursorVisible();
    if (m_onCursorChanged) m_onCursorChanged();
  }
  markDirty();
}

void CodeCanvas::selectAll() {
  if (!m_doc || m_doc->lineCount() == 0) return;
  const std::size_t last = m_doc->lineCount() - 1;
  m_selAnchor = Pos{0, 0};
  m_doc->setCursor(last, m_doc->line(last).size());
  m_hasSelection = true;
  if (m_onCursorChanged) m_onCursorChanged();
  markDirty();
}

QString CodeCanvas::selectedText() const {
  if (!hasSelection() || !m_doc) return {};
  Pos a = m_selAnchor;
  Pos b{m_doc->cursorLine(), m_doc->cursorCol()};
  if (b < a) std::swap(a, b);

  if (a.line == b.line) {
    const auto& s = m_doc->line(a.line);
    const std::size_t c0 = std::min(a.col, s.size());
    const std::size_t c1 = std::min(b.col, s.size());
    return QString::fromUtf8(s.data() + c0, static_cast<qsizetype>(c1 - c0));
  }
  std::string out;
  const auto& first = m_doc->line(a.line);
  out.append(first.substr(std::min(a.col, first.size())));
  for (std::size_t ln = a.line + 1; ln < b.line; ++ln) {
    out.push_back('\n');
    out.append(m_doc->line(ln));
  }
  out.push_back('\n');
  const auto& last = m_doc->line(b.line);
  out.append(last.substr(0, std::min(b.col, last.size())));
  return QString::fromStdString(out);
}

void CodeCanvas::copySelection() {
  const QString sel = selectedText();
  if (!sel.isEmpty()) {
    if (auto* cb = QGuiApplication::clipboard()) cb->setText(sel);
  }
}

void CodeCanvas::replaceSelectionOrInsert(std::string_view replacement) {
  if (!m_doc) return;
  if (hasSelection()) {
    Pos a = m_selAnchor;
    Pos b{m_doc->cursorLine(), m_doc->cursorCol()};
    if (b < a) std::swap(a, b);
    m_doc->replaceRange(a.line, a.col, b.line, b.col, replacement);
    m_hasSelection = false;
  } else {
    m_doc->insertText(replacement);
  }
}

void CodeCanvas::deleteSelectionRaw() {
  if (!hasSelection() || !m_doc) return;
  Pos a = m_selAnchor;
  Pos b{m_doc->cursorLine(), m_doc->cursorCol()};
  if (b < a) std::swap(a, b);
  m_doc->deleteRange(a.line, a.col, b.line, b.col);
  m_hasSelection = false;
}

void CodeCanvas::deleteSelection() {
  if (!hasSelection() || !m_doc) return;
  deleteSelectionRaw();
  notifyEdited();
}

void CodeCanvas::cutSelection() {
  if (!hasSelection()) return;
  copySelection();
  deleteSelection();
}

void CodeCanvas::pasteClipboard() {
  if (!m_doc) return;
  auto* cb = QGuiApplication::clipboard();
  if (!cb) return;
  QString raw = cb->text();
  if (raw.isEmpty()) return;
  raw.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  raw.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  replaceSelectionOrInsert(raw.toStdString());
  notifyEdited();
}

bool CodeCanvas::handleKey(int key, Qt::KeyboardModifiers mods, const QString& text) {
  if (!m_doc) return false;
  const bool ctrl = mods.testFlag(Qt::ControlModifier);
  const bool shift = mods.testFlag(Qt::ShiftModifier);

  auto beginShiftSel = [&]() {
    if (shift && !m_hasSelection) {
      m_selAnchor = Pos{m_doc->cursorLine(), m_doc->cursorCol()};
      m_hasSelection = true;
    } else if (!shift) {
      m_hasSelection = false;
    }
  };

  auto moveWordLeft = [&]() {
    const std::size_t ln = m_doc->cursorLine();
    const std::string& s = m_doc->line(ln);
    std::size_t col = utf8AlignToBoundary(s, m_doc->cursorCol());
    if (col == 0) {
      if (ln > 0) m_doc->setCursor(ln - 1, m_doc->line(ln - 1).size());
      return;
    }
    while (col > 0) {
      const std::size_t prev = utf8PrevCodepoint(s, col);
      if (isWordCodepoint(utf8DecodeAt(s, prev))) break;
      col = prev;
    }
    while (col > 0) {
      const std::size_t prev = utf8PrevCodepoint(s, col);
      if (!isWordCodepoint(utf8DecodeAt(s, prev))) break;
      col = prev;
    }
    m_doc->setCursor(ln, col);
  };

  auto moveWordRight = [&]() {
    const std::size_t ln = m_doc->cursorLine();
    const std::string& s = m_doc->line(ln);
    std::size_t col = utf8AlignToBoundary(s, m_doc->cursorCol());
    if (col >= s.size()) {
      if (ln + 1 < m_doc->lineCount()) m_doc->setCursor(ln + 1, 0);
      return;
    }
    while (col < s.size() && isWordCodepoint(utf8DecodeAt(s, col))) {
      col = utf8NextCodepoint(s, col);
    }
    while (col < s.size() && !isWordCodepoint(utf8DecodeAt(s, col))) {
      col = utf8NextCodepoint(s, col);
    }
    m_doc->setCursor(ln, col);
  };

  if (ctrl) {
    if (key == Qt::Key_A) { selectAll(); return true; }
    if (key == Qt::Key_C && shift) {
      if (auto* cb = QGuiApplication::clipboard()) cb->setText(QString::fromStdString(m_doc->text()));
      return true;
    }
    if (key == Qt::Key_C) { copySelection(); return true; }
    if (key == Qt::Key_X) { cutSelection(); return true; }
    if (key == Qt::Key_V) { pasteClipboard(); return true; }
    if (key == Qt::Key_Z && shift) {
      if (m_doc->redo()) { clearSelection(); notifyEdited(); }
      return true;
    }
    if (key == Qt::Key_Z) {
      if (m_doc->undo()) { clearSelection(); notifyEdited(); }
      return true;
    }
    if (key == Qt::Key_Y) {
      if (m_doc->redo()) { clearSelection(); notifyEdited(); }
      return true;
    }
    if (key == Qt::Key_Left) {
      beginShiftSel();
      moveWordLeft();
      resetBlinkAndScroll();
      return true;
    }
    if (key == Qt::Key_Right) {
      beginShiftSel();
      moveWordRight();
      resetBlinkAndScroll();
      return true;
    }
    if (key == Qt::Key_Home) {
      beginShiftSel();
      m_doc->setCursor(0, 0);
      resetBlinkAndScroll();
      return true;
    }
    if (key == Qt::Key_End) {
      beginShiftSel();
      const std::size_t last = m_doc->lineCount() > 0 ? m_doc->lineCount() - 1 : 0;
      m_doc->setCursor(last, m_doc->line(last).size());
      resetBlinkAndScroll();
      return true;
    }
    if (key == Qt::Key_Backspace) {
      if (hasSelection()) { deleteSelection(); return true; }
      m_selAnchor = Pos{m_doc->cursorLine(), m_doc->cursorCol()};
      m_hasSelection = true;
      moveWordLeft();
      deleteSelection();
      return true;
    }
    if (key == Qt::Key_Delete) {
      if (hasSelection()) { deleteSelection(); return true; }
      m_selAnchor = Pos{m_doc->cursorLine(), m_doc->cursorCol()};
      m_hasSelection = true;
      moveWordRight();
      deleteSelection();
      return true;
    }
    if (key == Qt::Key_L) {
      const std::size_t ln = m_doc->cursorLine();
      m_selAnchor = Pos{ln, 0};
      m_hasSelection = true;
      if (ln + 1 < m_doc->lineCount()) m_doc->setCursor(ln + 1, 0);
      else m_doc->setCursor(ln, m_doc->line(ln).size());
      resetBlinkAndScroll();
      return true;
    }
    if (key == Qt::Key_D && !shift) {
      // Ctrl+D deletes current line.
      const std::size_t ln = m_doc->cursorLine();
      m_selAnchor = Pos{ln, 0};
      m_hasSelection = true;
      if (ln + 1 < m_doc->lineCount()) {
        m_doc->setCursor(ln + 1, 0);
      } else {
        m_doc->setCursor(ln, m_doc->line(ln).size());
        if (ln > 0) m_selAnchor = Pos{ln - 1, m_doc->line(ln - 1).size()};
      }
      deleteSelection();
      return true;
    }
    return false;
  }

  // Alt+Up / Alt+Down: move current line up or down.
  if (mods.testFlag(Qt::AltModifier) && (key == Qt::Key_Up || key == Qt::Key_Down)) {
    const std::size_t ln = m_doc->cursorLine();
    const std::size_t target = (key == Qt::Key_Up)
        ? (ln > 0 ? ln - 1 : ln)
        : (ln + 1 < m_doc->lineCount() ? ln + 1 : ln);
    if (target != ln) {
      const std::size_t col = m_doc->cursorCol();
      const std::size_t lo = std::min(ln, target);
      const std::string a = m_doc->line(lo);
      const std::string b = m_doc->line(lo + 1);
      m_hasSelection = false;
      m_doc->replaceRange(lo, 0, lo + 1, b.size(), b + "\n" + a);
      const std::string& dst = m_doc->line(target);
      m_doc->setCursor(target, utf8AlignToBoundary(dst, std::min(col, dst.size())));
      notifyEdited();
    }
    return true;
  }

  switch (key) {
  case Qt::Key_Left:
    beginShiftSel();
    m_doc->moveLeft();
    resetBlinkAndScroll();
    return true;
  case Qt::Key_Right:
    beginShiftSel();
    m_doc->moveRight();
    resetBlinkAndScroll();
    return true;
  case Qt::Key_Up:
    beginShiftSel();
    m_doc->moveUp();
    resetBlinkAndScroll();
    return true;
  case Qt::Key_Down:
    beginShiftSel();
    m_doc->moveDown();
    resetBlinkAndScroll();
    return true;
  case Qt::Key_Home:
    beginShiftSel();
    m_doc->moveHome();
    resetBlinkAndScroll();
    return true;
  case Qt::Key_End:
    beginShiftSel();
    m_doc->moveEnd();
    resetBlinkAndScroll();
    return true;
  case Qt::Key_PageUp: {
    beginShiftSel();
    const std::size_t step = std::max<std::size_t>(1, visibleLineCount() - 2);
    const std::size_t next = (m_doc->cursorLine() > step) ? (m_doc->cursorLine() - step) : 0;
    m_doc->setCursor(next, m_doc->cursorCol());
    resetBlinkAndScroll();
    return true;
  }
  case Qt::Key_PageDown: {
    beginShiftSel();
    const std::size_t step = std::max<std::size_t>(1, visibleLineCount() - 2);
    const std::size_t next = std::min(m_doc->lineCount() - 1, m_doc->cursorLine() + step);
    m_doc->setCursor(next, m_doc->cursorCol());
    resetBlinkAndScroll();
    return true;
  }
  case Qt::Key_Backspace:
    if (hasSelection()) deleteSelection();
    else { m_doc->backspace(); notifyEdited(); }
    return true;
  case Qt::Key_Delete:
    if (hasSelection()) deleteSelection();
    else { m_doc->deleteForward(); notifyEdited(); }
    return true;
  case Qt::Key_Return:
  case Qt::Key_Enter: {
    if (hasSelection()) {
      Pos a = m_selAnchor;
      Pos b{m_doc->cursorLine(), m_doc->cursorCol()};
      if (b < a) std::swap(a, b);
      const std::string& startLine = m_doc->line(a.line);
      std::string indent;
      const std::size_t limit = std::min(a.col, startLine.size());
      for (std::size_t k = 0; k < limit && (startLine[k] == ' ' || startLine[k] == '\t'); ++k) {
        indent.push_back(startLine[k]);
      }
      m_doc->replaceRange(a.line, a.col, b.line, b.col, "\n" + indent);
      m_hasSelection = false;
    } else {
      // EditorCore::insertNewline() already copies leading indentation up to cursorCol.
      m_doc->insertNewline();
    }
    notifyEdited();
    return true;
  }
  case Qt::Key_Backtab: {
    const std::size_t ln = m_doc->cursorLine();
    const std::string& line = m_doc->line(ln);
    std::size_t remove = 0;
    if (!line.empty() && line[0] == '\t') remove = 1;
    else {
      while (remove < 2 && remove < line.size() && line[remove] == ' ') ++remove;
    }
    if (remove > 0) {
      const std::size_t prevCol = m_doc->cursorCol();
      m_hasSelection = false;
      m_doc->deleteRange(ln, 0, ln, remove);
      m_doc->setCursor(ln, prevCol > remove ? prevCol - remove : 0);
      notifyEdited();
    }
    return true;
  }
  case Qt::Key_Tab:
    replaceSelectionOrInsert("  ");
    notifyEdited();
    return true;
  default:
    break;
  }

  if (!text.isEmpty() && !mods.testFlag(Qt::AltModifier)) {
    const QChar c = text.at(0);
    if (c.isPrint() || c == QLatin1Char('\t')) {
      replaceSelectionOrInsert(text.toStdString());
      notifyEdited();
      return true;
    }
  }
  return false;
}

void CodeCanvas::ensureCursorVisible() {
  if (!m_doc || height() <= 0.0) return;
  const qreal lh = lineHeight();
  const qreal cy = topPad() + static_cast<qreal>(m_doc->cursorLine()) * lh;
  if (cy < m_scrollY + topPad()) {
    m_scrollY = std::max(0.0, cy - topPad());
  } else if (cy + lh > m_scrollY + height() - Tokens::Space::Xxl) {
    m_scrollY = std::max(0.0, cy + lh - height() + Tokens::Space::Xxl);
  }
  if (width() > 0.0) {
    const qreal gx = gutterWidth();
    const qreal textViewW = std::max<qreal>(1.0, width() - gx);
    const std::string& raw = m_doc->line(m_doc->cursorLine());
    const std::size_t col = std::min(m_doc->cursorCol(), raw.size());
    const QString pre = QString::fromUtf8(raw.data(), static_cast<qsizetype>(col));
    const QFontMetricsF fm(codeFont());
    const qreal cursorRelX = fm.horizontalAdvance(pre);
    const qreal hMargin = std::min<qreal>(Tokens::Space::Hero, textViewW * 0.25);
    if (cursorRelX < m_scrollX + hMargin) {
      m_scrollX = std::max(0.0, cursorRelX - hMargin);
    } else if (cursorRelX > m_scrollX + textViewW - hMargin) {
      m_scrollX = std::max(0.0, cursorRelX - textViewW + hMargin);
    }
  }
  clampScroll();
}

void CodeCanvas::markDirty() {
  m_texDirty = true;
  syncCaretItem();
  update();
}

void CodeCanvas::updateBlinkState() {
  QQuickWindow* w = window();
  const bool active = isVisible() && hasActiveFocus() && w && w->isActive() &&
                      w->visibility() != QWindow::Minimized && w->visibility() != QWindow::Hidden;
  if (active) {
    if (!m_blinkTimer->isActive()) {
      m_caretOn = true;
      m_blinkTimer->start();
    }
  } else {
    if (m_blinkTimer->isActive()) m_blinkTimer->stop();
    m_caretOn = false;
  }
  syncCaretItem();
}

void CodeCanvas::geometryChange(const QRectF& newGeo, const QRectF& oldGeo) {
  QQuickItem::geometryChange(newGeo, oldGeo);
  if (newGeo.size() != oldGeo.size()) {
    clampScroll();
    markDirty();
  }
}

void CodeCanvas::itemChange(ItemChange change, const ItemChangeData& value) {
  QQuickItem::itemChange(change, value);
  if (change == ItemSceneChange) {
    if (m_windowConn) disconnect(m_windowConn);
    if (m_visConn) disconnect(m_visConn);
    if (value.window) {
      m_windowConn = connect(value.window, &QWindow::activeChanged, this, &CodeCanvas::updateBlinkState);
      m_visConn = connect(value.window, &QWindow::visibilityChanged, this, &CodeCanvas::updateBlinkState);
    }
  }
  if (change == ItemDevicePixelRatioHasChanged || change == ItemSceneChange) {
    if (window()) m_dpr = window()->effectiveDevicePixelRatio();
    markDirty();
    updateBlinkState();
  } else if (change == ItemActiveFocusHasChanged || change == ItemVisibleHasChanged) {
    updateBlinkState();
  }
}

void CodeCanvas::wheelEvent(QWheelEvent* ev) {
  if (!m_doc) return;
  const QPoint px = ev->pixelDelta();
  const QPoint ang = ev->angleDelta();
  const qreal dy = !px.isNull() ? -px.y() : -(static_cast<qreal>(ang.y()) / 120.0) * (lineHeight() * 3.0);
  const qreal dx = !px.isNull() ? -px.x() : -(static_cast<qreal>(ang.x()) / 120.0) * 40.0;
  m_scrollY += dy;
  m_scrollX = std::max(0.0, m_scrollX + dx);
  clampScroll();
  markDirty();
  ev->accept();
}

void CodeCanvas::mousePressEvent(QMouseEvent* ev) {
  if (!m_doc) return;
  forceActiveFocus();
  if (ev->button() == Qt::RightButton) {
    if (m_onContextMenu) m_onContextMenu(mapToScene(ev->position()));
    ev->accept();
    return;
  }
  const Pos p = hitTest(ev->position());
  if (ev->modifiers().testFlag(Qt::ShiftModifier)) {
    if (!m_hasSelection) {
      m_selAnchor = Pos{m_doc->cursorLine(), m_doc->cursorCol()};
      m_hasSelection = true;
    }
  } else {
    m_selAnchor = p;
    m_hasSelection = false;
  }
  m_doc->setCursor(p.line, p.col);
  m_dragging = true;
  m_caretOn = true;
  updateBlinkState();
  if (m_onCursorChanged) m_onCursorChanged();
  markDirty();
  ev->accept();
}

void CodeCanvas::mouseMoveEvent(QMouseEvent* ev) {
  if (!m_dragging || !m_doc) return;
  const Pos p = hitTest(ev->position());
  m_doc->setCursor(p.line, p.col);
  m_hasSelection = (p != m_selAnchor);
  ensureCursorVisible();
  if (m_onCursorChanged) m_onCursorChanged();
  markDirty();
  ev->accept();
}

void CodeCanvas::mouseReleaseEvent(QMouseEvent* ev) {
  m_dragging = false;
  ev->accept();
}

void CodeCanvas::mouseDoubleClickEvent(QMouseEvent* ev) {
  if (!m_doc) return;
  const Pos p = hitTest(ev->position());
  const std::string& ln = m_doc->line(p.line);
  std::size_t s = utf8AlignToBoundary(ln, p.col);
  std::size_t e = s;
  if (s < ln.size() && isWordCodepoint(utf8DecodeAt(ln, s))) {
    while (s > 0) {
      const std::size_t prev = utf8PrevCodepoint(ln, s);
      if (!isWordCodepoint(utf8DecodeAt(ln, prev))) break;
      s = prev;
    }
    while (e < ln.size() && isWordCodepoint(utf8DecodeAt(ln, e))) {
      e = utf8NextCodepoint(ln, e);
    }
  } else if (s > 0) {
    const std::size_t prev = utf8PrevCodepoint(ln, s);
    if (isWordCodepoint(utf8DecodeAt(ln, prev))) {
      s = prev;
      while (s > 0) {
        const std::size_t p2 = utf8PrevCodepoint(ln, s);
        if (!isWordCodepoint(utf8DecodeAt(ln, p2))) break;
        s = p2;
      }
    }
  }
  m_selAnchor = Pos{p.line, s};
  m_doc->setCursor(p.line, e);
  m_hasSelection = (e > s);
  if (m_onCursorChanged) m_onCursorChanged();
  markDirty();
  ev->accept();
}

QSGNode* CodeCanvas::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) {
  const int logW = static_cast<int>(std::ceil(width()));
  const int logH = static_cast<int>(std::ceil(height()));
  if (logW <= 0 || logH <= 0 || !window()) {
    delete oldNode;
    return nullptr;
  }

  auto* node = static_cast<QSGImageNode*>(oldNode);
  if (!node) {
    node = window()->createImageNode();
    node->setOwnsTexture(true);
    node->setFiltering(QSGTexture::Nearest);
    m_texDirty = true;
  }

  const qreal dpr = window()->effectiveDevicePixelRatio();
  if (!qFuzzyCompare(m_dpr, dpr)) {
    m_dpr = dpr;
    m_texDirty = true;
  }
  const int pw = std::max(1, static_cast<int>(std::lround(width() * m_dpr)));
  const int ph = std::max(1, static_cast<int>(std::lround(height() * m_dpr)));
  const QPointF scenePos = mapToScene(QPointF(0.0, 0.0));
  const qreal snapDx = (std::round(scenePos.x() * m_dpr) - scenePos.x() * m_dpr) / m_dpr;
  const qreal snapDy = (std::round(scenePos.y() * m_dpr) - scenePos.y() * m_dpr) / m_dpr;
  node->setRect(QRectF(snapDx, snapDy, static_cast<qreal>(pw) / m_dpr, static_cast<qreal>(ph) / m_dpr));

  if (m_texDirty) {
    QImage img(pw, ph, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(m_dpr);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    paintEditor(p);
    p.end();

    if (QSGTexture* tex = window()->createTextureFromImage(img)) {
      node->setTexture(tex);
      m_texDirty = false;
    } else {
      delete node;
      return nullptr;
    }
  }
  return node;
}

QFont CodeCanvas::codeFont() const {
  QFont f(Theme::instance().monoFontFamily());
  f.setStyleHint(QFont::Monospace);
  f.setPixelSize(m_fontPx);
  return f;
}

qreal CodeCanvas::lineHeight() const { return std::round(m_fontPx * 1.68); }
qreal CodeCanvas::topPad() const { return Tokens::Space::Lg; }

qreal CodeCanvas::gutterWidth() const {
  if (!m_showLineNumbers || !m_doc) return Tokens::Space::Xxl;
  const int digits = std::max(3, static_cast<int>(std::to_string(m_doc->lineCount()).size()));
  return Tokens::Space::Xl + digits * (m_fontPx * 0.62) + Tokens::Space::Lg;
}

std::size_t CodeCanvas::visibleLineCount() const {
  return std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(height() / lineHeight())));
}

void CodeCanvas::clampScroll() {
  if (!m_doc) { m_scrollY = 0.0; return; }
  const qreal contentH = topPad() * 2.0 + static_cast<qreal>(m_doc->lineCount()) * lineHeight() + Tokens::Space::Hero * 2.5;
  const qreal maxY = std::max(0.0, contentH - height());
  m_scrollY = std::clamp(m_scrollY, 0.0, maxY);
}

void CodeCanvas::syncCaretItem() {
  if (!m_caretItem) return;
  if (!m_doc || !m_caretOn || width() <= 0.0 || height() <= 0.0) {
    m_caretItem->setVisible(false);
    return;
  }
  const qreal lh = lineHeight();
  const qreal y = topPad() + static_cast<qreal>(m_doc->cursorLine()) * lh - m_scrollY;
  if (y + lh < 0.0 || y > height()) {
    m_caretItem->setVisible(false);
    return;
  }
  const qreal gx = gutterWidth();
  const std::string raw = m_doc->line(m_doc->cursorLine());
  const QString qline = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
  const int utf16Col = utf8ByteToUtf16(raw, m_doc->cursorCol());
  QTextLayout layout(qline);
  buildSingleLineLayout(layout, codeFont());
  qreal relX = 0.0;
  if (layout.lineCount() > 0) {
    relX = layout.lineAt(0).cursorToX(utf16Col);
  }
  const qreal cx = gx + relX - m_scrollX;
  if (cx < gx - Tokens::Border::Ring || cx > width()) {
    m_caretItem->setVisible(false);
    return;
  }
  const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : m_dpr;
  const qreal caretX = snapPhys(cx, dpr);
  const qreal caretY = snapPhys(y + Tokens::Space::Xxs + 1.0, dpr);
  const qreal caretW = std::max(1.0 / dpr, snapPhys(Tokens::Border::Ring, dpr));
  const qreal caretH = std::max<qreal>(Tokens::Space::Xs, snapPhys(lh - (Tokens::Space::Xxs + 1.0) * 2.0, dpr));
  m_caretItem->setPosition(QPointF(caretX, caretY));
  m_caretItem->setSize(QSizeF(caretW, caretH));
  m_caretItem->setVisible(true);
}

void CodeCanvas::resetBlinkAndScroll() {
  m_caretOn = true;
  if (m_blinkTimer->isActive()) m_blinkTimer->start();
  else updateBlinkState();
  ensureCursorVisible();
  if (m_onCursorChanged) m_onCursorChanged();
  markDirty();
}

void CodeCanvas::notifyEdited() {
  m_caretOn = true;
  if (m_blinkTimer->isActive()) m_blinkTimer->start();
  else updateBlinkState();
  ensureCursorVisible();
  if (m_onTextChanged) m_onTextChanged();
  if (m_onCursorChanged) m_onCursorChanged();
  markDirty();
}

CodeCanvas::Pos CodeCanvas::hitTest(const QPointF& pt) const {
  if (!m_doc || m_doc->lineCount() == 0) return {};
  const qreal lh = lineHeight();
  const qreal relY = pt.y() + m_scrollY - topPad();
  const std::size_t ln = static_cast<std::size_t>(
      std::clamp<long long>(static_cast<long long>(std::floor(relY / lh)), 0,
                            static_cast<long long>(m_doc->lineCount()) - 1));
  const std::string lineUtf8 = m_doc->line(ln);
  const QString qline = QString::fromUtf8(lineUtf8.data(), static_cast<qsizetype>(lineUtf8.size()));
  const qreal targetX = std::max(0.0, pt.x() - gutterWidth() + m_scrollX);
  QTextLayout layout(qline);
  buildSingleLineLayout(layout, codeFont());
  int bestChar = 0;
  if (layout.lineCount() > 0) {
    bestChar = layout.lineAt(0).xToCursor(targetX, QTextLine::CursorBetweenCharacters);
  }
  const QByteArray prefixUtf8 = qline.left(bestChar).toUtf8();
  return Pos{ln, std::min(static_cast<std::size_t>(prefixUtf8.size()), lineUtf8.size())};
}

void CodeCanvas::paintEditor(QPainter& p) {
  if (!m_doc) return;
  const bool dark = Theme::instance().isDark();
  const QFont font = codeFont();
  const QFontMetricsF fm(font);
  const qreal lh = lineHeight();
  const qreal gx = gutterWidth();
  const qreal lineTextTopOffset = (lh - fm.height()) * 0.5;

  const std::size_t totalLines = m_doc->lineCount();
  const std::size_t firstLine = static_cast<std::size_t>(
      std::max<long long>(0, static_cast<long long>(std::floor((m_scrollY - topPad()) / lh))));
  const std::size_t lastLine = std::min(totalLines, firstLine + visibleLineCount() + 2);

  Pos selStart{}, selEnd{};
  const bool hasSel = hasSelection();
  if (hasSel) {
    selStart = m_selAnchor;
    selEnd = Pos{m_doc->cursorLine(), m_doc->cursorCol()};
    if (selEnd < selStart) std::swap(selStart, selEnd);
  }

  QColor activeLineBg = resolveColor(ColorRole::HoverOverlay);
  activeLineBg.setAlpha(dark ? 9 : 8);
  QColor selBg = resolveColor(ColorRole::Accent);
  selBg.setAlpha(dark ? 78 : 56);
  QColor matchBg = resolveColor(ColorRole::Accent);
  matchBg.setAlpha(dark ? 60 : 42);
  const QColor gutterColor = resolveColor(ColorRole::TextSubtle);
  const QColor gutterActive = resolveColor(ColorRole::TextSecondary);
  const QColor plainColor = resolveColor(ColorRole::Text);

  p.setFont(font);
  const std::string& lang = m_doc->language();

  for (std::size_t ln = firstLine; ln < lastLine; ++ln) {
    const qreal y = topPad() + static_cast<qreal>(ln) * lh - m_scrollY;
    const std::string raw = m_doc->line(ln);
    const QString qline = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));

    // Subtle active-line wash
    if (ln == m_doc->cursorLine()) {
      p.fillRect(QRectF(0.0, y, width(), lh), activeLineBg);
    }

    // Line number in gutter
    if (m_showLineNumbers) {
      p.setPen(ln == m_doc->cursorLine() ? gutterActive : gutterColor);
      p.drawText(QRectF(0.0, y, gx - Tokens::Space::Lg, lh), Qt::AlignRight | Qt::AlignVCenter,
                 QString::number(ln + 1));
    }

    p.save();
    p.setClipRect(QRectF(gx - Tokens::Space::Xxs, y, std::max(0.0, width() - gx + Tokens::Space::Xxs), lh));

    // Shape line once via HarfBuzz/BiDi-aware QTextLayout
    QTextLayout layout(qline);
    buildSingleLineLayout(layout, font);
    const bool hasLayoutLine = (layout.lineCount() > 0);
    const QTextLine tl = hasLayoutLine ? layout.lineAt(0) : QTextLine{};

    // Find highlights (binary-search to line `ln` for O(log M))
    if (!m_matches.empty() && hasLayoutLine) {
      auto it = std::lower_bound(
          m_matches.begin(), m_matches.end(), ln,
          [](const lerpos::editor::FindMatch& m, std::size_t target) { return m.line < target; });
      for (; it != m_matches.end() && it->line == ln; ++it) {
        const std::size_t mi = static_cast<std::size_t>(it - m_matches.begin());
        const int u0 = utf8ByteToUtf16(raw, it->col);
        const int u1 = utf8ByteToUtf16(raw, it->col + it->length);
        const qreal xa = tl.cursorToX(u0);
        const qreal xb = tl.cursorToX(u1);
        const qreal x0 = gx + std::min(xa, xb) - m_scrollX;
        const qreal sw = std::max<qreal>(Tokens::Space::Xs, std::abs(xb - xa));
        p.setBrush(matchBg);
        p.setPen(static_cast<int>(mi) == m_activeMatch
                     ? QPen(resolveColor(ColorRole::Accent), Tokens::Border::Hairline)
                     : Qt::NoPen);
        p.drawRoundedRect(QRectF(x0, y + Tokens::Space::Xxs, sw, lh - Tokens::Space::Xs),
                          Tokens::Radius::Xs, Tokens::Radius::Xs);
      }
    }

    // Selection highlight
    if (hasSel && ln >= selStart.line && ln <= selEnd.line && hasLayoutLine) {
      const std::size_t c0 = (ln == selStart.line) ? std::min(selStart.col, raw.size()) : 0;
      const std::size_t c1 = (ln == selEnd.line) ? std::min(selEnd.col, raw.size()) : raw.size();
      const int u0 = utf8ByteToUtf16(raw, c0);
      const int u1 = utf8ByteToUtf16(raw, c1);
      const qreal xa = tl.cursorToX(u0);
      const qreal xb = tl.cursorToX(u1);
      const qreal x0 = gx + std::min(xa, xb) - m_scrollX;
      const qreal sw = (ln < selEnd.line)
          ? std::max<qreal>(std::abs(xb - xa) + Tokens::Space::Sm, Tokens::Space::Sm)
          : std::abs(xb - xa);
      if (sw > 0.0) {
        p.fillRect(QRectF(x0, y + 1.0, sw, lh - Tokens::Space::Xxs), selBg);
      }
    }

    // HarfBuzz/BiDi shaped text with KF6::SyntaxHighlighting format ranges
    if (!qline.isEmpty() && hasLayoutLine) {
      QList<QTextLayout::FormatRange> formats;
      if (m_syntaxHighlight && lang != "Plain Text") {
        const auto spans = m_doc->highlightLine(ln);
        formats.reserve(static_cast<qsizetype>(spans.size()));
        for (const auto& sp : spans) {
          if (sp.length == 0 || sp.start >= raw.size()) continue;
          const int u0 = utf8ByteToUtf16(raw, sp.start);
          const int u1 = utf8ByteToUtf16(raw, std::min(raw.size(), sp.start + sp.length));
          if (u1 <= u0) continue;
          QTextLayout::FormatRange fr;
          fr.start = u0;
          fr.length = u1 - u0;
          fr.format.setForeground(tokenColor(sp.kind, dark));
          if (sp.kind == lerpos::editor::TokenKind::Comment) {
            fr.format.setFontItalic(true);
          }
          formats.push_back(fr);
        }
      }
      p.setPen(plainColor);
      layout.draw(&p, QPointF(gx - m_scrollX, y + lineTextTopOffset), formats);
    }

    p.restore();
  }

  // Minimal overlay scrollbar
  const qreal contentH = topPad() * 2.0 + static_cast<qreal>(totalLines) * lh + Tokens::Space::Hero * 2.5;
  if (contentH > height() + 1.0) {
    const qreal ratio = height() / contentH;
    const qreal thumbH = std::max<qreal>(Tokens::Scrollbar::MinThumb, height() * ratio);
    const qreal maxY = contentH - height();
    const qreal thumbY = (maxY > 0.0)
        ? (m_scrollY / maxY) * (height() - thumbH - Tokens::Space::Sm) + Tokens::Space::Xs
        : Tokens::Space::Xs;
    p.setPen(Qt::NoPen);
    p.setBrush(resolveColor(ColorRole::ScrollThumb));
    p.drawRoundedRect(QRectF(width() - Tokens::Scrollbar::Width - Tokens::Scrollbar::Margin, thumbY,
                             Tokens::Scrollbar::Width, thumbH),
                      Tokens::Scrollbar::Radius, Tokens::Scrollbar::Radius);
  }
}

} // namespace lerpos::editor::ui
