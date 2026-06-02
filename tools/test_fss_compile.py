#!/usr/bin/env python3
"""
test_fss_compile.py — tests for fss_compile.py.

Run directly:
    tools/test_fss_compile.py

Exit 0 on all-pass, 1 on any failure.
Prints one line per test: PASS test_xxx or FAIL test_xxx: <reason>.

No external dependencies (no pytest).  Uses subprocess to call
fss_compile.py so we test it end-to-end.
"""

import os
import re
import subprocess
import sys
import tempfile

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

# Resolve paths relative to the repo root (one level up from tools/)
_HERE      = os.path.dirname(os.path.abspath(__file__))
_REPO      = os.path.dirname(_HERE)
_COMPILE   = os.path.join(_HERE, 'fss_compile.py')

TLM_SHAPE    = os.path.join(_REPO, 'known_carriers', 'tlm', 'transaction.jsonnet')
CONFIG_SHAPE = os.path.join(_REPO, 'core_protocols', 'config', 'param_request.jsonnet')
SIM_SHAPE    = os.path.join(_REPO, 'core_protocols', 'sim-events', 'event.jsonnet')

_ID_RE = re.compile(r'^[0-9a-f]{16}$')

_results = []

def run(path: str):
    """Run fss_compile.py on a shape file; return (returncode, stdout, stderr)."""
    result = subprocess.run(
        [sys.executable, _COMPILE, path],
        capture_output=True,
        text=True,
    )
    return result.returncode, result.stdout, result.stderr

def extract_id(stdout: str) -> str | None:
    """Pull the carrier id out of fss_compile.py's output."""
    for line in stdout.splitlines():
        if line.startswith('carrier id:'):
            return line.split(':', 1)[1].strip()
    return None

def record(name: str, passed: bool, reason: str = ''):
    tag = 'PASS' if passed else 'FAIL'
    msg = f"{tag} {name}"
    if not passed and reason:
        msg += f": {reason}"
    print(msg)
    _results.append(passed)

# ---------------------------------------------------------------------------
# Test 1 — all three shapes compile cleanly and produce a valid id
# ---------------------------------------------------------------------------

def test_tlm_compiles():
    rc, out, err = run(TLM_SHAPE)
    if rc != 0:
        record('test_tlm_compiles', False, f"exit {rc}: {err.strip()}")
        return
    carrier_id = extract_id(out)
    if carrier_id is None:
        record('test_tlm_compiles', False, "no 'carrier id:' line in output")
        return
    if not _ID_RE.match(carrier_id):
        record('test_tlm_compiles', False, f"id {carrier_id!r} does not match [0-9a-f]{{16}}")
        return
    record('test_tlm_compiles', True)
    return carrier_id

def test_config_compiles():
    rc, out, err = run(CONFIG_SHAPE)
    if rc != 0:
        record('test_config_compiles', False, f"exit {rc}: {err.strip()}")
        return
    carrier_id = extract_id(out)
    if carrier_id is None:
        record('test_config_compiles', False, "no 'carrier id:' line in output")
        return
    if not _ID_RE.match(carrier_id):
        record('test_config_compiles', False, f"id {carrier_id!r} does not match [0-9a-f]{{16}}")
        return
    record('test_config_compiles', True)
    return carrier_id

def test_sim_compiles():
    rc, out, err = run(SIM_SHAPE)
    if rc != 0:
        record('test_sim_compiles', False, f"exit {rc}: {err.strip()}")
        return
    carrier_id = extract_id(out)
    if carrier_id is None:
        record('test_sim_compiles', False, "no 'carrier id:' line in output")
        return
    if not _ID_RE.match(carrier_id):
        record('test_sim_compiles', False, f"id {carrier_id!r} does not match [0-9a-f]{{16}}")
        return
    record('test_sim_compiles', True)
    return carrier_id

# ---------------------------------------------------------------------------
# Test 2 — id is reproducible (running twice gives the same result)
# ---------------------------------------------------------------------------

def test_tlm_id_reproducible():
    _, out1, _ = run(TLM_SHAPE)
    _, out2, _ = run(TLM_SHAPE)
    id1 = extract_id(out1)
    id2 = extract_id(out2)
    if id1 is None or id2 is None:
        record('test_tlm_id_reproducible', False, "could not extract id from one or both runs")
        return
    if id1 != id2:
        record('test_tlm_id_reproducible', False, f"first={id1!r}, second={id2!r}")
        return
    record('test_tlm_id_reproducible', True)

