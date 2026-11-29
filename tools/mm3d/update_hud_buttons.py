"""Render the ReTuned-style bevel and glass in ReMasked's existing HUD cells."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image


# A, B/X/Y, and the right shoulder. The game mirrors that last cell for L.
# These rectangles use texel coordinates in the 512x256 guest atlas.
BUTTON_CELLS = ((8, 0, 46, 38), (48, 0, 86, 38), (272, 144, 336, 176))
ATLAS_SCALE = 8


def shoulder_outline():
    """Build the rounded ReMasked shoulder in its displayed 48-by-24 space."""
    curves = (
        ((4., 2.6), (13., 2.55), (32., 3.8), (40., 6.1)),
        ((40., 6.1), (44.3, 7.4), (46.1, 12.1), (46.8, 19.3)),
        ((46.8, 19.3), (47.2, 21.4), (46.6, 21.65), (44.6, 21.65)),
        ((3.8, 21.65), (1.4, 21.65), (1.05, 21.), (1.05, 18.7)),
        ((1.05, 5.4), (1.05, 3.1), (1.8, 2.6), (4., 2.6)),
    )
    t = np.linspace(0, 1, 49)[:, None]
    return np.concatenate([
        (1-t)**3*a + 3*(1-t)**2*t*b + 3*(1-t)*t**2*c + t**3*d
        for a, b, c, d in (np.array(curve) for curve in curves)
    ])


def shoulder_distance(x, y):
    inward = np.ones((y.shape[0], x.shape[1]), dtype=bool)
    nearest = np.full(inward.shape, np.inf)
    light = np.zeros_like(nearest)
    outline = shoulder_outline()
    for start, end in zip(outline, np.roll(outline, -1, axis=0)):
        dx, dy = end - start
        length = np.hypot(dx, dy)
        if not length:
            continue
        offset_x, offset_y = x - start[0], y - start[1]
        along = np.clip((offset_x * dx + offset_y * dy) / length**2, 0, 1)
        distance = np.hypot(offset_x - dx*along, offset_y - dy*along)
        closer = distance < nearest
        nearest = np.where(closer, distance, nearest)
        light = np.where(closer, dx / length, light)
        inward &= dx * offset_y - dy * offset_x >= -0.01
    return np.where(inward, nearest, -nearest), light


def button(width, height, shoulder):
    display_width, display_height = (48., 24.) if shoulder else (38., 38.)
    x = (np.arange(width)[None, :] + .5) * display_width / width
    y = (np.arange(height)[:, None] + .5) * display_height / height
    if shoulder:
        distance, light = shoulder_distance(x, y)
        face_y = np.clip((y - 2.6) / 19.05, 0, 1)
        rim_width = 2.8
    else:
        radius = np.hypot(x - 19, y - 19)
        distance = 17.6 - radius
        light = (19 - y) / np.maximum(radius, .01)
        face_y = np.clip((y - 1.4) / 35.2, 0, 1)
        rim_width = 3.1

    # Light follows the rim normal. Across the translucent face it follows
    # only Y, so the shoulder's reflection stays horizontal after mirroring.
    glass = 239 - 85 * face_y
    opacity = 27 + 38 * (1 - face_y)**4
    normal = np.clip((light + 1) / 2, 0, 1)
    bevel = np.interp(distance, [0, .48, .9, rim_width - .75, rim_width],
                      [42, 61, 156, 125, 73]) + 69 * normal
    rim_mix = np.clip((rim_width - distance) * 2 + .5, 0, 1)
    shade = np.clip(glass * (1 - rim_mix) + bevel * rim_mix, 0, 255)
    opacity = opacity * (1 - rim_mix) + (185 + 39 * normal) * rim_mix
    coverage = np.clip(distance * ATLAS_SCALE + .5, 0, 1)
    rgba = np.stack((shade, shade, shade, opacity * coverage), axis=-1)
    return Image.fromarray(np.rint(rgba).astype(np.uint8))


def replace_buttons(image):
    if image.size != (4096, 2048):
        raise ValueError('Expected the 8x HUD atlas')
    result = image.convert('RGBA')
    for index, cell in enumerate(BUTTON_CELLS):
        x0, y0, x1, y1 = (value * ATLAS_SCALE for value in cell)
        result.paste(button(x1-x0, y1-y0, index == 2), (x0, y0))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('recipe', type=Path, help='The HUD upgrade.json next to the atlas')
    recipe = parser.parse_args().recipe
    spec = json.loads(recipe.read_text())
    atlas = recipe.with_name(spec['texture'])
    with Image.open(atlas) as image:
        updated = replace_buttons(image)
    updated.save(atlas, optimize=True)
    spec['texture_sha256'] = hashlib.sha256(atlas.read_bytes()).hexdigest()
    recipe.write_text(json.dumps(spec, separators=(',', ':')) + '\n')
