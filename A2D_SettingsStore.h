#ifndef A2D_SETTINGSSTORE_H
#define A2D_SETTINGSSTORE_H
#include "A2D_Calibration.h"
#include "A2D_Serial.h"
#ifdef __cplusplus
extern "C" {
#endif
#define A2D_UNASSIGNED_HARDWARE 0U
#define A2D_HARDWARE_1_0 0x00010000UL
#define A2D_IDENTITY_PROGRAMMED 0x40000000UL
typedef struct {
    uint32_t magic, sequence;
    A2D_Coefficients calibration[4];
    uint32_t address, hardware, serial, crc, commit; /* Hardware is major:minor, 16 bits each. */
} A2D_SettingsRecord;
typedef struct { A2D_SettingsRecord saved; int8_t active; } A2D_SettingsStore;
void a2d_settings_init(A2D_SettingsStore *store);
bool a2d_settings_load(A2D_SettingsStore *store, A2D_Calibration *calibration, uint8_t *address);
bool a2d_settings_initialize(A2D_SettingsStore *store, A2D_Calibration *calibration, uint8_t *address);
bool a2d_settings_save_calibration(A2D_SettingsStore *store, const A2D_Calibration *calibration, uint8_t channel);
bool a2d_settings_save_all_calibration(A2D_SettingsStore *store, const A2D_Calibration *calibration);
bool a2d_settings_save_address(A2D_SettingsStore *store, uint8_t address);
uint32_t a2d_settings_serial(const A2D_SettingsStore *store);
uint32_t a2d_settings_hardware(const A2D_SettingsStore *store);
bool a2d_settings_identity_locked(const A2D_SettingsStore *store);
bool a2d_settings_lock_identity(A2D_SettingsStore *store);
bool a2d_settings_provision_serial(A2D_SettingsStore *store, uint32_t serial, uint32_t hardware);

#ifdef __cplusplus
}
#endif
#endif
