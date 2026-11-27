import struct,sys,zlib
sys.path.insert(0, __import__('os').path.dirname(__file__))
from upkparse import Pkg
def props(P,b):
    q=0; out={}
    while True:
        ni,_=struct.unpack_from('<ii',b,q); q+=8; n=P.names[ni]
        if n=='None': return out,q
        ti,_,sz,ai=struct.unpack_from('<iiii',b,q); q+=16; t=P.names[ti]
        if t=='StructProperty': q+=8
        if t=='BoolProperty': v=b[q]; q+=1
        elif t=='ByteProperty': en=P.names[struct.unpack_from('<i',b,q)[0]]; q+=8; v=P.names[struct.unpack_from('<i',b,q)[0]] if sz==8 else b[q]; q+=sz
        else: v=b[q:q+sz]; q+=sz
        if t=='IntProperty': v=struct.unpack('<i',v)[0]
        if t=='NameProperty': v=P.names[struct.unpack_from('<i',v)[0]]
        out[n]=v
def mips(b,q):
    q+=4  # net index? 
    res=[]
    # scan for bulk headers
    return res
def rgb565(c): return ((c>>11&31)*255//31,(c>>5&63)*255//63,(c&31)*255//31)
def dxt(data,w,h,fmt):
    px=bytearray(w*h*4); q=0; bs=16 if fmt!='PF_DXT1' else 8
    for by in range(0,h,4):
        for bx in range(0,w,4):
            blk=data[q:q+bs]; q+=bs
            if fmt=='PF_DXT1': ab=None; cb=blk
            else: ab=blk[:8]; cb=blk[8:]
            c0,c1,idx=struct.unpack_from('<HHI',cb)
            p0,p1=rgb565(c0),rgb565(c1)
            if c0>c1 or fmt!='PF_DXT1':
                cols=[p0,p1,tuple((2*a+b)//3 for a,b in zip(p0,p1)),tuple((a+2*b)//3 for a,b in zip(p0,p1))]; ca=[255]*4
            else:
                cols=[p0,p1,tuple((a+b)//2 for a,b in zip(p0,p1)),(0,0,0)]; ca=[255,255,255,0]
            if fmt=='PF_DXT5':
                a0,a1=ab[0],ab[1]; ai=int.from_bytes(ab[2:8],'little')
                al=[a0,a1]+([((6-i)*a0+(i+1)*a1)//7 for i in range(6)] if a0>a1 else [((4-i)*a0+(i+1)*a1)//5 for i in range(4)]+[0,255])
            for i in range(16):
                x,y=bx+i%4,by+i//4
                if x>=w or y>=h: continue
                ci=idx>>(2*i)&3; r,g,bb=cols[ci]; a=ca[ci]
                if fmt=='PF_DXT5': a=al[ai>>(3*i)&7]
                elif fmt=='PF_DXT3': a=(int.from_bytes(ab,'little')>>(4*i)&15)*17
                o=(y*w+x)*4; px[o:o+4]=bytes((r,g,bb,a))
    return px
def png(path,w,h,px):
    raw=b''.join(b'\0'+bytes(px[y*w*4:(y+1)*w*4]) for y in range(h))
    def ch(t,d): return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
    open(path,'wb').write(b'\x89PNG\r\n\x1a\n'+ch(b'IHDR',struct.pack('>IIBBBBB',w,h,8,6,0,0,0))+ch(b'IDAT',zlib.compress(raw))+ch(b'IEND',b''))
def find_tex(P,name):
    for i,e in enumerate(P.exports):
        if e['name']==name and P.clsname(e)=='Texture2D': return e
def load(P,name):
    e=find_tex(P,name); b=P.d[e['off']:e['off']+e['size']]
    pr,q=props(P,b[4:]); q+=4
    w,h=pr.get('SizeX'),pr.get('SizeY'); fmt=pr.get('Format','PF_DXT1')
    need=(max(w,4)//4)*(max(h,4)//4)*(8 if fmt=='PF_DXT1' else 16)
    # find bulk header with element count == need
    for k in range(q,len(b)-16):
        fl,cnt,sod,ood=struct.unpack_from('<Iiii',b,k)
        if cnt==need and sod==need:
            return dict(e=e,w=w,h=h,fmt=fmt,dataoff=e['off']+k+16,data=b[k+16:k+16+need],props=pr)
    raise Exception('no mip '+name+str(pr))
if __name__=='__main__':
    P=Pkg(open(sys.argv[1],'rb').read())
    for n in sys.argv[3:]:
        t=load(P,n); print(n,t['w'],t['h'],t['fmt'],hex(t['dataoff']),{k:v for k,v in t['props'].items() if not isinstance(v,bytes)})
        png(f"{sys.argv[2]}/{n}.png",t['w'],t['h'],dxt(t['data'],t['w'],t['h'],t['fmt']))
