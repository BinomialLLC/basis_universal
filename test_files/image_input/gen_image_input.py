# Generates the small image-input test files for basisu_api_test group "image" (api_test/at_image.cpp) from test_files/kodim23.png (the jli_* jpegli
# files also from test_files/bicycle_alpha.qoi and poster_200.png).
# Usage: gen_image_input.py <test_files dir> <out dir>                 the PIL-made files below
#        gen_image_input.py <test_files dir> <out dir> --wuffs_more        only the Pillow QOI/TGA/BMP/GIF files and their references (see gen_wuffs_more())
#        gen_image_input.py <test_files dir> <out dir> --wuffs_tools       only the ImageMagick/ffmpeg BMP/TGA/GIF files and their references (see gen_wuffs_tools())
#        gen_image_input.py <test_files dir> <out dir> --jpegli <cjpegli> only the jli_* jpegli files (see gen_jpegli() at the end)
#        gen_image_input.py <test_files dir> <out dir> --jxl <cjxl>       only the *.jxl JPEG XL files (see gen_jxl(); needs the PNGs here first)
#        gen_image_input.py <test_files dir> <out dir> --jxl2 <cjxl>      only the 2026-12-12 JPEG XL files (see gen_jxl2(); PAM/PPM inputs, no libpng)
#        gen_image_input.py <test_files dir> <out dir> --scans <cjpeg>    only the many-scan progressive JPEGs (see gen_scans())
#        gen_image_input.py <test_files dir> <out dir> --jxl_la <cjxl>    only the gray + alpha k23_64x48_la* files (see gen_jxl_la())
import sys, os
from PIL import Image
src_dir, out = sys.argv[1], sys.argv[2]
k = Image.open(os.path.join(src_dir, "kodim23.png")).convert("RGB")
def crop(w, h, x=200, y=250): return k.crop((x, y, x + w, y + h))

# jpegli-encoded JPEGs (jli_*.jpg). cjpegli isn't available everywhere, so these files are committed and this step only runs on request.
# Sources: test_files/ only (licensing). cjpegli: libjxl v0.11.2 (commit 332feb1), tools/cjpegli built in WSL (gcc 13.3, Release, system libpng);
# its jpeglib.h/jmorecfg.h/jerror.h/jconfig.h.in were copied from libjpeg-turbo 3.2.1-44-g4b393201. Pillow 10.2.0 made the intermediate PNGs. Each file is
# "cjpegli <intermediate PNG> <file> [options]" with:
#   jli_k23_768x512.jpg           test_files/kodim23.png                   (defaults: -d 1.0, progressive level 2, 4:4:4, no JFIF APP0)
#   jli_k23_768x512_base.jpg      test_files/kodim23.png                   -p 0 (baseline)
#   jli_k23_768x512_420.jpg       test_files/kodim23.png                   --chroma_subsampling=420
#   jli_k23_768x512_420_base.jpg  test_files/kodim23.png                   --chroma_subsampling=420 -p 0
#   jli_k23_768x512_gray.jpg      test_files/kodim23.png as gray (L)       (defaults: 1 component, progressive)
#   jli_k23_768x512_xyb.jpg       test_files/kodim23.png                   --xyb (components 'R','G','B' sampled 2x2/2x2/1x1 + an ICC profile
#                                 that maps them to sRGB; decoders that ignore ICC, like ours, output the raw XYB-derived values: colors are off.
#                                 The XYB files are structure / decode-consistency tests only, never color references)
#   jli_k23_101x147.jpg           kodim23 crop (200,250) 101x147           (defaults)
#   jli_k23_101x147_420_base.jpg  kodim23 crop (200,250) 101x147           --chroma_subsampling=420 -p 0
#   jli_k23_101x147_gray.jpg      kodim23 crop (200,250) 101x147 as gray   (defaults)
#   jli_k23_101x147_xyb.jpg       kodim23 crop (200,250) 101x147           --xyb
#   jli_k23_4096x7_420_base.jpg   kodim23 rows 250-256, 768x7 -> 4096x7 (bilinear)   --chroma_subsampling=420 -p 0
#   jli_bicycle_328x340.jpg       test_files/bicycle_alpha.qoi, alpha dropped (RGB kept as stored)   (defaults)
#   jli_poster_2048x2048.jpg      test_files/poster_200.png crop (0,400) 2000x2000 -> 2048x2048 (Lanczos)  (defaults)
def gen_jpegli(cjpegli, out_dir):
    import subprocess, tempfile
    tmp = tempfile.mkdtemp(prefix="jli_src_")  # the intermediate PNGs are left there
    def src(name, im):
        p = os.path.join(tmp, name); im.save(p); return p
    k23, k23g = src("k23.png", k), src("k23_gray.png", k.convert("L"))
    c101 = src("k23_101x147.png", crop(101, 147)); c101g = src("k23_101x147_gray.png", crop(101, 147).convert("L"))
    strip = src("k23_4096x7.png", k.crop((0, 250, 768, 257)).resize((4096, 7), Image.BILINEAR))
    bike = src("bicycle_328x340.png", Image.open(os.path.join(src_dir, "bicycle_alpha.qoi")).convert("RGBA").convert("RGB"))
    xm = src("poster_2048x2048.png", Image.open(os.path.join(src_dir, "poster_200.png")).convert("RGB").crop((0, 400, 2000, 2400)).resize((2048, 2048), Image.LANCZOS))
    s420, base = ["--chroma_subsampling=420"], ["-p", "0"]
    for s, name, opts in [(k23, "jli_k23_768x512", []), (k23, "jli_k23_768x512_base", base), (k23, "jli_k23_768x512_420", s420),
                          (k23, "jli_k23_768x512_420_base", s420 + base), (k23g, "jli_k23_768x512_gray", []), (k23, "jli_k23_768x512_xyb", ["--xyb"]),
                          (c101, "jli_k23_101x147", []), (c101, "jli_k23_101x147_420_base", s420 + base),
                          (c101g, "jli_k23_101x147_gray", []), (c101, "jli_k23_101x147_xyb", ["--xyb"]), (strip, "jli_k23_4096x7_420_base", s420 + base),
                          (bike, "jli_bicycle_328x340", []), (xm, "jli_poster_2048x2048", [])]:
        subprocess.run([cjpegli, s, os.path.join(out_dir, name + ".jpg"), "--quiet"] + opts, check=True)

