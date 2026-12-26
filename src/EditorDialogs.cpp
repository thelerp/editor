#include "EditorApp.hpp"
#include <lerp/kit/UI.hpp>

#include <QDir>
#include <QFileInfo>
#include <QPointer>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <utility>

namespace lerp::editor::ui {

using namespace lerp::kit;
namespace T = lerp::kit::Tokens;
namespace ui = lerp::kit::ui;

const std::vector<QString>& EditorApp::supportedLanguages() {
  static const std::vector<QString> langs = {
      QStringLiteral("Plain Text"), QStringLiteral("C++"), QStringLiteral("C"),
      QStringLiteral("QML"), QStringLiteral("JavaScript"), QStringLiteral("TypeScript"),
      QStringLiteral("Python"), QStringLiteral("Rust"), QStringLiteral("Shell"),
      QStringLiteral("CMake"), QStringLiteral("JSON"), QStringLiteral("TOML"),
      QStringLiteral("YAML"), QStringLiteral("Desktop / INI"), QStringLiteral("HTML / XML"),
      QStringLiteral("Markdown"), QStringLiteral("CSS"),
  };
  return langs;
}

ComboRow* EditorApp::makeLanguageComboRow(const QString& title) {
  std::vector<QString> langs = supportedLanguages();
  const QString curLang = QString::fromStdString(m_session.activeDoc().language());
  int selectedIdx = 0;
  bool found = false;
  for (int i = 0; i < static_cast<int>(langs.size()); ++i) {
    if (langs[static_cast<std::size_t>(i)].compare(curLang, Qt::CaseInsensitive) == 0) {
      selectedIdx = i;
      found = true;
      break;
    }
  }
  if (!found && !curLang.isEmpty()) {
    langs.push_back(curLang);
    selectedIdx = static_cast<int>(langs.size()) - 1;
  }
  return ui::ComboRow(title)
      .icon(IconId::FolderCode)
      .options(langs)
      .selectedIndex(selectedIdx)
      .onChanged([this, langs](int idx) {
        if (idx >= 0 && idx < static_cast<int>(langs.size())) {
          m_session.activeDoc().setLanguage(langs[static_cast<std::size_t>(idx)].toStdString());
          m_canvas->markDirty();
          syncWhisper();
        }
      });
}

// Menus, Preferences Sheet & About Dialog

void EditorApp::openFileMenuAt(QQuickItem* anchor) {
  std::vector<MenuItem> items;
  const auto& curDoc = m_session.activeDoc();
  items.push_back({formatDirDisplay(curDoc.filePath()), {}, IconId::Folder, false, false, false, false, {}});
  items.push_back(MenuItem::makeSeparator());
  items.push_back({QStringLiteral("Open File…"), QStringLiteral("Ctrl+O"), IconId::Folder, false, false, true, false,
                   [this]() { promptOpenPath(); }});
  items.push_back({QStringLiteral("New Document"), QStringLiteral("Ctrl+N"), IconId::Plus, false, false, true, false,
                   [this]() { m_session.newTab(); bindActiveDocument(); }});
  items.push_back({QStringLiteral("Save"), QStringLiteral("Ctrl+S"), IconId::Save, false, false, true, false,
                   [this]() { saveCurrent(); }});
  if (!m_recentFiles.empty()) {
    items.push_back(MenuItem::makeSeparator());
    for (const QString& p : m_recentFiles) {
      const QFileInfo fi(p);
      items.push_back({fi.fileName(), formatDirDisplay(std::filesystem::path(p.toStdString())),
                       IconId::FileText, false, false, true, false,
                       [this, p]() { openFilePath(p); }});
    }
  }
  const QPointF pos = anchor
      ? anchor->mapToScene(QPointF(0.0, anchor->height() + Tokens::Space::Xs))
      : QPointF(Tokens::Space::Lg, Tokens::ControlSize::HeaderTall);
  showContextMenu(m_win, pos, items, 270.0);
}

void EditorApp::openPreferencesSheet() {
  FlexItem* body =
      ui::VStack()
          .spacing(T::Space::Md)
          .children(
              ui::PreferencesGroup(QStringLiteral("Display & Editing"))
                  .rows(
                      ui::SwitchRow(QStringLiteral("Line Numbers"))
                          .icon(IconId::Hash)
                          .subtitle(QStringLiteral("Show line numbers in the left gutter"))
                          .checked(m_canvas->showLineNumbers())
                          .onToggled([this](bool on) { m_canvas->setShowLineNumbers(on); }),
                      ui::SwitchRow(QStringLiteral("Syntax Highlighting"))
                          .icon(IconId::Sparkles)
                          .subtitle(QStringLiteral("Colorize language keywords and literals"))
                          .checked(m_canvas->syntaxHighlight())
                          .onToggled([this](bool on) { m_canvas->setSyntaxHighlight(on); }),
                      ui::SpinRow(QStringLiteral("Editor Font Size"))
                          .icon(IconId::Type)
                          .range(10.0, 28.0)
                          .step(1.0)
                          .unitSuffix(QStringLiteral(" px"))
                          .value(static_cast<double>(m_canvas->fontSizePx()))
                          .onValueChanged([this](double v) {
                            m_canvas->setFontSizePx(static_cast<int>(std::lround(v)));
                          }),
                      makeLanguageComboRow(QStringLiteral("Syntax Language"))));

  showBottomSheet(m_win, {
      .title = QStringLiteral("Editor Preferences"),
      .content = body,
      .maxWidth = 500.0,
      .maxHeight = 420.0,
      .onDismiss = [self = QPointer<EditorApp>(this)]() {
        if (auto* raw = self.data(); raw && raw->m_canvas) raw->m_canvas->forceActiveFocus();
      },
  });
}

void EditorApp::openInfoSheet() {
  const auto& doc = m_session.activeDoc();
  const auto st = doc.stats();

  FlexItem* body =
      ui::VStack()
          .spacing(T::Space::Md)
          .children(
              ui::PreferencesGroup(QStringLiteral("Document Details"))
                  .rows(
                      ui::ActionRow(QStringLiteral("Location"))
                          .icon(IconId::Folder)
                          .subtitle(formatDirDisplay(doc.filePath())),
                      ui::ActionRow(QStringLiteral("Statistics"))
                          .icon(IconId::FileText)
                          .subtitle(QStringLiteral("%1 lines  ·  %2 words  ·  %3 characters")
                                        .arg(st.lines)
                                        .arg(st.words)
                                        .arg(st.chars)),
                      ui::ActionRow(QStringLiteral("Encoding"))
                          .icon(IconId::Info)
                          .subtitle(QStringLiteral("UTF-8 · LF")),
                      makeLanguageComboRow(QStringLiteral("Syntax Highlighting"))));

  showBottomSheet(m_win, {
      .title = QStringLiteral("Document Info"),
      .content = body,
      .maxWidth = 480.0,
      .maxHeight = 420.0,
      .onDismiss = [self = QPointer<EditorApp>(this)]() {
        if (auto* raw = self.data(); raw && raw->m_canvas) raw->m_canvas->forceActiveFocus();
      },
  });
}

void EditorApp::openMainMenu() {
  const QPointF pos = m_menuBtn->mapToScene(QPointF(-212.0, m_menuBtn->height() + Tokens::Space::Xs));
  showContextMenu(m_win, pos, {
      {QStringLiteral("Open File…"), QStringLiteral("Ctrl+O"), IconId::Folder, false, false, true, false,
       [this]() { promptOpenPath(); }},
      {QStringLiteral("Save"), QStringLiteral("Ctrl+S"), IconId::Save, false, false, true, false,
       [this]() { saveCurrent(); }},
      {QStringLiteral("Save As…"), QStringLiteral("Ctrl+Shift+S"), IconId::Save, false, false, true, false,
       [this]() { promptSaveAs(); }},
      MenuItem::makeSeparator(),
      {QStringLiteral("Find…"), QStringLiteral("Ctrl+F"), IconId::Search, m_findOpen, false, true, false,
       [this]() { openFindBar(false); }},
      {QStringLiteral("Find & Replace…"), QStringLiteral("Ctrl+H"), IconId::Search, false, false, true, false,
       [this]() { openFindBar(true); }},
      {QStringLiteral("Document Info & Syntax"), {}, IconId::Info, false, false, true, false,
       [this]() { openInfoSheet(); }},
      MenuItem::makeSeparator(),
      {QStringLiteral("Preferences…"), QStringLiteral("Ctrl+,"), IconId::Sliders, false, false, true, false,
       [this]() { openPreferencesSheet(); }},
      {QStringLiteral("Line Numbers"), {}, IconId::Hash, m_canvas->showLineNumbers(), false, true, false,
       [this]() { m_canvas->setShowLineNumbers(!m_canvas->showLineNumbers()); }},
      {QStringLiteral("Syntax Highlighting"), {}, IconId::Sparkles, m_canvas->syntaxHighlight(), false, true, false,
       [this]() { m_canvas->setSyntaxHighlight(!m_canvas->syntaxHighlight()); }},
      MenuItem::makeSeparator(),
      {QStringLiteral("Zoom In"), QStringLiteral("Ctrl++"), IconId::ZoomIn, false, false, true, false,
       [this]() { m_canvas->setFontSizePx(m_canvas->fontSizePx() + 1); }},
      {QStringLiteral("Zoom Out"), QStringLiteral("Ctrl+-"), IconId::ZoomOut, false, false, true, false,
       [this]() { m_canvas->setFontSizePx(m_canvas->fontSizePx() - 1); }},
      {QStringLiteral("Keyboard Shortcuts"), QStringLiteral("F1"), IconId::Keyboard, false, false, true, false,
       [this]() { showShortcuts(); }},
      {QStringLiteral("About Text Editor"), {}, IconId::FileText, false, false, true, false,
       [this]() { showAbout(); }},
  }, 244.0);
}

void EditorApp::showAbout() {
  AboutDialogSpec spec;
  spec.icon = IconId::FileText;
  spec.applicationName = QStringLiteral("Text Editor");
  spec.version = QStringLiteral("1.0.0");
  spec.developerName = QStringLiteral("Lerp Desktop");
  spec.summary = QStringLiteral("Fast, native C++23 text editor built on LerpKit and KF6::SyntaxHighlighting.");
  spec.license = QStringLiteral("MIT");
  showAboutDialog(m_win, spec);
}

void EditorApp::openEditorContextMenu(QPointF pos) {
  const bool hasSel = m_canvas->hasSelection();
  showContextMenu(m_win, pos, {
      {QStringLiteral("Cut"), QStringLiteral("Ctrl+X"), IconId::Delete, false, false, hasSel, false,
       [this]() { m_canvas->cutSelection(); }},
      {QStringLiteral("Copy"), QStringLiteral("Ctrl+C"), IconId::Copy, false, false, hasSel, false,
       [this]() { m_canvas->copySelection(); }},
      {QStringLiteral("Paste"), QStringLiteral("Ctrl+V"), IconId::FileText, false, false, true, false,
       [this]() { m_canvas->pasteClipboard(); }},
      MenuItem::makeSeparator(),
      {QStringLiteral("Select All"), QStringLiteral("Ctrl+A"), IconId::CircleCheck, false, false, true, false,
       [this]() { m_canvas->selectAll(); }},
      {QStringLiteral("Find…"), QStringLiteral("Ctrl+F"), IconId::Search, false, false, true, false,
       [this]() { openFindBar(false); }},
  }, 190.0);
}

// Floating Find & Replace Bar

qreal EditorApp::replaceWrapWidth() const {
  return m_replaceField->implicitWidth() + Tokens::Space::Xs + m_repAllBtn->implicitWidth();
}

void EditorApp::openFindBar(bool withReplace) {
  const bool wasOpen = m_findOpen;
  m_findOpen = true;
  if (!wasOpen) {
    Motion::stop(m_replaceWrap, "motion_reveal_w");
    m_replaceWrap->setClip(false);
    m_replaceWrap->setFixedWidth(0.0);
    m_replaceWrap->setOpacity(1.0);
    m_replaceWrap->setVisibleInLayout(withReplace);
  } else {
    Motion::revealWidth(m_replaceWrap, withReplace, replaceWrapWidth(), nullptr, 180);
  }
  Motion::revealHeight(m_findWrap, true, findBarHeight(), 190);
  m_win->relayoutIfDirty(false);
  if (withReplace && wasOpen) m_replaceField->focusInput();
  else m_searchField->focusInput();
  runFind();
}

void EditorApp::closeFindBar() {
  m_findOpen = false;
  Motion::revealHeight(m_findWrap, false, findBarHeight(), 190);
  m_matches.clear();
  m_activeMatch = -1;
  m_searchField->setMatchCount(0, 0);
  m_canvas->setFindMatches({}, -1);
  m_canvas->forceActiveFocus();
}

void EditorApp::runFind() {
  const QString q = m_searchField->text();
  if (q.isEmpty()) {
    m_matches.clear();
    m_activeMatch = -1;
    m_searchField->setMatchCount(0, 0);
    m_canvas->setFindMatches({}, -1);
    return;
  }
  m_matches = m_session.activeDoc().findAll(q.toStdString(), false);
  m_activeMatch = m_matches.empty() ? -1 : 0;
  updateFindUi();
}

void EditorApp::stepMatch(int delta) {
  if (m_matches.empty()) return;
  const int n = static_cast<int>(m_matches.size());
  m_activeMatch = (m_activeMatch + delta + n) % n;
  updateFindUi();
}

void EditorApp::updateFindUi() {
  if (m_matches.empty()) {
    m_searchField->setMatchCount(0, 0);
  } else {
    m_searchField->setMatchCount(m_activeMatch + 1, static_cast<int>(m_matches.size()));
  }
  m_canvas->setFindMatches(m_matches, m_activeMatch);
}

void EditorApp::replaceAllNow() {
  const QString q = m_searchField->text();
  if (q.isEmpty()) return;
  const int count = m_session.activeDoc().replaceAll(q.toStdString(), m_replaceField->text().toStdString(), false);
  if (count > 0) {
    m_lastActiveDirty = m_session.activeDoc().dirty();
    syncHeader();
    syncTabBar();
    runFind();
  }
}

// Unsaved-Changes Close Guards & Modal Dialogs

bool EditorApp::handleWindowClose() {
  if (m_forceClose) return true;
  int dirtyCount = 0;
  std::size_t firstDirty = 0;
  for (std::size_t i = 0; i < m_session.tabCount(); ++i) {
    if (m_session.docAt(i).dirty()) {
      if (dirtyCount == 0) firstDirty = i;
      ++dirtyCount;
    }
  }
  if (dirtyCount == 0) return true;

  const QString body = (dirtyCount == 1)
      ? QStringLiteral("\"%1\" has unsaved edits. Save your changes before closing?")
            .arg(QString::fromStdString(m_session.docAt(firstDirty).title()))
      : QStringLiteral("%1 documents have unsaved edits. Save your changes before closing?")
            .arg(dirtyCount);

  showAlertDialog(m_win, {
      .icon = IconId::Save,
      .heading = QStringLiteral("Save Changes?"),
      .body = body,
      .responses = {
          {QStringLiteral("discard"), QStringLiteral("Discard"), RowTone::Destructive, false},
          {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
          {QStringLiteral("save"), QStringLiteral("Save"), RowTone::Suggested, true},
      },
      .onResponse = [this](const QString& id) {
        if (id == QLatin1String("discard")) {
          m_forceClose = true;
          m_win->close();
        } else if (id == QLatin1String("save")) {
          saveAllAndClose();
        }
      },
  });
  return false;
}

void EditorApp::requestCloseTab(std::size_t idx) {
  if (m_session.tabCount() <= 1) {
    syncTabBar();
    m_win->close();
    return;
  }
  if (idx < m_session.tabCount() && m_session.docAt(idx).dirty()) {
    syncTabBar(); // Keep tab visible while user responds to alert
    const void* targetDocId = m_session.docAt(idx).id();
    const QString docTitle = QString::fromStdString(m_session.docAt(idx).title());
    showAlertDialog(m_win, {
        .icon = IconId::Save,
        .heading = QStringLiteral("Save Changes?"),
        .body = QStringLiteral("\"%1\" has unsaved edits. Save before closing this tab?").arg(docTitle),
        .responses = {
            {QStringLiteral("discard"), QStringLiteral("Discard"), RowTone::Destructive, false},
            {QStringLiteral("cancel"), QStringLiteral("Cancel"), RowTone::Default, false},
            {QStringLiteral("save"), QStringLiteral("Save"), RowTone::Suggested, true},
        },
        .onResponse = [self = QPointer<EditorApp>(this), targetDocId](const QString& id) {
          auto* raw = self.data();
          if (!raw) return;
          const auto curIdx = raw->findTabIndex(targetDocId);
          if (!curIdx) return;
          if (id == QLatin1String("discard")) {
            const bool closedActive = (*curIdx == raw->m_session.activeIndex());
            raw->m_session.closeTab(*curIdx);
            raw->bindActiveDocument(closedActive);
          } else if (id == QLatin1String("save")) {
            raw->m_session.selectTab(*curIdx);
            raw->bindActiveDocument();
            const void* activeId = raw->m_session.activeDoc().id();
            if (raw->m_session.activeDoc().filePath().empty()) {
              raw->promptSaveAs([self, activeId]() {
                auto* inner = self.data();
                if (!inner) return;
                if (const auto saveIdx = inner->findTabIndex(activeId)) {
                  const bool closedActive = (*saveIdx == inner->m_session.activeIndex());
                  inner->m_session.closeTab(*saveIdx);
                  inner->bindActiveDocument(closedActive);
                }
              });
            } else if (raw->saveCurrent()) {
              if (const auto saveIdx = raw->findTabIndex(activeId)) {
                const bool closedActive = (*saveIdx == raw->m_session.activeIndex());
                raw->m_session.closeTab(*saveIdx);
                raw->bindActiveDocument(closedActive);
              }
            }
          }
        },
    });
    return;
  }
  const bool closedActive = (idx == m_session.activeIndex());
  m_session.closeTab(idx);
  bindActiveDocument(closedActive);
}

void EditorApp::promptGoToLine() {
  InputDialogSpec spec;
  spec.title = QStringLiteral("Go to Line");
  spec.placeholder = QStringLiteral("Line number (1–%1)").arg(m_session.activeDoc().lineCount());
  spec.confirmLabel = QStringLiteral("Go");
  spec.width = 320.0;
  spec.onAccept = [this](const QString& raw) {
    bool ok = false;
    const int ln = raw.trimmed().toInt(&ok);
    if (!ok || ln < 1) return;
    const std::size_t clamped = std::min<std::size_t>(static_cast<std::size_t>(ln - 1),
                                                      m_session.activeDoc().lineCount() - 1);
    m_session.activeDoc().setCursor(clamped, 0);
    m_canvas->clearSelection();
    m_canvas->ensureCursorVisible();
    m_canvas->markDirty();
    m_canvas->forceActiveFocus();
    syncWhisper();
  };
  showInputDialog(m_win, spec);
}

void EditorApp::showShortcuts() {
  m_win->showShortcutsSheet(QStringLiteral("Text Editor"), {
      {QStringLiteral("Navigation & Editing"), {
          {QStringLiteral("Ctrl+Left / Right"), QStringLiteral("Move cursor by word")},
          {QStringLiteral("Ctrl+Home / End"), QStringLiteral("Jump to start / end of document")},
          {QStringLiteral("Ctrl+Backspace / Del"), QStringLiteral("Delete word backward / forward")},
          {QStringLiteral("Ctrl+D / Ctrl+L"), QStringLiteral("Delete line / Select line")},
          {QStringLiteral("Alt+Up / Down"), QStringLiteral("Move line up / down")},
          {QStringLiteral("Shift+Tab"), QStringLiteral("Unindent line")},
          {QStringLiteral("Ctrl+I"), QStringLiteral("Go to line")},
      }},
      {QStringLiteral("Files, Search & Tabs"), {
          {QStringLiteral("Ctrl+O / S / Shift+S"), QStringLiteral("Open / Save / Save As")},
          {QStringLiteral("Ctrl+F / H"), QStringLiteral("Find & Replace")},
          {QStringLiteral("F3 / Shift+F3"), QStringLiteral("Next / Previous match")},
          {QStringLiteral("Ctrl+T / W / Tab / Alt+1..9"), QStringLiteral("New / Close / Switch tabs")},
          {QStringLiteral("Ctrl+,"), QStringLiteral("Editor preferences")},
          {QStringLiteral("F11"), QStringLiteral("Toggle fullscreen")},
      }},
  });
}

void EditorApp::promptOpenPath() {
  const auto& curPath = m_session.activeDoc().filePath();
  FileChooserSpec spec;
  spec.mode = FileChooserMode::OpenFiles;
  spec.title = QStringLiteral("Open File");
  spec.acceptLabel = QStringLiteral("Open");
  spec.currentFolder = curPath.empty()
      ? QDir::homePath()
      : QString::fromStdString(curPath.parent_path().string());
  spec.filters = {
      {QStringLiteral("All Files"), {QStringLiteral("*")}},
      {QStringLiteral("Text & Code"),
       {QStringLiteral("*.txt"), QStringLiteral("*.md"), QStringLiteral("*.json"), QStringLiteral("*.yaml"),
        QStringLiteral("*.yml"), QStringLiteral("*.toml"), QStringLiteral("*.ini"), QStringLiteral("*.conf"),
        QStringLiteral("*.c"), QStringLiteral("*.h"), QStringLiteral("*.cpp"), QStringLiteral("*.hpp"),
        QStringLiteral("*.rs"), QStringLiteral("*.py"), QStringLiteral("*.js"), QStringLiteral("*.ts"),
        QStringLiteral("*.sh"), QStringLiteral("*.css"), QStringLiteral("*.html"), QStringLiteral("*.xml")}},
  };
  spec.onAccept = [self = QPointer<EditorApp>(this)](const QStringList& paths) {
    auto* raw = self.data();
    if (!raw) return;
    for (const QString& p : paths) raw->openFilePath(p);
  };
  showFileChooser(m_win, spec);
}

void EditorApp::promptSaveAs(std::function<void()> onSaved) {
  const auto& curPath = m_session.activeDoc().filePath();
  FileChooserSpec spec;
  spec.mode = FileChooserMode::SaveFile;
  spec.title = QStringLiteral("Save File As");
  spec.acceptLabel = QStringLiteral("Save");
  if (curPath.empty()) {
    spec.currentFolder = QDir::homePath();
    spec.currentName = QStringLiteral("untitled.txt");
  } else {
    spec.currentFolder = QString::fromStdString(curPath.parent_path().string());
    spec.currentName = QString::fromStdString(curPath.filename().string());
  }
  spec.onAccept = [self = QPointer<EditorApp>(this), onSaved = std::move(onSaved)](const QStringList& paths) {
    auto* raw = self.data();
    if (!raw || paths.isEmpty()) return;
    const QString& p = paths.first();
    const std::filesystem::path fsPath(p.toStdString());
    if (raw->m_session.activeDoc().saveToFile(fsPath)) {
      raw->recordKnownMtime(fsPath);
      raw->m_lastActiveDirty = raw->m_session.activeDoc().dirty();
      raw->recordRecentFile(p);
      raw->syncHeader();
      raw->syncTabBar();
      raw->syncWhisper();
      raw->m_noticeBanner->setRevealed(false);
      raw->m_canvas->markDirty();
      if (onSaved) onSaved();
    }
  };
  showFileChooser(m_win, spec);
}

} // namespace lerp::editor::ui
