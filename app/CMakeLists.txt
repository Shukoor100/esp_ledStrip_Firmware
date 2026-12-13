SET(APP_SOURCES
    "app.cpp"
)

idf_component_register(
    SRCS ${APP_SOURCES}
    INCLUDE_DIRS "."
    REQUIRES
        wifi
        tcp
        ws2812b
        lua
        script_server
)