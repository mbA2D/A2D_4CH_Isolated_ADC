#define NOMINMAX
#include <windows.h>
#include <iostream>
#include <stdexcept>
#include <math.h>
#include <limits>
#include <stddef.h>
#include <string.h>
#include "A2D_4CH_Isolated_ADC.h"
#include "A2D_Flash.h"
#include "service_fakes/stm32f1xx_hal.h"
#include "service_fakes/Wire.h"
// Fault injection and legacy reconstruction below deliberately use deployed byte offsets.
static_assert(sizeof(float)==4 && sizeof(A2D_SettingsRecord)==60,"Settings fixture layout changed");
static_assert(offsetof(A2D_SettingsRecord,calibration)==8 && offsetof(A2D_SettingsRecord,hardware)==44 &&
              offsetof(A2D_SettingsRecord,serial)==48 && offsetof(A2D_SettingsRecord,crc)==52 &&
              offsetof(A2D_SettingsRecord,commit)==56,"Settings fixture offsets changed");
FakeI2c defaultBus;
static uint32_t test_clock=0;
static bool ledOn=true,rs485Receiving=false;
extern "C" A2D_I2c *a2d_default_i2c_bus(void){return &defaultBus.bus;}
extern "C" uint32_t A2D_millis(){return test_clock++;}
extern "C" void A2D_delay(uint32_t ms){test_clock+=ms;}
extern "C" void A2D_set_led(bool on){ledOn=on;}
extern "C" void A2D_set_rs485_receive(bool receive){rs485Receiving=receive;}
#define CHECK(c) do{if(!(c))throw std::runtime_error(#c);}while(0)
static unsigned erases=0,programs=0;
static int failAfter=-1;
static bool locked=true,failUnlock=false,corruptCommit=false;
bool operation(){if(failAfter==0)return false;if(failAfter>0)--failAfter;return true;}
extern "C" int HAL_FLASH_Unlock(void){if(failUnlock)return HAL_ERROR;locked=false;return HAL_OK;}
extern "C" int HAL_FLASH_Lock(void){locked=true;return HAL_OK;}
extern "C" int HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *e,uint32_t *error){
    CHECK(!locked && e->TypeErase==FLASH_TYPEERASE_PAGES && e->NbPages==1);
    CHECK(e->PageAddress==A2D_SETTINGS_FLASH_BASE || e->PageAddress==A2D_SETTINGS_FLASH_BASE+1024);
    if(!operation())return HAL_ERROR;
    ++erases;*error=0;memset(reinterpret_cast<void *>(e->PageAddress),0xff,1024);return HAL_OK;
}
extern "C" int HAL_FLASH_Program(uint32_t type,uint32_t address,uint64_t value){
    CHECK(!locked && type==FLASH_TYPEPROGRAM_HALFWORD && !(address&1));
    CHECK(address>=A2D_SETTINGS_FLASH_BASE && address<A2D_SETTINGS_FLASH_BASE+2048);
    if(!operation())return HAL_ERROR;
    ++programs;*reinterpret_cast<uint16_t *>(address)=static_cast<uint16_t>(value);
    if(corruptCommit && (address%1024)==58)*reinterpret_cast<uint8_t *>(address-50)^=1;
    return HAL_OK;
}
uint8_t *flash(){return reinterpret_cast<uint8_t *>(A2D_SETTINGS_FLASH_BASE);}
void cleanFlash(){memset(flash(),0xff,2048);erases=programs=0;failAfter=-1;locked=true;failUnlock=corruptCommit=false;}
bool approx(float a,float b){return fabs(a-b)<0.000001f;}
void calibration_math(){
    A2D_Calibration cal;a2d_calibration_init(&cal);CHECK(a2d_calibration_calibrate(&cal,2,0.25f,0.125f,4.375f,1.625f));
    CHECK(approx(a2d_calibration_apply(&cal,2,0.125f),0.25f)&&approx(a2d_calibration_apply(&cal,2,1.625f),4.375f));
    const auto old=a2d_calibration_get(&cal,2);
    CHECK(!a2d_calibration_calibrate(&cal,2,0,1,5,1));CHECK(!a2d_calibration_calibrate(&cal,2,0,0,0,1));
    CHECK(!a2d_calibration_calibrate(&cal,2,0,0,std::numeric_limits<float>::infinity(),1));
    CHECK(!a2d_calibration_calibrate(&cal,2,-3e38f,0,3e38f,1));CHECK(!a2d_calibration_calibrate(&cal,2,0,0,1e-30f,1e30f));
    CHECK(a2d_calibration_get(&cal,2).gain==old.gain && a2d_calibration_get(&cal,2).offset==old.offset);
    CHECK(isnan(a2d_calibration_apply(&cal,4,0.0f)));
    CHECK(isnan(a2d_calibration_apply(&cal,255,1.0f))); // Invalid channels must not resemble a valid 0 V reading.
}
void calibration_ranges(){
    A2D_Calibration cal;a2d_calibration_init(&cal);CHECK(a2d_calibration_calibrate(&cal,0,0,0,2.75f,1));const auto old=a2d_calibration_get(&cal,0);
    const A2D_Coefficients invalid[]={
        {nextafterf(A2D_CAL_MIN_GAIN,0),0},{nextafterf(A2D_CAL_MAX_GAIN,INFINITY),0},{-A2D_CAL_DEFAULT_GAIN,0},{0,0},
        {1e20f,0},{A2D_CAL_DEFAULT_GAIN,nextafterf(A2D_CAL_MAX_OFFSET,INFINITY)},
        {A2D_CAL_DEFAULT_GAIN,-nextafterf(A2D_CAL_MAX_OFFSET,INFINITY)},{NAN,0},{A2D_CAL_DEFAULT_GAIN,std::numeric_limits<float>::infinity()}};
    CHECK(a2d_calibration_valid({A2D_CAL_MIN_GAIN,-A2D_CAL_MAX_OFFSET}));CHECK(a2d_calibration_valid({A2D_CAL_MAX_GAIN,A2D_CAL_MAX_OFFSET}));
    for(const auto values:invalid){
        CHECK(!a2d_calibration_valid(values));CHECK(!a2d_calibration_load(&cal,0,values));
        CHECK(a2d_calibration_get(&cal,0).gain==old.gain&&a2d_calibration_get(&cal,0).offset==old.offset);
    }
    const float points[][4]={
        {-0.001f,0,5,2},{0,0,nextafterf(A2D_CAL_ACTUAL_MAX,INFINITY),2},
        {0,0.23f,5,nextafterf(A2D_CAL_MEASURED_MAX,INFINITY)},
        {0,nextafterf(-A2D_CAL_MEASURED_MAX,-INFINITY),5,2},
        {0,0,2,1},{0,0,4,1},{0,0,2.5f,1},{0,0,3.2f,1},
        {0,1,2.75f,0},{0,0.2501f,2.75f,1.2501f},
        {0,0,0.0014f,0.0005f},{0,0,1e20f,1}};
    for(const auto &p:points){
        A2D_Coefficients result={123,456};
        CHECK(!a2d_calibration_calculate(p[0],p[1],p[2],p[3],&result));
        CHECK(result.gain==123&&result.offset==456);
        CHECK(!a2d_calibration_calibrate(&cal,0,p[0],p[1],p[2],p[3]));
        CHECK(a2d_calibration_get(&cal,0).gain==old.gain&&a2d_calibration_get(&cal,0).offset==old.offset);
    }
    A2D_Coefficients result;
    CHECK(a2d_calibration_calculate(0,0,A2D_CAL_MIN_GAIN,1,&result));
    CHECK(a2d_calibration_calculate(0,0,A2D_CAL_MAX_GAIN,1,&result));
    CHECK(a2d_calibration_calculate(0,A2D_CAL_MAX_OFFSET,2.75f,1+A2D_CAL_MAX_OFFSET,&result));
    CHECK(a2d_calibration_calculate(0,-A2D_CAL_MAX_OFFSET,2.75f,1-A2D_CAL_MAX_OFFSET,&result));
    CHECK(a2d_calibration_calculate(0,0,A2D_CAL_MIN_SPAN*A2D_CAL_DEFAULT_GAIN,A2D_CAL_MIN_SPAN,&result));
    CHECK(!a2d_calibration_calculate(0,0,A2D_CAL_MIN_SPAN*A2D_CAL_DEFAULT_GAIN,nextafterf(A2D_CAL_MIN_SPAN,0),&result));
    CHECK(a2d_calibration_calculate(0,0.23f,5,A2D_CAL_MEASURED_MAX,&result));
    CHECK(a2d_calibration_calibrate(&cal,0,2.75f,1,0,0)); // Reversed endpoint order is valid; negative slope is not.
}
void adc_scaling_and_configuration(){
    FakeI2c bus;A2D_Measurement m={};CHECK(a2d_measurement_begin(&m,&bus.bus));CHECK(bus.resets==1 && defaultBus.transmissions==0);
    for(const auto c:bus.config)CHECK(c==0x18);
    for(uint8_t rate=0;rate<3;++rate)for(uint8_t gain=0;gain<4;++gain){
        CHECK(a2d_measurement_set_rate(&m,0,rate)&&a2d_measurement_set_gain(&m,0,gain));
        const int16_t code=static_cast<int16_t>(1024<<(rate*2));bus.codes[0]=code;
        CHECK(approx(a2d_measurement_read_raw(&m,0),1.024f/(1<<gain)));
        bus.codes[0]=-code;CHECK(approx(a2d_measurement_read_raw(&m,0),-1.024f/(1<<gain)));
    }
    CHECK(a2d_measurement_reset(&m));bus.codes[0]=-32768;CHECK(approx(a2d_measurement_read_raw(&m,0),-2.048f));
    CHECK(!a2d_measurement_set_gain(&m,0,4)&&!a2d_measurement_set_rate(&m,0,3)&&!a2d_measurement_set_mode(&m,0,2));
    CHECK(a2d_measurement_trigger(&m));for(const auto c:bus.config)CHECK(!(c&16));
    CHECK(a2d_measurement_set_gain(&m,0,1));CHECK(!(bus.config[0]&16));
    CHECK(a2d_measurement_set_rate(&m,0,1));CHECK(!(bus.config[0]&16));
}
void adc_failure_and_freshness(){
    FakeI2c bus;A2D_Measurement m={};CHECK(a2d_measurement_begin(&m,&bus.bus));bus.codes[0]=1600;
    const float good=a2d_measurement_read_raw(&m,0);CHECK(good>0.099f);
    for(uint8_t count=0;count<3;++count){bus.responseCount=count;CHECK(isnan(a2d_measurement_read_raw(&m,0)));}
    bus.responseCount=3;bus.wrongConfig=true;CHECK(isnan(a2d_measurement_read_raw(&m,0)));bus.wrongConfig=false;
    CHECK(a2d_measurement_set_gain(&m,0,3));bus.holdNotReady=true;test_clock=0;
    CHECK(isnan(a2d_measurement_read_raw(&m,0)) && test_clock<5);
    bus.holdNotReady=false;bus.codes[0]=12800;CHECK(approx(a2d_measurement_read_raw(&m,0),good));
    CHECK(a2d_measurement_reset(&m));bus.holdNotReady=true;CHECK(isnan(a2d_measurement_read_raw(&m,0)));bus.holdNotReady=false;
    bus.failWrites=true;CHECK(!a2d_measurement_set_gain(&m,0,2));CHECK(isnan(a2d_measurement_read_raw(&m,0)));
    CHECK(!a2d_measurement_trigger(&m));for(uint8_t ch=0;ch<4;++ch)CHECK(isnan(a2d_measurement_read_raw(&m,ch)));
    bus.failWrites=false;CHECK(a2d_measurement_reset(&m));CHECK(isfinite(a2d_measurement_read_raw(&m,0)));
    CHECK(isnan(a2d_measurement_read_raw(&m,255)));
}
void storage_save_boundaries(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore store;a2d_settings_init(&store);uint8_t address=7;
    CHECK(a2d_settings_load(&store,&cal,&address)&&address==1&&erases==1);
    const unsigned oldErases=erases;CHECK(a2d_settings_save_all_calibration(&store,&cal)&&erases==oldErases);
    for(uint8_t ch=0;ch<4;++ch)CHECK(a2d_calibration_calibrate(&cal,ch,0.25f,0.125f,4.375f,1.625f));
    CHECK(a2d_settings_save_all_calibration(&store,&cal)&&erases==oldErases+1); // One page erase for all32 coefficient bytes.
    const float savedGain=a2d_calibration_get(&cal,2).gain;
    CHECK(a2d_calibration_calibrate(&cal,2,0,0,3.0f,1));CHECK(a2d_calibration_calibrate(&cal,1,0,0,3,1));
    CHECK(a2d_settings_save_calibration(&store,&cal,1));CHECK(a2d_settings_save_address(&store,17));
    A2D_SettingsStore reload;a2d_settings_init(&reload);A2D_Calibration loaded;a2d_calibration_init(&loaded);CHECK(a2d_settings_load(&reload,&loaded,&address)&&address==17);
    CHECK(a2d_calibration_get(&loaded,1).gain==3 && a2d_calibration_get(&loaded,2).gain==savedGain);
    CHECK(!a2d_settings_save_address(&reload,255)&&!a2d_settings_save_calibration(&reload,&cal,4));
    CHECK(locked);
}
void storage_power_loss_every_operation(){
    cleanFlash();A2D_Calibration initial;a2d_calibration_init(&initial);A2D_SettingsStore first;a2d_settings_init(&first);uint8_t address;
    CHECK(a2d_settings_load(&first,&initial,&address));uint8_t baseline[2048];memcpy(baseline,flash(),2048);
    for(int cut=0;cut<=31;++cut){
        memcpy(flash(),baseline,2048);failAfter=-1;
        A2D_SettingsStore store;a2d_settings_init(&store);A2D_Calibration cal;a2d_calibration_init(&cal);CHECK(a2d_settings_load(&store,&cal,&address));
        a2d_calibration_calibrate(&cal,0,0,0,2.75f,1);failAfter=cut;const bool saved=a2d_settings_save_all_calibration(&store,&cal);failAfter=-1;
        CHECK(!memcmp(flash(),baseline,1024)); // Previously committed page is never erased/programmed.
        A2D_SettingsStore reboot;a2d_settings_init(&reboot);A2D_Calibration restored;a2d_calibration_init(&restored);CHECK(a2d_settings_load(&reboot,&restored,&address));
        if(cut<31)CHECK(!saved && a2d_calibration_get(&restored,0).gain==a2d_calibration_get(&initial,0).gain);
        else CHECK(saved && a2d_calibration_get(&restored,0).gain==2.75f);
    }
    memcpy(flash(),baseline,2048);A2D_SettingsStore store;a2d_settings_init(&store);A2D_Calibration cal;a2d_calibration_init(&cal);CHECK(a2d_settings_load(&store,&cal,&address));
    a2d_calibration_calibrate(&cal,0,0,0,2.75f,1);corruptCommit=true;CHECK(!a2d_settings_save_all_calibration(&store,&cal));corruptCommit=false;
    A2D_SettingsStore reboot;a2d_settings_init(&reboot);CHECK(a2d_settings_load(&reboot,&cal,&address));CHECK(a2d_calibration_get(&cal,0).gain==a2d_calibration_get(&initial,0).gain);
    failUnlock=true;CHECK(!a2d_settings_save_address(&store,5));failUnlock=false;CHECK(locked);
}
void bootstrap_interruption_fails_closed(){
    for(int cut=0;cut<=31;++cut){
        cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore initial;a2d_settings_init(&initial);uint8_t address=7;
        failAfter=cut;const bool initialized=a2d_settings_load(&initial,&cal,&address);failAfter=-1;
        CHECK(initialized==(cut==31)&&locked);
        A2D_SettingsStore reboot;a2d_settings_init(&reboot);CHECK(a2d_settings_load(&reboot,&cal,&address)&&address==1);
        CHECK(a2d_settings_serial(&reboot)==A2D_UNASSIGNED_SERIAL);
        for(uint8_t i=0;i<4;++i)CHECK(a2d_calibration_get(&cal,i).gain==A2D_CAL_DEFAULT_GAIN&&a2d_calibration_get(&cal,i).offset==0);
        CHECK(a2d_settings_provision_serial(&reboot,3,A2D_HARDWARE_1_0)&&a2d_settings_initialize(&reboot,&cal,&address));
        A2D_SettingsStore again;a2d_settings_init(&again);CHECK(a2d_settings_load(&again,&cal,&address)&&a2d_settings_serial(&again)==3);
    }
}


