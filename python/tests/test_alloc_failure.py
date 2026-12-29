# Allocation failures and buffer cleanup in the Python layer. bu_alloc()/bt_alloc() return 0 when they fail: the wrappers must
# raise instead of writing through that pointer (address 0 on the native backend: a segfault; on WASM: silent corruption of the
# module's heap), and every buffer they allocate must be freed on every path, including an exception while reading the output.
# Allocation failure is simulated by replacing the backend's alloc function; after each test the backend must still work.
import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, TranscoderTextureFormat as TF
from tests.conftest import get_backend, skip_predates
from tests.helpers import make_swirl, make_hdr, LDR_FLAGS, HDR_FLAGS


def _enc_backend(encoder):
    return encoder._native if encoder._native else encoder._wasm


def _ktx2(encoder, hdr=False):
    if hdr:
        return encoder.compress(make_hdr(16, 16), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
    return encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)


class _AllocRecorder:
    """Wraps a backend's alloc/free: fail_at = the 0-based alloc call index that returns 0 (None = never fail).
    Records live allocations, so a test can check that everything allocated was freed."""
    def __init__(self, alloc, free, fail_at=None):
        self.alloc_fn, self.free_fn, self.fail_at = alloc, free, fail_at
        self.calls = 0
        self.live = set()

    def alloc(self, size):
        i = self.calls
        self.calls += 1
        if i == self.fail_at:
            return 0
        p = self.alloc_fn(size)
        if p:
            self.live.add(p)
        return p

    def free(self, ptr):
        self.live.discard(ptr)
        return self.free_fn(ptr)


# ---------------------------------------------------------------------------------------------------------------------------
# Encoder
# ---------------------------------------------------------------------------------------------------------------------------
def _patch_encoder_alloc(monkeypatch, encoder, fail_at):
    b = _enc_backend(encoder)
    rec = _AllocRecorder(b.alloc, b.free, fail_at)
    monkeypatch.setattr(b, "alloc", rec.alloc)
    monkeypatch.setattr(b, "free", rec.free)
    return rec


def test_compress_source_alloc_failure_raises(monkeypatch, encoder):
    rec = _patch_encoder_alloc(monkeypatch, encoder, fail_at=0)
    with pytest.raises(RuntimeError, match="failed allocating"):
        encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    assert rec.calls == 1 and not rec.live
    assert encoder.last_stats is None
    monkeypatch.undo()
    assert _ktx2(encoder)   # the encoder still works


def test_compress_hdr_source_alloc_failure_raises(monkeypatch, encoder):
    rec = _patch_encoder_alloc(monkeypatch, encoder, fail_at=0)
    with pytest.raises(RuntimeError, match="failed allocating"):
        encoder.compress(make_hdr(16, 16), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
    assert not rec.live
    monkeypatch.undo()
    assert _ktx2(encoder, hdr=True)


@pytest.mark.parametrize("fail_at", [1, 2, 3])
def test_compress_mip_level_alloc_failure_frees_earlier_buffers(monkeypatch, encoder, fail_at):
    # allocation 0 = level 0 (the source image), 1+ = the user-supplied levels 1, 2, 3
    img = make_swirl(16, 16)
    mips = [make_swirl(8, 8), make_swirl(4, 4), make_swirl(2, 2)]
    rec = _patch_encoder_alloc(monkeypatch, encoder, fail_at=fail_at)
    with pytest.raises(RuntimeError, match=f"failed allocating .* mip level {fail_at}"):
        encoder.compress(img, format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS, mip_levels=mips)
    assert rec.calls == fail_at + 1
    assert not rec.live, "buffers allocated before the failure were not freed"
    monkeypatch.undo()
    assert encoder.compress(img, format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS, mip_levels=mips)


def test_compress_success_frees_everything(monkeypatch, encoder):
    rec = _patch_encoder_alloc(monkeypatch, encoder, fail_at=None)
    data = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS,
                            mip_levels=[make_swirl(8, 8), make_swirl(4, 4)])
    assert data and rec.calls == 3 and not rec.live


def test_wasm_add_key_value_alloc_failure_raises(monkeypatch):
    encoder = get_backend("enc", "wasm")
    b = encoder._wasm
    for fail_at in (0, 1):
        rec = _AllocRecorder(b.alloc, b.free, fail_at)
        monkeypatch.setattr(b, "alloc", rec.alloc)
        monkeypatch.setattr(b, "free", rec.free)
        p = b.new_params()
        try:
            with pytest.raises(RuntimeError, match="failed allocating"):
                b.add_key_value(p, b"mykey", b"myvalue\0")
        finally:
            b.delete_params(p)
        assert not rec.live
        monkeypatch.undo()
    assert encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS,
                            key_values={"mykey": "myvalue"})


def test_wasm_get_error_string_alloc_failure_raises(monkeypatch):
    b = get_backend("enc", "wasm")._wasm
    if "bu_get_error_string" not in b.exports:
        skip_predates("WASM", "WASM encoder module predates bu_get_error_string")
    monkeypatch.setattr(b, "alloc", lambda size: 0)
    with pytest.raises(RuntimeError, match="failed allocating"):
        b.get_error_string(1)
    monkeypatch.undo()
    assert b.get_error_string(1)


