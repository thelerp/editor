// Pure C++23 Lerp Text Editor on liblerpkit.
// Native LerpKit desktop architecture: tokenized Inset Sheet workspace, native TabBar,
// WindowTitle header, SearchField Find/Replace bar, read-only & external-change
// Banner, PreferencesGroup bottom sheets, and 3-way unsaved-changes AlertDialog.
#include "EditorApp.hpp"
#include "lerp/kit/AppEntry.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeySequence>
#include <QPointer>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lerpos::editor::ui {

using namespace lerp::kit;

QString formatDirDisplay(const std::filesystem::path& p) {
  if (p.empty()) return QStringLiteral("Unsaved Draft");
  QString dir = QString::fromStdString(p.parent_path().string());
  const QString home = QDir::homePath();
  if (dir == home) return QStringLiteral("~");
  if (dir.startsWith(home + QLatin1Char('/'))) {
    return QStringLiteral("~") + dir.mid(home.size());
  }
  return dir;
}

EditorApp::EditorApp(int argc, char* argv[], bool pluginMode)
    : m_pluginMode(pluginMode) {
  loadRecentFiles();

  WindowConfig cfg;
  cfg.title = QStringLiteral("Text Editor");
  cfg.appId = QStringLiteral("org.lerp.TextEditor");
  cfg.width = 920;
  cfg.height = 660;
  cfg.minWidth = 560;
  cfg.minHeight = 400;
  cfg.headerHeight = Tokens::ControlSize::Header;
  cfg.windowRadius = Tokens::Radius::Window;
  cfg.frameBgRole = ColorRole::WindowBg;
  m_win = new Window(cfg);
  if (m_pluginMode) setParent(m_win);

  buildUi();
  installShortcuts();

  connect(m_win, &QWindow::activeChanged, this, [this]() {
    if (m_win && m_win->isActive()) checkActiveDocumentStatus();
  });

  bool openedAny = false;
  for (int i = 1; i < argc; ++i) {
    if (!argv[i] || argv[i][0] == '\0' || argv[i][0] == '-') continue;
    QString p = QString::fromLocal8Bit(argv[i]);
    if (p.startsWith(QStringLiteral("file://"))) p = QUrl(p).toLocalFile();
    if (QFileInfo::exists(p) && !QFileInfo(p).isDir()) {
      if (openFilePath(p)) openedAny = true;
    }
  }
  if (!openedAny) {
    bindActiveDocument(false);
  }
  m_win->relayoutIfDirty(true);
  m_uiReady = true;
}

EditorApp::~EditorApp() {
  if (!m_pluginMode) {
    delete m_win;
    m_win = nullptr;
  }
}

