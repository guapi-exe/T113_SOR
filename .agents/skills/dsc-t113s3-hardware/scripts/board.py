#!/usr/bin/env python3
"""DSC V2 passive pin lookup and EasyEDA Pro export cross-check. Python 3.9+."""
import argparse
import json
import sys
from collections import Counter, defaultdict
from pathlib import Path

INDEX = Path(__file__).resolve().parents[1] / 'references' / 'v2.js'
LABEL = {'both': '两版均装', 'battery': '仅电池版', 'direct': '仅直供版',
         'optional': '两版均不装', 'pcb': '板上结构'}


def load_index():
    text = INDEX.read_text(encoding='utf-8').strip()
    # Strict data only: the offline viewer also reads this file. Never evaluate JS.
    data = json.loads(text.removeprefix('const DSC_BOARD = ').removesuffix(';'))
    return data['parts'], data['soc']


def flatten(parts):
    return {(r, str(n)): net for r, part in parts.items() for n, net in part['pins'].items()}


def board_pins(part):
    return {**part['pins'], **part.get('pcbPads', {})}


def read_schematic(file):
    docs = json.loads(file.read_text(encoding='utf-8-sig'))
    matches = []
    for doc in docs if isinstance(docs, list) else [docs]:
        if isinstance(doc, str):
            doc = json.loads(doc)
        parts = {}
        for part in doc['components'].values():
            ref = part['props']['Designator']
            if ref in parts:
                raise ValueError(f'原理图位号重复：{ref}')
            parts[ref] = part
        if parts.get('U2', {}).get('props', {}).get('Manufacturer Part') == 'T113-S3':
            matches.append(parts)
    if len(matches) != 1:
        raise ValueError(f'需要唯一 U2 = T113-S3 的网表，实际找到 {len(matches)} 份')
    return {(ref, str(pin)): p.get('net') or '' for ref, part in matches[0].items()
            for pin, p in part['pinInfoMap'].items()}


def read_board(file):
    refs, pads, result = {}, [], {}
    with file.open(encoding='utf-8-sig') as lines:
        for line in lines:
            a, sep, b = line.strip().partition('||')
            if not sep:
                continue
            header = json.loads(a)
            kind = header.get('type')
            if kind not in ('ATTR', 'PAD_NET'):
                continue
            row = json.loads(b.removesuffix('|'))
            if kind == 'ATTR' and row.get('key') == 'Designator':
                refs[row['parentId']] = row['value']
            elif kind == 'PAD_NET':
                _, comp, number, *_ = json.loads(header['id'])
                pads.append((comp, str(number), row.get('padNet') or ''))
    if len(set(refs.values())) != len(refs):
        raise ValueError('PCB 位号重复')
    for comp, number, net in pads:
        key = refs[comp], number
        if result.setdefault(key, net) != net:
            raise ValueError(f'同号焊盘跨网：{key[0]}.{number}')
    return result


def compare(label, expected, actual):
    diff = sorted(key for key in expected.keys() | actual.keys() if expected.get(key) != actual.get(key))
    print(f'{label}：{len(actual)} 个引脚键，差异 {len(diff)}')
    for key in diff[:30]:
        old, new = (m.get(key, '缺失') or '未连' for m in (expected, actual))
        print(f'  {key[0]}.{key[1]}  索引 {old} / 导出 {new}')
    if len(diff) > 30:
        print(f'  其余 {len(diff) - 30} 处省略')
    return not diff