void repairTestRecordCrc(uint8_t *record){
    uint32_t crc=0xffffffffUL;
    for(unsigned i=0;i<52;++i){crc^=record[i];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?0xedb88320UL:0);}
    crc=~crc;memcpy(record+52,&crc,4);
}
void stored_calibration_range_repair_preserves_metadata(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore store;a2d_settings_init(&store);uint8_t address;
    CHECK(a2d_settings_load(&store,&cal,&address));CHECK(a2d_calibration_calibrate(&cal,1,0,0,2.75f,1));
    CHECK(a2d_settings_save_all_calibration(&store,&cal)&&a2d_settings_save_address(&store,7));
    CHECK(a2d_settings_provision_serial(&store,3,A2D_HARDWARE_1_0));
    uint8_t baseline[2048];memcpy(baseline,flash(),2048);
    // Simulate CRC-valid records saved by an older image, not arbitrary corrupt metadata.
    for(int cut=0;cut<=31;++cut){
        memcpy(flash(),baseline,2048);
        for(unsigned page=0;page<2;++page){float huge=1e20f;memcpy(flash()+1024*page+8,&huge,4);repairTestRecordCrc(flash()+1024*page);}
        failAfter=cut;A2D_SettingsStore reboot;a2d_settings_init(&reboot);A2D_Calibration loaded;a2d_calibration_init(&loaded);
        const bool ok=a2d_settings_load(&reboot,&loaded,&address);failAfter=-1;
        CHECK(ok==(cut>=31));CHECK(address==7);
        CHECK(a2d_calibration_get(&loaded,0).gain==A2D_CAL_DEFAULT_GAIN&&a2d_calibration_get(&loaded,1).gain==2.75f);
        A2D_SettingsStore retry;a2d_settings_init(&retry);A2D_Calibration retried;a2d_calibration_init(&retried);CHECK(a2d_settings_load(&retry,&retried,&address));
        CHECK(address==7&&a2d_calibration_get(&retried,0).gain==A2D_CAL_DEFAULT_GAIN&&a2d_calibration_get(&retried,1).gain==2.75f);
        CHECK(a2d_settings_serial(&retry)==3);
    }
}
void journal_sequence_wrap(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore initial;a2d_settings_init(&initial);uint8_t address;
    CHECK(a2d_settings_load(&initial,&cal,&address));
    const uint32_t sequence=0xffffffffUL;memcpy(flash()+4,&sequence,4);repairTestRecordCrc(flash());
    A2D_SettingsStore before;a2d_settings_init(&before);CHECK(a2d_settings_load(&before,&cal,&address));
    CHECK(a2d_settings_save_address(&before,7)&&before.saved.sequence==0);
    A2D_SettingsStore after;a2d_settings_init(&after);CHECK(a2d_settings_load(&after,&cal,&address)&&address==7);
    CHECK(after.saved.sequence==0);
}
void legacy_counter_word_is_ignored(){
    for(uint32_t word:{0U,1U,65537U,0xffffffffU}){
        cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore initial;a2d_settings_init(&initial);uint8_t address;
        CHECK(a2d_settings_load(&initial,&cal,&address)&&a2d_settings_provision_serial(&initial,3,A2D_HARDWARE_1_0));
        for(unsigned page=0;page<2;++page){uint32_t magic=0x34444341UL;memcpy(flash()+page*1024,&magic,4);memcpy(flash()+page*1024+44,&word,4);repairTestRecordCrc(flash()+page*1024);}
        const unsigned beforeErases=erases;
        A2D_SettingsStore loaded;a2d_settings_init(&loaded);CHECK(a2d_settings_load(&loaded,&cal,&address)&&address==1);
        CHECK(loaded.saved.hardware==A2D_HARDWARE_1_0&&a2d_settings_serial(&loaded)==3&&erases==beforeErases+1);
        CHECK(a2d_settings_save_address(&loaded,32));
        A2D_SettingsStore again;a2d_settings_init(&again);CHECK(a2d_settings_load(&again,&cal,&address)&&address==32&&again.saved.hardware==A2D_HARDWARE_1_0);
    }
}
void storage_corrupt_record_recovery(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore store;a2d_settings_init(&store);uint8_t address;
    CHECK(a2d_settings_load(&store,&cal,&address));a2d_calibration_calibrate(&cal,0,0,0,2.75f,1);CHECK(a2d_settings_save_all_calibration(&store,&cal));
    flash()[1024+8]^=1; // Corrupt newest copy; CRC rejects it and prior copy remains usable.
    A2D_SettingsStore reboot;a2d_settings_init(&reboot);CHECK(a2d_settings_load(&reboot,&cal,&address));CHECK(approx(a2d_calibration_get(&cal,0).gain,2.818181818f));
    flash()[8]^=1; // Both invalid: initialize finite nominal defaults, never load NaN/address255.
    A2D_SettingsStore empty;a2d_settings_init(&empty);CHECK(a2d_settings_load(&empty,&cal,&address)&&address==1);
    for(uint8_t ch=0;ch<4;++ch)CHECK(isfinite(a2d_calibration_get(&cal,ch).gain)&&a2d_calibration_get(&cal,ch).gain!=0);
    CHECK(a2d_settings_serial(&empty)==A2D_UNASSIGNED_SERIAL);
}
void board_reset_and_storage_errors(){
    cleanFlash();FakeI2c bus;A2D_Board board={};CHECK(a2d_board_init(&board,&bus.bus));
    CHECK(!ledOn && rs485Receiving);
    CHECK(a2d_board_calibrate(&board,0,0.25f,0.125f,4.375f,1.625f));const float gain=a2d_board_cal_gain(&board,0),offset=a2d_board_cal_offset(&board,0);
    CHECK(a2d_board_save_all_calibration(&board));a2d_board_set_address(&board,7);CHECK(a2d_board_save_address(&board));
    a2d_board_reset_calibration(&board,0);a2d_board_set_address(&board,1);CHECK(a2d_board_reset(&board));
    CHECK(a2d_board_address(&board)==7 && a2d_board_cal_gain(&board,0)==gain && a2d_board_cal_offset(&board,0)==offset);
    bus.codes[0]=16384;CHECK(approx(a2d_board_measure_voltage(&board,0),(1.024f-offset)*gain));
    CHECK(isnan(a2d_board_measure_voltage(&board,4)));
    CHECK(isnan(a2d_board_measure_voltage(&board,255)));
    bus.responseCount=0;CHECK(isnan(a2d_board_measure_voltage(&board,0)));bus.responseCount=3;
    CHECK(a2d_board_calibrate(&board,0,0,0,3,1));failAfter=0;CHECK(!a2d_board_save_all_calibration(&board));failAfter=-1;
    CHECK(a2d_board_reset(&board) && a2d_board_cal_gain(&board,0)==gain);
    a2d_board_set_rs485_receive(&board,false);CHECK(!rs485Receiving);a2d_board_set_rs485_receive(&board,true);CHECK(rs485Receiving);
}
void persistent_serial_identity(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore store;a2d_settings_init(&store);uint8_t address;
    CHECK(a2d_settings_load(&store,&cal,&address)&&a2d_settings_serial(&store)==A2D_UNASSIGNED_SERIAL);
    CHECK(a2d_settings_provision_serial(&store,3,A2D_HARDWARE_1_0));const unsigned savedErases=erases;
    CHECK(a2d_settings_provision_serial(&store,3,A2D_HARDWARE_1_0)&&erases==savedErases);
    CHECK(a2d_settings_provision_serial(&store,4,0x00020003UL)&&!a2d_settings_identity_locked(&store));
    CHECK(a2d_settings_provision_serial(&store,3,A2D_HARDWARE_1_0)&&a2d_settings_lock_identity(&store));
    CHECK(!a2d_settings_provision_serial(&store,4,A2D_HARDWARE_1_0));
    CHECK(a2d_settings_save_address(&store,7));
    CHECK(a2d_settings_initialize(&store,&cal,&address)&&a2d_settings_serial(&store)==3);
    A2D_SettingsStore again;a2d_settings_init(&again);CHECK(a2d_settings_load(&again,&cal,&address)&&a2d_settings_serial(&again)==3);
    CHECK(a2d_settings_serial(&again)==3);
    FakeI2c bus;A2D_Board board={};CHECK(a2d_board_init(&board,&bus.bus));
    CHECK(!strcmp(a2d_board_serial(&board),"0003"));CHECK(a2d_board_initialize_settings(&board));
    CHECK(!strcmp(a2d_board_serial(&board),"0003")&&!a2d_board_provision_serial(&board,4,A2D_HARDWARE_1_0));
}
void serial_power_loss_and_legacy_migration(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore initial;a2d_settings_init(&initial);uint8_t address;
    CHECK(a2d_settings_load(&initial,&cal,&address));uint8_t baseline[2048];memcpy(baseline,flash(),2048);
    for(int cut=0;cut<=62;++cut){
        memcpy(flash(),baseline,2048);failAfter=-1;
        A2D_SettingsStore store;a2d_settings_init(&store);CHECK(a2d_settings_load(&store,&cal,&address));failAfter=cut;
        const bool committed=a2d_settings_provision_serial(&store,3,A2D_HARDWARE_1_0);failAfter=-1;
        A2D_SettingsStore reboot;a2d_settings_init(&reboot);CHECK(a2d_settings_load(&reboot,&cal,&address));
        CHECK(a2d_settings_serial(&reboot)==3||a2d_settings_serial(&reboot)==A2D_UNASSIGNED_SERIAL);
        if(committed)CHECK(a2d_settings_serial(&reboot)==3);
        CHECK(a2d_settings_provision_serial(&reboot,3,A2D_HARDWARE_1_0));
        for(unsigned page=0;page<2;++page){
            uint8_t mirrored[2048];memcpy(mirrored,flash(),2048);flash()[page*1024+8]^=1;
            A2D_SettingsStore fallback;a2d_settings_init(&fallback);CHECK(a2d_settings_load(&fallback,&cal,&address)&&a2d_settings_serial(&fallback)==3);
            memcpy(flash(),mirrored,2048);
        }
    }
    // Reconstruct a deployed V2.1.x56-byte record with retained coefficients,
    // address and ID high-water mark; the old CRC/commit are at48/52.
    cleanFlash();A2D_SettingsStore old;a2d_settings_init(&old);CHECK(a2d_settings_load(&old,&cal,&address));
    CHECK(a2d_calibration_calibrate(&cal,1,0,0,2.75f,1)&&a2d_settings_save_all_calibration(&old,&cal)&&a2d_settings_save_address(&old,17));

    for(unsigned page=0;page<2;++page){
        uint8_t *record=flash()+page*1024;uint32_t magic=0x32444341UL,crc=0xffffffffUL,commit=0xc0dec0deUL;
        memcpy(record,&magic,4);
        for(unsigned i=0;i<48;++i){crc^=record[i];for(unsigned b=0;b<8;++b)crc=(crc>>1)^((crc&1)?0xedb88320UL:0);}
        crc=~crc;memcpy(record+48,&crc,4);memcpy(record+52,&commit,4);memset(record+56,0xff,4);
    }
    A2D_SettingsStore migrated;a2d_settings_init(&migrated);CHECK(a2d_settings_load(&migrated,&cal,&address));
    CHECK(address==18&&a2d_calibration_get(&cal,1).gain==2.75f&&a2d_settings_serial(&migrated)==A2D_UNASSIGNED_SERIAL);
    CHECK(a2d_settings_provision_serial(&migrated,3,A2D_HARDWARE_1_0));
}
void configuration_readback_all_settings(){
    cleanFlash();FakeI2c bus;A2D_Board board={};CHECK(a2d_board_init(&board,&bus.bus));
    const unsigned initial_erases=erases,initial_programs=programs;
    uint8_t gain=99,rate=99,mode=99;
    CHECK(a2d_board_get_configuration(&board,0,&gain,&rate,&mode)&&gain==1&&rate==15&&mode==1);
    const uint8_t rates[]={240,60,15};
    bus.holdNotReady=true; // A configuration query must not wait for ADC conversion readiness.
    for(uint8_t channel=0;channel<4;++channel)for(uint8_t g=0;g<4;++g)for(uint8_t d=0;d<3;++d)for(uint8_t m=0;m<2;++m){
        CHECK(a2d_board_set_gain(&board,channel,g)&&a2d_board_set_data_rate(&board,channel,d)&&a2d_board_set_mode(&board,channel,m));
        const unsigned writes=bus.transmissions,reads=bus.requests;const auto clock=test_clock;
        CHECK(a2d_board_get_configuration(&board,channel,&gain,&rate,&mode));
        CHECK(gain==(1U<<g)&&rate==rates[d]&&mode==m);
        CHECK(bus.transmissions==writes&&bus.requests==reads+1&&test_clock==clock);
    }
    CHECK(a2d_board_trigger(&board));
    for(uint8_t channel=0;channel<4;++channel)CHECK(a2d_board_get_configuration(&board,channel,&gain,&rate,&mode)&&mode==0);
    CHECK(a2d_board_reset(&board));
    for(uint8_t channel=0;channel<4;++channel)CHECK(a2d_board_get_configuration(&board,channel,&gain,&rate,&mode)&&gain==1&&rate==15&&mode==1);
    CHECK(erases==initial_erases&&programs==initial_programs);
}
void one_based_address_migration_survives_power_loss(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore initial;a2d_settings_init(&initial);uint8_t address;
    CHECK(a2d_settings_load(&initial,&cal,&address)&&address==1);
    CHECK(a2d_calibration_load(&cal,0,{2.75f,0.03125f})&&a2d_settings_save_all_calibration(&initial,&cal));
    CHECK(a2d_settings_provision_serial(&initial,3,A2D_HARDWARE_1_0));
    const uint32_t oldWord=65537;
    for(unsigned page=0;page<2;++page){memcpy(flash()+page*1024+44,&oldWord,4);repairTestRecordCrc(flash()+page*1024);}
    uint8_t baseline[2048];memcpy(baseline,flash(),2048);
    for(uint32_t oldAddress=0;oldAddress<=31;++oldAddress)for(int cut=0;cut<=31;++cut){
        memcpy(flash(),baseline,2048);
        for(unsigned page=0;page<2;++page){
            uint8_t *bytes=flash()+page*1024;uint32_t magic=0x33444341UL;
            memcpy(bytes,&magic,4);memcpy(bytes+40,&oldAddress,4);repairTestRecordCrc(bytes);
        }
        failAfter=cut;A2D_SettingsStore migrating;a2d_settings_init(&migrating);
        const bool migrated=a2d_settings_load(&migrating,&cal,&address);failAfter=-1;
        CHECK(migrated==(cut==31)&&address==oldAddress+1&&locked);
        A2D_SettingsStore retry;a2d_settings_init(&retry);CHECK(a2d_settings_load(&retry,&cal,&address));
        CHECK(address==oldAddress+1&&retry.saved.magic==0x36444341UL&&retry.saved.hardware==A2D_HARDWARE_1_0);
        CHECK(a2d_settings_serial(&retry)==3&&a2d_calibration_get(&cal,0).gain==2.75f&&a2d_calibration_get(&cal,0).offset==0.03125f);
        const unsigned previousErases=erases;
        A2D_SettingsStore again;a2d_settings_init(&again);CHECK(a2d_settings_load(&again,&cal,&address));
        CHECK(address==oldAddress+1&&erases==previousErases); // No repeated address shift or migration write.
        uint8_t converted[2048];memcpy(converted,flash(),2048);
        for(unsigned corruptPage=0;corruptPage<2;++corruptPage){
            memcpy(flash(),converted,2048);flash()[corruptPage*1024+8]^=1;
            A2D_SettingsStore fallback;a2d_settings_init(&fallback);CHECK(a2d_settings_load(&fallback,&cal,&address));
            CHECK(address==oldAddress+1&&a2d_settings_serial(&fallback)==3);
            CHECK(a2d_calibration_get(&cal,0).gain==2.75f&&a2d_calibration_get(&cal,0).offset==0.03125f);
            CHECK(fallback.saved.hardware==A2D_HARDWARE_1_0);
        }
    }
    // The old zero counter is replaced by explicit hardware 1.0 after migration.
    memcpy(flash(),baseline,2048);
    for(unsigned page=0;page<2;++page){
        uint8_t *bytes=flash()+page*1024;uint32_t magic=0x33444341UL,zero=0;
        memcpy(bytes,&magic,4);memcpy(bytes+40,&zero,4);memcpy(bytes+44,&zero,4);repairTestRecordCrc(bytes);
    }
    A2D_SettingsStore disabled;a2d_settings_init(&disabled);CHECK(a2d_settings_load(&disabled,&cal,&address)&&address==1);
    CHECK(disabled.saved.hardware==A2D_HARDWARE_1_0&&a2d_settings_serial(&disabled)==3);
    // New-format0/33 addresses are invalid, not candidates for another shift.
    for(uint32_t invalid:{0U,33U}){
        memcpy(flash(),baseline,2048);
        for(unsigned page=0;page<2;++page){memcpy(flash()+page*1024+40,&invalid,4);repairTestRecordCrc(flash()+page*1024);}
        A2D_SettingsStore rejected;a2d_settings_init(&rejected);CHECK(a2d_settings_load(&rejected,&cal,&address)&&address==1);
        CHECK(a2d_settings_serial(&rejected)==A2D_UNASSIGNED_SERIAL);
    }
    cleanFlash();A2D_SettingsStore bounds;a2d_settings_init(&bounds);CHECK(a2d_settings_load(&bounds,&cal,&address));
    CHECK(!a2d_settings_save_address(&bounds,0)&&!a2d_settings_save_address(&bounds,33));
    CHECK(a2d_settings_save_address(&bounds,32));
}
void configuration_readback_errors_do_not_publish(){
    FakeI2c bus;A2D_Measurement measurement={};CHECK(a2d_measurement_begin(&measurement,&bus.bus));
    uint8_t value=123;
    CHECK(!a2d_measurement_get_configuration(&measurement,4,&value)&&value==123);
    CHECK(!a2d_measurement_get_configuration(&measurement,255,&value)&&value==123);
    for(uint8_t count=0;count<3;++count){bus.responseCount=count;CHECK(!a2d_measurement_get_configuration(&measurement,0,&value)&&value==123);}
    bus.responseCount=3;bus.wrongConfig=true;CHECK(!a2d_measurement_get_configuration(&measurement,0,&value)&&value==123);bus.wrongConfig=false;
    bus.failWrites=true;CHECK(!a2d_measurement_set_gain(&measurement,0,1));const unsigned reads=bus.requests;
    CHECK(!a2d_measurement_get_configuration(&measurement,0,&value)&&value==123&&bus.requests==reads);
    bus.failWrites=false;CHECK(a2d_measurement_set_gain(&measurement,0,1));
    CHECK(a2d_measurement_get_configuration(&measurement,0,&value)&&value==0x19);
    value=123;measurement.config[0]=bus.config[0]=0x1c;
    CHECK(!a2d_measurement_get_configuration(&measurement,0,&value)&&value==123); // Reserved resolution must not index the public rate table.
}
void parallel_adc_group_readiness_and_budget(){
    FakeI2c bus;A2D_Measurement m={};CHECK(a2d_measurement_begin(&m,&bus.bus));
    for(uint8_t i=0;i<4;++i)CHECK(a2d_measurement_set_mode(&m,i,0));
    float pending[4]={99,99,99,99};const unsigned beforeTriggerReads=bus.requests;
    CHECK(!a2d_measurement_read_group(&m,15,pending)&&bus.requests==beforeTriggerReads);
    CHECK(a2d_measurement_trigger(&m)&&bus.triggers==1);
    const unsigned writes=bus.transmissions;
    test_clock=0;for(unsigned i=0;i<4;++i){bus.ready_at[i]=80;bus.codes[i]=static_cast<int16_t>(1000*(i+1));}
    float values[4]={99,99,99,99};
    CHECK(!a2d_measurement_read_group(&m,15,values)&&test_clock<10);
    for(auto v:values)CHECK(v==99);
    test_clock=90;CHECK(a2d_measurement_read_group(&m,15,values));
    CHECK(test_clock<105&&bus.transmissions==writes&&bus.triggers==1);
    for(unsigned i=0;i<4;++i)CHECK(values[i]>0&&values[i]<1);
    bus.holdNotReady=true;CHECK(a2d_measurement_read_group(&m,15,values));
    CHECK(a2d_measurement_trigger(&m));for(auto &at:bus.ready_at)at=0;test_clock=0;
    for(auto &v:values)v=99;
    CHECK(!a2d_measurement_read_group(&m,15,values)&&test_clock<5);
    for(auto v:values)CHECK(v==99);
    bus.holdNotReady=false;bus.wrongConfig=true;const auto requests=bus.requests;
    CHECK(!a2d_measurement_read_group(&m,15,values)&&bus.requests==requests+1);
    for(auto v:values)CHECK(v==99);
    CHECK(!a2d_measurement_read_group(&m,0,values)&&!a2d_measurement_read_group(&m,16,values));
}
void configuration_reads_preserve_completed_samples(){
    FakeI2c bus;A2D_Measurement m={};CHECK(a2d_measurement_begin(&m,&bus.bus));
    bus.codes[0]=1600;uint8_t config=0;
    CHECK(a2d_measurement_get_configuration(&m,0,&config));
    bus.holdNotReady=true;
    CHECK(approx(a2d_measurement_read_raw(&m,0),0.1f));
    bus.holdNotReady=false;CHECK(a2d_measurement_set_mode(&m,0,0));
    CHECK(a2d_measurement_get_configuration(&m,0,&config));
    CHECK(isnan(a2d_measurement_read_raw(&m,0))); // Incidental conversion stays hidden.
    CHECK(a2d_measurement_trigger(&m));bus.codes[0]=3200;
    CHECK(a2d_measurement_get_configuration(&m,0,&config));
    bus.holdNotReady=true;
    CHECK(approx(a2d_measurement_read_raw(&m,0),0.2f));
    CHECK(a2d_measurement_set_gain(&m,0,1));
    CHECK(isnan(a2d_measurement_read_raw(&m,0))); // Configuration invalidates the shot.
}
void hardware_identity_lock_and_power_loss(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore initial;a2d_settings_init(&initial);uint8_t address;
    CHECK(a2d_settings_load(&initial,&cal,&address)&&a2d_settings_hardware(&initial)==A2D_UNASSIGNED_HARDWARE);
    CHECK(a2d_calibration_calibrate(&cal,0,0,0.03125f,2.75f,1.03125f));
    CHECK(a2d_settings_save_all_calibration(&initial,&cal)&&a2d_settings_save_address(&initial,17));
    const unsigned beforeInvalid=erases;
    for(uint32_t serial:{A2D_SERIAL_DATED_FLAG|2649000UL,A2D_SERIAL_DATED_FLAG|2553001UL,2649001UL,0xffffffffUL})
        CHECK(!a2d_settings_provision_serial(&initial,serial,A2D_HARDWARE_1_0));
    CHECK(erases==beforeInvalid&&a2d_settings_serial(&initial)==A2D_UNASSIGNED_SERIAL);
    uint8_t baseline[2048];memcpy(baseline,flash(),2048);
    const uint32_t revision=0x00020003UL;
    for(uint32_t serial:{3UL,A2D_SERIAL_DATED_FLAG|2649001UL,A2D_SERIAL_DATED_FLAG|1001UL})
    for(int cut=0;cut<=62;++cut){
        memcpy(flash(),baseline,2048);A2D_SettingsStore store;a2d_settings_init(&store);CHECK(a2d_settings_load(&store,&cal,&address));
        failAfter=cut;const bool saved=a2d_settings_provision_serial(&store,serial,revision);failAfter=-1;
        A2D_SettingsStore reboot;a2d_settings_init(&reboot);CHECK(a2d_settings_load(&reboot,&cal,&address));
        CHECK(address==17&&a2d_calibration_get(&cal,0).gain==2.75f&&a2d_calibration_get(&cal,0).offset==0.03125f);
        CHECK((a2d_settings_serial(&reboot)==A2D_UNASSIGNED_SERIAL&&a2d_settings_hardware(&reboot)==0)||
              (a2d_settings_serial(&reboot)==serial&&a2d_settings_hardware(&reboot)==revision));
        if(saved)CHECK(a2d_settings_serial(&reboot)==serial&&a2d_settings_hardware(&reboot)==revision);
        CHECK(a2d_settings_provision_serial(&reboot,serial,revision));
        const unsigned before=erases;
        CHECK(a2d_settings_provision_serial(&reboot,serial,revision)&&erases==before);
        CHECK(!a2d_settings_identity_locked(&reboot)&&a2d_settings_lock_identity(&reboot));
        CHECK(a2d_settings_identity_locked(&reboot));
        CHECK(!a2d_settings_provision_serial(&reboot,serial,A2D_HARDWARE_1_0)&&!a2d_settings_provision_serial(&reboot,serial+1,revision));
        CHECK(a2d_settings_initialize(&reboot,&cal,&address)&&a2d_settings_hardware(&reboot)==revision);
        A2D_SettingsStore again;a2d_settings_init(&again);CHECK(a2d_settings_load(&again,&cal,&address)&&a2d_settings_hardware(&again)==revision);
        A2D_Board board={};board.storage=again;
        const char *expected=serial==3?"0003":serial==(A2D_SERIAL_DATED_FLAG|1001UL)?"0001001":"2649001";
        CHECK(!strcmp(a2d_board_serial(&board),expected));
    }
}
void manufacturing_lock_survives_power_loss_and_resets(){
    cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore store;a2d_settings_init(&store);uint8_t address;
    CHECK(a2d_settings_load(&store,&cal,&address)&&!a2d_settings_identity_locked(&store));
    CHECK(!a2d_settings_lock_identity(&store));
    const uint32_t serial=A2D_SERIAL_DATED_FLAG|2649001UL, revision=0x00020003UL;
    CHECK(a2d_calibration_load(&cal,0,{2.75f,0.03125f})&&a2d_settings_save_all_calibration(&store,&cal));
    CHECK(a2d_settings_save_address(&store,17)&&a2d_settings_provision_serial(&store,serial,revision));
    uint8_t baseline[2048];memcpy(baseline,flash(),2048);
    for(int cut=0;cut<=62;++cut){
        memcpy(flash(),baseline,2048);A2D_SettingsStore initial;a2d_settings_init(&initial);CHECK(a2d_settings_load(&initial,&cal,&address));
        failAfter=cut;const bool completed=a2d_settings_lock_identity(&initial);failAfter=-1;
        A2D_SettingsStore reboot;a2d_settings_init(&reboot);CHECK(a2d_settings_load(&reboot,&cal,&address));
        CHECK(a2d_settings_serial(&reboot)==serial&&a2d_settings_hardware(&reboot)==revision&&address==17);
        CHECK(a2d_calibration_get(&cal,0).gain==2.75f&&a2d_calibration_get(&cal,0).offset==0.03125f);
        if(completed)CHECK(a2d_settings_identity_locked(&reboot));
        if(a2d_settings_identity_locked(&reboot))CHECK(!a2d_settings_provision_serial(&reboot,serial,revision));
        CHECK(a2d_settings_lock_identity(&reboot)&&a2d_settings_identity_locked(&reboot));
        const auto before=erases;CHECK(a2d_settings_lock_identity(&reboot)&&erases==before);
        CHECK(!a2d_settings_provision_serial(&reboot,serial+1,revision)&&!a2d_settings_provision_serial(&reboot,serial,revision+1));
        for(unsigned page=0;page<2;++page){
            uint8_t mirrored[2048];memcpy(mirrored,flash(),2048);flash()[page*1024+8]^=1;
            A2D_SettingsStore fallback;a2d_settings_init(&fallback);CHECK(a2d_settings_load(&fallback,&cal,&address));
            CHECK(a2d_settings_identity_locked(&fallback)&&a2d_settings_serial(&fallback)==serial);
            memcpy(flash(),mirrored,2048);
        }
        CHECK(a2d_settings_save_address(&reboot,7)&&a2d_settings_save_all_calibration(&reboot,&cal));
        CHECK(a2d_settings_initialize(&reboot,&cal,&address)&&a2d_settings_identity_locked(&reboot));
        A2D_SettingsStore again;a2d_settings_init(&again);CHECK(a2d_settings_load(&again,&cal,&address)&&a2d_settings_identity_locked(&again));
    }
}
void legacy_identity_migrates_locked(){
    for(uint32_t serial:{3UL,A2D_SERIAL_DATED_FLAG|2649001UL,0xffffffffUL}){
        cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore initial;a2d_settings_init(&initial);uint8_t address;
        CHECK(a2d_settings_load(&initial,&cal,&address));
        CHECK(a2d_calibration_load(&cal,0,{2.75f,0.03125f})&&a2d_settings_save_all_calibration(&initial,&cal));
        if(serial!=A2D_UNASSIGNED_SERIAL)CHECK(a2d_settings_provision_serial(&initial,serial,0x00020003UL));
        CHECK(a2d_settings_save_address(&initial,17));
        for(unsigned page=0;page<2;++page){uint32_t magic=0x35444341UL;memcpy(flash()+page*1024,&magic,4);repairTestRecordCrc(flash()+page*1024);}
        uint8_t baseline[2048];memcpy(baseline,flash(),2048);
        for(int cut=0;cut<=31;++cut){
            memcpy(flash(),baseline,2048);failAfter=cut;A2D_SettingsStore migrating;a2d_settings_init(&migrating);
            const bool complete=a2d_settings_load(&migrating,&cal,&address);failAfter=-1;CHECK(complete==(cut==31));
            A2D_SettingsStore again;a2d_settings_init(&again);CHECK(a2d_settings_load(&again,&cal,&address));
            CHECK(a2d_settings_identity_locked(&again)==(serial!=A2D_UNASSIGNED_SERIAL));
            CHECK(a2d_settings_serial(&again)==serial&&address==17&&a2d_calibration_get(&cal,0).gain==2.75f);
            CHECK(a2d_settings_hardware(&again)==(serial==A2D_UNASSIGNED_SERIAL?0:0x00020003UL));
        }
    }
}

