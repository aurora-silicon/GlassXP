"""Stage the J516c one-boot CSM sources without changing the source checkout."""
from pathlib import Path
import argparse

here = Path(__file__).resolve().parent

def edit(s, old, new):
    if s.count(old) != 1:
        raise ValueError(f"Expected a single matching source anchor for {old!r}")
    return s.replace(old, new)

def stage(csm, control, out):
    host = (csm / "AuroraCsmUefiHost.c").read_text()
    radio = (csm / "G9Radio.inc").read_text()
    if "G9BootJoin(" in host or "G9LeaseEvent(" in radio:
        raise ValueError("Already patched")
    host = edit(host, '  if (AsciiStrCmp (FileName, "j516wifi.bin") == 0) Tag=4u;',
                '  if (AsciiStrCmp (FileName, "j516wifi.bin") == 0) Tag=4u;\n'
                '  if (AsciiStrCmp (FileName, "g9join.buf") == 0) Tag=5u;')
    host = edit(host, '  G9Startup(H);', '  G9Startup(H);\n  G9BootJoin(H);')
    radio = edit(radio, 'static CSM_U32 G9Rx(',
                 (here / 'lease.inc').read_text() + '\nstatic CSM_U32 G9Rx(')
    radio = edit(radio, 'if(len){G9Got++;', 'if(len){G9LeaseEvent(p,len);G9Got++;')
    radio += '\n' + (here / 'boot.inc').read_text()
    source = control.read_text()
    if "g9_boot_target(" in source:
        raise ValueError("Already patched")
    out.mkdir()
    (out / 'AuroraCsmUefiHost.c').write_text(host)
    (out / 'G9Radio.inc').write_text(radio)
    (out / 'g9_control.c').write_text(source + '\n' + (here / 'target.inc').read_text())

if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ('csm', 'control', 'out'):
        p.add_argument(arg, type=Path)
    args = p.parse_args()
    stage(args.csm, args.control, args.out)
