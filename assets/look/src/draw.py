#!/usr/bin/env python3
"""[UIT 0597] Draws the icon and the name: original drawings, nothing of Nintendo's in them.

usage: python3 assets/look/src/draw.py      (needs numpy, scipy, Pillow and cairocffi; writes the files below)
  assets/uit.ico, uit-256.png, uit-512.png      the icon; 48 pixels and smaller are drawn again with fewer, bolder shapes
  assets/look/name.png, name-line.png           the name, letter by letter from strokes (no font), worn at the edges
  src/host/uit_name.h                           the same name as a mask, for the in-game overlay
The two maps are map-night.svg and map-lit.svg, exported 1920 wide."""
import io, pathlib, struct
import numpy as np, cairocffi as c
from scipy.ndimage import gaussian_filter as G
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[3]
S=1024
W0=H0=1024
hx=lambda v:np.array([int(v[i:i+2],16) for i in(1,3,5)],float)
def surf(): s=c.ImageSurface(c.FORMAT_ARGB32,W0,H0); return s,c.Context(s)
def arr(s): return np.frombuffer(s.get_data(),np.uint8).reshape(H0,W0,4)[...,[2,1,0,3]].astype(float)
def over(b,l): a=l[...,3:]/255; return b*(1-a)+l[...,:3]
def nz(r,s): z=G(r.standard_normal((S,S)),s,mode='wrap'); return (z-z.mean())/z.std()
def drop(x,cx,top,r,cy):
    import math
    x.move_to(cx,top); x.curve_to(cx+r*.08,top+(cy-top)*.35,cx+r,cy-r*.75,cx+r,cy); x.arc(cx,cy,r,0,math.pi); x.curve_to(cx-r,cy-r*.75,cx-r*.08,top+(cy-top)*.35,cx,top); x.close_path()
def capsule(x,pts,w0,w1):
    n=60; t=np.linspace(0,1,n)[:,None]; p=np.array(pts,float)
    q=(1-t)**2*p[0]+2*(1-t)*t*p[1]+t*t*p[2]
    for (a,b),u in zip(q,t[:,0]): x.arc(a,b,(w0*(1-u)+w1*u)/2,0,7); x.fill()
