import numpy as np, colorsys, sys, json
from PIL import Image
def ramp(hexc):
    r,gg,b=[int(hexc[i:i+2],16)/255 for i in (1,3,5)]
    h,l,s=colorsys.rgb_to_hls(r,gg,b)
    def c(dl,ds=0):
        L=max(0,min(1,l+dl)); S=max(0,min(1,s+ds))
        return tuple(int(v*255) for v in colorsys.hls_to_rgb(h,L,S))
    return [(0,0,0,0),c(-0.30)+(255,),c(-0.17)+(255,),c(-0.08)+(255,),c(0)+(255,),c(0.07)+(255,),c(0.15)+(255,),c(-0.22)+(255,)]
