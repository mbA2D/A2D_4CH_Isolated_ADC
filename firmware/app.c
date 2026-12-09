#include "A2D_Application.h"
#include "A2D_USB_Bootloader.h"
#include "main.h"
#ifdef A2D_IDENTITY_MIGRATION_SERVICE
#include "service/identity_migration/app.h"
#endif
#ifdef A2D_SKEW_DIAGNOSTIC
#include "diagnostic/adc_skew/diagnostic.h"
#endif
static unsigned usb_id = A2D_PORT_USB, rs485_id = A2D_PORT_RS485;
static int available(void *context) { return A2D_port_available(*(unsigned *)context); }
static size_t read_bytes(void *context, char *data, size_t size) { return A2D_port_read(*(unsigned *)context, (uint8_t *)data, size); }
static size_t write_bytes(void *context, const uint8_t *data, size_t size) { return A2D_port_write(*(unsigned *)context, data, size); }
static int write_space(void *context) { return A2D_port_write_space(*(unsigned *)context); }
static bool connected(void *context) { return A2D_port_connected(*(unsigned *)context); }
static void drain(void *context) { (void)context; } /* HAL UART write already waits for TC. */
static uint32_t received_at(void *context) { (void)context; return A2D_uart_received_at(); }
static bool begin_reply(void *context, uint32_t stamp) { (void)context; return A2D_uart_begin_reply(stamp); }
static size_t reply(void *context, const uint8_t *data, size_t size) { (void)context; return A2D_uart_reply(data, size); }
static bool transmit(void *context, uint8_t address, uint8_t value) {
    (void)context;
#ifdef A2D_SKEW_DIAGNOSTIC
    a2d_skew_before_write(address, value);
    const bool ok = A2D_i2c_write(address, value);
    a2d_skew_after_write(address, value, ok); return ok;
#else
    return A2D_i2c_write(address, value);
#endif
}
static bool receive(void *context, uint8_t address, uint8_t *data, size_t size) { (void)context; return A2D_i2c_read(address, data, size); }
static A2D_I2c i2c = {NULL, transmit, receive};
static A2D_Port usb = {&usb_id, available, read_bytes, write_bytes, write_space, connected, drain, NULL, NULL, NULL};
static A2D_Port rs485 = {&rs485_id, available, read_bytes, write_bytes, write_space, connected, drain, received_at, begin_reply, reply};
static A2D_Board board;
static A2D_Transport transport;
A2D_I2c *a2d_default_i2c_bus(void) { return &i2c; }
void A2D_app_init(void) {
    a2d_board_init(&board, NULL);
    a2d_transport_init(&transport, &usb, &rs485, &board);
#ifdef A2D_SKEW_DIAGNOSTIC
    a2d_skew_init();
#endif
}
void A2D_app_poll(void) {
    A2D_service_usb_bootloader_reset();
#ifdef A2D_IDENTITY_MIGRATION_SERVICE
    a2d_identity_service_poll(&transport, HAL_GetUIDw0() + HAL_GetUIDw2(), (uint16_t)(HAL_GetUIDw1() >> 16));
#else
    a2d_application_poll(&transport);
#ifdef A2D_SKEW_DIAGNOSTIC
    a2d_skew_poll();
#endif
#endif
}
