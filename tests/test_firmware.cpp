#include <iostream>
#include <cstdio>
#include <stdexcept>
#include "fakes/Arduino.h"
unsigned long test_clock=0; Stream Serial; TwoWire Wire;
uint32_t test_usb_session=0;unsigned boot_requests=0;
extern "C" uint32_t A2D_millis(){return test_clock++;}
extern "C" void A2D_delay(uint32_t ms){test_clock+=ms;}
extern "C" uint32_t A2D_irq_lock(){return 0;}
extern "C" void A2D_irq_unlock(uint32_t){}
extern "C" uint32_t A2D_usb_irq_lock(){return 0;}
extern "C" void A2D_usb_irq_unlock(uint32_t){}
extern "C" uint32_t A2D_usb_session_generation(){return test_usb_session;}
extern "C" bool A2D_usb_session_open(){return Serial.connected;}
extern "C" void A2D_request_usb_bootloader_reset(){++boot_requests;}
#include "A2D_Application.h"
#include "A2D_Serial.h"
HardwareSerial Serial3(11,10);
A2D_Board g_a2d_adc;
A2D_Transport g_transport;
void setup(){a2d_board_init(&g_a2d_adc,nullptr);}
void loop(){a2d_application_poll(&g_transport);}
#define CHECK(c) do{if(!(c))throw std::runtime_error(std::string(#c)+" at line "+std::to_string(__LINE__)+"; RS output="+Serial3.output);}while(0)
const std::string identity="A2D Electronics,4CH Isolated ADC,0002,FW:V5.7.0 HW:1.0\r\n";
void acknowledgeSetters();
void reset_test(){
    Serial.clear();Serial3.clear();test_usb_session=0;test_clock=0;boot_requests=0;a2d_fake_board_defaults(&g_a2d_adc);
    a2d_transport_init(&g_transport,&Serial.port,&Serial3.port,&g_a2d_adc);test_clock=501;a2d_transport_service_recovery(&g_transport);g_transport.needs_resync=false;test_clock=0;setup();acknowledgeSetters();
}
void settle_bus(){
    if(!g_transport.recovering)return;
    if(static_cast<uint32_t>(test_clock-g_transport.started)<501)test_clock+=501-static_cast<uint32_t>(test_clock-g_transport.started);
    a2d_transport_service_recovery(&g_transport);test_clock+=101;a2d_transport_service_recovery(&g_transport);
}
void usb(const std::string &text){
    if(!Serial3.endlessly_readable)settle_bus();
    Serial.input+=text;
    for(unsigned i=0;(Serial.available()||a2d_transport_has_buffered_input(&g_transport,A2D_SOURCE_USB)||g_transport.waiting||g_transport.usb_pending_size)&&i<3000;++i)loop();
    CHECK(!Serial.available()&&!a2d_transport_has_buffered_input(&g_transport,A2D_SOURCE_USB)&&!g_transport.waiting&&!g_transport.usb_pending_size);
}
std::string pendingUsbReply(){return std::string(reinterpret_cast<const char *>(g_transport.usb_pending),g_transport.usb_pending_size);}
void rs485(const std::string &text){
    Serial3.input+=text;
    for(unsigned i=0;(Serial3.available()||a2d_transport_has_buffered_input(&g_transport,A2D_SOURCE_RS485))&&i<100;++i)loop();
    CHECK(!Serial3.available());
}
std::string lastHeader(){
    CHECK(!Serial3.write_requests.empty());
    const auto &frame=Serial3.write_requests.back();const auto end=frame.find(' ');
    CHECK(end!=std::string::npos);return frame.substr(0,end+1);
}
void respondWith(const std::string &value){
    Serial3.on_flush=[value]{
        const auto &request=Serial3.write_requests.back();
        if(request.empty()||request[0]==0)return;
        Serial3.input=lastHeader()+"OK"+(request.find('?')==std::string::npos?std::string("\r\n"):" "+value);
    };
}
void acknowledgeSetters(){
    Serial3.on_flush=[]{
        const auto &request=Serial3.write_requests.back();
        if(!request.empty()&&request[0]!=0&&request[0]!='0'&&request.find('?')==std::string::npos)Serial3.input=lastHeader()+"OK\r\n";
    };
}
std::string withoutId(){return Serial3.output;}
void identity_and_measurement(){usb("*IDN?\r\nMEAS:VOLT? 1\n");CHECK(Serial.output==identity+"1.000000\r\n");}
void partial_usb_services_rs485(){usb("INSTR:LED 1");rs485("1 MEAS:VOLT? 1\n");CHECK(Serial3.output=="1 OK 1.000000\r\n");CHECK(!g_a2d_adc.led);usb("\n");CHECK(g_a2d_adc.led);}
void line_boundaries_and_recovery(){
    usb(std::string(200,'X')+"\n*IDN?\n");CHECK(Serial.output==""+identity);
    Serial.output.clear();usb(std::string(199,'X')+"\n");CHECK(Serial.output=="");
    Serial.output.clear();usb(std::string("INSTR:LED 1\0junk\n",17));CHECK(!g_a2d_adc.led&&Serial.output=="");
}
void invalid_arguments_do_not_mutate(){
    for(const char *line:{"INSTR:LED","INSTR:LED -1","INSTR:LED 256","INSTR:LED 1 extra","MEAS:VOLT","MEAS:VOLT? -1","MEAS:VOLT? 129","INSTR:GAIN 3,0","INSTR:DR 256,0","INSTR:MODE 2,0","INSTR:RS485:SET 33","CAL:VOLT 1,0,nan,5,1","CAL:VOLT 1,0,inf,5,1","CAL:VOLT 1,0,1,5,1"}){
        Serial.output.clear();usb(std::string(line)+"\n");CHECK(Serial.output=="");CHECK(!g_a2d_adc.led&&g_a2d_adc.address==1&&g_a2d_adc.calibration_calls==0);
    }
}
void all_channel_configuration(){usb("INSTR:GAIN 4,0\nINSTR:DR 15,0\nINSTR:MODE 1,0\n");for(unsigned i=0;i<4;++i)CHECK(g_a2d_adc.gains[i]==2&&g_a2d_adc.rates[i]==2&&g_a2d_adc.modes[i]==1);CHECK(Serial.output.empty());}
void forwarded_queries_and_writes(){
    respondWith("3.141500\r\n");usb("MEAS:VOLT? 5\n");CHECK(withoutId()=="2 MEAS:VOLT? 1\r\n"&&Serial.output=="3.141500\r\n"&&g_a2d_adc.receive);
    Serial3.clear();acknowledgeSetters();Serial.output.clear();usb("INSTR:GAIN 4,9\n");CHECK(withoutId()=="3 INSTR:GAIN 4,1\r\n"&&Serial.output.empty());
    Serial3.clear();acknowledgeSetters();usb("CAL:VOLT 5,0.1,0.05,4.9,1.75\n");CHECK(withoutId()=="2 CAL:VOLT 1,0.1,0.05,4.9,1.75\r\n");
}
void missing_or_unterminated_peer(){
    usb("MEAS:VOLT? 5\n");CHECK(Serial.output=="");CHECK(test_clock>=400&&test_clock<415);
    Serial.output.clear();respondWith("3.141500");usb("MEAS:VOLT? 5\n");CHECK(Serial.output=="");
    usb("*IDN?\n");CHECK(Serial.output.find(identity)!=std::string::npos);
}
void oversized_untrusted_peer_is_discarded(){respondWith(std::string(200,'1')+"\n");usb("MEAS:VOLT? 5\n");CHECK(Serial.output=="");}
void timeout_wrap(){test_clock=0xfffffff0UL;usb("MEAS:VOLT? 5\n");CHECK(Serial.output==""&&static_cast<uint32_t>(test_clock)<1100);}
void addressed_peer_and_foreign_silence(){
    g_a2d_adc.address=2;rs485("2 MEAS:VOLT? 1\n");CHECK(Serial3.output=="2 OK 1.000000\r\n"&&Serial.output.empty());
    Serial3.output.clear();rs485("3 INSTR:LED 1\n");CHECK(!g_a2d_adc.led&&Serial3.output.empty());
    rs485("2 MEAS:VOLT? 9\n");CHECK(Serial3.output=="2 ERR -222,\"Data out of range\"\r\n");
}
void last_channel_and_identity(){g_a2d_adc.address=32;rs485("32 MEAS:VOLT? 4\n32 *IDN?\n");CHECK(Serial3.output=="32 OK 4.000000\r\n32 OK "+identity);}
void malformed_envelopes_stay_silent(){
    for(const char *frame:{"0 *IDN?\n","33 *IDN?\n","-1 *IDN?\n","1\n","garbage\n"})rs485(frame);
    rs485(std::string(200,'X')+"\n");CHECK(Serial3.output.empty()&&Serial.output.empty());
    rs485("1 123 BAD\n");CHECK(Serial3.output=="1 ERR -113,\"Undefined header\"\r\n");
}
void forwarding_boundaries(){
    for(const auto &test:{std::make_pair(5,196),std::make_pair(33,197),std::make_pair(37,196),std::make_pair(41,196),std::make_pair(128,197)}){
        Serial.clear();Serial3.clear();a2d_transport_reset(&g_transport);settle_bus();g_transport.needs_resync=false;
        const std::string command="MEAS:VOLT? "+std::to_string(test.first);
        const std::string line=command+std::string(test.second-command.size(),' ');
        respondWith("1.234500\r\n");usb(line+"\n");CHECK(Serial.output=="1.234500\r\n"&&Serial3.output.size()<=200);
        Serial.clear();Serial3.clear();usb(line+" \n");CHECK(Serial.output==""&&Serial3.output.empty());
    }
}
void calibration_overflow_before_routing(){for(const char *ch:{"1","5"}){Serial.output.clear();usb(std::string("CAL:VOLT ")+ch+",0,0,1e30,1e-30\n");CHECK(Serial.output==""&&Serial3.output.empty()&&g_a2d_adc.calibration_calls==0);}}
void nonblocking_and_ordered_forwarding(){
    Serial.input="MEAS:VOLT? 5\n*IDN?\n";loop();CHECK(g_transport.waiting&&test_clock<10&&Serial.output.empty());
    const auto header=lastHeader();for(unsigned i=0;i<10;++i)loop();CHECK(g_transport.waiting);
    Serial3.input=header+"OK 2.000000\r\n";loop();CHECK(Serial.output=="2.000000\r\n"&&!g_transport.waiting);loop();CHECK(Serial.output=="2.000000\r\n"+identity);
}
void stale_wrong_address_and_wrong_id_rejected(){
    Serial.input="MEAS:VOLT? 5\n";loop();CHECK(g_transport.waiting);
    Serial3.input="3 OK 1.234500\n2 OK\n2 BAD 3.000000\n";loop();loop();loop();
    CHECK(g_transport.waiting&&Serial.output.empty());
    Serial3.input="2 OK 4.000000\n";loop();CHECK(!g_transport.waiting&&Serial.output=="4.000000\r\n");
    Serial.output.clear();Serial3.output.clear();Serial.input="MEAS:VOLT? 5\n";loop();
    test_clock+=400;loop();CHECK(!g_transport.waiting&&g_transport.recovering);
    Serial3.input="2 OK 99.000000\n";loop();CHECK(Serial.output.empty()&&Serial3.input.empty());
    Serial.input="MEAS:VOLT? 5\n";loop();CHECK(!g_transport.waiting);
    CHECK(a2d_scpi_errors_pop(&g_transport.errors)==1101&&a2d_scpi_errors_pop(&g_transport.errors)==1103);
    settle_bus();Serial3.output.clear();respondWith("5.000000\r\n");usb("MEAS:VOLT? 5\n");
    CHECK(Serial.output=="5.000000\r\n");
}
void stale_reply_from_previous_boot_is_rejected(){
    Serial.input="MEAS:VOLT? 5\n";loop();CHECK(g_transport.waiting);
    a2d_transport_init(&g_transport,&Serial.port,&Serial3.port,&g_a2d_adc);
    Serial3.input="2 OK 99.000000\n";loop();CHECK(Serial3.input.empty()&&Serial.output.empty()&&g_transport.recovering);
    settle_bus();respondWith("2.345600\r\n");usb("MEAS:VOLT? 5\n");
    CHECK(Serial.output=="2.345600\r\n");
    CHECK(Serial3.output.find(std::string("\0\n",2))!=std::string::npos);
}
void remaining_commands_and_point_order(){
    usb("MEAS:VOLT? 0\nMEAS:VOLT:ADC? 0\nCAL? 0\n");
    CHECK(Serial.output=="1.000000,2.000000,3.000000,4.000000\r\n0.100000,0.200000,0.300000,0.400000\r\n0.00000,1.00000,0.00000,1.00000,0.00000,1.00000,0.00000,1.00000\r\n");
    Serial.output.clear();usb("*CLS\n*TRG\n*RST\nCAL:RESET 2\nCAL:SAVE 3\nCAL:VOLT 4,0.25,0.125,4.375,1.625\nINSTR:RS485:SET 7\nINSTR:RS485:SAVE\nINSTR:RS485?\n");
    CHECK(Serial.output=="7\r\n"&&g_a2d_adc.trigger_calls==1&&g_a2d_adc.reset_calls==1);
    CHECK(g_a2d_adc.reset_mask==2&&g_a2d_adc.save_mask==4&&g_a2d_adc.calibration_channel==3&&g_a2d_adc.address_saves==1);
    CHECK(g_a2d_adc.calibration_points[0]==0.25f&&g_a2d_adc.calibration_points[1]==0.125f&&g_a2d_adc.calibration_points[2]==4.375f&&g_a2d_adc.calibration_points[3]==1.625f);
}
void owned_request_and_rs485_groups(){
    char input[]="CAL:VOLT 4,0.25,0.125,4.375,1.625";A2D_Request r={};
    CHECK(a2d_parse(input,A2D_SOURCE_USB,1,&r)==A2D_PARSE_READY);input[0]='X';
    CHECK(!strcmp(r.payload,"CAL:VOLT 4,0.25,0.125,4.375,1.625")&&r.points[0]==0.25f&&r.points[3]==1.625f);
    rs485("1 MEAS:VOLT? 0\n1 CAL? 0\n1 CAL:RESET 0\n1 CAL:SAVE 0\n1 INSTR:GAIN 4,0\n");
    CHECK(Serial3.output=="1 OK 1.000000,2.000000,3.000000,4.000000\r\n1 OK 0.00000,1.00000,0.00000,1.00000,0.00000,1.00000,0.00000,1.00000\r\n1 OK\r\n1 OK\r\n1 OK\r\n");
    CHECK(Serial.output.empty()&&g_a2d_adc.reset_mask==15&&g_a2d_adc.save_mask==15);
}
void setters_with_question_mark_are_rejected(){
    for(const char *cmd:{"CAL:RESET 1?","CAL:SAVE 0?","INSTR:RS485:SET 7?","INSTR:LED 1?","INSTR:GAIN 2,0?","INSTR:MODE 0,0?","CAL:VOLT 1,0,0,2.75,1?","MEAS:VOLT? 1?","MEAS:VOLT ?1"}){
        Serial.output.clear();usb(std::string(cmd)+"\n");CHECK(Serial.output=="");
    }
    CHECK(g_a2d_adc.address==1&&!g_a2d_adc.led&&!g_a2d_adc.reset_mask&&!g_a2d_adc.save_mask&&!g_a2d_adc.calibration_calls);
}
void failure_responses_are_atomic(){
    g_a2d_adc.failing_channel=2;usb("MEAS:VOLT? 0\nMEAS:VOLT:ADC? 3\n");CHECK(Serial.output=="");
    g_a2d_adc.io_ok=false;Serial.output.clear();usb("INSTR:GAIN 2,0\n*TRG\n");CHECK(Serial.output=="");
    g_a2d_adc.storage_ok=false;Serial.output.clear();usb("CAL:SAVE 0\nINSTR:RS485:SAVE\n*RST\n");CHECK(Serial.output=="");
}
void usb_backpressure_disconnect_and_recovery(){
    unsigned flushCalls=0;Serial.on_flush=[&flushCalls]{++flushCalls;};Serial.space=0;Serial.input="*IDN?\n";
    const auto blockedAt=test_clock;loop();
    CHECK(Serial.output.empty()&&pendingUsbReply()==identity&&test_clock-blockedAt<5&&flushCalls==0);
    Serial.space=127;loop();CHECK(Serial.output==identity&&!g_transport.usb_pending_size&&flushCalls==0);
    Serial.output.clear();Serial.connected=false;const auto before=test_clock;a2d_transport_reply(&g_transport,A2D_SOURCE_USB,"test");CHECK(Serial.output.empty()&&test_clock-before<5);
    CHECK(!g_transport.usb_pending_size);
    Serial.connected=true;usb("*IDN?\n");CHECK(Serial.output==identity);
    Serial.output.clear();Serial.space=10;Serial.input="*IDN?\n";loop();CHECK(Serial.output.empty()&&pendingUsbReply()==identity); // Full-line enqueue avoids fragments.
    Serial.space=127;loop();CHECK(Serial.output==identity&&!g_transport.usb_pending_size);
    Serial.space=127;Serial.spaceAfterWrite=0;Serial.output.clear();const auto queuedAt=test_clock;
    usb("*IDN?\n");CHECK(Serial.output==identity&&test_clock-queuedAt<5&&!g_transport.usb_pending_size&&flushCalls==0);
    Serial.spaceAfterWrite=-1;Serial.space=127;Serial.output.clear();usb("*IDN?\n");CHECK(Serial.output==identity);
}
void usb_replies_are_ordered_under_backpressure(){
    Serial.space=0;Serial.input="MEAS:VOLT? 1\nINSTR:LED 1\nMEAS:VOLT? 2\n*IDN?\n";loop();
    CHECK(Serial.output.empty()&&pendingUsbReply()=="1.000000\r\n"&&!g_a2d_adc.led);
    const auto position=g_transport.usb_line.position,count=g_transport.usb_line.count;
    CHECK(a2d_transport_has_buffered_input(&g_transport,A2D_SOURCE_USB));
    test_clock+=10000;const auto blockedAt=test_clock;
    for(unsigned i=0;i<200;++i)loop();
    CHECK(Serial.output.empty()&&pendingUsbReply()=="1.000000\r\n"&&!g_a2d_adc.led&&test_clock==blockedAt);
    CHECK(g_transport.usb_line.position==position&&g_transport.usb_line.count==count);
    Serial.space=127;Serial.spaceAfterWrite=0;loop();loop();
    CHECK(Serial.output=="1.000000\r\n"&&g_a2d_adc.led&&pendingUsbReply()=="2.000000\r\n");
    for(unsigned i=0;i<20;++i)loop();
    CHECK(Serial.output=="1.000000\r\n"&&pendingUsbReply()=="2.000000\r\n");
    Serial.space=127;loop();
    CHECK(Serial.output=="1.000000\r\n2.000000\r\n"&&pendingUsbReply()==identity);
    Serial.space=127;loop();
    CHECK(Serial.output=="1.000000\r\n2.000000\r\n"+identity&&!g_transport.usb_pending_size);
    Serial.spaceAfterWrite=-1;Serial.space=127;usb("");
    CHECK(Serial.output=="1.000000\r\n2.000000\r\n"+identity);
}
void forwarded_replies_and_timeouts_are_ordered_under_backpressure(){
    for(bool peerResponds:{true,false}){
        reset_test();Serial.space=0;if(peerResponds)respondWith("2.500000\r\n");
        Serial.input="MEAS:VOLT? 5\nMEAS:VOLT? 1\n*IDN?\n";loop();CHECK(g_transport.waiting);
        for(unsigned i=0;g_transport.waiting&&i<1500;++i)loop();
        CHECK(!g_transport.waiting&&Serial.output.empty());
        if(peerResponds)CHECK(pendingUsbReply()=="2.500000\r\n");
        else {
            CHECK(!g_transport.usb_pending_size&&a2d_scpi_errors_peek(&g_transport.errors)==A2D_ERROR_RS485_TIMEOUT);
            loop();CHECK(pendingUsbReply()=="1.000000\r\n");
        }
        settle_bus();const auto first=pendingUsbReply();const auto position=g_transport.usb_line.position;
        test_clock+=10000;const auto blockedAt=test_clock;
        for(unsigned i=0;i<20;++i)loop();
        CHECK(Serial.output.empty()&&pendingUsbReply()==first&&g_transport.usb_line.position==position&&test_clock==blockedAt);
        Serial.space=127;usb("");
        CHECK(Serial.output==(peerResponds?"2.500000\r\n":"")+std::string("1.000000\r\n")+identity);
    }
}
void continuous_complete_usb_services_rs485(){
    g_a2d_adc.address=2;std::string expected;
    for(unsigned n=0;n<1000;++n){
        Serial3.input="2 MEAS:VOLT? 1\n";Serial.input="*IDN?\n";
        loop();loop();expected+="2 OK 1.000000\r\n";
        CHECK(Serial3.output==expected&&Serial.output.size()==(n+1)*identity.size());
    }
}
void pending_usb_reply_services_rs485(){
    g_a2d_adc.address=2;Serial.space=0;Serial.input="*IDN?\nINSTR:LED 1\n";loop();
    CHECK(pendingUsbReply()==identity&&!g_a2d_adc.led);
    for(unsigned n=0;n<1000;++n){Serial3.input="2 MEAS:VOLT? 1\n";loop();}
    CHECK(Serial3.write_requests.size()==1000&&pendingUsbReply()==identity&&!g_a2d_adc.led);
    Serial.space=127;loop();CHECK(Serial.output==identity&&g_a2d_adc.led);
}
void pending_usb_reply_is_purged_by_session_disconnect_and_reset(){
    Serial.space=0;Serial.input="*IDN?\nINSTR:LED 1\n";loop();CHECK(pendingUsbReply()==identity);
    test_usb_session+=2;Serial.space=127;Serial.input="MEAS:VOLT? 2\n";loop();
    CHECK(Serial.output=="2.000000\r\n"&&!g_a2d_adc.led&&!g_transport.usb_pending_size);
    Serial.output.clear();Serial.space=0;Serial.input="MEAS:VOLT? 1\n";loop();
    a2d_transport_reset(&g_transport);CHECK(!g_transport.usb_pending_size);
    Serial.space=127;usb("*IDN?\n");CHECK(Serial.output==identity);
}
void usb_pending_boundaries_and_failed_enqueue(){
    Serial.reject_write=true;Serial.input="MEAS:VOLT? 1\nMEAS:VOLT? 2\n";loop();
    CHECK(Serial.output.empty()&&pendingUsbReply()=="1.000000\r\n");
    for(unsigned i=0;i<10;++i)loop();CHECK(Serial.output.empty()&&pendingUsbReply()=="1.000000\r\n");
    Serial.reject_write=false;usb("");CHECK(Serial.output=="1.000000\r\n2.000000\r\n");
    Serial.output.clear();Serial.space=0;const std::string maximum(125,'X');
    a2d_transport_reply(&g_transport,A2D_SOURCE_USB,maximum.c_str());CHECK(g_transport.usb_pending_size==127&&pendingUsbReply()==maximum+"\r\n");
    Serial.space=126;loop();CHECK(Serial.output.empty()&&g_transport.usb_pending_size==127);
    Serial.space=127;loop();CHECK(Serial.output==maximum+"\r\n"&&!g_transport.usb_pending_size);
    Serial.output.clear();Serial.space=0;const std::string oversized(126,'X');
    a2d_transport_reply(&g_transport,A2D_SOURCE_USB,oversized.c_str());CHECK(pendingUsbReply()=="");
    Serial.space=127;loop();CHECK(Serial.output==""&&!g_transport.usb_pending_size);
}
void forward_drain_is_bounded_and_reports_busy(){
    Serial3.input="stale";Serial.input="MEAS:VOLT? 5\n";loop();
    CHECK(!g_transport.waiting&&g_transport.recovering&&Serial3.write_requests.empty());
    CHECK(a2d_scpi_errors_pop(&g_transport.errors)==1103);
    Serial3.endlessly_readable=true;Serial3.read_budget=576;
    loop();CHECK(Serial3.read_bytes<=576&&Serial3.read_calls<25&&g_transport.recovering);
    Serial3.endlessly_readable=false;Serial3.read_budget=static_cast<size_t>(-1);
    Serial3.input.clear();settle_bus();CHECK(!g_transport.recovering);
}
void failed_forward_writes_stop_without_waiting_or_retry(){
    for(int limit:{0,7}){
        reset_test();Serial3.reject_write=limit==0;Serial3.write_limit=limit;
        Serial.input="MEAS:VOLT? 5\n";loop();
        CHECK(!g_transport.waiting&&g_transport.recovering&&Serial3.write_requests.size()==1);
        CHECK(a2d_scpi_errors_pop(&g_transport.errors)==1102);
        Serial3.reject_write=false;Serial3.write_limit=-1;settle_bus();
        Serial3.output.clear();respondWith("3.000000\r\n");usb("MEAS:VOLT? 5\n");
        CHECK(Serial.output=="3.000000\r\n"&&Serial3.write_requests.size()==3);
        CHECK(Serial3.write_requests[1]==std::string("\0\n",2)&&Serial3.write_requests[2]=="2 MEAS:VOLT? 1\r\n");
    }
}
void failed_forward_write_respects_usb_backpressure(){
    Serial.space=0;Serial3.reject_write=true;Serial.input="MEAS:VOLT? 5\n*IDN?\n";loop();
    CHECK(Serial.output.empty()&&!g_transport.usb_pending_size&&Serial3.write_requests.size()==1);
    CHECK(a2d_scpi_errors_peek(&g_transport.errors)==A2D_ERROR_RS485_WRITE&&!g_transport.waiting&&g_a2d_adc.receive);
    for(unsigned i=0;i<20;++i)loop();
    CHECK(pendingUsbReply()==identity&&Serial3.write_requests.size()==1);
    Serial.space=127;loop();CHECK(Serial.output==identity&&!g_transport.usb_pending_size);
}
void rs485_replies_are_single_checked_frames(){
    for(int limit:{-1,0,7}){
        reset_test();g_a2d_adc.address=32;Serial3.write_limit=limit;
        rs485("32 *IDN?\n");const auto frame="32 OK "+identity;
        CHECK(Serial3.write_requests.size()==1&&Serial3.write_requests[0]==frame);
        CHECK(Serial3.output==(limit<0?frame:frame.substr(0,limit)));
        if(limit>=0)CHECK(a2d_scpi_errors_peek(&g_transport.errors)==1102);
    }
    reset_test();g_a2d_adc.address=32;
    Serial3.arrival_at=0;Serial3.use_arrival=true;test_clock=301;
    rs485("32 INSTR:LED 1\n");CHECK(!g_a2d_adc.led&&Serial3.output.empty());
    CHECK(a2d_scpi_errors_pop(&g_transport.errors)==1104);
}
void usb_reply_status_preserves_pending_output(){
    Serial.space=0;CHECK(a2d_transport_reply(&g_transport,A2D_SOURCE_USB,"first"));
    CHECK(pendingUsbReply()=="first\r\n"&&Serial.output.empty());
    CHECK(!a2d_transport_reply(&g_transport,A2D_SOURCE_USB,"second")&&pendingUsbReply()=="first\r\n");
    Serial.space=127;loop();CHECK(Serial.output=="first\r\n"&&!g_transport.usb_pending_size);
    Serial.space=0;A2D_Writer writer=a2d_transport_begin_reply(&g_transport,A2D_SOURCE_USB);
    a2d_writer_text(&writer,"third");a2d_writer_newline(&writer);CHECK(a2d_transport_end_reply(&g_transport,A2D_SOURCE_USB));
    writer=a2d_transport_begin_reply(&g_transport,A2D_SOURCE_USB);a2d_writer_text(&writer,"fourth");a2d_writer_newline(&writer);
    CHECK(!a2d_transport_end_reply(&g_transport,A2D_SOURCE_USB)&&pendingUsbReply()=="third\r\n");
    Serial.space=127;loop();CHECK(Serial.output=="first\r\nthird\r\n"&&!g_transport.usb_pending_size);
}
void continuous_input_yields(){
    struct ContinuousPort{unsigned reads=0;int available(){return 64;}size_t readBytes(char *p,size_t n){if(++reads>4)throw std::runtime_error("unbounded receive");memset(p,'X',n);return n;}}port;
    A2D_ScpiInput input={&port,
        [](void *context){return static_cast<ContinuousPort *>(context)->available();},
        [](void *context,char *data,size_t size){return static_cast<ContinuousPort *>(context)->readBytes(data,size);}};
    A2D_ScpiLineReader reader;char storage[200],line[200];
    CHECK(a2d_scpi_reader_init(&reader,storage,sizeof(storage)));
    for(unsigned i=1;i<=4;++i)CHECK(a2d_scpi_reader_poll(&reader,&input,line)==0&&port.reads==i);
    Serial.input=std::string(10000,'X');Serial3.input="1 MEAS:VOLT? 1\n";loop();CHECK(Serial.input.size()==10000&&Serial3.output=="1 OK 1.000000\r\n");
    for(unsigned i=0;i<3;++i)loop();Serial.input="\n*IDN?\n";usb("");CHECK(Serial.output==""+identity);
}
void numeric_output_is_atomic_and_representable(){
    for(float value:{1e20f,-1e20f}){
        g_a2d_adc.voltage_scale=value;Serial.output.clear();usb("MEAS:VOLT? 0\n");CHECK(Serial.output=="");
        g_a2d_adc.cal_gain=value;Serial.output.clear();usb("CAL? 0\n");CHECK(Serial.output=="");
        g_a2d_adc.cal_gain=1;g_a2d_adc.cal_offset=value;Serial.output.clear();usb("CAL? 1\n");CHECK(Serial.output=="");
        g_a2d_adc.cal_offset=0;
    }
    g_a2d_adc.voltage_scale=4294967040.0f;Serial.output.clear();usb("MEAS:VOLT? 1\n");CHECK(Serial.output=="4294967040.000000\r\n");
    g_a2d_adc.voltage_scale=-4294967040.0f;Serial.output.clear();usb("MEAS:VOLT? 1\n");CHECK(Serial.output=="-4294967040.000000\r\n");
    g_a2d_adc.voltage_scale=0.010006f;Serial.output.clear();usb("MEAS:VOLT? 1\n");CHECK(Serial.output=="0.010006\r\n");
    Serial3.output.clear();rs485("1 MEAS:VOLT? 1\n");CHECK(Serial3.output=="1 OK 0.010006\r\n");
    g_a2d_adc.voltage_scale=-0.000022f;Serial.output.clear();usb("MEAS:VOLT? 1\n");CHECK(Serial.output=="-0.000022\r\n");
    g_a2d_adc.voltage_scale=1;Serial.output.clear();usb("MEAS:VOLT? 0\n*IDN?\n");CHECK(Serial.output=="1.000000,2.000000,3.000000,4.000000\r\n"+identity);
}
void command_ranges_reject_before_mutation_or_forwarding(){
    for(const char *channel:{"1","5","128"})for(const char *points:{
        "-0.001,0,5,2","0,0,5.001,2","0,0,1e20,1","0,0,0.0014,0.0005",
        "0,0,2,1","0,0,4,1","0,0,2.5,1","0,0,3.2,1",
        "0,1,2.5,0","0,0.2501,2.75,1.2501","0,0.23,5,2.0481"}){
        Serial.output.clear();Serial3.clear();
        usb(std::string("CAL:VOLT ")+channel+","+points+"\n");
        CHECK(Serial.output==""&&Serial3.output.empty()&&g_a2d_adc.calibration_calls==0);
    }
    for(const char *line:{"INSTR:LED 2","INSTR:LED -1","INSTR:GAIN 0,0","INSTR:GAIN 3,0","INSTR:GAIN 9,0",
        "INSTR:DR 0,0","INSTR:DR 14,0","INSTR:DR 241,0","INSTR:MODE 2,0","INSTR:RS485:SET 33",
        "MEAS:VOLT? 129","CAL:RESET 129","CAL:SAVE -1","CAL:VOLT 0,0,0,2.75,1"}){
        Serial.output.clear();Serial3.clear();usb(std::string(line)+"\n");
        CHECK(Serial.output==""&&Serial3.output.empty());
    }
    CHECK(g_a2d_adc.address==1&&!g_a2d_adc.led&&!g_a2d_adc.reset_mask&&!g_a2d_adc.save_mask&&!g_a2d_adc.calibration_calls);
    for(uint8_t value:g_a2d_adc.gains)CHECK(value==0);
    for(uint8_t value:g_a2d_adc.rates)CHECK(value==0);
    for(uint8_t value:g_a2d_adc.modes)CHECK(value==0);
    A2D_Request request;
    for(const char *line:{"INSTR:LED 0","INSTR:LED 1","INSTR:GAIN 1,0","INSTR:GAIN 8,128",
        "INSTR:DR 15,0","INSTR:DR 240,128","INSTR:MODE 0,0","INSTR:MODE 1,128",
        "INSTR:RS485:SET 1","INSTR:RS485:SET 31","MEAS:VOLT? 0","MEAS:VOLT? 128","CAL:SAVE 0"})
        CHECK(a2d_parse(line,A2D_SOURCE_USB,1,&request)==A2D_PARSE_READY);
}
void usb_bootloader_requires_a_complete_usb_command(){
    for(const char *line:{"SYST:BOOT?","SYST:BOOT 1","SYST:BOOT EXTRA","SYST:BOOT;*IDN?","1EAF","1EAF_NOT_A_RESET"}){
        Serial.output.clear();usb(std::string(line)+"\n");CHECK(!boot_requests&&Serial.output=="");
    }
    usb("SYST:BO");CHECK(!boot_requests);usb("OT\n");CHECK(boot_requests==1);
    rs485("1 SYST:BOOT\n");CHECK(boot_requests==1&&Serial3.output=="1 ERR -200,\"Execution error\"\r\n");
    A2D_Request request={};request.command=A2D_CMD_BOOTLOADER;request.source=A2D_SOURCE_RS485;
    a2d_dispatch_execute(&g_transport,&request);CHECK(boot_requests==1);
    usb(std::string(200,'X')+"SYST:BOOT\n");CHECK(boot_requests==1);
}
void usb_session_discards_partial_and_overflow_frames(){
    g_a2d_adc.address=7;usb("INSTR:RS485:SET 3");
    test_usb_session+=2;usb("1\nINSTR:RS485?\n");
    CHECK(g_a2d_adc.address==7&&Serial.output=="7\r\n");
    Serial.output.clear();usb(std::string(200,'X'));test_usb_session+=2;usb("*IDN?\n");CHECK(Serial.output==identity);
    Serial.output.clear();usb("SYST:BO");test_usb_session+=2;usb("OT\n");CHECK(!boot_requests&&Serial.output=="");
}
void usb_session_cancels_forward_without_reusing_ids(){
    Serial.input="MEAS:VOLT? 5\n";loop();CHECK(g_transport.waiting);
    test_usb_session+=2;usb("*IDN?\n");CHECK(!g_transport.waiting&&g_transport.recovering&&Serial.output==identity);
    Serial3.input="2 OK 99.000000\n";loop();CHECK(Serial.output==identity);
    settle_bus();Serial.output.clear();respondWith("4.000000\r\n");usb("MEAS:VOLT? 5\n");
    CHECK(Serial.output=="4.000000\r\n");
}
void serial_provisioning_is_usb_only_and_editable_until_lock(){
    g_a2d_adc.serial_value=0xffffffffUL;strcpy(g_a2d_adc.serial_text,"UNASSIGNED");
    for(const char *text:{"3","+003","02649001","abcd","2649001?","2649001 EXTRA"}){
        Serial.output.clear();usb(std::string("SYST:SER:SET ")+text+"\n");CHECK(Serial.output=="");
    }
    Serial.output.clear();usb("SYST:SER:SET 2649001,1.0\n*IDN?\n");
    CHECK(Serial.output=="A2D Electronics,4CH Isolated ADC,2649001,FW:V5.7.0 HW:1.0\r\n");
    Serial.output.clear();usb("SYST:SER:SET 2649002,1.0\n");CHECK(Serial.output=="");
    CHECK(g_a2d_adc.serial_value==(0x80000000UL|2649002UL));
    rs485("1 SYST:SER:SET 2649003,1.0\n");CHECK(g_a2d_adc.serial_value==(0x80000000UL|2649002UL));
}
void iso_week_serial_validation(){
    const unsigned long_years[]={4,9,15,20,26,32,37,43,48,54,60,65,71,76,82,88,93,99};
    for(unsigned year=0;year<100;++year)for(unsigned week=0;week<=54;++week){
        bool long_year=false;for(unsigned value:long_years)if(value==year)long_year=true;
        char line[64];std::snprintf(line,sizeof(line),"SYST:SER:SET %02u%02u001,1.0",year,week);
        A2D_Request request={};const auto result=a2d_parse(line,A2D_SOURCE_USB,1,&request);
        CHECK((result==A2D_PARSE_READY)==(week>=1&&week<=(long_year?53U:52U)));
        if(result==A2D_PARSE_READY)CHECK(request.serial==(A2D_SERIAL_DATED_FLAG|(year*100000UL+week*1000+1)));
    }
    for(const char *serial:{"0003","2649000","2600001","2654001","2553001","+2649001","26490010","26A9001"}){
        A2D_Request request={};CHECK(a2d_parse((std::string("SYST:SER:SET ")+serial+",1.0").c_str(),A2D_SOURCE_USB,1,&request)!=A2D_PARSE_READY);
    }
    g_a2d_adc.serial_value=UINT32_MAX;g_a2d_adc.hardware=0;strcpy(g_a2d_adc.serial_text,"UNASSIGNED");
    Serial.output.clear();usb("SYST:SER:SET 0001001,1.0\n*IDN?\n");
    CHECK(Serial.output=="A2D Electronics,4CH Isolated ADC,0001001,FW:V5.7.0 HW:1.0\r\n");
}
void hardware_revision_is_in_idn_and_provisioned_with_serial(){
    g_a2d_adc.serial_value=0xffffffffUL;g_a2d_adc.hardware=0;strcpy(g_a2d_adc.serial_text,"UNASSIGNED");
    usb("*IDN?\n");CHECK(Serial.output=="A2D Electronics,4CH Isolated ADC,UNASSIGNED,FW:V5.7.0 HW:UNASSIGNED\r\n");
    for(const char *revision:{"0.1","65536.0","1.-1","1.0.0","+1.0","1","1.",".1","1e0.0"}){
        usb(std::string("SYST:SER:SET 2649001,")+revision+"\n");CHECK(g_a2d_adc.serial_value==0xffffffffUL&&g_a2d_adc.hardware==0);
    }
    Serial.output.clear();usb("*CLS\nSYST:SER:SET 2649001,2.3\n*IDN?\n");
    CHECK(Serial.output=="A2D Electronics,4CH Isolated ADC,2649001,FW:V5.7.0 HW:2.3\r\n");
    CHECK(g_a2d_adc.hardware==0x00020003UL);usb("SYST:SER:SET 2649001,2.4\n");CHECK(g_a2d_adc.hardware==0x00020004UL);
    usb("SYST:SER:SET 2649001,2.3\n");CHECK(g_a2d_adc.hardware==0x00020003UL);
}
void configuration_queries_local_and_group(){
    usb("INSTR:GAIN 1,1\nINSTR:GAIN 2,2\nINSTR:GAIN 4,3\nINSTR:GAIN 8,4\n"
        "INSTR:DR 15,1\nINSTR:DR 60,2\nINSTR:DR 240,3\nINSTR:DR 15,4\n"
        "INSTR:MODE 0,1\nINSTR:MODE 1,2\nINSTR:MODE 0,3\nINSTR:MODE 1,4\n");
    const A2D_Board before=g_a2d_adc;
    usb("INSTR:GAIN? 0\nINSTR:DR? 0\nINSTR:MODE? 0\n");
    CHECK(Serial.output=="1,2,4,8\r\n15,60,240,15\r\n0,1,0,1\r\n");
    const unsigned gains[]={1,2,4,8}, rates[]={15,60,240,15}, modes[]={0,1,0,1};
    for(unsigned ch=1;ch<=4;++ch){
        Serial.output.clear();usb("INSTR:GAIN? "+std::to_string(ch)+"\nINSTR:DR? "+std::to_string(ch)+"\nINSTR:MODE? "+std::to_string(ch)+"\n");
        CHECK(Serial.output==std::to_string(gains[ch-1])+"\r\n"+std::to_string(rates[ch-1])+"\r\n"+std::to_string(modes[ch-1])+"\r\n");
    }
    CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before))&&Serial3.output.empty());
}
void configuration_query_validation_and_atomic_errors(){
    const A2D_Board before=g_a2d_adc;
    for(const char *line:{"INSTR:GAIN?","INSTR:DR? -1","INSTR:MODE? 129","INSTR:GAIN? 1,2","INSTR:DR? 1?","INSTR:MODE? ?1",
                         "INSTR:GAIN 4,1?","INSTR:DR 60,1?","INSTR:MODE 1,1?","INSTR:GAIN 1?"}){
        Serial.output.clear();usb(std::string(line)+"\n");CHECK(Serial.output=="");
    }
    CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before))&&Serial3.output.empty());
    g_a2d_adc.failing_channel=2;
    for(const char *command:{"INSTR:GAIN? 0","INSTR:DR? 0","INSTR:MODE? 0"}){
        Serial.output.clear();usb(std::string(command)+"\n");CHECK(Serial.output=="");
    }
    g_a2d_adc.io_ok=false;Serial.output.clear();usb("INSTR:GAIN? 1\n");CHECK(Serial.output=="");
}
void configuration_queries_forward_and_timeout(){
    for(const auto &item:{std::make_pair("INSTR:GAIN? 5","8"),std::make_pair("INSTR:DR? 128","60"),std::make_pair("INSTR:MODE? 41","1")}){
        Serial.clear();Serial3.clear();respondWith(std::string(item.second)+"\r\n");usb(std::string(item.first)+"\n");
        CHECK(Serial.output==std::string(item.second)+"\r\n"&&!g_transport.waiting);
        const std::string command(item.first);const auto space=command.find(' ');
        const unsigned global=static_cast<unsigned>(std::stoul(command.substr(space+1)));
        CHECK(withoutId()==std::to_string((global-1)/4+1)+" "+command.substr(0,space+1)+std::to_string((global-1)%4+1)+"\r\n");
    }
    Serial.clear();Serial3.clear();test_clock=0;usb("INSTR:GAIN? 5\n");
    CHECK(Serial.output==""&&test_clock>=400);
}
void configuration_queries_addressed_rs485(){
    g_a2d_adc.address=32;g_a2d_adc.gains[3]=3;g_a2d_adc.rates[3]=1;g_a2d_adc.modes[3]=1;
    const A2D_Board before=g_a2d_adc;
    rs485("32 INSTR:GAIN? 4\n32 INSTR:DR? 4\n32 INSTR:MODE? 4\n");
    CHECK(Serial3.output=="32 OK 8\r\n32 OK 60\r\n32 OK 1\r\n"&&Serial.output.empty());
    Serial3.output.clear();rs485("32 INSTR:GAIN? 0\n32 INSTR:DR? 0\n32 INSTR:MODE? 0\n30 INSTR:GAIN? 128\n");
    CHECK(Serial3.output=="32 OK 1,1,1,8\r\n32 OK 240,240,240,60\r\n32 OK 0,0,0,1\r\n");
    Serial3.output.clear();rs485("32 INSTR:MODE? 124\n");CHECK(Serial3.output=="32 ERR -222,\"Data out of range\"\r\n");
    CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before)));
}
void standard_query_and_separator_contract(){
    const A2D_Board before=g_a2d_adc;
    for(const char *line:{"MEAS:VOLT 1?","MEAS:VOLT 1","MEAS:VOLT:ADC 1?","MEAS:VOLT:ADC 1","CAL 1?","CAL 1",
                         "INSTR:GAIN 4 1","INSTR:GAIN ,4,1","INSTR:GAIN 4,,1","INSTR:GAIN 4,1,","INSTR:DR 60, ,1",
                         "INSTR:LED ,1,","CAL:SAVE ,0,","CAL:VOLT 1,0,,0,2.75,1","SYST:SER:SET ,0003,",
                         "SYST:BOOT ,","SYST:BOOT;","INSTR:LED 1;*IDN?","instr:gain? 1",":INSTR:GAIN? 1"}){
        Serial.output.clear();usb(std::string(line)+"\n");
        CHECK(Serial.output==""&&Serial3.output.empty()&&!boot_requests);
        CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before)));
    }
    Serial.output.clear();usb("INSTR:GAIN\t4 \t, \t1 \r\nINSTR:GAIN? 1\nMEAS:VOLT? 1\nMEAS:VOLT:ADC? 1\nCAL? 1\n");
    CHECK(Serial.output=="4\r\n1.000000\r\n0.100000\r\n0.00000,1.00000\r\n");
    CHECK(g_a2d_adc.gains[0]==2);
    Serial3.output.clear();rs485("1 INSTR:GAIN 8 1\n");
    CHECK(Serial3.output=="1 ERR -102,\"Syntax error\"\r\n"&&g_a2d_adc.gains[0]==2);
}
std::string errorLine(int16_t code){return std::to_string(code)+",\""+a2d_error_message(code)+"\"\r\n";}
void expectQueued(const std::string &command,int16_t code){
    Serial.output.clear();usb(command+"\n");CHECK(Serial.output.empty());
    CHECK(g_transport.errors.count==1&&a2d_scpi_errors_peek(&g_transport.errors)==code);
    usb("SYST:ERR?\n");CHECK(Serial.output==errorLine(code)&&!g_transport.errors.count);
}
void manufacturing_lock_command_lifecycle(){
    g_a2d_adc.serial_value=UINT32_MAX;g_a2d_adc.hardware=0;strcpy(g_a2d_adc.serial_text,"UNASSIGNED");
    usb("SYST:SER:LOCK?\n");CHECK(Serial.output=="0\r\n");
    expectQueued("SYST:SER:LOCK",-200);CHECK(!a2d_board_identity_locked(&g_a2d_adc));
    Serial.output.clear();usb("SYST:SER:SET 2649001,1.0\nSYST:SER:SET 2649002,2.3\nSYST:SER:LOCK?\n");
    CHECK(Serial.output=="0\r\n"&&g_a2d_adc.hardware==0x00020003UL);
    CHECK(g_a2d_adc.serial_value==(A2D_SERIAL_DATED_FLAG|2649002UL));
    g_a2d_adc.storage_ok=false;expectQueued("SYST:SER:LOCK",-320);g_a2d_adc.storage_ok=true;
    CHECK(!a2d_board_identity_locked(&g_a2d_adc));
    rs485("1 SYST:SER:LOCK\n1 SYST:SER:LOCK?\n");CHECK(!a2d_board_identity_locked(&g_a2d_adc));
    CHECK(Serial3.output.find("ERR -200")!=std::string::npos);
    usb("*CLS\n");Serial.output.clear();usb("SYST:SER:LOCK\n*RST\nSYST:SER:LOCK?\n");
    CHECK(Serial.output=="1\r\n"&&a2d_board_identity_locked(&g_a2d_adc));
    for(const char *command:{"SYST:SER:SET 2649002,2.3","SYST:SER:SET 2649003,2.3","SYST:SER:SET 2649002,2.4"})
        expectQueued(command,1003);
    expectQueued("SYST:SER:LOCK 0",-102);expectQueued("SYST:SER:LOCK? 1",-102);
    expectQueued("SYST:SER:UNLOCK",-113);
    Serial.output.clear();usb("SYST:SER:LOCK\nSYST:ERR?\nSYST:SER:LOCK?\n");
    CHECK(Serial.output=="0,\"No error\"\r\n1\r\n"&&g_a2d_adc.hardware==0x00020003UL);
}
void silent_setters_and_classified_errors(){
    for(const auto &test:{std::make_pair("BOGUS",-113),{"*IDN",-113},{"INSTR:LED 1;*RST",-102},
        {"INSTR:GAIN 4 1",-102},{"INSTR:LED hello",-128},{"INSTR:LED 2",-222},
        {"MEAS:VOLT? -1",-222},{"INSTR:GAIN 3,1",-224},{"CAL:VOLT 1,0,0,4,1",-222},
        {"CAL:VOLT 1,0,nan,2.75,1",-128},{"SYST:ERR? 1",-102},{"syst:err?",-113}})
        expectQueued(test.first,(int16_t)test.second);
    g_a2d_adc.serial_value=UINT32_MAX;strcpy(g_a2d_adc.serial_text,"UNASSIGNED");
    Serial.output.clear();usb("SYST:SER:SET 2649001,1.0\nINSTR:LED 1\nINSTR:GAIN 4,1\nCAL:SAVE 1\n*TRG\n");
    CHECK(Serial.output.empty()&&!g_transport.errors.count&&g_a2d_adc.led);
    usb("SYST:ERR?\n");CHECK(Serial.output=="0,\"No error\"\r\n");
}
void fifo_overflow_clear_and_error_lifetime(){
    usb("BOGUS\nINSTR:LED 2\n");usb("*RST\n");
    test_usb_session+=2;loop();a2d_transport_reset(&g_transport);
    usb("SYST:ERR?\nSYST:ERR?\nSYST:ERR?\n");
    CHECK(Serial.output==errorLine(-113)+errorLine(-222)+errorLine(0));
    Serial.output.clear();for(int i=0;i<30;++i)usb("INSTR:LED 2\n");
    CHECK(Serial.output.empty()&&g_transport.errors.count==8);
    for(int i=0;i<9;++i)usb("SYST:ERR?\n");
    std::string expected;for(int i=0;i<7;++i)expected+=errorLine(-222);
    CHECK(Serial.output==expected+errorLine(-350)+errorLine(0));
    usb("BOGUS\n");const A2D_Board before=g_a2d_adc;
    Serial.output.clear();usb("*CLS\nSYST:ERR?\n");
    CHECK(Serial.output==errorLine(0)&&!memcmp(&before,&g_a2d_adc,sizeof(before)));
}
void device_failures_are_only_queued(){
    g_a2d_adc.failing_channel=2;expectQueued("MEAS:VOLT? 0",1001);g_a2d_adc.failing_channel=-1;
    g_a2d_adc.io_ok=false;expectQueued("INSTR:GAIN 2,0",1002);expectQueued("INSTR:MODE? 0",1002);g_a2d_adc.io_ok=true;
    g_a2d_adc.storage_ok=false;expectQueued("CAL:SAVE 0",-320);expectQueued("*RST",1004);g_a2d_adc.storage_ok=true;
    expectQueued("SYST:SER:SET 2649001,1.0",1003);
    expectQueued("MEAS:VOLT? 5",1101);
    Serial3.reject_write=true;expectQueued("INSTR:GAIN 4,5",1102);Serial3.reject_write=false;
    Serial3.endlessly_readable=true;Serial.output.clear();usb("MEAS:VOLT? 5\n");Serial3.endlessly_readable=false;
    CHECK(Serial.output.empty()&&a2d_scpi_errors_pop(&g_transport.errors)==1103);
    Serial.output.clear();CHECK(!a2d_transport_reply(&g_transport,A2D_SOURCE_USB,std::string(126,'X').c_str()));
    CHECK(Serial.output.empty()&&!g_transport.usb_pending_size&&a2d_scpi_errors_pop(&g_transport.errors)==-400);
}
void queued_error_reads_respect_backpressure(){
    usb("INSTR:LED 2\n");Serial.space=0;Serial.input="SYST:ERR?\nSYST:ERR?\n";loop();
    CHECK(pendingUsbReply()==errorLine(-222)&&!g_transport.errors.count&&Serial.output.empty());
    const auto position=g_transport.usb_line.position;for(int i=0;i<100;++i)loop();
    CHECK(g_transport.usb_line.position==position&&pendingUsbReply()==errorLine(-222));
    Serial.space=127;usb("");CHECK(Serial.output==errorLine(-222)+errorLine(0));
    Serial.output.clear();usb("BOGUS\n");Serial.space=0;Serial.input="*IDN?\n";loop();
    A2D_Request request={};request.command=A2D_CMD_ERROR;request.source=A2D_SOURCE_USB;
    a2d_dispatch_execute(&g_transport,&request);
    CHECK(g_transport.errors.count==1&&pendingUsbReply()==identity);
    Serial.space=127;usb("");CHECK(Serial.output==identity);
    Serial.output.clear();usb("SYST:ERR?\n");CHECK(Serial.output==errorLine(-113));
}
void rs485_errors_are_local_and_only_queried(){
    g_a2d_adc.address=2;rs485("3 BOGUS\n");CHECK(!g_transport.errors.count&&Serial3.output.empty());
    rs485("2 BOGUS\n2 INSTR:LED 2\n");
    CHECK(Serial3.output=="2 ERR -113,\"Undefined header\"\r\n2 ERR -222,\"Data out of range\"\r\n"&&g_transport.errors.count==2);
    Serial3.output.clear();rs485("2 SYST:ERR?\n2 SYST:ERR?\n2 SYST:ERR?\n");
    CHECK(Serial3.output=="2 OK "+errorLine(-113)+"2 OK "+errorLine(-222)+"2 OK "+errorLine(0));
    Serial3.output.clear();rs485("2 BOGUS\n2 *CLS\n");
    CHECK(Serial3.output=="2 ERR -113,\"Undefined header\"\r\n2 OK\r\n"&&!g_transport.errors.count);
}
void usb_global_channels_become_local_wire_arguments(){
    const struct{const char *prefix,*suffix;bool query;} commands[]={
        {"MEAS:VOLT? ","",true},{"MEAS:VOLT:ADC? ","",true},{"CAL? ","",true},
        {"INSTR:GAIN? ","",true},{"INSTR:DR? ","",true},{"INSTR:MODE? ","",true},
        {"INSTR:GAIN 4,","",false},{"INSTR:DR 60,","",false},{"INSTR:MODE 1,","",false},
        {"CAL:RESET ","",false},{"CAL:SAVE ","",false},{"CAL:VOLT ",",0,0,2.75,1",false}
    };
    for(unsigned address=2;address<=32;++address)for(unsigned local=1;local<=4;++local)
        for(const auto &command:commands){
            reset_test();respondWith("1\r\n");
            usb(std::string(command.prefix)+std::to_string((address-1)*4+local)+command.suffix+"\n");
            CHECK(withoutId()==std::to_string(address)+" "+command.prefix+std::to_string(local)+command.suffix+"\r\n");
            CHECK(Serial.output==(command.query?"1\r\n":""));
            CHECK(!g_a2d_adc.calibration_calls&&!g_a2d_adc.reset_mask&&!g_a2d_adc.save_mask);
        }
    // Channel replacement must not reformat calibration floats or other fields.
    reset_test();usb(" \tCAL:VOLT\t +000128 \t, 0e0 ,0x0p0,2.75000000e0,0x1p0 \r\n");
    CHECK(withoutId()=="32  \tCAL:VOLT\t 4 \t, 0e0 ,0x0p0,2.75000000e0,0x1p0 \r\n");
    reset_test();usb("\tINSTR:GAIN \t8 , +00009 \t\r\n");
    CHECK(withoutId()=="3 \tINSTR:GAIN \t8 , 1 \t\r\n");
}
void rs485_channels_are_local_at_every_address(){
    for(unsigned address=1;address<=32;++address){
        reset_test();g_a2d_adc.address=static_cast<uint8_t>(address);const auto prefix=std::to_string(address)+" ";
        for(unsigned local=1;local<=4;++local){
            Serial3.output.clear();rs485(prefix+"MEAS:VOLT? "+std::to_string(local)+"\n");
            CHECK(Serial3.output==prefix+"OK "+std::to_string(local)+".000000\r\n");
        }
        Serial3.output.clear();const A2D_Board before=g_a2d_adc;
        for(const char *command:{"MEAS:VOLT? 5","INSTR:GAIN 4,128","CAL:RESET 5","CAL:VOLT 5,0,0,2.75,1"})
            rs485(prefix+command+"\n");
        CHECK(Serial3.write_requests.back()==prefix+"ERR -222,\"Data out of range\"\r\n");
        CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before))&&g_transport.errors.count==4);
        Serial3.output.clear();
        for(unsigned local=1;local<=4;++local){
            Serial.output.clear();usb("MEAS:VOLT? "+std::to_string(local)+"\nMEAS:VOLT? "+std::to_string((address-1)*4+local)+"\n");
            const auto value=std::to_string(local)+".000000\r\n";CHECK(Serial.output==value+value&&Serial3.output.empty());
        }
    }
}
void one_based_address_validation(){
    CHECK(a2d_channel_address(1)==1&&a2d_channel_address(4)==1&&a2d_channel_address(5)==2&&a2d_channel_address(128)==32);
    CHECK(!a2d_channel_on_device(1,0)&&!a2d_channel_on_device(128,33));
    for(const char *command:{"INSTR:RS485:SET 0","INSTR:RS485:SET 33"}){
        usb(std::string(command)+"\n");CHECK(g_a2d_adc.address==1);
        CHECK(a2d_scpi_errors_pop(&g_transport.errors)==A2D_ERROR_RANGE);
    }
    usb("INSTR:RS485:SET 32\nINSTR:RS485?\n");CHECK(Serial.output=="32\r\n"&&g_a2d_adc.address==32);
    reset_test();g_a2d_adc.address=0; // Even corrupt state must not turn0 into a broadcast/valid destination.
    rs485("0 INSTR:LED 1\n0 *IDN?\n");CHECK(!g_a2d_adc.led&&Serial3.output.empty()&&g_transport.errors.count==2);
}
void completion_ack_follows_execution(){
    Serial3.on_write=[]{CHECK(g_a2d_adc.led);};
    rs485("1 INSTR:LED 1\n");CHECK(Serial3.output=="1 OK\r\n");
    Serial3.on_write=nullptr;Serial3.output.clear();rs485("1 INSTR:RS485:SET 2\n");
    CHECK(g_a2d_adc.address==2&&Serial3.output=="1 OK\r\n");
    Serial3.output.clear();rs485("2 INSTR:RS485?\n");CHECK(Serial3.output=="2 OK 2\r\n");
    Serial3.output.clear();rs485("2 INSTR:GAIN 3,1\n");
    CHECK(Serial3.output=="2 ERR -224,\"Illegal parameter value\"\r\n");
    Serial3.output.clear();rs485("2 INSTR:LED 0\n");CHECK(Serial3.output=="2 OK\r\n"&&!g_a2d_adc.led);
}
void gateway_waits_for_setter_completion(){
    Serial3.on_flush=nullptr;Serial.input="INSTR:GAIN 4,5\n*IDN?\n";loop();
    CHECK(g_transport.waiting&&!g_transport.expects_data&&Serial.output.empty());
    for(unsigned i=0;i<10;++i)loop();CHECK(Serial.output.empty());
    Serial3.input="2 OK\r\n";loop();CHECK(!g_transport.waiting&&Serial.output.empty());
    loop();CHECK(Serial.output==identity);
}
void remote_errors_are_returned_without_usb_ack(){
    Serial3.on_flush=nullptr;Serial.input="MEAS:VOLT? 5\n";loop();
    Serial3.input="3 OK 9.000000\n2 ERR -222,\"Data out of range\"\n";loop();loop();
    CHECK(!g_transport.waiting&&Serial.output.empty()&&a2d_scpi_errors_peek(&g_transport.errors)==-222);
    usb("SYST:ERR?\n");CHECK(Serial.output==errorLine(-222));
}
void expired_prefetched_commands_do_not_get_fresh_deadlines(){
    Serial3.input="1 MEAS:VOLT? 1\n1 INSTR:LED 1\n";char line[A2D_LINE_CAPACITY];
    CHECK(a2d_transport_poll(&g_transport,A2D_SOURCE_RS485,line)==1);
    CHECK(a2d_transport_has_buffered_input(&g_transport,A2D_SOURCE_RS485));
    CHECK(a2d_transport_reply(&g_transport,A2D_SOURCE_RS485,"1.000000"));
    test_clock+=301;a2d_transport_finish_request(&g_transport);
    CHECK(Serial3.output.empty()&&a2d_scpi_errors_peek(&g_transport.errors)==1104);
    loop();CHECK(!g_a2d_adc.led&&Serial3.output.empty());
}
void fragmented_request_keeps_its_first_receive_timestamp(){
    Serial3.use_arrival=true;Serial3.arrival_at=100;test_clock=100;
    rs485("1 INSTR:LED ");
    CHECK(g_transport.rs485_line.line.length>0&&Serial3.output.empty());
    Serial3.arrival_at=200;test_clock=200;rs485("1\n");
    CHECK(g_a2d_adc.led&&Serial3.output=="1 OK\r\n");
    CHECK(g_transport.received_at==100&&Serial3.reply_at==100);
    Serial3.output.clear();Serial3.arrival_at=220;test_clock=220;
    rs485("1 INSTR:LED 0\n");
    CHECK(!g_a2d_adc.led&&Serial3.reply_at==220&&Serial3.output=="1 OK\r\n");
}
void expired_fragmented_setter_is_not_executed(){
    Serial3.use_arrival=true;Serial3.arrival_at=100;test_clock=100;
    rs485("1 INSTR:LED ");
    const size_t length=g_transport.rs485_line.line.length;
    test_clock=450;loop();
    CHECK(g_transport.rs485_line.line.length==length&&g_transport.errors.count==0); // No automatic expiry added.
    Serial3.arrival_at=450;rs485("1\n");
    CHECK(!g_a2d_adc.led&&Serial3.output.empty()&&g_transport.received_at==100);
    CHECK(a2d_scpi_errors_peek(&g_transport.errors)==1104);
    Serial3.arrival_at=470;test_clock=470;rs485("1 INSTR:LED 1\n");
    CHECK(g_a2d_adc.led&&Serial3.reply_at==470&&Serial3.output=="1 OK\r\n");
}
void prefetched_partial_request_keeps_its_first_timestamp(){
    Serial3.use_arrival=true;Serial3.arrival_at=100;test_clock=100;
    Serial3.input="1 *IDN?\n1 INSTR:LED ";loop();
    CHECK(a2d_transport_has_buffered_input(&g_transport,A2D_SOURCE_RS485));
    CHECK(Serial3.output=="1 OK "+identity);Serial3.output.clear();
    test_clock=200;loop();CHECK(g_transport.rs485_line.line.length>0);
    Serial3.arrival_at=450;test_clock=450;rs485("1\n");
    CHECK(!g_a2d_adc.led&&Serial3.output.empty()&&g_transport.received_at==100);
    CHECK(a2d_scpi_errors_peek(&g_transport.errors)==1104);
    Serial3.arrival_at=470;test_clock=470;
    rs485(std::string("1 INSTR:LED 0\0\n1 INSTR:LED 1\n",29));
    CHECK(g_a2d_adc.led&&Serial3.reply_at==470&&Serial3.output=="1 OK\r\n");
}
void first_receive_timestamp_survives_clock_wrap(){
    Serial3.use_arrival=true;Serial3.arrival_at=0xfffffff0U;test_clock=0xfffffff0U;
    rs485("1 INSTR:LED ");
    Serial3.arrival_at=50;test_clock=50;rs485("1\n");
    CHECK(g_a2d_adc.led&&Serial3.reply_at==0xfffffff0U&&Serial3.output=="1 OK\r\n");
}
void failed_error_reply_does_not_consume_the_error(){
    a2d_scpi_errors_push(&g_transport.errors,-222);Serial3.write_limit=0;
    rs485("1 SYST:ERR?\n");CHECK(a2d_scpi_errors_peek(&g_transport.errors)==-222&&g_transport.errors.count==2);
    Serial3.write_limit=-1;Serial3.output.clear();rs485("1 SYST:ERR?\n");
    CHECK(Serial3.output=="1 OK "+errorLine(-222)&&a2d_scpi_errors_peek(&g_transport.errors)==1102);
}
void forwarding_has_no_id_blocks_or_storage_dependency(){
    g_a2d_adc.storage_ok=false;respondWith("1\r\n");
    for(unsigned i=0;i<70000;++i){
        Serial.output.clear();Serial3.output.clear();Serial3.write_requests.clear();
        usb("INSTR:GAIN? 5\n");CHECK(Serial.output=="1\r\n"&&Serial3.output=="2 INSTR:GAIN? 1\r\n");
    }
    CHECK(!g_transport.errors.count);
}

