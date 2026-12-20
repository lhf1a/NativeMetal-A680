# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Read-only gate, never transforms inputs. Requires LLVM with AArch64 support."""
from pathlib import Path
import re
import struct
import subprocess as sp
import sys

AUTH = re.compile(r'^(?:pac(?:ia|ib|da|db|ga|iza|izb|dza|dzb|m)|aut(?:ia|ib|da|db|iza|izb|dza|dzb)|xpac|braa|brab|blraa|blrab|retaa|retab|eretaa|eretab|ldraa|ldrab)')
def check(path):
    path = Path(path)
    with path.open('rb') as f:
        magic,cpu,sub = struct.unpack('<III',f.read(12))
    if (magic,cpu,sub) != (0xfeedfacf,0x100000c,0):
        raise RuntimeError(f'{path.name}: not thin arm64 ALL ({magic:x},{cpu:x},{sub:x})')
    def dump(*args):
        return sp.check_output(['llvm-objdump',*args,str(path)],text=True)
    meta=dump('--macho','--private-headers','--reloc')
    if re.search(r'ARM64_RELOC_AUTHENTICATED_POINTER|\bAUTHENTICATED_POINTER\b|__AUTH\b|__AUTH_CONST\b|__auth(?:_\w+)?\b',meta):
        raise RuntimeError(f'{path.name}: authenticated section or relocation')
    text=dump('--disassemble','--mattr=+v8.5a,+pauth','--no-show-raw-insn')
    ops=re.findall(r'^\s*[\da-fA-F]+:\s+([a-z0-9.]+)',text,re.M)
    bad=[op for op in ops if AUTH.match(op)]
    # Apple arm64 defaults can emit FEAT_LRCPC2 even without PAC; A76
    # supports RCpc, not the immediate-offset LDAPUR/STLUR family.
    rcpc2=[op for op in ops if op.startswith(('ldapur','stlur'))]
    if rcpc2:
        raise RuntimeError(f'{path.name}: RCpc2={len(rcpc2)} {rcpc2[:4]}')
    if not ops or bad:
        raise RuntimeError(f'{path.name}: decoded={len(ops)}, PAC-family={len(bad)} {bad[:4]}')
    print(f'checked {path.name}: arm64 subtype=0 decoded={len(ops)} auth_op=0 auth_section_or_reloc=0 rcpc2=0')
if __name__=='__main__':
    for arg in sys.argv[1:]:
        check(arg)
