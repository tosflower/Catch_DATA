#include "car.h"
#include <time.h>
#include "drive.h"
#include "nav/navigation.h"
#include "nav/compass.h"
#include <math.h>
#include <std_msgs/msg/float32.h>
#include <std_msgs/msg/float32_multi_array.h>
#include <std_msgs/msg/int32_multi_array.h>
#include <std_msgs/msg/string.h>
#include <sensor_msgs/msg/nav_sat_fix.h>
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include <rcl/rcl.h>
#include <rclc/rclc.h>
#include <rclc/executor.h>
#include <geometry_msgs/msg/twist.h>
#include <std_msgs/msg/int32.h>
#include <rmw_microros/rmw_microros.h>

#if CONFIG_CAR_ROS_USB
static bool link_ready(void) { return usb_transport_connected(); }
#else
static EventGroupHandle_t wifi;
static bool link_ready(void) { return (xEventGroupGetBits(wifi) & BIT0) != 0; }
static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *event)
{
    if (base == IP_EVENT) xEventGroupSetBits(wifi, BIT0);
    else if (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(wifi, BIT0);
        car_lost(ROS);
        xEventGroupSetBits(wifi,BIT1);
    }
}

#endif

static void twist(const void *msg)
{
    const geometry_msgs__msg__Twist *v = msg;
    car_ros((velocity_t){v->linear.x,v->linear.y,v->angular.z});
}

static void calibration(const void *msg)
{
    const std_msgs__msg__String *cmd=msg;
    if (cmd->data.size>=cmd->data.capacity || cmd->data.data[cmd->data.size]!=0 ||
        compass_command(cmd->data.data)!=ESP_OK)
        ESP_LOGW("ros","invalid compass command or queue full");
}

enum { FIX, HEADING, RPM, TICKS, NUM_SENSORS };

static bool publish_sensors(rcl_publisher_t pubs[NUM_SENSORS], bool send_fix)
{
    nav_sample_t nav=navigation_read();
    std_msgs__msg__Float32 heading={.data=nav.heading};
    float values[4];
    drive_rpm(values);
    std_msgs__msg__Float32MultiArray rpm={.data={.data=values,.size=4,.capacity=4}};
    int32_t counts[4];
    drive_counts(counts);
    std_msgs__msg__Int32MultiArray ticks={.data={.data=counts,.size=4,.capacity=4}};
    if (rcl_publish(&pubs[HEADING],&heading,NULL)!=RCL_RET_OK ||
        rcl_publish(&pubs[TICKS],&ticks,NULL)!=RCL_RET_OK ||
        rcl_publish(&pubs[RPM],&rpm,NULL)!=RCL_RET_OK) return false;
    if (!send_fix) return true;
    char frame[]="gps_link";
    sensor_msgs__msg__NavSatFix fix={0};
    fix.header.frame_id=(rosidl_runtime_c__String){frame,sizeof(frame)-1,sizeof(frame)};
    if (rmw_uros_epoch_synchronized() && isfinite(nav.lat)) {
        int64_t ns=rmw_uros_epoch_nanos()-(esp_timer_get_time()-nav.fix_us)*1000;
        fix.header.stamp.sec=ns/1000000000;
        fix.header.stamp.nanosec=ns%1000000000;
    }
    fix.status.status=isfinite(nav.lat) && isfinite(nav.lon) ? 0 : -1;
    fix.latitude=nav.lat;
    fix.longitude=nav.lon;
    fix.altitude=nav.altitude;
    return rcl_publish(&pubs[FIX],&fix,NULL)==RCL_RET_OK;
}

