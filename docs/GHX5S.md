# GHX5S archive experiment

Build with cmake --build build --target ghx-v4-stream. From the repository root:

    python3 tools/ghx5stream.py source.ghx output.ghx5s --reader ./build/ghx-v4-stream
    python3 tools/ghx5stream.py output.ghx5s

For a bounded preview add --prefix 1048576 and use a .partial.ghx5s destination.
The decoder still checks the entire v4 source. Only run full exports when
storage and runtime allow. Each note contributes 25 uncompressed bytes.
The index alone consumes at least 8 bytes per 65536 notes. The original
compressed v4 payload and its dictionaries are resident during import.
The archive is for analysis, with no Freeplay loader yet. It preserves v4
decoded order and multiplicity, not the pre-v4 edit history.

Little endian. Header: 8-byte magic, stored rows, source rows, block width
(u64 each). Six u64-length-prefixed byte strings: song, stage, sections,
events, chart, types. The root has one absolute u64 offset per 256 blocks.
Each page interleaves its absolute u64 block offsets and then its blocks.
Each block contains six individually zlib-compressed columns, each prefixed
by its compressed byte length (u64). The final SHA-256 covers header,
framed metadata and raw columns. Verification validates all offsets and
stream boundaries and detects accidental corruption; it cannot prove
authorship or leaderboard eligibility. Use at(path, ordinal) after verify.
