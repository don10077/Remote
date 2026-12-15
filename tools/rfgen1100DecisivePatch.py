"""Сборка патченного rfgen-zw для решающего теста: шлёт `00 66 ff` удлинителю.

Берёт **diag**-бинарник (результат `rfgen1100DiagPatch.py`: видимость логов
severity 0x19/0x7d -> 0x32) и делает два поведения:

1. 0x109328 — гейт unit-теста: `bl 0x101310` -> `mov r0, #1`.
   Демон при старте создаёт поток тестовой функции (тот же приём, что в
   `zwave1100Pairing.py`: привязка 08.12.2026 работала через этот гейт).

2. 0x10F658..0x10F684 — тело тестовой функции заменено циклом:
   20 повторов «usleep(6с) -> RequestExtenderState(nodeId=2, flag=0xff) ->
   usleep(6с)». RequestExtenderState (0x1175f0) пишет в UDP-буфер байты
   `00 66 ff` и коммитит (0x10e390) — эталонный короткий кадр §4.3
   rf-extender-1100.md, на который удлинитель отвечает «return from the extender».

Слова цикла и пула совпадают с `zwave1100Pairing.py` (проверено на пульте
08.12.2026); отличаются двумя словами: вместо Queue_NetworkAction(0) —
mov r0,#2 / mov r1,#0xff / bl RequestExtenderState.

Запуск:
    C:\\Python312\\python.exe tools/rfgen1100DiagPatch.py --out temp/diag-step1.bin
    C:\\Python312\\python.exe tools/rfgen1100DecisivePatch.py --base temp/diag-step1.bin

Каждое исходное слово проверяется; при несовпадении скрипт падает.
"""
from __future__ import annotations

import argparse
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_BASE = ROOT / "temp" / "1100" / "diag-step1.bin"
DEFAULT_OUT = ROOT / "dumps" / "1100" / "bin" / "rfgen-zw.decisive"

# (адрес, слово в базе, новое слово)
PATCHES: tuple[tuple[int, int, int], ...] = (
    # --- гейт unit-теста: принудительно «тестовый режим» -------------------
    (0x109328, 0xEBFFDFF8, 0xE3A00001),  # bl 0x101310 -> mov r0, #1
    # --- тестовый цикл: 20 × (6с + RequestExtenderState(2, 0xff) + 6с) -----
    (0x10F658, 0xE1A0C00D, 0xE1A0400E),  # mov r4, lr        (сохранить адрес возврата)
    (0x10F65C, 0xE92DD870, 0xE3A05014),  # mov r5, #20       (счётчик повторов)
    (0x10F660, 0xE24CB004, 0xE59F00C4),  # ldr r0, [pc, #0xC4] -> 0x10F72C (6 000 000 мкс)
    (0x10F664, 0xEBFFC83D, 0xEBFFC74D),  # bl usleep (0x1013A0)
    (0x10F668, 0xE3500000, 0xE3A00002),  # mov r0, #2        (nodeId = 2)
    (0x10F66C, 0xE3E04000, 0xE3A010FF),  # mov r1, #0xff     (flag)
    (0x10F670, 0x1A00002F, 0xEB001FDE),  # bl RequestExtenderState (0x1175f0)
    (0x10F674, 0xE59F10C0, 0xE59F00B0),  # ldr r0, [pc, #0xB0] -> 0x10F72C
    (0x10F678, 0xE59F20C0, 0xEBFFC748),  # bl usleep (0x101380)
    (0x10F67C, 0xE59F00C0, 0xE2555001),  # subs r5, r5, #1
    (0x10F680, 0xE1A05001, 0x1AFFFFF6),  # bne 0x10F660      (цикл; в pairing было 0x10F66C —
    #                                       там петля пропускала первый usleep, здесь полный цикл)
    (0x10F684, 0xE1A06002, 0xE1A0F004),  # mov pc, r4        (возврат)
    # --- пул: задержки цикла ------------------------------------------------
    (0x10F72C, 0xE3A00000, 0x005B8D80),  # 6 000 000 мкс
    (0x10F73C, 0x0010F2C0, 0x00B71B00),  # 12 000 000 (как в pairing; на этот цикл не ссылается)
)

V2O = 0x100000


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--base", type=pathlib.Path, default=DEFAULT_BASE,
                    help=" diag-бинарник (выход rfgen1100DiagPatch.py)")
    ap.add_argument("--out", type=pathlib.Path, default=DEFAULT_OUT)
    args = ap.parse_args()

    data = bytearray(args.base.read_bytes())
    if len(data) != 146355:
        raise SystemExit(f"неожиданный размер базы: {len(data)}")

    errors = []
    for addr, old, _new in PATCHES:
        cur = struct.unpack_from("<I", data, addr - V2O)[0]
        if cur != old:
            errors.append(f"{addr:#08x}: в базе {cur:08x}, ожидалось {old:08x}")
    if errors:
        raise SystemExit("база не совпадает с таблицей (нужен свежий diag-патч):\n" + "\n".join(errors))

    for addr, _old, new in PATCHES:
        struct.pack_into("<I", data, addr - V2O, new)

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    print(f"записано: {args.out} ({len(data)} байт, правок: {len(PATCHES)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
