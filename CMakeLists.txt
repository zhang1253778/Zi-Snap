cmake_minimum_required(VERSION 3.25)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" _zisnap_default_version)
string(STRIP "${_zisnap_default_version}" _zisnap_default_version)
set(ZISNAP_VERSION_OVERRIDE "" CACHE STRING "Override semantic version (e.g. from CI release tag)")
if(ZISNAP_VERSION_OVERRIDE)
    set(_zisnap_project_version "${ZISNAP_VERSION_OVERRIDE}")
else()
    set(_zisnap_project_version "${_zisnap_default_version}")
endif()
project(ZiSnap VERSION ${_zisnap_project_version} LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Concurrent Network)
include(CTest)
include(GNUInstallDirs)
option(ZISNAP_DEPLOY_RUNTIME "Package the Qt runtime with ZiSnap" OFF)
option(ZISNAP_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(zisnap_cgif STATIC
    third_party/cgif/cgif.c
    third_party/cgif/cgif_raw.c
    third_party/cgif/cgif_rgb.c
)
target_include_directories(zisnap_cgif PUBLIC third_party/cgif)

add_library(zisnap_quirc STATIC
    third_party/quirc/quirc.c
    third_party/quirc/decode.c
    third_party/quirc/identify.c
    third_party/quirc/version_db.c
)
target_include_directories(zisnap_quirc PUBLIC third_party/quirc)
if(UNIX AND NOT APPLE)
    target_link_libraries(zisnap_quirc PRIVATE m)
endif()

add_library(zisnap_cld2 STATIC
    third_party/cld2/internal/cldutil.cc
    third_party/cld2/internal/cldutil_shared.cc
    third_party/cld2/internal/compact_lang_det.cc
    third_party/cld2/internal/compact_lang_det_hint_code.cc
    third_party/cld2/internal/compact_lang_det_impl.cc
    third_party/cld2/internal/debug_empty.cc
    third_party/cld2/internal/fixunicodevalue.cc
    third_party/cld2/internal/generated_entities.cc
    third_party/cld2/internal/generated_language.cc
    third_party/cld2/internal/generated_ulscript.cc
    third_party/cld2/internal/getonescriptspan.cc
    third_party/cld2/internal/lang_script.cc
    third_party/cld2/internal/offsetmap.cc
    third_party/cld2/internal/scoreonescriptspan.cc
    third_party/cld2/internal/tote.cc
    third_party/cld2/internal/utf8statetable.cc
    third_party/cld2/internal/cld_generated_cjk_uni_prop_80.cc
    third_party/cld2/internal/cld2_generated_cjk_compatible.cc
    third_party/cld2/internal/cld_generated_cjk_delta_bi_4.cc
    third_party/cld2/internal/generated_distinct_bi_0.cc
    third_party/cld2/internal/cld2_generated_quadchrome_2.cc
    third_party/cld2/internal/cld2_generated_deltaoctachrome.cc
    third_party/cld2/internal/cld2_generated_distinctoctachrome.cc
    third_party/cld2/internal/cld_generated_score_quad_octa_2.cc
)
target_include_directories(zisnap_cld2 SYSTEM PUBLIC third_party/cld2/public)
target_compile_features(zisnap_cld2 PRIVATE cxx_std_11)

set(ZISNAP_RESOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/app/resources")

add_library(zisnap_core STATIC
    src/core/actions/action_registry.cpp
    src/core/actions/capture_toolbar.cpp
    src/core/annotation/annotation_document.cpp
    src/core/annotation/capture_annotation.cpp
    src/core/capture/capture_media.cpp
    src/core/capture/capture_selection.cpp
    src/core/capture/capture_session_controller.cpp
    src/core/capture/long_image.cpp
    src/core/config/app_logger.cpp
    src/core/config/capture_history.cpp
    src/core/config/capture_output.cpp
    src/core/config/capture_preferences.cpp
    src/core/config/clipboard_history.cpp
    src/core/config/single_instance_guard.cpp
    src/core/imaging/collage_document.cpp
    src/core/imaging/coordinate_mapper.cpp
    src/core/imaging/document_merge.cpp
    src/core/imaging/document_exporter.cpp
    src/core/imaging/document_pdf_writer.cpp
    src/core/imaging/document_pptx_writer.cpp
    src/core/imaging/export_service.cpp
    src/core/imaging/image_edit_document.cpp
    src/core/imaging/image_io.cpp
    src/core/text/model_manager.cpp
    src/core/text/ocr_service.cpp
    src/core/text/offline_model_downloader.cpp
    src/core/text/offline_translation.cpp
    src/core/text/ppocr_engine.cpp
    src/core/text/safe_archive.cpp
    src/core/text/text_ocr_tesseract.cpp
    src/core/text/translation_service.cpp
    src/core/text/translation_http.cpp
    src/core/text/translation_online.cpp
    src/core/text/translation_api.cpp
    src/core/text/translation_openai.cpp
    src/core/text/update_checker.cpp
    src/core/vision/qrcode_service.cpp
)
target_include_directories(zisnap_core PUBLIC src/core PRIVATE src/internal)
target_link_libraries(zisnap_core PUBLIC Qt6::Core Qt6::Gui PRIVATE Qt6::Concurrent Qt6::Network zisnap_cgif zisnap_quirc zisnap_cld2)
if(WIN32)
    target_link_libraries(zisnap_core PRIVATE ole32)
endif()
set_target_properties(zisnap_core PROPERTIES AUTOMOC ON)

add_library(zisnap_platform STATIC
    src/platform/capture_recording.cpp
    src/platform/clipboard_monitor.cpp
    src/platform/clipboard_paste.cpp
    src/platform/recording_thumbnail.cpp
    src/platform/global_shortcut.cpp
)
target_include_directories(zisnap_platform PUBLIC src/platform PRIVATE src/internal)
target_link_libraries(zisnap_platform PUBLIC zisnap_core)

add_library(zisnap_ui STATIC
    src/ui/capture/capture_session.cpp
    src/ui/editor/image_editor_window.cpp
    src/ui/editor/image_workspace.cpp
    src/ui/editor/long_capture_review.cpp
    src/ui/editor/pinned_image_window.cpp
    src/ui/editor/workspace_picture.cpp
    src/ui/capture/long_capture.cpp
    src/ui/overlay/region_overlay.cpp
    src/ui/overlay/region_overlay_hud.cpp
    src/ui/overlay/region_overlay_tools.cpp
    src/ui/settings/settings_about_page.cpp
    src/ui/settings/settings_appearance_page.cpp
    src/ui/settings/settings_features_page.cpp
    src/ui/settings/settings_ocr_page.cpp
    src/ui/settings/settings_translation_page.cpp
    src/ui/settings/settings_output_page.cpp
    src/ui/settings/settings_clipboard_page.cpp
    src/ui/settings/settings_shortcuts_page.cpp
    src/ui/settings/settings_window.cpp
    src/ui/text/text_tools.cpp
    src/ui/theme/brand_icons.cpp
    src/ui/theme/theme_manager.cpp
    src/ui/annotation/annotation_canvas.cpp
    src/ui/annotation/annotation_options_bar.cpp
    src/ui/annotation/annotation_popovers.cpp
    src/ui/annotation/annotation_selection_controller.cpp
    src/ui/history/capture_history_page.cpp
    src/ui/history/history_entry_card.cpp
    src/ui/history/history_preview_popup.cpp
    src/ui/text/capture_ocr_view.cpp
    src/ui/overlay/capture_toolbar_widgets.cpp
    src/ui/text/capture_translation_view.cpp
    src/ui/editor/collage_canvas.cpp
    src/ui/editor/collage_workspace.cpp
    src/ui/text/dict_popover.cpp
    src/ui/editor/document_merge_workspace.cpp
    src/ui/editor/editor_image_files.cpp
    src/ui/clipboard/clipboard_popup.cpp
    src/ui/common/floating_tip.cpp
    src/ui/overlay/pixel_magnifier.cpp
    src/ui/common/popover_bubble.cpp
    src/ui/common/popup_menu.cpp
    src/ui/common/prop_slider.cpp
    src/ui/common/qr_result_card.cpp
    src/ui/text/quick_translation_page.cpp
    src/ui/capture/recording_annotation_overlay.cpp
    src/ui/common/reorderable_image_list.cpp
    src/ui/settings/settings_controls.cpp
    src/ui/settings/toolbar_appearance.cpp
)
set_target_properties(zisnap_ui PROPERTIES AUTOMOC ON)
qt_add_resources(zisnap_ui "zisnap_brand"
    PREFIX "/zisnap"
    BASE "${ZISNAP_RESOURCES}"
    FILES
        "${ZISNAP_RESOURCES}/icons/app/icon-16.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-20.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-24.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-32.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-40.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-48.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-64.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-128.png"
        "${ZISNAP_RESOURCES}/icons/app/icon-256.png"
        "${ZISNAP_RESOURCES}/icons/tray/ZiSnapTemplate.png"
        "${ZISNAP_RESOURCES}/icons/tray/ZiSnapTemplate@2x.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-16.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-24.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-32.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-36.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-44.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-64.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-16.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-24.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-32.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-36.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-44.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-64.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-accent-16.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-accent-24.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-accent-32.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-accent-36.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-accent-44.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-light-accent-64.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-accent-16.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-accent-24.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-accent-32.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-accent-36.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-accent-44.png"
        "${ZISNAP_RESOURCES}/icons/tray/tray-dark-accent-64.png"
)
target_include_directories(zisnap_ui PUBLIC src/ui)
target_link_libraries(zisnap_ui PUBLIC Qt6::Widgets zisnap_core PRIVATE Qt6::Concurrent zisnap_platform)

qt_add_executable(ZiSnap WIN32 MACOSX_BUNDLE
    src/app/main.cpp
    src/app/application.cpp
    src/app/application_capture.cpp
    src/app/application_clipboard.cpp
    src/app/application_windows.cpp
)
qt_add_resources(ZiSnap "snowair_design"
    PREFIX "/snowair"
    BASE "${ZISNAP_RESOURCES}"
    FILES "${ZISNAP_RESOURCES}/SnowAirIcons.ttf"
)
target_compile_definitions(ZiSnap PRIVATE ZISNAP_VERSION="${PROJECT_VERSION}")
target_link_libraries(ZiSnap PRIVATE zisnap_ui zisnap_platform zisnap_core)

foreach(target IN ITEMS zisnap_core zisnap_platform zisnap_ui ZiSnap)
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8 /W4 /wd4100 /wd4127)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
        if(ZISNAP_ENABLE_SANITIZERS)
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
endforeach()

if(APPLE)
    enable_language(OBJCXX)
    option(ZISNAP_SIGN_LOCAL_BUNDLE "Sign the local macOS application bundle" ON)
    set(ZISNAP_CODESIGN_IDENTITY "ZiSnap Local Dev" CACHE STRING "Local macOS code-signing identity")
    set(ZISNAP_BUNDLE_NAME "ZiSnap" CACHE STRING "macOS application bundle output name (ZiSnap or *-test)")
    set(ZISNAP_BUNDLE_OUTPUT_DIR "" CACHE PATH "Output directory for the macOS .app bundle")
    if(ZISNAP_SIGN_LOCAL_BUNDLE AND NOT ZISNAP_CODESIGN_IDENTITY STREQUAL "ZiSnap Local Dev")
        message(FATAL_ERROR "Local macOS builds require ZISNAP_CODESIGN_IDENTITY=ZiSnap Local Dev.")
    endif()
    if(ZISNAP_SIGN_LOCAL_BUNDLE AND NOT (ZISNAP_BUNDLE_NAME STREQUAL "ZiSnap" OR ZISNAP_BUNDLE_NAME MATCHES "-test$"))
        message(FATAL_ERROR "Local macOS builds require ZISNAP_BUNDLE_NAME to be 'ZiSnap' or end with '-test' (got '${ZISNAP_BUNDLE_NAME}').")
    endif()
    if(ZISNAP_BUNDLE_OUTPUT_DIR)
        set(_zisnap_bundle_output_dir "${ZISNAP_BUNDLE_OUTPUT_DIR}")
    elseif(ZISNAP_SIGN_LOCAL_BUNDLE)
        set(_zisnap_bundle_output_dir "${CMAKE_SOURCE_DIR}/build-local")
    else()
        set(_zisnap_bundle_output_dir "")
    endif()
    set(ZISNAP_BUNDLE_EXECUTABLE "${ZISNAP_BUNDLE_NAME}")
    find_library(APPKIT_FRAMEWORK AppKit REQUIRED)
    find_library(APPLICATIONSERVICES_FRAMEWORK ApplicationServices REQUIRED)
    find_library(AVFOUNDATION_FRAMEWORK AVFoundation REQUIRED)
    find_library(CARBON_FRAMEWORK Carbon REQUIRED)
    find_library(COREGRAPHICS_FRAMEWORK CoreGraphics REQUIRED)
    find_library(COREMEDIA_FRAMEWORK CoreMedia REQUIRED)
    find_library(COREVIDEO_FRAMEWORK CoreVideo REQUIRED)
    find_library(QUARTZCORE_FRAMEWORK QuartzCore REQUIRED)
    find_library(SCREENCAPTUREKIT_FRAMEWORK ScreenCaptureKit REQUIRED)
    find_library(SECURITY_FRAMEWORK Security REQUIRED)
    find_library(VISION_FRAMEWORK Vision REQUIRED)

    configure_file(src/app/Info.plist.in "${CMAKE_CURRENT_BINARY_DIR}/ZiSnap-Info.plist" @ONLY)

    set(ZISNAP_MACOS_ICON "${ZISNAP_RESOURCES}/ZiSnap.icns")
    set_source_files_properties("${ZISNAP_MACOS_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(ZiSnap PRIVATE "${ZISNAP_MACOS_ICON}")
    set_property(TARGET ZiSnap APPEND PROPERTY LINK_DEPENDS "${ZISNAP_MACOS_ICON}")
    set(zisnap_macos_sources
        src/platform/macos/capture_media_macos.mm
        src/platform/macos/clipboard_monitor_macos.mm
        src/platform/macos/clipboard_panel_macos.mm
        src/platform/macos/menu_bar_macos.mm
        src/platform/macos/recording_thumbnail_macos.mm
        src/platform/macos/screen_capture_macos.mm
        src/platform/macos/text_ocr_macos.mm
        src/platform/macos/translation_key_macos.mm
    )
    target_sources(zisnap_platform PRIVATE ${zisnap_macos_sources})
    set_source_files_properties(${zisnap_macos_sources} PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    set_target_properties(zisnap_platform PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
    set_target_properties(ZiSnap PROPERTIES
        OUTPUT_NAME "${ZISNAP_BUNDLE_NAME}"
        MACOSX_BUNDLE_GUI_IDENTIFIER io.github.zhang1253778.zisnap
        MACOSX_BUNDLE_ICON_FILE ZiSnap.icns
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/ZiSnap-Info.plist"
    )
    if(_zisnap_bundle_output_dir)
        set_target_properties(ZiSnap PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${_zisnap_bundle_output_dir}"
        )
    endif()
    target_link_libraries(zisnap_platform PRIVATE
        Qt6::Widgets
        "${APPKIT_FRAMEWORK}"
        "${APPLICATIONSERVICES_FRAMEWORK}"
        "${CARBON_FRAMEWORK}"
        "${COREGRAPHICS_FRAMEWORK}"
        "${COREMEDIA_FRAMEWORK}"
        "${COREVIDEO_FRAMEWORK}"
        "${QUARTZCORE_FRAMEWORK}"
        "${AVFOUNDATION_FRAMEWORK}"
        "${SCREENCAPTUREKIT_FRAMEWORK}"
        "${SECURITY_FRAMEWORK}"
        "${VISION_FRAMEWORK}"
    )
    if(ZISNAP_SIGN_LOCAL_BUNDLE)
        find_program(CODESIGN_EXECUTABLE codesign REQUIRED)
        set(zisnap_check_signing "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckLocalSigningIdentity.cmake")
        add_custom_target(zisnap_check_local_signing
            COMMAND "${CMAKE_COMMAND}" -P "${zisnap_check_signing}"
            VERBATIM
        )
        add_dependencies(ZiSnap zisnap_check_local_signing)
        add_custom_command(TARGET ZiSnap POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:ZiSnap>/Resources"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ZISNAP_MACOS_ICON}" "$<TARGET_BUNDLE_CONTENT_DIR:ZiSnap>/Resources/ZiSnap.icns"
            COMMAND "${CODESIGN_EXECUTABLE}" --force --sign "${ZISNAP_CODESIGN_IDENTITY}" --timestamp=none "$<TARGET_BUNDLE_DIR:ZiSnap>"
            VERBATIM
        )
    endif()
elseif(WIN32)
    set(ZISNAP_WIN_ICON "${ZISNAP_RESOURCES}/ZiSnap.ico")
    configure_file(src/app/zisnap.rc.in "${CMAKE_CURRENT_BINARY_DIR}/zisnap.rc" @ONLY)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/zisnap.rc" PROPERTIES OBJECT_DEPENDS "${ZISNAP_WIN_ICON}")
    target_sources(ZiSnap PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/zisnap.rc")
    if(MSVC)
        target_sources(ZiSnap PRIVATE src/app/zisnap.manifest)
    endif()
    target_sources(zisnap_platform PRIVATE src/platform/application_menu_qt.cpp
        src/platform/windows/screen_capture_windows.cpp src/platform/text_ocr.cpp src/platform/translation_key.cpp)
    target_link_libraries(zisnap_platform PRIVATE Qt6::Widgets dwmapi user32 shell32 ole32 uiautomationcore advapi32)
    if(MSVC)
        target_link_libraries(zisnap_platform PRIVATE windowsapp)
    endif()
else()
    target_sources(zisnap_platform PRIVATE src/platform/application_menu_qt.cpp
        src/platform/screen_capture_unsupported.cpp src/platform/text_ocr.cpp src/platform/translation_key.cpp)
    target_link_libraries(zisnap_platform PRIVATE Qt6::Widgets)
endif()

if(ZISNAP_DEPLOY_RUNTIME)
    set(zisnap_deploy_options)
    if(APPLE)
        # macdeployqt uses the installed executable's search paths to locate Qt.
        set_property(TARGET ZiSnap PROPERTY INSTALL_RPATH_USE_LINK_PATH TRUE)
        if(ZISNAP_SIGN_LOCAL_BUNDLE)
            install(SCRIPT "${zisnap_check_signing}")
            set(zisnap_deploy_options DEPLOY_TOOL_OPTIONS "-codesign=${ZISNAP_CODESIGN_IDENTITY}")
        else()
            # CI packages use an independent signing identity.
            set(zisnap_deploy_options DEPLOY_TOOL_OPTIONS "-codesign=-")
        endif()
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
