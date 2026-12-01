"""Build a self-contained icon catalogue from the current source tree."""
from pathlib import Path
import base64
import collections
import html
import io
import json
import re
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
items = []


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def clean(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def arrays(path, kind="uint8_t"):
    text = clean(read(path))
    result = {}
    for match in re.finditer(r"\b" + kind + r"\s+(\w+)\s*(?:\[[^\]]*\])+\s*=\s*\{", text):
        end, depth = match.end(), 1
        while depth:
            depth += (text[end] == "{") - (text[end] == "}")
            end += 1
        result[match[1]] = [int(n, 0) for n in re.findall(r"0x[\da-fA-F]+|\b\d+\b", text[match.end():end - 1])]
    return result


def bitmap(data, w, h, packed=False, word=False):
    needed = h if word else (w * h + 7) // 8 if packed else ((w + 7) // 8) * h
    assert len(data) == needed, (w, h, len(data), needed)
    image = Image.new("1", (w, h), 1)
    for y in range(h):
        for x in range(w):
            bit = y * w + x if packed else y * ((w + 7) // 8) * 8 + x
            on = data[y] & (1 << (w - 1 - x)) if word else data[bit // 8] & (128 >> (bit % 8))
            if on:
                image.putpixel((x, y), 0)
    return image


def add(group, title, symbol, path, image, note=""):
    out = io.BytesIO()
    image.save(out, format="PNG")
    items.append(dict(group=group, title=title, symbol=symbol, path=path,
                      width=image.width, height=image.height, note=note,
                      image="data:image/png;base64," + base64.b64encode(out.getvalue()).decode()))


def c_string(value):
    return re.sub(r"(?:\\x[0-9a-fA-F]{2})+", lambda m: bytes.fromhex(m[0].replace("\\x", "")).decode("utf-8"), value)


registry = clean(read("components/apps/apps_registry.c"))
apps = []
for entry in re.findall(r"\{\s*\.id=.*?\}", registry, re.S):
    fields = dict(re.findall(r'\.(\w+)\s*=\s*"([^"\n]*)"', entry))
    icon = re.search(r"\.icon_idx\s*=\s*(ICON_\w+)", entry)
    if not icon:
        continue
    fields = {k: c_string(v) for k, v in fields.items()}
    fields.update(icon=icon[1], hidden=bool(re.search(r"\.hidden\s*=\s*true", entry)),
                  reveal=bool(re.search(r"\.reveal\s*=\s*true", entry)))
    apps.append(fields)

labels = "应用中心 仿真键鼠 手柄 存储 设置 音乐 GB 阅读器 壁纸 番茄钟 GBC NES ArduBoy 小游戏 文曲星 暴龙机 白板 电脑诊断 步步高 终端 USB蓝牙 USB网络 运维助手 修改机 日志诊断 安全工具 计算器 网络检测 摩尔斯 无线探测 MD SMS 收藏夹 骑行 SDR BIOS模拟 飞机雷达 哔哩哔哩 GitHub 仙剑奇侠传 性能监视 天气时钟 小智AI 游戏 闹钟 备忘录".split()
path = "components/ui/ui_common/icons_main.inc"
all_main = arrays(path)
table = re.search(r"main_icons\[MAIN_ICON_COUNT\]\s*=\s*\{(.*?)\};", read(path), re.S)[1]
symbols = re.findall(r"\bmain_icon_\w+", clean(table))
enums = dict((int(n), s) for s, n in re.findall(r"(ICON_\w+)\s*=\s*(\d+)", read("components/ui/ui_common/icons_main_enum.h")))
assert len(symbols) == len(labels) == len(enums) == 46
for i, symbol in enumerate(symbols):
    owners = [a for a in apps if a["icon"] == enums[i]]
    note = "；".join(a["label"] + ("：默认隐藏，可展开" if a["reveal"] else "：默认隐藏" if a["hidden"] else "：默认桌面入口") for a in owners)
    if not owners:
        note = "图标资源保留；当前内置应用注册表无对应入口"
    add("应用图标", labels[i], enums[i] + " / " + symbol, path, bitmap(all_main[symbol], 64, 64), note)
for symbol, data in all_main.items():
    if symbol not in symbols:
        add("应用图标", "传输（独立资源）", symbol, path, bitmap(data, 64, 64), "未占用 main_icons 枚举槽位")

files = {
    "components/ui/ui_common/cat_icons.inc": ("分类图标", 64, 64),
    "components/apps/pages/web_icon.inc": ("页面控件", 64, 64),
    "components/apps/pages/mount_icon.inc": ("页面控件", 64, 64),
    "components/system/os/services/modtool_icons.inc": ("页面控件", 24, 24),
    "components/apps/pages/weather_clock/vendor/flip_sensor_icons.h": ("天气与温湿度", 40, 40),
}
friendly = {"cat_icon_engine": "引擎分类", "cat_icon_store": "独立游戏分类", "cat_icon_tool": "程序分类", "cat_icon_other": "运维分类",
            "web_icon_64": "网页入口", "mount_icon_tf_64": "TF卡挂载", "modtool_icon_mini_24": "修改机迷你图标",
            "diag_icon_m2": "M.2固态硬盘", "diag_icon_hdd": "机械硬盘", "diag_icon_gpu": "显卡", "diag_icon_mb": "主板", "diag_icon_psu": "电源", "diag_icon_pc": "电脑"}
for prefix, name in (("temp", "温度"), ("humi", "湿度")):
    for suffix, state in (("comfort", "舒适"), ("ok", "一般"), ("bad", "不舒适")):
        friendly[f"flip_{prefix}_{suffix}_icon_bits"] = f"{name} · {state}"
for path, (group, w, h) in files.items():
    for symbol, data in arrays(path).items():
        add(group, friendly.get(symbol, symbol), symbol, path, bitmap(data, w, h))

path = "components/apps/pages/mp3_icons.h"
music_labels = ["单曲循环", "列表循环", "随机播放", "上一曲", "播放", "暂停", "下一曲", "音量 · 中（4–6档）", "音量 · 静音（0档）", "音量 · 低（1–3档）", "音量 · 高（7–9档）"]
for (symbol, data), title in zip(arrays(path).items(), music_labels, strict=True):
    size = int(symbol.rsplit("_", 1)[1])
    add("音乐控件", title, symbol, path, bitmap(data, size, size))

path = "components/system/os/services/status_icons.inc"
for symbol, data in arrays(path).items():
    if "bat_" in symbol:
        w, h, count = 32, 16, 7
        note = "保留位图；当前状态栏电池使用手绘线性电量"
    elif "snd_" in symbol:
        w, h, count, note = 32, 16, 4, "声音档位保留资源；不等同于当前页面正在显示"
    else:
        w, h, count, note = (24, 12, 1, "旧版手柄保留资源；当前使用内嵌蓝牙/AP/Wi-Fi标识的三种手柄") if "pad_" in symbol else (16, 16, 1, "Wi-Fi连接/断开") if "wifi_" in symbol else (32, 16, 1, "数据/USB蓝牙状态资源")
    size = ((w + 7) // 8) * h
    assert len(data) == count * size
    for i in range(count):
        add("系统状态栏", symbol + (f" · {i}" if count > 1 else ""), symbol + f"[{i}]", path,
            bitmap(data[i * size:(i + 1) * size], w, h), note)

path = "components/libs/power_status/connection_icons.inc"
for symbol, data in arrays(path, "uint32_t").items():
    mode = {"bt": "蓝牙", "ap": "AP", "lan": "Wi-Fi"}[symbol.rsplit("_", 1)[1]]
    for connected in range(2):
        add("系统状态栏", mode + "手柄 · " + ("已连接" if connected else "等待连接"),
            symbol + f"[{connected}]", path,
            bitmap(data[connected * 12:(connected + 1) * 12], 24, 12, word=True),
            "内部左侧方向键、右侧连接模式；未连接空心，连接后填充并反色内部符号。网页手柄按最近15秒心跳/按键判断活动。")

path = "components/libs/power_status/include/power_status.h"
rules = {"leaf": ("节能模式 · 叶子", "独立左侧槽位：节能设置开启时显示"),
         "low": ("低频提示 · L芯片", "屏保先显示允许浅睡，之后采样CPU频率≤80MHz切换为L，本轮保持；表示已观察到低频，不代表瞬时频率或浅睡驻留"),
         "zzz": ("允许浅睡 · Zzz", "已允许自动浅睡；不代表CPU此刻已睡着"),
         "deep": ("即将深睡 · Z", "深睡关机前提示；不是深睡中持续刷新"),
         "off": ("即将断电 · 电源键", "硬件关断前提示，优先级最高")}
for symbol, data in arrays(path, "uint16_t").items():
    title, note = rules[symbol]
    add("节能与睡眠", title, symbol, path, bitmap(data, 12, 12, word=True), note)

path = "components/apps/pages/weather_clock/vendor/qweather_icons.h"
data = arrays(path)["kQWeatherBitmap"]
names = ["晴", "晴间多云", "阴", "雾", "毛毛雨", "小雨", "中雨", "大雨", "阵雨", "雷暴", "雪", "未知天气"]
glyphs = re.findall(r"\{(\d+),\s*(\d+),\s*(\d+)\},\s*//\s*(\w+)", read(path))
for (offset, w, h, symbol), name in zip(glyphs, names, strict=True):
    offset, w, h = int(offset), int(w), int(h)
    add("天气与温湿度", name, symbol, path, bitmap(data[offset:offset + (w * h + 7) // 8], w, h, packed=True))

for path in sorted((ROOT / "apps/lua").rglob("*.lua")):
    text = path.read_text(encoding="utf-8")
    if not re.search(r"^--@app\s", text, re.M):
        continue
    icon = re.search(r"--@app\s+icon=([A-Za-z0-9+/=]+)", text)
    name = re.search(r"--@app\s+name=(\S+)", text)
    cat = re.search(r"--@app\s+cat=(\S+)", text)
    category = cat[1] if cat else ""
    location = "本地应用目录" if "apps/lua/apps/" in path.as_posix() else "开发源码目录"
    if icon:
        add("Lua应用", name[1] if name else path.stem, path.stem, str(path.relative_to(ROOT)),
            bitmap(base64.b64decode(icon[1]), 64, 64), location + "；源码内嵌图标，设备是否安装取决于TF卡/应用分区")
    else:
        fallback = {"游戏": "mini_games", "运维": "terminal", "标准": "settings", "学习": "book",
                    "资源": "wallpaper", "wallpaper": "wallpaper"}.get(category, "app_mgr")
        if "壁纸" in category:
            fallback = "wallpaper"
        fallback = {"BIOS模拟器.lua": "biossim", "航班雷达.lua": "planeradar"}.get(path.name, fallback)
        add("Lua应用", name[1] if name else path.stem, path.stem, str(path.relative_to(ROOT)),
            bitmap(all_main["main_icon_" + fallback], 64, 64), location + "；未内嵌图标，按 am_app_core.c 文件名/分类规则回退：" + fallback)
for path in sorted((ROOT / "apps/lua/lpk").rglob("icon.bin")):
    data = path.read_bytes()
    if len(data) == 512:
        add("Lua应用", path.parent.name + " · LPK", "icon.bin", str(path.relative_to(ROOT)), bitmap(data, 64, 64), "应用包图标资源")

# Reproduce statusbar geometry for representative states, not the legacy bitmap.
path = "components/system/os/services/svc_statusbar.c"
for percent in (0, 10, 25, 50, 75, 100):
    image = Image.new("1", (24, 12), 1)
    pen = ImageDraw.Draw(image)
    pen.rectangle((0, 0, 20, 11), outline=0)
    pen.rectangle((21, 3, 23, 8), fill=0)
    width = min(17, max(2, (percent * 17 + 50) // 100)) if percent else 0
    if width:
        pen.rectangle((2, 2, 1 + width, 9), fill=0)
    add("系统状态栏", f"当前电池样式 · {percent}%", "svc_draw_battery", path, image, "按源码手绘规则复现；17px内腔随百分比线性填充")
image = Image.new("1", (24, 12), 1)
pen = ImageDraw.Draw(image)
pen.rectangle((0, 0, 20, 11), outline=0)
pen.rectangle((21, 3, 23, 8), fill=0)
for rect in ((10, 3, 11, 3), (9, 4, 10, 4), (8, 5, 11, 5), (9, 6, 10, 6), (8, 7, 9, 8)):
    pen.rectangle(rect, fill=0)
add("系统状态栏", "当前电池样式 · 充电中", "svc_draw_battery / svc_draw_bolt", path, image, "充电时画闪电，隐藏电量填充")
image = Image.new("1", (8, 10), 1)
pen = ImageDraw.Draw(image)
for rect in ((3, 0, 4, 7), (5, 0, 7, 1), (6, 2, 7, 3), (0, 6, 3, 9)):
    pen.rectangle(rect, fill=0)
add("系统状态栏", "音乐播放提示 · 音符", "svc_draw_note_icon", path, image, "按源码矩形坐标复现；与当前播放歌曲名称配合显示")
for path, page in (("components/apps/pages/weather_clock/weather_view.cpp", "天气时钟"),
                   ("components/apps/pages/page_alarm.c", "闹钟"),
                   ("components/apps/pages/page_memo.c", "备忘录")):
    for symbol, data in arrays(path).items():
        if symbol in ("kStatusWifiOn16", "kStatusWifiOff16"):
            add("系统状态栏", page + (" · Wi-Fi已连接" if "On" in symbol else " · Wi-Fi未连接"),
                symbol, path, bitmap(data, 16, 16), "页面内独立位图；与系统状态栏统一为16×16样式")

counts = collections.Counter(i["group"] for i in items)
E = html.escape
cards = []
for i, item in enumerate(items):
    search = E(" ".join(str(item[k]) for k in ("title", "symbol", "path", "note")).lower(), quote=True)
    cards.append(f'''<button class="card" data-group="{E(item['group'])}" data-search="{search}" data-index="{i}">
<div class="art"><img src="{item['image']}" width="{item['width']}" height="{item['height']}" alt="{E(item['title'])}"></div>
<span class="tag">{E(item['group'])} · {item['width']}×{item['height']}</span><strong>{E(item['title'])}</strong>
<code>{E(item['symbol'])}</code><span class="note">{E(item['note'])}</span></button>''')
app_rows = "".join(f"<tr><td>{E(a['label'])}</td><td><code>{E(a['id'])}</code></td><td>{E(a.get('cat', '未指定'))}</td><td>{'隐藏，可展开' if a['reveal'] else '隐藏' if a['hidden'] else '默认桌面'}</td><td><code>{E(a['icon'])}</code></td></tr>" for a in apps)
tabs = '<button class="filter active" data-group="全部">全部 <b>' + str(len(items)) + '</b></button>' + "".join(f'<button class="filter" data-group="{E(g)}">{E(g)} <b>{n}</b></button>' for g, n in counts.items())
template = '''<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>LinTOS · 应用与系统图标图鉴</title><style>
:root{font-family:Inter,"Segoe UI","Microsoft YaHei",sans-serif;color:#202825;background:#f5f5f0;font-size:14px}*{box-sizing:border-box}body{margin:0}header,main{max-width:1440px;margin:auto;padding:36px 36px 0}.eyebrow{font-size:12px;letter-spacing:2px;color:#67766c}h1{font-size:36px;letter-spacing:-1px;margin:12px 0}p{color:#647068;line-height:1.8;max-width:1000px}.summary{display:flex;gap:12px;flex-wrap:wrap;margin:24px 0}.metric{background:#fff;border:1px solid #e0e5df;border-radius:12px;padding:15px 22px;min-width:145px}.metric b{display:block;font-size:27px}.metric span{color:#728078;font-size:12px}.toolbar{position:sticky;top:0;background:#f5f5f0f5;backdrop-filter:blur(12px);padding:16px 0;z-index:2;border-bottom:1px solid #dde3dc}input[type=search]{padding:13px 15px;border-radius:8px;border:1px solid #cbd5cb;width:min(100%,530px);font:inherit;background:white}.tools{display:flex;align-items:center;gap:20px;flex-wrap:wrap}.tabs{display:flex;gap:7px;flex-wrap:wrap;margin-top:13px}button{font:inherit;cursor:pointer}.filter{border:1px solid #d7dfd5;background:white;color:#59685d;padding:8px 12px;border-radius:7px}.filter b{font-size:11px;margin-left:5px;opacity:.7}.filter.active{background:#244d3e;color:white;border-color:#244d3e}.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(198px,1fr));gap:14px;margin:22px 0 40px}.card{display:flex;flex-direction:column;text-align:left;border:1px solid #e0e5dc;background:white;border-radius:11px;padding:16px;min-width:0;color:inherit;transition:transform .15s,border-color .15s}.card:hover{transform:translateY(-3px);border-color:#729d83}.art{height:116px;display:flex;align-items:center;justify-content:center;background:#fafbf8;border-radius:6px;margin-bottom:16px}.art img{image-rendering:pixelated;max-width:96px;max-height:96px;object-fit:contain;transform:scale(var(--zoom,1))}.tag{font-size:10px;color:#7b8a7f;margin-bottom:7px}.card strong{font-size:15px;line-height:1.5}.card code{font-size:10px;color:#7d8b81;word-break:break-all;margin:6px 0}.note{font-size:11px;color:#78847b;line-height:1.7}.inverted .art{background:#171f1a}.inverted .art img{filter:invert(1)}details{border-top:1px solid #d8e0d5;padding:20px 0;margin:16px 0}summary{cursor:pointer;font-size:18px;font-weight:600}table{border-collapse:collapse;width:100%;font-size:12px;margin:16px 0}th,td{text-align:left;padding:12px 8px;border-bottom:1px solid #e1e6dc}th{color:#67806f}.table-wrap{overflow:auto}.scope{font-size:12px}footer{padding:20px 0 36px;color:#829085;font-size:12px}dialog{border:1px solid #d5dfd3;border-radius:14px;width:min(620px,92vw);padding:26px;color:#24352b}dialog::backdrop{background:#15241bb3}.close{float:right;background:#ecf1e9;border:0;border-radius:6px;padding:8px 12px}dialog .art{height:290px;margin-top:18px}dialog img{image-rendering:pixelated;object-fit:contain;max-width:260px;max-height:260px;width:auto;height:auto;transform:scale(3)}dialog code{font-size:12px;word-break:break-all}#empty{display:none;padding:50px;text-align:center;color:#738371}@media(max-width:640px){header,main{padding-left:18px;padding-right:18px}h1{font-size:27px}.grid{grid-template-columns:repeat(2,minmax(0,1fr));gap:9px}.card{padding:12px}.metric{min-width:100px;flex:1}.tools{gap:12px}.art{height:102px}dialog img{transform:scale(2)}}@media print{.toolbar,.tools,dialog{display:none}.grid{grid-template-columns:repeat(5,1fr)}.card{break-inside:avoid}header,main{padding:10px}}
</style><header><div class="eyebrow">LINTOS / SOURCE ICON ATLAS / 2026.11.29</div><h1>应用与系统图标，一页查看</h1>
<p>从当前工作区的位图、应用注册表和 Lua 元数据提取。保留固件原始单色像素；点击图标查看放大图、用途与源码位置。</p>
<div class="summary"><div class="metric"><b>__TOTAL__</b><span>图标与状态样例</span></div><div class="metric"><b>46</b><span>主图标枚举槽位</span></div><div class="metric"><b>__APPS__</b><span>内置注册项（含条件项）</span></div><div class="metric"><b>__GROUPS__</b><span>图标分类</span></div></div></header>
<main><div class="toolbar"><div class="tools"><input id="search" type="search" aria-label="搜索图标" placeholder="搜索名称、图标ID、用途或源码路径…"><label><input id="invert" type="checkbox"> 反白预览</label><span id="result" aria-live="polite"></span></div><nav class="tabs" aria-label="图标分类">__TABS__</nav></div>
<div id="empty">没有匹配的图标</div><div class="grid">__CARDS__</div>
<details><summary>内置应用注册清单 · __APPS__ 项</summary><p class="scope">来自 apps_registry.c；这是源码默认值，设备可通过 NVS 调整桌面显示。MD、SMS、文曲星、仙剑等存在编译条件，不代表当前固件全部启用。</p><div class="table-wrap"><table><thead><tr><th>名称</th><th>应用ID</th><th>分类</th><th>默认可见性</th><th>图标枚举</th></tr></thead><tbody>__APP_ROWS__</tbody></table></div></details>
<details open><summary>显示规则与整理范围</summary><p class="scope">节能叶子占左槽；右槽在屏保允许浅睡时先显示 Zzz，随后采样到 CPU≤80MHz 切换为 L，并在本轮保持；重新进入屏保或重新允许浅睡时重置。未允许浅睡时，L 仅按当前采样显示。Zzz 不能证明实际浅睡驻留，L 不能证明此刻仍低频；深睡与断电提示覆盖这两个阶段。当前电池采用 17px 内腔线性电量，旧的七档电池位图单独标为保留资源。</p><p class="scope">收录主图标表及独立传输图标、分类图标、系统状态位图、节能图标、音乐/挂载/网页/方向键/诊断/白板图标、天气与温湿度图标、本地带应用元数据的 Lua 脚本（含开发目录）与 LPK 图标。游戏场景精灵、字体字形、启动画面和一般插图未算作系统图标；远端商店与设备 TF 卡独有资源无法由本地源码穷举。部分保留页面没有当前注册入口，均不视为已启用应用。</p></details>
<footer>单文件离线图鉴 · 图片、样式和脚本均内嵌 · 以当前工作区为准（含尚未提交的项目改动）</footer></main>
<dialog id="detail"><button class="close" id="close">关闭 ×</button><h2 id="title"></h2><div class="art"><img id="preview" alt=""></div><p id="description"></p><code id="source"></code></dialog>
<script>const icons=__DATA__;let group='全部';const cards=[...document.querySelectorAll('.card')],search=document.querySelector('#search');function filter(){let n=0;const q=search.value.trim().toLowerCase();cards.forEach(c=>{const show=(group==='全部'||c.dataset.group===group)&&c.dataset.search.includes(q);c.hidden=!show;c.style.display=show?'flex':'none';n+=show});document.querySelector('#result').textContent=`显示 ${n} / ${cards.length}`;document.querySelector('#empty').style.display=n?'none':'block'}search.addEventListener('input',filter);document.querySelectorAll('.filter').forEach(b=>b.onclick=()=>{group=b.dataset.group;document.querySelectorAll('.filter').forEach(x=>x.classList.toggle('active',x===b));filter()});document.querySelector('#invert').onchange=e=>document.body.classList.toggle('inverted',e.target.checked);const dialog=document.querySelector('#detail');cards.forEach(c=>c.onclick=()=>{const i=icons[Number(c.dataset.index)];document.querySelector('#title').textContent=i.title;const img=document.querySelector('#preview');img.src=i.image;img.alt=i.title;document.querySelector('#description').textContent=`${i.group} · ${i.width}×${i.height} 像素。${i.note}`;document.querySelector('#source').textContent=i.path+' → '+i.symbol;dialog.showModal()});document.querySelector('#close').onclick=()=>dialog.close();dialog.onclick=e=>{if(e.target===dialog)dialog.close()};filter();</script></html>'''
for key, value in {"TOTAL": len(items), "APPS": len(apps), "GROUPS": len(counts), "TABS": tabs,
                   "CARDS": "".join(cards), "APP_ROWS": app_rows,
                   "DATA": json.dumps(items, ensure_ascii=False).replace("<", "\\u003c")}.items():
    template = template.replace("__" + key + "__", str(value))
output = ROOT / "previews/icon-catalog.html"
output.write_text(template, encoding="utf-8")
print(json.dumps({"output": str(output), "icons": len(items), "apps": len(apps), "groups": counts}, ensure_ascii=False))