void broadcast_setters_are_silent_at_every_address(){
    for(unsigned address=1;address<=32;++address){
        reset_test();g_a2d_adc.address=address;
        rs485("0 INSTR:GAIN 8,0\n0 INSTR:DR 60,0\n0 INSTR:MODE 1,0\n0 *TRG\n");
        for(unsigned i=0;i<4;++i)CHECK(g_a2d_adc.gains[i]==3&&g_a2d_adc.rates[i]==1&&g_a2d_adc.modes[i]==1);
        CHECK(g_a2d_adc.trigger_calls==1&&g_transport.errors.count==0);
        rs485("0 INSTR:GAIN 2,3\n");
        CHECK(g_a2d_adc.gains[2]==1&&g_a2d_adc.gains[0]==3&&g_a2d_adc.gains[3]==3);
        CHECK(Serial.output.empty()&&Serial3.output.empty()&&Serial3.write_requests.empty());
        CHECK(!Serial3.begin_reply_calls&&!Serial3.reply_calls&&!Serial3.window_open);
    }
}
void broadcast_rejects_unsupported_or_invalid_commands(){
    const char *commands[]={"*IDN?","MEAS:VOLT? 0","INSTR:GAIN? 0","*RST","*CLS","SYST:ERR?",
        "INSTR:RS485:SET 2","INSTR:RS485:SAVE","CAL:RESET 0","CAL:SAVE 0","CAL:VOLT 1,0,0,2.75,1",
        "SYST:SER:SET 2649001,1.0","SYST:SER:LOCK","SYST:BOOT","INSTR:LED 1","BROAD:TRIG",
        "INSTR:GAIN 3,0","INSTR:GAIN 8,5","INSTR:DR 100,0","INSTR:MODE 2,0","*TRG 1",
        "INSTR:GAIN 8 0","*TRG;*RST","INSTR:GAIN 8,0;*TRG"};
    for(const auto command:commands){
        reset_test();a2d_scpi_errors_push(&g_transport.errors,-222);const A2D_Board before=g_a2d_adc;
        rs485(std::string("0 ")+command+"\n");
        CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before)));
        CHECK(a2d_scpi_errors_peek(&g_transport.errors)==-222&&g_transport.errors.count==2);
        CHECK(Serial3.output.empty()&&!Serial3.begin_reply_calls&&!Serial3.reply_calls);
        rs485("1 SYST:ERR?\n");CHECK(Serial3.output=="1 OK "+errorLine(-222));
    }
    reset_test();std::string nul="0 *TRG";nul.push_back(0);nul+="\n";
    rs485(nul+std::string(201,'X')+"\n");CHECK(!g_a2d_adc.trigger_calls&&Serial3.output.empty());
    CHECK(!Serial3.begin_reply_calls&&!Serial3.reply_calls);
    rs485("1 INSTR:LED 1\n");CHECK(g_a2d_adc.led&&Serial3.output=="1 OK\r\n");
}
void stale_broadcast_is_discarded_without_reply_timer(){
    Serial3.use_arrival=true;Serial3.arrival_at=100;test_clock=100;
    rs485("0 INSTR:GAIN 8,");Serial3.arrival_at=450;test_clock=450;rs485("0\n");
    CHECK(g_a2d_adc.gains[0]==0&&a2d_scpi_errors_peek(&g_transport.errors)==1104);
    CHECK(!Serial3.begin_reply_calls&&!Serial3.reply_calls&&Serial3.output.empty());
    Serial3.arrival_at=470;test_clock=470;rs485("0 *TRG\n");CHECK(g_a2d_adc.trigger_calls==1);
    reset_test();Serial3.use_arrival=true;Serial3.arrival_at=0xfffffff0U;test_clock=0xfffffff0U;
    rs485("0 INSTR:GAIN 8,");Serial3.arrival_at=50;test_clock=50;rs485("0\n");
    CHECK(g_a2d_adc.gains[0]==3&&!g_transport.errors.count&&!Serial3.begin_reply_calls&&!Serial3.reply_calls);
}
void usb_broadcast_transmits_once_and_has_no_reply_guard(){
    const struct{const char *usb,*wire;} commands[]={
        {"BROAD:TRIG","*TRG"},{"BROAD:GAIN 8,0","INSTR:GAIN 8,0"},
        {"BROAD:DR 60,0","INSTR:DR 60,0"},{"BROAD:MODE 1,0","INSTR:MODE 1,0"},
        {" \tBROAD:GAIN \t+0002 , +00003 \t"," \tINSTR:GAIN \t+0002 , +00003 \t"}};
    for(const auto &command:commands){
        reset_test();usb(std::string(command.usb)+"\n");
        CHECK(Serial3.write_requests.size()==1&&Serial3.output==std::string("0 ")+command.wire+"\r\n");
        CHECK(test_clock<50&&!g_transport.waiting&&!g_transport.recovering&&g_a2d_adc.receive);
        CHECK(Serial.output.empty()&&!g_transport.errors.count);
        CHECK(!Serial3.begin_reply_calls&&!Serial3.reply_calls);
    }
    reset_test();usb("BROAD:GAIN 8,0\nBROAD:DR 60,0\nBROAD:MODE 1,0\nBROAD:TRIG\n");
    for(unsigned i=0;i<4;++i)CHECK(g_a2d_adc.gains[i]==3&&g_a2d_adc.rates[i]==1&&g_a2d_adc.modes[i]==1);
    CHECK(g_a2d_adc.trigger_calls==1&&test_clock<100&&Serial3.write_requests.size()==4);
    reset_test();usb("*TRG\nINSTR:GAIN 8,0\n");CHECK(Serial3.output.empty()&&g_a2d_adc.trigger_calls==1);
}
void usb_broadcast_validates_before_transmission_or_mutation(){
    for(const char *command:{"BROAD:GAIN 8,5","BROAD:DR 100,0","BROAD:MODE 2,0","BROAD:TRIG 1",
            "BROAD:TRIG?","BROAD:GAIN 8 0","BROAD:GAIN 8,0;*TRG"}){
        reset_test();const A2D_Board before=g_a2d_adc;usb(std::string(command)+"\n");
        CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before))&&Serial3.output.empty()&&g_transport.errors.count==1);
    }
    reset_test();g_a2d_adc.address=2;const A2D_Board before=g_a2d_adc;usb("BROAD:TRIG\n");
    CHECK(!memcmp(&before,&g_a2d_adc,sizeof(before))&&Serial3.output.empty()&&a2d_scpi_errors_peek(&g_transport.errors)==-200);
    reset_test();rs485("1 BROAD:TRIG\n");CHECK(!g_a2d_adc.trigger_calls&&Serial3.output=="1 ERR -200,\"Execution error\"\r\n");
}
void failed_broadcast_transmit_does_not_execute_locally(){
    for(int limit:{0,3}){
        reset_test();Serial3.write_limit=limit;usb("BROAD:TRIG\n");
        CHECK(!g_a2d_adc.trigger_calls&&Serial3.write_requests.size()==1&&!g_transport.waiting);
        CHECK(g_transport.recovering&&g_a2d_adc.receive&&a2d_scpi_errors_peek(&g_transport.errors)==1102);
    }
    reset_test();Serial3.input="unfinished";usb("BROAD:TRIG\n");
    CHECK(!g_a2d_adc.trigger_calls&&Serial3.output.empty()&&a2d_scpi_errors_peek(&g_transport.errors)==1103);
    reset_test();g_a2d_adc.io_ok=false;rs485("0 *TRG\n");
    CHECK(Serial3.output.empty()&&!Serial3.begin_reply_calls&&!Serial3.reply_calls&&g_transport.errors.count==1);
}
void broadcast_followed_immediately_by_unicast_query(){
    Serial3.on_flush=[]{
        if(Serial3.write_requests.back()=="2 MEAS:VOLT? 1\r\n")Serial3.input="2 OK 1.234567\r\n";
    };
    usb("BROAD:TRIG\nMEAS:VOLT? 5\n");
    CHECK(Serial3.write_requests.size()==2&&Serial3.write_requests[0]=="0 *TRG\r\n");
    CHECK(Serial.output=="1.234567\r\n"&&g_a2d_adc.trigger_calls==1&&test_clock<50);
    CHECK(!g_transport.waiting&&!g_transport.errors.count);
}

