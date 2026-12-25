#include "car.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_store.h"
#include "host/ble_hs_pvcy.h"
#include "esp_system.h"
#include "esp_timer.h"

void ble_store_config_init(void);

static uint8_t own_type;
static volatile uint16_t link_id=BLE_HS_CONN_HANDLE_NONE;
static uint16_t first,last,report_handle,ccc;
static struct { uint16_t value,end; } inputs[12];
static unsigned total,index_now,enabled;
static bool secured, pending_security, centered;
static volatile bool synced;
static volatile bool retry_address;
static bool direct_address;
static int gap_event(struct ble_gap_event *event, void *arg);
static portMUX_TYPE status_lock=portMUX_INITIALIZER_UNLOCKED;
static struct {
    const char *phase;
    int error;
    unsigned scans, candidates, reports, bytes, advertisements, named;
    unsigned channels, encrypted, handle;
    int addr_type,rssi,adv_type;
    uint8_t raw[7];
} status={.phase="init"};

static void stage(const char *name, int error)
{
    portENTER_CRITICAL(&status_lock);
    status.phase=name;
    if (error) status.error=error;
    if (!strcmp(name,"ready") || !strcmp(name,"subscribed")) status.error=0;
    if (!strcmp(name,"scan")) ++status.scans;
    if (!strcmp(name,"connect")) ++status.candidates;
    portEXIT_CRITICAL(&status_lock);
    ESP_LOGI("pad","%s rc=%d",name,error);
}

int gamepad_status(char *out, size_t size)
{
    portENTER_CRITICAL(&status_lock);
    __typeof__(status) s=status;
    portEXIT_CRITICAL(&status_lock);
    return snprintf(out,size,"PAD %s scans=%u adv=%u v3=%u candidates=%u reports=%u bytes=%u err=%d sub=%u enc=%u handle=%u raw=%02x%02x%02x%02x%02x%02x%02x type=%d/%d rssi=%d direct=%d reset=%d up=%u\r\n",
                    s.phase,s.scans,s.advertisements,s.named,s.candidates,s.reports,s.bytes,s.error,
                    s.channels,s.encrypted,s.handle,s.raw[0],s.raw[1],s.raw[2],s.raw[3],
                    s.raw[4],s.raw[5],s.raw[6],s.addr_type,s.adv_type,s.rssi,direct_address,
                    (int)esp_reset_reason(),(unsigned)(esp_timer_get_time()/1000000));
}

static void fail(const char *name, int rc)
{
    stage(name,rc);
    if (link_id!=BLE_HS_CONN_HANDLE_NONE)
        ble_gap_terminate(link_id,BLE_ERR_REM_USER_CONN_TERM);
}

static int subscribed(uint16_t id,const struct ble_gatt_error *err,
                      struct ble_gatt_attr *attr,void *arg);

static void next_input(void);

static void subscribe(void)
{
    const uint8_t notify[]={1,0};
    int rc=ble_gattc_write_flat(link_id,ccc,notify,sizeof(notify),subscribed,NULL);
    if (rc) fail("notify-start",rc);
}

static int subscribed(uint16_t id,const struct ble_gatt_error *err,
                      struct ble_gatt_attr *attr,void *arg)
{
    if (id!=link_id) return 0;
    if (!err->status) {
        ++enabled;
        portENTER_CRITICAL(&status_lock);
        status.channels=enabled;
        portEXIT_CRITICAL(&status_lock);
        next_input();
    } else if (!secured && (err->status==BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_AUTHEN) ||
                            err->status==BLE_HS_ATT_ERR(BLE_ATT_ERR_INSUFFICIENT_ENC))) {
        stage("pair",err->status);
        pending_security=true;
        int rc=ble_gap_security_initiate(id);
        if (rc && rc!=BLE_HS_EALREADY) fail("pair-start",rc);
    } else {stage("notify-write",err->status); next_input();}
    return 0;
}

static int descriptor(uint16_t id,const struct ble_gatt_error *err,uint16_t value,
                      const struct ble_gatt_dsc *dsc,void *arg)
{
    if (id!=link_id) return 0;
    if (!err->status) {
        if (ble_uuid_u16(&dsc->uuid.u)==0x2902) ccc=dsc->handle;
    } else if (err->status==BLE_HS_EDONE && ccc) subscribe();
    else next_input();
    return 0;
}