# ---------------------------------------------------------------------------------------------------------------------------
# Transcoder: the decode/transcode methods that take an open handle
# ---------------------------------------------------------------------------------------------------------------------------
_TRANSCODE_CALLS = {
    "decode_rgba_handle":     (False, lambda tr, h: tr.decode_rgba_handle(h)),
    "decode_rgba_hdr_handle": (True,  lambda tr, h: tr.decode_rgba_hdr_handle(h)),
    "transcode_tfmt_handle":  (False, lambda tr, h: tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA)),
    "transcode_handle":       (False, lambda tr, h: tr.transcode_handle(h, "BC7")),
}


class _ReadError(Exception):
    pass


def _patch_transcoder_alloc(monkeypatch, transcoder, fail_at):
    rec = _AllocRecorder(transcoder._alloc, transcoder._free, fail_at)
    monkeypatch.setattr(transcoder, "_alloc", rec.alloc)
    monkeypatch.setattr(transcoder, "_free", rec.free)
    return rec


@pytest.mark.parametrize("name", list(_TRANSCODE_CALLS))
def test_transcode_alloc_failure_raises(monkeypatch, encoder, transcoder, name):
    hdr, call = _TRANSCODE_CALLS[name]
    h = transcoder.open(_ktx2(encoder, hdr))
    try:
        rec = _patch_transcoder_alloc(monkeypatch, transcoder, fail_at=0)
        with pytest.raises(RuntimeError, match="Failed allocating"):
            call(transcoder, h)
        assert rec.calls == 1 and not rec.live
        monkeypatch.undo()
        assert len(call(transcoder, h)) > 0   # the handle and the backend still work
    finally:
        transcoder.close(h)


@pytest.mark.parametrize("name", list(_TRANSCODE_CALLS))
def test_transcode_read_exception_frees_output(monkeypatch, encoder, transcoder, name):
    # an exception while reading the output back used to leak the output buffer
    hdr, call = _TRANSCODE_CALLS[name]
    h = transcoder.open(_ktx2(encoder, hdr))
    try:
        rec = _patch_transcoder_alloc(monkeypatch, transcoder, fail_at=None)
        def bad_read(ptr, size):
            raise _ReadError()
        monkeypatch.setattr(transcoder, "_read", bad_read)
        with pytest.raises(_ReadError):
            call(transcoder, h)
        assert rec.calls == 1 and not rec.live, "output buffer leaked"
        monkeypatch.undo()
        assert len(call(transcoder, h)) > 0
    finally:
        transcoder.close(h)


@pytest.mark.parametrize("name", list(_TRANSCODE_CALLS))
@pytest.mark.parametrize("fail_fn,msg", [("_ktx2_start_transcoding", "start_transcoding failed"),
                                         ("_ktx2_transcode_image_level", "transcode_image_level failed")])
def test_transcode_failure_frees_output(monkeypatch, encoder, transcoder, name, fail_fn, msg):
    hdr, call = _TRANSCODE_CALLS[name]
    h = transcoder.open(_ktx2(encoder, hdr))
    try:
        rec = _patch_transcoder_alloc(monkeypatch, transcoder, fail_at=None)
        monkeypatch.setattr(transcoder, fail_fn, lambda *args: False)
        with pytest.raises(RuntimeError, match=msg):
            call(transcoder, h)
        assert rec.calls == 1 and not rec.live
        monkeypatch.undo()
        assert len(call(transcoder, h)) > 0
    finally:
        transcoder.close(h)


@pytest.mark.parametrize("name", list(_TRANSCODE_CALLS))
def test_transcode_success_frees_output(monkeypatch, encoder, transcoder, name):
    hdr, call = _TRANSCODE_CALLS[name]
    h = transcoder.open(_ktx2(encoder, hdr))
    try:
        rec = _patch_transcoder_alloc(monkeypatch, transcoder, fail_at=None)
        out = call(transcoder, h)
        assert len(out) > 0 and rec.calls == 1 and not rec.live
    finally:
        transcoder.close(h)


def test_transcode_output_unchanged(encoder, transcoder):
    # the refactored paths return the same data as before: RGBA32 decode == transcode_tfmt_handle(TF_RGBA32), etc.
    data = _ktx2(encoder)
    with transcoder.open(data) as h:
        px = transcoder.decode_rgba_handle(h)
        assert px.shape == (16, 16, 4) and px.dtype == np.uint8
        assert px.tobytes() == transcoder.transcode_tfmt_handle(h, TF.TF_RGBA32)
        bc7, tfmt, bw, bh = transcoder.transcode_handle(h, "BC7")
        assert (tfmt, bw, bh) == (TF.TF_BC7_RGBA, 4, 4) and bc7 == transcoder.transcode_tfmt_handle(h, TF.TF_BC7_RGBA)
    with transcoder.open(_ktx2(encoder, hdr=True)) as h:
        hdr = transcoder.decode_rgba_hdr_handle(h)
        assert hdr.shape == (16, 16, 4) and hdr.dtype == np.float32
        half = np.frombuffer(transcoder.transcode_tfmt_handle(h, TF.TF_RGBA_HALF), dtype=np.float16)
        assert np.array_equal(hdr.reshape(-1), half.astype(np.float32))
