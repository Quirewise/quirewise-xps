#!/usr/bin/env python3
"""Regenerate deterministic M5 XPS counterexample packages.

Run from any directory: python tests/fixtures/build_m5_fixtures.py
The generated .xps files are committed test inputs, not build products.
"""
from pathlib import Path
import struct
import zipfile
import zlib

HERE = Path(__file__).resolve().parent
DATE = (2026, 1, 1, 0, 0, 0)
NS_XPS = "http://schemas.microsoft.com/xps/2005/06"


def png_payload():
    """Use the exact opaque-red PNG already owned by this repository."""
    with zipfile.ZipFile(HERE / "image.xps") as archive:
        return archive.read("Documents/1/Pages/Resources/Images/red.png")


CONTENT_TYPES = """<?xml version="1.0" encoding="UTF-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
 <Default Extension="fdseq" ContentType="application/vnd.ms-package.xps-fixeddocumentsequence+xml"/>
 <Default Extension="fdoc" ContentType="application/vnd.ms-package.xps-fixeddocument+xml"/>
 <Default Extension="fpage" ContentType="application/vnd.ms-package.xps-fixedpage+xml"/>
 <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
 <Default Extension="png" ContentType="image/png"/>
</Types>
"""

ROOT_RELS = """<?xml version="1.0" encoding="UTF-8"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
 <Relationship Id="rId1" Type="http://schemas.microsoft.com/xps/2005/06/fixedrepresentation" Target="/FixedDocumentSequence.fdseq"/>
</Relationships>
"""

FDSEQ = f"""<?xml version="1.0" encoding="UTF-8"?>
<FixedDocumentSequence xmlns="{NS_XPS}">
 <DocumentReference Source="/Documents/1/FixedDocument.fdoc"/>
</FixedDocumentSequence>
"""


def fdoc(pages, width=400, height=300):
    refs = "\n".join(
        f' <PageContent Source="{name}" Width="{width}" Height="{height}"/>'
        for name in pages)
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<FixedDocument xmlns="{NS_XPS}">
{refs}
</FixedDocument>
"""


def fpage(body, width=400, height=300, extra=""):
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<FixedPage xmlns="{NS_XPS}" xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml" Width="{width}" Height="{height}"{extra}>
{body}
</FixedPage>
"""


def package(path, parts, order=None):
    """Write a ZIP with optional explicit entry order (all entries STORED)."""
    if order is None:
        order = list(parts)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_STORED) as archive:
        for name in order:
            info = zipfile.ZipInfo(name, DATE)
            info.compress_type = zipfile.ZIP_STORED
            info.external_attr = 0o644 << 16
            archive.writestr(info, parts[name].encode("utf-8") if isinstance(parts[name], str) else parts[name])


def properties_fixture():
    core = ('<cp:coreProperties xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" '
            'xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:title>Paper &amp; Ink</dc:title></cp:coreProperties>')
    rel = ('<Relationship Id="metadata" Type="http://schemas.openxmlformats.org/package/2006/relationships/'
           'metadata/core-properties" Target="Properties/book.xml"/>')
    mime = ('<Override PartName="/Properties/book.xml" '
            'ContentType="application/vnd.openxmlformats-package.core-properties+xml"/>')
    package(HERE / "m5_properties.xps", {
        "[Content_Types].xml": CONTENT_TYPES.replace("</Types>", mime + "</Types>"),
        "_rels/.rels": ROOT_RELS.replace("</Relationships>", rel + "</Relationships>"),
        "FixedDocumentSequence.fdseq": FDSEQ,
        "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"]),
        "Documents/1/Pages/1.fpage": fpage(""),
        "Properties/book.xml": core,
    })


def order_fixture():
    first = fpage(' <Glyphs OriginX="40" OriginY="60" FontRenderingEmSize="20" UnicodeString="FIRST PAGE"/>', 320, 240)
    second = fpage(' <Glyphs OriginX="40" OriginY="60" FontRenderingEmSize="20" UnicodeString="SECOND PAGE"/>', 500, 360)
    orphan = fpage(' <Glyphs OriginX="40" OriginY="60" FontRenderingEmSize="20" UnicodeString="UNREFERENCED"/>', 99, 99)
    parts = {
        "[Content_Types].xml": CONTENT_TYPES,
        "_rels/.rels": ROOT_RELS,
        "FixedDocumentSequence.fdseq": FDSEQ,
        "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage", "Pages/2.fpage"]),
        "Documents/1/Pages/1.fpage": first,
        "Documents/1/Pages/2.fpage": second,
        "Documents/1/Pages/0.fpage": orphan,
    }
    order = ["[Content_Types].xml", "_rels/.rels", "FixedDocumentSequence.fdseq",
             "Documents/1/FixedDocument.fdoc",
             "Documents/1/Pages/2.fpage", "Documents/1/Pages/0.fpage",
             "Documents/1/Pages/1.fpage"]
    package(HERE / "m5_order.xps", parts, order)


