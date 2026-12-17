#!/usr/bin/env python3
"""Large strict GHXO v5 occurrence census, aligned layout, and GHO3 sidecar."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import struct
import subprocess
import time
from ghx_research_gate import digest,run

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--engine",required=True,type=Path)
    p.add_argument("--out",required=True,type=Path)
    p.add_argument("--notes",type=int,choices=(1000000,10000000,100000000),default=100000000)
    p.add_argument("--case",choices=("alternating","ternary","mixed"),required=True)
    p.add_argument("--layout",choices=("aligned","legacy"),required=True)
    a=p.parse_args()
    root=a.out.resolve();root.mkdir(parents=True)
    editor=a.engine.resolve()/"ghx-edit";binary=a.engine.resolve()/"ghx-embedded-ordinal-research-test"
    report=dict(status="incomplete",case=a.case,notes=a.notes,rows=[])
    n=a.notes
    target=(4 if a.case=="mixed" else 7)<<20
    source_target=target if a.layout=="aligned" else 8<<20
    report.update(layout=a.layout,source_block_target=source_target)
    def call(*args,query=""):
        r=subprocess.run([str(binary),*map(str,args)],input=query,text=True,capture_output=True,timeout=18000)
        if r.returncode:raise RuntimeError(r.stderr[-2000:])
        return r.stdout.splitlines()
    def note(i):
        if a.case=="alternating":s=i%2
        elif a.case=="ternary":s=i%3
        else:s=i%2 if (i//65536)%2==0 else 2+((i*2654435761 ^ (i>>5))%1024)
        return b"[%d,1,0]"%s
    def save():
        (root/"report.json").write_text(json.dumps(report,indent=2)+"\n")
    try:
        src=root/"source.json";h=hashlib.sha256();raw_bytes=0
        with src.open("wb") as out:
            out.write(b'{"song":{"notes":[{"sectionNotes":[')
            for i in range(n):
                b=note(i)
                if i:out.write(b",")
                out.write(b)
                record=struct.pack("<II",0,len(b))+b;h.update(record);raw_bytes+=len(record)
            out.write(b"]}]}}")
        expected=h.hexdigest()
        report.update(record_sha256=expected,source_json_bytes=src.stat().st_size,raw_record_bytes=raw_bytes)
        source=root/"source.ghx"
        run(editor,"--max-notes",n,src,"import-json",source,"--profile","fast",
            "--block-size",source_target,"--page-rows",16,"--compact-blocks",timeout=18000)
        before=digest(source)
        report.update(source_archive_sha256=before,source_archive_bytes=source.stat().st_size)
        save();src.unlink()
        rng=random.Random(92173)
        ordinals=sorted(set([0,n-1,255,256,16383,16384,65535,65536]+[rng.randrange(n) for _ in range(128)]))
        for target in (target,):
            for local in (65536,):
                for version in (5,):
                    dest=root/"trial.ghxo"
                    start=time.perf_counter()
                    f=call(f"--embed-v{version}",source,dest,4096,local,n,target)[0].split()
                    build_seconds=time.perf_counter()-start
                    count,blocks,prefix,index,total=map(int,f[:5])
                    if count!=n or f[5]!=expected or total!=dest.stat().st_size or total!=prefix+index+24:
                        raise RuntimeError("strict physical identity")
                    start=time.perf_counter()
                    audit=call("--audit-ghxo",dest,n);s=audit[0].split();ex=audit[1].split()
                    if s[0]!="audit" or s[-1]!=expected or ex[0]!="explicit":
                        raise RuntimeError("strict audit header")
                    an,ab,ar,ap,ah,am,ai,at,az,ix=map(int,s[1:-1])
                    ids,bits,packed,pages,directory,dictionary,header=map(int,ex[1:])
                    widths={int(r.split()[1]):int(r.split()[2]) for r in audit if r.startswith("width ")}
                    codecs=[list(map(int,r.split()[1:])) for r in audit if r.startswith("codec ")]
                    if (an,ab,ar,ai,at,az)!=(n,blocks,raw_bytes,index,24,total) or ap+ah+am!=prefix:
                        raise RuntimeError("strict physical accounting")
                    if ids!=n or bits<n or sum(widths.values())!=n or sum(w*c for w,c in widths.items())!=bits:
                        raise RuntimeError("strict ID accounting")
                    allowed={54} if version==3 else {54,55} if version==4 else {54,55,56}
                    if pages+directory+dictionary+header!=ap or packed*8<bits or any(c[0] not in allowed for c in codecs) or [sum(c[j] for c in codecs) for j in range(1,6)]!=[blocks,n,raw_bytes,ap,ah]:
                        raise RuntimeError("strict component accounting")
                    if a.case=="alternating" and bits!=n:raise RuntimeError("binary one-bit IDs")
                    if a.case=="ternary" and bits!=2*n:raise RuntimeError("ternary two-bit IDs")
                    lines=call(dest,n,query=" ".join(map(str,ordinals)))
                    if lines[0]!=f"{version} {n} {expected}" or len(lines)!=len(ordinals)+1:
                        raise RuntimeError("strict native identity")
                    for i,line in zip(ordinals,lines[1:]):
                        if int(line.split()[-2])!=0 or bytes.fromhex(line.split()[-1])!=note(i):
                            raise RuntimeError("strict ordinal inverse")
                    if digest(source)!=before:raise RuntimeError("strict source changed")
                    row=dict(version=version,codec_counts={c[0]:c[1] for c in codecs},raw_target=target,local_stride=local,global_stride=4096,notes=n,blocks=blocks,
                             explicit_ids=ids,logical_id_bits=bits,logical_bits_per_note=bits/n,packed_id_bytes=packed,
                             stored_page_bytes=pages,explicit_directory_bytes=directory,explicit_dictionary_bytes=dictionary,
                             explicit_header_bytes=header,frame_header_bytes=ah,prefix_other_bytes=am,index_bytes=index,
                             trailer_bytes=24,payload_bytes=ap,total_bytes=total,physical_bits_per_note=8*total/n,
                             width_counts=widths,build_seconds=build_seconds,verify_seconds=time.perf_counter()-start,
                             ordinal_samples=len(ordinals),record_sha256=expected,archive_sha256=digest(dest))
                    if any(c[0]!=56 for c in codecs):raise RuntimeError("GHE6-only census")
                    proof=call("--verify-individual-notes",dest,n,expected)[0].split()
                    if proof[0]!="individual" or proof[-1]!=expected:
                        raise RuntimeError("strict occurrence proof")
                    pv,pn,pi,pb,pp,pg,pk,pt=map(int,proof[1:-1])
                    if (pv,pn,pi,pb,pp,pk,pt)!=(5,n,n,bits,packed,blocks,total) or pg<blocks:
                        raise RuntimeError("strict measured ID census")
                    row["verified_id_pages"]=pg
                    row["measured_explicit_ids"]=pi
                    side=root/"compact.gho3"
                    start=time.perf_counter()
                    f=list(map(int,call("--write-gho3",dest,side,n)[0].split()))
                    entries,ipages,ih,ip,idb,isz=f
                    if entries!=(n+4095)//4096 or ipages!=(entries+255)//256 or isz!=side.stat().st_size or isz!=ih+ip+idb+32:
                        raise RuntimeError("GHO3 physical census")
                    if list(map(int,call("--verify-gho3",dest,side,n)[0].split()))!=f:
                        raise RuntimeError("GHO3 independent invocation")
                    hypothetical=prefix+isz+24
                    row.update(gho3_sidecar_bytes=isz,gho3_header_bytes=ih,gho3_page_bytes=ip,
                               gho3_directory_bytes=idb,gho3_footer_bytes=32,gho3_entries=entries,gho3_pages=ipages,
                               gho3_sha256=digest(side),gho3_seconds=time.perf_counter()-start,
                               gho3_index_saved_bytes=index-isz,hypothetical_replacement_bytes=hypothetical,
                               hypothetical_replacement_bits_per_note=8*hypothetical/n,
                               gho3_embedded_archive_published=False)
                    if digest(source)!=before or digest(dest)!=row["archive_sha256"]:
                        raise RuntimeError("strict immutable source identity")
                    report["rows"].append(row);print(json.dumps(row),flush=True);save()
        report["best"]=min(report["rows"],key=lambda r:r["total_bytes"])
        report["status"]="passed";source.unlink()
    except Exception as exc:
        report["error"]=str(exc);raise
    finally:
        save()
if __name__=="__main__":main()