void EditorApp::buildUi() {
  // HeaderBar: [Open] [New]   WindowTitle (filename + path)   [Find] [Menu] [Window Controls]
  m_win->headerBar()->setPadding(Tokens::Space::None, Tokens::Space::Md);
  m_win->headerLeft()->setSpacing(Tokens::Space::Xs);
  m_win->headerActions()->setSpacing(Tokens::Space::Xs);

  m_openBtn = makeIconButton(IconId::Folder, [this]() {
    openFileMenuAt(m_openBtn);
  }, Tokens::ControlSize::Sm, Tokens::Type::TitleSm, ButtonVariant::Ghost);
  m_win->headerLeft()->addChild(m_openBtn, 0.0);

  auto* newTabBtn = makeIconButton(IconId::Plus, [this]() {
    m_session.newTab();
    bindActiveDocument();
  }, Tokens::ControlSize::Sm, Tokens::Type::TitleSm, ButtonVariant::Ghost);
  m_win->headerLeft()->addChild(newTabBtn, 0.0);

  m_headerTitle = new WindowTitle();
  m_headerTitle->setAlign(FlexAlign::Center);
  m_headerTitle->setSubtitleElide(TextElide::Middle);
  m_win->headerCenter()->addChild(m_headerTitle, 1.0);

  // HeaderBar Right: Search + Overflow Menu
  auto* searchBtn = makeIconButton(IconId::Search, [this]() {
    if (m_findOpen) closeFindBar();
    else openFindBar(false);
  }, Tokens::ControlSize::Sm, Tokens::Type::TitleSm, ButtonVariant::Ghost);
  m_win->headerActions()->addChild(searchBtn, 0.0);

  m_menuBtn = makeIconButton(IconId::MoreVertical, [this]() {
    openMainMenu();
  }, Tokens::ControlSize::Sm, Tokens::Type::TitleSm, ButtonVariant::Ghost);
  m_win->headerActions()->addChild(m_menuBtn, 0.0);

  // Auto-Revealing Unified Capsule Tab Bar (shown only when 2+ tabs)
  m_tabBar = new TabBar();
  m_tabBar->setPadding(Tokens::Space::Xs, Tokens::Space::Sm);
  m_tabBar->setAutoHide(true);
  m_tabBar->setExternalModel(true);
  m_tabBar->setOnTabSelected([this](int idx, const QString&) {
    const auto i = static_cast<std::size_t>(idx);
    if (i < m_session.tabCount() && i != m_session.activeIndex()) {
      m_session.selectTab(i);
      bindActiveDocument();
    }
  });
  m_tabBar->setOnTabClosed([this](int idx, const QString&) {
    requestCloseTab(static_cast<std::size_t>(idx));
  });
  m_tabBar->setOnAddRequested([this]() {
    m_session.newTab();
    bindActiveDocument();
  });
  m_win->contentRoot()->addChild(m_tabBar, 0.0);

  // Outer Cradle -> Optional Banner + Soft Rounded SurfaceLow Document Sheet
  auto* cradle = new FlexItem(FlexDirection::Column);
  cradle->setBackground(ColorRole::WindowBg, Tokens::Radius::None);
  cradle->setPadding(Tokens::Space::Xs, Tokens::Space::Sm);
  cradle->setSpacing(Tokens::Space::Xs);
  m_win->contentRoot()->addChild(cradle, 1.0);

  // Notice Banner (read-only files, external file edits, or load errors)
  m_noticeBanner = new Banner();
  m_noticeBanner->setDismissible(true);
  m_noticeBanner->setRevealed(false);
  cradle->addChild(m_noticeBanner, 0.0);

  auto* sheet = new FlexItem(FlexDirection::Column);
  sheet->setBackground(ColorRole::SurfaceLow, Tokens::Radius::Card);
  sheet->setClip(true);
  sheet->setOnDrop([this](const QList<QUrl>& urls, Qt::DropAction) {
    for (const QUrl& u : urls) {
      if (!u.isLocalFile()) continue;
      const QString p = u.toLocalFile();
      if (QFileInfo::exists(p) && !QFileInfo(p).isDir()) openFilePath(p);
    }
  });
  cradle->addChild(sheet, 1.0);

  // Floating Find & Replace Bar Using Native SearchField
  m_findWrap = new FlexItem(FlexDirection::Row);
  m_findWrap->setPadding(Tokens::Space::Sm, Tokens::Space::Md);
  m_findWrap->setAlign(FlexAlign::Center);
  m_findWrap->setVisibleInLayout(false);
  m_findWrap->addChild(new Spacer(), 1.0);

  auto* findBar = new FlexItem(FlexDirection::Row);
  findBar->setBackground(ColorRole::PopoverBg, Tokens::Radius::Lg);
  findBar->setPadding(Tokens::Space::Xs, Tokens::Space::Sm);
  findBar->setSpacing(Tokens::Space::Sm);
  findBar->setAlign(FlexAlign::Center);

  m_searchField = new SearchField();
  m_searchField->setPlaceholder(QStringLiteral("Find…"));
  m_searchField->setShowNavigation(true);
  m_searchField->setShowZeroMatches(true);
  m_searchField->setFixedWidth(212.0);
  m_searchField->setOnTextChanged([this](const QString&) { runFind(); });
  m_searchField->setOnAccepted([this]() { stepMatch(1); });
  m_searchField->setOnPrev([this]() { stepMatch(-1); });
  m_searchField->setOnNext([this]() { stepMatch(1); });
  findBar->addChild(m_searchField, 0.0);

  m_replaceWrap = new FlexItem(FlexDirection::Row);
  m_replaceWrap->setSpacing(Tokens::Space::Xs);
  m_replaceWrap->setAlign(FlexAlign::Center);
  m_replaceWrap->setVisibleInLayout(false);

  m_replaceField = new TextField();
  m_replaceField->setPlaceholder(QStringLiteral("Replace…"));
  m_replaceField->setControlHeight(Tokens::ControlSize::Md);
  m_replaceField->setFixedWidth(136.0);
  m_replaceField->setOnAccepted([this]() { replaceAllNow(); });
  m_replaceWrap->addChild(m_replaceField, 0.0);

  m_repAllBtn = new Button();
  m_repAllBtn->setText(QStringLiteral("Replace All"));
  m_repAllBtn->setFontSize(Tokens::Type::Label);
  m_repAllBtn->setVariant(ButtonVariant::Subtle);
  m_repAllBtn->setRadius(Tokens::Radius::Md);
  m_repAllBtn->setControlHeight(Tokens::ControlSize::Md);
  m_repAllBtn->setOnClick([this]() { replaceAllNow(); });
  m_replaceWrap->addChild(m_repAllBtn, 0.0);
  findBar->addChild(m_replaceWrap, 0.0);

  findBar->addChild(makeIconButton(IconId::X, [this]() { closeFindBar(); },
                                   Tokens::ControlSize::Xs, Tokens::Type::BodySm, ButtonVariant::Ghost, true),
                    0.0);
  m_findWrap->addChild(findBar, 0.0);
  sheet->addChild(m_findWrap, 0.0);

  // Code Editor Canvas Inside the Rounded Sheet
  m_canvas = new CodeCanvas();
  m_canvas->setOnTextChanged([this]() {
    const bool nowDirty = m_session.activeDoc().dirty();
    if (nowDirty != m_lastActiveDirty) {
      m_lastActiveDirty = nowDirty;
      syncHeader();
      syncTabBar();
    }
    if (m_findOpen) runFind();
  });
  m_canvas->setOnCursorChanged([this]() { syncWhisper(); });
  m_canvas->setOnContextMenu([this](QPointF pos) { openEditorContextMenu(pos); });
  sheet->addChild(m_canvas, 1.0);

  // Borderless overlaid status pill (bottom-right of canvas; no CPU canvas repaint on hover)
  m_whisperBtn = new Button(m_canvas);
  m_whisperBtn->setVariant(ButtonVariant::Subtle);
  m_whisperBtn->setRadius(Tokens::Radius::Pill);
  m_whisperBtn->setCornerCurve(CornerCurve::Circular);
  m_whisperBtn->setFontSize(Tokens::Type::Caption);
  m_whisperBtn->setFontWeight(QFont::Medium);
  m_whisperBtn->setControlHeight(Tokens::ControlSize::Xs);
  m_whisperBtn->setZ(20.0);
  m_whisperBtn->setOnClick([this]() { openInfoSheet(); });
  connect(m_canvas, &QQuickItem::widthChanged, this, [this]() { positionWhisper(); });
  connect(m_canvas, &QQuickItem::heightChanged, this, [this]() { positionWhisper(); });
}

