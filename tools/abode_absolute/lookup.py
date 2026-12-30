"""Read actual 16-byte GHX6ABS1 records from their Zstandard frames."""
import bisect, ctypes as C, ctypes.util, hashlib, json, struct, sys
from pathlib import Path
path=Path(__file__).resolve().parents[2]/'modpacks/abode-explicit/data/abode-of-the-dead/abode-of-the-dead-every-note-absolute.ghx'
def check(v):
    if not v: raise ValueError('invalid file or index')
check(path.stat().st_size<100000000 and hashlib.sha256(path.read_bytes()).hexdigest()=='70eaea88e36aa67932adab1985f0cf9823001616b3bedfcef535d3454b303c6f')
z=C.CDLL(C.util.find_library('zstd') or 'libzstd.so.1')
size=z.ZSTD_findFrameCompressedSize
size.restype=C.c_size_t
size.argtypes=[C.c_void_p,C.c_size_t]
dec=z.ZSTD_decompress
dec.restype=C.c_size_t
dec.argtypes=[C.c_void_p,C.c_size_t,C.c_void_p,C.c_size_t]
def frame(data,idx):
    base=C.cast(C.c_char_p(data),C.c_void_p).value
    off=0
    for _ in range(idx+1):
        left=len(data)-off
        length=size(base+off,left)
        check(0<length<=left)
        off+=length
    buf=C.create_string_buffer(8000000)
    n=dec(buf,len(buf),base+off-length,length)
    check(0<n<=len(buf))
    return buf[:n]
with path.open('rb') as f:
    check(f.read(8)==b'GHX6ABS1')
    pages=[]
    while True:
        n,=struct.unpack('<I',f.read(4))
        if not n:break
        check(n<=9000000)
        pages.append((f.tell(),n));f.seek(n,1)
    check(not f.read(1))
    def read(i):
        start,n=pages[i];f.seek(start)
        return frame(f.read(n),0)
    meta=json.loads(read(0))
    starts=list(map(int,meta['starts']))
    for arg in sys.argv[1:] or ['0','5000000000000000000','9999999999999999999']:
        i=int(arg);check(0<=i<10**19)
        raw=read(1+(i>>50))
        for shift,mask in [(40,1023),(28,4095),(16,4095)]:
            raw=frame(raw,(i>>shift)&mask)
        t,lane,d,kind,alt,res=struct.unpack_from('<dBfBBB',raw,16*(i&65535))
        check(res==0)
        print(i,'section',bisect.bisect_right(starts,i)-1,'ms',t,'lane',lane,'hold',d,'type',kind,'alt',alt)
