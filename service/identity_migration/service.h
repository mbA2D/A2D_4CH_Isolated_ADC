#ifndef A2D_IDENTITY_SERVICE_H
#define A2D_IDENTITY_SERVICE_H
#ifndef A2D_IDENTITY_MIGRATION_SERVICE
#error "Identity service must never be compiled into normal firmware"
#endif
#include "A2D_SettingsStore.h"
#ifdef __cplusplus
extern "C" {
#endif
bool a2d_identity_service_migrate(A2D_SettingsStore *store, uint32_t usb_sum, uint16_t usb_prefix);
#ifdef __cplusplus
}
#endif
#endif
