#include "A2D_Measurement.h"
#include "A2D_BoardConfig.h"
#include <math.h>
#include <string.h>
static const uint8_t addresses[4] = {
    A2D_4CH_ISO_ADC_CH1_I2C_ADDR, A2D_4CH_ISO_ADC_CH2_I2C_ADDR,
    A2D_4CH_ISO_ADC_CH3_I2C_ADDR, A2D_4CH_ISO_ADC_CH4_I2C_ADDR
};
static bool general_call(A2D_Measurement *measurement, uint8_t command) {
    return measurement->bus->transmit(measurement->bus->context, 0, command);
}
static void retain_sample(A2D_Measurement *measurement, uint8_t channel, const uint8_t data[3]) {
    if (data[2] & 0x80) return;
    if (!(measurement->config[channel] & 0x10) && !(measurement->triggered & (1U << channel))) return;
    const uint8_t rate = (data[2] >> 2) & 3;
    int32_t code = ((int32_t)data[0] << 8) | data[1];
    if (code & 0x8000) code -= 65536;
    code *= 1 << (2 * (2 - rate));
    const unsigned gain = 1U << (data[2] & 3);
    measurement->latest[channel] = (float)code * (2.048f / (32768.0f * gain));
    measurement->valid |= (uint8_t)(1U << channel);
}
static bool configure(A2D_Measurement *measurement, uint8_t channel, uint8_t config) {
    measurement->valid &= (uint8_t)~(1U << channel); measurement->triggered &= (uint8_t)~(1U << channel);
    /* Latch the hardware configuration with RDY set. In one-shot mode its
       incidental conversion is not published: triggered remains clear until
       the explicit general-call trigger starts the requested acquisition. */
    uint8_t echo[3];
    measurement->configured[channel] = measurement->bus->transmit(measurement->bus->context, addresses[channel], config | 0x80) &&
        measurement->bus->receive(measurement->bus->context, addresses[channel], echo, sizeof(echo)) && (echo[2] & 0x1f) == config;
    if (measurement->configured[channel]) measurement->config[channel] = config;
    return measurement->configured[channel];
}
bool a2d_measurement_begin(A2D_Measurement *measurement, A2D_I2c *bus) {
    measurement->bus = bus ? bus : a2d_default_i2c_bus();
    return a2d_measurement_reset(measurement);
}
bool a2d_measurement_reset(A2D_Measurement *measurement) {
    measurement->valid = measurement->triggered = 0;
    bool ok = general_call(measurement, 0x06);
    for (uint8_t i = 0; i < 4; ++i) {
        measurement->config[i] = 0x18; /* gain1, 15SPS, continuous */
        measurement->configured[i] = false;
        if (!configure(measurement, i, measurement->config[i])) ok = false;
    }
    return ok;
}
float a2d_measurement_read_raw(A2D_Measurement *measurement, uint8_t channel) {
    float values[4];
    return channel < 4 && a2d_measurement_read_group(measurement, (uint8_t)(1U << channel), values) ? values[channel] : NAN;
}
bool a2d_measurement_read_group(A2D_Measurement *measurement, uint8_t mask, float values[4]) {
    if (!mask || (mask & ~15U) || !values) return false;
    float result[4] = {0};
    for (uint8_t channel = 0; channel < 4; ++channel) {
        if (!(mask & (1U << channel))) continue;
        if (!measurement->configured[channel]) return false;
        if (!(measurement->config[channel] & 0x10) && !(measurement->triggered & (1U << channel))) return false;
        uint8_t data[3];
        if (!measurement->bus->receive(measurement->bus->context, addresses[channel], data, sizeof(data))) return false;
        const uint8_t config = data[2], rate = (config >> 2) & 3;
        if ((config & 0x1f) != measurement->config[channel] || rate > 2) return false;
        retain_sample(measurement, channel, data);
        if (!(measurement->valid & (1U << channel))) return false;
        result[channel] = measurement->latest[channel];
    }
    memcpy(values, result, sizeof(result)); return true;
}
bool a2d_measurement_set_gain(A2D_Measurement *measurement, uint8_t channel, uint8_t gain) {
    return channel < 4 && gain <= 3 && configure(measurement, channel, (measurement->config[channel] & ~3U) | gain);
}
bool a2d_measurement_set_rate(A2D_Measurement *measurement, uint8_t channel, uint8_t rate) {
    return channel < 4 && rate <= 2 && configure(measurement, channel, (measurement->config[channel] & ~12U) | (rate << 2));
}
bool a2d_measurement_set_mode(A2D_Measurement *measurement, uint8_t channel, uint8_t mode) {
    return channel < 4 && mode <= 1 && configure(measurement, channel, (measurement->config[channel] & ~16U) | (mode << 4));
}
bool a2d_measurement_trigger(A2D_Measurement *measurement) {
    const bool ok = general_call(measurement, 0x08);
    measurement->valid = 0; measurement->triggered = ok ? 15 : 0;
    for (uint8_t i = 0; i < 4; ++i) {
        measurement->config[i] &= ~16U;
        if (!ok) measurement->configured[i] = false;
    }
    return ok;
}

bool a2d_measurement_get_configuration(A2D_Measurement *measurement, uint8_t channel, uint8_t *configuration) {
    if (channel >= 4 || !measurement->configured[channel]) return false;
    uint8_t data[3];
    if (!measurement->bus->receive(measurement->bus->context, addresses[channel], data, sizeof(data))) return false;
    const uint8_t config = data[2] & 0x1f;
    if (config != measurement->config[channel] || ((config >> 2) & 3) > 2) return false;
    /* Configuration reads consume RDY too; preserve any completed result. */
    retain_sample(measurement, channel, data);
    *configuration = config;
    return true;
}
