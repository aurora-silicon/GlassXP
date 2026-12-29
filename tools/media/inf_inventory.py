#!/usr/bin/env python3
"""NT5 (Win2k SP4 / XP SP3 x86 & XP x64 SP2 AMD64) whitelisted INF and TXTSETUP.SIF inventory.

Extracts inbox network PCI IDs (from /{I386,AMD64}/NET*.IN_) and storage driver / INF
support (from /{I386,AMD64}/TXTSETUP.SIF and whitelisted storage INFs such as MSHDC,
SCSI, PNPSCSI, SCSIDEV, DISK, CDROM, FDC, FLPYDISK, USBSTOR, SBP2, VOLUME, VOLSNAP).
"""

from __future__ import annotations

import dataclasses
import re
from typing import Dict, List, Optional, Sequence, Set, Tuple

from iso_media import WhitelistedNT5Media

NET_CLASS_GUID = "{4D36E972-E325-11CE-BFC1-08002BE10318}"

PCI_VEN_DEV_RE = re.compile(
    r"PCI\\VEN_([0-9A-F]{4})&DEV_([0-9A-F]{4})(?:&SUBSYS_([0-9A-F]{8}))?(?:&REV_([0-9A-F]{2}))?",
    re.IGNORECASE,
)
PCI_CC_RE = re.compile(r"PCI\\CC_([0-9A-F]{4,6})", re.IGNORECASE)
STORAGE_PNP_RE = re.compile(
    r"^(PCI\\|USB\\CLASS_08|GENDISK|GENCDROM|SBP2\\|1394\\|STORAGE\\|\*PNP06|\*PNP07|PRIMARY_IDE_CHANNEL|SECONDARY_IDE_CHANNEL|IDE\\|SCSI\\)",
    re.IGNORECASE,
)
STRING_TOKEN_RE = re.compile(r"%([^%]+)%")

# Non-matching architecture decorations to exclude per target architecture
NON_X86_DECOS = ("AMD64", "IA64", "ALPHA", "MIPS", "PPC", "ARM")
NON_AMD64_DECOS = ("X86", "IA64", "ALPHA", "MIPS", "PPC", "ARM")

# Common virtual / CSM / PC hardware checkpoints for quick bring-up visibility
NOTABLE_NET_PCI: List[Tuple[str, str]] = [
    ("8086:100E", "Intel PRO/1000 MT (e1000)"),
    ("8086:100F", "Intel PRO/1000 MT Desktop"),
    ("8086:1004", "Intel PRO/1000 T"),
    ("8086:10D3", "Intel 82574L (e1000e)"),
    ("8086:1229", "Intel PRO/100+ (eepro100)"),
    ("10EC:8139", "Realtek RTL8139"),
    ("10EC:8029", "Realtek RTL8029 (NE2000-PCI)"),
    ("1022:2000", "AMD PCnet-PCI II"),
    ("1011:0009", "DEC 21140 Tulip"),
    ("1011:0019", "DEC/Intel 21143 Tulip"),
    ("10B7:9050", "3Com 3c905-TX"),
    ("10B7:9055", "3Com 3c905B-TX"),
    ("10B7:9200", "3Com 3c905C-TX"),
    ("1AF4:1000", "VirtIO Network (non-inbox expected)"),
]

NOTABLE_STORAGE_IDS: List[Tuple[str, str]] = [
    ("PCI\\CC_0101", "Standard Dual-Channel PCI IDE"),
    ("8086:7010", "Intel PIIX3 PCI IDE"),
    ("8086:7111", "Intel PIIX4 PCI IDE"),
    ("8086:2411", "Intel ICH IDE"),
    ("8086:24DB", "Intel ICH5 IDE"),
    ("8086:266F", "Intel ICH6 IDE"),
    ("PCI\\CC_0106", "Standard AHCI SATA (non-inbox on vanilla NT5)"),
    ("PCI\\CC_0108", "NVMe Controller (non-inbox on vanilla NT5)"),
    ("1000:0001", "Symbios/LSI 53c810 SCSI"),
    ("1000:0012", "Symbios/LSI 53c895A SCSI"),
    ("1000:0030", "LSI 53c1030 Ultra320 SCSI"),
    ("104B:1040", "BusLogic BT-958 MultiMaster SCSI"),
    ("USB\\CLASS_08", "USB Mass Storage Class"),
    ("1AF4:1001", "VirtIO Block (non-inbox expected)"),
]


