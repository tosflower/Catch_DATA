#include "drive.h"
#include "nav/nmea_parser.h"
#include "nav/compass_math.h"
#include <assert.h>
#include <stdio.h>
#include <math.h>

int main(void)
{
    float r[4];
    assert(COUNTS_PER_TURN==2400 && MAX_RPM==90);
    assert(encoder_rpm(48,20000)==60 && encoder_rpm(-48,20000)==-60);
    assert(fabsf(encoder_rpm(2400,1000000)-60)<0.001f && encoder_rpm(1,0)==0);
    drive_targets((velocity_t){.x=.1f},false,r);
    for(int i=0;i<4;i++) assert(fabsf(r[i]-23.873f)<0.01f);
    drive_targets((velocity_t){.x=1},false,r);
    for(int i=0;i<4;i++) assert(fabsf(r[i]-90)<0.01f);
    drive_targets((velocity_t){.y=1},false,r);
    assert(r[0]<0 && r[1]>0 && r[2]<0 && r[3]>0);
    drive_targets((velocity_t){.y=1},true,r);
    for(int i=0;i<4;i++) assert(r[i]==0);
    drive_targets((velocity_t){.yaw=1},false,r);
    assert(r[0]>0 && r[1]<0 && r[2]<0 && r[3]>0);
    drive_targets((velocity_t){1,-1,-3},false,r);
    assert(fabsf(r[2]-MAX_RPM)<0.01f);
    for(int i=0;i<4;i++) assert(fabsf(r[i])<=MAX_RPM+0.01f);

    wheel_pid_t w={0};
    float rpm=0;
    for(int i=0;i<150;i++) {
        float pwm=drive_pid(&w,60,rpm,0.020f);
        assert(pwm>=0 && pwm<=100 && fabsf(w.integral)<=60);
        rpm+=0.2f*(pwm*1.2f-rpm);
        assert(!drive_fault(&w,rpm,20));
    }
    assert(fabsf(rpm-60)<2);
    assert(drive_pid(&w,-80,rpm,.02f)==0);
    assert(drive_pid(&w,-80,0,.02f)<0);
    assert(drive_pid(&w,0,0,.02f)==0 && w.integral==0);
    w.pwm=50;
    for(int i=0;i<24;i++) assert(!drive_fault(&w,0,20));
    assert(drive_fault(&w,0,20));
    w=(wheel_pid_t){.pwm=50};
    for(int i=0;i<9;i++) assert(!drive_fault(&w,-30,20));
    assert(drive_fault(&w,-30,20));
    w=(wheel_pid_t){.target=75,.integral=25,.pwm=52,.ff=0.36f};
    drive_pid(&w,75,73,.02f);
    assert(w.ff>0.36f && w.ff<0.37f);
    float learned=w.ff;
    drive_pid(&w,0,0,.02f);
    assert(w.ff==learned && w.pwm==0);

    control_t c=CONTROL_INITIALIZER;
    uint8_t pad[]={127,127,127,127,8,0,0};
    control_report(&c,pad,7,0);
    control_ros(&c,(velocity_t){.x=.2f},1);
    control_report(&c,pad,7,2);
    drive_targets(c.output,c.differential,r);
    assert(c.source==ROS && r[0]>0);
    pad[1]=255;
    control_report(&c,pad,7,3);
    control_ros(&c,(velocity_t){.x=.3f},4);
    drive_targets(c.output,c.differential,r);
    assert(c.source==GAMEPAD && r[0]<0);
    pad[1]=127;
    control_report(&c,pad,7,5);
    assert(c.source==STOP);
    control_ros(&c,(velocity_t){.x=.1f},6);
    assert(c.source==ROS);
    control_tick(&c,506);
    drive_targets(c.output,c.differential,r);
    assert(c.source==STOP && r[0]==0);
    pad[0]=pad[1]=pad[2]=0;
    control_report(&c,pad,7,507);
    drive_targets(c.output,c.differential,r);
    float fastest=0;
    for(int i=0;i<4;i++) fastest=fmaxf(fastest,fabsf(r[i]));
    assert(fabsf(fastest-18)<0.01f);

    gnss_parser_t parser;
    gnss_state_t s;
    gnss_parser_init(&parser);
    char line[GNSS_MAX_LINE];
    assert(gnss_nmea_wrap("GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,",line,sizeof(line)));
    assert(gnss_parser_feed(&parser,line,1000000));
    gnss_parser_snapshot(&parser,&s,1100000);
    assert(s.valid && fabs(s.latitude-48.1173)<1e-6 && fabs(s.longitude-11.5166667)<1e-6);
    assert(fabs(s.altitude+s.geoid-592.3)<0.01);
    line[8]='9';
    assert(!gnss_parser_feed(&parser,line,1200000));
    gnss_parser_snapshot(&parser,&s,7000000);
    assert(!s.valid);
    assert(fabs(compass_heading((double[]){30,0,0},1,-2,0))<1e-6);
    assert(fabs(compass_heading((double[]){0,30,0},1,-2,0)-90)<1e-6);
    assert(isnan(compass_heading((double[]){0,0,0},1,-2,0)));
    puts("drive, PID, fault, NMEA and compass tests passed");
}

