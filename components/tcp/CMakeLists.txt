file(GLOB SOURCES CONFIGURE_DEPENDS "*.c" "*.cpp")

idf_component_register(
    SRCS ${SOURCES}
    INCLUDE_DIRS "."
    REQUIRES lwip freertos
)