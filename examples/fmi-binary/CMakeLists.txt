# fmi-binary — wrap an FSS plugin as an FMI 3.0 FMU shell + minimal master.

if(FSS_FETCH_FMI)
    CPMAddPackage(
        NAME       fmi-standard
        GITHUB_REPOSITORY modelica/fmi-standard
        GIT_TAG    v3.0.2
        DOWNLOAD_ONLY YES
    )
    if(NOT fmi-standard_ADDED)
        message(WARNING "fmi-binary: fmi-standard fetch failed; skipping")
        return()
    endif()
    set(FMI_HEADERS_DIR ${fmi-standard_SOURCE_DIR}/headers
        CACHE INTERNAL "FMI 3.0 header directory")
endif()

if(NOT DEFINED FMI_HEADERS_DIR)
    message(STATUS "fmi-binary: FMI headers not available; skipping example build")
    return()
endif()

# The FMU shared library that wraps an FSS plugin.
add_library(fss_fmi_shell SHARED fmi_shell.c)
target_include_directories(fss_fmi_shell PRIVATE
    ${FMI_HEADERS_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_fmi_shell PRIVATE fss-runtime-c ${CMAKE_DL_LIBS})
set_target_properties(fss_fmi_shell PROPERTIES
    PREFIX ""
    OUTPUT_NAME "fss_mem_fmu")    # the FMU's modelIdentifier

# Minimal master that drives the FMU.
add_executable(fss_fmi_master master.c)
target_include_directories(fss_fmi_master PRIVATE
    ${FMI_HEADERS_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_fmi_master PRIVATE fss-runtime-c ${CMAKE_DL_LIBS})

add_custom_target(run-fmi
    COMMAND $<TARGET_FILE:fss_fmi_master>
            $<TARGET_FILE:fss_fmi_shell>
            $<TARGET_FILE:fss_mem_plugin>
    DEPENDS fss_fmi_master fss_fmi_shell fss_mem_plugin
    USES_TERMINAL
    COMMENT "Running FMI master + FSS-wrapped FMU + plugin")
