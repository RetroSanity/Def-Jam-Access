def unrefpack(s):
    i=0
    hdr=(s[0]<<8)|s[1]; i=2
    if hdr & 0x8000: size=int.from_bytes(s[i:i+4],'big'); i+=4
    else: size=int.from_bytes(s[i:i+3],'big'); i+=3
    if hdr & 0x0100: i+= (4 if hdr&0x8000 else 3)
    out=bytearray()
    while i < len(s):
        b0=s[i]
        if b0 < 0x80:
            b1=s[i+1]; i+=2
            n=b0&3; out+=s[i:i+n]; i+=n
            ln=((b0&0x1c)>>2)+3; off=((b0&0x60)<<3)+b1+1
        elif b0 < 0xC0:
            b1,b2=s[i+1],s[i+2]; i+=3
            n=b1>>6; out+=s[i:i+n]; i+=n
            ln=(b0&0x3f)+4; off=((b1&0x3f)<<8)+b2+1
        elif b0 < 0xE0:
            b1,b2,b3=s[i+1],s[i+2],s[i+3]; i+=4
            n=b0&3; out+=s[i:i+n]; i+=n
            ln=((b0&0x0c)<<6)+b3+5; off=((b0&0x10)<<12)+(b1<<8)+b2+1
        elif b0 < 0xFC:
            i+=1; n=((b0&0x1f)<<2)+4; out+=s[i:i+n]; i+=n; continue
        else:
            i+=1; n=b0&3; out+=s[i:i+n]; i+=n; break
        for _ in range(ln): out.append(out[-off])
    return bytes(out)
