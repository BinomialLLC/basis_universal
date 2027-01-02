# Makes the study's Zstd test streams with Python 3.14's standard compression.zstd (libzstd), plus clearly labelled EDITED test data.
import struct, sys, os
from compression import zstd
from compression.zstd import ZstdCompressor, CompressionParameter, get_frame_info, decompress, ZstdError
out = sys.argv[1]
data = bytes(((i * 7) ^ (i >> 3)) & 0xFF for i in range(1000))
files = {}
# --- real streams from the standard library
files['std_data1000_fcs.zst'] = zstd.compress(data)                                   # one-shot: FCS = 1000
files['std_empty_fcs0.zst'] = zstd.compress(b'')                                       # one-shot empty: FCS = 0
c = ZstdCompressor(); files['std_stream_data1000_nofcs.zst'] = c.compress(data) + c.flush()   # streaming, no pledged size
c = ZstdCompressor(); files['std_stream_empty.zst'] = c.compress(b'') + c.flush()             # streaming empty (libzstd may still know the size)
c = ZstdCompressor(options={CompressionParameter.content_size_flag: 0}); files['std_flag0_data1000_nofcs.zst'] = c.compress(data, mode=ZstdCompressor.FLUSH_FRAME)
c = ZstdCompressor(options={CompressionParameter.content_size_flag: 0}); files['std_flag0_empty_nofcs.zst'] = c.compress(b'', mode=ZstdCompressor.FLUSH_FRAME)
# concatenations of real frames (valid multi-frame Zstd data, like `cat a.zst b.zst`)
files['cat_empty_fcs0+data1000.zst'] = files['std_empty_fcs0.zst'] + files['std_data1000_fcs.zst']
files['cat_data1000+empty_fcs0.zst'] = files['std_data1000_fcs.zst'] + files['std_empty_fcs0.zst']
files['cat_flag0empty_nofcs+data1000.zst'] = files['std_flag0_empty_nofcs.zst'] + files['std_data1000_fcs.zst']
# --- EDITED test data (hand-made bytes; not produced by any encoder)
def raw_frame(fcs, payload):
    bh = (len(payload) << 3) | 1
    return struct.pack('<IBB', 0xFD2FB528, 0x20, fcs) + bytes((bh & 255, (bh >> 8) & 255, bh >> 16)) + payload
def rle_frame(fcs, val, n):
    bh = (n << 3) | 2 | 1
    return struct.pack('<IBB', 0xFD2FB528, 0x20, fcs) + bytes((bh & 255, (bh >> 8) & 255, bh >> 16, val))
def skippable(payload):
    return struct.pack('<II', 0x184D2A50, len(payload)) + payload
files['EDITED_declared0_raw16.zst'] = raw_frame(0, b'\xab' * 16)
files['EDITED_declared0_rle5000.zst'] = rle_frame(0, 0x11, 5000)
files['EDITED_skippable_only.zst'] = skippable(b'\x01' * 8)
files['EDITED_skippable+data1000.zst'] = skippable(b'\x01' * 8) + files['std_data1000_fcs.zst']
files['EDITED_empty_fcs0+garbage12.zst'] = files['std_empty_fcs0.zst'] + b'\xee' * 12
for name, b in files.items():
    open(os.path.join(out, name), 'wb').write(b)
    try:
        fi = get_frame_info(b); fcs = fi.decompressed_size
    except Exception as e:
        fcs = 'ERR'
    try:
        d = decompress(b); dec = f'{len(d)}B'
    except ZstdError as e:
        dec = 'ZstdError'
    print(f'{name:40s} {len(b):5d}B  python get_frame_info().decompressed_size={fcs!s:5s}  python decompress()={dec}')