def arm(simple=False):
    r=np.random.default_rng(3); Y,X=np.mgrid[0:S,0:S]/S
    stops=[(0,'#1f5a5c'),(.22,'#4d8a7a'),(.42,'#a9c193'),(.62,'#eadfa6'),(.85,'#cdd0a4'),(1,'#86ab98')]
    im=np.stack([np.interp(Y+.06*(X-.5),[a for a,_ in stops],[hx(v)[i] for _,v in stops]) for i in range(3)],-1)
    sun=np.exp(-(((X-.5)**2+(Y-.27)**2)/.05)); im+=(hx('#fff8d8')-im)*(sun*.8)[...,None]
    cl=G(r.standard_normal((S,S)),(12,70)); cl=(cl-cl.mean())/cl.std(); cl=np.clip((cl-.3)*.5,0,.6); im+=(hx('#f8f3d6')-im)*(cl*.6)[...,None]
    s,x=surf(); x.set_source_rgba(.98,.96,.82,.85)
    for R,w,a,b in(((250,9,2.5,7.2),(268,3.5,2.8,5.4),(268,3.5,5.9,7.0),(214,3,3.3,6.4)) if not simple else ((262,26,2.6,6.95),)):
        x.new_sub_path(); x.arc(512,298,R,a,b); x.set_line_width(w); x.stroke()
    im=over(im,arr(s))
    s,x=surf(); x.set_source_rgb(1,1,1); k=1.0 if not simple else 1.22
    # fingers: joints bend a little; thumb out to the left
    for p,a,b in((((408,640),(384,560),(352,470)),74,46),(((470,622),(462,520),(448,398)),78,46),(((540,622),(556,520),(566,390)),78,46),(((604,646),(644,560),(668,478)),70,40),(((420,760),(330,720),(262,628)),92,50)): capsule(x,p,a*k,b*k)
    capsule(x,((520,690),(520,730),(512,790)),262,214); capsule(x,((512,790),(500,900),(486,1060)),200,232)
    a=arr(s)[...,3]/255; a=np.clip((G(a,9)-.5)*14+.5,0,1)
    lx=np.clip((X-.30)/.40,0,1); col=hx('#2f6a63')*(1-lx)[...,None]+hx('#0c2b31')*lx[...,None]
    im=im*(1-a[...,None])+col*a[...,None]
    e=np.clip(a-np.roll(np.roll(a,6,1),4,0),0,1); im+=(hx('#f6ecc0')-im)*(e*.55*np.clip(1.4-X*1.3,0,1))[...,None]
    s,x=surf(); x.set_source_rgb(*hx('#d9b45e')/255)   # worked gold: rings on the fingers and the wrist
    if not simple:
        for px,py,w,an in((378,552,64,-.32),(459,508,66,-.08),(557,508,66,.09),(640,566,60,.36),(316,694,78,-.95)):
            x.save(); x.translate(px,py); x.rotate(an); x.rectangle(-w/2,-6,w,12); x.fill(); x.rectangle(-w/2,12,w,3.5); x.fill(); x.restore()
    for y0,h in(((842,17),(872,6),(890,34),(936,6)) if not simple else ((850,46),)):
        x.move_to(380,y0+6); x.curve_to(450,y0+16,550,y0+14,625,y0-4); x.line_to(625,y0+h-4); x.curve_to(550,y0+h+14,450,y0+h+16,380,y0+h+6); x.close_path(); x.fill()
    L=arr(s); L=L*a[...,None]; im=over(im,L)
    s,x=surf(); drop(x,512,168 if not simple else 110,48 if not simple else 78,290 if not simple else 268); x.set_source_rgb(1,1,1); x.fill(); t=arr(s)[...,3]/255
    im+=(hx('#17606a')-im)*(np.clip(G(t,26)*1.9,0,1)*.6)[...,None]; im+=(hx('#8ff5e6')-im)*(np.clip(G(t,12)*1.2,0,1)*.6)[...,None]
    q=np.clip((Y-.2)*7,0,1)[...,None]; im=im*(1-t[...,None])+(hx('#d9fff6')*(1-q)+hx('#5fe0d2')*q)*t[...,None]
    v=1-.42*np.clip(((X-.5)**2+(Y-.5)**2)*2.1-.28,0,1); im*=v[...,None]
    if not simple: im+=(nz(r,1.1)*2.2+nz(r,5)*2.0)[...,None]
    A=np.array(icon_mask()); return Image.fromarray(np.dstack([im.clip(0,255),A]).astype(np.uint8),'RGBA')
def icon_mask():
    s,x=surf(); R=212
    for px,py,a in((S-R,R,-np.pi/2),(S-R,S-R,0),(R,S-R,np.pi/2),(R,R,np.pi)): x.arc(px,py,R,a,a+np.pi/2)
    x.close_path(); x.set_source_rgb(1,1,1); x.fill(); return arr(s)[...,3]

# ---- the letters
def bez(*p):
    p=[np.array(q,float) for q in p]; out=[]
    for i in range(0,len(p)-1,3):
        t=np.linspace(0,1,40)[:,None]; a,b,d,e=p[i:i+4]; out.append(((1-t)**3*a+3*(1-t)**2*t*b+3*(1-t)*t*t*d+t**3*e)[(1 if i else 0):])
    return np.vstack(out)
ln=lambda a,b:np.linspace(a,b,60)*1.0
K,N=14.5,6.6   # thick, thin
def st(pts,w): return (np.array(pts,float),w)
def fl(w,a=1.7,b=1.7,n=5): return lambda t:w*(1+(a-1)*(1-t)**(n*2)+(b-1)*t**(n*2))
def pr(*kv): 
    x,y=zip(*kv); return lambda t:np.interp(t,x,y)
