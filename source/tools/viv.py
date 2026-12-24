import struct, sys
def lst(path):
    d=open(path,'rb').read()
    magic=d[:4]
    if magic not in (b'BIGF',b'BIG4',b'BIGH',b'BIG '):
        return magic, []
    n=struct.unpack('>I',d[8:12])[0]; p=16; out=[]
    for i in range(n):
        off,sz=struct.unpack('>II',d[p:p+8]); p+=8
        e=d.index(b'\0',p); name=d[p:e].decode('latin1'); p=e+1
        out.append((name,off,sz))
    return magic,out
if __name__=='__main__':
    for f in sys.argv[1:]:
        m,o=lst(f); print('==',f,m,len(o))
        for x in o[:40]: print('  ',x)