if (len(sys.argv) >= 5) and (sys.argv[3] == "--jpegli"):
    gen_jpegli(sys.argv[4], out)
    sys.exit(0)
def with_alpha(im):
    im = im.convert("RGBA"); w, h = im.size; px = im.load()
    for y in range(h):
        for x in range(w):
            r, g, b, _ = px[x, y]
            a = (x * 255 // max(w - 1, 1)) if y < h // 2 else (255 if ((x // 3) & 1) else 0)
            px[x, y] = (r, g, b, a)
    return im
def P(n): return os.path.join(out, n)

# JPEG XL files (*.jxl) for BASISD_SUPPORT_IMAGE_DECODER_LIBJXL. Like the jpegli files they're committed, and this step only runs on request.
# Sources: test_files/ only (licensing): kodim23 crops and the committed k23_* PNGs/JPEG here. cjxl: libjxl v0.11.2 (vcpkg x64-windows-static-md,
# "cjxl v0.11.2 [AVX2,SSE4,SSSE3,SSE2]"); Pillow 11.3.0 and numpy made the intermediate files. Each file is "cjxl <source> <file> <options>":
#   LDR, lossless (-d 0: decodes to the source's pixels exactly, the api_test reference):
#     k23_61x37_ll, _rgba_ll, _gray_ll, _la_ll, _16_ll    k23_61x37.png, _rgba.png, _gray.png, _la.png, _16.png (16-bit gray: rounded to 8 bits)
#     k23_61x37_o2 .. _o8                                  k23_61x37_rgba.png with an EXIF orientation 2..8 (cjxl moves it into the codestream)
#     k23_61x37_lin_ll                                     k23_61x37.png, -x color_space=RGB_D65_SRG_Rel_Lin (linear transfer: as stored, m_is_srgb false)
#     k23_61x37_container_ll                               k23_61x37.png, --container=1 (ISO BMFF boxes)
#     k23_64x48_p3_ll                                      64x48 crop, -x color_space=RGB_D65_DCI_Rel_SRG (P3 primaries: as stored)
#     k23_1x1_ll, k23_13x7_ll, k23_255x3_ll                k23_1x1_rgba.png, k23_13x7.png, k23_255x3.png (odd sizes; the two crops written here)
#   LDR, lossy (XYB, -d 1: decoded to sRGB by libjxl):
#     k23_64x48_d1, _gray_d1, _alpha_d1                    64x48 crop, as gray (L), with_alpha()
#     k23_64x48_premul                                     with_alpha(64x48 crop) premultiplied here, --premultiply=1 (decoded straight)
#     k23_64x48_prog                                       64x48 crop, -p (progressive)
#     k23_64x48_p3_d1                                      64x48 crop, -x color_space=RGB_D65_DCI_Rel_SRG (wide gamut: converted to sRGB)
#     k23_256x256_d1                                       256x256 crop at (150,150) (threading: 64x64 blocks)
#     k23_32x32_anim                                       a 2-frame APNG (32x32 crops at (200,250) and (300,300), 100 ms each): the first frame is decoded
#   k23_64x48_jpeg                                         k23_64x48.jpg (cjxl's default lossless JPEG recompression: decoded to pixels)
#   HDR (the _hdr suffix; not supported yet: info only), the 61x37 crop as a 16-bit (x 257) PPM or a float PFM (x 4.0):
#     k23_61x37_pq_hdr (-d 0, -x color_space=RGB_D65_202_Rel_PeQ), k23_61x37_hlg_hdr (-d 1, RGB_D65_202_Rel_HLG),
#     k23_61x37_lin16_hdr (-d 0, RGB_D65_SRG_Rel_Lin, 16-bit), k23_61x37_float_hdr (-d 0, from the PFM: float samples)
#   cap_8192x1, cap_8193x1                               8192x1 / 8193x1 gray 128 PNGs, -d 0 (the JPEG XL size limit, 8192)
#   k23_61x37_iccfloat                                   the 61x37 crop as a float PFM, -d 0 -x icc_pathname=<the ICC profile of jli_k23_101x147_xyb.jpg>
#                                                        (float + ICC-only color: rejected)
#   Gray + alpha (gen_jxl_la(); cjxl v0.13.0, Linux gcc Release, Pillow 12.1.1): k23_64x48_la.png = with_alpha(64x48 crop) as gray + alpha (LA),
#   committed (the lossless file's reference); k23_64x48_la_ll (-d 0) and k23_64x48_la_d1 (-d 1) from the same pixels as a PAM (GRAYSCALE_ALPHA;
#   cjxl reads PAM without libpng).
def gen_jxl_la(cjxl, out_dir):
    import subprocess, tempfile
    im = with_alpha(crop(64, 48)).convert("LA")
    im.save(os.path.join(out_dir, "k23_64x48_la.png"))
    pam = os.path.join(tempfile.mkdtemp(prefix="jxl_la_"), "la.pam")  # left there
    open(pam, "wb").write(b"P7\nWIDTH %d\nHEIGHT %d\nDEPTH 2\nMAXVAL 255\nTUPLTYPE GRAYSCALE_ALPHA\nENDHDR\n" % im.size + im.tobytes())
    for name, opts in [("k23_64x48_la_ll", ["-d", "0"]), ("k23_64x48_la_d1", ["-d", "1"])]:
        subprocess.run([cjxl, pam, os.path.join(out_dir, name + ".jxl"), "--quiet"] + opts, check=True)

def gen_jxl(cjxl, out_dir):
    import subprocess, tempfile, numpy as np
    tmp = tempfile.mkdtemp(prefix="jxl_src_")  # the intermediate files are left there
    def src(name, im, **kw):
        p = os.path.join(tmp, name); im.save(p, **kw); return p
    def run(s, name, opts):
        subprocess.run([cjxl, s, os.path.join(out_dir, name + ".jxl"), "--quiet"] + opts, check=True)
    I = lambda n: os.path.join(out_dir, n)
    ll, d1 = ["-d", "0"], ["-d", "1"]
    for n in ["", "_rgba", "_gray", "_la", "_16"]:
        run(I("k23_61x37%s.png" % n), "k23_61x37%s_ll" % n, ll)
    rgba61 = Image.open(I("k23_61x37_rgba.png"))
    for o in range(2, 9):
        ex = Image.Exif(); ex[0x0112] = o
        run(src("o%d.png" % o, rgba61, exif=ex.tobytes()), "k23_61x37_o%d" % o, ll)
    run(I("k23_61x37.png"), "k23_61x37_lin_ll", ll + ["-x", "color_space=RGB_D65_SRG_Rel_Lin"])
    run(I("k23_61x37.png"), "k23_61x37_container_ll", ll + ["--container=1"])
    c64 = src("c64.png", crop(64, 48))
    run(c64, "k23_64x48_p3_ll", ll + ["-x", "color_space=RGB_D65_DCI_Rel_SRG"])
    run(I("k23_1x1_rgba.png"), "k23_1x1_ll", ll)
    # Their sources are committed too (the lossless files' api_test references).
    crop(13, 7).save(I("k23_13x7.png")); crop(255, 3).save(I("k23_255x3.png"))
    run(I("k23_13x7.png"), "k23_13x7_ll", ll)
    run(I("k23_255x3.png"), "k23_255x3_ll", ll)
    run(c64, "k23_64x48_d1", d1)
    run(src("c64g.png", crop(64, 48).convert("L")), "k23_64x48_gray_d1", d1)
    c64a = src("c64a.png", with_alpha(crop(64, 48)))
    run(c64a, "k23_64x48_alpha_d1", d1)
    # cjxl's --premultiply only marks the alpha as premultiplied: the pixels are premultiplied here first (round(c * a / 255)).
    pm = np.asarray(with_alpha(crop(64, 48)), dtype=np.uint32)
    pm[..., :3] = (pm[..., :3] * pm[..., 3:4] + 127) // 255
    run(src("c64pm.png", Image.fromarray(pm.astype(np.uint8))), "k23_64x48_premul", d1 + ["--premultiply=1"])
    run(c64, "k23_64x48_prog", d1 + ["-p"])
    run(c64, "k23_64x48_p3_d1", d1 + ["-x", "color_space=RGB_D65_DCI_Rel_SRG"])
    run(I("k23_64x48.jpg"), "k23_64x48_jpeg", [])
    run(src("c256.png", crop(256, 256, 150, 150)), "k23_256x256_d1", d1)
    run(src("anim.png", crop(32, 32), save_all=True, append_images=[crop(32, 32, 300, 300)], duration=100, loop=0), "k23_32x32_anim", d1)
    a = np.asarray(crop(61, 37), dtype=np.float64) / 255.0
    h, w = a.shape[:2]
    ppm = os.path.join(tmp, "c61_16.ppm")
    open(ppm, "wb").write(b"P6\n%d %d\n65535\n" % (w, h) + (a * 65535 + 0.5).astype(">u2").tobytes())
    pfm = os.path.join(tmp, "c61.pfm")
    open(pfm, "wb").write(b"PF\n%d %d\n-1.0\n" % (w, h) + (a * 4.0).astype("<f4")[::-1].tobytes())
    run(ppm, "k23_61x37_pq_hdr", ll + ["-x", "color_space=RGB_D65_202_Rel_PeQ"])
    run(ppm, "k23_61x37_hlg_hdr", d1 + ["-x", "color_space=RGB_D65_202_Rel_HLG"])
    run(ppm, "k23_61x37_lin16_hdr", ll + ["-x", "color_space=RGB_D65_SRG_Rel_Lin"])
    run(pfm, "k23_61x37_float_hdr", ll)
    # Float samples with only an ICC profile (no color encoding enum): rejected by the image API. The profile is the LUT-based one embedded in
    # jli_k23_101x147_xyb.jpg (committed here); the samples are the 61x37 crop in [0, 1].
    icc = os.path.join(tmp, "xyb.icc"); open(icc, "wb").write(Image.open(I("jli_k23_101x147_xyb.jpg")).info["icc_profile"])
    pfm1 = os.path.join(tmp, "c61_1.pfm")
    open(pfm1, "wb").write(b"PF\n%d %d\n-1.0\n" % (w, h) + a.astype("<f4")[::-1].tobytes())
    run(pfm1, "k23_61x37_iccfloat", ll + ["-x", "icc_pathname=" + icc])
    # The JPEG XL size limit (BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION, default 8192): 8192 wide accepted, 8193 rejected.
    run(src("cap_8192x1.png", Image.new("L", (8192, 1), 128)), "cap_8192x1", ll)
    run(src("cap_8193x1.png", Image.new("L", (8193, 1), 128)), "cap_8193x1", ll)
    gen_jxl_la(cjxl, out_dir)

# JPEG XL files added 2026-12-12 (cjxl v0.11.2 332feb1, built from source without libpng, so the inputs are PAM/PPM written here; Pillow 13.0.0, numpy 2.5.4):
#   k23_64x48_premul_ll       k23_64x48_lossless_alpha.webp premultiplied here (round(c * a / 255)), -d 0 --premultiply=1: decodes to exactly those
#                             premultiplied values (alpha is passed through as stored)
#   k23_61x37_ec8, _ec9       k23_61x37_rgba.png + 7 / 8 "Optional" extra channels (a gradient), -d 0: 8 extra channels (alpha counts) accepted, 9 rejected
#   k23_61x37_iccint          k23_61x37.png as an 8-bit PPM, -d 0 -x icc_pathname=<jli_k23_101x147_xyb.jpg's ICC profile>: integer samples whose
#                             color is only an ICC profile: accepted, decoded as stored
def gen_jxl2(cjxl, out_dir):
    import subprocess, tempfile, numpy as np
    tmp = tempfile.mkdtemp(prefix="jxl2_src_")  # the intermediate files are left there
    def run(s, name, opts):
        subprocess.run([cjxl, s, os.path.join(out_dir, name + ".jxl"), "--quiet"] + opts, check=True)
    I = lambda n: os.path.join(out_dir, n)
    def pam(name, a, tupltypes):
        h, w, d = a.shape
        p = os.path.join(tmp, name)
        hdr = "P7\nWIDTH %d\nHEIGHT %d\nDEPTH %d\nMAXVAL 255\n" % (w, h, d) + "".join("TUPLTYPE %s\n" % t for t in tupltypes) + "ENDHDR\n"
        open(p, "wb").write(hdr.encode("ascii") + a.astype(np.uint8).tobytes())
        return p
    pm = np.asarray(Image.open(I("k23_64x48_lossless_alpha.webp")).convert("RGBA"), dtype=np.uint32)
    pm[..., :3] = (pm[..., :3] * pm[..., 3:4] + 127) // 255
    run(pam("pm.pam", pm, ["RGB_ALPHA"]), "k23_64x48_premul_ll", ["-d", "0", "--premultiply=1"])
    rgba = np.asarray(Image.open(I("k23_61x37_rgba.png")).convert("RGBA"), dtype=np.uint32)
    h, w = rgba.shape[:2]
    for n in (7, 8):
        ec = np.stack([(np.arange(w)[None, :] * (i + 3) + np.arange(h)[:, None] * 5) % 256 + 0 * rgba[..., 0] for i in range(n)], axis=-1)
        run(pam("ec%d.pam" % n, np.concatenate([rgba, ec], axis=-1), ["RGB_ALPHA"] + ["Optional"] * n), "k23_61x37_ec%d" % (n + 1), ["-d", "0"])
    icc = os.path.join(tmp, "xyb.icc"); open(icc, "wb").write(Image.open(I("jli_k23_101x147_xyb.jpg")).info["icc_profile"])
    ppm = os.path.join(tmp, "c61.ppm"); Image.open(I("k23_61x37.png")).convert("RGB").save(ppm)
    run(ppm, "k23_61x37_iccint", ["-d", "0", "-x", "icc_pathname=" + icc])

# Progressive JPEGs with many scans (libjpeg-turbo 3.2.1 cjpeg-static, -scans, with rdswitch.c's MAX_SCANS raised from 100 to 1000; djpeg -maxscans
# 1000 decodes both): the libjpeg scan cap (256, basisu_image_transcoder.inl cJPEGMaxScans).
# k23_61x37.png's gray, -grayscale -scans <file>: a DC scan, then per AC coefficient k = 1..63 a first scan at Al = A (A + 1 for k <= E) and
# refinement scans down to Al 0, so 1 + 63 * (A + 1) + E scans:
#   k23_61x37_scans253.jpg    A = 3, E = 0: 253 scans (accepted)
#   k23_61x37_scans256.jpg    A = 3, E = 3: 256 scans (accepted: exactly the cap)
#   k23_61x37_scans257.jpg    A = 3, E = 4: 257 scans (rejected: one over)
#   k23_61x37_scans316.jpg    A = 4, E = 0: 316 scans (rejected)
def gen_scans(cjpeg, out_dir):
    import subprocess, tempfile
    tmp = tempfile.mkdtemp(prefix="scans_src_")
    I = lambda n: os.path.join(out_dir, n)
    pgm = os.path.join(tmp, "c61.pgm"); Image.open(I("k23_61x37.png")).convert("L").save(pgm)
    for a0, e, name in ((3, 0, "k23_61x37_scans253"), (3, 3, "k23_61x37_scans256"), (3, 4, "k23_61x37_scans257"), (4, 0, "k23_61x37_scans316")):
        lines = ["0: 0 0 0 0;"]
        for k in range(1, 64):
            a = a0 + (1 if k <= e else 0)
            lines.append("0: %d %d 0 %d;" % (k, k, a))
            for al in range(a - 1, -1, -1):
                lines.append("0: %d %d %d %d;" % (k, k, al + 1, al))
        assert len(lines) == 1 + 63 * (a0 + 1) + e
        sf = os.path.join(tmp, name + ".txt"); open(sf, "w").write("\n".join(lines) + "\n")
        subprocess.run([cjpeg, "-grayscale", "-scans", sf, "-outfile", I(name + ".jpg"), pgm], check=True)

if (len(sys.argv) >= 5) and (sys.argv[3] == "--jxl2"):
    gen_jxl2(sys.argv[4], out)
    sys.exit(0)
if (len(sys.argv) >= 5) and (sys.argv[3] == "--scans"):
    gen_scans(sys.argv[4], out)
    sys.exit(0)

if (len(sys.argv) >= 5) and (sys.argv[3] == "--jxl"):
    gen_jxl(sys.argv[4], out)
    sys.exit(0)
if (len(sys.argv) >= 5) and (sys.argv[3] == "--jxl_la"):
    gen_jxl_la(sys.argv[4], out)
    sys.exit(0)

# QOI, TGA, BMP and GIF files (Wuffs) and their PNG references (api_test image/wuffs_more: each must transcode byte-identically to its reference).
# Committed; this step only runs on request: gen_image_input.py <test_files dir> <out dir> --wuffs_more. Pillow 11.3.0 wrote them. Sources: the committed
# k23_61x37.png / _rgba.png / _gray.png here (so the pixels match them exactly), kodim23 crops, and test_files/bicycle_alpha.qoi (its reference PNG).
#   k23_61x37.qoi, _rgba.qoi             QOI RGB / RGBA (colorspace sRGB); k23_61x37_lin.qoi: RGB with the linear colorspace byte (still reported sRGB)
#   k23_61x37.tga, _rle.tga              TGA 24-bit: uncompressed bottom-up, RLE top-down
#   k23_61x37_rgba.tga, _rgba_rle.tga    TGA 32-bit: uncompressed top-down, RLE bottom-up; k23_61x37_gray.tga: 8-bit gray
#   k23_61x37.bmp                        BMP 24-bit bottom-up (Pillow)
#   k23_61x37_x.bmp                      BMP 32-bit BI_RGB from the RGBA image (Pillow): the 4th byte isn't alpha, the image is opaque (= k23_61x37.png)
#   (k23_61x37_rgba.bmp and the other BMP/TGA/GIF variants: gen_wuffs_tools() below)
#   k23_61x37_pal.gif, _pal_il.gif       a 64-color palette image, not interlaced / interlaced (reference k23_61x37_pal.png)
#   k23_61x37_pal_trns.gif               the same with transparent index 0, palette entry 0 black (reference k23_61x37_pal_trns0.png)
#   k23_32x32_anim.gif                   2 frames (kodim23 32x32 crops at (200,250) and (300,300)): the first is decoded (reference k23_32x32_anim_f0.png)
#   bicycle_alpha_ref.png                test_files/bicycle_alpha.qoi decoded by Pillow (the reference of the QOI stress image)
#   cap_16384x1.{qoi,tga,bmp,gif}, cap_16385x1.*   gray 128 at the dimension cap (accepted) and one over (rejected)
def gen_wuffs_more(out_dir):
    I = lambda n: os.path.join(out_dir, n)
    rgb = Image.open(I("k23_61x37.png")).convert("RGB")
    rgba = Image.open(I("k23_61x37_rgba.png")).convert("RGBA")
    gray = Image.open(I("k23_61x37_gray.png")).convert("L")
    rgb.save(I("k23_61x37.qoi"), colorspace="sRGB")
    rgba.save(I("k23_61x37_rgba.qoi"), colorspace="sRGB")
    rgb.save(I("k23_61x37_lin.qoi"))  # Pillow's default colorspace byte: 1 (linear)
    rgb.save(I("k23_61x37.tga"), rle=False, orientation=-1)
    rgb.save(I("k23_61x37_rle.tga"), rle=True, orientation=1)
    rgba.save(I("k23_61x37_rgba.tga"), rle=False, orientation=1)
    rgba.save(I("k23_61x37_rgba_rle.tga"), rle=True, orientation=-1)
    gray.save(I("k23_61x37_gray.tga"), rle=False)
    rgb.save(I("k23_61x37.bmp"))
    rgba.save(I("k23_61x37_x.bmp"))
    pal = rgb.quantize(colors=64, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal.save(I("k23_61x37_pal.png"))
    pal.save(I("k23_61x37_pal.gif"), interlace=0, optimize=False)
    pal.save(I("k23_61x37_pal_il.gif"), interlace=1, optimize=False)
    pt = pal.copy(); p = pt.getpalette(); p[0:3] = [0, 0, 0]; pt.putpalette(p)
    pt.save(I("k23_61x37_pal_trns0.png"), transparency=0)
    pt.save(I("k23_61x37_pal_trns.gif"), transparency=0, interlace=0, optimize=False)
    f0 = crop(32, 32).quantize(colors=64, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    f1 = crop(32, 32, 300, 300).quantize(colors=64, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    f0.save(I("k23_32x32_anim_f0.png"))
    f0.save(I("k23_32x32_anim.gif"), save_all=True, append_images=[f1], duration=100, loop=0, optimize=False, interlace=0)
    Image.open(os.path.join(src_dir, "bicycle_alpha.qoi")).convert("RGBA").save(I("bicycle_alpha_ref.png"))
    for w in (16384, 16385):
        g = Image.new("L", (w, 1), 128)
        g.convert("RGB").save(I("cap_%dx1.qoi" % w)); g.save(I("cap_%dx1.tga" % w), rle=True); g.save(I("cap_%dx1.bmp" % w)); g.save(I("cap_%dx1.gif" % w))

if (len(sys.argv) >= 4) and (sys.argv[3] == "--wuffs_more"):
    gen_wuffs_more(out)
    sys.exit(0)

# BMP, TGA and GIF variants Pillow can't write, made by ImageMagick (convert) and ffmpeg; committed, this step only runs on request (Linux/WSL):
# gen_image_input.py <test_files dir> <out dir> --wuffs_tools. Made with ImageMagick 6.9.12-98 Q16, ffmpeg 6.1.1 and Pillow 10.2.0 (WSL Ubuntu 24.04).
# Each file holds exactly its reference PNG's pixels (checked here with another decoder: Pillow, or ImageMagick / ffmpeg where Pillow can't read it).
# The references are Pillow PNGs: palette images (median cut, no dither) and 16-bit color images whose channels are already 5/6/4-bit values with
# the bits replicated ((v << 3) | (v >> 2) for 5 bits). ffmpeg's own RGB to 16-bit conversion rounds some values up, so the 16-bit files are
# encoded from those exact samples, given to ffmpeg as raw video (-f rawvideo): ffmpeg writes the BMP/TGA, the samples are the reference's.
#   k23_61x37_rgba.bmp                   ImageMagick BMP: 32-bit with an alpha mask (BITMAPV5HEADER, BI_BITFIELDS), bottom-up (ref k23_61x37_rgba.png)
#   k23_61x37_1bit.bmp, _4bit.bmp        ImageMagick BMP3 palette, 2 / 16 colors (refs k23_61x37_p2.png, _p16.png)
#   k23_61x37_8bit.bmp, _rle8.bmp        ImageMagick BMP3 palette, 64 colors, uncompressed / BI_RLE8 (ref k23_61x37_pal.png)
#   k23_61x37_555.bmp                    ffmpeg rgb555le: 16-bit BI_RGB (ref k23_61x37_q555.png)
#   k23_61x37_565.bmp, _444.bmp          ffmpeg rgb565le / rgb444le: 16-bit BI_BITFIELDS (refs k23_61x37_q565.png, _q444.png)
#   k23_61x37_cmap.tga                   ffmpeg pal8 TGA (color-mapped, 24-bit palette entries: opaque) (ref k23_61x37_pal.png)
#   k23_61x37_cmap_trns.tga              ffmpeg pal8 TGA from k23_61x37_pal_trns0.png (32-bit palette entries, index 0 transparent)
#   k23_61x37_16.tga                     ffmpeg rgb555le TGA, 16 bits per pixel (ref k23_61x37_q555.png)
#   k23_48x40_sub.gif                    ImageMagick GIF: a 48x40 canvas whose only frame is 32x24 at (5,7) (ref k23_32x24_f.png, the frame)
# Not made (no tool here writes them): RLE4 BMP (ImageMagick writes RLE8 only, ffmpeg no RLE), 15-bit TGA, top-down BMP, a GIF with no frames.
def gen_wuffs_tools(out_dir):
    import subprocess
    I = lambda n: os.path.join(out_dir, n)
    def run(*a): subprocess.run(list(a), check=True)
    def ff(src, dst, pix, *extra): run("ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", I(src), "-pix_fmt", pix, *extra, I(dst))
    def ffraw(path, pix):  # ffmpeg's decode of path as raw pix samples
        return subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-i", path, "-f", "rawvideo", "-pix_fmt", pix, "-"],
                              check=True, stdout=subprocess.PIPE).stdout
    def same_pixels(a, b, mode): return Image.open(a).convert(mode).tobytes() == Image.open(b).convert(mode).tobytes()
    rgb = Image.open(I("k23_61x37.png")).convert("RGB")
    for n in (2, 16):
        rgb.quantize(colors=n, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(I("k23_61x37_p%d.png" % n))
    def rep(bits): return lambda v: ((v >> (8 - bits)) << (8 - bits)) | ((v >> (8 - bits)) >> (2 * bits - 8))
    r, g, b = rgb.split()
    raws = {}  # pix_fmt -> its reference's samples, 16-bit little-endian (R, G, B fields from the high bits down)
    for name, bits, pix in (("q555", (5, 5, 5), "rgb555le"), ("q565", (5, 6, 5), "rgb565le"), ("q444", (4, 4, 4), "rgb444le")):
        q = Image.merge("RGB", [c.point(rep(n)) for c, n in zip((r, g, b), bits)])
        q.save(I("k23_61x37_%s.png" % name))
        raw = bytearray()
        for pr, pg, pb in q.getdata():
            v = ((pr >> (8 - bits[0])) << (bits[1] + bits[2])) | ((pg >> (8 - bits[1])) << bits[2]) | (pb >> (8 - bits[2]))
            raw += bytes((v & 255, v >> 8))
        raws[pix] = bytes(raw)
    import tempfile
    tmp = tempfile.mkdtemp(prefix="wuffs_tools_")  # the raw sample files are left there
    def ffraw_in(pix, dst, *extra):
        src = os.path.join(tmp, pix + ".raw"); open(src, "wb").write(raws[pix])
        run("ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", pix, "-s", "%dx%d" % rgb.size, "-i", src, "-pix_fmt", pix,
            *extra, I(dst))
    k.crop((200, 250, 232, 274)).quantize(colors=64, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).save(I("k23_32x24_f.png"))

    run("convert", I("k23_61x37_rgba.png"), "BMP:" + I("k23_61x37_rgba.bmp"))
    run("convert", I("k23_61x37_p2.png"), "BMP3:" + I("k23_61x37_1bit.bmp"))
    run("convert", I("k23_61x37_p16.png"), "BMP3:" + I("k23_61x37_4bit.bmp"))
    run("convert", I("k23_61x37_pal.png"), "-compress", "None", "BMP3:" + I("k23_61x37_8bit.bmp"))
    run("convert", I("k23_61x37_pal.png"), "-compress", "RLE", "BMP3:" + I("k23_61x37_rle8.bmp"))
    ffraw_in("rgb555le", "k23_61x37_555.bmp")
    ffraw_in("rgb565le", "k23_61x37_565.bmp")
    ffraw_in("rgb444le", "k23_61x37_444.bmp")
    ff("k23_61x37_pal.png", "k23_61x37_cmap.tga", "pal8", "-rle", "0")
    ff("k23_61x37_pal_trns0.png", "k23_61x37_cmap_trns.tga", "pal8", "-rle", "0")
    ffraw_in("rgb555le", "k23_61x37_16.tga", "-rle", "0")
    run("convert", I("k23_32x24_f.png"), "-page", "48x40+5+7", "GIF:" + I("k23_48x40_sub.gif"))

    # Checks with other decoders: the files must hold their references' pixels (and the variant asked for).
    for f, ref, mode in (("k23_61x37_rgba.bmp", "k23_61x37_rgba.png", "RGBA"), ("k23_61x37_1bit.bmp", "k23_61x37_p2.png", "RGB"),
                         ("k23_61x37_4bit.bmp", "k23_61x37_p16.png", "RGB"), ("k23_61x37_8bit.bmp", "k23_61x37_pal.png", "RGB"),
                         ("k23_61x37_rle8.bmp", "k23_61x37_pal.png", "RGB"), ("k23_61x37_cmap.tga", "k23_61x37_pal.png", "RGBA")):
        assert same_pixels(I(f), I(ref), mode), f
    # Pillow's report of the BMP compression (0 BI_RGB, 1 BI_RLE8, 3 BI_BITFIELDS) and ImageMagick's of the bit depth.
    for f, bits, comp in (("k23_61x37_1bit.bmp", "1/8-bit", 0), ("k23_61x37_4bit.bmp", "4/8-bit", 0), ("k23_61x37_8bit.bmp", "8-bit", 0), ("k23_61x37_rle8.bmp", "8-bit", 1),
                          ("k23_61x37_555.bmp", None, 0), ("k23_61x37_565.bmp", None, 3), ("k23_61x37_rgba.bmp", None, 3)):
        assert Image.open(I(f)).info.get("compression") == comp, f
        if bits:
            v = subprocess.run(["identify", "-verbose", I(f)], check=True, stdout=subprocess.PIPE, text=True).stdout
            assert ("Depth: " + bits) in v, f
    # ffmpeg's decode of each 16-bit file in its own sample format (no conversion) must be exactly the samples it was given.
    for f, pix in (("k23_61x37_555.bmp", "rgb555le"), ("k23_61x37_565.bmp", "rgb565le"), ("k23_61x37_444.bmp", "rgb444le"), ("k23_61x37_16.tga", "rgb555le")):
        assert ffraw(I(f), pix) == raws[pix], f
    for f, ref in (("k23_61x37_cmap_trns.tga", "k23_61x37_pal_trns0.png"),):
        assert ffraw(I(f), "rgba") == ffraw(I(ref), "rgba"), f
    gif = Image.open(I("k23_48x40_sub.gif"))
    assert (gif.size == (48, 40)) and (gif.convert("RGBA").crop((5, 7, 37, 31)).tobytes() == Image.open(I("k23_32x24_f.png")).convert("RGBA").tobytes())

if (len(sys.argv) >= 4) and (sys.argv[3] == "--wuffs_tools"):
    gen_wuffs_tools(out)
    sys.exit(0)

c64 = crop(64, 48)
c64.save(P("k23_64x48.jpg"), quality=85)
c64.convert("L").save(P("k23_64x48_gray.jpg"), quality=85)
c64.save(P("k23_64x48_prog.jpg"), quality=85, progressive=True)
c64.convert("CMYK").save(P("k23_64x48_cmyk.jpg"), quality=85)
c61 = crop(61, 37)
c61.save(P("k23_61x37.png"))
with_alpha(c61).save(P("k23_61x37_rgba.png"))
c61.convert("L").save(P("k23_61x37_gray.png"))
with_alpha(c61).convert("LA").save(P("k23_61x37_la.png"))
pal = c61.convert("P", palette=Image.ADAPTIVE, colors=64)
pal.save(P("k23_61x37_pal_trns.png"), transparency=0)
c61.convert("L").point(lambda v: v * 257, mode="I").convert("I;16").save(P("k23_61x37_16.png"))
c64.save(P("k23_64x48_lossy.webp"), quality=80)
with_alpha(c64).save(P("k23_64x48_lossy_alpha.webp"), quality=80)
c64.save(P("k23_64x48_lossless.webp"), lossless=True)
with_alpha(c64).save(P("k23_64x48_lossless_alpha.webp"), lossless=True)
crop(256, 128, 150, 200).save(P("k23_256x128.jpg"), quality=70)
with_alpha(crop(32, 32)).save(P("k23_32x32_rgba.png"))
for (w, h) in [(1, 1), (1, 8), (8, 1), (2, 2), (4, 4), (8, 4), (4, 8), (16, 2), (5, 3)]:
    with_alpha(crop(w, h)).save(P("k23_%dx%d_rgba.png" % (w, h)))
crop(1, 1).save(P("k23_1x1.jpg"), quality=90)
crop(7, 1).save(P("k23_7x1.jpg"), quality=90)
crop(1, 9).save(P("k23_1x9.jpg"), quality=90)
Image.new("L", (16385, 1), 128).save(P("cap_16385x1.png"))
Image.new("L", (16384, 1), 128).save(P("cap_16384x1.png"))
# Threading: 512x256 (128x64 blocks: 2+ rt_encode bands and 2 PVRTC1 bands), lossy WebP with alpha (Wuffs only, decoded in one call).
with_alpha(k.crop((128, 128, 640, 384))).save(P("k23_512x256_alpha.webp"), quality=60)

# An 8x8 RGB APNG whose default image (IDAT) isn't part of the animation and whose first frame is 4x4 at (2,2): pixels outside that frame
# aren't written by the decoder and get the background color Wuffs reports for that frame (8-bit RGB: opaque black). Written by hand: no tool
# here (Pillow 11.3, ImageMagick 6.9.12, ffmpeg) writes an APNG whose first frame is smaller than the image.
import struct, zlib
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
def raw(w, h, rgb): return zlib.compress(b"".join(b"\x00" + bytes(rgb) * w for _ in range(h)))
apng = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 2, 0, 0, 0)) + chunk(b"acTL", struct.pack(">II", 1, 0))
apng += chunk(b"IDAT", raw(8, 8, (255, 0, 0))) + chunk(b"fcTL", struct.pack(">IIIIIHHBB", 0, 4, 4, 2, 2, 1, 10, 0, 0))
apng += chunk(b"fdAT", struct.pack(">I", 1) + raw(4, 4, (0, 255, 0))) + chunk(b"IEND", b"")
open(P("apng_8x8_subframe.png"), "wb").write(apng)

# libjpeg streaming (api_test builds with small step/buffer constants, see at_image.cpp): multi-row steps with a partial last step and 3+ buffers
# (100x150, 101x147), the chroma subsamplings, gray and progressive at sizes that aren't multiples of 4, tall/narrow and wide/short shapes (2048x8: one
# step is over half the test buffer budget, so streaming stays single threaded), and tiny ones.
c100 = crop(100, 150)
c100.save(P("k23_100x150.jpg"), quality=85)
c100.save(P("k23_100x150_444.jpg"), quality=85, subsampling=0)
c100.save(P("k23_100x150_422.jpg"), quality=85, subsampling=1)
crop(101, 147).convert("L").save(P("k23_101x147_gray.jpg"), quality=85)
crop(101, 147).save(P("k23_101x147_prog.jpg"), quality=85, progressive=True)
crop(4, 512, 300, 0).save(P("k23_4x512.jpg"), quality=85)
k.crop((0, 250, 768, 258)).resize((2048, 8), Image.BILINEAR).save(P("k23_2048x8.jpg"), quality=85)
# Wide and short with a partial last block row (H % 4 != 0): y_flip's banded threaded encode with padding (image/y_flip/thread). 4096 wide = 1024
# blocks per row = one block row per band at any BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND up to 1024, so the 2 block rows are 2 bands, the last one padded.
for h in (5, 6, 7):
    k.crop((0, 250, 768, 250 + h)).resize((4096, h), Image.BILINEAR).save(P("k23_4096x%d.jpg" % h), quality=85)
# Wide gray, 3 block rows of 512 blocks: with api_test's test constants (80-block steps) 3 steps in one multithreaded buffer vs 3 rt_encode bands, so
# libjpeg_decode_method::cAuto takes groups (image/thread_auto: auto's groups pick stays observable).
k.crop((0, 250, 768, 262)).resize((2048, 12), Image.BILINEAR).convert("L").save(P("k23_2048x12_gray.jpg"), quality=85)
for (w, h) in [(1, 67), (67, 1), (5, 7)]:
    crop(w, h).save(P("k23_%dx%d.jpg" % (w, h)), quality=90)
# Tiny JPEGs: widths 2 mod 4, heights 2 and 3. k23_10x14.jpg is gray, k23_2x67.jpg progressive.
for (w, h) in [(2, 2), (2, 3), (3, 2), (6, 6), (66, 2)]:
    crop(w, h).save(P("k23_%dx%d.jpg" % (w, h)), quality=90)
crop(10, 14).convert("L").save(P("k23_10x14.jpg"), quality=90)
crop(2, 67).save(P("k23_2x67.jpg"), quality=90, progressive=True)