void EditorApp::installShortcuts() {
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+N")), [this]() {
    m_session.newTab();
    bindActiveDocument();
  });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+T")), [this]() {
    m_session.newTab();
    bindActiveDocument();
  });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+W")), [this]() { requestCloseTab(m_session.activeIndex()); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+Q")), [this]() { m_win->close(); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+Tab")), [this]() { cycleTab(1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Tab")), [this]() { cycleTab(-1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+PgDown")), [this]() { cycleTab(1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+PgUp")), [this]() { cycleTab(-1); });
  for (int n = 1; n <= 9; ++n) {
    m_win->addShortcut(QKeySequence(QStringLiteral("Alt+%1").arg(n)), [this, n]() {
      if (static_cast<std::size_t>(n - 1) < m_session.tabCount()) {
        m_session.selectTab(static_cast<std::size_t>(n - 1));
        bindActiveDocument();
      }
    });
  }
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+O")), [this]() { promptOpenPath(); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+S")), [this]() { saveCurrent(); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")), [this]() { promptSaveAs(); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+F")), [this]() { openFindBar(false); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+H")), [this]() { openFindBar(true); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+G")), [this]() { if (m_findOpen) stepMatch(1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+G")), [this]() { if (m_findOpen) stepMatch(-1); });
  m_win->addShortcut(QKeySequence(Qt::Key_F3), [this]() { if (m_findOpen) stepMatch(1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Shift+F3")), [this]() { if (m_findOpen) stepMatch(-1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+I")), [this]() { promptGoToLine(); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+,")), [this]() { openPreferencesSheet(); });
  m_win->addShortcut(QKeySequence(Qt::Key_F11), [this]() {
    if (m_win->visibility() == QWindow::FullScreen) m_win->showNormal();
    else m_win->showFullScreen();
  });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl++")), [this]() { m_canvas->setFontSizePx(m_canvas->fontSizePx() + 1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+=")), [this]() { m_canvas->setFontSizePx(m_canvas->fontSizePx() + 1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+-")), [this]() { m_canvas->setFontSizePx(m_canvas->fontSizePx() - 1); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+0")), [this]() { m_canvas->setFontSizePx(Tokens::Type::Body); });
  m_win->addShortcut(QKeySequence(Qt::Key_F1), [this]() { showShortcuts(); });
  m_win->addShortcut(QKeySequence(QStringLiteral("Ctrl+?")), [this]() { showShortcuts(); });
  m_win->addShortcut(QKeySequence(Qt::Key_Escape), [this]() {
    if (m_findOpen) closeFindBar();
    else if (m_win->visibility() == QWindow::FullScreen) m_win->showNormal();
  });

  // Unsaved-changes 3-way close guard (Discard / Cancel / Save)
  m_win->setCloseHandler([this]() -> bool { return handleWindowClose(); });

  m_win->setKeyHandler([this](int key, Qt::KeyboardModifiers mods, const QString& text) -> bool {
    return m_canvas->handleKey(key, mods, text);
  });
}

