# example-models — FSS-INDEPENDENT models, harnesses, and devices.
#
# Ordinary SystemC / FMI / Python / Rust models that build and run on their own,
# with no dependency on FSS.  They are the corpus an FSS artefact later wraps
# (see ../fss-artefacts) and that federations wire together (see ../federations).
# Each self-skips cleanly if its toolchain is absent.

# SystemC TLM building blocks + a pure-SystemC harness that wires them.
# harness_sc_only compiles sibling sources (../sc_initiator, ../sc_spi_controller,
# ../sc_spi_memory) directly, so they live in this same bucket.
add_subdirectory(harness_sc_only)   # self-skips if SystemC absent

# A minimal SystemC TLM initiator (sc_min_initiator/, write 0xDEADBEEF + read
# back) — the model that fss-artefacts/fss_sc_initiator wraps.  Like
# sc_initiator / sc_spi_controller / sc_spi_memory, it has no standalone CMake
# target: its source is compiled by the consumers that need it (here, the FSS
# artefact).  No add_subdirectory — there is nothing to build on its own.

# Clean, FSS-independent CAN corpus: the same CAN shape (id + payload) in four
# languages, none aware of the others.  An FSS federation wires them together
# later; each must run standalone first.
if(FMI_HEADERS_DIR AND FMI_LS_BUS_HEADERS_DIR)
    add_subdirectory(can-fmi)
else()
    message(STATUS "examples/example-models/can-fmi skipped — set FSS_FETCH_FMI=ON (needs FMI 3.0 + LS-BUS headers)")
endif()

add_subdirectory(can-systemc)  # self-skips if SystemC absent
add_subdirectory(can-python)   # self-skips if python3 absent
add_subdirectory(can-rust)     # self-skips if cargo absent
