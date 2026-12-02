#include "app.h"
#include "board.h"
#ifndef PEEP_OTA_APPLICATION
#include "dfu_runtime.h"
#endif
#include "usb_keyboard.h"

int main(void)
{
    board_init();
    usb_keyboard_init();
    app_init();

    for (;;) {
        uint32_t now_ms;

        usb_keyboard_task();
        now_ms = board_millis();
#ifdef PEEP_OTA_APPLICATION
        app_task(now_ms);
#else
        if (dfu_runtime_pending()) {
            app_abort();
        } else {
            app_task(now_ms);
        }
        dfu_runtime_task(now_ms);
#endif
    }
}
