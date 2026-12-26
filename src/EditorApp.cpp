// Text and code editor application (tabs, find/replace, external-change banner, dialogs).
#include "EditorApp.hpp"
#include "lerp/kit/AppEntry.hpp"
#include "lerp/kit/AppSettings.hpp"
#include <lerp/kit/UI.hpp>

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QKeySequence>
#include <QPointer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <utility>

namespace lerp::editor::ui {

using namespace lerp::kit;
namespace T = lerp::kit::Tokens;
namespace ui = lerp::kit::ui;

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
  m_win->headerBar()->setPadding(T::Space::None, T::Space::Md);
  m_win->headerLeft()->setSpacing(T::Space::Xs);
  m_win->headerActions()->setSpacing(T::Space::Xs);

  m_win->headerLeft()->addChild(
      ui::Btn(IconId::Folder)
          .ref(m_openBtn)
          .iconSize(T::Type::TitleSm)
          .variant(ButtonVariant::Ghost)
          .radius(T::Radius::Md)
          .controlHeight(T::ControlSize::Sm)
          .fixedWidth(T::ControlSize::Sm)
          .onClick([this]() { openFileMenuAt(m_openBtn); }),
      0.0);

  m_win->headerLeft()->addChild(
      ui::Btn(IconId::Plus)
          .iconSize(T::Type::TitleSm)
          .variant(ButtonVariant::Ghost)
          .radius(T::Radius::Md)
          .controlHeight(T::ControlSize::Sm)
          .fixedWidth(T::ControlSize::Sm)
          .onClick([this]() {
            m_session.newTab();
            bindActiveDocument();
          }),
      0.0);

  m_win->headerCenter()->addChild(
      ui::WindowTitle()
          .ref(m_headerTitle)
          .align(FlexAlign::Center)
          .subtitleElide(TextElide::Middle),
      1.0);

  // HeaderBar Right: Search + Overflow Menu
  m_win->headerActions()->addChild(
      ui::Btn(IconId::Search)
          .iconSize(T::Type::TitleSm)
          .variant(ButtonVariant::Ghost)
          .radius(T::Radius::Md)
          .controlHeight(T::ControlSize::Sm)
          .fixedWidth(T::ControlSize::Sm)
          .onClick([this]() {
            if (m_findOpen) closeFindBar();
            else openFindBar(false);
          }),
      0.0);

  m_win->headerActions()->addChild(
      ui::Btn(IconId::MoreVertical)
          .ref(m_menuBtn)
          .iconSize(T::Type::TitleSm)
          .variant(ButtonVariant::Ghost)
          .radius(T::Radius::Md)
          .controlHeight(T::ControlSize::Sm)
          .fixedWidth(T::ControlSize::Sm)
          .onClick([this]() { openMainMenu(); }),
      0.0);

  // Auto-Revealing Unified Capsule Tab Bar (shown only when 2+ tabs)
  m_win->contentRoot()->addChild(
      ui::TabBar()
          .ref(m_tabBar)
          .also([](TabBar* tb) { tb->setPadding(T::Space::Xs, T::Space::Sm); })
          .autoHide(true)
          .externalModel(true)
          .onTabSelected([this](int idx, const QString&) {
            const auto i = static_cast<std::size_t>(idx);
            if (i < m_session.tabCount() && i != m_session.activeIndex()) {
              m_session.selectTab(i);
              bindActiveDocument();
            }
          })
          .onTabClosed([this](int idx, const QString&) {
            requestCloseTab(static_cast<std::size_t>(idx));
          })
          .onAddRequested([this]() {
            m_session.newTab();
            bindActiveDocument();
          }),
      0.0);

  // Code Editor Canvas (custom QQuickItem embedded via ui::Child inside the rounded sheet)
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