static void next_input(void)
{
    while (index_now<total) {
        unsigned i=index_now++;
        ccc=0;
        if (inputs[i].end<=inputs[i].value) continue;
        int rc=ble_gattc_disc_all_dscs(link_id,inputs[i].value,inputs[i].end,descriptor,NULL);
        if (!rc) return;
        stage("descriptors",rc);
    }
    if (!enabled) {fail("no-input",BLE_HS_ENOENT); return;}
    stage(centered ? "ready" : "subscribed",0);
    // Some HID peripherals accept the CCCD write without authentication
    // but withhold reports until the link is encrypted.
    if (!secured) {
        int rc=ble_gap_security_initiate(link_id);
        if (rc && rc!=BLE_HS_EALREADY) stage("pair-start",rc);
    }
}

static int characteristic(uint16_t id,const struct ble_gatt_error *err,
                          const struct ble_gatt_chr *chr,void *arg)
{
    if (id!=link_id) return 0;
    if (!err->status) {
        if (total && !inputs[total-1].end) inputs[total-1].end=chr->def_handle-1;
        if (total<sizeof(inputs)/sizeof(inputs[0]) && ble_uuid_u16(&chr->uuid.u)==0x2a4d &&
            (chr->properties & BLE_GATT_CHR_PROP_NOTIFY)) {
            inputs[total].value=chr->val_handle;
            inputs[total++].end=0;
        }
    } else if (err->status==BLE_HS_EDONE && total) {
        if (!inputs[total-1].end) inputs[total-1].end=last;
        next_input();
    } else fail("no-report",err->status);
    return 0;
}

static int service(uint16_t id,const struct ble_gatt_error *err,
                   const struct ble_gatt_svc *svc,void *arg)
{
    if (id!=link_id) return 0;
    if (!err->status) {
        if (!first) {first=svc->start_handle; last=svc->end_handle;}
    } else if (err->status==BLE_HS_EDONE && first) {
        int rc=ble_gattc_disc_all_chrs(id,first,last,characteristic,NULL);
        if (rc) fail("characteristics",rc);
    } else fail("no-hid",err->status);
    return 0;
}

#include "pad_ad.h"
static bool match(const struct ble_gap_disc_desc *adv)
{
    bool named=pad_v3_ad(adv->data,adv->length_data);
    portENTER_CRITICAL(&status_lock);
    ++status.advertisements;
    if (named) ++status.named;
    portEXIT_CRITICAL(&status_lock);
    const uint8_t *a=adv->addr.val;
    if (CONFIG_CAR_PAD_MAC[0]) {
        char mac[18];
        snprintf(mac,sizeof(mac),"%02X:%02X:%02X:%02X:%02X:%02X",a[5],a[4],a[3],a[2],a[1],a[0]);
        return !strcasecmp(mac,CONFIG_CAR_PAD_MAC);
    }
    if (named) return true;
    struct ble_hs_adv_fields fields={0};
    if (ble_hs_adv_parse_fields(&fields,adv->data,adv->length_data)) return false;
    if (fields.appearance_is_present &&
        (fields.appearance==0x03c1 || fields.appearance==0x03c2)) return false;
    for (int i=0;i<fields.num_uuids16;i++)
        if (fields.uuids16[i].value==0x1812) return true;
    return fields.appearance_is_present && (fields.appearance==0x03c3 || fields.appearance==0x03c4);
}

