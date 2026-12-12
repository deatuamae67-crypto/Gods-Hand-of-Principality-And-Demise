#!/usr/bin/env python3
"""Verify strict GHXO v3/GHE4 physical archives against independent Python."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import struct
import subprocess
import sys
from ghx_research_gate import digest,run

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--engine",required=True,type=Path)
    p.add_argument("--upstream",required=True,type=Path)
    p.add_argument("--out",required=True,type=Path)
    a=p.parse_args()
    sys.path.insert(0,str(a.upstream.resolve()))
    import explicit_ordinal_research as v3
    import compact_explicit_header_research as h6
    import compact_explicit_dictionary_research as d5
    import explicit_id_audit_research as strict
    root=a.out.resolve();root.mkdir(parents=True)
    editor=a.engine.resolve()/"ghx-edit";binary=a.engine.resolve()/"ghx-embedded-ordinal-research-test"
    report={"status":"incomplete","rows":[]}
    def call(*args,query="",ok=True):
        r=subprocess.run([str(binary),*map(str,args)],input=query,text=True,capture_output=True,timeout=900)
        if r.returncode!=(0 if ok else 1):raise RuntimeError(f"native result {r.returncode}: {r.stderr[-2000:]}")
        return r.stdout.splitlines()
    try:
        rng=random.Random(92173)
        for k,n in ((1,4097),(2,8193),(3,4097),(257,5000),(4097,4097)):
            folder=root/f"k{k}";folder.mkdir()
            notes=[b"[%d,1,0]"%(i%k) for i in range(n)]
            expected=hashlib.sha256(b"".join(struct.pack("<II",0,len(b))+b for b in notes)).hexdigest()
            src=folder/"source.json";src.write_bytes(b'{"song":{"notes":[{"sectionNotes":['+b",".join(notes)+b']}]}}')
            archive=folder/"source.ghx"
            run(editor,"--max-notes",n,src,"import-json",archive,"--profile","fast",
                "--block-size",8388608,"--page-rows",16,"--compact-blocks",timeout=900)
            before=digest(archive)
            for stride in (256,65536):
                dest=folder/f"explicit-{stride}.ghxo"
                v3.build(archive,dest,4096,stride,n)
                with v3.View(dest,n) as view:
                    oracle=view.audit(expected)
                    if oracle["actual_notes"]!=n or oracle["explicit_ids"]!=n:raise RuntimeError("Python explicit accounting")
                rows=call("--audit-ghxo",dest,n);f=rows[0].split()
                if f[0]!="audit" or f[-1]!=expected or int(f[1])!=n or int(f[9])!=dest.stat().st_size:
                    raise RuntimeError("native physical audit")
                ex=rows[1].split()
                keys=("explicit_ids","logical_id_bits","packed_id_bytes","stored_page_bytes","directory_bytes","dictionary_bytes","header_bytes")
                if ex[0]!="explicit" or dict(zip(keys,map(int,ex[1:])))!={key:oracle[key] for key in keys}:
                    raise RuntimeError("native explicit accounting differs")
                widths={int(r.split()[1]):int(r.split()[2]) for r in rows if r.startswith("width ")}
                if widths!=oracle["width_counts"]:raise RuntimeError("width accounting")
                if any(r.split()[1]!="54" for r in rows if r.startswith("codec ")):raise RuntimeError("nonexplicit tag")
                ordinals=list(range(n)) if k<=3 else sorted({0,n-1,*[rng.randrange(n) for _ in range(128)]})
                query=" ".join(map(str,ordinals))
                actual=call(dest,n,query=query);fallback=call(dest,n,0,query=query)
                if actual!=fallback or actual[0]!=f"3 {n} {expected}" or len(actual)!=len(ordinals)+1:
                    raise RuntimeError("native explicit lookup identity")
                for i,line in zip(ordinals,actual[1:]):
                    if int(line.split()[-2])!=0 or bytes.fromhex(line.split()[-1])!=notes[i]:
                        raise RuntimeError("native explicit ordinal")
                bad=folder/"bad.ghxo";wire=dest.read_bytes()
                for damage in (wire[:-1],wire[:-20]+struct.pack("<I",2)+wire[-16:],wire+b"\0"):
                    bad.write_bytes(damage);call("--audit-ghxo",bad,n,ok=False)
                bad.unlink();call("--audit-ghxo",dest,n-1,ok=False)
                row=dict(k=k,notes=n,stride=stride,bytes=dest.stat().st_size,
                         explicit_ids=oracle["explicit_ids"],logical_id_bits=oracle["logical_id_bits"],
                         physical_bits_per_note=oracle["physical_bits_per_note"],queries=len(ordinals))
                report["rows"].append(row);print(json.dumps(row),flush=True)
                # Independently build a native physical wrapper. Exact raw
                # and positive-width accounting must match; generic codec
                # library versions can choose different compressed bytes.
                native=folder/f"native-{stride}.ghxo"
                fields=call("--embed-v3",archive,native,4096,stride,n)[0].split()
                if int(fields[0])!=n or int(fields[4])!=native.stat().st_size or fields[5]!=expected:
                    raise RuntimeError("native writer identity")
                with v3.View(native,n) as view:
                    actual_report=view.audit(expected)
                    if actual_report["explicit_ids"]!=n or actual_report["logical_id_bits"]!=oracle["logical_id_bits"]:
                        raise RuntimeError("native writer explicit coverage")
                    if actual_report["width_counts"]!=oracle["width_counts"]:
                        raise RuntimeError("native writer width parity")
                    for i in ordinals:
                        if view.record_at(i)!=(0,notes[i]):raise RuntimeError("Python native writer inverse")
                audit=call("--audit-ghxo",native,n)
                if int(audit[1].split()[1])!=n or int(audit[1].split()[2])!=oracle["logical_id_bits"]:
                    raise RuntimeError("native writer audit")
                before_native=digest(native)
                call("--embed-v3",archive,native,4096,stride,n,ok=False)
                if digest(native)!=before_native:raise RuntimeError("native writer overwrite")
                rejected=folder/"reject-v3.ghxo"
                call("--embed-v3",archive,rejected,4096,stride,n-1,ok=False)
                if rejected.exists():raise RuntimeError("native writer failed publication")
                report["rows"][-1].update(native_bytes=native.stat().st_size,
                    native_bits_per_note=8*native.stat().st_size/n,byte_identical=digest(native)==digest(dest))
                print(json.dumps(dict(native_writer=report["rows"][-1])),flush=True)
                adaptive=folder/f"adaptive-{stride}.ghxo";py_adaptive=folder/f"python-adaptive-{stride}.ghxo"
                v3.build(archive,py_adaptive,4096,stride,n,version=4)
                fields=call("--embed-v4",archive,adaptive,4096,stride,n)[0].split()
                if fields[5]!=expected or int(fields[4])!=adaptive.stat().st_size:
                    raise RuntimeError("native adaptive dictionary writer identity")
                with v3.View(adaptive,n) as view, v3.View(py_adaptive,n) as reference:
                    ar=view.audit(expected);pr=reference.audit(expected)
                    if view.version!=4 or ar["explicit_ids"]!=n or ar["width_counts"]!=oracle["width_counts"]:
                        raise RuntimeError("adaptive explicit coverage")
                    if ar["payload_bytes"]>actual_report["payload_bytes"]:
                        raise RuntimeError("adaptive dictionary payload regression")
                    for i in ordinals:
                        if view.record_at(i)!=(0,notes[i]):raise RuntimeError("adaptive Python inverse")
                    if ar["logical_id_bits"]!=pr["logical_id_bits"] or ar["tag_counts"]!=pr["tag_counts"]:
                        raise RuntimeError("adaptive dictionary tag parity")
                for path in (adaptive,py_adaptive):
                    rows=call("--audit-ghxo",path,n)
                    if rows[0].split()[-1]!=expected or int(rows[1].split()[1])!=n:
                        raise RuntimeError("adaptive native audit")
                    lines=call(path,n,query=query)
                    if lines[0]!=f"4 {n} {expected}" or len(lines)!=len(ordinals)+1:
                        raise RuntimeError("adaptive native lookup")
                    for i,line in zip(ordinals,lines[1:]):
                        if bytes.fromhex(line.split()[-1])!=notes[i]:raise RuntimeError("adaptive native inverse")
                report["rows"][-1].update(adaptive_bytes=adaptive.stat().st_size,
                    adaptive_tags=ar["tag_counts"],adaptive_dictionary_bytes=ar["dictionary_bytes"],
                    adaptive_byte_identical=digest(adaptive)==digest(py_adaptive))
                print(json.dumps(dict(adaptive_writer=report["rows"][-1])),flush=True)
                if 55 in ar["tag_counts"]:
                    bad=folder/"v3-tag55.ghxo";wire=adaptive.read_bytes()
                    bad.write_bytes(wire[:-20]+struct.pack("<I",3)+wire[-16:])
                    call("--audit-ghxo",bad,n,ok=False);bad.unlink()
                compact=folder/f"compact-{stride}.ghxo";py_compact=folder/f"python-compact-{stride}.ghxo"
                v3.build(archive,py_compact,4096,stride,n,version=5)
                fields=call("--embed-v5",archive,compact,4096,stride,n)[0].split()
                if fields[5]!=expected or int(fields[4])!=compact.stat().st_size:
                    raise RuntimeError("compact writer identity")
                with v3.View(compact,n) as view,v3.View(py_compact,n) as reference:
                    cr=view.audit(expected);pr=reference.audit(expected)
                    if view.version!=5 or cr["explicit_ids"]!=n or cr["tag_counts"]!={56:cr["blocks"]}:
                        raise RuntimeError("compact header coverage")
                    for key in ("logical_id_bits","packed_id_bytes","stored_page_bytes","directory_bytes","dictionary_bytes","width_counts"):
                        if cr[key]!=ar[key]:raise RuntimeError("compact component identity")
                    if cr["header_bytes"]>=ar["header_bytes"] or ar["payload_bytes"]-cr["payload_bytes"]!=ar["header_bytes"]-cr["header_bytes"]:
                        raise RuntimeError("compact payload accounting")
                    if cr["header_bytes"]!=pr["header_bytes"] or cr["tag_counts"]!=pr["tag_counts"]:
                        raise RuntimeError("compact Python audit parity")
                    for i in ordinals:
                        if view.record_at(i)!=(0,notes[i]):raise RuntimeError("compact Python inverse")
                for path in (compact,py_compact):
                    audit=call("--audit-ghxo",path,n)
                    if audit[0].split()[-1]!=expected or int(audit[1].split()[1])!=n or int(audit[1].split()[-1])!=cr["header_bytes"]:
                        raise RuntimeError("compact native audit")
                    lines=call(path,n,query=query)
                    if lines[0]!=f"5 {n} {expected}" or len(lines)!=len(ordinals)+1:
                        raise RuntimeError("compact native lookup")
                    for i,line in zip(ordinals,lines[1:]):
                        if bytes.fromhex(line.split()[-1])!=notes[i]:raise RuntimeError("compact native inverse")
                for old_version in (3,4):
                    bad=folder/"bad-compact.ghxo";wire=compact.read_bytes()
                    bad.write_bytes(wire[:-20]+struct.pack("<I",old_version)+wire[-16:])
                    call("--audit-ghxo",bad,n,ok=False);bad.unlink()
                report["rows"][-1].update(compact_bytes=compact.stat().st_size,compact_tags=cr["tag_counts"],
                    compact_header_bytes=cr["header_bytes"],compact_saved_header_bytes=ar["header_bytes"]-cr["header_bytes"],
                    compact_byte_identical=digest(compact)==digest(py_compact))
                print(json.dumps(dict(compact_writer=report["rows"][-1])),flush=True)
                compact.unlink();py_compact.unlink();adaptive.unlink();py_adaptive.unlink();native.unlink();dest.unlink()
            dest=folder/"wrong-profile.ghxo"
            call("--embed-v2",archive,dest,4096,4096,n,"minimum")
            wire=dest.read_bytes();dest.write_bytes(wire[:-20]+struct.pack("<I",3)+wire[-16:])
            call("--audit-ghxo",dest,n,ok=False);dest.unlink()
            if digest(archive)!=before:raise RuntimeError("source changed")
        # Large raw extent: the 4 and 7 MiB candidates actually differ.
        folder=root/"optimizer";folder.mkdir()
        n=400000;notes=[b"[%d,1,0]"%(i%2) for i in range(n)]
        expected=hashlib.sha256(b"".join(struct.pack("<II",0,len(b))+b for b in notes)).hexdigest()
        src=folder/"source.json";src.write_bytes(b'{"song":{"notes":[{"sectionNotes":['+b",".join(notes)+b']}]}}')
        archive=folder/"source.ghx"
        run(editor,"--max-notes",n,src,"import-json",archive,"--profile","fast",
            "--block-size",8388608,"--page-rows",16,"--compact-blocks",timeout=900)
        before=digest(archive);winner=folder/"winner.ghxo"
        lines=call("--optimize-v3",archive,winner,1024,1024,n)
        actual=[r.split() for r in lines[:-1]];best=lines[-1].split()
        if len(actual)!=8 or best[0]!="winner":raise RuntimeError("strict optimizer grid")
        independent=[];best_hash=None;smallest=None
        for target in (4<<20,7<<20):
            for local in (256,1024):
                for glob in (256,1024):
                    trial=folder/"trial.ghxo"
                    f=call("--embed-v3",archive,trial,glob,local,n,target)[0].split()
                    independent.append(["candidate",str(target),str(glob),str(local),*f])
                    if smallest is None or int(f[4])<smallest:
                        smallest=int(f[4]);best_hash=digest(trial)
                    trial.unlink()
        if actual!=independent or best[1:]!=min(independent,key=lambda r:int(r[8]))[1:] or digest(winner)!=best_hash:
            raise RuntimeError("strict optimizer physical parity")
        with v3.View(winner,n) as view:
            audit=view.audit(expected)
            if audit["explicit_ids"]!=n or audit["logical_id_bits"]!=n:raise RuntimeError("strict optimizer coverage")
            for i in (0,1,n-1,*[rng.randrange(n) for _ in range(128)]):
                if view.record_at(i)!=(0,notes[i]):raise RuntimeError("strict optimizer ordinal")
        if digest(archive)!=before:raise RuntimeError("strict optimizer source changed")
        report["optimizer"]=dict(notes=n,candidates=len(actual),winner_bytes=smallest,
            raw_target=int(best[1]),global_stride=int(best[2]),local_stride=int(best[3]),
            physical_bits_per_note=8*smallest/n)
        print(json.dumps(report["optimizer"]),flush=True)
        adaptive_winner=folder/"adaptive-winner.ghxo"
        lines=call("--optimize-v4",archive,adaptive_winner,1024,1024,n)
        actual=[r.split() for r in lines[:-1]];best=lines[-1].split()
        independent=[];best_hash=None;smallest=None
        for target in (4<<20,7<<20):
            for local in (256,1024):
                for glob in (256,1024):
                    trial=folder/"trial-v4.ghxo"
                    f=call("--embed-v4",archive,trial,glob,local,n,target)[0].split()
                    independent.append(["candidate",str(target),str(glob),str(local),*f])
                    if smallest is None or int(f[4])<smallest:
                        smallest=int(f[4]);best_hash=digest(trial)
                    trial.unlink()
        if actual!=independent or best[1:]!=min(independent,key=lambda r:int(r[8]))[1:] or digest(adaptive_winner)!=best_hash:
            raise RuntimeError("adaptive optimizer physical parity")
        with v3.View(adaptive_winner,n) as view:
            if view.version!=4 or view.audit(expected)["explicit_ids"]!=n:raise RuntimeError("adaptive optimizer coverage")
        report["adaptive_optimizer"]=dict(notes=n,candidates=len(actual),winner_bytes=smallest,
            raw_target=int(best[1]),global_stride=int(best[2]),local_stride=int(best[3]))
        print(json.dumps(report["adaptive_optimizer"]),flush=True)
        # Independent GHE6 component conformance, in addition to the v5 wrapper.
        folder=root/"compact-header";folder.mkdir()
        report["compact_headers"]=[]
        for k in (1,2,3,257,4096):
            notes=[b"[%d,1,0]"%(i%k) for i in range(max(k,4097))]
            raw=b"".join(struct.pack("<II",i//8192,len(note))+note for i,note in enumerate(notes))
            sha=hashlib.sha256(raw).digest()
            raw_path=folder/"raw";raw_path.write_bytes(raw)
            for parent,meta in d5.candidates(raw,(256,65536)):
                expected=h6.compact(parent,len(raw));ref=h6.View(expected,len(raw));ref.verify(sha)
                parent_path=folder/"parent";parent_path.write_bytes(parent)
                py=folder/"python";py.write_bytes(expected)
                native=folder/"native"
                fields=call("--compact-explicit-header",raw_path,parent_path,native,py)[0].split()
                if native.read_bytes()!=expected or h6.expand(native.read_bytes(),len(raw))!=parent:
                    raise RuntimeError("compact header byte parity")
                audit=ref.audit()
                keys=("explicit_ids","logical_id_bits","packed_id_bytes","stored_page_bytes","directory_bytes","dictionary_bytes","header_bytes")
                if dict(zip(keys,map(int,fields)))!={key:audit[key] for key in keys}:
                    raise RuntimeError("compact header audit parity")
                for damaged in (expected[:5]+bytes([5])+expected[6:],expected[:6]+b"\x80\x00"+expected[7:],expected[:-1],expected+b"\0"):
                    py.write_bytes(damaged);call("--compact-explicit-header",raw_path,parent_path,native,py,ok=False)
                row=dict(k=k,notes=len(notes),stride=ref.stride,parent_bytes=len(parent),
                         compact_bytes=len(expected),header_bytes=audit["header_bytes"],
                         saved_bytes=len(parent)-len(expected),byte_identical=True)
                report["compact_headers"].append(row);print(json.dumps(row),flush=True)
        # Compare all candidates of the v5 grid with independent builds.
        folder=root/"optimizer";archive=folder/"source.ghx";n=400000
        winner=folder/"compact-winner.ghxo"
        lines=call("--optimize-v5",archive,winner,1024,1024,n)
        actual=[r.split() for r in lines[:-1]];best=lines[-1].split()
        independent=[];best_hash=None;smallest=None
        for target in (4<<20,7<<20):
            for local in (256,1024):
                for glob in (256,1024):
                    trial=folder/"trial-v5.ghxo"
                    f=call("--embed-v5",archive,trial,glob,local,n,target)[0].split()
                    independent.append(["candidate",str(target),str(glob),str(local),*f])
                    if smallest is None or int(f[4])<smallest:
                        smallest=int(f[4]);best_hash=digest(trial)
                    trial.unlink()
        if actual!=independent or best[1:]!=min(independent,key=lambda r:int(r[8]))[1:] or digest(winner)!=best_hash:
            raise RuntimeError("compact optimizer physical parity")
        with v3.View(winner,n) as view:
            audit=view.audit()
            if view.version!=5 or audit["explicit_ids"]!=n or audit["logical_id_bits"]!=n:
                raise RuntimeError("compact optimizer coverage")
        report["compact_optimizer"]=dict(notes=n,candidates=len(actual),winner_bytes=smallest,
            raw_target=int(best[1]),global_stride=int(best[2]),local_stride=int(best[3]))
        print(json.dumps(report["compact_optimizer"]),flush=True)
        # Adaptive native per-block page selection, independent Python oracle.
        # Distinct key counts differ between physical source blocks.
        folder=root/"adaptive-page-budget";folder.mkdir()
        n=20000
        notes=[b"[%d,1,0]"%(i%2 if i<10000 else (i-10000)%257) for i in range(n)]
        expected=hashlib.sha256(b"".join(struct.pack("<II",0,len(note))+note for note in notes)).hexdigest()
        src=folder/"source.json";src.write_bytes(b'{"song":{"notes":[{"sectionNotes":['+b",".join(notes)+b']}]}}')
        archive=folder/"source.ghx"
        run(editor,"--max-notes",n,src,"import-json",archive,"--profile","fast",
            "--block-size",131072,"--page-rows",16,"--compact-blocks",timeout=900)
        before=digest(archive);report["adaptive_pages"]=[]
        for version in (3,4,5):
            for limit in (512,4096,98304):
                native=folder/"native.ghxo";python=folder/"python.ghxo"
                fields=call(f"--embed-v{version}",archive,native,4096,0,n,4<<20,limit)[0].split()
                v3.build(archive,python,4096,None,n,version=version,max_page_bytes=limit)
                with v3.View(native,n) as view,v3.View(python,n) as ref:
                    actual=view.audit(expected);oracle=ref.audit(expected)
                    for key in ("explicit_ids","logical_id_bits","packed_id_bytes","stored_page_bytes",
                                "directory_bytes","dictionary_bytes","header_bytes","payload_bytes",
                                "stride_counts","tag_counts","max_raw_page_bytes"):
                        if actual[key]!=oracle[key]:raise RuntimeError(f"adaptive page oracle {key}")
                    if actual["max_raw_page_bytes"]>limit or actual["explicit_ids"]!=n:
                        raise RuntimeError("adaptive page budget")
                    for i in (0,255,256,9999,10000,n-1,*[rng.randrange(n) for _ in range(128)]):
                        if view.record_at(i)!=(0,notes[i]):raise RuntimeError("adaptive page inverse")
                audit=call("--audit-ghxo",native,n)
                counts={int(r.split()[1]):int(r.split()[2]) for r in audit if r.startswith("stride ")}
                maximum=int(next(r.split()[1] for r in audit if r.startswith("max-page ")))
                if counts!=actual["stride_counts"] or maximum!=actual["max_raw_page_bytes"] or fields[5]!=expected:
                    raise RuntimeError("adaptive native page census")
                row=dict(version=version,notes=n,page_budget=limit,physical_bytes=native.stat().st_size,
                         max_raw_page_bytes=maximum,stride_counts=counts,payload_bytes=actual["payload_bytes"],
                         byte_identical=digest(native)==digest(python))
                report["adaptive_pages"].append(row);print(json.dumps(row),flush=True)
                native.unlink();python.unlink()
        rejected=folder/"reject.ghxo"
        call("--embed-v5",archive,rejected,4096,0,n,4<<20,1,ok=False)
        call("--embed-v5",archive,rejected,4096,65536,n,4<<20,512,ok=False)
        call("--embed-v5",archive,rejected,4096,0,n,4<<20,98305,ok=False)
        if rejected.exists() or digest(archive)!=before:raise RuntimeError("adaptive page failed publication")
        # Independently consume the decompressed ID bits in every page.
        # This is intentionally not View.record_at or a header-only count.
        folder=root/"individual-note-proof";folder.mkdir()
        n=4099
        notes=[b"[%d,1,0]"%(i%3) for i in range(n)]
        expected=hashlib.sha256(b"".join(struct.pack("<II",0,len(note))+note for note in notes)).hexdigest()
        src=folder/"source.json";src.write_bytes(b'{"song":{"notes":[{"sectionNotes":['+b",".join(notes)+b']}]}}')
        archive=folder/"source.ghx"
        run(editor,"--max-notes",n,src,"import-json",archive,"--profile","fast",
            "--block-size",8388608,"--page-rows",16,"--compact-blocks",timeout=900)
        report["individual_note_proofs"]=[]
        for version in (3,4,5):
            out=folder/f"strict-{version}.ghxo"
            call(f"--embed-v{version}",archive,out,4096,256,n)
            with v3.View(out,n) as view:
                sha=hashlib.sha256();ids=bits=packed=pages=blocks=0
                for block in range(view.reader.block_count):
                    tag,count,size,block_digest,wire=view.reader.block_payload(block)
                    v=strict.view_for(tag,wire,size,allow_ghe5=version>=4,allow_ghe6=version==5)
                    block_sha=hashlib.sha256();before=ids
                    for p in range(v.pages):
                        # Obtain the actual independent generic byte stream
                        # and manually extract each fixed-width code.
                        page=bytes(v.data[v.offset(p):v.offset(p+1)])
                        extent=(v.page_count(p)*v.width+7)//8
                        raw=v.unpack_component(page[0],page[1:],extent)
                        if len(raw)!=extent:raise RuntimeError("individual proof packed extent")
                        packed+=len(raw);pages+=1
                        if int.from_bytes(raw,"little")>>(v.page_count(p)*v.width):
                            raise RuntimeError("individual proof padding")
                        for i in range(v.page_count(p)):
                            bit=i*v.width;offset=bit//8
                            symbol=(int.from_bytes(raw[offset:offset+3],"little")>>(bit%8))&((1<<v.width)-1)
                            key=v.keys[symbol];record=struct.pack("<II",int.from_bytes(key[:4],"little"),len(key)-4)+key[4:]
                            if key[:4]!=b"\0"*4 or key[4:]!=notes[ids]:
                                raise RuntimeError("individual proof ordered note")
                            sha.update(record);block_sha.update(record);ids+=1;bits+=v.width
                    if ids-before!=count or block_sha.digest()!=block_digest:
                        raise RuntimeError("individual proof block identity")
                    blocks+=1
                if ids!=n or bits!=2*n or sha.hexdigest()!=expected:
                    raise RuntimeError("individual proof independent stream identity")
            fields=call("--verify-individual-notes",out,n,expected)[0].split()
            if fields!=["individual",str(version),str(n),str(ids),str(bits),str(packed),str(pages),str(blocks),str(out.stat().st_size),expected]:
                raise RuntimeError("individual proof native accounting")
            call("--verify-individual-notes",out,n,"0"*64,ok=False)
            call("--verify-individual-notes",out,n+1,expected,ok=False)
            call("--verify-individual-notes",out,n-1,expected,ok=False)
            row=dict(version=version,notes=n,verified_ids=ids,logical_id_bits=bits,packed_id_bytes=packed,
                     verified_id_pages=pages,physical_bytes=out.stat().st_size,record_sha256=expected)
            report["individual_note_proofs"].append(row);print(json.dumps(row),flush=True)
        for version in (1,2):
            out=folder/f"nonstrict-{version}.ghxo"
            if version==1:call("--embed-v1",archive,out,4096,n)
            else:call("--embed-v2",archive,out,4096,4096,n,"minimum")
            call("--verify-individual-notes",out,n,expected,ok=False)
        # Strict exact partition DP versus independent physical edge oracle.
        # Four 1024-record tiles, abrupt alphabet change. Every candidate
        # input contains all of its individual notes, not a repeat recipe.
        folder=root/"strict-partition";folder.mkdir()
        tile=1024;n=4*tile
        notes=[b"[%d,1,0]"%(i%2 if i<2*tile else 2+(i%17)) for i in range(n)]
        expected=hashlib.sha256(b"".join(struct.pack("<II",0,len(note))+note for note in notes)).hexdigest()
        def seed(name,items):
            src=folder/(name+".json");src.write_bytes(b'{"song":{"notes":[{"sectionNotes":['+b",".join(items)+b']}]}}')
            out=folder/(name+".ghx")
            run(editor,"--max-notes",len(items),src,"import-json",out,"--profile","fast",
                "--block-size",8388608,"--page-rows",16,"--compact-blocks",timeout=900)
            return out
        source=seed("source",notes);before=digest(source)
        base=folder/"base.ghxo";opt=folder/"partition.ghxo"
        call("--embed-v5",source,base,4096,0,n,4<<20,98304,1)
        call("--embed-v5",source,opt,4096,0,n,4<<20,98304,4)
        costs={}
        for i in range(4):
            for j in range(i+1,5):
                edge=seed(f"edge-{i}-{j}",notes[i*tile:j*tile])
                dest=folder/f"edge-{i}-{j}.ghxo"
                call("--embed-v5",edge,dest,4096,0,(j-i)*tile,4<<20,98304,1)
                f=call("--audit-ghxo",dest,(j-i)*tile)[0].split()
                if int(f[2])!=1:raise RuntimeError("strict oracle single edge")
                costs[i,j]=int(f[4])+int(f[5])
        choices=[]
        for mask in range(8):
            cuts=[0]+[j for j in range(1,4) if mask&(1<<(j-1))]+[4]
            choices.append((sum(costs[i,j] for i,j in zip(cuts,cuts[1:])),len(cuts)-1))
        best=min(choices)
        f=call("--audit-ghxo",opt,n)[0].split()
        actual=int(f[4])+int(f[5]),int(f[2])
        if actual!=best or actual[0]>costs[0,4]:raise RuntimeError("strict partition exhaustive oracle")
        with v3.View(opt,n) as view:
            audit=view.audit(expected)
            if audit["explicit_ids"]!=n or any(view.record_at(i)!=(0,notes[i]) for i in range(n)):
                raise RuntimeError("strict partition ordered identity")
        call("--verify-individual-notes",opt,n,expected)
        rejected=folder/"rejected.ghxo"
        call("--embed-v5",source,rejected,4096,0,n,4<<20,98304,9,ok=False)
        if rejected.exists() or digest(source)!=before:raise RuntimeError("strict partition publication")
        report["strict_partition"]=dict(notes=n,edges=len(costs),partitions=len(choices),
            baseline_frame_bytes=costs[0,4],optimal_frame_bytes=actual[0],blocks=actual[1],
            baseline_archive_bytes=base.stat().st_size,partition_archive_bytes=opt.stat().st_size,
            logical_id_bits=audit["logical_id_bits"],record_sha256=expected)
        print(json.dumps(report["strict_partition"]),flush=True)
        # Full archive comparison, including the original fixed-stride
        # grid, adaptive capped strides, and the exact partition strategy.
        joint=folder/"joint.ghxo"
        lines=call("--optimize-v5",source,joint,1024,1024,n,4)
        actual=[r.split() for r in lines[:-1]];winner=lines[-1].split()
        independent=[];smallest=None;winning_hash=None;baseline_min=None
        for target in (4<<20,7<<20):
            for tiles in (1,4):
                for local in (256,1024,0):
                    for glob in (256,1024):
                        dest=folder/"joint-trial.ghxo"
                        f=call("--embed-v5",source,dest,glob,local,n,target,98304,tiles,1024)[0].split()
                        independent.append(["candidate",str(target),str(glob),str(local),*f,str(tiles)])
                        audit=call("--audit-ghxo",dest,n)
                        counts={int(r.split()[1]):int(r.split()[2]) for r in audit if r.startswith("stride ")}
                        if any(s>1024 for s in counts):raise RuntimeError("joint adaptive stride cap")
                        size=int(f[4])
                        if tiles==1 and local:
                            baseline_min=size if baseline_min is None else min(baseline_min,size)
                        if smallest is None or size<smallest:
                            smallest=size;winning_hash=digest(dest)
                        dest.unlink()
        if len(actual)!=24 or actual!=independent or winner[1:]!=min(independent,key=lambda r:int(r[8]))[1:] or digest(joint)!=winning_hash:
            raise RuntimeError("joint full archive grid parity")
        if smallest>baseline_min:raise RuntimeError("joint baseline regression")
        call("--verify-individual-notes",joint,n,expected)
        with v3.View(joint,n) as view:
            if view.audit(expected)["explicit_ids"]!=n or any(view.record_at(i)!=(0,notes[i]) for i in range(n)):
                raise RuntimeError("joint individual identity")
        rejected=folder/"joint-rejected.ghxo"
        call("--optimize-v5",source,rejected,1024,1024,n,9,ok=False)
        if rejected.exists() or digest(source)!=before:raise RuntimeError("joint publication")
        report["strict_joint_optimizer"]=dict(notes=n,candidates=len(actual),baseline_min_bytes=baseline_min,
            winner_bytes=smallest,raw_target=int(winner[1]),global_stride=int(winner[2]),
            local_stride=int(winner[3]),partition_tiles=int(winner[-1]),record_sha256=expected)
        print(json.dumps(report["strict_joint_optimizer"]),flush=True)
        # Paired optimizer execution with cache disabled, default cache,
        # and a deliberately small eviction-heavy cache. All reports and
        # complete winner bytes must be identical.
        import time
        reference=digest(joint);measurements=[]
        for cache_budget in (0,4<<20,128):
            dest=folder/"cache-trial.ghxo"
            start=time.perf_counter()
            r=subprocess.run([str(binary),"--optimize-v5",str(source),str(dest),"1024","1024",str(n),"4",str(cache_budget)],
                             text=True,capture_output=True,timeout=900)
            elapsed=time.perf_counter()-start
            if r.returncode or r.stdout.splitlines()!=lines or digest(dest)!=reference:
                raise RuntimeError("strict cache changed optimizer outcome")
            c=next(row.split()[1:] for row in r.stderr.splitlines() if row.startswith("CACHE "))
            req,hits,misses,evictions,entries,retained,peak,budget=map(int,c)
            if req!=hits+misses or retained>peak or peak>budget or budget!=cache_budget or entries>4096:
                raise RuntimeError("strict cache accounting")
            if not budget and (hits or evictions or entries or retained or peak):
                raise RuntimeError("strict disabled cache")
            if budget==4<<20 and not hits:raise RuntimeError("strict cache missing reuse")
            if budget==128 and not evictions:raise RuntimeError("strict cache missing eviction")
            call("--verify-individual-notes",dest,n,expected)
            measurements.append(dict(cache_budget=budget,requests=req,hits=hits,misses=misses,evictions=evictions,
                entries=entries,retained_bytes=retained,peak_retained_bytes=peak,seconds=elapsed,
                winner_bytes=dest.stat().st_size,winner_sha256=reference))
            dest.unlink()
        if len({m["requests"] for m in measurements})!=1 or measurements[1]["misses"]>=measurements[0]["misses"]:
            raise RuntimeError("strict cache reuse parity")
        call("--optimize-v5",source,rejected,1024,1024,n,4,(64<<20)+1,ok=False)
        if rejected.exists() or digest(source)!=before:raise RuntimeError("strict cache publication")
        report["strict_compression_cache"]=measurements
        print(json.dumps(dict(strict_compression_cache=measurements)),flush=True)
        # Reindex proof reuse vs full independent record replay for each
        # strict version. All candidate rows and winner bytes must match.
        report["strict_prefix_proofs"]=[]
        for version in (3,4,5):
            pair=[]
            for reuse in (0,1):
                dest=folder/"proof-trial.ghxo"
                start=time.perf_counter()
                r=subprocess.run([str(binary),f"--optimize-v{version}",str(source),str(dest),"1024","1024",
                                  str(n),"4",str(4<<20),str(reuse)],text=True,capture_output=True,timeout=900)
                elapsed=time.perf_counter()-start
                if r.returncode:raise RuntimeError("strict proof optimizer "+r.stderr[-2000:])
                p=next(row.split()[1:] for row in r.stderr.splitlines() if row.startswith("PROOF "))
                prefixes,avoided,full=map(int,p)
                # 12 seed builds and one additional global index per seed.
                if (prefixes,avoided,full)!=((12,12*n,0) if reuse else (0,0,12)):
                    raise RuntimeError("strict prefix proof counts")
                call("--verify-individual-notes",dest,n,expected)
                pair.append(dict(version=version,reuse=bool(reuse),prefix_reuses=prefixes,
                    avoided_record_visits=avoided,full_reindex_verifications=full,seconds=elapsed,
                    bytes=dest.stat().st_size,sha256=digest(dest),candidates=r.stdout.splitlines()))
                dest.unlink()
            if pair[0]["candidates"]!=pair[1]["candidates"] or pair[0]["sha256"]!=pair[1]["sha256"]:
                raise RuntimeError("strict prefix proof changed archive")
            for row in pair:del row["candidates"]
            report["strict_prefix_proofs"].extend(pair)
            print(json.dumps(dict(strict_prefix_proofs=pair)),flush=True)
        # Tuned generic compression has no wire changes. Compare complete
        # archives independently, not merely the compressed component sizes.
        folder=root/"tuned-components";folder.mkdir()
        report["tuned_components"]=[]
        for kind in ("cycle","rare","mixed"):
            n=16384
            rng=random.Random(92173)
            notes=[b"[%d,1,0]"%(i%3 if kind=="cycle" else (rng.randrange(17) if rng.randrange(100)==0 else 0) if kind=="rare" else (i%2 if i<8192 else rng.randrange(257))) for i in range(n)]
            expected=hashlib.sha256(b"".join(struct.pack("<II",0,len(note))+note for note in notes)).hexdigest()
            src=folder/(kind+".json");src.write_bytes(b'{"song":{"notes":[{"sectionNotes":['+b",".join(notes)+b']}]}}')
            source=folder/(kind+".ghx")
            run(editor,"--max-notes",n,src,"import-json",source,"--profile","fast",
                "--block-size",8388608,"--page-rows",16,"--compact-blocks",timeout=900)
            before=digest(source);pair=[]
            for tuned in (0,1):
                dest=folder/f"{kind}-{tuned}.ghxo"
                start=time.perf_counter()
                call("--embed-v5",source,dest,4096,4096,n,4<<20,98304,1,65536,tuned)
                elapsed=time.perf_counter()-start
                with v3.View(dest,n) as view:
                    audit=view.audit(expected)
                    if audit["explicit_ids"]!=n or any(view.record_at(i)!=(0,notes[i]) for i in range(n)):
                        raise RuntimeError("tuned independent inverse")
                call("--verify-individual-notes",dest,n,expected)
                pair.append(dict(tuned=bool(tuned),bytes=dest.stat().st_size,
                    payload_bytes=audit["payload_bytes"],logical_id_bits=audit["logical_id_bits"],
                    packed_id_bytes=audit["packed_id_bytes"],seconds=elapsed,sha256=digest(dest)))
            if pair[1]["logical_id_bits"]!=pair[0]["logical_id_bits"] or pair[1]["packed_id_bytes"]!=pair[0]["packed_id_bytes"]:
                raise RuntimeError("tuned changed ID stream extent")
            if pair[1]["payload_bytes"]>pair[0]["payload_bytes"]:
                raise RuntimeError("tuned payload regression")
            # Full optimizer retains the baseline modes, independently
            # reconstruct every candidate for a small finite grid.
            winner=folder/(kind+"-winner.ghxo")
            lines=call("--optimize-v5",source,winner,256,256,n,1,4<<20,1,1)
            candidates=[r.split() for r in lines[:-1]];best=lines[-1].split()
            independent=[];best_size=None;best_hash=None
            for tuned in (0,1):
                for target in (4<<20,7<<20):
                    trial=folder/"trial.ghxo"
                    f=call("--embed-v5",source,trial,256,256,n,target,98304,1,256,tuned)[0].split()
                    independent.append(["candidate",str(target),"256","256",*f,"1",str(tuned)])
                    if best_size is None or int(f[4])<best_size:
                        best_size=int(f[4]);best_hash=digest(trial)
                    trial.unlink()
            if candidates!=independent or best[1:]!=min(independent,key=lambda r:int(r[8]))[1:] or digest(winner)!=best_hash:
                raise RuntimeError("tuned optimizer physical parity")
            call("--verify-individual-notes",winner,n,expected)
            if digest(source)!=before:raise RuntimeError("tuned source changed")
            row=dict(kind=kind,notes=n,paired=pair,winner_bytes=best_size,winner_tuned=bool(int(best[-1])),
                     baseline_grid_min=min(int(r[8]) for r in independent if r[-1]=="0"))
            report["tuned_components"].append(row);print(json.dumps(row),flush=True)
        # GHO3 remains a standalone index. Compare exact native bytes to
        # independent Python using locators from physical source frames.
        import compact_global_ordinal_research as g3
        folder=root/"compact-global";folder.mkdir()
        report["compact_global"]=[]
        for n in (0,100000):
            notes=[b"[%d,1,0]"%(i%2) for i in range(n)]
            src=folder/f"source-{n}.json";src.write_bytes(b'{"song":{"notes":[{"sectionNotes":['+b",".join(notes)+b']}]}}')
            archive=folder/f"source-{n}.ghx"
            run(editor,"--max-notes",max(1,n),src,"import-json",archive,"--profile","fast",
                "--block-size",131072,"--page-rows",16,"--compact-blocks",timeout=900)
            for stride in (256,1024,4096):
                embedded=folder/f"source-{n}-{stride}.ghxo"
                call("--embed-v5",archive,embedded,stride,65536,max(1,n))
                before=digest(embedded);native=folder/"native.gho3";py=folder/"python.gho3"
                with v3.View(embedded,max(1,n)) as view:
                    entries=[];first=bucket=0
                    for block in range(view.reader.block_count):
                        _,count,_,_,_=view.reader.block_payload(block)
                        while bucket*stride<first+count:
                            entries.append(g3.ENTRY.pack(block,first));bucket+=1
                        first+=count
                    binding=dict(total=n,blocks=view.reader.block_count,source_size=view.archive_size,
                                 source_hash=view.archive_hash,record_hash=view.record_hash)
                    with py.open("wb") as stream:oracle=g3.write_index(stream,iter(entries),stride=stride,**binding)
                    old_size=view.sidecar_size
                fields=call("--write-gho3",embedded,native,max(1,n))[0].split()
                keys=("entries","pages","header_bytes","page_bytes","directory_bytes","index_bytes")
                if dict(zip(keys,map(int,fields)))!={k:oracle[k] for k in keys} or native.read_bytes()!=py.read_bytes():
                    raise RuntimeError("GHO3 native physical parity")
                with native.open("rb") as stream:
                    view=g3.View(stream,native.stat().st_size);view.verify(iter(entries),**binding)
                    if any(view.locator(i)!=g3.ENTRY.unpack(e) for i,e in enumerate(entries)):
                        raise RuntimeError("GHO3 Python locator inverse")
                if call("--verify-gho3",embedded,py,max(1,n))[0].split()!=fields:
                    raise RuntimeError("GHO3 native reader parity")
                wire=py.read_bytes()
                for bad in (wire[:-1],wire+b"\0",wire[:4]+b"\x03"+wire[5:],
                            wire[:5]+b"\x80\x00"+wire[6:],wire[:-1]+bytes([wire[-1]^1])):
                    py.write_bytes(bad);call("--verify-gho3",embedded,py,max(1,n),ok=False)
                if digest(embedded)!=before:raise RuntimeError("GHO3 source changed")
                row=dict(notes=n,stride=stride,gho2_bytes=old_size,gho3_bytes=native.stat().st_size,
                         entries=len(entries),byte_identical=True)
                report["compact_global"].append(row);print(json.dumps(row),flush=True)
                native.unlink();py.unlink()
        report["status"]="passed"
    except Exception as exc:
        report["error"]=str(exc);raise
    finally:
        (root/"report.json").write_text(json.dumps(report,indent=2)+"\n")
if __name__=="__main__":main()