void EditorApp::saveAllAndClose() {
  for (std::size_t i = 0; i < m_session.tabCount(); ++i) {
    auto& doc = m_session.docAt(i);
    if (!doc.dirty()) continue;
    if (doc.filePath().empty()) {
      m_session.selectTab(i);
      bindActiveDocument();
      promptSaveAs([self = QPointer<EditorApp>(this)]() {
        if (self) self->saveAllAndClose();
      });
      return;
    }
    if (doc.save()) {
      recordKnownMtime(doc.filePath());
    } else {
      m_session.selectTab(i);
      bindActiveDocument();
      showBanner(MessageTone::Danger, IconId::Bell,
                 QStringLiteral("Could not save \"%1\".").arg(QString::fromStdString(doc.title())),
                 QStringLiteral("Save As…"), [this]() { promptSaveAs(); });
      return;
    }
  }
  m_forceClose = true;
  m_win->close();
}

void EditorApp::syncWhisper() {
  if (!m_whisperBtn || !m_canvas) return;
  const auto& doc = m_session.activeDoc();
  const std::size_t ln = doc.cursorLine();
  const std::size_t col = utf8CodepointColumn(doc.line(ln), doc.cursorCol());
  const std::size_t totalLines = doc.lineCount();
  const QString langShort = QString::fromStdString(doc.language());
  const QString text = QStringLiteral("Ln %1, Col %2  ·  %3 %4  ·  %5")
                           .arg(ln + 1)
                           .arg(col + 1)
                           .arg(totalLines)
                           .arg(totalLines == 1 ? QStringLiteral("line") : QStringLiteral("lines"))
                           .arg(langShort.isEmpty() ? QStringLiteral("UTF-8") : langShort);
  m_whisperBtn->setText(text);
  positionWhisper();
}

void EditorApp::positionWhisper() {
  if (!m_whisperBtn || !m_canvas) return;
  const qreal sw = m_canvas->width();
  const qreal sh = m_canvas->height();
  const bool show = (sw > 260.0 && sh > 90.0);
  m_whisperBtn->setVisible(show);
  if (!show) return;
  const qreal pw = m_whisperBtn->implicitWidth();
  const qreal ph = Tokens::ControlSize::Xs;
  m_whisperBtn->setSize(QSizeF(pw, ph));
  m_whisperBtn->setPosition(QPointF(std::round(sw - pw - Tokens::Space::Md),
                                    std::round(sh - ph - Tokens::Space::Md)));
}

std::optional<std::size_t> EditorApp::findTabIndex(const void* docId) const {
  if (!docId) return std::nullopt;
  for (std::size_t i = 0; i < m_session.tabCount(); ++i) {
    if (m_session.docAt(i).id() == docId) return i;
  }
  return std::nullopt;
}

