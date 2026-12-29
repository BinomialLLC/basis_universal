# ktx_writer.py
#
# Minimal KTX (version 1) writer for one 2D GPU texture level, like the C++ create_ktx_texture_file() (encoder/basisu_gpu_texture.cpp)
# writes it: no key/value data, no mipmaps, arrays or cubemaps.
#
# Usage:
#     from ktx_writer import write_ktx1_file, KTX_GL_FORMATS, ASTC_GL_FORMATS
#     write_ktx1_file("out.ktx", blocks, width, height, *KTX_GL_FORMATS["etc1"])
#     write_ktx1_file("out.ktx", astc_blocks, width, height, *ASTC_GL_FORMATS[(10, 8)])

import struct

KTX1_IDENTIFIER = b"\xabKTX 11\xbb\r\n\x1a\n"

# GL base internal formats
GL_RED = 0x1903
GL_RG = 0x8227
GL_RGB = 0x1907
GL_RGBA = 0x1908

# Format name -> (glInternalFormat, glBaseInternalFormat), linear (non-sRGB) enums
KTX_GL_FORMATS = {
    "bc1":       (0x83F0, GL_RGB),    # GL_COMPRESSED_RGB_S3TC_DXT1_EXT
    "bc2":       (0x83F2, GL_RGBA),   # GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
    "bc3":       (0x83F3, GL_RGBA),   # GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
    "bc4":       (0x8DBB, GL_RED),    # GL_COMPRESSED_RED_RGTC1
    "bc5":       (0x8DBD, GL_RG),     # GL_COMPRESSED_RG_RGTC2
    "bc7":       (0x8E8C, GL_RGBA),   # GL_COMPRESSED_RGBA_BPTC_UNORM
    "etc1":      (0x8D64, GL_RGB),    # GL_ETC1_RGB8_OES
    "etc2_rgb":  (0x9274, GL_RGB),    # GL_COMPRESSED_RGB8_ETC2
    "etc2_rgba": (0x9278, GL_RGBA),   # GL_COMPRESSED_RGBA8_ETC2_EAC
    "astc4x4":   (0x93B0, GL_RGBA),   # GL_COMPRESSED_RGBA_ASTC_4x4_KHR
    "eac_r11":   (0x9270, GL_RED),    # GL_COMPRESSED_R11_EAC
    "eac_rg11":  (0x9272, GL_RG),     # GL_COMPRESSED_RG11_EAC
}

# Every 2D ASTC block size: (block width, block height) -> GL_COMPRESSED_RGBA_ASTC_<w>x<h>_KHR. The same enums hold ASTC LDR and ASTC HDR
# blocks (TF_ASTC_LDR_*_RGBA and TF_ASTC_HDR_*_RGBA, e.g. a standard ASTC HDR 10x8 KTX2's copy target), as in the C++ KTX1 writer.
ASTC_GL_FORMATS = {dims: (0x93B0 + i, GL_RGBA) for i, dims in enumerate(
    [(4, 4), (5, 4), (5, 5), (6, 5), (6, 6), (8, 5), (8, 6), (8, 8), (10, 5), (10, 6), (10, 8), (10, 10), (12, 10), (12, 12)])}


def write_ktx1_file(filename: str, blocks: bytes, width: int, height: int, gl_internal_format: int, gl_base_internal_format: int) -> None:
    """Write one compressed 2D level (blocks: the raw block data, a multiple of 4 bytes) as a KTX1 file."""
    if len(blocks) & 3:
        raise ValueError(f"KTX1 image size must be a multiple of 4 bytes, got {len(blocks)}")
    header = KTX1_IDENTIFIER + struct.pack(
        "<13I",
        0x04030201,               # endianness
        0, 1, 0,                  # glType, glTypeSize, glFormat (0, 1, 0 for compressed formats)
        gl_internal_format,
        gl_base_internal_format,
        width, height, 0,         # pixelWidth, pixelHeight, pixelDepth
        0, 1, 1,                  # numberOfArrayElements, numberOfFaces, numberOfMipmapLevels
        0)                        # bytesOfKeyValueData
    with open(filename, "wb") as f:
        f.write(header)
        f.write(struct.pack("<I", len(blocks)))   # imageSize
        f.write(blocks)
