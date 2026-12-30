idf_component_register(SRCS "main.c" "rom_sched_ptr.c"
                    INCLUDE_DIRS "."
                    REQUIRES mdns nvs_flash magiclink_debug magiclink_network magiclink_services magiclink_web magiclink_ota)
