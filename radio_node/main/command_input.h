#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* One instance per transport: a partial USB line must never consume UART bytes. */
typedef struct {
    char line[128];
    size_t used;
    bool streaming;
    bool held_cr;
} command_input_t;
typedef void (*command_input_command_fn)(void *context, const char *line);
typedef void (*command_input_output_fn)(void *context, const void *data, size_t length);
void command_input_byte(command_input_t *input, uint8_t byte, void *context,
                        command_input_command_fn command, command_input_output_fn output);