def check(parts, soc, nets, pcb):
    pins = flatten(parts)
    stats = Counter(p['fit'] for p in parts.values())
    required = {('U2', '129'): 'GND', ('U2', '39'): 'BL_EN', ('U2', '38'): 'LCD_PWREN_H',
                ('FPC5', '3'): 'TP_INT_L', ('FPC5', '6'): 'TP_RST_L', ('U3', '1'): 'PACK_POS',
                ('U3', '2'): 'PACK_T', ('U3', '3'): 'GND', ('U73', '5'): 'PB4', ('U73', '6'): 'PB5'}
    if (len(soc) != 129 or len(set(soc)) != len(soc) or parts['U2']['value'] != 'T113-S3'
            or set(parts['U2']['pins']) != set(map(str, range(1, 130)))
            or parts['U4'].get('pcbPads') != {f'e{n}': 'GND' for n in range(29, 38)}
            or stats != Counter(both=197, battery=41, direct=2, pcb=6, optional=16)
            or {r for r, p in parts.items() if p['fit'] == 'direct'} != {'R110', 'R113'}
            or any(parts[r]['fit'] != 'battery' for r in ('U3', 'U73', 'U74', 'U76'))
            or any(not (0 <= p['x'] <= 75 and 0 <= p['y'] <= 60) for p in parts.values())
            or any(pins.get(k) != v for k, v in required.items()) or len(pins) != 1020):
        raise ValueError('V2 索引不完整，或与已核对的版本不同；先复核板次和装配表')
    print(f'V2：{len(parts)} 个位号，{len(pins)} 个逻辑引脚，{len(set(pins.values()) - {""})} 条网络')
    ok = True
    if nets:
        ok &= compare('原理图', pins, read_schematic(nets))
    if pcb:
        # U4 exposes nine additional ground lands on this particular footprint.
        lands = {('U4', pin): net for pin, net in parts['U4']['pcbPads'].items()}
        ok &= compare('PCB（含 U4 的 9 个接地焊盘）', {**pins, **lands}, read_board(pcb))
    return ok


def lookup(parts, soc, query, variant):
    nets, aliases = defaultdict(list), {}
    for r, part in parts.items():
        for pin, net in board_pins(part).items():
            if net:
                nets[net].append((r, pin))
            if r == 'U2':
                aliases[soc[int(pin) - 1]] = (r, pin)

    def endpoint(r, pin):
        p = parts[r]
        extra = f' / {soc[int(pin) - 1]}' if r == 'U2' else ''
        if pin in p.get('pcbPads', {}):
            extra += ' / PCB 专用焊盘'
        fit = p['fit']
        label = LABEL[fit]
        if variant and fit != 'pcb':
            label = '已列装' if fit in ('both', variant) else '不装'
        return f"{r}.{pin}{extra}  {p['value']} {p.get('role', '')} [{label}]"

    q = query.strip().upper()
    key = next((k for k in nets if k.upper() == q), None)
    if q in parts:
        p = parts[q]
        print(f"{q}  {p['x']:.2f}, {p['y']:.2f} mm（顶视图封装原点）")
        for n, line in board_pins(p).items():
            print(f"  {endpoint(q, n)} → {line or '未连'}")
        return True
    if '.' in q or q in aliases:
        r, pin = q.split('.', 1) if '.' in q else aliases[q]
        entries = board_pins(parts[r]) if r in parts else {}
        pin = next((n for n in entries if n.upper() == pin), pin)
        key = entries.get(pin)
        if key == '':
            print(endpoint(r, pin), '→ 未连')
            return True
    if not key:
        print(f'未找到 {query}。例：FPC5、U2.39、PE12、IMU_SDA', file=sys.stderr)
        return False
    print(f'{query} → {key}（同网端点，未跨过串联件）')
    for r, pin in nets[key]:
        print(' ', endpoint(r, pin))
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('query', nargs='*', help='位号、位号.脚号、U2 管脚别名或网络名')
    ap.add_argument('--variant', choices=['direct', 'battery'], help='按直供版或电池版标注装配')
    ap.add_argument('--check', action='store_true', help='检查内置 V2 索引')
    ap.add_argument('--netlist', type=Path, help='对照导出的 nets.json')
    ap.add_argument('--pcb', type=Path, help='对照立创 EDA 专业版 board.epcb')
    args = ap.parse_args()
    if not (args.query or args.check or args.netlist or args.pcb):
        ap.error('请输入要查的位号或信号，或使用 --check')
    try:
        parts, soc = load_index()
        ok = True
        if args.check or args.netlist or args.pcb:
            ok = check(parts, soc, args.netlist, args.pcb)
        for q in args.query:
            ok &= lookup(parts, soc, q, args.variant)
        return 0 if ok else 1
    except (OSError, TypeError, ValueError, KeyError, IndexError, AttributeError) as e:
        print(f'不能核对：{e}', file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
