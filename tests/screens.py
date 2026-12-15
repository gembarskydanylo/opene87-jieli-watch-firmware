from pathlib import Path
import zlib,struct
def chunk(t,d):
    return struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))
Path('preview').mkdir(exist_ok=True)
for path in Path('build/host').glob('*.ppm'):
    _,data=path.read_bytes().split(b'\n',1)
    assert len(data)==360*360*3
    rows=b''.join(b'\0'+data[i:i+1080] for i in range(0,len(data),1080))
    Path('preview',path.stem+'.png').write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',360,360,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(rows))+chunk(b'IEND',b''))
