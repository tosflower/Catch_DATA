#include "control.h"
#include <assert.h>

// 手机、蓝牙互斥，失联后必须先回中。使用模拟输入，不驱动真实电机。
int main(void)
{
    control_t c = CONTROL_INITIALIZER;
    uint8_t p[]={127,127,127,127,8,0,0}, f[]={127,0,127,127,8,0,0};
    assert(!control_remote(&c,f,1));
    assert(control_report(&c,f,7,2));
    assert(!control_remote(&c,p,3));
    assert(control_report(&c,p,7,4));
    assert(control_remote(&c,p,5));
    assert(!control_report(&c,f,7,6));
    f[5]=65; f[6]=2;
    assert(control_remote(&c,f,10));
    assert(c.output.x>0 && c.gear==2 && c.record_presses==1 && c.servo_deg==89);
    control_disconnect(&c,GAMEPAD);
    assert(c.output.x>0);
    assert(control_remote(&c,f,20) && c.gear==2 && c.record_presses==1);
    control_tick(&c,170);
    assert(!c.buttons && c.source==STOP && c.output.x==0);
    assert(!control_remote(&c,f,180));
    assert(!control_report(&c,f,7,181));
    assert(control_report(&c,p,7,182));
    assert(control_report(&c,f,7,183));
}
