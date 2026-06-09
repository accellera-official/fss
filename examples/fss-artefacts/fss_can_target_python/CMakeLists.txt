# fss_can_target_python — the Python CAN device as a dlopen'd FSS artefact.
# Built from the python-loader source (embeds CPython) with this model's module
# + directory baked in, mirroring the FMI artefact's compile-time FMU path.

if(NOT FSS_PYTHON_LOADER_AVAILABLE)
    message(STATUS "fss_can_target_python skipped — python-loader not buildable (Python3 Development.Embed)")
    return()
endif()

add_library(fss_can_target_python MODULE ${FSS_PYLOADER_SOURCE})

target_link_libraries(fss_can_target_python PRIVATE fss-python-loader)

target_compile_definitions(fss_can_target_python PRIVATE
    FSS_PY_MODULE="can_device"
    FSS_PY_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

set_target_properties(fss_can_target_python PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_STANDARD 11
    C_STANDARD_REQUIRED ON)