def text_fixture():
    body = """ <Glyphs OriginX="32" OriginY="72" FontRenderingEmSize="24" UnicodeString="A中😀B"/>
 <Glyphs OriginX="32" OriginY="128" FontRenderingEmSize="18" UnicodeString="Caf&#x00E9; e&#x0301; Ω"/>
 <Glyphs OriginX="32" OriginY="180" FontRenderingEmSize="16" UnicodeString="ASCII tail"/>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 420, 220),
             "Documents/1/Pages/1.fpage": fpage(body, 420, 220)}
    package(HERE / "m5_text.xps", parts)


RED = png_payload()


def pattern_payload():
    """Tiny 2x2 RGB quadrant PNG: TL red, TR green, BL blue, BR yellow."""
    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))
    header = struct.pack(">IIBBBBB", 2, 2, 8, 2, 0, 0, 0)
    raw = bytes([0, 255, 0, 0, 0, 255, 0,
                 0, 0, 0, 255, 255, 255, 0])
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


PATTERN = pattern_payload()


def solid_payload(r, g, b):
    """A 2x2 RGB PNG of one opaque colour for edit/rebind tests."""
    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))
    header = struct.pack(">IIBBBBB", 2, 2, 8, 2, 0, 0, 0)
    raw = b"".join(bytes([0, r, g, b, r, g, b]) for _ in range(2))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def demo_ttf_payload():
    """Tiny authored sfnt: cmap A->gid1 triangle, B->gid2 blank; units 1000.

    This mirrors the synthetic test font authored in the Font package tests;
    it is not a third-party font and is only XPS/Graphics test data.
    """
    font = bytearray(1024)

    def w16(offset, value):
        font[offset:offset + 2] = struct.pack(">H", value & 0xffff)

    def w32(offset, value):
        font[offset:offset + 4] = struct.pack(">I", value & 0xffffffff)

    def i16(offset, value):
        w16(offset, value)

    def record(index, tag, offset, length):
        r = 12 + index * 16
        font[r:r + 4] = tag
        w32(r + 4, 1)
        w32(r + 8, offset)
        w32(r + 12, length)

    base, cmap, glyf = 128, 128, 192
    loca, head, hhea, hmtx = 380, 276, 332, 368
    w32(0, 0x00010000)
    w16(4, 6)
    glyph2, glyph3 = 30, 40
    g = glyf
    i16(g, 1); i16(g + 2, 0); i16(g + 4, 0)
    i16(g + 6, 100); i16(g + 8, 100)
    w16(g + 10, 2); w16(g + 12, 0)
    font[g + 14] = 1; font[g + 15] = 1; font[g + 16] = 1
    i16(g + 17, 0); i16(g + 19, 100); i16(g + 21, -50)
    i16(g + 23, 0); i16(g + 25, 0); i16(g + 27, 100)
    font[g + glyph2] = 0; font[g + glyph2 + 1] = 0
    c = g + glyph3
    i16(c, -1); w16(c + 10, 0x0023); w16(c + 12, 1)
    i16(c + 14, 10); i16(c + 16, 20)
    w16(c + 18, 0x0023); w16(c + 20, 1)
    i16(c + 22, 100); i16(c + 24, 0)
    w16(c + 26, 0x0083); w16(c + 28, 1)
    i16(c + 30, -5); i16(c + 32, -5)
    w16(loca + 0, 0); w16(loca + 2, 0)
    w16(loca + 4, glyph2 // 2); w16(loca + 6, glyph3 // 2)
    w16(loca + 8, (glyph3 + 42) // 2)
    w32(head, 0x00010000); w16(head + 18, 1000)
    i16(head + 40, 100); i16(head + 42, 100); w16(head + 50, 0)
    w16(hhea + 34, 2)
    w16(hmtx, 500); w16(hmtx + 4, 700)
    w16(cmap, 0); w16(cmap + 2, 1)
    w16(cmap + 4, 3); w16(cmap + 6, 1); w32(cmap + 8, 12)
    s = cmap + 12
    w16(s, 4); w16(s + 2, 32); w16(s + 4, 0)
    w16(s + 6, 4); w16(s + 8, 4); w16(s + 10, 1); w16(s + 12, 0)
    w16(s + 14, 66); w16(s + 16, 0xffff)
    w16(s + 18, 0); w16(s + 20, 65); w16(s + 22, 0xffff)
    w16(s + 24, (-64) & 0xffff); w16(s + 26, 1)
    w16(s + 28, 0); w16(s + 30, 0)
    record(0, b"cmap", cmap, 44)
    record(1, b"glyf", glyf, 82)
    record(2, b"head", head, 54)
    record(3, b"hhea", hhea, 36)
    record(4, b"hmtx", hmtx, 8)
    record(5, b"loca", loca, 10)
    return bytes(font[:392])


DEMO_TTF = demo_ttf_payload()


def brush_fixture():
    body = """ <Path Fill="#808080">
  <Path.Data><PathGeometry><PathFigure IsClosed="True">
   <StartPoint>40,40</StartPoint><LineSegment Point="220,40"/>
   <LineSegment Point="220,160"/><LineSegment Point="40,160"/>
  </PathFigure></PathGeometry></Path.Data>
 </Path>
 <Path>
  <Path.Fill><ImageBrush ImageSource="Resources/Images/pattern.png" Viewport="96,90,120,64" Viewbox="0,0,1,1"/></Path.Fill>
  <Path.Data><PathGeometry><PathFigure IsClosed="True">
   <StartPoint>96,70</StartPoint><LineSegment Point="260,70"/>
   <LineSegment Point="260,120"/><LineSegment Point="96,120"/>
  </PathFigure></PathGeometry></Path.Data>
 </Path>
 <Glyphs OriginX="32" OriginY="270" FontRenderingEmSize="18" UnicodeString="Partial ImageBrush"/>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(body),
             "Documents/1/Pages/Resources/Images/pattern.png": PATTERN}
    package(HERE / "m5_brush.xps", parts)