def _strip_inf_comment(line: str) -> str:
    """Remove ';' comment outside double quotes."""
    in_quote = False
    for idx, ch in enumerate(line):
        if ch == '"':
            in_quote = not in_quote
        elif ch == ";" and not in_quote:
            return line[:idx]
    return line


def _split_csv_quoted(text: str) -> List[str]:
    """Split comma-separated INF fields respecting double quotes."""
    fields: List[str] = []
    cur: List[str] = []
    in_quote = False
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == '"':
            if in_quote and i + 1 < n and text[i + 1] == '"':
                cur.append('"')
                i += 2
                continue
            in_quote = not in_quote
            cur.append(ch)
        elif ch == "," and not in_quote:
            fields.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
        i += 1
    fields.append("".join(cur).strip())
    return fields


def _unquote(val: str) -> str:
    s = val.strip()
    if len(s) >= 2 and s[0] == '"' and s[-1] == '"':
        return s[1:-1].replace('""', '"')
    return s


@dataclasses.dataclass
class ParsedINF:
    filename: str
    sections: Dict[str, List[str]]  # UPPERCASE_SECTION -> raw logical lines (continuations joined)
    strings: Dict[str, str]  # UPPERCASE_KEY -> unquoted string

    def expand(self, text: str) -> str:
        if "%" not in text:
            return _unquote(text)
        sentinel = "\x00PCT\x00"
        s = text.replace("%%", sentinel)

        def repl(m: re.Match) -> str:
            key = m.group(1).upper()
            if key in self.strings:
                return self.strings[key]
            return m.group(0)

        s = STRING_TOKEN_RE.sub(repl, s)
        s = s.replace(sentinel, "%")
        return _unquote(s)

    def section_kv(self, section_upper: str) -> List[Tuple[str, str]]:
        out: List[Tuple[str, str]] = []
        for line in self.sections.get(section_upper, []):
            eq = _find_unquoted_eq(line)
            if eq != -1:
                out.append((line[:eq].strip(), line[eq + 1 :].strip()))
        return out

    def version_value(self, key_upper: str) -> Optional[str]:
        for k, v in self.section_kv("VERSION"):
            if k.upper() == key_upper:
                return self.expand(v)
        return None


def _find_unquoted_eq(line: str) -> int:
    in_quote = False
    for idx, ch in enumerate(line):
        if ch == '"':
            in_quote = not in_quote
        elif ch == "=" and not in_quote:
            return idx
    return -1


def parse_inf_text(filename: str, text: str) -> ParsedINF:
    """Parse an NT5 INF or TXTSETUP.SIF text into logical sections and [Strings]."""
    sections: Dict[str, List[str]] = {}
    current_sec: Optional[str] = None
    pending = ""

    for raw_line in text.splitlines():
        cleaned = _strip_inf_comment(raw_line).rstrip()
        if pending:
            cleaned = pending + cleaned.lstrip()
            pending = ""
        if not cleaned.strip():
            continue
        if cleaned.endswith("\\"):
            pending = cleaned[:-1]
            continue
        stripped = cleaned.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            current_sec = stripped[1:-1].strip().upper()
            sections.setdefault(current_sec, [])
            continue
        if current_sec is not None:
            sections[current_sec].append(stripped)

    if pending and current_sec is not None:
        sections[current_sec].append(pending.strip())

    # Build [Strings] table (overlaying [Strings.0409] if present)
    strings: Dict[str, str] = {}
    for sec_name in ("STRINGS", "STRINGS.0409"):
        for line in sections.get(sec_name, []):
            eq = _find_unquoted_eq(line)
            if eq != -1:
                k = line[:eq].strip().upper()
                v = _unquote(line[eq + 1 :].strip())
                strings[k] = v

    return ParsedINF(filename=filename, sections=sections, strings=strings)