static void session(void)
{
    rcl_allocator_t alloc = rcl_get_default_allocator();
    rclc_support_t support = {0};
    rcl_node_t node = rcl_get_zero_initialized_node();
    rcl_subscription_t sub = rcl_get_zero_initialized_subscription();
    rcl_subscription_t cal = rcl_get_zero_initialized_subscription();
    char buffer[80]={0};
    std_msgs__msg__String cmd={.data={.data=buffer,.capacity=sizeof(buffer)}};
    rcl_publisher_t sensors[NUM_SENSORS];
    int created=0;
    const char *names[]={"/fix","/compass/heading","/wheel_rpm","/wheel_ticks"};
    const rosidl_message_type_support_t *types[]={
        ROSIDL_GET_MSG_TYPE_SUPPORT(sensor_msgs,msg,NavSatFix),
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs,msg,Float32),
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs,msg,Float32MultiArray),
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs,msg,Int32MultiArray)};
    rcl_publisher_t pub = rcl_get_zero_initialized_publisher();
    rclc_executor_t executor = rclc_executor_get_zero_initialized_executor();
    geometry_msgs__msg__Twist input = {0};
    std_msgs__msg__Int32 heartbeat = {0};
    if (rclc_support_init(&support,0,NULL,&alloc) != RCL_RET_OK) return;
    if (rclc_node_init_default(&node,"esp32_car","",&support) != RCL_RET_OK) goto done;
    rmw_qos_profile_t qos=rmw_qos_profile_default;
    qos.depth=1;
    if (rclc_subscription_init(&sub,&node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(geometry_msgs,msg,Twist),"/cmd_vel",&qos) != RCL_RET_OK) goto free_node;
    if (rclc_publisher_init_default(&pub,&node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs,msg,Int32),"/esp32/heartbeat") != RCL_RET_OK) goto free_sub;
    if (rclc_subscription_init_default(&cal,&node,
        ROSIDL_GET_MSG_TYPE_SUPPORT(std_msgs,msg,String),"/compass/command")!=RCL_RET_OK) goto free_pub;
    for (;created<NUM_SENSORS;created++) {
        sensors[created]=rcl_get_zero_initialized_publisher();
        if (rclc_publisher_init_best_effort(&sensors[created],&node,types[created],names[created])
            !=RCL_RET_OK) goto free_sensors;
    }
    if (rclc_executor_init(&executor,&support.context,2,&alloc) != RCL_RET_OK) goto free_sensors;
    if (rclc_executor_add_subscription(&executor,&cal,&cmd,calibration,ON_NEW_DATA)!=RCL_RET_OK)
        goto free_executor;
    if (rclc_executor_add_subscription(&executor,&sub,&input,twist,ON_NEW_DATA) != RCL_RET_OK)
        goto free_executor;
    ESP_LOGI("ros","esp32_car ready");
    if (rmw_uros_sync_session(200)!=RMW_RET_OK) ESP_LOGW("ros","clock unsynchronized");
    int64_t sensor_due=0;
    int64_t next = esp_timer_get_time() + 1000000;
    while (link_ready()) {
        rcl_ret_t rc = rclc_executor_spin_some(&executor,RCL_MS_TO_NS(50));
        if (rc != RCL_RET_OK && rc != RCL_RET_TIMEOUT) break;
        int64_t now=esp_timer_get_time();
        if (now>=sensor_due || now>=next) {
            if (!publish_sensors(sensors,now>=next)) break;
            sensor_due=now+200000;
        }
        if (now >= next) {
            if (rmw_uros_ping_agent(100,2) != RMW_RET_OK ||
                rcl_publish(&pub,&heartbeat,NULL) != RCL_RET_OK) break;
            ++heartbeat.data;
            next += 1000000;
        }
    }
    car_lost(ROS);
free_executor:
    if (rclc_executor_fini(&executor)) ESP_LOGW("ros","executor cleanup");
free_sensors:
    while (created>0) {
        if (rcl_publisher_fini(&sensors[--created],&node)) ESP_LOGW("ros","sensor cleanup");
    }
    if (rcl_subscription_fini(&cal,&node)) ESP_LOGW("ros","compass cleanup");
free_pub:
    if (rcl_publisher_fini(&pub,&node)) ESP_LOGW("ros","publisher cleanup");
free_sub:
    if (rcl_subscription_fini(&sub,&node)) ESP_LOGW("ros","subscriber cleanup");
free_node:
    if (rcl_node_fini(&node)) ESP_LOGW("ros","node cleanup");
done:
    if (rclc_support_fini(&support)) ESP_LOGW("ros","support cleanup");
}

static void ros_task(void *arg)
{
#if CONFIG_CAR_ROS_USB
    usb_transport_setup();
#else
    udp_setup();
#endif
    for (;;) {
#if CONFIG_CAR_ROS_USB
        if (!link_ready()) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
#else
        EventBits_t bits=xEventGroupWaitBits(wifi,BIT0|BIT1,pdFALSE,pdFALSE,portMAX_DELAY);
        if (bits & BIT1) {
            xEventGroupClearBits(wifi,BIT1);
            if (!(bits & BIT0)) {
                if (esp_wifi_connect()!=ESP_OK) xEventGroupSetBits(wifi,BIT1);
                // Leave radio time for BLE when the configured AP is unavailable.
                xEventGroupWaitBits(wifi,BIT0,pdFALSE,pdTRUE,pdMS_TO_TICKS(8000));
                continue;
            }
        }
#endif
        if (rmw_uros_ping_agent(200,1) == RMW_RET_OK) session();
#if CONFIG_CAR_ROS_USB
        // Only accept a web client between XRCE sessions.
        usb_web_listen();
#else
        vTaskDelay(pdMS_TO_TICKS(1000));
#endif
    }
}

void ros_start(void)
{
#if !CONFIG_CAR_ROS_USB
    wifi = xEventGroupCreate();
    ESP_ERROR_CHECK(wifi ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,wifi_event,NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,wifi_event,NULL));
    wifi_config_t cfg = {.sta={.ssid=CONFIG_CAR_SSID, .password=CONFIG_CAR_PASSWORD}};
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,&cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
#endif
    ESP_ERROR_CHECK(xTaskCreate(ros_task,"ros",12288,NULL,3,NULL)==pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

// Only the bundled archive refers to this adapter. Its original toolchain
// passed two 32-bit fields, whereas IDF 5 uses a 64-bit time_t.
int car_ros_clock32(int id, int32_t out[2])
{
    struct timespec ts;
    int rc = clock_gettime(id, &ts);
    if (!rc) {
        out[0] = (int32_t)ts.tv_sec;
        out[1] = (int32_t)ts.tv_nsec;
    }
    return rc;
}
