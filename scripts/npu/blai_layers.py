import struct
T={(1,0,0):'CONV',(1,1,0):'ROUTE_CONV',(1,0,1):'CONV_MAX',(0,0,1):'MAXPOOL',(0,1,0):'ROUTE',(0,1,1):'ROUTE_MAX'}
def layers(path):
    d=open(path,'rb').read(); h=struct.unpack('<8I',d[:32])
    off=32+h[0]+h[1]+h[2]; npu=d[off:off+h[4]]
    bias=d[off+h[4]:off+h[4]+h[5]]; w=d[off+h[4]+h[5]:off+h[4]+h[5]+h[6]]
    out=[]; ext=None; halts=[]
    for i in range(0,len(npu),16):
        v=int.from_bytes(npu[i:i+16],'little'); b=lambda o,n:(v>>o)&((1<<n)-1)
        if b(0,1) and b(127,1): halts.append(npu[i:i+16]); continue
        if b(0,1): ext=dict(stride=b(85,3)+1,dil=b(88,3)+1,g=b(37,12),raw=npu[i:i+16]); continue
        t=(b(100,2),b(99,1),b(98,1)); tn=T.get(t,'SHORTCUT' if b(100,2)==2 else 'MATMUL' if b(100,2)==3 else str(t))
        out.append(dict(i=i,t=tn,w=b(1,12),h=b(13,12),c=b(25,12),cn=b(37,12),oc=b(49,12),k=b(91,3),act=b(94,5),
            fd=b(61,5),fw=b(66,5),fb=b(71,5),fo=b(86,5),inm=b(102,5),out=b(112,5),ext=ext,raw=npu[i:i+16],halt=b(127,1)))
        ext=None
    layers.halts=halts
    return h,out,bias,w
