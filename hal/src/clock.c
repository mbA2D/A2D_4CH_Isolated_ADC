#include "main.h"

static uint32_t previous_cycles, remainder, milliseconds;

void A2D_clock_start(void) {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    previous_cycles = READ_REG(DWT->CYCCNT); remainder = milliseconds = 0;
}
uint32_t A2D_millis(void) {
    /* CYCCNT keeps counting while flash stalls the CPU. SysTick alone loses
       elapsed time when several ticks occur before its ISR can run. Polling
       and every bounded operation sample this clock well within one DWT wrap. */
    const uint32_t mask = A2D_irq_lock(), cycles = READ_REG(DWT->CYCCNT);
    const uint32_t per_ms = SystemCoreClock / 1000U;
    const uint64_t elapsed = (uint64_t)(uint32_t)(cycles - previous_cycles) + remainder;
    milliseconds += (uint32_t)(elapsed / per_ms); remainder = (uint32_t)(elapsed % per_ms);
    previous_cycles = cycles;
    const uint32_t result = milliseconds; A2D_irq_unlock(mask); return result;
}
