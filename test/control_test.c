#include "control.h"
#include "drive.h"
#include "pad_ad.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
static void test_servo(void)
{
    control_t c = CONTROL_INITIALIZER;
    uint8_t p[] = {127,127,127,127,8,0x40,0};
    control_ros(&c, (velocity_t){.x=1}, 0);
    control_report(&c,p,7,1);
    assert(c.servo_deg==89 && c.gear==1 && c.source==ROS);
    control_tick(&c,250);
    assert(c.servo_deg==89);
    control_tick(&c,251);
    assert(c.servo_deg==88);
    control_tick(&c,501);
    assert(c.servo_deg==88);
    p[5]=0x80;
    control_report(&c,p,7,502);
    assert(c.servo_deg==89 && c.gear==1);
    p[5]=0xc0;
    control_report(&c,p,7,503);
    control_tick(&c,800);
    assert(c.servo_deg==89);
    // 连续报告下验证两端限位。
    for (int i=0;i<500;i++) {
        p[5]=i<250 ? 0x40 : 0x80;
        control_report(&c,p,7,900+i*20);
        if (i==249) assert(c.servo_deg==0);
    }
    assert(c.servo_deg==180);
    p[5]=0x40;
    control_report(&c,p,7,11000);
    p[5]=0;
    control_report(&c,p,7,11001);
    control_tick(&c,11300);
    assert(c.servo_deg==179);
    p[5]=0x40;
    control_report(&c,p,7,11400);
    control_disconnect(&c,GAMEPAD);
    control_tick(&c,11700);
    assert(c.servo_deg==178 && c.gear==1);
}

static void test_gears_and_center(void)
{
    control_t c = CONTROL_INITIALIZER;
    uint8_t p[] = {127,127,127,127,8,0,0};
    assert(c.gear==1 && c.servo_deg==90);
    // Y 与 LB 同时按下，定时任务也不能把舵机移出中位。
    c.servo_deg=0;
    p[5]=0x50;
    control_report(&c,p,7,0);
    control_tick(&c,300);
    assert(c.servo_deg==90 && c.source==STOP);
    p[5]=0;
    p[1]=0;
    for (int i=1;i<=5;i++) {
        control_report(&c,p,7,i*1000);
        assert(c.gear==i);
        assert(fabsf(c.output.x-WHEEL_MPS_PER_RPM*MAX_RPM*(i*0.2f))<1e-6f);
        p[6]=2; // RT 持续按住，只增加一档
        control_report(&c,p,7,i*1000+1);
        control_report(&c,p,7,i*1000+2);
        assert(c.gear==(i<5 ? i+1 : 5));
        p[6]=0;
    }
    control_report(&c,p,7,6000);
    p[6]=3;
    control_report(&c,p,7,6001);
    assert(c.gear==5);
    for (int i=0;i<5;i++) {
        p[6]=0;
        control_report(&c,p,7,6010+i*3);
        p[6]=1; // LT 降档，最低一档
        control_report(&c,p,7,6011+i*3);
        control_report(&c,p,7,6012+i*3);
        assert(c.gear==(i<4 ? 4-i : 1));
    }
}

int main(void)
{
    test_servo();
    // A 长按、释放和再次按下，不改变速度档位或舵机位置。
    control_t record = CONTROL_INITIALIZER;
    uint8_t report[] = {127,127,127,127,8,1,0};
    control_report(&record,report,7,0);
    control_report(&record,report,7,1000);
    assert(record.record_presses==1 && record.source==STOP);
    report[5]=0;
    control_report(&record,report,7,1001);
    report[5]=1;
    control_report(&record,report,7,1002);
    assert(record.record_presses==2 && record.servo_deg==90 && record.gear==1);
    test_gears_and_center();
    const uint8_t adv[]="\x02\x01\x06\x0e\x09" "GAMEPADPLUSV3";
    const uint8_t rsp[]="\x0f\x08" "GamepadPlusV3 ";
    const uint8_t spaced[]="\x0f\x09" "GamePadPlus V3";
    assert(pad_v3_ad(spaced,sizeof(spaced)-1));
    assert(!pad_v3_ad(spaced,sizeof(spaced)-2));
    assert(!pad_v3_ad((const uint8_t *)"\x10\x09" "GamePadPlus V30",17));
    assert(pad_v3_ad(adv,sizeof(adv)-1));
    assert(pad_v3_ad(rsp,sizeof(rsp)-1));
    assert(!pad_v3_ad(adv,sizeof(adv)-2));
    assert(!pad_v3_ad((const uint8_t *)"\x0e\x09" "GAMEPADPLUSV2",15));
    control_t c = CONTROL_INITIALIZER;
    uint8_t p[] = {127,127,127,127,8,0,0};
    velocity_t v = {.x=1};
    control_ros(&c,v,0);
    assert(!control_report(&c,p,6,1));
    assert(control_report(&c,p,7,2) && c.source == ROS);
    p[1]=0; p[0]=255; p[2]=255; p[4]=7; p[5]=0x41; p[6]=1;
    control_report(&c,p,7,3);
    assert(c.buttons==(UP|LEFT|A|L1|L2) && c.gear==1 && c.source==GAMEPAD);
    float per_axis=0.20f*MAX_RPM*WHEEL_MPS_PER_RPM/3;
    assert(fabsf(c.output.x-per_axis)<1e-6f && fabsf(c.output.y+per_axis)<1e-6f);
    assert(fabsf(c.output.yaw*(TRACK_WIDTH+WHEELBASE)/2+per_axis)<1e-6f);
    control_report(&c,p,7,4);
    assert(c.gear==1);
    control_ros(&c,v,5);
    assert(c.source==GAMEPAD);
    p[6]=0x24;
    control_report(&c,p,7,6);
    assert(c.differential && c.output.y==0 && c.hold_brake);
    p[0]=p[1]=p[2]=128;
    control_report(&c,p,7,7);
    assert(c.source==STOP && c.output.x==0);
    control_ros(&c,v,8);
    control_disconnect(&c,GAMEPAD);
    assert(c.source==ROS);
    control_tick(&c,508);
    assert(c.source==STOP);
    p[5]=p[6]=0;
    p[1]=255;
    control_report(&c,p,7,510);
    control_tick(&c,1010);
    assert(c.source==STOP && c.output.x==0);
    control_ros(&c,(velocity_t){.x=NAN},1011);
    assert(c.source==STOP);
    const uint16_t hats[] = {UP,UP|RIGHT,RIGHT,RIGHT|DOWN,DOWN,DOWN|LEFT,LEFT,LEFT|UP,0};
    p[5]=p[6]=0;
    for (unsigned i=0;i<9;i++) {
        p[4]=i;
        control_report(&c,p,7,1020+i);
        assert(c.buttons==hats[i]);
    }
    control_disconnect(&c,GAMEPAD);
    assert(c.source==STOP && !c.buttons && c.output.x==0);
    p[5]=0x90; p[6]=0x42;
    control_report(&c,p,7,1040);
    assert(c.gear==2 && c.servo_deg==90 && !c.hold_brake);
    control_disconnect(&c,ROS);
    assert(c.source==GAMEPAD);
    puts("control tests passed");
}

