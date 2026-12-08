"""Сборка патченного rfgen-zw для пульта Harmony 1100.

Скрипт берёт **stock**-бинарник `dumps/1100/bin/rfgen-zw` и применяет таблицу
слов, полученную в ходе исследования привязки к RF-удлинителю C-RE4A.
Итог: `dumps/1100/bin/rfgen-zw.paired`.

Запуск:
    python tools/zwave1100Pairing.py [--stock PATH] [--out PATH]

Требуется только стандартная библиотека (struct).

Что делает патч (адреса — виртуальные, vaddr = файловый offset + 0x100000):

1. 0x11449C..0x11451C — обработчик `ZwaveNetworkSetup_Event` (init, код 1).
   Stock читает «секцию 1» конфигурации: число операций и байт действия.
   На этом пульте секция пуста, поэтому действие читалось как 4 и уходило
   в `SetLearnMode` (0x50) вместо `AddNodeToNetwork` (0x4A). Заменяем чтения
   на `mov r0,#0` + NOP — действие становится 0 (AddNode). Тот же приём
   использован в up9, на котором радио-цепочка работала.

2. 0x112F78..0x11302C — `ZwaveNetworkSetup_RecordResult`.
   Stock берёт из той же секции `ResultDestination`; при 0 пишет
   "Add-Node Configuration Problem" и ничего не сохраняет. Принудительно:
   dest = 1 (RAM), RAM offset = 4 (слот узла 2 = NodeId-1), заголовок и
   счётчик данных = 0. Чтение Triple пропускается, чтобы offset остался 4.

3. Диагностика: уровни логов 0x19/0x7d заменены на 0x32 (видны в syslog),
   плюс тестовый цикл AddNode (20 повторов по 6 с) в зоне unit-тестов
   0x10F658..0x10F684 и обходы гейтов 0x117AA8/0x11883C/0x118998.
   Эти правки не нужны для штатной работы, но именно с ними сняты логи,
   подтверждающие цепочку сохранения.
"""
from __future__ import annotations

import argparse
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_STOCK = ROOT / "dumps" / "1100" / "bin" / "rfgen-zw"
DEFAULT_OUT = ROOT / "dumps" / "1100" / "bin" / "rfgen-zw.paired"

NOP = 0xE1A00000

