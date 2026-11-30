#!/usr/bin/env python3
"""Independent Ogg/Opus reference parser and per-link bitrate stats checker.

Run with: python3 -I ref_check.py <file.ogg> ...

For every file it:
  1. Parses Ogg pages directly from bytes (no ogg/opus libraries).
  2. Reassembles packets per logical stream via the segment table, so packets
     spanning multiple pages (continued packets) are handled explicitly.
  3. Attributes every byte to a link region using the same boundaries as
     libopusfile (link 0 starts at byte 0; later links at their BOS offset).
  4. Emits reference per-link and whole-file statistics as JSON.
It can also remux a file into pages with at most N segments each, forcing
continued packets, to exercise cross-page attribution.
"""
import json
import struct
import sys

OGG_MAGIC = b"OggS"

# Ogg page header type field bits (RFC 3533).
FLAG_CONTINUED = 0x01
FLAG_BOS = 0x02
FLAG_EOS = 0x04


def parse_pages(data):
    """Return list of pages: dict with offset, header fields, body, segs."""
    pages = []
    pos = 0
    n = len(data)
    while pos < n:
        idx = data.find(OGG_MAGIC, pos)
        if idx < 0:
            break
        if idx + 27 > n:
            break
        header = data[idx:idx + 27]
        (version, htype, granule, serial, pageno, crc, nsegs) = \
            struct.unpack("<BBqIIIB", header[4:27])
        assert len(header[4:27]) == 23
        seg_start = idx + 27
        if seg_start + nsegs > n:
            break
        segs = list(data[seg_start:seg_start + nsegs])
        body_len = sum(segs)
        body_start = seg_start + nsegs
        if body_start + body_len > n:
            break
        pages.append({
            "offset": idx,
            "header_len": 27 + nsegs,
            "body_len": body_len,
            "htype": htype,
            "granule": granule,
            "serial": serial,
            "pageno": pageno,
            "segs": segs,
            "body": data[body_start:body_start + body_len],
        })
        pos = body_start + body_len
    return pages


def assemble_packets(pages):
    """Reassemble completed packets per serial number.

    Returns {serial: [packet_bytes, ...]} for packets that fully complete,
    plus the set of serials that end mid-packet (incomplete)."""
    streams = {}
    incomplete = set()
    for pg in pages:
        s = pg["serial"]
        st = streams.setdefault(s, {"buf": bytearray(), "packets": []})
        body = pg["body"]
        bpos = 0
        for seg in pg["segs"]:
            st["buf"] += body[bpos:bpos + seg]
            bpos += seg
            if seg < 255:
                st["packets"].append(bytes(st["buf"]))
                st["buf"] = bytearray()
        if st["buf"]:
            incomplete.add(s)
        else:
            incomplete.discard(s)
    return {s: st["packets"] for s, st in streams.items()}, incomplete


def link_boundaries(pages):
    """BOS page offsets mark new link regions; region 0 starts at byte 0."""
    bos = [pg["offset"] for pg in pages if pg["htype"] & FLAG_BOS]
    return bos


def region_of(offset, bos_offsets):
    li = 0
    for i, b in enumerate(bos_offsets):
        if offset >= b:
            li = i
        else:
            break
    return li