  // Outer Cradle -> Optional Banner + Soft Rounded Document Sheet (SurfaceLow dark / Surface light)
  m_win->contentRoot()->addChild(
      ui::VStack()
          .bg(ColorRole::WindowBg, T::Radius::None)
          .padding(T::Space::Xs, T::Space::Sm)
          .spacing(T::Space::Xs)
          .children(
              // Notice Banner (read-only files, external file edits, or load errors)
              ui::Banner()
                  .ref(m_noticeBanner)
                  .dismissible(true)
                  .revealed(false),
              ui::VStack()
                  .grow(1.0)
                  .clip(true)
                  .onTheme([](FlexItem* s, const Palette&) {
                    s->setBackground(
                        Theme::instance().isDark() ? ColorRole::SurfaceLow : ColorRole::Surface,
                        T::Radius::Card);
                  })
                  .also([this](FlexItem* s) {
                    s->setOnDrop([this](const QList<QUrl>& urls, Qt::DropAction) {
                      for (const QUrl& u : urls) {
                        if (!u.isLocalFile()) continue;
                        const QString p = u.toLocalFile();
                        if (QFileInfo::exists(p) && !QFileInfo(p).isDir()) openFilePath(p);
                      }
                    });
                  })
                  .children(
                      // Floating Find & Replace Bar Using Native SearchField
                      ui::HStack()
                          .ref(m_findWrap)
                          .padding(T::Space::Sm, T::Space::Md)
                          .align(FlexAlign::Center)
                          .visible(false)
                          .children(
                              ui::Spacer(1.0),
                              ui::HStack()
                                  .bg(ColorRole::PopoverBg, T::Radius::Lg)
                                  .padding(T::Space::Xs, T::Space::Sm)
                                  .spacing(T::Space::Sm)
                                  .align(FlexAlign::Center)
                                  .children(
                                      ui::SearchField()
                                          .ref(m_searchField)
                                          .placeholder(QStringLiteral("Find…"))
                                          .showNavigation(true)
                                          .showZeroMatches(true)
                                          .also([](SearchField* sf) { sf->setFixedWidth(212.0); })
                                          .onTextChanged([this](const QString&) { runFind(); })
                                          .onAccepted([this]() { stepMatch(1); })
                                          .onPrev([this]() { stepMatch(-1); })
                                          .onNext([this]() { stepMatch(1); }),
                                      ui::HStack()
                                          .ref(m_replaceWrap)
                                          .spacing(T::Space::Xs)
                                          .align(FlexAlign::Center)
                                          .visible(false)
                                          .children(
                                              ui::Input()
                                                  .ref(m_replaceField)
                                                  .placeholder(QStringLiteral("Replace…"))
                                                  .controlHeight(T::ControlSize::Md)
                                                  .also([](TextField* tf) { tf->setFixedWidth(136.0); })
                                                  .onAccepted([this]() { replaceAllNow(); }),
                                              ui::Btn(QStringLiteral("Replace All"))
                                                  .ref(m_repAllBtn)
                                                  .font(T::Type::Label, QFont::Medium)
                                                  .variant(ButtonVariant::Subtle)
                                                  .radius(T::Radius::Md)
                                                  .controlHeight(T::ControlSize::Md)
                                                  .onClick([this]() { replaceAllNow(); })),
                                      ui::Btn(IconId::X)
                                          .iconSize(T::Type::BodySm)
                                          .variant(ButtonVariant::Ghost)
                                          .circular(true)
                                          .controlHeight(T::ControlSize::Xs)
                                          .fixedWidth(T::ControlSize::Xs)
                                          .onClick([this]() { closeFindBar(); }))),
                      ui::Child(m_canvas, 1.0))),
      1.0);

  // Borderless overlaid status pill (bottom-right of canvas; no CPU canvas repaint on hover)
  ui::Btn()
      .ref(m_whisperBtn)
      .variant(ButtonVariant::Subtle)
      .radius(T::Radius::Pill)
      .also([](Button* b) { b->setCornerCurve(CornerCurve::Circular); })
      .font(T::Type::Caption, QFont::Medium)
      .controlHeight(T::ControlSize::Xs)
      .z(20.0)
      .onClick([this]() { openInfoSheet(); })
      .mount(m_canvas);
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
        if (auto* raw = self.data()) raw->saveAllAndClose();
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

void EditorApp::loadRecentFiles() {
  lerp::kit::AppSettings prefs(QStringLiteral("edit"));
  const QJsonArray arr = prefs.getArray(QStringLiteral("recentFiles"));
  m_recentFiles.clear();
  for (const QJsonValue& v : arr) {
    const QString p = v.toString();
    if (!p.isEmpty() && QFileInfo::exists(p)) m_recentFiles.push_back(p);
  }
}

void EditorApp::recordRecentFile(const QString& path) {
  const QString clean = QFileInfo(path).absoluteFilePath();
  m_recentFiles.erase(std::remove(m_recentFiles.begin(), m_recentFiles.end(), clean), m_recentFiles.end());
  m_recentFiles.insert(m_recentFiles.begin(), clean);
  if (m_recentFiles.size() > 8) m_recentFiles.resize(8);

  QJsonArray arr;
  for (const QString& p : m_recentFiles) arr.append(p);
  lerp::kit::AppSettings prefs(QStringLiteral("edit"));
  prefs.set(QStringLiteral("recentFiles"), arr);
  (void)prefs.flush();
}

void EditorApp::cycleTab(int delta) {
  const std::size_t n = m_session.tabCount();
  if (n <= 1) return;
  const std::size_t next = (m_session.activeIndex() + n + static_cast<std::size_t>(delta > 0 ? 1 : -1)) % n;
  m_session.selectTab(next);
  bindActiveDocument();
}

} // namespace lerp::editor::ui

LERPKIT_APP_ENTRY("edit", "org.lerp.TextEditor", "Text Editor", lerp::editor::ui::EditorApp)
