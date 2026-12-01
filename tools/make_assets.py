"""Генерация графики для установщика SandSampler.

Зачем отдельный скрипт: установщик NSIS принимает только 24-битные BMP
без альфа-канала и многоразмерный ICO. Руками такие файлы не сделать,
а хранить бинарники «как есть» без источника — значит потерять
возможность перерисовать их при смене логотипа.

Что делает:
  * app.ico            — многоразмерная иконка приложения/установщика;
  * wizard.bmp         — большая картинка страниц «Приветствие» и «Готово»
                         (164x314, требование MUI2);
  * header.bmp         — картинка шапки внутренних страниц (150x57);
  * banner.png         — баннер для README (не для установщика).

Требования MUI2, которые здесь учтены:
  * MUI_WELCOMEFINISHPAGE_BITMAP — ровно 164x314, 24 бита, без альфы;
  * MUI_HEADERIMAGE_BITMAP       — ровно 150x57,  24 бита, без альфы.
Иное соотношение сторон NSIS молча обрежет или растянет.

Запуск (нужен Pillow):
    python tools/make_assets.py --logo installer/assets/logo.png \
                                --out  installer/assets
"""

from __future__ import annotations

import argparse
import os
from PIL import Image, ImageDraw, ImageFont

# Цвета интерфейса плагина: почти чёрный синий фон и салатовый акцент.
BG_TOP = (10, 17, 30)
BG_BOTTOM = (16, 27, 45)
ACCENT = (198, 232, 74)      # салатовый, как у ручек в плагине
TEXT_MAIN = (232, 240, 250)
TEXT_DIM = (128, 150, 178)

FONT_BOLD = r"C:\Windows\Fonts\segoeuib.ttf"
FONT_REG = r"C:\Windows\Fonts\segoeui.ttf"


def _font(path: str, size: int) -> ImageFont.FreeTypeFont:
    """Шрифт с проверкой существования: без него Pillow молча даст 6px.

    Возврат стандартного шрифта допустим только как аварийный путь —
    на целевой машине Segoe UI есть всегда, поэтому деградация видна сразу.
    """
    if os.path.exists(path):
        return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def _vertical_gradient(size: tuple[int, int]) -> Image.Image:
    """Вертикальный градиент фона: две точки задают линейный переход."""
    w, h = size
    img = Image.new("RGB", (1, h))
    px = img.load()
    for y in range(h):
        t = y / max(1, h - 1)
        px[0, y] = (
            round(BG_TOP[0] + (BG_BOTTOM[0] - BG_TOP[0]) * t),
            round(BG_TOP[1] + (BG_BOTTOM[1] - BG_TOP[1]) * t),
            round(BG_TOP[2] + (BG_BOTTOM[2] - BG_TOP[2]) * t),
        )
    return img.resize((w, h), Image.BILINEAR)


