#include <stdio.h>
#include "wifi.h"
#include "bytes.hpp"

extern "C" void app_main(void)
{
    wifi_init();
    bytes_init(5000);a
}
