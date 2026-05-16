# fss-runtime-c — minimal C bag runtime + typed accessors.

add_library(fss-runtime-c STATIC
    src/bag.c
    src/basics.c
    src/carrier.c
    src/discovery.c
    src/fast-path-tlm.c
    src/intern.c
    src/layout.c
    src/orchestration.c
    src/tlm-fields.c
)

target_link_libraries(fss-runtime-c PUBLIC pthread)

target_include_directories(fss-runtime-c PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(fss-runtime-c PRIVATE -Wall -Wextra)

# ----------------------------------------------------------------------------
# Optional CBOR support (cross-process transports)
# ----------------------------------------------------------------------------

if(FSS_FETCH_TINYCBOR)
    CPMAddPackage(
        NAME       tinycbor
        GITHUB_REPOSITORY intel/tinycbor
        GIT_TAG    v0.6.0
        DOWNLOAD_ONLY YES
    )
    if(tinycbor_ADDED)
        # tinycbor doesn't ship its own CMakeLists; build a small object lib.
        file(GLOB TINYCBOR_SRCS ${tinycbor_SOURCE_DIR}/src/*.c)
        # Drop the cbortojson / cborparser_dup_string sources we don't need
        # to keep the runtime small; the listed files are the core encoder
        # / decoder / pretty-printer that fss/cbor.c uses.
        list(FILTER TINYCBOR_SRCS INCLUDE REGEX
             "(cborencoder|cborencoder_close|cborencoder_float|cborparser|cborparser_dup_string|cborpretty)\\.c$")
        add_library(tinycbor STATIC ${TINYCBOR_SRCS})
        target_include_directories(tinycbor PUBLIC
            ${tinycbor_SOURCE_DIR}/src)
        target_compile_options(tinycbor PRIVATE -w)  # silence its warnings
        # CBOR accessors live in src/cbor.c — not built yet (added in
        # phase 4 of the work plan).  This branch will pick it up
        # automatically when src/cbor.c exists.
        if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/cbor.c)
            target_sources(fss-runtime-c PRIVATE src/cbor.c)
            target_link_libraries(fss-runtime-c PUBLIC tinycbor)
            target_compile_definitions(fss-runtime-c PUBLIC FSS_HAVE_CBOR=1)

            # CBOR round-trip test
            if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cbor.c)
                add_executable(fss_test_cbor tests/test_cbor.c)
                target_link_libraries(fss_test_cbor PRIVATE fss-runtime-c)
                add_custom_target(test-cbor
                    COMMAND $<TARGET_FILE:fss_test_cbor>
                    DEPENDS fss_test_cbor
                    USES_TERMINAL
                    COMMENT "Running CBOR round-trip test")
            endif()
        endif()
    endif()
endif()
