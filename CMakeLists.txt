cmake_minimum_required(VERSION 3.21)
project(OwSerialTerm VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
# Needed for pointer-to-member connections to signals of shared libraries.
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets SerialPort Network LinguistTools)
find_package(qtermwidget6 REQUIRED)
include(GNUInstallDirs)

add_compile_options(-Wall -Wextra)
add_compile_definitions(OWSERIAL_VERSION="${PROJECT_VERSION}")

add_library(owserial_core STATIC
    src/controlserver.cpp
    src/echocolorizer.cpp
    src/helpdialog.cpp
    src/i18n.cpp
    src/mainwindow.cpp
    src/serialsession.cpp
    src/signalsequence.cpp
    src/terminalview.cpp
    src/textutil.cpp)
target_include_directories(owserial_core PUBLIC src)
target_link_libraries(owserial_core PUBLIC Qt6::Widgets Qt6::SerialPort Qt6::Network qtermwidget6)

# Every translations/owserialterm_<code>.ts file becomes a language of the programs.
file(GLOB TS_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/translations/*.ts")
qt_add_lrelease(TS_FILES ${TS_FILES} QM_FILES_OUTPUT_VARIABLE QM_FILES)
add_custom_target(translations DEPENDS ${QM_FILES})
function(owserial_embed_translations target)
    add_dependencies(${target} translations)
    qt_add_resources(${target} "${target}_i18n" PREFIX /i18n BASE "${CMAKE_BINARY_DIR}" FILES ${QM_FILES})
endfunction()

add_executable(owserialterm src/main.cpp)
target_link_libraries(owserialterm PRIVATE owserial_core)

add_executable(owsterm cli/owsterm.cpp src/i18n.cpp)
target_include_directories(owsterm PRIVATE src)
target_link_libraries(owsterm PRIVATE Qt6::Core Qt6::Network)

owserial_embed_translations(owserialterm)
qt_add_resources(owserialterm owserialterm_icons data/icons.qrc)
owserial_embed_translations(owsterm)

install(TARGETS owserialterm owsterm RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/owserialterm.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(DIRECTORY data/icons/hicolor DESTINATION ${CMAKE_INSTALL_DATADIR}/icons)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/owserialterm)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
