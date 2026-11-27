import zlib,struct,glob,sys
def png(src,dst,scale=2):
    d=open(src,'rb').read(); i=d.index(b'255\n')+4; w,h=320,240
    px=d[i:]; rows=[]
    for y in range(h):
        row=bytearray()
        for x in range(w):
            p=px[(y*w+x)*3:(y*w+x)*3+3]; row+=p*scale
        for _ in range(scale): rows.append(b'\0'+bytes(row))
    raw=b''.join(rows)
    def ch(t,dd): c=struct.pack('>I',len(dd))+t+dd; return c+struct.pack('>I',zlib.crc32(t+dd)&0xffffffff)
    open(dst,'wb').write(b'\x89PNG\r\n\x1a\n'+ch(b'IHDR',struct.pack('>IIBBBBB',w*scale,h*scale,8,2,0,0,0))+ch(b'IDAT',zlib.compress(raw))+ch(b'IEND',b''))
for f in glob.glob('*.ppm'): png(f,f[:-4]+'.png')
