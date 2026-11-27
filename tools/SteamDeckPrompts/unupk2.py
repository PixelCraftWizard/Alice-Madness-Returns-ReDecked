import sys, struct, ctypes
L=ctypes.CDLL('liblzo2.so.2')
def lzo(src,n):
    o=ctypes.create_string_buffer(n); m=ctypes.c_ulong(n)
    r=L.lzo1x_decompress_safe(src,ctypes.c_ulong(len(src)),o,ctypes.byref(m),None)
    if r!=0: raise Exception(r)
    return o.raw[:m.value]
d=open(sys.argv[1],'rb').read()
# find chunk table: search the header for (coff == first TAG pos) pattern
first=d.find(b'\xc1\x83\x2a\x9e',4)
i=d.find(struct.pack('<I',first),0,first)
tbl=i-8
n=struct.unpack_from('<I',d,tbl-4)[0]
out=bytearray(d[:struct.unpack_from('<I',d,tbl)[0]])
for k in range(n):
    uo,us,co,cs=struct.unpack_from('<iiii',d,tbl+16*k)
    p=co+16; _,bs,ccs,uus=struct.unpack_from('<Iiii',d,co)
    blocks=[];t=0
    while t<uus:
        bc,bu=struct.unpack_from('<ii',d,p);p+=8;blocks.append((bc,bu));t+=bu
    if len(out)<uo: out+=b'\0'*(uo-len(out))
    buf=bytearray()
    for bc,bu in blocks:
        try: buf+=(d[p:p+bc] if bc==bu else lzo(d[p:p+bc],bu))
        except Exception as e: print("fail chunk",k,"block",len(buf)//131072,bc,bu,d[p:p+8].hex()); buf+=b"\0"*bu
        p+=bc
    out[uo:uo+len(buf)]=buf
open(sys.argv[2],'wb').write(out); print(n,'chunks',len(out))
