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
    krdc_add_test(rdpfiletest)
    # Loaded by path, so the test uses this build's plugin and not an installed one.
    target_compile_definitions(rdpfiletest PRIVATE RDP_PLUGIN_FILE="$<TARGET_FILE:krdc_rdpplugin>")
    add_dependencies(rdpfiletest krdc_rdpplugin)
endif()
