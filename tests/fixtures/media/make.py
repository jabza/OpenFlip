"""Makes the files beside it, which tests/media.py reads: pip install pillow piexif pypdf cryptography pillow-heif zxing-cpp

The old Word, Excel and PowerPoint files are the new ones, saved again by LibreOffice.
Films and sounds come from ffmpeg.

The colours say which part is which. An upright photo.jpg is blue above and red below,
and the small picture in its head is green above, so that it shows which of them was read.
A film is blue above red for a second, and then green above red. Its sound is a tone that
goes an octave up at the same time.
"""
import array
import gzip
import io
import math
from pathlib import Path
import subprocess
import tempfile
import wave
import zipfile
import piexif
import pillow_heif
from PIL import Image
from pypdf import PdfReader, PdfWriter
import zxingcpp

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


def code(kind, text, side):
    """A square code as rectangles, one for each dark field. tests/media.py reads them back."""
    image = zxingcpp.create_barcode(text, kind).to_image(scale=1)
    rows, columns, _ = (*image.shape, 1)[:3]
    dark = [(x, y) for y in range(rows) for x in range(columns) if memoryview(image)[y, x] < 128]
    left, top = min(x for x, _ in dark), min(y for _, y in dark)
    size = max(x for x, _ in dark) - left + 1
    scale = side / size
    return f'q {scale:.4f} 0 0 {scale:.4f} 60 400 cm ' + ' '.join(f'{x - left} {size - 1 - y + top} 1 1 re' for x, y in dark) + ' f Q '


def eticket(text, aztec=180):
    """One page laid out like a National Rail eTicket. Each text is at x and y from the top, in points. The first ones
    come last in the file, as nobody promises their order."""
    words = ' '.join(f'1 0 0 1 {x} {842 - y} Tm /F {size} Tf ({words}) Tj' for x, y, size, words in reversed(text))
    return f'1 .96 .92 rg 0 0 595 842 re f 1 g 190 590 214 222 re f 0 g BT {words} ET ' + code(zxingcpp.BarcodeFormat.Aztec, 'OPENFLIP TEST, NOT A TICKET ' * 6, aztec).replace('60 400 cm', '207 612 cm')


def pdf(pages, codes={}, drawings=None):
    """Enough of a PDF for MuPDF: one line of Helvetica on each page."""
    objects = ['<</Type/Catalog/Pages 2 0 R>>',
               f'<</Type/Pages/Count {len(pages)}/Kids[{" ".join(f"{4 + i * 2} 0 R" for i in range(len(pages)))}]>>',
               '<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>']
    for i, text in enumerate(pages):
        drawn = drawings[i] if drawings else f'BT /F 24 Tf 60 700 Td ({text}) Tj 0 -40 Td (It goes on here.) Tj ET {codes.get(i, "")}1 0 0 rg 60 100 475 20 re f'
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
# The page that every shop sends, with a made-up journey: two trains out, and back with any train.
(HERE / 'eticket.pdf').write_bytes(pdf(['Out', 'Back'], drawings=[eticket([
    (262, 246, 12, 'T5TESTTEST1'), (48, 300, 12, '12 Jan 2027'), (380, 300, 12, 'YRK - BTN'), (48, 340, 22, 'York'), (380, 340, 22, 'Brighton'),
    (48, 384, 9, 'TICKET TYPE'), (48, 400, 12, 'Advance Single'), (380, 384, 9, 'ROUTE'), (380, 400, 12, 'Booked trains only'),
    (48, 440, 12, 'ADULT'), (48, 480, 12, 'Itinerary - Mandatory Reservations'), (480, 480, 12, '12 January'),
    (70, 510, 12, 'York'), (70, 530, 12, '09:02'), (70, 550, 12, 'Train to London Kings Cross'), (70, 566, 12, 'LNER'), (380, 566, 12, 'Coach B Seat 21A'),
    (70, 586, 12, '11:01'), (70, 606, 12, 'London Kings Cross'),
    (70, 640, 12, 'London St Pancras International'), (70, 660, 12, '11:27'), (70, 680, 12, 'Train to Brighton'), (70, 696, 12, 'Thameslink'),
    (70, 716, 12, '12:50'), (70, 736, 12, 'Brighton'), (48, 790, 9, 'Bought on 02 Jan 2027')]), eticket([
    (262, 246, 12, 'T5TESTTEST2'), (48, 300, 12, '14-Jan-2027'), (380, 300, 12, 'Ret: BTN-YRK'), (48, 340, 22, 'Brighton'), (380, 340, 22, 'York'),
    (48, 384, 9, 'TICKET TYPE'), (48, 400, 12, 'Off-Peak Return'), (380, 384, 9, 'ROUTE'), (380, 400, 12, 'Any permitted'), (48, 440, 12, 'ADULT')])]))