def shared_fixture():
    body = """ <Glyphs OriginX="32" OriginY="250" FontRenderingEmSize="18" UnicodeString="Shared ImageBrush"/>
 <Path Fill="{StaticResource sharedPattern}">
  <Path.Data><PathGeometry><PathFigure IsClosed="True">
   <StartPoint>40,40</StartPoint><LineSegment Point="140,40"/>
   <LineSegment Point="140,120"/><LineSegment Point="40,120"/>
  </PathFigure></PathGeometry></Path.Data>
 </Path>
 <Path Fill="{StaticResource sharedPattern}">
  <Path.Data><PathGeometry><PathFigure IsClosed="True">
   <StartPoint>200,80</StartPoint><LineSegment Point="300,80"/>
   <LineSegment Point="300,160"/><LineSegment Point="200,160"/>
  </PathFigure></PathGeometry></Path.Data>
 </Path>"""
    # Resources must be declared before the body in this simple parser.
    resources = """ <FixedPage.Resources><ResourceDictionary>
  <ImageBrush x:Key="sharedPattern" ImageSource="Resources/Images/pattern.png"/>
 </ResourceDictionary></FixedPage.Resources>
"""
    text = fpage("\n" + resources + body)
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": text,
             "Documents/1/Pages/Resources/Images/pattern.png": PATTERN}
    package(HERE / "m5_shared.xps", parts)