L={
'T':(76,[st(ln((38,3),(38,100)),fl(K,1.25,1.75)),st(ln((0,5.5),(76,5.5)),lambda t:N*(1+2.1*np.abs(2*t-1)**9))]),
'E':(58,[st(ln((10,0),(10,100)),fl(K,1.45,1.45)),st(ln((8,4),(54,4)),fl(N,1,2.9)),st(ln((8,47),(44,47)),fl(N,1,2.5)),st(ln((8,96),(58,96)),fl(N,1,3.1))]),
'A':(86,[st(ln((44,-3),(5,100)),fl(N,1.1,2.5)),st(ln((40,-6),(80,100)),fl(K,.9,1.7)),st(ln((20,69),(62,69)),fl(N*.85,1,1))]),
'R':(76,[st(ln((10,0),(10,100)),fl(K,1.45,1.75)),st(bez((8,4),(38,1),(57,8),(56,27),(55,45),(36,53),(12,52)),pr((0,N),(.3,N*1.3),(.5,K),(.72,N*1.2),(1,N*.8))),st(bez((28,51),(42,62),(56,92),(84,106)),pr((0,N*.9),(.35,K*.95),(.75,K*.95),(.95,N*1.2),(1,N*.4)))]),
'S':(58,[st(bez((52,18),(46,0),(8,-6),(8,24),(8,50),(54,46),(53,75),(52,106),(12,104),(3,78)),pr((0,N*2.3),(.07,N*.9),(.25,N*1.15),(.52,K*1.05),(.78,N*1.15),(.93,N*.9),(1,N*2.5)))]),
'U':(78,[st(bez((10,0),(10,20),(10,44),(10,62),(10,90),(24,100),(41,100),(60,100),(69,88),(69,62),(69,44),(69,20),(69,0)),pr((0,K*1.5),(.08,K),(.38,K),(.55,N*1.25),(.7,N),(.93,N),(1,N*2.4)))]),
'L':(56,[st(ln((10,0),(10,100)),fl(K,1.6,1.3)),st(ln((8,96),(56,96)),fl(N,1,3.1))]),
'I':(20,[st(ln((10,0),(10,100)),fl(K,1.6,1.6))]),
'N':(82,[st(ln((9,0),(9,100)),fl(N,1.6,2.4)),st(ln((6,-2),(73,102)),fl(K,1.3,.8)),st(ln((73,0),(73,100)),fl(N,2.4,1))]),
'C':(74,[st(bez((68,20),(60,2),(48,0),(42,0),(18,0),(5,22),(5,50),(5,80),(20,100),(44,100),(56,100),(65,92),(71,80)),pr((0,N*2.4),(.07,N*.95),(.25,N*1.3),(.5,K*1.05),(.75,N*1.3),(.93,N*.95),(1,N*2)))]),
}
KR={'TE':-3,'EA':2,'AR':-1,'RS':2,'LT':-9,'TR':-3,'RA':3,'CT':-3,'TI':-1}
def draw(x,ch,ox,oy,k):
    for p,w in L[ch][1]:
        d=np.gradient(p,axis=0); s=np.r_[0,np.cumsum(np.hypot(*np.diff(p,axis=0).T))]; t=s/s[-1]; d/=np.hypot(*d.T)[:,None]; n=np.c_[-d[:,1],d[:,0]]; ww=np.asarray(w(t))[:,None]/2
        for q in (np.vstack([p+n*ww,(p-n*ww)[::-1]]),):
            x.move_to(ox+q[0,0]*k,oy+q[0,1]*k); [x.line_to(ox+a*k,oy+b*k) for a,b in q[1:]]; x.close_path(); x.fill()
def width(t,tr): return sum((40 if ch==' ' else L[ch][0]+tr+KR.get(t[i:i+2],0)) for i,ch in enumerate(t))-tr
def mask(lines,W,H):
    s=c.ImageSurface(c.FORMAT_A8,W,H); x=c.Context(s)
    for t,ox,oy,k,tr in lines:
        for i,ch in enumerate(t):
            if ch!=' ': draw(x,ch,ox,oy,k)
            ox+=(40 if ch==' ' else L[ch][0]+tr+KR.get(t[i:i+2],0))*k
    return np.frombuffer(s.get_data(),np.uint8).reshape(H,s.get_stride())[:,:W]/255.
def wear(m,seed=4,amt=1.,k=1.):
    r=np.random.default_rng(seed); n=lambda s:(lambda z:(z-z.mean())/z.std())(G(r.standard_normal(m.shape),s*k))
    b=G(m,1.25*k); e=b+amt*(.03*n(4)+.012*n(1.4))
    chips=(n(6)+.5*n(2.2))>2.75-.8*(1-np.clip((G(m,7*k)-.5)*2,0,1)); chips=G(chips.astype(float),1.0*k)
    e=e-amt*.9*np.clip(chips*1.6-.2,0,1)
    return np.clip((e-.5)*10/np.sqrt(k)+.5,0,1)

