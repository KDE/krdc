include(ECMAddTests)

find_package(Qt6 ${QT_MIN_VERSION} CONFIG REQUIRED COMPONENTS Test)

# krdc_add_test(<name> <sources>...): <name>.cpp is added to the sources.
function(krdc_add_test name)
    ecm_add_test(${name}.cpp ${ARGN}
        TEST_NAME ${name}
        LINK_LIBRARIES Qt::Test krdccore
        ENVIRONMENT QT_QPA_PLATFORM=offscreen
    )
endfunction()

krdc_add_test(keyboardcapturetest)
krdc_add_test(typetexttest)

krdc_add_test(bookmarkstoretest ../bookmarkstore.cpp)

# Without BUILD_ZEROCONF, so the model doesn't browse the network
krdc_add_test(remotedesktopsmodeltest ../bookmarkstore.cpp ../remotedesktopsmodel.cpp)
krdc_add_test(newconnectionpagetest
    ../bookmarkstore.cpp
    ../connectiondelegate.cpp
    ../connectionlistview.cpp
    ../newconnectionpage.cpp
    ../remotedesktopsmodel.cpp
)
target_link_libraries(newconnectionpagetest KF6::IconThemes)

foreach(test bookmarkstoretest remotedesktopsmodeltest newconnectionpagetest)
    target_compile_definitions(${test} PRIVATE TRANSLATION_DOMAIN="krdc")
    target_link_libraries(${test} KF6::Bookmarks)
    ecm_qt_declare_logging_category(${test} HEADER krdc_debug.h IDENTIFIER KRDC CATEGORY_NAME KRDC)
endforeach()

if(TARGET krdc_testplugin)
    krdc_add_test(hostsettingseditortest ../bookmarkstore.cpp ../hostsettingseditor.cpp ../protocolplugins.cpp)
    # Loaded from a copy, so the test uses this build's plugin and not an installed one.
    target_compile_definitions(hostsettingseditortest PRIVATE TRANSLATION_DOMAIN="krdc" TEST_PLUGIN_FILE="$<TARGET_FILE:krdc_testplugin>")
    target_link_libraries(hostsettingseditortest KF6::Bookmarks KF6::CoreAddons KF6::WidgetsAddons)
    add_dependencies(hostsettingseditortest krdc_testplugin)
    ecm_qt_declare_logging_category(hostsettingseditortest HEADER krdc_debug.h IDENTIFIER KRDC CATEGORY_NAME KRDC)

    krdc_add_test(connectionopenertest ../bookmarkstore.cpp ../connectionopener.cpp ../hostsettingseditor.cpp ../protocolplugins.cpp)
    target_compile_definitions(connectionopenertest PRIVATE TRANSLATION_DOMAIN="krdc")
    target_link_libraries(connectionopenertest KF6::Bookmarks KF6::CoreAddons KF6::WidgetsAddons)
    ecm_qt_declare_logging_category(connectionopenertest HEADER krdc_debug.h IDENTIFIER KRDC CATEGORY_NAME KRDC)
    set(opener_plugins krdc_testplugin)
    if(WITH_RDP)
        list(APPEND opener_plugins krdc_rdpplugin)
        target_compile_definitions(connectionopenertest PRIVATE HAVE_RDP)
    endif()
    if(WITH_SPICE)
        list(APPEND opener_plugins krdc_spiceplugin)
        target_compile_definitions(connectionopenertest PRIVATE HAVE_SPICE)
    endif()
    add_dependencies(connectionopenertest ${opener_plugins})
    list(TRANSFORM opener_plugins PREPEND "$<TARGET_FILE:")
    list(TRANSFORM opener_plugins APPEND ">")
    list(JOIN opener_plugins "," opener_plugins)
    # Loaded from copies, so the test uses this build's plugins and not installed ones.
    target_compile_definitions(connectionopenertest PRIVATE PLUGIN_FILES="${opener_plugins}")
endif()