# As from a railway: the terms, an Aztec code and a QR code. None of it is a real ticket.
(HERE / 'ticket.pdf').write_bytes(pdf(['Terms', 'Out', 'Back'], {
    1: code(zxingcpp.BarcodeFormat.Aztec, 'OPENFLIP TEST, NOT A TICKET ' * 6, 180), 2: code(zxingcpp.BarcodeFormat.QRCode, 'OPENFLIP TEST, NOT A TICKET', 90)}))
writer = PdfWriter(clone_from=PdfReader(HERE / 'pages.pdf'))
writer.encrypt('open it', algorithm='AES-256')
writer.write(HERE / 'locked.pdf')


# --- Documents. All of them say nearly the same. ---

WORDS = 'Zażółć gęślą jaźń, Größe, façade'
OFFICE = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships'
XML = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'


def packed(name, members, first=None):
    """A ZIP archive without the time of day, so that it's the same each time."""
    with zipfile.ZipFile(HERE / name, 'w', zipfile.ZIP_DEFLATED) as out:
        for path, body in ([('mimetype', first)] if first else []) + list(members.items()):
            info = zipfile.ZipInfo(path, (2026, 1, 2, 3, 4, 6))
            info.compress_type = zipfile.ZIP_STORED if path == 'mimetype' else zipfile.ZIP_DEFLATED
            out.writestr(info, body if isinstance(body, bytes) else body if body[0] != '<' else XML + body)


def office(name, kind, main, parts, types):
    """An Office file. Parts are {path: (type of the relation, body)}, beside the main one."""
    base = 'application/vnd.openxmlformats-officedocument.'
    folder, file = main.split('/')
    def relations(all_of_them):
        return ('<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">' + ''.join(
            f'<Relationship Id="rId{i + 1}" Type="{OFFICE}/{kind}" Target="{target}"/>' for i, (kind, target) in enumerate(all_of_them))
            + '</Relationships>')
    members = {
        '[Content_Types].xml': '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" '
            'ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/>'
            '<Default Extension="png" ContentType="image/png"/>' + ''.join(
                f'<Override PartName="/{path}" ContentType="{base}{t}+xml"/>' for path, t in types.items()) + '</Types>',
        '_rels/.rels': relations([('officeDocument', main)]),
        f'{folder}/_rels/{file}.rels': relations([(k, path[len(folder) + 1:]) for path, (k, _) in parts.items() if k]),
    }
    members.update({path: body for path, (_, body) in parts.items()})
    packed(name, members)