# ---- files
def write_ico(path, images):
    """ICO with 32-bit BMP (DIB) entries for <256 and PNG for 256 (Vista+ style)."""
    entries, blobs = [], []
    for im in images:
        w, h = im.size
        if w >= 256:
            b = io.BytesIO(); im.save(b, 'PNG'); data = b.getvalue()
        else:
            px = im.tobytes('raw', 'BGRA')
            rows = [px[y*w*4:(y+1)*w*4] for y in range(h)][::-1]
            xor = b''.join(rows)
            mask_stride = ((w + 31) // 32) * 4
            alpha = im.getchannel('A').tobytes()
            mask = b''
            for y in reversed(range(h)):
                bits = bytearray(mask_stride)
                for x in range(w):
                    if alpha[y*w+x] == 0: bits[x//8] |= 0x80 >> (x % 8)
                mask += bytes(bits)
            hdr = struct.pack('<IiiHHIIiiII', 40, w, h*2, 1, 32, 0, len(xor)+len(mask), 0, 0, 0, 0)
            data = hdr + xor + mask
        entries.append((w, h, data)); blobs.append(data)
    off = 6 + 16*len(entries)
    out = struct.pack('<HHH', 0, 1, len(entries))
    for w, h, data in entries:
        out += struct.pack('<BBBBHHII', w % 256, h % 256, 0, 0, 1, 32, len(data), off)
        off += len(data)
    open(path, 'wb').write(out + b''.join(blobs))


def name(fg0, fg1):   # the big one: a small first line over TEARS
    k = 4.6; tr = 17; w = width('TEARS', tr) * k; k2 = 1.18; t = 'ULTRA INSTINCT'; w0 = width(t, 0); tr2 = (w * .80 / k2 - w0) / 13; W = int(w) + 60; H = 720
    m = np.clip(wear(mask([('TEARS', 30, 205, k, tr)], W, H), k=2.2) + wear(mask([(t, 30 + w * .1, 18, k2, tr2)], W, H), amt=.45, k=1.0), 0, 1)
    y = np.linspace(0, 1, H)[:, None, None]; col = np.array(fg0) * (1 - y) + np.array(fg1) * y; r = np.random.default_rng(2)
    col = np.broadcast_to(col, (H, W, 3)) + (G(r.standard_normal((H, W)), 2) * 22)[..., None]
    return Image.fromarray(np.dstack([col.clip(0, 255), m * 255]).astype(np.uint8), 'RGBA').resize((1000, 360), Image.LANCZOS)


def name_line():
    k = 1.6; t = 'ULTRA INSTINCT TEARS'; W = int(width(t, 24) * k) + 20; m = wear(mask([(t, 10, 12, k, 24)], W, 186), amt=.3, k=1.0)
    return Image.fromarray(np.dstack([np.ones((186, W, 3)) * np.array([238, 232, 204]), m * 255]).astype(np.uint8), 'RGBA')


def main():
    big, small = arm(), arm(True)
    for z in (256, 512): big.resize((z, z), 1).save(ROOT / f'assets/uit-{z}.png', optimize=True)
    write_ico(str(ROOT / 'assets/uit.ico'), [(small if z <= 48 else big).resize((z, z), 1) for z in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
    n = name((244, 239, 214), (214, 204, 160)); n.save(ROOT / 'assets/look/name.png'); name_line().save(ROOT / 'assets/look/name-line.png')
    b = n.getchannel('A').resize((334, 120), Image.LANCZOS).tobytes(); rows = [','.join(str(x) for x in b[i:i + 32]) for i in range(0, len(b), 32)]
    (ROOT / 'src/host/uit_name.h').write_text('''// [UIT 0597] The name as drawn on the launcher (assets/look/name.png, an original drawing), as an alpha mask for the overlay.
// Made by assets/look/src/draw.py: do not edit.
#pragma once
enum { UIT_NAME_W = 334, UIT_NAME_H = 120 };
static const unsigned char kUitName[UIT_NAME_W * UIT_NAME_H] = {
''' + ',\n'.join(rows) + '};\n')


if __name__ == '__main__':
    main()
