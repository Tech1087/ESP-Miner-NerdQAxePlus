#include "console_log.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "esp_log.h"
#include "sdkconfig.h"

#if CONFIG_ESP_CONSOLE_UART
#include "driver/uart.h"
#if __has_include("driver/uart_vfs.h")
#include "driver/uart_vfs.h"
#define CONSOLE_USE_DRIVER(n) uart_vfs_dev_use_driver(n)
#else
#include "esp_vfs_dev.h"
#define CONSOLE_USE_DRIVER(n) esp_vfs_dev_uart_use_driver(n)
#endif
#endif

static const char *TAG = "console";

static int s_uart_port = -1;     // >= 0 once the UART driver owns the console UART
static int s_secondary_fd = -1;  // USB-Serial-JTAG mirror (what idf.py monitor on ttyACM sees)

void console_log_init(void)
{
#if CONFIG_ESP_CONSOLE_UART
    const uart_port_t port = (uart_port_t) CONFIG_ESP_CONSOLE_UART_NUM;
    fflush(stdout);
    esp_err_t err = uart_driver_install(port, 256, 16 * 1024, 0, NULL, 0);
    if (err == ESP_OK) {
        // plain printf() users still work, just per-char
        CONSOLE_USE_DRIVER(port);
        s_uart_port = (int) port;
    } else {
        ESP_LOGW(TAG, "console uart driver not installed (%s), logging stays blocking", esp_err_to_name(err));
    }
#endif

#if CONFIG_ESP_CONSOLE_SECONDARY_USB_SERIAL_JTAG
    if (s_uart_port >= 0) {
        // Without a host this path drops bytes after at most 50 ms of no progress,
        // then drops immediately until a host reads again.
        s_secondary_fd = open("/dev/secondary", O_WRONLY);
    }
#endif

    if (s_uart_port >= 0) {
        esp_log_set_vprintf(console_vprintf);
    }
}

void console_write(const char *s, size_t len)
{
    if (!s || !len) {
        return;
    }
#if CONFIG_ESP_CONSOLE_UART
    if (s_uart_port >= 0) {
        uart_write_bytes((uart_port_t) s_uart_port, s, len);
        if (s_secondary_fd >= 0) {
            write(s_secondary_fd, s, len);
        }
        return;
    }
#endif
    fwrite(s, 1, len, stdout);
}

int console_vprintf(const char *fmt, va_list args)
{
    char stackbuf[192];

    va_list copy;
    va_copy(copy, args);
    int n = vsnprintf(stackbuf, sizeof(stackbuf), fmt, copy);
    va_end(copy);
    if (n < 0) {
        return n;
    }
    if ((size_t) n < sizeof(stackbuf)) {
        console_write(stackbuf, (size_t) n);
        return n;
    }

    char *buf = (char *) malloc((size_t) n + 1);
    if (!buf) {
        console_write(stackbuf, sizeof(stackbuf) - 1); // truncated beats nothing
        return n;
    }
    va_copy(copy, args);
    vsnprintf(buf, (size_t) n + 1, fmt, copy);
    va_end(copy);
    console_write(buf, (size_t) n);
    free(buf);
    return n;
}
