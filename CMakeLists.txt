cmake_minimum_required(VERSION 3.16)

project(mahali
    VERSION 1.2.5
    DESCRIPTION "POS + Inventory + Accounting + Sync (offline-first grocery)"
    LANGUAGES CXX)

include(GNUInstallDirs)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
# No Qt Designer (.ui) forms are used; AUTOUIC is disabled because its
# `ui_<name>.h` pattern would misclassify plain headers like "ui_helpers.h".
set(CMAKE_AUTOUIC OFF)

find_package(QT NAMES Qt6 REQUIRED COMPONENTS Core Sql Network Widgets HttpServer Test)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core Sql Network Widgets HttpServer Test PrintSupport)

# Translation catalogues. Consumed by apps/desktop/CMakeLists.txt, which
# compiles them with lrelease and embeds the resulting .qm under /i18n.
set(TS_FILES
    translations/mahali_ar.ts
    translations/mahali_fr.ts
    translations/mahali_en.ts)

# Qt6LinguistTools (and therefore qt_add_translations) is not shipped by every
# Qt6 package set, so resolve the lrelease tool directly and fall back to the
# classic add_custom_command pipeline in apps/desktop.
find_program(MAHALI_LRELEASE
    NAMES lrelease-qt6 lrelease6 lrelease
    HINTS
        ${QT6_INSTALL_PREFIX}/libexec
        ${QT6_INSTALL_PREFIX}/bin
        /usr/lib/qt6/bin
        /usr/lib/qt6/libexec
    DOC "Qt lrelease tool used to compile the .ts catalogues")
if(NOT MAHALI_LRELEASE)
    message(FATAL_ERROR
        "lrelease not found. Install qt6-l10n-tools (or the Qt LinguistTools "
        "development package) to build mahali-desktop.")
endif()
message(STATUS "mahali: lrelease = ${MAHALI_LRELEASE}")

add_subdirectory(core)
add_subdirectory(data)
add_subdirectory(network)
add_subdirectory(ui)
add_subdirectory(apps)

enable_testing()
add_subdirectory(tests)

# ---------------------------------------------------------------------------
# CPack: Linux .deb / .tar.gz and Windows NSIS installer.
#
# The install() rules live beside their targets (apps/desktop/CMakeLists.txt)
# so both CPack and a plain `cmake --install` produce the same layout.
# linuxdeploy is used separately for the self-contained AppImage; see
# packaging/linux/build-appimage.sh.
# ---------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME "mahali")
set(CPACK_PACKAGE_VENDOR "Mahali")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_DESCRIPTION
    "Mahali is an offline-first point of sale, inventory, accounting and phone-sync system for small grocery shops.")
set(CPACK_PACKAGE_CONTACT "Mahali Maintainers <maintainers@mahali.local>")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "Mahali")
set(CPACK_PACKAGE_EXECUTABLES "mahali-desktop" "Mahali")
set(CPACK_CREATE_DESKTOP_LINKS "mahali-desktop")
set(CPACK_PACKAGE_CHECKSUM "SHA256")
if(NOT WIN32)
    set(CPACK_STRIP_FILES ON)
endif()

if(WIN32)
    set(CPACK_GENERATOR "NSIS;ZIP")
    set(CPACK_NSIS_DISPLAY_NAME "Mahali")
    set(CPACK_NSIS_PACKAGE_NAME "Mahali")
    set(CPACK_NSIS_MUI_ICON "${CMAKE_SOURCE_DIR}/apps/desktop/mahali-orange.ico")
    set(CPACK_NSIS_INSTALLED_ICON_NAME "mahali-desktop.exe")
    set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
    set(CPACK_NSIS_MODIFY_PATH OFF)
    set(CPACK_NSIS_CONTACT "${CPACK_PACKAGE_CONTACT}")
elseif(APPLE)
    set(CPACK_GENERATOR "DragNDrop")
else()
    set(CPACK_GENERATOR "DEB;TGZ")
    set(CPACK_DEBIAN_PACKAGE_NAME "mahali")
    set(CPACK_DEBIAN_PACKAGE_MAINTAINER "${CPACK_PACKAGE_CONTACT}")
    set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
    # Runtime plugins are loaded dynamically, so dpkg-shlibdeps cannot see
    # them: the SQLite driver and the XCB platform integration are explicit
    # hard dependencies. CPack appends the shlibdeps-discovered Qt libraries to
    # this list.
    set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6sql6-sqlite, qt6-qpa-plugins")
    set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
endif()

include(CPack)