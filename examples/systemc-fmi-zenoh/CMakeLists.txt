# systemc-fmi-zenoh — SystemC ↔ Zenoh ↔ FMI 3.0, two processes.

if(NOT TARGET fss_sc_wrapper)
    message(STATUS "examples/systemc-fmi-zenoh: SystemC missing; skipping")
    return()
endif()
if(NOT TARGET fss_fmi_shell OR NOT FMI_HEADERS_DIR)
    message(STATUS "examples/systemc-fmi-zenoh: FMI missing; skipping")
    return()
endif()
if(NOT TARGET fss_pp_zenoh)
    message(STATUS "examples/systemc-fmi-zenoh: Zenoh missing; skipping")
    return()
endif()

# Process B: the FMI host
add_executable(fss_fmi_zenoh_host fmi_host.c)
target_include_directories(fss_fmi_zenoh_host PRIVATE
    ${FMI_HEADERS_DIR})
target_link_libraries(fss_fmi_zenoh_host PRIVATE
    fss_pp_zenoh fss-runtime-c ${CMAKE_DL_LIBS})

# Process A: the SystemC initiator (also forks the host)
add_executable(fss_systemc_fmi_zenoh sc_initiator.cpp)
target_include_directories(fss_systemc_fmi_zenoh PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_systemc_fmi_zenoh PRIVATE
    fss_pp_zenoh fss-runtime-c SystemC::systemc ${CMAKE_DL_LIBS})

add_custom_target(run-systemc-fmi-zenoh
    COMMAND $<TARGET_FILE:fss_systemc_fmi_zenoh>
            $<TARGET_FILE:fss_fmi_zenoh_host>
            $<TARGET_FILE:fss_fmi_shell>
            $<TARGET_FILE:fss_mem_plugin>
    DEPENDS fss_systemc_fmi_zenoh fss_fmi_zenoh_host fss_fmi_shell fss_mem_plugin
    USES_TERMINAL
    COMMENT "Running SystemC ↔ Zenoh ↔ FMI 3.0 demo")
