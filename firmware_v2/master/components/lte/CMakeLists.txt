idf_component_register(SRCS "lte.c" "lte_time.c" "lte_recovery_gate.c"
                    INCLUDE_DIRS "include"
                    REQUIRES driver esp_timer)
