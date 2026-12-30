# Abode of the Dead – Every Note Absolute

From the repository root run `python3 modpacks/abode-explicit/assemble.py`
then `python3 tools/abode_absolute/lookup.py 0 5000000000000000000 9999999999999999999`.
Uses Python 3 and libzstd. The ordinal is zero based. The file is the same one
stored in the Mod Packs ZIP. See the pack README for the music dependency.
Never extract the 160 EB logical payload. Only read bounded frames.

For structural verification on little-endian Linux use
`g++ -std=c++17 -O3 tools/abode_absolute/verify.cpp -lzstd -o verify`
then `./verify modpacks/abode-explicit/data/abode-of-the-dead/abode-of-the-dead-every-note-absolute.ghx result`.
Writes result.json and result.index (uint64 first ordinal plus the 16-byte row
for each change). Cache hits require exact equality of compressed frames and
a previously checked uniform decoded payload. These counts describe the file,
not individual judgement of every note by the game. The in-game importer
pins this trial to the reviewed SHA-256 before building a listed chart.

GHX6ABS1 is followed by blocks with uint32 compressed lengths and a zero
terminator. Block one is a Zstandard JSON frame, with 481 section starts in
unsigned decimal strings. Remaining blocks contain four nested levels of
Zstandard frames. Capacities from outermost to innermost are 2^50, 2^40,
2^28 and 2^16 records. Each leaf holds consecutive 16-byte little-endian
records: absolute binary64 milliseconds, uint8 lane, binary32 hold milliseconds,
uint8 type, uint8 alt, uint8 reserved zero. No repeat fields or references.
The offline encoder takes metadata, a table of 17-byte keys (uint16 section
then the first 15 bytes of a record), uint64 boundary positions, total and
destination. Neither the boundaries nor that table are embedded as note data.