def _is_arch_decoration(deco: str, arch: str = "x86") -> bool:
    u = deco.strip().upper()
    if not u:
        return True
    bad_list = NON_AMD64_DECOS if arch == "amd64" else NON_X86_DECOS
    for bad in bad_list:
        if bad in u:
            return False
    return True


def _is_x86_decoration(deco: str) -> bool:
    return _is_arch_decoration(deco, arch="x86")


def _resolve_install_drivers(inf: ParsedINF, install_section: str, arch: str = "x86") -> List[str]:
    """Find referenced .SYS driver filenames from an INF install section (following Needs=)."""
    drivers: List[str] = []
    seen_drvs: Set[str] = set()
    visited_secs: Set[str] = set()
    arch_tag = "NTAMD64" if arch == "amd64" else "NTX86"

    def add_drv(raw_path: str) -> None:
        expanded = inf.expand(raw_path)
        name = expanded.replace("\\", "/").rsplit("/", 1)[-1].strip().upper()
        if name.endswith(".SYS") and name not in seen_drvs:
            seen_drvs.add(name)
            drivers.append(name)

    def walk(sec_base: str) -> None:
        base = sec_base.strip().upper()
        if not base or base in visited_secs:
            return
        visited_secs.add(base)

        # 1. Check .Services sections -> AddService -> ServiceBinary (and Needs=)
        for svc_sec in (f"{base}.{arch_tag}.SERVICES", f"{base}.NT.SERVICES", f"{base}.SERVICES"):
            for k, v in inf.section_kv(svc_sec):
                ku = k.upper()
                if ku == "ADDSERVICE":
                    parts = _split_csv_quoted(v)
                    if len(parts) >= 3 and parts[2]:
                        svc_install = parts[2].strip().upper()
                        for sk, sv in inf.section_kv(svc_install):
                            if sk.upper() == "SERVICEBINARY":
                                add_drv(sv)
                elif ku == "NEEDS":
                    for ref in _split_csv_quoted(v):
                        ref_base = re.sub(r"(?:\.(?:NTAMD64|NTX86|NT))?\.SERVICES$", "", ref.strip().upper())
                        walk(ref_base)

        # 2. Check install section itself for Needs= and CopyFiles=
        for inst_sec in (f"{base}.{arch_tag}", f"{base}.NT", base):
            for k, v in inf.section_kv(inst_sec):
                ku = k.upper()
                if ku == "NEEDS":
                    for ref in _split_csv_quoted(v):
                        ref_base = re.sub(r"\.(NTAMD64|NTX86|NT)$", "", ref.strip().upper())
                        walk(ref_base)
                elif ku == "COPYFILES" and not drivers:
                    for item in _split_csv_quoted(v):
                        item = item.strip()
                        if item.startswith("@"):
                            add_drv(item[1:])
                        else:
                            for line in inf.sections.get(item.upper(), []):
                                f0 = _split_csv_quoted(line)[0].strip()
                                add_drv(f0)

    walk(install_section)
    return drivers


def _iter_arch_model_entries(inf: ParsedINF, arch: str = "x86") -> List[Tuple[str, str, str, List[str]]]:
    """Yield (manufacturer, device_desc, install_section, hw_ids) for x86 or amd64 models."""
    results: List[Tuple[str, str, str, List[str]]] = []
    visited_sections: Set[str] = set()
    arch_tag = "NTAMD64" if arch == "amd64" else "NTX86"

    for mfg_raw, rhs in inf.section_kv("MANUFACTURER"):
        mfg = inf.expand(mfg_raw)
        fields = _split_csv_quoted(rhs)
        if not fields or not fields[0]:
            continue
        base_model_sec = fields[0].strip().upper()
        decos = [f.strip().upper() for f in fields[1:] if f.strip()]

        candidate_secs: List[str] = []
        if not decos:
            candidate_secs.extend([base_model_sec, f"{base_model_sec}.NT", f"{base_model_sec}.{arch_tag}"])
        else:
            for d in decos:
                if _is_arch_decoration(d, arch=arch):
                    candidate_secs.append(f"{base_model_sec}.{d}")
            # Include base section on x86 if undecorated models also exist
            if arch == "x86" and base_model_sec in inf.sections:
                candidate_secs.append(base_model_sec)

        for sec in candidate_secs:
            if sec in visited_sections or sec not in inf.sections:
                continue
            visited_sections.add(sec)
            for desc_raw, model_rhs in inf.section_kv(sec):
                parts = _split_csv_quoted(model_rhs)
                if len(parts) < 2:
                    continue
                inst_sec = parts[0].strip()
                hw_ids = [inf.expand(p).strip() for p in parts[1:] if p.strip()]
                if hw_ids:
                    results.append((mfg, inf.expand(desc_raw), inst_sec, hw_ids))

    return results


