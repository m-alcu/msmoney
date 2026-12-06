cmake_minimum_required(VERSION 3.16)
project(msmoney C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# SDL3 on this system is installed in /usr/local; its exported CMake config is
# broken, so locate it through pkg-config instead.
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)
add_library(SDL3::SDL3 ALIAS PkgConfig::SDL3)

# vendored SQLite amalgamation (same as musicbox/fotografo): all data lives in
# one msmoney.db file
find_package(Threads REQUIRED)
add_library(sqlite3 STATIC src/vendor/sqlite/sqlite3.c)
target_include_directories(sqlite3 PUBLIC src/vendor/sqlite)
target_compile_definitions(sqlite3 PRIVATE SQLITE_THREADSAFE=1 SQLITE_DQS=0
    SQLITE_OMIT_LOAD_EXTENSION)
target_link_libraries(sqlite3 PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX)
    target_link_libraries(sqlite3 PUBLIC m)
endif()

set(IMGUI_DIR src/vendor/imgui)
add_executable(msmoney
    src/main.cpp
    src/model.cpp
    src/store.cpp
    src/quote.cpp
    src/ui.cpp
    src/tabs.cpp
    src/forms.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/imgui_impl_sdlrenderer3.cpp
)
target_include_directories(msmoney PRIVATE ${IMGUI_DIR})
target_link_libraries(msmoney PRIVATE SDL3::SDL3 sqlite3)

# unit tests for the model + storage layer; no SDL or ImGui involved
enable_testing()
add_executable(model_tests tests/model_tests.cpp src/model.cpp src/store.cpp)
target_include_directories(model_tests PRIVATE src)
target_link_libraries(model_tests PRIVATE sqlite3)
add_test(NAME model_tests COMMAND model_tests)