#ifdef A2D_IDENTITY_MIGRATION_SERVICE
#include "service/identity_migration/service.h"
void service_identity_migration_is_locked_and_power_safe(){
    for(unsigned scenario=0;scenario<4;++scenario){
        const unsigned unit=scenario&1;
        cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore original;a2d_settings_init(&original);uint8_t address;
        const uint32_t previous=unit?3:1, next=A2D_SERIAL_DATED_FLAG|(unit?2650002UL:2650001UL);
        const uint32_t sum=unit?0x4977386dUL:0x4976386eUL, hardware=0x00020003UL;
        CHECK(a2d_settings_load(&original,&cal,&address));
        CHECK(a2d_calibration_load(&cal,0,{2.752341f,0.03125321f})&&a2d_calibration_load(&cal,3,{2.812345f,-0.02345678f}));
        CHECK(a2d_settings_save_all_calibration(&original,&cal)&&a2d_settings_save_address(&original,17));
        CHECK(a2d_settings_provision_serial(&original,previous,hardware)&&a2d_settings_lock_identity(&original));
        if(scenario>=2){
            uint8_t *other=flash()+(1-original.active)*1024;const uint32_t magic=0x35444341UL;
            memcpy(other,&magic,4);memcpy(other+48,&previous,4);repairTestRecordCrc(other);
        }
        uint8_t baseline[2048];memcpy(baseline,flash(),2048);const auto expected=original.saved;
        for(int cut=0;cut<=62;++cut){
            memcpy(flash(),baseline,2048);A2D_SettingsStore store;a2d_settings_init(&store);CHECK(a2d_settings_load(&store,&cal,&address));
            failAfter=cut;const bool complete=a2d_identity_service_migrate(&store,sum,0x3659);failAfter=-1;
            CHECK(complete==(cut==62));
            A2D_SettingsStore reboot;a2d_settings_init(&reboot);CHECK(a2d_settings_load(&reboot,&cal,&address));
            CHECK(a2d_settings_identity_locked(&reboot)&&address==17&&a2d_settings_hardware(&reboot)==hardware);
            CHECK(!memcmp(expected.calibration,reboot.saved.calibration,sizeof(expected.calibration)));
            CHECK(a2d_settings_serial(&reboot)==previous||a2d_settings_serial(&reboot)==next);
            CHECK(a2d_identity_service_migrate(&reboot,sum,0x3659)&&a2d_settings_serial(&reboot)==next);
            const auto before=erases;CHECK(a2d_identity_service_migrate(&reboot,sum,0x3659)&&erases==before);
            CHECK(!a2d_settings_provision_serial(&reboot,next,hardware));
            for(unsigned page=0;page<2;++page){
                A2D_SettingsRecord mirrored;memcpy(&mirrored,flash()+page*1024,sizeof(mirrored));
                CHECK(mirrored.serial==(next|A2D_IDENTITY_PROGRAMMED)&&mirrored.hardware==hardware&&mirrored.address==17);
                CHECK(!memcmp(mirrored.calibration,expected.calibration,sizeof(expected.calibration)));
                uint8_t both[2048];memcpy(both,flash(),2048);flash()[page*1024+8]^=1;
                A2D_SettingsStore fallback;a2d_settings_init(&fallback);CHECK(a2d_settings_load(&fallback,&cal,&address));
                CHECK(a2d_settings_serial(&fallback)==next&&a2d_settings_identity_locked(&fallback));memcpy(flash(),both,2048);
            }
        }
    }
}
void service_identity_allowlist_rejects_other_boards(){
    for(uint32_t serial:{1UL,3UL,4UL,A2D_SERIAL_DATED_FLAG|2650003UL}){
        cleanFlash();A2D_Calibration cal;a2d_calibration_init(&cal);A2D_SettingsStore store;a2d_settings_init(&store);uint8_t address;
        CHECK(a2d_settings_load(&store,&cal,&address));
        const unsigned blank=erases;CHECK(!a2d_identity_service_migrate(&store,0x4976386e,0x3659)&&erases==blank);
        CHECK(a2d_settings_provision_serial(&store,serial,A2D_HARDWARE_1_0));
        const unsigned unlocked=erases;CHECK(!a2d_identity_service_migrate(&store,0x4976386e,0x3659)&&erases==unlocked);
        CHECK(a2d_settings_lock_identity(&store));const unsigned before=erases;
        CHECK(!a2d_identity_service_migrate(&store,0,0x3659)&&!a2d_identity_service_migrate(&store,0x4976386e,0));
        if(serial!=1)CHECK(!a2d_identity_service_migrate(&store,0x4976386e,0x3659));
        if(serial!=3)CHECK(!a2d_identity_service_migrate(&store,0x4977386d,0x3659));
        CHECK(erases==before&&a2d_settings_serial(&store)==serial&&a2d_settings_identity_locked(&store));
    }
}
#endif

