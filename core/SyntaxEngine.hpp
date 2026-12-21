#pragma once

#include "EditorCore.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lerpos::editor {

  // Incremental multi-line syntax highlighting backed by KF6::SyntaxHighlighting (468 languages, MIT).
  // Caches per-line exit states and only re-lexes from the first edited line forward.
  class SyntaxEngine {
  public:
    SyntaxEngine();
    ~SyntaxEngine();
    SyntaxEngine(SyntaxEngine&& other) noexcept;
    SyntaxEngine& operator=(SyntaxEngine&& other) noexcept;
    SyntaxEngine(const SyntaxEngine&) = delete;
    SyntaxEngine& operator=(const SyntaxEngine&) = delete;

    void setLanguage(std::string_view languageName);
    [[nodiscard]] const std::string& language() const noexcept;

    void invalidateFrom(std::size_t lineIndex) noexcept;
    void invalidateAll() noexcept;

    // Highlights lineIndex using cached states from prior lines via lineFetcher(i).
    std::vector<SyntaxSpan> highlightLine(
        std::size_t lineIndex,
        std::size_t totalLines,
        const std::function<std::string(std::size_t)>& lineFetcher) const;

    static std::string detectLanguage(const std::filesystem::path& path);
    static std::vector<std::string> availableLanguages();
    static std::vector<SyntaxSpan> tokenizeSingleLine(std::string_view line,
                                                      std::string_view languageName);

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
  };

} // namespace lerpos::editor
