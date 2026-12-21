# Lerp Text Editor

Pure C++23 multi-tab Text & Code Editor (`lerp-edit`) built on [LerpKit](https://github.com/thelerp/lerpkit), featuring a custom C++23 Piece Table text buffer with transactional undo/redo, atomic `QSaveFile` persistence, HarfBuzz/BiDi text shaping via `QTextLayout`, and incremental 468-language syntax highlighting via `KF6::SyntaxHighlighting`.

## Dependencies
- [LerpKit](https://github.com/thelerp/lerpkit) (`find_package(LerpKit 1.0 REQUIRED)`)
- `Qt6::Core`, `Qt6::Gui`
- `KF6SyntaxHighlighting` (Tier-1, `Qt6::Core`/`Qt6::Gui` only, MIT)

## Build & Install

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local" \
  -DCMAKE_PREFIX_PATH="$HOME/.local"
cmake --build build -j"$(nproc)"
ctest --test-dir build --output-on-failure
cmake --install build --prefix "$HOME/.local"
```
