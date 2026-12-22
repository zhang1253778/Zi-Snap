cmake_minimum_required(VERSION 3.24)
project(ZiSnapBrandIcons LANGUAGES CXX)

find_package(Qt6 6.5 REQUIRED COMPONENTS Svg Xml)
add_executable(zisnap_brand_icons generate.cpp)
target_compile_features(zisnap_brand_icons PRIVATE cxx_std_17)
target_link_libraries(zisnap_brand_icons PRIVATE Qt6::Svg Qt6::Xml)

add_custom_target(generate
    COMMAND zisnap_brand_icons "${CMAKE_CURRENT_SOURCE_DIR}/../../src/app/resources"
    VERBATIM
)
