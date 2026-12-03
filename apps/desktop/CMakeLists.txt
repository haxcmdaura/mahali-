# qt_add_executable, not add_executable: on Windows it marks the target as a GUI
# application and links Qt's WinMain entry point itself. Linking Qt6::WinMain by
# hand fails at configure time ("target was not found") because it is not a
# public imported target.
# mahali.rc carries the taskbar icon and the exe metadata. Its .ico is resolved
# relative to the .rc, so both files must stay side by side in this directory.
qt_add_executable(mahali-desktop main.cpp mahali.rc)

if(WIN32)
    set_target_properties(mahali-desktop PROPERTIES
        WIN32_EXECUTABLE TRUE)
endif()


# rc.exe resolves the relative icon path in mahali.rc against its own working
# directory, which for the Visual Studio generator is the build tree. Adding the
# source directory passes it as an /I include path, so mahali-orange.ico
# resolves wherever rc.exe is invoked from.
target_include_directories(mahali-desktop PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(mahali-desktop
    PRIVATE
        mahali-ui
        Qt${QT_VERSION_MAJOR}::Widgets)

target_compile_definitions(mahali-desktop
    PRIVATE
        MAHALI_VERSION="${PROJECT_VERSION}")

# Classic lrelease pipeline (the Qt6LinguistTools package that provides
# qt_add_translations is not always installed). Each .ts is compiled to a .qm
# and the results are embedded under the /i18n resource prefix, so the
# catalogues ship inside the binary and load from ":/i18n/mahali_<code>.qm".
set(TS_BUILD_DIR ${CMAKE_CURRENT_BINARY_DIR}/translations)
file(MAKE_DIRECTORY ${TS_BUILD_DIR})

set(TS_QM_FILES)
set(TS_QRC_BODY "")
foreach(ts_file IN LISTS TS_FILES)
    get_filename_component(ts_stem ${ts_file} NAME_WE)
    set(ts_abs "${PROJECT_SOURCE_DIR}/${ts_file}")
    set(qm_file "${TS_BUILD_DIR}/${ts_stem}.qm")
    add_custom_command(
        OUTPUT ${qm_file}
        COMMAND ${MAHALI_LRELEASE} ${ts_abs} -qm ${qm_file}
        DEPENDS ${ts_abs}
        COMMENT "lrelease ${ts_file}"
        VERBATIM)
    list(APPEND TS_QM_FILES ${qm_file})
    string(APPEND TS_QRC_BODY "        <file>${ts_stem}.qm</file>\n")
endforeach()

file(WRITE ${TS_BUILD_DIR}/mahali_translations.qrc
"<!DOCTYPE RCC>
<RCC>
    <qresource prefix=\"/i18n\">
${TS_QRC_BODY}    </qresource>
</RCC>
")

add_custom_target(mahali_translations ALL DEPENDS ${TS_QM_FILES})
add_dependencies(mahali-desktop mahali_translations)
target_sources(mahali-desktop PRIVATE ${TS_QM_FILES} ${TS_BUILD_DIR}/mahali_translations.qrc)

# ---------------------------------------------------------------------------
# Install layout shared by `cmake --install`, CPack DEB/NSIS and the AppImage
# script. On Linux this becomes /usr/bin/mahali-desktop plus a desktop entry,
# an icon and the compiled catalogues; the catalogue files are also embedded in
# the binary, but installing them keeps translators able to override them.
# ---------------------------------------------------------------------------
# Linux follows the FHS (/usr/bin); NSIS keeps the executable at the install
# root so its generated Start Menu/desktop shortcuts and the embedded icon name
# ("mahali-desktop.exe") resolve without extra NSIS scripting.
if(WIN32)
    set(MAHALI_INSTALL_RUNTIME_DIR ".")
else()
    set(MAHALI_INSTALL_RUNTIME_DIR "${CMAKE_INSTALL_BINDIR}")
endif()

install(TARGETS mahali-desktop
    RUNTIME DESTINATION ${MAHALI_INSTALL_RUNTIME_DIR})

install(FILES ${TS_QM_FILES}
    DESTINATION ${CMAKE_INSTALL_DATADIR}/mahali/translations)

install(FILES ${PROJECT_SOURCE_DIR}/README.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR})

if(UNIX AND NOT APPLE)
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/mahali.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES ${PROJECT_SOURCE_DIR}/packaging/linux/mahali.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
        RENAME mahali.png)
endif()

if(WIN32)
    # The .rc already embeds the icon in the executable; the extra copy gives
    # the NSIS shortcut a stable icon path and keeps the installer self-contained.
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/mahali-orange.ico
        DESTINATION ${MAHALI_INSTALL_RUNTIME_DIR}
        RENAME mahali.ico)

    # Qt DLLs and plugins must be in the staged tree before CPack builds NSIS.
    # Running windeployqt from an install(CODE) rule means both `cpack -G NSIS`
    # and `cmake --install` (used by packaging/windows/build-installer.ps1)
    # produce a runnable folder without a separate manual step.
    find_program(MAHALI_WINDEPLOYQT
        NAMES windeployqt windeployqt.exe
        HINTS
            "${QT6_INSTALL_PREFIX}/bin"
            "${Qt6_DIR}/../../../bin"
        DOC "Qt windeployqt used to bundle Qt DLLs into the Windows installer")
    if(MAHALI_WINDEPLOYQT)
        install(CODE "
            execute_process(
                COMMAND \"${MAHALI_WINDEPLOYQT}\" --release --compiler-runtime
                        --no-translations
                        \"\${CMAKE_INSTALL_PREFIX}/${MAHALI_INSTALL_RUNTIME_DIR}/mahali-desktop.exe\"
                RESULT_VARIABLE _mahali_windeploy_result)
            if(NOT _mahali_windeploy_result EQUAL 0)
                message(FATAL_ERROR
                    \"windeployqt failed (exit \${_mahali_windeploy_result}); the installer would not contain Qt.\")
            endif()
        ")
    else()
        message(WARNING
            "windeployqt was not found. Add Qt's bin directory to PATH or pass "
            "-DMAHALI_WINDEPLOYQT=/path/to/windeployqt.exe; otherwise the NSIS "
            "package will not contain the Qt runtime.")
    endif()
endif()
