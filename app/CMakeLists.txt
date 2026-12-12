SET(APP_SOURCES
    "bytes.cpp"
)

idf_component_register(
    SRCS ${APP_SOURCES}
    INCLUDE_DIRS "."
    REQUIRES
        wifi
        tcp)