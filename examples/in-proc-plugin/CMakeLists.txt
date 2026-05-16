# in-proc-plugin — runnable demo.

add_executable(fss_inproc_orchestrator orchestrator.c)
target_include_directories(fss_inproc_orchestrator PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_inproc_orchestrator PRIVATE fss-runtime-c ${CMAKE_DL_LIBS})

add_library(fss_cpu_plugin SHARED cpu_plugin.c)
target_include_directories(fss_cpu_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_cpu_plugin PRIVATE fss-runtime-c)
set_target_properties(fss_cpu_plugin PROPERTIES PREFIX "" OUTPUT_NAME "cpu_plugin")

add_library(fss_mem_plugin SHARED mem_plugin.c)
target_include_directories(fss_mem_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(fss_mem_plugin PRIVATE fss-runtime-c)
set_target_properties(fss_mem_plugin PROPERTIES PREFIX "" OUTPUT_NAME "mem_plugin")

# Convenience target: build everything and run the orchestrator with the
# two plugins.
add_custom_target(run-inproc
    COMMAND $<TARGET_FILE:fss_inproc_orchestrator>
            $<TARGET_FILE:fss_cpu_plugin>
            $<TARGET_FILE:fss_mem_plugin>
    DEPENDS fss_inproc_orchestrator fss_cpu_plugin fss_mem_plugin
    USES_TERMINAL
    COMMENT "Running in-proc-plugin demo")
