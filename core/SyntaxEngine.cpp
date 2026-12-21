#include "SyntaxEngine.hpp"

#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <KSyntaxHighlighting/State>
#include <KSyntaxHighlighting/Theme>

#include <QByteArray>
#include <QString>

#include <algorithm>
#include <mutex>
#include <utility>

namespace lerpos::editor {

  namespace {

    KSyntaxHighlighting::Repository& sharedRepository() {
      static KSyntaxHighlighting::Repository repo;
      return repo;
    }

    std::mutex& repoMutex() {
      static std::mutex mu;
      return mu;
    }

    TokenKind mapTextStyle(KSyntaxHighlighting::Theme::TextStyle style) noexcept {
      using S = KSyntaxHighlighting::Theme::TextStyle;
      switch (style) {
        case S::Keyword:
        case S::ControlFlow:
        case S::Operator:
          return TokenKind::Keyword;
        case S::DataType:
        case S::BuiltIn:
        case S::Extension:
        case S::Variable:
        case S::Constant:
          return TokenKind::Type;
        case S::String:
        case S::Char:
        case S::SpecialChar:
        case S::VerbatimString:
        case S::SpecialString:
        case S::Import:
          return TokenKind::String;
        case S::Comment:
        case S::Documentation:
        case S::Annotation:
        case S::CommentVar:
        case S::RegionMarker:
        case S::Information:
        case S::Warning:
        case S::Alert:
          return TokenKind::Comment;
        case S::DecVal:
        case S::BaseN:
        case S::Float:
          return TokenKind::Number;
        case S::Preprocessor:
        case S::Attribute:
          return TokenKind::Preprocessor;
        case S::Function:
          return TokenKind::Function;
        case S::Normal:
        case S::Others:
        case S::Error:
        default:
          return TokenKind::Plain;
      }
    }

    // Friendly canonical display labels for common desktop languages while still passing
    // through all 468 KF6::SyntaxHighlighting definitions.
    std::string friendlyNameForDef(const KSyntaxHighlighting::Definition& def) {
      if (!def.isValid()) return "Plain Text";
      const QString n = def.name();
      if (n == QLatin1String("None")) return "Plain Text";
      if (n == QLatin1String("ISO C++") || n == QLatin1String("C++")) return "C++";
      if (n == QLatin1String("ANSI C89") || n == QLatin1String("C")) return "C";
      if (n == QLatin1String("Bash") || n == QLatin1String("Zsh") || n == QLatin1String("Fish")) {
        return "Shell";
      }
      if (n == QLatin1String("JSONC")) return "JSON";
      if (n == QLatin1String("INI Files")) return "Desktop / INI";
      return n.toStdString();
    }

    KSyntaxHighlighting::Definition resolveDefinition(std::string_view langName) {
      auto& repo = sharedRepository();
      if (langName.empty() || langName == "Plain Text" || langName == "None") {
        return {};
      }
      const QString q = QString::fromUtf8(langName.data(), static_cast<qsizetype>(langName.size())).trimmed();
      const QString lower = q.toLower();

      auto tryName = [&](const QString& candidate) -> KSyntaxHighlighting::Definition {
        auto d = repo.definitionForName(candidate);
        return d.isValid() ? d : KSyntaxHighlighting::Definition{};
      };

      // Friendly aliases first
      if (lower == QLatin1String("c++") || lower == QLatin1String("cpp")) {
        if (auto d = tryName(QStringLiteral("C++")); d.isValid()) return d;
        if (auto d = tryName(QStringLiteral("ISO C++")); d.isValid()) return d;
      } else if (lower == QLatin1String("shell") || lower == QLatin1String("sh")) {
        if (auto d = tryName(QStringLiteral("Bash")); d.isValid()) return d;
      } else if (lower == QLatin1String("desktop / ini") || lower == QLatin1String("ini")) {
        if (auto d = tryName(QStringLiteral("INI Files")); d.isValid()) return d;
      } else if (lower == QLatin1String("html / xml")) {
        if (auto d = tryName(QStringLiteral("HTML")); d.isValid()) return d;
      }

      if (auto d = tryName(q); d.isValid()) return d;

      // Case-insensitive match across all 468 definitions
      const auto defs = repo.definitions();
      for (const auto& d : defs) {
        if (d.name().compare(q, Qt::CaseInsensitive) == 0) return d;
      }
      return {};
    }