def word():
    w = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" xmlns:r="%s"' % OFFICE
    def p(text, style='', run=''):
        return f'<w:p><w:pPr>{style}</w:pPr><w:r><w:rPr>{run}</w:rPr><w:t xml:space="preserve">{text}</w:t></w:r></w:p>'
    item = '<w:numPr><w:ilvl w:val="0"/><w:numId w:val="1"/></w:numPr>'
    def row(*cells):
        return '<w:tr>' + ''.join(f'<w:tc><w:tcPr><w:tcW w:w="2000" w:type="dxa"/></w:tcPr>{p(c)}</w:tc>' for c in cells) + '</w:tr>'
    picture = ('<w:p><w:r><w:drawing><wp:inline xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing">'
               '<wp:extent cx="2743200" cy="1828800"/><wp:docPr id="1" name="p"/><a:graphic xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main">'
               '<a:graphicData uri="http://schemas.openxmlformats.org/drawingml/2006/picture"><pic:pic '
               'xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture"><pic:nvPicPr><pic:cNvPr id="1" name="p"/><pic:cNvPicPr/></pic:nvPicPr>'
               '<pic:blipFill><a:blip r:embed="rId3"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x="0" y="0"/>'
               '<a:ext cx="2743200" cy="1828800"/></a:xfrm><a:prstGeom prst="rect"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>'
               '</a:graphicData></a:graphic></wp:inline></w:drawing></w:r></w:p>')
    body = (p('Repair report', '<w:pStyle w:val="Heading1"/>') + p(f'The hinge was replaced. {WORDS}.') + p('on Monday', run='<w:b/>') +
            p('Open the back', item) + p('Lift the hinge', item) +
            '<w:tbl><w:tblPr/><w:tblGrid><w:gridCol w:w="2000"/><w:gridCol w:w="2000"/></w:tblGrid>' + row('Part', 'Price') + row('Hinge', '12,50') + '</w:tbl>' +
            picture + p('The end.'))
    office('report.docx', 'word', 'word/document.xml', {
        'word/document.xml': ('', f'<w:document {w}><w:body>{body}<w:sectPr/></w:body></w:document>'),
        'word/styles.xml': ('styles', f'<w:styles {w}><w:style w:type="paragraph" w:styleId="Heading1"><w:name w:val="heading 1"/><w:pPr>'
                            '<w:outlineLvl w:val="0"/></w:pPr><w:rPr><w:b/><w:sz w:val="32"/></w:rPr></w:style></w:styles>'),
        'word/numbering.xml': ('numbering', f'<w:numbering {w}><w:abstractNum w:abstractNumId="0"><w:lvl w:ilvl="0"><w:start w:val="1"/><w:numFmt w:val="decimal"/>'
                               '<w:lvlText w:val="%1."/></w:lvl></w:abstractNum><w:num w:numId="1"><w:abstractNumId w:val="0"/></w:num></w:numbering>'),
        'word/media/image1.png': ('image', (HERE / 'still.png').read_bytes()),
    }, {'word/document.xml': 'wordprocessingml.document.main', 'word/styles.xml': 'wordprocessingml.styles', 'word/numbering.xml': 'wordprocessingml.numbering'})


def excel():
    x = f'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="{OFFICE}"'
    strings = ['Date', 'Thing', 'Price', 'Bread', WORDS, 'Name', 'Ann']
    def cell(at, value, kind='', style=0):
        return f'<c r="{at}" s="{style}"{kind}><v>{value}</v></c>'
    text = ' t="s"'
    one = ('<row r="1">' + cell('A1', 0, text, 3) + cell('B1', 1, text, 3) + cell('C1', 2, text, 3) + '</row>'
           '<row r="2">' + cell('A2', 46024, style=1) + cell('B2', 3, text) + cell('C2', 2.5, style=2) + '</row>'
           '<row r="3">' + cell('A3', 46025, style=1) + cell('B3', 4, text) + '<c r="C3" s="2"><f>C2*500</f><v>1250</v></c></row>')
    two = '<row r="1">' + cell('A1', 5, text) + '</row><row r="2">' + cell('A2', 6, text) + cell('B2', 0.25, style=4) + '</row>'
    office('budget.xlsx', 'xl', 'xl/workbook.xml', {
        'xl/workbook.xml': ('', f'<workbook {x}><sheets><sheet name="Budget" sheetId="1" r:id="rId1"/><sheet name="Hours" sheetId="2" r:id="rId2"/></sheets></workbook>'),
        'xl/worksheets/sheet1.xml': ('worksheet', f'<worksheet {x}><cols><col min="2" max="2" width="40" customWidth="1"/></cols><sheetData>{one}</sheetData></worksheet>'),
        'xl/worksheets/sheet2.xml': ('worksheet', f'<worksheet {x}><sheetData>{two}</sheetData></worksheet>'),
        'xl/sharedStrings.xml': ('sharedStrings', f'<sst {x} count="{len(strings)}" uniqueCount="{len(strings)}">' + ''.join(f'<si><t>{t}</t></si>' for t in strings) + '</sst>'),
        'xl/styles.xml': ('styles', f'<styleSheet {x}><numFmts count="1"><numFmt numFmtId="164" formatCode="#,##0.00"/></numFmts><fonts count="2"><font><sz val="11"/><name val="Arial"/></font>'
                          '<font><b/><sz val="11"/><name val="Arial"/></font></fonts><fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills>'
                          '<borders count="1"><border/></borders><cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs><cellXfs count="5">' + ''.join(
                              f'<xf numFmtId="{n}" fontId="{f}" fillId="0" borderId="0" xfId="0" applyNumberFormat="1" applyFont="1"/>' for n, f in ((0, 0), (14, 0), (164, 0), (0, 1), (9, 0)))
                          + '</cellXfs></styleSheet>'),
    }, {'xl/workbook.xml': 'spreadsheetml.sheet.main', 'xl/worksheets/sheet1.xml': 'spreadsheetml.worksheet', 'xl/worksheets/sheet2.xml': 'spreadsheetml.worksheet',
        'xl/sharedStrings.xml': 'spreadsheetml.sharedStrings', 'xl/styles.xml': 'spreadsheetml.styles'})


