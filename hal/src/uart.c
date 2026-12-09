#include "main.h"
#include "A2D_Protocol.h"

enum { RX_SIZE = 512, RX_MASK = RX_SIZE - 1 };
static volatile uint8_t rx[RX_SIZE];
static volatile uint32_t wraps;
static volatile bool fault;
static uint32_t consumed;
static bool discard;
static unsigned marker;
static uint32_t empty_since, read_stamp;
static bool reply_window;
#define RX_ERRORS (USART_SR_PE | USART_SR_FE | USART_SR_NE | USART_SR_ORE)
#define DMA_EVENTS (DMA_ISR_HTIF3 | DMA_ISR_TCIF3 | DMA_ISR_TEIF3)

/* Called with interrupts masked. DMA itself continues receiving. */
static uint32_t produced(void) {
    uint32_t base = wraps;
    uint32_t remaining = READ_REG(DMA1_Channel3->CNDTR);
    if (READ_REG(DMA1->ISR) & DMA_ISR_TCIF3) {
        base += RX_SIZE;
        remaining = READ_REG(DMA1_Channel3->CNDTR);
    }
    return base + RX_SIZE - remaining;
}
static bool failed(void) {
    const uint32_t pending = READ_REG(DMA1->ISR);
    return fault || NVIC_GetPendingIRQ(USART3_IRQn) || (READ_REG(USART3->SR) & RX_ERRORS) || (pending & DMA_ISR_TEIF3) ||
        (pending & (DMA_ISR_HTIF3 | DMA_ISR_TCIF3)) == (DMA_ISR_HTIF3 | DMA_ISR_TCIF3);
}
static void invalidate(uint32_t end) {
    consumed = end; fault = false; discard = true; marker = 0;
}
static uint32_t synchronize(void) {
    const uint32_t end = produced();
    if (failed() || (uint32_t)(end - consumed) >= RX_SIZE) invalidate(end);
    return end;
}
void A2D_uart_start(void) {
    A2D_clock_start();
    /* PB1 is TIM3_CH4. PWM2 stays low until CCR4, and returns low at update.
       One-pulse mode then stops the counter: DE cannot remain asserted after
       the deadline, even while flash stalls the CPU or interrupts are masked. */
    __HAL_RCC_TIM3_CLK_ENABLE();
    __HAL_RCC_TIM3_FORCE_RESET(); __HAL_RCC_TIM3_RELEASE_RESET();
    TIM3->CR1 = TIM_CR1_OPM | TIM_CR1_ARPE;
    TIM3->PSC = SystemCoreClock / 10000U - 1U;
    TIM3->ARR = 2999; TIM3->CCR4 = 3000;
    TIM3->CCMR2 = TIM_CCMR2_OC4M_0 | TIM_CCMR2_OC4M_1 | TIM_CCMR2_OC4M_2;
    TIM3->CCER = TIM_CCER_CC4E; TIM3->EGR = TIM_EGR_UG; TIM3->CNT = 0; TIM3->SR = 0;
    GPIO_InitTypeDef pin = {0}; pin.Pin = GPIO_PIN_1; pin.Mode = GPIO_MODE_AF_PP; pin.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB, &pin);
    reply_window = false; empty_since = read_stamp = A2D_millis();
    __HAL_RCC_DMA1_CLK_ENABLE();
    DMA1_Channel3->CCR = 0;
    DMA1->IFCR = DMA_IFCR_CGIF3;
    DMA1_Channel3->CPAR = (uintptr_t)&USART3->DR;
    DMA1_Channel3->CMAR = (uintptr_t)rx;
    DMA1_Channel3->CNDTR = RX_SIZE;
    wraps = consumed = 0; fault = discard = false; marker = 0;
    __HAL_UART_CLEAR_OREFLAG(&huart3);
    CLEAR_BIT(USART3->CR1, USART_CR1_RXNEIE | USART_CR1_PEIE);
    DMA1_Channel3->CCR = DMA_CCR_MINC | DMA_CCR_CIRC | DMA_CCR_PL_1 |
        DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_TEIE | DMA_CCR_EN;
    SET_BIT(USART3->CR3, USART_CR3_DMAR | USART_CR3_EIE);
    HAL_NVIC_SetPriority(DMA1_Channel3_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Channel3_IRQn);
}
void DMA1_Channel3_IRQHandler(void) {
    const uint32_t events = READ_REG(DMA1->ISR) & DMA_EVENTS;
    /* Clearing only observed flags preserves an event arriving during this ISR. */
    DMA1->IFCR = events;
    if (events & DMA_ISR_TCIF3) wraps += RX_SIZE;
    if ((events & (DMA_ISR_HTIF3 | DMA_ISR_TCIF3)) == (DMA_ISR_HTIF3 | DMA_ISR_TCIF3)) fault = true;
    if (events & DMA_ISR_TEIF3) {
        CLEAR_BIT(DMA1_Channel3->CCR, DMA_CCR_EN);
        DMA1_Channel3->CNDTR = RX_SIZE;
        wraps = 0; fault = true;
        SET_BIT(DMA1_Channel3->CCR, DMA_CCR_EN);
    }
}
void USART3_IRQHandler(void) {
    const uint32_t status = READ_REG(USART3->SR);
    if (status & RX_ERRORS) {
        /* SR then DR clears errors even when ORE is set without RXNE. */
        (void)READ_REG(USART3->DR);
    }
    /* Only receive-error interrupts are enabled; DMA may already have cleared SR. */
    fault = true;
}
int A2D_uart_available(void) {
    const uint32_t mask = A2D_irq_lock();
    const uint32_t before = A2D_millis();
    const uint32_t end = synchronize();
    const int count = (int)(end - consumed) + (int)marker;
    if (!count) empty_since = before;
    A2D_irq_unlock(mask); return count;
}
size_t A2D_uart_read(uint8_t *data, size_t size) {
    const uint32_t mask = A2D_irq_lock();
    const uint32_t before = A2D_millis();
    const uint32_t end = synchronize(), first = consumed;
    read_stamp = empty_since; /* Lower bound, never the later dispatch time. */
    size_t count = 0;
    while (count < size && (marker || consumed != end)) {
        if (marker) {
            data[count++] = marker == 2 ? 0 : '\n'; --marker;
        } else {
            const uint8_t value = rx[consumed++ & RX_MASK];
            if (discard) { if (value == '\n') { discard = false; marker = 2; } }
            else data[count++] = value;
        }
    }
    /* Never hand the parser a copy that DMA overtook while we were reading. */
    const uint32_t after = produced();
    if (failed() || (uint32_t)(after - first) >= RX_SIZE) { invalidate(after); count = 0; }
    if (!marker && consumed == after) empty_since = before;
    A2D_irq_unlock(mask); return count;
}
size_t A2D_uart_write(const uint8_t *data, size_t size) {
    if (!size || size > 200 || !huart3.Init.BaudRate) return 0;
    const uint32_t wire_ms = ((uint32_t)size * 10000U + huart3.Init.BaudRate - 1U) / huart3.Init.BaudRate;
    const uint32_t timeout = wire_ms + 20U > 100U ? wire_ms + 20U : 100U;
    /* HAL waits for the final stop bit (TC), before DE is released by the caller. */
    return HAL_UART_Transmit(&huart3, (uint8_t *)data, (uint16_t)size, timeout) == HAL_OK ? size : 0;
}
static void stop_window(void) {
    CLEAR_BIT(TIM3->CR1, TIM_CR1_CEN); TIM3->CCR4 = TIM3->ARR + 1U;
    TIM3->EGR = TIM_EGR_UG; TIM3->CNT = 0; TIM3->SR = 0; (void)READ_REG(TIM3->CNT); reply_window = false;
}
static void arm_window(uint32_t milliseconds) {
    stop_window(); TIM3->ARR = milliseconds * 10U - 1U; TIM3->CCR4 = TIM3->ARR + 1U;
    TIM3->EGR = TIM_EGR_UG; TIM3->CNT = 0; TIM3->SR = 0; SET_BIT(TIM3->CR1, TIM_CR1_CEN); (void)READ_REG(TIM3->CNT);
}
static bool enable_transmitter(void) {
    if ((READ_REG(TIM3->SR) & TIM_SR_UIF) || !(READ_REG(TIM3->CR1) & TIM_CR1_CEN)) return false;
    uint32_t us = (10000000U + huart3.Init.BaudRate - 1U) / huart3.Init.BaudRate;
    if (us < 100U) us = 100U;
    const uint32_t compare = READ_REG(TIM3->CNT) + (us + 99U) / 100U;
    if (compare >= TIM3->ARR) return false;
    TIM3->CCR4 = compare;
    while (READ_REG(TIM3->CNT) < compare) if (READ_REG(TIM3->SR) & TIM_SR_UIF) return false;
    return !(READ_REG(TIM3->SR) & TIM_SR_UIF);
}
uint32_t A2D_uart_received_at(void) { return read_stamp; }
bool A2D_uart_begin_reply(uint32_t received_at) {
    const uint32_t age = A2D_millis() - received_at;
    if (age >= A2D_RS485_REPLY_MS - 2U) return false;
    /* Two milliseconds cover timestamp quantization and timer setup. */
    arm_window(A2D_RS485_REPLY_MS - age - 2U); reply_window = true; return true;
}
size_t A2D_uart_reply(const uint8_t *data, size_t size) {
    if (!reply_window || !size || size > 200 || !huart3.Init.BaudRate) return 0;
    const uint32_t before = A2D_millis(), end = synchronize();
    if (!marker && consumed == end) empty_since = before;
    const uint32_t remaining = (TIM3->ARR - READ_REG(TIM3->CNT) + 1U) / 10U;
    const uint32_t wire_ms = ((uint32_t)size * 10000U + huart3.Init.BaudRate - 1U) / huart3.Init.BaudRate;
    bool sent = false;
    if (!(READ_REG(TIM3->SR) & TIM_SR_UIF) && remaining > wire_ms + 2U && enable_transmitter()) {
        sent = HAL_UART_Transmit(&huart3, (uint8_t *)data, (uint16_t)size, remaining) == HAL_OK;
        if (READ_REG(TIM3->SR) & TIM_SR_UIF) sent = false;
    }
    stop_window(); return sent ? size : 0;
}
void A2D_set_rs485_receive(bool receive) {
    if (receive) {
        if (reply_window) TIM3->CCR4 = TIM3->ARR + 1U; /* *RST must not restart its reply budget. */
        else stop_window();
    } else { arm_window(A2D_RS485_REPLY_MS); (void)enable_transmitter(); }
}
