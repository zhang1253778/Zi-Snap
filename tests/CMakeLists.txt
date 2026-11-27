find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

qt_add_executable(ZiSnapTests capture_tests.cpp)
set_target_properties(ZiSnapTests PROPERTIES AUTOMOC ON)
target_compile_features(ZiSnapTests PRIVATE cxx_std_20)
target_link_libraries(ZiSnapTests PRIVATE Qt6::Test zisnap_ui zisnap_platform zisnap_core)
qt_add_resources(ZiSnapTests "snowair_design"
    PREFIX "/snowair"
    BASE "${ZISNAP_RESOURCES}"
    FILES "${ZISNAP_RESOURCES}/SnowAirIcons.ttf"
)
if(MSVC)
    target_compile_options(ZiSnapTests PRIVATE /utf-8)
endif()

add_test(NAME zisnap.capture COMMAND ZiSnapTests)
set_tests_properties(zisnap.capture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
add_test(NAME arch_guard_test
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/arch_guard_test.py" "${PROJECT_SOURCE_DIR}/ui"
)
