cmake_minimum_required(VERSION 3.16)

set (RELEASE_SERVICE_VERSION_MAJOR "27")
set (RELEASE_SERVICE_VERSION_MINOR "03")
set (RELEASE_SERVICE_VERSION_MICRO "70")

set (RELEASE_SERVICE_VERSION "${RELEASE_SERVICE_VERSION_MAJOR}.${RELEASE_SERVICE_VERSION_MINOR}.${RELEASE_SERVICE_VERSION_MICRO}")

project(krdc VERSION ${RELEASE_SERVICE_VERSION})

set (QT_MIN_VERSION "6.6.0")
set (QT_KEYCHAIN_MIN_VERSION "0.15.0")
set (KF_MIN_VERSION "6.25.0")

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake/modules ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(ECMSetupVersion)
include(ECMQtDeclareLoggingCategory)
include(FeatureSummary)
include(ECMDeprecationSettings)
include(KDEClangFormat)
include(KDEGitCommitHooks)
include(ECMInstallIcons)

find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS Core Gui Network)
if (Qt6Gui_VERSION VERSION_GREATER_EQUAL "6.10.0")
    find_package(Qt6GuiPrivate ${QT_MIN_VERSION} REQUIRED NO_MODULE)
endif()
if (UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(Qt6WaylandClient ${QT_MIN_VERSION} CONFIG)
    set(HAVE_WAYLAND ${Qt6WaylandClient_FOUND})
    find_package(Qt6DBus ${QT_MIN_VERSION} CONFIG)
endif()

find_package(Qt6Keychain ${QT_KEYCHAIN_MIN_VERSION} REQUIRED)

find_package(KF6 ${KF_MIN_VERSION} REQUIRED COMPONENTS
    Config
    KCMUtils
    DNSSD
    NotifyConfig
    Notifications
    Bookmarks
    IconThemes
    XmlGui
    Completion
    CoreAddons
    WidgetsAddons
    WindowSystem
    I18n
    KIO
    Crash
    GuiAddons
)

find_package(KF6StatusNotifierItem ${KF_MIN_VERSION} REQUIRED)

find_package(KF6DocTools)

find_package(Threads REQUIRED)

ecm_setup_version(${RELEASE_SERVICE_VERSION}
    VARIABLE_PREFIX KRDC
    SOVERSION 7
    VERSION_HEADER krdc_version.h
)

option(WITH_VNC "Enable VNC support." ON)
add_feature_info(VNC WITH_VNC "Building with support for the VNC protocol. Disable with -DWITH_VNC=NO")
option(WITH_RDP "Enable RDP support using FreeRDP" ON)
add_feature_info(RDP WITH_RDP "Building with support for the RDP protocol. Disable with -DWITH_RDP=NO")
option(WITH_SPICE "Enable SPICE support." ON)
add_feature_info(SPICE WITH_SPICE "Building with support for the SPICE protocol. Disable with -DWITH_SPICE=NO")

ecm_set_disabled_deprecation_versions(QT 6.8
     KF 6.12
    )


set(CMAKE_CXX_STANDARD 20)

find_package(LibSSH)
set_package_properties(LibSSH PROPERTIES
    DESCRIPTION "ssh library"
    URL "https://libssh.org/"
    PURPOSE "Needed to build SSH tunnel support "
    TYPE OPTIONAL
)

add_subdirectory(core)

if(WITH_VNC)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(VNCCLIENT libvncclient>=0.9.15 QUIET IMPORTED_TARGET)
    if(VNCCLIENT_FOUND)
        set(SUPPORT_UTF8_CLIPBOARD 1)
        message(STATUS "Found libvncclient version ${VNCCLIENT_VERSION}")
    else()
        pkg_check_modules(VNCCLIENT libvncclient REQUIRED IMPORTED_TARGET)
        set(SUPPORT_UTF8_CLIPBOARD 0)
        message(WARNING "UTF-8 clipboard requires libvncclient>=0.9.15 (found ${VNCCLIENT_VERSION})")
    endif()
    if(VNCCLIENT_VERSION VERSION_GREATER_EQUAL 0.9.14)
        set(SUPPORT_DESKTOP_RESIZE 1)
    else()
        set(SUPPORT_DESKTOP_RESIZE 0)
        message(WARNING "Resizing the remote desktop requires libvncclient>=0.9.14 (found ${VNCCLIENT_VERSION})")
    endif()

    add_subdirectory(vnc)
endif()

if(WITH_RDP)
    # Workaround https://github.com/FreeRDP/FreeRDP/issues/11072
    if(CMAKE_SYSTEM_NAME MATCHES "FreeBSD|DragonFly")
        list(APPEND CMAKE_PREFIX_PATH /usr/local/share/cmake/Modules/FreeRDP3)
        list(APPEND CMAKE_PREFIX_PATH /usr/local/share/cmake/Modules/FreeRDP-Client3)
        list(APPEND CMAKE_PREFIX_PATH /usr/local/share/cmake/Modules/WinPR3)
    endif()

    find_package(FreeRDP 3.27 REQUIRED)
    find_package(WinPR 3.27 REQUIRED)
    find_package(FreeRDP-Client 3.27 REQUIRED)
    find_package(KF6Screen "6.0.0")
    find_package(KF6Solid ${KF_MIN_VERSION})
    set_package_properties(KF6Solid PROPERTIES
        PURPOSE "Sharing removable drives with RDP sessions"
        TYPE OPTIONAL
    )

    MESSAGE(STATUS "Found FreeRDP version ${FreeRDP_VERSION_MAJOR}.${FreeRDP_VERSION_MINOR}.${FreeRDP_VERSION_REVISION}")

    set_package_properties(FreeRDP PROPERTIES
        DESCRIPTION "A free Remote Desktop Protocol (RDP) Implementation"
        URL "https://www.freerdp.com/"
        PURPOSE "FreeRDP provides RDP support"
        TYPE REQUIRED
    )
    set_package_properties(WinPR PROPERTIES
        DESCRIPTION "Windows Portable Runtime"
        URL "https://www.freerdp.com/"
        PURPOSE "Runtime used by FreeRDP"
        TYPE REQUIRED
    )
    set_package_properties(FreeRDP-Client PROPERTIES
        DESCRIPTION "A free Remote Desktop Protocol (RDP) Implementation, Client libraries"
        URL "https://www.freerdp.com/"
        PURPOSE "FreeRDP provides RDP support"
        TYPE REQUIRED
    )

    add_subdirectory(rdp)
endif()

if(WITH_SPICE)
    find_package(Glib REQUIRED)
    find_package(Spiceglib REQUIRED)
    add_subdirectory(spice)
    set(KRDC_SPICE_MIME_TYPES "x-scheme-handler/spice;application/x-virt-viewer;")
endif()

add_subdirectory(test)

if(BUILD_TESTING)
    add_subdirectory(autotests)
endif()

if(KF6DocTools_FOUND)
    add_subdirectory(doc)
else()
    message("KF6DocTools not found. Not building documentation.")
endif()


add_executable(krdc)

target_compile_definitions(krdc PRIVATE -DBUILD_ZEROCONF)

target_sources(krdc PRIVATE
    config/hostpreferenceslist.cpp
    config/preferencesdialog.cpp
    floatingtoolbar.cpp
    bookmarkmanager.cpp
    bookmarkstore.cpp
    connectiondelegate.cpp
    connectionlistview.cpp
    connectionopener.cpp
    connectionstatuswidget.cpp
    connectiontab.cpp
    hostsettingseditor.cpp
    newconnectionpage.cpp
    protocolplugins.cpp
    remotedesktopsmodel.cpp
    sessionactions.cpp
    systemtrayicon.cpp
    tabbedviewwidget.cpp
    overlaymessage.cpp
    zoomslideraction.cpp
    mainwindow.cpp
    main.cpp

    krdc.qrc
)

ki18n_wrap_ui(krdc
    config/general.ui
)

ecm_qt_declare_logging_category(krdc
    HEADER krdc_debug.h
    IDENTIFIER KRDC
    CATEGORY_NAME KRDC
    DESCRIPTION "KRDC"
    EXPORT KRDC
)

target_link_libraries(krdc
    Qt::Network
    KF6::Bookmarks
    KF6::BookmarksWidgets
    KF6::Completion
    KF6::ConfigCore
    KF6::CoreAddons
    KF6::Crash
    KF6::DNSSD
    KF6::IconThemes
    KF6::KCMUtils
    KF6::Notifications
    KF6::NotifyConfig
    KF6::StatusNotifierItem
    KF6::WidgetsAddons
    KF6::XmlGui
    krdccore
)

install(TARGETS krdc ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
configure_file(org.kde.krdc.desktop.cmake ${CMAKE_CURRENT_BINARY_DIR}/org.kde.krdc.desktop @ONLY)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.kde.krdc.desktop DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES org.kde.krdc.appdata.xml DESTINATION ${KDE_INSTALL_METAINFODIR})
install(FILES krdc.notifyrc DESTINATION ${KDE_INSTALL_KNOTIFYRCDIR})

ecm_install_icons(
    ICONS sc-apps-krdc.svg
    DESTINATION ${KDE_INSTALL_ICONDIR}
)

find_package(SharedMimeInfo)
if(SharedMimeInfo_FOUND)
    install(FILES org.kde.krdc-mime.xml DESTINATION ${KDE_INSTALL_MIMEDIR})
    if(WITH_SPICE)
        install(FILES org.kde.krdc-spice-mime.xml DESTINATION ${KDE_INSTALL_MIMEDIR})
    endif()
    update_xdg_mimetypes(${KDE_INSTALL_MIMEDIR})
endif()

ki18n_install(po)
if(KF6DocTools_FOUND)
    kdoctools_install(po)
endif()

ecm_qt_install_logging_categories(
    EXPORT KRDC
    DESTINATION "${KDE_INSTALL_LOGGINGCATEGORIESDIR}"
)

file(GLOB_RECURSE ALL_CLANG_FORMAT_SOURCE_FILES *.cpp *.h)
kde_clang_format(${ALL_CLANG_FORMAT_SOURCE_FILES})

kde_configure_git_pre_commit_hook(CHECKS CLANG_FORMAT)

feature_summary(WHAT ALL FATAL_ON_MISSING_REQUIRED_PACKAGES)
