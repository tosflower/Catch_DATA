#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <ctype.h>

// A name may be in a separate scan response, without any service list.
static inline bool pad_v3_ad(const uint8_t *p, size_t len)
{
    static const char name[]="GAMEPADPLUSV3";
    while (len && p[0] && p[0]<len) {
        size_t count=p[0]+1;
        if (p[1]==0x08 || p[1]==0x09) {
            size_t n=count-2;
            while (n && (p[n+1]==0 || p[n+1]==' ')) --n;
            size_t j=0;
            for (size_t i=0;i<n;i++) {
                uint8_t ch=p[2+i];
                if (ch==' ') continue;
                if (j>=sizeof(name)-1 || toupper(ch)!=name[j]) {
                    j=0;
                    break;
                }
                ++j;
            }
            if (j==sizeof(name)-1) return true;
        }
        len-=count;
        p+=count;
    }
    return false;
}