    class SpanCollector final : public KSyntaxHighlighting::AbstractHighlighter {
    public:
      KSyntaxHighlighting::State run(const QString& qline,
                                     const std::string& utf8Line,
                                     const KSyntaxHighlighting::State& prevState,
                                     std::vector<SyntaxSpan>* outSpans) {
        m_out = outSpans;
        m_utf8 = &utf8Line;
        m_utf16ToUtf8.clear();
        if (outSpans) {
          outSpans->clear();
          // Precompute UTF-16 code unit -> UTF-8 byte offset table for O(1) span conversion
          m_utf16ToUtf8.resize(static_cast<std::size_t>(qline.size()) + 1, 0);
          std::size_t bytePos = 0;
          const qsizetype qn = qline.size();
          for (qsizetype i = 0; i < qn; ++i) {
            m_utf16ToUtf8[static_cast<std::size_t>(i)] = bytePos;
            const char16_t u = qline[i].unicode();
            if (u < 0x80) {
              bytePos += 1;
            } else if (u < 0x800) {
              bytePos += 2;
            } else if (u >= 0xD800 && u <= 0xDBFF && i + 1 < qn &&
                       qline[i + 1].unicode() >= 0xDC00 && qline[i + 1].unicode() <= 0xDFFF) {
              // Surrogate pair -> 4 UTF-8 bytes across 2 UTF-16 code units
              m_utf16ToUtf8[static_cast<std::size_t>(i + 1)] = bytePos;
              bytePos += 4;
              ++i;
            } else {
              bytePos += 3;
            }
          }
          m_utf16ToUtf8[static_cast<std::size_t>(qn)] = std::min(bytePos, utf8Line.size());
        }
        return highlightLine(qline, prevState);
      }

    protected:
      void applyFormat(int offset, int length, const KSyntaxHighlighting::Format& format) override {
        if (!m_out || length <= 0 || offset < 0) return;
        const TokenKind kind = mapTextStyle(format.textStyle());
        if (kind == TokenKind::Plain) return;

        const std::size_t uStart = std::min<std::size_t>(static_cast<std::size_t>(offset),
                                                         m_utf16ToUtf8.size() - 1);
        const std::size_t uEnd = std::min<std::size_t>(static_cast<std::size_t>(offset + length),
                                                       m_utf16ToUtf8.size() - 1);
        std::size_t bStart = m_utf16ToUtf8[uStart];
        std::size_t bEnd = m_utf16ToUtf8[uEnd];
        // Trim leading/trailing ASCII whitespace on non-comment/non-string tokens
        // (e.g. KF6 C++ highlighter includes trailing space in "#include ").
        if (m_utf8 && kind != TokenKind::Comment && kind != TokenKind::String) {
          while (bStart < bEnd && ((*m_utf8)[bStart] == ' ' || (*m_utf8)[bStart] == '\t')) ++bStart;
          while (bEnd > bStart && ((*m_utf8)[bEnd - 1] == ' ' || (*m_utf8)[bEnd - 1] == '\t')) --bEnd;
        }
        if (bEnd <= bStart) return;

        // Merge adjacent spans of the same TokenKind for crisp rendering & fewer draw calls
        if (!m_out->empty()) {
          auto& last = m_out->back();
          if (last.kind == kind && last.start + last.length == bStart) {
            last.length += (bEnd - bStart);
            return;
          }
        }
        m_out->push_back(SyntaxSpan{bStart, bEnd - bStart, kind});
      }

    private:
      std::vector<SyntaxSpan>* m_out = nullptr;
      const std::string* m_utf8 = nullptr;
      std::vector<std::size_t> m_utf16ToUtf8;
    };

  } // namespace

  struct SyntaxEngine::Impl {
    std::string language = "Plain Text";
    KSyntaxHighlighting::Definition def;
    mutable SpanCollector collector;
    mutable std::vector<KSyntaxHighlighting::State> lineExitStates;
    mutable std::size_t validThrough = 0; // number of lines with valid exit states in lineExitStates
  };

  SyntaxEngine::SyntaxEngine() : m_impl(std::make_unique<Impl>()) {}
  SyntaxEngine::~SyntaxEngine() = default;
  SyntaxEngine::SyntaxEngine(SyntaxEngine&& other) noexcept = default;
  SyntaxEngine& SyntaxEngine::operator=(SyntaxEngine&& other) noexcept = default;

  void SyntaxEngine::setLanguage(std::string_view languageName) {
    std::lock_guard lk(repoMutex());
    const std::string clean = languageName.empty() ? "Plain Text" : std::string(languageName);
    m_impl->language = clean;
    m_impl->def = resolveDefinition(clean);
    m_impl->collector.setDefinition(m_impl->def);
    m_impl->lineExitStates.clear();
    m_impl->validThrough = 0;
  }

