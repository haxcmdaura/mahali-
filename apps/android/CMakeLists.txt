# Android POS target — included by apps/CMakeLists.txt only when the CMake kit
# sets ANDROID (the Qt-for-Android toolchain always does). The guard below still
# trips if the directory is ever reached on a desktop kit, so a mistaken
# configure fails here instead of at link time.

if(NOT ANDROID)
    message(FATAL_ERROR "mahali-android requires an Android toolchain (ANDROID).")
endif()

# Qt's androiddeployqt adds --release to the APK when the CMake build type is
# Release, which also drops debug symbols and enables the release Gradle build
# type (R8/minify, configured in android/build.gradle). Default to it when the
# caller did not choose a type, so a plain configure does not silently produce
# a debuggable package.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING
        "Build type (Release is required for a shippable APK)" FORCE)
    message(STATUS "mahali-android: CMAKE_BUILD_TYPE defaulted to Release")
endif()

find_package(Qt6 REQUIRED COMPONENTS Quick QuickControls2 Multimedia Bluetooth)

# Barcode/QR decoding. zxing-cpp is built as a static library and linked into the
# phone binary; the app only needs its reader, not the writer/examples/tests.
include(FetchContent)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_BLACKBOX_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_WRITERS OFF CACHE BOOL "" FORCE)
set(BUILD_READERS ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(zxing_cpp
    GIT_REPOSITORY https://github.com/zxing-cpp/zxing-cpp.git
    GIT_TAG v2.2.0
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(zxing_cpp)

qt_add_executable(mahali-android
    main.cpp
    android_backend.cpp
    printer_receipt.h)

# The QML side of the shell, registered as the module "Mahali". QTP0001 is
# not set anywhere in this project, so the resource prefix is "/" and the
# module lands at qrc:/Mahali/ — main.cpp loads qrc:/Mahali/qml/main.qml.
set_source_files_properties(qml/theme/Theme.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(mahali-android
    URI Mahali
    VERSION 1.2
    QML_FILES
        qml/main.qml
        qml/theme/Theme.qml
        qml/components/AppButton.qml
        qml/components/AppCard.qml
        qml/components/AppTextField.qml
        qml/components/BarcodeScanner.qml
        qml/components/EmptyState.qml
        qml/components/M3Icon.qml
        qml/components/M3NavigationBar.qml
        qml/components/M3TopBar.qml
        qml/PosPage.qml
        qml/ProductListPage.qml
        qml/ProductEditorDialog.qml
        qml/CustomerListPage.qml
        qml/CustomerEditorDialog.qml
        qml/InvoicesPage.qml
        qml/PurchasesPage.qml
        qml/SaleDetailDialog.qml
        qml/OccasionsPage.qml
        qml/SupplierInvoicePage.qml
        qml/CameraDialog.qml
        qml/SettingsPage.qml
        qml/WelcomePage.qml
        qml/PlaceholderPage.qml
    RESOURCES
        qml/logo.jpg)

# The app's own QML types are reached through relative directory imports
# rather than importing the Mahali module itself. That keeps type lookup
# independent of the engine's module import path; the theme directory also
# carries its own qmldir so Theme is registered as a singleton.
qt_add_resources(mahali-android "theme_qmldir"
    PREFIX "/Mahali/qml/theme"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/qml/theme"
    FILES qml/theme/qmldir)

# The camera permission cannot be granted at runtime unless it is declared in
# the manifest first. Qt's generated default manifest has no CAMERA entry, so
# the package source directory supplies one and keeps Qt's insert placeholders
# for the permissions/features the rest of the app needs (INTERNET, ...).
# Besides the manifest, this directory supplies build.gradle (release
# minify/shrink + optional keystore signing) and proguard-rules.pro. Qt's
# androiddeployqt copies them over its generated Gradle project.
set_target_properties(mahali-android PROPERTIES
    QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android"
    # Android stores a monotonically increasing integer code (major*10000 +
    # minor*100 + patch) and the human-facing version shown in the store/app
    # info. Both follow the root project VERSION.
    QT_ANDROID_VERSION_CODE 10205
    QT_ANDROID_VERSION_NAME "1.2.5")


# mahali-core / mahali-data are the same libraries the desktop build links, so
# the phone reads the identical schema and repositories. Qt6::Sql comes with
# mahali-data but is named here as well because Database talks to it directly.
target_link_libraries(mahali-android
    PRIVATE
        mahali-core
        mahali-data
        mahali-network
        Qt6::Quick
        Qt6::QuickControls2
        Qt6::Multimedia
        Qt6::Bluetooth
        Qt6::Sql
        ZXing::ZXing)
