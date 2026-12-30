set(debug_sources "magiclink_debug.c" "bmp_executor.c" "magiclink_swd.c" "farpatch_rtt.c")
if(CONFIG_MAGICLINK_BMD_EXPERIMENTAL)
    file(GLOB bmp_target CONFIGURE_DEPENDS "farpatch/blackmagic/src/target/*.c")
    file(GLOB bmp_core CONFIGURE_DEPENDS "farpatch/blackmagic/src/*.c")
    list(FILTER bmp_target EXCLUDE REGEX "(jtagtap_generic|swdptap_generic)\\.c$")
    list(FILTER bmp_core EXCLUDE REGEX "/(main|exception)\\.c$")
    list(APPEND debug_sources ${bmp_target} ${bmp_core}
        "farpatch/swdptap-gpio.c" "farpatch/jtagtap-gpio.c" "farpatch/common.c" "farpatch/exception.c"
        "farpatch/port/farpatch_gdb.c" "farpatch/port/gdb_if.c" "farpatch_platform.c" "farpatch_adapter.c")
endif()
idf_component_register(SRCS ${debug_sources} INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "farpatch/port" "farpatch" "farpatch/blackmagic/src/target" "farpatch/blackmagic/src" "farpatch/blackmagic/src/include" "farpatch/blackmagic/src/platforms/common" REQUIRES esp_driver_gpio esp_timer lwip)
if(CONFIG_MAGICLINK_BMD_EXPERIMENTAL)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE PC_HOSTED=0 PROBE_HOST=esp32 NO_LIBOPENCM3=1 DFU_SERIAL_LENGTH=12 MAGICLINK_GPIO_MODE=1
        CONFIG_TMS_SWDIO_GPIO=CONFIG_MAGICLINK_SWDIO_GPIO CONFIG_TCK_SWCLK_GPIO=CONFIG_MAGICLINK_SWCLK_GPIO
        CONFIG_CUSTOM_HARDWARE=1 CONFIG_TMS_SWDIO_DIR_GPIO=-1 CONFIG_TCK_TDI_DIR_GPIO=-1 CONFIG_TDI_GPIO=-1 CONFIG_TDO_GPIO=-1 CONFIG_SRST_GPIO=-1 CONFIG_LED_GPIO=-1 CONFIG_LED4_GPIO=-1 CONFIG_SWO_TCP_PORT=0 CONFIG_GDB_TCP_PORT=3333)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error=char-subscripts)
    # target_probe.c supplies weak fallbacks; force the real STM32F4 driver out
    # of the static archive so its strong probe replaces the fallback.
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,-u,stm32f4_cmd_list")
endif()
