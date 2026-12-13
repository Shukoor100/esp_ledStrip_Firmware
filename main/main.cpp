#include <stdio.h>
#include "app.hpp"

extern "C" void app_main(void)
{
    peripherals_init();
    bytes_init(80);
}