# ---------------------------------------------------------------------------
# Synthetic shape template helpers
# ---------------------------------------------------------------------------

# Atoms barrel imports, relative to /tmp (we'll use absolute paths in the
# synthetic jsonnet so they resolve regardless of cwd)
_ATOMS_DIR = os.path.join(_REPO, 'atoms')

def _tlm_with_extension() -> str:
    """
    Synthetic shape: the real TLM core, but with core::Extensions carrying a
    `submeta` (an extension field describing further bytes in the same data
    region).  The id rule excludes the submeta, so the id MUST equal the real
    TLM id.
    """
    return f"""
local txn  = import '{_ATOMS_DIR}/txn.libsonnet';
local core = import '{_ATOMS_DIR}/core.libsonnet';

{{
  name: 'test::tlm_ext',
  atoms: [
    {{ atom: txn.Address64,        byte_offset:  0 }},
    {{ atom: txn.Command,          byte_offset:  8 }},
    {{ atom: txn.Length32,         byte_offset: 12 }},
    {{ atom: txn.Data,             byte_offset: 16,
       layout: 'fss:local-ptr',
       attrs:    {{ length_at: 'txn::Length32' }} }},
    {{ atom: txn.Status,           byte_offset: 24 }},
    {{ atom: txn.StreamingWidth,   byte_offset: 28 }},
    {{ atom: txn.ByteEnable,       byte_offset: 32,
       layout: 'fss:local-ptr',
       attrs:  {{ length_at: 'txn::ByteEnableLength' }} }},
    {{ atom: txn.ByteEnableLength, byte_offset: 40 }},
    {{ atom: txn.DmiAllowed,       byte_offset: 44 }},
    {{ atom: {{ qname: 'tlm::GpOption', version: 1, wire: 'uint .size 4',
                mutable_by: 'initiator', read_by: 'target', phase: 'request' }},
       byte_offset: 48 }},
    {{ atom: core.Extensions, submeta: [
       // An extension field in the SAME data region, beyond the core.
       {{ atom: txn.Address64, byte_offset: 52 }},
    ] }},
  ],
}}
"""

def _tlm_shifted_address(address_offset: int) -> str:
    """
    Synthetic shape: the real TLM core but with txn::Address64 at a
    different byte_offset.
    """
    return f"""
local txn  = import '{_ATOMS_DIR}/txn.libsonnet';
local core = import '{_ATOMS_DIR}/core.libsonnet';

{{
  name: 'test::tlm_shifted',
  atoms: [
    {{ atom: txn.Address64, byte_offset: {address_offset} }},
    {{ atom: txn.Command,   byte_offset: 8 }},
    {{ atom: txn.Length32,  byte_offset: 12 }},
    {{ atom: txn.Data,      byte_offset: 16,
       layout: 'fss:local-ptr',
       attrs:    {{ length_at: 'txn::Length32' }} }},
    {{ atom: txn.Status,    byte_offset: 24 }},
    {{ atom: core.Extensions }},
  ],
}}
"""

def _local_ptr_no_byte_size() -> str:
    """
    Synthetic shape with a single fss:local-ptr entry, no explicit byte_size.
    Uses config::ParamName (intrinsic layout fss:local-ptr-nul, overridden to
    fss:local-ptr here to test the fss:local-ptr implicit-8 path).
    """
    return f"""
local config = import '{_ATOMS_DIR}/config.libsonnet';

{{
  name: 'test::ptr_no_byte_size',
  atoms: [
    {{ atom: config.OpCode,    byte_offset: 0 }},
    {{ atom: config.ParamName, byte_offset: 8,
       layout: 'fss:local-ptr' }},
  ],
}}
"""

def _write_tmp_jsonnet(content: str) -> str:
    fd, path = tempfile.mkstemp(suffix='.jsonnet')
    os.close(fd)
    with open(path, 'w') as f:
        f.write(content)
    return path

# ---------------------------------------------------------------------------
# Test 3 — sub-meta (extension) exclusion rule
#
# A TLM shape whose core::Extensions carries a submeta MUST produce the same id
# as the real TLM shape: the extension chain is excluded from the parent's id,
# so attaching extensions never changes the carrier id.
# ---------------------------------------------------------------------------

