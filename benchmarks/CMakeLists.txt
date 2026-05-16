# benchmarks — measure TLM-rate cost of every transport.
#
# Targets:
#   bench-baseline   bare function-pointer dispatch
#   bench-inproc     in-proc-plugin
#   bench-systemc    SystemC + FSS wrapper       (needs FSS_FETCH_SYSTEMC)
#   bench-fmi        FMI 3.0 + CBOR              (needs FSS_FETCH_FMI)
#   bench-zenoh      Zenoh cross-process         (needs FSS_FETCH_ZENOH)
#
#   bench-all        all of the above that are buildable

# Always-on benchmarks
add_executable(fss_bench_baseline bench_baseline.c)

add_executable(fss_bench_inproc bench_inproc.c)
target_link_libraries(fss_bench_inproc PRIVATE fss-runtime-c ${CMAKE_DL_LIBS})
target_include_directories(fss_bench_inproc PRIVATE
    ${CMAKE_SOURCE_DIR}/examples/in-proc-plugin)

add_custom_target(bench-baseline
    COMMAND $<TARGET_FILE:fss_bench_baseline>
    DEPENDS fss_bench_baseline
    USES_TERMINAL
    COMMENT "Running baseline benchmark")

add_custom_target(bench-inproc
    COMMAND $<TARGET_FILE:fss_bench_inproc>
            $<TARGET_FILE:fss_mem_plugin>
    DEPENDS fss_bench_inproc fss_mem_plugin
    USES_TERMINAL
    COMMENT "Running in-proc-plugin benchmark")

set(BENCH_TARGETS bench-baseline bench-inproc)

# SystemC bench (only if SystemC available)
if(TARGET fss_sc_wrapper)
    add_executable(fss_bench_systemc bench_systemc.cpp)
    target_link_libraries(fss_bench_systemc PRIVATE
        fss_sc_wrapper ${CMAKE_DL_LIBS})

    add_custom_target(bench-systemc
        COMMAND $<TARGET_FILE:fss_bench_systemc>
                $<TARGET_FILE:fss_mem_plugin>
        DEPENDS fss_bench_systemc fss_mem_plugin
        USES_TERMINAL
        COMMENT "Running SystemC benchmark")
    list(APPEND BENCH_TARGETS bench-systemc)

    # TLM-2.0 native + FSS-orchestrated bench: two SystemC modules
    # connected via direct binding, FSS only orchestrating.
    add_executable(fss_bench_tlm_native bench_tlm_native.cpp)
    target_link_libraries(fss_bench_tlm_native PRIVATE
        fss-runtime-c SystemC::systemc)

    add_custom_target(bench-tlm-native
        COMMAND $<TARGET_FILE:fss_bench_tlm_native> native
        DEPENDS fss_bench_tlm_native
        USES_TERMINAL
        COMMENT "Running TLM-2.0 native bench")
    add_custom_target(bench-tlm-fss
        COMMAND $<TARGET_FILE:fss_bench_tlm_native> fss
        DEPENDS fss_bench_tlm_native
        USES_TERMINAL
        COMMENT "Running TLM-2.0 FSS-orchestrated bench")
    list(APPEND BENCH_TARGETS bench-tlm-native bench-tlm-fss)
endif()

# FMI bench
if(TARGET fss_fmi_shell AND FMI_HEADERS_DIR)
    add_executable(fss_bench_fmi bench_fmi.c)
    target_link_libraries(fss_bench_fmi PRIVATE fss-runtime-c ${CMAKE_DL_LIBS})
    target_include_directories(fss_bench_fmi PRIVATE
        ${FMI_HEADERS_DIR})

    add_custom_target(bench-fmi
        COMMAND $<TARGET_FILE:fss_bench_fmi>
                $<TARGET_FILE:fss_fmi_shell>
                $<TARGET_FILE:fss_mem_plugin>
        DEPENDS fss_bench_fmi fss_fmi_shell fss_mem_plugin
        USES_TERMINAL
        COMMENT "Running FMI benchmark")
    list(APPEND BENCH_TARGETS bench-fmi)

    # Cross-binding bench: SystemC → FMI → FSS plugin
    if(TARGET fss_systemc_fmi)
        add_executable(fss_bench_systemc_fmi bench_systemc_fmi.cpp)
        target_include_directories(fss_bench_systemc_fmi PRIVATE
            ${FMI_HEADERS_DIR})
        target_link_libraries(fss_bench_systemc_fmi PRIVATE
            fss-runtime-c SystemC::systemc ${CMAKE_DL_LIBS})

        add_custom_target(bench-systemc-fmi
            COMMAND $<TARGET_FILE:fss_bench_systemc_fmi>
                    $<TARGET_FILE:fss_fmi_shell>
                    $<TARGET_FILE:fss_mem_plugin>
            DEPENDS fss_bench_systemc_fmi fss_fmi_shell fss_mem_plugin
            USES_TERMINAL
            COMMENT "Running SystemC→FMI→plugin benchmark")
        list(APPEND BENCH_TARGETS bench-systemc-fmi)
    endif()
endif()

# Zenoh bench
if(TARGET fss_pp_zenoh)
    add_executable(fss_bench_zenoh bench_zenoh.c)
    target_link_libraries(fss_bench_zenoh PRIVATE fss_pp_zenoh ${CMAKE_DL_LIBS})
    target_include_directories(fss_bench_zenoh PRIVATE
        ${CMAKE_SOURCE_DIR}/examples/in-proc-plugin)

    add_custom_target(bench-zenoh
        COMMAND $<TARGET_FILE:fss_bench_zenoh>
        DEPENDS fss_bench_zenoh
        USES_TERMINAL
        COMMENT "Running Zenoh benchmark (forks a child)")
    list(APPEND BENCH_TARGETS bench-zenoh)

    # Cross-process SystemC ↔ Zenoh ↔ FMI benchmark.
    if(TARGET fss_systemc_fmi_zenoh)
        add_executable(fss_bench_systemc_fmi_zenoh bench_systemc_fmi_zenoh.cpp)
        target_link_libraries(fss_bench_systemc_fmi_zenoh PRIVATE
            fss_pp_zenoh fss-runtime-c SystemC::systemc ${CMAKE_DL_LIBS})

        add_custom_target(bench-systemc-fmi-zenoh
            COMMAND $<TARGET_FILE:fss_bench_systemc_fmi_zenoh>
                    $<TARGET_FILE:fss_fmi_zenoh_host>
                    $<TARGET_FILE:fss_fmi_shell>
                    $<TARGET_FILE:fss_mem_plugin>
            DEPENDS fss_bench_systemc_fmi_zenoh
                    fss_fmi_zenoh_host fss_fmi_shell fss_mem_plugin
            USES_TERMINAL
            COMMENT "Running SystemC↔Zenoh↔FMI benchmark (spawns host)")
        list(APPEND BENCH_TARGETS bench-systemc-fmi-zenoh)
    endif()
endif()

add_custom_target(bench-all DEPENDS ${BENCH_TARGETS})