def powerpoint():
    names = f'xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:r="{OFFICE}"'
    tree = '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>'
    def shape(number, kind, top, *lines):
        return (f'<p:sp><p:nvSpPr><p:cNvPr id="{number}" name="s{number}"/><p:cNvSpPr/><p:nvPr><p:ph type="{kind}"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm>'
                f'<a:off x="600000" y="{top}"/><a:ext cx="7800000" cy="1500000"/></a:xfrm></p:spPr><p:txBody><a:bodyPr/>'
                + ''.join(f'<a:p><a:r><a:rPr lang="en-GB"/><a:t>{t}</a:t></a:r></a:p>' for t in lines) + '</p:txBody></p:sp>')
    def slide(*shapes):
        return f'<p:sld {names}><p:cSld><p:spTree>{tree}{"".join(shapes)}</p:spTree></p:cSld></p:sld>'
    empty = f'<p:cSld><p:spTree>{tree}</p:spTree></p:cSld>'
    colours = '<p:clrMap bg1="lt1" tx1="dk1" bg2="lt2" tx2="dk2" ' + ' '.join(f'accent{i}="accent{i}"' for i in range(1, 7)) + ' hlink="hlink" folHlink="folHlink"/>'
    relation = ('<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="%s/%s" Target="%s"/></Relationships>')
    office('talk.pptx', 'ppt', 'ppt/presentation.xml', {
        'ppt/presentation.xml': ('', f'<p:presentation {names}><p:sldMasterIdLst><p:sldMasterId id="2147483648" r:id="rId3"/></p:sldMasterIdLst><p:sldIdLst><p:sldId id="256" r:id="rId2"/>'
                                 '<p:sldId id="257" r:id="rId1"/></p:sldIdLst><p:sldSz cx="9144000" cy="6858000"/><p:notesSz cx="6858000" cy="9144000"/></p:presentation>'),
        # The order is that of the list, not of the names.
        'ppt/slides/slide1.xml': ('slide', slide(shape(2, 'title', 500000, 'What it does'), shape(3, 'body', 2500000, 'Calls', WORDS))),
        'ppt/slides/slide2.xml': ('slide', slide(shape(2, 'title', 500000, 'A flip phone'))),
        'ppt/slideMasters/slideMaster1.xml': ('slideMaster', f'<p:sldMaster {names}>{empty}{colours}<p:sldLayoutIdLst><p:sldLayoutId id="2147483649" r:id="rId1"/></p:sldLayoutIdLst></p:sldMaster>'),
        'ppt/slideLayouts/slideLayout1.xml': ('', f'<p:sldLayout {names}>{empty}</p:sldLayout>'),
        'ppt/slides/_rels/slide1.xml.rels': ('', relation % (OFFICE, 'slideLayout', '../slideLayouts/slideLayout1.xml')),
        'ppt/slides/_rels/slide2.xml.rels': ('', relation % (OFFICE, 'slideLayout', '../slideLayouts/slideLayout1.xml')),
        'ppt/slideMasters/_rels/slideMaster1.xml.rels': ('', relation % (OFFICE, 'slideLayout', '../slideLayouts/slideLayout1.xml')),
        'ppt/slideLayouts/_rels/slideLayout1.xml.rels': ('', relation % (OFFICE, 'slideMaster', '../slideMasters/slideMaster1.xml')),
    }, {'ppt/presentation.xml': 'presentationml.presentation.main', 'ppt/slides/slide1.xml': 'presentationml.slide', 'ppt/slides/slide2.xml': 'presentationml.slide',
        'ppt/slideMasters/slideMaster1.xml': 'presentationml.slideMaster', 'ppt/slideLayouts/slideLayout1.xml': 'presentationml.slideLayout'})


