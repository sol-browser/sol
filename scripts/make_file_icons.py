"""Render Sol's document icons for the Windows Shell. Requires Pillow."""
from pathlib import Path

from PIL import Image, ImageColor, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
RESOURCES = ROOT / 'apps/desktop/resources'
SIZES = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
COLORS = {'pdf': '#bd3456', 'html': '#a84d25', 'svg': '#7751b2', 'webp': '#326a9e'}
SCALE = 32


def pixels(*points):
    return tuple(round(value * SCALE) for value in points)


def draw_icon(kind, color):
    image = Image.new('RGBA', (20 * SCALE, 20 * SCALE))
    draw = ImageDraw.Draw(image)
    draw.rounded_rectangle(pixels(3, 1.5, 16, 18.5), radius=SCALE * 2, fill=color)
    draw.polygon(pixels(11.5, 1.5, 17, 0, 17, 7), fill=(0, 0, 0, 0))
    fold = tuple(round(channel * .58 + 255 * .42) for channel in ImageColor.getrgb(color))
    draw.polygon(pixels(11.5, 1.5, 16, 6, 11.5, 6), fill=fold)

    def line(*coords):
        width = round(1.25 * SCALE)
        draw.line(pixels(*coords), fill='white', width=width, joint='curve')
        for x, y in (coords[:2], coords[-2:]):
            draw.ellipse(pixels(x - .625, y - .625, x + .625, y + .625), fill='white')

    if kind == 'pdf':
        line(6.2, 15, 6.2, 9.5, 8.2, 9.5, 9.35, 10.15, 9.35, 11.65, 8.2, 12.3, 6.2, 12.3)
        line(11.4, 11.5, 13.2, 11.5)
        line(11.4, 14, 13.2, 14)
    elif kind == 'html':
        line(7.7, 9.8, 5.7, 12, 7.7, 14.2)
        line(11.3, 9.8, 13.3, 12, 11.3, 14.2)
    elif kind == 'svg':
        curve = []
        for step in range(17):
            t = step / 16
            u = 1 - t
            curve.extend((6.2 * u**3 + 6.6 * 3*u*u*t + 8.3 * 3*u*t*t + 12.7 * t**3,
                          14.5 * u**3 + 11.1 * 3*u*u*t + 9.5 * 3*u*t*t + 9.5 * t**3))
        line(*curve)
        for x, y in ((6.2, 14.5), (12.7, 9.5)):
            draw.rounded_rectangle(pixels(x - .95, y - .95, x + .95, y + .95), radius=5, fill='white')
    elif kind == 'webp':
        line(5.8, 14.5, 8.5, 11.2, 10.4, 13.2, 11.6, 11.9, 13.3, 13.9)
        line(12.2, 9.4, 12.3, 9.4)

    return image.resize((256, 256), Image.Resampling.LANCZOS)


if __name__ == '__main__':
    for kind, color in COLORS.items():
        draw_icon(kind, color).save(RESOURCES / f'file-{kind}.ico', sizes=[(size, size) for size in SIZES])
