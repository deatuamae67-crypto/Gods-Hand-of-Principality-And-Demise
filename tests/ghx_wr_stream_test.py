from io import BytesIO
from ghx_wr_stream import frames, write, verify, ROWS

source = (b'{"song":"probe","keyCount":1024,"bpm":120}\n{}\n'
          + b'[100,2047,0]\n'*(ROWS+1)
          + b'{"changeBPM":true,"bpm":180}\n{}\n[100.125,0,1]\n')
out = BytesIO()
write(frames(BytesIO(source)), out)
data = out.getvalue()
assert verify(BytesIO(data), frames(BytesIO(source))) == ROWS+2
for archive, ref in [(data[:-1],source), (data+b'x',source),
                     (data,source.replace(b'2047', b'2046',1)),
                     (data,source.replace(b'2047', b'2048',1))]:
    try:
        verify(BytesIO(archive), frames(BytesIO(ref)))
    except ValueError:
        continue
    raise AssertionError("invalid input accepted")
