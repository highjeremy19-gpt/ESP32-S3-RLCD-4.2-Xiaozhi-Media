"""Label native framebuffer previews. Requires Pillow; no firmware data changes."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

root = Path(__file__).resolve().parents[2] / "previews" / "weather-clock"
labels = ["天气时钟", "星期图像", "天气看板", "温湿时钟", "日历", "温湿历史", "聚合时钟", "离线状态", "历史为空"]
names = [f"page-{i}" for i in range(7)] + ["offline", "empty-history"]
font_path = next((p for p in [Path("C:/Windows/Fonts/msyh.ttc"), Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc")] if p.exists()), None)
if font_path is None:
    raise SystemExit("Install a Chinese font or edit font_path in this preview-only script")
font = ImageFont.truetype(str(font_path), 19)
canvas = Image.new("RGB", (1248, 1050), "#dddddd")
draw = ImageDraw.Draw(canvas)
for i, (name, label) in enumerate(zip(names, labels)):
    image = Image.open(root / f"{name}.pbm").convert("RGB")
    assert image.size == (400, 300)
    image.save(root / f"{name}.png")
    x, y = 12 + i % 3 * 412, 45 + i // 3 * 345
    canvas.paste(image, (x, y))
    draw.text((x, y - 28), label, fill="black", font=font)
draw.text((12, 1020), "主机渲染预览 · 测试数据 · 非设备截图", fill="black", font=font)
canvas.save(root / "all-pages.png")
print(root / "all-pages.png")
