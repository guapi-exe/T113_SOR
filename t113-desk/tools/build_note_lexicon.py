"""Generate the offline IME tables. No network or generation on the device.
Usage: python tools/build_note_lexicon.py dict.txt pinyin.txt large_pinyin.txt
Inputs: fxsjy/jieba jieba/dict.txt, mozillazg/pinyin-data 0.16.1 and
mozillazg/phrase-pinyin-data 0.20.1. See licenses/{jieba,pinyin-data,phrase-pinyin-data}.txt.
"""
from collections import Counter
from hashlib import sha256
from pathlib import Path
from sys import argv
from unicodedata import normalize
import math
import re

SRC = Path(__file__).resolve().parents[1] / 'device/src'
# Notes are closer to shopping lists and short messages than to news articles.
COMMON = '''你好 您好 你们 大家 大家好 世界 你好世界 早安 晚安 谢谢 再见 朋友 中国 中文 汉字
拼音 输入 输入法 测试 测试一下 新建 便签 便签本 笔记 记录 提醒 提醒我 记得 不要忘记 别忘了
今天 明天 后天 昨天 早上 上午 中午 下午 晚上 今晚 今早 明早 明晚 凌晨 早晨 周末 本周 下周 下个月
星期 星期一 星期二 星期三 星期四 星期五 星期六 星期天 周一 周二 周三 周四 周五 周六 周日
一点 两点 三点 四点 五点 六点 七点 八点 九点 十点 十一点 十二点 半个小时 一小时 分钟 小时 时间 闹钟
现在 然后 可以 还有 想要 我们 需要 这个 什么 一下 电话 回家 出门 取件 取快递 快递 收货 下单 买菜 买东西
买牛奶 牛奶 鸡蛋 水果 苹果 面包 早餐 午饭 晚饭 吃饭 喝水 购物 清单 购物清单 超市 洗衣服 休息 睡觉 起床 锻炼 运动 跑步
上班 下班 打卡 学习 复习 作业 考试 计划 目标 任务 待办 事项 工作 会议 开会 会议室 会议记录 安排 准备 预约
公司 同事 联系 客户 回复 消息 邮件 报告 文件 资料 财务 报销 发票 付款 还款 生日 礼物 充电 带伞 天气 下雨
手机 电脑 桌面 屏幕 键盘 触摸 固件 打印 打印机 耗材 设备 网络 无线 电源 项目 开发 设计 硬件 软件 更新 保存
内容 正文 标题 自动 换行 文字 这是 一个 实验 方案 确认 修改 整理 检查 完成 解决 问题 发送 通知 提交 记下
北京 上海 深圳 广州 杭州 成都 西安 重庆 银行 出差 旅行 机场 车票 火车 高铁 酒店 地址 地铁 打车 出发'''.split()
FIRST = {
    'wo': '我',    'ni': '你呢尼',    'hao': '好号浩',    'de': '的得地',
    'le': '了乐勒',    'ma': '吗妈马嘛',    'ba': '吧把八爸',    'shi': '是时事十市试师使式识室世',
    'zai': '在再载',    'ta': '他她它塔',    'men': '们门闷',    'zhe': '这着者',
    'na': '那拿哪纳',    'ne': '呢',    'yi': '一以已意易衣医亿忆',    'li': '里力理利立李离',
    'ji': '记机几级及计基己集际技',    'jian': '见间件建键检简减健',    'qian': '签前钱千欠迁潜牵',    'xie': '写谢些鞋协',
    'xia': '下夏吓虾',    'hui': '会回灰汇惠挥',    'kai': '开凯',    'yue': '月约越阅乐',
    'shang': '上商伤尚',    'ming': '明名命鸣',    'tian': '天田填添甜',    'ri': '日',
    'yao': '要药邀摇腰',    'zhi': '之只知值至直纸制指志置',    'zhong': '中种重钟众终',    'bu': '不步部补布',
    'ge': '个各歌哥格隔',    'ke': '可课克客科刻颗渴壳棵',    'yong': '用永勇拥',    'you': '有又由友右油优游邮尤',
    'zuo': '做作左坐昨座',    'di': '第地低底弟滴帝',    'dan': '单但蛋担丹淡',    'dao': '到道导倒刀岛',
    'ye': '也夜页业叶野',    'ya': '呀压亚牙鸭',    'ren': '人任认仁忍',    'er': '二而儿耳',
    'san': '三散伞',    'si': '四思死丝司寺似',    'wu': '五无午务物屋误武吴',    'liu': '六流留刘',
    'qi': '七起其期气器奇骑旗',    'jiu': '九就久酒旧救',    'dian': '点电店典垫',    'kan': '看刊砍',
    'xi': '西系洗习喜希息细席戏',    'an': '安按案暗岸',    'chang': '长常场厂唱尝',    'chong': '重充冲虫宠',
    'hang': '行航杭巷',    'xing': '行性型星姓形兴醒',    'dou': '都豆斗逗',    'duo': '多朵躲夺',
    'mai': '买卖麦迈',    'man': '慢满漫蛮',    'wan': '晚完万玩碗弯',    'zao': '早造糟遭灶澡',
    'shui': '水谁睡税',    'xiang': '想向像相香项响象箱享乡',    'xin': '新心信辛欣',    'bian': '便边变编遍扁辨鞭',
    'pin': '拼品频聘贫',    'yin': '音因引银印饮隐',    'fa': '发法罚乏阀',    'ce': '测侧册策厕',
    'zi': '字子自资紫姿仔',    'shuo': '说硕朔',    'ting': '听停厅挺庭亭蜓',    'chu': '出初处除厨楚触储',
}


