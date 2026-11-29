#include "command_input.h"

static void append(command_input_t *input, uint8_t byte, void *context,
                   command_input_output_fn output)
{
    if (!input->streaming && (input->used == sizeof(input->line) - 1 || byte == 0)) {
        output(context, "ERR ", 4);
        output(context, input->line, input->used);
        input->streaming = true;
    }
    if (input->streaming) { output(context, &byte, 1); }
    else { input->line[input->used++] = (char)byte; }
}

/* Preserve the USB path's CRLF handling and bounded oversized-command echo. */
void command_input_byte(command_input_t *input, uint8_t byte, void *context,
                        command_input_command_fn command, command_input_output_fn output)
{
    if (byte == '\n') {
        if (input->streaming) { output(context, "\nDONE\n", 6); }
        else { input->line[input->used] = 0; command(context, input->line); }
        input->used = 0;
        input->streaming = input->held_cr = false;
        return;
    }
    if (input->held_cr) { append(input, '\r', context, output); input->held_cr = false; }
    if (byte == '\r') { input->held_cr = true; return; }
    append(input, byte, context, output);
}