def transform_fixture():
    body = """ <Canvas RenderTransform="1.5,0,0,1.5,20,10">
  <Canvas.Clip><RectangleGeometry Rect="40,30,220,140"/></Canvas.Clip>
  <Path Fill="#3366CC">
   <Path.Data><PathGeometry><PathFigure IsClosed="True">
    <StartPoint>20,20</StartPoint><LineSegment Point="420,20"/>
    <LineSegment Point="420,220"/><LineSegment Point="20,220"/>
   </PathFigure></PathGeometry></Path.Data>
  </Path>
  <Glyphs OriginX="60" OriginY="90" FontRenderingEmSize="20" UnicodeString="Transformed"/>
 </Canvas>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(body)}
    package(HERE / "m5_transform.xps", parts)


def missing_fixtures():
    body = """ <Path>
  <Path.Fill><ImageBrush ImageSource="Resources/Images/absent.png"/></Path.Fill>
  <Path.Data><PathGeometry><PathFigure IsClosed="True">
   <StartPoint>40,40</StartPoint><LineSegment Point="160,40"/>
   <LineSegment Point="160,120"/><LineSegment Point="40,120"/>
  </PathFigure></PathGeometry></Path.Data>
 </Path>
 <Glyphs OriginX="32" OriginY="220" FontRenderingEmSize="18" UnicodeString="Image missing"/>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(body)}
    package(HERE / "m5_missing_image.xps", parts)

    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage", "Pages/2.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(' <Glyphs OriginX="32" OriginY="72" FontRenderingEmSize="18" UnicodeString="Only page present"/>')}
    package(HERE / "m5_missing_page.xps", parts)


def unsupported_fixture():
    body = """ <Canvas RenderTransform="0,1,-1,0,100,0">
  <Path Fill="#00AA00">
   <Path.Data><PathGeometry><PathFigure IsClosed="True">
    <StartPoint>40,40</StartPoint><LineSegment Point="140,40"/>
    <LineSegment Point="140,100"/><LineSegment Point="40,100"/>
   </PathFigure></PathGeometry></Path.Data>
  </Path>
 </Canvas>
 <Glyphs OriginX="32" OriginY="200" FontRenderingEmSize="18" UnicodeString="Supported glyph beside unsupported"/>
 <Path Fill="#0000FF" Stroke="#000000">
  <Path.Data><PathGeometry><PathFigure IsClosed="True">
   <StartPoint>40,80</StartPoint><LineSegment Point="140,80"/>
   <LineSegment Point="140,140"/><LineSegment Point="40,140"/>
  </PathFigure></PathGeometry></Path.Data>
 </Path>
 <Polygon Points="0,0 20,0 20,20"/>
 <Path Fill="#0000FF">
  <Path.Data><PathGeometry><PathFigure IsClosed="True">
   <StartPoint>200,60</StartPoint><LineSegment Point="280,60"/>
   <LineSegment Point="280,110"/><LineSegment Point="200,110"/>
  </PathFigure></PathGeometry></Path.Data>
 </Path>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(body)}
    package(HERE / "m5_unsupported.xps", parts)


def glyph_fixture():
    body = """ <Glyphs OriginX="40" OriginY="160" FontRenderingEmSize="320" FontUri="Resources/Fonts/demo.ttf" UnicodeString="AA" Fill="#3366CC"/>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(body),
             "Documents/1/Pages/Resources/Fonts/demo.ttf": DEMO_TTF}
    package(HERE / "m5_glyphs.xps", parts)


def glyph_missing_font_fixture():
    body = """ <Glyphs OriginX="40" OriginY="160" FontRenderingEmSize="320" FontUri="Resources/Fonts/absent.ttf" UnicodeString="AA" Fill="#3366CC"/>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(body)}
    package(HERE / "m5_font_missing.xps", parts)


def escape_fixture():
    body = """ <Glyphs OriginX="32" OriginY="72" FontRenderingEmSize="18" UnicodeString="&lt;A&amp;B&gt; &quot;Q&quot; &apos;x&apos; 中😀"/>"""
    parts = {"[Content_Types].xml": CONTENT_TYPES, "_rels/.rels": ROOT_RELS,
             "FixedDocumentSequence.fdseq": FDSEQ,
             "Documents/1/FixedDocument.fdoc": fdoc(["Pages/1.fpage"], 400, 300),
             "Documents/1/Pages/1.fpage": fpage(body)}
    package(HERE / "m5_escape.xps", parts)


if __name__ == "__main__":
    (HERE / "cyan.png").write_bytes(solid_payload(0, 255, 255))
    (HERE / "demo.ttf").write_bytes(DEMO_TTF)
    properties_fixture()
    order_fixture()
    text_fixture()
    brush_fixture()
    shared_fixture()
    transform_fixture()
    missing_fixtures()
    unsupported_fixture()
    glyph_fixture()
    glyph_missing_font_fixture()
    escape_fixture()
