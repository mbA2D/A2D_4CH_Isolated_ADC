#include "A2D_SettingsStore.h"
#include "A2D_Flash.h"
#include <stddef.h>
#include <math.h>
#include <string.h>
static const uint32_t Magic = 0x36444341UL, IdentityMagic = 0x35444341UL, PreviousMagic = 0x34444341UL,
    AddressLegacyMagic = 0x33444341UL, LegacyMagic = 0x32444341UL, Commit = 0xc0dec0deUL;
static uint32_t crc32(const void *data, size_t size) {
    uint32_t crc = 0xffffffffUL;
    const uint8_t *bytes = data;
    for (size_t i = 0; i < size; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320UL & (0U - (crc & 1)));
    }
    return ~crc;
}
static uint32_t checksum(const A2D_SettingsRecord *record) { return crc32(record, offsetof(A2D_SettingsRecord, crc)); }
static uint32_t serial_value(uint32_t word) {
    return word == A2D_UNASSIGNED_SERIAL ? word : word & ~A2D_IDENTITY_PROGRAMMED;
}
static bool valid_version(const A2D_SettingsRecord *record, uint32_t magic) {
    const bool has_hardware = magic == Magic || magic == IdentityMagic;
    const uint32_t serial = magic == Magic ? serial_value(record->serial) : record->serial;
    const bool address_ok = has_hardware || magic == PreviousMagic ?
        record->address >= 1 && record->address <= 32 : record->address <= 31;
    if (record->magic != magic || record->commit != Commit || !address_ok || record->crc != checksum(record) ||
        (serial != A2D_UNASSIGNED_SERIAL &&
         (has_hardware ? !a2d_serial_valid(serial) : serial > 9999))) return false;
    if (has_hardware && !(record->hardware >> 16) &&
        !(record->hardware == A2D_UNASSIGNED_HARDWARE && record->serial == A2D_UNASSIGNED_SERIAL)) return false;
    for (uint8_t i = 0; i < 4; ++i)
        if (!isfinite(record->calibration[i].gain) || record->calibration[i].gain == 0 || !isfinite(record->calibration[i].offset)) return false;
    return true;
}
static bool valid(const A2D_SettingsRecord *record) { return valid_version(record, Magic); }
static bool save(A2D_SettingsStore *store, A2D_SettingsRecord record, bool force) {
    for (uint8_t i = 0; i < 4; ++i) if (!a2d_calibration_valid(record.calibration[i])) return false;
    if (!force && store->active >= 0 && record.address == store->saved.address &&
        record.hardware == store->saved.hardware && record.serial == store->saved.serial &&
        !memcmp(record.calibration, store->saved.calibration, sizeof(record.calibration))) return true;
    record.magic = Magic;
    record.sequence = store->active < 0 ? 0 : store->saved.sequence + 1;
    record.commit = Commit;
    record.crc = checksum(&record);
    if (!valid(&record)) return false;
    const uint8_t target = store->active == 0 ? 1 : 0;
    if (!a2d_flash_write_page(target, &record, sizeof(record))) return false;
    A2D_SettingsRecord verify;
    a2d_flash_read_page(target, &verify, sizeof(verify));
    if (!valid(&verify) || memcmp(&verify, &record, sizeof(record))) return false;
    store->active = (int8_t)target; store->saved = record;
    return true;
}
void a2d_settings_init(A2D_SettingsStore *store) {
    memset(store, 0, sizeof(*store));
    store->active = -1; store->saved.serial = A2D_UNASSIGNED_SERIAL;
}
bool a2d_settings_load(A2D_SettingsStore *store, A2D_Calibration *calibration, uint8_t *address) {
    _Static_assert(sizeof(float) == 4 && sizeof(A2D_SettingsRecord) == 60, "Settings record layout changed");
    _Static_assert(offsetof(A2D_SettingsRecord, serial) == 48 && offsetof(A2D_SettingsRecord, crc) == 52, "Settings field offsets changed");
    A2D_SettingsRecord pages[2];
    a2d_flash_read_page(0, &pages[0], sizeof(pages[0]));
    a2d_flash_read_page(1, &pages[1], sizeof(pages[1]));
    bool legacy[2] = {false, false};
    for (uint8_t i = 0; i < 2; ++i) {
        /* V2.1.x CRC/commit occupied the next8 bytes after the common first48. */
        if (pages[i].magic == LegacyMagic && pages[i].crc == Commit && pages[i].serial == crc32(&pages[i], 48)) {
            pages[i].magic = AddressLegacyMagic; pages[i].serial = A2D_UNASSIGNED_SERIAL;
            pages[i].commit = Commit; pages[i].crc = checksum(&pages[i]);
        }
        if (valid_version(&pages[i], AddressLegacyMagic)) {
            /* The format marker makes the0..31 ->1..32 migration happen once. */
            pages[i].magic = PreviousMagic; ++pages[i].address;
            pages[i].crc = checksum(&pages[i]);
        }
        if (valid_version(&pages[i], PreviousMagic)) {
            /* All supported pre-hardware-field revisions are PCB 1.0. The old
               request counter/reserved word must never be treated as hardware. */
            pages[i].magic = IdentityMagic; pages[i].hardware = A2D_HARDWARE_1_0;
            pages[i].crc = checksum(&pages[i]);
        }
        if (valid_version(&pages[i], IdentityMagic)) {
            /* Previously assigned identities were already immutable. Preserve
               that protection; only unassigned units migrate as unlocked. */
            pages[i].magic = Magic;
            if (pages[i].serial != A2D_UNASSIGNED_SERIAL) pages[i].serial |= A2D_IDENTITY_PROGRAMMED;
            pages[i].crc = checksum(&pages[i]); legacy[i] = true;
        }
    }
    const bool a = valid(&pages[0]), b = valid(&pages[1]);
    store->active = a ? 0 : b ? 1 : -1;
    const uint32_t delta = pages[1].sequence - pages[0].sequence;
    if (a && b && delta && delta < 0x80000000UL) store->active = 1;
    if (store->active < 0) {
        return a2d_settings_initialize(store, calibration, address);
    }
    store->saved = pages[store->active];
    *address = (uint8_t)store->saved.address;
    bool repair = legacy[store->active];
    for (uint8_t i = 0; i < 4; ++i) if (!a2d_calibration_load(calibration, i, store->saved.calibration[i])) {
        a2d_calibration_reset(calibration, i); repair = true;
    }
    if (!repair) return true;
    /* Retain trusted serial/address metadata when repairing calibration policy. */
    A2D_SettingsRecord record = store->saved;
    for (uint8_t i = 0; i < 4; ++i) record.calibration[i] = a2d_calibration_get(calibration, i);
    return save(store, record, true);
}
bool a2d_settings_initialize(A2D_SettingsStore *store, A2D_Calibration *calibration, uint8_t *address) {
    *address = 1; a2d_calibration_reset_all(calibration);
    A2D_SettingsRecord record = {0};
    record.address = *address;
    record.hardware = store->saved.hardware; record.serial = store->saved.serial;
    for (uint8_t i = 0; i < 4; ++i) record.calibration[i] = a2d_calibration_get(calibration, i);
    return save(store, record, false);
}
bool a2d_settings_save_calibration(A2D_SettingsStore *store, const A2D_Calibration *calibration, uint8_t channel) {
    if (channel >= 4 || store->active < 0) return false;
    A2D_SettingsRecord record = store->saved; record.calibration[channel] = a2d_calibration_get(calibration, channel);
    return save(store, record, false);
}
bool a2d_settings_save_all_calibration(A2D_SettingsStore *store, const A2D_Calibration *calibration) {
    if (store->active < 0) return false;
    A2D_SettingsRecord record = store->saved;
    for (uint8_t i = 0; i < 4; ++i) record.calibration[i] = a2d_calibration_get(calibration, i);
    return save(store, record, false);
}
bool a2d_settings_save_address(A2D_SettingsStore *store, uint8_t address) {
    if (store->active < 0 || address < 1 || address > 32) return false;
    A2D_SettingsRecord record = store->saved; record.address = address;
    return save(store, record, false);
}
uint32_t a2d_settings_serial(const A2D_SettingsStore *store) { return serial_value(store->saved.serial); }
uint32_t a2d_settings_hardware(const A2D_SettingsStore *store) { return store->saved.hardware; }
bool a2d_settings_identity_locked(const A2D_SettingsStore *store) {
    return store->saved.serial != A2D_UNASSIGNED_SERIAL && (store->saved.serial & A2D_IDENTITY_PROGRAMMED) != 0;
}
bool a2d_settings_provision_serial(A2D_SettingsStore *store, uint32_t serial, uint32_t hardware) {
    if (store->active < 0 || !a2d_serial_valid(serial) || !(hardware >> 16) ||
        a2d_settings_identity_locked(store)) return false;
    A2D_SettingsRecord other;
    a2d_flash_read_page((uint8_t)(1 - store->active), &other, sizeof(other));
    if (store->saved.serial == serial && valid(&other) && other.serial == serial && other.hardware == hardware) return true;
    A2D_SettingsRecord record = store->saved; record.serial = serial; record.hardware = hardware;
    return save(store, record, false) && save(store, store->saved, true);
}
bool a2d_settings_lock_identity(A2D_SettingsStore *store) {
    if (store->active < 0 || a2d_settings_serial(store) == A2D_UNASSIGNED_SERIAL || !(store->saved.hardware >> 16)) return false;
    A2D_SettingsRecord record = store->saved; record.serial |= A2D_IDENTITY_PROGRAMMED;
    A2D_SettingsRecord other;
    a2d_flash_read_page((uint8_t)(1 - store->active), &other, sizeof(other));
    if (store->saved.serial == record.serial && valid(&other) && other.serial == record.serial &&
        other.hardware == record.hardware) return true;
    /* A successful lock leaves both pages locked. Retrying an interrupted
       lock repairs its mirror without reopening identity programming. */
    return save(store, record, false) && save(store, store->saved, true);
}