krdc_add_test(connectionstatuswidgettest ../connectionstatuswidget.cpp)
krdc_add_test(connectiontabtest ../connectiontab.cpp ../connectionstatuswidget.cpp)
krdc_add_test(sessionactionstest ../sessionactions.cpp ../connectiontab.cpp ../connectionstatuswidget.cpp ../zoomslideraction.cpp)
target_link_libraries(sessionactionstest KF6::XmlGui)
foreach(test connectionstatuswidgettest connectiontabtest sessionactionstest)
    target_compile_definitions(${test} PRIVATE TRANSLATION_DOMAIN="krdc")
    target_include_directories(${test} PRIVATE ${PROJECT_BINARY_DIR}) # krdc_version.h
    target_link_libraries(${test} Qt::Network)
    ecm_qt_declare_logging_category(${test} HEADER krdc_debug.h IDENTIFIER KRDC CATEGORY_NAME KRDC)
endforeach()

# Qt's offscreen clipboard always returns ownsClipboard() == false, which RemoteConnection's echo/loop checks rely on.
find_program(XVFB_RUN xvfb-run)
find_program(XAUTH xauth)
if(XVFB_RUN AND XAUTH)
    execute_process(COMMAND ${XVFB_RUN} --help OUTPUT_VARIABLE _xvfb_run_help ERROR_QUIET)
    if(_xvfb_run_help MATCHES "--auto-display")
        add_executable(clipboardtest clipboardtest.cpp)
        ecm_mark_as_test(clipboardtest)
        target_link_libraries(clipboardtest PRIVATE Qt::Test krdccore)
        add_test(NAME clipboardtest COMMAND ${XVFB_RUN} -d -w 0 $<TARGET_FILE:clipboardtest>)
    endif()
endif()

# The fake server needs libssh built with WITH_SERVER (the flatpak turns it off)
if(LIBSSH_FOUND AND EXISTS "${LIBSSH_INCLUDE_DIR}/libssh/server.h")
    krdc_add_test(sshtunneltest fakesshserver.cpp)
    target_include_directories(sshtunneltest PRIVATE ${LIBSSH_INCLUDE_DIR})
    target_link_libraries(sshtunneltest Qt::Network ${LIBSSH_LIBRARIES} ${CMAKE_DL_LIBS})
endif()

if(WITH_RDP)
    set(rdp_plugin_tests rdpfiletest rdphostsettingstest)
    krdc_add_test(rdpfiletest)
    krdc_add_test(rdphostsettingstest)

    # Creates the fake server's certificate
    find_package(OpenSSL 3)
    set_package_properties(OpenSSL PROPERTIES
        PURPOSE "Tests of RDP connections"
        TYPE OPTIONAL
    )
    if(OpenSSL_FOUND)
        foreach(test rdpconnectiontest rdpinputtest rdpkeyboardtest)
            list(APPEND rdp_plugin_tests ${test})
            krdc_add_test(${test} fakerdpserver.cpp)
            target_include_directories(${test} PRIVATE ${FreeRDP_INCLUDE_DIR} ${WinPR_INCLUDE_DIR})
            target_link_libraries(${test} Qt::Network freerdp winpr OpenSSL::Crypto)
        endforeach()

        target_sources(rdpconnectiontest PRIVATE fakerdpgateway.cpp)

        find_package(FreeRDP-Server 3.27)
        set_package_properties(FreeRDP-Server PROPERTIES
            PURPOSE "Tests of RDP clipboard and display resize channels"
            TYPE OPTIONAL
        )
        if(FreeRDP-Server_FOUND)
            foreach(test rdpclipboardtest rdpdisplaytest)
                list(APPEND rdp_plugin_tests ${test})
                krdc_add_test(${test} fakerdpserver.cpp)
                target_compile_definitions(${test} PRIVATE HAVE_FREERDP_SERVER)
                target_include_directories(${test} PRIVATE ${FreeRDP_INCLUDE_DIR} ${WinPR_INCLUDE_DIR})
                target_link_libraries(${test} Qt::Network freerdp freerdp-server winpr OpenSSL::Crypto)
            endforeach()
        endif()
    endif()

    foreach(test ${rdp_plugin_tests})
        # Loaded by path, so the test uses this build's plugin and not an installed one.
        target_compile_definitions(${test} PRIVATE RDP_PLUGIN_FILE="$<TARGET_FILE:krdc_rdpplugin>")
        add_dependencies(${test} krdc_rdpplugin)
    endforeach()