def _iter_x86_model_entries(inf: ParsedINF) -> List[Tuple[str, str, str, List[str]]]:
    return _iter_arch_model_entries(inf, arch="x86")


def inventory_network_pci(media: WhitelistedNT5Media) -> dict:
    """Inventory inbox PCI network adapters from whitelisted /{I386,AMD64}/NET*.IN_ files."""
    arch = getattr(media, "arch", "x86")
    net_infs = media.get_whitelisted_infs("net_inf")
    texts = media.read_whitelisted_inf_texts(net_infs)

    pci_entries: List[dict] = []
    unique_ven_dev: Dict[str, dict] = {}
    nic_infs_with_pci: Set[str] = set()
    non_net_class_infs = 0

    for fn_up in sorted(texts.keys()):
        inf = parse_inf_text(fn_up, texts[fn_up])
        cls = (inf.version_value("CLASS") or "").strip().upper()
        cls_guid = (inf.version_value("CLASSGUID") or "").strip().upper()
        if cls != "NET" and cls_guid != NET_CLASS_GUID:
            non_net_class_infs += 1
            continue

        for mfg, desc, inst_sec, hw_ids in _iter_arch_model_entries(inf, arch=arch):
            drivers = _resolve_install_drivers(inf, inst_sec, arch=arch)
            driver_locs = {d: media.has_binary_anywhere(d, check_cabs=True) for d in drivers}
            for hwid in hw_ids:
                m = PCI_VEN_DEV_RE.search(hwid)
                if not m:
                    continue
                ven = m.group(1).upper()
                dev = m.group(2).upper()
                subsys = m.group(3).upper() if m.group(3) else None
                rev = m.group(4).upper() if m.group(4) else None
                key = f"{ven}:{dev}"
                nic_infs_with_pci.add(fn_up)
                entry = {
                    "pci_id": key,
                    "vendor_id": ven,
                    "device_id": dev,
                    "subsystem_id": subsys,
                    "revision": rev,
                    "hardware_id": hwid.upper(),
                    "manufacturer": mfg,
                    "description": desc,
                    "inf": fn_up,
                    "install_section": inst_sec,
                    "drivers": drivers,
                    "driver_media_locations": driver_locs,
                }
                pci_entries.append(entry)
                if key not in unique_ven_dev:
                    unique_ven_dev[key] = {
                        "pci_id": key,
                        "descriptions": [desc],
                        "infs": [fn_up],
                        "drivers": list(drivers),
                    }
                else:
                    rec = unique_ven_dev[key]
                    if desc not in rec["descriptions"]:
                        rec["descriptions"].append(desc)
                    if fn_up not in rec["infs"]:
                        rec["infs"].append(fn_up)
                    for d in drivers:
                        if d not in rec["drivers"]:
                            rec["drivers"].append(d)

    notable_matrix = []
    for pci_id, label in NOTABLE_NET_PCI:
        hit = unique_ven_dev.get(pci_id)
        notable_matrix.append({
            "pci_id": pci_id,
            "label": label,
            "inbox_supported": hit is not None,
            "infs": hit["infs"] if hit else [],
            "drivers": hit["drivers"] if hit else [],
        })

    return {
        "net_infs_scanned": len(texts),
        "non_nic_net_infs_skipped": non_net_class_infs,
        "nic_infs_with_pci_ids": len(nic_infs_with_pci),
        "total_pci_model_entries": len(pci_entries),
        "unique_pci_ven_dev_count": len(unique_ven_dev),
        "notable_nics": notable_matrix,
        "unique_pci_ids": [unique_ven_dev[k] for k in sorted(unique_ven_dev.keys())],
        "entries": pci_entries,
    }


