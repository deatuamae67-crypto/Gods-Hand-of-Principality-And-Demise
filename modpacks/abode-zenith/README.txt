Abode of the Dead — Every Note Zenith
Music credit: Null_y34r. Chart-only pack. Enable Chart Requests for local audio.
Requires a build with the Zenith reader. Older builds only know Absolute.
This separate pack does not overwrite the Every Note Absolute difficulty.

18,446,744,073,709,551,615 logical records, the unsigned 64-bit maximum.
481 sections. Adapted from Every Note Absolute on main 138684b7.
Only the large stacks in sections 128–223 and 384–447 were scaled.
Each decompressed record has its own time in ms (binary64), lane (uint8),
hold in ms (binary32), type, alt and reserved byte (16 bytes, little endian).
No count field in note data. Four levels of lossless Zstandard frames.

Do not attempt to expand the entire file to disk. The logical payload is
295,147,905,179,352,825,840 bytes. The engine verifies identical compressed
frames by exact byte comparison and uses listed playback with simultaneous
notes grouped in memory. Initial scan may take several minutes.
This is not proof of separate judgements or leaderboard approval.
SHA-256: a94aef86b9e1e3fad04676422af3abd1ea2457558d37e7aad24c465b27215f1d
