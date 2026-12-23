# Out-of-tree QtTest against the built libkrdccore. Copy this directory to a scratch
# location, edit the test, then:
#   cmake -S <dir> -B <dir>/build -DKRDC_ROOT=<repo> && cmake --build <dir>/build
#   QT_QPA_PLATFORM=offscreen <dir>/build/krdc_unittest
# Extra KRDC sources (e.g. -DKRDC_EXTRA_SOURCES="mainwindow.cpp;..."), relative to KRDC_ROOT,
# are compiled into the test; plugin classes need their plugin's dependencies linked too.
cmake_minimum_required(VERSION 3.22)
project(krdc_unittest CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_AUTOMOC ON)

set(KRDC_ROOT "" CACHE PATH "KRDC source tree")
set(KRDC_BUILD "${KRDC_ROOT}/build" CACHE PATH "KRDC build tree")
set(KRDC_EXTRA_SOURCES "" CACHE STRING "Extra KRDC sources to compile in")

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Test GuiPrivate)
foreach(kf Config CoreAddons I18n WidgetsAddons Completion)
    find_package(KF6${kf} REQUIRED)
endforeach()

list(TRANSFORM KRDC_EXTRA_SOURCES PREPEND "${KRDC_ROOT}/")
add_executable(krdc_unittest krdc_unittest.cpp ${KRDC_EXTRA_SOURCES})
target_include_directories(krdc_unittest PRIVATE ${KRDC_ROOT} ${KRDC_ROOT}/core ${KRDC_BUILD} ${KRDC_BUILD}/core)
# Must match how krdccore was built, or RemoteConnection's layout differs and the test crashes.
target_compile_definitions(krdc_unittest PRIVATE HAVE_WAYLAND LIBSSH_FOUND QT_NO_KEYWORDS)
target_link_libraries(krdc_unittest PRIVATE
    ${KRDC_BUILD}/bin/libkrdccore.so
    Qt::Core Qt::Gui Qt::Widgets Qt::Test Qt::GuiPrivate
    KF6::ConfigCore KF6::ConfigGui KF6::CoreAddons KF6::I18n KF6::WidgetsAddons KF6::Completion)
set_target_properties(krdc_unittest PROPERTIES BUILD_RPATH "${KRDC_BUILD}/bin")