def opened():
    """OpenDocument, as LibreOffice has it"""
    names = ' '.join(f'xmlns:{n}="urn:oasis:names:tc:opendocument:xmlns:{u}:1.0"' for n, u in {
        'office': 'office', 'text': 'text', 'table': 'table', 'style': 'style', 'draw': 'drawing', 'presentation': 'presentation',
        'fo': 'xsl-fo-compatible', 'svg': 'svg-compatible', 'number': 'datastyle'}.items()) + ' xmlns:xlink="http://www.w3.org/1999/xlink"'
    def document(name, kind, body, styles='', more=None):
        mime = f'application/vnd.oasis.opendocument.{kind}'
        files = {'content.xml': f'<office:document-content {names} office:version="1.2"><office:automatic-styles>{styles}</office:automatic-styles><office:body>{body}</office:body></office:document-content>', **(more or {})}
        manifest = ''.join(f'<manifest:file-entry manifest:full-path="{p}" manifest:media-type="{"image/png" if p.endswith("png") else "text/xml"}"/>' for p in files)
        packed(name, {**files, 'META-INF/manifest.xml': '<manifest:manifest xmlns:manifest="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0" manifest:version="1.2">'
                      f'<manifest:file-entry manifest:full-path="/" manifest:media-type="{mime}"/>{manifest}</manifest:manifest>'}, first=mime)
    def cells(*of):
        return '<table:table-row>' + ''.join(f'<table:table-cell office:value-type="string"><text:p>{c}</text:p></table:table-cell>' for c in of) + '</table:table-row>'
    document('report.odt', 'text', '<office:text><text:h text:outline-level="1">Repair report</text:h>'
             f'<text:p>The hinge was <text:span text:style-name="T1">replaced</text:span>. {WORDS}.</text:p>'
             '<text:list><text:list-item><text:p>Open the back</text:p></text:list-item><text:list-item><text:p>Lift the hinge</text:p></text:list-item></text:list>'
             f'<table:table>{cells("Part", "Price")}{cells("Hinge", "12,50")}</table:table>'
             '<text:p><draw:frame svg:width="6cm" svg:height="4cm" text:anchor-type="as-char"><draw:image xlink:href="Pictures/a.png"/></draw:frame></text:p><text:p>The end.</text:p></office:text>',
             '<style:style style:name="T1" style:family="text"><style:text-properties fo:font-weight="bold"/></style:style>',
             {'Pictures/a.png': (HERE / 'still.png').read_bytes()})
    document('budget.ods', 'spreadsheet', f'<office:spreadsheet><table:table table:name="Budget">{cells("Date", "Thing", "Price")}'
             '<table:table-row><table:table-cell office:value-type="date" office:date-value="2026-01-02"><text:p>02/01/26</text:p></table:table-cell>'
             f'<table:table-cell office:value-type="string"><text:p>{WORDS}</text:p></table:table-cell><table:table-cell office:value-type="float" office:value="2.5"><text:p>2.50</text:p></table:table-cell></table:table-row>'
             f'</table:table><table:table table:name="Hours">{cells("Name")}</table:table></office:spreadsheet>')
    def page(name, text):
        return (f'<draw:page draw:name="{name}"><draw:frame presentation:class="title" svg:width="20cm" svg:height="3cm" svg:x="1cm" svg:y="1cm"><draw:text-box><text:p>{text}</text:p></draw:text-box></draw:frame></draw:page>')
    document('talk.odp', 'presentation', f'<office:presentation>{page("one", "A flip phone")}{page("two", "What it does")}</office:presentation>')