void EditorApp::bindActiveDocument(bool animateTransition) {
  m_lastActiveDirty = m_session.activeDoc().dirty();
  m_canvas->setDocument(&m_session.activeDoc());
  syncHeader();
  syncTabBar(animateTransition);
  if (m_uiReady && animateTransition) {
    Motion::fadeIn(m_canvas, 135, 1.0);
  }
  checkActiveDocumentStatus();
  if (m_findOpen) runFind();
}

void EditorApp::syncHeader() {
  const auto& doc = m_session.activeDoc();
  const QString title = QString::fromStdString(doc.title());
  m_win->setTitle(title + QStringLiteral(" — Text Editor"));
  if (m_headerTitle) {
    m_headerTitle->setTitle(title);
    m_headerTitle->setModified(doc.dirty());
    m_headerTitle->setSubtitle(doc.filePath().empty() ? QString() : formatDirDisplay(doc.filePath()));
  }
}

void EditorApp::syncTabBar(bool allowSwitchAnim) {
  if (!m_tabBar) return;
  const std::size_t n = m_session.tabCount();
  const std::size_t activeIdx = m_session.activeIndex();
  std::vector<TabBar::TabSpec> specs;
  specs.reserve(n);
  for (std::size_t i = 0; i < n; ++i) {
    const auto& d = m_session.docAt(i);
    const void* docId = d.id();
    TabBar::TabSpec spec(QString::number(i), QString::fromStdString(d.title()), IconId::None, true, d.dirty());
    spec.onContextMenu = [this, docId](QPointF pos) {
      showContextMenu(m_win, pos, {
          {QStringLiteral("New Tab"), QStringLiteral("Ctrl+T"), IconId::Plus, false, false, true, false,
           [this]() { m_session.newTab(); bindActiveDocument(); }},
          {QStringLiteral("Save"), QStringLiteral("Ctrl+S"), IconId::Save, false, false, true, false,
           [this, docId]() {
             if (const auto cur = findTabIndex(docId)) {
               if (*cur != m_session.activeIndex()) {
                 m_session.selectTab(*cur);
                 bindActiveDocument(false);
               }
               saveCurrent();
             }
           }},
          MenuItem::makeSeparator(),
          {QStringLiteral("Close Tab"), QStringLiteral("Ctrl+W"), IconId::X, false, true, true, false,
           [this, docId]() {
             if (const auto cur = findTabIndex(docId)) requestCloseTab(*cur);
           }},
      }, 196.0);
    };
    specs.push_back(std::move(spec));
  }
  m_tabBar->setTabs(std::move(specs), static_cast<int>(activeIdx), m_uiReady && allowSwitchAnim);
  m_win->relayoutIfDirty(false);
}

void EditorApp::showBanner(MessageTone tone, IconId icon, const QString& title,
                           const QString& actionLabel, std::function<void()> onAction) {
  if (!m_noticeBanner) return;
  m_noticeBanner->setTone(tone);
  m_noticeBanner->setIcon(icon);
  m_noticeBanner->setTitle(title);
  m_noticeBanner->setButtonLabel(actionLabel);
  m_noticeBanner->setOnButtonClicked(std::move(onAction));
  m_noticeBanner->setRevealed(true);
  m_win->relayoutIfDirty(false);
}

void EditorApp::recordKnownMtime(const std::filesystem::path& path) {
  if (path.empty()) return;
  const QFileInfo fi(QString::fromStdString(path.string()));
  if (fi.exists()) {
    m_knownMtimes[fi.absoluteFilePath().toStdString()] = fi.lastModified().toMSecsSinceEpoch();
  }
}