static int gap_event(struct ble_gap_event *e,void *arg)
{
    int rc;
    switch (e->type) {
    case BLE_GAP_EVENT_DISC: {
        if (!match(&e->disc)) break;
        ble_addr_t addr=e->disc.addr;
        portENTER_CRITICAL(&status_lock);
        status.addr_type=addr.type;
        status.adv_type=e->disc.event_type;
        status.rssi=e->disc.rssi;
        portEXIT_CRITICAL(&status_lock);
        if (ble_gap_disc_cancel()) break;
        stage("connect",0);
        rc=ble_gap_connect(own_type,&addr,4500,NULL,gap_event,NULL);
        if (rc) stage("connect-start",rc);
        break;
    }
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status) {
            if (e->connect.status==BLE_HS_ETIMEOUT) retry_address=true;
            stage("connect-failed",e->connect.status);
            break;
        }
        link_id=e->connect.conn_handle;
        first=last=report_handle=ccc=0;
        total=index_now=enabled=0;
        portENTER_CRITICAL(&status_lock);
        status.encrypted=status.channels=status.handle=status.bytes=status.reports=0;
        memset(status.raw,0,sizeof(status.raw));
        portEXIT_CRITICAL(&status_lock);
        secured=pending_security=centered=false;
        stage("discover",0);
        rc=ble_gattc_disc_svc_by_uuid(link_id,BLE_UUID16_DECLARE(0x1812),service,NULL);
        if (rc) fail("service-start",rc);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        if (e->enc_change.status) {
            if (pending_security) fail("pair-failed",e->enc_change.status);
            else stage("pair-failed",e->enc_change.status);
        }
        else {
            secured=true;
            portENTER_CRITICAL(&status_lock);
            status.encrypted=1;
            portEXIT_CRITICAL(&status_lock);
            if (pending_security) {
                pending_security=false;
                subscribe();
            }
        }
        break;
    case BLE_GAP_EVENT_NOTIFY_RX: {
        if (e->notify_rx.conn_handle!=link_id) break;
        uint16_t h=e->notify_rx.attr_handle;
        bool known=false;
        for (unsigned i=0;i<total;i++) if (inputs[i].value==h) known=true;
        if (!known || (report_handle && report_handle!=h)) break;
        uint8_t report[7]={0};
        unsigned n=OS_MBUF_PKTLEN(e->notify_rx.om);
        if (os_mbuf_copydata(e->notify_rx.om,0,n<sizeof(report)?n:sizeof(report),report)) break;
        portENTER_CRITICAL(&status_lock);
        status.handle=h;
        memcpy(status.raw,report,sizeof(report));
        status.bytes=n;
        ++status.reports;
        portEXIT_CRITICAL(&status_lock);
        if (n<sizeof(report)) break;
        // Do not interpret another HID profile or a held stick as a drive command.
        if (!centered) {
            for (int i=0;i<3;i++) {
                if (report[i]<112 || report[i]>142) return 0;
            }
            report_handle=h;
            centered=true;
            stage("ready",0);
        }
        car_report(report,sizeof(report));
        break;
    }
    case BLE_GAP_EVENT_DISCONNECT:
        link_id=BLE_HS_CONN_HANDLE_NONE;
        car_lost(GAMEPAD);
        stage("lost",e->disconnect.reason);
        break;
    }
    return 0;
}

static void sync_host(void)
{
    int rc=ble_hs_id_infer_auto(0,&own_type);
    synced=!rc;
    if (rc) stage("address",rc);
}

static void reset_host(int reason)
{
    synced=false;
    link_id=BLE_HS_CONN_HANDLE_NONE;
    car_lost(GAMEPAD);
    stage("reset",reason);
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static void scan_task(void *arg)
{
    const struct ble_gap_disc_params params={.passive=0,.itvl=160,.window=160,.filter_duplicates=0};
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(500));
        if (!synced || link_id!=BLE_HS_CONN_HANDLE_NONE ||
            ble_gap_conn_active() || ble_gap_disc_active()) continue;
        // Retry with the address actually advertised on air. Keep all stored bonds.
        if (retry_address) {
            retry_address=false;
            int err=ble_hs_pvcy_set_resolve_enabled(direct_address ? 1 : 0);
            if (!err) direct_address=!direct_address;
            else stage("resolve",err);
        }
        stage("scan",0);
        int rc=ble_gap_disc(own_type,4000,&params,gap_event,NULL);
        if (rc) stage("scan-failed",rc);
    }
}

void gamepad_start(void)
{
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb=sync_host;
    ble_hs_cfg.reset_cb=reset_host;
    ble_hs_cfg.sm_io_cap=BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding=1;
    ble_hs_cfg.sm_sc=1;
    ble_hs_cfg.sm_our_key_dist=BLE_SM_PAIR_KEY_DIST_ENC|BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist=ble_hs_cfg.sm_our_key_dist;
    ble_store_config_init();
    nimble_port_freertos_init(host_task);
    ESP_ERROR_CHECK(xTaskCreate(scan_task,"pad_scan",4096,NULL,4,NULL)==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
