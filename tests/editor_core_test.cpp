#include "EditorCore.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using lerpos::editor::Document;
using lerpos::editor::EditorSession;
using lerpos::editor::TokenKind;

namespace {

  int g_failures = 0;

  void check(bool cond, const char* msg) {
    if (!cond) {
      std::cerr << "FAIL: " << msg << "\n";
      ++g_failures;
    }
  }

  void checkEq(const std::string& actual, const std::string& expected, const char* msg) {
    if (actual != expected) {
      std::cerr << "FAIL: " << msg << " (got \"" << actual << "\", expected \"" << expected
                << "\")\n";
      ++g_failures;
    }
  }

  bool hasSpan(const std::vector<lerpos::editor::SyntaxSpan>& spans, std::string_view line,
               std::string_view token, TokenKind kind) {
    for (const auto& s : spans) {
      if (s.kind == kind && line.substr(s.start, s.length) == token) {
        return true;
      }
    }
    return false;
  }

} // namespace

int main() {
  namespace fs = std::filesystem;
  const fs::path tmpDir = fs::temp_directory_path() / "lerp_editor_core_test";
  fs::create_directories(tmpDir);
  const fs::path testFile = tmpDir / "sample.cpp";
  const fs::path secondFile = tmpDir / "notes.md";

  // Write CRLF file to test normalization on load
  {
    std::ofstream out(testFile, std::ios::binary);
    out << "#include <iostream>\r\nint main() {\r\n  return 0;\r\n}\r\n";
  }

  // Load, inspect, edit, save
  Document doc;
  check(doc.title() == "Untitled", "default title is Untitled");
  check(!doc.dirty(), "fresh document is clean");
  auto loadRes = doc.loadFromFile(testFile);
  check(loadRes.has_value(), "loadFromFile succeeds");
  check(!doc.dirty(), "loaded doc is clean");
  checkEq(doc.title(), "sample.cpp", "loaded title");
  checkEq(doc.language(), "C++", "detected C++ language");
  check(doc.lineCount() == 5, "CRLF normalized into 5 lines (trailing newline)");
  checkEq(doc.line(0), "#include <iostream>", "line 0 stripped CR");
  checkEq(doc.line(2), "  return 0;", "line 2 stripped CR");

  // Save round-trip
  doc.setCursor(2, 11);
  doc.insertText(" // ok");
  check(doc.dirty(), "insertText marks dirty");
  checkEq(doc.line(2), "  return 0; // ok", "insertText at cursor");
  auto saveRes = doc.save();
  check(saveRes.has_value(), "save succeeds");
  check(!doc.dirty(), "save clears dirty");

  // Multiline insert
  Document edit;
  edit.setText("start end");
  edit.setCursor(0, 6);
  edit.insertText("line1\nline2\n");
  check(edit.lineCount() == 3, "multiline insert yields 3 lines");
  checkEq(edit.line(0), "start line1", "multiline line 0");
  checkEq(edit.line(1), "line2", "multiline line 1");
  checkEq(edit.line(2), "end", "multiline line 2");
  check(edit.cursorLine() == 2 && edit.cursorCol() == 0, "cursor after multiline insert");

  // Auto-indent newline
  edit.setText("    hello world");
  edit.setCursor(0, 10);
  edit.insertNewline();
  checkEq(edit.line(0), "    hello ", "line before auto-indent newline");
  checkEq(edit.line(1), "    world", "auto-indent preserved 4 spaces");
  check(edit.cursorLine() == 1 && edit.cursorCol() == 4, "cursor after auto-indent");

  // Backspace joining lines & deleteForward
  edit.backspace(); // col 4 -> 3
  edit.setCursor(1, 0);
  edit.backspace(); // joins line 1 onto line 0
  check(edit.lineCount() == 1, "backspace at col 0 joins lines");
  edit.setCursor(0, 0);
  edit.deleteForward();
  checkEq(edit.line(0), "   hello    world", "deleteForward removes first char");

  // Cursor movement
  edit.moveEnd();
  check(edit.cursorCol() == edit.line(0).size(), "moveEnd");
  edit.moveHome();
  check(edit.cursorCol() == 0, "moveHome");
  edit.moveRight();
  check(edit.cursorCol() == 1, "moveRight");
  edit.moveLeft();
  check(edit.cursorCol() == 0, "moveLeft");

  // Undo & Redo
  Document u;
  u.setText("hello");
  u.setCursor(0, 5);
  u.insertText(" world");
  checkEq(u.text(), "hello world", "before undo");
  check(u.canUndo(), "canUndo true");
  check(u.undo(), "undo returns true");
  checkEq(u.text(), "hello", "after undo");
  check(u.canRedo(), "canRedo true");
  check(u.redo(), "redo returns true");
  checkEq(u.text(), "hello world", "after redo");

  // Find & Replace (single undo step)
  u.setText("foo BAR foo\nFoo baz");
  auto ciMatches = u.findAll("foo", false);
  check(ciMatches.size() == 3, "case-insensitive findAll finds 3");
  auto csMatches = u.findAll("foo", true);
  check(csMatches.size() == 2, "case-sensitive findAll finds 2");
  int replaced = u.replaceAll("foo", "qux", false);
  check(replaced == 3, "replaceAll returns 3");
  checkEq(u.text(), "qux BAR qux\nqux baz", "replaceAll updated all lines");
  check(u.undo(), "single undo reverts replaceAll");
  checkEq(u.text(), "foo BAR foo\nFoo baz", "undo restored all replaced lines");
  check(u.replaceAll("nonexistent", "x", true) == 0, "replaceAll 0 matches");

  // Stats
  Document s;
  s.setText("hello world\ncaf\xC3\xA9"); // "café" is 4 chars, 5 bytes
  auto st = s.stats();
  check(st.lines == 2, "stats lines");
  check(st.words == 3, "stats words");
  check(st.chars == 16, "stats UTF-8 chars (11 + 1 + 4)");
  check(st.bytes == 17, "stats UTF-8 bytes");

  // Language detection
  checkEq(Document::detectLanguage("main.cpp"), "C++", "detect C++");
  checkEq(Document::detectLanguage("util.c"), "C", "detect C");
  checkEq(Document::detectLanguage("View.qml"), "QML", "detect QML");
  checkEq(Document::detectLanguage("app.js"), "JavaScript", "detect JS");
  checkEq(Document::detectLanguage("index.ts"), "TypeScript", "detect TS");
  checkEq(Document::detectLanguage("script.py"), "Python", "detect Python");
  checkEq(Document::detectLanguage("lib.rs"), "Rust", "detect Rust");
  checkEq(Document::detectLanguage("run.sh"), "Shell", "detect Shell");
  checkEq(Document::detectLanguage("data.json"), "JSON", "detect JSON");
  checkEq(Document::detectLanguage("Cargo.toml"), "TOML", "detect TOML");
  checkEq(Document::detectLanguage("README.md"), "Markdown", "detect Markdown");
  checkEq(Document::detectLanguage("style.css"), "CSS", "detect CSS");
  checkEq(Document::detectLanguage("CMakeLists.txt"), "CMake", "detect CMake");
  checkEq(Document::detectLanguage("file.unknown"), "Plain Text", "detect Plain Text");

  // Syntax tokenization (KF6::SyntaxHighlighting, 468 languages)
  check(Document::availableLanguages().size() >= 300,
        "KF6::SyntaxHighlighting provides 300+ languages");

  std::string_view cppPre = "#include <vector> // hdr";
  auto cppPreSpans = Document::tokenizeLine(cppPre, "C++");
  check(hasSpan(cppPreSpans, cppPre, "#include", TokenKind::Keyword) ||
            hasSpan(cppPreSpans, cppPre, "#include", TokenKind::Preprocessor),
        "C++ #include token");
  check(hasSpan(cppPreSpans, cppPre, "<vector>", TokenKind::String) ||
            hasSpan(cppPreSpans, cppPre, "<vector>", TokenKind::Preprocessor),
        "C++ include header");
  check(hasSpan(cppPreSpans, cppPre, "// hdr", TokenKind::Comment), "C++ comment after preproc");

  std::string_view cppLine = "int count = compute(42, \"hi\");";
  auto cppSpans = Document::tokenizeLine(cppLine, "C++");
  check(hasSpan(cppSpans, cppLine, "int", TokenKind::Type), "C++ type int");
  check(hasSpan(cppSpans, cppLine, "42", TokenKind::Number), "C++ number");
  check(hasSpan(cppSpans, cppLine, "\"hi\"", TokenKind::String), "C++ string");

  std::string_view pyLine = "def greet(name): # hello";
  auto pySpans = Document::tokenizeLine(pyLine, "Python");
  check(hasSpan(pySpans, pyLine, "def", TokenKind::Keyword), "Python keyword def");
  check(hasSpan(pySpans, pyLine, "# hello", TokenKind::Comment), "Python comment");

  std::string_view jsonLine = "  \"enabled\": true,";
  auto jsonSpans = Document::tokenizeLine(jsonLine, "JSON");
  check(hasSpan(jsonSpans, jsonLine, "\"enabled\"", TokenKind::String) ||
            hasSpan(jsonSpans, jsonLine, "\"enabled\"", TokenKind::Type),
        "JSON key");
  check(hasSpan(jsonSpans, jsonLine, "true", TokenKind::Keyword), "JSON keyword");

  // Native QML & Nix highlighting (beyond basic regex lexers)
  std::string_view qmlLine = "Rectangle { width: 120; // box";
  auto qmlSpans = Document::tokenizeLine(qmlLine, "QML");
  check(hasSpan(qmlSpans, qmlLine, "120", TokenKind::Number), "QML native number token");
  check(hasSpan(qmlSpans, qmlLine, "// box", TokenKind::Comment), "QML native comment token");

  // Stateful multi-line syntax highlighting & incremental invalidation
  Document ml;
  ml.setLanguage("C++");
  ml.setText("/* block comment\n   still inside comment\n   end */\nint ok = 1;");
  auto mlLine1 = ml.highlightLine(1);
  check(!mlLine1.empty() && mlLine1[0].kind == TokenKind::Comment,
        "stateful multi-line C++ block comment highlights middle line as Comment");
  auto mlLine3 = ml.highlightLine(3);
  check(hasSpan(mlLine3, ml.line(3), "int", TokenKind::Type),
        "stateful multi-line C++ resumes code after closing */");
  // Remove opening "/*" and verify line 1 is invalidated and no longer highlighted as comment
  ml.deleteRange(0, 0, 0, 2);
  auto mlLine1After = ml.highlightLine(1);
  check(mlLine1After.empty() || mlLine1After[0].kind != TokenKind::Comment,
        "incremental invalidation clears stale block-comment state after edit");

  // PieceTable 10,000-line stress + exact undo back to clean !dirty()
  {
    Document big;
    std::string huge;
    huge.reserve(160000);
    for (int i = 0; i < 10000; ++i) {
      huge += "line_" + std::to_string(i) + " = " + std::to_string(i * 2) + ";\n";
    }
    const fs::path bigFile = tmpDir / "big.txt";
    {
      std::ofstream out(bigFile, std::ios::binary);
      out << huge;
    }
    check(big.loadFromFile(bigFile).has_value(), "load 10k-line file");
    check(big.lineCount() == 10001, "10k-line count");
    check(!big.dirty(), "freshly loaded 10k file is clean");
    big.setCursor(5000, 0);
    big.insertText("// edited\n");
    check(big.dirty(), "edited 10k file is dirty");
    check(big.lineCount() == 10002, "10k file gained 1 line");
    check(big.undo(), "undo on 10k file succeeds");
    check(!big.dirty(), "undoing back to saved revision clears dirty flag");
    check(big.lineCount() == 10001, "10k file line count restored");
  }

  // Arabic / RTL UTF-8 text handling
  {
    Document rtl;
    const std::string arabic = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7 \xD8\xA8\xD8\xA7\xD9\x84\xD8\xB9\xD8\xA7\xD9\x84\xD9\x85"; // "مرحبا بالعالم"
    rtl.setText(arabic);
    auto rst = rtl.stats();
    check(rst.words == 2, "Arabic word count");
    check(rst.chars == 13, "Arabic UTF-8 codepoint count");
    rtl.moveEnd();
    rtl.backspace();
    check(rtl.stats().chars == 12, "Arabic backspace removes 1 char cleanly");
  }

  // Unicode grapheme cluster movement & backspace (ZWJ family emoji)
  Document uni;
  const std::string emoji = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6";
  uni.setText("a" + emoji + "b");
  uni.moveEnd();
  uni.moveLeft(); // before 'b'
  check(uni.cursorCol() == 1 + emoji.size(), "moveLeft over 'b'");
  uni.backspace(); // deletes entire ZWJ grapheme cluster in one keypress
  checkEq(uni.line(0), "ab", "single backspace removes entire ZWJ grapheme cluster");

  // Legacy encoding auto-detection (UTF-16 LE with BOM)
  {
    const fs::path utf16File = tmpDir / "utf16.txt";
    {
      std::ofstream out(utf16File, std::ios::binary);
      const unsigned char bomAndHi[] = {0xFF, 0xFE, 'H', 0x00, 'i', 0x00, '!', 0x00};
      out.write(reinterpret_cast<const char*>(bomAndHi), sizeof(bomAndHi));
    }
    Document enc;
    auto encRes = enc.loadFromFile(utf16File);
    check(encRes.has_value(), "UTF-16 LE loadFromFile succeeds");
    checkEq(enc.line(0), "Hi!", "UTF-16 LE auto-decoded cleanly to UTF-8");
  }

  // Multi-tab EditorSession
  {
    std::ofstream out(secondFile, std::ios::binary);
    out << "# Notes\n";
  }
  EditorSession session;
  check(session.tabCount() == 1, "starts with 1 tab");
  check(session.activeIndex() == 0, "active index 0");

  // Opening first file reuses empty clean untitled tab
  auto idx1 = session.openFile(testFile);
  check(idx1.has_value() && *idx1 == 0, "openFile reuses clean empty untitled tab");
  check(session.tabCount() == 1, "still 1 tab after reusing");

  // Opening same file again selects existing tab
  auto idxDup = session.openFile(testFile);
  check(idxDup.has_value() && *idxDup == 0, "openFile deduplicates open file");
  check(session.tabCount() == 1, "still 1 tab on duplicate open");

  // Opening second file creates a new tab
  auto idx2 = session.openFile(secondFile);
  check(idx2.has_value() && *idx2 == 1, "second file opens in new tab");
  check(session.tabCount() == 2 && session.activeIndex() == 1, "2 tabs, active 1");

  // Closing tabs
  session.selectTab(0);
  session.closeTab(0);
  check(session.tabCount() == 1 && session.activeIndex() == 0, "1 tab left after close");
  checkEq(session.activeDoc().title(), "notes.md", "remaining tab is notes.md");

  // Atomic single-undo replaceRange
  {
    Document rdoc;
    rdoc.setText("hello world");
    rdoc.replaceRange(0, 6, 0, 11, "lerp");
    checkEq(rdoc.line(0), "hello lerp", "replaceRange substitutes selected range");
    check(rdoc.undo(), "replaceRange undo succeeds");
    checkEq(rdoc.line(0), "hello world", "single undo restores full pre-replace text");
    check(rdoc.redo(), "replaceRange redo succeeds");
    checkEq(rdoc.line(0), "hello lerp", "single redo reapplies replacement");
  }

  // Closing last tab keeps 1 fresh untitled tab
  session.closeTab(0);
  check(session.tabCount() == 1, "always keeps at least 1 tab");
  checkEq(session.activeDoc().title(), "Untitled", "last tab reset to Untitled");

  fs::remove_all(tmpDir);

  if (g_failures == 0) {
    std::cout << "editor_core_test: ALL TESTS PASSED\n";
    return EXIT_SUCCESS;
  }
  std::cerr << "editor_core_test: " << g_failures << " FAILURE(S)\n";
  return EXIT_FAILURE;
}