void EditorApp::checkActiveDocumentStatus() {
  if (!m_noticeBanner) return;
  const auto& doc = m_session.activeDoc();
  if (doc.filePath().empty()) {
    m_noticeBanner->setRevealed(false);
    return;
  }
  const QFileInfo fi(QString::fromStdString(doc.filePath().string()));
  if (!fi.exists()) {
    showBanner(MessageTone::Warning, IconId::Info,
               QStringLiteral("File no longer exists on disk."),
               QStringLiteral("Save As…"), [this]() { promptSaveAs(); });
    return;
  }
  const std::string key = fi.absoluteFilePath().toStdString();
  const qint64 diskMtime = fi.lastModified().toMSecsSinceEpoch();
  auto it = m_knownMtimes.find(key);
  if (it != m_knownMtimes.end() && diskMtime > it->second) {
    showBanner(MessageTone::Warning, IconId::Refresh,
               QStringLiteral("This file changed on disk outside Text Editor."),
               QStringLiteral("Reload"), [this]() { reloadActiveDocument(); });
    return;
  }
  if (!fi.isWritable()) {
    showBanner(MessageTone::Info, IconId::Lock,
               QStringLiteral("Read-only file — save a copy to keep changes."),
               QStringLiteral("Save As…"), [this]() { promptSaveAs(); });
    return;
  }
  m_noticeBanner->setRevealed(false);
}

void EditorApp::reloadActiveDocument() {
  auto& doc = m_session.activeDoc();
  const auto path = doc.filePath();
  if (path.empty()) return;
  if (doc.loadFromFile(path)) {
    recordKnownMtime(path);
    m_lastActiveDirty = doc.dirty();
    m_canvas->setDocument(&doc);
    syncHeader();
    syncTabBar();
    m_noticeBanner->setRevealed(false);
    m_win->showToast(QStringLiteral("Reloaded from disk"), ToastTone::Neutral, 1800);
  }
}

// File I/O & Recent Files

bool EditorApp::openFilePath(const QString& path) {
  const std::filesystem::path fsPath(path.toStdString());
  const auto res = m_session.openFile(fsPath);
  if (!res) {
    showBanner(MessageTone::Danger, IconId::Bell,
               QStringLiteral("Could not open \"%1\".").arg(QFileInfo(path).fileName()));
    return false;
  }
  recordKnownMtime(fsPath);
  recordRecentFile(path);
  bindActiveDocument();
  return true;
}

bool EditorApp::saveCurrent() {
  auto& doc = m_session.activeDoc();
  if (doc.filePath().empty()) {
    promptSaveAs();
    return false;
  }
  if (doc.save()) {
    recordKnownMtime(doc.filePath());
    m_lastActiveDirty = doc.dirty();
    syncHeader();
    syncTabBar();
    m_noticeBanner->setRevealed(false);
    m_win->showToast(QStringLiteral("Saved %1").arg(QString::fromStdString(doc.title())),
                     ToastTone::Success, 1600);
    return true;
  }
  showBanner(MessageTone::Danger, IconId::Lock,
             QStringLiteral("Could not write \"%1\" — check permissions.").arg(QString::fromStdString(doc.title())),
             QStringLiteral("Save As…"), [this]() { promptSaveAs(); });
  return false;
}

QString EditorApp::recentStorePath() const {
  const QString cfg = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
  return cfg + QStringLiteral("/lerp/editor-recent.json");
}

void EditorApp::loadRecentFiles() {
  QFile f(recentStorePath());
  if (!f.open(QIODevice::ReadOnly)) return;
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isArray()) return;
  m_recentFiles.clear();
  for (const QJsonValue& v : doc.array()) {
    const QString p = v.toString();
    if (!p.isEmpty() && QFileInfo::exists(p)) m_recentFiles.push_back(p);
  }
}

void EditorApp::recordRecentFile(const QString& path) {
  const QString clean = QFileInfo(path).absoluteFilePath();
  m_recentFiles.erase(std::remove(m_recentFiles.begin(), m_recentFiles.end(), clean), m_recentFiles.end());
  m_recentFiles.insert(m_recentFiles.begin(), clean);
  if (m_recentFiles.size() > 8) m_recentFiles.resize(8);

  const QString store = recentStorePath();
  QDir().mkpath(QFileInfo(store).absolutePath());
  QFile f(store);
  if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    QJsonArray arr;
    for (const QString& p : m_recentFiles) arr.append(p);
    f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
  }
}

void EditorApp::cycleTab(int delta) {
  const std::size_t n = m_session.tabCount();
  if (n <= 1) return;
  const std::size_t next = (m_session.activeIndex() + n + static_cast<std::size_t>(delta > 0 ? 1 : -1)) % n;
  m_session.selectTab(next);
  bindActiveDocument();
}

} // namespace lerpos::editor::ui

LERPKIT_APP_ENTRY("edit", "org.lerp.TextEditor", "Text Editor", lerpos::editor::ui::EditorApp)
