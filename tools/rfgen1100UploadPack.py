"""Сборка загрузочного EZHex: бэкап конфигурации + запись userconfig/rfgen-zw.decisive.

Контейнер .EZHex = XML-заголовок (по </INFORMATION> + конец строки) + ZIP-посылка.
В заголовке полевые BINARYDATASIZE и CHECKSUM (XOR всех байт посылки, seed 0x69,
десятичным текстом) — пересчитываются (core/src/formats/ezhex.cpp).

Запуск:
    C:\\Python312\\python.exe tools/rfgen1100UploadPack.py --in <бэкап.EZHex> --bin <бинарник> --out <загрузочный.EZHex>
"""
from __future__ import annotations

import argparse
import io
import pathlib
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def xor_checksum(payload: bytes) -> int:
    s = 0x69
    for b in payload:
        s ^= b
    return s


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--in", dest="src", required=True, type=pathlib.Path)
    ap.add_argument("--bin", dest="binary", required=True, type=pathlib.Path)
    ap.add_argument("--out", dest="out", required=True, type=pathlib.Path)
    ap.add_argument("--entry", default="userconfig/rfgen-zw.decisive")
    args = ap.parse_args()

    data = args.src.read_bytes()
    tag = data.find(b"</INFORMATION>")
    if tag < 0 or not data.startswith(b"<?xml"):
        raise SystemExit(" это не .EZHex: нет заголовка")
    header_end = tag + len(b"</INFORMATION>")
    if data[header_end : header_end + 2] == b"\r\n":
        header_end += 2
    elif data[header_end : header_end + 1] == b"\n":
        header_end += 1
    header = data[:header_end].decode("ascii")
    payload = data[header_end:]

    # контроль: исходные поля заголовка должны сходиться
    import re

    m_size = re.search(r"<BINARYDATASIZE>(\d+)</BINARYDATASIZE>", header)
    m_sum = re.search(r"<CHECKSUM>(\d+)</CHECKSUM>", header)
    if not m_size or int(m_size.group(1)) != len(payload):
        raise SystemExit("бэкап: BINARYDATASIZE не сходится с посылкой")
    if not m_sum or int(m_sum.group(1)) != xor_checksum(payload):
        raise SystemExit("бэкап: CHECKSUM не сходится с посылкой")

    # перечитываем ZIP и пересобираем со всех записей + новая
    src_zip = zipfile.ZipFile(io.BytesIO(payload))
    entries = [(i, src_zip.read(i.filename)) for i in src_zip.infolist()]
    names = [i.filename for i, _ in entries]
    if args.entry in names:
        raise SystemExit(f"вход уже содержит {args.entry}")

    bin_data = args.binary.read_bytes()
    print(f"бинарник: {args.binary.name} ({len(bin_data)} Б)")
    for info, content in entries:
        print(f"  {info.filename:<45} {len(content):>8} Б")

    out_buf = io.BytesIO()
    with zipfile.ZipFile(out_buf, "w", zipfile.ZIP_DEFLATED) as zf:
        for info, content in entries:
            mode = (info.external_attr >> 16) & 0xFFFF
            zi = zipfile.ZipInfo(info.filename, date_time=info.date_time)
            zi.compress_type = info.compress_type
            zi.external_attr = info.external_attr
            zf.writestr(zi, content)
        # новая запись: режим 0100775 (исполняемый, как userconfig-файлы), без сжатия
        zi = zipfile.ZipInfo(args.entry, date_time=(2026, 12, 10, 12, 0, 0))
        zi.compress_type = zipfile.ZIP_STORED
        zi.external_attr = (0o100775 << 16)
        zf.writestr(zi, bin_data)
    new_payload = out_buf.getvalue()

    # пересобираем заголовок: заменяем размер и контрольную сумму
    header2 = re.sub(r"<BINARYDATASIZE>\d+</BINARYDATASIZE>",
                     f"<BINARYDATASIZE>{len(new_payload)}</BINARYDATASIZE>", header)
    header2 = re.sub(r"<CHECKSUM>\d+</CHECKSUM>",
                     f"<CHECKSUM>{xor_checksum(new_payload)}</CHECKSUM>", header2)

    args.out.write_bytes(header2.encode("ascii") + new_payload)
    print(f"записано: {args.out} ({args.out.stat().st_size} Б, посылка {len(new_payload)} Б)")

    # самопроверка: контрольная сумма и список записей
    check = zipfile.ZipFile(io.BytesIO(new_payload))
    assert check.testzip() is None
    assert args.entry in check.namelist()
    assert check.read(args.entry) == bin_data
    print("самопроверка: ZIP цел, запись на месте, байт в байт")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