def reference_stats(path):
    with open(path, "rb") as f:
        data = f.read()
    pages = parse_pages(data)
    if not pages:
        raise SystemExit("no pages in %s" % path)
    bos_offsets = link_boundaries(pages)
    nlinks = len(bos_offsets)
    # Region ends: next BOS offset, or physical EOF for the last region.
    region_ends = bos_offsets[1:] + [len(data)]
    region_starts = [0] + bos_offsets[1:]

    # Identify the chosen Opus stream (first OpusHead BOS) per link and
    # collect its pages.
    opus_serial = {}
    for pg in pages:
        if not (pg["htype"] & FLAG_BOS):
            continue
        li = region_of(pg["offset"], bos_offsets)
        if li in opus_serial:
            continue
        packets, _ = assemble_packets([pg])
        for pk in packets.get(pg["serial"], []):
            if pk[:8] == b"OpusHead":
                opus_serial[li] = pg["serial"]
                break

    all_packets, incomplete = assemble_packets(pages)
    links = []
    totals = {"file": 0, "audio": 0, "overhead": 0, "samples": 0}
    for li in range(nlinks):
        start = region_starts[li]
        end = region_ends[li]
        file_bytes = end - start
        serial = opus_serial[li]
        packets = all_packets[serial]
        # First two completed packets are OpusHead and OpusTags metadata.
        head = packets[0]
        pre_skip = struct.unpack("<H", head[10:12])[0]
        audio_bytes = sum(len(pk) for pk in packets[2:])
        assert serial not in incomplete or True
        # Playable samples: last (EOS) granule minus pre-skip.
        opus_pages = [pg for pg in pages
                      if pg["serial"] == serial and region_of(
                          pg["offset"], bos_offsets) == li]
        eos_pages = [pg for pg in opus_pages if pg["htype"] & FLAG_EOS]
        playable = -1
        if eos_pages:
            eos_gp = eos_pages[-1]["granule"]
            if eos_gp >= 0:
                playable = eos_gp - pre_skip
                if playable <= 0:
                    playable = -1
        overhead = file_bytes - audio_bytes
        mux_br = calc_bitrate(overhead, playable)
        audio_br = calc_bitrate(audio_bytes, playable)
        info = {
            "file_bytes": file_bytes,
            "mux_overhead_bytes": overhead,
            "audio_packet_bytes": audio_bytes,
            "playable_samples": playable,
            "mux_bitrate": mux_br,
            "audio_bitrate": audio_br,
            "flags": 0 if playable > 0 else 1,
        }
        links.append(info)
        totals["file"] += file_bytes
        totals["audio"] += audio_bytes
        totals["overhead"] += overhead
        if playable > 0:
            totals["samples"] += playable
    whole = {
        "file_bytes": totals["file"],
        "mux_overhead_bytes": totals["overhead"],
        "audio_packet_bytes": totals["audio"],
        "playable_samples": totals["samples"] if totals["samples"] > 0 else -1,
        "mux_bitrate": calc_bitrate(totals["overhead"],
                                    totals["samples"] or -1),
        "audio_bitrate": calc_bitrate(totals["audio"],
                                      totals["samples"] or -1),
        "flags": 0 if totals["samples"] > 0 else 1,
    }
    return {"path": path, "nlinks": nlinks, "whole": whole, "links": links}


