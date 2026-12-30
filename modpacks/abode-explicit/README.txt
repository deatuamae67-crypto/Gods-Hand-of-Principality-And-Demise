Abode of the Dead — Every Note Explicit
Install Chart Requests first for the original audio, then enable both packs.
Select Abode Of The Dead / Every Note Explicit in Freeplay (abode-explicit).
Requires a GHX-enabled build. No music, scripts or external note generators here.

Music credit: Null_y34r. Adapted from the Every Note v4 chart in Chart Requests
at e9bf4918fd43933f8f5f01cb7d753d44b4fee9a6. Large stacks in sections
128–223 and 384–447 were scaled offline to suit the individual record reader.
This version preserves times, lanes and holds. Special note types and visual
events are omitted. It is not the Bit3 experiment or an approved world record.

10,000,000 explicit records over 481 sections. GHX5WR01 uses independent
zlib frames. Each N payload consists of 18-byte little-endian records
(double time in milliseconds, uint16 lane, double duration in milliseconds).
The count is computed from the records. No shared note keys or repeat fields.
Verify from the repository root with:
python3 tools/ghx_wr_stream.py modpacks/abode-explicit/data/abode-of-the-dead/abode-of-the-dead-every-note-explicit.ghx5wr
SHA-256: ab1efa383353c0eaabd9216884079ba8462ff0e1256d3aeb798715dc2a37aa44

Every Note Absolute (experimental, GHX6ABS1)
Requires the matching Pulseforge reader. This separate chart contains
10,000,000,000,000,000,000 logical records. Each decompressed record has
its own absolute double timestamp, uint8 lane, float sustain, uint8 type,
uint8 alt and reserved zero byte (little endian, 16 bytes). No continuation
bits or counts. Four layers of Zstandard. Never expand the entire archive
to disk. Logical size is 160 EB. Lookup instructions: tools/abode_absolute/.
The engine checks the exact file digest and validates identical compressed
frames by byte equality. Playback uses the existing listed-chart path with
in-memory grouping of simultaneous notes. This does not demonstrate separate
judgement of 10^19 notes and is not WR certification. Initial scan may
take several minutes. Audio is supplied by the existing Chart Requests pack.
SHA-256: 70eaea88e36aa67932adab1985f0cf9823001616b3bedfcef535d3454b303c6f
