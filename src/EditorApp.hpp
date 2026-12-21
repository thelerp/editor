#pragma once

#include "CodeCanvas.hpp"
#include "EditorCore.h"
#include "lerp/kit/LerpKit.hpp"

#include <QObject>
#include <QPointF>
#include <QString>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace lerpos::editor::ui {

[[nodiscard]] QString formatDirDisplay(const std::filesystem::path& p);

// Main Lerp Text Editor App Controller
class EditorApp final : public QObject {
public:
  EditorApp(int argc, char* argv[], bool pluginMode);
  ~EditorApp() override;

  [[nodiscard]] lerp::kit::Window* window() const noexcept { return m_win; }

private:
  // Language & UI construction (EditorApp.cpp)
  void buildUi();
  void installShortcuts();
  void saveAllAndClose();
  void syncWhisper();
  void positionWhisper();
  [[nodiscard]] std::optional<std::size_t> findTabIndex(const void* docId) const;
  void bindActiveDocument(bool animateTransition = true);
  void syncHeader();
  void syncTabBar(bool allowSwitchAnim = false);
  void showBanner(lerp::kit::MessageTone tone, lerp::kit::IconId icon, const QString& title,
                  const QString& actionLabel = {}, std::function<void()> onAction = {});
  void recordKnownMtime(const std::filesystem::path& path);
  void checkActiveDocumentStatus();
  void reloadActiveDocument();
  bool openFilePath(const QString& path);
  bool saveCurrent();
  [[nodiscard]] QString recentStorePath() const;
  void loadRecentFiles();
  void recordRecentFile(const QString& path);
  void cycleTab(int delta);

  // Dialogs, sheets, menus & Find/Replace bar (EditorDialogs.cpp)
  static const std::vector<QString>& supportedLanguages();
  lerp::kit::ComboRow* makeLanguageComboRow(const QString& title);
  void openFileMenuAt(QQuickItem* anchor);
  void openPreferencesSheet();
  void openInfoSheet();
  void openMainMenu();
  void showAbout();
  void openEditorContextMenu(QPointF pos);
  static constexpr qreal findBarHeight() noexcept {
    return lerp::kit::Tokens::ControlSize::Md +
           lerp::kit::Tokens::Space::Xs * 2.0 +
           lerp::kit::Tokens::Space::Sm * 2.0;
  }
  [[nodiscard]] qreal replaceWrapWidth() const;
  void openFindBar(bool withReplace = false);
  void closeFindBar();
  void runFind();
  void stepMatch(int delta);
  void updateFindUi();
  void replaceAllNow();
  bool handleWindowClose();
  void requestCloseTab(std::size_t idx);
  void promptGoToLine();
  void showShortcuts();
  void promptOpenPath();
  void promptSaveAs(std::function<void()> onSaved = {});

  bool m_pluginMode = false;
  bool m_uiReady = false;
  bool m_findOpen = false;
  bool m_lastActiveDirty = false;
  bool m_forceClose = false;
  lerp::kit::Window* m_win = nullptr;
  lerpos::editor::EditorSession m_session;
  std::vector<QString> m_recentFiles;
  std::unordered_map<std::string, qint64> m_knownMtimes;
  std::vector<lerpos::editor::FindMatch> m_matches;
  int m_activeMatch = -1;

  lerp::kit::Button* m_openBtn = nullptr;
  lerp::kit::WindowTitle* m_headerTitle = nullptr;
  lerp::kit::TabBar* m_tabBar = nullptr;
  lerp::kit::Banner* m_noticeBanner = nullptr;
  lerp::kit::Button* m_menuBtn = nullptr;
  lerp::kit::FlexItem* m_findWrap = nullptr;
  lerp::kit::SearchField* m_searchField = nullptr;
  lerp::kit::FlexItem* m_replaceWrap = nullptr;
  lerp::kit::TextField* m_replaceField = nullptr;
  lerp::kit::Button* m_repAllBtn = nullptr;
  CodeCanvas* m_canvas = nullptr;
  lerp::kit::Button* m_whisperBtn = nullptr;
};

} // namespace lerpos::editor::ui
