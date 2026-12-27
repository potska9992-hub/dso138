import sys,numpy as np
from PIL import Image
def load(f): return np.fromfile(f,'<u2').reshape(240,320)
def rgb(a):
    # у заводской красный в младших битах
    r=(a&31)<<3; g=((a>>5)&63)<<2; b=(a>>11)<<3
    return np.dstack([r|r>>5,g|g>>6,b|b>>5]).astype('u1')
if __name__=='__main__':
    fs=sys.argv[2:];w=2
    im=[rgb(load(f)) for f in fs]
    while len(im)%w: im.append(im[0]*0)
    rows=[np.hstack([np.pad(x,((2,2),(2,2),(0,0)),constant_values=128) for x in im[i:i+w]]) for i in range(0,len(im),w)]
    Image.fromarray(np.vstack(rows)).save(sys.argv[1])