# (адрес, слово в stock, новое слово)
PATCHES: tuple[tuple[int, int, int], ...] = (
    # --- диагностика: уровень логов 0x19 -> 0x32 -------------------------
    (0x106D30, 0xE3A00019, 0xE3A00032),
    (0x106E2C, 0xE3A00019, 0xE3A00032),
    (0x106E60, 0xE3A00019, 0xE3A00032),
    (0x106F0C, 0xE3A00019, 0xE3A00032),
    (0x107074, 0xE3A00019, 0xE3A00032),
    (0x1070AC, 0xE2400017, 0xE3A00032),  # sub r0, r0, #0x17 -> mov r0, #0x32
    (0x1072B4, 0xE3A0007D, 0xE3A00032),
    (0x107468, 0xE2400E27, 0xE3A00032),  # sub r0, r0, #0x270 -> mov r0, #0x32
    (0x10A1A4, 0xE3A00019, 0xE3A00032),
    (0x10A2F8, 0xE3A00019, 0xE3A00032),
    (0x112FEC, 0xE3A0007D, 0xE3A00032),
    (0x113008, 0xE3A0007D, 0xE3A00032),
    (0x1130B4, 0xE3A00019, 0xE3A00032),
    (0x11313C, 0xE3A00019, 0xE3A00032),
    (0x1131D0, 0xE3A00019, 0xE3A00032),
    (0x113244, 0xE3A00019, 0xE3A00032),
    (0x1132B8, 0xE3A00019, 0xE3A00032),
    (0x113390, 0xE3A00019, 0xE3A00032),
    (0x1133C8, 0xE3A00019, 0xE3A00032),
    (0x1134D4, 0xE3A00019, 0xE3A00032),
    (0x1136D0, 0xE3A00019, 0xE3A00032),
    (0x11374C, 0xE3A00019, 0xE3A00032),
    (0x1137EC, 0xE3A00019, 0xE3A00032),
    (0x11386C, 0xE3A00019, 0xE3A00032),
    (0x1138EC, 0xE3A00019, 0xE3A00032),
    (0x1139C4, 0xE3A00019, 0xE3A00032),
    (0x11883C, 0xE3A00019, 0xE3A00032),
    (0x118884, 0xE3A00019, 0xE3A00032),
    (0x1189A8, 0xE3A00019, 0xE3A00032),
    # --- тестовый флаг/заглушки unit-тестов ------------------------------
    (0x109328, 0xEBFFDFF8, 0xE3A00001),  # unittest = 1
    (0x10F32C, 0xE1A0C00D, 0xE3A00000),
    (0x10F330, 0xE92DD810, 0xE1A0F00E),
    (0x10F3D0, 0xE1A0C00D, 0xE3A00000),
    (0x10F3D4, 0xE92DD810, 0xE1A0F00E),
    (0x10F480, 0xE1A0C00D, 0xE3A00000),
    (0x10F484, 0xE92DDDF0, 0xE1A0F00E),
    (0x10F570, 0xE1A0C00D, 0xE3A00000),
    (0x10F574, 0xE92DD810, 0xE1A0F00E),
    (0x10F5EC, 0xE3A00003, 0xE3A00000),
    (0x10F5F0, 0xEB002191, 0xEB002125),
    (0x10F6EC, 0xEBFFC80F, 0xE3A00001),
    # --- тестовый цикл AddNode: 20 повторов по 6 с -----------------------
    (0x10F658, 0xE1A0C00D, 0xE1A0400E),  # mov r4, lr
    (0x10F65C, 0xE92DD870, 0xE3A05014),  # mov r5, #20
    (0x10F660, 0xE24CB004, 0xE59F00C4),  # ldr r0, =6s
    (0x10F664, 0xEBFFC83D, 0xEBFFC74D),  # bl usleep
    (0x10F668, 0xE3500000, 0xEB000160),  # bl ZwaveModule_Init
    (0x10F66C, 0xE3E04000, 0xE3A00000),  # mov r0, #0
    (0x10F670, 0x1A00002F, 0xEB002105),  # bl Queue_NetworkAction
    (0x10F674, 0xE59F10C0, 0xE59F00B0),  # ldr r0, =6s
    (0x10F678, 0xE59F20C0, 0xEBFFC748),  # bl usleep
    (0x10F67C, 0xE59F00C0, 0xE2555001),  # subs r5, r5, #1
    (0x10F680, 0xE1A05001, 0x1AFFFFF9),  # bne loop
    (0x10F684, 0xE1A06002, 0xE1A0F004),  # mov pc, r4
    (0x10F72C, 0xE3A00000, 0x005B8D80),  # пул: 6 000 000 мкс
    (0x10F73C, 0x0010F2C0, 0x00B71B00),  # пул: 12 000 000
    # --- RecordResult: принудительная запись в RAM -----------------------
    (0x112F78, 0xEBFFC5DF, 0xE3A00001),  # ResultDestination := 1
    (0x112FC4, 0xE3A03000, 0xE3A03004),  # RAM offset := 4
    (0x112FD0, 0xEBFFC5DF, NOP),         # не читать Triple (offset остаётся 4)
    (0x113014, 0xEBFFC5B8, 0xE3A00000),  # header[0] := 0
    (0x113020, 0xEBFFC5B5, 0xE3A00000),  # header[1] := 0
    (0x11302C, 0xEBFFC5B2, 0xE3A00000),  # data count := 0
    # --- init: действие 0 (AddNode) вместо чтения секции 1 ---------------
    (0x11449C, 0xE3A00001, 0xE3A00000),
    (0x1144A0, 0xEBFFC10C, NOP),         # Memory_SetSectionAddress
    (0x1144A4, 0xEBFFC094, NOP),         # Memory_ReadByteAndIncrement
    (0x1144A8, 0xEBFFC093, NOP),         # Memory_ReadByteAndIncrement
    (0x114510, 0xE3A00001, 0xE3A00000),
    (0x114514, 0xEBFFC12D, NOP),         # Memory_AddOffset3
    (0x114518, 0xEBFFC06B, NOP),         # Memory_ReadAndSetPointer
    (0x11451C, 0xEBFFC076, NOP),         # Memory_ReadByteAndIncrement
    # --- прочие обходы, унаследованные от up9 ---------------------------
    (0x114694, 0x0A000004, NOP),         # не слать ShiftControllerRole после FAILED
    (0x117AA8, 0xEBFFEFEA, NOP),         # обход гейта GetConfigInfo == 5
    (0x117AB4, 0x1A00000C, 0xEA00000C),
    (0x11893C, 0x0A000016, 0xEAFFFFFF),
    (0x118998, 0x1AFFFFE8, 0xEAFFFFE8),
)

V2O = 0x100000


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--stock", type=pathlib.Path, default=DEFAULT_STOCK)
    ap.add_argument("--out", type=pathlib.Path, default=DEFAULT_OUT)
    args = ap.parse_args()

    data = bytearray(args.stock.read_bytes())
    if len(data) != 146355:
        raise SystemExit(f"неожиданный размер stock-бинарника: {len(data)}")

    errors = []
    for addr, old, new in PATCHES:
        off = addr - V2O
        cur = struct.unpack_from("<I", data, off)[0]
        if cur != old:
            errors.append(f"{addr:#08x}: в stock {cur:08x}, ожидалось {old:08x}")
    if errors:
        raise SystemExit("stock-бинарник не совпадает с таблицей:\n" + "\n".join(errors))

    for addr, _old, new in PATCHES:
        struct.pack_into("<I", data, addr - V2O, new)

    args.out.write_bytes(data)
    print(f"записано: {args.out} ({len(data)} байт, правок: {len(PATCHES)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
