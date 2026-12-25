"""手机 GPS 与高德边界。与星途 GNSS mobile/src/geo/geo.ts 采用相同的近似变换。"""
from math import sin, cos, pi, radians, sqrt
from pilot import point


def gcj(raw):
    lon, lat = point(raw)
    if not (72.004 <= lon <= 137.8347 and .8293 <= lat <= 55.8271):
        return lon, lat
    x,y = lon-105, lat-35
    common = (20*sin(6*x*pi)+20*sin(2*x*pi))*2/3
    dy = -100+2*x+3*y+.2*y*y+.1*x*y+.2*sqrt(abs(x))+common
    dy += (20*sin(y*pi)+40*sin(y*pi/3)+160*sin(y*pi/12)+320*sin(y*pi/30))*2/3
    dx = 300+x+2*y+.1*x*x+.1*x*y+.1*sqrt(abs(x))+common
    dx += (20*sin(x*pi)+40*sin(x*pi/3)+150*sin(x*pi/12)+300*sin(x*pi/30))*2/3
    ee, a = .006693421622965943, 6378245
    r = radians(lat)
    m = 1-ee*sin(r)**2
    return (lon+dx*180*sqrt(m)/(a*cos(r)*pi),
            lat+dy*180*m*sqrt(m)/(a*(1-ee)*pi))


def wgs(raw):
    lon, lat = point(raw)
    x,y = lon,lat
    for _ in range(6):
        u,v = gcj((x,y))
        x,y = x+lon-u,y+lat-v
        if max(abs(u-lon),abs(v-lat))<1e-9:
            break
    return point((x,y))
