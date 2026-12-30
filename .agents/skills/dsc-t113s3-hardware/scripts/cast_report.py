#!/usr/bin/env python3
"""Report only geometry and counters from an authorized DSC snapshot. No network I/O."""
import argparse
import json
import math
import re
import sys
from pathlib import Path


def number(obj, key):
    v = obj.get(key)
    return v if type(v) is int and v >= 0 else None


def size(obj, x, y):
    w, h = number(obj, x), number(obj, y)
    return (w, h) if w and h else None


def fmt(pair):
    return f'{pair[0]} × {pair[1]}'


def mode(obj):
    if obj.get('miracastState') == 'stream':
        if obj.get('playing') is True and obj.get('visible') is True:
            return 'Miracast'
    elif obj.get('active') is True:
        return 'DSC'
    return None


def report(obj, previous=None, seconds=None, plane=''):
    kind = mode(obj)
    if not kind:
        if obj.get('miracastState') == 'stream':
            return 'Miracast 正在接收或当前不可见，不能确认显示尺寸。'
        if obj.get('playing') is True:
            return '有其他媒体在播放；不能按 Miracast 判断。'
        if 'enabled' in obj or 'active' in obj or 'miracastState' in obj:
            return '该接口没有正在显示的投屏。'
        raise ValueError('不是 DSC 投屏状态')
    frame = size(obj, 'videoWidth', 'videoHeight')
    system = kind == 'Miracast'
    codec = 'H.264' if system else {'h265': 'H.265', 'h264': 'H.264', 'jpeg': 'JPEG'}.get(obj.get('codec'), '编码未报告')
    out = [f'{kind} · {codec}']
    if system:
        cap, h, fps, shown = (number(obj, 'miracast' + k) for k in
                              ('MaxHeight', 'SelectedHeight', 'SelectedFps', 'DisplayFps'))
        if cap:
            out.append(f'接收上限：{cap} 行')
        if h:
            out.append(f'手机选择：{h}p' + (f' / {fps} fps' if fps else ''))
        if shown is not None:
            out.append(f'接收端显示：{shown} fps')
    if not frame:
        return '\n'.join(out + ['编码尺寸尚未报告。'])
    out.append('实际编码：' + fmt(frame))
    content = size(obj, 'miracastActiveWidth', 'miracastActiveHeight') if system else None
    if content and (content[0] > frame[0] or content[1] > frame[1]):
        out.append('有效区域超出编码尺寸，可能正在切换方向；待稳定后重新采样。')
        content = None
    if content:
        out.append(f'有效内容：{fmt(content)}（编码帧宽度的 {content[0]/frame[0]:.1%}，'
                   f'面积的 {math.prod(content)/math.prod(frame):.1%}）')
        if plane:
            # Do not infer a video layer solely from the framebuffer dimensions.
            pairs = re.findall(r'crop\[\s*\d+,\s*\d+,\s*(\d+),\s*(\d+)\]\s+frame\[\s*\d+,\s*\d+,\s*(\d+),\s*(\d+)\]', plane)
            matches = [(int(w), int(h)) for a, b, w, h in pairs if (int(a), int(b)) == content]
            angle = number(obj, 'displayDegrees')
            if len(matches) == 1 and angle in (0, 90, 180, 270) and all(matches[0]):
                cw, ch = content[::-1] if angle in (90, 270) else content
                out.append(f'匹配图层窗口：{fmt(matches[0])}（横向 {matches[0][0]/cw:.2f}×，纵向 {matches[0][1]/ch:.2f}×）')
            else:
                out.append('无法唯一匹配裁切图层和方向；不推算放大倍数。')
    elif system:
        out.append('没有可靠的去边尺寸。')
    if previous is not None:
        names = ['decodedFrames', 'miracastPackets', 'miracastLost', 'miracastRepairs'] if system else ['presented']
        compatible = (mode(previous) == kind and size(previous, 'videoWidth', 'videoHeight') == frame
                      and obj.get('codec') == previous.get('codec'))
        delta = {}
        for key in names:
            a, b = number(previous, key), number(obj, key)
            if a is not None and b is not None:
                compatible &= b >= a
                delta[key] = b - a
        if not compatible:
            out.append('档位、会话已变化或计数器回退，不能比较。')
        else:
            for key, diff in delta.items():
                extra = ''
                if seconds and key == names[0]:
                    extra = f'（{diff / seconds:.2f} fps）'
                out.append(f'{key} 增量：{diff}{extra}')
    return '\n'.join(out)


def snapshot(name):
    raw = sys.stdin.buffer.read() if name == '-' else Path(name).read_bytes()
    obj = json.loads(raw)
    if not isinstance(obj, dict):
        raise ValueError('需传入单个投屏状态对象')
    return obj


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('current', nargs='?', default='-', help='/v1/tv 或 /v1/cast 的 JSON 响应，默认标准输入')
    ap.add_argument('--previous', help='同一会话先前的响应文件')
    ap.add_argument('--seconds', type=float, help='两次采样实际间隔（秒）')
    ap.add_argument('--plane', type=Path, help='同期 /sys/class/disp/disp/attr/sys 输出')
    args = ap.parse_args()
    if args.seconds is not None and (not args.previous or not math.isfinite(args.seconds) or args.seconds <= 0):
        ap.error('--seconds 需为正数并配合 --previous 使用')
    try:
        print(report(snapshot(args.current), snapshot(args.previous) if args.previous else None,
                     args.seconds, args.plane.read_text(encoding='utf-8-sig') if args.plane else ''))
    except (OSError, TypeError, ValueError) as e:
        ap.error(str(e))


if __name__ == '__main__':
    main()
