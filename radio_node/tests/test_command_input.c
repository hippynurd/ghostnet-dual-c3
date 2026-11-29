#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "command_input.h"

typedef struct {
    command_input_t input;
    char commands[8][128];
    unsigned count;
    char output[2048];
    size_t used;
} endpoint_t;
static void command(void *context, const char *line)
{
    endpoint_t *endpoint = context;
    assert(endpoint->count < 8);
    strcpy(endpoint->commands[endpoint->count++], line);
}
static void output(void *context, const void *data, size_t length)
{
    endpoint_t *endpoint = context;
    assert(endpoint->used + length < sizeof(endpoint->output));
    memcpy(endpoint->output + endpoint->used, data, length);
    endpoint->used += length;
    endpoint->output[endpoint->used] = 0;
}
static void feed(endpoint_t *endpoint, const char *bytes)
{
    while (*bytes) { command_input_byte(&endpoint->input, (uint8_t)*bytes++, endpoint, command, output); }
}
int main(void)
{
    endpoint_t usb = {0}, uart = {0};
    feed(&usb, "SCA");
    feed(&uart, "STOP\r");
    feed(&usb, "NAP\nSCANSTA\r\n");
    assert(usb.count == 2 && !strcmp(usb.commands[0], "SCANAP") && !strcmp(usb.commands[1], "SCANSTA"));
    assert(uart.count == 0);
    feed(&uart, "\nSCANAP\n");
    assert(uart.count == 2 && !strcmp(uart.commands[0], "STOP") && !strcmp(uart.commands[1], "SCANAP"));
    assert(!usb.used && !uart.used);
    /* An oversized USB input emits its ERR only on USB and does not stall UART. */
    char long_line[401];memset(long_line, 'X', 400);long_line[400] = 0;
    feed(&usb, long_line);
    assert(usb.input.streaming && !uart.input.streaming);
    feed(&uart, "SCANSTA\nSTOP\n");
    assert(uart.count == 4 && !strcmp(uart.commands[2], "SCANSTA") && !strcmp(uart.commands[3], "STOP"));
    assert(!uart.used);
    feed(&usb, "\r\n");
    assert(usb.used == 410 && !memcmp(usb.output, "ERR ", 4));
    assert(!memcmp(usb.output + 4, long_line, 400));
    assert(!strcmp(usb.output + 404, "\nDONE\n"));
    assert(!usb.input.streaming && usb.count == 2);
    feed(&usb, "STOP\n\nSCAN\rAP\n");
    assert(usb.count == 5 && !strcmp(usb.commands[2], "STOP"));
    assert(!strcmp(usb.commands[3], "") && !strcmp(usb.commands[4], "SCAN\rAP"));
    /* Reverse the roles to cover fragmented UART input and oversized UART input. */
    endpoint_t second_usb = {0}, second_uart = {0};
    feed(&second_uart, "SCAN");feed(&second_usb, "STOP\n");feed(&second_uart, "AP\r\n");
    assert(second_usb.count == 1 && !strcmp(second_usb.commands[0], "STOP"));
    assert(second_uart.count == 1 && !strcmp(second_uart.commands[0], "SCANAP"));
    feed(&second_uart, long_line);feed(&second_usb, "SCANSTA\n");feed(&second_uart, "\n");
    assert(second_uart.used == usb.used && !memcmp(second_uart.output, usb.output, usb.used));
    assert(!second_usb.used && second_usb.count == 2);
    puts("Independent USB/UART command streams: split lines, CRLF, oversized errors, routing and recovery passed");
    return 0;
}