def books():
    chapter = '<html xmlns="http://www.w3.org/1999/xhtml"><head><title>%s</title></head><body><h1>%s</h1>%s</body></html>'
    text = ''.join(f'<p>Paragraph {i + 1}. The boat came on Tuesdays, when the weather let it.</p>' for i in range(30))
    packed('story.epub', {
        'META-INF/container.xml': '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container"><rootfiles><rootfile full-path="book.opf" media-type="application/oebps-package+xml"/></rootfiles></container>',
        'book.opf': '<package version="2.0" xmlns="http://www.idpf.org/2007/opf" unique-identifier="i"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Story</dc:title><dc:language>en</dc:language>'
                    '<dc:identifier id="i">x</dc:identifier></metadata><manifest><item id="a" href="a.xhtml" media-type="application/xhtml+xml"/><item id="b" href="b.xhtml" media-type="application/xhtml+xml"/></manifest>'
                    '<spine><itemref idref="a"/><itemref idref="b"/></spine></package>',
        'a.xhtml': chapter % ('One', 'The lighthouse', text), 'b.xhtml': chapter % ('Two', 'The goat', text),
    }, first='application/epub+zip')
    (HERE / 'story.fb2').write_text('<?xml version="1.0" encoding="UTF-8"?><FictionBook xmlns="http://www.gribuser.ru/xml/fictionbook/2.0"><description/><body><section><title><p>The lighthouse</p></title>'
                                    f'<p>{WORDS}</p></section></body></FictionBook>\n', encoding='utf-8')
    (HERE / 'page.html').write_text(f'<!doctype html><html><head><meta charset="utf-8"><title>Order</title><style>body{{width:900px}}</style><script>document.write("no")</script></head><body><h1>Your order</h1>'
                                    f'<p>{WORDS}</p><table><tr><td>Shoes</td><td>89,00</td></tr></table></body></html>\n', encoding='utf-8')
    (HERE / 'notes.md').write_text(f'# Shopping\n\n- milk\n- **eggs**\n\n{WORDS}\n\n| A | B |\n|---|---|\n| 1 | 2 |\n', encoding='utf-8')


def texts():
    (HERE / 'polish.txt').write_bytes('Zażółć gęślą jaźń. Proszę przyjść później, będę w domu około szóstej.\r\nDo zobaczenia!\r\n'.encode('cp1250'))
    (HERE / 'utf16.txt').write_bytes(('\ufeff' + WORDS + '\n').encode('utf-16-le'))
    (HERE / 'data.csv').write_bytes('Name;City;Age\nAnn;Köln;31\n"Bo; the second";Aachen;44\n'.encode('cp1252'))
    (HERE / 'ann.vcf').write_text('BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Ann Example\r\nTEL;TYPE=CELL:+15550100\r\nEMAIL:ann@example.com\r\nEND:VCARD\r\n')
    (HERE / 'meeting.ics').write_text('BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\nDTSTART:20260102T100000Z\r\nDTEND:20260102T110000Z\r\nSUMMARY:Meeting about\r\n  the phone\r\nLOCATION:Room 4\\, upstairs\r\n'
                                      'END:VEVENT\r\nEND:VCALENDAR\r\n')


def archives():
    packed('club.zip', {'Packing list.txt': 'Tent\nTorch\n', 'Photos/Hill.png': (HERE / 'still.png').read_bytes(), 'Größe/../../evil.txt': 'up\n', 'report.docx': (HERE / 'report.docx').read_bytes()})
    (HERE / 'note.txt.gz').write_bytes(gzip.compress(b'A packed note\n', mtime=0))


def old():
    with tempfile.TemporaryDirectory() as folder:
        for name, kind, saved in (('report.docx', 'doc', 'MS Word 97'), ('report.docx', 'rtf', 'Rich Text Format'), ('budget.xlsx', 'xls', 'MS Excel 97'), ('talk.pptx', 'ppt', 'MS PowerPoint 97')):
            subprocess.run(['soffice', f'-env:UserInstallation=file://{folder}/home', '--headless', '--convert-to', f'{kind}:{saved}', '--outdir', HERE, HERE / name], check=True, capture_output=True)
    # This one is mostly empty, and packing it tries that too.
    (HERE / 'talk.ppt.gz').write_bytes(gzip.compress((HERE / 'talk.ppt').read_bytes(), mtime=0))
    (HERE / 'talk.ppt').unlink()


