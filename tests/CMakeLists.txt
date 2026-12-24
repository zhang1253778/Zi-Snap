find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_executable(ZiSnapOcrFixture tesseract_fixture.cpp)
target_compile_features(ZiSnapOcrFixture PRIVATE cxx_std_17)

set(ZISNAP_TEST_ENV "QT_QPA_PLATFORM=offscreen" "QT_FORCE_STDERR_LOGGING=1")
if(WIN32)
    file(TO_CMAKE_PATH "$ENV{SystemRoot}" _zisnap_sysroot)
    if(NOT _zisnap_sysroot)
        set(_zisnap_sysroot "C:/Windows")
    endif()
    list(APPEND ZISNAP_TEST_ENV "QT_QPA_FONTDIR=${_zisnap_sysroot}/Fonts")
endif()

function(zisnap_add_core_test test_name target_name source_file)
    cmake_parse_arguments(ARG "WHOLE_ARCHIVE;NEEDS_OCR_FIXTURE" "" "" ${ARGN})
    qt_add_executable(${target_name} ${source_file})
    target_include_directories(${target_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    if(ARG_WHOLE_ARCHIVE)
        # Check every core object for Widgets references, including objects the tests never call.
        target_link_libraries(${target_name} PRIVATE Qt6::Test Qt6::Network "$<LINK_LIBRARY:WHOLE_ARCHIVE,zisnap_core>")
    else()
        target_link_libraries(${target_name} PRIVATE Qt6::Test Qt6::Network zisnap_core)
    endif()
    if(ARG_NEEDS_OCR_FIXTURE)
        add_dependencies(${target_name} ZiSnapOcrFixture)
        target_compile_definitions(${target_name} PRIVATE ZISNAP_TEST_OCR_FIXTURE="$<TARGET_FILE:ZiSnapOcrFixture>")
    endif()
    set_target_properties(${target_name} PROPERTIES AUTOMOC ON WIN32_EXECUTABLE OFF)
    target_compile_features(${target_name} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8)
    elseif(ZISNAP_ENABLE_SANITIZERS)
        target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME ${test_name} COMMAND ${target_name} -o -,txt)
    set_tests_properties(${test_name} PROPERTIES ENVIRONMENT "${ZISNAP_TEST_ENV}" TIMEOUT 60)
endfunction()

zisnap_add_core_test(zisnap.core.annotation ZiSnapCoreAnnotationTests core/annotation_tests.cpp)
zisnap_add_core_test(zisnap.core.imaging ZiSnapCoreImagingTests core/imaging_tests.cpp)
zisnap_add_core_test(zisnap.core.text ZiSnapCoreTextTests core/text_tests.cpp NEEDS_OCR_FIXTURE)
zisnap_add_core_test(zisnap.core.config ZiSnapCoreConfigTests core/config_history_tests.cpp WHOLE_ARCHIVE)
zisnap_add_core_test(zisnap.core.session ZiSnapCoreSessionTests core/capture_session_tests.cpp)

add_library(zisnap_ui_test_harness OBJECT
    support/ui_test_harness.cpp
    support/ui_test_harness.h
)
set_target_properties(zisnap_ui_test_harness PROPERTIES AUTOMOC ON)
target_compile_features(zisnap_ui_test_harness PRIVATE cxx_std_20)
target_include_directories(zisnap_ui_test_harness PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zisnap_ui_test_harness PRIVATE Qt6::Test Qt6::Network zisnap_ui zisnap_platform zisnap_core)
if(MSVC)
    target_compile_options(zisnap_ui_test_harness PRIVATE /utf-8)
elseif(ZISNAP_ENABLE_SANITIZERS)
    target_compile_options(zisnap_ui_test_harness PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

function(zisnap_add_ui_test test_name target_name source_file)
    qt_add_executable(${target_name}
        ${source_file}
        $<TARGET_OBJECTS:zisnap_ui_test_harness>
    )
    target_include_directories(${target_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(${target_name} PRIVATE Qt6::Test Qt6::Network zisnap_ui zisnap_platform zisnap_core)
    set_target_properties(${target_name} PROPERTIES AUTOMOC ON WIN32_EXECUTABLE OFF)
    target_compile_features(${target_name} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8)
    elseif(ZISNAP_ENABLE_SANITIZERS)
        target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
    endif()
    qt_add_resources(${target_name} "snowair_design"
        PREFIX "/snowair"
        BASE "${ZISNAP_RESOURCES}"
        FILES "${ZISNAP_RESOURCES}/SnowAirIcons.ttf"
    )
    add_test(NAME ${test_name} COMMAND ${target_name} -o -,txt)
    set_tests_properties(${test_name} PROPERTIES ENVIRONMENT "${ZISNAP_TEST_ENV}" TIMEOUT 60)
endfunction()

zisnap_add_ui_test(zisnap.ui.overlay ZiSnapUiOverlayTests ui/overlay_selection_tests.cpp)
zisnap_add_ui_test(zisnap.ui.annotation ZiSnapUiAnnotationTests ui/overlay_annotation_tests.cpp)
zisnap_add_ui_test(zisnap.ui.text ZiSnapUiTextTests ui/overlay_text_tests.cpp)
zisnap_add_ui_test(zisnap.ui.workspace ZiSnapUiWorkspaceTests ui/workspace_tests.cpp)
if(WIN32)
    add_test(NAME zisnap.ui.windows_pin COMMAND ZiSnapUiWorkspaceTests dragsNewPinOnFirstLeftPress -o -,txt)
    set_tests_properties(zisnap.ui.windows_pin PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows" TIMEOUT 30)
endif()
zisnap_add_ui_test(zisnap.ui.settings ZiSnapUiSettingsTests ui/settings_tests.cpp)
zisnap_add_ui_test(zisnap.ui.history ZiSnapUiHistoryTests ui/history_tests.cpp)
zisnap_add_ui_test(zisnap.ui.clipboard ZiSnapUiClipboardTests ui/clipboard_tests.cpp)
zisnap_add_ui_test(zisnap.ui.recording ZiSnapUiRecordingTests ui/recording_tests.cpp)

get_target_property(qt_widgets_includes Qt6::Widgets INTERFACE_INCLUDE_DIRECTORIES)
get_target_property(qt_network_includes Qt6::Network INTERFACE_INCLUDE_DIRECTORIES)
add_test(NAME arch_guard_test
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/arch_guard_test.py" "${PROJECT_SOURCE_DIR}/src"
        --widgets ${qt_widgets_includes} --network ${qt_network_includes}
)