def read(path, digest):
    raw = Path(path).read_bytes()
    if sha256(raw).hexdigest() != digest:
        raise ValueError('unexpected input: ' + str(path))
    return raw.decode('utf-8').splitlines()


def ascii_py(text):
    return ''.join('v' if c == '\u0308' else c for c in normalize('NFD', text)
                   if c.isascii() or c == '\u0308').replace('uv', 'v')


def build(freq_file, char_file, phrase_file):
    char_rows = read(char_file, '57f110a03bf8f67a445fc3be2f61dad87bef172f2e9a73ebc3519a2e938d6d0f')
    main = {}
    for row in char_rows:
        if row.startswith('U+'):
            number, readings = row.split()[:2]
            main[chr(int(number[2:-1], 16))] = ascii_py(readings.split(',')[0])
    table = SRC / 'note_pinyin.h'
    inventory = dict(re.findall(r'{"([a-z]+)", "([^"]+)"}', table.read_text(encoding='utf-8')))
    assert 400 < len(inventory) < 512
    freq, counts = {}, Counter()
    for line in read(freq_file, '7197c3211ddd98962b036cdf40324d1ea2bfaa12bd028e68faa70111a88e12a8'):
        token, weight, tag = line.split()
        weight = int(weight)
        if len(token) == 1:
            counts[token] += weight * 2
        elif 2 <= len(token) <= 5 and tag not in ('nr', 'nrfg', 'nrt'):
            freq[token] = weight
            for c in token:
                counts[c] += weight
    for word in COMMON:
        freq[word] = max(freq.get(word, 0), 120000)
    vocal = {}
    for row in read(phrase_file, '6d88cd05ad11fcd4f855eea2a5a9c639a3c2edc3ea754d2ab402ba128dbe3d2b'):
        word, _, syllables = row.partition(': ')
        if word in freq and word not in vocal:
            vocal[word] = ascii_py(syllables).split()
    vocal.update({'便签': ['bian', 'qian'], '银行': ['yin', 'hang'], '重庆': ['chong', 'qing'],
                  '换行': ['huan', 'hang'], '自动': ['zi', 'dong']})
    # Keep all single-character alternatives, even uncommon polyphonic readings.
    positions = {}
    text = ['/* GB2312, pinyin-data 0.16.1. Ranked by tools/build_note_lexicon.py. */',
            'static const struct { const char *reading, *characters; } note_pinyin[] = {']
    for i, (syllable, chars) in enumerate(sorted(inventory.items())):
        priority = FIRST.get(syllable, '')
        ordered = sorted(chars, key=lambda c: (priority.find(c) if c in priority else 128,
                         -counts[c] * (100 if main.get(c) == syllable else 1), ord(c)))
        text.append('    {"%s", "%s"},' % (syllable, ''.join(ordered)))
        for j, c in enumerate(ordered[:128]):
            positions[(syllable, c)] = (i, j)
    buckets = [[] for _ in inventory]
    count = 0
    for word, freq_value in sorted(freq.items(), key=lambda kv: (-kv[1], kv[0])):
        spell = vocal.get(word, [main.get(c) for c in word])
        if len(spell) != len(word) or not all(key in positions for key in zip(spell, word)):
            continue
        (idx, first), *tail = [positions[key] for key in zip(spell, word)]
        # First syllable implicit. Then length:2 + frequency:6, first glyph,
        # and one (syllable:9 + glyph:7) pair per remaining syllable.
        level = min(63, int(3 * math.log2(freq_value + 1)))
        record = [(len(word)-2)*64 + level, first]
        for syllable, glyph in tail:
            code = syllable * 128 + glyph
            record.extend([code & 255, code >> 8])
        buckets[idx].extend(record)
        count += 1
        if count == 21000:
            break
    raw, offsets = [], [0]
    for bucket in buckets:
        raw.extend(bucket)
        offsets.append(len(raw))
    # Offsets are in units of two bytes, not byte addresses.
    assert len(raw) < 131072
    data = ['/* Generated by tools/build_note_lexicon.py, see licenses/. */']
    for decl, values in [('unsigned short note_offsets', [v//2 for v in offsets]),
                         ('unsigned char note_words', raw)]:
        data.append('static const %s[] = {' % decl)
        for i in range(0, len(values), 24):
            data.append('    ' + ','.join(str(v) for v in values[i:i+24]) + ',')
        data.append('};')
    table.write_bytes(('\n'.join(text + ['};', ''])).encode())
    (SRC/'note_words.h').write_bytes(('\n'.join(data)+'\n').encode())
    print(len(inventory), 'syllables,', count, 'phrases,', len(raw), 'bytes')


if __name__ == '__main__':
    build(*argv[1:])
