# systemc-fmi — SystemC TLM-2.0 driving an FMI 3.0 FMU via FSS.

if(NOT TARGET fss_sc_wrapper)
    message(STATUS "examples/systemc-fmi: SystemC not available; skipping")
    return()
endif()
if(NOT TARGET fss_fmi_shell)
    message(STATUS "examples/systemc-fmi: FMI not available; skipping")
    return()
endif()
if(NOT FMI_HEADERS_DIR)
    message(STATUS "examples/systemc-fmi: FMI_HEADERS_DIR not set; skipping")
    return()
endif()

add_executable(fss_systemc_fmi testbench.cpp)
target_include_directories(fss_systemc_fmi PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${FMI_HEADERS_DIR})
target_link_libraries(fss_systemc_fmi PRIVATE
    fss-runtime-c
    SystemC::systemc
    ${CMAKE_DL_LIBS})

add_custom_target(run-systemc-fmi
    COMMAND $<TARGET_FILE:fss_systemc_fmi>
            $<TARGET_FILE:fss_fmi_shell>
            $<TARGET_FILE:fss_mem_plugin>
    DEPENDS fss_systemc_fmi fss_fmi_shell fss_mem_plugin
    USES_TERMINAL
    COMMENT "Running SystemC TLM → FMI 3.0 → FSS plugin demo")
