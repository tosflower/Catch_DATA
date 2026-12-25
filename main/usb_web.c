// Direct USB control for phone/usb_link.py. Runs only outside an XRCE session.
#include "sdkconfig.h"
#if CONFIG_CAR_ROS_USB
#include "car.h"
#include "drive.h"
#include "nav/compass.h"
#include "nav/navigation.h"
#include "driver/usb_serial_jtag.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_rom_crc.h"
#include <string.h>

typedef struct {
    char magic[4];
    uint32_t session, stamp;
    int16_t x, y, yaw;   // mm/s, mm/s, mrad/s
    uint16_t reserved;
    uint32_t crc;
} request_t;

typedef struct __attribute__((packed)) {
    char magic[4];
    uint32_t session, stamp;
    float heading, rpm[4];
    double lat, lon;
    char compass[16];
    uint32_t crc;
} reply_t;

typedef struct __attribute__((packed)) {
    char magic[4];
    uint32_t session, stamp;
    float bias[3], scale[3], declination, yaw;
    uint8_t valid, pad[3];
    uint32_t crc;
} cal_packet_t;

_Static_assert(sizeof(request_t)==24 && sizeof(reply_t)==68 && sizeof(cal_packet_t)==52, "USB wire format");

static uint32_t checksum(const void *p, size_t size)
{
    return esp_rom_crc32_le(0, p, size - sizeof(uint32_t));
}

static uint32_t millis(void)
{
    return (uint32_t)(esp_timer_get_time()/1000);
}

// 只读采集。回显请求编号，用应答时刻估计板端与相机时钟偏移。
typedef struct __attribute__((packed)) {
    char magic[4];
    uint32_t seq;
    int64_t reply_us, end_us;
    uint32_t period_us;
    float rpm[4];
    uint8_t servo_deg, differential;
    uint16_t record_events;
    uint32_t crc;
} sample_reply_t;
_Static_assert(sizeof(sample_reply_t)==52, "sample wire format");

// 手机输入和采样共用一个请求，避免两个进程竞争串口。
typedef struct {
    char magic[4];
    uint32_t seq, board_ms;
    uint8_t report[7], reserved;
    uint32_t crc;
} pad_request_t;
_Static_assert(sizeof(pad_request_t)==24, "pad wire format");

static void send_sample(const uint8_t *request, uint8_t flags)
{
    drive_sample_t sample;
    drive_sample(&sample);
    sample_reply_t pkt={.magic={'X','T','V','2'}, .end_us=sample.end_us,
        .period_us=sample.period_us, .servo_deg=sample.servo_deg,
        .differential=sample.differential,
        // 复用原预留字段。最高位表示支持 A 键，低 15 位为循环计数。
        .record_events=0x8000u | (sample.record_presses & 0x7fffu)};
    if (flags) {
        pkt.magic[2]='P';
        pkt.differential |= flags;
    }
    memcpy(&pkt.seq,request+4,sizeof(pkt.seq));
    memcpy(pkt.rpm,sample.rpm,sizeof(pkt.rpm));
    pkt.reply_us=esp_timer_get_time();
    pkt.crc=checksum(&pkt,sizeof(pkt));
    usb_serial_jtag_write_bytes(&pkt,sizeof(pkt),pdMS_TO_TICKS(20));
}

static bool send_cal_reply(uint32_t session, uint32_t stamp)
{
    compass_export_t cfg;
    compass_get_settings(&cfg);
    cal_packet_t pkt={.magic={'X','T','C','2'},.session=session,.stamp=stamp,
                      .declination=(float)cfg.declination,.yaw=(float)cfg.yaw,.valid=cfg.valid ? 1 : 0};
    for (int i=0;i<3;i++) {
        pkt.bias[i]=(float)cfg.bias[i];
        pkt.scale[i]=(float)cfg.scale[i];
    }
    pkt.crc=checksum(&pkt,sizeof(pkt));
    return usb_serial_jtag_write_bytes(&pkt,sizeof(pkt),pdMS_TO_TICKS(30))==sizeof(pkt);
}