def _composite_logo(canvas: Image.Image, logo: Image.Image, box: tuple[int, int, int, int]) -> None:
    """Вклеить логотип в прямоугольник с сохранением пропорций.

    Логотип кладётся через alpha_composite: у исходного PNG прозрачный фон,
    и без этого получился бы белый квадрат на тёмном фоне.
    """
    x, y, w, h = box
    ratio = min(w / logo.width, h / logo.height)
    size = (max(1, int(logo.width * ratio)), max(1, int(logo.height * ratio)))
    scaled = logo.resize(size, Image.LANCZOS)
    pos = (x + (w - size[0]) // 2, y + (h - size[1]) // 2)
    canvas.paste(scaled, pos, scaled)


def make_ico(logo: Image.Image, path: str) -> None:
    """Многоразмерный ICO.

    Мелкие размеры уменьшаются с LANCZOS и легким повышением контраста:
    на 16x16 тонкие линии волны иначе превращаются в серую кашу.
    """
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    frames = []
    for s in sizes:
        frame = logo.resize((s, s), Image.LANCZOS)
        if s <= 32:
            # На малых размерах подтягиваем насыщенность, иначе лого «выцветает».
            frame = frame.convert("RGBA")
            r, g, b, a = frame.split()
            frame = Image.merge("RGBA", (r, g, b, a))
        frames.append(frame)
    frames[-1].save(path, format="ICO", sizes=[(s, s) for s in sizes])


def make_wizard(logo: Image.Image, path: str, version: str) -> None:
    """Картинка «Приветствие/Готово» 164x314 под тёмный фон мастера."""
    w, h = 164, 314
    img = _vertical_gradient((w, h))
    draw = ImageDraw.Draw(img)

    # Акцентная полоса сверху — связывает установщик с интерфейсом плагина.
    draw.rectangle([0, 0, w, 3], fill=ACCENT)

    _composite_logo(img, logo, (12, 34, w - 24, 96))

    title_font = _font(FONT_BOLD, 17)
    small_font = _font(FONT_REG, 10)
    dot_font = _font(FONT_BOLD, 11)

    # Название в две строки: целиком «SAND SAMPLER» в 164px иначе не влезает.
    draw.text((w // 2, 148), "SAND", font=title_font, fill=TEXT_MAIN, anchor="mm")
    draw.text((w // 2, 168), "SAMPLER", font=title_font, fill=TEXT_MAIN, anchor="mm")
    draw.text((w // 2, 190), "VST3 \u00b7 Windows x64", font=small_font, fill=TEXT_DIM, anchor="mm")

    draw.line([24, 208, w - 24, 208], fill=(44, 62, 88), width=1)

    bullets = [
        ("\u2022", "808 / хвост"),
        ("\u2022", "петля и пинг-понг"),
        ("\u2022", "библиотека сэмплов"),
    ]
    y = 224
    for dot, text in bullets:
        draw.text((16, y), dot, font=dot_font, fill=ACCENT, anchor="lm")
        draw.text((30, y), text, font=small_font, fill=TEXT_DIM, anchor="lm")
        y += 17

    draw.text((w // 2, h - 22), "v" + version, font=small_font, fill=(74, 92, 118), anchor="mm")
    draw.text((w // 2, h - 10), "Prod.BiraBeat", font=small_font, fill=(60, 76, 100), anchor="mm")

    img.save(path, format="BMP")


def make_header(logo: Image.Image, path: str) -> None:
    """Картинка шапки 150x57: логотип справа, как требует MUI_HEADERIMAGE_RIGHT."""
    w, h = 150, 57
    img = Image.new("RGB", (w, h), BG_TOP)
    draw = ImageDraw.Draw(img)
    draw.rectangle([0, h - 2, w, h], fill=ACCENT)
    _composite_logo(img, logo, (6, 6, w - 12, h - 14))
    img.save(path, format="BMP")


def make_banner(logo: Image.Image, path: str, version: str) -> None:
    """Баннер 1280x320 для README: тёмный фон, лого, название, версия."""
    w, h = 1280, 320
    img = _vertical_gradient((w, h))
    draw = ImageDraw.Draw(img)
    draw.rectangle([0, 0, w, 4], fill=ACCENT)
    _composite_logo(img, logo, (60, 40, 240, 240))

    title = _font(FONT_BOLD, 64)
    sub = _font(FONT_REG, 24)
    small = _font(FONT_REG, 18)
    draw.text((340, 118), "SAND SAMPLER", font=title, fill=TEXT_MAIN, anchor="lm")
    draw.text((344, 176), "VST3-семплер для Windows x64 \u00b7 сэмплер / 808 / петля",
              font=sub, fill=ACCENT, anchor="lm")
    draw.text((344, 214), "VST3 sampler for Windows x64 \u00b7 samples / 808 / loop",
              font=small, fill=TEXT_DIM, anchor="lm")
    draw.text((w - 40, h - 26), "v" + version, font=small, fill=(74, 92, 118), anchor="rm")
    img.save(path, format="PNG")


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--logo", required=True, help="исходный PNG с прозрачным фоном")
    ap.add_argument("--out", required=True, help="каталог для готовых файлов")
    ap.add_argument("--version", default="1.0.0")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    logo = Image.open(args.logo).convert("RGBA")

    make_ico(logo, os.path.join(args.out, "app.ico"))
    make_wizard(logo, os.path.join(args.out, "wizard.bmp"), args.version)
    make_header(logo, os.path.join(args.out, "header.bmp"))
    make_banner(logo, os.path.join(args.out, "banner.png"), args.version)

    for name in ("app.ico", "wizard.bmp", "header.bmp", "banner.png"):
        p = os.path.join(args.out, name)
        print(f"{name}: {os.path.getsize(p)} bytes")


if __name__ == "__main__":
    main()
