"""Copy the original Project Restoration and 2 Ship HUD pixels into ReMasked."""
import argparse
import hashlib
import json
from pathlib import Path

from PIL import Image


FACE_SOURCE_SHA256 = {
    '592eb6087fecb394d7e6d807ebab330b9a90036fbf6c6e84dee171e71ca284f6',
    '78953aea388a5bd90433f3db52d67b9d66bf2bb57310c03c744db29f844880f2',
}
SHOULDER_SOURCE_SHA256 = 'acda8482b42a2a835eb2bcda68c8dfdd020d03b055165b6dfcefef38b8bc8eeb'
# Pixel coordinates at 8x. Keep the face's full 156-pixel donor crop, including padding.
FACE_TARGETS = ((60, 0), (380, 0))
FACE_BOX = (190, 0, 346, 156)
SHOULDER_TARGET = (2176, 1152)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def replace_buttons(image, face, shoulder):
    if image.size != (4096, 2048) or face.size != (2048, 1024) or shoulder.size != (256, 256):
        raise ValueError('Unexpected ReMasked atlas or button source dimensions')
    # Repeat texels at the destination density so every source RGBA value is retained.
    face = face.convert('RGBA').crop(FACE_BOX).resize((312, 312), Image.Resampling.NEAREST)
    shoulder = shoulder.convert('RGBA').resize((512, 256), Image.Resampling.NEAREST)
    result = image.convert('RGBA')
    for target in FACE_TARGETS:
        result.paste(face, target)
    result.paste(shoulder, SHOULDER_TARGET)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('recipe', type=Path, help='The HUD upgrade.json next to the atlas')
    parser.add_argument('--face-atlas', required=True, type=Path)
    parser.add_argument('--shoulder', required=True, type=Path)
    args = parser.parse_args()
    if digest(args.face_atlas) not in FACE_SOURCE_SHA256 or digest(args.shoulder) != SHOULDER_SOURCE_SHA256:
        parser.error('Expected the original Project Restoration atlas and 2 Ship shoulder PNG')
    spec = json.loads(args.recipe.read_text())
    atlas = args.recipe.with_name(spec['texture'])
    if digest(atlas) != spec['texture_sha256']:
        parser.error('Existing atlas differs from the recipe')
    with Image.open(atlas) as image, Image.open(args.face_atlas) as face, Image.open(args.shoulder) as shoulder:
        updated = replace_buttons(image, face, shoulder)
    updated.save(atlas, optimize=True)
    spec['texture_sha256'] = digest(atlas)
    args.recipe.write_text(json.dumps(spec, separators=(',', ':')) + '\n')


if __name__ == '__main__':
    main()