void usb_web_listen(void)
{
    // 复用 UART0 的只读查询，仅在没有控制会话时响应，不刷新运动超时。
    static const char pad_query[] = "$CAR,PAD?\r\n";
    const size_t pad_len = sizeof(pad_query) - 1;
    uint32_t session=0, stamp=0, start=millis();
    union { request_t cmd; cal_packet_t cal; uint8_t bytes[sizeof(cal_packet_t)]; } rx;
    size_t used=0;
    while (usb_transport_connected() && millis()-start < (session ? 350 : 850)) {
        int n=usb_serial_jtag_read_bytes(rx.bytes+used,sizeof(rx.bytes)-used,pdMS_TO_TICKS(20));
        if (n<=0) continue;
        used+=n;
        while (used>=4 && memcmp(rx.bytes,"XTC1",4)!=0 && memcmp(rx.bytes,"XTI1",4)!=0) {
            if (!session && !memcmp(rx.bytes,"XTP1",4)) {
                pad_request_t p;
                if (used < sizeof(p)) break;
                memcpy(&p,rx.bytes,sizeof(p));
                if (p.crc == checksum(&p,sizeof(p)) && millis()-p.board_ms < 100) {
                    uint8_t flags = car_remote(p.report);
                    send_sample(rx.bytes, flags);
                    start=millis();
                }
                used-=sizeof(p);
                memmove(rx.bytes,rx.bytes+sizeof(p),used);
                continue;
            }
            // 仅在控制会话外处理，不调用 car_ros，也不占用手柄控制权。
            if (!session && !memcmp(rx.bytes,"XTV1",4)) {
                if (used<8) break;
                send_sample(rx.bytes, 0);
                start=millis();  // 连续采集期间不插入 micro-ROS 探测
                used-=8;
                memmove(rx.bytes,rx.bytes+8,used);
                continue;
            }
            if (!session && !memcmp(rx.bytes,pad_query,used < pad_len ? used : pad_len)) {
                if (used < pad_len) break;  // 等待跨 USB 包的剩余字节
                char reply[320];
                int len=gamepad_status(reply,sizeof(reply));
                if (len>0 && (size_t)len<sizeof(reply))
                    usb_serial_jtag_write_bytes(reply,len,pdMS_TO_TICKS(30));
                used-=pad_len;
                memmove(rx.bytes,rx.bytes+pad_len,used);
                continue;
            }
            --used;
            memmove(rx.bytes,rx.bytes+1,used);
        }
        bool is_import=used>=4 && memcmp(rx.bytes,"XTI1",4)==0;
        size_t need=is_import ? sizeof(cal_packet_t) : sizeof(request_t);
        if (used<need) continue;
        if (is_import) {
            if (rx.cal.crc!=checksum(&rx.cal,sizeof(rx.cal))) {
                if (session) car_lost(ROS);
                --used;
                memmove(rx.bytes,rx.bytes+1,used);
                continue;
            }
            used-=need;
            if (used) memmove(rx.bytes,rx.bytes+need,used);
            if (!session || rx.cal.session!=session || rx.cal.stamp!=stamp || millis()-stamp>250)
                break;
            compass_export_t cfg={.declination=rx.cal.declination,.yaw=rx.cal.yaw,.valid=rx.cal.valid!=0};
            for (int i=0;i<3;i++) {
                cfg.bias[i]=rx.cal.bias[i];
                cfg.scale[i]=rx.cal.scale[i];
            }
            compass_apply_settings(&cfg);
            car_lost(ROS);
            nav_sample_t nav=navigation_read();
            start=millis();
            if (start==stamp) { vTaskDelay(pdMS_TO_TICKS(1)); start=millis(); }
            stamp=start;
            reply_t reply={.magic={'X','T','S','2'},.session=session,.stamp=stamp,
                           .heading=nav.heading,.lat=nav.lat,.lon=nav.lon};
            strlcpy(reply.compass,nav.compass_status ? nav.compass_status : "starting",sizeof(reply.compass));
            float rpm[4];
            drive_rpm(rpm);
            memcpy(reply.rpm,rpm,sizeof(rpm));
            reply.crc=checksum(&reply,sizeof(reply));
            if (usb_serial_jtag_write_bytes(&reply,sizeof(reply),pdMS_TO_TICKS(30))!=sizeof(reply))
                break;
            if (!send_cal_reply(session,stamp)) break;
            continue;
        }
        if (rx.cmd.crc!=checksum(&rx.cmd,sizeof(rx.cmd))) {
            if (session) car_lost(ROS);
            --used;
            memmove(rx.bytes,rx.bytes+1,used);
            continue;
        }
        request_t cmd=rx.cmd;
        used-=need;
        if (used) memmove(rx.bytes,rx.bytes+need,used);
        bool stopped=!cmd.x && !cmd.y && !cmd.yaw;
        bool want_export=false;
        if (!cmd.session && !cmd.stamp && stopped && !cmd.reserved) {
            car_lost(ROS);
            session=esp_random() | 1u;
        } else if (!session) {
            continue;
        } else if (cmd.session!=session || cmd.stamp!=stamp || millis()-stamp>250 ||
                   cmd.reserved>5 || cmd.x < -180 || cmd.x > 180 || cmd.y < -180 ||
                   cmd.y > 180 || cmd.yaw < -650 || cmd.yaw > 650) {
            break;
        } else {
            static const char *const cal_cmds[]={
                NULL,"COMPASS:CAL:START","COMPASS:CAL:SAVE","COMPASS:CAL:CANCEL","COMPASS:CAL:RESET"
            };
            if (cmd.reserved>=1 && cmd.reserved<=4) compass_command(cal_cmds[cmd.reserved]);
            want_export=cmd.reserved==5;
            if (stopped) {
                car_lost(ROS);
            } else {
                car_ros((velocity_t){cmd.x*.001f,cmd.y*.001f,cmd.yaw*.001f});
            }
        }

        nav_sample_t nav=navigation_read();
        start=millis();
        // A response advances the challenge, even for two requests in one millisecond.
        if (start==stamp) {
            vTaskDelay(pdMS_TO_TICKS(1));
            start=millis();
        }
        stamp=start;
        reply_t reply={.magic={'X','T','S','2'},.session=session,.stamp=stamp,
                       .heading=nav.heading,.lat=nav.lat,.lon=nav.lon};
        strlcpy(reply.compass,nav.compass_status ? nav.compass_status : "starting",sizeof(reply.compass));
        float rpm[4];
        drive_rpm(rpm);
        memcpy(reply.rpm,rpm,sizeof(rpm));
        reply.crc=checksum(&reply,sizeof(reply));
        if (usb_serial_jtag_write_bytes(&reply,sizeof(reply),pdMS_TO_TICKS(30))!=sizeof(reply))
            break;
        if (want_export && !send_cal_reply(session,stamp))
            break;
    }
    if (session) car_lost(ROS);
}
#endif
