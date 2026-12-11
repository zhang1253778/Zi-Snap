find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

qt_add_executable(ZiSnapTests capture_tests.cpp)
target_link_libraries(ZiSnapTests PRIVATE Qt6::Test Qt6::Network zisnap_ui zisnap_platform zisnap_core)
qt_add_executable(ZiSnapCoreTests core_tests.cpp)
# Check every core object for Widgets references, including objects the tests never call.
target_link_libraries(ZiSnapCoreTests PRIVATE Qt6::Test Qt6::Network "$<LINK_LIBRARY:WHOLE_ARCHIVE,zisnap_core>")
add_executable(ZiSnapOcrFixture tesseract_fixture.cpp)
target_compile_features(ZiSnapOcrFixture PRIVATE cxx_std_17)
add_dependencies(ZiSnapCoreTests ZiSnapOcrFixture)
target_compile_definitions(ZiSnapCoreTests PRIVATE ZISNAP_TEST_OCR_FIXTURE="$<TARGET_FILE:ZiSnapOcrFixture>")

foreach(target IN ITEMS ZiSnapTests ZiSnapCoreTests)
    set_target_properties(${target} PROPERTIES AUTOMOC ON)
    target_compile_features(${target} PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8)
    endif()
endforeach()
qt_add_resources(ZiSnapTests "snowair_design"
    PREFIX "/snowair"
    BASE "${ZISNAP_RESOURCES}"
    FILES "${ZISNAP_RESOURCES}/SnowAirIcons.ttf"
)
add_test(NAME zisnap.capture COMMAND ZiSnapTests)
add_test(NAME zisnap.core COMMAND ZiSnapCoreTests)
set_tests_properties(zisnap.capture zisnap.core PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

get_target_property(qt_widgets_includes Qt6::Widgets INTERFACE_INCLUDE_DIRECTORIES)
get_target_property(qt_network_includes Qt6::Network INTERFACE_INCLUDE_DIRECTORIES)
add_test(NAME arch_guard_test
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/arch_guard_test.py" "${PROJECT_SOURCE_DIR}/src"
        --widgets ${qt_widgets_includes} --network ${qt_network_includes}
)
