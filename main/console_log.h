#pragma once
#include <stdarg.h>
#include <stddef.h>

// Line-based, non-blocking log output.
//
// The stock path (ESP_LOG -> vprintf -> stdout -> VFS) writes the UART one byte at a
// time. Without a driver that busy-waits at 115200 baud; with the UART driver installed
// the VFS still calls uart_write_bytes() once per character, and every 1-byte item costs
// a mutex round trip plus ~12 bytes of ring buffer. Here each log line is formatted once
// and handed to the UART driver as a single write.
void console_log_init(void);
void console_write(const char *s, size_t len);
int console_vprintf(const char *fmt, va_list args);
