"""Build a standalone design preview; does not change firmware icon assets."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'components/system/os/services/status_icons.inc').read_text(encoding='utf-8')


def bitmap(name, width, height):
    body = re.search(r'\b' + name + r'\[[^;]+?=\s*\{([^}]+)', source, re.S).group(1)
    data = bytes(int(n, 16) for n in re.findall(r'0x([0-9A-Fa-f]{2})', body))
    stride = (width + 7) // 8
    assert len(data) == stride * height
    return ''.join(f'<rect x="{x}" y="{y}" width="1" height="1"/>'
                   for y in range(height) for x in range(width)
                   if data[y * stride + x // 8] & (128 >> (x % 8)))


wifi = bitmap('status_icon_wifi_16', 16, 16)


def pixels(rows, x=0, y=0):
    return ''.join(f'<rect x="{x+col}" y="{y+row}" width="1" height="1"/>'
                   for row, line in enumerate(rows) for col, bit in enumerate(line) if bit == '#')


# All three modes use one 24x12 shell: D-pad left, transport mark right.
pad_rows = ['...##################...', '..#..................#..',
              '.#....................#.', '#......................#',
              '#......................#', '#......................#',
              '#......................#', '#......................#',
              '#......................#', '.#....................#.',
              '..####################..', '........................']
pad = pixels(pad_rows)
solid_pad = pixels(['.' * row.index('#') + '#' * (row.rindex('#') - row.index('#') + 1)
                    if '#' in row else row for row in pad_rows])
dpad = pixels(['..#..', '..#..', '#####', '..#..', '..#..'], 4, 3)
modes = {
    'bt': pixels(['..#...', '..##..', '#.#.#.', '.###..', '..#...',
                  '.###..', '#.#.#.', '..##..', '..#...'], 14, 1),
    'ap': pixels(['.#..##.', '#.#.#.#', '###.##.', '#.#.#..', '#.#.#..'], 13, 3),
    'lan': pixels(['..####..', '.#....#.', '#..##..#', '..#..#..',
                   '...##...', '...##...'], 13, 2),
}


def icon(kind, active, x=0, y=0):
    outline = solid_pad if active else pad
    ink = 'var(--lcd)' if active else 'currentColor'
    shape = f'<g transform="translate(0 2)">{outline}<g fill="{ink}">{dpad}{modes[kind]}</g></g>'
    return f'<g transform="translate({x} {y})">{shape}</g>'


def bar(items, width=400, inverted=False):
    x = width - 34
    shapes = f'<rect x="{x}" y="6" width="22" height="11" fill="none" stroke="currentColor"/><rect x="{x+22}" y="9" width="2" height="5"/><rect x="{x+2}" y="8" width="15" height="7"/>'
    x -= 22
    shapes += f'<g transform="translate({x} 3)">{wifi}</g>'
    for kind, active in reversed(items):
        x -= 30
        shapes += icon(kind, active, x, 4)
    # Compact the date in the 300px layout so the icons retain their own space.
    date = '11-29' if width == 300 else '11-29 星期日'
    time_x = 82 if width == 300 else 159
    return f'''<svg class="bar {('inverse' if inverted else '')}" width="{width}" height="32" viewBox="0 0 {width} 32" aria-label="状态栏设计预览">
    <rect width="{width}" height="32" fill="var(--lcd)"/>
    <text x="4" y="17" class="clock">{date}</text><text x="{time_x}" y="17" class="clock">14:28</text>
    {shapes}<path d="M0 25H{width}" stroke="currentColor"/></svg>'''


states = [('蓝牙已开启', '等待手柄或键盘连接', 'bt', False),
          ('蓝牙已连接', '任意 HID 连接后手柄反色', 'bt', True),
          ('AP 手柄已开启', '仅连上热点仍显示等待', 'ap', False),
          ('AP 手柄有活动', '收到网页手柄心跳或按键', 'ap', True),
          ('Wi-Fi 手柄已开启', '等待同网络内的网页手柄', 'lan', False),
          ('Wi-Fi 手柄有活动', '收到网页手柄心跳或按键', 'lan', True)]
cards = ''
for i, (title, note, kind, active) in enumerate(states):
    cards += f'''<article><div class="card-head"><span class="num">0{i+1}</span><h2>{title}</h2></div>
    <div class="screen">{bar([(kind, active)])}<div class="screen-body"><span>状态栏预览</span><span>400 × 300 单色屏</span></div></div>
    <div class="detail"><svg width="72" height="48" viewBox="0 0 24 16">{icon(kind, active)}</svg><p>{note}<br><small>{('反色手柄：已连接／近期有活动' if active else '空心手柄：已开启，等待连接')}</small></p></div></article>'''

html = '''<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>状态栏连接图标效果图</title><style>
*{box-sizing:border-box}body{margin:0;background:#f2f1ed;color:#222;font:14px "Microsoft YaHei",sans-serif}main{max-width:1080px;margin:auto;padding:34px 30px}header{margin-bottom:25px}.tag{font-size:12px;letter-spacing:2px;color:#666}h1{font-size:28px;margin:8px 0 10px}header p{color:#666;margin:0;line-height:1.7}.grid{display:grid;grid-template-columns:1fr 1fr;gap:18px}article{background:#fff;border:1px solid #d8d6d0;border-radius:12px;padding:20px;min-width:0}.card-head{display:flex;align-items:center;gap:10px;margin-bottom:14px}.num{font:12px monospace;color:#777;border:1px solid #ddd;padding:4px 6px}h2{font-size:16px;margin:0}.screen{border:1px solid #a3a79d;background:#e4e7da;padding:12px;overflow:auto}.bar{--lcd:#e4e7da;color:#10130e;display:block;margin:auto;shape-rendering:crispEdges;fill:currentColor;flex-shrink:0}.bar.inverse{--lcd:#151a14;color:#e4e7da}.clock{font:16px SimSun,serif;fill:currentColor}.mode{font:bold 12px Consolas,monospace;fill:currentColor}.screen-body{display:flex;justify-content:space-between;padding:14px 1px 4px;font-size:11px;color:#747b6a}.detail{display:flex;gap:20px;align-items:center;margin-top:18px;min-height:48px}.detail svg{--lcd:white;shape-rendering:crispEdges;flex-shrink:0}.detail p{line-height:1.9;font-size:12px;margin:0}small{color:#777;font-size:11px}.wide{grid-column:1/-1}.samples{display:flex;gap:24px;align-items:center;flex-wrap:wrap;margin-top:16px}.samples>div{max-width:100%;min-width:0}.sample{max-width:100%;overflow:auto;padding:12px;background:#e4e7da;border:1px solid #a3a79d}.sample-label{color:#777;font-size:12px;margin-top:8px}footer{font-size:12px;color:#666;line-height:1.9;margin-top:20px}@media(max-width:800px){.grid{grid-template-columns:1fr}main{padding:20px 14px}.wide{grid-column:auto}}
</style><main><header><div class="tag">LinTOS / 状态栏方案预览</div><h1>手柄左侧方向键，右侧连接标识</h1><p>未连接显示空心手柄；连接后手柄整体反色，内部方向键和模式标识镂空。关闭后隐藏。<br>以下为设计效果图，尚未写入连接图标固件逻辑。</p></header><section class="grid">'''
html += cards
html += f'''<article class="wide"><h2>并存与反白预览</h2><div class="samples"><div><div class="sample">{bar([('bt', True), ('ap', True)])}</div><div class="sample-label">400px：蓝牙与 AP 手柄并存，STA Wi-Fi 独立显示</div></div><div><div class="sample">{bar([('bt', True), ('lan', True)], inverted=True)}</div><div class="sample-label">400px：反白状态栏</div></div><div><div class="sample">{bar([('bt', True), ('ap', True)], width=300)}</div><div class="sample-label">300px：日期缩短，保留时间和连接图标</div></div></div></article></section><footer>网页手柄按最近 15 秒心跳／按键判断活动，超时回到空心手柄。三种模式统一使用手柄轮廓，内部左侧为方向键，右侧分别为蓝牙、AP、Wi-Fi 标识。<br>手柄主体 24×12 像素，内部标识使用单色像素绘制；电池旁独立的 Wi-Fi 图标仍表示 STA 网络状态。放大图用于辨识细节。</footer></main></html>'''
out = ROOT / 'previews/statusbar-connections.html'
out.write_text(html, encoding='utf-8')
print(out)
