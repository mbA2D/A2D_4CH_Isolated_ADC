#include "A2D_Transport.h"
#include "A2D_USB_Session.h"
#include <string.h>

static size_t digits(uint32_t value) {
    size_t count = 1; while (value >= 10) { value /= 10; ++count; } return count;
}
static bool address_field(const char **cursor, uint8_t *address) {
    const char *text = *cursor; unsigned value = 0;
    if (*text < '0' || *text > '9') return false;
    do {
        value = value * 10U + (unsigned)(*text++ - '0');
        if (value > 32) return false;
    } while (*text >= '0' && *text <= '9');
    if (*text != ' ') return false;
    *address = (uint8_t)value; *cursor = text + 1; return true;
}
static void clear_output(A2D_Transport *t) { t->output.size = 0; t->output.overflow = false; }
static size_t buffer_write(void *context, const uint8_t *bytes, size_t count) {
    A2D_ReplyBuffer *out = context;
    if (count > sizeof(out->data) - out->size) { out->overflow = true; return 0; }
    memcpy(out->data + out->size, bytes, count); out->size += count; return count;
}
static int poll_port(A2D_ScpiLineReader *reader, A2D_Port *port, char *line) {
    const A2D_ScpiInput input = {port->context, port->available, port->read};
    return a2d_scpi_reader_poll(reader, &input, line);
}
static int rs485_available(void *context) {
    A2D_Transport *t = context; return t->rs485->available(t->rs485->context);
}
static size_t rs485_read(void *context, char *data, size_t size) {
    A2D_Transport *t = context; A2D_Port *port = t->rs485;
    const size_t count = port->read(port->context, data, size);
    /* Latch the receive time of the first byte's batch, never a later fragment. */
    if (count && !t->rs485_line.line.length && !t->rs485_line.line.overflow)
        t->rs485_line_started_at = port->received_at(port->context);
    return count;
}
static int poll_rs485(A2D_Transport *t, char *line) {
    A2D_ScpiLineReader *reader = &t->rs485_line;
    /* The first byte can already be prefetched behind a preceding line. */
    if (!reader->line.length && !reader->line.overflow && a2d_scpi_reader_has_pending(reader))
        t->rs485_line_started_at = t->rs485->received_at(t->rs485->context);
    const A2D_ScpiInput input = {t, rs485_available, rs485_read};
    return a2d_scpi_reader_poll(reader, &input, line);
}
static void recover(A2D_Transport *t) {
    t->waiting = t->request_broadcast = false;
    t->recovering = true; t->needs_resync = true;
    t->quiet_since = A2D_millis(); a2d_scpi_reader_reset(&t->rs485_line);
}
void a2d_transport_init(A2D_Transport *t, A2D_Port *usb, A2D_Port *rs485, A2D_Board *board) {
    memset(t, 0, sizeof(*t)); t->usb = usb; t->rs485 = rs485; t->board = board;
    a2d_scpi_reader_init(&t->usb_line, t->usb_storage, sizeof(t->usb_storage));
    a2d_scpi_reader_init(&t->rs485_line, t->rs485_storage, sizeof(t->rs485_storage));
    t->started = A2D_millis(); recover(t);
}
void a2d_transport_reset(A2D_Transport *t) {
    a2d_scpi_reader_reset(&t->usb_line); clear_output(t); t->usb_pending_size = 0;
    t->started = A2D_millis(); recover(t);
}
void a2d_transport_service_usb_session(A2D_Transport *t) {
    const uint32_t mask = A2D_usb_irq_lock(), current = A2D_usb_session_generation();
    if (current != t->usb_session) {
        t->usb_session = current;
        a2d_scpi_reader_reset(&t->usb_line); clear_output(t); t->usb_pending_size = 0;
        if (t->waiting) recover(t); /* Preserve the old request's timeout origin. */
    }
    A2D_usb_irq_unlock(mask);
}
void a2d_transport_service_recovery(A2D_Transport *t) {
    if (!t->recovering) return;
    A2D_Port *port = t->rs485; char discard[32]; size_t total = 0;
    while (port->available(port->context) > 0 && total < 512) {
        const size_t count = port->read(port->context, discard, sizeof(discard));
        t->quiet_since = A2D_millis();
        if (!count) return;
        total += count;
    }
    const uint32_t now = A2D_millis();
    if ((uint32_t)(now - t->started) < A2D_RS485_TIMEOUT_MS) return;
    if ((uint32_t)(t->quiet_since - t->started) < A2D_RS485_TIMEOUT_MS)
        t->quiet_since = t->started + A2D_RS485_TIMEOUT_MS;
    if (port->available(port->context) == 0 && (uint32_t)(now - t->quiet_since) >= A2D_RS485_QUIET_MS)
        t->recovering = false;
}
bool a2d_transport_has_buffered_input(const A2D_Transport *t, A2D_Source source) {
    return a2d_scpi_reader_has_pending(source == A2D_SOURCE_USB ? &t->usb_line : &t->rs485_line);
}
int a2d_transport_poll(A2D_Transport *t, A2D_Source source, char *line) {
    if (source == A2D_SOURCE_USB) {
        const uint32_t mask = A2D_usb_irq_lock();
        a2d_transport_service_usb_session(t);
        const int result = A2D_usb_session_open() ? poll_port(&t->usb_line, t->usb, line) : 0;
        A2D_usb_irq_unlock(mask); return result;
    }
    if (t->recovering) return 0;
    const int result = poll_rs485(t, line);
    if (result <= 0) return result;
    const char *payload = line; uint8_t address;
    if (!address_field(&payload, &address) || (address && address != a2d_board_address(t->board))) return 0;
    A2D_Port *port = t->rs485;
    t->reply_address = address; t->received_at = t->rs485_line_started_at;
    t->request_broadcast = address == 0;
    t->reply_ready = t->pop_error_after_reply = false; t->request_error = 0;
    if ((uint32_t)(A2D_millis() - t->received_at) >= A2D_RS485_REPLY_MS ||
        (!t->request_broadcast && !port->begin_reply(port->context, t->received_at))) {
        t->request_broadcast = false;
        a2d_transport_error(t, A2D_ERROR_RS485_DEADLINE); return 0;
    }
    memmove(line, payload, strlen(payload) + 1); return 1;
}
A2D_Writer a2d_transport_begin_reply(A2D_Transport *t, A2D_Source source) {
    (void)source; clear_output(t); return (A2D_Writer){&t->output, buffer_write};
}
void a2d_transport_service_usb_output(A2D_Transport *t) {
    if (!t->usb_pending_size) return;
    A2D_Port *usb = t->usb; const uint32_t mask = A2D_usb_irq_lock();
    if (A2D_usb_session_generation() != t->usb_session || !A2D_usb_session_open() || !usb->connected(usb->context))
        t->usb_pending_size = 0;
    else if (usb->write_space(usb->context) >= (int)t->usb_pending_size &&
             usb->write(usb->context, t->usb_pending, t->usb_pending_size) == t->usb_pending_size)
        t->usb_pending_size = 0;
    A2D_usb_irq_unlock(mask);
}
bool a2d_transport_end_reply(A2D_Transport *t, A2D_Source source) {
    const size_t size = t->output.size;
    if (t->output.overflow) { a2d_transport_error(t, A2D_ERROR_QUERY); return false; }
    if (source == A2D_SOURCE_RS485) { t->reply_ready = true; return true; }
    if (size > sizeof(t->usb_pending)) { a2d_transport_error(t, A2D_ERROR_QUERY); return false; }
    if (t->usb_pending_size) return false;
    memcpy(t->usb_pending, t->output.data, size); t->usb_pending_size = size;
    a2d_transport_service_usb_output(t); return true;
}
bool a2d_transport_reply(A2D_Transport *t, A2D_Source source, const char *line) {
    A2D_Writer out = a2d_transport_begin_reply(t, source);
    a2d_writer_text(&out, line); a2d_writer_newline(&out); return a2d_transport_end_reply(t, source);
}
void a2d_transport_finish_request(A2D_Transport *t) {
    if (t->request_broadcast) {
        t->request_broadcast = t->reply_ready = false;
        clear_output(t); return; /* Never arm or transmit ACK, data or ERR. */
    }
    A2D_ReplyBuffer frame = {{0}, 0, false}; A2D_Writer out = {&frame, buffer_write};
    a2d_writer_uint(&out, t->reply_address);
    if (t->request_error) {
        const int16_t code = t->request_error;
        a2d_writer_text(&out, " ERR ");
        if (code < 0) a2d_writer_text(&out, "-");
        a2d_writer_uint(&out, code < 0 ? (uint32_t)(-(int32_t)code) : (uint32_t)code);
        a2d_writer_text(&out, ",\""); a2d_writer_text(&out, a2d_error_message(code)); a2d_writer_text(&out, "\"");
        a2d_writer_newline(&out);
    } else if (t->reply_ready) {
        a2d_writer_text(&out, " OK "); buffer_write(&frame, t->output.data, t->output.size);
    } else { a2d_writer_text(&out, " OK"); a2d_writer_newline(&out); }
    A2D_Port *port = t->rs485;
    const bool sent = !frame.overflow && port->reply(port->context, frame.data, frame.size) == frame.size;
    if (!sent) a2d_transport_error(t,
        (uint32_t)(A2D_millis() - t->received_at) >= A2D_RS485_REPLY_MS ? A2D_ERROR_RS485_DEADLINE : A2D_ERROR_RS485_WRITE);
    else if (!t->request_error && t->pop_error_after_reply) a2d_scpi_errors_pop(&t->errors);
}
static bool send_request(A2D_Transport *t, const uint8_t *data, size_t size) {
    A2D_Port *port = t->rs485; a2d_board_set_rs485_receive(t->board, false);
    const bool sent = port->write(port->context, data, size) == size;
    port->drain(port->context); a2d_board_set_rs485_receive(t->board, true); return sent;
}
static bool send_command(A2D_Transport *t, uint8_t address, const char *line) {
    if (t->waiting) { a2d_transport_error(t, A2D_ERROR_RS485_BUSY); return false; }
    if (strlen(line) + digits(address) + 3 > A2D_LINE_CAPACITY) {
        a2d_transport_error(t, A2D_ERROR_INPUT_OVERRUN); return false;
    }
    a2d_transport_service_recovery(t);
    if (t->recovering) { a2d_transport_error(t, A2D_ERROR_RS485_BUSY); return false; }
    A2D_Port *port = t->rs485;
    if (t->rs485_line.line.length || t->rs485_line.line.overflow ||
        a2d_scpi_reader_has_pending(&t->rs485_line) || port->available(port->context) > 0) {
        t->started = A2D_millis(); recover(t); a2d_transport_error(t, A2D_ERROR_RS485_BUSY); return false;
    }
    a2d_scpi_reader_reset(&t->rs485_line);
    if (t->needs_resync) {
        static const uint8_t reset_line[] = {0, '\n'};
        if (!send_request(t, reset_line, sizeof(reset_line))) {
            t->started = A2D_millis(); recover(t); a2d_transport_error(t, A2D_ERROR_RS485_WRITE); return false;
        }
        t->needs_resync = false;
    }
    A2D_Writer out = a2d_transport_begin_reply(t, A2D_SOURCE_USB);
    a2d_writer_uint(&out, address); a2d_writer_text(&out, " ");
    a2d_writer_text(&out, line); a2d_writer_newline(&out);
    if (t->output.overflow || !send_request(t, t->output.data, t->output.size)) {
        t->started = A2D_millis(); recover(t); a2d_transport_error(t, A2D_ERROR_RS485_WRITE); return false;
    }
    return true;
}
void a2d_transport_forward(A2D_Transport *t, uint8_t address, const char *line, bool expects_reply) {
    if (!send_command(t, address, line)) return;
    t->expected_address = address; t->expects_data = expects_reply;
    t->started = A2D_millis(); t->waiting = true;
}
bool a2d_transport_broadcast(A2D_Transport *t, const char *line) {
    return send_command(t, 0, line);
}
static bool error_reply(const char *text, int16_t *code) {
    bool negative = false; unsigned value = 0;
    if (*text == '-') { negative = true; ++text; }
    if (*text < '0' || *text > '9') return false;
    do { value = value * 10U + (unsigned)(*text++ - '0'); if (value > 32767U + negative) return false; }
    while (*text >= '0' && *text <= '9');
    if (!value || text[0] != ',' || text[1] != '"') return false;
    text += 2; const char *end = strchr(text, '"');
    if (!end || end[1]) return false;
    *code = (int16_t)(negative ? -(int32_t)value : (int32_t)value); return true;
}
void a2d_transport_poll_forward(A2D_Transport *t) {
    if (!t->waiting) return;
    if ((uint32_t)(A2D_millis() - t->started) >= A2D_RS485_TIMEOUT_MS) {
        recover(t); a2d_transport_error(t, A2D_ERROR_RS485_TIMEOUT); return;
    }
    char frame[A2D_LINE_CAPACITY];
    const int result = poll_port(&t->rs485_line, t->rs485, frame); if (result <= 0) return;
    if ((uint32_t)(A2D_millis() - t->started) >= A2D_RS485_TIMEOUT_MS) {
        recover(t); a2d_transport_error(t, A2D_ERROR_RS485_TIMEOUT); return;
    }
    const char *payload = frame; uint8_t address;
    if (!address_field(&payload, &address) || address != t->expected_address) return;
    if (!strncmp(payload, "ERR ", 4)) {
        int16_t code; if (!error_reply(payload + 4, &code)) return;
        t->waiting = false; a2d_transport_error(t, code); return;
    }
    if (t->expects_data) {
        if (strncmp(payload, "OK ", 3) || !payload[3]) return;
        t->waiting = false; a2d_transport_reply(t, A2D_SOURCE_USB, payload + 3);
    } else if (!strcmp(payload, "OK")) t->waiting = false;
}
void a2d_transport_error(A2D_Transport *t, int16_t code) {
    if (!t->request_error) t->request_error = code;
    a2d_scpi_errors_push(&t->errors, code);
}
