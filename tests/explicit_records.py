from ghx_explicit import source, encode, verify
import json
from pathlib import Path
p=Path("many.json")
s={"song":{"song":"probe","bpm":120,"notes":[{"sectionNotes":[[100.25,1,250.5]]*4097},{"changeBPM":True,"bpm":180,"sectionNotes":[]},{"sectionNotes":[[100.25,1,250.5],[100.375,2,0,"type"]]}]}}
p.write_text(json.dumps(s))
a,m=source(p)
b=encode(a,m)
verify(b,a,m)
assert len(a)==8+4099*40
for bad in (a[:-40],a[:-1]+b'X'):
    try: verify(b,bad,m)
    except ValueError: pass
    else: raise Exception("mismatch accepted")
s["song"]["notes"][0]["sectionNotes"]=[[0,1,0,"",123]]
p.write_text(json.dumps(s))
try: source(p)
except ValueError: pass
else: raise Exception("multiplier accepted")
print("4099 records OK, mismatch and multiplier rejected")
