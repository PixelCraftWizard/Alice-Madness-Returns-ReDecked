import struct,sys
class Pkg:
    def __init__(s,d):
        s.d=d; p=8
        s.hdr,=struct.unpack_from('<i',d,p);p+=4
        n,=struct.unpack_from('<i',d,p);p+=4; s.folder=d[p:p+n]; p+=n
        s.flags,s.nn,s.no,s.ne,s.eo,s.ni,s.io,s.do=struct.unpack_from('<I7i',d,p);p+=32
        s.names=[]; q=s.no
        for i in range(s.nn):
            l,=struct.unpack_from('<i',d,q);q+=4
            if l<0: nm=d[q:q-2*l].decode('utf-16le')[:-1]; q+=-2*l
            else: nm=d[q:q+l-1].decode('latin1'); q+=l
            q+=8; s.names.append(nm)
        s.imports=[]; q=s.io
        for i in range(s.ni):
            cp,_,cn,_,outer,on,onum=struct.unpack_from('<7i',d,q); q+=28
            s.imports.append((s.names[cn],outer,s.names[on]))
        s.exports=[]; q=s.eo
        for i in range(s.ne):
            ci,si,oi,on,onum,ai=struct.unpack_from('<6i',d,q);q+=24
            of,=struct.unpack_from('<Q',d,q);q+=8
            ss,so,ef,nc=struct.unpack_from('<iiIi',d,q);q+=16+4*nc+16+4
            s.exports.append(dict(cls=ci,outer=oi,name=s.names[on]+('' if onum==0 else '_%d'%(onum-1)),size=ss,off=so))
    def objname(s,i):
        if i>0: return s.exports[i-1]['name']
        if i<0: return s.imports[-i-1][2]
        return 'None'
    def clsname(s,e): return s.objname(e['cls']) if e['cls'] else 'Class'
    def path(s,i):
        parts=[]
        while i:
            if i>0: e=s.exports[i-1]; parts.append(e['name']); i=e['outer']
            else: im=s.imports[-i-1]; parts.append(im[2]); i=im[1]
        return '.'.join(reversed(parts))
if __name__=='__main__':
    P=Pkg(open(sys.argv[1],'rb').read())
    print(P.nn,P.ne,P.ni)
    import re
    pat=re.compile(sys.argv[2])
    for i,e in enumerate(P.exports):
        if pat.search(e['name']): print(i+1,P.clsname(e),P.path(i+1),e['size'],hex(e['off']))
