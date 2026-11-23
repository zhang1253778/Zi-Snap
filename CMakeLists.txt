cmake_minimum_required(VERSION 3.25)
project(ZiSnap VERSION 0.1.0 LANGUAGES CXX)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent Network)
include(CTest)
include(GNUInstallDirs)
option(ZISNAP_DEPLOY_RUNTIME "Package the Qt runtime with ZiSnap" OFF)

qt_add_executable(ZiSnap WIN32 MACOSX_BUNDLE
    app/main.cpp
    app/capture_annotation.cpp
    app/capture_history.cpp
    app/capture_media.cpp
    app/capture_session.cpp
    app/capture_preferences.cpp
    app/settings_window.cpp
    app/global_shortcut.cpp
    app/region_overlay.cpp
    app/image_workspace.cpp
    app/text_tools.cpp
    app/text_ocr_tesseract.cpp
)
qt_add_resources(ZiSnap "snowair_design"
    PREFIX "/snowair"
    BASE "Native/Src/Res"
    FILES "Native/Src/Res/SnowAirIcons.ttf"
)
target_compile_features(ZiSnap PRIVATE cxx_std_20)
target_compile_definitions(ZiSnap PRIVATE ZISNAP_VERSION="${PROJECT_VERSION}")
target_link_libraries(ZiSnap PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::Network)

if(APPLE)
    enable_language(OBJCXX)
    option(ZISNAP_SIGN_LOCAL_BUNDLE "Ad-hoc sign the local macOS application bundle" OFF)
    find_library(APPKIT_FRAMEWORK AppKit REQUIRED)
    find_library(APPLICATIONSERVICES_FRAMEWORK ApplicationServices REQUIRED)
    find_library(CARBON_FRAMEWORK Carbon REQUIRED)
    find_library(COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
    find_library(SCREENCAPTUREKIT_FRAMEWORK ScreenCaptureKit REQUIRED)
    find_library(VISION_FRAMEWORK Vision REQUIRED)

    set(ZISNAP_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/app/resources/ZiSnap.icns")
    set_source_files_properties("${ZISNAP_MACOS_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(ZiSnap PRIVATE app/menu_bar_macos.mm app/screen_capture_macos.mm app/text_ocr_macos.mm "${ZISNAP_MACOS_ICON}")
    set_property(TARGET ZiSnap APPEND PROPERTY LINK_DEPENDS "${ZISNAP_MACOS_ICON}")
    set_source_files_properties(app/menu_bar_macos.mm app/screen_capture_macos.mm app/text_ocr_macos.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(ZiSnap PROPERTIES
        OBJCXX_STANDARD 20
        OBJCXX_STANDARD_REQUIRED YES
        MACOSX_BUNDLE_GUI_IDENTIFIER io.github.zhang1253778.zisnap
        MACOSX_BUNDLE_ICON_FILE ZiSnap.icns
    )
    target_link_libraries(ZiSnap PRIVATE
        "${APPKIT_FRAMEWORK}"
        "${APPLICATIONSERVICES_FRAMEWORK}"
        "${CARBON_FRAMEWORK}"
        "${COREGRAPHICS_FRAMEWORK}"
        "${SCREENCAPTUREKIT_FRAMEWORK}"
        "${VISION_FRAMEWORK}"
    )
    if(ZISNAP_SIGN_LOCAL_BUNDLE)
        find_program(CODESIGN_EXECUTABLE codesign REQUIRED)
        add_custom_command(TARGET ZiSnap POST_BUILD
            COMMAND "${CODESIGN_EXECUTABLE}" --force --sign - --timestamp=none "$<TARGET_BUNDLE_DIR:ZiSnap>"
            VERBATIM
        )
    endif()
elseif(WIN32)
    target_sources(ZiSnap PRIVATE app/screen_capture_windows.cpp)
    target_link_libraries(ZiSnap PRIVATE dwmapi user32 ole32 uiautomationcore)
    if(MSVC)
        target_compile_options(ZiSnap PRIVATE /utf-8)
        target_link_libraries(ZiSnap PRIVATE windowsapp)
    endif()
else()
    target_sources(ZiSnap PRIVATE app/screen_capture_unsupported.cpp)
endif()

if(ZISNAP_DEPLOY_RUNTIME)
    set(zisnap_deploy_options)
    if(APPLE)
        # macdeployqt uses the installed executable's search paths to locate Qt.
        set_property(TARGET ZiSnap PROPERTY INSTALL_RPATH_USE_LINK_PATH TRUE)
        # Older Qt releases only sign the finished bundle when an identity is specified.
        set(zisnap_deploy_options DEPLOY_TOOL_OPTIONS "-codesign=-")
    elseif(MSVC)
        # Put the redistributable DLLs beside the executable in the portable ZIP.
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
        include(InstallRequiredSystemLibraries)
    endif()
    install(TARGETS ZiSnap
        BUNDLE DESTINATION .
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
    qt_generate_deploy_app_script(
        TARGET ZiSnap
        OUTPUT_SCRIPT zisnap_deploy_script
        NO_TRANSLATIONS
        NO_COMPILER_RUNTIME
        ${zisnap_deploy_options}
    )
    install(SCRIPT "${zisnap_deploy_script}")
    install(FILES LICENSE NOTICE DESTINATION .)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