def test_submeta_exclusion(tlm_id: str):
    if tlm_id is None:
        record('test_submeta_exclusion', False, "skipped: TLM id not available")
        return

    tmp = _write_tmp_jsonnet(_tlm_with_extension())
    try:
        rc, out, err = run(tmp)
    finally:
        os.unlink(tmp)

    if rc != 0:
        record('test_submeta_exclusion', False, f"exit {rc}: {err.strip()}")
        return

    synthetic_id = extract_id(out)
    if synthetic_id is None:
        record('test_submeta_exclusion', False, "no 'carrier id:' in synthetic output")
        return

    if synthetic_id != tlm_id:
        record('test_submeta_exclusion', False,
               f"expected id={tlm_id!r} (same as TLM), got {synthetic_id!r}; "
               f"sub-meta exclusion rule not applied")
        return

    record('test_submeta_exclusion', True)

# ---------------------------------------------------------------------------
# Test 4 — changing a core atom's byte_offset DOES change the id
# ---------------------------------------------------------------------------

def test_core_offset_changes_id(tlm_id: str):
    if tlm_id is None:
        record('test_core_offset_changes_id', False, "skipped: TLM id not available")
        return

    tmp = _write_tmp_jsonnet(_tlm_shifted_address(address_offset=4))
    try:
        rc, out, err = run(tmp)
    finally:
        os.unlink(tmp)

    if rc != 0:
        record('test_core_offset_changes_id', False, f"exit {rc}: {err.strip()}")
        return

    shifted_id = extract_id(out)
    if shifted_id is None:
        record('test_core_offset_changes_id', False, "no 'carrier id:' in shifted output")
        return

    if shifted_id == tlm_id:
        record('test_core_offset_changes_id', False,
               f"id unchanged ({tlm_id!r}) despite different byte_offset; "
               f"core field not contributing to hash")
        return

    record('test_core_offset_changes_id', True)

# ---------------------------------------------------------------------------
# Test 5 — core::Extensions is a meta-slot carrying no data-region bytes
#
# The real TLM shape's core::Extensions entry MUST render as a sub-meta
# meta-slot (no byte_offset / byte_size of its own).
# ---------------------------------------------------------------------------

def test_submeta_is_meta_slot():
    rc, out, err = run(TLM_SHAPE)
    if rc != 0:
        record('test_submeta_is_meta_slot', False, f"exit {rc}: {err.strip()}")
        return
    # The core::Extensions line must be the meta-slot form, not a sized field.
    ext_lines = [l for l in out.splitlines() if 'core::Extensions' in l]
    if not ext_lines:
        record('test_submeta_is_meta_slot', False, "no core::Extensions line in layout")
        return
    line = ext_lines[0]
    if '[sub-meta]' not in line or 'size=' in line or 'offset=' in line:
        record('test_submeta_is_meta_slot', False,
               f"core::Extensions is not a bare sub-meta slot: {line.strip()!r}")
        return
    record('test_submeta_is_meta_slot', True)

# ---------------------------------------------------------------------------
# Test 6 — implicit byte_size for fss:local-ptr (8)
#
# A synthetic shape using fss:local-ptr with no explicit byte_size MUST
# compile cleanly and show size=8 in the layout summary.
# ---------------------------------------------------------------------------

def test_implicit_byte_size_local_ptr():
    tmp = _write_tmp_jsonnet(_local_ptr_no_byte_size())
    try:
        rc, out, err = run(tmp)
    finally:
        os.unlink(tmp)

    if rc != 0:
        record('test_implicit_byte_size_local_ptr', False, f"exit {rc}: {err.strip()}")
        return

    if 'size=   8' not in out and 'size=8' not in out:
        record('test_implicit_byte_size_local_ptr', False,
               "layout does not show size=8 for fss:local-ptr entry")
        return

    record('test_implicit_byte_size_local_ptr', True)

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main():
    tlm_id    = test_tlm_compiles()
    test_config_compiles()
    test_sim_compiles()
    test_tlm_id_reproducible()
    test_submeta_exclusion(tlm_id)
    test_core_offset_changes_id(tlm_id)
    test_submeta_is_meta_slot()
    test_implicit_byte_size_local_ptr()

    passed = sum(_results)
    total  = len(_results)
    print(f"\n{passed}/{total} tests passed")

    sys.exit(0 if passed == total else 1)


if __name__ == '__main__':
    main()
