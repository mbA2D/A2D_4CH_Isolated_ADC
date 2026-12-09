#include "app.h"
#include "service.h"
#include "A2D_Dispatcher.h"
#include "A2D_Flash.h"
#include <string.h>
#include <A2D_Scpi.h>
static const A2D_ScpiCommandSpec commands[] = {
    {"SERV:TYPE?", 0, 0}, {"SERV:PAGE?", 1, 1}, {"SERV:MIGRATE", 2, 0}
};
static void service_command(A2D_Transport *t, char *line, uint32_t sum, uint16_t prefix) {
    A2D_ScpiParsedCommand parsed;
    const A2D_ScpiParseResult result = a2d_scpi_parse(line, commands, sizeof(commands) / sizeof(commands[0]), &parsed);
    if (result != A2D_SCPI_READY) {
        a2d_transport_error(t, result == A2D_SCPI_UNKNOWN_COMMAND ? A2D_ERROR_UNDEFINED_HEADER : A2D_ERROR_SYNTAX); return;
    }
    if (parsed.spec->id == 0) a2d_transport_reply(t, A2D_SOURCE_USB, "A2D_IDENTITY_MIGRATION_20261208");
    else if (parsed.spec->id == 1) {
        uint32_t page;
        if (!a2d_scpi_unsigned_integer(parsed.arguments[0], 1, &page)) {
            a2d_transport_error(t, A2D_ERROR_RANGE); return;
        }
        A2D_SettingsRecord record; char hex[2 * sizeof(record) + 1];
        const char digits[] = "0123456789abcdef";
        a2d_flash_read_page((uint8_t)page, &record, sizeof(record));
        const uint8_t *bytes = (const uint8_t *)&record;
        for (size_t i = 0; i < sizeof(record); ++i) { hex[2*i] = digits[bytes[i] >> 4]; hex[2*i+1] = digits[bytes[i] & 15]; }
        hex[sizeof(hex)-1] = 0; a2d_transport_reply(t, A2D_SOURCE_USB, hex);
    } else if (!a2d_identity_service_migrate(&t->board->storage, sum, prefix)) a2d_transport_error(t, A2D_ERROR_STORAGE);
}
void a2d_identity_service_poll(A2D_Transport *t, uint32_t sum, uint16_t prefix) {
    /* Deliberately USB-only: never parse RS485 or generate any bus traffic. */
    a2d_transport_service_usb_session(t); a2d_transport_service_usb_output(t);
    if (t->usb_pending_size) return;
    char line[A2D_LINE_CAPACITY];
    const int ready = a2d_transport_poll(t, A2D_SOURCE_USB, line);
    if (!ready) return;
    if (ready < 0) { a2d_transport_error(t, A2D_ERROR_INPUT_OVERRUN); return; }
    if (!strncmp(line + strspn(line, " \t\r"), "SERV:", 5)) { service_command(t, line, sum, prefix); return; }
    A2D_Request request;
    const A2D_ParseResult parsed = a2d_parse(line, A2D_SOURCE_USB, a2d_board_address(t->board), &request);
    if (parsed == A2D_PARSE_IGNORE) return;
    if (parsed != A2D_PARSE_READY) { a2d_transport_error(t, (int16_t)parsed); return; }
    switch (request.command) {
    case A2D_CMD_IDENTITY: case A2D_CMD_ERROR: case A2D_CMD_CLEAR: case A2D_CMD_RESET:
    case A2D_CMD_BOOTLOADER: case A2D_CMD_SERIAL_LOCK_QUERY: case A2D_CMD_ADDRESS:
    case A2D_CMD_CALIBRATION: case A2D_CMD_GAIN_QUERY: case A2D_CMD_DATA_RATE_QUERY: case A2D_CMD_MODE_QUERY:
    case A2D_CMD_VOLTAGE: case A2D_CMD_RAW_VOLTAGE:
        if (request.channel <= 4) { a2d_dispatch_execute(t, &request); return; }
        break;
    default: break;
    }
    a2d_transport_error(t, A2D_ERROR_EXECUTION);
}