int main(){
    CHECK(VirtualAlloc(reinterpret_cast<void *>(0x08000000),65536,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE)==reinterpret_cast<void *>(0x08000000));
    const struct{const char *name;void(*run)();} tests[]={
#ifdef A2D_IDENTITY_MIGRATION_SERVICE
        {"service identity migration power loss, exact coefficients and locked mirrors",service_identity_migration_is_locked_and_power_safe},
        {"service identity allowlist rejects unknown UID, wrong serial and unlocked units",service_identity_allowlist_rejects_other_boards},
#endif
        {"manufacturing lock power loss and reset preservation",manufacturing_lock_survives_power_loss_and_resets},
        {"legacy identities migrate locked, blank stays unlocked",legacy_identity_migrates_locked},
        {"hardware identity lock and interrupted provisioning",hardware_identity_lock_and_power_loss},
        {"configuration reads retain completed ADC samples",configuration_reads_preserve_completed_samples},
        {"nonblocking ADC groups, trigger separation and atomic output",parallel_adc_group_readiness_and_budget},
        {"one-based address migration and interrupted flash",one_based_address_migration_survives_power_loss},
        {"configuration readback all settings",configuration_readback_all_settings},
        {"configuration readback failure publication",configuration_readback_errors_do_not_publish},
        {"calibration math",calibration_math},{"calibration input and coefficient ranges",calibration_ranges},
        {"stored calibration range repair preserves metadata",stored_calibration_range_repair_preserves_metadata},
        {"ADC scaling and trigger shadows",adc_scaling_and_configuration},
        {"ADC failure and freshness",adc_failure_and_freshness},{"settings batching and save boundaries",storage_save_boundaries},
        {"interrupted first initialization and serial recovery",bootstrap_interruption_fails_closed},
        {"power loss at every flash operation",storage_power_loss_every_operation},{"corrupt-record recovery",storage_corrupt_record_recovery},{"journal sequence wrap",journal_sequence_wrap},{"legacy counter word ignored",legacy_counter_word_is_ignored},
        {"board persistence and error propagation",board_reset_and_storage_errors},
        {"persistent serial identity",persistent_serial_identity},{"serial power loss and legacy migration",serial_power_loss_and_legacy_migration}};
    for(const auto &t:tests){try{t.run();}catch(const std::exception &e){std::cerr<<"FAIL "<<t.name<<": "<<e.what()<<'\n';return 1;}std::cout<<"PASS "<<t.name<<'\n';}
}
