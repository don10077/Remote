"""Патч rfgen-zw v2: `00 66 ff` + шаг отправки 0x10F298.

Отличие от v1: в цикл добавлен `bl 0x10F298` — без него кадр не уходил на SCI
(Udp_CommitSendBuffer только кладёт пакет в пул; отправляет хвост Pump,
который при IDLE не выполняется). Цепочка отправки:
0x10F298 -> 0x10F0A4 (UdpZwave_GetUdpAndSendAsProprietarySet)
-> 0x10C61C (UdpTcp_GetNextPacket) -> заголовок 88 01 00 7f
-> 0x10FD10 (ZwaveModule_SendData) -> SCI `13 <node> <len> <данные> ...`.

Кодировки bl/b вычисляются программно. Исходные слова сверяются с базой.

Запуск:
    python tools/rfgen1100DiagPatch.py --out temp/1100/diag-step1.bin
    python tools/rfgen1100DecisivePatch2.py --base temp/1100/diag-step1.bin
"""
from __future__ import annotations

import argparse
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_BASE = ROOT / "temp" / "1100" / "diag-step1.bin"
DEFAULT_OUT = ROOT / "dumps" / "1100" / "bin" / "rfgen-zw.decisive2"

V2O = 0x100000

# Цели
A_GATE = 0x109328       # гейт unit-теста: bl 0x101310 -> mov r0, #1
A_LOOP = 0x10F658       # тело тестовой функции
A_POOL = 0x10F72C       # пул: 6 000 000 мкс
A_POOL2 = 0x10F73C      # пул: 12 000 000 (не используется, как в v1)
T_USLEEP = 0x1013A0     # usleep
T_REQ = 0x1175F0        # RequestExtenderState
T_SEND = 0x10F298       # шаг отправки (if !IsSendingPackets -> send next)

# Старые (stock/diag) слова для сверки
OLD_GATE = 0xEBFFDFF8
OLD_LOOP = {  # addr -> stock-слово (diag-бинарник здесь неpatchен)
    0x10F658: 0xE1A0C00D, 0x10F65C: 0xE92DD870, 0x10F660: 0xE24CB004,
    0x10F664: 0xEBFFC83D, 0x10F668: 0xE3500000, 0x10F66C: 0xE3E04000,
    0x10F670: 0x1A00002F, 0x10F674: 0xE59F10C0, 0x10F678: 0xE59F20C0,
    0x10F67C: 0xE59F00C0, 0x10F680: 0xE1A05001, 0x10F684: 0xE1A06002,
    0x10F688: 0xEBFFC79C,
}
OLD_POOL = {0x10F72C: 0xE3A00000, 0x10F73C: 0x0010F2C0}


def bl_word(src: int, dst: int) -> int:
    """Кодировка bl (AL): 0xEB000000 | imm24, imm24 = (dst-src-8)/4."""
    imm = (dst - src - 8) // 4
    assert -0x800000 <= imm < 0x800000, f"bl {src:#x}->{dst:#x} вне диапазона"
    assert (dst - src - 8) % 4 == 0, f"bl {src:#x}->{dst:#x} не выровнен"
    return 0xEB000000 | (imm & 0x00FFFFFF)


def b_word(cond: int, src: int, dst: int) -> int:
    imm = (dst - src - 8) // 4
    assert -0x800000 <= imm < 0x800000, f"b {src:#x}->{dst:#x} вне диапазона"
    assert (dst - src - 8) % 4 == 0, f"b {src:#x}->{dst:#x} не выровнен"
    return (cond << 28) | 0x0A000000 | (imm & 0x00FFFFFF)


