# KTX2 handle safety: close() is idempotent, a closed handle can't be used, handles work as context managers, and a
# handle can't be used with a Transcoder other than the one that opened it. Before this, a double close aborted the
# interpreter (native) or corrupted the module's heap (WASM), and use after close read freed memory.
import pytest

from basisu_py.constants import BasisTexFormat as BTF
from tests.conftest import get_backend, BACKENDS
from tests.helpers import make_swirl, LDR_FLAGS


def _ktx2(encoder):
    return encoder.compress(make_swirl(32, 32), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)


def test_double_close_is_noop(encoder, transcoder):
    h = transcoder.open(_ktx2(encoder))
    assert not h.closed
    transcoder.close(h)
    assert h.closed
    transcoder.close(h)  # must not crash or raise
    h.close()            # the handle's own close() too
    assert h.closed


def test_use_after_close_raises(encoder, transcoder):
    h = transcoder.open(_ktx2(encoder))
    assert transcoder.get_width(h) == 32
    transcoder.close(h)
    with pytest.raises(ValueError, match="closed"):
        transcoder.get_width(h)
    with pytest.raises(ValueError, match="closed"):
        transcoder.get_levels(h)
    with pytest.raises(ValueError, match="closed"):
        transcoder.get_key_names(h)


def test_context_manager_closes(encoder, transcoder):
    data = _ktx2(encoder)
    with transcoder.open(data) as h:
        assert transcoder.get_height(h) == 32
    assert h.closed

    # Also closed when the with block raises
    with pytest.raises(RuntimeError, match="boom"):
        with transcoder.open(data) as h2:
            raise RuntimeError("boom")
    assert h2.closed


def test_handle_from_other_transcoder_raises(encoder, backend):
    other_name = "wasm" if backend == "native" else "native"
    if other_name not in BACKENDS:
        pytest.skip("no other backend")
    tr = get_backend("tr", backend)
    other = get_backend("tr", other_name)
    h = tr.open(_ktx2(encoder))
    try:
        with pytest.raises(ValueError, match="different Transcoder"):
            other.get_width(h)
        with pytest.raises(ValueError, match="different Transcoder"):
            other.close(h)
        assert not h.closed  # the failed close() on the wrong Transcoder must leave it open
    finally:
        tr.close(h)
    assert h.closed


def test_copy_and_ownerless_close_raise(encoder, transcoder):
    import copy
    from basisu_py.transcoder import KTX2Handle
    h = transcoder.open(_ktx2(encoder))
    try:
        with pytest.raises(TypeError):
            copy.copy(h)
        with pytest.raises(TypeError):
            copy.deepcopy(h)
        # A hand-built handle has no owner: it counts as closed, so its own close() (and a with block) does nothing
        alias = KTX2Handle(h.ptr, h.handle)
        assert alias.closed
        alias.close()
        with alias:
            pass
        assert not h.closed
    finally:
        transcoder.close(h)
    assert h.closed


def test_replace_alias_after_close(encoder, transcoder):
    # dataclasses.replace() bypasses __copy__: the copy shares the original's token, so once either is closed the
    # other is rejected (previously: use after free, then a double free on close).
    import dataclasses
    h = transcoder.open(_ktx2(encoder))
    r = dataclasses.replace(h)
    assert transcoder.get_width(r) == 32   # same open file, still usable while open
    transcoder.close(h)
    assert r.closed
    with pytest.raises(ValueError, match="closed"):
        transcoder.get_width(r)
    transcoder.close(r)  # no-op, must not double free
    r.close()


def test_hand_built_handle_rejected(encoder, transcoder):
    from basisu_py.transcoder import KTX2Handle
    h = transcoder.open(_ktx2(encoder))
    try:
        alias = KTX2Handle(h.ptr, h.handle)
        with pytest.raises(ValueError):
            transcoder.get_width(alias)
        with pytest.raises(ValueError):
            transcoder.close(alias)
        assert not h.closed
    finally:
        transcoder.close(h)
    alias2 = KTX2Handle(1234, 5678)
    with pytest.raises(ValueError):
        transcoder.close(alias2)


