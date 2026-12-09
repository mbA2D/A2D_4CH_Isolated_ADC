#ifndef A2D_SKEW_DIAGNOSTIC_H
#define A2D_SKEW_DIAGNOSTIC_H
#ifndef A2D_SKEW_DIAGNOSTIC
#error "ADC timing diagnostic must not be part of normal firmware"
#endif
#include "A2D_Transport.h"
void a2d_skew_init(void);
void a2d_skew_before_write(uint8_t address, uint8_t value);
void a2d_skew_after_write(uint8_t address, uint8_t value, bool ok);
void a2d_skew_poll(void);
bool a2d_skew_command(A2D_Transport *transport, A2D_Source source, char *line);
#endif
