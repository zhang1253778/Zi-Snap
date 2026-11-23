find_package(Qt6 6.5 REQUIRED COMPONENTS Test)

qt_add_executable(ZiSnapTests
    capture_tests.cpp
    ../app/capture_annotation.cpp
    ../app/capture_history.cpp
    ../app/capture_media.cpp
    ../app/capture_preferences.cpp
    ../app/region_overlay.cpp
)
set_target_properties(ZiSnapTests PROPERTIES AUTOMOC ON)
target_include_directories(ZiSnapTests PRIVATE ../app)
target_compile_features(ZiSnapTests PRIVATE cxx_std_20)
target_link_libraries(ZiSnapTests PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::Test)
qt_add_resources(ZiSnapTests "snowair_design"
    PREFIX "/snowair"
    BASE "../Native/Src/Res"
    FILES "../Native/Src/Res/SnowAirIcons.ttf"
)
if(MSVC)
    target_compile_options(ZiSnapTests PRIVATE /utf-8)
endif()

add_test(NAME zisnap.capture COMMAND ZiSnapTests)
set_tests_properties(zisnap.capture PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
