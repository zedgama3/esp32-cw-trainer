idf_component_register(SRCS "power_latch.c" PRIV_REQUIRES esp_hal_gpio soc)
# The bootloader's hooks are weak, so the linker would drop this file: -u keeps it.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bootloader_hooks_include")
