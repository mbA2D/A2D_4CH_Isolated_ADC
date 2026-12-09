#include "diagnostic.h"
#include "main.h"
#include <A2D_Scpi.h>
#include <string.h>

enum { FRAMES = 8 };
typedef struct { uint32_t low, high; } Interval;
static struct {
    bool armed, active, done;
    uint8_t mode, role, frames, cursor, started, count[4], error, fast;
    uint32_t anchor_low, anchor_high, anchor_width, capture_flags, capture_age, began, polls;
    Interval start[4], end[4][FRAMES];
    uint32_t last_busy[4], last_poll[4], max_gap;
    uint32_t before_write, original_speed, mark_low, mark_high;
} state;
static uint32_t cycles(void) { return READ_REG(DWT->CYCCNT); }
void a2d_skew_init(void) {
    __HAL_RCC_TIM2_CLK_ENABLE(); __HAL_RCC_TIM2_FORCE_RESET(); __HAL_RCC_TIM2_RELEASE_RESET();
    __HAL_AFIO_REMAP_TIM2_PARTIAL_2();
    /* Observe PB10 TX and PB11 RX without changing their USART GPIO modes.
       Hardware CCR latches the last rising edge: no interrupt-latency alignment. */
    TIM2->PSC = SystemCoreClock / 1000000U - 1U; TIM2->ARR = 65535;
    TIM2->CCMR2 = TIM_CCMR2_CC3S_0 | TIM_CCMR2_CC4S_0;
    TIM2->CCER = TIM_CCER_CC3E | TIM_CCER_CC4E;
    TIM2->EGR = TIM_EGR_UG; TIM2->SR = 0; TIM2->CR1 = TIM_CR1_CEN;
}
static bool capture_edge(uint32_t *low, uint32_t *high) {
    const uint32_t mask = A2D_irq_lock(), before = cycles();
    const uint16_t counter = (uint16_t)TIM2->CNT;
    const uint32_t flags = TIM2->SR;
    const uint16_t captured = (uint16_t)(state.role ? TIM2->CCR4 : TIM2->CCR3);
    const uint32_t after = cycles(); A2D_irq_unlock(mask);
    const uint32_t per_us = SystemCoreClock / 1000000U;
    const uint32_t age = (uint16_t)(counter - captured);
    state.capture_flags = flags; state.capture_age = age;
    if (!(flags & (state.role ? TIM_SR_CC4IF : TIM_SR_CC3IF)) || age < 1 || age > 5000) {
        state.error = 1; state.armed = false; return false;
    }
    /* Counter/capture quantization costs at most one tick each. */
    *low = before - (age + 1U) * per_us;
    *high = after - (age - 1U) * per_us;
    return true;
}
static bool begin_capture(void) {
    if (!capture_edge(&state.anchor_low, &state.anchor_high)) return false;
    state.anchor_width = state.anchor_high - state.anchor_low;
    state.active = true; state.armed = false; state.began = cycles();
    return true;
}
static void stop_capture(void) {
    state.active = false;
    if (state.original_speed) {
        hi2c1.Init.ClockSpeed = state.original_speed;
        if (HAL_I2C_Init(&hi2c1) != HAL_OK) state.error = 6;
        state.original_speed = 0;
    }
}
static void mark_clock(void) {
    uint32_t low, high;
    if (capture_edge(&low, &high)) {
        state.mark_low = low - state.anchor_high; state.mark_high = high - state.anchor_low;
    }
}
static bool matches(uint8_t address, uint8_t value) {
    return state.mode ? address >= 0x68 && address <= 0x6b && (value & 0x10) : address == 0 && value == 8;
}
void a2d_skew_before_write(uint8_t address, uint8_t value) {
    if ((!state.armed && !state.active) || !matches(address, value)) return;
    if (state.armed && !begin_capture()) return;
    if (!state.active) return;
    state.before_write = cycles();
}
void a2d_skew_after_write(uint8_t address, uint8_t value, bool ok) {
    if (!state.active || !matches(address, value)) return;
    const uint32_t stamp = cycles();
    if (!ok) { state.error = 2; stop_capture(); return; }
    const uint8_t first = state.mode ? address - 0x68 : 0, end = state.mode ? first + 1 : 4;
    for (uint8_t ch = first; ch < end; ++ch) {
        if (state.started & (1U << ch)) { state.error = 3; stop_capture(); return; }
        state.start[ch] = (Interval){state.before_write - state.anchor_high, stamp - state.anchor_low};
        state.last_busy[ch] = state.start[ch].low;
        state.started |= (uint8_t)(1U << ch);
    }
}
void a2d_skew_poll(void) {
    if (!state.active) return;
    if ((uint32_t)(cycles() - state.began) > SystemCoreClock * 2U) {
        state.error = 4; stop_capture(); return;
    }
    if (state.fast && state.started == 15 && !state.original_speed) {
        state.original_speed = hi2c1.Init.ClockSpeed; hi2c1.Init.ClockSpeed = 400000;
        if (HAL_I2C_Init(&hi2c1) != HAL_OK) { state.error = 6; stop_capture(); return; }
    }
    const uint8_t ch = state.cursor; state.cursor = (state.cursor + 1U) % 4U;
    if (!(state.started & (1U << ch)) || state.count[ch] >= state.frames) return;
    uint8_t data[3];
    const uint32_t before = cycles();
    if (!A2D_i2c_read((uint8_t)(0x68 + ch), data, sizeof(data))) {
        state.error = 5; stop_capture(); return;
    }
    const uint32_t after = cycles(); ++state.polls;
    if (state.last_poll[ch] && before - state.last_poll[ch] > state.max_gap) state.max_gap = before - state.last_poll[ch];
    state.last_poll[ch] = before;
    if (data[2] & 0x80) state.last_busy[ch] = before - state.anchor_high;
    else {
        state.end[ch][state.count[ch]++] = (Interval){state.last_busy[ch], after - state.anchor_low};
        /* Reading a completed conversion clears RDY; next completion is later
           than this read's beginning even if no intervening busy poll is seen. */
        state.last_busy[ch] = before - state.anchor_high;
    }
    if (state.count[0] == state.frames && state.count[1] == state.frames &&
        state.count[2] == state.frames && state.count[3] == state.frames) { stop_capture(); state.done = true; }
}
static void numbers(A2D_Transport *t, const uint32_t *values, size_t count) {
    A2D_Writer out = a2d_transport_begin_reply(t, A2D_SOURCE_USB);
    for (size_t i = 0; i < count; ++i) { if (i) a2d_writer_text(&out, ","); a2d_writer_uint(&out, values[i]); }
    a2d_writer_newline(&out); a2d_transport_end_reply(t, A2D_SOURCE_USB);
}
bool a2d_skew_command(A2D_Transport *t, A2D_Source source, char *line) {
    if (strncmp(line + strspn(line, " \t\r"), "DIAG:", 5)) return false;
    if (source == A2D_SOURCE_RS485 && t->request_broadcast && !strcmp(line, "DIAG:MARK")) {
        if (!state.active && state.done) mark_clock();
        else a2d_transport_error(t, A2D_ERROR_EXECUTION);
        return true;
    }
    if (source != A2D_SOURCE_USB) { a2d_transport_error(t, A2D_ERROR_EXECUTION); return true; }
    static const A2D_ScpiCommandSpec commands[] = {
        {"DIAG:TYPE?", 0, 0}, {"DIAG:ARM", 1, 4}, {"DIAG:STATE?", 2, 0},
        {"DIAG:START?", 3, 1}, {"DIAG:READY?", 4, 2}, {"DIAG:STOP", 5, 0}, {"DIAG:MARK", 6, 0}, {"DIAG:CLOCK?", 7, 0}
    };
    A2D_ScpiParsedCommand parsed;
    const A2D_ScpiParseResult result = a2d_scpi_parse(line, commands, sizeof(commands)/sizeof(commands[0]), &parsed);
    if (result != A2D_SCPI_READY) { a2d_transport_error(t, result == A2D_SCPI_UNKNOWN_COMMAND ? A2D_ERROR_UNDEFINED_HEADER : A2D_ERROR_SYNTAX); return true; }
    uint32_t a = 0, b = 0, c = 0, fast = 0;
    switch (parsed.spec->id) {
    case 0: a2d_transport_reply(t, source, "A2D_ADC_SKEW_DIAGNOSTIC_20261209_V2"); break;
    case 1:
        if (!a2d_scpi_unsigned_integer(parsed.arguments[0], 1, &a) ||
            !a2d_scpi_unsigned_integer(parsed.arguments[1], 1, &b) ||
            !a2d_scpi_unsigned_integer(parsed.arguments[2], FRAMES, &c) ||
            !a2d_scpi_unsigned_integer(parsed.arguments[3], 1, &fast) || !c || (!a && c != 1)) {
            a2d_transport_error(t, A2D_ERROR_RANGE); break;
        }
        stop_capture(); memset(&state, 0, sizeof(state)); state.mode = (uint8_t)a; state.role = (uint8_t)b;
        state.frames = (uint8_t)c; state.fast = (uint8_t)fast; state.armed = true; TIM2->SR = 0;
        break;
    case 2: {
        const uint32_t values[] = {state.armed, state.active, state.done, state.error, state.capture_flags,
            state.capture_age, state.anchor_width, state.max_gap, state.polls, SystemCoreClock};
        numbers(t, values, sizeof(values)/sizeof(values[0])); break;
    }
    case 3:
        if (!a2d_scpi_unsigned_integer(parsed.arguments[0], 4, &a) || !a || !(state.started & (1U << (a-1)))) {
            a2d_transport_error(t, A2D_ERROR_RANGE); break;
        }
        { const uint32_t values[] = {state.start[a-1].low, state.start[a-1].high}; numbers(t, values, 2); }
        break;
    case 4:
        if (!a2d_scpi_unsigned_integer(parsed.arguments[0], 4, &a) || !a ||
            !a2d_scpi_unsigned_integer(parsed.arguments[1], FRAMES - 1, &b) || b >= state.count[a-1]) {
            a2d_transport_error(t, A2D_ERROR_RANGE); break;
        }
        { const uint32_t values[] = {state.end[a-1][b].low, state.end[a-1][b].high}; numbers(t, values, 2); }
        break;
    case 6:
        if (state.active || !state.done || state.role || a2d_board_address(t->board) != 1) {
            a2d_transport_error(t, A2D_ERROR_EXECUTION); break;
        }
        if (a2d_transport_broadcast(t, "DIAG:MARK")) mark_clock();
        break;
    case 7: {
        const uint32_t values[] = {state.mark_low, state.mark_high}; numbers(t, values, 2); break;
    }
    default: state.armed = false; stop_capture(); break;
    }
    return true;
}
