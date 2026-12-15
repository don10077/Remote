"""Диагностический патч rfgen-zw для пульта Harmony 1100: видимость логов.

Берёт **stock**-бинарник `dumps/1100/bin/rfgen-zw` и делает РОВНО ОДНО:
находит все вызовы `cdf_log` (0x101450), в которых severity задан невидимым
в штатном syslog значением (0x19 или 0x7d), и подменяет задание r0 на
`mov r0, #0x32` (видимый уровень). Поведенческих правок НЕТ.

Severity вычисляется обратным трейсингом:lastwrite-записей в r0 перед bl:
  - `mov r0, #imm`            -> imm;
  - `sub r0, r0, #imm`        -> (предыдущее значение) - imm;
  - `ldr/ldrb r0, [pc, #x]`   -> слово из literal pool;
  - любой другой bl или запись в r0 до этого -> не опознано (пропуск).

Запуск:
    python tools/rfgen1100DiagPatch.py [--stock PATH] [--out PATH] [--list]

`--list` — только показать найденные места, ничего не писать.
"""
from __future__ import annotations

import argparse
import pathlib
import re
import struct

from capstone import Cs, CS_ARCH_ARM, CS_MODE_LITTLE_ENDIAN

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_STOCK = ROOT / "dumps" / "1100" / "bin" / "rfgen-zw"
DEFAULT_OUT = ROOT / "dumps" / "1100" / "bin" / "rfgen-zw.diag"

V2O = 0x100000
CDF_LOG = 0x101450
CODE_START = 0x100000
CODE_END = 0x125000

MOV_R0_32 = 0xE3A00032
NOP = 0xE1A00000
INVISIBLE = {0x19, 0x7d}


def _writes_r0(mnemonic: str, op_str: str) -> bool:
    """Записывает ли инструкция r0 (а не читает)?"""
    if mnemonic.startswith(("str", "stm", "push")):
        return False
    if mnemonic.startswith(("ldm", "pop")):
        return "r0" in op_str
    return op_str.split(",")[0].strip() == "r0"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--stock", type=pathlib.Path, default=DEFAULT_STOCK)
    ap.add_argument("--out", type=pathlib.Path, default=DEFAULT_OUT)
    ap.add_argument("--list", action="store_true", help="только показать, не писать")
    args = ap.parse_args()

    data = bytearray(args.stock.read_bytes())
    if len(data) != 146355:
        raise SystemExit(f"неожиданный размер stock-бинарника: {len(data)}")

    md = Cs(CS_ARCH_ARM, CS_MODE_LITTLE_ENDIAN)
    md.skipdata = True
    insns = list(md.disasm(bytes(data[CODE_START - V2O:CODE_END - V2O]), CODE_START))
    index = {ins.address: i for i, ins in enumerate(insns)}

    def pool_word(ins) -> int | None:
        m = re.search(r"\[pc, #(0x[0-9a-f]+|\d+)\]", ins.op_str)
        if not m:
            return None
        la = ins.address + 8 + int(m.group(1), 0)
        try:
            return struct.unpack_from("<I", data, la - V2O)[0]
        except struct.error:
            return None

    patches: list[tuple[int, int, int, str]] = []  # (адрес, старое слово, новое, почему)
    unresolved: list[int] = []

    for i, ins in enumerate(insns):
        if ins.mnemonic != "bl" or ins.op_str.strip() != f"#{CDF_LOG:#x}":
            continue
        # обратный трейсинг: цепочка записей в r0 до первого bl
        val: int | None = None
        setter = None  # адрес инструкции-базы (mov/ldr), которую патчим
        subs: list[int] = []  # адреса sub в цепочке, которые глушим NOP
        adds: list[int] = []  # адреса add в цепочке, которые глушим NOP
        known = False
        for j in range(i - 1, max(-1, i - 40), -1):
            p = insns[j]
            if p.mnemonic == "bl":
                break
            if not _writes_r0(p.mnemonic, p.op_str.strip()):
                continue
            o = p.op_str.strip()
            if p.mnemonic == "mov" and o.startswith("r0, #"):
                try:
                    val = int(o.split("#")[1], 0)
                except ValueError:
                    val = None
                known = val is not None
                setter = p.address
                break
            if p.mnemonic in ("sub", "add") and o.startswith("r0, r0, #"):
                try:
                    (subs if p.mnemonic == "sub" else adds).append(p.address)
                except ValueError:
                    pass
                continue
            if p.mnemonic in ("ldr", "ldrb") and "[pc" in o:
                pw = pool_word(p)
                if pw is None:
                    known = False
                    break
                val = pw
                known = True
                setter = p.address
                break
            known = False
            break
        if known and val is not None and (subs or adds):
            total = 0
            ok = True
            for lst, sign in ((subs, -1), (adds, +1)):
                for s in lst:
                    try:
                        total += sign * int(insns[index[s]].op_str.strip().split("#")[1], 0)
                    except (ValueError, IndexError):
                        ok = False
                        break
                if not ok:
                    break
            if not ok:
                known = False
            else:
                val = (val + total) & 0xFFFFFFFF
        if not known or val is None or setter is None:
            unresolved.append(ins.address)
            continue
        if val not in INVISIBLE:
            continue
        # патчим: база -> mov r0,#0x32; все sub/add -> NOP
        base = setter
        old = struct.unpack_from("<I", data, base - V2O)[0]
        if old != MOV_R0_32:
            patches.append((base, old, MOV_R0_32, f"severity {val:#x}"))
        for s in subs + adds:
            sold = struct.unpack_from("<I", data, s - V2O)[0]
            patches.append((s, sold, NOP, f"цепочка severity {val:#x}"))

    n_calls = sum(1 for x in insns if x.mnemonic == "bl" and x.op_str.strip() == f"#{CDF_LOG:#x}")
    print(f"cdf_log-вызовов проанализировано: {n_calls}")
    print(f"не опознано (severity недоступен обратным трейсингом): {len(unresolved)}")
    for a in unresolved:
        print(f"  ? {a:#08x}")
    print(f"prawok: {len(patches)}")
    for addr, old, new, why in patches:
        print(f"  {addr:#08x}: {old:08x} -> {new:08x}   ({why})")

    if args.list:
        return 0

    for addr, old, new, _why in patches:
        cur = struct.unpack_from("<I", data, addr - V2O)[0]
        if cur != old:
            raise SystemExit(f"{addr:#08x}: слово изменилось между проходами")
        struct.pack_into("<I", data, addr - V2O, new)

    args.out.write_bytes(data)
    print(f"записано: {args.out} ({len(data)} байт)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