int main(){
    const struct{const char *name;void(*run)();} tests[]={
#define TEST(n) {#n,n}
        TEST(broadcast_setters_are_silent_at_every_address),TEST(broadcast_rejects_unsupported_or_invalid_commands),
        TEST(stale_broadcast_is_discarded_without_reply_timer),TEST(usb_broadcast_transmits_once_and_has_no_reply_guard),
        TEST(usb_broadcast_validates_before_transmission_or_mutation),TEST(failed_broadcast_transmit_does_not_execute_locally),
        TEST(broadcast_followed_immediately_by_unicast_query),TEST(manufacturing_lock_command_lifecycle),TEST(iso_week_serial_validation),TEST(completion_ack_follows_execution),TEST(gateway_waits_for_setter_completion),
        TEST(remote_errors_are_returned_without_usb_ack),TEST(expired_prefetched_commands_do_not_get_fresh_deadlines),
        TEST(fragmented_request_keeps_its_first_receive_timestamp),TEST(expired_fragmented_setter_is_not_executed),
        TEST(prefetched_partial_request_keeps_its_first_timestamp),TEST(first_receive_timestamp_survives_clock_wrap),
        TEST(failed_error_reply_does_not_consume_the_error),TEST(forwarding_has_no_id_blocks_or_storage_dependency),
        TEST(one_based_address_validation),TEST(usb_global_channels_become_local_wire_arguments),TEST(rs485_channels_are_local_at_every_address),
        TEST(silent_setters_and_classified_errors),TEST(fifo_overflow_clear_and_error_lifetime),TEST(device_failures_are_only_queued),
        TEST(queued_error_reads_respect_backpressure),TEST(rs485_errors_are_local_and_only_queried),TEST(standard_query_and_separator_contract),TEST(hardware_revision_is_in_idn_and_provisioned_with_serial),TEST(configuration_queries_local_and_group),TEST(configuration_query_validation_and_atomic_errors),
        TEST(configuration_queries_forward_and_timeout),TEST(configuration_queries_addressed_rs485),
        TEST(identity_and_measurement),TEST(partial_usb_services_rs485),TEST(line_boundaries_and_recovery),TEST(invalid_arguments_do_not_mutate),
        TEST(all_channel_configuration),TEST(forwarded_queries_and_writes),TEST(missing_or_unterminated_peer),TEST(oversized_untrusted_peer_is_discarded),
        TEST(timeout_wrap),TEST(addressed_peer_and_foreign_silence),TEST(last_channel_and_identity),TEST(malformed_envelopes_stay_silent),
        TEST(forwarding_boundaries),TEST(calibration_overflow_before_routing),TEST(nonblocking_and_ordered_forwarding),TEST(stale_wrong_address_and_wrong_id_rejected),
        TEST(stale_reply_from_previous_boot_is_rejected),TEST(remaining_commands_and_point_order),TEST(owned_request_and_rs485_groups),TEST(setters_with_question_mark_are_rejected),TEST(failure_responses_are_atomic),
        TEST(usb_backpressure_disconnect_and_recovery),TEST(continuous_input_yields),TEST(numeric_output_is_atomic_and_representable),TEST(command_ranges_reject_before_mutation_or_forwarding),
        TEST(usb_bootloader_requires_a_complete_usb_command),TEST(usb_session_discards_partial_and_overflow_frames),TEST(usb_session_cancels_forward_without_reusing_ids),TEST(serial_provisioning_is_usb_only_and_editable_until_lock),
        TEST(usb_replies_are_ordered_under_backpressure),TEST(forwarded_replies_and_timeouts_are_ordered_under_backpressure),
        TEST(continuous_complete_usb_services_rs485),TEST(pending_usb_reply_services_rs485),
        TEST(pending_usb_reply_is_purged_by_session_disconnect_and_reset),TEST(usb_pending_boundaries_and_failed_enqueue),
        TEST(forward_drain_is_bounded_and_reports_busy),TEST(failed_forward_writes_stop_without_waiting_or_retry),
        TEST(failed_forward_write_respects_usb_backpressure),TEST(rs485_replies_are_single_checked_frames),TEST(usb_reply_status_preserves_pending_output)};
    for(const auto &t:tests){reset_test();try{t.run();}catch(const std::exception &e){std::cerr<<"FAIL "<<t.name<<": "<<e.what()<<'\n';return 1;}std::cout<<"PASS "<<t.name<<'\n';}
    std::cout<<sizeof(tests)/sizeof(tests[0])<<" application groups passed\n";
}
