# fss-runtime-c — carrier runtime.

add_library(fss-runtime-c STATIC
    src/carrier.c
    src/intern.c
    src/layout.c
)

target_link_libraries(fss-runtime-c PUBLIC pthread)

target_include_directories(fss-runtime-c PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(fss-runtime-c PRIVATE -Wall -Wextra)

# ----------------------------------------------------------------------------
# tinycbor — used by layout.c for CBOR-encoded meta serialisation.
# ----------------------------------------------------------------------------

if(FSS_FETCH_TINYCBOR)
    CPMAddPackage(
        NAME       tinycbor
        GITHUB_REPOSITORY intel/tinycbor
        GIT_TAG    v0.6.0
        DOWNLOAD_ONLY YES
    )
    if(tinycbor_ADDED)
        file(GLOB TINYCBOR_SRCS ${tinycbor_SOURCE_DIR}/src/*.c)
        list(FILTER TINYCBOR_SRCS INCLUDE REGEX
             "(cborencoder|cborencoder_close|cborencoder_float|cborparser|cborparser_dup_string|cborpretty)\\.c$")
        add_library(tinycbor STATIC ${TINYCBOR_SRCS})
        target_include_directories(tinycbor PUBLIC
            ${tinycbor_SOURCE_DIR}/src)
        target_compile_options(tinycbor PRIVATE -w)
        target_link_libraries(fss-runtime-c PUBLIC tinycbor)
    endif()
endif()