def test_non_handle_arguments_rejected(transcoder):
    with pytest.raises(TypeError):
        transcoder.get_width(12345)
    with pytest.raises(TypeError):
        transcoder.close(None)


def test_pickle_rejected(encoder, transcoder):
    import pickle
    h = transcoder.open(_ktx2(encoder))
    try:
        with pytest.raises(TypeError, match="pickled"):
            pickle.dumps(h)
    finally:
        transcoder.close(h)


def test_handle_from_other_wasm_transcoder_raises(encoder):
    # Two WASM Transcoders have separate heaps: a foreign handle would read/free the wrong instance's memory.
    from basisu_py import Transcoder
    from basisu_py.transcoder import TranscoderBackend
    tr = get_backend("tr", "wasm")
    other = Transcoder(backend=TranscoderBackend.WASM)
    h = tr.open(_ktx2(encoder))
    try:
        with pytest.raises(ValueError, match="different Transcoder"):
            other.get_width(h)
        with pytest.raises(ValueError, match="different Transcoder"):
            other.close(h)
        assert not h.closed
    finally:
        tr.close(h)


def test_closed_handle_releases_owner(encoder, transcoder):
    h = transcoder.open(_ktx2(encoder))
    transcoder.close(h)
    assert h._owner is None


def test_stale_copy_rejected_after_raw_handle_reuse(encoder, transcoder):
    # After close, the backend may hand the same raw handle (and data pointer) to the next open(): a stale copy of the
    # old handle must not be able to reach (or close) the new file. Whether the allocator really hands it back is up to
    # the backend (the Windows heap's Low Fragmentation Heap picks a random free slot), so the reuse case is built
    # directly: copies carrying the closed open's token but the new open's raw handle and pointer, so only the token
    # check can reject them. They're made before r is used (using a stale copy clears its owner and token).
    import dataclasses
    data = _ktx2(encoder)
    h = transcoder.open(data)
    r = dataclasses.replace(h)
    transcoder.close(h)
    h2 = transcoder.open(data)
    try:
        stale_use = dataclasses.replace(r, handle=h2.handle, ptr=h2.ptr)
        stale_close = dataclasses.replace(r, handle=h2.handle, ptr=h2.ptr)
        with pytest.raises(ValueError, match="closed"):
            transcoder.get_width(stale_use)
        transcoder.close(stale_close)  # no-op: must not close h2's file
        stale_close.close()
        assert stale_close.closed and stale_close._owner is None
        assert not h2.closed and transcoder.get_width(h2) == 32
        # The natural copy too, whether or not its raw handle was reused
        with pytest.raises(ValueError, match="closed"):
            transcoder.get_width(r)
        transcoder.close(r)  # no-op
        assert not h2.closed and transcoder.get_width(h2) == 32
        assert r != h2 and h != h2 and stale_use != h2   # identity equality
    finally:
        transcoder.close(h2)
    assert h2.closed


def test_close_frees_recorded_pointer(encoder, transcoder):
    # close() must free the pointer recorded by open(), not the (mutable) one in the handle object
    import dataclasses
    data = _ktx2(encoder)
    h = transcoder.open(data)
    real_ptr, raw = h.ptr, h.handle
    r = dataclasses.replace(h, ptr=h.ptr + 16)
    freed = []
    orig_free = transcoder._free
    def rec(p):
        # Record, and only really free the expected pointer: a wrong free would abort the process (native) or corrupt
        # the shared WASM heap before the assertion below could report it
        freed.append(p)
        return orig_free(p) if p == real_ptr else None
    transcoder._free = rec
    try:
        transcoder.close(r)      # closes the open file via the copy; must free the real pointer
    finally:
        transcoder._free = orig_free
    assert freed == [real_ptr]
    assert raw not in transcoder._live
    assert h.closed and r.closed
    for _ in range(3):           # heap still healthy: open/decode/close works
        with transcoder.open(data) as h3:
            assert transcoder.get_width(h3) == 32


def test_stale_copy_releases_owner(encoder, transcoder):
    import dataclasses
    h = transcoder.open(_ktx2(encoder))
    r = dataclasses.replace(h)
    transcoder.close(r)
    assert h.closed
    transcoder.close(h)          # no-op, and drops the stale copy's reference to the Transcoder
    assert h._owner is None