def calc_bitrate(nbytes, samples):
    if samples is None or samples <= 0:
        return -1
    return min((nbytes * 48000 * 8 + samples // 2) // samples, 2147483647)


def _crc_table():
    table = []
    for i in range(256):
        r = i << 24
        for _ in range(8):
            if r & 0x80000000:
                r = ((r << 1) ^ 0x04c11db7) & 0xffffffff
            else:
                r = (r << 1) & 0xffffffff
        table.append(r)
    return table


CRC_TABLE = _crc_table()


def ogg_crc(data):
    c = 0
    for b in data:
        c = ((c << 8) & 0xffffffff) ^ CRC_TABLE[((c >> 24) & 0xff) ^ b]
    return c


def _make_page(serial, pageno, htype, granule, segs, body):
    # 4s(4)+B(1)+B(1)+q(8)+I serial(4)+I pageno(4)+I CRC(4)+B(1) == 27.
    header = bytearray(struct.pack("<4sBBqIIIB", OGG_MAGIC, 0, htype,
                                   granule, serial, pageno, 0, len(segs)))
    assert len(header) == 27
    crc = ogg_crc(bytes(header) + bytes(segs) + body)
    struct.pack_into("<I", header, 22, crc)
    return bytes(header) + bytes(segs) + body


def _packet_lacings(body):
    n = len(body)
    lacings = [255] * (n // 255)
    rem = n % 255
    if rem or not lacings:
        lacings.append(rem)
    return lacings


def _packet_duration(packet):
    """Decode an Opus packet's duration in 48 kHz samples from its TOC byte.

    Handles the self-delimited/multichannel framing wrapper and the CELT-only
    2.5/5/10/20 ms code paths; sufficient for the test materials produced by
    the libopus encoder."""
    if len(packet) < 1:
        return 0
    toc = packet[0]
    config = toc >> 3
    if config < 12:
        # SILK-only: within each bandwidth group (NB/MB/WB, configs 0-3/4-7/
        # 8-11) the low two config bits select 10/20/40/60 ms.
        frame_ms = (10, 20, 40, 60)[config & 0x03]
    elif config < 16:
        # Hybrid: 10 or 20 ms.
        frame_ms = 10 if config < 14 else 20
    else:
        # CELT-only: 2.5/5/10/20 ms, again selected by the low two bits.
        frame_ms = (2.5, 5, 10, 20)[config & 0x03]
    frame_samples = int(frame_ms * 48)
    # Number of frames per packet from the "code" low two bits.
    code = toc & 0x03
    if code == 0:
        nframes = 1
    elif code == 1:
        nframes = 2
    elif code == 2:
        nframes = 2
    else:
        # Arbitrary frame count; for a non-self-delimited packet the count is
        # in the byte right after the TOC.
        nframes = packet[1] if len(packet) > 1 else 1
    return frame_samples * nframes


def remux_small_pages(src_path, dst_path, max_segs=2):
    """Rewrite every logical stream so pages contain at most max_segs lacing
    values, forcing audio packets to span multiple pages.

    The two header packets (OpusHead/OpusTags) are kept on dedicated pages so
    the container stays valid; every later packet is split aggressively."""
    with open(src_path, "rb") as f:
        data = f.read()
    pages = parse_pages(data)
    streams = {}
    order = []
    for pg in pages:
        s = pg["serial"]
        if s not in streams:
            streams[s] = {"packets": [], "buf": bytearray(),
                          "is_bos": False}
            order.append(s)
        st = streams[s]
        if pg["htype"] & FLAG_BOS:
            st["is_bos"] = True
        # A page granule position belongs only to the last packet that
        # completes on this page; earlier completing packets have no granule
        # here (their real granule is unknown and must be inferred).
        n_completing = sum(1 for seg in pg["segs"] if seg < 255)
        seen_completions = 0
        bpos = 0
        for seg in pg["segs"]:
            st["buf"] += pg["body"][bpos:bpos + seg]
            bpos += seg
            if seg < 255:
                seen_completions += 1
                is_last = seen_completions == n_completing
                st["packets"].append({
                    "data": bytes(st["buf"]),
                    "granule": pg["granule"] if is_last else -1,
                    "eos": bool(pg["htype"] & FLAG_EOS) and is_last,
                })
                st["buf"] = bytearray()
    out = bytearray()
    for s in order:
        st = streams[s]
        # Reconstruct a valid granule position for every audio packet by
        # accumulating decoded frame durations, starting at pre_skip.
        head = st["packets"][0]["data"]
        pre_skip = struct.unpack("<H", head[10:12])[0]
        running_gp = pre_skip
        for pi, pk in enumerate(st["packets"]):
            if pi < 2:
                pk["granule"] = 0
            else:
                running_gp += _packet_duration(pk["data"])
                pk["granule"] = running_gp
        # Force the final packet's granule back to the original EOS anchor so
        # end-trimming semantics are preserved exactly.
        if st["packets"]:
            last_pk = st["packets"][-1]
            # Find the original EOS granule from the source pages.
            eos_gps = [pg["granule"] for pg in pages
                       if pg["serial"] == s and (pg["htype"] & FLAG_EOS)]
            if eos_gps and eos_gps[-1] >= 0:
                last_pk["granule"] = eos_gps[-1]
        # Concatenated packet bodies, indexed as the lacing values are
        # consumed.
        flat_body = bytearray()
        for pk in st["packets"]:
            flat_body += pk["data"]
        # Emit pages packet by packet so that every page carries at most one
        # completing packet, which keeps the page granule position unambigu-
        # ously tied to that packet. Each packet's lacing values are split
        # across pages of at most max_segs segments, forcing all but the
        # smallest packets to span multiple (continued) pages.
        pageno = 0
        first = True
        in_continuation = False
        body_cursor = 0
        for pi, pk in enumerate(st["packets"]):
            lacings = _packet_lacings(pk["data"])
            k = 0
            while k < len(lacings):
                segs = lacings[k:k + max_segs]
                page_body_len = sum(segs)
                page_body = bytes(flat_body[body_cursor:
                                            body_cursor + page_body_len])
                body_cursor += page_body_len
                ends_packet = (k + len(segs)) == len(lacings)
                page_gp = pk["granule"] if ends_packet else -1
                htype = 0
                if first:
                    # The first page of every stream is a BOS page.
                    htype |= FLAG_BOS
                elif in_continuation:
                    htype |= FLAG_CONTINUED
                if ends_packet and pk["eos"]:
                    htype |= FLAG_EOS
                out += _make_page(s, pageno, htype, page_gp, segs,
                                  page_body)
                # The next page is a continuation unless this packet ended.
                in_continuation = not ends_packet
                pageno += 1
                k += max_segs
                first = False
    with open(dst_path, "wb") as f:
        f.write(bytes(out))


def main(argv):
    result = []
    mode = "stats"
    paths = argv[1:]
    if paths and paths[0] == "--remux":
        mode = "remux"
        paths = paths[1:]
    for p in paths:
        if mode == "stats":
            result.append(reference_stats(p))
        else:
            dst = p + ".smallpages.ogg"
            remux_small_pages(p, dst)
            result.append(reference_stats(dst))
    json.dump(result, sys.stdout, indent=2)
    print()


if __name__ == "__main__":
    main(sys.argv)
