import struct
def parse(b):
    L=b.index(b'LOCL'); 
    cnt=struct.unpack('<I',b[L+12:L+16])[0]
    offs=struct.unpack('<%dI'%cnt,b[L+16:L+16+4*cnt])
    strs=[]
    for o in offs:
        p=L+o; e=p
        while b[e:e+2]!=b'\0\0': e+=2
        strs.append(b[p:e].decode('utf-16le','replace'))
    T=b.index(b'LOCT')
    pairs=[]; p=T+8
    while p < L-8 and b[p:p+4] != b'LOCL':
        h,i=struct.unpack('<II',b[p:p+8]); pairs.append((h,i)); p+=8
    return strs,pairs
if __name__=='__main__':
    b=open('/tmp/cmusen.loc','rb').read()
    s,p=parse(b); print(len(s),len(p))
    m={h:i for h,i in p}
    for h in (0x51C0DC07,0x6C64A0BB,0x350DBDD3,0xA548BBA1,0xa6c19964,0x9ec1a699 ,0xa2604fe0):
        print(hex(h), s[m[h]] if h in m and m[h]<len(s) else None)
    print(s[:10])