endif()

if(WITH_SPICE)
    krdc_add_test(spicefiletest)
    # Loaded by path, so the test uses this build's plugin and not an installed one.
    target_compile_definitions(spicefiletest PRIVATE SPICE_PLUGIN_FILE="$<TARGET_FILE:krdc_spiceplugin>")
    add_dependencies(spicefiletest krdc_spiceplugin)

    pkg_check_modules(SPICESERVER spice-server QUIET IMPORTED_TARGET)
    if(SPICESERVER_FOUND)
        krdc_add_test(spiceconnectiontest fakespiceserver.cpp)
        target_link_libraries(spiceconnectiontest Qt::Network PkgConfig::SPICESERVER)
        # Loaded by path, so the test uses this build's plugin and not an installed one.
        target_compile_definitions(spiceconnectiontest PRIVATE SPICE_PLUGIN_FILE="$<TARGET_FILE:krdc_spiceplugin>")
        add_dependencies(spiceconnectiontest krdc_spiceplugin)
    endif()
endif()

if(WITH_VNC)
    pkg_check_modules(VNCSERVER libvncserver QUIET IMPORTED_TARGET)
    if(VNCSERVER_FOUND)
        krdc_add_test(vnctest fakevncserver.cpp)
        target_link_libraries(vnctest Qt::Network Qt::GuiPrivate PkgConfig::VNCSERVER)
        # Loaded by path, so the test uses this build's plugin and not an installed one.
        target_compile_definitions(vnctest PRIVATE VNC_PLUGIN_FILE="$<TARGET_FILE:krdc_vncplugin>" SUPPORT_DESKTOP_RESIZE=${SUPPORT_DESKTOP_RESIZE})
        add_dependencies(vnctest krdc_vncplugin)
    endif()
endif()

# On other platforms, QtKeychain doesn't use D-Bus and would open the user's keychain. Before 0.16, it can't be told to use KWallet.
if(UNIX AND NOT APPLE AND TARGET vnctest AND Qt6Keychain_VERSION VERSION_GREATER_EQUAL 0.16)
    find_program(DBUS_RUN_SESSION dbus-run-session)
    if(TARGET Qt6::DBus AND DBUS_RUN_SESSION)
        krdc_add_test(savedpasswordtest fakekwallet.cpp fakevncserver.cpp)
        target_link_libraries(savedpasswordtest Qt::DBus Qt::Network Qt6Keychain::Qt6Keychain PkgConfig::VNCSERVER)
        target_compile_definitions(savedpasswordtest PRIVATE
            DBUS_RUN_SESSION="${DBUS_RUN_SESSION}"
            PRIVATE_BUS_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/privatebus.conf"
            VNC_PLUGIN_FILE="$<TARGET_FILE:krdc_vncplugin>"
        )
        add_dependencies(savedpasswordtest krdc_vncplugin)
        if(TARGET rdpconnectiontest)
            target_sources(savedpasswordtest PRIVATE fakerdpgateway.cpp fakerdpserver.cpp)
            target_include_directories(savedpasswordtest PRIVATE ${FreeRDP_INCLUDE_DIR} ${WinPR_INCLUDE_DIR})
            target_link_libraries(savedpasswordtest freerdp winpr OpenSSL::Crypto)
            target_compile_definitions(savedpasswordtest PRIVATE HAVE_RDP RDP_PLUGIN_FILE="$<TARGET_FILE:krdc_rdpplugin>")
            add_dependencies(savedpasswordtest krdc_rdpplugin)
        endif()
        if(TARGET spiceconnectiontest)
            target_sources(savedpasswordtest PRIVATE fakespiceserver.cpp)
            target_link_libraries(savedpasswordtest PkgConfig::SPICESERVER)
            target_compile_definitions(savedpasswordtest PRIVATE HAVE_SPICE SPICE_PLUGIN_FILE="$<TARGET_FILE:krdc_spiceplugin>")
            add_dependencies(savedpasswordtest krdc_spiceplugin)
        endif()
    endif()
endif()
