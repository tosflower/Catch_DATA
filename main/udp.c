#include "car.h"
#include <time.h>
#include "lwip/sockets.h"
#include "rmw_microros/rmw_microros.h"
#include "esp_err.h"

#if !CONFIG_CAR_ROS_USB
// A ping may open a separate transport while a ROS session is active.
static bool udp_close(struct uxrCustomTransport *t)
{
    if (t->args) close((int)(intptr_t)t->args - 1);
    t->args = NULL;
    return true;
}

static bool udp_open(struct uxrCustomTransport *t)
{
    struct sockaddr_in dst = {.sin_family=AF_INET,.sin_port=htons(CONFIG_CAR_PORT)};
    if (inet_pton(AF_INET, CONFIG_CAR_AGENT, &dst.sin_addr) != 1) return false;
    int fd = socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    if (fd < 0) return false;
    if (connect(fd,(struct sockaddr *)&dst,sizeof(dst)) != 0) {
        close(fd);
        return false;
    }
    t->args = (void *)(intptr_t)(fd + 1);
    return true;
}

static size_t udp_write(struct uxrCustomTransport *t, const uint8_t *buf, size_t n, uint8_t *err)
{
    int rc = send((int)(intptr_t)t->args - 1,buf,n,0);
    *err = rc < 0;
    return rc < 0 ? 0 : (size_t)rc;
}

static size_t udp_read(struct uxrCustomTransport *t, uint8_t *buf, size_t n, int ms, uint8_t *err)
{
    int fd = (int)(intptr_t)t->args - 1;
    struct pollfd p = {.fd=fd,.events=POLLIN};
    int rc = poll(&p,1,ms > 0 ? ms : 0);
    if (rc > 0) rc = (p.revents & POLLIN) ? recv(fd,buf,n,MSG_DONTWAIT) : -1;
    *err = rc < 0;
    return rc < 0 ? 0 : (size_t)rc;
}

void udp_setup(void)
{
    ESP_ERROR_CHECK(rmw_uros_set_custom_transport(false,NULL,udp_open,udp_close,udp_write,udp_read)
                    == RMW_RET_OK ? ESP_OK : ESP_FAIL);
}

#endif
