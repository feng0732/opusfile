# Per-link bitrate detail — verification assets

These files verify `op_link_bitrate_info()`. They are not part of the library
build.

## Files

- `bitrate_info_test.c` — C harness. For every input it checks, per link and
  for the whole stream:
  - `file_bytes == mux_overhead_bytes + audio_packet_bytes`,
  - `file_bytes` matches `op_raw_total()` and `playable_samples` matches
    `op_pcm_total()`,
  - both bitrates recompute exactly from the raw byte/sample counts,
  - the whole-stream counts equal the sum of the per-link counts,
  - repeated queries are idempotent,
  - bad link indices return `OP_EINVAL` and unseekable sources return
    `OP_ENOSEEK`,
  - decoding before/after a query yields identical PCM and the read/PCM
    positions and `op_bitrate_instant()` are unaffected.
- `ref_check.py` — dependency-free Ogg/Opus parser (run with `python3 -I`).
  It independently reassembles packets from the segment table, so cross-page
  continued packets are handled explicitly, and emits reference statistics as
  JSON. `--remux` rewrites files into tiny pages that force most packets to
  span multiple (continued) pages, exercising cross-page attribution.

## Fixtures in `data/`

- `single24.opus`, `hi96.opus`, `lo12.opus` — single-link encodings at
  different rates/frame durations.
- `chained3.opus` — the three concatenated into one chained stream.
- `*.smallpages.ogg` — remuxed variants whose packets span pages. The audio
  payload byte counts must stay identical to the corresponding originals;
  only the framing overhead grows.

## Build and run

```
gcc -I../include -isystem /usr/include/opus -Wall -Wextra \
  -o bitrate_info_test bitrate_info_test.c ../build/libopusfile.a \
  -logg -lopus -lm
./bitrate_info_test data/*.opus data/*.ogg
python3 -I ref_check.py data/*.opus
```