def inventory_storage_support(media: WhitelistedNT5Media) -> dict:
    """Inventory inbox storage drivers from TXTSETUP.SIF and whitelisted storage INFs."""
    arch = getattr(media, "arch", "x86")
    # 1. Text-Mode Setup (TXTSETUP.SIF)
    txtsetup_text = media.read_txtsetup_sif()
    txtsetup_scsi_drivers: List[dict] = []
    txtsetup_storage_hwids: List[dict] = []
    txtsetup_pci_keys: Set[str] = set()
    txtsetup_cc_keys: Set[str] = set()

    if txtsetup_text:
        sif = parse_inf_text("TXTSETUP.SIF", txtsetup_text)
        scsi_desc: Dict[str, str] = {}
        for k, v in sif.section_kv("SCSI"):
            scsi_desc[k.upper()] = _unquote(v)

        storage_services: Dict[str, Tuple[str, str, str]] = {}  # SVC_UP -> (sys_upper, desc, section)
        for sec_name in ("SCSI.LOAD", "BOOTBUSEXTENDERS.LOAD", "BUSEXTENDERS.LOAD"):
            for k, v in sif.section_kv(sec_name):
                svc_up = k.upper()
                fields = _split_csv_quoted(v)
                sys_name = fields[0].strip().upper() if fields else ""
                if sec_name == "SCSI.LOAD":
                    desc = scsi_desc.get(svc_up, "")
                    loc = media.has_binary_anywhere(sys_name, check_cabs=True) if sys_name else None
                    txtsetup_scsi_drivers.append({
                        "service": k,
                        "driver": sys_name,
                        "description": desc,
                        "media_location": loc,
                    })
                    storage_services[svc_up] = (sys_name, desc, sec_name)
                elif sys_name in (
                    "PCIIDE.SYS", "INTELIDE.SYS", "VIAIDE.SYS", "ALIIDE.SYS",
                    "AMDIDE.SYS", "CMDIDE.SYS", "SISIDE.SYS", "TOSIDE.SYS", "ATAPI.SYS",
                    "USBSTOR.SYS", "SBP2PORT.SYS", "DISK.SYS", "CDROM.SYS",
                    "FLPYDISK.SYS", "FDC.SYS", "SCSIPORT.SYS", "STORPORT.SYS",
                ):
                    storage_services[svc_up] = (sys_name, sec_name, sec_name)

        for hwid_raw, rhs in sif.section_kv("HARDWAREIDSDATABASE"):
            svc_raw = _split_csv_quoted(rhs)[0]
            svc_up = _unquote(svc_raw).strip().upper()
            if svc_up not in storage_services:
                continue
            sys_name, desc, sec_src = storage_services[svc_up]
            hwid_up = _unquote(hwid_raw).strip().upper()
            pci_m = PCI_VEN_DEV_RE.search(hwid_up)
            cc_m = PCI_CC_RE.search(hwid_up)
            pci_id = f"{pci_m.group(1).upper()}:{pci_m.group(2).upper()}" if pci_m else None
            pci_cc = f"PCI\\CC_{cc_m.group(1).upper()}" if cc_m else None
            if pci_id:
                txtsetup_pci_keys.add(pci_id)
            if pci_cc:
                txtsetup_cc_keys.add(pci_cc)
                if len(cc_m.group(1)) >= 4:
                    txtsetup_cc_keys.add(f"PCI\\CC_{cc_m.group(1)[:4].upper()}")
            txtsetup_storage_hwids.append({
                "hardware_id": hwid_up,
                "pci_id": pci_id,
                "pci_class": pci_cc,
                "service": svc_up,
                "driver": sys_name,
                "source_section": sec_src,
            })

    # 2. Whitelisted Storage INFs
    storage_infs = media.get_whitelisted_infs("storage_inf")
    inf_texts = media.read_whitelisted_inf_texts(storage_infs)

    inf_summaries: List[dict] = []
    inf_entries: List[dict] = []
    inf_pci_keys: Dict[str, Set[str]] = {}
    inf_cc_keys: Dict[str, Set[str]] = {}
    inf_has_usb_msc = False

    for fn_up in sorted(inf_texts.keys()):
        inf = parse_inf_text(fn_up, inf_texts[fn_up])
        cls = inf.version_value("CLASS") or ""
        driver_ver = inf.version_value("DRIVERVER") or ""
        model_count = 0
        pci_set: Set[str] = set()
        cc_set: Set[str] = set()
        drv_set: Set[str] = set()

        for mfg, desc, inst_sec, hw_ids in _iter_arch_model_entries(inf, arch=arch):
            drivers = _resolve_install_drivers(inf, inst_sec, arch=arch)
            driver_locs = {d: media.has_binary_anywhere(d, check_cabs=True) for d in drivers}
            for d in drivers:
                drv_set.add(d)
            for hwid in hw_ids:
                hwid_up = hwid.upper()
                if not STORAGE_PNP_RE.search(hwid_up):
                    continue
                model_count += 1
                pci_m = PCI_VEN_DEV_RE.search(hwid_up)
                cc_m = PCI_CC_RE.search(hwid_up)
                pci_id = f"{pci_m.group(1).upper()}:{pci_m.group(2).upper()}" if pci_m else None
                pci_cc = f"PCI\\CC_{cc_m.group(1).upper()}" if cc_m else None
                if pci_id:
                    pci_set.add(pci_id)
                    inf_pci_keys.setdefault(pci_id, set()).add(fn_up)
                if pci_cc:
                    cc_set.add(pci_cc)
                    inf_cc_keys.setdefault(pci_cc, set()).add(fn_up)
                    if len(cc_m.group(1)) >= 4:
                        inf_cc_keys.setdefault(f"PCI\\CC_{cc_m.group(1)[:4].upper()}", set()).add(fn_up)
                if "USB\\CLASS_08" in hwid_up:
                    inf_has_usb_msc = True
                inf_entries.append({
                    "inf": fn_up,
                    "class": cls,
                    "hardware_id": hwid_up,
                    "pci_id": pci_id,
                    "pci_class": pci_cc,
                    "manufacturer": mfg,
                    "description": desc,
                    "install_section": inst_sec,
                    "drivers": drivers,
                    "driver_media_locations": driver_locs,
                })

        inf_summaries.append({
            "inf": fn_up,
            "class": cls,
            "driver_ver": driver_ver,
            "storage_hwid_entries": model_count,
            "unique_pci_ids": len(pci_set),
            "pci_classes": sorted(cc_set),
            "drivers": sorted(drv_set),
        })

    # Build notable storage readiness matrix
    notable_storage = []
    for key, label in NOTABLE_STORAGE_IDS:
        key_up = key.upper()
        if key_up == "USB\\CLASS_08":
            in_txt = any("USB\\CLASS_08" in e["hardware_id"] for e in txtsetup_storage_hwids)
            in_inf = inf_has_usb_msc
            infs = sorted({e["inf"] for e in inf_entries if "USB\\CLASS_08" in e["hardware_id"]})
        elif key_up.startswith("PCI\\CC_"):
            in_txt = key_up in txtsetup_cc_keys
            in_inf = key_up in inf_cc_keys
            infs = sorted(inf_cc_keys.get(key_up, set()))
        else:
            in_txt = key_up in txtsetup_pci_keys
            in_inf = key_up in inf_pci_keys
            infs = sorted(inf_pci_keys.get(key_up, set()))
        notable_storage.append({
            "id": key,
            "label": label,
            "txtsetup_boot_supported": in_txt,
            "pnp_inf_supported": in_inf,
            "infs": infs,
        })

    return {
        "txtsetup_present": txtsetup_text is not None,
        "txtsetup_scsi_driver_count": len(txtsetup_scsi_drivers),
        "txtsetup_storage_hwid_count": len(txtsetup_storage_hwids),
        "storage_infs_scanned": len(inf_texts),
        "total_storage_inf_entries": len(inf_entries),
        "unique_inf_pci_id_count": len(inf_pci_keys),
        "notable_storage": notable_storage,
        "txtsetup_scsi_drivers": txtsetup_scsi_drivers,
        "txtsetup_storage_hwids": txtsetup_storage_hwids,
        "inf_summaries": inf_summaries,
        "inf_entries": inf_entries,
    }
