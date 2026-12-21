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

krdc_add_test(typetexttest)

if(WITH_RDP)
    set(rdp_plugin_tests rdpfiletest)
    krdc_add_test(rdpfiletest)

    # Creates the fake server's certificate
    find_package(OpenSSL 3)
    set_package_properties(OpenSSL PROPERTIES
        PURPOSE "Tests of RDP connections"
        TYPE OPTIONAL
    )
    if(OpenSSL_FOUND)
        list(APPEND rdp_plugin_tests rdpkeyboardtest)
        krdc_add_test(rdpkeyboardtest fakerdpserver.cpp)
        target_include_directories(rdpkeyboardtest PRIVATE ${FreeRDP_INCLUDE_DIR} ${WinPR_INCLUDE_DIR})
        target_link_libraries(rdpkeyboardtest Qt::Network freerdp winpr OpenSSL::Crypto)
    endif()

    foreach(test ${rdp_plugin_tests})
        # Loaded by path, so the test uses this build's plugin and not an installed one.
        target_compile_definitions(${test} PRIVATE RDP_PLUGIN_FILE="$<TARGET_FILE:krdc_rdpplugin>")
        add_dependencies(${test} krdc_rdpplugin)
    endforeach()
endif()