def ldr_pc_word(src: int, pool: int, rt: int = 0) -> int:
    """ldr rt, [pc, #imm] с пулом по адресу pool."""
    imm = pool - (src + 8)
    assert 0 <= imm < 4096, f"ldr {src:#x} pool {pool:#x}: imm={imm}"
    return 0xE59F0000 | (imm) | (rt << 12)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base", type=pathlib.Path, default=DEFAULT_BASE)
    ap.add_argument("--out", type=pathlib.Path, default=DEFAULT_OUT)
    args = ap.parse_args()

    data = bytearray(args.base.read_bytes())
    if len(data) != 146355:
        raise SystemExit(f"неожиданный размер базы: {len(data)}")

    def rd(addr: int) -> int:
        return struct.unpack_from("<I", data, addr - V2O)[0]

    def wr(addr: int, word: int) -> None:
        struct.pack_into("<I", data, addr - V2O, word)

    # --- сверка исходных слов ------------------------------------------------
    errors = []
    if rd(A_GATE) != OLD_GATE:
        errors.append(f"{A_GATE:#x}: {rd(A_GATE):08x} != {OLD_GATE:08x}")
    for addr, old in OLD_LOOP.items():
        if rd(addr) != old:
            errors.append(f"{addr:#x}: {rd(addr):08x} != {old:08x}")
    for addr, old in OLD_POOL.items():
        if rd(addr) != old:
            errors.append(f"{addr:#x}: {rd(addr):08x} != {old:08x}")
    if errors:
        raise SystemExit("база не совпадает (нужен свежий diag-патч):\n" + "\n".join(errors))

    # --- патч -----------------------------------------------------------------
    wr(A_GATE, 0xE3A00001)                      # mov r0, #1 (гейт в тест-режим)

    L = A_LOOP                                   # 0x10F658
    wr(L + 0x00, 0xE1A0400E)                     # mov r4, lr
    wr(L + 0x04, 0xE3A05014)                     # mov r5, #20
    # цикл:
    wr(L + 0x08, ldr_pc_word(L + 0x08, A_POOL))  # ldr r0, [пул 6 000 000]
    wr(L + 0x0C, bl_word(L + 0x0C, T_USLEEP))    # bl usleep
    wr(L + 0x10, 0xE3A00002)                     # mov r0, #2   (nodeId)
    wr(L + 0x14, 0xE3A010FF)                     # mov r1, #0xFF (flag)
    wr(L + 0x18, bl_word(L + 0x18, T_REQ))       # bl RequestExtenderState
    wr(L + 0x1C, bl_word(L + 0x1C, T_SEND))      # bl 0x10F298  (шаг отправки)
    wr(L + 0x20, ldr_pc_word(L + 0x20, A_POOL))  # ldr r0, [пул 6 000 000]
    wr(L + 0x24, bl_word(L + 0x24, T_USLEEP))    # bl usleep
    wr(L + 0x28, 0xE2555001)                     # subs r5, r5, #1
    wr(L + 0x2C, b_word(0x1, L + 0x2C, L + 0x08))  # bne цикл (0001)
    wr(L + 0x30, 0xE1A0F004)                     # mov pc, r4

    wr(A_POOL, 0x005B8D80)                       # 6 000 000
    wr(A_POOL2, 0x00B71B00)                      # 12 000 000 (не используется)

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    print(f"записано: {args.out} ({len(data)} байт)")

    # --- самопроверка дизассом ------------------------------------------------
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_LITTLE_ENDIAN
    md = Cs(CS_ARCH_ARM, CS_MODE_LITTLE_ENDIAN)
    md.skipdata = True
    print(f"\n--- цикл {A_LOOP:#x} ---")
    code = bytes(data[A_LOOP - V2O : A_LOOP - V2O + 14 * 4])
    for ins in md.disasm(code, A_LOOP):
        print(f"  {ins.address:#08x}: {ins.mnemonic} {ins.op_str}")
    print(f"--- гейт {A_GATE:#x} ---")
    code = bytes(data[A_GATE - V2O : A_GATE - V2O + 3 * 4])
    for ins in md.disasm(code, A_GATE):
        print(f"  {ins.address:#08x}: {ins.mnemonic} {ins.op_str}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