def phone_photo():
    """As an iPhone stores it: in tiles, lying on its side, with a note to turn it"""
    image = Image.new('RGB', (600, 400), BLUE)
    image.paste(RED, (300, 0, 600, 400))
    pillow_heif.register_heif_opener()
    pillow_heif.options.GRID_TILE_SIZE = 128
    out = io.BytesIO()
    image.save(out, 'HEIF', quality=40)
    whole = out.getvalue()
    at = whole.index(b'pixi')                 # In the place of something that nobody needs
    (HERE / 'phone.heic').write_bytes(whole[:at] + b'irot' + bytes([3]) + whole[at + 5:])


def films():
    rate, seconds, fps, size = 48000, 2, 10, (128, 96)
    tone = array.array('h', (round(8000 * math.sin(2 * math.pi * 440 * (1 + (i >= rate)) * i / rate)) for i in range(rate * seconds)))
    frames = b''.join(halves(size, BLUE if i < fps else GREEN, RED).tobytes() for i in range(fps * seconds))
    with tempfile.TemporaryDirectory() as folder:
        sound, raw, cover = (Path(folder) / name for name in ('tone.wav', 'frames', 'cover.png'))
        with wave.open(str(sound), 'wb') as out:
            out.setnchannels(1)
            out.setsampwidth(2)
            out.setframerate(rate)
            out.writeframes(tone.tobytes())
        raw.write_bytes(frames)
        halves((64, 64), GREEN, RED).save(cover)
        picture, heard = ['-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', '128x96', '-r', str(fps), '-i', raw], ['-i', sound]

        def made(name, *how):
            subprocess.run(['ffmpeg', '-v', 'error', '-y', *how, '-fflags', '+bitexact', '-flags:v', '+bitexact', '-flags:a', '+bitexact', HERE / name], check=True)
        said = ['-metadata', 'title=Evening', '-metadata', 'artist=Ann']
        for name, sight, hearing in (
                ('film.mp4', 'libx264 -pix_fmt yuv420p -g 5', 'aac -b:a 24k'), ('film.mkv', 'libx265 -pix_fmt yuv420p -x265-params log-level=error', 'flac -ar 8000'),
                ('film.webm', 'libvpx-vp9 -b:v 30k', 'libopus -b:a 12k'), ('film.avi', 'mpeg4 -b:v 60k', 'libmp3lame -b:a 32k'),
                ('film.3gp', 'h263 -b:v 60k', 'aac -b:a 24k'), ('film.wmv', 'wmv2 -b:v 60k', 'wmav2 -b:a 32k'),
                ('film.mpg', 'mpeg1video -r 25 -b:v 60k', 'mp2 -b:a 32k'), ('film.mov', 'mjpeg -pix_fmt yuvj420p', 'pcm_alaw -ar 8000')):
            made(name, *picture, *heard, '-c:v', *sight.split(), '-c:a', *hearing.split())
        made('silent.webm', *picture, '-c:v', 'libvpx', '-b:v', '30k')
        made('turned.mp4', '-display_rotation', '-90', '-i', HERE / 'film.mp4', '-c', 'copy')
        for name, hearing in (('song.m4a', 'aac -b:a 24k'), ('song.ogg', 'libvorbis -b:a 32k -ar 16000'), ('song.opus', 'libopus -b:a 12k'),
                              ('song.wma', 'wmav2 -b:a 32k'), ('song.aac', 'aac -b:a 24k'), ('song.wav', 'adpcm_ima_wav -ar 8000')):
            made(name, *heard, *said, '-c:a', *hearing.split())
        for name, hearing in (('song.mp3', 'libmp3lame -b:a 32k'), ('song.flac', 'flac -ar 8000')):
            made(name, *heard, '-i', cover, *said, '-map', '0', '-map', '1', '-c:v', 'png', '-disposition:v', 'attached_pic', '-c:a', *hearing.split())


word()
excel()
powerpoint()
opened()
books()
texts()
archives()
old()
phone_photo()
films()