  const std::string& SyntaxEngine::language() const noexcept {
    return m_impl->language;
  }

  void SyntaxEngine::invalidateFrom(std::size_t lineIndex) noexcept {
    if (!m_impl) return;
    if (lineIndex < m_impl->validThrough) {
      m_impl->validThrough = lineIndex;
    }
  }

  void SyntaxEngine::invalidateAll() noexcept {
    if (!m_impl) return;
    m_impl->lineExitStates.clear();
    m_impl->validThrough = 0;
  }

  std::vector<SyntaxSpan> SyntaxEngine::highlightLine(
      std::size_t lineIndex,
      std::size_t totalLines,
      const std::function<std::string(std::size_t)>& lineFetcher) const {
    if (!m_impl || !m_impl->def.isValid() || lineIndex >= totalLines) {
      return {};
    }

    if (m_impl->lineExitStates.size() < totalLines) {
      m_impl->lineExitStates.resize(totalLines);
    } else if (m_impl->lineExitStates.size() > totalLines) {
      m_impl->lineExitStates.resize(totalLines);
      m_impl->validThrough = std::min(m_impl->validThrough, totalLines);
    }

    // Advance cached line states lazily up to lineIndex - 1
    while (m_impl->validThrough < lineIndex) {
      const std::size_t i = m_impl->validThrough;
      const KSyntaxHighlighting::State prev =
          (i == 0) ? KSyntaxHighlighting::State{} : m_impl->lineExitStates[i - 1];
      const std::string raw = lineFetcher(i);
      const QString qline = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
      m_impl->lineExitStates[i] = m_impl->collector.run(qline, raw, prev, nullptr);
      ++m_impl->validThrough;
    }

    const KSyntaxHighlighting::State prev =
        (lineIndex == 0) ? KSyntaxHighlighting::State{} : m_impl->lineExitStates[lineIndex - 1];
    const std::string raw = lineFetcher(lineIndex);
    const QString qline = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));

    std::vector<SyntaxSpan> spans;
    const KSyntaxHighlighting::State nextState = m_impl->collector.run(qline, raw, prev, &spans);
    m_impl->lineExitStates[lineIndex] = nextState;
    if (m_impl->validThrough == lineIndex) {
      m_impl->validThrough = lineIndex + 1;
    }
    return spans;
  }

  std::string SyntaxEngine::detectLanguage(const std::filesystem::path& path) {
    if (path.empty()) return "Plain Text";
    const std::string fname = path.filename().string();
    std::string lower = fname;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower == "cmakelists.txt" || lower.ends_with(".cmake")) return "CMake";
    if (lower.ends_with(".qml")) return "QML";
    if (lower.ends_with(".desktop") || lower.ends_with(".service") || lower.ends_with(".ini")) {
      return "Desktop / INI";
    }
    if (lower.ends_with(".cpp") || lower.ends_with(".cc") || lower.ends_with(".cxx") ||
        lower.ends_with(".hpp") || lower.ends_with(".hh") || lower.ends_with(".hxx")) {
      return "C++";
    }
    if (lower.ends_with(".c")) return "C";

    std::lock_guard lk(repoMutex());
    const auto def = sharedRepository().definitionForFileName(QString::fromStdString(fname));
    return friendlyNameForDef(def);
  }

  std::vector<std::string> SyntaxEngine::availableLanguages() {
    std::lock_guard lk(repoMutex());
    std::vector<std::string> out;
    out.push_back("Plain Text");
    const auto defs = sharedRepository().definitions();
    out.reserve(static_cast<std::size_t>(defs.size()) + 1);
    for (const auto& d : defs) {
      if (!d.isValid() || d.isHidden()) continue;
      const std::string name = d.name().toStdString();
      if (name != "None") out.push_back(name);
    }
    return out;
  }

  std::vector<SyntaxSpan> SyntaxEngine::tokenizeSingleLine(std::string_view line,
                                                           std::string_view languageName) {
    if (line.empty() || languageName.empty() || languageName == "Plain Text") {
      return {};
    }
    KSyntaxHighlighting::Definition def;
    {
      std::lock_guard lk(repoMutex());
      def = resolveDefinition(languageName);
    }
    if (!def.isValid()) return {};
    SpanCollector collector;
    collector.setDefinition(def);
    const std::string raw(line);
    const QString qline = QString::fromUtf8(raw.data(), static_cast<qsizetype>(raw.size()));
    std::vector<SyntaxSpan> spans;
    collector.run(qline, raw, KSyntaxHighlighting::State{}, &spans);
    return spans;
  }

} // namespace lerpos::editor
