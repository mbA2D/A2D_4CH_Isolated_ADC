#ifndef A2D_SERIAL_H
#define A2D_SERIAL_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define A2D_UNASSIGNED_SERIAL UINT32_MAX
#define A2D_SERIAL_DATED_FLAG 0x80000000UL

/* YY denotes the ISO week-year 2000..2099. NNN is 001..999. */
static inline bool a2d_serial_date_valid(uint32_t number) {
    if (number > 9999999UL || number % 1000 == 0) return false;
    const unsigned year = 2000 + number / 100000, week = number / 1000 % 100;
    const unsigned previous = year - 1;
    const unsigned january_first = (previous + previous / 4 - previous / 100 + previous / 400 + 1) % 7;
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    const unsigned weeks = january_first == 4 || (january_first == 3 && leap) ? 53 : 52;
    return week >= 1 && week <= weeks;
}
static inline bool a2d_serial_valid(uint32_t serial) {
    return serial <= 9999 || ((serial & A2D_SERIAL_DATED_FLAG) &&
        a2d_serial_date_valid(serial & ~A2D_SERIAL_DATED_FLAG));
}
/* Bit 31 distinguishes seven-digit serials, including leading YY=00, from
   existing four-digit identities. The flash record remains 60 bytes. */
static inline void a2d_serial_format(uint32_t serial, char text[11]) {
    if (serial == A2D_UNASSIGNED_SERIAL) { strcpy(text, "UNASSIGNED"); return; }
    const unsigned width = serial & A2D_SERIAL_DATED_FLAG ? 7 : 4;
    serial &= ~A2D_SERIAL_DATED_FLAG;
    text[width] = 0;
    for (unsigned i = width; i; --i) { text[i - 1] = (char)('0' + serial % 10); serial /= 10; }
}
#endif
