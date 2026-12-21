cmake_minimum_required(VERSION 3.22)
project(lerp-editor VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LerpKit 1.0 REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Gui)
find_package(KF6SyntaxHighlighting REQUIRED)

lerpkit_add_app(edit
  APP_SOURCE src/EditorApp.cpp
  CORE_SOURCES
    core/PieceTable.cpp
    core/SyntaxEngine.cpp
    core/EditorCore.cpp
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/core"
  EXTRA_LIBS
    Qt6::Core
    Qt6::Gui
    KF6::SyntaxHighlighting
  DESKTOP_FILES desktop/org.lerp.TextEditor.desktop
)

set(LERP_EDITOR_UI_SOURCES
  src/CodeCanvas.cpp
  src/EditorDialogs.cpp
)
target_sources(lerpkit-edit PRIVATE ${LERP_EDITOR_UI_SOURCES})
if(TARGET lerp-edit-compiled)
  target_sources(lerp-edit-compiled PRIVATE ${LERP_EDITOR_UI_SOURCES})
endif()

target_compile_options(lerp-core-edit PRIVATE -Wall -Wextra)
target_compile_options(lerpkit-edit PRIVATE -Wall -Wextra)

option(LERP_EDITOR_BUILD_TESTS "Build EditorCore unit tests" ON)
if(LERP_EDITOR_BUILD_TESTS)
  enable_testing()
  add_executable(tst_editor_core tests/editor_core_test.cpp)
  target_link_libraries(tst_editor_core PRIVATE lerp-core-edit Qt6::Core)
  target_compile_options(tst_editor_core PRIVATE -Wall -Wextra -O2)
  add_test(NAME editor_core COMMAND tst_editor_core)
endif()
