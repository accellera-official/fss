# slides — render the Marp deck to PDF and HTML.
#
# Targets:
#   slides-html
#   slides-pdf
#   slides           both
#
# Marp CLI may be invoked as:
#   1. `marp` directly (npm i -g @marp-team/marp-cli)
#   2. `npx @marp-team/marp-cli` (no global install needed)
#
# We try (1) first, fall back to (2) if `npx` is available.

set(SLIDE_SRC ${CMAKE_CURRENT_SOURCE_DIR}/fss-overview.md)
set(SLIDE_THEME ${CMAKE_CURRENT_SOURCE_DIR}/theme.css)
set(SLIDE_OUT  ${CMAKE_CURRENT_BINARY_DIR})

file(GLOB SLIDE_DIAGRAMS ${CMAKE_CURRENT_SOURCE_DIR}/diagrams/*.svg)

find_program(MARP_EXE marp)
find_program(NPX_EXE  npx)

if(MARP_EXE)
    set(MARP_CMD ${MARP_EXE})
    message(STATUS "slides: using marp at ${MARP_EXE}")
elseif(NPX_EXE)
    set(MARP_CMD ${NPX_EXE} --yes @marp-team/marp-cli)
    message(STATUS "slides: using `npx @marp-team/marp-cli`")
else()
    message(STATUS "slides: marp / npx not found — install with:")
    message(STATUS "        npm install -g @marp-team/marp-cli")
    message(STATUS "        or just install Node (which provides npx)")
    add_custom_target(slides-html
        COMMAND ${CMAKE_COMMAND} -E echo
            "marp / npx not installed.")
    add_custom_target(slides-pdf
        COMMAND ${CMAKE_COMMAND} -E echo
            "marp / npx not installed.")
    add_custom_target(slides DEPENDS slides-html slides-pdf)
    return()
endif()

set(SLIDE_HTML ${SLIDE_OUT}/fss-overview.html)
set(SLIDE_PDF  ${SLIDE_OUT}/fss-overview.pdf)

# If theme.css exists at configure time, register it via --theme-set
# so that `theme: fss` in front matter resolves correctly.
set(THEME_OPT "")
if(EXISTS ${SLIDE_THEME})
    set(THEME_OPT --theme-set ${SLIDE_THEME})
endif()

add_custom_command(
    OUTPUT  ${SLIDE_HTML}
    COMMAND ${MARP_CMD} ${THEME_OPT}
            --html
            -o ${SLIDE_HTML}
            ${SLIDE_SRC}
    DEPENDS ${SLIDE_SRC} ${SLIDE_THEME} ${SLIDE_DIAGRAMS}
    COMMENT "marp → fss-overview.html"
    VERBATIM)

add_custom_command(
    OUTPUT  ${SLIDE_PDF}
    COMMAND ${MARP_CMD} ${THEME_OPT}
            --pdf
            --allow-local-files
            -o ${SLIDE_PDF}
            ${SLIDE_SRC}
    DEPENDS ${SLIDE_SRC} ${SLIDE_THEME} ${SLIDE_DIAGRAMS}
    COMMENT "marp → fss-overview.pdf"
    VERBATIM)

add_custom_target(slides-html DEPENDS ${SLIDE_HTML})
add_custom_target(slides-pdf  DEPENDS ${SLIDE_PDF})
add_custom_target(slides      DEPENDS slides-html slides-pdf)

message(STATUS "slides: outputs will be written to ${SLIDE_OUT}")
