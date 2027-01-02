"""Makes the files beside it, which tests/media.py reads: pip install pillow piexif pypdf cryptography

The colours say which part is which. An upright photo.jpg is blue above and red below,
and the small picture in its head is green above, so that it shows which of them was read.
"""
import io
import math
from pathlib import Path
import piexif
from PIL import Image
from pypdf import PdfReader, PdfWriter

HERE = Path(__file__).parent
BLUE, RED, GREEN, WHITE = (20, 40, 220), (220, 30, 20), (20, 200, 40), (250, 250, 250)


def halves(size, top, bottom):
    image = Image.new('RGB', size, bottom)
    image.paste(top, (0, 0, size[0], size[1] // 2))
    return image


def photo():
    """Held upright: the camera stores it lying on its side and says so."""
    def stored(image):
        return image.transpose(Image.Transpose.ROTATE_90)
    small = io.BytesIO()
    stored(halves((120, 160), GREEN, RED)).save(small, 'JPEG', quality=60)
    exif = piexif.dump({'0th': {piexif.ImageIFD.Orientation: 6}, '1st': {piexif.ImageIFD.Compression: 6},
                        'thumbnail': small.getvalue()})
    stored(halves((960, 1280), BLUE, RED)).save(HERE / 'photo.jpg', quality=40, exif=exif)


def pdf(pages):
    """Enough of a PDF for MuPDF: one line of Helvetica on each page."""
    objects = ['<</Type/Catalog/Pages 2 0 R>>',
               f'<</Type/Pages/Count {len(pages)}/Kids[{" ".join(f"{4 + i * 2} 0 R" for i in range(len(pages)))}]>>',
               '<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>']
    for i, text in enumerate(pages):
        drawn = f'BT /F 24 Tf 60 700 Td ({text}) Tj 0 -40 Td (It goes on here.) Tj ET 1 0 0 rg 60 100 475 20 re f'
        objects += [f'<</Type/Page/Parent 2 0 R/MediaBox[0 0 595 842]/Resources<</Font<</F 3 0 R>>>>/Contents {5 + i * 2} 0 R>>',
                    f'<</Length {len(drawn)}>>stream\n{drawn}\nendstream']
    out, at = b'%PDF-1.4\n', []
    for i, text in enumerate(objects):
        at.append(len(out))
        out += f'{i + 1} 0 obj{text}endobj\n'.encode()
    table = len(out)
    out += f'xref\n0 {len(objects) + 1}\n0000000000 65535 f \n'.encode() + b''.join(b'%010d 00000 n \n' % n for n in at)
    return out + f'trailer<</Size {len(objects) + 1}/Root 1 0 R>>\nstartxref\n{table}\n%%EOF\n'.encode()


photo()
small = halves((96, 64), BLUE, RED)
for name in ('still.webp', 'still.png', 'still.gif', 'still.bmp', 'still.tif'):
    small.save(HERE / name, **({'compression': 'tiff_lzw'} if name.endswith('tif') else {}))
small.save(HERE / 'moving.webp', save_all=True, append_images=[halves((96, 64), GREEN, GREEN)], duration=200)
clear = small.convert('RGBA')
clear.paste((0, 0, 0, 0), (0, 32, 96, 64))
clear.save(HERE / 'clear.png')
(HERE / 'pages.pdf').write_bytes(pdf([f'Page {i + 1} of the test' for i in range(3)]))
writer = PdfWriter(clone_from=PdfReader(HERE / 'pages.pdf'))
writer.encrypt('open it', algorithm='AES-256')
writer.write(HERE / 'locked.pdf')
