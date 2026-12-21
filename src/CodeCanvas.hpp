#pragma once

#include "EditorCore.h"
#include "lerp/kit/LerpKit.hpp"

#include <QColor>
#include <QMetaObject>
#include <QPointF>
#include <QQuickItem>
#include <QString>
#include <QTimer>

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lerpos::editor::ui {

[[nodiscard]] std::size_t utf8CodepointColumn(const std::string& s, std::size_t byteCol) noexcept;

// Lightweight GPU Caret Item (Zero Full-Screen Re-Raster on 530ms Blink!)
class CaretItem final : public QQuickItem {
public:
  explicit CaretItem(QQuickItem* parent = nullptr);

  void setColor(const QColor& c);

protected:
  QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override;

private:
  QColor m_color;
};

// Custom HiDPI GPU-Rendered Syntax-Highlighted Code Canvas
class CodeCanvas final : public QQuickItem {
public:
  struct Pos {
    std::size_t line = 0;
    std::size_t col = 0; // byte offset in UTF-8 line
    bool operator==(const Pos&) const = default;
    bool operator<(const Pos& o) const {
      return line < o.line || (line == o.line && col < o.col);
    }
  };

  explicit CodeCanvas(QQuickItem* parent = nullptr);

  void setDocument(lerpos::editor::Document* doc);

  void setShowLineNumbers(bool show);
  [[nodiscard]] bool showLineNumbers() const noexcept { return m_showLineNumbers; }

  void setSyntaxHighlight(bool on);
  [[nodiscard]] bool syntaxHighlight() const noexcept { return m_syntaxHighlight; }

  void setFontSizePx(int px);
  [[nodiscard]] int fontSizePx() const noexcept { return m_fontPx; }

  void setFindMatches(std::vector<lerpos::editor::FindMatch> matches, int activeMatch);

  void setOnTextChanged(std::function<void()> cb) { m_onTextChanged = std::move(cb); }
  void setOnCursorChanged(std::function<void()> cb) { m_onCursorChanged = std::move(cb); }
  void setOnContextMenu(std::function<void(QPointF)> cb) { m_onContextMenu = std::move(cb); }

  void clearSelection() { m_hasSelection = false; }
  [[nodiscard]] bool hasSelection() const noexcept {
    return m_hasSelection && m_doc && (m_selAnchor != Pos{m_doc->cursorLine(), m_doc->cursorCol()});
  }

  void selectAll();
  [[nodiscard]] QString selectedText() const;
  void copySelection();
  void replaceSelectionOrInsert(std::string_view replacement);
  void deleteSelectionRaw();
  void deleteSelection();
  void cutSelection();
  void pasteClipboard();

  bool handleKey(int key, Qt::KeyboardModifiers mods, const QString& text);
  void ensureCursorVisible();
  void markDirty();
  void updateBlinkState();

protected:
  void geometryChange(const QRectF& newGeo, const QRectF& oldGeo) override;
  void itemChange(ItemChange change, const ItemChangeData& value) override;
  void wheelEvent(QWheelEvent* ev) override;
  void mousePressEvent(QMouseEvent* ev) override;
  void mouseMoveEvent(QMouseEvent* ev) override;
  void mouseReleaseEvent(QMouseEvent* ev) override;
  void mouseDoubleClickEvent(QMouseEvent* ev) override;
  QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override;

private:
  [[nodiscard]] QFont codeFont() const;
  [[nodiscard]] qreal lineHeight() const;
  [[nodiscard]] qreal topPad() const;
  [[nodiscard]] qreal gutterWidth() const;
  [[nodiscard]] std::size_t visibleLineCount() const;
  void clampScroll();
  void syncCaretItem();
  void resetBlinkAndScroll();
  void notifyEdited();
  [[nodiscard]] Pos hitTest(const QPointF& pt) const;
  void paintEditor(QPainter& p);

  lerpos::editor::Document* m_doc = nullptr;
  CaretItem* m_caretItem = nullptr;
  QTimer* m_blinkTimer = nullptr;
  QMetaObject::Connection m_windowConn;
  QMetaObject::Connection m_visConn;
  int m_fontPx = lerp::kit::Tokens::Type::Body;
  bool m_showLineNumbers = true;
  bool m_syntaxHighlight = true;
  bool m_caretOn = true;
  bool m_hasSelection = false;
  bool m_dragging = false;
  Pos m_selAnchor{};
  qreal m_scrollY = 0.0;
  qreal m_scrollX = 0.0;
  qreal m_dpr = 1.0;
  bool m_texDirty = true;

  std::vector<lerpos::editor::FindMatch> m_matches;
  int m_activeMatch = -1;
  std::function<void()> m_onTextChanged;
  std::function<void()> m_onCursorChanged;
  std::function<void(QPointF)> m_onContextMenu;
};

} // namespace lerpos::editor::ui