#ifdef A2D_IDENTITY_MIGRATION_SERVICE
#include "service/identity_migration/service.h"
bool a2d_identity_service_migrate(A2D_SettingsStore *store, uint32_t usb_sum, uint16_t usb_prefix) {
    uint32_t previous, next;
    if (usb_prefix != 0x3659U) return false;
    if (usb_sum == 0x4976386eUL) { previous = 1; next = 2650001; }
    else if (usb_sum == 0x4977386dUL) { previous = 3; next = 2650002; }
    else return false;
    next |= A2D_SERIAL_DATED_FLAG;
    const uint32_t current = a2d_settings_serial(store);
    if (store->active < 0 || !valid(&store->saved) || !a2d_settings_identity_locked(store) ||
        (current != previous && current != next)) return false;
    A2D_SettingsRecord record = store->saved, other;
    record.serial = next | A2D_IDENTITY_PROGRAMMED;
    a2d_flash_read_page((uint8_t)(1 - store->active), &other, sizeof(other));
    if (store->saved.serial == record.serial && valid(&other) && other.serial == record.serial &&
        other.hardware == record.hardware && other.address == record.address &&
        !memcmp(other.calibration, record.calibration, sizeof(record.calibration))) return true;
    /* Both old and replacement records stay locked, including across power loss.
       The second commit replaces the fallback copy without rounding coefficients. */
    return save(store, record, false) && save(store, store->saved, true);
}
#endif
